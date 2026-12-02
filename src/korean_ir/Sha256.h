#pragma once

/**
 * @file Sha256.h
 * @brief Pure C++23 FIPS 180-4 SHA-256 hashing utility for deterministic lockfiles.
 * @author KingSejong Team
 * @date 2026-12-02
 */

#include <string>
#include <string_view>

namespace kingsejong {
namespace korean_ir {

/**
 * @brief Compute the lowercase 64-character hexadecimal SHA-256 digest of raw bytes.
 * @param data Raw input byte sequence (hashed verbatim, including any CRLF bytes).
 * @return Lowercase 64-character hexadecimal SHA-256 digest string.
 */
std::string sha256Hex(std::string_view data);

} // namespace korean_ir
} // namespace kingsejong
