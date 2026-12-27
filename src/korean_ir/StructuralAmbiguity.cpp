/**
 * @file StructuralAmbiguity.cpp
 * @brief Zero-Guessing structural and schema ambiguity pre-checks for the Controlled Procedural Korean compiler.
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "korean_ir/KoreanIRCompiler.h"

#include "common/UTF8Utils.h"
#include "korean_ir/CompilerInternal.h"
#include "korean_ir/TextUtil.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace kingsejong {
namespace korean_ir {

using namespace detail;

namespace {

bool isAsciiWordChar(char c)
{
    return (c >= 'a' && c <= 'z') ||
           (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') ||
           c == '_';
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

} // namespace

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

} // namespace korean_ir
} // namespace kingsejong
