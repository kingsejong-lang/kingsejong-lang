#pragma once

/**
 * @file BuiltinSupport.h
 * @brief 내장 함수 파일들이 함께 쓰는 값 변환 도움 함수와 영역별 등록 함수
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "evaluator/Builtin.h"
#include <cstdint>
#include <string>

namespace kingsejong {
namespace evaluator {
namespace builtins {

// 규칙은 BuiltinSupport.cpp 의 정의에 적혀 있다
Value floatToInteger(double value, const std::string& functionName);
std::string trimAsciiSpace(const std::string& text);
bool parseWholeInteger(const std::string& text, int64_t& value, bool& outOfRange);
bool parseWholeFloat(const std::string& text, double& value);

/// 출력, 오류_출력, 명령줄_인자, 입력
void registerIoBuiltins();
/// 타입, 문자열, 길이, 부분문자열, 추가, 포함
void registerCoreBuiltins();
/// 딕셔너리_*
void registerDictBuiltins();
/// 분리, 찾기, 바꾸기, 대소문자, 문자 코드
void registerStringBuiltins();
/// 정수·실수 변환, 수학, 감싸더하기 등
void registerNumberBuiltins();
/// 파일, 디렉토리, 경로
void registerFileBuiltins();
/// JSON_*
void registerJsonBuiltins();
/// 시간과 날짜, 슬립
void registerTimeBuiltins();
/// 정규표현식_*, 이메일·URL·전화번호 검증
void registerRegexBuiltins();
/// URL_인코딩, Base64, 해시, XOR·시저 암호, 랜덤_*
void registerCryptoBuiltins();
/// HTTP_*. 브라우저(WASM) 빌드에서는 아무것도 등록하지 않는다
void registerHttpBuiltins();
/// DB_*. SQLite 없이 빌드하면 아무것도 등록하지 않는다
void registerDbBuiltins();
/// assert, assert_*
void registerAssertBuiltins();
/// 환경변수_*, OS_이름, 사용자_이름, 호스트_이름, 프로세스_종료
void registerSystemBuiltins();

} // namespace builtins
} // namespace evaluator
} // namespace kingsejong
