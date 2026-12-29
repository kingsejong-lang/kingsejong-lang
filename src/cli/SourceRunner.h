#pragma once

/**
 * @file SourceRunner.h
 * @brief KingSejong 소스를 실행하고 모듈 검색 경로를 관리하는 함수
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include "korean_ir/SourceMap.h"
#include <string>
#include <vector>

namespace kingsejong {
namespace cli {

/**
 * @brief collectModuleSearchPaths 가 모은 모듈 검색 경로를 읽는다.
 * @return 검색할 디렉터리 목록 (모으기 전이거나 찾은 곳이 없으면 비어 있다)
 */
const std::vector<std::string>& moduleSearchPaths();

/**
 * @brief 실행 파일 위치를 기준으로 stdlib 를 찾을 수 있는 디렉터리를 모은다.
 *
 * build/bin/kingsejong 처럼 빌드 트리에서 실행하면 저장소 루트(../..)에 stdlib/ 가 있고,
 * 설치본은 `<prefix>/bin/kingsejong` 옆의 ../share/kingsejong 에 있다. argv[0] 이 PATH 로
 * 찾은 이름이면 디렉터리를 알 수 없으므로 아무것도 추가하지 않는다.
 */
void collectModuleSearchPaths(const char* argv0);

/**
 * @brief 소스 문자열을 파싱·분석·실행한다.
 * @param source 실행할 KingSejong 소스 코드 문자열
 * @param displayName 오류 출력과 모듈 경로 해석에 사용할 표시 이름
 * @param useVm 평가기 대신 바이트코드 VM 으로 실행할지 여부
 * @param sourceMap 워크플로우 소스 맵 (nullptr 이 아니면 오류 위치를 원본 마크다운 줄로 재매핑)
 * @return 종료 코드 (0: 성공, 1: 실패)
 */
int executeSource(
    const std::string& source,
    const std::string& displayName,
    bool useVm = false,
    const kingsejong::korean_ir::SourceMap* sourceMap = nullptr);

/**
 * @brief 파일을 읽고 실행
 * @param filename 실행할 파일 경로
 * @param useVm 평가기 대신 바이트코드 VM 으로 실행할지
 * @return 종료 코드 (0: 성공, 1: 실패)
 */
int executeFile(const std::string& filename, bool useVm = false);

} // namespace cli
} // namespace kingsejong
