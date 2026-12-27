/**
 * @file Value.cpp
 * @brief KingSejong 언어 런타임 값 구현
 * @author KingSejong Team
 * @date 2025-11-07
 */

#include "runtime/Value.h"
#include "runtime/ContainerStorage.h"
#include "runtime/ContainerText.h"
#include "../error/Error.h"
#include "../types/Type.h"
#include "lexer/JosaRecognizer.h"
#include "common/FloatFormat.h"
#include <sstream>
#include <cmath>
#include <functional>
#include <unordered_set>

namespace kingsejong {
namespace evaluator {

// ============================================================================
// 생성자
// ============================================================================

Value::Value()
    : type_(types::TypeKind::NULL_TYPE)
    , data_(nullptr)
{
}

ClassInstance::ClassInstance(std::shared_ptr<ClassDefinition> classDef)
    : classDef_(std::move(classDef))
{
    // 필드 초기화 (모두 null로)
    for (const auto& fieldName : classDef_->fieldNames())
    {
        fields_[fieldName] = Value::createNull();
    }
}

ClassInstance::ClassInstance(std::shared_ptr<ClassDefinition> classDef, std::shared_ptr<ClassInstance> target)
    : classDef_(std::move(classDef))
    , target_(std::move(target))
{
}

Value ClassInstance::getField(const std::string& fieldName) const
{
    if (target_)
    {
        return target_->getField(fieldName);
    }
    auto it = fields_.find(fieldName);
    if (it != fields_.end())
    {
        return it->second;
    }
    throw std::runtime_error("필드 '" + fieldName + "'" + lexer::JosaRecognizer::selectOrBoth(fieldName, lexer::JosaRecognizer::JosaType::I_GA) + " 존재하지 않습니다.");
}

void ClassInstance::setField(const std::string& fieldName, const Value& value)
{
    if (target_)
    {
        target_->setField(fieldName, value);
        return;
    }
    if (fields_.find(fieldName) != fields_.end())
    {
        fields_[fieldName] = value;
    }
    else
    {
        throw std::runtime_error("필드 '" + fieldName + "'" + lexer::JosaRecognizer::selectOrBoth(fieldName, lexer::JosaRecognizer::JosaType::I_GA) + " 존재하지 않습니다.");
    }
}

const std::unordered_map<std::string, Value>& ClassInstance::fields() const
{
    if (target_)
    {
        return target_->fields();
    }
    return fields_;
}

// ============================================================================
// 소멸자
// ============================================================================

Function::~Function()
{
    DeferredRelease release;
    release.take(closure_);
    release.take(classDef_);
    release.take(superClassDef_);
}

ClassInstance::~ClassInstance()
{
    DeferredRelease release;
    for (auto& [name, value] : fields_)
    {
        release.take(value);
    }
    release.take(classDef_);
    release.take(target_);
}

Promise::~Promise()
{
    DeferredRelease release;
    release.take(value_);
}

// ============================================================================
// 정적 생성 함수
// ============================================================================

Value Value::createInteger(int64_t val)
{
    Value v;
    v.type_ = types::TypeKind::INTEGER;
    v.data_ = val;
    return v;
}

Value Value::createFloat(double val)
{
    Value v;
    v.type_ = types::TypeKind::FLOAT;
    v.data_ = val;
    return v;
}

Value Value::createString(const std::string& val)
{
    Value v;
    v.type_ = types::TypeKind::STRING;
    v.data_ = val;
    return v;
}

Value Value::createBoolean(bool val)
{
    Value v;
    v.type_ = types::TypeKind::BOOLEAN;
    v.data_ = val;
    return v;
}

Value Value::createNull()
{
    Value v;
    v.type_ = types::TypeKind::NULL_TYPE;
    v.data_ = nullptr;
    return v;
}

Value Value::createFunction(std::shared_ptr<Function> func)
{
    Value v;
    v.type_ = types::TypeKind::FUNCTION;
    v.data_ = func;
    return v;
}

Value Value::createBuiltinFunction(Value::BuiltinFn func)
{
    Value v;
    v.type_ = types::TypeKind::BUILTIN_FUNCTION;
    v.data_ = func;
    return v;
}

Value Value::createArray(const std::vector<Value>& elements)
{
    Value v;
    v.type_ = types::TypeKind::ARRAY;
    v.data_ = std::shared_ptr<std::vector<Value>>(std::make_shared<ArrayStorage>(elements));
    return v;
}

Value Value::createDictionary(const std::unordered_map<std::string, Value>& dict)
{
    Value v;
    v.type_ = types::TypeKind::DICTIONARY;
    v.data_ = std::shared_ptr<std::unordered_map<std::string, Value>>(std::make_shared<DictStorage>(dict));
    return v;
}

Value Value::createError(const std::string& message, const std::string& type)
{
    Value v;
    v.type_ = types::TypeKind::ERROR;
    v.data_ = std::make_shared<ErrorObject>(message, type);
    return v;
}

Value Value::createClassInstance(std::shared_ptr<ClassInstance> instance)
{
    Value v;
    v.type_ = types::TypeKind::CLASS;
    v.data_ = instance;
    return v;
}

Value Value::createPromise(std::shared_ptr<Promise> promise)
{
    Value v;
    v.type_ = types::TypeKind::PROMISE;
    v.data_ = promise;
    return v;
}

// ============================================================================
// 타입 변환 및 접근
// ============================================================================

int64_t Value::asInteger() const
{
    if (!isInteger())
    {
        throw error::TypeError("값이 정수 타입이 아닙니다. 실제 타입: " + types::Type::typeKindToString(type_));
    }
    return std::get<int64_t>(data_);
}

double Value::asFloat() const
{
    if (!isFloat())
    {
        throw error::TypeError("값이 실수 타입이 아닙니다. 실제 타입: " + types::Type::typeKindToString(type_));
    }
    return std::get<double>(data_);
}

std::string Value::asString() const
{
    if (!isString())
    {
        throw error::TypeError("값이 문자열 타입이 아닙니다. 실제 타입: " + types::Type::typeKindToString(type_));
    }
    return std::get<std::string>(data_);
}

bool Value::asBoolean() const
{
    if (!isBoolean())
    {
        throw error::TypeError("값이 논리 타입이 아닙니다. 실제 타입: " + types::Type::typeKindToString(type_));
    }
    return std::get<bool>(data_);
}

std::shared_ptr<Function> Value::asFunction() const
{
    if (!isFunction())
    {
        throw error::TypeError("값이 함수 타입이 아닙니다. 실제 타입: " + types::Type::typeKindToString(type_));
    }
    return std::get<std::shared_ptr<Function>>(data_);
}

Value::BuiltinFn Value::asBuiltinFunction() const
{
    if (!isBuiltinFunction())
    {
        throw error::TypeError("값이 내장 함수 타입이 아닙니다. 실제 타입: " + types::Type::typeKindToString(type_));
    }
    return std::get<Value::BuiltinFn>(data_);
}

std::vector<Value>& Value::asArray()
{
    if (!isArray())
    {
        throw error::TypeError("값이 배열 타입이 아닙니다. 실제 타입: " + types::Type::typeKindToString(type_));
    }
    return *std::get<std::shared_ptr<std::vector<Value>>>(data_);
}

const std::vector<Value>& Value::asArray() const
{
    if (!isArray())
    {
        throw error::TypeError("값이 배열 타입이 아닙니다. 실제 타입: " + types::Type::typeKindToString(type_));
    }
    return *std::get<std::shared_ptr<std::vector<Value>>>(data_);
}

std::unordered_map<std::string, Value>& Value::asDictionary()
{
    if (!isDictionary())
    {
        throw error::TypeError("값이 딕셔너리 타입이 아닙니다. 실제 타입: " + types::Type::typeKindToString(type_));
    }
    return *std::get<std::shared_ptr<std::unordered_map<std::string, Value>>>(data_);
}

const std::unordered_map<std::string, Value>& Value::asDictionary() const
{
    if (!isDictionary())
    {
        throw error::TypeError("값이 딕셔너리 타입이 아닙니다. 실제 타입: " + types::Type::typeKindToString(type_));
    }
    return *std::get<std::shared_ptr<std::unordered_map<std::string, Value>>>(data_);
}

std::shared_ptr<ErrorObject> Value::asError() const
{
    if (!isError())
    {
        throw std::runtime_error("값이 에러 타입이 아닙니다. 실제 타입: " + types::Type::typeKindToString(type_));
    }
    return std::get<std::shared_ptr<ErrorObject>>(data_);
}

std::shared_ptr<ClassInstance> Value::asClassInstance() const
{
    if (!isClassInstance())
    {
        throw error::TypeError("값이 클래스 인스턴스 타입이 아닙니다. 실제 타입: " + types::Type::typeKindToString(type_));
    }
    return std::get<std::shared_ptr<ClassInstance>>(data_);
}

std::shared_ptr<Promise> Value::asPromise() const
{
    if (!isPromise())
    {
        throw error::TypeError("값이 프로미스 타입이 아닙니다. 실제 타입: " + types::Type::typeKindToString(type_));
    }
    return std::get<std::shared_ptr<Promise>>(data_);
}

// ============================================================================
// 문자열 변환
// ============================================================================

std::string Value::toString() const
{
    switch (type_)
    {
        case types::TypeKind::INTEGER:
            return std::to_string(std::get<int64_t>(data_));

        case types::TypeKind::FLOAT:
            return common::formatFloat(std::get<double>(data_));

        case types::TypeKind::STRING:
            return std::get<std::string>(data_);

        case types::TypeKind::BOOLEAN:
            return std::get<bool>(data_) ? "참" : "거짓";

        case types::TypeKind::NULL_TYPE:
            return "없음";

        case types::TypeKind::FUNCTION:
        {
            auto func = std::get<std::shared_ptr<Function>>(data_);
            return "함수(" + std::to_string(func->parameters().size()) + " 매개변수)";
        }

        case types::TypeKind::BUILTIN_FUNCTION:
            return "[내장함수]";

        case types::TypeKind::ARRAY:
        case types::TypeKind::DICTIONARY:
            return containerText(*this);

        case types::TypeKind::ERROR:
        {
            auto err = std::get<std::shared_ptr<ErrorObject>>(data_);
            return err->type() + ": " + err->message();
        }

        case types::TypeKind::CLASS:
        {
            auto instance = std::get<std::shared_ptr<ClassInstance>>(data_);
            return instance->classDef()->className() + " 인스턴스";
        }

        case types::TypeKind::PROMISE:
        {
            auto promise = std::get<std::shared_ptr<Promise>>(data_);
            return promise->isSettled() ? containerText(*this) : "프로미스<대기중>";
        }

        default:
            return "<unknown value>";
    }
}

// ============================================================================
// 참/거짓 판별
// ============================================================================

bool Value::isTruthy() const
{
    switch (type_)
    {
        case types::TypeKind::BOOLEAN:
            return std::get<bool>(data_);

        case types::TypeKind::NULL_TYPE:
            return false;

        case types::TypeKind::INTEGER:
            return std::get<int64_t>(data_) != 0;

        case types::TypeKind::FLOAT:
            return std::get<double>(data_) != 0.0;

        case types::TypeKind::STRING:
            return !std::get<std::string>(data_).empty();

        case types::TypeKind::ARRAY:
        {
            auto arr = std::get<std::shared_ptr<std::vector<Value>>>(data_);
            return !arr->empty();
        }

        case types::TypeKind::DICTIONARY:
        {
            auto dict = std::get<std::shared_ptr<std::unordered_map<std::string, Value>>>(data_);
            return !dict->empty();
        }

        case types::TypeKind::ERROR:
            return false;  // 에러는 항상 거짓

        default:
            return true;
    }
}

// ============================================================================
// 값 비교
// ============================================================================

namespace
{
/// 컨테이너가 아닌 두 값을 비교한다
bool scalarEquals(const Value& a, const Value& b)
{
    // 정수와 실수는 수의 크기로 비교한다 (lessThan 과 같은 규칙, 1 == 1.0)
    if ((a.isInteger() && b.isFloat()) || (a.isFloat() && b.isInteger()))
    {
        double x = a.isInteger() ? static_cast<double>(a.asInteger()) : a.asFloat();
        double y = b.isInteger() ? static_cast<double>(b.asInteger()) : b.asFloat();
        return x == y;
    }

    // 타입이 다르면 false
    if (a.getType() != b.getType())
    {
        return false;
    }

    switch (a.getType())
    {
        case types::TypeKind::INTEGER:
            return a.asInteger() == b.asInteger();

        case types::TypeKind::FLOAT:
        {
            return a.asFloat() == b.asFloat();
        }

        case types::TypeKind::STRING:
            return a.asString() == b.asString();

        case types::TypeKind::BOOLEAN:
            return a.asBoolean() == b.asBoolean();

        case types::TypeKind::NULL_TYPE:
            return true;  // null == null

        case types::TypeKind::ERROR:
        {
            auto err1 = a.asError();
            auto err2 = b.asError();
            return err1->message() == err2->message() && err1->type() == err2->type();
        }

        // 함수, 인스턴스, 프로미스는 같은 객체일 때만 같다
        case types::TypeKind::FUNCTION:
            return a.asFunction() == b.asFunction();

        case types::TypeKind::CLASS:
            return a.asClassInstance() == b.asClassInstance();

        case types::TypeKind::PROMISE:
            return a.asPromise() == b.asPromise();

        default:
            return false;
    }
}

struct AddressPairHash
{
    size_t operator()(const std::pair<const void*, const void*>& pair) const
    {
        const size_t first = std::hash<const void*>{}(pair.first);
        const size_t second = std::hash<const void*>{}(pair.second);
        return first ^ (second + 0x9e3779b9u + (first << 6) + (first >> 2));
    }
};

/**
 * @brief 두 값을 앞에서부터 비교한다. 배열과 딕셔너리는 내용으로 비교한다
 *
 * 열어 둔 컨테이너 쌍을 프레임으로 쌓고 맨 위 프레임의 다음 요소를 하나씩 비교하므로, 중첩 깊이만큼
 * 네이티브 스택을 쓰지 않고 다른 값을 만나면 바로 끝난다.
 */
class ValueComparison
{
public:
    bool equal(const Value& a, const Value& b)
    {
        if (!compare(a, b))
        {
            return false;
        }
        while (!frames_.empty())
        {
            if (!advance())
            {
                return false;
            }
        }
        return true;
    }

private:
    using Array = std::vector<Value>;
    using Dict = std::unordered_map<std::string, Value>;

    /// 비교하는 중인 컨테이너 쌍. 배열이나 딕셔너리 가운데 한쪽만 채운다
    struct Frame
    {
        Frame(const Array& a, const Array& b) : arrayA(&a), arrayB(&b) {}
        Frame(const Dict& a, const Dict& b) : dictA(&a), dictB(&b), entry(a.begin()) {}

        const Array* arrayA = nullptr;
        const Array* arrayB = nullptr;
        size_t index = 0;               ///< 다음에 비교할 요소 번호
        const Dict* dictA = nullptr;
        const Dict* dictB = nullptr;
        Dict::const_iterator entry{};   ///< 다음에 비교할 dictA 의 항목
    };

    /// 이만큼 여는 동안은 만난 쌍을 적지 않는다. 작은 값의 비교가 해시 집합의 비용을 내지 않는다
    static constexpr size_t kUnrecordedOpens = 64;

    std::vector<Frame> frames_;
    size_t openCount_ = 0;
    std::unordered_set<std::pair<const void*, const void*>, AddressPairHash> opened_;  ///< 이미 연 쌍

    /// 원시 값이면 바로 비교하고, 같은 종류의 컨테이너면 연다. 다르다고 밝혀지면 false
    bool compare(const Value& a, const Value& b)
    {
        if (a.isArray() && b.isArray())
        {
            return open(a.asArray(), b.asArray());
        }
        if (a.isDictionary() && b.isDictionary())
        {
            return open(a.asDictionary(), b.asDictionary());
        }
        return scalarEquals(a, b);
    }

    template <typename Container>
    bool open(const Container& a, const Container& b)
    {
        // 같은 컨테이너는 안을 보지 않고 참이다 (NaN 이 들어 있어도)
        if (&a == &b)
        {
            return true;
        }
        if (a.size() != b.size())
        {
            return false;
        }
        if (a.empty())
        {
            return true;
        }
        // 이미 연 쌍은 같다고 본다. 다르면 그 쌍을 비교하는 쪽이 끝낸다. 순환은 적기 시작한 뒤에 끊긴다
        if (openCount_ >= kUnrecordedOpens && !opened_.emplace(&a, &b).second)
        {
            return true;
        }
        ++openCount_;
        frames_.emplace_back(a, b);
        return true;
    }

    /// 맨 위 쌍의 남은 요소를 비교한다. 안쪽 쌍을 열면 멈추고, 다 비교했으면 닫는다. 다르면 false
    bool advance()
    {
        const size_t depth = frames_.size();
        Frame& frame = frames_.back();
        // 안쪽 쌍을 열면 frame 이 무효가 되므로 위치를 먼저 옮기고, 열었으면 바로 돌아간다
        if (frame.arrayA)
        {
            while (frame.index < frame.arrayA->size())
            {
                const size_t index = frame.index++;
                if (!compare((*frame.arrayA)[index], (*frame.arrayB)[index]))
                {
                    return false;
                }
                if (frames_.size() > depth)
                {
                    return true;
                }
            }
        }
        else
        {
            while (frame.entry != frame.dictA->end())
            {
                const auto& [key, value] = *frame.entry++;
                const auto other = frame.dictB->find(key);
                if (other == frame.dictB->end() || !compare(value, other->second))
                {
                    return false;
                }
                if (frames_.size() > depth)
                {
                    return true;
                }
            }
        }
        frames_.pop_back();
        return true;
    }
};
} // namespace

bool Value::equals(const Value& other) const
{
    // 배열도 딕셔너리도 아니면 프레임을 준비할 필요가 없다
    if (!isArray() && !isDictionary())
    {
        return scalarEquals(*this, other);
    }
    return ValueComparison().equal(*this, other);
}

bool Value::lessThan(const Value& other) const
{
    // 정수와 실수 간 비교 지원
    if (isInteger() && other.isFloat())
    {
        return static_cast<double>(asInteger()) < other.asFloat();
    }
    if (isFloat() && other.isInteger())
    {
        return asFloat() < static_cast<double>(other.asInteger());
    }

    // 타입이 같아야 비교 가능
    if (type_ != other.type_)
    {
        throw error::TypeError("서로 다른 타입의 값을 비교할 수 없습니다: " +
                               types::Type::typeKindToString(type_) + " < " +
                               types::Type::typeKindToString(other.type_));
    }

    switch (type_)
    {
        case types::TypeKind::INTEGER:
            return std::get<int64_t>(data_) < std::get<int64_t>(other.data_);

        case types::TypeKind::FLOAT:
            return std::get<double>(data_) < std::get<double>(other.data_);

        case types::TypeKind::STRING:
            return std::get<std::string>(data_) < std::get<std::string>(other.data_);

        default:
            throw error::TypeError("이 타입은 크기 비교를 지원하지 않습니다: " +
                                   types::Type::typeKindToString(type_));
    }
}

bool Value::greaterThan(const Value& other) const
{
    // 정수와 실수 간 비교 지원
    if (isInteger() && other.isFloat())
    {
        return static_cast<double>(asInteger()) > other.asFloat();
    }
    if (isFloat() && other.isInteger())
    {
        return asFloat() > static_cast<double>(other.asInteger());
    }

    // 타입이 같아야 비교 가능
    if (type_ != other.type_)
    {
        throw error::TypeError("서로 다른 타입의 값을 비교할 수 없습니다: " +
                               types::Type::typeKindToString(type_) + " > " +
                               types::Type::typeKindToString(other.type_));
    }

    switch (type_)
    {
        case types::TypeKind::INTEGER:
            return std::get<int64_t>(data_) > std::get<int64_t>(other.data_);

        case types::TypeKind::FLOAT:
            return std::get<double>(data_) > std::get<double>(other.data_);

        case types::TypeKind::STRING:
            return std::get<std::string>(data_) > std::get<std::string>(other.data_);

        default:
            throw error::TypeError("이 타입은 크기 비교를 지원하지 않습니다: " +
                                   types::Type::typeKindToString(type_));
    }
}

} // namespace evaluator
} // namespace kingsejong
