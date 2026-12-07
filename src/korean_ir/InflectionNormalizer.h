#pragma once

/**
 * @file InflectionNormalizer.h
 * @brief Pure UTF-8 Korean inflection FST, eojeol tokenization, particle splitting, phonetic/keyboard helpers.
 * @author KingSejong Team
 * @date 2026-12-07
 */

#include "korean_ir/DomainSchema.h"
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace kingsejong {
namespace korean_ir {

/**
 * @enum ClauseLink
 * @brief Clause linkage role encoded by a Korean verbal ending.
 */
enum class ClauseLink
{
    FINAL,          ///< Sentence-final declarative, imperative, or propositive ending (`-다`, `-는다`, `-하라`, `-하세요`, `-자`).
    COND,           ///< Conditional clause ending (`-(으)면`, `-다면`, `-ㄴ다면`).
    SEQ_GO,         ///< Sequential clause ending (`-고`) that shares prior patient NP.
    PIPE_ASEO,      ///< Pipe clause ending (`-아서`/`-어서`/`-어`) that passes prior result.
    DEF,            ///< Procedure header ending (`-(으)려면`).
    RETURN,         ///< Return predicate (`돌려준다`).
    INTERROGATIVE,  ///< Interrogative ending (`-는가`, `-ㄴ가`, `-인가`, `-니`, `-나요`, `-습니까`) producing boolean value.
    SIMULTANEOUS    ///< Simultaneous progression ending (`-면서`, `-으면서`) used in range iteration.
};

/**
 * @struct InflectionEntry
 * @brief Normalized dictionary lemma and clause link for an inflected verb surface form.
 */
struct InflectionEntry
{
    std::string lemma;  ///< Canonical dictionary verb lemma (e.g., "정렬하다").
    ClauseLink link;    ///< Clause linkage role of the inflected ending.
};

/**
 * @struct SplitParticle
 * @brief Result of splitting a trailing Korean particle from an eojeol token.
 */
struct SplitParticle
{
    std::string base;      ///< Stem or quoted literal before the particle.
    std::string particle;  ///< Trailing particle if split, otherwise empty string.
};

/**
 * @struct QuantityValue
 * @brief Parsed numeric value and Korean measurement unit pair.
 */
struct QuantityValue
{
    std::string number;  ///< Numeric string (integer or decimal).
    std::string unit;    ///< Korean unit noun (e.g., "개", "점", "초").
};

/**
 * @struct HangulJamo
 * @brief Decomposed Unicode indices for a modern Hangul syllable (`U+AC00..U+D7A3`).
 */
struct HangulJamo
{
    uint32_t cho = 0;   ///< Initial consonant index (`0..18`).
    uint32_t jung = 0;  ///< Medial vowel index (`0..20`).
    uint32_t jong = 0;  ///< Final consonant index (`0..27`, `0` means no coda).
};

/**
 * @class InflectionNormalizer
 * @brief Stateless UTF-8 utilities for Korean procedural morphology, reverse-FST inflection, and typo metrics.
 */
class InflectionNormalizer
{
public:
    /**
     * @brief Look up a surface verb token in the closed-set procedural table and built-in reverse FST.
     * @param surface Inflected Korean verb surface token (trailing question mark is tolerated).
     * @return InflectionEntry if recognized, otherwise std::nullopt.
     */
    static std::optional<InflectionEntry> lookupInflection(const std::string& surface);

    /**
     * @brief Look up a surface verb token using built-in lemmas plus dynamic extra verb lemmas from schema or user defs.
     * @param surface Inflected Korean verb surface token.
     * @param extraVerbs Additional registered dictionary lemmas (e.g., `"할인하다"`, `"돕다"`).
     * @return InflectionEntry if recognized over the closed stem lexicon, otherwise std::nullopt.
     */
    static std::optional<InflectionEntry> lookupInflection(
        const std::string& surface,
        const std::set<std::string>& extraVerbs);

    /**
     * @brief Return all known inflected surface forms in deterministic sorted order.
     * @return Sorted vector of known surface verb forms.
     */
    static std::vector<std::string> knownInflections();

    /**
     * @brief Return all known inflected surface forms including generated core forms for extra registered verbs.
     * @param extraVerbs Additional registered dictionary verb lemmas.
     * @return Sorted deduplicated vector of known surface verb forms.
     */
    static std::vector<std::string> knownInflections(const std::set<std::string>& extraVerbs);

    /**
     * @brief Split a UTF-8 clause into Korean eojeols while preserving `[...]`, `"..."을`, and `'...'를`.
     * @param text Input clause text.
     * @return Ordered list of eojeol tokens.
     */
    static std::vector<std::string> splitEojeols(const std::string& text);

    /**
     * @brief Strip a trailing Korean particle (compound, 2-char, before 1-char), preserving bare quoted literals.
     * @param token Single eojeol token.
     * @return SplitParticle containing base expression and stripped particle (empty if none).
     */
    static SplitParticle stripParticle(const std::string& token);

    /**
     * @brief Split a token of the form `<number><hangul_unit>` without consulting a schema.
     * @param token Input token (e.g., "5개", "90점").
     * @return QuantityValue if matched, otherwise std::nullopt.
     */
    static std::optional<QuantityValue> splitNumberUnit(const std::string& token);

    /**
     * @brief Parse `<number><unit>` only if the unit is registered in the provided DomainSchema.
     * @param token Input token.
     * @param schema Domain schema defining valid units.
     * @return QuantityValue if matched and unit is registered, otherwise std::nullopt.
     */
    static std::optional<QuantityValue> parseQuantity(const std::string& token, const DomainSchema& schema);

    /**
     * @brief Map a Korean comparison noun (`이상`, `이하`, `초과`, `미만`) to its KSJ operator.
     * @param compNoun Korean comparison noun.
     * @return Operator string (`>=`, `<=`, `>`, `<`) or std::nullopt.
     */
    static std::optional<std::string> comparisonOp(const std::string& compNoun);

    /**
     * @brief Compute sorted deduplicated candidates within Hangul jamo Levenshtein distance 1 (diagnostics only).
     * @param unknownWord Unrecognized word token.
     * @param knownWords Candidate dictionary words.
     * @return Sorted unique list of distance `<= 1` candidate words.
     */
    static std::vector<std::string> jamoDistance1Candidates(
        const std::string& unknownWord,
        const std::vector<std::string>& knownWords);

    /**
     * @brief Normalize a Korean word according to simplified standard pronunciation rules for phonetic typo matching.
     * @param word Input UTF-8 Korean word.
     * @return Canonical phonetic key normalizing coda neutralization, vowel mergers, liaison, and assimilation.
     */
    static std::string normalizeStandardPronunciation(const std::string& word);

    /**
     * @brief Find candidates differing by at most one adjacent-key substitution on a standard Dubeolsik keyboard.
     * @param unknownWord Unrecognized word token.
     * @param knownWords Candidate dictionary words.
     * @return Sorted unique list of Dubeolsik adjacent-key candidates.
     */
    static std::vector<std::string> dubeolsikAdjacentCandidates(
        const std::string& unknownWord,
        const std::vector<std::string>& knownWords);

    /**
     * @brief Decompose a modern Hangul syllable code point into `(cho, jung, jong)` indices.
     * @param cp Unicode code point.
     * @return HangulJamo if `cp` is in `U+AC00..U+D7A3`, otherwise std::nullopt.
     */
    static std::optional<HangulJamo> decomposeSyllable(char32_t cp);

    /**
     * @brief Compose `(cho, jung, jong)` indices into a UTF-8 encoded modern Hangul syllable string.
     * @param jamo Decomposed Hangul jamo triple.
     * @return UTF-8 string of one Hangul syllable, or empty string if indices are out of range.
     */
    static std::string composeSyllable(const HangulJamo& jamo);

    /**
     * @brief Select `을` or `를` based on the final Hangul syllable of a noun (fallback `을` for non-Hangul).
     * @param noun Target noun expression.
     * @return `"을"` or `"를"`.
     */
    static std::string selectEulReul(const std::string& noun);

    /**
     * @brief Select `로` or `으로` based on the final Hangul syllable (`ㄹ` exception supported).
     * @param noun Target noun expression.
     * @return `"로"` or `"으로"`.
     */
    static std::string selectRoEuro(const std::string& noun);

    /**
     * @brief Check whether a Unicode code point is a modern Hangul syllable (`U+AC00..U+D7A3`).
     * @param cp Unicode code point.
     * @return true if `cp` is a Hangul syllable.
     */
    static bool isHangulSyllable(char32_t cp);

    /**
     * @brief Check whether a non-empty UTF-8 string consists exclusively of Hangul syllables.
     * @param s UTF-8 string.
     * @return true if non-empty and every code point is a Hangul syllable.
     */
    static bool isAllHangul(const std::string& s);

    /**
     * @brief Check whether a UTF-8 string starts with a Hangul syllable.
     * @param s UTF-8 string.
     * @return true if the first code point is a Hangul syllable.
     */
    static bool startsWithHangul(const std::string& s);

    /**
     * @brief Check whether a non-empty UTF-8 string contains only Hangul syllables, ASCII letters, digits, or `_`.
     * @param s UTF-8 string.
     * @return true if valid identifier token.
     */
    static bool isIdentifierToken(const std::string& s);

    /**
     * @brief Trim leading and trailing ASCII whitespace (space, tab, CR, LF).
     * @param s Input string.
     * @return Trimmed copy.
     */
    static std::string trim(std::string_view s);

    /**
     * @brief Strip trailing ASCII period characters from a string.
     * @param s Input string.
     * @return String without trailing period characters.
     */
    static std::string stripTrailingDots(std::string_view s);

    /**
     * @brief Check whether a string starts with the given prefix.
     * @param s Full string.
     * @param prefix Prefix to match.
     * @return true if `s` starts with `prefix`.
     */
    static bool startsWith(std::string_view s, std::string_view prefix);

    /**
     * @brief Check whether a string ends with the given suffix.
     * @param s Full string.
     * @param suffix Suffix to match.
     * @return true if `s` ends with `suffix`.
     */
    static bool endsWith(std::string_view s, std::string_view suffix);
};

} // namespace korean_ir
} // namespace kingsejong
