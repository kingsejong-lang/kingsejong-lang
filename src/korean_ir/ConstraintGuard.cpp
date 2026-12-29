/**
 * @file ConstraintGuard.cpp
 * @brief Implementation of workflow constraint enforcement on lowered KSJ code.
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "korean_ir/ConstraintGuard.h"

#include "korean_ir/TextUtil.h"

#include <cstddef>
#include <string>
#include <vector>

namespace kingsejong {
namespace korean_ir {

using namespace detail;

namespace detail {

std::string enforceConstraintsOnKsj(
    const std::string& ksjCode,
    const std::vector<WorkflowConstraint>& activeConstraints)
{
    if (activeConstraints.empty() || ksjCode.empty())
    {
        return ksjCode;
    }
    const auto codeLines = splitLines(ksjCode);
    std::vector<std::string> outLines;
    outLines.reserve(codeLines.size());

    for (const std::string& line : codeLines)
    {
        size_t lead = 0;
        while (lead < line.size() && line[lead] == ' ')
        {
            ++lead;
        }
        const std::string linePad = line.substr(0, lead);

        for (const auto& c : activeConstraints)
        {
            bool violated = false;
            const bool targetMatches = (c.target == "*" || line.find(c.target) != std::string::npos);
            if (c.kind == "deny_file_delete" &&
                line.find("파일_삭제(") != std::string::npos &&
                targetMatches)
            {
                violated = true;
            }
            else if (c.kind == "deny_file_write" &&
                     line.find("파일_쓰기(") != std::string::npos &&
                     targetMatches)
            {
                violated = true;
            }
            else if (c.kind == "deny_network" &&
                     (line.find("HTTP_") != std::string::npos ||
                      line.find("응답_받기(") != std::string::npos ||
                      line.find("JSON_GET(") != std::string::npos ||
                      line.find("JSON_POST(") != std::string::npos ||
                      line.find("JSON_PUT(") != std::string::npos ||
                      line.find("JSON_DELETE(") != std::string::npos ||
                      line.find("REST_GET(") != std::string::npos ||
                      line.find("REST_POST(") != std::string::npos) &&
                     targetMatches)
            {
                violated = true;
            }

            if (violated)
            {
                outLines.push_back(
                    linePad + "던지다 \"제약 위반: " + escapeKsjString(c.rawSentence) + "\"");
                break;
            }
        }
        outLines.push_back(line);
    }
    return joinLines(outLines);
}

} // namespace detail

} // namespace korean_ir
} // namespace kingsejong
