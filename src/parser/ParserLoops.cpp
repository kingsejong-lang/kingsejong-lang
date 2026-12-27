/**
 * @file ParserLoops.cpp
 * @brief 반복문 파싱 구현 (조건 반복, 횟수 반복, 각각, 범위 반복, 반복 제어)
 */

#include "Parser.h"

namespace kingsejong {
namespace parser {

/**
 * @brief 범위 for문인지 확인하는 헬퍼 함수 (LL(4) lookahead 기반)
 *
 * 휴리스틱을 사용하지 않고 실제 토큰 패턴을 확인합니다.
 *
 * @return true if 범위 for문 패턴 감지
 *
 * @details
 * 토큰 패턴:
 *   IDENTIFIER / 가(이) / <simple-expr> / 부터(초과/이상) / ...
 *   cur         peek     peek2          peek3
 *
 * <simple-expr>는 INTEGER, FLOAT, IDENTIFIER 등 단순 표현식만 허용
 * 복잡한 표현식 (1+2)는 괄호로 시작하므로 peek2가 LPAREN
 */
bool Parser::isRangeForPattern() const
{
    // 패턴: IDENTIFIER + 가/이 + <expression> + <range-keyword>
    // LL(4) lookahead를 사용하여 범위 반복문 패턴을 감지합니다.
    //
    // 예시:
    //   i가 1부터 10까지      → 부터가 peek3에 위치 (1토큰 표현식)
    //   i가 -2부터 10까지     → 부터가 peek4에 위치 (2토큰 표현식: MINUS + INTEGER)
    //   i가 "문자열"부터 ... → 부터가 peek3에 위치 (STRING도 허용, 평가 시 에러)

    // Step 1: 현재 토큰이 IDENTIFIER인지 확인
    if (!curTokenIs(TokenType::IDENTIFIER))
        return false;

    // Step 2: 다음 토큰이 조사 "가" 또는 "이"인지 확인
    if (!peekTokenIs(TokenType::JOSA_GA) && !peekTokenIs(TokenType::JOSA_I))
        return false;

    // Step 3: peek3 또는 peek4에 범위 키워드가 있는지 확인
    // peek2의 타입을 제한하지 않음 (모든 표현식 허용)
    // - peek3에 범위 키워드: 1토큰 표현식 (숫자, 변수, 문자열 등)
    // - peek4에 범위 키워드: 2토큰 표현식 (전위 연산자 + 피연산자)
    return isRangeStartToken(peekPeekPeekToken_.type) ||
           isRangeStartToken(peekPeekPeekPeekToken_.type);
}

std::unique_ptr<Statement> Parser::parseLoopControlStatement()
{
    auto startLoc = curToken_.location;
    std::unique_ptr<Statement> stmt;
    if (curTokenIs(TokenType::JUNGDAN))
    {
        stmt = std::make_unique<BreakStatement>();
    }
    else
    {
        stmt = std::make_unique<ContinueStatement>();
    }

    // 선택적 세미콜론
    if (peekTokenIs(TokenType::SEMICOLON))
    {
        nextToken();
    }

    stmt->setLocation(startLoc);
    return stmt;
}

std::unique_ptr<WhileStatement> Parser::parseWhileStatement()
{
    auto startLoc = curToken_.location;  // "반복" 또는 "동안" 위치
    std::string keyword = curToken_.literal;

    // 조건은 '(' 로 시작한다. "반복 (a) && (b) {" 처럼 괄호 뒤로 이어질 수 있다
    if (!expectPeek(TokenType::LPAREN))
    {
        return nullptr;
    }

    bool wrapped = false;
    auto condition = parseCondition(wrapped);

    if (!expectPeek(TokenType::LBRACE))
    {
        return nullptr;
    }

    auto body = parseBlockStatement();

    auto stmt = std::make_unique<WhileStatement>(std::move(condition), std::move(body));
    stmt->setLocation(startLoc);
    stmt->setKeyword(keyword);
    stmt->setConditionParenthesized(wrapped);
    return stmt;
}

std::unique_ptr<RepeatStatement> Parser::parseRepeatStatement()
{
    auto startLoc = curToken_.location;  // 반복 횟수 표현식 시작 위치 저장

    // 반복 횟수 파싱
    auto count = parseExpression(Precedence::LOWEST);

    // "번" 확인
    if (!expectPeek(TokenType::BEON))
    {
        return nullptr;
    }

    // "반복한다" 또는 "반복" 확인 (선택적)
    if (peekTokenIs(TokenType::BANBOKHANDA))
    {
        nextToken(); // "반복한다"로 이동
    }
    else if (peekTokenIs(TokenType::BANBOKK))
    {
        nextToken(); // "반복"으로 이동

        // "하라" 확인 (선택적)
        if (peekTokenIs(TokenType::HARA))
        {
            nextToken(); // "하라"로 이동
        }
    }

    // 본문 블록
    if (!expectPeek(TokenType::LBRACE))
    {
        return nullptr;
    }

    auto body = parseBlockStatement();

    auto stmt = std::make_unique<RepeatStatement>(
        std::move(count),
        std::move(body)
    );
    stmt->setLocation(startLoc);
    return stmt;
}

std::string Parser::parseOptionalLoopWord()
{
    // 범위 반복문 끝의 선택 키워드: "반복한다", "반복", "반복 하라"
    if (peekTokenIs(TokenType::BANBOKHANDA))
    {
        nextToken(); // "반복한다"로 이동
        return curToken_.literal;
    }
    if (peekTokenIs(TokenType::BANBOKK))
    {
        nextToken(); // "반복"으로 이동
        std::string word = curToken_.literal;

        // "하라" 확인 (선택적)
        if (peekTokenIs(TokenType::HARA))
        {
            nextToken(); // "하라"로 이동
            word += " " + curToken_.literal;
        }
        return word;
    }
    return "";
}

std::unique_ptr<Statement> Parser::parseForEachRest(std::unique_ptr<Expression> collection,
                                                    const ast::SourceLocation& startLoc)
{
    nextToken();  // 각각
    if (!expectPeek(TokenType::E_DAEHAE))
    {
        return nullptr;
    }
    nextToken();  // 반복 변수 (조사가 붙은 한 토큰: "이름으로", "x로")

    auto usage = [this](const std::string& problem) {
        recordError(problem + "\n예: 이름들 각각에 대해 이름으로 { 출력(이름) }", curToken_.location);
    };
    if (!curTokenIs(TokenType::IDENTIFIER) && !isNameToken(curToken_))
    {
        usage("'각각에 대해' 뒤에는 반복 변수 이름과 조사 '로' 또는 '으로' 가 와야 합니다.");
        return nullptr;
    }

    // 렉서는 뒤에 '{' 가 오는 "이름으로" 를 한 식별자로 읽는다. 받침에 맞는 조사일 때만 떼어 낸다
    // ("경로로" 는 경로 + 로, 조사를 빠뜨린 "경로" 는 경 + 로 가 아니므로 오류).
    std::string word = curToken_.literal;
    std::string varName;
    std::string josa;
    auto josaFits = [](const std::string& base, const std::string& particle) {
        std::string expected = lexer::JosaRecognizer::selectOrBoth(base, lexer::JosaRecognizer::JosaType::RO_EURO);
        return expected == particle || expected == "(으)로";
    };
    for (const std::string particle : {"으로", "로"})
    {
        if (word.size() > particle.size() &&
            word.compare(word.size() - particle.size(), particle.size(), particle) == 0)
        {
            std::string base = word.substr(0, word.size() - particle.size());
            if (josaFits(base, particle))
            {
                varName = base;
                josa = particle;
                break;
            }
        }
    }
    // 렉서가 조사를 따로 떼어 낸 경우 ("이름 으로" 처럼 띄어 쓴 경우)
    if (varName.empty() && (peekTokenIs(TokenType::JOSA_RO) || peekTokenIs(TokenType::JOSA_EURO)))
    {
        varName = word;
        nextToken();
        josa = curToken_.literal;
    }
    if (varName.empty())
    {
        usage("반복 변수 '" + word + "' 뒤에 조사 '로' 또는 '으로' 가 필요합니다.");
        return nullptr;
    }

    std::string loopWord = parseOptionalLoopWord();
    if (!expectPeek(TokenType::LBRACE))
    {
        return nullptr;
    }
    auto body = parseBlockStatement();
    auto loop = std::make_unique<ForEachStatement>(varName, std::move(collection), std::move(body), josa);
    loop->setLoopWord(loopWord);
    loop->setLocation(startLoc);
    return loop;
}

std::unique_ptr<RangeForStatement> Parser::parseRangeForStatement()
{
    // 범위 for문: "i가 1부터 5까지 반복한다 { ... }"
    // ParseFeature::Range를 비활성화하여 start/end 표현식에서 RangeExpression이 생성되지 않도록 함

    auto startLoc = curToken_.location;  // 루프 변수 위치 저장

    // 변수 이름 저장
    std::string varName = curToken_.literal;

    // "가" 또는 "이" 확인
    if (!expectPeek(TokenType::JOSA_GA) && !expectPeek(TokenType::JOSA_I))
    {
        return nullptr;
    }

    // 시작 값 파싱 (Range 기능 비활성화)
    nextToken(); // 시작 표현식으로 이동
    auto start = parseExpression(Precedence::LOWEST, ParseFeature::All & ~ParseFeature::Range);

    // "부터" 명시적으로 확인
    if (!expectPeek(TokenType::BUTEO))
    {
        return nullptr;
    }

    // 끝 값 파싱 (Range 기능 비활성화)
    nextToken(); // 끝 표현식으로 이동
    auto end = parseExpression(Precedence::LOWEST, ParseFeature::All & ~ParseFeature::Range);

    // 범위 종료 키워드 확인 (까지/미만/이하/이상)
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

    nextToken(); // 범위 종료 키워드로 이동
    TokenType endToken = curToken_.type;
    std::string endWord = curToken_.literal;

    // 끝 키워드에 따라 inclusive 결정
    bool endInclusive = true;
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

    // "반복한다" 또는 "반복" 확인 (선택적)
    std::string loopWord = parseOptionalLoopWord();

    // 본문 블록
    if (!expectPeek(TokenType::LBRACE))
    {
        return nullptr;
    }

    auto body = parseBlockStatement();

    auto stmt = std::make_unique<RangeForStatement>(
        varName,
        std::move(start),
        std::move(end),
        std::move(body),
        endInclusive
    );
    stmt->setLocation(startLoc);
    stmt->setEndWord(endWord);
    stmt->setLoopWord(loopWord);
    stmt->setDescending(endToken == TokenType::ISANG);
    return stmt;
}

// ============================================================================
// 범위 파싱 헬퍼 함수들
// ============================================================================

bool Parser::isRangeStartToken(TokenType type) const
{
    switch (type)
    {
        case TokenType::BUTEO:   // 부터
        case TokenType::CHOGA:   // 초과
        case TokenType::ISANG:   // 이상
            return true;
        default:
            return false;
    }
}

bool Parser::isRangeEndToken(TokenType type) const
{
    switch (type)
    {
        case TokenType::KKAJI:   // 까지
        case TokenType::MIMAN:   // 미만
        case TokenType::IHA:     // 이하
        case TokenType::ISANG:   // 이상
            return true;
        default:
            return false;
    }
}

} // namespace parser
} // namespace kingsejong
