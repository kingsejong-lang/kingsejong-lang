/**
 * @file AssertBuiltins.cpp
 * @brief 테스트 단언 내장 함수
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "evaluator/builtins/BuiltinSupport.h"
#include "common/FloatFormat.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace kingsejong {
namespace evaluator {
namespace builtins {

// ============================================================================
// 테스트 프레임워크 - Assert 함수
// ============================================================================

/**
 * @brief assert(조건, 메시지) - 조건이 거짓이면 에러
 */
static Value builtin_assert(const std::vector<Value>& args)
{
    if (args.size() < 1 || args.size() > 2) {
        throw std::runtime_error("assert(조건, [메시지]): 1-2개의 인자가 필요합니다");
    }

    bool condition = args[0].isTruthy();

    if (!condition) {
        std::string message = "Assertion failed";
        if (args.size() == 2 && args[1].isString()) {
            message = args[1].asString();
        }
        throw std::runtime_error(message);
    }

    return Value::createNull();
}

/**
 * @brief assert_같음(실제, 기대) - 두 값이 같은지 확인
 */
static Value builtin_assert_같음(const std::vector<Value>& args)
{
    if (args.size() != 2) {
        throw std::runtime_error("assert_같음(실제, 기대): 2개의 인자가 필요합니다");
    }

    const Value& actual = args[0];
    const Value& expected = args[1];

    // 값 비교
    bool equal = false;

    // 타입별 비교
    if (actual.isInteger() && expected.isInteger()) {
        equal = (actual.asInteger() == expected.asInteger());
    } else if (actual.isFloat() && expected.isFloat()) {
        equal = (actual.asFloat() == expected.asFloat());
    } else if (actual.isString() && expected.isString()) {
        equal = (actual.asString() == expected.asString());
    } else if (actual.isBoolean() && expected.isBoolean()) {
        equal = (actual.asBoolean() == expected.asBoolean());
    } else if (actual.isNull() && expected.isNull()) {
        equal = true;
    } else if (actual.isArray() && expected.isArray()) {
        // 배열 비교
        auto actualArr = actual.asArray();
        auto expectedArr = expected.asArray();
        if (actualArr.size() != expectedArr.size()) {
            equal = false;
        } else {
            equal = true;
            for (size_t i = 0; i < actualArr.size(); i++) {
                std::vector<Value> compareArgs = {actualArr[i], expectedArr[i]};
                try {
                    builtin_assert_같음(compareArgs);
                } catch (...) {
                    equal = false;
                    break;
                }
            }
        }
    } else {
        // 타입이 다르면 실패
        equal = false;
    }

    if (!equal) {
        std::string message = "값이 다릅니다. 기대: " + expected.toString() +
                            ", 실제: " + actual.toString();
        throw std::runtime_error(message);
    }

    return Value::createNull();
}

/**
 * @brief assert_다름(실제, 기대) - 두 값이 다른지 확인
 */
static Value builtin_assert_다름(const std::vector<Value>& args)
{
    if (args.size() != 2) {
        throw std::runtime_error("assert_다름(실제, 기대): 2개의 인자가 필요합니다");
    }

    try {
        builtin_assert_같음(args);
        // 같으면 에러
        std::string message = "값이 같습니다: " + args[0].toString();
        throw std::runtime_error(message);
    } catch (const std::runtime_error& e) {
        std::string errMsg = e.what();
        // "값이 다릅니다"로 시작하면 성공
        if (errMsg.find("값이 다릅니다") == 0) {
            return Value::createNull();
        }
        // 그 외는 재발생
        throw;
    }
}

/**
 * @brief assert_근사(실제, 기대[, 허용오차]) - 두 수가 허용오차 안에서 같은지 확인
 *
 * 실수 == 는 정확히 비교하므로, 계산 오차가 섞인 실수 결과는 이 함수로 확인한다.
 * |실제 - 기대| <= 허용오차 * max(1, |실제|, |기대|) 이면 통과한다(작은 수는 절대 오차, 큰 수는 상대 오차).
 * 허용오차를 빼면 1e-9. 무한대는 같은 부호의 무한대와만 같고, NaN 은 무엇과도 같지 않다.
 */
static Value builtin_assert_근사(const std::vector<Value>& args)
{
    if (args.size() != 2 && args.size() != 3) {
        throw std::runtime_error("assert_근사(실제, 기대[, 허용오차]): 2개 또는 3개의 인자가 필요합니다");
    }
    auto toNumber = [](const Value& v, const char* name) {
        if (v.isInteger()) return static_cast<double>(v.asInteger());
        if (v.isFloat()) return v.asFloat();
        throw std::runtime_error(std::string("assert_근사(): ") + name + " 는 수여야 합니다");
    };
    double actual = toNumber(args[0], "실제");
    double expected = toNumber(args[1], "기대");
    double tolerance = args.size() == 3 ? toNumber(args[2], "허용오차") : 1e-9;
    if (!(tolerance >= 0.0)) {
        throw std::runtime_error("assert_근사(): 허용오차는 0 이상이어야 합니다");
    }

    bool close = actual == expected;
    if (!close && std::isfinite(actual) && std::isfinite(expected)) {
        double scale = std::max({1.0, std::abs(actual), std::abs(expected)});
        close = std::abs(actual - expected) <= tolerance * scale;
    }
    if (!close) {
        throw std::runtime_error("값이 허용오차 밖입니다. 기대: " + args[1].toString() +
                                 ", 실제: " + args[0].toString() +
                                 ", 허용오차: " + common::formatFloat(tolerance));
    }
    return Value::createNull();
}

/**
 * @brief assert_참(값) - 값이 참인지 확인
 */
static Value builtin_assert_참(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("assert_참(값): 1개의 인자가 필요합니다");
    }

    if (!args[0].isTruthy()) {
        std::string message = "값이 거짓입니다: " + args[0].toString();
        throw std::runtime_error(message);
    }

    return Value::createNull();
}

/**
 * @brief assert_거짓(값) - 값이 거짓인지 확인
 */
static Value builtin_assert_거짓(const std::vector<Value>& args)
{
    if (args.size() != 1) {
        throw std::runtime_error("assert_거짓(값): 1개의 인자가 필요합니다");
    }

    if (args[0].isTruthy()) {
        std::string message = "값이 참입니다: " + args[0].toString();
        throw std::runtime_error(message);
    }

    return Value::createNull();
}

void registerAssertBuiltins()
{
    // ========== 테스트 프레임워크 ==========
    Builtin::registerBuiltin("assert", builtin_assert);
    Builtin::registerBuiltin("assert_같음", builtin_assert_같음);
    Builtin::registerBuiltin("assert_다름", builtin_assert_다름);
    Builtin::registerBuiltin("assert_근사", builtin_assert_근사);
    Builtin::registerBuiltin("assert_참", builtin_assert_참);
    Builtin::registerBuiltin("assert_거짓", builtin_assert_거짓);
}

} // namespace builtins
} // namespace evaluator
} // namespace kingsejong
