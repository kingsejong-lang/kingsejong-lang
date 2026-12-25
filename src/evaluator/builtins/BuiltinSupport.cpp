/**
 * @file BuiltinSupport.cpp
 * @brief 내장 함수가 함께 쓰는 값 변환 도움 함수
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "evaluator/builtins/BuiltinSupport.h"
#include "common/CheckedInt.h"
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <stdexcept>
#include <system_error>

namespace kingsejong {
namespace evaluator {
namespace builtins {

// ============================================================================
// 내장 함수 구현
// ============================================================================

/**
 * @brief 실수를 정수로 바꾼다. 정수 범위 밖이거나 NaN 이면 실행 오류 (범위 밖 변환은 C++ 에서 정의되지 않은 동작)
 */
Value floatToInteger(double value, const std::string& functionName)
{
    if (!common::fitsInInt64(value))
    {
        throw std::runtime_error(functionName + "() 함수: 실수 " + Value::createFloat(value).toString() +
                                 " 은(는) 정수 범위를 벗어납니다");
    }
    return Value::createInteger(static_cast<int64_t>(value));
}

/// 앞뒤의 ASCII 공백(공백, 탭, 줄바꿈 등)을 지운다
std::string trimAsciiSpace(const std::string& text)
{
    const char* spaces = " \t\n\v\f\r";
    size_t begin = text.find_first_not_of(spaces);
    if (begin == std::string::npos) return "";
    size_t end = text.find_last_not_of(spaces);
    return text.substr(begin, end - begin + 1);
}

/// 텍스트 전체가 [+-]?숫자들 이면 true. 64비트를 넘으면 outOfRange 를 켜고 false
bool parseWholeInteger(const std::string& text, int64_t& value, bool& outOfRange)
{
    outOfRange = false;
    size_t start = (!text.empty() && text[0] == '+') ? 1 : 0;  // from_chars 는 '+' 를 받지 않는다
    if (start == text.size() || (start == 1 && text.size() > 1 && text[1] == '-')) return false;
    const char* first = text.data() + start;
    const char* last = text.data() + text.size();
    auto result = std::from_chars(first, last, value);
    if (result.ptr != last) return false;
    if (result.ec == std::errc::result_out_of_range)
    {
        outOfRange = true;
        return false;
    }
    return result.ec == std::errc();
}

/// 텍스트 전체가 10진 실수 모양(3.14, -1e-3, .5, inf, nan)이면 true. 16진수와 무한대로 넘치는 값은 false
bool parseWholeFloat(const std::string& text, double& value)
{
    if (text.empty() || text.find_first_of("xX") != std::string::npos) return false;
    char* end = nullptr;
    errno = 0;
    value = std::strtod(text.c_str(), &end);
    if (end != text.c_str() + text.size()) return false;
    // 비정규 수로 작아지는 값(ERANGE)은 받고, 무한대가 되는 값만 거부한다
    return !(errno == ERANGE && std::isinf(value));
}

} // namespace builtins
} // namespace evaluator
} // namespace kingsejong
