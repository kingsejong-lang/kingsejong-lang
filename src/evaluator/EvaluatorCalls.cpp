/**
 * @file EvaluatorCalls.cpp
 * @brief 평가기의 호출: 함수·내장 함수 호출, 콜백, 비동기 함수, Promise, 호출 스택
 */

#include "evaluator/Evaluator.h"
#include "evaluator/EvaluatorScopes.h"
#include "jit/HotPathDetector.h"
#include "runtime/EventLoop.h"
#include <chrono>
#include <exception>

namespace kingsejong {
namespace evaluator {

/**
 * @brief 함수 리터럴 평가
 *
 * 함수 정의를 평가하여 Function 객체를 생성합니다.
 * 현재 환경을 클로저로 캡처합니다.
 */
Value Evaluator::evalFunctionLiteral(ast::FunctionLiteral* lit)
{
    // 함수 매개변수
    std::vector<std::string> parameters = lit->parameters();

    // 함수 본문 (BlockStatement)
    ast::Statement* body = lit->body();

    // 클로저: 현재 환경을 캡처
    std::shared_ptr<Environment> closure = env_;

    // Function 객체 생성
    auto func = std::make_shared<Function>(std::move(parameters), body, closure);

    return Value::createFunction(func);
}

/**
 * @brief 비동기 함수 리터럴 평가 (Phase 7.3)
 *
 * 비동기 함수 정의를 평가하여 Function 객체를 생성합니다.
 * async 함수는 호출 시 Promise를 반환합니다.
 */
Value Evaluator::evalAsyncFunctionLiteral(ast::AsyncFunctionLiteral* lit)
{
    // 함수 매개변수
    std::vector<std::string> parameters = lit->parameters();

    // 함수 본문 (BlockStatement)
    ast::Statement* body = lit->body();

    // 클로저: 현재 환경을 캡처
    std::shared_ptr<Environment> closure = env_;

    // Function 객체 생성 (isAsync=true)
    auto func = std::make_shared<Function>(std::move(parameters), body, closure, false, true);

    return Value::createFunction(func);
}

/**
 * @brief await 표현식 평가
 *
 * Promise 가 아직 끝나지 않았으면 이벤트 루프를 돌려 끝날 때까지 기다린다 (awaitValue).
 */
Value Evaluator::evalAwaitExpression(ast::AwaitExpression* expr)
{
    Value value = eval(const_cast<ast::Expression*>(expr->argument()));
    if (value.isError())
    {
        return value;
    }
    return awaitValue(value);
}

Value Evaluator::awaitValue(const Value& value)
{
    if (!value.isPromise())
    {
        return value;
    }

    auto promise = value.asPromise();
    if (!promise->isSettled())
    {
        // 미뤄 둔 작업(then 콜백 등)을 돌리면 이 Promise 가 끝날 수 있다
        getGlobalEventLoop().runUntil([&promise]() { return promise->isSettled(); });
    }
    if (promise->isSettled())
    {
        if (promise->state() == Promise::State::REJECTED)
        {
            // 거부된 Promise 를 기다리면 거부 이유가 던져진다 (던지다 와 같다):
            // 시도 블록이 잡고, 비동기 함수 안이면 그 함수의 Promise 가 거부되고, 아무도 잡지 않으면 실행 에러다
            throw ThrowSignal(promise->value());
        }
        return promise->value();
    }
    return value;
}

// ============================================================================
// Phase 9.2: evalCallExpression() 헬퍼 메서드들
// ============================================================================

/**
 * @brief Promise 메서드 호출 (.then, .catch)
 */
Value Evaluator::evalPromiseMethodCall(
    ast::MemberAccessExpression* memberAccess,
    const std::vector<std::unique_ptr<ast::Expression>>& arguments,
    const Value& promiseObj
)
{
    std::vector<Value> args;
    for (const auto& argExpr : arguments)
    {
        args.push_back(eval(const_cast<ast::Expression*>(argExpr.get())));
    }
    return promiseMethod(promiseObj, memberAccess->memberName(), args);
}

Value Evaluator::promiseMethod(const Value& promiseObj, const std::string& methodName, const std::vector<Value>& args)
{
    auto promise = promiseObj.asPromise();

    // 인자 (콜백 함수)
    if (args.size() != 1)
    {
        throw error::ArgumentError(
            "Promise." + methodName + "()은 콜백 함수 1개를 인자로 받습니다"
        );
    }
    if (!args[0].isFunction())
    {
        throw error::TypeError(
            "Promise." + methodName + "()의 인자는 함수여야 합니다"
        );
    }

    auto callbackFunc = args[0].asFunction();

    // then/catch 는 콜백의 결과로 끝나는 새 Promise 를 돌려준다 (체이닝)
    auto newPromise = std::make_shared<Promise>();

    // Continuation: 값을 첫 매개변수에 묶어 콜백 본문을 실행하고, 그 결과로 새 Promise 를 끝낸다.
    // 콜백이 던진 에러는 새 Promise 의 거부가 된다.
    auto continuation = [callbackFunc, newPromise](const Value& value) -> Value {
        try
        {
            auto funcEnv = std::make_shared<Environment>(callbackFunc->closure());
            if (!callbackFunc->parameters().empty())
            {
                funcEnv->set(callbackFunc->parameters()[0], value);
            }
            Value result = runBody(callbackFunc->body(), std::move(funcEnv));
            if (result.isError())
            {
                newPromise->reject(result);
            }
            else
            {
                newPromise->resolve(result);
            }
            return result;
        }
        catch (const ThrowSignal& signal)
        {
            newPromise->reject(signal.value());
            return signal.value();
        }
    };

    // 메서드에 따라 콜백 등록
    if (methodName == "then" || methodName == "그러면")
    {
        if (promise->state() == Promise::State::FULFILLED)
        {
            // 이미 이행된 경우 즉시 실행
            continuation(promise->value());
            return Value::createPromise(newPromise);
        }
        if (promise->state() == Promise::State::PENDING)
        {
            promise->then(continuation);
            // 원래 Promise 가 거부되면 새 Promise 도 같은 이유로 거부된다 (뒤의 catch 로 전달)
            promise->catchError([newPromise](const Value& reason) -> Value {
                newPromise->reject(reason);
                return reason;
            });
            return Value::createPromise(newPromise);
        }
        // 이미 거부된 경우: 거부가 그대로 전달되므로 원래 Promise 를 돌려준다
    }
    else if (methodName == "catch" || methodName == "오류시")
    {
        if (promise->state() == Promise::State::REJECTED)
        {
            // 이미 거부된 경우 즉시 실행
            continuation(promise->value());
            return Value::createPromise(newPromise);
        }
        if (promise->state() == Promise::State::PENDING)
        {
            promise->catchError(continuation);
            // 원래 Promise 가 이행되면 새 Promise 도 같은 값으로 이행된다 (뒤의 then 으로 전달)
            promise->then([newPromise](const Value& value) -> Value {
                newPromise->resolve(value);
                return value;
            });
            return Value::createPromise(newPromise);
        }
        // 이미 이행된 경우: 값이 그대로 전달되므로 원래 Promise 를 돌려준다
    }
    else
    {
        throw error::RuntimeError("Promise에 '" + methodName + "' 메서드가 없습니다");
    }

    return promiseObj;
}

void Evaluator::addStackFrame(error::KingSejongError& error, const std::string& function)
{
    error::SourceLocation location;
    if (errorExpression_)
    {
        // 이 프레임 안에서 실패한 식. 쓰고 나면 비워서, 바깥 프레임은 자기 호출식 위치를 다시 채운다
        const auto& loc = errorExpression_->location();
        location = error::SourceLocation(loc.filename, loc.line, loc.column);
        errorExpression_ = nullptr;
    }
    else if (currentStatement_)
    {
        const auto& loc = currentStatement_->location();
        location = error::SourceLocation(loc.filename, loc.line, loc.column);
    }
    error.addStackFrame(function, location);
}

Value Evaluator::callBuiltin(const Value& callee, const std::vector<Value>& args)
{
    std::exception_ptr pending;
    try
    {
        return callee.asBuiltinFunction()(args);
    }
    catch (const error::KingSejongError&)
    {
        pending = std::current_exception();
    }
    catch (const ReturnValue&)
    {
        pending = std::current_exception();
    }
    catch (const std::exception& e)
    {
        // 내장 함수의 std::runtime_error 를 실행 에러로 바꿔 호출 스택을 붙일 수 있게 한다 (메시지는 그대로)
        pending = std::make_exception_ptr(error::RuntimeError(e.what()));
    }
    std::rethrow_exception(pending);
}

Value Evaluator::runBody(ast::Statement* body, std::shared_ptr<Environment> env)
{
    // 본문을 다 돌고 나면 Evaluator 소멸자가 환경을 놓아 함수-환경 순환 참조를 끊는다
    Evaluator evaluator(std::move(env));
    try
    {
        return evaluator.eval(body);
    }
    catch (const ReturnValue& returnVal)
    {
        return returnVal.getValue();
    }
}

Value Evaluator::runCallback(const Value& callback, const std::vector<Value>& args)
{
    auto func = callback.asFunction();
    auto funcEnv = func->closure()->createEnclosed();
    const auto& params = func->parameters();
    for (size_t i = 0; i < params.size() && i < args.size(); ++i)
    {
        funcEnv->set(params[i], args[i]);
    }
    return runBody(func->body(), std::move(funcEnv));
}

Value Evaluator::wrapAsync(const Value& result)
{
    auto promise = std::make_shared<Promise>();
    if (result.isError())
    {
        promise->reject(result);
    }
    else
    {
        promise->resolve(result);
    }
    return Value::createPromise(promise);
}

/**
 * @brief 일반 사용자 정의 함수 호출
 */
Value Evaluator::evalRegularFunctionCall(
    ast::CallExpression* expr,
    std::shared_ptr<Function> func,
    const std::vector<Value>& args
)
{
    // Hot Path Tracking: 함수 호출 추적
    std::string functionName = "anonymous";
    size_t functionId = reinterpret_cast<size_t>(func.get());

    // 함수 이름 추출 시도 (Identifier인 경우)
    if (auto* identExpr = ast::node_cast<ast::Identifier>(const_cast<ast::Expression*>(expr->function())))
    {
        functionName = identExpr->name();
    }
    const std::string frameName = functionName == "anonymous" ? "<익명 함수>" : functionName;

    auto startTime = std::chrono::steady_clock::now();

    // 새로운 환경 생성 (클로저 기반)
    auto funcEnv = std::make_shared<Environment>(func->closure());

    // 매개변수 바인딩
    for (size_t i = 0; i < func->parameters().size(); ++i)
    {
        funcEnv->set(func->parameters()[i], args[i]);
    }

    // 함수 본문 실행 (새로운 환경에서)
    // 기존 환경 저장
    auto previousEnv = env_;

    // 함수 환경으로 전환
    env_ = funcEnv;

    // 관찰자에게 함수 진입을 알리고, 어떤 경로로 나가든 종료를 알린다
    struct ObserverExitGuard
    {
        ExecutionObserver* observer;
        ~ObserverExitGuard() { if (observer) observer->onFunctionExit(); }
    };
    if (observer_)
    {
        observer_->onFunctionEnter(functionName, expr->location(), funcEnv);
    }
    ObserverExitGuard exitGuard{observer_};
    FunctionLoopScope loopScope(loopDepth_);

    // 함수 본문 실행. 돌아오면(정상·예외 모두) 호출한 쪽의 문장을 다시 현재 문장으로 둔다
    const ast::Statement* callerStatement = currentStatement_;
    Value result = Value::createNull();
    std::exception_ptr pending;
    try
    {
        result = eval(func->body());
    }
    catch (const ReturnValue& returnVal)
    {
        // return 문으로 인한 정상적인 함수 종료
        result = returnVal.getValue();
    }
    catch (ThrowSignal& signal)
    {
        // 비동기 함수 안에서 던진 에러는 Promise 거부가 된다
        if (!func->isAsync())
        {
            addStackFrame(signal, frameName);
            pending = std::current_exception();
        }
        else
        {
            result = signal.value();
        }
    }
    catch (error::KingSejongError& error)
    {
        addStackFrame(error, frameName);
        pending = std::current_exception();
    }
    catch (...)
    {
        pending = std::current_exception();
    }
    if (pending)
    {
        currentStatement_ = callerStatement;
        env_ = previousEnv;
        leaveScope(funcEnv);
        std::rethrow_exception(pending);
    }
    currentStatement_ = callerStatement;

    // 환경 복원
    env_ = previousEnv;
    leaveScope(funcEnv);

    // Hot Path Tracking: 실행 시간 기록
    if (hotPathDetector_)
    {
        auto endTime = std::chrono::steady_clock::now();
        auto duration = std::chrono::duration_cast<std::chrono::microseconds>(
            endTime - startTime
        ).count();

        hotPathDetector_->trackFunctionCall(functionName, functionId, duration);
    }

    // Phase 7.3: async 함수는 Promise를 반환
    if (func->isAsync())
    {
        // 결과를 Promise로 감싸서 반환
        auto promise = std::make_shared<Promise>();

        // 에러인 경우 reject, 아니면 resolve
        if (result.isError())
        {
            promise->reject(result);
        }
        else
        {
            promise->resolve(result);
        }

        return Value::createPromise(promise);
    }

    return result;
}

/**
 * @brief 함수 호출 평가
 *
 * 함수를 호출하고 결과를 반환합니다.
 * 1. 함수 평가 (Function 객체 얻기)
 * 2. 인자 평가
 * 3. 새로운 환경 생성 (클로저 기반)
 * 4. 매개변수 바인딩
 * 5. 함수 본문 실행
 */
Value Evaluator::evalCallExpression(ast::CallExpression* expr)
{
    // 1. 메서드 호출인지 확인 (MemberAccessExpression)
    if (auto* memberAccess = ast::node_cast<ast::MemberAccessExpression>(
        const_cast<ast::Expression*>(expr->function())))
    {
        Value obj = eval(const_cast<ast::Expression*>(memberAccess->object()));

        // Promise 메서드 호출
        if (obj.isPromise())
        {
            return evalPromiseMethodCall(memberAccess, expr->arguments(), obj);
        }

        // 클래스 인스턴스 메서드 호출
        if (obj.isClassInstance())
        {
            return evalClassMethodCall(memberAccess, expr->arguments(), obj);
        }

        throw error::RuntimeError("메서드 호출은 클래스 인스턴스 또는 Promise에만 가능합니다");
    }

    // 2. 함수 및 인자 평가
    Value funcValue = eval(const_cast<ast::Expression*>(expr->function()));

    std::vector<Value> args;
    for (const auto& argExpr : expr->arguments())
    {
        args.push_back(eval(const_cast<ast::Expression*>(argExpr.get())));
    }

    // 3. 내장 함수 호출
    if (funcValue.isBuiltinFunction())
    {
        return callBuiltin(funcValue, args);
    }

    // '상위(인자...)': 부모 생성자
    if (funcValue.isClassInstance() && funcValue.asClassInstance()->isSuperProxy())
    {
        return callSuperConstructor(funcValue, args);
    }

    // 4. 사용자 정의 함수인지 확인
    if (!funcValue.isFunction())
    {
        throw error::TypeError(
            "함수가 아닌 값을 호출하려고 합니다: " + funcValue.toString() + "\n" +
            "해결 방법: 함수 이름이 올바른지 확인하고, 함수가 정의되어 있는지 확인하세요."
        );
    }

    auto func = funcValue.asFunction();

    // 5. 클래스 생성자 호출
    if (func->classDef())
    {
        return evalConstructorCall(func, args);
    }

    // 6. 매개변수 개수 확인
    if (args.size() != func->parameters().size())
    {
        throw error::ArgumentError(
            "함수 인자 개수가 일치하지 않습니다: 필요 " + std::to_string(func->parameters().size()) + "개, " +
            "전달 " + std::to_string(args.size()) + "개\n" +
            "해결 방법: 함수 정의를 확인하고 올바른 개수의 인자를 전달하세요."
        );
    }

    // 7. 일반 함수 호출
    return evalRegularFunctionCall(expr, func, args);
}

Value Evaluator::callValue(const Value& callee, const std::vector<Value>& args,
                           const std::string& name, const ast::SourceLocation& callSite)
{
    // 관찰자(디버거)가 없으면 공용 호출 규칙을 그대로 쓴다
    if (!observer_)
    {
        return invokeFunction(callee, args, name);
    }

    if (callee.isBuiltinFunction())
    {
        return callBuiltin(callee, args);
    }
    if (!callee.isFunction())
    {
        throw error::TypeError(
            "함수가 아닌 값을 호출하려고 합니다: " + name + "\n" +
            "해결 방법: 조사 뒤에는 함수 이름이나 배열 메서드가 와야 합니다."
        );
    }
    auto func = callee.asFunction();
    if (func->classDef())
    {
        return constructInstance(func, args);
    }
    if (args.size() != func->parameters().size())
    {
        throw error::ArgumentError(
            "함수 인자 개수가 일치하지 않습니다: 필요 " + std::to_string(func->parameters().size()) + "개, " +
            "전달 " + std::to_string(args.size()) + "개 (" + name + ")\n" +
            "해결 방법: 조사 앞의 값이 첫 인자로 들어간다는 점을 확인하세요."
        );
    }

    auto funcEnv = std::make_shared<Environment>(func->closure());
    for (size_t i = 0; i < func->parameters().size(); ++i)
    {
        funcEnv->set(func->parameters()[i], args[i]);
    }

    auto previousEnv = env_;
    env_ = funcEnv;

    struct ObserverExitGuard
    {
        ExecutionObserver* observer;
        ~ObserverExitGuard() { if (observer) observer->onFunctionExit(); }
    };
    observer_->onFunctionEnter(name, callSite, funcEnv);
    ObserverExitGuard exitGuard{observer_};
    FunctionLoopScope loopScope(loopDepth_);

    // 돌아오면(정상·예외 모두) 호출한 쪽의 문장을 다시 현재 문장으로 둔다
    const ast::Statement* callerStatement = currentStatement_;
    Value result = Value::createNull();
    std::exception_ptr pending;
    try
    {
        result = eval(func->body());
    }
    catch (const ReturnValue& returnVal)
    {
        result = returnVal.getValue();
    }
    catch (ThrowSignal& signal)
    {
        // 비동기 함수 안에서 던진 에러는 Promise 거부가 된다
        if (!func->isAsync())
        {
            addStackFrame(signal, name);
            pending = std::current_exception();
        }
        else
        {
            result = signal.value();
        }
    }
    catch (error::KingSejongError& error)
    {
        addStackFrame(error, name);
        pending = std::current_exception();
    }
    catch (...)
    {
        pending = std::current_exception();
    }
    if (pending)
    {
        currentStatement_ = callerStatement;
        env_ = previousEnv;
        leaveScope(funcEnv);
        std::rethrow_exception(pending);
    }
    currentStatement_ = callerStatement;
    env_ = previousEnv;
    leaveScope(funcEnv);

    if (func->isAsync())
    {
        return wrapAsync(result);
    }
    return result;
}

Value Evaluator::invokeFunction(const Value& callee, const std::vector<Value>& args, const std::string& name)
{
    if (callee.isBuiltinFunction())
    {
        return callBuiltin(callee, args);
    }
    if (!callee.isFunction())
    {
        throw error::TypeError(
            "함수가 아닌 값을 호출하려고 합니다: " + name + "\n" +
            "해결 방법: 조사 뒤에는 함수 이름이나 배열 메서드가 와야 합니다."
        );
    }
    auto func = callee.asFunction();
    if (func->classDef())
    {
        return constructInstance(func, args);
    }
    if (args.size() != func->parameters().size())
    {
        throw error::ArgumentError(
            "함수 인자 개수가 일치하지 않습니다: 필요 " + std::to_string(func->parameters().size()) + "개, " +
            "전달 " + std::to_string(args.size()) + "개 (" + name + ")\n" +
            "해결 방법: 조사 앞의 값이 첫 인자로 들어간다는 점을 확인하세요."
        );
    }

    auto funcEnv = std::make_shared<Environment>(func->closure());
    for (size_t i = 0; i < func->parameters().size(); ++i)
    {
        funcEnv->set(func->parameters()[i], args[i]);
    }

    // 돌아오면(정상·예외 모두) 호출한 쪽의 문장을 다시 현재 문장으로 둔다
    const ast::Statement* callerStatement = currentStatement_;
    Value result;
    std::exception_ptr pending;
    bool rejected = false;
    Value rejection;
    try
    {
        result = runBody(func->body(), std::move(funcEnv));
    }
    catch (ThrowSignal& signal)
    {
        // 비동기 함수 안에서 던진 에러는 Promise 거부가 된다
        if (!func->isAsync())
        {
            addStackFrame(signal, name);
            pending = std::current_exception();
        }
        else
        {
            rejected = true;
            rejection = signal.value();
        }
    }
    catch (error::KingSejongError& error)
    {
        addStackFrame(error, name);
        pending = std::current_exception();
    }
    catch (...)
    {
        pending = std::current_exception();
    }
    if (pending)
    {
        currentStatement_ = callerStatement;
        std::rethrow_exception(pending);
    }
    if (rejected)
    {
        currentStatement_ = callerStatement;
        return wrapAsync(rejection);
    }
    currentStatement_ = callerStatement;
    if (func->isAsync())
    {
        return wrapAsync(result);
    }
    return result;
}

} // namespace evaluator
} // namespace kingsejong
