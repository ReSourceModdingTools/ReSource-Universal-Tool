#pragma once
#include "formats/map_document.hpp"
#include "foundation/core.hpp"
#include <array>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace rsr::map
{
// Projection boxes for env_cubemap reflections. A cubemap is an image taken from 1 point, so a flat reflection looks
// infinitely far away. With a box the reflected ray is followed to the box wall and the image is read towards that
// point as seen from the capture point, so walls and floors line up with the room.
//
// Keys on env_cubemap: "mins" and "maxs" (the box relative to the origin, turned by "angles"), or the fit key below,
// which takes the box from the room around the entity when the map is built. Neither: no box, nothing changes.
inline constexpr const char *cubemap_projection_fit_key = "_resource_projection_fit";
// 1 per cubemap sample row (BSP lump 0x2A), in row order.
struct CubemapProjection
{
    bool enabled{};
    std::array<Vec3, 3> axes{Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}}; // unit box axes in the world
    Vec3 center, half;                                                      // world center, half size along the axes
    Vec3 origin;                                                            // where the cubemap was captured
};
struct CubemapProjectionReport
{
    std::vector<std::pair<ObjectId, std::string>> problems; // boxes that cannot be used, tied to their entity
    std::vector<std::string> notes;
};
// True when an env_cubemap of the document asks for a box.
bool cubemap_projection_authored(const Document &document);
// The sample row of every env_cubemap that has one: the row its origin rounds to. Entities that share 1 position take
// their rows in document order.
std::unordered_map<ObjectId, std::size_t> cubemap_entity_rows(const Document &document,
                                                              std::span<const std::uint8_t> sample_rows);
// Boxes for the given sample rows. A row belongs to the env_cubemap whose origin rounds to it. Returns 1 entry per row,
// or none when no row gets a box.
std::vector<CubemapProjection> resolve_cubemap_projections(const Document &document,
                                                           std::span<const std::uint8_t> sample_rows,
                                                           CubemapProjectionReport &report);
enum class CubemapShaderPatch
{
    Unrelated, // does not read the map cubemaps
    Patched,
    Mismatch // reads them in a way the patch does not cover; `reason` says which
};
// Rewrites a native pixel shader (DXBC, shader model 5.0) so its map cubemap reads (cube array t40) follow the boxes.
// Every original instruction stays; only the coordinate of the cubemap read changes. Rows without a box, and points
// outside the box, read exactly what the original reads.
CubemapShaderPatch project_cubemap_shader(std::span<const std::uint8_t> code,
                                          std::span<const CubemapProjection> projections, Bytes &out,
                                          std::string &reason);
// The direction the patched shader reads for a surface point and reflected ray (the reference the self-test uses).
Vec3 cubemap_projection_direction(const CubemapProjection &projection, Vec3 point, Vec3 reflection);
void test_map_cubemap_projection();
}
