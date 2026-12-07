/**
 * @file DiagnosticsProvider.cpp
 * @brief LSP 진단 제공자 구현
 * @author KingSejong Team
 * @date 2025-11-12
 */

#include "lsp/DiagnosticsProvider.h"
#include "lsp/LspUtils.h"
#include "lexer/Lexer.h"
#include "parser/Parser.h"
#include "error/ErrorReporter.h"
#include "linter/Linter.h"
#include "module/ModuleLoader.h"
#include "lexer/JosaRecognizer.h"
#include "korean_ir/DomainSchema.h"
#include "korean_ir/KoreanIRCompiler.h"
#include <algorithm>
#include <filesystem>

namespace kingsejong {
namespace lsp {

std::vector<DiagnosticsProvider::Diagnostic> DiagnosticsProvider::provideDiagnostics(
    const DocumentManager::Document& document)
{
    return checkSyntaxErrors(document.content, document.uri);
}

namespace {

/// content 의 lineIndex(0부터) 번째 줄 텍스트
std::string lineText(const std::string& content, int lineIndex)
{
    size_t start = 0;
    for (int i = 0; i < lineIndex; ++i) {
        size_t nl = content.find('\n', start);
        if (nl == std::string::npos) return "";
        start = nl + 1;
    }
    size_t end = content.find('\n', start);
    return content.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

/// filePath 의 디렉터리부터 루트까지 올라가며 찾은 .ksjlint.json (없으면 빈 문자열)
std::string findLintConfig(const std::string& filePath)
{
    if (filePath.empty()) return "";

    std::error_code ec;
    std::filesystem::path dir = std::filesystem::path(filePath).parent_path();
    while (!dir.empty()) {
        std::filesystem::path candidate = dir / ".ksjlint.json";
        if (std::filesystem::is_regular_file(candidate, ec)) {
            return candidate.string();
        }
        if (dir == dir.root_path() || dir.parent_path() == dir) break;
        dir = dir.parent_path();
    }
    return "";
}

DiagnosticsProvider::DiagnosticSeverity toDiagnosticSeverity(linter::IssueSeverity severity)
{
    switch (severity) {
        case linter::IssueSeverity::ERROR:   return DiagnosticsProvider::DiagnosticSeverity::Error;
        case linter::IssueSeverity::WARNING: return DiagnosticsProvider::DiagnosticSeverity::Warning;
        case linter::IssueSeverity::INFO:    return DiagnosticsProvider::DiagnosticSeverity::Information;
        case linter::IssueSeverity::HINT:    return DiagnosticsProvider::DiagnosticSeverity::Hint;
    }
    return DiagnosticsProvider::DiagnosticSeverity::Warning;
}

bool isMarkdownUri(const std::string& uri)
{
    if (uri.size() < 3) {
        return false;
    }
    return uri.compare(uri.size() - 3, 3, ".md") == 0 ||
           uri.compare(uri.size() - 3, 3, ".MD") == 0;
}

DiagnosticsProvider::DiagnosticSeverity toWorkflowSeverity(const std::string& severity)
{
    if (severity == "warning") {
        return DiagnosticsProvider::DiagnosticSeverity::Warning;
    }
    if (severity == "info") {
        return DiagnosticsProvider::DiagnosticSeverity::Information;
    }
    if (severity == "hint") {
        return DiagnosticsProvider::DiagnosticSeverity::Hint;
    }
    return DiagnosticsProvider::DiagnosticSeverity::Error;
}

} // namespace

std::vector<DiagnosticsProvider::Diagnostic> DiagnosticsProvider::checkSyntaxErrors(
    const std::string& content,
    const std::string& uri)
{
    std::vector<Diagnostic> diagnostics;

    if (isMarkdownUri(uri)) {
        try {
            korean_ir::KoreanIRCompiler compiler(korean_ir::DomainSchema::loadMinimalEmbedded());
            const korean_ir::CompileResult res = compiler.compileDocument(content);

            for (const auto& d : res.diagnostics) {
                const int line = std::max(0, d.mdLine - 1);
                const std::string text = lineText(content, line);
                const int startChar = byteColumnToUtf16(text, d.mdColStart);
                const int endChar = std::max(startChar + 1, byteColumnToUtf16(text, d.mdColEnd));
                diagnostics.emplace_back(
                    line, startChar, line, endChar,
                    toWorkflowSeverity(d.severity),
                    d.message,
                    "kingsejong-workflow",
                    d.code
                );
            }

            if (res.diagnostics.empty() &&
                (res.outcome == korean_ir::CompileOutcome::AMBIGUITY_ERROR ||
                 res.outcome == korean_ir::CompileOutcome::UNKNOWN_VERB_ERROR ||
                 res.outcome == korean_ir::CompileOutcome::COMPILE_ERROR) &&
                !res.errors.empty()) {
                diagnostics.emplace_back(
                    0, 0, 0, 1,
                    DiagnosticSeverity::Error,
                    res.errors.front(),
                    "kingsejong-workflow",
                    korean_ir::outcomeToString(res.outcome)
                );
            }

            if (res.outcome == korean_ir::CompileOutcome::COMPILED && !res.ksjCode.empty()) {
                lexer::Lexer lexer(res.ksjCode);
                parser::Parser parser(lexer);
                try {
                    (void)parser.parseProgram();
                } catch (const std::exception& e) {
                    diagnostics.emplace_back(
                        0, 0, 0, 1,
                        DiagnosticSeverity::Error,
                        std::string("Parse error: ") + e.what(),
                        "kingsejong-workflow"
                    );
                }

                for (const auto& err : parser.errorDetails()) {
                    int mdLine = err.location.line;
                    int startChar = 0;
                    int endChar = 1;
                    if (const auto mapped = res.sourceMap.lookup(err.location.line); mapped.has_value()) {
                        mdLine = mapped->mdLine;
                        const std::string text = lineText(content, std::max(0, mdLine - 1));
                        startChar = byteColumnToUtf16(text, mapped->mdColStart);
                        endChar = std::max(startChar + 1, byteColumnToUtf16(text, mapped->mdColEnd));
                    } else {
                        const int fallbackLine = mdLine > 0 ? mdLine - 1 : 0;
                        startChar = byteColumnToUtf16(lineText(content, fallbackLine), err.location.column);
                        endChar = startChar + 1;
                    }
                    const int lineIdx = std::max(0, mdLine - 1);
                    diagnostics.emplace_back(
                        lineIdx, startChar, lineIdx, endChar,
                        DiagnosticSeverity::Error,
                        err.message,
                        "kingsejong-workflow"
                    );
                }
            }
        } catch (const std::exception& e) {
            diagnostics.emplace_back(
                0, 0, 0, 1,
                DiagnosticSeverity::Error,
                std::string("Workflow compile error: ") + e.what(),
                "kingsejong-workflow"
            );
        }
        return diagnostics;
    }

    try {
        // Lexer로 파싱 시도
        lexer::Lexer lexer(content);
        parser::Parser parser(lexer);

        // 전체 프로그램 파싱
        std::unique_ptr<ast::Program> program;
        try {
            program = parser.parseProgram();
        } catch (const std::exception& e) {
            // 파싱 중 예외 발생
            diagnostics.emplace_back(
                0, 0, 0, 1,
                DiagnosticSeverity::Error,
                std::string("Parse error: ") + e.what(),
                "kingsejong"
            );
        }

        // Parser 에러 수집 (파서가 기록한 토큰 위치를 LSP 좌표로 바꾼다)
        for (const auto& err : parser.errorDetails()) {
            int line = err.location.line > 0 ? err.location.line - 1 : 0;
            int character = byteColumnToUtf16(lineText(content, line), err.location.column);
            diagnostics.emplace_back(
                line, character, line, character + 1,
                DiagnosticSeverity::Error,
                err.message,
                "kingsejong"
            );
        }

        // 구문 에러가 없을 때만 린터를 돌린다 (깨진 AST 위의 린터 결과는 엉뚱한 경고가 된다)
        if (lintEnabled_ && diagnostics.empty() && program) {
            auto lintDiagnostics = checkLintIssues(program.get(), content, uri);
            diagnostics.insert(diagnostics.end(), lintDiagnostics.begin(), lintDiagnostics.end());
        }

    } catch (const std::exception& e) {
        // Lexer 예외 발생 시
        diagnostics.emplace_back(
            0, 0, 0, 1,
            DiagnosticSeverity::Error,
            std::string("Lexer error: ") + e.what(),
            "kingsejong"
        );
    }

    return diagnostics;
}

std::vector<DiagnosticsProvider::Diagnostic> DiagnosticsProvider::checkLintIssues(
    ast::Program* program,
    const std::string& content,
    const std::string& uri)
{
    std::vector<Diagnostic> diagnostics;

    try {
        const std::string filePath = uriToFilePath(uri);

        linter::Linter linter;
        linter.addDefaultRules();
        // unused-import 가 가져온 모듈 파일을 읽도록 문서 위치 기준으로 모듈을 찾는다
        // (설치된 stdlib 와 KINGSEJONG_PATH 도 본다)
        linter.setModuleResolver([](const std::string& modulePath, const std::string& fromFile) {
            module::ModuleLoader loader(".");
            return loader.resolvePath(modulePath, fromFile);
        });
        // 설정 파일이 없거나 읽지 못하면 기본 설정(모든 규칙 켜짐)으로 돈다
        const std::string configPath = findLintConfig(filePath);
        if (!configPath.empty()) {
            linter.loadConfig(configPath);
        }

        linter.analyze(program, filePath);

        for (const auto& issue : linter.issues()) {
            // 린터 위치는 파서 에러와 같은 1-based 줄·바이트 열이다
            int line = issue.line > 0 ? issue.line - 1 : 0;
            std::string text = lineText(content, line);
            int character = byteColumnToUtf16(text, issue.column);

            // 그 위치의 식별자(키워드·이름)까지 밑줄을 긋고, 식별자가 아니면 한 글자
            int endCharacter = character + 1;
            size_t byteOffset = issue.column > 0 ? static_cast<size_t>(issue.column - 1) : 0;
            std::string word = extractWordAtOffset(text, byteOffset);
            if (!word.empty() && wordStartOffset(text, byteOffset) == byteOffset) {
                endCharacter = character + utf16Length(word);
            }

            // 규칙이 가리키는 이름(변수·매개변수)이 있으면 문장 첫머리(`정수`) 대신 그 이름에 밑줄을 긋는다
            if (!issue.subject.empty()) {
                for (size_t pos = text.find(issue.subject, byteOffset); pos != std::string::npos;
                     pos = text.find(issue.subject, pos + 1)) {
                    // 이름 뒤에 조사가 붙은 단어(`i가`)도 이름 부분만 가리킨다
                    std::string found = extractWordAtOffset(text, pos);
                    bool sameWord = found == issue.subject ||
                        (found.size() > issue.subject.size() && found.compare(0, issue.subject.size(), issue.subject) == 0 &&
                         lexer::JosaRecognizer::isJosa(found.substr(issue.subject.size())));
                    if (wordStartOffset(text, pos) == pos && sameWord) {
                        character = byteColumnToUtf16(text, static_cast<int>(pos) + 1);
                        endCharacter = character + utf16Length(issue.subject);
                        break;
                    }
                }
            }

            diagnostics.emplace_back(
                line, character, line, endCharacter,
                toDiagnosticSeverity(issue.severity),
                issue.message,
                "kingsejong-lint",
                issue.ruleId
            );
        }
    } catch (const std::exception&) {
        // 린터 실패가 구문 진단까지 막지 않도록 린터 결과만 버린다
        return {};
    }

    return diagnostics;
}

} // namespace lsp
} // namespace kingsejong
