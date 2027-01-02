// Each function here names the Python function it copies. Python stays the reference: the order of every floating point
// operation, its rounding (half to even) and its sums (compensated, as in sum()) are kept, so the files are the same.
#include "modules/RePort/recolor_kernels.hpp"
#include "formats/bc_decode.hpp"
#include "formats/parallel_open.hpp"
#include "foundation/load_trace.hpp"
#include "foundation/map_parallel_sort.hpp"
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <numeric>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace rsr::recolor
{
namespace
{
using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using i64 = std::int64_t;

enum Operation : u32
{
    op_decode_bc7 = 1,
    op_blur,
    op_pieces,
    op_shares,
    op_spreads,
    op_apply,
    op_write,
    op_decode_bc
};

// ---------------------------------------------------------------- data in and out

// Room for numbers that are written before they are read.
template <class T> struct Block
{
    std::unique_ptr<T[]> data;
    std::size_t size = 0;
    Block() = default;
    explicit Block(std::size_t n) : data(std::make_unique_for_overwrite<T[]>(n)), size(n) {}
    T &operator[](std::size_t i) { return data[i]; }
    const T &operator[](std::size_t i) const { return data[i]; }
};
using Bytes = Block<u8>;

template <class T> std::span<const T> view(const Bytes &part)
{
    if (part.size % sizeof(T))
        throw Error("Recolor request has a part of a wrong size");
    return {reinterpret_cast<const T *>(part.data.get()), part.size / sizeof(T)};
}

struct Reply
{
    std::vector<Bytes> parts;
    void bytes(Bytes value) { parts.push_back(std::move(value)); }
    template <class T> void add(std::span<const T> values)
    {
        Bytes part(values.size_bytes());
        if (part.size)
            std::memcpy(part.data.get(), values.data(), part.size);
        parts.push_back(std::move(part));
    }
};

const Bytes &part_of(const std::vector<Bytes> &parts, std::size_t index)
{
    if (index >= parts.size())
        throw Error("Recolor request has too few parts");
    return parts[index];
}

// Numbers of a request in the order texture_recolor.py writes them.
class Reader
{
    std::span<const double> values_;
    std::size_t at_ = 0;

  public:
    explicit Reader(std::span<const double> values) : values_(values) {}
    double number()
    {
        if (at_ >= values_.size())
            throw Error("Recolor request ends too early");
        return values_[at_++];
    }
    i64 whole()
    {
        const double v = number();
        if (!(std::abs(v) < 9007199254740992.0) || v != std::floor(v))
            throw Error("Recolor request has no whole number where it needs one");
        return i64(v);
    }
    std::size_t count()
    {
        const auto v = whole();
        if (v < 0 || std::size_t(v) > values_.size() - at_)
            throw Error("Recolor request has a wrong count");
        return std::size_t(v);
    }
    bool flag() { return whole() != 0; }
};

struct Size
{
    std::size_t width, height;
    std::size_t texels() const { return width * height; }
};
Size size_of(Reader &in)
{
    const auto w = in.whole(), h = in.whole();
    if (w <= 0 || h <= 0 || w > INT32_MAX || h > INT32_MAX || u64(w) * u64(h) > UINT32_MAX)
        throw Error("Recolor request has a wrong texture size");
    return {std::size_t(w), std::size_t(h)};
}
void expect(std::size_t have, std::size_t want)
{
    if (have != want)
        throw Error("Recolor request has pixels of another size than its texture");
}

// Work on whole rows in even parts, more of them than workers so that no part is waited for.
template <class Work> void rows(std::size_t height, std::size_t step, Work &&work)
{
    parallel_for_budgeted((height + step - 1) / step, {}, UINT64_MAX,
                          [&](std::size_t i) { work(i * step, std::min(height, (i + 1) * step)); });
}

// ---------------------------------------------------------------- numbers as in Python

double rounded(double v) { return std::nearbyint(v); } // round(): half to even

struct Sum // sum() of floats
{
    double high = 0, low = 0;
    bool any = false;
    void add(double x)
    {
        if (!any)
        {
            high = 0 + x, any = true;
            return;
        }
        const double t = high + x;
        low += std::fabs(high) >= std::fabs(x) ? (high - t) + x : (x - t) + high;
        high = t;
    }
    double value() const { return low != 0 && std::isfinite(low) ? high + low : high; }
};

double lower_of(double a, double b) { return b < a ? b : a; }  // min(a, b)
double higher_of(double a, double b) { return b > a ? b : a; } // max(a, b)

double hypot2(double a, double b) // math.hypot of 2 numbers
{
    a = std::fabs(a), b = std::fabs(b);
    const double top = higher_of(a, b);
    if (top == 0)
        return top;
    int exponent;
    std::frexp(top, &exponent);
    const double scale = std::ldexp(1.0, -exponent);
    double total = 1.0, part1 = 0.0, part2 = 0.0;
    const auto add = [&](double x, double y) {
        const double hi = x * y, lo = std::fma(x, y, -hi), sum = total + hi;
        part2 += (total - sum) + hi;
        total = sum;
        part1 += lo;
    };
    add(a * scale, a * scale);
    add(b * scale, b * scale);
    double h = std::sqrt(total - 1.0 + (part1 + part2));
    add(-h, h);
    h += (total - 1.0 + (part1 + part2)) / (2.0 * h);
    return h / scale;
}

struct Lab
{
    double l, a, b;
};

struct Tables
{
    double linear[256];
    std::vector<u8> back;
    Tables() : back(65536)
    {
        for (int v = 0; v < 256; ++v)
            linear[v] = v <= 10 ? v / 255.0 / 12.92 : std::pow((v / 255.0 + 0.055) / 1.055, 2.4);
        for (int i = 0; i < 65536; ++i)
        {
            const double v = i / 65535.0;
            back[std::size_t(i)] =
                u8(rounded(255 * (v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(v, 1 / 2.4) - 0.055)));
        }
    }
};
const Tables tables;

Lab to_lab(u32 color)
{
    const double r = tables.linear[color & 255], g = tables.linear[color >> 8 & 255],
                 b = tables.linear[color >> 16 & 255];
    const auto f = [](double t) { return t > 0.008856 ? std::pow(t, 1.0 / 3) : 7.787 * t + 16.0 / 116; };
    const double x = f((0.4124 * r + 0.3576 * g + 0.1805 * b) / 0.9505),
                 y = f(0.2126 * r + 0.7152 * g + 0.0722 * b), z = f((0.0193 * r + 0.1192 * g + 0.9505 * b) / 1.089);
    return {116 * y - 16, 500 * (x - y), 200 * (y - z)};
}

u32 to_rgb(const Lab &lab)
{
    const double middle = (lab.l + 16) / 116;
    const auto g = [](double t) { return t > 0.206893 ? std::pow(t, 3.0) : (t - 16.0 / 116) / 7.787; };
    double x = g(middle + lab.a / 500), y = g(middle), z = g(middle - lab.b / 200);
    x = x * 0.9505, z = z * 1.089;
    u32 out = 0;
    const double channels[]{3.2406 * x - 1.5372 * y - 0.4986 * z, -0.9689 * x + 1.8758 * y + 0.0415 * z,
                            0.0557 * x - 0.2040 * y + 1.0570 * z};
    for (int k = 0; k < 3; ++k)
    {
        double v = channels[k];
        v = v < 0 ? 0.0 : v > 1 ? 1.0 : v;
        out |= u32(rounded(255 * (v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(v, 1 / 2.4) - 0.055))) << 8 * k;
    }
    return out;
}

// ---------------------------------------------------------------- BC7 blocks

struct Mode
{
    u8 subsets, shape, turn, pick, color, alpha, each, shared, first, second;
};
constexpr Mode modes[8]{{3, 4, 0, 0, 4, 0, 1, 0, 3, 0}, {2, 6, 0, 0, 6, 0, 0, 1, 3, 0}, {3, 6, 0, 0, 5, 0, 0, 0, 2, 0},
                        {2, 6, 0, 0, 7, 0, 1, 0, 2, 0}, {1, 0, 2, 1, 5, 6, 0, 0, 2, 3}, {1, 0, 2, 0, 7, 8, 0, 0, 2, 2},
                        {1, 0, 0, 0, 7, 7, 1, 0, 4, 0}, {2, 6, 0, 0, 5, 5, 1, 0, 2, 0}};
constexpr int weights2[]{0, 21, 43, 64}, weights3[]{0, 9, 18, 27, 37, 46, 55, 64},
    weights4[]{0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
const int *weights_of(int bits) { return bits == 2 ? weights2 : bits == 3 ? weights3 : weights4; }
// 1 bit (2 subsets) or 2 bits (3 subsets) per texel, texel 0 in the lowest
constexpr u16 two[64]{
    0xCCCC, 0x8888, 0xEEEE, 0xECC8, 0xC880, 0xFEEC, 0xFEC8, 0xEC80, 0xC800, 0xFFEC, 0xFE80, 0xE800, 0xFFE8, 0xFF00, 0xFFF0, 0xF000,
    0xF710, 0x008E, 0x7100, 0x08CE, 0x008C, 0x7310, 0x3100, 0x8CCE, 0x088C, 0x3110, 0x6666, 0x366C, 0x17E8, 0x0FF0, 0x718E, 0x399C,
    0xAAAA, 0xF0F0, 0x5A5A, 0x33CC, 0x3C3C, 0x55AA, 0x9696, 0xA55A, 0x73CE, 0x13C8, 0x324C, 0x3BDC, 0x6996, 0xC33C, 0x9966, 0x0660,
    0x0272, 0x04E4, 0x4E40, 0x2720, 0xC936, 0x936C, 0x39C6, 0x639C, 0x9336, 0x9CC6, 0x817E, 0xE718, 0xCCF0, 0x0FCC, 0x7744, 0xEE22};
constexpr u32 three[64]{
    0xAA685050, 0x6A5A5040, 0x5A5A4200, 0x5450A0A8, 0xA5A50000, 0xA0A05050, 0x5555A0A0, 0x5A5A5050,
    0xAA550000, 0xAA555500, 0xAAAA5500, 0x90909090, 0x94949494, 0xA4A4A4A4, 0xA9A59450, 0x2A0A4250,
    0xA5945040, 0x0A425054, 0xA5A5A500, 0x55A0A0A0, 0xA8A85454, 0x6A6A4040, 0xA4A45000, 0x1A1A0500,
    0x0050A4A4, 0xAAA59090, 0x14696914, 0x69691400, 0xA08585A0, 0xAA821414, 0x50A4A450, 0x6A5A0200,
    0xA9A58000, 0x5090A0A8, 0xA8A09050, 0x24242424, 0x00AA5500, 0x24924924, 0x24499224, 0x50A50A50,
    0x500AA550, 0xAAAA4444, 0x66660000, 0xA5A0A5A0, 0x50A050A0, 0x69286928, 0x44AAAA44, 0x66666600,
    0xAA444444, 0x54A854A8, 0x95809580, 0x96969600, 0xA85454A8, 0x80959580, 0xAA141414, 0x96960000,
    0xAAAA1414, 0xA05050A0, 0xA0A5A5A0, 0x96000000, 0x40804080, 0xA9A8A9A8, 0xAAAAAA44, 0x2A4A5254};
// The texel of the second and third subset whose index has 1 bit less
constexpr u8 anchor[64]{
    15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15,
    15, 2, 8, 2, 2, 8, 8, 15, 2, 8, 2, 2, 8, 8, 2, 2,
    15, 15, 6, 8, 2, 8, 15, 15, 2, 8, 2, 2, 2, 15, 15, 6,
    6, 2, 6, 8, 15, 15, 2, 2, 15, 15, 15, 15, 15, 2, 2, 15};
constexpr u8 anchor2[64]{
    3, 3, 15, 15, 8, 3, 15, 15, 8, 8, 6, 6, 6, 5, 3, 3,
    3, 3, 8, 15, 3, 3, 6, 10, 5, 8, 8, 6, 8, 5, 15, 15,
    8, 15, 3, 5, 6, 10, 8, 15, 15, 3, 15, 5, 15, 15, 15, 15,
    3, 15, 5, 5, 5, 8, 5, 10, 5, 10, 8, 13, 15, 12, 3, 3};
constexpr u8 anchor3[64]{
    15, 8, 8, 3, 15, 15, 3, 8, 15, 15, 15, 15, 15, 15, 15, 8,
    15, 8, 15, 3, 15, 8, 15, 8, 3, 15, 6, 10, 15, 15, 10, 8,
    15, 3, 15, 10, 10, 8, 9, 10, 6, 15, 8, 15, 3, 6, 6, 8,
    15, 3, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 3, 15, 15, 8};

void decode_bc7(const u8 *block, u32 *out)
{
    if (!block[0])
    {
        std::fill_n(out, 16, 0u); // a reserved mode
        return;
    }
    u64 halves[2];
    std::memcpy(halves, block, 16);
    const int mode = std::countr_zero(unsigned(block[0]));
    const auto &m = modes[mode];
    unsigned at = unsigned(mode) + 1;
    const auto take = [&](unsigned count) {
        if (!count)
            return 0u;
        u64 v = at >= 64 ? halves[1] >> (at - 64) : at ? halves[0] >> at | halves[1] << (64 - at) : halves[0];
        at += count;
        return unsigned(v & ((u64(1) << count) - 1));
    };
    const unsigned shape = take(m.shape), turn = take(m.turn), pick = take(m.pick), points = 2u * m.subsets;
    unsigned ends[4][6];
    for (int c = 0; c < 3; ++c)
        for (unsigned i = 0; i < points; ++i)
            ends[c][i] = take(m.color);
    for (unsigned i = 0; m.alpha && i < points; ++i)
        ends[3][i] = take(m.alpha);
    const unsigned channels = m.alpha ? 4 : 3, extra = m.each | m.shared;
    if (extra)
    {
        unsigned last[6];
        for (unsigned i = 0; i < (m.each ? points : m.subsets); ++i)
            last[i] = take(1);
        for (unsigned c = 0; c < channels; ++c)
            for (unsigned i = 0; i < points; ++i)
                ends[c][i] = ends[c][i] << 1 | last[m.each ? i : i / 2];
    }
    for (unsigned c = 0; c < channels; ++c)
        for (unsigned i = 0; i < points; ++i)
        {
            const unsigned bits = (c == 3 ? m.alpha : m.color) + extra, v = ends[c][i] << (8 - bits);
            ends[c][i] = v | v >> bits;
        }
    if (!m.alpha)
        std::fill_n(ends[3], 6, 255u);
    unsigned subset[16], picks[16], more[16];
    for (unsigned i = 0; i < 16; ++i)
        subset[i] = m.subsets == 1 ? 0 : m.subsets == 2 ? two[shape] >> i & 1 : three[shape] >> 2 * i & 3;
    const unsigned anchors[3]{0, unsigned(m.subsets == 3 ? anchor2[shape] : anchor[shape]), anchor3[shape]};
    for (unsigned i = 0; i < 16; ++i)
        picks[i] = take(m.first - (i == anchors[subset[i]]));
    for (unsigned i = 0; m.second && i < 16; ++i)
        more[i] = take(m.second - (i == 0));
    for (unsigned i = 0; i < 16; ++i)
    {
        unsigned texel[4];
        for (unsigned c = 0; c < 4; ++c)
        {
            const bool other = m.second && (c < 3) == bool(pick);
            const unsigned w = unsigned(weights_of(other ? m.second : m.first)[(other ? more : picks)[i]]);
            texel[c] = ((64 - w) * ends[c][2 * subset[i]] + w * ends[c][2 * subset[i] + 1] + 32) >> 6;
        }
        if (turn)
            std::swap(texel[3], texel[turn - 1]);
        out[i] = texel[0] | texel[1] << 8 | texel[2] << 16 | texel[3] << 24;
    }
}

struct End7
{
    int values[4], low;
};
End7 fit(const double *end) // bc7_blocks._fit, 1 endpoint
{
    End7 best{};
    double best_error = 0;
    for (int low = 0; low < 2; ++low)
    {
        End7 now{{}, low};
        Sum error;
        for (int c = 0; c < 4; ++c)
        {
            now.values[c] = int(higher_of(0, lower_of(127, rounded((end[c] - low) / 2))));
            error.add(std::pow(2 * now.values[c] + low - end[c], 2.0));
        }
        if (!low || error.value() < best_error)
            best_error = error.value(), best = now;
    }
    return best;
}

void encode_bc7(const u32 *texels, u8 *out) // bc7_blocks.encode_block
{
    int points[16][4];
    double mean[4], away[16][4], axis[4]{};
    for (int i = 0; i < 16; ++i)
        for (int c = 0; c < 4; ++c)
            points[i][c] = int(texels[i] >> 8 * c & 255);
    for (int c = 0; c < 4; ++c)
    {
        int total = 0;
        for (const auto &p : points)
            total += p[c];
        mean[c] = total / 16.0;
    }
    double longest = 0;
    for (int i = 0; i < 16; ++i)
    {
        Sum length;
        for (int c = 0; c < 4; ++c)
            away[i][c] = points[i][c] - mean[c], length.add(away[i][c] * away[i][c]);
        if (!i || length.value() > longest)
            longest = length.value(), std::copy_n(away[i], 4, axis);
    }
    for (int turn = 0; turn < 4; ++turn)
    {
        double total[4]{};
        for (const auto &v : away)
        {
            const double dot = v[0] * axis[0] + v[1] * axis[1] + v[2] * axis[2] + v[3] * axis[3];
            for (int c = 0; c < 4; ++c)
                total[c] += v[c] * dot;
        }
        Sum square;
        for (double x : total)
            square.add(x * x);
        const double length = std::pow(square.value(), 0.5);
        if (length < 1e-9)
            break;
        for (int c = 0; c < 4; ++c)
            axis[c] = total[c] / length;
    }
    Sum square;
    for (double x : axis)
        square.add(x * x);
    const double size = square.value() != 0 ? square.value() : 1.0;
    double first = 0, last = 0, ends[2][4];
    for (int i = 0; i < 16; ++i)
    {
        Sum along;
        for (int c = 0; c < 4; ++c)
            along.add(away[i][c] * axis[c]);
        const double t = along.value() / size;
        first = i ? lower_of(first, t) : t, last = i ? higher_of(last, t) : t;
    }
    for (int c = 0; c < 4; ++c)
        ends[0][c] = mean[c] + axis[c] * first, ends[1][c] = mean[c] + axis[c] * last;
    bool have = false;
    double best_error = 0;
    End7 best_low{}, best_high{};
    int best_picks[16]{};
    for (int turn = 0; turn < 3; ++turn)
    {
        const End7 low = fit(ends[0]), high = fit(ends[1]);
        int a[4], b[4], d[4], length = 0, picks[16];
        for (int c = 0; c < 4; ++c)
        {
            a[c] = 2 * low.values[c] + low.low, b[c] = 2 * high.values[c] + high.low;
            d[c] = b[c] - a[c], length += d[c] * d[c];
        }
        double error = 0;
        for (int i = 0; i < 16; ++i)
        {
            const auto &p = points[i];
            int dot = 0;
            for (int c = 0; c < 4; ++c)
                dot += (p[c] - a[c]) * d[c];
            const double t = length ? double(dot) / length : 0.0;
            const int near_step = t <= 0 ? 0 : t >= 1 ? 15 : int(rounded(t * 15));
            int least = -1;
            for (int k = std::max(0, near_step - 1); k < std::min(16, near_step + 2); ++k)
            {
                const int w = weights4[k];
                int e = 0;
                for (int c = 0; c < 4; ++c)
                {
                    const int away_by = (((64 - w) * a[c] + w * b[c] + 32) >> 6) - p[c];
                    e += away_by * away_by;
                }
                if (least < 0 || e < least)
                    least = e, picks[i] = k;
            }
            error += least;
        }
        if (have && error >= best_error)
            break;
        have = true, best_error = error, best_low = low, best_high = high;
        std::copy_n(picks, 16, best_picks);
        if (error == 0)
            break;
        double saa = 0, sab = 0, sbb = 0, ta[4]{}, tb[4]{};
        for (int i = 0; i < 16; ++i)
        {
            const double v = weights4[picks[i]] / 64.0, u = 1 - v;
            saa = saa + u * u, sab = sab + u * v, sbb = sbb + v * v;
            for (int c = 0; c < 4; ++c)
                ta[c] += u * points[i][c], tb[c] += v * points[i][c];
        }
        const double det = saa * sbb - sab * sab;
        if (std::fabs(det) < 1e-6)
            break;
        for (int c = 0; c < 4; ++c)
            ends[0][c] = (ta[c] * sbb - tb[c] * sab) / det, ends[1][c] = (tb[c] * saa - ta[c] * sab) / det;
    }
    if (best_picks[0] > 7) // the first index has no high bit
    {
        std::swap(best_low, best_high);
        for (int &p : best_picks)
            p = 15 - p;
    }
    u64 halves[2]{};
    unsigned at = 0;
    const auto put = [&](u64 value, unsigned count) {
        halves[at / 64] |= value << at % 64;
        if (at % 64 + count > 64)
            halves[1] |= value >> (64 - at % 64);
        at += count;
    };
    put(1 << 6, 7);
    for (int c = 0; c < 4; ++c)
        put(u64(best_low.values[c]), 7), put(u64(best_high.values[c]), 7);
    put(u64(best_low.low), 1), put(u64(best_high.low), 1);
    for (int i = 0; i < 16; ++i)
        put(u64(best_picks[i]), i ? 4 : 3);
    std::memcpy(out, halves, 16);
}

Reply decode_bc7(const std::vector<Bytes> &parts) // _bc7_pixels
{
    Reader in(view<double>(part_of(parts, 0)));
    const auto [width, height] = size_of(in);
    const auto &blocks = part_of(parts, 1);
    const std::size_t across = (width + 3) / 4, down = (height + 3) / 4;
    expect(blocks.size, across * down * 16);
    Bytes out(4 * width * height);
    auto *pixels = reinterpret_cast<u32 *>(out.data.get());
    rows(down, 8, [&](std::size_t from, std::size_t to) {
        u32 texels[16];
        for (auto by = from; by < to; ++by)
            for (std::size_t bx = 0; bx < across; ++bx)
            {
                const u8 *block = blocks.data.get() + 16 * (by * across + bx);
                if (!bx || std::memcmp(block, block - 16, 16))
                    decode_bc7(block, texels);
                for (std::size_t y = 0; y < 4 && by * 4 + y < height; ++y)
                    std::memcpy(pixels + (by * 4 + y) * width + bx * 4, texels + 4 * y,
                                4 * std::min<std::size_t>(4, width - bx * 4));
            }
    });
    Reply reply;
    reply.bytes(std::move(out));
    return reply;
}

Reply decode_bc(const std::vector<Bytes> &parts) // decode_frame of BC1, BC2 and BC3
{
    Reader in(view<double>(part_of(parts, 0)));
    const auto [width, height] = size_of(in);
    const auto kind = in.whole();
    if (kind < 1 || kind > 3)
        throw Error("Recolor request has no known block format");
    const auto format = kind == 1 ? bc::Format::BC1 : kind == 2 ? bc::Format::BC2 : bc::Format::BC3;
    const auto &blocks = part_of(parts, 1);
    expect(blocks.size, bc::encoded_size(format, u32(width), u32(height)));
    Bytes out(4 * width * height);
    rows((height + 3) / 4, 8, [&](std::size_t from, std::size_t to) {
        bc::decode_block_rows(blocks.data.get(), u32(width), u32(height), format, out.data.get(), u32(from), u32(to));
    });
    Reply reply;
    reply.bytes(std::move(out));
    return reply;
}

// ---------------------------------------------------------------- BC1 and the alpha half of BC3

unsigned to565(const double *c)
{
    const auto level = [](double v, double top) {
        return unsigned(higher_of(0, lower_of(top, rounded(v * top / 255))));
    };
    return level(c[0], 31) << 11 | level(c[1], 63) << 5 | level(c[2], 31);
}

void encode_color(const u32 *values, u8 *out)
{
    int texels[16][3];
    double mean[3], d[16][3], axis[3]{};
    for (int i = 0; i < 16; ++i)
        for (int k = 0; k < 3; ++k)
            texels[i][k] = int(values[i] >> 8 * k & 255);
    for (int k = 0; k < 3; ++k)
    {
        int total = 0;
        for (const auto &t : texels)
            total += t[k];
        mean[k] = total / 16.0;
    }
    double longest = 0;
    for (int i = 0; i < 16; ++i)
    {
        for (int k = 0; k < 3; ++k)
            d[i][k] = texels[i][k] - mean[k];
        const double length = d[i][0] * d[i][0] + d[i][1] * d[i][1] + d[i][2] * d[i][2];
        if (!i || length > longest)
            longest = length, std::copy_n(d[i], 3, axis);
    }
    if (axis[0] == 0 && axis[1] == 0 && axis[2] == 0)
        axis[0] = axis[1] = axis[2] = 1.0;
    for (int turn = 0; turn < 3; ++turn)
    {
        double x = 0, y = 0, z = 0;
        for (const auto &v : d)
        {
            const double dot = v[0] * axis[0] + v[1] * axis[1] + v[2] * axis[2];
            x += v[0] * dot, y += v[1] * dot, z += v[2] * dot;
        }
        const double length = std::sqrt(x * x + y * y + z * z);
        if (length < 1e-9)
            break;
        axis[0] = x / length, axis[1] = y / length, axis[2] = z / length;
    }
    double most = 0, least = 0;
    for (int i = 0; i < 16; ++i)
    {
        const double dot = d[i][0] * axis[0] + d[i][1] * axis[1] + d[i][2] * axis[2];
        most = i ? higher_of(most, dot) : dot, least = i ? lower_of(least, dot) : dot;
    }
    const double length = std::pow(axis[0], 2.0) + std::pow(axis[1], 2.0) + std::pow(axis[2], 2.0);
    double ends[2][3];
    for (int k = 0; k < 3; ++k)
        ends[0][k] = mean[k] + axis[k] * most / length, ends[1][k] = mean[k] + axis[k] * least / length;
    bool have = false;
    int best_error = 0, best_picks[16]{};
    unsigned best_a = 0, best_b = 0;
    for (int turn = 0; turn < 3; ++turn)
    {
        unsigned a = to565(ends[0]), b = to565(ends[1]);
        if (a < b)
            std::swap(a, b);
        int palette[4][3];
        const auto from565 = [](unsigned v, int *c) {
            const int r = int(v >> 11), g = int(v >> 5 & 63), blue = int(v & 31);
            c[0] = r << 3 | r >> 2, c[1] = g << 2 | g >> 4, c[2] = blue << 3 | blue >> 2;
        };
        from565(a, palette[0]), from565(b, palette[1]);
        for (int k = 0; k < 3; ++k)
            palette[2][k] = (2 * palette[0][k] + palette[1][k]) / 3, palette[3][k] = (palette[0][k] + 2 * palette[1][k]) / 3;
        const int colors = a == b ? 2 : 4;
        int error = 0, picks[16];
        for (int i = 0; i < 16; ++i)
        {
            int low = -1;
            for (int index = 0; index < colors; ++index)
            {
                const int r = texels[i][0] - palette[index][0], g = texels[i][1] - palette[index][1],
                          blue = texels[i][2] - palette[index][2], e = r * r + g * g + blue * blue;
                if (low < 0 || e < low)
                    low = e, picks[i] = index;
            }
            error += low;
        }
        if (have && error >= best_error)
            break;
        have = true, best_error = error, best_a = a, best_b = b;
        std::copy_n(picks, 16, best_picks);
        if (a == b)
            break;
        double saa = 0, sab = 0, sbb = 0, ta[3]{}, tb[3]{};
        constexpr double shares[]{1.0, 0.0, 2.0 / 3, 1.0 / 3};
        for (int i = 0; i < 16; ++i)
        {
            const double w = shares[picks[i]], v = 1 - w;
            saa += w * w, sab += w * v, sbb += v * v;
            for (int k = 0; k < 3; ++k)
                ta[k] += w * texels[i][k], tb[k] += v * texels[i][k];
        }
        const double det = saa * sbb - sab * sab;
        if (std::fabs(det) < 1e-6)
            break;
        for (int k = 0; k < 3; ++k)
            ends[0][k] = (ta[k] * sbb - tb[k] * sab) / det, ends[1][k] = (tb[k] * saa - ta[k] * sab) / det;
    }
    u32 bits = 0;
    for (int i = 0; i < 16; ++i)
        bits |= u32(best_picks[i]) << 2 * i;
    const u16 pair[]{u16(best_a), u16(best_b)};
    std::memcpy(out, pair, 4), std::memcpy(out + 4, &bits, 4);
}

void encode_alpha(const u32 *texels, u8 *out)
{
    int high = 0, low = 255;
    for (int i = 0; i < 16; ++i)
        high = std::max(high, int(texels[i] >> 24)), low = std::min(low, int(texels[i] >> 24));
    std::fill_n(out, 8, u8(0));
    out[0] = u8(high), out[1] = u8(low);
    if (high == low)
        return;
    int palette[8]{high, low};
    for (int k = 1; k < 7; ++k)
        palette[k + 1] = ((7 - k) * high + k * low) / 7;
    u64 bits = 0;
    for (int i = 0; i < 16; ++i)
    {
        int pick = 0, least = 256;
        for (int k = 0; k < 8; ++k)
            if (const int away = std::abs(palette[k] - int(texels[i] >> 24)); away < least)
                least = away, pick = k;
        bits |= u64(pick) << 3 * i;
    }
    std::memcpy(out + 2, &bits, 6);
}

Reply write(const std::vector<Bytes> &parts) // write_texture
{
    Reader in(view<double>(part_of(parts, 0)));
    auto [width, height] = size_of(in);
    const auto kind = in.whole(), keep_width = in.whole(); // 1, 3 or 7; the width of the thumbnail of a VTF, 0 for none
    if (kind != 1 && kind != 3 && kind != 7)
        throw Error("Recolor request has no known block format");
    std::vector<std::size_t> offsets(in.count());
    for (auto &at : offsets)
        at = std::size_t(in.whole());
    const auto before = view<u32>(part_of(parts, 1)), after = view<u32>(part_of(parts, 2));
    const auto &source = part_of(parts, 3);
    expect(before.size(), width * height), expect(after.size(), width * height);
    const std::size_t stride = kind == 1 ? 8 : 16;
    Bytes data(source.size);
    std::memcpy(data.data.get(), source.data.get(), source.size);
    Bytes changed(width * height);
    std::atomic<u64> count{0};
    rows(height, 32, [&](std::size_t from, std::size_t to) {
        u64 own = 0;
        for (auto i = from * width; i < to * width; ++i)
        {
            const u32 other = before[i] ^ after[i];
            changed[i] = u8((other & 0xFFFFFF ? 1 : 0) | (other >> 24 ? 2 : 0));
            own += changed[i] != 0;
        }
        count += own;
    });
    Block<u32> level;
    const u32 *pixels = after.data();
    Reply reply;
    Bytes thumbnail;
    double thumbnail_size[2]{};
    for (std::size_t mip = 0; mip < offsets.size(); ++mip)
    {
        const std::size_t across = (width + 3) / 4, down = (height + 3) / 4;
        if (offsets[mip] > data.size || across * down * stride > data.size - offsets[mip])
            throw Error("Recolor request has a mip outside its file");
        rows(down, 4, [&](std::size_t from, std::size_t to) {
            for (auto by = from; by < to; ++by)
                for (std::size_t bx = 0; bx < across; ++bx)
                {
                    u32 values[16];
                    u8 any = 0;
                    for (std::size_t y = 0; y < 4; ++y)
                        for (std::size_t x = 0; x < 4; ++x)
                        {
                            const auto s =
                                std::min(by * 4 + y, height - 1) * width + std::min(bx * 4 + x, width - 1);
                            values[4 * y + x] = pixels[s], any |= changed[s];
                        }
                    if (!any)
                        continue;
                    u8 *here = data.data.get() + offsets[mip] + (by * across + bx) * stride;
                    if (kind == 7)
                    {
                        encode_bc7(values, here);
                        continue;
                    }
                    if (kind == 3)
                    {
                        if (any & 2)
                            encode_alpha(values, here);
                        here += 8;
                    }
                    encode_color(values, here);
                }
        });
        if (keep_width && !thumbnail.size && width <= std::size_t(keep_width))
        {
            thumbnail = Bytes(4 * width * height);
            std::memcpy(thumbnail.data.get(), pixels, thumbnail.size);
            thumbnail_size[0] = double(width), thumbnail_size[1] = double(height);
        }
        if (mip + 1 == offsets.size())
            break;
        const std::size_t w = std::max<std::size_t>(1, width / 2), h = std::max<std::size_t>(1, height / 2);
        Block<u32> next(w * h);
        Bytes moved(w * h);
        const std::size_t dx = width > 1, dy = height > 1 ? width : 0;
        rows(h, 32, [&](std::size_t from, std::size_t to) {
            for (auto y = from; y < to; ++y)
            {
                for (std::size_t x = 0; x < w; ++x) // _halve
                {
                    const auto at = (height > 1 ? y * 2 * width : 0) + (width > 1 ? x * 2 : 0);
                    const u32 four[]{pixels[at], pixels[at + dx], pixels[at + dy], pixels[at + dx + dy]};
                    u32 value = four[0];
                    if (four[0] != four[1] || four[1] != four[2] || four[2] != four[3])
                    {
                        double sum[3]{};
                        u32 alpha = 0;
                        for (const u32 v : four)
                        {
                            for (int k = 0; k < 3; ++k)
                                sum[k] += tables.linear[v >> 8 * k & 255];
                            alpha += v >> 24;
                        }
                        value = (alpha + 2) / 4 << 24;
                        for (int k = 0; k < 3; ++k)
                            value |= u32(tables.back[std::size_t(sum[k] / 4 * 65535)]) << 8 * k;
                    }
                    next[y * w + x] = value;
                }
                // A texel is changed when 1 of its texels was; the last row and column also take what is left over.
                u8 *line = &moved[y * w];
                std::fill_n(line, w, u8(0));
                for (auto r = y * 2; r < (y + 1 == h ? height : y * 2 + 2); ++r)
                    for (std::size_t x = 0; x < width; ++x)
                        line[std::min(x / 2, w - 1)] |= changed[r * width + x];
            }
        });
        level = std::move(next), changed = std::move(moved);
        pixels = level.data.get(), width = w, height = h;
    }
    double head[6]{double(count.load()), thumbnail_size[0], thumbnail_size[1]};
    for (int k = 0; keep_width && k < 3; ++k)
    {
        Sum total;
        for (std::size_t i = 0; i < width * height; ++i)
            total.add(tables.linear[pixels[i] >> 8 * k & 255]);
        head[3 + k] = total.value() / double(width * height);
    }
    reply.add(std::span<const double>(head));
    reply.bytes(std::move(data));
    reply.bytes(std::move(thumbnail));
    return reply;
}

// ---------------------------------------------------------------- blur and pieces

Reply blur(const std::vector<Bytes> &parts) // blurred
{
    Reader in(view<double>(part_of(parts, 0)));
    const auto [width, height] = size_of(in);
    const auto radius = i64(in.count() ? in.whole() : 0);
    if (radius < 1 || radius > INT32_MAX)
        throw Error("Recolor request has a wrong radius");
    const auto pixels = view<u32>(part_of(parts, 1));
    expect(pixels.size(), width * height);
    const i64 w = i64(width), h = i64(height);
    Bytes out(4 * width * height);
    auto *result = reinterpret_cast<u32 *>(out.data.get());
    Block<u32> sums(width * height); // of a row under the box; the number of texels in it depends on the column only
    std::vector<double> held(width);
    i64 count = std::min(radius, w);
    for (i64 i = 0; i < w; ++i)
        count += i64(i + radius < w) - i64(i - radius > 0), held[std::size_t(i)] = double(count);
    for (int shift = 0; shift < 24; shift += 8)
    {
        rows(height, 16, [&](std::size_t from, std::size_t to) {
            for (auto y = from; y < to; ++y)
            {
                const u32 *line = &pixels[y * width];
                u32 *own = &sums[y * width], total = 0;
                for (i64 i = 0; i < std::min(radius, w); ++i)
                    total += line[i] >> shift & 255;
                for (i64 i = 0; i < w; ++i)
                {
                    if (i + radius < w)
                        total += line[i + radius] >> shift & 255;
                    if (i - radius > 0)
                        total -= line[i - radius - 1] >> shift & 255;
                    own[i] = total;
                }
            }
        });
        constexpr std::size_t strip = 64; // columns; each goes down the picture by itself, as its sum carries on
        parallel_for_budgeted((width + strip - 1) / strip, {}, UINT64_MAX, [&](std::size_t s) {
            const auto left = s * strip, wide = std::min(strip, width - left);
            double total[strip];
            const auto start = std::min(radius, h);
            for (std::size_t x = 0; x < wide; ++x)
            {
                Sum sum;
                for (i64 y = 0; y < start; ++y)
                    sum.add(sums[std::size_t(y) * width + left + x] / held[left + x]);
                total[x] = sum.value();
            }
            i64 deep = start;
            for (i64 y = 0; y < h; ++y)
            {
                if (y + radius < h)
                {
                    const u32 *line = &sums[std::size_t(y + radius) * width + left];
                    for (std::size_t x = 0; x < wide; ++x)
                        total[x] += line[x] / held[left + x];
                    ++deep;
                }
                if (y - radius > 0)
                {
                    const u32 *line = &sums[std::size_t(y - radius - 1) * width + left];
                    for (std::size_t x = 0; x < wide; ++x)
                        total[x] -= line[x] / held[left + x];
                    --deep;
                }
                u32 *line = result + std::size_t(y) * width + left;
                for (std::size_t x = 0; x < wide; ++x)
                    line[x] = (shift ? line[x] : 0) | u32(int(total[x] / double(deep))) << shift;
            }
        });
    }
    Reply reply;
    reply.bytes(std::move(out));
    return reply;
}

Reply pieces(const std::vector<Bytes> &parts)
{
    Reader in(view<double>(part_of(parts, 0)));
    const auto [width, height] = size_of(in);
    const auto uvs = view<double>(part_of(parts, 1)); // 3 corners of u and v per triangle
    if (uvs.size() % 6)
        throw Error("Recolor request has incomplete triangles");
    for (const double v : uvs)
        if (!(std::fabs(v) * double(std::max(width, height)) < 1e9))
            throw Error("Recolor request has UVs that are no places in a texture");
    const std::size_t triangles = uvs.size() / 6;
    const double w = double(width), h = double(height);
    std::unordered_map<u64, u32> points;
    points.reserve(triangles);
    std::vector<u32> parent, corner(triangles);
    const auto find = [&](u32 p) {
        while (parent[p] != p)
            p = parent[p] = parent[parent[p]];
        return p;
    };
    for (std::size_t t = 0; t < triangles; ++t)
    {
        u32 at[3];
        for (int k = 0; k < 3; ++k)
        {
            const auto x = std::int32_t(i64(rounded(uvs[6 * t + 2 * k] * w * 4))),
                       y = std::int32_t(i64(rounded(uvs[6 * t + 2 * k + 1] * h * 4)));
            const auto [found, fresh] = points.try_emplace(u64(u32(x)) << 32 | u32(y), u32(parent.size()));
            if (fresh)
                parent.push_back(found->second);
            at[k] = found->second;
        }
        parent[find(at[1])] = find(at[0]);
        parent[find(at[2])] = find(at[0]);
        corner[t] = at[0];
    }
    std::vector<u32> numbers(parent.size());
    u32 used = 0;
    Bytes out(2 * width * height);
    auto *label = reinterpret_cast<u16 *>(out.data.get());
    const auto inside = [](i64 v, i64 size) { return std::size_t(v >= 0 && v < size ? v : (v % size + size) % size); };
    struct Shape // a triangle and the rows it covers, which can go over the edge of the texture
    {
        double p[3][2]; // _covered
        i64 top, bottom;
        u16 number;
    };
    std::vector<Shape> shapes(triangles);
    // A later triangle writes over an earlier one: every band of rows takes its triangles in their order.
    const std::size_t band = 32, bands = (height + band - 1) / band;
    std::vector<std::vector<u32>> shapes_of(bands);
    for (std::size_t t = 0; t < triangles; ++t)
    {
        u32 &number = numbers[find(corner[t])];
        if (!number)
            number = ++used;
        if (number > UINT16_MAX)
            throw Error("More UV pieces than a label can number");
        auto &[p, top, bottom, own] = shapes[t];
        own = u16(number);
        for (int k = 0; k < 3; ++k)
            p[k][0] = uvs[6 * t + 2 * k] * w - 0.5, p[k][1] = uvs[6 * t + 2 * k + 1] * h - 0.5;
        // The rows of the corners are rounded and can be 1 outside the rows between them.
        top = i64(std::floor(lower_of(lower_of(p[0][1], p[1][1]), p[2][1])));
        bottom = i64(std::ceil(higher_of(higher_of(p[0][1], p[1][1]), p[2][1])));
        const auto count = std::size_t(std::min(bottom - top + 1, i64(height)));
        const auto first = inside(top, i64(height));
        std::size_t last = SIZE_MAX;
        for (std::size_t n = 0; n < count;)
        {
            const auto row = (first + n) % height;
            if (const auto at = row / band; at != last && (shapes_of[at].empty() || shapes_of[at].back() != t))
                shapes_of[at].push_back(u32(t)), last = at;
            n += std::min(band - row % band, height - row);
        }
    }
    rows(height, band, [&](std::size_t begin, std::size_t end) {
        std::fill(label + begin * width, label + end * width, u16(0));
        for (const u32 t : shapes_of[begin / band])
        {
            const auto &[p, highest, lowest, number] = shapes[t];
            for (const auto &c : p)
                if (const auto row = inside(i64(rounded(c[1])), i64(height)); row >= begin && row < end)
                    label[row * width + inside(i64(rounded(c[0])), i64(width))] = number;
            const double area =
                (p[1][0] - p[0][0]) * (p[2][1] - p[0][1]) - (p[1][1] - p[0][1]) * (p[2][0] - p[0][0]);
            if (std::fabs(area) < 1e-9)
                continue;
            const auto top = i64(std::ceil(lower_of(lower_of(p[0][1], p[1][1]), p[2][1]))),
                       bottom = i64(std::floor(higher_of(higher_of(p[0][1], p[1][1]), p[2][1])));
            for (auto y = top; y <= bottom; ++y)
            {
                const auto row = inside(y, i64(height));
                if (row < begin || row >= end)
                { // on to the next row of this band
                    y += i64((begin + height - row) % height) - 1;
                    continue;
                }
                bool any = false;
                double from = 0, to = 0;
                for (int k = 0; k < 3; ++k)
                {
                    const auto &a = p[k], &b = p[(k + 1) % 3];
                    if (a[1] == b[1] || double(y) < lower_of(a[1], b[1]) || double(y) > higher_of(a[1], b[1]))
                        continue;
                    const double hit = a[0] + (b[0] - a[0]) * (double(y) - a[1]) / (b[1] - a[1]);
                    from = any ? lower_of(from, hit) : hit, to = any ? higher_of(to, hit) : hit, any = true;
                }
                if (!any)
                    continue;
                const auto left = i64(std::ceil(from)), right = i64(std::floor(to));
                u16 *line = label + row * width;
                if (left >= 0 && right < i64(width))
                {
                    if (left <= right)
                        std::fill(line + left, line + right + 1, number);
                }
                else
                    for (auto x = left; x <= right; ++x)
                        line[inside(x, i64(width))] = number;
            }
        }
    });
    std::vector<u32> edge, following;
    // Only a texel beside a free one can give its number away; the others would only be looked at.
    std::vector<std::vector<u32>> edges(bands);
    rows(height, band, [&](std::size_t begin, std::size_t end) {
        auto &own = edges[begin / band];
        for (std::size_t y = begin, i = begin * width; y < end; ++y)
            for (std::size_t x = 0; x < width; ++x, ++i)
                if (label[i] && ((x && !label[i - 1]) || (x + 1 < width && !label[i + 1]) || (y && !label[i - width]) ||
                                 (y + 1 < height && !label[i + width])))
                    own.push_back(u32(i));
    });
    for (const auto &own : edges)
        edge.insert(edge.end(), own.begin(), own.end());
    while (!edge.empty())
    {
        following.clear();
        for (const u32 i : edge)
        {
            const std::size_t x = i % width, y = i / width;
            const u16 v = label[i];
            const auto give = [&](std::size_t j) {
                if (!label[j])
                    label[j] = v, following.push_back(u32(j));
            };
            if (x)
                give(i - 1);
            if (x + 1 < width)
                give(i + 1);
            if (y)
                give(i - width);
            if (y + 1 < height)
                give(i + width);
        }
        edge.swap(following);
    }
    Reply reply;
    reply.bytes(std::move(out));
    return reply;
}

// ---------------------------------------------------------------- the parts of every texel

struct Area // a rule of area_mask
{
    bool all = false;
    std::vector<std::array<i64, 2>> at;
    std::vector<std::array<i64, 4>> boxes;
    std::vector<std::vector<std::array<double, 2>>> shapes;
    std::unique_ptr<Area> without;
};
Area area_of(Reader &in)
{
    Area area;
    area.all = in.flag();
    area.at.resize(in.count());
    for (auto &p : area.at)
        p[0] = in.whole(), p[1] = in.whole();
    area.boxes.resize(in.count());
    for (auto &b : area.boxes)
        for (auto &v : b)
            v = in.whole();
    area.shapes.resize(in.count());
    for (auto &shape : area.shapes)
    {
        shape.resize(in.count());
        for (auto &p : shape)
            p[0] = double(in.whole()), p[1] = double(in.whole());
        if (shape.empty())
            throw Error("Recolor request has a shape without corners");
    }
    if (in.flag())
        area.without = std::make_unique<Area>(area_of(in));
    return area;
}

Bytes area_mask(const Area &area, std::span<const u16> label, Size size)
{
    const auto width = size.width, height = size.height;
    const i64 texels = i64(size.texels());
    Bytes mask(size.texels());
    std::vector<bool> wanted(65536);
    bool any = false;
    for (const auto &[x, y] : area.at)
    {
        auto at = y * i64(width) + x;
        at = at < 0 ? at + texels : at;
        if (at < 0 || at >= texels)
            throw Error("A point of an area is outside the texture");
        if (const auto v = label[std::size_t(at)])
            wanted[v] = any = true;
    }
    rows(height, 32, [&](std::size_t from, std::size_t to) {
        std::fill(&mask[from * width], &mask[0] + to * width, u8(area.all));
        for (auto i = from * width; any && i < to * width; ++i)
            if (wanted[label[i]])
                mask[i] = 1;
        for (const auto &[x, y, w, h] : area.boxes)
            for (auto row = std::max(i64(from), y); row < std::min(i64(to), y + h); ++row)
            {
                const auto left = std::max<i64>(0, x), right = std::min(i64(width), x + w);
                if (left < right)
                    std::fill_n(&mask[std::size_t(row) * width + std::size_t(left)], right - left, u8(1));
            }
        for (const auto &shape : area.shapes)
        {
            double low[2]{shape[0][0], shape[0][1]}, high[2]{shape[0][0], shape[0][1]};
            for (const auto &p : shape)
                for (int k = 0; k < 2; ++k)
                    low[k] = std::min(low[k], p[k]), high[k] = std::max(high[k], p[k]);
            for (auto row = std::max(i64(from), i64(low[1])); row < std::min(i64(to), i64(high[1]) + 1); ++row)
                for (auto column = std::max<i64>(0, i64(low[0])); column < std::min(i64(width), i64(high[0]) + 1); ++column)
                {
                    bool inside = false; // _inside
                    const double x = double(column) + 0.5, y = double(row) + 0.5;
                    for (std::size_t k = 0; k < shape.size(); ++k)
                    {
                        const auto &[x0, y0] = shape[k];
                        const auto &[x1, y1] = shape[(k + 1) % shape.size()];
                        if ((y0 > y) != (y1 > y) && x < (x1 - x0) * (y - y0) / (y1 - y0) + x0)
                            inside = !inside;
                    }
                    if (inside)
                        mask[std::size_t(row) * width + std::size_t(column)] = 1;
                }
        }
    });
    if (area.without)
    {
        const auto without = area_mask(*area.without, label, size);
        for (std::size_t i = 0; i < size.texels(); ++i)
            mask[i] &= u8(!without[i]);
    }
    return mask;
}

struct Range
{
    bool on = false;
    double low = 0, high = 0, soft = 1;
    double band(double value) const // _band
    {
        return higher_of(0.0, lower_of(1.0, (value - low) / soft + 0.5)) *
               higher_of(0.0, lower_of(1.0, (high - value) / soft + 0.5));
    }
};
Range range_of(Reader &in)
{
    Range r;
    r.on = in.flag();
    if (r.on)
    {
        r.low = in.number(), r.high = in.number(), r.soft = in.number();
        if (r.soft == 0)
            throw Error("A range of a color key has no width of its edge");
    }
    return r;
}
struct Key // key_weight
{
    bool on = false, except = false;
    Range light, chroma, saturation, hue;
    double weight(const Lab &lab) const
    {
        if (!on)
            return 1.0;
        double w = 1.0;
        const double strength = hypot2(lab.a, lab.b);
        if (light.on)
            w *= light.band(lab.l);
        if (chroma.on)
            w *= chroma.band(strength);
        if (saturation.on)
            w *= saturation.band(strength / higher_of(1.0, lab.l));
        if (hue.on)
        {
            const double middle = (hue.low + hue.high) / 2;
            double away = std::fmod(std::atan2(lab.b, lab.a) * (180.0 / 3.14159265358979323846) - middle + 180, 360.0);
            if (away != 0 && away < 0)
                away += 360.0;
            w *= Range{true, hue.low - middle, hue.high - middle, hue.soft}.band(away - 180);
        }
        return except ? 1 - w : w;
    }
};
Key key_of(Reader &in)
{
    Key key;
    key.on = in.flag();
    if (key.on)
    {
        key.except = in.flag();
        key.light = range_of(in), key.chroma = range_of(in), key.saturation = range_of(in), key.hue = range_of(in);
    }
    return key;
}
struct Part
{
    Area area;
    Key key;
    Range gloss;
    Key shine;
};

struct Color // what the share of a texel depends on
{
    u64 colors; // the reflection and the color
    u64 place;  // the number of its parts and the gloss
    bool operator==(const Color &) const = default;
};
struct ColorHash
{
    std::size_t operator()(const Color &c) const
    {
        u64 v = (c.colors ^ c.place * 0x9E3779B97F4A7C15ull) * 0xD6E8FEB86659FD93ull;
        return std::size_t(v ^ v >> 32);
    }
};
// Color -> number, in the order they come.
class Numbers
{
    std::vector<u32> slots_ = std::vector<u32>(1024);

  public:
    std::vector<Color> colors;
    u32 of(const Color &color)
    {
        const auto mask = slots_.size() - 1;
        auto at = ColorHash{}(color) & mask;
        for (; slots_[at]; at = (at + 1) & mask)
            if (colors[slots_[at] - 1] == color)
                return slots_[at] - 1;
        colors.push_back(color);
        slots_[at] = u32(colors.size());
        if (colors.size() * 2 > slots_.size())
        {
            std::vector<u32> wide(slots_.size() * 2);
            for (std::size_t i = 0; i < colors.size(); ++i)
            {
                auto to = ColorHash{}(colors[i]) & (wide.size() - 1);
                while (wide[to])
                    to = (to + 1) & (wide.size() - 1);
                wide[to] = u32(i + 1);
            }
            slots_.swap(wide);
        }
        return u32(colors.size() - 1);
    }
};

struct Mixed // parts and their shares, 1 after the other
{
    std::vector<u32> ends, bits; // where each mix ends
    std::vector<double> weights;
};

// Numbers for a picture in the smallest type that holds them (_numbered).
void add_numbers(Reply &reply, const Block<u32> &numbers, std::size_t top)
{
    const std::size_t wide = top < 256 ? 1 : top < 65536 ? 2 : 4;
    Bytes out(numbers.size * wide);
    rows(numbers.size, 1 << 18, [&](std::size_t from, std::size_t to) {
        for (auto i = from; i < to; ++i)
            std::memcpy(&out[i * wide], &numbers[i], wide);
    });
    reply.bytes(std::move(out));
}

Reply shares(const std::vector<Bytes> &parts) // _areas and the mix of every texel in recolor_material
{
    Reader in(view<double>(part_of(parts, 0)));
    const Size size = size_of(in);
    const auto width = size.width, height = size.height;
    const auto label = view<u16>(part_of(parts, 1));
    const auto smooth = view<u32>(part_of(parts, 2)), dull = view<u32>(part_of(parts, 3)),
               soft = view<u32>(part_of(parts, 4));
    expect(label.size(), size.texels()), expect(smooth.size(), size.texels());
    const auto other = [&](std::span<const u32> pixels) {
        const auto w = in.whole(), h = in.whole();
        if (w < 0 || h < 0 || u64(w) * u64(h) != pixels.size())
            throw Error("Recolor request has pixels of another size than its texture");
        return Size{std::size_t(w), std::size_t(h)};
    };
    const Size dull_size = other(dull), soft_size = other(soft);
    std::vector<Part> rules(in.count());
    for (auto &rule : rules)
    {
        rule.area = area_of(in), rule.key = key_of(in), rule.gloss = range_of(in), rule.shine = key_of(in);
        if ((rule.gloss.on && dull.empty()) || (rule.shine.on && soft.empty()))
            throw Error("Recolor request has a rule for a texture that it has not");
    }
    // Which parts may touch a texel: a number for every set of parts.
    Block<u32> number(size.texels());
    std::fill_n(number.data.get(), number.size, 0u);
    std::vector<std::vector<bool>> sets{std::vector<bool>(rules.size())};
    std::unordered_map<std::vector<bool>, u32> known{{sets[0], 0}};
    const std::size_t strip = 32, strips = (height + strip - 1) / strip;
    for (std::size_t bit = 0; bit < rules.size(); ++bit)
    {
        const auto mask = area_mask(rules[bit].area, label, size);
        std::vector<std::vector<std::size_t>> first(strips);
        rows(height, strip, [&](std::size_t from, std::size_t to) {
            auto &own = first[from / strip];
            own.assign(sets.size(), SIZE_MAX);
            for (auto i = from * width; i < to * width; ++i)
                if (mask[i] && own[number[i]] == SIZE_MAX)
                    own[number[i]] = i;
        });
        std::vector<std::pair<std::size_t, u32>> order;
        for (u32 old = 0; old < sets.size(); ++old)
        {
            std::size_t at = SIZE_MAX;
            for (const auto &own : first)
                at = std::min(at, own[old]);
            if (at != SIZE_MAX)
                order.emplace_back(at, old);
        }
        std::sort(order.begin(), order.end());
        std::vector<u32> next(sets.size());
        for (const auto &[at, old] : order)
        {
            auto with = sets[old];
            with[bit] = true;
            const auto [found, fresh] = known.try_emplace(with, u32(sets.size()));
            if (fresh)
                sets.push_back(std::move(with));
            next[old] = found->second;
        }
        rows(height, strip, [&](std::size_t from, std::size_t to) {
            for (auto i = from * width; i < to * width; ++i)
                if (mask[i])
                    number[i] = next[number[i]];
        });
    }
    // The colors of every strip, then 1 list for all in the order of the texels.
    std::vector<Numbers> found(strips);
    rows(height, strip, [&](std::size_t from, std::size_t to) {
        auto &own = found[from / strip];
        Color last{~u64(0), ~u64(0)};
        u32 same = 0;
        for (auto y = from; y < to; ++y)
            for (std::size_t x = 0; x < width; ++x)
            {
                const auto i = y * width + x;
                const u32 area = number[i];
                if (!area)
                    continue;
                const u32 shine = dull.empty() ? 0
                                               : dull[y * dull_size.height / height * dull_size.width +
                                                      x * dull_size.width / width] >> 2 & 63;
                const u32 reflection = soft.empty() ? 0
                                                    : soft[y * soft_size.height / height * soft_size.width +
                                                           x * soft_size.width / width] & 0xFFFFFF;
                const Color color{u64(reflection) << 24 | (smooth[i] & 0xFFFFFF), u64(area) << 6 | shine};
                if (color != last)
                    same = own.of(color) + 1, last = color;
                number[i] = same;
            }
    });
    Numbers colors;
    std::vector<std::vector<u32>> finals(strips);
    for (std::size_t s = 0; s < strips; ++s)
    {
        finals[s].reserve(found[s].colors.size());
        for (const auto &color : found[s].colors)
            finals[s].push_back(colors.of(color));
        found[s] = {};
    }
    // The mix of every color once, however many strips have it; a slice numbers its own mixes first.
    constexpr std::size_t slice = 1 << 12;
    struct Slice
    {
        Mixed mixes;                                       // those that are new in the slice, in their order
        std::vector<std::string> names;                    // what tells them apart
        std::unordered_map<std::string, u32> same;
    };
    std::vector<Slice> slices((colors.colors.size() + slice - 1) / slice);
    std::vector<u32> mix_of(colors.colors.size()); // color -> mix, of its slice until they are joined
    rows(colors.colors.size(), slice, [&](std::size_t from, std::size_t to) {
        auto &own = slices[from / slice];
        std::string text;
        std::vector<u32> bits;
        std::vector<double> weights;
        for (auto i = from; i < to; ++i) // weight_of
        {
            const auto &color = colors.colors[i];
            const Lab lab = to_lab(u32(color.colors & 0xFFFFFF));
            const auto &set = sets[std::size_t(color.place >> 6)];
            double left = 1.0;
            bits.clear(), weights.clear();
            for (auto bit = rules.size(); bit-- > 0;)
                if (set[bit] && left > 0)
                {
                    const auto &rule = rules[bit];
                    double w = left * rule.key.weight(lab);
                    if (w != 0 && rule.gloss.on)
                        w *= rule.gloss.band(double(color.place & 63) / 63);
                    if (w != 0 && rule.shine.on)
                        w *= rule.shine.weight(to_lab(u32(color.colors >> 24)));
                    if (w > 0.004)
                        bits.push_back(u32(bit)), weights.push_back(w), left -= w;
                }
            text.assign(reinterpret_cast<const char *>(bits.data()), bits.size() * sizeof(u32));
            text.append(reinterpret_cast<const char *>(weights.data()), weights.size() * sizeof(double));
            const auto [at, fresh] = own.same.try_emplace(text, u32(own.names.size()));
            if (fresh)
            {
                own.names.push_back(text);
                own.mixes.bits.insert(own.mixes.bits.end(), bits.begin(), bits.end());
                own.mixes.weights.insert(own.mixes.weights.end(), weights.begin(), weights.end());
                own.mixes.ends.push_back(u32(own.mixes.bits.size()));
            }
            mix_of[i] = at->second;
        }
    });
    Mixed mixes;
    mixes.ends.push_back(0); // mix 0 is no part at all
    std::unordered_map<std::string, u32> same{{std::string(), 0}};
    std::vector<std::vector<u32>> joined(slices.size());
    for (std::size_t s = 0; s < slices.size(); ++s)
    {
        auto &own = slices[s];
        u32 begin = 0;
        for (std::size_t i = 0; i < own.names.size(); ++i)
        {
            const u32 end = own.mixes.ends[i];
            const auto [at, fresh] = same.try_emplace(std::move(own.names[i]), u32(mixes.ends.size()));
            if (fresh)
            {
                mixes.bits.insert(mixes.bits.end(), own.mixes.bits.begin() + begin, own.mixes.bits.begin() + end);
                mixes.weights.insert(mixes.weights.end(), own.mixes.weights.begin() + begin,
                                     own.mixes.weights.begin() + end);
                mixes.ends.push_back(u32(mixes.bits.size()));
            }
            joined[s].push_back(at->second);
            begin = end;
        }
    }
    rows(height, strip, [&](std::size_t from, std::size_t to) {
        const auto &own = finals[from / strip];
        for (auto i = from * width; i < to * width; ++i)
            if (number[i])
            {
                const u32 color = own[number[i] - 1];
                number[i] = joined[color / slice][mix_of[color]];
            }
    });
    Reply reply;
    add_numbers(reply, number, mixes.ends.size() - 1);
    reply.add(std::span<const u32>(mixes.ends));
    reply.add(std::span<const u32>(mixes.bits));
    reply.add(std::span<const double>(mixes.weights));
    return reply;
}

// The mixes and the number of the mix of every texel, as shares() gave them.
struct Shares
{
    const Bytes &numbers;
    std::size_t wide;
    std::span<const u32> ends, bits;
    std::span<const double> weights;
    Shares(const std::vector<Bytes> &parts, std::size_t from, std::size_t texels)
        : numbers(part_of(parts, from)), wide(texels ? numbers.size / texels : 0), ends(view<u32>(part_of(parts, from + 1))),
          bits(view<u32>(part_of(parts, from + 2))), weights(view<double>(part_of(parts, from + 3)))
    {
        if ((wide != 1 && wide != 2 && wide != 4) || numbers.size != wide * texels || bits.size() != weights.size() ||
            ends.empty() || ends.back() != bits.size() || !std::is_sorted(ends.begin(), ends.end()))
            throw Error("Recolor request has shares of another size than its texture");
    }
    std::size_t operator[](std::size_t i) const
    {
        u32 v = 0;
        std::memcpy(&v, &numbers[i * wide], wide);
        if (v >= ends.size())
            throw Error("Recolor request has a texel with an unknown mix");
        return v;
    }
    std::pair<u32, u32> range(std::size_t mix) const { return {mix ? ends[mix - 1] : 0, ends[mix]}; }
};

// ---------------------------------------------------------------- spreads and colors

struct Counted
{
    Lab lab;
    u32 count;
};
constexpr std::size_t slice_sorted = 1 << 14; // colors that 1 worker sorts at least

// A count for every color there is. The tables are kept between requests: a new one costs its 64 MiB of cleared pages,
// more time than counting a texture takes. Who gives a table back has cleared what it counted.
class ColorCounts
{
  public:
    static constexpr std::size_t colors = std::size_t(1) << 24;
    using Table = std::unique_ptr<std::atomic<u32>[], decltype(&std::free)>;
    ColorCounts()
    {
        {
            std::lock_guard lock(mutex());
            if (!kept().empty())
                table = std::move(kept().back()), kept().pop_back();
        }
        if (!table)
        {
            table.reset(static_cast<std::atomic<u32> *>(std::calloc(colors, sizeof(std::atomic<u32>))));
            if (!table)
                throw std::bad_alloc();
            load_trace("recolor: count table made");
        }
    }
    ~ColorCounts()
    {
        if (!clean)
            return; // stopped by an error: not fit for the next
        std::lock_guard lock(mutex());
        kept().push_back(std::move(table));
    }
    std::atomic<u32> &operator[](u32 color) { return table[color]; }
    bool clean = true;

  private:
    Table table{nullptr, &std::free};
    static std::mutex &mutex()
    {
        static std::mutex one;
        return one;
    }
    static std::vector<Table> &kept()
    {
        static std::vector<Table> tables;
        return tables;
    }
};

Reply spreads(const std::vector<Bytes> &parts) // _count and Spread, for every group of parts
{
    Reader in(view<double>(part_of(parts, 0)));
    const auto texels = size_of(in).texels();
    std::vector<double> quantiles(in.count());
    for (auto &q : quantiles)
        q = in.number();
    const std::size_t groups = in.count();
    std::vector<std::size_t> group_of(in.count()); // part -> group
    for (auto &g : group_of)
        if (g = std::size_t(in.whole()); g >= groups)
            throw Error("Recolor request has a part of no group");
    const auto pixels = view<u32>(part_of(parts, 1));
    expect(pixels.size(), texels);
    const Shares shares(parts, 2, texels);
    std::vector<std::vector<double>> found(groups);
    constexpr std::size_t colors = ColorCounts::colors;
    parallel_for_budgeted(groups, [](std::size_t) { return colors * sizeof(u32); }, 8 * colors * sizeof(u32), [&](std::size_t group) {
        std::vector<u8> chosen(shares.ends.size());
        for (std::size_t mix = 0; mix < chosen.size(); ++mix)
        {
            Sum own;
            const auto [from, to] = shares.range(mix);
            for (auto i = from; i < to; ++i)
                if (shares.bits[i] >= group_of.size())
                    throw Error("Recolor request has a mix of an unknown part");
                else if (group_of[shares.bits[i]] == group)
                    own.add(shares.weights[i]);
            chosen[mix] = own.value() > 0.5;
        }
        ColorCounts counts;
        counts.clean = false;
        constexpr std::size_t part = 1 << 17;
        std::vector<std::vector<u32>> seen((texels + part - 1) / part);
        rows(texels, part, [&](std::size_t from, std::size_t to) {
            auto &own = seen[from / part];
            for (auto i = from; i < to;)
            {
                if (!chosen[shares[i]])
                {
                    ++i;
                    continue;
                }
                const u32 v = pixels[i] & 0xFFFFFF;
                u32 run = 1; // texels beside each other are often of 1 color
                while (++i < to && (pixels[i] & 0xFFFFFF) == v && chosen[shares[i]])
                    ++run;
                if (!counts[v].fetch_add(run, std::memory_order_relaxed))
                    own.push_back(v);
            }
        });
        std::vector<std::size_t> starts(seen.size() + 1);
        for (std::size_t s = 0; s < seen.size(); ++s)
            starts[s + 1] = starts[s] + seen[s].size();
        std::vector<Counted> list(starts.back());
        rows(seen.size(), 1, [&](std::size_t s, std::size_t) {
            auto at = starts[s];
            for (const u32 v : seen[s])
                list[at++] = {to_lab(v), counts[v].exchange(0, std::memory_order_relaxed)};
        });
        counts.clean = true;
        map::ParallelOptions options;
        options.memory_budget_bytes = map::map_parallel_max_memory;
        options.bytes_per_worker = 1;
        options.workers = (list.size() + slice_sorted - 1) / slice_sorted;
        map::map_parallel_sort(list.begin(), list.end(), options, [](const Counted &x, const Counted &y) {
            return x.lab.l != y.lab.l   ? x.lab.l < y.lab.l
                   : x.lab.a != y.lab.a ? x.lab.a < y.lab.a
                   : x.lab.b != y.lab.b ? x.lab.b < y.lab.b
                                        : x.count < y.count;
        });
        auto &out = found[group];
        if (list.empty())
            return;
        u64 total = 0, before = 0;
        for (const auto &row : list)
            total += row.count;
        std::size_t at = 0;
        for (const double quantile : quantiles)
        {
            while (double(before + list[at].count) < quantile * double(total) && at < list.size() - 1)
                before += list[at++].count;
            out.push_back(list[at].lab.l);
        }
        const double target = double(total) / 12;
        const auto levels = out.size();
        double chunk[3]{};
        u64 held = 0;
        const auto tone = [&] {
            for (double &c : chunk)
                out.push_back(c / double(held)), c = 0.0;
            held = 0;
        };
        for (const auto &row : list)
        {
            chunk[0] = chunk[0] + row.lab.l * row.count, chunk[1] = chunk[1] + row.lab.a * row.count;
            chunk[2] = chunk[2] + row.lab.b * row.count, held += row.count;
            if (double(held) >= target)
                tone();
        }
        if (held && out.size() == levels)
            tone();
    });
    Reply reply;
    for (const auto &group : found)
        reply.add(std::span<const double>(group));
    return reply;
}

using Tones = std::vector<std::array<double, 3>>;
std::array<double, 2> tone(const Tones &tones, double light) // Spread.tone
{
    if (light <= tones[0][0])
        return {tones[0][1], tones[0][2]};
    for (std::size_t i = 0; i + 1 < tones.size(); ++i)
    {
        const auto &low = tones[i], &high = tones[i + 1];
        if (light <= high[0])
        {
            const double t = high[0] > low[0] ? (light - low[0]) / (high[0] - low[0]) : 1.0;
            return {low[1] + (high[1] - low[1]) * t, low[2] + (high[2] - low[2]) * t};
        }
    }
    return {tones.back()[1], tones.back()[2]};
}
Tones tones_of(Reader &in)
{
    Tones tones(in.count());
    if (tones.empty())
        throw Error("Recolor request has a spread without tones");
    for (auto &t : tones)
        for (double &v : t)
            v = in.number();
    return tones;
}

struct Move // Transfer
{
    bool on = false, tone_only = false, paint = false;
    double dirt = 0, a = 0, b = 0, full = 1;
    std::vector<std::array<double, 2>> knots;
    Tones source, target;
    Lab operator()(const Lab &lab) const
    {
        double light = lab.l;
        if (!tone_only)
        {
            light = knots.back()[1];
            for (std::size_t i = 0; i + 1 < knots.size(); ++i)
                if (lab.l <= knots[i + 1][0])
                {
                    const auto &[s0, t0] = knots[i];
                    const auto &[s1, t1] = knots[i + 1];
                    light = t0 + (t1 - t0) * (lab.l - s0) / (s1 - s0);
                    break;
                }
        }
        std::array<double, 2> to;
        if (paint)
        {
            const double share = lower_of(1.0, light / full);
            to = {a * share, b * share};
        }
        else
            to = tone(target, light);
        const auto own = tone(source, lab.l);
        return {light, to[0] + dirt * (lab.a - own[0]), to[1] + dirt * (lab.b - own[1])};
    }
};

Reply apply(const std::vector<Bytes> &parts) // apply in recolor_material
{
    Reader in(view<double>(part_of(parts, 0)));
    const auto texels = size_of(in).texels();
    std::vector<Move> moves(in.count());
    for (auto &move : moves)
    {
        move.on = in.flag();
        if (!move.on)
            continue;
        move.tone_only = in.flag(), move.dirt = in.number();
        move.knots.resize(in.count());
        for (auto &knot : move.knots)
            knot[0] = in.number(), knot[1] = in.number();
        if (move.knots.empty())
            throw Error("Recolor request has a move without knots");
        move.source = tones_of(in);
        move.paint = in.flag();
        if (move.paint)
            move.a = in.number(), move.b = in.number(), move.full = in.number();
        else
            move.target = tones_of(in);
    }
    const auto pixels = view<u32>(part_of(parts, 1));
    expect(pixels.size(), texels);
    const Shares shares(parts, 2, texels);
    for (const u32 bit : shares.bits)
        if (bit >= moves.size())
            throw Error("Recolor request has a mix of an unknown part");
    Bytes out(4 * texels);
    auto *result = reinterpret_cast<u32 *>(out.data.get());
    rows(texels, 1 << 16, [&](std::size_t from, std::size_t to) {
        struct Made
        {
            u64 key = 0; // the mix is never 0
            u32 color = 0;
        };
        std::vector<Made> memo(1 << 12); // the colors made last; a lost one is only made again
        for (auto i = from; i < to; ++i)
        {
            const auto mix = shares[i];
            const u32 value = pixels[i];
            if (!mix)
            {
                result[i] = value;
                continue;
            }
            const u64 key = u64(mix) << 24 | (value & 0xFFFFFF);
            auto &made = memo[std::size_t(key * 0x9E3779B97F4A7C15ull >> 52)];
            if (made.key != key)
            {
                const Lab old = to_lab(value & 0xFFFFFF);
                double left = 1.0;
                Lab total{0.0, 0.0, 0.0};
                const auto [first, last] = shares.range(mix);
                for (auto k = first; k < last; ++k)
                    if (const auto &move = moves[shares.bits[k]]; move.on)
                    {
                        const double w = shares.weights[k];
                        const Lab fresh = move(old);
                        left -= w;
                        total.l += w * fresh.l, total.a += w * fresh.a, total.b += w * fresh.b;
                    }
                made = {key, to_rgb({total.l + left * old.l, total.a + left * old.a, total.b + left * old.b})};
            }
            result[i] = made.color | (value & 0xFF000000);
        }
    });
    Reply reply;
    reply.bytes(std::move(out));
    return reply;
}

// ---------------------------------------------------------------- requests

bool read_all(HANDLE pipe, void *target, u64 size)
{
    auto *at = static_cast<u8 *>(target);
    while (size)
    {
        DWORD had = 0;
        if (!ReadFile(pipe, at, DWORD(std::min<u64>(size, 1 << 26)), &had, nullptr) || !had)
            return false;
        at += had, size -= had;
    }
    return true;
}
void write_all(HANDLE pipe, const void *source, u64 size)
{
    const auto *at = static_cast<const u8 *>(source);
    while (size)
    {
        DWORD had = 0;
        if (!WriteFile(pipe, at, DWORD(std::min<u64>(size, 1 << 26)), &had, nullptr) || !had)
            throw Error("The program that asked for a recolor is gone");
        at += had, size -= had;
    }
}

Reply answer(u32 operation, const std::vector<Bytes> &parts)
{
    switch (operation)
    {
    case op_decode_bc7:
        return decode_bc7(parts);
    case op_blur:
        return blur(parts);
    case op_pieces:
        return pieces(parts);
    case op_shares:
        return shares(parts);
    case op_spreads:
        return spreads(parts);
    case op_apply:
        return apply(parts);
    case op_write:
        return write(parts);
    case op_decode_bc:
        return decode_bc(parts);
    default:
        throw Error("Unknown recolor operation");
    }
}
} // namespace

int serve()
{
    const HANDLE in = GetStdHandle(STD_INPUT_HANDLE), out = GetStdHandle(STD_OUTPUT_HANDLE);
    for (u32 head[2]; read_all(in, head, sizeof head);)
    {
        if (head[1] > 64)
            throw Error("Recolor request is not one");
        std::vector<u64> sizes(head[1]);
        if (!read_all(in, sizes.data(), sizes.size() * sizeof(u64)))
            throw Error("Recolor request ends too early");
        std::vector<Bytes> parts;
        for (const u64 size : sizes)
        {
            parts.emplace_back(std::size_t(size));
            if (!read_all(in, parts.back().data.get(), size))
                throw Error("Recolor request ends too early");
        }
        Reply reply;
        u32 failed = 0;
        try
        {
            reply = answer(head[0], parts);
        }
        catch (const std::exception &problem)
        {
            failed = 1;
            reply.parts.clear();
            const std::string_view text = problem.what();
            reply.add(std::span<const char>(text.data(), text.size()));
        }
        const u32 start[]{failed, u32(reply.parts.size())};
        write_all(out, start, sizeof start);
        for (const auto &part : reply.parts)
        {
            const u64 size = part.size;
            write_all(out, &size, sizeof size);
        }
        for (const auto &part : reply.parts)
            write_all(out, part.data.get(), part.size);
    }
    return 0;
}
} // namespace rsr::recolor
