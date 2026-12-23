#pragma once
// Resize the selection (brushes, brush entities such as triggers, water and groups, point origins, mesh layers):
// face handles in the viewport and Width, Depth, Height in the inspector. Both run rsr::map::resize_selection and offer
// the adjust last operation box with the 3 sizes.
namespace brush_resize
{
// Which side of each axis stays put: -1 the minimum, 1 the maximum, 0 the centre.
using Anchor = std::array<int, 3>;
struct Extent
{
    std::uint64_t revision = ~0ull, selection = ~0ull;
    bool valid{};
    Vec3 low{}, high{};
};
inline bool extent(const State &s, Vec3 &low, Vec3 &high)
{
    static Extent e;
    if (e.revision != s.editor.revision() || e.selection != s.editor.selection_revision())
    {
        e.revision = s.editor.revision();
        e.selection = s.editor.selection_revision();
        e.valid = !s.editor.selection().empty() &&
                  selection_extent(s.editor, s.editor.selection(), e.low, e.high);
    }
    low = e.low;
    high = e.high;
    return e.valid;
}
// The box of the given size held at the anchors of [low, high].
inline void sized(Vec3 low, Vec3 high, Vec3 size, const Anchor &anchor, Vec3 &to_low, Vec3 &to_high)
{
    auto one = [&](double lo, double hi, double extent, int side, double &a, double &b) {
        a = side < 0 ? lo : side > 0 ? hi - extent : (lo + hi - extent) * .5;
        b = a + extent;
    };
    one(low.x, high.x, size.x, anchor[0], to_low.x, to_high.x);
    one(low.y, high.y, size.y, anchor[1], to_low.y, to_high.y);
    one(low.z, high.z, size.z, anchor[2], to_low.z, to_high.z);
}
// Applies a resize from [low, high] to [to_low, to_high] as one undo step and offers the box (Width, Depth, Height
// rerun from the starting selection with the same anchors).
inline bool apply(State &s, Vec3 low, Vec3 high, Vec3 to_low, Vec3 to_high, const Anchor &anchor, const char *name)
{
    const auto token = redo_box::begin(s);
    std::string error;
    if (!resize_selection(s.editor, low, high, to_low, to_high, error))
    {
        if (!error.empty())
            s.status = error;
        return false;
    }
    changed(s);
    const Vec3 size = to_high - to_low;
    const double step = s.grid > 0 ? double(s.grid) : 1.;
    redo_box::offer(s, token, name,
                    {redo_box::number("Width", size.x, "u", step / 8, 0), redo_box::number("Depth", size.y, "u", step / 8, 0),
                     redo_box::number("Height", size.z, "u", step / 8, 0)},
                    [anchor](State &st, const std::vector<redo_box::Field> &f, std::string &why) {
                        Vec3 lo, hi, a, b;
                        if (!selection_extent(st.editor, st.editor.selection(), lo, hi))
                        {
                            why = "The resized selection no longer exists.";
                            return false;
                        }
                        sized(lo, hi, {f[0].value, f[1].value, f[2].value}, anchor, a, b);
                        if (!resize_selection(st.editor, lo, hi, a, b, why))
                            return false;
                        changed(st);
                        return true;
                    });
    s.status = "Resized. Ctrl+Z undoes it.";
    return true;
}
// Face handles on the selection's bounds; true while a handle is hot or dragged (the caller skips picking).
inline bool viewport(State &s, Vec3 ray, bool hovered, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    static tool_kit::BoxDrag drag;
    static CompileBounds live;
    Vec3 low, high;
    if (!extent(s, low, high))
    {
        drag.face = -1;
        return false;
    }
    if (drag.face < 0)
        live = {low, high};
    bool hot = false;
    const double grid = s.move_grid && s.grid > 0 ? double(s.grid) : 0.;
    if (tool_kit::box_handles(s.camera, live, ray, hovered, grid, draw, origin, size, IM_COL32(255, 184, 81, 255), drag,
                              &hot))
    {
        // The dragged face's opposite side stays put; the other axes keep their centre, height keeps its base.
        Anchor anchor{0, 0, -1};
        anchor[std::size_t(drag.released_face / 2)] = drag.released_face % 2 ? -1 : 1;
        apply(s, low, high, live.minimum, live.maximum, anchor, "Resize");
        live = {low, high};
    }
    return hot;
}
// Width, Depth and Height of the selection in the inspector: typed or dragged values resize about the base centre.
inline void inspector_fields(State &s)
{
    Vec3 low, high;
    if (!extent(s, low, high))
        return;
    const Vec3 now = high - low;
    if (!(now.x > 0 || now.y > 0 || now.z > 0))
        return; // a single point has no size to set
    static double edit[3]{};
    static std::uint64_t shown = ~0ull, shown_selection = ~0ull;
    static bool editing = false;
    if (!editing || shown != s.editor.revision() || shown_selection != s.editor.selection_revision())
    {
        edit[0] = now.x;
        edit[1] = now.y;
        edit[2] = now.z;
        shown = s.editor.revision();
        shown_selection = s.editor.selection_revision();
    }
    const double step = s.grid > 0 ? double(s.grid) : 1.;
    const char *labels[] = {"Width", "Depth", "Height"};
    const char *ids[] = {"##size-width", "##size-depth", "##size-height"};
    const char *tips[] = {"Size along X", "Size along Y", "Size along Z, from the base up"};
    const double zero = 0, most = std::numeric_limits<double>::max();
    bool commit = false;
    editing = false;
    for (int i = 0; i < 3; ++i)
    {
        inspector_label(labels[i]);
        ImGui::SetNextItemWidth(-1);
        ImGui::DragScalar(ids[i], ImGuiDataType_Double, &edit[i], float(step / 8), &zero, &most, "%.0f");
        editing |= ImGui::IsItemActive();
        commit |= ImGui::IsItemDeactivatedAfterEdit();
        inspector_tip(tips[i]);
    }
    if (commit)
    {
        Vec3 a, b;
        const Anchor anchor{0, 0, -1};
        sized(low, high, {edit[0], edit[1], edit[2]}, anchor, a, b);
        apply(s, low, high, a, b, anchor, "Resize");
        editing = false;
    }
}
}
