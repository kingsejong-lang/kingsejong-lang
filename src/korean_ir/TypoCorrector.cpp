/**
 * @file TypoCorrector.cpp
 * @brief Implementation of the 5-stage Korean typo corrector.
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "korean_ir/TypoCorrector.h"

#include "common/UTF8Utils.h"
#include "korean_ir/InflectionNormalizer.h"
#include "korean_ir/TextUtil.h"

#include <algorithm>
#include <array>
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

// ============================================================================
// TypoCorrector Helpers
// ============================================================================

struct CandidateCollector
{
    std::vector<std::string> candidates;
    std::set<std::string> seen;
    std::vector<std::string> reasons;
    std::set<std::string> seenReasons;

    void add(const std::string& cand, const std::string& reason)
    {
        if (cand.empty())
        {
            return;
        }
        if (seen.insert(cand).second)
        {
            candidates.push_back(cand);
        }
        if (!reason.empty() && seenReasons.insert(reason).second)
        {
            reasons.push_back(reason);
        }
    }

    std::string combinedReason() const
    {
        std::string out;
        for (size_t i = 0; i < reasons.size(); ++i)
        {
            if (i > 0)
            {
                out += "+";
            }
            out += reasons[i];
        }
        return out;
    }
};

void collectCandidatesFromWordList(
    const std::string& token,
    const std::vector<std::string>& knownWords,
    CandidateCollector& collector)
{
    for (const auto& c : InflectionNormalizer::jamoDistance1Candidates(token, knownWords))
    {
        collector.add(c, "jamo_dist_1");
    }

    const std::string targetPhonetic = InflectionNormalizer::normalizeStandardPronunciation(token);
    if (!targetPhonetic.empty())
    {
        for (const auto& kw : knownWords)
        {
            if (InflectionNormalizer::normalizeStandardPronunciation(kw) == targetPhonetic)
            {
                collector.add(kw, "phonetic");
            }
        }
    }

    for (const auto& c : InflectionNormalizer::dubeolsikAdjacentCandidates(token, knownWords))
    {
        collector.add(c, "dubeolsik");
    }
}

bool frameCoversNonTopicParticles(
    const CompoundFrame& frame,
    const std::vector<std::string>& nonTopicParticles)
{
    for (const auto& p : nonTopicParticles)
    {
        bool accepted = false;
        for (const auto& [slotName, allowed] : frame.slots)
        {
            (void)slotName;
            if (std::find(allowed.begin(), allowed.end(), p) != allowed.end())
            {
                accepted = true;
                break;
            }
        }
        if (!accepted)
        {
            return false;
        }
    }
    return true;
}

bool candidateMatchesParticleAgreement(const std::string& cand, const std::string& particle)
{
    if (particle.empty())
    {
        return true;
    }
    if (particle == "을" || particle == "를")
    {
        return InflectionNormalizer::selectEulReul(cand) == particle;
    }
    if (particle == "로" || particle == "으로")
    {
        return InflectionNormalizer::selectRoEuro(cand) == particle;
    }
    if (particle == "이" || particle == "가")
    {
        return selectIGa(cand) == particle;
    }
    if (particle == "은" || particle == "는")
    {
        return selectEunNeun(cand) == particle;
    }
    if (particle == "과" || particle == "와")
    {
        return selectGwaWa(cand) == particle;
    }
    return true;
}

std::string formatCandidateList(const std::vector<std::string>& candidates)
{
    std::string out = "[";
    for (size_t i = 0; i < candidates.size(); ++i)
    {
        if (i > 0)
        {
            out += ", ";
        }
        out += candidates[i];
    }
    out += "]";
    return out;
}

// ============================================================================
// Document Line Splitting & List Parsing for fixDocument
// ============================================================================

struct DocumentLine
{
    std::string text;
    std::string ending;
};

std::vector<DocumentLine> splitDocumentLines(const std::string& doc)
{
    std::vector<DocumentLine> lines;
    size_t pos = 0;
    while (pos < doc.size())
    {
        const size_t nl = doc.find('\n', pos);
        if (nl == std::string::npos)
        {
            lines.push_back({doc.substr(pos), ""});
            break;
        }
        if (nl > pos && doc[nl - 1] == '\r')
        {
            lines.push_back({doc.substr(pos, nl - 1 - pos), "\r\n"});
        }
        else
        {
            lines.push_back({doc.substr(pos, nl - pos), "\n"});
        }
        pos = nl + 1;
    }
    if (doc.empty())
    {
        lines.clear();
    }
    return lines;
}

std::string joinDocumentLines(const std::vector<DocumentLine>& lines)
{
    std::string out;
    for (const auto& line : lines)
    {
        out += line.text;
        out += line.ending;
    }
    return out;
}

bool parseListPrefixAndStmt(
    const std::string& raw,
    std::string& outPrefix,
    std::string& outStmt)
{
    size_t i = 0;
    while (i < raw.size() && isAsciiSpace(raw[i]))
    {
        ++i;
    }
    if (i >= raw.size())
    {
        return false;
    }
    if (raw[i] == '-')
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
    outPrefix = raw.substr(0, i);
    outStmt = raw.substr(i);
    return !InflectionNormalizer::trim(outStmt).empty();
}

bool isSkipIdentifierToken(const std::string& base, const std::set<std::string>& knownIdentifiers)
{
    if (base.empty())
    {
        return true;
    }
    if (base.front() == '"' || base.front() == '\'' || base.front() == '[')
    {
        return true;
    }
    if (isNumberToken(base) || InflectionNormalizer::splitNumberUnit(base).has_value())
    {
        return true;
    }
    if (!InflectionNormalizer::isIdentifierToken(base))
    {
        return true;
    }
    if (InflectionNormalizer::comparisonOp(base).has_value())
    {
        return true;
    }
    // Skip nominalized verbs ending in `-기` (e.g. 만들기, 더하기, 제곱하기)
    if (InflectionNormalizer::endsWith(base, "기") &&
        base.size() > std::string_view("기").size())
    {
        return true;
    }
    // Skip auxiliary particle forms like `<ident>만`, `<ident>도`, `<ident>인`
    for (const std::string_view aux : {"만", "도", "인"})
    {
        if (base.size() > aux.size() && InflectionNormalizer::endsWith(base, aux))
        {
            const std::string stem = stripSuffix(base, aux);
            if (knownIdentifiers.count(stem) > 0 ||
                InflectionNormalizer::comparisonOp(stem).has_value())
            {
                return true;
            }
        }
    }
    static constexpr std::array<std::string_view, 21> kKeywords = {
        "그", "결과", "모두", "각각", "가지고", "있다", "아니면",
        "모든", "이것", "저것", "것", "대상",
        "중", "동안", "될", "때까지", "인", "한", "두", "세", "네"
    };
    for (const auto kw : kKeywords)
    {
        if (base == kw)
        {
            return true;
        }
    }
    return false;
}

void seedIdentifiersFromCodeLine(
    const std::string& trimmed,
    std::set<std::string>& knownIdentifiers)
{
    const size_t eqPos = trimmed.find('=');
    if (eqPos != std::string::npos &&
        (eqPos + 1 >= trimmed.size() || trimmed[eqPos + 1] != '='))
    {
        const std::string lhs = InflectionNormalizer::trim(std::string_view(trimmed).substr(0, eqPos));
        if (InflectionNormalizer::isIdentifierToken(lhs))
        {
            knownIdentifiers.insert(lhs);
        }
    }
}

void seedIdentifiersFromProcHeader(
    const std::string& trimmed,
    std::set<std::string>& knownIdentifiers)
{
    const auto words = splitWhitespaceTokens(trimmed);
    if (words.size() == 3 && InflectionNormalizer::endsWith(words[0], "의"))
    {
        const std::string obj = stripSuffix(words[0], "의");
        const SplitParticle param = InflectionNormalizer::stripParticle(words[1]);
        if (InflectionNormalizer::isIdentifierToken(obj))
        {
            knownIdentifiers.insert(obj);
        }
        if (InflectionNormalizer::isIdentifierToken(param.base))
        {
            knownIdentifiers.insert(param.base);
        }
    }
}

struct SpanReplacement
{
    size_t start = 0;
    size_t end = 0;
    std::string replacement;
};

std::string applySpanReplacements(
    const std::string& text,
    std::vector<SpanReplacement> replacements)
{
    if (replacements.empty())
    {
        return text;
    }
    std::sort(replacements.begin(), replacements.end(), [](const SpanReplacement& a, const SpanReplacement& b) {
        return a.start < b.start;
    });

    std::string out;
    size_t cursor = 0;
    for (const auto& rep : replacements)
    {
        if (rep.start < cursor || rep.end > text.size())
        {
            continue;
        }
        out.append(text, cursor, rep.start - cursor);
        out += rep.replacement;
        cursor = rep.end;
    }
    out.append(text, cursor, text.size() - cursor);
    return out;
}

bool tryHandleAssignmentDefinition(
    const std::string& stmt,
    size_t lineNo,
    std::set<std::string>& knownIdentifiers,
    DocumentFixResult& result)
{
    const std::string trimmed = InflectionNormalizer::trim(stmt);
    const std::string clean = InflectionNormalizer::stripTrailingDots(trimmed);
    const auto words = splitWhitespaceTokens(clean);
    if (words.size() < 2 || !InflectionNormalizer::endsWith(clean, "이다"))
    {
        return false;
    }

    for (size_t i = 0; i + 1 < words.size(); ++i)
    {
        std::string particle;
        if (InflectionNormalizer::endsWith(words[i], "은") &&
            words[i].size() > std::string_view("은").size())
        {
            particle = "은";
        }
        else if (InflectionNormalizer::endsWith(words[i], "는") &&
                 words[i].size() > std::string_view("는").size())
        {
            particle = "는";
        }
        else
        {
            continue;
        }

        const std::string declIdent = stripSuffix(words[i], particle);
        if (i == 0 || (i == 1 && InflectionNormalizer::endsWith(words[0], "의")))
        {
            const TypoResolution res = TypoCorrector::resolveIdentifier(
                declIdent, particle, knownIdentifiers, /*isDefinitionSite=*/true);
            if (res.decision == TypoDecision::BLOCKED_DEFINITION)
            {
                result.warnings.push_back(
                    "Line " + std::to_string(lineNo) +
                    ": definition site '" + declIdent + "' is close to known identifier(s) " +
                    formatCandidateList(res.candidates) + "; not auto-modified.");
            }
            if (InflectionNormalizer::isIdentifierToken(declIdent))
            {
                knownIdentifiers.insert(declIdent);
            }
        }
        return true;
    }
    return false;
}

std::vector<std::pair<size_t, size_t>> eojeolSpans(std::string_view text)
{
    std::vector<std::pair<size_t, size_t>> spans;
    size_t i = 0;
    const size_t n = text.size();
    while (i < n)
    {
        while (i < n && isAsciiSpace(text[i]))
        {
            ++i;
        }
        if (i >= n)
        {
            break;
        }
        const size_t start = i;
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
                    const size_t len = common::getUTF8CharLength(static_cast<unsigned char>(text[j]));
                    if (len == 0 || j + len > n)
                    {
                        break;
                    }
                    char32_t cp = 0;
                    const std::string chStr(text.substr(j, len));
                    if (common::decodeSingleUTF8Char(chStr, cp) &&
                        InflectionNormalizer::isHangulSyllable(cp))
                    {
                        j += len;
                    }
                    else
                    {
                        break;
                    }
                }
                spans.emplace_back(start, j);
                i = j;
                continue;
            }
        }
        while (i < n && !isAsciiSpace(text[i]))
        {
            ++i;
        }
        spans.emplace_back(start, i);
    }
    return spans;
}

bool looksLikeIntermediateVerb(
    const std::string& tok,
    const DomainSchema& schema,
    const std::set<std::string>& knownIdentifiers)
{
    if (InflectionNormalizer::lookupInflection(tok, schema.registeredVerbs()).has_value())
    {
        return true;
    }
    const SplitParticle sp = InflectionNormalizer::stripParticle(tok);
    if (!sp.particle.empty() || knownIdentifiers.count(tok) > 0 ||
        InflectionNormalizer::comparisonOp(tok).has_value())
    {
        return false;
    }
    return InflectionNormalizer::endsWith(tok, "하고") ||
           InflectionNormalizer::endsWith(tok, "해서") ||
           InflectionNormalizer::endsWith(tok, "하여");
}

bool isFinalNonActionToken(
    const std::vector<std::string>& tokens,
    const std::string& finalVerbCore)
{
    if (finalVerbCore.empty() ||
        finalVerbCore == "이다" ||
        finalVerbCore == "있다" ||
        finalVerbCore == "아니다" ||
        InflectionNormalizer::endsWith(finalVerbCore, "이다") ||
        InflectionNormalizer::endsWith(finalVerbCore, "판단한다"))
    {
        return true;
    }
    if (tokens.size() >= 2 &&
        InflectionNormalizer::endsWith(tokens[tokens.size() - 2], "지") &&
        InflectionNormalizer::startsWith(finalVerbCore, "않"))
    {
        return true;
    }
    return false;
}

void resolveAndRecordIdentifier(
    const SplitParticle& sp,
    const std::string& punct,
    const std::pair<size_t, size_t>& span,
    size_t lineNo,
    const std::set<std::string>& knownIdentifiers,
    std::vector<SpanReplacement>& replacements,
    DocumentFixResult& result)
{
    const TypoResolution idRes = TypoCorrector::resolveIdentifier(
        sp.base, sp.particle, knownIdentifiers, /*isDefinitionSite=*/false);
    if (idRes.decision == TypoDecision::CORRECTABLE)
    {
        const std::string newParticle = adjustParticleForStem(idRes.suggested, sp.particle);
        replacements.push_back({span.first, span.second, idRes.suggested + newParticle + punct});
        ++result.appliedFixes;
        result.notices.push_back(
            "Line " + std::to_string(lineNo) +
            ": fixed identifier '" + sp.base + "' -> '" + idRes.suggested +
            "' (" + idRes.reason + ")");
    }
    else if (idRes.decision == TypoDecision::AMBIGUOUS)
    {
        result.warnings.push_back(
            "Line " + std::to_string(lineNo) +
            ": ambiguous identifier '" + sp.base + "' candidates=" +
            formatCandidateList(idRes.candidates));
    }
}

void resolveAndRecordVerb(
    const std::string& core,
    const std::string& punct,
    const std::pair<size_t, size_t>& span,
    size_t lineNo,
    const DomainSchema& schema,
    const std::vector<std::string>& clauseParticles,
    std::vector<SpanReplacement>& replacements,
    DocumentFixResult& result)
{
    const TypoResolution verbRes =
        TypoCorrector::resolveVerb(core, schema, clauseParticles);
    if (verbRes.decision == TypoDecision::CORRECTABLE)
    {
        replacements.push_back({span.first, span.second, verbRes.suggested + punct});
        ++result.appliedFixes;
        result.notices.push_back(
            "Line " + std::to_string(lineNo) +
            ": fixed verb '" + core + "' -> '" + verbRes.suggested +
            "' (" + verbRes.reason + ")");
    }
    else if (verbRes.decision == TypoDecision::BLOCKED_PRIVILEGED)
    {
        result.warnings.push_back(
            "Line " + std::to_string(lineNo) +
            ": blocked auto-fix for privileged verb '" + core +
            "' -> '" + verbRes.suggested + "' (" + verbRes.reason + ")");
    }
    else if (verbRes.decision == TypoDecision::AMBIGUOUS)
    {
        result.warnings.push_back(
            "Line " + std::to_string(lineNo) +
            ": ambiguous verb '" + core + "' candidates=" +
            formatCandidateList(verbRes.candidates));
    }
}

} // namespace

// ============================================================================
// TypoCorrector Public Methods
// ============================================================================

std::optional<std::string> TypoCorrector::lookupNonStandardVariant(const std::string& token)
{
    static const std::map<std::string, std::string> kVariants = {
        {"됬다", "됐다"},
        {"됬으면", "됐으면"},
        {"됬어", "됐어"},
        {"됬고", "됐고"},
        {"안되", "안돼"},
        {"안되요", "안돼요"},
        {"되요", "돼요"},
        {"할께", "할게"},
        {"할께요", "할게요"},
        {"어떻해", "어떡해"},
        {"몇일", "며칠"},
        {"금새", "금세"},
        {"바래", "바라"},
        {"설겆이", "설거지"},
        {"가르켜", "가르쳐"},
        {"곰곰히", "곰곰이"},
        {"깨끗히", "깨끗이"},
        {"일찍히", "일찍이"},
        {"오랜동안", "오랫동안"},
        {"뵈요", "봬요"},
        {"웬지", "왠지"},
    };

    const auto it = kVariants.find(token);
    if (it == kVariants.end())
    {
        return std::nullopt;
    }
    return it->second;
}

TypoResolution TypoCorrector::resolveVerb(
    const std::string& surface,
    const DomainSchema& schema,
    const std::vector<std::string>& clauseParticles)
{
    const std::string clean = InflectionNormalizer::stripTrailingDots(InflectionNormalizer::trim(surface));
    const std::set<std::string> registered = schema.registeredVerbs();

    if (InflectionNormalizer::lookupInflection(clean, registered).has_value())
    {
        TypoResolution res;
        res.decision = TypoDecision::EXACT_MATCH;
        res.original = surface;
        res.suggested = clean;
        res.candidates = {clean};
        res.reason = "exact";
        return res;
    }

    CandidateCollector collector;

    // Stage 1: Non-standard variant table
    if (const auto variant = lookupNonStandardVariant(clean); variant.has_value())
    {
        if (InflectionNormalizer::lookupInflection(*variant, registered).has_value())
        {
            collector.add(*variant, "variant_map");
        }
    }

    // Stage 2: Jamo distance <= 1, standard pronunciation, and Dubeolsik adjacency
    const std::vector<std::string> known = InflectionNormalizer::knownInflections(registered);
    collectCandidatesFromWordList(clean, known, collector);

    std::vector<std::string> surviving = collector.candidates;

    // Stage 3: Grammatical case-frame filtering
    if (!clauseParticles.empty() && surviving.size() > 1)
    {
        std::vector<std::string> nonTopicParticles;
        for (const auto& p : clauseParticles)
        {
            if (!p.empty() && p != "은" && p != "는")
            {
                nonTopicParticles.push_back(p);
            }
        }
        if (!nonTopicParticles.empty())
        {
            std::vector<std::string> filtered;
            for (const auto& cand : surviving)
            {
                const auto entry = InflectionNormalizer::lookupInflection(cand, registered);
                if (!entry.has_value())
                {
                    continue;
                }
                bool hasCompatibleFrame = false;
                for (const auto& frame : schema.frames())
                {
                    if (frame.verb == entry->lemma &&
                        frameCoversNonTopicParticles(frame, nonTopicParticles))
                    {
                        hasCompatibleFrame = true;
                        break;
                    }
                }
                if (hasCompatibleFrame)
                {
                    filtered.push_back(cand);
                }
            }
            if (!filtered.empty())
            {
                surviving = std::move(filtered);
            }
        }
    }

    // Stage 4: Decision & safety boundary
    TypoResolution res;
    res.original = surface;
    res.candidates = surviving;
    res.reason = surviving.empty() ? "no_candidate" : collector.combinedReason();

    if (surviving.empty())
    {
        res.decision = TypoDecision::NO_CANDIDATE;
        return res;
    }
    if (surviving.size() >= 2)
    {
        res.decision = TypoDecision::AMBIGUOUS;
        return res;
    }

    const std::string& uniqueCand = surviving.front();
    res.suggested = uniqueCand;

    const auto entry = InflectionNormalizer::lookupInflection(uniqueCand, registered);
    if (entry.has_value() && schema.isPrivilegedVerb(entry->lemma))
    {
        res.decision = TypoDecision::BLOCKED_PRIVILEGED;
    }
    else
    {
        res.decision = TypoDecision::CORRECTABLE;
    }
    return res;
}

TypoResolution TypoCorrector::resolveIdentifier(
    const std::string& token,
    const std::string& particle,
    const std::set<std::string>& knownIdentifiers,
    bool isDefinitionSite)
{
    if (knownIdentifiers.count(token) > 0)
    {
        TypoResolution res;
        res.decision = TypoDecision::EXACT_MATCH;
        res.original = token;
        res.suggested = token;
        res.candidates = {token};
        res.reason = "exact";
        return res;
    }

    CandidateCollector collector;
    if (const auto variant = lookupNonStandardVariant(token);
        variant.has_value() && knownIdentifiers.count(*variant) > 0)
    {
        collector.add(*variant, "variant_map");
    }

    const std::vector<std::string> knownVec(knownIdentifiers.begin(), knownIdentifiers.end());
    collectCandidatesFromWordList(token, knownVec, collector);

    if (isDefinitionSite)
    {
        TypoResolution res;
        res.original = token;
        res.candidates = collector.candidates;
        if (collector.candidates.empty())
        {
            res.decision = TypoDecision::NO_CANDIDATE;
            res.reason = "no_candidate";
        }
        else
        {
            res.decision = TypoDecision::BLOCKED_DEFINITION;
            if (collector.candidates.size() == 1)
            {
                res.suggested = collector.candidates.front();
            }
            res.reason = collector.combinedReason();
        }
        return res;
    }

    std::vector<std::string> surviving = collector.candidates;
    if (surviving.size() > 1 && !particle.empty())
    {
        std::vector<std::string> filtered;
        for (const auto& cand : surviving)
        {
            if (candidateMatchesParticleAgreement(cand, particle))
            {
                filtered.push_back(cand);
            }
        }
        if (!filtered.empty())
        {
            surviving = std::move(filtered);
        }
    }

    TypoResolution res;
    res.original = token;
    res.candidates = surviving;
    res.reason = surviving.empty() ? "no_candidate" : collector.combinedReason();

    if (surviving.empty())
    {
        res.decision = TypoDecision::NO_CANDIDATE;
    }
    else if (surviving.size() >= 2)
    {
        res.decision = TypoDecision::AMBIGUOUS;
    }
    else
    {
        res.decision = TypoDecision::CORRECTABLE;
        res.suggested = surviving.front();
    }
    return res;
}

DocumentFixResult TypoCorrector::fixDocument(const std::string& doc, const DomainSchema& schema)
{
    DocumentFixResult result;
    std::vector<DocumentLine> lines = splitDocumentLines(doc);

    std::set<std::string> knownIdentifiers;
    for (const auto& [name, def] : schema.entities())
    {
        knownIdentifiers.insert(name);
        for (const auto& attr : def.attrs)
        {
            knownIdentifiers.insert(attr);
        }
    }

    bool inCodeFence = false;
    bool inGate = false;

    for (size_t lineIdx = 0; lineIdx < lines.size(); ++lineIdx)
    {
        const size_t lineNo = lineIdx + 1;
        const std::string& raw = lines[lineIdx].text;
        const std::string trimmed = InflectionNormalizer::trim(raw);

        if (InflectionNormalizer::startsWith(trimmed, "```"))
        {
            inCodeFence = !inCodeFence;
            continue;
        }
        if (inCodeFence)
        {
            if (inGate)
            {
                seedIdentifiersFromCodeLine(trimmed, knownIdentifiers);
            }
            continue;
        }
        if (trimmed.empty())
        {
            continue;
        }

        if (trimmed.front() == '#')
        {
            const std::string headingText = stripLeadingHashes(trimmed);
            inGate = (headingText == "절차" ||
                      InflectionNormalizer::endsWith(headingText, "하기") ||
                      InflectionNormalizer::endsWith(headingText, "절차"));
            continue;
        }

        if (!inGate)
        {
            continue;
        }

        if (InflectionNormalizer::endsWith(trimmed, "하려면:"))
        {
            seedIdentifiersFromProcHeader(trimmed, knownIdentifiers);
            continue;
        }

        std::string listPrefix;
        std::string stmt;
        if (!parseListPrefixAndStmt(raw, listPrefix, stmt))
        {
            continue;
        }

        const std::string stmtTrimmed = InflectionNormalizer::trim(stmt);
        if (stmtTrimmed == "아니면:" ||
            InflectionNormalizer::endsWith(stmtTrimmed, "이면:") ||
            InflectionNormalizer::endsWith(stmtTrimmed, "다면:"))
        {
            continue;
        }

        // Assignment definitions: `<X>(은|는) <Y>이다.`
        if (tryHandleAssignmentDefinition(stmt, lineNo, knownIdentifiers, result))
        {
            continue;
        }

        // Seed loop variables declared at the start of `마다` / range loops
        const auto spans = eojeolSpans(stmt);
        if (spans.empty())
        {
            continue;
        }

        std::vector<std::string> tokens;
        tokens.reserve(spans.size());
        for (const auto& [s, e] : spans)
        {
            tokens.push_back(stmt.substr(s, e - s));
        }

        if (tokens.size() >= 2 && InflectionNormalizer::endsWith(tokens[0], "마다") &&
            tokens[0].size() > std::string_view("마다").size())
        {
            const std::string elem = stripSuffix(tokens[0], "마다");
            if (InflectionNormalizer::isIdentifierToken(elem))
            {
                knownIdentifiers.insert(elem);
            }
        }
        if (tokens.size() >= 4 &&
            InflectionNormalizer::endsWith(tokens[1], "부터") &&
            InflectionNormalizer::endsWith(tokens[2], "까지"))
        {
            const SplitParticle varSp = InflectionNormalizer::stripParticle(tokens[0]);
            if ((varSp.particle == "이" || varSp.particle == "가") &&
                InflectionNormalizer::isIdentifierToken(varSp.base))
            {
                knownIdentifiers.insert(varSp.base);
            }
        }

        // If sentence has an inline conditional (`<cond>이면/다면/이라면/으면, <cons>`),
        // track where the consequent begins so condition tokens aren't treated as action verbs.
        size_t clauseSearchStart = 0;
        for (size_t i = 0; i + 1 < tokens.size(); ++i)
        {
            std::string core;
            std::string punct;
            splitTrailingPunct(tokens[i], core, punct);
            std::string condStem;
            if (stripAnySuffix(core, {"이라면", "다면", "이면", "으면"}, condStem) &&
                !condStem.empty())
            {
                clauseSearchStart = i + 1;
                break;
            }
        }

        std::vector<SpanReplacement> replacements;
        std::vector<std::string> clauseParticles;

        for (size_t i = 0; i < tokens.size(); ++i)
        {
            const bool isLastToken = (i + 1 == tokens.size());
            std::string core;
            std::string punct;
            splitTrailingPunct(tokens[i], core, punct);

            if (i < clauseSearchStart)
            {
                // Only check non-keyword identifier stems in inline conditions
                const SplitParticle sp = InflectionNormalizer::stripParticle(core);
                if (!isSkipIdentifierToken(sp.base, knownIdentifiers) &&
                    knownIdentifiers.count(sp.base) == 0 &&
                    !InflectionNormalizer::endsWith(core, "다면") &&
                    !InflectionNormalizer::endsWith(core, "이면") &&
                    !InflectionNormalizer::endsWith(core, "으면") &&
                    !InflectionNormalizer::endsWith(core, "라면"))
                {
                    resolveAndRecordIdentifier(
                        sp, punct, spans[i], lineNo, knownIdentifiers, replacements, result);
                }
                continue;
            }

            if (isLastToken)
            {
                if (!isFinalNonActionToken(tokens, core))
                {
                    resolveAndRecordVerb(
                        core, punct, spans[i], lineNo, schema, clauseParticles, replacements, result);
                }
                continue;
            }

            // Intermediate token inside consequent/action chain
            if (looksLikeIntermediateVerb(core, schema, knownIdentifiers))
            {
                resolveAndRecordVerb(
                    core, punct, spans[i], lineNo, schema, clauseParticles, replacements, result);
                clauseParticles.clear();
                continue;
            }

            const SplitParticle sp = InflectionNormalizer::stripParticle(core);
            if (!sp.particle.empty())
            {
                clauseParticles.push_back(sp.particle);
            }

            if (isSkipIdentifierToken(sp.base, knownIdentifiers) || knownIdentifiers.count(sp.base) > 0)
            {
                continue;
            }

            resolveAndRecordIdentifier(
                sp, punct, spans[i], lineNo, knownIdentifiers, replacements, result);
        }

        if (!replacements.empty())
        {
            lines[lineIdx].text = listPrefix + applySpanReplacements(stmt, std::move(replacements));
        }
    }

    result.fixedDocument = joinDocumentLines(lines);
    return result;
}

} // namespace korean_ir
} // namespace kingsejong
