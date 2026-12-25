/**
 * @file WorkflowLock.cpp
 * @brief 워크플로우 잠금 파일 쓰기 구현
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "cli/WorkflowLock.h"

#include <fstream>
#include <ios>
#include <iostream>

namespace kingsejong {
namespace cli {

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

} // namespace cli
} // namespace kingsejong
