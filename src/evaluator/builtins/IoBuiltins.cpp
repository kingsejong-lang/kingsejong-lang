/**
 * @file IoBuiltins.cpp
 * @brief 표준 입출력과 명령줄 인자 내장 함수
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "evaluator/builtins/BuiltinSupport.h"
#include "common/FloatFormat.h"
#include <iostream>
#include <stdexcept>

namespace kingsejong {
namespace evaluator {
namespace builtins {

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

void registerIoBuiltins()
{
    // 기본 함수
    Builtin::registerBuiltin("출력", builtin_출력);
    Builtin::registerBuiltin("오류_출력", builtin_오류_출력);
    Builtin::registerBuiltin("명령줄_인자", builtin_명령줄_인자);
    Builtin::registerBuiltin("입력", builtin_입력);
}

} // namespace builtins
} // namespace evaluator
} // namespace kingsejong
