/**
 * @file TextUtil.cpp
 * @brief Implementation of the text helpers shared by the Korean workflow compiler sources.
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "korean_ir/TextUtil.h"

#include "korean_ir/InflectionNormalizer.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kingsejong {
namespace korean_ir {
namespace detail {

bool isAsciiDigit(char c)
{
    return c >= '0' && c <= '9';
}

bool isAsciiSpace(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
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

bool stripAnySuffix(
    std::string_view token,
    const std::vector<std::string_view>& suffixes,
    std::string& outStem,
    std::string* outMatchedSuffix)
{
    for (const auto suffix : suffixes)
    {
        if (token.size() > suffix.size() && InflectionNormalizer::endsWith(token, suffix))
        {
            outStem = stripSuffix(token, suffix);
            if (outMatchedSuffix != nullptr)
            {
                *outMatchedSuffix = std::string(suffix);
            }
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

bool hasHangulCoda(const std::string& noun)
{
    return InflectionNormalizer::selectEulReul(noun) == "을";
}

std::string selectIGa(const std::string& noun)
{
    return hasHangulCoda(noun) ? "이" : "가";
}

std::string selectEunNeun(const std::string& noun)
{
    return hasHangulCoda(noun) ? "은" : "는";
}

std::string selectGwaWa(const std::string& noun)
{
    return hasHangulCoda(noun) ? "과" : "와";
}

std::string adjustParticleForStem(const std::string& stem, const std::string& origParticle)
{
    if (origParticle.empty())
    {
        return "";
    }
    if (origParticle == "을" || origParticle == "를")
    {
        return InflectionNormalizer::selectEulReul(stem);
    }
    if (origParticle == "로" || origParticle == "으로")
    {
        return InflectionNormalizer::selectRoEuro(stem);
    }
    if (origParticle == "으로부터" || origParticle == "로부터")
    {
        return InflectionNormalizer::selectRoEuro(stem) + "부터";
    }
    if (origParticle == "이" || origParticle == "가")
    {
        return selectIGa(stem);
    }
    if (origParticle == "은" || origParticle == "는")
    {
        return selectEunNeun(stem);
    }
    if (origParticle == "과" || origParticle == "와")
    {
        return selectGwaWa(stem);
    }
    return origParticle;
}

void splitTrailingPunct(
    std::string_view token,
    std::string& outCore,
    std::string& outPunct)
{
    size_t end = token.size();
    while (end > 0 &&
           (token[end - 1] == '.' || token[end - 1] == ',' ||
            token[end - 1] == '!' || token[end - 1] == '?'))
    {
        --end;
    }
    outCore = std::string(token.substr(0, end));
    outPunct = std::string(token.substr(end));
}

} // namespace detail
} // namespace korean_ir
} // namespace kingsejong
