/**
 * @file RenameStructure.cpp
 * @brief 이름 바꾸기용 토큰 읽기, 토큰 구조 트리, 실행 중 AST 구조 견주기 구현
 */

#include "lsp/RenameStructure.h"
#include "ast/Expression.h"
#include "common/UTF8Utils.h"
#include "lexer/JosaRecognizer.h"
#include "lexer/Lexer.h"
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <utility>

namespace kingsejong {
namespace lsp {

namespace {

using lexer::Token;
using lexer::TokenType;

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

/// Parser::isNameToken 과 같은 기준 (식별자·키워드·조사·'_')
bool isNameToken(const Token& token)
{
    if (token.type == TokenType::IDENTIFIER)
    {
        return true;
    }
    switch (token.type)
    {
        case TokenType::STRING:
        case TokenType::INTEGER:
        case TokenType::FLOAT:
        case TokenType::ILLEGAL:
        case TokenType::EOF_TOKEN:
            return false;
        default:
            break;
    }
    if (token.literal.empty())
    {
        return false;
    }
    const auto first = static_cast<unsigned char>(token.literal[0]);
    const bool hangul = (first & 0xF0) == 0xE0;
    return hangul || std::isalpha(first) || first == '_';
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
                          TokenType::RBRACE, TokenType::JEONGSU, TokenType::SILSU, TokenType::MUNJAYEOL,
                          TokenType::BAEYEOL, TokenType::MUNJA, TokenType::JASIN, TokenType::SANGWI});
}

/// 새 문장을 여는 토큰인가. 앞의 식을 이어 갈 수도 있는 괄호와 '-' 는 넣지 않는다
bool opensStatement(TokenType type)
{
    return isTypeWord(type) ||
           isOneOf(type, {TokenType::IDENTIFIER, TokenType::INTEGER, TokenType::FLOAT, TokenType::STRING,
                          TokenType::CHAM, TokenType::GEOJIT, TokenType::NOT, TokenType::BIT_NOT,
                          TokenType::MUNJA, TokenType::HAMSU, TokenType::BIDONGGI, TokenType::DAEGI,
                          TokenType::JASIN, TokenType::SANGWI, TokenType::KEULLAESU, TokenType::GAJYEOOGI,
                          TokenType::MANYAK, TokenType::BANBOKK, TokenType::DONGAN, TokenType::JUNGDAN,
                          TokenType::GYESOK, TokenType::BANHWAN, TokenType::SIDO, TokenType::DEONJIDA,
                          TokenType::MAJIMAK});
}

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

struct LocKey
{
    int line;
    int column;

    bool operator==(const LocKey& other) const { return line == other.line && column == other.column; }
};

struct LocKeyHash
{
    size_t operator()(const LocKey& key) const noexcept
    {
        const uint64_t hi = static_cast<uint64_t>(static_cast<uint32_t>(key.line));
        const uint64_t lo = static_cast<uint64_t>(static_cast<uint32_t>(key.column));
        return std::hash<uint64_t>{}((hi << 32) | lo);
    }
};

struct PairHash
{
    size_t operator()(const std::pair<size_t, size_t>& p) const noexcept
    {
        const size_t h1 = std::hash<size_t>{}(p.first);
        const size_t h2 = std::hash<size_t>{}(p.second);
        return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL + (h1 << 6) + (h1 >> 2));
    }
};

/// 초깃값 AST 안에 주어진 이름의 변수·선언·식별자가 나타나는지 확인한다
bool astUsesName(const ast::Node* node, const std::string& name)
{
    if (!node)
    {
        return false;
    }
    switch (node->type())
    {
        case ast::NodeType::PROGRAM:
        {
            const auto* prog = static_cast<const ast::Program*>(node);
            return std::any_of(prog->statements().begin(), prog->statements().end(),
                               [&](const auto& s) { return astUsesName(s.get(), name); });
        }
        case ast::NodeType::EXPRESSION_STATEMENT:
            return astUsesName(static_cast<const ast::ExpressionStatement*>(node)->expression(), name);
        case ast::NodeType::VAR_DECLARATION:
        {
            const auto* vd = static_cast<const ast::VarDeclaration*>(node);
            return vd->varName() == name || astUsesName(vd->initializer(), name);
        }
        case ast::NodeType::ASSIGNMENT_STATEMENT:
        {
            const auto* as = static_cast<const ast::AssignmentStatement*>(node);
            return as->varName() == name || astUsesName(as->value(), name);
        }
        case ast::NodeType::RETURN_STATEMENT:
            return astUsesName(static_cast<const ast::ReturnStatement*>(node)->returnValue(), name);
        case ast::NodeType::BREAK_STATEMENT:
        case ast::NodeType::CONTINUE_STATEMENT:
        case ast::NodeType::IMPORT_STATEMENT:
        case ast::NodeType::INTEGER_LITERAL:
        case ast::NodeType::FLOAT_LITERAL:
        case ast::NodeType::STRING_LITERAL:
        case ast::NodeType::BOOLEAN_LITERAL:
        case ast::NodeType::WILDCARD_PATTERN:
        case ast::NodeType::THIS_EXPRESSION:
            return false;
        case ast::NodeType::IF_STATEMENT:
        {
            const auto* s = static_cast<const ast::IfStatement*>(node);
            return astUsesName(s->condition(), name) || astUsesName(s->thenBranch(), name) ||
                   astUsesName(s->elseBranch(), name);
        }
        case ast::NodeType::WHILE_STATEMENT:
        {
            const auto* s = static_cast<const ast::WhileStatement*>(node);
            return astUsesName(s->condition(), name) || astUsesName(s->body(), name);
        }
        case ast::NodeType::FOR_STATEMENT:
        {
            const auto* s = static_cast<const ast::ForStatement*>(node);
            return s->iterator() == name || astUsesName(s->range(), name) || astUsesName(s->body(), name);
        }
        case ast::NodeType::REPEAT_STATEMENT:
        {
            const auto* s = static_cast<const ast::RepeatStatement*>(node);
            return astUsesName(s->count(), name) || astUsesName(s->body(), name);
        }
        case ast::NodeType::RANGE_FOR_STATEMENT:
        {
            const auto* s = static_cast<const ast::RangeForStatement*>(node);
            return s->varName() == name || astUsesName(s->start(), name) || astUsesName(s->end(), name) ||
                   astUsesName(s->body(), name);
        }
        case ast::NodeType::FOR_EACH_STATEMENT:
        {
            const auto* s = static_cast<const ast::ForEachStatement*>(node);
            return s->varName() == name || astUsesName(s->collection(), name) || astUsesName(s->body(), name);
        }
        case ast::NodeType::BLOCK_STATEMENT:
        {
            const auto* b = static_cast<const ast::BlockStatement*>(node);
            return std::any_of(b->statements().begin(), b->statements().end(),
                               [&](const auto& s) { return astUsesName(s.get(), name); });
        }
        case ast::NodeType::TRY_STATEMENT:
        {
            const auto* t = static_cast<const ast::TryStatement*>(node);
            if (astUsesName(t->tryBlock(), name) || astUsesName(t->finallyBlock(), name))
            {
                return true;
            }
            for (const auto& c : t->catchClauses())
            {
                if (c && (c->errorVarName() == name || astUsesName(c->body(), name)))
                {
                    return true;
                }
            }
            return false;
        }
        case ast::NodeType::THROW_STATEMENT:
            return astUsesName(static_cast<const ast::ThrowStatement*>(node)->value(), name);
        case ast::NodeType::IDENTIFIER:
            return static_cast<const ast::Identifier*>(node)->name() == name;
        case ast::NodeType::INTERPOLATED_STRING:
        {
            const auto* s = static_cast<const ast::InterpolatedString*>(node);
            return std::any_of(s->expressions().begin(), s->expressions().end(),
                               [&](const auto& e) { return astUsesName(e.get(), name); });
        }
        case ast::NodeType::BINARY_EXPRESSION:
        {
            const auto* b = static_cast<const ast::BinaryExpression*>(node);
            return astUsesName(b->left(), name) || astUsesName(b->right(), name);
        }
        case ast::NodeType::UNARY_EXPRESSION:
            return astUsesName(static_cast<const ast::UnaryExpression*>(node)->operand(), name);
        case ast::NodeType::ASSIGNMENT_EXPRESSION:
            return true;  // 파서가 생성하지 않는 노드: 안전하게 사용된 것으로 본다
        case ast::NodeType::JOSA_EXPRESSION:
        {
            const auto* j = static_cast<const ast::JosaExpression*>(node);
            if (astUsesName(j->object(), name))
            {
                return true;
            }
            if (j->josaType() == lexer::JosaRecognizer::JosaType::UI &&
                ast::node_cast<ast::Identifier>(j->method()) != nullptr)
            {
                return false;
            }
            return astUsesName(j->method(), name);
        }
        case ast::NodeType::RANGE_EXPRESSION:
        {
            const auto* r = static_cast<const ast::RangeExpression*>(node);
            return astUsesName(r->start(), name) || astUsesName(r->end(), name) || astUsesName(r->step(), name);
        }
        case ast::NodeType::FUNCTION_LITERAL:
        {
            const auto* f = static_cast<const ast::FunctionLiteral*>(node);
            return std::find(f->parameters().begin(), f->parameters().end(), name) != f->parameters().end() ||
                   astUsesName(f->body(), name);
        }
        case ast::NodeType::ASYNC_FUNCTION_LITERAL:
        {
            const auto* f = static_cast<const ast::AsyncFunctionLiteral*>(node);
            return std::find(f->parameters().begin(), f->parameters().end(), name) != f->parameters().end() ||
                   astUsesName(f->body(), name);
        }
        case ast::NodeType::CALL_EXPRESSION:
        {
            const auto* c = static_cast<const ast::CallExpression*>(node);
            return astUsesName(c->function(), name) ||
                   std::any_of(c->arguments().begin(), c->arguments().end(),
                               [&](const auto& a) { return astUsesName(a.get(), name); });
        }
        case ast::NodeType::AWAIT_EXPRESSION:
            return astUsesName(static_cast<const ast::AwaitExpression*>(node)->argument(), name);
        case ast::NodeType::ARRAY_LITERAL:
        {
            const auto* a = static_cast<const ast::ArrayLiteral*>(node);
            return std::any_of(a->elements().begin(), a->elements().end(),
                               [&](const auto& e) { return astUsesName(e.get(), name); });
        }
        case ast::NodeType::INDEX_EXPRESSION:
        {
            const auto* idx = static_cast<const ast::IndexExpression*>(node);
            return astUsesName(idx->array(), name) || astUsesName(idx->index(), name);
        }
        case ast::NodeType::DICTIONARY_LITERAL:
        {
            const auto* d = static_cast<const ast::DictionaryLiteral*>(node);
            for (const auto& [k, v] : d->pairs())
            {
                if (astUsesName(k.get(), name) || astUsesName(v.get(), name))
                {
                    return true;
                }
            }
            return false;
        }
        case ast::NodeType::MATCH_EXPRESSION:
        {
            const auto* m = static_cast<const ast::MatchExpression*>(node);
            if (astUsesName(m->value(), name))
            {
                return true;
            }
            for (const auto& c : m->cases())
            {
                if (astUsesName(c.pattern(), name) || astUsesName(c.guard(), name) || astUsesName(c.body(), name))
                {
                    return true;
                }
            }
            return false;
        }
        case ast::NodeType::LITERAL_PATTERN:
            return astUsesName(static_cast<const ast::LiteralPattern*>(node)->value(), name);
        case ast::NodeType::BINDING_PATTERN:
            return static_cast<const ast::BindingPattern*>(node)->name() == name;
        case ast::NodeType::ARRAY_PATTERN:
        {
            const auto* ap = static_cast<const ast::ArrayPattern*>(node);
            if (!ap->rest().empty() && ap->rest() == name)
            {
                return true;
            }
            return std::any_of(ap->elements().begin(), ap->elements().end(),
                               [&](const auto& e) { return astUsesName(e.get(), name); });
        }
        case ast::NodeType::CLASS_STATEMENT:
        {
            const auto* cls = static_cast<const ast::ClassStatement*>(node);
            if (cls->className() == name || cls->superClass() == name)
            {
                return true;
            }
            for (const auto& f : cls->fields())
            {
                if (astUsesName(f.get(), name))
                {
                    return true;
                }
            }
            if (astUsesName(cls->constructor(), name))
            {
                return true;
            }
            for (const auto& m : cls->methods())
            {
                if (astUsesName(m.get(), name))
                {
                    return true;
                }
            }
            return false;
        }
        case ast::NodeType::FIELD_DECLARATION:
            return astUsesName(static_cast<const ast::FieldDeclaration*>(node)->initializer(), name);
        case ast::NodeType::METHOD_DECLARATION:
        {
            const auto* m = static_cast<const ast::MethodDeclaration*>(node);
            const bool inParams = std::any_of(m->parameters().begin(), m->parameters().end(),
                                              [&](const ast::Parameter& p) { return p.name == name; });
            return inParams || astUsesName(m->body(), name);
        }
        case ast::NodeType::CONSTRUCTOR_DECLARATION:
        {
            const auto* c = static_cast<const ast::ConstructorDeclaration*>(node);
            const bool inParams = std::any_of(c->parameters().begin(), c->parameters().end(),
                                              [&](const ast::Parameter& p) { return p.name == name; });
            return inParams || astUsesName(c->body(), name);
        }
        case ast::NodeType::MEMBER_ACCESS_EXPRESSION:
            return astUsesName(static_cast<const ast::MemberAccessExpression*>(node)->object(), name);
        case ast::NodeType::NEW_EXPRESSION:
            return true;  // 파서가 생성하지 않는 노드
    }
    return true;
}

class AstStructureVerifier
{
public:
    explicit AstStructureVerifier(const TokenTree& tree) : tree_(tree)
    {
        const auto& tokens = tree_.tokens();
        at_.reserve(tokens.size());
        for (size_t i = 0; i < tokens.size(); ++i)
        {
            const LocKey key{tokens[i].location.line, tokens[i].location.column};
            if (!at_.emplace(key, i).second)
            {
                mismatch_ = "중복된 토큰 위치가 있습니다";
                return;
            }
        }
    }

    std::string verify(const ast::Program& program)
    {
        if (!tree_.isBalanced())
        {
            return "괄호나 함수 본문의 짝이 맞지 않습니다";
        }
        if (!mismatch_.empty())
        {
            return mismatch_;
        }

        visitNode(&program);
        if (!mismatch_.empty())
        {
            return mismatch_;
        }

        // 조건 1: 함수 본문 집합 일치(양쪽 같음 + 중복 없음 + 매개변수 목록 일치)
        std::unordered_set<size_t> seenTreeFuncs;
        seenTreeFuncs.reserve(tree_.functions().size());
        for (const auto& f : tree_.functions())
        {
            if (!seenTreeFuncs.insert(f.body).second)
            {
                return "토큰 트리에 중복된 함수 본문이 있습니다";
            }
            const auto it = astFunctions_.find(f.body);
            if (it == astFunctions_.end())
            {
                return "토큰 트리가 비함수 블록을 함수 본문으로 판정했습니다";
            }
            std::vector<std::string> treeParams;
            const size_t close = tree_.partner(f.open);
            for (size_t i = f.open + 1; i < close; ++i)
            {
                if (tree_.isParameter(f, i))
                {
                    treeParams.push_back(tree_.tokens()[i].literal);
                }
            }
            if (treeParams != it->second)
            {
                return "함수의 매개변수 목록이 AST 와 다릅니다";
            }
        }
        if (seenTreeFuncs.size() != astFunctions_.size())
        {
            return "토큰 트리가 AST 의 함수 본문을 놓쳤습니다";
        }

        // 조건 2: 클래스 본문 집합 일치(양쪽 같음)
        if (astClassBodies_ != tree_.classBodies())
        {
            return "클래스 본문 집합이 AST 와 다릅니다";
        }

        // 조건 3: 반복·오류 변수와 본문 (토큰 ⊆ AST)
        const auto& tokens = tree_.tokens();
        for (size_t i = 0; i < tokens.size(); ++i)
        {
            if (tokens[i].type == TokenType::IDENTIFIER && !tree_.isMember(i))
            {
                const size_t body = tree_.bodyOfVariable(i);
                if (body != NO_TOKEN && astLoopCatchVars_.count({i, body}) == 0)
                {
                    return "토큰 트리가 비반복·비오류 변수를 반복·오류 변수로 판정했습니다";
                }
            }
        }

        // 조건 4(식별자 멤버·키 판정 일치)와 조건 6(괄호 중첩 일치)
        for (const auto& check : identChecks_)
        {
            if (!tree_.isUncertain(check.tokenIdx) && tree_.isMember(check.tokenIdx) != check.astIsMember)
            {
                return "식별자의 멤버·키 판정이 AST 와 다릅니다";
            }
            size_t expectedNode = check.scopeNode;
            for (size_t at = tree_.parent(check.tokenIdx); at != NO_TOKEN; at = tree_.parent(at))
            {
                if (astScopeBodies_.count(at) > 0)
                {
                    if (expectedNode == NO_TOKEN || scopeNodes_[expectedNode].bodyIdx != at)
                    {
                        return "식별자의 스코프 중첩이 AST 와 다릅니다";
                    }
                    expectedNode = scopeNodes_[expectedNode].parentNode;
                }
            }
            if (expectedNode != NO_TOKEN)
            {
                return "식별자의 스코프 중첩 깊이가 AST 와 다릅니다";
            }
        }

        // 조건 5: 함수 전체 선언 (토큰 ⊆ AST, 함수 안 첫 출현)
        for (const auto& f : tree_.functions())
        {
            std::unordered_set<std::string> seenNames;
            for (size_t i = f.body + 1; i < f.end; ++i)
            {
                if (tokens[i].type != TokenType::IDENTIFIER)
                {
                    continue;
                }
                if (!seenNames.insert(tokens[i].literal).second)
                {
                    continue;
                }
                if (!tree_.isMember(i) && tree_.declaresForWholeFunction(f, i))
                {
                    if (astSafeWholeFunctionDecls_.count({f.body, i}) == 0)
                    {
                        return "함수 전체 선언 판정이 AST 와 다릅니다";
                    }
                }
            }
        }

        return {};
    }

private:
    struct ScopeNode
    {
        size_t bodyIdx;
        size_t parentNode;
    };

    struct IdentCheck
    {
        size_t tokenIdx;
        bool astIsMember;
        size_t scopeNode;
    };

    void fail(const std::string& reason)
    {
        if (mismatch_.empty())
        {
            mismatch_ = reason;
        }
    }

    size_t findTokenAt(const ast::SourceLocation& loc) const
    {
        const auto it = at_.find({loc.line, loc.column});
        return it != at_.end() ? it->second : NO_TOKEN;
    }

    size_t requireScopeBrace(const ast::BlockStatement* body, const char* what)
    {
        if (!body)
        {
            fail(std::string(what) + " 본문이 비어 있습니다");
            return NO_TOKEN;
        }
        const size_t bodyIdx = findTokenAt(body->location());
        if (bodyIdx == NO_TOKEN || tree_.type(bodyIdx) != TokenType::LBRACE)
        {
            fail(std::string(what) + " 본문의 '{' 위치를 찾을 수 없습니다");
            return NO_TOKEN;
        }
        return bodyIdx;
    }

    void recordIdent(size_t idx, const std::string& expectedLiteral, bool astIsMember, bool requireIdentifierOnly)
    {
        if (idx == NO_TOKEN || idx >= tree_.tokens().size())
        {
            fail("식별자 토큰 위치를 찾을 수 없습니다");
            return;
        }
        const Token& tok = tree_.tokens()[idx];
        const bool kindOk = requireIdentifierOnly ? (tok.type == TokenType::IDENTIFIER) : isNameToken(tok);
        if (!kindOk || tok.literal != expectedLiteral)
        {
            fail("식별자 토큰의 종류나 글자가 AST 와 다릅니다");
            return;
        }
        identChecks_.push_back({idx, astIsMember, currentScope_});
    }

    void visitScopeBody(const ast::BlockStatement* body, size_t bodyIdx, bool isFunctionBody)
    {
        astScopeBodies_.insert(bodyIdx);
        const size_t prevScope = currentScope_;
        scopeNodes_.push_back({bodyIdx, prevScope});
        currentScope_ = scopeNodes_.size() - 1;

        for (const auto& stmt : body->statements())
        {
            if (!mismatch_.empty())
            {
                break;
            }
            if (isFunctionBody && stmt && stmt->type() == ast::NodeType::VAR_DECLARATION)
            {
                const auto* vd = static_cast<const ast::VarDeclaration*>(stmt.get());
                const size_t typeIdx = findTokenAt(vd->location());
                if (typeIdx != NO_TOKEN && isTypeWord(tree_.type(typeIdx)) && typeIdx + 1 < tree_.tokens().size() &&
                    !astUsesName(vd->initializer(), vd->varName()))
                {
                    astSafeWholeFunctionDecls_.insert({bodyIdx, typeIdx + 1});
                }
            }
            visitNode(stmt.get());
        }

        currentScope_ = prevScope;
    }

    void registerFunction(const ast::Statement* bodyStmt, std::vector<std::string> params, const char* what)
    {
        const auto* body = ast::node_cast<ast::BlockStatement>(bodyStmt);
        const size_t bodyIdx = requireScopeBrace(body, what);
        if (!mismatch_.empty())
        {
            return;
        }
        if (!astFunctions_.emplace(bodyIdx, std::move(params)).second)
        {
            fail("AST 에 중복된 함수 본문이 있습니다");
            return;
        }
        visitScopeBody(body, bodyIdx, true);
    }

    void visitNode(const ast::Node* node)
    {
        if (!node || !mismatch_.empty())
        {
            return;
        }
        switch (node->type())
        {
            case ast::NodeType::PROGRAM:
            {
                const auto* prog = static_cast<const ast::Program*>(node);
                for (const auto& stmt : prog->statements())
                {
                    visitNode(stmt.get());
                }
                return;
            }
            case ast::NodeType::EXPRESSION_STATEMENT:
                visitNode(static_cast<const ast::ExpressionStatement*>(node)->expression());
                return;
            case ast::NodeType::VAR_DECLARATION:
            {
                const auto* vd = static_cast<const ast::VarDeclaration*>(node);
                const size_t typeIdx = findTokenAt(vd->location());
                if (typeIdx == NO_TOKEN || !isTypeWord(tree_.type(typeIdx)))
                {
                    fail("변수 선언의 타입 토큰 위치를 찾을 수 없습니다");
                    return;
                }
                const size_t nameIdx = typeIdx + 1;
                if (nameIdx >= tree_.tokens().size() ||
                    (tree_.type(nameIdx) != TokenType::IDENTIFIER && !isTypeWord(tree_.type(nameIdx))) ||
                    tree_.tokens()[nameIdx].literal != vd->varName())
                {
                    fail("변수 선언의 이름 토큰이 AST 와 다릅니다");
                    return;
                }
                identChecks_.push_back({nameIdx, false, currentScope_});
                visitNode(vd->initializer());
                return;
            }
            case ast::NodeType::ASSIGNMENT_STATEMENT:
            {
                const auto* as = static_cast<const ast::AssignmentStatement*>(node);
                const size_t startIdx = findTokenAt(as->location());
                if (startIdx == NO_TOKEN)
                {
                    fail("대입 문장의 시작 토큰을 찾을 수 없습니다");
                    return;
                }
                if (as->declarationForm())
                {
                    size_t nameIdx = NO_TOKEN;
                    if (tree_.type(startIdx) == TokenType::BIDONGGI)
                    {
                        if (tree_.type(startIdx + 1) != TokenType::HAMSU)
                        {
                            fail("비동기 함수 선언의 '함수' 토큰을 찾을 수 없습니다");
                            return;
                        }
                        nameIdx = startIdx + 2;
                    }
                    else if (tree_.type(startIdx) == TokenType::HAMSU)
                    {
                        nameIdx = startIdx + 1;
                    }
                    else
                    {
                        fail("함수 선언의 시작 토큰이 올바르지 않습니다");
                        return;
                    }
                    recordIdent(nameIdx, as->varName(), false, true);
                }
                else
                {
                    recordIdent(startIdx, as->varName(), false, false);
                }
                visitNode(as->value());
                return;
            }
            case ast::NodeType::RETURN_STATEMENT:
                visitNode(static_cast<const ast::ReturnStatement*>(node)->returnValue());
                return;
            case ast::NodeType::BREAK_STATEMENT:
            case ast::NodeType::CONTINUE_STATEMENT:
            case ast::NodeType::IMPORT_STATEMENT:
            case ast::NodeType::INTEGER_LITERAL:
            case ast::NodeType::FLOAT_LITERAL:
            case ast::NodeType::STRING_LITERAL:
            case ast::NodeType::INTERPOLATED_STRING:  // 안쪽 식은 미니 렉서 위치(1:1)이므로 내려가지 않는다
            case ast::NodeType::BOOLEAN_LITERAL:
            case ast::NodeType::WILDCARD_PATTERN:
            case ast::NodeType::THIS_EXPRESSION:
                return;
            case ast::NodeType::IF_STATEMENT:
            {
                const auto* s = static_cast<const ast::IfStatement*>(node);
                visitNode(s->condition());
                visitNode(s->thenBranch());
                visitNode(s->elseBranch());
                return;
            }
            case ast::NodeType::WHILE_STATEMENT:
            {
                const auto* s = static_cast<const ast::WhileStatement*>(node);
                visitNode(s->condition());
                visitNode(s->body());
                return;
            }
            case ast::NodeType::FOR_STATEMENT:
                fail("지원하지 않는 FOR_STATEMENT AST 노드입니다");
                return;
            case ast::NodeType::REPEAT_STATEMENT:
            {
                const auto* s = static_cast<const ast::RepeatStatement*>(node);
                visitNode(s->count());
                visitNode(s->body());
                return;
            }
            case ast::NodeType::RANGE_FOR_STATEMENT:
            {
                const auto* s = static_cast<const ast::RangeForStatement*>(node);
                size_t varIdx = findTokenAt(s->location());
                if (varIdx == NO_TOKEN)
                {
                    fail("범위 반복문의 시작 토큰을 찾을 수 없습니다");
                    return;
                }
                while (varIdx < tree_.tokens().size() && tree_.type(varIdx) == TokenType::LPAREN)
                {
                    ++varIdx;
                }
                recordIdent(varIdx, s->varName(), false, false);
                const size_t bodyIdx = requireScopeBrace(s->body(), "범위 반복문");
                if (!mismatch_.empty())
                {
                    return;
                }
                astLoopCatchVars_.insert({varIdx, bodyIdx});
                visitNode(s->start());
                visitNode(s->end());
                visitScopeBody(s->body(), bodyIdx, false);
                return;
            }
            case ast::NodeType::FOR_EACH_STATEMENT:
            {
                const auto* s = static_cast<const ast::ForEachStatement*>(node);
                const size_t bodyIdx = requireScopeBrace(s->body(), "요소 반복문");
                if (!mismatch_.empty())
                {
                    return;
                }
                size_t cursor = bodyIdx;
                if (cursor >= 1 && tree_.type(cursor - 1) == TokenType::BANBOKHANDA)
                {
                    cursor -= 1;
                }
                else if (cursor >= 2 && tree_.type(cursor - 1) == TokenType::HARA &&
                         tree_.type(cursor - 2) == TokenType::BANBOKK)
                {
                    cursor -= 2;
                }
                else if (cursor >= 1 && tree_.type(cursor - 1) == TokenType::BANBOKK)
                {
                    cursor -= 1;
                }
                if (cursor < 2 || !isRo(tree_.type(cursor - 1)))
                {
                    fail("요소 반복문의 조사 위치를 찾을 수 없습니다");
                    return;
                }
                const size_t varIdx = cursor - 2;
                recordIdent(varIdx, s->varName(), false, false);
                if (!mismatch_.empty())
                {
                    return;
                }
                astLoopCatchVars_.insert({varIdx, bodyIdx});
                visitNode(s->collection());
                visitScopeBody(s->body(), bodyIdx, false);
                return;
            }
            case ast::NodeType::BLOCK_STATEMENT:
            {
                const auto* b = static_cast<const ast::BlockStatement*>(node);
                for (const auto& stmt : b->statements())
                {
                    visitNode(stmt.get());
                }
                return;
            }
            case ast::NodeType::TRY_STATEMENT:
            {
                const auto* t = static_cast<const ast::TryStatement*>(node);
                visitNode(t->tryBlock());
                for (const auto& c : t->catchClauses())
                {
                    if (!c)
                    {
                        fail("오류 절이 비어 있습니다");
                        return;
                    }
                    const size_t bodyIdx = requireScopeBrace(c->body(), "오류 절");
                    if (!mismatch_.empty())
                    {
                        return;
                    }
                    if (bodyIdx < 3 || tree_.type(bodyIdx - 1) != TokenType::RPAREN ||
                        tree_.type(bodyIdx - 3) != TokenType::LPAREN)
                    {
                        fail("오류 변수의 괄호 위치를 찾을 수 없습니다");
                        return;
                    }
                    const size_t varIdx = bodyIdx - 2;
                    recordIdent(varIdx, c->errorVarName(), false, true);
                    if (!mismatch_.empty())
                    {
                        return;
                    }
                    astLoopCatchVars_.insert({varIdx, bodyIdx});
                    visitScopeBody(c->body(), bodyIdx, false);
                }
                visitNode(t->finallyBlock());
                return;
            }
            case ast::NodeType::THROW_STATEMENT:
                visitNode(static_cast<const ast::ThrowStatement*>(node)->value());
                return;
            case ast::NodeType::IDENTIFIER:
            {
                const auto* id = static_cast<const ast::Identifier*>(node);
                recordIdent(findTokenAt(id->location()), id->name(), false, false);
                return;
            }
            case ast::NodeType::BINARY_EXPRESSION:
            {
                const auto* b = static_cast<const ast::BinaryExpression*>(node);
                visitNode(b->left());
                visitNode(b->right());
                return;
            }
            case ast::NodeType::UNARY_EXPRESSION:
                visitNode(static_cast<const ast::UnaryExpression*>(node)->operand());
                return;
            case ast::NodeType::ASSIGNMENT_EXPRESSION:
                fail("지원하지 않는 ASSIGNMENT_EXPRESSION AST 노드입니다");
                return;
            case ast::NodeType::JOSA_EXPRESSION:
            {
                const auto* j = static_cast<const ast::JosaExpression*>(node);
                visitNode(j->object());
                if (j->josaType() == lexer::JosaRecognizer::JosaType::UI)
                {
                    if (const auto* keyIdent = ast::node_cast<ast::Identifier>(j->method()))
                    {
                        recordIdent(findTokenAt(keyIdent->location()), keyIdent->name(), true, false);
                        return;
                    }
                }
                visitNode(j->method());
                return;
            }
            case ast::NodeType::RANGE_EXPRESSION:
            {
                const auto* r = static_cast<const ast::RangeExpression*>(node);
                visitNode(r->start());
                visitNode(r->end());
                visitNode(r->step());
                return;
            }
            case ast::NodeType::FUNCTION_LITERAL:
            {
                const auto* f = static_cast<const ast::FunctionLiteral*>(node);
                registerFunction(f->body(), f->parameters(), "함수");
                return;
            }
            case ast::NodeType::ASYNC_FUNCTION_LITERAL:
            {
                const auto* f = static_cast<const ast::AsyncFunctionLiteral*>(node);
                registerFunction(f->body(), f->parameters(), "비동기 함수");
                return;
            }
            case ast::NodeType::CALL_EXPRESSION:
            {
                const auto* c = static_cast<const ast::CallExpression*>(node);
                visitNode(c->function());
                for (const auto& arg : c->arguments())
                {
                    visitNode(arg.get());
                }
                return;
            }
            case ast::NodeType::AWAIT_EXPRESSION:
                visitNode(static_cast<const ast::AwaitExpression*>(node)->argument());
                return;
            case ast::NodeType::ARRAY_LITERAL:
            {
                const auto* a = static_cast<const ast::ArrayLiteral*>(node);
                for (const auto& elem : a->elements())
                {
                    visitNode(elem.get());
                }
                return;
            }
            case ast::NodeType::INDEX_EXPRESSION:
            {
                const auto* idx = static_cast<const ast::IndexExpression*>(node);
                visitNode(idx->array());
                visitNode(idx->index());
                return;
            }
            case ast::NodeType::DICTIONARY_LITERAL:
            {
                const auto* d = static_cast<const ast::DictionaryLiteral*>(node);
                for (const auto& [k, v] : d->pairs())
                {
                    visitNode(k.get());
                    visitNode(v.get());
                }
                return;
            }
            case ast::NodeType::MATCH_EXPRESSION:
            {
                const auto* m = static_cast<const ast::MatchExpression*>(node);
                visitNode(m->value());
                for (const auto& c : m->cases())
                {
                    visitNode(c.pattern());
                    visitNode(c.guard());
                    visitNode(c.body());
                }
                return;
            }
            case ast::NodeType::LITERAL_PATTERN:
                visitNode(static_cast<const ast::LiteralPattern*>(node)->value());
                return;
            case ast::NodeType::BINDING_PATTERN:
            {
                const auto* bp = static_cast<const ast::BindingPattern*>(node);
                recordIdent(findTokenAt(bp->location()), bp->name(), false, true);
                return;
            }
            case ast::NodeType::ARRAY_PATTERN:
            {
                const auto* ap = static_cast<const ast::ArrayPattern*>(node);
                if (!ap->rest().empty())
                {
                    fail("나머지 바인딩이 있는 배열 패턴은 지원하지 않습니다");
                    return;
                }
                for (const auto& elem : ap->elements())
                {
                    visitNode(elem.get());
                }
                return;
            }
            case ast::NodeType::CLASS_STATEMENT:
            {
                const auto* cls = static_cast<const ast::ClassStatement*>(node);
                const size_t kwIdx = findTokenAt(cls->location());
                if (kwIdx == NO_TOKEN || tree_.type(kwIdx) != TokenType::KEULLAESU)
                {
                    fail("클래스 선언의 '클래스' 토큰을 찾을 수 없습니다");
                    return;
                }
                recordIdent(kwIdx + 1, cls->className(), false, true);
                size_t bodyIdx = kwIdx + 2;
                if (!cls->superClass().empty())
                {
                    if (tree_.type(kwIdx + 2) != TokenType::SANGSOK)
                    {
                        fail("클래스 상속의 '상속' 토큰을 찾을 수 없습니다");
                        return;
                    }
                    recordIdent(kwIdx + 3, cls->superClass(), false, true);
                    bodyIdx = kwIdx + 4;
                }
                if (tree_.type(bodyIdx) != TokenType::LBRACE)
                {
                    fail("클래스 본문의 '{' 위치를 찾을 수 없습니다");
                    return;
                }
                if (!astClassBodies_.insert(bodyIdx).second)
                {
                    fail("AST 에 중복된 클래스 본문이 있습니다");
                    return;
                }
                for (const auto& f : cls->fields())
                {
                    visitNode(f.get());
                }
                visitNode(cls->constructor());
                for (const auto& m : cls->methods())
                {
                    visitNode(m.get());
                }
                return;
            }
            case ast::NodeType::FIELD_DECLARATION:
            {
                const auto* f = static_cast<const ast::FieldDeclaration*>(node);
                const size_t typeIdx = findTokenAt(f->location());
                if (typeIdx == NO_TOKEN || !isTypeWord(tree_.type(typeIdx)))
                {
                    fail("필드 선언의 타입 토큰을 찾을 수 없습니다");
                    return;
                }
                recordIdent(typeIdx + 1, f->fieldName(), true, true);
                visitNode(f->initializer());
                return;
            }
            case ast::NodeType::METHOD_DECLARATION:
            {
                const auto* m = static_cast<const ast::MethodDeclaration*>(node);
                const size_t hamsuIdx = findTokenAt(m->location());
                if (hamsuIdx == NO_TOKEN || tree_.type(hamsuIdx) != TokenType::HAMSU)
                {
                    fail("메서드 선언의 '함수' 토큰을 찾을 수 없습니다");
                    return;
                }
                recordIdent(hamsuIdx + 1, m->methodName(), true, false);
                std::vector<std::string> params;
                params.reserve(m->parameters().size());
                for (const auto& p : m->parameters())
                {
                    params.push_back(p.name);
                }
                registerFunction(m->body(), std::move(params), "메서드");
                return;
            }
            case ast::NodeType::CONSTRUCTOR_DECLARATION:
            {
                const auto* c = static_cast<const ast::ConstructorDeclaration*>(node);
                std::vector<std::string> params;
                params.reserve(c->parameters().size());
                for (const auto& p : c->parameters())
                {
                    params.push_back(p.name);
                }
                registerFunction(c->body(), std::move(params), "생성자");
                return;
            }
            case ast::NodeType::MEMBER_ACCESS_EXPRESSION:
                visitNode(static_cast<const ast::MemberAccessExpression*>(node)->object());
                return;
            case ast::NodeType::NEW_EXPRESSION:
                fail("지원하지 않는 NEW_EXPRESSION AST 노드입니다");
                return;
        }
        fail("알 수 없는 AST 노드 종류입니다");
    }

    const TokenTree& tree_;
    std::unordered_map<LocKey, size_t, LocKeyHash> at_;
    std::unordered_map<size_t, std::vector<std::string>> astFunctions_;
    std::set<size_t> astClassBodies_;
    std::unordered_set<std::pair<size_t, size_t>, PairHash> astLoopCatchVars_;
    std::unordered_set<std::pair<size_t, size_t>, PairHash> astSafeWholeFunctionDecls_;
    std::unordered_set<size_t> astScopeBodies_;
    std::vector<ScopeNode> scopeNodes_;
    size_t currentScope_ = NO_TOKEN;
    std::vector<IdentCheck> identChecks_;
    std::string mismatch_;
};

} // namespace

// ============================================================================
// 공개 토큰 도우미
// ============================================================================

std::vector<Token> readRenameTokens(const std::string& content)
{
    std::vector<Token> tokens;
    lexer::Lexer lexer(content);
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

bool isRenameWordToken(const Token& token)
{
    if (token.type == TokenType::STRING || token.type == TokenType::ILLEGAL || token.literal.empty())
    {
        return false;
    }
    const auto first = static_cast<unsigned char>(token.literal[0]);
    return token.type == TokenType::IDENTIFIER || std::isalpha(first) ||
           (first & common::UTF8_3BYTE_MASK) == common::UTF8_3BYTE_PATTERN;
}

bool isRenameIdentifier(const Token& token, const std::string& name)
{
    return token.type == TokenType::IDENTIFIER && token.literal == name;
}

// ============================================================================
// TokenTree
// ============================================================================

TokenTree::TokenTree(const std::string& content)
    : tokens_(readRenameTokens(content)), parent_(tokens_.size(), NO_TOKEN), partner_(tokens_.size(), NO_TOKEN)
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
        parent_[i] = open.empty() ? NO_TOKEN : open.back();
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
        if (body != NO_TOKEN)
        {
            classBodies_.insert(body);
        }
        const size_t parameters = parametersOfFunction(i);
        if (parameters == NO_TOKEN)
        {
            continue;
        }
        const size_t functionBody = partner(parameters) + 1;
        if (type(functionBody) != TokenType::LBRACE)
        {
            return;
        }
        functions_.push_back({parameters, functionBody, partner(functionBody)});
        functionOpens_.insert(parameters);
        functionScopes_.insert(parameters);
        functionScopes_.insert(functionBody);
    }
    balanced_ = true;
}

TokenType TokenTree::type(size_t i) const
{
    return i < tokens_.size() ? tokens_[i].type : TokenType::EOF_TOKEN;
}

size_t TokenTree::parent(size_t i) const
{
    return i < parent_.size() ? parent_[i] : NO_TOKEN;
}

size_t TokenTree::partner(size_t i) const
{
    return i < partner_.size() ? partner_[i] : NO_TOKEN;
}

bool TokenTree::isMember(size_t i) const
{
    const TokenType before = type(i - 1);
    return before == TokenType::DOT || (before == TokenType::JOSA_UI && !isPossessiveCall(i)) ||
           (inClassBody(i) && (before == TokenType::HAMSU || isTypeWord(before)));
}

bool TokenTree::isUncertain(size_t i) const
{
    return (type(i - 1) == TokenType::JOSA_UI && isRo(type(i + 1))) || opensPossessedGroup(i) ||
           (inFieldInitializer(i) && !isMember(i));
}

bool TokenTree::isParameter(const Function& function, size_t i) const
{
    return parent(i) == function.open && isOneOf(type(i + 1), {TokenType::COMMA, TokenType::RPAREN});
}

bool TokenTree::isAnyParameter(size_t i) const
{
    return functionOpens_.count(parent(i)) > 0 && isOneOf(type(i + 1), {TokenType::COMMA, TokenType::RPAREN});
}

bool TokenTree::inFunction(size_t i) const
{
    if (functionScopes_.empty())
    {
        return false;
    }
    if (functionScopes_.count(i) > 0)
    {
        return true;
    }
    for (size_t at = parent(i); at != NO_TOKEN; at = parent(at))
    {
        if (functionScopes_.count(at) > 0)
        {
            return true;
        }
    }
    return false;
}

size_t TokenTree::bodyOfVariable(size_t i) const
{
    const bool knownPlace =
        isForEachVariable(i) || isErrorVariable(i) || (startsStatement(i) && hasHeaderOnOneLine(i));
    return knownPlace ? bodyAfterVariable(i) : NO_TOKEN;
}

bool TokenTree::declaresForWholeFunction(const Function& function, size_t i) const
{
    return parent(i) == function.body && isTypeWord(type(i - 1)) && startsStatement(i - 1) &&
           !initializerUses(i, tokens_[i].literal);
}

bool TokenTree::isDefinition(size_t i) const
{
    const TokenType before = type(i - 1);
    const bool afterDot = type(i - 2) == TokenType::DOT;
    // 머리가 두 줄이거나 "복사본 = 배열" 다음 줄에 있어 범위를 정하지 않은 반복문도 반복 변수를 정의한다
    const bool directLoop =
        (isForEachVariable(i) || isErrorVariable(i) || startsStatement(i) || isTypeWord(before)) &&
        bodyAfterVariable(i) != NO_TOKEN;
    // "(i)가 1부터 2까지 {" 처럼 괄호로 감싼 범위 반복문 변수도 반복 변수를 정의한다
    size_t first = i;
    size_t last = i;
    while (type(first - 1) == TokenType::LPAREN && partner(first - 1) == last + 1)
    {
        --first;
        ++last;
    }
    const bool parenLoop = first != i && startsStatement(first) &&
                           rangeHeaderEnd(last) != NO_TOKEN &&
                           type(afterLoopWord(rangeHeaderEnd(last))) == TokenType::LBRACE;
    return type(i + 1) == TokenType::ASSIGN ||
           (before == TokenType::HAMSU && !afterDot) ||
           (before == TokenType::KEULLAESU && !afterDot) ||
           (isTypeWord(before) && startsStatement(i - 1)) ||
           directLoop || parenLoop || isPatternVariable(i) || isAnyParameter(i);
}

size_t TokenTree::importedPath(size_t i) const
{
    const size_t path = type(i + 1) == TokenType::LPAREN ? i + 2 : i + 1;
    const bool imports = type(i) == TokenType::GAJYEOOGI && type(i - 1) != TokenType::DOT;
    return imports && type(path) == TokenType::STRING ? path : NO_TOKEN;
}

bool TokenTree::importsBetween(size_t begin, size_t end) const
{
    for (size_t i = begin; i < end; ++i)
    {
        if (importedPath(i) != NO_TOKEN)
        {
            return true;
        }
    }
    return false;
}

bool TokenTree::isPossessiveCall(size_t i) const
{
    return isCalled(i) || isRo(type(i + 1));
}

bool TokenTree::isCalled(size_t i) const
{
    return type(i + 1) == TokenType::LPAREN && tokens_[i].location.line >= tokens_[i + 1].location.line;
}

bool TokenTree::opensPossessedGroup(size_t i) const
{
    size_t first = i;
    while (type(first - 1) == TokenType::LPAREN)
    {
        --first;
    }
    return first != i && type(first - 1) == TokenType::JOSA_UI;
}

bool TokenTree::inClassBody(size_t i) const
{
    return classBodies_.count(parent(i)) > 0;
}

bool TokenTree::inFieldInitializer(size_t i) const
{
    if (classBodies_.empty())
    {
        return false;
    }
    for (size_t at = parent(i); at != NO_TOKEN; at = parent(at))
    {
        if (classBodies_.count(at) > 0)
        {
            return true;
        }
        if (functionScopes_.count(at) > 0)
        {
            return false;
        }
    }
    return false;
}

size_t TokenTree::classBody(size_t i) const
{
    if (type(i) != TokenType::KEULLAESU)
    {
        return NO_TOKEN;
    }
    const bool afterDot = type(i - 1) == TokenType::DOT;
    const bool afterNonDotHamsu = type(i - 1) == TokenType::HAMSU && type(i - 2) != TokenType::DOT;
    if (afterDot || afterNonDotHamsu || type(i + 1) != TokenType::IDENTIFIER)
    {
        return NO_TOKEN;
    }
    size_t body = i + 2;
    if (type(i + 2) == TokenType::SANGSOK)
    {
        if (type(i + 3) != TokenType::IDENTIFIER)
        {
            return NO_TOKEN;
        }
        body = i + 4;
    }
    return type(body) == TokenType::LBRACE ? body : NO_TOKEN;
}

size_t TokenTree::parametersOfFunction(size_t i) const
{
    const bool afterDot = type(i - 1) == TokenType::DOT;
    const bool afterNonDotHamsu = type(i - 1) == TokenType::HAMSU && type(i - 2) != TokenType::DOT;
    if (type(i) == TokenType::SAENGSEONGJA)
    {
        if (inClassBody(i) && !afterDot && !afterNonDotHamsu && type(i + 1) == TokenType::LPAREN)
        {
            return i + 1;
        }
        return NO_TOKEN;
    }
    if (type(i) != TokenType::HAMSU || afterDot)
    {
        return NO_TOKEN;
    }
    if (inClassBody(i) && afterNonDotHamsu)
    {
        return NO_TOKEN;
    }
    if (type(i + 1) == TokenType::LPAREN)
    {
        return i + 1;
    }
    const bool validName = inClassBody(i) ? (i + 1 < tokens_.size() && isNameToken(tokens_[i + 1]))
                                          : (type(i + 1) == TokenType::IDENTIFIER);
    if (validName && type(i + 2) == TokenType::LPAREN)
    {
        return i + 2;
    }
    return NO_TOKEN;
}

bool TokenTree::startsStatement(size_t i) const
{
    return i == 0 || endsExpression(type(i - 1)) ||
           isOneOf(type(i - 1), {TokenType::LBRACE, TokenType::SEMICOLON});
}

bool TokenTree::isBoundary(size_t i) const
{
    return endsExpression(type(i - 1)) && opensStatement(type(i));
}

bool TokenTree::isForEachVariable(size_t i) const
{
    return i >= 2 && type(i - 1) == TokenType::E_DAEHAE && type(i - 2) == TokenType::GAKGAK && isRo(type(i + 1));
}

bool TokenTree::isErrorVariable(size_t i) const
{
    return i >= 3 && type(i - 1) == TokenType::LPAREN && type(i - 2) == TokenType::ORYU &&
           type(i - 3) == TokenType::RBRACE && type(i + 1) == TokenType::RPAREN;
}

size_t TokenTree::bodyAfterVariable(size_t i) const
{
    const size_t header = isForEachVariable(i) ? i + 2 : rangeHeaderEnd(i);
    const size_t body = isErrorVariable(i) ? i + 2 : afterLoopWord(header);
    return type(body) == TokenType::LBRACE ? body : NO_TOKEN;
}

bool TokenTree::hasHeaderOnOneLine(size_t i) const
{
    const size_t after = rangeHeaderEnd(i);
    return after != NO_TOKEN && tokens_[i].location.line == tokens_[after - 1].location.line;
}

size_t TokenTree::rangeHeaderEnd(size_t i) const
{
    if (!isOneOf(type(i + 1), {TokenType::JOSA_I, TokenType::JOSA_GA}))
    {
        return NO_TOKEN;
    }
    // 시작 값에 조사가 있으면 파서가 반복문으로 묶지 않을 수 있다
    const size_t from = findInHeader(i + 2, {TokenType::BUTEO}, false);
    const size_t to =
        findInHeader(from, {TokenType::KKAJI, TokenType::MIMAN, TokenType::IHA, TokenType::ISANG}, true);
    return to == NO_TOKEN ? NO_TOKEN : to + 1;
}

size_t TokenTree::findInHeader(size_t from, std::initializer_list<TokenType> wanted, bool allowJosa) const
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
            return NO_TOKEN;
        }
        if (partner(i) != NO_TOKEN)
        {
            i = partner(i);
        }
    }
    return NO_TOKEN;
}

size_t TokenTree::afterLoopWord(size_t i) const
{
    if (type(i) == TokenType::BANBOKK && type(i + 1) == TokenType::HARA)
    {
        return i + 2;
    }
    return isOneOf(type(i), {TokenType::BANBOKHANDA, TokenType::BANBOKK}) ? i + 1 : i;
}

bool TokenTree::initializerUses(size_t i, const std::string& name) const
{
    if (type(i + 1) != TokenType::ASSIGN)
    {
        return false;
    }
    for (size_t at = i + 2; at < tokens_.size(); ++at)
    {
        const bool sameLevel = parent(at) == parent(i);
        if (at == partner(parent(i)) || (sameLevel && (type(at) == TokenType::SEMICOLON || isBoundary(at))))
        {
            return false;
        }
        if (isRenameIdentifier(tokens_[at], name))
        {
            return true;
        }
    }
    return false;
}

bool TokenTree::isPatternVariable(size_t i) const
{
    size_t first = i;
    size_t last = i;
    while (type(parent(first)) == TokenType::LBRACKET)
    {
        first = parent(first);
        last = partner(first);
    }
    const size_t brace = parent(first);
    return type(brace) == TokenType::LBRACE && type(brace - 1) == TokenType::E_DAEHAE &&
           (first == brace + 1 || endsExpression(type(first - 1))) &&
           isOneOf(type(last + 1), {TokenType::WHEN, TokenType::ARROW});
}

// ============================================================================
// 실행 중 AST 방어 장치
// ============================================================================

std::string verifyStructureAgainstAst(const TokenTree& tree, const ast::Program& program)
{
    AstStructureVerifier verifier(tree);
    return verifier.verify(program);
}

} // namespace lsp
} // namespace kingsejong
