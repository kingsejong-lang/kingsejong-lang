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

/// 함수의 매개변수 목록이 시작하는 토큰부터 본문이 끝나는 토큰까지
struct FunctionRange
{
    size_t begin;
    size_t end;
};

/// 함수, 메서드, 생성자의 범위를 문서의 순서대로 모은다
std::vector<FunctionRange> functionRanges(const std::vector<Token>& tokens)
{
    std::vector<FunctionRange> ranges;
    for (size_t i = 0; i + 2 < tokens.size(); ++i)
    {
        // "물건.생성자" 처럼 점 뒤에 온 것은 선언이 아니다
        const bool constructor =
            tokens[i].type == TokenType::SAENGSEONGJA && (i == 0 || tokens[i - 1].type != TokenType::DOT);
        if (tokens[i].type != TokenType::HAMSU && !constructor)
        {
            continue;
        }
        // "함수 (" 이거나 "함수 이름 (" 이다. 매개변수의 타입으로 쓴 '함수' 는 뒤에 괄호가 없다
        const size_t begin = tokens[i + 1].type == TokenType::LPAREN ? i + 1 : i + 2;
        if (tokens[begin].type == TokenType::LPAREN)
        {
            ranges.push_back({begin, blockEnd(tokens, begin, true)});
        }
    }
    return ranges;
}

/**
 * 심볼 표가 바깥 변수를 안쪽 심볼의 것으로 적은 토큰을 찾는다.
 *
 * - 범위 반복문의 머리에서 반복 변수와 같은 이름을 읽으면 바깥 변수다 ("i가 1부터 i까지 {").
 * - 함수 안에서 타입 없이 대입한 이름은, 함수를 감싼 범위에도 있으면 바깥 변수에 쓰는 것이다. 바깥 변수가 함수보다
 *   뒤에 정의되면 표에는 함수 안의 새 변수로 적힌다. 함수 안에서 정의한 함수의 이름도 바깥 변수에 쓴다.
 * - 매개변수나 블록에서 정의한 이름을 그 블록 뒤에서 쓰면, 감싼 범위에도 있을 때는 바깥 변수일 수 있다. 표는
 *   함수 안의 블록도, 이름이 같은 두 함수도 구분하지 않는다.
 */
class OuterVariableFinder
{
public:
    /// tokens 와 places 는 짝이 맞는 토큰과 위치, symbols 는 이름이 name 인 심볼 모두
    OuterVariableFinder(const std::vector<Token>& tokens, const std::vector<Location>& places,
                        const std::vector<Symbol>& symbols, const std::string& name)
        : tokens_(tokens), places_(places), name_(name), functions_(functionRanges(tokens))
    {
        for (const auto& symbol : symbols)
        {
            const auto at = std::find(places.begin(), places.end(), symbol.definitionLocation);
            const auto index = static_cast<size_t>(at - places.begin());
            symbols_.push_back({&symbol, index, functionAround(index)});
        }
    }

    /// 가장 앞에 있는 그런 토큰의 줄. 없으면 nullopt
    std::optional<int> line() const
    {
        size_t first = tokens_.size();
        for (const auto& symbol : symbols_)
        {
            first = std::min(first, outerUse(symbol));
        }
        return first == tokens_.size() ? std::nullopt : std::optional<int>(tokens_[first].location.line);
    }

private:
    struct PlacedSymbol
    {
        const Symbol* symbol;
        size_t at;                      // 정의로 적힌 토큰의 번호
        const FunctionRange* function;  // 정의를 감싼 가장 안쪽 함수. 전역이면 nullptr
    };

    const FunctionRange* functionAround(size_t at) const
    {
        const FunctionRange* innermost = nullptr;
        for (const auto& range : functions_)
        {
            if (range.begin < at && at < range.end)
            {
                innermost = &range;
            }
        }
        return innermost;
    }

    /// at 번째 토큰을 감싼 범위(전역 포함)에, inner 와 같은 함수의 것이 아닌 같은 이름의 정의가 있는가
    bool seesOuter(const PlacedSymbol& inner, size_t at) const
    {
        return std::any_of(symbols_.begin(), symbols_.end(), [&](const PlacedSymbol& other) {
            if (!other.function)
            {
                return other.symbol != inner.symbol;
            }
            return other.function != inner.function && other.function->begin < at && at < other.function->end;
        });
    }

    /// from 부터 to 앞까지에서 조건에 맞는 이 이름의 토큰. 없으면 tokens_.size()
    template <typename Condition>
    size_t findName(size_t from, size_t to, Condition condition) const
    {
        for (size_t i = from; i < to; ++i)
        {
            if (isName(tokens_[i], name_) && condition(i))
            {
                return i;
            }
        }
        return tokens_.size();
    }

    /// 표에 inner 의 것으로 적혔지만 바깥 변수일 수 있는 첫 토큰. 없으면 tokens_.size()
    size_t outerUse(const PlacedSymbol& inner) const
    {
        const size_t none = tokens_.size();
        const Symbol& symbol = *inner.symbol;
        if (inner.at + 1 >= none)
        {
            return none;
        }
        const TokenType next = tokens_[inner.at + 1].type;
        const bool untyped = symbol.kind == SymbolKind::Variable && symbol.typeInfo.empty();
        const bool rangeLoop = untyped && (next == TokenType::JOSA_I || next == TokenType::JOSA_GA);
        if (rangeLoop)
        {
            size_t body = inner.at;
            while (body < none && tokens_[body].type != TokenType::LBRACE)
            {
                ++body;
            }
            const size_t read = findName(inner.at + 1, body, [](size_t) { return true; });
            if (read != none)
            {
                return read;
            }
        }
        if (symbol.scope.rfind("함수:", 0) != 0)
        {
            return none;
        }
        if (symbol.kind == SymbolKind::Function || (untyped && next == TokenType::ASSIGN))
        {
            return seesOuter(inner, inner.at) ? inner.at : none;
        }

        size_t name = inner.at;
        if (untyped && !rangeLoop && next != TokenType::JOSA_RO && next != TokenType::JOSA_EURO)
        {
            // "[1, 2] 각각에 대해 수로 {" 의 반복 변수는 조사까지 한 토큰이고, 표에는 반복문의 머리가 정의로 적힌다
            while (name < none && tokens_[name].literal != name_ + "로" && tokens_[name].literal != name_ + "으로")
            {
                ++name;
            }
            const size_t read = findName(inner.at, name, [&](size_t i) { return seesOuter(inner, i); });
            if (read != none)
            {
                return read;
            }
        }
        const bool ownsBlock = untyped || symbol.kind == SymbolKind::Parameter;
        const std::set<Location> references(symbol.references.begin(), symbol.references.end());
        return findName(blockEnd(tokens_, name, ownsBlock), none,
                        [&](size_t i) { return references.count(places_[i]) > 0 && seesOuter(inner, i); });
    }

    const std::vector<Token>& tokens_;
    const std::vector<Location>& places_;
    const std::string& name_;
    std::vector<FunctionRange> functions_;
    std::vector<PlacedSymbol> symbols_;
};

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
    if (const auto line = OuterVariableFinder(tokens, places, sameName, oldName).line())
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
