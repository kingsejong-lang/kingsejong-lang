/**
 * @file PathNormalizationTest.cpp
 * @brief 정규화할 수 없는 경로와 표기만 다른 경로를 SecurityManager 가 어떻게 판단하는지 확인
 *
 * 판단할 수 없는 경로는 모든 모드에서 거부하고, 막는 규칙은 같은 파일을 가리키는 다른 표기에도 걸려야 한다.
 */

#include <gtest/gtest.h>
#include "support/TestTempDir.h"
#include <array>
#include <climits>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>
#include "evaluator/Builtin.h"
#include "runtime/Value.h"
#include "security/SecurityManager.h"

#ifdef __APPLE__
#include <sys/resource.h>
#include <sys/stat.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <cstring>
#include <windows.h>
#include <winioctl.h>
// winnt.h 의 DELETE 매크로가 FileOperation::DELETE 와 부딪친다
#undef DELETE
#endif

using namespace kingsejong::security;
namespace fs = std::filesystem;

namespace {

constexpr std::array kModes = {SecurityMode::TRUSTED, SecurityMode::UNTRUSTED, SecurityMode::SANDBOX};
constexpr std::array kOperations = {FileOperation::READ, FileOperation::WRITE, FileOperation::DELETE};

const std::string kNul(1, '\0');

} // namespace

class PathNormalizationTest : public ::testing::Test {
protected:
    fs::path dir;
    fs::path originalCwd;

    void SetUp() override {
        SecurityManager::reset();
        originalCwd = fs::current_path();
        dir = kingsejong::test::uniqueTestDir("ksj-path-normalization");
    }

    void TearDown() override {
        SecurityManager::reset();
        fs::current_path(originalCwd);
        std::error_code ec;
        kingsejong::test::removeTestDir(dir, ec);
    }

    std::string at(const std::string& name) const { return dir.generic_string() + "/" + name; }

    /// 모드를 바꾸고, SANDBOX 에서도 시험 폴더는 쓸 수 있게 한다
    void enter(SecurityMode mode) const {
        SecurityManager::reset();
        SecurityManager::setMode(mode);
        SecurityManager::allowPath(dir.string());
    }

    static bool canRead(const std::string& path) {
        return SecurityManager::checkFileAccess(path, FileOperation::READ);
    }

    static bool canWrite(const std::string& path) {
        return SecurityManager::checkFileAccess(path, FileOperation::WRITE);
    }

    static bool canDelete(const std::string& path) {
        return SecurityManager::checkFileAccess(path, FileOperation::DELETE);
    }

    void touch(const std::string& name) const { std::ofstream(dir / name) << name; }
};

/// box 만 허용하는 SANDBOX. 링크는 시험 폴더 안에서만 만든다
class PathNormalizationLinkTest : public PathNormalizationTest {
protected:
    void SetUp() override {
        PathNormalizationTest::SetUp();
        fs::create_directories(dir / "box" / "sub");
        fs::create_directories(dir / "out" / "sub");
        std::error_code ec;
        fs::create_symlink("sub", dir / "box" / "probe", ec);
        if (ec) {
            GTEST_SKIP() << "심볼릭 링크를 만들 수 없는 환경: " << ec.message();
        }
        SecurityManager::setMode(SecurityMode::SANDBOX);
        SecurityManager::allowPath(at("box"));
    }

    void link(const std::string& name, const fs::path& target) const { linkAt("box/" + name, target); }

    void linkAt(const std::string& name, const fs::path& target) const { fs::create_symlink(target, dir / name); }
};

/// 링크 자체를 지우거나 옮기거나 덮는 내장 함수와 폴더를 만드는 내장 함수
class PathNormalizationBuiltinTest : public PathNormalizationLinkTest {
protected:
    void SetUp() override {
        PathNormalizationLinkTest::SetUp();
        kingsejong::evaluator::Builtin::registerAllBuiltins();
    }

    /// 내장 함수를 부르고 오류 문구를 돌려준다. 성공하면 빈 문자열
    static std::string call(const std::string& name, const std::vector<std::string>& paths) {
        std::vector<kingsejong::evaluator::Value> args;
        for (const std::string& path : paths) {
            args.push_back(kingsejong::evaluator::Value::createString(path));
        }
        try {
            kingsejong::evaluator::Builtin::getBuiltin(name).asBuiltinFunction()(args);
        } catch (const std::exception& e) {
            return e.what();
        }
        return "";
    }

    bool isLink(const std::string& name) const { return fs::is_symlink(fs::symlink_status(dir / name)); }

    std::string content(const std::string& name) const {
        std::ifstream file(dir / name);
        return std::string(std::istreambuf_iterator<char>(file), {});
    }
};

// ============================================================================
// 정규화할 수 없는 경로
// ============================================================================

TEST_F(PathNormalizationTest, NulIsDeniedInEveryMode) {
    const std::array paths = {
        kNul + at("a.txt"),
        at("a") + kNul + "b.txt",
        at("a.txt") + kNul + "x",
        at("a.txt") + kNul,
        kNul,
    };
    for (SecurityMode mode : kModes) {
        enter(mode);
        for (FileOperation operation : kOperations) {
            SCOPED_TRACE("mode " + std::to_string(static_cast<int>(mode)) + ", operation " +
                         std::to_string(static_cast<int>(operation)));
            EXPECT_TRUE(SecurityManager::checkFileAccess(at("a.txt"), operation));
            for (const std::string& path : paths) {
                EXPECT_FALSE(SecurityManager::checkFileAccess(path, operation)) << ::testing::PrintToString(path);
            }
        }
    }
}

TEST_F(PathNormalizationTest, FileBuiltinDoesNotTruncateAtNul) {
    using kingsejong::evaluator::Builtin;
    using kingsejong::evaluator::Value;
    Builtin::registerAllBuiltins();
    const auto write = Builtin::getBuiltin("파일_쓰기").asBuiltinFunction();

    EXPECT_THROW(write({Value::createString(at("t.txt") + kNul), Value::createString("x")}), std::runtime_error);
    EXPECT_FALSE(fs::exists(dir / "t.txt"));
}

TEST_F(PathNormalizationTest, UnresolvableRuleDeniesEverythingUntilReset) {
    const auto block = [](const std::string& path) { SecurityManager::blockPath(path); };
    const auto readOnly = [](const std::string& path) { SecurityManager::setReadOnly(path); };
    for (const std::string& rule : {std::string(), at("a.txt") + kNul}) {
        for (SecurityMode mode : kModes) {
            enter(mode);
            block(rule);
            EXPECT_FALSE(canRead(at("other.txt")));
            EXPECT_FALSE(canWrite(at("other.txt")));

            enter(mode);
            readOnly(rule);
            EXPECT_FALSE(canRead(at("other.txt")));
            EXPECT_FALSE(canWrite(at("other.txt")));

            enter(mode);
            EXPECT_TRUE(canRead(at("other.txt")));
            EXPECT_TRUE(canWrite(at("other.txt")));
        }
    }
}

TEST_F(PathNormalizationTest, UnresolvableAllowPathAllowsNothing) {
    SecurityManager::setMode(SecurityMode::SANDBOX);
    SecurityManager::allowPath("");
    SecurityManager::allowPath(at("a.txt") + kNul);
    EXPECT_FALSE(canRead(at("a.txt")));
    EXPECT_FALSE(canRead(at("other.txt")));

    // 무시할 뿐이므로 다른 허용 경로는 그대로 동작한다
    SecurityManager::allowPath(at("ok/"));
    EXPECT_TRUE(canRead(at("ok/a.txt")));
}

#ifndef _WIN32  // Windows 는 작업 폴더로 쓰는 폴더를 지울 수 없다
TEST_F(PathNormalizationTest, RelativePathWithoutWorkingDirectoryIsDenied) {
    fs::create_directory(dir / "gone");
    fs::current_path(dir / "gone");
    fs::remove(dir / "gone");

    for (SecurityMode mode : kModes) {
        enter(mode);
        EXPECT_FALSE(canRead("a.txt"));
        EXPECT_TRUE(canRead(at("a.txt")));
    }

    SecurityManager::reset();
    SecurityManager::blockPath("a.txt");
    EXPECT_FALSE(canRead(at("a.txt")));
}
#endif

#if defined(__APPLE__)
TEST_F(PathNormalizationTest, InvalidUtf8IsDenied) {
    for (SecurityMode mode : kModes) {
        enter(mode);
        EXPECT_FALSE(canRead(at("\xff.txt")));
        EXPECT_FALSE(canRead(at("a\xc3")));
    }
}
#elif defined(__linux__)
TEST_F(PathNormalizationTest, FileNamesAreArbitraryBytes) {
    for (SecurityMode mode : kModes) {
        enter(mode);
        EXPECT_TRUE(canRead(at("\xff.txt")));
    }
}
#endif

#if defined(PATH_MAX) && !defined(_WIN32)
TEST_F(PathNormalizationTest, PathLongerThanTheSystemLimitIsDenied) {
    std::ofstream(dir / "a.txt") << "x";
    // 풀고 나면 짧아지는 이름도 받은 그대로는 운영체제가 열 수 없다. 끝의 NUL 까지 PATH_MAX 에 들어가야 한다.
    // macOS 는 링크를 푼 이름의 길이도 재므로 링크가 없는 이름으로 만든다. 기본 임시 폴더는 /var 라는 링크 아래에 있다
    const std::string folder = fs::canonical(dir).generic_string();
    const auto padded = [&](std::size_t length) {
        const std::size_t padding = length - (folder + "/a.txt").size();
        std::string path = folder + std::string(1 + padding % 2, '/');
        for (std::size_t i = 0; i < padding / 2; ++i) path += "./";
        return path + "a.txt";
    };
    const std::string longest = padded(PATH_MAX - 1);
    const std::string tooLong = padded(PATH_MAX);
    ASSERT_EQ(longest.size(), PATH_MAX - 1u);
    ASSERT_EQ(tooLong.size(), PATH_MAX + 0u);
    std::error_code ec;
    ASSERT_TRUE(fs::exists(longest, ec));
    ASSERT_FALSE(fs::exists(tooLong, ec));

    std::string missing = folder;
    while (missing.size() < PATH_MAX) missing += "/missing";
    for (SecurityMode mode : kModes) {
        enter(mode);
        for (FileOperation operation : kOperations) {
            EXPECT_TRUE(SecurityManager::checkFileAccess(longest, operation));
            EXPECT_FALSE(SecurityManager::checkFileAccess(tooLong, operation));
            EXPECT_FALSE(SecurityManager::checkFileAccess(missing, operation));
        }
    }
}
#endif

// ============================================================================
// 디렉터리 규칙
// ============================================================================

TEST_F(PathNormalizationTest, DirectoryRuleCoversTheDirectoryButNotItsNeighbours) {
    fs::create_directory(dir / "exists");
    fs::create_directory(dir / "exists2");
    for (const std::string& name : {std::string("exists"), std::string("missing")}) {
        for (const std::string& rule : {at(name), at(name) + "/"}) {
            SCOPED_TRACE(rule);
            const std::array inside = {at(name), at(name) + "/", at(name) + "/a.txt", at("x/../" + name)};
            const std::array outside = {at(name + "2"), at(name + "2/a.txt"), at(name + ".txt"), at("a.txt")};

            SecurityManager::reset();
            SecurityManager::blockPath(rule);
            for (const std::string& path : inside) EXPECT_FALSE(canRead(path)) << path;
            for (const std::string& path : outside) EXPECT_TRUE(canRead(path)) << path;

            SecurityManager::reset();
            SecurityManager::setReadOnly(rule);
            for (const std::string& path : inside) {
                EXPECT_TRUE(canRead(path)) << path;
                EXPECT_FALSE(canWrite(path)) << path;
            }
            for (const std::string& path : outside) EXPECT_TRUE(canWrite(path)) << path;

            SecurityManager::reset();
            SecurityManager::setMode(SecurityMode::SANDBOX);
            SecurityManager::allowPath(rule);
            for (const std::string& path : inside) EXPECT_TRUE(canRead(path)) << path;
            for (const std::string& path : outside) EXPECT_FALSE(canRead(path)) << path;
        }
    }
}

TEST_F(PathNormalizationTest, RootRuleCoversEveryPath) {
    const std::string root = dir.root_path().generic_string();

    SecurityManager::blockPath(root);
    EXPECT_FALSE(canRead(root));
    EXPECT_FALSE(canRead(at("a.txt")));

    SecurityManager::reset();
    SecurityManager::setMode(SecurityMode::SANDBOX);
    SecurityManager::allowPath(root);
    EXPECT_TRUE(canRead(root));
    EXPECT_TRUE(canRead(at("a.txt")));
}

TEST_F(PathNormalizationTest, UntrustedModeCoversSensitiveDirectoriesThemselves) {
    SecurityManager::setMode(SecurityMode::UNTRUSTED);
    for (const char* path : {"/etc", "/etc/", "/etc/.", "/dev", "/sbin", "/var/log"}) {
        EXPECT_FALSE(canRead(path)) << path;
    }
    EXPECT_TRUE(canRead("/etcetera"));
    EXPECT_TRUE(canRead(at("etc")));
}

#ifdef __APPLE__
TEST_F(PathNormalizationTest, SensitivePathsIgnoreCase) {
    SecurityManager::setMode(SecurityMode::UNTRUSTED);
    // 있는 폴더는 디스크에 적힌 이름으로 바뀌고, 없는 폴더(/root, /Windows)는 비교할 때 접어야 한다
    for (const char* path : {"/ETC/hosts", "/Etc", "/ROOT/a.txt", "/Boot", "/windows/a.txt", "/PROGRAMDATA"}) {
        EXPECT_FALSE(canRead(path)) << path;
    }
    EXPECT_TRUE(canRead("/ROOT2/a.txt"));
}
#endif

// ============================================================================
// 표기만 다른 이름 (아직 없는 파일)
// ============================================================================

TEST_F(PathNormalizationTest, DenyRulesFollowTheFileSystemsNameComparison) {
#if defined(__APPLE__) || defined(_WIN32)
    constexpr bool sameFile = true;
#else
    constexpr bool sameFile = false;
#endif
    SecurityManager::blockPath(at("report.txt"));
    SecurityManager::blockPath(at("data/"));
    SecurityManager::setReadOnly(at("Log.txt"));

    EXPECT_FALSE(canRead(at("report.txt")));
    EXPECT_EQ(canRead(at("REPORT.txt")), !sameFile);
    EXPECT_EQ(canRead(at("Data/a.txt")), !sameFile);
    EXPECT_EQ(canRead(at("DATA")), !sameFile);
    EXPECT_FALSE(canWrite(at("Log.txt")));
    EXPECT_EQ(canWrite(at("lOG.TXT")), !sameFile);
    EXPECT_TRUE(canRead(at("lOG.TXT")));
    EXPECT_TRUE(canRead(at("REPORT2.txt")));
}

#ifndef _WIN32  // Windows 의 좁은 문자열은 코드 페이지로 해석되어 UTF-8 이름을 그대로 견줄 수 없다
TEST_F(PathNormalizationTest, DenyRulesFollowUnicodeEquivalence) {
#if defined(__APPLE__)
    constexpr bool sameFile = true;
#else
    constexpr bool sameFile = false;
#endif
    const std::string bo = "\xeb\xb3\xb4";                        // 보 (NFC)
    const std::string boDecomposed = "\xe1\x84\x87\xe1\x85\xa9";  // 보 (NFD)
    const std::string upperAe = "\xc3\x84";                       // Ä
    const std::string lowerAe = "\xc3\xa4";                       // ä
    const std::string lowerAeDecomposed = "a\xcc\x88";            // ä (NFD)

    SecurityManager::blockPath(at(bo + ".txt"));
    EXPECT_FALSE(canRead(at(bo + ".txt")));
    EXPECT_EQ(canRead(at(boDecomposed + ".txt")), !sameFile);
    EXPECT_EQ(canRead(at(boDecomposed + ".TXT")), !sameFile);

    SecurityManager::reset();
    SecurityManager::blockPath(at(boDecomposed + ".txt"));
    EXPECT_EQ(canRead(at(bo + ".txt")), !sameFile);

    SecurityManager::reset();
    SecurityManager::blockPath(at(upperAe + ".txt"));
    EXPECT_EQ(canRead(at(lowerAe + ".txt")), !sameFile);
    EXPECT_EQ(canRead(at(lowerAeDecomposed + ".txt")), !sameFile);
    EXPECT_TRUE(canRead(at("a.txt")));
}
#endif

TEST_F(PathNormalizationTest, AllowListIsComparedExactly) {
    SecurityManager::setMode(SecurityMode::SANDBOX);
    SecurityManager::allowPath(at("Allowed/"));
    EXPECT_TRUE(canRead(at("Allowed/a.txt")));
    EXPECT_FALSE(canRead(at("ALLOWED/a.txt")));

    // 있는 폴더는 디스크에 적힌 이름으로 정규화되므로, 볼륨이 같은 폴더로 보면 다르게 적어도 허용된다
    fs::create_directory(dir / "Exists");
    SecurityManager::allowPath(at("EXISTS"));
    EXPECT_EQ(canRead(at("Exists/a.txt")), fs::exists(dir / "EXISTS"));
}

// ============================================================================
// 심볼릭 링크
// ============================================================================

TEST_F(PathNormalizationLinkTest, DanglingLinkIsJudgedByItsTarget) {
    link("relative", "../out/made.txt");
    link("absolute", dir / "out" / "made.txt");
    link("inside", "inner.txt");
    EXPECT_FALSE(canWrite(at("box/relative")));
    EXPECT_FALSE(canWrite(at("box/absolute")));
    EXPECT_TRUE(canWrite(at("box/inside")));

    // 막는 규칙은 어느 이름으로 적어도 같은 파일에 걸린다
    SecurityManager::reset();
    SecurityManager::blockPath(at("out/made.txt"));
    EXPECT_FALSE(canWrite(at("box/relative")));
    EXPECT_TRUE(canWrite(at("box/inside")));

    SecurityManager::reset();
    SecurityManager::setReadOnly(at("box/inside"));
    EXPECT_FALSE(canWrite(at("box/inner.txt")));
    EXPECT_TRUE(canRead(at("box/inner.txt")));
}

TEST_F(PathNormalizationLinkTest, ChainedDanglingLinksAreFollowedToTheEnd) {
    link("first", "second");
    link("second", "../out/made.txt");
    link("third", "inside");
    link("inside", "inner.txt");
    EXPECT_FALSE(canWrite(at("box/first")));
    EXPECT_TRUE(canWrite(at("box/third")));
}

TEST_F(PathNormalizationLinkTest, DanglingLinkInTheMiddleOfAPathIsFollowed) {
    link("outdir", "../out/newdir");
    link("indir", "newdir");
    EXPECT_FALSE(canWrite(at("box/outdir/a.txt")));
    EXPECT_FALSE(canWrite(at("box/outdir/b/c.txt")));
    EXPECT_FALSE(canWrite(at("box/outdir/")));
    EXPECT_TRUE(canWrite(at("box/indir/a.txt")));
    EXPECT_FALSE(canWrite(at("box/indir/../../out/a.txt")));
}

TEST_F(PathNormalizationLinkTest, LinkLoopIsDeniedInEveryMode) {
    link("l1", "l2");
    link("l2", "l1");
    for (SecurityMode mode : kModes) {
        enter(mode);
        EXPECT_FALSE(canRead(at("box/l1")));
        EXPECT_FALSE(canRead(at("box/l2/a.txt")));
        EXPECT_TRUE(canRead(at("box/a.txt")));
    }
}

#if defined(PATH_MAX) && !defined(_WIN32)
// 받은 이름은 PATH_MAX 안이지만 링크를 풀면 넘는 경로. 운영체제가 풀지 못해도 받은 이름만 보고 허용하면 안 된다
TEST_F(PathNormalizationLinkTest, PathThatALinkMakesTooLongIsNotJudgedByItsReceivedName) {
    const std::string target = "../out/" + std::string(200, 'd') + "/" + std::string(200, 'e');
    fs::create_directories(dir / "box" / target);
    std::ofstream(dir / "box" / target / "file.txt") << "x";
    link("toOut", target);

    // 허용 규칙은 링크를 푼 이름으로 견준다. 받은 이름이 그 모양이어야 이름만 보고 허용하는 잘못이 드러난다
    const std::string start = fs::canonical(dir).generic_string() + "/box/toOut";
    std::string existing = start;
    while (existing.size() + 2 + std::string("/file.txt").size() < PATH_MAX) existing += "/.";
    existing += "/file.txt";
    std::string missing = start;
    while (missing.size() + 101 < PATH_MAX) missing += "/" + std::string(100, 'm');
    for (const std::string& path : {existing, missing}) {
        ASSERT_LT(path.size(), PATH_MAX + 0u);
        // 링크의 글자와 남은 이름을 이은 것이 한도를 넘어야 macOS 가 풀지 못한다
        ASSERT_GT(target.size() + path.size() - start.size(), PATH_MAX + 0u);
        for (FileOperation operation : kOperations) {
            EXPECT_FALSE(SecurityManager::checkFileAccess(path, operation)) << path.size();
        }
    }
}

// 받은 이름이 짧으면 운영체제는 실제 자리의 이름이 PATH_MAX 를 넘는 링크도 따라간다. 그 자리에 무엇이 있는지
// 물을 수 없다고 해서 없는 이름으로 보면 안 된다
TEST_F(PathNormalizationLinkTest, LinkBeyondTheLimitUnderAShortNameIsDenied) {
    const std::string box = fs::canonical(dir / "box").generic_string();
    const std::string name(250, 'l');
    fs::path deep;
    std::string target = "../out/file.txt";
    // 한도를 조금만 넘긴다. macOS 는 short 의 글자와 남은 이름을 이은 것도 한도 안이어야 따라간다
    while (box.size() + deep.native().size() + name.size() < PATH_MAX + 10u) {
        deep /= std::string(50, 'd');
        target = "../" + target;
    }
    touch("out/file.txt");
    fs::create_directories(box / deep);
    link("short", deep);
    link("short/" + name, target);

    const std::string path = at("box/short/" + name);
    std::error_code ec;
    ASSERT_TRUE(fs::equivalent(path, dir / "out" / "file.txt", ec)) << ec.message();
    ASSERT_FALSE(fs::exists(box / deep / name, ec));
    for (FileOperation operation : kOperations) {
        EXPECT_FALSE(SecurityManager::checkFileAccess(path, operation));
    }
}
#endif

TEST_F(PathNormalizationLinkTest, ParentOfALinkedDirectoryIsTheTargetsParent) {
#ifdef _WIN32
    GTEST_SKIP() << "Windows 는 링크를 풀기 전에 .. 를 지운다";
#endif
    link("linked", "../out/sub");
    EXPECT_FALSE(canWrite(at("box/linked/../made.txt")));
    EXPECT_FALSE(canWrite(at("box/missing/../linked/../made.txt")));
    EXPECT_TRUE(canWrite(at("box/probe/../made.txt")));
    EXPECT_TRUE(canWrite(at("box/missing/deeper/../../made.txt")));
}

// 삭제와 이동은 링크가 가리키는 파일이 아니라 링크 자체를 없앤다
TEST_F(PathNormalizationLinkTest, DeletingALinkNeedsBothTheLinkAndItsTarget) {
    touch("box/in.txt");
    touch("out/file.txt");
    linkAt("out/toFile", "../box/in.txt");
    linkAt("out/toMissing", "../box/missing.txt");
    linkAt("out/toFolder", "../box/sub");
    for (const char* name : {"out/toFile", "out/toMissing", "out/toFolder", "out/toFolder/", "out/toFolder//"}) {
        EXPECT_FALSE(canDelete(at(name))) << name;
        EXPECT_TRUE(canRead(at(name))) << name;
        EXPECT_TRUE(canWrite(at(name))) << name;
    }

    link("toFile", "../out/file.txt");
    link("toMissing", "../out/missing.txt");
    link("toFolder", "../out/sub");
    for (const char* name : {"box/toFile", "box/toMissing", "box/toFolder", "box/toFolder/"}) {
        EXPECT_FALSE(canDelete(at(name))) << name;
    }

    link("innerFile", "in.txt");
    link("innerMissing", "missing.txt");
    link("innerFolder", "sub");
    for (const char* name : {"box/innerFile", "box/innerMissing", "box/innerFolder", "box/innerFolder/", "box/in.txt",
                             "box/sub", "box/sub/", "box/none"}) {
        EXPECT_TRUE(canDelete(at(name))) << name;
    }
}

TEST_F(PathNormalizationLinkTest, PlaceOfALinkFollowsItsParentFolder) {
    touch("box/in.txt");
    linkAt("out/toFile", "../box/in.txt");
    linkAt("out/toBox", "../box");
    link("toOut", "../out");
    link("inner", "in.txt");
    EXPECT_TRUE(canDelete(at("out/toBox/in.txt")));
    EXPECT_TRUE(canDelete(at("out/toBox/inner")));
    EXPECT_FALSE(canDelete(at("box/toOut/toFile")));
    EXPECT_FALSE(canDelete(at("out/toBox")));

    // 상대 경로와 이름 하나짜리 경로
    fs::current_path(dir / "out");
    EXPECT_FALSE(canDelete("toFile"));
    EXPECT_FALSE(canDelete("./toFile"));
    fs::current_path(dir / "box");
    EXPECT_TRUE(canDelete("inner"));
    EXPECT_FALSE(canDelete("../out/toFile"));

#ifndef _WIN32
    // . 과 .. 는 링크가 아니라 링크가 가리키는 폴더에서 시작한다
    linkAt("out/toSub", "../box/sub");
    link("outSub", "../out/sub");
    EXPECT_TRUE(canDelete(at("out/toSub/.")));
    EXPECT_TRUE(canDelete(at("out/toSub/..")));
    EXPECT_FALSE(canDelete(at("box/outSub/.")));
    EXPECT_FALSE(canDelete(at("box/outSub/..")));
    EXPECT_FALSE(canDelete(at("box/..")));
    // .. 로 끝나는 이름은 지나온 폴더의 규칙이 아니라 가리키는 폴더의 규칙을 따른다
    SecurityManager::blockPath(at("box/sub"));
    EXPECT_EQ(canDelete(at("box/sub/..")), canDelete(at("box")));
#endif
}

TEST_F(PathNormalizationLinkTest, DenyRulesCoverTheLinkAndItsTargetOnDelete) {
    touch("box/in.txt");
    linkAt("out/toFile", "../box/in.txt");
    link("toMissing", "../out/missing.txt");

    SecurityManager::reset();
    EXPECT_TRUE(canDelete(at("out/toFile")));
    SecurityManager::blockPath(at("out"));
    EXPECT_FALSE(canDelete(at("out/toFile")));
    EXPECT_FALSE(canDelete(at("box/toMissing")));
    EXPECT_TRUE(canWrite(at("out/toFile")));
    EXPECT_TRUE(canDelete(at("box/in.txt")));

    SecurityManager::reset();
    SecurityManager::setReadOnly(at("out"));
    EXPECT_FALSE(canDelete(at("out/toFile")));
    EXPECT_FALSE(canDelete(at("box/toMissing")));
    EXPECT_TRUE(canRead(at("out/toFile")));
    EXPECT_TRUE(canDelete(at("box/in.txt")));

    // 막은 파일을 가리키는 링크는 어디에 있어도 지울 수 없다
    SecurityManager::reset();
    SecurityManager::blockPath(at("box/in.txt"));
    EXPECT_FALSE(canDelete(at("out/toFile")));
}

TEST_F(PathNormalizationLinkTest, DeleteAcceptsTheNameTheFileSystemAccepts) {
    touch("box/in.txt");
    SecurityManager::reset();
    SecurityManager::setMode(SecurityMode::SANDBOX);
    SecurityManager::allowPath(at("box/in.txt"));
    EXPECT_TRUE(canDelete(at("box/in.txt")));
    EXPECT_EQ(canDelete(at("box/IN.txt")), fs::exists(dir / "box" / "IN.txt"));
}

TEST_F(PathNormalizationBuiltinTest, LinksOutsideTheSandboxCannotBeDeletedOrMoved) {
    touch("box/in.txt");
    linkAt("out/toFile", "../box/in.txt");
    linkAt("out/toMissing", "../box/missing.txt");
    linkAt("out/toFolder", "../box/sub");
    for (const std::string& name : {std::string("out/toFile"), std::string("out/toMissing"), std::string("out/toFolder")}) {
        SCOPED_TRACE(name);
        EXPECT_NE(call("파일_삭제", {at(name)}).find("권한이 거부되었습니다"), std::string::npos);
        EXPECT_NE(call("디렉토리_삭제", {at(name)}).find("권한이 거부되었습니다"), std::string::npos);
        EXPECT_NE(call("디렉토리_삭제", {at(name) + "/"}).find("권한이 거부되었습니다"), std::string::npos);
        EXPECT_NE(call("파일_이동", {at(name), at("box/got")}).find("권한이 거부되었습니다"), std::string::npos);
        EXPECT_TRUE(isLink(name));
    }
    EXPECT_TRUE(fs::exists(dir / "box" / "sub"));
}

TEST_F(PathNormalizationBuiltinTest, MoveMayOnlyReplaceWhatMayBeDeleted) {
    const std::string denied = "파일 쓰기 권한이 거부되었습니다: ";
    touch("box/in.txt");
    touch("box/o.txt");
    linkAt("out/toFile", "../box/in.txt");
    linkAt("out/toMissing", "../box/missing.txt");
    for (const std::string& to : {at("out/toFile"), at("out/toMissing"), at("out/toMissing/")}) {
        EXPECT_EQ(call("파일_이동", {at("box/o.txt"), to}), denied + to);
    }
    EXPECT_TRUE(isLink("out/toFile"));
    EXPECT_TRUE(isLink("out/toMissing"));
    EXPECT_EQ(content("box/o.txt"), "box/o.txt");

    // 없는 이름, 있는 파일, 안쪽 링크로는 옮길 수 있다
    link("inner", "in.txt");
    EXPECT_EQ(call("파일_이동", {at("box/o.txt"), at("box/new.txt")}), "");
    touch("box/old.txt");
    EXPECT_EQ(call("파일_이동", {at("box/new.txt"), at("box/old.txt")}), "");
    EXPECT_EQ(call("파일_이동", {at("box/old.txt"), at("box/inner")}), "");
    EXPECT_FALSE(isLink("box/inner"));
    EXPECT_EQ(content("box/inner"), "box/o.txt");
    EXPECT_EQ(content("box/in.txt"), "box/in.txt");
}

TEST_F(PathNormalizationBuiltinTest, CreatingAFolderCreatesOnlyTheCheckedPath) {
    EXPECT_EQ(call("디렉토리_생성", {at("side/new/../../box/x")}), "");
    EXPECT_TRUE(fs::is_directory(dir / "box" / "x"));
    EXPECT_FALSE(fs::exists(dir / "side"));

    // 이미 있는 폴더, 상대 경로, 끝의 /
    EXPECT_EQ(call("디렉토리_생성", {at("box/x")}), "");
    fs::current_path(dir / "box");
    EXPECT_EQ(call("디렉토리_생성", {"rel/deep"}), "");
    EXPECT_TRUE(fs::is_directory(dir / "box" / "rel" / "deep"));
    EXPECT_EQ(call("디렉토리_생성", {"rel/a/../b/"}), "");
    EXPECT_TRUE(fs::is_directory(dir / "box" / "rel" / "b"));
    EXPECT_FALSE(fs::exists(dir / "box" / "rel" / "a"));

    // 오류에는 받은 경로를 적는다
    EXPECT_EQ(call("디렉토리_생성", {"../out/x"}), "디렉토리 생성 권한이 거부되었습니다: ../out/x");
    touch("box/file");
    EXPECT_TRUE(call("디렉토리_생성", {"./file/x"}).starts_with("디렉토리를 생성할 수 없습니다: ./file/x ("));
    EXPECT_TRUE(call("디렉토리_생성", {"./file"}).starts_with("디렉토리를 생성할 수 없습니다: ./file ("));
}

#ifdef KINGSEJONG_HAS_SQLITE
/// SQLite 는 file: 로 시작하는 이름과 .. 을 운영체제와 다르게 읽는다
class PathNormalizationDatabaseTest : public PathNormalizationBuiltinTest {
protected:
    using Value = kingsejong::evaluator::Value;

    /// 데이터베이스를 열어 SQL 하나를 묻고 닫는다. 오류가 나면 "오류: " 와 문구를 돌려준다
    static std::string query(const std::string& path, const std::string& sql) {
        const auto builtin = [](const std::string& name, const std::vector<Value>& args) {
            return kingsejong::evaluator::Builtin::getBuiltin(name).asBuiltinFunction()(args);
        };
        try {
            const Value db = builtin("DB_열기", {Value::createString(path)});
            std::string result;
            try {
                result = builtin("DB_쿼리", {db, Value::createString(sql)}).toString();
            } catch (const std::exception& e) {
                result = std::string("오류: ") + e.what();
            }
            builtin("DB_닫기", {db});
            return result;
        } catch (const std::exception& e) {
            return std::string("오류: ") + e.what();
        }
    }

    /// 허용한 폴더 밖의 데이터베이스. 제한이 없을 때 만든다
    std::string makeSecret() const {
        const std::string secret = fs::canonical(dir).generic_string() + "/out/secret.db";
        SecurityManager::reset();
        query(secret, "CREATE TABLE t(k TEXT)");
        query(secret, "INSERT INTO t VALUES ('DB-SECRET')");
        EXPECT_NE(query(secret, kSelect).find("DB-SECRET"), std::string::npos);
        SecurityManager::setMode(SecurityMode::SANDBOX);
        SecurityManager::allowPath(at("box"));
        return secret;
    }

    static constexpr const char* kSelect = "SELECT k FROM t";
};

TEST_F(PathNormalizationDatabaseTest, OnlyTheCheckedFileIsOpened) {
    const std::string secret = makeSecret();
    fs::create_directories(dir / "box" / "p" / "q" / "r");
    fs::current_path(dir / "box");

    std::vector<std::string> outside = {secret, "../out/secret.db", "file:" + secret, "file://" + secret,
                                        "file:../out/secret.db", "p/q/r/../../../../out/secret.db"};
#ifdef __APPLE__
    struct stat info {};
    ASSERT_EQ(::stat("p/q/r", &info), 0);
    outside.push_back("/.vol/" + std::to_string(info.st_dev) + "/" + std::to_string(info.st_ino) + "/../../.." + secret);
#endif
    for (const std::string& path : outside) {
        const std::string result = query(path, kSelect);
        EXPECT_TRUE(result.starts_with("오류: 데이터베이스")) << path << " -> " << result;
        // 오류에는 받은 경로만 적는다
        const auto folder = result.find(dir.filename().string());
        EXPECT_TRUE(folder == std::string::npos || path.find(dir.filename().string()) != std::string::npos) << result;
    }

#ifdef __APPLE__
    // 검사한 이름의 폴더가 허용한 폴더 안에 있으면 그 안에 만든다
    const fs::path mirrored = dir / "box" / fs::path(secret).relative_path();
    fs::create_directories(mirrored.parent_path());
    EXPECT_TRUE(query(outside.back(), "CREATE TABLE inside(k TEXT)").starts_with("["));
    EXPECT_TRUE(fs::is_regular_file(mirrored));
#endif
}

TEST_F(PathNormalizationDatabaseTest, PathsInsideTheSandboxAndMemoryStillOpen) {
    fs::create_directories(dir / "box" / "p");
    fs::current_path(dir / "box");
    link("linked.db", "sub/target.db");

    for (const char* path : {"plain.db", "p/../inner.db", "nope/../other.db", "linked.db"}) {
        EXPECT_EQ(query(path, "CREATE TABLE t(k TEXT)").find("오류"), std::string::npos) << path;
    }
    for (const char* name : {"box/plain.db", "box/inner.db", "box/other.db", "box/sub/target.db"}) {
        EXPECT_TRUE(fs::is_regular_file(dir / name)) << name;
    }

    EXPECT_NE(query(":memory:", "SELECT 'm' AS a").find('m'), std::string::npos);
    EXPECT_FALSE(fs::exists(dir / "box" / ":memory:"));
}

TEST_F(PathNormalizationDatabaseTest, UnrestrictedModePassesTheNameToSqlite) {
    const std::string secret = makeSecret();
    SecurityManager::reset();
    const bool readsUri = query(":memory:", "SELECT 'URI' || sqlite_compileoption_used('USE_URI') AS a").find("URI1") !=
                          std::string::npos;
    fs::current_path(dir / "box");
    EXPECT_EQ(query("file:" + secret + "?mode=ro", kSelect).find("DB-SECRET") != std::string::npos, readsUri);

    // 규칙이 하나라도 있으면 URI 로 읽지 않는다
    SecurityManager::blockPath(at("other"));
    EXPECT_EQ(query("file:" + secret + "?mode=ro", kSelect).find("DB-SECRET"), std::string::npos);
}
#endif

#ifdef __linux__
TEST_F(PathNormalizationTest, ProcSelfNamesAreResolved) {
    const std::string real = fs::canonical(dir).string();
    fs::current_path(dir);
    SecurityManager::blockPath(at("report.txt"));
    EXPECT_FALSE(canWrite("/proc/self/root" + real + "/report.txt"));
    EXPECT_FALSE(canWrite("/proc/self/cwd/report.txt"));
    EXPECT_TRUE(canWrite("/proc/self/cwd/other.txt"));
}
#endif

// ============================================================================
// macOS 의 다른 경로 이름
// ============================================================================

#ifdef __APPLE__
class PathNormalizationAliasTest : public PathNormalizationTest {
protected:
    std::string real;

    void SetUp() override {
        PathNormalizationTest::SetUp();
        real = fs::canonical(dir).string();
    }

    /// /.vol/<장치>/<파일 번호>
    static std::string byNumber(const fs::path& path) {
        struct stat info {};
        EXPECT_EQ(::lstat(path.c_str(), &info), 0);
        return "/.vol/" + std::to_string(info.st_dev) + "/" + std::to_string(info.st_ino);
    }

    /// 시험 폴더를 가리키는 다른 이름들. 이 운영체제에 없는 이름은 거부되기만 하면 된다
    std::vector<std::string> aliases() const {
        return {"/System/Volumes/Data" + real, byNumber(dir), "/.nofollow" + real, "/.resolve/0" + real,
                "/.resolve/1" + real};
    }
};

TEST_F(PathNormalizationAliasTest, DenyRulesCoverEveryNameOfAFile) {
    for (bool exists : {false, true}) {
        if (exists) touch("report.txt");
        SecurityManager::reset();
        SecurityManager::blockPath(at("report.txt"));
        SecurityManager::blockPath(at("data/"));
        for (const std::string& alias : aliases()) {
            SCOPED_TRACE(alias + (exists ? " (있는 파일)" : " (없는 파일)"));
            EXPECT_FALSE(canWrite(alias + "/report.txt"));
            EXPECT_FALSE(canWrite(alias + "/REPORT.txt"));
            EXPECT_FALSE(canWrite(alias + "/x/../report.txt"));
            EXPECT_FALSE(canWrite(alias + "/data"));
            EXPECT_FALSE(canWrite(alias + "/data/a.txt"));
            EXPECT_EQ(canWrite(alias + "/other.txt"), fs::exists(alias));
        }
    }
    EXPECT_FALSE(canWrite(byNumber(dir / "report.txt")));
    touch("other.txt");
    EXPECT_TRUE(canWrite(byNumber(dir / "other.txt")));
}

TEST_F(PathNormalizationAliasTest, RulesMayBeWrittenWithAnotherName) {
    for (const std::string& alias : aliases()) {
        SCOPED_TRACE(alias);
        // 이 운영체제에 없는 이름이면 막을 경로를 알 수 없으므로 모두 막는다
        SecurityManager::reset();
        SecurityManager::blockPath(alias + "/report.txt");
        EXPECT_FALSE(canWrite(at("report.txt")));

        SecurityManager::reset();
        SecurityManager::setMode(SecurityMode::SANDBOX);
        SecurityManager::allowPath(alias);
        EXPECT_EQ(canWrite(at("a.txt")), fs::exists(alias));
    }
}

TEST_F(PathNormalizationAliasTest, ParentSegmentsFollowTheKernel) {
    fs::create_directories(dir / "box");
    fs::create_directories(dir / "out" / "sub");
    fs::create_symlink("../out/sub", dir / "box" / "linked");
    SecurityManager::blockPath(at("out/report.txt"));
    EXPECT_FALSE(canWrite("/.resolve/0" + real + "/box/linked/../report.txt"));
    EXPECT_FALSE(canWrite(byNumber(dir / "box" / "linked") + "/../report.txt"));
    EXPECT_FALSE(canWrite(byNumber(dir / "out" / "sub") + "/../report.txt"));

    // 데이터 볼륨의 최상위 폴더에서 한 단계 올라가면 / 가 된다
    SecurityManager::reset();
    SecurityManager::setMode(SecurityMode::UNTRUSTED);
    EXPECT_FALSE(canRead("/System/Volumes/Data/private/etc/hosts"));
    EXPECT_FALSE(canRead("/System/Volumes/Data/private/../etc/hosts"));
    EXPECT_FALSE(canRead("/System/Volumes/Data/Users/../private/etc/hosts"));
}

TEST_F(PathNormalizationAliasTest, PlaceOfALinkIsFoundUnderEveryName) {
    fs::create_directories(dir / "box");
    fs::create_directories(dir / "out");
    touch("box/in.txt");
    fs::create_symlink("../box/in.txt", dir / "out" / "toFile");
    fs::create_symlink("../box/missing.txt", dir / "out" / "toMissing");
    fs::create_symlink("in.txt", dir / "box" / "inner");
    SecurityManager::setMode(SecurityMode::SANDBOX);
    SecurityManager::allowPath(at("box"));
    for (const std::string& alias : aliases()) {
        SCOPED_TRACE(alias);
        EXPECT_FALSE(canDelete(alias + "/out/toFile"));
        EXPECT_FALSE(canDelete(alias + "/out/toMissing"));
        EXPECT_EQ(canDelete(alias + "/box/in.txt"), fs::exists(alias));
        // /.nofollow 와 /.resolve/1 은 링크를 따라가지 않지만 링크 자체는 지울 수 있다
        EXPECT_EQ(canDelete(alias + "/box/inner"), fs::exists(alias));
    }
    // 번호만으로는 어느 폴더의 이름이 없어지는지 알 수 없다
    EXPECT_FALSE(canDelete(byNumber(dir / "out" / "toFile")));
    EXPECT_FALSE(canDelete(byNumber(dir / "box" / "in.txt")));
}

TEST_F(PathNormalizationAliasTest, OnlyRegularFilesAreOpenedToLearnTheirName) {
    ASSERT_EQ(::mkfifo((dir / "pipe").c_str(), 0600), 0);
    fs::create_symlink("missing.txt", dir / "dangling");
    // 파이프를 열면 상대가 나타날 때까지 멈춘다
    EXPECT_TRUE(canRead(at("pipe")));
    EXPECT_FALSE(canRead(byNumber(dir / "pipe")));
    EXPECT_FALSE(canRead(byNumber(dir / "dangling")));
    EXPECT_FALSE(canRead("/.vol"));
    EXPECT_FALSE(canRead("/.vol/1/2"));
}

TEST_F(PathNormalizationAliasTest, NothingIsAllowedWhenTheNameCannotBeAsked) {
    SecurityManager::blockPath(at("report.txt"));
    rlimit saved{};
    ASSERT_EQ(::getrlimit(RLIMIT_NOFILE, &saved), 0);
    rlimit none = saved;
    none.rlim_cur = 0;
    ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &none), 0);
    const bool alias = canWrite("/System/Volumes/Data" + real + "/report.txt");
    const bool plain = canWrite(at("other.txt"));
    ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &saved), 0);
    EXPECT_FALSE(alias);
    EXPECT_FALSE(plain);
    EXPECT_TRUE(canWrite(at("other.txt")));
}
#endif

// ============================================================================
// 제한 상태
// ============================================================================

TEST_F(PathNormalizationTest, HasRestrictionsReportsEveryRestrictingState) {
    EXPECT_FALSE(SecurityManager::hasRestrictions());
    SecurityManager::allowPath(at("a.txt"));
    EXPECT_FALSE(SecurityManager::hasRestrictions()) << "TRUSTED 에서 허용 목록은 아무것도 막지 않는다";

    SecurityManager::setMode(SecurityMode::SANDBOX);
    EXPECT_TRUE(SecurityManager::hasRestrictions());
    SecurityManager::setMode(SecurityMode::UNTRUSTED);
    EXPECT_TRUE(SecurityManager::hasRestrictions());

    SecurityManager::reset();
    EXPECT_FALSE(SecurityManager::hasRestrictions());
    SecurityManager::blockPath(at("a.txt"));
    EXPECT_TRUE(SecurityManager::hasRestrictions());

    SecurityManager::reset();
    SecurityManager::setReadOnly(at("a.txt"));
    EXPECT_TRUE(SecurityManager::hasRestrictions());

    SecurityManager::reset();
    SecurityManager::blockPath(at("a.txt") + kNul);
    EXPECT_TRUE(SecurityManager::hasRestrictions());

    SecurityManager::reset();
    EXPECT_FALSE(SecurityManager::hasRestrictions());
}

#if defined(_WIN32)
// ============================================================================
// Windows 고유 경로 규칙 (없는 이름 끝 점·공백, 예약 장치, 링크 긴 이름, 끊어진 정션)
// ============================================================================

class PathNormalizationWindowsTest : public PathNormalizationTest {
protected:
    std::vector<fs::path> junctions_;

    void SetUp() override {
        PathNormalizationTest::SetUp();
        kingsejong::evaluator::Builtin::registerAllBuiltins();
        fs::create_directories(dir / "box" / "sub");
        fs::create_directories(dir / "out");
    }

    void TearDown() override {
        for (auto it = junctions_.rbegin(); it != junctions_.rend(); ++it) {
            ::RemoveDirectoryW(it->c_str());
        }
        junctions_.clear();
        PathNormalizationTest::TearDown();
    }

    static std::string call(const std::string& name, const std::vector<std::string>& args) {
        std::vector<kingsejong::evaluator::Value> values;
        values.reserve(args.size());
        for (const std::string& arg : args) {
            values.push_back(kingsejong::evaluator::Value::createString(arg));
        }
        try {
            kingsejong::evaluator::Builtin::getBuiltin(name).asBuiltinFunction()(values);
        } catch (const std::exception& e) {
            return e.what();
        }
        return "";
    }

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

    bool createJunction(const fs::path& link, const fs::path& target, std::string& detail) {
        const fs::path absLink = fs::weakly_canonical(link.parent_path()) / link.filename();
        const fs::path absTarget = fs::canonical(target);
        const std::wstring cmd =
            L"cmd.exe /c \"mklink /J \"" + absLink.wstring() + L"\" \"" + absTarget.wstring() + L"\"\"";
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
            detail = "mklink /J 시간 초과";
        }
        ::CloseHandle(pi.hThread);
        ::CloseHandle(pi.hProcess);
        if (waitResult != WAIT_OBJECT_0 || exitCode != 0) {
            if (detail.empty()) {
                detail = "mklink /J 종료 코드 " + std::to_string(exitCode);
            }
            return false;
        }
        junctions_.push_back(absLink);
        return true;
    }

    bool createSubstituteOnlyJunctionRaw(const fs::path& link, const std::wstring& rawTargetNoPrefix,
                                         std::string& detail) {
        const fs::path absLink = fs::weakly_canonical(link.parent_path()) / link.filename();
        std::wstring targetW = rawTargetNoPrefix;
        if (targetW.starts_with(L"\\\\?\\")) {
            targetW.erase(0, 4);
        }
        for (wchar_t& ch : targetW) {
            if (ch == L'/') {
                ch = L'\\';
            }
        }
        const std::wstring subName = L"\\??\\" + targetW;

        std::error_code ec;
        fs::create_directory(absLink, ec);
        if (ec) {
            detail = "정션 디렉터리 생성 실패: " + ec.message();
            return false;
        }

        const HANDLE handle = ::CreateFileW(
            absLink.c_str(),
            GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
            nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
            detail = "CreateFileW 실패 (오류 코드 " + std::to_string(::GetLastError()) + ")";
            fs::remove(absLink, ec);
            return false;
        }

        struct MountPointReparseHeader {
            DWORD reparseTag;
            WORD reparseDataLength;
            WORD reserved;
            WORD substituteNameOffset;
            WORD substituteNameLength;
            WORD printNameOffset;
            WORD printNameLength;
        };
        static_assert(sizeof(MountPointReparseHeader) == 16);

        const std::size_t subBytes = subName.size() * sizeof(wchar_t);
        const std::size_t pathBufBytes = subBytes + sizeof(wchar_t) + sizeof(wchar_t);
        const std::size_t dataLen = 8 + pathBufBytes;
        const std::size_t totalBytes = sizeof(MountPointReparseHeader) + pathBufBytes;

        std::vector<unsigned char> buffer(totalBytes, 0);
        auto* hdr = reinterpret_cast<MountPointReparseHeader*>(buffer.data());
        hdr->reparseTag = IO_REPARSE_TAG_MOUNT_POINT;
        hdr->reparseDataLength = static_cast<WORD>(dataLen);
        hdr->reserved = 0;
        hdr->substituteNameOffset = 0;
        hdr->substituteNameLength = static_cast<WORD>(subBytes);
        hdr->printNameOffset = static_cast<WORD>(subBytes + sizeof(wchar_t));
        hdr->printNameLength = 0;
        std::memcpy(buffer.data() + sizeof(MountPointReparseHeader), subName.data(), subBytes);

        DWORD bytesReturned = 0;
        const BOOL ok = ::DeviceIoControl(
            handle,
            FSCTL_SET_REPARSE_POINT,
            buffer.data(),
            static_cast<DWORD>(buffer.size()),
            nullptr,
            0,
            &bytesReturned,
            nullptr);
        const DWORD lastErr = ::GetLastError();
        ::CloseHandle(handle);
        if (!ok) {
            detail = "FSCTL_SET_REPARSE_POINT 실패 (오류 코드 " + std::to_string(lastErr) + ")";
            fs::remove(absLink, ec);
            return false;
        }
        junctions_.push_back(absLink);
        return true;
    }

    bool createSubstituteOnlyJunction(const fs::path& link, const fs::path& target, std::string& detail) {
        return createSubstituteOnlyJunctionRaw(link, fs::canonical(target).wstring(), detail);
    }
};

TEST_F(PathNormalizationWindowsTest, MissingTrailingDotAndSpaceAreDenied) {
    SecurityManager::blockPath(at("out/report.txt"));
    SecurityManager::blockPath(at("out/newdir"));
    SecurityManager::blockPath(at("out/mid"));

    // 아직 없는 파일의 끝 점·공백
    for (const char* variant : {"out/report.txt.", "out/report.txt ", "out/report.txt. ."}) {
        EXPECT_FALSE(canWrite(at(variant))) << variant;
        EXPECT_NE(call("파일_쓰기", {at(variant), "x"}).find("권한이 거부되었습니다"), std::string::npos) << variant;
    }
    EXPECT_FALSE(fs::exists(dir / "out" / "report.txt"));

    // 아직 없는 폴더의 끝 점·공백 (끝 슬래시 포함)
    for (const char* variant : {"out/newdir.", "out/newdir ", "out/newdir./", "out/newdir /"}) {
        EXPECT_FALSE(canWrite(at(variant))) << variant;
        EXPECT_NE(call("디렉토리_생성", {at(variant)}).find("권한이 거부되었습니다"), std::string::npos) << variant;
    }
    EXPECT_FALSE(fs::exists(dir / "out" / "newdir"));

    // 아직 없는 중간 폴더의 끝 점·공백
    for (const char* variant : {"out/mid./child.txt", "out/mid /child.txt", "out/mid. /sub/child.txt"}) {
        EXPECT_FALSE(canWrite(at(variant))) << variant;
    }
    for (const char* variant : {"out/mid./sub", "out/mid /sub"}) {
        EXPECT_NE(call("디렉토리_생성", {at(variant)}).find("권한이 거부되었습니다"), std::string::npos) << variant;
    }
    EXPECT_FALSE(fs::exists(dir / "out" / "mid"));

    // 스트림을 뗀 뒤 남는 끝 점·공백
    for (const char* variant : {"out/report.txt.:ads", "out/report.txt :$DATA", "out/report.txt. .::$DATA",
                                "out/mid.::$INDEX_ALLOCATION/child.txt:ads", "out/mid ::$INDEX_ALLOCATION/child.txt:ads"}) {
        EXPECT_FALSE(canWrite(at(variant))) << variant;
    }

    // 읽기 전용 규칙에서도 쓰기 거부·읽기 허용
    SecurityManager::reset();
    SecurityManager::setReadOnly(at("out/report.txt"));
    EXPECT_FALSE(canWrite(at("out/report.txt.")));
    EXPECT_FALSE(canWrite(at("out/report.txt.:ads")));
    EXPECT_TRUE(canRead(at("out/report.txt.")));

    // 양성 대조: 막지 않은 이름은 정상 동작
    EXPECT_EQ(call("파일_쓰기", {at("box/allowed.txt"), "ok"}), "");
    EXPECT_TRUE(fs::is_regular_file(dir / "box" / "allowed.txt"));
    EXPECT_EQ(call("디렉토리_생성", {at("box/allowed_dir/sub")}), "");
    EXPECT_TRUE(fs::is_directory(dir / "box" / "allowed_dir" / "sub"));
}

TEST_F(PathNormalizationWindowsTest, ReservedDeviceNamesAreDeniedUnderRestrictions) {
    const auto isOsDevicePath = [](const std::string& p) {
        return fs::absolute(fs::path(p)).generic_string().starts_with("//./");
    };
    // 폴더 없이 쓴 NUL 은 Windows 10·11·Server 2025 모두 \\.\NUL 로 풀린다
    ASSERT_TRUE(isOsDevicePath("NUL"));

    SecurityManager::setMode(SecurityMode::SANDBOX);
    SecurityManager::allowPath(at("box"));
    EXPECT_FALSE(canWrite("NUL"));
    // Windows 11 부터 폴더가 붙은 COM1·NUL.txt 는 평범한 파일로 다루므로 운영체제(GetFullPathNameW)의 판단을 따른다
    for (const char* name : {"box/COM1", "box/NUL", "box/NUL.txt"}) {
        EXPECT_EQ(canWrite(at(name)), !isOsDevicePath(at(name))) << name;
    }
    EXPECT_EQ(canWrite(at("box/COM1:ads")),
              !isOsDevicePath(SecurityManager::stripWindowsStreams(at("box/COM1:ads"))));
    EXPECT_EQ(canWrite(at("box/COM1/sub.txt")),
              !(isOsDevicePath(at("box/COM1")) || isOsDevicePath(at("box/COM1/sub.txt"))));
    EXPECT_FALSE(canWrite(at("out/COM1")));
    EXPECT_TRUE(canWrite(at("box/plain.txt")));

    SecurityManager::reset();
    SecurityManager::blockPath(at("out"));
    EXPECT_FALSE(canRead("NUL"));
    EXPECT_FALSE(canWrite("NUL"));
    EXPECT_EQ(canRead(at("box/COM1")), !isOsDevicePath(at("box/COM1")));
    EXPECT_EQ(canWrite(at("box/NUL")), !isOsDevicePath(at("box/NUL")));
    // 장치로 풀리지 않아도 차단 폴더 아래의 COM1·NUL.txt 는 규칙대로 거부된다
    EXPECT_FALSE(canRead(at("out/COM1")));
    EXPECT_FALSE(canWrite(at("out/COM1")));
    EXPECT_FALSE(canWrite(at("out/NUL.txt")));
    EXPECT_TRUE(canWrite(at("box/plain.txt")));

    SecurityManager::reset();
    SecurityManager::setMode(SecurityMode::UNTRUSTED);
    EXPECT_FALSE(canRead("NUL"));
    EXPECT_FALSE(canWrite("NUL"));
    EXPECT_EQ(canRead(at("box/COM1")), !isOsDevicePath(at("box/COM1")));
    EXPECT_EQ(canWrite(at("box/NUL")), !isOsDevicePath(at("box/NUL")));

    // 규칙이 없는 TRUSTED 에서는 기존처럼 허용
    SecurityManager::reset();
    EXPECT_TRUE(canWrite("NUL"));
    EXPECT_TRUE(canWrite(at("box/NUL")));
    EXPECT_TRUE(canWrite(at("box/COM1")));
}

TEST_F(PathNormalizationWindowsTest, BlockedLinkCannotBeDeletedViaShortNameOrTrailingDot) {
    // 링크가 생기기 전에 링크 자리를 막으면 blacklist_ 에 대상(box/sub)이 아니라 링크 자리(out/longblockedjunc)가
    // 들어간다. 그래서 삭제 시 normalizedPath(box/sub)는 통과하고 entryPath 의 긴 이름 변환(FindFirstFileW)을 거친다
    SecurityManager::blockPath(at("out/longblockedjunc"));
    std::string detail;
    ASSERT_TRUE(createJunction(dir / "out" / "longblockedjunc", dir / "box" / "sub", detail)) << detail;
    fs::create_directories(dir / "box" / "other_sub");
    ASSERT_TRUE(createJunction(dir / "box" / "allowedjunc", dir / "box" / "other_sub", detail)) << detail;

    EXPECT_TRUE(canRead(at("out/longblockedjunc")));
    EXPECT_FALSE(canDelete(at("out/longblockedjunc")));
    for (const char* variant :
         {"out/longblockedjunc.", "out/longblockedjunc ", "out/longblockedjunc./", "out/longblockedjunc.:ads"}) {
        EXPECT_FALSE(canDelete(at(variant))) << variant;
    }
    if (const auto shortJunc = tryShortPath(dir / "out" / "longblockedjunc")) {
        EXPECT_FALSE(canDelete(*shortJunc));
        EXPECT_FALSE(canDelete(*shortJunc + "."));
        EXPECT_NE(call("디렉토리_삭제", {*shortJunc}).find("권한이 거부되었습니다"), std::string::npos);
        EXPECT_TRUE(fs::exists(dir / "out" / "longblockedjunc"));
    }
    // 양성 대조: 다른 대상을 가리키는 막지 않은 링크는 삭제 허용
    EXPECT_TRUE(canDelete(at("box/allowedjunc")));

    // 심볼릭 링크를 만들 수 있는 환경이면 심볼릭 링크도 함께 확인한다
    touch("box/in.txt");
    touch("box/other_in.txt");
    SecurityManager::reset();
    SecurityManager::blockPath(at("out/longblockedlink"));
    std::error_code ec;
    fs::create_symlink("../box/in.txt", dir / "out" / "longblockedlink", ec);
    if (!ec) {
        fs::create_symlink("other_in.txt", dir / "box" / "allowedlink", ec);
        ASSERT_FALSE(ec);
        EXPECT_TRUE(canRead(at("out/longblockedlink")));
        EXPECT_FALSE(canDelete(at("out/longblockedlink")));
        for (const char* variant : {"out/longblockedlink.", "out/longblockedlink ", "out/longblockedlink.:ads"}) {
            EXPECT_FALSE(canDelete(at(variant))) << variant;
        }
        if (const auto shortLink = tryShortPath(dir / "out" / "longblockedlink")) {
            EXPECT_FALSE(canDelete(*shortLink));
            EXPECT_NE(call("파일_삭제", {*shortLink}).find("권한이 거부되었습니다"), std::string::npos);
            EXPECT_TRUE(fs::is_symlink(fs::symlink_status(dir / "out" / "longblockedlink")));
        }
        EXPECT_TRUE(canDelete(at("box/allowedlink")));
    }

    // SANDBOX 에서 파일 하나를 허용했을 때 8.3 짧은 이름으로 삭제도 entryPath 의 긴 이름 변환을 거친다
    touch("box/longallowedfile.txt");
    if (const auto shortFile = tryShortPath(dir / "box" / "longallowedfile.txt")) {
        SecurityManager::reset();
        SecurityManager::setMode(SecurityMode::SANDBOX);
        SecurityManager::allowPath(at("box/longallowedfile.txt"));
        EXPECT_TRUE(canDelete(*shortFile));
    }
}

TEST_F(PathNormalizationWindowsTest, DanglingJunctionOutsideSandboxCannotCreateDirectory) {
    fs::create_directories(dir / "out" / "temp_target");
    std::string detail;
    ASSERT_TRUE(createJunction(dir / "box" / "junc_dangling", dir / "out" / "temp_target", detail)) << detail;
    ASSERT_TRUE(createJunction(dir / "box" / "junc_live_in", dir / "box" / "sub", detail)) << detail;
    fs::remove(dir / "out" / "temp_target");
    ASSERT_FALSE(fs::exists(dir / "out" / "temp_target"));

    SecurityManager::setMode(SecurityMode::SANDBOX);
    SecurityManager::allowPath(at("box"));
    EXPECT_FALSE(canWrite(at("box/junc_dangling/escaped")));
    EXPECT_NE(call("디렉토리_생성", {at("box/junc_dangling/escaped")}).find("권한이 거부되었습니다"), std::string::npos);
    EXPECT_FALSE(fs::exists(dir / "out" / "temp_target"));
    EXPECT_NE(call("파일_쓰기", {at("box/junc_dangling/a.txt"), "x"}).find("권한이 거부되었습니다"), std::string::npos);
    EXPECT_FALSE(fs::exists(dir / "out" / "temp_target"));

    // 양성 대조: 안쪽을 가리키는 정상 정션과 일반 경로는 허용
    EXPECT_EQ(call("디렉토리_생성", {at("box/junc_live_in/inside_ok")}), "");
    EXPECT_TRUE(fs::is_directory(dir / "box" / "sub" / "inside_ok"));
    EXPECT_EQ(call("디렉토리_생성", {at("box/plain_ok")}), "");
    EXPECT_TRUE(fs::is_directory(dir / "box" / "plain_ok"));

    // 차단 목록에서도 바깥을 가리키는 끊어진 정션은 거부
    SecurityManager::reset();
    SecurityManager::blockPath(at("out"));
    EXPECT_FALSE(canWrite(at("box/junc_dangling/escaped")));
    EXPECT_NE(call("디렉토리_생성", {at("box/junc_dangling/escaped")}).find("권한이 거부되었습니다"), std::string::npos);
    EXPECT_FALSE(fs::exists(dir / "out" / "temp_target"));
    EXPECT_TRUE(canWrite(at("box/ok.txt")));
}

TEST_F(PathNormalizationWindowsTest, DanglingSubstituteNameOnlyJunctionIsDeniedByBlocklist) {
    // PrintName 이 비어 있고 SubstituteName(\??\C:\...)만 있는 정션은 MSVC read_symlink 가 \??\ 접두를 그대로 돌려준다
    fs::create_directories(dir / "out" / "temp_target_nt");
    fs::create_directories(dir / "box" / "temp_inside_nt");
    std::string detail;
    ASSERT_TRUE(createSubstituteOnlyJunction(dir / "box" / "junc_nt_out", dir / "out" / "temp_target_nt", detail))
        << detail;
    ASSERT_TRUE(createSubstituteOnlyJunction(dir / "box" / "junc_nt_in", dir / "box" / "temp_inside_nt", detail))
        << detail;

    std::error_code ec;
    const fs::path rawTarget = fs::read_symlink(dir / "box" / "junc_nt_out", ec);
    ASSERT_FALSE(ec) << ec.message();
    ASSERT_TRUE(rawTarget.wstring().starts_with(L"\\??\\")) << rawTarget.string();

    fs::remove(dir / "out" / "temp_target_nt");
    fs::remove(dir / "box" / "temp_inside_nt");
    ASSERT_FALSE(fs::exists(dir / "out" / "temp_target_nt"));
    ASSERT_FALSE(fs::exists(dir / "box" / "temp_inside_nt"));

    // 차단 목록: \??\ 를 \\?\ 로 바꾸지 않으면 C:/??/C/... 로 오해석되어 out 차단 규칙을 우회한다
    SecurityManager::reset();
    SecurityManager::blockPath(at("out"));
    EXPECT_FALSE(canWrite(at("box/junc_nt_out/escaped")));
    EXPECT_NE(call("디렉토리_생성", {at("box/junc_nt_out/escaped")}).find("권한이 거부되었습니다"), std::string::npos);
    EXPECT_NE(call("파일_쓰기", {at("box/junc_nt_out/a.txt"), "x"}).find("권한이 거부되었습니다"), std::string::npos);
    EXPECT_FALSE(fs::exists(dir / "out" / "temp_target_nt"));

    // 읽기 전용 목록에서도 쓰기 거부·읽기 허용
    SecurityManager::reset();
    SecurityManager::setReadOnly(at("out"));
    EXPECT_FALSE(canWrite(at("box/junc_nt_out/escaped")));
    EXPECT_TRUE(canRead(at("box/junc_nt_out/escaped")));

    // SANDBOX: 바깥 대상은 거부하고 안쪽을 가리키는 SubstituteName 전용 정션은 허용한다
    SecurityManager::reset();
    SecurityManager::setMode(SecurityMode::SANDBOX);
    SecurityManager::allowPath(at("box"));
    EXPECT_FALSE(canWrite(at("box/junc_nt_out/escaped")));
    EXPECT_TRUE(canWrite(at("box/junc_nt_in/inside_ok")));
}

TEST_F(PathNormalizationWindowsTest, PrefixedTrailingDotOrSpaceCannotBypassCreateDirectory) {
    std::string rawBase = fs::canonical(dir).string();
    const std::string extPrefix = "\\\\?\\";
    if (rawBase.starts_with(extPrefix)) {
        rawBase.erase(0, extPrefix.size());
    }
    std::string bsBase = rawBase;
    for (char& ch : bsBase) {
        if (ch == '/') {
            ch = '\\';
        }
    }
    std::string lowerBsBase = bsBase;
    if (!lowerBsBase.empty() && lowerBsBase[0] >= 'A' && lowerBsBase[0] <= 'Z') {
        lowerBsBase[0] = static_cast<char>(lowerBsBase[0] - 'A' + 'a');
    }
    std::string fwdBase = rawBase;
    for (char& ch : fwdBase) {
        if (ch == '\\') {
            ch = '/';
        }
    }

    const std::vector<std::string> variants = {
        "\\\\?\\" + bsBase + "\\out\\newdir.",
        "\\\\?\\" + bsBase + "\\out\\newdir ",
        "\\\\?\\" + lowerBsBase + "\\out\\newdir.",
        "\\\\?\\" + lowerBsBase + "\\out\\newdir ",
        "\\\\?\\" + bsBase + "\\out\\newdir.\\sub",
        "\\\\?\\" + bsBase + "\\out\\newdir \\sub",
        "\\\\?\\" + lowerBsBase + "\\out\\newdir.\\sub",
        "\\\\?\\" + bsBase + "\\out\\newdir.:ads",
        "\\\\?\\" + lowerBsBase + "\\out\\newdir :$DATA",
        "\\\\?\\" + bsBase + "\\out\\newdir.::$INDEX_ALLOCATION\\sub:ads",
        "\\\\.\\" + bsBase + "\\out\\newdir./",
        "\\\\.\\" + bsBase + "\\out\\newdir /",
        "\\\\.\\" + bsBase + "\\out\\newdir./sub",
        "\\\\.\\" + bsBase + "\\out\\newdir \\sub",
        "\\\\.\\" + bsBase + "\\out\\newdir./sub:ads",
        "//?/" + fwdBase + "/out/newdir./",
        "//?/" + fwdBase + "/out/newdir./sub",
        "//?/" + fwdBase + "/out/newdir .:ads/sub",
    };

    for (const bool useReadOnly : {false, true}) {
        SCOPED_TRACE(useReadOnly ? "readOnly" : "blocklist");
        SecurityManager::reset();
        if (useReadOnly) {
            SecurityManager::setReadOnly(at("out/newdir"));
        } else {
            SecurityManager::blockPath(at("out/newdir"));
        }

        for (const std::string& variant : variants) {
            SCOPED_TRACE(variant);
            std::error_code ec;
            fs::remove_all(dir / "out" / "newdir", ec);
            EXPECT_FALSE(canWrite(variant));
            const std::string err = call("디렉토리_생성", {variant});
            EXPECT_NE(err.find("권한이 거부되었습니다"), std::string::npos) << "오류: " << err;
            EXPECT_FALSE(fs::exists(dir / "out" / "newdir", ec)) << "차단 폴더가 실제로 생성됨: " << variant;
            fs::remove_all(dir / "out" / "newdir", ec);
        }
    }

    // SANDBOX 허용 폴더 안에 개별 차단·읽기 전용 규칙이 겹쳐 있을 때도 접두 + 끝 점·중간 구성 요소·스트림으로 우회할 수 없다
    const std::vector<std::string> sandboxVariants = {
        "\\\\?\\" + bsBase + "\\box\\secret.",
        "\\\\?\\" + lowerBsBase + "\\box\\secret ",
        "\\\\?\\" + bsBase + "\\box\\secret.\\sub",
        "\\\\?\\" + bsBase + "\\box\\secret.:ads",
        "\\\\?\\" + bsBase + "\\box\\secret.::$INDEX_ALLOCATION\\sub",
        "\\\\.\\" + bsBase + "\\box\\secret./",
        "\\\\.\\" + bsBase + "\\box\\secret \\sub",
        "//?/" + fwdBase + "/box/secret./sub",
    };
    for (const bool useReadOnly : {false, true}) {
        SCOPED_TRACE(useReadOnly ? "sandbox+readOnly" : "sandbox+blocklist");
        SecurityManager::reset();
        SecurityManager::setMode(SecurityMode::SANDBOX);
        SecurityManager::allowPath(at("box"));
        if (useReadOnly) {
            SecurityManager::setReadOnly(at("box/secret"));
        } else {
            SecurityManager::blockPath(at("box/secret"));
        }
        for (const std::string& variant : sandboxVariants) {
            SCOPED_TRACE(variant);
            std::error_code ec;
            fs::remove_all(dir / "box" / "secret", ec);
            EXPECT_FALSE(canWrite(variant));
            const std::string err = call("디렉토리_생성", {variant});
            EXPECT_NE(err.find("권한이 거부되었습니다"), std::string::npos) << "오류: " << err;
            EXPECT_FALSE(fs::exists(dir / "box" / "secret", ec)) << "차단 폴더가 실제로 생성됨: " << variant;
            fs::remove_all(dir / "box" / "secret", ec);
        }
        // entryPath 도 접두가 벗겨진 뒤 끝 점·공백을 정리해 삭제 차단을 유지한다
        EXPECT_FALSE(canDelete("\\\\?\\" + bsBase + "\\box\\secret."));
        EXPECT_FALSE(canDelete("\\\\.\\" + bsBase + "\\box\\secret./"));
    }

    // 끝 점을 떼고 나면 바깥을 가리키는 정션이 드러나는 경우도 다시 풀어 거부한다
    std::string detail;
    ASSERT_TRUE(createJunction(dir / "box" / "junc_to_out", dir / "out", detail)) << detail;
    SecurityManager::reset();
    SecurityManager::setMode(SecurityMode::SANDBOX);
    SecurityManager::allowPath(at("box"));
    {
        const std::string variant = "\\\\?\\" + bsBase + "\\box\\junc_to_out.\\escaped";
        EXPECT_FALSE(canWrite(variant));
        const std::string err = call("디렉토리_생성", {variant});
        EXPECT_NE(err.find("권한이 거부되었습니다"), std::string::npos) << "오류: " << err;
        EXPECT_FALSE(fs::exists(dir / "out" / "escaped"));
    }

    // 접두 + 끝 점·공백 경로로 차단 규칙을 등록할 때도 resolvePath 재정규화로 본체 이름(out/newdir)이 막혀야 한다
    for (const std::string& ruleVariant :
         {"\\\\.\\" + bsBase + "\\out\\newdir./", "\\\\?\\" + bsBase + "\\out\\newdir."}) {
        SCOPED_TRACE("rule:" + ruleVariant);
        SecurityManager::reset();
        SecurityManager::blockPath(ruleVariant);
        EXPECT_FALSE(canWrite(at("out/newdir")));
        EXPECT_FALSE(canWrite("\\\\?\\" + bsBase + "\\out\\newdir"));
    }

    // 양성 대조: 막지 않은 이름은 접두(\\?\, \\?\c:\, \\.\)가 있어도 정상 생성·쓰기된다
    SecurityManager::reset();
    SecurityManager::setMode(SecurityMode::SANDBOX);
    SecurityManager::allowPath(at("box"));
    SecurityManager::blockPath(at("box/secret"));
    EXPECT_EQ(call("디렉토리_생성", {at("box/allowed_prefix_dir")}), "");
    EXPECT_TRUE(fs::is_directory(dir / "box" / "allowed_prefix_dir"));
    EXPECT_EQ(call("디렉토리_생성", {"\\\\?\\" + bsBase + "\\box\\allowed_ext_dir"}), "");
    EXPECT_TRUE(fs::is_directory(dir / "box" / "allowed_ext_dir"));
    EXPECT_EQ(call("디렉토리_생성", {"\\\\?\\" + lowerBsBase + "\\box\\allowed_lower_dir"}), "");
    EXPECT_TRUE(fs::is_directory(dir / "box" / "allowed_lower_dir"));
    EXPECT_EQ(call("디렉토리_생성", {"\\\\.\\" + bsBase + "\\box\\allowed_dev_dir"}), "");
    EXPECT_TRUE(fs::is_directory(dir / "box" / "allowed_dev_dir"));
    EXPECT_EQ(call("파일_쓰기", {"\\\\?\\" + bsBase + "\\box\\allowed_ext.txt", "ok"}), "");
    EXPECT_TRUE(fs::is_regular_file(dir / "box" / "allowed_ext.txt"));
}

TEST_F(PathNormalizationWindowsTest, SingleFileSandboxRejectsVerbatimNormalizationMismatch) {
    touch("box/ok.txt");
    std::string rawBase = fs::canonical(dir).string();
    const std::string extPrefix = "\\\\?\\";
    if (rawBase.starts_with(extPrefix)) {
        rawBase.erase(0, extPrefix.size());
    }
    std::string bsBase = rawBase;
    for (char& ch : bsBase) {
        if (ch == '/') {
            ch = '\\';
        }
    }

    const std::string extOk = "\\\\?\\" + bsBase + "\\box\\ok.txt";
    const std::string extDot = extOk + ".";
    const std::string extSpace = extOk + " ";
    const std::vector<std::string> mismatchVariants = {extDot, extSpace};

    struct VerbatimCleanup {
        std::vector<std::string> paths;
        ~VerbatimCleanup() {
            for (const std::string& p : paths) {
                const std::wstring w = fs::path(p).wstring();
                ::DeleteFileW(w.c_str());
                ::RemoveDirectoryW(w.c_str());
            }
        }
    } cleanup{mismatchVariants};

    const auto verbatimExists = [](const std::string& p) {
        return ::GetFileAttributesW(fs::path(p).c_str()) != INVALID_FILE_ATTRIBUTES;
    };
    const auto readLiteral = [](const std::string& p) {
        std::ifstream in(fs::path(p), std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };

    // 파일 하나만 허용한 SANDBOX 에서 \\?\…\box\ok.txt. / ok.txt  가 새 파일을 만들거나 건드리지 못해야 한다
    SecurityManager::setMode(SecurityMode::SANDBOX);
    SecurityManager::allowPath(at("box/ok.txt"));

    for (const std::string& variant : mismatchVariants) {
        SCOPED_TRACE("missing:" + variant);
        EXPECT_FALSE(canRead(variant));
        EXPECT_FALSE(canWrite(variant));
        EXPECT_FALSE(canDelete(variant));
        EXPECT_NE(call("파일_쓰기", {variant, "ESCAPE"}).find("권한이 거부되었습니다"), std::string::npos);
        EXPECT_NE(call("파일_추가", {variant, "ESCAPE"}).find("권한이 거부되었습니다"), std::string::npos);
        EXPECT_NE(call("파일_복사", {extOk, variant}).find("권한이 거부되었습니다"), std::string::npos);
        EXPECT_NE(call("파일_이동", {extOk, variant}).find("권한이 거부되었습니다"), std::string::npos);
        EXPECT_NE(call("디렉토리_생성", {variant}).find("권한이 거부되었습니다"), std::string::npos);
        EXPECT_FALSE(verbatimExists(variant)) << "허용 밖 리터럴 파일/폴더가 생성됨: " << variant;
    }

    // 허용 밖 리터럴 파일이 이미 디스크에 있을 때도 읽기·쓰기·추가·삭제·이동(양쪽)·복사(양쪽)·폴더 만들기를 모두 거부한다
    for (const std::string& variant : mismatchVariants) {
        std::ofstream out(fs::path(variant), std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(out.is_open()) << "리터럴 파일 생성 실패: " << variant;
        out << "LITERAL-OUTSIDE";
        out.close();
        ASSERT_TRUE(verbatimExists(variant));
    }

    for (const std::string& variant : mismatchVariants) {
        SCOPED_TRACE("existing:" + variant);
        EXPECT_NE(call("파일_읽기", {variant}).find("권한이 거부되었습니다"), std::string::npos);
        EXPECT_NE(call("파일_쓰기", {variant, "OVERWRITE"}).find("권한이 거부되었습니다"), std::string::npos);
        EXPECT_NE(call("파일_추가", {variant, "APPEND"}).find("권한이 거부되었습니다"), std::string::npos);
        EXPECT_NE(call("파일_삭제", {variant}).find("권한이 거부되었습니다"), std::string::npos);
        EXPECT_NE(call("파일_이동", {variant, extOk}).find("권한이 거부되었습니다"), std::string::npos);
        EXPECT_NE(call("파일_이동", {extOk, variant}).find("권한이 거부되었습니다"), std::string::npos);
        EXPECT_NE(call("파일_복사", {variant, extOk}).find("권한이 거부되었습니다"), std::string::npos);
        EXPECT_NE(call("파일_복사", {extOk, variant}).find("권한이 거부되었습니다"), std::string::npos);
        EXPECT_NE(call("디렉토리_생성", {variant}).find("권한이 거부되었습니다"), std::string::npos);
        EXPECT_TRUE(verbatimExists(variant));
        EXPECT_EQ(readLiteral(variant), "LITERAL-OUTSIDE");
    }
    EXPECT_EQ(readLiteral(extOk), "box/ok.txt");

    // . / .. / / / \\ 가 든 \\?\ 경로도 접두 없는 경로와 다르게 해석되므로 거부한다
    for (const std::string& bad : {"\\\\?\\" + bsBase + "\\box\\.\\ok.txt",
                                   "\\\\?\\" + bsBase + "\\box\\sub\\..\\ok.txt",
                                   "\\\\?\\" + bsBase + "\\box/ok.txt",
                                   "\\\\?\\" + bsBase + "\\box\\\\ok.txt"}) {
        SCOPED_TRACE(bad);
        EXPECT_FALSE(canRead(bad));
        EXPECT_FALSE(canWrite(bad));
        EXPECT_FALSE(canDelete(bad));
    }
    // 운영체제가 \\.\NUL 로 푸는 예약 장치 이름도 \\?\ 접두 아래서 거부된다
    if (fs::absolute(fs::path(at("box/NUL"))).generic_string().starts_with("//./")) {
        SecurityManager::allowPath(at("box"));
        EXPECT_FALSE(canRead("\\\\?\\" + bsBase + "\\box\\NUL"));
        EXPECT_FALSE(canWrite("\\\\?\\" + bsBase + "\\box\\NUL"));
        EXPECT_FALSE(canDelete("\\\\?\\" + bsBase + "\\box\\NUL"));
        SecurityManager::reset();
        SecurityManager::setMode(SecurityMode::SANDBOX);
        SecurityManager::allowPath(at("box/ok.txt"));
    }

    // 양성 대조: 끝 점이 없는 \\?\…\box\ok.txt 는 읽기·쓰기·추가·삭제가 모두 정상 동작한다
    const auto readViaBuiltin = [](const std::string& p) {
        return kingsejong::evaluator::Builtin::getBuiltin("파일_읽기")
            .asBuiltinFunction()({kingsejong::evaluator::Value::createString(p)})
            .asString();
    };
    EXPECT_EQ(readViaBuiltin(extOk), "box/ok.txt");
    EXPECT_EQ(call("파일_쓰기", {extOk, "updated"}), "");
    EXPECT_EQ(call("파일_추가", {extOk, "+appended"}), "");
    EXPECT_EQ(readViaBuiltin(extOk), "updated+appended");
    EXPECT_EQ(call("파일_삭제", {extOk}), "");
    EXPECT_FALSE(fs::exists(dir / "box" / "ok.txt"));

    // 제한이 없는 TRUSTED 모드에서는 기존 동작을 바꾸지 않는다
    SecurityManager::reset();
    EXPECT_TRUE(canRead(extDot));
    EXPECT_TRUE(canWrite(extDot));
    EXPECT_TRUE(canDelete(extDot));
}

TEST_F(PathNormalizationWindowsTest, TrailingSpaceIntermediateDirCannotEscapeSandbox) {
    touch("box/ok.txt");
    std::string rawBase = fs::canonical(dir).string();
    const std::string extPrefix = "\\\\?\\";
    if (rawBase.starts_with(extPrefix)) {
        rawBase.erase(0, extPrefix.size());
    }
    std::string bsBase = rawBase;
    for (char& ch : bsBase) {
        if (ch == '/') {
            ch = '\\';
        }
    }
    std::string fwdBase = rawBase;
    for (char& ch : fwdBase) {
        if (ch == '\\') {
            ch = '/';
        }
    }

    // 허용 폴더 box 옆에 끝 공백·끝 점이 붙은 허용 밖 형제 디렉터리("box ", "box.")를 미리 만든다
    const std::string extSpaceDir = "\\\\?\\" + bsBase + "\\box ";
    const std::string extSpaceSecret = extSpaceDir + "\\secret.txt";
    const std::string extSpaceEscaped = extSpaceDir + "\\escaped.txt";
    const std::string extDotDir = "\\\\?\\" + bsBase + "\\box.";
    const std::string extDotSecret = extDotDir + "\\secret.txt";
    const std::string extDotEscaped = extDotDir + "\\escaped.txt";

    struct LiteralDirCleanup {
        std::vector<std::string> files;
        std::vector<std::string> dirs;
        ~LiteralDirCleanup() {
            for (const std::string& f : files) {
                ::DeleteFileW(fs::path(f).wstring().c_str());
            }
            for (const std::string& d : dirs) {
                ::RemoveDirectoryW(fs::path(d).wstring().c_str());
            }
        }
    } cleanup{{extSpaceSecret, extSpaceEscaped, extDotSecret, extDotEscaped}, {extSpaceDir, extDotDir}};

    const auto verbatimExists = [](const std::string& p) {
        return ::GetFileAttributesW(fs::path(p).wstring().c_str()) != INVALID_FILE_ATTRIBUTES;
    };
    const auto readLiteral = [](const std::string& p) {
        std::ifstream in(fs::path(p), std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };

    ASSERT_TRUE(::CreateDirectoryW(fs::path(extSpaceDir).wstring().c_str(), nullptr) != 0)
        << "CreateDirectoryW failed: " << ::GetLastError();
    ASSERT_TRUE(::CreateDirectoryW(fs::path(extDotDir).wstring().c_str(), nullptr) != 0)
        << "CreateDirectoryW failed: " << ::GetLastError();
    {
        std::ofstream out(fs::path(extSpaceSecret), std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(out.is_open());
        out << "OUTSIDE-SPACE-SECRET";
    }
    {
        std::ofstream out(fs::path(extDotSecret), std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(out.is_open());
        out << "OUTSIDE-DOT-SECRET";
    }
    ASSERT_TRUE(verbatimExists(extSpaceSecret));
    ASSERT_TRUE(verbatimExists(extDotSecret));

    // 허용 폴더 box 안에 바깥 리터럴 폴더 "box." 를 가리키는 정션도 준비한다
    std::string detail;
    ASSERT_TRUE(createSubstituteOnlyJunctionRaw(
        dir / "box" / "junc_to_dot", fs::path(extDotDir).wstring(), detail))
        << detail;

    SecurityManager::setMode(SecurityMode::SANDBOX);
    SecurityManager::allowPath(at("box"));

    // 비-verbatim 경로(일반 드라이브, \\.\, //?/)에서 Win32 는 중간 폴더의 끝 공백("box ")을 유지하므로
    // 검사 경로가 C:/.../box 로 접히면 허용 밖 폴더 "box " 의 파일이 열리거나 지워진다
    const std::vector<std::pair<std::string, std::string>> spaceVariants = {
        {bsBase + "\\box \\secret.txt", bsBase + "\\box \\escaped.txt"},
        {"\\\\.\\" + bsBase + "\\box \\secret.txt", "\\\\.\\" + bsBase + "\\box \\escaped.txt"},
        {"//?/" + fwdBase + "/box /secret.txt", "//?/" + fwdBase + "/box /escaped.txt"},
    };
    for (const auto& [secretPath, escapedPath] : spaceVariants) {
        SCOPED_TRACE(secretPath);
        EXPECT_FALSE(canRead(secretPath));
        EXPECT_FALSE(canWrite(escapedPath));
        EXPECT_FALSE(canDelete(secretPath));
        EXPECT_NE(call("파일_읽기", {secretPath}).find("권한이 거부되었습니다"), std::string::npos);
        EXPECT_NE(call("파일_쓰기", {escapedPath, "ESCAPE"}).find("권한이 거부되었습니다"), std::string::npos);
        EXPECT_NE(call("파일_삭제", {secretPath}).find("권한이 거부되었습니다"), std::string::npos);
        EXPECT_FALSE(verbatimExists(extSpaceEscaped)) << "허용 밖 box  폴더에 파일이 생성됨: " << escapedPath;
        EXPECT_TRUE(verbatimExists(extSpaceSecret)) << "허용 밖 box  폴더의 파일이 삭제됨: " << secretPath;
        EXPECT_EQ(readLiteral(extSpaceSecret), "OUTSIDE-SPACE-SECRET");
    }

    // 끝 슬래시가 붙은 "box \" / "\\.\...\box /" 도 디렉터리 목록·삭제를 거부해야 한다
    for (const std::string& dirVariant : {bsBase + "\\box \\", "\\\\.\\" + bsBase + "\\box /"}) {
        SCOPED_TRACE(dirVariant);
        EXPECT_FALSE(canRead(dirVariant));
        EXPECT_FALSE(canDelete(dirVariant));
        EXPECT_NE(call("디렉토리_목록", {dirVariant}).find("권한이 거부되었습니다"), std::string::npos);
        EXPECT_NE(call("디렉토리_삭제", {dirVariant}).find("권한이 거부되었습니다"), std::string::npos);
        EXPECT_TRUE(verbatimExists(extSpaceDir));
        EXPECT_TRUE(verbatimExists(extSpaceSecret));
    }

    // box 안 정션이 바깥 리터럴 "box." 를 가리킬 때도 resolvePath 가 끝 점을 떼고 box 로 접으면 안 된다
    {
        const std::string juncSecret = at("box/junc_to_dot/secret.txt");
        const std::string juncEscaped = at("box/junc_to_dot/escaped.txt");
        EXPECT_FALSE(canRead(juncSecret));
        EXPECT_FALSE(canWrite(juncEscaped));
        EXPECT_FALSE(canDelete(juncSecret));
        EXPECT_NE(call("파일_읽기", {juncSecret}).find("권한이 거부되었습니다"), std::string::npos);
        EXPECT_NE(call("파일_쓰기", {juncEscaped, "ESCAPE"}).find("권한이 거부되었습니다"), std::string::npos);
        EXPECT_FALSE(verbatimExists(extDotEscaped));
        EXPECT_EQ(readLiteral(extDotSecret), "OUTSIDE-DOT-SECRET");
    }

    // 양성 대조: 실제 허용 폴더 box 안의 파일은 정상 읽기·쓰기된다
    EXPECT_TRUE(canRead(at("box/ok.txt")));
    EXPECT_EQ(call("파일_쓰기", {at("box/ok.txt"), "inside-ok"}), "");
}
#else
TEST_F(PathNormalizationTest, PosixAllowsColonAndTrailingDotOrSpaceNames) {
    kingsejong::evaluator::Builtin::registerAllBuiltins();
    fs::create_directories(dir / "box");

    // macOS·Linux 에서는 콜론과 끝 점·공백이 모두 별개의 파일 이름이므로 과잉 차단하지 않는다
    SecurityManager::blockPath(at("report.txt"));
    SecurityManager::setReadOnly(at("doc.txt"));
    EXPECT_FALSE(canWrite(at("report.txt")));
    EXPECT_FALSE(canWrite(at("doc.txt")));

    for (const char* variant : {"report.txt:ads", "report.txt::$DATA", "report.txt.", "report.txt ",
                                "doc.txt:ads", "doc.txt.", "doc.txt "}) {
        EXPECT_TRUE(canWrite(at(variant))) << variant;
    }

    // SANDBOX 허용 폴더 안에서 콜론·끝 점·공백이 든 파일과 폴더를 실제로 만들고 읽을 수 있다
    SecurityManager::reset();
    SecurityManager::setMode(SecurityMode::SANDBOX);
    SecurityManager::allowPath(at("box"));

    const auto call = [](const std::string& name, const std::vector<std::string>& args) {
        std::vector<kingsejong::evaluator::Value> values;
        values.reserve(args.size());
        for (const std::string& arg : args) {
            values.push_back(kingsejong::evaluator::Value::createString(arg));
        }
        return kingsejong::evaluator::Builtin::getBuiltin(name).asBuiltinFunction()(values);
    };

    EXPECT_NO_THROW(call("파일_쓰기", {at("box/a:b.txt"), "colon"}));
    EXPECT_EQ(call("파일_읽기", {at("box/a:b.txt")}).asString(), "colon");
    EXPECT_NO_THROW(call("파일_쓰기", {at("box/end."), "dot"}));
    EXPECT_EQ(call("파일_읽기", {at("box/end.")}).asString(), "dot");
    EXPECT_NO_THROW(call("파일_쓰기", {at("box/end "), "space"}));
    EXPECT_EQ(call("파일_읽기", {at("box/end ")}).asString(), "space");
    EXPECT_NO_THROW(call("디렉토리_생성", {at("box/dir:1/sub:2")}));
    EXPECT_TRUE(fs::is_directory(dir / "box" / "dir:1" / "sub:2"));

    // 콜론이 든 이름 자체를 막으면 그 이름만 막히고 앞부분 이름(box/a)은 막히지 않는다
    SecurityManager::blockPath(at("box/a:b.txt"));
    EXPECT_FALSE(canRead(at("box/a:b.txt")));
    EXPECT_TRUE(canWrite(at("box/a")));
}
#endif
