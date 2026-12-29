/**
 * @file ParserJosa.cpp
 * @brief 조사 표현식과 범위 표현식 파싱 구현
 */

#include "Parser.h"

namespace kingsejong {
namespace parser {

std::unique_ptr<Expression> Parser::parseJosaExpression(std::unique_ptr<Expression> left)
{
    if (!left)
    {
        return nullptr;
    }
    auto startLoc = left->location();  // 좌측 표현식 위치 사용
    // 현재 토큰은 조사 (EUL, REUL, I, GA 등)
    lexer::JosaRecognizer::JosaType josaType = tokenToJosaType(curToken_.type);
    std::string particle = curToken_.literal;
    // 이 조사식을 부른 식의 우선순위. "10 - x를 f() - 3" 에서 조사식은 "- 3" 을 가져가면 안 된다
    Precedence context = infixContext_;

    nextToken(); // 조사 다음 토큰으로 이동 (메서드/명사)

    // 메서드/명사 파싱. 문장 수준에서는 범위("1부터 10까지")가 올 수 있어 가장 낮은 우선순위로 읽고,
    // 이항 연산자의 오른쪽처럼 더 센 자리에서는 그 우선순위보다 센 연산자만 가져온다.
    auto method = parseExpression(context);
    if (!method)
    {
        return nullptr;
    }

    // 조사는 바로 뒤의 동사 하나에만 붙는다. 그런데 method 는 가장 낮은 우선순위로 읽었으므로
    // "x를 f() + 1" 은 (f() + 1) 로, "x를 f()를 g()" 는 (f()를 g()) 로 들어온다. 그 식의 가장 왼쪽 잎
    // (f())을 꺼내 (x를 f()) 로 감싸고 제자리에 끼워 ((x를 f()) + 1), ((x를 f())를 g()) 로 만든다.
    // 이항식과 조사식을 번갈아 내려가며 잎을 찾고, "값을 문자열로 변환한다" 같은 변환 관용구는 하나의
    // 단위이므로 쪼개지 않는다.
    if (Expression* parent = chainParent(method.get()))
    {
        std::unique_ptr<Expression> leaf;
        if (auto* binary = node_cast<BinaryExpression>(parent))
        {
            leaf = binary->releaseLeft();
        }
        else
        {
            leaf = static_cast<JosaExpression*>(parent)->releaseObject();
        }
        auto josa = std::make_unique<JosaExpression>(std::move(left), josaType, std::move(leaf), particle);
        josa->setLocation(startLoc);
        if (auto* binary = node_cast<BinaryExpression>(parent))
        {
            binary->setLeft(std::move(josa));
        }
        else
        {
            static_cast<JosaExpression*>(parent)->setObject(std::move(josa));
        }
        return method;
    }

    auto expr = std::make_unique<JosaExpression>(std::move(left), josaType, std::move(method), particle);
    expr->setLocation(startLoc);
    return expr;
}

bool Parser::isConversionIdiom(const JosaExpression* josa) const
{
    // "값을 <이름>으로 변환한다/바꾼다": 로/으로 조사식의 객체와 동사가 모두 식별자일 때
    if (josa->josaType() != lexer::JosaRecognizer::JosaType::RO_EURO)
    {
        return false;
    }
    auto* verb = node_cast<Identifier>(josa->method());
    return verb && node_cast<Identifier>(josa->object()) &&
           (verb->name() == "변환한다" || verb->name() == "바꾼다");
}

Expression* Parser::chainParent(Expression* method) const
{
    // method 의 가장 왼쪽 잎을 품은 노드를 돌려준다. 이항식은 왼쪽으로, 조사식은 객체 쪽으로 내려간다.
    // 내려갈 수 없는 노드(식별자, 호출, 범위, 변환 관용구 등)가 method 자체면 nullptr.
    auto descend = [this](Expression* node) -> Expression* {
        if (node->parenthesized())
        {
            return nullptr;  // 괄호로 묶은 식은 한 덩어리다
        }
        if (auto* binary = node_cast<BinaryExpression>(node))
        {
            return binary->leftMutable();
        }
        if (auto* josa = node_cast<JosaExpression>(node))
        {
            return isConversionIdiom(josa) ? nullptr : josa->objectMutable();
        }
        return nullptr;
    };

    Expression* parent = nullptr;
    Expression* node = method;
    while (Expression* child = descend(node))
    {
        parent = node;
        node = child;
    }
    return parent;
}

std::unique_ptr<Expression> Parser::parseRangeExpression(std::unique_ptr<Expression> left)
{
    auto startLoc = left->location();  // 좌측 표현식 (시작값) 위치 사용
    // 복합 연산자: 부터 ... 까지를 한 번에 파싱
    // left는 시작 값, curToken은 범위 시작 키워드 (BUTEO, CHOGA, ISANG)

    TokenType startToken = curToken_.type;
    std::string startWord = curToken_.literal;
    bool startInclusive = true;

    // 시작 키워드에 따라 inclusive 결정
    if (startToken == TokenType::CHOGA)  // 초과
    {
        startInclusive = false;
    }
    else if (startToken == TokenType::ISANG)  // 이상
    {
        startInclusive = true;
    }
    else if (startToken == TokenType::BUTEO)  // 부터
    {
        startInclusive = true;
    }

    // 끝 값 파싱 (Range 연산자를 infix로 처리하지 않음)
    nextToken(); // 끝 값 시작
    auto end = parseExpression(Precedence::SUM, ParseFeature::All & ~ParseFeature::Range);

    // 끝 키워드 확인 (KKAJI, MIMAN, IHA, ISANG 중 하나여야 함)
    if (!peekTokenIs(TokenType::KKAJI) &&
        !peekTokenIs(TokenType::MIMAN) &&
        !peekTokenIs(TokenType::IHA) &&
        !peekTokenIs(TokenType::ISANG))
    {
        std::string msg = "범위 종료 키워드 (까지/미만/이하/이상)를 예상했지만, '" +
                         tokenTypeToString(peekToken_.type) + "'을(를) 받았습니다.";
        recordError(msg, curToken_.location);
        return nullptr;
    }

    // 끝 키워드로 이동
    nextToken();

    // 끝 키워드에 따라 inclusive 결정
    bool endInclusive = true;
    TokenType endToken = curToken_.type;
    std::string endWord = curToken_.literal;

    if (endToken == TokenType::MIMAN)  // 미만
    {
        endInclusive = false;
    }
    else if (endToken == TokenType::IHA)  // 이하
    {
        endInclusive = true;
    }
    else if (endToken == TokenType::KKAJI)  // 까지
    {
        endInclusive = true;
    }
    else if (endToken == TokenType::ISANG)  // 이상
    {
        endInclusive = true;
    }

    // Phase 7.2: Step 파싱 ("씩" 키워드)
    // 문법: [0부터 10까지 2씩] - step 값이 "씩" 앞에 옴
    std::unique_ptr<Expression> step = nullptr;
    // 다음 줄의 식별자를 step 으로 읽지 않도록 같은 줄에 있을 때만 step 으로 본다
    bool stepOnSameLine = peekToken_.location.line == curToken_.location.line;
    if (stepOnSameLine && (peekTokenIs(TokenType::INTEGER) || peekTokenIs(TokenType::IDENTIFIER)))
    {
        // step 값 파싱
        nextToken(); // step 값으로 이동
        step = parseExpression(Precedence::SUM, ParseFeature::All & ~ParseFeature::Range);

        if (!step)
        {
            recordError("step 값 파싱에 실패했습니다.", curToken_.location);
            return nullptr;
        }

        // "씩" 키워드 확인
        if (!peekTokenIs(TokenType::SSIK))
        {
            // step 값 없이 다른 토큰이 온 경우 - 에러가 아니라 step이 없는 것으로 처리
            // 하지만 이미 step 값을 파싱했으므로 에러
            recordError("step 값 뒤에 '씩' 키워드가 필요합니다.", curToken_.location);
            return nullptr;
        }

        nextToken(); // "씩" 토큰으로 이동
    }

    auto expr = std::make_unique<RangeExpression>(std::move(left), std::move(end),
                                                   startInclusive, endInclusive, std::move(step));
    expr->setLocation(startLoc);
    expr->setWords(startWord, endWord);
    return expr;
}

// ============================================================================
// 조사 파싱 헬퍼 함수들
// ============================================================================

bool Parser::isJosaToken(TokenType type) const
{
    switch (type)
    {
        case TokenType::JOSA_EUL:
        case TokenType::JOSA_REUL:
        case TokenType::JOSA_I:
        case TokenType::JOSA_GA:
        case TokenType::JOSA_EUN:
        case TokenType::JOSA_NEUN:
        case TokenType::JOSA_UI:
        case TokenType::JOSA_RO:
        case TokenType::JOSA_EURO:
        case TokenType::JOSA_ESO:
        case TokenType::JOSA_E:
            return true;
        default:
            return false;
    }
}

lexer::JosaRecognizer::JosaType Parser::tokenToJosaType(TokenType type) const
{
    using JosaType = lexer::JosaRecognizer::JosaType;

    switch (type)
    {
        case TokenType::JOSA_EUL:
        case TokenType::JOSA_REUL:
            return JosaType::EUL_REUL;

        case TokenType::JOSA_I:
        case TokenType::JOSA_GA:
            return JosaType::I_GA;

        case TokenType::JOSA_EUN:
        case TokenType::JOSA_NEUN:
            return JosaType::EUN_NEUN;

        case TokenType::JOSA_UI:
            return JosaType::UI;

        case TokenType::JOSA_RO:
        case TokenType::JOSA_EURO:
            return JosaType::RO_EURO;

        case TokenType::JOSA_ESO:
            return JosaType::ESO;

        case TokenType::JOSA_E:
            return JosaType::E;

        default:
            // 이 경우는 발생하지 않아야 함
            return JosaType::EUL_REUL;
    }
}

} // namespace parser
} // namespace kingsejong
