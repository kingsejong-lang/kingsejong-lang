#pragma once

/**
 * @file TextUtil.h
 * @brief Text helpers shared by the Korean workflow compiler, disambiguator, and typo corrector.
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kingsejong {
namespace korean_ir {
namespace detail {

/**
 * @brief Check whether a byte is an ASCII decimal digit.
 * @param c Byte to test.
 * @return true for `0`-`9`.
 */
bool isAsciiDigit(char c);

/**
 * @brief Check whether a byte is ASCII whitespace (space, tab, CR, LF).
 * @param c Byte to test.
 * @return true if the byte is one of the four whitespace characters.
 */
bool isAsciiSpace(char c);

/**
 * @brief Check whether a token is an unsigned decimal number (`digits` or `digits.digits`).
 * @param s Token to test.
 * @return true if the whole token is a number.
 */
bool isNumberToken(std::string_view s);

/**
 * @brief Remove a suffix that the caller has already matched.
 * @param s Text ending in `suffix`.
 * @param suffix Suffix to remove; only its length is used.
 * @return Text without its last `suffix.size()` bytes.
 */
std::string stripSuffix(std::string_view s, std::string_view suffix);

/**
 * @brief Remove sentence-final punctuation (periods, exclamation marks, question marks).
 * @param s Input text.
 * @return Copy without the trailing punctuation.
 */
std::string stripTrailingPunctuation(std::string_view s);

/**
 * @brief Remove leading Markdown heading marks (`#`) and trim the remainder.
 * @param s Heading line.
 * @return Trimmed heading text.
 */
std::string stripLeadingHashes(std::string_view s);

/**
 * @brief Split a document into lines, dropping LF and CRLF line endings.
 * @param doc Input document.
 * @return Lines without line endings; a final line ending does not add an empty line.
 */
std::vector<std::string> splitLines(const std::string& doc);

/**
 * @brief Join lines with LF, without a trailing line ending.
 * @param lines Lines to join.
 * @return Joined text.
 */
std::string joinLines(const std::vector<std::string>& lines);

/**
 * @brief Locate whitespace-separated tokens.
 * @param text Input text.
 * @return Half-open `[start, end)` byte offsets of each token, in order.
 */
std::vector<std::pair<size_t, size_t>> whitespaceTokenSpans(std::string_view text);

/**
 * @brief Split text into whitespace-separated tokens.
 * @param text Input text.
 * @return Tokens in order.
 */
std::vector<std::string> splitWhitespaceTokens(std::string_view text);

/**
 * @brief Count non-overlapping occurrences of a substring.
 * @param text Text to search.
 * @param needle Substring to count.
 * @return Number of occurrences, or 0 if `needle` is empty.
 */
size_t countSubstring(std::string_view text, std::string_view needle);

/**
 * @brief Remove the first listed suffix that matches and leaves a non-empty stem.
 * @param token Input token.
 * @param suffixes Suffixes in priority order.
 * @param[out] outStem Token without the matched suffix; unchanged when nothing matches.
 * @return true if a suffix was removed.
 */
bool stripAnySuffix(
    std::string_view token,
    const std::vector<std::string_view>& suffixes,
    std::string& outStem);

/**
 * @brief Remove the first listed suffix that matches and report which one it was.
 * @param token Input token.
 * @param suffixes Suffixes in priority order.
 * @param[out] outStem Token without the matched suffix; unchanged when nothing matches.
 * @param[out] outMatchedSuffix Matched suffix; ignored when null, unchanged when nothing matches.
 * @return true if a suffix was removed.
 */
bool stripAnySuffix(
    std::string_view token,
    const std::vector<std::string_view>& suffixes,
    std::string& outStem,
    std::string* outMatchedSuffix);

/**
 * @brief Check whether a token is a decimal number with an optional leading `-`.
 * @param s Token to test.
 * @return true if the whole token is a signed or unsigned number.
 */
bool isSignedNumberToken(std::string_view s);

/**
 * @brief Escape backslashes and double quotes for a KSJ string literal.
 * @param s Raw text.
 * @return Escaped text without surrounding quotes.
 */
std::string escapeKsjString(std::string_view s);

/**
 * @brief Format items as `['a', 'b']` for diagnostic messages.
 * @param items Items to list.
 * @return Formatted list.
 */
std::string formatList(const std::vector<std::string>& items);

/**
 * @brief Check whether a noun takes the particle forms used after a final consonant (받침).
 * @param noun Target noun expression.
 * @return true if `InflectionNormalizer::selectEulReul` selects `을`.
 */
bool hasHangulCoda(const std::string& noun);

/**
 * @brief Select the subject particle `이` or `가` for a noun.
 * @param noun Target noun expression.
 * @return `"이"` if `hasHangulCoda(noun)`, otherwise `"가"`.
 */
std::string selectIGa(const std::string& noun);

/**
 * @brief Select the topic particle `은` or `는` for a noun.
 * @param noun Target noun expression.
 * @return `"은"` if `hasHangulCoda(noun)`, otherwise `"는"`.
 */
std::string selectEunNeun(const std::string& noun);

/**
 * @brief Select the conjunctive particle `과` or `와` for a noun.
 * @param noun Target noun expression.
 * @return `"과"` if `hasHangulCoda(noun)`, otherwise `"와"`.
 */
std::string selectGwaWa(const std::string& noun);

/**
 * @brief Re-select the allomorph of a particle so that it agrees with a new stem.
 * @param stem Stem the particle will be attached to.
 * @param origParticle Particle as originally written.
 * @return Agreeing allomorph, or `origParticle` unchanged if it has no allomorph pair.
 */
std::string adjustParticleForStem(const std::string& stem, const std::string& origParticle);

/**
 * @brief Split trailing punctuation (periods, commas, exclamation marks, question marks) off a token.
 * @param token Input token.
 * @param[out] outCore Token without the trailing punctuation.
 * @param[out] outPunct Removed punctuation; empty if there was none.
 */
void splitTrailingPunct(
    std::string_view token,
    std::string& outCore,
    std::string& outPunct);

} // namespace detail
} // namespace korean_ir
} // namespace kingsejong
