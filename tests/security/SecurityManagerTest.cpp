/**
 * @file SecurityManagerTest.cpp
 * @brief SecurityManager 테스트
 * @author KingSejong Team
 * @date 2025-11-16
 */

#include <gtest/gtest.h>
#include "security/SecurityManager.h"
#include <filesystem>

using namespace kingsejong::security;
namespace fs = std::filesystem;

class SecurityManagerTest : public ::testing::Test {
protected:
    void SetUp() override {
        // 각 테스트 전에 SecurityManager 리셋
        SecurityManager::reset();
    }

    void TearDown() override {
        // 테스트 후 정리
        SecurityManager::reset();
    }
};

// ============================================================================
// 기본 모드 테스트
// ============================================================================

TEST_F(SecurityManagerTest, ShouldDefaultToTrustedMode) {
    EXPECT_EQ(SecurityManager::getMode(), SecurityMode::TRUSTED);
}

TEST_F(SecurityManagerTest, ShouldSetSecurityMode) {
    SecurityManager::setMode(SecurityMode::SANDBOX);
    EXPECT_EQ(SecurityManager::getMode(), SecurityMode::SANDBOX);

    SecurityManager::setMode(SecurityMode::UNTRUSTED);
    EXPECT_EQ(SecurityManager::getMode(), SecurityMode::UNTRUSTED);

    SecurityManager::setMode(SecurityMode::TRUSTED);
    EXPECT_EQ(SecurityManager::getMode(), SecurityMode::TRUSTED);
}

// ============================================================================
// TRUSTED 모드 테스트
// ============================================================================

TEST_F(SecurityManagerTest, TrustedModeShouldAllowAllFileAccess) {
    SecurityManager::setMode(SecurityMode::TRUSTED);

    // 어떤 파일 경로든 허용되어야 함
    EXPECT_TRUE(SecurityManager::checkFileAccess("/etc/passwd", FileOperation::READ));
    EXPECT_TRUE(SecurityManager::checkFileAccess("/tmp/test.txt", FileOperation::WRITE));
    EXPECT_TRUE(SecurityManager::checkFileAccess("/home/user/secret.dat", FileOperation::DELETE));
}

// ============================================================================
// SANDBOX 모드 - 기본 경로 제한
// ============================================================================

TEST_F(SecurityManagerTest, SandboxModeShouldDenyUnauthorizedAccess) {
    SecurityManager::setMode(SecurityMode::SANDBOX);

    // 허용되지 않은 경로는 거부되어야 함
    EXPECT_FALSE(SecurityManager::checkFileAccess("/etc/passwd", FileOperation::READ));
    EXPECT_FALSE(SecurityManager::checkFileAccess("/home/user/file.txt", FileOperation::WRITE));
}

TEST_F(SecurityManagerTest, SandboxModeShouldAllowWhitelistedPath) {
    SecurityManager::setMode(SecurityMode::SANDBOX);
    SecurityManager::allowPath("/tmp/safe/");

    // 화이트리스트에 있는 경로는 허용
    EXPECT_TRUE(SecurityManager::checkFileAccess("/tmp/safe/test.txt", FileOperation::READ));
    EXPECT_TRUE(SecurityManager::checkFileAccess("/tmp/safe/data.json", FileOperation::WRITE));

    // 화이트리스트 외부는 거부
    EXPECT_FALSE(SecurityManager::checkFileAccess("/tmp/other/file.txt", FileOperation::READ));
    EXPECT_FALSE(SecurityManager::checkFileAccess("/etc/passwd", FileOperation::READ));
}

TEST_F(SecurityManagerTest, ShouldAllowMultipleWhitelistedPaths) {
    SecurityManager::setMode(SecurityMode::SANDBOX);
    SecurityManager::allowPath("/tmp/safe/");
    SecurityManager::allowPath("/home/user/allowed/");

    EXPECT_TRUE(SecurityManager::checkFileAccess("/tmp/safe/file1.txt", FileOperation::READ));
    EXPECT_TRUE(SecurityManager::checkFileAccess("/home/user/allowed/file2.txt", FileOperation::WRITE));

    // 허용되지 않은 경로는 여전히 거부
    EXPECT_FALSE(SecurityManager::checkFileAccess("/home/user/other/file.txt", FileOperation::READ));
}

// ============================================================================
// 블랙리스트 테스트
// ============================================================================

TEST_F(SecurityManagerTest, ShouldBlockBlacklistedPath) {
    SecurityManager::setMode(SecurityMode::TRUSTED);
    SecurityManager::blockPath("/etc/");

    // 블랙리스트 경로는 거부
    EXPECT_FALSE(SecurityManager::checkFileAccess("/etc/passwd", FileOperation::READ));
    EXPECT_FALSE(SecurityManager::checkFileAccess("/etc/shadow", FileOperation::READ));

    // 블랙리스트 외부는 허용
    EXPECT_TRUE(SecurityManager::checkFileAccess("/tmp/file.txt", FileOperation::WRITE));
}

TEST_F(SecurityManagerTest, BlacklistShouldOverrideWhitelist) {
    SecurityManager::setMode(SecurityMode::SANDBOX);
    SecurityManager::allowPath("/tmp/");
    SecurityManager::blockPath("/tmp/dangerous/");

    // 화이트리스트에 있지만 블랙리스트에도 있으면 거부
    EXPECT_FALSE(SecurityManager::checkFileAccess("/tmp/dangerous/bad.txt", FileOperation::READ));

    // 화이트리스트에만 있으면 허용
    EXPECT_TRUE(SecurityManager::checkFileAccess("/tmp/safe.txt", FileOperation::WRITE));
}

// ============================================================================
// 파일 작업 타입별 제한
// ============================================================================

TEST_F(SecurityManagerTest, ShouldAllowReadOnlyInReadOnlyMode) {
    SecurityManager::setMode(SecurityMode::SANDBOX);
    SecurityManager::allowPath("/tmp/data/");
    SecurityManager::setReadOnly("/tmp/data/");

    // READ는 허용
    EXPECT_TRUE(SecurityManager::checkFileAccess("/tmp/data/file.txt", FileOperation::READ));

    // WRITE, DELETE는 거부
    EXPECT_FALSE(SecurityManager::checkFileAccess("/tmp/data/file.txt", FileOperation::WRITE));
    EXPECT_FALSE(SecurityManager::checkFileAccess("/tmp/data/file.txt", FileOperation::DELETE));
}

// ============================================================================
// 경로 정규화 테스트
// ============================================================================

TEST_F(SecurityManagerTest, ShouldNormalizePathsWithDotDot) {
    SecurityManager::setMode(SecurityMode::SANDBOX);
    SecurityManager::allowPath("/tmp/safe/");

    // Path traversal 시도 방어
    EXPECT_FALSE(SecurityManager::checkFileAccess("/tmp/safe/../etc/passwd", FileOperation::READ));
    EXPECT_FALSE(SecurityManager::checkFileAccess("/tmp/safe/../../etc/passwd", FileOperation::READ));
}

TEST_F(SecurityManagerTest, ShouldNormalizeRelativePaths) {
    SecurityManager::setMode(SecurityMode::SANDBOX);

    // 현재 작업 디렉토리를 허용
    std::string cwd = fs::current_path().string();
    SecurityManager::allowPath(cwd + "/");

    // 상대 경로도 정규화되어야 함
    EXPECT_TRUE(SecurityManager::checkFileAccess("./test.txt", FileOperation::READ));
    EXPECT_TRUE(SecurityManager::checkFileAccess("subdir/file.txt", FileOperation::READ));
}

// ============================================================================
// UNTRUSTED 모드 테스트
// ============================================================================

TEST_F(SecurityManagerTest, UntrustedModeShouldBlockSensitivePaths) {
    SecurityManager::setMode(SecurityMode::UNTRUSTED);

    // 민감한 경로는 거부
    EXPECT_FALSE(SecurityManager::checkFileAccess("/etc/passwd", FileOperation::READ));
    EXPECT_FALSE(SecurityManager::checkFileAccess("/etc/shadow", FileOperation::READ));
    EXPECT_FALSE(SecurityManager::checkFileAccess("/root/file.txt", FileOperation::READ));

    // /tmp는 허용
    EXPECT_TRUE(SecurityManager::checkFileAccess("/tmp/file.txt", FileOperation::READ));
    EXPECT_TRUE(SecurityManager::checkFileAccess("/tmp/file.txt", FileOperation::WRITE));
}

// ============================================================================
// 리셋 테스트
// ============================================================================

TEST_F(SecurityManagerTest, ResetShouldClearAllSettings) {
    SecurityManager::setMode(SecurityMode::SANDBOX);
    SecurityManager::allowPath("/tmp/safe/");
    SecurityManager::blockPath("/etc/");

    SecurityManager::reset();

    // TRUSTED 모드로 돌아가야 함
    EXPECT_EQ(SecurityManager::getMode(), SecurityMode::TRUSTED);

    // 모든 경로가 허용되어야 함
    EXPECT_TRUE(SecurityManager::checkFileAccess("/etc/passwd", FileOperation::READ));
    EXPECT_TRUE(SecurityManager::checkFileAccess("/tmp/file.txt", FileOperation::WRITE));
}

// ============================================================================
// 에러 케이스
// ============================================================================

TEST_F(SecurityManagerTest, ShouldHandleEmptyPath) {
    SecurityManager::setMode(SecurityMode::SANDBOX);

    EXPECT_FALSE(SecurityManager::checkFileAccess("", FileOperation::READ));
}

TEST_F(SecurityManagerTest, ShouldHandleInvalidPath) {
    SecurityManager::setMode(SecurityMode::SANDBOX);

    // NUL 이 든 경로도 예외 없이 거부한다. 길이를 주지 않으면 리터럴이 NUL 앞에서 잘린다
    const std::string path("/invalid\0path", 13);
    EXPECT_FALSE(SecurityManager::checkFileAccess(path, FileOperation::READ));
}

// ============================================================================
// 실제 사용 시나리오
// ============================================================================

TEST_F(SecurityManagerTest, ScenarioWebApplicationSandbox) {
    // 웹 애플리케이션 시나리오: /var/www/uploads만 허용
    SecurityManager::setMode(SecurityMode::SANDBOX);
    SecurityManager::allowPath("/var/www/uploads/");

    // 업로드 디렉토리는 허용
    EXPECT_TRUE(SecurityManager::checkFileAccess("/var/www/uploads/image.jpg", FileOperation::WRITE));

    // 시스템 파일은 거부
    EXPECT_FALSE(SecurityManager::checkFileAccess("/etc/passwd", FileOperation::READ));
    EXPECT_FALSE(SecurityManager::checkFileAccess("/var/www/html/index.php", FileOperation::WRITE));
}

TEST_F(SecurityManagerTest, ScenarioDataProcessingPipeline) {
    // 데이터 처리 파이프라인: 읽기만 허용, 특정 출력 디렉토리만 쓰기 허용
    SecurityManager::setMode(SecurityMode::SANDBOX);
    SecurityManager::allowPath("/data/input/");
    SecurityManager::setReadOnly("/data/input/");
    SecurityManager::allowPath("/data/output/");

    // 입력 데이터 읽기 허용
    EXPECT_TRUE(SecurityManager::checkFileAccess("/data/input/data.csv", FileOperation::READ));

    // 입력 데이터 쓰기 거부
    EXPECT_FALSE(SecurityManager::checkFileAccess("/data/input/data.csv", FileOperation::WRITE));

    // 출력 데이터 쓰기 허용
    EXPECT_TRUE(SecurityManager::checkFileAccess("/data/output/result.json", FileOperation::WRITE));
}

// ============================================================================
// Windows 경로 문자열 판별 (플랫폼 무관 단위 시험)
// ============================================================================

TEST_F(SecurityManagerTest, StripWindowsStreamsRemovesStreamFromEveryComponent) {
    EXPECT_EQ(SecurityManager::stripWindowsStreams("C:/out/canary.txt:ads"), "C:/out/canary.txt");
    EXPECT_EQ(SecurityManager::stripWindowsStreams("C:\\out\\canary.txt:ads"), "C:\\out\\canary.txt");
    EXPECT_EQ(SecurityManager::stripWindowsStreams("C:/out/canary.txt::$DATA"), "C:/out/canary.txt");
    EXPECT_EQ(SecurityManager::stripWindowsStreams("C:/out/canary.txt:ads:$DATA"), "C:/out/canary.txt");
    EXPECT_EQ(SecurityManager::stripWindowsStreams("C:/out::$INDEX_ALLOCATION/canary.txt"), "C:/out/canary.txt");
    EXPECT_EQ(SecurityManager::stripWindowsStreams("C:\\out::$INDEX_ALLOCATION\\canary.txt::$DATA"),
              "C:\\out\\canary.txt");
    EXPECT_EQ(SecurityManager::stripWindowsStreams("C:/a:s1/b:s2/c:s3/"), "C:/a/b/c/");

    // 드라이브 상대 경로와 드라이브 자체의 콜론은 유지한다
    EXPECT_EQ(SecurityManager::stripWindowsStreams("C:foo:ads"), "C:foo");
    EXPECT_EQ(SecurityManager::stripWindowsStreams("C:..\\out:s\\canary.txt:ads"), "C:..\\out\\canary.txt");
    EXPECT_EQ(SecurityManager::stripWindowsStreams("C:"), "C:");
    EXPECT_EQ(SecurityManager::stripWindowsStreams("C::ads"), "C:");
    EXPECT_EQ(SecurityManager::stripWindowsStreams("c:\\out\\canary.txt"), "c:\\out\\canary.txt");

    // \\?\C: 와 \\.\C: 접두의 드라이브 콜론은 유지하고 그 뒤 구성 요소의 스트림만 뗀다
    EXPECT_EQ(SecurityManager::stripWindowsStreams("\\\\?\\C:\\out:s\\canary.txt:ads"), "\\\\?\\C:\\out\\canary.txt");
    EXPECT_EQ(SecurityManager::stripWindowsStreams("\\\\.\\C:\\out\\canary.txt::$DATA"), "\\\\.\\C:\\out\\canary.txt");
    EXPECT_EQ(SecurityManager::stripWindowsStreams("//?/C:/out/canary.txt:ads"), "//?/C:/out/canary.txt");

    // UNC, \\?\UNC, 볼륨 GUID, GLOBALROOT
    EXPECT_EQ(SecurityManager::stripWindowsStreams("\\\\localhost\\C$\\out:s\\canary.txt:ads"),
              "\\\\localhost\\C$\\out\\canary.txt");
    EXPECT_EQ(SecurityManager::stripWindowsStreams("\\\\?\\UNC\\localhost\\C$\\out:s\\canary.txt:ads"),
              "\\\\?\\UNC\\localhost\\C$\\out\\canary.txt");
    EXPECT_EQ(
        SecurityManager::stripWindowsStreams(
            "\\\\?\\Volume{01234567-89ab-cdef-0123-456789abcdef}\\out:s\\canary.txt:ads"),
        "\\\\?\\Volume{01234567-89ab-cdef-0123-456789abcdef}\\out\\canary.txt");
    EXPECT_EQ(SecurityManager::stripWindowsStreams("\\\\?\\GLOBALROOT\\Device\\HarddiskVolume1\\out\\canary.txt:ads"),
              "\\\\?\\GLOBALROOT\\Device\\HarddiskVolume1\\out\\canary.txt");

    // 상대 경로와 콜론으로 시작하는 구성 요소, 빈 문자열
    EXPECT_EQ(SecurityManager::stripWindowsStreams("out/canary.txt:ads"), "out/canary.txt");
    EXPECT_EQ(SecurityManager::stripWindowsStreams("C:/out/:ads"), "C:/out/");
    EXPECT_EQ(SecurityManager::stripWindowsStreams(":memory:"), "");
    EXPECT_EQ(SecurityManager::stripWindowsStreams(""), "");
}

TEST_F(SecurityManagerTest, HasWindowsDriveRootMatchesOnlyDriveLetterSlash) {
    EXPECT_TRUE(SecurityManager::hasWindowsDriveRoot("C:/"));
    EXPECT_TRUE(SecurityManager::hasWindowsDriveRoot("c:/"));
    EXPECT_TRUE(SecurityManager::hasWindowsDriveRoot("D:/out/canary.txt"));
    EXPECT_TRUE(SecurityManager::hasWindowsDriveRoot("Z:/a"));

    EXPECT_FALSE(SecurityManager::hasWindowsDriveRoot(""));
    EXPECT_FALSE(SecurityManager::hasWindowsDriveRoot("C:"));
    EXPECT_FALSE(SecurityManager::hasWindowsDriveRoot("C:foo/bar"));
    EXPECT_FALSE(SecurityManager::hasWindowsDriveRoot("C:\\out\\canary.txt"));
    EXPECT_FALSE(SecurityManager::hasWindowsDriveRoot("1:/out/canary.txt"));
    EXPECT_FALSE(SecurityManager::hasWindowsDriveRoot("//localhost/C$/out/canary.txt"));
    EXPECT_FALSE(SecurityManager::hasWindowsDriveRoot("//server/share/file.txt"));
    EXPECT_FALSE(SecurityManager::hasWindowsDriveRoot("//./PhysicalDrive0"));
    EXPECT_FALSE(SecurityManager::hasWindowsDriveRoot("//./C:"));
    EXPECT_FALSE(SecurityManager::hasWindowsDriveRoot("//./C:/out"));
    EXPECT_FALSE(SecurityManager::hasWindowsDriveRoot("//?/C:/out"));
    EXPECT_FALSE(SecurityManager::hasWindowsDriveRoot("//?/UNC/localhost/C$/out"));
    EXPECT_FALSE(SecurityManager::hasWindowsDriveRoot("//?/Volume{01234567-89ab-cdef-0123-456789abcdef}/out"));
    EXPECT_FALSE(SecurityManager::hasWindowsDriveRoot("//?/GLOBALROOT/Device/HarddiskVolume1/out"));
    EXPECT_FALSE(SecurityManager::hasWindowsDriveRoot("/etc/passwd"));
    EXPECT_FALSE(SecurityManager::hasWindowsDriveRoot("relative/path"));
}

TEST_F(SecurityManagerTest, IsWindowsVerbatimPathMatchesOnlyExactPrefix) {
    EXPECT_TRUE(SecurityManager::isWindowsVerbatimPath("\\\\?\\C:\\out\\report.txt."));
    EXPECT_TRUE(SecurityManager::isWindowsVerbatimPath("\\\\?\\UNC\\localhost\\C$\\out"));
    EXPECT_TRUE(SecurityManager::isWindowsVerbatimPath("\\\\?\\Volume{01234567-89ab-cdef-0123-456789abcdef}\\out"));

    EXPECT_FALSE(SecurityManager::isWindowsVerbatimPath(""));
    EXPECT_FALSE(SecurityManager::isWindowsVerbatimPath("\\\\?"));
    EXPECT_FALSE(SecurityManager::isWindowsVerbatimPath("//?/C:/out/report.txt."));
    EXPECT_FALSE(SecurityManager::isWindowsVerbatimPath("\\\\.\\C:\\out\\report.txt."));
    EXPECT_FALSE(SecurityManager::isWindowsVerbatimPath("\\\\localhost\\C$\\out"));
    EXPECT_FALSE(SecurityManager::isWindowsVerbatimPath("C:\\out\\report.txt."));
}

TEST_F(SecurityManagerTest, TranslateNtObjectPrefixConvertsOnlyLeadingPrefix) {
    EXPECT_EQ(SecurityManager::translateNtObjectPrefix("\\??\\C:\\dir\\out\\newdir"),
              "\\\\?\\C:\\dir\\out\\newdir");
    EXPECT_EQ(SecurityManager::translateNtObjectPrefix("\\??\\Volume{01234567-89ab-cdef-0123-456789abcdef}\\out"),
              "\\\\?\\Volume{01234567-89ab-cdef-0123-456789abcdef}\\out");
    EXPECT_EQ(SecurityManager::translateNtObjectPrefix("\\??\\UNC\\server\\share\\out"),
              "\\\\?\\UNC\\server\\share\\out");

    EXPECT_EQ(SecurityManager::translateNtObjectPrefix("C:\\dir\\out\\newdir"), "C:\\dir\\out\\newdir");
    EXPECT_EQ(SecurityManager::translateNtObjectPrefix("../out/newdir"), "../out/newdir");
    EXPECT_EQ(SecurityManager::translateNtObjectPrefix("\\\\?\\C:\\dir\\out"), "\\\\?\\C:\\dir\\out");
    EXPECT_EQ(SecurityManager::translateNtObjectPrefix(""), "");
}

TEST_F(SecurityManagerTest, HasVerbatimUnnormalizedSyntaxDetectsMismatches) {
    // 일반 경로와 구성 요소가 깨끗한 \\?\ 경로는 불일치가 없다
    EXPECT_FALSE(SecurityManager::hasVerbatimUnnormalizedSyntax("C:\\dir\\box\\ok.txt."));
    EXPECT_FALSE(SecurityManager::hasVerbatimUnnormalizedSyntax("\\\\?\\C:\\dir\\box\\ok.txt"));
    EXPECT_FALSE(SecurityManager::hasVerbatimUnnormalizedSyntax("\\\\?\\c:\\dir\\box\\ok.txt"));
    EXPECT_FALSE(SecurityManager::hasVerbatimUnnormalizedSyntax("\\\\?\\C:\\"));
    EXPECT_FALSE(SecurityManager::hasVerbatimUnnormalizedSyntax("\\\\?\\C:\\dir\\box\\"));
    EXPECT_FALSE(SecurityManager::hasVerbatimUnnormalizedSyntax("\\\\?\\C:\\dir\\box\\ok.txt:ads"));
    EXPECT_FALSE(SecurityManager::hasVerbatimUnnormalizedSyntax(
        "\\\\?\\Volume{01234567-89ab-cdef-0123-456789abcdef}\\out\\canary.txt"));
    EXPECT_FALSE(SecurityManager::hasVerbatimUnnormalizedSyntax("\\\\?\\UNC\\localhost\\C$\\out\\canary.txt"));

    // 끝 점·공백, 스트림 뒤 끝 점, 중간 끝 점·공백, .·.., /, \\ 는 불일치로 판정한다
    EXPECT_TRUE(SecurityManager::hasVerbatimUnnormalizedSyntax("\\\\?\\"));
    EXPECT_TRUE(SecurityManager::hasVerbatimUnnormalizedSyntax("\\\\?\\\\"));
    EXPECT_TRUE(SecurityManager::hasVerbatimUnnormalizedSyntax("\\\\?\\C:\\\\"));
    EXPECT_TRUE(SecurityManager::hasVerbatimUnnormalizedSyntax("\\\\?\\C:\\dir\\box\\ok.txt."));
    EXPECT_TRUE(SecurityManager::hasVerbatimUnnormalizedSyntax("\\\\?\\C:\\dir\\box\\ok.txt "));
    EXPECT_TRUE(SecurityManager::hasVerbatimUnnormalizedSyntax("\\\\?\\C:\\dir\\box\\ok.txt.:ads"));
    EXPECT_TRUE(SecurityManager::hasVerbatimUnnormalizedSyntax("\\\\?\\C:\\dir\\box\\mid.\\ok.txt"));
    EXPECT_TRUE(SecurityManager::hasVerbatimUnnormalizedSyntax("\\\\?\\C:\\dir\\box\\mid \\ok.txt"));
    EXPECT_TRUE(SecurityManager::hasVerbatimUnnormalizedSyntax("\\\\?\\C:\\dir\\box\\.\\ok.txt"));
    EXPECT_TRUE(SecurityManager::hasVerbatimUnnormalizedSyntax("\\\\?\\C:\\dir\\box\\sub\\..\\ok.txt"));
    EXPECT_TRUE(SecurityManager::hasVerbatimUnnormalizedSyntax("\\\\?\\C:\\dir\\box/ok.txt"));
    EXPECT_TRUE(SecurityManager::hasVerbatimUnnormalizedSyntax("\\\\?\\C:/dir/box/ok.txt"));
    EXPECT_TRUE(SecurityManager::hasVerbatimUnnormalizedSyntax("\\\\?\\C:\\dir\\\\box\\ok.txt"));
    EXPECT_TRUE(SecurityManager::hasVerbatimUnnormalizedSyntax("\\\\?\\C:\\dir\\box\\\\"));
    EXPECT_TRUE(SecurityManager::hasVerbatimUnnormalizedSyntax(
        "\\\\?\\Volume{01234567-89ab-cdef-0123-456789abcdef}\\box\\ok.txt."));
    EXPECT_TRUE(SecurityManager::hasVerbatimUnnormalizedSyntax("\\\\?\\UNC\\localhost\\C$\\box\\ok.txt."));
}

TEST_F(SecurityManagerTest, VerbatimDrivePathsMatchChecksDriveAndComponents) {
    EXPECT_TRUE(SecurityManager::verbatimDrivePathsMatch("\\\\?\\C:\\dir\\box\\ok.txt", "C:/dir/box/ok.txt"));
    EXPECT_TRUE(SecurityManager::verbatimDrivePathsMatch("\\\\?\\c:\\dir\\box\\ok.txt", "C:/dir/box/ok.txt"));
    EXPECT_TRUE(SecurityManager::verbatimDrivePathsMatch("\\\\?\\C:\\dir\\box\\", "C:/dir/box"));
    EXPECT_TRUE(SecurityManager::verbatimDrivePathsMatch("\\\\?\\C:\\", "C:/"));
    EXPECT_TRUE(SecurityManager::verbatimDrivePathsMatch("\\\\?\\C:\\dir\\box\\ok.txt:ads", "C:/dir/box/ok.txt"));

    EXPECT_FALSE(SecurityManager::verbatimDrivePathsMatch("\\\\?\\C:\\dir\\box\\ok.txt.", "C:/dir/box/ok.txt"));
    EXPECT_FALSE(SecurityManager::verbatimDrivePathsMatch("\\\\?\\C:\\dir\\box\\ok.txt ", "C:/dir/box/ok.txt"));
    EXPECT_FALSE(SecurityManager::verbatimDrivePathsMatch("\\\\?\\C:\\dir\\box\\NUL", "//./NUL"));
    EXPECT_FALSE(SecurityManager::verbatimDrivePathsMatch("\\\\?\\C:\\dir\\box\\sub\\..\\ok.txt", "C:/dir/box/ok.txt"));
    EXPECT_FALSE(SecurityManager::verbatimDrivePathsMatch("\\\\?\\C:\\dir\\box/ok.txt", "C:/dir/box/ok.txt"));
    EXPECT_FALSE(SecurityManager::verbatimDrivePathsMatch("\\\\?\\D:\\dir\\box\\ok.txt", "C:/dir/box/ok.txt"));
}

TEST_F(SecurityManagerTest, WindowsPathInterpretationsAgreeChecksAllViews) {
    // 접두·구분자·드라이브 대소문자·단일 끝 슬래시만 다르면 같은 경로로 본다
    EXPECT_TRUE(SecurityManager::windowsPathInterpretationsAgree("C:/dir/box/ok.txt", "C:/dir/box/ok.txt"));
    EXPECT_TRUE(SecurityManager::windowsPathInterpretationsAgree("C:\\dir\\box\\ok.txt", "c:/dir/box/ok.txt"));
    EXPECT_TRUE(SecurityManager::windowsPathInterpretationsAgree("C:/dir/box/", "C:/dir/box"));
    EXPECT_TRUE(SecurityManager::windowsPathInterpretationsAgree("C:/", "c:/"));
    EXPECT_TRUE(SecurityManager::windowsPathInterpretationsAgree("\\\\?\\C:\\", "C:/", "C:/"));
    EXPECT_TRUE(SecurityManager::windowsPathInterpretationsAgree(
        "\\\\?\\C:\\dir\\box\\ok.txt", "C:/dir/box/ok.txt", "C:/dir/box/ok.txt"));
    EXPECT_TRUE(SecurityManager::windowsPathInterpretationsAgree(
        "\\\\.\\C:\\dir\\box\\ok.txt", "C:/dir/box/ok.txt", "C:/dir/box/ok.txt"));
    EXPECT_TRUE(SecurityManager::windowsPathInterpretationsAgree(
        "//?/C:/dir/box/ok.txt", "C:/dir/box/ok.txt", "C:/dir/box/ok.txt"));
    EXPECT_TRUE(SecurityManager::windowsPathInterpretationsAgree(
        "//./C:/dir/box/", "C:/dir/box", "C:/dir/box"));
    EXPECT_TRUE(SecurityManager::windowsPathInterpretationsAgree("//./NUL", "//./NUL"));
    EXPECT_TRUE(SecurityManager::windowsPathInterpretationsAgree(
        "//localhost/C$/dir/box/ok.txt", "//localhost/C$/dir/box/ok.txt"));

    // 중간 폴더 끝 공백·끝 점, 끝 슬래시 앞 공백·점, verbatim 끝 점, 예약 장치 불일치, 이중 끝 슬래시는 거부한다
    EXPECT_FALSE(SecurityManager::windowsPathInterpretationsAgree("C:/dir/box /secret.txt", "C:/dir/box/secret.txt"));
    EXPECT_FALSE(SecurityManager::windowsPathInterpretationsAgree("C:/dir/box./secret.txt", "C:/dir/box/secret.txt"));
    EXPECT_FALSE(SecurityManager::windowsPathInterpretationsAgree("C:/dir/box /", "C:/dir/box"));
    EXPECT_FALSE(SecurityManager::windowsPathInterpretationsAgree(
        "//./C:/dir/box /secret.txt", "C:/dir/box/secret.txt", "C:/dir/box /secret.txt"));
    EXPECT_FALSE(SecurityManager::windowsPathInterpretationsAgree(
        "//?/C:/dir/box /secret.txt", "C:/dir/box/secret.txt", "C:/dir/box /secret.txt"));
    EXPECT_FALSE(SecurityManager::windowsPathInterpretationsAgree(
        "//./C:/dir/box /", "C:/dir/box", "C:/dir/box /"));
    EXPECT_FALSE(SecurityManager::windowsPathInterpretationsAgree(
        "\\\\?\\C:\\dir\\box\\ok.txt.", "C:/dir/box/ok.txt", "C:/dir/box/ok.txt"));
    EXPECT_FALSE(SecurityManager::windowsPathInterpretationsAgree(
        "//./C:/dir/box/NUL", "C:/dir/box/NUL", "//./NUL"));
    EXPECT_FALSE(SecurityManager::windowsPathInterpretationsAgree(
        "\\\\?\\C:\\dir\\box\\NUL", "C:/dir/box/NUL", "//./NUL"));
    EXPECT_FALSE(SecurityManager::windowsPathInterpretationsAgree(
        "//localhost/C$/dir/box /secret.txt", "//localhost/C$/dir/box/secret.txt"));
    EXPECT_FALSE(SecurityManager::windowsPathInterpretationsAgree("C:/dir/box//", "C:/dir/box"));
    EXPECT_FALSE(SecurityManager::windowsPathInterpretationsAgree("", "C:/dir/box"));
    EXPECT_FALSE(SecurityManager::windowsPathInterpretationsAgree("C:/dir/box", ""));
}

// ============================================================================
// 전체 금지·전체 읽기 전용 상태 테스트
// ============================================================================

TEST_F(SecurityManagerTest, BlockAllPathsDeniesEveryOperationAndResetsCleanly) {
    EXPECT_FALSE(SecurityManager::hasRestrictions());

    SecurityManager::blockAllPaths();
    EXPECT_TRUE(SecurityManager::hasRestrictions());
    EXPECT_FALSE(SecurityManager::checkFileAccess("/tmp/test.txt", FileOperation::READ));
    EXPECT_FALSE(SecurityManager::checkFileAccess("/tmp/test.txt", FileOperation::WRITE));
    EXPECT_FALSE(SecurityManager::checkFileAccess("/tmp/test.txt", FileOperation::DELETE));

    // SANDBOX 허용 목록이 있어도 전체 금지가 우선한다
    SecurityManager::setMode(SecurityMode::SANDBOX);
    SecurityManager::allowPath("/tmp/safe/");
    EXPECT_FALSE(SecurityManager::checkFileAccess("/tmp/safe/test.txt", FileOperation::READ));
    EXPECT_FALSE(SecurityManager::checkFileAccess("/tmp/safe/test.txt", FileOperation::WRITE));
    EXPECT_FALSE(SecurityManager::checkFileAccess("/tmp/safe/test.txt", FileOperation::DELETE));

    SecurityManager::reset();
    EXPECT_FALSE(SecurityManager::hasRestrictions());
    EXPECT_TRUE(SecurityManager::checkFileAccess("/tmp/test.txt", FileOperation::READ));
    EXPECT_TRUE(SecurityManager::checkFileAccess("/tmp/test.txt", FileOperation::WRITE));
    EXPECT_TRUE(SecurityManager::checkFileAccess("/tmp/test.txt", FileOperation::DELETE));
}

TEST_F(SecurityManagerTest, SetAllReadOnlyDeniesWriteAndDeleteButAllowsRead) {
    EXPECT_FALSE(SecurityManager::hasRestrictions());

    SecurityManager::setAllReadOnly();
    EXPECT_TRUE(SecurityManager::hasRestrictions());
    EXPECT_TRUE(SecurityManager::checkFileAccess("/tmp/test.txt", FileOperation::READ));
    EXPECT_FALSE(SecurityManager::checkFileAccess("/tmp/test.txt", FileOperation::WRITE));
    EXPECT_FALSE(SecurityManager::checkFileAccess("/tmp/test.txt", FileOperation::DELETE));

    // SANDBOX 와 차단 목록이 함께 걸리면 읽기도 그 규칙을 따른다
    SecurityManager::setMode(SecurityMode::SANDBOX);
    SecurityManager::allowPath("/tmp/safe/");
    SecurityManager::blockPath("/tmp/safe/secret.txt");
    EXPECT_TRUE(SecurityManager::checkFileAccess("/tmp/safe/ok.txt", FileOperation::READ));
    EXPECT_FALSE(SecurityManager::checkFileAccess("/tmp/safe/ok.txt", FileOperation::WRITE));
    EXPECT_FALSE(SecurityManager::checkFileAccess("/tmp/safe/ok.txt", FileOperation::DELETE));
    EXPECT_FALSE(SecurityManager::checkFileAccess("/tmp/safe/secret.txt", FileOperation::READ));
    EXPECT_FALSE(SecurityManager::checkFileAccess("/tmp/other.txt", FileOperation::READ));

    SecurityManager::reset();
    EXPECT_FALSE(SecurityManager::hasRestrictions());
    EXPECT_TRUE(SecurityManager::checkFileAccess("/tmp/test.txt", FileOperation::WRITE));
    EXPECT_TRUE(SecurityManager::checkFileAccess("/tmp/test.txt", FileOperation::DELETE));
}
