// Literal-offset/transactional tests for original experimental water rendering.
#include "modules/ReBuild/map_water_bsp_render.hpp"
#include "foundation/core.hpp"
#include "modules/ReBuild/map_water_atlas.hpp"
#include <bit>
namespace rsr::map::bsp
{
namespace
{
void require(bool v, const char *why)
{
    if (!v)
        throw Error(why);
}
void require(bool passed, const std::string &text)
{
    if (!passed)
        require(false, text.c_str());
}
std::uint16_t u16(const Bytes &b, std::size_t p)
{
    return std::uint16_t(b.at(p)) | (std::uint16_t(b.at(p + 1)) << 8);
}
std::uint32_t u32(const Bytes &b, std::size_t p)
{
    return u16(b, p) | (std::uint32_t(u16(b, p + 2)) << 16);
}
float f32(const Bytes &b, std::size_t p)
{
    return std::bit_cast<float>(u32(b, p));
}
}
void test_map_water_bsp_render()
{
    Editor editor;
    // A real material: editor-only placeholders emit no render mesh, and the append must see a solid mesh row.
    editor.add_box({-128, -128, -128}, {128, 128, 128}, "author/stone");
    auto scene = compile_scene(editor.document());
    require(scene.success, "Water render base fixture compilation failed");
    scene.materials.push_back({"water/test", 128, 64});
    Container image;
    GeometryInfo geometry;
    std::string error;
    require(emit_geometry(scene, image, geometry, error), error);
    require(emit_single_cell_world(geometry, image, error), error);
    // Use the real native-verified fullbright two-plane atlas producer.
    WaterAtlasInfo atlas;
    require(append_water_lightmap_atlas(image, native_fullbright_water_atlas(), atlas, error), error);
    require(atlas.native_fullbright_profile && atlas.page_index == 0,
            "Water fixture did not create an actual native fullbright atlas");
    WaterRenderSource source{77, {{-64, -32, -16}, {64, 32, 16}}, 0, 1};
    WaterRenderPlan plan;
    require(plan_water_render_surfaces({&source, 1}, scene.materials, plan, error), error);
    WaterRenderMeshBinding binding;
    binding.range_ordinal = 1;
    binding.lightmap_index = 0;
    binding.mesh_bytes10_21 = std::array<std::uint8_t, 12>{2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    binding.sort_words4_6 = std::array<std::uint16_t, 2>{0, 3};
    std::array<WaterRenderVertexBinding, 4> extra;
    for (unsigned i = 0; i < 4; ++i)
    {
        extra[i].uv_at20 = {double(i) / 8, .75};
        extra[i].tangent = {1, 0, 0};
        extra[i].tangent_sign = true;
        extra[i].color = {17, 34, 51, 68};
    }
    binding.vertices = extra;
    auto before = image;
    auto before_geometry = geometry;
    const auto first_position = before.lumps[3].bytes.size() / 12, first_normal = before.lumps[0x1e].bytes.size() / 12,
               old_meshes = before.lumps[0x50].bytes.size() / 28;
    WaterBspRenderInfo info;
    require(append_water_bsp_render(plan, {&binding, 1}, image, geometry, info, error), error);
    require(info.added_vertices == 4 && info.added_meshes == 1 && !info.engine_ready &&
                info.surface_mesh_indices[0] == old_meshes,
            "Water render result claims or counts differ");
    const auto &vertex = image.lumps[0x49].bytes;
    require(vertex.size() == 128 && u32(vertex, 0) == first_position && u32(vertex, 4) == first_normal &&
                u32(vertex, 16) == 0x44332211 && u32(vertex, 28) == (0x80000000u | std::uint32_t(first_normal + 1)),
            "Native32 water position/normal/color/tangent fields differ");
    require(f32(vertex, 8) == -.5f && f32(vertex, 12) == -.5f && f32(vertex, 20) == 0 && f32(vertex, 24) == .75f,
            "Water UV pairs were swapped or replaced");
    require(u16(image.lumps[0x50].bytes, old_meshes * 28 + 8) == 3,
            "Four water vertices require inclusive last-offset3, not count4");
    require(u32(image.lumps[0x50].bytes, old_meshes * 28 + 24) == 0x00103210 &&
                image.lumps[0x50].bytes[old_meshes * 28 + 10] == 2 && u32(image.lumps[2].bytes, 28) == 0x3210,
            "Measured stock water flags/selector were not emitted");
    require(u16(image.lumps[0x52].bytes, before.lumps[0x52].bytes.size() + 6) == 3,
            "Explicit material sort metadata was discarded");
    require(u32(image.lumps[0x7b].bytes, 0) == old_meshes && u32(image.lumps[0x7b].bytes, 4) == old_meshes + 1 &&
                u32(image.lumps[0x7b].bytes, 8) == old_meshes + 1,
            "Explicit LevelInfo range ordinal was not honored");
    require(u32(image.lumps[0x0e].bytes, 40) == u32(before.lumps[0x0e].bytes, 40),
            "Water render append relocated the SOLID collision vertex base");
    for (unsigned lump : {0x10u, 0x11u, 0x12u, 0x13u, 0x47u, 0x6au, 0x6bu})
        require(image.lumps[lump].bytes == before.lumps[lump].bytes,
                "Water render append modified collision/unowned spatial bytes");
    require(std::equal(before.lumps[3].bytes.begin(), before.lumps[3].bytes.end(), image.lumps[3].bytes.begin()),
            "Water render append moved original position/collision vertices");
    auto reject = [&](WaterRenderPlan bad_plan, WaterRenderMeshBinding bad_binding, Container candidate) {
        Bytes old, new_bytes;
        require(encode_container(candidate, old, error), error);
        auto metadata = before_geometry;
        WaterBspRenderInfo unchanged;
        unchanged.first_mesh = 999;
        require(!append_water_bsp_render(bad_plan, {&bad_binding, 1}, candidate, metadata, unchanged, error) &&
                    !error.empty(),
                "Invalid water render append succeeded");
        require(encode_container(candidate, new_bytes, error) && old == new_bytes && unchanged.first_mesh == 999 &&
                    metadata.meshes.size() == before_geometry.meshes.size(),
                "Rejected water render append changed caller state");
    };
    auto bad = binding;
    (*bad.sort_words4_6)[1] = 4;
    reject(plan, bad, before);
    bad = binding;
    bad.vertices.reset();
    reject(plan, bad, before);
    bad = binding;
    bad.mesh_bytes10_21.reset();
    reject(plan, bad, before);
    bad = binding;
    bad.lightmap_index = 1;
    reject(plan, bad, before);
    bad = binding;
    bad.range_ordinal = 3;
    reject(plan, bad, before);
    bad = binding;
    (*bad.vertices)[0].tangent = {0, 0, 1};
    reject(plan, bad, before);
    auto bad_plan = plan;
    bad_plan.surfaces[0].texture_data_index = 0;
    reject(bad_plan, binding, before);
    auto no_headers = before;
    no_headers.lumps[0x53].bytes.clear();
    reject(plan, binding, no_headers);
    auto malformed_atlas = before;
    malformed_atlas.lumps[0x53].bytes[0] = 0;
    reject(plan, binding, malformed_atlas);
    malformed_atlas = before;
    malformed_atlas.lumps[0x62].bytes.pop_back();
    reject(plan, binding, malformed_atlas);
}
}
