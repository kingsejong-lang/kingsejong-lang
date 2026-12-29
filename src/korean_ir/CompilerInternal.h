#pragma once

/**
 * @file CompilerInternal.h
 * @brief Declarations shared only between the source files that implement KoreanIRCompiler.
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "korean_ir/KoreanIRCompiler.h"
#include <string>

namespace kingsejong {
namespace korean_ir {

namespace detail {

/**
 * @brief Build a failed CompileResult carrying one error message and one matching diagnostic.
 * @param outcome Error outcome; also used as the diagnostic code.
 * @param message Human-readable error message.
 * @param mdLine 1-based Markdown line number.
 * @param mdColStart 1-based UTF-8 byte column start.
 * @param mdColEnd 1-based UTF-8 byte column end; raised to `mdColStart` if smaller.
 * @return CompileResult without KSJ code.
 */
CompileResult makeError(
    CompileOutcome outcome,
    std::string message,
    int mdLine = 1,
    int mdColStart = 1,
    int mdColEnd = 1);

/**
 * @brief Rewrite the adnominal stem of a `~때:` heading as a conditional clause (e.g., `90 이상일` -> `90 이상이면`).
 * @param stemRaw Heading text before `때:`.
 * @return Conditional clause, or the trimmed stem if no ending matches.
 */
std::string normalizeWhenStemToCondition(const std::string& stemRaw);

/**
 * @brief Rewrite the body of a `~서는 안 된다` sentence as the clause describing its violation (e.g., `비어서는` -> `비었으면`).
 * @param rawBody Sentence text before `안 된다`.
 * @return Conditional clause, or the trimmed body if no ending matches.
 */
std::string normalizeInvariantToCondition(const std::string& rawBody);

} // namespace detail

} // namespace korean_ir
} // namespace kingsejong
