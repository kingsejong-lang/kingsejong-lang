#pragma once

/**
 * @file CliOptions.h
 * @brief 명령줄 도움말과 보안·실행 한도 옵션
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include <string>
#include <vector>

namespace kingsejong {
namespace cli {

/**
 * @brief 도움말 출력
 */
void printHelp();

/**
 * @brief 명령행에서 받은 보안 옵션을 SecurityManager 에 적용한다.
 * @param mode "" (기본, TRUSTED) | "sandbox" | "untrusted"
 * @param allowPaths --allow-path 로 받은 경로들
 *
 * 기본값은 TRUSTED 다. 플래그가 없으면 기존 동작과 같다.
 */
void applySecurityOptions(const std::string& mode, const std::vector<std::string>& allowPaths);

/**
 * @brief "30" 같은 1 이상의 정수 초를 읽는다. 다른 글자가 섞이거나 너무 크면 false
 */
bool parsePositiveSeconds(const std::string& text, long long& seconds);

/**
 * @brief 평가기·VM 의 실행 한도를 정한다.
 * @param runsFile 파일을 실행하는가 (아니면 REPL)
 * @param securityMode "" | "sandbox" | "untrusted"
 * @param maxTimeSeconds --max-time 값 (없으면 -1)
 *
 * 파일 실행은 한도가 없다(다른 언어처럼 끝날 때까지 돈다). 신뢰하지 않는 코드를 돌리는 --sandbox·--untrusted 와
 * 무한 루프가 세션을 멈추게 하는 REPL 은 기본 한도(평가 1000만 번 / VM 명령 1억 개 / 5초)를 쓴다.
 * --max-time 은 어느 쪽이든 시간 한도만 바꾼다.
 */
void applyExecutionLimits(bool runsFile, const std::string& securityMode, long long maxTimeSeconds);

} // namespace cli
} // namespace kingsejong
