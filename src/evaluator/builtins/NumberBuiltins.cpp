/**
 * @file NumberBuiltins.cpp
 * @brief 숫자 변환과 수학 내장 함수
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "evaluator/builtins/BuiltinSupport.h"
#include "common/CheckedInt.h"
#include <cmath>
#include <stdexcept>

namespace kingsejong {
namespace evaluator {
namespace builtins {

// ============================================================================
// 타입 변환 함수
// ============================================================================

/**
 * @brief 정수(값) - 값을 정수로 변환
 *
 * @param args 변환할 값 (1개)
 * @return 정수 값
 * @throws std::runtime_error 변환할 수 없는 타입인 경우
 */
static Value builtin_정수(const std::vector<Value>& args)
{
    if (args.size() != 1)
    {
        throw std::runtime_error("정수() 함수는 정확히 1개의 인자가 필요합니다");
    }

    const Value& arg = args[0];

    // 이미 정수면 그대로 반환
    if (arg.isInteger())
    {
        return arg;
    }

    // 실수를 정수로 변환
    if (arg.isFloat())
    {
        return floatToInteger(arg.asFloat(), "정수");
    }

    // 문자열을 정수로 변환. 앞뒤 공백만 허용하고 남는 글자가 있으면 오류다 ("12abc" 는 12 가 아니다).
    // 실수 모양("3.7", "1e3")은 실수로 읽어 소수점 아래를 버린다
    if (arg.isString())
    {
        std::string text = trimAsciiSpace(arg.asString());
        int64_t value = 0;
        bool outOfRange = false;
        if (parseWholeInteger(text, value, outOfRange))
        {
            return Value::createInteger(value);
        }
        double number = 0.0;
        if (!outOfRange && parseWholeFloat(text, number) && std::isfinite(number))
        {
            return floatToInteger(number, "정수");
        }
        throw std::runtime_error(outOfRange
            ? "문자열을 정수로 변환할 수 없습니다 (정수 범위를 벗어남): " + arg.asString()
            : "문자열을 정수로 변환할 수 없습니다: " + arg.asString());
    }

    // 불린을 정수로 변환 (참=1, 거짓=0)
    if (arg.isBoolean())
    {
        return Value::createInteger(arg.asBoolean() ? 1 : 0);
    }

    throw std::runtime_error("정수() 함수는 정수, 실수, 문자열, 논리 타입만 변환할 수 있습니다");
}

/**
 * @brief 실수(값) - 값을 실수로 변환
 *
 * @param args 변환할 값 (1개)
 * @return 실수 값
 * @throws std::runtime_error 변환할 수 없는 타입인 경우
 */
static Value builtin_실수(const std::vector<Value>& args)
{
    if (args.size() != 1)
    {
        throw std::runtime_error("실수() 함수는 정확히 1개의 인자가 필요합니다");
    }

    const Value& arg = args[0];

    // 이미 실수면 그대로 반환
    if (arg.isFloat())
    {
        return arg;
    }

    // 정수를 실수로 변환
    if (arg.isInteger())
    {
        return Value::createFloat(static_cast<double>(arg.asInteger()));
    }

    // 문자열을 실수로 변환. 앞뒤 공백만 허용하고 남는 글자가 있으면 오류다 ("3.5kg" 는 3.5 가 아니다)
    if (arg.isString())
    {
        double value = 0.0;
        if (parseWholeFloat(trimAsciiSpace(arg.asString()), value))
        {
            return Value::createFloat(value);
        }
        throw std::runtime_error("문자열을 실수로 변환할 수 없습니다: " + arg.asString());
    }

    // 불린을 실수로 변환 (참=1.0, 거짓=0.0)
    if (arg.isBoolean())
    {
        return Value::createFloat(arg.asBoolean() ? 1.0 : 0.0);
    }

    throw std::runtime_error("실수() 함수는 정수, 실수, 문자열, 논리 타입만 변환할 수 있습니다");
}

// ============================================================================
// 수학 함수
// ============================================================================

/**
 * @brief 반올림(실수) - 실수를 반올림
 *
 * Round half toward zero (절댓값이 작은 쪽으로):
 * - 2.5 → 3 (양수는 올림)
 * - -2.5 → -2 (음수는 내림)
 *
 * @param args 실수 값 (1개)
 * @return 반올림된 정수
 * @throws std::runtime_error 인자가 실수나 정수가 아닌 경우
 */
static Value builtin_반올림(const std::vector<Value>& args)
{
    if (args.size() != 1)
    {
        throw std::runtime_error("반올림() 함수는 정확히 1개의 인자가 필요합니다");
    }

    const Value& arg = args[0];

    if (arg.isInteger())
    {
        return arg;
    }

    if (arg.isFloat())
    {
        double value = arg.asFloat();
        // Round half up (toward positive infinity for .5):
        // floor(value + 0.5) works for both positive and negative
        // 2.5 → floor(3.0) = 3
        // -2.5 → floor(-2.0) = -2
        return floatToInteger(std::floor(value + 0.5), "반올림");
    }

    throw std::runtime_error("반올림() 함수의 인자는 정수 또는 실수여야 합니다");
}

/**
 * @brief 올림(실수) - 실수를 올림
 *
 * @param args 실수 값 (1개)
 * @return 올림된 정수
 * @throws std::runtime_error 인자가 실수나 정수가 아닌 경우
 */
static Value builtin_올림(const std::vector<Value>& args)
{
    if (args.size() != 1)
    {
        throw std::runtime_error("올림() 함수는 정확히 1개의 인자가 필요합니다");
    }

    const Value& arg = args[0];

    if (arg.isInteger())
    {
        return arg;
    }

    if (arg.isFloat())
    {
        return floatToInteger(std::ceil(arg.asFloat()), "올림");
    }

    throw std::runtime_error("올림() 함수의 인자는 정수 또는 실수여야 합니다");
}

/**
 * @brief 내림(실수) - 실수를 내림
 *
 * @param args 실수 값 (1개)
 * @return 내림된 정수
 * @throws std::runtime_error 인자가 실수나 정수가 아닌 경우
 */
static Value builtin_내림(const std::vector<Value>& args)
{
    if (args.size() != 1)
    {
        throw std::runtime_error("내림() 함수는 정확히 1개의 인자가 필요합니다");
    }

    const Value& arg = args[0];

    if (arg.isInteger())
    {
        return arg;
    }

    if (arg.isFloat())
    {
        return floatToInteger(std::floor(arg.asFloat()), "내림");
    }

    throw std::runtime_error("내림() 함수의 인자는 정수 또는 실수여야 합니다");
}

/**
 * @brief 절대값(수) - 절대값 반환
 *
 * @param args 수 값 (1개)
 * @return 절대값
 * @throws std::runtime_error 인자가 수가 아닌 경우
 */
static Value builtin_절대값(const std::vector<Value>& args)
{
    if (args.size() != 1)
    {
        throw std::runtime_error("절대값() 함수는 정확히 1개의 인자가 필요합니다");
    }

    const Value& arg = args[0];

    if (arg.isInteger())
    {
        int64_t value = arg.asInteger();
        if (common::negationOverflows(value))
        {
            throw std::runtime_error("절대값() 함수: 정수 최솟값의 절대값은 정수 범위를 벗어납니다");
        }
        return Value::createInteger(value < 0 ? -value : value);
    }

    if (arg.isFloat())
    {
        return Value::createFloat(std::abs(arg.asFloat()));
    }

    throw std::runtime_error("절대값() 함수의 인자는 정수 또는 실수여야 합니다");
}

/**
 * @brief 제곱근(수) - 제곱근 반환
 *
 * @param args 수 값 (1개)
 * @return 제곱근 (실수)
 * @throws std::runtime_error 인자가 수가 아니거나 음수인 경우
 */
static Value builtin_제곱근(const std::vector<Value>& args)
{
    if (args.size() != 1)
    {
        throw std::runtime_error("제곱근() 함수는 정확히 1개의 인자가 필요합니다");
    }

    const Value& arg = args[0];
    double value = 0.0;

    if (arg.isInteger())
    {
        value = static_cast<double>(arg.asInteger());
    }
    else if (arg.isFloat())
    {
        value = arg.asFloat();
    }
    else
    {
        throw std::runtime_error("제곱근() 함수의 인자는 정수 또는 실수여야 합니다");
    }

    if (value < 0.0)
    {
        throw std::runtime_error("제곱근() 함수의 인자는 음수가 아니어야 합니다");
    }

    return Value::createFloat(std::sqrt(value));
}

/**
 * @brief 제곱(수, 지수) - 거듭제곱 반환
 *
 * @param args 밑, 지수 (2개)
 * @return 거듭제곱 결과
 * @throws std::runtime_error 인자가 수가 아닌 경우
 */
static Value builtin_제곱(const std::vector<Value>& args)
{
    if (args.size() != 2)
    {
        throw std::runtime_error("제곱() 함수는 정확히 2개의 인자가 필요합니다");
    }

    // 정수 ** 음이 아닌 정수는 정수로 정확히 계산한다 (double 은 2^53 을 넘으면 정밀도를 잃고, 범위 밖 변환은 정의되지 않은 동작)
    if (args[0].isInteger() && args[1].isInteger() && args[1].asInteger() >= 0)
    {
        int64_t base = args[0].asInteger();
        int64_t exponent = args[1].asInteger();
        int64_t result = 1;
        while (exponent > 0)
        {
            if ((exponent & 1) && !common::checkedMul(result, base, result))
            {
                throw std::runtime_error("제곱() 함수: 결과가 정수 범위를 벗어납니다 (실수로 계산하려면 밑을 실수로 주세요)");
            }
            exponent >>= 1;
            if (exponent > 0 && !common::checkedMul(base, base, base))
            {
                throw std::runtime_error("제곱() 함수: 결과가 정수 범위를 벗어납니다 (실수로 계산하려면 밑을 실수로 주세요)");
            }
        }
        return Value::createInteger(result);
    }

    double base = 0.0;
    double exponent = 0.0;

    if (args[0].isInteger())
    {
        base = static_cast<double>(args[0].asInteger());
    }
    else if (args[0].isFloat())
    {
        base = args[0].asFloat();
    }
    else
    {
        throw std::runtime_error("제곱() 함수의 첫 번째 인자는 정수 또는 실수여야 합니다");
    }

    if (args[1].isInteger())
    {
        exponent = static_cast<double>(args[1].asInteger());
    }
    else if (args[1].isFloat())
    {
        exponent = args[1].asFloat();
    }
    else
    {
        throw std::runtime_error("제곱() 함수의 두 번째 인자는 정수 또는 실수여야 합니다");
    }

    return Value::createFloat(std::pow(base, exponent));
}

/**
 * @brief 감싸 도는 정수 연산의 공통 인자 검사. 두 인자 모두 정수여야 한다.
 */
static void requireTwoIntegers(const std::vector<Value>& args, const std::string& functionName)
{
    if (args.size() != 2)
    {
        throw std::runtime_error(functionName + "() 함수는 정확히 2개의 인자가 필요합니다");
    }
    if (!args[0].isInteger() || !args[1].isInteger())
    {
        throw std::runtime_error(functionName + "() 함수의 인자는 정수여야 합니다");
    }
}

/**
 * @brief 감싸더하기(a, b) - 64비트 2의 보수로 감싸 도는 덧셈
 *
 * 일반 + 는 넘치면 실행 오류다. 해시·체크섬처럼 넘쳐서 감싸 도는 것이 의도인 계산에 쓴다.
 * 예: 감싸더하기(9223372036854775807, 1) → -9223372036854775808
 */
static Value builtin_감싸더하기(const std::vector<Value>& args)
{
    requireTwoIntegers(args, "감싸더하기");
    return Value::createInteger(common::wrappingAdd(args[0].asInteger(), args[1].asInteger()));
}

/**
 * @brief 감싸빼기(a, b) - 64비트 2의 보수로 감싸 도는 뺄셈
 */
static Value builtin_감싸빼기(const std::vector<Value>& args)
{
    requireTwoIntegers(args, "감싸빼기");
    return Value::createInteger(common::wrappingSub(args[0].asInteger(), args[1].asInteger()));
}

/**
 * @brief 감싸곱하기(a, b) - 64비트 2의 보수로 감싸 도는 곱셈 (FNV 같은 해시의 곱셈)
 */
static Value builtin_감싸곱하기(const std::vector<Value>& args)
{
    requireTwoIntegers(args, "감싸곱하기");
    return Value::createInteger(common::wrappingMul(args[0].asInteger(), args[1].asInteger()));
}

void registerNumberBuiltins()
{
    // 타입 변환 함수
    Builtin::registerBuiltin("정수", builtin_정수);
    Builtin::registerBuiltin("실수", builtin_실수);

    // 수학 함수
    Builtin::registerBuiltin("반올림", builtin_반올림);
    Builtin::registerBuiltin("올림", builtin_올림);
    Builtin::registerBuiltin("내림", builtin_내림);
    Builtin::registerBuiltin("절대값", builtin_절대값);
    Builtin::registerBuiltin("제곱근", builtin_제곱근);
    Builtin::registerBuiltin("제곱", builtin_제곱);
    Builtin::registerBuiltin("감싸더하기", builtin_감싸더하기);
    Builtin::registerBuiltin("감싸빼기", builtin_감싸빼기);
    Builtin::registerBuiltin("감싸곱하기", builtin_감싸곱하기);
}

} // namespace builtins
} // namespace evaluator
} // namespace kingsejong
