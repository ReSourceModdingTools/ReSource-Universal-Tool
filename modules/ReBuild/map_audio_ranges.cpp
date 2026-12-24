#include "map_editor_internal.hpp"
#include "formats/map_audio_point.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <numbers>
namespace rsr
{
namespace map_editor_detail
{
namespace
{
namespace tk = tool_kit;
struct RangePainter
{
    const Camera &camera;
    ImDrawList *draw;
    ImVec2 origin, size;
    void line(Vec3 a, Vec3 b, ImU32 color, float width) const
    {
        ImVec2 p, q;
        if (project(camera, a, origin, size, p) && project(camera, b, origin, size, q))
            draw->AddLine(p, q, color, width);
    }
    // Arc of a circle around center in the plane of u and v, from angle a to b.
    void arc(Vec3 center, Vec3 u, Vec3 v, double radius, double a, double b, ImU32 color, float width) const
    {
        const int steps = std::max(1, int(std::ceil((b - a) / (std::numbers::pi / 32))));
        Vec3 last{};
        for (int i = 0; i <= steps; ++i)
        {
            const double angle = a + (b - a) * i / steps;
            const Vec3 at = center + u * (radius * std::cos(angle)) + v * (radius * std::sin(angle));
            if (i)
                line(last, at, color, width);
            last = at;
        }
    }
    void sphere(Vec3 center, double radius, ImU32 color, float width) const
    {
        const Vec3 x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1};
        arc(center, x, y, radius, 0, 2 * std::numbers::pi, color, width);
        arc(center, x, z, radius, 0, 2 * std::numbers::pi, color, width);
        arc(center, y, z, radius, 0, 2 * std::numbers::pi, color, width);
    }
    // Every point within radius of the segment.
    void capsule(Vec3 a, Vec3 b, double radius, ImU32 color, float width) const
    {
        const Vec3 along = b - a;
        if (length(along) <= 0)
            return;
        const Vec3 axis = normalized(along),
                   u = normalized(cross(axis, std::abs(axis.z) < .9 ? Vec3{0, 0, 1} : Vec3{1, 0, 0})),
                   v = cross(axis, u);
        for (const Vec3 &side : {u, u * -1, v, v * -1})
            line(a + side * radius, b + side * radius, color, width);
    }
    // Outline of every point within distance of the box.
    void around_box(const CompileBounds &b, double distance, ImU32 color, float width) const
    {
        const std::array<double, 3> lo{b.minimum.x, b.minimum.y, b.minimum.z}, hi{b.maximum.x, b.maximum.y, b.maximum.z};
        const std::array<Vec3, 3> axes{Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}};
        for (int w = 0; w < 3; ++w)
        {
            const int u = (w + 1) % 3, v = (w + 2) % 3;
            for (const double level : {lo[w], hi[w]})
            {
                // Corner centers counter-clockwise; each carries a quarter circle and the edge to the next one.
                const std::array<Vec3, 4> corner{axes[w] * level + axes[u] * hi[u] + axes[v] * hi[v],
                                                 axes[w] * level + axes[u] * lo[u] + axes[v] * hi[v],
                                                 axes[w] * level + axes[u] * lo[u] + axes[v] * lo[v],
                                                 axes[w] * level + axes[u] * hi[u] + axes[v] * lo[v]};
                const std::array<Vec3, 4> outward{axes[v], axes[u] * -1, axes[v] * -1, axes[u]};
                for (int i = 0; i < 4; ++i)
                {
                    arc(corner[i], axes[u], axes[v], distance, i * std::numbers::pi / 2,
                        (i + 1) * std::numbers::pi / 2, color, width);
                    const Vec3 out = outward[i] * distance;
                    line(corner[i] + out, corner[(i + 1) % 4] + out, color, width);
                }
            }
        }
    }
};
double number(const MapAudioPanelState &a, std::string_view key)
{
    double value = 0;
    for (const auto &[k, v] : a.draft.properties)
        if (k == key)
            std::from_chars(v.data(), v.data() + v.size(), value);
    return std::isfinite(value) ? value : 0;
}
struct PathDrag
{
    std::size_t point = SIZE_MAX;
    ObjectId entity{};
    std::vector<Vec3> start;
    Vec3 grabbed{};
    bool height = false;
    ImVec2 mouse{}, per_unit{};
};
// The ray meets the level plane through `at`.
bool on_level(Vec3 eye, Vec3 ray, Vec3 at, Vec3 &hit)
{
    if (std::abs(ray.z) < 1e-6)
        return false;
    const double t = (at.z - eye.z) / ray.z;
    if (t <= 0)
        return false;
    hit = eye + ray * t;
    return true;
}
}
// The scene draws the reach of every selected audio entity as the document has it; this adds what is not there yet: a
// change still being dragged or typed, and the reach an emitter takes from its event. Also draws square handles on the
// points of the sound path.
// Returns true when a path drag ended with a change; the draft then holds the new path.
bool audio_ranges(State &s, MapAudioPanelState &a, const AudioEntitySpec &spec, Vec3 ray, bool hovered,
                  ImDrawList *draw, ImVec2 origin, ImVec2 size, ImU32 color, bool *hot)
{
    const RangePainter paint{s.camera, draw, origin, size};
    const ImU32 strong = rsr::ui::with_alpha(color, .7f), soft = rsr::ui::with_alpha(color, .35f);
    AudioEntityDraft saved;
    std::string unread;
    const bool pending = !inspect_audio_entity(s.editor.document(), a.inspected, saved, unread) ||
                         saved.properties != a.draft.properties || !(saved.origin == a.draft.origin) ||
                         !(saved.minimum == a.draft.minimum) || !(saved.maximum == a.draft.maximum);
    if (spec.volume)
    {
        if (!pending)
            return false;
        if (const double fade = number(a, "fade_dist"); fade > 0)
            paint.around_box({a.draft.minimum, a.draft.maximum}, fade, soft, 1.f);
        return false;
    }
    double radius = number(a, audio_keys().radius);
    // Without its own radius an emitter is heard as far as its event says.
    const bool own = radius > 0;
    if (!own && spec.role == AudioRole::Emitter)
        for (const auto &[key, event] : a.draft.properties)
            if (key == map::point_audio::field(a.draft))
                if (const auto *play = audio_event_playback(a, event); play && play->max_distance)
                    radius = *play->max_distance;
    if (own && !pending)
        radius = 0;
    const ImU32 tint = own ? strong : soft;
    static PathDrag drag;
    if (drag.point != SIZE_MAX && drag.entity != a.inspected)
        drag = {};
    const auto segments = spec.role == AudioRole::Emitter ? audio_path(a.draft.properties) : std::vector<AudioSegment>{};
    if (segments.empty())
    {
        drag = {};
        if (radius > 0)
            paint.sphere(a.draft.origin, radius, tint, 1.f);
        return false;
    }
    for (const auto &segment : segments)
    {
        const Vec3 from = a.draft.origin + segment.start, to = a.draft.origin + segment.end;
        paint.line(from, to, color, 3.f);
        if (radius > 0)
        {
            paint.capsule(from, to, radius, tint, 1.f);
            paint.sphere(from, radius, soft, 1.f);
        }
    }
    if (radius > 0)
        paint.sphere(a.draft.origin + segments.back().end, radius, soft, 1.f);
    auto points = audio_path_points(segments);
    const auto mouse = ImGui::GetIO().MousePos;
    const float knob = tk::handle_radius();
    std::size_t over = SIZE_MAX;
    double nearest = std::numeric_limits<double>::infinity();
    std::vector<std::pair<ImVec2, bool>> screen(points.size());
    for (std::size_t i = 0; i < points.size(); ++i)
    {
        const Vec3 at = a.draft.origin + points[i];
        auto &[p, visible] = screen[i];
        visible = project(s.camera, at, origin, size, p);
        const float dx = mouse.x - p.x, dy = mouse.y - p.y;
        if (const double depth = length(at - s.camera.eye);
            visible && hovered && drag.point == SIZE_MAX && dx * dx + dy * dy <= knob * knob * 4 && depth < nearest)
        {
            over = i;
            nearest = depth;
        }
    }
    for (std::size_t i = 0; i < screen.size(); ++i)
        if (const auto &[p, visible] = screen[i]; visible)
        {
            const bool lit = i == over || i == drag.point;
            const float r = knob * (lit ? .8f : 2.f / 3);
            draw->AddRectFilled({p.x - r, p.y - r}, {p.x + r, p.y + r}, lit ? IM_COL32_WHITE : color);
            draw->AddRect({p.x - r, p.y - r}, {p.x + r, p.y + r}, IM_COL32(0, 0, 0, 220), 0, 0,
                          std::max(1.f, r / 6));
        }
    if (over != SIZE_MAX)
    {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ImGui::SetTooltip("Point %d of the sound path. Drag to move it, hold Shift to change its height.",
                          int(over) + 1);
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            const Vec3 at = a.draft.origin + points[over];
            drag = {over, a.inspected, points, {}, ImGui::GetIO().KeyShift, mouse};
            drag.per_unit = tk::axis_pixels_per_unit(s.camera, at, {0, 0, 1}, origin, size);
            // Seen level with the point there is no plane to slide on, so only its height can change.
            if (!drag.height && !on_level(s.camera.eye, ray, at, drag.grabbed))
                drag.height = true;
        }
    }
    bool released = false;
    if (drag.point < drag.start.size() && drag.point < points.size())
    {
        const Vec3 from = a.draft.origin + drag.start[drag.point];
        Vec3 to = from, hit;
        if (drag.height)
            to.z = tk::snap(from.z + tk::axis_drag_units(drag.mouse, drag.per_unit), s.grid);
        else if (on_level(s.camera.eye, ray, from, hit))
        {
            to.x = tk::snap(from.x + hit.x - drag.grabbed.x, s.grid);
            to.y = tk::snap(from.y + hit.y - drag.grabbed.y, s.grid);
        }
        // A click without a drag leaves an off-grid point where it is.
        const bool moved = mouse.x != drag.mouse.x || mouse.y != drag.mouse.y;
        points = drag.start;
        if (moved)
            points[drag.point] = to - a.draft.origin;
        const bool changed = !(points == drag.start);
        if (audio_path_points(segments) != points)
            set_audio_path_points(a.draft.properties, points);
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            released = changed;
            drag = {};
        }
    }
    if (hot && (over != SIZE_MAX || drag.point != SIZE_MAX))
        *hot = true;
    return released;
}
}
}
