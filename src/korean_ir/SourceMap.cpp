/**
 * @file SourceMap.cpp
 * @brief Bidirectional line and column source map between original Markdown workflows and lowered KSJ code.
 * @author KingSejong Team
 * @date 2026-12-07
 */

#include "korean_ir/SourceMap.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>

namespace kingsejong {
namespace korean_ir {

namespace {

bool parsePositiveInt(const std::string& text, std::size_t start, int& outValue, std::size_t& outEnd)
{
    if (start >= text.size())
    {
        return false;
    }
    const char first = text[start];
    if (first < '1' || first > '9')
    {
        return false;
    }

    std::size_t end = start + 1;
    while (end < text.size() && std::isdigit(static_cast<unsigned char>(text[end])))
    {
        ++end;
    }

    int parsed = 0;
    const auto result = std::from_chars(text.data() + start, text.data() + end, parsed);
    if (result.ec != std::errc{} || result.ptr != text.data() + end || parsed <= 0)
    {
        return false;
    }

    outValue = parsed;
    outEnd = end;
    return true;
}

bool isIdentifierBoundaryBefore(const std::string& text, std::size_t pos)
{
    if (pos == 0)
    {
        return true;
    }
    const unsigned char prev = static_cast<unsigned char>(text[pos - 1]);
    return !std::isalnum(prev) && prev != '_';
}

bool extractIntField(const nlohmann::json& obj, const char* key, int& outValue)
{
    if (!obj.contains(key))
    {
        return false;
    }
    const auto& val = obj.at(key);
    if (!val.is_number_integer())
    {
        return false;
    }
    if (val.is_number_unsigned())
    {
        const auto raw = val.get<std::uint64_t>();
        if (raw > static_cast<std::uint64_t>(std::numeric_limits<int>::max()))
        {
            return false;
        }
        outValue = static_cast<int>(raw);
        return true;
    }
    const auto raw = val.get<std::int64_t>();
    if (raw < static_cast<std::int64_t>(std::numeric_limits<int>::min()) ||
        raw > static_cast<std::int64_t>(std::numeric_limits<int>::max()))
    {
        return false;
    }
    outValue = static_cast<int>(raw);
    return true;
}

} // namespace

void SourceMap::addMapping(SourceMapEntry entry)
{
    if (entries_.empty() || entries_.back().ksjLine <= entry.ksjLine)
    {
        entries_.push_back(std::move(entry));
        return;
    }

    const auto insertIt = std::upper_bound(
        entries_.begin(),
        entries_.end(),
        entry.ksjLine,
        [](int ksjLine, const SourceMapEntry& existing) {
            return ksjLine < existing.ksjLine;
        });
    entries_.insert(insertIt, std::move(entry));
}

std::optional<SourceMapEntry> SourceMap::lookup(int ksjLine) const
{
    if (entries_.empty())
    {
        return std::nullopt;
    }

    const auto upper = std::upper_bound(
        entries_.begin(),
        entries_.end(),
        ksjLine,
        [](int target, const SourceMapEntry& existing) {
            return target < existing.ksjLine;
        });

    if (upper == entries_.begin())
    {
        return std::nullopt;
    }

    const auto prevIt = std::prev(upper);
    if (prevIt->ksjLine == ksjLine)
    {
        // Return the first exact match if duplicate ksjLine entries exist.
        const auto exact = std::lower_bound(
            entries_.begin(),
            upper,
            ksjLine,
            [](const SourceMapEntry& existing, int target) {
                return existing.ksjLine < target;
            });
        return *exact;
    }

    return *prevIt;
}

std::string SourceMap::remapDiagnostic(const std::string& message, const std::string& filename) const
{
    if (entries_.empty() || message.empty())
    {
        return message;
    }

    std::string output;
    output.reserve(message.size());
    bool matchedFilename = false;

    if (!filename.empty())
    {
        const std::string prefix = filename + ":";
        std::size_t cursor = 0;

        while (cursor < message.size())
        {
            const std::size_t hit = message.find(prefix, cursor);
            if (hit == std::string::npos)
            {
                output.append(message, cursor, std::string::npos);
                break;
            }

            if (!isIdentifierBoundaryBefore(message, hit))
            {
                output.append(message, cursor, hit - cursor + 1);
                cursor = hit + 1;
                continue;
            }

            const std::size_t digitStart = hit + prefix.size();
            int ksjLine = 0;
            std::size_t digitEnd = 0;
            if (!parsePositiveInt(message, digitStart, ksjLine, digitEnd))
            {
                output.append(message, cursor, digitStart - cursor);
                cursor = digitStart;
                continue;
            }

            matchedFilename = true;
            output.append(message, cursor, digitStart - cursor);

            const auto mapped = lookup(ksjLine);
            if (mapped.has_value())
            {
                output.append(std::to_string(mapped->mdLine));
            }
            else
            {
                output.append(message, digitStart, digitEnd - digitStart);
            }
            cursor = digitEnd;
        }
    }
    else
    {
        output = message;
    }

    if (matchedFilename)
    {
        return output;
    }

    // Fallback: remap KingSejong line diagnostics like "줄 <ksjLine>" or "(줄 <ksjLine>)".
    const std::string lineMarker = "줄 ";
    std::string remapped;
    remapped.reserve(output.size());
    std::size_t cursor = 0;

    while (cursor < output.size())
    {
        const std::size_t hit = output.find(lineMarker, cursor);
        if (hit == std::string::npos)
        {
            remapped.append(output, cursor, std::string::npos);
            break;
        }

        const std::size_t digitStart = hit + lineMarker.size();
        int ksjLine = 0;
        std::size_t digitEnd = 0;
        if (!parsePositiveInt(output, digitStart, ksjLine, digitEnd))
        {
            remapped.append(output, cursor, digitStart - cursor);
            cursor = digitStart;
            continue;
        }

        remapped.append(output, cursor, digitStart - cursor);
        const auto mapped = lookup(ksjLine);
        if (mapped.has_value())
        {
            remapped.append(std::to_string(mapped->mdLine));
        }
        else
        {
            remapped.append(output, digitStart, digitEnd - digitStart);
        }
        cursor = digitEnd;
    }

    return remapped;
}

nlohmann::json SourceMap::toJson() const
{
    nlohmann::json mappings = nlohmann::json::array();
    for (const auto& entry : entries_)
    {
        mappings.push_back(nlohmann::json{
            {"ksj_line", entry.ksjLine},
            {"md_line", entry.mdLine},
            {"md_col_start", entry.mdColStart},
            {"md_col_end", entry.mdColEnd},
            {"md_text", entry.mdText}
        });
    }

    return nlohmann::json{
        {"version", "1.0"},
        {"mappings", std::move(mappings)}
    };
}

std::optional<SourceMap> SourceMap::fromJson(const nlohmann::json& j)
{
    if (!j.is_object())
    {
        return std::nullopt;
    }

    if (!j.contains("version") || !j.at("version").is_string() ||
        j.at("version").get<std::string>().empty() ||
        !j.contains("mappings") || !j.at("mappings").is_array())
    {
        return std::nullopt;
    }

    SourceMap map;
    for (const auto& item : j.at("mappings"))
    {
        if (!item.is_object())
        {
            return std::nullopt;
        }

        SourceMapEntry entry;
        if (!extractIntField(item, "ksj_line", entry.ksjLine) ||
            !extractIntField(item, "md_line", entry.mdLine) ||
            !extractIntField(item, "md_col_start", entry.mdColStart) ||
            !extractIntField(item, "md_col_end", entry.mdColEnd) ||
            entry.ksjLine < 1 || entry.mdLine < 1 ||
            entry.mdColStart < 1 || entry.mdColEnd < entry.mdColStart ||
            !item.contains("md_text") || !item.at("md_text").is_string())
        {
            return std::nullopt;
        }

        entry.mdText = item.at("md_text").get<std::string>();
        map.addMapping(std::move(entry));
    }

    return map;
}

} // namespace korean_ir
} // namespace kingsejong
