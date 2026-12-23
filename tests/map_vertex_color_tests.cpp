// Native byte-color persistence through editor IR, compilation and baking.
#include "formats/map_project_io.hpp"
#include "formats/map_baked_lighting.hpp"
#include <algorithm>
#include <stdexcept>
namespace rsr::map
{
void test_map_vertex_color()
{
    auto need = [](bool p, const std::string &why) {
        if (!p)
            throw std::runtime_error(why);
    };
    Editor editor;
    std::string error;
    auto terrain = make_flat_terrain_grid(1, 1, 64, "authored/color");
    terrain.vertices[0].color = {32, 64, 96, 255};
    terrain.vertices[1].color = {16, 192, 128, 64};
    terrain.vertices[2].color = {127, 0, 255, 1};
    const auto input = terrain;
    need(editor.add_terrain(terrain, error) != 0, error);
    std::string encoded;
    need(serialize_project(editor.document(), encoded, error), error);
    Document roundtrip;
    need(parse_project(encoded, roundtrip, error), error);
    for (unsigned i = 0; i < 4; ++i)
        need(roundtrip.terrains[0].vertices[i].color == input.vertices[i].color, "Project lost nativeRGBA bytes");
    CompileOptions options;
    options.plan_lightmap_charts = false;
    auto scene = compile_scene(roundtrip, options);
    need(scene.success, "Colored source did not compile");
    bsp::Container base;
    bsp::GeometryInfo geometry;
    need(bsp::emit_geometry(scene, base, geometry, error), error);
    need(bsp::emit_single_cell_world(geometry, base, error), error);
    std::vector<bsp::EntitySidecar> entities;
    need(bsp::emit_entities(roundtrip, base, entities, error), error);
    need(bsp::validate_authored_candidate(base, error), error);
    for (std::size_t t = 0; t < scene.world_triangles.size(); ++t)
        for (unsigned j = 0; j < 3; ++j)
            need(std::equal(scene.world_triangles[t].vertices[j].color.begin(),
                            scene.world_triangles[t].vertices[j].color.end(),
                            base.lumps[0x47].bytes.begin() + (t * 3 + j) * 20 + 16),
                 "Native unlit emitter replacedRGBA");
    bsp::Container baked;
    bsp::GeometryInfo baked_geometry;
    BakedLightingInfo lighting;
    BakedLightingOptions bake;
    bake.workers = 1;
    bake.luxel_size = 64;
    need(bake_native_lighting(scene, base, geometry, baked, baked_geometry, lighting, error, bake), error);
    need(validate_baked_candidate(baked, error), error);
    for (std::size_t v = 0; v < scene.world_triangles.size() * 3; ++v)
        need(std::equal(base.lumps[0x47].bytes.begin() + v * 20 + 16, base.lumps[0x47].bytes.begin() + v * 20 + 20,
                        baked.lumps[0x49].bytes.begin() + v * 32 + 16),
             "Native lighting bake replacedRGBA");
    TerrainMesh refined;
    need(refine_terrain(input, refined, error), error);
    for (unsigned i = 0; i < 4; ++i)
        need(refined.vertices[i].color == input.vertices[i].color, "Refinement changed existingRGBA");
    bool colored = false;
    for (std::size_t i = 4; i < refined.vertices.size(); ++i)
        colored |= refined.vertices[i].color != std::array<std::uint8_t, 4>{255, 255, 255, 255};
    need(colored, "Refinement discarded interpolatedRGBA");
}
}
