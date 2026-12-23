#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The S3 map cubemap texture. The loader asks the material system for "maps/<map>/cubemaps.hdr" whenever
// lump 42 holds samples, and that name is only ever resolved as materials/maps/<map>/cubemaps.hdr.vtf (0x3D8D60);
// an RPak texture of the same name is never looked up. Layout below is the one shipped maps carry (checked against
// mp_rr_desertlands_64k_x_64k and mp_rr_arena_composite):
//   VTF 7.5, flags 0x420C (clamp S/T, no LOD, envmap), frames = lump 42 rows, 6 faces per frame, image format 66
//   (BC6H unsigned), full mip chain, 2 resources: 0x30 image and "CMA" (u32 byte count, then 1 float per frame).
//   Image order: smallest mip first; per mip every frame; per frame faces +X -X +Y -Y +Z -Z in map axes with the
//   Direct3D cube face layout (the sun of desertlands decodes at its world light direction under this mapping).
//   CMA[i] = 1 / max(lum(probe SH average) + |probe sky| * lum(sky ambient), 0.001) for the light probe at sample i,
//   Rec.709 weights; the pixel shader multiplies it with the local ambient (g_cubemapSamples[id].ambient).
namespace rsr
{
struct MapCubemapVtfInfo
{
    unsigned width{}, height{}, mips{}, frames{};
    std::size_t ambient_offset{}, image_offset{}; // first CMA float; first image byte
};
// "materials/maps/<map>/cubemaps.hdr.vtf", relative to the mod (or game) root.
std::string map_cubemap_vtf_route(std::string_view map_name);
// Accepts exactly the layout above; fills `info`.
bool map_cubemap_vtf_inspect(std::span<const std::uint8_t> vtf, MapCubemapVtfInfo &info, std::string &error);
// Encodes a DX10 RGBA16F cube-array DDS (MapCubemapService::dds_bytes / map_cubemap_array_dds: per cube, per face,
// per mip) at its own resolution and mip count. The ambient table is written as 1 (no probe) until
// map_cubemap_vtf_set_ambients replaces it. workers 0 = every hardware thread.
bool map_cubemap_vtf_from_dds(std::span<const std::uint8_t> dds, unsigned workers, std::vector<std::uint8_t> &vtf,
                              std::string &error);
// Reciprocal capture ambient per lump 42 row from the compiled map's lumps: 0x2A samples, 0x65 probes, 0x68 probe
// references, 0x36 world lights (the first sky ambient record, type 5, is the sky colour).
std::vector<float> map_cubemap_ambients(std::span<const std::uint8_t> samples, std::span<const std::uint8_t> probes,
                                        std::span<const std::uint8_t> references,
                                        std::span<const std::uint8_t> world_lights);
bool map_cubemap_vtf_set_ambients(std::vector<std::uint8_t> &vtf, std::span<const float> ambients, std::string &error);
// The cubemap texture of a map whose lump 42 samples were never captured: 1 cube per sample in the map's own sky
// ambient colour (the first type 5 world light; black without one), `resolution` wide with a full mip chain and the
// capture ambients of the same lumps. Without a texture the engine has nothing of this map to bind to the samples.
bool map_cubemap_vtf_from_sky(std::span<const std::uint8_t> samples, std::span<const std::uint8_t> probes,
                              std::span<const std::uint8_t> references, std::span<const std::uint8_t> world_lights,
                              unsigned resolution, std::vector<std::uint8_t> &vtf, std::string &error);
void test_map_cubemap_vtf();
}
