#pragma once

/**
 * @file WorkflowQualitative.h
 * @brief 워크플로우의 비결정적 판단(`판단한다`) 설정
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include <string>
#include <vector>

namespace kingsejong {
namespace cli {

/**
 * @brief `판단한다` 의 정책과 공급자를 정해 내장 함수로 등록한다.
 * @param allowQualitative 비결정적 판단을 허용할지
 * @param useMockQualitative 모의 공급자를 쓸지
 * @param mockVerdict 모의 공급자의 기본 판단
 * @param mockFailSubstr 이 문자열이 든 프롬프트에서 모의 공급자가 실패한다
 * @param maxQualitativeCalls 실행당 최대 호출 횟수
 * @param allowedDomains 허용할 외부 판단 도메인
 * @param providerUrl 외부 판단 공급자 URL
 * @param snapshotOutputPath 실패 스냅샷 JSON 을 저장할 경로
 */
void configureQualitativeRuntime(
    bool allowQualitative,
    bool useMockQualitative,
    bool mockVerdict,
    const std::string& mockFailSubstr,
    int maxQualitativeCalls,
    const std::vector<std::string>& allowedDomains,
    const std::string& providerUrl,
    const std::string& snapshotOutputPath);

} // namespace cli
} // namespace kingsejong
