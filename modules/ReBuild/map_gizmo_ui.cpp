// Original vector-drawn editor tool selector and interactive orientation compass.
#include "modules/ReBuild/map_gizmo_ui.hpp"
#include "engine/preview_canvas_input.hpp"
#include "imgui_internal.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>
namespace rsr::map
{
namespace
{
// k scales the 24 px design; k = 1 is the quick tools popup.
void icon(ImDrawList *d, MapGizmoMode mode, ImVec2 p, ImU32 color, float k = 1)
{
    const float r = 11 * k, w = 2 * k;
    auto line = [&](float x, float y, float a, float b) {
        d->AddLine({p.x + x * k, p.y + y * k}, {p.x + a * k, p.y + b * k}, color, w);
    };
    switch (mode)
    {
    case MapGizmoMode::Select:
        d->AddTriangle({p.x - 7 * k, p.y - 12 * k}, {p.x - 7 * k, p.y + 9 * k}, {p.x + 8 * k, p.y + 4 * k}, color, w);
        line(0, 5, 5, 13);
        break;
    case MapGizmoMode::Move:
        line(-11, 0, 11, 0);
        line(0, -11, 0, 11);
        for (float sign : {-1.f, 1.f})
        {
            line(sign * 11, 0, sign * 7, -4);
            line(sign * 11, 0, sign * 7, 4);
            line(0, sign * 11, -4, sign * 7);
            line(0, sign * 11, 4, sign * 7);
        }
        break;
    case MapGizmoMode::Rotate:
        d->PathArcTo(p, r, .3f, 5.5f, 24);
        d->PathStroke(color, 0, w);
        d->AddTriangleFilled({p.x + 8 * k, p.y - 9 * k}, {p.x + 14 * k, p.y - 5 * k}, {p.x + 6 * k, p.y - 2 * k},
                             color);
        break;
    case MapGizmoMode::Scale:
        d->AddRect({p.x - 10 * k, p.y + 2 * k}, {p.x - 2 * k, p.y + 10 * k}, color, 0, 0, w);
        line(-1, 1, 10, -10);
        line(10, -10, 3, -10);
        line(10, -10, 10, -3);
        break;
    }
}
float segment_distance(ImVec2 p, ImVec2 a, ImVec2 b)
{
    float x = b.x - a.x, y = b.y - a.y, den = x * x + y * y,
          t = den > 0 ? std::clamp(((p.x - a.x) * x + (p.y - a.y) * y) / den, 0.f, 1.f) : 0;
    float dx = p.x - a.x - t * x, dy = p.y - a.y - t * y;
    return std::sqrt(dx * dx + dy * dy);
}
// Inside a convex screen polygon given in either winding.
bool inside_convex(ImVec2 p, const ImVec2 *q, int n)
{
    int sign = 0;
    for (int i = 0; i < n; ++i)
    {
        const ImVec2 a = q[i], b = q[(i + 1) % n];
        const float c = (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
        const int s = c > 0 ? 1 : c < 0 ? -1 : 0;
        if (s && sign && s != sign)
            return false;
        if (s)
            sign = s;
    }
    return sign != 0;
}
constexpr Vec3 world_axes[3]{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
const char *name(MapGizmoMode mode)
{
    switch (mode)
    {
    case MapGizmoMode::Select:
        return "Select";
    case MapGizmoMode::Move:
        return "Move";
    case MapGizmoMode::Rotate:
        return "Rotate";
    case MapGizmoMode::Scale:
        return "Scale";
    }
    return "";
}
}
std::optional<MapGizmoMode> draw_map_quick_tools(MapGizmoMode current, bool open, bool allow_rotate, bool allow_scale)
{
    std::optional<MapGizmoMode> result;
    if (open)
    {
        ImGui::SetNextWindowPos(ImGui::GetIO().MousePos, ImGuiCond_Appearing);
        ImGui::OpenPopup("Quick tools##map-transform");
    }
    if (ImGui::BeginPopup("Quick tools##map-transform"))
    {
        ImGui::TextUnformatted("Quick tools");
        ImGui::Separator();
        std::array<MapGizmoMode, 4> modes{MapGizmoMode::Select, MapGizmoMode::Move, MapGizmoMode::Rotate,
                                          MapGizmoMode::Scale};
        int shown = 0;
        for (auto mode : modes)
        {
            if ((mode == MapGizmoMode::Rotate && !allow_rotate) || (mode == MapGizmoMode::Scale && !allow_scale))
                continue;
            if (shown++ % 2)
                ImGui::SameLine();
            ImGui::PushID(static_cast<int>(mode));
            auto p = ImGui::GetCursorScreenPos();
            bool selected = mode == current;
            if (selected)
                ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            if (ImGui::Button("##tool", {112, 68}))
            {
                result = mode;
                ImGui::CloseCurrentPopup();
            }
            if (selected)
                ImGui::PopStyleColor();
            auto *d = ImGui::GetWindowDrawList();
            icon(d, mode, {p.x + 56, p.y + 24}, ImGui::GetColorU32(ImGuiCol_Text));
            auto text = ImGui::CalcTextSize(name(mode));
            d->AddText({p.x + (112 - text.x) * .5f, p.y + 45}, ImGui::GetColorU32(ImGuiCol_Text), name(mode));
            if (selected && ImGui::IsWindowAppearing())
                ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        ImGui::EndPopup();
    }
    return result;
}
MapOrientationResult draw_map_orientation_widget(const char *id, ImVec2 position, float size,
                                                 const MapOrientationBasis &basis)
{
    MapOrientationResult out;
    size = std::max(size, 72.f);
    auto saved = ImGui::GetCursorScreenPos();
    auto *window = ImGui::GetCurrentWindow();
    const auto savedMax = window->DC.CursorMaxPos;
    const auto savedPrevious = window->DC.CursorPosPrevLine;
    const auto savedCurrentLine = window->DC.CurrLineSize, savedPreviousLine = window->DC.PrevLineSize;
    const auto savedCurrentBase = window->DC.CurrLineTextBaseOffset,
               savedPreviousBase = window->DC.PrevLineTextBaseOffset;
    const bool savedSameLine = window->DC.IsSameLine;
    ImGui::SetCursorScreenPos(position);
    ImGui::PushID(id);
    ImGui::InvisibleButton("##orientation", {size, size}, ImGuiButtonFlags_MouseButtonLeft);
    out.hovered = ImGui::IsItemHovered();
    out.active = ImGui::IsItemActive();
    auto *d = ImGui::GetWindowDrawList();
    ImVec2 center{position.x + size * .5f, position.y + size * .5f};
    float radius = size * .32f, cap = std::clamp(size * .075f, 6.f, 12.f);
    d->AddCircleFilled(center, size * .46f, ImGui::GetColorU32(ImVec4(.07f, .09f, .12f, out.hovered ? .9f : .65f)), 40);
    struct End
    {
        int axis, sign;
        float depth;
        ImVec2 p;
    };
    std::array<End, 6> ends;
    std::size_t n = 0;
    for (int axis = 0; axis < 3; ++axis)
        for (int sign : {-1, 1})
            ends[n++] = {axis,
                         sign,
                         basis.toward_camera[axis] * sign,
                         {center.x + radius * basis.right[axis] * sign, center.y - radius * basis.up[axis] * sign}};
    std::stable_sort(ends.begin(), ends.end(), [](auto &a, auto &b) { return a.depth < b.depth; });
    int hovered = -1;
    float best = cap * cap * 1.6f;
    if (out.hovered)
        for (std::size_t i = 0; i < ends.size(); ++i)
        {
            auto delta = ImVec2{ImGui::GetIO().MousePos.x - ends[i].p.x, ImGui::GetIO().MousePos.y - ends[i].p.y};
            float dist = delta.x * delta.x + delta.y * delta.y;
            if (dist <= best)
            {
                best = dist;
                hovered = static_cast<int>(i);
            }
        }
    // During an orbit drag, releasing over an endpoint never snaps unexpectedly.
    bool dragged = ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.f);
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
    {
        ImGui::GetStateStorage()->SetInt(ImGui::GetID("pressed-axis"), -1);
        ImGui::GetStateStorage()->SetBool(ImGui::GetID("orbit-dragged"), false);
    }
    if (out.active && dragged)
        ImGui::GetStateStorage()->SetBool(ImGui::GetID("orbit-dragged"), true);
    for (std::size_t i = 0; i < ends.size(); ++i)
    {
        auto &e = ends[i];
        auto color = ImGui::ColorConvertU32ToFloat4(gizmo_axis_colors[e.axis]);
        float alpha = e.depth < 0 ? .65f : 1.f;
        color.w = alpha;
        auto packed = ImGui::GetColorU32(color);
        d->AddLine(center, e.p, packed, e.sign > 0 ? 2.f : 1.f);
        if (e.sign > 0)
            d->AddCircleFilled(e.p, cap, packed, 20);
        else
        {
            d->AddCircleFilled(e.p, cap, ImGui::GetColorU32(ImVec4(.08f, .1f, .13f, .95f)), 20);
            d->AddCircle(e.p, cap, packed, 20, 2);
        }
        if (static_cast<int>(i) == hovered)
            d->AddCircle(e.p, cap + 3, ImGui::GetColorU32(ImGuiCol_Text), 20, 1.5f);
        if (e.sign > 0)
        {
            char text[]{static_cast<char>('X' + e.axis), 0};
            auto extent = ImGui::CalcTextSize(text);
            d->AddText({e.p.x - extent.x * .5f, e.p.y - extent.y * .5f}, IM_COL32(15, 20, 28, 255), text);
        }
    }
    if (hovered >= 0)
    {
        auto &e = ends[hovered];
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
        {
            ImGui::GetStateStorage()->SetInt(ImGui::GetID("pressed-axis"), e.axis * 2 + (e.sign > 0 ? 1 : 0));
        }
        ImGui::SetTooltip("View from %c%c\nDrag to orbit", e.sign > 0 ? '+' : '-', 'X' + e.axis);
    }
    else if (out.hovered)
        ImGui::SetTooltip("Drag to orbit. Click an axis to align the view.");
    if (out.active && dragged)
        out.orbit_delta = ::rsr::free_roam_look_delta(); // the cursor stays where the drag began
    if (out.hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
        !ImGui::GetStateStorage()->GetBool(ImGui::GetID("orbit-dragged"), false) && hovered >= 0)
    {
        auto &e = ends[hovered];
        int pressed = ImGui::GetStateStorage()->GetInt(ImGui::GetID("pressed-axis"), -1);
        if (pressed == e.axis * 2 + (e.sign > 0 ? 1 : 0))
        {
            out.view_axis = e.axis;
            out.view_sign = e.sign;
        }
    }
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
        ImGui::GetStateStorage()->SetInt(ImGui::GetID("pressed-axis"), -1);
    ImGui::PopID();
    ImGui::SetCursorScreenPos(saved);
    // SetCursorScreenPos is a layout operation. Settle it with an item before
    // restoring the surrounding viewport layout; otherwise End asserts after
    // an overlay is drawn on top of a full-window Image.
    ImGui::Dummy({0, 0});
    window->DC.CursorPos = saved;
    window->DC.CursorMaxPos = savedMax;
    window->DC.CursorPosPrevLine = savedPrevious;
    window->DC.CurrLineSize = savedCurrentLine;
    window->DC.PrevLineSize = savedPreviousLine;
    window->DC.CurrLineTextBaseOffset = savedCurrentBase;
    window->DC.PrevLineTextBaseOffset = savedPreviousBase;
    window->DC.IsSameLine = savedSameLine;
    return out;
}
// ---------------------------------------------------------------- shared transform gizmos
// One implementation for every viewport (ReBuild, ReDirect): the caller supplies its projection through
// GizmoView, so the gizmos look, pick and drag the same everywhere.
namespace
{
constexpr ImU32 gizmo_rim = IM_COL32(12, 13, 15, 190); // dark edge that keeps the handles readable over any scene
// Alpha scaled, colour lifted toward white (hovered or dragged handle).
ImU32 shade(ImU32 color, float alpha, float lift)
{
    ImVec4 v = ImGui::ColorConvertU32ToFloat4(color);
    v.x += (1 - v.x) * lift;
    v.y += (1 - v.y) * lift;
    v.z += (1 - v.z) * lift;
    v.w *= alpha;
    return ImGui::ColorConvertFloat4ToU32(v);
}
}
double gizmo_world_radius(const GizmoView &view, Vec3 center)
{
    return dot(center - view.eye, view.forward) * view.radius_per_depth;
}
// Translucent sphere around the pivot with one great-circle ring per world axis. Only the camera-facing half of each
// ring is pickable; the far half is drawn faint. The sphere keeps a constant on-screen size.
GizmoRings draw_rotate_rings(const GizmoView &view, Vec3 center, ImDrawList *draw, ImVec2 mouse, bool pick, int active)
{
    GizmoRings g;
    ImVec2 base;
    const double r = gizmo_world_radius(view, center);
    const Vec3 to_eye = view.eye - center;
    const double d2 = dot(to_eye, to_eye);
    if (!view.project || !(r > 0) || d2 <= r * r || !view.project(center, base))
        return g;
    g.visible = true;
    g.radius_px = std::max(1.f, float(r * view.focal_px / std::sqrt(d2 - r * r)));
    constexpr int samples = 96;
    constexpr double tau = 6.283185307179586;
    // Silhouette: the circle of tangency seen from the eye, centre c + v*r^2/d^2, radius r*sqrt(1 - r^2/d^2).
    std::vector<ImVec2> outline;
    {
        const Vec3 n = normalized(to_eye);
        const Vec3 u = normalized(cross(std::abs(n.z) < .9 ? Vec3{0, 0, 1} : Vec3{0, 1, 0}, n)), v = cross(n, u);
        const Vec3 rim_center = center + to_eye * (r * r / d2);
        const double rim = r * std::sqrt(1 - r * r / d2);
        outline.reserve(samples);
        for (int i = 0; i < samples; ++i)
        {
            const double t = i * tau / samples;
            ImVec2 at;
            if (view.project(rim_center + (u * std::cos(t) + v * std::sin(t)) * rim, at))
                outline.push_back(at);
        }
    }
    struct Segment
    {
        ImVec2 a, b;
        bool front;
    };
    std::array<std::vector<Segment>, 3> rings;
    float best = 9 * view.px;
    Vec3 grabbed{};
    for (int axis = 0; axis < 3; ++axis)
    {
        const Vec3 u = world_axes[(axis + 1) % 3], v = world_axes[(axis + 2) % 3];
        ImVec2 previous{};
        Vec3 previous_point{};
        bool had = false;
        rings[axis].reserve(samples);
        for (int i = 0; i <= samples; ++i)
        {
            const double t = i * tau / samples;
            const Vec3 offset = (u * std::cos(t) + v * std::sin(t)) * r;
            ImVec2 at;
            if (!view.project(center + offset, at))
            {
                had = false;
                continue;
            }
            if (had)
            {
                const Vec3 mid = (previous_point + offset) * .5;
                // A sphere point p faces the eye when (p - c).(eye - c) >= r^2; mid is a chord point, so use its direction.
                const bool front = dot(mid, to_eye) >= r * length(mid);
                rings[axis].push_back({previous, at, front});
                if (pick && front && active < 0)
                    if (const float distance = segment_distance(mouse, previous, at); distance < best)
                    {
                        best = distance;
                        g.hot = axis;
                        grabbed = center + mid;
                    }
            }
            previous = at;
            previous_point = offset;
            had = true;
        }
    }
    if (g.hot >= 0)
    {
        const Vec3 tangent = normalized(cross(world_axes[g.hot], grabbed - center));
        ImVec2 a, b;
        if (view.project(grabbed, a) && view.project(grabbed + tangent * (r * .1), b))
            if (const float x = b.x - a.x, y = b.y - a.y, l = std::sqrt(x * x + y * y); l > 1e-3f)
                g.tangent = {x / l, y / l};
    }
    if (!draw)
        return g;
    const int lit = active >= 0 ? active : g.hot;
    if (outline.size() >= 3)
        draw->AddConvexPolyFilled(outline.data(), int(outline.size()), IM_COL32(255, 255, 255, 16));
    for (int axis = 0; axis < 3; ++axis)
        for (const auto &segment : rings[axis])
            if (!segment.front)
                draw->AddLine(segment.a, segment.b, shade(view.colors[axis], .3f, 0), 1.5f * view.px);
    if (outline.size() >= 3)
        draw->AddPolyline(outline.data(), int(outline.size()), IM_COL32(255, 255, 255, 110), ImDrawFlags_Closed,
                          1.5f * view.px);
    for (int axis = 0; axis < 3; ++axis)
        for (const auto &segment : rings[axis])
            if (segment.front)
                draw->AddLine(segment.a, segment.b, gizmo_rim, (axis == lit ? 8.f : 6.f) * view.px);
    for (int pass = 0; pass < 2; ++pass)
        for (int axis = 0; axis < 3; ++axis)
        {
            if ((axis == lit) != (pass == 1))
                continue;
            const bool on = axis == lit;
            for (const auto &segment : rings[axis])
                if (segment.front)
                    draw->AddLine(segment.a, segment.b, shade(view.colors[axis], 1, on ? .45f : 0),
                                  (on ? 5.5f : 3.5f) * view.px);
        }
    draw->AddCircleFilled(base, 2.5f * view.px, IM_COL32(255, 255, 255, 160));
    return g;
}
// ReBuild's move arrows, used by its object and element gizmos and by ReDirect: a line per world axis
// with a round tip (square in Scale mode) and its letter, picked along the shaft away from the pivot; the first axis
// under the mouse wins and the dragged one is drawn thicker. Plane squares between each pair of axes are optional.
GizmoMove draw_move_handles(const GizmoView &view, Vec3 center, ImDrawList *draw, ImVec2 mouse, bool pick, int active,
                            GizmoMoveStyle style)
{
    GizmoMove g;
    const double extent = std::max(view.min_radius, gizmo_world_radius(view, center));
    if (!view.project || !(extent > 0) || !view.project(center, g.base))
        return g;
    g.visible = true;
    g.extent = extent;
    const char *labels[] = {"X", "Y", "Z"};
    const bool away = segment_distance(mouse, g.base, g.base) > 12 * view.px;
    for (int a = 0; a < 3; ++a)
    {
        if (style.hide_inactive && active >= 0 && active != a)
            continue;
        g.shown[a] = view.project(center + world_axes[a] * extent, g.ends[a]);
        if (g.shown[a] && pick && g.hot < 0 && away && segment_distance(mouse, g.base, g.ends[a]) < 10 * view.px)
            g.hot = a;
    }
    // Centre handle: the 12 px zone round the base that the axis picks leave free.
    const bool uniform_shown = style.uniform_handle && !(style.hide_inactive && active >= 0 && active != 6);
    if (uniform_shown && pick && g.hot < 0 && !away)
        g.hot = 6;
    std::array<std::array<ImVec2, 4>, 3> quads{};
    std::array<bool, 3> quad_shown{};
    if (style.planes)
        for (int n = 0; n < 3; ++n)
        {
            if (style.hide_inactive && active >= 0 && active != 3 + n)
                continue;
            const Vec3 u = world_axes[(n + 1) % 3] * extent, v = world_axes[(n + 2) % 3] * extent;
            const Vec3 corners[4]{center + u * .25 + v * .25, center + u * .5 + v * .25, center + u * .5 + v * .5,
                                  center + u * .25 + v * .5};
            quad_shown[n] = true;
            for (int i = 0; i < 4; ++i)
                quad_shown[n] = quad_shown[n] && view.project(corners[i], quads[n][i]);
            if (quad_shown[n] && pick && g.hot < 0 && inside_convex(mouse, quads[n].data(), 4))
                g.hot = 3 + n;
        }
    if (!draw)
        return g;
    for (int n = 0; n < 3; ++n)
        if (quad_shown[n])
        {
            ImVec4 c = ImGui::ColorConvertU32ToFloat4(view.colors[n]);
            c.w = active == 3 + n || (active < 0 && g.hot == 3 + n) ? .55f : .22f;
            draw->AddConvexPolyFilled(quads[n].data(), 4, ImGui::ColorConvertFloat4ToU32(c));
            draw->AddPolyline(quads[n].data(), 4, view.colors[n], ImDrawFlags_Closed, view.px);
        }
    for (int a = 0; a < 3; ++a)
        if (g.shown[a])
        {
            const ImVec2 end = g.ends[a];
            const bool lit = active == a || (active < 0 && g.hot == a);
            const ImU32 color = shade(view.colors[a], 1, lit ? .45f : 0);
            const float span = std::hypot(end.x - g.base.x, end.y - g.base.y), px = view.px, rim = 1.5f * px;
            const ImVec2 u = span > 1e-3f ? ImVec2{(end.x - g.base.x) / span, (end.y - g.base.y) / span} : ImVec2{0, -1};
            const float shaft = (lit ? 6.f : 4.f) * px;
            // An arrow seen nearly end-on shortens; its head shrinks with it.
            const float head = std::min(20 * px, span * .5f), half = head * .4f, box = 7 * px;
            const ImVec2 neck = style.square_tips ? end : ImVec2{end.x - u.x * head, end.y - u.y * head};
            draw->AddLine(g.base, neck, gizmo_rim, shaft + 2 * rim);
            if (style.square_tips)
            {
                draw->AddRectFilled({end.x - box - rim, end.y - box - rim}, {end.x + box + rim, end.y + box + rim}, gizmo_rim);
                draw->AddLine(g.base, neck, color, shaft);
                draw->AddRectFilled({end.x - box, end.y - box}, {end.x + box, end.y + box}, color);
            }
            else
            {
                const ImVec2 left{neck.x - u.y * half, neck.y + u.x * half}, right{neck.x + u.y * half, neck.y - u.x * half};
                draw->AddTriangle(end, left, right, gizmo_rim, 2 * rim);
                draw->AddLine(g.base, neck, color, shaft);
                draw->AddTriangleFilled(end, left, right, color);
            }
            const ImVec2 text = ImGui::CalcTextSize(labels[a]);
            const float reach = (style.square_tips ? box : 0) + text.y * .75f;
            const ImVec2 at{end.x + u.x * reach - text.x / 2, end.y + u.y * reach - text.y / 2};
            draw->AddText({at.x + px, at.y + px}, gizmo_rim, labels[a]);
            draw->AddText(at, color, labels[a]);
        }
    if (!uniform_shown)
    {
        draw->AddCircleFilled(g.base, 6 * view.px, gizmo_rim);
        draw->AddCircleFilled(g.base, 4 * view.px, IM_COL32(236, 234, 228, 255));
    }
    if (uniform_shown)
    {
        // Drawn last so it sits on top of the axis roots: the default, all-axis scale handle.
        const bool lit = active == 6 || (active < 0 && g.hot == 6);
        const float r = (lit ? 9.f : 8.f) * view.px;
        const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text), fill = ImGui::GetColorU32(ImGuiCol_Text, lit ? .55f : .28f);
        draw->AddRectFilled({g.base.x - r, g.base.y - r}, {g.base.x + r, g.base.y + r}, fill);
        draw->AddRect({g.base.x - r, g.base.y - r}, {g.base.x + r, g.base.y + r}, ink, 0, 0, (lit ? 2.f : 1.5f) * view.px);
    }
    return g;
}
double gizmo_axis_units(ImVec2 start, ImVec2 mouse, ImVec2 direction, double extent)
{
    const float dx = direction.x, dy = direction.y, den = dx * dx + dy * dy;
    if (den <= 4)
        return 0;
    return ((mouse.x - start.x) * dx + (mouse.y - start.y) * dy) / den * extent;
}
double gizmo_ring_degrees(ImVec2 start, ImVec2 mouse, ImVec2 tangent, float radius_px)
{
    return ((mouse.x - start.x) * tangent.x + (mouse.y - start.y) * tangent.y) / std::max(1.f, radius_px) *
           57.29577951308232;
}
// Newton iteration on the view's own projection: exact for any projection the caller supplies, no camera matrices.
// Steps halve until the screen error shrinks, so the solve always ends; edge-on planes fail instead of jumping.
bool gizmo_plane_point(const GizmoView &view, Vec3 pivot, int normal, ImVec2 screen, Vec3 &point)
{
    if (normal < 0 || normal > 2 || !view.project)
        return false;
    const Vec3 u = world_axes[(normal + 1) % 3], v = world_axes[(normal + 2) % 3];
    const double depth = dot(pivot - view.eye, view.forward);
    if (!(depth > 0) || !(view.focal_px > 0))
        return false;
    const double h = depth / view.focal_px; // world size of 1 screen pixel at the pivot
    auto error = [&](double a, double b, ImVec2 &at) {
        if (!view.project(pivot + u * a + v * b, at))
            return -1.;
        const double x = screen.x - at.x, y = screen.y - at.y;
        return x * x + y * y;
    };
    double a = 0, b = 0;
    ImVec2 at;
    double e = error(a, b, at);
    while (e > 1e-4)
    {
        ImVec2 su, sv;
        if (e < 0 || !view.project(pivot + u * (a + h) + v * b, su) || !view.project(pivot + u * a + v * (b + h), sv))
            return false;
        const double j00 = (su.x - at.x) / h, j10 = (su.y - at.y) / h, j01 = (sv.x - at.x) / h,
                     j11 = (sv.y - at.y) / h, det = j00 * j11 - j01 * j10,
                     scale = (std::abs(j00) + std::abs(j01)) * (std::abs(j10) + std::abs(j11));
        if (!(std::abs(det) > scale * 1e-6))
            return false;
        const double rx = screen.x - at.x, ry = screen.y - at.y, da = (rx * j11 - ry * j01) / det,
                     db = (j00 * ry - j10 * rx) / det;
        bool improved = false;
        for (double step = 1; step * (std::abs(da) + std::abs(db)) > h * 1e-9; step *= .5)
        {
            ImVec2 next;
            const double ne = error(a + da * step, b + db * step, next);
            if (ne >= 0 && ne < e)
            {
                a += da * step;
                b += db * step;
                e = ne;
                at = next;
                improved = true;
                break;
            }
        }
        if (!improved)
            break;
    }
    if (!(e >= 0 && e < 1))
        return false;
    point = pivot + u * a + v * b;
    return true;
}
std::array<Vec3, 3> gizmo_axis_turn(int axis, double degrees)
{
    const double t = degrees * 3.141592653589793 / 180, c = std::cos(t), s = std::sin(t);
    const Vec3 k = world_axes[std::clamp(axis, 0, 2)];
    std::array<Vec3, 3> columns;
    for (int i = 0; i < 3; ++i)
    {
        const Vec3 x = world_axes[i];
        columns[i] = x * c + cross(k, x) * s + k * (dot(k, x) * (1 - c));
    }
    return columns;
}
void draw_map_gizmo_icon(ImDrawList *draw, MapGizmoMode mode, ImVec2 center, ImU32 color, float scale)
{
    icon(draw, mode, center, color, scale);
}
}
