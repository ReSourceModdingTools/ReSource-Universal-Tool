// Menu bar (WP10 owns). Moved verbatim from map_editor.cpp (WP0); included at the original spot inside its namespace.
// Map clipboard (Cut, Copy, Paste, Duplicate). It outlives the document, so objects can be pasted into another map.
namespace map_editor_detail::placement
{
void localize_links(const Document &doc, std::vector<Entity> &entities); // map_editor_placement.inl
}
namespace map_editor_detail
{
MapClipboard &map_clipboard()
{
    static MapClipboard clipboard;
    return clipboard;
}
bool clipboard_filled()
{
    return !map_clipboard().empty();
}
void clipboard_action(State &s, ClipboardAction action)
{
    auto &clipboard = map_clipboard();
    static int step = 0; // grid steps of the next paste: 0 puts cut objects back in place
    if (s.drag_axis >= 0 || s.flying || s.edit_ops.modal != ModalOp::None)
        return;
    finish_material_stroke(s);
    if (action == ClipboardAction::Copy || action == ClipboardAction::Cut)
    {
        if (!s.editor.copy_selection(clipboard))
            return;
        step = action == ClipboardAction::Copy ? 1 : 0;
        if (action == ClipboardAction::Cut && s.editor.erase_selection())
            changed(s);
        s.status = action == ClipboardAction::Copy ? "Selection copied." : "Selection cut.";
        if (action == ClipboardAction::Copy)
            RSR_TUT_EVENT("rebuild.editor.copied");
        else
            RSR_TUT_EVENT("rebuild.editor.cut");
        return;
    }
    MapClipboard payload;
    if (action == ClipboardAction::Paste)
        payload = clipboard;
    else
        s.editor.copy_selection(payload);
    if (payload.empty())
        return;
    const double offset = double(s.grid) * (action == ClipboardAction::Paste ? step : 1);
    map_editor_detail::placement::localize_links(s.editor.document(), payload.entities);
    std::vector<ObjectId> ids;
    std::string error;
    if (s.editor.paste(std::move(payload), {offset, offset, 0}, ids, error))
    {
        if (action == ClipboardAction::Paste)
            ++step;
        s.selected_face.reset();
        changed(s);
        s.status = action == ClipboardAction::Paste ? "Pasted." : "Selection duplicated.";
        if (action == ClipboardAction::Paste)
            RSR_TUT_EVENT("rebuild.editor.pasted");
        else
            RSR_TUT_EVENT("rebuild.editor.duplicated");
    }
    else
        s.status = error;
}
// Coplanar terrain stacked on older terrain becomes blend-layer paint on it (one undo).
void merge_overlapping_terrain(State &s)
{
    auto document = s.editor.document();
    TerrainOverlapReport report;
    std::string error, problems;
    const bool merged = merge_terrain_overlaps(document.terrains, report, error);
    for (const auto &problem : report.problems)
        problems += " " + problem + ".";
    if (!merged)
        s.status = "Merge overlapping terrain: " + error;
    else if (!report.merged_triangles)
        s.status = report.overlapping_triangles ? "Overlapping terrain kept:" + problems
                                                : std::string("No overlapping terrain found.");
    else if (s.editor.apply_document(std::move(document), error))
    {
        s.paint_layer = 0;
        changed(s);
        s.status = "Merged " + std::to_string(report.merged_triangles) +
                   " overlapping terrain triangles into material blends on the terrain below (" +
                   std::to_string(report.removed_meshes) + " emptied layers removed). Undo restores them." + problems;
    }
    else
        s.status = "Merge overlapping terrain: " + error;
}
// Point entities place with the cursor hologram, never at a fixed or camera position.
void place_player_start(State &s)
{
    Entity e;
    e.set_property("classname", std::string(rb_class_of_kind_s3("player_start")));
    arm_entity_placement(s, std::move(e));
}
void place_point_light(State &s)
{
    Entity e;
    e.set_property("classname", std::string(rb_class_of_kind_s3("point_light")));
    e.set_property("_light", "255 255 255 300");
    arm_entity_placement(s, std::move(e));
    s.status += " Edit _light as red green blue intensity in the inspector.";
}
void displacement_from_face(State &s)
{
    focus_prop_tab(s, PropTab::Tool);
    s.show_displacements = true;
    activate_authoring(s, AuthoringMode::None);
    s.face_mode = true;
}
} // namespace map_editor_detail
// A menu of the bar: its list opens under an accent line.
static bool editor_menu(const char *label)
{
    if (!ImGui::BeginMenu(label))
        return false;
    const ImVec2 p = ImGui::GetWindowPos();
    const float width = ImGui::GetWindowWidth();
    auto *d = ImGui::GetWindowDrawList();
    d->PushClipRect(p, {p.x + width, p.y + ImGui::GetWindowHeight()});
    d->AddRectFilled(p, {p.x + width, p.y + studio_px(3)}, ui::tok().accent);
    d->PopClipRect();
    return true;
}
void draw_map_editor_menu()
{
    if (!state)
        state = std::make_unique<State>();
    auto &s = *state;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {studio_px(12), ui::met().space_m});
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ui::with_alpha(ui::tok().accent, .45f));
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui::tok().text), "ReBuild");
    if (editor_menu("File"))
    {
        RSR_TUT_TARGET_WINDOW("rebuild.editor.menu.file.list");
        if (ImGui::MenuItem("New map", shortcut_label("file.new").c_str()))
            request(s, 1);
        if (ImGui::MenuItem("Open map...", shortcut_label("file.open").c_str()))
        {
            s.pending_open_path.clear();
            request(s, 2);
        }
        if (editor_menu("Recent projects"))
        {
            if (auto recent = draw_map_recent_projects())
            {
                s.pending_open_path = *recent;
                request(s, 2);
            }
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Open retail Apex map..."))
        {
            s.retail_maps_error.clear();
            if (!s.retail_maps_job.valid()) // the scan reads every map VPK directory: keep it off the UI thread
            {
                s.retail_maps.clear();
                s.retail_maps_job = std::async(std::launch::async, [] {
                    std::pair<std::vector<map::RetailMapVpk>, std::string> result;
                    result.first = map::list_retail_apex_maps(result.second);
                    return result;
                });
            }
            s.show_retail_maps = true;
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Save", shortcut_label("file.save").c_str()))
            save(s, false);
        if (ImGui::MenuItem("Save as...", shortcut_label("file.save_as").c_str()))
            save(s, true);
        ImGui::Separator();
        if (ImGui::MenuItem("Recovery snapshots..."))
            s.show_recovery_popup = true;
        ImGui::EndMenu();
    }
    RSR_TUT_CONTROL("rebuild.editor.menu.file");
    if (editor_menu("Edit"))
    {
        RSR_TUT_TARGET_WINDOW("rebuild.editor.menu.edit.list");
        if (ImGui::MenuItem("Group brushes", shortcut_label("edit.group").c_str()))
        {
            std::string error;
            if (group_selected_brushes(s.editor, "Brush group", error))
            {
                adopt_group_edit(s);
                RSR_TUT_EVENT("rebuild.editor.grouped");
            }
            else
                s.status = error;
        }
        if (ImGui::MenuItem("Ungroup brushes", shortcut_label("edit.ungroup").c_str()))
        {
            std::string error;
            if (ungroup_selected_brushes(s.editor, error))
            {
                adopt_group_edit(s);
                RSR_TUT_EVENT("rebuild.editor.ungrouped");
            }
            else
                s.status = error;
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Undo", shortcut_label("edit.undo").c_str(), false, s.editor.can_undo()))
        {
            finish_material_stroke(s);
            s.editor.undo();
            changed(s);
        }
        if (ImGui::MenuItem("Redo", shortcut_label("edit.redo").c_str(), false, s.editor.can_redo()))
        {
            finish_material_stroke(s);
            s.editor.redo();
            changed(s);
        }
        ImGui::Separator();
        const bool selected = !s.editor.selection().empty();
        if (ImGui::MenuItem("Cut", shortcut_label("edit.cut").c_str(), false, selected))
            clipboard_action(s, ClipboardAction::Cut);
        if (ImGui::MenuItem("Copy", shortcut_label("edit.copy").c_str(), false, selected))
            clipboard_action(s, ClipboardAction::Copy);
        if (ImGui::MenuItem("Paste", shortcut_label("edit.paste").c_str()))
            clipboard_action(s, ClipboardAction::Paste);
        if (ImGui::MenuItem("Duplicate", shortcut_label("edit.duplicate").c_str(), false, selected))
            clipboard_action(s, ClipboardAction::Duplicate);
        if (ImGui::MenuItem("Select all", shortcut_label("edit.select_all").c_str()))
            select_everything(s);
        ImGui::Separator();
        if (ImGui::MenuItem("Delete selection", shortcut_label("edit.delete").c_str(), false,
                            delete_selection_available(s)))
            delete_selection(s);
        if (ImGui::MenuItem("Snap selection", nullptr, false, !s.editor.selection().empty()))
        {
            redo_box::snap(s, s.grid);
            changed(s);
        }
        ImGui::EndMenu();
    }
    RSR_TUT_CONTROL("rebuild.editor.menu.edit");
    if (editor_menu("View"))
    {
        RSR_TUT_TARGET_WINDOW("rebuild.editor.menu.view.list");
        draw_layout_menu(s);
        if (ImGui::MenuItem("Asset problems"))
            focus_panel(s, MapPanel::Problems);
        ImGui::Separator();
        if (ImGui::MenuItem("Frame selection", shortcut_label("view.focus").c_str()))
        {
            focus(s);
            RSR_TUT_EVENT("rebuild.editor.framed");
        }
        if (ImGui::MenuItem("Frame whole map", shortcut_label("view.frame_all").c_str()))
        {
            frame_all(s);
            RSR_TUT_EVENT("rebuild.editor.framed_all");
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Asset browser"))
            focus_prop_tab(s, PropTab::Assets);
        if (ImGui::MenuItem("Materials"))
            focus_prop_tab(s, PropTab::Material);
        if (ImGui::MenuItem("Models"))
            focus_prop_tab(s, PropTab::Models);
        if (ImGui::MenuItem("Surface properties"))
            focus_prop_tab(s, PropTab::Surface);
        if (ImGui::MenuItem("3D View Settings"))
            focus_prop_tab(s, PropTab::View);
        if (editor_menu("Text size"))
        {
            auto &preferences = text_preferences();
            for (int percent : {75, 90, 100, 110, 125, 150, 175})
            {
                auto label = std::to_string(percent) + "%" + (percent == 100 ? " (default)" : "");
                if (ImGui::MenuItem(label.c_str(), nullptr, preferences.percent == percent))
                {
                    preferences.percent = percent;
                    ImGui::MarkIniSettingsDirty();
                }
            }
            ImGui::EndMenu();
        }
        ImGui::Separator();
        ImGui::MenuItem("Terrain toolbar", nullptr,
                        (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_DockingEnable) ? &layout_rt.terrain_toolbar
                                                                                      : &s.show_terrain_tools);
        if (ImGui::MenuItem("Background grid", nullptr, &s.show_grid))
            changed(s);
        ImGui::MenuItem("Grid on geometry", nullptr, &s.effects.surface_grid);
        ImGui::MenuItem("Antialias viewport edges", nullptr, &s.effects.antialias);
        if (ImGui::MenuItem("Wireframe", nullptr, &s.wire))
            changed(s);
        if (ImGui::MenuItem("Imported BSP sky sealing planes", nullptr, &s.show_import_sky_planes))
            changed(s);
        ImGui::EndMenu();
    }
    RSR_TUT_CONTROL("rebuild.editor.menu.view");
    if (editor_menu("Add"))
    {
        RSR_TUT_TARGET_WINDOW("rebuild.editor.menu.add.list");
        if (ImGui::MenuItem("Curved brushes & primitives..."))
        {
            focus_prop_tab(s, PropTab::Tool);
            s.show_primitives = true;
            s.primitives.show_preview = true;
            s.primitives.options.material = s.material;
            s.primitives.options.pivot = s.camera.eye + s.camera.forward() * 256;
            s.primitives.options.grid = s.grid;
            s.primitives.dirty = true;
        }
        if (ImGui::MenuItem("Displacement surface from face..."))
            displacement_from_face(s);
        if (ImGui::MenuItem("Scatter static props / clutter..."))
            activate_authoring(s, AuthoringMode::Vegetation);
        ImGui::Separator();
        if (ImGui::MenuItem("Box brush"))
            add_brush(s);
        if (ImGui::MenuItem("Player start"))
            place_player_start(s);
        if (ImGui::MenuItem("Point light"))
            place_point_light(s);
        if (ImGui::MenuItem("Terrain tile"))
            add_terrain(s);
        ImGui::EndMenu();
    }
    RSR_TUT_CONTROL("rebuild.editor.menu.add");
    if (editor_menu("Brush"))
    {
        RSR_TUT_TARGET_WINDOW("rebuild.editor.menu.brush.list");
        if (ImGui::MenuItem("Box brush"))
            add_brush(s);
        if (ImGui::MenuItem("Presets..."))
            brush_presets::open(s);
        if (ImGui::MenuItem("Building..."))
            brush_presets::open(s, brush_presets::Building);
        if (ImGui::MenuItem("Clip brushes"))
        {
            layout_rt.clip = true;
            focus_prop_tab(s, PropTab::Object);
        }
        if (ImGui::MenuItem("Material paint"))
            paint_mode(s, !s.paint_mode);
        if (ImGui::MenuItem("Surface properties"))
            focus_prop_tab(s, PropTab::Surface);
        ImGui::EndMenu();
    }
    RSR_TUT_CONTROL("rebuild.editor.menu.brush");
    if (editor_menu("Terrain"))
    {
        RSR_TUT_TARGET_WINDOW("rebuild.editor.menu.terrain.list");
        if (ImGui::MenuItem("Paint material blends..."))
        {
            activate_authoring(s, AuthoringMode::None);
            s.material_paint_mode = true;
            layout_rt.place_category = paint_category;
            focus_prop_tab(s, PropTab::Authoring);
            changed(s);
        }
        if (ImGui::MenuItem("Create displacement from brush face..."))
            displacement_from_face(s);
        ImGui::Separator();
        if (ImGui::MenuItem("Paint new terrain"))
            activate_authoring(s, AuthoringMode::TerrainPaint);
        for (const auto &[action, label, mode, tip] : terrain_brushes)
        {
            const bool picked = ImGui::MenuItem(label, nullptr, s.sculpt_mode && s.terrain_brush_mode == mode);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", tip);
            if (picked)
            {
                activate_authoring(s, AuthoringMode::None);
                s.terrain_brush_mode = mode;
                s.sculpt_mode = true;
                focus_prop_tab(s, PropTab::Authoring);
            }
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Stitch terrain tiles..."))
            focus_prop_tab(s, PropTab::Authoring);
        if (ImGui::MenuItem("Add terrain tile"))
            add_terrain(s);
        if (ImGui::MenuItem("Merge overlapping terrain", nullptr, false,
                            !s.terrain_stroke && !s.live_paint_transaction && !s.editor.document().terrains.empty()))
            merge_overlapping_terrain(s);
        if (ImGui::MenuItem("Refine selected terrain", nullptr, false,
                            selected_terrain(s) != nullptr && !s.terrain_stroke && !s.live_paint_transaction))
            refine_selected_terrain(s);
        ImGui::EndMenu();
    }
    RSR_TUT_CONTROL("rebuild.editor.menu.terrain");
    if (editor_menu("Build"))
    {
        RSR_TUT_TARGET_WINDOW("rebuild.editor.menu.build.list");
        {
            const auto b = map_build_status();
            const auto lt = map_live_test_status();
            const bool idle = !b.busy && !lt.busy;
            if (ImGui::MenuItem("Build map", nullptr, false, idle))
            {
                map_build_settings().make_mod = false;
                start_map_build(s.path);
                build_tools::pane_tab = 0;
                focus_prop_tab(s, PropTab::Build);
            }
            if (ImGui::MenuItem("Build mod", nullptr, false, idle))
            {
                map_build_settings().make_mod = true;
                start_map_build(s.path);
                build_tools::pane_tab = 0;
                focus_prop_tab(s, PropTab::Build);
            }
            if (ImGui::MenuItem("Live test", nullptr, false, idle))
            {
                start_map_live_test(s.path);
                build_tools::pane_tab = 1;
                focus_prop_tab(s, PropTab::Build);
            }
            ImGui::Separator();
        }
        if (ImGui::MenuItem("Testing options..."))
        {
            build_tools::pane_tab = 1;
            focus_prop_tab(s, PropTab::Build);
        }
        if (ImGui::MenuItem("BSP generation settings..."))
        {
            build_tools::pane_tab = 0;
            focus_prop_tab(s, PropTab::Build);
        }
        ImGui::EndMenu();
    }
    RSR_TUT_CONTROL("rebuild.editor.menu.build");
    if (editor_menu("Window"))
    {
        RSR_TUT_TARGET_WINDOW("rebuild.editor.menu.window.list");
        draw_layout_menu(s);
        if (editor_menu("NavMesh"))
        {
            if (ImGui::MenuItem("Generation settings..."))
                focus_prop_tab(s, PropTab::NavMesh);
            ImGui::BeginDisabled(!map_compile_running());
            if (ImGui::MenuItem("Cancel running build"))
                cancel_map_compile();
            ImGui::EndDisabled();
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Audio entities..."))
        {
            activate_authoring(s, AuthoringMode::None);
            s.authoring_page = 4;
            focus_prop_tab(s, PropTab::Authoring);
        }
        if (ImGui::MenuItem("Keyboard shortcuts..."))
            s.show_shortcuts = true;
        if (ImGui::MenuItem("NPC / AI authoring..."))
        {
            activate_authoring(s, AuthoringMode::None);
            s.authoring_page = 3;
            focus_prop_tab(s, PropTab::Authoring);
        }
        if (ImGui::MenuItem("Ziplines..."))
        {
            activate_authoring(s, AuthoringMode::None);
            s.authoring_page = 1;
            focus_prop_tab(s, PropTab::Authoring);
        }
        if (ImGui::MenuItem("Sky camera..."))
        {
            activate_authoring(s, AuthoringMode::None);
            s.authoring_page = 2;
            focus_prop_tab(s, PropTab::Authoring);
        }
        if (ImGui::MenuItem("Trigger browser / designer..."))
        {
            activate_authoring(s, AuthoringMode::None);
            focus_prop_tab(s, PropTab::Triggers);
        }
        if (ImGui::MenuItem("Paint terrain"))
            activate_authoring(s, AuthoringMode::TerrainPaint);
        if (ImGui::MenuItem("Place decals"))
            activate_authoring(s, AuthoringMode::Decal);
        if (ImGui::MenuItem("Paint vegetation"))
            activate_authoring(s, AuthoringMode::Vegetation);
        if (ImGui::MenuItem("Place particle systems"))
            activate_authoring(s, AuthoringMode::Particles);
        if (ImGui::MenuItem("Water volumes..."))
            activate_authoring(s, AuthoringMode::Water);
        ImGui::Separator();
        if (ImGui::MenuItem("Paint faces", nullptr, s.paint_mode))
            paint_mode(s, !s.paint_mode);
        if (ImGui::MenuItem("Terrain settings..."))
            focus_prop_tab(s, PropTab::Authoring);
        ImGui::Separator();
        if (ImGui::MenuItem("Blender bridge..."))
            s.show_bridge_popup = true;
        ImGui::EndMenu();
    }
    RSR_TUT_CONTROL("rebuild.editor.menu.window");
    if (editor_menu("Cheat Sheet"))
    {
        if (ImGui::MenuItem("Entities"))
            open_cheat_sheet(s, false);
        ImGui::SetItemTooltip("Every entity: what it is, its settings, and what it can send and receive");
        if (ImGui::MenuItem("Game scripts"))
            open_cheat_sheet(s, true);
        ImGui::SetItemTooltip("Names the game's scripts look for, and the script that handles each");
        ImGui::Separator();
        if (ImGui::MenuItem("Keyboard shortcuts"))
            s.show_shortcuts = true;
        if (ImGui::MenuItem("Editor controls"))
            s.show_help = true;
        ImGui::EndMenu();
    }
    if (editor_menu("Help"))
    {
        RSR_TUT_TARGET_WINDOW("rebuild.editor.menu.help.list");
        if (ImGui::MenuItem("Editor controls"))
            s.show_help = true;
        ImGui::Separator();
        ui::tutorial::menu_items(int(ui::Module::ReBuild));
        ImGui::EndMenu();
    }
    RSR_TUT_CONTROL("rebuild.editor.menu.help");
    if (editor_menu("Tutorials"))
    {
        ui::tutorial::menu_items(int(ui::Module::ReBuild));
        ImGui::EndMenu();
    }
    RSR_TUT_TARGET("shell.menu.tutorials");
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    const auto &source = s.path.empty() ? s.import_source : s.path;
    const std::string map_name = source.empty() ? "Untitled" : filename(source.stem());
    // The map name sits in the middle of the bar with a dot while it has unsaved changes, and the status right of it.
    // A bar too narrow for that keeps the name at its right end and the status before it.
    const bool unsaved = s.editor.dirty() || s.unsaved_import;
    const float gap = studio_px(18), line = ImGui::GetTextLineHeight(), mark = line / 5;
    const float end = ImGui::GetWindowContentRegionMax().x - studio_px(12);
    const float free_x = ImGui::GetCursorPosX() + studio_px(135); // after the host's own menu
    ImGui::PushFont(ui::role_font(ui::FontRole::Brand), 0);
    const float name_w = ImGui::CalcTextSize(map_name.c_str()).x + mark * 4;
    ImGui::PopFont();
    const float middle = (ImGui::GetWindowWidth() - name_w) / 2;
    const bool centred = middle >= free_x && middle + name_w + gap < end;
    const float start = centred ? middle : std::max(free_x, end - name_w);
    const float status_x = centred ? start + name_w + gap : free_x, status_end = centred ? end : start - gap;
    const float left = ImGui::GetWindowPos().x, top = ImGui::GetCursorScreenPos().y;
    draw_menu_status(s, {left + status_x, top}, status_end - status_x);
    RSR_TUT_TARGET_RECT("rebuild.editor.status", ImVec2(left + status_x, top), ImVec2(left + status_end, top + line));
    if (end > start)
    {
        if (unsaved)
            ImGui::GetWindowDrawList()->AddCircleFilled({left + start + mark, top + line / 2}, mark, ui::tok().warn);
        ImGui::PushFont(ui::role_font(ui::FontRole::Brand), 0);
        studio_text({left + start + mark * 4, top}, std::min(end - start, name_w) - mark * 4 + 1, line, map_name.c_str(),
                    ui::tok().text);
        ImGui::PopFont();
    }
    if (shortcut_pressed("file.new"))
        request(s, 1);
    if (shortcut_pressed("file.open"))
    {
        s.pending_open_path.clear();
        request(s, 2);
    }
    if (shortcut_pressed("file.save_as"))
        save(s, true);
    else if (shortcut_pressed("file.save"))
        save(s, false);
    // A popup (dialog, menu) owns the keyboard; text fields are excluded by the bindings (BlockWhileTyping).
    if (!ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
    {
        if (shortcut_pressed("edit.copy"))
            clipboard_action(s, ClipboardAction::Copy);
        if (shortcut_pressed("edit.cut"))
            clipboard_action(s, ClipboardAction::Cut);
        if (shortcut_pressed("edit.paste"))
            clipboard_action(s, ClipboardAction::Paste);
        if (shortcut_pressed("edit.duplicate"))
            clipboard_action(s, ClipboardAction::Duplicate);
        if (shortcut_pressed("edit.select_all"))
            select_everything(s);
    }
}
