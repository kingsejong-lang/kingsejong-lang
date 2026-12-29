#pragma once

/**
 * @file WorkflowLock.h
 * @brief 워크플로우 잠금 파일 쓰기
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "korean_ir/KoreanIRCompiler.h"
#include <string>

namespace kingsejong {
namespace cli {

/**
 * @brief 잠금 항목을 JSON 파일로 쓴다. 실패하면 이유를 표준 오류에 알린다.
 * @param path 잠금 파일 경로
 * @param entry 저장할 잠금 항목
 * @return 끝까지 썼으면 true
 */
bool writeLockFile(const std::string& path, const kingsejong::korean_ir::LockEntry& entry);

} // namespace cli
} // namespace kingsejong
