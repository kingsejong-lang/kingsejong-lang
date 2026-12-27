/**
 * @file ParserExpressions.cpp
 * @brief 표현식 파싱 구현 (리터럴, 전위·중위 연산, 호출, 인덱스)
 */

#include "Parser.h"
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <stdexcept>

namespace kingsejong {
namespace parser {

// ============================================================================
// 표현식 파싱 (Pratt Parsing 핵심)
// ============================================================================

std::unique_ptr<Expression> Parser::parseExpression(Precedence precedence, ParseFeature features)
{
    // Prefix 파싱 함수 찾기
    auto prefixIt = prefixParseFns_.find(curToken_.type);
    if (prefixIt == prefixParseFns_.end())
    {
        noPrefixParseFnError(curToken_.type);
        return nullptr;
    }

    auto leftExp = prefixIt->second();

    // Infix 파싱 (우선순위 기반)
    while (!peekTokenIs(TokenType::SEMICOLON) && precedence < peekPrecedence())
    {
        // ASI: 줄이 바뀌면 infix 파싱 중단 (표현식 끝으로 간주)
        // 예: "정수 c = 2" 다음에 "(a + b)"가 다음 줄에 있으면 함수 호출이 아님
        if (curToken_.location.line < peekToken_.location.line)
        {
            break;
        }

        // Range 기능이 비활성화되어 있으면 Range 연산자 건너뛰기
        if (!hasFeature(features, ParseFeature::Range))
        {
            if (peekTokenIs(TokenType::BUTEO) ||
                peekTokenIs(TokenType::CHOGA) ||
                peekTokenIs(TokenType::ISANG))
            {
                // Range 연산자를 infix로 처리하지 않고 반환
                return leftExp;
            }
        }

        auto infixIt = infixParseFns_.find(peekToken_.type);
        if (infixIt == infixParseFns_.end())
        {
            return leftExp;
        }

        // prefix 가 실패했으면 infix 를 이어 갈 수 없다 (null 역참조 방지)
        if (!leftExp)
        {
            return nullptr;
        }

        nextToken();
        infixContext_ = precedence;  // 조사식이 바깥 연산자보다 약한 연산자를 끌어가지 않도록 알린다
        leftExp = infixIt->second(std::move(leftExp));
    }

    return leftExp;
}

// ============================================================================
// Prefix 파싱 함수들
// ============================================================================

std::unique_ptr<Expression> Parser::parseIdentifier()
{
    auto node = std::make_unique<Identifier>(curToken_.literal);
    node->setLocation(curToken_.location);
    return node;
}

std::unique_ptr<Expression> Parser::parseIntegerLiteral()
{
    const std::string& literal = curToken_.literal;
    try
    {
        // 16진수·2진수는 64비트 비트 패턴을 그대로 쓴다 (0xFFFFFFFFFFFFFFFF 는 -1). 10진수는 정수 범위 안이어야 한다.
        bool radixPrefixed = literal.size() > 2 && literal[0] == '0' &&
                             (literal[1] == 'x' || literal[1] == 'X' || literal[1] == 'b' || literal[1] == 'B');
        int64_t value = 0;
        if (radixPrefixed)
        {
            int base = (literal[1] == 'x' || literal[1] == 'X') ? 16 : 2;
            value = static_cast<int64_t>(std::stoull(literal.substr(2), nullptr, base));
        }
        else
        {
            value = std::stoll(literal);
        }
        auto node = std::make_unique<IntegerLiteral>(value, radixPrefixed ? literal : std::string());
        node->setLocation(curToken_.location);
        return node;
    }
    catch (const std::exception&)
    {
        recordError("'" + literal + "'" + lexer::JosaRecognizer::selectOrBoth(literal, lexer::JosaRecognizer::JosaType::EUL_REUL) + " 정수로 변환할 수 없습니다. 정수는 64비트 범위 안이어야 합니다.", curToken_.location);
        return nullptr;
    }
}

std::unique_ptr<Expression> Parser::parseFloatLiteral()
{
    try
    {
        const std::string& literal = curToken_.literal;
        // std::stod 는 비정규 수(5e-324 처럼 표현할 수 있는 아주 작은 값)도 out_of_range 로 거부하므로
        // strtod 로 읽고 너무 큰 값(무한대가 되는 값)만 거부한다
        errno = 0;
        double value = std::strtod(literal.c_str(), nullptr);
        if (errno == ERANGE && std::isinf(value))
        {
            throw std::out_of_range(literal);
        }
        bool exponent = literal.find_first_of("eE") != std::string::npos;
        auto node = std::make_unique<FloatLiteral>(value, exponent ? literal : std::string());
        node->setLocation(curToken_.location);
        return node;
    }
    catch (const std::exception&)
    {
        recordError("'" + curToken_.literal + "'" + lexer::JosaRecognizer::selectOrBoth(curToken_.literal, lexer::JosaRecognizer::JosaType::EUL_REUL) + " 실수로 변환할 수 없습니다.", curToken_.location);
        return nullptr;
    }
}

std::unique_ptr<Expression> Parser::parseStringLiteral()
{
    auto startLoc = curToken_.location;
    std::string str = curToken_.literal;

    // Phase 7.2: 문자열 보간 확인
    if (str.find("${") == std::string::npos)
    {
        // 일반 문자열 리터럴
        auto node = std::make_unique<StringLiteral>(str);
        node->setLocation(startLoc);
        return node;
    }

    // 문자열 보간 처리
    std::vector<std::string> parts;
    std::vector<std::unique_ptr<Expression>> expressions;

    size_t pos = 0;
    while (pos < str.length())
    {
        // "${" 찾기
        size_t start = str.find("${", pos);
        if (start == std::string::npos)
        {
            // 마지막 부분
            parts.push_back(str.substr(pos));
            break;
        }

        // "${" 앞부분을 part로 추가
        parts.push_back(str.substr(pos, start - pos));

        // "}" 찾기
        size_t end = str.find("}", start + 2);
        if (end == std::string::npos)
        {
            recordError("문자열 보간에서 닫는 '}'을(를) 찾을 수 없습니다.", curToken_.location);
            return nullptr;
        }

        // "${" 와 "}" 사이의 표현식 코드
        std::string exprCode = str.substr(start + 2, end - start - 2);

        // 표현식 파싱 (간단한 경우만 지원: 식별자, 산술 연산)
        // 미니 Lexer + Parser 생성
        lexer::Lexer exprLexer(exprCode, "");
        Parser exprParser(exprLexer);
        auto expr = exprParser.parseExpression(Precedence::LOWEST);

        if (!expr || !exprParser.errors().empty())
        {
            recordError("문자열 보간 표현식 파싱 실패: " + exprCode, curToken_.location);
            return nullptr;
        }

        expressions.push_back(std::move(expr));
        pos = end + 1;
    }

    // InterpolatedString 노드 생성
    auto node = std::make_unique<InterpolatedString>(std::move(parts), std::move(expressions));
    node->setLocation(startLoc);
    return node;
}

std::unique_ptr<Expression> Parser::parseBooleanLiteral()
{
    bool value = curTokenIs(TokenType::CHAM);
    auto node = std::make_unique<BooleanLiteral>(value);
    node->setLocation(curToken_.location);
    return node;
}

std::unique_ptr<Expression> Parser::parsePrefixExpression()
{
    auto startLoc = curToken_.location;  // 연산자 위치 저장
    std::string op = curToken_.literal;
    nextToken();

    auto right = parseExpression(Precedence::PREFIX);
    auto expr = std::make_unique<UnaryExpression>(op, std::move(right));
    expr->setLocation(startLoc);
    return expr;
}

std::unique_ptr<Expression> Parser::parseGroupedExpression()
{
    nextToken(); // ( 건너뛰기

    auto expr = parseExpression(Precedence::LOWEST);

    if (!expectPeek(TokenType::RPAREN))
    {
        return nullptr;
    }

    if (expr)
    {
        expr->addParentheses();
    }
    return expr;
}

std::unique_ptr<Expression> Parser::parseArrayLiteral()
{
    auto startLoc = curToken_.location;  // [ 토큰 위치 저장
    auto elements = parseExpressionList(TokenType::RBRACKET);
    auto expr = std::make_unique<ArrayLiteral>(std::move(elements));
    expr->setLocation(startLoc);
    return expr;
}

std::unique_ptr<Expression> Parser::parseDictionaryLiteral()
{
    auto startLoc = curToken_.location;  // { 토큰 위치 저장

    std::vector<std::pair<std::unique_ptr<Expression>, std::unique_ptr<Expression>>> pairs;

    // 빈 딕셔너리 체크
    if (peekTokenIs(TokenType::RBRACE))
    {
        nextToken(); // } 건너뛰기
        auto expr = std::make_unique<DictionaryLiteral>(std::move(pairs));
        expr->setLocation(startLoc);
        return expr;
    }

    // 첫 번째 key:value 쌍 파싱
    nextToken(); // 첫 key 시작
    auto key = parseExpression(Precedence::LOWEST);

    if (!expectPeek(TokenType::COLON))
    {
        return nullptr;
    }

    nextToken(); // value 시작
    auto value = parseExpression(Precedence::LOWEST);

    pairs.push_back(std::make_pair(std::move(key), std::move(value)));

    // 나머지 key:value 쌍 파싱
    while (peekTokenIs(TokenType::COMMA))
    {
        nextToken(); // ,
        nextToken(); // 다음 key

        key = parseExpression(Precedence::LOWEST);

        if (!expectPeek(TokenType::COLON))
        {
            return nullptr;
        }

        nextToken(); // value 시작
        value = parseExpression(Precedence::LOWEST);

        pairs.push_back(std::make_pair(std::move(key), std::move(value)));
    }

    if (!expectPeek(TokenType::RBRACE))
    {
        return nullptr;
    }

    auto expr = std::make_unique<DictionaryLiteral>(std::move(pairs));
    expr->setLocation(startLoc);
    return expr;
}

// ============================================================================
// Infix 파싱 함수들
// ============================================================================

std::unique_ptr<Expression> Parser::parseBinaryExpression(std::unique_ptr<Expression> left)
{
    auto startLoc = left->location();  // 좌측 피연산자 위치 사용
    std::string op = curToken_.literal;
    Precedence precedence = curPrecedence();

    nextToken();
    auto right = parseExpression(precedence);

    auto expr = std::make_unique<BinaryExpression>(std::move(left), op, std::move(right));
    expr->setLocation(startLoc);
    return expr;
}

std::unique_ptr<Expression> Parser::parseCallExpression(std::unique_ptr<Expression> function)
{
    if (!function)
    {
        return nullptr;
    }
    auto startLoc = function->location();  // 함수 표현식 위치 사용
    auto arguments = parseExpressionList(TokenType::RPAREN);
    auto expr = std::make_unique<CallExpression>(std::move(function), std::move(arguments));
    expr->setLocation(startLoc);
    return expr;
}

std::unique_ptr<Expression> Parser::parseIndexExpression(std::unique_ptr<Expression> left)
{
    if (!left)
    {
        return nullptr;
    }
    auto startLoc = left->location();  // 좌측 표현식 위치 사용
    nextToken(); // [ 건너뛰기

    auto index = parseExpression(Precedence::LOWEST);

    if (!expectPeek(TokenType::RBRACKET))
    {
        return nullptr;
    }

    auto expr = std::make_unique<IndexExpression>(std::move(left), std::move(index));
    expr->setLocation(startLoc);
    return expr;
}

// ============================================================================
// 헬퍼 함수들
// ============================================================================

std::vector<std::unique_ptr<Expression>> Parser::parseExpressionList(TokenType endToken)
{
    std::vector<std::unique_ptr<Expression>> list;

    if (peekTokenIs(endToken))
    {
        nextToken(); // endToken 건너뛰기
        return list;
    }

    nextToken(); // 첫 표현식 시작
    list.push_back(parseExpression(Precedence::LOWEST));

    while (peekTokenIs(TokenType::COMMA))
    {
        nextToken(); // ,
        nextToken(); // 다음 표현식

        list.push_back(parseExpression(Precedence::LOWEST));
    }

    if (!expectPeek(endToken))
    {
        return {};
    }

    return list;
}

/**
 * @brief this 표현식 파싱 (자신 키워드)
 *
 * 문법: 자신
 *
 * @example
 * 자신.이름
 * 자신.나이 = 20
 */
std::unique_ptr<Expression> Parser::parseThisExpression()
{
    auto expr = std::make_unique<ThisExpression>();
    expr->setLocation(curToken_.location);
    return expr;
}

/**
 * @brief 객체 생성 표현식 파싱
 *
 * 문법: `<클래스이름>(<인자...>)`
 *
 * Note: new 키워드 없이 클래스 이름으로 직접 생성
 *
 * @example
 * 사람 p = 사람("홍길동", 30)
 */
std::unique_ptr<Expression> Parser::parseNewExpression()
{
    auto startLoc = curToken_.location;  // 클래스 이름 위치 저장

    // 클래스 이름
    std::string className = curToken_.literal;

    // 생성자 인자 파싱
    if (!expectPeek(TokenType::LPAREN))
    {
        return nullptr;
    }

    auto arguments = parseExpressionList(TokenType::RPAREN);

    auto expr = std::make_unique<NewExpression>(className, std::move(arguments));
    expr->setLocation(startLoc);
    return expr;
}

} // namespace parser
} // namespace kingsejong
