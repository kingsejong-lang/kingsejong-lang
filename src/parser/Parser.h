#pragma once

/**
 * @file Parser.h
 * @brief KingSejong 언어 파서 (Pratt Parsing 알고리즘)
 * @author KingSejong Team
 * @date 2025-11-07
 */

#include "lexer/Lexer.h"
#include "lexer/Token.h"
#include "ast/Node.h"
#include "ast/Expression.h"
#include "ast/Statement.h"
#include <memory>
#include <vector>
#include <string>
#include <functional>
#include <unordered_map>

namespace kingsejong {
namespace parser {

using namespace lexer;
using namespace ast;

/**
 * @enum ParseFeature
 * @brief 표현식 파싱 시 허용할 문법 기능을 제어하는 플래그
 *
 * 비트마스크로 여러 기능을 조합할 수 있습니다.
 * 특정 컨텍스트에서 특정 문법 요소를 금지할 때 사용합니다.
 */
enum class ParseFeature : uint32_t
{
    None       = 0,              ///< 모든 기능 비활성화
    Range      = 1 << 0,         ///< 범위 표현식 (부터...까지) 허용
    // 향후 확장: Assignment = 1 << 1, Lambda = 1 << 2, Pipe = 1 << 3, ...
    All        = 0xFFFFFFFFu     ///< 모든 기능 활성화 (기본값)
};

/// ParseFeature 비트마스크 OR 연산자
inline ParseFeature operator|(ParseFeature a, ParseFeature b)
{
    return static_cast<ParseFeature>(
        static_cast<uint32_t>(a) | static_cast<uint32_t>(b)
    );
}

/// ParseFeature 비트마스크 AND 연산자
inline ParseFeature operator&(ParseFeature a, ParseFeature b)
{
    return static_cast<ParseFeature>(
        static_cast<uint32_t>(a) & static_cast<uint32_t>(b)
    );
}

/// ParseFeature 비트마스크 NOT 연산자
inline ParseFeature operator~(ParseFeature a)
{
    return static_cast<ParseFeature>(~static_cast<uint32_t>(a));
}

/// ParseFeature 플래그 확인 헬퍼
inline bool hasFeature(ParseFeature features, ParseFeature flag)
{
    return (static_cast<uint32_t>(features) & static_cast<uint32_t>(flag)) != 0;
}

/**
 * @class Parser
 * @brief Pratt Parsing 알고리즘을 사용한 파서
 *
 * Top-Down Operator Precedence (Pratt) Parsing을 사용하여
 * 토큰 스트림을 AST로 변환합니다.
 */
class Parser
{
public:
    /**
     * @enum Precedence
     * @brief 연산자 우선순위
     *
     * 낮은 값일수록 낮은 우선순위를 가집니다.
     */
    enum class Precedence
    {
        LOWEST = 0,         ///< 가장 낮은 우선순위
        ASSIGN,             ///< = (할당)
        RANGE,              ///< 부터...까지 (범위 연산자)
        OR,                 ///< || (논리 OR)
        AND,                ///< && (논리 AND)
        EQUALS,             ///< ==, != (동등 비교)
        LESSGREATER,        ///< <, >, <=, >= (크기 비교)
        BIT_OR,             ///< | (비트 OR). 비트 연산은 비교보다 강하게 묶는다 (x & 1 == 0 은 (x & 1) == 0)
        BIT_XOR,            ///< ^ (비트 XOR)
        BIT_AND,            ///< & (비트 AND)
        SHIFT,              ///< <<, >> (비트 이동)
        SUM,                ///< +, - (덧셈, 뺄셈)
        PRODUCT,            ///< *, /, % (곱셈, 나눗셈, 나머지)
        PREFIX,             ///< -X, !X (단항 연산자)
        CALL,               ///< 함수호출()
        INDEX               ///< 배열[인덱스]
    };

    explicit Parser(Lexer& lexer);

    /**
     * @brief 전체 프로그램 파싱
     * @return Program AST 노드
     */
    std::unique_ptr<Program> parseProgram();

    /**
     * @brief 에러 메시지 목록 반환
     * @return 파싱 중 발생한 에러 메시지들
     */
    const std::vector<std::string>& errors() const { return errors_; }

    /**
     * @brief 위치가 붙은 파싱 에러
     *
     * 메시지만으로는 LSP 진단과 에러 리포터가 줄을 가리킬 수 없다. 위치는 에러를
     * 낸 시점의 토큰(기대 토큰 검사면 다음 토큰, 그 외는 현재 토큰) 위치다.
     */
    struct ParseError
    {
        std::string message;
        ast::SourceLocation location;
    };

    /**
     * @brief 위치가 붙은 에러 목록 (errors() 와 같은 순서)
     */
    const std::vector<ParseError>& errorDetails() const { return errorDetails_; }

private:
    // 타입 별칭
    using PrefixParseFn = std::function<std::unique_ptr<Expression>()>;
    using InfixParseFn = std::function<std::unique_ptr<Expression>(std::unique_ptr<Expression>)>;

    Lexer& lexer_;
    Token curToken_;
    Token peekToken_;
    Token peekPeekToken_;       ///< LL(2) lookahead: 2칸 앞 토큰
    Token peekPeekPeekToken_;   ///< LL(3) lookahead: 3칸 앞 토큰
    Token peekPeekPeekPeekToken_; ///< LL(4) lookahead: 4칸 앞 토큰
    int braceDepth_ = 0;        ///< curToken_ 직전까지 지나온 중괄호 깊이
    std::vector<std::string> errors_;
    std::vector<ParseError> errorDetails_;

    /// 에러를 메시지 목록과 위치 목록에 함께 기록한다
    void recordError(const std::string& message, const ast::SourceLocation& location);

    // Pratt Parsing 함수 맵
    std::unordered_map<TokenType, PrefixParseFn> prefixParseFns_;
    std::unordered_map<TokenType, InfixParseFn> infixParseFns_;

    // 토큰 관리
    void nextToken();
    bool curTokenIs(TokenType type) const;
    bool peekTokenIs(TokenType type) const;
    bool peek2TokenIs(TokenType type) const;  ///< LL(2): 2칸 앞 토큰 타입 확인
    bool peek3TokenIs(TokenType type) const;  ///< LL(3): 3칸 앞 토큰 타입 확인
    bool peek4TokenIs(TokenType type) const;  ///< LL(4): 4칸 앞 토큰 타입 확인
    bool expectPeek(TokenType type);

    // 에러 처리
    void peekError(TokenType expected);
    void noPrefixParseFnError(TokenType type);
    /// 조사·예약어를 이름(변수·매개변수)으로 쓴 경우의 오류. token 이 그런 단어가 아니면 false
    bool reservedNameError(const Token& token);
    void synchronize();  ///< Panic Mode Recovery: 다음 문장 시작까지 건너뛰기

    // 우선순위
    Precedence curPrecedence() const;
    Precedence peekPrecedence() const;
    Precedence tokenPrecedence(TokenType type) const;

    // 문장 파싱
    std::unique_ptr<Statement> parseStatement();
    std::unique_ptr<ExpressionStatement> parseExpressionStatement();
    std::unique_ptr<VarDeclaration> parseVarDeclaration();
    std::unique_ptr<AssignmentStatement> parseAssignmentStatement();
    std::unique_ptr<ReturnStatement> parseReturnStatement();
    /// @brief 중단 / 계속 (뒤에 아무것도 받지 않는다)
    std::unique_ptr<Statement> parseLoopControlStatement();
    std::unique_ptr<IfStatement> parseIfStatement();

    /// 멤버·메서드 이름 자리에 올 수 있는 토큰인가. 식별자와, 글자로 된 키워드("가져오기", "마지막")를 허용한다.
    bool isNameToken(const Token& token) const;

    /// 매개변수 이름을 읽는다. 식별자, 타입 키워드("함수(배열)"), 타입 있는 선언("배열 arr")을 받는다.
    bool readParameterName(std::string& name, std::string* typeName = nullptr);
    std::unique_ptr<WhileStatement> parseWhileStatement();
    std::unique_ptr<RepeatStatement> parseRepeatStatement();
    std::unique_ptr<RangeForStatement> parseRangeForStatement();

    /**
     * @brief 요소 반복문의 나머지를 파싱: "<컬렉션> 각각에 대해 변수로 [반복한다] { ... }"
     * @param collection 이미 파싱한 컬렉션 식 (현재 토큰은 그 마지막 토큰, 다음 토큰은 각각)
     * @param startLoc 문장 시작 위치
     */
    std::unique_ptr<Statement> parseForEachRest(std::unique_ptr<Expression> collection,
                                                const ast::SourceLocation& startLoc);
    /// 범위 반복문 끝의 선택 키워드("반복한다", "반복", "반복 하라")를 읽어 원래 표기를 돌려준다. 없으면 빈 문자열.
    std::string parseOptionalLoopWord();
    /// 지금 부르는 infix 함수를 감싼 parseExpression 의 우선순위 (조사식이 읽는다)
    Precedence infixContext_ = Precedence::LOWEST;
    /// 만약·반복 문의 조건을 읽는다. 조건 전체가 괄호로 감싸였으면 wrapped 를 true 로 한다.
    std::unique_ptr<Expression> parseCondition(bool& wrapped);
    std::unique_ptr<BlockStatement> parseBlockStatement();
    std::unique_ptr<ImportStatement> parseImportStatement();
    std::unique_ptr<ThrowStatement> parseThrowStatement();
    std::unique_ptr<TryStatement> parseTryStatement();

    // 클래스 파싱 (Phase 7.1)
    std::unique_ptr<ClassStatement> parseClassStatement();
    std::unique_ptr<FieldDeclaration> parseFieldDeclaration(AccessModifier access);
    std::unique_ptr<MethodDeclaration> parseMethodDeclaration(AccessModifier access);
    std::unique_ptr<ConstructorDeclaration> parseConstructorDeclaration();
    std::vector<Parameter> parseParameterList();

    // 표현식 파싱 (Pratt Parsing 핵심)
    std::unique_ptr<Expression> parseExpression(
        Precedence precedence,
        ParseFeature features = ParseFeature::All
    );

    // Prefix 파싱 함수들
    std::unique_ptr<Expression> parseIdentifier();
    std::unique_ptr<Expression> parseIntegerLiteral();
    std::unique_ptr<Expression> parseFloatLiteral();
    std::unique_ptr<Expression> parseStringLiteral();
    std::unique_ptr<Expression> parseBooleanLiteral();
    std::unique_ptr<Expression> parsePrefixExpression();
    std::unique_ptr<Expression> parseGroupedExpression();
    std::unique_ptr<Expression> parseArrayLiteral();
    std::unique_ptr<Expression> parseDictionaryLiteral();  // Phase 7.2: 딕셔너리
    std::unique_ptr<Expression> parseFunctionLiteral();
    std::unique_ptr<Expression> parseAsyncFunctionLiteral();  // Phase 7.3: 비동기 함수
    std::unique_ptr<Expression> parseAsyncFunctionRest(const ast::SourceLocation& startLoc);  // "(" 부터 본문까지
    std::unique_ptr<Expression> parseAwaitExpression();       // Phase 7.3: await
    std::unique_ptr<Expression> parseThisExpression();     // Phase 7.1: 자신
    std::unique_ptr<Expression> parseNewExpression();      // Phase 7.1: 객체 생성

    // Infix 파싱 함수들
    std::unique_ptr<Expression> parseBinaryExpression(std::unique_ptr<Expression> left);
    std::unique_ptr<Expression> parseCallExpression(std::unique_ptr<Expression> function);
    std::unique_ptr<Expression> parseIndexExpression(std::unique_ptr<Expression> left);
    std::unique_ptr<Expression> parseJosaExpression(std::unique_ptr<Expression> left);
    std::unique_ptr<Expression> parseRangeExpression(std::unique_ptr<Expression> left);
    std::unique_ptr<Expression> parseMatchExpression(std::unique_ptr<Expression> left);

    // 패턴 매칭 파싱 (F5.5)
    std::unique_ptr<Pattern> parsePattern();
    std::unique_ptr<Pattern> parseLiteralPattern();
    std::unique_ptr<Pattern> parseWildcardPattern();
    std::unique_ptr<Pattern> parseBindingPattern();
    std::unique_ptr<Pattern> parseArrayPattern();
    MatchCase parseMatchCase();
    void skipToClosingBrace(int targetDepth);

    // 헬퍼 함수들
    std::vector<std::unique_ptr<Expression>> parseExpressionList(TokenType endToken);
    std::vector<std::unique_ptr<Statement>> parseStatements(TokenType endToken);

    // 조사 파싱 헬퍼
    bool isJosaToken(TokenType type) const;
    bool isConversionIdiom(const JosaExpression* josa) const;
    Expression* chainParent(Expression* method) const;
    lexer::JosaRecognizer::JosaType tokenToJosaType(TokenType type) const;

    // 범위 파싱 헬퍼
    bool isRangeStartToken(TokenType type) const;
    bool isRangeEndToken(TokenType type) const;
    bool isRangeForPattern() const;  ///< LL(4): 범위 for문 패턴 확인 (휴리스틱 제거)

    // 파싱 함수 등록
    void registerPrefixFn(TokenType type, PrefixParseFn fn);
    void registerInfixFn(TokenType type, InfixParseFn fn);
    void registerParseFunctions();
};

} // namespace parser
} // namespace kingsejong
