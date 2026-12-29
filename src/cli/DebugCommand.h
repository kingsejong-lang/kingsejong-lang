#pragma once

/**
 * @file DebugCommand.h
 * @brief 디버거 모드(--debug)
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include <string>

namespace kingsejong {
namespace cli {

/**
 * @brief 디버거 모드: kingsejong --debug 파일.ksj
 *
 * 프로그램을 파싱한 뒤 디버거 프롬프트를 띄운다. break 로 중단점을 걸고 run 으로
 * 시작하면 평가기가 문장마다 디버거에 알리고, 중단점·step 에서 프롬프트로 돌아온다.
 */
int runDebugger(const std::string& filename);

} // namespace cli
} // namespace kingsejong
