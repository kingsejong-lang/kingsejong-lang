#pragma once

/**
 * @file LspCommand.h
 * @brief LSP 서버 모드(--lsp)
 * @author KingSejong Team
 * @date 2026-12-26
 */

namespace kingsejong {
namespace cli {

/**
 * @brief LSP 서버 모드 실행
 * @return 종료 코드 (0: 성공, 1: 실패)
 */
int runLspServer();

} // namespace cli
} // namespace kingsejong
