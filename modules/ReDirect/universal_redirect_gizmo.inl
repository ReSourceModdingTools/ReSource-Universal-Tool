/* ReDirect: moving and turning placed things in the 3D view with ReBuild's gizmos.
   The gizmos themselves (move arrows and plane squares, rotate rings, drag math, tool icons) are the shared code in
   map_gizmo_ui.cpp that ReBuild draws with; this file feeds them the scene view's projection and writes the
   results into the project rows. Every drag moves or turns the whole selection (selection() of
   universal_redirect_edit.inl). Included inside namespace skit, after struct Handle and after
   universal_redirect_edit.inl. History is recorded by edit.inl when the drag ends (1 drag = 1 undo step), so nothing
   here pushes undo; Esc puts the values back before the drag ends, so a cancelled drag records nothing. */
namespace gz = ::rsr::map;

struct SequenceGizmo
{
    gz::MapGizmoMode mode = gz::MapGizmoMode::Move;
    /* What the left button holds: 0-2 move along X/Y/Z, 3-5 move in the plane across X/Y/Z, 6 turn about `axis`,
       7 drag on the ground (a click on the thing itself), -1 nothing. */
    int handle = -1, axis = -1, hot = -1;
    struct Item
    {
        Kind kind = Kind::Project;
        int row = -1;
        double origin[3]{}, angles[3]{};
    };
    std::vector<Item> items; /* every selected thing the drag changes, as it was when the drag began */
    ImVec2 start{}, direction{};
    float pixels = 1;
    double extent = 0, pivot[3]{}, grab[3]{};
    bool moved = false, pressedEmpty = false;
    ImVec2 pressAt{};
    bool busy() const { return handle >= 0; }
};
/* View state of the one ReDirect page (like the camera; never saved). */
SequenceGizmo &sequence_gizmo_state()
{
    static SequenceGizmo g;
    return g;
}

namespace gizmo_detail
{
gz::Vec3 v3(const double p[3])
{
    return {p[0], p[1], p[2]};
}
/* The scene view's projection as a shared gizmo view, sized at `center` like ReBuild's gizmos. The overlay draws in
   Source space; the scene camera (SceneStatus eye/forward) lives in preview space, which swaps Y and Z
   (SourceToPreview in scene_view.cpp, its own inverse). */
bool view_of(HWND scene, ImVec2 mn, ImVec2 mx, const double center[3], gz::GizmoView &view)
{
    const auto st = scene_view_status(scene);
    if (!st.ready)
        return false;
    view.project = [scene, mn](gz::Vec3 p, ImVec2 &at) {
        std::array<float, 2> s{};
        if (!project_scene_point(scene, {mn.x, mn.y}, {float(p.x), float(p.y), float(p.z)}, s))
            return false;
        at = {s[0], s[1]};
        return true;
    };
    view.eye = {st.eye[0], st.eye[2], st.eye[1]};
    view.forward = gz::normalized({st.forward[0], st.forward[2], st.forward[1]});
    /* Big and easy to grab: strokes, tips and grab reach follow the module's icon button, so an arrow is grabbed
       within half an icon button, the same reach as clicking a marker (the shared code's grab reach is 8 design px). */
    view.px = ui::met().icon_button / 16;
    const gz::Vec3 c = v3(center);
    const double depth = gz::dot(c - view.eye, view.forward);
    if (!(depth > 0))
        return false;
    /* Pixels per world unit at depth 1, measured on the view's own projection across the view direction. */
    const gz::Vec3 across = gz::normalized(
        gz::cross(view.forward, std::abs(view.forward.z) < .9 ? gz::Vec3{0, 0, 1} : gz::Vec3{0, 1, 0}));
    ImVec2 a, b;
    if (!view.project(c, a) || !view.project(c + across * (depth * .01), b))
        return false;
    view.focal_px = std::hypot(b.x - a.x, b.y - a.y) / .01;
    if (!(view.focal_px > 0))
        return false;
    /* Arrows reach 1/6 of the view height (ReBuild: gizmo_screen_share, about 1/9). */
    view.radius_per_depth = (mx.y - mn.y) / 6 / view.focal_px;
    view.min_radius = 32; /* ReBuild's arrows never shrink below 32 units; same Source units here */
    return true;
}
/* ReBuild's single orientation rule (rsr::map::turn_entity_angles) applied to Source pitch yaw roll. */
void turn(const double from[3], const std::array<gz::Vec3, 3> &columns, double out[3])
{
    std::copy_n(from, 3, out);
    gz::Entity e;
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s.precision(17);
    s << from[0] << ' ' << from[1] << ' ' << from[2];
    e.set_property("angles", s.str());
    if (!gz::turn_entity_angles(e, columns))
        return;
    std::istringstream in(e.property("angles"));
    in.imbue(std::locale::classic());
    double r[3]{};
    if (in >> r[0] >> r[1] >> r[2])
        std::copy_n(r, 3, out);
}
const Handle *handle_of(const std::vector<Handle> &handles, Kind kind, int row)
{
    for (auto &h : handles)
        if (h.kind == kind && h.row == row)
            return &h;
    return nullptr;
}
/* Selected things that can move: placed, present in the view and not held by a parent or an animation. */
std::vector<SequenceGizmo::Item> movable(Ui &u, const std::vector<Handle> &handles)
{
    std::vector<SequenceGizmo::Item> out;
    for (const auto &s : selection(u))
    {
        if (s.kind != Kind::Actor && s.kind != Kind::Node && s.kind != Kind::Trigger)
            continue;
        const Handle *h = handle_of(handles, s.kind, s.a);
        auto *all = rows(u, kind_key(s.kind));
        if (!h || h->held || !all || unsigned(s.a) >= all->Size())
            continue;
        SequenceGizmo::Item it{s.kind, s.a};
        const auto &row = (*all)[unsigned(s.a)];
        std::copy(h->pos.begin(), h->pos.end(), it.origin);
        read3(member(row, "origin"), it.origin);
        read3(member(row, "angles"), it.angles);
        out.push_back(it);
    }
    return out;
}
void pivot_of(const std::vector<SequenceGizmo::Item> &items, double out[3])
{
    std::fill_n(out, 3, 0.);
    for (auto &it : items)
        for (int i = 0; i < 3; ++i)
            out[i] += it.origin[i] / double(items.size());
}
}

/* Move and Rotate in 1 plate on the view, at p. A click on the active one goes back to only selecting. */
void sequence_gizmo_tools(SequenceGizmo &g, ImVec2 p)
{
    const auto &t = ui::tok();
    const float s = bench::sc(), h = bench::kButtonH * s;
    struct Tool
    {
        gz::MapGizmoMode mode;
        const char *id, *label, *target;
        tips::Id tip;
    };
    const Tool tools[]{{gz::MapGizmoMode::Move, "##tool-move", "Move", "move", tips::Id::GzMove},
                       {gz::MapGizmoMode::Rotate, "##tool-turn", "Rotate", "turn", tips::Id::GzTurn}};
    const auto face = bench::type(bench::Face::Body, 18);
    float x = p.x;
    for (const auto &tool : tools)
    {
        const ImVec2 a{x, p.y}, b{x + bench::width(face, tool.label) + 28 * s, p.y + h};
        if (bench::hit(tool.id, a, b))
            g.mode = g.mode == tool.mode ? gz::MapGizmoMode::Select : tool.mode;
        RSR_TUT_CONTROL_N("redirect.tool.", tool.target);
        tips::show(tool.tip);
        const bool on = g.mode == tool.mode;
        bench::fill(a, b, on ? t.accent : ImGui::IsItemHovered() ? t.hover : t.panel, 4 * s);
        bench::text(face, {a.x + 14 * s, a.y}, h, on ? t.on_accent : t.text, tool.label);
        x = b.x;
    }
    RSR_TUT_TARGET_RECT("redirect.tools", p, ImVec2(x, p.y + h));
}

/* Mouse and keys of the 3D view for placed things. Call in viewport() after `handles` is built and before the camera
   input; `hovered` is the canvas hover without overlays. Returns true while the left button belongs to a gizmo or a
   click on a thing (the camera must not look then). Clicking a thing selects it (Shift or Ctrl adds or removes) and
   dragging it moves the selection on the ground plane; the arrows, plane squares and rings move and turn the whole
   selection together about its centre. A click on empty space clears the selection. Esc cancels a drag. */
bool sequence_gizmo(Ui &u, SequenceGizmo &g, const std::vector<Handle> &handles, HWND scene, ImVec2 mn, ImVec2 mx,
                    bool hovered)
{
    using namespace gizmo_detail;
    const auto &m = ui::met();
    auto &io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    const bool snap = u.snap && !io.KeyAlt;
    auto whole = [&](double v) { return snap ? std::round(v) : v; };
    namespace kb = ::rsr::keys;
    if (hovered && !io.WantTextInput && !g.busy())
    {
        if (kb::pressed("redirect.tool.move"))
            g.mode = gz::MapGizmoMode::Move;
        if (kb::pressed("redirect.tool.turn"))
            g.mode = gz::MapGizmoMode::Rotate;
    }
    /* Writes one item's placement; returns whether the project changed. */
    auto write = [&](const SequenceGizmo::Item &it, const double origin[3], const double *angles) {
        auto *all = rows(u, kind_key(it.kind));
        if (!all || unsigned(it.row) >= all->Size())
            return false;
        auto &row = (*all)[unsigned(it.row)];
        auto &a = u.doc.GetAllocator();
        bool changed = false;
        double was[3]{};
        if (!read3(member(row, "origin"), was) || was[0] != origin[0] || was[1] != origin[1] || was[2] != origin[2])
        {
            set_member(row, "origin", vec3(origin, a), a);
            changed = true;
        }
        if (angles)
        {
            double had[3]{};
            if (!read3(member(row, "angles"), had) || had[0] != angles[0] || had[1] != angles[1] ||
                had[2] != angles[2])
            {
                set_member(row, "angles", vec3(angles, a), a);
                changed = true;
            }
        }
        return changed;
    };
    if (g.busy() && (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || io.AppFocusLost))
    {
        if (g.moved)
        {
            bool changed = false;
            for (auto &it : g.items)
                changed |= write(it, it.origin, g.handle == 6 ? it.angles : nullptr);
            if (changed)
                touched(u);
        }
        g.handle = -1;
        g.items.clear();
    }
    if (g.busy() && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
    {
        g.handle = -1;
        g.items.clear();
    }
    if (g.pressedEmpty && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
    {
        g.pressedEmpty = false;
        if (hovered && std::hypot(mouse.x - g.pressAt.x, mouse.y - g.pressAt.y) <= io.MouseDragThreshold)
            set_selection(u, {});
    }

    const auto items = g.busy() ? g.items : movable(u, handles);
    double pivot[3]{};
    if (g.busy())
        std::copy_n(g.pivot, 3, pivot);
    else if (!items.empty())
        pivot_of(items, pivot);
    gz::GizmoView view;
    const bool shown = !items.empty() && view_of(scene, mn, mx, pivot, view);
    const bool picking = hovered && !g.busy();
    gz::GizmoMove arrows;
    gz::GizmoRings rings;
    g.hot = -1;
    if (shown && g.mode == gz::MapGizmoMode::Move)
    {
        arrows = gz::draw_move_handles(view, v3(pivot), nullptr, mouse, picking, -1, {.planes = true});
        g.hot = arrows.hot;
    }
    else if (shown && g.mode == gz::MapGizmoMode::Rotate)
    {
        rings = gz::draw_rotate_rings(view, v3(pivot), nullptr, mouse, picking, -1);
        g.hot = rings.hot;
    }

    /* The thing under the mouse: the nearest marker within reach of its stem. */
    auto under_mouse = [&]() -> const Handle * {
        const Handle *hit = nullptr;
        /* Like ReBuild: the nearest model or marker box under the mouse. */
        if (std::array<float, 3> ro{}, rd{}; scene_view_ray(scene, {mn.x, mn.y}, {mouse.x, mouse.y}, ro, rd))
        {
            double nearest = std::numeric_limits<double>::max();
            for (auto &h : handles)
                if (h.box)
                    if (const double t = ray_box(ro, rd, h.world, h.lo, h.hi); t >= 0 && t < nearest)
                    {
                        nearest = t;
                        hit = &h;
                    }
            if (hit)
                return hit;
        }
        float best = m.icon_button * .5f;
        for (auto &h : handles)
        {
            if (h.box)
                continue;
            const float dx = h.top.x - h.at.x, dy = h.top.y - h.at.y, l = dx * dx + dy * dy;
            const float f =
                l > 0 ? std::clamp(((mouse.x - h.at.x) * dx + (mouse.y - h.at.y) * dy) / l, 0.f, 1.f) : 0.f;
            if (const float d = std::hypot(mouse.x - h.at.x - dx * f, mouse.y - h.at.y - dy * f); d < best)
            {
                best = d;
                hit = &h;
            }
        }
        return hit;
    };
    if (picking && !ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsMouseDown(ImGuiMouseButton_Right))
    {
        if (g.hot >= 0)
            tips::at(tips::gizmo_part(g.mode == gz::MapGizmoMode::Rotate, g.hot));
        else if (auto *h = under_mouse())
            tips::at(tips::named(h->held ? tips::Id::VpHeld : tips::Id::GzThing, h->name));
        else
            tips::at(tips::camera_text());
    }
    bool owns = g.busy();
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !g.busy())
    {
        auto begin = [&](int handle, std::vector<SequenceGizmo::Item> list) {
            g.handle = handle;
            g.items = std::move(list);
            g.start = mouse;
            g.moved = false;
            std::copy_n(pivot, 3, g.pivot);
            owns = true;
        };
        if (g.hot >= 0 && g.mode == gz::MapGizmoMode::Rotate)
        {
            begin(6, items);
            g.axis = g.hot;
            g.direction = rings.tangent;
            g.pixels = rings.radius_px;
        }
        else if (g.hot >= 0 && g.hot < 3)
        {
            begin(g.hot, items);
            g.extent = arrows.extent;
            g.direction = {arrows.ends[g.hot].x - arrows.base.x, arrows.ends[g.hot].y - arrows.base.y};
        }
        else if (gz::Vec3 at; g.hot >= 3 && gz::gizmo_plane_point(view, v3(pivot), g.hot - 3, mouse, at))
        {
            begin(g.hot, items);
            g.grab[0] = at.x;
            g.grab[1] = at.y;
            g.grab[2] = at.z;
        }
        else if (g.hot < 0)
        {
            if (const Handle *hit = under_mouse())
            {
                const Sel s{hit->kind, hit->row, -1};
                /* A plain click on a thing that is already selected keeps the selection, so it can be dragged. */
                if (!is_selected(u, s) || io.KeyShift || io.KeyCtrl)
                    pick(u, s);
                owns = true;
                auto now = movable(u, handles);
                const auto at = std::find_if(now.begin(), now.end(),
                                             [&](auto &it) { return it.kind == hit->kind && it.row == hit->row; });
                std::array<float, 3> ground{};
                if (at != now.end() &&
                    unproject_scene_point(scene, {mn.x, mn.y}, {mouse.x, mouse.y}, float(at->origin[2]), ground))
                {
                    pivot_of(now, pivot);
                    begin(7, std::move(now));
                    for (int i = 0; i < 3; ++i)
                        g.grab[i] = ground[i];
                }
            }
            else
            {
                g.pressedEmpty = true;
                g.pressAt = mouse;
            }
        }
    }

    /* Dragging: every item takes the same move (or the same turn about the shared centre) from where it began. */
    if (g.busy() && ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
        (g.moved || ImGui::IsMouseDragging(ImGuiMouseButton_Left)))
    {
        bool changed = false;
        if (g.handle == 6)
        {
            double degrees = gz::gizmo_ring_degrees(g.start, mouse, g.direction, g.pixels);
            if (snap)
                degrees = std::round(degrees);
            const auto columns = gz::gizmo_axis_turn(g.axis, degrees);
            const bool alone = g.items.size() == 1;
            for (auto &it : g.items)
            {
                double next[3], angles[3];
                const gz::Vec3 d = v3(it.origin) - v3(g.pivot),
                               r = v3(g.pivot) + columns[0] * d.x + columns[1] * d.y + columns[2] * d.z;
                next[0] = alone ? it.origin[0] : whole(r.x);
                next[1] = alone ? it.origin[1] : whole(r.y);
                next[2] = alone ? it.origin[2] : whole(r.z);
                turn(it.angles, columns, angles);
                changed |= write(it, next, angles);
            }
        }
        else
        {
            double delta[3]{};
            bool ok = true;
            std::array<bool, 3> axes{};
            if (g.handle <= 2)
            {
                delta[g.handle] = gz::gizmo_axis_units(g.start, mouse, g.direction, g.extent);
                axes[g.handle] = true;
            }
            else if (g.handle <= 5)
            {
                gz::Vec3 at;
                ok = shown && gz::gizmo_plane_point(view, v3(g.pivot), g.handle - 3, mouse, at);
                if (ok)
                {
                    delta[0] = at.x - g.grab[0];
                    delta[1] = at.y - g.grab[1];
                    delta[2] = at.z - g.grab[2];
                    axes = {g.handle != 3, g.handle != 4, g.handle != 5};
                }
            }
            else
            {
                std::array<float, 3> ground{};
                ok = unproject_scene_point(scene, {mn.x, mn.y}, {mouse.x, mouse.y}, float(g.grab[2]), ground);
                if (ok)
                {
                    delta[0] = ground[0] - g.grab[0];
                    delta[1] = ground[1] - g.grab[1];
                    axes = {true, true, false};
                }
            }
            if (ok)
                for (auto &it : g.items)
                {
                    double next[3];
                    for (int i = 0; i < 3; ++i)
                        next[i] = axes[i] ? whole(it.origin[i] + delta[i]) : it.origin[i];
                    changed |= write(it, next, nullptr);
                }
        }
        if (changed)
        {
            g.moved = true;
            touched(u);
        }
    }
    return owns || g.busy();
}

/* Draws the gizmo on top of the markers. Call after the markers are drawn, in the same frame as sequence_gizmo(). */
void sequence_gizmo_draw(Ui &u, SequenceGizmo &g, const std::vector<Handle> &handles, HWND scene, ImVec2 mn,
                         ImVec2 mx, bool hovered, ImDrawList *d)
{
    using namespace gizmo_detail;
    if (g.mode == gz::MapGizmoMode::Select || g.handle == 7)
        return;
    const auto items = g.busy() ? g.items : movable(u, handles);
    if (items.empty())
        return;
    double pivot[3]{};
    pivot_of(items, pivot);
    if (g.busy() && g.handle != 6)
    {
        /* The centre follows the things it moves. */
        auto *all = rows(u, kind_key(items[0].kind));
        double now[3]{};
        if (all && unsigned(items[0].row) < all->Size() &&
            read3(member((*all)[unsigned(items[0].row)], "origin"), now))
            for (int i = 0; i < 3; ++i)
                pivot[i] += now[i] - items[0].origin[i];
    }
    gz::GizmoView view;
    if (!view_of(scene, mn, mx, pivot, view))
        return;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool picking = hovered && !g.busy();
    if (g.mode == gz::MapGizmoMode::Rotate)
        gz::draw_rotate_rings(view, v3(pivot), d, mouse, picking, g.handle == 6 ? g.axis : -1);
    else
        gz::draw_move_handles(view, v3(pivot), d, mouse, picking, g.busy() ? g.handle : -1, {.planes = true});
}
