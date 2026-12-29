/**
 * @file CoreBuiltins.cpp
 * @brief 타입, 길이처럼 여러 타입에 쓰는 기본 내장 함수
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "evaluator/builtins/BuiltinSupport.h"
#include "common/UTF8Utils.h"
#include <algorithm>
#include <stdexcept>

namespace kingsejong {
namespace evaluator {
namespace builtins {

/**
 * @brief 타입(값) - 값의 타입을 문자열로 반환
 *
 * @param args 타입을 확인할 값 (1개)
 * @return 타입 문자열
 * @throws std::runtime_error 인자 개수가 1개가 아닌 경우
 */
static Value builtin_타입(const std::vector<Value>& args)
{
    if (args.size() != 1)
    {
        throw std::runtime_error("타입() 함수는 정확히 1개의 인자가 필요합니다");
    }

    const Value& arg = args[0];

    if (arg.isInteger()) return Value::createString("정수");
    if (arg.isFloat()) return Value::createString("실수");
    if (arg.isString()) return Value::createString("문자열");
    if (arg.isBoolean()) return Value::createString("논리");
    if (arg.isNull()) return Value::createString("없음");
    if (arg.isFunction()) return Value::createString("함수");
    if (arg.isBuiltinFunction()) return Value::createString("내장함수");
    if (arg.isArray()) return Value::createString("배열");
    if (arg.isDictionary()) return Value::createString("딕셔너리");
    if (arg.isClassInstance()) return Value::createString("클래스");
    if (arg.isError()) return Value::createString("에러");
    if (arg.isPromise()) return Value::createString("프로미스");

    return Value::createString("알 수 없음");
}

/**
 * @brief 문자열(값) - 값을 문자열로 변환
 *
 * 정수(값)·실수(값) 과 짝을 이루는 변환 함수. "값을 문자열로 변환한다" 조사 구문도 이 함수를 부른다.
 */
static Value builtin_문자열(const std::vector<Value>& args)
{
    if (args.size() != 1)
    {
        throw std::runtime_error("문자열() 함수는 정확히 1개의 인자가 필요합니다");
    }
    if (args[0].isString())
    {
        return args[0];
    }
    return Value::createString(args[0].toString());
}

/**
 * @brief 부분문자열(문자열, 시작, [끝]) - UTF-8 문자 단위로 [시작, 끝) 구간을 잘라낸다
 *
 * 끝을 생략하면 문자열 끝까지. 범위는 문자열 길이로 잘라 맞추고, 시작이 끝보다 뒤면 빈 문자열.
 */
static Value builtin_부분문자열(const std::vector<Value>& args)
{
    if (args.size() < 2 || args.size() > 3)
    {
        throw std::runtime_error("부분문자열() 함수는 2개 또는 3개의 인자(문자열, 시작, [끝])가 필요합니다");
    }
    if (!args[0].isString())
    {
        throw std::runtime_error("부분문자열() 함수의 첫 번째 인자는 문자열이어야 합니다");
    }
    if (!args[1].isInteger() || (args.size() == 3 && !args[2].isInteger()))
    {
        throw std::runtime_error("부분문자열() 함수의 시작과 끝은 정수여야 합니다");
    }

    const std::string& str = args[0].asString();
    const int64_t charCount = static_cast<int64_t>(common::countUTF8Characters(str));
    int64_t start = args[1].asInteger();
    int64_t end = args.size() == 3 ? args[2].asInteger() : charCount;
    if (start < 0)
    {
        throw std::runtime_error("부분문자열() 함수의 시작은 0 이상이어야 합니다: " + std::to_string(start));
    }
    start = std::min(start, charCount);
    end = std::max(start, std::min(end, charCount));

    // 문자 인덱스를 바이트 오프셋으로 바꾼다
    size_t byteStart = 0;
    int64_t index = 0;
    while (index < start && byteStart < str.size())
    {
        byteStart += common::getUTF8CharLength(static_cast<unsigned char>(str[byteStart]));
        ++index;
    }
    size_t byteEnd = byteStart;
    while (index < end && byteEnd < str.size())
    {
        byteEnd += common::getUTF8CharLength(static_cast<unsigned char>(str[byteEnd]));
        ++index;
    }
    return Value::createString(str.substr(byteStart, byteEnd - byteStart));
}

/**
 * @brief 추가(배열, 값, ...) - 값을 뒤에 붙인 새 배열을 돌려준다 (원본은 바꾸지 않는다)
 *
 * 표준 라이브러리(json.ksj 등)가 `목록 = 추가(목록, 값)` 꼴로 쓴다. `목록 + [값]` 과 같다.
 */
static Value builtin_추가(const std::vector<Value>& args)
{
    if (args.size() < 2)
    {
        throw std::runtime_error("추가() 함수는 2개 이상의 인자(배열, 값...)가 필요합니다");
    }
    if (!args[0].isArray())
    {
        throw std::runtime_error("추가() 함수의 첫 번째 인자는 배열이어야 합니다");
    }
    std::vector<Value> result = args[0].asArray();
    result.insert(result.end(), args.begin() + 1, args.end());
    return Value::createArray(std::move(result));
}

/**
 * @brief 포함(컨테이너, 값) - 문자열은 부분 문자열, 배열은 요소, 딕셔너리는 키의 포함 여부
 */
static Value builtin_포함(const std::vector<Value>& args)
{
    if (args.size() != 2)
    {
        throw std::runtime_error("포함() 함수는 정확히 2개의 인자(컨테이너, 값)가 필요합니다");
    }
    const Value& container = args[0];
    const Value& needle = args[1];

    if (container.isString())
    {
        if (!needle.isString())
        {
            throw std::runtime_error("포함() 함수: 문자열 안에서는 문자열만 찾을 수 있습니다");
        }
        return Value::createBoolean(container.asString().find(needle.asString()) != std::string::npos);
    }
    if (container.isArray())
    {
        for (const auto& item : container.asArray())
        {
            if (item.equals(needle))
            {
                return Value::createBoolean(true);
            }
        }
        return Value::createBoolean(false);
    }
    if (container.isDictionary())
    {
        if (!needle.isString())
        {
            throw std::runtime_error("포함() 함수: 딕셔너리의 키는 문자열이어야 합니다");
        }
        const auto& dict = container.asDictionary();
        return Value::createBoolean(dict.find(needle.asString()) != dict.end());
    }
    throw std::runtime_error("포함() 함수의 첫 번째 인자는 문자열, 배열, 딕셔너리 중 하나여야 합니다");
}

/**
 * @brief 길이(배열/문자열) - 길이 반환
 *
 * 문자열의 경우 UTF-8 문자 수를 반환합니다.
 * 배열의 경우 요소 개수를, 딕셔너리의 경우 키 개수를 반환합니다.
 *
 * @param args 길이를 확인할 값 (1개)
 * @return 길이 (정수)
 * @throws std::runtime_error 인자 개수가 1개가 아니거나, 문자열/배열/딕셔너리가 아닌 경우
 */
static Value builtin_길이(const std::vector<Value>& args)
{
    if (args.size() != 1)
    {
        throw std::runtime_error("길이() 함수는 정확히 1개의 인자가 필요합니다");
    }

    const Value& arg = args[0];

    // 문자열의 경우: UTF-8 문자 수 계산
    if (arg.isString())
    {
        const std::string& str = arg.asString();
        int64_t count = static_cast<int64_t>(common::countUTF8Characters(str));
        return Value::createInteger(count);
    }

    // 배열의 경우: 요소 개수 반환
    if (arg.isArray())
    {
        return Value::createInteger(static_cast<int64_t>(arg.asArray().size()));
    }

    // 딕셔너리의 경우: 키 개수 반환
    if (arg.isDictionary())
    {
        return Value::createInteger(static_cast<int64_t>(arg.asDictionary().size()));
    }

    throw std::runtime_error("길이() 함수는 문자열, 배열 또는 딕셔너리 타입이어야 합니다");
}

void registerCoreBuiltins()
{
    Builtin::registerBuiltin("타입", builtin_타입);
    Builtin::registerBuiltin("길이", builtin_길이);
    Builtin::registerBuiltin("부분문자열", builtin_부분문자열);
    Builtin::registerBuiltin("포함", builtin_포함);
    Builtin::registerBuiltin("추가", builtin_추가);
    Builtin::registerBuiltin("문자열", builtin_문자열);
}

} // namespace builtins
} // namespace evaluator
} // namespace kingsejong
