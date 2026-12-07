#pragma once

/**
 * @file DiscourseContext.h
 * @brief Centering-Theory discourse context stack for deterministic Korean ellipsis and anaphora recovery.
 * @author KingSejong Team
 * @date 2026-12-07
 */

#include <optional>
#include <set>
#include <string>

namespace kingsejong {
namespace korean_ir {

/**
 * @struct DiscourseContext
 * @brief Per-document discourse state tracking topic, results, patients, loop entities, predicates, and identifiers.
 */
struct DiscourseContext
{
    std::optional<std::string> topic;         ///< Active paragraph topic introduced by topic particle or header.
    std::optional<std::string> lastResult;    ///< Temporary variable holding the previous clause/value result.
    std::optional<std::string> lastPatient;   ///< Most recent explicit patient/object NP for `-고` inheritance.
    std::optional<std::string> loopEntity;    ///< Active singular entity variable inside a `마다` loop body.
    std::set<std::string> definedPredicates;  ///< Predicate stems registered by declarative predicate definitions.
    std::set<std::string> definedProcedures;  ///< Procedure function names registered dynamically in the document.
    std::set<std::string> definedIdentifiers; ///< Variable/table identifiers bound in the current document scope.

    /**
     * @brief Reset all discourse tracking slots to empty.
     */
    void reset();
};

} // namespace korean_ir
} // namespace kingsejong
