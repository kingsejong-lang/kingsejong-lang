/**
 * @file SystemBuiltins.cpp
 * @brief 환경변수와 시스템 정보 내장 함수
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "evaluator/builtins/BuiltinSupport.h"
#include "security/SecurityManager.h"
#include <cstdlib>
#include <stdexcept>

// windows.h 는 DELETE 매크로를 정의하므로 저장소의 헤더보다 뒤에 포함한다.
#ifdef _WIN32
    #include <windows.h>
#else
    #include <unistd.h>
    #include <pwd.h>
#endif

namespace kingsejong {
namespace evaluator {
namespace builtins {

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

void registerSystemBuiltins()
{
    // ========== 환경변수 ==========
    Builtin::registerBuiltin("환경변수_읽기", builtin_환경변수_읽기);
    Builtin::registerBuiltin("환경변수_쓰기", builtin_환경변수_쓰기);
    Builtin::registerBuiltin("환경변수_존재하는가", builtin_환경변수_존재하는가);
    Builtin::registerBuiltin("환경변수_삭제", builtin_환경변수_삭제);

    // ========== 시스템 정보 ==========
    Builtin::registerBuiltin("OS_이름", builtin_OS_이름);
    Builtin::registerBuiltin("사용자_이름", builtin_사용자_이름);
    Builtin::registerBuiltin("호스트_이름", builtin_호스트_이름);
    Builtin::registerBuiltin("프로세스_종료", builtin_프로세스_종료);
}

} // namespace builtins
} // namespace evaluator
} // namespace kingsejong
