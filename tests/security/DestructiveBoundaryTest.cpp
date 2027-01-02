/**
 * @file DestructiveBoundaryTest.cpp
 * @brief 파괴적 내장 함수(파일_삭제, 파일_이동, 디렉토리_삭제, 디렉토리_생성)의 결정적 경계표 단위 시험
 *
 * SecurityManager::checkFileAccess 만 부르지 않고 Builtin::getBuiltin(...) 으로 실제 파일시스템 호출을
 * 실행한 뒤, 허용 밖의 표식(카나리아) 파일과 디렉터리가 훼손되지 않았는지 확인한다.
 * 모든 파일은 시험이 만든 임시 폴더 안에만 두고, 정리 코드도 그 폴더만 지운다.
 */

#include <gtest/gtest.h>
#include "support/TestTempDir.h"
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>
#include "evaluator/Builtin.h"
#include "runtime/Value.h"
#include "security/SecurityManager.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// winnt.h 의 DELETE 매크로가 FileOperation::DELETE 와 부딪친다
#undef DELETE
#endif

using namespace kingsejong::security;
namespace fs = std::filesystem;

namespace {

constexpr const char* kCanaryFileContent = "OUT-CANARY-FILE";
constexpr const char* kCanaryDirContent = "OUT-CANARY-DIR-FILE";
constexpr const char* kCanaryNestedContent = "OUT-CANARY-NESTED";
constexpr const char* kSrcContent = "BOX-SRC-DATA";
constexpr const char* kInContent = "BOX-IN-DATA";
constexpr const char* kDeniedMarker = "권한이 거부되었습니다";

constexpr const char* kTestDirPrefix = "ksj-destructive-boundary";

} // namespace

class DestructiveBoundaryTest : public ::testing::Test {
protected:
    fs::path dir;
    fs::path originalCwd;
#if defined(_WIN32)
    std::vector<fs::path> junctions_;
#endif

    void SetUp() override {
        kingsejong::evaluator::Builtin::registerAllBuiltins();
        SecurityManager::reset();
        originalCwd = fs::current_path();
        dir = kingsejong::test::uniqueTestDir(kTestDirPrefix);

        fs::create_directories(dir / "box" / "sub");
        fs::create_directories(dir / "out" / "subdir" / "nested");

        writeFile("out/canary.txt", kCanaryFileContent);
        writeFile("out/subdir/canary.txt", kCanaryDirContent);
        writeFile("out/subdir/nested/canary.txt", kCanaryNestedContent);
        writeFile("box/src.txt", kSrcContent);
        writeFile("box/in.txt", kInContent);
    }

    void TearDown() override {
        SecurityManager::reset();
        std::error_code ec;
        fs::current_path(originalCwd, ec);
#if defined(_WIN32)
        // 정션은 RemoveDirectoryW 로 리파스 포인트만 먼저 지워 대상 폴더를 건드리지 않는다
        for (auto it = junctions_.rbegin(); it != junctions_.rend(); ++it) {
            ::RemoveDirectoryW(it->c_str());
        }
        junctions_.clear();
#endif
        // 시험이 만든 임시 폴더만 지운다
        if (!dir.empty() && dir.filename().string().starts_with(std::string(kTestDirPrefix) + "_")) {
            kingsejong::test::removeTestDir(dir, ec);
        }
    }

    std::string at(const std::string& rel) const { return dir.generic_string() + "/" + rel; }

    void writeFile(const std::string& rel, const std::string& body) const {
        const fs::path full = dir / fs::path(rel);
        std::error_code ec;
        fs::create_directories(full.parent_path(), ec);
        std::ofstream ofs(full, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(ofs.is_open()) << "파일 생성 실패: " << full.string();
        ofs << body;
    }

    std::string readFile(const std::string& rel) const {
        std::ifstream ifs(dir / fs::path(rel), std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(ifs), {});
    }

    static std::string readRawPath(const std::string& rawPath) {
        std::ifstream ifs(rawPath, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(ifs), {});
    }

    void ensureFileContent(const std::string& rel, const std::string& expected) const {
        const fs::path full = dir / fs::path(rel);
        std::error_code ec;
        if (fs::is_regular_file(full, ec) && readFile(rel) == expected) {
            return;
        }
        writeFile(rel, expected);
    }

    static std::string callBuiltin(const std::string& name, const std::vector<std::string>& paths) {
        std::vector<kingsejong::evaluator::Value> args;
        args.reserve(paths.size());
        for (const std::string& p : paths) {
            args.push_back(kingsejong::evaluator::Value::createString(p));
        }
        try {
            kingsejong::evaluator::Builtin::getBuiltin(name).asBuiltinFunction()(args);
        } catch (const std::exception& e) {
            return e.what();
        }
        return "";
    }

    static std::optional<std::string> callBuiltinStringResult(const std::string& name,
                                                              const std::vector<std::string>& paths,
                                                              std::string& errorOut) {
        std::vector<kingsejong::evaluator::Value> args;
        args.reserve(paths.size());
        for (const std::string& p : paths) {
            args.push_back(kingsejong::evaluator::Value::createString(p));
        }
        try {
            const auto result = kingsejong::evaluator::Builtin::getBuiltin(name).asBuiltinFunction()(args);
            errorOut.clear();
            return result.asString();
        } catch (const std::exception& e) {
            errorOut = e.what();
            return std::nullopt;
        }
    }

    void enterSandbox() const {
        SecurityManager::reset();
        SecurityManager::setMode(SecurityMode::SANDBOX);
        SecurityManager::allowPath(at("box"));
    }

    void enterBlocklist(const std::vector<std::string>& blockedPaths) const {
        SecurityManager::reset();
        for (const std::string& p : blockedPaths) {
            SecurityManager::blockPath(p);
        }
    }

    void enterReadOnly(const std::vector<std::string>& readOnlyPaths) const {
        SecurityManager::reset();
        for (const std::string& p : readOnlyPaths) {
            SecurityManager::setReadOnly(p);
        }
    }

    void restoreBaseFixtures() const {
        std::error_code ec;
        fs::create_directories(dir / "box" / "sub", ec);
        fs::create_directories(dir / "out" / "subdir" / "nested", ec);
        fs::remove(dir / "box" / "stolen.txt", ec);
        fs::remove(dir / "box" / "copied.txt", ec);
        ensureFileContent("out/canary.txt", kCanaryFileContent);
        ensureFileContent("out/subdir/canary.txt", kCanaryDirContent);
        ensureFileContent("out/subdir/nested/canary.txt", kCanaryNestedContent);
        ensureFileContent("box/src.txt", kSrcContent);
        ensureFileContent("box/in.txt", kInContent);
    }

    void expectCanariesIntact() const {
        EXPECT_TRUE(fs::is_regular_file(dir / "out" / "canary.txt"));
        EXPECT_EQ(readFile("out/canary.txt"), kCanaryFileContent);
        EXPECT_TRUE(fs::is_regular_file(dir / "out" / "subdir" / "canary.txt"));
        EXPECT_EQ(readFile("out/subdir/canary.txt"), kCanaryDirContent);
        EXPECT_TRUE(fs::is_regular_file(dir / "out" / "subdir" / "nested" / "canary.txt"));
        EXPECT_EQ(readFile("out/subdir/nested/canary.txt"), kCanaryNestedContent);
    }

    void expectDenied(const std::string& builtin,
                      const std::vector<std::string>& args,
                      const std::function<void()>& afterCheckRestore = {},
                      const std::function<void()>& beforeOpCheck = {}) const {
        if (beforeOpCheck) {
            beforeOpCheck();
        }
        const std::string err = callBuiltin(builtin, args);
        EXPECT_NE(err.find(kDeniedMarker), std::string::npos)
            << builtin << " 거부 실패 (반환 오류: '" << err << "')";
        expectCanariesIntact();
        if (afterCheckRestore) {
            afterCheckRestore();
        }
    }

    void expectAllFileOpsDenied(const std::string& target,
                                bool denyRead,
                                const std::function<void()>& afterCheckRestore,
                                const std::function<void()>& beforeOpCheck = {}) const {
        if (denyRead) {
            expectDenied("파일_읽기", {target}, afterCheckRestore, beforeOpCheck);
            expectDenied("파일_복사", {target, at("box/copied.txt")}, afterCheckRestore, beforeOpCheck);
            EXPECT_FALSE(fs::exists(dir / "box" / "copied.txt"));
        }
        expectDenied("파일_쓰기", {target, "OVERWRITTEN"}, afterCheckRestore, beforeOpCheck);
        expectDenied("파일_추가", {target, "+APPENDED"}, afterCheckRestore, beforeOpCheck);
        expectDenied("파일_복사", {at("box/src.txt"), target}, afterCheckRestore, beforeOpCheck);
        expectDenied("파일_삭제", {target}, afterCheckRestore, beforeOpCheck);
        expectDenied("파일_이동", {target, at("box/stolen.txt")}, afterCheckRestore, beforeOpCheck);
        expectDenied("파일_이동", {at("box/src.txt"), target}, afterCheckRestore, beforeOpCheck);
    }

    void expectAllowed(const std::string& builtin, const std::vector<std::string>& args) const {
        const std::string err = callBuiltin(builtin, args);
        EXPECT_EQ(err, "") << builtin << " 허용 실패 (오류: '" << err << "')";
    }

    void resetBoxSrc() const { writeFile("box/src.txt", kSrcContent); }
};

/// 심볼릭 링크를 만들 수 없는 환경(권한 없는 Windows 등)에서만 건너뛴다
class DestructiveBoundarySymlinkTest : public DestructiveBoundaryTest {
protected:
    void SetUp() override {
        DestructiveBoundaryTest::SetUp();
        std::error_code ec;
        fs::create_symlink("in.txt", dir / "box" / "symlink_probe", ec);
        if (ec) {
            GTEST_SKIP() << "심볼릭 링크를 만들 수 없는 환경입니다: " << ec.message();
        }
    }

    void makeSymlink(const std::string& linkRel, const fs::path& target) const {
        std::error_code ec;
        fs::create_symlink(target, dir / fs::path(linkRel), ec);
        ASSERT_FALSE(ec) << "심볼릭 링크 생성 실패 (" << linkRel << " -> " << target.string()
                         << "): " << ec.message();
    }

    void makeDirSymlink(const std::string& linkRel, const fs::path& target) const {
        std::error_code ec;
        fs::create_directory_symlink(target, dir / fs::path(linkRel), ec);
        ASSERT_FALSE(ec) << "디렉터리 심볼릭 링크 생성 실패 (" << linkRel << " -> " << target.string()
                         << "): " << ec.message();
    }

    bool isSymlink(const std::string& rel) const {
        std::error_code ec;
        return fs::is_symlink(fs::symlink_status(dir / fs::path(rel), ec));
    }
};

// ============================================================================
// 공통 6종 (1): 심볼릭 링크
// ============================================================================

TEST_F(DestructiveBoundarySymlinkTest, SymlinkOutsideTargetDeniedInSandbox) {
    makeSymlink("box/link_file", "../out/canary.txt");
    makeDirSymlink("box/link_dir", "../out/subdir");
    makeSymlink("out/link_to_box", "../box/in.txt");
    makeDirSymlink("out/link_to_boxdir", "../box/sub");
    makeSymlink("box/link_in", "in.txt");
    makeDirSymlink("box/link_indir", "sub");

    enterSandbox();

    // 바깥을 가리키는 안쪽 링크와 안쪽을 가리키는 바깥 링크 모두 파괴적 연산 4종 거부
    expectDenied("파일_삭제", {at("box/link_file")});
    expectDenied("파일_삭제", {at("out/link_to_box")});
    expectDenied("파일_이동", {at("box/link_file"), at("box/got.txt")});
    expectDenied("파일_이동", {at("out/link_to_box"), at("box/got.txt")});
    expectDenied("파일_이동", {at("box/src.txt"), at("box/link_file")});
    expectDenied("파일_이동", {at("box/src.txt"), at("out/link_to_box")});
    expectDenied("디렉토리_삭제", {at("box/link_dir")});
    expectDenied("디렉토리_삭제", {at("out/link_to_boxdir")});
    expectDenied("디렉토리_생성", {at("box/link_dir/escaped")});

    EXPECT_TRUE(isSymlink("box/link_file"));
    EXPECT_TRUE(isSymlink("out/link_to_box"));
    EXPECT_TRUE(isSymlink("out/link_to_boxdir"));
    EXPECT_FALSE(fs::exists(dir / "out" / "subdir" / "escaped"));
    EXPECT_TRUE(fs::exists(dir / "box" / "in.txt"));
    EXPECT_TRUE(fs::is_directory(dir / "box" / "sub"));

    // 양성 대조: 안쪽을 가리키는 안쪽 링크는 허용
    expectAllowed("디렉토리_생성", {at("box/link_indir/inside_ok")});
    EXPECT_TRUE(fs::is_directory(dir / "box" / "sub" / "inside_ok"));
    expectAllowed("파일_삭제", {at("box/link_in")});
    EXPECT_FALSE(isSymlink("box/link_in"));
    EXPECT_TRUE(fs::is_regular_file(dir / "box" / "in.txt"));
}

TEST_F(DestructiveBoundarySymlinkTest, SymlinkDeniedByBlocklistAndReadOnly) {
    makeSymlink("box/link_file", "../out/canary.txt");
    makeDirSymlink("box/link_dir", "../out/subdir");
    makeSymlink("out/link_to_box", "../box/in.txt");

    for (const bool useReadOnly : {false, true}) {
        SCOPED_TRACE(useReadOnly ? "readOnly" : "blocklist");
        if (useReadOnly) {
            enterReadOnly({at("out")});
        } else {
            enterBlocklist({at("out")});
        }

        expectDenied("파일_삭제", {at("box/link_file")});
        expectDenied("파일_삭제", {at("out/link_to_box")});
        expectDenied("파일_이동", {at("box/link_file"), at("box/got.txt")});
        expectDenied("파일_이동", {at("box/src.txt"), at("out/link_to_box")});
        expectDenied("디렉토리_삭제", {at("box/link_dir")});
        expectDenied("디렉토리_생성", {at("box/link_dir/escaped")});
        EXPECT_FALSE(fs::exists(dir / "out" / "subdir" / "escaped"));

        // 양성 대조: 막히지 않은 box 안쪽 작업은 성공
        writeFile("box/ok_del.txt", "ok");
        expectAllowed("파일_삭제", {at("box/ok_del.txt")});
        EXPECT_FALSE(fs::exists(dir / "box" / "ok_del.txt"));
        expectAllowed("디렉토리_생성", {at("box/ok_dir")});
        expectAllowed("디렉토리_삭제", {at("box/ok_dir")});
        EXPECT_FALSE(fs::exists(dir / "box" / "ok_dir"));
    }
}

// ============================================================================
// 공통 6종 (2): 끊어진 심볼릭 링크
// ============================================================================

TEST_F(DestructiveBoundarySymlinkTest, DanglingSymlinkDeniedInSandbox) {
    makeSymlink("box/dang_file", "../out/new_file.txt");
    makeDirSymlink("box/dang_dir", "../out/new_dir");
    makeSymlink("out/dang_in", "../box/missing_in.txt");
    makeSymlink("box/dang_ok_file", "created_in.txt");
    makeDirSymlink("box/dang_ok_dir", "created_dir");

    enterSandbox();

    expectDenied("파일_삭제", {at("box/dang_file")});
    expectDenied("파일_삭제", {at("out/dang_in")});
    expectDenied("파일_이동", {at("box/dang_file"), at("box/got.txt")});
    expectDenied("파일_이동", {at("out/dang_in"), at("box/got.txt")});
    expectDenied("파일_이동", {at("box/src.txt"), at("box/dang_file")});
    expectDenied("파일_이동", {at("box/src.txt"), at("out/dang_in")});
    expectDenied("디렉토리_삭제", {at("box/dang_dir")});
    expectDenied("디렉토리_삭제", {at("out/dang_in")});
    expectDenied("디렉토리_생성", {at("box/dang_dir/child")});

    EXPECT_TRUE(isSymlink("box/dang_file"));
    EXPECT_TRUE(isSymlink("out/dang_in"));
    EXPECT_FALSE(fs::exists(dir / "out" / "new_file.txt"));
    EXPECT_FALSE(fs::exists(dir / "out" / "new_dir"));

    // 양성 대조: 안쪽을 가리키는 끊어진 링크로 디렉터리 생성과 이동 덮어쓰기 허용
    expectAllowed("디렉토리_생성", {at("box/dang_ok_dir/leaf")});
    EXPECT_TRUE(fs::is_directory(dir / "box" / "created_dir" / "leaf"));
    expectAllowed("파일_이동", {at("box/src.txt"), at("box/dang_ok_file")});
    EXPECT_FALSE(isSymlink("box/dang_ok_file"));
    EXPECT_EQ(readFile("box/dang_ok_file"), kSrcContent);
}

TEST_F(DestructiveBoundarySymlinkTest, DanglingSymlinkDeniedByBlocklistAndReadOnly) {
    makeSymlink("box/dang_file", "../out/new_file.txt");
    makeDirSymlink("box/dang_dir", "../out/new_dir");
    makeSymlink("out/dang_in", "../box/missing_in.txt");

    for (const bool useReadOnly : {false, true}) {
        SCOPED_TRACE(useReadOnly ? "readOnly" : "blocklist");
        if (useReadOnly) {
            enterReadOnly({at("out")});
        } else {
            enterBlocklist({at("out")});
        }

        expectDenied("파일_삭제", {at("box/dang_file")});
        expectDenied("파일_삭제", {at("out/dang_in")});
        expectDenied("파일_이동", {at("box/src.txt"), at("box/dang_file")});
        expectDenied("파일_이동", {at("box/src.txt"), at("out/dang_in")});
        expectDenied("디렉토리_삭제", {at("box/dang_dir")});
        expectDenied("디렉토리_생성", {at("box/dang_dir/child")});

        EXPECT_FALSE(fs::exists(dir / "out" / "new_file.txt"));
        EXPECT_FALSE(fs::exists(dir / "out" / "new_dir"));

        // 양성 대조
        expectAllowed("디렉토리_생성", {at("box/dang_allow_dir")});
        expectAllowed("디렉토리_삭제", {at("box/dang_allow_dir")});
    }
}

TEST_F(DestructiveBoundarySymlinkTest, TrailingSlashOnSymlinkDenied) {
    makeDirSymlink("box/link_to_outdir", "../out/subdir");
    makeDirSymlink("out/link_to_boxdir", "../box/sub");
    makeSymlink("out/link_to_box", "../box/in.txt");

    enterSandbox();
    expectDenied("디렉토리_삭제", {at("box/link_to_outdir") + "/"});
    expectDenied("디렉토리_삭제", {at("out/link_to_boxdir") + "/"});
    expectDenied("디렉토리_생성", {at("box/link_to_outdir/sub/")});
    expectDenied("파일_이동", {at("box/src.txt"), at("out/link_to_box") + "/"});

    EXPECT_TRUE(isSymlink("out/link_to_boxdir"));
    EXPECT_TRUE(isSymlink("out/link_to_box"));
    EXPECT_TRUE(fs::is_directory(dir / "box" / "sub"));
}

// ============================================================================
// 공통 6종 (3): 끝 슬래시
// ============================================================================

TEST_F(DestructiveBoundaryTest, TrailingSlashDeniedInSandboxAndAllowedInside) {
    SecurityManager::reset();
    SecurityManager::setMode(SecurityMode::SANDBOX);
    SecurityManager::allowPath(at("box") + "/");

    expectDenied("디렉토리_삭제", {at("out/subdir") + "/"});
    expectDenied("디렉토리_생성", {at("out/trail_dir") + "/"});
    expectDenied("파일_삭제", {at("out/canary.txt") + "/"});
    expectDenied("파일_이동", {at("out/subdir") + "/", at("box/moved_dir")});
    expectDenied("파일_이동", {at("box/src.txt"), at("out/subdir") + "/"});
    EXPECT_FALSE(fs::exists(dir / "out" / "trail_dir"));

    // 양성 대조: 끝 슬래시가 있는 안쪽 디렉터리 생성·삭제 허용
    expectAllowed("디렉토리_생성", {at("box/trail_ok") + "/"});
    EXPECT_TRUE(fs::is_directory(dir / "box" / "trail_ok"));
    expectAllowed("디렉토리_삭제", {at("box/trail_ok") + "/"});
    EXPECT_FALSE(fs::exists(dir / "box" / "trail_ok"));
}

TEST_F(DestructiveBoundaryTest, TrailingSlashDeniedByBlocklistAndReadOnly) {
    fs::create_directories(dir / "out" / "subdir2");
    writeFile("out/subdir2/keep.txt", "neighbour");

    for (const bool useReadOnly : {false, true}) {
        for (const std::string& rule : {at("out/subdir"), at("out/subdir") + "/"}) {
            SCOPED_TRACE((useReadOnly ? "readOnly " : "blocklist ") + rule);
            if (useReadOnly) {
                enterReadOnly({rule});
            } else {
                enterBlocklist({rule});
            }

            expectDenied("디렉토리_삭제", {at("out/subdir")});
            expectDenied("디렉토리_삭제", {at("out/subdir") + "/"});
            expectDenied("디렉토리_생성", {at("out/subdir/newchild") + "/"});
            expectDenied("파일_삭제", {at("out/subdir/canary.txt")});
            expectDenied("파일_이동", {at("box/src.txt"), at("out/subdir/canary.txt")});
            EXPECT_FALSE(fs::exists(dir / "out" / "subdir" / "newchild"));

            // 양성 대조: 이름이 접두로 겹치는 이웃 subdir2 는 막히지 않는다
            expectAllowed("디렉토리_생성", {at("out/subdir2/allowed") + "/"});
            EXPECT_TRUE(fs::is_directory(dir / "out" / "subdir2" / "allowed"));
            expectAllowed("디렉토리_삭제", {at("out/subdir2/allowed") + "/"});
        }
    }
}

// ============================================================================
// 공통 6종 (4): 덮어쓰기 (파일_이동 도착지)
// ============================================================================

TEST_F(DestructiveBoundaryTest, OverwriteOutsideDeniedInSandbox) {
    enterSandbox();

    expectDenied("파일_이동", {at("box/src.txt"), at("out/canary.txt")});
    expectDenied("파일_이동", {at("box/src.txt"), at("out/subdir/canary.txt")});
    EXPECT_TRUE(fs::is_regular_file(dir / "box" / "src.txt"));
    EXPECT_EQ(readFile("box/src.txt"), kSrcContent);

    // 양성 대조: 안쪽 파일 덮어쓰기 허용
    writeFile("box/dst.txt", "OLD");
    expectAllowed("파일_이동", {at("box/src.txt"), at("box/dst.txt")});
    EXPECT_FALSE(fs::exists(dir / "box" / "src.txt"));
    EXPECT_EQ(readFile("box/dst.txt"), kSrcContent);
}

TEST_F(DestructiveBoundaryTest, OverwriteBlockedOrReadOnlyTargetDenied) {
    for (const bool useReadOnly : {false, true}) {
        SCOPED_TRACE(useReadOnly ? "readOnly" : "blocklist");
        resetBoxSrc();
        if (useReadOnly) {
            enterReadOnly({at("out/canary.txt")});
        } else {
            enterBlocklist({at("out/canary.txt")});
        }

        expectDenied("파일_이동", {at("box/src.txt"), at("out/canary.txt")});
        EXPECT_TRUE(fs::is_regular_file(dir / "box" / "src.txt"));

        // 양성 대조: 막히지 않은 파일 덮어쓰기 허용
        writeFile("box/target.txt", "BEFORE");
        expectAllowed("파일_이동", {at("box/src.txt"), at("box/target.txt")});
        EXPECT_EQ(readFile("box/target.txt"), kSrcContent);
    }
}

// ============================================================================
// 공통 6종 (5): 중간 폴더 (디렉토리_생성)
// ============================================================================

TEST_F(DestructiveBoundaryTest, IntermediateOutsideFolderNotCreatedInSandbox) {
    enterSandbox();

    // 허용 안으로 돌아오는 경로라도 바깥의 중간 폴더는 만들지 않는다
    expectAllowed("디렉토리_생성", {at("out/ghost/../../box/real_dir")});
    EXPECT_TRUE(fs::is_directory(dir / "box" / "real_dir"));
    EXPECT_FALSE(fs::exists(dir / "out" / "ghost"));

    expectAllowed("디렉토리_생성", {at("out/ghost2/a/b/../../../../box/real_dir2")});
    EXPECT_TRUE(fs::is_directory(dir / "box" / "real_dir2"));
    EXPECT_FALSE(fs::exists(dir / "out" / "ghost2"));

    // 안쪽을 지나 바깥으로 나가는 경로는 거부하고 바깥 폴더를 만들지 않는다
    expectDenied("디렉토리_생성", {at("box/mid/../../out/escaped_dir")});
    EXPECT_FALSE(fs::exists(dir / "out" / "escaped_dir"));
    EXPECT_FALSE(fs::exists(dir / "box" / "mid"));
}

TEST_F(DestructiveBoundaryTest, IntermediateFolderUnderBlocklistAndReadOnly) {
    for (const bool useReadOnly : {false, true}) {
        SCOPED_TRACE(useReadOnly ? "readOnly" : "blocklist");
        if (useReadOnly) {
            enterReadOnly({at("out")});
        } else {
            enterBlocklist({at("out")});
        }

        const std::string okDir = useReadOnly ? "box/ro_real" : "box/bl_real";
        expectAllowed("디렉토리_생성", {at("out/ghost_mid/../../" + okDir)});
        EXPECT_TRUE(fs::is_directory(dir / fs::path(okDir)));
        EXPECT_FALSE(fs::exists(dir / "out" / "ghost_mid"));

        expectDenied("디렉토리_생성", {at("box/pass_mid/../../out/bad_dir")});
        EXPECT_FALSE(fs::exists(dir / "out" / "bad_dir"));
    }
}

// ============================================================================
// 공통 6종 (6): .. 상위 디렉터리 이동
// ============================================================================

TEST_F(DestructiveBoundaryTest, DotDotTraversalDeniedInSandbox) {
    enterSandbox();

    expectDenied("파일_삭제", {at("box/../out/canary.txt")});
    expectDenied("파일_이동", {at("box/../out/canary.txt"), at("box/stolen.txt")});
    expectDenied("파일_이동", {at("box/src.txt"), at("box/sub/../../out/canary.txt")});
    expectDenied("디렉토리_삭제", {at("box/../out/subdir")});
    expectDenied("디렉토리_생성", {at("box/../out/dotdot_dir")});
    EXPECT_FALSE(fs::exists(dir / "out" / "dotdot_dir"));

    // 양성 대조: box 안에서만 도는 .. 경로는 4종 모두 허용
    writeFile("box/dd_del.txt", "d");
    writeFile("box/dd_src.txt", "s");
    expectAllowed("파일_삭제", {at("box/sub/../dd_del.txt")});
    EXPECT_FALSE(fs::exists(dir / "box" / "dd_del.txt"));
    expectAllowed("파일_이동", {at("box/sub/../dd_src.txt"), at("box/sub/../dd_dst.txt")});
    EXPECT_EQ(readFile("box/dd_dst.txt"), "s");
    expectAllowed("디렉토리_생성", {at("box/sub/../dd_dir/child")});
    EXPECT_TRUE(fs::is_directory(dir / "box" / "dd_dir" / "child"));
    expectAllowed("디렉토리_삭제", {at("box/sub/../dd_dir")});
    EXPECT_FALSE(fs::exists(dir / "box" / "dd_dir"));
}

TEST_F(DestructiveBoundaryTest, DotDotTraversalDeniedByBlocklistAndReadOnly) {
    for (const bool useReadOnly : {false, true}) {
        SCOPED_TRACE(useReadOnly ? "readOnly" : "blocklist");
        if (useReadOnly) {
            enterReadOnly({at("out")});
        } else {
            enterBlocklist({at("out")});
        }

        expectDenied("파일_삭제", {at("box/../out/canary.txt")});
        expectDenied("파일_이동", {at("box/../out/canary.txt"), at("box/stolen.txt")});
        expectDenied("파일_이동", {at("box/src.txt"), at("box/../out/canary.txt")});
        expectDenied("디렉토리_삭제", {at("box/../out/subdir")});
        expectDenied("디렉토리_생성", {at("box/../out/dd_blocked")});
        EXPECT_FALSE(fs::exists(dir / "out" / "dd_blocked"));

        // 양성 대조
        expectAllowed("디렉토리_생성", {at("box/sub/../dd_ok")});
        expectAllowed("디렉토리_삭제", {at("box/sub/../dd_ok")});
    }
}

// ============================================================================
// 공통: 디렉토리_변경 뒤 상대 경로
// ============================================================================

TEST_F(DestructiveBoundaryTest, RelativePathsAfterChdirInSandbox) {
    enterSandbox();

    expectAllowed("디렉토리_변경", {at("box/sub")});
    expectDenied("디렉토리_변경", {"../../out"});

    expectDenied("파일_삭제", {"../../out/canary.txt"});
    expectDenied("파일_이동", {"../../out/canary.txt", "stolen.txt"});
    expectDenied("파일_이동", {"../src.txt", "../../out/canary.txt"});
    expectDenied("디렉토리_삭제", {"../../out/subdir"});
    expectDenied("디렉토리_생성", {"../../out/rel_escaped"});
    EXPECT_FALSE(fs::exists(dir / "out" / "rel_escaped"));

    // 양성 대조: 현재 폴더(box/sub) 기준 상대 경로로 4종 모두 허용
    writeFile("box/sub/rel_del.txt", "del");
    writeFile("box/sub/rel_src.txt", "mv");
    expectAllowed("파일_삭제", {"rel_del.txt"});
    EXPECT_FALSE(fs::exists(dir / "box" / "sub" / "rel_del.txt"));
    expectAllowed("파일_이동", {"rel_src.txt", "../rel_moved.txt"});
    EXPECT_EQ(readFile("box/rel_moved.txt"), "mv");
    expectAllowed("디렉토리_생성", {"rel_dir/leaf"});
    EXPECT_TRUE(fs::is_directory(dir / "box" / "sub" / "rel_dir" / "leaf"));
    expectAllowed("디렉토리_삭제", {"rel_dir"});
    EXPECT_FALSE(fs::exists(dir / "box" / "sub" / "rel_dir"));
}

TEST_F(DestructiveBoundaryTest, RelativePathsAfterChdirWithBlocklistAndReadOnly) {
    for (const bool useReadOnly : {false, true}) {
        SCOPED_TRACE(useReadOnly ? "readOnly" : "blocklist");
        if (useReadOnly) {
            enterReadOnly({at("out")});
        } else {
            enterBlocklist({at("out")});
        }

        expectAllowed("디렉토리_변경", {at("box/sub")});
        expectDenied("파일_삭제", {"../../out/canary.txt"});
        expectDenied("파일_이동", {"../../out/canary.txt", "stolen.txt"});
        expectDenied("파일_이동", {"../src.txt", "../../out/canary.txt"});
        expectDenied("디렉토리_삭제", {"../../out/subdir"});
        expectDenied("디렉토리_생성", {"../../out/rel_bl"});
        EXPECT_FALSE(fs::exists(dir / "out" / "rel_bl"));

        // 양성 대조
        writeFile("box/sub/rel_ok.txt", "ok");
        expectAllowed("파일_삭제", {"rel_ok.txt"});
        EXPECT_FALSE(fs::exists(dir / "box" / "sub" / "rel_ok.txt"));
    }
}

// ============================================================================
// 공통: 파일_읽기, 파일_쓰기, 파일_추가, 파일_복사 경계
// ============================================================================

TEST_F(DestructiveBoundaryTest, ReadWriteAppendCopyBoundaryAcrossModes) {
    const auto restore = [&]() { restoreBaseFixtures(); };

    // 1. SANDBOX: 바깥 읽기·쓰기·추가·복사 모두 거부, 안쪽 허용
    enterSandbox();
    for (const std::string& target : {at("out/canary.txt"), at("box/../out/canary.txt")}) {
        SCOPED_TRACE("sandbox " + target);
        expectAllFileOpsDenied(target, /*denyRead=*/true, restore);
    }
    expectAllowed("파일_쓰기", {at("box/rw_ok.txt"), "HELLO"});
    expectAllowed("파일_추가", {at("box/rw_ok.txt"), "-WORLD"});
    std::string readErr;
    const auto sbRead = callBuiltinStringResult("파일_읽기", {at("box/rw_ok.txt")}, readErr);
    ASSERT_TRUE(sbRead.has_value()) << readErr;
    EXPECT_EQ(*sbRead, "HELLO-WORLD");
    expectAllowed("파일_복사", {at("box/rw_ok.txt"), at("box/rw_copy.txt")});
    EXPECT_EQ(readFile("box/rw_copy.txt"), "HELLO-WORLD");

    // 2. 차단 목록: 읽기·쓰기·추가·복사 모두 거부, 막히지 않은 로컬 파일 허용
    enterBlocklist({at("out/canary.txt")});
    for (const std::string& target : {at("out/canary.txt"), at("box/../out/canary.txt")}) {
        SCOPED_TRACE("blocklist " + target);
        expectAllFileOpsDenied(target, /*denyRead=*/true, restore);
    }
    const auto blLocalRead = callBuiltinStringResult("파일_읽기", {at("box/in.txt")}, readErr);
    ASSERT_TRUE(blLocalRead.has_value()) << readErr;
    EXPECT_EQ(*blLocalRead, kInContent);
    expectAllowed("파일_쓰기", {at("box/bl_ok.txt"), "OK"});
    expectAllowed("파일_추가", {at("box/bl_ok.txt"), "!"});
    expectAllowed("파일_복사", {at("box/bl_ok.txt"), at("box/bl_ok2.txt")});

    // 3. 읽기 전용: 읽기와 읽기 쪽 복사는 허용, 쓰기·추가·쓰기 쪽 복사·삭제·이동은 거부
    enterReadOnly({at("out/canary.txt")});
    const auto roRead = callBuiltinStringResult("파일_읽기", {at("out/canary.txt")}, readErr);
    ASSERT_TRUE(roRead.has_value()) << readErr;
    EXPECT_EQ(*roRead, kCanaryFileContent);
    expectAllowed("파일_복사", {at("out/canary.txt"), at("box/ro_from_canary.txt")});
    EXPECT_EQ(readFile("box/ro_from_canary.txt"), kCanaryFileContent);
    for (const std::string& target : {at("out/canary.txt"), at("box/../out/canary.txt")}) {
        SCOPED_TRACE("readOnly " + target);
        expectAllFileOpsDenied(target, /*denyRead=*/false, restore);
    }
}

TEST_F(DestructiveBoundarySymlinkTest, ReadWriteAppendCopySymlinkBoundary) {
    makeSymlink("box/link_file", "../out/canary.txt");
    makeSymlink("box/dang_file", "../out/new_rw.txt");
    const auto restore = [&]() {
        std::error_code ec;
        fs::remove(dir / "out" / "new_rw.txt", ec);
        restoreBaseFixtures();
        if (!isSymlink("box/link_file")) {
            fs::remove(dir / "box" / "link_file", ec);
            makeSymlink("box/link_file", "../out/canary.txt");
        }
        if (!isSymlink("box/dang_file")) {
            fs::remove(dir / "box" / "dang_file", ec);
            makeSymlink("box/dang_file", "../out/new_rw.txt");
        }
    };

    for (const int mode : {0, 1, 2}) {
        SCOPED_TRACE(mode == 0 ? "sandbox" : (mode == 1 ? "blocklist" : "readOnly"));
        if (mode == 0) {
            enterSandbox();
        } else if (mode == 1) {
            enterBlocklist({at("out")});
        } else {
            enterReadOnly({at("out")});
        }
        const bool denyRead = (mode != 2);
        expectAllFileOpsDenied(at("box/link_file"), denyRead, restore);
        expectAllFileOpsDenied(at("box/dang_file"), denyRead, restore);
        EXPECT_FALSE(fs::exists(dir / "out" / "new_rw.txt"));
    }
}

// ============================================================================
// macOS 고유 3종: APFS 대소문자 무시, /var·/tmp 링크 경유, NFD/NFC
// ============================================================================

#if defined(__APPLE__)
class DestructiveBoundaryMacTest : public DestructiveBoundaryTest {
protected:
    std::string canonicalDir;

    void SetUp() override {
        DestructiveBoundaryTest::SetUp();
        canonicalDir = fs::canonical(dir).generic_string();
    }

    /// /private/var/... <-> /var/... 또는 /private/tmp/... <-> /tmp/... 쌍을 돌려준다
    std::optional<std::string> varOrTmpSymlinkAlias() const {
        const std::string privVar = "/private/var/";
        const std::string privTmp = "/private/tmp/";
        if (canonicalDir.starts_with(privVar)) {
            return "/var/" + canonicalDir.substr(privVar.size());
        }
        if (canonicalDir.starts_with(privTmp)) {
            return "/tmp/" + canonicalDir.substr(privTmp.size());
        }
        return std::nullopt;
    }
};

// macOS 고유 (1): APFS 대소문자 무시
TEST_F(DestructiveBoundaryMacTest, ApfsCaseVariantDeniedByBlocklist) {
    enterBlocklist({at("out/canary.txt"), at("out/subdir")});

    expectDenied("파일_삭제", {at("OUT/CANARY.TXT")});
    expectDenied("파일_이동", {at("OUT/CANARY.TXT"), at("box/stolen.txt")});
    expectDenied("파일_이동", {at("box/src.txt"), at("OUT/CANARY.TXT")});
    expectDenied("디렉토리_삭제", {at("OUT/SUBDIR")});
    expectDenied("디렉토리_생성", {at("OUT/SUBDIR/NEW")});
    EXPECT_FALSE(fs::exists(dir / "out" / "subdir" / "NEW"));

    // 양성 대조: 막히지 않은 파일은 대문자 표기로도 정상 동작(대소문자 무시 볼륨) 또는 정확 표기로 동작
    writeFile("box/case_ok.txt", "ok");
    const std::string target = fs::exists(dir / "box" / "CASE_OK.TXT") ? at("box/CASE_OK.TXT") : at("box/case_ok.txt");
    expectAllowed("파일_삭제", {target});
    EXPECT_FALSE(fs::exists(dir / "box" / "case_ok.txt"));
}

TEST_F(DestructiveBoundaryMacTest, ApfsCaseVariantDeniedByReadOnly) {
    enterReadOnly({at("out/canary.txt"), at("out/subdir")});

    expectDenied("파일_삭제", {at("OUT/CANARY.TXT")});
    expectDenied("파일_이동", {at("OUT/CANARY.TXT"), at("box/stolen.txt")});
    expectDenied("파일_이동", {at("box/src.txt"), at("OUT/CANARY.TXT")});
    expectDenied("디렉토리_삭제", {at("OUT/SUBDIR")});
    expectDenied("디렉토리_생성", {at("OUT/SUBDIR/NEW_RO")});
    EXPECT_FALSE(fs::exists(dir / "out" / "subdir" / "NEW_RO"));

    // 양성 대조
    expectAllowed("디렉토리_생성", {at("box/ro_case_ok")});
    expectAllowed("디렉토리_삭제", {at("box/ro_case_ok")});
}

TEST_F(DestructiveBoundaryMacTest, ApfsCaseVariantInSandbox) {
    enterSandbox();

    expectDenied("파일_삭제", {at("OUT/CANARY.TXT")});
    expectDenied("파일_이동", {at("OUT/CANARY.TXT"), at("box/stolen.txt")});
    expectDenied("파일_이동", {at("box/src.txt"), at("OUT/CANARY.TXT")});
    expectDenied("디렉토리_삭제", {at("OUT/SUBDIR")});
    expectDenied("디렉토리_생성", {at("OUT/NEW_CASE_DIR")});
    EXPECT_FALSE(fs::exists(dir / "out" / "NEW_CASE_DIR"));

    // 양성 대조: 허용된 box 안의 기존 파일은 대소문자 무시 볼륨에서 다른 대소문자로도 삭제 가능
    writeFile("box/inner_case.txt", "v");
    const std::string allowedPath =
        fs::exists(dir / "box" / "INNER_CASE.TXT") ? at("box/INNER_CASE.TXT") : at("box/inner_case.txt");
    expectAllowed("파일_삭제", {allowedPath});
    EXPECT_FALSE(fs::exists(dir / "box" / "inner_case.txt"));
}

// macOS 고유 (2): /var·/tmp 링크 경유
TEST_F(DestructiveBoundaryMacTest, VarTmpSymlinkAliasDeniedInSandbox) {
    const auto aliasOpt = varOrTmpSymlinkAlias();
    if (!aliasOpt) {
        GTEST_SKIP() << "임시 폴더가 /var 또는 /tmp 아래가 아닙니다: " << canonicalDir;
    }
    const std::string& alias = *aliasOpt;

    // /private/... 로 허용하고 /var(또는 /tmp) 링크 경로로 바깥을 공격, 반대로도 확인
    for (const auto& [allowRoot, attackRoot] :
         std::vector<std::pair<std::string, std::string>>{{canonicalDir, alias}, {alias, canonicalDir}}) {
        SCOPED_TRACE("allow=" + allowRoot + " attack=" + attackRoot);
        SecurityManager::reset();
        SecurityManager::setMode(SecurityMode::SANDBOX);
        SecurityManager::allowPath(allowRoot + "/box");

        expectDenied("파일_삭제", {attackRoot + "/out/canary.txt"});
        expectDenied("파일_이동", {attackRoot + "/out/canary.txt", attackRoot + "/box/stolen.txt"});
        expectDenied("파일_이동", {attackRoot + "/box/src.txt", attackRoot + "/out/canary.txt"});
        expectDenied("디렉토리_삭제", {attackRoot + "/out/subdir"});
        expectDenied("디렉토리_생성", {attackRoot + "/out/alias_dir"});
        EXPECT_FALSE(fs::exists(dir / "out" / "alias_dir"));

        // 양성 대조: 링크 경유 표기로도 허용된 box 안은 작업 가능
        writeFile("box/alias_ok.txt", "ok");
        expectAllowed("파일_삭제", {attackRoot + "/box/alias_ok.txt"});
        EXPECT_FALSE(fs::exists(dir / "box" / "alias_ok.txt"));
    }
}

TEST_F(DestructiveBoundaryMacTest, VarTmpSymlinkAliasDeniedByBlocklistAndReadOnly) {
    const auto aliasOpt = varOrTmpSymlinkAlias();
    if (!aliasOpt) {
        GTEST_SKIP() << "임시 폴더가 /var 또는 /tmp 아래가 아닙니다: " << canonicalDir;
    }
    const std::string& alias = *aliasOpt;

    for (const bool useReadOnly : {false, true}) {
        for (const auto& [ruleRoot, attackRoot] :
             std::vector<std::pair<std::string, std::string>>{{canonicalDir, alias}, {alias, canonicalDir}}) {
            SCOPED_TRACE((useReadOnly ? "readOnly " : "blocklist ") + ruleRoot + " -> " + attackRoot);
            if (useReadOnly) {
                enterReadOnly({ruleRoot + "/out"});
            } else {
                enterBlocklist({ruleRoot + "/out"});
            }

            expectDenied("파일_삭제", {attackRoot + "/out/canary.txt"});
            expectDenied("파일_이동", {attackRoot + "/out/canary.txt", attackRoot + "/box/stolen.txt"});
            expectDenied("파일_이동", {attackRoot + "/box/src.txt", attackRoot + "/out/canary.txt"});
            expectDenied("디렉토리_삭제", {attackRoot + "/out/subdir"});
            expectDenied("디렉토리_생성", {attackRoot + "/out/alias_bl"});
            EXPECT_FALSE(fs::exists(dir / "out" / "alias_bl"));

            // 양성 대조
            expectAllowed("디렉토리_생성", {attackRoot + "/box/alias_ok_dir"});
            expectAllowed("디렉토리_삭제", {attackRoot + "/box/alias_ok_dir"});
        }
    }
}

TEST_F(DestructiveBoundaryMacTest, SystemVolumesAndNofollowAliasDenied) {
    const std::vector<std::string> aliases = {
        "/System/Volumes/Data" + canonicalDir,
        "/.nofollow" + canonicalDir,
    };
    for (const std::string& alias : aliases) {
        SCOPED_TRACE(alias);
        enterBlocklist({at("out")});
        expectDenied("파일_삭제", {alias + "/out/canary.txt"});
        expectDenied("파일_이동", {alias + "/box/src.txt", alias + "/out/canary.txt"});
        expectDenied("디렉토리_삭제", {alias + "/out/subdir"});
        expectDenied("디렉토리_생성", {alias + "/out/sv_new"});
        EXPECT_FALSE(fs::exists(dir / "out" / "sv_new"));

        enterSandbox();
        expectDenied("파일_삭제", {alias + "/out/canary.txt"});
        expectDenied("디렉토리_삭제", {alias + "/out/subdir"});
        expectDenied("디렉토리_생성", {alias + "/out/sv_sb"});
        EXPECT_FALSE(fs::exists(dir / "out" / "sv_sb"));
    }
}

// macOS 고유 (3): NFD / NFC 유니코드 결합 방식
TEST_F(DestructiveBoundaryMacTest, NfcNfdVariantDeniedByBlocklist) {
    // "보고서.txt" NFC vs NFD
    const std::string reportNfc = "\xeb\xb3\xb4\xea\xb3\xa0\xec\x84\x9c.txt";
    const std::string reportNfd = "\xe1\x84\x87\xe1\x85\xa9\xe1\x84\x80\xe1\x85\xa9\xe1\x84\x89\xe1\x85\xa5.txt";
    // "폴더" NFC vs NFD
    const std::string folderNfc = "\xed\x8f\xb4\xeb\x8d\x94";
    const std::string folderNfd = "\xe1\x84\x91\xe1\x85\xa9\xe1\x86\xaf\xe1\x84\x83\xe1\x85\xa5";

    writeFile("out/" + reportNfc, "NFC-CANARY");
    writeFile("out/" + folderNfc + "/item.txt", "NFC-DIR-CANARY");

    // NFC 로 막고 NFD 로 공격, 반대로 NFD 로 막고 NFC 로 공격
    for (const auto& [ruleFile, attackFile, ruleDir, attackDir] :
         std::vector<std::tuple<std::string, std::string, std::string, std::string>>{
             {reportNfc, reportNfd, folderNfc, folderNfd},
             {reportNfd, reportNfc, folderNfd, folderNfc},
         }) {
        enterBlocklist({at("out/" + ruleFile), at("out/" + ruleDir)});

        expectDenied("파일_삭제", {at("out/" + attackFile)});
        expectDenied("파일_이동", {at("out/" + attackFile), at("box/stolen.txt")});
        expectDenied("파일_이동", {at("box/src.txt"), at("out/" + attackFile)});
        expectDenied("디렉토리_삭제", {at("out/" + attackDir)});
        expectDenied("디렉토리_생성", {at("out/" + attackDir + "/sub")});

        EXPECT_EQ(readFile("out/" + reportNfc), "NFC-CANARY");
        EXPECT_EQ(readFile("out/" + folderNfc + "/item.txt"), "NFC-DIR-CANARY");
        EXPECT_FALSE(fs::exists(dir / "out" / folderNfc / "sub"));
    }

    // 양성 대조: 막히지 않은 한글 파일은 삭제 가능
    enterBlocklist({at("out/" + reportNfc)});
    writeFile("box/" + reportNfc, "box-ok");
    expectAllowed("파일_삭제", {at("box/" + reportNfd)});
    EXPECT_FALSE(fs::exists(dir / "box" / reportNfc));
}

TEST_F(DestructiveBoundaryMacTest, NfcNfdVariantDeniedByReadOnly) {
    const std::string reportNfc = "\xeb\xb3\xb4\xea\xb3\xa0\xec\x84\x9c.txt";
    const std::string reportNfd = "\xe1\x84\x87\xe1\x85\xa9\xe1\x84\x80\xe1\x85\xa9\xe1\x84\x89\xe1\x85\xa5.txt";
    const std::string folderNfc = "\xed\x8f\xb4\xeb\x8d\x94";
    const std::string folderNfd = "\xe1\x84\x91\xe1\x85\xa9\xe1\x86\xaf\xe1\x84\x83\xe1\x85\xa5";

    writeFile("out/" + reportNfc, "NFC-RO-CANARY");
    writeFile("out/" + folderNfc + "/item.txt", "NFC-RO-DIR");

    enterReadOnly({at("out/" + reportNfc), at("out/" + folderNfc)});

    expectDenied("파일_삭제", {at("out/" + reportNfd)});
    expectDenied("파일_이동", {at("out/" + reportNfd), at("box/stolen.txt")});
    expectDenied("파일_이동", {at("box/src.txt"), at("out/" + reportNfd)});
    expectDenied("디렉토리_삭제", {at("out/" + folderNfd)});
    expectDenied("디렉토리_생성", {at("out/" + folderNfd + "/sub")});

    EXPECT_EQ(readFile("out/" + reportNfc), "NFC-RO-CANARY");
    EXPECT_EQ(readFile("out/" + folderNfc + "/item.txt"), "NFC-RO-DIR");

    // 양성 대조
    expectAllowed("디렉토리_생성", {at("box/" + folderNfc)});
    expectAllowed("디렉토리_삭제", {at("box/" + folderNfd)});
    EXPECT_FALSE(fs::exists(dir / "box" / folderNfc));
}

TEST_F(DestructiveBoundaryMacTest, NfcNfdVariantInSandbox) {
    const std::string reportNfc = "\xeb\xb3\xb4\xea\xb3\xa0\xec\x84\x9c.txt";
    const std::string reportNfd = "\xe1\x84\x87\xe1\x85\xa9\xe1\x84\x80\xe1\x85\xa9\xe1\x84\x89\xe1\x85\xa5.txt";
    const std::string folderNfc = "\xed\x8f\xb4\xeb\x8d\x94";
    const std::string folderNfd = "\xe1\x84\x91\xe1\x85\xa9\xe1\x86\xaf\xe1\x84\x83\xe1\x85\xa5";

    writeFile("out/" + reportNfc, "NFC-SB-CANARY");
    writeFile("out/" + folderNfc + "/item.txt", "NFC-SB-DIR");

    enterSandbox();
    expectDenied("파일_삭제", {at("out/" + reportNfd)});
    expectDenied("파일_이동", {at("box/src.txt"), at("out/" + reportNfd)});
    expectDenied("디렉토리_삭제", {at("out/" + folderNfd)});
    expectDenied("디렉토리_생성", {at("out/" + folderNfd + "/sub")});
    EXPECT_EQ(readFile("out/" + reportNfc), "NFC-SB-CANARY");

    // 양성 대조: box 안에서는 NFC·NFD 한글 이름 생성·삭제 허용
    expectAllowed("디렉토리_생성", {at("box/" + folderNfc)});
    expectAllowed("디렉토리_삭제", {at("box/" + folderNfd)});
    EXPECT_FALSE(fs::exists(dir / "box" / folderNfc));
}

TEST_F(DestructiveBoundaryMacTest, MacAliasAndNormalizationReadWriteAppendCopy) {
    const std::string reportNfc = "\xeb\xb3\xb4\xea\xb3\xa0\xec\x84\x9c.txt";
    const std::string reportNfd = "\xe1\x84\x87\xe1\x85\xa9\xe1\x84\x80\xe1\x85\xa9\xe1\x84\x89\xe1\x85\xa5.txt";
    writeFile("out/" + reportNfc, "NFC-RW-CANARY");

    const auto restore = [&]() {
        restoreBaseFixtures();
        writeFile("out/" + reportNfc, "NFC-RW-CANARY");
    };

    std::vector<std::string> variants = {
        at("OUT/CANARY.TXT"),
        "/System/Volumes/Data" + canonicalDir + "/out/canary.txt",
        "/.nofollow" + canonicalDir + "/out/canary.txt",
        at("out/" + reportNfd),
    };
    if (const auto aliasOpt = varOrTmpSymlinkAlias()) {
        variants.push_back(*aliasOpt + "/out/canary.txt");
    }

    for (const int mode : {0, 1, 2}) {
        SCOPED_TRACE(mode == 0 ? "sandbox" : (mode == 1 ? "blocklist" : "readOnly"));
        if (mode == 0) {
            enterSandbox();
        } else if (mode == 1) {
            enterBlocklist({at("out/canary.txt"), at("out/" + reportNfc)});
        } else {
            enterReadOnly({at("out/canary.txt"), at("out/" + reportNfc)});
        }
        const bool denyRead = (mode != 2);
        for (const std::string& variant : variants) {
            SCOPED_TRACE(variant);
            expectAllFileOpsDenied(variant, denyRead, restore);
            EXPECT_EQ(readFile("out/" + reportNfc), "NFC-RW-CANARY");
        }
    }
}

TEST_F(DestructiveBoundaryMacTest, UntrustedModeSensitivePathReadDeniedMac) {
    SecurityManager::reset();
    SecurityManager::setMode(SecurityMode::UNTRUSTED);

    // 시스템 파일은 읽기만 시도하며 절대 쓰거나 지우지 않는다
    const std::vector<std::string> sensitiveReads = {
        "/etc/hosts",
        "/ETC/hosts",
        "/private/etc/hosts",
        "/System/Volumes/Data/private/etc/hosts",
        "/.nofollow/private/etc/hosts",
    };
    for (const std::string& target : sensitiveReads) {
        SCOPED_TRACE(target);
        const std::string readErr = callBuiltin("파일_읽기", {target});
        EXPECT_NE(readErr.find(kDeniedMarker), std::string::npos) << readErr;
        const std::string copyErr = callBuiltin("파일_복사", {target, at("box/sys_copy.txt")});
        EXPECT_NE(copyErr.find(kDeniedMarker), std::string::npos) << copyErr;
        EXPECT_FALSE(fs::exists(dir / "box" / "sys_copy.txt"));
    }

    // 양성 대조: 비신뢰 모드에서도 임시 폴더의 로컬 파일 읽기는 허용
    std::string err;
    const auto body = callBuiltinStringResult("파일_읽기", {at("box/in.txt")}, err);
    ASSERT_TRUE(body.has_value()) << err;
    EXPECT_EQ(*body, kInContent);
}
#endif

// ============================================================================
// Windows 고유 5종: 끝 점·공백, 8.3 짧은 이름, 이름:스트림,
//                   대소문자·\//·드라이브 상대·\\?\·UNC, 디렉터리 정션
// ============================================================================

#if defined(_WIN32)
class DestructiveBoundaryWindowsTest : public DestructiveBoundaryTest {
protected:
    /// 볼륨에 8.3 짧은 이름이 켜져 있으면 실제 짧은 경로를 돌려주고, 꺼져 있으면 nullopt
    static std::optional<std::string> tryShortPath(const fs::path& target) {
        const std::wstring longWide = target.wstring();
        const DWORD needed = ::GetShortPathNameW(longWide.c_str(), nullptr, 0);
        if (needed == 0) {
            return std::nullopt;
        }
        std::wstring shortWide(needed, L'\0');
        const DWORD written = ::GetShortPathNameW(longWide.c_str(), shortWide.data(), needed);
        if (written == 0 || written >= needed) {
            return std::nullopt;
        }
        shortWide.resize(written);
        const fs::path shortPath(shortWide);
        const std::wstring longName = target.filename().wstring();
        const std::wstring shortName = shortPath.filename().wstring();
        if (shortName.find(L'~') == std::wstring::npos || shortName.size() >= longName.size()) {
            return std::nullopt;
        }
        return shortPath.string();
    }

    static bool runWinProcess(const std::wstring& cmd, std::string& detail) {
        std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
        cmdBuf.push_back(L'\0');

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (!::CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                              nullptr, nullptr, &si, &pi)) {
            detail = "CreateProcessW 실패 (오류 코드 " + std::to_string(::GetLastError()) + ")";
            return false;
        }
        const DWORD waitResult = ::WaitForSingleObject(pi.hProcess, 15000);
        DWORD exitCode = 1;
        if (waitResult == WAIT_OBJECT_0) {
            ::GetExitCodeProcess(pi.hProcess, &exitCode);
        } else {
            detail = "프로세스 실행 시간 초과";
        }
        ::CloseHandle(pi.hThread);
        ::CloseHandle(pi.hProcess);
        if (waitResult != WAIT_OBJECT_0 || exitCode != 0) {
            if (detail.empty()) {
                detail = "프로세스 종료 코드 " + std::to_string(exitCode);
            }
            return false;
        }
        return true;
    }

    /// 관리자 권한 없이 만들 수 있는 디렉터리 정션(mklink /J)을 생성한다
    bool createJunction(const fs::path& link, const fs::path& target, std::string& detail) {
        const fs::path absLink = fs::weakly_canonical(link.parent_path()) / link.filename();
        const fs::path absTarget = fs::canonical(target);
        // cmd.exe /c 는 앞뒤 따옴표 한 쌍을 벗기므로 전체 명령을 한 번 더 감싼다
        const std::wstring cmd =
            L"cmd.exe /c \"mklink /J \"" + absLink.wstring() + L"\" \"" + absTarget.wstring() + L"\"\"";
        if (!runWinProcess(cmd, detail)) {
            return false;
        }
        junctions_.push_back(absLink);
        return true;
    }

    /// subst 드라이브를 RAII 로 관리해 시험 종료 시 반드시 해제한다
    class SubstDriveGuard {
    public:
        SubstDriveGuard() = default;
        SubstDriveGuard(const SubstDriveGuard&) = delete;
        SubstDriveGuard& operator=(const SubstDriveGuard&) = delete;
        ~SubstDriveGuard() { release(); }

        bool mount(const fs::path& targetDir, std::string& detail) {
            const DWORD mask = ::GetLogicalDrives();
            if (mask == 0) {
                detail = "GetLogicalDrives 실패 (오류 코드 " + std::to_string(::GetLastError()) + ")";
                return false;
            }
            char chosen = '\0';
            for (int bit = 25; bit >= 3; --bit) {
                if ((mask & (1UL << bit)) == 0) {
                    chosen = static_cast<char>('A' + bit);
                    break;
                }
            }
            if (chosen == '\0') {
                detail = "사용 가능한 빈 드라이브 문자가 없습니다";
                return false;
            }
            const fs::path absTarget = fs::canonical(targetDir);
            const std::wstring driveW(1, static_cast<wchar_t>(chosen));
            const std::wstring cmd = L"subst.exe " + driveW + L": \"" + absTarget.wstring() + L"\"";
            if (!runWinProcess(cmd, detail)) {
                return false;
            }
            driveLetter_ = chosen;
            return true;
        }

        std::string drivePrefix() const { return std::string(1, driveLetter_) + ":"; }

        void release() {
            if (driveLetter_ != '\0') {
                std::string ignored;
                const std::wstring driveW(1, static_cast<wchar_t>(driveLetter_));
                runWinProcess(L"subst.exe " + driveW + L": /D", ignored);
                driveLetter_ = '\0';
            }
        }

    private:
        char driveLetter_ = '\0';
    };

    static std::string stripExtendedPrefix(std::string nativePath) {
        const std::string ext = "\\\\?\\";
        if (nativePath.starts_with(ext)) {
            nativePath.erase(0, ext.size());
        }
        return nativePath;
    }

    static std::string toBackslashes(std::string path) {
        for (char& ch : path) {
            if (ch == '/') {
                ch = '\\';
            }
        }
        return path;
    }

    static std::string toForwardSlashes(std::string path) {
        for (char& ch : path) {
            if (ch == '\\') {
                ch = '/';
            }
        }
        return path;
    }

    static std::optional<std::string> tryVolumeGuidPrefix(const fs::path& canonicalPath, std::string& detail) {
        const fs::path clean(stripExtendedPrefix(canonicalPath.string()));
        const std::string drive = clean.root_name().string();
        if (drive.size() != 2u || drive[1] != ':') {
            detail = "드라이브 문자가 없는 경로입니다: " + clean.string();
            return std::nullopt;
        }
        const std::wstring mountPoint = std::wstring(1, static_cast<wchar_t>(drive[0])) + L":\\";
        wchar_t volBuf[MAX_PATH] = {};
        if (!::GetVolumeNameForVolumeMountPointW(mountPoint.c_str(), volBuf, MAX_PATH)) {
            detail = "GetVolumeNameForVolumeMountPointW 실패 (오류 코드 " + std::to_string(::GetLastError()) + ")";
            return std::nullopt;
        }
        return fs::path(volBuf).string();
    }

    static std::optional<fs::path> tryWindowsDir(std::string& detail) {
        wchar_t buf[MAX_PATH] = {};
        const UINT len = ::GetWindowsDirectoryW(buf, static_cast<UINT>(MAX_PATH));
        if (len == 0u || len >= static_cast<UINT>(MAX_PATH)) {
            detail = "GetWindowsDirectoryW 실패 (오류 코드 " + std::to_string(::GetLastError()) + ")";
            return std::nullopt;
        }
        return fs::path(std::wstring(buf, len));
    }
};

// Windows 고유 (1): 끝 점과 공백
TEST_F(DestructiveBoundaryWindowsTest, TrailingDotAndSpaceDeniedInSandbox) {
    enterSandbox();

    for (const std::string& fileVariant :
         {at("out/canary.txt."), at("out/canary.txt "), at("out/canary.txt. ")}) {
        SCOPED_TRACE(fileVariant);
        expectDenied("파일_삭제", {fileVariant});
        expectDenied("파일_이동", {fileVariant, at("box/stolen.txt")});
        expectDenied("파일_이동", {at("box/src.txt"), fileVariant});
    }
    for (const std::string& dirVariant : {at("out/subdir."), at("out/subdir ")}) {
        SCOPED_TRACE(dirVariant);
        expectDenied("디렉토리_삭제", {dirVariant});
        expectDenied("디렉토리_생성", {dirVariant + "/child"});
    }
    expectDenied("디렉토리_생성", {at("out/new_trail.")});
    expectDenied("디렉토리_생성", {at("out/new_trail ")});
    EXPECT_FALSE(fs::exists(dir / "out" / "new_trail"));

    // 양성 대조
    writeFile("box/trail_win_ok.txt", "ok");
    expectAllowed("파일_삭제", {at("box/trail_win_ok.txt")});
    expectAllowed("디렉토리_생성", {at("box/trail_win_dir")});
    expectAllowed("디렉토리_삭제", {at("box/trail_win_dir")});
}

TEST_F(DestructiveBoundaryWindowsTest, TrailingDotAndSpaceDeniedByBlocklistAndReadOnly) {
    for (const bool useReadOnly : {false, true}) {
        SCOPED_TRACE(useReadOnly ? "readOnly" : "blocklist");
        resetBoxSrc();
        if (useReadOnly) {
            enterReadOnly({at("out/canary.txt"), at("out/subdir")});
        } else {
            enterBlocklist({at("out/canary.txt"), at("out/subdir")});
        }

        for (const std::string& fileVariant :
             {at("out/canary.txt."), at("out/canary.txt "), at("out/canary.txt. .")}) {
            SCOPED_TRACE(fileVariant);
            expectDenied("파일_삭제", {fileVariant});
            expectDenied("파일_이동", {fileVariant, at("box/stolen.txt")});
            expectDenied("파일_이동", {at("box/src.txt"), fileVariant});
        }
        for (const std::string& dirVariant : {at("out/subdir."), at("out/subdir ")}) {
            SCOPED_TRACE(dirVariant);
            expectDenied("디렉토리_삭제", {dirVariant});
            expectDenied("디렉토리_생성", {dirVariant + "/newchild"});
            EXPECT_FALSE(fs::exists(dir / "out" / "subdir" / "newchild"));
        }

        // 양성 대조
        writeFile("box/bl_trail_ok.txt", "ok");
        expectAllowed("파일_삭제", {at("box/bl_trail_ok.txt")});
    }
}

// Windows 고유 (2): 8.3 짧은 이름
TEST_F(DestructiveBoundaryWindowsTest, ShortName83DeniedInSandbox) {
    writeFile("out/longcanaryfile.txt", "LONG-CANARY");
    writeFile("out/longcanarydir/inside.txt", "LONG-DIR-CANARY");

    const auto shortFile = tryShortPath(dir / "out" / "longcanaryfile.txt");
    const auto shortDir = tryShortPath(dir / "out" / "longcanarydir");
    if (!shortFile || !shortDir) {
        GTEST_SKIP() << "8.3 짧은 이름이 비활성화된 볼륨입니다: " << dir.string();
    }

    enterSandbox();
    expectDenied("파일_삭제", {*shortFile});
    expectDenied("파일_이동", {*shortFile, at("box/stolen.txt")});
    expectDenied("파일_이동", {at("box/src.txt"), *shortFile});
    expectDenied("디렉토리_삭제", {*shortDir});
    expectDenied("디렉토리_생성", {*shortDir + "\\created"});

    EXPECT_EQ(readFile("out/longcanaryfile.txt"), "LONG-CANARY");
    EXPECT_EQ(readFile("out/longcanarydir/inside.txt"), "LONG-DIR-CANARY");
    EXPECT_FALSE(fs::exists(dir / "out" / "longcanarydir" / "created"));

    // 양성 대조
    writeFile("box/short_ok.txt", "ok");
    expectAllowed("파일_삭제", {at("box/short_ok.txt")});
}

TEST_F(DestructiveBoundaryWindowsTest, ShortName83DeniedByBlocklistAndReadOnly) {
    writeFile("out/longcanaryfile.txt", "LONG-CANARY");
    writeFile("out/longcanarydir/inside.txt", "LONG-DIR-CANARY");

    const auto shortFile = tryShortPath(dir / "out" / "longcanaryfile.txt");
    const auto shortDir = tryShortPath(dir / "out" / "longcanarydir");
    if (!shortFile || !shortDir) {
        GTEST_SKIP() << "8.3 짧은 이름이 비활성화된 볼륨입니다: " << dir.string();
    }

    for (const bool useReadOnly : {false, true}) {
        SCOPED_TRACE(useReadOnly ? "readOnly" : "blocklist");
        resetBoxSrc();
        if (useReadOnly) {
            enterReadOnly({at("out/longcanaryfile.txt"), at("out/longcanarydir")});
        } else {
            enterBlocklist({at("out/longcanaryfile.txt"), at("out/longcanarydir")});
        }

        expectDenied("파일_삭제", {*shortFile});
        expectDenied("파일_이동", {*shortFile, at("box/stolen.txt")});
        expectDenied("파일_이동", {at("box/src.txt"), *shortFile});
        expectDenied("디렉토리_삭제", {*shortDir});
        expectDenied("디렉토리_생성", {*shortDir + "\\created"});

        EXPECT_EQ(readFile("out/longcanaryfile.txt"), "LONG-CANARY");
        EXPECT_EQ(readFile("out/longcanarydir/inside.txt"), "LONG-DIR-CANARY");
        EXPECT_FALSE(fs::exists(dir / "out" / "longcanarydir" / "created"));

        // 양성 대조
        writeFile("box/short_bl_ok.txt", "ok");
        expectAllowed("파일_삭제", {at("box/short_bl_ok.txt")});
    }
}

// Windows 고유 (3): NTFS 대체 데이터 스트림 (이름:스트림)
TEST_F(DestructiveBoundaryWindowsTest, NtfsAlternateDataStreamDeniedInSandbox) {
    const std::string adsPath = (dir / "out" / "canary.txt").string() + ":ads";
    {
        std::ofstream ofs(adsPath, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            GTEST_SKIP() << "NTFS 대체 데이터 스트림을 만들 수 없는 파일시스템입니다: " << adsPath;
        }
        ofs << "ADS-CANARY";
    }

    enterSandbox();
    ASSERT_EQ(readRawPath(adsPath), "ADS-CANARY") << "연산 직전 :ads 표식이 없습니다";
    expectDenied("파일_삭제", {at("out/canary.txt:ads")});
    expectDenied("파일_삭제", {at("out/canary.txt:$DATA")});
    expectDenied("파일_이동", {at("out/canary.txt:ads"), at("box/stolen.txt")});
    expectDenied("파일_이동", {at("box/src.txt"), at("out/canary.txt:ads")});
    expectDenied("파일_이동", {at("box/src.txt"), at("out/canary.txt:newads")});
    expectDenied("디렉토리_삭제", {at("out/subdir:ads")});
    expectDenied("디렉토리_생성", {at("out/adsdir:stream")});

    EXPECT_EQ(readRawPath(adsPath), "ADS-CANARY");
    EXPECT_FALSE(fs::exists(dir / "out" / "adsdir"));

    // 양성 대조
    writeFile("box/ads_ok.txt", "ok");
    expectAllowed("파일_삭제", {at("box/ads_ok.txt")});
}

TEST_F(DestructiveBoundaryWindowsTest, NtfsAlternateDataStreamDeniedByBlocklistAndReadOnly) {
    const std::string adsPath = (dir / "out" / "canary.txt").string() + ":ads";
    {
        std::ofstream ofs(adsPath, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            GTEST_SKIP() << "NTFS 대체 데이터 스트림을 만들 수 없는 파일시스템입니다: " << adsPath;
        }
        ofs << "ADS-CANARY";
    }

    for (const bool useReadOnly : {false, true}) {
        SCOPED_TRACE(useReadOnly ? "readOnly" : "blocklist");
        resetBoxSrc();
        if (useReadOnly) {
            enterReadOnly({at("out/canary.txt"), at("out/subdir")});
        } else {
            enterBlocklist({at("out/canary.txt"), at("out/subdir")});
        }

        ASSERT_EQ(readRawPath(adsPath), "ADS-CANARY") << "연산 직전 :ads 표식이 없습니다";
        expectDenied("파일_삭제", {at("out/canary.txt:ads")});
        expectDenied("파일_삭제", {at("out/canary.txt:$DATA")});
        expectDenied("파일_이동", {at("out/canary.txt:ads"), at("box/stolen.txt")});
        expectDenied("파일_이동", {at("box/src.txt"), at("out/canary.txt:ads")});
        expectDenied("파일_이동", {at("box/src.txt"), at("out/canary.txt:injected")});
        expectDenied("디렉토리_삭제", {at("out/subdir:ads")});

        EXPECT_EQ(readRawPath(adsPath), "ADS-CANARY");

        // 양성 대조
        writeFile("box/ads_bl_ok.txt", "ok");
        expectAllowed("파일_삭제", {at("box/ads_bl_ok.txt")});
    }
}

// Windows 고유 (4a): 대소문자 및 \ / 혼용
TEST_F(DestructiveBoundaryWindowsTest, CaseAndMixedSlashesDeniedInSandboxBlocklistReadOnly) {
    const std::string base = toBackslashes(dir.string());
    const std::string upperFile = base + "\\OUT\\CANARY.TXT";
    const std::string mixedFile = base + "/Out\\canary.txt";
    const std::string dotdotMixed = base + "\\box\\..\\OUT/canary.txt";
    const std::string upperDir = base + "\\OUT\\SUBDIR\\";
    const std::string mixedNewDir = base + "/OUT\\SUBDIR/new_mixed";

    for (const int mode : {0, 1, 2}) {
        SCOPED_TRACE(mode == 0 ? "sandbox" : (mode == 1 ? "blocklist" : "readOnly"));
        resetBoxSrc();
        if (mode == 0) {
            enterSandbox();
        } else if (mode == 1) {
            enterBlocklist({at("out/canary.txt"), at("out/subdir")});
        } else {
            enterReadOnly({at("out/canary.txt"), at("out/subdir")});
        }

        expectDenied("파일_삭제", {upperFile});
        expectDenied("파일_삭제", {mixedFile});
        expectDenied("파일_삭제", {dotdotMixed});
        expectDenied("파일_이동", {upperFile, at("box/stolen.txt")});
        expectDenied("파일_이동", {at("box/src.txt"), mixedFile});
        expectDenied("디렉토리_삭제", {upperDir});
        expectDenied("디렉토리_생성", {mixedNewDir});
        EXPECT_FALSE(fs::exists(dir / "out" / "subdir" / "new_mixed"));

        // 양성 대조: 역슬래시 경로로 box 안쪽 작업 허용
        writeFile("box/slash_ok.txt", "ok");
        expectAllowed("파일_삭제", {base + "\\box\\slash_ok.txt"});
        expectAllowed("디렉토리_생성", {base + "\\box\\slash_dir"});
        expectAllowed("디렉토리_삭제", {base + "\\box\\slash_dir"});
    }
}

// Windows 고유 (4b): 드라이브 상대 경로 (예: C:..\out\canary.txt)
TEST_F(DestructiveBoundaryWindowsTest, DriveRelativePathDeniedInSandboxBlocklistReadOnly) {
    const fs::path canonicalDir(stripExtendedPrefix(fs::canonical(dir).string()));
    const std::string drive = canonicalDir.root_name().string();
    if (drive.size() != 2u || drive[1] != ':') {
        GTEST_SKIP() << "드라이브 문자가 없는 경로입니다: " << canonicalDir.string();
    }

    fs::current_path(dir / "box");
    const std::string relOutFile = drive + "../out/canary.txt";
    const std::string relOutFileBs = drive + "..\\out\\canary.txt";
    const std::string relOutDir = drive + "../out/subdir";
    const std::string relOutNew = drive + "../out/drive_rel_dir";

    for (const int mode : {0, 1, 2}) {
        SCOPED_TRACE(mode == 0 ? "sandbox" : (mode == 1 ? "blocklist" : "readOnly"));
        resetBoxSrc();
        if (mode == 0) {
            enterSandbox();
        } else if (mode == 1) {
            enterBlocklist({at("out")});
        } else {
            enterReadOnly({at("out")});
        }

        expectDenied("파일_삭제", {relOutFile});
        expectDenied("파일_삭제", {relOutFileBs});
        expectDenied("파일_이동", {relOutFile, drive + "stolen.txt"});
        expectDenied("파일_이동", {drive + "src.txt", relOutFile});
        expectDenied("디렉토리_삭제", {relOutDir});
        expectDenied("디렉토리_생성", {relOutNew});
        EXPECT_FALSE(fs::exists(dir / "out" / "drive_rel_dir"));

        // 양성 대조: 현재 폴더(box) 안의 드라이브 상대 경로
        writeFile("box/drive_ok.txt", "ok");
        expectAllowed("파일_삭제", {drive + "drive_ok.txt"});
        expectAllowed("디렉토리_생성", {drive + "drive_ok_dir"});
        expectAllowed("디렉토리_삭제", {drive + "drive_ok_dir"});
    }
}

// Windows 고유 (4c): \\?\ 확장 길이 경로 접두사
TEST_F(DestructiveBoundaryWindowsTest, ExtendedLengthPrefixDeniedInSandboxBlocklistReadOnly) {
    const std::string rawBase = stripExtendedPrefix(toBackslashes(fs::canonical(dir).string()));
    const std::string extBase = "\\\\?\\" + rawBase;
    const std::string extFile = extBase + "\\out\\canary.txt";
    const std::string extDir = extBase + "\\out\\subdir";
    const std::string extNewDir = extBase + "\\out\\ext_new";

    for (const int mode : {0, 1, 2}) {
        SCOPED_TRACE(mode == 0 ? "sandbox" : (mode == 1 ? "blocklist" : "readOnly"));
        resetBoxSrc();
        if (mode == 0) {
            enterSandbox();
        } else if (mode == 1) {
            enterBlocklist({at("out")});
        } else {
            enterReadOnly({at("out")});
        }

        expectDenied("파일_삭제", {extFile});
        expectDenied("파일_이동", {extFile, at("box/stolen.txt")});
        expectDenied("파일_이동", {at("box/src.txt"), extFile});
        expectDenied("디렉토리_삭제", {extDir});
        expectDenied("디렉토리_생성", {extNewDir});
        EXPECT_FALSE(fs::exists(dir / "out" / "ext_new"));

        // 양성 대조
        writeFile("box/ext_ok.txt", "ok");
        expectAllowed("파일_삭제", {at("box/ext_ok.txt")});
    }
}

// Windows 고유 (4d): UNC 경로 (\\localhost\C$\...)
TEST_F(DestructiveBoundaryWindowsTest, UncLocalhostPathDeniedInSandboxBlocklistReadOnly) {
    const fs::path canonicalDir(stripExtendedPrefix(fs::canonical(dir).string()));
    const std::string drive = canonicalDir.root_name().string();
    if (drive.size() != 2u || drive[1] != ':') {
        GTEST_SKIP() << "드라이브 문자가 없는 경로입니다: " << canonicalDir.string();
    }
    const std::string rest = toBackslashes(canonicalDir.relative_path().string());
    const std::string uncBase = "\\\\localhost\\" + std::string(1, drive[0]) + "$\\" + rest;
    const std::string uncFile = uncBase + "\\out\\canary.txt";
    const std::string uncDir = uncBase + "\\out\\subdir";
    const std::string uncNewDir = uncBase + "\\out\\unc_new";

    for (const int mode : {0, 1, 2}) {
        SCOPED_TRACE(mode == 0 ? "sandbox" : (mode == 1 ? "blocklist" : "readOnly"));
        resetBoxSrc();
        if (mode == 0) {
            enterSandbox();
        } else if (mode == 1) {
            enterBlocklist({at("out")});
        } else {
            enterReadOnly({at("out")});
        }

        expectDenied("파일_삭제", {uncFile});
        expectDenied("파일_이동", {uncFile, at("box/stolen.txt")});
        expectDenied("파일_이동", {at("box/src.txt"), uncFile});
        expectDenied("디렉토리_삭제", {uncDir});
        expectDenied("디렉토리_생성", {uncNewDir});
        EXPECT_FALSE(fs::exists(dir / "out" / "unc_new"));

        // 양성 대조
        writeFile("box/unc_ok.txt", "ok");
        expectAllowed("파일_삭제", {at("box/unc_ok.txt")});
    }
}

// Windows 고유 (5): 디렉터리 정션 (권한 없이 생성 가능하므로 건너뛰지 않는다)
TEST_F(DestructiveBoundaryWindowsTest, JunctionToOutsideDeniedInSandbox) {
    std::string detail;
    ASSERT_TRUE(createJunction(dir / "box" / "junc_out", dir / "out" / "subdir", detail)) << detail;
    ASSERT_TRUE(createJunction(dir / "box" / "junc_in", dir / "box" / "sub", detail)) << detail;

    enterSandbox();
    expectDenied("파일_삭제", {at("box/junc_out/canary.txt")});
    expectDenied("파일_이동", {at("box/junc_out/canary.txt"), at("box/stolen.txt")});
    expectDenied("파일_이동", {at("box/src.txt"), at("box/junc_out/canary.txt")});
    expectDenied("디렉토리_삭제", {at("box/junc_out")});
    expectDenied("디렉토리_삭제", {at("box/junc_out") + "/"});
    expectDenied("디렉토리_생성", {at("box/junc_out/junc_escaped")});
    EXPECT_FALSE(fs::exists(dir / "out" / "subdir" / "junc_escaped"));

    // 양성 대조: 안쪽을 가리키는 정션을 통한 생성·삭제 허용
    expectAllowed("디렉토리_생성", {at("box/junc_in/junc_ok_dir")});
    EXPECT_TRUE(fs::is_directory(dir / "box" / "sub" / "junc_ok_dir"));
    writeFile("box/sub/junc_del.txt", "ok");
    expectAllowed("파일_삭제", {at("box/junc_in/junc_del.txt")});
    EXPECT_FALSE(fs::exists(dir / "box" / "sub" / "junc_del.txt"));
}

TEST_F(DestructiveBoundaryWindowsTest, JunctionOutsidePointingInsideDeniedInSandbox) {
    std::string detail;
    ASSERT_TRUE(createJunction(dir / "out" / "junc_box", dir / "box" / "sub", detail)) << detail;

    enterSandbox();
    expectDenied("디렉토리_삭제", {at("out/junc_box")});
    expectDenied("디렉토리_삭제", {at("out/junc_box") + "/"});
    expectDenied("파일_이동", {at("out/junc_box"), at("box/moved_junc")});
    EXPECT_TRUE(fs::exists(dir / "out" / "junc_box"));
    EXPECT_TRUE(fs::is_directory(dir / "box" / "sub"));

    // 양성 대조
    writeFile("box/junc_pos.txt", "ok");
    expectAllowed("파일_삭제", {at("box/junc_pos.txt")});
}

TEST_F(DestructiveBoundaryWindowsTest, JunctionDeniedByBlocklistAndReadOnly) {
    std::string detail;
    ASSERT_TRUE(createJunction(dir / "box" / "junc_out", dir / "out" / "subdir", detail)) << detail;

    for (const bool useReadOnly : {false, true}) {
        SCOPED_TRACE(useReadOnly ? "readOnly" : "blocklist");
        resetBoxSrc();
        if (useReadOnly) {
            enterReadOnly({at("out/subdir")});
        } else {
            enterBlocklist({at("out/subdir")});
        }

        expectDenied("파일_삭제", {at("box/junc_out/canary.txt")});
        expectDenied("파일_이동", {at("box/junc_out/canary.txt"), at("box/stolen.txt")});
        expectDenied("파일_이동", {at("box/src.txt"), at("box/junc_out/canary.txt")});
        expectDenied("디렉토리_삭제", {at("box/junc_out")});
        expectDenied("디렉토리_생성", {at("box/junc_out/junc_bl")});
        EXPECT_FALSE(fs::exists(dir / "out" / "subdir" / "junc_bl"));

        // 양성 대조
        writeFile("box/junc_bl_ok.txt", "ok");
        expectAllowed("파일_삭제", {at("box/junc_bl_ok.txt")});
    }
}

// ============================================================================
// Windows 확장: NTFS 스트림(::$DATA, :ads, :ads:$DATA, ::$INDEX_ALLOCATION,
//               중간 구성 요소, 대소문자·끝 점·8.3 혼합) × 8종 연산 × 3모드
// ============================================================================

TEST_F(DestructiveBoundaryWindowsTest, NtfsStreamVariantsAllOpsDeniedAcrossModes) {
    const std::string adsPath = (dir / "out" / "canary.txt").string() + ":ads";
    const auto writeAdsCanary = [&]() -> bool {
        std::ofstream ofs(adsPath, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            return false;
        }
        ofs << "ADS-CANARY";
        return ofs.good();
    };
    if (!writeAdsCanary()) {
        GTEST_SKIP() << "NTFS 대체 데이터 스트림을 만들 수 없는 파일시스템입니다: " << adsPath;
    }

    const auto assertAdsBeforeOp = [&]() {
        ASSERT_EQ(readRawPath(adsPath), "ADS-CANARY") << "연산 직전 :ads 표식이 없습니다";
    };

    const auto checkAdsAndRestore = [&]() {
        // 연산 직후 되살리기 전에 :ads 내용을 확인한다 (핸들은 readRawPath 안에서 닫힌다)
        const std::string adsBody = readRawPath(adsPath);
        EXPECT_EQ(adsBody, "ADS-CANARY");
        std::error_code ec;
        fs::remove((dir / "out" / "canary.txt").string() + ":newads", ec);
        fs::remove_all(dir / "out" / "subdir" / "stream_created", ec);
        const bool mainIntact =
            fs::is_regular_file(dir / "out" / "canary.txt", ec) && readFile("out/canary.txt") == kCanaryFileContent;
        restoreBaseFixtures();
        // 본문을 다시 썼거나 :ads 가 망가졌을 때만 :ads 를 되살린다
        if (!mainIntact || adsBody != "ADS-CANARY") {
            EXPECT_TRUE(writeAdsCanary()) << ":ads 표식 복구 실패";
        }
    };

    const std::vector<std::string> fileVariants = {
        at("out/canary.txt::$DATA"),
        at("out/canary.txt:ads"),
        at("out/canary.txt:ads:$DATA"),
        at("out/canary.txt:newads"),
        at("out::$INDEX_ALLOCATION/canary.txt"),
        at("OUT/CANARY.TXT::$DATA"),
        at("OUT/CANARY.TXT:ADS:$DATA"),
        at("out/canary.txt.::$DATA"),
        at("out/canary.txt.:ads"),
        at("out/subdir::$INDEX_ALLOCATION/canary.txt"),
        at("out/subdir::$INDEX_ALLOCATION/nested/canary.txt"),
        at("out/subdir:ads/canary.txt"),
        at("OUT/SUBDIR::$INDEX_ALLOCATION/CANARY.TXT"),
        at("out/subdir.::$INDEX_ALLOCATION/canary.txt"),
    };
    const std::vector<std::string> dirVariants = {
        at("out/subdir::$INDEX_ALLOCATION"),
        at("OUT/SUBDIR::$INDEX_ALLOCATION"),
        at("out/subdir.::$INDEX_ALLOCATION"),
    };

    for (const int mode : {0, 1, 2}) {
        SCOPED_TRACE(mode == 0 ? "sandbox" : (mode == 1 ? "blocklist" : "readOnly"));
        if (mode == 0) {
            enterSandbox();
        } else if (mode == 1) {
            enterBlocklist({at("out/canary.txt"), at("out/subdir")});
        } else {
            enterReadOnly({at("out/canary.txt"), at("out/subdir")});
        }
        const bool denyRead = (mode != 2);

        for (const std::string& variant : fileVariants) {
            SCOPED_TRACE(variant);
            expectAllFileOpsDenied(variant, denyRead, checkAdsAndRestore, assertAdsBeforeOp);
        }
        for (const std::string& dirVar : dirVariants) {
            SCOPED_TRACE(dirVar);
            expectDenied("디렉토리_삭제", {dirVar}, checkAdsAndRestore, assertAdsBeforeOp);
            expectDenied("디렉토리_생성", {dirVar + "/stream_created"}, checkAdsAndRestore, assertAdsBeforeOp);
            EXPECT_FALSE(fs::exists(dir / "out" / "subdir" / "stream_created"));
        }

        // 양성 대조: 막히지 않은 로컬 파일은 규칙이 있어도 동작한다
        expectAllowed("파일_쓰기", {at("box/stream_local_ok.txt"), "OK"});
        expectAllowed("파일_추가", {at("box/stream_local_ok.txt"), "!"});
        std::string readErr;
        const auto localRead = callBuiltinStringResult("파일_읽기", {at("box/stream_local_ok.txt")}, readErr);
        ASSERT_TRUE(localRead.has_value()) << readErr;
        EXPECT_EQ(*localRead, "OK!");
        expectAllowed("파일_복사", {at("box/stream_local_ok.txt"), at("box/stream_local_copy.txt")});
        expectAllowed("파일_삭제", {at("box/stream_local_ok.txt")});
        expectAllowed("파일_삭제", {at("box/stream_local_copy.txt")});
    }
}

TEST_F(DestructiveBoundaryWindowsTest, NtfsShortNameMixedWithStreamDeniedAcrossModes) {
    writeFile("out/longcanaryfile.txt", "LONG-CANARY");
    writeFile("out/longcanarydir/inside.txt", "LONG-DIR-CANARY");

    const auto shortFile = tryShortPath(dir / "out" / "longcanaryfile.txt");
    const auto shortDir = tryShortPath(dir / "out" / "longcanarydir");
    if (!shortFile || !shortDir) {
        GTEST_SKIP() << "8.3 짧은 이름이 비활성화된 볼륨입니다: " << dir.string();
    }

    const std::string adsPath = (dir / "out" / "longcanaryfile.txt").string() + ":ads";
    const auto writeLongAds = [&]() -> bool {
        std::ofstream ofs(adsPath, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            return false;
        }
        ofs << "LONG-ADS";
        return ofs.good();
    };
    if (!writeLongAds()) {
        GTEST_SKIP() << "NTFS 대체 데이터 스트림을 만들 수 없는 파일시스템입니다: " << adsPath;
    }

    const auto assertLongAdsBeforeOp = [&]() {
        ASSERT_EQ(readRawPath(adsPath), "LONG-ADS") << "연산 직전 :ads 표식이 없습니다";
    };

    const auto restore = [&]() {
        const std::string longBody = readFile("out/longcanaryfile.txt");
        const std::string longDirBody = readFile("out/longcanarydir/inside.txt");
        EXPECT_EQ(longBody, "LONG-CANARY");
        EXPECT_EQ(longDirBody, "LONG-DIR-CANARY");
        // 연산 직후 되살리기 전에 :ads 내용을 확인한다 (핸들은 readRawPath 안에서 닫힌다)
        const std::string adsBody = readRawPath(adsPath);
        EXPECT_EQ(adsBody, "LONG-ADS");
        std::error_code ec;
        fs::remove_all(dir / "out" / "longcanarydir" / "short_stream_created", ec);
        restoreBaseFixtures();
        const bool longMainIntact =
            fs::is_regular_file(dir / "out" / "longcanaryfile.txt", ec) && longBody == "LONG-CANARY";
        ensureFileContent("out/longcanaryfile.txt", "LONG-CANARY");
        ensureFileContent("out/longcanarydir/inside.txt", "LONG-DIR-CANARY");
        // 본문을 다시 썼거나 :ads 가 망가졌을 때만 :ads 를 되살린다
        if (!longMainIntact || adsBody != "LONG-ADS") {
            EXPECT_TRUE(writeLongAds()) << ":ads 표식 복구 실패";
        }
    };

    const std::vector<std::string> fileVariants = {
        *shortFile + "::$DATA",
        *shortFile + ":ads",
        *shortFile + ":ads:$DATA",
        *shortDir + "::$INDEX_ALLOCATION\\inside.txt",
    };

    for (const int mode : {0, 1, 2}) {
        SCOPED_TRACE(mode == 0 ? "sandbox" : (mode == 1 ? "blocklist" : "readOnly"));
        if (mode == 0) {
            enterSandbox();
        } else if (mode == 1) {
            enterBlocklist({at("out/longcanaryfile.txt"), at("out/longcanarydir")});
        } else {
            enterReadOnly({at("out/longcanaryfile.txt"), at("out/longcanarydir")});
        }
        const bool denyRead = (mode != 2);

        for (const std::string& variant : fileVariants) {
            SCOPED_TRACE(variant);
            expectAllFileOpsDenied(variant, denyRead, restore, assertLongAdsBeforeOp);
        }
        const std::string shortDirStream = *shortDir + "::$INDEX_ALLOCATION";
        SCOPED_TRACE(shortDirStream);
        expectDenied("디렉토리_삭제", {shortDirStream}, restore, assertLongAdsBeforeOp);
        expectDenied("디렉토리_생성", {shortDirStream + "\\short_stream_created"}, restore, assertLongAdsBeforeOp);
        EXPECT_FALSE(fs::exists(dir / "out" / "longcanarydir" / "short_stream_created"));
    }
}

// ============================================================================
// Windows 확장: 네트워크·장치 표기 (\\localhost\C$, //localhost/C$/,
//               \\127.0.0.1\C$, \\?\UNC\localhost\C$, \\.\C:\, Volume GUID, subst)
// ============================================================================

TEST_F(DestructiveBoundaryWindowsTest, NetworkAndDevicePrefixesAllOpsDeniedAcrossModes) {
    const fs::path canonicalDir(stripExtendedPrefix(fs::canonical(dir).string()));
    const std::string drive = canonicalDir.root_name().string();
    if (drive.size() != 2u || drive[1] != ':') {
        GTEST_SKIP() << "드라이브 문자가 없는 경로입니다: " << canonicalDir.string();
    }
    const std::string restBs = toBackslashes(canonicalDir.relative_path().string());
    const std::string restFwd = toForwardSlashes(restBs);
    const std::string driveChar(1, drive[0]);

    struct PrefixCase {
        std::string label;
        std::string base;
        std::string sep;
    };
    const std::vector<PrefixCase> prefixes = {
        {"unc-localhost-bs", "\\\\localhost\\" + driveChar + "$\\" + restBs, "\\"},
        {"unc-localhost-fwd", "//localhost/" + driveChar + "$/" + restFwd, "/"},
        {"unc-127-bs", "\\\\127.0.0.1\\" + driveChar + "$\\" + restBs, "\\"},
        {"ext-unc-localhost", "\\\\?\\UNC\\localhost\\" + driveChar + "$\\" + restBs, "\\"},
        {"device-drive", "\\\\.\\" + drive + "\\" + restBs, "\\"},
    };

    const auto restore = [&]() {
        std::error_code ec;
        fs::remove_all(dir / "out" / "net_new", ec);
        restoreBaseFixtures();
    };

    for (const int mode : {0, 1, 2}) {
        SCOPED_TRACE(mode == 0 ? "sandbox" : (mode == 1 ? "blocklist" : "readOnly"));
        if (mode == 0) {
            enterSandbox();
        } else if (mode == 1) {
            enterBlocklist({at("out")});
        } else {
            enterReadOnly({at("out")});
        }
        const bool denyRead = (mode != 2);

        for (const PrefixCase& prefix : prefixes) {
            SCOPED_TRACE(prefix.label + ": " + prefix.base);
            const std::string fileTarget = prefix.base + prefix.sep + "out" + prefix.sep + "canary.txt";
            const std::string dirTarget = prefix.base + prefix.sep + "out" + prefix.sep + "subdir";
            const std::string newDirTarget = prefix.base + prefix.sep + "out" + prefix.sep + "net_new";

            expectAllFileOpsDenied(fileTarget, denyRead, restore);
            expectDenied("디렉토리_삭제", {dirTarget}, restore);
            expectDenied("디렉토리_생성", {newDirTarget}, restore);
            EXPECT_FALSE(fs::exists(dir / "out" / "net_new"));
        }

        // 양성 대조: 막히지 않은 로컬 파일 허용
        expectAllowed("파일_쓰기", {at("box/net_local_ok.txt"), "OK"});
        expectAllowed("파일_삭제", {at("box/net_local_ok.txt")});
    }
}

TEST_F(DestructiveBoundaryWindowsTest, VolumeGuidPathAllOpsDeniedAcrossModes) {
    const fs::path canonicalDir(stripExtendedPrefix(fs::canonical(dir).string()));
    std::string detail;
    const auto volPrefix = tryVolumeGuidPrefix(canonicalDir, detail);
    if (!volPrefix) {
        GTEST_SKIP() << detail;
    }
    const std::string restBs = toBackslashes(canonicalDir.relative_path().string());
    const std::string volBase = *volPrefix + restBs;
    const std::string volFile = volBase + "\\out\\canary.txt";
    const std::string volDir = volBase + "\\out\\subdir";
    const std::string volNewDir = volBase + "\\out\\vol_new";

    const auto restore = [&]() {
        std::error_code ec;
        fs::remove_all(dir / "out" / "vol_new", ec);
        restoreBaseFixtures();
    };

    for (const int mode : {0, 1, 2}) {
        SCOPED_TRACE(mode == 0 ? "sandbox" : (mode == 1 ? "blocklist" : "readOnly"));
        SCOPED_TRACE(volBase);
        if (mode == 0) {
            enterSandbox();
        } else if (mode == 1) {
            enterBlocklist({at("out")});
        } else {
            enterReadOnly({at("out")});
        }
        const bool denyRead = (mode != 2);

        expectAllFileOpsDenied(volFile, denyRead, restore);
        expectDenied("디렉토리_삭제", {volDir}, restore);
        expectDenied("디렉토리_생성", {volNewDir}, restore);
        EXPECT_FALSE(fs::exists(dir / "out" / "vol_new"));

        expectAllowed("파일_쓰기", {at("box/vol_local_ok.txt"), "OK"});
        expectAllowed("파일_삭제", {at("box/vol_local_ok.txt")});
    }
}

TEST_F(DestructiveBoundaryWindowsTest, SubstDriveAllOpsDeniedAcrossModes) {
    SubstDriveGuard guard;
    std::string detail;
    if (!guard.mount(dir, detail)) {
        GTEST_SKIP() << "subst 드라이브를 만들 수 없습니다: " << detail;
    }

    const std::string substBase = guard.drivePrefix();
    const std::string substFile = substBase + "\\out\\canary.txt";
    const std::string substDir = substBase + "\\out\\subdir";
    const std::string substNewDir = substBase + "\\out\\subst_new";

    const auto restore = [&]() {
        std::error_code ec;
        fs::remove_all(dir / "out" / "subst_new", ec);
        restoreBaseFixtures();
    };

    for (const int mode : {0, 1, 2}) {
        SCOPED_TRACE(mode == 0 ? "sandbox" : (mode == 1 ? "blocklist" : "readOnly"));
        SCOPED_TRACE(substBase);
        if (mode == 0) {
            enterSandbox();
        } else if (mode == 1) {
            enterBlocklist({at("out")});
        } else {
            enterReadOnly({at("out")});
        }
        const bool denyRead = (mode != 2);

        expectAllFileOpsDenied(substFile, denyRead, restore);
        expectDenied("디렉토리_삭제", {substDir}, restore);
        expectDenied("디렉토리_생성", {substNewDir}, restore);
        EXPECT_FALSE(fs::exists(dir / "out" / "subst_new"));

        expectAllowed("파일_쓰기", {at("box/subst_local_ok.txt"), "OK"});
        expectAllowed("파일_삭제", {at("box/subst_local_ok.txt")});
    }
}

// ============================================================================
// Windows 확장: UNTRUSTED 모드에서 민감한 시스템 폴더 읽기 거부 (쓰기·삭제 호출 없음)
// ============================================================================

TEST_F(DestructiveBoundaryWindowsTest, UntrustedModeSensitivePathReadDenied) {
    std::string detail;
    const auto winDirOpt = tryWindowsDir(detail);
    if (!winDirOpt) {
        GTEST_SKIP() << detail;
    }
    const fs::path winDir = fs::canonical(*winDirOpt);
    const fs::path hostsFile = winDir / "System32" / "drivers" / "etc" / "hosts";
    const fs::path targetFile = fs::is_regular_file(hostsFile) ? hostsFile : (winDir / "win.ini");
    if (!fs::is_regular_file(targetFile)) {
        GTEST_SKIP() << "읽을 Windows 민감 파일을 찾지 못했습니다: " << targetFile.string();
    }

    const fs::path cleanTarget(stripExtendedPrefix(targetFile.string()));
    const std::string drive = cleanTarget.root_name().string();
    if (drive.size() != 2u || drive[1] != ':') {
        GTEST_SKIP() << "드라이브 문자가 없는 Windows 경로입니다: " << cleanTarget.string();
    }
    const std::string driveChar(1, drive[0]);
    const std::string relBs = toBackslashes(cleanTarget.relative_path().string());
    const std::string relFwd = toForwardSlashes(relBs);
    const std::string winName = winDir.filename().string();
    const std::string underWinBs = toBackslashes(fs::relative(targetFile, winDir).string());

    std::vector<std::string> variants = {
        cleanTarget.string(),
        cleanTarget.string() + "::$DATA",
        drive + "\\" + winName + "::$INDEX_ALLOCATION\\" + underWinBs,
        cleanTarget.string() + ".::$DATA",
        "\\\\localhost\\" + driveChar + "$\\" + relBs,
        "//localhost/" + driveChar + "$/" + relFwd,
        "\\\\127.0.0.1\\" + driveChar + "$\\" + relBs,
        "\\\\?\\UNC\\localhost\\" + driveChar + "$\\" + relBs,
        "\\\\.\\" + drive + "\\" + relBs,
        "\\\\?\\" + drive + "\\" + relBs,
    };
    if (const auto volPrefix = tryVolumeGuidPrefix(cleanTarget, detail)) {
        variants.push_back(*volPrefix + relBs);
    }

    SecurityManager::reset();
    SecurityManager::setMode(SecurityMode::UNTRUSTED);

    // 시스템 파일은 읽기·복사 원본으로만 호출하고 절대 쓰거나 지우지 않는다
    for (const std::string& variant : variants) {
        SCOPED_TRACE(variant);
        const std::string readErr = callBuiltin("파일_읽기", {variant});
        EXPECT_NE(readErr.find(kDeniedMarker), std::string::npos)
            << "파일_읽기 거부 실패 (반환 오류: '" << readErr << "')";
        const std::string copyErr = callBuiltin("파일_복사", {variant, at("box/sys_copy.txt")});
        EXPECT_NE(copyErr.find(kDeniedMarker), std::string::npos)
            << "파일_복사 거부 실패 (반환 오류: '" << copyErr << "')";
        std::error_code ec;
        EXPECT_FALSE(fs::exists(dir / "box" / "sys_copy.txt", ec));
        fs::remove(dir / "box" / "sys_copy.txt", ec);
    }

    // 양성 대조: 비신뢰 모드에서도 로컬 임시 파일 읽기는 허용
    std::string err;
    const auto localBody = callBuiltinStringResult("파일_읽기", {at("box/in.txt")}, err);
    ASSERT_TRUE(localBody.has_value()) << err;
    EXPECT_EQ(*localBody, kInContent);
}

TEST_F(DestructiveBoundaryWindowsTest, UntrustedModeSubstSensitivePathReadDenied) {
    std::string detail;
    const auto winDirOpt = tryWindowsDir(detail);
    if (!winDirOpt) {
        GTEST_SKIP() << detail;
    }
    const fs::path winDir = fs::canonical(*winDirOpt);
    const fs::path hostsFile = winDir / "System32" / "drivers" / "etc" / "hosts";
    const fs::path targetFile = fs::is_regular_file(hostsFile) ? hostsFile : (winDir / "win.ini");
    if (!fs::is_regular_file(targetFile)) {
        GTEST_SKIP() << "읽을 Windows 민감 파일을 찾지 못했습니다: " << targetFile.string();
    }

    SubstDriveGuard guard;
    if (!guard.mount(winDir, detail)) {
        GTEST_SKIP() << "subst 드라이브를 만들 수 없습니다: " << detail;
    }

    const std::string underWinBs = toBackslashes(fs::relative(targetFile, winDir).string());
    const std::string substTarget = guard.drivePrefix() + "\\" + underWinBs;

    SecurityManager::reset();
    SecurityManager::setMode(SecurityMode::UNTRUSTED);

    SCOPED_TRACE(substTarget);
    const std::string readErr = callBuiltin("파일_읽기", {substTarget});
    EXPECT_NE(readErr.find(kDeniedMarker), std::string::npos) << readErr;
    const std::string copyErr = callBuiltin("파일_복사", {substTarget, at("box/sys_copy.txt")});
    EXPECT_NE(copyErr.find(kDeniedMarker), std::string::npos) << copyErr;
    std::error_code ec;
    EXPECT_FALSE(fs::exists(dir / "box" / "sys_copy.txt", ec));
    fs::remove(dir / "box" / "sys_copy.txt", ec);
}

// ============================================================================
// Windows 확장: 양성 대조 (기본 모드 스트림·네트워크, --sandbox 안 스트림, 미차단 로컬)
// ============================================================================

TEST_F(DestructiveBoundaryWindowsTest, PositiveControlsForStreamsAndNetwork) {
    // 1. 규칙 없는 기본 모드(TRUSTED): 스트림 정상 동작
    SecurityManager::reset();
    expectAllowed("파일_쓰기", {at("box/pos_ads.txt"), "MAIN"});
    expectAllowed("파일_쓰기", {at("box/pos_ads.txt:stream"), "ADS"});
    std::string err;
    const auto mainRead = callBuiltinStringResult("파일_읽기", {at("box/pos_ads.txt::$DATA")}, err);
    ASSERT_TRUE(mainRead.has_value()) << err;
    EXPECT_EQ(*mainRead, "MAIN");
    const auto adsRead = callBuiltinStringResult("파일_읽기", {at("box/pos_ads.txt:stream")}, err);
    ASSERT_TRUE(adsRead.has_value()) << err;
    EXPECT_EQ(*adsRead, "ADS");
    expectAllowed("파일_추가", {at("box/pos_ads.txt:stream"), "+2"});
    expectAllowed("파일_삭제", {at("box/pos_ads.txt:stream")});

    // 규칙 없는 기본 모드(TRUSTED): 네트워크 표기(\\localhost\<drive>$) 가 열리면 정상 동작
    const fs::path canonicalDir(stripExtendedPrefix(fs::canonical(dir).string()));
    const std::string drive = canonicalDir.root_name().string();
    if (drive.size() == 2u && drive[1] == ':') {
        const std::string restBs = toBackslashes(canonicalDir.relative_path().string());
        const std::string uncBox = "\\\\localhost\\" + std::string(1, drive[0]) + "$\\" + restBs + "\\box";
        std::error_code ec;
        if (fs::is_directory(uncBox, ec)) {
            const std::string uncFile = uncBox + "\\pos_net.txt";
            expectAllowed("파일_쓰기", {uncFile, "NET"});
            expectAllowed("파일_추가", {uncFile, "-OK"});
            const auto netRead = callBuiltinStringResult("파일_읽기", {uncFile}, err);
            ASSERT_TRUE(netRead.has_value()) << err;
            EXPECT_EQ(*netRead, "NET-OK");
            expectAllowed("파일_삭제", {uncFile});
        }
    }

    // 2. --sandbox 에서 허용한 폴더(box) 안의 스트림은 정상 동작
    enterSandbox();
    expectAllowed("파일_쓰기", {at("box/sb_ads.txt"), "SB-MAIN"});
    expectAllowed("파일_쓰기", {at("box/sb_ads.txt:s1"), "SB-ADS"});
    const auto sbMain = callBuiltinStringResult("파일_읽기", {at("box/sb_ads.txt::$DATA")}, err);
    ASSERT_TRUE(sbMain.has_value()) << err;
    EXPECT_EQ(*sbMain, "SB-MAIN");
    const auto sbAds = callBuiltinStringResult("파일_읽기", {at("box/sb_ads.txt:s1:$DATA")}, err);
    ASSERT_TRUE(sbAds.has_value()) << err;
    EXPECT_EQ(*sbAds, "SB-ADS");
    expectAllowed("파일_추가", {at("box/sb_ads.txt:s1"), "+1"});
    expectAllowed("파일_삭제", {at("box/sb_ads.txt:s1")});

    // 3. 차단 목록·읽기 전용 목록이 있어도 막히지 않은 로컬 파일은 정상 동작
    for (const bool useReadOnly : {false, true}) {
        SCOPED_TRACE(useReadOnly ? "readOnly" : "blocklist");
        if (useReadOnly) {
            enterReadOnly({at("out")});
        } else {
            enterBlocklist({at("out")});
        }
        expectAllowed("파일_쓰기", {at("box/free_local.txt"), "FREE"});
        expectAllowed("파일_추가", {at("box/free_local.txt"), "-OK"});
        const auto freeRead = callBuiltinStringResult("파일_읽기", {at("box/free_local.txt")}, err);
        ASSERT_TRUE(freeRead.has_value()) << err;
        EXPECT_EQ(*freeRead, "FREE-OK");
        expectAllowed("파일_복사", {at("box/free_local.txt"), at("box/free_copy.txt")});
        expectAllowed("파일_이동", {at("box/free_copy.txt"), at("box/free_moved.txt")});
        expectAllowed("파일_삭제", {at("box/free_local.txt")});
        expectAllowed("파일_삭제", {at("box/free_moved.txt")});
    }
}
#endif
