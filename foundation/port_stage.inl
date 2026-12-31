#pragma once
/* Drawing shared by the port pages (RePort lanes): the lit steel ground, the slanted gate an asset crosses from its
   source format into Season 3, picture halves cut along the gate, sign plates, the figure strip, the conversion plan
   and the bone asset sheet. Built on plate_ui.inl; every size is in pixels at UI scale 1.
   Included inside rsr::universal_internal by each page's translation unit, so everything here is inline. */
#include "plate_ui.inl"
/* Page data of the port pages, modules/RePort/report_view.json (report_model_view.inl). */
namespace report_view
{
const V *find(std::initializer_list<const char *> path);
float number(const char *group, const char *key);
std::string words(std::initializer_list<const char *> path);
std::array<float, 2> range(const char *group, const char *key);
} // namespace report_view
namespace stage
{
using plate::at;
using plate::dl;
using plate::Face;
using plate::fill;
using plate::gradient;
using plate::plate_shape;
using plate::Points;
using plate::rgb;
using plate::sc;
using plate::text;
using plate::text_within;
using plate::type;
using plate::width;

constexpr ImU32 kTeal = rgb(0x3fb8a8), kTealBright = rgb(0x62d2c3), kTealDeep = rgb(0x277268), kMint = rgb(0x91ed9f),
                kOrange = rgb(0xff8a2a), kRed = rgb(0xc8412f), kGood = rgb(0x4fc383), kPanel = rgb(0x1e2025),
                kRaised = rgb(0x26292f), kSheet = rgb(0x2a2d33), kLine = rgb(0x2b2e34), kGround = rgb(0x15181b),
                kInkPlate = rgb(0x1b1e21), kText = plate::kSideText, kDim = plate::kSideDim, kInk = plate::kInk,
                kInkDim = plate::kInkDim, kTealInk = rgb(0x0d2622);
/* Colours of the sheets and rows that repeat, as gradient stops. */
inline const std::vector<plate::Stop> &teal_stops()
{
    static const std::vector<plate::Stop> stops{{0, 0x4bc4b4}, {.45f, 0x3fb8a8}, {1, 0x2f9587}};
    return stops;
}
inline void steel(ImVec2 a, ImVec2 b)
{
    gradient({a, {b.x, a.y}, b, {a.x, b.y}}, a, b, 165, {{0, 0x7b8286}, {.4f, 0x5f666b}, {1, 0x474d52}});
}
inline void frame(const Points &p, ImU32 c, float thickness)
{
    dl()->AddPolyline(p.data(), int(p.size()), c, ImDrawFlags_Closed, thickness);
}

/* The gate: a band slanted by a quarter of its height, centred on x at mid height. */
struct Gate
{
    ImVec2 a, b;
    float x = 0, wide = 0;
    float edge(float y, bool right) const
    {
        const float h = std::max(1.f, b.y - a.y);
        return x + (right ? .5f : -.5f) * wide + h * .25f * (1 - 2 * (y - a.y) / h);
    }
};
enum class Side
{
    Source,
    Band,
    Target
};
/* Part of a convex shape on one side of a gate edge: left keeps what lies left of it. */
inline Points cut(const Points &shape, const Gate &g, bool rightEdge, bool left)
{
    Points out;
    const auto off = [&](ImVec2 p) { return (p.x - g.edge(p.y, rightEdge)) * (left ? -1.f : 1.f); };
    for (std::size_t i = 0; i < shape.size(); ++i)
    {
        const ImVec2 p = shape[i], q = shape[(i + 1) % shape.size()];
        const float dp = off(p), dq = off(q);
        if (dp >= 0)
            out.push_back(p);
        if ((dp > 0 && dq < 0) || (dp < 0 && dq > 0))
        {
            const float t = dp / (dp - dq);
            out.push_back({p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t});
        }
    }
    return out;
}
inline Points part(const Points &shape, const Gate &g, Side side)
{
    if (side == Side::Source)
        return cut(shape, g, false, true);
    if (side == Side::Target)
        return cut(shape, g, true, false);
    return cut(cut(shape, g, false, false), g, true, true);
}
inline Points box(ImVec2 a, ImVec2 b)
{
    return {a, {b.x, a.y}, b, {a.x, b.y}};
}
inline void gate_ground(const Gate &g)
{
    const auto all = box(g.a, g.b);
    gradient(all, g.a, g.b, 160, {{0, 0xf6f2e6}, {.45f, 0xe6e1d3}, {1, 0xc3bdae}});
    if (const auto right = part(all, g, Side::Target); right.size() > 2)
        gradient(right, g.a, g.b, 160, {{0, 0x5cc9ba}, {.35f, 0x3fb8a8}, {1, 0x22695f}});
    fill(part(all, g, Side::Band), kGround);
}
/* Edge bars of the gate: source left, target right. Drawn over the pictures, so their cut edges never show. */
inline void gate_edges(const Gate &g, bool blocked = false)
{
    if (g.wide <= 0)
        return;
    const float bar = std::max(3 * sc(), g.wide / 12);
    dl()->PushClipRect(g.a, g.b, true);
    for (const bool right : {false, true})
    {
        const float x0 = g.edge(g.a.y, right), x1 = g.edge(g.b.y, right), half = bar * .5f;
        const ImVec2 q[4]{{x0 - half, g.a.y}, {x0 + half, g.a.y}, {x1 + half, g.b.y}, {x1 - half, g.b.y}};
        dl()->AddConvexPolyFilled(q, 4, right ? blocked ? kRed : kMint : kOrange);
    }
    dl()->PopClipRect();
}
/* The part of a picture inside a convex shape; the picture itself fills ia..ib. */
inline void picture(ImTextureRef texture, ImVec2 ia, ImVec2 ib, const Points &shape, ImU32 tint = plate::kWhite)
{
    const int n = int(shape.size());
    if (n < 3 || ib.x <= ia.x || ib.y <= ia.y)
        return;
    auto *list = dl();
    list->PushTexture(texture);
    list->PrimReserve((n - 2) * 3, n);
    const auto first = list->_VtxCurrentIdx;
    for (int i = 0; i < n; ++i)
        list->PrimWriteVtx(shape[std::size_t(i)],
                           {(shape[std::size_t(i)].x - ia.x) / (ib.x - ia.x),
                            (shape[std::size_t(i)].y - ia.y) / (ib.y - ia.y)},
                           tint);
    for (int i = 2; i < n; ++i)
    {
        list->PrimWriteIdx(ImDrawIdx(first));
        list->PrimWriteIdx(ImDrawIdx(first + unsigned(i) - 1));
        list->PrimWriteIdx(ImDrawIdx(first + unsigned(i)));
    }
    list->PopTexture();
}

/* Ink sign plate with a coloured left bar. */
inline ImVec2 sign_size(const std::string &title, const std::string &detail)
{
    return {std::max(width(type(Face::Saira, 20), title), width(type(Face::Body, 16), detail)) + 44 * sc(), 58 * sc()};
}
inline void sign(ImVec2 p, const std::string &title, const std::string &detail, ImU32 bar)
{
    const ImVec2 size = sign_size(title, detail), b{p.x + size.x, p.y + size.y};
    fill(plate_shape(p, b, 12 * sc()), kInkPlate);
    fill(p, {p.x + 8 * sc(), b.y}, bar);
    text(type(Face::Saira, 20), at(p, 22, 6), 26 * sc(), plate::kWhite, title);
    text(type(Face::Body, 16), at(p, 22, 32), 20 * sc(), rgb(0xc9ccd0), detail);
}
/* Large percent plate; its bottom centre sits at p. */
inline void percent_plate(ImVec2 p, float fraction)
{
    char label[16];
    std::snprintf(label, sizeof label, "%d%%", int(std::clamp(fraction, 0.f, 1.f) * 100 + .5f));
    const auto t = type(Face::Stencil, 34);
    const float w = std::max(112 * sc(), width(t, label) + 24 * sc()), h = 44 * sc();
    const ImVec2 a{std::round(p.x - w * .5f), std::round(p.y - h)}, b{a.x + w, a.y + h};
    fill(a, b, kOrange);
    text(t, {a.x + (w - width(t, label)) * .5f, a.y}, h, rgb(0x17120c), label);
}

/* Dark choice bar over a picture. Returns true when the value changed. */
inline float choice_width(const std::vector<std::string> &labels)
{
    float w = 8 * sc();
    for (const auto &l : labels)
        w += width(type(Face::Body, 18), l) + 28 * sc();
    return w;
}
inline bool choice(const char *id, int *value, const std::vector<std::string> &labels, ImVec2 p,
                   const std::vector<bool> &enabled = {}, const std::vector<std::string> &tips = {})
{
    const float h = 40 * sc();
    fill(p, {p.x + choice_width(labels), p.y + h}, kInkPlate, 5 * sc());
    bool changed = false;
    float x = p.x + 4 * sc();
    ImGui::PushID(id);
    for (std::size_t i = 0; i < labels.size(); ++i)
    {
        const bool on = i >= enabled.size() || enabled[i], chosen = *value == int(i);
        const float w = width(type(Face::Body, 18), labels[i]) + 28 * sc();
        const ImVec2 a{x, p.y + 4 * sc()}, b{x + w, p.y + h - 4 * sc()};
        ImGui::PushID(int(i));
        if (plate::area("choice", a, b, on) && !chosen)
            *value = int(i), changed = true;
        const bool hover = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
        if (chosen || (hover && on))
            fill(a, b, chosen ? kTeal : rgb(0x33383e), 4 * sc());
        if (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible)
            dl()->AddRect(a, b, kText, 4 * sc());
        text(type(Face::Body, 18), {a.x + 14 * sc(), a.y}, b.y - a.y,
             chosen ? kTealInk : ui::with_alpha(kText, on ? 1.f : .4f), labels[i]);
        if (hover && i < tips.size() && !tips[i].empty())
            ImGui::SetItemTooltip("%s", tips[i].c_str());
        ImGui::PopID();
        x += w;
    }
    ImGui::PopID();
    return changed;
}
/* Tabs of the bench under the picture. */
inline bool tabs(const char *id, int *value, const std::vector<std::string> &labels, ImVec2 p,
                 const std::function<void(int)> &mark = {})
{
    bool changed = false;
    float x = p.x;
    const auto t = type(Face::Body, 18);
    ImGui::PushID(id);
    for (std::size_t i = 0; i < labels.size(); ++i)
    {
        const bool chosen = *value == int(i);
        const ImVec2 a{x, p.y}, b{x + width(t, labels[i]) + 28 * sc(), p.y + 36 * sc()};
        ImGui::PushID(int(i));
        if (plate::area("tab", a, b) && !chosen)
            *value = int(i), changed = true;
        if (mark)
            mark(int(i)); // tutorial ids of the tab just drawn
        const bool hover = ImGui::IsItemHovered(), focus = ImGui::IsItemFocused() && ImGui::GetIO().NavVisible;
        fill(a, b, chosen ? kInkPlate : hover ? rgb(0x3f454b) : rgb(0x32373c), 4 * sc());
        if (chosen)
            fill({a.x, b.y - 3 * sc()}, b, kTealBright);
        if (focus)
            dl()->AddRect(a, b, kText, 4 * sc());
        text(t, {a.x + 14 * sc(), a.y}, b.y - a.y, chosen ? plate::kWhite : kText, labels[i]);
        ImGui::PopID();
        x = b.x + 6 * sc();
    }
    ImGui::PopID();
    return changed;
}
/* Dark button on steel or a sheet. */
inline float small_button_width(const std::string &label)
{
    return width(type(Face::Body, 18), label) + 28 * sc();
}
inline bool small_button(const char *id, const std::string &label, ImVec2 a, ImVec2 b, bool enabled = true,
                         ImU32 face = kInkPlate, ImU32 ink = kText)
{
    const bool hit = plate::area(id, a, b, enabled);
    const bool hover = enabled && ImGui::IsItemHovered(), focus = ImGui::IsItemFocused() && ImGui::GetIO().NavVisible;
    fill(a, b, ui::with_alpha(face, enabled ? 1.f : .5f), 4 * sc());
    if (hover)
        fill(a, b, IM_COL32(255, 255, 255, 28), 4 * sc());
    if (focus)
        dl()->AddRect(a, b, kTealBright, 4 * sc());
    const auto t = type(Face::Body, 18);
    text_within(t, {a.x + std::max(6 * sc(), (b.x - a.x - width(t, label)) * .5f), a.y}, b.y - a.y, b.x - 4 * sc(),
                ui::with_alpha(ink, enabled ? 1.f : .45f), label);
    return hit;
}
inline void arrow(ImVec2 c, ImU32 color, float half = 7)
{
    const float h = half * sc(), w = 1.8f * sc();
    dl()->AddLine({c.x - h, c.y}, {c.x + h, c.y}, color, w);
    dl()->AddLine({c.x + h - 5 * sc(), c.y - 5 * sc()}, {c.x + h, c.y}, color, w);
    dl()->AddLine({c.x + h - 5 * sc(), c.y + 5 * sc()}, {c.x + h, c.y}, color, w);
}
inline void tick(ImVec2 c, ImU32 color)
{
    const ImVec2 p[3]{{c.x - 6 * sc(), c.y}, {c.x - 2 * sc(), c.y + 4 * sc()}, {c.x + 6 * sc(), c.y - 5 * sc()}};
    dl()->AddPolyline(p, 3, color, 0, 2 * sc());
}

struct Figure
{
    std::string value, label;
};
/* Thousands in groups of 3, separated by a space. */
inline std::string grouped(std::uint64_t n)
{
    auto s = std::to_string(n);
    for (int i = int(s.size()) - 3; i > 0; i -= 3)
        s.insert(std::size_t(i), " ");
    return s;
}
inline void figures(ImVec2 a, ImVec2 b, const std::vector<Figure> &list)
{
    fill(a, b, rgb(0x15181b, 205));
    if (list.empty())
        return;
    const float cell = (b.x - a.x) / float(list.size());
    for (std::size_t i = 0; i < list.size(); ++i)
    {
        const float x = a.x + cell * float(i);
        text_within(type(Face::Saira, 20), {x + 16 * sc(), a.y + 4 * sc()}, 24 * sc(), x + cell - 4 * sc(), plate::kWhite,
                    list[i].value);
        text_within(type(Face::Body, 15), {x + 16 * sc(), a.y + 27 * sc()}, 20 * sc(), x + cell - 4 * sc(),
                    rgb(0xc9ccd0), list[i].label);
        if (i)
            fill({x, a.y + 10 * sc()}, {x + 1, b.y - 10 * sc()}, IM_COL32(255, 255, 255, 40));
    }
}

/* Conversion plan row: what the source is on bone, what it becomes on teal. */
struct PlanRow
{
    std::string kind, detail, from, to, note, tip;
    bool blocked = false;
};
inline float plan_row_height()
{
    return 38 * sc();
}
/* Returns true when the row was clicked. */
inline bool plan_row(const char *id, ImVec2 p, float w, const PlanRow &row)
{
    const float h = plan_row_height(), slant = h * .5f, middle = 56 * sc(), left = std::round((w - middle) * .5f);
    const ImVec2 la = p, lb{p.x + left, p.y + h}, ra{p.x + left + middle - slant, p.y}, rb{p.x + w, p.y + h};
    const bool hit = plate::area(id, p, {p.x + w, p.y + h}), hover = ImGui::IsItemHovered(),
               focus = ImGui::IsItemFocused() && ImGui::GetIO().NavVisible;
    plate::bone({la, lb.x > la.x ? ImVec2{lb.x, la.y} : la, {lb.x - slant, lb.y}, {la.x, lb.y}}, la, lb);
    fill(la, {la.x + 6 * sc(), lb.y}, kOrange);
    const auto strong = type(Face::Semi, 17), body = type(Face::Body, 16), mono = type(Face::Mono, 16);
    const float kindX = la.x + 18 * sc(), kindEnd = la.x + std::max(150 * sc(), left * .32f), fromEnd = lb.x - slant - 14 * sc();
    // The format never covers the kind: a long one starts after it and is shortened.
    const float fromX = std::max(fromEnd - width(mono, row.from), kindX + width(strong, row.kind) + 16 * sc());
    text_within(strong, {kindX, la.y}, h, kindEnd - 6 * sc(), kInk, row.kind);
    text_within(body, {kindEnd, la.y}, h, fromX - 16 * sc(), kInkDim, row.detail);
    text_within(mono, {fromX, la.y}, h, fromEnd, kInk, row.from);
    arrow({p.x + left + (middle - slant) * .5f - 2 * sc(), p.y + h * .5f}, row.blocked ? rgb(0xffb4a8) : plate::kWhite);
    const Points target{{ra.x + slant, ra.y}, {rb.x, ra.y}, rb, {ra.x, rb.y}};
    if (row.blocked)
    {
        fill(target, kRed);
        plate::stripes({rb.x - 90 * sc(), ra.y}, rb, 6, 12, IM_COL32(0, 0, 0, 50), true);
    }
    else
        gradient(target, ra, rb, 170, teal_stops());
    const ImU32 ink = row.blocked ? plate::kWhite : kTealInk;
    const float noteX = std::max(ra.x + 150 * sc(), ra.x + slant + 16 * sc() + width(mono, row.to) + 16 * sc());
    text_within(mono, {ra.x + slant + 10 * sc(), ra.y}, h, rb.x - 8 * sc(), ink, row.to);
    text_within(body, {noteX, ra.y}, h, rb.x - 10 * sc(), ink, row.note);
    if (hover)
    {
        frame(target, IM_COL32(255, 255, 255, 90), 1);
        const auto &tip = row.tip.empty() ? row.note : row.tip;
        if (!tip.empty())
            ImGui::SetItemTooltip("%s", tip.c_str());
    }
    if (focus)
        dl()->AddRect(p, {p.x + w, p.y + h}, plate::kWhite, 0, 0, 2 * sc());
    return hit;
}

/* Asset sheet: teal name band over bone rows. */
struct SheetRow
{
    std::string label, value, action, tip;
    bool blocked = false;
};
struct Sheet
{
    std::string name, status, tip;
    std::vector<Figure> cells;
    std::vector<SheetRow> rows;
    bool removable = false, blocked = false;
    ui::Icon icon = ui::Icon::Trash;
    const char *remove_tip = "Remove";
};
constexpr int kSheetNothing = -1, kSheetRemove = -2;
/* Draws the sheet at the cursor and moves the cursor below it. Returns the row whose action was used, kSheetRemove or
   kSheetNothing. */
inline int sheet(const char *id, const Sheet &s)
{
    int used = kSheetNothing;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x, band = 64 * sc(), cells = s.cells.empty() ? 0 : 50 * sc(),
                line = 36 * sc();
    const float h = band + cells + line * float(s.rows.size());
    const ImVec2 b{p.x + w, p.y + h};
    ImGui::PushID(id);
    plate::shadow(p, b, 0);
    if (h > band)
    {
        Points body{{p.x, p.y + band}, {b.x, p.y + band}, {b.x, b.y - 12 * sc()}, {b.x - 12 * sc(), b.y}, {p.x, b.y}};
        plate::bone(body, {p.x, p.y + band}, b);
    }
    gradient(box(p, {b.x, p.y + band}), p, {b.x, p.y + band}, 170, teal_stops());
    const float nameEnd = b.x - (s.removable ? 56 : 14) * sc();
    text_within(type(Face::Saira, 22), at(p, 16, 6), 30 * sc(), nameEnd, kTealInk, s.name);
    text_within(type(Face::Body, 16), at(p, 16, 36), 20 * sc(), nameEnd, s.blocked ? rgb(0x5a130a) : kTealInk, s.status);
    if (s.removable)
    {
        const ImVec2 a{b.x - 50 * sc(), p.y + 14 * sc()}, e{b.x - 14 * sc(), p.y + 50 * sc()};
        if (plate::area("remove", a, e))
            used = kSheetRemove;
        fill(a, e, ImGui::IsItemHovered() ? rgb(0x1b5f56) : rgb(0x2a7f73), 4 * sc());
        ui::draw_icon(dl(), s.icon, {(a.x + e.x) * .5f, (a.y + e.y) * .5f}, 18 * sc(), plate::kWhite);
        ImGui::SetItemTooltip("%s", s.remove_tip);
    }
    if (!s.cells.empty())
    {
        // Each cell gets the width of its words and an equal share of what is left.
        const auto small_type = type(Face::Body, 15);
        float words = 0, x = p.x;
        for (const auto &c : s.cells)
            words += width(small_type, c.label);
        const float spare = std::max(0.f, w - words) / float(s.cells.size());
        for (std::size_t i = 0; i < s.cells.size(); ++i)
        {
            const float y = p.y + band, cell = width(small_type, s.cells[i].label) + spare;
            text_within(type(Face::Saira, 20), {x + 12 * sc(), y + 3 * sc()}, 24 * sc(), x + cell - 4 * sc(), kInk,
                        s.cells[i].value);
            text_within(type(Face::Body, 15), {x + 12 * sc(), y + 26 * sc()}, 20 * sc(), x + cell - 4 * sc(), kInkDim,
                        s.cells[i].label);
            if (i)
                fill({x, y}, {x + 2 * sc(), y + cells}, rgb(0x9f9a8d));
            x += cell;
        }
    }
    float y = p.y + band + cells;
    for (std::size_t i = 0; i < s.rows.size(); ++i, y += line)
    {
        const auto &r = s.rows[i];
        ImGui::PushID(int(i));
        fill({p.x, y}, {b.x, y + 1.5f * sc()}, rgb(0x9f9a8d));
        float right = b.x - 14 * sc();
        if (!r.action.empty())
        {
            const float bw = small_button_width(r.action) - 8 * sc();
            if (small_button("act", r.action, {right - bw, y + 4 * sc()}, {right, y + line - 3 * sc()}))
                used = int(i);
            right -= bw + 8 * sc();
        }
        const float value = r.label.empty() ? p.x + 16 * sc() : p.x + 112 * sc();
        if (!r.label.empty())
            text_within(type(Face::Body, 16), {p.x + 16 * sc(), y}, line, value - 6 * sc(), kInkDim, r.label);
        text_within(type(r.blocked ? Face::Semi : Face::Body, 17), {value, y}, line, right, r.blocked ? rgb(0x9c2a1b) : kInk,
                    r.value);
        if (!r.tip.empty() && ImGui::IsMouseHoveringRect({p.x, y}, {right, y + line}) && ImGui::IsWindowHovered())
            ImGui::SetTooltip("%s", r.tip.c_str());
        ImGui::PopID();
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos({p.x, b.y + 12 * sc()});
    ImGui::Dummy({0, 0});
    return used;
}

/* Thumbnail filling a..b; the longer side of the picture is cut evenly. Thumbnails are square with the picture
   fitted inside, so the cut starts from the part it really covers. */
inline void cover(const ui::ThumbResult &image, ImVec2 a, ImVec2 b)
{
    const float iw = image.width ? float(image.width) : 1, ih = image.height ? float(image.height) : 1,
                side = std::max(iw, ih), w = std::max(1.f, b.x - a.x), h = std::max(1.f, b.y - a.y);
    ImVec2 half{iw / side * .5f, ih / side * .5f};
    if (half.x * h > half.y * w)
        half.x = half.y * w / h;
    else
        half.y = half.x * h / w;
    dl()->AddImage(image.texture, a, b, {.5f - half.x, .5f - half.y}, {.5f + half.x, .5f + half.y});
}
/* Queue row: picture, name and detail on bone, state on the right edge. The caller owns the item under it. */
enum class RowState
{
    Waiting,
    Working,
    Done,
    Blocked
};
inline float queue_row_height()
{
    return 48 * sc();
}
/* The picture at the left of a queue row. */
inline ImVec2 queue_row_picture()
{
    return {68 * sc(), queue_row_height()};
}
inline void queue_row(ImVec2 a, ImVec2 b, const std::string &name, const std::string &detail, RowState state, bool selected,
                      bool hovered, const ui::ThumbResult &image, ui::Icon icon, float progress = 0)
{
    const float edge = 6 * sc(), cell = 32 * sc(), picture = queue_row_picture().x;
    const ImVec2 body{a.x + edge + picture, a.y}, tail{b.x - cell, a.y};
    fill(a, {a.x + edge, b.y}, state == RowState::Blocked ? kRed : kOrange);
    fill({a.x + edge, a.y}, {body.x, b.y}, rgb(0x2b3034));
    if (image.ready)
        cover(image, {a.x + edge, a.y}, {body.x, b.y});
    else
        ui::draw_icon(dl(), icon, {a.x + edge + picture * .5f, (a.y + b.y) * .5f}, 22 * sc(),
                      kText);
    if (selected)
        gradient(box(body, {tail.x, b.y}), body, {tail.x, b.y}, 170, teal_stops());
    else
        plate::bone(box(body, {tail.x, b.y}), body, {tail.x, b.y});
    if (hovered && !selected)
        fill(body, {tail.x, b.y}, IM_COL32(255, 255, 255, 60));
    text_within(type(Face::Semi, 17), {body.x + 10 * sc(), a.y + 3 * sc()}, 23 * sc(), tail.x - 6 * sc(), kInk, name);
    text_within(type(Face::Body, 15), {body.x + 10 * sc(), a.y + 24 * sc()}, 20 * sc(), tail.x - 6 * sc(),
                selected ? kTealInk : kInkDim, detail);
    const ImVec2 mark{(tail.x + b.x) * .5f, (a.y + b.y) * .5f};
    if (state == RowState::Blocked)
    {
        fill(tail, b, kRed);
        fill({mark.x - 1.5f * sc(), mark.y - 9 * sc()}, {mark.x + 1.5f * sc(), mark.y + 3 * sc()}, plate::kWhite);
        fill({mark.x - 1.5f * sc(), mark.y + 6 * sc()}, {mark.x + 1.5f * sc(), mark.y + 9 * sc()}, plate::kWhite);
    }
    else if (state == RowState::Done)
        fill(tail, b, kTealDeep), tick(mark, plate::kWhite);
    else
    {
        fill(tail, b, selected ? kInkPlate : rgb(0xc9c4b5));
        arrow(mark, state == RowState::Working ? kOrange : selected ? plate::kWhite : kInkDim, 6);
    }
    if (progress > 0)
    {
        fill({body.x, b.y - 4 * sc()}, {tail.x, b.y}, rgb(0x17191b, 120));
        fill({body.x, b.y - 4 * sc()}, {body.x + (tail.x - body.x) * std::min(1.f, progress), b.y}, kOrange);
    }
}
/* Dashed area that takes files. Returns true when clicked. */
inline bool drop_area(const char *id, const std::string &label, ImVec2 a, ImVec2 b)
{
    const bool hit = plate::area(id, a, b);
    const ImU32 c = ImGui::IsItemHovered() || ImGui::IsItemFocused() ? plate::kWhite : rgb(0xd4d8da);
    const float dash = 8 * sc(), step = 14 * sc(), t = 2 * sc();
    for (float x = a.x; x < b.x; x += step)
        for (const float y : {a.y, b.y - t})
            fill({x, y}, {std::min(b.x, x + dash), y + t}, c);
    for (float y = a.y; y < b.y; y += step)
        for (const float x : {a.x, b.x - t})
            fill({x, y}, {x + t, std::min(b.y, y + dash)}, c);
    const auto f = type(Face::Body, 18);
    text_within(f, {a.x + std::max(8 * sc(), (b.x - a.x - width(f, label)) * .5f), a.y}, b.y - a.y, b.x - 6 * sc(), c, label);
    return hit;
}
/* Ink summary at the foot of a queue. */
inline float summary_height(std::size_t lines)
{
    return (20 + 26 + 22 * float(lines)) * sc();
}
inline void summary(ImVec2 a, ImVec2 b, const std::string &title, const std::vector<std::string> &lines,
                    const std::string &right = {})
{
    fill(a, b, kInkPlate);
    const auto head = type(Face::Saira, 20);
    text_within(head, at(a, 14, 8), 28 * sc(), b.x - 10 * sc() - width(head, right), plate::kWhite, title);
    text(head, {b.x - 14 * sc() - width(head, right), a.y + 8 * sc()}, 28 * sc(), kMint, right);
    for (std::size_t i = 0; i < lines.size(); ++i)
        text_within(type(Face::Body, 16), at(a, 14, 38 + 22 * float(i)), 22 * sc(), b.x - 10 * sc(), rgb(0xc9ccd0), lines[i]);
}
/* Column heading on steel or a panel: name left, figure right. */
inline void heading(const std::string &name, const std::string &right = {}, float size = 20)
{
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x, h = (size + 10) * sc();
    text_within(type(Face::Saira, size), p, h, p.x + w - 60 * sc(), plate::kWhite, name);
    const auto t = type(Face::Body, 16);
    text(t, {p.x + w - width(t, right), p.y}, h, rgb(0xd5d9dc), right);
    ImGui::Dummy({w, h});
}

/* A model as the port pages show it: studio pictures from the native renderer plus its figures. Loaded off the UI
   thread, kept for as long as a page asks for it (report_model_view.inl). */
struct ModelSource
{
    std::string path;       // loose model file, or empty
    std::uint64_t guid = 0; // packaged model of the loaded packages, or 0
    std::string name;       // member name inside a game package, with package set
    std::shared_ptr<const std::vector<Package>> packages; // where a member or a loose model finds its materials
    bool operator==(const ModelSource &) const = default;
    bool empty() const { return path.empty() && !guid && name.empty(); }
};
struct ModelFacts
{
    std::string name, format; // format: container and version read from the file
    std::uint64_t vertices = 0, triangles = 0;
    std::size_t bones = 0, materials = 0, skins = 0, bodygroups = 0, attachments = 0;
    std::optional<std::size_t> sequences;
};
struct ModelView
{
    std::shared_ptr<const ModelPreview> model;
    std::shared_ptr<const ModelFacts> facts;
    MaterialPreviewStudio image;
    std::string error;
    bool pending = false;
};
ModelView model_view(const char *id, const ModelSource &, const studio_render::View &, ImVec2 size, unsigned styles);
/* Model joints and bones over a picture that fills a..b. */
void draw_bones(const ModelPreview &, const studio_render::Projection &, ImVec2 a, ImVec2 b);
std::vector<Figure> figures_of(const ModelFacts &);
/* Textured studio picture of a model, rendered for the box of this size it covers; a model no picture asked for since
   the last frame lets go of its data. */
ui::ThumbResult model_thumb(const ModelSource &, ImVec2 size);
/* Container and version of a loose model file, read from its header; empty when it is not a model. */
std::string model_format(const std::string &path);

/* The gate with 1 model crossing it. */
enum Shown
{
    ShowSource,
    ShowSplit,
    ShowTarget
};
enum Style
{
    StyleTextured,
    StyleWire,
    StyleBones
};
struct Camera
{
    studio_render::View view;
    bool dragging = false;
};
struct Crossing
{
    ModelSource source, target; // target: the converted model, once there is one
    int shown = ShowSplit, style = StyleTextured;
    float position = .53f, wide = 110; // gate centre as a share of the width, gate width in pixels
    float left = 0;                   // share of the width the model leaves free at the left
    bool blocked = false, fixed = false; // fixed: no orbit or zoom, for a picture inside another control
    std::string empty; // shown when there is no model
};
/* Draws ground, pictures and gate, and takes orbit and zoom input. Returns the source view. */
ModelView crossing(const char *id, const Crossing &, Camera &, ImVec2 a, ImVec2 b);
/* The gate with a material on a sphere or cube: 1 before and 1 after picture beside it, or 1 shape across it. */
struct SurfaceCrossing
{
    std::optional<MaterialPreviewRequest> source, target; // no value: that side stays empty
    bool pair = false;
    float position = .5f, wide = 110;
    bool blocked = false;
    std::string empty; // shown when neither side has a picture
};
struct SurfaceView
{
    std::string error;
    bool pending = false;
};
SurfaceView crossing(const char *id, const SurfaceCrossing &, Camera &, ImVec2 a, ImVec2 b);
} // namespace stage
