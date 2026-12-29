/**
 * @file Disambiguator.cpp
 * @brief Implementation of Layer 2 disambiguation candidate generation.
 * @author KingSejong Team
 * @date 2026-12-07
 */

#include "korean_ir/Disambiguator.h"

#include "common/UTF8Utils.h"
#include "korean_ir/InflectionNormalizer.h"
#include "korean_ir/LockEntry.h"
#include "korean_ir/Sha256.h"
#include "korean_ir/TextUtil.h"

#include <algorithm>
#include <array>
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

bool decodeLastCodePoint(std::string_view s, char32_t& outCp, size_t& outStartOffset)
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
    const std::string lastChar(s.substr(lastStart, lastLen));
    outStartOffset = lastStart;
    return common::decodeSingleUTF8Char(lastChar, outCp);
}

bool endsWithHangulSyllable(std::string_view s)
{
    char32_t cp = 0;
    size_t lastOffset = 0;
    return decodeLastCodePoint(s, cp, lastOffset) && InflectionNormalizer::isHangulSyllable(cp);
}

std::string ensureTrailingPeriod(std::string text)
{
    text = InflectionNormalizer::trim(text);
    if (!text.empty() && text.back() != '.' && text.back() != ':' &&
        text.back() != '!' && text.back() != '?')
    {
        text.push_back('.');
    }
    return text;
}

std::string joinTokens(const std::vector<std::string>& tokens, size_t from, size_t to)
{
    std::string out;
    for (size_t i = from; i < to && i < tokens.size(); ++i)
    {
        if (!out.empty())
        {
            out.push_back(' ');
        }
        out += tokens[i];
    }
    return out;
}

std::string verbLemmaToKsjName(const std::string& lemma)
{
    if (InflectionNormalizer::endsWith(lemma, "하다") && lemma.size() > std::string_view("하다").size())
    {
        return stripSuffix(lemma, "하다");
    }
    if (InflectionNormalizer::endsWith(lemma, "다") && lemma.size() > std::string_view("다").size())
    {
        return stripSuffix(lemma, "다");
    }
    return lemma;
}

std::string verbSurfaceToPreviewName(const std::string& verbTok, const DomainSchema& schema)
{
    const std::string cleanVerb = InflectionNormalizer::stripTrailingDots(verbTok);
    if (const auto entry = InflectionNormalizer::lookupInflection(cleanVerb, schema.registeredVerbs());
        entry.has_value())
    {
        return verbLemmaToKsjName(entry->lemma);
    }
    if (InflectionNormalizer::endsWith(cleanVerb, "한다") &&
        cleanVerb.size() > std::string_view("한다").size())
    {
        return stripSuffix(cleanVerb, "한다");
    }
    if (InflectionNormalizer::endsWith(cleanVerb, "다") &&
        cleanVerb.size() > std::string_view("다").size())
    {
        return stripSuffix(cleanVerb, "다");
    }
    return cleanVerb;
}

std::string simplifyCondClauseToKsj(const std::string& clause)
{
    const auto tokens = InflectionNormalizer::splitEojeols(InflectionNormalizer::trim(clause));
    if (tokens.size() == 3)
    {
        const auto sp = InflectionNormalizer::stripParticle(tokens[0]);
        if (const auto op = InflectionNormalizer::comparisonOp(tokens[2]);
            !sp.base.empty() && op.has_value())
        {
            const auto qty = InflectionNormalizer::splitNumberUnit(tokens[1]);
            const std::string rhs = qty.has_value() ? qty->number : tokens[1];
            return sp.base + " " + *op + " " + rhs;
        }
    }
    return InflectionNormalizer::trim(clause);
}

std::string stripCondSuffixForKsj(const std::string& condWithEnding)
{
    std::string trimmed = InflectionNormalizer::trim(condWithEnding);
    if (!trimmed.empty() && (trimmed.back() == ',' || trimmed.back() == ':'))
    {
        trimmed.pop_back();
    }
    std::string stem;
    if (stripAnySuffix(trimmed, {"이라면", "다면", "이면", "으면"}, stem))
    {
        return InflectionNormalizer::trim(stem);
    }
    return trimmed;
}

// ============================================================================
// Class 1: Dangling Else
// ============================================================================

std::optional<DisambiguationReport> tryAnalyzeDanglingElse(
    const std::string& originalSentence,
    const std::string& clean)
{
    const size_t condCount = countSubstring(clean, "이면") + countSubstring(clean, "다면");
    if (condCount < 2 || clean.find("아니면") == std::string::npos)
    {
        return std::nullopt;
    }

    const auto spans = whitespaceTokenSpans(clean);
    std::vector<size_t> condTokenIndices;
    std::optional<size_t> elseTokenIndex;

    for (size_t i = 0; i < spans.size(); ++i)
    {
        std::string core;
        std::string punct;
        splitTrailingPunct(std::string_view(clean).substr(spans[i].first, spans[i].second - spans[i].first),
                           core, punct);
        if (core == "아니면" || InflectionNormalizer::startsWith(core, "아니면"))
        {
            if (!elseTokenIndex.has_value())
            {
                elseTokenIndex = i;
            }
            continue;
        }
        if (InflectionNormalizer::endsWith(core, "이면") ||
            InflectionNormalizer::endsWith(core, "다면"))
        {
            condTokenIndices.push_back(i);
        }
    }

    std::string cond1 = "조건1이면";
    std::string cond2 = "조건2이면";
    std::string thenPart = "참 동작을 실행한다";
    std::string elsePart = "거짓 동작을 실행한다";

    if (condTokenIndices.size() >= 2 && elseTokenIndex.has_value() &&
        condTokenIndices[0] < condTokenIndices[1] &&
        condTokenIndices[1] < *elseTokenIndex)
    {
        const size_t c1Idx = condTokenIndices[0];
        const size_t c2Idx = condTokenIndices[1];
        const size_t eIdx = *elseTokenIndex;

        auto extractTrimmedSlice = [&](size_t startTok, size_t endTokInclusive) -> std::string {
            if (startTok > endTokInclusive || endTokInclusive >= spans.size())
            {
                return "";
            }
            std::string slice = InflectionNormalizer::trim(
                std::string_view(clean).substr(spans[startTok].first,
                                               spans[endTokInclusive].second - spans[startTok].first));
            if (!slice.empty() && (slice.back() == ',' || slice.back() == ':'))
            {
                slice.pop_back();
            }
            return InflectionNormalizer::trim(slice);
        };

        const std::string s1 = extractTrimmedSlice(0, c1Idx);
        const std::string s2 = extractTrimmedSlice(c1Idx + 1, c2Idx);
        const std::string sThen = extractTrimmedSlice(c2Idx + 1, eIdx - 1);
        const std::string sElse =
            (eIdx + 1 < spans.size()) ? extractTrimmedSlice(eIdx + 1, spans.size() - 1) : "";

        if (!s1.empty())
        {
            cond1 = s1;
        }
        if (!s2.empty())
        {
            cond2 = s2;
        }
        if (!sThen.empty())
        {
            thenPart = sThen;
        }
        if (!sElse.empty())
        {
            elsePart = sElse;
        }
    }
    else
    {
        const size_t firstIf = std::min(clean.find("이면"), clean.find("다면"));
        const size_t firstEnd = (firstIf != std::string::npos) ? firstIf + std::string_view("이면").size() : 0;
        const size_t elsePos = clean.find("아니면");
        if (firstEnd > 0 && elsePos != std::string::npos && firstEnd < elsePos)
        {
            cond1 = InflectionNormalizer::trim(std::string_view(clean).substr(0, firstEnd));
            const std::string mid = InflectionNormalizer::trim(
                std::string_view(clean).substr(firstEnd, elsePos - firstEnd));
            if (!mid.empty())
            {
                cond2 = mid;
            }
            const std::string tail = InflectionNormalizer::trim(
                std::string_view(clean).substr(elsePos + std::string_view("아니면").size()));
            if (!tail.empty())
            {
                elsePart = tail;
            }
        }
    }

    const std::string cond1Expr = simplifyCondClauseToKsj(stripCondSuffixForKsj(cond1));
    const std::string cond2Expr = simplifyCondClauseToKsj(stripCondSuffixForKsj(cond2));
    const std::string thenLine = ensureTrailingPeriod(thenPart);
    const std::string elseLine = ensureTrailingPeriod(elsePart);

    DisambiguationCandidate c1;
    c1.id = "C1";
    c1.interpretation = "안쪽 조건문에 아니면 결합 (2단 들여쓰기 블록)";
    c1.rewrittenSentence =
        "1. " + cond1 + ":\n"
        "    1. " + cond2 + ":\n"
        "        1. " + thenLine + "\n"
        "    2. 아니면:\n"
        "        1. " + elseLine;
    c1.previewKsj =
        "만약 (" + cond1Expr + ") {\n"
        "    만약 (" + cond2Expr + ") {\n"
        "        " + InflectionNormalizer::stripTrailingDots(thenLine) + "\n"
        "    } 아니면 {\n"
        "        " + InflectionNormalizer::stripTrailingDots(elseLine) + "\n"
        "    }\n"
        "}";

    DisambiguationCandidate c2;
    c2.id = "C2";
    c2.interpretation = "바깥 조건문에 아니면 결합 (1단 들여쓰기 블록)";
    c2.rewrittenSentence =
        "1. " + cond1 + ":\n"
        "    1. " + cond2 + ":\n"
        "        1. " + thenLine + "\n"
        "2. 아니면:\n"
        "    1. " + elseLine;
    c2.previewKsj =
        "만약 (" + cond1Expr + ") {\n"
        "    만약 (" + cond2Expr + ") {\n"
        "        " + InflectionNormalizer::stripTrailingDots(thenLine) + "\n"
        "    }\n"
        "} 아니면 {\n"
        "    " + InflectionNormalizer::stripTrailingDots(elseLine) + "\n"
        "}";

    DisambiguationReport report;
    report.ambiguityKind = "dangling_else";
    report.originalSentence = originalSentence;
    report.candidates = {std::move(c1), std::move(c2)};
    return report;
}

// ============================================================================
// Class 2: Mixed Boolean Precedence
// ============================================================================

struct BoolSplitResult
{
    std::vector<std::string> clauses;
    std::vector<std::string> ops; // "||" or "&&"
    bool hasOr = false;
    bool hasAnd = false;
};

bool isAndGoStem(std::string_view stem)
{
    if (InflectionNormalizer::comparisonOp(std::string(stem)).has_value())
    {
        return true;
    }
    static constexpr std::array<std::string_view, 10> kCondGoStems = {
        "비었", "받", "있", "없", "같", "다르", "크", "작", "맞", "틀리"
    };
    for (const auto s : kCondGoStems)
    {
        if (stem == s)
        {
            return true;
        }
    }
    return false;
}

BoolSplitResult splitBooleanCondition(const std::string& condRaw)
{
    BoolSplitResult out;
    const auto words = splitWhitespaceTokens(condRaw);
    std::vector<std::string> current;

    for (size_t i = 0; i < words.size(); ++i)
    {
        const std::string& w = words[i];
        if (i + 1 < words.size())
        {
            std::string stem;
            if (stripAnySuffix(w, {"이거나", "거나"}, stem) && !stem.empty())
            {
                out.hasOr = true;
                current.push_back(stem);
                out.clauses.push_back(joinTokens(current, 0, current.size()));
                out.ops.push_back("||");
                current.clear();
                continue;
            }
            if (stripAnySuffix(w, {"이고"}, stem) && !stem.empty())
            {
                out.hasAnd = true;
                current.push_back(stem);
                out.clauses.push_back(joinTokens(current, 0, current.size()));
                out.ops.push_back("&&");
                current.clear();
                continue;
            }
            if (stripAnySuffix(w, {"고"}, stem) && isAndGoStem(stem))
            {
                out.hasAnd = true;
                current.push_back(stem);
                out.clauses.push_back(joinTokens(current, 0, current.size()));
                out.ops.push_back("&&");
                current.clear();
                continue;
            }
        }
        current.push_back(w);
    }

    if (!current.empty())
    {
        out.clauses.push_back(joinTokens(current, 0, current.size()));
    }
    return out;
}

std::string attachCondConnective(const std::string& clause, const std::string& op)
{
    const std::string trimmed = InflectionNormalizer::trim(clause);
    if (op == "||")
    {
        return hasHangulCoda(trimmed) ? (trimmed + "이거나") : (trimmed + "거나");
    }
    return trimmed + "이고";
}

std::string attachImyeon(const std::string& clause)
{
    const std::string trimmed = InflectionNormalizer::trim(clause);
    return hasHangulCoda(trimmed) ? (trimmed + "이면") : (trimmed + "면");
}

std::optional<DisambiguationReport> tryAnalyzeMixedBoolean(
    const std::string& originalSentence,
    const std::string& clean)
{
    const auto spans = whitespaceTokenSpans(clean);
    std::string condRaw = clean;
    std::string consRaw;

    static constexpr std::array<std::string_view, 4> kCondEndings = {
        "이라면", "다면", "이면", "으면"
    };

    for (size_t i = 0; i < spans.size(); ++i)
    {
        const std::string tok = clean.substr(spans[i].first, spans[i].second - spans[i].first);
        const bool hasComma = !tok.empty() && tok.back() == ',';
        const std::string_view tokView =
            hasComma ? std::string_view(tok).substr(0, tok.size() - 1) : std::string_view(tok);

        for (const auto ending : kCondEndings)
        {
            if (InflectionNormalizer::endsWith(tokView, ending) &&
                (i > 0 || tokView.size() > ending.size()))
            {
                size_t condEnd = spans[i].second;
                if (hasComma && condEnd > 0)
                {
                    --condEnd;
                }
                std::string candidateCond = InflectionNormalizer::trim(
                    std::string_view(clean).substr(0, condEnd));
                std::string stripped;
                if (stripAnySuffix(candidateCond, {"이라면", "다면", "이면", "으면"}, stripped))
                {
                    condRaw = InflectionNormalizer::trim(stripped);
                }
                else
                {
                    condRaw = candidateCond;
                }
                if (i + 1 < spans.size())
                {
                    consRaw = InflectionNormalizer::trim(
                        std::string_view(clean).substr(spans[i + 1].first));
                }
                break;
            }
        }
        if (!consRaw.empty())
        {
            break;
        }
    }

    const BoolSplitResult split = splitBooleanCondition(condRaw);
    if (!split.hasOr || !split.hasAnd || split.clauses.size() < 3 || split.ops.size() < 2)
    {
        return std::nullopt;
    }

    const std::string a = split.clauses[0];
    const std::string b = split.clauses[1];
    std::string c = split.clauses[2];
    for (size_t k = 3; k < split.clauses.size(); ++k)
    {
        c = attachCondConnective(c, split.ops[k - 1]) + " " + split.clauses[k];
    }

    const std::string op1 = split.ops[0];
    const std::string op2 = split.ops[1];
    const std::string consLine = ensureTrailingPeriod(consRaw.empty() ? "실행한다" : consRaw);
    const std::string consKsj = InflectionNormalizer::stripTrailingDots(consLine);

    const std::string aKsj = simplifyCondClauseToKsj(a);
    const std::string bKsj = simplifyCondClauseToKsj(b);
    const std::string cKsj = simplifyCondClauseToKsj(c);

    DisambiguationCandidate c1;
    c1.id = "C1";
    c1.interpretation = "(A " + op1 + " B) " + op2 + " C 결합 (앞의 두 조건을 먼저 묶음)";
    if (op1 == "||" && op2 == "&&")
    {
        c1.rewrittenSentence =
            "1. " + attachCondConnective(a, "||") + " " + attachImyeon(b) + ":\n"
            "    1. " + attachImyeon(c) + " " + consLine;
    }
    else
    {
        c1.rewrittenSentence =
            "1. " + attachCondConnective(a, "&&") + " " + attachImyeon(b) + " " + consLine + "\n"
            "2. 아니면:\n"
            "    1. " + attachImyeon(c) + " " + consLine;
    }
    c1.previewKsj =
        "만약 (((" + aKsj + ") " + op1 + " (" + bKsj + ")) " + op2 + " (" + cKsj + ")) {\n"
        "    " + consKsj + "\n"
        "}";

    DisambiguationCandidate c2;
    c2.id = "C2";
    c2.interpretation = "A " + op1 + " (B " + op2 + " C) 결합 (뒤의 두 조건을 먼저 묶음)";
    if (op1 == "||" && op2 == "&&")
    {
        c2.rewrittenSentence =
            "1. " + attachImyeon(a) + " " + consLine + "\n"
            "2. 아니면:\n"
            "    1. " + attachCondConnective(b, "&&") + " " + attachImyeon(c) + " " + consLine;
    }
    else
    {
        c2.rewrittenSentence =
            "1. " + attachImyeon(a) + ":\n"
            "    1. " + attachCondConnective(b, "||") + " " + attachImyeon(c) + " " + consLine;
    }
    c2.previewKsj =
        "만약 ((" + aKsj + ") " + op1 + " ((" + bKsj + ") " + op2 + " (" + cKsj + "))) {\n"
        "    " + consKsj + "\n"
        "}";

    DisambiguationReport report;
    report.ambiguityKind = "mixed_boolean";
    report.originalSentence = originalSentence;
    report.candidates = {std::move(c1), std::move(c2)};
    return report;
}

// ============================================================================
// Class 3: Structural Attachment
// ============================================================================

bool matchesAdnominalModifier(
    const std::string& token,
    const DomainSchema& schema,
    std::string& outStem)
{
    if (stripAnySuffix(token, {"는", "은", "ㄴ"}, outStem) &&
        InflectionNormalizer::isAllHangul(outStem))
    {
        return true;
    }

    if (!InflectionNormalizer::isAllHangul(token) ||
        common::countUTF8Characters(token) < 2 ||
        InflectionNormalizer::comparisonOp(token).has_value() ||
        schema.findEntity(token) != nullptr)
    {
        return false;
    }

    char32_t lastCp = 0;
    size_t lastOffset = 0;
    if (!decodeLastCodePoint(token, lastCp, lastOffset))
    {
        return false;
    }
    const auto jamo = InflectionNormalizer::decomposeSyllable(lastCp);
    if (!jamo.has_value() || jamo->jong != 4u)
    {
        return false;
    }
    HangulJamo openJamo = *jamo;
    openJamo.jong = 0;
    outStem = token.substr(0, lastOffset) + InflectionNormalizer::composeSyllable(openJamo);
    return !outStem.empty();
}

std::optional<DisambiguationReport> tryAnalyzeAttachment(
    const std::string& originalSentence,
    const std::string& clean,
    const DomainSchema& schema)
{
    const auto words = splitWhitespaceTokens(clean);
    if (words.size() < 4)
    {
        return std::nullopt;
    }

    for (size_t i = 0; i + 3 < words.size(); ++i)
    {
        std::string np1;
        std::string np1Part;
        if (!stripAnySuffix(words[i], {"이", "가"}, np1, &np1Part) ||
            !endsWithHangulSyllable(np1))
        {
            continue;
        }

        std::string adnStem;
        if (!matchesAdnominalModifier(words[i + 1], schema, adnStem))
        {
            continue;
        }

        if (!InflectionNormalizer::endsWith(words[i + 2], "의") ||
            words[i + 2].size() <= std::string_view("의").size())
        {
            continue;
        }
        const std::string np2 = stripSuffix(words[i + 2], "의");
        if (!InflectionNormalizer::isAllHangul(np2))
        {
            continue;
        }

        if (!InflectionNormalizer::startsWithHangul(words[i + 3]))
        {
            continue;
        }

        const SplitParticle np3Split = InflectionNormalizer::stripParticle(words[i + 3]);
        const std::string np3 = np3Split.base.empty() ? words[i + 3] : np3Split.base;
        const std::string tail = (i + 4 < words.size())
            ? joinTokens(words, i + 4, words.size())
            : "출력한다";
        const std::string mainVerb = (i + 4 < words.size()) ? words.back() : "출력한다";
        const std::string ksjVerb = verbSurfaceToPreviewName(mainVerb, schema);
        const std::string relLabel = (adnStem == "좋아하") ? "선호" : adnStem;

        DisambiguationCandidate c1;
        c1.id = "C1";
        c1.interpretation =
            np1 + np1Part + " (" + np2 + "의 " + np3 + ")" +
            InflectionNormalizer::selectEulReul(np3) + " 수식함";
        c1.rewrittenSentence =
            np2 + "의 " + np3 + " 중 " + np1 + np1Part + " " + words[i + 1] +
            " 대상을 " + ensureTrailingPeriod(tail);
        c1.previewKsj = ksjVerb + "(" + np2 + "_" + np3 + ")";

        DisambiguationCandidate c2;
        c2.id = "C2";
        c2.interpretation =
            "(" + np1 + np1Part + " " + words[i + 1] + " " + np2 + ")의 " + np3;
        c2.rewrittenSentence =
            np1 + np1Part + " " + words[i + 1] + " " + np2 +
            InflectionNormalizer::selectEulReul(np2) + " 먼저 구하고, 그 사람의 " +
            np3 + InflectionNormalizer::selectEulReul(np3) + " " +
            ensureTrailingPeriod(tail);
        c2.previewKsj =
            ksjVerb + "(" + np1 + "_" + relLabel + "_" + np2 + "_" + np3 + ")";

        DisambiguationReport report;
        report.ambiguityKind = "attachment";
        report.originalSentence = originalSentence;
        report.candidates = {std::move(c1), std::move(c2)};
        return report;
    }

    return std::nullopt;
}

// ============================================================================
// Class 4: Negation Scope
// ============================================================================

std::string toFinalAffirmativeVerb(const std::string& goToken, const DomainSchema& schema, std::string& outNoun)
{
    if (const auto entry = InflectionNormalizer::lookupInflection(goToken, schema.registeredVerbs());
        entry.has_value())
    {
        if (InflectionNormalizer::endsWith(entry->lemma, "하다") &&
            entry->lemma.size() > std::string_view("하다").size())
        {
            outNoun = stripSuffix(entry->lemma, "하다");
            return outNoun + "한다";
        }
        if (InflectionNormalizer::endsWith(entry->lemma, "다") &&
            entry->lemma.size() > std::string_view("다").size())
        {
            outNoun = stripSuffix(entry->lemma, "다");
            return entry->lemma;
        }
    }

    const std::string v1Stem = stripSuffix(goToken, "고");
    if (InflectionNormalizer::endsWith(v1Stem, "하") &&
        v1Stem.size() > std::string_view("하").size())
    {
        outNoun = stripSuffix(v1Stem, "하");
        return outNoun + "한다";
    }
    outNoun = v1Stem;
    return v1Stem + "다";
}

std::string extractJiVerbNoun(const std::string& jiToken)
{
    const std::string base = stripSuffix(jiToken, "지");
    if (InflectionNormalizer::endsWith(base, "하") &&
        base.size() > std::string_view("하").size())
    {
        return stripSuffix(base, "하");
    }
    return base;
}

std::optional<DisambiguationReport> tryAnalyzeNegationScope(
    const std::string& originalSentence,
    const std::string& clean,
    const DomainSchema& schema)
{
    const auto words = splitWhitespaceTokens(clean);
    for (size_t i = 0; i + 2 < words.size(); ++i)
    {
        if (!InflectionNormalizer::endsWith(words[i], "고") ||
            words[i].size() <= std::string_view("고").size())
        {
            continue;
        }
        const std::string v1Stem = stripSuffix(words[i], "고");
        if (!endsWithHangulSyllable(v1Stem) || v1Stem == "이" ||
            InflectionNormalizer::endsWith(words[i], "이고"))
        {
            continue;
        }

        for (size_t j = i + 1; j + 1 < words.size(); ++j)
        {
            if (InflectionNormalizer::endsWith(words[j], "지") &&
                words[j].size() > std::string_view("지").size() &&
                InflectionNormalizer::startsWith(words[j + 1], "않"))
            {
                std::string v1Noun;
                const std::string v1Final = toFinalAffirmativeVerb(words[i], schema, v1Noun);
                const std::string v2Noun = extractJiVerbNoun(words[j]);
                const std::string prefix = joinTokens(words, 0, i);

                std::string prefixGen = prefix;
                if (i == 1)
                {
                    const auto sp = InflectionNormalizer::stripParticle(words[0]);
                    if (!sp.base.empty() && (sp.particle == "을" || sp.particle == "를"))
                    {
                        prefixGen = sp.base + "의";
                    }
                }

                const std::string c1Clause = prefix.empty() ? v1Final : (prefix + " " + v1Final);

                DisambiguationCandidate c1;
                c1.id = "C1";
                c1.interpretation =
                    "뒤 절만 부정 (" + v1Noun + selectEunNeun(v1Noun) +
                    " 실행하고 " + v2Noun + selectEunNeun(v2Noun) + " 생략)";
                c1.rewrittenSentence = c1Clause + ". (" + v2Noun + " 생략)";
                c1.previewKsj = c1Clause;

                DisambiguationCandidate c2;
                c2.id = "C2";
                c2.interpretation =
                    "전체 절 부정 (" + v1Noun + selectGwaWa(v1Noun) + " " + v2Noun + " 모두 실행하지 않음)";
                c2.rewrittenSentence =
                    (prefixGen.empty() ? "" : prefixGen + " ") +
                    v1Noun + selectGwaWa(v1Noun) + " " +
                    v2Noun + InflectionNormalizer::selectEulReul(v2Noun) + " 모두 건너뛴다.";
                c2.previewKsj = "# " + v1Noun + " 및 " + v2Noun + " 모두 생략";

                DisambiguationReport report;
                report.ambiguityKind = "negation_scope";
                report.originalSentence = originalSentence;
                report.candidates = {std::move(c1), std::move(c2)};
                return report;
            }
        }
    }

    return std::nullopt;
}

// ============================================================================
// Class 5: Ambiguous Schema Attribute
// ============================================================================

std::optional<DisambiguationReport> tryAnalyzeAmbiguousAttr(
    const std::string& originalSentence,
    const std::string& clean,
    const DomainSchema& schema)
{
    const auto spans = whitespaceTokenSpans(clean);
    if (spans.size() < 2)
    {
        return std::nullopt;
    }

    const bool hadTrailingDot =
        !InflectionNormalizer::trim(originalSentence).empty() &&
        InflectionNormalizer::trim(originalSentence).back() == '.';

    for (size_t i = 0; i + 1 < spans.size(); ++i)
    {
        const std::string ownerTok = clean.substr(spans[i].first, spans[i].second - spans[i].first);
        if (!InflectionNormalizer::endsWith(ownerTok, "의") ||
            ownerTok.size() <= std::string_view("의").size())
        {
            continue;
        }
        const std::string ownerStem = stripSuffix(ownerTok, "의");
        if (!endsWithHangulSyllable(ownerStem) &&
            !InflectionNormalizer::isIdentifierToken(ownerStem))
        {
            continue;
        }

        const std::string attrTok =
            clean.substr(spans[i + 1].first, spans[i + 1].second - spans[i + 1].first);
        std::string core;
        std::string punct;
        splitTrailingPunct(attrTok, core, punct);
        const SplitParticle sp = InflectionNormalizer::stripParticle(core);
        const auto candidatesOpt = schema.findAmbiguousAttr(sp.base);
        if (!candidatesOpt.has_value() || candidatesOpt->size() < 2)
        {
            continue;
        }

        const std::string lastTok = clean.substr(spans.back().first, spans.back().second - spans.back().first);
        std::string lastCore;
        std::string lastPunct;
        splitTrailingPunct(lastTok, lastCore, lastPunct);
        const bool hasKnownFinalVerb =
            InflectionNormalizer::lookupInflection(lastCore, schema.registeredVerbs()).has_value();
        const std::string ksjVerb =
            hasKnownFinalVerb ? verbSurfaceToPreviewName(lastCore, schema) : "";

        DisambiguationReport report;
        report.ambiguityKind = "ambiguous_attr";
        report.originalSentence = originalSentence;

        for (size_t idx = 0; idx < candidatesOpt->size(); ++idx)
        {
            const std::string& candAttr = (*candidatesOpt)[idx];
            const std::string newParticle = adjustParticleForStem(candAttr, sp.particle);
            const std::string replacement = candAttr + newParticle + punct;

            std::string rewritten =
                clean.substr(0, spans[i + 1].first) +
                replacement +
                clean.substr(spans[i + 1].second);
            if (hadTrailingDot)
            {
                rewritten = ensureTrailingPeriod(rewritten);
            }

            DisambiguationCandidate cand;
            cand.id = "C" + std::to_string(idx + 1);
            cand.interpretation =
                ownerStem + "의 모호한 속성 '" + sp.base + "'을(를) '" + candAttr + "'(으)로 구체화";
            cand.rewrittenSentence = std::move(rewritten);
            const std::string attrAccess = ownerStem + "[\"" + candAttr + "\"]";
            cand.previewKsj =
                ksjVerb.empty() ? attrAccess : (ksjVerb + "(" + attrAccess + ")");
            report.candidates.push_back(std::move(cand));
        }

        return report;
    }

    return std::nullopt;
}

// ============================================================================
// Class 6: Topic Collision
// ============================================================================

bool entityMatchesSlotType(
    const EntityDef* entity,
    const CompoundFrame& frame,
    const std::string& slotName)
{
    if (entity == nullptr)
    {
        return false;
    }
    const auto it = frame.slotTypes.find(slotName);
    if (it == frame.slotTypes.end() || it->second.empty())
    {
        return true;
    }
    return entity->type == it->second;
}

bool frameSupportsTopicSwap(
    const CompoundFrame& frame,
    const EntityDef* entT,
    const EntityDef* entOther)
{
    if (frame.slots.size() < 2)
    {
        return false;
    }

    std::vector<std::string> subjectSlots;
    std::vector<std::string> objectSlots;
    for (const auto& [slotName, particles] : frame.slots)
    {
        const bool acceptsSubj =
            std::find(particles.begin(), particles.end(), "이") != particles.end() ||
            std::find(particles.begin(), particles.end(), "가") != particles.end() ||
            std::find(particles.begin(), particles.end(), "은") != particles.end() ||
            std::find(particles.begin(), particles.end(), "는") != particles.end();
        const bool acceptsObj =
            std::find(particles.begin(), particles.end(), "을") != particles.end() ||
            std::find(particles.begin(), particles.end(), "를") != particles.end();
        if (acceptsSubj)
        {
            subjectSlots.push_back(slotName);
        }
        if (acceptsObj)
        {
            objectSlots.push_back(slotName);
        }
    }

    for (const auto& sSubj : subjectSlots)
    {
        for (const auto& sObj : objectSlots)
        {
            if (sSubj == sObj)
            {
                continue;
            }
            if (entityMatchesSlotType(entT, frame, sSubj) &&
                entityMatchesSlotType(entOther, frame, sObj) &&
                entityMatchesSlotType(entOther, frame, sSubj) &&
                entityMatchesSlotType(entT, frame, sObj))
            {
                return true;
            }
        }
    }
    return false;
}

std::string renderSimpleCall(
    const CompoundFrame* frame,
    const std::string& verbTok,
    const DomainSchema& schema,
    const std::string& subj,
    const std::string& obj)
{
    if (frame != nullptr && !frame->callTemplate.empty())
    {
        std::string subjSlot = "agent";
        std::string objSlot = "patient";
        for (const auto& [slotName, particles] : frame->slots)
        {
            const bool acceptsSubj =
                std::find(particles.begin(), particles.end(), "이") != particles.end() ||
                std::find(particles.begin(), particles.end(), "가") != particles.end();
            const bool acceptsObj =
                std::find(particles.begin(), particles.end(), "을") != particles.end() ||
                std::find(particles.begin(), particles.end(), "를") != particles.end();
            if (acceptsSubj)
            {
                subjSlot = slotName;
            }
            if (acceptsObj)
            {
                objSlot = slotName;
            }
        }
        std::string rendered = frame->callTemplate;
        auto replaceAll = [&](const std::string& key, const std::string& val) {
            const std::string needle = "{" + key + "}";
            size_t pos = 0;
            while ((pos = rendered.find(needle, pos)) != std::string::npos)
            {
                rendered.replace(pos, needle.size(), val);
                pos += val.size();
            }
        };
        replaceAll(subjSlot, subj);
        replaceAll(objSlot, obj);
        if (rendered.find('{') == std::string::npos)
        {
            return rendered;
        }
    }
    return verbSurfaceToPreviewName(verbTok, schema) + "(" + subj + ", " + obj + ")";
}

std::optional<DisambiguationReport> tryAnalyzeTopicCollision(
    const std::string& originalSentence,
    const std::string& clean,
    const DomainSchema& schema)
{
    const auto words = splitWhitespaceTokens(clean);
    if (words.size() < 3)
    {
        return std::nullopt;
    }

    const std::string& verbTok = words.back();
    const auto verbEntry = InflectionNormalizer::lookupInflection(verbTok, schema.registeredVerbs());
    if (!verbEntry.has_value())
    {
        return std::nullopt;
    }

    std::optional<size_t> topicIdx;
    std::string topicBase;
    for (size_t i = 0; i + 1 < words.size(); ++i)
    {
        const SplitParticle sp = InflectionNormalizer::stripParticle(words[i]);
        if (!sp.base.empty() && (sp.particle == "은" || sp.particle == "는"))
        {
            topicIdx = i;
            topicBase = sp.base;
            break;
        }
    }
    if (!topicIdx.has_value())
    {
        return std::nullopt;
    }

    std::string otherBase;
    for (size_t i = 0; i + 1 < words.size(); ++i)
    {
        if (i == *topicIdx)
        {
            continue;
        }
        const SplitParticle sp = InflectionNormalizer::stripParticle(words[i]);
        if (!sp.base.empty() &&
            (sp.particle == "을" || sp.particle == "를" ||
             sp.particle == "이" || sp.particle == "가"))
        {
            otherBase = sp.base;
            break;
        }
    }
    if (otherBase.empty() || otherBase == topicBase)
    {
        return std::nullopt;
    }

    const EntityDef* entT = schema.findEntity(topicBase);
    const EntityDef* entOther = schema.findEntity(otherBase);
    if (entT == nullptr || entOther == nullptr)
    {
        return std::nullopt;
    }

    const CompoundFrame* matchedFrame = nullptr;
    for (const auto& frame : schema.frames())
    {
        if (frame.verb == verbEntry->lemma &&
            (entT->type == entOther->type || !frame.slotTypes.empty()) &&
            frameSupportsTopicSwap(frame, entT, entOther))
        {
            matchedFrame = &frame;
            break;
        }
    }
    if (matchedFrame == nullptr)
    {
        return std::nullopt;
    }

    DisambiguationCandidate c1;
    c1.id = "C1";
    c1.interpretation =
        topicBase + selectIGa(topicBase) + " 주체(이/가), " +
        otherBase + selectIGa(otherBase) + " 대상(을/를)";
    c1.rewrittenSentence =
        topicBase + selectIGa(topicBase) + " " +
        otherBase + InflectionNormalizer::selectEulReul(otherBase) + " " +
        verbTok + ".";
    c1.previewKsj = renderSimpleCall(matchedFrame, verbTok, schema, topicBase, otherBase);

    DisambiguationCandidate c2;
    c2.id = "C2";
    c2.interpretation =
        topicBase + selectIGa(topicBase) + " 대상(을/를), " +
        otherBase + selectIGa(otherBase) + " 주체(이/가)";
    c2.rewrittenSentence =
        otherBase + selectIGa(otherBase) + " " +
        topicBase + InflectionNormalizer::selectEulReul(topicBase) + " " +
        verbTok + ".";
    c2.previewKsj = renderSimpleCall(matchedFrame, verbTok, schema, otherBase, topicBase);

    DisambiguationReport report;
    report.ambiguityKind = "topic_collision";
    report.originalSentence = originalSentence;
    report.candidates = {std::move(c1), std::move(c2)};
    return report;
}

} // namespace

// ============================================================================
// Disambiguator Public Methods
// ============================================================================

std::optional<DisambiguationReport> Disambiguator::analyze(
    const std::string& sentence,
    const DomainSchema& schema,
    const DiscourseContext& discourse)
{
    (void)discourse;
    const std::string trimmed = InflectionNormalizer::trim(sentence);
    const std::string clean = InflectionNormalizer::stripTrailingDots(trimmed);
    if (clean.empty())
    {
        return std::nullopt;
    }

    if (auto report = tryAnalyzeDanglingElse(sentence, clean); report.has_value())
    {
        return report;
    }
    if (auto report = tryAnalyzeMixedBoolean(sentence, clean); report.has_value())
    {
        return report;
    }
    if (auto report = tryAnalyzeAttachment(sentence, clean, schema); report.has_value())
    {
        return report;
    }
    if (auto report = tryAnalyzeNegationScope(sentence, clean, schema); report.has_value())
    {
        return report;
    }
    if (auto report = tryAnalyzeAmbiguousAttr(sentence, clean, schema); report.has_value())
    {
        return report;
    }
    if (auto report = tryAnalyzeTopicCollision(sentence, clean, schema); report.has_value())
    {
        return report;
    }

    return std::nullopt;
}

nlohmann::json Disambiguator::reportToJson(const DisambiguationReport& report)
{
    nlohmann::json candidatesJson = nlohmann::json::array();
    for (const auto& c : report.candidates)
    {
        candidatesJson.push_back({
            {"id", c.id},
            {"interpretation", c.interpretation},
            {"rewritten_sentence", c.rewrittenSentence},
            {"preview_ksj", c.previewKsj},
        });
    }

    return nlohmann::json{
        {"ambiguity_kind", report.ambiguityKind},
        {"original_sentence", report.originalSentence},
        {"candidates", std::move(candidatesJson)},
    };
}

LockEntry Disambiguator::createApprovedLockEntry(
    std::string_view rawSource,
    std::string approvedKsj,
    bool traceWorkflow,
    std::string schemaVersion)
{
    LockEntry entry;
    entry.schemaVersion = std::move(schemaVersion);
    entry.sourceSha256 = sha256Hex(rawSource);
    entry.deterministic = true;
    entry.traceWorkflow = traceWorkflow;
    entry.loweredKsj = std::move(approvedKsj);
    return entry;
}

} // namespace korean_ir
} // namespace kingsejong
