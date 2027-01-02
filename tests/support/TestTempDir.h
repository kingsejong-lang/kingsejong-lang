/**
 * @file TestTempDir.h
 * @brief Per-test scratch directories for tests that touch the filesystem.
 *
 * ctest runs every test in its own process, possibly in parallel (ctest -j).
 * Fixtures that share one fixed directory race with each other: one test's
 * TearDown removes files another test is still using. Deriving the directory
 * name from the running test keeps each test isolated.
 */
#pragma once

#include <gtest/gtest.h>
#include <filesystem>
#include <string>

namespace kingsejong::test {

/**
 * @brief Remove a test scratch directory, falling back to an extended-length path on Windows.
 *
 * Literal trailing-dot or trailing-space entries (for example created when a security mutant
 * disables stream or trailing-dot normalization) cannot be deleted by plain Win32 remove_all.
 */
inline void removeTestDir(const std::filesystem::path& dir, std::error_code& ec)
{
    ec.clear();
    std::filesystem::remove_all(dir, ec);
#if defined(_WIN32)
    std::error_code existsEc;
    if (ec || std::filesystem::exists(dir, existsEc))
    {
        std::error_code absEc;
        const auto absDir = std::filesystem::absolute(dir, absEc);
        if (!absEc)
        {
            std::wstring wide = absDir.wstring();
            for (wchar_t& ch : wide)
            {
                if (ch == L'/')
                {
                    ch = L'\\';
                }
            }
            if (wide.size() >= 2 && wide[1] == L':' && !wide.starts_with(L"\\\\?\\"))
            {
                wide = L"\\\\?\\" + wide;
                std::error_code extEc;
                std::filesystem::remove_all(std::filesystem::path(wide), extEc);
                ec = extEc;
            }
        }
    }
#endif
}

/**
 * @brief Return a fresh, empty directory unique to the current test.
 * @param prefix Human-readable prefix, e.g. "kingsejong_module_test"
 *
 * The directory lives under the system temporary directory and is named
 * <prefix>_<suite>_<test>. Any leftover from an earlier aborted run is removed first.
 */
inline std::filesystem::path uniqueTestDir(const std::string& prefix)
{
    const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
    auto dir = std::filesystem::temp_directory_path()
               / (prefix + "_" + info->test_suite_name() + "_" + info->name());
    std::error_code ec;
    removeTestDir(dir, ec);
    if (ec)
    {
        std::filesystem::remove_all(dir);
    }
    std::filesystem::create_directories(dir);
    return dir;
}

} // namespace kingsejong::test
