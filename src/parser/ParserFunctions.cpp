/**
 * @file ParserFunctions.cpp
 * @brief 함수 리터럴, 비동기 함수, 매개변수 파싱 구현
 */

#include "Parser.h"

namespace kingsejong {
namespace parser {

std::unique_ptr<Expression> Parser::parseFunctionLiteral()
{
    // 현재 토큰은 함수 이름 (IDENTIFIER) 또는 "함수" 키워드
    auto startLoc = curToken_.location;  // 함수 정의 시작 위치 저장

    // 다음 토큰이 LPAREN "(" 인지 확인
    if (!expectPeek(TokenType::LPAREN))
    {
        return nullptr;
    }

    // 매개변수 리스트 파싱
    std::vector<std::string> parameters;
    std::vector<std::string> parameterTypes;

    // 다음 토큰으로 이동
    nextToken();

    // 빈 매개변수 리스트 체크
    if (curTokenIs(TokenType::RPAREN))
    {
        // 매개변수 없음, 다음으로 진행
        nextToken();  // RPAREN을 넘어감
    }
    else
    {
        // 첫 번째 매개변수
        std::string name;
        std::string typeName;
        if (!readParameterName(name, &typeName))
        {
            return nullptr;
        }
        parameters.push_back(name);
        parameterTypes.push_back(typeName);

        // 나머지 매개변수들 (COMMA로 구분)
        while (peekTokenIs(TokenType::COMMA))
        {
            nextToken();  // 현재를 COMMA로
            nextToken();  // 다음 매개변수로

            if (!readParameterName(name, &typeName))
            {
                return nullptr;
            }
            parameters.push_back(name);
            parameterTypes.push_back(typeName);
        }

        // RPAREN ")" 확인
        if (!expectPeek(TokenType::RPAREN))
        {
            return nullptr;
        }

        nextToken();  // RPAREN을 넘어감
    }

    // 함수 본문 파싱 (BlockStatement)
    auto body = parseBlockStatement();

    if (!body)
    {
        return nullptr;
    }

    auto expr = std::make_unique<FunctionLiteral>(std::move(parameters), std::move(body));
    expr->setParameterTypes(std::move(parameterTypes));
    expr->setLocation(startLoc);
    return expr;
}

// ============================================================================
// 비동기 프로그래밍 파싱 (Phase 7.3)
// ============================================================================

/**
 * @brief 비동기 함수 리터럴 파싱
 *
 * 문법: 비동기 함수(매개변수...) { 본문 }
 * 일반 함수와 거의 동일하지만 AsyncFunctionLiteral을 반환합니다.
 *
 * @return AsyncFunctionLiteral 표현식
 */
std::unique_ptr<Expression> Parser::parseAsyncFunctionLiteral()
{
    // 현재 토큰은 "비동기" 키워드
    auto startLoc = curToken_.location;

    // 다음 토큰이 "함수" 키워드인지 확인
    if (!expectPeek(TokenType::HAMSU))
    {
        recordError("'비동기' 다음에는 '함수' 키워드가 와야 합니다", curToken_.location);
        return nullptr;
    }

    return parseAsyncFunctionRest(startLoc);
}

/**
 * @brief "(" 부터 본문까지 읽어 비동기 함수 리터럴을 만든다
 *
 * 현재 토큰은 "(" 바로 앞(`함수` 키워드 또는 명명 선언의 이름)이어야 한다.
 */
std::unique_ptr<Expression> Parser::parseAsyncFunctionRest(const ast::SourceLocation& startLoc)
{
    // 다음 토큰이 LPAREN "(" 인지 확인
    if (!expectPeek(TokenType::LPAREN))
    {
        return nullptr;
    }

    // 매개변수 리스트 파싱
    std::vector<std::string> parameters;
    std::vector<std::string> parameterTypes;

    // 다음 토큰으로 이동
    nextToken();

    // 빈 매개변수 리스트 체크
    if (curTokenIs(TokenType::RPAREN))
    {
        // 매개변수 없음, 다음으로 진행
        nextToken();  // RPAREN을 넘어감
    }
    else
    {
        // 첫 번째 매개변수
        std::string name;
        std::string typeName;
        if (!readParameterName(name, &typeName))
        {
            return nullptr;
        }
        parameters.push_back(name);
        parameterTypes.push_back(typeName);

        // 나머지 매개변수들 (COMMA로 구분)
        while (peekTokenIs(TokenType::COMMA))
        {
            nextToken();  // 현재를 COMMA로
            nextToken();  // 다음 매개변수로

            if (!readParameterName(name, &typeName))
            {
                return nullptr;
            }
            parameters.push_back(name);
            parameterTypes.push_back(typeName);
        }

        // RPAREN ")" 확인
        if (!expectPeek(TokenType::RPAREN))
        {
            return nullptr;
        }

        nextToken();  // RPAREN을 넘어감
    }

    // 함수 본문 파싱 (BlockStatement)
    auto body = parseBlockStatement();

    if (!body)
    {
        return nullptr;
    }

    auto expr = std::make_unique<AsyncFunctionLiteral>(std::move(parameters), std::move(body));
    expr->setParameterTypes(std::move(parameterTypes));
    expr->setLocation(startLoc);
    return expr;
}

/**
 * @brief await 표현식 파싱
 *
 * 문법: `대기 <표현식>`
 * Promise를 반환하는 표현식을 기다립니다.
 *
 * @return AwaitExpression 표현식
 */
std::unique_ptr<Expression> Parser::parseAwaitExpression()
{
    // 현재 토큰은 "대기" 키워드
    auto startLoc = curToken_.location;

    // 다음 표현식 파싱 (PREFIX precedence로 파싱)
    nextToken();

    auto argument = parseExpression(Precedence::PREFIX);

    if (!argument)
    {
        recordError("'대기' 다음에는 표현식이 와야 합니다", curToken_.location);
        return nullptr;
    }

    auto expr = std::make_unique<AwaitExpression>(std::move(argument));
    expr->setLocation(startLoc);
    return expr;
}

bool Parser::readParameterName(std::string& name, std::string* typeName)
{
    if (typeName)
    {
        typeName->clear();
    }
    auto isTypeKeyword = [](TokenType type) {
        return type == TokenType::JEONGSU || type == TokenType::SILSU || type == TokenType::MUNJAYEOL ||
               type == TokenType::NONLI || type == TokenType::BAEYEOL || type == TokenType::MUNJA;
    };

    if (curTokenIs(TokenType::IDENTIFIER))
    {
        name = curToken_.literal;
        return true;
    }
    if (isTypeKeyword(curToken_.type))
    {
        // "배열 arr": 타입이 붙은 매개변수. 타입은 아직 검사하지 않고 이름만 쓴다.
        if (peekTokenIs(TokenType::IDENTIFIER))
        {
            if (typeName)
            {
                *typeName = curToken_.literal;
            }
            nextToken();
            name = curToken_.literal;
            return true;
        }
        // "함수(배열)": 타입 키워드를 매개변수 이름으로 쓴 경우. 식에서도 식별자로 읽히므로 허용한다.
        name = curToken_.literal;
        return true;
    }
    if (!reservedNameError(curToken_))
    {
        peekError(TokenType::IDENTIFIER);
    }
    return false;
}

/**
 * @brief 매개변수 리스트 파싱
 *
 * 문법: ( [매개변수1, 매개변수2, ...] )
 *
 * 현재 구현: 타입 없이 이름만 사용 (나중에 타입 추론)
 * 향후 구현: 타입 명시 지원 (정수 x, 문자열 이름)
 */
std::vector<Parameter> Parser::parseParameterList()
{
    std::vector<Parameter> parameters;

    // 현재 토큰은 LPAREN
    nextToken();  // 첫 매개변수 또는 RPAREN으로 이동

    // 빈 매개변수 리스트
    if (curTokenIs(TokenType::RPAREN))
    {
        return parameters;
    }

    // 첫 번째 매개변수
    std::string name;
    std::string typeName;
    if (!readParameterName(name, &typeName))
    {
        return parameters;
    }

    // 타입은 아직 검사하지 않고 표기만 남긴다
    parameters.emplace_back(typeName, name);

    // 나머지 매개변수들
    while (peekTokenIs(TokenType::COMMA))
    {
        nextToken();  // COMMA로 이동
        nextToken();  // 다음 매개변수로 이동

        if (!readParameterName(name, &typeName))
        {
            return parameters;
        }

        parameters.emplace_back(typeName, name);
    }

    // RPAREN 확인
    if (!expectPeek(TokenType::RPAREN))
    {
        return parameters;
    }

    return parameters;
}

} // namespace parser
} // namespace kingsejong
