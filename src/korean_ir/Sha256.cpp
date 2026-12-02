/**
 * @file Sha256.cpp
 * @brief Pure C++23 FIPS 180-4 SHA-256 implementation for deterministic lockfiles.
 * @author KingSejong Team
 * @date 2026-12-02
 */

#include "korean_ir/Sha256.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <locale>
#include <sstream>
#include <string>
#include <string_view>

namespace {

constexpr std::array<std::uint32_t, 8> kInitialHash = {
    0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
    0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U
};

constexpr std::array<std::uint32_t, 64> kRoundConstants = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U,
    0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
    0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U,
    0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
    0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU,
    0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
    0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
    0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U,
    0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
    0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U,
    0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U,
    0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U,
    0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U
};

constexpr std::uint32_t rotr(std::uint32_t x, unsigned int n) noexcept
{
    return (x >> n) | (x << (32U - n));
}

constexpr std::uint32_t ch(std::uint32_t x, std::uint32_t y, std::uint32_t z) noexcept
{
    return (x & y) ^ (~x & z);
}

constexpr std::uint32_t maj(std::uint32_t x, std::uint32_t y, std::uint32_t z) noexcept
{
    return (x & y) ^ (x & z) ^ (y & z);
}

constexpr std::uint32_t bigSigma0(std::uint32_t x) noexcept
{
    return rotr(x, 2U) ^ rotr(x, 13U) ^ rotr(x, 22U);
}

constexpr std::uint32_t bigSigma1(std::uint32_t x) noexcept
{
    return rotr(x, 6U) ^ rotr(x, 11U) ^ rotr(x, 25U);
}

constexpr std::uint32_t smallSigma0(std::uint32_t x) noexcept
{
    return rotr(x, 7U) ^ rotr(x, 18U) ^ (x >> 3U);
}

constexpr std::uint32_t smallSigma1(std::uint32_t x) noexcept
{
    return rotr(x, 17U) ^ rotr(x, 19U) ^ (x >> 10U);
}

void processBlock(const std::array<std::uint8_t, 64>& block, std::array<std::uint32_t, 8>& state) noexcept
{
    std::array<std::uint32_t, 64> w{};
    for (std::size_t i = 0; i < 16; ++i)
    {
        const std::size_t offset = i * 4U;
        w[i] = (static_cast<std::uint32_t>(block[offset]) << 24U) |
               (static_cast<std::uint32_t>(block[offset + 1U]) << 16U) |
               (static_cast<std::uint32_t>(block[offset + 2U]) << 8U) |
               static_cast<std::uint32_t>(block[offset + 3U]);
    }
    for (std::size_t i = 16; i < 64; ++i)
    {
        w[i] = smallSigma1(w[i - 2U]) + w[i - 7U] + smallSigma0(w[i - 15U]) + w[i - 16U];
    }

    std::uint32_t a = state[0];
    std::uint32_t b = state[1];
    std::uint32_t c = state[2];
    std::uint32_t d = state[3];
    std::uint32_t e = state[4];
    std::uint32_t f = state[5];
    std::uint32_t g = state[6];
    std::uint32_t h = state[7];

    for (std::size_t i = 0; i < 64; ++i)
    {
        const std::uint32_t t1 = h + bigSigma1(e) + ch(e, f, g) + kRoundConstants[i] + w[i];
        const std::uint32_t t2 = bigSigma0(a) + maj(a, b, c);
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }

    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}

} // namespace

namespace kingsejong {
namespace korean_ir {

std::string sha256Hex(std::string_view data)
{
    std::array<std::uint32_t, 8> state = kInitialHash;
    std::array<std::uint8_t, 64> block{};
    std::size_t blockLen = 0;

    for (const char c : data)
    {
        block[blockLen++] = static_cast<std::uint8_t>(static_cast<unsigned char>(c));
        if (blockLen == 64U)
        {
            processBlock(block, state);
            blockLen = 0;
        }
    }

    const std::uint64_t bitLength = static_cast<std::uint64_t>(data.size()) * 8ULL;

    block[blockLen++] = 0x80U;
    if (blockLen > 56U)
    {
        for (std::size_t i = blockLen; i < 64U; ++i)
        {
            block[i] = 0U;
        }
        processBlock(block, state);
        blockLen = 0;
    }

    for (std::size_t i = blockLen; i < 56U; ++i)
    {
        block[i] = 0U;
    }

    for (std::size_t i = 0; i < 8U; ++i)
    {
        const unsigned int shift = 56U - static_cast<unsigned int>(i) * 8U;
        block[56U + i] = static_cast<std::uint8_t>((bitLength >> shift) & 0xffULL);
    }
    processBlock(block, state);

    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << std::hex << std::nouppercase << std::setfill('0');
    for (const std::uint32_t word : state)
    {
        oss << std::setw(8) << word;
    }
    return oss.str();
}

} // namespace korean_ir
} // namespace kingsejong
