/**
 * @file SourceRunner.cpp
 * @brief KingSejong 소스 실행과 모듈 검색 경로 구현
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "cli/SourceRunner.h"

#include "bytecode/Chunk.h"
#include "bytecode/Compiler.h"
#include "bytecode/VM.h"
#include "common/UTF8Utils.h"
#include "error/ErrorReporter.h"
#include "evaluator/Evaluator.h"
#include "lexer/Lexer.h"
#include "module/ModuleLoader.h"
#include "parser/Parser.h"
#include "runtime/Environment.h"
#include "semantic/SemanticAnalyzer.h"
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <system_error>
#include <utility>

namespace kingsejong {
namespace cli {

namespace {

/// 실행 파일 위치에서 유도한 모듈 검색 경로 (main 이 채운다)
std::vector<std::string> g_moduleSearchPaths;

} // namespace

const std::vector<std::string>& moduleSearchPaths()
{
    return g_moduleSearchPaths;
}

void collectModuleSearchPaths(const char* argv0)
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

int executeSource(
    const std::string& source,
    const std::string& displayName,
    bool useVm,
    const kingsejong::korean_ir::SourceMap* sourceMap)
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

int executeFile(const std::string& filename, bool useVm)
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

} // namespace cli
} // namespace kingsejong
