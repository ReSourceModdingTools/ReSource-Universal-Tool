// Right column panels: surface, terrain, authoring, browsers, view (WP7 owns; WP8 owns the browsers). Moved verbatim
// from map_editor.cpp (WP0); included at the original spot inside its namespace.
void surface_panel(State &s)
{
    namespace ui = panel_ui;
    ui::Accent accent(ui::surface);
    const bool busy = s.terrain_stroke || s.live_paint_transaction || s.authoring_drag || s.drag_axis >= 0;
    const float gap = ImGui::GetStyle().ItemSpacing.x, half = (ImGui::GetContentRegionAvail().x - gap) * .5f;
    // Same plain buttons as the rest of the pane; only an active mode is filled.
    auto mode_button = [&](const char *label, bool on) {
        if (on)
            ImGui::PushStyleColor(ImGuiCol_Button, ui::shade(ui::surface, .42f));
        const bool clicked = ImGui::Button(label, {half, 0});
        if (on)
            ImGui::PopStyleColor();
        return clicked;
    };
    if (mode_button("Pick face", s.face_mode))
    {
        bool enabled = !s.face_mode;
        activate_authoring(s, AuthoringMode::None);
        s.face_mode = enabled;
        s.trigger_preview = false;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Click a brush face in the viewport to edit it");
    ImGui::SameLine();
    if (mode_button("Paint", s.paint_mode))
        paint_mode(s, !s.paint_mode);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Click faces to give them this material. Esc stops.");
    const bool face = s.selected_face && s.face_revision == s.editor.revision();
    auto face_done = [&](bool ok, const std::string &error) {
        if (ok)
        {
            s.face_revision = s.editor.revision();
            changed(s);
            s.face_status.clear();
        }
        else
            s.face_status = error;
    };

    if (s.material_plan_source != s.material)
    {
        s.material_plan_source = s.material;
        auto name = s.material;
        if (name.starts_with("textures/"))
            name.erase(0, 9);
        std::vector<std::string> names{std::move(name)};
        plan_world_material_bindings(names, s.material_plan, s.material_plan_error);
    }
    // Material: applies to the picked face, else to the selected brushes.
    ImGui::Spacing();
    ImGui::TextUnformatted("Material");
    // Same inline picker as the terrain and decal panes (thumbnails, search), offering only world materials: brush
    // faces load through the world (_wldc) lookup. Picking applies at once when there is a face or selection;
    // the path under it still takes typed names.
    const bool chosen = tool_kit::material_picker("surface-material", "Choose material", s.material,
                                                  tool_kit::MaterialRole::World) &&
                        !busy && (face || !s.editor.selection().empty());
    inspector_pickers::path_line("surface-material", s.material, "Type a material");
    if (!s.material_plan_error.empty())
        tool_kit::tip(s.material_plan_error.c_str());
    else if (!s.material_plan.requirements.empty())
        tool_kit::tip(s.material_plan.requirements.front().asset_path.c_str());
    ImGui::BeginDisabled(busy || (!face && s.editor.selection().empty()));
    if (ImGui::Button("Apply", {-1, 0}) || chosen)
    {
        if (face)
        {
            std::string error;
            face_done(s.editor.assign_face_material(*s.selected_face, s.material, s.face_revision, error), error);
        }
        else
        {
            s.editor.assign_material(s.material);
            changed(s);
        }
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip(face ? "Apply to the picked face" : "Apply to the selected brushes");

    if (face)
    {
        ImGui::Spacing();
        ImGui::BeginDisabled(busy);
        if (ImGui::BeginTable("uv", 3, ImGuiTableFlags_SizingStretchProp))
        {
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("Rotation").x + gap);
            ImGui::TableSetupColumn("u");
            ImGui::TableSetupColumn("v");
            bool edited = false;
            auto cell = [&](const char *id, double &number) {
                ImGui::TableNextColumn();
                ImGui::SetNextItemWidth(-FLT_MIN);
                ImGui::InputDouble(id, &number, 0, 0, "%.4g");
                edited |= ImGui::IsItemDeactivatedAfterEdit();
            };
            auto row = [&](const char *name) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(name);
            };
            row("Scale");
            cell("##scale-u", s.face_uv.scale_u);
            cell("##scale-v", s.face_uv.scale_v);
            row("Shift");
            cell("##shift-u", s.face_uv.shift_u);
            cell("##shift-v", s.face_uv.shift_v);
            row("Rotation");
            cell("##rotation", s.face_uv.rotation);
            ImGui::EndTable();
            if (edited)
            {
                std::string error;
                face_done(edit_brush_face_uv(s.editor, *s.selected_face, s.face_revision, s.face_uv, error), error);
            }
        }
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Push / pull");
        ImGui::SameLine();
        const float move_w = ImGui::CalcTextSize("Move").x + ImGui::GetStyle().FramePadding.x * 2;
        ImGui::SetNextItemWidth(-(move_w + gap));
        ImGui::InputDouble("##face-offset", &s.face_offset, 0, 0, "%.4g");
        ImGui::SameLine();
        if (ImGui::Button("Move", {move_w, 0}))
        {
            std::string error;
            face_done(offset_brush_face(s.editor, *s.selected_face, s.face_revision, s.face_offset, error), error);
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Moves the face along its normal. Negative pulls it in.");
        ImGui::EndDisabled();
    }
    else if (s.selected_face)
        ImGui::TextDisabled("Pick the face again");
    else if (s.face_mode)
        ImGui::TextDisabled("Click a face");

    ImGui::Spacing();
    const bool can_edit = !(busy || s.trigger_drag_axis >= 0);
    auto picked = s.face_mode && face ? s.selected_face : std::optional<FaceRef>{};
    if (draw_gameplay_surface_panel(s.editor, s.gameplay_surface, can_edit, picked, s.face_revision))
    {
        if (picked)
            s.face_revision = s.editor.revision();
        changed(s);
    }
    if (!s.face_status.empty())
        ImGui::TextColored({1, .72f, .28f, 1}, "%s", s.face_status.c_str());

    {
        // Selected brush faces in document order from the shared selection cache (rebuilt on edit/selection
        // change only), instead of walking every brush of the map each frame.
        const auto &faces = selection_materials(s).faces;
        const bool list_faces = !faces.empty() && ImGui::TreeNodeEx("Face materials", ImGuiTreeNodeFlags_NoTreePushOnOpen);
        for (std::size_t first = 0, end = 0; list_faces && first < faces.size(); first = end)
        {
            const auto brush = faces[first].face.brush_id;
            for (end = first; end < faces.size() && faces[end].face.brush_id == brush; ++end)
                ;
            ImGui::PushID(static_cast<int>(brush));
            if (ImGui::BeginTable("faces", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV))
            {
                ImGui::TableSetupColumn("Face", ImGuiTableColumnFlags_WidthFixed);
                ImGui::TableSetupColumn("Material");
                ImGui::TableHeadersRow();
                for (auto i = first; i < end; ++i)
                {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::Text("%zu", faces[i].face.face_index + 1);
                    ImGui::TableSetColumnIndex(1);
                    ImGui::TextUnformatted(faces[i].material.c_str());
                }
                ImGui::EndTable();
            }
            ImGui::PopID();
        }
        auto action = draw_map_material_audit_panel(s.editor, s.material_audit, s.material);
        if (action != MaterialAuditAction::None)
        {
            changed(s);
            if (action == MaterialAuditAction::Selected)
                rebuild_and_focus(s, true);
        }
    }
}
// Resolution controls change newly generated topology only. Existing layers retain
// their canonical grid, so a detail change never silently overlaps or resamples them.
// Vertex spacing of new terrain: smaller is finer.
void terrain_spacing_control(double &spacing, double extent)
{
    tool_kit::value("Spacing (u)", "##terrain-spacing", spacing, .25, 1, std::max(1., extent * .25), "%.0f",
                    "Distance between terrain points. Smaller is finer.");
}
// Icon tile with a caption under it. edge is shared by a row so captions fit.
bool tool_tile(const char *id, StudioIcon glyph, rsr::ui::Icon fallback, const char *caption, bool selected,
               const std::string &tooltip, float edge)
{
    const float line = ImGui::GetTextLineHeightWithSpacing();
    ImGui::PushID(id);
    const bool clicked = ImGui::InvisibleButton("tile", {edge, edge * .75f + line});
    const bool hovered = ImGui::IsItemHovered();
    ImGui::PopID();
    tool_kit::tip(tooltip.c_str());
    const auto a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    auto *draw = ImGui::GetWindowDrawList();
    const float rounding = ImGui::GetStyle().FrameRounding;
    const ImVec2 box{b.x, a.y + edge * .75f};
    draw->AddRectFilled(a, box,
                        ImGui::GetColorU32(selected  ? ImGuiCol_ButtonActive
                                           : hovered ? ImGuiCol_ButtonHovered
                                                     : ImGuiCol_Button),
                        rounding);
    if (selected)
        draw->AddRect(a, box, ImGui::GetColorU32(ImGuiCol_CheckMark), rounding, 0, 2);
    const ImU32 ink = ImGui::GetColorU32(selected || hovered ? ImGuiCol_Text : ImGuiCol_TextDisabled);
    const ImVec2 center{(a.x + b.x) * .5f, (a.y + box.y) * .5f};
    const float glyph_size = edge * .75f * .6f;
    if (glyph != StudioIcon::None)
        studio_icon(glyph, center, glyph_size, ink);
    else
        rsr::ui::draw_icon(draw, fallback, center, glyph_size, ink);
    const float width = ImGui::CalcTextSize(caption).x;
    rsr::ui::text_fit(draw, {center.x - std::min(width, edge) * .5f, box.y + ImGui::GetStyle().ItemSpacing.y * .5f}, b.x,
                      ImGui::GetColorU32(selected ? ImGuiCol_Text : ImGuiCol_TextDisabled), caption);
    return clicked;
}
// Tile edge that fits the widest caption of a row, never smaller than the kit tile.
float tool_tile_edge(std::span<const char *const> captions)
{
    float edge = tool_kit::tile_edge() * .75f;
    for (const char *caption : captions)
        edge = std::max(edge, ImGui::CalcTextSize(caption).x + ImGui::GetStyle().FramePadding.x * 2);
    return edge;
}
const TerrainMesh *selected_terrain(const State &s)
{
    if (s.editor.selection().size() != 1)
        return nullptr;
    const auto id = s.editor.selection().front();
    for (const auto &mesh : s.editor.document().terrains)
        if (mesh.id == id && mesh.kind == TerrainMeshKind::Surface)
            return &mesh;
    return nullptr;
}
bool refine_selected_terrain(State &s)
{
    if (s.live_paint_transaction)
        finish_authoring_stroke(s);
    finish_terrain_stroke(s);
    const auto *mesh = selected_terrain(s);
    if (!mesh)
    {
        s.status = "Select one terrain surface to refine.";
        return false;
    }
    const auto id = mesh->id;
    TerrainMesh refined;
    std::string error;
    if (!refine_terrain(*mesh, refined, error))
    {
        s.status = "Terrain refinement refused: " + error;
        return false;
    }
    const auto vertices = refined.vertices.size(), triangles = refined.triangles.size();
    if (!s.editor.replace_terrain(std::move(refined), error))
    {
        s.status = "Terrain refinement refused: " + error;
        return false;
    }
    if (s.paint_layer == id)
        s.paint_layer = 0;
    changed(s);
    s.status = "Terrain refined once: " + std::to_string(vertices) + " vertices, " + std::to_string(triangles) +
               " triangles. Shape preserved; undo restores the original mesh.";
    return true;
}
bool thicken_selected_terrain(State &s)
{
    if (s.live_paint_transaction)
        finish_authoring_stroke(s);
    finish_terrain_stroke(s);
    const auto *mesh = selected_terrain(s);
    if (!mesh)
    {
        s.status = "Select one terrain surface to thicken.";
        return false;
    }
    const auto id = mesh->id;
    // One run for the action and the adjust last operation box: Thickness edits thicken the original again.
    const auto result = std::make_shared<std::pair<TerrainThickenStats, std::size_t>>();
    std::string error;
    if (!redo_box::act(s, "Thicken terrain",
                       {redo_box::number("Thickness", s.terrain_thickness, "u", (s.grid > 0 ? s.grid : 1) / 8, 0)},
                       [id, result](State &st, const std::vector<redo_box::Field> &f, std::string &err) {
                           const TerrainMesh *source = nullptr;
                           for (const auto &t : st.editor.document().terrains)
                               if (t.id == id)
                                   source = &t;
                           if (!source)
                           {
                               err = "The terrain surface is gone.";
                               return false;
                           }
                           TerrainMesh solid;
                           result->first = {};
                           if (!thicken_terrain(*source, f[0].value, solid, result->first, err))
                               return false;
                           result->second = solid.triangles.size();
                           if (!st.editor.replace_terrain(std::move(solid), err))
                               return false;
                           st.terrain_thickness = float(f[0].value);
                           return true;
                       },
                       error))
    {
        s.status = "Terrain thicken refused: " + error;
        return false;
    }
    const auto &stats = result->first;
    const auto triangles = result->second;
    if (s.paint_layer == id)
        s.paint_layer = 0;
    changed(s);
    s.status = "Terrain thickened by " + std::to_string(int(std::round(s.terrain_thickness))) + " u: " +
               std::to_string(stats.boundary_edges) + " edges walled, " + std::to_string(triangles) +
               " triangles. Undo restores the original.";
    if (stats.folded_triangles)
        s.status += " " + std::to_string(stats.folded_triangles) +
                    " underside triangles fold over in tight hollows; a smaller thickness avoids that.";
    return true;
}
bool stitch_terrain_tiles(State &s)
{
    if (s.terrain_stroke || s.live_paint_transaction || s.authoring_drag || s.drag_axis >= 0)
    {
        s.status = "Finish the current edit before stitching terrain.";
        return false;
    }
    TerrainStitchStats stats;
    std::string error;
    if (!stitch_selected_terrain(s.editor, s.terrain_stitch, stats, error))
    {
        s.status =
            error.empty() ? "Terrain seam already aligned; no edit created." : "Terrain stitching refused: " + error;
        return false;
    }
    if (s.paint_layer && std::find(s.editor.selection().begin(), s.editor.selection().end(), s.paint_layer) !=
                             s.editor.selection().end())
        s.paint_layer = 0;
    changed(s);
    s.status = "Stitched " + std::to_string(stats.matched_edges) + " boundary edges; " +
               std::to_string(stats.moved_vertices) + " vertices moved, " + std::to_string(stats.inserted_vertices) +
               " vertices inserted. Undo restores both tiles.";
    return true;
}
// Terrain tool: brush tiles from the tool registry, the active brush's settings, and the
// operations on the selected terrain (new tile, refine, erosion, stitch).
void terrain_panel(State &s)
{
    namespace tk = tool_kit;
    const double extent = tool_extent(s), step = std::max(1., double(s.grid));
    const bool busy = s.terrain_stroke || s.live_paint_transaction || s.authoring_drag || s.drag_axis >= 0 ||
                      s.trigger_drag_axis >= 0;
    auto with_button = [&](const char *label, const char *id, float &v, double lo, double hi, const char *tooltip,
                           auto &&button) {
        rsr::ui::prop_label(label);
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() -
                                ImGui::GetStyle().ItemInnerSpacing.x);
        double value = v;
        if (ImGui::DragScalar(id, ImGuiDataType_Double, &value, float(step * .25), &lo, &hi, "%.0f",
                              ImGuiSliderFlags_AlwaysClamp))
            v = float(value);
        tk::tip(tooltip);
        ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
        button();
    };
    auto pick_height = [&] {
        if (rsr::ui::icon_button("##pick-height", rsr::ui::Icon::Target, "Pick a height from the terrain",
                                 s.terrain_pick_height))
        {
            s.terrain_pick_height = !s.terrain_pick_height;
            if (s.terrain_pick_height)
                s.sculpt_mode = true;
        }
    };
    tk::presets("terrain");
    terrain_tool_tiles(s);
    if (s.sculpt_mode || s.authoring == AuthoringMode::TerrainPaint)
        tool_guide(s);
    else
        terrain_tool_hint(s);
    if (s.authoring == AuthoringMode::TerrainPaint)
    {
        auto &p = s.terrain_paint;
        ImGui::BeginDisabled(s.live_paint_transaction);
        tk::material_picker("terrain-paint-material", "Choose material", p.material, tk::MaterialRole::World);
        ImGui::EndDisabled();
        tk::tip("Start on a brush to turn that face into terrain, or anywhere else for new ground. On existing terrain the stroke blends it in as a layer instead of "
                "stacking new ground");
        tk::value("Brush radius (u)", "##paint-radius", p.radius, step * .25, 1, p.cell_size * 32, "%.0f");
        tk::value("Blend strength", "##paint-blend-strength", s.material_brush.strength, .5, 0, 1e4, "%.1f",
                  "How fast the material covers existing terrain");
        tk::value("Blend hardness", "##paint-blend-hardness", s.material_brush.hardness, .01, 0, .95, "%.2f",
                  "Higher keeps full blend closer to the brush edge");
        tk::value("Height (u)", "##paint-height", p.height, step * .25, -extent, extent, "%.0f",
                  "Height of the ground you paint");
        ImGui::BeginDisabled(s.paint_layer != 0 || s.live_paint_transaction);
        terrain_spacing_control(p.cell_size, extent);
        ImGui::EndDisabled();
        if (s.paint_layer && ImGui::Button("New layer", {-1, 0}))
        {
            if (s.live_paint_transaction)
                finish_authoring_stroke(s);
            s.paint_layer = 0;
            s.authoring_drag = false;
            s.authoring_stroke.clear();
        }
        tk::tip("Your next stroke starts a separate layer with its own spacing and material");
    }
    else if (s.sculpt_mode)
    {
        ImGui::BeginDisabled(s.terrain_stroke);
        double radius = s.sculpt_radius, strength = s.sculpt_strength, hardness = s.terrain_hardness;
        if (tk::value("Brush radius (u)", "##sculpt-radius", radius, step * .25, 1, extent * .5, "%.0f",
                      "Also drag the ring's edge handle in the viewport"))
            s.sculpt_radius = float(radius);
        if (tk::value("Strength", "##sculpt-strength", strength, .5, .1, extent * .5, "%.0f",
                      "Also drag the center handle in the viewport"))
            s.sculpt_strength = float(strength);
        ImGui::BeginDisabled(s.terrain_falloff == TerrainFalloff::Constant);
        if (tk::value("Hardness", "##sculpt-hardness", hardness, .01, 0, .95, "%.2f",
                      "Higher keeps full strength closer to the edge"))
            s.terrain_hardness = float(hardness);
        ImGui::EndDisabled();
        switch (s.terrain_brush_mode)
        {
        case TerrainBrushMode::Flatten:
            tk::toggle("Use stroke start", s.terrain_sample_height, "Flatten to the height where each stroke starts");
            if (!s.terrain_sample_height)
                with_button("Height (u)", "##flatten-height", s.terrain_flatten_height, -extent, extent,
                            "Flatten to this height", pick_height);
            break;
        case TerrainBrushMode::Terrace: {
            double terrace = s.terrain_terrace_step;
            if (tk::value("Step (u)", "##terrace-step", terrace, step * .25, 1, extent, "%.0f",
                          "Height of each terrace"))
                s.terrain_terrace_step = float(terrace);
            with_button("Base (u)", "##terrace-base", s.terrain_terrace_offset, -extent, extent,
                        "Height the terraces start from", pick_height);
            break;
        }
        case TerrainBrushMode::Erode: {
            double talus = s.terrain_talus;
            if (tk::value("Slope (deg)", "##erode-talus", talus, .5, 0, 85, "%.0f", "Slopes steeper than this crumble"))
                s.terrain_talus = float(talus);
            break;
        }
        case TerrainBrushMode::Noise: {
            double wavelength = s.terrain_noise_scale;
            if (tk::value("Size (u)", "##noise-size", wavelength, step * .25, 1, extent, "%.0f", "Size of the bumps"))
                s.terrain_noise_scale = float(wavelength);
            std::uint32_t octaves = std::uint32_t(std::max(1, s.terrain_noise_octaves));
            if (tk::count("Detail", "##noise-detail", octaves, .05f, 1, terrain_noise_max_octaves(s.terrain_noise_scale),
                          "More layers of finer bumps"))
                s.terrain_noise_octaves = int(octaves);
            break;
        }
        default:
            break;
        }
        if (tk::advanced("terrain-sculpt", "Brush shape"))
        {
            rsr::ui::prop_label("Falloff");
            int falloff = static_cast<int>(s.terrain_falloff);
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::Combo("##terrain-falloff", &falloff, "Smooth\0Linear\0Sharp\0Soft\0Constant\0"))
                s.terrain_falloff = static_cast<TerrainFalloff>(falloff);
            tk::tip("How strength fades toward the edge");
            // Build up always pushes along each point's own surface direction with a round footprint.
            if (s.terrain_brush_mode != TerrainBrushMode::Build)
            {
                tk::toggle("Follow surface", s.terrain_surface_normal,
                           "Push along the surface direction instead of straight up");
                if (!s.terrain_surface_normal)
                    tk::toggle("Flat footprint", s.terrain_projected_xy,
                               "Measure the brush from above, ignoring height");
            }
            tk::toggle("Keep edges", s.terrain_preserve_boundary, "Open terrain edges stay in place");
            if (s.terrain_brush_mode == TerrainBrushMode::Noise)
            {
                rsr::ui::prop_label("Seed");
                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() -
                                        ImGui::GetStyle().ItemInnerSpacing.x);
                ImGui::InputScalar("##noise-seed", ImGuiDataType_U64, &s.terrain_noise_seed);
                tk::tip("Same seed gives the same bumps");
                ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
                if (rsr::ui::icon_button("##noise-reseed", rsr::ui::Icon::Refresh, "New random seed"))
                {
                    try
                    {
                        std::random_device random;
                        s.terrain_noise_seed = (std::uint64_t(random()) << 32) ^ random();
                    }
                    catch (...)
                    {
                        s.terrain_noise_seed ^=
                            std::uint64_t(std::chrono::steady_clock::now().time_since_epoch().count()) +
                            0x9e3779b97f4a7c15ull;
                    }
                }
            }
        }
        ImGui::EndDisabled();
    }
    const auto *mesh = selected_terrain(s);
    if (panel_ui::group("New tile"))
    {
        tool_guide("terrain_tool.add_tile", "terrain_tool.add_tile");
        std::uint32_t cells = std::uint32_t(std::max(1, s.terrain_cells));
        if (tk::count("Size (cells)", "##tile-cells", cells, .25f, 4, 128, "Cells per side"))
            s.terrain_cells = int(cells);
        double spacing = s.terrain_spacing;
        const auto spacing_tip = "Distance between terrain points. Smaller is finer.\nTile width " +
                                 std::to_string(int(std::round(cells * spacing))) + " u";
        if (tk::value("Spacing (u)", "##tile-spacing", spacing, .25, 1, std::max(1., extent * .25), "%.0f",
                      spacing_tip.c_str()))
            s.terrain_spacing = float(spacing);
        ImGui::BeginDisabled(busy);
        if (ImGui::Button("Add tile", {-1, 0}))
            add_terrain(s);
        RSR_TUT_TARGET("rebuild.create.terrain.add_tile");
        ImGui::EndDisabled();
    }
    if (mesh && panel_ui::group("Selected terrain"))
    {
        ImGui::BeginDisabled(busy);
        if (ImGui::Button("Refine", {-1, 0}))
            refine_selected_terrain(s);
        tk::tip("Split every triangle in 4 for finer sculpting. The shape stays the same.");
        double thickness = s.terrain_thickness;
        if (tk::value("Thickness (u)", "##terrain-thickness", thickness, step * .25, 1, extent, "%.0f",
                      "How deep the solid underside goes below the surface"))
            s.terrain_thickness = float(thickness);
        if (ImGui::Button("Thicken", {-1, 0}))
            thicken_selected_terrain(s);
        tk::tip("Make this surface a solid: adds an underside this far below it and walls around its open edges. "
                "Undo restores the thin surface.");
        auto &h = s.hydraulic;
        using L = HydraulicErosionLimits;
        if (tk::advanced("terrain-erosion", "Erosion"))
        {
            tk::count("Passes", "##hydraulic-passes", h.iterations, .25f, 1, L::max_iterations,
                      "More passes carve deeper channels");
            tk::value("Rain", "##hydraulic-rain", h.rainfall, .01, 0, L::max_rainfall, "%.2f", "Water added per pass");
            tk::value("Evaporation", "##hydraulic-evaporation", h.evaporation, .01, 0, 1, "%.2f",
                      "Share of water lost per pass");
            tk::value("Sediment", "##hydraulic-sediment", h.sediment_capacity, .01, L::min_sediment_capacity,
                      L::max_sediment_capacity, "%.2f", "How much soil water can carry");
            tk::value("Max change (u)", "##hydraulic-change", h.max_height_change, .5, L::min_height_change,
                      L::max_height_change, "%.0f", "Largest height change of any point");
            rsr::ui::prop_label("Seed");
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputScalar("##hydraulic-seed", ImGuiDataType_U64, &h.seed);
            tk::tip("Same seed gives the same rain");
        }
        if (ImGui::Button("Erode", {-1, 0}))
        {
            std::string error;
            auto revision = s.editor.revision();
            if (erode_selected_terrain_hydraulic(s.editor, s.hydraulic, s.hydraulic_stats, error))
            {
                if (s.editor.revision() != revision)
                {
                    changed(s);
                    s.paint_layer = 0;
                }
                s.status = "Erosion changed " + std::to_string(s.hydraulic_stats.changed_vertices) + " points.";
            }
            else
                s.status = error;
        }
        tk::tip("Simulate rain carving the selected terrain");
        ImGui::EndDisabled();
    }
    if (s.editor.selection().size() == 2 && panel_ui::group("Stitch tiles"))
    {
        if (tk::advanced("terrain-stitch", "Matching"))
        {
            tk::toggle("Match density", s.terrain_stitch.resample_boundaries,
                       "Join edges with different point spacing");
            tk::value("Tolerance (u)", "##stitch-tolerance", s.terrain_stitch.tolerance, .001, 1e-6, 16, "%.3f",
                      "Edges closer than this are joined");
        }
        ImGui::BeginDisabled(busy);
        if (ImGui::Button("Stitch", {-1, 0}))
            stitch_terrain_tiles(s);
        ImGui::EndDisabled();
        tk::tip("Join the open edges of the 2 selected tiles");
    }
    if (tk::advanced("terrain-display", "Display"))
    {
        bool options = tk::toggle("Distance detail", s.terrain_preview_lod,
                                  "Draw far terrain with fewer triangles. Display only.");
        double near_range = s.terrain_lod_distance, height_error = s.terrain_lod_options.max_height_error;
        if (tk::value("Near range (u)", "##lod-range", near_range, step, step, extent, "%.0f",
                      "Terrain closer than this stays exact"))
        {
            s.terrain_lod_distance = near_range;
            options = true;
        }
        if (tk::value("Max error (u)", "##lod-error", height_error, .05, 0, std::max(1., step), "%.2f",
                      "Largest height difference allowed far away"))
        {
            s.terrain_lod_options.max_height_error = height_error;
            options = true;
        }
        rsr::ui::prop_label("Block size");
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##lod-block", std::to_string(s.terrain_lod_options.stride).c_str()))
        {
            for (unsigned stride : {4u, 8u, 16u})
                if (ImGui::Selectable(std::to_string(stride).c_str(), s.terrain_lod_options.stride == stride))
                {
                    s.terrain_lod_options.stride = stride;
                    options = true;
                }
            ImGui::EndCombo();
        }
        tk::tip("Cells merged per far block");
        if (options)
        {
            ++s.terrain_lod_settings;
            changed(s);
        }
    }
}
void authoring_double(const char *label, const char *id, double &value, float speed, double minimum, double maximum)
{
    ImGui::TextUnformatted(label);
    ImGui::SetNextItemWidth(-1);
    ImGui::DragScalar(id, ImGuiDataType_Double, &value, speed, &minimum, &maximum, "%.2f",
                      ImGuiSliderFlags_AlwaysClamp);
}
void refresh_authoring_catalog(State &s)
{
    const auto &assets = map_authoring_catalog();
    if (s.catalog_document_revision != s.editor.revision() || s.catalog_assets_revision != assets.revision)
    {
        s.effect_catalog = authoring_effect_names(s.editor.document());
        s.model_catalog = authoring_model_names(s.editor.document());
        s.catalog_document_revision = s.editor.revision();
        s.catalog_assets_revision = assets.revision;
        s.effect_matches_dirty = s.model_matches_dirty = true;
    }
}
const std::vector<std::size_t> &authoring_matches(const std::vector<std::string> &names, const std::string &filter,
                                                  std::string &previous, std::vector<std::size_t> &matches, bool &dirty)
{
    if (dirty || previous != filter)
    {
        matches.clear();
        for (std::size_t index = 0; index < names.size(); ++index)
            if (contains_text(names[index], filter))
                matches.push_back(index);
        previous = filter;
        dirty = false;
    }
    return matches;
}
// map_editor_tool_kit.inl: included once, earlier
// Holograms: a see-through preview of what a click places, drawn where the cursor is.
void box_hologram(const State &s, Vec3 lower, Vec3 upper, ImU32 color, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    tool_kit::draw_box(s.camera, {lower, upper}, draw, origin, size, (color & 0x00ffffffu) | IM_COL32(0, 0, 0, 220),
                       (color & 0x00ffffffu) | IM_COL32(0, 0, 0, 50));
}
// A box of the given size standing on `at`, centred across its footprint.
void footprint_hologram(const State &s, Vec3 at, Vec3 extent, ImU32 color, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    box_hologram(s, {at.x - extent.x * .5, at.y - extent.y * .5, at.z},
                 {at.x + extent.x * .5, at.y + extent.y * .5, at.z + extent.z}, color, draw, origin, size);
}
// An axis-aligned box of the given size resting on the clicked surface: it touches `at` and sits on the side the
// surface faces (on a floor it stands on it, on a wall it leans against it, under a ceiling it hangs from it).
CompileBounds rest_box(Vec3 at, Vec3 normal, Vec3 extent)
{
    const Vec3 half = extent * .5;
    const double reach = std::abs(normal.x) * half.x + std::abs(normal.y) * half.y + std::abs(normal.z) * half.z;
    const Vec3 center = at + normal * reach;
    return {center - half, center + half};
}
// The work-plane point under the cursor when no surface is hit: the preferred height, else the scene's floor or top,
// whichever plane the ray reaches.
bool work_plane_point(const State &s, Vec3 ray, double preferred_z, Vec3 &at)
{
    for (double z : {preferred_z, s.geometry().low.z, s.geometry().high.z})
        if (std::isfinite(z) && tool_kit::ray_plane(s.camera.eye, ray, {0, 0, z}, {0, 0, 1}, at))
            return true;
    return false;
}
// The marker a point entity of this class gets once placed: its schema or default extent and class colour.
void entity_hologram(const State &s, const std::string &cls, Vec3 at, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    static MarkerDefaultsCache cache;
    Entity e;
    e.set_property("classname", cls);
    const auto m = marker_style(cache, e, cls, s.effects.marker_size);
    auto channel = [](double v) {
        return int(std::clamp(v, 0., 1.) * 255);
    };
    const ImU32 color = IM_COL32(channel(m.color.x), channel(m.color.y), channel(m.color.z), 255);
    box_hologram(s, at + m.mins, at + m.maxs, color, draw, origin, size);
    // Anchor ring sized in screen space so the spot stays visible at any distance.
    ImVec2 p;
    if (project(s.camera, at, origin, size, p))
    {
        const float r = ImGui::GetFontSize() * .6f;
        draw->AddCircle(p, r, color, 0, 2.f);
        draw->AddCircleFilled(p, r * .35f, color);
    }
}
// Largest useful world size for drag ranges: the loaded scene, else the camera's reach.
double tool_extent(const State &s)
{
    const auto span = s.geometry().high - s.geometry().low;
    return std::max({span.x, span.y, span.z, length(s.camera.eye) * 2, double(s.grid)});
}
bool place_editor_water(State &s)
{
    auto next = s.editor.document();
    ObjectId created{};
    std::string error;
    if (!make_water_volume(next, s.water_bounds, s.water_material, created, error) ||
        !s.editor.apply_document(std::move(next), error))
    {
        s.status = error;
        return false;
    }
    s.editor.select(created);
    changed(s);
    s.status = "Water volume added.";
    return true;
}
// The selected water volume, loaded from the selection without a separate load step.
const WaterVolumeInspection *selected_water(State &s)
{
    auto &w = s.water_edit;
    if (s.editor.selection().size() != 1)
    {
        w.loaded = false;
        return nullptr;
    }
    const auto id = s.editor.selection().front();
    if (w.loaded && (w.inspected.entity == id || w.inspected.brush == id) &&
        (w.revision == s.editor.revision() || w.dirty))
        return &w.inspected;
    WaterVolumeInspection inspected;
    std::string error;
    if (!inspect_water_volume(s.editor.document(), id, inspected, error))
    {
        w.loaded = false;
        return nullptr;
    }
    w.inspected = std::move(inspected);
    w.bounds = w.inspected.bounds;
    w.material = w.inspected.material;
    w.revision = s.editor.revision();
    w.loaded = true;
    w.dirty = false;
    return &w.inspected;
}
bool apply_water_edit(State &s)
{
    auto &w = s.water_edit;
    w.dirty = false;
    std::string error;
    if (!edit_water_volume(s.editor, w.inspected.entity, w.bounds, w.material, w.revision, error))
    {
        if (!error.empty())
        {
            s.status = error;
            w.loaded = false;
        }
        return false;
    }
    w.inspected.bounds = w.bounds;
    w.inspected.material = w.material;
    w.revision = s.editor.revision();
    changed(s);
    s.status = "Water volume updated.";
    return true;
}
void water_authoring_panel(State &s)
{
    namespace tk = tool_kit;
    const double extent = tool_extent(s), step = std::max(1., double(s.grid));
    const bool selected = selected_water(s) != nullptr;
    tk::presets("water");
    tool_guide(s);
    if (selected)
    {
        auto &w = s.water_edit;
        if (tk::material_picker("water-edit-material", "Choose water", w.material, tk::MaterialRole::Water))
            w.dirty = true;
        double surface = w.bounds.maximum.z, depth = w.bounds.maximum.z - w.bounds.minimum.z,
               width = w.bounds.maximum.x - w.bounds.minimum.x, length_y = w.bounds.maximum.y - w.bounds.minimum.y;
        if (tk::values("Surface, depth (u)", "##water-z",
                       {{"Z %.0f", &surface, step * .25, -extent, extent, "Height of the water surface"},
                        {"D %.0f", &depth, step * .25, step, extent, "Depth below the surface"}}))
        {
            w.bounds.maximum.z = surface;
            w.bounds.minimum.z = surface - depth;
            w.dirty = true;
        }
        if (tk::values("Size (u)", "##water-size",
                       {{"X %.0f", &width, step * .25, step, extent}, {"Y %.0f", &length_y, step * .25, step, extent}}))
        {
            const auto center = (w.bounds.minimum + w.bounds.maximum) * .5;
            w.bounds.minimum.x = center.x - width * .5;
            w.bounds.maximum.x = center.x + width * .5;
            w.bounds.minimum.y = center.y - length_y * .5;
            w.bounds.maximum.y = center.y + length_y * .5;
            w.dirty = true;
        }
        if (tk::advanced("water-edit", "Exact corners"))
        {
            if (tk::values("Minimum", "##water-min",
                           {{"X %.0f", &w.bounds.minimum.x, 1, -extent, extent},
                            {"Y %.0f", &w.bounds.minimum.y, 1, -extent, extent},
                            {"Z %.0f", &w.bounds.minimum.z, 1, -extent, extent}}))
                w.dirty = true;
            if (tk::values("Maximum", "##water-max",
                           {{"X %.0f", &w.bounds.maximum.x, 1, -extent, extent},
                            {"Y %.0f", &w.bounds.maximum.y, 1, -extent, extent},
                            {"Z %.0f", &w.bounds.maximum.z, 1, -extent, extent}}))
                w.dirty = true;
        }
        const bool ordered = w.bounds.minimum.x < w.bounds.maximum.x && w.bounds.minimum.y < w.bounds.maximum.y &&
                             w.bounds.minimum.z < w.bounds.maximum.z;
        if (w.dirty && ordered && !ImGui::IsAnyItemActive())
            apply_water_edit(s);
        ImGui::SeparatorText("New volumes");
    }
    tk::material_picker("water-material", "Choose water", s.water_material, tk::MaterialRole::Water);
    double depth = s.water_bounds.maximum.z - s.water_bounds.minimum.z;
    if (tk::value("Depth (u)", "##water-depth", depth, step * .25, step, extent, "%.0f", "Depth of volumes you draw"))
        s.water_bounds.maximum.z = s.water_bounds.minimum.z + depth;
    if (tk::advanced("water-new", "Exact corners"))
    {
        tk::values("Minimum", "##water-new-min",
                   {{"X %.0f", &s.water_bounds.minimum.x, 1, -extent, extent},
                    {"Y %.0f", &s.water_bounds.minimum.y, 1, -extent, extent},
                    {"Z %.0f", &s.water_bounds.minimum.z, 1, -extent, extent}});
        tk::values("Maximum", "##water-new-max",
                   {{"X %.0f", &s.water_bounds.maximum.x, 1, -extent, extent},
                    {"Y %.0f", &s.water_bounds.maximum.y, 1, -extent, extent},
                    {"Z %.0f", &s.water_bounds.maximum.z, 1, -extent, extent}});
        if (ImGui::Button("Center at camera", {-1, 0}))
        {
            auto center = (s.water_bounds.minimum + s.water_bounds.maximum) * .5;
            Vec3 target{tk::snap(s.camera.eye.x, s.grid), tk::snap(s.camera.eye.y, s.grid),
                        tk::snap(s.camera.eye.z, s.grid)};
            auto shift = target - center;
            s.water_bounds.minimum = s.water_bounds.minimum + shift;
            s.water_bounds.maximum = s.water_bounds.maximum + shift;
        }
        const bool ordered = s.water_bounds.minimum.x < s.water_bounds.maximum.x &&
                             s.water_bounds.minimum.y < s.water_bounds.maximum.y &&
                             s.water_bounds.minimum.z < s.water_bounds.maximum.z;
        ImGui::BeginDisabled(s.water_material.empty() || !ordered);
        if (ImGui::Button("Add with these bounds", {-1, 0}))
            place_editor_water(s);
        ImGui::EndDisabled();
    }
}
bool audio_ranges(State &, MapAudioPanelState &, const AudioEntitySpec &, Vec3 ray, bool hovered, ImDrawList *, ImVec2 origin,
                  ImVec2 size, ImU32 color, bool *hot); // map_audio_ranges.cpp
bool audio_viewport(State &s, bool hovered, Vec3 ray, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    namespace tk = tool_kit;
    auto &a = s.audio_panel;
    const auto *spec = find_audio_entity(a.draft.classname);
    if (!spec)
        return false;
    static tk::RadiusDrag ring;
    static tk::BoxDrag handles;
    static tk::BoxDraw drawing;
    const ImU32 color = IM_COL32(190, 140, 255, 255);
    bool hot = false;
    auto property = [&](std::string_view key) -> std::string * {
        for (auto &[k, v] : a.draft.properties)
            if (k == key)
                return &v;
        return nullptr;
    };
    auto apply = [&] {
        std::string error;
        if (edit_audio_entity(s.editor, a.inspected, a.draft, a.revision, error))
        {
            inspect_audio_entity(s.editor.document(), a.inspected, a.draft, error);
            a.revision = s.editor.revision();
            a.dirty = false;
            changed(s);
        }
        else if (!error.empty())
            s.status = error;
    };
    const bool shown = a.inspected && s.editor.selection().size() == 1 && s.editor.selection().front() == a.inspected &&
                       a.revision == s.editor.revision() && s.authoring == AuthoringMode::None;
    if (shown && spec->volume)
    {
        CompileBounds b{a.draft.minimum, a.draft.maximum};
        const bool released =
            tk::box_handles(s.camera, b, ray, hovered, s.grid, draw, origin, size, color, handles, &hot);
        a.draft.minimum = b.minimum;
        a.draft.maximum = b.maximum;
        if (released)
            apply();
    }
    else if (shown)
    {
        const bool has_radius = std::any_of(spec->fields.begin(), spec->fields.end(),
                                            [](const AudioField &f) { return f.key == "radius"; });
        if (auto *text = property("radius"); has_radius)
        {
            double radius = 0;
            if (text)
                std::from_chars(text->data(), text->data() + text->size(), radius);
            else
                for (const auto &f : spec->fields)
                    if (f.key == "radius")
                        std::from_chars(f.initial.data(), f.initial.data() + f.initial.size(), radius);
            if (radius > 0)
            {
                if (tk::radius_handle(s.camera, a.draft.origin, {0, 0, 1}, radius, ray, hovered, s.grid, draw, origin,
                                      size, color, ring, &hot))
                {
                    auto value = std::to_string(int(std::round(radius)));
                    if (text)
                        *text = value;
                    else
                        a.draft.properties.emplace_back("radius", value);
                    apply();
                }
                else if (ring.active && text)
                    *text = std::to_string(int(std::round(radius)));
            }
        }
    }
    if (shown && audio_ranges(s, a, *spec, ray, hovered && !hot, draw, origin, size, color, &hot))
        apply();
    if (!a.placing)
        return hot;
    if (!ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape))
    {
        a.placing = false;
        return true;
    }
    auto place = [&] {
        auto draft = a.draft;
        std::string error;
        ObjectId id{};
        for (auto &[k, v] : draft.properties)
            if (k == "link_guid")
                v.clear();
        if (place_audio_entity(s.editor, draft, id, error))
        {
            s.editor.select(id);
            selection_changed(s);
            a.inspected = 0;
            a.dirty = false;
            for (auto &[k, v] : a.draft.properties)
                if (k == "targetname")
                    v = "audio_" + std::to_string(s.editor.document().next_id);
            changed(s);
            s.status = "Audio entity placed.";
        }
        else
            s.status = error;
    };
    if (drawing.active)
    {
        if (tk::box_draw(s.camera, ray, false, {}, a.draft.maximum.z - a.draft.minimum.z, s.grid, draw, origin, size,
                         color, drawing, true))
        {
            a.draft.minimum = drawing.bounds.minimum;
            a.draft.maximum = drawing.bounds.maximum;
            a.draft.origin = (drawing.bounds.minimum + drawing.bounds.maximum) * .5;
            place();
        }
        return true;
    }
    if (!hovered || hot)
        return true;
    auto hit = pick_surface(s.geometry(), s.camera.eye, ray, s.camera.forward());
    if (!hit.id)
    {
        hit.normal = {0, 0, 1};
        if (!work_plane_point(s, ray, a.draft.minimum.z, hit.position))
            return true;
    }
    if (dot(hit.normal, ray) > 0)
        hit.normal = hit.normal * -1;
    const CompileBounds preview = rest_box(hit.position, hit.normal, a.draft.maximum - a.draft.minimum);
    if (spec->volume)
        box_hologram(s, preview.minimum, preview.maximum, color, draw, origin, size);
    else
        entity_hologram(s, a.draft.classname, hit.position, draw, origin, size);
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    {
        if (spec->volume)
            tk::box_draw(s.camera, ray, true, hit.position, preview.maximum.z - preview.minimum.z, s.grid, draw, origin,
                         size, color, drawing, hit.normal.z > -.5, &preview);
        else
        {
            a.draft.origin = hit.position;
            place();
        }
    }
    return true;
}
// Effects offered wherever 1 is picked: every one of the installed game, of the loaded packages and of the map. A name
// written in 2 ways is listed once, as the game spells it.
std::span<const std::string> effect_sources(const State &s)
{
    static std::vector<std::string> merged, map_names;
    static std::uint64_t document = ~0ull, catalog = ~0ull;
    static const std::string *installed = nullptr;
    static std::size_t installed_count = ~std::size_t{};
    const auto revision = map_assets_catalog_revision();
    const auto game = rsr::ui::installed_effects();
    // An edit rarely touches the effects of the map.
    const bool edited = document != s.catalog_document_revision && map_names != s.effect_catalog;
    document = s.catalog_document_revision;
    if (edited || catalog != revision || installed != game.data() || installed_count != game.size())
    {
        std::vector<std::string> names(game.begin(), game.end());
        {
            std::lock_guard lock(map_assets_mutex());
            for (const auto &entry : map_assets_catalog())
                if (entry.kind == MapAssetKind::Particle && entry.blocker.empty())
                    names.push_back(entry.name);
        }
        names.insert(names.end(), s.effect_catalog.begin(), s.effect_catalog.end());
        std::vector<std::pair<std::string, std::size_t>> order;
        order.reserve(names.size());
        for (std::size_t i = 0; i < names.size(); ++i)
            order.emplace_back(rsr::lower(names[i]), i);
        std::sort(order.begin(), order.end());
        std::vector<std::string> next; // beside the old one: its address tells the lists that it is new
        next.reserve(order.size());
        for (std::size_t i = 0; i < order.size(); ++i)
            if (!i || order[i].first != order[i - 1].first)
                next.push_back(std::move(names[order[i].second]));
        merged = std::move(next);
        map_names = s.effect_catalog;
        catalog = revision;
        installed = game.data();
        installed_count = game.size();
    }
    return merged;
}
// Water tool in the viewport: handles on the selected volume, click a volume to select it,
// drag anywhere else to draw a new one on the surface under the cursor.
void water_viewport(State &s, bool hovered, Vec3 ray, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    namespace tk = tool_kit;
    static tk::BoxDrag handles;
    static tk::BoxDraw drawing;
    const ImU32 color = IM_COL32(70, 170, 255, 255);
    bool hot = false;
    // A drawn volume needs a water material: until one is chosen, take the first water material the game data provides.
    if (s.water_material.empty())
    {
        const auto &scan = tk::scan_materials(tk::MaterialRole::Water);
        if (!scan.fits.empty() && scan.names)
            s.water_material = (*scan.names)[scan.fits.front()];
    }
    if (selected_water(s) &&
        tk::box_handles(s.camera, s.water_edit.bounds, ray, hovered, s.grid, draw, origin, size, color, handles, &hot))
        apply_water_edit(s);
    const double depth = s.water_bounds.maximum.z - s.water_bounds.minimum.z;
    // A click on existing water selects it; a drag from anywhere (water included) draws new water.
    static ObjectId click_selects{};
    if (drawing.active)
    {
        if (tk::box_draw(s.camera, ray, false, {}, depth, s.grid, draw, origin, size, color, drawing, true))
        {
            if (s.water_material.empty())
                s.status = "Choose a water material in the Water tool first.";
            else
            {
                s.water_bounds = drawing.bounds;
                place_editor_water(s);
            }
        }
        else if (!drawing.active && drawing.clicked && click_selects)
        {
            s.editor.select(click_selects);
            selection_changed(s);
        }
        if (!drawing.active)
            click_selects = {};
        return;
    }
    if (!hovered || hot)
        return;
    // Trigger boxes and entity markers are not surfaces: water rests on the real surface behind them.
    const auto hit = pick_surface(s.geometry(), s.camera.eye, ray, s.camera.forward());
    // Water pick triangles carry the water entity id; a class lookup (not a whole-document water validation every
    // frame) tells whether the cursor is over existing water.
    ObjectId water{};
    if (hit.id)
        for (const auto &e : s.editor.document().entities)
            if (e.id == hit.id)
            {
                if (rb_class_is_s3("fluid_volume", e.property("classname")))
                    water = e.id;
                break;
            }
    Vec3 start = hit.position, normal = hit.normal;
    if (!hit.id)
    {
        normal = {0, 0, 1};
        if (!work_plane_point(s, ray, s.water_bounds.minimum.z, start))
            return;
    }
    if (dot(normal, ray) > 0)
        normal = normal * -1;
    {
        Vec3 extent = s.water_bounds.maximum - s.water_bounds.minimum;
        const CompileBounds shown = rest_box(start, normal, extent);
        box_hologram(s, shown.minimum, shown.maximum, color, draw, origin, size);
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            click_selects = water;
            tk::box_draw(s.camera, ray, true, start, depth, s.grid, draw, origin, size, color, drawing,
                         normal.z > -.5, water ? nullptr : &shown);
        }
    }
}
bool brush_ring(State &s, BrushRing &ring, bool hovered, bool stroking, const PickResult &target, bool on_target,
                bool follow_normal, Vec3 ray, double &radius, double radius_max, double *strength, double strength_max,
                ImU32 color, ImDrawList *draw, ImVec2 origin, ImVec2 size, TerrainBrushShape shape)
{
    namespace tk = tool_kit;
    const bool dragging = ring.radius.active || ring.strength.active;
    if (!dragging && on_target)
    {
        bool keep = ring.valid && !stroking;
        if (keep)
        {
            const Vec3 u = std::abs(ring.normal.z) < .9 ? normalized(cross(ring.normal, {0, 0, 1}))
                                                        : normalized(cross(ring.normal, {1, 0, 0}));
            const float grab = ImGui::GetFontSize() * .8f;
            const auto mouse = ImGui::GetIO().MousePos;
            auto close_to = [&](Vec3 p) {
                ImVec2 q;
                if (!project(s.camera, p, origin, size, q))
                    return false;
                const float dx = mouse.x - q.x, dy = mouse.y - q.y;
                return dx * dx + dy * dy <= grab * grab;
            };
            Vec3 offset = target.position - ring.center;
            offset = offset - ring.normal * dot(offset, ring.normal);
            keep = length(offset) <= radius || close_to(ring.center + u * radius) ||
                   (strength && close_to(ring.center + ring.normal * (*strength)));
        }
        if (!keep)
        {
            ring.valid = true;
            ring.center = target.position;
            ring.normal = follow_normal ? normalized(target.normal) : Vec3{0, 0, 1};
        }
    }
    if (!ring.valid || (!dragging && !on_target))
        return dragging;
    if (stroking)
    {
        authoring_ring(s.camera, ring.center, ring.normal, radius, draw, origin, size, color, shape);
        return false;
    }
    bool hot_radius = false, hot_strength = false;
    tk::radius_handle(s.camera, ring.center, ring.normal, radius, ray, hovered, std::max(1e-3, double(s.grid) * .25),
                      draw, origin, size, color, ring.radius, &hot_radius, shape);
    radius = std::min(radius, radius_max);
    if (strength)
        tk::axis_handle(s.camera, ring.center, ring.normal, *strength, strength_max * 1e-3, strength_max, ray,
                        hovered && !hot_radius, draw, origin, size, color, ring.strength, &hot_strength);
    if (on_target && !hot_radius && !hot_strength)
    {
        ImVec2 p;
        if (project(s.camera, target.position, origin, size, p))
            draw->AddCircleFilled(p, ImGui::GetFontSize() * .15f, color);
    }
    return hot_radius || hot_strength;
}
// Sculpt brush ring: radius on the rim, strength as the stem height.
bool sculpt_brush_overlay(State &s, bool hovered, const PickResult &target, Vec3 ray, ImDrawList *draw, ImVec2 origin,
                          ImVec2 size)
{
    static BrushRing ring;
    const auto &terrains = s.editor.document().terrains;
    const bool on =
        hovered && !s.flying &&
        std::any_of(terrains.begin(), terrains.end(),
                    [&](const auto &t) { return t.id == target.id && t.kind == TerrainMeshKind::Surface; }) &&
        (!s.terrain_stroke || target.id == s.terrain_stroke_id);
    const double extent = tool_extent(s);
    double radius = s.terrain_stroke ? s.live_sculpt_options.radius : s.sculpt_radius, strength = s.sculpt_strength;
    const bool hot = brush_ring(s, ring, hovered, s.terrain_stroke, target, on, s.terrain_surface_normal, ray, radius,
                                extent * .5, s.terrain_stroke || s.terrain_pick_height ? nullptr : &strength,
                                extent * .5, IM_COL32(105, 236, 163, 230), draw, origin, size,
                                s.terrain_stroke ? s.live_sculpt_options.shape : s.terrain_brush_shape);
    if (!s.terrain_stroke)
    {
        s.sculpt_radius = float(radius);
        s.sculpt_strength = float(strength);
    }
    return hot;
}

// ---------------------------------------------------------------- ziplines
// Click the start and end in the viewport (the zipline is added on the 2nd click), then drag each
// endpoint's knob along the ground or its arrow up and down. Edits apply on release.
// Cylinder outline from base up by height: the post drawn when no post model is loaded.
void cylinder_hologram(const State &s, Vec3 base, double height, double radius, ImU32 color, ImDrawList *draw,
                       ImVec2 origin, ImVec2 size)
{
    constexpr int sides = 24;
    ImVec2 ring[2][sides];
    bool ok[2][sides];
    for (int k = 0; k < 2; ++k)
        for (int i = 0; i < sides; ++i)
        {
            const double a = 6.283185307179586 * i / sides;
            ok[k][i] = project(s.camera, base + Vec3{std::cos(a) * radius, std::sin(a) * radius, k * height}, origin,
                               size, ring[k][i]);
        }
    for (int k = 0; k < 2; ++k)
        for (int i = 0; i < sides; ++i)
        {
            const int j = (i + 1) % sides;
            if (ok[k][i] && ok[k][j])
                draw->AddLine(ring[k][i], ring[k][j], color, 2.f);
        }
    for (int i = 0; i < sides; i += sides / 4)
        if (ok[0][i] && ok[1][i])
            draw->AddLine(ring[0][i], ring[1][i], color, 2.f);
}
double marker_radius(const State &s, const std::string &cls)
{
    static MarkerDefaultsCache cache;
    Entity e;
    e.set_property("classname", cls);
    const auto m = marker_style(cache, e, cls, s.effects.marker_size);
    return std::max(m.maxs.x - m.mins.x, m.maxs.y - m.mins.y) * .5;
}
// Post under each zipline end: model and height come from real maps (map-harvest-presets).
double zipline_post_height()
{
    return quick_presets::zipline_data().post_height;
}
// A zipline post: the real post model once streamed, a cylinder of its height until then.
void post_hologram(const State &s, Vec3 base, double height, double radius, ImU32 color, ImDrawList *draw,
                   ImVec2 origin, ImVec2 size)
{
    Entity post;
    post.set_property("model", quick_presets::zipline_data().post_model);
    if (const auto model = placement::entity_model(post))
    {
        placement::ModelFrame frame;
        frame.origin = base;
        frame.axes = {Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}};
        if (model_hologram(s, model, frame, color, draw, origin, size))
            return;
    }
    cylinder_hologram(s, base, height, radius, color, draw, origin, size);
}
ZiplineTool &zipline_tool()
{
    static ZiplineTool t;
    return t;
}
void zipline_refresh(State &s)
{
    auto &z = s.zipline_panel;
    if (z.document_revision == s.editor.revision())
        return;
    std::string error;
    std::vector<ZiplinePair> pairs;
    z.cache_valid = inspect_zipline_pairs(s.editor.document(), pairs, error);
    z.pairs = std::move(pairs);
    z.document_revision = s.editor.revision();
    if (!z.selectedStart)
        return;
    const auto it =
        std::find_if(z.pairs.begin(), z.pairs.end(), [&](const auto &p) { return p.start == z.selectedStart; });
    if (it == z.pairs.end())
    {
        z.selectedStart = 0;
        zipline_tool().stage = 0;
    }
    else if (zipline_tool().drag < 0)
    {
        z.draft = it->draft;
        z.draft_dirty = false;
    }
}
const ZiplinePair *zipline_from_selection(const State &s)
{
    const auto &selection = s.editor.selection();
    const ZiplinePair *found = nullptr;
    for (const auto &p : s.zipline_panel.pairs)
        if (std::find(selection.begin(), selection.end(), p.start) != selection.end() ||
            std::find(selection.begin(), selection.end(), p.end) != selection.end())
        {
            if (found)
                return nullptr;
            found = &p;
        }
    return found;
}
bool zipline_commit(State &s)
{
    auto &z = s.zipline_panel;
    std::string error;
    bool ok = false;
    if (z.selectedStart)
        ok = edit_zipline(s.editor, z.selectedStart, z.draft, error);
    else
    {
        ObjectId a{}, b{};
        ok = place_zipline(s.editor, z.draft, a, b, error);
        if (ok)
        {
            z.selectedStart = a;
            const std::array<ObjectId, 2> ids{a, b};
            std::string ignored;
            if (s.editor.select_many(ids, ignored))
                selection_changed(s);
        }
    }
    z.draft_dirty = false;
    if (ok)
    {
        changed(s);
        rebuild_and_focus(s, false);
    }
    else if (!error.empty())
        s.status = error;
    return ok;
}
// Sag: the deepest drop of the rest path below the straight chord, as a parabola over every rest point.
double zipline_sag(const ZiplineDraft &d)
{
    double sag = 0;
    if (d.bends.empty()) // slack: read the hanging cable itself
    {
        const auto path = zipline_path(d);
        const Vec3 chord = d.end - d.start;
        const double flat = chord.x * chord.x + chord.y * chord.y;
        for (const auto &p : path)
            if (flat > 0)
            {
                const double t = ((p.x - d.start.x) * chord.x + (p.y - d.start.y) * chord.y) / flat;
                sag = std::max(sag, d.start.z + chord.z * t - p.z);
            }
        return sag;
    }
    const double n = double(d.bends.size() + 1);
    for (std::size_t i = 0; i < d.bends.size(); ++i)
    {
        const double t = double(i + 1) / n, w = 4 * t * (1 - t);
        if (w > 0)
            sag = std::max(sag, -d.bends[i].z / w);
    }
    return sag;
}
void set_zipline_sag(ZiplineDraft &d, double sag)
{
    if (sag <= 0)
    {
        d.bends.clear();
        d.length_scale = std::min(d.length_scale, 1.); // slack would hang again
        return;
    }
    d.bends.assign(zipline_interior_points, Vec3{});
    const double n = double(d.bends.size() + 1);
    for (std::size_t i = 0; i < d.bends.size(); ++i)
    {
        const double t = double(i + 1) / n;
        d.bends[i].z = -sag * 4 * t * (1 - t);
    }
}
void zipline_panel(State &s, bool can_edit)
{
    namespace tk = tool_kit;
    auto &z = s.zipline_panel;
    auto &t = zipline_tool();
    t.frame = ImGui::GetFrameCount();
    zipline_refresh(s);
    if (const auto *pair = zipline_from_selection(s); pair && pair->start != z.selectedStart && t.drag < 0)
    {
        z.selectedStart = pair->start;
        z.draft = pair->draft;
        z.draft_dirty = false;
        t.stage = 2;
    }
    const bool editing = z.selectedStart != 0;
    const double extent = tool_extent(s), step = std::max(1., double(s.grid));
    tk::hint(t.stage == 0   ? "Click the start point in the viewport."
             : t.stage == 1 ? "Click the end point in the viewport."
                            : "Drag the handles to shape the zipline.");
    tk::presets("zipline");
    ImGui::BeginDisabled(!can_edit);
    if (const auto &cables = quick_presets::zipline_data().cables; !cables.empty())
    {
        const float edge = tk::tile_edge();
        const int columns = tk::tile_columns(edge);
        for (std::size_t i = 0; i < cables.size(); ++i)
        {
            if (i % std::size_t(columns))
                ImGui::SameLine();
            ImGui::PushID(int(i));
            auto name = tk::leaf(cables[i]);
            if (const auto dot = name.rfind('.'); dot != std::string::npos)
                name.resize(dot);
            if (tk::material_tile("cable", cables[i], name.c_str(), z.draft.material == cables[i], edge))
            {
                z.draft.material = cables[i];
                z.draft_dirty = true;
            }
            tk::tip(cables[i].c_str());
            ImGui::PopID();
        }
    }
    if (tk::material_picker("zipline-cable", "Cable material", z.draft.material, tk::MaterialRole::Any))
        z.draft_dirty = true;
    if (inspector_pickers::path_line("zipline-cable", z.draft.material, "Type a material"))
        z.draft_dirty = true;
    double sag = zipline_sag(z.draft);
    const double span = length(z.draft.end - z.draft.start);
    if (tk::value("Sag (u)", "##zipline-sag", sag, step * .25, 0, std::max(step, span * .5), "%.0f",
                  "How far the cable hangs below a straight line"))
    {
        set_zipline_sag(z.draft, sag);
        z.draft_dirty = true;
    }
    if (tk::value("Speed", "##zipline-speed", z.draft.speed_scale, .01, .05, 10, "%.2fx", "Travel speed"))
        z.draft_dirty = true;
    if (tk::advanced("zipline-shape", "Cable"))
    {
        if (tk::value("Width", "##zipline-width", z.draft.width, .05, .1, 16, "%.1f", "Cable thickness"))
            z.draft_dirty = true;
        if (tk::value("Length scale", "##zipline-length", z.draft.length_scale, .01, .5, 2, "%.2fx",
                      "Cable length compared to the path. Above 1 the cable hangs when Sag is 0"))
            z.draft_dirty = true;
    }
    if (tk::advanced("zipline-ride", "Ride"))
    {
        if (tk::toggle("Vertical", z.draft.vertical, "Ride straight up or down"))
            z.draft_dirty = true;
        if (tk::toggle("Keep momentum", z.draft.preserve_velocity, "Riders keep their speed when they get on"))
            z.draft_dirty = true;
        if (tk::toggle("Drop to bottom", z.draft.drop_to_bottom, "Riders slide to the low end"))
            z.draft_dirty = true;
        if (tk::toggle("Push off sideways", z.draft.push_off_direction_x, "Riders leave along the start's X axis"))
            z.draft_dirty = true;
    }
    if (tk::advanced("zipline-ends", "Ends"))
    {
        if (tk::count("Detach (u)", "##zipline-detach", z.draft.detach_distance, 1, 1, 4096,
                      "Riders let go this close to the end"))
            z.draft_dirty = true;
        if (tk::count("End detach (u)", "##zipline-end-detach", z.draft.end_detach_distance, 1, 0, 4096,
                      "Same for the end point. 0 uses Detach."))
            z.draft_dirty = true;
        if (tk::values("Start", "##zipline-start",
                       {{"X %.0f", &z.draft.start.x, step * .25, -extent, extent},
                        {"Y %.0f", &z.draft.start.y, step * .25, -extent, extent},
                        {"Z %.0f", &z.draft.start.z, step * .25, -extent, extent}}))
            z.draft_dirty = true;
        if (tk::values("End", "##zipline-end",
                       {{"X %.0f", &z.draft.end.x, step * .25, -extent, extent},
                        {"Y %.0f", &z.draft.end.y, step * .25, -extent, extent},
                        {"Z %.0f", &z.draft.end.z, step * .25, -extent, extent}}))
            z.draft_dirty = true;
    }
    std::string why;
    const bool valid = validate_zipline_draft(z.draft, why);
    if (editing && z.draft_dirty && valid && t.drag < 0 && !ImGui::IsAnyItemActive())
        zipline_commit(s);
    if (!editing && t.stage == 2)
    {
        ImGui::BeginDisabled(!valid || !z.cache_valid);
        if (ImGui::Button("Add zipline", {-1, 0}))
            zipline_commit(s);
        ImGui::EndDisabled();
    }
    const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * .5f;
    if (ImGui::Button("New zipline", {half, 0}))
    {
        z.selectedStart = 0;
        t.stage = 0;
        s.editor.clear_selection();
        selection_changed(s);
    }
    tk::tip("Click 2 new points in the viewport");
    ImGui::SameLine();
    ImGui::BeginDisabled(t.stage < 2);
    if (ImGui::Button("Reverse", {-1, 0}))
    {
        std::swap(z.draft.start, z.draft.end);
        std::reverse(z.draft.bends.begin(), z.draft.bends.end());
        if (z.draft.end_detach_distance)
            std::swap(z.draft.detach_distance, z.draft.end_detach_distance);
        z.draft_dirty = true;
    }
    ImGui::EndDisabled();
    tk::tip("Swap the start and end");
    ImGui::EndDisabled();
    if (!z.pairs.empty())
    {
        ImGui::SeparatorText("Ziplines");
        std::size_t row = 0;
        for (const auto &p : z.pairs)
        {
            const auto label = "Zipline " + std::to_string(++row) + "##zipline-" + std::to_string(p.start);
            if (ImGui::Selectable(label.c_str(), p.start == z.selectedStart))
            {
                const std::array<ObjectId, 2> ids{p.start, p.end};
                std::string error;
                if (s.editor.select_many(ids, error))
                {
                    selection_changed(s);
                    rebuild_and_focus(s, true);
                }
            }
            tk::tip((std::to_string(int(std::round(length(p.draft.end - p.draft.start)))) + " u long").c_str());
        }
    }
    z.gameplay.guide = false;
}
// Jump pads, doors, loot bins and lifts: gameplay props from foundation/profiles/rebuild/gameplay-presets.json.
// Picking a type tile arms the hologram of that type's real model at once.
void traversal_panel(State &s, bool can_edit, ID3D11Device *device)
{
    auto &z = s.zipline_panel;
    z.thumbnail = [device](const std::string &model, float shown) -> void * {
        return tool_kit::model_thumbnail(device, model, shown);
    };
    z.model_field = [&s, device](std::string &model) {
        if (std::string picked; blend_paint::model_field(s, "gameplay-model", model, picked, device) && !picked.empty())
        {
            model = picked;
            return true;
        }
        return inspector_pickers::path_line("gameplay-model", model, "Model of the preset");
    };
    z.value_field = [&s, device](const std::string &owner, const std::string &classname, const std::string &key,
                                 std::string &value, bool &drawn) {
        return inspector_pickers::value_field(s, owner, classname, key, value, device, drawn);
    };
    z.armed = z.armed && placing(s);
    auto action = draw_map_zipline_gameplay_panel(s.editor, z, s.camera.eye, can_edit);
    if (action == ZiplinePanelAction::Place)
    {
        const auto draft = z.gameplay; // built around the world origin; the hologram carries it to the cursor
        z.armed = begin_staged_placement(
            s, [&draft](Editor &scratch, std::string &error) { return place_zipline_gameplay(scratch, draft, error); },
            z.gameplay.status, {});
        return;
    }
    if (action != ZiplinePanelAction::None)
    {
        changed(s);
        rebuild_and_focus(s, action == ZiplinePanelAction::Selected);
    }
}
bool zipline_viewport(State &s, bool hovered, Vec3 ray, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    namespace tk = tool_kit;
    auto &t = zipline_tool();
    t.consumed = false;
    if (t.frame < ImGui::GetFrameCount() - 1 || s.authoring != AuthoringMode::None || s.sculpt_mode ||
        s.material_paint_mode || s.flying)
    {
        t.drag = -1;
        return false;
    }
    auto &z = s.zipline_panel;
    auto &io = ImGui::GetIO();
    const ImU32 color = IM_COL32(255, 184, 81, 255);
    const Vec3 up{0, 0, 1};
    const float r = ImGui::GetFontSize() * .4f;
    const bool escape = !io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape);
    auto curve = [&](const ZiplineDraft &d) {
        ImVec2 previous{};
        bool had = false;
        for (const auto &at : zipline_path(d))
        {
            ImVec2 p;
            const bool ok = project(s.camera, at, origin, size, p);
            if (ok && had)
                draw->AddLine(previous, p, color, 2.5f);
            previous = p;
            had = ok;
        }
    };
    if (t.stage < 2)
    {
        if (escape)
        {
            t.stage = 0;
            return true;
        }
        PickResult hit;
        if (hovered)
            hit = pick_surface(s.geometry(), s.camera.eye, ray, s.camera.forward());
        const double post = zipline_post_height();
        const Vec3 lift{0, 0, post};
        if (t.stage == 1)
        {
            auto preview = z.draft;
            if (hit.id)
                preview.end = hit.position + lift;
            curve(preview);
            ImVec2 p;
            if (project(s.camera, z.draft.start, origin, size, p))
                draw->AddCircleFilled(p, r, color);
            if (post > 0)
                post_hologram(s, z.draft.start - lift, post, marker_radius(s, "zipline"), color, draw, origin, size);
        }
        if (!hit.id)
            return false;
        const char *end_class = t.stage == 0 ? "zipline" : "zipline_end";
        if (post > 0)
            post_hologram(s, hit.position, post, marker_radius(s, end_class), color, draw, origin, size);
        entity_hologram(s, end_class, hit.position + lift, draw, origin, size);
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        t.consumed = true;
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            if (t.stage == 0)
            {
                z.selectedStart = 0;
                z.draft.start = hit.position + lift;
                t.stage = 1;
                if (!s.editor.selection().empty())
                {
                    s.editor.clear_selection();
                    selection_changed(s);
                }
            }
            else
            {
                z.draft.end = hit.position + lift;
                t.stage = 2;
                std::string why;
                if (validate_zipline_draft(z.draft, why))
                {
                    zipline_commit(s);
                    // Real post models when the game packages have them; otherwise the cylinders stay as guides.
                    if (post > 0 && !quick_presets::zipline_data().post_model.empty())
                    {
                        const std::array<Vec3, 2> bases{z.draft.start - lift, z.draft.end - lift};
                        place_model_batch(s, quick_presets::zipline_data().post_model, bases);
                    }
                }
                else
                    z.draft_dirty = true;
            }
        }
        return true;
    }
    curve(z.draft);
    if (const double post = zipline_post_height(); post > 0)
        for (const Vec3 end : {z.draft.start, z.draft.end})
            post_hologram(s, end - Vec3{0, 0, post}, post, marker_radius(s, "zipline"), color, draw, origin, size);
    const auto mouse = io.MousePos;
    const float arm = ImGui::GetFontSize() * 2.5f;
    int over = -1;
    bool over_lift = false;
    auto close_to = [&](ImVec2 c) {
        const float dx = mouse.x - c.x, dy = mouse.y - c.y;
        return hovered && dx * dx + dy * dy <= r * r * 4;
    };
    auto knob = [&](ImVec2 c, bool lit, float scale) {
        const float radius = r * scale * (lit ? 1.4f : 1.f);
        draw->AddCircleFilled(c, radius, lit ? IM_COL32(255, 255, 255, 255) : color);
        draw->AddCircle(c, radius, IM_COL32(0, 0, 0, 200), 0, 1.5f);
    };
    for (int k = 0; k < 2; ++k)
    {
        const Vec3 e = k ? z.draft.end : z.draft.start;
        ImVec2 p, q;
        if (!project(s.camera, e, origin, size, p))
            continue;
        ImVec2 direction{0, -1};
        if (project(s.camera, e + up * std::max(1., double(s.grid)), origin, size, q))
        {
            const float dx = q.x - p.x, dy = q.y - p.y, l = std::sqrt(dx * dx + dy * dy);
            if (l > 1e-3f)
                direction = {dx / l, dy / l};
        }
        const ImVec2 tip{p.x + direction.x * arm, p.y + direction.y * arm};
        const bool lift_hot = (t.drag == k && t.lift) || (t.drag < 0 && close_to(tip)),
                   slide_hot = (t.drag == k && !t.lift) || (t.drag < 0 && !lift_hot && close_to(p));
        if (t.drag < 0 && over < 0 && (lift_hot || slide_hot))
        {
            over = k;
            over_lift = lift_hot;
        }
        draw->AddLine(p, tip, color, 2);
        knob(tip, lift_hot, .8f);
        knob(p, slide_hot, 1.f);
    }
    if (t.drag < 0 && over >= 0)
    {
        ImGui::SetMouseCursor(over_lift ? ImGuiMouseCursor_ResizeNS : ImGuiMouseCursor_ResizeAll);
        t.consumed = true;
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            t.drag = over;
            t.lift = over_lift;
            const Vec3 e = over ? z.draft.end : z.draft.start;
            if (t.lift)
            {
                bool ok = false;
                const auto axis = tk::closest_on_axis(e, up, s.camera.eye, ray, ok);
                t.grab = ok ? axis.z - e.z : 0;
            }
            else
            {
                const auto below = pick_surface(s.geometry(), e, up * -1., up * -1.);
                t.height = below.id ? e.z - below.position.z : 0;
            }
        }
    }
    if (t.drag >= 0)
    {
        t.consumed = true;
        Vec3 &e = t.drag ? z.draft.end : z.draft.start;
        if (t.lift)
        {
            bool ok = false;
            const auto axis = tk::closest_on_axis(e, up, s.camera.eye, ray, ok);
            if (ok)
                e.z = axis.z - t.grab;
        }
        else
        {
            const auto ground = pick_surface(s.geometry(), s.camera.eye, ray, s.camera.forward());
            Vec3 at = e;
            if (ground.id)
                at = ground.position + up * t.height;
            else if (!tk::ray_plane(s.camera.eye, ray, e, up, at))
                at = e;
            e = at;
        }
        z.draft_dirty = true;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            t.drag = -1;
            std::string why;
            if (z.selectedStart && validate_zipline_draft(z.draft, why))
                zipline_commit(s);
        }
    }
    return t.consumed;
}
struct ToolCategory
{
    const char *group;
    const char *label;
    PropTab tab = PropTab::Authoring;
    int page = 0;
    AuthoringMode mode = AuthoringMode::None;
    SI icon = SI::None;
    rsr::ui::Icon kit_icon = rsr::ui::Icon::None;
    const char *about = "";
};
constexpr int blend_page = 5;
constexpr ToolCategory tool_categories[] = {
    {"Objects", "Presets", PropTab::Authoring, brush_presets::page, AuthoringMode::None, SI::None, KI::Home,
     "Presets of brushes, models or both, shapes and buildings"},
    {"Objects", "Tool options", PropTab::Tool, 0, AuthoringMode::None, SI::Select, KI::None,
     "Options of the current edit tool"},
    {"Objects", "Game assets", PropTab::Authoring, preset_pool::page, AuthoringMode::None, SI::None, KI::Cube,
     "Props and assets from the game"},
    {"Landscape", "Terrain", PropTab::Authoring, 0, AuthoringMode::None, SI::Sculpt, KI::None,
     "Sculpt and paint the ground"},
    {"Landscape", "Vegetation", PropTab::Authoring, 0, AuthoringMode::Vegetation, SI::Prop, KI::None,
     "Paint trees, plants and rocks with a brush"},
    {"Surfaces", "Blending", PropTab::Authoring, blend_page, AuthoringMode::None, SI::None, KI::Brush,
     "Blend materials on surfaces"},
    {"Surfaces", "Decals", PropTab::Authoring, 0, AuthoringMode::Decal, SI::Decal, KI::None,
     "Stick images onto surfaces"},
    {"Environment", "Water", PropTab::Authoring, 0, AuthoringMode::Water, SI::None, KI::Water, "Draw water volumes"},
    {"Environment", "Skybox", PropTab::Authoring, 2, AuthoringMode::None, SI::Sky, KI::None, "Sky and distant scenery"},
    {"Environment", "Particles", PropTab::Authoring, 0, AuthoringMode::Particles, SI::None, KI::ReIgnite,
     "Place particle effects"},
    {"Environment", "Audio", PropTab::Authoring, 4, AuthoringMode::None, SI::None, KI::ReAudition,
     "Place sounds and soundscapes"},
    {"Gameplay", "Ziplines", PropTab::Authoring, 1, AuthoringMode::None, SI::Zipline, KI::None, "Build ziplines"},
    {"Gameplay", "NPCs", PropTab::Authoring, 3, AuthoringMode::None, SI::Gameplay, KI::None, "NPCs, paths and cover"},
    {"Gameplay", "Paths", PropTab::Authoring, path_tools::page, AuthoringMode::None, SI::None, KI::Sequence,
     "Movers, rotators and trains"},
    {"Gameplay", "Triggers", PropTab::Triggers, 0, AuthoringMode::None, SI::Box, KI::None,
     "Areas that react when touched"},
    {"Build", "NavMesh", PropTab::NavMesh, 0, AuthoringMode::None, SI::Nav, KI::None, "Where NPCs can walk"}};
const ToolCategory &current_tool_category(const State &s, PropTab tab)
{
    const auto mode = s.authoring == AuthoringMode::TerrainPaint ? AuthoringMode::None : s.authoring;
    const int page = s.material_paint_mode ? blend_page : s.authoring_page;
    for (const auto &item : tool_categories)
        if (item.tab == tab && (tab != PropTab::Authoring || (item.page == page && item.mode == mode)))
            return item;
    for (const auto &item : tool_categories)
        if (item.tab == PropTab::Authoring && item.page == 0 && item.mode == AuthoringMode::None)
            return item;
    return tool_categories[0];
}
#include "map_editor_gameplay_tools.inl"
#include "map_mover_editor.inl"
#include "map_guard_tools.inl"
#include "live_reload.inl"
#include "ai_data_editor.inl"
// Procedural fill with the Vegetation tool's models, weights and scale. Creates static props in 1 undo step.
void vegetation_fill_section(State &s)
{
    namespace tk = tool_kit;
    auto &v = s.vegetation;
    auto &fill = s.prop_scatter;
    auto &o = fill.options;
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    const auto button = [&](const char *label, SS style, bool active, float width, float height) {
        return studio_button(label, label, SI::None, style, active, width, nullptr, height);
    };
    ImGui::Spacing();
    if (std::exchange(layout_rt.scatter_request, false)) // the tool rail's Scatter row
        ImGui::SetScrollHereY(0);
    rsr::ui::section_title("Fill area");
    ImGui::PushID("vegetation-fill");
    tool_guide("scatter");
    const auto view_target = [&] { return s.camera.eye + s.camera.forward() * 256; };
    if (!s.fill_centered)
    {
        o.center = view_target();
        s.fill_centered = true;
    }

    float half = std::max(1.f, (ImGui::GetContentRegionAvail().x - gap) * .5f);
    const bool circle = o.shape == PropScatterShape::Circle;
    if (button("Rectangle", SS::Segment, !circle, half, 0))
    {
        o.shape = PropScatterShape::Rectangle;
        fill.options_changed = true;
    }
    ImGui::SameLine();
    if (button("Circle", SS::Segment, circle, half, 0))
    {
        o.shape = PropScatterShape::Circle;
        fill.options_changed = true;
    }
    const float third = std::max(1.f, (ImGui::GetContentRegionAvail().x - 2 * gap) / 3);
    const std::pair<const char *, PropScatterSurface> surfaces[] = {
        {"Any surface", PropScatterSurface::Any},
        {"Ground", PropScatterSurface::Ground},
        {"Water", PropScatterSurface::Water}};
    for (const auto &[label, surface] : surfaces)
    {
        if (surface != surfaces[0].second)
            ImGui::SameLine();
        if (button(label, SS::Segment, o.surface == surface, third, 0))
        {
            o.surface = surface;
            fill.options_changed = true;
        }
    }
    bool edited{};
    if (o.shape == PropScatterShape::Circle)
        edited |= tk::value("Radius (u)", "##fill-radius", o.radius, 4, 1, 1000000);
    else
        edited |= tk::values("Half size (u)", "##fill-size",
                             {{"W %.0f", &o.half_width, 4, 1, 1000000}, {"D %.0f", &o.half_depth, 4, 1, 1000000}});
    edited |= tk::values("Center", "##fill-center",
                         {{"X %.0f", &o.center.x, 4, -1000000, 1000000},
                          {"Y %.0f", &o.center.y, 4, -1000000, 1000000},
                          {"Z %.0f", &o.center.z, 4, -1000000, 1000000}});
    half = std::max(1.f, (ImGui::GetContentRegionAvail().x - gap) * .5f);
    if (button("Center on view", SS::Card, false, half, 0))
    {
        o.center = view_target();
        edited = true;
    }
    ImGui::SameLine();
    const bool has_selection = s.geometry().selected != 0;
    if (!has_selection)
        ImGui::BeginDisabled();
    if (button("Use selected bounds", SS::Card, false, half, 0) && has_selection)
    {
        const auto low = s.geometry().low, high = s.geometry().high;
        o.center = (low + high) * .5;
        o.half_width = std::max(1., (high.x - low.x) * .5);
        o.half_depth = std::max(1., (high.y - low.y) * .5);
        o.radius = std::max(o.half_width, o.half_depth);
        edited = true;
    }
    if (!has_selection)
        ImGui::EndDisabled();

    if (tk::advanced("vegetation-fill-advanced", "Fit to the ground"))
    {
        edited |= tk::value("Footprint (u)", "##fill-footprint", s.fill_footprint, 1, 0, 65536,
                            s.fill_footprint > 0 ? "%.0f" : "Auto",
                            "Model radius at 1x scale. 0 reads it from each model's bounds.");
        edited |= tk::toggle("Avoid overlap", o.reject_overlap);
        edited |= tk::toggle("Align to ground", o.align_to_ground);
        edited |= tk::value("Probe height (u)", "##fill-probe", o.probe_height, 4, 0, 65536,
                            "%.0f", "How far above the center the ground search starts");
        edited |= tk::value("Max drop (u)", "##fill-drop", o.max_drop, 16, .01, 131072, "%.0f",
                            "How far down the ground search reaches");
    }
    if (edited)
        fill.options_changed = true;

    // Map the tool's shared settings onto the fill; any difference makes an existing preview stale.
    const double spacing = std::max(.01, v.min_spacing);
    bool loading{};
    std::vector<PropScatterModel> palette;
    for (std::size_t i = 0; i < v.model_paths.size(); ++i)
    {
        PropScatterModel entry;
        entry.path = v.model_paths[i];
        const double weight = i < v.model_weights.size() ? v.model_weights[i] : 1.;
        entry.weight = std::clamp(weight > 0 ? weight : 1., .000001, 1000000.);
        entry.radius = s.fill_footprint;
        if (s.fill_footprint <= 0)
        {
            entry.radius = spacing * .5;
            for (const auto &old : o.palette)
                if (old.path == entry.path)
                    entry.radius = old.radius;
        }
        for (const auto &old : o.palette)
            if (old.path == entry.path)
                entry.footprint = old.footprint;
        map_assets_request_model(entry.path);
        if (const auto model = map_assets_get_model(entry.path))
        {
            if (!entry.footprint)
                entry.footprint = std::make_shared<const PropFootprint>(prop_footprint(*model));
            if (s.fill_footprint <= 0)
            {
                double extent{};
                for (int axis = 0; axis < 2; ++axis)
                    extent = std::max({extent, std::abs(double(model->bounds_min[axis])),
                                       std::abs(double(model->bounds_max[axis]))});
                entry.radius = std::clamp(extent, 0., 65536.);
            }
        }
        else
            loading |= map_assets_status(entry.path, MapAssetKind::Model).pending;
        palette.push_back(std::move(entry));
    }
    double min_yaw = v.min_yaw_degrees, max_yaw = v.max_yaw_degrees;
    if (max_yaw > 360)
    {
        min_yaw -= 360;
        max_yaw -= 360;
    }
    min_yaw = std::clamp(min_yaw, -360., 360.);
    max_yaw = std::clamp(max_yaw, min_yaw, 360.);
    const double world = ai_navigation_profile().extent;
    const double min_scale = std::max(v.min_scale, std::numeric_limits<double>::min()),
                 max_scale = std::max(v.max_scale, min_scale), density = std::max(v.density_per_10000_units2, 0.),
                 slope = std::clamp(v.max_slope_degrees, 0., 90.),
                 offset = std::clamp(v.surface_offset, -world, world);
    const double area = o.shape == PropScatterShape::Circle ? 3.14159265358979323846 * o.radius * o.radius
                                                            : 4 * o.half_width * o.half_depth;
    // The count follows from the area: by density when set, otherwise enough to fill it at the spacing.
    const double wanted = std::ceil(density > 0 ? area * density / 10000 : area / (spacing * spacing));
    const auto count = unsigned(std::clamp(wanted, 1., double(std::numeric_limits<unsigned>::max())));
    bool differs = o.palette.size() != palette.size() || o.count != count || o.min_spacing != spacing ||
                   o.density_per_10000_units2 != density || o.min_scale != min_scale || o.max_scale != max_scale ||
                   o.min_yaw != min_yaw || o.max_yaw != max_yaw || o.max_slope_degrees != slope ||
                   o.surface_offset != offset || o.seed != v.seed;
    for (std::size_t i = 0; !differs && i < palette.size(); ++i)
        differs = o.palette[i].path != palette[i].path || o.palette[i].weight != palette[i].weight ||
                  o.palette[i].radius != palette[i].radius ||
                  bool(o.palette[i].footprint) != bool(palette[i].footprint);
    if (differs)
    {
        o.palette = std::move(palette);
        o.count = count;
        o.min_spacing = spacing;
        o.density_per_10000_units2 = density;
        o.min_scale = min_scale;
        o.max_scale = max_scale;
        o.min_yaw = min_yaw;
        o.max_yaw = max_yaw;
        o.max_slope_degrees = slope;
        o.surface_offset = offset;
        o.seed = v.seed;
        fill.options_changed = true;
    }

    const bool can_edit = !(s.terrain_stroke || s.live_paint_transaction || s.material_stroke || s.authoring_drag ||
                            s.drag_axis >= 0);
    const bool has_models = !o.palette.empty();
    const bool stale = fill.options_changed || fill.preview.source_state_id != s.editor.document_state_id();
    const bool can_preview = can_edit && has_models;
    const bool can_create = can_edit && !stale && !fill.preview.placements.empty() && !s.prop_scatter_preview_pending;
    const float width = std::max(1.f, ImGui::GetContentRegionAvail().x), tall = studio_px(36);
    ImGui::Spacing();
    if (!can_preview)
        ImGui::BeginDisabled();
    if (button("Preview fill", can_preview && !can_create ? SS::Primary : SS::Card, false, width, tall) && can_preview)
        s.prop_scatter_preview_pending = true;
    if (!can_preview)
        ImGui::EndDisabled();
    if (!can_create)
        ImGui::BeginDisabled();
    const bool create =
        button("Create static props", can_create ? SS::Primary : SS::Card, false, width, tall) && can_create;
    if (!can_create)
        ImGui::EndDisabled();

    if (create)
    {
        std::string error;
        if (commit_prop_scatter(s.editor, fill.preview, error))
        {
            changed(s);
            s.status = "Static props placed. Undo removes the whole fill.";
            fill.status = s.status;
            fill.preview = {};
        }
        else
            fill.status = error;
    }

    const bool scene_current = !s.rebuild && !s.build_job && s.rendered_revision == s.editor.revision();
    if (s.prop_scatter_preview_pending && loading)
        fill.status = "Loading models...";
    else if (s.prop_scatter_preview_pending && !scene_current)
    {
        if (s.rendered_revision != s.editor.revision() && !build_in_flight(s))
            s.rebuild = true;
        update_build(s);
        fill.status = "Updating the viewport for the preview...";
    }
    else if (s.prop_scatter_preview_pending)
    {
        s.prop_scatter_preview_pending = false;
        std::unordered_set<ObjectId> excluded, models;
        for (const auto &entity : s.editor.document().entities)
        {
            if (entity.brushes.empty() && entity.property("model").empty())
                excluded.insert(entity.id);
            if (!entity.property("model").empty())
                models.insert(entity.id);
        }
        const auto water = water_volume_objects(s.editor.document());
        if (o.surface == PropScatterSurface::Ground)
            excluded.insert(water.begin(), water.end());
        auto ground = [&](Vec3 probe, Vec3 &position, Vec3 &normal) {
            const auto hit = pick_surface(s.geometry(), probe, {0, 0, -1}, {0, 0, -1}, nullptr, true, &excluded);
            if (!hit.id || (o.surface == PropScatterSurface::Water && !water.contains(hit.id)))
                return false;
            position = hit.position;
            normal = hit.normal;
            if (normal.z < 0)
                normal = normal * -1;
            return true;
        };
        std::vector<MoveSnapBounds> obstacles;
        for (const auto &b : s.geometry().object_bounds)
            if (models.contains(b.id))
                obstacles.push_back(b);
        auto allowed = [&](Vec3 p, double radius) {
            for (const auto &b : obstacles)
            {
                if (p.z >= b.maximum.z - .01 || p.z + radius < b.minimum.z)
                    continue;
                const double dx = std::max({b.minimum.x - p.x, p.x - b.maximum.x, 0.}),
                             dy = std::max({b.minimum.y - p.y, p.y - b.maximum.y, 0.});
                if (dx * dx + dy * dy < radius * radius)
                    return false;
            }
            return true;
        };
        std::string error;
        if (generate_prop_scatter(o, ground, allowed, fill.preview, error))
        {
            fill.preview.source_state_id = s.editor.document_state_id();
            fill.options_changed = false;
            fill.status = "Preview ready.";
        }
        else
            fill.status = error;
    }

    if (!has_models)
        ImGui::TextWrapped("Add at least 1 model above.");
    if (!fill.preview.placements.empty())
    {
        ImGui::Text("Preview: %zu of %zu props", fill.preview.placements.size(), fill.preview.requested);
        if (fill.options_changed || fill.preview.source_state_id != s.editor.document_state_id())
            ImGui::TextWrapped("Settings or map changed. Preview again before creating.");
        if (!fill.preview.warning.empty())
            ImGui::TextWrapped("%s", fill.preview.warning.c_str());
    }
    if (!fill.status.empty())
        ImGui::TextWrapped("%s", fill.status.c_str());
    ImGui::PopID();
}

void authoring_panel(State &s, ID3D11Device *device, bool embedded = false)
{
    namespace ui = panel_ui;
    // Blend painting has its own title row with its presets.
    const bool blend = s.material_paint_mode || s.authoring_page == blend_page;
    if (!embedded && !blend)
        rsr::ui::section_title(current_tool_category(s, PropTab::Authoring).label);
    if (blend)
    {
        material_paint_panel(s);
        return;
    }
    bool can_edit = !(s.terrain_stroke || s.live_paint_transaction || s.authoring_drag || s.drag_axis >= 0 ||
                      s.trigger_drag_axis >= 0);
    if (s.authoring_page == preset_pool::page)
    {
        preset_pool::panel(s, device, can_edit);
        return;
    }
    if (s.authoring_page == brush_presets::page)
    {
        brush_presets::panel(s, device, can_edit);
        return;
    }
    if (s.authoring_page == 4)
    {
        auto action = draw_map_audio_panel(s.editor, s.audio_panel, s.camera.eye, can_edit);
        // A picked point class places through the shared hologram (R turns, Shift keeps placing); volume classes
        // keep their drag-a-box tool in audio_viewport, since the drag defines their size.
        auto &a = s.audio_panel;
        // While its hologram is up, a changed setting goes into it.
        static std::uint64_t armed = 0;
        static std::vector<std::pair<std::string, std::string>> armed_keys;
        const bool live = armed && placing(s) && s.place.armed_serial == armed && !a.inspected;
        if (const auto *spec = find_audio_entity(a.draft.classname);
            spec && !spec->volume && (a.placing || (live && armed_keys != a.draft.properties)))
        {
            const bool fresh = std::exchange(a.placing, false);
            armed_keys = a.draft.properties;
            auto draft = a.draft; // built around the world origin; the hologram carries it to the cursor
            draft.origin = {};
            for (auto &[k, v] : draft.properties)
                if (k == "link_guid")
                    v.clear();
            const auto place = [&draft](Editor &scratch, std::string &error) {
                ObjectId id{};
                return place_audio_entity(scratch, draft, id, error);
            };
            if (!fresh)
                refresh_staged_placement(s, place, a.status);
            else if (begin_staged_placement(s, place, a.status, {}))
                armed = s.place.armed_serial;
        }
        if (action != MapAudioAction::None)
        {
            changed(s);
            rebuild_and_focus(s, action == MapAudioAction::Selected);
        }
        return;
    }
    if (s.authoring_page == 1)
    {
        zipline_panel(s, can_edit);
        return;
    }
    if (s.authoring_page == 8)
    {
        traversal_panel(s, can_edit, device);
        return;
    }
    if (s.authoring_page == 2)
    {
        skybox_wf::panel(s, device);
        return;
    }
    if (s.authoring_page == 3)
    {
        guard_tools::panel(s, can_edit);
        gameplay_tools::npc_panel(s, device, can_edit);
        if (const auto id = gameplay_tools::selected_entity(s))
            draw_ai_senses_panel(s, id);
        ai_data::panel(s, can_edit);
        return;
    }
    if (s.authoring_page == path_tools::page)
    {
        path_tools::panel(s, can_edit);
        return;
    }
    const bool terrain = s.authoring == AuthoringMode::None || s.authoring == AuthoringMode::TerrainPaint;
    ui::Accent accent(terrain ? ui::terrain : ui::surface);
    refresh_authoring_catalog(s);
    if (terrain)
    {
        terrain_panel(s);
        return;
    }
    if (s.authoring == AuthoringMode::Decal)
    {
        namespace tk = tool_kit;
        auto size_from_material = [&](bool report) {
            std::lock_guard lock(map_assets_mutex());
            map_assets_request_material(s.decal.material);
            const auto *binding = map_assets_get_material(s.decal.material);
            const bool sized = binding && decal_mapping_size(s.decal, binding->mapping_size[0],
                                                             binding->mapping_size[1], float(s.decal_scale));
            if (!sized && report)
                s.status = "Material size is not loaded yet. Try again in a moment.";
            return sized;
        };
        static bool size_pending = false;
        tk::presets("decal");
        tool_guide(s);
        if (tk::material_picker("decal-material", "Choose decal", s.decal.material, tk::MaterialRole::Decal))
            size_pending = true;
        // A depth pass material (e.g. kept from a preset) would place invisible decals: offer the visible ones.
        if (const auto owners = decal_edit::depth_pass_owners(s.decal.material); !owners.empty())
        {
            rsr::ui::hint_box("This material is only a render pass of another one, so decals placed with it are "
                              "invisible in game.");
            for (const auto &owner : owners)
                if (ImGui::Button(("Use " + tk::leaf(owner)).c_str(), {-1, 0}))
                {
                    s.decal.material = owner;
                    size_pending = true;
                }
        }
        decal_edit::depth_pass_decal_notice(s);
        tk::tip("Click a surface to place at this size, or drag on it to size the decal. Shift keeps the texture's "
                "aspect.");
        if (size_pending && size_from_material(false))
            size_pending = false;
        constexpr double most = std::numeric_limits<double>::max();
        tk::values("Size (u)", "##decal-size",
                   {{"W %.1f", &s.decal.width, 1, .001, most}, {"H %.1f", &s.decal.height, 1, .001, most}});
        tk::toggle("Repeat texture", s.decal.tile,
                   "On: a decal larger than its texture repeats the image. Off: the image spans the decal once.");
        tk::value("Rotation (deg)", "##decal-angle", s.decal.rotation_degrees, 1, -360, 360, "%.0f");
        if (tk::advanced("decal", "Fit"))
        {
            tk::value("Surface offset (u)", "##decal-offset", s.decal.surface_offset, .01, 0,
                      std::max(1., double(s.grid)), "%.2f", "Lifts the decal off the surface to avoid flicker");
            tk::value("Texture scale", "##decal-scale", s.decal_scale, .01, .001, 65536, "%.3f",
                      "Size per texture pixel used by Size from material");
            if (ImGui::Button("Size from material", {-1, 0}))
                size_from_material(true);
        }
    }
    else if (s.authoring == AuthoringMode::Vegetation)
    {
        namespace tk = tool_kit;
        const double extent = tool_extent(s);
        auto &v = s.vegetation;
        tk::presets("vegetation");
        tool_guide(s);
        tk::value("Brush radius (u)", "##vegetation-radius", v.radius, std::max(.5, double(s.grid) * .25), 1,
                  extent * .5, "%.0f", "Drag in the viewport to paint. [ and ] resize the brush.");
        tk::value("Spacing (u)", "##vegetation-spacing", v.min_spacing, .5, .1, extent * .5, "%.0f",
                  "Minimum distance between instances");
        tk::value("Density", "##vegetation-density", v.density_per_10000_units2, .1, 0, vegetation_max_density,
                  v.density_per_10000_units2 > 0 ? "%.1f" : "Auto",
                  "Instances per 100 x 100 units. 0: the brush uses the per-stroke count, fill area fills to the spacing.");
        tk::range("Scale", "##vegetation-scale", v.min_scale, v.max_scale, .01, .001, 1000, "%.2fx",
                  "Random size range");
        if (tk::advanced("vegetation", "Placement"))
        {
            tk::value("Max slope (deg)", "##vegetation-slope", v.max_slope_degrees, 1, 0, 89, "%.0f",
                      "Steeper surfaces stay empty");
            tk::range("Yaw (deg)", "##vegetation-yaw", v.min_yaw_degrees, v.max_yaw_degrees, 1, -360, 360, "%.0f",
                      "Random turn range");
            v.max_yaw_degrees = std::min(v.min_yaw_degrees + 360., v.max_yaw_degrees);
            tk::value("Max tilt (deg)", "##vegetation-tilt", v.max_tilt_degrees, 1, 0, 45, "%.0f",
                      "Random lean away from upright");
            tk::value("Surface offset (u)", "##vegetation-offset", v.surface_offset, .05,
                      -std::max(1., double(s.grid)) * 4, std::max(1., double(s.grid)) * 4, "%.2f",
                      "Positive lifts, negative buries the base");
            tk::count("Max per stroke", "##vegetation-count", v.count, 1, 1, vegetation_max_per_stroke,
                      "Upper limit for one stroke");
            rsr::ui::prop_label("Seed");
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() -
                                    ImGui::GetStyle().ItemInnerSpacing.x);
            ImGui::InputScalar("##vegetation-seed", ImGuiDataType_U64, &v.seed);
            tk::tip("Same seed gives the same placement");
            ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
            if (rsr::ui::icon_button("##vegetation-reseed", rsr::ui::Icon::Refresh, "New random seed"))
            {
                try
                {
                    std::random_device random;
                    v.seed = (std::uint64_t(random()) << 32) ^ random();
                }
                catch (...)
                {
                    v.seed ^= std::uint64_t(std::chrono::steady_clock::now().time_since_epoch().count()) +
                              0x9e3779b97f4a7c15ull;
                }
            }
            tk::search("##scatter-manual", s.manual_model, "Add a model by path, then Enter");
            if (ImGui::IsItemDeactivatedAfterEdit() && !s.manual_model.empty() &&
                std::find(v.model_paths.begin(), v.model_paths.end(), s.manual_model) == v.model_paths.end())
            {
                v.model_paths.push_back(s.manual_model);
                v.model_weights.resize(v.model_paths.size(), 1.);
            }
        }
        vegetation_fill_section(s);
        ImGui::Separator();
        tk::model_palette("vegetation-models", v.model_paths, v.model_weights, s.model_catalog, device);
    }
    else if (s.authoring == AuthoringMode::Particles)
    {
        namespace tk = tool_kit;
        tk::presets("particles");
        tool_guide(s);
        tk::value("Scale", "##particle-scale", s.particle.scale, .01, .001, 1024, "%.2fx");
        tk::toggle("Start active", s.particle.start_active, "Plays as soon as the map starts");
        if (tk::advanced("particles", "Preview"))
            draw_map_particle_preview(device, s.particle.effect_name);
        ImGui::Separator();
        tk::hint("Pick an effect, then click in the view to place it");
        tk::effect_browser("particle-effects", s.particle.effect_name, effect_sources(s), device);
    }
    else if (s.authoring == AuthoringMode::Water)
    {
        water_authoring_panel(s);
    }
}

/* True when every history record from material_revision to the current revision only changed existing entities'
   non-material properties (no brush, terrain, insert/remove or water_material change), so the material name list is
   unchanged. */
bool material_names_unaffected(const State &s)
{
    auto rev = s.material_revision;
    const auto target = s.editor.revision();
    if (rev == target)
        return true;
    for (const auto &c : s.editor.view_changes())
    {
        if (c.from != rev)
            continue;
        if (!c.entities_only || c.brushes)
            return false;
        for (const auto &k : c.keys)
            if (k == "water_material")
                return false;
        rev = c.to;
        if (rev == target)
            return true;
    }
    return false;
}
void update_material_names(State &s)
{
    if (s.material_revision != s.editor.revision() && material_names_unaffected(s))
        s.material_revision = s.editor.revision();
    if (s.material_revision != s.editor.revision())
    {
        // Parallel scan without property copies (large maps rescan on every edit); names are deduplicated and sorted as
        // before.
        const auto &entities = s.editor.document().entities;
        const std::size_t parts =
            std::clamp<std::size_t>(entities.size() / 16384, 1, std::max(1u, std::thread::hardware_concurrency()));
        std::vector<std::vector<const std::string *>> found(parts);
        parallel_ranges(parts, 1, [&](std::size_t pb, std::size_t pe) {
            for (std::size_t part = pb; part < pe; ++part)
            {
                auto &out = found[part];
                const std::string *last = nullptr;
                for (std::size_t i = entities.size() * part / parts; i < entities.size() * (part + 1) / parts; ++i)
                {
                    const auto &e = entities[i];
                    if (e.brushes.empty())
                        continue; // water volumes (and faces) are brush entities
                    if (const auto &water = entity_value(e, "water_material"); !water.empty())
                        out.push_back(&water);
                    for (const auto &brush : e.brushes)
                        for (const auto &face : brush.faces)
                            if (!last || *last != face.material)
                                out.push_back(last = &face.material);
                }
            }
        });
        std::unordered_set<std::string_view> unique;
        for (const auto &list : found)
            for (const auto *name : list)
                unique.insert(*name);
        for (const auto &terrain : s.editor.document().terrains)
            for (const auto &name : terrain.materials)
                unique.insert(name);
        std::vector<std::string_view> sorted(unique.begin(), unique.end());
        std::sort(sorted.begin(), sorted.end());
        std::vector<std::string> next(sorted.begin(), sorted.end());
        if (next != s.material_names)
            s.material_names = std::move(next);
        s.material_revision = s.editor.revision();
    }
}

void material_browser(State &s, ID3D11Device *device)
{
    update_material_names(s);
    pane_header("Materials");
    draw_map_material_browser(s.material, s.material_names, device);
    ImGui::BeginDisabled(s.editor.selection().empty());
    const bool apply_material = ImGui::Button("Apply to selection", {-1, 0});
    RSR_TUT_TARGET("rebuild.create.materials.apply");
    if (apply_material)
    {
        RSR_TUT_EVENT("rebuild.create.material_applied");
        if (s.editor.assign_material(s.material))
        {
            changed(s);
            s.status = "Material assigned to selected geometry.";
        }
    }
    ImGui::EndDisabled();
}

void reflection_panel(State &s)
{
    ImGui::Checkbox("Live reflections (GPU)", &s.effects.live_reflections);
    if (s.effects.live_reflections)
    {
        ImGui::SliderFloat("Update rate", &s.effects.live_reflection_hz, .1f, 5.f, "%.1f");
        if (ImGui::BeginCombo("Live reflection resolution",
                              std::to_string(s.effects.live_reflection_resolution).c_str()))
        {
            for (unsigned n : {64u, 128u, 256u, 512u})
                if (ImGui::Selectable(std::to_string(n).c_str(), n == s.effects.live_reflection_resolution))
                    s.effects.live_reflection_resolution = n;
            ImGui::EndCombo();
        }
        (void)0;
    }
    namespace ui = panel_ui;
    ImGui::Checkbox("Cubemap reflections", &s.effects.reflections);
    ui::label("Reflection strength");
    ImGui::SliderFloat("##reflection-strength", &s.effects.reflection_strength, 0, 2);
    ui::label("Surface roughness");
    ImGui::SliderFloat("##roughness", &s.effects.roughness, 0, 1);
    if (ui::section("Capture options", ui::view, false))
    {
        authoring_double("Capture X", "##cube-x", s.cubemap_options.position.x, 8,
                         std::numeric_limits<double>::lowest(), std::numeric_limits<double>::max());
        authoring_double("Capture Y", "##cube-y", s.cubemap_options.position.y, 8,
                         std::numeric_limits<double>::lowest(), std::numeric_limits<double>::max());
        authoring_double("Capture Z", "##cube-z", s.cubemap_options.position.z, 8,
                         std::numeric_limits<double>::lowest(), std::numeric_limits<double>::max());
        if (ImGui::Button("Use camera position", {-1, 0}))
            s.cubemap_options.position = s.camera.eye;
        ui::label("Resolution");
        if (ImGui::BeginCombo("##resolution", std::to_string(s.cubemap_options.resolution).c_str()))
        {
            for (unsigned n : {64u, 128u, 256u, 512u, 1024u})
                if (ImGui::Selectable(std::to_string(n).c_str(), s.cubemap_options.resolution == n))
                    s.cubemap_options.resolution = n;
            ImGui::EndCombo();
        }
        ui::label("Memory budget");
        int budget = int(s.cubemap_options.memory_budget / (1024 * 1024));
        if (ImGui::SliderInt("##cube-budget", &budget, 16, 512, "%d MiB"))
            s.cubemap_options.memory_budget = std::size_t(budget) * 1024 * 1024;
        ui::label("Profile");
        int profile = s.cubemap_options.profile == MapCubemapProfile::ApexSeason3 ? 0 : 1;
        if (ImGui::Combo("##cube-profile", &profile, "Apex Season 3\0Titanfall 2\0"))
            s.cubemap_options.profile = profile ? MapCubemapProfile::Titanfall2 : MapCubemapProfile::ApexSeason3;
    }
    if (s.cubemap)
    {
        const auto &status = s.cubemap->status();
        if (status.busy)
        {
            ImGui::ProgressBar(float(status.completed_faces) / 6, {-1, 0});
            if (ImGui::Button("Cancel capture", {-1, 0}))
                s.cubemap->cancel();
        }
        else if (ui::action("Capture cubemap", ui::view))
        {
            std::string error;
            if (!s.cubemap->begin(s.cubemap_options, s.geometry_generation, error))
                s.status = error;
        }
        if (!status.message.empty())
            ImGui::TextWrapped("%s", status.message.c_str());
        if (ui::section("Export capture", ui::view, false))
        {
            ui::label("DDS output path");
            ImGui::InputText("##cubemap-output", &s.cubemap_path);
            ImGui::BeginDisabled(!status.ready || status.busy);
            if (ui::action("Export DDS + metadata", ui::view))
            {
                std::string error;
                if (s.cubemap->export_dds(std::filesystem::path(s.cubemap_path), error))
                    s.status = "HDR cubemap DDS and metadata exported.";
                else
                    s.status = error;
            }
            ImGui::EndDisabled();
            ImGui::TextWrapped("Preview capture only; native package export is unverified.");
        }
    }
}
void view_panel(State &s, ID3D11Device *device)
{
    namespace ui = panel_ui;
    ui::Accent accent(ui::view);
    // Plain collapsible sections; each remembers its open state through ImGui's tree storage.
    const auto open = [](const char *name, bool default_open = false) {
        ImGui::PushStyleColor(ImGuiCol_Text, ui::view);
        const bool result = ImGui::CollapsingHeader(name, default_open ? ImGuiTreeNodeFlags_DefaultOpen : 0);
        ImGui::PopStyleColor();
        return result;
    };
    if (open("Lights", true))
        quick_lighting::draw(s);
    if (open("Performance"))
    {
        ImGui::Checkbox("Frustum culling", &s.effects.culling);
        ImGui::Checkbox("GPU occlusion culling", &s.effects.occlusion);
        ui::label("Render distance", "How far the view draws, in world units");
        ImGui::SliderFloat("##render-distance", &s.effects.render_distance, 256, view_distance_max(s), "%.0f",
                           ImGuiSliderFlags_Logarithmic);
        ui::label("Prop cull size", "Hide props smaller than this many pixels");
        ImGui::SliderFloat("##prop-min-pixels", &s.effects.prop_min_pixels, 0, 64, "%.1f");
        ui::label("Prop distance", "0 uses the render distance");
        ImGui::SliderFloat("##prop-distance", &s.effects.prop_distance, 0, view_distance_max(s), "%.0f",
                           ImGuiSliderFlags_Logarithmic);
        ui::label("Preview resolution");
        ImGui::SliderFloat("##render-scale", &s.effects.render_scale, .5f, 1.f, "%.2fx");
        ImGui::Checkbox("Prop fade distances", &s.effects.prop_fade);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Hide static props beyond their in-game fade distance, as the game does");
        if (s.effects.prop_fade)
        {
            ui::label("Prop budget", "Most static props drawn; 0 is unlimited");
            ImGui::SliderFloat("##prop-budget", &s.effects.prop_budget, 0,
                               (std::max)(s.effects.prop_budget, float(s.geometry().props.size())), "%.0f");
        }
        ImGui::Checkbox("Automatic model LOD", &s.effects.model_lod);
        if (s.effects.model_lod)
        {
            ui::label("LOD threshold", "Screen size in pixels where models switch detail");
            ImGui::SliderFloat("##lod-pixels", &s.effects.lod_pixels, 64, 1024, "%.0f");
            ui::label("Model LOD bias");
            ImGui::SliderFloat("##lod-bias", &s.effects.lod_bias, -2, 3, "%.0f");
            s.effects.lod_bias = std::round(s.effects.lod_bias);
        }
        ui::label("Texture mip bias");
        ImGui::SliderFloat("##mip-bias", &s.effects.mip_bias, -1, 4, "%.1f");
        ui::label("Anisotropic filtering");
        int anisotropy = int(s.effects.anisotropy);
        if (ImGui::SliderInt("##anisotropy", &anisotropy, 1, 16, "%dx"))
            s.effects.anisotropy = unsigned(anisotropy);
        ui::label("Triangle budget", "Most model triangles drawn; 0 draws all");
        int model_budget = int(s.effects.model_triangle_budget);
        if (ImGui::InputInt("##model-triangle-budget", &model_budget, 100000, 500000))
        {
            s.effects.model_triangle_budget = unsigned(std::max(model_budget, 0));
            ++s.model_budget_generation;
            changed(s);
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                "Default0 shows all available models. A finite limit prioritizes selected and nearby models; omitted "
                "instances remain selectable model-sized bounds. GPU frustum/occlusion/LOD remain active in either "
                "mode.");
        if (s.effects.model_triangle_budget)
        {
            if (ImGui::Button("Refresh model priority at this view", {-1, 0}))
            {
                ++s.model_budget_generation;
                changed(s);
            }
        }
        auto particles = map_particle_efficiency();
        if (ImGui::Checkbox("Efficient particle previews", &particles.enabled) |
            ImGui::Checkbox("Sleep hidden particle previews", &particles.sleep_hidden))
            set_map_particle_efficiency(particles);
        ui::label("Background FX rate");
        if (ImGui::SliderFloat("##background-fx-rate", &particles.throttled_hz, 1, 30, "%.0f"))
            set_map_particle_efficiency(particles);
    }
    if (open("Visibility"))
    {
        bool world_only = s.effects.hide_props && s.hide_point_markers && s.hide_decals;
        if (ImGui::Checkbox("World only", &world_only))
        {
            s.effects.hide_props = s.hide_point_markers = s.hide_decals = world_only;
            changed(s);
        }
        ImGui::Checkbox("Hide props", &s.effects.hide_props);
        if (ImGui::Checkbox("Hide markers", &s.hide_point_markers))
            changed(s);
        ImGui::Checkbox("Marker labels", &s.show_marker_labels);
        if (ImGui::Checkbox("Hide decals", &s.hide_decals))
            changed(s);
        if (ImGui::Checkbox("Hide triggers", &s.hide_triggers))
            changed(s);
        if (const auto world = std::ranges::find_if(s.editor.document().entities,
                                                    [](const Entity &e) {
                                                        return rb_is_world_class_s3(e.property("classname"));
                                                    });
            world != s.editor.document().entities.end())
        {
            bool shown = world->property(map_scripts::show_volumes_key) == "1";
            const auto id = world->id;
            if (ImGui::Checkbox("Show volumes in game", &shown))
            {
                s.editor.set_entity_property(id, std::string(map_scripts::show_volumes_key), shown ? "1" : "0");
                changed(s);
            }
            ImGui::SetItemTooltip("Draws every trigger, fog, water and sound volume in game with its name.\n"
                                  "Needs sv_cheats 1 and enable_debug_overlays 1.\n"
                                  "The names also need enable_debug_text_overlays 1.");
            bool ai = world->property(map_scripts::show_ai_key) == "1";
            if (ImGui::Checkbox("Show NPC navigation in game", &ai))
            {
                s.editor.set_entity_property(id, std::string(map_scripts::show_ai_key), ai ? "1" : "0");
                changed(s);
            }
            ImGui::SetItemTooltip("Draws the NavMesh, AI nodes and jumps near you, and each NPC's state, schedule, goal "
                                  "and path.\nNeeds sv_cheats 1 and enable_debug_overlays 1 on the host.\n"
                                  "The texts also need enable_debug_text_overlays 1.");
            bool needs = world->property(map_scripts::show_requirements_key) != "0";
            if (ImGui::Checkbox("Show requirements in game", &needs))
            {
                s.editor.set_entity_property(id, std::string(map_scripts::show_requirements_key), needs ? "1" : "0");
                changed(s);
            }
            ImGui::SetItemTooltip("Puts a label at the player start with the plugins, mods, models and settings\n"
                                  "this map needs. Maps that only need R5SDK get no label.");
        }
        ui::label("Hide classes", "Comma-separated classname prefixes");
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##hidden-prefixes", "e.g. info_node, ambient_", &s.hidden_prefixes);
        if (ImGui::IsItemDeactivatedAfterEdit())
            changed(s);
        ui::label("Default marker size");
        ImGui::SliderFloat("##marker-size", &s.effects.marker_size, 1, 256, "%.0f", ImGuiSliderFlags_Logarithmic);
        if (ImGui::IsItemDeactivatedAfterEdit())
            changed(s);
        ui::label("Marker distance", "0 is unlimited");
        ImGui::SliderFloat("##marker-distance", &s.effects.marker_distance, 0, 65536, "%.0f",
                           ImGuiSliderFlags_Logarithmic);
        if (ImGui::IsItemDeactivatedAfterEdit())
            changed(s);
    }
    if (open("Display"))
    {
        if (ImGui::Checkbox("Background grid", &s.show_grid))
            changed(s);
        if (ImGui::Checkbox("Sky planes", &s.show_import_sky_planes))
            changed(s);
        ImGui::Checkbox("Grid on geometry", &s.effects.surface_grid);
        if (ImGui::Checkbox("Wireframe", &s.wire))
            changed(s);
        {
            const bool taa_env_off = rsr::env_setting("RSR_TAA") && rsr::env_setting("RSR_TAA")[0] == '0';
            ImGui::BeginDisabled(taa_env_off);
            ImGui::Checkbox("Temporal AA", &s.effects.temporal_aa);
            ImGui::EndDisabled();
            ImGui::BeginDisabled(taa_env_off || !s.effects.temporal_aa);
            ui::label("TAA sharpening");
            ImGui::SliderFloat("##taa-sharpness", &s.effects.taa_sharpness, 0, 1, "%.2f");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Contrast-adaptive sharpening after the temporal resolve (0 = off)");
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip(
                    "Accumulates jittered frames: smooths alpha-tested foliage, thin geometry and specular "
                    "shimmer.\nReplaces MSAA while enabled. RSR_TAA=0 forces it off.");
            const bool taa_on = s.canvas && s.canvas->temporal_active();
            ImGui::BeginDisabled(taa_on);
            ImGui::Checkbox("Smooth edges (MSAA)", &s.effects.antialias);
            ImGui::EndDisabled();
            if (taa_env_off)
                ImGui::TextDisabled("Temporal AA disabled by RSR_TAA=0");
            else if (s.canvas && s.effects.temporal_aa && !s.canvas->temporal_error().empty())
                ImGui::TextDisabled("Temporal AA unavailable: %s", s.canvas->temporal_error().c_str());
        }
        ui::label("Grid spacing");
        if (ImGui::BeginCombo("##grid-size", std::to_string(int(s.grid)).c_str()))
        {
            for (float n : {1.f, 2.f, 4.f, 8.f, 16.f, 32.f, 64.f, 128.f})
                if (ImGui::Selectable(std::to_string(int(n)).c_str(), s.grid == n))
                {
                    s.grid = n;
                    changed(s);
                }
            ImGui::EndCombo();
        }
    }
    if (open("Shading", true))
    {
        ImGui::Checkbox("Lighting only", &s.effects.lighting_only);
        ImGui::Checkbox("Albedo only", &s.effects.albedo_only);
        ImGui::Checkbox("Game shaders (native)", &s.effects.native_shaders);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Run each material's original Apex pixel shader unchanged");
        ImGui::Checkbox("3D skybox", &s.effects.projected_sky);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                "Draw props at the sky_camera origin (vistas) as the projected 3D skybox behind the world");
        if (s.effects.native_shaders)
        {
            ImGui::Indent();
            ImGui::Checkbox("Prop light probes", &s.effects.probe_lighting);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Per-prop baked light-probe lighting (CBufModelInstance) for game-shaded props");
            ImGui::Checkbox("Vertex displacement", &s.effects.vertex_displacement);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Animate foliage/cloth with each material's game vertex displacement");
            ImGui::Checkbox("Fog", &s.effects.fog);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(
                    "Game height fog from env_fog_controller (world) and sky_camera (3D skybox), applied by the game "
                    "shaders");
            ImGui::Unindent();
        }
        ImGui::Checkbox("Point and spot preview", &s.effects.point_lights);
        if (s.effects.point_lights)
        {
            const auto total = s.geometry().lights.size();
            if (total > viewport_light_limit)
                ImGui::TextDisabled("%u nearest of %zu lights (selected first)", viewport_light_limit, total);
            else
                ImGui::TextDisabled("%zu local lights", total);
        }
        if (!s.geometry().lightmap_path.empty())
        {
            ImGui::Checkbox("Baked lightmaps", &s.effects.lightmaps);
            if (s.effects.lightmaps)
            {
                ui::label("Lightmap brightness");
                ImGui::SliderFloat("##lightmap-brightness", &s.effects.lightmap_scale, 1.f, 64.f, "%.1f",
                                   ImGuiSliderFlags_Logarithmic);
            }
        }
        if (const auto &map_light = s.geometry().map_light; map_light.valid)
        {
            ImGui::Checkbox("Map lighting (light_environment)", &s.effects.map_lighting);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s\nOff: editor default studio lighting.", map_light.summary.c_str());
            if (s.effects.map_lighting)
            {
                ImGui::Checkbox("Map sun shadows", &s.effects.map_sun_shadows);
                ImGui::Checkbox("Vertex colour tint", &s.effects.vertex_tint);
                ui::label("Map exposure");
                ImGui::SliderFloat("##map-exposure", &s.effects.map_exposure, .1f, 4.f, "%.2f",
                                   ImGuiSliderFlags_Logarithmic);
            }
        }
        ImGui::Checkbox("Live sunlight shadows (GPU)", &s.effects.studio_shadows);
        if (s.effects.studio_shadows)
        {
            int resolution = int(s.effects.shadow_resolution);
            ui::label("Shadow resolution");
            if (ImGui::SliderInt("##shadow-resolution", &resolution, 256, 4096, "%d px"))
                s.effects.shadow_resolution =
                    1u << unsigned(std::clamp(int(std::round(std::log2(double(resolution)))), 8, 12));
            ui::label("Shadow updates per second");
            ImGui::SliderFloat("##shadow-updates", &s.effects.shadow_update_hz, 1, 120, "%.0f");
            ui::label("Shadow range", "Half-range in world units");
            ImGui::SliderFloat("##studio-shadow-range", &s.effects.shadow_extent, 128, 8192, "%.0f");
            (void)0;
            if (s.canvas)
            {
                if (auto *shadow = s.canvas->studio_shadow_status())
                    ImGui::TextDisabled("%u px  %zu casters  %s", shadow->resolution, shadow->draw_calls,
                                        shadow->cache_hit ? "cached" : "updated");
                if (!s.canvas->studio_shadow_error().empty())
                    ImGui::TextWrapped("Shadows unavailable: %s", s.canvas->studio_shadow_error().c_str());
            }
        }
        ImGui::Checkbox("Light influence guides", &s.light_guides);
        if (s.light_guides)
        {
            ImGui::Checkbox("Selected lights only", &s.light_guides_selected_only);
            ui::label("Guide contribution threshold");
            ImGui::SliderFloat("##light-guide-threshold", &s.light_guide_threshold, .01f, .25f, "%.2f");
            (void)0;
        }
        ImGui::Checkbox("Show reflection capture point", &s.reflection_capture_guide);
        ImGui::Checkbox("Bloom", &s.effects.bloom);
        if (s.effects.bloom)
        {
            ui::label("Bloom intensity");
            ImGui::SliderFloat("##bloom-intensity", &s.effects.bloom_strength, 0, 1);
            ui::label("Brightness threshold");
            ImGui::SliderFloat("##bloom-threshold", &s.effects.bloom_threshold, .1f, 8);
        }
    }
    if (open("Reflections"))
        reflection_panel(s);
    if (open("Baked lighting"))
    {
        draw_map_baked_preview_panel(device, s.baked_preview);
        draw_map_baked_scene_panel(device, s.baked_scene,
                                   !(s.terrain_stroke || s.live_paint_transaction || s.authoring_drag ||
                                     s.drag_axis >= 0 || s.trigger_drag_axis >= 0 || s.flying));
    }
    if (open("Camera"))
    {
        ui::label("Fly speed");
        ImGui::DragFloat("##fly-speed", &s.speed, 10, 16, 32768, "%.0f", ImGuiSliderFlags_Logarithmic);
        RSR_TUT_FLOAT("rebuild.editor.camera.speed", &s.speed);
        ui::label("Boost", "Fly speed multiplier while boosting");
        ImGui::SliderFloat("##fly-boost", &s.effects.fly_boost, 1, 16, "%.1fx");
        ui::label("Rotate snap step (degrees)");
        ImGui::SliderFloat("##rotate-snap", &s.effects.rotate_snap_degrees, 0, 90, "%.0f");
        ui::label("New brush size");
        ImGui::DragFloat("##brush-size", &s.cube, 16, 16, 8192, "%.0f units");
        ImGui::TextWrapped(
            "Hold RMB + WASD to fly. Q up / E down. Shift boosts. F frames selection, Home frames the whole map.");
    }
    if (open("Text"))
    {
        text_settings();
    }
    if ((!s.geometry().asset_warnings.empty() || s.geometry().omitted_lights || s.geometry().invalid_lights) &&
        ui::section("Preview diagnostics", ui::build, false))
    {
        if (s.geometry().omitted_lights)
            ImGui::TextWrapped("%zu lights exceed the viewport limit.", s.geometry().omitted_lights);
        if (s.geometry().invalid_lights)
            ImGui::TextWrapped("%zu invalid light definitions ignored.", s.geometry().invalid_lights);
        for (const auto &warning : s.geometry().asset_warnings)
            ImGui::TextWrapped("%s", warning.c_str());
    }
}

// A model entity as the placement settings make it (static or dynamic prop, sky scale), at a world position.
// Place in skybox: a model's world origin moves into the sky and gains the sky scale.
void sky_place(State &s, Entity &e)
{
    Vec3 o;
    std::string scale(e.property("modelscale")); // the scale you set; placement multiplies in the sky scale
    if (e.property("model").empty() || !placement::read3(e.property("origin"), o) || !skybox_wf::placement(s, o, scale))
        return;
    e.move([&](Vec3 q) {
        std::string unused(e.property("modelscale"));
        skybox_wf::placement(s, q, unused);
        return q;
    });
    e.set_property("modelscale", scale);
}
Entity model_entity(State &s, std::string_view model, Vec3 position, bool sky)
{
    Entity entity;
    entity.set_property("classname",
                        !s.place_class.empty()
                            ? s.place_class
                            : std::string(rb_class_of_kind_s3(s.place_static_props ? "static_prop" : "dynamic_prop")));
    apply_placement_keys(entity);
    // The Models pane settings: only keys the user set.
    for (const auto &[key, value] : s.place_settings.properties)
        if (!value.empty())
            entity.set_property(key, value);
    entity.set_property("model", std::string(model));
    entity.set_property("origin", placement::text3(position));
    if (sky)
        sky_place(s, entity);
    return entity;
}
// Models through the standard hologram; the sky mapping happens where they land.
void place_models(State &s, std::vector<Entity> entities)
{
    begin_placement(s, {}, std::move(entities));
    s.place.finish = [&s](std::vector<Brush> &, std::vector<Entity> &world, const std::function<Vec3(Vec3)> &) {
        for (auto &e : world)
            sky_place(s, e);
    };
}
bool place_model_batch(State &s, std::string_view model, std::span<const Vec3> positions)
{
    if (positions.empty())
    {
        s.status = "No place was given for the model.";
        return false;
    }
    if (model.empty() || model.size() > 4095 || model.find(char(0)) != std::string_view::npos ||
        std::any_of(model.begin(), model.end(), [](unsigned char c) { return c < 32; }))
    {
        s.status = "Invalid model placement path.";
        return false;
    }
    for (auto position : positions)
        for (double value : {position.x, position.y, position.z})
            if (!std::isfinite(value))
            {
                s.status = "Model placement has non-finite coordinates.";
                return false;
            }
    auto document = s.editor.document();
    if (document.next_id > max_object_id || positions.size() > max_next_id - document.next_id)
    {
        s.status = "Object ID limit reached.";
        return false;
    }
    std::vector<ObjectId> ids;
    for (auto position : positions)
    {
        auto entity = model_entity(s, model, position, true);
        entity.id = document.next_id++;
        ids.push_back(entity.id);
        document.entities.push_back(std::move(entity));
    }
    std::string error;
    if (!s.editor.apply_document(std::move(document), error))
    {
        s.status = error;
        return false;
    }
    if (!s.editor.select_many(ids, error))
    {
        s.status = error;
        return false;
    }
    changed(s);
    s.status = "Placed model: " + std::string(model);
    return true;
}
bool place_preview_model(State &s, std::string_view model, Vec3 position)
{
    return place_model_batch(s, model, std::span<const Vec3>(&position, 1));
}
void model_place_settings(State &s, ID3D11Device *device);
// The Models pane in 2 parts: its source and placement settings, then the pick list (model grid or map RPak pool).
// model_browser puts the settings above the list in 1 scrolling region (scroll_pane); the Place panel adds its tools.
void model_browser_settings(State &s, ID3D11Device *device)
{
    pane_header("Models");
    auto &pool = s.presets.browse_maps;
    if (ImGui::RadioButton("Loaded", !pool))
    {
        pool = false;
    }
    ImGui::SameLine();
    if (ImGui::RadioButton("Map RPaks", pool))
        pool = true;
    ImGui::BeginDisabled(universal_map_packages_pending());
    if (ImGui::Button("Open RPak...", {-1, 0}))
    {
        std::vector<wchar_t> paths(65536);
        OPENFILENAMEW dialog{sizeof(dialog)};
        dialog.lpstrFilter = L"Model packages (*.rpak)\0*.rpak\0\0";
        dialog.lpstrFile = paths.data();
        dialog.nMaxFile = DWORD(paths.size());
        dialog.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_ALLOWMULTISELECT | OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST;
        if (rsr::dialogs::open_file(&dialog))
        {
            std::vector<std::string> files;
            auto root = std::filesystem::path(paths.data());
            auto *name = paths.data() + wcslen(paths.data()) + 1;
            if (!*name)
                files.push_back(path_text(root, false));
            else
                while (*name)
                {
                    files.push_back(path_text(root / name, false));
                    name += wcslen(name) + 1;
                }
            universal_add_map_providers(std::move(files));
            pool = false;
        }
    }
    ImGui::EndDisabled();
    model_place_settings(s, device);
}
void model_browser_list(State &s, ID3D11Device *device)
{
    if (s.presets.browse_maps)
    {
        const bool can_edit = !(s.terrain_stroke || s.live_paint_transaction || s.authoring_drag || s.material_stroke ||
                                s.drag_axis >= 0 || s.trigger_drag_axis >= 0);
        preset_pool::panel(s, device, can_edit, true);
        return;
    }
    if (auto name = draw_map_model_browser(device, &s.status))
        place_models(s, {model_entity(s, *name, {}, false)});
}
void model_browser(State &s, ID3D11Device *device)
{
    scroll_pane(
        "models", [&] { model_browser_settings(s, device); }, [&] { model_browser_list(s, device); });
}
void use_browser_asset(State &s, const MapAssetSelection &asset, const PickResult *target /* = nullptr */)
{
    if (s.terrain_stroke || s.live_paint_transaction || s.authoring_drag || s.drag_axis >= 0)
    {
        s.status = "Finish the current edit before placing an asset.";
        return;
    }
    const auto &path = asset.authoring_path;
    std::string error;
    ObjectId id{};
    bool committed = false;
    if (asset.kind == MapBrowserAssetKind::Model)
    {
        if (target)
            place_preview_model(s, path, target->position);
        else
            place_models(s, {model_entity(s, path, {}, false)});
        return;
    }
    if (asset.kind == MapBrowserAssetKind::Particle)
    {
        s.particle.effect_name = path;
        activate_authoring(s, AuthoringMode::Particles);
        if (target)
        {
            if (!target->id)
            {
                s.status = "Drop a particle onto a world surface.";
                return;
            }
            committed = redo_box::particle(s, target->position + target->normal * .25, id, error);
        }
        else
        {
            s.status = "Particle selected. Click a surface to place its emitter.";
            return;
        }
    }
    else if (asset.kind == MapBrowserAssetKind::Decal)
    {
        s.decal.material = path;
        activate_authoring(s, AuthoringMode::Decal);
        if (target)
        {
            if (!target->id)
            {
                s.status = "Drop a decal onto a world surface.";
                return;
            }
            s.authoring_normal = target->normal;
            committed = commit_viewport_decal(s, target->position, id, error);
        }
        else
        {
            s.status = "Decal material selected. Click a surface to place it; native shader compatibility requires "
                       "validation.";
            return;
        }
    }
    else
    {
        s.material = path;
        if (!target)
        {
            s.status = "Material selected. Paint a face or apply it to selected geometry.";
            return;
        }
        if (!target->brush_face())
        {
            s.status = "Drop materials onto a brush face. Use the Surface pane for other geometry.";
            return;
        }
        committed = s.editor.assign_face_material({target->id, target->face_index}, path, s.editor.revision(), error);
    }
    if (committed)
    {
        if (id)
            s.editor.select(id);
        changed(s);
        s.status = "Asset applied: " + path;
    }
    else
        s.status = error.empty() ? "The target already uses this material." : error;
}
void unified_asset_browser(State &s, ID3D11Device *device)
{
    pane_header("Assets");
    model_picker::remember_place_class(s); // the user's last placement class, kept across sessions
    model_placement_control(s);
    update_material_names(s);
    if (auto asset = draw_map_asset_browser(device, s.material_names))
        use_browser_asset(s, *asset);
}
bool position_trigger_preview(State &s)
{
    auto &draft = s.trigger_designer.draft;
    std::string error;
    if (!validate_trigger_draft(draft, error))
    {
        s.trigger_designer.status = error;
        return false;
    }
    auto hit = pick_surface(s.geometry(), s.camera.eye, s.camera.forward(), s.camera.forward());
    Vec3 target = hit.id ? hit.position : s.camera.eye + s.camera.forward() * 256;
    double grid = std::max(1., double(s.grid));
    target = {std::round(target.x / grid) * grid, std::round(target.y / grid) * grid,
              std::round(target.z / grid) * grid};
    auto size = draft.maximum - draft.minimum;
    auto next = draft;
    next.minimum = target - Vec3{size.x * .5, size.y * .5, 0};
    next.maximum = next.minimum + size;
    if (!validate_trigger_draft(next, error))
    {
        s.trigger_designer.status = "Cannot position preview: " + error;
        return false;
    }
    draft = std::move(next);
    s.trigger_designer.dirty = true;
    s.trigger_preview = true;
    s.trigger_designer.status = "Preview positioned at view target. Move the arrows, then click Add trigger to map.";
    return true;
}
// Triggers tool: schema trigger types as tiles, volumes drawn and resized in the viewport, outputs picked by clicking
// targets.
void trigger_designer_panel(State &s)
{
    const bool busy = s.terrain_stroke || s.live_paint_transaction || s.authoring_drag || s.drag_axis >= 0 ||
                      s.trigger_drag_axis >= 0;
    gameplay_tools::trigger_panel(s, !busy);
}
void right_column(State &s, ID3D11Device *device)
{
    // Keep every inspector discoverable in the shared pane, even when narrow.
    auto &selected = s.active_right_tab;
    if (s.right_tab >= 0 && s.right_tab < 9)
        selected = s.right_tab;
    selected = std::clamp(selected, 0, 8);
    s.right_tab = -1;
    const char *labels[] = {"Materials", "Surface", "Authoring", "Build",   "3D View Settings",
                            "NavMesh",   "Models",  "Assets",    "Triggers"};
    const int order[] = {7, 0, 6, 8, 1, 2, 3, 5, 4};
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {8, 5});
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.f);
    const float available = std::max(1.f, ImGui::GetContentRegionAvail().x);
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    float used = 0;
    for (int tab : order)
    {
        float width = std::min(available, ImGui::CalcTextSize(labels[tab]).x + 16);
        if (used > 0 && used + gap + width <= available)
        {
            ImGui::SameLine();
            used += gap;
        }
        else
            used = 0;
        bool active = selected == tab;
        const ImVec4 colors[] = {panel_ui::surface, panel_ui::surface, panel_ui::terrain,
                                 panel_ui::build,   panel_ui::view,    panel_ui::nav,
                                 panel_ui::surface, panel_ui::surface, panel_ui::build};
        const auto color = colors[tab];
        ImGui::PushStyleColor(ImGuiCol_Button, panel_ui::shade(color, active ? .35f : .10f));
        ImGui::PushStyleColor(ImGuiCol_Border, panel_ui::shade(color, active ? 1.f : .50f));
        if (ImGui::Button(labels[tab], {width, 0}))
        {
            selected = tab;
            if (tab == 8)
                activate_authoring(s, AuthoringMode::None);
        }
        ImGui::PopStyleColor(2);
        used += width;
    }
    ImGui::PopStyleVar(2);
    ImGui::Separator();
    ImGui::PushID(selected);
    if (ImGui::BeginChild("map-right-scroll", {0, 0}, false))
        switch (selected)
        {
        case 0:
            material_browser(s, device);
            break;
        case 1:
            surface_panel(s);
            break;
        case 2:
            authoring_panel(s, device);
            break;
        case 3:
            build_tools::build_panel(s);
            break;
        case 4:
            view_panel(s, device);
            break;
        case 5:
            build_tools::navmesh_panel(s, device);
            break;
        case 6:
            model_browser(s, device);
            break;
        case 7:
            unified_asset_browser(s, device);
            break;
        case 8:
            trigger_designer_panel(s);
            break;
        }
    ImGui::EndChild();
    ImGui::PopID();
}
void studio_material(State &s, ID3D11Device *)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    const float col = std::min(studio_px(104), ImGui::GetContentRegionAvail().x * .36f);
    auto label = [&](const char *text) {
        const auto p = ImGui::GetCursorScreenPos();
        ImGui::Dummy({col, m.control_h});
        studio_text(p, col, m.control_h, text, t.dim);
        ImGui::SameLine(0, 0);
    };
    // The pane binds to the selection: the picked face in face mode, else every face of the selected
    // brushes and brush entities. With nothing selected it edits the tool material for new brushes.
    const auto &sel = selection_materials(s);
    const auto revision = s.editor.revision();
    std::span<const SelectionFaceMaterial> target(sel.faces);
    if (s.face_mode && s.selected_face && s.face_revision == revision)
        for (const auto &f : sel.faces)
            if (f.face.brush_id == s.selected_face->brush_id && f.face.face_index == s.selected_face->face_index)
            {
                target = {&f, 1};
                break;
            }
    const bool bound = !target.empty();
    const auto summary = target.size() == sel.faces.size() ? sel.summary : summarize_faces(target);
    const bool busy = s.terrain_stroke || s.live_paint_transaction || s.authoring_drag || s.drag_axis >= 0;
    auto refs = [&] {
        std::vector<FaceRef> r;
        r.reserve(target.size());
        for (const auto &f : target)
            r.push_back(f.face);
        return r;
    };
    auto set_material = [&](const std::string &name) {
        std::string error;
        if (s.editor.assign_face_materials(refs(), name, revision, error))
        {
            material_edit_committed(s, revision);
            s.status = "Material applied to the selected faces.";
        }
        else if (!error.empty())
            s.status = error;
    };
    // A drag edits a pending value and commits one undo step on release; untouched components stay per face.
    static std::array<std::optional<double>, 5> pending;
    static std::uint64_t pending_revision{};
    if (pending_revision != revision)
    {
        pending = {};
        pending_revision = revision;
    }
    auto uv_field = [&](int c, const char *id, const char *fmt, bool slider) {
        double value = pending[std::size_t(c)] ? *pending[std::size_t(c)] : summary.uv[std::size_t(c)];
        const char *shown = !pending[std::size_t(c)] && summary.uv_mixed[std::size_t(c)] ? "mixed" : fmt;
        const double low = 0, high = 360;
        if (slider ? ImGui::SliderScalar(id, ImGuiDataType_Double, &value, &low, &high, shown)
                   : ImGui::DragScalar(id, ImGuiDataType_Double, &value, .01f, nullptr, nullptr, shown))
            pending[std::size_t(c)] = value;
        if (ImGui::IsItemDeactivated() && pending[std::size_t(c)])
        {
            const double v = *pending[std::size_t(c)];
            pending[std::size_t(c)].reset();
            std::string error;
            if (edit_faces_uv(s.editor, refs(), revision, [&](UVProjection &uv) { uv_component(uv, c) = v; }, error))
            {
                material_edit_committed(s, revision);
                s.status = "Face UVs updated. Undo restores them.";
            }
            else if (!error.empty())
                s.status = error;
        }
    };
    auto pair = [&](const char *name, int cu, int cv, const char *fmt) {
        ImGui::PushID(name);
        label(name);
        float w = std::max(1.f, (ImGui::GetContentRegionAvail().x - m.space_xs) * .5f);
        for (int axis = 0; axis < 2; ++axis)
        {
            if (axis)
                ImGui::SameLine(0, m.space_xs);
            const auto at = ImGui::GetCursorScreenPos();
            const int c = axis ? cv : cu;
            ImGui::SetNextItemWidth(w);
            uv_field(c, axis ? "##V" : "##U", fmt, false);
            if (!ImGui::IsItemActive() && w > studio_px(64))
                studio_text({at.x + m.space_xs, at.y}, m.space_m, ImGui::GetItemRectSize().y, axis ? "V" : "U",
                            axis ? IM_COL32(124, 196, 106, 255) : IM_COL32(224, 108, 108, 255));
            if (ImGui::IsItemHovered())
            {
                if (summary.uv_mixed[std::size_t(c)])
                    ImGui::SetTooltip("%s %s  mixed across %zu faces", name, axis ? "V" : "U", target.size());
                else
                    ImGui::SetTooltip("%s %s  %.6g", name, axis ? "V" : "U", summary.uv[std::size_t(c)]);
            }
        }
        ImGui::PopID();
    };
    if (ui::section_header("Surface material"))
    {
        ImGui::BeginGroup();
        if (bound)
        {
            ImGui::BeginDisabled(busy);
            std::string value = summary.material_mixed ? std::string{} : summary.material;
            if (tool_kit::material_picker("face-material", "##face-material", value, tool_kit::MaterialRole::World))
                set_material(value);
            else if (inspector_pickers::path_line("face-material", value,
                                                  summary.material_mixed ? "Mixed materials" : "No material"))
                set_material(value);
            ImGui::EndDisabled();
            if (summary.material_mixed)
                ImGui::TextDisabled("Mixed materials, %zu faces", target.size());
            else
                ImGui::TextDisabled(target.size() == 1 ? "Material of the picked face" : "Material of %zu faces",
                                    target.size());
        }
        else
        {
            tool_kit::material_picker("brush-material", "##brush-material", s.material, tool_kit::MaterialRole::World);
            inspector_pickers::path_line("brush-material", s.material, "Type a material");
            ImGui::TextDisabled("%s", s.material.empty() ? "No material for new brushes" : "Material for new brushes");
        }
        ImGui::EndGroup();
        if (bound)
        {
            ImGui::BeginDisabled(busy);
            pair("Scale", 0, 1, "%.2f");
            pair("Shift", 2, 3, "%.3g");
            label("Rotation");
            ImGui::SetNextItemWidth(-1);
            uv_field(4, "##angle", "%.1f", true);
            if (!s.material.empty() && (summary.material_mixed || s.material != summary.material) &&
                ui::secondary_button("Apply browser material"))
                set_material(s.material);
            ImGui::EndDisabled();
        }
    }
    if (ui::section_header("Surface properties"))
    {
        label("Surface");
        const std::string surface = bound ? (summary.material_mixed ? std::string("Mixed materials") : summary.material)
                                          : (s.material.empty() ? std::string("Choose material") : s.material);
        if (studio_button("surface", surface.c_str(), SI::Down, SS::Field, false, ImGui::GetContentRegionAvail().x))
            focus_prop_tab(s, PropTab::Material);
        label("Contents");
        if (studio_button("contents", bound && summary.contents_mixed ? "Gameplay (mixed)" : "Gameplay", SI::Down,
                          SS::Field, false, ImGui::GetContentRegionAvail().x))
            ImGui::OpenPopup("contents-flags");
        if (ImGui::BeginPopup("contents-flags"))
        {
            const bool can_edit = !(s.terrain_stroke || s.live_paint_transaction || s.authoring_drag ||
                                    s.drag_axis >= 0 || s.trigger_drag_axis >= 0);
            const auto face = s.face_mode ? s.selected_face : std::optional<FaceRef>{};
            if (draw_gameplay_surface_panel(s.editor, s.gameplay_surface, can_edit, face, s.face_revision))
            {
                if (face)
                    s.face_revision = s.editor.revision();
                changed(s);
                s.status = s.gameplay_surface.status;
            }
            ImGui::EndPopup();
        }
        label("Lightmap scale");
        ImGui::SetNextItemWidth(-1);
        ImGui::DragFloat("##lightmap", &s.effects.lightmap_scale, .1f, .1f, 128, "%.1f");
        if (ui::more_options("material-options", -1, "Fit and flags")) // also the Surface tab
            surface_panel(s);
    }
}
#include "map_editor_prop_entities.inl"
// How an arrival at this entity starts and when the next can come (foundation/map_scripts_deploy.inl).
bool deploy_details(State &s, const Entity &e)
{
    namespace ms = rsr::map::map_scripts;
    const auto node = ms::deploy_node(s.editor.document(), e);
    if (!node)
        return false;
    panel_ui::group("Arrival");
    ImGui::PushID("deploy");
    const auto choices = ms::deploy_triggers();
    const auto label = [&](const std::string &value) {
        for (const auto &choice : choices)
            if (choice.first == value)
                return choice.second;
        return value;
    };
    std::string key, value;
    bool edit = false;
    const auto chosen = e.property(ms::deploy_trigger_key);
    const auto trigger = chosen.empty() ? node->trigger : chosen;
    rsr::ui::prop_label("Started by");
    if (ImGui::BeginCombo("##trigger", label(trigger).c_str()))
    {
        for (const auto &choice : choices)
            if (ImGui::Selectable(choice.second.c_str(), choice.first == trigger))
            {
                edit = true;
                key = ms::deploy_trigger_key;
                value = choice.first == node->trigger ? std::string() : choice.first;
            }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("Button: it arrives only when a player presses the button beside it. Automatic: it arrives again and again.");
    const auto field = [&](const char *name, std::string_view field_key, const std::string &fallback, const char *tip) {
        rsr::ui::prop_label(name);
        auto typed = e.property(std::string(field_key));
        ImGui::PushID(name);
        if (ImGui::InputTextWithHint("##value", fallback.c_str(), &typed, ImGuiInputTextFlags_EnterReturnsTrue))
        {
            edit = true;
            key = field_key;
            value = typed;
        }
        ImGui::PopID();
        ImGui::SetItemTooltip("%s", tip);
    };
    char text[96];
    std::snprintf(text, sizeof text, "%g", node->delay);
    field("Delay (seconds)", ms::deploy_delay_key, text,
          "Time from the end of an arrival until the next can start. Empty uses the value shown. Press Enter to apply.");
    if (trigger == "button")
    {
        std::snprintf(text, sizeof text, "%g %g %g", node->button[0], node->button[1], node->button[2]);
        field("Button place", ms::deploy_button_key, text,
              "Where the button stands from this entity: x y z, turned with it. Empty uses the value shown. Press Enter to apply.");
    }
    ImGui::PopID();
    return edit && prop_commit(s, e, key, value);
}
#include "map_editor_fx_entities.inl"
// Class and size of the selection, first in Properties for every object type and for one or many objects.
namespace object_overview
{
bool same_name(std::string_view a, std::string_view b)
{
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}
// A studio model drawn at the entity origin (not an inline brush model "*N").
bool model_entity(const Entity &e)
{
    const auto model = e.property("model");
    return e.brushes.empty() && !model.empty() && model.front() != '*';
}
// The compiled map keeps a uniform model scale for this class: the static prop lump stores one per prop, and an entity
// class keeps the "modelscale" key when its datamap declares it (Source keys match without case).
bool scale_kept(std::string_view classname)
{
    if (rb_class_is_s3("static_prop", classname))
        return true;
    if (const auto *schema = rb_find_entity_s3(classname))
        for (const auto &f : schema->fields)
            if (f.is_key() && same_name(f.name, "modelscale"))
                return true;
    return false;
}
std::string class_label(std::string_view name)
{
    return model_class_label(name);
}
std::vector<const Entity *> selected_entities(State &s)
{
    std::vector<const Entity *> out;
    for (auto id : s.editor.selection())
        if (const auto *e = find_entity(s, id); e && !rb_is_world_class_s3(e->property("classname")))
            out.push_back(e);
    return out;
}
// One undo step over the given entities; edit returns false to leave an entity unchanged.
template <class Edit> std::size_t replace(State &s, const std::vector<const Entity *> &picked, Edit &&edit)
{
    std::vector<Entity> out;
    for (const auto *e : picked)
    {
        Entity copy = *e;
        if (edit(copy))
            out.push_back(std::move(copy));
    }
    const auto count = out.size();
    if (!count)
        return 0;
    std::string error;
    if (!s.editor.replace_objects(std::move(out), {}, error))
    {
        if (!error.empty())
            s.status = error;
        return 0;
    }
    changed(s);
    return count;
}
std::string objects(std::size_t n)
{
    return std::to_string(n) + (n == 1 ? " object" : " objects");
}
// Changes the class and keeps every key; keys the editor writes when it places the new class are added where unset.
bool set_class(State &s, const std::vector<const Entity *> &picked, const std::string &classname)
{
    const auto n = replace(s, picked, [&](Entity &e) {
        if (e.property("classname") == classname)
            return false;
        e.set_property("classname", classname);
        for (const auto &[key, value] : rb_class_placement_keys_s3(classname))
            if (e.property(key).empty())
                e.set_property(std::string(key), std::string(value));
        return true;
    });
    if (n)
        s.status = "Class set to " + classname + " on " + objects(n) + ". Ctrl+Z undoes it.";
    return n != 0;
}
bool set_scale(State &s, const std::vector<const Entity *> &picked, double scale)
{
    if (!(scale > 0) || !std::isfinite(scale))
    {
        s.status = "Scale must be above 0.";
        return false;
    }
    char text[48];
    std::snprintf(text, sizeof text, "%.10g", scale);
    const auto n = replace(s, picked, [&](Entity &e) {
        if (!model_entity(e) || !scale_kept(e.property("classname")) || e.property("modelscale") == text)
            return false;
        e.set_property("modelscale", text);
        return true;
    });
    if (n)
        s.status = "Scale set to " + std::string(text) + " on " + objects(n) + ". Ctrl+Z undoes it.";
    return n != 0;
}
double scale_of(const Entity &e)
{
    PropTransform t;
    return parse_prop_transform(e, t) ? 0. : t.scale;
}
// Classes a selection can become. Model entities: the classes that take a studio model (static prop class and every
// schema class with native model and skin keys) plus model classes already used in the map. Brush and point entities:
// every class of the entity schema, as the entity palette offers when placing or binding brushes.
struct ClassList
{
    std::vector<std::string> names;
    std::vector<EntityClassGroup> groups;
    bool grouped{};
    std::string filter;
};
void fill_classes(State &s, const std::vector<const Entity *> &picked, ClassList &list)
{
    list.names.clear();
    list.filter.clear();
    const bool models = std::all_of(picked.begin(), picked.end(), [](const Entity *e) { return model_entity(*e); });
    std::set<std::string> names;
    for (const auto *e : picked)
        names.insert(e->property("classname"));
    if (models)
    {
        for (auto &name : model_place_classes())
            names.insert(std::move(name));
        for (const auto &e : s.editor.document().entities)
            if (model_entity(e))
                names.insert(e.property("classname"));
    }
    else
        for (const auto &cls : rb_entity_schema_s3())
            names.emplace(cls.classname);
    names.erase("");
    list.names.assign(names.begin(), names.end());
    list.grouped = !models;
    std::vector<std::string_view> views(list.names.begin(), list.names.end());
    list.groups = list.grouped ? group_entity_classes(views) : std::vector<EntityClassGroup>{};
}
bool class_row(State &s, const std::vector<const Entity *> &picked)
{
    if (picked.empty())
        return false;
    static ClassList list;
    std::set<std::string> current;
    for (const auto *e : picked)
        current.insert(e->property("classname"));
    const std::string shown = current.size() == 1 ? class_label(*current.begin())
                                                  : std::to_string(current.size()) + " classes";
    const std::string only = current.size() == 1 ? *current.begin() : std::string{};
    inspector_label("Class");
    ImGui::SetNextItemWidth(-1);
    std::string picked_class;
    if (ImGui::BeginCombo("##object-class", shown.c_str(), ImGuiComboFlags_HeightLarge))
    {
        if (ImGui::IsWindowAppearing())
            fill_classes(s, picked, list);
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##class-filter", "Search classes", &list.filter);
        auto visible = [&](std::string_view name) {
            return list.filter.empty() || contains_text(std::string(name), list.filter) ||
                   contains_text(class_label(name), list.filter);
        };
        if (list.grouped)
            draw_entity_class_groups(
                list.groups, !list.filter.empty(), only,
                [&](const EntityClassRow &row) { return visible(row.classname); },
                [&](const EntityClassRow &row) {
                    if (ImGui::Selectable(row.label.c_str(), row.classname == only))
                        picked_class = row.classname;
                    ImGui::SetItemTooltip("%.*s", int(row.classname.size()), row.classname.data());
                });
        else
            for (const auto &name : list.names)
                if (visible(name) && ImGui::Selectable(class_label(name).c_str(), name == only))
                    picked_class = name;
        ImGui::EndCombo();
    }
    if (!only.empty())
        if (const auto about = rb_entity_description_s3(only); !about.empty())
            inspector_tip(std::string(about).c_str());
    return !picked_class.empty() && set_class(s, picked, picked_class);
}
// Model size (model bounds times scale) of model entities. Width, depth and height scale the model uniformly because
// the format stores one scale; classes whose compiled map drops the scale show the size read-only.
bool model_size_rows(State &s, const std::vector<const Entity *> &picked)
{
    std::vector<const Entity *> models;
    for (const auto *e : picked)
        if (model_entity(*e))
            models.push_back(e);
    if (models.empty() || models.size() != picked.size())
        return false;
    const bool editable = std::all_of(models.begin(), models.end(),
                                      [](const Entity *e) { return scale_kept(e->property("classname")); });
    double scale = scale_of(*models.front());
    const bool mixed = std::any_of(models.begin(), models.end(), [&](const Entity *e) { return scale_of(*e) != scale; });
    // Model bounds: shown for one model, or when every selected model uses the same one.
    const auto path = models.front()->property("model");
    const bool one_model =
        std::all_of(models.begin(), models.end(), [&](const Entity *e) { return e->property("model") == path; });
    std::shared_ptr<const ModelPreview> model;
    if (one_model)
    {
        map_assets_request_model(path);
        model = map_assets_get_model(path);
    }
    static double edit[4]{};
    static std::uint64_t shown = ~0ull, shown_selection = ~0ull;
    static bool editing = false;
    double base[3]{};
    if (model)
        for (int i = 0; i < 3; ++i)
            base[i] = double(model->bounds_max[i]) - double(model->bounds_min[i]);
    if (!editing || shown != s.editor.revision() || shown_selection != s.editor.selection_revision())
    {
        for (int i = 0; i < 3; ++i)
            edit[i] = base[i] * (editable ? scale : 1.); // a class without the key is drawn at scale 1
        edit[3] = scale;
        shown = s.editor.revision();
        shown_selection = s.editor.selection_revision();
    }
    editing = false;
    double next = 0;
    const double zero = 0, most = std::numeric_limits<double>::max();
    const char *labels[] = {"Width", "Depth", "Height"};
    const char *ids[] = {"##model-width", "##model-depth", "##model-height"};
    if (model && !mixed)
        for (int i = 0; i < 3; ++i)
        {
            inspector_label(labels[i]);
            ImGui::SetNextItemWidth(-1);
            if (!editable || !(base[i] > 0))
            {
                ImGui::TextDisabled("%.1f", edit[i]);
                continue;
            }
            ImGui::DragScalar(ids[i], ImGuiDataType_Double, &edit[i], 1.f, &zero, &most, "%.1f");
            editing |= ImGui::IsItemActive();
            if (ImGui::IsItemDeactivatedAfterEdit() && edit[i] > 0)
                next = edit[i] / base[i];
            inspector_tip("Model bounds times scale. Changing it scales the model on all axes: the map stores one scale");
        }
    else if (!model && one_model)
        inspector_note("Model size", map_assets_status(path, MapAssetKind::Model).pending ? "Loading model..."
                                                                                           : "Model not loaded");
    inspector_label("Scale");
    ImGui::SetNextItemWidth(-1);
    if (!editable)
    {
        if (mixed)
            ImGui::TextDisabled("Mixed");
        else
            ImGui::TextDisabled("%.4g", scale);
        inspector_tip("This class has no model scale key in the game, so the model is drawn at scale 1");
    }
    else
    {
        if (mixed)
            ImGui::DragScalar("##model-scale", ImGuiDataType_Double, &edit[3], .01f, &zero, &most, "Mixed");
        else
            ImGui::DragScalar("##model-scale", ImGuiDataType_Double, &edit[3], .01f, &zero, &most, "%.4g");
        editing |= ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit() && edit[3] > 0)
            next = edit[3];
        inspector_tip("Uniform model scale (modelscale)");
    }
    if (next > 0)
    {
        editing = false;
        return set_scale(s, models, next);
    }
    return false;
}
// Class and size rows, and for 1 model all its placement rows; true when an edit was applied this frame.
bool draw(State &s, ID3D11Device *device)
{
    const auto picked = selected_entities(s);
    bool edited = class_row(s, picked);
    if (!edited)
        edited = picked.size() == 1 && model_entity(*picked.front())
                     ? model_rows(s, picked.front(), *picked.front(), false, device)
                     : model_size_rows(s, picked);
    if (!edited && std::none_of(picked.begin(), picked.end(), [](const Entity *e) { return model_entity(*e); }))
        brush_resize::inspector_fields(s); // brushes, brush entities and volumes: Width, Depth, Height
    return edited;
}
} // namespace object_overview
void studio_details(State &s, ID3D11Device *device)
{
    tool_kit::panel_device() = device; // panels below without a device parameter draw thumbnails too
    if (place_ui::next_object(s, device)) // what is on the cursor, before what is selected
        return;
    // Class, size and scale of every selection come first (one undo step per edit).
    if (object_overview::draw(s, device))
        return;
    if (s.editor.selection().size() != 1)
    {
        // The map's own level scripts, unless the Scripts category shows them: 1 text editor at a time.
        if (s.editor.selection().empty() &&
            ImGui::GetFrameCount() - entity_scripts_ui::ui_of(s).placed_frame > 1)
            entity_scripts_ui::map_section(s);
        inspector(s);
        return;
    }
    auto id = s.editor.selection().front();
    const auto *e = find_entity(s, id);
    if (!e)
    {
        decal_edit::details(s);
        inspector(s);
        return;
    }
    if (entity_scripts_ui::entity_section(s, *e))
        return; // the entity changed; redraw next frame
    if (deploy_details(s, *e))
        return;
    if (prop_entity_details(s, *e, device))
        return;
    if (draw_fx_entity(s, *e, device))
        return;
    if (const auto name = e->property("targetname"); !name.empty())
        ImGui::TextWrapped("%s", name.c_str());
    bool edited = false;
    ImGui::PushID(std::to_string(id).c_str());
    if (!object_overview::model_entity(*e)) // a model's position and rotation are drawn above
    {
        static constexpr const char *axes[] = {"X", "Y", "Z"}, *turns[] = {"P", "Y", "R"};
        const std::tuple<const char *, const char *, std::span<const char *const>, const char *> rows[] = {
            {"origin", "Position", axes, nullptr}, {"angles", "Rotation", turns, "Pitch, yaw and roll in degrees"}};
        for (const auto &[key, label, letters, about] : rows)
        {
            Vec3 at{};
            const auto text = e->property(key);
            if (!text.empty() && !placement::read3(text, at))
            {
                // Not 3 numbers: shown as written so nothing is lost.
                auto value = text;
                inspector_label(label);
                ImGui::SetNextItemWidth(-1);
                ImGui::PushID(key);
                if (ImGui::InputText("##value", &value, ImGuiInputTextFlags_EnterReturnsTrue))
                    edited = prop_commit(s, *e, key, value);
                ImGui::PopID();
            }
            else
            {
                double v[] = {at.x, at.y, at.z};
                if (inspector_pickers::number_row(key, label, letters, v, 1, -std::numeric_limits<double>::max(),
                                                  "%.2f", false, about, letters.data() == axes) >= 0)
                    edited = prop_commit(s, *e, key, placement::text3({v[0], v[1], v[2]}));
            }
            if (edited)
                break;
        }
    }
    constexpr std::pair<const char *, const char *> texts[] = {
        {"model", "Model"}, {"skin", "Skin"}, {"solid", "Solid"}, {"fadedist", "Fade distance"}};
    for (const auto &[key, label] : texts)
    {
        if (edited)
            break;
        const std::string_view name = key;
        if ((name == "model" || name == "skin") && object_overview::model_entity(*e))
            continue;
        auto value = e->property(key);
        if (value.empty() && !e->property("classname").starts_with("prop_"))
            continue;
        inspector_label(label);
        ImGui::PushID(key);
        bool picker = false;
        edited = inspector_pickers::value_field(s, std::to_string(id), e->property("classname"), key, value, device,
                                                picker);
        if (!picker)
        {
            ImGui::SetNextItemWidth(-1);
            edited = ImGui::InputText("##value", &value, ImGuiInputTextFlags_EnterReturnsTrue);
        }
        ImGui::PopID();
        if (edited)
            edited = prop_commit(s, *e, key, value);
    }
    ImGui::PopID();
    if (!edited)
        edited = s3_editor::details(s, *e);
    if (!edited)
        edited = environment_details(s, *e);
    if (!edited)
    {
        if (draw_entity_io(s, *e))
            return;
        if (!e->brushes.empty())
            selection_material_section(s);
        if (ui::section_header("Outputs"))
            for (const auto &prop : e->properties)
                if (prop.first.starts_with("On"))
                    ImGui::TextWrapped("%s  %s", prop.first.c_str(), prop.second.c_str());
        if (layout_rt.clip || ui::more_options("keys", int(e->properties.size()), "Advanced"))
            inspector(s, e->brushes.empty());
    }
}
const char *tool_title(const State &s)
{
    return current_tool_category(s, layout_rt.tool_tab).label;
}
// The active tool's settings, drawn inline wherever the tool was picked.
void tool_body(State &s, ID3D11Device *device)
{
    tool_kit::panel_device() = device;
    auto &rt = layout_rt;
    if (rt.tool_tab == PropTab::Tool && !s.show_primitives && !s.show_displacements)
        rt.tool_tab = PropTab::Authoring;
    ImGui::PushID(current_tool_category(s, rt.tool_tab).label);
    switch (rt.tool_tab)
    {
    case PropTab::Tool:
        draw_editor_authoring_windows(s, true);
        break;
    case PropTab::Triggers:
        rt.triggers_drawn = true;
        trigger_designer_panel(s);
        break;
    case PropTab::NavMesh:
        build_tools::navmesh_panel(s, device);
        break;
    case PropTab::Build:
        build_tools::build_panel(s);
        break;
    default:
        authoring_panel(s, device, true);
        break;
    }
    ImGui::PopID();
}
void tools_panel(State &s, ID3D11Device *device)
{
    if (layout_rt.tool_tab != PropTab::Authoring || !(s.material_paint_mode || s.authoring_page == blend_page))
        rsr::ui::section_title(current_tool_category(s, layout_rt.tool_tab).label);
    if (ImGui::BeginChild("tool-body", {0, 0}, ImGuiChildFlags_None, ImGuiWindowFlags_AlwaysVerticalScrollbar))
        tool_body(s, device);
    ImGui::EndChild();
} // map_editor_annotations.inl
void properties_panel(State &s, ID3D11Device *device)
{
    auto &rt = layout_rt;
    using I = ui::Icon;
    constexpr PropTab tabs[] = {PropTab::Object, PropTab::Material, PropTab::Surface, PropTab::View, PropTab::Skybox,
                                PropTab::Notes};
    constexpr ui::PropTab icons[] = {{I::Target, "Object"},
                                     {I::Material, "Material"},
                                     {I::Cube, "Surface"},
                                     {I::Eye, "3D view and lighting"},
                                     {I::Camera, "Skybox"},
                                     {I::Edit, "Notes"}};
    static_assert(std::size(tabs) == std::size(icons));
    const auto current = rt.prop_tab == PropTab::Lighting ? PropTab::View : rt.prop_tab;
    int index = 0;
    for (int i = 0; i < int(std::size(tabs)); ++i)
        if (tabs[i] == current)
            index = i;
    int previous = index;
    static constexpr SI glyphs[] = {SI::Pin, SI::Paint, SI::Face, SI::Lit, SI::Sky, SI::Comment};
    static_assert(std::size(glyphs) == std::size(tabs));
    static constexpr const char *hints[] = {"Settings of the selected object",
                                            "Pick and apply materials",
                                            "Texture fit on the selected faces",
                                            "What the viewport shows and how it is lit",
                                            "Sky shown around the map",
                                            "Developer notes pinned in the map"};
    static_assert(std::size(hints) == std::size(icons));
    studio_rail("properties", icons, glyphs, int(std::size(tabs)), index, hints);
    ImGui::BeginChild("property-body");
    if (index != previous)
        rt.property_filter[0] = 0;
    const bool filter_changed = ui::search_field(
        "##filter", rt.property_filter, sizeof(rt.property_filter), "Search properties", nullptr,
        std::max(1.f, ImGui::GetContentRegionAvail().x - (rt.card ? ui::met().icon_button + ui::met().space_xs : 0)));
    if (rt.card)
    {
        ImGui::SameLine();
        studio_pin(MapPanel::Properties, true);
    }
    if (filter_changed && *rt.property_filter)
    {
        for (int i = 0; i < int(std::size(tabs)); ++i)
            if ((tabs[i] == PropTab::Object && ImStristr("Details", nullptr, rt.property_filter, nullptr)) ||
                ImStristr(icons[i].tooltip, nullptr, rt.property_filter, nullptr) ||
                ImStristr(map_layout::prop_tab_name(tabs[i]), nullptr, rt.property_filter, nullptr))
            {
                index = i;
                break;
            }
    }
    const auto shown = tabs[index];
    if (index != previous)
        rt.prop_tab = shown;
    ImGui::PushID(int(shown));
    if (ImGui::BeginChild("rb-properties-scroll", {0, 0}, ImGuiChildFlags_None, ImGuiWindowFlags_AlwaysVerticalScrollbar))
        switch (shown)
        {
        case PropTab::Material:
            studio_material(s, device);
            break;
        case PropTab::View:
            view_panel(s, device);
            break;
        case PropTab::Surface:
            surface_panel(s);
            break;
        case PropTab::Skybox:
            skybox_wf::panel(s, device);
            break;
        case PropTab::Notes:
            annotation_panel(s);
            break;
        default:
            studio_details(s, device);
            break;
        }
    ImGui::EndChild();
    ImGui::PopID();
    ImGui::EndChild();
}
