// Original authored-room tests and independent native offset checks.
#include "modules/ReBuild/map_water_bsp_collision.hpp"
#include <algorithm>
#include <limits>
#include <stdexcept>
namespace rsr::map::bsp
{
namespace
{
using Bytes = std::vector<std::uint8_t>;
void need(bool good, const std::string &why)
{
    if (!good)
        throw std::runtime_error(why);
}
std::uint32_t word(const Bytes &b, std::size_t p)
{
    need(p + 4 <= b.size(), "Missing test DWORD");
    return std::uint32_t(b[p]) | std::uint32_t(b[p + 1]) << 8 | std::uint32_t(b[p + 2]) << 16 |
           std::uint32_t(b[p + 3]) << 24;
}
void put(Bytes &b, std::size_t p, std::uint32_t v)
{
    for (unsigned i = 0; i < 4; ++i)
        b.at(p + i) = std::uint8_t(v >> (i * 8));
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
Container room()
{
    Editor editor;
    editor.add_box({-144, -144, -16}, {144, 144, 0}, "concrete/room");
    editor.add_box({-144, -144, 256}, {144, 144, 272}, "concrete/room");
    editor.add_box({-144, -144, 0}, {-128, 144, 256}, "concrete/room");
    editor.add_box({128, -144, 0}, {144, 144, 256}, "concrete/room");
    editor.add_box({-128, -144, 0}, {128, -128, 256}, "concrete/room");
    editor.add_box({-128, 128, 0}, {128, 144, 256}, "concrete/room");
    editor.add_point_entity("info_player_start", {0, 0, 64});
    CompileOptions options;
    options.plan_lightmap_charts = false;
    auto scene = compile_scene(editor.document(), options);
    need(scene.success, "Authored room scene rejected");
    Container image;
    GeometryInfo info;
    std::string error;
    need(emit_geometry(scene, image, info, error), error);
    need(emit_single_cell_world(info, image, error), error);
    std::vector<EntitySidecar> sidecars;
    need(emit_entities(editor.document(), image, sidecars, error), error);
    need(validate_candidate(image, error), error);
    return image;
}
}
void test_map_water_bsp_collision()
{
    auto original = room(), mixed = original;
    std::string error;
    WaterBspCollisionInfo info;
    std::array<WaterBspCollisionBox, 2> boxes{
        {{{{-64, -64, 0}, {-16, 64, 16}}, 0, 0}, {{{16, -64, 0}, {64, 64, 32}}, 0, 0x42}}};
    need(append_water_bsp_collision(mixed, boxes, info, error), error);
    need(validate_mixed_water_collision(mixed, error), error);
    need(info.added_leaves == 2 && info.first_surface_property == 1 && info.added_nodes == 2 && !info.warnings.empty(),
         "Mixed append counts/warning mismatch");
    need(mixed.lumps[0x10].bytes.size() == 12 && word(mixed.lumps[0x10].bytes, 0) == 1 &&
             word(mixed.lumps[0x10].bytes, 4) == 32 && word(mixed.lumps[0x10].bytes, 8) == 33,
         "Native contents indices are not SOLID/WATER/union");
    auto &properties = mixed.lumps[0x11].bytes;
    need(properties.size() == 24 && properties[10] == 14 && properties[11] == 1 && properties[16] == 0x42 &&
             properties[18] == 14 && properties[19] == 1,
         "Water property stride/flags/catalogID/contents mismatch");
    need(word(properties, 12) == word(properties, 4) && word(properties, 20) == word(properties, 4),
         "Water name offset must reuse original admitted material row");
    auto &nodes = mixed.lumps[0x12].bytes;
    auto old_count = original.lumps[0x12].bytes.size() / 64;
    auto water_base = static_cast<std::uint32_t>(old_count + 1);
    need(word(nodes, 48) == ((1u << 8) | 2) && word(nodes, 52) == (water_base << 8) && word(nodes, 56) == 0 &&
             word(nodes, 60) == 0x11,
         "Native union metadata offsets/contents/child-type nibbles mismatch");
    bool relocated = false;
    for (std::size_t n = 0; n < old_count; ++n)
    {
        auto before = std::span<const std::uint8_t>(original.lumps[0x12].bytes).subspan(n * 64, 64);
        auto after = std::span<const std::uint8_t>(nodes).subspan((n + 1) * 64, 64);
        need(std::equal(before.begin(), before.begin() + 48, after.begin()), "Original packed solid bounds changed");
        auto c = word(original.lumps[0x12].bytes, n * 64 + 56), d = word(original.lumps[0x12].bytes, n * 64 + 60);
        std::array<unsigned, 4> t{c & 15, (c >> 4) & 15, d & 15, (d >> 4) & 15};
        for (unsigned slot = 0; slot < 4; ++slot)
        {
            auto old = word(original.lumps[0x12].bytes, n * 64 + 48 + slot * 4);
            auto expected = t[slot] == 0 ? old + 256 : old;
            need(word(nodes, (n + 1) * 64 + 48 + slot * 4) == expected,
                 "Solid internal node address not relocated in64-byte units, or leaf DWORD changed");
            relocated |= t[slot] == 0;
        }
    }
    need(relocated, "Room fixture must exercise internal solid-node relocation");
    auto &oldleaves = original.lumps[0x13].bytes;
    auto &leaves = mixed.lumps[0x13].bytes;
    need(leaves.size() == oldleaves.size() + 280 && std::equal(oldleaves.begin(), oldleaves.end(), leaves.begin()),
         "Original leaf prefix changed or water leaves not140 bytes each");
    auto water_at = std::size_t(water_base) * 64;
    need((word(nodes, water_at + 48) & 255) == 1 && (word(nodes, water_at + 56) & 255) == 0x88,
         "Water subtree must preserve native type8 nibbles and content index1");
    need((word(nodes, water_at + 48) >> 8) == oldleaves.size() / 4 &&
             (word(nodes, water_at + 52) >> 8) == oldleaves.size() / 4 + 35,
         "Convex leaf addresses must be DWORD offsets");
    for (std::size_t i = 0; i < 128; ++i)
        if (i != 0x10 && i != 0x11 && i != 0x12 && i != 0x13)
            need(mixed.lumps[i].bytes == original.lumps[i].bytes &&
                     mixed.lumps[i].version == original.lumps[i].version &&
                     mixed.lumps[i].four_cc == original.lumps[i].four_cc,
                 "Water append changed unrelated geometry/spatial/entity lump");
    auto deterministic = original;
    WaterBspCollisionInfo again;
    need(append_water_bsp_collision(deterministic, boxes, again, error) && same(deterministic, mixed),
         "Water append is not deterministic");
    auto corrupt = [&](Container image) {
        need(!validate_mixed_water_collision(image, error) && !error.empty(), "Corrupt mixed collision accepted");
    };
    auto bad = mixed;
    bad.lumps[0x12].bytes[48] = 0;
    corrupt(bad);
    bad = mixed;
    put(bad.lumps[0x12].bytes, 52, 1u << 8);
    corrupt(bad);
    bad = mixed;
    bad.lumps[0x11].bytes[10] = 0;
    corrupt(bad);
    bad = mixed;
    bad.lumps[0x13].bytes[oldleaves.size() + 68] = 255;
    corrupt(bad);
    bad = mixed;
    put(bad.lumps[0x12].bytes, water_at + 48, 0xffffff01);
    corrupt(bad);
    bad = mixed;
    bad.lumps[0x13].bytes.push_back(0);
    corrupt(bad);
    bad = mixed;
    bad.lumps[0x12].bytes[water_at + 56] = 0x44;
    corrupt(bad);
    unsigned rejections = 0;
    auto reject = [&](std::vector<WaterBspCollisionBox> invalid, Container image) {
        ++rejections;
        auto saved = image;
        WaterBspCollisionInfo untouched;
        untouched.added_nodes = 999;
        untouched.warnings = {"unchanged"};
        need(!append_water_bsp_collision(image, invalid, untouched, error) && !error.empty() && same(image, saved) &&
                 untouched.added_nodes == 999 && untouched.warnings == std::vector<std::string>{"unchanged"},
             "Invalid append " + std::to_string(rejections) + " partially published/changed diagnostics: " + error);
    };
    auto invalid = boxes[0];
    invalid.material_index = 1;
    reject({invalid}, original);
    invalid = boxes[0];
    invalid.bounds.maximum.x = 1000;
    reject({invalid}, original);
    invalid = boxes[0];
    invalid.bounds.minimum.z = invalid.bounds.maximum.z;
    reject({invalid}, original);
    invalid = boxes[0];
    invalid.bounds.minimum.x = std::numeric_limits<double>::quiet_NaN();
    reject({invalid}, original);
    {
        // Corners off the stored 16-bit grid snap inward (map_water_compile.hpp); the append still validates.
        auto off_grid = boxes[0];
        off_grid.bounds.minimum.x = -63.9;
        auto snapped = original;
        WaterBspCollisionInfo snapped_info;
        need(append_water_bsp_collision(snapped, std::vector<WaterBspCollisionBox>{off_grid}, snapped_info, error) && snapped_info.added_leaves == 1 &&
                 validate_mixed_water_collision(snapped, error),
             "Off-grid water corner was not snapped inward: " + error);
    }
    {
        // A map that already holds water takes more: its water stays as it is, below the new union root.
        auto again = mixed;
        WaterBspCollisionInfo again_info;
        need(append_water_bsp_collision(again, std::vector<WaterBspCollisionBox>{boxes[0]}, again_info, error) &&
                 again_info.added_leaves == 1 && validate_mixed_water_collision(again, error) &&
                 again.lumps[0x13].bytes.size() > mixed.lumps[0x13].bytes.size() &&
                 std::equal(mixed.lumps[0x13].bytes.begin(), mixed.lumps[0x13].bytes.end(),
                            again.lumps[0x13].bytes.begin()),
             "Second water append lost the first: " + error);
    }
    auto noop = original;
    WaterBspCollisionInfo empty_info;
    need(append_water_bsp_collision(noop, {}, empty_info, error) && same(noop, original) && empty_info.added_nodes == 0,
         "Empty append must be an admitted no-op");
    // The bounded maximum exercises recursive water nodes and property indices.
    std::vector<WaterBspCollisionBox> maximum(33, boxes[0]);
    auto many = original;
    need(append_water_bsp_collision(many, maximum, info, error) && info.added_leaves == 33 &&
             validate_mixed_water_collision(many, error),
         error);
}
}
