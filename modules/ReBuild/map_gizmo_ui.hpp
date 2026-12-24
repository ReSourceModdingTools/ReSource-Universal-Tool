#pragma once
#include "imgui.h"
#include "formats/map_document.hpp"
#include <array>
#include <functional>
#include <optional>
namespace rsr::map
{
enum class MapGizmoMode
{
    Select,
    Move,
    Rotate,
    Scale
};
// Call in the viewport's window. Unsupported transform modes are omitted.
std::optional<MapGizmoMode> draw_map_quick_tools(MapGizmoMode current, bool open, bool allow_rotate = true,
                                                 bool allow_scale = true);
struct MapOrientationBasis
{
    // World-space screen-right, screen-up, and direction from target toward camera.
    std::array<float, 3> right{1, 0, 0}, up{0, 0, 1}, toward_camera{0, -1, 0};
};
struct MapOrientationResult
{
    int view_axis = -1; // 0=X, 1=Y, 2=Z; camera sits on selected signed side.
    int view_sign = 1;
    ImVec2 orbit_delta{}; // Mouse pixels while dragging the center/background.
    bool hovered = false, active = false;
};
// Call before viewport click/drag handling; hovered/active reserve this rectangle.
// Set stable id per viewport. Position/size are absolute screen pixels.
MapOrientationResult draw_map_orientation_widget(const char *id, ImVec2 position, float size,
                                                 const MapOrientationBasis &basis);
// ---- Shared transform gizmos: ReBuild and ReDirect draw, pick and drag with the same code.
// On-screen gizmo size as a share of viewport height (ReDirect's arrows reach the same 1/6), and the same size as world
// radius per unit of view depth at ReBuild's focal length size.y * cos 30. Every ReBuild gizmo is sized from these.
inline constexpr double gizmo_screen_share = 1. / 6;
inline constexpr double gizmo_depth_share = gizmo_screen_share / .8660254;
inline constexpr std::array<ImU32, 3> gizmo_axis_colors{IM_COL32(255, 87, 87, 255), IM_COL32(93, 220, 128, 255),
                                                        IM_COL32(91, 161, 255, 255)};
// A viewport's projection, supplied by the caller (no camera type is assumed).
struct GizmoView
{
    std::function<bool(Vec3, ImVec2 &)> project; // world point to screen pixels; false behind the camera
    Vec3 eye{}, forward{1, 0, 0};                // world-space camera position and unit view direction
    double focal_px = 1;                         // screen pixels per world unit at view depth 1
    double radius_per_depth = gizmo_depth_share; // gizmo world radius per unit of view depth
    double min_radius = 0;                       // move arrows never shorter than this (ReBuild: 32 units)
    float px = 1;                                // UI scale (screen pixels per design pixel)
    std::array<ImU32, 3> colors = gizmo_axis_colors;
};
double gizmo_world_radius(const GizmoView &, Vec3 center);
struct GizmoRings
{
    bool visible{};
    int hot = -1;         // ring under the mouse, -1 for none
    ImVec2 tangent{1, 0}; // unit screen direction of positive rotation at the hovered point
    float radius_px = 1;  // projected sphere radius; dragging one radius along the tangent turns one radian
};
// Sphere with one great-circle ring per world axis; draw may be null (pick only). active: ring being dragged.
GizmoRings draw_rotate_rings(const GizmoView &, Vec3 center, ImDrawList *draw, ImVec2 mouse, bool pick, int active);
struct GizmoMove
{
    bool visible{};
    int hot = -1; // first axis arrow under the mouse (0-2), else plane square across that axis (3-5), -1 none
    ImVec2 base{};
    std::array<ImVec2, 3> ends{};
    std::array<bool, 3> shown{}; // arrow tip projected (ends valid)
    double extent = 0;           // world length of an arrow
};
struct GizmoMoveStyle
{
    bool planes = false;        // plane squares between axis pairs
    bool hide_inactive = false; // while dragging, draw and pick only the active handle (ReBuild element gizmo)
    bool square_tips = false;   // ReBuild Scale mode tips
    bool uniform_handle = false; // centre square that scales on all axes (hot = 6)
};
// ReBuild's move arrows; draw may be null (pick only). active: handle being dragged (drawn thicker), -1 none.
GizmoMove draw_move_handles(const GizmoView &, Vec3 center, ImDrawList *draw, ImVec2 mouse, bool pick, int active,
                            GizmoMoveStyle style = {});
// World units moved along a handle dragged from start to mouse (ReBuild's arrow drag); 0 when seen end-on.
double gizmo_axis_units(ImVec2 start, ImVec2 mouse, ImVec2 direction, double extent);
// Degrees turned by a ring drag: one sphere radius along the tangent is one radian.
double gizmo_ring_degrees(ImVec2 start, ImVec2 mouse, ImVec2 tangent, float radius_px);
// Point of the plane through pivot across world axis `normal` under a screen position (exact on view.project).
bool gizmo_plane_point(const GizmoView &, Vec3 pivot, int normal, ImVec2 screen, Vec3 &point);
// Basis columns (images of world X, Y, Z) of a turn about a world axis, for turn_entity_angles.
std::array<Vec3, 3> gizmo_axis_turn(int axis, double degrees);
// The quick tools icon of a mode, centred at center; scale 1 = the 24 px design.
void draw_map_gizmo_icon(ImDrawList *, MapGizmoMode, ImVec2 center, ImU32 color, float scale = 1);
}
