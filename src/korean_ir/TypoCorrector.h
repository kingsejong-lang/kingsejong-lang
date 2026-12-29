#pragma once

/**
 * @file TypoCorrector.h
 * @brief Deterministic Korean typo corrector for workflow documents.
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "korean_ir/DomainSchema.h"
#include <cstddef>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace kingsejong {
namespace korean_ir {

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
