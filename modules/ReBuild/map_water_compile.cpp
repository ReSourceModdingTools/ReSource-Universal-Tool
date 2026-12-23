// Original implementation, reusing our original converter's format contracts.
// S3: type8 and contents/property traversal.
#include "modules/ReBuild/map_water_compile.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <vector>

namespace rsr::map
{
namespace
{
using Point = std::array<float, 3>;
using Face = std::array<unsigned, 4>;
// Native outward winding, Z-up. The diagonal is omitted from sweep edge masks.
constexpr std::array<Face, 6> faces{
    {{0, 3, 2, 1}, {4, 5, 6, 7}, {0, 1, 5, 4}, {3, 7, 6, 2}, {0, 4, 7, 3}, {1, 2, 6, 5}}};
struct Triangle
{
    std::array<unsigned, 3> indices;
    unsigned mask;
};
float native_position(int q, float scale, float origin)
{
    // Multiplication by 65536 is defined for negative integers too (unlike
    // shifting a negative signed integer); separate float operations mirror
    // the consumer's multiply/add rather than a fused multiply-add.
    volatile float local = static_cast<float>(q * 65536) * scale;
    return local + origin;
}
}
bool compile_water_collision_box(CompileBounds bounds, std::uint16_t surface, WaterCollisionLeaf &out,
                                 std::string &error)
{
    error.clear();
    try
    {
        if (surface >= 4096)
            throw std::runtime_error("The map has more collision surface types than the game's format can store "
                                     "(4096). Fix: merge or remove some water or trigger volumes.");
        std::array<double, 3> low{bounds.minimum.x, bounds.minimum.y, bounds.minimum.z};
        std::array<double, 3> high{bounds.maximum.x, bounds.maximum.y, bounds.maximum.z};
        for (unsigned a = 0; a < 3; ++a)
            if (!std::isfinite(low[a]) || !std::isfinite(high[a]) || std::abs(low[a]) > 1e7 ||
                std::abs(high[a]) > 1e7 || low[a] >= high[a])
                throw std::runtime_error("The volume has no size or lies outside the area the map format can store. "
                                         "Fix: give it width, length and height, and move it inside the map.");
        // The native convex box stores corners on a 16-bit grid around a float32 origin. Corners that
        // are not on that grid are snapped inward to the nearest grid point (the box shrinks by less
        // than one grid step, so it stays inside its original bounds); snapping repeats until the
        // stored box re-encodes to itself, the identity the collision validator checks.
        Point origin{};
        float scale{};
        std::array<std::array<std::int16_t, 2>, 3> packed{};
        std::vector<std::array<double, 6>> tried;
        for (;;)
        {
            double radius = 0;
            for (unsigned a = 0; a < 3; ++a)
            {
                origin[a] = static_cast<float>((low[a] + high[a]) * .5);
                radius = std::max({radius, std::abs(low[a] - origin[a]), std::abs(high[a] - origin[a])});
            }
            for (unsigned a = 0; a < 3; ++a)
            {
                const float edge1 = static_cast<float>(high[(a + 1) % 3] - low[(a + 1) % 3]);
                const float edge2 = static_cast<float>(high[(a + 2) % 3] - low[(a + 2) % 3]);
                const float cross = edge1 * edge2;
                const float length_squared = cross * cross;
                if (!(length_squared > 0) || !std::isfinite(length_squared))
                    throw std::runtime_error("The volume is too thin or too large for the game's collision box "
                                             "format. Fix: make it thicker, or split it into smaller volumes.");
            }
            const int exponent = std::max(-133, static_cast<int>(std::ceil(std::log2(radius / 32766.))));
            const double quantum = std::ldexp(1., exponent);
            scale = static_cast<float>(quantum / 65536.);
            if (!(scale > 0) || !std::isfinite(scale))
                throw std::runtime_error("The volume is too small for the game's collision box format. Fix: make "
                                         "it larger.");
            bool all_exact = true;
            auto next_low = low, next_high = high;
            for (unsigned a = 0; a < 3; ++a)
                for (unsigned end = 0; end < 2; ++end)
                {
                    const double value = end ? high[a] : low[a];
                    const double nearest = std::round((value - origin[a]) / quantum);
                    if (nearest < -32769 || nearest > 32768)
                        throw std::runtime_error("The volume is too large for one game collision box. Fix: split "
                                                 "it into smaller volumes.");
                    const int near = static_cast<int>(nearest);
                    bool exact = false, have = false;
                    int inward = 0;
                    double inward_value = 0;
                    for (int q = std::max(-32768, near - 2); q <= std::min(32767, near + 2); ++q)
                    {
                        const double stored = native_position(q, scale, origin[a]);
                        if (stored == value)
                        {
                            packed[a][end] = static_cast<std::int16_t>(q);
                            exact = true;
                            break;
                        }
                        // Nearest stored point on the inside: largest below the top, smallest above the bottom.
                        const bool inside = end ? stored < value : stored > value;
                        if (inside && (!have || (end ? stored > inward_value : stored < inward_value)))
                            have = true, inward = q, inward_value = stored;
                    }
                    if (exact)
                        continue;
                    if (!have)
                        throw std::runtime_error("The volume is too thin for the game's collision box format. Fix: "
                                                 "make it thicker.");
                    all_exact = false;
                    packed[a][end] = static_cast<std::int16_t>(inward);
                    (end ? next_high : next_low)[a] = inward_value;
                }
            if (all_exact)
                break;
            const std::array<double, 6> key{low[0], low[1], low[2], high[0], high[1], high[2]};
            if (std::find(tried.begin(), tried.end(), key) != tried.end())
                throw std::runtime_error("The volume's corners cannot be placed on the game's collision grid. Fix: "
                                         "move or resize it slightly (snap it to the grid).");
            tried.push_back(key);
            for (unsigned a = 0; a < 3; ++a)
                if (!(next_low[a] < next_high[a]))
                    throw std::runtime_error("The volume is too thin for the game's collision box format. Fix: make "
                                             "it thicker.");
            low = next_low;
            high = next_high;
        }
        bounds = {{low[0], low[1], low[2]}, {high[0], high[1], high[2]}};
        constexpr std::array<std::array<unsigned, 3>, 8> corners{
            {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, {0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}}};
        WaterCollisionLeaf staged;
        staged.bounds = bounds;
        staged.surface_property_index = surface;
        auto &bytes = staged.bytes;
        auto u8 = [&](unsigned v) {
            bytes.push_back(static_cast<std::uint8_t>(v));
        };
        auto u16 = [&](std::uint16_t v) {
            u8(v & 255);
            u8(v >> 8);
        };
        auto u32 = [&](std::uint32_t v) {
            u16(static_cast<std::uint16_t>(v));
            u16(static_cast<std::uint16_t>(v >> 16));
        };
        auto f32 = [&](float v) {
            u32(std::bit_cast<std::uint32_t>(v));
        };
        u8(8);
        u8(6);
        u8(1);
        u8(0);
        for (float v : origin)
            f32(v);
        f32(scale);
        for (auto corner : corners)
            for (unsigned a = 0; a < 3; ++a)
                u16(static_cast<std::uint16_t>(packed[a][corner[a]]));
        for (auto face : faces)
        {
            u8(face[0]);
            u8(face[1]);
            u8(face[2]);
        }
        while (bytes.size() % 4)
            u8(0);
        std::array<Triangle, 12> triangles{};
        unsigned next = 0;
        for (auto f : faces)
        {
            triangles[next++] = {{{f[0], f[1], f[2]}}, 3};
            triangles[next++] = {{{f[0], f[2], f[3]}}, 6};
        }
        for (auto &t : triangles)
        {
            const auto first = std::min_element(t.indices.begin(), t.indices.end());
            const unsigned shift = static_cast<unsigned>(first - t.indices.begin());
            std::rotate(t.indices.begin(), first, t.indices.end());
            t.mask = ((t.mask >> shift) | (t.mask << (3 - shift))) & 7;
        }
        std::sort(triangles.begin(), triangles.end(), [](auto &a, auto &b) { return a.indices < b.indices; });
        u32(surface | (11u << 12));
        unsigned previous = 0;
        for (auto t : triangles)
        {
            const auto [a, b, c] = t.indices;
            u32((a - previous) | ((b - a - 1) << 11) | ((c - a - 1) << 20) | (t.mask << 29));
            previous = a;
        }
        out = std::move(staged);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
