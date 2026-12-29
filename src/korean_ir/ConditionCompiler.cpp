/**
 * @file ConditionCompiler.cpp
 * @brief Conditional clause parsing and normalization for the Controlled Procedural Korean compiler.
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "korean_ir/KoreanIRCompiler.h"

#include "common/UTF8Utils.h"
#include "korean_ir/CompilerInternal.h"
#include "korean_ir/TextUtil.h"

#include <cstddef>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kingsejong {
namespace korean_ir {

using namespace detail;

namespace detail {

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

} // namespace detail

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

} // namespace korean_ir
} // namespace kingsejong
