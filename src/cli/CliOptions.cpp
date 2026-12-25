/**
 * @file CliOptions.cpp
 * @brief 명령줄 도움말과 보안·실행 한도 옵션 구현
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "cli/CliOptions.h"

#include "common/ExecutionLimits.h"
#include "security/SecurityManager.h"
#include <chrono>
#include <filesystem>
#include <iostream>

namespace kingsejong {
namespace cli {

void printHelp()
{
    std::cout << "사용법: kingsejong [옵션] [파일명] [인자...]\n";
    std::cout << "\n";
    std::cout << "옵션:\n";
    std::cout << "  -h, --help          이 도움말 메시지 출력\n";
    std::cout << "  -v, --version       버전 정보 출력\n";
    std::cout << "  --lsp               LSP 서버 모드로 실행\n";
    std::cout << "  --debug             디버거 모드로 파일 실행 (break/run/step/next/continue/print/backtrace)\n";
    std::cout << "  --vm                바이트코드 VM 으로 실행 (평가기와 같은 결과, 함수 호출이 많은 코드에서 빠름)\n";
    std::cout << "  --sandbox           샌드박스 모드: 현재 디렉터리와 --allow-path 경로만 파일 접근 허용\n";
    std::cout << "  --untrusted         비신뢰 모드: 시스템 경로(/etc, /sys, /proc ...) 접근 차단\n";
    std::cout << "  --allow-path 경로   샌드박스에서 추가로 허용할 경로 (여러 번 지정 가능)\n";
    std::cout << "  --max-time 초       실행 시간 한도 (기본: 파일 실행은 없음, --sandbox·--untrusted·REPL 은 5초)\n";
    std::cout << "\n";
    std::cout << "서브커맨드:\n";
    std::cout << "  fmt             코드 포맷팅\n";
    std::cout << "  lint            코드 검사 (규칙 12개, .ksjlint.json 으로 설정)\n";
    std::cout << "  workflow        한국어 마크다운 절차 컴파일·실행\n";
    std::cout << "\n";
    std::cout << "사용 예시:\n";
    std::cout << "  kingsejong                    REPL 모드로 실행\n";
    std::cout << "  kingsejong 파일.ksj            파일 실행\n";
    std::cout << "  kingsejong 파일.ksj a b        인자를 넘겨 실행 (명령줄_인자() 로 읽는다)\n";
    std::cout << "  kingsejong 파일.ksj -- -n      '-' 로 시작하는 인자는 -- 뒤에 쓴다\n";
    std::cout << "  kingsejong --sandbox 파일.ksj  샌드박스에서 파일 실행\n";
    std::cout << "  kingsejong --version          버전 정보 출력\n";
    std::cout << "  kingsejong --lsp              LSP 서버 모드\n";
    std::cout << "  kingsejong fmt 파일.ksj        코드 포맷팅\n";
    std::cout << "  kingsejong fmt --config .ksjfmt.json 파일.ksj\n";
    std::cout << "  kingsejong fmt --check a.ksj b.ksj  포맷이 필요한 파일만 알린다 (고치지 않음, 있으면 종료 코드 1)\n";
    std::cout << "  kingsejong lint 파일.ksj       코드 검사\n";
    std::cout << "  kingsejong --debug 파일.ksj    디버거로 실행\n";
}

void applySecurityOptions(const std::string& mode, const std::vector<std::string>& allowPaths)
{
    using kingsejong::security::SecurityManager;
    using kingsejong::security::SecurityMode;

    if (mode == "sandbox")
    {
        SecurityManager::setMode(SecurityMode::SANDBOX);
        // 스크립트가 자기 디렉터리의 파일은 다룰 수 있어야 쓸모가 있다.
        SecurityManager::allowPath(std::filesystem::current_path().string());
    }
    else if (mode == "untrusted")
    {
        SecurityManager::setMode(SecurityMode::UNTRUSTED);
    }
    for (const auto& path : allowPaths)
    {
        SecurityManager::allowPath(path);
    }
}

bool parsePositiveSeconds(const std::string& text, long long& seconds)
{
    if (text.empty() || text.size() > 9 ||
        text.find_first_not_of("0123456789") != std::string::npos)
    {
        return false;
    }
    seconds = std::stoll(text);
    return seconds > 0;
}

void applyExecutionLimits(bool runsFile, const std::string& securityMode, long long maxTimeSeconds)
{
    using kingsejong::common::ExecutionLimits;
    if (runsFile && securityMode.empty())
    {
        ExecutionLimits::current() = ExecutionLimits::unlimited();
    }
    if (maxTimeSeconds > 0)
    {
        ExecutionLimits::current().maxTime = std::chrono::seconds(maxTimeSeconds);
    }
}

} // namespace cli
} // namespace kingsejong
