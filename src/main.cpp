/**
 * @file main.cpp
 * @brief KingSejong 언어 실행 파일
 * @author KingSejong Team
 * @date 2025-11-09
 */

#include <iostream>
#include <vector>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <cstring>
#include "repl/Repl.h"
#include "lexer/Lexer.h"
#include "parser/Parser.h"
#include "semantic/SemanticAnalyzer.h"
#include "evaluator/Evaluator.h"
#include "runtime/Environment.h"
#include "evaluator/Builtin.h"
#include "lsp/LanguageServer.h"
#include "lsp/JsonRpc.h"
#include "error/ErrorReporter.h"
#include "module/ModuleLoader.h"
#include "version/Version.h"
#include "security/SecurityManager.h"
#include "security/NetworkSecurityManager.h"
#include "bytecode/Chunk.h"
#include "bytecode/VM.h"
#include "bytecode/Compiler.h"
#include "debugger/Debugger.h"
#include "linter/Linter.h"
#include "formatter/Formatter.h"
#include "formatter/FormatterConfig.h"
#include "common/UTF8Utils.h"
#include "common/ExecutionLimits.h"
#include "korean_ir/Disambiguator.h"
#include "korean_ir/DomainSchema.h"
#include "korean_ir/KoreanIRCompiler.h"
#include "korean_ir/QualitativeRuntime.h"
#include "korean_ir/SourceMap.h"
#include <nlohmann/json.hpp>

/// 실행 파일 위치에서 유도한 모듈 검색 경로 (main 이 채운다)
static std::vector<std::string> g_moduleSearchPaths;

/**
 * @brief 실행 파일 위치를 기준으로 stdlib 를 찾을 수 있는 디렉터리를 모은다.
 *
 * build/bin/kingsejong 처럼 빌드 트리에서 실행하면 저장소 루트(../..)에 stdlib/ 가 있고,
 * 설치본은 `<prefix>/bin/kingsejong` 옆의 ../share/kingsejong 에 있다. argv[0] 이 PATH 로
 * 찾은 이름이면 디렉터리를 알 수 없으므로 아무것도 추가하지 않는다.
 */
static void collectModuleSearchPaths(const char* argv0)
{
    namespace fs = std::filesystem;
    if (!argv0 || std::string(argv0).find('/') == std::string::npos)
    {
        return;
    }
    std::error_code ec;
    fs::path exe = fs::weakly_canonical(fs::absolute(argv0, ec), ec);
    if (ec)
    {
        return;
    }
    fs::path binDir = exe.parent_path();
    for (const auto& rel : {"../share/kingsejong", "..", "../.."})
    {
        fs::path candidate = (binDir / rel).lexically_normal();
        if (fs::exists(candidate / "stdlib", ec))
        {
            g_moduleSearchPaths.push_back(candidate.string());
        }
    }
}

/**
 * @brief 소스 문자열을 파싱·분석·실행한다.
 * @param source 실행할 KingSejong 소스 코드 문자열
 * @param displayName 오류 출력과 모듈 경로 해석에 사용할 표시 이름
 * @param useVm 평가기 대신 바이트코드 VM 으로 실행할지 여부
 * @param sourceMap 워크플로우 소스 맵 (nullptr 이 아니면 오류 위치를 원본 마크다운 줄로 재매핑)
 * @return 종료 코드 (0: 성공, 1: 실패)
 */
int executeSource(
    const std::string& source,
    const std::string& displayName,
    bool useVm = false,
    const kingsejong::korean_ir::SourceMap* sourceMap = nullptr)
{
    // ErrorReporter 생성 및 기본 힌트 등록
    kingsejong::error::ErrorReporter errorReporter;
    errorReporter.registerDefaultHints();

    // 소스 코드 등록 (에러 메시지에서 사용)
    errorReporter.registerSource(displayName, source);

    try
    {
        // 2. Lexer (파일명 포함)
        kingsejong::lexer::Lexer lexer(source, displayName);

        // 3. Parser
        kingsejong::parser::Parser parser(lexer);
        auto program = parser.parseProgram();

        // 파서 에러 확인
        if (!parser.errors().empty())
        {
            // 위치가 있는 에러는 파일:줄:열 로 보여 준다
            for (const auto& err : parser.errorDetails())
            {
                std::string message = err.message;
                if (err.location.isValid())
                {
                    // 렉서의 열은 바이트 단위라 사람이 읽는 위치는 글자 단위로 바꾼다
                    int column = kingsejong::common::charColumnInSource(source, err.location.line, err.location.column);
                    int reportedLine = err.location.line;
                    if (sourceMap != nullptr)
                    {
                        if (const auto mapped = sourceMap->lookup(err.location.line); mapped.has_value())
                        {
                            reportedLine = mapped->mdLine;
                        }
                    }
                    message = displayName + ":" + std::to_string(reportedLine) + ":" +
                              std::to_string(column) + ": " + message;
                }
                else if (sourceMap != nullptr)
                {
                    message = sourceMap->remapDiagnostic(message, displayName);
                }
                auto error = kingsejong::error::ParserError(message);
                errorReporter.report(error);
            }
            return 1;
        }

        // 4. ModuleLoader 생성 및 설정 (의미 분석기도 모듈 경로를 알아야 한다)
        auto moduleLoader = std::make_shared<kingsejong::module::ModuleLoader>(".");
        for (const auto& dir : g_moduleSearchPaths)
        {
            moduleLoader->addSearchPath(dir);
        }

        // 5. Semantic Analyzer (의미 분석). 가져온 모듈의 이름을 알도록 경로 해석기를 넘긴다
        kingsejong::semantic::SemanticAnalyzer semanticAnalyzer;
        semanticAnalyzer.setModuleResolver(
            [&moduleLoader](const std::string& modulePath, const std::string& fromFile) {
                return moduleLoader->resolvePath(modulePath, fromFile);
            });
        bool semanticOk = semanticAnalyzer.analyze(program.get());

        // Semantic 에러 확인
        if (!semanticOk || !semanticAnalyzer.errors().empty())
        {
            for (auto err : semanticAnalyzer.errors())
            {
                err.column = kingsejong::common::charColumnInSource(source, err.line, err.column);
                std::string msg = err.toString();
                if (sourceMap != nullptr)
                {
                    if (err.filename.empty() && err.line > 0)
                    {
                        if (const auto mapped = sourceMap->lookup(err.line); mapped.has_value())
                        {
                            msg = displayName + ":" + std::to_string(mapped->mdLine) + ":" +
                                  std::to_string(err.column) + ": " + err.message;
                        }
                    }
                    else
                    {
                        msg = sourceMap->remapDiagnostic(msg, displayName);
                    }
                }
                std::cerr << "Semantic Error: " << msg << "\n";
            }
            return 1;
        }

        // 5. 환경 생성
        auto env = std::make_shared<kingsejong::evaluator::Environment>();


        // 6.5 --vm: 바이트코드 컴파일러와 VM 으로 실행. 값·변수 규칙을 평가기와 공유한다.
        if (useVm)
        {
            kingsejong::bytecode::Chunk chunk;
            kingsejong::bytecode::Compiler compiler;
            if (!compiler.compile(program.get(), &chunk))
            {
                std::cerr << "에러: 바이트코드 컴파일에 실패했습니다.\n";
                for (const auto& message : compiler.errors())
                {
                    const std::string remapped = sourceMap != nullptr
                        ? sourceMap->remapDiagnostic(message, displayName)
                        : message;
                    std::cerr << "  " << remapped << "\n";
                }
                return 1;
            }
            kingsejong::bytecode::VM vm;
            vm.setModuleLoader(moduleLoader.get());
            auto result = vm.run(&chunk);
            if (result != kingsejong::bytecode::VMResult::OK && result != kingsejong::bytecode::VMResult::HALT)
            {
                // 잡히지 않은 에러는 평가기와 같은 리포터로 출력한다 (오류 위치·소스 문맥·호출 스택)
                if (vm.lastError())
                {
                    if (sourceMap != nullptr)
                    {
                        std::ostringstream oss;
                        errorReporter.report(*vm.lastError(), oss);
                        std::cerr << sourceMap->remapDiagnostic(oss.str(), displayName);
                    }
                    else
                    {
                        errorReporter.report(*vm.lastError());
                    }
                }
                return 1;
            }
            return 0;
        }

        // 7. Evaluator. 환경을 넘겨주어 평가기가 유일한 소유자가 되게 한다:
        // 그래야 소멸할 때 전역 함수·클래스가 만든 함수-환경 순환 참조를 끊을 수 있다.
        kingsejong::evaluator::Evaluator evaluator(std::move(env));
        evaluator.setModuleLoader(moduleLoader.get());
        evaluator.evalProgram(program.get());

        return 0;
    }
    catch (const kingsejong::error::KingSejongError& e)
    {
        // KingSejong 에러는 ErrorReporter로 출력
        if (sourceMap != nullptr)
        {
            std::ostringstream oss;
            errorReporter.report(e, oss);
            std::cerr << sourceMap->remapDiagnostic(oss.str(), displayName);
        }
        else
        {
            errorReporter.report(e);
        }
        return 1;
    }
    catch (const std::exception& e)
    {
        // 기타 예외는 RuntimeError로 변환
        std::string msg = e.what();
        if (sourceMap != nullptr)
        {
            msg = sourceMap->remapDiagnostic(msg, displayName);
        }
        auto error = kingsejong::error::RuntimeError(msg);
        errorReporter.report(error);
        return 1;
    }
}

/**
 * @brief 파일을 읽고 실행
 * @param filename 실행할 파일 경로
 * @param useVm 평가기 대신 바이트코드 VM 으로 실행할지
 * @return 종료 코드 (0: 성공, 1: 실패)
 */
int executeFile(const std::string& filename, bool useVm = false)
{
    // 1. 파일 읽기
    std::ifstream file(filename);
    if (!file.is_open())
    {
        std::cerr << "에러: 파일을 찾을 수 없습니다: " << filename << "\n";
        return 1;
    }

    std::stringstream buffer;
    buffer << file.rdbuf();
    std::string source = buffer.str();
    file.close();

    return executeSource(source, filename, useVm);
}

/**
 * @brief LSP 서버 모드 실행
 * @return 종료 코드 (0: 성공, 1: 실패)
 */
int runLspServer()
{
    using namespace kingsejong::lsp;

    try
    {
        LanguageServer server;
        JsonRpc jsonRpc;

        // stdin에서 메시지를 읽고 stdout으로 응답 전송
        while (true)
        {
            try
            {
                // JSON-RPC 메시지 읽기 (Content-Length 헤더 포함)
                auto request = jsonRpc.readMessage(std::cin);

                // 요청 처리
                auto response = server.handleRequest(request);

                // 응답 전송 (notification이면 빈 응답)
                if (!response.is_null())
                {
                    jsonRpc.writeMessage(std::cout, response);
                }

                // 처리 중 쌓인 서버 알림 (publishDiagnostics 등) 전송
                for (const auto& notification : server.takePendingNotifications())
                {
                    jsonRpc.writeMessage(std::cout, notification);
                }

                // exit 메서드 처리 시 종료
                if (request.contains("method") && request["method"] == "exit")
                {
                    break;
                }
            }
            catch (const std::exception& e)
            {
                // 메시지 파싱 실패 시 에러 응답
                std::cerr << "LSP Error: " << e.what() << "\n";
                // EOF 또는 치명적 에러 시 종료
                if (std::cin.eof())
                {
                    break;
                }
            }
        }

        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << "LSP Server Error: " << e.what() << "\n";
        return 1;
    }
}

/**
 * @brief 파일 하나를 포맷한다
 * @param filename 파일 경로
 * @param configFile 설정 파일 경로 (비어 있으면 현재 디렉터리의 .ksjfmtrc 를 찾는다)
 * @param check 참이면 파일을 고치지 않고 포맷이 필요한지만 본다
 * @return 0: 이미 포맷됨 또는 포맷 완료, 1: 실패, 2: (check) 포맷이 필요함
 */
int formatFile(const std::string& filename, const std::string& configFile, bool check)
{
    try
    {
        // 1. 파일 읽기
        std::ifstream file(filename);
        if (!file.is_open())
        {
            std::cerr << "에러: 파일을 찾을 수 없습니다: " << filename << "\n";
            return 1;
        }

        std::stringstream buffer;
        buffer << file.rdbuf();
        std::string source = buffer.str();
        file.close();

        // 2. Lexer & Parser
        kingsejong::lexer::Lexer lexer(source, filename);
        kingsejong::parser::Parser parser(lexer);
        auto program = parser.parseProgram();

        if (!parser.errors().empty())
        {
            std::cerr << "파싱 에러 (" << filename << "):\n";
            for (const auto& err : parser.errors())
            {
                std::cerr << "  " << err << "\n";
            }
            return 1;
        }

        // 3. Formatter 설정
        kingsejong::formatter::Formatter formatter;

        // 설정 파일이 지정되었으면 로드
        if (!configFile.empty())
        {
            if (!formatter.loadConfig(configFile))
            {
                std::cerr << "경고: 설정 파일을 로드할 수 없습니다: " << configFile << "\n";
                std::cerr << "기본 설정을 사용합니다.\n";
            }
        }
        else
        {
            // .ksjfmtrc 파일 자동 검색
            formatter.loadConfigFromCurrentDir();
        }

        // 4. 포맷팅 실행 (원본을 주어 주석과 빈 줄을 보존한다)
        std::string formatted = formatter.format(program.get(), source);

        // 포매터가 다루지 못한 노드가 있으면 원본을 건드리지 않는다.
        // 그대로 쓰면 그 노드의 코드가 파일에서 사라진다.
        if (formatter.hasUnsupportedNodes())
        {
            std::cerr << "에러: 포매터가 아직 지원하지 않는 구문이 있어 파일을 수정하지 않았습니다: " << filename << "\n";
            for (const auto& node : formatter.unsupportedNodes())
            {
                std::cerr << "  - " << node << "\n";
            }
            return 1;
        }

        // 5. 결과가 원본과 같은 프로그램·같은 주석인지 확인한다. 다르면 포매터의 결함이므로 원본을 두고 알린다
        std::string reason;
        if (!kingsejong::formatter::Formatter::verify(program.get(), source, formatted, reason))
        {
            std::cerr << "에러: " << reason << ". 파일을 수정하지 않았습니다: " << filename << "\n";
            return 1;
        }

        // --check: 파일은 그대로 두고 포맷이 필요한지만 알린다
        if (check)
        {
            if (formatted == source)
            {
                return 0;
            }
            std::cout << "포맷 필요: " << filename << "\n";
            return 2;
        }

        // 6. 파일에 쓰기 (원본 덮어쓰기)
        std::ofstream outFile(filename);
        if (!outFile.is_open())
        {
            std::cerr << "에러: 파일을 쓸 수 없습니다: " << filename << "\n";
            return 1;
        }

        outFile << formatted;
        outFile.close();

        std::cout << "포맷팅 완료: " << filename << "\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << "에러 (" << filename << "): " << e.what() << "\n";
        return 1;
    }
}

namespace {

bool readBinaryFile(const std::string& path, std::string& out)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    if (fs::is_directory(path, ec))
    {
        return false;
    }
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open())
    {
        return false;
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    if (ifs.bad())
    {
        return false;
    }
    out = oss.str();
    return true;
}

std::string resolveDefaultSchemaPath()
{
    namespace fs = std::filesystem;
    std::error_code ec;

    // 1. Official stdlib/korean_ir/schema.json in current working directory
    {
        const fs::path candidate = fs::path("stdlib") / "korean_ir" / "schema.json";
        if (fs::is_regular_file(candidate, ec))
        {
            return candidate.string();
        }
        ec.clear();
    }

    // 2. Official stdlib/korean_ir/schema.json in g_moduleSearchPaths
    for (const auto& dir : g_moduleSearchPaths)
    {
        const fs::path candidate = fs::path(dir) / "stdlib" / "korean_ir" / "schema.json";
        if (fs::is_regular_file(candidate, ec))
        {
            return candidate.string();
        }
        ec.clear();
    }

    // 3. Installed stdlib directory
#ifdef KINGSEJONG_STDLIB_DIR
    {
        const std::vector<fs::path> installCandidates = {
            fs::path(KINGSEJONG_STDLIB_DIR) / "stdlib" / "korean_ir" / "schema.json",
            fs::path(KINGSEJONG_STDLIB_DIR) / "korean_ir" / "schema.json",
        };
        for (const auto& candidate : installCandidates)
        {
            if (fs::is_regular_file(candidate, ec))
            {
                return candidate.string();
            }
            ec.clear();
        }
    }
#endif

    // 4. Backward-compatible fallbacks
    const std::vector<fs::path> directFallbacks = {
        fs::path("schema.json"),
        fs::path("scripts") / "korean_ir_spike" / "schema.json",
    };
    for (const auto& candidate : directFallbacks)
    {
        if (fs::is_regular_file(candidate, ec))
        {
            return candidate.string();
        }
        ec.clear();
    }

    for (const auto& dir : g_moduleSearchPaths)
    {
        const fs::path base(dir);
        const std::vector<fs::path> searchFallbacks = {
            base / "scripts" / "korean_ir_spike" / "schema.json",
            base / "schema.json",
        };
        for (const auto& candidate : searchFallbacks)
        {
            if (fs::is_regular_file(candidate, ec))
            {
                return candidate.string();
            }
            ec.clear();
        }
    }
    return {};
}

bool endsWithMarkdownExtension(const std::string& filename)
{
    if (filename.size() < 3)
    {
        return false;
    }
    return filename.compare(filename.size() - 3, 3, ".md") == 0 ||
           filename.compare(filename.size() - 3, 3, ".MD") == 0;
}

int formatMarkdownFix(const std::string& filename, const std::string& schemaPath, bool check)
{
    using kingsejong::korean_ir::DomainSchema;
    using kingsejong::korean_ir::TypoCorrector;

    DomainSchema schema;
    if (!schemaPath.empty())
    {
        try
        {
            schema = DomainSchema::loadFromFile(schemaPath);
        }
        catch (const std::exception& e)
        {
            std::cerr << "에러: 도메인 스키마 로드에 실패했습니다 (" << schemaPath << "): " << e.what() << "\n";
            return 1;
        }
    }
    else
    {
        const std::string resolved = resolveDefaultSchemaPath();
        if (!resolved.empty())
        {
            try
            {
                schema = DomainSchema::loadFromFile(resolved);
            }
            catch (const std::exception&)
            {
                schema = DomainSchema::loadMinimalEmbedded();
            }
        }
        else
        {
            schema = DomainSchema::loadMinimalEmbedded();
        }
    }

    std::string source;
    if (!readBinaryFile(filename, source))
    {
        std::cerr << "에러: 파일을 찾을 수 없습니다: " << filename << "\n";
        return 1;
    }

    const auto result = TypoCorrector::fixDocument(source, schema);
    for (const auto& warning : result.warnings)
    {
        std::cerr << warning << "\n";
    }
    for (const auto& notice : result.notices)
    {
        std::cout << notice << "\n";
    }

    if (check)
    {
        return result.appliedFixes > 0 ? 1 : 0;
    }

    if (result.appliedFixes > 0)
    {
        std::ofstream outFile(filename, std::ios::binary | std::ios::trunc);
        if (!outFile.is_open())
        {
            std::cerr << "에러: 파일을 쓸 수 없습니다: " << filename << "\n";
            return 1;
        }
        outFile << result.fixedDocument;
        outFile.flush();
        if (!outFile.good())
        {
            std::cerr << "에러: 파일 쓰기에 실패했습니다: " << filename << "\n";
            return 1;
        }
    }
    return 0;
}

} // namespace

/**
 * @brief 코드 포맷팅 실행
 * @param argc 인자 개수
 * @param argv 인자 배열
 * @return 종료 코드 (0: 성공, 1: 실패 또는 --check 에서 포맷이 필요한 파일이 있음)
 */
int runFormatter(int argc, char* argv[])
{
    std::vector<std::string> filenames;
    std::string configFile;
    std::string schemaPath;
    bool check = false;
    bool fix = false;

    // 인자 파싱
    for (int i = 2; i < argc; ++i)
    {
        std::string arg = argv[i];

        if (arg == "--config" && i + 1 < argc)
        {
            configFile = argv[++i];
        }
        else if (arg == "--schema")
        {
            if (i + 1 >= argc)
            {
                std::cerr << "에러: --schema 뒤에 스키마 파일 경로가 필요합니다.\n";
                return 1;
            }
            schemaPath = argv[++i];
        }
        else if (arg == "--check")
        {
            check = true;
        }
        else if (arg == "--fix")
        {
            fix = true;
        }
        else if (!arg.empty() && arg[0] == '-')
        {
            std::cerr << "에러: 알 수 없는 옵션: " << arg << "\n";
            std::cerr << "사용법: kingsejong fmt [--check] [--fix] [--schema 스키마파일] [--config 설정파일] 파일명...\n";
            return 1;
        }
        else
        {
            filenames.push_back(arg);
        }
    }

    if (filenames.empty())
    {
        std::cerr << "에러: 포맷팅할 파일을 지정해주세요.\n";
        std::cerr << "사용법: kingsejong fmt [--check] [--fix] [--schema 스키마파일] [--config 설정파일] 파일명...\n";
        return 1;
    }

    // 한 파일이 실패해도 나머지 파일은 계속 처리하고, 하나라도 실패하거나 포맷이 필요하면 1 로 끝난다
    bool failed = false;
    for (const auto& filename : filenames)
    {
        const int rc = (fix && endsWithMarkdownExtension(filename))
            ? formatMarkdownFix(filename, schemaPath, check)
            : formatFile(filename, configFile, check);
        if (rc != 0)
        {
            failed = true;
        }
    }
    return failed ? 1 : 0;
}

/**
 * @brief 린터 실행: kingsejong lint [--config 설정파일] 파일.ksj ...
 * @return 0 (오류 등급 이슈 없음) / 1 (오류 또는 실패)
 */
int runLinter(int argc, char* argv[])
{
    std::vector<std::string> files;
    std::string configFile;

    for (int i = 2; i < argc; ++i)
    {
        std::string arg = argv[i];
        if (arg == "--config" && i + 1 < argc)
        {
            configFile = argv[++i];
        }
        else if (!arg.empty() && arg[0] != '-')
        {
            files.push_back(arg);
        }
        else
        {
            std::cerr << "에러: 알 수 없는 옵션입니다: " << arg << "\n";
            return 1;
        }
    }

    if (files.empty())
    {
        std::cerr << "에러: 검사할 파일을 지정해주세요.\n";
        std::cerr << "사용법: kingsejong lint [--config 설정파일] 파일명.ksj ...\n";
        return 1;
    }

    size_t totalErrors = 0;
    size_t totalWarnings = 0;
    bool failed = false;

    for (const auto& filename : files)
    {
        std::ifstream file(filename);
        if (!file.is_open())
        {
            std::cerr << "에러: 파일을 찾을 수 없습니다: " << filename << "\n";
            failed = true;
            continue;
        }
        std::stringstream buffer;
        buffer << file.rdbuf();
        const std::string source = buffer.str();

        kingsejong::lexer::Lexer lexer(source, filename);
        kingsejong::parser::Parser parser(lexer);
        auto program = parser.parseProgram();
        if (!parser.errors().empty())
        {
            for (const auto& err : parser.errorDetails())
            {
                std::cerr << filename << ":" << err.location.line << ":"
                          << kingsejong::common::charColumnInSource(source, err.location.line, err.location.column)
                          << ": 구문 오류: " << err.message << "\n";
            }
            failed = true;
            continue;
        }

        kingsejong::linter::Linter linter;
        linter.addDefaultRules();
        // unused-import 가 가져온 모듈 파일을 읽어 정의된 이름을 알도록 실행할 때와 같은 경로로 찾는다
        auto lintModuleLoader = std::make_shared<kingsejong::module::ModuleLoader>(".");
        for (const auto& dir : g_moduleSearchPaths)
        {
            lintModuleLoader->addSearchPath(dir);
        }
        linter.setModuleResolver([lintModuleLoader](const std::string& modulePath, const std::string& fromFile) {
            return lintModuleLoader->resolvePath(modulePath, fromFile);
        });
        if (!configFile.empty())
        {
            if (!linter.loadConfig(configFile))
            {
                std::cerr << "경고: 설정 파일을 로드할 수 없습니다: " << configFile << "\n";
            }
        }
        else
        {
            linter.loadConfigFromCurrentDir();
        }

        linter.analyze(program.get(), filename);
        for (auto issue : linter.issues())
        {
            issue.column = kingsejong::common::charColumnInSource(source, issue.line, issue.column);
            std::cout << issue.toString() << "\n";
        }
        totalErrors += linter.errorCount();
        totalWarnings += linter.warningCount();
    }

    std::cout << "검사 완료: 파일 " << files.size() << "개, 오류 " << totalErrors
              << "개, 경고 " << totalWarnings << "개\n";
    return (failed || totalErrors > 0) ? 1 : 0;
}

/**
 * @brief 디버거 모드: kingsejong --debug 파일.ksj
 *
 * 프로그램을 파싱한 뒤 디버거 프롬프트를 띄운다. break 로 중단점을 걸고 run 으로
 * 시작하면 평가기가 문장마다 디버거에 알리고, 중단점·step 에서 프롬프트로 돌아온다.
 */
int runDebugger(const std::string& filename)
{
    std::ifstream file(filename);
    if (!file.is_open())
    {
        std::cerr << "에러: 파일을 찾을 수 없습니다: " << filename << "\n";
        return 1;
    }
    std::stringstream buffer;
    buffer << file.rdbuf();
    const std::string source = buffer.str();

    kingsejong::lexer::Lexer lexer(source, filename);
    kingsejong::parser::Parser parser(lexer);
    auto program = parser.parseProgram();
    if (!parser.errors().empty())
    {
        for (const auto& err : parser.errorDetails())
        {
            std::cerr << filename << ":" << err.location.line << ":"
                          << kingsejong::common::charColumnInSource(source, err.location.line, err.location.column)
                      << ": 구문 오류: " << err.message << "\n";
        }
        return 1;
    }

    auto env = std::make_shared<kingsejong::evaluator::Environment>();
    kingsejong::module::ModuleLoader moduleLoader(".");
    for (const auto& dir : g_moduleSearchPaths)
    {
        moduleLoader.addSearchPath(dir);
    }

    kingsejong::debugger::Debugger debugger;
    debugger.setAttached(true);
    debugger.getSourceViewer().loadFile(filename);

    std::cout << "KingSejong 디버거. 중단점: break " << filename << ":<줄>, 시작: run, 도움말: help\n";
    debugger.repl(program.get(), env);
    if (debugger.quitRequested())
    {
        return 0;
    }

    // 환경의 마지막 핸들을 평가기에 넘겨 소멸 시 순환 참조를 끊게 한다.
    kingsejong::evaluator::Evaluator evaluator(std::move(env));
    evaluator.setModuleLoader(&moduleLoader);
    evaluator.setObserver(&debugger);
    try
    {
        evaluator.evalProgram(program.get());
        std::cout << "\n프로그램이 끝났습니다.\n";
    }
    catch (const kingsejong::debugger::DebuggerExit&)
    {
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << "에러: " << e.what() << "\n";
        return 1;
    }
    return 0;
}

/**
 * @brief 도움말 출력
 */
void printHelp()
{
    std::cout << "사용법: kingsejong [옵션] [파일명] [인자...]\n";
    std::cout << "\n";
    std::cout << "옵션:\n";
    std::cout << "  -h, --help          이 도움말 메시지 출력\n";
    std::cout << "  -v, --version       버전 정보 출력\n";
    std::cout << "  --lsp               LSP 서버 모드로 실행\n";
    std::cout << "  --debug             디버거 모드로 파일 실행 (break/run/step/next/continue/print/backtrace)\n";
    std::cout << "  --vm                바이트코드 VM 으로 실행 (평가기와 같은 결과, 함수 호출이 많은 코드에서 빠름)\n";
    std::cout << "  --sandbox           샌드박스 모드: 현재 디렉터리와 --allow-path 경로만 파일 접근 허용\n";
    std::cout << "  --untrusted         비신뢰 모드: 시스템 경로(/etc, /sys, /proc ...) 접근 차단\n";
    std::cout << "  --allow-path 경로   샌드박스에서 추가로 허용할 경로 (여러 번 지정 가능)\n";
    std::cout << "  --max-time 초       실행 시간 한도 (기본: 파일 실행은 없음, --sandbox·--untrusted·REPL 은 5초)\n";
    std::cout << "\n";
    std::cout << "서브커맨드:\n";
    std::cout << "  fmt             코드 포맷팅\n";
    std::cout << "  lint            코드 검사 (규칙 12개, .ksjlint.json 으로 설정)\n";
    std::cout << "  workflow        한국어 마크다운 절차 컴파일·실행\n";
    std::cout << "\n";
    std::cout << "사용 예시:\n";
    std::cout << "  kingsejong                    REPL 모드로 실행\n";
    std::cout << "  kingsejong 파일.ksj            파일 실행\n";
    std::cout << "  kingsejong 파일.ksj a b        인자를 넘겨 실행 (명령줄_인자() 로 읽는다)\n";
    std::cout << "  kingsejong 파일.ksj -- -n      '-' 로 시작하는 인자는 -- 뒤에 쓴다\n";
    std::cout << "  kingsejong --sandbox 파일.ksj  샌드박스에서 파일 실행\n";
    std::cout << "  kingsejong --version          버전 정보 출력\n";
    std::cout << "  kingsejong --lsp              LSP 서버 모드\n";
    std::cout << "  kingsejong fmt 파일.ksj        코드 포맷팅\n";
    std::cout << "  kingsejong fmt --config .ksjfmt.json 파일.ksj\n";
    std::cout << "  kingsejong fmt --check a.ksj b.ksj  포맷이 필요한 파일만 알린다 (고치지 않음, 있으면 종료 코드 1)\n";
    std::cout << "  kingsejong lint 파일.ksj       코드 검사\n";
    std::cout << "  kingsejong --debug 파일.ksj    디버거로 실행\n";
}

/**
 * @brief 명령행에서 받은 보안 옵션을 SecurityManager 에 적용한다.
 * @param mode "" (기본, TRUSTED) | "sandbox" | "untrusted"
 * @param allowPaths --allow-path 로 받은 경로들
 *
 * 기본값은 TRUSTED 다. 플래그가 없으면 기존 동작과 같다.
 */
void applySecurityOptions(const std::string& mode, const std::vector<std::string>& allowPaths)
{
    using kingsejong::security::SecurityManager;
    using kingsejong::security::SecurityMode;

    if (mode == "sandbox")
    {
        SecurityManager::setMode(SecurityMode::SANDBOX);
        // 스크립트가 자기 디렉터리의 파일은 다룰 수 있어야 쓸모가 있다.
        SecurityManager::allowPath(std::filesystem::current_path().string());
    }
    else if (mode == "untrusted")
    {
        SecurityManager::setMode(SecurityMode::UNTRUSTED);
    }
    for (const auto& path : allowPaths)
    {
        SecurityManager::allowPath(path);
    }
}

/**
 * @brief "30" 같은 1 이상의 정수 초를 읽는다. 다른 글자가 섞이거나 너무 크면 false
 */
bool parsePositiveSeconds(const std::string& text, long long& seconds)
{
    if (text.empty() || text.size() > 9 ||
        text.find_first_not_of("0123456789") != std::string::npos)
    {
        return false;
    }
    seconds = std::stoll(text);
    return seconds > 0;
}

/**
 * @brief 평가기·VM 의 실행 한도를 정한다.
 * @param runsFile 파일을 실행하는가 (아니면 REPL)
 * @param securityMode "" | "sandbox" | "untrusted"
 * @param maxTimeSeconds --max-time 값 (없으면 -1)
 *
 * 파일 실행은 한도가 없다(다른 언어처럼 끝날 때까지 돈다). 신뢰하지 않는 코드를 돌리는 --sandbox·--untrusted 와
 * 무한 루프가 세션을 멈추게 하는 REPL 은 기본 한도(평가 1000만 번 / VM 명령 1억 개 / 5초)를 쓴다.
 * --max-time 은 어느 쪽이든 시간 한도만 바꾼다.
 */
void applyExecutionLimits(bool runsFile, const std::string& securityMode, long long maxTimeSeconds)
{
    using kingsejong::common::ExecutionLimits;
    if (runsFile && securityMode.empty())
    {
        ExecutionLimits::current() = ExecutionLimits::unlimited();
    }
    if (maxTimeSeconds > 0)
    {
        ExecutionLimits::current().maxTime = std::chrono::seconds(maxTimeSeconds);
    }
}

namespace {

void printWorkflowHelp()
{
    std::cout << "사용법: kingsejong workflow [옵션] <파일.md> [인자...]\n";
    std::cout << "\n";
    std::cout << "옵션:\n";
    std::cout << "  -h, --help                          이 도움말 메시지 출력\n";
    std::cout << "  --schema 경로                       도메인 스키마 JSON 파일 경로 지정\n";
    std::cout << "  --emit-ksj                          컴파일된 KingSejong 코드를 실행하지 않고 출력\n";
    std::cout << "  --emit-sourcemap 경로               컴파일 성공 시 KSJ-Markdown 소스맵 JSON 저장\n";
    std::cout << "  --trace-workflow                    조건 미충족 시 결정적 경고 로그 훅 삽입\n";
    std::cout << "  --lock 경로                         SHA-256 결정적 잠금 파일 생성\n";
    std::cout << "  --verify-lock 경로                  원본 SHA-256 을 잠금 파일과 검증한 뒤 실행\n";
    std::cout << "  --disambiguate                      모호성 오류 시 후보 JSON 을 stdout 에 출력\n";
    std::cout << "  --approve-candidate ID              모호성 후보 ID 를 승인하여 --lock 에 저장\n";
    std::cout << "  --allow-qualitative                 Layer 3 비결정적 판단(`판단한다`) 실행 허용\n";
    std::cout << "  --mock-qualitative                  오프라인 MockQualitativeProvider 활성화\n";
    std::cout << "  --mock-qualitative-result 값        모의 판단 기본 결과 (참|거짓|true|false)\n";
    std::cout << "  --mock-qualitative-fail 문자열      해당 부분 문자열 포함 프롬프트에서 모의 실패 유발\n";
    std::cout << "  --max-qualitative-calls N           실행당 최대 `판단한다` 호출 횟수 (0 이상 정수)\n";
    std::cout << "  --allow-domain 도메인               허용할 외부 판단 도메인 추가 (여러 번 지정 가능)\n";
    std::cout << "  --qualitative-url URL               외부 판단 공급자 URL 지정\n";
    std::cout << "  --qualitative-snapshot 경로         실패 스냅샷 JSON 저장 경로 지정\n";
    std::cout << "  --vm                                바이트코드 VM 으로 실행\n";
    std::cout << "  --sandbox                           샌드박스 모드 적용\n";
    std::cout << "  --untrusted                         비신뢰 모드 적용\n";
    std::cout << "  --allow-path 경로                   샌드박스 추가 허용 경로 (여러 번 지정 가능)\n";
    std::cout << "  --max-time 초                       실행 시간 한도 (1 이상의 정수 초)\n";
}

bool parseNonNegativeInt(const std::string& text, int& outValue)
{
    if (text.empty() || text.size() > 9 ||
        text.find_first_not_of("0123456789") != std::string::npos)
    {
        return false;
    }
    const long long parsed = std::stoll(text);
    if (parsed < 0 || parsed > 1000000000LL)
    {
        return false;
    }
    outValue = static_cast<int>(parsed);
    return true;
}

bool parseMockVerdict(const std::string& text, bool& outVerdict)
{
    if (text == "참" || text == "true")
    {
        outVerdict = true;
        return true;
    }
    if (text == "거짓" || text == "false")
    {
        outVerdict = false;
        return true;
    }
    return false;
}

bool writeLockFile(const std::string& path, const kingsejong::korean_ir::LockEntry& entry)
{
    std::ofstream lockOut(path, std::ios::binary | std::ios::trunc);
    if (!lockOut.is_open())
    {
        std::cerr << "에러: 잠금 파일을 쓸 수 없습니다: " << path << "\n";
        return false;
    }
    lockOut << kingsejong::korean_ir::lockEntryToJson(entry).dump(2) << "\n";
    lockOut.flush();
    if (!lockOut.good())
    {
        std::cerr << "에러: 잠금 파일 쓰기에 실패했습니다: " << path << "\n";
        return false;
    }
    return true;
}

void applyWorkflowConstraints(const std::vector<kingsejong::korean_ir::WorkflowConstraint>& constraints)
{
    using kingsejong::security::NetworkSecurityManager;
    using kingsejong::security::SecurityManager;

    const auto setAllReadOnly = []() {
        std::error_code ec;
        const auto cwd = std::filesystem::current_path(ec);
        if (!ec)
        {
            const std::string rootStr = cwd.root_path().string();
            if (!rootStr.empty())
            {
                SecurityManager::setReadOnly(rootStr);
            }
            SecurityManager::setReadOnly(cwd.string());
        }
        else
        {
            SecurityManager::setReadOnly("/");
        }
    };

    for (const auto& c : constraints)
    {
        if (c.kind == "deny_file_write")
        {
            if (!c.target.empty() && c.target != "*")
            {
                SecurityManager::setReadOnly(c.target);
            }
            else
            {
                setAllReadOnly();
            }
        }
        else if (c.kind == "deny_file_delete")
        {
            if (!c.target.empty() && c.target != "*")
            {
                SecurityManager::blockPath(c.target);
            }
            else
            {
                setAllReadOnly();
            }
        }
        else if (c.kind == "deny_file_path")
        {
            if (!c.target.empty() && c.target != "*")
            {
                SecurityManager::blockPath(c.target);
            }
            else
            {
                SecurityManager::blockPath("/");
            }
        }
        else if (c.kind == "deny_network")
        {
            if (c.target.empty() || c.target == "*")
            {
                NetworkSecurityManager::setRateLimit(-1);
            }
            else
            {
                NetworkSecurityManager::blockDomain(c.target);
            }
        }
    }
}

void configureQualitativeRuntime(
    bool allowQualitative,
    bool useMockQualitative,
    bool mockVerdict,
    const std::string& mockFailSubstr,
    int maxQualitativeCalls,
    const std::vector<std::string>& allowedDomains,
    const std::string& providerUrl,
    const std::string& snapshotOutputPath)
{
    using kingsejong::korean_ir::MockQualitativeProvider;
    using kingsejong::korean_ir::QualitativePolicy;
    using kingsejong::korean_ir::QualitativeProvider;
    using kingsejong::korean_ir::QualitativeRuntime;

    QualitativePolicy policy;
    policy.allowed = allowQualitative;
    policy.maxCallsPerRun = maxQualitativeCalls;
    policy.allowedDomains = allowedDomains;
    policy.providerUrl = providerUrl;
    policy.snapshotOutputPath = snapshotOutputPath;

    std::shared_ptr<QualitativeProvider> provider;
    if (useMockQualitative || (allowQualitative && providerUrl.empty()))
    {
        provider = std::make_shared<MockQualitativeProvider>(
            mockVerdict,
            std::map<std::string, bool>{},
            mockFailSubstr);
    }
    QualitativeRuntime::installBuiltin(std::move(policy), std::move(provider));
}

} // namespace

/**
 * @brief 한국어 마크다운 절차 워크플로우를 컴파일·검증·실행한다.
 * @param argc 인자 개수
 * @param argv 인자 배열 (`argv[1]` 은 `"workflow"`)
 * @return 종료 코드 (0: 성공, 1: 실패)
 */
int runWorkflow(int argc, char* argv[])
{
    using kingsejong::korean_ir::CompileOutcome;
    using kingsejong::korean_ir::CompileResult;
    using kingsejong::korean_ir::Disambiguator;
    using kingsejong::korean_ir::DomainSchema;
    using kingsejong::korean_ir::KoreanIRCompiler;
    using kingsejong::korean_ir::QualitativeRuntime;
    using kingsejong::korean_ir::lockEntryFromJson;
    using kingsejong::korean_ir::outcomeToString;

    std::vector<std::string> args;
    if (argc > 2)
    {
        args.assign(argv + 2, argv + argc);
    }

    std::string filename;
    std::vector<std::string> programArgs;
    std::string schemaPath;
    bool hasSchema = false;
    std::string lockPath;
    bool hasLock = false;
    std::string verifyLockPath;
    bool hasVerifyLock = false;
    bool emitKsj = false;
    std::string emitSourcemapPath;
    bool hasEmitSourcemap = false;
    bool traceWorkflow = false;
    bool disambiguate = false;
    std::string approveCandidateId;
    bool hasApproveCandidate = false;
    bool allowQualitative = false;
    bool useMockQualitative = false;
    bool mockVerdict = true;
    bool hasMockVerdict = false;
    std::string mockFailSubstr;
    bool hasMockFail = false;
    int maxQualitativeCalls = 10;
    bool hasMaxQualitativeCalls = false;
    std::vector<std::string> allowedDomains;
    std::string qualitativeUrl;
    std::string qualitativeSnapshot;
    bool vmMode = false;
    std::string securityMode;
    std::vector<std::string> allowPaths;
    long long maxTimeSeconds = -1;

    for (size_t i = 0; i < args.size(); ++i)
    {
        const std::string& arg = args[i];

        if (arg == "--" && !filename.empty())
        {
            programArgs.insert(programArgs.end(), args.begin() + static_cast<std::ptrdiff_t>(i) + 1, args.end());
            break;
        }

        if (arg == "-h" || arg == "--help")
        {
            printWorkflowHelp();
            return 0;
        }
        if (arg == "--schema")
        {
            if (i + 1 >= args.size())
            {
                std::cerr << "에러: --schema 뒤에 스키마 파일 경로가 필요합니다.\n";
                return 1;
            }
            schemaPath = args[++i];
            hasSchema = true;
        }
        else if (arg == "--emit-ksj")
        {
            emitKsj = true;
        }
        else if (arg == "--emit-sourcemap")
        {
            if (i + 1 >= args.size())
            {
                std::cerr << "에러: --emit-sourcemap 뒤에 출력 파일 경로가 필요합니다.\n";
                return 1;
            }
            emitSourcemapPath = args[++i];
            hasEmitSourcemap = true;
        }
        else if (arg == "--trace-workflow")
        {
            traceWorkflow = true;
        }
        else if (arg == "--lock")
        {
            if (i + 1 >= args.size())
            {
                std::cerr << "에러: --lock 뒤에 잠금 파일 경로가 필요합니다.\n";
                return 1;
            }
            lockPath = args[++i];
            hasLock = true;
        }
        else if (arg == "--verify-lock")
        {
            if (i + 1 >= args.size())
            {
                std::cerr << "에러: --verify-lock 뒤에 잠금 파일 경로가 필요합니다.\n";
                return 1;
            }
            verifyLockPath = args[++i];
            hasVerifyLock = true;
        }
        else if (arg == "--disambiguate")
        {
            disambiguate = true;
        }
        else if (arg == "--approve-candidate")
        {
            if (i + 1 >= args.size())
            {
                std::cerr << "에러: --approve-candidate 뒤에 후보 ID가 필요합니다.\n";
                return 1;
            }
            approveCandidateId = args[++i];
            hasApproveCandidate = true;
        }
        else if (arg == "--allow-qualitative")
        {
            allowQualitative = true;
        }
        else if (arg == "--mock-qualitative")
        {
            useMockQualitative = true;
        }
        else if (arg == "--mock-qualitative-result")
        {
            if (i + 1 >= args.size() || !parseMockVerdict(args[i + 1], mockVerdict))
            {
                std::cerr << "에러: --mock-qualitative-result 뒤에 참|거짓|true|false 중 하나가 필요합니다.\n";
                return 1;
            }
            ++i;
            hasMockVerdict = true;
            useMockQualitative = true;
        }
        else if (arg == "--mock-qualitative-fail")
        {
            if (i + 1 >= args.size())
            {
                std::cerr << "에러: --mock-qualitative-fail 뒤에 실패 유발 문자열이 필요합니다.\n";
                return 1;
            }
            mockFailSubstr = args[++i];
            hasMockFail = true;
            useMockQualitative = true;
        }
        else if (arg == "--max-qualitative-calls")
        {
            if (i + 1 >= args.size() || !parseNonNegativeInt(args[i + 1], maxQualitativeCalls))
            {
                std::cerr << "에러: --max-qualitative-calls 뒤에 0 이상의 정수가 필요합니다.\n";
                return 1;
            }
            ++i;
            hasMaxQualitativeCalls = true;
        }
        else if (arg == "--allow-domain")
        {
            if (i + 1 >= args.size())
            {
                std::cerr << "에러: --allow-domain 뒤에 도메인이 필요합니다.\n";
                return 1;
            }
            allowedDomains.push_back(args[++i]);
        }
        else if (arg == "--qualitative-url")
        {
            if (i + 1 >= args.size())
            {
                std::cerr << "에러: --qualitative-url 뒤에 URL 이 필요합니다.\n";
                return 1;
            }
            qualitativeUrl = args[++i];
        }
        else if (arg == "--qualitative-snapshot")
        {
            if (i + 1 >= args.size())
            {
                std::cerr << "에러: --qualitative-snapshot 뒤에 스냅샷 파일 경로가 필요합니다.\n";
                return 1;
            }
            qualitativeSnapshot = args[++i];
        }
        else if (arg == "--vm")
        {
            vmMode = true;
        }
        else if (arg == "--sandbox")
        {
            securityMode = "sandbox";
        }
        else if (arg == "--untrusted")
        {
            securityMode = "untrusted";
        }
        else if (arg == "--allow-path")
        {
            if (i + 1 >= args.size())
            {
                std::cerr << "에러: --allow-path 뒤에 경로가 필요합니다.\n";
                return 1;
            }
            allowPaths.push_back(args[++i]);
        }
        else if (arg == "--max-time")
        {
            if (i + 1 >= args.size() || !parsePositiveSeconds(args[i + 1], maxTimeSeconds))
            {
                std::cerr << "에러: --max-time 뒤에 1 이상의 정수 초가 필요합니다.\n";
                return 1;
            }
            ++i;
        }
        else if (!arg.empty() && arg[0] == '-')
        {
            std::cerr << "에러: 알 수 없는 옵션입니다: " << arg << "\n";
            return 1;
        }
        else if (filename.empty())
        {
            filename = arg;
        }
        else
        {
            programArgs.push_back(arg);
        }
    }

    if (filename.empty())
    {
        std::cerr << "에러: 실행할 워크플로우(.md) 파일을 지정해주세요.\n";
        std::cerr << "사용법: kingsejong workflow [옵션] <파일.md> [인자...]\n";
        return 1;
    }

    if (hasLock && hasVerifyLock)
    {
        std::cerr << "에러: --lock 과 --verify-lock 은 동시에 사용할 수 없습니다.\n";
        return 1;
    }

    if (hasApproveCandidate && !hasLock)
    {
        std::cerr << "에러: --approve-candidate 는 --lock <경로> 옵션과 함께 사용해야 합니다.\n";
        return 1;
    }

    const bool hasQualitativeOptions =
        allowQualitative || useMockQualitative || hasMockVerdict || hasMockFail ||
        hasMaxQualitativeCalls || !allowedDomains.empty() || !qualitativeUrl.empty() ||
        !qualitativeSnapshot.empty();

    std::string source;
    if (!readBinaryFile(filename, source))
    {
        std::cerr << "에러: 파일을 찾을 수 없습니다: " << filename << "\n";
        return 1;
    }

    if (hasVerifyLock)
    {
        std::string lockRaw;
        if (!readBinaryFile(verifyLockPath, lockRaw))
        {
            std::cerr << "에러: 잠금 파일을 찾을 수 없습니다: " << verifyLockPath << "\n";
            return 1;
        }

        nlohmann::json lockJson;
        try
        {
            lockJson = nlohmann::json::parse(lockRaw);
        }
        catch (const std::exception& e)
        {
            std::cerr << "에러: 잠금 파일 JSON 파싱에 실패했습니다 (" << verifyLockPath << "): " << e.what() << "\n";
            return 1;
        }

        const auto lock = lockEntryFromJson(lockJson);
        if (!lock.has_value())
        {
            std::cerr << "에러: 잘못된 형식의 잠금 파일입니다: " << verifyLockPath << "\n";
            return 1;
        }

        if (!KoreanIRCompiler::verifyLock(source, *lock))
        {
            std::cerr << "에러: 잠금 파일의 SHA-256 해시가 원본 문서와 일치하지 않습니다: " << filename << "\n";
            return 1;
        }

        if (!lock->deterministic && !allowQualitative)
        {
            std::cerr << "에러: 비결정적 판단(판단한다 / qualitative effect)은 --allow-qualitative 옵션 없이 실행할 수 없습니다.\n";
            return 1;
        }

        if (emitKsj)
        {
            std::cout << lock->loweredKsj << "\n";
            return 0;
        }

        applySecurityOptions(securityMode, allowPaths);
        applyExecutionLimits(true, securityMode, maxTimeSeconds);
        QualitativeRuntime::reset();
        if (hasQualitativeOptions || !lock->deterministic)
        {
            configureQualitativeRuntime(
                allowQualitative,
                useMockQualitative,
                mockVerdict,
                mockFailSubstr,
                maxQualitativeCalls,
                allowedDomains,
                qualitativeUrl,
                qualitativeSnapshot);
        }
        programArgs.insert(programArgs.begin(), filename);
        kingsejong::evaluator::Builtin::setCommandLineArguments(programArgs);
        return executeSource(lock->loweredKsj, filename, vmMode);
    }

    const std::string resolvedSchemaPath = hasSchema ? schemaPath : resolveDefaultSchemaPath();
    if (resolvedSchemaPath.empty())
    {
        std::cerr << "에러: 도메인 스키마 파일을 찾을 수 없습니다. --schema 옵션으로 지정해주세요.\n";
        return 1;
    }

    DomainSchema schema;
    try
    {
        schema = DomainSchema::loadFromFile(resolvedSchemaPath);
    }
    catch (const std::exception& e)
    {
        std::cerr << "에러: 도메인 스키마 로드에 실패했습니다 (" << resolvedSchemaPath << "): " << e.what() << "\n";
        return 1;
    }

    KoreanIRCompiler compiler(std::move(schema), traceWorkflow);
    const CompileResult res = compiler.compileDocument(source);

    if (res.outcome == CompileOutcome::AMBIGUITY_ERROR ||
        res.outcome == CompileOutcome::UNKNOWN_VERB_ERROR ||
        res.outcome == CompileOutcome::COMPILE_ERROR)
    {
        if (res.outcome == CompileOutcome::AMBIGUITY_ERROR && res.disambiguation.has_value())
        {
            if (disambiguate)
            {
                std::cout << Disambiguator::reportToJson(*res.disambiguation).dump(2) << "\n";
            }
            if (hasApproveCandidate)
            {
                const kingsejong::korean_ir::DisambiguationCandidate* matched = nullptr;
                for (const auto& cand : res.disambiguation->candidates)
                {
                    if (cand.id == approveCandidateId)
                    {
                        matched = &cand;
                        break;
                    }
                }
                if (matched == nullptr)
                {
                    std::cerr << "에러: 승인할 모호성 후보를 찾을 수 없습니다: " << approveCandidateId << "\n";
                    return 1;
                }
                const auto approvedEntry = Disambiguator::createApprovedLockEntry(
                    source, matched->previewKsj, traceWorkflow);
                if (!writeLockFile(lockPath, approvedEntry))
                {
                    return 1;
                }
                std::cout << "모호성 후보 " << matched->id << " 승인 및 잠금 파일 저장 완료: " << lockPath << "\n";
                return 0;
            }
        }
        else if (hasApproveCandidate)
        {
            std::cerr << "에러: 승인할 모호성 후보 리포트가 존재하지 않습니다.\n";
            return 1;
        }

        std::cerr << "에러 [" << outcomeToString(res.outcome) << "]:\n";
        for (const auto& err : res.errors)
        {
            std::cerr << "  " << err << "\n";
        }
        return 1;
    }

    if (res.outcome == CompileOutcome::QUALITATIVE_EFFECT && !allowQualitative)
    {
        std::cerr << "에러: 비결정적 판단(판단한다 / qualitative effect)은 --allow-qualitative 옵션 없이 실행할 수 없습니다.\n";
        return 1;
    }

    if (hasEmitSourcemap)
    {
        std::ofstream smOut(emitSourcemapPath, std::ios::binary | std::ios::trunc);
        if (!smOut.is_open())
        {
            std::cerr << "에러: 소스맵 파일을 쓸 수 없습니다: " << emitSourcemapPath << "\n";
            return 1;
        }
        smOut << res.sourceMap.toJson().dump(2) << "\n";
        smOut.flush();
        if (!smOut.good())
        {
            std::cerr << "에러: 소스맵 파일 쓰기에 실패했습니다: " << emitSourcemapPath << "\n";
            return 1;
        }
    }

    if (res.outcome == CompileOutcome::IGNORED_PROSE)
    {
        return 0;
    }

    if (hasLock)
    {
        if (!res.lockEntry.has_value())
        {
            std::cerr << "에러: 잠금 파일 데이터를 생성하지 못했습니다.\n";
            return 1;
        }
        if (!writeLockFile(lockPath, *res.lockEntry))
        {
            return 1;
        }
    }

    if (emitKsj)
    {
        std::cout << res.ksjCode << "\n";
        return 0;
    }

    applySecurityOptions(securityMode, allowPaths);
    applyWorkflowConstraints(res.constraints);
    applyExecutionLimits(true, securityMode, maxTimeSeconds);
    QualitativeRuntime::reset();
    if (hasQualitativeOptions || res.outcome == CompileOutcome::QUALITATIVE_EFFECT)
    {
        configureQualitativeRuntime(
            allowQualitative,
            useMockQualitative,
            mockVerdict,
            mockFailSubstr,
            maxQualitativeCalls,
            allowedDomains,
            qualitativeUrl,
            qualitativeSnapshot);
    }
    programArgs.insert(programArgs.begin(), filename);
    kingsejong::evaluator::Builtin::setCommandLineArguments(programArgs);
    return executeSource(res.ksjCode, filename, vmMode, &res.sourceMap);
}

/**
 * @brief 프로그램 진입점
 * @param argc 인자 개수
 * @param argv 인자 배열
 * @return 종료 코드 (0: 성공, 1: 실패)
 */
int main(int argc, char* argv[])
{
    // 내장 함수 등록
    kingsejong::evaluator::Builtin::registerAllBuiltins();
    collectModuleSearchPaths(argc > 0 ? argv[0] : nullptr);

    std::vector<std::string> args(argv + 1, argv + argc);

    // 서브커맨드는 자기 인자를 직접 해석한다.
    if (!args.empty() && args[0] == "fmt")
    {
        return runFormatter(argc, argv);
    }
    if (!args.empty() && args[0] == "lint")
    {
        return runLinter(argc, argv);
    }
    if (!args.empty() && args[0] == "workflow")
    {
        return runWorkflow(argc, argv);
    }

    std::string filename;
    std::vector<std::string> programArgs;  // 스크립트 이름 뒤의 인자 (명령줄_인자 로 읽는다)
    std::string securityMode;
    std::vector<std::string> allowPaths;
    bool debugMode = false;
    bool vmMode = false;
    long long maxTimeSeconds = -1;  // --max-time (없으면 -1)

    for (size_t i = 0; i < args.size(); ++i)
    {
        const std::string& arg = args[i];

        // "--" 뒤는 모두 프로그램 인자다 ("-" 로 시작하는 인자를 넘길 때 쓴다)
        if (arg == "--" && !filename.empty())
        {
            programArgs.insert(programArgs.end(), args.begin() + static_cast<std::ptrdiff_t>(i) + 1, args.end());
            break;
        }

        if (arg == "--version" || arg == "-v")
        {
            std::cout << kingsejong::version::getFullVersionString() << "\n";
            return 0;
        }
        if (arg == "--help" || arg == "-h")
        {
            printHelp();
            return 0;
        }
        if (arg == "--lsp")
        {
            return runLspServer();
        }
        if (arg == "--debug")
        {
            debugMode = true;
        }
        else if (arg == "--vm")
        {
            vmMode = true;
        }
        else if (arg == "--sandbox")
        {
            securityMode = "sandbox";
        }
        else if (arg == "--untrusted")
        {
            securityMode = "untrusted";
        }
        else if (arg == "--allow-path")
        {
            if (i + 1 >= args.size())
            {
                std::cerr << "에러: --allow-path 뒤에 경로가 필요합니다.\n";
                return 1;
            }
            allowPaths.push_back(args[++i]);
        }
        else if (arg == "--max-time")
        {
            if (i + 1 >= args.size() || !parsePositiveSeconds(args[i + 1], maxTimeSeconds))
            {
                std::cerr << "에러: --max-time 뒤에 1 이상의 정수 초가 필요합니다.\n";
                return 1;
            }
            ++i;
        }
        else if (!arg.empty() && arg[0] == '-')
        {
            std::cerr << "에러: 알 수 없는 옵션입니다: " << arg << "\n\n";
            printHelp();
            return 1;
        }
        else if (filename.empty())
        {
            filename = arg;
        }
        else
        {
            programArgs.push_back(arg);
        }
    }

    applySecurityOptions(securityMode, allowPaths);
    applyExecutionLimits(!filename.empty(), securityMode, maxTimeSeconds);
    if (!filename.empty())
    {
        programArgs.insert(programArgs.begin(), filename);
        kingsejong::evaluator::Builtin::setCommandLineArguments(programArgs);
    }

    if (filename.empty())
    {
        if (debugMode)
        {
            std::cerr << "에러: --debug 에는 실행할 파일이 필요합니다.\n";
            return 1;
        }
        // REPL 모드
        kingsejong::repl::Repl repl;
        repl.start();
        return 0;
    }
    if (debugMode)
    {
        return runDebugger(filename);
    }
    return executeFile(filename, vmMode);
}
