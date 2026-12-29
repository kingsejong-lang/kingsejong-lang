#pragma once

/**
 * @file ConstraintGuard.h
 * @brief Workflow prohibition constraints and their enforcement on lowered KSJ code.
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include <string>
#include <vector>

namespace kingsejong {
namespace korean_ir {

/**
 * @struct WorkflowConstraint
 * @brief Security or runtime prohibition extracted from a Korean constraint sentence (`~하지 않는다`, `~해서는 안 된다`).
 */
struct WorkflowConstraint
{
    std::string kind;         ///< Kind: "deny_file_delete", "deny_file_write", "deny_file_path", "deny_network", "runtime_invariant".
    std::string target;       ///< Restricted path, domain, resource, or "*" wildcard.
    std::string verb;         ///< Prohibited verb lemma (if applicable).
    std::string rawSentence;  ///< Original Korean constraint sentence.
    int mdLine = 0;           ///< 1-based originating Markdown line number.
};

namespace detail {

/**
 * @brief Insert a `던지다` guard line before every KSJ line that violates an active constraint.
 * @param ksjCode Lowered KSJ code.
 * @param activeConstraints Constraints declared so far in the document.
 * @return Guarded KSJ code, or `ksjCode` unchanged if it is empty or there are no constraints.
 */
std::string enforceConstraintsOnKsj(
    const std::string& ksjCode,
    const std::vector<WorkflowConstraint>& activeConstraints);

} // namespace detail

} // namespace korean_ir
} // namespace kingsejong
