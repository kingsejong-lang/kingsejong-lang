/**
 * @file CliLibraryTest.cpp
 * @brief 명령줄 코드(kingsejong_cli)를 실행 파일 없이 부를 수 있는지 확인한다
 *
 * 명령 전체의 출력과 종료 코드는 tests/cli/command_matrix.sh 가 비교한다.
 */

#include <gtest/gtest.h>
#include "cli/CliOptions.h"
#include "cli/FileIO.h"
#include "support/TestTempDir.h"
#include <filesystem>
#include <fstream>
#include <string>

using namespace kingsejong;

TEST(CliLibraryTest, ReadBinaryFileShouldKeepEveryByte)
{
    const auto dir = test::uniqueTestDir("kingsejong_cli_library_test");
    const auto path = dir / "bytes.bin";
    const std::string bytes("a\r\n\0\xff한", 8);
    std::ofstream(path, std::ios::binary) << bytes;

    std::string out = "이전 내용";
    EXPECT_TRUE(cli::readBinaryFile(path.string(), out));
    EXPECT_EQ(out, bytes);

    std::filesystem::remove_all(dir);
}

TEST(CliLibraryTest, ReadBinaryFileShouldLeaveOutputWhenItFails)
{
    const auto dir = test::uniqueTestDir("kingsejong_cli_library_test");

    std::string out = "그대로";
    EXPECT_FALSE(cli::readBinaryFile((dir / "none.bin").string(), out));
    EXPECT_FALSE(cli::readBinaryFile(dir.string(), out));
    EXPECT_EQ(out, "그대로");

    std::filesystem::remove_all(dir);
}

TEST(CliLibraryTest, ParsePositiveSecondsShouldAcceptPositiveIntegers)
{
    long long seconds = -1;
    EXPECT_TRUE(cli::parsePositiveSeconds("1", seconds));
    EXPECT_EQ(seconds, 1);
    EXPECT_TRUE(cli::parsePositiveSeconds("030", seconds));
    EXPECT_EQ(seconds, 30);
    EXPECT_TRUE(cli::parsePositiveSeconds("999999999", seconds));
    EXPECT_EQ(seconds, 999999999);
}

TEST(CliLibraryTest, ParsePositiveSecondsShouldRejectOtherText)
{
    long long seconds = -1;
    for (const char* text : {"", "0", "-1", "+1", " 1", "1.5", "5s", "1000000000"})
    {
        EXPECT_FALSE(cli::parsePositiveSeconds(text, seconds)) << '"' << text << '"';
    }
}
