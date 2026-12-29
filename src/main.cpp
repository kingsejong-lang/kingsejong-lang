/**
 * @file main.cpp
 * @brief KingSejong 언어 실행 파일
 * @author KingSejong Team
 * @date 2025-11-09
 */

#include "cli/CliOptions.h"
#include "cli/DebugCommand.h"
#include "cli/FormatCommand.h"
#include "cli/LintCommand.h"
#include "cli/LspCommand.h"
#include "cli/SourceRunner.h"
#include "cli/WorkflowCommand.h"
#include "evaluator/Builtin.h"
#include "repl/Repl.h"
#include "version/Version.h"
#include <cstddef>
#include <iostream>
#include <string>
#include <vector>

using namespace kingsejong::cli;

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
