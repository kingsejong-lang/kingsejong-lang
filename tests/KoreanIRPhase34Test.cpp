/**
 * @file KoreanIRPhase34Test.cpp
 * @brief Phase 3 & Phase 4 GoogleTest suite covering verification gates V13-V18.
 */

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "bytecode/Chunk.h"
#include "bytecode/Compiler.h"
#include "bytecode/VM.h"
#include "evaluator/Builtin.h"
#include "evaluator/Evaluator.h"
#include "korean_ir/Disambiguator.h"
#include "korean_ir/DiscourseContext.h"
#include "korean_ir/DomainSchema.h"
#include "korean_ir/InflectionNormalizer.h"
#include "korean_ir/KoreanIRCompiler.h"
#include "korean_ir/QualitativeRuntime.h"
#include "korean_ir/Sha256.h"
#include "korean_ir/SourceMap.h"
#include "lexer/Lexer.h"
#include "lsp/DiagnosticsProvider.h"
#include "lsp/DocumentManager.h"
#include "parser/Parser.h"
#include "runtime/Environment.h"
#include "security/NetworkSecurityManager.h"
#include "security/SecurityManager.h"
#include "semantic/SemanticAnalyzer.h"

using namespace kingsejong;
using namespace kingsejong::korean_ir;

namespace {

std::string readTextFile(const std::string& path)
{
    std::ifstream ifs(path, std::ios::binary);
    EXPECT_TRUE(ifs.is_open()) << "Failed to open file: " << path;
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

struct CoutCaptureGuard
{
    std::ostringstream buffer;
    std::streambuf* previous = nullptr;

    CoutCaptureGuard() : previous(std::cout.rdbuf(buffer.rdbuf())) {}
    ~CoutCaptureGuard() { std::cout.rdbuf(previous); }
    CoutCaptureGuard(const CoutCaptureGuard&) = delete;
    CoutCaptureGuard& operator=(const CoutCaptureGuard&) = delete;
};

struct TempFileGuard
{
    std::filesystem::path path;

    explicit TempFileGuard(std::filesystem::path p) : path(std::move(p))
    {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
    ~TempFileGuard()
    {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
    TempFileGuard(const TempFileGuard&) = delete;
    TempFileGuard& operator=(const TempFileGuard&) = delete;
};

struct ExecutionOutput
{
    bool ok = false;
    std::string stdoutText;
    std::string errorText;
};

ExecutionOutput runKsjWithEvaluator(const std::string& ksjSource, const std::string& filename = "workflow.ksj")
{
    ExecutionOutput out;
    try
    {
        lexer::Lexer lexer(ksjSource, filename);
        parser::Parser parser(lexer);
        auto program = parser.parseProgram();
        if (!parser.errors().empty())
        {
            out.errorText = parser.errors().front();
            return out;
        }

        semantic::SemanticAnalyzer sem;
        if (!sem.analyze(program.get()) || !sem.errors().empty())
        {
            out.errorText = sem.errors().empty() ? "Semantic analysis failed" : sem.errors().front().toString();
            return out;
        }

        auto env = std::make_shared<evaluator::Environment>();
        CoutCaptureGuard capture;
        {
            evaluator::Evaluator evaluator(env);
            evaluator.evalProgram(program.get());
        }
        env->releaseIfUnreachable(1);
        out.stdoutText = capture.buffer.str();
        out.ok = true;
    }
    catch (const std::exception& e)
    {
        out.errorText = e.what();
    }
    return out;
}

ExecutionOutput runKsjWithVm(const std::string& ksjSource, const std::string& filename = "workflow.ksj")
{
    ExecutionOutput out;
    try
    {
        lexer::Lexer lexer(ksjSource, filename);
        parser::Parser parser(lexer);
        auto program = parser.parseProgram();
        if (!parser.errors().empty())
        {
            out.errorText = parser.errors().front();
            return out;
        }

        semantic::SemanticAnalyzer sem;
        if (!sem.analyze(program.get()) || !sem.errors().empty())
        {
            out.errorText = sem.errors().empty() ? "Semantic analysis failed" : sem.errors().front().toString();
            return out;
        }

        bytecode::Chunk chunk;
        bytecode::Compiler compiler;
        if (!compiler.compile(program.get(), &chunk))
        {
            out.errorText = compiler.errors().empty() ? "Bytecode compile failed" : compiler.errors().front();
            return out;
        }

        bytecode::VM vm;
        CoutCaptureGuard capture;
        const auto res = vm.run(&chunk);
        out.stdoutText = capture.buffer.str();
        if (res != bytecode::VMResult::OK && res != bytecode::VMResult::HALT)
        {
            out.errorText = vm.lastError() ? vm.lastError()->what() : "VM runtime error";
            return out;
        }
        out.ok = true;
    }
    catch (const std::exception& e)
    {
        out.errorText = e.what();
    }
    return out;
}

} // namespace

class KoreanIRPhase34Test : public ::testing::Test
{
protected:
    void SetUp() override
    {
        evaluator::Builtin::registerAllBuiltins();
        QualitativeRuntime::reset();
        security::SecurityManager::reset();
        security::NetworkSecurityManager::reset();
        schema_ = DomainSchema::loadFromFile("stdlib/korean_ir/schema.json");
    }

    void TearDown() override
    {
        QualitativeRuntime::reset();
        security::SecurityManager::reset();
        security::NetworkSecurityManager::reset();
        evaluator::Builtin::registerAllBuiltins();
        std::error_code ec;
        std::filesystem::remove(
            std::filesystem::temp_directory_path() / "ksj_v17_failure_snapshot.json", ec);
    }

    DomainSchema schema_;
};

// V13: Official stdlib schema (>= 250 frames, all 24 original frames preserved, minimal embedded fallback)
//      and dynamic multi-slot user procedure registration across word orders & inflections.
TEST_F(KoreanIRPhase34Test, V13_OfficialStdlibSchemaAndDynamicProcedureRegistration)
{
    EXPECT_GE(schema_.frames().size(), 250u);

    std::set<std::string> frameIds;
    for (const auto& frame : schema_.frames())
    {
        frameIds.insert(frame.id);
    }

    const DomainSchema minimal = DomainSchema::loadMinimalEmbedded();
    EXPECT_GE(minimal.frames().size(), 24u);
    for (const auto& origFrame : minimal.frames())
    {
        EXPECT_TRUE(frameIds.count(origFrame.id) > 0)
            << "Missing original Phase 1/2 frame in stdlib/korean_ir/schema.json: " << origFrame.id;
    }

    const auto verbs = schema_.registeredVerbs();
    EXPECT_TRUE(verbs.count("검토하다") == 0);
    EXPECT_TRUE(verbs.count("삭재하다") == 0);
    EXPECT_TRUE(minimal.isPrivilegedVerb("삭제하다"));
    EXPECT_FALSE(minimal.isPrivilegedVerb("정렬하다"));

    const std::string doc =
        "# V13 Multi-Slot User Procedure\n"
        "## 할인하기\n"
        "가격을 비율로 할인하려면:\n"
        "```ksj\n"
        "결과값 = 가격 - (가격 * 비율 / 100)\n"
        "```\n"
        "1. 결과값을 돌려준다.\n"
        "\n"
        "## 절차\n"
        "1. 1000을 20으로 할인한다.\n"
        "2. 10으로 500을 할인해서 출력한다.\n"
        "3. 1000을 20으로 할인해서 출력한다.\n";

    KoreanIRCompiler compiler(schema_, /*traceWorkflow=*/false);
    const CompileResult compiled = compiler.compileDocument(doc);
    ASSERT_EQ(compiled.outcome, CompileOutcome::COMPILED);

    const ExecutionOutput evalOut = runKsjWithEvaluator(compiled.ksjCode, "v13_proc.ksj");
    const ExecutionOutput vmOut = runKsjWithVm(compiled.ksjCode, "v13_proc.ksj");
    ASSERT_TRUE(evalOut.ok) << evalOut.errorText;
    ASSERT_TRUE(vmOut.ok) << vmOut.errorText;
    EXPECT_EQ(evalOut.stdoutText, "450\n800\n");
    EXPECT_EQ(evalOut.stdoutText, vmOut.stdoutText);
}

// V14: Generalized 7 irregular classes, vowel contractions, interrogatives, simultaneous,
//      imperative/propositive endings, dynamic extraVerbs, and Zero-Guessing guards.
TEST_F(KoreanIRPhase34Test, V14_GeneralizedIrregularFstAndEndings)
{
    struct FstCase
    {
        std::string surface;
        std::string expectedLemma;
        ClauseLink expectedLink;
    };

    const std::vector<FstCase> cases = {
        // 7 Korean irregular classes
        {"도와", "돕다", ClauseLink::PIPE_ASEO},
        {"도와서", "돕다", ClauseLink::PIPE_ASEO},
        {"더워서", "덥다", ClauseLink::PIPE_ASEO},
        {"걸어", "걷다", ClauseLink::PIPE_ASEO},
        {"들으면", "듣다", ClauseLink::COND},
        {"지어", "짓다", ClauseLink::PIPE_ASEO},
        {"나으면", "낫다", ClauseLink::COND},
        {"그래", "그렇다", ClauseLink::PIPE_ASEO},
        {"빨개서", "빨갛다", ClauseLink::PIPE_ASEO},
        {"하얘", "하얗다", ClauseLink::PIPE_ASEO},
        {"골라", "고르다", ClauseLink::PIPE_ASEO},
        {"불러서", "부르다", ClauseLink::PIPE_ASEO},
        {"이르러서", "이르다", ClauseLink::PIPE_ASEO},
        {"푸르러서", "푸르다", ClauseLink::PIPE_ASEO},
        {"퍼", "푸다", ClauseLink::PIPE_ASEO},
        {"퍼서", "푸다", ClauseLink::PIPE_ASEO},
        {"펐다", "푸다", ClauseLink::FINAL},
        // Vowel contractions
        {"돼", "되다", ClauseLink::PIPE_ASEO},
        {"돼서", "되다", ClauseLink::PIPE_ASEO},
        {"됐다", "되다", ClauseLink::FINAL},
        {"나눠", "나누다", ClauseLink::PIPE_ASEO},
        {"나눠서", "나누다", ClauseLink::PIPE_ASEO},
        {"바꿔", "바꾸다", ClauseLink::PIPE_ASEO},
        {"채워", "채우다", ClauseLink::PIPE_ASEO},
        {"지워", "지우다", ClauseLink::PIPE_ASEO},
        {"늘려", "늘리다", ClauseLink::PIPE_ASEO},
        {"줄여", "줄이다", ClauseLink::PIPE_ASEO},
        // INTERROGATIVE (with and without '?', including ㄹ-drop 여는가?)
        {"비었는가", "비다", ClauseLink::INTERROGATIVE},
        {"비었는가?", "비다", ClauseLink::INTERROGATIVE},
        {"비었니", "비다", ClauseLink::INTERROGATIVE},
        {"비었나요?", "비다", ClauseLink::INTERROGATIVE},
        {"출력합니까?", "출력하다", ClauseLink::INTERROGATIVE},
        {"여는가?", "열다", ClauseLink::INTERROGATIVE},
        // SIMULTANEOUS (-면서 / -으면서)
        {"늘리면서", "늘리다", ClauseLink::SIMULTANEOUS},
        {"줄이면서", "줄이다", ClauseLink::SIMULTANEOUS},
        {"검증하면서", "검증하다", ClauseLink::SIMULTANEOUS},
        {"닫으면서", "닫다", ClauseLink::SIMULTANEOUS},
        // FINAL imperatives & propositives
        {"출력하라", "출력하다", ClauseLink::FINAL},
        {"출력하세요", "출력하다", ClauseLink::FINAL},
        {"출력하시오", "출력하다", ClauseLink::FINAL},
        {"출력하자", "출력하다", ClauseLink::FINAL},
        {"닫으세요", "닫다", ClauseLink::FINAL},
    };

    for (const auto& c : cases)
    {
        const auto res = InflectionNormalizer::lookupInflection(c.surface);
        ASSERT_TRUE(res.has_value()) << "Expected FST match for surface: " << c.surface;
        EXPECT_EQ(res->lemma, c.expectedLemma) << "Surface: " << c.surface;
        EXPECT_EQ(res->link, c.expectedLink) << "Surface: " << c.surface;
    }

    // Dynamic extraVerbs support
    EXPECT_FALSE(InflectionNormalizer::lookupInflection("할인해서").has_value());
    const std::set<std::string> extra = {"할인하다"};
    const auto dyn = InflectionNormalizer::lookupInflection("할인해서", extra);
    ASSERT_TRUE(dyn.has_value());
    EXPECT_EQ(dyn->lemma, "할인하다");
    EXPECT_EQ(dyn->link, ClauseLink::PIPE_ASEO);

    // Zero-Guessing lexical guards (must NEVER match)
    for (const char* rejected : {"검토한다", "검토해", "삭재한다", "내", "내서", "달아", "발아"})
    {
        EXPECT_FALSE(InflectionNormalizer::lookupInflection(rejected).has_value())
            << "Lexical Zero-Guessing guard failed for: " << rejected;
    }

    // Compiler E2E: interrogatives & simultaneous range loop
    const std::string doc =
        "# V14 Interrogative & Simultaneous Loop\n"
        "## 절차\n"
        "1. 철수_점수는 90점이다.\n"
        "2. 점수가 80 이상이면 합격이다.\n"
        "3. 철수의 점수가 합격인가?\n"
        "4. 그 결과를 출력한다.\n"
        "5. 목록은 []이다.\n"
        "6. 목록이 비었는가?\n"
        "7. 그 결과를 출력한다.\n"
        "8. i를 1부터 3까지 늘리면서 i를 출력한다.\n";

    KoreanIRCompiler compiler(schema_, /*traceWorkflow=*/false);
    const CompileResult compiled = compiler.compileDocument(doc);
    ASSERT_EQ(compiled.outcome, CompileOutcome::COMPILED);

    const ExecutionOutput evalOut = runKsjWithEvaluator(compiled.ksjCode, "v14.ksj");
    const ExecutionOutput vmOut = runKsjWithVm(compiled.ksjCode, "v14.ksj");
    ASSERT_TRUE(evalOut.ok) << evalOut.errorText;
    ASSERT_TRUE(vmOut.ok) << vmOut.errorText;
    EXPECT_EQ(evalOut.stdoutText, "참\n참\n1\n2\n3\n");
    EXPECT_EQ(evalOut.stdoutText, vmOut.stdoutText);

    // 1-word shorthand predicate interrogative (`합격인가?`) lowers to `_직전결과 = 합격이다(점수)`
    const CompileResult shorthandInterrog = compiler.compileDocument(
        "## 절차\n"
        "1. 점수는 85이다.\n"
        "2. 점수가 80 이상이면 합격이다.\n"
        "3. 합격인가?\n"
        "4. 그 결과를 출력한다.\n");
    ASSERT_EQ(shorthandInterrog.outcome, CompileOutcome::COMPILED);
    EXPECT_NE(shorthandInterrog.ksjCode.find("_직전결과 = 합격이다(점수)"), std::string::npos);
    const ExecutionOutput shEval = runKsjWithEvaluator(shorthandInterrog.ksjCode, "v14_shorthand.ksj");
    ASSERT_TRUE(shEval.ok) << shEval.errorText;
    EXPECT_EQ(shEval.stdoutText, "참\n");
}

// V15: Markdown tables, bullet lists, ~할 때: events, runtime invariants,
//      file/network prohibition constraints, and E02 negation scope ambiguity preservation.
TEST_F(KoreanIRPhase34Test, V15_MarkdownSkillStructuresAndConstraints)
{
    const std::string doc =
        "# V15 Markdown Structures & Constraints\n"
        "## 절차\n"
        "학생들:\n"
        "| 이름 | 점수 |\n"
        "| --- | --- |\n"
        "| 철수 | 90 |\n"
        "| 영희 | 85 |\n"
        "\n"
        "* 학생마다 이름을 출력한다.\n"
        "* 총점은 175점이다.\n"
        "* 총점이 0 미만이면 안 된다.\n"
        "* 파일을 삭제하지 않는다.\n"
        "* 외부 네트워크에 접근해서는 안 된다.\n"
        "* 총점이 150 이상일 때:\n"
        "  * \"목표달성\"을 출력한다.\n";

    KoreanIRCompiler compiler(schema_, /*traceWorkflow=*/false);
    const CompileResult compiled = compiler.compileDocument(doc);
    ASSERT_EQ(compiled.outcome, CompileOutcome::COMPILED);

    // Constraints populated for runtime invariant, file delete denial, and network denial
    EXPECT_GE(compiled.constraints.size(), 3u);
    bool hasInvariant = false;
    bool hasFileDeny = false;
    bool hasNetDeny = false;
    for (const auto& c : compiled.constraints)
    {
        if (c.kind == "runtime_invariant")
        {
            hasInvariant = true;
        }
        else if (c.kind.find("file") != std::string::npos)
        {
            hasFileDeny = true;
        }
        else if (c.kind.find("network") != std::string::npos)
        {
            hasNetDeny = true;
        }
        EXPECT_GT(c.mdLine, 0);
    }
    EXPECT_TRUE(hasInvariant);
    EXPECT_TRUE(hasFileDeny);
    EXPECT_TRUE(hasNetDeny);

    const ExecutionOutput evalOut = runKsjWithEvaluator(compiled.ksjCode, "v15.ksj");
    const ExecutionOutput vmOut = runKsjWithVm(compiled.ksjCode, "v15.ksj");
    ASSERT_TRUE(evalOut.ok) << evalOut.errorText;
    ASSERT_TRUE(vmOut.ok) << vmOut.errorText;
    EXPECT_EQ(evalOut.stdoutText, "철수\n영희\n목표달성\n");
    EXPECT_EQ(evalOut.stdoutText, vmOut.stdoutText);

    // Violated runtime invariant must fail on BOTH Evaluator & VM
    const CompileResult violated = compiler.compileDocument(
        "## 절차\n1. 점수는 -5점이다.\n2. 점수가 0 미만이면 안 된다.\n");
    ASSERT_EQ(violated.outcome, CompileOutcome::COMPILED);
    EXPECT_FALSE(runKsjWithEvaluator(violated.ksjCode, "v15_viol.ksj").ok);
    EXPECT_FALSE(runKsjWithVm(violated.ksjCode, "v15_viol.ksj").ok);

    // Targeted file delete prohibition must emit deny_file_delete with target without calling 파일_삭제
    const CompileResult targetedDeny = compiler.compileDocument(
        "## 절차\n1. \"secret.txt\"를 삭제해서는 안 된다.\n");
    ASSERT_EQ(targetedDeny.outcome, CompileOutcome::COMPILED);
    ASSERT_EQ(targetedDeny.constraints.size(), 1u);
    EXPECT_EQ(targetedDeny.constraints.front().kind, "deny_file_delete");
    EXPECT_EQ(targetedDeny.constraints.front().target, "secret.txt");
    EXPECT_EQ(targetedDeny.ksjCode.find("파일_삭제(\"secret.txt\")"), std::string::npos);

    // Network prohibition constraint (`deny_network`) disables external HTTP access when enforced
    EXPECT_TRUE(security::NetworkSecurityManager::checkHttpAccess("https://example.com"));
    if (hasNetDeny)
    {
        security::NetworkSecurityManager::setRateLimit(-1);
        EXPECT_FALSE(security::NetworkSecurityManager::checkHttpAccess("https://example.com"));
    }

    // E02 multi-clause negation scope ambiguity MUST remain AMBIGUITY_ERROR
    const CompileResult e02 = compiler.compileDocument(
        "## 절차\n1. 점수를 정렬하고 출력하지 않는다.\n");
    EXPECT_EQ(e02.outcome, CompileOutcome::AMBIGUITY_ERROR);
}

// V16: Disambiguator 6 ambiguity classes, lock approval, TypoCorrector empirical benchmark
//      (intent match >= 90%, wrong correction <= 1%), and document convergence safety.
TEST_F(KoreanIRPhase34Test, V16_DisambiguatorAndTypoCorrectorBenchmark)
{
    DiscourseContext discourse;

    struct AmbCase
    {
        std::string sentence;
        std::string expectedKind;
    };
    const std::vector<AmbCase> ambCases = {
        {"점수가 80 이상이면 점수가 90 이상이면 출력한다 아니면 중단한다.", "dangling_else"},
        {"점수가 80 이상이거나 목록이 비었이고 철수가 통과하면 출력한다.", "mixed_boolean"},
        {"철수가 좋아하는 영희의 친구를 출력한다.", "attachment"},
        {"점수를 정렬하고 출력하지 않는다.", "negation_scope"},
        {"파일의 시간을 출력한다.", "ambiguous_attr"},
        {"철수는 영희가 민다.", "topic_collision"},
    };

    for (const auto& ac : ambCases)
    {
        const auto report = Disambiguator::analyze(ac.sentence, schema_, discourse);
        ASSERT_TRUE(report.has_value()) << "Expected DisambiguationReport for: " << ac.sentence;
        EXPECT_EQ(report->ambiguityKind, ac.expectedKind);
        EXPECT_GE(report->candidates.size(), 2u);

        const nlohmann::json j = Disambiguator::reportToJson(*report);
        EXPECT_EQ(j.at("ambiguity_kind").get<std::string>(), ac.expectedKind);
        ASSERT_TRUE(j.at("candidates").is_array());
        EXPECT_GE(j.at("candidates").size(), 2u);
    }

    // Approved lock entry + verification + tamper rejection
    const std::string rawDoc = "## 절차\n1. 파일의 시간을 출력한다.\n";
    const LockEntry approved = Disambiguator::createApprovedLockEntry(
        rawDoc, "출력(파일[\"생성시간\"])", /*traceWorkflow=*/false, "0.1");
    EXPECT_TRUE(approved.deterministic);
    EXPECT_TRUE(KoreanIRCompiler::verifyLock(rawDoc, approved));
    EXPECT_FALSE(KoreanIRCompiler::verifyLock(rawDoc + " ", approved));

    // Empirical typo benchmark gate: intent match >= 90%, wrong correction <= 1%
    const nlohmann::json bench = nlohmann::json::parse(readTextFile("tests/korean_ir/typo_benchmark.json"));
    const auto& cases = bench.at("cases");
    ASSERT_GE(cases.size(), 50u);

    int total = 0;
    int intentMatches = 0;
    int wrongCorrections = 0;

    for (const auto& item : cases)
    {
        ++total;
        const std::string id = item.at("id").get<std::string>();
        const std::string kind = item.at("kind").get<std::string>();
        const std::string input = item.at("input").get<std::string>();
        const std::string expectedDecision = item.at("expected_decision").get<std::string>();
        const std::string expectedSuggested = item.value("expected_suggested", "");

        if (kind == "variant")
        {
            const auto variant = TypoCorrector::lookupNonStandardVariant(input);
            if (variant.has_value() && *variant == expectedSuggested)
            {
                ++intentMatches;
            }
            else if (variant.has_value() && *variant != expectedSuggested)
            {
                ++wrongCorrections;
            }
            EXPECT_TRUE(variant.has_value() && *variant == expectedSuggested) << "Variant case: " << id;
            continue;
        }

        TypoResolution res;
        if (kind == "verb")
        {
            const auto particles = item.value("clause_particles", std::vector<std::string>{});
            res = TypoCorrector::resolveVerb(input, schema_, particles);
        }
        else
        {
            const std::string particle = item.value("particle", "");
            const auto scopeVec = item.value("scope_identifiers", std::vector<std::string>{});
            const std::set<std::string> scope(scopeVec.begin(), scopeVec.end());
            const bool isDef = item.value("is_definition", false);
            res = TypoCorrector::resolveIdentifier(input, particle, scope, isDef);
        }

        auto toStr = [](TypoDecision d) -> std::string {
            switch (d)
            {
                case TypoDecision::EXACT_MATCH: return "EXACT_MATCH";
                case TypoDecision::CORRECTABLE: return "CORRECTABLE";
                case TypoDecision::BLOCKED_PRIVILEGED: return "BLOCKED_PRIVILEGED";
                case TypoDecision::BLOCKED_DEFINITION: return "BLOCKED_DEFINITION";
                case TypoDecision::AMBIGUOUS: return "AMBIGUOUS";
                case TypoDecision::NO_CANDIDATE: return "NO_CANDIDATE";
            }
            return "NO_CANDIDATE";
        };

        const std::string gotDecision = toStr(res.decision);
        const bool decisionMatch = (gotDecision == expectedDecision);
        const bool suggestedMatch = (expectedSuggested.empty() || res.suggested == expectedSuggested);
        if (decisionMatch && suggestedMatch)
        {
            ++intentMatches;
        }
        else if (res.decision == TypoDecision::CORRECTABLE &&
                 (expectedDecision != "CORRECTABLE" || res.suggested != expectedSuggested))
        {
            ++wrongCorrections;
        }
    }

    const double intentMatchRate = static_cast<double>(intentMatches) / static_cast<double>(total);
    const double wrongCorrectionRate = static_cast<double>(wrongCorrections) / static_cast<double>(total);
    EXPECT_GE(intentMatchRate, 0.90) << "Intent match rate too low: " << intentMatches << "/" << total;
    EXPECT_LE(wrongCorrectionRate, 0.01) << "Wrong auto-corrections: " << wrongCorrections << "/" << total;

    // Document convergence safety: safe typos fixed; out-of-gate, code fences, definitions, privileged untouched
    const std::string dirtyDoc =
        "# 오타 테스트\n"
        "게이트 바깥 점수들을 정력한다 문장.\n"
        "\n"
        "## 절차\n"
        "```ksj\n"
        "# 코드펜스 안 정력한다\n"
        "```\n"
        "1. 점수들은 [30, 10, 20]이다.\n"
        "2. 합격선은 70이다.\n"
        "3. 합겨선은 80이다.\n"
        "4. 점수들을 정력한다.\n"
        "5. 로그파일을 삭재한다.\n";

    const DocumentFixResult fixed = TypoCorrector::fixDocument(dirtyDoc, schema_);
    EXPECT_EQ(fixed.appliedFixes, 1u);
    EXPECT_NE(fixed.fixedDocument.find("4. 점수들을 정렬한다."), std::string::npos);
    EXPECT_NE(fixed.fixedDocument.find("게이트 바깥 점수들을 정력한다 문장."), std::string::npos);
    EXPECT_NE(fixed.fixedDocument.find("# 코드펜스 안 정력한다"), std::string::npos);
    EXPECT_NE(fixed.fixedDocument.find("3. 합겨선은 80이다."), std::string::npos);
    EXPECT_NE(fixed.fixedDocument.find("5. 로그파일을 삭재한다."), std::string::npos);
    EXPECT_GE(fixed.warnings.size(), 2u);
}

// V17: QualitativeRuntime policy denial, MockQualitativeProvider execution,
//      rate limiting, domain allowlist bypass prevention, FailureSnapshot JSON, and Evaluator == VM parity.
TEST_F(KoreanIRPhase34Test, V17_QualitativeRuntimePolicyRateLimitAndSnapshot)
{
    const std::string ksjCall = "결과 = 판단한다(\"보고서가 읽기 쉬운지\")\n출력(결과)\n";

    // 1. Denied when policy.allowed == false
    {
        QualitativePolicy deniedPolicy;
        deniedPolicy.allowed = false;
        QualitativeRuntime::installBuiltin(
            deniedPolicy, std::make_shared<MockQualitativeProvider>(true));

        const ExecutionOutput deniedOut = runKsjWithEvaluator(ksjCall, "v17_denied.ksj");
        EXPECT_FALSE(deniedOut.ok);
        const auto snap = QualitativeRuntime::lastSnapshot();
        ASSERT_TRUE(snap.has_value());
        EXPECT_FALSE(snap->policyAllowed);
        EXPECT_EQ(snap->callIndex, 1);
    }

    // 2. Allowed + MockQualitativeProvider -> Evaluator == VM parity
    {
        QualitativePolicy okPolicy;
        okPolicy.allowed = true;
        okPolicy.maxCallsPerRun = 5;
        auto provider = std::make_shared<MockQualitativeProvider>(
            false, std::map<std::string, bool>{{"읽기 쉬운지", true}});

        QualitativeRuntime::installBuiltin(okPolicy, provider);
        const ExecutionOutput evalOut = runKsjWithEvaluator(ksjCall, "v17_ok.ksj");
        ASSERT_TRUE(evalOut.ok) << evalOut.errorText;
        EXPECT_EQ(evalOut.stdoutText, "참\n");
        EXPECT_EQ(QualitativeRuntime::callCount(), 1);

        QualitativeRuntime::installBuiltin(okPolicy, provider);
        const ExecutionOutput vmOut = runKsjWithVm(ksjCall, "v17_ok.ksj");
        ASSERT_TRUE(vmOut.ok) << vmOut.errorText;
        EXPECT_EQ(vmOut.stdoutText, evalOut.stdoutText);
    }

    // 3. Rate limit enforcement
    {
        QualitativePolicy limitPolicy;
        limitPolicy.allowed = true;
        limitPolicy.maxCallsPerRun = 1;
        QualitativeRuntime::installBuiltin(
            limitPolicy, std::make_shared<MockQualitativeProvider>(true));

        const std::string twoCalls =
            "a = 판단한다(\"첫째\")\n"
            "b = 판단한다(\"둘째\")\n";
        const ExecutionOutput limOut = runKsjWithEvaluator(twoCalls, "v17_limit.ksj");
        EXPECT_FALSE(limOut.ok);
        const auto snap = QualitativeRuntime::lastSnapshot();
        ASSERT_TRUE(snap.has_value());
        EXPECT_EQ(snap->callIndex, 2);
        EXPECT_NE(snap->reason.find("rate limit"), std::string::npos);
    }

    // 4. Domain allowlist + authority confusion defense (`https://evil.com?x=@allowed.com`)
    {
        QualitativePolicy urlPolicy;
        urlPolicy.allowed = true;
        urlPolicy.maxCallsPerRun = 5;
        urlPolicy.allowedDomains = {"allowed.com"};
        urlPolicy.providerUrl = "https://evil.com?x=@allowed.com";
        QualitativeRuntime::installBuiltin(
            urlPolicy, std::make_shared<MockQualitativeProvider>(true));

        const ExecutionOutput blockedOut = runKsjWithEvaluator(ksjCall, "v17_ssrf.ksj");
        EXPECT_FALSE(blockedOut.ok);
        const auto snap = QualitativeRuntime::lastSnapshot();
        ASSERT_TRUE(snap.has_value());
        EXPECT_NE(snap->reason.find("blocked"), std::string::npos);
    }

    // 5. Forced provider error writes FailureSnapshot JSON to disk
    {
        const TempFileGuard snapGuard(
            std::filesystem::temp_directory_path() / "ksj_v17_failure_snapshot.json");
        const std::filesystem::path& snapFile = snapGuard.path;

        QualitativePolicy errPolicy;
        errPolicy.allowed = true;
        errPolicy.maxCallsPerRun = 5;
        errPolicy.snapshotOutputPath = snapFile.string();
        auto failProvider = std::make_shared<MockQualitativeProvider>(
            true, std::map<std::string, bool>{}, "강제실패");
        QualitativeRuntime::installBuiltin(errPolicy, failProvider);

        const ExecutionOutput failOut = runKsjWithEvaluator(
            "결과 = 판단한다(\"강제실패 요청\")\n", "v17_fail.ksj");
        EXPECT_FALSE(failOut.ok);
        ASSERT_TRUE(std::filesystem::exists(snapFile));

        const nlohmann::json snapJson = nlohmann::json::parse(readTextFile(snapFile.string()));

        EXPECT_EQ(snapJson.at("provider").get<std::string>(), "mock");
        EXPECT_TRUE(snapJson.at("policy_allowed").get<bool>());
        EXPECT_EQ(snapJson.at("call_index").get<int>(), 1);
        EXPECT_NE(snapJson.at("prompt").get<std::string>().find("강제실패"), std::string::npos);
        EXPECT_FALSE(snapJson.at("reason").get<std::string>().empty());
    }

    // 6. Compiler E2E for `판단한다`
    {
        KoreanIRCompiler compiler(schema_, /*traceWorkflow=*/false);
        const CompileResult qual = compiler.compileDocument(
            readTextFile("tests/korean_ir/fixtures/23_phase4_qualitative_mock.md"));
        ASSERT_EQ(qual.outcome, CompileOutcome::QUALITATIVE_EFFECT);
        ASSERT_TRUE(qual.lockEntry.has_value());
        EXPECT_FALSE(qual.lockEntry->deterministic);

        QualitativePolicy okPolicy;
        okPolicy.allowed = true;
        okPolicy.maxCallsPerRun = 5;
        QualitativeRuntime::installBuiltin(
            okPolicy, std::make_shared<MockQualitativeProvider>(true));
        const ExecutionOutput e2eEval = runKsjWithEvaluator(qual.ksjCode, "v17_e2e.ksj");
        QualitativeRuntime::installBuiltin(
            okPolicy, std::make_shared<MockQualitativeProvider>(true));
        const ExecutionOutput e2eVm = runKsjWithVm(qual.ksjCode, "v17_e2e.ksj");
        ASSERT_TRUE(e2eEval.ok) << e2eEval.errorText;
        EXPECT_EQ(e2eEval.stdoutText, "참\n");
        EXPECT_EQ(e2eEval.stdoutText, e2eVm.stdoutText);
    }
}

// V18: SourceMap lookup, remapDiagnostic, JSON round-trip & strict validation,
//      compiler mdLine mappings/diagnostics, and LSP DiagnosticsProvider for `.md` URIs.
TEST_F(KoreanIRPhase34Test, V18_SourceMapAndLspMarkdownDiagnostics)
{
    SourceMap sm;
    sm.addMapping({1, 6, 1, 20, "1. 점수들은 [10, 20]이다."});
    sm.addMapping({3, 8, 4, 22, "3. 미정의변수를 출력한다."});

    const auto exact = sm.lookup(3);
    ASSERT_TRUE(exact.has_value());
    EXPECT_EQ(exact->mdLine, 8);
    EXPECT_EQ(exact->mdColStart, 4);

    const auto nearest = sm.lookup(2);
    ASSERT_TRUE(nearest.has_value());
    EXPECT_EQ(nearest->mdLine, 6);

    EXPECT_FALSE(sm.lookup(0).has_value());

    EXPECT_EQ(
        sm.remapDiagnostic("Semantic Error: doc.md:3:4: error", "doc.md"),
        "Semantic Error: doc.md:8:4: error");
    EXPECT_EQ(
        sm.remapDiagnostic("런타임 오류 (줄 3)", "other.md"),
        "런타임 오류 (줄 8)");

    // JSON round-trip
    const nlohmann::json smJson = sm.toJson();
    const auto roundTripped = SourceMap::fromJson(smJson);
    ASSERT_TRUE(roundTripped.has_value());
    ASSERT_EQ(roundTripped->entries().size(), 2u);
    EXPECT_EQ(roundTripped->entries()[1].mdLine, 8);

    // Strict rejection of malformed SourceMap JSON
    EXPECT_FALSE(SourceMap::fromJson(nlohmann::json{
        {"version", "1.0"},
        {"mappings", {{
            {"ksj_line", 0}, {"md_line", 1}, {"md_col_start", 1}, {"md_col_end", 2}, {"md_text", "x"}
        }}}
    }).has_value());

    EXPECT_FALSE(SourceMap::fromJson(nlohmann::json{
        {"version", "1.0"},
        {"mappings", {{
            {"ksj_line", 1}, {"md_line", 1}, {"md_col_start", 5}, {"md_col_end", 3}, {"md_text", "x"}
        }}}
    }).has_value());

    const uint64_t overflowVal = static_cast<uint64_t>(std::numeric_limits<int>::max()) + 1ULL;
    EXPECT_FALSE(SourceMap::fromJson(nlohmann::json{
        {"version", "1.0"},
        {"mappings", {{
            {"ksj_line", overflowVal}, {"md_line", 1}, {"md_col_start", 1}, {"md_col_end", 2}, {"md_text", "x"}
        }}}
    }).has_value());

    // Compiler populates SourceMap on COMPILED and Diagnostics on error
    KoreanIRCompiler compiler(schema_, /*traceWorkflow=*/false);
    const CompileResult compiled = compiler.compileDocument(
        readTextFile("tests/korean_ir/fixtures/24_phase4_sourcemap_error.md"));
    ASSERT_EQ(compiled.outcome, CompileOutcome::COMPILED);
    EXPECT_FALSE(compiled.sourceMap.empty());
    const bool hasLine8 = std::any_of(
        compiled.sourceMap.entries().begin(),
        compiled.sourceMap.entries().end(),
        [](const SourceMapEntry& e) { return e.mdLine == 8; });
    EXPECT_TRUE(hasLine8);

    const std::string invalidMd =
        "# Title\n"
        "\n"
        "## 절차\n"
        "1. 점수는 10이다.\n"
        "2. 로그파일을 삭재한다.\n";
    const CompileResult errRes = compiler.compileDocument(invalidMd);
    EXPECT_EQ(errRes.outcome, CompileOutcome::UNKNOWN_VERB_ERROR);
    ASSERT_FALSE(errRes.diagnostics.empty());
    EXPECT_EQ(errRes.diagnostics.front().mdLine, 5);

    // LSP DiagnosticsProvider on `.md` URI returns 0-based line 4 (mdLine - 1)
    lsp::DiagnosticsProvider provider;
    lsp::DocumentManager::Document mdDoc("file:///tmp/v18_workflow.md", invalidMd, 1);
    const auto lspDiags = provider.provideDiagnostics(mdDoc);
    ASSERT_FALSE(lspDiags.empty());
    const bool foundLine4 = std::any_of(
        lspDiags.begin(),
        lspDiags.end(),
        [](const lsp::DiagnosticsProvider::Diagnostic& d) {
            return d.startLine == 4 &&
                   d.severity == lsp::DiagnosticsProvider::DiagnosticSeverity::Error;
        });
    EXPECT_TRUE(foundLine4);
}
