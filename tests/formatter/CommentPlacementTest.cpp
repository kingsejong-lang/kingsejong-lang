/**
 * @file CommentPlacementTest.cpp
 * @brief 포맷한 뒤에도 모든 주석이 같은 코드 토큰 사이에 있는지 확인하는 테스트
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include <gtest/gtest.h>
#include "ast/Visitor.h"
#include "formatter/Formatter.h"
#include "lexer/Lexer.h"
#include "parser/Parser.h"
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <sstream>

using namespace kingsejong;
using formatter::Formatter;
using formatter::FormatterOptions;
using lexer::TokenType;

namespace {

/// 파싱한 결과. 구문 오류가 있으면 program 이 비어 있다
std::unique_ptr<ast::Program> parse(const std::string& code)
{
    lexer::Lexer lexer(code);
    parser::Parser parser(lexer);
    auto program = parser.parseProgram();
    return parser.errors().empty() ? std::move(program) : nullptr;
}

/// kingsejong fmt 가 파일 하나에 하는 일
struct FormatResult
{
    bool parsed = false;    ///< 구문 오류 없이 읽었는지
    bool accepted = false;  ///< 파일을 덮어써도 된다고 판단했는지
    std::string text;       ///< 덮어쓸 내용
    std::string reason;     ///< 덮어쓰지 않는 이유
};

FormatResult formatSource(const std::string& code, const FormatterOptions& options = {})
{
    FormatResult result;
    auto program = parse(code);
    if (!program)
    {
        return result;
    }
    result.parsed = true;
    Formatter formatter(options);
    result.text = formatter.format(program.get(), code);
    result.accepted = !formatter.hasUnsupportedNodes() &&
                      Formatter::verify(program.get(), code, result.text, result.reason);
    return result;
}

/// 포맷이 성공해 expected 가 되고, 한 번 더 포맷해도 그대로인지 확인한다
void expectFormat(const std::string& code, const std::string& expected, const FormatterOptions& options = {})
{
    auto first = formatSource(code, options);
    EXPECT_TRUE(first.accepted) << first.reason << "\n" << first.text;
    EXPECT_EQ(first.text, expected);
    auto second = formatSource(first.text, options);
    EXPECT_TRUE(second.accepted) << second.reason;
    EXPECT_EQ(second.text, first.text) << "두 번 포맷한 결과가 다르다";
}

void expectUnchanged(const std::string& code)
{
    expectFormat(code, code);
}

struct TokenPosition
{
    std::string text;
    size_t offset = 0;
};

/// 소스의 코드 토큰과 바이트 위치
std::vector<lexer::Token> readTokens(const std::string& code, std::vector<size_t>& offsets)
{
    std::vector<size_t> lineStarts{0};
    for (size_t i = 0; i < code.size(); ++i)
    {
        if (code[i] == '\n') lineStarts.push_back(i + 1);
    }
    std::vector<lexer::Token> tokens;
    int skipped = 0;  // 렉서는 줄 끝의 "끝까지" 를 나눌 때 줄바꿈을 두 번 센다. 그때 열은 0 이하다
    lexer::Lexer lexer(code);
    for (auto token = lexer.nextToken(); token.type != TokenType::EOF_TOKEN; token = lexer.nextToken())
    {
        offsets.push_back(lineStarts.at(static_cast<size_t>(token.location.line - skipped - 1)) +
                          static_cast<size_t>(token.location.column) - 1);
        skipped += token.location.column <= 0;
        tokens.push_back(token);
    }
    return tokens;
}

/// 포매터가 바꾸지 않는 토큰만, 바뀔 수 있는 표기는 종류로 바꿔서 돌려준다.
/// verify() 의 판단에 기대지 않고 주석의 자리를 확인하는 데 쓴다
std::vector<TokenPosition> stableTokens(const std::string& code)
{
    std::vector<size_t> offsets;
    const auto tokens = readTokens(code, offsets);
    std::vector<TokenPosition> stable;
    for (size_t i = 0; i < tokens.size(); ++i)
    {
        TokenType next = i + 1 < tokens.size() ? tokens[i + 1].type : TokenType::EOF_TOKEN;
        std::string text = tokens[i].literal;
        switch (tokens[i].type)
        {
            case TokenType::LPAREN:
            case TokenType::RPAREN:
            case TokenType::SEMICOLON:
            case TokenType::GONGGAE:
                continue;
            case TokenType::BIGONGGAE:
                if (next == TokenType::SAENGSEONGJA) continue;
                break;
            case TokenType::COMMA:
                if (next == TokenType::RBRACKET) continue;
                break;
            case TokenType::INTEGER:
            case TokenType::FLOAT:
            case TokenType::STRING:
                text = "<" + lexer::tokenTypeToString(tokens[i].type) + ">";
                break;
            case TokenType::JOSA_I:
            case TokenType::JOSA_GA:
                text = "<이/가>";
                break;
            case TokenType::JOSA_RO:
            case TokenType::JOSA_EURO:
                // 요소 반복의 변수에 띄어 쓴 조사는 붙여 쓴다
                if (i >= 2 && tokens[i - 2].type == TokenType::E_DAEHAE)
                {
                    stable.back().text += text;
                    continue;
                }
                break;
            default:
                break;
        }
        stable.push_back({text, offsets[i]});
    }
    return stable;
}

/// 주석 하나(마커)의 앞뒤에 있는 토큰이 두 소스에서 같은지
bool sameNeighbours(const std::string& before, const std::string& after, const std::string& marker)
{
    size_t beforeAt = before.find(marker);
    size_t afterAt = after.find(marker);
    if (afterAt == std::string::npos || after.find(marker, afterAt + 1) != std::string::npos)
    {
        return false;
    }
    auto a = stableTokens(before);
    auto b = stableTokens(after);
    if (!std::equal(a.begin(), a.end(), b.begin(), b.end(),
                    [](const auto& x, const auto& y) { return x.text == y.text; }))
    {
        return false;
    }
    auto countBefore = [](const std::vector<TokenPosition>& tokens, size_t at) {
        return std::count_if(tokens.begin(), tokens.end(), [at](const auto& t) { return t.offset < at; });
    };
    return countBefore(a, beforeAt) == countBefore(b, afterAt);
}

/// 주석을 하나씩 넣어 포맷해 본 결과의 수
struct Tally
{
    size_t inputs = 0;    ///< 구문 오류 없이 읽힌 입력
    size_t kept = 0;      ///< 같은 자리에 남은 것
    size_t rejected = 0;  ///< 포매터가 거부한 것
};

/// code 의 토큰 경계마다(maxBoundaries 보다 많으면 고르게 뽑아) 세 종류의 주석을 하나씩 넣고 포맷한다
void insertComments(const std::string& name, const std::string& code, size_t maxBoundaries, Tally& tally)
{
    static const std::string kMarker = "주석표시";
    static const std::vector<std::string> kComments = {
        " /* " + kMarker + " */ ", "\n// " + kMarker + "\n", " # " + kMarker + "\n"};

    std::vector<size_t> offsets;
    readTokens(code, offsets);
    offsets.push_back(code.size());
    const size_t count = std::min(offsets.size(), maxBoundaries);
    for (size_t n = 0; n < count; ++n)
    {
        size_t i = (2 * n + 1) * offsets.size() / (2 * count);
        for (const auto& comment : kComments)
        {
            std::string input = code;
            input.insert(offsets[i], comment);
            auto first = formatSource(input);
            if (!first.parsed)
            {
                continue;
            }
            ++tally.inputs;
            if (!first.accepted)
            {
                ++tally.rejected;
                continue;
            }
            std::string where = name + " 의 토큰 " + std::to_string(i) + " 앞에 넣은" + comment;
            if (!sameNeighbours(input, first.text, kMarker))
            {
                ADD_FAILURE() << where << " 이 옮겨졌는데 성공했다";
                continue;
            }
            ++tally.kept;
            auto second = formatSource(first.text);
            EXPECT_TRUE(second.accepted) << where << ": " << second.reason;
            EXPECT_TRUE(second.text == first.text) << where << ": 두 번 포맷한 결과가 다르다";
        }
    }
}

/// 구문 트리의 노드 종류마다 하나 이상 있고, 포매터가 토큰을 더하거나 빼는 곳을 모두 지나는 입력
const std::vector<std::string>& everyNodeKindSources()
{
    static const std::vector<std::string> sources = {
        "클래스 점 상속 셋 { 정수 x\n"
        "비공개 문자열 s = '가\"나'\n"
        "비공개 생성자(a, 정수 b) { 상위(a); 자신.x = b }\n"
        "함수 g() { 반환 자신.x } }\n",
        "비율 = 1.50; 큰수 = 1.0e3; 번호 = 007; 색 = 0xFF\n",
        "이름 = \"가\\t나\"; 출력(\"안녕 ${이름} ${1+2}\")\n",
        "답 = [1, 2] 에 대해 { [a, 2,] when (a > 0) -> ((a))\n"
        "n -> -1\n"
        "_ -> 0 }\n",
        "만약 ((참) && !거짓) { x = 1 } 아니면 만약 (거짓) { x = 2 } 아니면 { x = (1 + 2) * 3 }\n",
        "반복 (x < 3) { 중단; 계속 }\n",
        "3번 반복한다 { 출력(1) }\n",
        "(a + b) * c번 반복한다 { }\n",
        "점수가 1부터 3까지 반복 하라 { 출력(점수) }\n",
        "[1, 2] 각각에 대해 값으로 { 출력(값) }\n",
        "[1, 2] 각각에 대해 값 으로 반복한다 { 출력(값) }\n",
        "시도 { 가져오기 'stdlib/math'\n"
        "던지다 (\"가\") } 오류 (e) { 출력(e) } 마지막 { }\n",
        "가져오기(\"stdlib/math\")\n",
        "{ 정수 a = 1 }\n",
        "f = 함수(a) { 반환 a }\n"
        "비동기 함수 h(a) { 반환 대기 f(a) }\n"
        "k = 비동기 함수() { }\n",
        "출력(1 + 함수() { 반환 1 }(), -함수() { }, 함수(a) { 반환 a }(1)[0])\n",
        "b = [3, 1]을 정렬한다(); c = b[0부터 1까지 2씩]; d = {\"k\": b[0]}\n"};
    return sources;
}

class KindCollector : public ast::Visitor
{
public:
    std::set<ast::NodeType> kinds;
    bool enter(ast::Node& node) override
    {
        kinds.insert(node.type());
        return true;
    }
};

} // namespace

// ============================================================================
// 블록 주석
// ============================================================================

TEST(CommentPlacementTest, KeepsBlockComments)
{
    expectFormat(
        "/* 급여 계산기\n   담당: 재무팀 */\n정수 급여 = 100\n/* 출력(급여 * 2) */\n출력(급여) /* 끝 */\n"
        "출력(\"/* 문자열 */ # 아님\")\n",
        "/* 급여 계산기\n   담당: 재무팀 */\n정수 급여 = 100\n/* 출력(급여 * 2) */\n출력(급여)  /* 끝 */\n"
        "출력(\"/* 문자열 */ # 아님\")\n");
}

TEST(CommentPlacementTest, DoesNotReadCommentsInsideComments)
{
    expectUnchanged("/* a # b */\n출력(1)\n");
    expectUnchanged("/* a // b */\n// c /* d\n출력(1)  # e */\n");
}

TEST(CommentPlacementTest, KeepsTheInsideOfMultilineCommentsAsWritten)
{
    expectFormat("함수 f() {\n/* 첫 줄\n      둘째 줄\n\n  셋째 줄 */\n반환 1\n}\n",
                 "함수 f() {\n    /* 첫 줄\n      둘째 줄\n\n  셋째 줄 */\n    반환 1\n}\n");
}

TEST(CommentPlacementTest, RejectsUnclosedBlockComments)
{
    auto result = formatSource("출력(1)\n/* 닫히지 않은\n");
    ASSERT_TRUE(result.parsed);
    EXPECT_FALSE(result.accepted);
    EXPECT_EQ(result.reason, "닫히지 않은 블록 주석이 있습니다 (2줄)");
    EXPECT_FALSE(formatSource("출력(1)\n/*/\n").accepted);
}

TEST(CommentPlacementTest, IgnoresCommentMarksInsideStrings)
{
    expectUnchanged("x = 1\n출력(\"${x + 1} # 가 // 나 /* 다 */\")  # 주석\n");
    expectFormat("x = '\\'# 가'  // 나\n", "x = \"'# 가\"  // 나\n");
}

// ============================================================================
// 주석의 자리
// ============================================================================

TEST(CommentPlacementTest, KeepsCommentsInFrontOfMatchCases)
{
    expectUnchanged(
        "정수 x = 1\n문자열 r = x 에 대해 {\n    // 하나일 때\n    1 -> \"하나\"\n    // 나머지\n"
        "    _ -> \"기타\"\n}\n출력(r)\n");
}

TEST(CommentPlacementTest, KeepsClassMembersInTheOrderWritten)
{
    std::string code =
        "클래스 계좌 {\n    // 메서드가 먼저 온다\n    공개 함수 조회() {\n        반환 1\n    }\n"
        "    // 잔액 필드\n    공개 정수 잔액\n    // 만들 때\n    생성자() {\n        자신.잔액 = 0\n    }\n"
        "    비공개 문자열 이름  // 끝\n}\n";
    expectUnchanged(code);
    // 한 줄에 여러 멤버가 있으면 열의 순서를 따른다
    expectFormat("클래스 점 { 함수 g() { 반환 1 } 정수 x 함수 h() { 반환 2 } }\n",
                 "클래스 점 {\n    공개 함수 g() { 반환 1 }\n    공개 정수 x\n    공개 함수 h() { 반환 2 }\n}\n");
}

TEST(CommentPlacementTest, KeepsCommentsNextToElementsAndArguments)
{
    expectUnchanged(
        "설정 = {\n    // 이름\n    \"이름\": \"가\",  // 표시용\n    \"나이\": 3\n}\n"
        "출력(추가([1],  // 첫째\n    2))\n");
}

TEST(CommentPlacementTest, KeepsCommentsBetweenClauses)
{
    expectUnchanged(
        "만약 (참) {\n    출력(1)\n}\n// 그렇지 않으면\n아니면 {\n    출력(2)\n}\n"
        "시도 {\n    출력(3)\n}\n// 실패하면\n오류 (e) {\n    출력(e)\n}\n");
}

TEST(CommentPlacementTest, DoesNotIndentClausesAfterCommentsBehindClosingBraces)
{
    expectUnchanged(
        "만약 (참) {\n    출력(1)\n}  // 끝\n아니면 {\n    출력(2)\n}\n"
        "시도 {\n    출력(3)\n}  # 끝\n오류 (e) {\n    출력(e)\n}  # 끝\n마지막 {\n    출력(4)\n}\n");
    // 블록 안에서는 "}" 가 있는 줄의 들여쓰기로 잇고, 사이의 빈 줄은 남기지 않는다
    expectFormat("함수 f() {\n만약 (참) {\n반환 1\n} /* 가 */ // 나\n\n아니면 만약 (거짓) {\n반환 2\n} # 다\n// 라\n아니면 { }\n}\n",
                 "함수 f() {\n    만약 (참) {\n        반환 1\n    } /* 가 */  // 나\n    아니면 만약 (거짓) {\n"
                 "        반환 2\n    }  # 다\n    // 라\n    아니면 {}\n}\n");
}

TEST(CommentPlacementTest, KeepsCommentsInTheMiddleOfALine)
{
    expectFormat("출력(1, /* 둘째 */2) /* 가 */ /* 나 */ # 다\n", "출력(1, /* 둘째 */ 2)  /* 가 */  /* 나 */  # 다\n");
    expectFormat("함수 f(a /* 첫째 */, b) { /* 본문 */ 반환 a }\n",
                 "함수 f(a /* 첫째 */ , b) { /* 본문 */ 반환 a }\n");
    expectFormat("출력(1,\n// 둘째\n2)\n", "출력(1,\n    // 둘째\n    2)\n");
}

TEST(CommentPlacementTest, KeepsCommentsBeforeClosingBrackets)
{
    expectFormat("함수 f() {\n반환 1\n\n// 끝\n\n}\nx = [\n1\n# 하나 더\n]\n",
                 "함수 f() {\n    반환 1\n\n    // 끝\n}\nx = [\n    1\n    # 하나 더\n]\n");
}

TEST(CommentPlacementTest, WritesEachOwnLineCommentOnItsOwnLine)
{
    expectFormat("x = 1\n\n/* 가 */ # 나\n\ny = 2\n", "x = 1\n\n/* 가 */\n# 나\n\ny = 2\n");
    expectFormat("/* 가 */ x = 1\n\ny = 2\n", "/* 가 */\nx = 1\n\ny = 2\n");
}

TEST(CommentPlacementTest, KeepsCommentsAroundTokensTheFormatterAdds)
{
    // '공개' 는 다음 토큰의 일부다
    expectFormat("클래스 점 {\n    // 가로\n    정수 x\n}\n", "클래스 점 {\n    // 가로\n    공개 정수 x\n}\n");
    expectFormat("클래스 점 {\n    정수 x  # 가로\n}\n", "클래스 점 {\n    공개 정수 x  # 가로\n}\n");
    // 넣은 '(' 는 다음 토큰의, 넣은 ')' 는 앞 토큰의 일부다
    expectFormat("출력(1 + /* 가 */ 함수() { 반환 1 } /* 나 */)\n",
                 "출력(1 + /* 가 */ (함수() { 반환 1 }) /* 나 */ )\n");
    // 원본의 호출 괄호를 넣은 괄호와 혼동하지 않는다
    expectFormat("x = 함수() { 반환 1 }(/* 인자 없음 */)\n", "x = (함수() { 반환 1 })( /* 인자 없음 */ )\n");
}

TEST(CommentPlacementTest, KeepsCommentsAroundTokensTheFormatterDrops)
{
    expectFormat("x = 1; // 가\n가져오기(/* 나 */ \"stdlib/math\") // 다\n",
                 "x = 1  // 가\n가져오기 /* 나 */ \"stdlib/math\"  // 다\n");
    // 앞의 코드가 빠지면 다음 토큰을 따라간다
    expectFormat("클래스 점 {\n정수 x\n\n공개 /* 만들 때 */ 생성자() { }\n}\n",
                 "클래스 점 {\n    공개 정수 x\n\n    /* 만들 때 */\n    생성자() {}\n}\n");
}

TEST(CommentPlacementTest, KeepsCommentsWithoutCodeAround)
{
    expectUnchanged("출력(1)\n\n// 끝\n/* 정말 끝 */\n");
    expectUnchanged("// 주석만\n\n/* 있는 파일 */\n");
    expectUnchanged("");
}

TEST(CommentPlacementTest, FollowsTheIndentOptions)
{
    FormatterOptions tabs;
    tabs.useSpaces = false;
    expectFormat("클래스 점 {\n  // 가\n  공개 함수 f() {\n  반환 g(1, // 나\n  2)\n  // 다\n  }\n}\n",
                 "클래스 점 {\n\t// 가\n\t공개 함수 f() {\n\t\t반환 g(1,  // 나\n\t\t\t2)\n\t\t// 다\n\t}\n}\n", tabs);
    FormatterOptions two;
    two.indentSize = 2;
    expectFormat("함수 f() {\n// 가\n반환 1\n}\n", "함수 f() {\n  // 가\n  반환 1\n}\n", two);
}

TEST(CommentPlacementTest, KeepsBlankLinesStable)
{
    // 주석 때문에 갈라진 줄 사이의 빈 줄을 문장 앞의 빈 줄로 옮기지 않는다
    expectFormat("클래스 점 {\n정수 a\n공개 // 가\n\n정수 x\n}\n",
                 "클래스 점 {\n    공개 정수 a\n    공개  // 가\n        정수 x\n}\n");
    expectFormat("만약 (참) {\n} 아니면 // 가\n\n만약 (거짓) {\n}\n",
                 "만약 (참) {\n} 아니면  // 가\n    만약 (거짓) {\n}\n");
    // 주석 안의 빈 줄은 문장을 나누지 않는다
    expectFormat("x = 1 /* 가\n\n*/ y = 2\n", "x = 1  /* 가\n\n*/\ny = 2\n");
    expectFormat("x = 1\n; y = 2 // 가 {\n\nz = 3\n", "x = 1\ny = 2  // 가 {\n\nz = 3\n");
}

TEST(CommentPlacementTest, JoinsTheParticleOfTheLoopVariable)
{
    expectFormat("[1, 2] 각각에 대해 값 으로 { 출력(값) } // 가\n", "[1, 2] 각각에 대해 값으로 { 출력(값) }  // 가\n");
    // 한 낱말이 되는 두 토큰 사이에는 주석을 둘 자리가 없다
    EXPECT_FALSE(formatSource("[1, 2] 각각에 대해 값 /* 가 */ 으로 { 출력(값) }\n").accepted);
}

TEST(CommentPlacementTest, KeepsBlankLinesAfterRangeEndingAtLineEnd)
{
    // 렉서는 "끝까지" 바로 뒤의 줄바꿈을 두 번 센다. 그 뒤의 문장도 자기 앞의 빈 줄과 주석을 지킨다
    expectFormat("끝 = 3\ni가 1부터 끝까지\n{\n출력(i)  // 가\n}\n\n// 나\nx = 1\n\ny = 함수() { 반환 1 }  // 다\nz = 2",
                 "끝 = 3\ni가 1부터 끝까지 {\n    출력(i)  // 가\n}\n\n// 나\nx = 1\n\n"
                 "y = 함수() { 반환 1 }  // 다\nz = 2\n");
}

TEST(CommentPlacementTest, ReadsWindowsLineEndings)
{
    expectFormat("x = 1  # 가\r\n\r\n// 나\r\ny = 2\r\n", "x = 1  # 가\n\n// 나\ny = 2\n");
}

// ============================================================================
// 덮어쓰기 전의 확인
// ============================================================================

TEST(CommentPlacementTest, VerifyRejectsLostAndMovedComments)
{
    std::string code = "f(1, /* 가 */ 2)  # 나\n";
    auto program = parse(code);
    ASSERT_NE(program, nullptr);
    std::string reason;
    EXPECT_TRUE(Formatter::verify(program.get(), code, "f(1, /* 가 */\n2) # 나\n", reason)) << reason;

    EXPECT_FALSE(Formatter::verify(program.get(), code, "f(1, 2)  # 나\n", reason));
    EXPECT_EQ(reason, "포맷 결과에서 주석이 사라지거나 순서가 바뀌었습니다");
    EXPECT_FALSE(Formatter::verify(program.get(), code, "f(1, // 가\n2)  # 나\n", reason));
    EXPECT_EQ(reason, "포맷 결과에서 주석이 사라지거나 순서가 바뀌었습니다");
    EXPECT_FALSE(Formatter::verify(program.get(), code, "f(1 /* 가 */, 2)  # 나\n", reason));
    EXPECT_EQ(reason, "포맷 결과에서 주석이 다른 코드 옆으로 옮겨졌습니다");
}

TEST(CommentPlacementTest, VerifyRejectsTokensTheFormatterDoesNotChange)
{
    // 구문 트리는 같아도 포매터가 바꾸기로 한 토큰이 아니다
    std::string code = "[1] 에 대해 { [a, b] -> 1 }\n";
    auto program = parse(code);
    ASSERT_NE(program, nullptr);
    std::string reason;
    EXPECT_FALSE(Formatter::verify(program.get(), code, "[1] 에 대해 { [a, b,] -> 1 }\n", reason));
    EXPECT_EQ(reason, "포맷 결과의 토큰이 원본과 다릅니다");
    // 닫는 괄호가 빠진 파일을 고쳐 쓰지 않는다
    EXPECT_FALSE(formatSource("함수 f() {\n    반환 1  # 가\n").accepted);
}

// ============================================================================
// 모든 토큰 경계
// ============================================================================

TEST(CommentPlacementTest, EveryNodeKind)
{
    KindCollector collector;
    Tally tally;
    for (const auto& source : everyNodeKindSources())
    {
        auto program = parse(source);
        ASSERT_NE(program, nullptr) << source;
        ast::walk(program.get(), collector);
        EXPECT_TRUE(formatSource(source).accepted) << source;
        insertComments(source, source, source.size(), tally);
    }
    RecordProperty("inputs", static_cast<int>(tally.inputs));
    RecordProperty("rejected", static_cast<int>(tally.rejected));
    EXPECT_GE(tally.kept * 100, tally.inputs * 97) << tally.kept << "/" << tally.inputs;

    // 문법에 노드가 늘면 위 입력에도 더해야 한다. 아래 셋은 파서가 만들지 않는다
    collector.kinds.insert({ast::NodeType::FOR_STATEMENT, ast::NodeType::ASSIGNMENT_EXPRESSION,
                            ast::NodeType::NEW_EXPRESSION});
    for (int kind = 0; kind <= static_cast<int>(ast::NodeType::NEW_EXPRESSION); ++kind)
    {
        auto type = static_cast<ast::NodeType>(kind);
        EXPECT_TRUE(collector.kinds.count(type)) << ast::nodeTypeToString(type) << " 가 든 입력이 없다";
    }
}

// 평소에는 파일마다 몇 자리만 본다. 환경 변수 KSJ_FMT_ALL_BOUNDARIES=1 이면 자리를 넉넉히 뽑는다
// (ctest 의 fmt-comment-boundaries). 다른 시험을 모두 합친 것보다 오래 걸리기 때문이다
TEST(CommentPlacementTest, TokenBoundariesOfExamplesAndStdlib)
{
    const char* value = std::getenv("KSJ_FMT_ALL_BOUNDARIES");
    const bool all = value && std::string(value) == "1";
    std::vector<std::filesystem::path> files;
    for (const char* folder : {"examples", "stdlib"})
    {
        ASSERT_TRUE(std::filesystem::is_directory(folder)) << "저장소 루트에서 실행해야 한다";
        for (const auto& entry : std::filesystem::directory_iterator(folder))
        {
            if (entry.path().extension() == ".ksj") files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());

    Tally tally;
    for (const auto& path : files)
    {
        std::ifstream file(path);
        std::string code((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        // 입력 하나에 드는 시간은 파일 크기에 비례하므로, 큰 파일에서는 자리를 적게 고른다
        size_t size = std::max<size_t>(1, code.size());
        size_t boundaries = all ? std::clamp<size_t>(70000 / size, 8, 40) : std::clamp<size_t>(9000 / size, 1, 4);
        insertComments(path.string(), code, boundaries, tally);
    }
    RecordProperty("inputs", static_cast<int>(tally.inputs));
    RecordProperty("kept", static_cast<int>(tally.kept));
    RecordProperty("rejected", static_cast<int>(tally.rejected));
    EXPECT_GE(tally.inputs, all ? 5000u : 400u);
    EXPECT_GE(tally.kept * 100, tally.inputs * 97) << tally.kept << "/" << tally.inputs;
}
