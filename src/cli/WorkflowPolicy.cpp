/**
 * @file WorkflowPolicy.cpp
 * @brief 워크플로우 제약 문장의 보안 정책 적용 구현
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "cli/WorkflowPolicy.h"

#include "security/NetworkSecurityManager.h"
#include "security/SecurityManager.h"
#include <filesystem>
#include <string>
#include <system_error>

namespace kingsejong {
namespace cli {

void applyWorkflowConstraints(const std::vector<kingsejong::korean_ir::WorkflowConstraint>& constraints)
{
    using kingsejong::security::NetworkSecurityManager;
    using kingsejong::security::SecurityManager;

    const auto setAllReadOnly = []() {
        std::error_code ec;
        const auto cwd = std::filesystem::current_path(ec);
        if (!ec)
        {
            const std::string rootStr = cwd.root_path().string();
            if (!rootStr.empty())
            {
                SecurityManager::setReadOnly(rootStr);
            }
            SecurityManager::setReadOnly(cwd.string());
        }
        else
        {
            SecurityManager::setReadOnly("/");
        }
    };

    for (const auto& c : constraints)
    {
        if (c.kind == "deny_file_write")
        {
            if (!c.target.empty() && c.target != "*")
            {
                SecurityManager::setReadOnly(c.target);
            }
            else
            {
                setAllReadOnly();
            }
        }
        else if (c.kind == "deny_file_delete")
        {
            if (!c.target.empty() && c.target != "*")
            {
                SecurityManager::blockPath(c.target);
            }
            else
            {
                setAllReadOnly();
            }
        }
        else if (c.kind == "deny_file_path")
        {
            if (!c.target.empty() && c.target != "*")
            {
                SecurityManager::blockPath(c.target);
            }
            else
            {
                SecurityManager::blockPath("/");
            }
        }
        else if (c.kind == "deny_network")
        {
            if (c.target.empty() || c.target == "*")
            {
                NetworkSecurityManager::setRateLimit(-1);
            }
            else
            {
                NetworkSecurityManager::blockDomain(c.target);
            }
        }
    }
}

} // namespace cli
} // namespace kingsejong
