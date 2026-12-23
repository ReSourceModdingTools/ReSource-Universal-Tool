// Independent literal portal, visibility root and native reference checks.
#include "modules/ReBuild/map_water_spatial.hpp"
#include <bit>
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
unsigned word16(const std::vector<std::uint8_t> &b, std::size_t p)
{
    return b.at(p) | (unsigned(b.at(p + 1)) << 8);
}
std::uint32_t word32(const std::vector<std::uint8_t> &b, std::size_t p)
{
    return word16(b, p) | (std::uint32_t(word16(b, p + 2)) << 16);
}
Vec3 point(const std::vector<std::uint8_t> &b, std::size_t p)
{
    return {std::bit_cast<float>(word32(b, p)), std::bit_cast<float>(word32(b, p + 4)),
            std::bit_cast<float>(word32(b, p + 8))};
}
}
void test_map_water_spatial()
{
    WaterPartition p;
    WaterPortalEncoding encoded;
    std::string error;
    CompileBounds world{{-100, -100, -100}, {100, 100, 100}};
    // Portal encoding fixture: a 27-cell grid cut at one interior box (sky and other cell producers).
    std::array<CompileBounds, 1> boxes{{{{-20, -30, -40}, {40, 50, 60}}}};
    need(partition_axis_cells(world, boxes, p, error), error);
    bsp::GeometryInfo geometry;
    geometry.world_bounds = world;
    geometry.meshes.push_back({world, 0, 12, 0});
    need(encode_water_spatial(p, geometry, encoded, error), error);
    // 4 cut coordinates per axis: portals touch every grid point except the 8 outer corners (after dummy vertex 0) and
    // every grid line except the 4 outer ones per axis. Two rows share each polygon.
    constexpr unsigned vertex_count = 1 + 4 * 4 * 4 - 8, edge_count = 3 * (4 * 4 - 4), polygon_count = 54;
    need(encoded.directed_portals == 2 * polygon_count && encoded.edges == edge_count,
         "Portal pairing/edge count incorrect");
    auto &lumps = encoded.lumps;
    need(lumps[0x6b].bytes.size() == 27 * 8 && lumps[0x6c].bytes.size() == 108 * 12 &&
             lumps[0x6d].bytes.size() == vertex_count * 12 && lumps[0x6f].bytes.size() == vertex_count * 16 &&
             lumps[0x6e].bytes.size() == edge_count * 4 && lumps[0x70].bytes.size() == polygon_count * 4 * 2 &&
             lumps[0x71].bytes.size() == polygon_count * 4 * 2 && lumps[0x74].bytes.size() == edge_count * 8,
         "Native portal component lengths incorrect");
    std::set<std::pair<unsigned, unsigned>> directed;
    for (unsigned cell = 0; cell < 27; ++cell)
    {
        auto &cells = lumps[0x6b].bytes;
        unsigned count = word16(cells, cell * 8), first = word16(cells, cell * 8 + 2);
        need(word16(cells, cell * 8 + 4) == world_cell_flags && word16(cells, cell * 8 + 6) == 0xffff,
             "Cell flags/water identity incorrect");
        for (unsigned j = 0; j < count; ++j)
        {
            auto at = (first + j) * 12;
            auto &portal = lumps[0x6c].bytes;
            need(portal.at(at) <= 1 && portal.at(at + 1) == 0 && portal.at(at + 2) == 4,
                 "Interior rectangular portal flags incorrect");
            unsigned target = word16(portal, at + 6), ref = word16(portal, at + 4);
            need(target < 27 && target != cell && directed.emplace(cell, target).second,
                 "Directed portal target invalid");
            auto plane = std::size_t(word32(portal, at + 8)) * 16;
            auto normal = point(lumps[1].bytes, plane);
            auto center = (p.cells[cell].bounds.minimum + p.cells[cell].bounds.maximum) * .5;
            auto distance = std::bit_cast<float>(word32(lumps[1].bytes, plane + 12));
            need((dot(normal, center) - distance) * (portal.at(at) ? -1 : 1) > 0,
                 "Portal side does not match its cell");
            auto a = point(lumps[0x6d].bytes, word16(lumps[0x70].bytes, ref * 2) * 12),
                 b = point(lumps[0x6d].bytes, word16(lumps[0x70].bytes, (ref + 1) * 2) * 12),
                 c = point(lumps[0x6d].bytes, word16(lumps[0x70].bytes, (ref + 2) * 2) * 12);
            need(dot(cross(b - a, c - a), normal) > 0, "Portal polygon must be counterclockwise about its plane normal");
            for (unsigned k = 0; k < 4; ++k)
            {
                // Lump 0x71 names the edge that arrives at the corner, bit 0 set when it runs the other way.
                const auto edge = word16(lumps[0x71].bytes, (ref + k) * 2);
                need((edge >> 1) < edge_count, "Portal edge reference outside table");
                const auto from = point(lumps[0x6d].bytes, word16(lumps[0x70].bytes, (ref + (k + 3) % 4) * 2) * 12),
                           to = point(lumps[0x6d].bytes, word16(lumps[0x70].bytes, (ref + k) * 2) * 12),
                           start = point(lumps[0x6d].bytes, word16(lumps[0x6e].bytes, (edge >> 1) * 4) * 12),
                           end = point(lumps[0x6d].bytes, word16(lumps[0x6e].bytes, (edge >> 1) * 4 + 2) * 12);
                need(length(cross(to - from, end - start)) == 0 && length(cross(to - start, end - start)) == 0 &&
                         dot(to - from, end - start) * (edge & 1 ? -1 : 1) > 0,
                     "Portal edge does not run along the side that arrives at its corner");
            }
        }
    }
    for (auto [from, to] : directed)
        need(directed.contains({to, from}), "Portal adjacency lacks reverse direction");
    need(lumps[0x77].bytes.size() == 27 * 32 && lumps[0x25].bytes.size() == 27 * 4 &&
             lumps[0x27].bytes.size() == 27 * 2 && lumps[0x78].bytes.size() == 27 * 4,
         "Native per-cell visibility component counts incorrect");
    for (unsigned i = 0; i < 27; ++i)
    {
        auto object = word32(lumps[0x77].bytes, i * 32 + 28);
        need((object & 255) == 1 && ((object >> 8) & 0x3fffff) == i && word32(lumps[0x25].bytes, i * 4) == 1 &&
                 word16(lumps[0x27].bytes, i * 2) == 65535,
             "Visibility offsets/subtree totals/per-node fades incorrect");
    }
    for (unsigned edge = 0; edge < edge_count; ++edge)
    {
        auto header = std::size_t(edge) * 8;
        auto start = word32(lumps[0x74].bytes, header), count = word32(lumps[0x74].bytes, header + 4);
        need(count > 0 && (std::size_t(start) + count) * 16 <= lumps[0x72].bytes.size(),
             "Intersection block count/range invalid");
        unsigned hits = 0;
        for (unsigned k = 0; k < count * 8; ++k)
        {
            auto e = word16(lumps[0x72].bytes, start * 16 + k * 2),
                 vertex = word16(lumps[0x73].bytes, start * 16 + k * 2);
            need(e == 65535 || (e < edge_count && e != edge), "Intersection edge outside table");
            need(e == 65535 ? vertex == 65535 : vertex && vertex < vertex_count, "Intersection vertex outside table");
            hits += e != 65535;
        }
        need(hits && count == (hits + 7) / 8, "Intersections must fill 8 lanes per row");
    }
    // Signed zero has no spatial meaning. Canonical and reversed native draw
    // orders can encounter different zero signs first while deriving bounds.
    auto positive = geometry;
    positive.meshes[0].bounds = {{0., 0., 0.}, {64, 64, 16}};
    auto negative = positive;
    negative.meshes[0].bounds.minimum = {-0., -0., -0.};
    WaterPortalEncoding plus, minus;
    need(encode_water_spatial(p, positive, plus, error) && encode_water_spatial(p, negative, minus, error), error);
    for (std::size_t id = 0; id < 128; ++id)
        need(plus.lumps[id].bytes == minus.lumps[id].bytes,
             "Water spatial bounds depend on zero sign or traversal order");
    auto distinct = positive;
    distinct.meshes[0].bounds.minimum.x = .125;
    WaterPortalEncoding changed;
    need(encode_water_spatial(p, distinct, changed, error) && changed.lumps[0x79].bytes != plus.lumps[0x79].bytes,
         "Water spatial zero normalization erased real nonzero bounds differences");
    auto old = encoded.lumps[0x77].bytes;
    need(!encode_water_spatial(p, geometry, encoded, error, 128) && encoded.lumps[0x77].bytes == old,
         "Portal budget failure changed output");
    auto malformed = p;
    malformed.portals[0].bounds.minimum.x += 1;
    need(!encode_water_spatial(malformed, geometry, encoded, error) && encoded.lumps[0x77].bytes == old,
         "Malformed portal face accepted");
    malformed = p;
    for (unsigned i = 4; i < 8; ++i)
        malformed.cell_bsp_nodes[i] = 0;
    need(!encode_water_spatial(malformed, geometry, encoded, error) && encoded.lumps[0x77].bytes == old,
         "Cyclic BSP child accepted");
    auto too_many = geometry;
    too_many.meshes.resize(256, geometry.meshes[0]);
    {
        // More meshes than one u8 leaf count: the cell root becomes an interior node over child leaves, so all
        // 256 objects are listed and the node lump grows past the single-leaf encoding.
        WaterPortalEncoding wide;
        need(encode_water_spatial(p, too_many, wide, error), "Cell over the u8 leaf count was not split: " + error);
        need(wide.lumps[0x77].bytes.size() > old.size() && wide.lumps[0x78].bytes.size() >= 256 * 4,
             "Cell over the u8 leaf count lost objects or its child leaves");
    }
    bsp::Container image;
    image.lumps[0x0e].bytes.resize(64);
    image.lumps[0x50].bytes.resize(28);
    image.lumps[0x7b].bytes.resize(36);
    image.lumps[1].bytes.resize(16);
    image.lumps[0x24].bytes = {1, 2, 3};
    image.lumps[0x55].bytes = {42};
    need(emit_water_spatial(p, geometry, image, error), error);
    need(image.lumps[0x24].bytes == std::vector<std::uint8_t>({1, 2, 3}) &&
             image.lumps[0x55].bytes == std::vector<std::uint8_t>({42}),
         "Spatial publication changed unowned records");
    need(word32(image.lumps[0x6a].bytes, 0) == word32(p.cell_bsp_nodes, 0) + 1 &&
             word32(image.lumps[0x6c].bytes, 8) == word32(lumps[0x6c].bytes, 8) + 1,
         "Local plane relocation missing");
    auto before = image.lumps[1].bytes;
    need(!emit_water_spatial(p, geometry, image, error, 64) && image.lumps[1].bytes == before,
         "Failed spatial publication changed image");
    {
        // Lump 0x27: the engine skips a node with its whole subtree by this word, so a stored word may be larger than
        // the least one, never smaller, and no node may fade before a child. One root over more references than a
        // leaf holds gives a node with children.
        std::vector<CellVisibilityRoot> roots(1);
        roots[0].bounds = {{-100, -100, -100}, {100, 100, 100}};
        for (std::uint32_t n = 0; n < 300; ++n)
        {
            const double x = -90 + n * .5;
            roots[0].references.push_back({n, {{x, -10, -10}, {x + 1, 10, 10}}, 500.});
        }
        std::array<bsp::Lump, 128> least;
        need(encode_cell_visibility(roots, least, error), error);
        const auto fade = [](const std::array<bsp::Lump, 128> &l, std::size_t node) {
            return word16(l[0x27].bytes, node * 2);
        };
        const auto with = [&](std::size_t node, unsigned value) {
            auto stored = least;
            stored[0x27].bytes.at(node * 2) = std::uint8_t(value);
            stored[0x27].bytes.at(node * 2 + 1) = std::uint8_t(value >> 8);
            return stored;
        };
        need(least[0x77].bytes.size() == 3 * 32 && (word32(least[0x77].bytes, 12) & 0x3fffffffu) == (1u << 8 | 2u) &&
                 fade(least, 1) > 0 && fade(least, 1) < fade(least, 0) && fade(least, 0) < 0xfffe,
             "Visibility fade fixture is not a root over 2 leaves that fade before it");
        need(validate_visibility_fades(least, least, error) &&
                 validate_visibility_fades(with(1, fade(least, 0)), least, error) &&
                 validate_visibility_fades(with(0, 0xffff), least, error),
             "Visibility fade equal to or larger than its rule was refused: " + error);
        need(!validate_visibility_fades(with(1, fade(least, 0) + 1), least, error) &&
                 error == "Visibility node fades before its child",
             "Visibility node that fades before its child was accepted");
        need(!validate_visibility_fades(with(0, fade(least, 0) - 1), least, error) &&
                 error == "Visibility node fades before its objects",
             "Visibility node that fades before its objects was accepted");
        need(!validate_visibility_fades(with(1, fade(least, 1) - 1), least, error) &&
                 error == "Visibility node fades before its objects",
             "Visibility leaf that fades before its objects was accepted");
    }
}
}
