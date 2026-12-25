/**
 * @file WorkflowQualitative.cpp
 * @brief 워크플로우의 비결정적 판단(`판단한다`) 설정 구현
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "cli/WorkflowQualitative.h"

#include "korean_ir/QualitativeRuntime.h"
#include <map>
#include <memory>
#include <utility>

namespace kingsejong {
namespace cli {

void configureQualitativeRuntime(
    bool allowQualitative,
    bool useMockQualitative,
    bool mockVerdict,
    const std::string& mockFailSubstr,
    int maxQualitativeCalls,
    const std::vector<std::string>& allowedDomains,
    const std::string& providerUrl,
    const std::string& snapshotOutputPath)
{
    using kingsejong::korean_ir::MockQualitativeProvider;
    using kingsejong::korean_ir::QualitativePolicy;
    using kingsejong::korean_ir::QualitativeProvider;
    using kingsejong::korean_ir::QualitativeRuntime;

    QualitativePolicy policy;
    policy.allowed = allowQualitative;
    policy.maxCallsPerRun = maxQualitativeCalls;
    policy.allowedDomains = allowedDomains;
    policy.providerUrl = providerUrl;
    policy.snapshotOutputPath = snapshotOutputPath;

    std::shared_ptr<QualitativeProvider> provider;
    if (useMockQualitative || (allowQualitative && providerUrl.empty()))
    {
        provider = std::make_shared<MockQualitativeProvider>(
            mockVerdict,
            std::map<std::string, bool>{},
            mockFailSubstr);
    }
    QualitativeRuntime::installBuiltin(std::move(policy), std::move(provider));
}

} // namespace cli
} // namespace kingsejong
