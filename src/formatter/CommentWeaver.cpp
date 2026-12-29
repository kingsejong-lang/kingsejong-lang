/**
 * @file CommentWeaver.cpp
 * @brief 토큰 맞추기와 주석 끼우기 구현
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "formatter/CommentWeaver.h"
#include "lexer/Lexer.h"
#include <algorithm>
#include <map>
#include <string_view>
#include <utility>

namespace kingsejong {
namespace formatter {

using lexer::TokenType;

namespace {

constexpr const char* kSpaces = " \t\r";
constexpr const char* kWhitespace = " \t\r\n";

/// 바이트 위치와 줄 번호를 서로 바꾼다
class LineIndex
{
public:
    explicit LineIndex(const std::string& text)
    {
        for (size_t i = 0; i < text.size(); ++i)
        {
            if (text[i] == '\n')
            {
                starts_.push_back(i + 1);
            }
        }
    }

    size_t startOf(int line) const { return starts_.at(static_cast<size_t>(line - 1)); }

    int lineAt(size_t offset) const
    {
        return static_cast<int>(std::upper_bound(starts_.begin(), starts_.end(), offset) - starts_.begin());
    }

private:
    std::vector<size_t> starts_{0};
};

/**
 * @brief 소스의 코드 토큰을 읽는다. 토큰을 읽는 코드는 이 함수 하나뿐이다
 * @param source 원본 (주석이 있으면 렉서가 건너뛴다)
 * @param code 주석을 공백으로 바꾼 원본. 토큰이 끝나는 위치를 정하는 데 쓴다
 * @param skippedLines 렉서가 건너뛴 줄 번호를 담는다 (ScannedSource::skippedLines)
 */
std::vector<CodeToken> readCodeTokens(const std::string& source, const std::string& code,
                                      std::vector<int>& skippedLines)
{
    const LineIndex lines(source);
    std::vector<CodeToken> tokens;
    lexer::Lexer lexer(source);
    for (auto token = lexer.nextToken(); token.type != TokenType::EOF_TOKEN; token = lexer.nextToken())
    {
        CodeToken item;
        item.type = token.type;
        item.literal = token.literal;
        // 줄 끝의 "끝까지" 를 "끝" 과 "까지" 로 나눌 때 렉서는 이미 지난 줄바꿈을 한 번 더 센다. 이때 "까지" 의 열은
        // 다음 줄의 첫 글자에서 거꾸로 센 값(0 이하)이고, 그 뒤의 줄 번호는 하나씩 크다
        int line = token.location.line - static_cast<int>(skippedLines.size());
        item.offset = lines.startOf(line) + static_cast<size_t>(token.location.column) - 1;
        item.line = lines.lineAt(item.offset);
        if (item.line < line)
        {
            skippedLines.push_back(token.location.line);
        }
        tokens.push_back(std::move(item));
    }
    for (size_t i = 0; i < tokens.size(); ++i)
    {
        size_t next = i + 1 < tokens.size() ? tokens[i + 1].offset : code.size();
        tokens[i].end = code.find_last_not_of(kWhitespace, next - 1) + 1;
        tokens[i].endLine = lines.lineAt(tokens[i].end - 1);
    }
    return tokens;
}

/// 포매터는 줄바꿈을 "\n" 으로 쓰므로 여러 줄 주석의 "\r\n" 도 "\n" 으로 바꾼다
std::string withUnixLineEndings(const std::string& text)
{
    std::string out;
    for (size_t i = 0; i < text.size(); ++i)
    {
        if (text[i] != '\r' || i + 1 == text.size() || text[i + 1] != '\n')
        {
            out += text[i];
        }
    }
    return out;
}

/// 문자열 안의 "${" 와 다음 "}" 사이. 파서가 보간을 나누는 방법과 같아야 한다 (Parser::parseStringLiteral)
std::vector<std::string> interpolations(const std::string& literal)
{
    std::vector<std::string> codes;
    size_t start = literal.find("${");
    while (start != std::string::npos)
    {
        size_t end = literal.find('}', start + 2);
        if (end == std::string::npos)
        {
            break;
        }
        codes.push_back(literal.substr(start + 2, end - start - 2));
        start = literal.find("${", end + 1);
    }
    return codes;
}

/// 여러 줄 주석이면 마지막 줄, 아니면 주석이 있는 줄
int lastLine(const SourceComment& comment)
{
    return comment.line + static_cast<int>(std::count(comment.text.begin(), comment.text.end(), '\n'));
}

bool isBlankLine(const std::vector<bool>& blankLines, int line)
{
    return line >= 1 && line <= static_cast<int>(blankLines.size()) && blankLines[static_cast<size_t>(line - 1)];
}

std::vector<bool> findBlankLines(const std::string& source)
{
    std::vector<bool> blankLines;
    for (size_t start = 0; start < source.size();)
    {
        size_t end = std::min(source.find('\n', start), source.size());
        blankLines.push_back(source.find_first_not_of(kSpaces, start) >= end);
        start = end + 1;
    }
    return blankLines;
}

bool isAccessModifier(const CodeToken& token)
{
    return token.type == TokenType::GONGGAE || token.type == TokenType::BIGONGGAE;
}

/// 클래스 멤버의 접근 지정과 본문 사이에 주석이 있으면 줄이 갈라진 채 남는다. 구문 트리는 본문의 줄만
/// 알므로, 멤버 앞의 빈 줄을 접근 지정이 있는 줄을 보고 정하도록 본문 앞줄의 표시를 옮긴다
void moveBlankLineBeforeModifier(ScannedSource& scan)
{
    const auto& tokens = scan.tokens;
    for (const auto& comment : scan.comments)
    {
        size_t next = comment.tokenIndex;
        if (next < 1 || next >= tokens.size() || !isAccessModifier(tokens[next - 1]) ||
            tokens[next].line == tokens[next - 1].line ||
            (next >= 2 && tokens[next - 2].type == TokenType::DOT))
        {
            continue;
        }
        int modifierLine = tokens[next - 1].line;
        bool startsLine = next < 2 || tokens[next - 2].endLine < modifierLine;
        scan.blankLines[static_cast<size_t>(tokens[next].line - 2)] =
            startsLine && isBlankLine(scan.blankLines, modifierLine - 1);
    }
}

bool isParen(const CodeToken& token)
{
    return token.type == TokenType::LPAREN || token.type == TokenType::RPAREN;
}

bool sameToken(const CodeToken& a, const CodeToken& b)
{
    auto isSubject = [](TokenType type) { return type == TokenType::JOSA_I || type == TokenType::JOSA_GA; };
    if (isSubject(a.type) && isSubject(b.type))
    {
        return true;
    }
    if (a.type != b.type)
    {
        return false;
    }
    switch (a.type)
    {
        case TokenType::INTEGER:
        case TokenType::FLOAT:
        case TokenType::STRING:
            return true;
        default:
            return a.literal == b.literal;
    }
}

/// 포매터가 쓰지 않는 원본 토큰인지
bool isDropped(const std::vector<CodeToken>& source, size_t i)
{
    TokenType next = i + 1 < source.size() ? source[i + 1].type : TokenType::EOF_TOKEN;
    return source[i].type == TokenType::SEMICOLON ||
           (source[i].type == TokenType::COMMA && next == TokenType::RBRACKET) ||
           (isAccessModifier(source[i]) && next == TokenType::SAENGSEONGJA);
}

/// "각각에 대해 이름 으로" 처럼 띄어 쓴 조사를 포매터가 "이름으로" 로 붙였는지
bool isJoinedLoopVariable(const std::vector<CodeToken>& source, size_t i, const CodeToken& joined)
{
    return i >= 2 && i + 1 < source.size() &&
           source[i - 2].type == TokenType::GAKGAK && source[i - 1].type == TokenType::E_DAEHAE &&
           (source[i + 1].type == TokenType::JOSA_RO || source[i + 1].type == TokenType::JOSA_EURO) &&
           joined.literal == source[i].literal + source[i + 1].literal;
}

/// 괄호 한 쌍. 여닫는 자리는 그 앞에 있는 짝 토큰의 수로 나타내므로 원본과 결과를 견줄 수 있다
struct ParenPair
{
    size_t open = 0;
    size_t close = 0;
    std::pair<size_t, size_t> place;
};

/// @param rank rank[i]: 토큰 i 앞에 있는 짝 토큰의 수
/// @return 여는 괄호의 순서로 늘어놓은 쌍. 짝이 맞지 않으면 matched 를 false 로 바꾼다
std::vector<ParenPair> findParenPairs(const std::vector<CodeToken>& tokens, const std::vector<size_t>& rank,
                                      bool& matched)
{
    std::vector<ParenPair> pairs;
    std::vector<size_t> open;
    for (size_t i = 0; i < tokens.size(); ++i)
    {
        if (tokens[i].type == TokenType::LPAREN)
        {
            open.push_back(pairs.size());
            pairs.push_back({i, i, {rank[i], rank[i]}});
        }
        else if (tokens[i].type == TokenType::RPAREN)
        {
            if (open.empty())
            {
                matched = false;
                return pairs;
            }
            pairs[open.back()].close = i;
            pairs[open.back()].place.second = rank[i];
            open.pop_back();
        }
    }
    matched = matched && open.empty();
    return pairs;
}

/// 결과에서 주석이 들어갈 자리: 이웃한 두 토큰 사이
struct Gap
{
    std::string_view space;   ///< 두 토큰 사이에 포매터가 쓴 공백
    std::string lineIndent;   ///< 다음 토큰이 있는 줄의 들여쓰기
    bool hasPrevious = false;
    bool hasNext = false;
    bool afterOpenBrace = false;   ///< 앞 토큰이 '{'
    bool afterCloseBrace = false;  ///< 앞 토큰이 '}'
    bool beforeCloser = false;     ///< 다음 토큰이 '}', ']', ')'
    bool blankAfter = false;       ///< 마지막 주석과 다음 토큰 사이에 빈 줄이 있었는지

    /// 앞뒤 토큰이 같은 줄에 있는지
    bool insideLine() const { return hasPrevious && hasNext && space.find('\n') == std::string_view::npos; }

    /// 줄 중간을 끊었을 때 이어지는 줄의 들여쓰기. 한 단계 들여 쓰되 "}" 뒤("} 아니면 {")는 그 줄에 맞춘다
    std::string continuationIndent(const std::string& indentUnit) const
    {
        return lineIndent + (afterCloseBrace ? "" : indentUnit);
    }
};

/// 앞 코드와 같은 줄에 있던 주석을 앞 토큰의 줄에 이어 쓴다
/// @param atLineEnd 주석 뒤에서 줄이 바뀌는지. 아니면 다음 토큰이 올 자리까지 쓴다
void writeInlineComments(std::string& out, const Gap& gap, const std::vector<const SourceComment*>& comments,
                         bool atLineEnd, const std::string& indentUnit)
{
    for (const auto* comment : comments)
    {
        out += (comment->block && !atLineEnd ? " " : "  ") + comment->text;
    }
    if (!atLineEnd)
    {
        out += comments.back()->block ? " " : "\n" + gap.continuationIndent(indentUnit);
    }
}

/// 주석을 한 줄에 하나씩 쓰고, 다음 토큰이 올 자리까지 들여 쓴다
void writeOwnLineComments(std::string& out, const Gap& gap, const std::vector<const SourceComment*>& comments,
                          int previousLine, const std::string& indentUnit)
{
    std::string nextIndent = gap.insideLine() ? gap.continuationIndent(indentUnit) : gap.lineIndent;
    bool deeper = nextIndent != gap.lineIndent;
    std::string indent = nextIndent + (gap.beforeCloser && !deeper ? indentUnit : "");

    if (gap.hasPrevious)
    {
        out += "\n";
    }
    bool first = true;
    for (const auto* comment : comments)
    {
        bool separable = first ? gap.hasPrevious && !gap.afterOpenBrace : true;
        if (separable && comment->blankBefore && previousLine < comment->line)
        {
            out += "\n";
        }
        out += indent + comment->text + "\n";
        previousLine = lastLine(*comment);
        first = false;
    }
    if (gap.hasNext)
    {
        out += (gap.blankAfter ? "\n" : "") + nextIndent;
    }
}

} // namespace

ScannedSource scanSource(const std::string& source)
{
    ScannedSource scan;
    scan.code = source;
    scan.blankLines = findBlankLines(source);

    std::vector<size_t> offsets;  // 주석이 시작하는 바이트 위치
    int line = 1;
    bool codeOnLine = false;
    char quote = 0;  // 문자열 안이면 여는 따옴표
    for (size_t i = 0; i < source.size(); ++i)
    {
        char c = source[i];
        if (c == '\n')
        {
            ++line;
            codeOnLine = false;
            continue;  // 렉서처럼 줄이 바뀌어도 문자열은 이어진다
        }
        if (quote)
        {
            codeOnLine = true;
            if (c == '\\' && i + 1 < source.size() && source[i + 1] != '\n')
            {
                ++i;
            }
            else if (c == quote)
            {
                quote = 0;
            }
            continue;
        }
        char next = i + 1 < source.size() ? source[i + 1] : '\0';
        bool block = c == '/' && next == '*';
        // 렉서는 '#' 과 '//' 를 둘 다 한 줄 주석으로 건너뛴다
        if (!block && c != '#' && !(c == '/' && next == '/'))
        {
            quote = c == '"' || c == '\'' ? c : 0;
            codeOnLine = codeOnLine || std::string_view(kSpaces).find(c) == std::string_view::npos;
            continue;
        }

        size_t end = block ? source.find("*/", i + 2) : source.find('\n', i);
        SourceComment comment;
        comment.line = line;
        comment.block = block;
        comment.closed = !block || end != std::string::npos;
        comment.trailing = codeOnLine;
        end = end == std::string::npos ? source.size() : end + (block ? 2 : 0);
        comment.text = source.substr(i, end - i);
        if (block)
        {
            comment.text = withUnixLineEndings(comment.text);
        }
        else
        {
            comment.text.erase(comment.text.find_last_not_of(kSpaces) + 1);
        }
        for (size_t k = i; k < end; ++k)
        {
            if (source[k] != '\n')
            {
                scan.code[k] = ' ';
                continue;
            }
            ++line;
            codeOnLine = false;
            if (line <= static_cast<int>(scan.blankLines.size()))
            {
                scan.blankLines[static_cast<size_t>(line - 1)] = false;  // 주석 안의 빈 줄은 문장을 나누지 않는다
            }
        }
        offsets.push_back(i);
        scan.comments.push_back(std::move(comment));
        i = end - 1;
    }

    scan.tokens = readCodeTokens(source, scan.code, scan.skippedLines);
    size_t token = 0;
    for (size_t i = 0; i < scan.comments.size(); ++i)
    {
        auto& comment = scan.comments[i];
        while (token < scan.tokens.size() && scan.tokens[token].offset < offsets[i])
        {
            ++token;
        }
        comment.tokenIndex = token;
        comment.blankBefore = isBlankLine(scan.blankLines, comment.line - 1);
        comment.blankAfter = isBlankLine(scan.blankLines, lastLine(comment) + 1);
    }
    moveBlankLineBeforeModifier(scan);
    return scan;
}

TokenAlignment alignTokens(const std::vector<CodeToken>& source, const std::vector<CodeToken>& formatted)
{
    TokenAlignment result;
    std::vector<size_t>& match = result.match;
    match.assign(source.size(), TokenAlignment::kNone);
    std::vector<size_t> sourceRank(source.size());
    std::vector<size_t> formattedRank(formatted.size());

    // 1. 괄호를 뺀 토큰을 앞에서부터 맞춘다
    size_t i = 0;
    size_t j = 0;
    size_t rank = 0;
    while (i < source.size() || j < formatted.size())
    {
        bool hasSource = i < source.size();
        bool hasFormatted = j < formatted.size();
        if (hasSource && isParen(source[i]))
        {
            sourceRank[i++] = rank;
        }
        else if (hasFormatted && isParen(formatted[j]))
        {
            formattedRank[j++] = rank;
        }
        else if (hasSource && hasFormatted && sameToken(source[i], formatted[j]))
        {
            match[i++] = j++;
            ++rank;
        }
        else if (hasSource && hasFormatted && isJoinedLoopVariable(source, i, formatted[j]))
        {
            match[i++] = j;
            match[i++] = j++;
            ++rank;
        }
        else if (hasSource && isDropped(source, i))
        {
            ++i;
        }
        else if (hasFormatted && formatted[j].type == TokenType::GONGGAE)
        {
            ++j;
        }
        else
        {
            return result;
        }
    }

    // 2. 같은 토큰들을 감싼 괄호끼리 짝을 짓는다. 어느 쪽이 넣은 괄호인지는 글자만으로 알 수 없다:
    //    "함수() {}()" 를 "(함수() {})()" 로 쓰면 원본의 마지막 ")" 는 결과의 마지막 ")" 와 짝이다
    bool balanced = true;
    const auto sourcePairs = findParenPairs(source, sourceRank, balanced);
    const auto formattedPairs = findParenPairs(formatted, formattedRank, balanced);
    std::vector<bool> added(formatted.size(), false);  // 결과에만 있는 괄호
    std::multimap<std::pair<size_t, size_t>, const ParenPair*> unpaired;
    for (const auto& pair : formattedPairs)
    {
        unpaired.emplace(pair.place, &pair);
        added[pair.open] = added[pair.close] = true;
    }
    for (const auto& pair : sourcePairs)
    {
        auto found = unpaired.lower_bound(pair.place);  // 자리가 같으면 먼저 연 것부터
        if (found != unpaired.end() && found->first == pair.place)
        {
            match[pair.open] = found->second->open;
            match[pair.close] = found->second->close;
            added[found->second->open] = added[found->second->close] = false;
            unpaired.erase(found);
        }
    }
    if (!balanced)
    {
        return result;
    }

    // 3. 원본의 토큰 사이마다 결과의 자리를 정한다. 넣은 ")" 는 앞 토큰의 일부, "(" 와 '공개' 는 다음 토큰의 일부다
    size_t previous = TokenAlignment::kNone;
    for (size_t k = 0; k <= source.size(); ++k)
    {
        size_t slot = previous == TokenAlignment::kNone ? 0 : match[previous] + 1;
        while (slot < formatted.size() && added[slot] && formatted[slot].type == TokenType::RPAREN)
        {
            ++slot;
        }
        bool insideToken = k < source.size() && previous != TokenAlignment::kNone && match[k] == match[previous];
        result.slot.push_back(insideToken ? TokenAlignment::kNone : slot);
        result.previous.push_back(previous);
        if (k < source.size() && match[k] != TokenAlignment::kNone)
        {
            if (match[k] < slot && !insideToken)
            {
                return result;  // 순서가 뒤바뀐 짝은 없어야 한다
            }
            previous = k;
        }
    }
    result.matched = true;
    return result;
}

InterpolationMatch matchInterpolations(const std::string& source, const std::string& formatted)
{
    // 값이 같으면 잃은 것이 없다. 보간하지 않는 문자열(가져오기의 경로)은 언제나 같다
    if (source == formatted)
    {
        return InterpolationMatch::SAME;
    }
    const auto before = interpolations(source);
    const auto after = interpolations(formatted);
    bool same = before.size() == after.size();
    for (size_t i = 0; i < before.size(); ++i)
    {
        const ScannedSource scan = scanSource(before[i]);
        if (!scan.comments.empty())
        {
            return InterpolationMatch::HAS_COMMENT;
        }
        same = same && alignTokens(scan.tokens, scanSource(after[i]).tokens).matched;
    }
    return same ? InterpolationMatch::SAME : InterpolationMatch::DIFFERENT;
}

std::string weaveComments(const ScannedSource& source, const std::string& formatted, const std::string& indentUnit)
{
    if (source.comments.empty())
    {
        return formatted;
    }
    const auto tokens = scanSource(formatted).tokens;
    const auto alignment = alignTokens(source.tokens, tokens);
    if (!alignment.matched)
    {
        return formatted;
    }
    const auto& comments = source.comments;
    auto slotOf = [&](size_t i) { return alignment.slot[comments[i].tokenIndex]; };
    const LineIndex lines(formatted);

    std::string out;
    size_t copied = 0;
    for (size_t i = 0; i < comments.size();)
    {
        const size_t slot = slotOf(i);
        if (slot == TokenAlignment::kNone)
        {
            return formatted;
        }
        size_t last = i;
        while (last + 1 < comments.size() && slotOf(last + 1) == slot)
        {
            ++last;
        }

        Gap gap;
        gap.hasPrevious = slot > 0;
        gap.hasNext = slot < tokens.size();
        size_t begin = gap.hasPrevious ? tokens[slot - 1].end : 0;
        size_t end = gap.hasNext ? tokens[slot].offset : formatted.size();
        gap.space = std::string_view(formatted).substr(begin, end - begin);
        if (gap.hasPrevious)
        {
            gap.afterOpenBrace = tokens[slot - 1].type == TokenType::LBRACE;
            gap.afterCloseBrace = tokens[slot - 1].type == TokenType::RBRACE;
        }
        if (gap.hasNext)
        {
            TokenType type = tokens[slot].type;
            gap.beforeCloser = type == TokenType::RBRACE || type == TokenType::RBRACKET || type == TokenType::RPAREN;
            size_t lineStart = lines.startOf(tokens[slot].line);
            gap.lineIndent = formatted.substr(lineStart, formatted.find_first_not_of(" \t", lineStart) - lineStart);
            // 닫는 괄호 앞의 빈 줄은 주석이 없을 때처럼 지운다
            size_t next = comments[last].tokenIndex;
            gap.blankAfter = comments[last].blankAfter && !gap.beforeCloser && next < source.tokens.size() &&
                             source.tokens[next].line > lastLine(comments[last]);
        }

        // 결과에도 있는 앞 토큰과 같은 줄에 있던 주석은 그 토큰의 줄에 남긴다.
        // 앞의 코드가 결과에서 빠지는 토큰뿐이면("공개 /* 주석 */ 생성자") 다음 토큰을 따라간다
        std::vector<const SourceComment*> inlineComments;
        std::vector<const SourceComment*> ownLineComments;
        for (size_t k = i; k <= last; ++k)
        {
            size_t previous = alignment.previous[comments[k].tokenIndex];
            bool sameLine = ownLineComments.empty() && previous != TokenAlignment::kNone &&
                            source.tokens[previous].endLine == comments[k].line;
            (sameLine ? inlineComments : ownLineComments).push_back(&comments[k]);
        }

        out.append(formatted, copied, begin - copied);
        writeInlineComments(out, gap, inlineComments, !gap.insideLine() || !ownLineComments.empty(), indentUnit);
        if (!ownLineComments.empty())
        {
            int previousLine = inlineComments.empty() ? 0 : lastLine(*inlineComments.back());
            writeOwnLineComments(out, gap, ownLineComments, previousLine, indentUnit);
        }
        else if (!gap.insideLine())
        {
            out += gap.space;
        }
        copied = end;
        i = last + 1;
    }
    out.append(formatted, copied);
    return out;
}

} // namespace formatter
} // namespace kingsejong
