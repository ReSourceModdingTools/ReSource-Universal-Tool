// Independent literal type8 decoding and analytic inside/edge oracles.
#include "modules/ReBuild/map_water_compile.hpp"
#include <bit>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>

namespace rsr::map
{
namespace
{
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
void need(bool passed, const std::string &text)
{
    if (!passed)
        need(false, text.c_str());
}
unsigned u16(const std::vector<std::uint8_t> &b, std::size_t p)
{
    return unsigned(b.at(p)) | (unsigned(b.at(p + 1)) << 8);
}
std::uint32_t u32(const std::vector<std::uint8_t> &b, std::size_t p)
{
    return u16(b, p) | (std::uint32_t(u16(b, p + 2)) << 16);
}
float f32(const std::vector<std::uint8_t> &b, std::size_t p)
{
    return std::bit_cast<float>(u32(b, p));
}
}
void test_map_water_compile()
{
    WaterCollisionLeaf leaf;
    std::string error;
    need(compile_water_collision_box({{-64, -32, -16}, {64, 32, 8}}, 27, leaf, error), error);
    const auto &b = leaf.bytes;
    need(b.size() == 140 && b[0] == 8 && b[1] == 6 && b[2] == 1 && b[3] == 0, "Native convex prefix/length mismatch");
    need(leaf.contents == 0x20 && leaf.surface_property_index == 27, "Water identity lost");
    std::array<Vec3, 8> vertices{};
    for (unsigned i = 0; i < 8; ++i)
    {
        std::array<double, 3> xyz{};
        for (unsigned a = 0; a < 3; ++a)
        {
            int q = std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(u16(b, 20 + 6 * i + 2 * a)));
            volatile float local = static_cast<float>(q * 65536) * f32(b, 16);
            xyz[a] = local + f32(b, 4 + 4 * a);
        }
        vertices[i] = {xyz[0], xyz[1], xyz[2]};
    }
    std::set<std::array<double, 3>> actual;
    for (auto v : vertices)
        actual.insert({v.x, v.y, v.z});
    std::set<std::array<double, 3>> expected;
    for (double x : {-64., 64.})
        for (double y : {-32., 32.})
            for (double z : {-16., 8.})
                expected.insert({x, y, z});
    need(actual == expected, "Water box quantization moved a boundary");
    auto inside = [&](Vec3 p) {
        for (unsigned f = 0; f < 6; ++f)
        {
            auto a = vertices[b[68 + f * 3]], c = vertices[b[70 + f * 3]], v = vertices[b[69 + f * 3]];
            if (dot(cross(v - a, c - a), p - a) > 0)
                return false;
        }
        return true;
    };
    need(inside({0, 0, 0}) && inside({64, 32, 8}) && !inside({64.01, 0, 0}) && !inside({0, 0, 8.01}) &&
             !inside({0, 0, -16.01}),
         "Native representative planes do not enclose the analytic box");
    need((u32(b, 88) & 4095) == 27 && ((u32(b, 88) >> 12) & 15) == 11,
         "Inside-hit first batch surface/count incorrect");
    std::map<std::pair<unsigned, unsigned>, unsigned> edges;
    unsigned a = 0;
    for (unsigned i = 0; i < 12; ++i)
    {
        auto word = u32(b, 92 + i * 4);
        a += word & 2047;
        unsigned v = a + 1 + ((word >> 11) & 511), c = a + 1 + ((word >> 20) & 511);
        need(a < 8 && v < 8 && c < 8, "Triangle index outside local convex vertices");
        std::array<unsigned, 3> tri{a, v, c};
        auto normal = cross(vertices[v] - vertices[a], vertices[c] - vertices[a]);
        need(dot(normal, vertices[a] - Vec3{0, 0, -4}) > 0, "Convex surface triangle winding reversed");
        for (unsigned j = 0; j < 3; ++j)
            if (word & (1u << (29 + j)))
            {
                auto x = tri[j], y = tri[(j + 1) % 3];
                if (x > y)
                    std::swap(x, y);
                ++edges[{x, y}];
            }
    }
    need(edges.size() == 12, "Sweep edge masks include a diagonal or omit a boundary");
    for (auto [edge, count] : edges)
    {
        (void)edge;
        need(count == 2, "Each true box edge must belong to two faces");
    }
    const auto before = leaf.bytes;
    need(!compile_water_collision_box({{0, 0, 0}, {1, 1, 0}}, 0, leaf, error) && leaf.bytes == before,
         "Zero-volume failure modified output");
    need(!compile_water_collision_box({{0, 0, 0}, {1, 1, 1}}, 4096, leaf, error) && leaf.bytes == before,
         "Property index overflow accepted");
    {
        // Off-grid corners are snapped inward to the stored grid: the box stays inside its authored bounds and
        // shrinks by less than one grid step.
        WaterCollisionLeaf snapped;
        need(compile_water_collision_box({{0, 0, 0}, {.1, 1, 1}}, 1, snapped, error) && !snapped.bytes.empty() &&
                 snapped.bounds.minimum.x >= 0 && snapped.bounds.maximum.x <= .1 && snapped.bounds.maximum.x > .1 - 1e-4 &&
                 snapped.bounds.maximum.y <= 1 && snapped.bounds.maximum.z <= 1,
             "Non-float32 boundary was not snapped inside its authored box: " + error);
    }
    need(!compile_water_collision_box({{0, 0, 0}, {std::numeric_limits<double>::infinity(), 1, 1}}, 1, leaf, error) &&
             leaf.bytes == before,
         "Infinite boundary accepted");
    need(!compile_water_collision_box({{0, 0, 0}, {double(std::numeric_limits<float>::denorm_min()), 1, 1}}, 1, leaf,
                                      error) &&
             leaf.bytes == before,
         "Unrepresentable convex grid accepted");
}
}
