#pragma once

/**
 * @file Disambiguator.h
 * @brief Layer 2 compile-time disambiguation candidate generator and deterministic Korean typo corrector.
 * @author KingSejong Team
 * @date 2026-12-07
 */

#include "korean_ir/DiscourseContext.h"
#include "korean_ir/DomainSchema.h"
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
 * @enum TypoDecision
 * @brief Classification produced by deterministic Korean typo resolution.
 */
enum class TypoDecision
{
    EXACT_MATCH,        ///< Token is already valid as written.
    CORRECTABLE,        ///< Exactly one safe, non-privileged, non-definition candidate exists.
    BLOCKED_PRIVILEGED, ///< Single candidate exists but targets a privileged verb; diagnose only.
    BLOCKED_DEFINITION, ///< Token appears at a new identifier declaration site; warn only.
    AMBIGUOUS,          ///< Multiple candidates survive grammatical filtering; never guess.
    NO_CANDIDATE        ///< No valid candidate found.
};

/**
 * @struct TypoResolution
 * @brief Detailed output of deterministic typo resolution for a single token.
 */
struct TypoResolution
{
    TypoDecision decision = TypoDecision::NO_CANDIDATE;  ///< Final safety-checked decision.
    std::string original;                                ///< Original unrecognized token.
    std::string suggested;                               ///< Unique replacement token when decision is CORRECTABLE or BLOCKED_*.
    std::vector<std::string> candidates;                 ///< All surviving candidate tokens.
    std::string reason;                                  ///< Diagnostic explanation (e.g., "variant_map", "jamo_dist_1", "phonetic", "dubeolsik").
};

/**
 * @struct DocumentFixResult
 * @brief Result of converging safe typos in a Markdown workflow document via `fmt --fix`.
 */
struct DocumentFixResult
{
    std::string fixedDocument;           ///< Updated Markdown document with safe unambiguous fixes applied.
    size_t appliedFixes = 0;             ///< Number of safe automatic replacements applied.
    std::vector<std::string> notices;    ///< Applied fix log lines.
    std::vector<std::string> warnings;   ///< Blocked privileged/definition/ambiguous diagnostics not auto-modified.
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

/**
 * @class TypoCorrector
 * @brief Deterministic 5-stage Korean typo resolver with strict safety boundaries (never auto-fixes definitions or privileged verbs).
 */
class TypoCorrector
{
public:
    /**
     * @brief Resolve a single potentially misspelled Korean verb token against registered schema verbs.
     * @param surface Unknown inflected verb token.
     * @param schema Active domain schema (used for registered verbs, frame slots, and privileged flags).
     * @param clauseParticles Case particles present in the same clause for grammatical slot filtering.
     * @return Safety-classified TypoResolution.
     */
    static TypoResolution resolveVerb(
        const std::string& surface,
        const DomainSchema& schema,
        const std::vector<std::string>& clauseParticles = {});

    /**
     * @brief Resolve a potentially misspelled Korean identifier token against in-scope names.
     * @param token Identifier base (without trailing particle).
     * @param particle Attached particle (e.g., "을"/"를") used for 받침 agreement filtering when non-empty.
     * @param knownIdentifiers Known identifiers currently in scope.
     * @param isDefinitionSite True when token is being declared on LHS of `X은/는 Y이다`.
     * @return Safety-classified TypoResolution.
     */
    static TypoResolution resolveIdentifier(
        const std::string& token,
        const std::string& particle,
        const std::set<std::string>& knownIdentifiers,
        bool isDefinitionSite = false);

    /**
     * @brief Look up a fixed non-standard Korean spelling/inflection variant (e.g., `됬다` -> `됐다`).
     * @param token Input token.
     * @return Standard form if listed in the non-standard variant table, otherwise std::nullopt.
     */
    static std::optional<std::string> lookupNonStandardVariant(const std::string& token);

    /**
     * @brief Converge safe, unambiguous, non-privileged typos inside gated sections of a Markdown workflow document.
     * @param doc Raw Markdown workflow document text.
     * @param schema Active domain schema.
     * @return DocumentFixResult containing converged text, fix counts, notices, and safety warnings.
     */
    static DocumentFixResult fixDocument(const std::string& doc, const DomainSchema& schema);
};

} // namespace korean_ir
} // namespace kingsejong
