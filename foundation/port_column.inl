#pragma once
/* The 3 parts every RePort lane shares: the queue column on the left, the page tabs of the sheet on the right and the
   bench below the picture. A lane fills in what it has; everything is drawn with port_stage.inl.
   Included inside rsr::universal_internal by each page's translation unit, so everything here is inline. */
#include "port_stage.inl"
namespace stage
{
/* Column widths and the height of the bench for the room a lane has. */
struct LaneSize
{
    float queue = 0, centre = 0, props = 0, height = 0, bench = 0;
};
/* Height of the bench. The picture above it always keeps the room for its tools on 2 lines, the signs, the gaps between
   them and the strip of figures, so nothing in it covers anything else. */
inline float bench_height(float room, float share = .4f)
{
    const float tools = 2 * 40 + 8, signs = 8 + 58, edges = 2 * 16, figures = 52;
    const float wanted = std::max(230 * sc(), share > .5f ? room * share : std::min(316 * sc(), room * share));
    return std::max(room * .25f, std::min(wanted, room - (tools + signs + edges + figures) * sc()));
}
inline LaneSize lane_size(const char *queue, const char *props)
{
    const ImVec2 room = ImGui::GetContentRegionAvail();
    const auto panes = ui::pane_sides(
        ImGui::GetCursorScreenPos(), room,
        {queue, std::clamp(room.x * .179f, 300 * sc(), 420 * sc()), ui::pane_list_least()},
        {props, std::clamp(room.x * .229f, 350 * sc(), 520 * sc()), ui::pane_form_least()}, ui::pane_form_least());
    return {panes.first, panes.rest, panes.second, room.y,
            bench_height(room.y)};
}

struct ColumnRow
{
    std::string title, detail, tip;
    RowState state = RowState::Waiting;
    bool selected = false, enabled = true;
    ui::ThumbResult image;
    ui::Icon icon = ui::Icon::Cube;
    float progress = 0;
};
struct ColumnGroup
{
    std::string name;
    std::vector<int> rows;
};
enum class ColumnPart // what mark is told about, right after it was drawn
{
    Add,
    Folder,
    More,
    List,
    Drop,
    Summary,
    Button
};
struct Column
{
    const char *id = "", *title = "", *drop = "", *empty = "";
    std::string count;
    char *filter = nullptr;
    int filter_size = 0;
    bool can_add = true;
    const char *add_tip = "Add files", *folder_tip = nullptr, *more_tip = nullptr; // no tip, no button
    std::vector<ColumnGroup> groups;
    std::string foot, foot_right;
    std::vector<std::string> foot_lines;
    std::string button; // optional action below the summary
    bool button_enabled = true;
    const char *button_tip = nullptr;
    int reveal = -1; // row to scroll into view
    std::function<ColumnRow(int)> row;
    std::function<void(int)> picked, menu, drawn; // drawn: the row's control is the last item
    std::function<void(ColumnPart)> mark;
};
struct ColumnResult
{
    bool add = false, folder = false, more = false, button = false, remove = false; // remove: Delete on the list
};
inline ColumnResult column(const Column &c, float w, float h)
{
    ColumnResult result;
    const auto mark = [&](ColumnPart part) {
        if (c.mark)
            c.mark(part);
    };
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {12 * sc(), 10 * sc()});
    ImGui::BeginChild(c.id, {w, h}, ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    steel(origin, {origin.x + w, origin.y + h});
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float right = p.x + ImGui::GetContentRegionAvail().x, line = 34 * sc();
    {
        float x = right;
        const auto tool = [&](const char *id, ui::Icon icon, const char *tip, bool enabled) {
            const ImVec2 a{x - line, p.y}, b{x, p.y + line};
            const bool hit = small_button(id, "", a, b, enabled);
            ui::draw_icon(dl(), icon, {(a.x + b.x) * .5f, (a.y + b.y) * .5f}, 18 * sc(), enabled ? plate::kWhite : kDim);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", tip);
            x = a.x - 6 * sc();
            return hit;
        };
        if (c.more_tip)
        {
            result.more = tool("more", ui::Icon::More, c.more_tip, true);
            mark(ColumnPart::More);
        }
        if (c.folder_tip)
        {
            result.folder = tool("add-folder", ui::Icon::Folder, c.folder_tip, c.can_add);
            mark(ColumnPart::Folder);
        }
        if (c.add_tip)
        {
            result.add = tool("add-files", ui::Icon::Plus, c.add_tip, c.can_add);
            mark(ColumnPart::Add);
        }
        const auto title = type(Face::Saira, 22), count = type(Face::Body, 17);
        text_within(title, p, line, x, plate::kWhite, c.title);
        text_within(count, {p.x + width(title, c.title) + 12 * sc(), p.y + sc()}, line, x, kText, c.count);
    }
    ImGui::SetCursorScreenPos({p.x, p.y + line + 6 * sc()});
    if (c.filter)
        ui::search_field("##filter", c.filter, c.filter_size, "Filter");
    ImGui::SetCursorScreenPos({p.x, (c.filter ? ImGui::GetItemRectMax().y : ImGui::GetCursorScreenPos().y) + 6 * sc()});

    const float bottom = origin.y + h - 12 * sc(), dropH = 48 * sc(), gap = 10 * sc();
    const float buttonH = c.button.empty() ? 0 : 40 * sc() + 6 * sc();
    const float footH = c.foot.empty() ? 0 : summary_height(c.foot_lines.size()) + gap;
    const float listH = std::max(60 * sc(), bottom - buttonH - footH - dropH - 12 * sc() - ImGui::GetCursorScreenPos().y);
    ImGui::BeginChild("list", {0, listH}, 0);
    const bool focused = ImGui::IsWindowFocused();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {ImGui::GetStyle().ItemSpacing.x, 4 * sc()});
    bool any = false;
    for (const auto &group : c.groups)
    {
        if (group.rows.empty())
            continue;
        any = true;
        if (!group.name.empty())
            heading(group.name, std::to_string(group.rows.size()), 17);
        ImGuiListClipper clip;
        const float pitch = queue_row_height() + 4 * sc();
        if (const auto at = std::find(group.rows.begin(), group.rows.end(), c.reveal); c.reveal >= 0 && at != group.rows.end())
            ImGui::SetScrollFromPosY(ImGui::GetCursorPosY() - ImGui::GetScrollY() + (float(at - group.rows.begin()) + .5f) * pitch);
        clip.Begin(int(group.rows.size()), pitch);
        while (clip.Step())
            for (int n = clip.DisplayStart; n < clip.DisplayEnd; ++n)
            {
                const int index = group.rows[n];
                const ColumnRow row = c.row(index);
                ImGui::PushID(index);
                ImGui::BeginDisabled(!row.enabled);
                const bool hit = ImGui::InvisibleButton(
                    "##row", {std::max(1.f, ImGui::GetContentRegionAvail().x), queue_row_height()}, ImGuiButtonFlags_EnableNav);
                const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
                queue_row(a, b, row.title, row.detail, row.state, row.selected, ImGui::IsItemHovered(), row.image, row.icon,
                          row.progress);
                if (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible)
                    dl()->AddRect(a, b, plate::kWhite, 0, 0, 2 * sc());
                ImGui::EndDisabled();
                if (c.drawn)
                    c.drawn(index);
                if (!row.tip.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("%s", row.tip.c_str());
                if (c.menu && ImGui::BeginPopupContextItem("row-menu"))
                {
                    c.menu(index);
                    ImGui::EndPopup();
                }
                if (hit && c.picked)
                    c.picked(index);
                ImGui::PopID();
            }
    }
    if (!any)
    {
        ImGui::Dummy({0, 4 * sc()});
        ImGui::TextWrapped("%s", c.filter && *c.filter ? "Nothing matches the filter." : c.empty);
    }
    ImGui::PopStyleVar();
    mark(ColumnPart::List);
    ImGui::EndChild();
    result.remove = focused && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Delete, false);

    const float dropY = bottom - buttonH - footH - dropH;
    result.add |= drop_area("drop", c.drop, {p.x, dropY}, {right, dropY + dropH}) && c.can_add;
    mark(ColumnPart::Drop);
    if (!c.foot.empty())
    {
        summary({p.x, bottom - buttonH - footH + gap}, {right, bottom - buttonH}, c.foot, c.foot_lines, c.foot_right);
        mark(ColumnPart::Summary);
    }
    if (!c.button.empty())
    {
        result.button = small_button("run", c.button, {p.x, bottom - 40 * sc()}, {right, bottom}, c.button_enabled);
        if (c.button_tip && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", c.button_tip);
        mark(ColumnPart::Button);
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    return result;
}

/* Sheet column with page tabs. Fill the open page, then call pages_end. */
inline void pages_begin(const char *id, int *page, const std::vector<std::string> &labels, float w, float h)
{
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, kSheet);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {16 * sc(), 10 * sc()});
    ImGui::BeginChild(id, {w, h}, ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    const float tall = 38 * sc();
    const auto body = type(Face::Body, 18);
    // Equal tabs, unless a long label needs more than its share.
    float need = 0, widest = 0;
    for (const auto &label : labels)
        need += width(body, label), widest = std::max(widest, width(body, label));
    const float room = w - 32 * sc(), equal = room / float(labels.size()), pad = (room - need) / float(labels.size());
    float x = o.x + 16 * sc();
    for (int i = 0; i < int(labels.size()); ++i)
    {
        const float wide = widest + 8 * sc() <= equal ? equal : width(body, labels[i]) + pad;
        const ImVec2 a{x, o.y + 8 * sc()}, b{x + wide, a.y + tall};
        x = b.x;
        ImGui::PushID(i);
        if (plate::area("page", a, b))
            *page = i;
        RSR_TUT_CONTROL_N("kit.proptab.", std::string(id) + "." + labels[i]);
        const bool chosen = *page == i, hover = ImGui::IsItemHovered();
        if (chosen || hover)
            fill(a, b, chosen ? kLine : kRaised, 4 * sc());
        fill({a.x, b.y - (chosen ? 3 : 1) * sc()}, b, chosen ? kTeal : kLine);
        if (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible)
            dl()->AddRect(a, b, kTealBright, 4 * sc());
        text_within(body, {a.x + std::max(0.f, (wide - width(body, labels[i])) * .5f), a.y}, tall, b.x,
                    chosen ? plate::kWhite : kDim, labels[i]);
        ImGui::PopID();
    }
    ImGui::SetCursorScreenPos({o.x + 16 * sc(), o.y + 8 * sc() + tall + 10 * sc()});
    ImGui::PushID(*page);
    ImGui::BeginChild("page-body", {0, 0}, 0);
}
inline void pages_end()
{
    ImGui::EndChild();
    ImGui::PopID();
    ImGui::EndChild();
    ImGui::PopStyleColor();
}
/* 1 row of equal buttons at the cursor; returns the one pressed or -1. */
struct RowButton
{
    std::string label;
    bool enabled = true;
    const char *tip = nullptr;
};
inline int button_row(const char *id, const std::vector<RowButton> &buttons, const std::function<void(int)> &mark = {})
{
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float gap = 6 * sc(), h = 38 * sc(), room = ImGui::GetContentRegionAvail().x;
    float widest = 0;
    for (const auto &button : buttons)
        widest = std::max(widest, small_button_width(button.label));
    const int across = std::clamp(int((room + gap) / (std::min(widest, room) + gap)), 1, int(buttons.size()));
    const float w = (room - gap * float(across - 1)) / float(across);
    int pressed = -1;
    ImGui::PushID(id);
    for (int i = 0; i < int(buttons.size()); ++i)
    {
        const ImVec2 a{p.x + float(i % across) * (w + gap), p.y + float(i / across) * (h + gap)};
        ImGui::PushID(i);
        if (small_button("button", buttons[i].label, a, {a.x + w, a.y + h}, buttons[i].enabled, kLine))
            pressed = i;
        if (buttons[i].tip && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", buttons[i].tip);
        if (mark)
            mark(i);
        ImGui::PopID();
    }
    ImGui::PopID();
    const int lines = (int(buttons.size()) + across - 1) / across;
    ImGui::SetCursorScreenPos({p.x, p.y + float(lines) * (h + gap) + 2 * sc()});
    ImGui::Dummy({0, 0});
    return pressed;
}

/* Bench below the picture: tabs left, small buttons right, then the page. */
struct Bench
{
    ImVec2 bar;
    float right = 0;
    bool button(const char *id, const std::string &label, bool enabled = true, const char *tip = nullptr)
    {
        const float w = small_button_width(label);
        const bool hit = small_button(id, label, {right - w, bar.y}, {right, bar.y + 36 * sc()}, enabled);
        if (tip && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", tip);
        right -= w + 6 * sc();
        return hit;
    }
    void note(const std::string &line, float tabs) const // drawn where it fits beside the tabs
    {
        const auto body = type(Face::Body, 16);
        const float x = right - width(body, line);
        if (x > bar.x + tabs)
            text(body, {x, bar.y}, 36 * sc(), kText, line);
    }
    void body() const { ImGui::SetCursorScreenPos({bar.x, bar.y + 46 * sc()}); }
};
inline Bench bench_begin(const char *id, int *page, const std::vector<std::string> &labels)
{
    const ImVec2 o = ImGui::GetCursorScreenPos(), size = ImGui::GetContentRegionAvail();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {16 * sc(), 12 * sc()});
    ImGui::BeginChild(id, {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    steel(o, {o.x + size.x, o.y + size.y});
    Bench bench{ImGui::GetCursorScreenPos()};
    bench.right = bench.bar.x + ImGui::GetContentRegionAvail().x;
    tabs("bench", page, labels, bench.bar);
    return bench;
}
/* Plan rows in a scrolling page; returns the row pressed or -1. */
inline int plan(const char *id, const std::vector<PlanRow> &rows)
{
    int pressed = -1;
    ImGui::BeginChild(id, {0, 0}, 0);
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x, step = plan_row_height() + 6 * sc();
    ImVec2 p = o;
    for (std::size_t i = 0; i < rows.size(); ++i, p.y += step)
    {
        if (!ImGui::IsRectVisible(p, {p.x + w, p.y + step}))
            continue;
        ImGui::PushID(int(i));
        if (plan_row("row", p, w, rows[i]))
            pressed = int(i);
        ImGui::PopID();
    }
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy({w, 1});
    ImGui::EndChild();
    return pressed;
}
/* Dark page for text, reports and tables; close with ink_end. */
inline void ink_begin(const char *id, ImVec2 size = {}, ImGuiWindowFlags flags = 0)
{
    ImGui::PushStyleColor(ImGuiCol_ChildBg, kInkPlate);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {16 * sc(), 10 * sc()});
    ImGui::BeginChild(id, size, ImGuiChildFlags_AlwaysUseWindowPadding, flags);
    ImGui::PopStyleVar();
}
inline void ink_end()
{
    ImGui::EndChild();
    ImGui::PopStyleColor();
}
/* Ground and gate without a picture, with 1 line in the middle. */
inline void empty_stage(ImVec2 a, ImVec2 b, const std::string &line, bool blocked = false)
{
    const Gate gate{a, b, a.x + (b.x - a.x) * report_view::number("stage", "split_position"),
                    report_view::number("stage", "split_width") * sc()};
    dl()->PushClipRect(a, b, true);
    gate_ground(gate);
    gate_edges(gate, blocked);
    dl()->PopClipRect();
    if (line.empty())
        return;
    const auto body = type(Face::Body, 19);
    const float w = std::min(width(body, line), b.x - a.x - 80 * sc()), x = (a.x + b.x - w) * .5f,
                y = (a.y + b.y - 48 * sc()) * .5f;
    fill({x - 20 * sc(), y}, {x + w + 20 * sc(), y + 48 * sc()}, kInkPlate, 4 * sc());
    text_within(body, {x, y}, 48 * sc(), x + w + 2, kText, line);
}
} // namespace stage
