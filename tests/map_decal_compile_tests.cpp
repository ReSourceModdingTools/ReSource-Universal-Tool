// Authored non-SOLID decal and combined decal/water compilation fixtures.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include "modules/ReBuild/map_decal_compile.hpp"
#include "modules/ReBuild/map_water_candidate_validate.hpp"
#include "modules/ReBuild/map_water_profile.hpp"
#include "modules/ReBuild/map_water_pipeline.hpp"
#include "modules/ReBuild/map_water_document.hpp"
#include "formats/map_decal_tool.hpp"
#include "formats/shader_vertex_alpha.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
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
Bytes encoded(const Container &image)
{
    Bytes out;
    std::string error;
    need(encode_container(image, out, error), error);
    return out;
}
Bytes shader(const std::string &source, const char *target)
{
    Microsoft::WRL::ComPtr<ID3DBlob> code, log;
    need(SUCCEEDED(D3DCompile(source.data(), source.size(), "decal_alpha", nullptr, nullptr, "main", target, 0, 0, &code,
                              &log)),
         log ? static_cast<const char *>(log->GetBufferPointer()) : "Decal alpha shader did not compile");
    const auto *bytes = static_cast<const std::uint8_t *>(code->GetBufferPointer());
    return {bytes, bytes + code->GetBufferSize()};
}
// The direction comes from the shaders' arithmetic, whatever interpolant carries the alpha.
void test_vertex_alpha_opacity()
{
    const auto vertex = shader("struct O{float2 uv:TEXCOORD2;float2 extra:TEXCOORD6;float4 p:SV_Position;};"
                               "O main(float3 p:POSITION,float4 c:COLOR,float2 uv:TEXCOORD0){"
                               "O o;o.uv=uv;o.extra=float2(c.r,c.a);o.p=float4(p,1);return o;}",
                               "vs_5_0");
    const auto opacity = [&](const std::string &alpha) {
        return vertex_alpha_opacity(
            vertex, shader("Texture2D t:register(t0);Texture2D m:register(t1);SamplerState s:register(s0);"
                           "cbuffer c:register(b0){float ramp;float scale;};"
                           "float4 main(float2 uv:TEXCOORD2,float2 extra:TEXCOORD6):SV_Target0{"
                           "float4 base=t.Sample(s,uv);float mask=m.Sample(s,uv).r;float a=extra.y;return float4(base.rgb," +
                               alpha + ");}",
                           "ps_5_0"));
    };
    need(opacity("(1-saturate(ramp*mask-ramp+a*(1+ramp)))*base.a*scale") == VertexAlphaOpacity::Falls,
         "Blend-to-transparent alpha direction was not found");
    need(opacity("base.a*a*scale") == VertexAlphaOpacity::Rises, "Vertex alpha multiply direction was not found");
    need(opacity("base.a*scale*(1+0*extra.x)") == VertexAlphaOpacity::Unused, "Unused vertex alpha was given a direction");
    need(opacity("base.a*a*(1-a)") == VertexAlphaOpacity::Unknown, "A 2-way vertex alpha was given 1 direction");
    need(unpainted_vertex_alpha(VertexAlphaOpacity::Falls) == 0 && unpainted_vertex_alpha(VertexAlphaOpacity::Rises) == 255,
         "Unpainted decal alpha does not show the decal");
}
}
void test_map_decal_compile()
{
    test_vertex_alpha_opacity();
    {
        Editor source;
        source.add_box({-32, -32, -8}, {32, 32, 0}, "author/ground");
        DecalOptions options;
        options.material = "world/decal/sign_warning_yellow";
        options.width = 16;
        options.height = 16;
        TerrainMesh decal;
        std::string error;
        need(generate_decal_mesh({0, 0, 0}, {0, 0, 1}, options, decal, error), error);
        need(source.add_terrain(decal, error) != 0, error);
        CompileOptions compile;
        compile.plan_lightmap_charts = false;
        auto scene = compile_scene(source.document(), compile);
        need(scene.success && scene.world_triangles.size() == 12 && scene.collision_primitives.size() == 1 &&
                 scene.decal_triangles.size() == 2,
             "Decal authoring leaked into SOLID geometry/collision or disappeared");
        need(scene.chart_plans.empty(), "Disabled decal charts unexpectedly appeared");
        for (const auto &triangle : scene.decal_triangles)
        {
            need(triangle.material < scene.materials.size() &&
                     scene.materials[triangle.material].name == options.material,
                 "Scene compilation lost decal material identity");
            for (const auto &vertex : triangle.vertices)
                need(vertex.uv[0] >= 0 && vertex.uv[0] <= 1 && vertex.uv[1] >= 0 && vertex.uv[1] <= 1 &&
                         vertex.normal.z == 1,
                     "Scene compilation lost decal UV/normal attributes");
        }
        // An authored decal without paint takes the alpha its material shows at; paint and imported decals are kept.
        {
            auto authored = source.document();
            auto &mesh = authored.terrains[0];
            auto sized = compile;
            CompileMaterial shown;
            shown.name = options.material;
            shown.unpainted_alpha = 0;
            sized.material_dimensions = {shown};
            const auto alpha = [&](std::uint8_t expected) {
                const auto compiled = compile_scene(authored, sized);
                return compiled.success && compiled.decal_triangles.size() == 2 &&
                       std::all_of(compiled.decal_triangles.begin(), compiled.decal_triangles.end(), [&](const auto &t) {
                           return std::all_of(t.vertices.begin(), t.vertices.end(),
                                              [&](const auto &v) { return v.color[3] == expected; });
                       });
            };
            need(alpha(255), "A decal with no editor source lost its stored alpha");
            mesh.decal_source = decal_source({0, 0, 0}, {0, 0, 1}, options);
            need(mesh.decal_source.valid && alpha(0), "An unpainted decal did not take its material's alpha");
            for (auto &v : mesh.vertices)
                v.color[3] = 90;
            need(alpha(90), "A painted decal lost its paint");
        }
        auto malformed = source.document();
        malformed.terrains[0].triangles[0].indices[0] = 9999;
        auto failed = compile_scene(malformed, compile);
        // An unreadable decal mesh is left out with a warning naming it; the build does not fail.
        need(failed.success && failed.decal_triangles.empty() &&
                 std::any_of(failed.diagnostics.begin(), failed.diagnostics.end(),
                             [&](const auto &d) {
                                 return d.severity == CompileDiagnostic::Severity::Warning &&
                                        d.object == malformed.terrains[0].id;
                             }),
             "Malformed decal mesh was not left out with a warning");
        compile.max_triangles = 13;
        failed = compile_scene(source.document(), compile);
        need(!failed.success && failed.world_triangles.empty() && failed.decal_triangles.empty(),
             "Combined SOLID/decal triangle cap was bypassed");
    }
    for (bool water : {false, true})
    {
        Editor editor;
        editor.add_box({-128, -128, -8}, {128, 128, 0}, "author/ground");
        editor.add_point_entity("info_player_start", {80, 80, 16});
        auto document = editor.document();
        std::string error;
        if (water)
        {
            ObjectId object;
            need(make_water_volume(document, {{-64, -32, 0}, {-16, 32, 32}}, "world/water/water_dirty_01_depth_blend",
                                   object, error),
                 error);
        }
        CompileOptions options;
        options.plan_lightmap_charts = false;
        auto scene = compile_scene(document, options);
        need(scene.success, "Decal fixture scene compile failed");
        auto material = static_cast<std::uint32_t>(scene.materials.size());
        scene.materials.push_back({"world/decal/sign_warning_yellow", 256, 256});
        WaterDocumentInput input;
        need(collect_water_volumes(document, input, error), error);
        Container image;
        GeometryInfo geometry;
        need(emit_geometry(scene, image, geometry, error), error);
        need(emit_single_cell_world(geometry, image, error), error);
        std::vector<EntitySidecar> sidecars;
        need(emit_entities(input.solid_document, image, sidecars, error), error);
        WaterPipelineInfo waterinfo;
        if (water)
        {
            S3WaterProfileBindings bindings;
            need(make_s3_depth_blend_water_profile(scene, bindings, error), error);
            need(compile_water_pipeline(scene, geometry, image, bindings.meshes, bindings.opaque_row_words, waterinfo,
                                        error),
                 error);
        }
        auto original = image;
        auto originalgeometry = geometry;
        auto before = encoded(image);
        CompileTriangle a, b;
        a.material = b.material = material;
        a.object = b.object = 100;
        a.terrain = b.terrain = true;
        std::array<Vec3, 4> points{{{-8, -8, 1}, {8, -8, 1}, {8, 8, 1}, {-8, 8, 1}}};
        std::array<std::array<double, 2>, 4> uv{{{0, 0}, {1, 0}, {1, 1}, {0, 1}}};
        for (unsigned j = 0; j < 3; ++j)
        {
            a.vertices[j] = {points[j], {0, 0, 1}, uv[j]};
            auto k = std::array<unsigned, 3>{0, 2, 3}[j];
            b.vertices[j] = {points[k], {0, 0, 1}, uv[k]};
        }
        const std::array<std::uint8_t, 4> paint{10, 20, 30, 0};
        for (auto *t : {&a, &b})
            for (auto &v : t->vertices)
                v.color = paint;
        std::array<CompileTriangle, 2> triangles{a, b};
        DecalCompileInfo info;
        need(append_decal_bsp(triangles, image, geometry, info, error, water ? &waterinfo.partition : nullptr),
             "Decal append failed: " + error);
        need(info.structural_ready && !info.engine_ready && info.added_triangles == 2 && info.added_meshes == 1 &&
                 info.added_vertices == 6,
             "Decal statistics/readiness incorrect");
        need(validate_complete_decal_candidate(image, error), "Decal candidate validation failed: " + error);
        std::size_t painted = 0;
        for (std::size_t at = 0; at + 32 <= image.lumps[0x49].bytes.size(); at += 32)
            painted += word(image.lumps[0x49].bytes, at + 16) == 0x001e140au;
        need(painted == 6, "Decal vertex colour was not written");
        if (water)
            need(validate_complete_water_candidate(image, error), "Combined decal/water validation failed: " + error);
        for (auto id : {0x10, 0x11, 0x12, 0x13, 0x24})
            need(image.lumps[id].bytes == original.lumps[id].bytes,
                 "Decal compilation changed fluid/solid collision or leaf records");
        need(std::equal(original.lumps[3].bytes.begin(), original.lumps[3].bytes.end(), image.lumps[3].bytes.begin()),
             "Decal compilation changed original collision positions");
        need(word(image.lumps[0x7b].bytes, 0) == 1 && word(image.lumps[0x7b].bytes, 4) == 2 &&
                 word(image.lumps[0x7b].bytes, 8) == (water ? 3u : 2u),
             "Decal interval insertion failed");
        need(geometry.meshes[1].material == material &&
                 (!water || geometry.meshes[2].material == originalgeometry.meshes[1].material),
             "Decal insertion lost water identity");
        auto bytes = encoded(image);
        Container readback;
        need(parse_container(bytes, readback, error) && validate_complete_decal_candidate(readback, error), error);
        auto reject = [&](const char *label, Container bad) {
            auto saved = encoded(bad);
            need(saved != bytes, std::string("No-op decal negative fixture: ") + label);
            need(!validate_complete_decal_candidate(bad, error) && !error.empty(),
                 std::string("Malformed decal candidate accepted: ") + label);
            need(encoded(bad) == saved, "Decal validator changed malformed image");
        };
        auto bad = image;
        put(bad.lumps[0x49].bytes, water ? 4 * 32 : 0, 0xffffffff);
        reject("position-index", bad);
        bad = image;
        put(bad.lumps[0x7b].bytes, 4, 0);
        reject("decal-range", bad);
        bad = image;
        put(bad.lumps[0x50].bytes, 28 + 24, 0x400);
        reject("solid-decal-flags", bad);
        bad = image;
        put(bad.lumps[0x49].bytes, (water ? 4 * 32 : 0) + 20, std::bit_cast<std::uint32_t>(.75f));
        reject("atlas-uv", bad);
        bad = image;
        put(bad.lumps[0x78].bytes, 0, 9999);
        reject("visibility-reference", bad);
        if (water)
        {
            bad = image;
            put(bad.lumps[0x24].bytes, 0, std::bit_cast<std::uint32_t>(31.f));
            reject("water-collision-height", bad);
        }
        auto reject_input = [&](std::array<CompileTriangle, 2> invalid) {
            auto target = original;
            auto metadata = originalgeometry;
            DecalCompileInfo sentinel;
            sentinel.engine_ready = true;
            need(
                !append_decal_bsp(invalid, target, metadata, sentinel, error, water ? &waterinfo.partition : nullptr) &&
                    !error.empty() && encoded(target) == before && sentinel.engine_ready,
                "Invalid decal input changed output or was accepted");
        };
        auto invalid = triangles;
        invalid[0].material = invalid[1].material = 0;
        reject_input(invalid);
        // Repairable input compiles and is reported: degenerate UVs get a perpendicular tangent, a zero normal
        // takes the face normal.
        auto repaired = [&](std::array<CompileTriangle, 2> input) {
            auto target = original;
            auto metadata = originalgeometry;
            DecalCompileInfo info;
            need(append_decal_bsp(input, target, metadata, info, error, water ? &waterinfo.partition : nullptr) &&
                     info.added_triangles == 2 && info.warnings.size() > 3,
                 "Repairable decal input was refused or repaired silently");
        };
        invalid = triangles;
        invalid[0].vertices[1].uv = invalid[0].vertices[0].uv;
        repaired(invalid);
        invalid = triangles;
        invalid[0].vertices[0].normal = {0, 0, 0};
        repaired(invalid);
        // A tangent the source vertex carries (an imported map) is written across its normal with its own binormal
        // sign, where the UVs give +X and a positive sign. A carried tangent along the normal gives no direction,
        // so that vertex keeps the UV tangent like every vertex that carries none.
        {
            const std::size_t first = water ? 4 * 32 : 0;
            auto compiled = [&](std::array<CompileTriangle, 2> input, DecalCompileInfo &result) {
                auto target = original;
                auto metadata = originalgeometry;
                need(append_decal_bsp(input, target, metadata, result, error, water ? &waterinfo.partition : nullptr) &&
                         validate_complete_decal_candidate(target, error),
                     "Decal with source tangents failed: " + error);
                return target;
            };
            auto packed = [&](const Container &c, std::size_t vertex) {
                return word(c.lumps[0x49].bytes, first + vertex * 32 + 28);
            };
            auto row = [&](const Container &c, std::size_t vertex) {
                std::array<float, 3> out{};
                for (std::size_t n = 0; n < 3; ++n)
                    out[n] = std::bit_cast<float>(
                        word(c.lumps[0x1e].bytes, std::size_t(packed(c, vertex) & 0x7fffffffu) * 12 + n * 4));
                return out;
            };
            auto source = triangles;
            source[0].vertices[1].tangent = {0.f, .8f, .6f, -1.f};
            source[0].vertices[2].tangent = {0.f, 0.f, 1.f, -1.f};
            DecalCompileInfo kept;
            const auto target = compiled(source, kept);
            // Emitted clockwise: source vertex 1 is the third vertex of its triangle.
            constexpr std::size_t emitted = 2;
            const auto tangent = row(target, emitted);
            need(std::abs(tangent[0]) < 1e-6f && std::abs(tangent[1] - 1) < 1e-6f && std::abs(tangent[2]) < 1e-6f &&
                     (packed(target, emitted) & 0x80000000u) && !(packed(image, emitted) & 0x80000000u),
                 "Decal vertex lost the tangent or binormal sign it carries");
            for (std::size_t vertex = 0; vertex < 6; ++vertex)
                need(vertex == emitted ||
                         (packed(target, vertex) == packed(image, vertex) && row(target, vertex) == row(image, vertex)),
                     "Decal vertex without a usable carried tangent lost its UV tangent");
            need(kept.warnings == info.warnings, "A carried decal tangent was reported as a repair");
            // Carried on all 3 corners, the tangent needs no UV direction: collapsed UVs are no repair there.
            source = triangles;
            source[0].vertices[1].uv = source[0].vertices[0].uv;
            for (auto &vertex : source[0].vertices)
                vertex.tangent = {0.f, 1.f, 0.f, 1.f};
            compiled(source, kept);
            need(kept.warnings == info.warnings, "Decal carrying tangents reported a missing UV direction");
        }
        if (water)
        {
            auto target = original;
            auto metadata = originalgeometry;
            DecalCompileInfo sentinel;
            need(!append_decal_bsp(triangles, target, metadata, sentinel, error, nullptr) && encoded(target) == before,
                 "Water candidate accepted absent partition metadata");
        }
    }
}
}
