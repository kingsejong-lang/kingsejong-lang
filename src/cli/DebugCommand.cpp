/**
 * @file DebugCommand.cpp
 * @brief 디버거 모드(--debug) 구현
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "cli/DebugCommand.h"

#include "cli/SourceRunner.h"
#include "common/UTF8Utils.h"
#include "debugger/Debugger.h"
#include "evaluator/Evaluator.h"
#include "lexer/Lexer.h"
#include "module/ModuleLoader.h"
#include "parser/Parser.h"
#include "runtime/Environment.h"
#include <exception>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <utility>

namespace kingsejong {
namespace cli {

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
    for (const auto& dir : moduleSearchPaths())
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

} // namespace cli
} // namespace kingsejong
