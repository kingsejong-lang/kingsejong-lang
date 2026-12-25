/**
 * @file EvaluatorStatements.cpp
 * @brief 평가기의 문장: 선언, 대입, 조건, 반복, 가져오기, 던지기, 시도
 */

#include "evaluator/Evaluator.h"
#include "common/UTF8Utils.h"
#include "jit/HotPathDetector.h"
#include "module/ModuleLoader.h"
#include <algorithm>
#include <cctype>
#include <exception>

namespace kingsejong {
namespace evaluator {

namespace
{
/// 반복문 본문을 도는 동안 loopDepth_ 를 하나 올려 둔다
struct LoopDepthGuard
{
    int& depth;
    explicit LoopDepthGuard(int& d) : depth(d) { ++depth; }
    ~LoopDepthGuard() { --depth; }
};

/// 반복문 본문을 한 번 돈다. 중단이면 false 를 돌려준다 (계속은 다음 회차로)
template <typename EvalBody>
bool runLoopBody(EvalBody&& evalBody)
{
    try
    {
        evalBody();
    }
    catch (const LoopSignal& signal)
    {
        return signal.kind() != LoopSignal::Kind::BREAK;
    }
    return true;
}
} // namespace

// ============================================================================
// Statement 실행 함수들
// ============================================================================

Value Evaluator::evalWhileStatement(ast::WhileStatement* stmt)
{
    Value result = Value::createNull();
    while (true)
    {
        // 본문을 돌고 나면 현재 문장이 본문의 마지막 문장이므로, 조건식의 에러 위치를 반복문으로 되돌린다
        currentStatement_ = stmt;
        Value condition = eval(const_cast<ast::Expression*>(stmt->condition()));
        if (!conditionValue(condition))
        {
            break;
        }
        // 안전 한도(최대 평가 횟수·시간)는 eval 이 매 노드마다 검사한다
        LoopDepthGuard depth(loopDepth_);
        if (!runLoopIteration(const_cast<ast::BlockStatement*>(stmt->body()), nullptr, 0, result))
        {
            break;
        }
    }
    return result;
}

Value Evaluator::evalExpressionStatement(ast::ExpressionStatement* stmt)
{
    return eval(const_cast<ast::Expression*>(stmt->expression()));
}

Value Evaluator::evalVarDeclaration(ast::VarDeclaration* stmt)
{
    Value value = Value::createNull();

    if (stmt->initializer())
    {
        value = eval(const_cast<ast::Expression*>(stmt->initializer()));
    }

    env_->set(stmt->varName(), value);
    return Value::createNull();
}

Value Evaluator::evalAssignmentStatement(ast::AssignmentStatement* stmt)
{
    // 값 평가
    Value value = eval(const_cast<ast::Expression*>(stmt->value()));

    // 환경에 값 설정 (스코프 체인 탐색)
    // 1. 상위 스코프에 변수가 있으면 → 상위 스코프에서 업데이트
    // 2. 없으면 → 현재 스코프에 새로 생성
    // 이것이 타입 추론 기능: `x = 10`처럼 타입 없이 변수를 선언할 수 있음
    env_->setWithLookup(stmt->varName(), value);

    return value;
}

Value Evaluator::evalReturnStatement(ast::ReturnStatement* stmt)
{
    Value returnValue;
    if (stmt->returnValue())
    {
        returnValue = eval(const_cast<ast::Expression*>(stmt->returnValue()));
    }
    else
    {
        returnValue = Value::createNull();
    }

    // return 문은 예외를 던져서 블록 실행을 중단합니다
    throw ReturnValue(returnValue);
}

Value Evaluator::evalLoopControlStatement(bool isBreak)
{
    // 의미 분석기도 막지만, 분석 없이 평가하는 경로(REPL, 테스트)에서도 함수 밖으로 새지 않게 한다
    if (loopDepth_ == 0)
    {
        throw error::RuntimeError(std::string("'") + (isBreak ? "중단" : "계속") +
                                  "' 은 반복문 안에서만 쓸 수 있습니다");
    }
    throw LoopSignal(isBreak ? LoopSignal::Kind::BREAK : LoopSignal::Kind::CONTINUE);
}

Value Evaluator::evalIfStatement(ast::IfStatement* stmt)
{
    // 조건식 평가
    Value condition = eval(const_cast<ast::Expression*>(stmt->condition()));

    // 조건이 참이면 then 블록 실행
    if (conditionValue(condition))
    {
        return eval(const_cast<ast::BlockStatement*>(stmt->thenBranch()));
    }
    // 조건이 거짓이고 else 블록이 있으면 else 블록 실행
    else if (stmt->elseBranch())
    {
        return eval(const_cast<ast::BlockStatement*>(stmt->elseBranch()));
    }

    // else 블록이 없으면 null 반환
    return Value::createNull();
}

Value Evaluator::evalBlockStatement(ast::BlockStatement* stmt)
{
    Value result = Value::createNull();

    for (const auto& statement : stmt->statements())
    {
        result = eval(statement.get());
    }

    return result;
}

Value Evaluator::evalRepeatStatement(ast::RepeatStatement* stmt)
{
    // 반복 횟수 평가
    Value countValue = eval(const_cast<ast::Expression*>(stmt->count()));

    if (!countValue.isInteger())
    {
        throw error::TypeError(
            "반복 횟수는 정수여야 합니다: " + countValue.toString() + "\n" +
            "해결 방법: 반복 횟수에 정수 값을 사용하세요. 예: 10번 반복"
        );
    }

    int64_t count = countValue.asInteger();

    // 음수 반복 횟수 검증
    if (count < 0)
    {
        throw error::ValueError(
            "반복 횟수는 0 이상이어야 합니다: " + std::to_string(count) + "\n" +
            "해결 방법: 양수 또는 0을 사용하세요."
        );
    }

    // Hot Path Tracking: 루프 ID 생성
    size_t loopId = reinterpret_cast<size_t>(stmt);

    Value result = Value::createNull();

    // count 횟수만큼 반복
    for (int64_t i = 0; i < count; ++i)
    {
        // Hot Path Tracking: 루프 백엣지 추적
        if (hotPathDetector_)
        {
            hotPathDetector_->trackLoopBackedge(loopId);
        }

        LoopDepthGuard depth(loopDepth_);
        if (!runLoopIteration(const_cast<ast::BlockStatement*>(stmt->body()), nullptr, 0, result))
        {
            break;
        }
    }

    return result;
}

bool Evaluator::runLoopIteration(ast::BlockStatement* body, const std::string* varName, int64_t value, Value& result)
{
    return runLoopIteration(body, varName, varName ? Value::createInteger(value) : Value::createNull(), result);
}

bool Evaluator::runLoopIteration(ast::BlockStatement* body, const std::string* varName, const Value& value,
                                 Value& result)
{
    auto previousEnv = env_;
    auto iterationEnv = std::make_shared<Environment>(previousEnv);
    if (varName)
    {
        iterationEnv->set(*varName, value);
    }
    env_ = iterationEnv;

    // 예외는 catch 밖에서 다시 던진다 (MSVC 는 catch 블록 안에서 스택을 풀지 않는다)
    bool keepGoing = true;
    std::exception_ptr pending;
    try
    {
        keepGoing = runLoopBody([&] { result = eval(body); });
    }
    catch (...)
    {
        pending = std::current_exception();
    }
    env_ = previousEnv;
    leaveScope(iterationEnv);
    if (pending)
    {
        std::rethrow_exception(pending);
    }
    return keepGoing;
}

Value Evaluator::evalRangeForStatement(ast::RangeForStatement* stmt)
{
    // 시작 값 평가
    Value startValue = eval(const_cast<ast::Expression*>(stmt->start()));

    if (!startValue.isInteger())
    {
        throw std::runtime_error("범위 시작 값은 정수여야 합니다");
    }

    // 끝 값 평가
    Value endValue = eval(const_cast<ast::Expression*>(stmt->end()));

    if (!endValue.isInteger())
    {
        throw std::runtime_error("범위 끝 값은 정수여야 합니다");
    }

    int64_t start = startValue.asInteger();
    int64_t end = endValue.asInteger();

    // Hot Path Tracking: 루프 ID 생성
    size_t loopId = reinterpret_cast<size_t>(stmt);

    Value result = Value::createNull();

    // 범위 반복 (끝 값 포함 여부에 따라 조건 변경)
    bool endInclusive = stmt->endInclusive();

    if (stmt->descending())
    {
        // 끝 값 이상인 동안 거꾸로 (이상)
        for (int64_t i = start; i >= end; --i)
        {
            if (hotPathDetector_)
            {
                hotPathDetector_->trackLoopBackedge(loopId);
            }
            LoopDepthGuard depth(loopDepth_);
            if (!runLoopIteration(const_cast<ast::BlockStatement*>(stmt->body()), &stmt->varName(), i, result))
            {
                break;
            }
            // 끝 값이 정수 최솟값이면 --i 가 넘치므로 끝 값에서 멈춘다
            if (i == end) break;
        }
    }
    else if (endInclusive)
    {
        // 끝 값 포함 (까지, 이하, 이상)
        for (int64_t i = start; i <= end; ++i)
        {
            // Hot Path Tracking: 루프 백엣지 추적
            if (hotPathDetector_)
            {
                hotPathDetector_->trackLoopBackedge(loopId);
            }

            // 반복 변수는 회차 환경에 두고 본문을 돈다
            LoopDepthGuard depth(loopDepth_);
            if (!runLoopIteration(const_cast<ast::BlockStatement*>(stmt->body()), &stmt->varName(), i, result))
            {
                break;
            }
            // 끝 값이 정수 최댓값이면 ++i 가 넘치므로 끝 값에서 멈춘다
            if (i == end) break;
        }
    }
    else
    {
        // 끝 값 미만 (미만)
        for (int64_t i = start; i < end; ++i)
        {
            // Hot Path Tracking: 루프 백엣지 추적
            if (hotPathDetector_)
            {
                hotPathDetector_->trackLoopBackedge(loopId);
            }

            // 반복 변수는 회차 환경에 두고 본문을 돈다
            LoopDepthGuard depth(loopDepth_);
            if (!runLoopIteration(const_cast<ast::BlockStatement*>(stmt->body()), &stmt->varName(), i, result))
            {
                break;
            }
        }
    }

    return result;
}

std::vector<Value> Evaluator::forEachItems(const Value& collection)
{
    // 반복 중에 배열을 바꿔도 시작할 때의 요소를 돈다 (바뀌는 배열을 따라가면 끝나지 않거나 요소를 건너뛴다)
    if (collection.isArray())
    {
        return collection.asArray();
    }
    std::vector<Value> items;
    if (collection.isString())
    {
        const std::string& str = collection.asString();
        for (size_t i = 0; i < str.size();)
        {
            size_t len = std::min(common::getUTF8CharLength(static_cast<unsigned char>(str[i])), str.size() - i);
            items.push_back(Value::createString(str.substr(i, len)));
            i += len;
        }
        return items;
    }
    if (collection.isDictionary())
    {
        // unordered_map 순서는 플랫폼마다 다르므로 딕셔너리_키들 처럼 키 순으로 돈다
        for (const auto& entry : collection.asDictionary())
        {
            items.push_back(Value::createString(entry.first));
        }
        std::sort(items.begin(), items.end(), [](const Value& a, const Value& b) {
            return a.asString() < b.asString();
        });
        return items;
    }
    throw error::TypeError(
        "'각각에 대해' 는 배열, 문자열, 딕셔너리만 돌 수 있습니다: " + collection.toString() + "\n" +
        "해결 방법: 정수 범위를 돌려면 'i가 0부터 n 미만 { }' 을 쓰세요.");
}

Value Evaluator::evalForEachStatement(ast::ForEachStatement* stmt)
{
    std::vector<Value> items = forEachItems(eval(const_cast<ast::Expression*>(stmt->collection())));

    // Hot Path Tracking: 루프 ID 생성
    size_t loopId = reinterpret_cast<size_t>(stmt);

    Value result = Value::createNull();
    for (const Value& item : items)
    {
        if (hotPathDetector_)
        {
            hotPathDetector_->trackLoopBackedge(loopId);
        }
        // 반복 변수는 회차 환경에 두고 본문을 돈다
        LoopDepthGuard depth(loopDepth_);
        if (!runLoopIteration(const_cast<ast::BlockStatement*>(stmt->body()), &stmt->varName(), item, result))
        {
            break;
        }
    }
    return result;
}

Value Evaluator::evalImportStatement(ast::ImportStatement* stmt)
{
    // ModuleLoader가 설정되지 않은 경우
    if (!moduleLoader_)
    {
        throw error::RuntimeError(
            std::string("모듈 로더가 설정되지 않았습니다.\n") +
            "해결 방법: Evaluator에 ModuleLoader를 설정해야 합니다."
        );
    }

    // 모듈 로딩
    // 가져오기 문이 있는 파일을 기준으로 상대 경로를 해석한다
    std::string modulePath = stmt->modulePath();

    // 모듈을 돌리는 동안 현재 문장은 모듈 안의 문장이 되고, 모듈이 실패하면 그 AST 는 해제된다.
    // 어떤 경로로 나가든 이 가져오기 문을 다시 현재 문장으로 두어야 바깥 호출 스택 프레임이 해제된 노드를 읽지 않는다.
    std::shared_ptr<Environment> moduleEnv;
    try
    {
        moduleEnv = moduleLoader_->loadModule(modulePath, stmt->location().filename);
    }
    catch (...)
    {
        currentStatement_ = stmt;
        throw;
    }
    currentStatement_ = stmt;

    // 모듈의 모든 변수를 현재 환경으로 가져오기 (같은 이름의 다른 함수가 있으면 오류)
    module::ModuleLoader::importBindings(*env_, *moduleEnv, modulePath);

    return Value::createNull();
}

/**
 * @brief 던지다 문장 실행
 *
 * 표현식을 평가하여 에러 Value를 생성하고 반환합니다.
 *
 * @example
 * 던지다 "에러 메시지"  → Error Value 반환
 * 던지다 에러_생성()    → 함수 결과를 에러로 변환
 */
Value Evaluator::evalThrowStatement(ast::ThrowStatement* stmt)
{
    // 에러는 예외로 전파되어 블록의 나머지 문장을 건너뛰고 가장 가까운 시도 블록에서 잡힌다
    throw ThrowSignal(throwValue(eval(const_cast<ast::Expression*>(stmt->value()))));
}

Value Evaluator::throwValue(const Value& value)
{
    // 이미 에러 타입이면 그대로 반환
    if (value.isError())
    {
        return value;
    }

    // 문자열인 경우 에러 메시지로 변환
    if (value.isString())
    {
        // 오류 블록의 변수는 에러를 "타입: 메시지" 문자열로 받는다. 그 문자열을 다시 던지면
        // ("던지다 e") 원래 타입과 메시지로 되돌려, "Error: Error: ..." 처럼 접두어가 쌓이지 않게 한다
        const std::string& text = value.asString();
        size_t colon = text.find(": ");
        if (colon != std::string::npos && colon >= 5 && text.compare(colon - 5, 5, "Error") == 0 &&
            std::all_of(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(colon),
                        [](char c) { return std::isalpha(static_cast<unsigned char>(c)) != 0; }))
        {
            return Value::createError(text.substr(colon + 2), text.substr(0, colon));
        }
        return Value::createError(text);
    }

    // 그 외의 타입은 toString()으로 변환하여 에러 생성
    return Value::createError(value.toString());
}

/**
 * @brief 시도-오류-마지막 블록 실행
 *
 * 예외 처리 메커니즘:
 * 1. try 블록 실행
 * 2. 에러 발생 시 catch 블록 실행 (에러 변수 바인딩)
 * 3. finally 블록은 항상 실행 (에러 유무 관계없이)
 * 4. catch되지 않은 에러는 전파
 *
 * @example
 * 시도 {
 *     던지다 "에러"
 * } 오류 (e) {
 *     출력(e)
 * } 마지막 {
 *     정리()
 * }
 */
Value Evaluator::evalTryStatement(ast::TryStatement* stmt)
{
    Value result = Value::createNull();
    Value caughtError = Value::createNull();
    bool hasError = false;

    // 1. 시도 블록
    std::exception_ptr returning;
    try
    {
        result = eval(const_cast<ast::BlockStatement*>(stmt->tryBlock()));

        // 에러 값이 블록의 값으로 흘러나온 경우도 잡는다 (에러 값을 돌려주는 함수)
        if (result.isError())
        {
            caughtError = result;
            hasError = true;
        }
    }
    catch (const ReturnValue&)
    {
        // 반환문은 시도 블록을 통과한다. 마지막 블록만 돌리고 다시 던진다 (catch 밖에서)
        returning = std::current_exception();
    }
    catch (const LoopSignal&)
    {
        // 중단·계속도 반환처럼 시도 블록을 통과한다 (에러가 아니므로 오류 블록은 건너뛴다)
        returning = std::current_exception();
    }
    catch (const ThrowSignal& signal)
    {
        caughtError = signal.value();
        hasError = true;
    }
    catch (const std::exception& e)
    {
        // 내장 함수·연산이 던진 런타임 에러도 오류 블록으로 간다 (메시지를 그대로 전한다)
        caughtError = Value::createError(e.what(), "RuntimeError");
        hasError = true;
    }

    if (returning)
    {
        if (stmt->finallyBlock())
        {
            eval(const_cast<ast::BlockStatement*>(stmt->finallyBlock()));
        }
        std::rethrow_exception(returning);
    }

    // 2. 오류 블록 (에러가 있고 오류 절이 있을 때)
    if (hasError && !stmt->catchClauses().empty())
    {
        const auto& catchClause = stmt->catchClauses()[0];  // 현재는 단일 오류 절만

        // 에러 변수를 묶을 새 스코프. 에러는 문자열로 바뀌어 묶인다
        auto catchEnv = std::make_shared<Environment>(env_);
        auto prevEnv = env_;
        env_ = catchEnv;
        env_->set(catchClause->errorVarName(), Value::createString(caughtError.toString()));

        std::exception_ptr rethrown;
        try
        {
            result = eval(const_cast<ast::BlockStatement*>(catchClause->body()));
        }
        catch (...)
        {
            rethrown = std::current_exception();
        }
        if (rethrown)
        {
            // 오류 블록이 다시 던지면 마지막 블록은 돌리고 전파한다
            env_ = prevEnv;
            leaveScope(catchEnv);
            if (stmt->finallyBlock())
            {
                // 마지막 블록이 현재 문장을 바꾸므로, 호출 스택에 던진 자리를 남기려면 되돌린다
                const ast::Statement* thrownAt = currentStatement_;
                eval(const_cast<ast::BlockStatement*>(stmt->finallyBlock()));
                currentStatement_ = thrownAt;
            }
            std::rethrow_exception(rethrown);
        }

        env_ = prevEnv;
        leaveScope(catchEnv);
        hasError = false;
    }

    // 3. 마지막 블록 (항상)
    if (stmt->finallyBlock())
    {
        eval(const_cast<ast::BlockStatement*>(stmt->finallyBlock()));
    }

    // 4. 잡지 못한 에러는 바깥으로 전파
    if (hasError)
    {
        throw ThrowSignal(caughtError);
    }

    return result;
}

} // namespace evaluator
} // namespace kingsejong
