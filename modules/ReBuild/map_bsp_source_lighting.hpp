#pragma once
// Original source-lighting ownership adapter. No target shader equivalence is assumed.
#include "modules/ReBuild/map_bsp_source_render_bindings.hpp"
namespace rsr::map
{
struct SourceLightmapPage
{
    std::uint32_t type{};
    std::uint16_t width{}, height{};
    std::size_t sky_offset{}, sky_bytes{}, realtime_offset{}, realtime_bytes{};
};
struct SourceLightmapMesh
{
    ObjectId object{};
    std::uint32_t source_mesh{};
    std::int16_t page{-1};
    std::size_t vertices{}, lit_vertices{};
};
struct SourceLightmapBinding
{
    std::string source_sha256, binding_lineage, headers_sha256, sky_sha256, realtime_sha256, page_ids_sha256;
    std::vector<std::uint8_t> headers, sky, realtime, page_ids;
    std::vector<SourceLightmapPage> pages;
    std::vector<SourceLightmapMesh> meshes;
    std::size_t texels{}, lit_vertices{}, unlit_vertices{}, page_id_tables{};
    std::array<std::size_t, 5> realtime_texels_by_light_count{};
    std::size_t referenced_source_light_ids{};
    bool source_bound{}, target_ready{};
    std::vector<std::string> target_blockers;
};
struct SourceLightmapOptions
{
    std::size_t memory_budget{SIZE_MAX}, texel_budget{SIZE_MAX};
    const std::atomic_bool *cancel{};
};
struct SourceRealtimeLightmapTransfer
{
    std::vector<std::uint8_t> realtime, local_light_tables, world_lights;
    std::vector<std::uint8_t> sun_visibility;
    std::size_t world_light_count{}, active_light_references{}, placeholder_light_references{};
    double maximum_visibility_error{};
};
// TF2 and S3 both retain four 6-bit IDs plus the 63-u16 lookup table. Only
// visibility storage changes: source SRGB RGBA -> native linear BC5 W x2H.
bool convert_source_realtime_lightmaps(std::span<const std::uint8_t> source, const SourceLightmapBinding &,
                                       SourceRealtimeLightmapTransfer &, std::string &);
void apply_source_sun_visibility(std::vector<std::uint8_t> &sky, const SourceLightmapBinding &,
                                 std::span<const std::uint8_t> visibility);
// Copies only bounded lighting-owned bytes from the exact source digest already
// retained by the geometry binding. Source records/UVs remain untouched.
bool bind_source_lightmaps(std::span<const std::uint8_t>, const BspSourceRenderBindings &, SourceLightmapBinding &,
                           std::string &, SourceLightmapOptions = {});
// Revalidates actual source bytes and every bound UV/page, then compares owned
// page payloads, descriptors and hashes. Atomic producer success is not a target bake.
bool validate_source_lightmap_binding(std::span<const std::uint8_t>, const BspSourceRenderBindings &,
                                      const SourceLightmapBinding &, std::string &, SourceLightmapOptions = {});
// Deliberate strict gate: callers must not replace unresolved source realtime
// data with a white/sentinel atlas or label a sky-only conversion complete.
bool require_source_lightmap_target_transfer(const SourceLightmapBinding &, std::string &);
int run_map_source_lightmap_bindings_cli(const std::vector<std::string> &);
}
