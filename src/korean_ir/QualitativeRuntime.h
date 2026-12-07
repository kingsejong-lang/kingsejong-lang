#pragma once

/**
 * @file QualitativeRuntime.h
 * @brief Layer 3 sandboxed runtime bridge for explicit non-deterministic `판단한다(...)` qualitative effects.
 * @author KingSejong Team
 * @date 2026-12-07
 */

#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <vector>

namespace kingsejong {
namespace korean_ir {

/**
 * @struct QualitativePolicy
 * @brief Authorization, rate limit, domain allowlist, and snapshot settings for Layer 3 qualitative calls.
 */
struct QualitativePolicy
{
    bool allowed = false;                   ///< Must be explicitly enabled via `--allow-qualitative`.
    int maxCallsPerRun = 10;                ///< Maximum allowed `판단한다(...)` invocations per process run.
    std::vector<std::string> allowedDomains;///< Allowed external provider hostnames when `providerUrl` is configured.
    std::string providerUrl;                ///< Optional remote endpoint URL checked against NetworkSecurityManager.
    std::string snapshotOutputPath;         ///< Optional JSON path where deterministic failure snapshots are written.
};

/**
 * @struct QualitativeRequest
 * @brief Normalized payload passed to a QualitativeProvider implementation.
 */
struct QualitativeRequest
{
    std::string prompt;   ///< Korean qualitative evaluation prompt string.
    int callIndex = 0;    ///< 1-based invocation index within the current run.
};

/**
 * @struct QualitativeResponse
 * @brief Outcome returned by a QualitativeProvider implementation.
 */
struct QualitativeResponse
{
    bool ok = false;           ///< True when evaluation succeeded.
    bool resultBool = false;   ///< Boolean judgment result when `hasBoolResult` is true.
    bool hasBoolResult = true; ///< True to return boolean Value, false to return string `resultText`.
    std::string resultText;    ///< Textual judgment result or rationale.
    std::string errorMessage;  ///< Non-empty error detail when `ok` is false.
};

/**
 * @struct FailureSnapshot
 * @brief Deterministic debugging snapshot captured whenever a Layer 3 qualitative call is denied or fails.
 */
struct FailureSnapshot
{
    std::string prompt;        ///< Qualitative prompt that failed or was denied.
    std::string providerName;  ///< Name of the active QualitativeProvider.
    std::string reason;        ///< Failure or policy denial reason.
    int callIndex = 0;         ///< 1-based call index at failure time.
    bool policyAllowed = false;///< Whether policy allowed qualitative calls at failure time.

    /**
     * @brief Serialize this FailureSnapshot to canonical JSON.
     * @return JSON object containing deterministic snapshot fields.
     */
    nlohmann::json toJson() const;
};

/**
 * @class QualitativeProvider
 * @brief Abstract provider interface for executing explicit Layer 3 `판단한다(...)` judgments.
 */
class QualitativeProvider
{
public:
    /**
     * @brief Virtual destructor.
     */
    virtual ~QualitativeProvider() = default;

    /**
     * @brief Return a human-readable provider identifier (e.g., "mock", "external-http").
     * @return Provider name string.
     */
    virtual std::string name() const = 0;

    /**
     * @brief Execute a qualitative judgment request.
     * @param request Normalized QualitativeRequest payload.
     * @return QualitativeResponse indicating success/result or failure detail.
     */
    virtual QualitativeResponse evaluate(const QualitativeRequest& request) = 0;
};

/**
 * @class MockQualitativeProvider
 * @brief Deterministic offline provider for testing Layer 3 policy enforcement, VM parity, and failure snapshots.
 */
class MockQualitativeProvider : public QualitativeProvider
{
public:
    /**
     * @brief Construct a mock provider with a default boolean verdict and optional prompt overrides.
     * @param defaultVerdict Default boolean result when prompt is not in `responses`.
     * @param responses Optional map from exact prompt substring to boolean verdict.
     * @param failOnPrompt Optional prompt substring that triggers a simulated provider failure.
     */
    explicit MockQualitativeProvider(
        bool defaultVerdict = true,
        std::map<std::string, bool> responses = {},
        std::string failOnPrompt = "");

    /**
     * @brief Return `"mock"`.
     * @return Provider identifier.
     */
    std::string name() const override { return "mock"; }

    /**
     * @brief Deterministically evaluate a qualitative prompt using configured mock rules.
     * @param request QualitativeRequest payload.
     * @return Deterministic QualitativeResponse.
     */
    QualitativeResponse evaluate(const QualitativeRequest& request) override;

private:
    bool defaultVerdict_;                   ///< Fallback boolean judgment when no override matches.
    std::map<std::string, bool> responses_; ///< Prompt substring to boolean verdict overrides.
    std::string failOnPrompt_;              ///< Substring that intentionally triggers a failure response.
};

/**
 * @class QualitativeRuntime
 * @brief Policy-enforced runtime registry bridging `판단한다(...)` into KingSejong builtins without modifying core evaluator code.
 */
class QualitativeRuntime
{
public:
    /**
     * @brief Install the `판단한다` builtin function under the given policy and provider.
     * @param policy Authorization, rate limit, domain, and snapshot configuration.
     * @param provider Provider implementation invoked when policy checks pass.
     */
    static void installBuiltin(QualitativePolicy policy, std::shared_ptr<QualitativeProvider> provider);

    /**
     * @brief Reset call counters, active policy, provider, and last failure snapshot.
     */
    static void reset();

    /**
     * @brief Return the number of `판단한다(...)` calls attempted since the last install or reset.
     * @return Attempted call count.
     */
    static int callCount();

    /**
     * @brief Return the most recently captured FailureSnapshot, if any.
     * @return Optional FailureSnapshot.
     */
    static std::optional<FailureSnapshot> lastSnapshot();
};

} // namespace korean_ir
} // namespace kingsejong
