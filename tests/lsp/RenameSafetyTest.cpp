/**
 * @file RenameSafetyTest.cpp
 * @brief 이름 바꾸기가 다른 문서나 다른 심볼을 고치지 않는지 확인한다
 *
 * 바꿀 수 있으면 자기 문서의 정확한 자리만 돌려주고, 확실하지 않으면 이유를 알리는 오류로
 * 답해야 한다. 심볼 표는 문서마다 따로 있어야 한다.
 */

#include <gtest/gtest.h>
#include "lsp/LanguageServer.h"
#include "lsp/RenamePlanner.h"
#include "lsp/SymbolCollector.h"
#include "lexer/Lexer.h"
#include "parser/Parser.h"
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

using json = nlohmann::json;
using namespace kingsejong::lsp;

namespace {

constexpr int REQUEST_FAILED = -32803;
constexpr int INVALID_PARAMS = -32602;
const std::string REFUSED = "이름을 바꾸지 않았습니다: ";

} // namespace

/**
 * @brief 언어 서버에 문서를 열고 이름 바꾸기의 답을 한 줄 글로 받는다
 */
class RenameSafetyTest : public ::testing::Test
{
protected:
    LanguageServer server;
    int nextId = 1;

    void SetUp() override
    {
        request("initialize", json::object());
    }

    json request(const std::string& method, const json& params)
    {
        return server.handleRequest({{"jsonrpc", "2.0"}, {"id", nextId++}, {"method", method}, {"params", params}});
    }

    void notify(const std::string& method, const json& params)
    {
        server.handleRequest({{"jsonrpc", "2.0"}, {"method", method}, {"params", params}});
    }

    void open(const std::string& uri, const std::string& text)
    {
        notify("textDocument/didOpen",
               {{"textDocument", {{"uri", uri}, {"languageId", "kingsejong"}, {"version", 1}, {"text", text}}}});
    }

    void change(const std::string& uri, const std::string& text)
    {
        notify("textDocument/didChange",
               {{"textDocument", {{"uri", uri}, {"version", 2}}}, {"contentChanges", json::array({{{"text", text}}})}});
    }

    void close(const std::string& uri)
    {
        notify("textDocument/didClose", {{"textDocument", {{"uri", uri}}}});
    }

    json ask(const std::string& method, const std::string& uri, int line, int character, json extra = json::object())
    {
        extra["textDocument"] = {{"uri", uri}};
        extra["position"] = {{"line", line}, {"character", character}};
        return request("textDocument/" + method, extra);
    }

    static std::string show(const json& range)
    {
        return std::to_string(range["start"]["line"].get<int>()) + ":" +
               std::to_string(range["start"]["character"].get<int>()) + "-" +
               std::to_string(range["end"]["character"].get<int>());
    }

    /// 이름 바꾸기의 답을 한 줄로 적는다: "a.ksj 0:3-5 셈, ..." | "null" | "<코드> <문구>"
    std::string rename(const std::string& uri, int line, int character, const std::string& newName)
    {
        json response = ask("rename", uri, line, character, {{"newName", newName}});
        if (response.contains("error"))
        {
            return std::to_string(response["error"]["code"].get<int>()) + " " +
                   response["error"]["message"].get<std::string>();
        }
        if (response["result"].is_null())
        {
            return "null";
        }
        std::string text;
        for (const auto& [target, edits] : response["result"]["changes"].items())
        {
            for (const auto& edit : edits)
            {
                text += (text.empty() ? "" : ", ") + target.substr(target.rfind('/') + 1) + " " + show(edit["range"]) +
                        " " + edit["newText"].get<std::string>();
            }
        }
        return text;
    }

    /// 문서 하나를 열어 이름을 바꿔 본다
    std::string renameIn(const std::string& text, int line, int character, const std::string& newName)
    {
        const std::string uri = "file:///x" + std::to_string(nextId) + ".ksj";
        open(uri, text);
        std::string answer = rename(uri, line, character, newName);
        close(uri);
        size_t at = 0;
        const std::string name = uri.substr(uri.rfind('/') + 1) + " ";
        while ((at = answer.find(name, at)) != std::string::npos)
        {
            answer.erase(at, name.size());
        }
        return answer;
    }

    static std::string refused(const std::string& problem)
    {
        return std::to_string(REQUEST_FAILED) + " " + REFUSED + problem;
    }
};

// ============================================================================
// 문서마다 따로 있는 심볼 표
// ============================================================================

TEST_F(RenameSafetyTest, EachDocumentUsesItsOwnSymbols)
{
    open("file:///a.ksj", "함수 계산(값) {\n    반환 값 * 2\n}\n출력(계산(3))\n");
    open("file:///b.ksj", "# 다른 파일\n정수 가격 = 5\n\n\n함수 계산(값) {\n    반환 값 + 가격\n}\n출력(계산(3))\n");
    open("file:///c.ksj", "\n함수 계산(폭) {\n    반환 폭\n}\n출력(계산(3))\n");

    EXPECT_EQ(rename("file:///a.ksj", 0, 3, "셈"), "a.ksj 0:3-5 셈, a.ksj 3:3-5 셈");
    EXPECT_EQ(rename("file:///b.ksj", 4, 3, "셈"), "b.ksj 4:3-5 셈, b.ksj 7:3-5 셈");
    EXPECT_EQ(rename("file:///c.ksj", 1, 3, "셈"), "c.ksj 1:3-5 셈, c.ksj 4:3-5 셈");

    close("file:///c.ksj");
    close("file:///b.ksj");
    EXPECT_EQ(rename("file:///a.ksj", 0, 3, "셈"), "a.ksj 0:3-5 셈, a.ksj 3:3-5 셈");
}

TEST_F(RenameSafetyTest, DefinitionReferencesAndHoverStayInTheDocument)
{
    open("file:///a.ksj", "함수 계산(값) {\n    반환 값 * 2\n}\n출력(계산(3))\n");
    open("file:///b.ksj", "함수 계산(값, 폭) {\n    반환 값 + 폭\n}\n\n\n출력(계산(3, 1))\n");

    json definition = ask("definition", "file:///a.ksj", 3, 3)["result"];
    EXPECT_EQ(definition["uri"], "file:///a.ksj");
    EXPECT_EQ(show(definition["range"]), "0:3-5");

    json references = ask("references", "file:///a.ksj", 0, 3, {{"context", {{"includeDeclaration", true}}}})["result"];
    ASSERT_EQ(references.size(), 2u);
    for (const auto& reference : references)
    {
        EXPECT_EQ(reference["uri"], "file:///a.ksj");
    }
    EXPECT_EQ(show(references[1]["range"]), "3:3-5");

    EXPECT_EQ(ask("hover", "file:///a.ksj", 3, 3)["result"]["contents"]["value"], "함수 계산(값)");
    EXPECT_EQ(ask("hover", "file:///b.ksj", 5, 3)["result"]["contents"]["value"], "함수 계산(값, 폭)");
}

// 정의가 다른 문서에만 있는 이름은 이 문서에서 고칠 것이 없다
TEST_F(RenameSafetyTest, SymbolOfAnotherDocumentIsNotFoundByName)
{
    open("file:///a.ksj", "출력(가격)\n");
    open("file:///b.ksj", "정수 가격 = 5\n출력(가격)\n");

    EXPECT_EQ(rename("file:///a.ksj", 0, 3, "값"), "null");
    EXPECT_TRUE(ask("definition", "file:///a.ksj", 0, 3)["result"].is_null());
    EXPECT_TRUE(ask("hover", "file:///a.ksj", 0, 3)["result"].is_null());
}

TEST_F(RenameSafetyTest, ChangedDocumentUsesNewPositionsAndClosedDocumentIsAnError)
{
    open("file:///a.ksj", "합 = 1\n출력(합)\n");
    open("file:///b.ksj", "합 = 1\n");
    change("file:///a.ksj", "\n합 = 1\n출력(합)\n");
    EXPECT_EQ(rename("file:///a.ksj", 1, 0, "총합"), "a.ksj 1:0-1 총합, a.ksj 2:3-4 총합");

    close("file:///a.ksj");
    EXPECT_EQ(rename("file:///a.ksj", 1, 0, "총합"),
              std::to_string(INVALID_PARAMS) + " Document not found: file:///a.ksj");

    // 닫았다가 다른 내용으로 다시 열면 새 내용을 본다
    open("file:///a.ksj", "\n\n합 = 1\n");
    EXPECT_EQ(rename("file:///a.ksj", 2, 0, "총합"), "a.ksj 2:0-1 총합");
}

// ============================================================================
// 바꾸지 않는 경우
// ============================================================================

TEST_F(RenameSafetyTest, RefusesDocumentWithSyntaxErrors)
{
    const std::string expected = refused("문서에 구문 오류가 있습니다");
    EXPECT_EQ(renameIn("학번 = 3\n출력(학번)\n", 0, 0, "번호"), expected);
    EXPECT_EQ(renameIn("합 = 1\n출력(합\n", 0, 0, "총합"), expected);
    // 고치던 문서에 오류가 생기면 전에 만든 표로 답하지 않는다
    open("file:///a.ksj", "합 = 1\n출력(합)\n");
    change("file:///a.ksj", "\n합 = = 1\n출력(합)\n");
    EXPECT_EQ(rename("file:///a.ksj", 1, 0, "총합"), expected);
}

TEST_F(RenameSafetyTest, RefusesNamesThatAreNotIdentifiers)
{
    const std::string text = "합 = 1\n출력(합)\n";
    for (const std::string name :
         {"1 잘못된 이름", "만약", "총합 = 1", "총합 ", " 총합", "총합#", "가 나", "학번", "3", "_", "\"합\"", "합\n"})
    {
        EXPECT_EQ(renameIn(text, 0, 0, name), refused("이름으로 쓸 수 없습니다 ('" + name + "')")) << name;
    }
    EXPECT_EQ(renameIn(text, 0, 0, ""), "null");
}

TEST_F(RenameSafetyTest, RefusesClassMembers)
{
    const std::string text =
        "클래스 계좌 {\n"
        "    공개 정수 잔액\n"
        "    공개 함수 조회() {\n"
        "        반환 자신.잔액\n"
        "    }\n"
        "}\n";
    EXPECT_EQ(renameIn(text, 1, 10, "금액"), refused("클래스 멤버는 쓰인 곳을 모두 찾을 수 없습니다 ('잔액')"));
    EXPECT_EQ(renameIn(text, 2, 10, "확인"), refused("클래스 멤버는 쓰인 곳을 모두 찾을 수 없습니다 ('조회')"));
}

TEST_F(RenameSafetyTest, RefusesNameDefinedTwiceInOneScope)
{
    EXPECT_EQ(renameIn("정수 i = 1\ni가 1부터 3까지 반복한다 {\n    출력(i)\n}\n출력(i)\n", 0, 3, "j"),
              refused("같은 범위에 같은 이름의 정의가 둘 이상 있습니다 ('i')"));
}

TEST_F(RenameSafetyTest, RefusesNameUsedInInterpolation)
{
    EXPECT_EQ(renameIn("수량 = 3\n출력(\"수량: ${수량}\")\n출력(수량)\n", 0, 0, "개수"),
              refused("문자열 안의 ${...} 에서 쓰이고 있습니다 ('수량', 2줄)"));
    EXPECT_EQ(renameIn("단가 = 2\n수량 = 3\n출력('합계 ${단가 * (수량 + 1)}원')\n", 1, 0, "개수"),
              refused("문자열 안의 ${...} 에서 쓰이고 있습니다 ('수량', 3줄)"));
    // 이름이 ${...} 밖의 글자로만 나오면 바꿀 수 있다
    EXPECT_EQ(renameIn("수량 = 3\n단가 = 2\n출력(\"수량 $수량 {수량} ${단가} 수량\")\n", 0, 0, "개수"), "0:0-2 개수");
}

// 보간 안의 이름은 심볼 표에 첫 줄의 위치로 적힌다. 첫 줄에 있는 다른 이름과 섞이면 안 된다
TEST_F(RenameSafetyTest, FirstLineNameIsNotMixedWithInterpolatedName)
{
    const std::string text = "이름 = \"철수\"\n나이 = 3\n출력(\"${나이}살\" + 이름)\n";
    EXPECT_EQ(renameIn(text, 0, 0, "성명"), "0:0-2 성명, 2:14-16 성명");
    EXPECT_EQ(renameIn(text, 1, 0, "살"), refused("문자열 안의 ${...} 에서 쓰이고 있습니다 ('나이', 3줄)"));

    open("file:///a.ksj", text);
    EXPECT_EQ(show(ask("definition", "file:///a.ksj", 0, 0)["result"]["range"]), "0:0-2");
    // 첫 줄의 내장 함수 자리는 어느 심볼의 것도 아니다
    open("file:///b.ksj", "출력(1)\n합 = 1\n출력(\"${합}\")\n");
    EXPECT_TRUE(ask("definition", "file:///b.ksj", 0, 0)["result"].is_null());
    EXPECT_EQ(rename("file:///b.ksj", 0, 0, "쓰기"), "null");
}

TEST_F(RenameSafetyTest, RefusesNameThatIsAlreadyUsed)
{
    EXPECT_EQ(renameIn("합 = 1\n총합 = 2\n출력(합 + 총합)\n", 0, 0, "총합"),
              refused("이미 문서에서 쓰이는 이름입니다 ('총합', 2줄)"));
    EXPECT_EQ(renameIn("총합 = 2\n합 = 1\n출력(\"${총합}\")\n", 1, 0, "총합"),
              refused("이미 문서에서 쓰이는 이름입니다 ('총합', 1줄)"));
    EXPECT_EQ(renameIn("합 = 1\n출력('${길이(\"가\")}')\n", 0, 0, "길이"),
              refused("이미 문서에서 쓰이는 이름입니다 ('길이', 2줄)"));
    // 내장 함수의 이름을 빼앗으면 출력이 불리지 않는다
    EXPECT_EQ(renameIn("합 = 1\n출력(합)\n", 0, 0, "출력"), refused("이미 문서에서 쓰이는 이름입니다 ('출력', 2줄)"));
}

TEST_F(RenameSafetyTest, RefusesNameWithUnknownUse)
{
    // 함수 안의 x 는 뒤에 정의된 전역 x 인데 심볼 표에는 없다
    EXPECT_EQ(renameIn("함수 읽기() {\n    반환 x\n}\nx = 1\n출력(읽기())\n", 3, 0, "y"),
              refused("어느 정의의 것인지 알 수 없는 곳이 있습니다 ('x', 2줄)"));
}

// 반복문 머리에 쓴 반복 변수와 같은 이름은 바깥 변수를 읽는다
TEST_F(RenameSafetyTest, RefusesLoopVariableNameInItsOwnHeader)
{
    const std::string range =
        "정수 i = 3\n"
        "함수 세기() {\n"
        "    i가 1부터 i까지 반복한다 {\n"
        "        출력(i)\n"
        "    }\n"
        "}\n"
        "세기()\n";
    EXPECT_EQ(renameIn(range, 0, 3, "끝값"), refused("어느 정의의 것인지 알 수 없는 곳이 있습니다 ('i', 3줄)"));
    EXPECT_EQ(renameIn(range, 3, 11, "순서"), refused("어느 정의의 것인지 알 수 없는 곳이 있습니다 ('i', 3줄)"));

    const std::string each =
        "이름 = [\"가\", \"나\"]\n"
        "함수 부르기() {\n"
        "    이름 각각에 대해 이름으로 {\n"
        "        출력(이름)\n"
        "    }\n"
        "}\n"
        "부르기()\n";
    EXPECT_EQ(renameIn(each, 0, 0, "명단"), refused("어느 정의의 것인지 알 수 없는 곳이 있습니다 ('이름', 3줄)"));
    EXPECT_EQ(renameIn(each, 3, 11, "사람"), refused("어느 정의의 것인지 알 수 없는 곳이 있습니다 ('이름', 3줄)"));

    // 머리에 같은 이름이 없으면 함수 안의 반복 변수와 전역 변수는 서로 다른 이름이다
    const std::string separate =
        "정수 i = 3\n"
        "함수 세기() {\n"
        "    i가 1부터 2까지 반복한다 {\n"
        "        출력(i)\n"
        "    }\n"
        "}\n"
        "세기()\n"
        "출력(i)\n";
    EXPECT_EQ(renameIn(separate, 0, 3, "끝값"), "0:3-4 끝값, 7:3-4 끝값");
    EXPECT_EQ(renameIn(separate, 2, 4, "순서"), "2:4-5 순서, 3:11-12 순서");
}

// 함수 안에서 타입 없이 대입하면 바깥 변수에 쓴다. 바깥 변수가 함수보다 뒤에 정의되면 심볼 표에는 따로 적힌다
TEST_F(RenameSafetyTest, RefusesNameThatAFunctionAssignsOutside)
{
    const std::string onlyAssigned =
        "함수 준비() {\n"
        "    상태 = 5\n"
        "}\n"
        "정수 상태 = 1\n"
        "준비()\n"
        "출력(상태)\n";
    const std::string alsoRead =
        "함수 준비() {\n"
        "    상태 = 5\n"
        "    출력(상태)\n"
        "}\n"
        "상태 = 1\n"
        "준비()\n"
        "출력(상태)\n";
    const std::string returned =
        "함수 두배(값) {\n"
        "    임시 = 값 * 2\n"
        "    반환 임시\n"
        "}\n"
        "임시 = 5\n"
        "출력(두배(임시), 임시)\n";
    const std::string state = refused("어느 정의의 것인지 알 수 없는 곳이 있습니다 ('상태', 2줄)");
    const std::string temporary = refused("어느 정의의 것인지 알 수 없는 곳이 있습니다 ('임시', 2줄)");
    // 두 정의 가운데 어느 쪽에서 시작해도 같다
    EXPECT_EQ(renameIn(onlyAssigned, 3, 3, "단계"), state);
    EXPECT_EQ(renameIn(onlyAssigned, 1, 4, "단계"), state);
    EXPECT_EQ(renameIn(alsoRead, 4, 0, "단계"), state);
    EXPECT_EQ(renameIn(alsoRead, 1, 4, "단계"), state);
    EXPECT_EQ(renameIn(returned, 4, 0, "입력값"), temporary);
    EXPECT_EQ(renameIn(returned, 1, 4, "입력값"), temporary);

    const std::string nested =
        "상태 = 1\n"
        "함수 준비() {\n"
        "    함수 상태() {\n"
        "        반환 2\n"
        "    }\n"
        "}\n"
        "준비()\n"
        "출력(상태())\n";
    EXPECT_EQ(renameIn(nested, 0, 0, "단계"), refused("어느 정의의 것인지 알 수 없는 곳이 있습니다 ('상태', 3줄)"));
}

// 바깥 변수는 전역만이 아니라 감싼 함수의 변수일 수도 있고, 메서드와 이름 없는 함수도 바깥에 쓴다
TEST_F(RenameSafetyTest, RefusesNameThatAnInnerFunctionAssignsOutside)
{
    const std::string inner =
        "함수 밖() {\n"
        "    함수 안() {\n"
        "        합 = 7\n"
        "        반환 합\n"
        "    }\n"
        "    합 = 1\n"
        "    출력(안())\n"
        "    출력(합)\n"
        "}\n"
        "밖()\n";
    EXPECT_EQ(renameIn(inner, 5, 4, "총합"), refused("어느 정의의 것인지 알 수 없는 곳이 있습니다 ('합', 3줄)"));
    EXPECT_EQ(renameIn(inner, 2, 8, "총합"), refused("어느 정의의 것인지 알 수 없는 곳이 있습니다 ('합', 3줄)"));

    const std::string method =
        "클래스 상자 {\n"
        "    공개 함수 담기() {\n"
        "        합 = 7\n"
        "        반환 합\n"
        "    }\n"
        "}\n"
        "합 = 1\n"
        "출력(합)\n";
    EXPECT_EQ(renameIn(method, 6, 0, "총합"), refused("어느 정의의 것인지 알 수 없는 곳이 있습니다 ('합', 3줄)"));

    const std::string constructor =
        "클래스 상자 {\n"
        "    생성자() {\n"
        "        합 = 7\n"
        "        출력(합)\n"
        "    }\n"
        "}\n"
        "합 = 1\n"
        "출력(합)\n";
    EXPECT_EQ(renameIn(constructor, 6, 0, "총합"), refused("어느 정의의 것인지 알 수 없는 곳이 있습니다 ('합', 3줄)"));

    const std::string anonymous =
        "바꾸기 = 함수() {\n"
        "    합 = 7\n"
        "    반환 합\n"
        "}\n"
        "합 = 1\n"
        "출력(바꾸기(), 합)\n";
    EXPECT_EQ(renameIn(anonymous, 4, 0, "총합"), refused("어느 정의의 것인지 알 수 없는 곳이 있습니다 ('합', 2줄)"));
}

// 다른 함수에만 있는 이름, 타입을 적은 선언, 매개변수는 실행할 때도 다른 변수다
TEST_F(RenameSafetyTest, RenamesNameThatAFunctionKeepsToItself)
{
    const std::string functions =
        "함수 하나() {\n"
        "    합 = 1\n"
        "    반환 합\n"
        "}\n"
        "함수 둘() {\n"
        "    합 = 2\n"
        "}\n"
        "출력(하나(), 둘())\n";
    EXPECT_EQ(renameIn(functions, 1, 4, "총합"), "1:4-5 총합, 2:7-8 총합");
    EXPECT_EQ(renameIn(functions, 5, 4, "총합"), "5:4-5 총합");

    const std::string constructor =
        "클래스 상자 {\n"
        "    생성자() {\n"
        "        합 = 7\n"
        "        출력(합)\n"
        "    }\n"
        "}\n"
        "함수 하나() {\n"
        "    합 = 1\n"
        "    반환 합\n"
        "}\n"
        "출력(하나())\n";
    EXPECT_EQ(renameIn(constructor, 2, 8, "총합"), "2:8-9 총합, 3:11-12 총합");
    EXPECT_EQ(renameIn(constructor, 7, 4, "총합"), "7:4-5 총합, 8:7-8 총합");

    EXPECT_EQ(renameIn("함수 준비() {\n    상태 = 5\n}\n준비()\n", 1, 4, "단계"), "1:4-6 단계");
    EXPECT_EQ(renameIn("상태 = 1\n함수 준비() {\n    정수 상태 = 5\n}\n출력(상태)\n", 0, 0, "단계"),
              "0:0-2 단계, 4:3-5 단계");
    EXPECT_EQ(renameIn("함수 준비(상태) {\n    상태 = 상태 + 5\n    반환 상태\n}\n상태 = 1\n출력(준비(상태))\n", 4, 0, "단계"),
              "4:0-2 단계, 5:6-8 단계");
}

// 메서드 안에서 "자신." 없이 읽는 이름은 필드가 아니라 바깥 변수다
TEST_F(RenameSafetyTest, RefusesNameThatAMethodReadsPastItsField)
{
    const std::string text =
        "수 = 1\n"
        "클래스 상자 {\n"
        "    공개 정수 수\n"
        "    공개 함수 보기() {\n"
        "        반환 수\n"
        "    }\n"
        "}\n";
    EXPECT_EQ(renameIn(text, 0, 0, "개수"), refused("어느 정의의 것인지 알 수 없는 곳이 있습니다 ('수', 5줄)"));
}

// 이름이 같은 두 메서드는 심볼 표에서 범위가 하나로 합쳐진다. 그 안의 이름은 누구의 것인지 알 수 없다
TEST_F(RenameSafetyTest, RefusesNameInScopeSharedByTwoFunctions)
{
    const std::string text =
        "값 = 1\n"
        "클래스 가방 {\n"
        "    공개 함수 계산(값) {\n"
        "        반환 값\n"
        "    }\n"
        "}\n"
        "클래스 상자 {\n"
        "    공개 함수 계산() {\n"
        "        반환 값\n"
        "    }\n"
        "}\n";
    EXPECT_EQ(renameIn(text, 0, 0, "총값"), refused("어느 정의의 것인지 알 수 없는 곳이 있습니다 ('값', 9줄)"));
    EXPECT_EQ(renameIn(text, 2, 13, "무게"), refused("어느 정의의 것인지 알 수 없는 곳이 있습니다 ('값', 9줄)"));

    const std::string redefined =
        "값 = 1\n"
        "함수 계산(값) {\n"
        "    반환 값\n"
        "}\n"
        "함수 계산() {\n"
        "    값 = 3\n"
        "    반환 값\n"
        "}\n"
        "출력(계산(), 값)\n";
    EXPECT_EQ(renameIn(redefined, 0, 0, "총값"), refused("어느 정의의 것인지 알 수 없는 곳이 있습니다 ('값', 6줄)"));
}

// 반복문이나 만약의 블록에서 정의한 이름은 블록이 끝나면 바깥 변수를 가리킬 수 있다. 심볼 표는 함수 안의
// 블록을 구분하지 않는다
TEST_F(RenameSafetyTest, RefusesNameReadAfterTheBlockThatDefinesIt)
{
    const std::string loop =
        "행 = 5\n"
        "함수 세기() {\n"
        "    시도 {\n"
        "        행가 1부터 2까지 반복한다 {\n"
        "            출력(행)\n"
        "        }\n"
        "        출력(행)\n"
        "    } 오류 (e) {\n"
        "        출력(\"잡음\")\n"
        "    }\n"
        "}\n"
        "세기()\n";
    EXPECT_EQ(renameIn(loop, 0, 0, "끝값"), refused("어느 정의의 것인지 알 수 없는 곳이 있습니다 ('행', 7줄)"));
    EXPECT_EQ(renameIn(loop, 3, 8, "순서"), refused("어느 정의의 것인지 알 수 없는 곳이 있습니다 ('행', 7줄)"));

    const std::string branch =
        "값 = 1\n"
        "함수 고르기() {\n"
        "    만약 (거짓) {\n"
        "        정수 값 = 2\n"
        "    }\n"
        "    반환 값\n"
        "}\n"
        "출력(고르기())\n";
    EXPECT_EQ(renameIn(branch, 0, 0, "기본값"), refused("어느 정의의 것인지 알 수 없는 곳이 있습니다 ('값', 6줄)"));
    EXPECT_EQ(renameIn(branch, 3, 11, "새값"), refused("어느 정의의 것인지 알 수 없는 곳이 있습니다 ('값', 6줄)"));

    const std::string each =
        "수 = 5\n"
        "함수 세기() {\n"
        "    시도 {\n"
        "        [1, 2] 각각에 대해 수로 {\n"
        "            출력(수)\n"
        "        }\n"
        "        출력(수)\n"
        "    } 오류 (e) {\n"
        "        출력(\"잡음\")\n"
        "    }\n"
        "}\n"
        "세기()\n";
    EXPECT_EQ(renameIn(each, 0, 0, "개수"), refused("어느 정의의 것인지 알 수 없는 곳이 있습니다 ('수', 7줄)"));

    const std::string eachHeader =
        "수 = 5\n"
        "함수 세기() {\n"
        "    시도 {\n"
        "        [수, 2] 각각에 대해 수로 {\n"
        "            출력(수)\n"
        "        }\n"
        "    } 오류 (e) {\n"
        "        출력(\"잡음\")\n"
        "    }\n"
        "}\n"
        "세기()\n";
    EXPECT_EQ(renameIn(eachHeader, 0, 0, "개수"), refused("어느 정의의 것인지 알 수 없는 곳이 있습니다 ('수', 4줄)"));

    // 밖에 같은 이름이 없으면 블록 뒤에서 읽어도 같은 변수다
    EXPECT_EQ(renameIn("함수 고르기() {\n    만약 (참) {\n        정수 값 = 2\n    }\n    반환 값\n}\n", 2, 11, "새값"),
              "2:11-12 새값, 4:7-8 새값");
}

// 새 이름이 뒤의 조사와 붙어 예약어가 되면 문서의 뜻이 달라진다: 또 + 는 = 또는
TEST_F(RenameSafetyTest, RefusesWhenNewNameJoinsWithTheParticle)
{
    const std::string text =
        "함수 곱셈(앞, 뒤) {\n"
        "    반환 앞 * 뒤\n"
        "}\n"
        "수 = 3\n"
        "출력(수는 곱셈(2))\n";
    EXPECT_EQ(renameIn(text, 3, 0, "또"), refused("바꾼 문서가 다르게 읽힙니다 ('또')"));
    EXPECT_EQ(renameIn(text, 3, 0, "개수"), "3:0-1 개수, 4:3-4 개수");
}

// 심볼 표의 위치가 문서와 어긋나면 고친 자리가 달라진다. 줄 끝의 '까지' 뒤로는 줄 번호가 밀린다
TEST_F(RenameSafetyTest, RefusesWhenRecordedPositionsDoNotMatchTheText)
{
    const std::string text =
        "끝 = 3\n"
        "합 = 1\n"
        "i가 1부터 끝까지\n"
        "반복한다 {\n"
        "    합 = 합 + i\n"
        "}\n"
        "출력(합)\n";
    EXPECT_EQ(renameIn(text, 1, 0, "총합"), refused("바꾼 문서가 다르게 읽힙니다 ('총합')"));
    EXPECT_EQ(renameIn(text, 0, 0, "마감"), "0:0-1 마감, 2:7-8 마감");
}

// ============================================================================
// 바꾸는 경우
// ============================================================================

TEST_F(RenameSafetyTest, RenamesOnlyTheChosenScope)
{
    const std::string text =
        "함수 두배(값) {\n"
        "    정수 임시 = 값 * 2\n"
        "    반환 임시\n"
        "}\n"
        "임시 = 5\n"
        "출력(두배(임시))\n";
    EXPECT_EQ(renameIn(text, 4, 0, "입력값"), "4:0-2 입력값, 5:6-8 입력값");
    EXPECT_EQ(renameIn(text, 2, 7, "곱"), "1:7-9 곱, 2:7-9 곱");
    EXPECT_EQ(renameIn(text, 0, 6, "수"), "0:6-7 수, 1:12-13 수");
    EXPECT_EQ(renameIn(text, 5, 3, "갑절"), "0:3-5 갑절, 5:3-5 갑절");
}

TEST_F(RenameSafetyTest, RenamesNamesWithParticlesAndAfterWideCharacters)
{
    EXPECT_EQ(renameIn("행가 1부터 3까지 반복한다 {\n    출력(\"😀\" + 행)\n}\n", 0, 0, "번호"), "0:0-1 번호, 1:14-15 번호");
}

TEST_F(RenameSafetyTest, BuiltinAndKeywordHaveNothingToRename)
{
    EXPECT_EQ(renameIn("출력(1)\n", 0, 0, "쓰기"), "null");
    EXPECT_EQ(renameIn("정수 합 = 1\n", 0, 0, "실수값"), "null");
}

// ============================================================================
// planRename: 심볼 표가 문서와 맞지 않을 때
// ============================================================================

/**
 * @brief 심볼 표를 일부러 틀리게 고쳐 planRename 을 직접 부른다
 */
class RenamePlannerTest : public ::testing::Test
{
protected:
    const std::string uri = "file:///p.ksj";

    /// 문서를 읽어 만든 심볼 표
    SymbolTable tableOf(const std::string& text)
    {
        kingsejong::lexer::Lexer lexer(text);
        kingsejong::parser::Parser parser(lexer);
        auto program = parser.parseProgram();
        SymbolTable table;
        SymbolCollector collector(table);
        collector.collect(program.get(), uri, text);
        return table;
    }

    /// table 의 심볼 하나를 고친 표
    template <typename Edit>
    SymbolTable edited(const SymbolTable& table, const std::string& name, Edit edit)
    {
        SymbolTable result;
        for (Symbol symbol : table.getAllSymbols())
        {
            if (symbol.name == name)
            {
                edit(symbol);
            }
            result.addSymbol(symbol);
        }
        return result;
    }

    RenamePlan plan(const std::string& text, const SymbolTable& table, const std::string& name,
                    const std::string& newName)
    {
        return planRename(text, uri, table, *table.findSymbol(name), newName);
    }
};

TEST_F(RenamePlannerTest, ReturnsEachPlaceOnceInDocumentOrder)
{
    const std::string text = "합 = 1\n합 = 합 + 1\n출력(합)\n";
    const RenamePlan result = plan(text, tableOf(text), "합", "총합");
    EXPECT_EQ(result.problem, "");
    const std::vector<Location> expected = {{1, 1, uri}, {2, 1, uri}, {2, 5, uri}, {3, 4, uri}};
    EXPECT_EQ(result.edits, expected);

    // 표에 같은 참조가 두 번 적혀 있어도 한 번만 고친다
    const SymbolTable twice = edited(tableOf(text), "합", [](Symbol& symbol) {
        symbol.references.push_back(symbol.references.front());
    });
    EXPECT_EQ(plan(text, twice, "합", "총합").edits, expected);
}

TEST_F(RenamePlannerTest, RefusesWhenTheTableMissesAUse)
{
    const std::string text = "합 = 1\n출력(합)\n출력(합 + 1)\n";
    const SymbolTable missing = edited(tableOf(text), "합", [](Symbol& symbol) { symbol.references.pop_back(); });
    const RenamePlan result = plan(text, missing, "합", "총합");
    EXPECT_EQ(result.problem, "어느 정의의 것인지 알 수 없는 곳이 있습니다 ('합', 3줄)");
    EXPECT_TRUE(result.edits.empty());
}

TEST_F(RenamePlannerTest, RefusesWhenTheTablePointsAtSomethingElse)
{
    const std::string text = "합 = 1\n출력(합)\n";
    const SymbolTable extra = edited(tableOf(text), "합", [this](Symbol& symbol) {
        symbol.references.push_back(Location(2, 1, uri));  // '출력' 의 자리
    });
    EXPECT_EQ(plan(text, extra, "합", "총합").problem, "어느 정의의 것인지 알 수 없는 곳이 있습니다 ('합', 2줄)");

    // 다른 문서의 위치가 섞여도 고치지 않는다
    const SymbolTable foreign = edited(tableOf(text), "합", [](Symbol& symbol) {
        symbol.references.push_back(Location(2, 4, "file:///other.ksj"));
    });
    EXPECT_EQ(plan(text, foreign, "합", "총합").problem, "어느 정의의 것인지 알 수 없는 곳이 있습니다 ('합', 2줄)");
}

TEST_F(RenamePlannerTest, RefusesWhenTheRenamedDocumentReadsDifferently)
{
    const std::string text =
        "함수 곱셈(앞, 뒤) {\n"
        "    반환 앞 * 뒤\n"
        "}\n"
        "수 = 3\n"
        "출력(수는 곱셈(2))\n";
    const SymbolTable table = tableOf(text);
    const RenamePlan result = plan(text, table, "수", "또");
    EXPECT_EQ(result.problem, "바꾼 문서가 다르게 읽힙니다 ('또')");
    EXPECT_TRUE(result.edits.empty());
    EXPECT_EQ(plan(text, table, "수", "개수").problem, "");
}

// 쓰는 곳 하나가 다른 심볼의 것으로 잘못 적힌 표. 고친 문서는 토큰이 맞지만 그 이름의 정의가 없어진다
TEST_F(RenamePlannerTest, RefusesWhenAUseLosesItsDefinition)
{
    const std::string text = "합 = 1\n출력(합)\n";
    SymbolTable table = edited(tableOf(text), "합", [](Symbol& symbol) { symbol.references.clear(); });
    Symbol other = *table.findSymbol("합");
    other.scope = "다른 범위";
    other.definitionLocation = Location(2, 4, uri);
    Symbol target = *table.findSymbol("합");
    table.addSymbol(other);
    const RenamePlan result = planRename(text, uri, table, target, "총합");
    EXPECT_EQ(result.problem, "바꾼 문서가 다르게 읽힙니다 ('총합')");
    EXPECT_TRUE(result.edits.empty());
}

// 고친 자리가 모두 주석 안이면 오류는 생기지 않지만 이름도 바뀌지 않는다. 토큰을 견주어야 알 수 있다
TEST_F(RenamePlannerTest, RefusesWhenTheEditsLandInComments)
{
    const std::string text =
        "끝 = 3\n"
        "i가 1부터 끝까지\n"  // 줄 끝의 '까지' 뒤로 기록된 줄 번호가 하나씩 밀린다
        "반복한다 {\n"
        "    합 = i\n"
        "# 한 번에 하나씩 대입한다\n"
        "    출력(합)\n"
        "# 대입한 값을 출력한다\n"
        "}\n";
    const RenamePlan result = plan(text, tableOf(text), "합", "총합");
    EXPECT_EQ(result.problem, "바꾼 문서가 다르게 읽힙니다 ('총합')");
    EXPECT_TRUE(result.edits.empty());
}

TEST_F(RenamePlannerTest, ReportsSyntaxErrors)
{
    EXPECT_EQ(syntaxProblem("합 = 1\n출력(합)\n"), "");
    EXPECT_EQ(syntaxProblem(""), "");
    EXPECT_EQ(syntaxProblem("합 = \n"), "문서에 구문 오류가 있습니다");
    const std::string text = "합 = 1\n출력(합)\n";
    const SymbolTable table = tableOf(text);
    EXPECT_EQ(plan(text + "출력(\n", table, "합", "총합").problem, "문서에 구문 오류가 있습니다");
}
