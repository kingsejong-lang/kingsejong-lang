/**
 * @file RenameOracleTest.cpp
 * @brief TokenTree 구조와 파서 AST 를 견주는 자동 시험과 실행 중 방어 장치 검증
 */

#include <gtest/gtest.h>
#include "lexer/Lexer.h"
#include "lsp/RenamePlanner.h"
#include "lsp/RenameStructure.h"
#include "parser/Parser.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace kingsejong;
using namespace kingsejong::lsp;

bool isRepoRoot(const std::filesystem::path& dir)
{
    namespace fs = std::filesystem;
    return fs::is_regular_file(dir / "CMakeLists.txt") && fs::is_directory(dir / "examples") &&
           fs::is_directory(dir / "stdlib");
}

std::filesystem::path findRepoRoot()
{
    namespace fs = std::filesystem;
    auto climb = [](fs::path dir) -> fs::path {
        while (!dir.empty())
        {
            if (isRepoRoot(dir))
            {
                return dir;
            }
            const fs::path parent = dir.parent_path();
            if (parent == dir)
            {
                break;
            }
            dir = parent;
        }
        return {};
    };

    const fs::path cwd = fs::current_path();
    if (const fs::path fromCwd = climb(cwd); !fromCwd.empty())
    {
        return fromCwd;
    }
    std::error_code ec;
    const fs::path fromFile = climb(fs::absolute(fs::path(__FILE__), ec).lexically_normal().parent_path());
    return fromFile.empty() ? cwd : fromFile;
}

std::vector<std::filesystem::path> collectKsjFiles(const std::filesystem::path& dir)
{
    std::vector<std::filesystem::path> files;
    if (!std::filesystem::is_directory(dir))
    {
        return files;
    }
    for (const auto& entry : std::filesystem::directory_iterator(dir))
    {
        if (entry.is_regular_file() && entry.path().extension() == ".ksj")
        {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());
    return files;
}

std::string readFileText(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return std::string{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

std::unique_ptr<ast::Program> parseStrict(const std::string& content, std::string& errorOut)
{
    lexer::Lexer lexer(content);
    parser::Parser parser(lexer);
    auto program = parser.parseProgram();
    if (!program || !parser.errors().empty())
    {
        errorOut = parser.errors().empty() ? "null program" : parser.errors().front();
        return nullptr;
    }
    return program;
}

void expectStructureMatchesAst(const std::string& content, const std::string& label)
{
    std::string parseError;
    const auto program = parseStrict(content, parseError);
    ASSERT_NE(program, nullptr) << label << ": parse failed: " << parseError;
    const TokenTree tree(content);
    EXPECT_TRUE(tree.isBalanced()) << label;
    EXPECT_EQ(verifyStructureAgainstAst(tree, *program), "") << label;
}

const ModuleResolver kNoModules = [](const std::string&, const std::string&) { return std::string(); };

} // namespace

TEST(RenameOracleTest, MatchesAstOnAllExamplesAndStdlib)
{
    const std::filesystem::path root = findRepoRoot();
    const auto examples = collectKsjFiles(root / "examples");
    const auto stdlib = collectKsjFiles(root / "stdlib");

    ASSERT_GE(examples.size(), 53u) << "examples directory: " << (root / "examples");
    ASSERT_GE(stdlib.size(), 22u) << "stdlib directory: " << (root / "stdlib");

    for (const auto& path : examples)
    {
        expectStructureMatchesAst(readFileText(path), path.generic_string());
    }
    for (const auto& path : stdlib)
    {
        expectStructureMatchesAst(readFileText(path), path.generic_string());
    }
}

TEST(RenameOracleTest, MatchesAstOnCommonHandcraftedShapes)
{
    struct Sample
    {
        const char* name;
        const char* code;
    };

    const std::vector<Sample> samples = {
        {"functions_methods_ctors_async",
         "함수 합(a, b) { 반환 a + b }\n"
         "비동기 함수 가져오기값(x) { 반환 대기 x }\n"
         "익명 = 함수(y) { 반환 y + 1 }\n"
         "클래스 점 {\n"
         "    공개 정수 x = 1\n"
         "    생성자(x) { 자신.x = x }\n"
         "    공개 함수 보기(배열 목록) { 반환 길이(목록) + 자신.x }\n"
         "}\n"},
        {"else_if_chain",
         "함수 부호(x) {\n"
         "    만약 (x > 0) {\n"
         "        반환 1\n"
         "    } 아니면 만약 (x < 0) {\n"
         "        반환 -1\n"
         "    } 아니면 {\n"
         "        반환 0\n"
         "    }\n"
         "}\n"},
        {"assign_hamsu_block",
         "x = 1\n"
         "함수 겉(x) {\n"
         "    함수 = (x) { 출력(x) }\n"
         "    반환 x\n"
         "}\n"},
        {"assign_hamsu_expr",
         "값 = 1\n"
         "함수 = (1 + 2) * 3\n"
         "출력(값)\n"},
        {"after_dot_hamsu_decl",
         "x = 1\n"
         "a = 0\n"
         "참 또는 a.함수\n"
         "함수 f(x) { 반환 x }\n"
         "클래스 통 {\n"
         "    공개 정수 k = 참 또는 a.함수\n"
         "    공개 함수 m(y) { 반환 y }\n"
         "}\n"
         "참 또는 a.함수\n"
         "클래스 점 { 공개 정수 v = 1 }\n"},
        {"class_after_break_and_continue",
         "반복 (참) {\n"
         "    중단\n"
         "    클래스 점 { 공개 정수 x = 1 }\n"
         "}\n"
         "반복 (참) {\n"
         "    계속\n"
         "    클래스 원 상속 점 { 공개 정수 y = 2 }\n"
         "}\n"},
        {"parenthesized_range_loop",
         "x = 1\n"
         "(i)가 1부터 2까지 {\n"
         "    출력(x, i)\n"
         "}\n"
         "출력(x)\n"},
        {"dot_ctor_in_field_initializer",
         "x = 1\n"
         "a = 0\n"
         "클래스 통 {\n"
         "    정수 k = 참 또는 a.생성자()\n"
         "}\n"
         "출력(x)\n"},
        {"keyword_named_methods",
         "클래스 통 {\n"
         "    공개 함수 함수(a) { 반환 a }\n"
         "    공개 함수 생성자(b) { 반환 b }\n"
         "    공개 함수 가져오기(c) { 반환 c }\n"
         "    공개 함수 _(d) { 반환 d }\n"
         "}\n"},
        {"block_after_dot_class",
         "x = 1\n"
         "b = 2\n"
         "a = 0\n"
         "참 또는 a.클래스\n"
         "b {\n"
         "    정수 x = 99\n"
         "    함수 h() { 반환 x }\n"
         "    출력(h())\n"
         "}\n"},
        {"defect_b_boundaries",
         "x = 1\n"
         "y = 1\n"
         "함수 g(v) { 반환 v }\n"
         "문자 = 함수(v) { 반환 v }\n"
         "마지막 = 함수(v) { 반환 v }\n"
         "함수 겉(x) {\n"
         "    시도 { x가 g !y부터 2까지 { 출력(x) } } 오류 (e) { 출력(e) }\n"
         "    시도 { x가 g ~y부터 2까지 { 출력(x) } } 오류 (e) { 출력(e) }\n"
         "    시도 { x 가 문자 y + 0부터 2까지 { 출력(x) } } 오류 (e) { 출력(e) }\n"
         "    시도 { x가 g 마지막(1)부터 2까지 { 출력(x) } } 오류 (e) { 출력(e) }\n"
         "    반환 x\n"
         "}\n"},
        {"loops_catch_whole_decl_late_decl_possessive_match",
         "정수 합 = 10\n"
         "함수 f(c) {\n"
         "    정수 지역 = c + 1\n"
         "    i가 1부터 3까지 { 출력(i) }\n"
         "    [1, 2] 각각에 대해 수로 { 출력(수) }\n"
         "    시도 { 던지다 \"x\" } 오류 (e) { 출력(e) } 마지막 { 출력(지역) }\n"
         "    함수 안() { 반환 합 }\n"
         "    정수 합 = 3\n"
         "    d = {\"키\": 1}\n"
         "    v = d의 키\n"
         "    r = v 에 대해 {\n"
         "        [a, -1] -> a\n"
         "        n when n > 0 -> n\n"
         "        _ -> 0\n"
         "    }\n"
         "    반환 안() + r\n"
         "}\n"},
    };

    for (const auto& sample : samples)
    {
        expectStructureMatchesAst(sample.code, sample.name);
    }

    // 빈 목록 회귀 방지: 단일 줄 범위 반복문·각각에 대해·오류 (e)·함수 전체 타입 선언을 실제로 찾는다
    {
        const std::string code =
            "함수 f() {\n"
            "    정수 지역 = 1\n"
            "    i가 1부터 3까지 { 출력(i) }\n"
            "    [1, 2] 각각에 대해 수로 { 출력(수) }\n"
            "    시도 { 던지다 \"x\" } 오류 (e) { 출력(e) }\n"
            "    반환 지역\n"
            "}\n";
        const TokenTree tree(code);
        ASSERT_TRUE(tree.isBalanced());
        ASSERT_EQ(tree.functions().size(), 1u);

        bool foundRange = false;
        bool foundForEach = false;
        bool foundCatch = false;
        bool foundWholeDecl = false;
        const auto& tokens = tree.tokens();
        for (size_t i = 0; i < tokens.size(); ++i)
        {
            if (tokens[i].type != lexer::TokenType::IDENTIFIER)
            {
                continue;
            }
            if (tokens[i].literal == "i" && tree.bodyOfVariable(i) != NO_TOKEN)
            {
                foundRange = true;
            }
            if (tokens[i].literal == "수" && tree.bodyOfVariable(i) != NO_TOKEN)
            {
                foundForEach = true;
            }
            if (tokens[i].literal == "e" && tree.bodyOfVariable(i) != NO_TOKEN)
            {
                foundCatch = true;
            }
            if (tokens[i].literal == "지역" && !foundWholeDecl &&
                tree.declaresForWholeFunction(tree.functions()[0], i))
            {
                foundWholeDecl = true;
            }
        }
        EXPECT_TRUE(foundRange);
        EXPECT_TRUE(foundForEach);
        EXPECT_TRUE(foundCatch);
        EXPECT_TRUE(foundWholeDecl);
    }
}

TEST(RenameOracleTest, RenamesWithoutFalseRefusalOnParenthesizedLoopAndClassHeaders)
{
    const std::string uri = "file:///oracle.ksj";

    {
        const std::string code =
            "x = 1\n"
            "(i)가 1부터 2까지 {\n"
            "    출력(x, i)\n"
            "}\n"
            "출력(x)\n";
        const RenamePlan planX = planRename(code, uri, 0, 0, "y", kNoModules);
        EXPECT_EQ(planX.problem, "");
        EXPECT_EQ(planX.edits.size(), 3u);

        const RenamePlan planI = planRename(code, uri, 1, 1, "j", kNoModules);
        EXPECT_EQ(planI.problem, "");
        EXPECT_EQ(planI.edits.size(), 2u);
    }

    for (const std::string prefix : {"반복 (참) {\n    중단\n", "반복 (참) {\n    계속\n"})
    {
        const std::string code =
            prefix +
            "    클래스 점 { 공개 정수 x = 1 }\n"
            "}\n"
            "합 = 1\n"
            "출력(합)\n";
        const RenamePlan plan = planRename(code, uri, 4, 0, "총합", kNoModules);
        EXPECT_EQ(plan.problem, "") << prefix;
        EXPECT_EQ(plan.edits.size(), 2u) << prefix;

        const RenamePlan planCls = planRename(code, uri, 2, 8, "위치", kNoModules);
        EXPECT_EQ(planCls.problem, "") << prefix;
        EXPECT_EQ(planCls.edits.size(), 1u) << prefix;
    }

    {
        const std::string code =
            "a = 0\n"
            "참 또는 a.함수\n"
            "클래스 점 { 공개 정수 x = 1 }\n"
            "출력(점())\n";
        const RenamePlan plan = planRename(code, uri, 2, 4, "위치", kNoModules);
        EXPECT_EQ(plan.problem, "");
        EXPECT_EQ(plan.edits.size(), 2u);
    }
}

TEST(RenameOracleTest, NeverSilentlyCorruptsRareBoundaryShapes)
{
    const std::string uri = "file:///rare.ksj";
    struct RareCase
    {
        const char* name;
        const char* code;
        int line;
        int col;
    };

    const std::vector<RareCase> cases = {
        {"non_josa_keyword_assign",
         "x = 1\n"
         "함수 g(v) { 반환 v }\n"
         "함수 겉(x) {\n"
         "    시도 { x가 g 오류 = 1부터 2까지 { 출력(x) } } 오류 (e) { 출력(e) }\n"
         "    반환 x\n"
         "}\n",
         2, 5},
        {"block_before_minus_range",
         "x = 1\n"
         "함수 g(v) { 반환 v }\n"
         "함수 겉(x) {\n"
         "    시도 { x가 g { } -1부터 2까지 { 출력(x) } } 오류 (e) { 출력(e) }\n"
         "    반환 x\n"
         "}\n",
         2, 5},
        {"range_end_then_bang_range",
         "x = 1\n"
         "y = 1\n"
         "함수 겉(x) {\n"
         "    시도 { x가 1 + 2초과 3까지 !y부터 5까지 { 출력(x) } } 오류 (e) { 출력(e) }\n"
         "    반환 x\n"
         "}\n",
         2, 5},
        {"assign_inside_start_expr",
         "x = 1\n"
         "y = 1\n"
         "함수 겉(x) {\n"
         "    시도 { x가 y = 1부터 2까지 { 출력(x) } } 오류 (e) { 출력(e) }\n"
         "    반환 x\n"
         "}\n",
         2, 5},
    };

    for (const auto& tc : cases)
    {
        const RenamePlan plan = planRename(tc.code, uri, tc.line, tc.col, "새이름Z", kNoModules);
        const bool safelyRefused = plan.edits.empty() && plan.problem == "문서의 구조를 확인할 수 없습니다";
        const bool cleanlyRenamedAll = plan.problem.empty() && plan.edits.size() == 4u;
        EXPECT_TRUE(safelyRefused || cleanlyRenamedAll)
            << tc.name << ": problem='" << plan.problem << "', edits=" << plan.edits.size();
    }
}

TEST(RenameOracleTest, VerifierSelfCheckPassesNormalAndCatchesMismatches)
{
    // 정상 입력에서는 통과해야 한다 ("언제나 거부" 방지)
    expectStructureMatchesAst("함수 f(x) { 반환 x + 1 }\n출력(f(3))\n", "normal");

    // 의도적으로 토큰 구조와 AST 가 어긋나는 입력에서는 비어 있지 않은 이유를 돌려주어야 한다 ("언제나 통과" 방지)
    const std::vector<std::pair<const char*, const char*>> mismatched = {
        {"rare_loop_assign",
         "x = 1\n"
         "함수 g(v) { 반환 v }\n"
         "함수 겉(x) {\n"
         "    시도 { x가 g 오류 = 1부터 2까지 { 출력(x) } } 오류 (e) { 출력(e) }\n"
         "    반환 x\n"
         "}\n"},
        {"rare_loop_block",
         "x = 1\n"
         "함수 g(v) { 반환 v }\n"
         "함수 겉(x) {\n"
         "    시도 { x가 g { } -1부터 2까지 { 출력(x) } } 오류 (e) { 출력(e) }\n"
         "    반환 x\n"
         "}\n"},
        {"possessive_index_member_mismatch",
         "d = {\"f\": [1]}\n"
         "f = [2]\n"
         "출력(d의 f[0])\n"},
    };

    for (const auto& [label, code] : mismatched)
    {
        std::string parseError;
        const auto program = parseStrict(code, parseError);
        ASSERT_NE(program, nullptr) << label << ": " << parseError;
        const TokenTree tree(code);
        ASSERT_TRUE(tree.isBalanced()) << label;
        const std::string reason = verifyStructureAgainstAst(tree, *program);
        EXPECT_FALSE(reason.empty()) << label << " should trigger AST mismatch";
    }
}
