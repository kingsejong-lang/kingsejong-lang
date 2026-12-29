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
#include <nlohmann/json.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#ifndef _WIN32
#include <sys/stat.h>
#endif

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

    /// 문서 하나를 열어 정의로 이동해 본다: "1:10-12" | "null"
    std::string definitionIn(const std::string& text, int line, int character)
    {
        const std::string uri = "file:///x" + std::to_string(nextId) + ".ksj";
        open(uri, text);
        const json answer = ask("definition", uri, line, character)["result"];
        close(uri);
        return answer.is_null() ? "null" : show(answer["range"]);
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

// 정의가 다른 문서에만 있는 이름은 이 문서에서 바꿀 수 없다
TEST_F(RenameSafetyTest, SymbolOfAnotherDocumentIsNotFoundByName)
{
    open("file:///a.ksj", "출력(가격)\n");
    open("file:///b.ksj", "정수 가격 = 5\n출력(가격)\n");

    EXPECT_EQ(rename("file:///a.ksj", 0, 3, "값"), refused("이 문서에서 정의를 찾을 수 없습니다 ('가격')"));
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
// 이름만으로 찾는 정의: 심볼 표에 위치가 없는 멤버와 문자열 보간
// ============================================================================

TEST_F(RenameSafetyTest, DefinitionOfAMemberIsFoundByName)
{
    const std::string account =
        "클래스 계좌 {\n"
        "    공개 정수 잔액\n"
        "    생성자(잔액) { 자신.잔액 = 잔액 }\n"
        "    공개 함수 조회() { 반환 자신.잔액 }\n"
        "}\n";
    // 생성자의 매개변수도 이름이 같지만 멤버가 아니다
    EXPECT_EQ(definitionIn(account, 2, 17), "1:10-12");
    EXPECT_EQ(definitionIn(account, 3, 23), "1:10-12");
    EXPECT_EQ(definitionIn(account, 2, 22), "2:8-10");
    EXPECT_EQ(definitionIn(account + "출력(계좌(5).조회())\n", 5, 9), "3:10-12");
    // 멤버가 아닌 이름으로는 가지 않는다
    EXPECT_EQ(definitionIn(account + "합계 = 1\n출력(계좌(5).합계)\n", 6, 9), "null");
    EXPECT_EQ(definitionIn(account + "출력(계좌(5).잔액들)\n", 5, 9), "null");
    // 어느 클래스의 것인지 알 수 없다
    EXPECT_EQ(definitionIn(account + "클래스 지갑 {\n    공개 정수 잔액\n}\n출력(지갑().잔액)\n", 8, 8), "null");
}

TEST_F(RenameSafetyTest, DefinitionOfAnInterpolatedNameIsFoundByName)
{
    EXPECT_EQ(definitionIn("\n수량 = 3\n출력(\"수량: ${수량}\")\n", 2, 10), "1:0-2");
    EXPECT_EQ(definitionIn("\n수량 = 3\n출력('\\' ${1 + 수량}')\n", 2, 13), "1:0-2");
    EXPECT_EQ(definitionIn("\n수량 = 3\n출력(\"가\n${1} ${수량}\")\n", 3, 7), "1:0-2");
    EXPECT_EQ(definitionIn("\n수량 = 3 # \" 하나\n/* ' */ 출력(\"${수량}\") // 끝\n", 2, 14), "1:0-2");
    EXPECT_EQ(definitionIn("\n수량 = 3 // \" 하나\n출력(\"${수량}\")\n", 2, 6), "1:0-2");
    // 보간 안의 멤버는 멤버다
    const std::string box = "클래스 상자 {\n    공개 정수 수\n    함수 보기(수) { 반환 \"${자신.수} ${수}\" }\n}\n";
    EXPECT_EQ(definitionIn(box, 2, 24), "1:10-11");
    EXPECT_EQ(definitionIn(box, 2, 29), "2:10-11");
    // 어느 함수의 것인지 알 수 없다
    EXPECT_EQ(definitionIn("함수 f(값) { 반환 1 }\n값 = 2\n출력(\"${값}\")\n", 2, 6), "null");
}

TEST_F(RenameSafetyTest, DefinitionIsNotFoundByNameElsewhere)
{
    // 내장 함수 '문자열' 은 이름이 같은 매개변수가 아니다
    EXPECT_EQ(definitionIn("f = 함수(문자열) { 반환 1 }\n출력(문자열(2))\n", 1, 3), "null");
    // 문자열과 주석 안의 낱말
    EXPECT_EQ(definitionIn("\n수량 = 3\n출력(\"수량\", \"${1} 수량\", \"$ {수량}\")\n", 2, 4), "null");
    EXPECT_EQ(definitionIn("\n수량 = 3\n출력(\"수량\", \"${1} 수량\", \"$ {수량}\")\n", 2, 15), "null");
    EXPECT_EQ(definitionIn("\n수량 = 3\n출력(\"수량\", \"${1} 수량\", \"$ {수량}\")\n", 2, 24), "null");
    EXPECT_EQ(definitionIn("\n수량 = 3\n출력(\"${1} 수량 }\")\n", 2, 9), "null");
    EXPECT_EQ(definitionIn("\n수량 = 3 # ${\n출력(\"수량 }\")\n", 2, 4), "null");
    EXPECT_EQ(definitionIn("\n수량 = 3\n출력(\"${수량\", \"}\")\n", 2, 6), "null");
    EXPECT_EQ(definitionIn("\n수량 = 3 # 수량 ${수량}\n", 1, 16), "null");
    EXPECT_EQ(definitionIn("\n수량 = 3 // ${수량}\n", 1, 13), "null");
    EXPECT_EQ(definitionIn("\n수량 = 3 /* \"\n${수량} */\n", 2, 2), "null");
    const std::string field = "클래스 계좌 {\n    공개 정수 잔액\n}\n";
    EXPECT_EQ(definitionIn(field + "출력(\"계좌.잔액\")\n", 3, 7), "null");
    EXPECT_EQ(definitionIn(field + "# 계좌.잔액\n", 3, 5), "null");
}

// ============================================================================
// 이름이 갈라지는 네 범위
// ============================================================================

// 매개변수는 그 함수의 것이다. 함수의 이름과 바깥의 같은 이름은 다른 변수다
TEST_F(RenameSafetyTest, ParameterBelongsToItsFunction)
{
    const std::string named =
        "함수 준비(상태) {\n"
        "    상태 = 상태 + 5\n"
        "    반환 상태\n"
        "}\n"
        "상태 = 1\n"
        "출력(준비(상태))\n";
    EXPECT_EQ(renameIn(named, 4, 0, "단계"), "4:0-2 단계, 5:6-8 단계");
    EXPECT_EQ(renameIn(named, 1, 9, "단계"), "0:6-8 단계, 1:4-6 단계, 1:9-11 단계, 2:7-9 단계");

    const std::string sameAsFunction = "함수 f(f) { 반환 f + 1 }\n출력(f(1))\n";
    EXPECT_EQ(renameIn(sameAsFunction, 0, 3, "g"), "0:3-4 g, 1:3-4 g");
    EXPECT_EQ(renameIn(sameAsFunction, 0, 5, "g"), "0:5-6 g, 0:13-14 g");

    // 타입을 적은 매개변수, 메서드, 생성자, 비동기 함수, 이름 없는 함수
    const std::string typed = "수 = 1\n함수 f(정수 수, 폭) { 반환 수 }\n출력(f(수, 2))\n";
    EXPECT_EQ(renameIn(typed, 0, 0, "개수"), "0:0-1 개수, 2:5-6 개수");
    const std::string members =
        "수 = 1\n"
        "클래스 점 {\n"
        "    생성자(수) { 자신.값 = 수 }\n"
        "    공개 함수 보기(수) { 반환 수 }\n"
        "}\n"
        "출력(수)\n";
    EXPECT_EQ(renameIn(members, 0, 0, "개수"), "0:0-1 개수, 5:3-4 개수");
    EXPECT_EQ(renameIn(members, 2, 8, "개수"), "2:8-9 개수, 2:20-21 개수");
    EXPECT_EQ(renameIn(members, 3, 21, "개수"), "3:13-14 개수, 3:21-22 개수");
    const std::string literals = "수 = 1\n비동기 함수 f(수) { 반환 수 }\ng = 함수(수) { 반환 수 }\n출력(수)\n";
    EXPECT_EQ(renameIn(literals, 0, 0, "개수"), "0:0-1 개수, 3:3-4 개수");
}

// 범위 반복문과 요소 반복문의 변수는 본문의 것이다. 머리의 나머지 식은 바깥 변수를 읽는다
TEST_F(RenameSafetyTest, LoopVariableBelongsToItsBody)
{
    const std::string range = "i = 3\ni가 1부터 i까지 {\n    출력(i)\n    i = i + 10\n}\n출력(i)\n";
    EXPECT_EQ(renameIn(range, 0, 0, "끝값"), "0:0-1 끝값, 1:7-8 끝값, 5:3-4 끝값");
    EXPECT_EQ(renameIn(range, 1, 0, "순서"), "1:0-1 순서, 2:7-8 순서, 3:4-5 순서, 3:8-9 순서");

    const std::string each =
        "수 = [1, 2]\n"
        "수 각각에 대해 수로 반복한다 {\n"
        "    출력(수)\n"
        "}\n"
        "출력(수)\n";
    EXPECT_EQ(renameIn(each, 0, 0, "목록"), "0:0-1 목록, 1:0-1 목록, 4:3-4 목록");
    EXPECT_EQ(renameIn(each, 1, 9, "하나"), "1:9-10 하나, 2:7-8 하나");
    EXPECT_EQ(renameIn("수 = 1\n[수] 각각에 대해 수 로 {\n    출력(수)\n}\n", 2, 7, "하나"), "1:11-12 하나, 2:7-8 하나");

    // 시작 값이나 끝 값이 식이어도 반복문이다
    const std::string expressions = "i = 3\ni가 길이([1]) - 1부터 [1, 2]의 길이()까지 반복 하라 {\n    출력(i)\n}\n출력(i)\n";
    EXPECT_EQ(renameIn(expressions, 0, 0, "끝값"), "0:0-1 끝값, 4:3-4 끝값");
}

// 문장의 첫머리가 아니거나 모양이 다르면 반복 변수가 아니다
TEST_F(RenameSafetyTest, RangeOutsideAStatementStartIsNotALoop)
{
    EXPECT_EQ(renameIn("x = 3\n만약 x가 1부터 5까지 {\n    출력(x)\n}\n", 0, 0, "값"),
              "0:0-1 값, 1:3-4 값, 2:7-8 값");
    // "배열" 이 식을 끝낸 것인지 선언의 타입인지 앞 토큰만으로는 알 수 없다. 그래도 반복 변수는 정의다
    EXPECT_EQ(renameIn("함수 f(배열) {\n    x = 배열\n    i가 1부터 2까지 { 출력(i) }\n}\n", 2, 4, "값"),
              "2:4-5 값, 2:20-21 값");
}

// 시작 값에 조사가 있으면 파서가 반복문으로 묶지 않아, 앞의 이름은 바깥 변수를 읽는다
TEST_F(RenameSafetyTest, HeaderWithAParticleInItsStartIsNotCertain)
{
    EXPECT_EQ(renameIn("i = 3\nx = [1]\ni가 x의 길이()부터 2까지 {\n    출력(i)\n}\n", 0, 0, "값"),
              "0:0-1 값, 2:0-1 값, 3:7-8 값");
}

// 머리가 다음 줄로 이어지면 파서가 반복문이 아니라 앞의 이름을 부르는 문장으로 읽을 수 있다
TEST_F(RenameSafetyTest, HeaderOverTwoLinesIsNotCertain)
{
    for (const std::string start : {"- 1", "(1)", "[1][0]"})
    {
        const std::string text = "함수 g(v) { 반환 v }\n함수 f(x) {\n    x가 g\n    " + start +
                                 "부터 2까지 { 출력(x) }\n    반환 x\n}\n출력(f(7))\n";
        const std::string inBody = std::to_string(4 + start.size() + 12);
        const std::string expected = "1:5-6 수, 2:4-5 수, 3:" + inBody + "-" +
                                     std::to_string(4 + start.size() + 13) + " 수, 4:7-8 수";
        EXPECT_EQ(renameIn(text, 1, 5, "수"), expected);
        EXPECT_EQ(renameIn(text, 2, 4, "수"), expected);
    }
    // 정말 반복문이어도 함께 바꾸면 안전하고, 반복 변수는 정의다
    EXPECT_EQ(renameIn("x = 5\nx가 1부터\n2까지 {\n    출력(x)\n}\n출력(x)\n", 0, 0, "수"),
              "0:0-1 수, 1:0-1 수, 3:7-8 수, 5:3-4 수");
    EXPECT_EQ(renameIn("x가 1부터\n2까지 {\n    출력(x)\n}\n", 0, 0, "수"), "0:0-1 수, 2:7-8 수");
    // 본문이 다음 줄에서 시작하는 것은 상관없다
    EXPECT_EQ(renameIn("x = 5\nx가 1부터 2까지\n{\n    출력(x)\n}\n출력(x)\n", 0, 0, "수"), "0:0-1 수, 5:3-4 수");
}

// 요소 반복문의 변수는 받침에 맞는 조사만 뗀다: "가으로" 는 가 + 으로 가 아니라 가으 + 로 다
TEST_F(RenameSafetyTest, LoopVariableKeepsAParticleThatDoesNotFit)
{
    EXPECT_EQ(renameIn("[1] 각각에 대해 가으로 {\n    출력(가으)\n}\n", 1, 7, "값"),
              refused("바꾼 문서가 다르게 읽힙니다 ('값')"));
    EXPECT_EQ(renameIn("[1] 각각에 대해 가으로 {\n    출력(가으)\n}\n", 1, 7, "나으"), "0:11-13 나으, 1:7-9 나으");
}

// 조사를 떼면 예약어인 반복 변수("정수로")는 본문에서도 예약어로 읽힌다
TEST_F(RenameSafetyTest, LoopVariableNamedLikeAKeywordIsAKeyword)
{
    EXPECT_EQ(renameIn("[1] 각각에 대해 정수로 {\n    출력(정수)\n}\n", 0, 11, "값"),
              refused("예약어는 바꿀 수 없습니다 ('정수')"));
}

// 범위가 겹치면 가장 안쪽의 것이다
TEST_F(RenameSafetyTest, InnermostRangeOwnsTheName)
{
    const std::string text =
        "함수 f(수) {\n"
        "    수가 1부터 수까지 {\n"
        "        출력(수)\n"
        "        시도 { 던지다 \"x\" } 오류 (수) { 출력(수) }\n"
        "    }\n"
        "    반환 수\n"
        "}\n";
    EXPECT_EQ(renameIn(text, 0, 5, "값"), "0:5-6 값, 1:11-12 값, 5:7-8 값");
    EXPECT_EQ(renameIn(text, 2, 11, "값"), "1:4-5 값, 2:11-12 값");
    EXPECT_EQ(renameIn(text, 3, 35, "값"), "3:27-28 값, 3:35-36 값");
}

// 오류 변수는 자기 절의 것이다. 마지막 블록은 바깥이다
TEST_F(RenameSafetyTest, ErrorVariableBelongsToItsClause)
{
    const std::string text =
        "e = 5\n"
        "시도 { 던지다 \"x\" } 오류 (e) {\n"
        "    출력(e)\n"
        "    e = 1\n"
        "} 마지막 { 출력(e) }\n";
    EXPECT_EQ(renameIn(text, 0, 0, "값"), "0:0-1 값, 4:11-12 값");
    EXPECT_EQ(renameIn(text, 1, 19, "문제"), "1:19-20 문제, 2:7-8 문제, 3:4-5 문제");

    // 이름이 '오류' 인 메서드를 부른 것은 오류 절이 아니다
    EXPECT_EQ(renameIn("e = 4\n만약 p.오류(e) {\n    출력(e)\n}\np = 1\n", 0, 0, "값"),
              "0:0-1 값, 1:8-9 값, 2:7-8 값");
}

// 함수 본문에서 처음 나오는 자리가 타입 선언이면 그 함수의 것이다
TEST_F(RenameSafetyTest, TypedDeclarationBelongsToItsFunction)
{
    const std::string text =
        "합 = 1\n"
        "함수 하나(값) {\n"
        "    출력(값)\n"
        "    정수 합 = 값 +\n"
        "        2\n"
        "    함수 안() { 합 = 합 + 1 }\n"
        "    안()\n"
        "    반환 합\n"
        "}\n"
        "출력(하나(합), 합)\n";
    EXPECT_EQ(renameIn(text, 0, 0, "총합"), "0:0-1 총합, 9:6-7 총합, 9:10-11 총합");
    EXPECT_EQ(renameIn(text, 7, 7, "총합"), "3:7-8 총합, 5:13-14 총합, 5:17-18 총합, 7:7-8 총합");
    // 초깃값이 없는 선언
    EXPECT_EQ(renameIn("합 = 1\n함수 하나() {\n    정수 합\n    합 = 2\n    반환 합\n}\n출력(하나(), 합)\n", 0, 0, "총합"),
              "0:0-1 총합, 6:9-10 총합");
}

// 만약이나 반복문 안의 선언은 실행되지 않을 수 있다
TEST_F(RenameSafetyTest, TypedDeclarationInABranchIsNotCertain)
{
    const std::string text = "합 = 10\n함수 f(c) {\n    만약 (c) { 정수 합 = 3 }\n    반환 합\n}\n출력(f(참), 합)\n";
    const std::string all = "0:0-1 총합, 2:16-17 총합, 3:7-8 총합, 5:9-10 총합";
    EXPECT_EQ(renameIn(text, 0, 0, "총합"), all);
    EXPECT_EQ(renameIn(text, 2, 16, "총합"), all);
}

// 선언보다 먼저 읽거나 쓰면 그 자리는 바깥 변수다
TEST_F(RenameSafetyTest, NameUsedBeforeItsDeclarationIsNotCertain)
{
    const std::string later =
        "정수 합 = 10\n"
        "함수 바깥() {\n"
        "    함수 안() { 반환 합 }\n"
        "    정수 합 = 3\n"
        "    반환 안()\n"
        "}\n"
        "출력(바깥())\n";
    EXPECT_EQ(renameIn(later, 0, 3, "총합"), "0:3-4 총합, 2:16-17 총합, 3:7-8 총합");
}

// 타입 없는 대입은 바깥 환경에 같은 이름이 있으면 거기에 쓴다. 바깥 변수가 함수보다 뒤에 있어도 그렇다
TEST_F(RenameSafetyTest, UntypedAssignmentMayWriteOutside)
{
    const std::string text =
        "함수 두배(값) {\n"
        "    임시 = 값 * 2\n"
        "    반환 임시\n"
        "}\n"
        "임시 = 5\n"
        "출력(두배(임시), 임시)\n";
    const std::string all = "1:4-6 입력값, 2:7-9 입력값, 4:0-2 입력값, 5:6-8 입력값, 5:11-13 입력값";
    EXPECT_EQ(renameIn(text, 1, 4, "입력값"), all);
    EXPECT_EQ(renameIn(text, 4, 0, "입력값"), all);

    const std::string nested =
        "상태 = 1\n"
        "함수 준비() {\n"
        "    함수 상태() {\n"
        "        반환 2\n"
        "    }\n"
        "}\n"
        "준비()\n"
        "출력(상태())\n";
    EXPECT_EQ(renameIn(nested, 0, 0, "단계"), "0:0-2 단계, 2:7-9 단계, 7:3-5 단계");
}

// "x = 정수" 다음 줄의 "합 = 3" 은 선언이 아니다
TEST_F(RenameSafetyTest, TypeWordThatEndsAnExpressionDoesNotDeclare)
{
    const std::string text = "합 = 10\n함수 f() {\n    x = 정수\n    합 = 3\n    반환 합\n}\n출력(f(), 합)\n";
    EXPECT_EQ(renameIn(text, 0, 0, "총합"), "0:0-1 총합, 3:4-5 총합, 4:7-8 총합, 6:8-9 총합");
    // "문자" 는 선언에 쓰는 타입이 아니라 이름으로 읽힌다
    EXPECT_EQ(renameIn("합 = 10\n문자 = 1\n함수 f() {\n    문자\n    합 = 3\n}\n출력(합)\n", 0, 0, "총합"),
              "0:0-1 총합, 4:4-5 총합, 6:3-4 총합");
}

// 초깃값이 읽는 같은 이름은 바깥 변수다. 초깃값은 다음 줄로 이어질 수 있다
TEST_F(RenameSafetyTest, InitializerMayReadTheOuterVariable)
{
    EXPECT_EQ(renameIn("합 = 10\n함수 f() {\n    정수 합 = 합 + 1\n    반환 합\n}\n출력(f(), 합)\n", 0, 0, "총합"),
              "0:0-1 총합, 2:7-8 총합, 2:11-12 총합, 3:7-8 총합, 5:8-9 총합");
    EXPECT_EQ(renameIn("합 = 10\n함수 f() {\n    정수 합 =\n        길이([1,\n        합])\n    반환 합\n}\n출력(f(), 합)\n", 0, 0,
                       "총합"),
              "0:0-1 총합, 2:7-8 총합, 4:8-9 총합, 5:7-8 총합, 7:8-9 총합");
    // 초깃값이 끝난 다음 문장에서 쓰는 것은 상관없다
    EXPECT_EQ(renameIn("합 = 10\n함수 f() {\n    정수 합 = 1\n    합 = 합 + 1\n    반환 합\n}\n출력(f(), 합)\n", 0, 0, "총합"),
              "0:0-1 총합, 6:8-9 총합");
}

// ============================================================================
// 묶음
// ============================================================================

// 사전의 키와 필드는 "사람의 이름", "자신.이름" 으로 읽어도 변수가 아니다
TEST_F(RenameSafetyTest, MemberNamesAreNotVariables)
{
    const std::string key = "이름 = \"철수\"\n사람 = {\"이름\": 이름}\n출력(사람의 이름)\n";
    EXPECT_EQ(renameIn(key, 0, 0, "성명"), "0:0-2 성명, 1:12-14 성명");
    EXPECT_EQ(renameIn(key, 2, 7, "성명"), refused("클래스 멤버는 쓰인 곳을 모두 찾을 수 없습니다 ('이름')"));

    const std::string field =
        "수 = 1\n"
        "클래스 상자 {\n"
        "    공개 정수 수\n"
        "    생성자() { 자신.수 = 3 }\n"
        "    공개 함수 보기() {\n"
        "        반환 수\n"
        "    }\n"
        "}\n"
        "출력(상자().보기())\n";
    EXPECT_EQ(renameIn(field, 0, 0, "개수"), "0:0-1 개수, 5:11-12 개수");

    const std::string method = "보기 = 1\n클래스 상자 {\n    함수 보기() { 반환 2 }\n}\n출력(상자().보기(), 보기)\n";
    EXPECT_EQ(renameIn(method, 0, 0, "값"), "0:0-2 값, 4:14-16 값");
}

// "사람의 크기()" 는 함수 크기를 부른다
TEST_F(RenameSafetyTest, FunctionCalledAfterPossessiveIsAVariable)
{
    EXPECT_EQ(renameIn("함수 크기(x) { 반환 77 }\n출력([1]의 크기())\n", 0, 3, "부피"), "0:3-5 부피, 1:8-10 부피");
}

TEST_F(RenameSafetyTest, ParenthesisOnTheNextLineDoesNotCallTheKey)
{
    const std::string text = "이름 = 5\n함수 만들기() { 반환 {\"이름\": 7} }\n값 = 만들기()의 이름\n(출력(값))\n출력(이름)\n";
    EXPECT_EQ(renameIn(text, 0, 0, "성명"), "0:0-2 성명, 4:3-5 성명");
    EXPECT_EQ(renameIn(text, 2, 11, "성명"), refused("클래스 멤버는 쓰인 곳을 모두 찾을 수 없습니다 ('이름')"));
    // 괄호를 같은 줄에서 열면 인자가 다음 줄에 있어도 호출이다
    EXPECT_EQ(renameIn("함수 크기(x, y) { 반환 x + y }\n출력(3의 크기(\n    1))\n", 0, 3, "부피"), "0:3-5 부피, 1:6-8 부피");
}

// 바깥에 같은 이름이 없으면 함수마다 다른 변수다. 안쪽 함수에서도 같다
TEST_F(RenameSafetyTest, FunctionsKeepNamesThatNobodyDefinesOutside)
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

    const std::string nested =
        "함수 밖() {\n"
        "    함수 하나() { 합 = 1 }\n"
        "    함수 둘() {\n"
        "        합 = 2\n"
        "        함수 셋() { 합 = 3 }\n"
        "        반환 합\n"
        "    }\n"
        "}\n"
        "함수 넷() { 합 = 4 }\n";
    EXPECT_EQ(renameIn(nested, 1, 14, "총합"), "1:14-15 총합");
    EXPECT_EQ(renameIn(nested, 4, 17, "총합"), "3:8-9 총합, 4:17-18 총합, 5:11-12 총합");
    EXPECT_EQ(renameIn(nested, 8, 9, "총합"), "8:9-10 총합");

    // 이름이 같은 두 안쪽 함수도 서로 다르다
    const std::string sameName =
        "함수 준비() {\n"
        "    함수 증가() { 수 = 1 }\n"
        "}\n"
        "함수 세기() {\n"
        "    수 = 0\n"
        "    함수 증가() { 수 = 수 + 1 }\n"
        "    반환 수\n"
        "}\n";
    EXPECT_EQ(renameIn(sameName, 1, 14, "개수"), "1:14-15 개수");
    EXPECT_EQ(renameIn(sameName, 4, 4, "개수"), "4:4-5 개수, 5:14-15 개수, 5:18-19 개수, 6:7-8 개수");
}

// 바깥에 하나라도 있으면 모두 같은 변수일 수 있다
TEST_F(RenameSafetyTest, NameUsedOutsideFunctionsIsOneVariable)
{
    const std::string text =
        "바꾸기 = 함수() { 합 = 7 }\n"
        "클래스 상자 {\n"
        "    생성자() { 합 = 8 }\n"
        "}\n"
        "합 = 1\n";
    const std::string all = "0:13-14 총합, 2:12-13 총합, 4:0-1 총합";
    EXPECT_EQ(renameIn(text, 0, 13, "총합"), all);
    EXPECT_EQ(renameIn(text, 2, 12, "총합"), all);
    EXPECT_EQ(renameIn(text, 4, 0, "총합"), all);
}

// 패턴의 변수는 범위로 나누지 않고 바깥의 같은 이름과 함께 바꾼다
TEST_F(RenameSafetyTest, PatternVariableIsRenamedWithTheOuterName)
{
    const std::string text =
        "함수 f(x) {\n"
        "    반환 x 에 대해 {\n"
        "        n when n > 3 -> n * 2\n"
        "        [앞, 뒤] -> 앞\n"
        "        _ -> 0\n"
        "    }\n"
        "}\n"
        "출력(f(5))\n";
    EXPECT_EQ(renameIn(text, 2, 8, "값"), "2:8-9 값, 2:15-16 값, 2:24-25 값");
    EXPECT_EQ(renameIn(text, 3, 9, "값"), "3:9-10 값, 3:18-19 값");
    EXPECT_EQ(renameIn("n = 1\n" + text, 0, 0, "값"), "0:0-1 값, 3:8-9 값, 3:15-16 값, 3:24-25 값");
}

// ============================================================================
// 바꾸지 않는 경우 (planRename 이 검사하는 순서)
// ============================================================================

TEST_F(RenameSafetyTest, RefusesDocumentWithSyntaxErrors)
{
    const std::string expected = refused("문서에 구문 오류가 있습니다");
    EXPECT_EQ(renameIn("학번 = 3\n출력(학번)\n", 0, 0, "번호"), expected);
    EXPECT_EQ(renameIn("합 = 1\n출력(합\n", 0, 0, "총합"), expected);
    // 고치던 문서에 오류가 생기면 전에 읽은 내용으로 답하지 않는다
    open("file:///a.ksj", "합 = 1\n출력(합)\n");
    change("file:///a.ksj", "\n합 = = 1\n출력(합)\n");
    EXPECT_EQ(rename("file:///a.ksj", 1, 0, "총합"), expected);
}

// 파서는 닫히지 않은 블록을 문서의 끝에서 끝난 것으로 보고, 함수 머리 뒤의 토큰을 확인하지 않는다.
// 오류가 없어도 괄호의 짝으로 구한 범위는 믿을 수 없다
TEST_F(RenameSafetyTest, RefusesDocumentWithUnbalancedBrackets)
{
    const std::string expected = refused("문서에 구문 오류가 있습니다");
    // 닫히지 않은 블록
    EXPECT_EQ(renameIn("i가 1부터 3까지 반복한다 {\n    출력(i)\n", 0, 0, "값"), expected);
    EXPECT_EQ(renameIn("i가 1부터 3까지 반복한다 {\n    출력(i)\n", 1, 7, "값"), expected);
    EXPECT_EQ(renameIn("[1, 2] 각각에 대해 i로 {\n    출력(i)\n", 1, 7, "값"), expected);
    EXPECT_EQ(renameIn("시도 {\n    던지다 \"탈\"\n} 오류 (e) {\n    출력(e)\n", 2, 6, "값"), expected);
    EXPECT_EQ(renameIn("합 = 1\n만약 (합 > 0) {\n    출력(합)\n", 0, 0, "값"), expected);
    // 짝 없는 닫는 괄호와 종류가 다른 짝
    EXPECT_EQ(renameIn("합 = 1\n함수 안(k) ) 반환 k }\n출력(합)\n", 0, 0, "값"), expected);
    EXPECT_EQ(renameIn("합 = 1\n함수 안(k) ( 반환 k }\n출력(합)\n", 0, 0, "값"), expected);
    // 함수 머리의 '{' 가 빠지면 뒤의 '}' 가 하나씩 밀린다
    const std::string shifted =
        "x = 1\n"
        "함수 밖(x) {\n"
        "    함수 안(k)\n"
        "        정수 m = 2\n"
        "        반환 k\n"
        "    }\n"
        "    출력(안(2))\n"
        "    반환 x\n"
        "}\n"
        "출력(밖(4), x)\n";
    EXPECT_EQ(renameIn(shifted, 0, 0, "값"), expected);
    // 문서의 끝에서도 '}' 가 빠지면 짝은 다 맞지만 파서가 보는 짝이 아니다
    const std::string paired =
        "x = 1\n"
        "만약 (참) {\n"
        "    함수 밖(x) {\n"
        "        함수 안(k)\n"
        "            정수 m = 2\n"
        "            반환 k\n"
        "        }\n"
        "        출력(안(2))\n"
        "        반환 x\n"
        "    }\n"
        "    출력(밖(4), x)\n";
    EXPECT_EQ(renameIn(paired, 2, 9, "값"), expected);
    for (const std::string head : {"함수 안()", "안 = 함수()", "비동기 함수 안()", "안 = 비동기 함수()"})
    {
        EXPECT_EQ(renameIn("x = 1\n만약 (참) {\n    " + head + "\n        반환 2\n    }\n", 0, 0, "값"), expected) << head;
    }
    // 예약어를 메서드의 이름으로 쓴 것은 함수의 머리가 아니다
    EXPECT_EQ(renameIn("합 = 1\n클래스 상자 {\n    공개 함수 함수(k) { 반환 k }\n}\n출력(상자().함수(합))\n", 0, 0, "값"),
              "0:0-1 값, 4:11-12 값");
    // 바꿀 것이 없는 자리보다 먼저 본다
    EXPECT_EQ(renameIn("만약 (참) {\n    출력(1)\n", 1, 4, "값"), expected);
    // 문자열과 주석 안의 괄호는 세지 않는다
    EXPECT_EQ(renameIn("합 = \"{(\" # }\n출력(합)\n", 0, 0, "값"), "0:0-1 값, 1:3-4 값");
}

// 편집기는 CR 하나도 줄 끝으로 세지만 렉서는 세지 않는다
TEST_F(RenameSafetyTest, RefusesLoneCarriageReturns)
{
    const std::string expected = refused("줄 끝이 CR 하나입니다");
    EXPECT_EQ(renameIn("합 = 1\r출력(합)\r", 0, 0, "총합"), expected);
    EXPECT_EQ(renameIn("합 = 1\n출력(합)\r", 0, 0, "총합"), expected);
    EXPECT_EQ(renameIn("합 = 1\r\n출력(합)\r\n", 0, 0, "총합"), "0:0-1 총합, 1:3-4 총합");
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

TEST_F(RenameSafetyTest, RefusesKeywordsUnderTheCursor)
{
    const std::string text = "함수 f(배열) { 반환 배열 }\n[1] 각각에 대해 x로 { 출력(f(x)) }\n";
    EXPECT_EQ(renameIn(text, 0, 5, "값들"), refused("예약어는 바꿀 수 없습니다 ('배열')"));
    EXPECT_EQ(renameIn(text, 0, 0, "값들"), refused("예약어는 바꿀 수 없습니다 ('함수')"));
    EXPECT_EQ(renameIn(text, 1, 13, "값들"), refused("예약어는 바꿀 수 없습니다 ('로')"));
}

// 이름과 조사 사이에 놓인 커서는 이름에 있다
TEST_F(RenameSafetyTest, CursorBetweenNameAndParticleIsOnTheName)
{
    EXPECT_EQ(renameIn("수량 = [3]\n출력(수량을 길이())\n", 1, 5, "개수"), "0:0-2 개수, 1:3-5 개수");
    EXPECT_EQ(renameIn("수량가 1부터 2까지 { 출력(수량) }\n", 0, 2, "개수"), "0:0-2 개수, 0:17-19 개수");
    EXPECT_EQ(renameIn("[1] 각각에 대해 수량으로 { 출력(수량) }\n", 0, 13, "묶음"), "0:11-13 묶음, 0:21-23 묶음");
    EXPECT_EQ(renameIn("클래스 상자 {\n    공개 정수 수\n    함수 보기() { 반환 자신.수를 문자열로 변환한다 }\n}\n", 2, 21, "값"),
              refused("클래스 멤버는 쓰인 곳을 모두 찾을 수 없습니다 ('수')"));
    // 조사 안쪽이나 뒤는 조사다. 앞의 낱말도 예약어이면 뒤의 낱말을 본다
    EXPECT_EQ(renameIn("수량 = [3]\n출력(수량을 길이())\n", 1, 6, "개수"), refused("예약어는 바꿀 수 없습니다 ('을')"));
    EXPECT_EQ(renameIn("출력(정수를 문자열로 변환한다)\n", 0, 5, "개수"), refused("예약어는 바꿀 수 없습니다 ('를')"));
}

// 실행기는 내장 함수와 변환·정렬 관용구를 이름으로 찾는다. 그 이름을 새로 만들면 뜻이 달라진다
TEST_F(RenameSafetyTest, RefusesNewNameReservedByTheRuntime)
{
    const std::string text = "함수 네모(a) { 반환 a * a }\n함수 하나더(a) { 반환 a + 1 }\nx = 3\n출력(x를 네모로 하나더)\n";
    for (const std::string name : {"바꾼다", "없음", "역순으로_나열하고", "길이", "출력"})
    {
        EXPECT_EQ(renameIn(text, 1, 3, name), refused("실행기가 따로 쓰는 이름입니다 ('" + name + "')")) << name;
    }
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
    EXPECT_EQ(renameIn(text, 3, 14, "금액"), refused("클래스 멤버는 쓰인 곳을 모두 찾을 수 없습니다 ('잔액')"));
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
    EXPECT_EQ(renameIn("합 = 1\n출력('${계산(\"가\")}')\n", 0, 0, "계산"),
              refused("이미 문서에서 쓰이는 이름입니다 ('계산', 2줄)"));
    // 요소 반복문의 변수는 조사와 한 토큰으로 읽힌다
    EXPECT_EQ(renameIn("합 = 1\n[1] 각각에 대해 수로 { 출력(1) }\n", 0, 0, "수"),
              refused("이미 문서에서 쓰이는 이름입니다 ('수', 2줄)"));
}

// "d의 크기로 변환한다" 는 키를 읽는 표기와 함수를 부르는 표기를 구분할 수 없다
TEST_F(RenameSafetyTest, RefusesNameBetweenPossessiveAndConversion)
{
    const std::string text = "함수 크기(x) { 반환 77 }\nd = {\"크기\": 1}\n출력(d의 크기, d의 크기로 변환한다)\n";
    const std::string expected = refused("어느 정의의 것인지 알 수 없는 곳이 있습니다 ('크기', 3줄)");
    EXPECT_EQ(renameIn(text, 0, 3, "부피"), expected);
    EXPECT_EQ(renameIn(text, 2, 13, "부피"), expected);
}

TEST_F(RenameSafetyTest, RefusesParenthesizedNameAfterPossessive)
{
    const std::string made = "크기 = 5\n함수 만들기() { 반환 {\"크기\": 1} }\n";
    const std::string expected = refused("어느 정의의 것인지 알 수 없는 곳이 있습니다 ('크기', 3줄)");
    EXPECT_EQ(renameIn(made + "출력(만들기()의 (크기), 크기)\n", 0, 0, "부피"), expected);
    EXPECT_EQ(renameIn(made + "출력(만들기()의 (크기), 크기)\n", 2, 11, "부피"), expected);
    EXPECT_EQ(renameIn(made + "출력(만들기()의 ((크기)))\n", 0, 0, "부피"), expected);
    EXPECT_EQ(renameIn(made + "출력(만들기()의 (크기 + 1))\n", 0, 0, "부피"), expected);
}

TEST_F(RenameSafetyTest, ParenthesizedNameElsewhereIsAVariable)
{
    EXPECT_EQ(renameIn("크기 = 5\n출력((크기), 3을 더하기((크기)))\n함수 더하기(a, b) { 반환 a + b }\n", 0, 0, "부피"),
              "0:0-2 부피, 1:4-6 부피, 1:17-19 부피");
    // 의 뒤의 괄호가 부르는 함수의 인자를 여는 것이면 키가 아니다
    EXPECT_EQ(renameIn("크기 = 5\n함수 더하기(a, b) { 반환 a + b }\n출력(3의 더하기(크기))\n", 0, 0, "부피"),
              "0:0-2 부피, 2:10-12 부피");
}

TEST_F(RenameSafetyTest, RefusesNameInAFieldInitializer)
{
    const std::string text = "합 = 1\n클래스 상자 {\n    공개 정수 수 = 합\n    공개 배열 표 = [길이([합])]\n}\n출력(합)\n";
    EXPECT_EQ(renameIn(text, 0, 0, "총합"), refused("어느 정의의 것인지 알 수 없는 곳이 있습니다 ('합', 3줄)"));
    EXPECT_EQ(renameIn(text, 2, 14, "총합"), refused("어느 정의의 것인지 알 수 없는 곳이 있습니다 ('합', 3줄)"));
}

// 이름이 다시 정의한 내장 함수이면, 정의보다 먼저 쓴 자리는 내장 함수일 수 있다
TEST_F(RenameSafetyTest, RefusesRedefinedRuntimeName)
{
    const std::string redefined = "함수 길이(x) { 반환 1 }\n출력(길이([1, 2]))\n";
    EXPECT_EQ(renameIn(redefined, 0, 3, "크기"), refused("실행기가 따로 쓰는 이름입니다 ('길이')"));
    EXPECT_EQ(renameIn(redefined, 1, 3, "크기"), refused("실행기가 따로 쓰는 이름입니다 ('길이')"));
    // 매개변수는 그 함수 안에서만 내장 함수를 가린다
    EXPECT_EQ(renameIn("함수 f(길이) { 반환 길이 }\n출력(f(3))\n", 0, 5, "크기"), "0:5-7 크기, 0:14-16 크기");
}

TEST_F(RenameSafetyTest, RefusesNameComparedByTheRuntimeEvenInsideItsRange)
{
    // 실행기는 이 이름들의 글자를 견주므로, 매개변수로 정해져도 바꾸면 다른 뜻이 된다
    for (const std::string name :
         {"없음", "변환한다", "바꾼다", "변환하고", "덧붙인다", "덧붙이고", "걸러낸다", "걸러내고", "축약한다", "축약하고",
          "찾다", "찾고", "정렬한다", "정렬하고", "역순으로_나열한다", "역순으로_나열하고"})
    {
        const std::string expected = refused("실행기가 따로 쓰는 이름입니다 ('" + name + "')");
        EXPECT_EQ(renameIn("함수 f(" + name + ") { 반환 1 }\n", 0, 5, "값"), expected);
    }
    EXPECT_EQ(renameIn("함수 f(바꾼다) { 반환 3을 문자열로 바꾼다 }\n출력(f(길이))\n", 0, 23, "값"),
              refused("실행기가 따로 쓰는 이름입니다 ('바꾼다')"));
    // 정의가 없어도 같은 이유로 거부한다
    EXPECT_EQ(renameIn("출력(3을 문자열로 변환한다)\n", 0, 12, "옮긴다"),
              refused("실행기가 따로 쓰는 이름입니다 ('변환한다')"));
}

TEST_F(RenameSafetyTest, RefusesNameWithoutADefinition)
{
    const std::string expected = refused("이 문서에서 정의를 찾을 수 없습니다 ('x')");
    EXPECT_EQ(renameIn("출력(x)\n", 0, 3, "y"), expected);
    EXPECT_EQ(renameIn("x[0] = 1\n출력(x == 1)\n", 0, 0, "y"), expected);
    // 정의가 다른 함수에만 있어도 이 자리의 정의는 아니다
    EXPECT_EQ(renameIn("함수 f(x) { 반환 x }\n출력(x)\n", 1, 3, "y"), expected);
}

// 대입 말고도 이름을 정의하는 곳이 있다: 초깃값 없는 선언, 함수, 클래스
TEST_F(RenameSafetyTest, DeclarationsWithoutAssignmentAreDefinitions)
{
    EXPECT_EQ(renameIn("정수 합\n출력(합)\n", 1, 3, "총합"), "0:3-4 총합, 1:3-4 총합");
    EXPECT_EQ(renameIn("함수 f() { }\nf()\n", 1, 0, "g"), "0:3-4 g, 1:0-1 g");
    EXPECT_EQ(renameIn("클래스 점 { }\n클래스 원 상속 점 { }\n출력(점())\n", 0, 4, "위치"), "0:4-5 위치, 1:9-10 위치, 2:3-4 위치");
}

TEST_F(RenameSafetyTest, BuiltinHasNothingToRename)
{
    EXPECT_EQ(renameIn("출력(1)\n", 0, 0, "쓰기"), "null");
    EXPECT_EQ(renameIn("합 = 1\n출력(합)\n", 0, 2, "쓰기"), "null");
    EXPECT_EQ(renameIn("합 = 1\n출력(합)\n", 0, 4, "쓰기"), "null");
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
    // 받침이 달라 조사가 맞지 않으면 반복 변수의 이름이 달라진다
    EXPECT_EQ(renameIn("[1] 각각에 대해 이름으로 { 출력(이름) }\n", 0, 11, "경로"), refused("바꾼 문서가 다르게 읽힙니다 ('경로')"));
}

// 의미 분석기는 매개변수여도 이름이 '길이' 이면 정수를 돌려준다고 본다. 이름을 바꾸면 타입 오류가 사라져 결과가 달라진다
TEST_F(RenameSafetyTest, RefusesWhenTheNumberOfSemanticErrorsChanges)
{
    EXPECT_EQ(renameIn("함수 f(길이) {\n    문자열 s = 길이(3)\n    반환 s\n}\n", 0, 5, "값"),
              refused("바꾼 문서가 다르게 읽힙니다 ('값')"));
}

// 줄 끝의 '까지' 뒤로는 토큰의 줄 번호가 밀려, 고칠 자리가 본문과 어긋난다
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
    EXPECT_EQ(renameIn(text, 4, 4, "총합"), refused("바꾼 문서가 다르게 읽힙니다 ('총합')"));
    EXPECT_EQ(renameIn(text, 0, 0, "마감"), "0:0-1 마감, 2:7-8 마감");

    // 고친 자리가 주석 안이면 오류는 생기지 않지만 이름도 바뀌지 않는다
    const std::string comments =
        "끝 = 3\n"
        "합 = 1\n"
        "i가 1부터 끝까지\n"
        "반복한다 {\n"
        "    합 = i\n"
        "# 한 번에 하나씩 대입한다\n"
        "    출력(합)\n"
        "# 대입한 값을 출력한다\n"
        "}\n";
    EXPECT_EQ(renameIn(comments, 1, 0, "총합"), refused("바꾼 문서가 다르게 읽힙니다 ('총합')"));
}

// 줄 번호가 밀리면 커서로 찾은 토큰이 윗줄의 것일 수 있다. 같은 모양의 줄이 이어지면 글자로는 알 수 없다
TEST_F(RenameSafetyTest, RefusesATokenOfAnotherLine)
{
    const std::string text =
        "끝 = 1\n"
        "합 = 3\n"
        "i가 1부터 끝까지\n"
        "반복한다 {\n"
        "    함수 f(합) { 반환 합 }\n"
        "    함수 g(합) { 반환 합 }\n"
        "    출력(f(1), g(2))\n"
        "}\n"
        "출력(합)\n"
        "출력(합)\n";
    const std::string expected = refused("바꾼 문서가 다르게 읽힙니다 ('총합')");
    for (const auto& [line, character] : std::vector<std::pair<int, int>>{
             {1, 0}, {4, 9}, {4, 17}, {5, 9}, {5, 17}, {8, 3}, {9, 3}})
    {
        EXPECT_EQ(renameIn(text, line, character, "총합"), expected) << line << ":" << character;
    }
    // 밀리기 전에만 나오는 이름은 바꿀 수 있다
    EXPECT_EQ(renameIn(text, 0, 0, "마감"), "0:0-1 마감, 2:7-8 마감");
}

TEST_F(RenameSafetyTest, RenamesNamesWithParticlesAndAfterWideCharacters)
{
    EXPECT_EQ(renameIn("행가 1부터 3까지 반복한다 {\n    출력(\"😀\" + 행)\n}\n", 0, 0, "번호"), "0:0-1 번호, 1:14-15 번호");
}

// 함수·생성자·클래스 머리의 경계와 예약어 대입·멤버 접근을 혼동하지 않는다
TEST_F(RenameSafetyTest, HandlesFunctionConstructorAndClassHeaders)
{
    // 함수 대입 뒤의 (x) { ... } 는 함수 정의가 아니다
    const std::string assignBlock =
        "x = 1\n"
        "함수 겉(x) {\n"
        "    함수 = (x) { 출력(x) }\n"
        "    반환 x\n"
        "}\n"
        "출력(겉(7))\n";
    EXPECT_EQ(renameIn(assignBlock, 1, 5, "값"), "1:5-6 값, 2:10-11 값, 2:18-19 값, 3:7-8 값");

    // 함수 대입 뒤의 괄호 식을 본문 없는 함수로 오인해 거부하지 않는다
    EXPECT_EQ(renameIn("값 = 1\n함수 = (1 + 2) * 3\n출력(값)\n", 0, 0, "합"), "0:0-1 합, 2:3-4 합");

    // a.함수 다음 줄의 정상 함수 선언을 놓치지 않는다
    const std::string afterDotHamsu =
        "x = 1\n"
        "a = 0\n"
        "참 또는 a.함수\n"
        "함수 f(x) { 반환 x }\n"
        "출력(f(7), x)\n";
    EXPECT_EQ(renameIn(afterDotHamsu, 0, 0, "값"), "0:0-1 값, 4:9-10 값");

    // 필드 초깃값 안의 a.생성자() 는 생성자 선언이 아니다
    const std::string dotCtorInField =
        "x = 1\n"
        "a = 0\n"
        "클래스 통 {\n"
        "    정수 k = 참 또는 a.생성자()\n"
        "}\n"
        "출력(x)\n";
    EXPECT_EQ(renameIn(dotCtorInField, 0, 0, "값"), "0:0-1 값, 5:3-4 값");

    // a.클래스 다음 줄의 일반 블록을 클래스 본문으로 오인하지 않는다
    const std::string afterDotClass =
        "x = 1\n"
        "b = 2\n"
        "a = 0\n"
        "참 또는 a.클래스\n"
        "b {\n"
        "    정수 x = 99\n"
        "    함수 h() { 반환 x }\n"
        "    출력(h())\n"
        "}\n";
    EXPECT_EQ(renameIn(afterDotClass, 0, 0, "값"), "0:0-1 값, 5:7-8 값, 6:16-17 값");

    // 중단·계속·a.함수 뒤 줄의 클래스 선언을 바르게 인식한다
    const std::string afterBreak =
        "반복 (참) {\n"
        "    중단\n"
        "    클래스 점 { 공개 정수 x = 1 }\n"
        "}\n"
        "합 = 1\n"
        "출력(합)\n";
    EXPECT_EQ(renameIn(afterBreak, 4, 0, "총합"), "4:0-1 총합, 5:3-4 총합");
    EXPECT_EQ(renameIn(afterBreak, 2, 8, "위치"), "2:8-9 위치");
    EXPECT_EQ(renameIn(afterBreak, 2, 18, "좌표"), refused("클래스 멤버는 쓰인 곳을 모두 찾을 수 없습니다 ('x')"));

    const std::string afterContinue =
        "반복 (참) {\n"
        "    계속\n"
        "    클래스 점 { 공개 정수 x = 1 }\n"
        "}\n"
        "합 = 1\n"
        "출력(합)\n";
    EXPECT_EQ(renameIn(afterContinue, 4, 0, "총합"), "4:0-1 총합, 5:3-4 총합");
    EXPECT_EQ(renameIn(afterContinue, 2, 8, "위치"), "2:8-9 위치");

    const std::string classAfterDotHamsu =
        "a = 0\n"
        "참 또는 a.함수\n"
        "클래스 점 { 공개 정수 x = 1 }\n"
        "합 = 1\n"
        "출력(합, 점())\n";
    EXPECT_EQ(renameIn(classAfterDotHamsu, 3, 0, "총합"), "3:0-1 총합, 4:3-4 총합");
    EXPECT_EQ(renameIn(classAfterDotHamsu, 2, 4, "위치"), "2:4-5 위치, 4:6-7 위치");

    // 메서드 이름이 생성자인 경우 생성자로 중복 등록하지 않는다
    const std::string methodNamedCtor =
        "클래스 통 {\n"
        "    공개 함수 생성자(k) { 반환 k }\n"
        "}\n"
        "합 = 1\n"
        "출력(합)\n";
    EXPECT_EQ(renameIn(methodNamedCtor, 1, 14, "값"), "1:14-15 값, 1:22-23 값");
    EXPECT_EQ(renameIn(methodNamedCtor, 3, 0, "총합"), "3:0-1 총합, 4:3-4 총합");
}

// 범위 반복문 머리에서 단항 연산자·키워드 문장 경계를 지키고, 드문 경계 조합은 조용히 틀리지 않는다
TEST_F(RenameSafetyTest, HandlesRangeHeaderStatementBoundariesAndRareShapes)
{
    const std::string bangCase =
        "x = 1\n"
        "y = 1\n"
        "함수 g(v) {\n"
        "    출력(\"부름\", v)\n"
        "    반환 v\n"
        "}\n"
        "함수 겉(x) {\n"
        "    시도 { x가 g !y부터 2까지 { 출력(x) } } 오류 (e) { 출력(\"탈\") }\n"
        "    반환 x\n"
        "}\n"
        "출력(겉(7))\n";
    EXPECT_EQ(renameIn(bangCase, 6, 5, "값"), "6:5-6 값, 7:9-10 값, 7:28-29 값, 8:7-8 값");

    const std::string tildeCase =
        "x = 1\n"
        "y = 1\n"
        "함수 g(v) {\n"
        "    출력(\"부름\", v)\n"
        "    반환 v\n"
        "}\n"
        "함수 겉(x) {\n"
        "    시도 { x가 g ~y부터 2까지 { 출력(x) } } 오류 (e) { 출력(\"탈\") }\n"
        "    반환 x\n"
        "}\n"
        "출력(겉(7))\n";
    EXPECT_EQ(renameIn(tildeCase, 6, 5, "값"), "6:5-6 값, 7:9-10 값, 7:28-29 값, 8:7-8 값");

    const std::string munjaCase =
        "x = 1\n"
        "문자 = 함수(v) {\n"
        "    출력(\"부름\", v)\n"
        "    반환 v\n"
        "}\n"
        "함수 겉(x) {\n"
        "    y = 1\n"
        "    시도 { x 가 문자 y + 0부터 2까지 { 출력(x) } } 오류 (e) { 출력(\"탈\") }\n"
        "    반환 x\n"
        "}\n"
        "출력(겉(7))\n";
    EXPECT_EQ(renameIn(munjaCase, 5, 5, "값"), "5:5-6 값, 7:9-10 값, 7:33-34 값, 8:7-8 값");

    const std::string majimakCase =
        "x = 1\n"
        "함수 g(v) {\n"
        "    출력(\"부름\", v)\n"
        "    반환 v\n"
        "}\n"
        "마지막 = 함수(v) { 반환 v }\n"
        "함수 겉(x) {\n"
        "    시도 { x가 g 마지막(1)부터 2까지 { 출력(x) } } 오류 (e) { 출력(\"탈\") }\n"
        "    반환 x\n"
        "}\n"
        "출력(겉(7))\n";
    EXPECT_EQ(renameIn(majimakCase, 6, 5, "값"), "6:5-6 값, 7:9-10 값, 7:32-33 값, 8:7-8 값");

    // 드문 경계 조합은 4곳 모두 고치거나 AST 방어 장치가 안전하게 거부해야 한다
    const std::string structureRefused = refused("문서의 구조를 확인할 수 없습니다");
    const std::string rareAssign =
        "x = 1\n"
        "함수 g(v) {\n"
        "    출력(\"부름\", v)\n"
        "    반환 v\n"
        "}\n"
        "함수 겉(x) {\n"
        "    시도 { x가 g 오류 = 1부터 2까지 { 출력(x) } } 오류 (e) { 출력(\"탈\") }\n"
        "    반환 x\n"
        "}\n"
        "출력(겉(7))\n";
    EXPECT_EQ(renameIn(rareAssign, 5, 5, "값"), structureRefused);

    const std::string rareBlock =
        "x = 1\n"
        "함수 g(v) {\n"
        "    출력(\"부름\", v)\n"
        "    반환 v\n"
        "}\n"
        "함수 겉(x) {\n"
        "    시도 { x가 g { } -1부터 2까지 { 출력(x) } } 오류 (e) { 출력(\"탈\") }\n"
        "    반환 x\n"
        "}\n"
        "출력(겉(7))\n";
    EXPECT_EQ(renameIn(rareBlock, 5, 5, "값"), structureRefused);

    const std::string rareRangeEnd =
        "x = 1\n"
        "y = 1\n"
        "함수 겉(x) {\n"
        "    시도 { x가 1 + 2초과 3까지 !y부터 5까지 { 출력(x) } } 오류 (e) { 출력(e) }\n"
        "    반환 x\n"
        "}\n"
        "출력(겉([7]))\n";
    EXPECT_EQ(renameIn(rareRangeEnd, 2, 5, "값"), structureRefused);
}

// 괄호로 감싼 범위 반복문 변수도 거부하지 않고 바르게 바꾼다
TEST_F(RenameSafetyTest, RenamesWithParenthesizedRangeLoopVariable)
{
    const std::string withOther =
        "x = 1\n"
        "(i)가 1부터 2까지 {\n"
        "    출력(x, i)\n"
        "}\n"
        "출력(x)\n";
    EXPECT_EQ(renameIn(withOther, 0, 0, "y"), "0:0-1 y, 2:7-8 y, 4:3-4 y");
    EXPECT_EQ(renameIn(withOther, 1, 1, "j"), "1:1-2 j, 2:10-11 j");

    // 바깥에 같은 이름이 있으면 바깥 묶음에 함께 들어가 안전하게 바뀐다
    const std::string withOuterSame =
        "i = 9\n"
        "(i)가 1부터 2까지 {\n"
        "    출력(i)\n"
        "}\n"
        "출력(i)\n";
    EXPECT_EQ(renameIn(withOuterSame, 0, 0, "j"), "0:0-1 j, 1:1-2 j, 2:7-8 j, 4:3-4 j");
}

// ============================================================================
// 가져온 모듈
// ============================================================================

/**
 * @brief 모듈 파일을 임시 폴더에 두고 그 옆의 문서에서 이름을 바꾼다
 */
class RenameModuleTest : public RenameSafetyTest
{
protected:
    std::filesystem::path folder;

    void SetUp() override
    {
        RenameSafetyTest::SetUp();
        folder = std::filesystem::path(::testing::TempDir()) /
                 ("rename_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(folder);
        write("m.ksj", "총합 = 100\n함수 평균(값들) {\n    나눔 = 길이(값들)\n    반환 나눔\n}\n");
    }

    void TearDown() override
    {
        std::filesystem::remove_all(folder);
    }

    void write(const std::string& name, const std::string& text)
    {
        std::ofstream(folder / name, std::ios::binary) << text;
    }

    static std::string pathToFileUri(const std::filesystem::path& path)
    {
        const std::string generic = path.generic_string();
        return (!generic.empty() && generic[0] == '/') ? ("file://" + generic) : ("file:///" + generic);
    }

    std::string renameBeside(const std::string& text, int line, int character, const std::string& newName)
    {
        const std::string uri = pathToFileUri(folder / "main.ksj");
        open(uri, text);
        const std::string answer = rename(uri, line, character, newName);
        close(uri);
        return answer;
    }
};

TEST_F(RenameModuleTest, RefusesNamesOfTheModule)
{
    const std::string expected = refused("가져온 모듈에 있는 이름입니다 ('총합')");
    EXPECT_EQ(renameBeside("총합 = 1\n가져오기 \"m\"\n출력(총합)\n", 0, 0, "값"), expected);
    EXPECT_EQ(renameBeside("합 = 1\n가져오기 \"m\"\n출력(합)\n", 0, 0, "총합"), expected);
    EXPECT_EQ(renameBeside("합 = 1\n가져오기(\"m\")\n출력(합)\n", 0, 0, "평균"),
              refused("가져온 모듈에 있는 이름입니다 ('평균')"));
}

// 모듈 함수의 지역 변수는 가져온 쪽에 보이지 않는다
TEST_F(RenameModuleTest, AllowsLocalNamesOfModuleFunctions)
{
    EXPECT_EQ(renameBeside("합 = 1\n가져오기 \"m\"\n출력(합)\n", 0, 0, "나눔"),
              "main.ksj 0:0-1 나눔, main.ksj 2:3-4 나눔");
    EXPECT_EQ(renameBeside("값들 = 1\n가져오기 \"m\"\n", 0, 0, "수들"), "main.ksj 0:0-2 수들");
    // 매개변수는 모듈의 이름과 같아도 이 함수의 것이다
    EXPECT_EQ(renameBeside("가져오기 \"m\"\n함수 f(총합) { 반환 총합 }\n", 1, 5, "값"),
              "main.ksj 1:5-7 값, main.ksj 1:14-16 값");
}

TEST_F(RenameModuleTest, RefusesNamesThatAnImportInTheirRangeOverwrites)
{
    const std::string expected = refused("가져온 모듈에 있는 이름입니다 ('총합')");
    EXPECT_EQ(renameBeside("함수 f(총합) {\n    가져오기 \"m\"\n    반환 총합\n}\n출력(f(1))\n", 0, 5, "값"), expected);
    EXPECT_EQ(renameBeside("함수 f() {\n    정수 총합 = 1\n    가져오기 \"m\"\n    반환 총합\n}\n", 1, 7, "값"), expected);
    EXPECT_EQ(renameBeside("총합가 1부터 2까지 {\n    가져오기 \"m\"\n    출력(총합)\n}\n", 0, 0, "값"), expected);
    EXPECT_EQ(renameBeside("시도 { 던지다 \"x\" } 오류 (총합) {\n    가져오기 \"m\"\n    출력(총합)\n}\n", 0, 19, "값"),
              expected);
    // 안쪽 함수나 블록의 가져오기도 범위 안이다
    EXPECT_EQ(renameBeside("함수 f(총합) {\n    만약 (참) {\n        가져오기 \"m\"\n    }\n    반환 총합\n}\n", 0, 5, "값"),
              expected);
    EXPECT_EQ(renameBeside("함수 f(총합) {\n    함수 g() { 가져오기 \"m\" }\n    반환 총합\n}\n", 0, 5, "값"), expected);
}

TEST_F(RenameModuleTest, ImportOutsideTheRangeDoesNotOverwriteItsNames)
{
    // 뒤에 있는 가져오기, 다른 함수의 가져오기, 감싼 함수의 가져오기는 이 매개변수를 덮어쓰지 않는다
    EXPECT_EQ(renameBeside("함수 f(총합) { 반환 총합 }\n가져오기 \"m\"\n", 0, 5, "값"),
              "main.ksj 0:5-7 값, main.ksj 0:14-16 값");
    EXPECT_EQ(renameBeside("함수 g() { 가져오기 \"m\" }\n함수 f(총합) { 반환 총합 }\n", 1, 5, "값"),
              "main.ksj 1:5-7 값, main.ksj 1:14-16 값");
    EXPECT_EQ(renameBeside("함수 g() {\n    가져오기 \"m\"\n    함수 f(총합) { 반환 총합 }\n}\n", 2, 9, "값"),
              "main.ksj 2:9-11 값, main.ksj 2:18-20 값");
    // 모듈에 없는 이름은 범위 안에서 가져와도 그대로다
    EXPECT_EQ(renameBeside("함수 f(합) {\n    가져오기 \"m\"\n    반환 합\n}\n", 0, 5, "값"),
              "main.ksj 0:5-6 값, main.ksj 2:7-8 값");
}

TEST_F(RenameModuleTest, ReadsModulesImportedByTheModule)
{
    write("n.ksj", "가져오기 \"m\"\n가져오기 \"n\"\n별명 = 1\n");
    EXPECT_EQ(renameBeside("합 = 1\n가져오기 \"n\"\n", 0, 0, "총합"), refused("가져온 모듈에 있는 이름입니다 ('총합')"));
    EXPECT_EQ(renameBeside("합 = 1\n가져오기 \"n\"\n", 0, 0, "나눔"), "main.ksj 0:0-1 나눔");
}

TEST_F(RenameModuleTest, RefusesWhenAModuleCannotBeRead)
{
    EXPECT_EQ(renameBeside("합 = 1\n가져오기 \"없는모듈\"\n", 0, 0, "값"),
              refused("가져온 모듈을 읽을 수 없습니다 ('없는모듈')"));
    write("broken.ksj", "합 = = 1\n");
    EXPECT_EQ(renameBeside("합 = 1\n가져오기 \"broken\"\n", 0, 0, "값"),
              refused("가져온 모듈을 읽을 수 없습니다 ('broken')"));
    write("outer.ksj", "가져오기 \"없는모듈\"\n");
    EXPECT_EQ(renameBeside("합 = 1\n가져오기 \"outer\"\n", 0, 0, "값"),
              refused("가져온 모듈을 읽을 수 없습니다 ('없는모듈')"));
}

// 닫히지 않은 모듈에서는 어느 이름이 함수 밖에 있는지 알 수 없다
TEST_F(RenameModuleTest, RefusesWhenTheBracketsOfAModuleAreUnbalanced)
{
    write("open.ksj", "i가 1부터 3까지 {\n    출력(i)\n");
    EXPECT_EQ(renameBeside("합 = 1\n가져오기 \"open\"\n출력(합)\n", 0, 0, "값"),
              refused("가져온 모듈을 읽을 수 없습니다 ('open')"));
    write("paired.ksj", "만약 (참) {\n    함수 안()\n        반환 2\n    }\n");
    EXPECT_EQ(renameBeside("합 = 1\n가져오기 \"paired\"\n출력(합)\n", 0, 0, "값"),
              refused("가져온 모듈을 읽을 수 없습니다 ('paired')"));
}

// 이름이 '가져오기' 인 메서드를 정의하거나 부르는 것은 모듈을 가져오는 것이 아니다
TEST_F(RenameModuleTest, MethodNamedImportDoesNotImport)
{
    const std::string store = "클래스 저장소 {\n    공개 함수 가져오기(열쇠) { 반환 열쇠 }\n}\n";
    EXPECT_EQ(renameBeside(store + "결과 = 저장소().가져오기(\"키\")\n출력(결과)\n", 3, 0, "값"),
              "main.ksj 3:0-2 값, main.ksj 4:3-5 값");
    // 그런 문서를 가져와도 같다
    write("store.ksj", store + "결과 = 저장소().가져오기(\"키\")\n");
    EXPECT_EQ(renameBeside("합 = 1\n가져오기 \"store\"\n출력(합)\n", 0, 0, "값"),
              "main.ksj 0:0-1 값, main.ksj 2:3-4 값");
    // 범위 안의 메서드 호출은 모듈의 이름으로 매개변수를 덮어쓰지 않는다
    EXPECT_EQ(renameBeside(store + "가져오기 \"m\"\n함수 f(총합) {\n    저장소().가져오기(\"m\")\n    반환 총합\n}\n", 4, 5, "값"),
              "main.ksj 4:5-7 값, main.ksj 6:7-9 값");
}

// 모듈의 함수·메서드·이름 없는 함수 안 가져오기는 따라가지 않고, 맨 바깥 블록 안 가져오기는 따라간다
TEST_F(RenameModuleTest, IgnoresModuleFunctionImportsAndFollowsTopLevelBlockImports)
{
    write("m_inner.ksj", "비밀 = 99\n");
    write("m_broken.ksj", "함수 (\n");
    write("m_fn.ksj",
          "함수 열기() {\n"
          "    가져오기 \"m_inner\"\n"
          "    반환 비밀\n"
          "}\n"
          "클래스 통 {\n"
          "    공개 함수 보기() {\n"
          "        가져오기 \"m_inner\"\n"
          "        반환 비밀\n"
          "    }\n"
          "}\n"
          "익명 = 함수() {\n"
          "    가져오기 \"m_inner\"\n"
          "    반환 비밀\n"
          "}\n");
    write("m_fn_bad.ksj",
          "함수 쓸모() { 반환 1 }\n"
          "함수 안씀() {\n"
          "    가져오기 \"없는모듈\"\n"
          "    가져오기 \"m_broken\"\n"
          "}\n");
    write("m_if.ksj", "만약 (참) {\n    가져오기 \"m_inner\"\n}\n");
    write("m_try.ksj", "시도 { x = 1 } 오류 (e) { } 마지막 {\n    가져오기 \"m_inner\"\n}\n");
    write("m_block.ksj", "{\n    가져오기 \"m_inner\"\n}\n");

    EXPECT_EQ(renameBeside("비밀 = 1\n가져오기 \"m_fn\"\n출력(열기(), 통().보기(), 익명(), 비밀)\n", 0, 0, "새이름Z"),
              "main.ksj 0:0-2 새이름Z, main.ksj 2:25-27 새이름Z");
    EXPECT_EQ(renameBeside("합 = 1\n가져오기 \"m_fn_bad\"\n출력(합, 쓸모())\n", 0, 0, "새이름Z"),
              "main.ksj 0:0-1 새이름Z, main.ksj 2:3-4 새이름Z");
    EXPECT_EQ(renameBeside("비밀 = 1\n가져오기 \"m_if\"\n출력(비밀)\n", 0, 0, "새이름Z"),
              refused("가져온 모듈에 있는 이름입니다 ('비밀')"));
    EXPECT_EQ(renameBeside("비밀 = 1\n가져오기 \"m_try\"\n출력(비밀)\n", 0, 0, "새이름Z"),
              refused("가져온 모듈에 있는 이름입니다 ('비밀')"));
    EXPECT_EQ(renameBeside("비밀 = 1\n가져오기 \"m_block\"\n출력(비밀)\n", 0, 0, "새이름Z"),
              refused("가져온 모듈에 있는 이름입니다 ('비밀')"));
}

// 가져온 모듈에서도 AST 구조 어긋남을 검사해 거부한다
TEST_F(RenameModuleTest, RefusesModuleWithStructureMismatch)
{
    write("m_rare.ksj",
          "x = 1\n"
          "함수 g(v) { 반환 v }\n"
          "함수 겉(x) {\n"
          "    시도 { x가 g 오류 = 1부터 2까지 { 출력(x) } } 오류 (e) { 출력(e) }\n"
          "    반환 x\n"
          "}\n");
    EXPECT_EQ(renameBeside("합 = 1\n가져오기 \"m_rare\"\n출력(합)\n", 0, 0, "총합"),
              refused("가져온 모듈을 읽을 수 없습니다 ('m_rare')"));
}

// 일반 파일이 아니거나 16 MiB 를 넘는 모듈은 열기 전에 거부한다
TEST_F(RenameModuleTest, RefusesOversizedOrSpecialModuleFilesBeforeOpening)
{
    // 16 MiB 초과 파일
    {
        std::ofstream big(folder / "big_mod.ksj", std::ios::binary);
        big << "# ";
        const std::string chunk(1024 * 1024, 'a');
        for (int i = 0; i < 17; ++i)
        {
            big << chunk;
        }
        big << "\n";
    }
    write("mid_big.ksj", "함수 쓸모() { 반환 1 }\n만약 (거짓) {\n    가져오기 \"big_mod\"\n}\n");
    EXPECT_EQ(renameBeside("합 = 1\n가져오기 \"mid_big\"\n출력(합, 쓸모())\n", 0, 0, "새이름Z"),
              refused("가져온 모듈을 읽을 수 없습니다 ('big_mod')"));

    // 디렉터리
    std::filesystem::create_directories(folder / "dir_mod.ksj");
    write("mid_dir.ksj", "함수 쓸모() { 반환 1 }\n만약 (거짓) {\n    가져오기 \"dir_mod\"\n}\n");
    EXPECT_EQ(renameBeside("합 = 1\n가져오기 \"mid_dir\"\n출력(합, 쓸모())\n", 0, 0, "새이름Z"),
              refused("가져온 모듈을 읽을 수 없습니다 ('dir_mod')"));

#ifndef _WIN32
    // FIFO (열면 멈추므로 열기 전에 거부해야 한다)
    const std::filesystem::path fifoPath = folder / "pipe_mod.ksj";
    ASSERT_EQ(::mkfifo(fifoPath.c_str(), 0600), 0);
    write("mid_pipe.ksj", "함수 쓸모() { 반환 1 }\n만약 (거짓) {\n    가져오기 \"pipe_mod\"\n}\n");
    EXPECT_EQ(renameBeside("합 = 1\n가져오기 \"mid_pipe\"\n출력(합, 쓸모())\n", 0, 0, "새이름Z"),
              refused("가져온 모듈을 읽을 수 없습니다 ('pipe_mod')"));

    // /dev/zero 심볼릭 링크 (열면 메모리를 끝없이 쓰므로 열기 전에 거부해야 한다)
    if (std::filesystem::exists("/dev/zero"))
    {
        std::filesystem::create_symlink("/dev/zero", folder / "zero_mod.ksj");
        write("mid_zero.ksj", "함수 쓸모() { 반환 1 }\n만약 (거짓) {\n    가져오기 \"zero_mod\"\n}\n");
        EXPECT_EQ(renameBeside("합 = 1\n가져오기 \"mid_zero\"\n출력(합, 쓸모())\n", 0, 0, "새이름Z"),
                  refused("가져온 모듈을 읽을 수 없습니다 ('zero_mod')"));
    }
#endif
}

// ============================================================================
// planRename
// ============================================================================

TEST(RenamePlannerTest, ReturnsEachPlaceOnceInDocumentOrder)
{
    const std::string uri = "file:///p.ksj";
    const auto noModules = [](const std::string&, const std::string&) { return std::string(); };
    const RenamePlan result = planRename("합 = 1\n합 = 합 + 1\n출력(합)\n", uri, 2, 3, "총합", noModules);
    EXPECT_EQ(result.problem, "");
    EXPECT_EQ(result.name, "합");
    const std::vector<Location> expected = {{1, 1, uri}, {2, 1, uri}, {2, 5, uri}, {3, 4, uri}};
    EXPECT_EQ(result.edits, expected);
}

TEST(RenamePlannerTest, RefusalHasNoEditsAndNothingToRenameHasNoProblem)
{
    const std::string uri = "file:///p.ksj";
    const auto noModules = [](const std::string&, const std::string&) { return std::string(); };
    const RenamePlan refusal = planRename("출력(합)\n", uri, 0, 3, "총합", noModules);
    EXPECT_EQ(refusal.problem, "이 문서에서 정의를 찾을 수 없습니다 ('합')");
    EXPECT_TRUE(refusal.edits.empty());

    const RenamePlan nothing = planRename("출력(합)\n", uri, 0, 0, "쓰기", noModules);
    EXPECT_EQ(nothing.problem, "");
    EXPECT_TRUE(nothing.edits.empty());
}

// 모듈의 경로는 문서의 파일을 기준으로 찾는다
TEST(RenamePlannerTest, AsksTheResolverWithTheDocumentPath)
{
    std::vector<std::string> asked;
    const auto resolve = [&](const std::string& modulePath, const std::string& fromFile) {
        asked.push_back(modulePath + " " + fromFile);
        return std::string();
    };
    const RenamePlan plan = planRename("합 = 1\n가져오기 \"m\"\n", "file:///d/p.ksj", 0, 0, "총합", resolve);
    EXPECT_EQ(plan.problem, "가져온 모듈을 읽을 수 없습니다 ('m')");
    EXPECT_EQ(asked, std::vector<std::string>{"m /d/p.ksj"});
}
