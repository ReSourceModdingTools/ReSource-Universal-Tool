#pragma once
#include "formats/map_document.hpp"
#include <array>
namespace rsr::map
{
// What transform_selected_geometry accepts: scale factors and absolute angles in degrees.
constexpr double geometry_min_scale = 1e-4, geometry_max_scale = 1e4, geometry_max_degrees = 1e6;
struct GeometryTransformOptions
{
    Vec3 pivot{}, rotation_degrees{}, scale{1, 1, 1};
    // 0 = derived: memory from the RAM currently available (rsr::available_physical_memory),
    // work unbounded (the input size sets it; cancel stops it). Non-zero = caller-chosen cap.
    std::size_t memory_budget{}, work_budget{};
    const std::atomic_bool *cancel{};
};
struct GeometryTransformStats
{
    std::size_t changed_brushes{}, changed_meshes{}, changed_points{}, work_units{};
    // Whole entities whose size changed (brushes or the model's "modelscale"), and whole entities that have no size
    // in the format (no brushes, no model scale key): only their origin follows the scale about the pivot.
    std::size_t resized_entities{}, position_only_entities{};
};
// Original positive scale then world X/Y/Z rotation around an explicit pivot:
// p' = pivot + Rz*Ry*Rx*diag(scale)*(p-pivot). Angles are degrees.
// Brushes, Surface/Decal meshes and whole entities. A whole entity rotates/scales its origin and brushes about the
// pivot; point entities also turn "angles" (legacy "angle" is converted). A model entity's size is its "modelscale"
// key (model entities, classes whose schema declares it, or entities that already state it); that key is uniform,
// so a non-uniform scale of such an entity is refused with the reason.
// IDs/materials/flags/indexing and authored UV fields remain unchanged. Brush
// world projection fields are retained; this does not promise texture locking.
// Atomic one-undo publication. Failure/cancellation/no-op preserve editor/stats;
// a no-op returns false with empty error. Bounds: coordinates1e7, scale1e-4..1e4,
// absolute angles 1e6; staging/scratch and work budgets derive from available RAM and the input (see options).
bool transform_selected_geometry(Editor &, const GeometryTransformOptions &, GeometryTransformStats &,
                                 std::string &error);
// Turns an entity's orientation keys by a rotation given as basis columns (images of world X, Y, Z). One format
// rule for every entity transform path (gizmo, modal R, placement): point entities always carry "angles" (absent
// means 0 0 0); brush entities turn only an orientation they already state; legacy "angle" becomes "angles".
// Returns false when nothing changed.
bool turn_entity_angles(Entity &, const std::array<Vec3, 3> &columns);
// The entity's orientation as basis columns (images of its local X, Y, Z), the same convention turn_entity_angles
// writes: a payload offset v in entity space lies at origin + c[0]*v.x + c[1]*v.y + c[2]*v.z.
std::array<Vec3, 3> entity_axes(const Entity &);
// True when the entity's size is a "modelscale" key (see transform_selected_geometry).
bool entity_has_model_scale(const Entity &);
// The same transform on a single world position.
Vec3 transform_point(const GeometryTransformOptions &, Vec3);
// One status line for an applied transform: what changed and what the format could not resize.
std::string transform_summary(const GeometryTransformStats &);
void test_map_geometry_transform();
}
