/**
 * @file StringBuiltins.cpp
 * @brief 문자열 내장 함수
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "evaluator/builtins/BuiltinSupport.h"
#include "common/UTF8Utils.h"
#include <stdexcept>

namespace kingsejong {
namespace evaluator {
namespace builtins {

/**
 * @brief 분리(문자열, 구분자) - 문자열을 구분자로 분리하여 배열 반환
 *
 * @param args 문자열, 구분자 (2개)
 * @return 분리된 문자열 배열
 * @throws std::runtime_error 인자 개수가 2개가 아니거나, 둘 다 문자열이 아닌 경우
 */
static Value builtin_분리(const std::vector<Value>& args)
{
    if (args.size() != 2)
    {
        throw std::runtime_error("분리() 함수는 정확히 2개의 인자가 필요합니다");
    }

    if (!args[0].isString() || !args[1].isString())
    {
        throw std::runtime_error("분리() 함수의 인자는 모두 문자열이어야 합니다");
    }

    const std::string& str = args[0].asString();
    const std::string& delimiter = args[1].asString();

    std::vector<Value> result;

    if (delimiter.empty())
    {
        // 구분자가 빈 문자열이면 각 문자를 분리
        for (size_t i = 0; i < str.length(); )
        {
            size_t charLen = common::getUTF8CharLength(static_cast<unsigned char>(str[i]));

            // 문자열 끝을 넘어가지 않도록 체크
            if (i + charLen > str.length())
            {
                charLen = str.length() - i;
            }

            result.push_back(Value::createString(str.substr(i, charLen)));
            i += charLen;
        }
    }
    else
    {
        // 구분자로 분리
        size_t start = 0;
        size_t end = str.find(delimiter);

        while (end != std::string::npos)
        {
            result.push_back(Value::createString(str.substr(start, end - start)));
            start = end + delimiter.length();
            end = str.find(delimiter, start);
        }

        result.push_back(Value::createString(str.substr(start)));
    }

    return Value::createArray(result);
}

/**
 * @brief 찾기(문자열, 패턴) - 문자열에서 패턴의 위치를 찾아 반환
 *
 * @param args 문자열, 패턴 (2개)
 * @return 찾은 위치 (0부터 시작), 없으면 -1
 * @throws std::runtime_error 인자 개수가 2개가 아니거나, 둘 다 문자열이 아닌 경우
 */
static Value builtin_찾기(const std::vector<Value>& args)
{
    if (args.size() != 2)
    {
        throw std::runtime_error("찾기() 함수는 정확히 2개의 인자가 필요합니다");
    }

    if (!args[0].isString() || !args[1].isString())
    {
        throw std::runtime_error("찾기() 함수의 인자는 모두 문자열이어야 합니다");
    }

    const std::string& str = args[0].asString();
    const std::string& pattern = args[1].asString();

    size_t pos = str.find(pattern);

    if (pos == std::string::npos)
    {
        return Value::createInteger(-1);
    }

    // UTF-8 문자 인덱스로 변환
    int64_t charIndex = 0;
    for (size_t i = 0; i < pos && i < str.length(); )
    {
        size_t charLen = common::getUTF8CharLength(static_cast<unsigned char>(str[i]));

        // 문자열 끝을 넘어가지 않도록 체크
        if (i + charLen > str.length())
        {
            charLen = str.length() - i;
        }

        i += charLen;
        charIndex++;
    }

    return Value::createInteger(charIndex);
}

/**
 * @brief 바꾸기(문자열, 이전, 이후) - 문자열에서 모든 '이전' 패턴을 '이후'로 치환
 *
 * @param args 문자열, 이전, 이후 (3개)
 * @return 치환된 문자열
 * @throws std::runtime_error 인자 개수가 3개가 아니거나, 모두 문자열이 아닌 경우
 */
static Value builtin_바꾸기(const std::vector<Value>& args)
{
    if (args.size() != 3)
    {
        throw std::runtime_error("바꾸기() 함수는 정확히 3개의 인자가 필요합니다");
    }

    if (!args[0].isString() || !args[1].isString() || !args[2].isString())
    {
        throw std::runtime_error("바꾸기() 함수의 인자는 모두 문자열이어야 합니다");
    }

    std::string result = args[0].asString();
    const std::string& oldStr = args[1].asString();
    const std::string& newStr = args[2].asString();

    if (oldStr.empty())
    {
        return Value::createString(result);
    }

    size_t pos = 0;
    while ((pos = result.find(oldStr, pos)) != std::string::npos)
    {
        result.replace(pos, oldStr.length(), newStr);
        pos += newStr.length();
    }

    return Value::createString(result);
}

/**
 * @brief 대문자(문자열) - 영문자를 대문자로 변환
 *
 * @param args 문자열 (1개)
 * @return 대문자로 변환된 문자열
 * @throws std::runtime_error 인자 개수가 1개가 아니거나, 문자열이 아닌 경우
 */
static Value builtin_대문자(const std::vector<Value>& args)
{
    if (args.size() != 1)
    {
        throw std::runtime_error("대문자() 함수는 정확히 1개의 인자가 필요합니다");
    }

    if (!args[0].isString())
    {
        throw std::runtime_error("대문자() 함수의 인자는 문자열이어야 합니다");
    }

    std::string result = args[0].asString();

    for (char& c : result)
    {
        if (c >= 'a' && c <= 'z')
        {
            c = c - 'a' + 'A';
        }
    }

    return Value::createString(result);
}

/**
 * @brief 소문자(문자열) - 영문자를 소문자로 변환
 *
 * @param args 문자열 (1개)
 * @return 소문자로 변환된 문자열
 * @throws std::runtime_error 인자 개수가 1개가 아니거나, 문자열이 아닌 경우
 */
static Value builtin_소문자(const std::vector<Value>& args)
{
    if (args.size() != 1)
    {
        throw std::runtime_error("소문자() 함수는 정확히 1개의 인자가 필요합니다");
    }

    if (!args[0].isString())
    {
        throw std::runtime_error("소문자() 함수의 인자는 문자열이어야 합니다");
    }

    std::string result = args[0].asString();

    for (char& c : result)
    {
        if (c >= 'A' && c <= 'Z')
        {
            c = c - 'A' + 'a';
        }
    }

    return Value::createString(result);
}

/**
 * @brief 문자코드(글자) - 글자 하나의 유니코드 코드 포인트
 *
 * @param args 글자 하나로 된 문자열 (1개)
 * @return 코드 포인트 (정수). 예: 문자코드("A") → 65, 문자코드("가") → 44032
 * @throws std::runtime_error 인자가 글자 하나로 된 올바른 UTF-8 문자열이 아닌 경우
 */
static Value builtin_문자코드(const std::vector<Value>& args)
{
    if (args.size() != 1)
    {
        throw std::runtime_error("문자코드() 함수는 정확히 1개의 인자가 필요합니다");
    }
    if (!args[0].isString())
    {
        throw std::runtime_error("문자코드() 함수의 인자는 문자열이어야 합니다");
    }
    char32_t codePoint = 0;
    if (!common::decodeSingleUTF8Char(args[0].asString(), codePoint))
    {
        throw std::runtime_error(
            "문자코드() 함수는 글자 하나로 된 문자열이 필요합니다: \"" + args[0].asString() + "\"\n"
            "해결 방법: 문자열의 글자 하나를 꺼내려면 문자열[i] 를 쓰세요.");
    }
    return Value::createInteger(static_cast<int64_t>(codePoint));
}

/**
 * @brief 코드문자(정수) - 유니코드 코드 포인트를 글자 하나로 된 문자열로
 *
 * @param args 코드 포인트 (정수, 0 ~ 1114111, 서로게이트 55296 ~ 57343 제외)
 * @return 글자 하나로 된 문자열. 예: 코드문자(65) → "A", 코드문자(44032) → "가"
 * @throws std::runtime_error 정수가 아니거나 유니코드 코드 포인트 범위 밖인 경우
 */
static Value builtin_코드문자(const std::vector<Value>& args)
{
    if (args.size() != 1)
    {
        throw std::runtime_error("코드문자() 함수는 정확히 1개의 인자가 필요합니다");
    }
    if (!args[0].isInteger())
    {
        throw std::runtime_error("코드문자() 함수의 인자는 정수여야 합니다");
    }
    int64_t codePoint = args[0].asInteger();
    if (codePoint < 0 || codePoint > 0x10FFFF || (codePoint >= 0xD800 && codePoint <= 0xDFFF))
    {
        throw std::runtime_error(
            "코드문자() 함수의 인자가 유니코드 코드 포인트가 아닙니다: " + std::to_string(codePoint) + "\n"
            "해결 방법: 0 ~ 1114111 사이의 값(서로게이트 55296 ~ 57343 제외)을 쓰세요.");
    }
    return Value::createString(common::encodeUTF8(static_cast<char32_t>(codePoint)));
}

void registerStringBuiltins()
{
    // 문자열 함수
    Builtin::registerBuiltin("분리", builtin_분리);
    Builtin::registerBuiltin("찾기", builtin_찾기);
    Builtin::registerBuiltin("바꾸기", builtin_바꾸기);
    Builtin::registerBuiltin("대문자", builtin_대문자);
    Builtin::registerBuiltin("소문자", builtin_소문자);
    Builtin::registerBuiltin("문자코드", builtin_문자코드);
    Builtin::registerBuiltin("코드문자", builtin_코드문자);
}

} // namespace builtins
} // namespace evaluator
} // namespace kingsejong
