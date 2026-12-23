#pragma once
#include "formats/map_document.hpp"
#include <optional>
#include <span>
#include <string>
#include <vector>
namespace rsr::map
{
// Smooth shading across brush faces. A face with smoothing groups shades smoothly into the faces at its corners that
// share a group bit; 0 keeps all of its edges hard. A face without the setting is read from the shape: the equal
// segments of a curve are smooth, every other edge is hard.
struct SmoothingFace
{
    ObjectId brush_id{};
    std::span<const Vec3> points; // polygon corners, cross(ab, ac) outward
    Vec3 normal;
    std::optional<std::uint32_t> smoothing;
};
// Corner normals of each face, in the order of its points; empty = flat, use the face normal. Faces of 1 brush must
// be next to each other. Pass the faces of 1 entity: surfaces of different entities move apart.
std::vector<std::vector<Vec3>> smooth_corner_normals(std::span<const SmoothingFace> faces);
// True when the shading of a face of `a` can depend on a face of `b`. The smooth normals of a brush are complete when
// every brush linked to it, directly or through others, is passed to smooth_corner_normals.
bool smoothing_linked(std::span<const SmoothingFace> a, std::span<const SmoothingFace> b);
// The faces of a brush as smoothing input; `polygons` must stay alive.
void append_smoothing_faces(const Brush &brush, std::span<const FacePolygon> polygons, std::vector<SmoothingFace> &out);
// Sets the smoothing of the given faces, or of every selected brush when `faces` is empty, as 1 undo step.
// nullopt = read from the shape, 0 = hard, else group bits. False on unchanged (empty error) or failure.
bool assign_face_smoothing(Editor &, std::span<const FaceRef> faces, std::uint64_t expected_revision,
                           std::optional<std::uint32_t> smoothing, std::string &error);
void test_map_face_smoothing();
}
