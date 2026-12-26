// S3 map cubemap VTF writer: BC6H encoding of the captured cube array, the per-cube ambient table and the file
// layout. The layout and its evidence are in rsr/map_cubemap_vtf.hpp.
#include "modules/ReBuild/map_cubemap_vtf.hpp"
#include "foundation/job_log.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <thread>

namespace rsr
{
namespace
{
constexpr std::uint32_t vtf_magic = 0x00465456, vtf_flags = 0x420c, vtf_bc6h = 66, image_tag = 0x30,
                        ambient_tag = 0x00414d43; // "CMA"
constexpr std::size_t vtf_header = 96;            // 80-byte 7.5 header and 2 resource rows
constexpr std::uint16_t half_max = 0x7bff;        // largest finite half, the top of the BC6H unsigned range
constexpr float ambient_floor = .001f;            // shipped tables stop at 1 / 0.001
constexpr std::size_t dds_header = 148, sample_row = 16, probe_row = 48, reference_row = 20, light_row = 112;

void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
template <class T> T get(std::span<const std::uint8_t> bytes, std::size_t at)
{
    T value;
    need(at <= bytes.size() && sizeof value <= bytes.size() - at, "Cubemap data is truncated");
    std::memcpy(&value, bytes.data() + at, sizeof value);
    return value;
}
template <class T> void put(std::vector<std::uint8_t> &bytes, std::size_t at, T value)
{
    std::memcpy(bytes.data() + at, &value, sizeof value);
}
std::size_t blocks(unsigned size)
{
    const std::size_t side = (std::size_t(size) + 3) / 4;
    return side * side;
}
// BC6H bytes of 1 face over its mip chain.
std::size_t face_bytes(unsigned width, unsigned mips)
{
    std::size_t bytes = 0;
    for (unsigned mip = 0; mip < mips; ++mip)
        bytes += blocks(std::max(1u, width >> mip)) * 16;
    return bytes;
}

// ---- BC6H unsigned, one-region modes -------------------------------------------------------------------------
// Mode bits, endpoint bits, delta bits (0: the second endpoint is stored whole). These are the one-region modes
// shipped cubemaps use; the most precise one whose delta fits is written.
struct Mode
{
    std::uint8_t id, bits, delta;
};
constexpr Mode modes[]{{0x0b, 12, 8}, {0x07, 11, 9}, {0x03, 10, 0}};
constexpr int weights[16]{0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
using Texels = std::array<std::array<std::uint16_t, 3>, 16>; // half bit patterns, row order

int unquantize(int value, unsigned bits)
{
    if (!value)
        return 0;
    if (value == (1 << bits) - 1)
        return 0xffff;
    return ((value << 16) + 0x8000) >> bits;
}
int quantize(float target, unsigned bits)
{
    const int top = (1 << bits) - 1;
    const int first = std::clamp(int(std::floor((target * float(1 << bits) - 32768.f) / 65536.f + .5f)), 0, top);
    int best = first;
    float error = std::abs(float(unquantize(first, bits)) - target);
    for (int value : {first - 1, first + 1})
        if (value >= 0 && value <= top)
            if (const float e = std::abs(float(unquantize(value, bits)) - target); e < error)
            {
                best = value;
                error = e;
            }
    return best;
}
// Decoded half bit pattern of palette entry `weight` between 2 unquantized endpoints.
int interpolate(int a, int b, int weight)
{
    return (((a * (64 - weight) + b * weight + 32) >> 6) * 31) >> 6;
}
struct Block
{
    Mode mode{};
    std::array<int, 3> a{}, b{};
    std::array<std::uint8_t, 16> index{};
};
void encode_block(const Texels &texels, std::uint8_t *out)
{
    // Endpoint space is the format's 16-bit scale (half bits * 64 / 31).
    std::array<std::array<float, 3>, 16> t;
    std::array<float, 3> mean{}, low, high;
    low.fill(65535.f);
    high.fill(0.f);
    for (unsigned i = 0; i < 16; ++i)
        for (unsigned c = 0; c < 3; ++c)
        {
            t[i][c] = float(texels[i][c]) * (64.f / 31.f);
            mean[c] += t[i][c] / 16.f;
            low[c] = std::min(low[c], t[i][c]);
            high[c] = std::max(high[c], t[i][c]);
        }
    float covariance[3][3]{};
    for (unsigned i = 0; i < 16; ++i)
        for (unsigned r = 0; r < 3; ++r)
            for (unsigned c = 0; c < 3; ++c)
                covariance[r][c] += (t[i][r] - mean[r]) * (t[i][c] - mean[c]);
    // Principal axis by power iteration, seeded with the channel extents.
    std::array<float, 3> axis{high[0] - low[0], high[1] - low[1], high[2] - low[2]};
    for (unsigned pass = 0; pass < 8; ++pass)
    {
        std::array<float, 3> next{};
        for (unsigned r = 0; r < 3; ++r)
            for (unsigned c = 0; c < 3; ++c)
                next[r] += covariance[r][c] * axis[c];
        const float length = std::sqrt(next[0] * next[0] + next[1] * next[1] + next[2] * next[2]);
        if (!(length > 1e-6f))
            break;
        for (unsigned c = 0; c < 3; ++c)
            axis[c] = next[c] / length;
    }
    std::array<float, 3> e0 = mean, e1 = mean;
    if (const float length = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]); length > 0)
    {
        float first = 0, last = 0;
        for (unsigned i = 0; i < 16; ++i)
        {
            float along = 0;
            for (unsigned c = 0; c < 3; ++c)
                along += (t[i][c] - mean[c]) * axis[c] / length;
            first = std::min(first, along);
            last = std::max(last, along);
        }
        for (unsigned c = 0; c < 3; ++c)
        {
            e0[c] = std::clamp(mean[c] + axis[c] / length * first, 0.f, 65535.f);
            e1[c] = std::clamp(mean[c] + axis[c] / length * last, 0.f, 65535.f);
        }
    }
    Block best;
    std::uint64_t best_error = std::numeric_limits<std::uint64_t>::max();
    // Each pass assigns palette indices, then refits the endpoints to them by least squares; it stops when the
    // decoded error no longer falls.
    for (;;)
    {
        Block trial;
        for (const auto &mode : modes)
        {
            trial.mode = mode;
            bool fits = true;
            for (unsigned c = 0; c < 3; ++c)
            {
                trial.a[c] = quantize(e0[c], mode.bits);
                trial.b[c] = quantize(e1[c], mode.bits);
                // Symmetric bound: the anchor fix below may swap the endpoints.
                fits &= !mode.delta || std::abs(trial.b[c] - trial.a[c]) <= (1 << (mode.delta - 1)) - 1;
            }
            if (fits)
                break;
        }
        int palette[16][3];
        for (unsigned k = 0; k < 16; ++k)
            for (unsigned c = 0; c < 3; ++c)
                palette[k][c] = interpolate(unquantize(trial.a[c], trial.mode.bits),
                                            unquantize(trial.b[c], trial.mode.bits), weights[k]);
        std::uint64_t error = 0;
        for (unsigned i = 0; i < 16; ++i)
        {
            std::uint64_t nearest = std::numeric_limits<std::uint64_t>::max();
            for (unsigned k = 0; k < 16; ++k)
            {
                std::uint64_t distance = 0;
                for (unsigned c = 0; c < 3; ++c)
                {
                    const std::int64_t d = std::int64_t(palette[k][c]) - texels[i][c];
                    distance += std::uint64_t(d * d);
                }
                if (distance < nearest)
                {
                    nearest = distance;
                    trial.index[i] = std::uint8_t(k);
                }
            }
            error += nearest;
        }
        if (error >= best_error)
            break;
        best = trial;
        best_error = error;
        if (!error)
            break;
        float aa = 0, ab = 0, bb = 0;
        std::array<float, 3> ta{}, tb{};
        for (unsigned i = 0; i < 16; ++i)
        {
            const float w = float(weights[trial.index[i]]) / 64.f, u = 1.f - w;
            aa += u * u;
            ab += u * w;
            bb += w * w;
            for (unsigned c = 0; c < 3; ++c)
            {
                ta[c] += u * t[i][c];
                tb[c] += w * t[i][c];
            }
        }
        const float det = aa * bb - ab * ab;
        if (!(std::abs(det) > 1e-4f))
            break;
        for (unsigned c = 0; c < 3; ++c)
        {
            e0[c] = std::clamp((ta[c] * bb - tb[c] * ab) / det, 0.f, 65535.f);
            e1[c] = std::clamp((tb[c] * aa - ta[c] * ab) / det, 0.f, 65535.f);
        }
    }
    // The first index stores 3 bits: its top bit must be 0.
    if (best.index[0] & 8)
    {
        std::swap(best.a, best.b);
        for (auto &k : best.index)
            k = std::uint8_t(15 - k);
    }
    std::uint64_t word[2]{};
    unsigned at = 0;
    auto push = [&](std::uint32_t value, unsigned count) {
        for (unsigned bit = 0; bit < count; ++bit, ++at)
            word[at >> 6] |= std::uint64_t(value >> bit & 1) << (at & 63);
    };
    const auto &mode = best.mode;
    push(mode.id, 5);
    for (unsigned c = 0; c < 3; ++c)
        push(std::uint32_t(best.a[c]) & 0x3ff, 10);
    const unsigned second = mode.delta ? mode.delta : mode.bits;
    for (unsigned c = 0; c < 3; ++c)
    {
        push(std::uint32_t(mode.delta ? best.b[c] - best.a[c] : best.b[c]) & ((1u << second) - 1), second);
        for (unsigned bit = mode.bits; bit-- > 10;)
            push(std::uint32_t(best.a[c]) >> bit & 1, 1);
    }
    push(best.index[0], 3);
    for (unsigned i = 1; i < 16; ++i)
        push(best.index[i], 4);
    std::memcpy(out, word, 16);
}
// Negative and NaN texels have no unsigned BC6H value and become 0; infinity becomes the largest finite half.
std::uint16_t texel(std::uint16_t half)
{
    if (half & 0x8000)
        return 0;
    if ((half & 0x7c00) == 0x7c00)
        return half & 0x3ff ? 0 : half_max;
    return half;
}
// `pixels`: size * size RGBA16F texels. Faces smaller than a block repeat their edge texels.
void encode_face(const std::uint8_t *pixels, unsigned size, std::uint8_t *out)
{
    const unsigned side = (size + 3) / 4;
    for (unsigned by = 0; by < side; ++by)
        for (unsigned bx = 0; bx < side; ++bx, out += 16)
        {
            Texels texels;
            for (unsigned i = 0; i < 16; ++i)
            {
                const std::size_t x = std::min(bx * 4 + i % 4, size - 1), y = std::min(by * 4 + i / 4, size - 1);
                for (unsigned c = 0; c < 3; ++c)
                {
                    std::uint16_t half;
                    std::memcpy(&half, pixels + (y * size + x) * 8 + c * 2, 2);
                    texels[i][c] = texel(half);
                }
            }
            encode_block(texels, out);
        }
}
// The format's own arithmetic for the modes above; the self test reads the encoder's output back with it.
std::array<std::array<int, 3>, 16> decode_block(const std::uint8_t *block)
{
    std::uint64_t word[2];
    std::memcpy(word, block, 16);
    unsigned at = 0;
    auto pull = [&](unsigned count) {
        std::uint32_t value = 0;
        for (unsigned bit = 0; bit < count; ++bit, ++at)
            value |= std::uint32_t(word[at >> 6] >> (at & 63) & 1) << bit;
        return value;
    };
    const auto id = pull(5);
    const auto mode = std::find_if(std::begin(modes), std::end(modes), [&](const Mode &m) { return m.id == id; });
    need(mode != std::end(modes), "Cubemap encoder wrote an unexpected BC6H mode");
    int a[3], b[3];
    for (unsigned c = 0; c < 3; ++c)
        a[c] = int(pull(10));
    const unsigned second = mode->delta ? mode->delta : mode->bits;
    for (unsigned c = 0; c < 3; ++c)
    {
        int value = int(pull(second));
        for (unsigned bit = mode->bits; bit-- > 10;)
            a[c] |= int(pull(1)) << bit;
        if (mode->delta)
        {
            if (value & 1 << (mode->delta - 1))
                value -= 1 << mode->delta;
            value = (a[c] + value) & ((1 << mode->bits) - 1);
        }
        b[c] = value;
    }
    std::array<std::array<int, 3>, 16> out;
    for (unsigned i = 0; i < 16; ++i)
    {
        const auto index = pull(i ? 4 : 3);
        for (unsigned c = 0; c < 3; ++c)
            out[i][c] = interpolate(unquantize(a[c], mode->bits), unquantize(b[c], mode->bits), weights[index]);
    }
    return out;
}
std::uint16_t to_half(float value) // positive finite input
{
    const auto bits = std::bit_cast<std::uint32_t>(value);
    const int exponent = int(bits >> 23 & 0xff) - 127 + 15;
    if (exponent <= 0)
        return 0;
    if (exponent >= 31)
        return half_max;
    return std::uint16_t(exponent << 10 | (bits >> 13 & 0x3ff));
}
float from_half(int half)
{
    const int exponent = half >> 10, mantissa = half & 0x3ff;
    return exponent ? std::ldexp(1.f + float(mantissa) / 1024.f, exponent - 15)
                    : std::ldexp(float(mantissa) / 1024.f, -14);
}
}

std::string map_cubemap_vtf_route(std::string_view map_name)
{
    return "materials/maps/" + std::string(map_name) + "/cubemaps.hdr.vtf";
}
bool map_cubemap_vtf_inspect(std::span<const std::uint8_t> vtf, MapCubemapVtfInfo &info, std::string &error)
{
    error.clear();
    try
    {
        need(vtf.size() >= 80 && get<std::uint32_t>(vtf, 0) == vtf_magic && get<std::uint32_t>(vtf, 4) == 7 &&
                 get<std::uint32_t>(vtf, 8) == 5,
             "Cubemap texture is not a VTF 7.5 file");
        MapCubemapVtfInfo out;
        out.width = get<std::uint16_t>(vtf, 16);
        out.height = get<std::uint16_t>(vtf, 18);
        out.frames = get<std::uint16_t>(vtf, 24);
        out.mips = get<std::uint8_t>(vtf, 56);
        need((get<std::uint32_t>(vtf, 20) & 0x4000) && get<std::uint32_t>(vtf, 52) == vtf_bc6h && out.width &&
                 out.width == out.height && out.frames && out.mips &&
                 out.mips <= unsigned(std::bit_width(out.width)) && get<std::uint16_t>(vtf, 63) == 1,
             "Cubemap VTF is not a BC6H cube array");
        const auto header = get<std::uint32_t>(vtf, 12), resources = get<std::uint32_t>(vtf, 68);
        need(header >= 80 && header <= vtf.size() && resources <= (header - 80) / 8,
             "Cubemap VTF resource table is invalid");
        for (std::uint32_t n = 0; n < resources; ++n)
        {
            // 3-byte tag, then a flag byte; flag 2 marks a row without a data block.
            const auto tag = get<std::uint32_t>(vtf, 80 + std::size_t(n) * 8);
            const auto offset = get<std::uint32_t>(vtf, 84 + std::size_t(n) * 8);
            if (tag >> 24 & 2)
                continue;
            if ((tag & 0xffffff) == image_tag)
                out.image_offset = offset;
            else if ((tag & 0xffffff) == ambient_tag)
                out.ambient_offset = offset;
        }
        need(out.image_offset >= header && out.ambient_offset >= header,
             "Cubemap VTF lacks its image or its ambient table");
        need(get<std::uint32_t>(vtf, out.ambient_offset) == out.frames * 4u,
             "Cubemap VTF ambient table differs from its cube count");
        out.ambient_offset += 4;
        need(out.ambient_offset <= vtf.size() && std::size_t(out.frames) * 4 <= vtf.size() - out.ambient_offset,
             "Cubemap VTF ambient table is truncated");
        need(out.image_offset <= vtf.size() &&
                 vtf.size() - out.image_offset == face_bytes(out.width, out.mips) * 6 * out.frames,
             "Cubemap VTF image size differs from its header");
        info = out;
        return true;
    }
    catch (const std::exception &exception)
    {
        error = exception.what();
        return false;
    }
}
bool map_cubemap_vtf_from_dds(std::span<const std::uint8_t> dds, unsigned workers, std::vector<std::uint8_t> &vtf,
                              std::string &error)
{
    error.clear();
    try
    {
        need(dds.size() > dds_header && get<std::uint32_t>(dds, 0) == 0x20534444 &&
                 get<std::uint32_t>(dds, 84) == 0x30315844,
             "Captured cubemaps are not a DX10 DDS");
        const auto height = get<std::uint32_t>(dds, 12), width = get<std::uint32_t>(dds, 16),
                   mips = get<std::uint32_t>(dds, 28), cubes = get<std::uint32_t>(dds, 140);
        // DXGI_FORMAT_R16G16B16A16_FLOAT, TEXTURE2D, TEXTURECUBE.
        need(get<std::uint32_t>(dds, 128) == 10 && get<std::uint32_t>(dds, 132) == 3 &&
                 (get<std::uint32_t>(dds, 136) & 4),
             "Captured cubemaps are not an RGBA16F cube array");
        // Width and frame count are 16-bit VTF fields; the mip count is 1 byte and at most the full chain.
        need(width && width == height && width <= 0xffff && cubes && cubes <= 0xffff && mips &&
                 mips <= unsigned(std::bit_width(width)),
             "Captured cubemap size or count cannot be stored in a VTF");
        std::size_t source_face = 0;
        for (unsigned mip = 0; mip < mips; ++mip)
            source_face += std::size_t(std::max(1u, width >> mip)) * std::max(1u, width >> mip) * 8;
        need(dds.size() - dds_header == source_face * 6 * cubes, "Captured cubemap DDS size differs from its header");
        const std::size_t image = vtf_header + 4 + std::size_t(cubes) * 4;
        std::vector<std::uint8_t> out(image + face_bytes(width, mips) * 6 * cubes);
        put<std::uint32_t>(out, 0, vtf_magic);
        put<std::uint32_t>(out, 4, 7);
        put<std::uint32_t>(out, 8, 5);
        put<std::uint32_t>(out, 12, std::uint32_t(vtf_header));
        put<std::uint16_t>(out, 16, std::uint16_t(width));
        put<std::uint16_t>(out, 18, std::uint16_t(height));
        put<std::uint32_t>(out, 20, vtf_flags);
        put<std::uint16_t>(out, 24, std::uint16_t(cubes));
        for (std::size_t at : {32, 36, 40})
            put<float>(out, at, .2f); // reflectivity, the value every shipped cubemap VTF carries
        put<float>(out, 48, 1.f);     // bump scale
        put<std::uint32_t>(out, 52, vtf_bc6h);
        put<std::uint8_t>(out, 56, std::uint8_t(mips));
        put<std::uint32_t>(out, 57, 0xffffffff); // no low-resolution image
        put<std::uint16_t>(out, 63, 1);          // depth
        put<std::uint32_t>(out, 68, 2);
        put<std::uint32_t>(out, 80, image_tag);
        put<std::uint32_t>(out, 84, std::uint32_t(image));
        put<std::uint32_t>(out, 88, ambient_tag);
        put<std::uint32_t>(out, 92, std::uint32_t(vtf_header));
        put<std::uint32_t>(out, vtf_header, cubes * 4);
        for (std::uint32_t cube = 0; cube < cubes; ++cube)
            put<float>(out, vtf_header + 4 + std::size_t(cube) * 4, 1.f);
        struct Task
        {
            const std::uint8_t *pixels;
            std::uint8_t *out;
            unsigned size;
        };
        std::vector<Task> tasks;
        tasks.reserve(std::size_t(mips) * cubes * 6);
        std::size_t cursor = image;
        for (unsigned mip = mips; mip-- > 0;)
        {
            const unsigned size = std::max(1u, width >> mip);
            std::size_t source_mip = 0;
            for (unsigned level = 0; level < mip; ++level)
                source_mip += std::size_t(std::max(1u, width >> level)) * std::max(1u, width >> level) * 8;
            for (std::size_t layer = 0; layer < std::size_t(cubes) * 6; ++layer, cursor += blocks(size) * 16)
                tasks.push_back({dds.data() + dds_header + layer * source_face + source_mip, out.data() + cursor, size});
        }
        need(cursor == out.size(), "Cubemap VTF byte count mismatch");
        std::atomic_size_t next{tasks.size()};
        // Largest faces are at the end of the list; take them first.
        auto work = [&] {
            for (;;)
            {
                auto left = next.load();
                do
                {
                    if (!left)
                        return;
                } while (!next.compare_exchange_weak(left, left - 1));
                const auto &task = tasks[left - 1];
                encode_face(task.pixels, task.size, task.out);
            }
        };
        const std::size_t wanted = workers ? workers : std::max(1u, std::thread::hardware_concurrency());
        {
            std::vector<std::jthread> pool;
            for (std::size_t n = 1; n < std::min(wanted, tasks.size()); ++n)
                pool.emplace_back(rsr::job_log::carried([&] { work(); }));
            work();
        }
        vtf = std::move(out);
        return true;
    }
    catch (const std::exception &exception)
    {
        error = exception.what();
        return false;
    }
}
std::vector<float> map_cubemap_ambients(std::span<const std::uint8_t> samples, std::span<const std::uint8_t> probes,
                                        std::span<const std::uint8_t> references,
                                        std::span<const std::uint8_t> world_lights)
{
    constexpr float luminance[3]{.2126f, .7152f, .0722f};
    float sky = 0;
    for (std::size_t at = 0; at + light_row <= world_lights.size(); at += light_row)
        if (get<std::uint32_t>(world_lights, at + 52) == 5)
        {
            for (unsigned c = 0; c < 3; ++c)
                if (const auto value = get<float>(world_lights, at + 12 + c * 4); value > 0 && std::isfinite(value))
                    sky += luminance[c] * value;
            break;
        }
    std::vector<float> out;
    out.reserve(samples.size() / sample_row);
    for (std::size_t row = 0; row + sample_row <= samples.size(); row += sample_row)
    {
        double point[3];
        for (unsigned axis = 0; axis < 3; ++axis)
            point[axis] = get<std::int32_t>(samples, row + axis * 4);
        double nearest = std::numeric_limits<double>::infinity();
        std::size_t probe = std::numeric_limits<std::size_t>::max();
        for (std::size_t at = 0; at + reference_row <= references.size(); at += reference_row)
        {
            double distance = 0;
            for (unsigned axis = 0; axis < 3; ++axis)
            {
                const double d = double(get<float>(references, at + axis * 4)) - point[axis];
                distance += d * d;
            }
            const std::size_t index = get<std::uint32_t>(references, at + 12);
            if (distance < nearest && index < probes.size() / probe_row)
            {
                nearest = distance;
                probe = index;
            }
        }
        // Without a probe the engine lights with SH rows (0,0,0,1) and no sky.
        float ambient = 1;
        if (probe != std::numeric_limits<std::size_t>::max())
        {
            ambient = 0;
            float length = 0;
            for (unsigned c = 0; c < 3; ++c)
            {
                ambient += luminance[c] * float(get<std::int16_t>(probes, probe * probe_row + c * 8 + 6)) / 8192.f;
                const float direction = float(get<std::int16_t>(probes, probe * probe_row + 24 + c * 2)) / 8192.f;
                length += direction * direction;
            }
            ambient += std::sqrt(length) * sky;
        }
        out.push_back(1.f / std::max(ambient, ambient_floor));
    }
    return out;
}
bool map_cubemap_vtf_set_ambients(std::vector<std::uint8_t> &vtf, std::span<const float> ambients, std::string &error)
{
    MapCubemapVtfInfo info;
    if (!map_cubemap_vtf_inspect(vtf, info, error))
        return false;
    if (ambients.size() != info.frames)
    {
        error = "Cubemap VTF holds " + std::to_string(info.frames) + " cubes but the map has " +
                std::to_string(ambients.size()) + " cubemap samples";
        return false;
    }
    std::memcpy(vtf.data() + info.ambient_offset, ambients.data(), ambients.size_bytes());
    return true;
}
bool map_cubemap_vtf_from_sky(std::span<const std::uint8_t> samples, std::span<const std::uint8_t> probes,
                              std::span<const std::uint8_t> references, std::span<const std::uint8_t> world_lights,
                              unsigned resolution, std::vector<std::uint8_t> &vtf, std::string &error)
{
    try
    {
        need(!samples.empty() && samples.size() % sample_row == 0, "The map has no whole cubemap samples");
        need(std::has_single_bit(resolution), "The cubemap resolution is not a power of 2");
        std::array<std::uint16_t, 4> texel{0, 0, 0, to_half(1.f)};
        for (std::size_t at = 0; at + light_row <= world_lights.size(); at += light_row)
            if (get<std::uint32_t>(world_lights, at + 52) == 5)
            {
                for (unsigned c = 0; c < 3; ++c)
                    if (const auto value = get<float>(world_lights, at + 12 + c * 4); value > 0 && std::isfinite(value))
                        texel[c] = to_half(value);
                break;
            }
        const auto cubes = std::uint32_t(samples.size() / sample_row);
        const auto mips = std::uint32_t(std::bit_width(resolution));
        std::size_t texels = 0;
        for (unsigned mip = 0; mip < mips; ++mip)
            texels += std::size_t(resolution >> mip) * (resolution >> mip);
        // Every cube is the same constant colour: encode 1 cube and repeat its mips for each sample.
        std::vector<std::uint8_t> dds(dds_header + texels * 6 * sizeof texel), one;
        put<std::uint32_t>(dds, 0, 0x20534444);
        put<std::uint32_t>(dds, 12, resolution);
        put<std::uint32_t>(dds, 16, resolution);
        put<std::uint32_t>(dds, 28, mips);
        put<std::uint32_t>(dds, 84, 0x30315844);
        put<std::uint32_t>(dds, 128, 10); // DXGI_FORMAT_R16G16B16A16_FLOAT
        put<std::uint32_t>(dds, 132, 3);  // TEXTURE2D
        put<std::uint32_t>(dds, 136, 4);  // TEXTURECUBE
        put<std::uint32_t>(dds, 140, 1);
        for (std::size_t at = dds_header; at < dds.size(); at += sizeof texel)
            std::memcpy(dds.data() + at, texel.data(), sizeof texel);
        MapCubemapVtfInfo info;
        if (!map_cubemap_vtf_from_dds(dds, 0, one, error) || !map_cubemap_vtf_inspect(one, info, error))
            return false;
        need(cubes <= std::numeric_limits<std::uint16_t>::max(), "The VTF frame count cannot hold every sample");
        const std::size_t image = vtf_header + 4 + std::size_t(cubes) * 4;
        std::vector<std::uint8_t> out(one.begin(), one.begin() + vtf_header);
        put<std::uint16_t>(out, 24, std::uint16_t(cubes));
        put<std::uint32_t>(out, 84, std::uint32_t(image));
        out.resize(image);
        put<std::uint32_t>(out, vtf_header, cubes * 4);
        out.reserve(image + (one.size() - info.image_offset) * cubes);
        std::size_t at = info.image_offset;
        for (unsigned mip = mips; mip-- > 0;)
        {
            const std::size_t bytes = blocks(resolution >> mip) * 16 * 6;
            for (std::uint32_t cube = 0; cube < cubes; ++cube)
                out.insert(out.end(), one.begin() + std::ptrdiff_t(at), one.begin() + std::ptrdiff_t(at + bytes));
            at += bytes;
        }
        need(at == one.size(), "Cubemap VTF byte count mismatch");
        if (!map_cubemap_vtf_set_ambients(out, map_cubemap_ambients(samples, probes, references, world_lights), error))
            return false;
        vtf = std::move(out);
        return true;
    }
    catch (const std::exception &exception)
    {
        error = exception.what();
        return false;
    }
}
void test_map_cubemap_vtf()
{
    {
        // 3 uncaptured samples under a sky of 0.25, 0.5, 1.
        std::vector<std::uint8_t> samples(3 * sample_row), lights(light_row), sky;
        put<float>(lights, 12, .25f);
        put<float>(lights, 16, .5f);
        put<float>(lights, 20, 1.f);
        put<std::uint32_t>(lights, 52, 5);
        std::string why;
        MapCubemapVtfInfo made;
        need(map_cubemap_vtf_from_sky(samples, {}, {}, lights, 16, sky, why) && map_cubemap_vtf_inspect(sky, made, why),
             "Sky cubemap VTF was not written in the shipped layout");
        need(made.frames == 3 && made.width == 16 && made.mips == 5 && get<float>(sky, made.ambient_offset + 8) == 1.f &&
                 std::equal(sky.end() - 16, sky.end(), sky.begin() + std::ptrdiff_t(made.image_offset)),
             "Sky cubemap VTF differs from its samples");
    }
    constexpr unsigned size = 16, mips = 5, cubes = 2;
    auto colour = [](unsigned cube, unsigned face, unsigned mip, unsigned x, unsigned y, unsigned c) {
        const unsigned side = std::max(1u, size >> mip);
        const float ramp = 1.f + .4f * float(x + y) / float(2 * side);
        return float(cube + 1) * float(face + 1) * .37f * ramp * (c == 0 ? 1.f : c == 1 ? .8f : .5f);
    };
    std::vector<std::uint8_t> dds(dds_header);
    put<std::uint32_t>(dds, 0, 0x20534444);
    put<std::uint32_t>(dds, 12, size);
    put<std::uint32_t>(dds, 16, size);
    put<std::uint32_t>(dds, 28, mips);
    put<std::uint32_t>(dds, 84, 0x30315844);
    put<std::uint32_t>(dds, 128, 10);
    put<std::uint32_t>(dds, 132, 3);
    put<std::uint32_t>(dds, 136, 4);
    put<std::uint32_t>(dds, 140, cubes);
    for (unsigned cube = 0; cube < cubes; ++cube)
        for (unsigned face = 0; face < 6; ++face)
            for (unsigned mip = 0; mip < mips; ++mip)
                for (unsigned y = 0; y < std::max(1u, size >> mip); ++y)
                    for (unsigned x = 0; x < std::max(1u, size >> mip); ++x)
                        for (unsigned c = 0; c < 4; ++c)
                        {
                            const auto half = to_half(c < 3 ? colour(cube, face, mip, x, y, c) : 1.f);
                            dds.push_back(std::uint8_t(half));
                            dds.push_back(std::uint8_t(half >> 8));
                        }
    std::vector<std::uint8_t> vtf;
    std::string error;
    MapCubemapVtfInfo info;
    need(map_cubemap_vtf_from_dds(dds, 0, vtf, error) && map_cubemap_vtf_inspect(vtf, info, error),
         "Cubemap VTF was not written in the shipped layout");
    need(info.width == size && info.height == size && info.mips == mips && info.frames == cubes &&
             info.image_offset == vtf_header + 4 + cubes * 4 &&
             vtf.size() == info.image_offset + face_bytes(size, mips) * 6 * cubes,
         "Cubemap VTF header differs from the captured cube array");
    std::size_t at = info.image_offset;
    for (unsigned mip = mips; mip-- > 0;)
    {
        const unsigned side = std::max(1u, size >> mip);
        // A block interpolates half-float bit patterns along 1 line. A flat block reads back within the 12-bit
        // endpoint step; the ramp of this test, up to 30 percent across a block and bent where a channel passes a
        // power of 2, reads back within 3 percent.
        const float tolerance = side == 1 ? .01f : .03f;
        for (unsigned cube = 0; cube < cubes; ++cube)
            for (unsigned face = 0; face < 6; ++face)
                for (unsigned by = 0; by < (side + 3) / 4; ++by)
                    for (unsigned bx = 0; bx < (side + 3) / 4; ++bx, at += 16)
                    {
                        const auto decoded = decode_block(vtf.data() + at);
                        for (unsigned i = 0; i < 16; ++i)
                        {
                            const unsigned x = std::min(bx * 4 + i % 4, side - 1),
                                           y = std::min(by * 4 + i / 4, side - 1);
                            for (unsigned c = 0; c < 3; ++c)
                            {
                                const float want = colour(cube, face, mip, x, y, c);
                                need(std::abs(from_half(decoded[i][c]) - want) <= tolerance * want,
                                     "Cubemap BC6H readback differs from the captured colour");
                            }
                        }
                    }
    }
    need(at == vtf.size(), "Cubemap VTF mip, frame and face order changed");
    // Sample at the origin; the nearer of 2 probe references selects probe 1: grey 0.5 average, sky length 0.5.
    std::vector<std::uint8_t> samples(sample_row), probes(probe_row * 2), references(reference_row * 2),
        lights(light_row * 2);
    put<float>(references, 0, 900.f);
    put<float>(references, reference_row, 30.f);
    put<std::uint32_t>(references, reference_row + 12, 1);
    for (unsigned c = 0; c < 3; ++c)
        put<std::int16_t>(probes, probe_row + c * 8 + 6, 4096);
    put<std::int16_t>(probes, probe_row + 28, 4096);
    put<std::uint32_t>(lights, 52, 3);
    put<std::uint32_t>(lights, light_row + 52, 5);
    for (unsigned c = 0; c < 3; ++c)
        put<float>(lights, light_row + 12 + c * 4, .4f);
    const auto ambients = map_cubemap_ambients(samples, probes, references, lights);
    need(ambients.size() == 1 && std::abs(ambients[0] - 1.f / .7f) < 1e-4f, "Cubemap ambient differs from its probe");
    need(map_cubemap_ambients(samples, {}, {}, {}) == std::vector<float>{1.f},
         "Cubemap ambient without probes changed");
    need(!map_cubemap_vtf_set_ambients(vtf, ambients, error), "Cubemap ambient count was not checked");
    const float pair[]{ambients[0], 1000.f};
    need(map_cubemap_vtf_set_ambients(vtf, pair, error) && map_cubemap_vtf_inspect(vtf, info, error) &&
             get<float>(vtf, info.ambient_offset + 4) == 1000.f,
         "Cubemap ambient table was not stored");
    need(map_cubemap_vtf_route("mp_x") == "materials/maps/mp_x/cubemaps.hdr.vtf", "Cubemap VTF route changed");
}
}
