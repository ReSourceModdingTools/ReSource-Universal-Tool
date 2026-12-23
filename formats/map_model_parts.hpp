#pragma once
// Models as parts that fit together: where a modular model ends, how the next one is set against that end, what a prop
// rests on and which surface it answers with. All of it is read from the model's own mesh and collision; no names, sizes
// or tables. Works on any thread.
#include "formats/map_document.hpp"
#include "formats/rpak.hpp"

#include <array>
#include <string>
#include <vector>

namespace rsr::map
{
enum class PartForm
{
    tube, // pipes, ducts, rails: an end is a flat face across the part, in any direction
    wall, // fences, barriers, wall panels: they stand upright, and an end is a narrow upright side
};
// 1 open end of a part.
struct PartJoint
{
    Vec3 position{}; // middle of the end face; on the ground line for a wall
    Vec3 out{};      // unit, away from the part: the next part continues this way
    double width{};  // across the end face at its narrowest
};
struct ModelPart
{
    Vec3 low{}, high{};             // drawn mesh
    Vec3 solid_low{}, solid_high{}; // collision; the same as the mesh when there is none
    bool solid{};                   // has collision
    std::vector<Vec3> mesh;                    // distinct positions of the drawn mesh
    std::vector<std::array<Vec3, 3>> faces;    // drawn triangles, outward winding by their vertex normals
    std::vector<Vec3> hull;                    // distinct collision positions; the mesh's when there is none
    // Surface type ids (map_surface_types.hpp) of the 2 collision shapes a model carries: the detailed one that shots
    // meet, and the simple one that movement meets.
    std::vector<std::uint8_t> detailed_surfaces, simple_surfaces;
    // The "solid" value of a static prop: 0 without collision; 7 (everything meets the detailed shape) when only that
    // shape knows what the model is made of, so footsteps sound right too; else 6.
    int solid_mode() const;
};
// Reads the mesh and collision of a "mdl_" asset. Throws when either cannot be decoded.
ModelPart read_model_part(const Package &, const Asset &);
// Every end of the part, sorted so a part is entered by the first: lowest, then smallest x, then smallest y.
// `width` is the thickness of the wall the part belongs to: a post or corner is entered by its faces of that width. 0
// takes the part's own narrowest upright faces.
std::vector<PartJoint> part_joints(const ModelPart &, PartForm, double width = 0);

// Where a model stands: its own axes in the world and its origin.
struct PartPose
{
    std::array<Vec3, 3> axes{Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}};
    Vec3 origin{};
    Vec3 turn(Vec3 local) const;
    Vec3 place(Vec3 local) const;
    PartJoint place(const PartJoint &local) const;
    Vec3 angles() const; // pitch, yaw, roll in degrees, as the "angles" key has them
    static PartPose upright(double yaw, Vec3 origin = {});
    static PartPose from_angles(Vec3 angles, Vec3 origin);
};
// The pose that sets `joint` of a part flush against the end `onto`, rolled so the part's direction `local_side` points
// as closely as possible to `world_side`.
PartPose attach_part(const PartJoint &joint, const PartJoint &onto, Vec3 local_side, Vec3 world_side);
// The end a wall continues from when it turns towards `heading` without a corner part: beside `end`, so the 2 faces
// meet without a notch or an overlap at a right angle.
PartJoint turn_wall(const PartJoint &end, Vec3 heading);
// The end a wall gains on its side at the seam `end`, for a second wall that leaves the first towards `heading`.
PartJoint wall_side(const PartJoint &end, Vec3 heading);
// Outline on the ground (convex, counterclockwise) of points already in the world.
std::vector<Vec3> ground_outline(const std::vector<Vec3> &points);
// Whether 2 such outlines share more ground than a touching edge.
bool outlines_overlap(const std::vector<Vec3> &a, const std::vector<Vec3> &b);
bool outline_holds(const std::vector<Vec3> &outline, Vec3 point);
// Self-test of the geometry above with parts built in memory. Throws with the first fault.
void test_model_parts();
} // namespace rsr::map
