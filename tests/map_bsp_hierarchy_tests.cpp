#include "modules/ReBuild/map_bsp_hierarchy.hpp"
#include "formats/map_static_props.hpp"
#include "modules/ReBuild/rb_compile_lumps_s3.hpp"
#include <bit>
#include <stdexcept>
#include <string>
namespace rsr::map::bsp
{
namespace
{
void check(bool pass, const char *why)
{
    if (!pass)
        throw std::runtime_error(why);
}
void put(std::vector<std::uint8_t> &b, std::size_t p, std::uint32_t n)
{
    for (unsigned k = 0; k < 4; ++k)
        b.at(p + k) = std::uint8_t(n >> (k * 8));
}
bool same(const Container &a, const Container &b)
{
    for (unsigned n = 0; n < 128; ++n)
        if (a.lumps[n].bytes != b.lumps[n].bytes || a.lumps[n].version != b.lumps[n].version ||
            a.lumps[n].four_cc != b.lumps[n].four_cc)
            return false;
    return true;
}
}
void test_map_bsp_hierarchy()
{
    Editor editor;
    for (unsigned i = 0; i < 43; ++i)
        editor.add_box({double(i * 128), 0, -16}, {double(i * 128 + 64), 64, 0}, "world/fixture_floor");
    CompileOptions compile;
    compile.plan_lightmap_charts = false;
    auto scene = compile_scene(editor.document(), compile);
    check(scene.success, "Hierarchy fixture compilation");
    Container image;
    GeometryInfo geometry;
    GeometryOptions options;
    options.max_render_triangles_per_mesh = 1;
    std::string error;
    check(emit_geometry(scene, image, geometry, error, options), error.c_str());
    check(geometry.meshes.size() >= 513, "Hierarchy fixture failed to exceed leaf capacity");
    std::vector<EntitySidecar> sidecars;
    check(emit_entities(editor.document(), image, sidecars, error), error.c_str());
    const auto original = image;
    check(emit_hierarchical_single_cell_world(geometry, {}, image, error), error.c_str());
    GeometryInfo measured;
    check(validate_candidate_geometry(image, measured, error) && measured.meshes.size() == geometry.meshes.size(),
          error.c_str());
    check(validate_hierarchical_candidate(image, error) && validate_authored_candidate(image, error), error.c_str());
    // The general candidate validator checks a hierarchy in the profile it was written in.
    check(validate_candidate(image, error), "Candidate validator rejected a valid hierarchy profile");
    auto again = original;
    check(emit_single_cell_world(geometry, again, error) && same(again, image), "Hierarchy output nondeterministic");
    for (unsigned n = 0; n < 128; ++n)
    {
        const bool owned =
            n == 0x25 || n == 0x27 || n == 0x6a || n == 0x6b || n == 0x77 || n == 0x78 || n == 0x79 || n == 0x7b;
        if (!owned)
            check(image.lumps[n].bytes == original.lumps[n].bytes,
                  "Hierarchy modified geometry, collision or entity streams");
    }
    // The engine ignores the header revision.
    auto revised = original;
    ++revised.map_revision;
    check(emit_hierarchical_single_cell_world(geometry, {}, revised, error) &&
              revised.lumps[0x77].bytes == image.lumps[0x77].bytes,
          "Hierarchy depends on the header revision");
    // A brush model keeps its meshes out of the cells and counts in LevelInfo, a bounds-only row does not.
    auto brush = original;
    auto &rows = brush.lumps[0x0e].bytes;
    const auto world_meshes = std::uint32_t(geometry.meshes.size());
    rows.resize(3 * 64);
    put(rows, 64 + 24, world_meshes);
    put(rows, 64 + 28, 1);
    put(rows, 128 + 24, world_meshes + 1);
    auto &mesh_rows = brush.lumps[0x50].bytes;
    const std::vector<std::uint8_t> extra(mesh_rows.begin(), mesh_rows.begin() + 28);
    mesh_rows.insert(mesh_rows.end(), extra.begin(), extra.end());
    auto gap = brush;
    check(emit_hierarchical_single_cell_world(geometry, {}, brush, error) &&
              validate_hierarchical_world_visibility(geometry, brush, error),
          error.c_str());
    check(brush.lumps[0x78].bytes == image.lumps[0x78].bytes && brush.lumps[0x7b].bytes.at(32) == 2,
          "Hierarchy listed a brush model mesh or miscounted models with data");
    put(gap.lumps[0x0e].bytes, 64 + 24, 0);
    check(!emit_hierarchical_single_cell_world(geometry, {}, gap, error),
          "Hierarchy accepted a brush model that owns world meshes");
    // Every fixture mesh has 1 triangle, so each render index list is padded. Shadow lists are not.
    const s3_lumps::World shadow(image);
    const auto shadow_indices = shadow.payload(image, 0x7e);
    check(shadow.corners == geometry.render_vertices && shadow_indices.size() == shadow.corners * 2 &&
              image.lumps[0x4f].bytes.size() == shadow_indices.size() * 2,
          "Shadow index list kept the render padding");
    for (std::size_t mesh = 0; mesh < geometry.meshes.size(); ++mesh)
        check(std::equal(shadow_indices.begin() + std::ptrdiff_t(mesh * 6),
                         shadow_indices.begin() + std::ptrdiff_t(mesh * 6 + 6),
                         image.lumps[0x4f].bytes.begin() + std::ptrdiff_t(mesh * 12)),
              "Shadow indices differ from their render mesh");
    HierarchicalVisibilityOptions categorized;
    categorized.render_boundaries = std::array<std::uint32_t, 3>{100, 200, std::uint32_t(geometry.meshes.size() - 6)};
    auto categories = original;
    if (!emit_hierarchical_single_cell_world(geometry, {}, categories, error, categorized))
        throw std::runtime_error(error);
    check(categories.lumps[0x78].bytes.size() == (*categorized.render_boundaries)[2] * 4 &&
              validate_hierarchical_world_visibility(
                  geometry, categories, error, StaticPropFormatPolicy::opaque_authored, categorized.render_boundaries),
          "Category profile included special draw tail in ordinary visibility");
    check(!validate_hierarchical_world_visibility(geometry, categories, error),
          "Opaque default silently accepted explicit renderer intervals");
    auto bad_category = categories;
    put(bad_category.lumps[0x78].bytes, 0, std::uint32_t(geometry.meshes.size() - 1));
    check(!validate_hierarchical_world_visibility(
              geometry, bad_category, error, StaticPropFormatPolicy::opaque_authored, categorized.render_boundaries),
          "Special draw tail was accepted as an ordinary cell reference");
    auto reject = [&](auto mutation) {
        auto bad = image;
        mutation(bad);
        check(!validate_hierarchical_candidate(bad, error) && !error.empty(),
              "Corrupt hierarchical candidate accepted");
    };
    reject([](auto &b) { put(b.lumps[0x77].bytes, 12, 0x40000004); });
    reject([](auto &b) { put(b.lumps[0x25].bytes, 0, 1); });
    reject([](auto &b) {
        put(b.lumps[0x78].bytes, 4, 0);
        put(b.lumps[0x78].bytes, 0, 0);
    });
    reject([](auto &b) { b.lumps[0x27].bytes[0] = 0; });
    reject([](auto &b) { b.lumps[0x77].bytes.resize(b.lumps[0x77].bytes.size() + 32); });
    HierarchicalVisibilityOptions constrained;
    constrained.max_nodes = 1;
    auto failed = original;
    check(!emit_hierarchical_single_cell_world(geometry, {}, failed, error, constrained) && same(failed, original),
          "Hierarchy node budget failure mutated output");
    constrained = {};
    constrained.max_bytes = 16;
    check(!emit_hierarchical_single_cell_world(geometry, {}, failed, error, constrained) && same(failed, original),
          "Hierarchy byte budget failure mutated output");
    constrained = {};
    constrained.leaf_objects = 256;
    check(!emit_hierarchical_single_cell_world(geometry, {}, failed, error, constrained) && same(failed, original),
          "Hierarchy accepted overflowing leaf count");
    StaticPropDictionary many;
    many.models = {"mdl/private/hierarchy_fixture.rmdl"};
    for (unsigned n = 0; n < 5000; ++n)
    {
        StaticPropInstance prop;
        prop.entity = n + 1;
        prop.model = many.models[0];
        prop.origin = {double(n % 100) * 32, double(n / 100) * 32, 32};
        prop.lighting_origin = prop.origin;
        many.instances.push_back(prop);
    }
    std::vector<std::uint8_t> encoded;
    check(encode_static_prop_dictionary(many, encoded, error), error.c_str());
    StaticPropDictionary parsed;
    check(validate_static_prop_dictionary(encoded, parsed, error) && parsed.instances.size() == 5000,
          "More than4096 native static props did not roundtrip");
    StaticPropModelBounds model{many.models[0], {{-8, -8, -8}, {8, 8, 8}}, 1};
    auto populated = original;
    check(emit_single_cell_world(geometry, populated, error) &&
              emit_static_prop_visibility(many, std::span(&model, 1), geometry, populated, error) &&
              validate_authored_candidate(populated, error),
          error.c_str());
    check(populated.lumps[0x23].bytes == encoded,
          "Hierarchical static-prop dictionary was altered or instances dropped");
    auto absent = original;
    check(emit_single_cell_world(geometry, absent, error), error.c_str());
    const auto before_missing = absent;
    // A prop without readable model bounds stays in the dictionary as a point at its origin.
    check(emit_static_prop_visibility(many, {}, geometry, absent, error) && !same(absent, before_missing) &&
              absent.lumps[0x23].bytes == encoded && validate_authored_candidate(absent, error),
          "Large static-prop hierarchy dropped props without native bounds or refused the build");
    const auto word = [](const std::vector<std::uint8_t> &b, std::size_t p) {
        return std::uint32_t(b.at(p)) | std::uint32_t(b.at(p + 1)) << 8 | std::uint32_t(b.at(p + 2)) << 16 |
               std::uint32_t(b.at(p + 3)) << 24;
    };
    const auto real = [&](const std::vector<std::uint8_t> &b, std::size_t p) { return std::bit_cast<float>(word(b, p)); };
    // Cell flag value 4 has no known engine effect: either value is valid. Any other bit is not this profile.
    auto open = image;
    put(open.lumps[0x6b].bytes, 4, 0xffff0005);
    check(validate_hierarchical_candidate(open, error) && validate_authored_candidate(open, error) &&
              validate_candidate(open, error),
          error.c_str());
    reject([](auto &b) { put(b.lumps[0x6b].bytes, 4, 0xffff0003); });
    // A lump 0x79 row may be inverted on an axis (shipped rows are clipped to their cell): such an axis holds no
    // extent and takes no part in a containment test. A row with an extent still has to stay inside its leaf.
    auto inverted = image;
    auto &boxes = inverted.lumps[0x79].bytes;
    std::size_t axis = 0;
    while (axis < 3 && !(real(boxes, axis * 4) < real(boxes, 16 + axis * 4)))
        ++axis;
    check(axis < 3, "Hierarchy fixture row has no extent");
    const auto low = word(boxes, axis * 4), high = word(boxes, 16 + axis * 4);
    put(boxes, axis * 4, high);
    put(boxes, 16 + axis * 4, low);
    check(validate_hierarchical_candidate(inverted, error), error.c_str());
    auto escaped = image;
    put(escaped.lumps[0x79].bytes, 16, std::bit_cast<std::uint32_t>(real(image.lumps[0x77].bytes, 16) + 64));
    check(!validate_hierarchical_candidate(escaped, error) && error == "Hierarchy object bounds escape owning leaf",
          "Hierarchy object row outside its leaf was accepted");
    // Lump 0x27: the engine skips a node with its whole subtree by this word, so a stored word may be larger than the
    // rule asks, never smaller, and a node's word is never below a child's. Authored fades give words below 0xFFFF.
    auto faded = many;
    for (auto &prop : faded.instances)
        prop.fade = 2000;
    auto ranged = original;
    check(emit_single_cell_world(geometry, ranged, error) &&
              emit_static_prop_visibility(faded, std::span(&model, 1), geometry, ranged, error) &&
              validate_authored_candidate(ranged, error),
          error.c_str());
    const auto fade = [](const Container &c, std::size_t node) {
        return unsigned(c.lumps[0x27].bytes.at(node * 2)) | unsigned(c.lumps[0x27].bytes.at(node * 2 + 1)) << 8;
    };
    const auto set_fade = [](Container &c, std::size_t node, unsigned value) {
        c.lumps[0x27].bytes.at(node * 2) = std::uint8_t(value);
        c.lumps[0x27].bytes.at(node * 2 + 1) = std::uint8_t(value >> 8);
    };
    // A node with a child that fades before it, and a leaf of props only.
    const auto node_count = ranged.lumps[0x77].bytes.size() / 32;
    std::size_t parent = node_count, child = node_count, leaf = node_count;
    for (std::size_t n = 0; n < node_count; ++n)
    {
        const auto children = word(ranged.lumps[0x77].bytes, n * 32 + 12);
        const std::size_t first = (children >> 8) & HierarchyFieldWidths::indices, count = children & 255;
        if (!count && fade(ranged, n) && fade(ranged, n) < 0xffff)
            leaf = n;
        for (std::size_t c = first; c < first + count && parent == node_count; ++c)
            if (fade(ranged, c) && fade(ranged, c) < fade(ranged, n))
            {
                parent = n;
                child = c;
            }
    }
    check(parent < node_count && leaf < node_count && fade(ranged, leaf), "Hierarchy fixture has no node that fades");
    auto later = ranged;
    set_fade(later, child, fade(ranged, parent));
    check(validate_hierarchical_candidate(later, error), "Hierarchy refused a node fade larger than its rule asks");
    auto early = ranged;
    set_fade(early, parent, fade(ranged, child) - 1);
    check(!validate_hierarchical_candidate(early, error) && error == "Hierarchy node fades before its child",
          "Hierarchy accepted a node that fades before its child");
    early = ranged;
    set_fade(early, leaf, fade(ranged, leaf) - 1);
    check(!validate_hierarchical_candidate(early, error) && error == "Hierarchy node fades before its objects",
          "Hierarchy accepted a node that fades before its objects");
    // The engine's prop limit with a full u16 model dictionary (128-byte names, 64-byte rows) fits the i32 game lump.
    static_assert(40u + 65536u * 128u + static_prop_count_limit * 64u <= static_prop_byte_limit,
                  "The static-prop count limit must fit the i32 game lump");
}
}
