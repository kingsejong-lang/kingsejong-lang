/**
 * @file KoreanIRCompiler.cpp
 * @brief Document-level driver of the four-stage Controlled Procedural Korean compiler.
 * @author KingSejong Team
 * @date 2026-12-07
 */

#include "korean_ir/KoreanIRCompiler.h"

#include "korean_ir/CompilerInternal.h"
#include "korean_ir/Sha256.h"
#include "korean_ir/TextUtil.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kingsejong {
namespace korean_ir {

using namespace detail;

namespace {

bool isMarkdownTableSeparator(std::string_view line)
{
    const std::string trimmed = InflectionNormalizer::trim(line);
    if (trimmed.empty() || trimmed.find('|') == std::string::npos || trimmed.find('-') == std::string::npos)
    {
        return false;
    }
    std::string_view inner(trimmed);
    if (!inner.empty() && inner.front() == '|')
    {
        inner.remove_prefix(1);
    }
    if (!inner.empty() && inner.back() == '|')
    {
        inner.remove_suffix(1);
    }
    if (inner.empty())
    {
        return false;
    }
    size_t pos = 0;
    size_t cellCount = 0;
    while (pos <= inner.size())
    {
        const size_t bar = inner.find('|', pos);
        const std::string_view rawCell = (bar == std::string_view::npos)
            ? inner.substr(pos)
            : inner.substr(pos, bar - pos);
        const std::string cell = InflectionNormalizer::trim(rawCell);
        if (cell.empty())
        {
            return false;
        }
        bool hasDash = false;
        for (const char c : cell)
        {
            if (c == '-')
            {
                hasDash = true;
            }
            else if (c != ':')
            {
                return false;
            }
        }
        if (!hasDash)
        {
            return false;
        }
        ++cellCount;
        if (bar == std::string_view::npos)
        {
            break;
        }
        pos = bar + 1;
    }
    return cellCount >= 1;
}

std::vector<std::string> parseMarkdownTableRow(std::string_view line)
{
    const std::string trimmed = InflectionNormalizer::trim(line);
    std::string_view inner(trimmed);
    if (!inner.empty() && inner.front() == '|')
    {
        inner.remove_prefix(1);
    }
    if (!inner.empty() && inner.back() == '|')
    {
        inner.remove_suffix(1);
    }
    std::vector<std::string> cells;
    size_t pos = 0;
    while (pos <= inner.size())
    {
        const size_t bar = inner.find('|', pos);
        const std::string_view rawCell = (bar == std::string_view::npos)
            ? inner.substr(pos)
            : inner.substr(pos, bar - pos);
        cells.push_back(InflectionNormalizer::trim(rawCell));
        if (bar == std::string_view::npos)
        {
            break;
        }
        pos = bar + 1;
    }
    return cells;
}

std::string formatTableCell(std::string_view cell)
{
    if (isSignedNumberToken(cell) || cell == "참" || cell == "거짓")
    {
        return std::string(cell);
    }
    if (cell.size() >= 2 &&
        ((cell.front() == '"' && cell.back() == '"') ||
         (cell.front() == '\'' && cell.back() == '\'')))
    {
        const std::string_view unquoted = cell.substr(1, cell.size() - 2);
        return "\"" + escapeKsjString(unquoted) + "\"";
    }
    return "\"" + escapeKsjString(cell) + "\"";
}

bool parseListItem(const std::string& raw, size_t& outIndent, std::string& outStmt)
{
    size_t i = 0;
    while (i < raw.size() && isAsciiSpace(raw[i]))
    {
        ++i;
    }
    const size_t indent = i;
    if (i >= raw.size())
    {
        return false;
    }
    if (raw[i] == '-' || raw[i] == '*')
    {
        ++i;
    }
    else if (isAsciiDigit(raw[i]))
    {
        while (i < raw.size() && isAsciiDigit(raw[i]))
        {
            ++i;
        }
        if (i >= raw.size() || raw[i] != '.')
        {
            return false;
        }
        ++i;
    }
    else
    {
        return false;
    }

    if (i >= raw.size() || !isAsciiSpace(raw[i]))
    {
        return false;
    }
    while (i < raw.size() && isAsciiSpace(raw[i]))
    {
        ++i;
    }
    outIndent = indent;
    outStmt = InflectionNormalizer::trim(std::string_view(raw).substr(i));
    return true;
}

bool extractEventWhenName(const std::string& stem, std::string& outEventName)
{
    const auto words = splitWhitespaceTokens(stem);
    if (words.size() == 2 && (words[1] == "발생할" || words[1] == "발생될"))
    {
        std::string eventName;
        if (stripAnySuffix(words[0], {"이", "가"}, eventName) &&
            InflectionNormalizer::isIdentifierToken(eventName))
        {
            outEventName = std::move(eventName);
            return true;
        }
    }
    return false;
}

} // namespace

namespace detail {

CompileResult makeError(
    CompileOutcome outcome,
    std::string message,
    int mdLine,
    int mdColStart,
    int mdColEnd)
{
    CompileResult res;
    res.outcome = outcome;
    res.errors.push_back(message);
    res.diagnostics.push_back(DiagnosticEntry{
        mdLine,
        mdColStart,
        std::max(mdColStart, mdColEnd),
        "error",
        outcomeToString(outcome),
        std::move(message),
    });
    return res;
}

} // namespace detail

std::string outcomeToString(CompileOutcome outcome)
{
    switch (outcome)
    {
        case CompileOutcome::COMPILED: return "COMPILED";
        case CompileOutcome::IGNORED_PROSE: return "IGNORED_PROSE";
        case CompileOutcome::QUALITATIVE_EFFECT: return "QUALITATIVE_EFFECT";
        case CompileOutcome::AMBIGUITY_ERROR: return "AMBIGUITY_ERROR";
        case CompileOutcome::UNKNOWN_VERB_ERROR: return "UNKNOWN_VERB_ERROR";
        case CompileOutcome::COMPILE_ERROR: return "COMPILE_ERROR";
    }
    return "COMPILE_ERROR";
}

KoreanIRCompiler::KoreanIRCompiler(
    DomainSchema schema,
    bool traceWorkflow,
    std::string schemaVersion)
    : schema_(std::move(schema))
    , traceWorkflow_(traceWorkflow)
    , schemaVersion_(std::move(schemaVersion))
{
}

CompileResult KoreanIRCompiler::compileDocument(const std::string& doc) const
{
    // Hash raw bytes verbatim before CRLF normalization for Windows/POSIX lock parity.
    const std::string rawSha256 = sha256Hex(doc);
    const std::vector<std::string> lines = splitLines(doc);

    DomainSchema activeSchema = schema_;
    DiscourseContext discourse;

    bool inGate = false;
    bool inCodeBlock = false;
    std::string codeLang;
    std::vector<std::string> ksjLines;
    SourceMap sourceMap;
    std::vector<std::string> warnings;
    std::vector<WorkflowConstraint> constraints;
    bool hadQualitative = false;
    bool procOpen = false;
    std::string pendingTableName;
    int lastEmittedMdLine = 1;

    struct BlockFrame
    {
        size_t indent = 0;
        std::string kind;
        bool isParagraphScope = false;
    };
    std::vector<BlockFrame> blockStack;

    const auto makePad = [&]() -> std::string {
        return std::string(blockStack.size() * 4 + (procOpen ? 4 : 0), ' ');
    };

    const auto computeSpan = [](const std::string& raw, int& colStart, int& colEnd, std::string& trimmed) {
        size_t lead = 0;
        while (lead < raw.size() && isAsciiSpace(raw[lead]))
        {
            ++lead;
        }
        trimmed = InflectionNormalizer::trim(raw);
        if (trimmed.empty())
        {
            colStart = 1;
            colEnd = 1;
        }
        else
        {
            colStart = static_cast<int>(lead) + 1;
            colEnd = std::max(colStart, static_cast<int>(lead + trimmed.size()));
        }
    };

    const auto emitKsj = [&](const std::string& code,
                             int mdLine,
                             int mdColStart,
                             int mdColEnd,
                             const std::string& mdText,
                             bool allowEmptySingleLine = false) {
        if (code.empty() && !allowEmptySingleLine)
        {
            return;
        }
        lastEmittedMdLine = std::max(1, mdLine);
        size_t pos = 0;
        while (true)
        {
            const size_t nl = code.find('\n', pos);
            const std::string single = (nl == std::string::npos)
                ? code.substr(pos)
                : code.substr(pos, nl - pos);
            ksjLines.push_back(single);
            const int ksjLine = static_cast<int>(ksjLines.size());
            sourceMap.addMapping(SourceMapEntry{
                ksjLine,
                std::max(1, mdLine),
                std::max(1, mdColStart),
                std::max(std::max(1, mdColStart), mdColEnd),
                mdText,
            });
            if (nl == std::string::npos)
            {
                break;
            }
            pos = nl + 1;
        }
    };

    const auto finalizeError = [&](CompileResult errRes,
                                   int mdLine,
                                   int mdColStart,
                                   int mdColEnd,
                                   const std::string& sentenceText) -> CompileResult {
        if (errRes.diagnostics.empty() && !errRes.errors.empty())
        {
            errRes.diagnostics.push_back(DiagnosticEntry{
                mdLine,
                mdColStart,
                std::max(mdColStart, mdColEnd),
                "error",
                outcomeToString(errRes.outcome),
                errRes.errors.front(),
            });
        }
        else
        {
            for (auto& d : errRes.diagnostics)
            {
                d.mdLine = mdLine;
                d.mdColStart = mdColStart;
                d.mdColEnd = std::max(mdColStart, mdColEnd);
            }
        }
        if (errRes.outcome == CompileOutcome::AMBIGUITY_ERROR && !errRes.disambiguation.has_value())
        {
            errRes.disambiguation = Disambiguator::analyze(sentenceText, activeSchema, discourse);
        }
        return errRes;
    };

    const auto openWhenBlock = [&](const std::string& whenLine,
                                   size_t indent,
                                   bool isParagraphScope,
                                   int mdLine,
                                   int mdColStart,
                                   int mdColEnd,
                                   const std::string& mdText) -> std::optional<CompileResult> {
        const std::string basePad = makePad();
        const std::string whenStem = InflectionNormalizer::trim(stripSuffix(whenLine, "때:"));
        std::string eventName;
        if (extractEventWhenName(whenStem, eventName))
        {
            emitKsj(basePad + "함수 " + eventName + "_발생시() {", mdLine, mdColStart, mdColEnd, mdText);
            blockStack.push_back({indent, "event", isParagraphScope});
            return std::nullopt;
        }

        const std::string condText = normalizeWhenStemToCondition(whenStem);
        std::string condKsj;
        if (auto condErr = parseConditionClause(condText, activeSchema, discourse, condKsj);
            condErr.has_value())
        {
            return finalizeError(*condErr, mdLine, mdColStart, mdColEnd, whenLine);
        }
        emitKsj(basePad + "만약 (" + condKsj + ") {", mdLine, mdColStart, mdColEnd, mdText);
        blockStack.push_back({indent, "if", isParagraphScope});
        return std::nullopt;
    };

    for (size_t lineIdx = 0; lineIdx < lines.size(); ++lineIdx)
    {
        const std::string& raw = lines[lineIdx];
        const int mdLine = static_cast<int>(lineIdx) + 1;
        int mdColStart = 1;
        int mdColEnd = 1;
        std::string stripped;
        computeSpan(raw, mdColStart, mdColEnd, stripped);

        // Code fence escape hatch (```ksj)
        if (InflectionNormalizer::startsWith(stripped, "```"))
        {
            pendingTableName.clear();
            if (!inCodeBlock)
            {
                inCodeBlock = true;
                codeLang = InflectionNormalizer::trim(std::string_view(stripped).substr(3));
            }
            else
            {
                inCodeBlock = false;
                codeLang.clear();
            }
            continue;
        }

        if (inCodeBlock)
        {
            if (codeLang == "ksj")
            {
                emitKsj(raw, mdLine, mdColStart, mdColEnd, stripped, /*allowEmptySingleLine=*/true);
            }
            continue;
        }

        if (stripped.empty())
        {
            continue;
        }

        // Markdown headings close open blocks/procedures BEFORE updating gate state.
        if (stripped.front() == '#')
        {
            pendingTableName.clear();
            while (!blockStack.empty())
            {
                blockStack.pop_back();
                emitKsj(makePad() + "}", mdLine, mdColStart, mdColEnd, stripped);
            }
            if (procOpen)
            {
                emitKsj("}", mdLine, mdColStart, mdColEnd, stripped);
                procOpen = false;
            }
            const std::string headingText = stripLeadingHashes(stripped);
            if (InflectionNormalizer::endsWith(headingText, "때:"))
            {
                inGate = true;
                if (auto err = openWhenBlock(
                        headingText, 0, /*isParagraphScope=*/true, mdLine, mdColStart, mdColEnd, stripped);
                    err.has_value())
                {
                    return *err;
                }
                continue;
            }
            if (headingText == "절차" ||
                InflectionNormalizer::endsWith(headingText, "하기") ||
                InflectionNormalizer::endsWith(headingText, "절차"))
            {
                inGate = true;
            }
            else
            {
                inGate = false;
            }
            continue;
        }

        // Procedure definition header inside gate
        if (inGate && InflectionNormalizer::endsWith(stripped, "려면:"))
        {
            pendingTableName.clear();
            while (!blockStack.empty())
            {
                blockStack.pop_back();
                emitKsj(makePad() + "}", mdLine, mdColStart, mdColEnd, stripped);
            }
            if (procOpen)
            {
                emitKsj("}", mdLine, mdColStart, mdColEnd, stripped);
                procOpen = false;
            }
            CompileResult res = parseProcedureHeader(stripped, activeSchema, discourse);
            if (res.outcome != CompileOutcome::COMPILED)
            {
                return finalizeError(res, mdLine, mdColStart, mdColEnd, stripped);
            }
            emitKsj(res.ksjCode, mdLine, mdColStart, mdColEnd, stripped);
            procOpen = true;
            continue;
        }

        // Out-of-gate prose: never execute; record warning if action-like
        if (!inGate)
        {
            if (looksLikeActionSentence(stripped, activeSchema.registeredVerbs()))
            {
                warnings.push_back("Out-of-gate procedural-looking prose ignored: '" + stripped + "'");
            }
            continue;
        }

        // Markdown table inside gate: "| col1 | col2 |" followed by separator "|---|---|"
        if (InflectionNormalizer::startsWith(stripped, "|") &&
            lineIdx + 1 < lines.size() &&
            isMarkdownTableSeparator(lines[lineIdx + 1]))
        {
            const std::vector<std::string> headers = parseMarkdownTableRow(stripped);
            if (headers.empty())
            {
                return makeError(
                    CompileOutcome::COMPILE_ERROR,
                    "Empty Markdown table header.",
                    mdLine,
                    mdColStart,
                    mdColEnd);
            }

            // Skip separator row
            ++lineIdx;

            std::vector<std::string> dictEntries;
            while (lineIdx + 1 < lines.size())
            {
                const std::string nextTrimmed = InflectionNormalizer::trim(lines[lineIdx + 1]);
                if (!InflectionNormalizer::startsWith(nextTrimmed, "|"))
                {
                    break;
                }
                ++lineIdx;
                const int rowMdLine = static_cast<int>(lineIdx) + 1;
                int rowColStart = 1;
                int rowColEnd = 1;
                std::string rowTrimmed;
                computeSpan(lines[lineIdx], rowColStart, rowColEnd, rowTrimmed);

                const std::vector<std::string> cells = parseMarkdownTableRow(rowTrimmed);
                if (cells.size() != headers.size())
                {
                    return makeError(
                        CompileOutcome::COMPILE_ERROR,
                        "Markdown table row column count mismatch.",
                        rowMdLine,
                        rowColStart,
                        rowColEnd);
                }

                std::string dictLit = "{";
                for (size_t ci = 0; ci < headers.size(); ++ci)
                {
                    if (ci > 0)
                    {
                        dictLit += ", ";
                    }
                    dictLit += "\"" + escapeKsjString(headers[ci]) + "\": " + formatTableCell(cells[ci]);
                }
                dictLit += "}";
                dictEntries.push_back(std::move(dictLit));
            }

            const std::string varName = pendingTableName.empty() ? "표_데이터" : pendingTableName;
            pendingTableName.clear();

            std::string arrLit = "[";
            for (size_t di = 0; di < dictEntries.size(); ++di)
            {
                if (di > 0)
                {
                    arrLit += ", ";
                }
                arrLit += dictEntries[di];
            }
            arrLit += "]";

            emitKsj(makePad() + varName + " = " + arrLit, mdLine, mdColStart, mdColEnd, stripped);
            discourse.definedIdentifiers.insert(varName);
            discourse.topic = varName;

            std::string elemName;
            if (const EntityDef* existingColl = activeSchema.findEntity(varName);
                existingColl != nullptr && !existingColl->element.empty())
            {
                elemName = existingColl->element;
            }
            else if (InflectionNormalizer::endsWith(varName, "들") &&
                     varName.size() > std::string_view("들").size())
            {
                elemName = stripSuffix(varName, "들");
            }
            else
            {
                elemName = varName + "_항목";
            }

            EntityDef collDef{"Collection", elemName, {"길이"}};
            if (const EntityDef* existingColl = activeSchema.findEntity(varName); existingColl != nullptr)
            {
                collDef.attrs = existingColl->attrs;
                if (std::find(collDef.attrs.begin(), collDef.attrs.end(), "길이") == collDef.attrs.end())
                {
                    collDef.attrs.push_back("길이");
                }
            }
            activeSchema.registerEntity(varName, std::move(collDef));

            EntityDef elemDef{"Record", "", headers};
            if (const EntityDef* existingElem = activeSchema.findEntity(elemName); existingElem != nullptr)
            {
                elemDef.type = existingElem->type;
                elemDef.element = existingElem->element;
                elemDef.attrs = existingElem->attrs;
                for (const auto& h : headers)
                {
                    if (std::find(elemDef.attrs.begin(), elemDef.attrs.end(), h) == elemDef.attrs.end())
                    {
                        elemDef.attrs.push_back(h);
                    }
                }
            }
            activeSchema.registerEntity(elemName, std::move(elemDef));
            continue;
        }

        // Numbered or bulleted list items inside gate
        size_t itemIndent = 0;
        std::string stmtText;
        if (!parseListItem(raw, itemIndent, stmtText))
        {
            // Standalone non-list "~할 때:" paragraph trigger inside gate
            if (InflectionNormalizer::endsWith(stripped, "때:"))
            {
                pendingTableName.clear();
                while (!blockStack.empty())
                {
                    blockStack.pop_back();
                    emitKsj(makePad() + "}", mdLine, mdColStart, mdColEnd, stripped);
                }
                if (auto err = openWhenBlock(
                        stripped, 0, /*isParagraphScope=*/true, mdLine, mdColStart, mdColEnd, stripped);
                    err.has_value())
                {
                    return *err;
                }
                continue;
            }

            // Optional table name hint before a Markdown table
            bool matchedTableHint = false;
            if (!stripped.empty() && stripped.back() == ':' &&
                !InflectionNormalizer::endsWith(stripped, "려면:") &&
                !InflectionNormalizer::endsWith(stripped, "이면:") &&
                !InflectionNormalizer::endsWith(stripped, "다면:") &&
                !InflectionNormalizer::endsWith(stripped, "아니면:") &&
                !InflectionNormalizer::endsWith(stripped, "때:"))
            {
                const std::string cand = InflectionNormalizer::trim(
                    std::string_view(stripped).substr(0, stripped.size() - 1));
                if (InflectionNormalizer::isIdentifierToken(cand))
                {
                    pendingTableName = cand;
                    matchedTableHint = true;
                }
                else
                {
                    const auto hintTokens = splitWhitespaceTokens(cand);
                    if (hintTokens.size() >= 2 && InflectionNormalizer::isIdentifierToken(hintTokens.back()))
                    {
                        pendingTableName = hintTokens.back();
                        matchedTableHint = true;
                    }
                }
            }
            else if (InflectionNormalizer::startsWith(stripped, "데이터:"))
            {
                const std::string cand = InflectionNormalizer::trim(
                    std::string_view(stripped).substr(std::string_view("데이터:").size()));
                if (InflectionNormalizer::isIdentifierToken(cand))
                {
                    pendingTableName = cand;
                    matchedTableHint = true;
                }
            }
            if (!matchedTableHint)
            {
                pendingTableName.clear();
            }
            continue;
        }

        pendingTableName.clear();

        // Close indented blocks when dedenting
        while (!blockStack.empty() &&
               !blockStack.back().isParagraphScope &&
               itemIndent <= blockStack.back().indent)
        {
            if (InflectionNormalizer::startsWith(stmtText, "아니면:") &&
                blockStack.back().kind == "if" &&
                itemIndent == blockStack.back().indent)
            {
                break;
            }
            blockStack.pop_back();
            emitKsj(makePad() + "}", mdLine, mdColStart, mdColEnd, stripped);
        }

        const std::string basePad = makePad();

        // Indented else block header
        if (stmtText == "아니면:")
        {
            if (blockStack.empty() || blockStack.back().kind != "if")
            {
                return finalizeError(
                    makeError(
                        CompileOutcome::AMBIGUITY_ERROR,
                        "Dangling '아니면:' ambiguity without matching indented 'if' block.",
                        mdLine,
                        mdColStart,
                        mdColEnd),
                    mdLine,
                    mdColStart,
                    mdColEnd,
                    stmtText);
            }
            const bool parentParagraphScope = blockStack.back().isParagraphScope;
            blockStack.pop_back();
            emitKsj(makePad() + "} 아니면 {", mdLine, mdColStart, mdColEnd, stripped);
            blockStack.push_back({itemIndent, "else", parentParagraphScope});
            continue;
        }

        // Indented if block header
        if (InflectionNormalizer::endsWith(stmtText, "이면:") ||
            InflectionNormalizer::endsWith(stmtText, "다면:"))
        {
            const std::string condText = stmtText.substr(0, stmtText.size() - 1);
            std::string condKsj;
            if (auto condErr = parseConditionClause(condText, activeSchema, discourse, condKsj);
                condErr.has_value())
            {
                return finalizeError(*condErr, mdLine, mdColStart, mdColEnd, stmtText);
            }
            emitKsj(basePad + "만약 (" + condKsj + ") {", mdLine, mdColStart, mdColEnd, stripped);
            blockStack.push_back({itemIndent, "if", /*isParagraphScope=*/false});
            continue;
        }

        // List-item "~할 때:" block header
        if (InflectionNormalizer::endsWith(stmtText, "때:"))
        {
            if (auto err = openWhenBlock(
                    stmtText, itemIndent, /*isParagraphScope=*/false, mdLine, mdColStart, mdColEnd, stripped);
                err.has_value())
            {
                return *err;
            }
            continue;
        }

        // Compile individual gated procedural sentence
        CompileResult sentRes = compileSentence(stmtText, activeSchema, discourse, basePad, mdLine);
        if (sentRes.outcome == CompileOutcome::AMBIGUITY_ERROR ||
            sentRes.outcome == CompileOutcome::UNKNOWN_VERB_ERROR ||
            sentRes.outcome == CompileOutcome::COMPILE_ERROR)
        {
            return finalizeError(std::move(sentRes), mdLine, mdColStart, mdColEnd, stmtText);
        }
        if (sentRes.outcome == CompileOutcome::QUALITATIVE_EFFECT)
        {
            hadQualitative = true;
        }
        const std::string guardedKsj = enforceConstraintsOnKsj(sentRes.ksjCode, constraints);
        emitKsj(guardedKsj, mdLine, mdColStart, mdColEnd, stripped);
        warnings.insert(warnings.end(), sentRes.warnings.begin(), sentRes.warnings.end());
        constraints.insert(constraints.end(), sentRes.constraints.begin(), sentRes.constraints.end());
    }

    // Close remaining open blocks and procedure body
    while (!blockStack.empty())
    {
        blockStack.pop_back();
        emitKsj(makePad() + "}", lastEmittedMdLine, 1, 1, "}");
    }
    if (procOpen)
    {
        emitKsj("}", lastEmittedMdLine, 1, 1, "}");
    }

    if (ksjLines.empty())
    {
        CompileResult res;
        res.outcome = CompileOutcome::IGNORED_PROSE;
        res.warnings = std::move(warnings);
        res.constraints = std::move(constraints);
        return res;
    }

    const std::string finalKsj = joinLines(ksjLines);
    LockEntry lock;
    lock.schemaVersion = schemaVersion_;
    lock.sourceSha256 = rawSha256;
    lock.deterministic = !hadQualitative;
    lock.traceWorkflow = traceWorkflow_;
    lock.loweredKsj = finalKsj;

    CompileResult res;
    res.outcome = hadQualitative ? CompileOutcome::QUALITATIVE_EFFECT : CompileOutcome::COMPILED;
    res.ksjCode = finalKsj;
    res.warnings = std::move(warnings);
    res.lockEntry = std::move(lock);
    res.sourceMap = std::move(sourceMap);
    res.constraints = std::move(constraints);
    return res;
}

} // namespace korean_ir
} // namespace kingsejong
