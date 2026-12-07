/**
 * @file InflectionNormalizer.cpp
 * @brief Implementation of pure UTF-8 Korean inflection lookup, generalized reverse FST, eojeol tokenization, particle splitting, phonetic normalization, and keyboard typo helpers.
 * @author KingSejong Team
 * @date 2026-12-07
 */

#include "korean_ir/InflectionNormalizer.h"
#include "common/UTF8Utils.h"
#include "lexer/JosaRecognizer.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kingsejong {
namespace korean_ir {

namespace {

constexpr uint32_t kHangulSyllableBase = 0xAC00u;
constexpr uint32_t kHangulSyllableEnd = 0xD7A3u;
constexpr uint32_t kHangulChoCount = 19u;
constexpr uint32_t kHangulJungCount = 21u;
constexpr uint32_t kHangulJongCount = 28u;
constexpr uint32_t kChoTag = 0x110000u;
constexpr uint32_t kJungTag = 0x120000u;
constexpr uint32_t kJongTag = 0x130000u;

// Hangul Jamo Unicode index constants used by morphology and phonology rules.
constexpr uint32_t kChoGiyeok = 0u;
constexpr uint32_t kChoSsangGiyeok = 1u;
constexpr uint32_t kChoNieun = 2u;
constexpr uint32_t kChoDigeut = 3u;
constexpr uint32_t kChoRieul = 5u;
constexpr uint32_t kChoMieum = 6u;
constexpr uint32_t kChoBieup = 7u;
constexpr uint32_t kChoSiot = 9u;
constexpr uint32_t kChoSsangSiot = 10u;
constexpr uint32_t kChoIeung = 11u;
constexpr uint32_t kChoJieut = 12u;
constexpr uint32_t kChoChieut = 14u;
constexpr uint32_t kChoKieuk = 15u;
constexpr uint32_t kChoTieut = 16u;
constexpr uint32_t kChoPieup = 17u;

constexpr uint32_t kJungA = 0u;
constexpr uint32_t kJungAe = 1u;
constexpr uint32_t kJungYa = 2u;
constexpr uint32_t kJungYae = 3u;
constexpr uint32_t kJungEo = 4u;
constexpr uint32_t kJungE = 5u;
constexpr uint32_t kJungYeo = 6u;
constexpr uint32_t kJungYe = 7u;
constexpr uint32_t kJungO = 8u;
constexpr uint32_t kJungWa = 9u;
constexpr uint32_t kJungWae = 10u;
constexpr uint32_t kJungOe = 11u;
constexpr uint32_t kJungU = 13u;
constexpr uint32_t kJungWo = 14u;
constexpr uint32_t kJungWe = 15u;
constexpr uint32_t kJungI = 20u;

constexpr uint32_t kJongNone = 0u;
constexpr uint32_t kJongGiyeok = 1u;
constexpr uint32_t kJongSsangGiyeok = 2u;
constexpr uint32_t kJongNieun = 4u;
constexpr uint32_t kJongDigeut = 7u;
constexpr uint32_t kJongRieul = 8u;
constexpr uint32_t kJongMieum = 16u;
constexpr uint32_t kJongBieup = 17u;
constexpr uint32_t kJongSiot = 19u;
constexpr uint32_t kJongSsangSiot = 20u;
constexpr uint32_t kJongIeung = 21u;
constexpr uint32_t kJongJieut = 22u;
constexpr uint32_t kJongChieut = 23u;
constexpr uint32_t kJongKieuk = 24u;
constexpr uint32_t kJongTieut = 25u;
constexpr uint32_t kJongPieup = 26u;
constexpr uint32_t kJongHieut = 27u;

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

void appendUtf8CodePoint(char32_t cp, std::string& out)
{
    if (cp <= 0x7Fu)
    {
        out.push_back(static_cast<char>(cp));
    }
    else if (cp <= 0x7FFu)
    {
        out.push_back(static_cast<char>(0xC0u | ((cp >> 6) & 0x1Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
    else if (cp <= 0xFFFFu)
    {
        out.push_back(static_cast<char>(0xE0u | ((cp >> 12) & 0x0Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
    else if (cp <= 0x10FFFFu)
    {
        out.push_back(static_cast<char>(0xF0u | ((cp >> 18) & 0x07u)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

struct LastHangulSplit
{
    std::string_view prefix;
    HangulJamo last;
};

std::optional<LastHangulSplit> splitLastHangulSyllable(std::string_view s)
{
    if (s.empty())
    {
        return std::nullopt;
    }

    size_t i = 0;
    size_t lastPos = 0;
    char32_t lastCp = 0;
    bool lastValid = false;
    while (i < s.size())
    {
        char32_t cp = 0;
        size_t len = 0;
        lastPos = i;
        lastValid = decodeCodePointAt(s, i, cp, len);
        lastCp = cp;
        i += (len > 0 ? len : 1);
    }

    if (!lastValid)
    {
        return std::nullopt;
    }

    const auto jamo = InflectionNormalizer::decomposeSyllable(lastCp);
    if (!jamo.has_value())
    {
        return std::nullopt;
    }

    return LastHangulSplit{s.substr(0, lastPos), *jamo};
}

bool endsWithHangulSyllable(std::string_view s)
{
    return splitLastHangulSyllable(s).has_value();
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
            const auto jamo = InflectionNormalizer::decomposeSyllable(cp);
            atoms.push_back(kChoTag + jamo->cho);
            atoms.push_back(kJungTag + jamo->jung);
            atoms.push_back(kJongTag + jamo->jong);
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
        {"정렬하자", {"정렬하다", ClauseLink::FINAL}},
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
        {"출력하시오", {"출력하다", ClauseLink::FINAL}},
        {"출력하자", {"출력하다", ClauseLink::FINAL}},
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
        {"비었는가", {"비다", ClauseLink::INTERROGATIVE}},
        {"비었니", {"비다", ClauseLink::INTERROGATIVE}},
        {"비었나요", {"비다", ClauseLink::INTERROGATIVE}},
        // 늘리다 / 줄이다 / 포함하다
        {"늘리면서", {"늘리다", ClauseLink::SIMULTANEOUS}},
        {"줄이면서", {"줄이다", ClauseLink::SIMULTANEOUS}},
        {"포함하는가", {"포함하다", ClauseLink::INTERROGATIVE}},
        // 판단하다 (Layer 3 qualitative escape)
        {"판단한다", {"판단하다", ClauseLink::FINAL}},
    };
    return kTable;
}

const std::set<std::string>& builtinVerbLemmas()
{
    static const std::set<std::string> kLemmas = {
        // Registered irregular demonstration & extended procedural lemmas
        "돕다", "덥다", "쉽다", "가깝다",
        "걷다", "듣다", "묻다",
        "짓다", "잇다", "낫다",
        "그렇다", "빨갛다", "하얗다",
        "고르다", "부르다", "자르다", "다르다", "오르다",
        "이르다", "푸르다",
        "푸다",
        "되다",
        "나누다", "바꾸다", "채우다", "비우다", "지우다",
        "늘리다", "줄이다",
        "빼다", "곱하다", "남기다", "끝내다", "찾다", "합치다",
        "포함하다", "분리하다", "치환하다", "계산하다", "생성하다",
        "추출하다", "인코딩하다", "디코딩하다", "파싱하다", "요청하다",
        "보내다", "닫다", "열다", "실행하다", "복사하다", "이동하다",
        "비교하다", "검증하다", "변환하다", "출력하다", "저장하다",
        "삭제하다", "정렬하다", "구하다", "더하다", "적용하다",
        "기록하다", "중단하다", "알리다", "넣다", "읽다", "받다",
        "사다", "돌려주다", "밀다", "비다", "판단하다"
    };
    return kLemmas;
}

template <size_t N>
bool containsLemma(const std::array<std::string_view, N>& lemmas, std::string_view lemma)
{
    return std::find(lemmas.begin(), lemmas.end(), lemma) != lemmas.end();
}

bool isBieupIrregular(std::string_view lemma)
{
    static constexpr std::array<std::string_view, 22> kLemmas = {
        "돕다", "곱다", "덥다", "춥다", "쉽다", "어렵다", "가깝다", "무겁다",
        "가볍다", "아름답다", "고맙다", "반갑다", "부드럽다", "새롭다", "즐겁다",
        "맵다", "눕다", "굽다", "줍다", "깁다", "밉다", "우습다"
    };
    return containsLemma(kLemmas, lemma);
}

bool isDigeutIrregular(std::string_view lemma)
{
    static constexpr std::array<std::string_view, 8> kLemmas = {
        "걷다", "듣다", "묻다", "깨닫다", "싣다", "붇다", "일컫다", "긷다"
    };
    return containsLemma(kLemmas, lemma);
}

bool isSiotIrregular(std::string_view lemma)
{
    static constexpr std::array<std::string_view, 6> kLemmas = {
        "짓다", "잇다", "낫다", "붓다", "긋다", "젓다"
    };
    return containsLemma(kLemmas, lemma);
}

bool isHieutIrregular(std::string_view lemma)
{
    static constexpr std::array<std::string_view, 11> kLemmas = {
        "그렇다", "이렇다", "저렇다", "어떻다", "빨갛다", "파랗다", "노랗다",
        "하얗다", "까맣다", "동그랗다", "커다랗다"
    };
    return containsLemma(kLemmas, lemma);
}

bool isReuIrregular(std::string_view lemma)
{
    static constexpr std::array<std::string_view, 13> kLemmas = {
        "고르다", "부르다", "자르다", "다르다", "오르다", "모르다", "빠르다",
        "흐르다", "기르다", "누르다", "마르다", "바르다", "서두르다"
    };
    return containsLemma(kLemmas, lemma);
}

bool isReoIrregular(std::string_view lemma)
{
    static constexpr std::array<std::string_view, 2> kLemmas = {
        "이르다", "푸르다"
    };
    return containsLemma(kLemmas, lemma);
}

bool isUIrregular(std::string_view lemma)
{
    static constexpr std::array<std::string_view, 1> kLemmas = {
        "푸다"
    };
    return containsLemma(kLemmas, lemma);
}

std::optional<InflectionEntry> matchIfActive(
    const std::set<std::string>& activeLemmas,
    const std::string& lemma,
    ClauseLink link)
{
    if (activeLemmas.find(lemma) != activeLemmas.end())
    {
        return InflectionEntry{lemma, link};
    }
    return std::nullopt;
}

template <typename Pred>
std::optional<InflectionEntry> matchIrregularIfActive(
    const std::set<std::string>& activeLemmas,
    const std::string& lemma,
    ClauseLink link,
    Pred&& isIrregular)
{
    if (!isIrregular(lemma))
    {
        return std::nullopt;
    }
    return matchIfActive(activeLemmas, lemma, link);
}

std::optional<InflectionEntry> tryHadaFst(
    std::string_view surface,
    const std::set<std::string>& activeLemmas)
{
    struct EndingSpec
    {
        std::string_view ending;
        ClauseLink link;
    };
    static constexpr std::array<EndingSpec, 24> kHadaEndings = {{
        {"합니까", ClauseLink::INTERROGATIVE},
        {"하려면", ClauseLink::DEF},
        {"하면서", ClauseLink::SIMULTANEOUS},
        {"한다면", ClauseLink::COND},
        {"하는가", ClauseLink::INTERROGATIVE},
        {"하나요", ClauseLink::INTERROGATIVE},
        {"하세요", ClauseLink::FINAL},
        {"하시오", ClauseLink::FINAL},
        {"하였다", ClauseLink::FINAL},
        {"했으면", ClauseLink::COND},
        {"했는가", ClauseLink::INTERROGATIVE},
        {"했나요", ClauseLink::INTERROGATIVE},
        {"하면", ClauseLink::COND},
        {"하니", ClauseLink::INTERROGATIVE},
        {"해서", ClauseLink::PIPE_ASEO},
        {"하여", ClauseLink::PIPE_ASEO},
        {"하고", ClauseLink::SEQ_GO},
        {"한다", ClauseLink::FINAL},
        {"하다", ClauseLink::FINAL},
        {"하라", ClauseLink::FINAL},
        {"하자", ClauseLink::FINAL},
        {"했다", ClauseLink::FINAL},
        {"했니", ClauseLink::INTERROGATIVE},
        {"해", ClauseLink::PIPE_ASEO},
    }};

    for (const auto& spec : kHadaEndings)
    {
        if (surface.size() > spec.ending.size() &&
            InflectionNormalizer::endsWith(surface, spec.ending))
        {
            const std::string stem(surface.substr(0, surface.size() - spec.ending.size()));
            if (auto hit = matchIfActive(activeLemmas, stem + "하다", spec.link))
            {
                return hit;
            }
        }
    }
    return std::nullopt;
}

std::optional<InflectionEntry> tryIrregularFst(
    std::string_view surface,
    const std::set<std::string>& activeLemmas)
{
    struct EndingSpec
    {
        std::string_view ending;
        ClauseLink link;
    };

    // 1. ㅂ 불규칙: stem coda ㅂ(17) -> 우 / 와 / 워
    static constexpr std::array<EndingSpec, 22> kBieupEndings = {{
        {"우면서", ClauseLink::SIMULTANEOUS},
        {"우려면", ClauseLink::DEF},
        {"우세요", ClauseLink::FINAL},
        {"우시오", ClauseLink::FINAL},
        {"우나요", ClauseLink::INTERROGATIVE},
        {"왔으면", ClauseLink::COND},
        {"웠으면", ClauseLink::COND},
        {"왔는가", ClauseLink::INTERROGATIVE},
        {"웠는가", ClauseLink::INTERROGATIVE},
        {"왔나요", ClauseLink::INTERROGATIVE},
        {"웠나요", ClauseLink::INTERROGATIVE},
        {"우면", ClauseLink::COND},
        {"우니", ClauseLink::INTERROGATIVE},
        {"우라", ClauseLink::FINAL},
        {"와서", ClauseLink::PIPE_ASEO},
        {"워서", ClauseLink::PIPE_ASEO},
        {"왔다", ClauseLink::FINAL},
        {"웠다", ClauseLink::FINAL},
        {"왔니", ClauseLink::INTERROGATIVE},
        {"웠니", ClauseLink::INTERROGATIVE},
        {"와", ClauseLink::PIPE_ASEO},
        {"워", ClauseLink::PIPE_ASEO},
    }};
    for (const auto& spec : kBieupEndings)
    {
        if (surface.size() > spec.ending.size() &&
            InflectionNormalizer::endsWith(surface, spec.ending))
        {
            const std::string_view stem = surface.substr(0, surface.size() - spec.ending.size());
            if (const auto split = splitLastHangulSyllable(stem);
                split.has_value() && split->last.jong == kJongNone)
            {
                HangulJamo restored = split->last;
                restored.jong = kJongBieup;
                const std::string lemma =
                    std::string(split->prefix) + InflectionNormalizer::composeSyllable(restored) + "다";
                if (auto hit = matchIrregularIfActive(activeLemmas, lemma, spec.link, isBieupIrregular))
                {
                    return hit;
                }
            }
        }
    }

    // 2. ㄷ 불규칙: stem coda ㄷ(7) -> ㄹ(8) before vowel/으-initial endings
    static constexpr std::array<EndingSpec, 23> kDigeutEndings = {{
        {"으면서", ClauseLink::SIMULTANEOUS},
        {"으려면", ClauseLink::DEF},
        {"으세요", ClauseLink::FINAL},
        {"으시오", ClauseLink::FINAL},
        {"으나요", ClauseLink::INTERROGATIVE},
        {"었으면", ClauseLink::COND},
        {"았으면", ClauseLink::COND},
        {"었는가", ClauseLink::INTERROGATIVE},
        {"았는가", ClauseLink::INTERROGATIVE},
        {"었나요", ClauseLink::INTERROGATIVE},
        {"았나요", ClauseLink::INTERROGATIVE},
        {"으면", ClauseLink::COND},
        {"으니", ClauseLink::INTERROGATIVE},
        {"으라", ClauseLink::FINAL},
        {"어서", ClauseLink::PIPE_ASEO},
        {"아서", ClauseLink::PIPE_ASEO},
        {"었다", ClauseLink::FINAL},
        {"았다", ClauseLink::FINAL},
        {"었니", ClauseLink::INTERROGATIVE},
        {"았니", ClauseLink::INTERROGATIVE},
        {"어", ClauseLink::PIPE_ASEO},
        {"아", ClauseLink::PIPE_ASEO},
    }};
    for (const auto& spec : kDigeutEndings)
    {
        if (surface.size() > spec.ending.size() &&
            InflectionNormalizer::endsWith(surface, spec.ending))
        {
            const std::string_view stem = surface.substr(0, surface.size() - spec.ending.size());
            if (const auto split = splitLastHangulSyllable(stem);
                split.has_value() && split->last.jong == kJongRieul)
            {
                HangulJamo restored = split->last;
                restored.jong = kJongDigeut;
                const std::string lemma =
                    std::string(split->prefix) + InflectionNormalizer::composeSyllable(restored) + "다";
                if (auto hit = matchIrregularIfActive(activeLemmas, lemma, spec.link, isDigeutIrregular))
                {
                    return hit;
                }
            }
        }
    }

    // 3. ㅅ 불규칙: stem coda ㅅ(19) drops before vowel/으-initial endings
    for (const auto& spec : kDigeutEndings)
    {
        if (surface.size() > spec.ending.size() &&
            InflectionNormalizer::endsWith(surface, spec.ending))
        {
            const std::string_view stem = surface.substr(0, surface.size() - spec.ending.size());
            if (const auto split = splitLastHangulSyllable(stem);
                split.has_value() && split->last.jong == kJongNone)
            {
                HangulJamo restored = split->last;
                restored.jong = kJongSiot;
                const std::string lemma =
                    std::string(split->prefix) + InflectionNormalizer::composeSyllable(restored) + "다";
                if (auto hit = matchIrregularIfActive(activeLemmas, lemma, spec.link, isSiotIrregular))
                {
                    return hit;
                }
            }
        }
    }

    // 4. ㅎ 불규칙:
    // 4a. Vowel coalescence (ㅏ/ㅓ -> ㅐ, ㅑ -> ㅒ) optionally followed by 서 (or past ㅆ)
    {
        auto tryHieutCoalescedStem = [&](std::string_view stem, ClauseLink link) -> std::optional<InflectionEntry>
        {
            const auto split = splitLastHangulSyllable(stem);
            if (!split.has_value() || split->last.jong != kJongNone)
            {
                return std::nullopt;
            }
            if (split->last.jung == kJungAe)
            {
                for (uint32_t origJung : {kJungA, kJungEo})
                {
                    HangulJamo restored = split->last;
                    restored.jung = origJung;
                    restored.jong = kJongHieut;
                    const std::string lemma =
                        std::string(split->prefix) + InflectionNormalizer::composeSyllable(restored) + "다";
                    if (auto hit = matchIrregularIfActive(activeLemmas, lemma, link, isHieutIrregular))
                    {
                        return hit;
                    }
                }
            }
            else if (split->last.jung == kJungYae)
            {
                HangulJamo restored = split->last;
                restored.jung = kJungYa;
                restored.jong = kJongHieut;
                const std::string lemma =
                    std::string(split->prefix) + InflectionNormalizer::composeSyllable(restored) + "다";
                if (auto hit = matchIrregularIfActive(activeLemmas, lemma, link, isHieutIrregular))
                {
                    return hit;
                }
            }
            return std::nullopt;
        };

        if (InflectionNormalizer::endsWith(surface, "서") && surface.size() > std::string_view("서").size())
        {
            if (auto hit = tryHieutCoalescedStem(
                    surface.substr(0, surface.size() - std::string_view("서").size()),
                    ClauseLink::PIPE_ASEO))
            {
                return hit;
            }
        }
        if (auto hit = tryHieutCoalescedStem(surface, ClauseLink::PIPE_ASEO))
        {
            return hit;
        }

        // Past forms with coalesced ㅐ/ㅒ + ㅆ (e.g., 그랬다, 빨갰다, 하얬다)
        static constexpr std::array<EndingSpec, 5> kHieutPastTail = {{
            {"으면", ClauseLink::COND},
            {"는가", ClauseLink::INTERROGATIVE},
            {"나요", ClauseLink::INTERROGATIVE},
            {"다", ClauseLink::FINAL},
            {"니", ClauseLink::INTERROGATIVE},
        }};
        for (const auto& tail : kHieutPastTail)
        {
            if (surface.size() > tail.ending.size() &&
                InflectionNormalizer::endsWith(surface, tail.ending))
            {
                const std::string_view base = surface.substr(0, surface.size() - tail.ending.size());
                const auto split = splitLastHangulSyllable(base);
                if (split.has_value() && split->last.jong == kJongSsangSiot)
                {
                    HangulJamo unPast = split->last;
                    unPast.jong = kJongNone;
                    const std::string coalesced =
                        std::string(split->prefix) + InflectionNormalizer::composeSyllable(unPast);
                    if (auto hit = tryHieutCoalescedStem(coalesced, tail.link))
                    {
                        return hit;
                    }
                }
            }
        }

        // 4b. ㅎ-drop before -면/-면서/-니/-나요/-ㄴ가
        static constexpr std::array<EndingSpec, 4> kHieutDropEndings = {{
            {"면서", ClauseLink::SIMULTANEOUS},
            {"나요", ClauseLink::INTERROGATIVE},
            {"면", ClauseLink::COND},
            {"니", ClauseLink::INTERROGATIVE},
        }};
        for (const auto& spec : kHieutDropEndings)
        {
            if (surface.size() > spec.ending.size() &&
                InflectionNormalizer::endsWith(surface, spec.ending))
            {
                const std::string_view stem = surface.substr(0, surface.size() - spec.ending.size());
                if (const auto split = splitLastHangulSyllable(stem);
                    split.has_value() && split->last.jong == kJongNone)
                {
                    HangulJamo restored = split->last;
                    restored.jong = kJongHieut;
                    const std::string lemma =
                        std::string(split->prefix) + InflectionNormalizer::composeSyllable(restored) + "다";
                    if (auto hit = matchIrregularIfActive(activeLemmas, lemma, spec.link, isHieutIrregular))
                    {
                        return hit;
                    }
                }
            }
        }
        if (InflectionNormalizer::endsWith(surface, "가") && surface.size() > std::string_view("가").size())
        {
            const std::string_view stem = surface.substr(0, surface.size() - std::string_view("가").size());
            if (const auto split = splitLastHangulSyllable(stem);
                split.has_value() && split->last.jong == kJongNieun)
            {
                HangulJamo restored = split->last;
                restored.jong = kJongHieut;
                const std::string lemma =
                    std::string(split->prefix) + InflectionNormalizer::composeSyllable(restored) + "다";
                if (auto hit = matchIrregularIfActive(
                        activeLemmas, lemma, ClauseLink::INTERROGATIVE, isHieutIrregular))
                {
                    return hit;
                }
            }
        }
    }

    // 5. 르 불규칙: <prefix+ㄹ>라/라서/러/러서 -> <prefix>르다
    static constexpr std::array<EndingSpec, 14> kReuEndings = {{
        {"랐으면", ClauseLink::COND},
        {"렀으면", ClauseLink::COND},
        {"랐는가", ClauseLink::INTERROGATIVE},
        {"렀는가", ClauseLink::INTERROGATIVE},
        {"랐나요", ClauseLink::INTERROGATIVE},
        {"렀나요", ClauseLink::INTERROGATIVE},
        {"라서", ClauseLink::PIPE_ASEO},
        {"러서", ClauseLink::PIPE_ASEO},
        {"랐다", ClauseLink::FINAL},
        {"렀다", ClauseLink::FINAL},
        {"랐니", ClauseLink::INTERROGATIVE},
        {"렀니", ClauseLink::INTERROGATIVE},
        {"라", ClauseLink::PIPE_ASEO},
        {"러", ClauseLink::PIPE_ASEO},
    }};
    for (const auto& spec : kReuEndings)
    {
        if (surface.size() > spec.ending.size() &&
            InflectionNormalizer::endsWith(surface, spec.ending))
        {
            const std::string_view stem = surface.substr(0, surface.size() - spec.ending.size());
            if (const auto split = splitLastHangulSyllable(stem);
                split.has_value() && split->last.jong == kJongRieul)
            {
                HangulJamo stripped = split->last;
                stripped.jong = kJongNone;
                const std::string lemma =
                    std::string(split->prefix) + InflectionNormalizer::composeSyllable(stripped) + "르다";
                if (auto hit = matchIrregularIfActive(activeLemmas, lemma, spec.link, isReuIrregular))
                {
                    return hit;
                }
            }
        }
    }

    // 6. 러 불규칙: <prefix+르>러/러서 -> <prefix+르>다
    static constexpr std::array<EndingSpec, 7> kReoEndings = {{
        {"렀으면", ClauseLink::COND},
        {"렀는가", ClauseLink::INTERROGATIVE},
        {"렀나요", ClauseLink::INTERROGATIVE},
        {"러서", ClauseLink::PIPE_ASEO},
        {"렀다", ClauseLink::FINAL},
        {"렀니", ClauseLink::INTERROGATIVE},
        {"러", ClauseLink::PIPE_ASEO},
    }};
    for (const auto& spec : kReoEndings)
    {
        if (surface.size() > spec.ending.size() &&
            InflectionNormalizer::endsWith(surface, spec.ending))
        {
            const std::string_view stem = surface.substr(0, surface.size() - spec.ending.size());
            if (InflectionNormalizer::endsWith(stem, "르"))
            {
                const std::string lemma = std::string(stem) + "다";
                if (auto hit = matchIrregularIfActive(activeLemmas, lemma, spec.link, isReoIrregular))
                {
                    return hit;
                }
            }
        }
    }

    // 7. 우 불규칙: 푸다 -> 퍼 / 퍼서 / 펐다
    static constexpr std::array<EndingSpec, 7> kUEndings = {{
        {"펐으면", ClauseLink::COND},
        {"펐는가", ClauseLink::INTERROGATIVE},
        {"펐나요", ClauseLink::INTERROGATIVE},
        {"퍼서", ClauseLink::PIPE_ASEO},
        {"펐다", ClauseLink::FINAL},
        {"펐니", ClauseLink::INTERROGATIVE},
        {"퍼", ClauseLink::PIPE_ASEO},
    }};
    for (const auto& spec : kUEndings)
    {
        if (surface == spec.ending)
        {
            if (auto hit = matchIrregularIfActive(activeLemmas, "푸다", spec.link, isUIrregular))
            {
                return hit;
            }
        }
    }

    return std::nullopt;
}

std::optional<InflectionEntry> tryVowelContractionFst(
    std::string_view surface,
    const std::set<std::string>& activeLemmas)
{
    struct EndingSpec
    {
        std::string_view ending;
        ClauseLink link;
    };

    // 되다 contractions: 돼/돼서/됐다/됐으면/됐는가/됐니/됐나요
    static constexpr std::array<EndingSpec, 7> kDoeEndings = {{
        {"됐으면", ClauseLink::COND},
        {"됐는가", ClauseLink::INTERROGATIVE},
        {"됐나요", ClauseLink::INTERROGATIVE},
        {"돼서", ClauseLink::PIPE_ASEO},
        {"됐다", ClauseLink::FINAL},
        {"됐니", ClauseLink::INTERROGATIVE},
        {"돼", ClauseLink::PIPE_ASEO},
    }};
    for (const auto& spec : kDoeEndings)
    {
        if (InflectionNormalizer::endsWith(surface, spec.ending))
        {
            const std::string prefix(surface.substr(0, surface.size() - spec.ending.size()));
            if (auto hit = matchIfActive(activeLemmas, prefix + "되다", spec.link))
            {
                return hit;
            }
        }
    }

    // General vowel contractions on last stem syllable:
    // ㅝ(14) -> ㅜ(13), ㅘ(9) -> ㅗ(8), ㅕ(6) -> ㅣ(20)
    auto tryUncontract = [&](std::string_view base, uint32_t expectedJong, ClauseLink link)
        -> std::optional<InflectionEntry>
    {
        const auto split = splitLastHangulSyllable(base);
        if (!split.has_value() || split->last.jong != expectedJong)
        {
            return std::nullopt;
        }

        uint32_t origJung = kHangulJungCount;
        if (split->last.jung == kJungWo)
        {
            origJung = kJungU;
        }
        else if (split->last.jung == kJungWa)
        {
            origJung = kJungO;
        }
        else if (split->last.jung == kJungYeo)
        {
            origJung = kJungI;
        }
        else
        {
            return std::nullopt;
        }

        HangulJamo restored = split->last;
        restored.jung = origJung;
        restored.jong = kJongNone;
        const std::string lemma =
            std::string(split->prefix) + InflectionNormalizer::composeSyllable(restored) + "다";
        return matchIfActive(activeLemmas, lemma, link);
    };

    if (InflectionNormalizer::endsWith(surface, "서") && surface.size() > std::string_view("서").size())
    {
        if (auto hit = tryUncontract(
                surface.substr(0, surface.size() - std::string_view("서").size()),
                kJongNone,
                ClauseLink::PIPE_ASEO))
        {
            return hit;
        }
    }
    if (auto hit = tryUncontract(surface, kJongNone, ClauseLink::PIPE_ASEO))
    {
        return hit;
    }

    // Past contractions (웠/왔/였 + 다/으면/는가/나요/니)
    static constexpr std::array<EndingSpec, 5> kPastTails = {{
        {"으면", ClauseLink::COND},
        {"는가", ClauseLink::INTERROGATIVE},
        {"나요", ClauseLink::INTERROGATIVE},
        {"다", ClauseLink::FINAL},
        {"니", ClauseLink::INTERROGATIVE},
    }};
    for (const auto& tail : kPastTails)
    {
        if (surface.size() > tail.ending.size() &&
            InflectionNormalizer::endsWith(surface, tail.ending))
        {
            const std::string_view base = surface.substr(0, surface.size() - tail.ending.size());
            if (auto hit = tryUncontract(base, kJongSsangSiot, tail.link))
            {
                return hit;
            }
        }
    }

    return std::nullopt;
}

std::optional<InflectionEntry> tryRegularFst(
    std::string_view surface,
    const std::set<std::string>& activeLemmas)
{
    struct EndingSpec
    {
        std::string_view ending;
        ClauseLink link;
        bool requireVowelStem = false;
        bool allowRieulDrop = false;
    };

    // Ordered strictly from longest byte length to shortest.
    static constexpr std::array<EndingSpec, 32> kRegularEndings = {{
        // 3-syllable endings (9 bytes)
        {"으려면", ClauseLink::DEF, false, false},
        {"으면서", ClauseLink::SIMULTANEOUS, false, false},
        {"는다면", ClauseLink::COND, false, false},
        {"었으면", ClauseLink::COND, false, false},
        {"았으면", ClauseLink::COND, false, false},
        {"습니까", ClauseLink::INTERROGATIVE, false, false},
        {"었는가", ClauseLink::INTERROGATIVE, false, false},
        {"았는가", ClauseLink::INTERROGATIVE, false, false},
        {"었나요", ClauseLink::INTERROGATIVE, false, false},
        {"았나요", ClauseLink::INTERROGATIVE, false, false},
        {"으세요", ClauseLink::FINAL, false, false},
        {"으시오", ClauseLink::FINAL, false, false},
        // 2-syllable endings (6 bytes)
        {"려면", ClauseLink::DEF, false, false},
        {"면서", ClauseLink::SIMULTANEOUS, false, false},
        {"다면", ClauseLink::COND, false, false},
        {"으면", ClauseLink::COND, false, false},
        {"는가", ClauseLink::INTERROGATIVE, false, true},
        {"나요", ClauseLink::INTERROGATIVE, false, true},
        {"었니", ClauseLink::INTERROGATIVE, false, false},
        {"았니", ClauseLink::INTERROGATIVE, false, false},
        {"아서", ClauseLink::PIPE_ASEO, false, false},
        {"어서", ClauseLink::PIPE_ASEO, false, false},
        {"는다", ClauseLink::FINAL, false, false},
        {"었다", ClauseLink::FINAL, false, false},
        {"았다", ClauseLink::FINAL, false, false},
        {"세요", ClauseLink::FINAL, false, true},
        {"시오", ClauseLink::FINAL, false, true},
        {"으라", ClauseLink::FINAL, false, false},
        // 1-syllable endings (3 bytes)
        {"면", ClauseLink::COND, false, false},
        {"니", ClauseLink::INTERROGATIVE, false, true},
        {"아", ClauseLink::PIPE_ASEO, false, false},
        {"어", ClauseLink::PIPE_ASEO, false, false},
    }};

    for (const auto& spec : kRegularEndings)
    {
        if (surface.size() > spec.ending.size() &&
            InflectionNormalizer::endsWith(surface, spec.ending))
        {
            const std::string_view stem = surface.substr(0, surface.size() - spec.ending.size());
            if (auto hit = matchIfActive(activeLemmas, std::string(stem) + "다", spec.link))
            {
                return hit;
            }
            if (spec.allowRieulDrop)
            {
                if (const auto split = splitLastHangulSyllable(stem);
                    split.has_value() && split->last.jong == kJongNone)
                {
                    HangulJamo restored = split->last;
                    restored.jong = kJongRieul;
                    const std::string lemma =
                        std::string(split->prefix) + InflectionNormalizer::composeSyllable(restored) + "다";
                    if (auto hit = matchIfActive(activeLemmas, lemma, spec.link))
                    {
                        return hit;
                    }
                }
            }
        }
    }

    // Vowel-stem / ㄹ-drop coda contractions:
    // -ㅂ니까 (coda ㅂ(17) + 니까)
    if (surface.size() > std::string_view("니까").size() &&
        InflectionNormalizer::endsWith(surface, "니까"))
    {
        const std::string_view base = surface.substr(0, surface.size() - std::string_view("니까").size());
        if (const auto split = splitLastHangulSyllable(base);
            split.has_value() && split->last.jong == kJongBieup)
        {
            for (uint32_t origJong : {kJongNone, kJongRieul})
            {
                HangulJamo restored = split->last;
                restored.jong = origJong;
                const std::string lemma =
                    std::string(split->prefix) + InflectionNormalizer::composeSyllable(restored) + "다";
                if (auto hit = matchIfActive(activeLemmas, lemma, ClauseLink::INTERROGATIVE))
                {
                    return hit;
                }
            }
        }
    }

    // <stem+ㄴ>다면 -> COND
    if (surface.size() > std::string_view("다면").size() &&
        InflectionNormalizer::endsWith(surface, "다면"))
    {
        const std::string_view base = surface.substr(0, surface.size() - std::string_view("다면").size());
        if (const auto split = splitLastHangulSyllable(base);
            split.has_value() && split->last.jong == kJongNieun)
        {
            for (uint32_t origJong : {kJongNone, kJongRieul})
            {
                HangulJamo restored = split->last;
                restored.jong = origJong;
                const std::string lemma =
                    std::string(split->prefix) + InflectionNormalizer::composeSyllable(restored) + "다";
                if (auto hit = matchIfActive(activeLemmas, lemma, ClauseLink::COND))
                {
                    return hit;
                }
            }
        }
    }

    // <stem+ㄴ>가 -> INTERROGATIVE
    if (surface.size() > std::string_view("가").size() &&
        InflectionNormalizer::endsWith(surface, "가"))
    {
        const std::string_view base = surface.substr(0, surface.size() - std::string_view("가").size());
        if (const auto split = splitLastHangulSyllable(base);
            split.has_value() && split->last.jong == kJongNieun)
        {
            for (uint32_t origJong : {kJongNone, kJongRieul})
            {
                HangulJamo restored = split->last;
                restored.jong = origJong;
                const std::string lemma =
                    std::string(split->prefix) + InflectionNormalizer::composeSyllable(restored) + "다";
                if (auto hit = matchIfActive(activeLemmas, lemma, ClauseLink::INTERROGATIVE))
                {
                    return hit;
                }
            }
        }
    }

    // <stem+ㄴ>다 -> FINAL (checked before plain -다 so 산다->사다, 민다->밀다)
    if (surface.size() > std::string_view("다").size() &&
        InflectionNormalizer::endsWith(surface, "다"))
    {
        const std::string_view base = surface.substr(0, surface.size() - std::string_view("다").size());
        if (const auto split = splitLastHangulSyllable(base);
            split.has_value() && split->last.jong == kJongNieun)
        {
            for (uint32_t origJong : {kJongNone, kJongRieul})
            {
                HangulJamo restored = split->last;
                restored.jong = origJong;
                const std::string lemma =
                    std::string(split->prefix) + InflectionNormalizer::composeSyllable(restored) + "다";
                if (auto hit = matchIfActive(activeLemmas, lemma, ClauseLink::FINAL))
                {
                    return hit;
                }
            }
        }
    }

    // Remaining 1-syllable endings
    static constexpr std::array<EndingSpec, 5> kShortEndings = {{
        {"서", ClauseLink::PIPE_ASEO, true, false},
        {"고", ClauseLink::SEQ_GO, false, false},
        {"다", ClauseLink::FINAL, false, false},
        {"라", ClauseLink::FINAL, false, false},
        {"자", ClauseLink::FINAL, false, false},
    }};
    for (const auto& spec : kShortEndings)
    {
        if (surface.size() > spec.ending.size() &&
            InflectionNormalizer::endsWith(surface, spec.ending))
        {
            const std::string_view stem = surface.substr(0, surface.size() - spec.ending.size());
            if (spec.requireVowelStem)
            {
                const auto split = splitLastHangulSyllable(stem);
                if (!split.has_value() || split->last.jong != kJongNone)
                {
                    continue;
                }
            }
            if (auto hit = matchIfActive(activeLemmas, std::string(stem) + "다", spec.link))
            {
                return hit;
            }
        }
    }

    return std::nullopt;
}

std::optional<InflectionEntry> lookupViaGeneralizedFst(
    std::string_view surface,
    const std::set<std::string>& activeLemmas)
{
    if (surface.empty())
    {
        return std::nullopt;
    }

    if (auto hit = tryHadaFst(surface, activeLemmas))
    {
        return hit;
    }
    if (auto hit = tryRegularFst(surface, activeLemmas))
    {
        return hit;
    }
    if (auto hit = tryVowelContractionFst(surface, activeLemmas))
    {
        return hit;
    }
    return tryIrregularFst(surface, activeLemmas);
}

std::optional<uint32_t> liaisonCodaToOnset(uint32_t jong)
{
    switch (jong)
    {
    case kJongGiyeok: return kChoGiyeok;
    case kJongSsangGiyeok: return kChoSsangGiyeok;
    case kJongNieun: return kChoNieun;
    case kJongDigeut: return kChoDigeut;
    case kJongRieul: return kChoRieul;
    case kJongMieum: return kChoMieum;
    case kJongBieup: return kChoBieup;
    case kJongSiot: return kChoSiot;
    case kJongSsangSiot: return kChoSsangSiot;
    case kJongJieut: return kChoJieut;
    case kJongChieut: return kChoChieut;
    case kJongKieuk: return kChoKieuk;
    case kJongTieut: return kChoTieut;
    case kJongPieup: return kChoPieup;
    default: return std::nullopt;
    }
}

uint32_t neutralizeCoda(uint32_t jong)
{
    switch (jong)
    {
    case kJongSsangGiyeok:
    case kJongKieuk:
        return kJongGiyeok;
    case kJongSiot:
    case kJongSsangSiot:
    case kJongJieut:
    case kJongChieut:
    case kJongTieut:
    case kJongHieut:
        return kJongDigeut;
    case kJongPieup:
        return kJongBieup;
    default:
        return jong;
    }
}

struct DubeolsikAtom
{
    bool isHangul = false;
    uint32_t keyId = 0;
    int row = 0;
    int col = 0;
};

enum KeyId : uint32_t
{
    kKeyG = 1,
    kKeyGG,
    kKeyN,
    kKeyD,
    kKeyDD,
    kKeyR,
    kKeyM,
    kKeyB,
    kKeyBB,
    kKeyS,
    kKeySS,
    kKeyNg,
    kKeyJ,
    kKeyJJ,
    kKeyCh,
    kKeyK,
    kKeyT,
    kKeyP,
    kKeyH,
    kKeyA,
    kKeyAe,
    kKeyYa,
    kKeyYae,
    kKeyEo,
    kKeyE,
    kKeyYeo,
    kKeyYe,
    kKeyO,
    kKeyYo,
    kKeyU,
    kKeyYu,
    kKeyEu,
    kKeyI
};

DubeolsikAtom makeKeyAtom(KeyId id)
{
    switch (id)
    {
    // Row 0
    case kKeyB:
    case kKeyBB: return {true, id, 0, 0};
    case kKeyJ:
    case kKeyJJ: return {true, id, 0, 1};
    case kKeyD:
    case kKeyDD: return {true, id, 0, 2};
    case kKeyG:
    case kKeyGG: return {true, id, 0, 3};
    case kKeyS:
    case kKeySS: return {true, id, 0, 4};
    case kKeyYo: return {true, id, 0, 5};
    case kKeyYeo: return {true, id, 0, 6};
    case kKeyYa: return {true, id, 0, 7};
    case kKeyAe:
    case kKeyYae: return {true, id, 0, 8};
    case kKeyE:
    case kKeyYe: return {true, id, 0, 9};
    // Row 1
    case kKeyM: return {true, id, 1, 0};
    case kKeyN: return {true, id, 1, 1};
    case kKeyNg: return {true, id, 1, 2};
    case kKeyR: return {true, id, 1, 3};
    case kKeyH: return {true, id, 1, 4};
    case kKeyO: return {true, id, 1, 5};
    case kKeyEo: return {true, id, 1, 6};
    case kKeyA: return {true, id, 1, 7};
    case kKeyI: return {true, id, 1, 8};
    // Row 2
    case kKeyK: return {true, id, 2, 0};
    case kKeyT: return {true, id, 2, 1};
    case kKeyCh: return {true, id, 2, 2};
    case kKeyP: return {true, id, 2, 3};
    case kKeyYu: return {true, id, 2, 4};
    case kKeyU: return {true, id, 2, 5};
    case kKeyEu: return {true, id, 2, 6};
    }
    return {};
}

void pushChoseongKeys(uint32_t cho, std::vector<DubeolsikAtom>& out)
{
    static constexpr std::array<KeyId, 19> kChoToKey = {
        kKeyG, kKeyGG, kKeyN, kKeyD, kKeyDD, kKeyR, kKeyM, kKeyB, kKeyBB,
        kKeyS, kKeySS, kKeyNg, kKeyJ, kKeyJJ, kKeyCh, kKeyK, kKeyT, kKeyP, kKeyH
    };
    if (cho < kChoToKey.size())
    {
        out.push_back(makeKeyAtom(kChoToKey[cho]));
    }
}

void pushJungseongKeys(uint32_t jung, std::vector<DubeolsikAtom>& out)
{
    switch (jung)
    {
    case 0: out.push_back(makeKeyAtom(kKeyA)); break;
    case 1: out.push_back(makeKeyAtom(kKeyAe)); break;
    case 2: out.push_back(makeKeyAtom(kKeyYa)); break;
    case 3: out.push_back(makeKeyAtom(kKeyYae)); break;
    case 4: out.push_back(makeKeyAtom(kKeyEo)); break;
    case 5: out.push_back(makeKeyAtom(kKeyE)); break;
    case 6: out.push_back(makeKeyAtom(kKeyYeo)); break;
    case 7: out.push_back(makeKeyAtom(kKeyYe)); break;
    case 8: out.push_back(makeKeyAtom(kKeyO)); break;
    case 9:
        out.push_back(makeKeyAtom(kKeyO));
        out.push_back(makeKeyAtom(kKeyA));
        break;
    case 10:
        out.push_back(makeKeyAtom(kKeyO));
        out.push_back(makeKeyAtom(kKeyAe));
        break;
    case 11:
        out.push_back(makeKeyAtom(kKeyO));
        out.push_back(makeKeyAtom(kKeyI));
        break;
    case 12: out.push_back(makeKeyAtom(kKeyYo)); break;
    case 13: out.push_back(makeKeyAtom(kKeyU)); break;
    case 14:
        out.push_back(makeKeyAtom(kKeyU));
        out.push_back(makeKeyAtom(kKeyEo));
        break;
    case 15:
        out.push_back(makeKeyAtom(kKeyU));
        out.push_back(makeKeyAtom(kKeyE));
        break;
    case 16:
        out.push_back(makeKeyAtom(kKeyU));
        out.push_back(makeKeyAtom(kKeyI));
        break;
    case 17: out.push_back(makeKeyAtom(kKeyYu)); break;
    case 18: out.push_back(makeKeyAtom(kKeyEu)); break;
    case 19:
        out.push_back(makeKeyAtom(kKeyEu));
        out.push_back(makeKeyAtom(kKeyI));
        break;
    case 20: out.push_back(makeKeyAtom(kKeyI)); break;
    default: break;
    }
}

void pushJongseongKeys(uint32_t jong, std::vector<DubeolsikAtom>& out)
{
    switch (jong)
    {
    case 0: break;
    case 1: out.push_back(makeKeyAtom(kKeyG)); break;
    case 2: out.push_back(makeKeyAtom(kKeyGG)); break;
    case 3:
        out.push_back(makeKeyAtom(kKeyG));
        out.push_back(makeKeyAtom(kKeyS));
        break;
    case 4: out.push_back(makeKeyAtom(kKeyN)); break;
    case 5:
        out.push_back(makeKeyAtom(kKeyN));
        out.push_back(makeKeyAtom(kKeyJ));
        break;
    case 6:
        out.push_back(makeKeyAtom(kKeyN));
        out.push_back(makeKeyAtom(kKeyH));
        break;
    case 7: out.push_back(makeKeyAtom(kKeyD)); break;
    case 8: out.push_back(makeKeyAtom(kKeyR)); break;
    case 9:
        out.push_back(makeKeyAtom(kKeyR));
        out.push_back(makeKeyAtom(kKeyG));
        break;
    case 10:
        out.push_back(makeKeyAtom(kKeyR));
        out.push_back(makeKeyAtom(kKeyM));
        break;
    case 11:
        out.push_back(makeKeyAtom(kKeyR));
        out.push_back(makeKeyAtom(kKeyB));
        break;
    case 12:
        out.push_back(makeKeyAtom(kKeyR));
        out.push_back(makeKeyAtom(kKeyS));
        break;
    case 13:
        out.push_back(makeKeyAtom(kKeyR));
        out.push_back(makeKeyAtom(kKeyT));
        break;
    case 14:
        out.push_back(makeKeyAtom(kKeyR));
        out.push_back(makeKeyAtom(kKeyP));
        break;
    case 15:
        out.push_back(makeKeyAtom(kKeyR));
        out.push_back(makeKeyAtom(kKeyH));
        break;
    case 16: out.push_back(makeKeyAtom(kKeyM)); break;
    case 17: out.push_back(makeKeyAtom(kKeyB)); break;
    case 18:
        out.push_back(makeKeyAtom(kKeyB));
        out.push_back(makeKeyAtom(kKeyS));
        break;
    case 19: out.push_back(makeKeyAtom(kKeyS)); break;
    case 20: out.push_back(makeKeyAtom(kKeySS)); break;
    case 21: out.push_back(makeKeyAtom(kKeyNg)); break;
    case 22: out.push_back(makeKeyAtom(kKeyJ)); break;
    case 23: out.push_back(makeKeyAtom(kKeyCh)); break;
    case 24: out.push_back(makeKeyAtom(kKeyK)); break;
    case 25: out.push_back(makeKeyAtom(kKeyT)); break;
    case 26: out.push_back(makeKeyAtom(kKeyP)); break;
    case 27: out.push_back(makeKeyAtom(kKeyH)); break;
    default: break;
    }
}

std::vector<DubeolsikAtom> decomposeToDubeolsikAtoms(std::string_view word)
{
    std::vector<DubeolsikAtom> atoms;
    size_t i = 0;
    while (i < word.size())
    {
        char32_t cp = 0;
        size_t len = 0;
        const bool valid = decodeCodePointAt(word, i, cp, len);
        if (valid)
        {
            if (const auto jamo = InflectionNormalizer::decomposeSyllable(cp))
            {
                pushChoseongKeys(jamo->cho, atoms);
                pushJungseongKeys(jamo->jung, atoms);
                pushJongseongKeys(jamo->jong, atoms);
            }
            else
            {
                atoms.push_back(DubeolsikAtom{false, static_cast<uint32_t>(cp), -100, -100});
            }
        }
        else
        {
            atoms.push_back(DubeolsikAtom{false, static_cast<uint32_t>(cp), -100, -100});
        }
        i += (len > 0 ? len : 1);
    }
    return atoms;
}

bool isDubeolsikAdjacent(
    const std::vector<DubeolsikAtom>& a,
    const std::vector<DubeolsikAtom>& b)
{
    if (a.size() != b.size())
    {
        return false;
    }

    size_t diffCount = 0;
    for (size_t i = 0; i < a.size(); ++i)
    {
        if (a[i].isHangul != b[i].isHangul || a[i].keyId != b[i].keyId)
        {
            if (!a[i].isHangul || !b[i].isHangul)
            {
                return false;
            }
            const int dr = std::abs(a[i].row - b[i].row);
            const int dc = std::abs(a[i].col - b[i].col);
            if (dr > 1 || dc > 1)
            {
                return false;
            }
            ++diffCount;
            if (diffCount > 1)
            {
                return false;
            }
        }
    }
    return diffCount == 1;
}

} // namespace

std::optional<HangulJamo> InflectionNormalizer::decomposeSyllable(char32_t cp)
{
    if (!isHangulSyllable(cp))
    {
        return std::nullopt;
    }
    const uint32_t code = static_cast<uint32_t>(cp) - kHangulSyllableBase;
    const uint32_t cho = code / (kHangulJungCount * kHangulJongCount);
    const uint32_t jung = (code % (kHangulJungCount * kHangulJongCount)) / kHangulJongCount;
    const uint32_t jong = code % kHangulJongCount;
    return HangulJamo{cho, jung, jong};
}

std::string InflectionNormalizer::composeSyllable(const HangulJamo& jamo)
{
    if (jamo.cho >= kHangulChoCount || jamo.jung >= kHangulJungCount || jamo.jong >= kHangulJongCount)
    {
        return "";
    }
    const uint32_t cp = kHangulSyllableBase +
                        jamo.cho * (kHangulJungCount * kHangulJongCount) +
                        jamo.jung * kHangulJongCount +
                        jamo.jong;
    std::string out(3, '\0');
    out[0] = static_cast<char>(0xE0u | ((cp >> 12) & 0x0Fu));
    out[1] = static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu));
    out[2] = static_cast<char>(0x80u | (cp & 0x3Fu));
    return out;
}

std::optional<InflectionEntry> InflectionNormalizer::lookupInflection(const std::string& surface)
{
    return lookupInflection(surface, {});
}

std::optional<InflectionEntry> InflectionNormalizer::lookupInflection(
    const std::string& surface,
    const std::set<std::string>& extraVerbs)
{
    std::string_view cleanSurface(surface);
    bool hasQuestionMark = false;
    if (!cleanSurface.empty() && cleanSurface.back() == '?')
    {
        hasQuestionMark = true;
        cleanSurface.remove_suffix(1);
    }
    if (cleanSurface.empty())
    {
        return std::nullopt;
    }
    (void)hasQuestionMark;

    // Step 1: O(1) fast path over closed core table
    const auto& table = inflectionTable();
    if (const auto it = table.find(std::string(cleanSurface)); it != table.end())
    {
        return it->second;
    }

    // Step 2: Generalized closed-lexicon reverse FST
    if (extraVerbs.empty())
    {
        return lookupViaGeneralizedFst(cleanSurface, builtinVerbLemmas());
    }

    std::set<std::string> activeLemmas = builtinVerbLemmas();
    activeLemmas.insert(extraVerbs.begin(), extraVerbs.end());
    return lookupViaGeneralizedFst(cleanSurface, activeLemmas);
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

std::vector<std::string> InflectionNormalizer::knownInflections(const std::set<std::string>& extraVerbs)
{
    std::set<std::string> forms;
    for (const std::string& base : knownInflections())
    {
        forms.insert(base);
    }

    for (const std::string& lemma : extraVerbs)
    {
        if (lemma.size() > std::string_view("하다").size() && endsWith(lemma, "하다"))
        {
            const std::string stem = lemma.substr(0, lemma.size() - std::string_view("하다").size());
            forms.insert(stem + "한다");
            forms.insert(stem + "하고");
            forms.insert(stem + "해서");
            forms.insert(stem + "해");
            forms.insert(stem + "하면");
            forms.insert(stem + "하는가");
        }
        else if (lemma.size() > std::string_view("다").size() && endsWith(lemma, "다"))
        {
            const std::string stem = lemma.substr(0, lemma.size() - std::string_view("다").size());
            forms.insert(stem + "다");
            forms.insert(stem + "고");

            if (const auto split = splitLastHangulSyllable(stem); split.has_value())
            {
                if (split->last.jong == kJongNone)
                {
                    forms.insert(stem + "면");
                    HangulJamo contracted = split->last;
                    contracted.jong = kJongNieun;
                    forms.insert(std::string(split->prefix) + composeSyllable(contracted) + "다");
                }
                else if (split->last.jong == kJongRieul)
                {
                    forms.insert(stem + "면");
                    HangulJamo contracted = split->last;
                    contracted.jong = kJongNieun;
                    forms.insert(std::string(split->prefix) + composeSyllable(contracted) + "다");
                }
                else
                {
                    forms.insert(stem + "으면");
                    forms.insert(stem + "는다");
                }
            }
        }
    }

    return std::vector<std::string>(forms.begin(), forms.end());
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

std::string InflectionNormalizer::normalizeStandardPronunciation(const std::string& word)
{
    struct PhonElem
    {
        bool isHangul = false;
        HangulJamo jamo{};
        char32_t rawCp = 0;
        bool rawValid = true;
        char rawByte = '\0';
    };

    std::vector<PhonElem> elems;
    size_t i = 0;
    while (i < word.size())
    {
        char32_t cp = 0;
        size_t len = 0;
        const bool valid = decodeCodePointAt(word, i, cp, len);
        if (valid)
        {
            if (const auto jamo = decomposeSyllable(cp))
            {
                HangulJamo normalized = *jamo;
                if (normalized.jung == kJungE)
                {
                    normalized.jung = kJungAe;
                }
                else if (normalized.jung == kJungYe)
                {
                    normalized.jung = kJungYae;
                }
                else if (normalized.jung == kJungWe || normalized.jung == kJungOe)
                {
                    normalized.jung = kJungWae;
                }
                elems.push_back(PhonElem{true, normalized, 0, true, '\0'});
            }
            else
            {
                elems.push_back(PhonElem{false, {}, cp, true, '\0'});
            }
        }
        else
        {
            elems.push_back(PhonElem{false, {}, 0, false, word[i]});
        }
        i += (len > 0 ? len : 1);
    }

    // 1. Liaison (연음화)
    for (size_t idx = 0; idx + 1 < elems.size(); ++idx)
    {
        if (!elems[idx].isHangul || !elems[idx + 1].isHangul)
        {
            continue;
        }
        if (elems[idx].jamo.jong != kJongNone &&
            elems[idx].jamo.jong != kJongIeung &&
            elems[idx + 1].jamo.cho == kChoIeung)
        {
            if (const auto newOnset = liaisonCodaToOnset(elems[idx].jamo.jong))
            {
                elems[idx + 1].jamo.cho = *newOnset;
                elems[idx].jamo.jong = kJongNone;
            }
        }
    }

    // 2. Coda neutralization (받침 끝소리 규칙)
    for (auto& elem : elems)
    {
        if (elem.isHangul)
        {
            elem.jamo.jong = neutralizeCoda(elem.jamo.jong);
        }
    }

    // 3. Nasalization (비음화)
    for (size_t idx = 0; idx + 1 < elems.size(); ++idx)
    {
        if (!elems[idx].isHangul || !elems[idx + 1].isHangul)
        {
            continue;
        }
        if (elems[idx + 1].jamo.cho == kChoNieun || elems[idx + 1].jamo.cho == kChoMieum)
        {
            if (elems[idx].jamo.jong == kJongGiyeok)
            {
                elems[idx].jamo.jong = kJongIeung;
            }
            else if (elems[idx].jamo.jong == kJongDigeut)
            {
                elems[idx].jamo.jong = kJongNieun;
            }
            else if (elems[idx].jamo.jong == kJongBieup)
            {
                elems[idx].jamo.jong = kJongMieum;
            }
        }
    }

    // 4. Liquidization (유음화)
    for (size_t idx = 0; idx + 1 < elems.size(); ++idx)
    {
        if (!elems[idx].isHangul || !elems[idx + 1].isHangul)
        {
            continue;
        }
        if (elems[idx].jamo.jong == kJongNieun && elems[idx + 1].jamo.cho == kChoRieul)
        {
            elems[idx].jamo.jong = kJongRieul;
        }
        else if (elems[idx].jamo.jong == kJongRieul && elems[idx + 1].jamo.cho == kChoNieun)
        {
            elems[idx + 1].jamo.cho = kChoRieul;
        }
    }

    std::string out;
    out.reserve(word.size());
    for (const auto& elem : elems)
    {
        if (elem.isHangul)
        {
            out += composeSyllable(elem.jamo);
        }
        else if (elem.rawValid)
        {
            appendUtf8CodePoint(elem.rawCp, out);
        }
        else
        {
            out.push_back(elem.rawByte);
        }
    }
    return out;
}

std::vector<std::string> InflectionNormalizer::dubeolsikAdjacentCandidates(
    const std::string& unknownWord,
    const std::vector<std::string>& knownWords)
{
    const std::vector<DubeolsikAtom> unknownAtoms = decomposeToDubeolsikAtoms(unknownWord);
    std::vector<std::string> matches;
    for (const std::string& kw : knownWords)
    {
        if (kw == unknownWord)
        {
            continue;
        }
        const std::vector<DubeolsikAtom> knownAtoms = decomposeToDubeolsikAtoms(kw);
        if (isDubeolsikAdjacent(unknownAtoms, knownAtoms))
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
