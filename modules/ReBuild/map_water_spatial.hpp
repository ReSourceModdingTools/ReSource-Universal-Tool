#pragma once
#include "modules/ReBuild/map_water_partition.hpp"
#include "formats/map_bsp.hpp"
#include "modules/ReBuild/map_bsp_node_fade.hpp"
namespace rsr::map
{
// Default byte budget: BSP lump sizes and offsets are u32 fields, so that is the format bound.
inline constexpr std::size_t water_spatial_max_bytes = (std::numeric_limits<std::uint32_t>::max)();
struct WaterPortalEncoding
{
    std::array<bsp::Lump, 128> lumps;
    std::size_t directed_portals{}, edges{}, intersection_blocks{};
};
// One row of lump 0x6C over an axis-aligned rectangle. side 0: the owning cell is on the positive side of the plane
// (+axis normal), side 1: on the negative side. type: 0 cell, 1 sky, 2 and 3 water (engine crossing rules).
struct PortalRow
{
    CompileBounds bounds;
    unsigned axis{};
    std::uint8_t side{}, type{};
    std::uint32_t target{};
};
struct PortalGraphCounts
{
    std::size_t edges{}, intersection_rows{};
};
// The one writer of lumps 0x6C..0x74: appends the portal planes to lump 1,
// one row per input in input order. Rows over the same rectangle share their corner references and plane, vertices are
// shared after dummy row 0, collinear overlapping sides are one edge, 0x71 holds the edge that arrives at the corner.
bool encode_portal_graph(std::span<const PortalRow> rows, std::array<bsp::Lump, 128> &lumps, PortalGraphCounts &counts,
                         std::string &error);
// Object reference of a cell's AABB tree. fade: distance after which the object is not drawn, infinite when it never
// fades or when its fade is not known (the node then stores 0xFFFF and is never culled by distance). Static props:
// bsp::tf2_visibility::prop_fades(dictionary, models), and prop_fade(row, prop_fade_floor()) for a check without models.
struct CellVisibilityReference
{
    std::uint32_t object{};
    CompileBounds bounds{};
    double fade{bsp::NodeFadeInfinite};
};
struct CellVisibilityRoot
{
    CompileBounds bounds{};
    std::vector<CellVisibilityReference> references;
};
// Writes lumps 0x25, 0x27, 0x77, 0x78 and 0x79: root i belongs to cell i, a root over more references than the u8 leaf
// count becomes a tree. The root box is grown to cover its references.
bool encode_cell_visibility(std::vector<CellVisibilityRoot> roots, std::array<bsp::Lump, 128> &lumps,
                            std::string &error, std::size_t max_bytes = water_spatial_max_bytes);
// Lump 0x27 check for a caller that has no model distances. least: the lumps encode_cell_visibility writes when every
// reference has the least fade distance the engine can give it. A stored word may be larger than that, never smaller, and
// no node may fade before its child, because the engine skips a node with its whole subtree.
bool validate_visibility_fades(const std::array<bsp::Lump, 128> &lumps, const std::array<bsp::Lump, 128> &least,
                               std::string &error);
// Original rectangular interior portals, cells and cell-BSP components.
// Owns local planes01 and lumps6A..74 only. It does NOT fabricate visibility
// roots, leaf-water records or material data. Integrator must relocate planes
// if appending to an existing plane table, then publish all components together.
bool encode_water_portals(const WaterPartition &partition, WaterPortalEncoding &out, std::string &error,
                          std::size_t max_bytes = water_spatial_max_bytes);
// Adds one visibility tree per cell with subtree totals and per-node fades. A mesh crossing a cell boundary is
// referenced by both cells, each with its bounds clipped to that cell. No mesh is cut here.
bool encode_water_spatial(const WaterPartition &partition, const bsp::GeometryInfo &geometry, WaterPortalEncoding &out,
                          std::string &error, std::size_t max_bytes = water_spatial_max_bytes);
// Transactionally replaces spatial-owned components in an existing BSP47
// geometry candidate, appending local planes and relocating both cell-BSP and
// portal plane indices. Leaf-water records, collision and LevelInfo are retained.
bool emit_water_spatial(const WaterPartition &partition, const bsp::GeometryInfo &geometry, bsp::Container &image,
                        std::string &error, std::size_t max_bytes = water_spatial_max_bytes);
// Non-mesh visibility object (e.g. a static prop) referenced next to the world meshes.
// cell < 0: referenced by every attached cell its bounds overlap after clamping to the
// attached-cell extent (cell BSP regions of boundary cells extend outward, so an object
// outside that extent belongs to the boundary cells nearest to it). cell >= 0: pinned
// to exactly that cell (required for detached cells).
struct WaterSpatialObject
{
    std::uint32_t object{};
    CompileBounds bounds{};
    std::int32_t cell{-1};
    double fade{bsp::NodeFadeInfinite}; // see CellVisibilityReference
};
bool encode_water_spatial(const WaterPartition &partition, const bsp::GeometryInfo &geometry,
                          std::span<const WaterSpatialObject> objects, WaterPortalEncoding &out, std::string &error,
                          std::size_t max_bytes = water_spatial_max_bytes);
bool emit_water_spatial(const WaterPartition &partition, const bsp::GeometryInfo &geometry,
                        std::span<const WaterSpatialObject> objects, bsp::Container &image, std::string &error,
                        std::size_t max_bytes = water_spatial_max_bytes);
// Replaces an already published water spatial profile (published = the partition whose
// planes form the tail of lump 01) with partition + objects. All-or-nothing.
bool republish_water_spatial(const WaterPartition &published, const WaterPartition &partition,
                             const bsp::GeometryInfo &geometry, std::span<const WaterSpatialObject> objects,
                             bsp::Container &image, std::string &error, std::size_t max_bytes = water_spatial_max_bytes);
// Native cell/portal values of the projected-sky profile (map_skybox_spatial.cpp):
// world cells flag 1, the sky cell flag 3, world-box apertures kind 1. The aperture target is the virtual cell numCells+1, derived per partition.
struct ProjectedSkyCellProfile
{
    std::uint16_t world_flags{world_cell_flags}, sky_flags{3};
    std::uint8_t aperture_kind{1};
};
// Appends a detached projected-sky cell to an attached world partition. When the sky box is
// disjoint from the world extent on an axis, the new cell-BSP root splits on the sky-box face
// of the widest separating axis (sky on the positive side) above the relocated world tree;
// otherwise the six sky-box halfspaces are spliced under every world leaf that can reach the box.
// Callers keep world-cell objects out of the box.
// Every world-extent face of a boundary cell becomes an outward sky aperture.
bool compose_projected_sky_partition(const WaterPartition &world, CompileBounds sky, WaterPartition &out,
                                     std::string &error, const ProjectedSkyCellProfile &profile = {});
void test_map_water_spatial();
}
