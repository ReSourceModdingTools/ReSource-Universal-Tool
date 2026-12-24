// Scene outliner (WP6 owns). Moved verbatim from map_editor.cpp (WP0); included at the original spot inside its
// namespace.
void scene_select(State &s, ObjectId id, std::span<const ObjectId> shown)
{
    int page = s.authoring_page;
    activate_authoring(s, AuthoringMode::None);
    s.authoring_page = page;
    s.move_tool = true;
    s.trigger_preview = false;
    const bool add = shortcut_held("select.toggle");
    if (!shown.empty() && shortcut_held("select.range"))
        select_list_range(s, shown, id, add);
    else
    {
        s.editor.select(id, add);
        selection_changed(s);
    }
    if (s.auto_focus)
        focus(s);
}
void scene_tree(State &s)
{
    auto &rt = layout_rt;
    const auto &m = ui::met();
    if (!rt.together)
    {
        if (studio_button("outline", "Outliner", SI::None, SS::Tab, !rt.layers && !script_outliner::shown()))
        {
            script_outliner::close();
            rt.layers = false;
            if (rt.filter == 4)
            {
                rt.filter = 0;
                ++s.outline_generation;
            }
        }
        studio_next(studio_width("Layers"));
        if (studio_button("layers", "Layers", SI::None, SS::Tab, rt.layers && !script_outliner::shown()))
        {
            script_outliner::close();
            rt.layers = true;
        }
        RSR_TUT_CONTROL("rebuild.editor.outliner.page.layers");
    }
    script_outliner::tabs(s, rt.together);
    const float tools = m.icon_button * 2 + m.space_xs;
    if (ImGui::GetItemRectMax().x + tools < ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x)
        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - tools);
    else
        studio_next(tools);
    if (studio_button("filters", "", SI::Filter, SS::Flat, false, 0, "Filter options"))
        ImGui::OpenPopup("outline-options");
    RSR_TUT_CONTROL("rebuild.editor.outliner.options");
    if (ImGui::BeginPopup("outline-options"))
    {
        if (studio_button("expand", "Expand"))
            s.scene_open = 1;
        if (studio_button("collapse", "Collapse"))
            s.scene_open = -1;
        if (studio_button("focus", "Auto focus", SI::World, SS::Chip, s.auto_focus))
            s.auto_focus = !s.auto_focus;
        ImGui::EndPopup();
    }
    ImGui::SameLine(0, 0);
    studio_pin(MapPanel::Outliner, rt.card);
    if (script_outliner::draw(s))
        return;
    const auto &doc = s.editor.document();
    std::string hint =
        "Filter " + std::to_string(doc.entities.size()) + (doc.entities.size() == 1 ? " entity" : " entities");
    if (ui::search_field("##scene-filter", rt.scene_query, sizeof(rt.scene_query), hint.c_str()))
        s.scene_filter = rt.scene_query;
    const char *filters[] = {"All", "Brushes", "Props", "Gameplay", "Lights"};
    for (int i = 0; i < (rt.layers ? 5 : 4); ++i)
    {
        if (i)
            studio_next(studio_width(filters[i]), 4);
        if (studio_button(filters[i], filters[i], SI::None, SS::Chip, rt.filter == i, 0, nullptr, m.chip_h))
        {
            rt.filter = i;
            ++s.outline_generation;
        }
        RSR_TUT_CONTROL_N("rebuild.editor.outliner.type.", filters[i]);
    }
    if (rt.layers)
    {
        if (studio_button("props", "Static props", SI::Prop, SS::Flat, !s.effects.hide_props))
            s.effects.hide_props = !s.effects.hide_props;
        if (studio_button("entities", "Point entities", SI::Entity, SS::Flat, !s.hide_point_markers))
        {
            s.hide_point_markers = !s.hide_point_markers;
            changed(s);
        }
        RSR_TUT_CONTROL("rebuild.editor.outliner.show.entities");
        if (studio_button("decals", "Decals", SI::Decal, SS::Flat, !s.hide_decals))
        {
            s.hide_decals = !s.hide_decals;
            changed(s);
        }
    }
    if (ImGui::BeginChild("map-scene-contents"))
    {
        // Rows grouped by classname (plus Terrain and Decal) under collapsible headers, kept per group in owner order.
        // Filter, class-filter and expand/collapse-all changes rebuild the model; an edit re-rows only the objects the
        // view journal names (insert, remove, modify, undo, redo), so no edit walks the whole map. Unfiltered rows
        // carry no label: only the clipped on-screen rows are formatted.
        const bool filtering = !s.scene_filter.empty();
        if (s.scene_open > 0)
        {
            s.outline_collapsed.clear();
            ++s.outline_generation;
        }
        else if (s.scene_open < 0)
        {
            s.outline_collapsed.clear();
            s.outline_groups_open.clear();
            for (const auto &e : s.editor.document().entities)
                if (!e.brushes.empty())
                    s.outline_collapsed.insert(e.id);
            ++s.outline_generation;
        }
        // The rows one entity shows under the current filters (empty when filtered out), and its group name.
        std::vector<OutlineRow> scratch;
        auto entity_rows = [&](const Entity &e, std::string_view &group, std::vector<OutlineRow> &out) {
            out.clear();
            const auto &class_name = entity_value(e, "classname");
            group = class_name.empty() ? std::string_view("Entity") : std::string_view(class_name);
            if (rt.filter == 1 && e.brushes.empty())
                return;
            if (rt.filter > 1 || filtering)
            {
                const auto cls = e.property("classname");
                if (rt.filter == 2 && !rb_class_is_s3("prop", cls))
                    return;
                if (rt.filter == 3 && !rb_class_is_s3("gameplay", cls) && !identify_zipline_gameplay(e))
                    return;
                if (rt.filter == 4 && !rb_class_is_s3("lighting", cls))
                    return;
                if (filtering)
                {
                    auto name = is_editor_brush_group(e) ? e.property("_editor_group_name") : cls;
                    if (name.empty())
                        name = is_editor_brush_group(e) ? "Brush group" : "Entity";
                    const auto label = name + " #" + std::to_string(e.id);
                    if (!contains_text(label, s.scene_filter) && !contains_text(cls, s.scene_filter) &&
                        !contains_text(e.property("targetname"), s.scene_filter))
                    {
                        // Preserve the parent when only a child brush matches the search.
                        for (const auto &b : e.brushes)
                            if (contains_text("Brush #" + std::to_string(b.id), s.scene_filter))
                            {
                                if (out.empty())
                                    out.push_back({e.id, {}, 0, true, e.id});
                                out.push_back({b.id, {}, 1, false, e.id});
                            }
                        return;
                    }
                }
            }
            out.push_back({e.id, {}, 0, !e.brushes.empty(), e.id});
            if (!e.brushes.empty() && (filtering || !s.outline_collapsed.contains(e.id)))
                for (const auto &b : e.brushes)
                    out.push_back({b.id, {}, 1, false, e.id});
        };
        auto terrain_rows = [&](const TerrainMesh &t, std::string &group, std::vector<OutlineRow> &out) {
            out.clear();
            if (rt.filter)
                return;
            auto label = std::string(t.kind == TerrainMeshKind::Decal ? "Decal #" : "Terrain #") + std::to_string(t.id);
            if (filtering && !contains_text(label, s.scene_filter))
                return;
            group = label.substr(0, label.find(" #"));
            out.push_back({t.id, std::move(label), 2, false, t.id});
        };
        auto group_slot = [&](std::string_view name) -> std::uint32_t {
            if (const auto found = s.outline_group_slot.find(std::string(name)); found != s.outline_group_slot.end())
                return found->second;
            const auto slot = std::uint32_t(s.outline_groups.size());
            s.outline_groups.push_back({std::string(name), {}, 0});
            s.outline_group_slot.emplace(std::string(name), slot);
            // Name order for display: insert the new slot at its sorted place.
            auto &order = s.outline_group_order;
            order.insert(std::lower_bound(order.begin(), order.end(), slot,
                                          [&](std::uint32_t a, std::uint32_t b) {
                                              return s.outline_groups[a].name < s.outline_groups[b].name;
                                          }),
                         slot);
            return slot;
        };
        auto by_owner = [](const OutlineRow &r, ObjectId owner) { return r.owner < owner; };
        auto owner_range = [&](OutlineGroup &g, ObjectId owner) {
            auto first = std::lower_bound(g.rows.begin(), g.rows.end(), owner, by_owner);
            auto last = first;
            while (last != g.rows.end() && last->owner == owner)
                ++last;
            return std::pair{first, last};
        };
        auto entities_in = [](auto first, auto last) {
            std::size_t n = 0;
            for (; first != last; ++first)
                n += first->kind != 1;
            return n;
        };
        // Replaces one owner's rows (rows empty: the owner leaves the outliner). Unchanged rows are left untouched.
        auto place_rows = [&](ObjectId owner, std::string_view group, std::vector<OutlineRow> &rows) {
            const auto member = s.outline_member.find(owner);
            const std::uint32_t old_slot = member == s.outline_member.end() ? UINT32_MAX : member->second;
            const std::uint32_t new_slot = rows.empty() ? UINT32_MAX : group_slot(group);
            if (old_slot != UINT32_MAX)
            {
                auto &g = s.outline_groups[old_slot];
                auto [first, last] = owner_range(g, owner);
                const bool same = old_slot == new_slot && std::size_t(last - first) == rows.size() &&
                                  std::equal(first, last, rows.begin(), [](const OutlineRow &a, const OutlineRow &b) {
                                      return a.id == b.id && a.kind == b.kind && a.expandable == b.expandable &&
                                             a.label == b.label;
                                  });
                if (same)
                    return;
                g.count -= entities_in(first, last);
                g.rows.erase(first, last);
                s.outline_member.erase(member);
            }
            if (new_slot == UINT32_MAX)
                return;
            auto &g = s.outline_groups[new_slot];
            g.count += entities_in(rows.begin(), rows.end());
            const auto at = std::lower_bound(g.rows.begin(), g.rows.end(), owner, by_owner);
            g.rows.insert(at, std::make_move_iterator(rows.begin()), std::make_move_iterator(rows.end()));
            s.outline_member[owner] = new_slot;
        };
        auto rerow_entity = [&](ObjectId id) {
            std::string_view group;
            if (const auto *e = find_entity(s, id))
                entity_rows(*e, group, scratch);
            else
                scratch.clear();
            place_rows(id, group, scratch);
        };
        auto rerow_terrain = [&](ObjectId id) {
            std::string group;
            scratch.clear();
            for (const auto &t : doc.terrains)
                if (t.id == id)
                {
                    terrain_rows(t, group, scratch);
                    break;
                }
            place_rows(id, group, scratch);
        };
        // Journal catch-up: false when the span is not in the journal (the model is rebuilt instead).
        bool rebuild = s.outline_filter != s.scene_filter || s.outline_built_generation != s.outline_generation;
        if (!rebuild && s.outline_revision != s.editor.revision())
        {
            std::vector<const Editor::ViewChange *> steps;
            const auto &log = s.editor.view_changes();
            std::size_t at = log.size();
            for (auto state = s.editor.revision(); state != s.outline_revision;)
            {
                while (at && log[at - 1].to != state)
                    --at;
                if (!at)
                {
                    rebuild = true;
                    break;
                }
                steps.push_back(&log[--at]);
                state = steps.back()->from;
            }
            if (!rebuild)
            {
                std::vector<ObjectId> entities, terrains;
                for (const auto *c : steps)
                {
                    // Property edits outside the row labels and groups (a prop move, its undo) change no row.
                    bool rows = !c->entities_only || c->brushes;
                    for (const auto &k : c->keys)
                        rows = rows || k == "targetname" || k == "classname" || k == "_editor_group_name";
                    if (rows)
                        entities.insert(entities.end(), c->objects.begin(), c->objects.end());
                    terrains.insert(terrains.end(), c->terrain_ids.begin(), c->terrain_ids.end());
                }
                std::sort(entities.begin(), entities.end());
                entities.erase(std::unique(entities.begin(), entities.end()), entities.end());
                std::sort(terrains.begin(), terrains.end());
                terrains.erase(std::unique(terrains.begin(), terrains.end()), terrains.end());
                for (const auto id : entities)
                    rerow_entity(id);
                for (const auto id : terrains)
                    rerow_terrain(id);
                s.outline_revision = s.editor.revision();
            }
        }
        if (rebuild)
        {
            s.outline_revision = s.editor.revision();
            s.outline_filter = s.scene_filter;
            s.outline_built_generation = s.outline_generation;
            s.outline_touched.clear();
            s.outline_groups.clear();
            s.outline_group_order.clear();
            s.outline_group_slot.clear();
            s.outline_member.clear();
            s.outline_member.reserve(doc.entities.size() + doc.terrains.size());
            auto append = [&](ObjectId owner, std::string_view group) {
                if (scratch.empty())
                    return;
                const auto slot = group_slot(group);
                auto &g = s.outline_groups[slot];
                g.count += entities_in(scratch.begin(), scratch.end());
                g.rows.insert(g.rows.end(), std::make_move_iterator(scratch.begin()),
                              std::make_move_iterator(scratch.end()));
                s.outline_member.emplace(owner, slot);
            };
            for (const auto &e : doc.entities)
            {
                std::string_view group;
                entity_rows(e, group, scratch);
                append(e.id, group);
            }
            for (const auto &t : doc.terrains)
            {
                std::string group;
                terrain_rows(t, group, scratch);
                append(t.id, group);
            }
            for (auto &g : s.outline_groups) // owner order (document order already, unless ids were reassigned)
                if (!std::is_sorted(g.rows.begin(), g.rows.end(),
                                    [](const OutlineRow &a, const OutlineRow &b) { return a.owner < b.owner; }))
                    std::stable_sort(g.rows.begin(), g.rows.end(),
                                     [](const OutlineRow &a, const OutlineRow &b) { return a.owner < b.owner; });
        }
        // Entities expanded or collapsed on their own: only their rows change.
        for (const auto id : s.outline_touched)
            rerow_entity(id);
        s.outline_touched.clear();
        if (s.scene_open > 0)
            for (const auto &g : s.outline_groups)
                s.outline_groups_open.insert(g.name);
        s.scene_open = 0;
        // Display rows: each non-empty group's header, then its rows while open (all open while filtering).
        std::vector<std::pair<std::size_t, std::uint32_t>> starts; // first display row, group slot
        std::size_t total = 0;
        for (const auto slot : s.outline_group_order)
        {
            const auto &g = s.outline_groups[slot];
            if (g.rows.empty())
                continue;
            starts.push_back({total, slot});
            total += 1 + ((filtering || s.outline_groups_open.contains(g.name)) ? g.rows.size() : 0);
        }
        if (!total)
            ImGui::TextDisabled("No matches");
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
        const float h = ImGui::GetFontSize() + m.space_s;
        ImGuiListClipper clipper;
        clipper.Begin(int(total), h);
        OutlineRow header;
        while (clipper.Step())
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
            {
                const auto group_at =
                    std::upper_bound(starts.begin(), starts.end(), std::size_t(row),
                                     [](std::size_t r, const auto &st) { return r < st.first; }) -
                    1;
                const auto &group = s.outline_groups[group_at->second];
                const std::size_t offset = std::size_t(row) - group_at->first;
                if (!offset)
                    header = {{}, group.name, 3, true, {}, group.count};
                const auto &item = offset ? group.rows[offset - 1] : header;
                if (item.kind == 3)
                {
                    const auto p = ImGui::GetCursorScreenPos();
                    const float w = std::max(1.f, ImGui::GetContentRegionAvail().x);
                    const auto &t = ui::tok();
                    ImGui::PushID(row);
                    if (ImGui::InvisibleButton("group", {w, h}))
                    {
                        if (!s.outline_groups_open.erase(item.label))
                            s.outline_groups_open.insert(item.label);
                    }
                    RSR_TUT_CONTROL_N("rebuild.editor.outliner.class.", item.label);
                    const bool open = !s.scene_filter.empty() || s.outline_groups_open.contains(item.label);
                    if (ImGui::IsItemHovered())
                        ImGui::GetWindowDrawList()->AddRectFilled(p, {p.x + w, p.y + h}, t.hover, m.radius_s);
                    studio_icon(open ? SI::Down : SI::Up, {p.x + m.space_m, p.y + h / 2}, m.space_l, t.dim);
                    const auto count = std::to_string(item.count);
                    const float cw = ImGui::CalcTextSize(count.c_str()).x + 1;
                    studio_text({p.x + w - cw - m.space_s, p.y}, cw, h, count.c_str(), t.dim);
                    ui::push_font_semibold();
                    studio_text({p.x + m.space_xl, p.y}, p.x + w - cw - m.space_s - m.space_l - (p.x + m.space_xl), h,
                                item.label.c_str(), t.text);
                    ui::pop_font();
                    ImGui::PopID();
                    continue;
                }
                std::string label = item.kind == 1 ? "Brush" : "Terrain", detail = std::to_string(item.id);
                SI glyph = SI::Box;
                const Entity *row_entity = item.kind ? nullptr : find_entity(s, item.id);
                if (row_entity)
                {
                    const auto &e = *row_entity;
                    label = e.property(is_editor_brush_group(e) ? "_editor_group_name" : "classname");
                    if (label.empty())
                        label = is_editor_brush_group(e) ? "Brush group" : "Entity";
                    auto name = e.property("targetname");
                    if (!name.empty())
                        detail = name;
                    glyph = rb_class_is_s3("prop", label)             ? SI::Prop
                            : rb_class_is_s3("lighting", label)       ? SI::Light
                            : rb_is_world_class_s3(label)             ? SI::Box
                            : rb_class_is_s3("trigger_volume", label) ? SI::Gameplay
                            : contains_text(label, "zipline")         ? SI::Zipline
                            : contains_text(label, "envmap")          ? SI::Decal
                                                                      : SI::Entity;
                }
                else if (item.kind == 2)
                {
                    label = item.label.substr(0, item.label.find(" #"));
                    glyph = SI::Sculpt;
                }
                const auto p = ImGui::GetCursorScreenPos();
                const float w = std::max(1.f, ImGui::GetContentRegionAvail().x);
                const auto &t = ui::tok();
                ImGui::PushID(row);
                if (ImGui::InvisibleButton("row", {w, h}))
                {
                    if (item.expandable && s.scene_filter.empty() &&
                        ImGui::GetIO().MousePos.x < p.x + m.space_l + m.control_h)
                    {
                        if (!s.outline_collapsed.erase(item.id))
                            s.outline_collapsed.insert(item.id);
                        s.outline_touched.push_back(item.id);
                    }
                    else
                    {
                        // The rows of every open group, also those scrolled out of view.
                        std::vector<ObjectId> shown;
                        for (const auto &start : starts)
                            if (const auto &g = s.outline_groups[start.second];
                                filtering || s.outline_groups_open.contains(g.name))
                                for (const auto &r : g.rows)
                                    shown.push_back(r.id);
                        scene_select(s, item.id, shown);
                    }
                }
                RSR_TUT_TARGET_N("rebuild.editor.outliner.row.", label);
                if (ImGui::IsItemHovered() || selected(s, item.id))
                    ImGui::GetWindowDrawList()->AddRectFilled(
                        p, {p.x + w, p.y + h}, selected(s, item.id) ? t.accent_soft : t.hover, m.radius_s);
                const float x = p.x + (item.kind == 1 ? 2 * m.space_l : m.space_l); // indented under the group header
                studio_icon(item.expandable && ImGui::IsItemHovered()
                                ? (s.outline_collapsed.contains(item.id) ? SI::Up : SI::Down)
                                : glyph,
                            {x + m.space_m, p.y + h / 2}, m.space_l, t.dim);
                const float labelWidth = ImGui::CalcTextSize(label.c_str()).x;
                const float available = p.x + w - x - m.space_xl - m.space_l;
                ui::push_font_mono();
                float dw = std::min(std::clamp(available - labelWidth, w * .18f, w * .45f),
                                    ImGui::CalcTextSize(detail.c_str()).x + 1);
                studio_text({p.x + w - dw - m.space_s, p.y}, dw, h, detail.c_str(), t.dim);
                ui::pop_font();
                studio_text({x + m.space_xl, p.y}, p.x + w - dw - x - m.space_xl - m.space_l, h, label.c_str(), t.text);
                if (ImGui::IsItemHovered())
                {
                    if (detail == std::to_string(item.id))
                        ImGui::SetTooltip("%s #%s", label.c_str(), detail.c_str());
                    else
                        ImGui::SetTooltip("%s  %s  #%llu", label.c_str(), detail.c_str(),
                                          static_cast<unsigned long long>(item.id));
                }
                ImGui::PopID();
            }
        ImGui::PopStyleVar();
    }
    ImGui::EndChild();
}
