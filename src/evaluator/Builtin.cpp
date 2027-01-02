/**
 * @file Builtin.cpp
 * @brief KingSejong 언어 내장 함수 구현
 * @author KingSejong Team
 * @date 2025-11-09
 */

#include "Builtin.h"
#include "security/SecurityManager.h"
#include "security/NetworkSecurityManager.h"
#include "common/UTF8Utils.h"
#include "common/CheckedInt.h"
#include "common/FloatFormat.h"
#include <iostream>
#include <stdexcept>
#include <cmath>
#include <fstream>
#include <sstream>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <chrono>
#include <iomanip>
#include <thread>
#include <regex>
#include <random>
#include <algorithm>
#include <cctype>
#include <functional>
#include <cstdlib>
#include <cstdio>
#include <cerrno>
#include <charconv>

// HTTP 클라이언트 라이브러리
// cpp-httplib 은 32비트(wasm32)를 지원하지 않는다. 브라우저 빌드에서는 HTTP_* 내장 함수를 뺀다.
#ifndef KINGSEJONG_WASM
#include "third_party/httplib.h"
#endif

// Undefine DELETE macro from DNS headers to avoid conflict with FileOperation::DELETE
#ifdef DELETE
#undef DELETE
#endif

// SQLite 데이터베이스
#ifdef KINGSEJONG_HAS_SQLITE
#include <sqlite3.h>
#endif
#include <unordered_map>
#include <memory>

#ifdef _WIN32
    #include <windows.h>
    #include <direct.h>
    #define getcwd _getcwd
    #define chdir _chdir
#else
    #include <unistd.h>
    #include <pwd.h>
    #include <sys/stat.h>
#endif

namespace kingsejong {
namespace evaluator {

// Static 멤버 초기화
std::unordered_map<std::string, Value> Builtin::builtins_;
std::vector<std::string> Builtin::commandLineArguments_;

void Builtin::setCommandLineArguments(std::vector<std::string> arguments)
{
    commandLineArguments_ = std::move(arguments);
}

const std::vector<std::string>& Builtin::commandLineArguments()
{
    return commandLineArguments_;
}

// ============================================================================
// 내장 함수 관리
// ============================================================================

void Builtin::registerBuiltin(const std::string& name, Value::BuiltinFn fn)
{
    builtins_[name] = Value::createBuiltinFunction(fn);
}

Value Builtin::getBuiltin(const std::string& name)
{
    auto it = builtins_.find(name);
    if (it != builtins_.end())
    {
        return it->second;
    }
    return Value::createNull();
}

bool Builtin::hasBuiltin(const std::string& name)
{
    return builtins_.find(name) != builtins_.end();
}

// ============================================================================
// 내장 함수 구현
// ============================================================================

/**
 * @brief 실수를 정수로 바꾼다. 정수 범위 밖이거나 NaN 이면 실행 오류 (범위 밖 변환은 C++ 에서 정의되지 않은 동작)
 */
static Value floatToInteger(double value, const std::string& functionName)
{
    if (!common::fitsInInt64(value))
    {
        throw std::runtime_error(functionName + "() 함수: 실수 " + Value::createFloat(value).toString() +
                                 " 은(는) 정수 범위를 벗어납니다");
    }
    return Value::createInteger(static_cast<int64_t>(value));
}

/// 앞뒤의 ASCII 공백(공백, 탭, 줄바꿈 등)을 지운다
static std::string trimAsciiSpace(const std::string& text)
{
    const char* spaces = " \t\n\v\f\r";
    size_t begin = text.find_first_not_of(spaces);
    if (begin == std::string::npos) return "";
    size_t end = text.find_last_not_of(spaces);
    return text.substr(begin, end - begin + 1);
}

/// 텍스트 전체가 [+-]?숫자들 이면 true. 64비트를 넘으면 outOfRange 를 켜고 false
static bool parseWholeInteger(const std::string& text, int64_t& value, bool& outOfRange)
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
static bool parseWholeFloat(const std::string& text, double& value)
{
    if (text.empty() || text.find_first_of("xX") != std::string::npos) return false;
    char* end = nullptr;
    errno = 0;
    value = std::strtod(text.c_str(), &end);
    if (end != text.c_str() + text.size()) return false;
    // 비정규 수로 작아지는 값(ERANGE)은 받고, 무한대가 되는 값만 거부한다
    return !(errno == ERANGE && std::isinf(value));
}

/**
 * @brief 출력·오류_출력 이 값을 글자로 쓰는 규칙 (공백으로 잇는다)
 * @param out 쓸 스트림 (std::cout 또는 std::cerr)
 * @param args 쓸 값들
 */
static void writeValues(std::ostream& out, const std::vector<Value>& args)
{
    for (size_t i = 0; i < args.size(); ++i)
    {
        if (i > 0) out << " ";

        if (args[i].isString())
        {
            out << args[i].asString();
        }
        else if (args[i].isInteger())
        {
            out << args[i].asInteger();
        }
        else if (args[i].isFloat())
        {
            out << common::formatFloat(args[i].asFloat());
        }
        else if (args[i].isBoolean())
        {
            out << (args[i].asBoolean() ? "참" : "거짓");
        }
        else if (args[i].isNull())
        {
            out << "없음";
        }
        else if (args[i].isFunction())
        {
            out << "[함수]";
        }
        else if (args[i].isBuiltinFunction())
        {
            out << "[내장함수]";
        }
        else
        {
            out << args[i].toString();
        }
    }
}

/**
 * @brief 출력(값1, 값2, ...) - 콘솔에 출력
 *
 * 여러 인자를 공백으로 구분하여 출력하고 개행합니다.
 * 모든 타입의 값을 출력할 수 있습니다.
 *
 * @param args 출력할 값들
 * @return null
 */
static Value builtin_출력(const std::vector<Value>& args)
{
    writeValues(std::cout, args);
    std::cout << std::endl;

    return Value::createNull();
}

/**
 * @brief 오류_출력(값...) - 값을 표준 오류(stderr)로 출력
 *
 * 출력() 과 같은 모양으로 쓰되 표준 오류로 보낸다. 셸에서 2> 로 따로 받을 수 있다.
 * 앞서 출력한 내용과 순서가 뒤섞이지 않도록 표준 출력을 먼저 비운다.
 *
 * @param args 출력할 값들 (0개 이상)
 * @return null
 */
static Value builtin_오류_출력(const std::vector<Value>& args)
{
    std::cout.flush();
    writeValues(std::cerr, args);
    std::cerr << std::endl;

    return Value::createNull();
}

/**
 * @brief 명령줄_인자() - 프로그램을 실행할 때 받은 인자
 *
 * C 의 argv 처럼 첫 요소는 실행한 스크립트 경로이고, 그 뒤가 스크립트 이름 다음에 쓴 인자다.
 * REPL·플레이그라운드처럼 스크립트 없이 돌면 빈 배열이다.
 *
 * @return 문자열 배열. 예: kingsejong 합계.ksj 1 2 → [합계.ksj, 1, 2]
 */
static Value builtin_명령줄_인자(const std::vector<Value>& args)
{
    if (!args.empty())
    {
        throw std::runtime_error("명령줄_인자() 함수는 인자를 받지 않습니다");
    }
    std::vector<Value> items;
    for (const auto& arg : Builtin::commandLineArguments())
    {
        items.push_back(Value::createString(arg));
    }
    return Value::createArray(items);
}

/**
 * @brief 입력([프롬프트]) - 표준 입력에서 한 줄을 읽어 문자열로 반환
 *
 * 프롬프트가 있으면 줄바꿈 없이 먼저 출력한다. 줄 끝의 개행(CRLF 포함)은 떼어낸다.
 * 더 읽을 입력이 없으면(EOF) 없음 을 반환하므로, 파이프로 들어온 입력을 끝까지 읽는 반복에 쓸 수 있다.
 * 브라우저(WASM) 빌드에는 표준 입력이 없어 에러를 낸다.
 *
 * @param args 프롬프트 (0개 또는 1개)
 * @return 읽은 한 줄 (문자열) 또는 없음
 * @throws std::runtime_error 인자가 2개 이상인 경우, 브라우저 환경인 경우
 */
static Value builtin_입력(const std::vector<Value>& args)
{
    if (args.size() > 1)
    {
        throw std::runtime_error("입력() 함수는 프롬프트 인자를 최대 1개만 받습니다");
    }

#ifdef KINGSEJONG_WASM
    throw std::runtime_error("입력() 함수는 브라우저 환경에서 사용할 수 없습니다");
#else
    if (!args.empty())
    {
        std::cout << (args[0].isString() ? args[0].asString() : args[0].toString());
        std::cout.flush();
    }

    std::string line;
    if (!std::getline(std::cin, line))
    {
        return Value::createNull();
    }
    if (!line.empty() && line.back() == '\r')
    {
        line.pop_back();
    }
    return Value::createString(line);
#endif
}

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

// ============================================================================
// 딕셔너리 함수 (Phase 7.2)
// ============================================================================

/**
 * @brief 딕셔너리_키들(딕셔너리) - 딕셔너리의 모든 키를 배열로 반환
 *
 * @param args 딕셔너리 (1개)
 * @return 키들의 배열
 * @throws std::runtime_error 인자 개수가 1개가 아니거나, 딕셔너리가 아닌 경우
 */
static Value builtin_딕셔너리_키들(const std::vector<Value>& args)
{
    if (args.size() != 1)
    {
        throw std::runtime_error("딕셔너리_키들() 함수는 정확히 1개의 인자가 필요합니다");
    }

    if (!args[0].isDictionary())
    {
        throw std::runtime_error("딕셔너리_키들() 함수의 인자는 딕셔너리여야 합니다");
    }

    const auto& dict = args[0].asDictionary();
    std::vector<Value> keys;

    for (const auto& pair : dict)
    {
        keys.push_back(Value::createString(pair.first));
    }

    // unordered_map 순서는 플랫폼마다 다르므로 키 순으로 정렬해 돌려준다
    std::sort(keys.begin(), keys.end(), [](const Value& a, const Value& b) {
        return a.asString() < b.asString();
    });
    return Value::createArray(keys);
}

/**
 * @brief 딕셔너리_값들(딕셔너리) - 딕셔너리의 모든 값을 배열로 반환
 *
 * @param args 딕셔너리 (1개)
 * @return 값들의 배열
 * @throws std::runtime_error 인자 개수가 1개가 아니거나, 딕셔너리가 아닌 경우
 */
static Value builtin_딕셔너리_값들(const std::vector<Value>& args)
{
    if (args.size() != 1)
    {
        throw std::runtime_error("딕셔너리_값들() 함수는 정확히 1개의 인자가 필요합니다");
    }

    if (!args[0].isDictionary())
    {
        throw std::runtime_error("딕셔너리_값들() 함수의 인자는 딕셔너리여야 합니다");
    }

    const auto& dict = args[0].asDictionary();
    std::vector<Value> values;

    // unordered_map 순서는 플랫폼마다 다르므로 키 순으로 값을 돌려준다 (딕셔너리_키들 과 같은 순서)
    std::vector<std::string> keys;
    for (const auto& pair : dict)
    {
        keys.push_back(pair.first);
    }
    std::sort(keys.begin(), keys.end());
    for (const auto& key : keys)
    {
        values.push_back(dict.at(key));
    }

    return Value::createArray(values);
}

/**
 * @brief 딕셔너리_포함(딕셔너리, 키) - 딕셔너리에 키가 존재하는지 확인
 *
 * @param args 딕셔너리, 키 (2개)
 * @return 존재 여부 (논리값)
 * @throws std::runtime_error 인자 개수가 2개가 아니거나, 첫 번째가 딕셔너리, 두 번째가 문자열이 아닌 경우
 */
static Value builtin_딕셔너리_포함(const std::vector<Value>& args)
{
    if (args.size() != 2)
    {
        throw std::runtime_error("딕셔너리_포함() 함수는 정확히 2개의 인자가 필요합니다");
    }

    if (!args[0].isDictionary())
    {
        throw std::runtime_error("딕셔너리_포함() 함수의 첫 번째 인자는 딕셔너리여야 합니다");
    }

    if (!args[1].isString())
    {
        throw std::runtime_error("딕셔너리_포함() 함수의 두 번째 인자는 문자열이어야 합니다");
    }

    const auto& dict = args[0].asDictionary();
    const std::string& key = args[1].asString();

    return Value::createBoolean(dict.find(key) != dict.end());
}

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

// ============================================================================
// 파일 I/O 함수
// ============================================================================

/**
 * @brief 파일_읽기(경로) - 파일의 전체 내용을 읽어 문자열로 반환
 *
 * @param args 인자 배열
 *   - `[0]` 파일 경로 (문자열)
 * @return 파일 내용 (문자열) 또는 에러
 */
static Value builtin_파일_읽기(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("파일_읽기() 함수는 정확히 1개의 인자가 필요합니다");
    }

    if (!args[0].isString()) {
        throw std::runtime_error("파일_읽기() 함수의 인자는 문자열(파일 경로)이어야 합니다");
    }

    std::string filepath = args[0].asString();

    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(filepath, security::FileOperation::READ)) {
        throw std::runtime_error("파일 읽기 권한이 거부되었습니다: " + filepath);
    }

    std::ifstream file(filepath);

    if (!file.is_open()) {
        throw std::runtime_error("파일을 열 수 없습니다: " + filepath);
    }

    std::stringstream buffer;
    buffer << file.rdbuf();
    file.close();

    return Value::createString(buffer.str());
}

/**
 * @brief 파일_쓰기(경로, 내용) - 파일에 내용을 씁니다 (덮어쓰기)
 *
 * @param args 인자 배열
 *   - `[0]` 파일 경로 (문자열)
 *   - `[1]` 파일에 쓸 내용 (문자열)
 * @return null
 */
static Value builtin_파일_쓰기(const std::vector<Value>& args)
{
    if (args.size() != 2) {
        throw std::runtime_error("파일_쓰기() 함수는 정확히 2개의 인자가 필요합니다");
    }

    if (!args[0].isString()) {
        throw std::runtime_error("파일_쓰기() 함수의 첫 번째 인자는 문자열(파일 경로)이어야 합니다");
    }

    if (!args[1].isString()) {
        throw std::runtime_error("파일_쓰기() 함수의 두 번째 인자는 문자열(내용)이어야 합니다");
    }

    std::string filepath = args[0].asString();
    std::string content = args[1].asString();

    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(filepath, security::FileOperation::WRITE)) {
        throw std::runtime_error("파일 쓰기 권한이 거부되었습니다: " + filepath);
    }

    std::ofstream file(filepath);
    if (!file.is_open()) {
        throw std::runtime_error("파일을 열 수 없습니다: " + filepath);
    }

    file << content;
    file.close();

    return Value::createNull();
}

/**
 * @brief 파일_바이트_읽기(경로) - 파일을 바이트 단위로 읽는다
 *
 * 텍스트로 해석하지 않고(줄바꿈 변환 없음) 바이트 하나를 0~255 정수 하나로 돌려준다.
 *
 * @param args 파일 경로 (문자열, 1개)
 * @return 정수 배열. 예: "AB" 가 든 파일 → [65, 66]
 */
static Value builtin_파일_바이트_읽기(const std::vector<Value>& args)
{
    if (args.size() != 1 || !args[0].isString())
    {
        throw std::runtime_error("파일_바이트_읽기() 함수는 파일 경로(문자열) 1개가 필요합니다");
    }
    std::string filepath = args[0].asString();

    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(filepath, security::FileOperation::READ)) {
        throw std::runtime_error("파일 읽기 권한이 거부되었습니다: " + filepath);
    }

    std::ifstream file(filepath, std::ios::binary);
    if (!file.is_open()) {
        throw std::runtime_error("파일을 열 수 없습니다: " + filepath);
    }

    std::vector<Value> bytes;
    char c = 0;
    while (file.get(c))
    {
        bytes.push_back(Value::createInteger(static_cast<unsigned char>(c)));
    }
    return Value::createArray(bytes);
}

/**
 * @brief 파일_바이트_쓰기(경로, 바이트들) - 0~255 정수 배열을 바이트로 쓴다 (덮어쓰기)
 *
 * 모든 요소를 먼저 검사하므로, 잘못된 요소가 있으면 파일을 건드리지 않고 오류를 낸다.
 *
 * @param args
 *   - `[0]` 파일 경로 (문자열)
 *   - `[1]` 바이트 배열 (0~255 정수)
 * @return null
 */
static Value builtin_파일_바이트_쓰기(const std::vector<Value>& args)
{
    if (args.size() != 2 || !args[0].isString() || !args[1].isArray())
    {
        throw std::runtime_error("파일_바이트_쓰기() 함수는 파일 경로(문자열)와 바이트 배열이 필요합니다");
    }
    std::string filepath = args[0].asString();
    const auto& values = args[1].asArray();

    std::string data;
    data.reserve(values.size());
    for (size_t i = 0; i < values.size(); ++i)
    {
        const Value& v = values[i];
        if (!v.isInteger() || v.asInteger() < 0 || v.asInteger() > 255)
        {
            throw std::runtime_error(
                "파일_바이트_쓰기() 의 바이트는 0~255 정수여야 합니다: " + std::to_string(i) + "번째 값 " +
                v.toString());
        }
        data.push_back(static_cast<char>(static_cast<unsigned char>(v.asInteger())));
    }

    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(filepath, security::FileOperation::WRITE)) {
        throw std::runtime_error("파일 쓰기 권한이 거부되었습니다: " + filepath);
    }

    std::ofstream file(filepath, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        throw std::runtime_error("파일을 열 수 없습니다: " + filepath);
    }
    file.write(data.data(), static_cast<std::streamsize>(data.size()));
    if (!file) {
        throw std::runtime_error("파일에 쓸 수 없습니다: " + filepath);
    }

    return Value::createNull();
}

/**
 * @brief 파일_추가(경로, 내용) - 파일에 내용을 추가합니다 (append)
 *
 * @param args 인자 배열
 *   - `[0]` 파일 경로 (문자열)
 *   - `[1]` 파일에 추가할 내용 (문자열)
 * @return null
 */
static Value builtin_파일_추가(const std::vector<Value>& args)
{
    if (args.size() != 2) {
        throw std::runtime_error("파일_추가() 함수는 정확히 2개의 인자가 필요합니다");
    }

    if (!args[0].isString()) {
        throw std::runtime_error("파일_추가() 함수의 첫 번째 인자는 문자열(파일 경로)이어야 합니다");
    }

    if (!args[1].isString()) {
        throw std::runtime_error("파일_추가() 함수의 두 번째 인자는 문자열(내용)이어야 합니다");
    }

    std::string filepath = args[0].asString();
    std::string content = args[1].asString();

    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(filepath, security::FileOperation::WRITE)) {
        throw std::runtime_error("파일 쓰기 권한이 거부되었습니다: " + filepath);
    }

    std::ofstream file(filepath, std::ios::app);
    if (!file.is_open()) {
        throw std::runtime_error("파일을 열 수 없습니다: " + filepath);
    }

    file << content;
    file.close();

    return Value::createNull();
}

/**
 * @brief 파일_존재(경로) - 파일이 존재하는지 확인
 *
 * @param args 인자 배열
 *   - `[0]` 파일 경로 (문자열)
 * @return 존재 여부 (불리언)
 */
static Value builtin_파일_존재(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("파일_존재() 함수는 정확히 1개의 인자가 필요합니다");
    }

    if (!args[0].isString()) {
        throw std::runtime_error("파일_존재() 함수의 인자는 문자열(파일 경로)이어야 합니다");
    }

    std::string filepath = args[0].asString();

    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(filepath, security::FileOperation::READ)) {
        throw std::runtime_error("파일 읽기 권한이 거부되었습니다: " + filepath);
    }

    bool exists = std::filesystem::exists(filepath);

    return Value::createBoolean(exists);
}

/**
 * @brief 줄별_읽기(경로) - 파일을 줄별로 읽어 배열로 반환
 *
 * @param args 인자 배열
 *   - `[0]` 파일 경로 (문자열)
 * @return 줄들의 배열
 */
static Value builtin_줄별_읽기(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("줄별_읽기() 함수는 정확히 1개의 인자가 필요합니다");
    }

    if (!args[0].isString()) {
        throw std::runtime_error("줄별_읽기() 함수의 인자는 문자열(파일 경로)이어야 합니다");
    }

    std::string filepath = args[0].asString();
    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(filepath, security::FileOperation::READ)) {
        throw std::runtime_error("파일 읽기 권한이 거부되었습니다: " + filepath);
    }
    std::ifstream file(filepath);

    if (!file.is_open()) {
        throw std::runtime_error("파일을 열 수 없습니다: " + filepath);
    }

    std::vector<Value> lines;
    std::string line;

    while (std::getline(file, line)) {
        lines.push_back(Value::createString(line));
    }

    file.close();

    return Value::createArray(lines);
}

/**
 * @brief 파일_삭제(경로) - 파일을 삭제
 *
 * @param args 인자 배열
 *   - `[0]` 파일 경로 (문자열)
 * @return null
 */
static Value builtin_파일_삭제(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("파일_삭제() 함수는 정확히 1개의 인자가 필요합니다");
    }

    if (!args[0].isString()) {
        throw std::runtime_error("파일_삭제() 함수의 인자는 문자열(파일 경로)이어야 합니다");
    }

    std::string filepath = args[0].asString();

    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(filepath, security::FileOperation::DELETE)) {
        throw std::runtime_error("파일 삭제 권한이 거부되었습니다: " + filepath);
    }

    if (!std::filesystem::exists(filepath)) {
        throw std::runtime_error("파일이 존재하지 않습니다: " + filepath);
    }

    if (!std::filesystem::remove(filepath)) {
        throw std::runtime_error("파일을 삭제할 수 없습니다: " + filepath);
    }

    return Value::createNull();
}

/**
 * @brief 디렉토리_생성(경로) - 디렉토리를 생성 (중첩 디렉토리 지원)
 *
 * @param args 인자 배열
 *   - `[0]` 디렉토리 경로 (문자열)
 * @return null
 */
static Value builtin_디렉토리_생성(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("디렉토리_생성() 함수는 정확히 1개의 인자가 필요합니다");
    }

    if (!args[0].isString()) {
        throw std::runtime_error("디렉토리_생성() 함수의 인자는 문자열(디렉토리 경로)이어야 합니다");
    }

    std::string dirpath = args[0].asString();
    // 보안 검사
    const auto checkedPath = security::SecurityManager::normalizePath(dirpath);
    if (!checkedPath || !security::SecurityManager::checkFileAccess(dirpath, security::FileOperation::WRITE)) {
        throw std::runtime_error("디렉토리 생성 권한이 거부되었습니다: " + dirpath);
    }

#if defined(_WIN32)
    // normalizePath 가 스트림을 떼므로, 스트림이 든 경로를 그대로 만들면 본체 이름의 폴더가 생긴다
    if (security::SecurityManager::stripWindowsStreams(dirpath) != dirpath) {
        throw std::runtime_error("디렉토리를 생성할 수 없습니다: " + dirpath + " (스트림 경로에는 디렉토리를 생성할 수 없습니다)");
    }
#endif

    // 받은 경로를 그대로 만들면 a/../b 의 a 처럼 검사하지 않은 폴더도 생기므로 검사한 경로를 만든다
    std::error_code ec;
    if (!std::filesystem::create_directories(*checkedPath, ec) && ec) {
        // create_directories는 이미 존재하면 오류 없이 false 반환
        throw std::runtime_error("디렉토리를 생성할 수 없습니다: " + dirpath + " (" + ec.message() + ")");
    }

    return Value::createNull();
}

/**
 * @brief 디렉토리_삭제(경로) - 디렉토리를 삭제 (하위 파일/디렉토리 모두 삭제)
 *
 * @param args 인자 배열
 *   - `[0]` 디렉토리 경로 (문자열)
 * @return null
 */
static Value builtin_디렉토리_삭제(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("디렉토리_삭제() 함수는 정확히 1개의 인자가 필요합니다");
    }

    if (!args[0].isString()) {
        throw std::runtime_error("디렉토리_삭제() 함수의 인자는 문자열(디렉토리 경로)이어야 합니다");
    }

    std::string dirpath = args[0].asString();
    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(dirpath, security::FileOperation::DELETE)) {
        throw std::runtime_error("디렉토리 삭제 권한이 거부되었습니다: " + dirpath);
    }

    if (!std::filesystem::exists(dirpath)) {
        throw std::runtime_error("디렉토리가 존재하지 않습니다: " + dirpath);
    }

    std::filesystem::remove_all(dirpath);

    return Value::createNull();
}

/**
 * @brief 디렉토리_목록(경로) - 디렉토리 내 파일/디렉토리 목록을 배열로 반환
 *
 * @param args 인자 배열
 *   - `[0]` 디렉토리 경로 (문자열)
 * @return 파일/디렉토리 이름 배열
 */
static Value builtin_디렉토리_목록(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("디렉토리_목록() 함수는 정확히 1개의 인자가 필요합니다");
    }

    if (!args[0].isString()) {
        throw std::runtime_error("디렉토리_목록() 함수의 인자는 문자열(디렉토리 경로)이어야 합니다");
    }

    std::string dirpath = args[0].asString();
    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(dirpath, security::FileOperation::READ)) {
        throw std::runtime_error("디렉토리 읽기 권한이 거부되었습니다: " + dirpath);
    }

    if (!std::filesystem::exists(dirpath)) {
        throw std::runtime_error("디렉토리가 존재하지 않습니다: " + dirpath);
    }

    if (!std::filesystem::is_directory(dirpath)) {
        throw std::runtime_error("경로가 디렉토리가 아닙니다: " + dirpath);
    }

    std::vector<Value> entries;

    for (const auto& entry : std::filesystem::directory_iterator(dirpath)) {
        entries.push_back(Value::createString(entry.path().filename().string()));
    }
    // 파일 시스템의 순회 순서는 플랫폼마다 다르므로 이름순으로 고정한다
    std::sort(entries.begin(), entries.end(),
              [](const Value& a, const Value& b) { return a.asString() < b.asString(); });

    return Value::createArray(entries);
}

/**
 * @brief 현재_디렉토리() - 현재 작업 디렉토리 경로를 반환
 *
 * @return 현재 작업 디렉토리 경로 (문자열)
 */
static Value builtin_현재_디렉토리(const std::vector<Value>& args)
{
    if (args.size() != 0) {
        throw std::runtime_error("현재_디렉토리() 함수는 인자가 필요하지 않습니다");
    }

    std::string current_path = std::filesystem::current_path().string();

    return Value::createString(current_path);
}

// ============================================================================
// JSON 처리 함수
// ============================================================================

// JSON → Value 변환 헬퍼 함수
static Value jsonToValue(const nlohmann::json& j)
{
    if (j.is_null()) {
        return Value::createNull();
    }
    else if (j.is_boolean()) {
        return Value::createBoolean(j.get<bool>());
    }
    else if (j.is_number_integer()) {
        return Value::createInteger(j.get<int64_t>());
    }
    else if (j.is_number_float()) {
        return Value::createFloat(j.get<double>());
    }
    else if (j.is_string()) {
        return Value::createString(j.get<std::string>());
    }
    else if (j.is_array()) {
        std::vector<Value> arr;
        for (const auto& item : j) {
            arr.push_back(jsonToValue(item));
        }
        return Value::createArray(arr);
    }
    else if (j.is_object()) {
        // JSON object를 [["key", value], ...] 형태의 2D 배열로 변환
        std::vector<Value> pairs;
        for (auto it = j.begin(); it != j.end(); ++it) {
            std::vector<Value> pair;
            pair.push_back(Value::createString(it.key()));
            pair.push_back(jsonToValue(it.value()));
            pairs.push_back(Value::createArray(pair));
        }
        return Value::createArray(pairs);
    }

    return Value::createNull();
}

// Value → JSON 변환 헬퍼 함수
static nlohmann::json valueToJson(const Value& val)
{
    if (val.isNull()) {
        return nlohmann::json(nullptr);
    }
    else if (val.isBoolean()) {
        return nlohmann::json(val.asBoolean());
    }
    else if (val.isInteger()) {
        return nlohmann::json(val.asInteger());
    }
    else if (val.isFloat()) {
        return nlohmann::json(val.asFloat());
    }
    else if (val.isString()) {
        return nlohmann::json(val.asString());
    }
    else if (val.isArray()) {
        const auto& arr = val.asArray();

        // 빈 배열은 JSON 배열로
        if (arr.empty()) {
            return nlohmann::json::array();
        }

        // [["key", value], ...] 형태면 JSON object로 변환
        bool isObject = true;
        for (const auto& item : arr) {
            if (!item.isArray() || item.asArray().size() != 2) {
                isObject = false;
                break;
            }
            if (!item.asArray()[0].isString()) {
                isObject = false;
                break;
            }
        }

        if (isObject) {
            // JSON object로 변환
            nlohmann::json obj = nlohmann::json::object();
            for (const auto& item : arr) {
                std::string key = item.asArray()[0].asString();
                obj[key] = valueToJson(item.asArray()[1]);
            }
            return obj;
        }
        else {
            // 일반 JSON 배열로 변환
            nlohmann::json json_arr = nlohmann::json::array();
            for (const auto& item : arr) {
                json_arr.push_back(valueToJson(item));
            }
            return json_arr;
        }
    }

    return nlohmann::json(nullptr);
}

// JSON 문자열을 파싱한다
static Value builtin_JSON_파싱(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("JSON_파싱() 함수는 정확히 1개의 인자가 필요합니다");
    }

    if (!args[0].isString()) {
        throw std::runtime_error("JSON_파싱() 함수의 인자는 문자열이어야 합니다");
    }

    try {
        std::string json_str = args[0].asString();
        nlohmann::json j = nlohmann::json::parse(json_str);
        return jsonToValue(j);
    }
    catch (const nlohmann::json::parse_error& e) {
        throw std::runtime_error("JSON 파싱 오류: " + std::string(e.what()));
    }
}

// 값을 JSON 문자열로 변환한다
static Value builtin_JSON_문자열화(const std::vector<Value>& args)
{
    if (args.size() < 1 || args.size() > 2) {
        throw std::runtime_error("JSON_문자열화() 함수는 1개 또는 2개의 인자가 필요합니다");
    }

    nlohmann::json j = valueToJson(args[0]);

    // 두 번째 인자: 들여쓰기 크기 (선택적)
    int indent = -1;  // -1이면 압축 형식
    if (args.size() == 2) {
        if (!args[1].isInteger()) {
            throw std::runtime_error("JSON_문자열화() 함수의 두 번째 인자는 정수여야 합니다");
        }
        indent = static_cast<int>(args[1].asInteger());
    }

    std::string result = j.dump(indent);
    return Value::createString(result);
}

// JSON 파일을 읽어서 파싱한다
static Value builtin_JSON_파일_읽기(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("JSON_파일_읽기() 함수는 정확히 1개의 인자가 필요합니다");
    }

    if (!args[0].isString()) {
        throw std::runtime_error("JSON_파일_읽기() 함수의 인자는 문자열(파일 경로)이어야 합니다");
    }

    std::string filepath = args[0].asString();

    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(filepath, security::FileOperation::READ)) {
        throw std::runtime_error("파일 읽기 권한이 거부되었습니다: " + filepath);
    }

    std::ifstream file(filepath);
    if (!file.is_open()) {
        throw std::runtime_error("JSON 파일을 열 수 없습니다: " + filepath);
    }

    try {
        nlohmann::json j;
        file >> j;
        file.close();
        return jsonToValue(j);
    }
    catch (const nlohmann::json::parse_error& e) {
        file.close();
        throw std::runtime_error("JSON 파일 파싱 오류: " + std::string(e.what()));
    }
}

// 값을 JSON 파일로 저장한다
static Value builtin_JSON_파일_쓰기(const std::vector<Value>& args)
{
    if (args.size() < 2 || args.size() > 3) {
        throw std::runtime_error("JSON_파일_쓰기() 함수는 2개 또는 3개의 인자가 필요합니다");
    }

    if (!args[0].isString()) {
        throw std::runtime_error("JSON_파일_쓰기() 함수의 첫 번째 인자는 문자열(파일 경로)이어야 합니다");
    }

    std::string filepath = args[0].asString();

    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(filepath, security::FileOperation::WRITE)) {
        throw std::runtime_error("파일 쓰기 권한이 거부되었습니다: " + filepath);
    }

    nlohmann::json j = valueToJson(args[1]);

    // 세 번째 인자: 들여쓰기 크기 (선택적)
    int indent = 2;  // 기본값: 2칸 들여쓰기
    if (args.size() == 3) {
        if (!args[2].isInteger()) {
            throw std::runtime_error("JSON_파일_쓰기() 함수의 세 번째 인자는 정수여야 합니다");
        }
        indent = static_cast<int>(args[2].asInteger());
    }

    std::ofstream file(filepath);
    if (!file.is_open()) {
        throw std::runtime_error("JSON 파일을 열 수 없습니다: " + filepath);
    }

    file << j.dump(indent);
    file.close();

    return Value::createNull();
}

// ============================================================================
// 시간/날짜 처리 함수
// ============================================================================

// 현재 Unix timestamp를 초 단위로 반환한다
static Value builtin_현재_시간(const std::vector<Value>& args)
{
    if (!args.empty()) {
        throw std::runtime_error("현재_시간() 함수는 인자가 필요하지 않습니다");
    }

    auto now = std::chrono::system_clock::now();
    auto duration = now.time_since_epoch();
    auto seconds = std::chrono::duration_cast<std::chrono::seconds>(duration).count();

    return Value::createInteger(seconds);
}

// 현재 날짜를 YYYY-MM-DD 형식으로 반환한다
static Value builtin_현재_날짜(const std::vector<Value>& args)
{
    if (!args.empty()) {
        throw std::runtime_error("현재_날짜() 함수는 인자가 필요하지 않습니다");
    }

    auto now = std::chrono::system_clock::now();
    auto time_t_now = std::chrono::system_clock::to_time_t(now);

    std::tm tm_now;
    #ifdef _WIN32
        localtime_s(&tm_now, &time_t_now);
    #else
        localtime_r(&time_t_now, &tm_now);
    #endif

    std::ostringstream oss;
    oss << std::put_time(&tm_now, "%Y-%m-%d");

    return Value::createString(oss.str());
}

// 타임스탬프를 지정된 형식으로 변환한다
static Value builtin_시간_포맷(const std::vector<Value>& args)
{
    if (args.size() != 2) {
        throw std::runtime_error("시간_포맷() 함수는 정확히 2개의 인자가 필요합니다");
    }

    if (!args[0].isInteger()) {
        throw std::runtime_error("시간_포맷() 함수의 첫 번째 인자는 정수(타임스탬프)여야 합니다");
    }

    if (!args[1].isString()) {
        throw std::runtime_error("시간_포맷() 함수의 두 번째 인자는 문자열(포맷)이어야 합니다");
    }

    int64_t timestamp = args[0].asInteger();
    std::string format = args[1].asString();

    std::time_t time_t_val = static_cast<std::time_t>(timestamp);
    std::tm tm_val;

    #ifdef _WIN32
        localtime_s(&tm_val, &time_t_val);
    #else
        localtime_r(&time_t_val, &tm_val);
    #endif

    std::ostringstream oss;
    oss << std::put_time(&tm_val, format.c_str());

    return Value::createString(oss.str());
}

// 현재 시간을 밀리초 단위 타임스탬프로 반환한다
static Value builtin_타임스탬프(const std::vector<Value>& args)
{
    if (!args.empty()) {
        throw std::runtime_error("타임스탬프() 함수는 인자가 필요하지 않습니다");
    }

    auto now = std::chrono::system_clock::now();
    auto duration = now.time_since_epoch();
    auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(duration).count();

    return Value::createInteger(milliseconds);
}

// 지정된 시간만큼 대기한다 (밀리초)
static Value builtin_슬립(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("슬립() 함수는 정확히 1개의 인자가 필요합니다");
    }

    if (!args[0].isInteger()) {
        throw std::runtime_error("슬립() 함수의 인자는 정수(밀리초)여야 합니다");
    }

    int64_t milliseconds = args[0].asInteger();

    if (milliseconds < 0) {
        throw std::runtime_error("슬립() 함수의 인자는 0 이상이어야 합니다");
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));

    return Value::createNull();
}

// 현재 시간을 HH:MM:SS 형식으로 반환한다
static Value builtin_현재_시각(const std::vector<Value>& args)
{
    if (!args.empty()) {
        throw std::runtime_error("현재_시각() 함수는 인자가 필요하지 않습니다");
    }

    auto now = std::chrono::system_clock::now();
    auto time_t_now = std::chrono::system_clock::to_time_t(now);

    std::tm tm_now;
    #ifdef _WIN32
        localtime_s(&tm_now, &time_t_now);
    #else
        localtime_r(&time_t_now, &tm_now);
    #endif

    std::ostringstream oss;
    oss << std::put_time(&tm_now, "%H:%M:%S");

    return Value::createString(oss.str());
}

// 현재 날짜와 시간을 YYYY-MM-DD HH:MM:SS 형식으로 반환한다
static Value builtin_현재_날짜시간(const std::vector<Value>& args)
{
    if (!args.empty()) {
        throw std::runtime_error("현재_날짜시간() 함수는 인자가 필요하지 않습니다");
    }

    auto now = std::chrono::system_clock::now();
    auto time_t_now = std::chrono::system_clock::to_time_t(now);

    std::tm tm_now;
    #ifdef _WIN32
        localtime_s(&tm_now, &time_t_now);
    #else
        localtime_r(&time_t_now, &tm_now);
    #endif

    std::ostringstream oss;
    oss << std::put_time(&tm_now, "%Y-%m-%d %H:%M:%S");

    return Value::createString(oss.str());
}

// ============================================================================
// 정규표현식 함수
// ============================================================================

/**
 * @brief 정규표현식_일치(문자열, 패턴) - 전체 문자열이 패턴과 일치하는지 확인
 */
static Value builtin_정규표현식_일치(const std::vector<Value>& args)
{
    if (args.size() != 2) {
        throw std::runtime_error("정규표현식_일치(문자열, 패턴): 2개의 인자가 필요합니다");
    }
    if (!args[0].isString() || !args[1].isString()) {
        throw std::runtime_error("정규표현식_일치(문자열, 패턴): 문자열 타입이어야 합니다");
    }

    try {
        std::regex pattern(args[1].asString());
        bool matches = std::regex_match(args[0].asString(), pattern);
        return Value::createBoolean(matches);
    } catch (const std::regex_error& e) {
        throw std::runtime_error("정규표현식 오류: " + std::string(e.what()));
    }
}

/**
 * @brief 정규표현식_검색(문자열, 패턴) - 패턴이 문자열 내에 존재하는지 확인
 */
static Value builtin_정규표현식_검색(const std::vector<Value>& args)
{
    if (args.size() != 2) {
        throw std::runtime_error("정규표현식_검색(문자열, 패턴): 2개의 인자가 필요합니다");
    }
    if (!args[0].isString() || !args[1].isString()) {
        throw std::runtime_error("정규표현식_검색(문자열, 패턴): 문자열 타입이어야 합니다");
    }

    try {
        std::regex pattern(args[1].asString());
        bool found = std::regex_search(args[0].asString(), pattern);
        return Value::createBoolean(found);
    } catch (const std::regex_error& e) {
        throw std::runtime_error("정규표현식 오류: " + std::string(e.what()));
    }
}

/**
 * @brief 정규표현식_모두_찾기(문자열, 패턴) - 모든 일치 항목을 배열로 반환
 */
static Value builtin_정규표현식_모두_찾기(const std::vector<Value>& args)
{
    if (args.size() != 2) {
        throw std::runtime_error("정규표현식_모두_찾기(문자열, 패턴): 2개의 인자가 필요합니다");
    }
    if (!args[0].isString() || !args[1].isString()) {
        throw std::runtime_error("정규표현식_모두_찾기(문자열, 패턴): 문자열 타입이어야 합니다");
    }

    try {
        std::regex pattern(args[1].asString());
        std::string text = args[0].asString();
        std::vector<Value> matches;

        auto begin = std::sregex_iterator(text.begin(), text.end(), pattern);
        auto end = std::sregex_iterator();

        for (std::sregex_iterator i = begin; i != end; ++i) {
            matches.push_back(Value::createString(i->str()));
        }

        return Value::createArray(matches);
    } catch (const std::regex_error& e) {
        throw std::runtime_error("정규표현식 오류: " + std::string(e.what()));
    }
}

/**
 * @brief 정규표현식_치환(문자열, 패턴, 교체) - 패턴과 일치하는 부분을 교체 문자열로 치환
 */
static Value builtin_정규표현식_치환(const std::vector<Value>& args)
{
    if (args.size() != 3) {
        throw std::runtime_error("정규표현식_치환(문자열, 패턴, 교체): 3개의 인자가 필요합니다");
    }
    if (!args[0].isString() || !args[1].isString() || !args[2].isString()) {
        throw std::runtime_error("정규표현식_치환(문자열, 패턴, 교체): 모두 문자열 타입이어야 합니다");
    }

    try {
        std::regex pattern(args[1].asString());
        std::string result = std::regex_replace(args[0].asString(), pattern, args[2].asString());
        return Value::createString(result);
    } catch (const std::regex_error& e) {
        throw std::runtime_error("정규표현식 오류: " + std::string(e.what()));
    }
}

/**
 * @brief 정규표현식_분리(문자열, 패턴) - 패턴으로 문자열을 분리하여 배열 반환
 */
static Value builtin_정규표현식_분리(const std::vector<Value>& args)
{
    if (args.size() != 2) {
        throw std::runtime_error("정규표현식_분리(문자열, 패턴): 2개의 인자가 필요합니다");
    }
    if (!args[0].isString() || !args[1].isString()) {
        throw std::runtime_error("정규표현식_분리(문자열, 패턴): 문자열 타입이어야 합니다");
    }

    try {
        std::regex pattern(args[1].asString());
        std::string text = args[0].asString();
        std::vector<Value> parts;

        std::sregex_token_iterator iter(text.begin(), text.end(), pattern, -1);
        std::sregex_token_iterator end;

        for (; iter != end; ++iter) {
            parts.push_back(Value::createString(*iter));
        }

        return Value::createArray(parts);
    } catch (const std::regex_error& e) {
        throw std::runtime_error("정규표현식 오류: " + std::string(e.what()));
    }
}

/**
 * @brief 이메일_검증(문자열) - 이메일 형식이 유효한지 확인
 */
static Value builtin_이메일_검증(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("이메일_검증(문자열): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("이메일_검증(문자열): 문자열 타입이어야 합니다");
    }

    // 간단한 이메일 패턴
    std::regex pattern(R"(^[a-zA-Z0-9._%+-]+@[a-zA-Z0-9.-]+\.[a-zA-Z]{2,}$)");
    bool valid = std::regex_match(args[0].asString(), pattern);
    return Value::createBoolean(valid);
}

/**
 * @brief URL_검증(문자열) - URL 형식이 유효한지 확인
 */
static Value builtin_URL_검증(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("URL_검증(문자열): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("URL_검증(문자열): 문자열 타입이어야 합니다");
    }

    // 간단한 URL 패턴
    std::regex pattern(R"(^https?://[a-zA-Z0-9.-]+\.[a-zA-Z]{2,}(/.*)?$)");
    bool valid = std::regex_match(args[0].asString(), pattern);
    return Value::createBoolean(valid);
}

/**
 * @brief 전화번호_검증(문자열) - 한국 전화번호 형식이 유효한지 확인
 */
static Value builtin_전화번호_검증(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("전화번호_검증(문자열): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("전화번호_검증(문자열): 문자열 타입이어야 합니다");
    }

    // 한국 전화번호 패턴: 010-XXXX-XXXX, 02-XXX-XXXX, 031-XXX-XXXX 등
    std::regex pattern(R"(^0\d{1,2}-\d{3,4}-\d{4}$)");
    bool valid = std::regex_match(args[0].asString(), pattern);
    return Value::createBoolean(valid);
}

/**
 * @brief 정규표현식_추출(문자열, 패턴) - 첫 번째 일치 항목 추출
 */
static Value builtin_정규표현식_추출(const std::vector<Value>& args)
{
    if (args.size() != 2) {
        throw std::runtime_error("정규표현식_추출(문자열, 패턴): 2개의 인자가 필요합니다");
    }
    if (!args[0].isString() || !args[1].isString()) {
        throw std::runtime_error("정규표현식_추출(문자열, 패턴): 문자열 타입이어야 합니다");
    }

    try {
        std::regex pattern(args[1].asString());
        std::string text = args[0].asString();
        std::smatch match;

        if (std::regex_search(text, match, pattern)) {
            return Value::createString(match.str());
        }

        return Value::createString("");  // 일치하는 항목이 없으면 빈 문자열
    } catch (const std::regex_error& e) {
        throw std::runtime_error("정규표현식 오류: " + std::string(e.what()));
    }
}

/**
 * @brief 정규표현식_개수(문자열, 패턴) - 일치하는 항목의 개수 반환
 */
static Value builtin_정규표현식_개수(const std::vector<Value>& args)
{
    if (args.size() != 2) {
        throw std::runtime_error("정규표현식_개수(문자열, 패턴): 2개의 인자가 필요합니다");
    }
    if (!args[0].isString() || !args[1].isString()) {
        throw std::runtime_error("정규표현식_개수(문자열, 패턴): 문자열 타입이어야 합니다");
    }

    try {
        std::regex pattern(args[1].asString());
        std::string text = args[0].asString();

        auto begin = std::sregex_iterator(text.begin(), text.end(), pattern);
        auto end = std::sregex_iterator();

        int64_t count = std::distance(begin, end);
        return Value::createInteger(count);
    } catch (const std::regex_error& e) {
        throw std::runtime_error("정규표현식 오류: " + std::string(e.what()));
    }
}

// ============================================================================
// 암호화 함수
// ============================================================================

/**
 * @brief URL_인코딩(문자열) - URL 퍼센트 인코딩 (RFC 3986)
 *
 * 영문자·숫자와 `-` `_` `.` `~` 는 그대로 두고, 나머지 바이트(공백, `&`, `=`, 한글의 UTF-8 바이트 등)는
 * `%XX` 로 바꾼다. 쿼리 값처럼 URL 의 한 조각에 넣을 문자열에 쓴다.
 *
 * @code
 * URL_인코딩("a b&c")  // "a%20b%26c"
 * URL_인코딩("한")     // "%ED%95%9C"
 * @endcode
 */
static Value builtin_URL_인코딩(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("URL_인코딩(문자열): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("URL_인코딩(문자열): 문자열 타입이어야 합니다");
    }
    static const char hex[] = "0123456789ABCDEF";
    std::string result;
    for (unsigned char c : args[0].asString()) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            result.push_back(static_cast<char>(c));
        } else {
            result.push_back('%');
            result.push_back(hex[c >> 4]);
            result.push_back(hex[c & 0x0F]);
        }
    }
    return Value::createString(result);
}

/**
 * @brief Base64_인코딩(문자열) - Base64 인코딩
 */
static Value builtin_Base64_인코딩(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("Base64_인코딩(문자열): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("Base64_인코딩(문자열): 문자열 타입이어야 합니다");
    }

    static const char base64_chars[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
        "abcdefghijklmnopqrstuvwxyz"
        "0123456789+/";

    std::string input = args[0].asString();
    std::string result;
    int val = 0;
    int valb = -6;

    for (unsigned char c : input) {
        val = (val << 8) + c;
        valb += 8;
        while (valb >= 0) {
            result.push_back(base64_chars[(val >> valb) & 0x3F]);
            valb -= 6;
        }
    }

    if (valb > -6) {
        result.push_back(base64_chars[((val << 8) >> (valb + 8)) & 0x3F]);
    }

    while (result.size() % 4) {
        result.push_back('=');
    }

    return Value::createString(result);
}

/**
 * @brief Base64_디코딩(문자열) - Base64 디코딩
 */
static Value builtin_Base64_디코딩(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("Base64_디코딩(문자열): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("Base64_디코딩(문자열): 문자열 타입이어야 합니다");
    }

    static const unsigned char base64_table[256] = {
        64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64,
        64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64,
        64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 62, 64, 64, 64, 63,
        52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 64, 64, 64, 64, 64, 64,
        64,  0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14,
        15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 64, 64, 64, 64, 64,
        64, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40,
        41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 64, 64, 64, 64, 64,
        64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64,
        64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64,
        64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64,
        64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64,
        64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64,
        64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64,
        64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64,
        64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64
    };

    std::string input = args[0].asString();
    std::string result;
    int val = 0;
    int valb = -8;

    for (unsigned char c : input) {
        if (base64_table[c] == 64) break;
        val = (val << 6) + base64_table[c];
        valb += 6;
        if (valb >= 0) {
            result.push_back(char((val >> valb) & 0xFF));
            valb -= 8;
        }
    }

    return Value::createString(result);
}

/**
 * @brief 문자열_해시(문자열) - 간단한 해시 생성
 */
static Value builtin_문자열_해시(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("문자열_해시(문자열): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("문자열_해시(문자열): 문자열 타입이어야 합니다");
    }

    std::string input = args[0].asString();
    std::hash<std::string> hasher;
    size_t hash_value = hasher(input);

    std::ostringstream oss;
    oss << std::hex << hash_value;
    return Value::createString(oss.str());
}

/**
 * @brief 파일_해시(경로) - 파일 해시
 */
static Value builtin_파일_해시(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("파일_해시(경로): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("파일_해시(경로): 문자열 타입이어야 합니다");
    }

    std::string path = args[0].asString();

    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(path, security::FileOperation::READ)) {
        throw std::runtime_error("파일 읽기 권한이 거부되었습니다: " + path);
    }

    std::ifstream file(path, std::ios::binary);
    if (!file) {
        throw std::runtime_error("파일을 열 수 없습니다: " + path);
    }

    std::ostringstream oss;
    oss << file.rdbuf();
    std::string content = oss.str();

    std::hash<std::string> hasher;
    size_t hash_value = hasher(content);

    std::ostringstream result;
    result << std::hex << hash_value;
    return Value::createString(result.str());
}

/**
 * @brief 해시_비교(문자열1, 문자열2) - 해시 비교
 */
static Value builtin_해시_비교(const std::vector<Value>& args)
{
    if (args.size() != 2) {
        throw std::runtime_error("해시_비교(문자열1, 문자열2): 2개의 인자가 필요합니다");
    }
    // 체크섬() 은 정수를, 문자열_해시() 는 문자열을 돌려주므로 둘 다 받는다.
    if (!args[0].isString() || !args[1].isString()) {
        return Value::createBoolean(args[0].equals(args[1]));
    }

    std::hash<std::string> hasher;
    size_t hash1 = hasher(args[0].asString());
    size_t hash2 = hasher(args[1].asString());

    return Value::createBoolean(hash1 == hash2);
}

/**
 * @brief 체크섬(문자열) - 간단한 체크섬 계산
 */
static Value builtin_체크섬(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("체크섬(문자열): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("체크섬(문자열): 문자열 타입이어야 합니다");
    }

    std::string input = args[0].asString();
    uint32_t checksum = 0;

    for (unsigned char c : input) {
        checksum = (checksum << 1) | (checksum >> 31);
        checksum += c;
    }

    return Value::createInteger(static_cast<int64_t>(checksum));
}

/**
 * @brief XOR_암호화(문자열, 키) - XOR 암호화
 */
static Value builtin_XOR_암호화(const std::vector<Value>& args)
{
    if (args.size() != 2) {
        throw std::runtime_error("XOR_암호화(문자열, 키): 2개의 인자가 필요합니다");
    }
    if (!args[0].isString() || !args[1].isString()) {
        throw std::runtime_error("XOR_암호화(문자열, 키): 문자열 타입이어야 합니다");
    }

    std::string text = args[0].asString();
    std::string key = args[1].asString();

    if (key.empty()) {
        throw std::runtime_error("키는 비어있을 수 없습니다");
    }

    std::string result;
    size_t key_idx = 0;

    for (char c : text) {
        result.push_back(c ^ key[key_idx]);
        key_idx = (key_idx + 1) % key.length();
    }

    return Value::createString(result);
}

/**
 * @brief XOR_복호화(문자열, 키) - XOR 복호화 (암호화와 동일)
 */
static Value builtin_XOR_복호화(const std::vector<Value>& args)
{
    return builtin_XOR_암호화(args);  // XOR은 대칭
}

/**
 * @brief 시저_암호화(문자열, 이동) - Caesar cipher 암호화
 */
static Value builtin_시저_암호화(const std::vector<Value>& args)
{
    if (args.size() != 2) {
        throw std::runtime_error("시저_암호화(문자열, 이동): 2개의 인자가 필요합니다");
    }
    if (!args[0].isString() || !args[1].isInteger()) {
        throw std::runtime_error("시저_암호화(문자열, 이동): 문자열과 정수 타입이어야 합니다");
    }

    std::string text = args[0].asString();
    int64_t shift = args[1].asInteger();
    std::string result;

    for (char c : text) {
        if (c >= 'a' && c <= 'z') {
            result.push_back('a' + (c - 'a' + shift + 26) % 26);
        } else if (c >= 'A' && c <= 'Z') {
            result.push_back('A' + (c - 'A' + shift + 26) % 26);
        } else {
            result.push_back(c);
        }
    }

    return Value::createString(result);
}

/**
 * @brief 시저_복호화(문자열, 이동) - Caesar cipher 복호화
 */
static Value builtin_시저_복호화(const std::vector<Value>& args)
{
    if (args.size() != 2) {
        throw std::runtime_error("시저_복호화(문자열, 이동): 2개의 인자가 필요합니다");
    }
    if (!args[0].isString() || !args[1].isInteger()) {
        throw std::runtime_error("시저_복호화(문자열, 이동): 문자열과 정수 타입이어야 합니다");
    }

    // 복호화는 -shift로 암호화
    std::vector<Value> decrypt_args = args;
    decrypt_args[1] = Value::createInteger(-args[1].asInteger());
    return builtin_시저_암호화(decrypt_args);
}

/**
 * @brief 랜덤_문자열(길이) - 랜덤 문자열 생성
 */
static Value builtin_랜덤_문자열(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("랜덤_문자열(길이): 1개의 인자가 필요합니다");
    }
    if (!args[0].isInteger()) {
        throw std::runtime_error("랜덤_문자열(길이): 정수 타입이어야 합니다");
    }

    int64_t length = args[0].asInteger();
    if (length < 0) {
        throw std::runtime_error("길이는 0 이상이어야 합니다");
    }

    static const char alphanum[] =
        "0123456789"
        "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
        "abcdefghijklmnopqrstuvwxyz";

    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_int_distribution<> dis(0, sizeof(alphanum) - 2);

    std::string result;
    result.reserve(length);

    for (int64_t i = 0; i < length; ++i) {
        result.push_back(alphanum[dis(gen)]);
    }

    return Value::createString(result);
}

/**
 * @brief 랜덤_숫자(최소, 최대) - 랜덤 정수 생성
 */
static Value builtin_랜덤_숫자(const std::vector<Value>& args)
{
    if (args.size() != 2) {
        throw std::runtime_error("랜덤_숫자(최소, 최대): 2개의 인자가 필요합니다");
    }
    if (!args[0].isInteger() || !args[1].isInteger()) {
        throw std::runtime_error("랜덤_숫자(최소, 최대): 정수 타입이어야 합니다");
    }

    int64_t min = args[0].asInteger();
    int64_t max = args[1].asInteger();

    if (min > max) {
        throw std::runtime_error("최소값은 최대값보다 작거나 같아야 합니다");
    }

    std::random_device rd;
    std::mt19937_64 gen(rd());
    std::uniform_int_distribution<int64_t> dis(min, max);

    return Value::createInteger(dis(gen));
}

#ifndef KINGSEJONG_WASM
// ============================================================================
// HTTP 클라이언트 함수
// ============================================================================

/**
 * @brief 보안 검사를 거치며 HTTP 요청을 보내고, 리다이렉트도 hop 마다 다시 검사한다.
 *
 * httplib 의 set_follow_location(true) 는 Location 헤더를 검사 없이 따라가므로,
 * 공개 URL 이 사설 IP 로 리다이렉트되면 SSRF 차단이 무력화된다. 여기서는 직접
 * 따라가며 매 hop 의 URL 을 NetworkSecurityManager 에 묻는다. 301/302 뒤의 POST 와
 * 303 은 브라우저 관례대로 GET 으로 바뀐다.
 */
static httplib::Result performHttpRequest(std::string method, std::string url,
                                          const httplib::Headers& headers, std::string body)
{
    constexpr int kMaxRedirects = 5;
    for (int hop = 0;; ++hop) {
        if (!security::NetworkSecurityManager::checkHttpAccess(url)) {
            throw std::runtime_error("접근이 차단된 URL입니다: " + url);
        }

        // URL 파싱 (http://host[:port]/path 형식)
        size_t scheme_pos = url.find("://");
        if (scheme_pos == std::string::npos) {
            throw std::runtime_error("잘못된 URL 형식입니다. http:// 또는 https://로 시작해야 합니다");
        }
        std::string scheme = url.substr(0, scheme_pos);
        size_t path_pos = url.find('/', scheme_pos + 3);
        std::string host = (path_pos == std::string::npos)
            ? url.substr(scheme_pos + 3)
            : url.substr(scheme_pos + 3, path_pos - (scheme_pos + 3));
        std::string path = (path_pos == std::string::npos) ? "/" : url.substr(path_pos);

        // HTTP 클라이언트 생성 (현재는 HTTP만 지원)
        if (scheme != "http") {
            throw std::runtime_error("현재는 HTTP만 지원합니다 (HTTPS는 향후 추가 예정)");
        }
        httplib::Client cli(host);
        cli.set_follow_location(false);

        // 본문 형식: 호출자가 Content-Type 헤더를 주면 그것을 쓰고(httplib 가 content_type 인자로
        // 덮어쓰지 않도록 헤더에서 뺀다), 없으면 application/json
        std::string content_type = "application/json";
        httplib::Headers request_headers;
        for (const auto& [name, value] : headers) {
            std::string lower = name;
            std::transform(lower.begin(), lower.end(), lower.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (lower == "content-type") {
                content_type = value;
            } else {
                request_headers.emplace(name, value);
            }
        }

        httplib::Result res;
        if (method == "GET") {
            res = cli.Get(path, headers);
        } else if (method == "POST") {
            res = cli.Post(path, request_headers, body, content_type);
        } else if (method == "PUT") {
            res = cli.Put(path, request_headers, body, content_type);
        } else if (method == "DELETE") {
            res = cli.Delete(path, headers);
        } else {
            throw std::runtime_error("지원하지 않는 HTTP 메서드: " + method);
        }
        if (!res) {
            throw std::runtime_error("HTTP 요청 실패");
        }

        int status = res->status;
        bool redirect = status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
        if (!redirect || !res->has_header("Location")) {
            return res;
        }
        if (hop >= kMaxRedirects) {
            throw std::runtime_error("리다이렉트가 너무 많습니다: " + url);
        }
        std::string location = res->get_header_value("Location");
        if (location.rfind("http://", 0) == 0 || location.rfind("https://", 0) == 0) {
            url = location;
        } else if (!location.empty() && location[0] == '/') {
            url = scheme + "://" + host + location;
        } else {
            throw std::runtime_error("지원하지 않는 Location 헤더입니다: " + location);
        }
        if (status == 303 || ((status == 301 || status == 302) && method == "POST")) {
            method = "GET";
            body.clear();
        }
    }
}

/**
 * @brief HTTP_GET(URL) - HTTP GET 요청
 *
 * @param args 인자 배열
 *   - `[0]` URL (문자열)
 * @return 맵 { "상태": 상태코드, "본문": 응답본문, "헤더": 헤더맵 }
 */
static Value builtin_HTTP_GET(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("HTTP_GET(URL): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("HTTP_GET(URL): 문자열 타입이어야 합니다");
    }

    std::string url = args[0].asString();

    // 보안 검사
    if (!security::NetworkSecurityManager::checkHttpAccess(url)) {
        throw std::runtime_error("HTTP_GET: 접근이 차단된 URL입니다: " + url);
    }

    try {
        httplib::Result res = performHttpRequest("GET", url, httplib::Headers{}, "");

        // 결과를 [["key", value], ...] 형태로 생성
        std::vector<Value> result;

        // 상태 코드
        std::vector<Value> status_pair;
        status_pair.push_back(Value::createString("상태"));
        status_pair.push_back(Value::createInteger(res->status));
        result.push_back(Value::createArray(status_pair));

        // 본문
        std::vector<Value> body_pair;
        body_pair.push_back(Value::createString("본문"));
        body_pair.push_back(Value::createString(res->body));
        result.push_back(Value::createArray(body_pair));

        // 헤더들을 배열로 변환
        std::vector<Value> headers_array;
        for (const auto& [key, val] : res->headers) {
            std::vector<Value> header_pair;
            header_pair.push_back(Value::createString(key));
            header_pair.push_back(Value::createString(val));
            headers_array.push_back(Value::createArray(header_pair));
        }

        std::vector<Value> headers_pair;
        headers_pair.push_back(Value::createString("헤더"));
        headers_pair.push_back(Value::createArray(headers_array));
        result.push_back(Value::createArray(headers_pair));

        return Value::createArray(result);
    } catch (const std::exception& e) {
        throw std::runtime_error("HTTP_GET 에러: " + std::string(e.what()));
    }
}

/**
 * @brief HTTP_POST(URL, 본문) - HTTP POST 요청
 *
 * @param args 인자 배열
 *   - `[0]` URL (문자열)
 *   - `[1]` 본문 (문자열)
 * @return 맵 { "상태": 상태코드, "본문": 응답본문, "헤더": 헤더맵 }
 */
static Value builtin_HTTP_POST(const std::vector<Value>& args)
{
    if (args.size() != 2) {
        throw std::runtime_error("HTTP_POST(URL, 본문): 2개의 인자가 필요합니다");
    }
    if (!args[0].isString() || !args[1].isString()) {
        throw std::runtime_error("HTTP_POST(URL, 본문): 문자열 타입이어야 합니다");
    }

    std::string url = args[0].asString();
    std::string body = args[1].asString();

    // 보안 검사
    if (!security::NetworkSecurityManager::checkHttpAccess(url)) {
        throw std::runtime_error("HTTP_POST: 접근이 차단된 URL입니다: " + url);
    }

    try {
        httplib::Result res = performHttpRequest("POST", url, httplib::Headers{}, body);

        // 결과를 [["key", value], ...] 형태로 생성
        std::vector<Value> result;

        // 상태 코드
        std::vector<Value> status_pair;
        status_pair.push_back(Value::createString("상태"));
        status_pair.push_back(Value::createInteger(res->status));
        result.push_back(Value::createArray(status_pair));

        // 본문
        std::vector<Value> body_pair;
        body_pair.push_back(Value::createString("본문"));
        body_pair.push_back(Value::createString(res->body));
        result.push_back(Value::createArray(body_pair));

        // 헤더들을 배열로 변환
        std::vector<Value> headers_array;
        for (const auto& [key, val] : res->headers) {
            std::vector<Value> header_pair;
            header_pair.push_back(Value::createString(key));
            header_pair.push_back(Value::createString(val));
            headers_array.push_back(Value::createArray(header_pair));
        }

        std::vector<Value> headers_pair;
        headers_pair.push_back(Value::createString("헤더"));
        headers_pair.push_back(Value::createArray(headers_array));
        result.push_back(Value::createArray(headers_pair));

        return Value::createArray(result);
    } catch (const std::exception& e) {
        throw std::runtime_error("HTTP_POST 에러: " + std::string(e.what()));
    }
}

/**
 * @brief HTTP_요청(메서드, URL, 헤더맵, 본문) - 일반 HTTP 요청
 *
 * @param args 인자 배열
 *   - `[0]` 메서드 (문자열: "GET", "POST", "PUT", "DELETE" 등)
 *   - `[1]` URL (문자열)
 *   - `[2]` 헤더맵 (맵, 선택)
 *   - `[3]` 본문 (문자열, 선택)
 * @return 맵 { "상태": 상태코드, "본문": 응답본문, "헤더": 헤더맵 }
 */
static Value builtin_HTTP_요청(const std::vector<Value>& args)
{
    if (args.size() < 2 || args.size() > 4) {
        throw std::runtime_error("HTTP_요청(메서드, URL, [헤더], [본문]): 2-4개의 인자가 필요합니다");
    }
    if (!args[0].isString() || !args[1].isString()) {
        throw std::runtime_error("HTTP_요청: 메서드와 URL은 문자열이어야 합니다");
    }

    std::string method = args[0].asString();
    std::string url = args[1].asString();
    std::string body = "";

    // 보안 검사
    if (!security::NetworkSecurityManager::checkHttpAccess(url)) {
        throw std::runtime_error("HTTP_요청: 접근이 차단된 URL입니다: " + url);
    }

    httplib::Headers headers;

    // 헤더 파싱 (선택) - [["key", "value"], ...] 형태의 배열
    if (args.size() >= 3 && args[2].isArray()) {
        auto header_array = args[2].asArray();
        for (const auto& pair : header_array) {
            if (pair.isArray() && pair.asArray().size() == 2) {
                auto pair_arr = pair.asArray();
                if (pair_arr[0].isString() && pair_arr[1].isString()) {
                    headers.emplace(pair_arr[0].asString(), pair_arr[1].asString());
                }
            }
        }
    }

    // 본문 파싱 (선택)
    if (args.size() >= 4 && args[3].isString()) {
        body = args[3].asString();
    }

    try {
        httplib::Result res = performHttpRequest(method, url, headers, body);

        // 결과를 [["key", value], ...] 형태로 생성
        std::vector<Value> result;

        // 상태 코드
        std::vector<Value> status_pair;
        status_pair.push_back(Value::createString("상태"));
        status_pair.push_back(Value::createInteger(res->status));
        result.push_back(Value::createArray(status_pair));

        // 본문
        std::vector<Value> body_pair;
        body_pair.push_back(Value::createString("본문"));
        body_pair.push_back(Value::createString(res->body));
        result.push_back(Value::createArray(body_pair));

        // 헤더들을 배열로 변환
        std::vector<Value> headers_array;
        for (const auto& [key, val] : res->headers) {
            std::vector<Value> header_pair;
            header_pair.push_back(Value::createString(key));
            header_pair.push_back(Value::createString(val));
            headers_array.push_back(Value::createArray(header_pair));
        }

        std::vector<Value> headers_pair;
        headers_pair.push_back(Value::createString("헤더"));
        headers_pair.push_back(Value::createArray(headers_array));
        result.push_back(Value::createArray(headers_pair));

        return Value::createArray(result);
    } catch (const std::exception& e) {
        throw std::runtime_error("HTTP_요청 에러: " + std::string(e.what()));
    }
}

#endif // KINGSEJONG_WASM

// ============================================================================
// SQLite 데이터베이스 함수
// ============================================================================

#ifdef KINGSEJONG_HAS_SQLITE
// DB 연결 관리
static std::unordered_map<int64_t, sqlite3*> db_connections;
static int64_t next_db_id = 1;

/**
 * @brief DB_열기(경로) - SQLite 데이터베이스 열기
 *
 * @param args 인자 배열
 *   - `[0]` 파일 경로 (문자열)
 * @return DB 연결 ID (정수)
 */
static Value builtin_DB_열기(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("DB_열기(경로): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("DB_열기(경로): 문자열 타입이어야 합니다");
    }

    std::string path = args[0].asString();
    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(path, security::FileOperation::WRITE)) {
        throw std::runtime_error("데이터베이스 열기 권한이 거부되었습니다: " + path);
    }

    // SQLite 는 file: 로 시작하는 이름을 URI 로 읽고 .. 을 스스로 지워, 검사한 것과 다른 파일을 열 수 있다.
    // 제한이 있으면 검사한 경로를 연다. 그 경로에는 .. 도 링크도 없어 SQLite 와 운영체제가 같은 파일로 읽는다
    std::string checkedPath = path;
    if (security::SecurityManager::hasRestrictions() && path != ":memory:") {
        const auto normalized = security::SecurityManager::normalizePath(path);
        if (!normalized) {
            throw std::runtime_error("데이터베이스 열기 권한이 거부되었습니다: " + path);
        }
#if defined(_WIN32)
        // normalizePath 가 스트림을 떼므로, 그대로 넘기면 스트림 대신 본체 파일을 열게 된다
        if (security::SecurityManager::stripWindowsStreams(path) != path) {
            throw std::runtime_error("데이터베이스를 열 수 없습니다: " + path);
        }
#endif
        checkedPath = *normalized;
    }
    sqlite3* db = nullptr;

    int rc = sqlite3_open(checkedPath.c_str(), &db);
    if (rc != SQLITE_OK) {
        std::string error = "데이터베이스를 열 수 없습니다: " + std::string(sqlite3_errmsg(db));
        sqlite3_close(db);
        throw std::runtime_error(error);
    }

    int64_t db_id = next_db_id++;
    db_connections[db_id] = db;

    return Value::createInteger(db_id);
}

/**
 * @brief DB_닫기(연결ID) - 데이터베이스 연결 닫기
 *
 * @param args 인자 배열
 *   - `[0]` DB 연결 ID (정수)
 * @return null
 */
static Value builtin_DB_닫기(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("DB_닫기(연결ID): 1개의 인자가 필요합니다");
    }
    if (!args[0].isInteger()) {
        throw std::runtime_error("DB_닫기(연결ID): 정수 타입이어야 합니다");
    }

    int64_t db_id = args[0].asInteger();
    auto it = db_connections.find(db_id);
    if (it == db_connections.end()) {
        throw std::runtime_error("유효하지 않은 DB 연결 ID입니다");
    }

    sqlite3_close(it->second);
    db_connections.erase(it);

    return Value::createNull();
}

/**
 * @brief SQL 한 문장을 준비해 값을 바인딩하고 실행한다 (DB_실행·DB_쿼리의 세 번째 인자)
 *
 * SQL 안의 `?` 자리에 매개변수 배열의 값을 차례로 넣는다. 값은 SQL 텍스트에 이어 붙이지 않고
 * SQLite 가 값으로만 다루므로, 외부 입력을 넣어도 SQL 로 해석되지 않는다.
 * 정수·실수·문자열·논리(1/0)·없음(NULL)을 받는다.
 *
 * @param results 결과 행을 담을 배열. nullptr 이면 행을 버린다(DB_실행)
 */
static void run_bound_statement(sqlite3* db, const std::string& sql, const std::vector<Value>& params,
                                std::vector<Value>* results, const char* who)
{
    sqlite3_stmt* stmt = nullptr;
    const char* tail = nullptr;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &stmt, &tail) != SQLITE_OK) {
        throw std::runtime_error(std::string(who) + " 오류: " + sqlite3_errmsg(db));
    }
    // 준비한 문장을 어떤 경로로 나가든 해제한다
    std::unique_ptr<sqlite3_stmt, int (*)(sqlite3_stmt*)> guard(stmt, sqlite3_finalize);

    if (tail && std::string(tail).find_first_not_of(" \t\r\n;") != std::string::npos) {
        throw std::runtime_error(std::string(who) + ": 매개변수를 쓸 때는 SQL 문장을 하나만 줄 수 있습니다");
    }
    int expected = sqlite3_bind_parameter_count(stmt);
    if (expected != static_cast<int>(params.size())) {
        throw std::runtime_error(std::string(who) + ": SQL 의 자리표시자는 " + std::to_string(expected) +
                                 "개인데 매개변수는 " + std::to_string(params.size()) + "개입니다");
    }
    for (int i = 0; i < expected; ++i) {
        const Value& v = params[static_cast<size_t>(i)];
        int rc = SQLITE_OK;
        if (v.isInteger()) {
            rc = sqlite3_bind_int64(stmt, i + 1, v.asInteger());
        } else if (v.isFloat()) {
            rc = sqlite3_bind_double(stmt, i + 1, v.asFloat());
        } else if (v.isString()) {
            const std::string& text = v.asString();
            rc = sqlite3_bind_text(stmt, i + 1, text.c_str(), static_cast<int>(text.size()), SQLITE_TRANSIENT);
        } else if (v.isBoolean()) {
            rc = sqlite3_bind_int(stmt, i + 1, v.asBoolean() ? 1 : 0);
        } else if (v.isNull()) {
            rc = sqlite3_bind_null(stmt, i + 1);
        } else {
            throw std::runtime_error(std::string(who) + ": 매개변수는 정수·실수·문자열·논리·없음만 쓸 수 있습니다 (" +
                                     std::to_string(i + 1) + "번째)");
        }
        if (rc != SQLITE_OK) {
            throw std::runtime_error(std::string(who) + " 오류: " + sqlite3_errmsg(db));
        }
    }

    int columns = sqlite3_column_count(stmt);
    int rc = 0;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        if (!results) {
            continue;
        }
        // DB_쿼리(연결ID, SQL) 과 같은 모양: 첫 행이 있을 때 컬럼 이름 행을 먼저 넣고, 값은 문자열이나 없음
        if (results->empty()) {
            std::vector<Value> names;
            for (int c = 0; c < columns; ++c) {
                names.push_back(Value::createString(sqlite3_column_name(stmt, c)));
            }
            results->push_back(Value::createArray(names));
        }
        std::vector<Value> row;
        for (int c = 0; c < columns; ++c) {
            const unsigned char* text = sqlite3_column_text(stmt, c);
            row.push_back(text ? Value::createString(reinterpret_cast<const char*>(text)) : Value::createNull());
        }
        results->push_back(Value::createArray(row));
    }
    if (rc != SQLITE_DONE) {
        throw std::runtime_error(std::string(who) + " 오류: " + sqlite3_errmsg(db));
    }
}

/**
 * @brief DB_실행(연결ID, SQL) - SQL 실행 (INSERT, UPDATE, DELETE 등)
 *
 * @param args 인자 배열
 *   - `[0]` DB 연결 ID (정수)
 *   - `[1]` SQL 문장 (문자열)
 *   - `[2]` (선택) `?` 자리에 넣을 값 배열. 주면 문장 하나만 실행한다
 * @return null
 */
static Value builtin_DB_실행(const std::vector<Value>& args)
{
    if (args.size() != 2 && args.size() != 3) {
        throw std::runtime_error("DB_실행(연결ID, SQL, [매개변수]): 2개 또는 3개의 인자가 필요합니다");
    }
    if (!args[0].isInteger() || !args[1].isString()) {
        throw std::runtime_error("DB_실행: 첫 번째는 정수, 두 번째는 문자열이어야 합니다");
    }
    if (args.size() == 3 && !args[2].isArray()) {
        throw std::runtime_error("DB_실행: 세 번째 인자(매개변수)는 배열이어야 합니다");
    }

    int64_t db_id = args[0].asInteger();
    std::string sql = args[1].asString();

    auto it = db_connections.find(db_id);
    if (it == db_connections.end()) {
        throw std::runtime_error("유효하지 않은 DB 연결 ID입니다");
    }

    if (args.size() == 3) {
        run_bound_statement(it->second, sql, args[2].asArray(), nullptr, "DB_실행");
        return Value::createNull();
    }

    char* error_msg = nullptr;
    int rc = sqlite3_exec(it->second, sql.c_str(), nullptr, nullptr, &error_msg);

    if (rc != SQLITE_OK) {
        std::string error = "SQL 실행 오류: " + std::string(error_msg);
        sqlite3_free(error_msg);
        throw std::runtime_error(error);
    }

    return Value::createNull();
}

/**
 * @brief DB_쿼리(연결ID, SQL) - SQL 쿼리 실행 및 결과 반환
 *
 * @param args 인자 배열
 *   - `[0]` DB 연결 ID (정수)
 *   - `[1]` SQL SELECT 문장 (문자열)
 *   - `[2]` (선택) `?` 자리에 넣을 값 배열
 * @return 결과 배열 [["col1", "col2", ...], [val1, val2, ...], ...]
 */
static int query_callback(void* data, int argc, char** argv, char** col_names)
{
    auto* results = static_cast<std::vector<Value>*>(data);

    // 첫 번째 행이면 컬럼 이름 추가
    if (results->empty()) {
        std::vector<Value> columns;
        for (int i = 0; i < argc; i++) {
            columns.push_back(Value::createString(col_names[i]));
        }
        results->push_back(Value::createArray(columns));
    }

    // 데이터 행 추가
    std::vector<Value> row;
    for (int i = 0; i < argc; i++) {
        if (argv[i]) {
            row.push_back(Value::createString(argv[i]));
        } else {
            row.push_back(Value::createNull());
        }
    }
    results->push_back(Value::createArray(row));

    return 0;
}

static Value builtin_DB_쿼리(const std::vector<Value>& args)
{
    if (args.size() != 2 && args.size() != 3) {
        throw std::runtime_error("DB_쿼리(연결ID, SQL, [매개변수]): 2개 또는 3개의 인자가 필요합니다");
    }
    if (!args[0].isInteger() || !args[1].isString()) {
        throw std::runtime_error("DB_쿼리: 첫 번째는 정수, 두 번째는 문자열이어야 합니다");
    }
    if (args.size() == 3 && !args[2].isArray()) {
        throw std::runtime_error("DB_쿼리: 세 번째 인자(매개변수)는 배열이어야 합니다");
    }

    int64_t db_id = args[0].asInteger();
    std::string sql = args[1].asString();

    auto it = db_connections.find(db_id);
    if (it == db_connections.end()) {
        throw std::runtime_error("유효하지 않은 DB 연결 ID입니다");
    }

    std::vector<Value> results;
    if (args.size() == 3) {
        run_bound_statement(it->second, sql, args[2].asArray(), &results, "DB_쿼리");
        return Value::createArray(results);
    }

    char* error_msg = nullptr;
    int rc = sqlite3_exec(it->second, sql.c_str(), query_callback, &results, &error_msg);

    if (rc != SQLITE_OK) {
        std::string error = "SQL 쿼리 오류: " + std::string(error_msg);
        sqlite3_free(error_msg);
        throw std::runtime_error(error);
    }

    return Value::createArray(results);
}

/**
 * @brief DB_마지막_ID(연결ID) - 마지막 INSERT의 ROWID 반환
 *
 * @param args 인자 배열
 *   - `[0]` DB 연결 ID (정수)
 * @return 마지막 삽입 ID (정수)
 */
static Value builtin_DB_마지막_ID(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("DB_마지막_ID(연결ID): 1개의 인자가 필요합니다");
    }
    if (!args[0].isInteger()) {
        throw std::runtime_error("DB_마지막_ID(연결ID): 정수 타입이어야 합니다");
    }

    int64_t db_id = args[0].asInteger();
    auto it = db_connections.find(db_id);
    if (it == db_connections.end()) {
        throw std::runtime_error("유효하지 않은 DB 연결 ID입니다");
    }

    int64_t last_id = sqlite3_last_insert_rowid(it->second);
    return Value::createInteger(last_id);
}

/**
 * @brief DB_영향받은_행수(연결ID) - 마지막 쿼리로 영향받은 행 수
 *
 * @param args 인자 배열
 *   - `[0]` DB 연결 ID (정수)
 * @return 영향받은 행 수 (정수)
 */
static Value builtin_DB_영향받은_행수(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("DB_영향받은_행수(연결ID): 1개의 인자가 필요합니다");
    }
    if (!args[0].isInteger()) {
        throw std::runtime_error("DB_영향받은_행수(연결ID): 정수 타입이어야 합니다");
    }

    int64_t db_id = args[0].asInteger();
    auto it = db_connections.find(db_id);
    if (it == db_connections.end()) {
        throw std::runtime_error("유효하지 않은 DB 연결 ID입니다");
    }

    int changes = sqlite3_changes(it->second);
    return Value::createInteger(changes);
}
#endif  // KINGSEJONG_HAS_SQLITE

// ============================================================================
// 테스트 프레임워크 - Assert 함수
// ============================================================================

/**
 * @brief assert(조건, 메시지) - 조건이 거짓이면 에러
 */
static Value builtin_assert(const std::vector<Value>& args)
{
    if (args.size() < 1 || args.size() > 2) {
        throw std::runtime_error("assert(조건, [메시지]): 1-2개의 인자가 필요합니다");
    }

    bool condition = args[0].isTruthy();

    if (!condition) {
        std::string message = "Assertion failed";
        if (args.size() == 2 && args[1].isString()) {
            message = args[1].asString();
        }
        throw std::runtime_error(message);
    }

    return Value::createNull();
}

/**
 * @brief assert_같음(실제, 기대) - 두 값이 같은지 확인
 */
static Value builtin_assert_같음(const std::vector<Value>& args)
{
    if (args.size() != 2) {
        throw std::runtime_error("assert_같음(실제, 기대): 2개의 인자가 필요합니다");
    }

    const Value& actual = args[0];
    const Value& expected = args[1];

    // 값 비교
    bool equal = false;

    // 타입별 비교
    if (actual.isInteger() && expected.isInteger()) {
        equal = (actual.asInteger() == expected.asInteger());
    } else if (actual.isFloat() && expected.isFloat()) {
        equal = (actual.asFloat() == expected.asFloat());
    } else if (actual.isString() && expected.isString()) {
        equal = (actual.asString() == expected.asString());
    } else if (actual.isBoolean() && expected.isBoolean()) {
        equal = (actual.asBoolean() == expected.asBoolean());
    } else if (actual.isNull() && expected.isNull()) {
        equal = true;
    } else if (actual.isArray() && expected.isArray()) {
        // 배열 비교
        auto actualArr = actual.asArray();
        auto expectedArr = expected.asArray();
        if (actualArr.size() != expectedArr.size()) {
            equal = false;
        } else {
            equal = true;
            for (size_t i = 0; i < actualArr.size(); i++) {
                std::vector<Value> compareArgs = {actualArr[i], expectedArr[i]};
                try {
                    builtin_assert_같음(compareArgs);
                } catch (...) {
                    equal = false;
                    break;
                }
            }
        }
    } else {
        // 타입이 다르면 실패
        equal = false;
    }

    if (!equal) {
        std::string message = "값이 다릅니다. 기대: " + expected.toString() +
                            ", 실제: " + actual.toString();
        throw std::runtime_error(message);
    }

    return Value::createNull();
}

/**
 * @brief assert_다름(실제, 기대) - 두 값이 다른지 확인
 */
static Value builtin_assert_다름(const std::vector<Value>& args)
{
    if (args.size() != 2) {
        throw std::runtime_error("assert_다름(실제, 기대): 2개의 인자가 필요합니다");
    }

    try {
        builtin_assert_같음(args);
        // 같으면 에러
        std::string message = "값이 같습니다: " + args[0].toString();
        throw std::runtime_error(message);
    } catch (const std::runtime_error& e) {
        std::string errMsg = e.what();
        // "값이 다릅니다"로 시작하면 성공
        if (errMsg.find("값이 다릅니다") == 0) {
            return Value::createNull();
        }
        // 그 외는 재발생
        throw;
    }
}

/**
 * @brief assert_근사(실제, 기대[, 허용오차]) - 두 수가 허용오차 안에서 같은지 확인
 *
 * 실수 == 는 정확히 비교하므로, 계산 오차가 섞인 실수 결과는 이 함수로 확인한다.
 * |실제 - 기대| <= 허용오차 * max(1, |실제|, |기대|) 이면 통과한다(작은 수는 절대 오차, 큰 수는 상대 오차).
 * 허용오차를 빼면 1e-9. 무한대는 같은 부호의 무한대와만 같고, NaN 은 무엇과도 같지 않다.
 */
static Value builtin_assert_근사(const std::vector<Value>& args)
{
    if (args.size() != 2 && args.size() != 3) {
        throw std::runtime_error("assert_근사(실제, 기대[, 허용오차]): 2개 또는 3개의 인자가 필요합니다");
    }
    auto toNumber = [](const Value& v, const char* name) {
        if (v.isInteger()) return static_cast<double>(v.asInteger());
        if (v.isFloat()) return v.asFloat();
        throw std::runtime_error(std::string("assert_근사(): ") + name + " 는 수여야 합니다");
    };
    double actual = toNumber(args[0], "실제");
    double expected = toNumber(args[1], "기대");
    double tolerance = args.size() == 3 ? toNumber(args[2], "허용오차") : 1e-9;
    if (!(tolerance >= 0.0)) {
        throw std::runtime_error("assert_근사(): 허용오차는 0 이상이어야 합니다");
    }

    bool close = actual == expected;
    if (!close && std::isfinite(actual) && std::isfinite(expected)) {
        double scale = std::max({1.0, std::abs(actual), std::abs(expected)});
        close = std::abs(actual - expected) <= tolerance * scale;
    }
    if (!close) {
        throw std::runtime_error("값이 허용오차 밖입니다. 기대: " + args[1].toString() +
                                 ", 실제: " + args[0].toString() +
                                 ", 허용오차: " + common::formatFloat(tolerance));
    }
    return Value::createNull();
}

/**
 * @brief assert_참(값) - 값이 참인지 확인
 */
static Value builtin_assert_참(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("assert_참(값): 1개의 인자가 필요합니다");
    }

    if (!args[0].isTruthy()) {
        std::string message = "값이 거짓입니다: " + args[0].toString();
        throw std::runtime_error(message);
    }

    return Value::createNull();
}

/**
 * @brief assert_거짓(값) - 값이 거짓인지 확인
 */
static Value builtin_assert_거짓(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("assert_거짓(값): 1개의 인자가 필요합니다");
    }

    if (args[0].isTruthy()) {
        std::string message = "값이 참입니다: " + args[0].toString();
        throw std::runtime_error(message);
    }

    return Value::createNull();
}

// ============================================================================
// OS 및 파일 시스템 함수
// ============================================================================

/**
 * @brief 환경변수_읽기(이름) - 환경 변수 읽기
 */
static Value builtin_환경변수_읽기(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("환경변수_읽기(이름): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("환경변수_읽기(이름): 문자열 타입이어야 합니다");
    }

    std::string name = args[0].asString();
    const char* value = std::getenv(name.c_str());

    if (value == nullptr) {
        return Value::createString("");
    }

    return Value::createString(value);
}

/**
 * @brief 환경변수_쓰기(이름, 값) - 환경 변수 설정
 */
static Value builtin_환경변수_쓰기(const std::vector<Value>& args)
{
    if (args.size() != 2) {
        throw std::runtime_error("환경변수_쓰기(이름, 값): 2개의 인자가 필요합니다");
    }
    if (!args[0].isString() || !args[1].isString()) {
        throw std::runtime_error("환경변수_쓰기(이름, 값): 문자열 타입이어야 합니다");
    }

    std::string name = args[0].asString();
    // 보안 검사
    if (!security::SecurityManager::checkEnvironmentWrite()) {
        throw std::runtime_error("환경변수_쓰기: 샌드박스 모드에서는 환경변수를 변경할 수 없습니다: " + name);
    }
    std::string value = args[1].asString();

#ifdef _WIN32
    _putenv_s(name.c_str(), value.c_str());
#else
    setenv(name.c_str(), value.c_str(), 1);
#endif

    return Value::createBoolean(true);
}

/**
 * @brief 환경변수_존재하는가(이름) - 환경 변수 존재 여부
 */
static Value builtin_환경변수_존재하는가(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("환경변수_존재하는가(이름): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("환경변수_존재하는가(이름): 문자열 타입이어야 합니다");
    }

    std::string name = args[0].asString();
    const char* value = std::getenv(name.c_str());

    return Value::createBoolean(value != nullptr);
}

/**
 * @brief 환경변수_삭제(이름) - 환경 변수 삭제
 */
static Value builtin_환경변수_삭제(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("환경변수_삭제(이름): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("환경변수_삭제(이름): 문자열 타입이어야 합니다");
    }

    std::string name = args[0].asString();
    // 보안 검사
    if (!security::SecurityManager::checkEnvironmentWrite()) {
        throw std::runtime_error("환경변수_삭제: 샌드박스 모드에서는 환경변수를 변경할 수 없습니다: " + name);
    }

#ifdef _WIN32
    _putenv_s(name.c_str(), "");
#else
    unsetenv(name.c_str());
#endif

    return Value::createBoolean(true);
}

/**
 * @brief 디렉토리_변경(경로) - 작업 디렉토리 변경
 */
static Value builtin_디렉토리_변경(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("디렉토리_변경(경로): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("디렉토리_변경(경로): 문자열 타입이어야 합니다");
    }

    std::string path = args[0].asString();
    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(path, security::FileOperation::READ)) {
        throw std::runtime_error("디렉토리 변경 권한이 거부되었습니다: " + path);
    }

    try {
        std::filesystem::current_path(path);
        return Value::createBoolean(true);
    } catch (const std::exception& e) {
        throw std::runtime_error("디렉토리를 변경할 수 없습니다: " + std::string(e.what()));
    }
}

/**
 * @brief 디렉토리_나열(경로) - 디렉토리 내용 나열
 */
static Value builtin_디렉토리_나열(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("디렉토리_나열(경로): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("디렉토리_나열(경로): 문자열 타입이어야 합니다");
    }

    std::string path = args[0].asString();
    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(path, security::FileOperation::READ)) {
        throw std::runtime_error("디렉토리 읽기 권한이 거부되었습니다: " + path);
    }

    try {
        std::vector<Value> entries;
        for (const auto& entry : std::filesystem::directory_iterator(path)) {
            entries.push_back(Value::createString(entry.path().filename().string()));
        }
        std::sort(entries.begin(), entries.end(),
                  [](const Value& a, const Value& b) { return a.asString() < b.asString(); });
        return Value::createArray(entries);
    } catch (const std::exception& e) {
        throw std::runtime_error("디렉토리를 나열할 수 없습니다: " + std::string(e.what()));
    }
}

/**
 * @brief 디렉토리인가(경로) - 디렉토리 여부 확인
 */
static Value builtin_디렉토리인가(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("디렉토리인가(경로): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("디렉토리인가(경로): 문자열 타입이어야 합니다");
    }

    std::string path = args[0].asString();
    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(path, security::FileOperation::READ)) {
        throw std::runtime_error("경로 조회 권한이 거부되었습니다: " + path);
    }

    try {
        return Value::createBoolean(std::filesystem::is_directory(path));
    } catch (const std::exception&) {
        return Value::createBoolean(false);
    }
}

/**
 * @brief 임시_디렉토리() - 임시 디렉토리 경로
 */
static Value builtin_임시_디렉토리(const std::vector<Value>& args)
{
    if (args.size() != 0) {
        throw std::runtime_error("임시_디렉토리(): 인자가 필요하지 않습니다");
    }

    try {
        auto path = std::filesystem::temp_directory_path();
        return Value::createString(path.string());
    } catch (const std::exception& e) {
        throw std::runtime_error("임시 디렉토리를 읽을 수 없습니다: " + std::string(e.what()));
    }
}

/**
 * @brief 파일_존재하는가(경로) - 파일 존재 여부
 */
static Value builtin_파일_존재하는가(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("파일_존재하는가(경로): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("파일_존재하는가(경로): 문자열 타입이어야 합니다");
    }

    std::string path = args[0].asString();

    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(path, security::FileOperation::READ)) {
        throw std::runtime_error("파일 읽기 권한이 거부되었습니다: " + path);
    }

    try {
        return Value::createBoolean(std::filesystem::exists(path));
    } catch (const std::exception&) {
        return Value::createBoolean(false);
    }
}

/**
 * @brief 파일_복사(출발, 목적) - 파일 복사
 */
static Value builtin_파일_복사(const std::vector<Value>& args)
{
    if (args.size() != 2) {
        throw std::runtime_error("파일_복사(출발, 목적): 2개의 인자가 필요합니다");
    }
    if (!args[0].isString() || !args[1].isString()) {
        throw std::runtime_error("파일_복사(출발, 목적): 문자열 타입이어야 합니다");
    }

    std::string from = args[0].asString();
    std::string to = args[1].asString();

    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(from, security::FileOperation::READ)) {
        throw std::runtime_error("파일 읽기 권한이 거부되었습니다: " + from);
    }
    if (!security::SecurityManager::checkFileAccess(to, security::FileOperation::WRITE)) {
        throw std::runtime_error("파일 쓰기 권한이 거부되었습니다: " + to);
    }

    try {
        std::filesystem::copy_file(from, to, std::filesystem::copy_options::overwrite_existing);
        return Value::createBoolean(true);
    } catch (const std::exception& e) {
        throw std::runtime_error("파일을 복사할 수 없습니다: " + std::string(e.what()));
    }
}

/**
 * @brief 파일_이동(출발, 목적) - 파일 이동
 */
static Value builtin_파일_이동(const std::vector<Value>& args)
{
    if (args.size() != 2) {
        throw std::runtime_error("파일_이동(출발, 목적): 2개의 인자가 필요합니다");
    }
    if (!args[0].isString() || !args[1].isString()) {
        throw std::runtime_error("파일_이동(출발, 목적): 문자열 타입이어야 합니다");
    }

    std::string from = args[0].asString();
    std::string to = args[1].asString();

    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(from, security::FileOperation::DELETE)) {
        throw std::runtime_error("파일 삭제 권한이 거부되었습니다: " + from);
    }
    if (!security::SecurityManager::checkFileAccess(to, security::FileOperation::WRITE)) {
        throw std::runtime_error("파일 쓰기 권한이 거부되었습니다: " + to);
    }
    // 도착 자리에 있던 파일이나 링크는 없어지므로 삭제 권한도 확인한다. 끝의 / 는 링크를 따라가게 하므로 떼고 본다
    const std::filesystem::path dest(to);
    std::error_code ec;
    if (std::filesystem::symlink_status(dest.has_filename() ? dest : dest.parent_path(), ec).type() !=
            std::filesystem::file_type::not_found &&
        !security::SecurityManager::checkFileAccess(to, security::FileOperation::DELETE)) {
        throw std::runtime_error("파일 쓰기 권한이 거부되었습니다: " + to);
    }

    try {
        std::filesystem::rename(from, to);
        return Value::createBoolean(true);
    } catch (const std::exception& e) {
        throw std::runtime_error("파일을 이동할 수 없습니다: " + std::string(e.what()));
    }
}

/**
 * @brief 파일_크기(경로) - 파일 크기 (바이트)
 */
static Value builtin_파일_크기(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("파일_크기(경로): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("파일_크기(경로): 문자열 타입이어야 합니다");
    }

    std::string path = args[0].asString();

    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(path, security::FileOperation::READ)) {
        throw std::runtime_error("파일 읽기 권한이 거부되었습니다: " + path);
    }

    try {
        auto size = std::filesystem::file_size(path);
        return Value::createInteger(static_cast<int64_t>(size));
    } catch (const std::exception& e) {
        throw std::runtime_error("파일 크기를 읽을 수 없습니다: " + std::string(e.what()));
    }
}

/**
 * @brief 파일인가(경로) - 일반 파일 여부
 */
static Value builtin_파일인가(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("파일인가(경로): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("파일인가(경로): 문자열 타입이어야 합니다");
    }

    std::string path = args[0].asString();
    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(path, security::FileOperation::READ)) {
        throw std::runtime_error("경로 조회 권한이 거부되었습니다: " + path);
    }

    try {
        return Value::createBoolean(std::filesystem::is_regular_file(path));
    } catch (const std::exception&) {
        return Value::createBoolean(false);
    }
}

/**
 * @brief 경로_결합(경로1, 경로2) - 경로 결합
 */
static Value builtin_경로_결합(const std::vector<Value>& args)
{
    if (args.size() != 2) {
        throw std::runtime_error("경로_결합(경로1, 경로2): 2개의 인자가 필요합니다");
    }
    if (!args[0].isString() || !args[1].isString()) {
        throw std::runtime_error("경로_결합(경로1, 경로2): 문자열 타입이어야 합니다");
    }

    std::filesystem::path path1 = args[0].asString();
    std::filesystem::path path2 = args[1].asString();

    auto combined = path1 / path2;
    return Value::createString(combined.string());
}

/**
 * @brief 파일명_추출(경로) - 파일명 추출
 */
static Value builtin_파일명_추출(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("파일명_추출(경로): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("파일명_추출(경로): 문자열 타입이어야 합니다");
    }

    std::filesystem::path path = args[0].asString();
    return Value::createString(path.filename().string());
}

/**
 * @brief 확장자_추출(경로) - 확장자 추출
 */
static Value builtin_확장자_추출(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("확장자_추출(경로): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("확장자_추출(경로): 문자열 타입이어야 합니다");
    }

    std::filesystem::path path = args[0].asString();
    return Value::createString(path.extension().string());
}

/**
 * @brief 절대경로(경로) - 절대 경로 변환
 */
static Value builtin_절대경로(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("절대경로(경로): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("절대경로(경로): 문자열 타입이어야 합니다");
    }

    std::filesystem::path path = args[0].asString();

    try {
        auto abs = std::filesystem::absolute(path);
        return Value::createString(abs.string());
    } catch (const std::exception& e) {
        throw std::runtime_error("절대 경로를 계산할 수 없습니다: " + std::string(e.what()));
    }
}

/**
 * @brief 경로_존재하는가(경로) - 경로 존재 여부
 */
static Value builtin_경로_존재하는가(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("경로_존재하는가(경로): 1개의 인자가 필요합니다");
    }
    if (!args[0].isString()) {
        throw std::runtime_error("경로_존재하는가(경로): 문자열 타입이어야 합니다");
    }

    std::string path = args[0].asString();
    // 보안 검사
    if (!security::SecurityManager::checkFileAccess(path, security::FileOperation::READ)) {
        throw std::runtime_error("경로 조회 권한이 거부되었습니다: " + path);
    }

    try {
        return Value::createBoolean(std::filesystem::exists(path));
    } catch (const std::exception&) {
        return Value::createBoolean(false);
    }
}

/**
 * @brief OS_이름() - 운영체제 이름
 */
static Value builtin_OS_이름(const std::vector<Value>& args)
{
    if (args.size() != 0) {
        throw std::runtime_error("OS_이름(): 인자가 필요하지 않습니다");
    }

#ifdef _WIN32
    return Value::createString("Windows");
#elif __APPLE__
    return Value::createString("macOS");
#elif __linux__
    return Value::createString("Linux");
#else
    return Value::createString("Unknown");
#endif
}

/**
 * @brief 사용자_이름() - 현재 사용자 이름
 */
static Value builtin_사용자_이름(const std::vector<Value>& args)
{
    if (args.size() != 0) {
        throw std::runtime_error("사용자_이름(): 인자가 필요하지 않습니다");
    }

#ifdef _WIN32
    char username[256];
    DWORD username_len = sizeof(username);
    if (GetUserNameA(username, &username_len)) {
        return Value::createString(username);
    }
    return Value::createString("unknown");
#else
    const char* username = getenv("USER");
    if (username) {
        return Value::createString(username);
    }

    struct passwd* pwd = getpwuid(getuid());
    if (pwd) {
        return Value::createString(pwd->pw_name);
    }

    return Value::createString("unknown");
#endif
}

/**
 * @brief 호스트_이름() - 호스트 이름
 */
static Value builtin_호스트_이름(const std::vector<Value>& args)
{
    if (args.size() != 0) {
        throw std::runtime_error("호스트_이름(): 인자가 필요하지 않습니다");
    }

#ifdef _WIN32
    char hostname[256];
    DWORD hostname_len = sizeof(hostname);
    if (GetComputerNameA(hostname, &hostname_len)) {
        return Value::createString(hostname);
    }
    return Value::createString("unknown");
#else
    char hostname[256];
    if (gethostname(hostname, sizeof(hostname)) == 0) {
        return Value::createString(hostname);
    }
    return Value::createString("unknown");
#endif
}

/**
 * @brief 프로세스_종료(코드) - 프로세스 종료
 */
static Value builtin_프로세스_종료(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("프로세스_종료(코드): 1개의 인자가 필요합니다");
    }
    if (!args[0].isInteger()) {
        throw std::runtime_error("프로세스_종료(코드): 정수 타입이어야 합니다");
    }

    int code = static_cast<int>(args[0].asInteger());
    std::exit(code);

    // Never reached
    return Value::createNull();
}

// ============================================================================
// 내장 함수 등록
// ============================================================================

void Builtin::registerAllBuiltins()
{
    // 기본 함수
    registerBuiltin("출력", builtin_출력);
    registerBuiltin("오류_출력", builtin_오류_출력);
    registerBuiltin("명령줄_인자", builtin_명령줄_인자);
    registerBuiltin("입력", builtin_입력);
    registerBuiltin("타입", builtin_타입);
    registerBuiltin("길이", builtin_길이);
    registerBuiltin("부분문자열", builtin_부분문자열);
    registerBuiltin("포함", builtin_포함);
    registerBuiltin("추가", builtin_추가);

    // 딕셔너리 함수 (Phase 7.2)
    registerBuiltin("딕셔너리_키들", builtin_딕셔너리_키들);
    registerBuiltin("딕셔너리_값들", builtin_딕셔너리_값들);
    registerBuiltin("딕셔너리_포함", builtin_딕셔너리_포함);

    // 문자열 함수
    registerBuiltin("분리", builtin_분리);
    registerBuiltin("찾기", builtin_찾기);
    registerBuiltin("바꾸기", builtin_바꾸기);
    registerBuiltin("대문자", builtin_대문자);
    registerBuiltin("소문자", builtin_소문자);
    registerBuiltin("문자코드", builtin_문자코드);
    registerBuiltin("코드문자", builtin_코드문자);

    // 타입 변환 함수
    registerBuiltin("정수", builtin_정수);
    registerBuiltin("실수", builtin_실수);
    registerBuiltin("문자열", builtin_문자열);

    // 수학 함수
    registerBuiltin("반올림", builtin_반올림);
    registerBuiltin("올림", builtin_올림);
    registerBuiltin("내림", builtin_내림);
    registerBuiltin("절대값", builtin_절대값);
    registerBuiltin("제곱근", builtin_제곱근);
    registerBuiltin("제곱", builtin_제곱);
    registerBuiltin("감싸더하기", builtin_감싸더하기);
    registerBuiltin("감싸빼기", builtin_감싸빼기);
    registerBuiltin("감싸곱하기", builtin_감싸곱하기);

    // ========== 파일 I/O ==========
    registerBuiltin("파일_읽기", builtin_파일_읽기);
    registerBuiltin("파일_쓰기", builtin_파일_쓰기);
    registerBuiltin("파일_바이트_읽기", builtin_파일_바이트_읽기);
    registerBuiltin("파일_바이트_쓰기", builtin_파일_바이트_쓰기);
    registerBuiltin("파일_추가", builtin_파일_추가);
    registerBuiltin("파일_존재", builtin_파일_존재);
    registerBuiltin("줄별_읽기", builtin_줄별_읽기);

    // ========== 환경변수 ==========
    registerBuiltin("환경변수_읽기", builtin_환경변수_읽기);
    registerBuiltin("환경변수_쓰기", builtin_환경변수_쓰기);
    registerBuiltin("환경변수_존재하는가", builtin_환경변수_존재하는가);
    registerBuiltin("환경변수_삭제", builtin_환경변수_삭제);

    // ========== 디렉토리 ==========
    registerBuiltin("현재_디렉토리", builtin_현재_디렉토리);
    registerBuiltin("디렉토리_변경", builtin_디렉토리_변경);
    registerBuiltin("디렉토리_생성", builtin_디렉토리_생성);
    registerBuiltin("디렉토리_삭제", builtin_디렉토리_삭제);
    registerBuiltin("디렉토리_목록", builtin_디렉토리_목록);
    registerBuiltin("디렉토리_나열", builtin_디렉토리_나열);
    registerBuiltin("디렉토리인가", builtin_디렉토리인가);
    registerBuiltin("임시_디렉토리", builtin_임시_디렉토리);

    // ========== 파일 시스템 ==========
    registerBuiltin("파일_존재하는가", builtin_파일_존재하는가);
    registerBuiltin("파일_삭제", builtin_파일_삭제);
    registerBuiltin("파일_복사", builtin_파일_복사);
    registerBuiltin("파일_이동", builtin_파일_이동);
    registerBuiltin("파일_크기", builtin_파일_크기);
    registerBuiltin("파일인가", builtin_파일인가);

    // ========== 경로 ==========
    registerBuiltin("경로_결합", builtin_경로_결합);
    registerBuiltin("파일명_추출", builtin_파일명_추출);
    registerBuiltin("확장자_추출", builtin_확장자_추출);
    registerBuiltin("절대경로", builtin_절대경로);
    registerBuiltin("경로_존재하는가", builtin_경로_존재하는가);

    // ========== 시스템 정보 ==========
    registerBuiltin("OS_이름", builtin_OS_이름);
    registerBuiltin("사용자_이름", builtin_사용자_이름);
    registerBuiltin("호스트_이름", builtin_호스트_이름);
    registerBuiltin("프로세스_종료", builtin_프로세스_종료);

    // ========== JSON 처리 ==========
    registerBuiltin("JSON_파싱", builtin_JSON_파싱);
    registerBuiltin("JSON_문자열화", builtin_JSON_문자열화);
    registerBuiltin("JSON_파일_읽기", builtin_JSON_파일_읽기);
    registerBuiltin("JSON_파일_쓰기", builtin_JSON_파일_쓰기);

    // ========== 시간/날짜 ==========
    registerBuiltin("현재_시간", builtin_현재_시간);
    registerBuiltin("현재_날짜", builtin_현재_날짜);
    registerBuiltin("시간_포맷", builtin_시간_포맷);
    registerBuiltin("타임스탬프", builtin_타임스탬프);
    registerBuiltin("슬립", builtin_슬립);
    registerBuiltin("현재_시각", builtin_현재_시각);
    registerBuiltin("현재_날짜시간", builtin_현재_날짜시간);

    // ========== 정규표현식 ==========
    registerBuiltin("정규표현식_일치", builtin_정규표현식_일치);
    registerBuiltin("정규표현식_검색", builtin_정규표현식_검색);
    registerBuiltin("정규표현식_모두_찾기", builtin_정규표현식_모두_찾기);
    registerBuiltin("정규표현식_치환", builtin_정규표현식_치환);
    registerBuiltin("정규표현식_분리", builtin_정규표현식_분리);
    registerBuiltin("이메일_검증", builtin_이메일_검증);
    registerBuiltin("URL_검증", builtin_URL_검증);
    registerBuiltin("전화번호_검증", builtin_전화번호_검증);
    registerBuiltin("정규표현식_추출", builtin_정규표현식_추출);
    registerBuiltin("정규표현식_개수", builtin_정규표현식_개수);

    // ========== 암호화 ==========
    registerBuiltin("Base64_인코딩", builtin_Base64_인코딩);
    registerBuiltin("URL_인코딩", builtin_URL_인코딩);
    registerBuiltin("Base64_디코딩", builtin_Base64_디코딩);
    registerBuiltin("문자열_해시", builtin_문자열_해시);
    registerBuiltin("파일_해시", builtin_파일_해시);
    registerBuiltin("해시_비교", builtin_해시_비교);
    registerBuiltin("체크섬", builtin_체크섬);
    registerBuiltin("XOR_암호화", builtin_XOR_암호화);
    registerBuiltin("XOR_복호화", builtin_XOR_복호화);
    registerBuiltin("시저_암호화", builtin_시저_암호화);
    registerBuiltin("시저_복호화", builtin_시저_복호화);
    registerBuiltin("랜덤_문자열", builtin_랜덤_문자열);
    registerBuiltin("랜덤_숫자", builtin_랜덤_숫자);

    // ========== HTTP ==========
#ifndef KINGSEJONG_WASM
    registerBuiltin("HTTP_GET", builtin_HTTP_GET);
    registerBuiltin("HTTP_POST", builtin_HTTP_POST);
    registerBuiltin("HTTP_요청", builtin_HTTP_요청);
#endif

    // ========== SQLite 데이터베이스 ==========
#ifdef KINGSEJONG_HAS_SQLITE
    registerBuiltin("DB_열기", builtin_DB_열기);
    registerBuiltin("DB_닫기", builtin_DB_닫기);
    registerBuiltin("DB_실행", builtin_DB_실행);
    registerBuiltin("DB_쿼리", builtin_DB_쿼리);
    registerBuiltin("DB_마지막_ID", builtin_DB_마지막_ID);
    registerBuiltin("DB_영향받은_행수", builtin_DB_영향받은_행수);
#endif

    // ========== 테스트 프레임워크 ==========
    registerBuiltin("assert", builtin_assert);
    registerBuiltin("assert_같음", builtin_assert_같음);
    registerBuiltin("assert_다름", builtin_assert_다름);
    registerBuiltin("assert_근사", builtin_assert_근사);
    registerBuiltin("assert_참", builtin_assert_참);
    registerBuiltin("assert_거짓", builtin_assert_거짓);
}

} // namespace evaluator
} // namespace kingsejong
