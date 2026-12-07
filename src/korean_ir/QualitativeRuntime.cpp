/**
 * @file QualitativeRuntime.cpp
 * @brief Layer 3 sandboxed runtime bridge for explicit non-deterministic `판단한다(...)` qualitative effects.
 * @author KingSejong Team
 * @date 2026-12-07
 */

#include "korean_ir/QualitativeRuntime.h"
#include "evaluator/Builtin.h"
#include "runtime/Value.h"
#include "security/NetworkSecurityManager.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#ifndef KINGSEJONG_WASM
#include <fstream>
#endif
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>

namespace kingsejong {
namespace korean_ir {

namespace {

struct RuntimeState
{
    std::mutex mutex;
    QualitativePolicy policy;
    std::shared_ptr<QualitativeProvider> provider;
    int callCount = 0;
    std::optional<FailureSnapshot> lastSnapshot;
};

RuntimeState& runtimeState()
{
    static RuntimeState state;
    return state;
}

std::string toLowerAscii(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return value;
}

std::string extractUrlHost(const std::string& url)
{
    std::size_t start = 0;
    if (url.rfind("http://", 0) == 0)
    {
        start = 7;
    }
    else if (url.rfind("https://", 0) == 0)
    {
        start = 8;
    }
    else
    {
        return "";
    }

    std::size_t authorityEnd = url.find_first_of("/?#", start);
    if (authorityEnd == std::string::npos)
    {
        authorityEnd = url.size();
    }
    const std::string authority = url.substr(start, authorityEnd - start);

    // Reject userinfo (`@`) inside authority to prevent host-confusion tricks.
    if (authority.find('@') != std::string::npos)
    {
        return "";
    }

    std::string host;
    if (!authority.empty() && authority[0] == '[')
    {
        const std::size_t close = authority.find(']');
        if (close == std::string::npos)
        {
            return "";
        }
        host = authority.substr(1, close - 1);
    }
    else
    {
        const std::size_t colon = authority.find(':');
        host = (colon == std::string::npos) ? authority : authority.substr(0, colon);
    }

    return toLowerAscii(std::move(host));
}

bool matchDomainPattern(const std::string& host, const std::string& pattern)
{
    const std::string lowerPattern = toLowerAscii(pattern);
    if (host == lowerPattern)
    {
        return true;
    }
    if (lowerPattern.rfind("*.", 0) == 0)
    {
        const std::string baseDomain = lowerPattern.substr(2);
        if (baseDomain.empty())
        {
            return false;
        }
        if (host.size() > baseDomain.size() + 1)
        {
            const std::string suffix = "." + baseDomain;
            if (host.compare(host.size() - suffix.size(), suffix.size(), suffix) == 0)
            {
                return true;
            }
        }
    }
    return false;
}

bool isHostInAllowlist(const std::string& host, const std::vector<std::string>& allowedDomains)
{
    if (host.empty())
    {
        return false;
    }
    for (const auto& pattern : allowedDomains)
    {
        if (matchDomainPattern(host, pattern))
        {
            return true;
        }
    }
    return false;
}

void recordFailureSnapshot(
    const QualitativePolicy& policy,
    const FailureSnapshot& snapshot)
{
    {
        auto& state = runtimeState();
        std::lock_guard<std::mutex> lock(state.mutex);
        state.lastSnapshot = snapshot;
    }

#ifndef KINGSEJONG_WASM
    if (!policy.snapshotOutputPath.empty())
    {
        std::ofstream out(policy.snapshotOutputPath, std::ios::binary | std::ios::trunc);
        if (out.is_open())
        {
            out << snapshot.toJson().dump(2) << '\n';
        }
    }
#else
    (void)policy;
#endif
}

} // namespace

nlohmann::json FailureSnapshot::toJson() const
{
    return nlohmann::json{
        {"prompt", prompt},
        {"provider", providerName},
        {"reason", reason},
        {"call_index", callIndex},
        {"policy_allowed", policyAllowed}
    };
}

MockQualitativeProvider::MockQualitativeProvider(
    bool defaultVerdict,
    std::map<std::string, bool> responses,
    std::string failOnPrompt)
    : defaultVerdict_(defaultVerdict)
    , responses_(std::move(responses))
    , failOnPrompt_(std::move(failOnPrompt))
{
}

QualitativeResponse MockQualitativeProvider::evaluate(const QualitativeRequest& request)
{
    if (!failOnPrompt_.empty() && request.prompt.find(failOnPrompt_) != std::string::npos)
    {
        QualitativeResponse response;
        response.ok = false;
        response.errorMessage = "Mock provider forced failure for prompt: " + request.prompt;
        return response;
    }

    for (const auto& [key, verdict] : responses_)
    {
        if (request.prompt.find(key) != std::string::npos)
        {
            QualitativeResponse response;
            response.ok = true;
            response.resultBool = verdict;
            response.hasBoolResult = true;
            response.resultText = verdict ? "참" : "거짓";
            return response;
        }
    }

    QualitativeResponse response;
    response.ok = true;
    response.resultBool = defaultVerdict_;
    response.hasBoolResult = true;
    response.resultText = defaultVerdict_ ? "참" : "거짓";
    return response;
}

void QualitativeRuntime::installBuiltin(
    QualitativePolicy policy,
    std::shared_ptr<QualitativeProvider> provider)
{
    {
        auto& state = runtimeState();
        std::lock_guard<std::mutex> lock(state.mutex);
        state.policy = std::move(policy);
        state.provider = std::move(provider);
        state.callCount = 0;
        state.lastSnapshot = std::nullopt;
    }

    evaluator::Builtin::registerBuiltin(
        "판단한다",
        [](const std::vector<evaluator::Value>& args) -> evaluator::Value {
            if (args.size() != 1)
            {
                throw std::runtime_error("판단한다() 함수는 1개의 인자(프롬프트 문자열)가 필요합니다");
            }

            const std::string prompt = args[0].isString()
                ? args[0].asString()
                : args[0].toString();

            int idx = 0;
            QualitativePolicy activePolicy;
            std::shared_ptr<QualitativeProvider> activeProvider;
            {
                auto& state = runtimeState();
                std::lock_guard<std::mutex> lock(state.mutex);
                ++state.callCount;
                idx = state.callCount;
                activePolicy = state.policy;
                activeProvider = state.provider;
            }

            const std::string providerName = activeProvider ? activeProvider->name() : "none";

            if (!activePolicy.allowed)
            {
                FailureSnapshot snapshot{
                    prompt,
                    providerName,
                    "Qualitative effect denied: --allow-qualitative is required",
                    idx,
                    activePolicy.allowed
                };
                recordFailureSnapshot(activePolicy, snapshot);
                throw std::runtime_error(snapshot.reason);
            }

            if (activePolicy.maxCallsPerRun >= 0 && idx > activePolicy.maxCallsPerRun)
            {
                FailureSnapshot snapshot{
                    prompt,
                    providerName,
                    "Qualitative call rate limit exceeded",
                    idx,
                    activePolicy.allowed
                };
                recordFailureSnapshot(activePolicy, snapshot);
                throw std::runtime_error(snapshot.reason);
            }

            if (!activePolicy.providerUrl.empty())
            {
                for (const auto& domain : activePolicy.allowedDomains)
                {
                    security::NetworkSecurityManager::allowDomain(domain);
                }

                const bool httpAllowed =
                    security::NetworkSecurityManager::checkHttpAccess(activePolicy.providerUrl);
                const bool domainAllowed = activePolicy.allowedDomains.empty() ||
                    isHostInAllowlist(extractUrlHost(activePolicy.providerUrl), activePolicy.allowedDomains);

                if (!httpAllowed || !domainAllowed)
                {
                    FailureSnapshot snapshot{
                        prompt,
                        providerName,
                        "Qualitative provider URL blocked by NetworkSecurityManager",
                        idx,
                        activePolicy.allowed
                    };
                    recordFailureSnapshot(activePolicy, snapshot);
                    throw std::runtime_error(snapshot.reason);
                }
            }

            if (!activeProvider)
            {
                FailureSnapshot snapshot{
                    prompt,
                    providerName,
                    "No QualitativeProvider configured",
                    idx,
                    activePolicy.allowed
                };
                recordFailureSnapshot(activePolicy, snapshot);
                throw std::runtime_error(snapshot.reason);
            }

            QualitativeRequest request;
            request.prompt = prompt;
            request.callIndex = idx;

            const QualitativeResponse response = activeProvider->evaluate(request);
            if (!response.ok)
            {
                const std::string reason = response.errorMessage.empty()
                    ? "Qualitative provider execution failed"
                    : response.errorMessage;
                FailureSnapshot snapshot{
                    prompt,
                    providerName,
                    reason,
                    idx,
                    activePolicy.allowed
                };
                recordFailureSnapshot(activePolicy, snapshot);
                throw std::runtime_error("판단한다 실행 오류: " + reason);
            }

            return response.hasBoolResult
                ? evaluator::Value::createBoolean(response.resultBool)
                : evaluator::Value::createString(response.resultText);
        });
}

void QualitativeRuntime::reset()
{
    auto& state = runtimeState();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.policy = QualitativePolicy{};
    state.provider.reset();
    state.callCount = 0;
    state.lastSnapshot = std::nullopt;
}

int QualitativeRuntime::callCount()
{
    auto& state = runtimeState();
    std::lock_guard<std::mutex> lock(state.mutex);
    return state.callCount;
}

std::optional<FailureSnapshot> QualitativeRuntime::lastSnapshot()
{
    auto& state = runtimeState();
    std::lock_guard<std::mutex> lock(state.mutex);
    return state.lastSnapshot;
}

} // namespace korean_ir
} // namespace kingsejong
