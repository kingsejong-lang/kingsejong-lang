/**
 * @file SecurityManager.cpp
 * @brief 보안 관리자 구현
 * @author KingSejong Team
 * @date 2025-11-16
 */

#include "security/SecurityManager.h"
#include <filesystem>
#include <algorithm>
#include <climits>
#include <memory>
#include <stdexcept>
#include <string_view>

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <cerrno>
#include <fcntl.h>
#include <sys/param.h>
#include <unistd.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// winnt.h 의 DELETE 매크로가 FileOperation::DELETE 와 부딪친다
#undef DELETE
#endif

namespace kingsejong {
namespace security {

namespace fs = std::filesystem;

namespace {

bool isAsciiAlpha(char ch)
{
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
}

char asciiLower(char ch)
{
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
}

bool isPathSeparator(char ch)
{
    return ch == '/' || ch == '\\';
}

bool hasDriveDevicePrefix(std::string_view path)
{
    return path.size() >= 7 && isPathSeparator(path[0]) && isPathSeparator(path[1]) &&
           (path[2] == '?' || path[2] == '.') && isPathSeparator(path[3]) && isAsciiAlpha(path[4]) &&
           path[5] == ':' && isPathSeparator(path[6]);
}

std::string canonicalWindowsComparisonForm(std::string_view path)
{
    std::string out(path);
    for (char& ch : out)
    {
        if (ch == '\\')
        {
            ch = '/';
        }
    }
    if (hasDriveDevicePrefix(out))
    {
        out.erase(0, 4);
    }
    if (SecurityManager::hasWindowsDriveRoot(out))
    {
        out[0] = asciiLower(out[0]);
    }
    if (out.size() > 1 && out.back() == '/' && !(out.size() == 3 && SecurityManager::hasWindowsDriveRoot(out)))
    {
        out.pop_back();
    }
    return out;
}

#if defined(__APPLE__)
struct CFReleaser
{
    void operator()(CFTypeRef ref) const { CFRelease(ref); }
};
#endif

#ifndef KINGSEJONG_WASM
#if defined(__APPLE__)
/**
 * @brief 있는 폴더나 파일의 실제 경로를 커널에 묻는다. 같은 파일을 가리키는 다른 이름(/System/Volumes/Data/...,
 *        /.vol/<장치>/<번호> 등)도 하나의 경로가 된다
 * @param path 물어볼 절대 경로
 * @param typeFlags 열 수 있는 종류를 좁히는 open 플래그
 * @param ec 실패 이유
 * @return 실제 경로. 실패하면 빈 경로
 */
fs::path kernelPath(const fs::path& path, int typeFlags, std::error_code& ec)
{
    ec.clear();
    // O_EVTONLY 는 읽을 권한이 없는 폴더도 열어 준다
    const int fd = ::open(path.c_str(), O_EVTONLY | O_CLOEXEC | typeFlags);
    char name[MAXPATHLEN];
    const bool found = fd >= 0 && ::fcntl(fd, F_GETPATH, name) == 0;
    if (!found)
    {
        ec.assign(errno, std::generic_category());
    }
    if (fd >= 0)
    {
        ::close(fd);
    }
    return found ? fs::path(name) : fs::path();
}
#endif

/// 리눅스 커널이 한 경로에서 따라가는 링크 수와 같다. macOS 는 32
constexpr int kMaxLinkHops = 40;

bool isLinkStatus(const fs::file_status& status)
{
#if defined(_MSC_VER)
    // MSVC STL 은 NTFS 디렉터리 정션을 file_type::symlink 이 아니라 file_type::junction 으로 돌려준다
    return fs::is_symlink(status) || status.type() == fs::file_type::junction;
#else
    return fs::is_symlink(status);
#endif
}

#if defined(_WIN32)
/**
 * @brief Windows 경로를 파일 API 와 같은 규칙(GetFullPathNameW)으로 풀고 스트림을 뗀다
 *
 * `\\?\` 로 시작하는 경로는 Win32 파일 API 도 끝 점·공백을 변환하지 않으므로 그대로 두고 스트림만 뗀다.
 * 그 밖의 경로는 MSVC 의 fs::absolute(GetFullPathNameW) 에 통과시켜 상대·드라이브 상대 경로, ..,
 * 끝 점·공백, 예약 장치 이름(\\.\COM1 등)을 파일 API 와 같게 푼다.
 */
std::optional<fs::path> prepareWindowsPath(const std::string& rawPath)
{
    fs::path p(rawPath);
    if (SecurityManager::isWindowsVerbatimPath(rawPath))
    {
        p = fs::path(SecurityManager::stripWindowsStreams(p.lexically_normal().string()));
        return p.empty() ? std::nullopt : std::optional<fs::path>(p);
    }

    p = fs::absolute(p);
    const std::string before = p.string();
    const std::string stripped = SecurityManager::stripWindowsStreams(before);
    if (stripped.empty())
    {
        return std::nullopt;
    }
    p = (stripped != before) ? fs::absolute(fs::path(stripped)) : fs::path(stripped);

    // 중간 폴더의 끝 점·공백(out/missing /a 등)도 각 접두사를 GetFullPathNameW 에 통과시켜 맞춘다
    if (SecurityManager::hasWindowsDriveRoot(p.generic_string()))
    {
        fs::path rebuilt = p.root_path();
        for (const fs::path& part : p.relative_path())
        {
            if (!part.empty())
            {
                rebuilt = fs::absolute(rebuilt / part);
            }
        }
        p = rebuilt;
    }
    return p.empty() ? std::nullopt : std::optional<fs::path>(p);
}

/**
 * @brief 링크를 따라가지 않고 디스크에 적힌 마지막 구성 요소의 긴 이름을 조회한다
 */
fs::path onDiskEntryName(const fs::path& folder, const fs::path& name)
{
    const std::wstring wideName = name.wstring();
    // FindFirstFileW 는 * 와 ? 를 와일드카드로 해석하므로 포함된 이름은 조회하지 않는다
    if (wideName.find_first_of(L"*?") != std::wstring::npos)
    {
        return name;
    }
    WIN32_FIND_DATAW findData{};
    const fs::path candidate = folder / name;
    const HANDLE handle = ::FindFirstFileW(candidate.c_str(), &findData);
    if (handle == INVALID_HANDLE_VALUE)
    {
        return name;
    }
    ::FindClose(handle);
    const std::wstring_view found(findData.cFileName);
    if (found.empty() || found == L"." || found == L"..")
    {
        return name;
    }
    return fs::path(found);
}
#endif

/**
 * @brief 있는 경로에서 링크와 .. 를 모두 푼 실제 경로를 구한다. macOS 에서는 폴더만 구한다
 *
 * macOS 에서 파일을 열지 않는 것은 읽을 수 없는 파일은 열리지 않고, 장치와 파이프는 여는 것만으로 부작용이 있기 때문이다.
 */
fs::path realExistingPath(const fs::path& path, std::error_code& ec)
{
#if defined(__APPLE__)
    return kernelPath(path, O_DIRECTORY, ec);
#else
    return fs::canonical(path, ec);
#endif
}

/**
 * @brief 실제 경로를 구하지 못한 이유가 경로 자체에 있는지 확인 (없음, 폴더가 아님, 권한 없음, 링크의 고리)
 *
 * 그때는 상위 폴더부터 풀면 된다. 파일을 더 열 수 없는 것 같은 다른 이유라면 경로를 판단할 수 없다.
 */
bool canResolveFromParent(const std::error_code& ec)
{
#if defined(_WIN32)
    // 실제 경로를 묻는 기능이 없는 드라이브가 있어 이유를 가리지 않는다
    static_cast<void>(ec);
    return true;
#else
    return ec == std::errc::no_such_file_or_directory || ec == std::errc::not_a_directory ||
           ec == std::errc::permission_denied || ec == std::errc::operation_not_permitted ||
           ec == std::errc::too_many_symbolic_link_levels;
#endif
}

#if defined(_WIN32)
bool hasWindowsPathAmbiguity(const std::string& rawPath, bool treatAsVerbatim = false);
#endif

/**
 * @brief 절대 경로에서 링크와 .. 를 모두 푼다. 아직 없는 파일과 끊어진 링크도 푼다
 * @param path 절대 경로
 * @return 링크와 .. 가 없는 절대 경로. 판단할 수 없으면 nullopt
 *
 * 있는 폴더까지는 운영체제에 묻고 나머지 이름만 직접 푼다. 끊어진 링크는 가리키는 곳으로 바꿔 처음부터 다시 푼다.
 */
std::optional<fs::path> resolveLinks(fs::path path, bool* postLinkAmbiguous = nullptr)
{
#if defined(_WIN32)
    // Windows 는 링크를 따라가기 전에 .. 를 지운다
    path = path.lexically_normal();
#else
    static_cast<void>(postLinkAmbiguous);
#endif
    for (int hops = 0;;)
    {
#if defined(PATH_MAX) && !defined(_WIN32)
        // 이보다 길면 운영체제에 물을 수 없다
        if (path.native().size() >= PATH_MAX)
        {
            return std::nullopt;
        }
#endif
        std::vector<fs::path> names;
        for (const fs::path& name : path.relative_path())
        {
            if (!name.empty() && name != ".")
            {
                names.push_back(name);
            }
        }

        // 운영체제가 풀 수 있는 가장 긴 앞부분을 찾는다
        fs::path real;
        std::size_t resolved = names.size();
        for (;; --resolved)
        {
            fs::path front = path.root_path();
            for (std::size_t i = 0; i < resolved; ++i)
            {
                front /= names[i];
            }
            std::error_code ec;
            real = realExistingPath(front, ec);
            if (!ec)
            {
                break;
            }
            if (!canResolveFromParent(ec))
            {
                return std::nullopt;
            }
            if (resolved == 0)
            {
                real = front;
                break;
            }
        }
        names.erase(names.begin(), names.begin() + static_cast<std::ptrdiff_t>(resolved));
        if (names.empty())
        {
            return real;
        }

        const fs::path next = real / names.front();
        std::error_code ec;
        const fs::file_status status = fs::symlink_status(next, ec);
        if (isLinkStatus(status))
        {
            fs::path target = fs::read_symlink(next, ec);
            if (ec || target.empty() || ++hops > kMaxLinkHops)
            {
                return std::nullopt;
            }
#if defined(_WIN32)
            target = fs::path(SecurityManager::translateNtObjectPrefix(target.string()));
#endif
            path = real / target;
            names.erase(names.begin());
        }
        else if (status.type() == fs::file_type::none && !canResolveFromParent(ec))
        {
            return std::nullopt;
        }
        else
        {
            // 남은 이름은 아직 없거나 들어갈 수 없는 것이므로 링크일 수 없다. 이름과 바로 뒤의 .. 를 함께 지운다
            const auto parent = std::find(names.begin(), names.end(), fs::path(".."));
            if (parent == names.end())
            {
                for (const fs::path& name : names)
                {
                    real /= name;
                }
                return real;
            }
            path = real;
            if (parent == names.begin())
            {
                path = real.parent_path();
                names.erase(parent);
            }
            else
            {
                names.erase(parent - 1, parent + 1);
            }
        }
        for (const fs::path& name : names)
        {
            path /= name;
        }
#if defined(_WIN32)
        if (postLinkAmbiguous != nullptr && hasWindowsPathAmbiguity(path.string()))
        {
            *postLinkAmbiguous = true;
        }
        const auto prepared = prepareWindowsPath(path.string());
        if (!prepared)
        {
            return std::nullopt;
        }
        path = *prepared;
#endif
    }
}

/**
 * @brief 절대 경로를 운영체제가 실제로 열 경로로 바꾼다
 * @param path 절대 경로
 * @return 실제 경로. 판단할 수 없으면 nullopt
 */
std::optional<fs::path> resolvePath(const fs::path& path, bool* postLinkAmbiguous = nullptr)
{
#if defined(_WIN32)
    fs::path current = path;
    for (int passes = 0;;)
    {
        std::optional<fs::path> real = resolveLinks(current, postLinkAmbiguous);
        if (!real)
        {
            return real;
        }
        if (postLinkAmbiguous != nullptr &&
            hasWindowsPathAmbiguity(real->string(),
                                    SecurityManager::hasWindowsDriveRoot(real->generic_string()) ||
                                        SecurityManager::isWindowsVerbatimPath(real->string())))
        {
            *postLinkAmbiguous = true;
        }
        if (!SecurityManager::hasWindowsDriveRoot(real->generic_string()))
        {
            return real;
        }
        // 앞부분을 풀며 접두(\\?\, \\.\, //?/)가 벗겨져 드라이브 경로가 됐으면,
        // 접두 없이 파일 API 에 넘겼을 때와 같은 이름으로 다시 정리한다. 이름이 바뀌어
        // 있는 파일이나 링크를 새로 가리키면 다시 푼다
        const auto recanonicalized = prepareWindowsPath(real->string());
        if (!recanonicalized)
        {
            return std::nullopt;
        }
        if (recanonicalized->generic_string() == real->generic_string())
        {
            return recanonicalized;
        }
        if (++passes > kMaxLinkHops)
        {
            return std::nullopt;
        }
        current = *recanonicalized;
    }
#else
    static_cast<void>(postLinkAmbiguous);
    std::optional<fs::path> real = resolveLinks(path);
#if defined(__APPLE__)
    if (!real || real->relative_path().empty())
    {
        return real;
    }
    std::error_code ec;
    const fs::path top = *real->relative_path().begin();
    if (top == ".vol" || top == ".nofollow" || top == ".resolve")
    {
        // 폴더로 풀리지 않은 다른 이름이다. 일반 파일이면 파일에 직접 묻고, 아니면 판단할 수 없다
        if (!fs::is_regular_file(fs::symlink_status(*real, ec)))
        {
            return std::nullopt;
        }
        real = kernelPath(*real, O_NONBLOCK, ec);
        return ec ? std::nullopt : real;
    }
    // 있는 파일은 디스크에 적힌 이름(대소문자)으로 바꾼다
    if (const fs::path onDisk = fs::canonical(*real, ec); !ec)
    {
        return onDisk;
    }
#endif
    return real;
#endif
}

#if defined(_WIN32)
/**
 * @brief Windows 경로의 전체 해석·구성 요소별 해석·접두 제거 해석이 둘 이상으로 갈리는지 확인한다
 *
 * `\\?\` verbatim 경로, 중간 폴더 끝 공백·점(`box \x`, `box /`), 스트림 앞 끝 점(`a.:s`),
 * 예약 장치 이름(`\\.\…\NUL`, `\\?\…\NUL`), 링크가 리터럴 끝 점·공백 폴더(`box.`)를 가리키는 경우를
 * 하나의 규칙으로 거부한다.
 */
bool hasWindowsPathAmbiguity(const std::string& rawPath, bool treatAsVerbatim)
{
    try
    {
        if (rawPath.empty())
        {
            return true;
        }

        const bool verbatim = treatAsVerbatim || SecurityManager::isWindowsVerbatimPath(rawPath);
        std::string wholeView;
        std::string unprefixedView;
        fs::path perComponentBase;

        if (verbatim)
        {
            std::string verbatimPath = rawPath;
            if (!SecurityManager::isWindowsVerbatimPath(verbatimPath))
            {
                for (char& ch : verbatimPath)
                {
                    if (ch == '/')
                    {
                        ch = '\\';
                    }
                }
                verbatimPath = "\\\\?\\" + verbatimPath;
            }
            if (SecurityManager::hasVerbatimUnnormalizedSyntax(verbatimPath))
            {
                return true;
            }
            wholeView = SecurityManager::stripWindowsStreams(verbatimPath);
            const std::string_view rest = std::string_view(verbatimPath).substr(4);
            if (rest.size() >= 3 && isAsciiAlpha(rest[0]) && rest[1] == ':' && rest[2] == '\\')
            {
                unprefixedView =
                    SecurityManager::stripWindowsStreams(fs::absolute(fs::path(std::string(rest))).generic_string());
                if (unprefixedView.empty())
                {
                    return true;
                }
                perComponentBase = fs::path(unprefixedView);
            }
            else
            {
                // 드라이브가 없는 \\?\Volume{…}·\\?\UNC·\\?\GLOBALROOT 는 위 verbatim 구문 검사로 정리된다
                return false;
            }
        }
        else
        {
            const fs::path wholeAbs = fs::absolute(fs::path(rawPath));
            wholeView = SecurityManager::stripWindowsStreams(wholeAbs.generic_string());
            if (wholeView.empty())
            {
                return true;
            }

            std::string unprefixedCandidate;
            if (hasDriveDevicePrefix(rawPath))
            {
                unprefixedCandidate = rawPath.substr(4);
            }
            else if (hasDriveDevicePrefix(wholeView))
            {
                unprefixedCandidate = wholeView.substr(4);
            }

            if (!unprefixedCandidate.empty())
            {
                unprefixedView = SecurityManager::stripWindowsStreams(
                    fs::absolute(fs::path(unprefixedCandidate)).generic_string());
                if (unprefixedView.empty())
                {
                    return true;
                }
                perComponentBase = fs::path(unprefixedView);
            }
            else if (wholeView.starts_with("//?/"))
            {
                // //?/Volume{…} 처럼 fs::absolute 가 \\?\ 로 바꾼 비드라이브 경로는 verbatim 구문으로 확인한다
                return SecurityManager::hasVerbatimUnnormalizedSyntax(wholeAbs.string());
            }
            else
            {
                perComponentBase = fs::path(wholeView);
            }
        }

        fs::path rebuilt = perComponentBase.root_path();
        for (const fs::path& part : perComponentBase.relative_path())
        {
            if (!part.empty())
            {
                rebuilt = fs::absolute(rebuilt / part);
            }
        }
        return !SecurityManager::windowsPathInterpretationsAgree(wholeView, rebuilt.generic_string(), unprefixedView);
    }
    catch (...)
    {
        return true;
    }
}
#endif
#endif

} // namespace

// 정적 멤버 초기화
SecurityMode SecurityManager::currentMode_ = SecurityMode::TRUSTED;
std::unordered_set<std::string> SecurityManager::whitelist_;
std::unordered_set<std::string> SecurityManager::blacklist_;
std::unordered_set<std::string> SecurityManager::readOnlyPaths_;
bool SecurityManager::allBlocked_ = false;
bool SecurityManager::allReadOnly_ = false;
bool SecurityManager::failClosed_ = false;

void SecurityManager::setMode(SecurityMode mode)
{
    currentMode_ = mode;
}

SecurityMode SecurityManager::getMode()
{
    return currentMode_;
}

void SecurityManager::allowPath(const std::string& path)
{
    // 정규화할 수 없는 경로는 무엇을 허용하라는 것인지 알 수 없으므로 무시한다
    if (const auto normalized = normalizePath(path))
    {
        whitelist_.insert(*normalized);
    }
}

void SecurityManager::blockPath(const std::string& path)
{
    const auto normalized = normalizePath(path);
    if (!normalized)
    {
        failClosed_ = true;
        return;
    }
    blacklist_.insert(comparisonKey(*normalized));
}

void SecurityManager::setReadOnly(const std::string& path)
{
    const auto normalized = normalizePath(path);
    if (!normalized)
    {
        failClosed_ = true;
        return;
    }
    readOnlyPaths_.insert(comparisonKey(*normalized));
}

void SecurityManager::blockAllPaths()
{
    allBlocked_ = true;
}

void SecurityManager::setAllReadOnly()
{
    allReadOnly_ = true;
}

std::string SecurityManager::stripWindowsStreams(std::string_view path)
{
    // 드라이브 문자 콜론(X:, \\?\X:, \\.\X:)만 남기고 나머지 구성 요소의 첫 `:` 부터 뒤를 뗀다
    std::size_t pos = 0;
    if (path.size() >= 2 && isAsciiAlpha(path[0]) && path[1] == ':')
    {
        pos = 2;
    }
    else if (path.size() >= 6 && isPathSeparator(path[0]) && isPathSeparator(path[1]) &&
             (path[2] == '?' || path[2] == '.') && isPathSeparator(path[3]) &&
             isAsciiAlpha(path[4]) && path[5] == ':')
    {
        pos = 6;
    }

    std::string result;
    result.reserve(path.size());
    result.append(path.substr(0, pos));

    bool inStream = false;
    for (std::size_t i = pos; i < path.size(); ++i)
    {
        const char ch = path[i];
        if (isPathSeparator(ch))
        {
            inStream = false;
            result.push_back(ch);
        }
        else if (ch == ':')
        {
            inStream = true;
        }
        else if (!inStream)
        {
            result.push_back(ch);
        }
    }
    return result;
}

bool SecurityManager::hasWindowsDriveRoot(std::string_view normalizedPath)
{
    return normalizedPath.size() >= 3 && isAsciiAlpha(normalizedPath[0]) &&
           normalizedPath[1] == ':' && normalizedPath[2] == '/';
}

bool SecurityManager::isWindowsVerbatimPath(std::string_view path)
{
    return path.starts_with("\\\\?\\");
}

std::string SecurityManager::translateNtObjectPrefix(std::string_view target)
{
    // 정션의 SubstituteName(\??\C:\...)을 그대로 붙이면 현재 드라이브 아래 상대 경로가 된다
    if (target.starts_with("\\??\\"))
    {
        return "\\\\?\\" + std::string(target.substr(4));
    }
    return std::string(target);
}

bool SecurityManager::hasVerbatimUnnormalizedSyntax(std::string_view path)
{
    if (!isWindowsVerbatimPath(path))
    {
        return false;
    }
    const std::string_view rest = path.substr(4);
    if (rest.empty() || rest.find('/') != std::string_view::npos)
    {
        return true;
    }

    const std::string stripped = stripWindowsStreams(rest);
    if (stripped.empty())
    {
        return true;
    }

    std::string_view body(stripped);
    if (body.size() >= 3 && isAsciiAlpha(body[0]) && body[1] == ':' && body[2] == '\\')
    {
        body.remove_prefix(3);
    }
    // 드라이브 루트(`C:\`) 뒤 단일 `\` 가 아니라면 끝의 단일 디렉터리 구분자만 허용한다
    if (body.size() > 1 && body.back() == '\\')
    {
        body.remove_suffix(1);
    }
    if (body.empty())
    {
        return false;
    }

    std::size_t pos = 0;
    while (true)
    {
        const std::size_t sep = body.find('\\', pos);
        const std::string_view part =
            (sep == std::string_view::npos) ? body.substr(pos) : body.substr(pos, sep - pos);
        if (part.empty() || part == "." || part == ".." || part.back() == '.' || part.back() == ' ')
        {
            return true;
        }
        if (sep == std::string_view::npos)
        {
            break;
        }
        pos = sep + 1;
    }
    return false;
}

bool SecurityManager::verbatimDrivePathsMatch(std::string_view rawVerbatimPath, std::string_view unprefixedNormalized)
{
    if (hasVerbatimUnnormalizedSyntax(rawVerbatimPath) || !hasWindowsDriveRoot(unprefixedNormalized))
    {
        return false;
    }

    const std::string stripped = stripWindowsStreams(rawVerbatimPath.substr(4));
    if (stripped.size() < 3 || !isAsciiAlpha(stripped[0]) || stripped[1] != ':' || stripped[2] != '\\')
    {
        return false;
    }
    if (asciiLower(stripped[0]) != asciiLower(unprefixedNormalized[0]))
    {
        return false;
    }

    std::string rawBody(stripped.substr(3));
    if (!rawBody.empty() && rawBody.back() == '\\')
    {
        rawBody.pop_back();
    }
    for (char& ch : rawBody)
    {
        if (ch == '\\')
        {
            ch = '/';
        }
    }

    std::string_view normBody = unprefixedNormalized.substr(3);
    if (!normBody.empty() && normBody.back() == '/')
    {
        normBody.remove_suffix(1);
    }
    return rawBody == normBody;
}

bool SecurityManager::windowsPathInterpretationsAgree(
    std::string_view whole, std::string_view perComponent, std::string_view unprefixed)
{
    if (whole.empty() || perComponent.empty())
    {
        return false;
    }
    const std::string wholeForm = canonicalWindowsComparisonForm(whole);
    if (wholeForm != canonicalWindowsComparisonForm(perComponent))
    {
        return false;
    }
    if (!unprefixed.empty() && wholeForm != canonicalWindowsComparisonForm(unprefixed))
    {
        return false;
    }
    return true;
}

bool SecurityManager::checkFileAccess(const std::string& path, FileOperation operation)
{
    bool postLinkAmbiguous = false;
    // 막을 경로를 알 수 없거나 물어본 경로를 정규화할 수 없으면 판단할 수 없다. 모드와 관계없이 거부한다
    const auto normalizedPath = normalizePathInternal(path, &postLinkAmbiguous);
    if (failClosed_ || !normalizedPath)
    {
        return false;
    }
#if defined(_WIN32) && !defined(KINGSEJONG_WASM)
    // 제한이 하나라도 있을 때 원본 경로나 링크를 푼 뒤의 경로 해석이 둘 이상으로 갈리면 거부한다
    if (hasRestrictions() && (postLinkAmbiguous || hasWindowsPathAmbiguity(path)))
    {
        return false;
    }
#endif
    if (!isAllowedByRules(*normalizedPath, operation))
    {
        return false;
    }
    if (operation != FileOperation::DELETE)
    {
        return true;
    }

    // 링크를 지우거나 옮기면 가리키는 파일이 아니라 링크가 없어지고, link/ 로 적으면 가리키는 폴더의 내용이 없어진다.
    // 그래서 링크가 놓인 자리도 규칙을 지나야 한다
    const auto entry = entryPath(path, *normalizedPath);
    return entry && isAllowedByRules(*entry, operation);
}

bool SecurityManager::isAllowedByRules(const std::string& normalizedPath, FileOperation operation)
{
    // 전체 금지·전체 읽기 전용은 드라이브와 네트워크 경로를 가리지 않는다
    if (allBlocked_)
    {
        return false;
    }
    if (allReadOnly_ && (operation == FileOperation::WRITE || operation == FileOperation::DELETE))
    {
        return false;
    }

    // 막는 규칙은 같은 파일을 가리키는 다른 표기에도 걸리도록 비교용 키로 본다
    const std::string key = comparisonKey(normalizedPath);

    // 블랙리스트 확인 (최우선)
    if (isBlacklisted(key))
    {
        return false;
    }

    // 읽기 전용 경로에서 쓰기/삭제 작업 차단
    if (isReadOnly(key))
    {
        if (operation == FileOperation::WRITE || operation == FileOperation::DELETE)
        {
            return false;
        }
    }

#if defined(_WIN32)
    // 다 푼 뒤 루트가 X:/ 모양이 아니면 로컬 파일의 다른 이름일 수 있어 규칙과 견줄 수 없다
    if (!hasWindowsDriveRoot(normalizedPath))
    {
        if (!blacklist_.empty())
        {
            return false;
        }
        if (!readOnlyPaths_.empty() &&
            (operation == FileOperation::WRITE || operation == FileOperation::DELETE))
        {
            return false;
        }
        if (currentMode_ == SecurityMode::UNTRUSTED)
        {
            return false;
        }
    }
#endif

    // 모드별 처리
    switch (currentMode_)
    {
    case SecurityMode::TRUSTED:
        // TRUSTED 모드: 블랙리스트만 확인 (위에서 이미 확인)
        return true;

    case SecurityMode::SANDBOX:
        // SANDBOX 모드: 화이트리스트에 있는 경로만 허용. 대소문자를 구분하는 볼륨에서 허용하지 않은
        // 다른 폴더가 열리지 않도록 키로 바꾸지 않고 정규화한 경로를 그대로 비교한다
        return isWhitelisted(normalizedPath);

    case SecurityMode::UNTRUSTED:
        // UNTRUSTED 모드: 민감한 경로 차단, /tmp는 허용
        if (isSensitivePath(normalizedPath))
        {
            return false;
        }
        return true;

    default:
        return false;
    }
}

bool SecurityManager::checkEnvironmentWrite()
{
    return currentMode_ != SecurityMode::SANDBOX;
}

bool SecurityManager::hasRestrictions()
{
    return currentMode_ != SecurityMode::TRUSTED || !blacklist_.empty() || !readOnlyPaths_.empty() ||
           allBlocked_ || allReadOnly_ || failClosed_;
}

void SecurityManager::reset()
{
    currentMode_ = SecurityMode::TRUSTED;
    whitelist_.clear();
    blacklist_.clear();
    readOnlyPaths_.clear();
    allBlocked_ = false;
    allReadOnly_ = false;
    failClosed_ = false;
}

std::optional<std::string> SecurityManager::normalizePath(const std::string& path)
{
    return normalizePathInternal(path, nullptr);
}

std::optional<std::string> SecurityManager::normalizePathInternal(const std::string& path, bool* postLinkAmbiguous)
{
    // 파일 API 는 NUL 앞까지만 읽으므로, NUL 이 든 경로는 검사한 이름과 실제로 여는 이름이 달라진다
    if (path.empty() || path.find('\0') != std::string::npos)
    {
        return std::nullopt;
    }

    try
    {
        fs::path p(path);

#ifdef KINGSEJONG_WASM
        static_cast<void>(postLinkAmbiguous);
        // 브라우저 WASM(-s FILESYSTEM=0)에서는 getcwd/stat64 같은 파일시스템 syscall 호출 시
        // 런타임이 즉시 abort 하므로 순수 어휘적 경로 정규화만 수행한다.
        if (p.is_relative())
        {
            p = fs::path("/") / p;
        }
        p = p.lexically_normal();
#else
#if defined(_WIN32)
        const auto prepared = prepareWindowsPath(path);
        if (!prepared)
        {
            return std::nullopt;
        }
        p = *prepared;
#else
        // 상대 경로를 절대 경로로 변환
        if (p.is_relative())
        {
            p = fs::current_path() / p;
        }
#endif

        const std::optional<fs::path> resolved = resolvePath(p, postLinkAmbiguous);
        if (!resolved)
        {
            return std::nullopt;
        }
        p = *resolved;
#endif

        // 문자열로 변환. Windows 에서도 구분자를 / 로 통일해야 접두 비교(pathStartsWith)가
        // 화이트리스트·블랙리스트와 같은 모양으로 맞는다.
        std::string normalized = p.generic_string();

        // 디렉토리 경로는 /로 끝나도록
        if ((path.back() == '/' || path.back() == '\\') && !normalized.empty() && normalized.back() != '/')
        {
            normalized += '/';
        }

        // 비교용 키를 만들 수 없는 이름(잘못된 인코딩)은 규칙과 견줄 수 없으므로 여기서 걸러 낸다
        static_cast<void>(comparisonKey(normalized));

        return normalized;
    }
    catch (...)
    {
        return std::nullopt;
    }
}

std::optional<std::string> SecurityManager::entryPath(const std::string& path, const std::string& normalizedPath)
{
#ifdef KINGSEJONG_WASM
    // 링크를 풀지 않으므로 정규화한 경로가 곧 그 자리다
    static_cast<void>(path);
    return normalizedPath;
#else
    try
    {
#if defined(_WIN32)
        const auto prepared = prepareWindowsPath(path);
        if (!prepared)
        {
            return std::nullopt;
        }
        fs::path entry = *prepared;
#else
        fs::path entry(path);
#endif
        if (!entry.has_filename())
        {
            entry = entry.parent_path();
        }
        fs::path name = entry.filename();
        if (name.empty() || name == "." || name == "..")
        {
            return normalizedPath;
        }

        const fs::path parent = entry.parent_path();
        const auto folder = normalizePath(parent.empty() ? "." : parent.string());
        if (!folder)
        {
            return std::nullopt;
        }
        fs::path folderPath(*folder);

#if defined(_WIN32)
        // 상위 폴더를 풀며 접두가 벗겨져 드라이브 경로가 됐으면, 접두 없이 파일 API 에 넘겼을 때의 이름으로 맞춘다
        fs::path combined = folderPath / name;
        if (hasWindowsDriveRoot(combined.generic_string()))
        {
            const auto recanonicalized = prepareWindowsPath(combined.string());
            if (!recanonicalized)
            {
                return std::nullopt;
            }
            if (!hasWindowsDriveRoot(recanonicalized->generic_string()) || !recanonicalized->has_filename())
            {
                const std::string recanonicalizedStr = recanonicalized->generic_string();
                static_cast<void>(comparisonKey(recanonicalizedStr));
                return recanonicalizedStr;
            }
            folderPath = recanonicalized->parent_path();
            name = recanonicalized->filename();
        }
        // 링크를 따라가지 않고 디스크의 긴 이름(8.3·대소문자·끝 점)으로 바꾼다
        name = onDiskEntryName(folderPath, name);
#endif

        // 링크가 아니면 디스크에 적힌 이름(대소문자)으로 견준다. 허용 목록은 이름을 그대로 비교하기 때문이다
        std::error_code ec;
        const fs::path onDisk = fs::path(normalizedPath.substr(0, normalizedPath.find_last_not_of('/') + 1)).filename();
        if (!onDisk.empty() && !isLinkStatus(fs::symlink_status(folderPath / name, ec)) &&
            comparisonKey(onDisk.string()) == comparisonKey(name.string()))
        {
            name = onDisk;
        }

        const std::string result = (folderPath / name).generic_string();
        static_cast<void>(comparisonKey(result));
        return result;
    }
    catch (...)
    {
        return std::nullopt;
    }
#endif
}

std::string SecurityManager::comparisonKey(const std::string& normalizedPath)
{
#if defined(__APPLE__)
    // APFS·HFS+ 의 기본 볼륨은 대소문자와 유니코드 결합 방식(NFC·NFD)을 구분하지 않는다
    const std::unique_ptr<const __CFString, CFReleaser> source(CFStringCreateWithBytes(
        kCFAllocatorDefault, reinterpret_cast<const UInt8*>(normalizedPath.data()),
        static_cast<CFIndex>(normalizedPath.size()), kCFStringEncodingUTF8, false));
    if (!source)
    {
        throw std::runtime_error("경로가 올바른 UTF-8 이 아닙니다");
    }
    const std::unique_ptr<__CFString, CFReleaser> folded(
        CFStringCreateMutableCopy(kCFAllocatorDefault, 0, source.get()));
    if (!folded)
    {
        throw std::runtime_error("경로의 비교용 키를 만들 수 없습니다");
    }
    CFStringNormalize(folded.get(), kCFStringNormalizationFormD);
    CFStringFold(folded.get(), kCFCompareCaseInsensitive, nullptr);
    CFStringNormalize(folded.get(), kCFStringNormalizationFormC);

    const CFRange all = CFRangeMake(0, CFStringGetLength(folded.get()));
    CFIndex size = 0;
    CFStringGetBytes(folded.get(), all, kCFStringEncodingUTF8, 0, false, nullptr, 0, &size);
    std::string key(static_cast<std::size_t>(size), '\0');
    if (CFStringGetBytes(folded.get(), all, kCFStringEncodingUTF8, 0, false,
                         reinterpret_cast<UInt8*>(key.data()), size, &size) != all.length)
    {
        throw std::runtime_error("경로의 비교용 키를 만들 수 없습니다");
    }
    return key;
#elif defined(_WIN32)
    // NTFS 의 기본 설정은 대소문자를 구분하지 않는다. LCMAP_LOWERCASE 는 파일 시스템의 대소문자 규칙을 쓴다
    const std::wstring wide = fs::path(normalizedPath).wstring();
    const int length = static_cast<int>(wide.size());
    const int foldedLength = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, wide.data(), length,
                                           nullptr, 0, nullptr, nullptr, 0);
    std::wstring folded(static_cast<std::size_t>(foldedLength), L'\0');
    if (foldedLength <= 0 ||
        LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, wide.data(), length,
                      folded.data(), foldedLength, nullptr, nullptr, 0) != foldedLength)
    {
        throw std::runtime_error("경로의 비교용 키를 만들 수 없습니다");
    }
    // 코드 페이지에 없는 글자도 잃지 않도록 UTF-8 로 돌려준다
    const std::u8string key = fs::path(folded).generic_u8string();
    return std::string(reinterpret_cast<const char*>(key.data()), key.size());
#else
    return normalizedPath;
#endif
}

bool SecurityManager::isBlacklisted(const std::string& key)
{
    for (const auto& blockedPath : blacklist_)
    {
        if (pathStartsWith(key, blockedPath))
        {
            return true;
        }
    }
    return false;
}

bool SecurityManager::isWhitelisted(const std::string& normalizedPath)
{
    for (const auto& allowedPath : whitelist_)
    {
        if (pathStartsWith(normalizedPath, allowedPath))
        {
            return true;
        }
    }
    return false;
}

bool SecurityManager::isReadOnly(const std::string& key)
{
    for (const auto& readOnlyPath : readOnlyPaths_)
    {
        if (pathStartsWith(key, readOnlyPath))
        {
            return true;
        }
    }
    return false;
}

bool SecurityManager::isSensitivePath(const std::string& normalizedPath)
{
    // UNTRUSTED 모드에서 차단할 민감한 경로들
    static const std::vector<std::string> sensitivePaths = {
        "/etc/",
        "/root/",
        "/sys/",
        "/proc/",
        "/dev/",
        "/boot/",
        "/var/log/",
        "/usr/bin/",
        "/usr/sbin/",
        "/sbin/",
        "/bin/",
        // macOS symlink 경로들
        "/private/etc/",
        "/private/var/log/",
        // Windows
        "/Windows/",
        "/Program Files/",
        "/Program Files (x86)/",
        "/ProgramData/"
    };

    // 드라이브 문자(C:)를 뗀 루트 기준 경로로 비교한다. POSIX 에서는 그대로이고, Windows 에서는
    // "C:/Windows/..." 가 "/Windows/..." 로 맞춰져 드라이브와 무관하게 걸린다.
    fs::path p(normalizedPath);
    const std::string key = comparisonKey("/" + p.relative_path().generic_string());
    for (const auto& sensitivePath : sensitivePaths)
    {
        if (pathStartsWith(key, comparisonKey(sensitivePath)))
        {
            return true;
        }
    }

    return false;
}

bool SecurityManager::pathStartsWith(const std::string& path, const std::string& prefix)
{
    // 디렉토리 규칙(data/)은 디렉토리 자체(data)에도 걸려야 하므로 끝의 / 를 떼고 비교한다.
    // 루트(/)는 빈 접두사가 되어 모든 절대 경로와 맞는다.
    std::string_view base(prefix);
    if (base.ends_with('/'))
    {
        base.remove_suffix(1);
    }
    if (!path.starts_with(base))
    {
        return false;
    }

    // 이름이 접두로 겹치는 이웃(data2)은 다른 경로다
    return path.length() == base.length() || path[base.length()] == '/';
}

} // namespace security
} // namespace kingsejong
