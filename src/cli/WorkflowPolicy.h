#pragma once

/**
 * @file WorkflowPolicy.h
 * @brief 워크플로우 제약 문장의 보안 정책 적용
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "korean_ir/KoreanIRCompiler.h"
#include <vector>

namespace kingsejong {
namespace cli {

/**
 * @brief 워크플로우의 제약 문장을 SecurityManager 와 NetworkSecurityManager 에 적용한다.
 * @param constraints 컴파일 결과의 제약 목록
 */
void applyWorkflowConstraints(const std::vector<kingsejong::korean_ir::WorkflowConstraint>& constraints);

} // namespace cli
} // namespace kingsejong
