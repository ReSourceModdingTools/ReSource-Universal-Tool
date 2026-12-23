// Original authored two-cell profile and corruption regressions.
#include "modules/ReBuild/map_skybox_spatial.hpp"
#include "modules/ReBuild/map_cell_box_classifier.hpp"
#include <algorithm>
#include <bit>
#include <stdexcept>
#include <string>
namespace rsr::map::bsp
{
namespace
{
// By reference: the text is read after every argument, the call that sets it included, is evaluated.
void check(bool p, const std::string &why)
{
    if (!p)
        throw std::runtime_error(why);
}
std::uint32_t read(const std::vector<std::uint8_t> &b, std::size_t p)
{
    check(p + 4 <= b.size(), "Sky test integer bounds");
    return std::uint32_t(b[p]) | std::uint32_t(b[p + 1]) << 8 | std::uint32_t(b[p + 2]) << 16 |
           std::uint32_t(b[p + 3]) << 24;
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
void test_map_skybox_spatial()
{
    Editor editor;
    editor.add_box({-64, -64, -16}, {64, 64, 0}, "world/fixture_floor");
    auto normal = editor.add_point_entity("prop_static", {100, 0, 20});
    auto sky_id = editor.add_point_entity("prop_static", {10000, 10000, 10000});
    for (auto id : {normal, sky_id})
    {
        check(editor.set_entity_property(id, "model", "mdl/private/sky_fixture.rmdl") &&
                  editor.set_entity_property(id, "solid", "0"),
              "Sky prop fixture authoring");
    }
    std::string error;
    StaticPropDictionary props;
    check(collect_static_props(editor.document(), props, error), error);
    CompileOptions options;
    options.plan_lightmap_charts = false;
    auto scene = compile_scene(editor.document(), options);
    check(scene.success, "Sky fixture compile");
    Container image;
    GeometryInfo geometry;
    check(emit_geometry(scene, image, geometry, error) && emit_single_cell_world(geometry, image, error),
          error);
    auto entities = editor.document();
    std::erase_if(entities.entities, [](const auto &e) { return e.property("classname") == "prop_static"; });
    std::vector<EntitySidecar> sidecars;
    check(emit_entities(entities, image, sidecars, error), error);
    const auto original = image;
    StaticPropModelBounds model{"mdl/private/sky_fixture.rmdl", {{-8, -8, -8}, {8, 8, 8}}, 1};
    SkyCameraDraft camera;
    camera.origin = {10000, 10000, 10000};
    std::vector<ObjectId> wanted{sky_id};
    check(emit_projected_sky_static_props(props, std::span(&model, 1), geometry, camera, wanted, image, error),
          error);
    check(validate_projected_sky_static_props_candidate(image, error), error);
    check(image.lumps[1].bytes.size() == 192 && image.lumps[0x6a].bytes.size() == 104 &&
              image.lumps[0x6b].bytes.size() == 16 && read(image.lumps[0x6b].bytes, 4) == 0xffff0001 &&
              read(image.lumps[0x6b].bytes, 12) == 0xffff0003,
          "Sky cell classifier/flags mismatch");
    std::uint32_t cell = 99;
    check(query_cell_box_classifier(image.lumps[1].bytes, image.lumps[0x6a].bytes, camera.origin, cell, error) &&
              cell == 1 && query_cell_box_classifier(image.lumps[1].bytes, image.lumps[0x6a].bytes, {}, cell, error) &&
              cell == 0,
          "Native sky/world cell ownership mismatch");
    for (unsigned n = 0; n < 128; ++n)
    {
        const bool owned = n == 1 || n == 0x23 || n == 0x25 || n == 0x27 || n == 0x6a || (n >= 0x6b && n <= 0x74) ||
                           n == 0x77 || n == 0x78 || n == 0x79 || n == 0x7b;
        if (!owned)
            check(image.lumps[n].bytes == original.lumps[n].bytes &&
                      image.lumps[n].version == original.lumps[n].version &&
                      image.lumps[n].four_cc == original.lumps[n].four_cc,
                  "Sky emission changed collision, render, entity or lighting bytes");
    }
    auto corrupt = [&](auto mutation) {
        auto bad = image;
        mutation(bad);
        check(!validate_projected_sky_static_props_candidate(bad, error) && !error.empty(),
              "Corrupt two-cell sky candidate accepted");
    };
    corrupt([](auto &b) { put(b.lumps[0x6b].bytes, 12, 0xffff0001); });
    corrupt([](auto &b) { put(b.lumps[0x6a].bytes, 4, 0); });
    corrupt([](auto &b) { put(b.lumps[0x77].bytes, 60, 0x40000001); });
    corrupt([](auto &b) { put(b.lumps[0x78].bytes, b.lumps[0x78].bytes.size() - 4, 0); });
    corrupt([](auto &b) { b.lumps[0x27].bytes[2] = b.lumps[0x27].bytes[3] = 0; });
    corrupt([](auto &b) { b.lumps[0x6c].bytes = {0}; });
    auto failed = original;
    auto overlap = camera;
    overlap.origin = {};
    check(!emit_projected_sky_static_props(props, std::span(&model, 1), geometry, overlap, wanted, failed, error) &&
              same(failed, original),
          "Overlapping sky region mutated or compiled");
    wanted = {normal + sky_id + 100};
    check(!emit_projected_sky_static_props(props, std::span(&model, 1), geometry, camera, wanted, failed, error) &&
              same(failed, original),
          "Unknown sky entity identity accepted or mutated output");
    wanted = {sky_id, sky_id};
    check(!emit_projected_sky_static_props(props, std::span(&model, 1), geometry, camera, wanted, failed, error) &&
              same(failed, original),
          "Duplicate sky membership accepted");
    wanted = {sky_id};
    // A prop whose model has no readable bounds is kept as a point at its origin, in the same sky cell.
    auto pointed = original;
    check(emit_projected_sky_static_props(props, {}, geometry, camera, wanted, pointed, error) &&
              validate_projected_sky_static_props_candidate(pointed, error) &&
              pointed.lumps[0x23].bytes == image.lumps[0x23].bytes &&
              query_cell_box_classifier(pointed.lumps[1].bytes, pointed.lumps[0x6a].bytes, camera.origin, cell,
                                        error) &&
              cell == 1,
          "Sky props without native provider bounds were dropped or left their sky cell");
    // staticpropflags 0x40 marks a 3D sky prop: it belongs to the sky cell without being listed. In the world it pulls
    // the sky box over world objects, which is refused naming the prop and the flag.
    const auto instance_of = [](StaticPropDictionary &dictionary, ObjectId entity) {
        const auto found = std::find_if(dictionary.instances.begin(), dictionary.instances.end(),
                                        [&](const StaticPropInstance &prop) { return prop.entity == entity; });
        check(found != dictionary.instances.end(), "Sky prop fixture lost an instance");
        return found;
    };
    auto flagged = props;
    instance_of(flagged, normal)->flags |= 0x40;
    failed = original;
    check(!emit_projected_sky_static_props(flagged, std::span(&model, 1), geometry, camera, wanted, failed, error) &&
              same(failed, original) &&
              error.find("prop_static entity " + std::to_string(normal) + " has staticpropflags 0x40") !=
                  std::string::npos,
          "World prop flagged as a 3D sky prop was accepted or not named");
    // An unlisted prop inside the sky_camera area is a world prop that reaches it. With the flag it is a sky member.
    auto beside = props;
    auto extra = *instance_of(beside, sky_id);
    extra.entity = normal + sky_id + 200;
    extra.origin = extra.lighting_origin = camera.origin + Vec3{16, 0, 0};
    beside.instances.push_back(extra);
    check(!emit_projected_sky_static_props(beside, std::span(&model, 1), geometry, camera, wanted, failed, error) &&
              same(failed, original) && error.find("non-sky prop_static") != std::string::npos,
          "Unlisted prop inside the sky_camera area was accepted");
    beside.instances.back().flags |= 0x40;
    auto joined = original;
    check(emit_projected_sky_static_props(beside, std::span(&model, 1), geometry, camera, wanted, joined, error) &&
              validate_projected_sky_static_props_candidate(joined, error),
          error);
    check(read(image.lumps[0x25].bytes, 4) == 1 && read(joined.lumps[0x25].bytes, 4) == 2,
          "Prop flagged as a 3D sky prop did not join the sky cell");
    // The checker refuses a 3D sky prop that the world cell references.
    StaticPropDictionary stored;
    check(validate_static_prop_dictionary(image.lumps[0x23].bytes, stored, error), error);
    std::size_t marked = 0;
    for (auto &prop : stored.instances)
        if (prop.origin == Vec3{100, 0, 20})
        {
            prop.flags |= 0x40;
            ++marked;
        }
    auto misplaced = image;
    check(marked == 1 && encode_static_prop_dictionary(stored, misplaced.lumps[0x23].bytes, error),
          "Sky prop fixture lost its world prop");
    check(!validate_projected_sky_static_props_candidate(misplaced, error) &&
              error == "A 3D sky static prop is referenced outside the sky cell",
          "3D sky prop referenced from the world cell was accepted");
    // Cell flag value 4 has no known engine effect: either value is valid on both cells, also through the dispatch
    // of the authored checker. Any other bit is not this profile.
    auto open = image;
    put(open.lumps[0x6b].bytes, 4, 0xffff0005);
    put(open.lumps[0x6b].bytes, 12, 0xffff0007);
    check(validate_projected_sky_static_props_candidate(open, error) && validate_authored_candidate(open, error),
          error);
    corrupt([](auto &b) { put(b.lumps[0x6b].bytes, 4, 0xffff0009); });
    // A lump 0x79 row may be inverted on an axis (shipped rows are clipped to their cell): such an axis has no extent
    // and takes no part in a containment test. A row with an extent still has to stay inside its cell.
    const std::size_t world_prop_row = (std::size_t(read(image.lumps[0x25].bytes, 0)) - 1) * 32;
    auto inverted = image;
    auto &rows = inverted.lumps[0x79].bytes;
    const auto low = read(rows, world_prop_row), high = read(rows, world_prop_row + 16);
    put(rows, world_prop_row, high);
    put(rows, world_prop_row + 16, low);
    check(std::bit_cast<float>(low) < std::bit_cast<float>(high), "Sky prop fixture row has no extent");
    check(validate_projected_sky_static_props_candidate(inverted, error), error);
    corrupt([&](auto &b) { put(b.lumps[0x79].bytes, world_prop_row + 16, std::bit_cast<std::uint32_t>(1e9f)); });
}
}
