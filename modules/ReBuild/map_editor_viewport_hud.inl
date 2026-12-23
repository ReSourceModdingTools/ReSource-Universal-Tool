float studio_header_height(float width)
{
    const auto &m = ui::met();
    // Leave room for both rows and for scrolling when a split narrows the viewport.
    return 2 * m.control_h + 2 * m.space_xs + studio_px(2) +
           (width < studio_px(1024) ? ImGui::GetStyle().ScrollbarSize : 0.f);
}
// Blender-style header: the running modal edit (delta or angle, axis/plane lock, keys), else element mode and hidden
// state.
void draw_edit_ops_hud(State &s, ImRect r, float y, float h, bool floating)
{
    const auto &e = s.edit_ops;
    const auto &m = ui::met();
    const auto &t = ui::tok();
    auto *draw = ImGui::GetWindowDrawList();
    std::string text, hint;
    ImU32 dot = t.accent;
    char value[160];
    if (e.modal != ModalOp::None)
    {
        const int locked = e.lock_axis >= 0 ? e.lock_axis : e.lock_plane;
        if (locked >= 0)
            dot = axis_colors[locked];
        const char *what = e.modal_elements ? (e.mode == ElementMode::Vertex ? "vertices"
                                               : e.mode == ElementMode::Edge ? "edges"
                                                                             : "faces")
                                            : "selection";
        if (e.modal == ModalOp::Move)
        {
            const Vec3 d = e.modal_elements ? e.delta : s.drag;
            std::snprintf(value, sizeof(value), "Move %s   D %.2f | %.2f | %.2f  (%.2f)", what, d.x, d.y, d.z,
                          length(d));
            text = std::string(value) + (e.lock_axis >= 0 ? std::string("   along global ") + axis_name(e.lock_axis)
                                         : e.lock_plane >= 0
                                             ? std::string("   on global ") + plane_name(e.lock_plane) + " plane"
                                             : std::string("   in view plane"));
        }
        else if (!shape_op(e.modal))
        {
            std::snprintf(value, sizeof(value), "Rotate %s   %.1f deg", what, e.degrees);
            text = std::string(value) + (locked >= 0 ? std::string("   around global ") + axis_name(locked)
                                                     : std::string("   around view axis"));
        }
        hint = shortcut_label("modal.axis_x") + " / " + shortcut_label("modal.axis_y") + " / " +
               shortcut_label("modal.axis_z") + " axis    " + shortcut_label("modal.plane_yz") + " / " +
               shortcut_label("modal.plane_xz") + " / " + shortcut_label("modal.plane_xy") + " plane    " +
               shortcut_label("modal.confirm") + " confirm    " + shortcut_label("modal.cancel") + " / Esc cancel" +
               (e.modal == ModalOp::Rotate ? "    " + shortcut_label("gizmo.snap") + " snap" : "");
        if (shape_op(e.modal))
        {
            std::snprintf(value, sizeof(value), "%s %s   %.2f u", shape_name(e.modal), what, e.shape.amount);
            text = value;
            if (!e.shape.typed.empty())
                text += "   typed " + e.shape.typed;
            if (!e.shape.error.empty())
                text += "   " + e.shape.error;
            hint = "Drag or type a distance    " + shortcut_label("modal.confirm") + " confirm    " +
                   shortcut_label("modal.cancel") + " / Esc cancel";
        }
    }
    else
    {
        // Blend painting shows its own title and keys (blend_paint::viewport).
        if (const auto *tool = s.material_paint_mode ? nullptr : active_tool(s))
        {
            text = tool->name;
            if (e.mode == ElementMode::Face)
                text += "   " + std::to_string(e.faces.size() + e.mesh_faces.size()) + " selected";
            else if (e.mode != ElementMode::Object)
                text += "   " + std::to_string(e.elements.size()) + " selected";
            if (tool->usage)
                hint = tool->usage(s);
        }
        if (!s.hidden_objects.empty())
            text += (text.empty() ? "" : "    ") + std::to_string(s.hidden_objects.size()) + " hidden (" +
                    shortcut_label("view.unhide_all") + ")";
        if (e.overlays_hidden)
            text +=
                (text.empty() ? "" : "    ") + std::string("Overlays off (") + shortcut_label("view.overlays") + ")";
    }
    if (text.empty())
        return;
    const float x = r.Min.x + (floating ? studio_px(364) : std::max(studio_px(56), layout_rt.overlay_left + m.space_s)),
                room = std::max(1.f, r.Max.x - x - studio_px(floating ? 372 : 180));
    auto pill = [&](float top, const std::string &line, ImU32 color, bool marker) {
        const float w = std::min(room, ImGui::CalcTextSize(line.c_str()).x + (marker ? m.space_xl : 0.f) + m.space_l);
        draw->AddRectFilled({x, top}, {x + w, top + h}, ui::with_alpha(t.bg, .85f), h / 2);
        if (marker)
            draw->AddCircleFilled({x + m.space_m, top + h / 2}, 3.5f * m.scale, dot);
        studio_text({x + (marker ? m.space_xl : m.space_s), top}, w - (marker ? m.space_xl : m.space_s), h,
                    line.c_str(), color);
    };
    pill(y, text, t.text, true);
    if (!hint.empty())
        pill(y + h + m.space_xs, hint, t.dim, false);
}
// Loading status: a card in the middle of the viewport. Draw list only, so it never takes input. Short work (an edit
// rebuilding geometry) finishes before the delay and does not flash it.
void draw_loading_card(State &s, ImRect r)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    const auto bg = background_loading(s);
    static double since = -1;
    // The loading screen shows the same status while it covers the viewport.
    if (!bg.active || loading_screen.blocks_input() || ((bg.streaming || s.flying) && !map_editor_host_load.loading))
    {
        since = -1;
        return;
    }
    const double now = ImGui::GetTime();
    if (since < 0 || now < since)
        since = now;
    if (now - since < .25)
        return;
    const std::string &text = bg.text;
    const float progress = bg.progress;
    auto *d = ImGui::GetWindowDrawList();
    const float line = ImGui::GetTextLineHeight(), pad = m.space_l, bar_h = studio_px(8);
    const float text_w = ImGui::CalcTextSize(text.c_str()).x;
    const float w = std::min(std::max(studio_px(420), text_w + pad * 2), r.GetWidth() - pad * 2);
    if (w <= pad * 2)
        return;
    const float h = pad * 2 + line + m.space_m + bar_h;
    const ImVec2 min{std::floor(r.GetCenter().x - w / 2), std::floor(r.GetCenter().y - h / 2)};
    const ImVec2 max{min.x + w, min.y + h};
    d->AddRectFilled(min, max, ui::with_alpha(t.bg, .94f), studio_px(6));
    d->AddRect(min, max, t.accent, studio_px(6), 0, studio_px(1));
    studio_text({min.x + std::max(pad, (w - text_w) / 2), min.y + pad}, w - pad * 2, line, text.c_str(), t.text);
    const float left = min.x + pad, width = w - pad * 2, top = min.y + pad + line + m.space_m;
    d->AddRectFilled({left, top}, {left + width, top + bar_h}, t.line);
    if (progress >= 0)
        d->AddRectFilled({left, top}, {left + width * std::clamp(progress, 0.f, 1.f), top + bar_h}, t.accent);
    else
    {
        // Unknown total: a quarter-width segment sweeps the track.
        const float seg = width / 4, x = left - seg + float(std::fmod(now * .75, 1.)) * (width + seg);
        d->AddRectFilled({std::max(left, x), top}, {std::min(left + width, x + seg), top + bar_h}, t.accent);
    }
}
void draw_viewport_hud(State &s, ImRect r)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    auto *draw = ImGui::GetWindowDrawList();
    const bool floating = map_layout::floating() && !layout_rt.hide_all;
    const float y = r.Min.y + (layout_rt.hide_all ? m.space_s
                               : floating         ? studio_px(150)
                                                  : studio_header_height(r.GetWidth()));
    const float edge = r.Max.x - studio_px(floating && !layout_rt.slot_hidden[int(Slot::Right)] ? 372 : 10);
    const auto &io = ImGui::GetIO();
    ui::push_font_mono();
    char fps[80];
    std::snprintf(fps, sizeof(fps), floating ? "%.0f FPS" : "%.0f FPS   %.1f ms", io.Framerate,
                  io.Framerate > 0 ? 1000.f / io.Framerate : 0.f);
    float h = studio_px(26), w = ImGui::CalcTextSize(fps).x + studio_px(36);
    draw->AddRectFilled({edge - w, y}, {edge, y + h}, ui::with_alpha(t.bg, .85f), h / 2);
    draw->AddCircleFilled({edge - w + m.space_m, y + h / 2}, 3.5f * m.scale, t.ok);
    studio_text({edge - w + m.space_xl, y}, w, h, fps, t.text);
    if (ImGui::IsMouseHoveringRect({edge - w, y}, {edge, y + h}))
    {
        ImGui::BeginTooltip();
        ImGui::Text("Cam Pos  %.0f, %.0f, %.0f", s.camera.eye.x, s.camera.eye.y, s.camera.eye.z);
        ImGui::Text("Cam Ang  %.0f, %.0f, 0", s.camera.pitch * 57.2957795, s.camera.yaw * 57.2957795);
        ImGui::Text("Selected  %zu", s.editor.selection().size());
        ImGui::Text("%zu props, %.2fM prop tris", s.canvas->visible_props(),
                    double(s.canvas->visible_prop_triangles()) / 1e6);
        const auto &c = s.canvas->culling_stats();
        if (c.ready)
            ImGui::Text("GPU frustum  %zu / %zu chunks   %zu / %zu triangles submitted", c.visible_chunks,
                        c.total_chunks, c.submitted_triangles, c.total_triangles);
        if (::rsr::tex_stream::enabled())
        {
            const auto ts = ::rsr::tex_stream::stats();
            ImGui::Text("Textures  %.0f / %.0f MiB   VRAM %.0f / %.0f MiB", double(ts.resident_bytes) / 1048576.,
                        double(ts.full_bytes) / 1048576., double(ts.vram_use) / 1048576.,
                        double(ts.vram_budget) / 1048576.);
            ImGui::Text("%u pending, %u in flight, %u demoted", unsigned(ts.pending), unsigned(ts.in_flight),
                        unsigned(ts.demoted));
        }
        ImGui::EndTooltip();
    }
    draw_edit_ops_hud(s, r, y, h, floating);
    ui::pop_font();
    ui::push_font_small();
    float bottom = r.Max.y - studio_px(floating ? 194 : 38);
    auto warning = [&](const char *text) {
        const float x = r.Min.x + (floating ? studio_px(364) : std::max(studio_px(56), layout_rt.overlay_left + m.space_s));
        studio_text({x, bottom}, r.Max.x - x - m.space_s, h, text, t.warn);
        bottom -= h;
    };
    if (s.sky_preview_active)
        warning("Projected sky preview / editor only");
    if (s.geometry().invalid_lights)
        warning(("Point-light preview  " + std::to_string(s.geometry().invalid_lights) + " invalid lights. See View.")
                    .c_str());
    if (s.build_job && s.geometry_generation == 0)
        warning("Building viewport...");
    if (s.geometry().model_budget_deferred)
        warning(("Model bounds  " + std::to_string(s.geometry().model_budget_deferred) +
                 " budget. Select bounds to prioritize.")
                    .c_str());
    ui::pop_font();
    draw_loading_card(s, r);
}
void draw_viewport_hints(State &s, ImRect r)
{
    if (!layout_rt.hide_all && !s.flying)
        return;
    ui::push_font_small();
    studio_text({r.Min.x + studio_px(12), r.Max.y - studio_px(32)}, r.GetWidth() - studio_px(24), ui::met().control_h,
                s.flying        ? "FLYING    Release RMB to edit"
                : s.sculpt_mode ? "Drag to brush    Ctrl to lower    [ / ] radius"
                                : "RMB + WASD to fly    Q/E up/down    Shift to boost    F to focus",
                ui::tok().text);
    ui::pop_font();
}
void draw_menu_status(State &s, ImVec2 p, float width)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    const float h = ImGui::GetTextLineHeight();
    if (width < m.control_h)
        return;
    std::string info = std::to_string(s.editor.selection().size()) + " selected";
    if (s.apex_s3_import)
        info += "    Apex Season 3";
    float right = ImGui::CalcTextSize(info.c_str()).x + m.space_s;
    // The asset readout takes priority over the selection info when the bar is narrow.
    bool chip_hovered = false;
    const auto bg = background_loading(s);
    if (const auto chip = asset_status_label(s, bg); !chip.empty())
    {
        const float chip_w = std::min(width, ImGui::CalcTextSize(chip.c_str()).x + m.space_s);
        const bool keep_info = chip_w + m.space_l + right < width;
        const float x = p.x + width - chip_w - (keep_info ? right + m.space_l : 0.f);
        chip_hovered = draw_asset_status_chip(s, bg, chip, {x, p.y}, chip_w, h);
        if (!keep_info)
        {
            info.clear();
            right = 0;
        }
        right += chip_w + m.space_l;
    }
    if (!chip_hovered && ImGui::IsMouseHoveringRect(p, {p.x + width, p.y + h}) && ImGui::IsWindowHovered())
    {
        ImGui::BeginTooltip();
        ImGui::TextWrapped("%s", s.status.c_str());
        ImGui::Text("%s    Grid %.0f    Snap %s", info.c_str(), double(s.grid), s.move_grid ? "on" : "off");
        ImGui::TextUnformatted(s.paint_mode ? "Click to paint. Esc exits."
                               : s.face_mode
                                   ? "Click a face. Esc exits."
                               : s.sculpt_mode ? "Drag to sculpt. Ctrl lowers. [ ] radius."
                               : s.authoring != AuthoringMode::None
                                   ? "Drag to paint. Esc exits."
                                   : "Drag to move or select. Alt skips snap.");
        ImGui::TextUnformatted("RMB + WASD fly    F focus");
        ImGui::EndTooltip();
    }
    std::string status = s.status;
    if (s.face_mode && (status == "Select mode" || status.starts_with("Face selected")))
        status = s.selected_face ? "Face mode, 1 face selected" : "Face mode";
    if (right + m.space_l < width)
        studio_text(p, width - right - m.space_l, h, status.c_str(), t.dim);
    const float info_w = ImGui::CalcTextSize(info.c_str()).x + m.space_s;
    if (!info.empty() && info_w < width)
        studio_text({p.x + width - info_w, p.y}, info_w, h, info.c_str(), t.dim);
}
// Temporary viewport marks are kept out of the map and its undo history.
void studio_marks(State &s, bool &hovered, ImVec2 origin, ImVec2 size)
{
    auto &rt = layout_rt;
    if (rt.auxiliary_tool != 1 && rt.auxiliary_tool != 2) // 3 is the Annotate tool (map_editor_annotations.inl)
        return;
    auto &io = ImGui::GetIO();
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    {
        rt.auxiliary_tool = 0;
        rt.marks.clear();
        return;
    }
    if (hovered && !s.flying)
    {
        if (ImGui::IsMouseClicked(0))
            rt.marks.clear();
        if (ImGui::IsMouseDown(0))
        {
            const double x = (io.MousePos.x - origin.x - size.x * .5) / (size.y * .8660254);
            const double y = -(io.MousePos.y - origin.y - size.y * .5) / (size.y * .8660254);
            auto ray = normalized(s.camera.forward() + s.camera.right() * x + s.camera.up() * y);
            auto hit = pick_surface(s.geometry(), s.camera.eye, ray, s.camera.forward());
            if (hit.id)
            {
                if (rt.auxiliary_tool == 1 && rt.marks.size() == 2)
                    rt.marks.back() = hit.position;
                else if (rt.marks.size() < 4096)
                    rt.marks.push_back(hit.position);
            }
        }
        hovered = false;
    }
    auto *d = ImGui::GetWindowDrawList();
    for (std::size_t i = 1; i < rt.marks.size(); ++i)
    {
        ImVec2 a, b;
        if (!project(s.camera, rt.marks[i - 1], origin, size, a) || !project(s.camera, rt.marks[i], origin, size, b))
            continue;
        d->AddLine(a, b, ui::tok().warn, studio_px(2));
        if (rt.auxiliary_tool == 1)
        {
            char label[64];
            std::snprintf(label, sizeof(label), "%.1f units", length(rt.marks[i] - rt.marks[i - 1]));
            d->AddText(b, ui::tok().text, label);
        }
    }
}
void draw_log_panel(State &s)
{
    bool first = true;
    if (const auto bg = background_loading(s); bg.active)
    {
        ImGui::TextColored({.88f, .72f, .38f, 1}, "%s", bg.text.c_str());
        first = false;
    }
    for (auto it = layout_rt.log.rbegin(); it != layout_rt.log.rend(); ++it)
    {
        rsr::ui::log_entry_separator(first);
        first = false;
        ImGui::TextWrapped("%s", it->c_str());
    }
}
void draw_stats_panel(State &s)
{
    const auto &io = ImGui::GetIO();
    ImGui::Text("%.0f FPS  %.1f ms", io.Framerate, io.Framerate > 0 ? 1000.f / io.Framerate : 0.f);
    ImGui::Text("%zu props  %.2fM triangles", s.canvas ? s.canvas->visible_props() : std::size_t{},
                s.canvas ? double(s.canvas->visible_prop_triangles()) / 1e6 : 0.);
    ImGui::Text("Camera %.0f %.0f %.0f", s.camera.eye.x, s.camera.eye.y, s.camera.eye.z);
}
