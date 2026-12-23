#pragma once
#include "formats/light_mask.hpp"
#include "formats/map_document.hpp"
#include "foundation/map_parallel.hpp"
#include "formats/map_worldlight_rows.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>
namespace rsr::map
{
struct CompileDiagnostic
{
    enum class Severity
    {
        Warning,
        Error
    };
    Severity severity;
    ObjectId object{};
    std::string message;
};
// Light a surface sends back, read from its own textures.
struct CompileSurfaceColor
{
    std::array<float, 3> albedo{}; // mean linear colour of the visible part
    float coverage{1};             // share of the surface that is not cut out or see-through
    bool two_sided{};
};
struct CompileMaterial
{
    std::string name;
    std::uint32_t width{256}, height{256};
    // False for tool surfaces (world_material_editor_only minus the unassigned placeholder, which stays drawn with
    // the missing-material look): their faces are collision, navigation and lighting occluders only, with no
    // render mesh, as tool faces are in the engine.
    bool drawn{true};
    // Surface type ids (map_surface_types.hpp) of the material's collision: footsteps, impacts and physics. A
    // two-layer blend has a second type for the triangles where vertex alpha paints the other layer.
    std::uint8_t surface_id{};
    std::optional<std::uint8_t> low_alpha_surface_id;
    // COLOR.a at which the material's shaders draw a decal in full (unpainted_vertex_alpha): authored decals that
    // carry no vertex paint are written with it.
    std::uint8_t unpainted_alpha{255};
    // Empty when the textures could not be read: the surface blocks light but sends none on. A two-layer blend has the
    // colour of its painted layer too.
    std::optional<CompileSurfaceColor> color, top_color;
    // Nothing behind a surface of this material shows through it: known to draw solid, without blending or cutouts.
    bool opaque{};
    // Which parts of a cutout or see-through surface stop light. Empty: all of it does.
    std::shared_ptr<const LightMask> light_mask;
};
// Brush face texture projection in texels (divide by the material's texture size for 0-1 UVs). The single
// definition used by map compile; viewers call it so displayed brush UVs match the compiled map.
std::array<double, 2> brush_texel_uv(Vec3 point, Vec3 face_normal, const UVProjection &uv);
struct CompileVertex
{
    Vec3 position, normal;
    std::array<double, 2> uv{};
    std::array<std::uint8_t, 4> color{255, 255, 255, 255};
    std::array<float, 4> material_weights{1, 0, 0, 0};
    // TerrainVertex::tangent of the source vertex: xyz = unit tangent in world space, w = +1 or -1 for the binormal
    // sign. All 0 = none, the writer derives the tangent from the UVs.
    std::array<float, 4> tangent{};
};
// What a BSP writer stores for a vertex that carries a tangent (CompileVertex::tangent, TerrainVertex::tangent). The
// engine keeps a tangent as an angle around the vertex normal plus the binormal sign,
// so the direction is taken across the normal and made unit, and negative is bit 31 of the vertex's tangent word.
// Nothing when the vertex carries none, or when its direction lies along the normal within the float32 rounding it
// is stored in: the writer then derives the tangent from the UVs as for any other vertex.
struct CarriedTangent
{
    Vec3 direction;
    bool negative{};
};
inline std::optional<CarriedTangent> carried_tangent(const std::array<float, 4> &tangent, Vec3 normal)
{
    if (tangent == std::array<float, 4>{})
        return std::nullopt;
    const Vec3 stored{tangent[0], tangent[1], tangent[2]};
    const auto axis = normalized(normal);
    const auto across = stored - axis * dot(stored, axis);
    const double size = length(across);
    if (!std::isfinite(size) || !(length(axis) > 0) ||
        !(size > length(stored) * std::numeric_limits<float>::epsilon()))
        return std::nullopt;
    return CarriedTangent{across * (1 / size), tangent[3] < 0};
}
struct CompileTriangle
{
    std::array<CompileVertex, 3> vertices;
    std::uint32_t material{};
    ObjectId object{};
    bool terrain{};
    // Bound two-layer terrain blend: material_weights[1] of each vertex is the top layer's weight (COLOR.a).
    bool layer_blend{};
    std::array<int, 3> surface_flags{};
    bool has_surface_flags{};
    std::array<float, 3> preview_light{};
    std::size_t nearest_light{(std::numeric_limits<std::size_t>::max)()};
    GameplayContents gameplay_contents{};
    std::uint32_t contents{1}; // what the triangle blocks: solid, or the mask of its clip surface (map_tool_contents.hpp)
    // Surface type a clip takes from the drawn geometry it covers, instead of its material's own.
    std::optional<std::uint8_t> covered_surface_id;
};
// Collision contents mask of a triangle as the map file stores it.
inline std::uint32_t triangle_contents(const CompileTriangle &triangle)
{
    return triangle.contents | gameplay_contents_bits(triangle.gameplay_contents);
}
// COLOR.a of a corner as the map file stores it.
inline std::uint8_t compile_vertex_alpha(const CompileTriangle &triangle, std::size_t corner)
{
    const auto &v = triangle.vertices[corner];
    return triangle.layer_blend
               ? static_cast<std::uint8_t>(std::lround(std::clamp(v.material_weights[1], 0.f, 1.f) * 255))
               : v.color[3];
}
// Surface type a triangle collides with. The game's maps give a blend triangle the material's surfaceProp when the
// mean COLOR.a of its corners is at least half of the 8-bit range (128), and its surfaceProp2 below that.
inline std::uint8_t triangle_surface_id(const CompileMaterial &material, const CompileTriangle &triangle)
{
    if (triangle.covered_surface_id)
        return *triangle.covered_surface_id;
    if (!material.low_alpha_surface_id)
        return material.surface_id;
    unsigned sum = 0;
    for (std::size_t j = 0; j < triangle.vertices.size(); ++j)
        sum += compile_vertex_alpha(triangle, j);
    return sum >= 128 * triangle.vertices.size() ? material.surface_id : *material.low_alpha_surface_id;
}
struct CompileBounds
{
    Vec3 minimum, maximum;
};
struct CompileWaterVolume
{
    ObjectId object{};
    CompileBounds bounds;
    std::uint32_t material{};
};
struct CollisionPlane
{
    Vec3 normal;
    double distance{};
};
struct CompileCollision
{
    enum class Kind
    {
        ConvexBrush,
        TerrainTriangles
    };
    Kind kind{};
    ObjectId object{};
    CompileBounds bounds;
    std::size_t first_triangle{}, triangle_count{};
    std::vector<CollisionPlane> planes;
};
// Host-side BVH adapter, NOT an engine node layout. Leaf indices address
// collision_primitives directly; original builder's leaf DWORD field is adapted.
struct CompileBvhNode
{
    std::array<std::int16_t, 24> bounds{};
    int childType0{}, childType1{}, childType2{}, childType3{};
    std::uint32_t index0{}, index1{}, index2{}, index3{};
};
struct CompileLight
{
    ObjectId object{};
    Vec3 position;
    std::array<float, 3> color{1, 1, 1};
    double intensity{300};
    worldlights::AuthoredLight authored;
};
// Object-scoped authored material stack. Weights remain separate from source
// vertex color; a native blend provider must explicitly consume them.
struct CompileTerrainBlend
{
    ObjectId object{};
    std::vector<std::uint32_t> material_slots;
    bool provider_bound{};
};
struct CompileTerrainBlendProvider
{
    ObjectId object{}; // Zero matches any object with these exact ordered layers.
    std::array<std::string, 2> layers;
    // package: packed descriptor file; empty when the material is generated into the map's private package.
    std::string material, package;
};
bool load_terrain_blend_provider(const std::filesystem::path &, CompileTerrainBlendProvider &, std::string &error);
struct CompileChartPlan
{
    ObjectId object{};
    int x{}, y{}, width{}, height{};
};
// Where the game lights 1 placed model: it takes the light probe nearest to origin. The box (center and half axes) is
// the space the model fills, which that probe speaks for.
struct CompileLightSpace
{
    Vec3 origin{}, center{};
    std::array<Vec3, 3> half{};
};
// Triangles of a model as light meets them (its coarsest level of detail, which keeps the shape), with the colour of
// each in every skin.
struct CompileModelSurface
{
    std::string model;
    std::vector<std::array<std::array<float, 3>, 3>> triangles;
    std::vector<std::vector<CompileSurfaceColor>> skins;
    // What lets light through, for models that have such surfaces: the texture coordinates of each triangle, the masks
    // in use, and for each skin the mask of each triangle (no_mask: it stops all light). Empty for solid models and skins.
    static constexpr std::uint32_t no_mask = 0xffffffffu;
    std::vector<std::array<std::array<float, 2>, 3>> uvs;
    std::vector<std::shared_ptr<const LightMask>> masks;
    std::vector<std::vector<std::uint32_t>> skin_masks;
};
// 1 placed model that stands still. A model point p is at origin + (axes . p) * scale.
struct CompileModelInstance
{
    ObjectId entity{};
    std::uint32_t model{}; // index into CompileResult::model_surfaces
    std::uint32_t skin{};
    Vec3 origin{};
    std::array<Vec3, 3> axes{};
    double scale{1};
    std::array<float, 3> tint{1, 1, 1};
};
class SurfaceLight; // modules/ReBuild/map_baked_bounce.hpp
struct CompileOptions
{
    unsigned workers{};
    std::size_t parallel_memory_budget{}; // 0: RAM available when the compile starts
    const std::atomic_bool *cancel{};
    // 0: no caller cap; memory admission and the collision child-index range still bound the compile.
    std::size_t max_triangles{}, max_collision_primitives{}, max_materials{}, max_lights{};
    std::size_t terrain_batch_triangles{128};
    std::vector<CompileMaterial> material_dimensions;
    bool plan_lightmap_charts{true}, preview_lighting{};
    double luxel_size{32};
    int atlas_limit{4096}, chart_gutter{2};
    std::vector<CompileTerrainBlendProvider> terrain_blend_providers;
};
struct CompileResult
{
    bool success{};
    ParallelStats parallel;
    std::vector<CompileTriangle> world_triangles;
    // Surface overlays never participate in SOLID triangle collision.
    std::vector<CompileTriangle> decal_triangles;
    // Brushes made only of clip surfaces: collision for the actors their contents name. They are never drawn and
    // light, bullets and sight pass them, so they stay out of world_triangles and collision_primitives.
    // first_triangle of a volume indexes clip_triangles.
    std::vector<CompileTriangle> clip_triangles;
    std::vector<CompileCollision> clip_volumes;
    std::vector<CompileMaterial> materials;
    std::vector<CompileTerrainBlend> terrain_blends;
    // Fluid volumes stay separate from solid triangles and collision primitives.
    std::vector<CompileWaterVolume> water_volumes;
    std::vector<CompileCollision> collision_primitives;
    std::vector<CompileBvhNode> collision_bvh;
    double collision_quantum{1};
    std::vector<CompileLight> lights;
    std::vector<Vec3> probe_markers; // info_lightprobe origins: the bake samples a light probe at each
    std::vector<CompileLightSpace> lit_models; // placed model entities: the bake gives each its own light probe
    std::vector<CompileModelSurface> model_surfaces;
    std::vector<CompileModelInstance> model_instances; // static props: they shade the sky and send light on
    // The solved light of the world. Set for a bake of parts of the same map, which then takes it instead of solving.
    std::shared_ptr<const SurfaceLight> surface_light;
    std::vector<CompileChartPlan> chart_plans;
    int atlas_width{}, atlas_height{};
    std::vector<CompileDiagnostic> diagnostics;
    // Technical compiler notes (build details and receipt only, never author-facing messages).
    std::vector<std::string> notes;
    std::vector<std::string> provenance;
    struct Sun
    {
        Vec3 direction{};
        std::array<double, 3> rgb{};
        bool enabled{};
        Vec3 origin{};                  // light_environment origin (retail ambient and sun rows carry it)
        std::array<double, 3> ambient{}; // linear _ambient (or _ambientHDR); zero when absent
    } sun;
};
// For each world triangle the mask of what it stops of light, null when it stops all of it. Empty when every one does.
// A brush whose drawn faces are all see-through is a fence or a window: its undrawn faces stop nothing.
std::vector<const LightMask *> world_light_masks(const CompileResult &scene);
// Validated, deterministic geometry/collision/lighting-plan intermediate.
// Does not assemble Apex BSP lumps, compile visibility, or bake engine lightmaps.
CompileResult compile_scene(const Document &document, CompileOptions options = {});
// Reuses immutable compiled geometry/BVH. Lighting fields are committed only
// after every CPU task succeeds; cancellation leaves their old values intact.
bool compute_map_preview_lighting_cpu(CompileResult &scene, CompileOptions options, std::string &error);
void test_map_compile_parallel();
void test_map_vertex_color();
}
