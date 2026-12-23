#pragma once
#include "formats/map_document.hpp"
#include <array>
#include <span>
namespace rsr::map
{
// Extrude, inset and bevel of convex brushes. A brush can hold only a convex solid, so an operation returns every
// brush its result needs: brushes[0] takes the source's place, the rest are additions; all carry the source id (the
// anchor Editor::replace_brushes expects). Texture projection is world space, so pieces of a face stay aligned.
// No change: false with an empty error. Refused: false with the reason; the output is then empty.
struct BrushShapePick
{
    std::size_t brush{};
    FacePolygon polygon;
};
struct BrushShapeResult
{
    std::vector<Brush> brushes;
    std::vector<BrushShapePick> picks; // the moved or inset faces, for selecting them again
};
// Each face moves along its own normal. Positive: a prism brush on the face, its walls continuing the materials of
// the faces beside it. Negative: the prism under the face is carved out, right through the brush if it is deep enough.
bool extrude_brush_faces(const Brush &, std::span<const std::size_t> faces, double distance, BrushShapeResult &,
                         std::string &error);
// Splits each face into an inner face, `amount` inside its outline, and a mitred ring; the brush is split below them.
bool inset_brush_faces(const Brush &, std::span<const std::size_t> faces, double amount, BrushShapeResult &,
                       std::string &error);
// Cuts edges and vertices off, starting `width` away along the faces beside an edge or the edges at a vertex. An edge
// bevel is `segments` flat faces along a round profile.
bool bevel_brush(const Brush &, std::span<const std::array<Vec3, 2>> edges, std::span<const Vec3> vertices,
                 double width, int segments, BrushShapeResult &, std::string &error);
void test_map_brush_shape_edit();
}
