/**
 * @file WorkflowPolicy.cpp
 * @brief 워크플로우 제약 문장의 보안 정책 적용 구현
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "cli/WorkflowPolicy.h"

#include "security/NetworkSecurityManager.h"
#include "security/SecurityManager.h"

namespace kingsejong {
namespace cli {

void applyWorkflowConstraints(const std::vector<kingsejong::korean_ir::WorkflowConstraint>& constraints)
{
    using kingsejong::security::NetworkSecurityManager;
    using kingsejong::security::SecurityManager;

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
                // 드라이브와 네트워크 경로를 가리지 않도록 전체 읽기 전용 상태로 둔다
                SecurityManager::setAllReadOnly();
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
                SecurityManager::setAllReadOnly();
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
                // 드라이브와 네트워크 경로를 가리지 않도록 전체 차단 상태로 둔다
                SecurityManager::blockAllPaths();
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
