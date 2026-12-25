/**
 * @file EvaluatorClasses.cpp
 * @brief 평가기의 클래스: 클래스 정의, 생성자, 상위 호출, 메서드 호출, 멤버 접근
 */

#include "evaluator/Evaluator.h"
#include "evaluator/EvaluatorScopes.h"
#include <algorithm>
#include <exception>

namespace kingsejong {
namespace evaluator {

/**
 * @brief 클래스 인스턴스 메서드 호출
 */
Value Evaluator::evalClassMethodCall(
    ast::MemberAccessExpression* memberAccess,
    const std::vector<std::unique_ptr<ast::Expression>>& arguments,
    const Value& instanceObj
)
{
    auto instance = instanceObj.asClassInstance();
    auto classDef = instance->classDef();

    // 메서드 찾기
    auto method = classDef->getMethod(memberAccess->memberName());
    if (!method)
    {
        throw error::RuntimeError("메서드를 찾을 수 없습니다: " + memberAccess->memberName());
    }

    // 인자 평가
    std::vector<Value> args;
    for (const auto& argExpr : arguments)
    {
        Value argValue = eval(const_cast<ast::Expression*>(argExpr.get()));
        args.push_back(argValue);
    }

    // 매개변수 개수 확인
    if (args.size() != method->parameters().size())
    {
        throw error::ArgumentError(
            "메서드 인자 개수가 일치하지 않습니다: 필요 " + std::to_string(method->parameters().size()) + "개, " +
            "전달 " + std::to_string(args.size()) + "개"
        );
    }

    // 새로운 환경 생성 (메서드의 클로저 기반)
    auto methodEnv = std::make_shared<Environment>(method->closure());

    // 매개변수 바인딩
    for (size_t i = 0; i < method->parameters().size(); ++i)
    {
        methodEnv->set(method->parameters()[i], args[i]);
    }

    // '자신' 과 '상위' 를 바인딩 (상위 프록시로 부른 메서드면 원래 인스턴스가 자신이다)
    bindSelf(*methodEnv, instanceObj, method);

    // 기존 환경 저장
    auto previousEnv = env_;

    // 메서드 환경으로 전환
    env_ = methodEnv;

    // 메서드 본문 실행. 예외로 나가더라도 환경을 되돌리고, 에러에는 "클래스.메서드" 프레임을 더한다
    const std::string frameName = classDef->className() + "." + memberAccess->memberName();
    FunctionLoopScope loopScope(loopDepth_);
    const ast::Statement* callerStatement = currentStatement_;
    Value result = Value::createNull();
    std::exception_ptr pending;
    try
    {
        result = eval(method->body());
    }
    catch (const ReturnValue& returnVal)
    {
        result = returnVal.getValue();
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
        leaveScope(methodEnv);
        std::rethrow_exception(pending);
    }
    currentStatement_ = callerStatement;

    // 환경 복원
    env_ = previousEnv;
    leaveScope(methodEnv);

    return result;
}

void Evaluator::bindSelf(Environment& env, const Value& self, const std::shared_ptr<Function>& func)
{
    auto instance = self.asClassInstance();
    if (instance->isSuperProxy())
    {
        instance = instance->target();
    }
    env.set("자신", Value::createClassInstance(instance));
    if (func && func->superClassDef())
    {
        env.set("상위", Value::createClassInstance(std::make_shared<ClassInstance>(func->superClassDef(), instance)));
    }
}

Value Evaluator::callSuperConstructor(const Value& proxy, const std::vector<Value>& args)
{
    auto parent = proxy.asClassInstance()->classDef();
    auto ctor = parent->constructor();
    if (!ctor)
    {
        if (!args.empty())
        {
            throw error::ArgumentError("부모 클래스 " + parent->className() + " 에는 생성자가 없어 인자를 받을 수 없습니다");
        }
        return Value::createNull();
    }
    if (args.size() != ctor->parameters().size())
    {
        throw error::ArgumentError(
            "생성자 인자 개수가 일치하지 않습니다: 필요 " + std::to_string(ctor->parameters().size()) + "개, " +
            "전달 " + std::to_string(args.size()) + "개"
        );
    }
    auto ctorEnv = std::make_shared<Environment>(ctor->closure());
    for (size_t i = 0; i < ctor->parameters().size(); ++i)
    {
        ctorEnv->set(ctor->parameters()[i], args[i]);
    }
    bindSelf(*ctorEnv, proxy, ctor);
    runBody(ctor->body(), std::move(ctorEnv));
    return Value::createNull();
}

/**
 * @brief 클래스 생성자 호출
 */
Value Evaluator::evalConstructorCall(
    std::shared_ptr<Function> func,
    const std::vector<Value>& args
)
{
    return constructInstance(func, args);
}

Value Evaluator::constructInstance(const std::shared_ptr<Function>& func, const std::vector<Value>& args)
{
    auto classDef = func->classDef();
    auto instance = std::make_shared<ClassInstance>(classDef);

    // 생성자가 있으면 실행
    if (classDef->constructor())
    {
        auto ctor = classDef->constructor();

        // 매개변수 개수 확인
        if (args.size() != ctor->parameters().size())
        {
            throw error::ArgumentError(
                "생성자 인자 개수가 일치하지 않습니다: 필요 " + std::to_string(ctor->parameters().size()) + "개, " +
                "전달 " + std::to_string(args.size()) + "개"
            );
        }

        // 새로운 환경 생성 (생성자의 클로저 기반)
        auto ctorEnv = std::make_shared<Environment>(ctor->closure());

        // 매개변수 바인딩
        for (size_t i = 0; i < ctor->parameters().size(); ++i)
        {
            ctorEnv->set(ctor->parameters()[i], args[i]);
        }

        // '자신' 과 '상위' 를 바인딩
        bindSelf(*ctorEnv, Value::createClassInstance(instance), ctor);

        // 생성자 본문 실행 (생성자에서 return 은 무시한다). 에러에는 "클래스.생성자" 프레임을 더한다
        const ast::Statement* callerStatement = currentStatement_;
        std::exception_ptr pending;
        try
        {
            runBody(ctor->body(), std::move(ctorEnv));
        }
        catch (error::KingSejongError& error)
        {
            addStackFrame(error, classDef->className() + ".생성자");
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
        currentStatement_ = callerStatement;
    }

    return Value::createClassInstance(instance);
}

// ============================================================================
// Phase 7.1: 클래스 시스템
// ============================================================================

Value Evaluator::evalMemberAccessExpression(ast::MemberAccessExpression* expr)
{
    Value obj = eval(const_cast<ast::Expression*>(expr->object()));
    return memberValue(obj, expr->memberName());
}

Value Evaluator::memberValue(const Value& object, const std::string& name)
{
    if (!object.isClassInstance())
    {
        throw error::RuntimeError("필드 접근은 클래스 인스턴스에만 가능합니다");
    }
    return object.asClassInstance()->getField(name);
}

void Evaluator::assignMember(const Value& object, const std::string& name, const Value& value)
{
    if (!object.isClassInstance())
    {
        throw error::RuntimeError("필드 접근은 클래스 인스턴스에만 가능합니다");
    }
    object.asClassInstance()->setField(name, value);
}

Value Evaluator::evalThisExpression(ast::ThisExpression* /* expr */)
{
    // 환경에서 "자신" 변수 조회
    return env_->get("자신");
}

Value Evaluator::evalClassStatement(ast::ClassStatement* stmt)
{
    env_->set(stmt->className(), makeClass(stmt, env_));
    return Value::createNull();
}

Value Evaluator::makeClass(const ast::ClassStatement* stmt, const std::shared_ptr<Environment>& env)
{
    // 필드 이름 추출
    std::vector<std::string> fieldNames;
    for (const auto& field : stmt->fields())
    {
        fieldNames.push_back(field->fieldName());
    }

    // 메서드 추출 (클로저는 클래스를 정의한 환경)
    std::unordered_map<std::string, std::shared_ptr<Function>> methods;
    for (const auto& method : stmt->methods())
    {
        std::vector<std::string> params;
        for (const auto& param : method->parameters())
        {
            params.push_back(param.name);
        }

        auto methodFunc = std::make_shared<Function>(
            params,
            const_cast<ast::BlockStatement*>(method->body()),
            env
        );

        methods[method->methodName()] = methodFunc;
    }

    // 생성자 추출
    std::shared_ptr<Function> constructor = nullptr;
    if (stmt->constructor())
    {
        std::vector<std::string> params;
        for (const auto& param : stmt->constructor()->parameters())
        {
            params.push_back(param.name);
        }

        constructor = std::make_shared<Function>(
            params,
            const_cast<ast::BlockStatement*>(stmt->constructor()->body()),
            env
        );
    }

    // 상속: 부모 클래스의 필드·메서드·생성자를 정의 시점에 물려받는다. 자식이 같은 이름을 정의하면
    // 자식 것이 이긴다. 부모 메서드는 부모를 정의한 환경을 클로저로 그대로 쓴다
    if (!stmt->superClass().empty())
    {
        std::shared_ptr<ClassDefinition> parent;
        if (env->existsInChain(stmt->superClass()))
        {
            Value parentValue = env->get(stmt->superClass());
            if (parentValue.isFunction() && parentValue.asFunction()->classDef())
            {
                parent = parentValue.asFunction()->classDef();
            }
        }
        if (!parent)
        {
            throw std::runtime_error("부모 클래스를 찾을 수 없습니다: " + stmt->superClass());
        }

        // 이 클래스에서 정의한 메서드·생성자의 '상위' 는 부모를 가리킨다 (물려받은 것은 원래 값을 지킨다)
        for (const auto& method : stmt->methods())
        {
            methods[method->methodName()]->setSuperClassDef(parent);
        }
        if (constructor)
        {
            constructor->setSuperClassDef(parent);
        }

        std::vector<std::string> inheritedFields = parent->fieldNames();
        for (const auto& name : fieldNames)
        {
            if (std::find(inheritedFields.begin(), inheritedFields.end(), name) == inheritedFields.end())
            {
                inheritedFields.push_back(name);
            }
        }
        fieldNames = std::move(inheritedFields);

        for (const auto& [name, method] : parent->methods())
        {
            methods.emplace(name, method);  // 자식이 이미 정의한 이름은 그대로 둔다
        }
        if (!constructor)
        {
            constructor = parent->constructor();
        }
    }

    // ClassDefinition 생성
    auto classDef = std::make_shared<ClassDefinition>(
        stmt->className(),
        fieldNames,
        methods,
        constructor,
        stmt->superClass()
    );

    // 클래스 이름은 생성자 함수처럼 등록된다: 호출하면 인스턴스가 만들어진다
    auto constructorFunc = std::make_shared<Function>(
        std::vector<std::string>{},  // 매개변수 없음 (향후 확장)
        nullptr,  // body는 null
        env,
        true   // isBuiltin = true (특수 처리)
    );
    constructorFunc->setClassDef(classDef);
    return Value::createFunction(constructorFunc);
}

} // namespace evaluator
} // namespace kingsejong
