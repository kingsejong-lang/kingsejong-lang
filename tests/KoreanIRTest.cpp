/**
 * @file KoreanIRTest.cpp
 * @brief Phase 1 GoogleTest acceptance and unit tests for src/korean_ir/.
 */

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "korean_ir/DiscourseContext.h"
#include "korean_ir/DomainSchema.h"
#include "korean_ir/InflectionNormalizer.h"
#include "korean_ir/KoreanIRCompiler.h"
#include "korean_ir/Sha256.h"
#include "lexer/Lexer.h"
#include "parser/Parser.h"
#include "semantic/SemanticAnalyzer.h"
#include "evaluator/Evaluator.h"
#include "bytecode/Compiler.h"
#include "bytecode/VM.h"
#include "runtime/Environment.h"

using namespace kingsejong::korean_ir;

namespace {

std::string readTextFile(const std::string& path)
{
    std::ifstream ifs(path, std::ios::binary);
    EXPECT_TRUE(ifs.is_open()) << "Failed to open file: " << path;
    std::stringstream ss;
    ss << ifs.rdbuf();
    return ss.str();
}

} // namespace

class KoreanIRTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        schema_ = DomainSchema::loadFromFile("scripts/korean_ir_spike/schema.json");
    }

    DomainSchema schema_;
};

// V1: Full 50-case corpus parity against scripts/korean_ir_spike/corpus.json
TEST_F(KoreanIRTest, V1_ShouldSatisfy50CaseCorpusGates)
{
    auto corpus = nlohmann::json::parse(readTextFile("scripts/korean_ir_spike/corpus.json"));
    KoreanIRCompiler compiler(schema_, /*traceWorkflow=*/false);

    int coreTotal = 0, corePass = 0;
    int ambTotal = 0, ambPass = 0;
    int proseTotal = 0, prosePass = 0;

    for (const auto& item : corpus)
    {
        const std::string id = item.at("id").get<std::string>();
        const std::string category = item.at("category").get<std::string>();
        const std::string source = item.at("source").get<std::string>();
        const std::string expected = item.at("expected_outcome").get<std::string>();

        auto res = compiler.compileDocument(source);
        bool ok = (outcomeToString(res.outcome) == expected);

        if (ok && item.contains("expected_ksj_contains"))
        {
            for (const auto& needle : item.at("expected_ksj_contains"))
            {
                if (res.ksjCode.find(needle.get<std::string>()) == std::string::npos)
                {
                    ok = false;
                    break;
                }
            }
        }
        if (ok && item.contains("expected_ksj_not_contains"))
        {
            for (const auto& forbidden : item.at("expected_ksj_not_contains"))
            {
                if (res.ksjCode.find(forbidden.get<std::string>()) != std::string::npos)
                {
                    ok = false;
                    break;
                }
            }
        }

        if (expected == "COMPILED" && category != "phase2_stretch_unimplemented")
        {
            ++coreTotal;
            if (ok) ++corePass;
            EXPECT_TRUE(ok) << "Core case failed: " << id;
        }
        else if (expected == "IGNORED_PROSE")
        {
            ++proseTotal;
            if (ok && res.ksjCode.empty()) ++prosePass;
            EXPECT_TRUE(ok && res.ksjCode.empty()) << "Prose case failed: " << id;
        }
        else if (expected != "COMPILED")
        {
            ++ambTotal;
            if (ok) ++ambPass;
            EXPECT_TRUE(ok) << "Ambiguity/bounds case failed: " << id;
        }
    }

    EXPECT_EQ(corePass, coreTotal);
    EXPECT_EQ(ambPass, ambTotal);
    EXPECT_EQ(prosePass, proseTotal);
}

// V2: Lowered Example 1 & Example 2 parse cleanly in core Lexer/Parser + SemanticAnalyzer
TEST_F(KoreanIRTest, V2_LoweredExamplesParseAndValidateInCorePipeline)
{
    KoreanIRCompiler compiler(schema_, /*traceWorkflow=*/true);
    for (const auto* fixture : {
             "tests/korean_ir/fixtures/01_example1_possession.md",
             "tests/korean_ir/fixtures/02_example2_pass_branch.md",
             "tests/korean_ir/fixtures/03_example2_fail_trace.md",
             "tests/korean_ir/fixtures/04_compound_proc_and_discourse.md",
             "tests/korean_ir/fixtures/05_loops_and_schema.md",
             "tests/korean_ir/fixtures/06_literate_prose_safety.md",
         })
    {
        auto res = compiler.compileDocument(readTextFile(fixture));
        ASSERT_EQ(res.outcome, CompileOutcome::COMPILED) << fixture;

        kingsejong::lexer::Lexer lexer(res.ksjCode, fixture);
        kingsejong::parser::Parser parser(lexer);
        auto program = parser.parseProgram();
        ASSERT_TRUE(parser.errors().empty()) << fixture;

        kingsejong::semantic::SemanticAnalyzer sem;
        EXPECT_TRUE(sem.analyze(program.get())) << fixture;
    }
}

// V3: Lockfile SHA-256 determinism & 1-byte tamper rejection
TEST_F(KoreanIRTest, V3_LockfileHashDeterminismAndTamperRejection)
{
    KoreanIRCompiler compiler(schema_, /*traceWorkflow=*/true);
    const std::string src = readTextFile("tests/korean_ir/fixtures/01_example1_possession.md");
    auto res1 = compiler.compileDocument(src);
    auto res2 = compiler.compileDocument(src);

    ASSERT_EQ(res1.outcome, CompileOutcome::COMPILED);
    ASSERT_TRUE(res1.lockEntry.has_value());
    EXPECT_EQ(res1.lockEntry->sourceSha256, res2.lockEntry->sourceSha256);
    EXPECT_TRUE(compiler.verifyLock(src, *res1.lockEntry));
    EXPECT_FALSE(compiler.verifyLock(src + " ", *res1.lockEntry));
}

// V5: Zero silent token drops & dangerous verb typo safety
TEST_F(KoreanIRTest, V5_ZeroSilentDropsAndTypoNoAutoExec)
{
    KoreanIRCompiler compiler(schema_, /*traceWorkflow=*/false);

    auto typo = compiler.compileDocument("## 절차\n1. 로그파일을 삭재한다.\n");
    EXPECT_EQ(typo.outcome, CompileOutcome::UNKNOWN_VERB_ERROR);
    ASSERT_FALSE(typo.errors.empty());
    EXPECT_NE(typo.errors.front().find("삭제한다"), std::string::npos);

    auto unbound = compiler.compileDocument("## 절차\n1. 서버에게서 응답을 저장한다.\n");
    EXPECT_EQ(unbound.outcome, CompileOutcome::COMPILE_ERROR);
}

// Unit: FIPS 180-4 SHA-256 NIST test vectors
TEST(KoreanIRUnitTest, Sha256MatchesNistVectors)
{
    EXPECT_EQ(
        sha256Hex(""),
        "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    EXPECT_EQ(
        sha256Hex("abc"),
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    EXPECT_EQ(
        sha256Hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
        "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
}

// Unit: DomainSchema file & JSON error handling
TEST(KoreanIRUnitTest, DomainSchemaRejectsMissingFileAndInvalidJson)
{
    EXPECT_THROW(
        DomainSchema::loadFromFile("tests/korean_ir/nonexistent_schema_file.json"),
        std::runtime_error);
    EXPECT_THROW(
        DomainSchema::loadFromFile("tests/korean_ir/fixtures/01_example1_possession.md"),
        std::runtime_error);
    EXPECT_THROW(
        DomainSchema::loadFromJson(nlohmann::json::array()),
        std::runtime_error);
    EXPECT_THROW(
        DomainSchema::loadFromJson(nlohmann::json{{"entities", 123}}),
        std::runtime_error);
    EXPECT_THROW(
        DomainSchema::loadFromJson(nlohmann::json{
            {"entities", {{"철수", {{"attrs", nlohmann::json::array({"사과"})}}}}},
        }),
        std::runtime_error);
}

// Unit: InflectionNormalizer eojeol splitting, particle stripping, jamo distance, and josa selection
TEST(KoreanIRUnitTest, InflectionNormalizerCoreHelpers)
{
    const auto tokens = InflectionNormalizer::splitEojeols(
        "철수는 \"사과 파이\"를 [1, 2, 3]에서 '간식'을 찾는다");
    const std::vector<std::string> expectedTokens = {
        "철수는",
        "\"사과 파이\"를",
        "[1, 2, 3]에서",
        "'간식'을",
        "찾는다",
    };
    EXPECT_EQ(tokens, expectedTokens);

    const auto sp2 = InflectionNormalizer::stripParticle("국어시험에서");
    EXPECT_EQ(sp2.base, "국어시험");
    EXPECT_EQ(sp2.particle, "에서");

    const auto sp1 = InflectionNormalizer::stripParticle("사과를");
    EXPECT_EQ(sp1.base, "사과");
    EXPECT_EQ(sp1.particle, "를");

    const auto spQuotedWithParticle = InflectionNormalizer::stripParticle("\"결과\"를");
    EXPECT_EQ(spQuotedWithParticle.base, "\"결과\"");
    EXPECT_EQ(spQuotedWithParticle.particle, "를");

    const auto spBareQuoted = InflectionNormalizer::stripParticle("\"사과를\"");
    EXPECT_EQ(spBareQuoted.base, "\"사과를\"");
    EXPECT_EQ(spBareQuoted.particle, "");

    const auto spNone = InflectionNormalizer::stripParticle("목록");
    EXPECT_EQ(spNone.base, "목록");
    EXPECT_EQ(spNone.particle, "");

    const std::vector<std::string> knownVerbs = {"삭제한다", "저장한다", "출력한다", "정렬한다"};
    const auto typoCandidates = InflectionNormalizer::jamoDistance1Candidates("삭재한다", knownVerbs);
    EXPECT_EQ(typoCandidates, std::vector<std::string>{"삭제한다"});

    const auto noCandidates = InflectionNormalizer::jamoDistance1Candidates("완전히다른동사", knownVerbs);
    EXPECT_TRUE(noCandidates.empty());

    EXPECT_EQ(InflectionNormalizer::selectEulReul("사과"), "를");
    EXPECT_EQ(InflectionNormalizer::selectEulReul("파일"), "을");
    EXPECT_EQ(InflectionNormalizer::selectEulReul("item"), "을");

    EXPECT_EQ(InflectionNormalizer::selectRoEuro("사과"), "로");
    EXPECT_EQ(InflectionNormalizer::selectRoEuro("파일"), "로");
    EXPECT_EQ(InflectionNormalizer::selectRoEuro("목록"), "으로");
}

// Unit: DiscourseContext::reset() clears all Centering-Theory slots
TEST(KoreanIRUnitTest, DiscourseContextResetClearsAllSlots)
{
    DiscourseContext ctx;
    ctx.topic = "철수";
    ctx.lastResult = "_직전결과";
    ctx.lastPatient = "목록";
    ctx.loopEntity = "학생";
    ctx.definedPredicates.insert("합격");

    ctx.reset();

    EXPECT_FALSE(ctx.topic.has_value());
    EXPECT_FALSE(ctx.lastResult.has_value());
    EXPECT_FALSE(ctx.lastPatient.has_value());
    EXPECT_FALSE(ctx.loopEntity.has_value());
    EXPECT_TRUE(ctx.definedPredicates.empty());
}

// Unit: lockEntryFromJson round-trip & malformed input rejection
TEST(KoreanIRUnitTest, LockEntryJsonValidationAndRoundTrip)
{
    LockEntry validEntry;
    validEntry.schemaVersion = "0.1";
    validEntry.sourceSha256 = sha256Hex("abc");
    validEntry.deterministic = true;
    validEntry.traceWorkflow = true;
    validEntry.loweredKsj = "출력(\"안녕\")";

    const nlohmann::json validJson = lockEntryToJson(validEntry);
    const auto parsed = lockEntryFromJson(validJson);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->schemaVersion, validEntry.schemaVersion);
    EXPECT_EQ(parsed->sourceSha256, validEntry.sourceSha256);
    EXPECT_EQ(parsed->deterministic, validEntry.deterministic);
    EXPECT_EQ(parsed->traceWorkflow, validEntry.traceWorkflow);
    EXPECT_EQ(parsed->loweredKsj, validEntry.loweredKsj);

    // Non-object JSON
    EXPECT_FALSE(lockEntryFromJson(nlohmann::json::array()).has_value());
    EXPECT_FALSE(lockEntryFromJson(nlohmann::json("not-an-object")).has_value());

    // Missing required field
    nlohmann::json missingField = validJson;
    missingField.erase("lowered_ksj");
    EXPECT_FALSE(lockEntryFromJson(missingField).has_value());

    // Wrong field type
    nlohmann::json wrongType = validJson;
    wrongType["deterministic"] = "true";
    EXPECT_FALSE(lockEntryFromJson(wrongType).has_value());

    // Short SHA-256
    nlohmann::json shortSha = validJson;
    shortSha["source_sha256"] = "ba7816bf";
    EXPECT_FALSE(lockEntryFromJson(shortSha).has_value());

    // Uppercase SHA-256 (must be lowercase hex)
    nlohmann::json upperSha = validJson;
    upperSha["source_sha256"] = std::string(64, 'A');
    EXPECT_FALSE(lockEntryFromJson(upperSha).has_value());

    // Non-hex character in SHA-256
    nlohmann::json nonHexSha = validJson;
    nonHexSha["source_sha256"] = std::string(63, 'a') + "g";
    EXPECT_FALSE(lockEntryFromJson(nonHexSha).has_value());
}

// Phase 2 Full 50/50 Corpus Gate (V8-V12 + Phase 1 V1)
TEST_F(KoreanIRTest, Phase2_ShouldPassAll50CorpusCases)
{
    auto corpus = nlohmann::json::parse(readTextFile("scripts/korean_ir_spike/corpus.json"));
    KoreanIRCompiler compiler(schema_, /*traceWorkflow=*/false);

    int passed = 0;
    const int total = static_cast<int>(corpus.size());
    for (const auto& item : corpus)
    {
        const std::string id = item.at("id").get<std::string>();
        const std::string source = item.at("source").get<std::string>();
        const std::string expected = item.at("expected_outcome").get<std::string>();

        auto res = compiler.compileDocument(source);
        bool ok = (outcomeToString(res.outcome) == expected);
        if (ok && item.contains("expected_ksj_contains"))
        {
            for (const auto& needle : item.at("expected_ksj_contains"))
            {
                if (res.ksjCode.find(needle.get<std::string>()) == std::string::npos)
                {
                    ok = false;
                    break;
                }
            }
        }
        if (ok && item.contains("expected_ksj_not_contains"))
        {
            for (const auto& forbidden : item.at("expected_ksj_not_contains"))
            {
                if (res.ksjCode.find(forbidden.get<std::string>()) != std::string::npos)
                {
                    ok = false;
                    break;
                }
            }
        }
        EXPECT_TRUE(ok) << "Corpus case failed: " << id;
        if (ok)
        {
            ++passed;
        }
    }
    EXPECT_EQ(passed, total);
}

// Phase 2 E2E Fixtures Parse & Semantic Validation (V8-V12)
TEST_F(KoreanIRTest, Phase2_FixturesParseAndValidateInCorePipeline)
{
    KoreanIRCompiler compiler(schema_, /*traceWorkflow=*/true);
    for (const auto* fixture : {
             "tests/korean_ir/fixtures/10_phase2_predicate_filter.md",
             "tests/korean_ir/fixtures/11_phase2_nominal_apply.md",
             "tests/korean_ir/fixtures/12_phase2_compound_conditions.md",
             "tests/korean_ir/fixtures/13_phase2_compound_particle_fst.md",
         })
    {
        auto res = compiler.compileDocument(readTextFile(fixture));
        ASSERT_EQ(res.outcome, CompileOutcome::COMPILED) << fixture;

        kingsejong::lexer::Lexer lexer(res.ksjCode, fixture);
        kingsejong::parser::Parser parser(lexer);
        auto program = parser.parseProgram();
        ASSERT_TRUE(parser.errors().empty()) << fixture;

        kingsejong::semantic::SemanticAnalyzer sem;
        EXPECT_TRUE(sem.analyze(program.get())) << fixture;
    }

    // Negative Phase 2 ambiguity & invalid nominalization guards
    auto mixedBool = compiler.compileDocument(
        readTextFile("tests/korean_ir/fixtures/14_phase2_mixed_bool_ambiguity.md"));
    EXPECT_EQ(mixedBool.outcome, CompileOutcome::AMBIGUITY_ERROR);

    auto invalidNom = compiler.compileDocument(
        readTextFile("tests/korean_ir/fixtures/15_phase2_invalid_nominal.md"));
    EXPECT_EQ(invalidNom.outcome, CompileOutcome::COMPILE_ERROR);
}

// Phase 2 Unit: Compound particles & FST inflection fallback
TEST(KoreanIRUnitTest, Phase2CompoundParticlesAndFstInflections)
{
    const auto spFrom1 = InflectionNormalizer::stripParticle("서버로부터");
    EXPECT_EQ(spFrom1.base, "서버");
    EXPECT_EQ(spFrom1.particle, "로부터");

    const auto spFrom2 = InflectionNormalizer::stripParticle("파일으로부터");
    EXPECT_EQ(spFrom2.base, "파일");
    EXPECT_EQ(spFrom2.particle, "으로부터");

    const auto spFrom3 = InflectionNormalizer::stripParticle("관리자에게서");
    EXPECT_EQ(spFrom3.base, "관리자");
    EXPECT_EQ(spFrom3.particle, "에게서");

    const auto fstSort = InflectionNormalizer::lookupInflection("정렬해");
    ASSERT_TRUE(fstSort.has_value());
    EXPECT_EQ(fstSort->lemma, "정렬하다");
    EXPECT_EQ(fstSort->link, ClauseLink::PIPE_ASEO);

    // Unknown stems and typos must never match FST fallback
    EXPECT_FALSE(InflectionNormalizer::lookupInflection("검토해").has_value());
    EXPECT_FALSE(InflectionNormalizer::lookupInflection("삭재한다").has_value());
}
