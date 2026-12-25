/**
 * @file Evaluator.cpp
 * @brief KingSejong 언어의 AST 실행 엔진 구현
 * @author KingSejong Team
 * @date 2025-11-07
 */

#include "evaluator/Evaluator.h"
#include "common/StackGuard.h"
#include "runtime/EventLoop.h"
#include <exception>

namespace kingsejong {
namespace evaluator {

// ============================================================================
// 생성자
// ============================================================================

Evaluator::Evaluator()
    : env_(std::make_shared<Environment>())
    , startTime_(std::chrono::steady_clock::now())  // evalProgram 없이 쓰여도 시간 한도가 맞게 잡힌다
{
}

Evaluator::Evaluator(std::shared_ptr<Environment> environment)
    : env_(environment)
    , startTime_(std::chrono::steady_clock::now())
{
}

Evaluator::~Evaluator()
{
    // 환경을 바깥과 같이 쓰는 경우(REPL, 모듈 로더)는 use_count 가 맞지 않아 손대지 않는다.
    leaveScope(env_);
}

void Evaluator::leaveScope(std::shared_ptr<Environment>& scope)
{
    if (scope)
    {
        scope->releaseIfUnreachable(1);
        scope.reset();
    }
}

// ============================================================================
// 메인 평가 함수
// ============================================================================

Value Evaluator::eval(ast::Node* node)
{
    if (!node)
    {
        return Value::createNull();
    }

    // 안전 장치 체크 (무한 루프 방지)
    checkSafetyLimits();

    // 지금 평가하는 문장을 기억해 두고(에러 호출 스택의 위치), 디버거 등 관찰자에게 문장 단위로 알린다
    if (auto* stmt = ast::node_cast<ast::Statement>(node))
    {
        currentStatement_ = stmt;
        errorExpression_ = nullptr;
        if (observer_)
        {
            observer_->onStatement(stmt, env_);
        }
        return evalNode(node);
    }

    // 식이 에러로 끝나면 가장 안쪽 식을 기억한다. 반환(ReturnValue)은 runtime_error 가 아니라 거치지 않는다
    try
    {
        return evalNode(node);
    }
    catch (const std::runtime_error&)
    {
        // 문장도 식도 아닌 노드(Program 등)가 올 수 있으므로 실제 타입을 확인한다. 에러 경로에서만 돈다
        if (!errorExpression_)
        {
            errorExpression_ = dynamic_cast<const ast::Expression*>(node);
        }
        pendingException_ = std::current_exception();
    }
    // 다시 던지기는 catch 블록 밖에서 한다. MSVC 는 catch 블록을 스택을 풀기 전에 돌리므로,
    // 안에서 throw; 하면 깊은 재귀의 에러가 단계마다 스택을 더 쌓아 넘친다. 아래 다른 다시 던지기도
    // 같은 이유로 catch 밖에서 한다. 노드마다 불리는 함수라 예외 포인터는 지역 변수 대신 멤버에 두어
    // 프레임을 키우지 않는다.
    rethrowPending();
}

void Evaluator::rethrowPending()
{
    std::exception_ptr pending = std::move(pendingException_);
    pendingException_ = nullptr;
    std::rethrow_exception(pending);
}

Value Evaluator::evalNode(ast::Node* node)
{
    switch (node->type())
    {
        // Expressions
        case ast::NodeType::IDENTIFIER:
            return evalIdentifier(static_cast<ast::Identifier*>(node));

        case ast::NodeType::INTEGER_LITERAL:
            return evalIntegerLiteral(static_cast<ast::IntegerLiteral*>(node));

        case ast::NodeType::FLOAT_LITERAL:
            return evalFloatLiteral(static_cast<ast::FloatLiteral*>(node));

        case ast::NodeType::STRING_LITERAL:
            return evalStringLiteral(static_cast<ast::StringLiteral*>(node));

        case ast::NodeType::INTERPOLATED_STRING:
            return evalInterpolatedString(static_cast<ast::InterpolatedString*>(node));

        case ast::NodeType::BOOLEAN_LITERAL:
            return evalBooleanLiteral(static_cast<ast::BooleanLiteral*>(node));

        case ast::NodeType::BINARY_EXPRESSION:
            return evalBinaryExpression(static_cast<ast::BinaryExpression*>(node));

        case ast::NodeType::UNARY_EXPRESSION:
            return evalUnaryExpression(static_cast<ast::UnaryExpression*>(node));

        case ast::NodeType::FUNCTION_LITERAL:
            return evalFunctionLiteral(static_cast<ast::FunctionLiteral*>(node));

        case ast::NodeType::ASYNC_FUNCTION_LITERAL:
            return evalAsyncFunctionLiteral(static_cast<ast::AsyncFunctionLiteral*>(node));

        case ast::NodeType::AWAIT_EXPRESSION:
            return evalAwaitExpression(static_cast<ast::AwaitExpression*>(node));

        case ast::NodeType::CALL_EXPRESSION:
            return evalCallExpression(static_cast<ast::CallExpression*>(node));

        case ast::NodeType::MATCH_EXPRESSION:
            return evalMatchExpression(static_cast<ast::MatchExpression*>(node));

        case ast::NodeType::ARRAY_LITERAL:
            return evalArrayLiteral(static_cast<ast::ArrayLiteral*>(node));

        case ast::NodeType::DICTIONARY_LITERAL:
            return evalDictionaryLiteral(static_cast<ast::DictionaryLiteral*>(node));

        case ast::NodeType::INDEX_EXPRESSION:
            return evalIndexExpression(static_cast<ast::IndexExpression*>(node));

        case ast::NodeType::JOSA_EXPRESSION:
            return evalJosaExpression(static_cast<ast::JosaExpression*>(node));

        case ast::NodeType::MEMBER_ACCESS_EXPRESSION:
            return evalMemberAccessExpression(static_cast<ast::MemberAccessExpression*>(node));

        case ast::NodeType::THIS_EXPRESSION:
            return evalThisExpression(static_cast<ast::ThisExpression*>(node));

        // Statements
        case ast::NodeType::PROGRAM:
            return evalProgram(static_cast<ast::Program*>(node));

        case ast::NodeType::EXPRESSION_STATEMENT:
            return evalExpressionStatement(static_cast<ast::ExpressionStatement*>(node));

        case ast::NodeType::VAR_DECLARATION:
            return evalVarDeclaration(static_cast<ast::VarDeclaration*>(node));

        case ast::NodeType::ASSIGNMENT_STATEMENT:
            return evalAssignmentStatement(static_cast<ast::AssignmentStatement*>(node));

        case ast::NodeType::RETURN_STATEMENT:
            return evalReturnStatement(static_cast<ast::ReturnStatement*>(node));

        case ast::NodeType::BREAK_STATEMENT:
            return evalLoopControlStatement(true);

        case ast::NodeType::CONTINUE_STATEMENT:
            return evalLoopControlStatement(false);

        case ast::NodeType::IF_STATEMENT:
            return evalIfStatement(static_cast<ast::IfStatement*>(node));

        case ast::NodeType::WHILE_STATEMENT:
            return evalWhileStatement(static_cast<ast::WhileStatement*>(node));

        case ast::NodeType::REPEAT_STATEMENT:
            return evalRepeatStatement(static_cast<ast::RepeatStatement*>(node));

        case ast::NodeType::RANGE_FOR_STATEMENT:
            return evalRangeForStatement(static_cast<ast::RangeForStatement*>(node));

        case ast::NodeType::FOR_EACH_STATEMENT:
            return evalForEachStatement(static_cast<ast::ForEachStatement*>(node));

        case ast::NodeType::BLOCK_STATEMENT:
            return evalBlockStatement(static_cast<ast::BlockStatement*>(node));

        case ast::NodeType::IMPORT_STATEMENT:
            return evalImportStatement(static_cast<ast::ImportStatement*>(node));

        case ast::NodeType::THROW_STATEMENT:
            return evalThrowStatement(static_cast<ast::ThrowStatement*>(node));

        case ast::NodeType::TRY_STATEMENT:
            return evalTryStatement(static_cast<ast::TryStatement*>(node));

        case ast::NodeType::CLASS_STATEMENT:
            return evalClassStatement(static_cast<ast::ClassStatement*>(node));

        default:
        {
            std::string msg = "평가되지 않은 노드 타입: " + ast::nodeTypeToString(node->type());
            throw error::RuntimeError(msg);
        }
    }
}

Value Evaluator::evalProgram(ast::Program* program)
{
    // 실행 시작 시간 기록
    startTime_ = std::chrono::steady_clock::now();
    evaluationCount_ = 0;

    Value result = Value::createNull();

    try
    {
        for (const auto& stmt : program->statements())
        {
            result = eval(stmt.get());
        }
    }
    catch (error::KingSejongError& error)
    {
        // 잡히지 않은 에러: 파일 최상위에서 실행 중이던 문장을 호출 스택의 마지막 프레임으로 더한다
        addStackFrame(error, "<최상위>");
        throw;
    }

    // 프로그램 실행 후 Event Loop 실행 (microtask 처리)
    auto& eventLoop = getGlobalEventLoop();
    eventLoop.run();

    return result;
}

Value Evaluator::evalExpression(ast::Expression* expr)
{
    return eval(expr);
}

Value Evaluator::evalStatement(ast::Statement* stmt)
{
    return eval(stmt);
}

// ============================================================================
// Expression 평가 함수들
// ============================================================================

Value Evaluator::evalIntegerLiteral(ast::IntegerLiteral* lit)
{
    return Value::createInteger(lit->value());
}

Value Evaluator::evalFloatLiteral(ast::FloatLiteral* lit)
{
    return Value::createFloat(lit->value());
}

Value Evaluator::evalStringLiteral(ast::StringLiteral* lit)
{
    return Value::createString(lit->value());
}

Value Evaluator::evalBooleanLiteral(ast::BooleanLiteral* lit)
{
    return Value::createBoolean(lit->value());
}

Value Evaluator::evalIdentifier(ast::Identifier* ident)
{
    return lookupName(*env_, ident->name());
}

// ============================================================================
// 안전 장치
// ============================================================================

void Evaluator::checkSafetyLimits()
{
    // 끝나지 않는 재귀가 OS 스택을 넘겨 프로세스가 죽기 전에 실행 오류로 멈춘다
    if (common::isStackNearlyExhausted())
    {
        throw error::RuntimeError(
            "함수 호출 깊이가 너무 깊습니다 (네이티브 스택 한도 근처). 끝나지 않는 재귀 호출인지 확인하세요."
        );
    }

    // 평가 횟수 체크
    if (++evaluationCount_ > maxEvaluations_)
    {
        throw error::RuntimeError(
            "최대 평가 횟수 초과 (" + std::to_string(maxEvaluations_) + " 초과). 무한 루프 의심."
        );
    }

    // 실행 시간 체크 (매 1000번마다 - 성능 최적화)
    if (evaluationCount_ % 1000 == 0)
    {
        auto now = std::chrono::steady_clock::now();
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - startTime_);
        if (elapsed > maxExecutionTime_)
        {
            throw error::RuntimeError(
                "최대 실행 시간 초과 (" + std::to_string(maxExecutionTime_.count()) + "ms 초과). 무한 루프 또는 긴 연산 의심."
            );
        }
    }
}

} // namespace evaluator
} // namespace kingsejong
