/**
 * @file EvaluatorPatterns.cpp
 * @brief 평가기의 패턴 매칭: 패턴 맞추기와 가드
 */

#include "evaluator/Evaluator.h"
#include <exception>

namespace kingsejong {
namespace evaluator {

bool Evaluator::isLiteralNode(const ast::Expression* expr)
{
    if (!expr) return false;
    switch (expr->type())
    {
        case ast::NodeType::INTEGER_LITERAL:
        case ast::NodeType::FLOAT_LITERAL:
        case ast::NodeType::STRING_LITERAL:
        case ast::NodeType::BOOLEAN_LITERAL:
            return true;
        default:
            return false;
    }
}

Value Evaluator::literalValue(const ast::Expression* expr)
{
    if (expr)
    {
        switch (expr->type())
        {
            case ast::NodeType::INTEGER_LITERAL:
                return Value::createInteger(static_cast<const ast::IntegerLiteral*>(expr)->value());
            case ast::NodeType::FLOAT_LITERAL:
                return Value::createFloat(static_cast<const ast::FloatLiteral*>(expr)->value());
            case ast::NodeType::STRING_LITERAL:
                return Value::createString(static_cast<const ast::StringLiteral*>(expr)->value());
            case ast::NodeType::BOOLEAN_LITERAL:
                return Value::createBoolean(static_cast<const ast::BooleanLiteral*>(expr)->value());
            default:
                break;
        }
    }
    throw error::RuntimeError("패턴 리터럴이 아닙니다: " + (expr ? expr->toString() : std::string("(없음)")));
}

bool Evaluator::matchPattern(const ast::Pattern* pattern, const Value& value, Environment& bindings,
                             const PatternLiteral& literal)
{
    if (!pattern)
    {
        return false;
    }

    switch (pattern->type())
    {
        case ast::NodeType::LITERAL_PATTERN:
        {
            Value expected = literal(static_cast<const ast::LiteralPattern*>(pattern)->value());
            if (value.getType() != expected.getType())
            {
                return false;
            }
            switch (value.getType())
            {
                case types::TypeKind::INTEGER: return value.asInteger() == expected.asInteger();
                case types::TypeKind::FLOAT:   return value.asFloat() == expected.asFloat();
                case types::TypeKind::STRING:  return value.asString() == expected.asString();
                case types::TypeKind::BOOLEAN: return value.asBoolean() == expected.asBoolean();
                default:                       return false;
            }
        }

        case ast::NodeType::WILDCARD_PATTERN:
            return true;

        case ast::NodeType::BINDING_PATTERN:
            bindings.set(static_cast<const ast::BindingPattern*>(pattern)->name(), value);
            return true;

        case ast::NodeType::ARRAY_PATTERN:
        {
            if (!value.isArray())
            {
                return false;
            }
            auto arrayPattern = static_cast<const ast::ArrayPattern*>(pattern);
            const auto& elements = arrayPattern->elements();
            const auto& array = value.asArray();
            bool hasRest = !arrayPattern->rest().empty();

            if (hasRest ? array.size() < elements.size() : array.size() != elements.size())
            {
                return false;
            }
            for (size_t i = 0; i < elements.size(); i++)
            {
                if (!matchPattern(elements[i].get(), array[i], bindings, literal))
                {
                    return false;
                }
            }
            if (hasRest)
            {
                std::vector<Value> rest(array.begin() + static_cast<std::ptrdiff_t>(elements.size()), array.end());
                bindings.set(arrayPattern->rest(), Value::createArray(rest));
            }
            return true;
        }

        default:
            return false;
    }
}

Value Evaluator::evalMatchExpression(ast::MatchExpression* node)
{
    Value matchValue = eval(const_cast<ast::Expression*>(node->value()));
    PatternLiteral literal = [this](const ast::Expression* expr) {
        return eval(const_cast<ast::Expression*>(expr));
    };

    for (const auto& matchCase : node->cases())
    {
        auto caseEnv = std::make_shared<Environment>(env_);
        bool matched = matchPattern(matchCase.pattern(), matchValue, *caseEnv, literal);

        if (matched)
        {
            if (matchCase.guard())
            {
                auto prevEnv = env_;
                env_ = caseEnv;
                Value guardResult = eval(const_cast<ast::Expression*>(matchCase.guard()));
                env_ = prevEnv;

                if (!conditionValue(guardResult))
                {
                    continue;
                }
            }

            auto prevEnv = env_;
            env_ = caseEnv;
            Value result;
            std::exception_ptr pending;
            try
            {
                result = eval(const_cast<ast::Expression*>(matchCase.body()));
            }
            catch (...)
            {
                pending = std::current_exception();
            }
            if (pending)
            {
                env_ = prevEnv;
                leaveScope(caseEnv);
                std::rethrow_exception(pending);
            }
            env_ = prevEnv;
            leaveScope(caseEnv);
            return result;
        }
    }

    throw error::RuntimeError("매칭되는 패턴이 없습니다");
}

} // namespace evaluator
} // namespace kingsejong
