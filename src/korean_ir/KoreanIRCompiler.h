#pragma once

/**
 * @file KoreanIRCompiler.h
 * @brief Four-stage Controlled Procedural Korean compiler lowering Markdown workflows to canonical KSJ.
 * @author KingSejong Team
 * @date 2026-12-02
 */

#include "korean_ir/DiscourseContext.h"
#include "korean_ir/DomainSchema.h"
#include "korean_ir/InflectionNormalizer.h"
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kingsejong {
namespace korean_ir {

/**
 * @enum CompileOutcome
 * @brief Deterministic compilation outcome for a Korean procedural workflow document.
 */
enum class CompileOutcome
{
    COMPILED,            ///< Successfully lowered to deterministic KSJ code.
    IGNORED_PROSE,       ///< Document contained only out-of-gate descriptive prose (nothing executed).
    QUALITATIVE_EFFECT,  ///< Contains explicit Layer 3 `판단한다` qualitative effect (non-deterministic).
    AMBIGUITY_ERROR,     ///< Rejected due to unresolved structural, topic, or schema ambiguity.
    UNKNOWN_VERB_ERROR,  ///< Rejected due to unrecognized verb (with distance-1 suggestions if available).
    COMPILE_ERROR        ///< Rejected due to syntax/slot/unbound-token/missing-argument error.
};

/**
 * @brief Convert CompileOutcome to its canonical uppercase string identifier.
 * @param outcome Compilation outcome enum value.
 * @return Canonical uppercase name matching `corpus.json` and verification contracts.
 */
std::string outcomeToString(CompileOutcome outcome);

/**
 * @struct LockEntry
 * @brief Deterministic lockfile payload binding raw source SHA-256 to lowered KSJ code.
 */
struct LockEntry
{
    std::string schemaVersion = "0.1";  ///< Lockfile format version (`"schema_version"`).
    std::string sourceSha256;           ///< Raw source byte SHA-256 hex digest (`"source_sha256"`).
    bool deterministic = true;          ///< False if Layer 3 qualitative effect is present (`"deterministic"`).
    bool traceWorkflow = false;         ///< Whether `--trace-workflow` hooks were emitted (`"trace_workflow"`).
    std::string loweredKsj;             ///< Canonical lowered KingSejong source (`"lowered_ksj"`).
};

/**
 * @brief Serialize a LockEntry to its canonical snake_case JSON representation.
 * @param entry LockEntry to serialize.
 * @return JSON object with `schema_version`, `source_sha256`, `deterministic`, `trace_workflow`, `lowered_ksj`.
 */
nlohmann::json lockEntryToJson(const LockEntry& entry);

/**
 * @brief Deserialize and strictly validate a LockEntry from a JSON object.
 * @param j Parsed JSON value.
 * @return Validated LockEntry, or std::nullopt if malformed or invalid SHA-256 format.
 */
std::optional<LockEntry> lockEntryFromJson(const nlohmann::json& j);

/**
 * @struct CompileResult
 * @brief Complete output of compiling a Korean procedural workflow document.
 */
struct CompileResult
{
    CompileOutcome outcome = CompileOutcome::COMPILE_ERROR;  ///< Compilation outcome classification.
    std::string ksjCode;                                     ///< Lowered canonical KSJ code (empty on error/prose).
    std::vector<std::string> warnings;                       ///< Non-fatal warnings (e.g., out-of-gate prose).
    std::vector<std::string> errors;                         ///< Diagnostic error messages on failure.
    std::optional<LockEntry> lockEntry;                      ///< Generated lockfile entry when compilation succeeds.
};

/**
 * @class KoreanIRCompiler
 * @brief Compiles gated Korean Markdown workflows into canonical KingSejong (`.ksj`) source and lockfiles.
 */
class KoreanIRCompiler
{
public:
    /**
     * @brief Construct a KoreanIRCompiler with a domain schema and compilation options.
     * @param schema Domain schema value (stored internally to avoid dangling references).
     * @param traceWorkflow If true, instruments conditionals with deterministic condition-failure warning hooks.
     * @param schemaVersion Lockfile schema version string (default `"0.1"`).
     */
    explicit KoreanIRCompiler(
        DomainSchema schema,
        bool traceWorkflow = false,
        std::string schemaVersion = "0.1");

    /**
     * @brief Compile a complete Markdown procedural workflow document.
     * @param doc Raw UTF-8 document bytes (hashed verbatim before CRLF line normalization).
     * @return CompileResult containing outcome, lowered KSJ, diagnostics, and optional LockEntry.
     */
    CompileResult compileDocument(const std::string& doc) const;

    /**
     * @brief Verify that raw source bytes match a previously generated LockEntry's SHA-256 digest.
     * @param source Raw UTF-8 source document bytes.
     * @param entry LockEntry to verify against.
     * @return true iff `sha256Hex(source) == entry.sourceSha256`.
     */
    static bool verifyLock(std::string_view source, const LockEntry& entry);

private:
    DomainSchema schema_;       ///< Domain entity graph and compound case-frame registry.
    bool traceWorkflow_;        ///< Enables `--trace-workflow` failure logging hooks.
    std::string schemaVersion_; ///< Version string emitted in `LockEntry::schemaVersion`.

    /**
     * @brief Check whether a prose line outside a procedural gate looks like an action sentence.
     * @param text Trimmed line text.
     * @return true if the line ends with a known inflected verb or `-이다`.
     */
    bool looksLikeActionSentence(const std::string& text) const;

    /**
     * @brief Run deterministic Zero-Guessing structural and schema ambiguity pre-checks.
     * @param sentence Single gated sentence text.
     * @return AMBIGUITY_ERROR CompileResult if ambiguous, otherwise std::nullopt.
     */
    std::optional<CompileResult> checkStructuralAmbiguities(const std::string& sentence) const;

    /**
     * @brief Parse a procedure definition header (`<param>의 <obj>을/를 <stem>려면:`).
     * @param header Trimmed header line ending in `하려면:`.
     * @param discourse Mutable discourse context updated with parameter topic.
     * @return CompileResult emitting `함수 <obj>_<stem>기(<param>) {` or COMPILE_ERROR.
     */
    CompileResult parseProcedureHeader(const std::string& header, DiscourseContext& discourse) const;

    /**
     * @brief Compile a single gated procedural sentence.
     * @param text Sentence text without list marker.
     * @param discourse Mutable discourse context.
     * @param pad Indentation prefix for emitted KSJ lines.
     * @return CompileResult for the sentence.
     */
    CompileResult compileSentence(
        const std::string& text,
        DiscourseContext& discourse,
        const std::string& pad) const;

    /**
     * @brief Parse a conditional predicate clause into a KSJ boolean expression.
     * @param condRaw Raw condition clause text.
     * @param discourse Active discourse context.
     * @param[out] outExpr Resulting KSJ condition expression on success.
     * @return std::nullopt on success, or error CompileResult on failure.
     */
    std::optional<CompileResult> parseConditionClause(
        const std::string& condRaw,
        DiscourseContext& discourse,
        std::string& outExpr) const;

    /**
     * @brief Compile a single- or multi-clause verbal chain (`-아서`/`-어서` pipe and `-고` sequence).
     * @param clean Sentence text stripped of trailing periods.
     * @param discourse Mutable discourse context.
     * @param pad Indentation prefix for emitted KSJ lines.
     * @return CompileResult for the clause chain.
     */
    CompileResult compileClauseChain(
        const std::string& clean,
        DiscourseContext& discourse,
        const std::string& pad) const;

    /**
     * @brief Lower one verb clause using compound case-frame matching, topic slot elimination, and ellipsis recovery.
     * @param argTokens Pre-verbal argument eojeol tokens.
     * @param lemma Normalized verb lemma.
     * @param link Ending linkage role for this clause.
     * @param prevLink Linkage role of the preceding clause, if any.
     * @param discourse Mutable discourse context.
     * @param pad Indentation prefix for emitted KSJ lines.
     * @return CompileResult for this single clause.
     */
    CompileResult lowerSingleClause(
        const std::vector<std::string>& argTokens,
        const std::string& lemma,
        ClauseLink link,
        std::optional<ClauseLink> prevLink,
        DiscourseContext& discourse,
        const std::string& pad) const;
};

} // namespace korean_ir
} // namespace kingsejong
