// Original source-aware native byte/filter regressions; no engine execution.
#include "formats/map_bsp.hpp"
#include "formats/map_baked_lighting.hpp"
#include "modules/ReBuild/map_water_document.hpp"
#include "modules/ReBuild/map_water_profile.hpp"
#include "modules/ReBuild/map_water_pipeline.hpp"
#include "modules/ReBuild/map_water_candidate_validate.hpp"
#include <algorithm>
#include <bit>
#include <functional>
#include <map>
#include <set>
#include <stdexcept>

namespace rsr::map
{
namespace
{
using Bytes = std::vector<std::uint8_t>;
void need(bool pass, const std::string &why)
{
    if (!pass)
        throw std::runtime_error(why);
}
std::uint32_t word(const Bytes &b, std::size_t p)
{
    need(p <= b.size() && b.size() - p >= 4, "Gameplay readback DWORD outside stream");
    return std::uint32_t(b[p]) | std::uint32_t(b[p + 1]) << 8 | std::uint32_t(b[p + 2]) << 16 |
           std::uint32_t(b[p + 3]) << 24;
}
void put(Bytes &b, std::size_t p, std::uint32_t value)
{
    for (unsigned j = 0; j < 4; ++j)
        b.at(p + j) = std::uint8_t(value >> (j * 8));
}
std::array<unsigned, 4> tags(const Bytes &b, std::size_t n)
{
    auto a = word(b, n * 64 + 56), c = word(b, n * 64 + 60);
    return {a & 15, (a >> 4) & 15, c & 15, (c >> 4) & 15};
}
using Key = std::array<std::uint32_t, 9>;
Key geometry_key(std::array<Vec3, 3> points)
{
    std::array<std::array<std::uint32_t, 3>, 3> keys;
    for (unsigned i = 0; i < 3; ++i)
    {
        auto bits = [](double v) {
            float f = float(v);
            return f == 0 ? 0u : std::bit_cast<std::uint32_t>(f);
        };
        keys[i] = {bits(points[i].x), bits(points[i].y), bits(points[i].z)};
    }
    std::sort(keys.begin(), keys.end());
    Key result;
    for (unsigned i = 0; i < 3; ++i)
        std::copy(keys[i].begin(), keys[i].end(), result.begin() + i * 3);
    return result;
}
Document fixture()
{
    Editor editor;
    for (unsigned i = 0; i < 4; ++i)
        editor.add_box({double(i * 128), 0, 0}, {double(i * 128 + 64), 64, 16}, "world/restricted_stone");
    auto d = editor.document();
    const GameplayContents flags[] = {GameplayContents::None, GameplayContents::NoGrapple, GameplayContents::NoClimb,
                                      GameplayContents::NoGrapple | GameplayContents::NoClimb};
    for (std::size_t i = 0; i < 4; ++i)
        for (auto &face : d.entities.front().brushes[i].faces)
            face.gameplay_contents = flags[i];
    return d;
}
struct Built
{
    CompileResult scene;
    bsp::Container image;
    bsp::GeometryInfo geometry;
};
Built build(const Document &d)
{
    Built b;
    CompileOptions options;
    options.plan_lightmap_charts = false;
    b.scene = compile_scene(d, options);
    need(b.scene.success, "Restricted collision fixture did not compile");
    std::string error;
    need(bsp::emit_geometry(b.scene, b.image, b.geometry, error) &&
             bsp::emit_single_cell_world(b.geometry, b.image, error),
         error);
    std::vector<bsp::EntitySidecar> sidecars;
    WaterDocumentInput water;
    need(collect_water_volumes(d, water, error) && bsp::emit_entities(water.solid_document, b.image, sidecars, error) &&
             bsp::validate_candidate(b.image, error),
         error);
    return b;
}
}
void test_map_gameplay_collision()
{
    auto document = fixture();
    auto built = build(document);
    std::string error;
    const auto &image = built.image;
    const auto &table = image.lumps[0x10].bytes;
    const auto &properties = image.lumps[0x11].bytes;
    const auto &nodes = image.lumps[0x12].bytes;
    const auto &leaves = image.lumps[0x13].bytes;
    std::set<std::uint32_t> masks;
    for (std::size_t p = 0; p < table.size(); p += 4)
        masks.insert(word(table, p));
    need(masks == std::set<std::uint32_t>({1, 0x801, 0x100001, 0x100801}),
         "Native collision contents table lost a declared restriction combination");
    need(properties.size() == 32 && properties[3] == 0,
         "Native properties did not deduplicate material plus contents independently of render material");
    std::map<Key, std::uint32_t> expected;
    for (const auto &tri : built.scene.world_triangles)
        expected.emplace(geometry_key({tri.vertices[0].position, tri.vertices[1].position, tri.vertices[2].position}),
                         1u | gameplay_contents_bits(tri.gameplay_contents));
    std::set<std::uint32_t> seen;
    auto position = [&](std::uint64_t reference) {
        auto offset = (word(image.lumps[0xe].bytes, 40) + reference) * 12;
        const auto &data = image.lumps[3].bytes;
        return Vec3{std::bit_cast<float>(word(data, offset)), std::bit_cast<float>(word(data, offset + 4)),
                    std::bit_cast<float>(word(data, offset + 8))};
    };
    std::function<void(std::uint32_t)> inspect = [&](std::uint32_t n) {
        auto types = tags(nodes, n);
        auto mask = word(table, std::size_t(word(nodes, n * 64 + 48) & 255) * 4);
        for (unsigned slot = 0; slot < 4; ++slot)
        {
            auto address = word(nodes, n * 64 + 48 + slot * 4) >> 8;
            if (types[slot] == 0)
            {
                inspect(address);
                continue;
            }
            if (types[slot] == 1)
                continue;
            need(types[slot] == 4 && seen.insert(address).second, "Unexpected restriction leaf type or reused leaf");
            auto header = word(leaves, std::size_t(address) * 4);
            auto surface = header & 4095;
            need(std::size_t(surface) * 8 + 8 <= properties.size(),
                 "Restriction surface ID outside actual property table");
            auto leaf_mask = word(table, std::size_t(properties[surface * 8 + 3]) * 4);
            need(leaf_mask == mask, "Direct leaf is not protected by a homogeneous native node-entry mask");
            std::uint64_t running = std::uint64_t(header >> 16) * 1024;
            for (unsigned j = 0; j < ((header >> 12) & 15) + 1; ++j)
            {
                auto w = word(leaves, (std::size_t(address) + 1 + j) * 4);
                running += w & 2047;
                auto key = geometry_key({position(running), position(running + 1 + ((w >> 11) & 511)),
                                         position(running + 1 + ((w >> 20) & 511))});
                auto found = expected.find(key);
                need(found != expected.end() && found->second == leaf_mask,
                     "Restricted leaf geometry no longer carries its authored per-face contents");
                expected.erase(found);
            }
        }
    };
    inspect(0);
    need(expected.empty(), "Restricted source triangles were omitted");
    // Mirror only the measured native node-entry mask filter, not engine trace
    // geometry. A union-only parent must not expose unrelated direct leaves.
    auto admitted = [&](std::uint32_t query) {
        std::size_t count = 0;
        std::function<void(std::uint32_t)> walk = [&](std::uint32_t n) {
            if (!(word(table, std::size_t(word(nodes, n * 64 + 48) & 255) * 4) & query))
                return;
            auto types = tags(nodes, n);
            for (unsigned s = 0; s < 4; ++s)
            {
                auto child = word(nodes, n * 64 + 48 + s * 4) >> 8;
                if (types[s] == 0)
                    walk(child);
                else if (types[s] == 4)
                    count += ((word(leaves, std::size_t(child) * 4) >> 12) & 15) + 1;
            }
        };
        walk(0);
        return count;
    };
    need(admitted(1) == 48 && admitted(0x800) == 24 && admitted(0x100000) == 24 && admitted(0x200000) == 0,
         "Native node-entry filtering admitted unrelated restricted faces");
    auto bad = image;
    bad.lumps[0x11].bytes[3] = 255;
    need(!bsp::validate_candidate(bad, error), "Out-of-range property contents byte accepted");
    bad = image;
    bad.lumps[0x12].bytes[48] = 0;
    need(!bsp::validate_candidate(bad, error), "Lost subtree contents union accepted");
    bool removed_guard = false;
    bad = image;
    for (std::size_t n = 0; n < nodes.size() / 64 && !removed_guard; ++n)
    {
        auto types = tags(nodes, n);
        auto mask = word(table, std::size_t(word(nodes, n * 64 + 48) & 255) * 4);
        for (unsigned slot = 0; slot < 4; ++slot)
            if (types[slot] == 0)
            {
                auto child = word(nodes, n * 64 + 48 + slot * 4) >> 8;
                auto childtags = tags(nodes, child);
                auto childmask = word(table, std::size_t(word(nodes, child * 64 + 48) & 255) * 4);
                if (childtags == std::array<unsigned, 4>{4, 1, 1, 1} && childmask != mask)
                {
                    auto leaf = word(nodes, child * 64 + 48) >> 8;
                    auto at = n * 64 + 48 + slot * 4;
                    put(bad.lumps[0x12].bytes, at, (word(nodes, at) & 255) | (leaf << 8));
                    auto tag = n * 64 + 56 + (slot / 2) * 4;
                    auto shift = (slot % 2) * 4;
                    put(bad.lumps[0x12].bytes, tag,
                        (word(bad.lumps[0x12].bytes, tag) & ~(15u << shift)) | (4u << shift));
                    removed_guard = true;
                    break;
                }
            }
    }
    need(removed_guard, "No homogeneous guard node in the fixture");
    need(!bsp::validate_candidate(bad, error), "Independent validator accepted a removed homogeneous guard node");
    need(error.find("contents differ from its gate") != std::string::npos, "Removed guard node was refused for another reason: " + error);
    bad = image;
    bad.lumps[0x10].bytes.resize(257 * 4);
    need(!bsp::validate_candidate(bad, error), "Contents table overflowing native byte index accepted");
    auto invalid = built.scene;
    invalid.world_triangles.front().gameplay_contents = static_cast<GameplayContents>(2);
    bsp::Container untouched = image;
    bsp::GeometryInfo sentinel;
    sentinel.render_vertices = 999;
    need(!bsp::emit_geometry(invalid, untouched, sentinel, error) && untouched.lumps[0x13].bytes == leaves &&
             sentinel.render_vertices == 999,
         "Unknown restriction bits partially published native collision");
    auto excess = built.scene;
    excess.materials.clear();
    excess.world_triangles.clear();
    auto sample = built.scene.world_triangles.front();
    for (std::uint32_t i = 0; i < 2048; ++i)
    {
        excess.materials.push_back({"world/restriction_slot_" + std::to_string(i), 256, 256});
        sample.material = i;
        sample.object = i + 1;
        sample.gameplay_contents = GameplayContents::NoGrapple;
        excess.world_triangles.push_back(sample);
    }
    sample.material = 0;
    sample.object = 3000;
    sample.gameplay_contents = GameplayContents::NoClimb;
    excess.world_triangles.push_back(sample);
    need(!bsp::emit_geometry(excess, untouched, sentinel, error) && error.find("12-bit") != std::string::npos &&
             untouched.lumps[0x13].bytes == leaves && sentinel.render_vertices == 999,
         "Native collision property header overflow was truncated or partially published");
    // Restricted SOLID leaves coexist with independent WATER table/property
    // suffixes and survive complete-profile dry-projection validation.
    ObjectId water{};
    need(make_water_volume(document, {{8, 8, 0}, {24, 24, 8}}, "world/water/water_dirty_01_depth_blend", water, error),
         error);
    auto wet = build(document);
    S3WaterProfileBindings bindings;
    WaterPipelineInfo water_info;
    need(make_s3_depth_blend_water_profile(wet.scene, bindings, error) &&
             compile_water_pipeline(wet.scene, wet.geometry, wet.image, bindings.meshes, bindings.opaque_row_words,
                                    water_info, error),
         error);
    auto water_valid = bsp::validate_complete_water_candidate(wet.image, error);
    need(water_valid, "Restricted water readback: " + error);
    need(water_info.collision.first_surface_property == 5, "Water property suffix overwrote restricted solid rows");
    BakedLightingOptions lighting;
    lighting.workers = 1;
    lighting.luxel_size = 64;
    bsp::Container baked;
    bsp::GeometryInfo baked_geometry;
    BakedLightingInfo lighting_info;
    auto baked_ok =
        bake_native_lighting(wet.scene, wet.image, wet.geometry, baked, baked_geometry, lighting_info, error, lighting);
    need(baked_ok, "Restricted bake: " + error);
    auto baked_valid = validate_baked_candidate(baked, error);
    need(baked_valid, "Restricted baked readback: " + error);
    need(baked.lumps[0x10].bytes == wet.image.lumps[0x10].bytes &&
             baked.lumps[0x11].bytes == wet.image.lumps[0x11].bytes &&
             baked.lumps[0x12].bytes == wet.image.lumps[0x12].bytes,
         "Baked lighting changed gameplay collision contents/properties/guards");
}
}
