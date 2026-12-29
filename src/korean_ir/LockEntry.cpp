/**
 * @file LockEntry.cpp
 * @brief Implementation of lockfile entry serialization, validation, and source hash verification.
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "korean_ir/LockEntry.h"

#include "korean_ir/KoreanIRCompiler.h"
#include "korean_ir/Sha256.h"

#include <optional>
#include <string>
#include <string_view>

namespace kingsejong {
namespace korean_ir {

namespace {

bool isLowerHex64(std::string_view s)
{
    if (s.size() != 64)
    {
        return false;
    }
    for (const char c : s)
    {
        const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        if (!ok)
        {
            return false;
        }
    }
    return true;
}

} // namespace

nlohmann::json lockEntryToJson(const LockEntry& entry)
{
    return nlohmann::json{
        {"schema_version", entry.schemaVersion},
        {"source_sha256", entry.sourceSha256},
        {"deterministic", entry.deterministic},
        {"trace_workflow", entry.traceWorkflow},
        {"lowered_ksj", entry.loweredKsj},
    };
}

std::optional<LockEntry> lockEntryFromJson(const nlohmann::json& j)
{
    if (!j.is_object())
    {
        return std::nullopt;
    }
    if (!j.contains("schema_version") || !j.at("schema_version").is_string() ||
        !j.contains("source_sha256") || !j.at("source_sha256").is_string() ||
        !j.contains("deterministic") || !j.at("deterministic").is_boolean() ||
        !j.contains("trace_workflow") || !j.at("trace_workflow").is_boolean() ||
        !j.contains("lowered_ksj") || !j.at("lowered_ksj").is_string())
    {
        return std::nullopt;
    }

    const std::string sha = j.at("source_sha256").get<std::string>();
    if (!isLowerHex64(sha))
    {
        return std::nullopt;
    }

    LockEntry entry;
    entry.schemaVersion = j.at("schema_version").get<std::string>();
    entry.sourceSha256 = sha;
    entry.deterministic = j.at("deterministic").get<bool>();
    entry.traceWorkflow = j.at("trace_workflow").get<bool>();
    entry.loweredKsj = j.at("lowered_ksj").get<std::string>();
    return entry;
}

bool KoreanIRCompiler::verifyLock(std::string_view source, const LockEntry& entry)
{
    return sha256Hex(source) == entry.sourceSha256;
}

} // namespace korean_ir
} // namespace kingsejong
