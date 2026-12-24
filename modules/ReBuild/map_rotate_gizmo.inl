// Rotate gizmo shared by object and element selections. The drawing, picking and sizing live in
// rsr::map::draw_rotate_rings (map_gizmo_ui.cpp), which every viewport uses (ReBuild, ReDirect); this
// adapter feeds it ReBuild's camera, projection, UI scale and axis colours.
struct RotateSphereGizmo
{
    bool visible{};
    int hot = -1;          // ring under the mouse, -1 for none
    ImVec2 tangent{1, 0};  // unit screen direction of positive rotation at the hovered point
    float radius_px = 1;   // projected sphere radius; dragging one radius along the tangent turns one radian
};
// World radius of a gizmo at center whose projected size is a fixed share of the viewport height.
double gizmo_world_radius(const Camera &c, Vec3 center) { return dot(center - c.eye, c.forward()) * gizmo_depth_share; }
// ReBuild's projection as a shared gizmo view (project() above: focal length size.y * cot(30 deg)). Used by the
// rotate rings here and by the move arrows of the object gizmo and element_gizmo().
GizmoView rebuild_gizmo_view(const Camera &c, ImVec2 origin, ImVec2 size)
{
    GizmoView view;
    view.project = [&c, origin, size](Vec3 p, ImVec2 &at) { return project(c, p, origin, size, at); };
    view.eye = c.eye;
    view.forward = c.forward();
    view.focal_px = size.y * .8660254;
    view.radius_per_depth = gizmo_depth_share;
    view.min_radius = 32; // move arrows never shrink below 32 units (rings ignore it)
    view.px = studio_px(1.f);
    view.colors = {axis_colors[0], axis_colors[1], axis_colors[2]};
    return view;
}
RotateSphereGizmo rotate_sphere_gizmo(const Camera &c, Vec3 center, ImVec2 origin, ImVec2 size, ImDrawList *draw,
                                      ImVec2 mouse, bool pick, int active)
{
    const auto rings =
        ::rsr::map::draw_rotate_rings(rebuild_gizmo_view(c, origin, size), center, draw, mouse, pick, active);
    return {rings.visible, rings.hot, rings.tangent, rings.radius_px};
}
