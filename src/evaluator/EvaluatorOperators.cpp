/**
 * @file EvaluatorOperators.cpp
 * @brief 평가기의 값 연산: 연산자, 조건값, 인덱스, 배열·딕셔너리 리터럴, 문자열 보간
 */

#include "evaluator/Evaluator.h"
#include "evaluator/Builtin.h"
#include "common/CheckedInt.h"
#include "common/FloatFormat.h"
#include "common/UTF8Utils.h"
#include "lexer/JosaRecognizer.h"
#include <algorithm>
#include <cmath>

namespace kingsejong {
namespace evaluator {

Value Evaluator::evalInterpolatedString(ast::InterpolatedString* interp)
{
    // Phase 7.2: 문자열 보간 평가
    const auto& parts = interp->parts();
    const auto& expressions = interp->expressions();

    std::string result;
    for (size_t i = 0; i < parts.size(); ++i)
    {
        // 문자열 파트 추가
        result += parts[i];

        // 표현식 평가 및 추가
        if (i < expressions.size())
        {
            result += interpolationText(eval(const_cast<ast::Expression*>(expressions[i].get())));
        }
    }

    return Value::createString(result);
}

std::string Evaluator::interpolationText(const Value& value)
{
    if (value.isString())
    {
        return value.asString();
    }
    if (value.isInteger())
    {
        return std::to_string(value.asInteger());
    }
    if (value.isFloat())
    {
        return common::formatFloat(value.asFloat());
    }
    if (value.isBoolean())
    {
        return value.asBoolean() ? "참" : "거짓";
    }
    // 기타 타입은 기본 toString 사용
    return value.toString();
}

Value Evaluator::lookupName(const Environment& env, const std::string& name)
{
    // 0. 언어 참조의 null 리터럴 "없음". 변수로 가려지지 않는 한 null 이다.
    if (name == "없음" && !env.existsInChain(name))
    {
        return Value::createNull();
    }

    // 1. 먼저 환경에서 변수 조회
    if (env.existsInChain(name))
    {
        return env.get(name);
    }

    // 2. 내장 함수 조회
    if (Builtin::hasBuiltin(name))
    {
        return Builtin::getBuiltin(name);
    }

    // 3. 정의되지 않음
    throw error::NameError(
        "정의되지 않은 변수 '" + name + "'" + lexer::JosaRecognizer::selectOrBoth(name, lexer::JosaRecognizer::JosaType::EUL_REUL) + " 사용하려고 합니다.\n" +
        "해결 방법: 변수를 먼저 선언하세요. 예: 정수 " + name + " = 값"
    );
}

Value Evaluator::evalBinaryExpression(ast::BinaryExpression* expr)
{
    const std::string& op = expr->op();

    // Phase 7.1: 할당 연산자 특별 처리
    if (op == "=")
    {
        // 우변 평가
        Value value = eval(const_cast<ast::Expression*>(expr->right()));

        // 좌변이 MemberAccessExpression이면 필드 할당
        if (auto* memberAccess = ast::node_cast<ast::MemberAccessExpression>(expr->left()))
        {
            Value obj = eval(const_cast<ast::Expression*>(memberAccess->object()));
            assignMember(obj, memberAccess->memberName(), value);
            return value;
        }
        // 좌변이 Identifier이면 변수 할당
        if (auto* ident = ast::node_cast<ast::Identifier>(expr->left()))
        {
            env_->set(ident->name(), value);
            return value;
        }
        // 좌변이 IndexExpression이면 배열 요소·사전 키 할당 (배열[i] = 값, 사전["키"] = 값)
        if (auto* indexExpr = ast::node_cast<ast::IndexExpression>(expr->left()))
        {
            Value container = eval(const_cast<ast::Expression*>(indexExpr->array()));
            Value key = eval(const_cast<ast::Expression*>(indexExpr->index()));
            assignIndex(container, key, value);
            return value;
        }
        throw error::RuntimeError("할당의 좌변이 올바르지 않습니다 (변수, 필드, 배열[인덱스], 사전[키] 만 가능합니다)");
    }

    Value left = eval(const_cast<ast::Expression*>(expr->left()));

    // 단축 평가: 왼쪽으로 결과가 정해지면 오른쪽을 평가하지 않는다 (i < n && 배열[i] 같은 경계 검사)
    if (op == "&&" || op == "그리고")
    {
        if (!left.isTruthy()) return Value::createBoolean(false);
    }
    else if (op == "||" || op == "또는")
    {
        if (left.isTruthy()) return Value::createBoolean(true);
    }

    Value right = eval(const_cast<ast::Expression*>(expr->right()));
    return binaryOperation(left, op, right);
}

Value Evaluator::binaryOperation(const Value& left, const std::string& op, const Value& right)
{
    // 비교 연산자
    if (op == "==" || op == "!=" || op == "<" || op == ">" || op == "<=" || op == ">=")
    {
        return applyComparisonOperation(left, op, right);
    }

    // 논리 연산자 (그리고/또는 은 &&/|| 와 같다)
    if (op == "&&" || op == "||" || op == "그리고" || op == "또는")
    {
        return applyLogicalOperation(left, op, right);
    }

    // 비트 연산자 (정수에만)
    if (op == "&" || op == "|" || op == "^" || op == "<<" || op == ">>")
    {
        if (!left.isInteger() || !right.isInteger())
        {
            throw error::TypeError(
                "비트 연산자 '" + op + "' 는 정수에만 쓸 수 있습니다: " + left.toString() + " " + op + " " +
                right.toString() + "\n해결 방법: 정수(값) 으로 바꾼 뒤 계산하세요.");
        }
        return applyBitwiseOperation(left.asInteger(), op, right.asInteger());
    }

    // 산술 연산자
    // 정수 + 정수 = 정수
    if (left.isInteger() && right.isInteger())
    {
        return applyIntegerOperation(left.asInteger(), op, right.asInteger());
    }

    // 실수가 포함된 경우 실수 연산
    if ((left.isInteger() || left.isFloat()) && (right.isInteger() || right.isFloat()))
    {
        double leftVal = left.isInteger() ? static_cast<double>(left.asInteger()) : left.asFloat();
        double rightVal = right.isInteger() ? static_cast<double>(right.asInteger()) : right.asFloat();
        return applyFloatOperation(leftVal, op, rightVal);
    }

    // 배열 + 배열: 이어 붙인 새 배열 (표준 라이브러리가 "결과 = 결과 + [쌍]" 으로 쓴다)
    if (op == "+" && left.isArray() && right.isArray())
    {
        std::vector<Value> joined = left.asArray();
        const auto& tail = right.asArray();
        joined.insert(joined.end(), tail.begin(), tail.end());
        return Value::createArray(joined);
    }

    // 문자열 연결
    if (op == "+" && left.isString() && right.isString())
    {
        return Value::createString(left.asString() + right.asString());
    }

    // 문자열 * 정수 (또는 정수 * 문자열): 반복. "=" * 60 은 구분선 그리기에 쓴다. 0 이하면 빈 문자열.
    if (op == "*" && ((left.isString() && right.isInteger()) || (left.isInteger() && right.isString())))
    {
        const std::string& text = left.isString() ? left.asString() : right.asString();
        int64_t count = left.isString() ? right.asInteger() : left.asInteger();
        std::string repeated;
        for (int64_t i = 0; i < count; ++i)
        {
            repeated += text;
        }
        return Value::createString(repeated);
    }

    throw error::RuntimeError("지원되지 않는 연산: " + left.toString() + " " + op + " " + right.toString());
}

Value Evaluator::evalUnaryExpression(ast::UnaryExpression* expr)
{
    Value operand = eval(const_cast<ast::Expression*>(expr->operand()));
    return unaryOperation(expr->op(), operand);
}

bool Evaluator::conditionValue(const Value& condition)
{
    if (condition.isBoolean())
    {
        return condition.asBoolean();
    }
    // 의미 분석기는 타입을 아는 식만 검사하므로, 변수에 담긴 값도 실행 중에 같은 규칙으로 막는다
    std::string shown = condition.toString();
    if (shown.size() > 40)
    {
        shown = shown.substr(0, 40) + "...";
    }
    throw error::TypeError(
        "조건은 참 또는 거짓이어야 합니다 (현재 값: " + shown + ").\n"
        "해결 방법: 비교식으로 쓰세요. 예: 만약 (x != 0), 만약 (길이(목록) > 0)"
    );
}

Value Evaluator::unaryOperation(const std::string& op, const Value& operand)
{
    if (op == "-")
    {
        if (operand.isInteger())
        {
            if (common::negationOverflows(operand.asInteger()))
            {
                throw error::RuntimeError("정수 오버플로: 정수 최솟값의 부호를 바꾸면 정수 범위를 벗어납니다.");
            }
            return Value::createInteger(-operand.asInteger());
        }
        if (operand.isFloat())
        {
            return Value::createFloat(-operand.asFloat());
        }
        throw error::TypeError("음수 연산은 숫자에만 적용 가능합니다");
    }

    if (op == "!")
    {
        return Value::createBoolean(!operand.isTruthy());
    }

    if (op == "~")
    {
        if (!operand.isInteger())
        {
            throw error::TypeError("비트 연산자 '~' 는 정수에만 쓸 수 있습니다: " + operand.toString());
        }
        return Value::createInteger(~operand.asInteger());
    }

    throw error::RuntimeError("지원되지 않는 단항 연산자: " + op);
}

// ============================================================================
// 헬퍼 함수들
// ============================================================================

namespace
{
// 정수 연산이 int64 범위를 넘으면 시도 블록으로 잡을 수 있는 실행 오류로 알린다 (감싸 돌기는 감싸더하기 등으로)
[[noreturn]] void throwIntegerOverflow(int64_t left, const std::string& op, int64_t right)
{
    throw error::RuntimeError(
        "정수 오버플로: " + std::to_string(left) + " " + op + " " + std::to_string(right) +
        " 의 결과가 정수 범위를 벗어납니다.\n"
        "해결 방법: 실수로 계산하거나, 감싸 돌기를 의도했다면 감싸더하기·감싸빼기·감싸곱하기를 쓰세요."
    );
}
} // namespace

Value Evaluator::applyIntegerOperation(int64_t left, const std::string& op, int64_t right)
{
    int64_t value = 0;
    if (op == "+")
    {
        if (!common::checkedAdd(left, right, value)) throwIntegerOverflow(left, op, right);
        return Value::createInteger(value);
    }
    if (op == "-")
    {
        if (!common::checkedSub(left, right, value)) throwIntegerOverflow(left, op, right);
        return Value::createInteger(value);
    }
    if (op == "*")
    {
        if (!common::checkedMul(left, right, value)) throwIntegerOverflow(left, op, right);
        return Value::createInteger(value);
    }
    // 정수 최솟값 / -1 은 몫이 넘친다. 최솟값 % -1 은 수학적으로 0 이지만 C++ 에서는 정의되지 않은 동작이다.
    if ((op == "/" || op == "%") && right == -1 && common::negationOverflows(left))
    {
        if (op == "%") return Value::createInteger(0);
        throwIntegerOverflow(left, op, right);
    }
    if (op == "/")
    {
        if (right == 0)
        {
            throw error::ZeroDivisionError(
                "0으로 나눌 수 없습니다.\n"
                "해결 방법: 나누는 값이 0이 아닌지 확인하세요. 조건문을 사용하여 검사할 수 있습니다."
            );
        }
        return Value::createInteger(left / right);
    }
    if (op == "%")
    {
        if (right == 0)
        {
            throw error::ZeroDivisionError(
                "0으로 나머지 연산을 할 수 없습니다.\n"
                "해결 방법: 나머지 연산의 제수가 0이 아닌지 확인하세요."
            );
        }
        return Value::createInteger(left % right);
    }

    throw error::RuntimeError("지원되지 않는 정수 연산자: " + op);
}

Value Evaluator::applyBitwiseOperation(int64_t left, const std::string& op, int64_t right)
{
    if (op == "&") return Value::createInteger(left & right);
    if (op == "|") return Value::createInteger(left | right);
    if (op == "^") return Value::createInteger(left ^ right);

    // 이동 거리가 0~63 밖이면 C++ 에서 정의되지 않은 동작이라 오류로 막는다
    if (right < 0 || right > 63)
    {
        throw error::RuntimeError(
            "비트 이동 거리는 0 이상 63 이하여야 합니다: " + std::to_string(left) + " " + op + " " +
            std::to_string(right));
    }
    // << 는 밀려난 비트를 버린다 (정수 오버플로 오류를 내지 않는다). 부호 있는 값의 왼쪽 이동이 정의되지 않은
    // 동작이 되지 않도록 부호 없는 값으로 이동한다. >> 는 부호를 유지한다 (음수는 1 로 채운다)
    if (op == "<<")
    {
        return Value::createInteger(static_cast<int64_t>(static_cast<uint64_t>(left) << right));
    }
    if (op == ">>")
    {
        return Value::createInteger(left >> right);
    }

    throw error::RuntimeError("지원되지 않는 비트 연산자: " + op);
}

Value Evaluator::applyFloatOperation(double left, const std::string& op, double right)
{
    if (op == "+") return Value::createFloat(left + right);
    if (op == "-") return Value::createFloat(left - right);
    if (op == "*") return Value::createFloat(left * right);
    if (op == "/")
    {
        // 정확히 0 일 때만 오류다. 1e-10 같은 작은 수로도 나눌 수 있다 (상수 접기도 같은 규칙)
        if (right == 0.0)
        {
            throw std::runtime_error("0으로 나눌 수 없습니다");
        }
        return Value::createFloat(left / right);
    }
    if (op == "%")
    {
        // C 의 fmod: 결과의 부호는 나뉘는 수를 따른다 (정수 % 와 같다: -7.5 % 2 → -1.5)
        if (right == 0.0)
        {
            throw error::ZeroDivisionError(
                "0으로 나머지 연산을 할 수 없습니다.\n"
                "해결 방법: 나머지 연산의 제수가 0이 아닌지 확인하세요."
            );
        }
        return Value::createFloat(std::fmod(left, right));
    }

    throw error::RuntimeError("지원되지 않는 실수 연산자: " + op);
}

Value Evaluator::applyComparisonOperation(const Value& left, const std::string& op, const Value& right)
{
    if (op == "==") return Value::createBoolean(left.equals(right));
    if (op == "!=") return Value::createBoolean(!left.equals(right));
    if (op == "<") return Value::createBoolean(left.lessThan(right));
    if (op == ">") return Value::createBoolean(left.greaterThan(right));
    if (op == "<=") return Value::createBoolean(left.lessThan(right) || left.equals(right));
    if (op == ">=") return Value::createBoolean(left.greaterThan(right) || left.equals(right));

    throw error::RuntimeError("지원되지 않는 비교 연산자: " + op);
}

Value Evaluator::applyLogicalOperation(const Value& left, const std::string& op, const Value& right)
{
    if (op == "&&" || op == "그리고")
    {
        // 단축 평가: left가 거짓이면 right를 평가하지 않음
        if (!left.isTruthy()) return Value::createBoolean(false);
        return Value::createBoolean(right.isTruthy());
    }

    if (op == "||" || op == "또는")
    {
        // 단축 평가: left가 참이면 right를 평가하지 않음
        if (left.isTruthy()) return Value::createBoolean(true);
        return Value::createBoolean(right.isTruthy());
    }

    throw error::RuntimeError("지원되지 않는 논리 연산자: " + op);
}

Value Evaluator::evalArrayLiteral(ast::ArrayLiteral* lit)
{
    std::vector<Value> elements;

    for (const auto& elem : lit->elements())
    {
        Value value = eval(const_cast<ast::Expression*>(elem.get()));
        elements.push_back(value);
    }

    return Value::createArray(elements);
}

Value Evaluator::evalDictionaryLiteral(ast::DictionaryLiteral* lit)
{
    std::unordered_map<std::string, Value> dict;

    for (const auto& [keyExpr, valueExpr] : lit->pairs())
    {
        // key 평가
        Value key = eval(const_cast<ast::Expression*>(keyExpr.get()));

        // key는 문자열이어야 함
        if (!key.isString())
        {
            throw error::TypeError("딕셔너리 키는 문자열이어야 합니다. 실제 타입: " + types::Type::typeKindToString(key.getType()));
        }

        // value 평가
        Value value = eval(const_cast<ast::Expression*>(valueExpr.get()));

        dict[key.asString()] = value;
    }

    return Value::createDictionary(dict);
}

Value Evaluator::evalIndexExpression(ast::IndexExpression* expr)
{
    Value left = eval(const_cast<ast::Expression*>(expr->array()));

    if (!left.isArray() && !left.isDictionary() && !left.isString())
    {
        throwNotIndexable(left);
    }

    // 배열·문자열 슬라이싱: 인덱스가 범위 표현식일 때
    const ast::Expression* indexExpr = expr->index();
    if (!left.isDictionary() && indexExpr->type() == ast::NodeType::RANGE_EXPRESSION)
    {
        const auto* rangeExpr = static_cast<const ast::RangeExpression*>(indexExpr);
        Value startValue = eval(const_cast<ast::Expression*>(rangeExpr->start()));
        Value endValue = eval(const_cast<ast::Expression*>(rangeExpr->end()));
        Value stepValue;
        if (rangeExpr->hasStep())
        {
            stepValue = eval(const_cast<ast::Expression*>(rangeExpr->step()));
        }
        return sliceValue(left, startValue, endValue, rangeExpr->startInclusive(), rangeExpr->endInclusive(),
                          rangeExpr->hasStep() ? &stepValue : nullptr);
    }

    Value index = eval(const_cast<ast::Expression*>(expr->index()));
    return indexValue(left, index);
}

void Evaluator::throwNotIndexable(const Value& container)
{
    throw error::TypeError(
        "배열, 딕셔너리 또는 문자열이 아닌 값에 인덱스 접근을 시도했습니다: " + container.toString() + "\n" +
        "해결 방법: 인덱스 접근([])은 배열, 딕셔너리, 문자열에만 사용할 수 있습니다."
    );
}

Value Evaluator::indexString(const std::string& str, const Value& index)
{
    if (!index.isInteger())
    {
        throw error::TypeError("문자열 인덱스는 정수여야 합니다. 실제 타입: " +
                               types::Type::typeKindToString(index.getType()));
    }
    const int64_t requested = index.asInteger();
    // 글자 단위로 센다. 음수 인덱스는 뒤에서 세므로 전체 글자 수가 필요할 때만 센다
    int64_t idx = requested;
    int64_t size = -1;
    if (idx < 0)
    {
        size = static_cast<int64_t>(common::countUTF8Characters(str));
        idx += size;
    }
    size_t offset = idx < 0 ? std::string::npos : common::getUTF8CharOffset(str, static_cast<size_t>(idx));
    if (offset == std::string::npos)
    {
        if (size < 0)
        {
            size = static_cast<int64_t>(common::countUTF8Characters(str));
        }
        std::string hint = size == 0
            ? "해결 방법: 빈 문자열에는 인덱스로 접근할 수 없습니다. 먼저 길이(문자열) > 0 인지 확인하세요."
            : "해결 방법: 인덱스는 0부터 " + std::to_string(size - 1) + " 사이(뒤에서 세면 -" +
              std::to_string(size) + "부터 -1 사이)여야 합니다.";
        throw error::IndexError(
            "문자열 인덱스 범위를 벗어났습니다: 인덱스 " + std::to_string(requested) +
            ", 글자 수 " + std::to_string(size) + "\n" + hint
        );
    }
    size_t len = std::min(common::getUTF8CharLength(static_cast<unsigned char>(str[offset])), str.size() - offset);
    return Value::createString(str.substr(offset, len));
}

Value Evaluator::indexValue(const Value& container, const Value& index)
{
    // 딕셔너리 인덱스 접근 (Phase 7.2)
    if (container.isDictionary())
    {
        // 딕셔너리 키는 문자열이어야 함
        if (!index.isString())
        {
            throw error::TypeError("딕셔너리 키는 문자열이어야 합니다. 실제 타입: " + types::Type::typeKindToString(index.getType()));
        }

        const auto& dict = container.asDictionary();
        std::string key = index.asString();

        auto it = dict.find(key);
        if (it == dict.end())
        {
            throw error::RuntimeError("딕셔너리에 키가 존재하지 않습니다: \"" + key + "\"");
        }

        return it->second;
    }

    if (container.isString())
    {
        return indexString(container.asString(), index);
    }

    // 배열인지 확인
    if (!container.isArray())
    {
        throwNotIndexable(container);
    }

    const std::vector<Value>& arr = container.asArray();

    // 인덱스가 정수인지 확인
    if (!index.isInteger())
    {
        throw std::runtime_error("배열 인덱스는 정수여야 합니다");
    }

    int64_t idx = index.asInteger();
    const int64_t requested = idx;  // 오류 메시지에는 사용자가 쓴 값을 보인다
    const int64_t size = static_cast<int64_t>(arr.size());

    // 음수 인덱스 처리 (Python 스타일)
    if (idx < 0)
    {
        idx = size + idx;
    }

    // 범위 검사
    if (idx < 0 || idx >= size)
    {
        // 빈 배열이면 size - 1 이 -1 이라 범위를 말할 수 없다 (부호 없는 크기로 빼면 2^64 - 1 이 나왔다)
        std::string hint = size == 0
            ? "해결 방법: 빈 배열에는 인덱스로 접근할 수 없습니다. 먼저 길이(배열) > 0 인지 확인하세요."
            : "해결 방법: 인덱스는 0부터 " + std::to_string(size - 1) + " 사이(뒤에서 세면 -" +
              std::to_string(size) + "부터 -1 사이)여야 합니다.";
        throw error::IndexError(
            "배열 인덱스 범위를 벗어났습니다: 인덱스 " + std::to_string(requested) +
            ", 배열 크기 " + std::to_string(size) + "\n" + hint
        );
    }

    return arr[static_cast<size_t>(idx)];
}

void Evaluator::assignIndex(Value& container, const Value& key, const Value& value)
{
    if (container.isArray())
    {
        if (!key.isInteger())
        {
            throw error::TypeError("배열 인덱스는 정수여야 합니다: " + key.toString());
        }
        auto& elements = container.asArray();  // 배열은 공유되므로 제자리에서 바뀐다
        int64_t i = key.asInteger();
        if (i < 0 || static_cast<size_t>(i) >= elements.size())
        {
            throw error::RuntimeError(
                "배열 인덱스가 범위를 벗어났습니다: " + std::to_string(i) +
                " (길이 " + std::to_string(elements.size()) + ")");
        }
        elements[static_cast<size_t>(i)] = value;
        return;
    }
    if (container.isDictionary())
    {
        if (!key.isString())
        {
            throw error::TypeError("사전의 키는 문자열이어야 합니다: " + key.toString());
        }
        container.asDictionary()[key.asString()] = value;
        return;
    }
    throw error::TypeError("인덱스 할당은 배열이나 사전에만 할 수 있습니다: " + container.toString());
}

} // namespace evaluator
} // namespace kingsejong
