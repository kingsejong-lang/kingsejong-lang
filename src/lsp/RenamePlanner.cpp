/**
 * @file RenamePlanner.cpp
 * @brief 이름 바꾸기에서 고칠 자리를 정하고 안전한지 확인하는 구현
 */

#include "lsp/RenamePlanner.h"
#include "lsp/LspUtils.h"
#include "lsp/RenameStructure.h"
#include "lexer/Lexer.h"
#include "parser/Parser.h"
#include "semantic/SemanticAnalyzer.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <set>
#include <system_error>
#include <unordered_map>
#include <utility>

namespace kingsejong {
namespace lsp {

namespace {

using lexer::Token;
using lexer::TokenType;

/// 가져온 모듈 파일의 최대 읽기 크기 (16 MiB)
constexpr std::uintmax_t kMaxModuleBytes = 16u * 1024u * 1024u;

// ============================================================================
// 묶음
// ============================================================================

/// 어떤 이름이 언제나 그 안에서 정해지는 범위: 함수 전체, 또는 변수 자리와 본문
struct Owner
{
    size_t variable;  // 반복 변수나 오류 변수. 함수이면 NO_TOKEN
    size_t begin;
    size_t end;

    bool contains(size_t at) const { return at == variable || (begin <= at && at <= end); }
};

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
        if (isRenameIdentifier(tree.tokens()[i], name) && !tree.isMember(i))
        {
            uses.push_back(i);
        }
    }

    std::vector<Owner> owners;
    std::unordered_map<size_t, size_t> scopeToOwner;
    std::unordered_map<size_t, size_t> varToOwner;

    // 매개변수이거나 본문 첫 출현이 타입 선언인 함수 범위를 수집한다
    std::unordered_set<size_t> paramFuncOpens;
    for (const size_t use : uses)
    {
        if (tree.isAnyParameter(use))
        {
            paramFuncOpens.insert(tree.parent(use));
        }
    }
    for (const auto& function : tree.functions())
    {
        const bool parameter = paramFuncOpens.count(function.open) > 0;
        bool wholeFuncDecl = false;
        if (!parameter)
        {
            size_t first = function.body;
            while (first < function.end && !isRenameIdentifier(tree.tokens()[first], name))
            {
                ++first;
            }
            wholeFuncDecl = first < function.end && tree.declaresForWholeFunction(function, first);
        }
        if (parameter || wholeFuncDecl)
        {
            const size_t ownerIdx = owners.size();
            owners.push_back({NO_TOKEN, function.open, function.end});
            scopeToOwner[function.open] = ownerIdx;
            scopeToOwner[function.body] = ownerIdx;
        }
    }
    for (const size_t use : uses)
    {
        const size_t body = tree.bodyOfVariable(use);
        if (body != NO_TOKEN)
        {
            const size_t ownerIdx = owners.size();
            owners.push_back({use, body, tree.partner(body)});
            varToOwner[use] = ownerIdx;
            scopeToOwner[body] = ownerIdx;
        }
    }

    // 가장 안쪽의 주인 범위를 parent 사슬을 따라 O(D) 로 찾는다
    const auto ownerOf = [&](size_t use) -> const Owner* {
        if (const auto it = varToOwner.find(use); it != varToOwner.end())
        {
            return &owners[it->second];
        }
        for (size_t at = tree.parent(use); at != NO_TOKEN; at = tree.parent(at))
        {
            if (const auto it = scopeToOwner.find(at); it != scopeToOwner.end())
            {
                return &owners[it->second];
            }
        }
        return nullptr;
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
    std::unordered_map<size_t, const TokenTree::Function*> scopeToFunction;
    scopeToFunction.reserve(tree.functions().size() * 2);
    for (const auto& function : tree.functions())
    {
        scopeToFunction[function.open] = &function;
        scopeToFunction[function.body] = &function;
    }
    const auto functionChain = [&](size_t use) {
        std::vector<const TokenTree::Function*> chain;
        for (size_t at = tree.parent(use); at != NO_TOKEN; at = tree.parent(at))
        {
            if (const auto it = scopeToFunction.find(at); it != scopeToFunction.end())
            {
                chain.push_back(it->second);
            }
        }
        std::reverse(chain.begin(), chain.end());  // 가장 바깥 함수부터 안쪽 순
        return chain;
    };

    const auto cursorChain = functionChain(cursor);
    size_t depth = 0;
    while (depth < cursorChain.size())
    {
        const auto allInFunctionAtDepth = std::all_of(uses.begin(), uses.end(), [&](size_t use) {
            return functionChain(use).size() > depth;
        });
        if (!allInFunctionAtDepth)
        {
            break;
        }
        const TokenTree::Function* const target = cursorChain[depth];
        keep([&](size_t use) {
            const auto chain = functionChain(use);
            return chain.size() > depth && chain[depth] == target;
        });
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
        const auto inner = readRenameTokens(text.substr(start, end == std::string::npos ? end : end - start));
        if (std::any_of(inner.begin(), inner.end(), [&](const Token& t) { return isRenameIdentifier(t, name); }))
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

/// 일반 파일과 크기 상한(16 MiB)을 열기 전에 검사하고 본문을 읽는다
std::optional<std::string> readSafeModuleFile(const std::string& moduleFile)
{
    if (moduleFile.empty())
    {
        return std::nullopt;
    }
    std::error_code error;
    if (!std::filesystem::is_regular_file(moduleFile, error) || error)
    {
        return std::nullopt;
    }
    const auto fileSize = std::filesystem::file_size(moduleFile, error);
    if (error || fileSize > kMaxModuleBytes)
    {
        return std::nullopt;
    }
    std::ifstream input(moduleFile, std::ios::binary);
    if (!input.is_open())
    {
        return std::nullopt;
    }
    std::string text;
    text.resize(static_cast<size_t>(fileSize));
    if (fileSize > 0)
    {
        input.read(text.data(), static_cast<std::streamsize>(fileSize));
        if (!input || static_cast<std::uintmax_t>(input.gcount()) != fileSize)
        {
            return std::nullopt;
        }
    }
    char extra = '\0';
    if (input.read(&extra, 1))
    {
        return std::nullopt;
    }
    return text;
}

/**
 * @brief 문서가 가져온 모듈과 그 모듈이 가져온 모듈의 이름을 모은다
 *
 * 가져오기는 모듈의 최상위 환경을 통째로 복사하므로 함수 밖에 나오는 이름만 모으고,
 * 모듈 안에서는 함수 본문 밖의 가져오기만 따라간다.
 */
class ImportedNames
{
public:
    explicit ImportedNames(const ModuleResolver& resolve) : resolve_(resolve) {}

    /// file 의 토큰인 tree 가 가져오는 모듈을 읽는다. 읽지 못한 모듈이 있으면 그 경로를 돌려준다
    std::optional<std::string> add(const TokenTree& tree, const std::string& file, bool includeFunctionImports)
    {
        for (size_t i = 0; i < tree.tokens().size(); ++i)
        {
            const size_t path = tree.importedPath(i);
            if (path == NO_TOKEN)
            {
                continue;
            }
            if (!includeFunctionImports && tree.inFunction(i))
            {
                continue;
            }
            const std::string& modulePath = tree.tokens()[path].literal;
            const std::string moduleFile = resolve_ ? resolve_(modulePath, file) : std::string();
            if (moduleFile.empty())
            {
                return modulePath;
            }
            if (!visited_.insert(moduleFile).second)
            {
                continue;
            }
            const auto text = readSafeModuleFile(moduleFile);
            if (!text)
            {
                return modulePath;
            }
            const auto moduleProgram = parse(*text);
            const TokenTree module(*text);
            if (!moduleProgram || !module.isBalanced() || !verifyStructureAgainstAst(module, *moduleProgram).empty())
            {
                return modulePath;
            }
            addNames(module);
            if (const auto unreadable = add(module, moduleFile, false))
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
            if (module.type(i) == TokenType::IDENTIFIER && !module.inFunction(i))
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
    size_t before = NO_TOKEN;
    for (size_t i = 0; i < tokens.size(); ++i)
    {
        const Token& token = tokens[i];
        if (!isRenameWordToken(token) || static_cast<size_t>(token.location.line) != line + 1 ||
            !isInPlace(token, lines))
        {
            continue;
        }
        const size_t begin = static_cast<size_t>(token.location.column) - 1;
        const size_t end = begin + token.literal.size();
        if (begin <= offset && offset < end)
        {
            const bool afterName = before != NO_TOKEN && tokens[before].type == TokenType::IDENTIFIER;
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
    if (!verifyStructureAgainstAst(tree, *program).empty())
    {
        return refuse("문서의 구조를 확인할 수 없습니다");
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
    if (cursor == NO_TOKEN)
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

    const auto newTokens = readRenameTokens(newName);
    if (newTokens.size() != 1 || !isRenameIdentifier(newTokens[0], newName))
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
        if (isRenameIdentifier(token, newName) || interpolates(token, newName))
        {
            return refuse("이미 문서에서 쓰이는 이름입니다" + inQuotes(newName, token.location.line));
        }
        if (isRenameIdentifier(token, name) && tree.isUncertain(i))
        {
            return refuse("어느 정의의 것인지 알 수 없는 곳이 있습니다" + inQuotes(name, token.location.line));
        }
    }

    ImportedNames imported(resolve);
    if (const auto unreadable = imported.add(tree, uriToFilePath(uri), true))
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
    // 반복 변수의 조사(readRenameTokens 가 같은 방법으로 떼어 견준다)와 "변환한다"·"바꾼다"(위에서 거부했다)뿐이다
    if (!sameExceptRenamed(tokens, readRenameTokens(changed), group.uses, newName))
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
