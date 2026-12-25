/**
 * @file LintCommand.cpp
 * @brief lint 서브커맨드 구현
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "cli/LintCommand.h"

#include "cli/SourceRunner.h"
#include "common/UTF8Utils.h"
#include "lexer/Lexer.h"
#include "linter/Linter.h"
#include "module/ModuleLoader.h"
#include "parser/Parser.h"
#include <cstddef>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace kingsejong {
namespace cli {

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
        for (const auto& dir : moduleSearchPaths())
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

} // namespace cli
} // namespace kingsejong
