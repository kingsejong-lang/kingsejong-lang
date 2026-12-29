/**
 * @file ParserPatterns.cpp
 * @brief 패턴 매칭 파싱 구현
 */

#include "Parser.h"
#include "common/CheckedInt.h"

namespace kingsejong {
namespace parser {

// ============================================================================
// 패턴 매칭 파싱 (F5.5)
// ============================================================================

void Parser::skipToClosingBrace(int targetDepth)
{
    while (!curTokenIs(TokenType::EOF_TOKEN))
    {
        if (curTokenIs(TokenType::RBRACE) && braceDepth_ <= targetDepth + 1)
        {
            return;
        }
        nextToken();
    }
}

std::unique_ptr<Expression> Parser::parseMatchExpression(std::unique_ptr<Expression> left)
{
    auto startLoc = left->location();  // 좌측 표현식 위치 사용
    nextToken(); // '{' 로 이동

    if (!curTokenIs(TokenType::LBRACE))
    {
        recordError("패턴 매칭에는 '{'가 필요합니다", curToken_.location);
        return nullptr;
    }

    int openBraceDepth = braceDepth_;
    nextToken(); // 첫 번째 패턴으로 이동 (이때 braceDepth_ 는 openBraceDepth + 1)

    std::vector<MatchCase> cases;

    while (curToken_.type != TokenType::RBRACE && curToken_.type != TokenType::EOF_TOKEN)
    {
        MatchCase matchCase = parseMatchCase();
        if (!matchCase.pattern() || !matchCase.body())
        {
            skipToClosingBrace(openBraceDepth);
            return nullptr;
        }
        cases.push_back(std::move(matchCase));

        if (curTokenIs(TokenType::RBRACE) && braceDepth_ <= openBraceDepth + 1)
        {
            break;
        }
        nextToken();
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
        return MatchCase(nullptr, nullptr, nullptr);
    }

    std::unique_ptr<Expression> guard = nullptr;
    if (peekTokenIs(TokenType::WHEN))
    {
        nextToken();
        nextToken();
        size_t errorsBefore = errors_.size();
        guard = parseExpression(Precedence::LOWEST);
        if (!guard)
        {
            if (errors_.size() == errorsBefore)
            {
                recordError("패턴 매칭 가드 파싱 실패", curToken_.location);
            }
            return MatchCase(std::move(pattern), nullptr, nullptr);
        }
    }

    if (!peekTokenIs(TokenType::ARROW))
    {
        recordError("패턴 매칭 케이스에는 '->'가 필요합니다", peekToken_.location);
        return MatchCase(std::move(pattern), nullptr, nullptr);
    }
    nextToken(); // '->' 로 이동

    nextToken(); // 본문 표현식으로 이동

    size_t errorsBefore = errors_.size();
    auto body = parseExpression(Precedence::LOWEST);

    if (!body)
    {
        if (errors_.size() == errorsBefore)
        {
            recordError("패턴 매칭 본문 파싱 실패", curToken_.location);
        }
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

    bool negativeNumber = curTokenIs(TokenType::MINUS) &&
                          (peekTokenIs(TokenType::INTEGER) || peekTokenIs(TokenType::FLOAT));

    if (negativeNumber ||
        curTokenIs(TokenType::INTEGER) || curTokenIs(TokenType::FLOAT) ||
        curTokenIs(TokenType::STRING) || curTokenIs(TokenType::CHAM) ||
        curTokenIs(TokenType::GEOJIT))
    {
        size_t errorsBefore = errors_.size();
        auto value = parseExpression(Precedence::LOWEST);
        if (!value || errors_.size() > errorsBefore)
        {
            return nullptr;
        }

        if (negativeNumber)
        {
            if (auto* unary = node_cast<UnaryExpression>(value.get()))
            {
                if (!unary->operand())
                {
                    return nullptr;
                }
                if (unary->op() == "-")
                {
                    if (auto* intLit = node_cast<IntegerLiteral>(unary->operand()))
                    {
                        if (!common::negationOverflows(intLit->value()))
                        {
                            std::string spelling = intLit->spelling().empty()
                                ? std::string()
                                : "-" + intLit->spelling();
                            value = std::make_unique<IntegerLiteral>(-intLit->value(), std::move(spelling));
                            value->setLocation(startLoc);
                        }
                    }
                    else if (auto* floatLit = node_cast<FloatLiteral>(unary->operand()))
                    {
                        std::string spelling = floatLit->spelling().empty()
                            ? std::string()
                            : "-" + floatLit->spelling();
                        value = std::make_unique<FloatLiteral>(-floatLit->value(), std::move(spelling));
                        value->setLocation(startLoc);
                    }
                }
            }
        }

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

    while (!curTokenIs(TokenType::RBRACKET))
    {
        if (curTokenIs(TokenType::EOF_TOKEN))
        {
            recordError("배열 패턴이 닫히지 않았습니다. 이 '[' 에 맞는 ']' 가 없습니다.", startLoc);
            return nullptr;
        }

        auto pattern = parsePattern();
        if (!pattern)
        {
            return nullptr;
        }
        elements.push_back(std::move(pattern));

        nextToken();
        if (curTokenIs(TokenType::COMMA))
        {
            nextToken();
            continue;
        }
        if (!curTokenIs(TokenType::RBRACKET) && !curTokenIs(TokenType::EOF_TOKEN))
        {
            recordError("배열 패턴의 요소 뒤에는 ',' 나 ']' 가 와야 합니다.", curToken_.location);
            return nullptr;
        }
    }

    auto pattern = std::make_unique<ArrayPattern>(std::move(elements), rest);
    pattern->setLocation(startLoc);
    return pattern;
}

} // namespace parser
} // namespace kingsejong
