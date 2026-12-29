#pragma once

/**
 * @file LockEntry.h
 * @brief Lockfile entry binding a raw workflow source hash to its lowered KSJ code, with JSON conversion.
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include <nlohmann/json.hpp>
#include <optional>
#include <string>

namespace kingsejong {
namespace korean_ir {

/**
 * @struct LockEntry
 * @brief Deterministic lockfile payload binding raw source SHA-256 to lowered KSJ code.
 */
struct LockEntry
{
    std::string schemaVersion = "0.1";  ///< Lockfile format version (`"schema_version"`).
    std::string sourceSha256;           ///< Raw source byte SHA-256 hex digest (`"source_sha256"`).
    bool deterministic = true;          ///< False if Layer 3 qualitative effect is present (`"deterministic"`).
    bool traceWorkflow = false;         ///< Whether `--trace-workflow` hooks were emitted (`"trace_workflow"`).
    std::string loweredKsj;             ///< Canonical lowered KingSejong source (`"lowered_ksj"`).
};

/**
 * @brief Serialize a LockEntry to its canonical snake_case JSON representation.
 * @param entry LockEntry to serialize.
 * @return JSON object with `schema_version`, `source_sha256`, `deterministic`, `trace_workflow`, `lowered_ksj`.
 */
nlohmann::json lockEntryToJson(const LockEntry& entry);

/**
 * @brief Deserialize and strictly validate a LockEntry from a JSON object.
 * @param j Parsed JSON value.
 * @return Validated LockEntry, or std::nullopt if malformed or invalid SHA-256 format.
 */
std::optional<LockEntry> lockEntryFromJson(const nlohmann::json& j);

} // namespace korean_ir
} // namespace kingsejong
