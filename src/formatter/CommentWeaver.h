#pragma once

/**
 * @file CommentWeaver.h
 * @brief 포맷한 코드에 원본의 주석을 같은 코드 토큰 사이로 다시 끼워 넣는다
 * @author KingSejong Team
 * @date 2026-12-26
 *
 * 포매터는 토큰의 순서를 바꾸지 않고, 더하거나 빼는 토큰도 정해져 있다(alignTokens 참고).
 * 그래서 "이 주석 앞에 코드 토큰이 몇 개 있었는가"만 알면 주석이 갈 자리가 정해진다.
 * 노드 종류마다 주석을 처리하지 않으므로 문법이 늘어도 주석을 빠뜨리지 않는다.
 *
 * @code
 * ScannedSource scan = scanSource(source);
 * std::string code = ...;  // scan.code 를 보고 주석 없이 포맷한 결과
 * std::string out = weaveComments(scan, code, "    ");
 * @endcode
 */

#include "formatter/Formatter.h"
#include "lexer/Token.h"
#include <cstddef>
#include <string>
#include <vector>

namespace kingsejong {
namespace formatter {

/**
 * @struct CodeToken
 * @brief 주석과 공백을 뺀 코드 토큰 하나
 */
struct CodeToken
{
    lexer::TokenType type = lexer::TokenType::ILLEGAL;
    std::string literal;
    size_t offset = 0;  ///< 첫 글자의 바이트 위치
    size_t end = 0;     ///< 마지막 글자 바로 뒤의 바이트 위치
    int line = 0;       ///< 첫 글자가 있는 줄 (1부터)
    int endLine = 0;    ///< 마지막 글자가 있는 줄 (여러 줄 문자열이면 line 보다 크다)
};

/**
 * @struct ScannedSource
 * @brief 소스를 코드 토큰과 주석으로 나눈 것
 */
struct ScannedSource
{
    std::string code;                     ///< 주석 글자를 같은 수의 공백으로 바꾼 소스 (줄바꿈은 그대로)
    std::vector<CodeToken> tokens;        ///< 코드 토큰
    std::vector<SourceComment> comments;  ///< 주석. 소스에 나온 순서
    std::vector<bool> blankLines;         ///< blankLines[n - 1]: n번째 줄이 빈 줄인지 (주석 안의 줄은 빈 줄이 아니다)
    std::vector<int> skippedLines;        ///< 렉서가 건너뛴 줄 번호. 렉서와 구문 트리의 줄 번호는 이 줄부터 하나씩 크다
};

/**
 * @struct TokenAlignment
 * @brief 원본의 코드 토큰과 포맷 결과의 코드 토큰을 맞춘 결과
 */
struct TokenAlignment
{
    static constexpr size_t kNone = static_cast<size_t>(-1);

    bool matched = false;          ///< 포매터가 바꾸기로 한 차이만 있으면 true
    std::vector<size_t> match;     ///< match[i]: 원본 토큰 i 의 짝인 결과 토큰의 번호. 포매터가 뺀 토큰이면 kNone
    std::vector<size_t> slot;      ///< slot[i]: 앞에 원본 토큰이 i개 있는 주석 앞에 와야 하는 결과 토큰의 수. 둘 자리가 없으면 kNone
    std::vector<size_t> previous;  ///< previous[i]: 원본 토큰 i 앞에서 가장 가까운, 결과에도 있는 원본 토큰의 번호. 없으면 kNone
};

/// 소스에서 코드 토큰과 주석을 찾는다. 문자열과 주석을 읽는 규칙은 렉서와 같다
ScannedSource scanSource(const std::string& source);

/**
 * @brief 원본의 토큰과 포맷 결과의 토큰을 앞에서부터 맞춘다
 *
 * 종류와 글자가 같으면 짝이다. 다를 때는 포매터가 바꾸는 아래의 것만 받아들인다.
 * - 괄호를 넣거나 뺀다
 * - ';' 와 배열 패턴의 끝 쉼표, 생성자의 접근 지정을 뺀다
 * - 접근 지정이 없는 클래스 멤버에 '공개' 를 쓴다
 * - 수와 문자열의 표기, 범위 반복의 '이'·'가' 를 고른다 (값은 구문 트리로, 보간은 matchInterpolations 로 비교한다)
 * - 요소 반복의 변수에 띄어 쓴 '로'·'으로' 를 붙인다
 */
TokenAlignment alignTokens(const std::vector<CodeToken>& source, const std::vector<CodeToken>& formatted);

/// 짝이 된 두 문자열의 보간을 견준 결과
enum class InterpolationMatch
{
    SAME,         ///< 잃은 것이 없다
    HAS_COMMENT,  ///< 원본의 보간 안에 주석이 있다
    DIFFERENT     ///< 보간의 수나 보간 안의 토큰이 다르다
};

/**
 * @brief 짝이 된 두 문자열의 보간 안을 토큰으로 견준다
 *
 * 파서는 "${" 부터 다음 "}" 까지를 따로 읽으면서 주석을 건너뛰고 식 뒤에 남은 글자를 보지 않는다.
 * 그래서 "${x // 단가}" 와 "${x, y}" 에서 잃은 것은 구문 트리의 비교로 알 수 없다.
 *
 * @param source 원본 문자열 토큰의 값
 * @param formatted 짝인 결과 문자열 토큰의 값
 */
InterpolationMatch matchInterpolations(const std::string& source, const std::string& formatted);

/**
 * @brief 주석 없이 포맷한 코드에 원본의 주석을 끼워 넣는다
 * @param source 원본
 * @param formatted 주석 없이 포맷한 코드
 * @param indentUnit 한 단계의 들여쓰기
 * @return 주석을 넣은 코드. 토큰이 맞지 않으면 formatted 를 그대로 돌려준다 (Formatter::verify 가 거부한다)
 */
std::string weaveComments(const ScannedSource& source, const std::string& formatted, const std::string& indentUnit);

} // namespace formatter
} // namespace kingsejong
