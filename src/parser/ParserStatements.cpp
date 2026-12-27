/**
 * @file ParserStatements.cpp
 * @brief 문장 파싱 구현 (선언, 대입, 조건, 반환, 블록, 가져오기, 예외)
 */

#include "Parser.h"

namespace kingsejong {
namespace parser {

// ============================================================================
// 문장 파싱
// ============================================================================

std::unique_ptr<Statement> Parser::parseStatement()
{
    // 명명 비동기 함수: 비동기 함수 이름(매개변수) { ... } → 이름 = 비동기 함수(매개변수) { ... }
    if (curTokenIs(TokenType::BIDONGGI) && peekTokenIs(TokenType::HAMSU) &&
        peekPeekToken_.type == TokenType::IDENTIFIER)
    {
        auto startLoc = curToken_.location;
        nextToken();  // 비동기 → 함수
        nextToken();  // 함수 → 이름
        std::string functionName = curToken_.literal;

        auto functionLiteral = parseAsyncFunctionRest(startLoc);
        if (!functionLiteral)
        {
            return nullptr;
        }

        auto stmt = std::make_unique<AssignmentStatement>(functionName, std::move(functionLiteral));
        stmt->setDeclarationForm(true);
        stmt->setLocation(startLoc);
        return stmt;
    }

    // 명명 함수: 함수 이름(매개변수) { ... }
    // 이것을 할당문으로 변환: 이름 = 함수(매개변수) { ... }
    if (curTokenIs(TokenType::HAMSU) && peekTokenIs(TokenType::IDENTIFIER))
    {
        auto startLoc = curToken_.location;  // HAMSU 토큰 위치 저장
        nextToken();  // HAMSU를 건너뜀 → curToken = 함수 이름
        std::string functionName = curToken_.literal;

        // parseFunctionLiteral은 내부적으로 expectPeek(LPAREN)을 호출하므로
        // 현재 위치에서 호출하면 됨 (curToken = 함수 이름, peekToken = LPAREN)
        auto functionLiteral = parseFunctionLiteral();
        if (!functionLiteral)
        {
            return nullptr;
        }

        // 할당문으로 변환
        // NOTE: Symbol Table 등록은 SemanticAnalyzer가 담당
        auto stmt = std::make_unique<AssignmentStatement>(functionName, std::move(functionLiteral));
        stmt->setDeclarationForm(true);
        stmt->setLocation(startLoc);
        return stmt;
    }

    // 타입 키워드로 시작하면 변수 선언
    // 단, 타입 키워드 뒤에 LPAREN이 오면 함수 호출이므로 표현식으로 처리
    // 또한 LBRACKET이 오면 인덱스 접근이므로 표현식으로 처리
    // Josa가 오면 조사 표현식이므로 표현식으로 처리
    // 예: 정수(3.14), 실수(42)는 타입 변환 함수 호출
    // 예: 배열[0]은 변수 "배열"의 인덱스 접근
    // 예: 배열을 정렬한다는 조사 표현식
    if ((curTokenIs(TokenType::JEONGSU) || curTokenIs(TokenType::SILSU) ||
         curTokenIs(TokenType::MUNJAYEOL) || curTokenIs(TokenType::NONLI) ||
         curTokenIs(TokenType::BAEYEOL)) &&
        !peekTokenIs(TokenType::LPAREN) && !peekTokenIs(TokenType::LBRACKET) &&
        !isJosaToken(peekToken_.type))
    {
        return parseVarDeclaration();
    }

    // 반환 문장
    if (curTokenIs(TokenType::BANHWAN))
    {
        return parseReturnStatement();
    }

    // 모듈 가져오기
    if (curTokenIs(TokenType::GAJYEOOGI))
    {
        return parseImportStatement();
    }

    // 조건 문장
    if (curTokenIs(TokenType::MANYAK))
    {
        return parseIfStatement();
    }

    // 조건 반복문: 반복 (조건) { } 또는 동안 (조건) { }
    if ((curTokenIs(TokenType::BANBOKK) || curTokenIs(TokenType::DONGAN)) && peekTokenIs(TokenType::LPAREN))
    {
        return parseWhileStatement();
    }

    // 예외 처리 문장: 시도 { } 오류 { } 마지막 { }
    if (curTokenIs(TokenType::SIDO))
    {
        return parseTryStatement();
    }

    // 예외 던지기: 던지다 expression
    if (curTokenIs(TokenType::DEONJIDA))
    {
        return parseThrowStatement();
    }

    // 클래스 정의 문장 (Phase 7.1)
    if (curTokenIs(TokenType::KEULLAESU))
    {
        return parseClassStatement();
    }

    // 할당 문장: identifier + "=" (범위 반복문보다 먼저 체크)
    // "반복 = 함수(...)", "문자 = ..." 처럼 키워드와 겹치는 이름도 할당문으로 읽어야
    // 의미 분석기가 그 이름을 변수·함수로 등록한다.
    if ((curTokenIs(TokenType::IDENTIFIER) || isNameToken(curToken_)) && peekTokenIs(TokenType::ASSIGN))
    {
        // 조사에 값을 넣으면 넣을 수는 있어도 식에서 다시 꺼낼 수 없다.
        // 키워드가 되기 전부터 쓰던 이름(중단 = 1 등)은 예전처럼 할당문으로 둔다
        if (lexer::isJosa(curToken_.literal) && reservedNameError(curToken_))
        {
            return nullptr;
        }
        return parseAssignmentStatement();
    }

    // 반복 제어: 중단 / 계속. 위의 할당 검사 뒤에 두어 "중단 = 1" 처럼 같은 이름을 변수로
    // 쓰던 코드는 그대로 할당문으로 읽는다
    if (curTokenIs(TokenType::JUNGDAN) || curTokenIs(TokenType::GYESOK))
    {
        return parseLoopControlStatement();
    }

    // 범위 반복문: LL(4) lookahead로 패턴 확인 (휴리스틱 완전 제거!)
    // 패턴: IDENTIFIER + 가/이 + <simple-expr> + 부터/초과/이상
    if (isRangeForPattern())
    {
        return parseRangeForStatement();
    }

    // 블록 문장
    if (curTokenIs(TokenType::LBRACE))
    {
        return parseBlockStatement();
    }

    // 기본: 표현식 문장 또는 N번 반복문
    // 표현식을 먼저 파싱한 후 BEON 토큰을 확인
    auto startLoc = curToken_.location;  // 표현식 시작 위치 저장
    auto expr = parseExpression(Precedence::LOWEST);

    // 요소 반복문: "이름들 각각에 대해 이름으로 {"
    if (expr && peekTokenIs(TokenType::GAKGAK))
    {
        return parseForEachRest(std::move(expr), startLoc);
    }

    // "i가 길이(경로) - 1부터 0 이상 {" 처럼 시작 식이 길어 LL(4) 로 잡지 못한 범위 반복문:
    // JosaExpression(i, 이/가, RangeExpression) 로 파싱되었으면 범위 반복문으로 다시 조립한다.
    if (auto* josa = node_cast<JosaExpression>(expr.get()))
    {
        auto* loopVar = node_cast<Identifier>(josa->object());
        auto* range = node_cast<RangeExpression>(josa->method());
        bool loopFollows = peekTokenIs(TokenType::LBRACE) || peekTokenIs(TokenType::BANBOKHANDA) ||
                           peekTokenIs(TokenType::BANBOKK);
        if (loopVar && range && josa->josaType() == lexer::JosaRecognizer::JosaType::I_GA && loopFollows)
        {
            std::string varName = loopVar->name();
            bool endInclusive = range->endInclusive();
            std::string endWord = range->endWord();
            auto method = josa->releaseMethod();
            auto* rangeNode = static_cast<RangeExpression*>(method.get());
            auto start = rangeNode->releaseStart();
            auto end = rangeNode->releaseEnd();

            std::string loopWord = parseOptionalLoopWord();
            if (!expectPeek(TokenType::LBRACE))
            {
                return nullptr;
            }
            auto body = parseBlockStatement();
            auto loop = std::make_unique<RangeForStatement>(varName, std::move(start), std::move(end),
                                                            std::move(body), endInclusive);
            loop->setLocation(startLoc);
            loop->setEndWord(endWord);
            loop->setLoopWord(loopWord);
            loop->setDescending(endWord == "이상");
            return loop;
        }
    }

    // 표현식 파싱 후 다음 토큰이 BEON이면 RepeatStatement
    if (peekTokenIs(TokenType::BEON))
    {
        nextToken(); // BEON으로 이동

        // "반복한다" 확인
        if (!peekTokenIs(TokenType::BANBOKHANDA))
        {
            peekError(TokenType::BANBOKHANDA);
            return nullptr;
        }
        nextToken(); // BANBOKHANDA로 이동

        // 본문 블록
        if (!expectPeek(TokenType::LBRACE))
        {
            return nullptr;
        }

        auto body = parseBlockStatement();
        auto stmt = std::make_unique<RepeatStatement>(std::move(expr), std::move(body));
        stmt->setLocation(startLoc);
        return stmt;
    }

    // 일반 표현식 문장
    if (peekTokenIs(TokenType::SEMICOLON))
    {
        nextToken();
    }

    auto stmt = std::make_unique<ExpressionStatement>(std::move(expr));
    stmt->setLocation(startLoc);
    return stmt;
}

std::unique_ptr<ExpressionStatement> Parser::parseExpressionStatement()
{
    auto startLoc = curToken_.location;  // 표현식 시작 위치 저장
    auto expr = parseExpression(Precedence::LOWEST);

    // 선택적 세미콜론 또는 ASI (Automatic Semicolon Insertion)
    if (peekTokenIs(TokenType::SEMICOLON))
    {
        nextToken();
    }
    // ASI: 줄이 바뀌면 자동으로 세미콜론 삽입
    else if (curToken_.location.line < peekToken_.location.line)
    {
        // 세미콜론 없어도 OK (줄이 바뀜)
    }

    auto stmt = std::make_unique<ExpressionStatement>(std::move(expr));
    stmt->setLocation(startLoc);
    return stmt;
}

std::unique_ptr<VarDeclaration> Parser::parseVarDeclaration()
{
    auto startLoc = curToken_.location;  // 타입 키워드 위치 저장
    std::string typeName = curToken_.literal;

    // 타입 이름으로 Type 객체 조회
    types::Type* varType = types::Type::getBuiltin(typeName);

    // 변수 이름 (IDENTIFIER 또는 타입 키워드도 변수명으로 허용)
    nextToken();

    // ASSIGN이 바로 오면 변수명이 누락된 것
    if (curTokenIs(TokenType::ASSIGN))
    {
        std::string msg = "변수 선언에서 변수명이 누락되었습니다. '" + typeName +
                         "' 타입 뒤에 변수명을 입력해주세요. (예: " + typeName + " 변수명 = 값)";
        recordError(msg, curToken_.location);
        return nullptr;
    }

    if (!curTokenIs(TokenType::IDENTIFIER) &&
        !curTokenIs(TokenType::JEONGSU) &&
        !curTokenIs(TokenType::SILSU) &&
        !curTokenIs(TokenType::MUNJAYEOL) &&
        !curTokenIs(TokenType::NONLI) &&
        !curTokenIs(TokenType::BAEYEOL))
    {
        peekError(TokenType::IDENTIFIER);
        return nullptr;
    }

    std::string varName = curToken_.literal;

    // 초기화 (optional)
    std::unique_ptr<Expression> initializer = nullptr;

    if (peekTokenIs(TokenType::ASSIGN))
    {
        nextToken(); // =
        nextToken(); // 표현식 시작

        initializer = parseExpression(Precedence::LOWEST);

        // Error Recovery: ASSIGN 뒤에 표현식이 필수
        if (!initializer)
        {
            // 에러는 이미 parseExpression()에서 기록됨
            return nullptr;  // 파싱 실패
        }
    }

    // 선택적 세미콜론 또는 ASI (Automatic Semicolon Insertion)
    if (peekTokenIs(TokenType::SEMICOLON))
    {
        nextToken();
    }
    // ASI: 줄이 바뀌면 자동으로 세미콜론 삽입
    else if (curToken_.location.line < peekToken_.location.line)
    {
        // 세미콜론 없어도 OK (줄이 바뀜)
    }

    // NOTE: Symbol Table 등록은 SemanticAnalyzer가 담당
    auto stmt = std::make_unique<VarDeclaration>(typeName, varName, std::move(initializer), varType);
    stmt->setLocation(startLoc);
    return stmt;
}

std::unique_ptr<AssignmentStatement> Parser::parseAssignmentStatement()
{
    // 현재 토큰: 변수 이름 (IDENTIFIER)
    auto startLoc = curToken_.location;  // 변수 이름 위치 저장
    std::string varName = curToken_.literal;

    // "=" 확인
    if (!expectPeek(TokenType::ASSIGN))
    {
        return nullptr;
    }

    nextToken(); // 값 표현식 시작

    auto value = parseExpression(Precedence::LOWEST);

    // Error Recovery: ASSIGN 뒤에 표현식이 필수
    if (!value)
    {
        // 에러는 이미 parseExpression()에서 기록됨
        return nullptr;  // 파싱 실패
    }

    // 선택적 세미콜론 또는 ASI (Automatic Semicolon Insertion)
    if (peekTokenIs(TokenType::SEMICOLON))
    {
        nextToken();
    }
    // ASI: 줄이 바뀌면 자동으로 세미콜론 삽입
    else if (curToken_.location.line < peekToken_.location.line)
    {
        // 세미콜론 없어도 OK (줄이 바뀜)
    }

    auto stmt = std::make_unique<AssignmentStatement>(varName, std::move(value));
    stmt->setLocation(startLoc);
    return stmt;
}

std::unique_ptr<ReturnStatement> Parser::parseReturnStatement()
{
    auto startLoc = curToken_.location;  // "반환" 키워드 위치 저장
    nextToken(); // "반환" 건너뛰기

    std::unique_ptr<Expression> returnValue = nullptr;

    if (!curTokenIs(TokenType::SEMICOLON) && !curTokenIs(TokenType::EOF_TOKEN))
    {
        returnValue = parseExpression(Precedence::LOWEST);
    }

    // 선택적 세미콜론 또는 ASI (Automatic Semicolon Insertion)
    if (peekTokenIs(TokenType::SEMICOLON))
    {
        nextToken();
    }
    // ASI: 줄이 바뀌면 자동으로 세미콜론 삽입
    else if (curToken_.location.line < peekToken_.location.line)
    {
        // 세미콜론 없어도 OK (줄이 바뀜)
    }

    auto stmt = std::make_unique<ReturnStatement>(std::move(returnValue));
    stmt->setLocation(startLoc);
    return stmt;
}

std::unique_ptr<IfStatement> Parser::parseIfStatement()
{
    auto startLoc = curToken_.location;  // "만약" 키워드 위치 저장

    // 조건식 파싱: 괄호는 선택사항
    // "만약 (조건) {", "만약 조건 {", "만약 (a) && (b) {" 모두 지원
    nextToken(); // 조건식 시작

    bool hasParentheses = false;
    auto condition = parseCondition(hasParentheses);

    // then 블록 파싱
    if (!expectPeek(TokenType::LBRACE))
    {
        return nullptr;
    }

    auto thenBranch = parseBlockStatement();

    // else 블록 (optional)
    std::unique_ptr<BlockStatement> elseBranch = nullptr;
    bool elseIf = false;

    if (peekTokenIs(TokenType::ANIMYEON))
    {
        nextToken(); // "아니면" 으로 이동

        if (peekTokenIs(TokenType::MANYAK))
        {
            // "아니면 만약 (조건) { }": else-if 사슬. 중첩 if 를 else 블록 하나로 감싼다.
            elseIf = true;
            nextToken(); // "만약" 으로 이동
            auto nested = parseIfStatement();
            if (!nested)
            {
                return nullptr;
            }
            auto block = std::make_unique<BlockStatement>();
            block->setLocation(nested->location());
            block->addStatement(std::move(nested));
            elseBranch = std::move(block);
        }
        else
        {
            if (!expectPeek(TokenType::LBRACE))
            {
                return nullptr;
            }

            elseBranch = parseBlockStatement();
        }
    }

    auto stmt = std::make_unique<IfStatement>(
        std::move(condition),
        std::move(thenBranch),
        std::move(elseBranch)
    );
    stmt->setLocation(startLoc);
    stmt->setElseIf(elseIf);
    stmt->setConditionParenthesized(hasParentheses);
    return stmt;
}

std::unique_ptr<Expression> Parser::parseCondition(bool& wrapped)
{
    // 조건 전체를 감싼 괄호 한 겹은 문장의 괄호로 보고 식에서는 지운다 (포매터가 문장 쪽에서 쓴다)
    auto condition = parseExpression(Precedence::LOWEST);
    wrapped = condition && condition->parenthesized();
    if (wrapped)
    {
        condition->removeParentheses();
    }
    return condition;
}

std::unique_ptr<BlockStatement> Parser::parseBlockStatement()
{
    auto startLoc = curToken_.location;  // { 토큰 위치 저장
    nextToken(); // { 건너뛰기

    auto statements = parseStatements(TokenType::RBRACE);

    auto stmt = std::make_unique<BlockStatement>(std::move(statements));
    stmt->setLocation(startLoc);
    return stmt;
}

std::unique_ptr<ImportStatement> Parser::parseImportStatement()
{
    // 현재 토큰은 "가져오기"
    auto startLoc = curToken_.location;  // "가져오기" 키워드 위치 저장

    // 가져오기 "경로" 또는 가져오기("경로")
    bool parenthesized = peekTokenIs(TokenType::LPAREN);
    if (parenthesized)
    {
        nextToken();
    }

    // 다음 토큰은 문자열이어야 함
    if (!expectPeek(TokenType::STRING))
    {
        return nullptr;
    }

    std::string modulePath = curToken_.literal;

    if (parenthesized && !expectPeek(TokenType::RPAREN))
    {
        return nullptr;
    }

    auto stmt = std::make_unique<ImportStatement>(modulePath);
    stmt->setLocation(startLoc);
    return stmt;
}

/**
 * @brief 던지다 문장 파싱
 *
 * 문법: `던지다 <expression> ;`
 *
 * @example
 * 던지다 "에러 메시지";
 * 던지다 에러_생성("문제 발생");
 */
std::unique_ptr<ThrowStatement> Parser::parseThrowStatement()
{
    // 현재 토큰은 "던지다"
    auto startLoc = curToken_.location;

    // 다음 토큰부터 던질 값 파싱
    nextToken();
    auto value = parseExpression(Precedence::LOWEST);

    if (!value)
    {
        recordError("던지다 문장에서 던질 값을 파싱할 수 없습니다.", curToken_.location);
        return nullptr;
    }

    // 선택적 세미콜론
    if (peekTokenIs(TokenType::SEMICOLON))
    {
        nextToken();
    }

    auto stmt = std::make_unique<ThrowStatement>(std::move(value));
    stmt->setLocation(startLoc);
    return stmt;
}

/**
 * @brief 시도-오류-마지막 블록 파싱
 *
 * 문법: 시도 { ... } [오류 (errorVar) { ... }]* [마지막 { ... }]
 *
 * @example
 * 시도 {
 *     결과 = 10 / 0;
 * } 오류 (e) {
 *     출력(e);
 * } 마지막 {
 *     정리();
 * }
 */
std::unique_ptr<TryStatement> Parser::parseTryStatement()
{
    // 현재 토큰은 "시도"
    auto startLoc = curToken_.location;

    // Try 블록 파싱
    if (!expectPeek(TokenType::LBRACE))
    {
        return nullptr;
    }

    auto tryBlock = parseBlockStatement();
    if (!tryBlock)
    {
        return nullptr;
    }

    // Catch 절 파싱 (0개 이상)
    std::vector<std::unique_ptr<CatchClause>> catchClauses;

    while (peekTokenIs(TokenType::ORYU))
    {
        nextToken(); // "오류"로 이동

        // 에러 변수명 파싱: (errorVarName)
        if (!expectPeek(TokenType::LPAREN))
        {
            return nullptr;
        }

        if (!expectPeek(TokenType::IDENTIFIER))
        {
            return nullptr;
        }

        std::string errorVarName = curToken_.literal;

        if (!expectPeek(TokenType::RPAREN))
        {
            return nullptr;
        }

        // Catch 블록 파싱
        if (!expectPeek(TokenType::LBRACE))
        {
            return nullptr;
        }

        auto catchBody = parseBlockStatement();
        if (!catchBody)
        {
            return nullptr;
        }

        catchClauses.push_back(
            std::make_unique<CatchClause>(errorVarName, std::move(catchBody))
        );
    }

    // Finally 블록 파싱 (선택적)
    std::unique_ptr<BlockStatement> finallyBlock = nullptr;

    if (peekTokenIs(TokenType::MAJIMAK))
    {
        nextToken(); // "마지막"으로 이동

        if (!expectPeek(TokenType::LBRACE))
        {
            return nullptr;
        }

        finallyBlock = parseBlockStatement();
        if (!finallyBlock)
        {
            return nullptr;
        }
    }

    // 최소 하나의 catch 또는 finally가 있어야 함
    if (catchClauses.empty() && !finallyBlock)
    {
        recordError("시도 문장에는 최소 하나의 오류 절 또는 마지막 절이 필요합니다.", curToken_.location);
        return nullptr;
    }

    auto stmt = std::make_unique<TryStatement>(
        std::move(tryBlock),
        std::move(catchClauses),
        std::move(finallyBlock)
    );
    stmt->setLocation(startLoc);
    return stmt;
}

} // namespace parser
} // namespace kingsejong
