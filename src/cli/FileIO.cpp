/**
 * @file FileIO.cpp
 * @brief 명령이 함께 쓰는 파일 읽기 구현
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "cli/FileIO.h"

#include <filesystem>
#include <fstream>
#include <ios>
#include <sstream>
#include <system_error>

namespace kingsejong {
namespace cli {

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

} // namespace cli
} // namespace kingsejong
