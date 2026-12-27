/**
 * @file RenamePlanner.cpp
 * @brief 이름 바꾸기에서 고칠 자리를 정하고 안전한지 확인하는 구현
 */

#include "lsp/RenamePlanner.h"
#include "lsp/LspUtils.h"
#include "common/UTF8Utils.h"
#include "lexer/JosaRecognizer.h"
#include "lexer/Lexer.h"
#include "parser/Parser.h"
#include "semantic/SemanticAnalyzer.h"
#include <algorithm>
#include <cctype>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <optional>
#include <set>
#include <system_error>
#include <utility>

namespace kingsejong {
namespace lsp {

namespace {

using lexer::Token;
using lexer::TokenType;

/// 없는 토큰의 번호
constexpr size_t NONE = static_cast<size_t>(-1);

// ============================================================================
// 토큰 읽기
// ============================================================================

/// "각각에 대해 이름으로 {" 의 한 토큰 "이름으로" 를 이름과 조사로 나눈다. 파서(parseForEachRest)와 같은 방법이다
std::optional<std::pair<Token, Token>> splitLoopVariable(const Token& word)
{
    for (const std::string particle : {"으로", "로"})
    {
        if (word.literal.size() <= particle.size() ||
            word.literal.compare(word.literal.size() - particle.size(), particle.size(), particle) != 0)
        {
            continue;
        }
        const std::string base = word.literal.substr(0, word.literal.size() - particle.size());
        const std::string expected =
            lexer::JosaRecognizer::selectOrBoth(base, lexer::JosaRecognizer::JosaType::RO_EURO);
        if (expected == particle || expected == "(으)로")
        {
            Token name = word;
            name.literal = base;
            name.type = lexer::lookupKeyword(base);  // "정수로" 의 변수는 본문에서도 예약어로 읽힌다
            Token josa = word;
            josa.literal = particle;
            josa.type = lexer::lookupKeyword(particle);
            josa.location.column += static_cast<int>(base.size());
            return std::make_pair(name, josa);
        }
    }
    return std::nullopt;
}

/// 이 파일의 검사는 모두 이 함수가 읽은 토큰을 본다 (끝 토큰은 빼고 돌려준다)
std::vector<Token> readTokens(const std::string& text)
{
    std::vector<Token> tokens;
    lexer::Lexer lexer(text);
    for (Token token = lexer.nextToken(); token.type != TokenType::EOF_TOKEN; token = lexer.nextToken())
    {
        const size_t count = tokens.size();
        if (token.type == TokenType::IDENTIFIER && count >= 2 && tokens[count - 1].type == TokenType::E_DAEHAE &&
            tokens[count - 2].type == TokenType::GAKGAK)
        {
            if (const auto parts = splitLoopVariable(token))
            {
                tokens.push_back(parts->first);
                tokens.push_back(parts->second);
                continue;
            }
        }
        tokens.push_back(token);
    }
    return tokens;
}

bool isName(const Token& token, const std::string& name)
{
    return token.type == TokenType::IDENTIFIER && token.literal == name;
}

/// 이름이거나 낱말로 된 예약어인가
bool isWord(const Token& token)
{
    if (token.type == TokenType::STRING || token.type == TokenType::ILLEGAL || token.literal.empty())
    {
        return false;
    }
    const auto first = static_cast<unsigned char>(token.literal[0]);
    return token.type == TokenType::IDENTIFIER || std::isalpha(first) ||
           (first & common::UTF8_3BYTE_MASK) == common::UTF8_3BYTE_PATTERN;
}

bool isOneOf(TokenType type, std::initializer_list<TokenType> types)
{
    return std::find(types.begin(), types.end(), type) != types.end();
}

/// 변수나 필드를 선언하는 타입인가. "문자" 는 선언에 쓰지 못하고 이름으로 읽힌다
bool isTypeWord(TokenType type)
{
    return isOneOf(type, {TokenType::JEONGSU, TokenType::SILSU, TokenType::MUNJAYEOL, TokenType::NONLI,
                          TokenType::BAEYEOL});
}

bool isRo(TokenType type)
{
    return type == TokenType::JOSA_RO || type == TokenType::JOSA_EURO;
}

bool isJosa(TokenType type)
{
    return isOneOf(type, {TokenType::JOSA_EUL, TokenType::JOSA_REUL, TokenType::JOSA_I, TokenType::JOSA_GA,
                          TokenType::JOSA_EUN, TokenType::JOSA_NEUN, TokenType::JOSA_UI, TokenType::JOSA_RO,
                          TokenType::JOSA_EURO, TokenType::JOSA_ESO, TokenType::JOSA_E});
}

/// 여는 괄호의 짝이 될 괄호. 여는 괄호가 아니면 EOF_TOKEN
TokenType closerOf(TokenType type)
{
    switch (type)
    {
        case TokenType::LPAREN: return TokenType::RPAREN;
        case TokenType::LBRACE: return TokenType::RBRACE;
        case TokenType::LBRACKET: return TokenType::RBRACKET;
        default: return TokenType::EOF_TOKEN;
    }
}

bool isCloser(TokenType type)
{
    return isOneOf(type, {TokenType::RPAREN, TokenType::RBRACE, TokenType::RBRACKET});
}

/// 식을 끝낼 수 있는 토큰인가. 이런 토큰 바로 뒤에서 새 문장이 시작할 수 있다
bool endsExpression(TokenType type)
{
    return isOneOf(type, {TokenType::IDENTIFIER, TokenType::INTEGER, TokenType::FLOAT, TokenType::STRING,
                          TokenType::CHAM, TokenType::GEOJIT, TokenType::RPAREN, TokenType::RBRACKET,
                          TokenType::RBRACE});
}

/// 새 문장을 여는 토큰인가. 앞의 식을 이어 갈 수도 있는 괄호와 '-' 는 넣지 않는다
bool opensStatement(TokenType type)
{
    return isTypeWord(type) ||
           isOneOf(type, {TokenType::IDENTIFIER, TokenType::INTEGER, TokenType::FLOAT, TokenType::STRING,
                          TokenType::CHAM, TokenType::GEOJIT, TokenType::MUNJA, TokenType::HAMSU,
                          TokenType::BIDONGGI, TokenType::DAEGI, TokenType::JASIN, TokenType::SANGWI,
                          TokenType::KEULLAESU, TokenType::GAJYEOOGI, TokenType::MANYAK, TokenType::BANBOKK,
                          TokenType::DONGAN, TokenType::JUNGDAN, TokenType::GYESOK, TokenType::BANHWAN,
                          TokenType::SIDO, TokenType::DEONJIDA});
}

// ============================================================================
// 문서의 구조
// ============================================================================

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

    explicit TokenTree(const std::string& content)
        : tokens_(readTokens(content)), parent_(tokens_.size(), NONE), partner_(tokens_.size(), NONE)
    {
        std::vector<size_t> open;
        for (size_t i = 0; i < tokens_.size(); ++i)
        {
            if (isCloser(type(i)))
            {
                if (open.empty() || type(i) != closerOf(type(open.back())))
                {
                    return;
                }
                partner_[open.back()] = i;
                partner_[i] = open.back();
                open.pop_back();
            }
            parent_[i] = open.empty() ? NONE : open.back();
            if (closerOf(type(i)) != TokenType::EOF_TOKEN)
            {
                open.push_back(i);
            }
        }
        if (!open.empty())
        {
            return;
        }
        // 생성자를 알아보려면 클래스 본문을 먼저 알아야 한다. 클래스의 머리는 본문보다 앞에 있다
        for (size_t i = 0; i < tokens_.size(); ++i)
        {
            const size_t body = classBody(i);
            if (body != NONE)
            {
                classBodies_.insert(body);
            }
            const size_t parameters = parametersOfFunction(i);
            if (parameters == NONE)
            {
                continue;
            }
            const size_t functionBody = partner(parameters) + 1;
            if (type(functionBody) != TokenType::LBRACE)
            {
                return;
            }
            functions_.push_back({parameters, functionBody, partner(functionBody)});
        }
        balanced_ = true;
    }

    /// 괄호의 짝이 모두 맞고 함수마다 본문의 '{' 가 있는가. 파서는 닫히지 않은 블록을 문서의 끝에서 끝난 것으로 보고,
    /// 함수의 머리 뒤에 오는 토큰이 '{' 인지 확인하지 않는다. 그런 문서는 오류가 없어도 괄호의 짝을 믿을 수 없다
    bool isBalanced() const { return balanced_; }

    const std::vector<Token>& tokens() const { return tokens_; }
    const std::vector<Function>& functions() const { return functions_; }

    /// i 번째 토큰의 종류. 없는 토큰이면 EOF_TOKEN
    TokenType type(size_t i) const { return i < tokens_.size() ? tokens_[i].type : TokenType::EOF_TOKEN; }

    /// '.' 뒤, 클래스가 선언하는 필드와 메서드의 이름, "사람의 이름" 의 이름인가
    bool isMember(size_t i) const
    {
        const TokenType before = type(i - 1);
        return before == TokenType::DOT || (before == TokenType::JOSA_UI && !isPossessiveCall(i)) ||
               (inClassBody(i) && (before == TokenType::HAMSU || isTypeWord(before)));
    }

    /// 변수인지 아닌지 정할 수 없는 자리인가: "d의 크기로 변환한다", "d의 (크기)", 필드의 초깃값
    bool isUncertain(size_t i) const
    {
        return (type(i - 1) == TokenType::JOSA_UI && isRo(type(i + 1))) || opensPossessedGroup(i) ||
               (inFieldInitializer(i) && !isMember(i));
    }

    /// 이 함수의 매개변수인가
    bool isParameter(const Function& function, size_t i) const
    {
        return parent_[i] == function.open && isOneOf(type(i + 1), {TokenType::COMMA, TokenType::RPAREN});
    }

    /// i 가 반복 변수나 오류 변수이면 그 본문을 여는 '{', 아니면 NONE
    size_t bodyOfVariable(size_t i) const
    {
        const bool knownPlace =
            isForEachVariable(i) || isErrorVariable(i) || (startsStatement(i) && hasHeaderOnOneLine(i));
        return knownPlace ? bodyAfterVariable(i) : NONE;
    }

    /// 함수에서 처음 나오는 자리가 언제나 실행되는 타입 선언인가: i 는 이 이름이 처음 나오는 토큰
    bool declaresForWholeFunction(const Function& function, size_t i) const
    {
        return parent_[i] == function.body && isTypeWord(type(i - 1)) && startsStatement(i - 1) &&
               !initializerUses(i, tokens_[i].literal);
    }

    /// 이 문서가 이 이름을 정의하는 자리인가
    bool isDefinition(size_t i) const
    {
        const TokenType before = type(i - 1);
        // 머리가 두 줄이거나 "복사본 = 배열" 다음 줄에 있어 범위를 정하지 않은 반복문도 반복 변수를 정의한다
        const bool loop = (isForEachVariable(i) || isErrorVariable(i) || startsStatement(i) || isTypeWord(before)) &&
                          bodyAfterVariable(i) != NONE;
        return type(i + 1) == TokenType::ASSIGN || before == TokenType::HAMSU || before == TokenType::KEULLAESU ||
               (isTypeWord(before) && startsStatement(i - 1)) || loop || isPatternVariable(i) ||
               std::any_of(functions_.begin(), functions_.end(),
                           [&](const Function& function) { return isParameter(function, i); });
    }

    /// i 가 모듈을 가져오는 문장의 '가져오기' 이면 경로의 번호, 아니면 NONE. "저장소.가져오기("키")" 는 메서드다
    size_t importedPath(size_t i) const
    {
        const size_t path = type(i + 1) == TokenType::LPAREN ? i + 2 : i + 1;
        const bool imports = type(i) == TokenType::GAJYEOOGI && type(i - 1) != TokenType::DOT;
        return imports && type(path) == TokenType::STRING ? path : NONE;
    }

    /// begin 부터 end 까지에 가져오기가 있는가. 가져오기는 그 자리의 환경에 있는 같은 이름을 덮어쓴다
    bool importsBetween(size_t begin, size_t end) const
    {
        for (size_t i = begin; i < end; ++i)
        {
            if (importedPath(i) != NONE)
            {
                return true;
            }
        }
        return false;
    }

    /// 괄호의 짝. 괄호가 아니면 NONE
    size_t partner(size_t i) const { return i < partner_.size() ? partner_[i] : NONE; }

private:
    /// "사람의 크기()" 는 함수 크기를 부르고, "사람의 크기로 변환한다" 는 그럴 수도 있다
    bool isPossessiveCall(size_t i) const { return isCalled(i) || isRo(type(i + 1)); }

    /// 바로 뒤의 '(' 가 이 이름을 부르는가. 파서(parseExpression)는 다음 줄의 '(' 를 새 문장으로 읽는다
    bool isCalled(size_t i) const
    {
        return type(i + 1) == TokenType::LPAREN && tokens_[i].location.line >= tokens_[i + 1].location.line;
    }

    /// '의' 뒤에 이어진 여는 괄호 바로 다음인가. "사람의 (크기)" 는 키이고 "사람의 (크기 + 1)" 은 아니지만 나누지 않는다
    bool opensPossessedGroup(size_t i) const
    {
        size_t first = i;
        while (type(first - 1) == TokenType::LPAREN)
        {
            --first;
        }
        return first != i && type(first - 1) == TokenType::JOSA_UI;
    }

    bool inClassBody(size_t i) const { return classBodies_.count(parent_[i]) > 0; }

    /// 클래스 본문 안이지만 메서드의 안은 아닌가
    bool inFieldInitializer(size_t i) const
    {
        for (size_t at = parent_[i]; at != NONE; at = parent_[at])
        {
            if (classBodies_.count(at) > 0)
            {
                return true;
            }
            if (std::any_of(functions_.begin(), functions_.end(),
                            [at](const Function& function) { return at == function.open || at == function.body; }))
            {
                return false;
            }
        }
        return false;
    }

    /// "클래스 이름 {" 이나 "클래스 이름 상속 부모 {" 의 '{'
    size_t classBody(size_t i) const
    {
        if (type(i) != TokenType::KEULLAESU || type(i + 1) != TokenType::IDENTIFIER)
        {
            return NONE;
        }
        const size_t body = type(i + 2) == TokenType::SANGSOK ? i + 4 : i + 2;
        return type(body) == TokenType::LBRACE ? body : NONE;
    }

    /// i 가 "함수 이름(…)", "함수(…)", 클래스 본문의 "생성자(…)" 의 첫 토큰이면 매개변수 목록의 '(', 아니면 NONE
    size_t parametersOfFunction(size_t i) const
    {
        const bool constructor = type(i) == TokenType::SAENGSEONGJA && inClassBody(i);
        // 점이나 '함수' 뒤에 오면 예약어를 이름으로 쓴 것이다 ("물건.생성자()", "함수 생성자() {")
        if ((type(i) != TokenType::HAMSU && !constructor) ||
            isOneOf(type(i - 1), {TokenType::DOT, TokenType::HAMSU}))
        {
            return NONE;
        }
        const size_t open = constructor || type(i + 1) == TokenType::LPAREN ? i + 1 : i + 2;
        return type(open) == TokenType::LPAREN ? open : NONE;
    }

    /// 앞 토큰으로 보아 문장의 첫머리인가
    bool startsStatement(size_t i) const
    {
        return i == 0 || endsExpression(type(i - 1)) ||
               isOneOf(type(i - 1), {TokenType::LBRACE, TokenType::SEMICOLON});
    }

    /// 앞의 식이 끝나고 i 에서 새 문장이 시작하는가
    bool isBoundary(size_t i) const { return endsExpression(type(i - 1)) && opensStatement(type(i)); }

    /// "각각에 대해 이름으로" 의 이름
    bool isForEachVariable(size_t i) const
    {
        return i >= 2 && type(i - 1) == TokenType::E_DAEHAE && type(i - 2) == TokenType::GAKGAK && isRo(type(i + 1));
    }

    /// "} 오류 (e) {" 의 e. '}' 를 보지 않으면 "만약 자신.오류(e) {" 와 헷갈린다
    bool isErrorVariable(size_t i) const
    {
        return i >= 3 && type(i - 1) == TokenType::LPAREN && type(i - 2) == TokenType::ORYU &&
               type(i - 3) == TokenType::RBRACE && type(i + 1) == TokenType::RPAREN;
    }

    /// i 뒤가 반복문의 머리나 오류 절의 모양이면 본문을 여는 '{'. 아니면 NONE
    size_t bodyAfterVariable(size_t i) const
    {
        const size_t header = isForEachVariable(i) ? i + 2 : rangeHeaderEnd(i);
        const size_t body = isErrorVariable(i) ? i + 2 : afterLoopWord(header);
        return type(body) == TokenType::LBRACE ? body : NONE;
    }

    /// "i가 1부터 5까지" 가 한 줄에 있는가. "i가 g" 다음 줄이 "- 1부터 5까지" 이면 파서는 g 를 부르는 문장으로 읽는다
    bool hasHeaderOnOneLine(size_t i) const
    {
        const size_t after = rangeHeaderEnd(i);
        return after != NONE && tokens_[i].location.line == tokens_[after - 1].location.line;
    }

    /// i 뒤가 "가 1부터 5까지" 이면 그다음 토큰. 아니면 NONE
    size_t rangeHeaderEnd(size_t i) const
    {
        if (!isOneOf(type(i + 1), {TokenType::JOSA_I, TokenType::JOSA_GA}))
        {
            return NONE;
        }
        // 시작 값에 조사가 있으면 파서가 반복문으로 묶지 않을 수 있다
        const size_t from = findInHeader(i + 2, {TokenType::BUTEO}, false);
        const size_t to =
            findInHeader(from, {TokenType::KKAJI, TokenType::MIMAN, TokenType::IHA, TokenType::ISANG}, true);
        return to == NONE ? NONE : to + 1;
    }

    /// 반복문의 머리에서 wanted 를 찾는다. 다른 문장으로 넘어가면 NONE
    size_t findInHeader(size_t from, std::initializer_list<TokenType> wanted, bool allowJosa) const
    {
        for (size_t i = from; i < tokens_.size(); ++i)
        {
            if (isOneOf(type(i), wanted))
            {
                return i;
            }
            if (isCloser(type(i)) || type(i) == TokenType::SEMICOLON || isBoundary(i) ||
                (isJosa(type(i)) && !allowJosa))
            {
                return NONE;
            }
            if (partner(i) != NONE)
            {
                i = partner(i);
            }
        }
        return NONE;
    }

    /// 머리 끝의 "반복한다" 나 "반복 하라" 를 건너뛴 다음 토큰
    size_t afterLoopWord(size_t i) const
    {
        if (type(i) == TokenType::BANBOKK && type(i + 1) == TokenType::HARA)
        {
            return i + 2;
        }
        return isOneOf(type(i), {TokenType::BANBOKHANDA, TokenType::BANBOKK}) ? i + 1 : i;
    }

    /// 선언한 토큰 i 의 초깃값에 name 이 나오는가. 초깃값은 다음 줄로 이어질 수 있다
    bool initializerUses(size_t i, const std::string& name) const
    {
        if (type(i + 1) != TokenType::ASSIGN)
        {
            return false;
        }
        for (size_t at = i + 2; at < tokens_.size(); ++at)
        {
            const bool sameLevel = parent_[at] == parent_[i];
            if (at == partner(parent_[i]) || (sameLevel && (type(at) == TokenType::SEMICOLON || isBoundary(at))))
            {
                return false;
            }
            if (isName(tokens_[at], name))
            {
                return true;
            }
        }
        return false;
    }

    /// 패턴 갈래가 값을 묶는 이름인가: "n -> …", "n when … -> …", "[앞, 뒤] -> …"
    bool isPatternVariable(size_t i) const
    {
        size_t first = i;
        size_t last = i;
        while (type(parent_[first]) == TokenType::LBRACKET)
        {
            first = parent_[first];
            last = partner(first);
        }
        const size_t brace = parent_[first];
        return type(brace) == TokenType::LBRACE && type(brace - 1) == TokenType::E_DAEHAE &&
               (first == brace + 1 || endsExpression(type(first - 1))) &&
               isOneOf(type(last + 1), {TokenType::WHEN, TokenType::ARROW});
    }

    bool balanced_ = false;
    std::vector<Token> tokens_;
    std::vector<size_t> parent_;   // 감싼 가장 안쪽 여는 괄호
    std::vector<size_t> partner_;  // 괄호의 짝
    std::set<size_t> classBodies_;
    std::vector<Function> functions_;  // 문서의 순서대로다. 안쪽 함수는 감싼 함수보다 뒤에 온다
};

// ============================================================================
// 묶음
// ============================================================================

/// 어떤 이름이 언제나 그 안에서 정해지는 범위: 함수 전체, 또는 변수 자리와 본문
struct Owner
{
    size_t variable;  // 반복 변수나 오류 변수. 함수이면 NONE
    size_t begin;
    size_t end;

    bool contains(size_t at) const { return at == variable || (begin <= at && at <= end); }
};

/// name 의 범위를 모두 찾는다. uses 는 이 이름의 토큰에서 멤버를 뺀 것이다
std::vector<Owner> findOwners(const TokenTree& tree, const std::vector<size_t>& uses, const std::string& name)
{
    std::vector<Owner> owners;
    for (const auto& function : tree.functions())
    {
        const bool parameter = std::any_of(uses.begin(), uses.end(),
                                           [&](size_t use) { return tree.isParameter(function, use); });
        size_t first = function.body;
        while (first < function.end && !isName(tree.tokens()[first], name))
        {
            ++first;
        }
        if (parameter || (first < function.end && tree.declaresForWholeFunction(function, first)))
        {
            owners.push_back({NONE, function.open, function.end});
        }
    }
    for (const size_t use : uses)
    {
        const size_t body = tree.bodyOfVariable(use);
        if (body != NONE)
        {
            owners.push_back({use, body, tree.partner(body)});
        }
    }
    return owners;
}

/// 커서의 이름과 같은 변수일 수 있는 토큰
struct NameGroup
{
    std::vector<size_t> uses;
    std::optional<Owner> owner;  // 이 이름이 정해지는 범위. 없으면 바깥 환경에서 온 것일 수 있다
};

NameGroup findGroup(const TokenTree& tree, size_t cursor)
{
    const std::string& name = tree.tokens()[cursor].literal;
    std::vector<size_t> uses;
    for (size_t i = 0; i < tree.tokens().size(); ++i)
    {
        if (isName(tree.tokens()[i], name) && !tree.isMember(i))
        {
            uses.push_back(i);
        }
    }

    const std::vector<Owner> owners = findOwners(tree, uses, name);
    // 감싼 범위 가운데 가장 늦게 시작한 것이 가장 안쪽이다
    const auto ownerOf = [&owners](size_t use) {
        const Owner* innermost = nullptr;
        for (const auto& owner : owners)
        {
            if (owner.contains(use) && (!innermost || innermost->begin < owner.begin))
            {
                innermost = &owner;
            }
        }
        return innermost;
    };
    const auto keep = [&uses](const auto& condition) {
        uses.erase(std::remove_if(uses.begin(), uses.end(), [&](size_t use) { return !condition(use); }), uses.end());
    };
    const Owner* const owner = ownerOf(cursor);
    keep([&](size_t use) { return ownerOf(use) == owner; });
    if (owner)
    {
        return {uses, *owner};
    }

    // 함수 밖에 이 이름이 없으면 함수마다 다른 변수다. 커서가 든 함수만 남기고 그 안쪽 함수에서 되풀이한다
    size_t depth = 0;
    const auto functionAround = [&](size_t use) -> const TokenTree::Function* {
        size_t skip = depth;
        for (const auto& function : tree.functions())
        {
            if (function.contains(use) && skip-- == 0)
            {
                return &function;
            }
        }
        return nullptr;
    };
    while (std::all_of(uses.begin(), uses.end(), [&](size_t use) { return functionAround(use) != nullptr; }))
    {
        const auto* const around = functionAround(cursor);
        keep([&](size_t use) { return functionAround(use) == around; });
        ++depth;
    }
    return {uses, std::nullopt};
}

// ============================================================================
// 거부하는 이유
// ============================================================================

/// 문자열 토큰의 ${ 와 } 사이에 name 이 식별자로 나오는가. 파서와 같은 방법으로 식을 잘라 낸다
bool interpolates(const Token& token, const std::string& name)
{
    if (token.type != TokenType::STRING)
    {
        return false;
    }
    const std::string& text = token.literal;
    for (size_t start = text.find("${"); start != std::string::npos; start = text.find("${", start))
    {
        start += 2;
        const size_t end = text.find('}', start);
        const auto inner = readTokens(text.substr(start, end == std::string::npos ? end : end - start));
        if (std::any_of(inner.begin(), inner.end(), [&](const Token& t) { return isName(t, name); }))
        {
            return true;
        }
    }
    return false;
}

/// 문서를 파싱한다. 구문 오류가 있으면 nullptr
std::unique_ptr<ast::Program> parse(const std::string& content)
{
    try
    {
        lexer::Lexer lexer(content);
        parser::Parser parser(lexer);
        auto program = parser.parseProgram();
        return parser.errors().empty() ? std::move(program) : nullptr;
    }
    catch (const std::exception&)
    {
        return nullptr;
    }
}

/// 정의되지 않은 이름 같은 의미 오류의 수. 가져온 모듈의 이름도 세지만 이름을 바꾸기 앞뒤로 같다
size_t countSemanticErrors(ast::Program& program)
{
    semantic::SemanticAnalyzer analyzer;
    analyzer.analyze(&program);
    return analyzer.errors().size();
}

/// 렉서는 CR 하나를 줄 끝으로 세지 않지만 편집기는 센다
bool hasLoneCarriageReturn(const std::string& content)
{
    for (size_t at = content.find('\r'); at != std::string::npos; at = content.find('\r', at + 1))
    {
        if (at + 1 == content.size() || content[at + 1] != '\n')
        {
            return true;
        }
    }
    return false;
}

bool isBuiltin(const std::string& name)
{
    return semantic::SemanticAnalyzer().isBuiltinFunction(name);
}

/// 실행기가 글자로 견주는 이름인가. 매개변수로 정해져도 "문자열로 바꾼다" 의 동사로 읽힌다
bool isComparedByRuntime(const std::string& name)
{
    // 실행기(Evaluator.cpp)가 이름의 글자를 견주는 것과 같은 목록이어야 한다
    static const std::set<std::string> compared = {
        "없음",       "변환한다",   "바꾼다",     "변환하고",         "덧붙인다",          "덧붙이고",
        "걸러낸다",   "걸러내고",   "축약한다",   "축약하고",         "찾다",              "찾고",
        "정렬한다",   "정렬하고",   "역순으로_나열한다", "역순으로_나열하고"};
    return compared.count(name) > 0;
}

/**
 * @brief 문서가 가져온 모듈과 그 모듈이 가져온 모듈의 이름을 모은다
 *
 * 가져오기는 모듈의 최상위 환경을 통째로 복사하므로 함수 밖에 나오는 이름만 모은다.
 */
class ImportedNames
{
public:
    explicit ImportedNames(const ModuleResolver& resolve) : resolve_(resolve) {}

    /// file 의 토큰인 tree 가 가져오는 모듈을 읽는다. 읽지 못한 모듈이 있으면 그 경로를 돌려준다
    std::optional<std::string> add(const TokenTree& tree, const std::string& file)
    {
        for (size_t i = 0; i < tree.tokens().size(); ++i)
        {
            const size_t path = tree.importedPath(i);
            if (path == NONE)
            {
                continue;
            }
            const std::string& modulePath = tree.tokens()[path].literal;
            const std::string moduleFile = resolve_ ? resolve_(modulePath, file) : std::string();
            if (!visited_.insert(moduleFile).second)
            {
                continue;
            }
            std::error_code error;
            std::ifstream input(moduleFile, std::ios::binary);
            const std::string text{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
            const TokenTree module(text);
            if (!std::filesystem::is_regular_file(moduleFile, error) || !input.good() || !parse(text) ||
                !module.isBalanced())
            {
                return modulePath;
            }
            addNames(module);
            if (const auto unreadable = add(module, moduleFile))
            {
                return unreadable;
            }
        }
        return std::nullopt;
    }

    bool contains(const std::string& name) const { return names_.count(name) > 0; }

private:
    void addNames(const TokenTree& module)
    {
        for (size_t i = 0; i < module.tokens().size(); ++i)
        {
            const bool local = std::any_of(module.functions().begin(), module.functions().end(),
                                           [i](const auto& function) { return function.contains(i); });
            if (module.type(i) == TokenType::IDENTIFIER && !local)
            {
                names_.insert(module.tokens()[i].literal);
            }
        }
    }

    const ModuleResolver& resolve_;
    std::set<std::string> visited_;
    std::set<std::string> names_;
};

std::string inQuotes(const std::string& name)
{
    return " ('" + name + "')";
}

std::string inQuotes(const std::string& name, int line)
{
    return " ('" + name + "', " + std::to_string(line) + "줄)";
}

// ============================================================================
// 자리 찾기와 고치기
// ============================================================================

/// 토큰에 적힌 위치에 정말 그 글자가 있는가. 줄 끝의 '까지' 뒤로는 줄 번호가 밀린다
bool isInPlace(const Token& token, const std::vector<std::string>& lines)
{
    const auto& at = token.location;
    return at.line >= 1 && static_cast<size_t>(at.line) <= lines.size() && at.column >= 1 &&
           static_cast<size_t>(at.column) <= lines[static_cast<size_t>(at.line) - 1].size() &&
           lines[static_cast<size_t>(at.line) - 1].compare(static_cast<size_t>(at.column) - 1, token.literal.size(),
                                                           token.literal) == 0;
}

/// 줄 line (0부터) 의 바이트 offset 에 있는 이름이나 예약어. 낱말이 바로 앞에서 끝나도 그 낱말로 본다.
/// 두 낱말의 사이이면 뒤의 낱말이지만, 이름과 조사의 사이("수량|을")이면 이름이다
size_t wordAt(const std::vector<Token>& tokens, const std::vector<std::string>& lines, size_t line, size_t offset)
{
    size_t before = NONE;
    for (size_t i = 0; i < tokens.size(); ++i)
    {
        const Token& token = tokens[i];
        if (!isWord(token) || static_cast<size_t>(token.location.line) != line + 1 || !isInPlace(token, lines))
        {
            continue;
        }
        const size_t begin = static_cast<size_t>(token.location.column) - 1;
        const size_t end = begin + token.literal.size();
        if (begin <= offset && offset < end)
        {
            const bool afterName = before != NONE && tokens[before].type == TokenType::IDENTIFIER;
            return afterName && token.type != TokenType::IDENTIFIER ? before : i;
        }
        if (offset == end)
        {
            before = i;
        }
    }
    return before;
}

/// 토큰의 위치를 1부터 세는 줄과 UTF-16 열로 바꾼다
Location locationOf(const Token& token, const std::vector<std::string>& lines, const std::string& uri)
{
    const auto& at = token.location;
    if (at.line < 1 || static_cast<size_t>(at.line) > lines.size())
    {
        return Location(at.line, at.column, uri);
    }
    return Location(at.line, byteColumnToUtf16(lines[static_cast<size_t>(at.line) - 1], at.column) + 1, uri);
}

/// 편집기가 하는 것처럼 줄과 UTF-16 열로 자리를 찾아 oldName 을 newName 으로 고친 본문
std::string applyEdits(std::vector<std::string> lines, const std::vector<Location>& edits,
                       const std::string& oldName, const std::string& newName)
{
    // 뒤에서부터 고쳐야 같은 줄의 앞쪽 자리가 밀리지 않는다
    for (auto edit = edits.rbegin(); edit != edits.rend(); ++edit)
    {
        if (edit->line < 1 || static_cast<size_t>(edit->line) > lines.size())
        {
            continue;
        }
        std::string& line = lines[static_cast<size_t>(edit->line) - 1];
        const size_t begin = characterToByteOffset(line, edit->column - 1);
        const size_t end = characterToByteOffset(line, edit->column - 1 + utf16Length(oldName));
        line.replace(begin, end - begin, newName);
    }
    std::string text;
    for (const auto& line : lines)
    {
        text += line + "\n";
    }
    return text;
}

/// uses 의 토큰이 newName 으로 바뀐 것 말고는 두 토큰 목록이 같은가
bool sameExceptRenamed(std::vector<Token> before, const std::vector<Token>& after, const std::vector<size_t>& uses,
                       const std::string& newName)
{
    for (const size_t use : uses)
    {
        before[use].literal = newName;
    }
    return std::equal(before.begin(), before.end(), after.begin(), after.end(),
                      [](const Token& a, const Token& b) { return a.type == b.type && a.literal == b.literal; });
}

} // namespace

RenamePlan planRename(const std::string& content, const std::string& uri, int line, int character,
                      const std::string& newName, const ModuleResolver& resolve)
{
    std::string name;
    const auto refuse = [&name](const std::string& problem) { return RenamePlan{name, {}, problem}; };
    const std::string changedMeaning = "바꾼 문서가 다르게 읽힙니다" + inQuotes(newName);

    const auto program = parse(content);
    const TokenTree tree(content);
    if (!program || !tree.isBalanced())
    {
        return refuse("문서에 구문 오류가 있습니다");
    }
    if (hasLoneCarriageReturn(content))
    {
        return refuse("줄 끝이 CR 하나입니다");
    }

    const std::vector<std::string> lines = splitLines(content);
    if (line < 0 || static_cast<size_t>(line) >= lines.size())
    {
        return {};
    }
    const std::string& cursorLine = lines[static_cast<size_t>(line)];
    const size_t offset = characterToByteOffset(cursorLine, character);
    const std::vector<Token>& tokens = tree.tokens();
    const size_t cursor = wordAt(tokens, lines, static_cast<size_t>(line), offset);
    if (cursor == NONE)
    {
        // 토큰의 위치가 밀려 커서의 낱말을 찾지 못한 것이면 고칠 자리도 알 수 없다
        const bool misplaced = std::any_of(tokens.begin(), tokens.end(), [&](const Token& token) {
            return token.type == TokenType::IDENTIFIER && !isInPlace(token, lines);
        });
        return misplaced && !extractWordAtOffset(cursorLine, offset).empty() ? refuse(changedMeaning) : RenamePlan{};
    }

    name = tokens[cursor].literal;
    const bool keyword = tokens[cursor].type != TokenType::IDENTIFIER;
    const bool member = !keyword && tree.isMember(cursor);
    const NameGroup group = keyword || member ? NameGroup{} : findGroup(tree, cursor);
    const bool defined = std::any_of(group.uses.begin(), group.uses.end(),
                                     [&tree](size_t use) { return tree.isDefinition(use); });
    if (!keyword && !member && !defined && isBuiltin(name))
    {
        return {};  // 내장 함수를 부르는 자리다
    }

    const auto newTokens = readTokens(newName);
    if (newTokens.size() != 1 || !isName(newTokens[0], newName))
    {
        return refuse("이름으로 쓸 수 없습니다" + inQuotes(newName));
    }
    if (keyword)
    {
        return refuse("예약어는 바꿀 수 없습니다" + inQuotes(name));
    }
    if (isBuiltin(newName) || isComparedByRuntime(newName))
    {
        return refuse("실행기가 따로 쓰는 이름입니다" + inQuotes(newName));
    }
    if (member)
    {
        return refuse("클래스 멤버는 쓰인 곳을 모두 찾을 수 없습니다" + inQuotes(name));
    }
    for (size_t i = 0; i < tokens.size(); ++i)
    {
        const Token& token = tokens[i];
        if (interpolates(token, name))
        {
            return refuse("문자열 안의 ${...} 에서 쓰이고 있습니다" + inQuotes(name, token.location.line));
        }
        if (isName(token, newName) || interpolates(token, newName))
        {
            return refuse("이미 문서에서 쓰이는 이름입니다" + inQuotes(newName, token.location.line));
        }
        if (isName(token, name) && tree.isUncertain(i))
        {
            return refuse("어느 정의의 것인지 알 수 없는 곳이 있습니다" + inQuotes(name, token.location.line));
        }
    }

    ImportedNames imported(resolve);
    if (const auto unreadable = imported.add(tree, uriToFilePath(uri)))
    {
        return refuse("가져온 모듈을 읽을 수 없습니다" + inQuotes(*unreadable));
    }
    const bool mayBeImported = !group.owner || tree.importsBetween(group.owner->begin, group.owner->end);
    for (const std::string& taken : {newName, name})
    {
        if (imported.contains(taken) && (taken == newName || mayBeImported))
        {
            return refuse("가져온 모듈에 있는 이름입니다" + inQuotes(taken));
        }
    }
    if (isComparedByRuntime(name) || (!group.owner && isBuiltin(name)))
    {
        return refuse("실행기가 따로 쓰는 이름입니다" + inQuotes(name));
    }
    if (!defined)
    {
        return refuse("이 문서에서 정의를 찾을 수 없습니다" + inQuotes(name));
    }

    // 새 이름은 뒤에 붙은 조사와 함께 다른 낱말로 읽힐 수 있고("또" + "는"), 토큰의 위치가 본문과 어긋날 수도
    // 있다. 고친 본문을 다시 읽어, 바꾼 이름 말고는 그대로이고 정의를 잃은 이름이 없는지 확인한다.
    RenamePlan plan{name, {}, {}};
    for (const size_t use : group.uses)
    {
        plan.edits.push_back(locationOf(tokens[use], lines, uri));
    }
    const std::string changed = applyEdits(lines, plan.edits, name, newName);
    // 고친 자리가 틀렸으면 아무 글이나 될 수 있고, 파서는 어떤 글에서는 끝나지 않는다.
    // 토큰이 그대로일 때만 파싱한다. 그러면 파서는 원래 글을 읽을 때와 같은 길로 간다. 파서가 이름의 글자를 보는 곳은
    // 반복 변수의 조사(readTokens 가 같은 방법으로 떼어 견준다)와 "변환한다"·"바꾼다"(위에서 거부했다)뿐이다
    if (!sameExceptRenamed(tokens, readTokens(changed), group.uses, newName))
    {
        return refuse(changedMeaning);
    }
    const auto changedProgram = parse(changed);
    if (!changedProgram || countSemanticErrors(*changedProgram) != countSemanticErrors(*program))
    {
        return refuse(changedMeaning);
    }
    return plan;
}

} // namespace lsp
} // namespace kingsejong
