
void next_tool(float width)
{
    float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <= right)
        ImGui::SameLine();
}
void tool_group(const char *label)
{
    next_tool(ImGui::CalcTextSize(label).x + 20);
    ImGui::TextColored({.63f, .69f, .74f, 1}, "%s", label);
}
bool tool_button(const char *label)
{
    next_tool(ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2);
    return ImGui::Button(label);
}
enum class ToolIcon
{
    New,
    Open,
    Save,
    Undo,
    Redo,
    Box,
    Entity,
    Paint,
    Focus,
    Grid,
    Wire,
    Terrain,
    Sculpt,
    Settings,
    Build,
    Select
};
bool icon_tool(const char *id, const char *tooltip, ToolIcon icon, bool active = false)
{
    next_tool(26);
    ImGui::PushID(id);
    auto p = ImGui::GetCursorScreenPos();
    ImGui::PushStyleColor(ImGuiCol_Button, active ? ImVec4{.17f, .31f, .37f, 1} : ImVec4{0, 0, 0, 0});
    bool pressed = ImGui::Button("##tool", {26, 24});
    ImGui::PopStyleColor();
    auto *d = ImGui::GetWindowDrawList();
    ImU32 c = ImGui::GetColorU32(active ? ImVec4{.35f, .83f, .96f, 1} : ImVec4{.78f, .84f, .88f, 1});
    auto pt = [&](float x, float y) {
        return ImVec2{p.x + x, p.y + y};
    };
    auto l = [&](float x, float y, float a, float b) {
        d->AddLine(pt(x, y), pt(a, b), c, 1.5f);
    };
    switch (icon)
    {
    case ToolIcon::New:
        d->AddRect(pt(8, 5), pt(19, 20), c);
        l(15, 5, 19, 9);
        l(15, 5, 15, 9);
        l(15, 9, 19, 9);
        break;
    case ToolIcon::Open:
        d->AddRectFilled(pt(5, 8), pt(21, 19), IM_COL32(232, 194, 81, 255), 1);
        d->AddRectFilled(pt(6, 5), pt(13, 10), IM_COL32(232, 194, 81, 255), 1);
        l(5, 11, 22, 11);
        break;
    case ToolIcon::Save:
        d->AddRect(pt(6, 5), pt(20, 19), c);
        d->AddRectFilled(pt(9, 5), pt(17, 11), c);
        d->AddRect(pt(9, 14), pt(17, 19), c);
        break;
    case ToolIcon::Undo:
    case ToolIcon::Redo: {
        bool redo = icon == ToolIcon::Redo;
        float x = redo ? 19.f : 7.f;
        d->PathArcTo(pt(13, 13), 6, redo ? 3.5f : 2.9f, redo ? 6.7f : 6.1f, 12);
        d->PathStroke(IM_COL32(82, 163, 246, 255), 0, 1.8f);
        l(x, 6, x, 12);
        l(x, 12, x + (redo ? -5 : 5), 10);
        break;
    }
    case ToolIcon::Box:
        d->AddRect(pt(6, 8), pt(17, 19), IM_COL32(91, 191, 126, 255));
        l(6, 8, 11, 4);
        l(17, 8, 22, 4);
        l(11, 4, 22, 4);
        l(22, 4, 22, 15);
        l(17, 19, 22, 15);
        break;
    case ToolIcon::Entity:
        d->AddCircleFilled(pt(13, 7), 3, IM_COL32(227, 133, 203, 255));
        l(13, 10, 13, 20);
        l(7, 14, 19, 14);
        break;
    case ToolIcon::Paint:
        d->AddRectFilled(pt(7, 5), pt(20, 10), c, 1);
        l(20, 8, 22, 8);
        l(22, 8, 22, 13);
        l(22, 13, 14, 13);
        l(14, 13, 14, 20);
        break;
    case ToolIcon::Focus:
        d->AddRect(pt(6, 5), pt(20, 19), c);
        l(13, 8, 13, 16);
        l(9, 12, 17, 12);
        break;
    case ToolIcon::Grid:
        for (int i = 6; i <= 20; i += 7)
        {
            l(float(i), 5, float(i), 19);
            l(6, float(i - 1), 20, float(i - 1));
        }
        break;
    case ToolIcon::Wire:
        l(7, 6, 20, 6);
        l(20, 6, 20, 19);
        l(20, 19, 7, 19);
        l(7, 19, 7, 6);
        l(7, 6, 20, 19);
        break;
    case ToolIcon::Terrain:
        l(4, 18, 9, 11);
        l(9, 11, 13, 14);
        l(13, 14, 19, 6);
        l(19, 6, 23, 18);
        l(4, 18, 23, 18);
        break;
    case ToolIcon::Sculpt:
        d->AddCircle(pt(13, 12), 7, c, 16, 1.5f);
        l(13, 7, 13, 17);
        l(8, 12, 18, 12);
        break;
    case ToolIcon::Settings:
        d->AddCircle(pt(13, 12), 6, c, 12, 1.5f);
        d->AddCircle(pt(13, 12), 2, c);
        for (int i = 0; i < 8; ++i)
        {
            float a = i * .785398f;
            l(13 + std::cos(a) * 7, 12 + std::sin(a) * 7, 13 + std::cos(a) * 9, 12 + std::sin(a) * 9);
        }
        break;
    case ToolIcon::Build:
        d->AddTriangleFilled(pt(8, 5), pt(21, 12), pt(8, 19), IM_COL32(93, 220, 91, 255));
        break;
    case ToolIcon::Select:
        l(8, 4, 8, 19);
        l(8, 4, 19, 14);
        l(19, 14, 13, 14);
        l(13, 14, 10, 20);
        break;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", tooltip);
    ImGui::PopID();
    return pressed;
}
void move_controls(State &s)
{
    tool_group("Move / snap");
    ImGui::BeginDisabled(s.drag_axis >= 0);
    next_tool(125);
    ImGui::SetNextItemWidth(125);
    const char *planes[] = {"XY ground", "XZ plane", "YZ plane", "View plane", "Surface", "Auto"};
    if (ImGui::BeginCombo("##move-plane", planes[s.move_plane]))
    {
        for (int i = 0; i < int(std::size(planes)); ++i)
            if (ImGui::Selectable(planes[i], s.move_plane == i))
                s.move_plane = i;
        ImGui::EndCombo();
    }
    next_tool(65);
    ImGui::Checkbox("Grid##move", &s.move_grid);
    next_tool(94);
    ImGui::Checkbox("Objects##move", &s.move_objects);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(
            "Snap selected bounds to nearby object edges and centers. Hold Alt while dragging to bypass snapping.");
    next_tool(150);
    ImGui::Checkbox("Collide##move", &s.move_solid);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Moved and placed objects stop at contact with brushes, volumes, props, entities and "
                          "terrain. Editor only, compiling is unchanged. Turn off to allow overlap.");
}
void tutorial_create_frame(State &s); // map_editor_tutorial_create.inl
void toolbar(State &s)
{
    if (rsr::ui::tutorial::g_live)
        tutorial_create_frame(s);
    const bool docked = (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_DockingEnable) != 0;
    if (docked)
        draw_layout_bar(s);
    else
    {
        ImGui::TextUnformatted("File");
        if (icon_tool("new", shortcut_hint("New map", "file.new").c_str(), ToolIcon::New))
            request(s, 1);
        if (icon_tool("open", shortcut_hint("Open map", "file.open").c_str(), ToolIcon::Open))
            request(s, 2);
        if (icon_tool("save", shortcut_hint("Save map", "file.save").c_str(), ToolIcon::Save))
            save(s, false);
        const float recent_width = docked ? ImGui::GetFrameHeight() : 150.f;
        next_tool(recent_width);
        ImGui::SetNextItemWidth(recent_width);
        if (ImGui::BeginCombo("##recent-projects", "Recent projects", docked ? ImGuiComboFlags_NoPreview : 0))
        {
            if (auto recent = draw_map_recent_projects())
            {
                s.pending_open_path = *recent;
                request(s, 2);
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Recent projects");
        start_map_dropdown(s);
        if (!docked)
            tool_group("History");
        ImGui::BeginDisabled(!s.editor.can_undo());
        if (icon_tool("undo", shortcut_hint("Undo", "edit.undo").c_str(), ToolIcon::Undo))
        {
            finish_material_stroke(s);
            s.editor.undo();
            changed(s);
        }
        ImGui::EndDisabled();
        ImGui::BeginDisabled(!s.editor.can_redo());
        if (icon_tool("redo", shortcut_hint("Redo", "edit.redo").c_str(), ToolIcon::Redo))
        {
            finish_material_stroke(s);
            s.editor.redo();
            changed(s);
        }
        ImGui::EndDisabled();

        tool_group("Create");
        if (icon_tool("brush", "Create box brush", ToolIcon::Box))
            add_brush(s);
        if (icon_tool("player", "Create player start", ToolIcon::Entity))
        {
            s.editor.add_point_entity(std::string(rb_class_of_kind_s3("player_start")), {0, 0, 64});
            changed(s);
        }
        tool_group("Edit");
        if (icon_tool("select", "Select and drag objects", ToolIcon::Select,
                      !s.face_mode && !s.paint_mode && !s.sculpt_mode && s.authoring == AuthoringMode::None &&
                          s.gizmo_mode == MapGizmoMode::Select))
        {
            activate_authoring(s, AuthoringMode::None);
            s.move_tool = true;
            s.gizmo_mode = MapGizmoMode::Select;
        }
        if (icon_tool("paint", "Paint brush faces", ToolIcon::Paint, s.paint_mode))
            paint_mode(s, !s.paint_mode);
        if (icon_tool("focus", "Frame selected geometry (F)", ToolIcon::Focus))
            focus(s);
        next_tool(62);
        if (ImGui::Selectable("Faces", s.face_mode, 0, {54, ImGui::GetFrameHeight()}))
        {
            activate_authoring(s, AuthoringMode::None);
            s.face_mode = true;
            s.trigger_preview = false;
            focus_prop_tab(s, PropTab::Surface);
            s.status = "Face editing: click one brush face; use the Surface pane to push/pull or edit UVs.";
        }
        move_controls(s);
        tool_group("View");
        if (icon_tool("grid", "Toggle grid", ToolIcon::Grid, s.show_grid))
        {
            s.show_grid = !s.show_grid;
            refresh_background_grid(s);
        }
        if (icon_tool("wire", "Toggle wireframe", ToolIcon::Wire, s.wire))
        {
            s.wire = !s.wire;
            changed(s);
        }
        if (icon_tool("terrain", "Show terrain toolbar", ToolIcon::Terrain, s.show_terrain_tools))
            s.show_terrain_tools = !s.show_terrain_tools;
        tool_group("Build");
        if (icon_tool("build", "Open BSP build settings", ToolIcon::Build))
            focus_prop_tab(s, PropTab::Build);
        tool_group("Authoring");
        next_tool(158);
        ImGui::SetNextItemWidth(158);
        if (ImGui::BeginCombo("##toolbar-authoring", authoring_name(s.authoring)))
        {
            for (int index = 0; index < 6; ++index)
            {
                auto mode = static_cast<AuthoringMode>(index);
                if (ImGui::Selectable(authoring_name(mode), s.authoring == mode))
                    activate_authoring(s, mode);
            }
            ImGui::EndCombo();
        }
    }
    if (docked ? layout_rt.terrain_toolbar && !layout_rt.hide_all : s.show_terrain_tools)
    {
        ImGui::Separator();
        ImGui::TextUnformatted("Terrain");
        auto terrain_button = [&](const char *label, auto action) {
            next_tool(ImGui::CalcTextSize(label).x + 20);
            if (ImGui::Button(label))
                action();
        };
        terrain_button("Paint", [&] { activate_authoring(s, AuthoringMode::TerrainPaint); });
        for (const auto &[action, label, mode, tip] : terrain_brushes)
            terrain_button(label, [&, mode = mode] {
                activate_authoring(s, AuthoringMode::None);
                s.terrain_brush_mode = mode;
                s.sculpt_mode = true;
                focus_prop_tab(s, PropTab::Terrain);
                s.status = "Drag on terrain to brush. Release to finish one undoable stroke.";
            });
        terrain_button("Add tile", [&] { add_terrain(s); });
    }
    reference_map_offer(s);
    if (s.show_unsaved_popup)
    {
        ImGui::OpenPopup("Unsaved map");
        s.show_unsaved_popup = false;
    }
    if (ImGui::BeginPopupModal("Unsaved map", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextUnformatted("Save your changes before continuing?");
        if (ImGui::Button("Save and continue"))
        {
            if (save(s, false))
            {
                ImGui::CloseCurrentPopup();
                s.after_save_action = s.pending; // poll_save runs it once the background save has succeeded
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Discard"))
        {
            ImGui::CloseCurrentPopup();
            perform(s, s.pending);
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel"))
        {
            s.pending_open_path.clear();
            s.pending_recovery.reset();
            s.pending_start.reset();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (s.show_bridge_popup)
    {
        ImGui::OpenPopup("Blender bridge");
        s.show_bridge_popup = false;
    }
    ImGui::SetNextWindowSize({460, 0}, ImGuiCond_Appearing);
    if (ImGui::BeginPopup("Blender bridge"))
    {
        ImGui::SetNextItemOpen(true, ImGuiCond_Always);
        draw_map_blender_bridge();
        ImGui::EndPopup();
    }
    if (s.show_help)
    {
        ImGui::OpenPopup("Map editor controls");
        s.show_help = false;
    }
    if (ImGui::BeginPopup("Map editor controls"))
    {
        ImGui::TextUnformatted("Navigation");
        ImGui::TextUnformatted("RMB + WASD  fly");
        ImGui::TextUnformatted("Q / E  up, down");
        ImGui::TextUnformatted("Shift  faster");
        ImGui::TextUnformatted("F  focus");
        ImGui::TextUnformatted("Ctrl-click  add to selection");
        ImGui::Separator();
        ImGui::TextUnformatted("Editing");
        ImGui::TextUnformatted("Ctrl+Z / Ctrl+Y  undo, redo");
        ImGui::TextUnformatted("Delete  remove");
        ImGui::TextUnformatted("Esc  back to select");
        ImGui::EndPopup();
    }
}    // map_editor_right.inl
void draw_viewport_header(State &s, ID3D11Device *device)
{
    const auto &m = ui::met();
    const bool terrain = s.sculpt_mode || s.authoring == AuthoringMode::TerrainPaint ||
                         (s.authoring == AuthoringMode::None && !s.material_paint_mode &&
                          map_layout::active_workspace() == map_layout::Workspace::Terrain);
    const bool face = s.face_mode || s.paint_mode;
    const char *mode = s.material_paint_mode                    ? "Material blending"
                       : s.edit_ops.mode == ElementMode::Vertex ? "Vertex Mode"
                       : s.edit_ops.mode == ElementMode::Edge   ? "Edge Mode"
                       : terrain                                ? "Terrain Mode"
                       : face                                   ? "Face Mode"
                       : s.authoring == AuthoringMode::None     ? "Object Mode"
                                                                : authoring_name(s.authoring);
    const bool editing_tool = !terrain && (s.material_paint_mode || s.authoring != AuthoringMode::None);
    ImGui::PushID("context");
    // Header controls show their tooltip (what it does, the other state) plus the live key binding of the action.
    auto pill = [&](const char *text, SI glyph = SI::None, bool on = false, std::string_view hint = {},
                    const char *action = nullptr) {
        const float w = studio_width(text, glyph);
        ImGui::SameLine(0, studio_px(2));
        ImGui::PushID(int(glyph));
        const bool pressed = studio_button(*text ? text : "##icon", text, glyph, SS::Tool, on, w);
        ImGui::PopID();
        studio_item_tip(hint, action);
        return pressed;
    };
    auto field = [&](float width, const char *id, float &value, float lo, float hi, const char *fmt) {
        ImGui::SameLine(0, studio_px(2));
        ImGui::SetNextItemWidth(studio_px(width));
        return ImGui::DragFloat(id, &value, 1, lo, hi, fmt, ImGuiSliderFlags_AlwaysClamp);
    };
    // Workspace tabs sit directly above the tool strip they drive: Terrain swaps the strip to the terrain
    // tool set (and number keys to brushes); every tab also restores its own panel layout preset
    // and opens its subject panel (switch_workspace in map_editor_panels_state.inl).
    for (int i = 0; i < map_layout::workspace_count; ++i)
    {
        const auto ws = map_layout::Workspace(i);
        const char *label = map_layout::workspace_name(ws);
        if (i)
            ImGui::SameLine(0, studio_px(1));
        if (studio_button(label, label, SI::None, SS::Segment, ws == map_layout::active_workspace(),
                          studio_width(label)))
            switch_workspace(s, ws);
        studio_item_tip("Workspace. Switches the tool strip and the panel layout.");
        RSR_TUT_CONTROL_N("rebuild.editor.workspace.", label);
    }
    ImGui::SameLine(0, studio_px(8));
    if (studio_button("mode", mode, SI::Geometry, SS::Tool))
        ImGui::OpenPopup("modes");
    studio_item_tip("Editing mode. Click to switch between object, vertex, edge, face, terrain and placement modes.");
    if (ImGui::BeginPopup("modes"))
    {
        if (studio_button("object", "Object Mode"))
        {
            set_element_mode(s, ElementMode::Object);
            ImGui::CloseCurrentPopup();
        }
        if (studio_button("vertex", "Vertex Mode"))
        {
            // Vertices of the selected brushes: click or box select, then move with the modal or the gizmo.
            set_element_mode(s, ElementMode::Vertex);
            ImGui::CloseCurrentPopup();
        }
        if (studio_button("edge", "Edge Mode"))
        {
            set_element_mode(s, ElementMode::Edge);
            ImGui::CloseCurrentPopup();
        }
        if (studio_button("face", "Face Mode"))
        {
            activate_authoring(s, AuthoringMode::None);
            s.face_mode = true;
            s.trigger_preview = false;
            layout_rt.prop_tab = PropTab::Material;
            focus_panel(s, MapPanel::Properties);
            ImGui::CloseCurrentPopup();
        }
        if (studio_button("terrain", "Terrain Mode"))
        {
            activate_authoring(s, AuthoringMode::None);
            s.sculpt_mode = true;
            focus_prop_tab(s, PropTab::Terrain);
            ImGui::CloseCurrentPopup();
        }
        for (int i = 1; i <= int(AuthoringMode::Water); ++i)
        {
            const auto option = AuthoringMode(i);
            if (studio_button(authoring_name(option), authoring_name(option)))
            {
                activate_authoring(s, option);
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndPopup();
    }
    const float width = ImGui::GetWindowWidth() - m.space_s;
    const float gap = studio_px(2);
    const float right = 9 * studio_width("") + studio_width("Overlays") + 9 * gap;
    const float spin = studio_px(20); // grid step arrows beside the grid field
    const float center =
        studio_width("World", SI::World) + 2 * studio_width("") + studio_px(92) + spin + 4 * gap;
    auto space = [&](float target) {
        float x = ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + ImGui::GetScrollX();
        if (target > x + gap)
        {
            ImGui::SameLine(0, 0);
            ImGui::Dummy({target - x - gap, 1});
        }
    };
    space(std::min((width - center) * .5f, width - right - center - 2 * gap));
    if (pill("World", SI::World, false, "Frame the whole map in the viewport", "view.frame_all"))
        frame_all(s);
    if (pill("", SI::Light, false, "Frame the selection in the viewport", "view.focus"))
        focus(s);
    {
        std::string tip = s.move_grid ? "Grid snapping is on. Click to move freely."
                                      : "Grid snapping is off. Click to snap moves to the grid.";
        if (const auto bypass = shortcut_label("move.bypass_snap"); !bypass.empty())
            tip += "\nHold " + bypass + " while dragging to bypass snapping.";
        if (pill("", SI::Snap, s.move_grid, tip))
            s.move_grid = !s.move_grid;
        RSR_TUT_CONTROL("rebuild.editor.header.snap");
    }
    if (field(92, "##grid", s.grid, 1, 128, "Grid %.0f"))
        refresh_background_grid(s);
    if (ImGui::IsItemHovered())
    {
        // The wheel over the box takes the same steps as the arrows beside it; the header must not scroll with it.
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
        grid_wheel(s, ImGui::GetTime(), ImGui::GetIO().MouseWheel);
    }
    if (RSR_TUT_FLOAT("rebuild.editor.header.grid", &s.grid))
        refresh_background_grid(s);
    const ImVec2 grid_field_min = ImGui::GetItemRectMin(), grid_field_max = ImGui::GetItemRectMax();
    if (ImGui::IsItemHovered() || ImGui::IsItemActive())
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort) && !ImGui::IsItemActive())
    {
        std::string text = "Grid size in units, used for snapping and the ground grid.\n"
                           "Scroll over it or drag left or right to change it, or double click to type a value.";
        const auto up = rsr::keys::label("rebuild.grid.increase");
        const auto down = rsr::keys::label("rebuild.grid.decrease");
        if (!up.empty())
            text += "\n" + up + " in the viewport doubles it.";
        if (!down.empty())
            text += "\n" + down + " in the viewport halves it.";
        ImGui::SetTooltip("%s", text.c_str());
    }
    {
        // Step arrows: the same doubling and halving as rebuild.grid.increase/decrease, stacked beside the field.
        ImGui::SameLine(0, gap);
        const float half = (grid_field_max.y - grid_field_min.y) / 2;
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos({at.x, grid_field_min.y});
        ImGui::BeginGroup();
        if (studio_button("##grid-up", "", SI::Up, SS::Field, false, spin, nullptr, half))
            step_grid(s, 1);
        studio_item_tip("Double the grid size", "grid.increase");
        ImGui::SetCursorScreenPos({at.x, grid_field_min.y + half});
        if (studio_button("##grid-down", "", SI::Down, SS::Field, false, spin, nullptr, half))
            step_grid(s, -1);
        studio_item_tip("Halve the grid size", "grid.decrease");
        ImGui::EndGroup();
    }
    space(width - right);
    if (pill("", SI::Grid, s.show_grid,
             s.show_grid ? "Ground grid is shown. Click to hide it." : "Ground grid is hidden. Click to show it.",
             "view.grid"))
    {
        s.show_grid = !s.show_grid;
        refresh_background_grid(s);
    }
    RSR_TUT_CONTROL("rebuild.editor.header.ground_grid");
    if (pill("", SI::Objects, !s.effects.hide_props,
             s.effects.hide_props ? "Props are hidden. Click to show them." : "Props are shown. Click to hide them."))
        s.effects.hide_props = !s.effects.hide_props;
    if (pill("", SI::Overlay, s.effects.surface_grid,
             s.effects.surface_grid ? "Surface grid is drawn on geometry. Click to hide it."
                                    : "Draw the grid on geometry surfaces"))
        s.effects.surface_grid = !s.effects.surface_grid;
    if (pill("", SI::Axis, false, "Open the top, front and side views"))
        focus_panel(s, MapPanel::Orthographic);
    if (pill("", SI::Xray, s.show_import_sky_planes,
             s.show_import_sky_planes ? "X-ray is on: imported sky planes are shown. Click to hide them."
                                      : "X-ray: show imported sky planes"))
    {
        s.show_import_sky_planes = !s.show_import_sky_planes;
        changed(s);
    }
    const char *modes[] = {"Wireframe shading", "Solid shading, lighting only", "Textured shading",
                           "Lit with the game's native shaders"};
    const char *mode_keys[] = {"view.wireframe", nullptr, nullptr, nullptr};
    const int shading = s.wire ? 0 : s.effects.lighting_only ? 1 : s.effects.native_shaders ? 3 : 2;
    const char *mode_names[] = {"wireframe", "solid", "textured", "native"};
    for (int i = 0; i < 4; ++i)
    {
        if (pill("", SI(int(SI::Wire) + i), shading == i, modes[i], mode_keys[i]))
        {
            s.wire = i == 0;
            s.effects.lighting_only = i == 1;
            s.effects.native_shaders = i == 3;
            s.effects.albedo_only = false;
            changed(s);
        }
        RSR_TUT_CONTROL_N("rebuild.editor.header.shading.", mode_names[i]);
    }
    // Overlays (grid, guides, labels, gizmos, element wireframes, note markers) stay reachable here while they are hidden.
    if (pill("Overlays", SI::None, !s.edit_ops.overlays_hidden,
             s.edit_ops.overlays_hidden ? "Overlays are hidden. Click to show the grid, guides, labels, gizmos and notes."
                                        : "Hide the grid, guides, labels, gizmos and notes. Geometry stays.",
             "view.overlays"))
        toggle_overlays(s);
    RSR_TUT_CONTROL("rebuild.editor.header.overlays");
    const char *choices[] = {"Smooth", "Linear", "Sharp", "Soft", "Constant"};
    // Terrain paint blends with the material brush settings; every other terrain tool uses the sculpt settings.
    const bool paint_tool = s.authoring == AuthoringMode::TerrainPaint;
    TerrainFalloff &active_falloff = paint_tool ? s.material_brush.falloff : s.terrain_falloff;
    const std::string falloff = "Falloff " + std::string(choices[int(active_falloff)]);
    const bool square = s.terrain_brush_shape == TerrainBrushShape::Square;
    const char *shape_label = square ? "Square" : "Round";
    const char *planes[] = {"XY", "XZ", "YZ", "View", "Surface", "Auto"};
    const std::string plane = "Plane " + std::string(planes[s.move_plane]);
    const float axis = ImGui::CalcTextSize("Axis").x;
    float row = studio_width("Options", SI::Down);
    if (terrain)
        row += studio_px(244) + studio_width(falloff.c_str(), SI::Down) + studio_width(shape_label) +
               studio_width("Symmetry", SI::Axis) + 5 * gap;
    else if (face)
        row +=
            studio_width("Material") + studio_px(248) + studio_width("Fit") + studio_width("Align to view") + 5 * gap;
    else
        row += axis + studio_width("X") + studio_width("Y") + studio_width("Z") +
               studio_width(plane.c_str(), SI::Down) + studio_width("Snap to objects", SI::Snap) +
               studio_width("Collide", SI::Box) + 7 * gap;
    auto material_field = [&] {
        if (pill("Material", SI::None, false, "Open the material browser in Properties"))
        {
            layout_rt.prop_tab = PropTab::Material;
            focus_panel(s, MapPanel::Properties);
        }
        ImGui::SameLine(0, gap);
        const float side = m.control_h - m.space_s;
        const auto pos = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("material-picker", {side, m.control_h}))
            focus_prop_tab(s, PropTab::Material);
        studio_material_preview(device, s.material, {pos.x, pos.y + m.space_s / 2}, side);
        studio_item_tip("Material for new brushes and painting. Click to choose one.");
        ImGui::SameLine(0, gap);
        ImGui::SetNextItemWidth(studio_px(148) - side - gap);
        ImGui::InputText("##surface", &s.material);
        studio_item_tip(s.material.empty() ? std::string("Material path") : "Material path\n" + s.material);
    };
    const float contextY = m.space_xs + m.control_h + gap;
    const bool show_material = !terrain && !face && layout_rt.prop_tab == PropTab::Material;
    float row_start = std::max(0.f, width - row - gap);
    if (show_material)
    {
        ImGui::SetCursorPos({m.space_s, contextY});
        ImGui::Dummy({0, 1});
        material_field();
        row_start =
            std::max(row_start, ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + ImGui::GetScrollX() + m.space_s);
    }
    ImGui::SetCursorPos({row_start, contextY});
    ImGui::Dummy({0, 1});
    if (terrain)
    {
        if (paint_tool)
        {
            // Same bounds as the Terrain paint panel; frozen while a live stroke runs.
            ImGui::BeginDisabled(s.live_paint_transaction);
            float paint_radius = float(s.terrain_paint.radius);
            if (field(112, "##radius", paint_radius, 1, float(s.terrain_paint.cell_size * 32), "Radius %.0f"))
                s.terrain_paint.radius = paint_radius;
            ImGui::EndDisabled();
        }
        else
            field(112, "##radius", s.sculpt_radius, 4, 8192, "Radius %.0f");
        {
            std::string tip = "Brush radius in units. Drag or double click to type.";
            const auto larger = shortcut_label("terrain.larger"), smaller = shortcut_label("terrain.smaller");
            if (!larger.empty() && !smaller.empty())
                tip += "\n" + smaller + " and " + larger + " in the viewport resize the brush.";
            studio_item_tip(tip);
        }
        if (paint_tool)
        {
            float blend = float(s.material_brush.strength);
            if (field(132, "##strength", blend, 0, 1e4f, "Blend %.1f"))
                s.material_brush.strength = blend;
            studio_item_tip("How fast the material covers existing terrain. Drag or double click to type.");
        }
        else
        {
            field(132, "##strength", s.sculpt_strength, 1, 8192, "Strength %.2f");
            studio_item_tip("Brush strength. Drag or double click to type.");
        }
        if (pill(falloff.c_str(), SI::Down, false, "Brush falloff from the centre to the edge"))
            ImGui::OpenPopup("falloff");
        if (ImGui::BeginPopup("falloff"))
        {
            for (int i = 0; i < 5; ++i)
                if (studio_button(choices[i], choices[i]))
                {
                    active_falloff = TerrainFalloff(i);
                    ImGui::CloseCurrentPopup();
                }
            ImGui::EndPopup();
        }
        // One click switches the footprint of every terrain brush (sculpt, Paint layer, Terrain paint).
        if (pill(shape_label, SI::None, false,
                 square ? "Square brush. Click for a round brush." : "Round brush. Click for a square brush."))
            s.terrain_brush_shape = square ? TerrainBrushShape::Circle : TerrainBrushShape::Square;
        if (pill("Symmetry", layout_rt.symmetry ? SI::Axis : SI::Xray, layout_rt.symmetry, "Mirror across world X"))
            layout_rt.symmetry = !layout_rt.symmetry;
    }
    else if (face)
    {
        material_field();
        if (pill("Fit", SI::None, false, "Reset the face texture fit and open its settings"))
        {
            s.face_uv = {};
            layout_rt.prop_tab = PropTab::Material;
            focus_panel(s, MapPanel::Properties);
        }
        if (pill("Align to view", SI::None, false, "Rotate the face texture to match the camera heading"))
            s.face_uv.rotation = s.camera.yaw * 57.2957795;
        float scale = float(s.face_uv.scale_u);
        if (field(100, "##scale", scale, .01f, 128, "Scale %.3f"))
            s.face_uv.scale_u = s.face_uv.scale_v = scale;
        studio_item_tip("Face texture scale. Drag or double click to type.");
    }
    else
    {
        ImGui::BeginDisabled(s.drag_axis >= 0);
        ImGui::SameLine(0, gap);
        auto at = ImGui::GetCursorScreenPos();
        ImGui::Dummy({axis, m.control_h});
        studio_text(at, axis, m.control_h, "Axis", ui::tok().dim);
        int i = 2;
        for (auto label : {"X", "Y", "Z"})
        {
            if (pill(label, SI::None, s.move_plane == i))
                s.move_plane = i;
            --i;
        }
        if (pill(plane.c_str(), SI::Down))
            ImGui::OpenPopup("plane");
        if (ImGui::BeginPopup("plane"))
        {
            for (int i = 0; i < int(std::size(planes)); ++i)
                if (studio_button(planes[i], planes[i]))
                {
                    s.move_plane = i;
                    ImGui::CloseCurrentPopup();
                }
            ImGui::EndPopup();
        }
        if (pill("Snap to objects", SI::Snap, s.move_objects))
            s.move_objects = !s.move_objects;
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                "Auto follows surfaces under the cursor. Align nearby edges and centers. Hold Alt to bypass snapping.");
        RSR_TUT_CONTROL("rebuild.editor.header.snap_objects");
        if (pill("Collide", SI::Box, s.move_solid))
            s.move_solid = !s.move_solid;
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Moved and placed objects stop at contact instead of passing into each other.\n"
                              "Brushes, triggers, water, props, entities and terrain all block. Objects that "
                              "already overlap when a move starts can still be dragged apart.\nEditor only: "
                              "compiling is unchanged. Turn off to allow overlap.");
        RSR_TUT_CONTROL("rebuild.editor.header.collide");
        ImGui::EndDisabled();
    }
    // Options opens a window under the button with the current tool's settings, drawn by the same functions the
    // docked panels use (tool_body, surface_panel, view_panel), so both always show identical controls.
    const PropTab options_tab = editing_tool ? PropTab::Authoring
                                : terrain    ? PropTab::Terrain
                                : face       ? PropTab::Surface
                                             : PropTab::View;
    auto &rt = layout_rt;
    if (pill("Options", SI::Down, rt.options_open,
             "Show or hide the options of the current tool. They stay until you select something else."))
    {
        // Same tool routing the docked tool panel applies (show_prop_tab): terrain brushes live on page 0, and
        // a non-tool page left in the shared tool slot falls back to the authoring tool.
        if (options_tab == PropTab::Terrain)
        {
            s.authoring_page = 0;
            rt.tool_tab = PropTab::Authoring;
        }
        else if (options_tab == PropTab::Authoring && !authoring_tab(rt.tool_tab))
            rt.tool_tab = PropTab::Authoring;
        rt.options_open = !rt.options_open;
        rt.options_new = rt.options_open;
    }
    const ImVec2 anchor{ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y};
    // The window belongs to the tool and the selection it was opened for.
    const auto subject = std::tuple(options_tab, s.authoring, s.authoring_page, s.editor.selection_revision());
    static auto opened_for = subject;
    if (rt.options_new)
        opened_for = subject;
    else if (opened_for != subject)
        rt.options_open = false;
    if (rt.options_open)
    {
        // Opens under the button, half the work area high at most; the user sizes and moves it from there.
        const auto *viewport = ImGui::GetWindowViewport();
        const ImVec2 area = viewport->WorkSize;
        const float width = std::min(m.label_w * 3 + m.pad * 2, area.x);
        const float x = std::clamp(anchor.x, viewport->WorkPos.x, viewport->WorkPos.x + area.x - width);
        const float height = std::clamp(viewport->WorkPos.y + area.y - anchor.y - m.pad, m.row_h, area.y / 2);
        if (rt.options_new)
        {
            ImGui::SetNextWindowPos({x, anchor.y}, ImGuiCond_Always);
            ImGui::SetNextWindowSize({width, height}, ImGuiCond_Always);
            ImGui::SetNextWindowFocus();
        }
        rt.options_new = false;
        ImGui::SetNextWindowSizeConstraints({std::min(m.label_w * 2, area.x), std::min(m.row_h * 4, area.y)}, area);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ui::tok().popup);
        const bool visible = ImGui::Begin("Tool options###rb.tool_options", &rt.options_open,
                                          ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings |
                                              ImGuiWindowFlags_NoCollapse);
        ImGui::PopStyleColor();
        if (visible)
        {
            if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && !ImGui::IsAnyItemActive() &&
                ImGui::IsKeyPressed(ImGuiKey_Escape, false))
                rt.options_open = false;
            switch (options_tab)
            {
            case PropTab::Surface:
                surface_panel(s);
                break;
            case PropTab::View:
                view_panel(s, device);
                break;
            default:
                tool_body(s, device);
                break;
            }
        }
        ImGui::End();
    }
    ImGui::PopID();
}
