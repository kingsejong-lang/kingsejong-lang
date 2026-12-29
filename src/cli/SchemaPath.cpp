/**
 * @file SchemaPath.cpp
 * @brief 워크플로우 도메인 스키마의 기본 위치 구현
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "cli/SchemaPath.h"

#include "cli/SourceRunner.h"
#include <filesystem>
#include <system_error>
#include <vector>

namespace kingsejong {
namespace cli {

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
    for (const auto& dir : moduleSearchPaths())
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

    for (const auto& dir : moduleSearchPaths())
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

} // namespace cli
} // namespace kingsejong
