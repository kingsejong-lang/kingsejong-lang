/**
 * @file InflectionNormalizer.cpp
 * @brief Implementation of pure UTF-8 Korean inflection lookup, eojeol tokenization, particle splitting, and jamo diagnostics.
 * @author KingSejong Team
 * @date 2026-12-02
 */

#include "korean_ir/InflectionNormalizer.h"
#include "common/UTF8Utils.h"
#include "lexer/JosaRecognizer.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace kingsejong {
namespace korean_ir {

namespace {

constexpr uint32_t kHangulSyllableBase = 0xAC00u;
constexpr uint32_t kHangulSyllableEnd = 0xD7A3u;
constexpr uint32_t kChoTag = 0x110000u;
constexpr uint32_t kJungTag = 0x120000u;
constexpr uint32_t kJongTag = 0x130000u;

constexpr std::array<std::string_view, 4> kParticlesCompound = {
    "으로부터", "로부터", "에게서", "한테서"
};

constexpr std::array<std::string_view, 7> kParticles2 = {
    "에서", "으로", "에게", "부터", "까지", "마다", "보다"
};

constexpr std::array<std::string_view, 11> kParticles1 = {
    "을", "를", "이", "가", "은", "는", "의", "에", "로", "와", "과"
};

bool isAsciiTrimWhitespace(char ch)
{
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

bool isAsciiSplitWhitespace(char ch)
{
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '\v' || ch == '\f';
}

bool isAsciiDigit(char ch)
{
    return ch >= '0' && ch <= '9';
}

bool isAsciiAlphaNumOrUnderscore(char ch)
{
    return (ch >= 'a' && ch <= 'z') ||
           (ch >= 'A' && ch <= 'Z') ||
           (ch >= '0' && ch <= '9') ||
           ch == '_';
}

bool decodeCodePointAt(std::string_view s, size_t pos, char32_t& cp, size_t& len)
{
    if (pos >= s.size())
    {
        cp = 0;
        len = 0;
        return false;
    }

    const unsigned char first = static_cast<unsigned char>(s[pos]);
    len = common::getUTF8CharLength(first);
    if (pos + len > s.size())
    {
        len = 1;
        cp = static_cast<char32_t>(first);
        return false;
    }

    if (len == 1)
    {
        if ((first & common::UTF8_1BYTE_MASK) != common::UTF8_1BYTE_PATTERN)
        {
            cp = static_cast<char32_t>(first);
            return false;
        }
        cp = static_cast<char32_t>(first);
        return true;
    }

    char32_t value = static_cast<char32_t>(first & (0x7Fu >> len));
    for (size_t k = 1; k < len; ++k)
    {
        const unsigned char byte = static_cast<unsigned char>(s[pos + k]);
        if (!common::isUTF8ContinuationByte(byte))
        {
            len = 1;
            cp = static_cast<char32_t>(first);
            return false;
        }
        value = (value << 6) | static_cast<char32_t>(byte & 0x3Fu);
    }

    static constexpr char32_t kMinForLength[] = {0, 0, 0x80, 0x800, 0x10000};
    if (value < kMinForLength[len] || value > 0x10FFFFu || (value >= 0xD800u && value <= 0xDFFFu))
    {
        len = 1;
        cp = static_cast<char32_t>(first);
        return false;
    }

    cp = value;
    return true;
}

bool endsWithHangulSyllable(std::string_view s)
{
    if (s.empty())
    {
        return false;
    }

    size_t i = 0;
    char32_t lastCp = 0;
    bool lastValid = false;
    while (i < s.size())
    {
        char32_t cp = 0;
        size_t len = 0;
        lastValid = decodeCodePointAt(s, i, cp, len);
        lastCp = cp;
        i += (len > 0 ? len : 1);
    }

    return lastValid && InflectionNormalizer::isHangulSyllable(lastCp);
}

std::vector<uint32_t> decomposeToJamoAtoms(std::string_view s)
{
    std::vector<uint32_t> atoms;
    size_t i = 0;
    while (i < s.size())
    {
        char32_t cp = 0;
        size_t len = 0;
        const bool valid = decodeCodePointAt(s, i, cp, len);
        if (valid && InflectionNormalizer::isHangulSyllable(cp))
        {
            const uint32_t code = static_cast<uint32_t>(cp) - kHangulSyllableBase;
            const uint32_t cho = code / 588u;
            const uint32_t jung = (code % 588u) / 28u;
            const uint32_t jong = code % 28u;
            atoms.push_back(kChoTag + cho);
            atoms.push_back(kJungTag + jung);
            atoms.push_back(kJongTag + jong);
        }
        else
        {
            atoms.push_back(static_cast<uint32_t>(cp));
        }
        i += (len > 0 ? len : 1);
    }
    return atoms;
}

size_t levenshteinDistance(const std::vector<uint32_t>& a, const std::vector<uint32_t>& b)
{
    const size_t diff = a.size() > b.size() ? (a.size() - b.size()) : (b.size() - a.size());
    if (diff > 2)
    {
        return 3;
    }

    std::vector<size_t> prev(b.size() + 1);
    for (size_t j = 0; j <= b.size(); ++j)
    {
        prev[j] = j;
    }

    std::vector<size_t> curr(b.size() + 1);
    for (size_t i = 1; i <= a.size(); ++i)
    {
        curr[0] = i;
        for (size_t j = 1; j <= b.size(); ++j)
        {
            const size_t cost = (a[i - 1] == b[j - 1]) ? 0 : 1;
            curr[j] = std::min({prev[j] + 1, curr[j - 1] + 1, prev[j - 1] + cost});
        }
        prev.swap(curr);
    }

    return prev[b.size()];
}

const std::map<std::string, InflectionEntry>& inflectionTable()
{
    static const std::map<std::string, InflectionEntry> kTable = {
        // 받다
        {"받는다", {"받다", ClauseLink::FINAL}},
        {"받는다면", {"받다", ClauseLink::COND}},
        {"받으면", {"받다", ClauseLink::COND}},
        {"받아", {"받다", ClauseLink::PIPE_ASEO}},
        {"받아서", {"받다", ClauseLink::PIPE_ASEO}},
        {"받고", {"받다", ClauseLink::SEQ_GO}},
        // 고르다 (르 불규칙)
        {"고른다", {"고르다", ClauseLink::FINAL}},
        {"골라", {"고르다", ClauseLink::PIPE_ASEO}},
        {"골라서", {"고르다", ClauseLink::PIPE_ASEO}},
        {"고르고", {"고르다", ClauseLink::SEQ_GO}},
        // 적용하다
        {"적용한다", {"적용하다", ClauseLink::FINAL}},
        {"적용해서", {"적용하다", ClauseLink::PIPE_ASEO}},
        {"적용해", {"적용하다", ClauseLink::PIPE_ASEO}},
        {"적용하고", {"적용하다", ClauseLink::SEQ_GO}},
        // 사다
        {"산다", {"사다", ClauseLink::FINAL}},
        {"사다", {"사다", ClauseLink::FINAL}},
        {"사서", {"사다", ClauseLink::PIPE_ASEO}},
        {"사고", {"사다", ClauseLink::SEQ_GO}},
        // 구하다
        {"구한다", {"구하다", ClauseLink::FINAL}},
        {"구하려면", {"구하다", ClauseLink::DEF}},
        {"구해서", {"구하다", ClauseLink::PIPE_ASEO}},
        {"구하고", {"구하다", ClauseLink::SEQ_GO}},
        // 정렬하다
        {"정렬한다", {"정렬하다", ClauseLink::FINAL}},
        {"정렬해서", {"정렬하다", ClauseLink::PIPE_ASEO}},
        {"정렬하고", {"정렬하다", ClauseLink::SEQ_GO}},
        // 나누다
        {"나눈다", {"나누다", ClauseLink::FINAL}},
        {"나누어", {"나누다", ClauseLink::PIPE_ASEO}},
        {"나눠", {"나누다", ClauseLink::PIPE_ASEO}},
        {"나눠서", {"나누다", ClauseLink::PIPE_ASEO}},
        {"나누고", {"나누다", ClauseLink::SEQ_GO}},
        // 더하다
        {"더한다", {"더하다", ClauseLink::FINAL}},
        {"더해서", {"더하다", ClauseLink::PIPE_ASEO}},
        {"더하고", {"더하다", ClauseLink::SEQ_GO}},
        // 넣다
        {"넣는다", {"넣다", ClauseLink::FINAL}},
        {"넣고", {"넣다", ClauseLink::SEQ_GO}},
        {"넣어서", {"넣다", ClauseLink::PIPE_ASEO}},
        // 읽다
        {"읽는다", {"읽다", ClauseLink::FINAL}},
        {"읽어서", {"읽다", ClauseLink::PIPE_ASEO}},
        {"읽고", {"읽다", ClauseLink::SEQ_GO}},
        // 저장하다
        {"저장한다", {"저장하다", ClauseLink::FINAL}},
        {"저장하고", {"저장하다", ClauseLink::SEQ_GO}},
        // 삭제하다
        {"삭제한다", {"삭제하다", ClauseLink::FINAL}},
        {"삭제하고", {"삭제하다", ClauseLink::SEQ_GO}},
        // 출력하다
        {"출력한다", {"출력하다", ClauseLink::FINAL}},
        {"출력하고", {"출력하다", ClauseLink::SEQ_GO}},
        {"출력하라", {"출력하다", ClauseLink::FINAL}},
        {"출력하세요", {"출력하다", ClauseLink::FINAL}},
        // 돌려주다
        {"돌려준다", {"돌려주다", ClauseLink::RETURN}},
        // 검증하다
        {"검증한다", {"검증하다", ClauseLink::FINAL}},
        {"검증하고", {"검증하다", ClauseLink::SEQ_GO}},
        {"검증해서", {"검증하다", ClauseLink::PIPE_ASEO}},
        // 기록하다
        {"기록한다", {"기록하다", ClauseLink::FINAL}},
        {"기록하고", {"기록하다", ClauseLink::SEQ_GO}},
        // 알리다
        {"알린다", {"알리다", ClauseLink::FINAL}},
        {"알리고", {"알리다", ClauseLink::SEQ_GO}},
        // 변환하다 / 바꾸다
        {"변환한다", {"변환하다", ClauseLink::FINAL}},
        {"바꾼다", {"변환하다", ClauseLink::FINAL}},
        // 중단하다
        {"중단한다", {"중단하다", ClauseLink::FINAL}},
        // 밀다
        {"민다", {"밀다", ClauseLink::FINAL}},
        {"밀었다", {"밀다", ClauseLink::FINAL}},
        // 비다
        {"비었다", {"비다", ClauseLink::FINAL}},
        {"비었으면", {"비다", ClauseLink::COND}},
        // 판단하다 (Layer 3 qualitative escape)
        {"판단한다", {"판단하다", ClauseLink::FINAL}},
    };
    return kTable;
}

const std::set<std::string>& registeredHadaStems()
{
    static const std::set<std::string> kStems = {
        "구", "정렬", "더", "저장", "삭제", "출력", "검증", "기록", "변환", "중단", "적용"
    };
    return kStems;
}

std::optional<InflectionEntry> lookupViaFst(const std::string& surface)
{
    const auto& hadaStems = registeredHadaStems();
    constexpr std::array<std::pair<std::string_view, ClauseLink>, 4> kHadaEndings = {{
        {"해서", ClauseLink::PIPE_ASEO},
        {"하고", ClauseLink::SEQ_GO},
        {"한다", ClauseLink::FINAL},
        {"해", ClauseLink::PIPE_ASEO},
    }};
    for (const auto& [ending, link] : kHadaEndings)
    {
        if (surface.size() > ending.size() && InflectionNormalizer::endsWith(surface, ending))
        {
            const std::string stem = surface.substr(0, surface.size() - ending.size());
            if (hadaStems.find(stem) != hadaStems.end())
            {
                return InflectionEntry{stem + "하다", link};
            }
        }
    }
    return std::nullopt;
}

} // namespace

std::optional<InflectionEntry> InflectionNormalizer::lookupInflection(const std::string& surface)
{
    const auto& table = inflectionTable();
    const auto it = table.find(surface);
    if (it != table.end())
    {
        return it->second;
    }
    return lookupViaFst(surface);
}

std::vector<std::string> InflectionNormalizer::knownInflections()
{
    const auto& table = inflectionTable();
    std::vector<std::string> keys;
    keys.reserve(table.size());
    for (const auto& [surface, entry] : table)
    {
        (void)entry;
        keys.push_back(surface);
    }
    return keys;
}

std::vector<std::string> InflectionNormalizer::splitEojeols(const std::string& text)
{
    std::vector<std::string> tokens;
    size_t i = 0;
    const size_t n = text.size();

    while (i < n)
    {
        while (i < n && isAsciiSplitWhitespace(text[i]))
        {
            ++i;
        }
        if (i >= n)
        {
            break;
        }

        const char ch = text[i];
        if (ch == '[' || ch == '"' || ch == '\'')
        {
            const char closeCh = (ch == '[') ? ']' : ch;
            const size_t closePos = text.find(closeCh, i + 1);
            if (closePos != std::string::npos)
            {
                size_t j = closePos + 1;
                while (j < n)
                {
                    char32_t cp = 0;
                    size_t len = 0;
                    if (decodeCodePointAt(text, j, cp, len) && isHangulSyllable(cp))
                    {
                        j += len;
                    }
                    else
                    {
                        break;
                    }
                }
                tokens.push_back(text.substr(i, j - i));
                i = j;
                continue;
            }
        }

        size_t j = i;
        while (j < n && !isAsciiSplitWhitespace(text[j]))
        {
            ++j;
        }
        tokens.push_back(text.substr(i, j - i));
        i = j;
    }

    return tokens;
}

SplitParticle InflectionNormalizer::stripParticle(const std::string& token)
{
    if (token.size() >= 2 &&
        (token.front() == '"' || token.front() == '\'') &&
        (token.back() == '"' || token.back() == '\''))
    {
        return SplitParticle{token, ""};
    }

    for (std::string_view p : kParticlesCompound)
    {
        if (token.size() > p.size() && endsWith(token, p))
        {
            return SplitParticle{token.substr(0, token.size() - p.size()), std::string(p)};
        }
    }

    for (std::string_view p : kParticles2)
    {
        if (token.size() > p.size() && endsWith(token, p))
        {
            return SplitParticle{token.substr(0, token.size() - p.size()), std::string(p)};
        }
    }

    for (std::string_view p : kParticles1)
    {
        if (token.size() > p.size() && endsWith(token, p))
        {
            return SplitParticle{token.substr(0, token.size() - p.size()), std::string(p)};
        }
    }

    return SplitParticle{token, ""};
}

std::optional<QuantityValue> InflectionNormalizer::splitNumberUnit(const std::string& token)
{
    size_t i = 0;
    while (i < token.size() && isAsciiDigit(token[i]))
    {
        ++i;
    }
    if (i == 0)
    {
        return std::nullopt;
    }

    if (i < token.size() && token[i] == '.')
    {
        ++i;
        const size_t fracStart = i;
        while (i < token.size() && isAsciiDigit(token[i]))
        {
            ++i;
        }
        if (i == fracStart)
        {
            return std::nullopt;
        }
    }

    const std::string number = token.substr(0, i);
    const std::string unit = token.substr(i);
    if (!isAllHangul(unit))
    {
        return std::nullopt;
    }

    return QuantityValue{number, unit};
}

std::optional<QuantityValue> InflectionNormalizer::parseQuantity(
    const std::string& token,
    const DomainSchema& schema)
{
    auto qty = splitNumberUnit(token);
    if (!qty.has_value())
    {
        return std::nullopt;
    }
    if (!schema.resolveUnitAttr(qty->unit).has_value())
    {
        return std::nullopt;
    }
    return qty;
}

std::optional<std::string> InflectionNormalizer::comparisonOp(const std::string& compNoun)
{
    if (compNoun == "이상")
    {
        return ">=";
    }
    if (compNoun == "이하")
    {
        return "<=";
    }
    if (compNoun == "초과")
    {
        return ">";
    }
    if (compNoun == "미만")
    {
        return "<";
    }
    return std::nullopt;
}

std::vector<std::string> InflectionNormalizer::jamoDistance1Candidates(
    const std::string& unknownWord,
    const std::vector<std::string>& knownWords)
{
    const std::vector<uint32_t> unknownAtoms = decomposeToJamoAtoms(unknownWord);
    std::vector<std::string> matches;
    for (const std::string& kw : knownWords)
    {
        const std::vector<uint32_t> knownAtoms = decomposeToJamoAtoms(kw);
        if (levenshteinDistance(unknownAtoms, knownAtoms) <= 1)
        {
            matches.push_back(kw);
        }
    }
    std::sort(matches.begin(), matches.end());
    matches.erase(std::unique(matches.begin(), matches.end()), matches.end());
    return matches;
}

std::string InflectionNormalizer::selectEulReul(const std::string& noun)
{
    if (endsWithHangulSyllable(noun))
    {
        return lexer::JosaRecognizer::select(noun, lexer::JosaRecognizer::JosaType::EUL_REUL);
    }
    return "을";
}

std::string InflectionNormalizer::selectRoEuro(const std::string& noun)
{
    if (endsWithHangulSyllable(noun))
    {
        return lexer::JosaRecognizer::select(noun, lexer::JosaRecognizer::JosaType::RO_EURO);
    }
    return "로";
}

bool InflectionNormalizer::isHangulSyllable(char32_t cp)
{
    return cp >= kHangulSyllableBase && cp <= kHangulSyllableEnd;
}

bool InflectionNormalizer::isAllHangul(const std::string& s)
{
    if (s.empty())
    {
        return false;
    }

    size_t i = 0;
    while (i < s.size())
    {
        char32_t cp = 0;
        size_t len = 0;
        if (!decodeCodePointAt(s, i, cp, len) || !isHangulSyllable(cp))
        {
            return false;
        }
        i += len;
    }
    return true;
}

bool InflectionNormalizer::startsWithHangul(const std::string& s)
{
    if (s.empty())
    {
        return false;
    }

    char32_t cp = 0;
    size_t len = 0;
    return decodeCodePointAt(s, 0, cp, len) && isHangulSyllable(cp);
}

bool InflectionNormalizer::isIdentifierToken(const std::string& s)
{
    if (s.empty())
    {
        return false;
    }

    size_t i = 0;
    while (i < s.size())
    {
        char32_t cp = 0;
        size_t len = 0;
        if (!decodeCodePointAt(s, i, cp, len))
        {
            return false;
        }
        if (len == 1)
        {
            if (!isAsciiAlphaNumOrUnderscore(s[i]))
            {
                return false;
            }
        }
        else if (!isHangulSyllable(cp))
        {
            return false;
        }
        i += len;
    }
    return true;
}

std::string InflectionNormalizer::trim(std::string_view s)
{
    size_t start = 0;
    while (start < s.size() && isAsciiTrimWhitespace(s[start]))
    {
        ++start;
    }
    size_t end = s.size();
    while (end > start && isAsciiTrimWhitespace(s[end - 1]))
    {
        --end;
    }
    return std::string(s.substr(start, end - start));
}

std::string InflectionNormalizer::stripTrailingDots(std::string_view s)
{
    size_t end = s.size();
    while (end > 0 && s[end - 1] == '.')
    {
        --end;
    }
    return std::string(s.substr(0, end));
}

bool InflectionNormalizer::startsWith(std::string_view s, std::string_view prefix)
{
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

bool InflectionNormalizer::endsWith(std::string_view s, std::string_view suffix)
{
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

} // namespace korean_ir
} // namespace kingsejong
