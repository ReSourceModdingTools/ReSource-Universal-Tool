#pragma once
#include "formats/map_bsp.hpp"
#include "modules/ReBuild/map_water_spatial.hpp"
#include <array>
#include <bit>
#include <span>
#include "modules/ReBuild/map_bsp_mesh_bounds.hpp"
namespace rsr::map::bsp
{
// Lump 0x4F entries one mesh occupies. The engine draws (triCount + 1) & 0xFFFE triangles, so a mesh with an odd count
// is followed by one more triangle that repeats its last index and covers no area.
constexpr std::size_t mesh_index_rows(std::size_t triangles)
{
    return (triangles + (triangles & 1)) * 3;
}
inline void append_mesh_bounds(std::vector<std::uint8_t> &out, const MeshBoundsRow &row)
{
    const auto raw = std::bit_cast<std::array<std::uint8_t, sizeof(MeshBoundsRow)>>(row);
    out.insert(out.end(), raw.begin(), raw.end());
}
// Mesh +0x0B is a row of the cubemap sample lump 0x2A. The engine keeps 6 bits per vertex, where 63 is "no cubemap", so
// rows 0 to 62 can be addressed. A byte from this value up means none; writers store 255, as retail does.
inline constexpr std::size_t mesh_cubemap_none = 63;
// True when lump 0x51 row `mesh` contains every point and its bounding sphere radius reaches them all.
bool mesh_bounds_cover(const std::vector<std::uint8_t> &rows, std::size_t mesh, std::span<const Vec3> points);
// Closest addressable 0x2A row to a mesh bounds center, first row on ties. Without rows the engine makes one sample at
// the origin, which is row 0. The engine fixes only the encoding; the closest row is the policy RUT uses for probes too.
std::uint8_t mesh_cubemap_row(const std::vector<std::uint8_t> &cube_rows, const float (&center)[3]);
// Rows of the position lump the dry world owns: every vertex the opaque meshes and the collision trees of all models
// reach. Appended water and decal rows follow them. Collision may hold more or fewer vertices than the render meshes,
// because clip brushes and simplified faces have no render triangle of their own. Throws on a broken tree.
std::size_t dry_position_rows(const Container &image);
bool mesh_cubemap_valid(const std::vector<std::uint8_t> &cube_rows, std::uint8_t row);
// Scene triangles the native route draws, in mesh order: ascending material, scene order inside a material. A draw batch
// ends where the material sort changes, so the meshes of a sort must follow each other.
std::vector<std::size_t> render_triangle_order(const CompileResult &scene);
// World render tables with one material sort per mesh, mesh-relative indices that start at 0 and a padded index list,
// in emission order (opaque, water, decals). Undoes shared sorts for the stage validators. Returns `image` itself when
// it already has that form, otherwise `storage`. Throws when the tables do not describe such an image.
const Container &canonical_render_tables(const Container &image, Container &storage);
// Strict original source-profile validation, not a general BSP validator or an
// engine-readiness claim. Admits the transparent-tail experimental water route.
bool validate_complete_water_candidate(const Container &image, std::string &error);
// Recovers the static-prop cell objects a published water spatial graph references (ids at
// or above `meshes`) and, when the graph carries a projected-sky cell, composes that cell
// into `partition` and pins its props there. Shared by the water and decal validators.
bool recover_water_spatial_objects(const Container &image, std::size_t meshes, std::size_t prop_count,
                                   WaterPartition &partition, std::vector<WaterSpatialObject> &objects,
                                   std::vector<CompileBounds> &prop_bounds, std::string &error);
void test_map_water_candidate_validate();
}
