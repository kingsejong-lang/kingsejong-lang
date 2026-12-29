#pragma once

/**
 * @file Disambiguator.h
 * @brief Layer 2 compile-time disambiguation candidate generator.
 * @author KingSejong Team
 * @date 2026-12-07
 */

#include "korean_ir/DiscourseContext.h"
#include "korean_ir/DomainSchema.h"
#include "korean_ir/TypoCorrector.h"
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace kingsejong {
namespace korean_ir {

struct LockEntry;

/**
 * @struct DisambiguationCandidate
 * @brief Single unambiguous parse candidate and canonical Korean rewrite for an ambiguous sentence.
 */
struct DisambiguationCandidate
{
    std::string id;                 ///< Short candidate identifier (e.g., "C1", "C2").
    std::string interpretation;     ///< Human-readable Korean explanation of this reading.
    std::string rewrittenSentence;  ///< Canonical unambiguous Korean sentence rewrite.
    std::string previewKsj;         ///< Lowered KSJ preview corresponding to this reading.
};

/**
 * @struct DisambiguationReport
 * @brief Structured ambiguity report produced by Layer 2 parse-forest analysis.
 */
struct DisambiguationReport
{
    std::string ambiguityKind;                       ///< Kind: "attachment", "negation_scope", "dangling_else", "mixed_boolean", "ambiguous_attr", "topic_collision".
    std::string originalSentence;                    ///< Original ambiguous Korean sentence.
    std::vector<DisambiguationCandidate> candidates; ///< Deterministic list of viable disambiguated readings.
};

/**
 * @class Disambiguator
 * @brief Generates deterministic parse-forest disambiguation candidates and approved lockfile payloads.
 */
class Disambiguator
{
public:
    /**
     * @brief Analyze an ambiguous Korean sentence and produce concrete unambiguous rewrites.
     * @param sentence Original ambiguous Korean sentence.
     * @param schema Domain schema providing entities, ambiguous attributes, and frames.
     * @param discourse Active discourse context.
     * @return Populated DisambiguationReport if a known ambiguity class matches, otherwise std::nullopt.
     */
    static std::optional<DisambiguationReport> analyze(
        const std::string& sentence,
        const DomainSchema& schema,
        const DiscourseContext& discourse);

    /**
     * @brief Serialize a DisambiguationReport to JSON for tooling and CLI inspection.
     * @param report DisambiguationReport instance.
     * @return JSON representation.
     */
    static nlohmann::json reportToJson(const DisambiguationReport& report);

    /**
     * @brief Build a verifiable SHA-256 LockEntry approving one disambiguated KSJ resolution for raw source bytes.
     * @param rawSource Original raw Markdown document bytes.
     * @param approvedKsj Approved deterministic lowered KSJ code.
     * @param traceWorkflow Whether trace hooks were enabled.
     * @param schemaVersion Lockfile schema version string.
     * @return Deterministic LockEntry bound to `sha256Hex(rawSource)`.
     */
    static LockEntry createApprovedLockEntry(
        std::string_view rawSource,
        std::string approvedKsj,
        bool traceWorkflow = false,
        std::string schemaVersion = "0.1");
};

} // namespace korean_ir
} // namespace kingsejong
