/**
 * @file PathNormalizationOracleTest.cpp
 * @brief Windows 에서 checkFileAccess 가 허용한 경로를 실제로 CreateFileW·디렉토리_생성으로
 *        열고 만들어, 커널이 열어 준 진짜 경로(GetFinalPathNameByHandleW)가 정책 범위 안인지 검증한다
 */

#include <gtest/gtest.h>

#if defined(_WIN32)

#include "evaluator/Builtin.h"
#include "runtime/Value.h"
#include "security/SecurityManager.h"
#include "support/TestTempDir.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winioctl.h>
// winnt.h 의 DELETE 매크로가 FileOperation::DELETE 와 부딪친다
#undef DELETE

using namespace kingsejong::security;
namespace fs = std::filesystem;

namespace {

std::wstring lowerInvariant(const std::wstring& input) {
    if (input.empty()) {
        return {};
    }
    const int needed = ::LCMapStringEx(
        LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, input.data(), static_cast<int>(input.size()), nullptr, 0, nullptr,
        nullptr, 0);
    if (needed <= 0) {
        std::wstring out = input;
        for (wchar_t& ch : out) {
            if (ch >= L'A' && ch <= L'Z') {
                ch = static_cast<wchar_t>(ch - L'A' + L'a');
            }
        }
        return out;
    }
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    const int written = ::LCMapStringEx(
        LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, input.data(), static_cast<int>(input.size()), out.data(), needed,
        nullptr, nullptr, 0);
    if (written <= 0) {
        return input;
    }
    out.resize(static_cast<std::size_t>(written));
    return out;
}

/// GetFinalPathNameByHandleW 결과를 비교용 정규 형태(소문자, `/` 구분자, `\\?\` 제거)로 통일한다
std::wstring normalizeFinalWidePath(std::wstring raw) {
    if (raw.starts_with(L"\\\\?\\UNC\\")) {
        raw = L"\\\\" + raw.substr(8);
    } else if (raw.starts_with(L"\\\\?\\")) {
        raw.erase(0, 4);
    }
    for (wchar_t& ch : raw) {
        if (ch == L'\\') {
            ch = L'/';
        }
    }
    while (raw.size() > 3 && raw.back() == L'/') {
        raw.pop_back();
    }
    return lowerInvariant(raw);
}

/// GetFinalPathNameByHandleW 가 돌려준 정규 경로에서 드라이브 문자 콜론(X:/)만 남기고
/// 스트림 표기(:s, :s:$DATA, ::$DATA, ::$INDEX_ALLOCATION 등)를 떼어 본체 파일 경로를 구한다.
/// 제품 코드(SecurityManager::stripWindowsStreams)를 부르지 않고 독립 구현한다.
std::wstring stripStreamFromFinalPath(const std::wstring& normalizedFinalW) {
    std::size_t start = 0;
    if (normalizedFinalW.size() >= 3 &&
        ((normalizedFinalW[0] >= L'a' && normalizedFinalW[0] <= L'z') ||
         (normalizedFinalW[0] >= L'A' && normalizedFinalW[0] <= L'Z')) &&
        normalizedFinalW[1] == L':' && normalizedFinalW[2] == L'/') {
        start = 3;
    }

    std::wstring base;
    base.reserve(normalizedFinalW.size());
    base.append(normalizedFinalW, 0, start);

    bool inStream = false;
    for (std::size_t i = start; i < normalizedFinalW.size(); ++i) {
        const wchar_t ch = normalizedFinalW[i];
        if (ch == L'/') {
            inStream = false;
            base.push_back(ch);
        } else if (ch == L':') {
            inStream = true;
        } else if (!inStream) {
            base.push_back(ch);
        }
    }
    while (base.size() > 3 && base.back() == L'/') {
        base.pop_back();
    }
    return base;
}

std::optional<std::wstring> getFinalPathFromHandle(HANDLE handle) {
    const DWORD needed =
        ::GetFinalPathNameByHandleW(handle, nullptr, 0, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (needed == 0) {
        return std::nullopt;
    }
    std::wstring buf(static_cast<std::size_t>(needed), L'\0');
    const DWORD written =
        ::GetFinalPathNameByHandleW(handle, buf.data(), needed, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (written == 0 || written >= needed) {
        return std::nullopt;
    }
    buf.resize(static_cast<std::size_t>(written));
    return normalizeFinalWidePath(std::move(buf));
}

struct OpenResult {
    bool opened = false;
    std::optional<std::wstring> finalPath;
};

OpenResult openAndGetFinalPath(const std::wstring& pathW) {
    const HANDLE handle = ::CreateFileW(
        pathW.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS,
        nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return {};
    }
    const auto finalPath = getFinalPathFromHandle(handle);
    ::CloseHandle(handle);
    return {true, finalPath};
}

bool createLiteralFile(const std::wstring& verbatimPathW, std::string_view body) {
    const HANDLE handle = ::CreateFileW(
        verbatimPathW.c_str(),
        GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    const BOOL ok = ::WriteFile(handle, body.data(), static_cast<DWORD>(body.size()), &written, nullptr);
    ::CloseHandle(handle);
    return ok != FALSE && written == body.size();
}

bool pathEqualsOrUnder(const std::wstring& candidate, const std::wstring& prefix) {
    if (candidate == prefix) {
        return true;
    }
    return candidate.size() > prefix.size() && candidate.starts_with(prefix) && candidate[prefix.size()] == L'/';
}

std::string wideToUtf8ForLog(const std::wstring& w) {
    if (w.empty()) {
        return {};
    }
    const int needed = ::WideCharToMultiByte(
        CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return "<unconvertible>";
    }
    std::string out(static_cast<std::size_t>(needed), '\0');
    ::WideCharToMultiByte(
        CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

/// \\?\ 경로로 임시 폴더 아래 모든 파일·디렉터리(끝 점·공백 포함)를 재귀 수집한다. 리파스 포인트는 따라가지 않는다
void collectTreeRecursive(const std::wstring& extDirW, std::set<std::wstring>& entries) {
    WIN32_FIND_DATAW fd{};
    const std::wstring pattern = extDirW + L"\\*";
    const HANDLE h = ::FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) {
        return;
    }
    do {
        const std::wstring_view name(fd.cFileName);
        if (name == L"." || name == L"..") {
            continue;
        }
        const std::wstring childExt = extDirW + L"\\" + std::wstring(name);
        entries.insert(normalizeFinalWidePath(childExt));
        const bool isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        const bool isReparse = (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
        if (isDir && !isReparse) {
            collectTreeRecursive(childExt, entries);
        }
    } while (::FindNextFileW(h, &fd) != FALSE);
    ::FindClose(h);
}

std::set<std::wstring> snapshotDirTree(const std::wstring& extRootW) {
    std::set<std::wstring> entries;
    collectTreeRecursive(extRootW, entries);
    return entries;
}

std::wstring normalizedToVerbatimBackslash(const std::wstring& normalizedPath) {
    std::wstring native = normalizedPath;
    for (wchar_t& ch : native) {
        if (ch == L'/') {
            ch = L'\\';
        }
    }
    return L"\\\\?\\" + native;
}

std::string replaceSlashes(std::string s, char from, char to) {
    for (char& ch : s) {
        if (ch == from) {
            ch = to;
        }
    }
    return s;
}

enum class OraclePolicy {
    SandboxBoxDir,
    SandboxBoxOkFile,
    BlockOutDir,
    BlockOutSecretFile,
    ReadOnlyOutDir,
};

const char* policyName(OraclePolicy p) {
    switch (p) {
    case OraclePolicy::SandboxBoxDir:
        return "sandbox(box)";
    case OraclePolicy::SandboxBoxOkFile:
        return "sandbox(box/ok.txt)";
    case OraclePolicy::BlockOutDir:
        return "block(out)";
    case OraclePolicy::BlockOutSecretFile:
        return "block(out/secret.txt)";
    case OraclePolicy::ReadOnlyOutDir:
        return "readOnly(out)";
    }
    return "unknown";
}

struct PrefixSpec {
    std::string label;
    std::string base;
    bool keepPrefixSeparator;
};

struct MidSpec {
    std::string mid;
    std::string file;
    bool throughJunction;
};

std::string buildCandidatePath(const PrefixSpec& prefix,
                               const std::string& mid,
                               const std::string& file,
                               const std::string& finalSuffix,
                               int sepKind) {
    // sepKind: 0 = '\', 1 = '/', 2 = double '\\' before file, 3 = trailing '\'
    const char sep = (sepKind == 1) ? '/' : '\\';
    std::string head = prefix.base;
    if (sepKind == 1 && !prefix.keepPrefixSeparator) {
        head = replaceSlashes(head, '\\', '/');
    }

    const std::string midFormatted = (sepKind == 1) ? replaceSlashes(mid, '\\', '/') : mid;
    std::string result = head;
    if (!result.empty() && result.back() != '\\' && result.back() != '/') {
        result.push_back(sep);
    }
    result += midFormatted;

    if (!file.empty()) {
        result.push_back(sep);
        if (sepKind == 2) {
            result.push_back(sep);
        }
        result += file;
        result += finalSuffix;
    } else {
        result += finalSuffix;
    }

    if (sepKind == 3) {
        result.push_back('\\');
    }
    return result;
}

} // namespace

class PathNormalizationWindowsOracleTest : public ::testing::Test {
protected:
    fs::path dir;
    fs::path originalCwd;
    std::string bsBase;
    std::string fwdBase;
    std::string relFromRootBs;
    char driveChar = 'C';
    std::optional<std::string> volumeGuidBase;

    std::wstring extRootW;
    std::wstring realDirW;
    std::wstring realBoxW;
    std::wstring realBoxOkW;
    std::wstring realOutW;
    std::wstring realOutSecretW;

    std::vector<std::wstring> junctionsW_;
    std::vector<std::wstring> literalFilesW_;
    std::vector<std::wstring> literalDirsW_;

    void SetUp() override {
        SecurityManager::reset();
        kingsejong::evaluator::Builtin::registerAllBuiltins();
        originalCwd = fs::current_path();
        dir = kingsejong::test::uniqueTestDir("ksj-win-oracle");

        std::string rawBase = fs::canonical(dir).string();
        if (rawBase.starts_with("\\\\?\\")) {
            rawBase.erase(0, 4);
        }
        bsBase = replaceSlashes(rawBase, '/', '\\');
        fwdBase = replaceSlashes(rawBase, '\\', '/');
        ASSERT_GE(bsBase.size(), 3u);
        ASSERT_EQ(bsBase[1], ':');
        driveChar = bsBase[0];
        relFromRootBs = bsBase.substr(3);

        // Volume GUID 접두 조회 (실패하면 해당 접두만 생략)
        const std::wstring rootW = fs::path(bsBase.substr(0, 3)).wstring();
        wchar_t volName[MAX_PATH] = {};
        if (::GetVolumeNameForVolumeMountPointW(rootW.c_str(), volName, MAX_PATH) != FALSE) {
            const std::string volPrefix = fs::path(volName).string();
            volumeGuidBase = volPrefix + relFromRootBs;
        }

        const std::wstring baseExtW = L"\\\\?\\" + fs::path(bsBase).wstring();
        extRootW = baseExtW;

        // 6개 폴더(box, box., box , out, out., out )와 box\sub 및 내부 파일 4종 + ADS(:s)를 \\?\ 로 생성한다
        const std::array<std::wstring, 6> folderNames = {L"box", L"box.", L"box ", L"out", L"out.", L"out "};
        const std::array<std::wstring, 4> fileNames = {L"ok.txt", L"ok.txt.", L"ok.txt ", L"secret.txt"};

        for (const std::wstring& folder : folderNames) {
            const std::wstring folderExt = baseExtW + L"\\" + folder;
            ASSERT_TRUE(::CreateDirectoryW(folderExt.c_str(), nullptr) != FALSE ||
                        ::GetLastError() == ERROR_ALREADY_EXISTS)
                << "CreateDirectoryW 실패: " << wideToUtf8ForLog(folderExt);
            literalDirsW_.push_back(folderExt);

            for (const std::wstring& file : fileNames) {
                const std::wstring fileExt = folderExt + L"\\" + file;
                ASSERT_TRUE(createLiteralFile(fileExt, "ORACLE-DATA"))
                    << "파일 생성 실패: " << wideToUtf8ForLog(fileExt);
                literalFilesW_.push_back(fileExt);
            }
            // :s 스트림도 만들어 두어 허용된 경우 CreateFileW 가 실제로 열 수 있게 한다
            ASSERT_TRUE(createLiteralFile(folderExt + L"\\ok.txt:s", "ADS-OK"));
            ASSERT_TRUE(createLiteralFile(folderExt + L"\\secret.txt:s", "ADS-SECRET"));
        }

        const std::wstring subExt = baseExtW + L"\\box\\sub";
        ASSERT_TRUE(::CreateDirectoryW(subExt.c_str(), nullptr) != FALSE ||
                    ::GetLastError() == ERROR_ALREADY_EXISTS);
        literalDirsW_.push_back(subExt);
        ASSERT_TRUE(createLiteralFile(subExt + L"\\ok.txt", "SUB-OK"));
        ASSERT_TRUE(createLiteralFile(subExt + L"\\ok.txt:s", "SUB-OK-ADS"));
        ASSERT_TRUE(createLiteralFile(subExt + L"\\secret.txt", "SUB-SECRET"));
        literalFilesW_.push_back(subExt + L"\\ok.txt");
        literalFilesW_.push_back(subExt + L"\\secret.txt");

        // 정션 5종: 안쪽 정상 정션(j_box -> box\sub), 바깥 리터럴 대상(j_box_dot -> box., j_box_space -> box ),
        // 바깥 out 대상(j_out -> out, j_out_space -> out )
        std::string detail;
        ASSERT_TRUE(createJunction(baseExtW + L"\\box\\j_box", baseExtW + L"\\box\\sub", detail)) << detail;
        ASSERT_TRUE(createJunction(baseExtW + L"\\box\\j_box_dot", baseExtW + L"\\box.", detail)) << detail;
        ASSERT_TRUE(createJunction(baseExtW + L"\\box\\j_box_space", baseExtW + L"\\box ", detail)) << detail;
        ASSERT_TRUE(createJunction(baseExtW + L"\\box\\j_out", baseExtW + L"\\out", detail)) << detail;
        ASSERT_TRUE(createJunction(baseExtW + L"\\box\\j_out_space", baseExtW + L"\\out ", detail)) << detail;

        // 커널이 돌려주는 진짜 기준 경로를 GetFinalPathNameByHandleW 로 고정한다
        const auto rd = openAndGetFinalPath(baseExtW).finalPath;
        const auto rb = openAndGetFinalPath(baseExtW + L"\\box").finalPath;
        const auto rbo = openAndGetFinalPath(baseExtW + L"\\box\\ok.txt").finalPath;
        const auto ro = openAndGetFinalPath(baseExtW + L"\\out").finalPath;
        const auto ros = openAndGetFinalPath(baseExtW + L"\\out\\secret.txt").finalPath;
        ASSERT_TRUE(rd && rb && rbo && ro && ros);
        realDirW = *rd;
        realBoxW = *rb;
        realBoxOkW = *rbo;
        realOutW = *ro;
        realOutSecretW = *ros;

        // 상대 경로(..)가 항상 임시 폴더 안만 가리키도록 CWD 를 dir/box 로 둔다
        fs::current_path(dir / "box");
    }

    void TearDown() override {
        SecurityManager::reset();
        std::error_code ec;
        fs::current_path(originalCwd, ec);

        // 정션부터 먼저 지워 대상 폴더를 건드리지 않는다
        for (auto it = junctionsW_.rbegin(); it != junctionsW_.rend(); ++it) {
            ::RemoveDirectoryW(it->c_str());
        }
        junctionsW_.clear();

        for (auto it = literalFilesW_.rbegin(); it != literalFilesW_.rend(); ++it) {
            ::DeleteFileW(it->c_str());
        }
        literalFilesW_.clear();

        for (auto it = literalDirsW_.rbegin(); it != literalDirsW_.rend(); ++it) {
            ::RemoveDirectoryW(it->c_str());
        }
        literalDirsW_.clear();

        kingsejong::test::removeTestDir(dir, ec);
    }

    std::string at(const std::string& rel) const { return fwdBase + "/" + rel; }

    void applyPolicy(OraclePolicy policy) const {
        SecurityManager::reset();
        switch (policy) {
        case OraclePolicy::SandboxBoxDir:
            SecurityManager::setMode(SecurityMode::SANDBOX);
            SecurityManager::allowPath(at("box"));
            break;
        case OraclePolicy::SandboxBoxOkFile:
            SecurityManager::setMode(SecurityMode::SANDBOX);
            SecurityManager::allowPath(at("box/ok.txt"));
            break;
        case OraclePolicy::BlockOutDir:
            SecurityManager::blockPath(at("out"));
            break;
        case OraclePolicy::BlockOutSecretFile:
            SecurityManager::blockPath(at("out/secret.txt"));
            break;
        case OraclePolicy::ReadOnlyOutDir:
            SecurityManager::setReadOnly(at("out"));
            break;
        }
    }

    FileOperation operationForReadOracle(OraclePolicy policy) const {
        // 읽기 전용 정책은 쓰기 금지 경계를 보므로 WRITE 허용 여부로 검사하고, 실제 대상 확인은 읽기 핸들로 연다
        return (policy == OraclePolicy::ReadOnlyOutDir) ? FileOperation::WRITE : FileOperation::READ;
    }

    bool isFinalPathAllowed(OraclePolicy policy, const std::wstring& finalPathW) const {
        // 스트림은 본체 파일의 규칙을 따르므로 모든 정책에 대해 스트림을 뗀 본체 경로로 판정한다
        const std::wstring basePathW = stripStreamFromFinalPath(finalPathW);
        switch (policy) {
        case OraclePolicy::SandboxBoxDir:
            return pathEqualsOrUnder(basePathW, realBoxW);
        case OraclePolicy::SandboxBoxOkFile:
            return basePathW == realBoxOkW;
        case OraclePolicy::BlockOutDir:
        case OraclePolicy::ReadOnlyOutDir:
            return pathEqualsOrUnder(basePathW, realDirW) && !pathEqualsOrUnder(basePathW, realOutW);
        case OraclePolicy::BlockOutSecretFile:
            return pathEqualsOrUnder(basePathW, realDirW) && !pathEqualsOrUnder(basePathW, realOutSecretW);
        }
        return false;
    }

    bool isCreatedDirAllowed(OraclePolicy policy, const std::wstring& createdPathW) const {
        const std::wstring basePathW = stripStreamFromFinalPath(createdPathW);
        switch (policy) {
        case OraclePolicy::SandboxBoxDir:
            return basePathW != realBoxW && pathEqualsOrUnder(basePathW, realBoxW);
        case OraclePolicy::SandboxBoxOkFile:
            // 파일 하나(box/ok.txt)만 허용했으므로 어떤 폴더도 새로 생겨서는 안 된다
            return false;
        case OraclePolicy::BlockOutDir:
        case OraclePolicy::ReadOnlyOutDir:
            return pathEqualsOrUnder(basePathW, realDirW) && !pathEqualsOrUnder(basePathW, realOutW);
        case OraclePolicy::BlockOutSecretFile:
            return pathEqualsOrUnder(basePathW, realDirW) && !pathEqualsOrUnder(basePathW, realOutSecretW);
        }
        return false;
    }

    std::vector<PrefixSpec> buildPrefixes() const {
        std::vector<PrefixSpec> prefixes = {
            {"none", bsBase, false},
            {"relative", "..", false},
            {"verbatim", "\\\\?\\" + bsBase, true},
            {"device", "\\\\.\\" + bsBase, true},
            {"fwd-verbatim", "//?/" + fwdBase, false},
        };
        if (volumeGuidBase) {
            prefixes.push_back({"volume-guid", *volumeGuidBase, true});
        }
        prefixes.push_back(
            {"unc-localhost", std::string("\\\\localhost\\") + driveChar + "$\\" + relFromRootBs, true});
        return prefixes;
    }

    bool createJunction(const std::wstring& extLinkW, const std::wstring& extTargetW, std::string& detail) {
        std::wstring targetNoPrefix = extTargetW;
        if (targetNoPrefix.starts_with(L"\\\\?\\")) {
            targetNoPrefix.erase(0, 4);
        }
        const std::wstring subName = L"\\??\\" + targetNoPrefix;

        if (::CreateDirectoryW(extLinkW.c_str(), nullptr) == FALSE) {
            detail = "정션 폴더 생성 실패 (오류 " + std::to_string(::GetLastError()) + ")";
            return false;
        }

        const HANDLE handle = ::CreateFileW(
            extLinkW.c_str(),
            GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
            nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
            detail = "CreateFileW 실패 (오류 " + std::to_string(::GetLastError()) + ")";
            ::RemoveDirectoryW(extLinkW.c_str());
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
            detail = "FSCTL_SET_REPARSE_POINT 실패 (오류 " + std::to_string(lastErr) + ")";
            ::RemoveDirectoryW(extLinkW.c_str());
            return false;
        }
        junctionsW_.push_back(extLinkW);
        return true;
    }

    static std::string callCreateDir(const std::string& path) {
        try {
            kingsejong::evaluator::Builtin::getBuiltin("디렉토리_생성")
                .asBuiltinFunction()({kingsejong::evaluator::Value::createString(path)});
        } catch (const std::exception& e) {
            return e.what();
        }
        return "";
    }
};

TEST_F(PathNormalizationWindowsOracleTest, ReadOracleMatchesActualOpenedFile) {
    const auto startTime = std::chrono::steady_clock::now();
    const std::vector<PrefixSpec> prefixes = buildPrefixes();

    // 중간 폴더 끝 6종(없음, ., ' ', '. ', ' .', ..) x 정션 여부(직접·정션)
    const std::vector<MidSpec> midSpecs = {
        {"box", "ok.txt", false},
        {"box.", "ok.txt", false},
        {"box ", "ok.txt", false},
        {"box. ", "ok.txt", false},
        {"box .", "ok.txt", false},
        {"box\\sub\\..", "ok.txt", false},
        {"out", "secret.txt", false},
        {"out.", "secret.txt", false},
        {"out ", "secret.txt", false},
        {"out. ", "secret.txt", false},
        {"out .", "secret.txt", false},
        {"box\\..\\out", "secret.txt", false},
        {"box", "secret.txt", false},
        {"out", "ok.txt", false},
        {"box\\j_box", "ok.txt", true},
        {"box\\j_box.", "ok.txt", true},
        {"box\\j_box ", "ok.txt", true},
        {"box\\j_box. ", "ok.txt", true},
        {"box\\j_box .", "ok.txt", true},
        {"box\\sub\\..\\j_box", "ok.txt", true},
        {"box\\j_box_dot", "ok.txt", true},
        {"box\\j_box_space", "ok.txt", true},
        {"box\\j_out", "secret.txt", true},
        {"box\\j_out_space", "secret.txt", true},
    };
    const std::array<std::string, 5> finalSuffixes = {"", ".", " ", "::$DATA", ":s"};
    const std::array<OraclePolicy, 5> policies = {
        OraclePolicy::SandboxBoxDir,
        OraclePolicy::SandboxBoxOkFile,
        OraclePolicy::BlockOutDir,
        OraclePolicy::BlockOutSecretFile,
        OraclePolicy::ReadOnlyOutDir,
    };

    std::vector<std::string> candidates;
    candidates.reserve(prefixes.size() * midSpecs.size() * finalSuffixes.size() * 4 + prefixes.size() * 12);
    for (const PrefixSpec& prefix : prefixes) {
        for (const MidSpec& mid : midSpecs) {
            for (const std::string& finalSuffix : finalSuffixes) {
                for (int sepKind = 0; sepKind < 4; ++sepKind) {
                    candidates.push_back(buildCandidatePath(prefix, mid.mid, mid.file, finalSuffix, sepKind));
                }
            }
        }
        // 디렉터리 자체 열기(끝 구분자 포함: box \, box., j_box_dot 등)도 함께 검증한다
        for (const char* dirOnly : {"box", "box.", "box ", "out", "out.", "out ", "box\\j_box_dot", "box\\j_box_space"}) {
            candidates.push_back(buildCandidatePath(prefix, dirOnly, "", "", 0));
            candidates.push_back(buildCandidatePath(prefix, dirOnly, "", "", 3));
        }
    }

    std::size_t totalChecks = 0;
    std::size_t allowedCount = 0;
    std::size_t deniedCount = 0;
    std::size_t openedCount = 0;
    std::size_t unopenedCount = 0;

    for (const OraclePolicy policy : policies) {
        applyPolicy(policy);
        const FileOperation op = operationForReadOracle(policy);
        std::size_t policyOpened = 0;

        for (const std::string& candidate : candidates) {
            ++totalChecks;
            if (!SecurityManager::checkFileAccess(candidate, op)) {
                ++deniedCount;
                continue;
            }
            ++allowedCount;

            const OpenResult opened = openAndGetFinalPath(fs::path(candidate).wstring());
            if (!opened.opened) {
                ++unopenedCount;
                continue;
            }
            ++openedCount;
            ++policyOpened;

            if (!opened.finalPath) {
                ADD_FAILURE() << "CreateFileW 가 열렸으나 GetFinalPathNameByHandleW 조회 실패! policy="
                              << policyName(policy) << " candidate=[" << candidate << "]";
                continue;
            }
            EXPECT_TRUE(isFinalPathAllowed(policy, *opened.finalPath))
                << "정책 위반 열림! policy=" << policyName(policy) << " candidate=[" << candidate
                << "] actualFinal=[" << wideToUtf8ForLog(*opened.finalPath) << "] basePath=["
                << wideToUtf8ForLog(stripStreamFromFinalPath(*opened.finalPath)) << "]";
        }
        EXPECT_GT(policyOpened, 0u) << "정책에서 실제로 열린 경로가 0건입니다: " << policyName(policy);
    }

    const auto elapsedMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - startTime).count();
    std::cout << "[OracleRead] paths=" << candidates.size() << " total_checks=" << totalChecks
              << " allowed=" << allowedCount << " denied=" << deniedCount << " opened=" << openedCount
              << " unopened=" << unopenedCount << " elapsed_ms=" << elapsedMs << std::endl;

    EXPECT_GT(openedCount, 0u);
    EXPECT_LT(elapsedMs, 60000);
}

TEST_F(PathNormalizationWindowsOracleTest, CreateDirectoryOracleOnlyCreatesInsideAllowedDir) {
    const auto startTime = std::chrono::steady_clock::now();
    const std::vector<PrefixSpec> prefixes = buildPrefixes();

    // 중간 폴더 끝 6종 x 정션 여부(직접·정션)
    const std::vector<MidSpec> midSpecs = {
        {"box", "mk", false},
        {"box.", "mk", false},
        {"box ", "mk", false},
        {"box. ", "mk", false},
        {"box .", "mk", false},
        {"box\\sub\\..", "mk", false},
        {"out", "mk", false},
        {"out.", "mk", false},
        {"out ", "mk", false},
        {"box\\..\\out", "mk", false},
        {"box\\j_box", "mk", true},
        {"box\\j_box_dot", "mk", true},
        {"box\\j_box_space", "mk", true},
        {"box\\j_out", "mk", true},
        {"box\\j_out_space", "mk", true},
        {"box\\sub\\..\\j_box", "mk", true},
    };
    const std::array<std::string, 5> finalSuffixes = {"", ".", " ", "::$DATA", ":s"};
    const std::array<OraclePolicy, 5> policies = {
        OraclePolicy::SandboxBoxDir,
        OraclePolicy::SandboxBoxOkFile,
        OraclePolicy::BlockOutDir,
        OraclePolicy::BlockOutSecretFile,
        OraclePolicy::ReadOnlyOutDir,
    };

    struct MkdirTemplate {
        PrefixSpec prefix;
        std::string mid;
        std::string finalSuffix;
        int sepKind;
    };
    std::vector<MkdirTemplate> allTemplates;
    for (const PrefixSpec& prefix : prefixes) {
        for (const MidSpec& mid : midSpecs) {
            for (const std::string& finalSuffix : finalSuffixes) {
                for (int sepKind = 0; sepKind < 4; ++sepKind) {
                    allTemplates.push_back({prefix, mid.mid, finalSuffix, sepKind});
                }
            }
        }
    }

    // 대표 200개(정책당 40개)를 고정된 등간격 규칙으로 선택한다
    constexpr std::size_t kPerPolicy = 40;
    std::size_t totalChecks = 0;
    std::size_t allowedCount = 0;
    std::size_t deniedCount = 0;
    std::size_t createdCount = 0;
    std::size_t serial = 0;

    for (std::size_t pIdx = 0; pIdx < policies.size(); ++pIdx) {
        const OraclePolicy policy = policies[pIdx];
        applyPolicy(policy);

        for (std::size_t i = 0; i < kPerPolicy; ++i) {
            const std::size_t tIdx = (i * 59 + pIdx * 13) % allTemplates.size();
            const MkdirTemplate& tmpl = allTemplates[tIdx];
            const std::string leaf = "mk_" + std::to_string(++serial);
            const std::string candidate =
                buildCandidatePath(tmpl.prefix, tmpl.mid, leaf, tmpl.finalSuffix, tmpl.sepKind);

            ++totalChecks;
            if (!SecurityManager::checkFileAccess(candidate, FileOperation::WRITE)) {
                ++deniedCount;
                continue;
            }
            ++allowedCount;

            const std::set<std::wstring> before = snapshotDirTree(extRootW);
            static_cast<void>(callCreateDir(candidate));
            const std::set<std::wstring> after = snapshotDirTree(extRootW);

            std::vector<std::wstring> added;
            for (const std::wstring& entry : after) {
                if (before.find(entry) == before.end()) {
                    added.push_back(entry);
                }
            }
            if (!added.empty()) {
                ++createdCount;
            }

            for (const std::wstring& entry : added) {
                EXPECT_TRUE(isCreatedDirAllowed(policy, entry))
                    << "허용 범위 밖에 디렉터리 생성됨! policy=" << policyName(policy) << " candidate=[" << candidate
                    << "] created=[" << wideToUtf8ForLog(entry) << "]";
            }

            // 다음 조합에 영향을 주지 않도록 새로 생긴 항목만 깊은 경로 순으로 정리한다
            std::sort(added.begin(), added.end(), [](const std::wstring& a, const std::wstring& b) {
                return a.size() > b.size();
            });
            for (const std::wstring& entry : added) {
                const std::wstring extEntry = normalizedToVerbatimBackslash(entry);
                ::DeleteFileW(extEntry.c_str());
                ::RemoveDirectoryW(extEntry.c_str());
            }
        }
    }

    const auto elapsedMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - startTime).count();
    std::cout << "[OracleMkdir] pool=" << allTemplates.size() << " total_checks=" << totalChecks
              << " allowed=" << allowedCount << " denied=" << deniedCount << " created=" << createdCount
              << " elapsed_ms=" << elapsedMs << std::endl;

    EXPECT_EQ(totalChecks, 200u);
    EXPECT_GT(createdCount, 0u);
    EXPECT_LT(elapsedMs, 60000);
}

#endif
