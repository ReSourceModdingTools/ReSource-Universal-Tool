// Overlay children own mouse hits, leaving the render target at full size.
void draw_studio_tools(State &s, ID3D11Device *device)
{
    if (layout_rt.hide_all || s.viewport_size.x < 1 || s.viewport_size.y < 1)
        return;
    auto &rt = layout_rt;
    const auto &m = ui::met();
    const auto origin = s.viewport_origin;
    const float width = s.viewport_size.x;
    const float top = studio_header_height(width);
    rt.overlay_top = top;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {m.scale, 2 * m.scale});
    ImGui::SetCursorScreenPos(origin);
    const auto flags = ImGuiWindowFlags_NoScrollbar;
    if (ImGui::BeginChild("studio-header", {width, top}, 0, ImGuiWindowFlags_HorizontalScrollbar))
    {
        RSR_TUT_TARGET_WINDOW("rebuild.editor.header");
        auto *d = ImGui::GetWindowDrawList();
        auto bg = ui::with_alpha(ui::tok().bg, .88f);
        d->AddRectFilledMultiColor(origin, {origin.x + width, origin.y + top}, bg, bg, 0, 0);
        ImGui::SetCursorPos({m.space_s, m.space_xs});
        draw_viewport_header(s, device);
    }
    ImGui::EndChild();
    const bool terrain = terrain_key_context(s);
    // Tool rail: large square buttons (glyph 2/3 of the side, see studio_button), small gaps inside a group and a
    // wider gap between groups. When the viewport is too short for all of them the column scrolls, with an arrow at
    // each end; buttons never shrink.
    const float side = studio_px(48), step = studio_px(2), group = studio_px(8);
    const float room = s.viewport_size.y - top - m.space_s;
    std::vector<std::pair<const ToolDef *, float>> placed;
    float y = 0;
    bool first = true;
    for (const auto &t : tool_registry())
    {
        const bool shown =
            t.strip == ToolDef::Both || (terrain ? t.strip == ToolDef::Terrain : t.strip == ToolDef::World);
        if (!shown || t.icon == SI::None)
            continue;
        // y is the top of the next free slot: a placed button takes its side, then the gap to the next one.
        const float gap = first ? 0.f : t.group_start ? group : step;
        y += gap;
        first = false;
        placed.push_back({&t, y});
        y += side;
    }
    rt.overlay_left = placed.empty() ? 0.f : m.space_s + side;
    const bool scrolls = y > room;
    const float arrow = scrolls ? studio_px(20) : 0.f, shown_h = std::min(y, room - 2 * arrow);
    if (!placed.empty() && shown_h >= side)
    {
        static float at = 0, most = 0, wanted = -1; // scroll position and range last frame; where an arrow sends it
        static float last_h = 0;
        static std::string last_active;
        const ImVec2 rail{origin.x + m.space_s, origin.y + top};
        if (scrolls)
            for (const bool down : {false, true})
            {
                const ImVec2 p{rail.x, down ? rail.y + arrow + shown_h : rail.y};
                const bool more = down ? at < most : at > 0;
                ImGui::SetCursorScreenPos(p);
                ImGui::BeginDisabled(!more);
                if (ImGui::InvisibleButton(down ? "##rail-down" : "##rail-up", {side, arrow}))
                    wanted = std::clamp(at + (down ? shown_h : -shown_h), 0.f, most);
                const bool over = ImGui::IsItemHovered();
                ImGui::EndDisabled();
                auto *d = ImGui::GetWindowDrawList();
                d->AddRectFilled(p, {p.x + side, p.y + arrow}, ui::with_alpha(over ? ui::tok().hover : ui::tok().bg, .88f),
                                 studio_px(4));
                ui::draw_icon(d, down ? ui::Icon::ChevronDown : ui::Icon::ChevronUp,
                              {p.x + side / 2, p.y + arrow / 2}, studio_px(14),
                              more ? ui::tok().text : ui::with_alpha(ui::tok().dim, .4f));
            }
        ImGui::SetCursorScreenPos({rail.x, rail.y + arrow});
        if (ImGui::BeginChild("studio-ribbon", {side, shown_h}, 0, flags))
        {
            RSR_TUT_TARGET_WINDOW("rebuild.editor.rail");
            // Buttons, tooltips and handlers come from the tool registry (map_editor_tools.inl).
            std::string active;
            for (const auto &[t, tool_y] : placed)
            {
                ImGui::SetCursorPos({0, tool_y});
                if (t->active && t->active(s))
                {
                    active = t->action;
                    // A tool started elsewhere (key, menu, panel) comes into view once, and again when the rail resizes.
                    if ((active != last_active || last_h != shown_h) && (tool_y < at || tool_y + side > at + shown_h))
                        wanted = std::max(0.f, tool_y - (shown_h - side) / 2);
                }
                const auto tip = tool_tooltip(*t);
                ImGui::PushID(t->action.c_str());
                std::array<ImU32, 3> axes{};
                const auto glyph = tool_role_glyph(t->role, axes);
                if (studio_button("tool", "", t->icon, SS::Tool, t->active && t->active(s), side, tip.c_str(), side,
                                  !t->active, &glyph))
                    invoke_tool(s, *t);
                RSR_TUT_CONTROL_N("rebuild.editor.tool.", t->action);
                ImGui::PopID();
            }
            last_active = std::move(active);
            last_h = shown_h;
            if (wanted >= 0)
                ImGui::SetScrollY(std::exchange(wanted, -1.f));
            at = ImGui::GetScrollY();
            most = ImGui::GetScrollMaxY();
        }
        ImGui::EndChild();
    }
    ImGui::PopStyleVar();
}
