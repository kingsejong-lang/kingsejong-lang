/**
 * @file Builtin.cpp
 * @brief KingSejong 언어 내장 함수 구현
 * @author KingSejong Team
 * @date 2025-11-09
 */

#include "Builtin.h"
#include "evaluator/builtins/BuiltinSupport.h"
#include <utility>

namespace kingsejong {
namespace evaluator {

// Static 멤버 초기화
std::unordered_map<std::string, Value> Builtin::builtins_;
std::vector<std::string> Builtin::commandLineArguments_;

void Builtin::setCommandLineArguments(std::vector<std::string> arguments)
{
    commandLineArguments_ = std::move(arguments);
}

const std::vector<std::string>& Builtin::commandLineArguments()
{
    return commandLineArguments_;
}

// ============================================================================
// 내장 함수 관리
// ============================================================================

void Builtin::registerBuiltin(const std::string& name, Value::BuiltinFn fn)
{
    builtins_[name] = Value::createBuiltinFunction(fn);
}

Value Builtin::getBuiltin(const std::string& name)
{
    auto it = builtins_.find(name);
    if (it != builtins_.end())
    {
        return it->second;
    }
    return Value::createNull();
}

bool Builtin::hasBuiltin(const std::string& name)
{
    return builtins_.find(name) != builtins_.end();
}

// ============================================================================
// 내장 함수 등록
// ============================================================================

void Builtin::registerAllBuiltins()
{
    builtins::registerIoBuiltins();
    builtins::registerCoreBuiltins();
    builtins::registerDictBuiltins();
    builtins::registerStringBuiltins();
    builtins::registerNumberBuiltins();
    builtins::registerFileBuiltins();
    builtins::registerJsonBuiltins();
    builtins::registerTimeBuiltins();
    builtins::registerRegexBuiltins();
    builtins::registerCryptoBuiltins();
    builtins::registerHttpBuiltins();
    builtins::registerDbBuiltins();
    builtins::registerAssertBuiltins();
    builtins::registerSystemBuiltins();
}

} // namespace evaluator
} // namespace kingsejong
