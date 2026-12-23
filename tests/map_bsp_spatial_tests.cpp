// Independent binary record and negative-case checks for the admitted profile.
#include "formats/map_bsp.hpp"
#include <bit>
#include <cmath>
#include <limits>
#include <stdexcept>
namespace rsr::map
{
namespace
{
using namespace bsp;
void need(bool okay, const char *why)
{
    if (!okay)
        throw std::runtime_error(why);
}
void need(bool okay, const std::string &why)
{
    if (!okay)
        throw std::runtime_error(why);
}
std::uint32_t word(const Lump &lump, std::size_t at)
{
    need(at + 4 <= lump.bytes.size(), "Missing spatial DWORD");
    return std::uint32_t(lump.bytes[at]) | (std::uint32_t(lump.bytes[at + 1]) << 8) |
           (std::uint32_t(lump.bytes[at + 2]) << 16) | (std::uint32_t(lump.bytes[at + 3]) << 24);
}
float number(const Lump &lump, std::size_t at)
{
    return std::bit_cast<float>(word(lump, at));
}
void put(std::vector<std::uint8_t> &b, std::size_t at, std::uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i)
        b[at + i] = std::uint8_t(value >> (i * 8));
}
Container image_for(std::size_t count)
{
    Container image;
    image.lumps[0x0e].bytes.resize(64);
    put(image.lumps[0x0e].bytes, 28, std::uint32_t(count));
    image.lumps[0x50].bytes.resize(count * 28);
    image.lumps[0].bytes = {1, 2, 3};
    image.lumps[0].version = 17;
    return image;
}
GeometryInfo geometry_for(std::size_t count)
{
    GeometryInfo g;
    g.world_bounds = {{-17.1, -13.7, -9.3}, {21.3, 25.9, 29.7}};
    for (std::size_t i = 0; i < count; ++i)
        g.meshes.push_back({{{-16.1, -12.7, -8.3}, {20.3, 24.9, 28.7}}, i, 1, 0});
    return g;
}
bool same(const Container &a, const Container &b)
{
    if (a.version != b.version || a.map_revision != b.map_revision || a.max_lump != b.max_lump)
        return false;
    for (std::size_t i = 0; i < 128; ++i)
        if (a.lumps[i].bytes != b.lumps[i].bytes || a.lumps[i].version != b.lumps[i].version ||
            a.lumps[i].four_cc != b.lumps[i].four_cc)
            return false;
    return true;
}
}
void test_map_bsp_spatial()
{
    using namespace bsp;
    std::string error;
    auto g = geometry_for(3);
    auto image = image_for(3), before = image;
    need(emit_single_cell_world(g, image, error), error);
    need(image.lumps[0x77].bytes.size() == 32 && image.lumps[0x79].bytes.size() == 96 &&
             image.lumps[0x78].bytes.size() == 12 && image.lumps[0x27].bytes.size() == 2,
         "Spatial record sizes differ from admitted Apex profile");
    need(word(image.lumps[0x77], 12) == 0x40000000 && word(image.lumps[0x77], 28) == 0x40000003 &&
             word(image.lumps[0x25], 0) == 3,
         "Visibility root metadata/total mismatch");
    need(image.lumps[0x27].bytes[0] == 255 && image.lumps[0x27].bytes[1] == 255, "Node fade sentinel mismatch");
    for (std::size_t i = 0; i < 3; ++i)
    {
        need(word(image.lumps[0x78], i * 4) == i, "Object reference is not exact render mesh ID");
        need(word(image.lumps[0x79], i * 32 + 12) == 0 && word(image.lumps[0x79], i * 32 + 28) == 0,
             "Reference bounds padding is not zero");
    }
    need(number(image.lumps[0x77], 0) <= g.world_bounds.minimum.x &&
             number(image.lumps[0x77], 16) >= g.world_bounds.maximum.x,
         "Root float rounding shrank enclosing bounds");
    need(number(image.lumps[0x79], 0) <= g.meshes[0].bounds.minimum.x &&
             number(image.lumps[0x79], 16) >= g.meshes[0].bounds.maximum.x,
         "Object float rounding shrank enclosing bounds");
    need(image.lumps[0x6a].bytes.size() == 8 && word(image.lumps[0x6a], 0) == 0xffffffff &&
             word(image.lumps[0x6a], 4) == 0,
         "Terminal cell BSP differs from retained source");
    need(image.lumps[0x6b].bytes == std::vector<std::uint8_t>({0, 0, 0, 0, 1, 0, 255, 255}),
         "Cell row differs from source-confirmed profile");
    auto &level = image.lumps[0x7b];
    need(level.bytes.size() == 36 && word(level, 0) == 3 && word(level, 4) == 3 && word(level, 8) == 3 &&
             word(level, 12) == 64 && word(level, 16) == 0 && number(level, 28) == -1 && word(level, 32) == 1,
         "LevelInfo type boundaries/prop alignment/sun/model count mismatch");
    for (std::size_t i = 0; i < 128; ++i)
        if (i != 0x25 && i != 0x27 && i != 0x6a && i != 0x6b && i != 0x77 && i != 0x78 && i != 0x79 && i != 0x7b)
            need(image.lumps[i].bytes == before.lumps[i].bytes && image.lumps[i].version == before.lumps[i].version &&
                     image.lumps[i].four_cc == before.lumps[i].four_cc,
                 "Spatial compiler modified an unowned lump");
    auto once = image;
    need(emit_single_cell_world(g, image, error) && same(image, once),
         "Spatial encoding is not deterministic/reentrant");
    auto reject = [&](GeometryInfo invalid, Container invalid_image) {
        auto saved = invalid_image;
        need(!emit_single_cell_world(invalid, invalid_image, error) && !error.empty() && same(saved, invalid_image),
             "Invalid spatial input accepted or partially published");
    };
    // Maps whose faces are all tool surfaces have no render meshes.
    auto empty_image = image_for(0);
    need(emit_single_cell_world(geometry_for(0), empty_image, error), error);
    reject(geometry_for(256), image_for(256));
    auto corrupt = g;
    corrupt.world_bounds.minimum.x = 100;
    reject(corrupt, image_for(3));
    corrupt = g;
    corrupt.meshes[0].bounds.maximum.z = 1000;
    reject(corrupt, image_for(3));
    corrupt = g;
    corrupt.meshes[0].bounds.minimum.x = std::numeric_limits<double>::quiet_NaN();
    reject(corrupt, image_for(3));
    corrupt = g;
    corrupt.meshes[0].triangle_count = 0;
    reject(corrupt, image_for(3));
    auto wrong = image_for(3);
    wrong.version = 46;
    reject(g, wrong);
    wrong = image_for(3);
    wrong.lumps[0x0e].bytes.resize(128);
    reject(g, wrong);
    wrong = image_for(3);
    put(wrong.lumps[0x0e].bytes, 24, 1);
    reject(g, wrong);
    wrong = image_for(3);
    wrong.lumps[0x50].bytes.pop_back();
    reject(g, wrong);
    wrong = image_for(3);
    wrong.lumps[0x6c].bytes = {0};
    reject(g, wrong);
    auto maximum = geometry_for(255);
    auto maximum_image = image_for(255);
    need(emit_single_cell_world(maximum, maximum_image, error) && word(maximum_image.lumps[0x77], 28) == 0x400000ff &&
             word(maximum_image.lumps[0x25], 0) == 255 && word(maximum_image.lumps[0x7b], 12) == 256,
         "255mesh boundary failed or truncates counts");
    // Planar terrain can have a zero-width axis without becoming an invalid AABB.
    auto plane = geometry_for(1);
    plane.world_bounds.minimum.z = plane.world_bounds.maximum.z = 0;
    plane.meshes[0].bounds.minimum.z = plane.meshes[0].bounds.maximum.z = 0;
    auto plane_image = image_for(1);
    need(emit_single_cell_world(plane, plane_image, error), error);
}
}
