// Inspector, go to entity, orthographic view and the legacy left column (WP7 owns). Moved verbatim from map_editor.cpp
// (WP0); included at the original spot inside its namespace.
#include "map_editor_inspector_pickers.inl"
void goto_entity_panel(State &s)
{
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##goto-entity", "Go to entity", &s.goto_filter);
    inspector_tip("Type a classname or targetname");
    if (s.goto_filter.size() < 2)
        return;
    if (s.goto_cached_filter != s.goto_filter || s.goto_revision != s.editor.revision())
    {
        s.goto_cached_filter = s.goto_filter;
        s.goto_revision = s.editor.revision();
        s.goto_matches.clear();
        for (const auto &e : s.editor.document().entities)
            if (contains_text(e.property("classname"), s.goto_filter) ||
                contains_text(e.property("targetname"), s.goto_filter))
            {
                s.goto_matches.push_back(e.id);
                if (s.goto_matches.size() >= 50)
                    break;
            }
    }
    if (s.goto_matches.empty())
    {
        ImGui::TextDisabled("No matching entities.");
        return;
    }
    ObjectId chosen{};
    if (ImGui::BeginChild(
            "goto-results",
            {0, float(std::min<std::size_t>(8, s.goto_matches.size())) * ImGui::GetTextLineHeightWithSpacing() + 8},
            true))
    {
        for (auto id : s.goto_matches)
        {
            const auto *e = find_entity(s, id);
            if (!e)
                continue;
            auto label = e->property("classname");
            const auto name = e->property("targetname");
            if (!name.empty())
                label += "  " + name;
            label += "##goto" + std::to_string(id);
            if (ImGui::Selectable(label.c_str(), selected(s, id)))
                chosen = id;
        }
    }
    ImGui::EndChild();
    if (s.goto_matches.size() >= 50)
        ImGui::TextDisabled("First 50 matches shown.");
    if (chosen)
    {
        scene_select(s, chosen, s.goto_matches);
        rebuild_and_focus(s, true, chosen);
        if (s.editor.selection().size() == 1)
            s.status = "Selected entity #" + std::to_string(chosen);
    }
}
// Shared values of a face set; a component is mixed when any two faces differ. UV order: scale U/V, shift U/V,
// rotation.
double &uv_component(UVProjection &uv, int c)
{
    return c == 0 ? uv.scale_u : c == 1 ? uv.scale_v : c == 2 ? uv.shift_u : c == 3 ? uv.shift_v : uv.rotation;
}
FaceSetSummary summarize_faces(std::span<const SelectionFaceMaterial> faces)
{
    FaceSetSummary out;
    if (faces.empty())
        return out;
    auto first = faces.front().uv;
    out.material = faces.front().material;
    out.contents = faces.front().contents;
    for (int c = 0; c < 5; ++c)
        out.uv[std::size_t(c)] = uv_component(first, c);
    for (const auto &f : faces)
    {
        out.material_mixed |= f.material != out.material;
        out.contents_mixed |= f.contents != out.contents;
        auto uv = f.uv;
        for (int c = 0; c < 5; ++c)
            out.uv_mixed[std::size_t(c)] =
                out.uv_mixed[std::size_t(c)] || uv_component(uv, c) != out.uv[std::size_t(c)];
    }
    return out;
}
const SelectionMaterialCache &selection_materials(State &s)
{
    static SelectionMaterialCache cache;
    if (cache.revision == s.editor.revision() && cache.selection == s.editor.selection())
        return cache;
    cache.revision = s.editor.revision();
    cache.selection = s.editor.selection();
    cache.faces.clear();
    cache.unique.clear();
    cache.brushes = 0;
    const std::unordered_set<ObjectId> wanted(cache.selection.begin(), cache.selection.end());
    for (const auto &e : s.editor.document().entities)
    {
        const bool all = wanted.contains(e.id);
        for (const auto &b : e.brushes)
            if (all || wanted.contains(b.id))
            {
                ++cache.brushes;
                for (std::size_t i = 0; i < b.faces.size(); ++i)
                    cache.faces.push_back(
                        {FaceRef{b.id, i}, b.faces[i].material, b.faces[i].uv, b.faces[i].gameplay_contents});
            }
    }
    std::unordered_map<std::string_view, std::size_t> counts;
    for (const auto &f : cache.faces)
        ++counts[f.material];
    for (const auto &[name, count] : counts)
        cache.unique.emplace_back(std::string(name), count);
    std::sort(cache.unique.begin(), cache.unique.end(), [](const auto &a, const auto &b) {
        return a.second != b.second ? a.second > b.second : a.first < b.first;
    });
    cache.summary = summarize_faces(cache.faces);
    return cache;
}
// Material edits never renumber faces, so a face pick made at the previous revision stays valid.
void material_edit_committed(State &s, std::uint64_t before)
{
    if (s.selected_face && s.face_revision == before)
        s.face_revision = s.editor.revision();
    changed(s);
}
void selection_material_section(State &s)
{
    const auto &sel = selection_materials(s);
    if (sel.faces.empty())
        return;
    const bool busy = s.terrain_stroke || s.live_paint_transaction || s.authoring_drag || s.drag_axis >= 0;
    const auto revision = s.editor.revision();
    ImGui::SeparatorText("Surface material");
    ImGui::PushID("selection-materials");
    ImGui::BeginDisabled(busy);
    if (s.face_mode && s.selected_face && s.face_revision == revision)
        for (const auto &f : sel.faces)
            if (f.face.brush_id == s.selected_face->brush_id && f.face.face_index == s.selected_face->face_index)
            {
                ImGui::Text("Selected face: brush #%llu, face %zu", static_cast<unsigned long long>(f.face.brush_id),
                            f.face.face_index);
                std::string value = f.material;
                bool edited = tool_kit::material_picker("picked-face", "Face material", value, tool_kit::MaterialRole::World);
                edited |= inspector_pickers::path_line("picked-face", value, "No material");
                if (edited)
                {
                    std::string error;
                    if (s.editor.assign_face_material(f.face, value, revision, error))
                    {
                        material_edit_committed(s, revision);
                        s.status = "Material applied to the selected face.";
                    }
                    else if (!error.empty())
                        s.status = error;
                }
                break;
            }
    const bool mixed = sel.unique.size() > 1;
    ImGui::Text("%zu brush(es), %zu face(s), %s", sel.brushes, sel.faces.size(),
                mixed ? "mixed materials" : "1 material");
    std::string common = mixed ? std::string{} : sel.unique.front().first;
    bool assign = tool_kit::material_picker("selection", mixed ? "Mixed materials" : "Selection material", common,
                                            tool_kit::MaterialRole::World);
    assign |= inspector_pickers::path_line("selection", common, mixed ? "Mixed materials" : "No material");
    if (assign && s.editor.assign_material(common))
    {
        material_edit_committed(s, revision);
        s.status = "Material assigned to every face of the selection.";
    }
    if (ImGui::Button("Browse materials"))
        focus_prop_tab(s, PropTab::Material);
    ImGui::SameLine();
    ImGui::BeginDisabled(s.material.empty());
    if (ImGui::Button("Apply browser material") && s.editor.assign_material(s.material))
    {
        material_edit_committed(s, revision);
        s.status = "Material assigned to selected geometry.";
    }
    ImGui::EndDisabled();
    if (mixed &&
        ImGui::BeginTable("selection-material-summary", 2, ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg))
    {
        ImGui::TableSetupColumn("Material", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Faces", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableHeadersRow();
        for (const auto &[name, count] : sel.unique)
        {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            if (ImGui::Selectable(name.c_str(), s.material == name, ImGuiSelectableFlags_SpanAllColumns))
                s.material = name;
            ImGui::TableSetColumnIndex(1);
            ImGui::Text("%zu", count);
        }
        ImGui::EndTable();
    }
    if (ImGui::TreeNode("faces", "Faces (%zu)", sel.faces.size()))
    {
        // The face whose material is being picked; its picker sits above the table so rows keep 1 height.
        static FaceRef choosing;
        const SelectionFaceMaterial *chosen = nullptr;
        auto assign_face = [&](const FaceRef &face, const std::string &value) {
            std::string error;
            if (s.editor.assign_face_material(face, value, revision, error))
            {
                material_edit_committed(s, revision);
                s.status = "Material applied to one face.";
            }
            else if (!error.empty())
                s.status = error;
        };
        for (const auto &f : sel.faces)
            if (f.face.brush_id == choosing.brush_id && f.face.face_index == choosing.face_index)
                chosen = &f;
        if (chosen)
        {
            const auto face = chosen->face;
            std::string value = chosen->material;
            ImGui::Text("Brush #%llu, face %zu", static_cast<unsigned long long>(face.brush_id), face.face_index);
            const auto owner = "face-" + std::to_string(face.brush_id) + "-" + std::to_string(face.face_index);
            if (tool_kit::material_picker(owner.c_str(), "Face material", value, tool_kit::MaterialRole::World) ||
                inspector_pickers::path_line(owner, value, "No material"))
                assign_face(face, value);
        }
        else
            ImGui::TextDisabled("Click a face to change its material");
        if (ImGui::BeginTable("selection-face-materials", 3,
                              ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg))
        {
            ImGui::TableSetupColumn("Brush", ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableSetupColumn("Face", ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableSetupColumn("Material", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableHeadersRow();
            ImGuiListClipper clipper;
            clipper.Begin(int(sel.faces.size()));
            while (clipper.Step())
                for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
                {
                    const auto &f = sel.faces[std::size_t(row)];
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::Text("#%llu", static_cast<unsigned long long>(f.face.brush_id));
                    ImGui::TableSetColumnIndex(1);
                    ImGui::Text("%zu", f.face.face_index);
                    ImGui::TableSetColumnIndex(2);
                    ImGui::PushID(row);
                    const bool on = f.face.brush_id == choosing.brush_id && f.face.face_index == choosing.face_index;
                    if (ImGui::Selectable((f.material + "##face-material").c_str(), on,
                                          ImGuiSelectableFlags_SpanAllColumns))
                        choosing = on ? FaceRef{} : f.face;
                    tool_kit::tip(f.material.c_str());
                    ImGui::PopID();
                }
            ImGui::EndTable();
        }
        ImGui::TreePop();
    }
    ImGui::EndDisabled();
    ImGui::PopID();
}
namespace brush_resize
{ // map_editor_brush_resize.inl
}
void inspector(State &s, bool materials /* = true */)
{
    goto_entity_panel(s);
    if (s.editor.selection().empty())
    {
        inspector_note("Nothing selected", "Select an entity or brush in the scene.");
        return;
    }
    ImGui::Text("%zu selected", s.editor.selection().size());
    if (materials)
        selection_material_section(s);
    ImGui::SeparatorText("Transform");
    static float offset[3]{};
    ImGui::SetNextItemWidth(-1);
    ImGui::InputFloat3("##translate", offset);
    if (ImGui::Button("Translate"))
    {
        if (redo_box::move(s, {offset[0], offset[1], offset[2]}))
            changed(s);
        offset[0] = offset[1] = offset[2] = 0;
    }
    ImGui::SameLine();
    if (ImGui::Button("Snap"))
    {
        redo_box::snap(s, s.grid);
        changed(s);
    }
    ImGui::SameLine();
    if (ImGui::Button("Delete"))
    {
        s.editor.erase_selection();
        changed(s);
        RSR_TUT_EVENT("rebuild.editor.deleted");
    }
    if (layout_rt.clip)
    {
        ImGui::SetNextItemOpen(true);
        layout_rt.clip = false;
    }
    if (ImGui::CollapsingHeader("Clip brushes"))
    {
        (void)0;
        float normal[3] = {float(s.brush_clip.normal.x), float(s.brush_clip.normal.y), float(s.brush_clip.normal.z)};
        inspector_label("Normal");
        ImGui::SetNextItemWidth(-1);
        if (ImGui::InputFloat3("##clip-normal", normal))
            s.brush_clip.normal = {normal[0], normal[1], normal[2]};
        inspector_tip("Plane normal X Y Z");
        inspector_label("Distance");
        ImGui::SetNextItemWidth(-1);
        ImGui::InputDouble("##clip-distance", &s.brush_clip.distance);
        inspector_tip("Plane distance: dot(normal, position)");
        ImGui::TextUnformatted("Cap material");
        inspector_tip("Material of the new faces the cut creates");
        tool_kit::material_picker("clip-cap", "Cap material", s.brush_clip.cap_material, tool_kit::MaterialRole::World);
        inspector_pickers::path_line("clip-cap", s.brush_clip.cap_material, "Type a material");
        ImGui::Checkbox("Keep negative side", &s.brush_clip.keep_negative);
        ImGui::BeginDisabled(s.terrain_stroke || s.live_paint_transaction || s.authoring_drag || s.drag_axis >= 0);
        if (ImGui::Button("Clip selected brushes", {-1, 0}))
        {
            std::string error;
            if (redo_box::clip(s, s.brush_clip, error))
            {
                changed(s);
                s.status = "Brush clipping applied. Undo restores the previous geometry.";
            }
            else
                s.status = error.empty() ? "The plane does not cut the selected brushes." : error;
        }
        ImGui::EndDisabled();
    }
    if (ImGui::CollapsingHeader("Rotate and scale geometry"))
    {
        if (draw_geometry_transform_panel(s.editor, s.transform_panel,
                                          !(s.terrain_stroke || s.live_paint_transaction || s.authoring_drag ||
                                            s.drag_axis >= 0 || s.trigger_drag_axis >= 0)) ==
            GeometryTransformPanelAction::Changed)
        {
            changed(s);
            update_build(s);
            s.status = s.transform_panel.status;
        }
    }
    if (s.geometry().selected)
    {
        auto a = s.geometry().low, b = s.geometry().high;
        ImGui::TextDisabled("Bounds: %.0f %.0f %.0f / %.0f %.0f %.0f", a.x, a.y, a.z, b.x, b.y, b.z);
    }
    // Width, Depth, Height of the selection: Properties draws them with the class (object_overview::draw), the legacy
    // column below its inspector.
    if (s.editor.selection().size() == 1)
    {
        if (const auto *found_entity = find_entity(s, s.editor.selection()[0]))
        {
            const auto &e = *found_entity;
            ImGui::SeparatorText("Properties");
            if (ImGui::BeginTable("entity-properties", 2,
                                  ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg))
            {
                ImGui::TableSetupColumn("Key", ImGuiTableColumnFlags_WidthStretch, .42f);
                ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch, .58f);
                for (const auto &prop : e.properties)
                {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextWrapped("%s", prop.first.c_str());
                    ImGui::TableSetColumnIndex(1);
                    const auto row = std::size_t(&prop - e.properties.data());
                    ImGui::PushID(int(row));
                    auto value = prop.second;
                    ImGui::SetNextItemWidth(-1);
                    if (ImGui::InputText("##property", &value, ImGuiInputTextFlags_EnterReturnsTrue))
                    {
                        if (audio_output_key(prop.first) ? s.editor.edit_output(e.id, row, prop.first, value)
                            : rb_is_output_s3(e.property("classname"), prop.first)
                                ? s.editor.edit_entity_property(e.id, row, prop.first, &value)
                                : s.editor.set_entity_property(e.id, prop.first, value))
                            changed(s);
                        ImGui::PopID();
                        break;
                    }
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
        }
    }
}
ImVec2 ortho_axes(Vec3 p, int axis)
{
    return axis == 0   ? ImVec2{float(p.x), float(p.y)}
           : axis == 1 ? ImVec2{float(p.x), float(p.z)}
                       : ImVec2{float(p.y), float(p.z)};
}
ImVec2 ortho_project(Vec3 p, int axis, ImVec2 center, float scale, ImVec2 origin, ImVec2 size)
{
    auto q = ortho_axes(p, axis);
    return {origin.x + size.x * .5f + (q.x - center.x) * scale, origin.y + size.y * .5f - (q.y - center.y) * scale};
}
bool triangle_contains(ImVec2 p, ImVec2 a, ImVec2 b, ImVec2 c)
{
    auto side = [](ImVec2 p0, ImVec2 p1, ImVec2 p2) {
        return (p0.x - p2.x) * (p1.y - p2.y) - (p1.x - p2.x) * (p0.y - p2.y);
    };
    float x = side(p, a, b), y = side(p, b, c), z = side(p, c, a);
    float area = side(a, b, c);
    return std::abs(area) > 1e-4f && !((x < 0 || y < 0 || z < 0) && (x > 0 || y > 0 || z > 0));
}
double ortho_depth(const Triangle &t, int axis, ImVec2 p, ImVec2 a, ImVec2 b, ImVec2 c)
{
    auto cross2 = [](ImVec2 u, ImVec2 v) {
        return double(u.x) * v.y - double(u.y) * v.x;
    };
    double area = cross2({b.x - a.x, b.y - a.y}, {c.x - a.x, c.y - a.y});
    double wa = cross2({b.x - p.x, b.y - p.y}, {c.x - p.x, c.y - p.y}) / area,
           wb = cross2({c.x - p.x, c.y - p.y}, {a.x - p.x, a.y - p.y}) / area, wc = 1 - wa - wb;
    auto depth = [&](Vec3 v) {
        return axis == 0 ? v.z : axis == 1 ? v.y : v.x;
    };
    return wa * depth(t.a) + wb * depth(t.b) + wc * depth(t.c);
}
void orthographic(State &s)
{
    ImGui::SetNextItemWidth(-1);
    const char *axes[] = {"Top (X / Y)", "Front (X / Z)", "Side (Y / Z)"};
    if (ImGui::BeginCombo("##ortho-axis", axes[s.ortho_axis]))
    {
        for (int i = 0; i < 3; ++i)
            if (ImGui::Selectable(axes[i], s.ortho_axis == i))
                s.ortho_axis = i;
        ImGui::EndCombo();
    }
    if (ImGui::Button("Frame selection"))
    {
        if (s.geometry().selected)
        {
            auto a = ortho_axes(s.geometry().low, s.ortho_axis), b = ortho_axes(s.geometry().high, s.ortho_axis);
            s.ortho_center = {(a.x + b.x) * .5f, (a.y + b.y) * .5f};
            auto available = ImGui::GetContentRegionAvail();
            s.ortho_scale = std::clamp(
                std::min(available.x / std::max(32.f, b.x - a.x), available.y / std::max(32.f, b.y - a.y)) * .75f,
                .0001f, 64.f);
        }
    }
    ImGui::TextWrapped("Wheel: zoom    Shift-wheel: grid size    Middle-drag: pan");
    auto size = ImGui::GetContentRegionAvail();
    size.x = std::max(1.f, size.x);
    size.y = std::max(1.f, size.y);
    auto origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##orthographic-canvas", size,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
    bool hovered = ImGui::IsItemHovered();
    auto &io = ImGui::GetIO();
    map_shortcuts_set_context(hovered || s.flying, s.flying);
    if (hovered && !s.flying && !shortcut_down("fly.activate"))
    {
        const float up = shortcut_wheel("grid.increase"), down = shortcut_wheel("grid.decrease");
        if (up || down)
            grid_wheel(s, ImGui::GetTime(), up - down);
    }
    if (hovered && shortcut_wheel("grid.increase") == 0 && shortcut_wheel("grid.decrease") == 0 && io.MouseWheel != 0)
    {
        float old = s.ortho_scale;
        s.ortho_scale = std::clamp(old * std::pow(1.2f, io.MouseWheel), .0001f, 64.f);
        ImVec2 cursor{io.MousePos.x - origin.x - size.x * .5f, -(io.MousePos.y - origin.y - size.y * .5f)};
        s.ortho_center.x += cursor.x * (1 / old - 1 / s.ortho_scale);
        s.ortho_center.y += cursor.y * (1 / old - 1 / s.ortho_scale);
    }
    if (hovered && ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0))
    {
        // The cursor stays where the drag began, as in free roam.
        const ImVec2 pan = ::rsr::free_roam_look_delta();
        s.ortho_center.x -= pan.x / s.ortho_scale;
        s.ortho_center.y += pan.y / s.ortho_scale;
    }
    auto *draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(origin, {origin.x + size.x, origin.y + size.y}, true);
    draw->AddRectFilled(origin, {origin.x + size.x, origin.y + size.y}, IM_COL32(19, 25, 32, 255));
    double spacing = s.grid;
    while (spacing * s.ortho_scale < 12)
        spacing *= 2;
    double min_x = s.ortho_center.x - size.x * .5 / s.ortho_scale,
           max_x = s.ortho_center.x + size.x * .5 / s.ortho_scale,
           min_y = s.ortho_center.y - size.y * .5 / s.ortho_scale,
           max_y = s.ortho_center.y + size.y * .5 / s.ortho_scale;
    for (double x = std::ceil(min_x / spacing) * spacing; x <= max_x; x += spacing)
    {
        float px = origin.x + size.x * .5f + float((x - s.ortho_center.x) * s.ortho_scale);
        draw->AddLine({px, origin.y}, {px, origin.y + size.y},
                      x == 0 ? IM_COL32(90, 145, 106, 255) : IM_COL32(37, 47, 58, 255));
    }
    for (double y = std::ceil(min_y / spacing) * spacing; y <= max_y; y += spacing)
    {
        float py = origin.y + size.y * .5f - float((y - s.ortho_center.y) * s.ortho_scale);
        draw->AddLine({origin.x, py}, {origin.x + size.x, py},
                      y == 0 ? IM_COL32(155, 84, 86, 255) : IM_COL32(37, 47, 58, 255));
    }
    // Scene lines are revision cached, just as in the perspective viewport.
    const auto scene_lines =
        s.geometry().scene_line_vertices - std::min(s.geometry().line_spare, s.geometry().scene_line_vertices);
    for (size_t i = 0; i + 1 < scene_lines; i += 2)
    {
        auto &a = s.geometry().lines[i];
        auto &b = s.geometry().lines[i + 1];
        if (a.x == b.x && a.y == b.y && a.z == b.z)
            continue; // collapsed by a per-object splice (or degenerate): no segment
        auto p = ortho_project({a.x, a.y, a.z}, s.ortho_axis, s.ortho_center, s.ortho_scale, origin, size),
             q = ortho_project({b.x, b.y, b.z}, s.ortho_axis, s.ortho_center, s.ortho_scale, origin, size);
        draw->AddLine(p, q, a.selected ? IM_COL32(255, 187, 94, 255) : IM_COL32(119, 153, 180, 255),
                      a.selected ? 2.f : 1.f);
    }
    std::size_t terrain_count = 0;
    for (auto range : s.geometry().terrain_ranges)
        terrain_count += range.count;
    auto stride = std::max(std::size_t{1}, (terrain_count + 8191) / 8192);
    // Bound 2D wire-overlay work independently of full-resolution picking/rendering.
    // This uses cached triangle ranges, without creating another terrain vertex copy.
    if (!s.wire)
        for (auto range : s.geometry().terrain_ranges)
            for (auto i = range.first; i < range.first + range.count; i += stride)
            {
                auto &t = s.geometry().triangles[i];
                ImVec2 p[] = {ortho_project(t.a, s.ortho_axis, s.ortho_center, s.ortho_scale, origin, size),
                              ortho_project(t.b, s.ortho_axis, s.ortho_center, s.ortho_scale, origin, size),
                              ortho_project(t.c, s.ortho_axis, s.ortho_center, s.ortho_scale, origin, size)};
                draw->AddPolyline(p, 3, range.selected ? IM_COL32(255, 187, 94, 255) : IM_COL32(90, 148, 114, 255),
                                  ImDrawFlags_Closed, range.selected ? 2.f : 1.f);
            }
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    {
        ObjectId hit{};
        double best = -std::numeric_limits<double>::max();
        for (const auto &t : s.geometry().triangles)
        {
            auto a = ortho_project(t.a, s.ortho_axis, s.ortho_center, s.ortho_scale, origin, size),
                 b = ortho_project(t.b, s.ortho_axis, s.ortho_center, s.ortho_scale, origin, size),
                 c = ortho_project(t.c, s.ortho_axis, s.ortho_center, s.ortho_scale, origin, size);
            if (triangle_contains(io.MousePos, a, b, c))
            {
                double depth = ortho_depth(t, s.ortho_axis, io.MousePos, a, b, c);
                if (depth > best)
                {
                    best = depth;
                    hit = t.id;
                }
            }
        }
        if (hit && shortcut_held("select.range"))
            select_line(s, hit, shortcut_held("select.toggle"));
        else if (hit)
            s.editor.select(hit, shortcut_held("select.toggle"));
        else if (!select_additive())
            s.editor.clear_selection();
        selection_changed(s);
    }

    draw->AddText({origin.x + 8, origin.y + 8}, IM_COL32(173, 194, 214, 255), axes[s.ortho_axis]);
    if (stride > 1)
        draw->AddText({origin.x + 8, origin.y + 27}, IM_COL32(173, 194, 214, 255), "Terrain wire preview sampled");
    draw->PopClipRect();
}
void left_column(State &s)
{
    auto size = ImGui::GetContentRegionAvail();
    const float least = ImGui::GetFrameHeightWithSpacing() * 4;
    const float top = ::rsr::ui::pane_extent("map.scene-tree", size.y * s.scene_fraction, least,
                                             size.y - least - ::rsr::ui::pane_splitter_size());
    if (ImGui::BeginChild("map-scene-tree", {0, top}, true,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
    {
        StallTimer t{"ui:scene-tree"};
        scene_tree(s);
    }
    ImGui::EndChild();
    ::rsr::ui::pane_bar("map.scene-tree", ::rsr::ui::PaneSide::Top, ImGui::GetContentRegionAvail().x,
                        ::rsr::ui::pane_splitter_size());
    pane_header(s.inspector_tab == 0 ? "Inspector" : "Orthographic");
    float tabs = ImGui::GetFrameHeightWithSpacing();
    if (s.inspector_tab == 0)
    {
        if (ImGui::BeginChild("map-inspector-scroll", {0, -tabs}, false))
        {
            if (s.editor.selection().size() == 1)
                if (const auto *e = find_entity(s, s.editor.selection().front()))
                {
                    StallTimer t{"ui:details"};
                    s3_editor::details(s, *e);
                }
            StallTimer t{"ui:inspector"};
            inspector(s);
            brush_resize::inspector_fields(s);
        }
        ImGui::EndChild();
    }
    else
    {
        if (s.rendered_revision != s.editor.revision() && !build_in_flight(s))
            s.rebuild = true;
        update_build(s);
        if (ImGui::BeginChild("map-orthographic", {0, -tabs}, false,
                              ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
            orthographic(s);
        ImGui::EndChild();
    }
    if (ImGui::Selectable("Inspector", s.inspector_tab == 0, 0, {82, ImGui::GetFrameHeight()}))
        s.inspector_tab = 0;
    ImGui::SameLine(0, 1);
    if (ImGui::Selectable("Orthographic", s.inspector_tab == 1, 0, {106, ImGui::GetFrameHeight()}))
        s.inspector_tab = 1;
}
/* Orthographic dock panel (WP0): the former Orthographic tab of the left column. */
void orthographic_panel(State &s)
{
    if (s.rendered_revision != s.editor.revision() && !build_in_flight(s))
        s.rebuild = true;
    update_build(s);
    orthographic(s);
}
