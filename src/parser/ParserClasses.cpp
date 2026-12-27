/**
 * @file ParserClasses.cpp
 * @brief 클래스 선언 파싱 구현 (필드, 메서드, 생성자)
 */

#include "Parser.h"

namespace kingsejong {
namespace parser {

// ============================================================================
// 클래스 파싱 (Phase 7.1)
// ============================================================================

/**
 * @brief 클래스 정의 파싱
 *
 * 문법: `클래스 <이름> [상속 <부모클래스>] { ... }`
 *
 * @example
 * 클래스 사람 {
 *     비공개 문자열 이름
 *     공개 정수 나이
 *
 *     생성자(이름, 나이) {
 *         자신.이름 = 이름
 *         자신.나이 = 나이
 *     }
 *
 *     공개 함수 인사하기() {
 *         출력("안녕하세요, " + 자신.이름 + "입니다")
 *     }
 * }
 */
std::unique_ptr<ClassStatement> Parser::parseClassStatement()
{
    auto startLoc = curToken_.location;  // "클래스" 키워드 위치 저장

    // 클래스 이름
    if (!expectPeek(TokenType::IDENTIFIER))
    {
        return nullptr;
    }

    std::string className = curToken_.literal;

    // 상속 처리 (선택적)
    std::string superClass;
    if (peekTokenIs(TokenType::SANGSOK))
    {
        nextToken();  // "상속"으로 이동

        if (!expectPeek(TokenType::IDENTIFIER))
        {
            return nullptr;
        }

        superClass = curToken_.literal;
    }

    // 클래스 본문 시작 "{"
    if (!expectPeek(TokenType::LBRACE))
    {
        return nullptr;
    }

    nextToken();  // "{" 다음으로 이동

    // 클래스 멤버 파싱
    std::vector<std::unique_ptr<FieldDeclaration>> fields;
    std::unique_ptr<ConstructorDeclaration> constructor;
    std::vector<std::unique_ptr<MethodDeclaration>> methods;

    while (!curTokenIs(TokenType::RBRACE) && !curTokenIs(TokenType::EOF_TOKEN))
    {
        // 접근 제한자 확인
        AccessModifier access = AccessModifier::PUBLIC;  // 기본값: 공개

        if (curTokenIs(TokenType::GONGGAE))
        {
            access = AccessModifier::PUBLIC;
            nextToken();  // 접근 제한자 건너뛰기
        }
        else if (curTokenIs(TokenType::BIGONGGAE))
        {
            access = AccessModifier::PRIVATE;
            nextToken();  // 접근 제한자 건너뛰기
        }

        // 생성자인지 확인
        if (curTokenIs(TokenType::SAENGSEONGJA))
        {
            if (constructor)
            {
                recordError("클래스에는 하나의 생성자만 허용됩니다.", curToken_.location);
                return nullptr;
            }

            constructor = parseConstructorDeclaration();
            if (!constructor)
            {
                return nullptr;
            }
        }
        // 메서드인지 확인 (함수 키워드)
        else if (curTokenIs(TokenType::HAMSU))
        {
            auto method = parseMethodDeclaration(access);
            if (!method)
            {
                return nullptr;
            }
            methods.push_back(std::move(method));
        }
        // 필드 선언 (타입 키워드로 시작)
        else if (curTokenIs(TokenType::JEONGSU) || curTokenIs(TokenType::SILSU) ||
                 curTokenIs(TokenType::MUNJAYEOL) || curTokenIs(TokenType::NONLI) ||
                 curTokenIs(TokenType::BAEYEOL))
        {
            auto field = parseFieldDeclaration(access);
            if (!field)
            {
                return nullptr;
            }
            fields.push_back(std::move(field));
        }
        else
        {
            recordError("클래스 멤버로 예상하지 못한 토큰: " + tokenTypeToString(curToken_.type), curToken_.location);
            return nullptr;
        }

        nextToken();  // 다음 멤버로 이동
    }

    if (!curTokenIs(TokenType::RBRACE))
    {
        peekError(TokenType::RBRACE);
        return nullptr;
    }

    auto stmt = std::make_unique<ClassStatement>(
        className,
        std::move(fields),
        std::move(constructor),
        std::move(methods),
        superClass
    );
    stmt->setLocation(startLoc);
    return stmt;
}

/**
 * @brief 필드 선언 파싱
 *
 * 문법: `[공개|비공개] <타입> <이름> [= <초기값>]`
 *
 * @example
 * 비공개 문자열 이름 = "홍길동"
 * 공개 정수 나이
 */
std::unique_ptr<FieldDeclaration> Parser::parseFieldDeclaration(AccessModifier access)
{
    auto startLoc = curToken_.location;  // 타입 키워드 위치 저장

    // 타입 이름
    std::string typeName = curToken_.literal;

    // 필드 이름
    if (!expectPeek(TokenType::IDENTIFIER))
    {
        return nullptr;
    }

    std::string fieldName = curToken_.literal;

    // 초기화 표현식 (선택적)
    std::unique_ptr<Expression> initializer = nullptr;

    if (peekTokenIs(TokenType::ASSIGN))
    {
        nextToken();  // "=" 로 이동
        nextToken();  // 초기값 표현식으로 이동

        initializer = parseExpression(Precedence::LOWEST);

        if (!initializer)
        {
            return nullptr;
        }
    }

    auto field = std::make_unique<FieldDeclaration>(access, typeName, fieldName, std::move(initializer));
    field->setLocation(startLoc);
    return field;
}

/**
 * @brief 메서드 선언 파싱
 *
 * 문법: `[공개|비공개] 함수 <이름>(<매개변수>) { ... }`
 *
 * @example
 * 공개 함수 인사하기() {
 *     출력("안녕하세요")
 * }
 */
std::unique_ptr<MethodDeclaration> Parser::parseMethodDeclaration(AccessModifier access)
{
    auto startLoc = curToken_.location;  // "함수" 키워드 위치 저장

    // 메서드 이름. "가져오기" 처럼 키워드와 겹치는 이름도 메서드 이름으로는 허용한다.
    if (!isNameToken(peekToken_))
    {
        peekError(TokenType::IDENTIFIER);
        return nullptr;
    }
    nextToken();

    std::string methodName = curToken_.literal;

    // 매개변수 리스트 파싱
    if (!expectPeek(TokenType::LPAREN))
    {
        return nullptr;
    }

    auto parameters = parseParameterList();

    // 메서드 본문
    if (!expectPeek(TokenType::LBRACE))
    {
        return nullptr;
    }

    auto body = parseBlockStatement();

    if (!body)
    {
        return nullptr;
    }

    // 반환 타입은 빈 문자열 (나중에 타입 추론으로 결정)
    std::string returnType = "";

    auto method = std::make_unique<MethodDeclaration>(
        access,
        returnType,
        methodName,
        std::move(parameters),
        std::move(body)
    );
    method->setLocation(startLoc);
    return method;
}

/**
 * @brief 생성자 선언 파싱
 *
 * 문법: `생성자(<매개변수>) { ... }`
 *
 * @example
 * 생성자(이름, 나이) {
 *     자신.이름 = 이름
 *     자신.나이 = 나이
 * }
 */
std::unique_ptr<ConstructorDeclaration> Parser::parseConstructorDeclaration()
{
    auto startLoc = curToken_.location;  // "생성자" 키워드 위치 저장

    // 매개변수 리스트
    if (!expectPeek(TokenType::LPAREN))
    {
        return nullptr;
    }

    auto parameters = parseParameterList();

    // 생성자 본문
    if (!expectPeek(TokenType::LBRACE))
    {
        return nullptr;
    }

    auto body = parseBlockStatement();

    if (!body)
    {
        return nullptr;
    }

    auto constructor = std::make_unique<ConstructorDeclaration>(std::move(parameters), std::move(body));
    constructor->setLocation(startLoc);
    return constructor;
}

} // namespace parser
} // namespace kingsejong
