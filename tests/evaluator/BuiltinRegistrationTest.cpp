/**
 * @file BuiltinRegistrationTest.cpp
 * @brief 등록되는 내장 함수의 이름 목록을 고정하는 테스트
 * @author KingSejong Team
 * @date 2026-12-26
 *
 * 등록 코드에서 함수 하나나 영역 하나가 빠지면 빠진 이름을 알려 준다.
 */

#include "evaluator/Builtin.h"
#include <gtest/gtest.h>
#include <array>

using namespace kingsejong::evaluator;

namespace {

/// 어느 빌드에나 있는 내장 함수
constexpr std::array<const char*, 105> kAlwaysRegistered = {
    "출력", "오류_출력", "명령줄_인자", "입력", "타입", "길이", "부분문자열", "포함", "추가", "딕셔너리_키들",
    "딕셔너리_값들", "딕셔너리_포함", "분리", "찾기", "바꾸기", "대문자", "소문자", "문자코드", "코드문자",
    "정수", "실수", "문자열", "반올림", "올림", "내림", "절대값", "제곱근", "제곱", "감싸더하기", "감싸빼기",
    "감싸곱하기", "파일_읽기", "파일_쓰기", "파일_바이트_읽기", "파일_바이트_쓰기", "파일_추가", "파일_존재",
    "줄별_읽기", "환경변수_읽기", "환경변수_쓰기", "환경변수_존재하는가", "환경변수_삭제", "현재_디렉토리",
    "디렉토리_변경", "디렉토리_생성", "디렉토리_삭제", "디렉토리_목록", "디렉토리_나열", "디렉토리인가",
    "임시_디렉토리", "파일_존재하는가", "파일_삭제", "파일_복사", "파일_이동", "파일_크기", "파일인가",
    "경로_결합", "파일명_추출", "확장자_추출", "절대경로", "경로_존재하는가", "OS_이름", "사용자_이름",
    "호스트_이름", "프로세스_종료", "JSON_파싱", "JSON_문자열화", "JSON_파일_읽기", "JSON_파일_쓰기",
    "현재_시간", "현재_날짜", "시간_포맷", "타임스탬프", "슬립", "현재_시각", "현재_날짜시간",
    "정규표현식_일치", "정규표현식_검색", "정규표현식_모두_찾기", "정규표현식_치환", "정규표현식_분리",
    "이메일_검증", "URL_검증", "전화번호_검증", "정규표현식_추출", "정규표현식_개수", "Base64_인코딩",
    "URL_인코딩", "Base64_디코딩", "문자열_해시", "파일_해시", "해시_비교", "체크섬", "XOR_암호화",
    "XOR_복호화", "시저_암호화", "시저_복호화", "랜덤_문자열", "랜덤_숫자", "assert", "assert_같음",
    "assert_다름", "assert_근사", "assert_참", "assert_거짓",
};

/// 브라우저(WASM) 빌드에는 없는 내장 함수
constexpr std::array<const char*, 3> kHttpBuiltins = {
    "HTTP_GET", "HTTP_POST", "HTTP_요청",
};

/// SQLite 가 있는 빌드에만 있는 내장 함수
constexpr std::array<const char*, 6> kDbBuiltins = {
    "DB_열기", "DB_닫기", "DB_실행", "DB_쿼리", "DB_마지막_ID", "DB_영향받은_행수",
};

class BuiltinRegistrationTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        Builtin::registerAllBuiltins();
    }
};

} // namespace

TEST_F(BuiltinRegistrationTest, Registers_EveryCommonBuiltin)
{
    for (const char* name : kAlwaysRegistered)
    {
        EXPECT_TRUE(Builtin::hasBuiltin(name)) << name << " 이(가) 등록되지 않았습니다";
    }
}

TEST_F(BuiltinRegistrationTest, HttpBuiltins_FollowBuildCondition)
{
#ifdef KINGSEJONG_WASM
    constexpr bool expected = false;
#else
    constexpr bool expected = true;
#endif
    for (const char* name : kHttpBuiltins)
    {
        EXPECT_EQ(Builtin::hasBuiltin(name), expected) << name;
    }
}

TEST_F(BuiltinRegistrationTest, DbBuiltins_FollowBuildCondition)
{
#ifdef KINGSEJONG_HAS_SQLITE
    constexpr bool expected = true;
#else
    constexpr bool expected = false;
#endif
    for (const char* name : kDbBuiltins)
    {
        EXPECT_EQ(Builtin::hasBuiltin(name), expected) << name;
    }
}
