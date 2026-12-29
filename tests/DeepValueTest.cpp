/**
 * @file DeepValueTest.cpp
 * @brief 순환하거나 깊이 중첩된 값의 출력, 비교, 해제 테스트
 *
 * 세 동작이 중첩 깊이만큼 네이티브 스택을 쓰면 프로세스가 세그멘테이션 오류로 죽는다.
 * 데이터의 순환은 참조 수로 해제되지 않으므로, 순환을 만든 테스트는 끝나기 전에 고리를 끊는다.
 */

#include <gtest/gtest.h>
#include "lexer/Lexer.h"
#include "parser/Parser.h"
#include "evaluator/Evaluator.h"
#include "evaluator/Builtin.h"
#include "bytecode/Compiler.h"
#include "bytecode/VM.h"
#include "common/ExecutionLimits.h"
#include "runtime/Environment.h"
#include "runtime/Value.h"
#include <functional>
#include <limits>
#include <thread>

using namespace kingsejong;
using evaluator::ClassDefinition;
using evaluator::ClassInstance;
using evaluator::Environment;
using evaluator::Function;
using evaluator::Promise;
using evaluator::Value;

namespace {

constexpr int kDepth = 100000;

using Dict = std::unordered_map<std::string, Value>;
using Wrap = std::function<Value(const Value&)>;

Value integer(int64_t n) { return Value::createInteger(n); }
Value array(const std::vector<Value>& elements) { return Value::createArray(elements); }
Value dict(const Dict& entries) { return Value::createDictionary(entries); }

Value fulfilled(const Value& value)
{
    auto promise = std::make_shared<Promise>();
    promise->resolve(value);
    return Value::createPromise(promise);
}

Value rejected(const Value& reason)
{
    auto promise = std::make_shared<Promise>();
    promise->reject(reason);
    return Value::createPromise(promise);
}

/// 필드 '왼', '오른' 을 가진 인스턴스
Value pairInstance(const Value& left, const Value& right)
{
    static const auto definition = std::make_shared<ClassDefinition>(
        "쌍", std::vector<std::string>{"왼", "오른"},
        std::unordered_map<std::string, std::shared_ptr<Function>>{});
    auto instance = std::make_shared<ClassInstance>(definition);
    instance->setField("왼", left);
    instance->setField("오른", right);
    return Value::createClassInstance(instance);
}

/// value 를 변수로 가진 환경을 붙잡는 함수
Value closureOver(const Value& value)
{
    auto env = std::make_shared<Environment>();
    env->set("값", value);
    return Value::createFunction(std::make_shared<Function>(std::vector<std::string>{}, nullptr, env));
}

Value nest(Value value, const Wrap& wrap, int depth = kDepth)
{
    for (int i = 0; i < depth; ++i)
    {
        value = wrap(value);
    }
    return value;
}

/// wrap 으로 깊이 감싼 값을 놓으면 가장 안쪽 값까지 해제되는지 본다
void expectReleased(const Wrap& wrap)
{
    auto sentinel = std::make_shared<Promise>();
    std::weak_ptr<Promise> watch = sentinel;
    Value value = nest(Value::createPromise(std::move(sentinel)), wrap);
    EXPECT_FALSE(watch.expired());
    value = Value::createNull();
    EXPECT_TRUE(watch.expired());
}

/**
 * @brief 수를 하나씩 담은 컨테이너를 차례로 이어 만든 고리. 사라질 때 고리를 끊는다
 *
 * 배열은 [수, 다음], 딕셔너리는 {"값": 수, "다음": 다음} 이다.
 */
class Ring
{
public:
    enum class Kind { ARRAYS, DICTIONARIES, ALTERNATING };

    explicit Ring(const std::vector<int>& numbers, Kind kind = Kind::ARRAYS)
    {
        for (size_t i = 0; i < numbers.size(); ++i)
        {
            const bool isDict = kind == Kind::DICTIONARIES || (kind == Kind::ALTERNATING && i % 2 == 1);
            nodes_.push_back(isDict ? dict({{"값", integer(numbers[i])}}) : array({integer(numbers[i])}));
        }
        for (size_t i = 0; i < nodes_.size(); ++i)
        {
            const Value& next = nodes_[(i + 1) % nodes_.size()];
            if (nodes_[i].isArray()) nodes_[i].asArray().push_back(next);
            else nodes_[i].asDictionary()["다음"] = next;
        }
    }

    ~Ring()
    {
        for (Value& node : nodes_)
        {
            if (node.isArray()) node.asArray().clear();
            else node.asDictionary().clear();
        }
    }

    Ring(const Ring&) = delete;
    Ring& operator=(const Ring&) = delete;

    const Value& head() const { return nodes_.front(); }

private:
    std::vector<Value> nodes_;
};

/// 0 을 count 개 담고 마지막만 last 로 바꾼 목록
std::vector<int> zerosEndingWith(size_t count, int last)
{
    std::vector<int> numbers(count, 0);
    numbers.back() = last;
    return numbers;
}

/// 새니타이저나 Valgrind 처럼 느린 실행에서 기본 시간 한도(5초)에 걸리지 않게 한도를 푼다
class UnlimitedExecution
{
public:
    UnlimitedExecution() { common::ExecutionLimits::current() = common::ExecutionLimits::unlimited(); }
    ~UnlimitedExecution() { common::ExecutionLimits::current() = saved_; }
    UnlimitedExecution(const UnlimitedExecution&) = delete;
    UnlimitedExecution& operator=(const UnlimitedExecution&) = delete;

private:
    common::ExecutionLimits saved_ = common::ExecutionLimits::current();
};

/// 평가기로 돌리고 전역 변수 '기록' 을 문자열로 돌려준다
std::string runEvaluator(const std::string& source)
{
    UnlimitedExecution unlimited;
    evaluator::Builtin::registerAllBuiltins();
    lexer::Lexer lexer(source);
    parser::Parser parser(lexer);
    auto program = parser.parseProgram();
    EXPECT_TRUE(parser.errors().empty()) << (parser.errors().empty() ? "" : parser.errors()[0]);
    auto env = std::make_shared<Environment>();
    // 테스트가 env 를 쥐고 있어 평가기 소멸자가 함수-환경 순환 참조를 끊지 못하므로 직접 비운다 (예외로 끝나도)
    struct ClearOnExit
    {
        std::shared_ptr<Environment> env;
        ~ClearOnExit() { env->clear(); }
    } clearOnExit{env};
    {
        evaluator::Evaluator evaluator(env);
        evaluator.evalProgram(program.get());
    }
    return env->get("기록").toString();
}

/// VM 으로 돌리고 전역 변수 '기록' 을 문자열로 돌려준다
std::string runVm(const std::string& source)
{
    UnlimitedExecution unlimited;
    evaluator::Builtin::registerAllBuiltins();
    lexer::Lexer lexer(source);
    parser::Parser parser(lexer);
    auto program = parser.parseProgram();
    EXPECT_TRUE(parser.errors().empty());
    bytecode::Chunk chunk;
    bytecode::Compiler compiler;
    if (!compiler.compile(program.get(), &chunk))
    {
        return "COMPILE_ERROR: " + (compiler.errors().empty() ? std::string() : compiler.errors()[0]);
    }
    bytecode::VM vm;
    vm.run(&chunk);
    return vm.globals()->get("기록").toString();
}

/// 평가기와 VM 이 같은 결과를 내는지 확인하고 그 결과를 돌려준다
std::string runBoth(const std::string& source)
{
    std::string evaluated = runEvaluator(source);
    EXPECT_EQ(runVm(source), evaluated) << source;
    return evaluated;
}

} // namespace

// ============================================================================
// 출력
// ============================================================================

TEST(DeepValueTest, PrintsCyclicArray)
{
    Value a = array({integer(1)});
    a.asArray().push_back(a);
    EXPECT_EQ(a.toString(), "[1, [...]]");
    EXPECT_EQ(array({a, integer(2)}).toString(), "[[1, [...]], 2]");
    a.asArray().clear();
}

TEST(DeepValueTest, PrintsCyclicDictionary)
{
    Value d = dict({{"가", integer(1)}});
    d.asDictionary()["나"] = d;
    EXPECT_EQ(d.toString(), "{\"가\": 1, \"나\": {...}}");
    d.asDictionary().clear();
}

TEST(DeepValueTest, PrintsCycleThroughPromise)
{
    Value a = array({});
    Value p = fulfilled(a);
    a.asArray().push_back(p);
    EXPECT_EQ(a.toString(), "[프로미스<이행됨: [...]>]");
    EXPECT_EQ(p.toString(), "프로미스<이행됨: [프로미스<...>]>");
    a.asArray()[0] = rejected(a);
    EXPECT_EQ(a.toString(), "[프로미스<거부됨: [...]>]");
    a.asArray().clear();
}

TEST(DeepValueTest, PrintsCycleOfDifferentContainers)
{
    Value a = array({integer(1)});
    Value d = dict({{"배열", a}});
    a.asArray().push_back(d);
    EXPECT_EQ(a.toString(), "[1, {\"배열\": [...]}]");
    EXPECT_EQ(d.toString(), "{\"배열\": [1, {...}]}");
    a.asArray().clear();
}

// 줄여 쓰는 것은 자기 조상을 다시 만났을 때뿐이다. 나란히 놓인 같은 값은 모두 출력한다
TEST(DeepValueTest, PrintsSharedValuesInFull)
{
    Value inner = array({integer(1)});
    EXPECT_EQ(array({inner, inner}).toString(), "[[1], [1]]");
    EXPECT_EQ(dict({{"가", inner}, {"나", inner}}).toString(), "{\"가\": [1], \"나\": [1]}");
    Value p = fulfilled(inner);
    EXPECT_EQ(array({p, inner, p}).toString(), "[프로미스<이행됨: [1]>, [1], 프로미스<이행됨: [1]>]");

    inner.asArray().push_back(inner);
    EXPECT_EQ(array({inner, inner}).toString(), "[[1, [...]], [1, [...]]]");
    inner.asArray().clear();
}

TEST(DeepValueTest, PrintsAcyclicValuesAsBefore)
{
    Value a = array({integer(1), Value::createFloat(2.5), Value::createString("글"), Value::createBoolean(true),
                     Value::createNull(), dict({{"나", array({integer(1)})}, {"가", dict({})}})});
    EXPECT_EQ(a.toString(), "[1, 2.5, 글, 참, 없음, {\"가\": {}, \"나\": [1]}]");
    EXPECT_EQ(array({}).toString(), "[]");
    EXPECT_EQ(dict({}).toString(), "{}");
    EXPECT_EQ(fulfilled(Value::createNull()).toString(), "프로미스<이행됨: 없음>");
    EXPECT_EQ(rejected(Value::createError("틀림")).toString(), "프로미스<거부됨: Error: 틀림>");
    EXPECT_EQ(array({Value::createPromise(std::make_shared<Promise>())}).toString(), "[프로미스<대기중>]");
}

TEST(DeepValueTest, PrintsDeepNesting)
{
    const std::string arrays = nest(array({}), [](const Value& v) { return array({v}); }).toString();
    EXPECT_EQ(arrays, std::string(kDepth + 1, '[') + std::string(kDepth + 1, ']'));

    const std::string dicts = nest(Value::createNull(), [](const Value& v) { return dict({{"안", v}}); }).toString();
    EXPECT_EQ(dicts.size(), kDepth * std::string("{\"안\": }").size() + std::string("없음").size());

    const std::string promises = nest(integer(1), fulfilled).toString();
    EXPECT_EQ(promises.size(), kDepth * std::string("프로미스<이행됨: >").size() + 1);
}

TEST(DeepValueTest, ThrowsAndCatchesErrorWithCyclicValue)
{
    EXPECT_EQ(runBoth("a = [1]\n"
                      "a에 덧붙인다(a)\n"
                      "기록 = \"\"\n"
                      "시도 { 던지다 문자열(a) } 오류 (e) { 기록 = 문자열(e) }\n"
                      "a[1] = 0\n"),
              "Error: [1, [...]]");
}

// ============================================================================
// 비교
// ============================================================================

TEST(DeepValueTest, ComparesDeepNesting)
{
    const Wrap inArray = [](const Value& v) { return array({v}); };
    EXPECT_TRUE(nest(integer(1), inArray).equals(nest(integer(1), inArray)));
    EXPECT_FALSE(nest(integer(1), inArray).equals(nest(integer(2), inArray)));

    const Wrap inDict = [](const Value& v) { return dict({{"안", v}}); };
    EXPECT_TRUE(nest(integer(1), inDict).equals(nest(integer(1), inDict)));
    EXPECT_FALSE(nest(integer(1), inDict).equals(nest(integer(2), inDict)));
}

TEST(DeepValueTest, ComparesCyclicValues)
{
    const auto cycle = [](int first) {
        Value a = array({integer(first)});
        a.asArray().push_back(dict({{"고리", a}}));
        return a;
    };
    Value a = cycle(1);
    Value b = cycle(1);
    Value c = cycle(2);
    EXPECT_TRUE(a.equals(a));
    EXPECT_TRUE(a.equals(b));
    EXPECT_FALSE(a.equals(c));
    a.asArray().clear();
    b.asArray().clear();
    c.asArray().clear();
}

TEST(DeepValueTest, ComparesByTheSameRules)
{
    EXPECT_TRUE(array({integer(1), array({integer(2)})}).equals(array({Value::createFloat(1.0), array({integer(2)})})));
    EXPECT_FALSE(array({integer(1), integer(2)}).equals(array({integer(1), integer(3)})));
    EXPECT_FALSE(array({integer(1)}).equals(array({integer(1), integer(1)})));
    EXPECT_FALSE(array({integer(1)}).equals(array({Value::createString("1")})));
    EXPECT_FALSE(array({}).equals(dict({})));
    EXPECT_TRUE(dict({{"가", array({integer(1)})}}).equals(dict({{"가", array({integer(1)})}})));
    EXPECT_FALSE(dict({{"가", array({integer(1)})}}).equals(dict({{"가", array({integer(2)})}})));
    EXPECT_FALSE(dict({{"가", integer(1)}}).equals(dict({{"나", integer(1)}})));

    // 앞의 컨테이너가 같아도 뒤에 다른 값이 있으면 거짓이다
    EXPECT_FALSE(array({array({integer(1)}), integer(1)}).equals(array({array({integer(1)}), integer(2)})));
    EXPECT_FALSE(array({array({integer(2)}), integer(1)}).equals(array({array({integer(1)}), integer(1)})));

    // 인스턴스와 프로미스는 같은 객체일 때만 같다
    Value instance = pairInstance(integer(1), integer(2));
    Value promise = fulfilled(integer(1));
    EXPECT_TRUE(array({instance, promise}).equals(array({instance, promise})));
    EXPECT_FALSE(array({instance}).equals(array({pairInstance(integer(1), integer(2))})));
    EXPECT_FALSE(array({promise}).equals(array({fulfilled(integer(1))})));
}

// 같은 컨테이너는 안을 보지 않으므로 NaN 이 들어 있어도 자기 자신과 같다
TEST(DeepValueTest, ComparesContainerWithNaN)
{
    Value nan = Value::createFloat(std::numeric_limits<double>::quiet_NaN());
    Value a = array({nan});
    EXPECT_FALSE(nan.equals(nan));
    EXPECT_TRUE(a.equals(a));
    EXPECT_TRUE(array({a}).equals(array({a})));
    EXPECT_FALSE(a.equals(array({nan})));
    Value d = dict({{"값", nan}});
    EXPECT_TRUE(d.equals(d));
    EXPECT_FALSE(d.equals(dict({{"값", nan}})));
}

// 한쪽이 같은 자식을 두 번 담아도 짝이 다르면 따로 비교한다
TEST(DeepValueTest, ComparesSameChildHeldTwice)
{
    const Value x = array({integer(1)});
    const Value same = array({integer(1)});
    const Value other = array({integer(2)});
    EXPECT_TRUE(array({x, x}).equals(array({same, same})));
    EXPECT_TRUE(array({x, x}).equals(array({same, array({integer(1)})})));
    EXPECT_FALSE(array({x, x}).equals(array({same, other})));
    EXPECT_FALSE(array({x, x}).equals(array({other, same})));
    EXPECT_FALSE(array({same, other}).equals(array({x, x})));
    EXPECT_FALSE(array({array({x, x}), x}).equals(array({array({same, same}), other})));
    EXPECT_TRUE(dict({{"왼", x}, {"오른", x}}).equals(dict({{"왼", same}, {"오른", same}})));
    EXPECT_FALSE(dict({{"왼", x}, {"오른", x}}).equals(dict({{"왼", same}, {"오른", other}})));
    EXPECT_FALSE(dict({{"왼", x}, {"오른", x}}).equals(dict({{"왼", other}, {"오른", same}})));
}

// 컨테이너를 많이 연 뒤에는 만난 쌍을 기억한다. 기억하기 시작하는 앞뒤에서 결과가 같은지 본다
TEST(DeepValueTest, ComparesRepeatedChildAfterManyContainers)
{
    const std::vector<std::function<Value(int)>> kinds = {
        [](int n) { return array({integer(n)}); },
        [](int n) { return dict({{"값", integer(n)}}); },
    };
    for (const auto& make : kinds)
    {
        const Value x = make(1);
        const Value same = make(1);
        const Value other = make(2);
        for (int before : {0, 1, 60, 61, 62, 63, 64, 65, 66, 200})
        {
            const auto after = [&](const Value& first, const Value& second) {
                std::vector<Value> elements;
                for (int i = 0; i < before; ++i)
                {
                    elements.push_back(array({integer(i)}));
                }
                elements.push_back(first);
                elements.push_back(second);
                return array(elements);
            };
            EXPECT_TRUE(after(x, x).equals(after(same, same))) << before;
            EXPECT_TRUE(after(x, x).equals(after(same, make(1)))) << before;
            EXPECT_FALSE(after(x, x).equals(after(same, other))) << before;
            EXPECT_FALSE(after(same, other).equals(after(x, x))) << before;
        }
    }
}

// 층마다 아래층을 두 번 담으므로 만난 쌍을 기억하지 않으면 끝나지 않는다
TEST(DeepValueTest, ComparesSharedLayers)
{
    for (int depth : {1, 62, 63, 64, 65, 66, 130})
    {
        const Wrap twice = [](const Value& v) { return array({v, v}); };
        const Value left = nest(array({integer(1)}), twice, depth);
        EXPECT_TRUE(left.equals(nest(array({integer(1)}), twice, depth))) << depth;
        EXPECT_FALSE(left.equals(nest(array({integer(2)}), twice, depth))) << depth;

        // 가장 오른쪽 끝의 값 하나만 다르다
        Value equalLayer = array({integer(1)});
        Value lastDiffers = array({integer(2)});
        for (int i = 0; i < depth; ++i)
        {
            lastDiffers = array({equalLayer, lastDiffers});
            equalLayer = array({equalLayer, equalLayer});
        }
        EXPECT_FALSE(left.equals(lastDiffers)) << depth;
        EXPECT_FALSE(lastDiffers.equals(left)) << depth;
    }
}

TEST(DeepValueTest, ComparesLongRings)
{
    for (const Ring::Kind kind : {Ring::Kind::ARRAYS, Ring::Kind::DICTIONARIES, Ring::Kind::ALTERNATING})
    {
        for (size_t length : {1, 2, 62, 63, 64, 65, 66, 130})
        {
            const Ring a(zerosEndingWith(length, 1), kind);
            const Ring b(zerosEndingWith(length, 1), kind);
            const Ring c(zerosEndingWith(length, 2), kind);
            EXPECT_TRUE(a.head().equals(b.head())) << length;
            EXPECT_FALSE(a.head().equals(c.head())) << length;
        }
    }
}

// 고리를 따라가며 만나는 값이 끝없이 같으면 고리의 길이가 달라도 같다
TEST(DeepValueTest, ComparesRingsOfDifferentLengths)
{
    const Ring one({0});
    const Ring two({0, 0});
    const Ring three({0, 0, 0});
    EXPECT_TRUE(one.head().equals(two.head()));
    EXPECT_TRUE(two.head().equals(three.head()));
    EXPECT_TRUE(Ring({1, 2}).head().equals(Ring({1, 2, 1, 2}).head()));
    EXPECT_FALSE(Ring({1, 2}).head().equals(Ring({1, 2, 1}).head()));
    EXPECT_FALSE(Ring({1, 2, 1}).head().equals(Ring({1, 2}).head()));

    const Ring shorter(std::vector<int>(63, 0));
    const Ring longer(std::vector<int>(65, 0));
    const Ring different(zerosEndingWith(65, 1));
    EXPECT_TRUE(shorter.head().equals(longer.head()));
    EXPECT_FALSE(shorter.head().equals(different.head()));
    EXPECT_FALSE(different.head().equals(shorter.head()));
}

TEST(DeepValueTest, ComparesRingsOfMixedContainers)
{
    const std::vector<int> numbers(100, 0);
    const Ring alternating(numbers, Ring::Kind::ALTERNATING);
    EXPECT_TRUE(alternating.head().equals(Ring(std::vector<int>(98, 0), Ring::Kind::ALTERNATING).head()));
    EXPECT_FALSE(alternating.head().equals(Ring(numbers, Ring::Kind::ARRAYS).head()));
    EXPECT_FALSE(alternating.head().equals(Ring(numbers, Ring::Kind::DICTIONARIES).head()));
    // 길이가 홀수면 마지막 배열 다음에 첫 배열이 와서 어긋난다
    EXPECT_FALSE(alternating.head().equals(Ring(std::vector<int>(99, 0), Ring::Kind::ALTERNATING).head()));
}

// ============================================================================
// 해제
// ============================================================================

TEST(DeepValueTest, ReleasesDeepArrays)
{
    expectReleased([](const Value& v) { return array({v}); });
}

TEST(DeepValueTest, ReleasesDeepDictionaries)
{
    expectReleased([](const Value& v) { return dict({{"안", v}}); });
}

TEST(DeepValueTest, ReleasesDeepPromises)
{
    expectReleased(fulfilled);
    expectReleased(rejected);
}

TEST(DeepValueTest, ReleasesLongInstanceList)
{
    expectReleased([](const Value& v) { return pairInstance(integer(0), v); });
}

TEST(DeepValueTest, ReleasesClosureChain)
{
    const size_t baseline = Environment::liveCount();
    expectReleased(closureOver);
    EXPECT_EQ(Environment::liveCount(), baseline);
}

TEST(DeepValueTest, ReleasesDeepScopes)
{
    const size_t baseline = Environment::liveCount();
    auto env = std::make_shared<Environment>();
    // 환경의 소멸자는 스택을 적게 써서 다른 값보다 깊어야 재귀가 드러난다
    for (int i = 0; i < 2 * kDepth; ++i)
    {
        env = env->createEnclosed();
    }
    env.reset();
    EXPECT_EQ(Environment::liveCount(), baseline);
}

// '상위' 프록시와 클래스 정의를 지나는 사슬
TEST(DeepValueTest, ReleasesChainThroughClassDefinitions)
{
    expectReleased([](const Value& v) {
        auto env = std::make_shared<Environment>();
        env->set("앞", v);
        auto method = std::make_shared<Function>(std::vector<std::string>{}, nullptr, env);
        auto definition = std::make_shared<ClassDefinition>(
            "사슬", std::vector<std::string>{},
            std::unordered_map<std::string, std::shared_ptr<Function>>{{"메서드", method}});
        auto target = std::make_shared<ClassInstance>(definition);
        return Value::createClassInstance(std::make_shared<ClassInstance>(definition, target));
    });
}

TEST(DeepValueTest, ReleasesMixedNesting)
{
    const size_t baseline = Environment::liveCount();
    int turn = 0;
    expectReleased([&turn](const Value& v) {
        switch (turn++ % 6)
        {
            case 0: return array({integer(1), v});
            case 1: return dict({{"안", v}, {"밖", integer(1)}});
            case 2: return fulfilled(v);
            case 3: return pairInstance(v, integer(1));
            case 4: return closureOver(v);
            default: return rejected(v);
        }
    });
    EXPECT_EQ(Environment::liveCount(), baseline);
}

// 한 컨테이너가 같은 자식을 두 번 담으면 어느 쪽에서도 마지막 주인으로 보이지 않는다
TEST(DeepValueTest, ReleasesSameChildHeldTwice)
{
    expectReleased([](const Value& v) { return array({v, v}); });
    expectReleased([](const Value& v) { return dict({{"왼", v}, {"오른", v}}); });
    expectReleased([](const Value& v) { return pairInstance(v, v); });
}

TEST(DeepValueTest, KeepsChildOwnedElsewhere)
{
    Value inner = array({integer(1), array({integer(2)})});
    {
        Value outer = array({inner, dict({{"안", inner}}), fulfilled(inner), pairInstance(inner, inner), closureOver(inner)});
        EXPECT_TRUE(outer.asArray()[0].equals(inner));
    }
    EXPECT_EQ(inner.toString(), "[1, [2]]");
}

// 스레드마다 스택이 따로이고 기본 크기도 작다
TEST(DeepValueTest, ReleasesOnSeveralThreads)
{
    std::vector<std::thread> threads;
    for (int i = 0; i < 4; ++i)
    {
        threads.emplace_back([] { expectReleased([](const Value& v) { return array({v}); }); });
    }
    for (auto& thread : threads)
    {
        thread.join();
    }
}

// ============================================================================
// 프로그램
// ============================================================================

TEST(DeepValueTest, RunsDeepContainersInBothEngines)
{
    EXPECT_EQ(runBoth("a = []\n"
                      "b = []\n"
                      "d = 없음\n"
                      "i가 0부터 20000 미만 {\n"
                      "  a = [[[[[a]]]]]\n"
                      "  b = [[[[[b]]]]]\n"
                      "  d = {\"안\": {\"안\": {\"안\": {\"안\": {\"안\": d}}}}}\n"
                      "}\n"
                      "기록 = [a == b, [1, a] == b, 길이(문자열(a)), 길이(문자열(d))]\n"),
              "[참, 거짓, 200002, 700002]");
}

// 함수를 많이 부르는 프로그램은 VM 이 훨씬 빨라서 VM 으로만 돌린다. 해제는 두 실행기가 같은 코드를 쓴다
TEST(DeepValueTest, RunsClosureChain)
{
    const size_t baseline = Environment::liveCount();
    EXPECT_EQ(runVm("함수 덧(f) { 반환 함수(x) { 반환 f } }\n"
                    "f = 함수(x) { 반환 x }\n"
                    "i가 0부터 100000 미만 { f = 덧(f) }\n"
                    "f = 없음\n"
                    "기록 = \"뒤\"\n"),
              "뒤");
    EXPECT_EQ(Environment::liveCount(), baseline);
}

TEST(DeepValueTest, RunsLongLinkedList)
{
    EXPECT_EQ(runEvaluator("클래스 노드 { 공개 정수 값\n"
                           " 공개 정수 다음\n"
                           " 생성자(값, 다음) { 자신.값 = 값\n"
                           " 자신.다음 = 다음 } }\n"
                           "머리 = 없음\n"
                           "i가 0부터 100000 미만 { 머리 = 노드(i, 머리) }\n"
                           "기록 = 머리.값\n"),
              "99999");
}
