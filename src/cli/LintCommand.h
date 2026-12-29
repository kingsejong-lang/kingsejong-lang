#pragma once

/**
 * @file LintCommand.h
 * @brief lint 서브커맨드
 * @author KingSejong Team
 * @date 2026-12-26
 */

namespace kingsejong {
namespace cli {

/**
 * @brief 린터 실행: kingsejong lint [--config 설정파일] 파일.ksj ...
 * @return 0 (오류 등급 이슈 없음) / 1 (오류 또는 실패)
 */
int runLinter(int argc, char* argv[]);

} // namespace cli
} // namespace kingsejong
