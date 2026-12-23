#include "modules/ReBuild/map_water_compiler.hpp"
#include "modules/ReBuild/map_water_document.hpp"
#include <bit>
#include <stdexcept>
namespace rsr::map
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
    return std::uint32_t(b.at(p)) | std::uint32_t(b.at(p + 1)) << 8 | std::uint32_t(b.at(p + 2)) << 16 |
           std::uint32_t(b.at(p + 3)) << 24;
}
Vec3 point(const Bytes &b, std::size_t p)
{
    return {std::bit_cast<float>(word(b, p)), std::bit_cast<float>(word(b, p + 4)),
            std::bit_cast<float>(word(b, p + 8))};
}
bool same(const bsp::Container &a, const bsp::Container &b)
{
    if (a.version != b.version || a.map_revision != b.map_revision || a.max_lump != b.max_lump)
        return false;
    for (std::size_t i = 0; i < 128; ++i)
        if (a.lumps[i].bytes != b.lumps[i].bytes || a.lumps[i].version != b.lumps[i].version ||
            a.lumps[i].four_cc != b.lumps[i].four_cc)
            return false;
    return true;
}
std::int16_t water_at(const bsp::Container &image, Vec3 p)
{
    auto &nodes = image.lumps[0x6a].bytes;
    std::uint32_t n = 0;
    for (unsigned depth = 0; depth < 64; ++depth)
    {
        auto plane = word(nodes, std::size_t(n) * 8), child = word(nodes, std::size_t(n) * 8 + 4);
        if (plane == 0xffffffffu)
        {
            auto at = std::size_t(child) * 8 + 6;
            auto &cells = image.lumps[0x6b].bytes;
            return static_cast<std::int16_t>(std::uint16_t(cells.at(at)) | std::uint16_t(cells.at(at + 1)) << 8);
        }
        auto &planes = image.lumps[1].bytes;
        auto normal = point(planes, std::size_t(plane) * 16);
        auto distance = std::bit_cast<float>(word(planes, std::size_t(plane) * 16 + 12));
        n = child + (dot(normal, p) - distance >= 0 ? 0 : 1);
    }
    throw std::runtime_error("Cell readback traversal exceeded depth guard");
}
}
void test_map_water_compiler()
{
    Editor editor;
    editor.add_box({-128, -128, -8}, {128, 128, 0}, "author/ground");
    editor.add_point_entity("info_player_start", {80, 80, 16});
    auto document = editor.document();
    std::string error;
    ObjectId waterid;
    need(make_water_volume(document, {{-32, -32, 0}, {32, 32, 32}}, "author/water", waterid, error), error);
    CompileOptions options;
    options.plan_lightmap_charts = false;
    auto scene = compile_scene(document, options);
    need(scene.success && scene.world_triangles.size() == 12 && scene.collision_primitives.size() == 1 &&
             scene.water_volumes.size() == 1,
         "Water compiler authored scene changed SOLID geometry");
    WaterDocumentInput input;
    need(collect_water_volumes(document, input, error), error);
    bsp::Container base;
    bsp::GeometryInfo geometry;
    need(bsp::emit_geometry(scene, base, geometry, error), error);
    need(geometry.world_bounds.maximum.z >= 32, "Water extent omitted from base geometry bounds");
    need(bsp::emit_single_cell_world(geometry, base, error), error);
    std::vector<bsp::EntitySidecar> sidecars;
    need(bsp::emit_entities(input.solid_document, base, sidecars, error), error);
    need(bsp::validate_candidate(base, error), error);
    auto original = base;
    WaterCompilerInfo info;
    need(compile_water_components(scene, geometry, base, info, error), error);
    need(info.collision_ready && info.spatial_ready && !info.render_ready && !info.engine_ready &&
             !info.warnings.empty() && info.collision.added_leaves == 1,
         "Water compiler readiness incorrectly claims render/engine readiness");
    need(bsp::validate_mixed_water_collision(base, error), error);
    need(word(base.lumps[0x10].bytes, 0) == 1 && word(base.lumps[0x10].bytes, 4) == 32 &&
             word(base.lumps[0x10].bytes, 8) == 33,
         "Integrated collision mask routes differ");
    // Retail S3 contract: published cells never carry a leaf-water fog-volume index, wet or dry.
    need(water_at(base, {0, 0, 16}) == -1 && water_at(base, {80, 0, 16}) == -1 && water_at(base, {0, 0, -4}) == -1,
         "Published cell carries a legacy leaf-water fog-volume index");
    need(water_at(base, {0, 0, 1000}) == -1 && water_at(base, {0, 0, -1000}) == -1 &&
             water_at(base, {1000000, 0, 16}) == -1 && water_at(base, {-1000000, 0, 16}) == -1 &&
             water_at(base, {0, 1000000, 16}) == -1 && water_at(base, {0, -1000000, 16}) == -1,
         "Point outside padded world envelope must not inherit wet boundary cells");
    for (auto id : {0, 2, 3, 0xe, 0xf, 0x1e, 0x47, 0x4f, 0x50, 0x51, 0x52, 0x7b})
        need(base.lumps[id].bytes == original.lumps[id].bytes,
             "Water components changed entity/render/geometry/LevelInfo stream");
    std::string entities(base.lumps[0].bytes.begin(), base.lumps[0].bytes.end());
    need(entities.find("resource_water_volume") == std::string::npos &&
             entities.find("water_material") == std::string::npos,
         "Authoring water entity leaked into runtime entity stream");
    need(base.lumps[0x4f].bytes.size() / 6 == 12 && base.lumps[0x50].bytes.size() == 28,
         "Water became a fake solid render mesh");
    auto repeat = original;
    WaterCompilerInfo again;
    need(compile_water_components(scene, geometry, repeat, again, error) && same(base, repeat),
         "Water component compilation is not deterministic");
    auto reject = [&](CompileResult badscene, bsp::GeometryInfo badgeometry, bsp::Container image) {
        auto saved = image;
        WaterCompilerInfo sentinel;
        sentinel.engine_ready = true;
        sentinel.plane_base = 999;
        need(!compile_water_components(badscene, badgeometry, image, sentinel, error) && !error.empty() &&
                 same(saved, image) && sentinel.engine_ready && sentinel.plane_base == 999,
             "Failed water compilation partially published image/info");
    };
    auto badscene = scene;
    badscene.water_volumes[0].material = 999;
    reject(badscene, geometry, original);
    badscene = scene;
    badscene.water_volumes[0].bounds.maximum.z = 1000;
    reject(badscene, geometry, original);
    badscene = scene;
    badscene.water_volumes.push_back(badscene.water_volumes[0]);
    reject(badscene, geometry, original);
    badscene = scene;
    badscene.success = false;
    reject(badscene, geometry, original);
    badscene = scene;
    badscene.materials[0].name = "author/other";
    reject(badscene, geometry, original);
    auto invalid = original;
    invalid.lumps[0x12].bytes.pop_back();
    reject(scene, geometry, invalid);
    auto badgeometry = geometry;
    badgeometry.world_bounds.maximum.x = 1e8;
    reject(scene, badgeometry, original);
    auto dryscene = scene;
    dryscene.water_volumes.clear();
    auto dry = original;
    WaterCompilerInfo none;
    need(compile_water_components(dryscene, geometry, dry, none, error) && same(dry, original) &&
             !none.collision_ready && !none.spatial_ready && none.partition.cells.empty(),
         "Empty fluid input must be an explicit no-op");
}
}
