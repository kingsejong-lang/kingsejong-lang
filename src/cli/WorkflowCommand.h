#pragma once

/**
 * @file WorkflowCommand.h
 * @brief workflow 서브커맨드
 * @author KingSejong Team
 * @date 2026-12-26
 */

namespace kingsejong {
namespace cli {

/**
 * @brief 한국어 마크다운 절차 워크플로우를 컴파일·검증·실행한다.
 * @param argc 인자 개수
 * @param argv 인자 배열 (`argv[1]` 은 `"workflow"`)
 * @return 종료 코드 (0: 성공, 1: 실패)
 */
int runWorkflow(int argc, char* argv[]);

} // namespace cli
} // namespace kingsejong
