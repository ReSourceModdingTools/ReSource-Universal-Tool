#include "modules/ReBuild/map_water_pipeline.hpp"
#include "modules/ReBuild/map_water_document.hpp"
#include "formats/map_project_io.hpp"
#include <algorithm>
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
std::uint16_t u16(const Bytes &b, std::size_t p)
{
    return std::uint16_t(b.at(p)) | std::uint16_t(b.at(p + 1)) << 8;
}
std::uint32_t u32(const Bytes &b, std::size_t p)
{
    return u16(b, p) | (std::uint32_t(u16(b, p + 2)) << 16);
}
Vec3 point(const Bytes &b, std::size_t p)
{
    return {std::bit_cast<float>(u32(b, p)), std::bit_cast<float>(u32(b, p + 4)), std::bit_cast<float>(u32(b, p + 8))};
}
std::int16_t water_at(const bsp::Container &image, Vec3 p)
{
    std::uint32_t n = 0;
    for (unsigned depth = 0; depth < 64; ++depth)
    {
        auto plane = u32(image.lumps[0x6a].bytes, std::size_t(n) * 8),
             child = u32(image.lumps[0x6a].bytes, std::size_t(n) * 8 + 4);
        if (plane == 0xffffffffu)
            return static_cast<std::int16_t>(u16(image.lumps[0x6b].bytes, std::size_t(child) * 8 + 6));
        auto normal = point(image.lumps[1].bytes, std::size_t(plane) * 16);
        auto distance = std::bit_cast<float>(u32(image.lumps[1].bytes, std::size_t(plane) * 16 + 12));
        n = child + (dot(normal, p) - distance >= 0 ? 0 : 1);
    }
    throw std::runtime_error("Pipeline test cell traversal exceeded depth guard");
}
Bytes encoded(const bsp::Container &image)
{
    Bytes bytes;
    std::string error;
    need(bsp::encode_container(image, bytes, error), error);
    return bytes;
}
bool same_geometry(const bsp::GeometryInfo &a, const bsp::GeometryInfo &b)
{
    auto samepoint = [](Vec3 x, Vec3 y) {
        return x.x == y.x && x.y == y.y && x.z == y.z;
    };
    if (!samepoint(a.world_bounds.minimum, b.world_bounds.minimum) ||
        !samepoint(a.world_bounds.maximum, b.world_bounds.maximum) || a.meshes.size() != b.meshes.size() ||
        a.render_vertices != b.render_vertices || a.collision_vertices != b.collision_vertices ||
        a.collision_nodes != b.collision_nodes || a.collision_leaf_dwords != b.collision_leaf_dwords ||
        a.warnings != b.warnings || a.profile != b.profile || a.engine_ready != b.engine_ready ||
        a.full_physics_parity != b.full_physics_parity)
        return false;
    for (std::size_t i = 0; i < a.meshes.size(); ++i)
    {
        auto &x = a.meshes[i];
        auto &y = b.meshes[i];
        if (!samepoint(x.bounds.minimum, y.bounds.minimum) || !samepoint(x.bounds.maximum, y.bounds.maximum) ||
            x.first_triangle != y.first_triangle || x.triangle_count != y.triangle_count || x.material != y.material)
            return false;
    }
    return true;
}
std::string snapshot(const Document &document)
{
    std::string text, error;
    need(serialize_project(document, text, error), error);
    return text;
}
bsp::WaterRenderMeshBinding binding(unsigned range)
{
    bsp::WaterRenderMeshBinding value;
    value.range_ordinal = range;
    value.lightmap_index = -1;
    value.mesh_bytes10_21 = std::array<std::uint8_t, 12>{2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    value.sort_words4_6 = std::array<std::uint16_t, 2>{0, 3};
    std::array<bsp::WaterRenderVertexBinding, 4> vertices;
    for (auto &v : vertices)
    {
        v.uv_at20 = {.5, .5};
        v.tangent = {1, 0, 0};
        v.tangent_sign = true;
    }
    value.vertices = vertices;
    return value;
}
}
void test_map_water_pipeline()
{
    Editor editor;
    editor.add_box({-128, -128, -8}, {128, 128, 0}, "author/ground");
    editor.add_point_entity("info_player_start", {80, 80, 16});
    auto document = editor.document();
    std::string error;
    ObjectId a, b;
    need(make_water_volume(document, {{-64, -32, 0}, {-16, 32, 32}}, "author/water_a", a, error), error);
    need(make_water_volume(document, {{16, -32, 0}, {64, 32, 16}}, "author/water_b", b, error), error);
    auto authoring = snapshot(document);
    CompileOptions options;
    options.plan_lightmap_charts = false;
    auto scene = compile_scene(document, options);
    need(scene.success && scene.world_triangles.size() == 12 && scene.water_volumes.size() == 2,
         "Pipeline authored fixture compilation failed");
    WaterDocumentInput input;
    need(collect_water_volumes(document, input, error), error);
    bsp::Container base;
    bsp::GeometryInfo geometry;
    need(bsp::emit_geometry(scene, base, geometry, error), error);
    need(bsp::emit_single_cell_world(geometry, base, error), error);
    std::vector<bsp::EntitySidecar> sidecars;
    need(bsp::emit_entities(input.solid_document, base, sidecars, error), error);
    need(bsp::validate_candidate(base, error), error);
    auto original = base;
    auto originalgeometry = geometry;
    std::array<bsp::WaterRenderMeshBinding, 2> bindings{binding(2), binding(1)};
    std::array<std::uint32_t, 2> opaque{0x12345678, 0x90abcdef};
    WaterPipelineInfo info;
    need(compile_water_pipeline(scene, geometry, base, bindings, opaque, info, error), error);
    need(info.collision_ready && info.spatial_ready && info.leaf_records_ready && info.surface_ready &&
             info.structural_ready && !info.engine_ready && !geometry.engine_ready,
         "Pipeline incorrectly reports engine readiness or missing components");
    need(info.atlas.native_fullbright_profile && info.atlas.page_index == 0 && info.render.added_meshes == 2 &&
             geometry.meshes.size() == 3,
         "Pipeline atlas/render counts mismatch");
    need(geometry.collision_nodes == base.lumps[0x12].bytes.size() / 64 &&
             geometry.collision_leaf_dwords == base.lumps[0x13].bytes.size() / 4 &&
             geometry.collision_nodes > originalgeometry.collision_nodes &&
             geometry.collision_leaf_dwords > originalgeometry.collision_leaf_dwords &&
             geometry.collision_vertices == originalgeometry.collision_vertices &&
             geometry.profile == "s3-unlit-and-depth-blend-water-experimental" && !geometry.full_physics_parity,
         "Pipeline collision statistics/profile do not describe actual mixed streams");
    need(snapshot(document) == authoring && scene.world_triangles.size() == 12 &&
             scene.collision_primitives.size() == 1,
         "Pipeline changed authoring snapshot or inserted solid water brushes");
    need(bindings[0].lightmap_index == -1 && bindings[1].lightmap_index == -1,
         "Pipeline modified caller bindings while assigning atlas");
    need(info.render.surface_mesh_indices[0] == 2 && info.render.surface_mesh_indices[1] == 1 &&
             u32(base.lumps[0x7b].bytes, 0) == 1 && u32(base.lumps[0x7b].bytes, 4) == 2 &&
             u32(base.lumps[0x7b].bytes, 8) == 3,
         "Range ordering lost surface/leaf identity mapping");
    need(u32(base.lumps[0x10].bytes, 0) == 1 && u32(base.lumps[0x10].bytes, 4) == 32 &&
             u32(base.lumps[0x10].bytes, 8) == 33,
         "Pipeline collision mask mismatch");
    // Retail S3 contract: published cells never carry a leaf-water fog-volume index, wet or dry.
    need(water_at(base, {-32, 0, 8}) == -1 && water_at(base, {32, 0, 8}) == -1 && water_at(base, {0, 0, 8}) == -1 &&
             water_at(base, {-32, 0, 1000}) == -1 && water_at(base, {32, 0, -1000}) == -1,
         "Published cell carries a legacy leaf-water fog-volume index");
    for (std::size_t i = 0; i < 2; ++i)
    {
        auto at = i * 12;
        need(u32(base.lumps[0x24].bytes, at) ==
                     std::bit_cast<std::uint32_t>(float(scene.water_volumes[i].bounds.maximum.z)) &&
                 u32(base.lumps[0x24].bytes, at + 4) == opaque[i] &&
                 u32(base.lumps[0x24].bytes, at + 8) == scene.water_volumes[i].material,
             "Water leaf height/opaque/material fields differ");
        auto mesh = info.render.surface_mesh_indices[i];
        auto sort = u16(base.lumps[0x50].bytes, std::size_t(mesh) * 28 + 22);
        need(u16(base.lumps[0x52].bytes, std::size_t(sort) * 12) == scene.water_volumes[i].material &&
                 u16(base.lumps[0x52].bytes, std::size_t(sort) * 12 + 2) == 0,
             "Water draw material/lightmap sort differs");
        auto vertex = u32(base.lumps[0x52].bytes, std::size_t(sort) * 12 + 8);
        need(u32(base.lumps[0x50].bytes, std::size_t(mesh) * 28 + 24) == 0x103210 &&
                 u16(base.lumps[0x50].bytes, std::size_t(mesh) * 28 + 8) == 3,
             "Native32 selector flags/inclusive vertex span mismatch");
        need(std::bit_cast<float>(u32(base.lumps[0x49].bytes, std::size_t(vertex) * 32 + 20)) == .5f &&
                 std::bit_cast<float>(u32(base.lumps[0x49].bytes, std::size_t(vertex) * 32 + 24)) == .5f,
             "Pipeline lost second UV atlas center");
        bool visible = false;
        for (std::size_t p = 0; p < base.lumps[0x78].bytes.size(); p += 4)
            visible |= u32(base.lumps[0x78].bytes, p) == mesh;
        need(visible, "Water surface mesh omitted from all cell visibility roots");
    }
    for (auto id : {0, 0xf, 0x47})
        need(base.lumps[id].bytes == original.lumps[id].bytes, "Pipeline changed original entity/name/unlit stream");
    need(std::equal(original.lumps[0x13].bytes.begin(), original.lumps[0x13].bytes.end(),
                    base.lumps[0x13].bytes.begin()),
         "Pipeline changed existing SOLID collision leaves");
    need(bsp::validate_mixed_water_collision(base, error) && validate_water_lightmap_atlas(base, error) &&
             validate_water_leaf_records(base, error),
         error);
    auto repeat = original;
    auto repeatgeometry = originalgeometry;
    WaterPipelineInfo repeated;
    need(compile_water_pipeline(scene, repeatgeometry, repeat, bindings, opaque, repeated, error) &&
             encoded(repeat) == encoded(base),
         "Pipeline output is not deterministic");
    unsigned rejections = 0;
    auto reject = [&](CompileResult invalid, std::vector<bsp::WaterRenderMeshBinding> badbindings,
                      std::vector<std::uint32_t> words, bsp::Container image, bsp::GeometryInfo metadata) {
        auto saved = encoded(image);
        auto savedmetadata = metadata;
        WaterPipelineInfo sentinel;
        sentinel.engine_ready = true;
        sentinel.plane_base = 999;
        need(!compile_water_pipeline(invalid, metadata, image, badbindings, words, sentinel, error) && !error.empty() &&
                 encoded(image) == saved && same_geometry(metadata, savedmetadata) && sentinel.engine_ready &&
                 sentinel.plane_base == 999,
             "Pipeline failure " + std::to_string(++rejections) + " partially published container/geometry/info: " + error);
    };
    std::vector<bsp::WaterRenderMeshBinding> goodbindings(bindings.begin(), bindings.end());
    std::vector<std::uint32_t> goodwords(opaque.begin(), opaque.end());
    auto badbindings = goodbindings;
    badbindings[0].vertices.reset();
    reject(scene, badbindings, goodwords, original, originalgeometry);
    badbindings = goodbindings;
    badbindings[1].range_ordinal = 3;
    reject(scene, badbindings, goodwords, original, originalgeometry);
    badbindings = goodbindings;
    (*badbindings[0].vertices)[0].tangent = {0, 0, 1};
    reject(scene, badbindings, goodwords, original, originalgeometry);
    reject(scene, goodbindings, {0}, original, originalgeometry);
    auto badscene = scene;
    badscene.water_volumes[0].material = 0;
    reject(badscene, goodbindings, goodwords, original, originalgeometry);
    badscene = scene;
    badscene.water_volumes[0].bounds.maximum.z = 1000;
    reject(badscene, goodbindings, goodwords, original, originalgeometry);
    auto invalidbase = original;
    // Any mask is legal in lump 0x10; a surface row that points outside the table is not.
    invalidbase.lumps[0x11].bytes[3] = 255;
    reject(scene, goodbindings, goodwords, invalidbase, originalgeometry);
    auto badmetadata = originalgeometry;
    badmetadata.meshes[0].bounds.maximum.z = 1000;
    reject(scene, goodbindings, goodwords, original, badmetadata);
    badscene = scene;
    badscene.materials[0].name = "author/unrelated";
    reject(badscene, goodbindings, goodwords, original, originalgeometry);
    auto dryscene = scene;
    dryscene.water_volumes.clear();
    auto dry = original;
    auto drygeometry = originalgeometry;
    WaterPipelineInfo dryinfo;
    need(compile_water_pipeline(dryscene, drygeometry, dry, {}, {}, dryinfo, error) &&
             encoded(dry) == encoded(original) && !dryinfo.structural_ready && !dryinfo.engine_ready,
         "Empty water pipeline input was not an explicit no-op");
    {
        Editor big;
        big.add_box({-1024, -1024, -8}, {1024, 1024, 0}, "author/ground");
        big.add_point_entity("info_player_start", {900, 900, 16});
        auto many = big.document();
        constexpr unsigned count = 48;
        for (unsigned i = 0; i < count; ++i)
        {
            ObjectId id;
            double x = -960 + double(i % 8) * 128, y = -960 + double(i / 8) * 128;
            need(make_water_volume(many, {{x, y, 0}, {x + 64, y + 64, 32}}, "author/water_" + std::to_string(i), id,
                                   error),
                 error);
        }
        auto manyscene = compile_scene(many, options);
        need(manyscene.success && manyscene.water_volumes.size() == count, "Many-volume scene did not compile");
        bsp::Container manyimage;
        bsp::GeometryInfo manygeometry;
        need(bsp::emit_geometry(manyscene, manyimage, manygeometry, error), error);
        need(bsp::emit_single_cell_world(manygeometry, manyimage, error), error);
        WaterDocumentInput manyinput;
        need(collect_water_volumes(many, manyinput, error), error);
        std::vector<bsp::EntitySidecar> manysidecars;
        need(bsp::emit_entities(manyinput.solid_document, manyimage, manysidecars, error), error);
        need(bsp::validate_candidate(manyimage, error), error);
        std::vector<bsp::WaterRenderMeshBinding> manybindings;
        std::vector<std::uint32_t> words;
        for (unsigned i = 0; i < count; ++i)
        {
            manybindings.push_back(binding(2));
            words.push_back(i);
        }
        WaterPipelineInfo manyinfo;
        const bool compiled =
            compile_water_pipeline(manyscene, manygeometry, manyimage, manybindings, words, manyinfo, error);
        need(compiled, "Many-volume pipeline: " + error);
        need(bsp::validate_mixed_water_collision(manyimage, error) && validate_water_leaf_records(manyimage, error),
             error);
    }
}
}
