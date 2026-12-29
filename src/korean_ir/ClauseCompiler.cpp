/**
 * @file ClauseCompiler.cpp
 * @brief Verbal clause chain and single-clause lowering for the Controlled Procedural Korean compiler.
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "korean_ir/KoreanIRCompiler.h"

#include "korean_ir/CompilerInternal.h"
#include "korean_ir/TextUtil.h"

#include <algorithm>
#include <cstddef>
#include <map>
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

} // namespace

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
