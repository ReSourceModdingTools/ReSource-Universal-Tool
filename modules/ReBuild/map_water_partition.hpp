#pragma once
#include "modules/ReBuild/bsp_visibility_format.hpp"
#include "formats/map_compile.hpp"
#include <span>

namespace rsr::map
{
// Native world-cell row flags word (lump 0x6B third u16) written by every RUT world cell:
// the single-cell emitter, water partitions and the projected-sky profile's world cells.
inline constexpr std::uint16_t world_cell_flags = 1;
struct WaterPartitionVolume
{
    CompileBounds bounds;
    std::int16_t water_index{};
};
struct WaterPartitionCell
{
    CompileBounds bounds;
    std::int16_t water_index{-1};
    // Native cell-row flags word (third u16 of the lump 0x6B row).
    std::uint16_t flags{};
    // Detached cells are not part of the axis-aligned world tiling (no adjacency);
    // only objects explicitly pinned to them are referenced (e.g. a projected-sky box).
    bool detached{};
};
struct WaterPartitionPortal
{
    std::uint32_t first_cell{}, second_cell{};
    unsigned axis{};
    CompileBounds bounds;
    // 0: two-way cell adjacency. Nonzero: one-way outward aperture from first_cell's
    // face; this value is the portal record's kind byte and second_cell its raw target field.
    std::uint8_t aperture_kind{};
};
struct WaterPartition
{
    std::vector<WaterPartitionCell> cells;
    std::vector<WaterPartitionPortal> portals;
    // Native float4 planes and 8-byte {plane index,first child} nodes. Child0
    // is positive; child1 negative. A terminal is {FFFFFFFF,cell index}.
    // Plane indices are local; integrating an existing plane lump must relocate.
    std::vector<std::uint8_t> planes, cell_bsp_nodes;
};
// Original bounded axis-aligned partition. Fluid volumes are validated (no positive-volume overlap,
// exact float32 bounds inside the world) but never cut cells and never set a cell water index,
// matching retail S3 depth-blend water maps. max_cells bounds the grid (cells are u16 visibility rows).
// Portals are a host adjacency plan; their native polygon encoding is separate.
bool partition_water_cells(CompileBounds world, std::span<const WaterPartitionVolume> volumes, WaterPartition &out,
                           std::string &error, std::size_t max_cells = visibility_format::u16_none);
// Axis-aligned cell grid cut at the world bounds and every boundary box face, with adjacency
// portals and a native median-plane cell BSP. Refuses boxes outside the world and grids over max_cells.
bool partition_axis_cells(CompileBounds world, std::span<const CompileBounds> boundaries, WaterPartition &out,
                          std::string &error, std::size_t max_cells = visibility_format::u16_none);
void test_map_water_partition();
}
