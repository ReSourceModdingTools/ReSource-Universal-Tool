#pragma once
#include "formats/map_document.hpp"
namespace rsr::map
{
enum class BrushPrimitiveKind
{
    CurvedWall,
    Arch,
    Cylinder,
    Cone
};
// In the order of BrushPrimitiveKind.
constexpr const char *brush_primitive_names[] = {"Curved wall", "Arch", "Cylinder", "Cone"};
enum class BrushPrimitiveAxis
{
    X,
    Y,
    Z
};
struct BrushPrimitiveOptions
{
    BrushPrimitiveKind kind = BrushPrimitiveKind::CurvedWall;
    BrushPrimitiveAxis axis = BrushPrimitiveAxis::Z;
    Vec3 pivot{};
    double radius = 256, top_radius = 0, height = 128, thickness = 32;
    double start_angle = 0, end_angle = 90, grid = 16;
    unsigned segments = 12;
    bool snap_pivot = true, group_as_entity = false;
    std::string material = "common/caulk", group_classname = "func_group";
};
struct BrushPrimitiveGeometry
{
    std::vector<Brush> brushes; // ID zero until applied.
    std::vector<std::array<Vec3, 2>> edges;
    std::vector<std::array<Vec3, 3>> triangles;
    Vec3 minimum{}, maximum{};
};
bool make_brush_primitive(const BrushPrimitiveOptions &, BrushPrimitiveGeometry &, std::string &error);
// One atomic undo edit; generated IDs are selected (group entity if grouped).
bool apply_brush_primitive(Editor &, const BrushPrimitiveOptions &, std::vector<ObjectId> &created, std::string &error);
// World bounds of the selection: brush corners (selected brushes and every brush of a selected entity), point entity
// origins and mesh layer vertices. False when the selection has no extent.
bool selection_extent(const Document &, const std::vector<ObjectId> &selection, Vec3 &minimum, Vec3 &maximum);
// The same extent for the editor's document, visiting only the entities holding the selection (id index, no scan).
bool selection_extent(const Editor &, const std::vector<ObjectId> &selection, Vec3 &minimum, Vec3 &maximum);
// Resizes the selection as one undo edit: every point inside `from` maps to the same relative place inside `to`
// (per-axis affine, positive scale), so brushes, brush entities (triggers, water, groups), point entity origins and
// mesh layers keep their shape relative to the box. Fails with an error when a result is invalid; an unchanged box
// returns false with an empty error.
bool resize_selection(Editor &, Vec3 from_minimum, Vec3 from_maximum, Vec3 to_minimum, Vec3 to_maximum,
                      std::string &error);
}
