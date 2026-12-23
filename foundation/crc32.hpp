#pragma once
// IEEE CRC-32 (reflected 0xedb88320), 16 bytes per step. crc32_combine joins the CRCs of 2 neighbouring blocks, so the
// blocks of one large file can be read and checked on separate threads.
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
namespace rsr
{
namespace crc32_detail
{
inline constexpr std::uint32_t polynomial = 0xedb88320u;
inline constexpr auto tables = []() {
    std::array<std::array<std::uint32_t, 256>, 16> t{};
    for (std::uint32_t i = 0; i < 256; ++i)
    {
        auto value = i;
        for (unsigned bit = 0; bit < 8; ++bit)
            value = (value >> 1) ^ (polynomial & (0u - (value & 1u)));
        t[0][i] = value;
    }
    for (std::size_t k = 1; k < t.size(); ++k)
        for (std::size_t i = 0; i < 256; ++i)
            t[k][i] = (t[k - 1][i] >> 8) ^ t[0][t[k - 1][i] & 255];
    return t;
}();
// Product of 2 polynomials modulo the CRC polynomial; bit 31 is x^0.
constexpr std::uint32_t multiply(std::uint32_t a, std::uint32_t b)
{
    std::uint32_t product = 0;
    for (std::uint32_t bit = 1u << 31; bit; bit >>= 1)
    {
        if (a & bit)
            product ^= b;
        b = (b >> 1) ^ (polynomial & (0u - (b & 1u)));
    }
    return product;
}
}
// CRC of `bytes`; pass the CRC of the bytes before them to continue it.
inline std::uint32_t crc32_of(std::span<const std::uint8_t> bytes, std::uint32_t before = 0)
{
    const auto &t = crc32_detail::tables;
    std::uint32_t crc = ~before;
    const auto *p = bytes.data();
    auto n = bytes.size();
    for (; n >= 16; p += 16, n -= 16)
    {
        const std::uint32_t a = crc ^ (std::uint32_t(p[0]) | std::uint32_t(p[1]) << 8 | std::uint32_t(p[2]) << 16 |
                                       std::uint32_t(p[3]) << 24);
        crc = t[15][a & 255] ^ t[14][(a >> 8) & 255] ^ t[13][(a >> 16) & 255] ^ t[12][a >> 24] ^ t[11][p[4]] ^
              t[10][p[5]] ^ t[9][p[6]] ^ t[8][p[7]] ^ t[7][p[8]] ^ t[6][p[9]] ^ t[5][p[10]] ^ t[4][p[11]] ^
              t[3][p[12]] ^ t[2][p[13]] ^ t[1][p[14]] ^ t[0][p[15]];
    }
    while (n--)
        crc = (crc >> 8) ^ t[0][(crc ^ *p++) & 255];
    return ~crc;
}
// CRC of 2 blocks in a row, from the CRC of each and the length of the second.
constexpr std::uint32_t crc32_combine(std::uint32_t first, std::uint32_t second, std::uint64_t second_bytes)
{
    std::uint32_t shift = 1u << 31, power = 1u << 23; // x^0, and x^8 for 1 byte
    for (; second_bytes; second_bytes >>= 1)
    {
        if (second_bytes & 1)
            shift = crc32_detail::multiply(shift, power);
        power = crc32_detail::multiply(power, power);
    }
    return crc32_detail::multiply(shift, first) ^ second;
}
}
