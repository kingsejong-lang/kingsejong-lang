/**
 * @file FormatCommand.cpp
 * @brief fmt 서브커맨드 구현
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "cli/FormatCommand.h"

#include "cli/FileIO.h"
#include "cli/SchemaPath.h"
#include "formatter/Formatter.h"
#include "korean_ir/Disambiguator.h"
#include "korean_ir/DomainSchema.h"
#include "lexer/Lexer.h"
#include "parser/Parser.h"
#include <exception>
#include <fstream>
#include <ios>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace kingsejong {
namespace cli {

namespace {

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

} // namespace cli
} // namespace kingsejong
