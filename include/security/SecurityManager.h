/**
 * @file SecurityManager.h
 * @brief 보안 관리자 - 파일 접근 제어 및 샌드박스 시스템
 * @author KingSejong Team
 * @date 2025-11-16
 */

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <unordered_set>

namespace kingsejong {
namespace security {

/**
 * @enum SecurityMode
 * @brief 보안 모드
 */
enum class SecurityMode
{
    TRUSTED,    ///< 신뢰 모드: 모든 파일 접근 허용
    UNTRUSTED,  ///< 비신뢰 모드: 민감한 경로 차단, /tmp 등만 허용
    SANDBOX     ///< 샌드박스 모드: 화이트리스트에 명시된 경로만 허용
};

/**
 * @enum FileOperation
 * @brief 파일 작업 타입
 */
enum class FileOperation
{
    READ,   ///< 읽기
    WRITE,  ///< 쓰기
    DELETE  ///< 삭제
};

/**
 * @class SecurityManager
 * @brief 보안 관리자 - Singleton 패턴으로 전역 보안 정책 관리
 *
 * 기능:
 * - 보안 모드 설정 (TRUSTED, UNTRUSTED, SANDBOX)
 * - 화이트리스트/블랙리스트 경로 관리
 * - 파일 작업별 접근 제어
 * - 경로 정규화 및 Path Traversal 방어
 */
class SecurityManager
{
public:
    /**
     * @brief 보안 모드 설정
     * @param mode 설정할 보안 모드
     */
    static void setMode(SecurityMode mode);

    /**
     * @brief 현재 보안 모드 조회
     * @return 현재 보안 모드
     */
    static SecurityMode getMode();

    /**
     * @brief 경로 화이트리스트 추가
     * @param path 허용할 경로. 디렉토리면 그 아래 전체를 허용한다. 정규화할 수 없는 경로는 무시한다
     */
    static void allowPath(const std::string& path);

    /**
     * @brief 경로 블랙리스트 추가
     * @param path 차단할 경로. 디렉토리면 그 아래 전체를 차단한다
     *
     * 정규화할 수 없는 경로를 받으면 무엇을 막아야 하는지 알 수 없으므로 reset() 까지 모든 파일 접근을 거부한다.
     */
    static void blockPath(const std::string& path);

    /**
     * @brief 읽기 전용 경로로 설정
     * @param path 읽기 전용으로 설정할 경로
     *
     * 정규화할 수 없는 경로를 받으면 blockPath 와 같이 모든 파일 접근을 거부한다.
     */
    static void setReadOnly(const std::string& path);

    /**
     * @brief 모든 파일 경로의 접근을 차단한다 (드라이브와 네트워크 경로를 가리지 않는다)
     *
     * reset() 을 부를 때까지 모든 파일 읽기·쓰기·삭제를 거부한다.
     */
    static void blockAllPaths();

    /**
     * @brief 모든 파일 경로를 읽기 전용으로 설정한다 (드라이브와 네트워크 경로를 가리지 않는다)
     *
     * reset() 을 부를 때까지 모든 파일 쓰기와 삭제를 거부하고, 읽기는 다른 규칙에 맡긴다.
     */
    static void setAllReadOnly();

    /**
     * @brief Windows 경로에서 드라이브 이름을 뗀 모든 구성 요소의 첫 `:` 부터 뒤(대체 데이터 스트림)를 뗀다
     * @param path 원본 경로 문자열
     * @return 스트림 표기를 뗀 경로 문자열 (실제 파일 API 가 아니라 규칙 비교·정규화용)
     */
    static std::string stripWindowsStreams(std::string_view path);

    /**
     * @brief 정규화된 Windows 경로의 루트가 로컬 드라이브(`X:/`) 모양인지 판별한다
     * @param normalizedPath 구분자를 `/` 로 통일하고 링크를 푼 경로
     * @return `X:/` 모양으로 시작하면 true (UNC, \\\\.\\, \\\\?\\UNC\\, 볼륨 GUID, GLOBALROOT 등은 false)
     */
    static bool hasWindowsDriveRoot(std::string_view normalizedPath);

    /**
     * @brief Win32 파일 API 가 끝 점·공백 정규화를 건너뛰는 verbatim 접두(\\\\?\\) 경로인지 판별한다
     * @param path 원본 경로 문자열
     * @return 정확히 \\\\?\\ 로 시작하면 true
     */
    static bool isWindowsVerbatimPath(std::string_view path);

    /**
     * @brief NTFS 정션·심볼릭 링크 대상의 NT 객체 접두(\\??\\)를 Win32 장치 접두(\\\\?\\)로 바꾼다
     * @param target 링크에서 읽은 대상 경로
     * @return \\??\\ 로 시작하면 \\\\?\\ 로 바꾼 경로, 아니면 그대로
     */
    static std::string translateNtObjectPrefix(std::string_view target);

    /**
     * @brief \\\\?\\ 경로가 접두 없는 Win32 경로와 다르게 해석될 수 있는 구문을 포함하는지 판별한다
     * @param path 원본 경로 문자열
     * @return 끝 점·공백, `.`·`..`, `/`, 빈 구성 요소(\\\\) 등이 있으면 true
     */
    static bool hasVerbatimUnnormalizedSyntax(std::string_view path);

    /**
     * @brief \\\\?\\X:\\... 경로와 접두를 떼고 정규화한 드라이브 경로의 구성 요소가 일치하는지 판별한다
     * @param rawVerbatimPath \\\\?\\ 로 시작하는 원본 경로
     * @param unprefixedNormalized 접두를 떼고 GetFullPathNameW 로 정규화한 경로 (`/` 구분자)
     * @return 드라이브 문자(대소문자 무시)와 구성 요소가 모두 같으면 true
     */
    static bool verbatimDrivePathsMatch(std::string_view rawVerbatimPath, std::string_view unprefixedNormalized);

    /**
     * @brief Windows 경로의 전체 해석·구성 요소별 해석·접두 제거 해석이 모두 같은 이름을 가리키는지 판별한다
     * @param whole 문자열 전체를 한 번에 Win32 규칙으로 푼 경로
     * @param perComponent 구성 요소마다 Win32 규칙으로 푼 경로
     * @param unprefixed 접두를 벗기고 Win32 규칙으로 푼 경로 (접두가 없으면 빈 문자열)
     * @return 모든 해석이 접두·구분자·드라이브 대소문자·단일 끝 슬래시 차이를 제외하고 글자까지 같으면 true
     */
    static bool windowsPathInterpretationsAgree(
        std::string_view whole, std::string_view perComponent, std::string_view unprefixed = {});

    /**
     * @brief 파일 접근 권한 확인
     * @param path 확인할 파일 경로
     * @param operation 수행할 작업
     * @return 접근 허용 여부
     *
     * 빈 경로와 정규화할 수 없는 경로(NUL 포함, 링크의 고리 등)는 모든 모드에서 거부한다.
     * 읽기와 쓰기는 링크가 가리키는 곳으로 판단한다. 삭제는 링크 자체를 없앨 수 있으므로 링크가 놓인 자리도 허용되어야 한다.
     */
    static bool checkFileAccess(const std::string& path, FileOperation operation);

    /**
     * @brief 경로 정규화. 링크(끊어진 것 포함)와 .. 를 풀어 운영체제가 실제로 열 절대 경로로 바꾼다
     * @param path 정규화할 경로
     * @return 접근을 판단할 때 쓰는 절대 경로. 정규화할 수 없으면(빈 경로, NUL 포함, 현재 폴더를 알 수 없음, 링크의 고리,
     *         잘못된 인코딩 등) nullopt
     */
    static std::optional<std::string> normalizePath(const std::string& path);

    /**
     * @brief 프로세스 환경변수 변경(쓰기·삭제) 허용 여부
     *
     * SANDBOX 모드에서는 거부한다. 환경변수는 이후 실행되는 내장 함수의 동작
     * (경로 해석, 라이브러리 설정)을 바꿀 수 있기 때문이다.
     */
    static bool checkEnvironmentWrite();

    /**
     * @brief 파일 접근을 하나라도 제한하는 상태인지 확인
     * @return 모드가 TRUSTED 가 아니거나, 차단·읽기 전용 경로·전체 금지·전체 읽기 전용이 있거나,
     *         막을 경로를 정규화하지 못했으면 true
     */
    static bool hasRestrictions();

    /**
     * @brief 보안 관리자 초기화 (모든 설정 리셋)
     */
    static void reset();

private:
    SecurityManager() = default;

    /**
     * @brief 경로 정규화 내부 구현. Windows 에서 링크를 푼 뒤의 경로가 모호한지 함께 보고한다
     * @param path 정규화할 경로
     * @param postLinkAmbiguous null 이 아니면 링크를 푼 뒤의 경로 해석이 갈릴 때 true 로 설정한다
     * @return 접근을 판단할 때 쓰는 절대 경로. 정규화할 수 없으면 nullopt
     */
    static std::optional<std::string> normalizePathInternal(const std::string& path, bool* postLinkAmbiguous);

    /**
     * @brief 정규화된 경로 하나를 모드와 목록의 규칙에 견준다
     * @param normalizedPath 정규화된 경로
     * @param operation 수행할 작업
     * @return 접근 허용 여부
     */
    static bool isAllowedByRules(const std::string& normalizedPath, FileOperation operation);

    /**
     * @brief 지우거나 옮길 때 없어지는 이름의 자리. 상위 폴더만 풀고 마지막 이름의 링크는 따라가지 않는다
     * @param path 받은 경로. 끝의 / 는 없는 것으로 본다
     * @param normalizedPath path 를 정규화한 경로
     * @return 상위 폴더의 실제 경로에 마지막 이름을 붙인 것. 마지막 이름이 . 이나 .. 이면 normalizedPath.
     *         상위 폴더를 정규화할 수 없으면 nullopt
     */
    static std::optional<std::string> entryPath(const std::string& path, const std::string& normalizedPath);

    /**
     * @brief 막는 규칙을 비교할 때 쓰는 키. 파일 시스템이 같은 이름으로 보는 표기를 하나로 모은다
     * @param normalizedPath 정규화된 경로
     * @return macOS: NFD 분해, 대소문자 접기, NFC 결합. Windows: 대소문자 접기. 그 밖: 그대로
     * @throws std::runtime_error 인코딩이 잘못되어 키를 만들 수 없을 때 (normalizePath 가 돌려준 경로에서는 나지 않는다)
     */
    static std::string comparisonKey(const std::string& normalizedPath);

    /**
     * @brief 경로가 블랙리스트에 있는지 확인
     * @param key 확인할 경로의 비교용 키
     * @return 블랙리스트 포함 여부
     */
    static bool isBlacklisted(const std::string& key);

    /**
     * @brief 경로가 화이트리스트에 있는지 확인
     * @param normalizedPath 정규화된 경로
     * @return 화이트리스트 포함 여부
     */
    static bool isWhitelisted(const std::string& normalizedPath);

    /**
     * @brief 경로가 읽기 전용인지 확인
     * @param key 확인할 경로의 비교용 키
     * @return 읽기 전용 여부
     */
    static bool isReadOnly(const std::string& key);

    /**
     * @brief UNTRUSTED 모드에서 민감한 경로 확인
     * @param normalizedPath 정규화된 경로
     * @return 민감한 경로 여부
     */
    static bool isSensitivePath(const std::string& normalizedPath);

    /**
     * @brief 경로가 prefix 자체이거나 그 아래에 있는지 확인 (디렉토리 매칭용)
     * @param path 확인할 경로
     * @param prefix 접두사. 끝의 / 는 있어도 없어도 같다
     * @return 접두사 일치 여부
     */
    static bool pathStartsWith(const std::string& path, const std::string& prefix);

    // 전역 상태
    static SecurityMode currentMode_;
    static std::unordered_set<std::string> whitelist_;
    static std::unordered_set<std::string> blacklist_;      ///< 비교용 키로 저장한다
    static std::unordered_set<std::string> readOnlyPaths_;  ///< 비교용 키로 저장한다
    static bool allBlocked_;   ///< 모든 파일 접근 차단 상태. reset() 이 false 로 되돌린다
    static bool allReadOnly_;  ///< 모든 파일 읽기 전용 상태. reset() 이 false 로 되돌린다
    static bool failClosed_;  ///< 막을 경로를 정규화하지 못했다. reset() 이 false 로 되돌린다
};

} // namespace security
} // namespace kingsejong
