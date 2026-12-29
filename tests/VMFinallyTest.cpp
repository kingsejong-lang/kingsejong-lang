/**
 * @file VMFinallyTest.cpp
 * @brief 바이트코드 VM 의 마지막 블록이 보류한 반환·예외를 다루는 테스트
 *
 * 마지막 블록이 도는 동안 VM 은 그 뒤에 이어 갈 일(반환 또는 다시 던지기)을 하나 보류한다. 블록이
 * 스스로 반환하거나 던지거나 중단·계속으로 벗어나면 보류한 일은 버려져야 하고, 바깥 마지막 블록이
 * 보류한 일은 그대로 남아야 한다. 모든 프로그램은 평가기와 VM 에서 같은 결과를 내야 한다.
 */

#include <gtest/gtest.h>
#include "bytecode/Chunk.h"
#include "bytecode/Compiler.h"
#include "bytecode/VM.h"
#include "error/Error.h"
#include "evaluator/Builtin.h"
#include "evaluator/Evaluator.h"
#include "lexer/Lexer.h"
#include "module/ModuleLoader.h"
#include "parser/Parser.h"
#include "support/TestTempDir.h"
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

using namespace kingsejong;

namespace {

/// 프로그램은 전역 배열 '기록' 에 값을 남긴다. 잡히지 않은 에러로 끝나면 그 메시지를 뒤에 붙인다
const char* const kPrologue = "기록 = []\n";

std::unique_ptr<ast::Program> parse(const std::string& source)
{
    evaluator::Builtin::registerAllBuiltins();
    lexer::Lexer lexer(source, "test.ksj");
    parser::Parser parser(lexer);
    auto program = parser.parseProgram();
    EXPECT_TRUE(parser.errors().empty()) << (parser.errors().empty() ? "" : parser.errors()[0]);
    return program;
}

std::string runEvaluator(const std::string& source, module::ModuleLoader* loader)
{
    auto program = parse(source);
    auto env = std::make_shared<evaluator::Environment>();
    // 테스트가 env 를 쥐고 있어 평가기 소멸자가 함수-환경 순환 참조를 끊지 못하므로 직접 비운다
    struct ClearOnExit
    {
        std::shared_ptr<evaluator::Environment> env;
        ~ClearOnExit() { env->clear(); }
    } clearOnExit{env};
    std::string failure;
    {
        evaluator::Evaluator evaluator(env);
        evaluator.setModuleLoader(loader);
        try
        {
            evaluator.evalProgram(program.get());
        }
        catch (const error::KingSejongError& e)
        {
            failure = std::string(" 오류: ") + e.what();
        }
    }
    return env->get("기록").toString() + failure;
}

std::string runVm(const std::string& source, module::ModuleLoader* loader)
{
    auto program = parse(source);
    bytecode::Chunk chunk;
    bytecode::Compiler compiler;
    if (!compiler.compile(program.get(), &chunk))
    {
        return "컴파일 오류: " + (compiler.errors().empty() ? std::string() : compiler.errors()[0]);
    }
    bytecode::VM vm;
    vm.setModuleLoader(loader);
    vm.run(&chunk);
    std::string failure = vm.lastError() ? std::string(" 오류: ") + vm.lastError()->what() : "";
    return vm.globals()->get("기록").toString() + failure;
}

/// 두 실행기가 모두 expected 를 남기는지 본다
void expectBoth(const std::string& body, const std::string& expected)
{
    const std::string source = kPrologue + body;
    EXPECT_EQ(runEvaluator(source, nullptr), expected) << "평가기\n" << source;
    EXPECT_EQ(runVm(source, nullptr), expected) << "VM\n" << source;
}

} // namespace

// ============================================================================
// 마지막 블록이 앞의 반환·예외를 덮어쓴 뒤, 정상으로 끝난 시도 문이 그 일을 되살리지 않는다
// ============================================================================

TEST(VMFinallyTest, ReturnInFinallyShouldDiscardEarlierReturn)
{
    expectBoth(R"(함수 f() { 시도 { 반환 1 } 마지막 { 반환 2 } }
기록에 덧붙인다(f())
시도 { 기록에 덧붙인다("t") } 마지막 { 기록에 덧붙인다("f") }
기록에 덧붙인다("끝")
)", "[2, t, f, 끝]");
}

TEST(VMFinallyTest, ReturnInFinallyShouldDiscardException)
{
    expectBoth(R"(함수 f() { 시도 { 던지다 "a" } 마지막 { 반환 9 } }
기록에 덧붙인다(f())
시도 { 기록에 덧붙인다("t") } 마지막 { 기록에 덧붙인다("f") }
기록에 덧붙인다("끝")
)", "[9, t, f, 끝]");
}

TEST(VMFinallyTest, ThrowInFinallyShouldReplaceException)
{
    expectBoth(R"(시도 {
    시도 { 던지다 "첫" } 마지막 { 던지다 "둘" }
} 오류 (e) { 기록에 덧붙인다(e) }
시도 { 기록에 덧붙인다("t") } 마지막 { 기록에 덧붙인다("f") }
기록에 덧붙인다("끝")
)", "[Error: 둘, t, f, 끝]");
}

TEST(VMFinallyTest, UncaughtExceptionShouldPropagateAfterFinally)
{
    expectBoth(R"(시도 { 던지다 "x" } 마지막 { 기록에 덧붙인다("정리") }
기록에 덧붙인다("닿지 않음")
)", "[정리] 오류: Error: x");
}

// ============================================================================
// 정상으로 끝난 시도 문은 바깥 마지막 블록이 보류한 일을 꺼내지 않는다
// ============================================================================

TEST(VMFinallyTest, NormalFinallyShouldNotRunPendingReturnOfOuterFinally)
{
    expectBoth(R"(함수 h() {
    시도 { 기록에 덧붙인다("h") } 마지막 { 기록에 덧붙인다("h 마지막") }
    반환 5
}
함수 g() {
    시도 { 반환 1 } 마지막 {
        기록에 덧붙인다(h())
        기록에 덧붙인다("g 끝")
    }
}
기록에 덧붙인다(g())
)", "[h, h 마지막, 5, g 끝, 1]");
}

TEST(VMFinallyTest, NormalFinallyShouldNotRunPendingThrowOfOuterFinally)
{
    expectBoth(R"(시도 {
    시도 { 던지다 "밖" } 마지막 {
        시도 { 기록에 덧붙인다("안") } 마지막 { 기록에 덧붙인다("안 마지막") }
        기록에 덧붙인다("나머지")
    }
} 오류 (e) { 기록에 덧붙인다(e) }
)", "[안, 안 마지막, 나머지, Error: 밖]");
}

// ============================================================================
// 보류한 일을 버리는 자리 다섯. 바깥 마지막 블록이 "밖" 을 돌려줄 일을 보류한 동안 안쪽에서 보류한
// 일을 덮어쓴다. 버리지 않은 일이 있으면 바깥 블록이 끝날 때 "밖" 대신 그것이 실행된다
// ============================================================================

TEST(VMFinallyTest, EndingFrameShouldDropPendingOfThatFrame)
{
    expectBoth(R"(함수 덮음() { 시도 { 반환 1 } 마지막 { 반환 2 } }
함수 시험() { 시도 { 반환 "밖" } 마지막 { 기록에 덧붙인다(덮음()) } }
기록에 덧붙인다(시험())
)", "[2, 밖]");
}

TEST(VMFinallyTest, ReturnEnteringOuterFinallyShouldDropPendingOfInnerTry)
{
    expectBoth(R"(함수 시험() {
    시도 { 반환 "밖" } 마지막 {
        반복 (참) {
            시도 {
                시도 { 반환 1 } 마지막 { 반환 2 }
            } 마지막 { 중단 }
        }
    }
}
기록에 덧붙인다(시험())
)", "[밖]");
}

TEST(VMFinallyTest, UnwindingToHandlerShouldDropPendingOfInnerTry)
{
    expectBoth(R"(함수 시험() {
    시도 { 반환 "밖" } 마지막 {
        시도 {
            시도 { 던지다 "b" } 마지막 { 던지다 "c" }
        } 오류 (e) { 기록에 덧붙인다(e) }
    }
}
기록에 덧붙인다(시험())
)", "[Error: c, 밖]");
}

TEST(VMFinallyTest, RejectingAsyncFrameShouldDropPendingOfThatFrame)
{
    expectBoth(R"(비동기 함수 거부() { 시도 { 반환 1 } 마지막 { 던지다 "e" } }
함수 시험() {
    시도 { 반환 "밖" } 마지막 {
        약속 = 거부()
        기록에 덧붙인다(타입(약속))
        시도 { 대기 약속 } 오류 (e) { 기록에 덧붙인다(e) }
    }
}
기록에 덧붙인다(시험())
)", "[프로미스, Error: e, 밖]");
}

TEST(VMFinallyTest, LoopControlLeavingFinallyShouldDropItsPending)
{
    expectBoth(R"(함수 시험() {
    시도 { 반환 "밖" } 마지막 {
        i가 1부터 2까지 { 시도 { 던지다 "d" } 마지막 { 계속 } }
    }
}
기록에 덧붙인다(시험())
)", "[밖]");
}

// ============================================================================
// 마지막 블록 안의 중단·계속
// ============================================================================

TEST(VMFinallyTest, LoopControlInFinallyShouldDiscardException)
{
    expectBoth(R"(i가 1부터 3까지 {
    시도 {
        기록에 덧붙인다(i)
        던지다 "버림"
    } 마지막 {
        만약 (i == 2) { 중단 }
        계속
    }
}
기록에 덧붙인다("끝")
)", "[1, 2, 끝]");
}

TEST(VMFinallyTest, BreakInFinallyShouldDiscardReturn)
{
    expectBoth(R"(함수 f() {
    반복 (참) { 시도 { 반환 1 } 마지막 { 중단 } }
    반환 2
}
기록에 덧붙인다(f())
)", "[2]");
}

TEST(VMFinallyTest, BreakShouldLeaveEveryEnclosingFinally)
{
    // 두 겹의 마지막 블록을 한 번에 벗어난다. 안쪽 시도 문의 마지막 블록은 벗어나면서 돈다
    expectBoth(R"(함수 시험() {
    시도 { 반환 "밖" } 마지막 {
        반복 (참) {
            시도 { 던지다 "a" } 마지막 {
                시도 { 던지다 "b" } 마지막 {
                    시도 { 중단 } 마지막 { 기록에 덧붙인다("정리") }
                }
            }
        }
        기록에 덧붙인다("반복 뒤")
    }
}
기록에 덧붙인다(시험())
)", "[정리, 반복 뒤, 밖]");
}

TEST(VMFinallyTest, LoopInsideFinallyShouldKeepPending)
{
    // 반복문이 마지막 블록 안에 통째로 들어 있으면 중단은 그 블록을 벗어나지 않는다
    expectBoth(R"(함수 시험() {
    시도 { 반환 "밖" } 마지막 {
        i가 1부터 3까지 {
            만약 (i == 2) { 중단 }
            기록에 덧붙인다(i)
        }
        기록에 덧붙인다("반복 뒤")
    }
}
기록에 덧붙인다(시험())
)", "[1, 반복 뒤, 밖]");
}

// ============================================================================
// 재귀, 비동기 함수, 모듈
// ============================================================================

TEST(VMFinallyTest, RecursiveCallsInFinallyShouldKeepPendingOfEachCall)
{
    // 홀수 단계는 마지막 블록의 반환이 덮어쓰고, 짝수 단계는 보류한 반환이 그대로 나간다
    expectBoth(R"(함수 단계(n) {
    시도 { 반환 n } 마지막 {
        만약 (n > 0) { 기록에 덧붙인다(단계(n - 1)) }
        만약 (n % 2 == 1) { 반환 n * 10 }
    }
}
기록에 덧붙인다(단계(4))
)", "[0, 10, 2, 30, 4]");
}

TEST(VMFinallyTest, AsyncFunctionShouldResolveWithReturnInFinally)
{
    expectBoth(R"(비동기 함수 덮음() { 시도 { 던지다 "a" } 마지막 { 반환 2 } }
비동기 함수 정상() {
    시도 { 기록에 덧붙인다("t") } 마지막 { 기록에 덧붙인다("f") }
    반환 3
}
기록에 덧붙인다(대기 덮음())
기록에 덧붙인다(대기 정상())
기록에 덧붙인다("끝")
)", "[2, t, f, 3, 끝]");
}

/// 모듈 파일을 임시 디렉터리에 만들고 그 디렉터리를 검색 경로로 쓴다
class VMFinallyModuleTest : public ::testing::Test
{
protected:
    std::filesystem::path dir_;

    void SetUp() override { dir_ = kingsejong::test::uniqueTestDir("kingsejong_vm_finally"); }
    void TearDown() override { std::filesystem::remove_all(dir_); }

    void writeModule(const std::string& name, const std::string& source)
    {
        std::ofstream file(dir_ / (name + ".ksj"));
        file << source;
    }

    /// 실행기마다 새 로더를 쓴다 (로더는 한 번 불러온 모듈을 다시 돌리지 않는다)
    void expectBothWithModules(const std::string& body, const std::string& expected)
    {
        const std::string source = kPrologue + body;
        module::ModuleLoader evaluatorLoader(dir_.generic_string());
        EXPECT_EQ(runEvaluator(source, &evaluatorLoader), expected) << "평가기\n" << source;
        module::ModuleLoader vmLoader(dir_.generic_string());
        EXPECT_EQ(runVm(source, &vmLoader), expected) << "VM\n" << source;
    }
};

TEST_F(VMFinallyModuleTest, ModuleTopLevelShouldRunToTheEnd)
{
    writeModule("모듈", R"(남김 = []
함수 덮음() { 시도 { 던지다 "a" } 마지막 { 반환 2 } }
남김에 덧붙인다(덮음())
시도 { 남김에 덧붙인다("t") } 마지막 { 남김에 덧붙인다("f") }
남김에 덧붙인다("끝")
)");
    expectBothWithModules(R"(가져오기 "모듈"
기록 = 남김
)", "[2, t, f, 끝]");
}

TEST_F(VMFinallyModuleTest, ModuleFunctionShouldNotDisturbPendingOfCaller)
{
    writeModule("모듈", R"(함수 덮음() { 시도 { 반환 1 } 마지막 { 반환 2 } }
함수 정상() {
    결과 = 0
    시도 { 결과 = 3 } 마지막 { 결과 = 결과 + 1 }
    반환 결과
}
)");
    expectBothWithModules(R"(가져오기 "모듈"
함수 시험() {
    시도 { 반환 "밖" } 마지막 {
        기록에 덧붙인다(덮음())
        기록에 덧붙인다(정상())
    }
}
기록에 덧붙인다(시험())
)", "[2, 4, 밖]");
}
