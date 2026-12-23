#pragma once
#include "formats/map_document.hpp"
#include <functional>
namespace rsr::map
{
// Move one convex boundary plane along its outward normal. Positive distance
// expands the brush; negative distance contracts it. No new solid is created.
// Keeps the existing face set, materials, UVs and authored gameplay metadata.
// Stale face/revision, erased faces and native-float collapse refuse atomically.
bool offset_brush_face(Editor &, FaceRef, std::uint64_t expected_revision, double distance, std::string &error);
bool edit_brush_face_uv(Editor &, FaceRef, std::uint64_t expected_revision, const UVProjection &, std::string &error);
// Apply one UV edit to many faces (any brushes) as a single undoable step. `edit` changes only the
// components it means to set, so values it leaves alone stay per face. Unchanged: false, empty error.
bool edit_faces_uv(Editor &, const std::vector<FaceRef> &, std::uint64_t expected_revision,
                   const std::function<void(UVProjection &)> &edit, std::string &error);
// Sub-element (vertex / edge / face) edit of one convex brush. `selected` lists positions of the
// brush's current polygon vertices; each is mapped through `transform`, then the brush is rebuilt as
// the convex hull of all its vertices (non-planar faces split into planar ones, vertices pulled inside
// the hull merge). Every hull plane inherits material, UV projection, flags and gameplay contents from
// the source face sharing most of its vertices (then the closest normal). Planes keep the Quake
// winding; the result must also survive engine float precision. No-op: false with an empty error.
bool move_brush_vertices(const Brush &source, const std::vector<Vec3> &selected,
                         const std::function<Vec3(Vec3)> &transform, Brush &result, std::string &error);
// Positions closer than this are one brush vertex (the on-plane tolerance of polygons()).
inline constexpr double brush_vertex_tolerance = 1e-4;
// Unique polygon vertices of a brush.
bool brush_vertices(const Brush &brush, std::vector<Vec3> &vertices, std::string &error);
void test_map_face_edit();
}
