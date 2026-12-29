/**
 * @file SentenceCompiler.cpp
 * @brief Sentence-level lowering for the Controlled Procedural Korean compiler.
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "korean_ir/KoreanIRCompiler.h"

#include "korean_ir/CompilerInternal.h"
#include "korean_ir/TextUtil.h"

#include <algorithm>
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

namespace {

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

} // namespace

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

} // namespace korean_ir
} // namespace kingsejong
