/**
 * @file KoreanIRCompiler.cpp
 * @brief Implementation of the four-stage Controlled Procedural Korean compiler and KSJ lowerer.
 * @author KingSejong Team
 * @date 2026-12-07
 */

#include "korean_ir/KoreanIRCompiler.h"

#include "common/UTF8Utils.h"
#include "korean_ir/Sha256.h"

#include <algorithm>
#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kingsejong {
namespace korean_ir {

namespace {

bool isAsciiDigit(char c)
{
    return c >= '0' && c <= '9';
}

bool isAsciiSpace(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

bool isAsciiWordChar(char c)
{
    return (c >= 'a' && c <= 'z') ||
           (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') ||
           c == '_';
}

bool isLowerHex64(std::string_view s)
{
    if (s.size() != 64)
    {
        return false;
    }
    for (const char c : s)
    {
        const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        if (!ok)
        {
            return false;
        }
    }
    return true;
}

bool isNumberToken(std::string_view s)
{
    if (s.empty() || !isAsciiDigit(s.front()))
    {
        return false;
    }
    size_t i = 0;
    while (i < s.size() && isAsciiDigit(s[i]))
    {
        ++i;
    }
    if (i == s.size())
    {
        return true;
    }
    if (s[i] != '.')
    {
        return false;
    }
    ++i;
    if (i == s.size() || !isAsciiDigit(s[i]))
    {
        return false;
    }
    while (i < s.size() && isAsciiDigit(s[i]))
    {
        ++i;
    }
    return i == s.size();
}

std::string stripSuffix(std::string_view s, std::string_view suffix)
{
    return std::string(s.substr(0, s.size() - suffix.size()));
}

std::string stripTrailingPunctuation(std::string_view s)
{
    size_t end = s.size();
    while (end > 0 && (s[end - 1] == '.' || s[end - 1] == '!' || s[end - 1] == '?'))
    {
        --end;
    }
    return std::string(s.substr(0, end));
}

std::string stripLeadingHashes(std::string_view s)
{
    size_t start = 0;
    while (start < s.size() && s[start] == '#')
    {
        ++start;
    }
    return InflectionNormalizer::trim(s.substr(start));
}

std::vector<std::string> splitLines(const std::string& doc)
{
    std::vector<std::string> lines;
    size_t pos = 0;
    while (pos < doc.size())
    {
        const size_t nl = doc.find('\n', pos);
        const size_t end = (nl == std::string::npos) ? doc.size() : nl;
        std::string line = doc.substr(pos, end - pos);
        if (!line.empty() && line.back() == '\r')
        {
            line.pop_back();
        }
        lines.push_back(std::move(line));
        if (nl == std::string::npos)
        {
            break;
        }
        pos = nl + 1;
    }
    return lines;
}

std::string joinLines(const std::vector<std::string>& lines)
{
    std::string out;
    for (size_t i = 0; i < lines.size(); ++i)
    {
        if (i > 0)
        {
            out += '\n';
        }
        out += lines[i];
    }
    return out;
}

std::vector<std::pair<size_t, size_t>> whitespaceTokenSpans(std::string_view text)
{
    std::vector<std::pair<size_t, size_t>> spans;
    size_t i = 0;
    while (i < text.size())
    {
        while (i < text.size() && isAsciiSpace(text[i]))
        {
            ++i;
        }
        if (i >= text.size())
        {
            break;
        }
        const size_t start = i;
        while (i < text.size() && !isAsciiSpace(text[i]))
        {
            ++i;
        }
        spans.emplace_back(start, i);
    }
    return spans;
}

std::vector<std::string> splitWhitespaceTokens(std::string_view text)
{
    const auto spans = whitespaceTokenSpans(text);
    std::vector<std::string> tokens;
    tokens.reserve(spans.size());
    for (const auto& [start, end] : spans)
    {
        tokens.emplace_back(text.substr(start, end - start));
    }
    return tokens;
}

bool splitOnTokenSequence(
    const std::string& text,
    const std::vector<std::string_view>& seq,
    std::string& outLeft,
    std::string& outRight)
{
    const auto spans = whitespaceTokenSpans(text);
    if (seq.empty() || spans.size() < seq.size() + 2)
    {
        return false;
    }
    for (size_t i = 1; i + seq.size() < spans.size(); ++i)
    {
        bool match = true;
        for (size_t k = 0; k < seq.size(); ++k)
        {
            const auto [s, e] = spans[i + k];
            if (std::string_view(text).substr(s, e - s) != seq[k])
            {
                match = false;
                break;
            }
        }
        if (match)
        {
            outLeft = InflectionNormalizer::trim(std::string_view(text).substr(0, spans[i].first));
            outRight = InflectionNormalizer::trim(std::string_view(text).substr(spans[i + seq.size()].first));
            return !outLeft.empty() && !outRight.empty();
        }
    }
    return false;
}

size_t countSubstring(std::string_view text, std::string_view needle)
{
    if (needle.empty())
    {
        return 0;
    }
    size_t count = 0;
    size_t pos = 0;
    while (pos + needle.size() <= text.size())
    {
        const size_t found = text.find(needle, pos);
        if (found == std::string_view::npos)
        {
            break;
        }
        ++count;
        pos = found + needle.size();
    }
    return count;
}

bool endsWithHangulSyllable(std::string_view s)
{
    if (s.empty())
    {
        return false;
    }
    size_t i = 0;
    size_t lastStart = 0;
    size_t lastLen = 0;
    while (i < s.size())
    {
        const size_t len = common::getUTF8CharLength(static_cast<unsigned char>(s[i]));
        if (len == 0 || i + len > s.size())
        {
            return false;
        }
        lastStart = i;
        lastLen = len;
        i += len;
    }
    char32_t cp = 0;
    const std::string lastChar(s.substr(lastStart, lastLen));
    return common::decodeSingleUTF8Char(lastChar, cp) &&
           InflectionNormalizer::isHangulSyllable(cp);
}

bool stripAnySuffix(
    std::string_view token,
    const std::vector<std::string_view>& suffixes,
    std::string& outStem)
{
    for (const auto suffix : suffixes)
    {
        if (InflectionNormalizer::endsWith(token, suffix) && token.size() > suffix.size())
        {
            outStem = stripSuffix(token, suffix);
            return true;
        }
    }
    return false;
}

bool isSignedNumberToken(std::string_view s)
{
    if (!s.empty() && s.front() == '-')
    {
        return s.size() > 1 && isNumberToken(s.substr(1));
    }
    return isNumberToken(s);
}

std::string escapeKsjString(std::string_view s)
{
    std::string out;
    out.reserve(s.size() + 8);
    for (const char c : s)
    {
        if (c == '\\' || c == '"')
        {
            out += '\\';
        }
        out += c;
    }
    return out;
}

std::vector<std::string> expandParticleAllomorphs(const std::string& p)
{
    if (p == "을" || p == "를")
    {
        return {"을", "를"};
    }
    if (p == "이" || p == "가")
    {
        return {"이", "가"};
    }
    if (p == "은" || p == "는")
    {
        return {"은", "는"};
    }
    if (p == "로" || p == "으로")
    {
        return {"로", "으로"};
    }
    if (p == "와" || p == "과")
    {
        return {"와", "과"};
    }
    if (p == "으로부터" || p == "로부터")
    {
        return {"으로부터", "로부터"};
    }
    return {p};
}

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

std::string extractQuotedTarget(std::string_view text)
{
    for (const char q : {'"', '\''})
    {
        const size_t open = text.find(q);
        if (open != std::string_view::npos)
        {
            const size_t close = text.find(q, open + 1);
            if (close != std::string_view::npos && close > open + 1)
            {
                return std::string(text.substr(open + 1, close - open - 1));
            }
        }
    }
    return "*";
}

bool containsAny(std::string_view text, const std::vector<std::string_view>& needles)
{
    for (const auto needle : needles)
    {
        if (text.find(needle) != std::string_view::npos)
        {
            return true;
        }
    }
    return false;
}

std::string enforceConstraintsOnKsj(
    const std::string& ksjCode,
    const std::vector<WorkflowConstraint>& activeConstraints)
{
    if (activeConstraints.empty() || ksjCode.empty())
    {
        return ksjCode;
    }
    const auto codeLines = splitLines(ksjCode);
    std::vector<std::string> outLines;
    outLines.reserve(codeLines.size());

    for (const std::string& line : codeLines)
    {
        size_t lead = 0;
        while (lead < line.size() && line[lead] == ' ')
        {
            ++lead;
        }
        const std::string linePad = line.substr(0, lead);

        for (const auto& c : activeConstraints)
        {
            bool violated = false;
            const bool targetMatches = (c.target == "*" || line.find(c.target) != std::string::npos);
            if (c.kind == "deny_file_delete" &&
                line.find("파일_삭제(") != std::string::npos &&
                targetMatches)
            {
                violated = true;
            }
            else if (c.kind == "deny_file_write" &&
                     line.find("파일_쓰기(") != std::string::npos &&
                     targetMatches)
            {
                violated = true;
            }
            else if (c.kind == "deny_network" &&
                     (line.find("HTTP_") != std::string::npos ||
                      line.find("응답_받기(") != std::string::npos ||
                      line.find("JSON_GET(") != std::string::npos ||
                      line.find("JSON_POST(") != std::string::npos ||
                      line.find("JSON_PUT(") != std::string::npos ||
                      line.find("JSON_DELETE(") != std::string::npos ||
                      line.find("REST_GET(") != std::string::npos ||
                      line.find("REST_POST(") != std::string::npos) &&
                     targetMatches)
            {
                violated = true;
            }

            if (violated)
            {
                outLines.push_back(
                    linePad + "던지다 \"제약 위반: " + escapeKsjString(c.rawSentence) + "\"");
                break;
            }
        }
        outLines.push_back(line);
    }
    return joinLines(outLines);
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

bool matchesAmbiguousAttrToken(const std::string& token, const std::string& ambAttr)
{
    if (!InflectionNormalizer::startsWith(token, ambAttr))
    {
        return false;
    }
    const std::string rem = token.substr(ambAttr.size());
    if (rem.empty())
    {
        return true;
    }
    static constexpr std::string_view kParticles[] = {"을", "를", "이", "가", "은", "는"};
    for (const auto p : kParticles)
    {
        if (rem == p)
        {
            return true;
        }
        if (InflectionNormalizer::startsWith(rem, p))
        {
            const std::string afterP = rem.substr(p.size());
            if (!afterP.empty() &&
                !InflectionNormalizer::startsWithHangul(afterP) &&
                !isAsciiWordChar(afterP.front()))
            {
                return true;
            }
        }
    }
    return !InflectionNormalizer::startsWithHangul(rem) && !isAsciiWordChar(rem.front());
}

std::string formatList(const std::vector<std::string>& items)
{
    std::string out = "[";
    for (size_t i = 0; i < items.size(); ++i)
    {
        if (i > 0)
        {
            out += ", ";
        }
        out += "'";
        out += items[i];
        out += "'";
    }
    out += "]";
    return out;
}

std::optional<std::string> renderTemplate(
    const std::string& tmpl,
    const std::map<std::string, std::string>& env,
    std::string& outMissingKey)
{
    std::string out;
    out.reserve(tmpl.size() + 32);
    size_t i = 0;
    while (i < tmpl.size())
    {
        if (tmpl[i] == '{')
        {
            if (i + 1 < tmpl.size() && tmpl[i + 1] == '{')
            {
                out += '{';
                i += 2;
                continue;
            }
            const size_t close = tmpl.find('}', i + 1);
            if (close == std::string::npos)
            {
                out += tmpl[i];
                ++i;
                continue;
            }
            const std::string key = tmpl.substr(i + 1, close - i - 1);
            const auto it = env.find(key);
            if (it == env.end())
            {
                outMissingKey = key;
                return std::nullopt;
            }
            out += it->second;
            i = close + 1;
            continue;
        }
        if (tmpl[i] == '}' && i + 1 < tmpl.size() && tmpl[i + 1] == '}')
        {
            out += '}';
            i += 2;
            continue;
        }
        out += tmpl[i];
        ++i;
    }
    return out;
}

std::string resolveLhsExpression(const std::string& lhs)
{
    const auto words = splitWhitespaceTokens(lhs);
    if (words.size() == 2 && InflectionNormalizer::endsWith(words[0], "의"))
    {
        const std::string owner = stripSuffix(words[0], "의");
        const std::string& attr = words[1];
        if (InflectionNormalizer::isIdentifierToken(owner) &&
            InflectionNormalizer::isIdentifierToken(attr))
        {
            return owner + "[\"" + attr + "\"]";
        }
    }
    return lhs;
}

std::string normalizeRhsValue(const std::string& rhs, const DomainSchema& schema)
{
    if (const auto qty = InflectionNormalizer::parseQuantity(rhs, schema); qty.has_value())
    {
        return qty->number;
    }
    return rhs;
}

CompileResult makeError(
    CompileOutcome outcome,
    std::string message,
    int mdLine = 1,
    int mdColStart = 1,
    int mdColEnd = 1)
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

std::string normalizeWhenStemToCondition(const std::string& stemRaw)
{
    std::string stem = InflectionNormalizer::trim(stemRaw);
    if (stem.empty())
    {
        return stem;
    }

    static const std::vector<std::pair<std::string_view, std::string_view>> kReplacements = {
        {"었을", "었으면"},
        {"았을", "았으면"},
        {"일", "이면"},
        {"할", "하면"},
        {"될", "되면"},
        {"을", "으면"},
        {"인", "이면"},
        {"는", "면"},
        {"은", "으면"},
    };

    const auto spans = whitespaceTokenSpans(stem);
    if (spans.empty())
    {
        return stem;
    }

    const size_t lastStart = spans.back().first;
    const size_t lastEnd = spans.back().second;
    const std::string lastTok = stem.substr(lastStart, lastEnd - lastStart);
    const std::string prefix = stem.substr(0, lastStart);

    // Handle spaced copula like "90 이상 일" -> "90 이상이면"
    if ((lastTok == "일" || lastTok == "인") && spans.size() >= 2)
    {
        return InflectionNormalizer::trim(prefix) + "이면";
    }

    for (const auto& [ending, replacement] : kReplacements)
    {
        if (InflectionNormalizer::endsWith(lastTok, ending) && lastTok.size() > ending.size())
        {
            return prefix + stripSuffix(lastTok, ending) + std::string(replacement);
        }
    }

    // Handle ㄹ-coda adnominal form like "클" -> "크면"
    if (lastTok.size() >= 3)
    {
        size_t i = 0;
        size_t charStart = 0;
        size_t charLen = 0;
        while (i < lastTok.size())
        {
            const size_t len = common::getUTF8CharLength(static_cast<unsigned char>(lastTok[i]));
            if (len == 0 || i + len > lastTok.size())
            {
                charLen = 0;
                break;
            }
            charStart = i;
            charLen = len;
            i += len;
        }
        if (charLen > 0)
        {
            char32_t cp = 0;
            if (common::decodeSingleUTF8Char(lastTok.substr(charStart, charLen), cp))
            {
                if (const auto jamo = InflectionNormalizer::decomposeSyllable(cp);
                    jamo.has_value() && jamo->jong == 8) // Rieul coda
                {
                    HangulJamo noCoda = *jamo;
                    noCoda.jong = 0;
                    return prefix + lastTok.substr(0, charStart) +
                           InflectionNormalizer::composeSyllable(noCoda) + "면";
                }
            }
        }
    }

    return stem;
}

std::string normalizeInvariantToCondition(const std::string& rawBody)
{
    std::string body = InflectionNormalizer::trim(rawBody);
    if (InflectionNormalizer::endsWith(body, " 되어서는") && body.size() > std::string_view(" 되어서는").size())
    {
        std::string left = InflectionNormalizer::trim(stripSuffix(body, " 되어서는"));
        std::string stripped;
        if (stripAnySuffix(left, {"이", "가"}, stripped) && !stripped.empty())
        {
            return stripped + "이면";
        }
        return left;
    }

    static const std::vector<std::pair<std::string_view, std::string_view>> kNorms = {
        {"비어서는", "비었으면"},
        {"이어서는", "이면"},
        {"여서는", "이면"},
        {"되어서는", "되면"},
        {"어서는", "으면"},
        {"아서는", "으면"},
        {"서는", ""},
    };

    for (const auto& [ending, rep] : kNorms)
    {
        if (InflectionNormalizer::endsWith(body, ending) && body.size() > ending.size())
        {
            return stripSuffix(body, ending) + std::string(rep);
        }
    }
    return body;
}

} // namespace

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

nlohmann::json lockEntryToJson(const LockEntry& entry)
{
    return nlohmann::json{
        {"schema_version", entry.schemaVersion},
        {"source_sha256", entry.sourceSha256},
        {"deterministic", entry.deterministic},
        {"trace_workflow", entry.traceWorkflow},
        {"lowered_ksj", entry.loweredKsj},
    };
}

std::optional<LockEntry> lockEntryFromJson(const nlohmann::json& j)
{
    if (!j.is_object())
    {
        return std::nullopt;
    }
    if (!j.contains("schema_version") || !j.at("schema_version").is_string() ||
        !j.contains("source_sha256") || !j.at("source_sha256").is_string() ||
        !j.contains("deterministic") || !j.at("deterministic").is_boolean() ||
        !j.contains("trace_workflow") || !j.at("trace_workflow").is_boolean() ||
        !j.contains("lowered_ksj") || !j.at("lowered_ksj").is_string())
    {
        return std::nullopt;
    }

    const std::string sha = j.at("source_sha256").get<std::string>();
    if (!isLowerHex64(sha))
    {
        return std::nullopt;
    }

    LockEntry entry;
    entry.schemaVersion = j.at("schema_version").get<std::string>();
    entry.sourceSha256 = sha;
    entry.deterministic = j.at("deterministic").get<bool>();
    entry.traceWorkflow = j.at("trace_workflow").get<bool>();
    entry.loweredKsj = j.at("lowered_ksj").get<std::string>();
    return entry;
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

bool KoreanIRCompiler::verifyLock(std::string_view source, const LockEntry& entry)
{
    return sha256Hex(source) == entry.sourceSha256;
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

bool KoreanIRCompiler::looksLikeActionSentence(
    const std::string& text,
    const std::set<std::string>& registeredVerbs) const
{
    const std::string clean = stripTrailingPunctuation(text);
    const auto tokens = InflectionNormalizer::splitEojeols(clean);
    if (tokens.empty())
    {
        return false;
    }
    const std::string& last = tokens.back();
    return InflectionNormalizer::lookupInflection(last, registeredVerbs).has_value() ||
           InflectionNormalizer::endsWith(last, "이다");
}

std::optional<CompileResult> KoreanIRCompiler::checkStructuralAmbiguities(
    const std::string& sentence,
    const DomainSchema& activeSchema,
    const DiscourseContext& discourse) const
{
    const std::string clean = stripTrailingPunctuation(InflectionNormalizer::trim(sentence));

    auto makeAmbiguity = [&](std::string message) -> CompileResult {
        CompileResult res = makeError(CompileOutcome::AMBIGUITY_ERROR, std::move(message));
        res.disambiguation = Disambiguator::analyze(sentence, activeSchema, discourse);
        return res;
    };

    // Rule 1: Flat nested conditional + 아니면 (dangling else)
    const size_t condCount = countSubstring(clean, "이면") + countSubstring(clean, "다면");
    if (condCount >= 2 && clean.find("아니면") != std::string::npos)
    {
        return makeAmbiguity(
            "Dangling '아니면' ambiguity in flat nested conditional. "
            "Use indented numbered sub-lists to disambiguate block scope.");
    }

    const auto words = splitWhitespaceTokens(clean);

    // Rule 2: Adnominal relative clause before possessive NP: <NP>(이|가) <V>(는|은|ㄴ) <NP>의 <NP>
    if (words.size() >= 4)
    {
        for (size_t i = 0; i + 3 < words.size(); ++i)
        {
            std::string subjStem;
            if (!stripAnySuffix(words[i], {"이", "가"}, subjStem) || !endsWithHangulSyllable(subjStem))
            {
                continue;
            }
            std::string adnStem;
            if (!stripAnySuffix(words[i + 1], {"는", "은", "ㄴ"}, adnStem) ||
                !InflectionNormalizer::isAllHangul(adnStem))
            {
                continue;
            }
            if (!InflectionNormalizer::endsWith(words[i + 2], "의"))
            {
                continue;
            }
            const std::string possStem = stripSuffix(words[i + 2], "의");
            if (!InflectionNormalizer::isAllHangul(possStem))
            {
                continue;
            }
            if (InflectionNormalizer::startsWithHangul(words[i + 3]))
            {
                return makeAmbiguity(
                    "Structural attachment ambiguity (adnominal clause + possessive '의'). "
                    "Split into two sentences or group explicitly.");
            }
        }
    }

    // Rule 3: Multi-clause negation scope: <V>고 ... 지 않는다
    for (size_t i = 0; i + 2 < words.size(); ++i)
    {
        if (!InflectionNormalizer::endsWith(words[i], "고"))
        {
            continue;
        }
        const std::string v1Stem = stripSuffix(words[i], "고");
        if (!endsWithHangulSyllable(v1Stem))
        {
            continue;
        }
        for (size_t j = i + 1; j + 1 < words.size(); ++j)
        {
            if (InflectionNormalizer::endsWith(words[j], "지") &&
                InflectionNormalizer::startsWith(words[j + 1], "않는다"))
            {
                return makeAmbiguity(
                    "Negation scope ambiguity across '-고' clause ('A하고 B하지 않는다'). "
                    "Split into separate steps to clarify whether negation scopes over both clauses.");
            }
        }
    }

    // Rule 4: Ambiguous schema attribute: <NP>의 <amb_attr>
    if (words.size() >= 2)
    {
        for (const auto& [ambAttr, candidates] : activeSchema.ambiguousAttrs())
        {
            for (size_t i = 0; i + 1 < words.size(); ++i)
            {
                if (!InflectionNormalizer::endsWith(words[i], "의"))
                {
                    continue;
                }
                const std::string ownerStem = stripSuffix(words[i], "의");
                if (!endsWithHangulSyllable(ownerStem))
                {
                    continue;
                }
                if (matchesAmbiguousAttrToken(words[i + 1], ambAttr))
                {
                    return makeAmbiguity(
                        "Ambiguous attribute '" + ambAttr + "' has multiple schema paths: " +
                        formatList(candidates) + ". Specify one explicitly.");
                }
            }
        }
    }

    return std::nullopt;
}

CompileResult KoreanIRCompiler::parseProcedureHeader(
    const std::string& header,
    DomainSchema& activeSchema,
    DiscourseContext& discourse) const
{
    const auto words = splitWhitespaceTokens(header);
    if (words.size() < 2)
    {
        return makeError(CompileOutcome::COMPILE_ERROR, "Unsupported procedure header: " + header);
    }

    auto extractVerbStem = [](const std::string& tok, std::string& outStem) -> bool {
        if (InflectionNormalizer::endsWith(tok, "으려면:") &&
            tok.size() > std::string_view("으려면:").size())
        {
            outStem = stripSuffix(tok, "으려면:");
            return InflectionNormalizer::isAllHangul(outStem);
        }
        if (InflectionNormalizer::endsWith(tok, "려면:") &&
            tok.size() > std::string_view("려면:").size())
        {
            outStem = stripSuffix(tok, "려면:");
            return InflectionNormalizer::isAllHangul(outStem);
        }
        return false;
    };

    // Case A (Legacy 3-token possessive-object header): "<param>의 <obj>(을|를) <verbStem>(으)?려면:"
    if (words.size() == 3 && InflectionNormalizer::endsWith(words[0], "의"))
    {
        const std::string param = stripSuffix(words[0], "의");
        std::string obj;
        std::string verbStem;
        if (InflectionNormalizer::isIdentifierToken(param) &&
            stripAnySuffix(words[1], {"을", "를"}, obj) &&
            InflectionNormalizer::isIdentifierToken(obj) &&
            extractVerbStem(words[2], verbStem))
        {
            const std::string fnName = obj + "_" + verbStem + "기";
            const std::string verbLemma = verbStem + "다";

            bool alreadyExists = false;
            for (const auto& existing : activeSchema.frames())
            {
                if (existing.verb == verbLemma && existing.objectHead == obj)
                {
                    alreadyExists = true;
                    break;
                }
            }

            if (!alreadyExists)
            {
                CompoundFrame frame;
                frame.id = "user_" + fnName;
                frame.verb = verbLemma;
                frame.objectHead = obj;
                frame.kind = "call";
                frame.callTemplate = fnName + "({source})";
                frame.requiredSlots = {"source", "object"};
                frame.slots = {
                    {"source", {"의"}},
                    {"object", {"을", "를"}},
                };
                frame.privileged = false;
                activeSchema.registerFrame(std::move(frame));
            }

            discourse.definedProcedures.insert(fnName);
            discourse.definedIdentifiers.insert(param);
            discourse.topic = param;

            CompileResult res;
            res.outcome = CompileOutcome::COMPILED;
            res.ksjCode = "함수 " + fnName + "(" + param + ") {";
            return res;
        }
    }

    // Case B (General multi-slot case-marked procedure header):
    // "<arg1><p1> [<arg2><p2> ...] <verbStem>(으)?려면:"
    std::string verbStem;
    if (!extractVerbStem(words.back(), verbStem))
    {
        return makeError(CompileOutcome::COMPILE_ERROR, "Unsupported procedure header: " + header);
    }

    std::vector<std::string> params;
    std::vector<std::pair<std::string, std::vector<std::string>>> slots;
    std::set<std::string> seenParams;
    params.reserve(words.size() - 1);
    slots.reserve(words.size() - 1);

    for (size_t i = 0; i + 1 < words.size(); ++i)
    {
        const SplitParticle sp = InflectionNormalizer::stripParticle(words[i]);
        if (sp.particle.empty() || !InflectionNormalizer::isIdentifierToken(sp.base))
        {
            return makeError(CompileOutcome::COMPILE_ERROR, "Unsupported procedure header: " + header);
        }
        if (!seenParams.insert(sp.base).second)
        {
            return makeError(
                CompileOutcome::COMPILE_ERROR,
                "Duplicate parameter '" + sp.base + "' in procedure header: " + header);
        }
        params.push_back(sp.base);
        slots.emplace_back(sp.base, expandParticleAllomorphs(sp.particle));
    }

    const std::string verbLemma = verbStem + "다";
    const std::string fnName = verbStem + "기";

    std::string paramList;
    std::string callArgs;
    for (size_t i = 0; i < params.size(); ++i)
    {
        if (i > 0)
        {
            paramList += ", ";
            callArgs += ", ";
        }
        paramList += params[i];
        callArgs += "{" + params[i] + "}";
    }

    CompoundFrame frame;
    frame.id = "user_" + fnName;
    frame.verb = verbLemma;
    frame.objectHead = "*";
    frame.kind = "call";
    frame.callTemplate = fnName + "(" + callArgs + ")";
    frame.requiredSlots = params;
    frame.slots = std::move(slots);
    frame.privileged = false;
    activeSchema.registerFrame(std::move(frame));

    discourse.definedProcedures.insert(fnName);
    for (const auto& p : params)
    {
        discourse.definedIdentifiers.insert(p);
    }
    discourse.topic = params.front();

    CompileResult res;
    res.outcome = CompileOutcome::COMPILED;
    res.ksjCode = "함수 " + fnName + "(" + paramList + ") {";
    return res;
}

CompileResult KoreanIRCompiler::compileSentence(
    const std::string& text,
    const DomainSchema& activeSchema,
    DiscourseContext& discourse,
    const std::string& pad,
    int mdLine) const
{
    auto finalizeSentError = [&](CompileResult res) -> CompileResult {
        if (res.diagnostics.empty() && !res.errors.empty())
        {
            res.diagnostics.push_back(DiagnosticEntry{
                mdLine,
                1,
                std::max(1, static_cast<int>(text.size())),
                "error",
                outcomeToString(res.outcome),
                res.errors.front(),
            });
        }
        else
        {
            for (auto& d : res.diagnostics)
            {
                d.mdLine = mdLine;
            }
        }
        if (res.outcome == CompileOutcome::AMBIGUITY_ERROR && !res.disambiguation.has_value())
        {
            res.disambiguation = Disambiguator::analyze(text, activeSchema, discourse);
        }
        return res;
    };

    if (auto amb = checkStructuralAmbiguities(text, activeSchema, discourse); amb.has_value())
    {
        return finalizeSentError(std::move(*amb));
    }

    const std::string trimmedText = InflectionNormalizer::trim(text);
    const bool isQuestion = !trimmedText.empty() && trimmedText.back() == '?';
    const std::string clean = stripTrailingPunctuation(trimmedText);
    const std::set<std::string> activeVerbs = activeSchema.registeredVerbs();

    // 1. Qualitative Layer 3 escape: "<clause> 판단한다"
    if (InflectionNormalizer::endsWith(clean, "판단한다"))
    {
        const std::string promptBody = InflectionNormalizer::trim(stripSuffix(clean, "판단한다"));
        CompileResult res;
        res.outcome = CompileOutcome::QUALITATIVE_EFFECT;
        res.ksjCode = pad + "_직전결과 = 판단한다(\"" + escapeKsjString(promptBody) + "\")";
        return res;
    }

    const auto spans = whitespaceTokenSpans(clean);
    const auto words = splitWhitespaceTokens(clean);

    // 2. Possession state frame: "<owner>(은|는|이|가) <item>(을|를) <N><unit> 가지고 있다"
    if (words.size() == 5 && words[3] == "가지고" && words[4] == "있다")
    {
        std::string owner;
        std::string item;
        const auto qty = InflectionNormalizer::splitNumberUnit(words[2]);
        if (stripAnySuffix(words[0], {"은", "는", "이", "가"}, owner) &&
            InflectionNormalizer::isIdentifierToken(owner) &&
            stripAnySuffix(words[1], {"을", "를"}, item) &&
            InflectionNormalizer::isIdentifierToken(item) &&
            qty.has_value())
        {
            discourse.topic = owner;
            discourse.definedIdentifiers.insert(owner + "_" + item);
            CompileResult res;
            res.outcome = CompileOutcome::COMPILED;
            res.ksjCode = pad + owner + "_" + item + " = " + qty->number + "  # 단위: " + qty->unit;
            return res;
        }
    }

    // 3. Until loop: "<cond> 될 때까지 <body>"
    {
        std::string condRaw;
        std::string bodyRaw;
        if (splitOnTokenSequence(clean, {"될", "때까지"}, condRaw, bodyRaw))
        {
            std::string condKsj;
            if (auto condErr = parseConditionClause(condRaw, activeSchema, discourse, condKsj);
                condErr.has_value())
            {
                return finalizeSentError(*condErr);
            }
            const std::string bodyClean = stripTrailingPunctuation(InflectionNormalizer::trim(bodyRaw));
            CompileResult bodyRes = compileSentence(bodyClean, activeSchema, discourse, pad + "    ", mdLine);
            if (bodyRes.outcome != CompileOutcome::COMPILED)
            {
                return finalizeSentError(std::move(bodyRes));
            }
            CompileResult res;
            res.outcome = CompileOutcome::COMPILED;
            res.ksjCode = pad + "동안 (!(" + condKsj + ")) {\n" + bodyRes.ksjCode + "\n" + pad + "}";
            res.constraints = std::move(bodyRes.constraints);
            return res;
        }
    }

    // 4. While loop: "<cond> 동안 <body>"
    {
        std::string condRaw;
        std::string bodyRaw;
        if (splitOnTokenSequence(clean, {"동안"}, condRaw, bodyRaw))
        {
            if (InflectionNormalizer::endsWith(condRaw, "인") && condRaw.size() > std::string_view("인").size())
            {
                condRaw = stripSuffix(condRaw, "인");
            }
            std::string condKsj;
            if (auto condErr = parseConditionClause(condRaw, activeSchema, discourse, condKsj);
                condErr.has_value())
            {
                return finalizeSentError(*condErr);
            }
            const std::string bodyClean = stripTrailingPunctuation(InflectionNormalizer::trim(bodyRaw));
            CompileResult bodyRes = compileSentence(bodyClean, activeSchema, discourse, pad + "    ", mdLine);
            if (bodyRes.outcome != CompileOutcome::COMPILED)
            {
                return finalizeSentError(std::move(bodyRes));
            }
            CompileResult res;
            res.outcome = CompileOutcome::COMPILED;
            res.ksjCode = pad + "동안 (" + condKsj + ") {\n" + bodyRes.ksjCode + "\n" + pad + "}";
            res.constraints = std::move(bodyRes.constraints);
            return res;
        }
    }

    // 5a. Simultaneous range loop: "<var>(을|를|이|가) <start>부터 <end>까지 <verb_면서> <body>"
    if (spans.size() >= 5)
    {
        std::string var;
        if (stripAnySuffix(words[0], {"을", "를", "이", "가"}, var) &&
            InflectionNormalizer::isIdentifierToken(var) &&
            InflectionNormalizer::endsWith(words[1], "부터") &&
            words[1].size() > std::string_view("부터").size() &&
            InflectionNormalizer::endsWith(words[2], "까지") &&
            words[2].size() > std::string_view("까지").size())
        {
            const auto simInfl = InflectionNormalizer::lookupInflection(words[3], activeVerbs);
            if (simInfl.has_value() && simInfl->link == ClauseLink::SIMULTANEOUS)
            {
                const std::string startExpr = stripSuffix(words[1], "부터");
                const std::string endExpr = stripSuffix(words[2], "까지");
                const std::string bodyClean = stripTrailingPunctuation(
                    InflectionNormalizer::trim(std::string_view(clean).substr(spans[4].first)));
                discourse.definedIdentifiers.insert(var);
                CompileResult bodyRes =
                    compileSentence(bodyClean, activeSchema, discourse, pad + "    ", mdLine);
                if (bodyRes.outcome != CompileOutcome::COMPILED)
                {
                    return finalizeSentError(std::move(bodyRes));
                }
                CompileResult res;
                res.outcome = CompileOutcome::COMPILED;
                res.ksjCode = pad + var + "가 " + startExpr + "부터 " + endExpr + "까지 {\n" +
                              bodyRes.ksjCode + "\n" + pad + "}";
                res.constraints = std::move(bodyRes.constraints);
                return res;
            }
        }
    }

    // 5b. Range loop: "<var>(이|가) <start>부터 <end>까지 <body>"
    if (spans.size() >= 4)
    {
        std::string var;
        if (stripAnySuffix(words[0], {"이", "가"}, var) &&
            InflectionNormalizer::isIdentifierToken(var) &&
            InflectionNormalizer::endsWith(words[1], "부터") &&
            words[1].size() > std::string_view("부터").size() &&
            InflectionNormalizer::endsWith(words[2], "까지") &&
            words[2].size() > std::string_view("까지").size())
        {
            const std::string startExpr = stripSuffix(words[1], "부터");
            const std::string endExpr = stripSuffix(words[2], "까지");
            const std::string bodyClean = stripTrailingPunctuation(
                InflectionNormalizer::trim(std::string_view(clean).substr(spans[3].first)));
            discourse.definedIdentifiers.insert(var);
            CompileResult bodyRes = compileSentence(bodyClean, activeSchema, discourse, pad + "    ", mdLine);
            if (bodyRes.outcome != CompileOutcome::COMPILED)
            {
                return finalizeSentError(std::move(bodyRes));
            }
            CompileResult res;
            res.outcome = CompileOutcome::COMPILED;
            res.ksjCode = pad + var + "가 " + startExpr + "부터 " + endExpr + "까지 {\n" +
                          bodyRes.ksjCode + "\n" + pad + "}";
            res.constraints = std::move(bodyRes.constraints);
            return res;
        }
    }

    // 6. For-each loop: "<entity>마다 <body>"
    if (spans.size() >= 2 &&
        InflectionNormalizer::endsWith(words[0], "마다") &&
        words[0].size() > std::string_view("마다").size())
    {
        const std::string elem = stripSuffix(words[0], "마다");
        if (InflectionNormalizer::isIdentifierToken(elem))
        {
            const std::string coll = elem + "들";
            const std::string bodyClean = stripTrailingPunctuation(
                InflectionNormalizer::trim(std::string_view(clean).substr(spans[1].first)));
            const auto prevLoop = discourse.loopEntity;
            discourse.loopEntity = elem;
            discourse.definedIdentifiers.insert(elem);
            CompileResult bodyRes = compileSentence(bodyClean, activeSchema, discourse, pad + "    ", mdLine);
            discourse.loopEntity = prevLoop;
            if (bodyRes.outcome != CompileOutcome::COMPILED)
            {
                return finalizeSentError(std::move(bodyRes));
            }
            const std::string ro = InflectionNormalizer::selectRoEuro(elem);
            CompileResult res;
            res.outcome = CompileOutcome::COMPILED;
            res.ksjCode = pad + coll + " 각각에 대해 " + elem + ro + " {\n" +
                          bodyRes.ksjCode + "\n" + pad + "}";
            res.constraints = std::move(bodyRes.constraints);
            return res;
        }
    }

    // 7. Constraint / prohibition sentences ("~하지 않는다", "~해서는 안 된다", "~면 안 된다")
    // (checkStructuralAmbiguities already ran at step 1 so multi-clause E02 still fails fast.)
    {
        std::string anDoendaStem;
        const bool endsWithAnDoenda =
            stripAnySuffix(clean, {"안 된다", "안된다"}, anDoendaStem);
        const bool endsWithNegation =
            InflectionNormalizer::endsWith(clean, "지 않는다") ||
            InflectionNormalizer::endsWith(clean, "지 말라") ||
            InflectionNormalizer::endsWith(clean, "지 마라");

        if (endsWithNegation || endsWithAnDoenda)
        {
            const bool isDeleteProhibition = containsAny(clean, {"삭제"});
            const bool isWriteProhibition = containsAny(clean, {"저장", "쓰지", "쓰면", "써서는", "수정"});
            const bool isNetworkProhibition = containsAny(clean, {"네트워크", "HTTP", "외부"});
            const bool hasActionProhibition =
                isDeleteProhibition || isWriteProhibition || isNetworkProhibition;

            if (!hasActionProhibition && endsWithAnDoenda)
            {
                const std::string normCond = normalizeInvariantToCondition(anDoendaStem);
                std::string condKsj;
                if (auto condErr = parseConditionClause(normCond, activeSchema, discourse, condKsj);
                    !condErr.has_value())
                {
                    CompileResult res;
                    res.outcome = CompileOutcome::COMPILED;
                    res.ksjCode = pad + "만약 (" + condKsj + ") {\n" +
                                  pad + "    던지다 \"제약 위반: " + escapeKsjString(clean) + "\"\n" +
                                  pad + "}";
                    res.constraints.push_back(
                        WorkflowConstraint{"runtime_invariant", "", "", clean, mdLine});
                    return res;
                }
            }

            std::string kind = "deny_action";
            std::string verb;
            if (isDeleteProhibition)
            {
                kind = "deny_file_delete";
                verb = "삭제하다";
            }
            else if (isWriteProhibition)
            {
                kind = "deny_file_write";
                verb = "저장하다";
            }
            else if (isNetworkProhibition)
            {
                kind = "deny_network";
                verb = "요청하다";
            }

            const std::string target = extractQuotedTarget(clean);
            CompileResult res;
            res.outcome = CompileOutcome::COMPILED;
            res.ksjCode = pad + "# 제약: " + clean;
            res.constraints.push_back(WorkflowConstraint{kind, target, verb, clean, mdLine});
            return res;
        }
    }

    // 8. Interrogative predicate & comparison queries ("...? / ...인가 / ...인가요 / ...이니 / ...입니까")
    {
        static const std::vector<std::string_view> kInterrogCopulas = {
            "인가요", "입니까", "인가", "이니"
        };
        if (!words.empty())
        {
            std::string predOrCompStem;
            const bool hasCopula = stripAnySuffix(words.back(), kInterrogCopulas, predOrCompStem);
            if ((isQuestion || hasCopula) && hasCopula && !predOrCompStem.empty())
            {
                // 8a-0. 1-word shorthand predicate query: "<Pred>(인가|...)" using loopEntity or topic
                if (words.size() == 1 && discourse.definedPredicates.count(predOrCompStem) > 0)
                {
                    const std::optional<std::string> subj = discourse.loopEntity.has_value()
                        ? discourse.loopEntity
                        : discourse.topic;
                    if (subj.has_value())
                    {
                        discourse.lastResult = "_직전결과";
                        CompileResult res;
                        res.outcome = CompileOutcome::COMPILED;
                        res.ksjCode = pad + "_직전결과 = " + predOrCompStem + "이다(" + *subj + ")";
                        return res;
                    }
                }
                // 8a. Defined predicate query: "<subj>(이|가|은|는) <Pred>(인가|...)"
                if (words.size() == 2 && discourse.definedPredicates.count(predOrCompStem) > 0)
                {
                    std::string subj;
                    if (stripAnySuffix(words[0], {"이", "가", "은", "는"}, subj) &&
                        InflectionNormalizer::isIdentifierToken(subj))
                    {
                        discourse.lastResult = "_직전결과";
                        CompileResult res;
                        res.outcome = CompileOutcome::COMPILED;
                        res.ksjCode = pad + "_직전결과 = " + predOrCompStem + "이다(" + subj + ")";
                        return res;
                    }
                }
                // 8b. Possessive defined predicate query: "<owner>의 <attr>(이|가|은|는) <Pred>(인가|...)"
                if (words.size() == 3 &&
                    InflectionNormalizer::endsWith(words[0], "의") &&
                    discourse.definedPredicates.count(predOrCompStem) > 0)
                {
                    const std::string owner = stripSuffix(words[0], "의");
                    std::string attr;
                    if (InflectionNormalizer::isIdentifierToken(owner) &&
                        stripAnySuffix(words[1], {"이", "가", "은", "는"}, attr) &&
                        InflectionNormalizer::isIdentifierToken(attr))
                    {
                        const bool useDictSyntax =
                            discourse.definedIdentifiers.count(owner) > 0 ||
                            discourse.definedIdentifiers.count(owner + "[\"" + attr + "\"]") > 0;
                        const std::string resolvedSubj = useDictSyntax
                            ? (owner + "[\"" + attr + "\"]")
                            : (owner + "_" + attr);
                        discourse.lastResult = "_직전결과";
                        CompileResult res;
                        res.outcome = CompileOutcome::COMPILED;
                        res.ksjCode = pad + "_직전결과 = " + predOrCompStem + "이다(" +
                                      resolvedSubj + ")";
                        return res;
                    }
                }
                // 8c. Comparison query: "<subj>(이|가|은|는) <N>[<unit>] <comp>(인가|...)"
                if (const auto op = InflectionNormalizer::comparisonOp(predOrCompStem); op.has_value())
                {
                    auto parseNum = [](const std::string& tok) -> std::optional<std::string> {
                        if (isSignedNumberToken(tok))
                        {
                            return tok;
                        }
                        if (const auto qty = InflectionNormalizer::splitNumberUnit(tok); qty.has_value())
                        {
                            return qty->number;
                        }
                        return std::nullopt;
                    };

                    if (words.size() == 3)
                    {
                        std::string subj;
                        const auto num = parseNum(words[1]);
                        if (stripAnySuffix(words[0], {"이", "가", "은", "는"}, subj) &&
                            InflectionNormalizer::isIdentifierToken(subj) &&
                            num.has_value())
                        {
                            discourse.lastResult = "_직전결과";
                            CompileResult res;
                            res.outcome = CompileOutcome::COMPILED;
                            res.ksjCode = pad + "_직전결과 = (" + subj + " " + *op + " " + *num + ")";
                            return res;
                        }
                    }
                    else if (words.size() == 4 && InflectionNormalizer::endsWith(words[0], "의"))
                    {
                        const std::string owner = stripSuffix(words[0], "의");
                        std::string attr;
                        const auto num = parseNum(words[2]);
                        if (InflectionNormalizer::isIdentifierToken(owner) &&
                            stripAnySuffix(words[1], {"이", "가", "은", "는"}, attr) &&
                            InflectionNormalizer::isIdentifierToken(attr) &&
                            num.has_value())
                        {
                            const bool useDictSyntax =
                                discourse.definedIdentifiers.count(owner) > 0 ||
                                discourse.definedIdentifiers.count(owner + "[\"" + attr + "\"]") > 0;
                            const std::string resolvedSubj = useDictSyntax
                                ? (owner + "[\"" + attr + "\"]")
                                : (owner + "_" + attr);
                            discourse.lastResult = "_직전결과";
                            CompileResult res;
                            res.outcome = CompileOutcome::COMPILED;
                            res.ksjCode = pad + "_직전결과 = (" + resolvedSubj + " " +
                                          *op + " " + *num + ")";
                            return res;
                        }
                    }
                }
            }
        }
    }

    // 9. Inline conditional: split at FIRST token ending in (이라면|다면|이면|으면),?
    if (spans.size() >= 2)
    {
        static const std::vector<std::string_view> kCondEndings = {"이라면", "다면", "이면", "으면"};
        for (size_t i = 0; i + 1 < spans.size(); ++i)
        {
            const std::string& tok = words[i];
            const bool hasTrailingComma = !tok.empty() && tok.back() == ',';
            const std::string_view tokView = hasTrailingComma
                ? std::string_view(tok).substr(0, tok.size() - 1)
                : std::string_view(tok);

            bool matchedEnding = false;
            for (const auto ending : kCondEndings)
            {
                if (InflectionNormalizer::endsWith(tokView, ending))
                {
                    if (i > 0 || tokView.size() > ending.size())
                    {
                        matchedEnding = true;
                        break;
                    }
                }
            }

            if (matchedEnding)
            {
                size_t condEnd = spans[i].second;
                if (hasTrailingComma && condEnd > 0)
                {
                    --condEnd;
                }
                const std::string condRaw =
                    InflectionNormalizer::trim(std::string_view(clean).substr(0, condEnd));
                const std::string consRaw =
                    InflectionNormalizer::trim(std::string_view(clean).substr(spans[i + 1].first));

                std::string condKsj;
                if (auto condErr = parseConditionClause(condRaw, activeSchema, discourse, condKsj);
                    condErr.has_value())
                {
                    return finalizeSentError(*condErr);
                }

                const std::string consClean = stripTrailingPunctuation(consRaw);

                // Phase 2 P2-1: Declarative predicate shorthand definition:
                // "<param>(이|가) <cond>이면 <PredName>이다" (single bare identifier ending in 이다)
                const auto consWords = splitWhitespaceTokens(consClean);
                if (consWords.size() == 1 &&
                    InflectionNormalizer::endsWith(consWords[0], "이다") &&
                    consWords[0].size() > std::string_view("이다").size())
                {
                    const std::string predStem = stripSuffix(consWords[0], "이다");
                    const auto condWords = splitWhitespaceTokens(condRaw);
                    std::string paramName;
                    if (!condWords.empty() &&
                        InflectionNormalizer::isIdentifierToken(predStem) &&
                        stripAnySuffix(condWords[0], {"이", "가", "은", "는"}, paramName) &&
                        InflectionNormalizer::isIdentifierToken(paramName))
                    {
                        discourse.definedPredicates.insert(predStem);
                        discourse.definedIdentifiers.insert(predStem + "이다");
                        CompileResult res;
                        res.outcome = CompileOutcome::COMPILED;
                        res.ksjCode = pad + predStem + "이다 = 함수(" + paramName + ") { 반환 " + condKsj + " }";
                        return res;
                    }
                }

                // Conditional declarative assignment: "<cond>이면 <lhs>(은|는) <rhs>이다"
                CompileResult consRes;
                bool handledCondAssign = false;
                if (consWords.size() >= 2 && InflectionNormalizer::endsWith(consClean, "이다"))
                {
                    const auto consSpans = whitespaceTokenSpans(consClean);
                    for (size_t ci = 0; ci + 1 < consSpans.size(); ++ci)
                    {
                        size_t pLen = 0;
                        if (InflectionNormalizer::endsWith(consWords[ci], "은") &&
                            (ci > 0 || consWords[ci].size() > std::string_view("은").size()))
                        {
                            pLen = std::string_view("은").size();
                        }
                        else if (InflectionNormalizer::endsWith(consWords[ci], "는") &&
                                 (ci > 0 || consWords[ci].size() > std::string_view("는").size()))
                        {
                            pLen = std::string_view("는").size();
                        }
                        if (pLen > 0)
                        {
                            const std::string lhsRaw = InflectionNormalizer::trim(
                                std::string_view(consClean).substr(0, consSpans[ci].second - pLen));
                            const std::string rhsFull = InflectionNormalizer::trim(
                                std::string_view(consClean).substr(consSpans[ci + 1].first));
                            if (!lhsRaw.empty() &&
                                InflectionNormalizer::endsWith(rhsFull, "이다") &&
                                rhsFull.size() > std::string_view("이다").size())
                            {
                                const std::string rhsRaw = InflectionNormalizer::trim(stripSuffix(rhsFull, "이다"));
                                if (!rhsRaw.empty())
                                {
                                    const std::string lhs = resolveLhsExpression(lhsRaw);
                                    const std::string rhs = normalizeRhsValue(rhsRaw, activeSchema);
                                    discourse.definedIdentifiers.insert(lhs);
                                    consRes.outcome = CompileOutcome::COMPILED;
                                    consRes.ksjCode = pad + "    " + lhs + " = " + rhs;
                                    handledCondAssign = true;
                                    break;
                                }
                            }
                        }
                    }
                }

                if (!handledCondAssign)
                {
                    consRes = compileClauseChain(consClean, activeSchema, discourse, pad + "    ");
                }
                if (consRes.outcome != CompileOutcome::COMPILED)
                {
                    return finalizeSentError(std::move(consRes));
                }

                CompileResult res;
                res.outcome = CompileOutcome::COMPILED;
                res.constraints = std::move(consRes.constraints);
                if (traceWorkflow_)
                {
                    const std::string traceMsg = "조건 미충족: " + condRaw;
                    res.ksjCode = pad + "만약 (" + condKsj + ") {\n" +
                                  consRes.ksjCode + "\n" +
                                  pad + "} 아니면 {\n" +
                                  pad + "    출력(\"경고\", \"" + escapeKsjString(traceMsg) + "\")\n" +
                                  pad + "}";
                }
                else
                {
                    res.ksjCode = pad + "만약 (" + condKsj + ") {\n" +
                                  consRes.ksjCode + "\n" +
                                  pad + "}";
                }
                return res;
            }
        }
    }

    // 10. Declarative assignment: "<lhs>(은|는) <rhs>이다"
    if (spans.size() >= 2 && InflectionNormalizer::endsWith(clean, "이다"))
    {
        for (size_t i = 0; i + 1 < spans.size(); ++i)
        {
            size_t particleLen = 0;
            if (InflectionNormalizer::endsWith(words[i], "은") &&
                (i > 0 || words[i].size() > std::string_view("은").size()))
            {
                particleLen = std::string_view("은").size();
            }
            else if (InflectionNormalizer::endsWith(words[i], "는") &&
                     (i > 0 || words[i].size() > std::string_view("는").size()))
            {
                particleLen = std::string_view("는").size();
            }

            if (particleLen > 0)
            {
                const std::string lhsRaw = InflectionNormalizer::trim(
                    std::string_view(clean).substr(0, spans[i].second - particleLen));
                const std::string rhsFull = InflectionNormalizer::trim(
                    std::string_view(clean).substr(spans[i + 1].first));
                if (!lhsRaw.empty() &&
                    InflectionNormalizer::endsWith(rhsFull, "이다") &&
                    rhsFull.size() > std::string_view("이다").size())
                {
                    const std::string rhsRaw = InflectionNormalizer::trim(stripSuffix(rhsFull, "이다"));
                    if (!rhsRaw.empty())
                    {
                        const std::string lhs = resolveLhsExpression(lhsRaw);
                        const std::string rhs = normalizeRhsValue(rhsRaw, activeSchema);
                        const std::string_view ui = "의";
                        const size_t lastUi = lhsRaw.rfind(ui);
                        if (lastUi != std::string::npos)
                        {
                            discourse.topic = InflectionNormalizer::trim(
                                std::string_view(lhsRaw).substr(lastUi + ui.size()));
                        }
                        else
                        {
                            discourse.topic = lhsRaw;
                        }
                        discourse.definedIdentifiers.insert(lhs);
                        CompileResult res;
                        res.outcome = CompileOutcome::COMPILED;
                        res.ksjCode = pad + lhs + " = " + rhs;
                        return res;
                    }
                }
            }
        }
    }

    // 11. Single- or multi-clause verbal chain
    CompileResult chainRes = compileClauseChain(clean, activeSchema, discourse, pad);
    if (chainRes.outcome != CompileOutcome::COMPILED &&
        chainRes.outcome != CompileOutcome::QUALITATIVE_EFFECT)
    {
        return finalizeSentError(std::move(chainRes));
    }
    return chainRes;
}

std::optional<CompileResult> KoreanIRCompiler::parseConditionClause(
    const std::string& condRaw,
    const DomainSchema& activeSchema,
    DiscourseContext& discourse,
    std::string& outExpr) const
{
    const std::string c = InflectionNormalizer::trim(condRaw);
    const auto words = splitWhitespaceTokens(c);
    const std::set<std::string> activeVerbs = activeSchema.registeredVerbs();

    auto parseAtomic = [&](const std::vector<std::string>& atomWords,
                           std::string& atomOut) -> std::optional<CompileResult> {
        // Case 1: Domain exam/threshold receive frame:
        // "<agent>(이|가|은|는) <domain>에서 <N><unit> <comp>(을|를)? (받는다면|받으면|받)"
        if (atomWords.size() == 5 &&
            (atomWords[4] == "받는다면" || atomWords[4] == "받으면" || atomWords[4] == "받"))
        {
            std::string agent;
            std::string domain;
            const auto qty = InflectionNormalizer::splitNumberUnit(atomWords[2]);

            std::string compWord = atomWords[3];
            std::string strippedComp;
            if (stripAnySuffix(atomWords[3], {"을", "를"}, strippedComp))
            {
                compWord = strippedComp;
            }
            const auto compOp = InflectionNormalizer::comparisonOp(compWord);

            if (stripAnySuffix(atomWords[0], {"이", "가", "은", "는"}, agent) &&
                InflectionNormalizer::isIdentifierToken(agent) &&
                InflectionNormalizer::endsWith(atomWords[1], "에서") &&
                atomWords[1].size() > std::string_view("에서").size() &&
                qty.has_value() &&
                compOp.has_value())
            {
                domain = stripSuffix(atomWords[1], "에서");
                if (InflectionNormalizer::isIdentifierToken(domain))
                {
                    const auto attr = activeSchema.resolveUnitAttr(qty->unit);
                    if (!attr.has_value())
                    {
                        return makeError(
                            CompileOutcome::COMPILE_ERROR,
                            "Unknown unit '" + qty->unit + "' in condition.");
                    }
                    const auto path = activeSchema.resolveSchemaPath(agent, domain, *attr);
                    if (!path.has_value())
                    {
                        return makeError(
                            CompileOutcome::COMPILE_ERROR,
                            "No schema path for (" + agent + ", " + domain + ", " + *attr + ").");
                    }
                    atomOut = *path + " " + *compOp + " " + qty->number;
                    return std::nullopt;
                }
            }
        }

        // Case 2: Simple comparison: "<subj>(이|가|은|는) <num>[<unit>] <comp>(이면|라면|이|가|인)?"
        if (atomWords.size() == 3)
        {
            std::string subj;
            if (stripAnySuffix(atomWords[0], {"이", "가", "은", "는"}, subj) &&
                InflectionNormalizer::isIdentifierToken(subj))
            {
                std::optional<std::string> num;
                if (isSignedNumberToken(atomWords[1]))
                {
                    num = atomWords[1];
                }
                else if (const auto qty = InflectionNormalizer::splitNumberUnit(atomWords[1]); qty.has_value())
                {
                    num = qty->number;
                }

                if (num.has_value())
                {
                    std::string compWord = atomWords[2];
                    std::string strippedComp;
                    if (stripAnySuffix(atomWords[2], {"이면", "라면", "이", "가", "인"}, strippedComp))
                    {
                        compWord = strippedComp;
                    }
                    if (const auto compOp = InflectionNormalizer::comparisonOp(compWord); compOp.has_value())
                    {
                        atomOut = subj + " " + *compOp + " " + *num;
                        return std::nullopt;
                    }
                }
            }
        }

        // Case 2b: Possessive comparison: "<owner>의 <attr>(이|가|은|는) <num>[<unit>] <comp>(이면|라면|이|가|인)?"
        if (atomWords.size() == 4 && InflectionNormalizer::endsWith(atomWords[0], "의"))
        {
            const std::string owner = stripSuffix(atomWords[0], "의");
            std::string attr;
            if (InflectionNormalizer::isIdentifierToken(owner) &&
                stripAnySuffix(atomWords[1], {"이", "가", "은", "는"}, attr) &&
                InflectionNormalizer::isIdentifierToken(attr))
            {
                std::optional<std::string> num;
                if (isSignedNumberToken(atomWords[2]))
                {
                    num = atomWords[2];
                }
                else if (const auto qty = InflectionNormalizer::splitNumberUnit(atomWords[2]); qty.has_value())
                {
                    num = qty->number;
                }
                if (num.has_value())
                {
                    std::string compWord = atomWords[3];
                    std::string strippedComp;
                    if (stripAnySuffix(atomWords[3], {"이면", "라면", "이", "가", "인"}, strippedComp))
                    {
                        compWord = strippedComp;
                    }
                    if (const auto compOp = InflectionNormalizer::comparisonOp(compWord); compOp.has_value())
                    {
                        atomOut = owner + "[\"" + attr + "\"] " + *compOp + " " + *num;
                        return std::nullopt;
                    }
                }
            }
        }

        // Case 3: Predicate verb condition (e.g., "목록이 비었으면", "목록이 비었", or registered predicate verb)
        if (atomWords.size() >= 2)
        {
            const std::string& lastTok = atomWords.back();
            const auto infl = InflectionNormalizer::lookupInflection(lastTok, activeVerbs);
            if ((infl.has_value() && infl->lemma == "비다") || lastTok == "비었")
            {
                const auto split = InflectionNormalizer::stripParticle(atomWords.front());
                atomOut = "길이(" + split.base + ") == 0";
                return std::nullopt;
            }
            if (infl.has_value() && !activeSchema.isPrivilegedVerb(infl->lemma))
            {
                std::vector<std::string> argToks(atomWords.begin(), atomWords.end() - 1);
                DiscourseContext tmpDiscourse = discourse;
                CompileResult verbRes = lowerSingleClause(
                    argToks,
                    infl->lemma,
                    ClauseLink::FINAL,
                    std::nullopt,
                    activeSchema,
                    tmpDiscourse,
                    "");
                if (verbRes.outcome == CompileOutcome::COMPILED &&
                    verbRes.ksjCode.find('\n') == std::string::npos)
                {
                    std::string expr = verbRes.ksjCode;
                    static constexpr std::string_view kResPrefix = "_직전결과 = ";
                    if (InflectionNormalizer::startsWith(expr, kResPrefix))
                    {
                        expr = expr.substr(kResPrefix.size());
                    }
                    atomOut = std::move(expr);
                    return std::nullopt;
                }
            }
        }

        // Case 4: Defined predicate shorthand reuse ("합격이면", "점수가 합격이면", "철수의 점수가 합격이면")
        {
            auto stripPredEnding = [](const std::string& tok) -> std::string {
                std::string stem;
                if (stripAnySuffix(tok, {"이면", "라면", "이", "가", "인"}, stem) && !stem.empty())
                {
                    return stem;
                }
                return tok;
            };

            if (atomWords.size() == 1)
            {
                const std::string predCand = stripPredEnding(atomWords[0]);
                if (discourse.definedPredicates.count(predCand) > 0)
                {
                    const std::optional<std::string> subj = discourse.loopEntity.has_value()
                        ? discourse.loopEntity
                        : discourse.topic;
                    if (subj.has_value())
                    {
                        atomOut = predCand + "이다(" + *subj + ")";
                        return std::nullopt;
                    }
                }
            }
            else if (atomWords.size() == 2)
            {
                const std::string predCand = stripPredEnding(atomWords[1]);
                std::string subj;
                if (discourse.definedPredicates.count(predCand) > 0 &&
                    stripAnySuffix(atomWords[0], {"이", "가", "은", "는"}, subj) &&
                    InflectionNormalizer::isIdentifierToken(subj))
                {
                    atomOut = predCand + "이다(" + subj + ")";
                    return std::nullopt;
                }
            }
            else if (atomWords.size() == 3 && InflectionNormalizer::endsWith(atomWords[0], "의"))
            {
                const std::string owner = stripSuffix(atomWords[0], "의");
                std::string attr;
                const std::string predCand = stripPredEnding(atomWords[2]);
                if (discourse.definedPredicates.count(predCand) > 0 &&
                    InflectionNormalizer::isIdentifierToken(owner) &&
                    stripAnySuffix(atomWords[1], {"이", "가", "은", "는"}, attr) &&
                    InflectionNormalizer::isIdentifierToken(attr))
                {
                    atomOut = predCand + "이다(" + owner + "[\"" + attr + "\"])";
                    return std::nullopt;
                }
            }
        }

        // Case 5: Equality check ("<subj>(이|가|은|는) <val>(이면|라면|이|가|인)?", e.g., "나누는수가 0이면")
        if (atomWords.size() == 2)
        {
            std::string subj;
            if (stripAnySuffix(atomWords[0], {"이", "가", "은", "는"}, subj) &&
                InflectionNormalizer::isIdentifierToken(subj))
            {
                std::string valTok = atomWords[1];
                std::string strippedVal;
                if (stripAnySuffix(atomWords[1], {"이면", "라면", "이", "가", "인"}, strippedVal) &&
                    !strippedVal.empty())
                {
                    valTok = strippedVal;
                }

                std::optional<std::string> rhsExpr;
                if (isSignedNumberToken(valTok) || valTok == "참" || valTok == "거짓")
                {
                    rhsExpr = valTok;
                }
                else if (const auto qty = InflectionNormalizer::splitNumberUnit(valTok); qty.has_value())
                {
                    rhsExpr = qty->number;
                }
                else if (valTok.size() >= 2 &&
                         ((valTok.front() == '"' && valTok.back() == '"') ||
                          (valTok.front() == '\'' && valTok.back() == '\'')))
                {
                    rhsExpr = valTok;
                }

                if (rhsExpr.has_value())
                {
                    atomOut = subj + " == " + *rhsExpr;
                    return std::nullopt;
                }
            }
        }

        return makeError(
            CompileOutcome::COMPILE_ERROR,
            "Unsupported condition clause: '" + condRaw + "'");
    };

    // Detect Phase 2 compound boolean connectives (-거나/이거나, -이고/-고)
    bool hasOr = false;
    bool hasAnd = false;
    std::vector<std::vector<std::string>> subClauses;
    std::vector<std::string> current;

    for (size_t i = 0; i < words.size(); ++i)
    {
        const std::string& w = words[i];
        if (i + 1 < words.size())
        {
            std::string stem;
            if (stripAnySuffix(w, {"이거나", "거나"}, stem) && !stem.empty())
            {
                hasOr = true;
                current.push_back(stem);
                subClauses.push_back(std::move(current));
                current.clear();
                continue;
            }
            if (stripAnySuffix(w, {"이고"}, stem) && !stem.empty())
            {
                hasAnd = true;
                current.push_back(stem);
                subClauses.push_back(std::move(current));
                current.clear();
                continue;
            }
            if (stripAnySuffix(w, {"고"}, stem) &&
                (InflectionNormalizer::comparisonOp(stem).has_value() ||
                 stem == "비었" ||
                 stem == "받" ||
                 discourse.definedPredicates.count(stem) > 0))
            {
                hasAnd = true;
                current.push_back(stem);
                subClauses.push_back(std::move(current));
                current.clear();
                continue;
            }
            if (const auto goInfl = InflectionNormalizer::lookupInflection(w, activeVerbs);
                goInfl.has_value() && goInfl->link == ClauseLink::SEQ_GO)
            {
                hasAnd = true;
                current.push_back(w);
                subClauses.push_back(std::move(current));
                current.clear();
                continue;
            }
        }
        current.push_back(w);
    }
    if (!current.empty())
    {
        subClauses.push_back(std::move(current));
    }

    if (hasOr && hasAnd)
    {
        return makeError(
            CompileOutcome::AMBIGUITY_ERROR,
            "Boolean precedence ambiguity: mixing disjunction ('-거나') and conjunction ('-이고') "
            "in a single flat condition. Split into indented steps to disambiguate.");
    }

    if (hasOr || hasAnd)
    {
        const std::string op = hasOr ? " || " : " && ";
        std::string combined;
        for (size_t idx = 0; idx < subClauses.size(); ++idx)
        {
            std::string atomExpr;
            if (auto err = parseAtomic(subClauses[idx], atomExpr); err.has_value())
            {
                return err;
            }
            if (idx > 0)
            {
                combined += op;
            }
            combined += "(" + atomExpr + ")";
        }
        outExpr = combined;
        return std::nullopt;
    }

    return parseAtomic(words, outExpr);
}

CompileResult KoreanIRCompiler::compileClauseChain(
    const std::string& clean,
    const DomainSchema& activeSchema,
    DiscourseContext& discourse,
    const std::string& pad) const
{
    const auto tokens = InflectionNormalizer::splitEojeols(clean);
    const std::set<std::string> activeVerbs = activeSchema.registeredVerbs();

    struct ParsedClause
    {
        std::vector<std::string> argTokens;
        std::string lemma;
        ClauseLink link;
    };

    std::vector<ParsedClause> clauses;
    std::vector<std::string> buf;

    for (const auto& tok : tokens)
    {
        if (const auto infl = InflectionNormalizer::lookupInflection(tok, activeVerbs); infl.has_value())
        {
            clauses.push_back({std::move(buf), infl->lemma, infl->link});
            buf.clear();
        }
        else
        {
            buf.push_back(tok);
        }
    }

    if (!buf.empty())
    {
        const std::string& unknown = buf.back();
        std::vector<std::string> clauseParticles;
        for (size_t i = 0; i + 1 < buf.size(); ++i)
        {
            const SplitParticle sp = InflectionNormalizer::stripParticle(buf[i]);
            if (!sp.particle.empty())
            {
                clauseParticles.push_back(sp.particle);
            }
        }

        std::vector<std::string> candidates;
        const TypoResolution typoRes =
            TypoCorrector::resolveVerb(unknown, activeSchema, clauseParticles);
        if (!typoRes.candidates.empty())
        {
            candidates = typoRes.candidates;
        }
        else
        {
            candidates = InflectionNormalizer::jamoDistance1Candidates(
                unknown, InflectionNormalizer::knownInflections(activeVerbs));
        }

        const std::string hint = candidates.empty()
            ? ""
            : (" Did you mean: " + formatList(candidates) + "?");
        return makeError(
            CompileOutcome::UNKNOWN_VERB_ERROR,
            "Unknown verb '" + unknown + "' in '" + clean + "'." + hint);
    }

    if (clauses.empty())
    {
        return makeError(CompileOutcome::COMPILE_ERROR, "Empty clause: '" + clean + "'");
    }

    std::vector<std::string> emitted;
    emitted.reserve(clauses.size());
    std::optional<ClauseLink> prevLink;

    for (const auto& clause : clauses)
    {
        CompileResult res = lowerSingleClause(
            clause.argTokens,
            clause.lemma,
            clause.link,
            prevLink,
            activeSchema,
            discourse,
            pad);
        if (res.outcome != CompileOutcome::COMPILED)
        {
            return res;
        }
        emitted.push_back(std::move(res.ksjCode));
        prevLink = clause.link;
    }

    CompileResult res;
    res.outcome = CompileOutcome::COMPILED;
    res.ksjCode = joinLines(emitted);
    return res;
}

CompileResult KoreanIRCompiler::lowerSingleClause(
    const std::vector<std::string>& argTokens,
    const std::string& lemma,
    ClauseLink link,
    std::optional<ClauseLink> prevLink,
    const DomainSchema& activeSchema,
    DiscourseContext& discourse,
    const std::string& pad) const
{
    // Phase 2 P2-2: Adnominal filtering clause with 고르다:
    // "[<coll> 중] (<Pred>인 | <num>[<unit>] <comp>인) <elem>만 고른다/골라서/고르고"
    if (lemma == "고르다")
    {
        std::string explicitColl;
        size_t startIdx = 0;
        if (argTokens.size() >= 4 && argTokens[1] == "중" &&
            InflectionNormalizer::isIdentifierToken(argTokens[0]))
        {
            explicitColl = argTokens[0];
            startIdx = 2;
        }

        if (argTokens.size() <= startIdx + 1)
        {
            return makeError(
                CompileOutcome::COMPILE_ERROR,
                "Invalid adnominal filter clause for '고르다': expected '[<coll> 중] <condition>인 <elem>만'.");
        }

        const std::string& lastArg = argTokens.back();
        if (!InflectionNormalizer::endsWith(lastArg, "만") ||
            lastArg.size() <= std::string_view("만").size())
        {
            return makeError(
                CompileOutcome::COMPILE_ERROR,
                "Adnominal filter target must end with delimiting particle '만': '" + lastArg + "'.");
        }
        const std::string elemName = stripSuffix(lastArg, "만");
        if (!InflectionNormalizer::isIdentifierToken(elemName))
        {
            return makeError(
                CompileOutcome::COMPILE_ERROR,
                "Invalid filter element identifier: '" + elemName + "'.");
        }

        const std::string coll = !explicitColl.empty()
            ? explicitColl
            : (InflectionNormalizer::endsWith(elemName, "들") ? elemName : elemName + "들");

        const size_t condCount = (argTokens.size() - 1) - startIdx;
        std::string predExpr;
        if (condCount == 1)
        {
            const std::string& modTok = argTokens[startIdx];
            if (!InflectionNormalizer::endsWith(modTok, "인") ||
                modTok.size() <= std::string_view("인").size())
            {
                return makeError(
                    CompileOutcome::COMPILE_ERROR,
                    "Unsupported adnominal modifier for '고르다': '" + modTok + "'.");
            }
            const std::string predStem = stripSuffix(modTok, "인");
            if (!InflectionNormalizer::isIdentifierToken(predStem))
            {
                return makeError(
                    CompileOutcome::COMPILE_ERROR,
                    "Invalid predicate stem in adnominal filter: '" + predStem + "'.");
            }
            predExpr = predStem + "이다";
        }
        else if (condCount == 2)
        {
            const std::string& numTok = argTokens[startIdx];
            const std::string& cmpTok = argTokens[startIdx + 1];
            std::optional<std::string> num;
            if (isNumberToken(numTok))
            {
                num = numTok;
            }
            else if (const auto qty = InflectionNormalizer::splitNumberUnit(numTok); qty.has_value())
            {
                num = qty->number;
            }
            if (!num.has_value() ||
                !InflectionNormalizer::endsWith(cmpTok, "인") ||
                cmpTok.size() <= std::string_view("인").size())
            {
                return makeError(
                    CompileOutcome::COMPILE_ERROR,
                    "Unsupported comparison adnominal filter for '고르다'.");
            }
            const std::string compStem = stripSuffix(cmpTok, "인");
            const auto op = InflectionNormalizer::comparisonOp(compStem);
            if (!op.has_value())
            {
                return makeError(
                    CompileOutcome::COMPILE_ERROR,
                    "Unknown comparison noun in adnominal filter: '" + compStem + "'.");
            }
            predExpr = "함수(_항목) { 반환 _항목 " + *op + " " + *num + " }";
        }
        else
        {
            return makeError(
                CompileOutcome::COMPILE_ERROR,
                "Unsupported multi-token adnominal modifier in '고르다' clause (zero silent drops).");
        }

        discourse.lastResult = "_직전결과";
        discourse.lastPatient = coll;
        CompileResult res;
        res.outcome = CompileOutcome::COMPILED;
        res.ksjCode = pad + "_직전결과 = " + coll + InflectionNormalizer::selectEulReul(coll) +
                      " 걸러낸다(" + predExpr + ")";
        return res;
    }

    // Phase 2 P2-3: Nominalized function value (-기) applied via 적용하다:
    // "<nominal_fn>(을|를) <coll>에 적용한다" or "<coll>에 <nominal_fn>(을|를) 적용한다"
    if (lemma == "적용하다")
    {
        std::string targetColl;
        std::vector<std::string> fnTokens;
        for (const auto& tok : argTokens)
        {
            const auto sp = InflectionNormalizer::stripParticle(tok);
            if (sp.particle == "에")
            {
                if (!targetColl.empty())
                {
                    return makeError(
                        CompileOutcome::COMPILE_ERROR,
                        "Multiple target collections ('에') in '적용하다' clause.");
                }
                targetColl = sp.base;
            }
            else
            {
                fnTokens.push_back(tok);
            }
        }

        if (targetColl.empty() || !InflectionNormalizer::isIdentifierToken(targetColl))
        {
            return makeError(
                CompileOutcome::COMPILE_ERROR,
                "Missing or invalid target collection ('에') for '적용하다'.");
        }
        if (fnTokens.empty())
        {
            return makeError(
                CompileOutcome::COMPILE_ERROR,
                "Missing nominalized function argument ('-기') for '적용하다'.");
        }

        const auto lastSp = InflectionNormalizer::stripParticle(fnTokens.back());
        if ((lastSp.particle != "을" && lastSp.particle != "를") ||
            !InflectionNormalizer::endsWith(lastSp.base, "기") ||
            lastSp.base.size() <= std::string_view("기").size())
        {
            return makeError(
                CompileOutcome::COMPILE_ERROR,
                "Nominal function argument for '적용하다' must end with '-기(을/를)': '" + fnTokens.back() + "'.");
        }

        const std::string& lastBase = lastSp.base;
        std::string fnExpr;

        if (fnTokens.size() == 1)
        {
            if (!InflectionNormalizer::isIdentifierToken(lastBase))
            {
                return makeError(
                    CompileOutcome::COMPILE_ERROR,
                    "Invalid named nominal function identifier for '적용하다': '" + lastBase + "'.");
            }
            fnExpr = lastBase;
        }
        else if (fnTokens.size() == 3 && fnTokens[1] == "배로" && lastBase == "만들기")
        {
            std::string factor;
            if (fnTokens[0] == "두")
            {
                factor = "2";
            }
            else if (fnTokens[0] == "세")
            {
                factor = "3";
            }
            else if (fnTokens[0] == "네")
            {
                factor = "4";
            }
            else if (isNumberToken(fnTokens[0]))
            {
                factor = fnTokens[0];
            }
            else
            {
                return makeError(
                    CompileOutcome::COMPILE_ERROR,
                    "Nominal scale multiplier not recognized for '적용하다': '" + fnTokens[0] + "'.");
            }
            fnExpr = "함수(_항목) { 반환 _항목 * " + factor + " }";
        }
        else if (fnTokens.size() == 2)
        {
            const auto opArg = InflectionNormalizer::stripParticle(fnTokens[0]);
            std::optional<std::string> num;
            if (isNumberToken(opArg.base))
            {
                num = opArg.base;
            }
            else if (const auto qty = InflectionNormalizer::splitNumberUnit(opArg.base); qty.has_value())
            {
                num = qty->number;
            }

            if (num.has_value())
            {
                if (lastBase == "더하기" && (opArg.particle == "을" || opArg.particle == "를"))
                {
                    fnExpr = "함수(_항목) { 반환 _항목 + " + *num + " }";
                }
                else if (lastBase == "빼기" && (opArg.particle == "을" || opArg.particle == "를"))
                {
                    fnExpr = "함수(_항목) { 반환 _항목 - " + *num + " }";
                }
                else if (lastBase == "곱하기" && (opArg.particle == "을" || opArg.particle == "를"))
                {
                    fnExpr = "함수(_항목) { 반환 _항목 * " + *num + " }";
                }
                else if (lastBase == "나누기" && (opArg.particle == "로" || opArg.particle == "으로"))
                {
                    fnExpr = "함수(_항목) { 반환 _항목 / " + *num + " }";
                }
            }
        }

        if (fnExpr.empty())
        {
            return makeError(
                CompileOutcome::COMPILE_ERROR,
                "Nominal function phrase not recognized for '적용하다' (zero silent drops).");
        }

        discourse.lastResult = "_직전결과";
        discourse.lastPatient = targetColl;
        CompileResult res;
        res.outcome = CompileOutcome::COMPILED;
        res.ksjCode = pad + "_직전결과 = " + targetColl + InflectionNormalizer::selectEulReul(targetColl) +
                      " 변환한다(" + fnExpr + ")";
        return res;
    }

    struct NounPhrase
    {
        std::string expr;
        std::string particle;
        std::string rawHead;
    };

    std::vector<NounPhrase> nps;
    size_t idx = 0;
    while (idx < argTokens.size())
    {
        const std::string& tok = argTokens[idx];

        // "모든 <학생들>에게" -> "모든_학생"
        if (tok == "모든" && idx + 1 < argTokens.size())
        {
            const auto nxt = InflectionNormalizer::stripParticle(argTokens[idx + 1]);
            const std::string baseClean = InflectionNormalizer::endsWith(nxt.base, "들")
                ? stripSuffix(nxt.base, "들")
                : nxt.base;
            const std::string quantExpr = "모든_" + baseClean;
            nps.push_back({quantExpr, nxt.particle, quantExpr});
            idx += 2;
            continue;
        }

        // Demonstrative anaphora: "그 (결과|값|합)" -> "_직전결과"
        if (tok == "그" && idx + 1 < argTokens.size())
        {
            const auto nxt = InflectionNormalizer::stripParticle(argTokens[idx + 1]);
            if (nxt.base == "결과" || nxt.base == "값" || nxt.base == "합")
            {
                nps.push_back({"_직전결과", nxt.particle, nxt.base});
                idx += 2;
                continue;
            }
        }

        const auto sp = InflectionNormalizer::stripParticle(tok);

        // Possessive compound pair: "목록의 평균을" -> ("목록", "의"), ("평균", "을")
        if (sp.particle == "의" && idx + 1 < argTokens.size())
        {
            const auto nxt = InflectionNormalizer::stripParticle(argTokens[idx + 1]);
            nps.push_back({sp.base, "의", sp.base});
            nps.push_back({nxt.base, nxt.particle, nxt.base});
            idx += 2;
            continue;
        }

        // Implicit loop-entity attribute resolution: "학생마다 이름을" -> 학생["이름"]
        if (discourse.loopEntity.has_value())
        {
            if (const EntityDef* ent = activeSchema.findEntity(*discourse.loopEntity); ent != nullptr)
            {
                if (std::find(ent->attrs.begin(), ent->attrs.end(), sp.base) != ent->attrs.end())
                {
                    nps.push_back({*discourse.loopEntity + "[\"" + sp.base + "\"]", sp.particle, sp.base});
                    idx += 1;
                    continue;
                }
            }
        }

        nps.push_back({sp.base, sp.particle, sp.base});
        idx += 1;
    }

    // Select most specific compound frame by (verb, objectHead, present case particles)
    std::vector<std::string> objHeads;
    std::vector<std::string> caseParticles;
    for (const auto& np : nps)
    {
        if ((np.particle == "을" || np.particle == "를") && !np.rawHead.empty())
        {
            objHeads.push_back(np.rawHead);
        }
        if (!np.particle.empty() && np.particle != "은" && np.particle != "는")
        {
            caseParticles.push_back(np.particle);
        }
    }

    const CompoundFrame* frame = activeSchema.findMatchingFrame(lemma, objHeads, caseParticles);
    if (frame == nullptr)
    {
        return makeError(
            CompileOutcome::COMPILE_ERROR,
            "No case frame found for verb '" + lemma + "'.");
    }

    std::map<std::string, std::string> bound;
    std::vector<std::string> topicNps;
    std::vector<std::string> unboundNps;

    // Step 1: Bind explicit case-marked NPs (forbid silent token drops)
    for (const auto& np : nps)
    {
        if (np.particle == "은" || np.particle == "는")
        {
            topicNps.push_back(np.expr);
            continue;
        }
        bool matched = false;
        for (const auto& [slotName, allowedParticles] : frame->slots)
        {
            if (bound.find(slotName) != bound.end())
            {
                continue;
            }
            if (std::find(allowedParticles.begin(), allowedParticles.end(), np.particle) !=
                allowedParticles.end())
            {
                bound[slotName] = np.expr;
                matched = true;
                break;
            }
        }
        if (!matched)
        {
            if (!np.rawHead.empty() && np.rawHead == frame->objectHead)
            {
                continue;
            }
            unboundNps.push_back(np.expr + np.particle);
        }
    }

    if (!unboundNps.empty())
    {
        return makeError(
            CompileOutcome::COMPILE_ERROR,
            "Unbound token(s) " + formatList(unboundNps) +
            " in clause for '" + lemma + "' (silent drops forbidden).");
    }

    // Step 2: Topic neutralization resolution (Slot Elimination + Type Constraint)
    for (const auto& topicExpr : topicNps)
    {
        std::vector<std::string> remaining;
        for (const auto& [slotName, allowed] : frame->slots)
        {
            (void)allowed;
            if (bound.find(slotName) == bound.end())
            {
                remaining.push_back(slotName);
            }
        }

        std::optional<std::string> topicType;
        if (const EntityDef* ent = activeSchema.findEntity(topicExpr); ent != nullptr && !ent->type.empty())
        {
            topicType = ent->type;
        }

        std::vector<std::string> viable;
        for (const auto& slotName : remaining)
        {
            const auto typeIt = frame->slotTypes.find(slotName);
            if (typeIt == frame->slotTypes.end() || !topicType.has_value() || typeIt->second == *topicType)
            {
                viable.push_back(slotName);
            }
        }

        if (viable.empty())
        {
            return makeError(
                CompileOutcome::COMPILE_ERROR,
                "Unbound topic '" + topicExpr + "은/는' has no viable slot for '" + lemma +
                "' (silent drops forbidden).");
        }

        if (viable.size() == 1)
        {
            const std::string& targetSlot = viable.front();
            if (!frame->slotTypes.empty() && topicType.has_value())
            {
                std::vector<std::string> sameTypeSlots;
                for (const auto& [slotKey, slotType] : frame->slotTypes)
                {
                    if (slotType == *topicType)
                    {
                        sameTypeSlots.push_back(slotKey);
                    }
                }
                if (sameTypeSlots.size() >= 2)
                {
                    return makeError(
                        CompileOutcome::AMBIGUITY_ERROR,
                        "Topic neutralization ambiguity collision on '" + topicExpr + "은/는' for '" +
                        lemma + "': multiple slots " + formatList(sameTypeSlots) +
                        " accept type '" + *topicType + "'.");
                }
            }
            bound[targetSlot] = topicExpr;
            discourse.topic = topicExpr;
        }
        else
        {
            return makeError(
                CompileOutcome::AMBIGUITY_ERROR,
                "Topic ambiguity: '" + topicExpr + "은/는' fits multiple slots " +
                formatList(viable) + " for '" + lemma + "'.");
        }
    }

    // Step 3: Discourse ellipsis recovery for missing mandatory slots
    for (const auto& reqSlot : frame->requiredSlots)
    {
        if (bound.find(reqSlot) == bound.end())
        {
            if (prevLink.has_value() && *prevLink == ClauseLink::PIPE_ASEO && discourse.lastResult.has_value())
            {
                bound[reqSlot] = *discourse.lastResult;
            }
            else if (prevLink.has_value() && *prevLink == ClauseLink::SEQ_GO && discourse.lastPatient.has_value())
            {
                bound[reqSlot] = *discourse.lastPatient;
            }
            else if (discourse.loopEntity.has_value())
            {
                bound[reqSlot] = *discourse.loopEntity;
            }
            else if (discourse.topic.has_value())
            {
                bound[reqSlot] = *discourse.topic;
            }
            else
            {
                return makeError(
                    CompileOutcome::COMPILE_ERROR,
                    "Missing mandatory argument '" + reqSlot + "' for '" + lemma +
                    "' with empty discourse context.");
            }
        }
    }

    // Update discourse patient state
    for (const char* patientKey : {"patient", "value", "target", "content", "dividend"})
    {
        const auto it = bound.find(patientKey);
        if (it != bound.end() && it->second != "_직전결과")
        {
            discourse.lastPatient = it->second;
            break;
        }
    }

    // Emit KSJ according to frame kind
    if (frame->kind == "workflow_protocol")
    {
        std::vector<std::string> rendered;
        rendered.reserve(frame->steps.size());
        for (const auto& step : frame->steps)
        {
            std::string missingKey;
            const auto renderedStep = renderTemplate(step, bound, missingKey);
            if (!renderedStep.has_value())
            {
                return makeError(
                    CompileOutcome::COMPILE_ERROR,
                    "Missing argument '" + missingKey + "' for workflow protocol '" + frame->id + "'.");
            }
            rendered.push_back(pad + *renderedStep);
        }
        CompileResult res;
        res.outcome = CompileOutcome::COMPILED;
        res.ksjCode = joinLines(rendered);
        return res;
    }

    if (frame->kind == "return")
    {
        const auto valIt = bound.find("value");
        if (valIt == bound.end())
        {
            return makeError(
                CompileOutcome::COMPILE_ERROR,
                "Missing mandatory argument 'value' for '" + lemma + "'.");
        }
        std::string val = valIt->second;
        if (prevLink.has_value() && *prevLink == ClauseLink::PIPE_ASEO && discourse.lastResult.has_value())
        {
            val = *discourse.lastResult;
        }
        CompileResult res;
        res.outcome = CompileOutcome::COMPILED;
        res.ksjCode = pad + "반환 " + val;
        return res;
    }

    if (frame->kind != "call" || frame->callTemplate.empty())
    {
        return makeError(
            CompileOutcome::COMPILE_ERROR,
            "Frame '" + frame->id + "' (kind '" + frame->kind +
                "') cannot be lowered as a direct action call for '" + lemma + "'.");
    }

    // Optional slot defaults + batchim-matched josa placeholders
    std::map<std::string, std::string> fmtEnv = bound;
    if (const auto destIt = bound.find("dest"); destIt != bound.end())
    {
        fmtEnv["dest_or_default"] = destIt->second;
    }
    else
    {
        fmtEnv["dest_or_default"] = "\"output.log\"";
    }
    if (const auto recipIt = bound.find("recipient"); recipIt != bound.end())
    {
        fmtEnv["recipient_or_default"] = recipIt->second;
    }
    else
    {
        fmtEnv["recipient_or_default"] = "\"시스템\"";
    }

    for (const auto& [k, v] : bound)
    {
        fmtEnv[k + "_eul"] = InflectionNormalizer::selectEulReul(v);
        fmtEnv[k + "_ro"] = InflectionNormalizer::selectRoEuro(v);
    }

    std::string missingKey;
    const auto exprCode = renderTemplate(frame->callTemplate, fmtEnv, missingKey);
    if (!exprCode.has_value())
    {
        return makeError(
            CompileOutcome::COMPILE_ERROR,
            "Missing argument '" + missingKey + "' for frame '" + frame->id + "'.");
    }

    const bool isBuiltinOrUserValueFrame =
        (InflectionNormalizer::startsWith(frame->id, "builtin_") ||
         InflectionNormalizer::startsWith(frame->id, "stdlib_") ||
         InflectionNormalizer::startsWith(frame->id, "user_")) &&
        !frame->privileged &&
        !InflectionNormalizer::startsWith(frame->callTemplate, "출력(") &&
        !InflectionNormalizer::startsWith(frame->callTemplate, "오류_출력(") &&
        !InflectionNormalizer::startsWith(frame->callTemplate, "assert") &&
        !InflectionNormalizer::startsWith(frame->callTemplate, "중단");

    const bool producesValue =
        (link == ClauseLink::PIPE_ASEO) ||
        (link == ClauseLink::INTERROGATIVE) ||
        (frame->id == "compute_average") ||
        (frame->id == "compute_sum") ||
        (frame->id == "divide_values") ||
        (frame->id == "read_from_file") ||
        (frame->id == "verify_target") ||
        (frame->id == "receive_from_service") ||
        (frame->id == "apply_transform") ||
        isBuiltinOrUserValueFrame;

    CompileResult res;
    res.outcome = CompileOutcome::COMPILED;
    if (producesValue)
    {
        discourse.lastResult = "_직전결과";
        res.ksjCode = pad + "_직전결과 = " + *exprCode;
    }
    else
    {
        res.ksjCode = pad + *exprCode;
    }
    return res;
}

} // namespace korean_ir
} // namespace kingsejong
