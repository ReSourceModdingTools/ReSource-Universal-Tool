#pragma once
// CPU BC1/BC2/BC3 block decode to tightly packed RGBA8 rows. Integer formulas are the ones in
// modules/RePort/porting/port_vtf_atlas.py decode_frame (565 expansion with rounding, truncating 1/3 and 1/2 palette
// interpolation, BC1 3-colour/punch-through when c0 <= c1, BC2/BC3 colour blocks always 4-colour), so both paths
// produce identical bytes. Block rows are independent and each writes its own output rows, so the result does not
// depend on the worker count or completion order.
#include "formats/parallel_open.hpp"
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

namespace rsr::bc
{
enum class Format
{
    BC1,
    BC2,
    BC3
};

inline std::size_t block_bytes(Format f) { return f == Format::BC1 ? 8 : 16; }

inline std::size_t encoded_size(Format f, std::uint32_t width, std::uint32_t height)
{
    return ((std::size_t(width) + 3) / 4) * ((std::size_t(height) + 3) / 4) * block_bytes(f);
}

inline void decode_block_rows(const std::uint8_t *src, std::uint32_t width, std::uint32_t height, Format f,
                              std::uint8_t *out, std::uint32_t by0, std::uint32_t by1)
{
    const std::size_t wide = (std::size_t(width) + 3) / 4, bb = block_bytes(f);
    const auto expand = [](unsigned v, std::uint8_t *c) {
        c[0] = std::uint8_t((((v >> 11) & 31) * 255 + 15) / 31);
        c[1] = std::uint8_t((((v >> 5) & 63) * 255 + 31) / 63);
        c[2] = std::uint8_t(((v & 31) * 255 + 15) / 31);
    };
    for (std::size_t by = by0; by < by1; ++by)
        for (std::size_t bx = 0; bx < wide; ++bx)
        {
            const std::uint8_t *b = src + (by * wide + bx) * bb;
            const std::uint8_t *c = f == Format::BC1 ? b : b + 8;
            const unsigned c0 = c[0] | unsigned(c[1]) << 8, c1 = c[2] | unsigned(c[3]) << 8;
            const std::uint32_t idx =
                c[4] | std::uint32_t(c[5]) << 8 | std::uint32_t(c[6]) << 16 | std::uint32_t(c[7]) << 24;
            std::uint8_t pal[4][4];
            expand(c0, pal[0]);
            expand(c1, pal[1]);
            const bool four = f != Format::BC1 || c0 > c1;
            for (int k = 0; k < 3; ++k)
                if (four)
                {
                    pal[2][k] = std::uint8_t((2 * pal[0][k] + pal[1][k]) / 3);
                    pal[3][k] = std::uint8_t((pal[0][k] + 2 * pal[1][k]) / 3);
                }
                else
                {
                    pal[2][k] = std::uint8_t((pal[0][k] + pal[1][k]) / 2);
                    pal[3][k] = 0;
                }
            pal[0][3] = pal[1][3] = pal[2][3] = 255;
            pal[3][3] = four ? 255 : 0;
            std::uint8_t ap[8]{};
            std::uint64_t abits = 0;
            if (f == Format::BC2)
                for (int i = 0; i < 8; ++i)
                    abits |= std::uint64_t(b[i]) << (8 * i);
            else if (f == Format::BC3)
            {
                const unsigned a0 = b[0], a1 = b[1];
                ap[0] = std::uint8_t(a0), ap[1] = std::uint8_t(a1);
                if (a0 > a1)
                    for (unsigned i = 1; i < 7; ++i)
                        ap[i + 1] = std::uint8_t(((7 - i) * a0 + i * a1) / 7);
                else
                {
                    for (unsigned i = 1; i < 5; ++i)
                        ap[i + 1] = std::uint8_t(((5 - i) * a0 + i * a1) / 5);
                    ap[6] = 0, ap[7] = 255;
                }
                for (int i = 0; i < 6; ++i)
                    abits |= std::uint64_t(b[2 + i]) << (8 * i);
            }
            for (std::size_t y = 0; y < 4 && by * 4 + y < height; ++y)
                for (std::size_t x = 0; x < 4 && bx * 4 + x < width; ++x)
                {
                    const unsigned px = unsigned(y * 4 + x);
                    const std::uint8_t *col = pal[(idx >> (2 * px)) & 3];
                    std::uint8_t *d = out + ((by * 4 + y) * width + bx * 4 + x) * 4;
                    d[0] = col[0], d[1] = col[1], d[2] = col[2];
                    d[3] = f == Format::BC1   ? col[3]
                           : f == Format::BC2 ? std::uint8_t(((abits >> (4 * px)) & 15) * 17)
                                              : ap[(abits >> (3 * px)) & 7];
                }
        }
}

// Decodes the whole surface on the shared bounded pool (parallel_for_budgeted); at most `threads` workers.
// Work is split into one item per block row; the pool hands items out dynamically, so no per-thread split is fixed.
inline std::vector<std::uint8_t> decode_rgba8(std::span<const std::uint8_t> src, std::uint32_t width,
                                              std::uint32_t height, Format f, unsigned threads)
{
    if (!width || !height)
        throw std::runtime_error("BC decode requires positive dimensions");
    if (src.size() != encoded_size(f, width, height))
        throw std::runtime_error("BC payload size differs from its format and dimensions");
    std::vector<std::uint8_t> out(std::size_t(width) * height * 4);
    const std::uint32_t high = (height + 3) / 4;
    // No byte budget: the output is allocated up front and rows hold no extra memory while they run.
    parallel_for_budgeted(
        high, {}, UINT64_MAX,
        [&](std::size_t by) { decode_block_rows(src.data(), width, height, f, out.data(), std::uint32_t(by), std::uint32_t(by + 1)); },
        threads ? threads : 1u);
    return out;
}
} // namespace rsr::bc
