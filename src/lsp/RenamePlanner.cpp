/**
 * @file RenamePlanner.cpp
 * @brief 이름 바꾸기의 안전 검사 구현
 */

#include "lsp/RenamePlanner.h"
#include "lsp/LspUtils.h"
#include "lexer/Lexer.h"
#include "parser/Parser.h"
#include "semantic/SemanticAnalyzer.h"
#include <algorithm>
#include <exception>
#include <memory>
#include <optional>
#include <set>

namespace kingsejong {
namespace lsp {

namespace {

using lexer::Token;
using lexer::TokenType;

/// 이 파일의 검사는 모두 이 함수가 읽은 토큰을 본다 (끝 토큰은 빼고 돌려준다)
std::vector<Token> readTokens(const std::string& text)
{
    std::vector<Token> tokens;
    lexer::Lexer lexer(text);
    for (Token token = lexer.nextToken(); token.type != TokenType::EOF_TOKEN; token = lexer.nextToken())
    {
        tokens.push_back(token);
    }
    return tokens;
}

bool isName(const Token& token, const std::string& name)
{
    return token.type == TokenType::IDENTIFIER && token.literal == name;
}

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

/// 토큰의 위치를 심볼 표와 같은 좌표(1부터 세는 줄과 UTF-16 열)로 바꾼다
Location locationOf(const Token& token, const std::vector<std::string>& lines, const std::string& uri)
{
    const auto& at = token.location;
    if (at.line < 1 || static_cast<size_t>(at.line) > lines.size())
    {
        return Location(at.line, at.column, uri);
    }
    return Location(at.line, byteColumnToUtf16(lines[static_cast<size_t>(at.line) - 1], at.column) + 1, uri);
}

std::string quoted(const std::string& name)
{
    return " ('" + name + "')";
}

std::string quoted(const std::string& name, int line)
{
    return " ('" + name + "', " + std::to_string(line) + "줄)";
}

std::string unknownUse(const std::string& name, int line)
{
    return "어느 정의의 것인지 알 수 없는 곳이 있습니다" + quoted(name, line);
}

/// 클래스의 필드나 메서드인가
bool isMember(const Symbol& symbol)
{
    return symbol.kind == SymbolKind::Property || symbol.scope.rfind("클래스:", 0) == 0;
}

/// at 번째 토큰을 감싼 블록이 끝나는 토큰의 번호. ownBlock 이면 at 뒤에 처음 여는 블록을 본다
size_t blockEnd(const std::vector<Token>& tokens, size_t at, bool ownBlock)
{
    int depth = ownBlock ? 0 : 1;
    for (size_t i = at; i < tokens.size(); ++i)
    {
        if (tokens[i].type == TokenType::LBRACE)
        {
            ++depth;
        }
        else if (tokens[i].type == TokenType::RBRACE && --depth <= 0)
        {
            return i;
        }
    }
    return tokens.size();
}

/**
 * 심볼 표가 바깥 변수를 안쪽 심볼의 것으로 적은 토큰의 줄을 찾는다. 없으면 nullopt.
 *
 * - 범위 반복문의 머리에서 반복 변수와 같은 이름을 읽으면 바깥 변수다 ("i가 1부터 i까지 {").
 * - 함수 안에서 대입만 하고 읽지 않는 이름은, 밖에도 있으면 바깥 변수에 쓰는 것이다. 전역 변수가 함수보다 뒤에
 *   정의되면 표에는 함수 안의 새 변수로 적힌다. 함수 안에서 정의한 함수의 이름도 바깥 변수에 쓴다.
 * - 반복문이나 만약의 블록에서 정의한 이름을 블록 뒤에서 읽으면, 밖에도 있을 때는 바깥 변수일 수 있다. 표는
 *   함수 안의 블록을 구분하지 않는다.
 *
 * @param tokens 문서의 토큰
 * @param places tokens 와 짝이 맞는 위치
 * @param sameName 이름이 name 인 심볼 모두
 * @param name 보고 있는 이름
 */
std::optional<int> outerVariableLine(const std::vector<Token>& tokens, const std::vector<Location>& places,
                                     const std::vector<Symbol>& sameName, const std::string& name)
{
    bool inLoopHeader = false;
    for (size_t i = 0; i < tokens.size(); ++i)
    {
        if (tokens[i].type == TokenType::LBRACE)
        {
            inLoopHeader = false;
        }
        if (!isName(tokens[i], name))
        {
            continue;
        }
        if (inLoopHeader)
        {
            return tokens[i].location.line;
        }
        const auto defined = std::find_if(sameName.begin(), sameName.end(), [&](const Symbol& symbol) {
            return symbol.definitionLocation == places[i];
        });
        if (defined == sameName.end() || i + 1 == tokens.size())
        {
            continue;
        }
        const TokenType next = tokens[i + 1].type;
        inLoopHeader = next == TokenType::JOSA_I || next == TokenType::JOSA_GA;
        if (sameName.size() == 1 || defined->scope.rfind("함수:", 0) != 0)
        {
            continue;  // 바깥에 같은 이름이 없다
        }
        const bool onlyAssigned = next == TokenType::ASSIGN && defined->typeInfo.empty() && defined->references.empty();
        if (onlyAssigned || defined->kind == SymbolKind::Function)
        {
            return tokens[i].location.line;
        }
        const std::set<Location> references(defined->references.begin(), defined->references.end());
        for (size_t use = blockEnd(tokens, i, inLoopHeader); use < tokens.size(); ++use)
        {
            if (isName(tokens[use], name) && references.count(places[use]) > 0)
            {
                return tokens[use].location.line;
            }
        }
    }
    return std::nullopt;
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

/// renamed 로 표시한 토큰이 newName 으로 바뀐 것 말고는 두 토큰 목록이 같은가
bool sameExceptRenamed(const std::vector<Token>& before, const std::vector<Token>& after,
                       const std::vector<bool>& renamed, const std::string& newName)
{
    if (before.size() != after.size())
    {
        return false;
    }
    for (size_t i = 0; i < before.size(); ++i)
    {
        if (after[i].type != before[i].type || after[i].literal != (renamed[i] ? newName : before[i].literal))
        {
            return false;
        }
    }
    return true;
}

RenamePlan refuse(const std::string& problem)
{
    return RenamePlan{{}, problem};
}

} // namespace

std::string syntaxProblem(const std::string& content)
{
    return parse(content) ? "" : "문서에 구문 오류가 있습니다";
}

RenamePlan planRename(const std::string& content, const std::string& uri, const SymbolTable& table,
                      const Symbol& target, const std::string& newName)
{
    const std::string& oldName = target.name;

    const auto program = parse(content);
    if (!program)
    {
        return refuse(syntaxProblem(content));
    }
    const auto nameTokens = readTokens(newName);
    if (nameTokens.size() != 1 || !isName(nameTokens[0], newName))
    {
        return refuse("이름으로 쓸 수 없습니다" + quoted(newName));
    }
    // 심볼 표에는 멤버 접근("자신.잔액")이 참조로 적히지 않는다
    if (isMember(target))
    {
        return refuse("클래스 멤버는 쓰인 곳을 모두 찾을 수 없습니다" + quoted(oldName));
    }
    std::vector<Symbol> sameName = table.getAllSymbols();
    sameName.erase(std::remove_if(sameName.begin(), sameName.end(),
                                  [&](const Symbol& symbol) { return symbol.name != oldName; }),
                   sameName.end());
    // 표에는 따로 적혀도 실행할 때는 같은 변수일 수 있다 ("정수 i = 1" 다음의 "i가 1부터 5까지")
    if (std::count_if(sameName.begin(), sameName.end(),
                      [&](const Symbol& symbol) { return symbol.scope == target.scope; }) > 1)
    {
        return refuse("같은 범위에 같은 이름의 정의가 둘 이상 있습니다" + quoted(oldName));
    }

    std::set<Location> known;  // 이 이름을 쓰는 모든 심볼의 정의와 믿을 수 있는 참조
    for (const auto& symbol : sameName)
    {
        known.insert(symbol.definitionLocation);
        // 메서드 안에서 "자신." 없이 읽는 이름은 멤버가 아닌데도 표에는 멤버의 참조로 적힌다
        if (!isMember(symbol))
        {
            known.insert(symbol.references.begin(), symbol.references.end());
        }
    }
    std::set<Location> wanted(target.references.begin(), target.references.end());
    wanted.insert(target.definitionLocation);

    const std::vector<std::string> lines = splitLines(content);
    const std::vector<Token> tokens = readTokens(content);
    std::vector<Location> places;
    std::vector<bool> renamed;
    std::set<Location> found;
    for (const Token& token : tokens)
    {
        const Location place = locationOf(token, lines, uri);
        const int line = token.location.line;
        if (interpolates(token, oldName))
        {
            return refuse("문자열 안의 ${...} 에서 쓰이고 있습니다" + quoted(oldName, line));
        }
        if (isName(token, newName) || interpolates(token, newName))
        {
            return refuse("이미 문서에서 쓰이는 이름입니다" + quoted(newName, line));
        }
        const bool named = isName(token, oldName);
        if (named && known.count(place) == 0)
        {
            return refuse(unknownUse(oldName, line));
        }
        places.push_back(place);
        renamed.push_back(named && wanted.count(place) > 0);
        if (renamed.back())
        {
            found.insert(place);
        }
    }
    for (const Location& place : wanted)
    {
        if (found.count(place) == 0)
        {
            return refuse(unknownUse(oldName, place.line));
        }
    }
    if (const auto line = outerVariableLine(tokens, places, sameName, oldName))
    {
        return refuse(unknownUse(oldName, *line));
    }

    // 새 이름은 뒤에 붙은 조사와 함께 다른 낱말로 읽힐 수 있고("또" + "는"), 표의 위치나 범위가 본문과 어긋날
    // 수도 있다. 고친 본문을 다시 읽어, 바꾼 이름 말고는 그대로이고 정의를 잃은 이름이 없는지 확인한다.
    RenamePlan plan;
    plan.edits.assign(found.begin(), found.end());
    const std::string changed = applyEdits(lines, plan.edits, oldName, newName);
    const auto changedProgram = parse(changed);
    if (!changedProgram || !sameExceptRenamed(tokens, readTokens(changed), renamed, newName) ||
        countSemanticErrors(*changedProgram) != countSemanticErrors(*program))
    {
        return refuse("바꾼 문서가 다르게 읽힙니다" + quoted(newName));
    }
    return plan;
}

} // namespace lsp
} // namespace kingsejong
