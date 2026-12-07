#pragma once

/**
 * @file SourceMap.h
 * @brief Bidirectional line and column source map between original Markdown workflows and lowered KSJ code.
 * @author KingSejong Team
 * @date 2026-12-07
 */

#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <vector>

namespace kingsejong {
namespace korean_ir {

/**
 * @struct SourceMapEntry
 * @brief Single line mapping linking a 1-based lowered KSJ line back to its 1-based Markdown source span.
 */
struct SourceMapEntry
{
    int ksjLine = 0;         ///< 1-based line number in lowered KSJ output.
    int mdLine = 0;          ///< 1-based line number in original Markdown document.
    int mdColStart = 1;      ///< 1-based UTF-8 byte column where the source statement begins.
    int mdColEnd = 1;        ///< 1-based UTF-8 byte column where the source statement ends.
    std::string mdText;      ///< Original trimmed Markdown line snippet for diagnostics.
};

/**
 * @class SourceMap
 * @brief Stores ordered KSJ-to-Markdown source mappings and remaps downstream diagnostics back to Markdown lines.
 */
class SourceMap
{
public:
    /**
     * @brief Record a mapping entry for one emitted KSJ line.
     * @param entry SourceMapEntry describing the KSJ line and originating Markdown span.
     */
    void addMapping(SourceMapEntry entry);

    /**
     * @brief Look up the originating Markdown span for a 1-based KSJ line number.
     * @param ksjLine 1-based KSJ line number.
     * @return Matching SourceMapEntry if present, otherwise nearest preceding entry or std::nullopt.
     */
    std::optional<SourceMapEntry> lookup(int ksjLine) const;

    /**
     * @brief Remap a KSJ diagnostic message referencing `filename:ksjLine:col` to original Markdown line numbers.
     * @param message Diagnostic message emitted by Parser, SemanticAnalyzer, Evaluator, or VM.
     * @param filename Display filename used during KSJ execution.
     * @return Remapped diagnostic message referencing `.md` line numbers when a mapping exists.
     */
    std::string remapDiagnostic(const std::string& message, const std::string& filename) const;

    /**
     * @brief Return all recorded source map entries in emission order.
     * @return Const reference to entries vector.
     */
    const std::vector<SourceMapEntry>& entries() const { return entries_; }

    /**
     * @brief Check whether no source mappings have been recorded.
     * @return true if empty.
     */
    bool empty() const { return entries_.empty(); }

    /**
     * @brief Clear all recorded mappings.
     */
    void clear() { entries_.clear(); }

    /**
     * @brief Serialize this SourceMap to a JSON object.
     * @return JSON representation with `"version"` and `"mappings"` array.
     */
    nlohmann::json toJson() const;

    /**
     * @brief Deserialize a SourceMap from JSON.
     * @param j JSON object created by `toJson()`.
     * @return Validated SourceMap, or std::nullopt if malformed.
     */
    static std::optional<SourceMap> fromJson(const nlohmann::json& j);

private:
    std::vector<SourceMapEntry> entries_;  ///< Ordered KSJ-to-Markdown mapping records.
};

} // namespace korean_ir
} // namespace kingsejong
