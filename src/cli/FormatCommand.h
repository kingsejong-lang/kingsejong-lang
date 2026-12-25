#pragma once

/**
 * @file FormatCommand.h
 * @brief fmt 서브커맨드
 * @author KingSejong Team
 * @date 2026-12-26
 */

namespace kingsejong {
namespace cli {

/**
 * @brief 코드 포맷팅 실행
 * @param argc 인자 개수
 * @param argv 인자 배열
 * @return 종료 코드 (0: 성공, 1: 실패 또는 --check 에서 포맷이 필요한 파일이 있음)
 */
int runFormatter(int argc, char* argv[]);

} // namespace cli
} // namespace kingsejong
