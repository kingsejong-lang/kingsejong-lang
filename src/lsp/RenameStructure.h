#pragma once

/**
 * @file RenameStructure.h
 * @brief 이름 바꾸기용 토큰 읽기, 토큰 구조 트리, 실행 중 AST 구조 견주기
 */

#include "ast/Statement.h"
#include "lexer/Token.h"
#include <cstddef>
#include <initializer_list>
#include <set>
#include <string>
#include <unordered_set>
#include <vector>

namespace kingsejong {
namespace lsp {

/// 없는 토큰의 번호
constexpr size_t NO_TOKEN = static_cast<size_t>(-1);

/// 이름 바꾸기 검사가 공통으로 쓰는 토큰 목록을 읽는다 (끝 토큰은 제외한다)
std::vector<lexer::Token> readRenameTokens(const std::string& content);

/// 이름이거나 낱말로 된 예약어인가
bool isRenameWordToken(const lexer::Token& token);

/// 토큰이 특정 이름의 식별자인가
bool isRenameIdentifier(const lexer::Token& token, const std::string& name);

/**
 * @brief 토큰에서 괄호의 짝, 함수, 클래스 본문을 찾아 둔다
 *
 * 모양이 딱 맞는 것만 찾는다. 찾지 못한 함수나 반복문의 이름은 바깥의 같은 이름과 함께 바뀔 뿐이다.
 * isBalanced 가 아니면 구조를 알 수 없으므로 토큰 말고는 쓰지 않는다.
 */
class TokenTree
{
public:
    /// 매개변수 목록의 '(' 부터 본문의 '}' 까지. 함수의 이름은 밖이다
    struct Function
    {
        size_t open;
        size_t body;
        size_t end;

        bool contains(size_t at) const { return open <= at && at <= end; }
    };

    explicit TokenTree(const std::string& content);

    /// 괄호의 짝이 모두 맞고 함수마다 본문의 '{' 가 있는가
    bool isBalanced() const { return balanced_; }

    const std::vector<lexer::Token>& tokens() const { return tokens_; }
    const std::vector<Function>& functions() const { return functions_; }
    const std::set<size_t>& classBodies() const { return classBodies_; }

    /// i 번째 토큰의 종류. 없는 토큰이면 EOF_TOKEN
    lexer::TokenType type(size_t i) const;

    /// i 번째 토큰을 감싼 가장 안쪽 여는 괄호. 없으면 NO_TOKEN
    size_t parent(size_t i) const;

    /// 괄호의 짝. 괄호가 아니면 NO_TOKEN
    size_t partner(size_t i) const;

    /// '.' 뒤, 클래스가 선언하는 필드와 메서드의 이름, "사람의 이름" 의 이름인가
    bool isMember(size_t i) const;

    /// 변수인지 아닌지 정할 수 없는 자리인가: "d의 크기로 변환한다", "d의 (크기)", 필드의 초깃값
    bool isUncertain(size_t i) const;

    /// 이 함수의 매개변수인가
    bool isParameter(const Function& function, size_t i) const;

    /// 어떤 함수의 매개변수인가
    bool isAnyParameter(size_t i) const;

    /// 토큰이 어떤 함수(메서드, 생성자, 이름 없는 함수 포함) 본문이나 매개변수 목록 안에 있는가
    bool inFunction(size_t i) const;

    /// i 가 반복 변수나 오류 변수이면 그 본문을 여는 '{', 아니면 NO_TOKEN
    size_t bodyOfVariable(size_t i) const;

    /// 함수에서 처음 나오는 자리가 언제나 실행되는 타입 선언인가: i 는 이 이름이 처음 나오는 토큰
    bool declaresForWholeFunction(const Function& function, size_t i) const;

    /// 이 문서가 이 이름을 정의하는 자리인가
    bool isDefinition(size_t i) const;

    /// i 가 모듈을 가져오는 문장의 '가져오기' 이면 경로의 번호, 아니면 NO_TOKEN
    size_t importedPath(size_t i) const;

    /// begin 부터 end 까지에 가져오기가 있는가
    bool importsBetween(size_t begin, size_t end) const;

private:
    bool isPossessiveCall(size_t i) const;
    bool isCalled(size_t i) const;
    bool opensPossessedGroup(size_t i) const;
    bool inClassBody(size_t i) const;
    bool inFieldInitializer(size_t i) const;
    size_t classBody(size_t i) const;
    size_t parametersOfFunction(size_t i) const;
    bool startsStatement(size_t i) const;
    bool isBoundary(size_t i) const;
    bool isForEachVariable(size_t i) const;
    bool isErrorVariable(size_t i) const;
    size_t bodyAfterVariable(size_t i) const;
    bool hasHeaderOnOneLine(size_t i) const;
    size_t rangeHeaderEnd(size_t i) const;
    size_t findInHeader(size_t from, std::initializer_list<lexer::TokenType> wanted, bool allowJosa) const;
    size_t afterLoopWord(size_t i) const;
    bool initializerUses(size_t i, const std::string& name) const;
    bool isPatternVariable(size_t i) const;

    bool balanced_ = false;
    std::vector<lexer::Token> tokens_;
    std::vector<size_t> parent_;
    std::vector<size_t> partner_;
    std::set<size_t> classBodies_;
    std::vector<Function> functions_;
    std::unordered_set<size_t> functionOpens_;
    std::unordered_set<size_t> functionScopes_;
};

/// 토큰 구조와 파서 AST 가 안전 조건을 모두 만족하면 빈 문자열, 어긋나면 이유를 돌려준다
std::string verifyStructureAgainstAst(const TokenTree& tree, const ast::Program& program);

} // namespace lsp
} // namespace kingsejong
