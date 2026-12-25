#pragma once
#include "formats/map_compile.hpp"
#include <array>
#include <filesystem>
#include <memory>
#include <span>
namespace rsr::map::bsp
{
struct Lump
{
    std::vector<std::uint8_t> bytes;
    std::uint32_t version{}, four_cc{};
};
// An envmap_volume: everything inside it reflects 1 chosen cubemap (formats/map_lighting_volumes.hpp).
struct CubemapVolume
{
    struct Plane
    {
        Vec3 normal; // points out of the convex
        double distance{};
    };
    ObjectId entity{};
    std::vector<std::vector<Plane>> convexes;
    CompileBounds bounds;
    double size{}, priority{};
    std::size_t row{};                  // lump 0x2A
    std::array<std::int32_t, 3> cube{}; // the position that row holds
};
struct Container
{
    std::uint32_t version{47}, map_revision{30}, max_lump{127};
    std::array<Lump, 128> lumps;
    // Compile input, never stored in the file: every writer that picks a cubemap row asks these first.
    std::shared_ptr<const std::vector<CubemapVolume>> cubemap_volumes;
};
using BspImage = Container;
// Source-analysis containers preserve verified prop render partitions. This is
// format admission only; authored compilation/publication remains strict.
enum class ContainerProfilePolicy
{
    authored,
    source_analysis
};
bool parse_container(std::span<const std::uint8_t> bytes, Container &out, std::string &error,
                     ContainerProfilePolicy = ContainerProfilePolicy::authored);
bool encode_container(const Container &image, std::vector<std::uint8_t> &out, std::string &error,
                      ContainerProfilePolicy = ContainerProfilePolicy::authored);
bool verify_container_readback(std::span<const std::uint8_t> bytes, const Container &image, std::string &error,
                               ContainerProfilePolicy = ContainerProfilePolicy::authored);
bool write_container_atomic(const std::filesystem::path &path, const Container &image, std::string &error);
struct MeshInfo
{
    CompileBounds bounds;
    std::size_t first_triangle{}, triangle_count{};
    std::uint32_t material{};
};
struct GeometryInfo
{
    CompileBounds world_bounds;
    std::vector<MeshInfo> meshes;
    std::size_t render_vertices{}, collision_vertices{}, collision_nodes{}, collision_leaf_dwords{};
    std::vector<std::string> warnings;
    // Author-facing problems tied to one object (shown in the build messages, selectable).
    std::vector<CompileDiagnostic> diagnostics;
    std::string profile{"s3-unlit-float-triangle-collision-experimental"};
    bool engine_ready{}, full_physics_parity{};
};
struct GeometryOptions
{
    std::size_t max_output_bytes{0x7fffffffu};
    bool emit_collision{true};
    std::size_t max_render_triangles_per_mesh{21845};
    bool simplify_flat_terrain{true};
    // Keep stable input object runs separate even when their materials match.
    // This retains source mesh culling granularity without reordering vertices,
    // changing shader categories, or promising portal/occlusion preservation.
    bool preserve_object_boundaries{};
    // Intermediate COLOR.a bridge only: caller must finish with native32 lighting.
    bool native32_blend_staging{};
    // Native BVH4 kind9 world-instance leaves: one per solid static prop. The engine resolves the prop model's own
    // collision. ordinal is the stored leaf word: bits 0-23 the prop's final sprp row, bits 24-30 zero, bit 31 set
    // exactly when the prop's solid byte is 7.
    struct InstanceCollision
    {
        std::uint32_t ordinal{};
        CompileBounds bounds{};
        std::uint32_t contents{};
    };
    std::vector<InstanceCollision> instance_collision;
    // Closes the world with a sky surface just inside the engine's coordinate limit (map_tool_contents.hpp world_shell).
    // The game stops when a shot leaves that range, so every playable world needs it; brush models must not have it.
    bool close_world{};
};
// Transactional: only geometry-owned lumps change on success. Emits unlit
// render vertices and one world model. No cell/visibility/entity data here.
bool emit_geometry(const CompileResult &scene, Container &image, GeometryInfo &info, std::string &error,
                   GeometryOptions options = {});
// Gives every collision surface property (lump 0x11) the flags of the texture record (lump 0x02) with its name, low
// 16 bits, as in the game's maps. Rows that name no texture keep theirs. Run after the last stage that sets them.
void match_surface_flags(Container &image);
// Spatial implementation owns its own admitted cell/visibility/level-info lumps.
bool emit_single_cell_world(const GeometryInfo &geometry, Container &image, std::string &error);
// Structural diagnostics never constitute an engine-load guarantee.
std::vector<std::string> readiness(const Container &image);
// Bounded structural validation of the emitted unlit/triangle/single-cell
// candidate profile. Success does not establish engine or physics readiness.
bool validate_candidate(const Container &image, std::string &error);
// Independent render/collision/material validation without a spatial layout
// assumption. Returns measured geometry bounds only after complete validation.
// layers_apart: the caller also runs the checks of the layers added to the world (lighting, probes, water, decals),
// which reject every lump no layer owns.
bool validate_candidate_geometry(const Container &, GeometryInfo &, std::string &error, bool layers_apart = false);
// Dispatches the original authored SOLID, decal and fluid profiles only.
bool validate_authored_candidate(const Container &image, std::string &error);
}
namespace rsr::map::bsp
{
struct EntitySidecar
{
    std::string suffix;
    std::vector<std::uint8_t> bytes;
};
// One world model and point entities only. Caller owns multi-file publication.
// warnings == nullptr: any entity or key the emitter cannot write fails the call (exact re-emission).
// warnings != nullptr: such entities/keys are left out of the entity text with a warning naming the object;
// only a missing leading worldspawn, partition profile, model-count or zipline-pairing error still fails.
bool emit_entities(const Document &document, Container &image, std::vector<EntitySidecar> &sidecars, std::string &error,
                   std::uint32_t model_count = 1, bool allow_ai_graph_nodes = false,
                   bool allow_source_environment_query_models = false,
                   std::vector<std::pair<ObjectId, std::string>> *warnings = nullptr);
}
