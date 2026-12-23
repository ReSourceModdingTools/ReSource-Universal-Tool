// Authored malformed cross-component fixtures, not a byte-for-byte writer mirror.
#include "modules/ReBuild/map_water_candidate_validate.hpp"
#include "modules/ReBuild/map_decal_compile.hpp"
#include "modules/ReBuild/map_water_profile.hpp"
#include "modules/ReBuild/map_water_pipeline.hpp"
#include "modules/ReBuild/map_water_document.hpp"
#include <algorithm>
#include <bit>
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
    return std::uint32_t(b.at(p)) | (std::uint32_t(b.at(p + 1)) << 8) | (std::uint32_t(b.at(p + 2)) << 16) |
           (std::uint32_t(b.at(p + 3)) << 24);
}
void put(Bytes &b, std::size_t p, std::uint32_t v)
{
    for (unsigned n = 0; n < 4; ++n)
        b.at(p + n) = std::uint8_t(v >> (n * 8));
}
// Compiles an authored water document through the build path, appends a decal and runs both candidate
// validators: collision, render, partition, leaf-water records and decals must agree on one stored box per volume.
void compile_water_with_decal(const Document &document, const std::string &label, std::size_t minimum_volumes,
                              bool expect_split)
{
    std::string error;
    bool ok = false;
    CompileOptions options;
    options.plan_lightmap_charts = false;
    auto scene = compile_scene(document, options);
    std::string diagnostics;
    for (const auto &d : scene.diagnostics)
        diagnostics += "; " + d.message;
    need(scene.success && scene.water_volumes.size() >= minimum_volumes, label + " scene compile failed" + diagnostics);
    auto decal = static_cast<std::uint32_t>(scene.materials.size());
    scene.materials.push_back({"world/decal/sign_warning_yellow", 256, 256});
    WaterDocumentInput input;
    std::vector<std::pair<ObjectId, std::string>> warnings;
    ok = collect_water_volumes(document, input, error, &warnings) && warnings.empty() != expect_split;
    need(ok, label + " build water collection differs: " + error);
    Container image;
    GeometryInfo geometry;
    need(emit_geometry(scene, image, geometry, error), error);
    need(emit_single_cell_world(geometry, image, error), error);
    std::vector<EntitySidecar> sidecars;
    need(emit_entities(input.solid_document, image, sidecars, error), error);
    S3WaterProfileBindings bindings;
    need(make_s3_depth_blend_water_profile(scene, bindings, error), error);
    WaterPipelineInfo waterinfo;
    ok = compile_water_pipeline(scene, geometry, image, bindings.meshes, bindings.opaque_row_words, waterinfo, error);
    need(ok, label + " water pipeline failed: " + error);
    ok = validate_complete_water_candidate(image, error);
    need(ok, label + " water validation failed: " + error);
    CompileTriangle t0, t1;
    t0.material = t1.material = decal;
    t0.object = t1.object = document.next_id;
    t0.terrain = t1.terrain = true;
    std::array<Vec3, 4> points{{{100, 100, 1}, {116, 100, 1}, {116, 116, 1}, {100, 116, 1}}};
    std::array<std::array<double, 2>, 4> uv{{{0, 0}, {1, 0}, {1, 1}, {0, 1}}};
    for (unsigned j = 0; j < 3; ++j)
    {
        t0.vertices[j] = {points[j], {0, 0, 1}, uv[j]};
        auto k = std::array<unsigned, 3>{0, 2, 3}[j];
        t1.vertices[j] = {points[k], {0, 0, 1}, uv[k]};
    }
    std::array<CompileTriangle, 2> triangles{t0, t1};
    DecalCompileInfo info;
    ok = append_decal_bsp(triangles, image, geometry, info, error, &waterinfo.partition);
    need(ok, label + " decal append failed: " + error);
    ok = validate_complete_decal_candidate(image, error);
    need(ok, label + " decal validation failed: " + error);
    ok = validate_complete_water_candidate(image, error);
    need(ok, label + " water+decal validation failed: " + error);
}
Document water_fixture(ObjectId &a, ObjectId &b)
{
    Editor editor;
    editor.add_box({-128, -128, -8}, {128, 128, 0}, "author/ground");
    editor.add_point_entity("info_player_start", {-100, 100, 16});
    auto document = editor.document();
    std::string error;
    const std::string material = "world/water/water_dirty_01_depth_blend";
    need(make_water_volume(document, {{-90, -60, 0}, {-30, 20, 24}}, material, a, error), error);
    need(make_water_volume(document, {{20, -60, 0}, {80, 20, 30}}, material, b, error), error);
    return document;
}
Entity &holding(Document &document, ObjectId id)
{
    for (auto &entity : document.entities)
        if (entity.id == id || std::any_of(entity.brushes.begin(), entity.brushes.end(),
                                           [&](const Brush &brush) { return brush.id == id; }))
            return entity;
    throw std::runtime_error("Water fixture entity missing");
}
// Authored water boxes off the native 16-bit collision grid (fractional float32 values from gizmo moves or surface
// picks); a water entity holding two brushes, one of which overlaps earlier water and is split into dry parts.
void authored_water_with_decal()
{
    {
        ObjectId a, b;
        auto document = water_fixture(a, b);
        for (auto &brush : holding(document, a).brushes)
            for (auto &face : brush.faces)
                for (auto &point : face.points)
                    point = point + Vec3{5.8745727539062, 0.0253295898438, 0.3};
        compile_water_with_decal(document, "Off-grid water", 2, false);
    }
    {
        ObjectId a, b;
        auto document = water_fixture(a, b);
        auto &entity = holding(document, b);
        entity.brushes.push_back(make_box(document.next_id++, {-40.3, 0.6, 0.2}, {10.37, 50.2, 20.6},
                                          "world/water/water_dirty_01_depth_blend"));
        compile_water_with_decal(document, "Overlapping multi-brush water", 4, true);
    }
}
}
void test_map_water_candidate_validate()
{
    Editor editor;
    editor.add_box({-128, -128, -8}, {128, 128, 0}, "author/ground");
    editor.add_point_entity("info_player_start", {80, 80, 16});
    auto document = editor.document();
    std::string error;
    ObjectId a, b;
    need(
        make_water_volume(document, {{-64, -32, 0}, {-16, 32, 32}}, "world/water/water_dirty_01_depth_blend", a, error),
        error);
    need(make_water_volume(document, {{16, -32, 0}, {64, 32, 16}}, "world/water/water_dirty_01_depth_blend", b, error),
         error);
    CompileOptions options;
    options.plan_lightmap_charts = false;
    auto scene = compile_scene(document, options);
    need(scene.success, "Water validator fixture compile failed");
    WaterDocumentInput input;
    need(collect_water_volumes(document, input, error), error);
    Container candidate;
    GeometryInfo geometry;
    need(emit_geometry(scene, candidate, geometry, error), error);
    need(emit_single_cell_world(geometry, candidate, error), error);
    std::vector<EntitySidecar> sidecars;
    need(emit_entities(input.solid_document, candidate, sidecars, error), error);
    auto dry = candidate;
    S3WaterProfileBindings profile;
    need(make_s3_depth_blend_water_profile(scene, profile, error), error);
    WaterPipelineInfo info;
    need(compile_water_pipeline(scene, geometry, candidate, profile.meshes, profile.opaque_row_words, info, error),
         error);
    need(validate_complete_water_candidate(candidate, error), "Valid complete water fixture refused: " + error);
    Bytes serialized;
    need(encode_container(candidate, serialized, error), error);
    Container readback;
    need(parse_container(serialized, readback, error) && validate_complete_water_candidate(readback, error), error);
    auto reject = [&](const char *label, Container bad) {
        Bytes before;
        need(encode_container(bad, before, error), error);
        need(before != serialized, std::string("Malformed fixture made no change: ") + label);
        need(!validate_complete_water_candidate(bad, error) && !error.empty(),
             std::string("Malformed complete water candidate accepted: ") + label);
        Bytes after;
        std::string encode_error;
        need(encode_container(bad, after, encode_error) && before == after,
             std::string("Validator modified candidate on failure: ") + label);
    };
    reject("dry-solid-only", dry);
    auto bad = candidate;
    put(bad.lumps[0x24].bytes, 4, 1);
    reject("opaque-word-policy", bad);
    bad = candidate;
    put(bad.lumps[0x24].bytes, 0, std::bit_cast<std::uint32_t>(33.f));
    reject("surface-height-collision-mismatch", bad);
    bad = candidate;
    put(bad.lumps[0x49].bytes, 0, 0xffffffff);
    reject("position-index", bad);
    bad = candidate;
    put(bad.lumps[0x49].bytes, 28, 0x80000000);
    reject("tangent-index-and-sign", bad);
    bad = candidate;
    put(bad.lumps[0x49].bytes, 20, std::bit_cast<std::uint32_t>(.75f));
    reject("secondary-UV", bad);
    bad = candidate;
    put(bad.lumps[0x49].bytes, 8, 0x7fc00000);
    reject("NaN-primary-UV", bad);
    bad = candidate;
    put(bad.lumps[0x7b].bytes, 4, 2);
    reject("transparent-boundary", bad);
    bad = candidate;
    bad.lumps[0x52].bytes[12 + 6] = 4;
    reject("sort-inclusive-span", bad);
    bad = candidate;
    put(bad.lumps[0x62].bytes, 0, 0xffffffff);
    reject("fullbright-pixel", bad);
    bad = candidate;
    // Water does not split cells (retail depth-blend water): the candidate is one uncut world cell.
    need(bad.lumps[0x6b].bytes.size() == 8 && bad.lumps[0x6c].bytes.empty() && bad.lumps[0x72].bytes.empty(),
         "Water must leave a single portal-free world cell");
    put(bad.lumps[0x6a].bytes, 4, 1);
    reject("cell-terminal-range", bad);
    bad = candidate;
    bad.lumps[0x6b].bytes[0] = 1;
    reject("phantom-cell-portal", bad);
    {
        // S3 loader size rule per type-1 page: 4T + 2A + A/2, A = align4(W)*align4(H).
        std::size_t expected = 0;
        const auto &headers = candidate.lumps[0x53].bytes;
        for (std::size_t at = 0; at + 8 <= headers.size(); at += 8)
            if (headers[at] == 1)
            {
                std::size_t width = headers[at + 4] | headers[at + 5] << 8, height = headers[at + 6] | headers[at + 7] << 8,
                            aligned = ((width + 3) / 4 * 4) * ((height + 3) / 4 * 4);
                expected += width * height * 4 + aligned * 2 + aligned / 2;
            }
        if (candidate.lumps[0x69].bytes.size() != expected || !expected)
            throw std::runtime_error("Water candidate realtime-light companion size differs from the S3 loader rule");
        bad = candidate;
        bad.lumps[0x69].bytes.resize(expected - expected / 13);
        reject("realtime-companion-six-bytes-per-texel", bad);
        bad = candidate;
        bad.lumps[0x69].bytes.push_back(0);
        reject("realtime-companion-oversize", bad);
        bad = candidate;
        bad.lumps[0x69].bytes.clear();
        reject("realtime-companion-missing", bad);
    }
    bad = candidate;
    bad.lumps[0x6b].bytes[6] = 0;
    bad.lumps[0x6b].bytes[7] = 0;
    reject("cell-leaf-water-index", bad);
    bad = candidate;
    bad.lumps[0x72].bytes.assign(16, 0);
    reject("intersection-table", bad);
    bad = candidate;
    put(bad.lumps[0x78].bytes, 0, 9999);
    reject("mesh-visibility-reference", bad);
    // The dry projection must still reject mismatched solid render/collision data.
    bad = candidate;
    put(bad.lumps[0x47].bytes, 0, word(bad.lumps[0x47].bytes, 20));
    reject("solid-render-parity", bad);
    bad = candidate;
    put(bad.lumps[0x12].bytes, 64 + 48, 0xffffff00u);
    reject("solid-collision-child", bad);
    bad = candidate;
    bad.lumps[0x13].bytes.push_back(0);
    bad.lumps[0x13].bytes.push_back(0);
    bad.lumps[0x13].bytes.push_back(0);
    bad.lumps[0x13].bytes.push_back(0);
    reject("unowned-leaf-word", bad);
    bad = candidate;
    bad.lumps[0x49].bytes.push_back(0);
    reject("misaligned-water-vertex", bad);
    authored_water_with_decal();
}
}
