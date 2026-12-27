/**
 * @file ParserPatterns.cpp
 * @brief 패턴 매칭 파싱 구현
 */

#include "Parser.h"

namespace kingsejong {
namespace parser {

// ============================================================================
// 패턴 매칭 파싱 (F5.5)
// ============================================================================

std::unique_ptr<Expression> Parser::parseMatchExpression(std::unique_ptr<Expression> left)
{
    auto startLoc = left->location();  // 좌측 표현식 위치 사용
    nextToken(); // '{' 로 이동

    if (!curTokenIs(TokenType::LBRACE))
    {
        recordError("패턴 매칭에는 '{'가 필요합니다", curToken_.location);
        return nullptr;
    }

    nextToken(); // 첫 번째 패턴으로 이동

    std::vector<MatchCase> cases;

    while (curToken_.type != TokenType::RBRACE && curToken_.type != TokenType::EOF_TOKEN)
    {
        MatchCase matchCase = parseMatchCase();
        cases.push_back(std::move(matchCase));

        if (peekTokenIs(TokenType::RBRACE))
        {
            nextToken();
        }
        else
        {
            nextToken();
        }
    }

    if (!curTokenIs(TokenType::RBRACE))
    {
        recordError("패턴 매칭에는 '}'가 필요합니다", curToken_.location);
        return nullptr;
    }

    // Don't advance past '}' - leave curToken at '}'
    auto expr = std::make_unique<MatchExpression>(std::move(left), std::move(cases));
    expr->setLocation(startLoc);
    return expr;
}

MatchCase Parser::parseMatchCase()
{
    auto pattern = parsePattern();
    if (!pattern)
    {
        recordError("패턴 파싱 실패", curToken_.location);
        return MatchCase(nullptr, nullptr, nullptr);
    }

    std::unique_ptr<Expression> guard = nullptr;
    if (peekTokenIs(TokenType::WHEN))
    {
        nextToken();
        nextToken();
        guard = parseExpression(Precedence::LOWEST);
    }

    if (!expectPeek(TokenType::ARROW))
    {
        recordError("패턴 매칭 케이스에는 '->'가 필요합니다", curToken_.location);
        return MatchCase(std::move(pattern), nullptr, nullptr);
    }

    nextToken(); // 본문 표현식으로 이동

    auto body = parseExpression(Precedence::LOWEST);

    if (!body)
    {
        recordError("패턴 매칭 본문 파싱 실패", curToken_.location);
        return MatchCase(std::move(pattern), nullptr, nullptr);
    }

    // **중요**: MatchCase 생성자는 (pattern, body, guard) 순서!
    return MatchCase(std::move(pattern), std::move(body), std::move(guard));
}

std::unique_ptr<Pattern> Parser::parsePattern()
{
    auto startLoc = curToken_.location;  // 패턴 시작 위치 저장

    if (curTokenIs(TokenType::UNDERSCORE))
    {
        auto pattern = std::make_unique<WildcardPattern>();
        pattern->setLocation(startLoc);
        return pattern;
    }

    if (curTokenIs(TokenType::LBRACKET))
    {
        return parseArrayPattern();
    }

    if (curTokenIs(TokenType::INTEGER) || curTokenIs(TokenType::FLOAT) ||
        curTokenIs(TokenType::STRING) || curTokenIs(TokenType::CHAM) ||
        curTokenIs(TokenType::GEOJIT))
    {
        auto value = parseExpression(Precedence::LOWEST);
        auto pattern = std::make_unique<LiteralPattern>(std::move(value));
        pattern->setLocation(startLoc);
        return pattern;
    }

    if (curTokenIs(TokenType::IDENTIFIER))
    {
        std::string name = curToken_.literal;
        auto pattern = std::make_unique<BindingPattern>(name);
        pattern->setLocation(startLoc);
        return pattern;
    }

    recordError("알 수 없는 패턴: " + tokenTypeToString(curToken_.type), curToken_.location);
    return nullptr;
}

std::unique_ptr<Pattern> Parser::parseArrayPattern()
{
    auto startLoc = curToken_.location;  // [ 토큰 위치 저장
    std::vector<std::unique_ptr<Pattern>> elements;
    std::string rest;

    nextToken();

    while (!curTokenIs(TokenType::RBRACKET) && !curTokenIs(TokenType::EOF_TOKEN))
    {
        auto pattern = parsePattern();
        if (pattern)
        {
            elements.push_back(std::move(pattern));
        }

        if (peekTokenIs(TokenType::COMMA))
        {
            nextToken();
            nextToken();
        }
        else if (peekTokenIs(TokenType::RBRACKET))
        {
            nextToken();
        }
    }

    auto pattern = std::make_unique<ArrayPattern>(std::move(elements), rest);
    pattern->setLocation(startLoc);
    return pattern;
}

} // namespace parser
} // namespace kingsejong
