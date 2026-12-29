#pragma once

/**
 * @file FileIO.h
 * @brief 명령이 함께 쓰는 파일 읽기
 * @author KingSejong Team
 * @date 2026-12-26
 */

#include <string>

namespace kingsejong {
namespace cli {

/**
 * @brief 파일을 바이트 그대로 읽는다.
 * @param path 파일 경로
 * @param out 읽은 내용 (실패하면 바뀌지 않는다)
 * @return 읽었으면 true, 디렉터리이거나 읽지 못했으면 false
 */
bool readBinaryFile(const std::string& path, std::string& out);

} // namespace cli
} // namespace kingsejong
