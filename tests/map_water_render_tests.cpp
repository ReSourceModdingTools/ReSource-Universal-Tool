// Original analytic checks for the noncollision water surface planning component.
#include "modules/ReBuild/map_water_render.hpp"
#include <cmath>
#include <limits>
#include <stdexcept>

namespace rsr::map
{
void test_map_water_render()
{
    auto need = [](bool good, const std::string &why) {
        if (!good)
            throw std::runtime_error(why);
    };
    std::vector<CompileMaterial> materials{{"water/verified-provider-required", 128, 64}, {"water/other", 256, 256}};
    std::vector<WaterRenderSource> input{{19, {{-128, -64, -32}, {128, 64, 16}}, 0, 0},
                                         {21, {{256, 0, -8}, {512, 128, 24}}, 1, 1}};
    WaterRenderPlan result;
    std::string error;
    need(plan_water_render_surfaces(input, materials, result, error), error);
    need(result.surfaces.size() == 2 && !result.engine_ready && !result.native_mesh_profile_verified &&
             !result.unresolved.empty(),
         "Water plan accidentally claims native readiness");
    for (std::size_t i = 0; i < result.surfaces.size(); ++i)
    {
        auto &face = result.surfaces[i];
        need(face.object == input[i].object && face.water_row == input[i].water_row &&
                 face.texture_data_index == input[i].texture_data_index,
             "Water plan lost explicit object/row/material routing");
        for (auto &vertex : face.vertices)
            need(vertex.position.z == input[i].bounds.maximum.z && vertex.normal.z == 1 && vertex.normal.x == 0 &&
                     vertex.normal.y == 0,
                 "Water top face height/normal was changed");
        for (std::size_t t = 0; t < 6; t += 3)
        {
            auto a = face.vertices[face.indices[t]].position, b = face.vertices[face.indices[t + 1]].position,
                 c = face.vertices[face.indices[t + 2]].position;
            need(cross(b - a, c - a).z > 0, "Water surface winding is not upward");
        }
    }
    need(result.surfaces[0].vertices[0].uv[0] == -1 && result.surfaces[0].vertices[0].uv[1] == -1 &&
             result.surfaces[0].vertices[2].uv[0] == 1,
         "Water surface UV scale ignores texture dimensions");
    CompileResult compiled;
    compiled.success = true;
    compiled.materials = materials;
    for (const auto &source : input)
        compiled.water_volumes.push_back({source.object, source.bounds, source.texture_data_index});
    WaterRenderPlan compiled_plan;
    need(plan_water_render_surfaces(compiled, compiled_plan, error) && compiled_plan.surfaces.size() == 2 &&
             compiled_plan.surfaces[1].water_row == 1,
         "Compiled water volume planner adapter lost stable row order");
    compiled.success = false;
    need(!plan_water_render_surfaces(compiled, compiled_plan, error) && compiled_plan.surfaces.size() == 2,
         "Unsuccessful compilation changed water surface output");
    auto expect_failure = [&](std::vector<WaterRenderSource> bad,
                              std::vector<CompileMaterial> catalog = std::vector<CompileMaterial>{}) {
        if (catalog.empty())
            catalog = materials;
        need(!plan_water_render_surfaces(bad, catalog, result, error) && !error.empty(),
             "Invalid water plan was admitted");
        need(result.surfaces.size() == 2 && result.surfaces[0].object == 19,
             "Failed water planning modified the output");
    };
    auto bad = input;
    bad[1].object = 0;
    expect_failure(bad);
    bad = input;
    bad[1].water_row = 0;
    expect_failure(bad);
    bad = input;
    bad[0].texture_data_index = 2;
    expect_failure(bad);
    bad = input;
    bad[0].bounds.maximum.x = bad[0].bounds.minimum.x;
    expect_failure(bad);
    bad = input;
    bad[1].bounds = input[0].bounds;
    expect_failure(bad);
    bad = input;
    bad[0].bounds.minimum.x = .1;
    expect_failure(bad);
    bad = input;
    bad[0].bounds.minimum.z = std::numeric_limits<double>::quiet_NaN();
    expect_failure(bad);
    auto catalog = materials;
    catalog[0].width = 0;
    expect_failure(input, catalog);
    need(!plan_water_render_surfaces(input, materials, result, error, 1), "Water source budget was ignored");
}
}
