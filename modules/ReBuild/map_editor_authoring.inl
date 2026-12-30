// Original map authoring adapters; geometry algorithms remain reusable modules.
void adopt_group_edit(State &s)
{
    if (s.rebuild || !s.geometry_key)
    {
        changed(s);
        return;
    }
    s.geometry_aliases[s.editor.document_state_id()] = s.geometry_key->state_id;
    while (s.geometry_aliases.size() > 256)
        s.geometry_aliases.erase(s.geometry_aliases.begin());
    s.rendered_revision = s.editor.revision();
    selection_changed(s);
}
void finish_material_stroke(State &s)
{
    if (s.material_stroke)
    {
        s.editor.end_transaction();
        s.material_stroke = false;
        s.material_stroke_id = 0;
        redo_box::stroke_end(s);
    }
}
void remember_live_geometry(State &s)
{
    if (!s.geometry_key)
        return;
    const auto bytes = retained_geometry_bytes(s.geometry());
    if (bytes > s.geometry_history.stats().budget)
        return;
    try
    {
        auto snapshot = std::make_unique<Geometry>(s.geometry());
        s.geometry_history.store(*s.geometry_key, std::move(snapshot), bytes);
    }
    catch (const std::bad_alloc &)
    {
        s.geometry_history.clear();
    }
}
bool refresh_material_weights(State &s, ObjectId id)
{
    const TerrainMesh *mesh = nullptr;
    for (const auto &item : s.editor.document().terrains)
        if (item.id == id)
        {
            mesh = &item;
            break;
        }
    if (!mesh)
        return false;
    auto &g = s.geometry();
    const auto layers = mesh->material_layers.size();
    // Every triangle must still draw with the layer pair of its run; a new pair is a new material run (rebuild).
    std::vector<std::pair<std::size_t, TerrainDrawWeights>> edits;
    bool updated = false;
    for (const auto &range : g.terrain_ranges)
        if (range.id == id)
        {
            const auto count = range.source_vertices.size();
            if (!count || count % 3 || range.solid_first + count > g.solid.size())
                return false;
            auto run = std::upper_bound(g.material_ranges.begin(), g.material_ranges.end(), range.solid_first,
                                        [](std::size_t at, const MaterialRange &r) { return at < r.first + r.count; });
            std::size_t known_key = SIZE_MAX;
            const MaterialRange *known_run = nullptr;
            for (std::size_t i = 0; i < count; i += 3)
            {
                std::array<TerrainLayerWeights, 3> corners;
                for (std::size_t c = 0; c < 3; ++c)
                {
                    const auto source = range.source_vertices[i + c];
                    if (source >= mesh->vertices.size())
                        return false;
                    corners[c] = mesh->vertices[source].material_weights;
                }
                const auto at = range.solid_first + i;
                while (run != g.material_ranges.end() && run->first + run->count <= at)
                    ++run;
                if (run == g.material_ranges.end() || run->first > at)
                    return false;
                const auto pair = terrain_draw_layers(*mesh, corners);
                if (const auto key = terrain_run_key(pair, layers); key != known_key || &*run != known_run)
                {
                    const bool one = pair.top == kNoTerrainLayer;
                    if (run->material.name != mesh->material_layers[one ? pair.strongest : pair.top] ||
                        run->material.layers[0] != (one ? std::string{} : mesh->material_layers[pair.base]))
                        return false;
                    known_key = key;
                    known_run = &*run;
                }
                if (pair.top == kNoTerrainLayer)
                    continue; // its weights hold no paint
                for (std::size_t c = 0; c < 3; ++c)
                {
                    auto weights = terrain_layer_vertex_weights(pair, corners[c], c, layers);
                    const auto &now = g.solid[at + c].weights;
                    for (std::size_t w = 1; w < weights.size(); ++w)
                        if (now[w] < 0)
                            weights[w] = now[w]; // a lightmap or water position
                    if (weights != now)
                        edits.push_back({at + c, weights});
                }
            }
            updated = true;
        }
    std::size_t hashed = SIZE_MAX;
    for (const auto &[at, weights] : edits)
        g.solid[at].weights = weights;
    // The upload skips blocks whose hash did not change.
    for (const auto &[at, weights] : edits)
        if (const auto block = at / geometry_upload_block; block != hashed)
        {
            refresh_geometry_block_hashes(g, at, 1);
            hashed = block;
        }
    if (updated)
    {
        s.rendered_revision = s.editor.revision();
        s.geometry_key = scene_history_key(s);
        s.rebuild = false;
        ++s.geometry_generation;
    }
    return updated;
}
#include "map_blend_paint.inl"
// Material blending: the brush material, the terrain's layers and the brush (map_blend_paint.inl).
void material_paint_panel(State &s)
{
    blend_paint::panel(s);
}
void draw_editor_authoring_windows(State &s, bool embedded)
{
    auto begin = [&](const char *title, bool &visible, ImVec2 size) {
        if (!embedded)
        {
            ImGui::SetNextWindowSize(size, ImGuiCond_FirstUseEver);
            return ImGui::Begin(title, &visible);
        }
        ImGui::PushID(title);
        return ImGui::CollapsingHeader(title, &visible, ImGuiTreeNodeFlags_DefaultOpen);
    };
    auto end = [&] {
        if (embedded)
            ImGui::PopID();
        else
            ImGui::End();
    };
    if (s.show_primitives)
    {
        if (begin("Curved brushes & primitives", s.show_primitives, {410, 660}))
        {
            if (ImGui::Button("Place at view target"))
            {
                s.primitives.options.pivot = s.camera.eye + s.camera.forward() * 256;
                s.primitives.dirty = true;
            }
            ImGui::SameLine();
            if (ImGui::Button("Pick position in viewport"))
                primitive_placement(s, true);
            if (ImGui::Button("Use selected material"))
            {
                s.primitives.options.material = s.material;
                s.primitives.dirty = true;
                primitive_placement(s, false);
            }
            if (!s.primitives.material_field)
                s.primitives.material_field = [](std::string &material) {
                    return tool_kit::material_picker("primitive-material", "Material", material,
                                                     tool_kit::MaterialRole::World);
                };
            if (draw_brush_primitives_ui(s.primitives))
            {
                std::vector<ObjectId> created;
                std::string error;
                if (redo_box::primitive(s, s.primitives.options, created, error))
                {
                    changed(s);
                    s.status = "Created " + std::to_string(created.size()) +
                               " brush objects. Undo removes the complete operation.";
                }
                else
                    s.status = error;
            }
            else if (s.primitives.edited)
                primitive_placement(s, false);
        }
        end();
    }
    if (s.show_displacements)
    {
        if (begin("Displacement", s.show_displacements, {410, 590}))
        {
            tool_kit::hint(s.selected_face ? "Face picked. Set the surface below, then create it."
                                           : "Click a brush face in the view to turn it into ground you can sculpt.");
            if (!s.face_mode && ImGui::Button("Pick a face"))
            {
                activate_authoring(s, AuthoringMode::None);
                s.face_mode = true;
            }
            bool settings_changed = false;
            if (s.selected_face)
            {
                // The surface keeps the brush face's texel density: same material dimensions as brush UVs.
                for (const auto &entity : s.editor.document().entities)
                    for (const auto &brush : entity.brushes)
                        if (brush.id == s.selected_face->brush_id && s.selected_face->face_index < brush.faces.size())
                        {
                            const auto d = material_dimensions(brush.faces[s.selected_face->face_index].material);
                            s.displacement_options.material_width = unsigned(d[0]);
                            s.displacement_options.material_height = unsigned(d[1]);
                        }
            }
            ImGui::BeginDisabled(!s.selected_face.has_value());
            if (draw_face_surface_options(s.displacement_options, settings_changed) && s.selected_face)
            {
                std::string error;
                FaceSurfaceGeometry geometry;
                if (!make_face_surface(s.editor.document(), *s.selected_face, s.displacement_options, geometry, error))
                    s.displacement_status = error;
                else
                {
                    ObjectId created{};
                    if (apply_face_surface(s.editor, *s.selected_face, s.displacement_options, created, error))
                    {
                        s.terrain_surface_normal = true;
                        s.face_mode = false;
                        s.sculpt_mode = true;
                        s.selected_face.reset();
                        s.show_displacements = false;
                        focus_prop_tab(s, PropTab::Terrain); // the brushes that shape it
                        changed(s);
                        s.displacement_status.clear();
                        s.status = "Surface created. Drag on it to sculpt.";
                    }
                    else
                        s.displacement_status = error;
                }
            }
            ImGui::EndDisabled();
            if (!s.displacement_status.empty())
                ImGui::TextWrapped("%s", s.displacement_status.c_str());
        }
        end();
    }
}
void draw_authoring_previews(State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    if (s.presets.game_frame >= ImGui::GetFrameCount() - 1)
    {
        auto &b = preset_pool::browser();
        if (b.selected >= 0 && b.boundFrame >= ImGui::GetFrameCount() - 1)
        {
            for (int i = 0; i < b.count; ++i)
            {
                const auto lo = s.presets.origin + b.increment * i - Vec3{b.span.x * .5, b.span.y * .5, 0};
                ImVec2 corners[8];
                bool valid[8];
                for (int k = 0; k < 8; ++k)
                {
                    auto pt = lo + Vec3{k & 1 ? b.span.x : 0., k & 2 ? b.span.y : 0., k & 4 ? b.span.z : 0.};
                    valid[k] = project(s.camera, pt, origin, size, corners[k]);
                    for (int bit : {1, 2, 4})
                        if ((k & bit) && valid[k] && valid[k ^ bit])
                            draw->AddLine(corners[k], corners[k ^ bit], IM_COL32(92, 220, 168, 190), 1.25f);
                }
            }
        }
    }
    if (brush_presets::active(s))
    {
        auto &p = s.presets;
        if (p.visible && p.error.empty() && !p.dirty && !(placing(s) && s.place.source == PlaceHologram::BrushPreset))
            for (auto &edge : p.preview.edges)
            {
                ImVec2 a, b;
                if (project(s.camera, edge[0] + p.origin, origin, size, a) &&
                    project(s.camera, edge[1] + p.origin, origin, size, b))
                    draw->AddLine(a, b, IM_COL32(92, 220, 168, 170), 1.25f);
            }
    }
    placement_draw(s, draw, origin, size);
    if (s.show_primitives && s.primitives.show_preview && s.place.source != PlaceHologram::Primitive)
    {
        refresh_brush_primitive_preview(s.primitives);
        for (const auto &edge : s.primitives.preview.edges)
        {
            ImVec2 a, b;
            if (project(s.camera, edge[0], origin, size, a) && project(s.camera, edge[1], origin, size, b))
                draw->AddLine(a, b, IM_COL32(255, 184, 81, 210), 1.5f);
        }
    }
    if (s.authoring == AuthoringMode::Vegetation)
        for (const auto &placement : s.prop_scatter.preview.placements)
        {
            ImVec2 at;
            if (project(s.camera, placement.position, origin, size, at))
                draw->AddCircle(at, 4, IM_COL32(255, 192, 87, 240), 6, 1.5f);
        }
    blend_paint::field_drawer(s, origin, size);
}
void material_paint_viewport(State &s, bool hovered, const PickResult &hit, Vec3, ImDrawList *draw, ImVec2 origin,
                             ImVec2 size)
{
    blend_paint::viewport(s, hovered, hit, draw, origin, size);
}
