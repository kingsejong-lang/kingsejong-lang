/**
 * @file PatternParseTest.cpp
 * @brief 배열 패턴 종료, 음수 리터럴 패턴, 패턴 매칭 오류 복구 테스트
 */

#include <gtest/gtest.h>
#include "ast/Expression.h"
#include "ast/Node.h"
#include "ast/Statement.h"
#include "lexer/Lexer.h"
#include "parser/Parser.h"

using namespace kingsejong;

namespace {

struct ParseResult {
    std::unique_ptr<ast::Program> program;
    std::vector<std::string> errors;
    std::vector<parser::Parser::ParseError> details;
};

ParseResult parseCode(const std::string& code)
{
    lexer::Lexer lexer(code);
    parser::Parser parser(lexer);
    auto program = parser.parseProgram();
    return ParseResult{std::move(program), parser.errors(), parser.errorDetails()};
}

const ast::MatchExpression* firstMatchExpression(const ast::Program* program)
{
    if (!program || program->statements().empty())
    {
        return nullptr;
    }
    auto* exprStmt = ast::node_cast<ast::ExpressionStatement>(program->statements()[0].get());
    if (!exprStmt)
    {
        return nullptr;
    }
    if (auto* match = ast::node_cast<ast::MatchExpression>(exprStmt->expression()))
    {
        return match;
    }
    if (auto* call = ast::node_cast<ast::CallExpression>(exprStmt->expression()))
    {
        if (!call->arguments().empty())
        {
            return ast::node_cast<ast::MatchExpression>(call->arguments()[0].get());
        }
    }
    return nullptr;
}

} // namespace

// ============================================================================
// 배열 패턴 종료 규칙 (4.1)
// ============================================================================

TEST(PatternParseTest, ArrayPatternMissingCommaTerminatesWithLocation)
{
    auto res = parseCode("x = [1]\n출력(x 에 대해 { [a b] -> 1 _ -> 2 })");
    ASSERT_EQ(res.errors.size(), 1u);
    EXPECT_EQ(res.errors[0], "배열 패턴의 요소 뒤에는 ',' 나 ']' 가 와야 합니다.");
    EXPECT_EQ(res.details[0].location.line, 2);
    EXPECT_EQ(res.details[0].location.column, 26); // 'b' 위치 (바이트 열)
}

TEST(PatternParseTest, ArrayPatternUnclosedAtEofPointsToOpeningBracket)
{
    auto r1 = parseCode("x = [1]\nx 에 대해 { [a");
    ASSERT_EQ(r1.errors.size(), 1u);
    EXPECT_EQ(r1.errors[0], "배열 패턴이 닫히지 않았습니다. 이 '[' 에 맞는 ']' 가 없습니다.");
    EXPECT_EQ(r1.details[0].location.line, 2);
    EXPECT_EQ(r1.details[0].location.column, 16); // 여는 '[' 위치 (바이트 열)

    auto r2 = parseCode("x = [1]\nx 에 대해 { [a, [b,");
    ASSERT_EQ(r2.errors.size(), 1u);
    EXPECT_EQ(r2.errors[0], "배열 패턴이 닫히지 않았습니다. 이 '[' 에 맞는 ']' 가 없습니다.");
    EXPECT_EQ(r2.details[0].location.line, 2);
    EXPECT_EQ(r2.details[0].location.column, 20); // 안쪽 '[' 위치 (바이트 열)
}

TEST(PatternParseTest, ArrayPatternRestSyntaxRemainsSingleSyntaxError)
{
    auto res = parseCode("x = [1]\n출력(x 에 대해 { [a, ...b] -> 1 _ -> 2 })");
    ASSERT_EQ(res.errors.size(), 1u);
    EXPECT_NE(res.errors[0].find("알 수 없는 패턴"), std::string::npos);
    EXPECT_EQ(res.details[0].location.line, 2);
    EXPECT_EQ(res.details[0].location.column, 27); // '...' 시작 위치
}

TEST(PatternParseTest, NestedArrayPatternMissingCommaTerminates)
{
    auto res = parseCode("출력(x 에 대해 { [[a b], c] -> 1 _ -> 2 })");
    ASSERT_EQ(res.errors.size(), 1u);
    EXPECT_EQ(res.errors[0], "배열 패턴의 요소 뒤에는 ',' 나 ']' 가 와야 합니다.");
    EXPECT_EQ(res.details[0].location.line, 1);
    EXPECT_EQ(res.details[0].location.column, 27); // 'b' 위치
}

TEST(PatternParseTest, ArrayPatternGroupedElementTerminates)
{
    auto res = parseCode("출력(x 에 대해 { [(a)] -> 1 _ -> 2 })");
    ASSERT_EQ(res.errors.size(), 1u);
    EXPECT_NE(res.errors[0].find("알 수 없는 패턴"), std::string::npos);
    EXPECT_EQ(res.details[0].location.line, 1);
    EXPECT_EQ(res.details[0].location.column, 24); // '(' 위치
}

TEST(PatternParseTest, MatchCaseFunctionWithoutBraceDoesNotLoopOnFollowingIndex)
{
    auto res = parseCode("0에 대해{이름->함수()이름}출력[+");
    EXPECT_FALSE(res.errors.empty());
}

TEST(PatternParseTest, ArrayPatternArbitraryUnexpectedTokensTerminate)
{
    const std::vector<std::string> inputs = {
        "출력(x 에 대해 { [a = 1] -> 1 _ -> 2 })",
        "출력(x 에 대해 { [1..2] -> 1 _ -> 2 })",
        "출력(x 에 대해 { [a, , b] -> 1 _ -> 2 })",
        "출력(x 에 대해 { [a:b] -> 1 _ -> 2 })",
        "출력(x 에 대해 { [{] -> 1 _ -> 2 })",
    };

    for (const auto& code : inputs)
    {
        auto res = parseCode(code);
        EXPECT_FALSE(res.errors.empty()) << code;
    }
}

TEST(PatternParseTest, ArrayPatternWithExpressionAndTrailingCommaRemainValid)
{
    auto r1 = parseCode("출력([1, 3] 에 대해 { [a, 1 + 2] -> a _ -> 0 })");
    EXPECT_TRUE(r1.errors.empty()) << (r1.errors.empty() ? "" : r1.errors[0]);

    auto r2 = parseCode("출력([1] 에 대해 { [a,] -> a _ -> 0 })");
    EXPECT_TRUE(r2.errors.empty()) << (r2.errors.empty() ? "" : r2.errors[0]);
}

// ============================================================================
// 단일 오류 규칙과 중괄호 깊이 경계 사례 (4.1)
// ============================================================================

TEST(PatternParseTest, MissingArrowProducesSingleErrorAtNextToken)
{
    auto res = parseCode("출력(1 에 대해 { 1 2 -> 3 _ -> 4 })");
    ASSERT_EQ(res.errors.size(), 1u);
    EXPECT_EQ(res.errors[0], "패턴 매칭 케이스에는 '->'가 필요합니다");
    EXPECT_EQ(res.details[0].location.line, 1);
    EXPECT_EQ(res.details[0].location.column, 25); // '2' 위치
}

TEST(PatternParseTest, BodyFailureDoesNotEmitDuplicateError)
{
    auto res = parseCode(R"(출력(1 에 대해 { 1 -> { "a" } _ -> 2 }))");
    ASSERT_EQ(res.errors.size(), 1u);
    EXPECT_EQ(res.details[0].location.line, 1);
    EXPECT_EQ(res.details[0].location.column, 34); // 안쪽 '}' 위치
}

TEST(PatternParseTest, GuardFailureStopsWithSingleError)
{
    auto res = parseCode("출력(1 에 대해 { n when -> 1 _ -> 2 })");
    ASSERT_EQ(res.errors.size(), 1u);
    EXPECT_EQ(res.details[0].location.line, 1);
    EXPECT_EQ(res.details[0].location.column, 30); // '->' 위치
}

TEST(PatternParseTest, FailureAtBraceTokensProducesSingleError)
{
    auto r1 = parseCode("출력(1 에 대해 { {} -> 1 _ -> 2 })");
    EXPECT_EQ(r1.errors.size(), 1u);

    auto r2 = parseCode("출력(1 에 대해 { [a })");
    EXPECT_EQ(r2.errors.size(), 1u);

    auto r3 = parseCode("출력(1 에 대해 { [a, })");
    EXPECT_EQ(r3.errors.size(), 1u);

    auto r4 = parseCode("출력(1 에 대해 { 1 -> })");
    EXPECT_EQ(r4.errors.size(), 1u);
}

TEST(PatternParseTest, BraceDepthBoundaryCasesRecoverForNextStatement)
{
    auto r1 = parseCode("출력(1 에 대해 { 1 -> { \"a\" } _ -> 2 })\n출력(9)");
    ASSERT_EQ(r1.errors.size(), 1u);
    EXPECT_EQ(r1.details[0].location.line, 1);
    EXPECT_EQ(r1.details[0].location.column, 34); // 안쪽 '}' 위치
    ASSERT_NE(r1.program, nullptr);
    EXPECT_EQ(r1.program->statements().size(), 2u);

    auto r2 = parseCode("출력(1 에 대해 { 1 -> 2 에 대해 { [a b] -> 1 } _ -> 2 })\n출력(9)");
    ASSERT_EQ(r2.errors.size(), 1u);
    EXPECT_EQ(r2.errors[0], "배열 패턴의 요소 뒤에는 ',' 나 ']' 가 와야 합니다.");
    EXPECT_EQ(r2.details[0].location.line, 1);
    EXPECT_EQ(r2.details[0].location.column, 46); // 'b' 위치
    ASSERT_NE(r2.program, nullptr);
    EXPECT_EQ(r2.program->statements().size(), 2u);

    auto r3 = parseCode("출력(1 에 대해 { n when {\"a\": 1} 2 _ -> 3 })\n출력(9)");
    ASSERT_EQ(r3.errors.size(), 1u);
    EXPECT_EQ(r3.errors[0], "패턴 매칭 케이스에는 '->'가 필요합니다");
    EXPECT_EQ(r3.details[0].location.line, 1);
    EXPECT_EQ(r3.details[0].location.column, 39); // '2' 위치
    ASSERT_NE(r3.program, nullptr);
    EXPECT_EQ(r3.program->statements().size(), 2u);
}

TEST(PatternParseTest, ValidMatchBodiesWithBracesAndTrailingUnclosedMatch)
{
    auto valid = parseCode("출력(1 에 대해 {\n  1 -> 함수() { 반환 10 }\n  2 -> { \"a\": 1 }\n  _ -> 0\n})");
    EXPECT_TRUE(valid.errors.empty()) << (valid.errors.empty() ? "" : valid.errors[0]);

    auto unclosed = parseCode("1 에 대해 { 1 -> 2");
    ASSERT_EQ(unclosed.errors.size(), 1u);
    EXPECT_EQ(unclosed.errors[0], "패턴 매칭에는 '}'가 필요합니다");
}

// ============================================================================
// 음수 리터럴 패턴 (4.2)
// ============================================================================

TEST(PatternParseTest, NegativeIntegerPatternFoldsToIntegerLiteral)
{
    auto res = parseCode(R"(출력(x 에 대해 { -1 -> "음" _ -> "기타" }))");
    ASSERT_TRUE(res.errors.empty()) << (res.errors.empty() ? "" : res.errors[0]);

    const auto* match = firstMatchExpression(res.program.get());
    ASSERT_NE(match, nullptr);
    ASSERT_EQ(match->cases().size(), 2u);

    const auto* litPat = ast::node_cast<ast::LiteralPattern>(match->cases()[0].pattern());
    ASSERT_NE(litPat, nullptr);

    const auto* intLit = ast::node_cast<ast::IntegerLiteral>(litPat->value());
    ASSERT_NE(intLit, nullptr);
    EXPECT_EQ(intLit->value(), -1);
    EXPECT_TRUE(intLit->spelling().empty());
    EXPECT_EQ(intLit->location().line, 1);
    EXPECT_EQ(intLit->location().column, 23); // '-' 위치 (바이트 열)
    EXPECT_EQ(litPat->location().line, 1);
    EXPECT_EQ(litPat->location().column, 23);
}

TEST(PatternParseTest, NegativeFloatPatternFoldsToFloatLiteral)
{
    auto res = parseCode(R"(출력(y 에 대해 { -2.5 -> "맞음" _ -> "틀림" }))");
    ASSERT_TRUE(res.errors.empty()) << (res.errors.empty() ? "" : res.errors[0]);

    const auto* match = firstMatchExpression(res.program.get());
    ASSERT_NE(match, nullptr);
    ASSERT_EQ(match->cases().size(), 2u);

    const auto* litPat = ast::node_cast<ast::LiteralPattern>(match->cases()[0].pattern());
    ASSERT_NE(litPat, nullptr);

    const auto* floatLit = ast::node_cast<ast::FloatLiteral>(litPat->value());
    ASSERT_NE(floatLit, nullptr);
    EXPECT_DOUBLE_EQ(floatLit->value(), -2.5);
    EXPECT_TRUE(floatLit->spelling().empty());
    EXPECT_EQ(floatLit->location().line, 1);
    EXPECT_EQ(floatLit->location().column, 23); // '-' 위치 (바이트 열)
}

TEST(PatternParseTest, NegativeHexAndScientificPreserveSpelling)
{
    auto res = parseCode("출력(x 에 대해 {\n  -0x10 -> 1\n  -1e3 -> 2\n  _ -> 0\n})");
    ASSERT_TRUE(res.errors.empty()) << (res.errors.empty() ? "" : res.errors[0]);

    const auto* match = firstMatchExpression(res.program.get());
    ASSERT_NE(match, nullptr);
    ASSERT_EQ(match->cases().size(), 3u);

    const auto* hexPat = ast::node_cast<ast::LiteralPattern>(match->cases()[0].pattern());
    ASSERT_NE(hexPat, nullptr);
    const auto* hexLit = ast::node_cast<ast::IntegerLiteral>(hexPat->value());
    ASSERT_NE(hexLit, nullptr);
    EXPECT_EQ(hexLit->value(), -16);
    EXPECT_EQ(hexLit->spelling(), "-0x10");

    const auto* sciPat = ast::node_cast<ast::LiteralPattern>(match->cases()[1].pattern());
    ASSERT_NE(sciPat, nullptr);
    const auto* sciLit = ast::node_cast<ast::FloatLiteral>(sciPat->value());
    ASSERT_NE(sciLit, nullptr);
    EXPECT_DOUBLE_EQ(sciLit->value(), -1000.0);
    EXPECT_EQ(sciLit->spelling(), "-1e3");
}

TEST(PatternParseTest, NegativeBinaryExpressionStaysExpression)
{
    auto res = parseCode(R"(출력(1 에 대해 { -1 + 2 -> "맞음" _ -> "틀림" }))");
    ASSERT_TRUE(res.errors.empty()) << (res.errors.empty() ? "" : res.errors[0]);

    const auto* match = firstMatchExpression(res.program.get());
    ASSERT_NE(match, nullptr);
    ASSERT_EQ(match->cases().size(), 2u);

    const auto* litPat = ast::node_cast<ast::LiteralPattern>(match->cases()[0].pattern());
    ASSERT_NE(litPat, nullptr);
    EXPECT_NE(ast::node_cast<ast::BinaryExpression>(litPat->value()), nullptr);
}

TEST(PatternParseTest, NegativeInt64MinHexNotFolded)
{
    auto res = parseCode("출력(x 에 대해 { -0x8000000000000000 -> 1 _ -> 0 })");
    ASSERT_TRUE(res.errors.empty()) << (res.errors.empty() ? "" : res.errors[0]);

    const auto* match = firstMatchExpression(res.program.get());
    ASSERT_NE(match, nullptr);
    ASSERT_EQ(match->cases().size(), 2u);

    const auto* litPat = ast::node_cast<ast::LiteralPattern>(match->cases()[0].pattern());
    ASSERT_NE(litPat, nullptr);
    EXPECT_EQ(ast::node_cast<ast::IntegerLiteral>(litPat->value()), nullptr);
    EXPECT_NE(ast::node_cast<ast::UnaryExpression>(litPat->value()), nullptr);
}

TEST(PatternParseTest, NegativeIntegerOverflowProducesSingleErrorWithoutCrash)
{
    auto res = parseCode("출력(x 에 대해 { -99999999999999999999999999 -> 1 _ -> 0 })");
    ASSERT_EQ(res.errors.size(), 1u);
    EXPECT_NE(res.errors[0].find("정수로 변환할 수 없습니다"), std::string::npos);
}

TEST(PatternParseTest, NegativeNonNumberPatternProducesSingleError)
{
    auto res = parseCode("출력(1 에 대해 { -x -> 1 _ -> 0 })");
    ASSERT_EQ(res.errors.size(), 1u);
    EXPECT_NE(res.errors[0].find("알 수 없는 패턴"), std::string::npos);
    EXPECT_EQ(res.details[0].location.line, 1);
    EXPECT_EQ(res.details[0].location.column, 23); // '-' 위치 (바이트 열)
}

TEST(PatternParseTest, NestedArrayNegativeLiteralsFolded)
{
    auto res = parseCode("출력([[1, -1], -2.5] 에 대해 { [[a, -1], -2.5] -> a _ -> 0 })");
    ASSERT_TRUE(res.errors.empty()) << (res.errors.empty() ? "" : res.errors[0]);

    const auto* match = firstMatchExpression(res.program.get());
    ASSERT_NE(match, nullptr);
    ASSERT_EQ(match->cases().size(), 2u);

    const auto* outerArr = ast::node_cast<ast::ArrayPattern>(match->cases()[0].pattern());
    ASSERT_NE(outerArr, nullptr);
    ASSERT_EQ(outerArr->elements().size(), 2u);

    const auto* innerArr = ast::node_cast<ast::ArrayPattern>(outerArr->elements()[0].get());
    ASSERT_NE(innerArr, nullptr);
    ASSERT_EQ(innerArr->elements().size(), 2u);

    const auto* negIntPat = ast::node_cast<ast::LiteralPattern>(innerArr->elements()[1].get());
    ASSERT_NE(negIntPat, nullptr);
    const auto* negInt = ast::node_cast<ast::IntegerLiteral>(negIntPat->value());
    ASSERT_NE(negInt, nullptr);
    EXPECT_EQ(negInt->value(), -1);

    const auto* negFloatPat = ast::node_cast<ast::LiteralPattern>(outerArr->elements()[1].get());
    ASSERT_NE(negFloatPat, nullptr);
    const auto* negFloat = ast::node_cast<ast::FloatLiteral>(negFloatPat->value());
    ASSERT_NE(negFloat, nullptr);
    EXPECT_DOUBLE_EQ(negFloat->value(), -2.5);
}
