#pragma once

/**
 * @file DiscourseContext.h
 * @brief Centering-Theory discourse context stack for deterministic Korean ellipsis and anaphora recovery.
 * @author KingSejong Team
 * @date 2026-12-02
 */

#include <optional>
#include <string>

namespace kingsejong {
namespace korean_ir {

/**
 * @struct DiscourseContext
 * @brief Per-document discourse state tracking topic, last result, last patient, and active loop entity.
 */
struct DiscourseContext
{
    std::optional<std::string> topic;        ///< Active paragraph topic introduced by topic particle or header.
    std::optional<std::string> lastResult;   ///< Temporary variable holding the previous clause/value result.
    std::optional<std::string> lastPatient;  ///< Most recent explicit patient/object NP for `-고` inheritance.
    std::optional<std::string> loopEntity;   ///< Active singular entity variable inside a `마다` loop body.

    /**
     * @brief Reset all discourse tracking slots to empty.
     */
    void reset();
};

} // namespace korean_ir
} // namespace kingsejong
