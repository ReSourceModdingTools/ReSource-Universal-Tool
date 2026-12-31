float studio_header_height(float width)
{
    const auto &m = ui::met();
    // Leave room for both rows and for scrolling when a split narrows the viewport.
    return 2 * m.control_h + 2 * m.space_xs + studio_px(2) +
           (width < studio_px(1024) ? ImGui::GetStyle().ScrollbarSize : 0.f);
}
// A short how-to for the shape edit in progress, from the same guides the tool cards use. Draw list only: it never takes
// input away from the drag.
void draw_shape_guide(ModalOp op, ImVec2 at, ImRect r)
{
    const std::string_view key = op == ModalOp::Extrude ? "modal.extrude"
                                 : op == ModalOp::Inset ? "modal.inset"
                                                        : "modal.bevel";
    const auto *guide = std::ranges::find_if(tool_guides, [&](const ToolGuide &g) { return key == g.key; });
    if (guide == std::end(tool_guides))
        return;
    const auto &m = ui::met();
    const auto &t = ui::tok();
    constexpr float field_w = 220, field_h = 104;
    const float unit = m.scale, wrap = field_w * unit, pad = m.space_m, gap = m.space_s;
    const std::string how = guide_text(guide->how);
    ui::push_font_semibold();
    const ImVec2 what_size = ImGui::CalcTextSize(guide->what, nullptr, false, wrap);
    ui::pop_font();
    ui::push_font_small();
    const ImVec2 how_size = ImGui::CalcTextSize(how.c_str(), nullptr, false, wrap);
    ui::pop_font();
    const ImVec2 end{at.x + wrap + pad * 2, at.y + pad * 2 + field_h * unit + gap * 2 + what_size.y + how_size.y};
    if (end.x > r.Max.x || end.y > r.Max.y)
        return;
    auto *draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(at, end, ui::with_alpha(t.bg, .92f), m.radius_s);
    const ImVec2 origin{at.x + pad, at.y + pad};
    guide_drawing(draw, origin, unit, guide->before);
    guide_drawing(draw, origin, unit, "hM100 58h12M107 52l7 6-7 6");
    guide_drawing(draw, origin, unit, guide->after);
    float line = origin.y + field_h * unit + gap;
    ui::push_font_semibold();
    draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {origin.x, line}, t.text, guide->what, nullptr, wrap);
    ui::pop_font();
    line += what_size.y + gap;
    ui::push_font_small();
    draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {origin.x, line}, t.dim, how.c_str(), nullptr, wrap);
    ui::pop_font();
}
// Blender-style header: the running modal edit (delta or angle, axis/plane lock, keys), else element mode and hidden
// state.
// `right` is where the camera readout of the first row begins.
void draw_edit_ops_hud(State &s, ImRect r, float y, float h, bool floating, float right)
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
            std::snprintf(value, sizeof(value), "Move %s   X %.2f   Y %.2f   Z %.2f   distance %.2f", what, d.x, d.y, d.z,
                          length(d));
            text = std::string(value) + (e.lock_axis >= 0 ? std::string("   along global ") + axis_name(e.lock_axis)
                                         : e.lock_plane >= 0
                                             ? std::string("   on global ") + plane_name(e.lock_plane) + " plane"
                                             : std::string("   in view plane"));
        }
        else if (e.modal == ModalOp::Scale)
        {
            std::snprintf(value, sizeof(value), "Scale %s   X %.4g   Y %.4g   Z %.4g", what, e.scale.x, e.scale.y,
                          e.scale.z);
            text = value;
        }
        else if (!shape_op(e.modal))
        {
            std::snprintf(value, sizeof(value), "Rotate %s   %.1f deg", what, e.degrees);
            text = std::string(value) + (locked >= 0 ? std::string("   around global ") + axis_name(locked)
                                                     : std::string("   around view axis"));
        }
        if (!shape_op(e.modal) && !e.typed.empty())
            text += "   typed " + e.typed;
        hint = "Type a value    " + shortcut_label("modal.axis_x") + " / " + shortcut_label("modal.axis_y") + " / " +
               shortcut_label("modal.axis_z") + " axis    " + shortcut_label("modal.plane_yz") + " / " +
               shortcut_label("modal.plane_xz") + " / " + shortcut_label("modal.plane_xy") + " plane    " +
               shortcut_label("modal.confirm") + " confirm    " + shortcut_label("modal.cancel") + " / Esc cancel" +
               (e.modal == ModalOp::Rotate && e.typed.empty() && !e.typed_only ? "    " + shortcut_label("gizmo.snap") + " snap" : "");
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
    else if (e.armed.op != ModalOp::None)
    {
        if (e.armed.axis >= 0)
            dot = axis_colors[e.armed.axis];
        text = std::string(modal_name(e.armed.op)) + " selection   " +
               (e.armed.axis < 0 ? std::string("on all axes")
                                 : std::string(e.armed.op == ModalOp::Rotate ? "around global " : "along global ") +
                                       axis_name(e.armed.axis));
        hint = "Type a value    Drag the handle for the mouse    Esc cancel";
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
    // Beside the camera readout when it fits there, under it otherwise.
    if (x + ImGui::CalcTextSize(text.c_str()).x + m.space_xl + m.space_l > right - m.space_s)
        y += h + m.space_xs;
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
    if (shape_op(e.modal))
        draw_shape_guide(e.modal, {x, y + 2 * (h + m.space_xs)}, r);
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
    // Same view the picture is drawn with: a custom basis (roll, camera entities) carries its own angles.
    const Vec3 facing = s.camera.forward();
    const double pitch = std::asin(std::clamp(double(facing.z), -1., 1.)) * 57.2957795,
                 yaw = std::atan2(double(facing.y), double(facing.x)) * 57.2957795;
    // Fixed field widths keep the readout still while the numbers change.
    char fps[160];
    std::snprintf(fps, sizeof(fps), "%4.0f FPS  %5.1f ms   Pos %6.0f %6.0f %6.0f   Ang %4.0f %4.0f", io.Framerate,
                  io.Framerate > 0 ? 1000.f / io.Framerate : 0.f, double(s.camera.eye.x), double(s.camera.eye.y),
                  double(s.camera.eye.z), pitch, yaw);
    float h = studio_px(26), w = ImGui::CalcTextSize(fps).x + studio_px(36);
    draw->AddRectFilled({edge - w, y}, {edge, y + h}, ui::with_alpha(t.bg, .85f), h / 2);
    draw->AddCircleFilled({edge - w + m.space_m, y + h / 2}, 3.5f * m.scale, t.ok);
    studio_text({edge - w + m.space_xl, y}, w, h, fps, t.text);
    if (ImGui::IsMouseHoveringRect({edge - w, y}, {edge, y + h}))
    {
        ImGui::BeginTooltip();
        ImGui::Text("Camera position  %.2f, %.2f, %.2f", double(s.camera.eye.x), double(s.camera.eye.y),
                    double(s.camera.eye.z));
        ImGui::Text("View angles  pitch %.2f, yaw %.2f", pitch, yaw);
        ImGui::Text("Selected  %zu", s.editor.selection().size());
        ImGui::Text("%zu props with %.2fM triangles", s.canvas->visible_props(),
                    double(s.canvas->visible_prop_triangles()) / 1e6);
        const auto &c = s.canvas->culling_stats();
        if (c.ready)
            ImGui::Text("In view  %zu of %zu parts, %zu of %zu triangles", c.visible_chunks,
                        c.total_chunks, c.submitted_triangles, c.total_triangles);
        if (::rsr::tex_stream::enabled())
        {
            const auto ts = ::rsr::tex_stream::stats();
            ImGui::Text("Textures  %.0f of %.0f MiB   Graphics memory %.0f of %.0f MiB", double(ts.resident_bytes) / 1048576.,
                        double(ts.full_bytes) / 1048576., double(ts.vram_use) / 1048576.,
                        double(ts.vram_budget) / 1048576.);
            ImGui::Text("%u waiting, %u loading, %u made smaller", unsigned(ts.pending), unsigned(ts.in_flight),
                        unsigned(ts.demoted));
        }
        ImGui::EndTooltip();
    }
    draw_edit_ops_hud(s, r, y, h, floating, edge - w);
    ui::pop_font();
    ui::push_font_small();
    float bottom = r.Max.y - studio_px(floating ? 194 : 38);
    auto warning = [&](const char *text) {
        const float x = r.Min.x + (floating ? studio_px(364) : std::max(studio_px(56), layout_rt.overlay_left + m.space_s));
        studio_text({x, bottom}, r.Max.x - x - m.space_s, h, text, t.warn);
        bottom -= h;
    };
    if (s.sky_preview_active)
        warning("Sky preview. The game shows the built sky.");
    if (s.geometry().invalid_lights)
        warning((std::to_string(s.geometry().invalid_lights) + (s.geometry().invalid_lights == 1 ? " light has" : " lights have") +
                 " values that cannot be used. See View.")
                    .c_str());
    if (s.build_job && s.geometry_generation == 0)
        warning("Building viewport...");
    if (s.geometry().model_budget_deferred)
        warning((std::to_string(s.geometry().model_budget_deferred) +
                 (s.geometry().model_budget_deferred == 1 ? " model is" : " models are") +
                 " shown as a box: too many triangles at once. Select a box to load it first.")
                    .c_str());
    ui::pop_font();
    draw_loading_card(s, r);
}
void draw_viewport_hints(State &s, ImRect r)
{
    if (!layout_rt.hide_all && !s.flying)
        return;
    const std::string sculpt = "Drag to sculpt    " + shortcut_label("brush.invert") + " to lower    " +
                               shortcut_label("terrain.smaller") + " / " + shortcut_label("terrain.larger") + " size";
    ui::push_font_small();
    studio_text({r.Min.x + studio_px(12), r.Max.y - studio_px(32)}, r.GetWidth() - studio_px(24), ui::met().control_h,
                s.flying        ? "Flying    Release the right mouse button to edit"
                : s.sculpt_mode ? sculpt.c_str()
                                : "Right mouse + WASD to fly    Q/E up/down    Shift to boost    F to focus",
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
// The label of a measured line or angle, on a plate so it reads over any surface.
void mark_label(ImDrawList *d, ImVec2 center, const char *text)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    const ImVec2 size = ImGui::CalcTextSize(text), lo{center.x - size.x / 2, center.y - size.y / 2};
    d->AddRectFilled({lo.x - m.space_s, lo.y - m.space_xs}, {lo.x + size.x + m.space_s, lo.y + size.y + m.space_xs},
                     ui::with_alpha(t.bg, .85f), m.radius_s);
    d->AddText(lo, t.text, text);
}
// Beside the middle of the line, always on the left of its direction, so it does not jump sides while it is drawn.
void line_label(ImDrawList *d, ImVec2 a, ImVec2 b, const char *text)
{
    const auto &m = ui::met();
    const ImVec2 size = ImGui::CalcTextSize(text), along{b.x - a.x, b.y - a.y};
    const float run = std::hypot(along.x, along.y);
    const ImVec2 n = run > 0 ? ImVec2{along.y / run, -along.x / run} : ImVec2{0, -1};
    const float reach = m.space_m + std::abs(n.x) * (size.x / 2 + m.space_s) + std::abs(n.y) * (size.y / 2 + m.space_xs);
    mark_label(d, {(a.x + b.x) / 2 + n.x * reach, (a.y + b.y) / 2 + n.y * reach}, text);
}
// The angle at `corner` between the sides to `a` and `b`: an arc in their plane and its size.
void draw_angle_mark(State &s, Vec3 a, Vec3 corner, Vec3 b, ImVec2 origin, ImVec2 size)
{
    const double la = length(a - corner), lb = length(b - corner);
    if (!(la > 1e-6) || !(lb > 1e-6))
        return;
    const Vec3 u = (a - corner) * (1 / la), v = (b - corner) * (1 / lb);
    const double c = std::clamp(double(dot(u, v)), -1., 1.), angle = std::acos(c), radius = std::min(la, lb) * .35;
    Vec3 w = v - u * c;
    if (length(w) < 1e-6) // the sides are parallel: any plane through them holds the arc
        w = cross(u, std::abs(u.z) < .9 ? Vec3{0, 0, 1} : Vec3{1, 0, 0});
    w = normalized(w);
    const auto at = [&](double turn, double r) { return corner + (u * std::cos(turn) + w * std::sin(turn)) * r; };
    auto *d = ImGui::GetWindowDrawList();
    const auto &t = ui::tok();
    constexpr int steps = 32;
    ImVec2 last;
    bool shown = false;
    for (int i = 0; i <= steps; ++i)
    {
        ImVec2 p;
        const bool ok = project(s.camera, at(angle * i / steps, radius), origin, size, p);
        if (ok && shown)
            d->AddLine(last, p, t.accent, studio_px(2));
        last = p;
        shown = ok;
    }
    ImVec2 middle, center;
    if (!project(s.camera, at(angle / 2, radius), origin, size, middle) ||
        !project(s.camera, corner, origin, size, center))
        return;
    char label[32];
    std::snprintf(label, sizeof(label), "%.1f deg", angle * 57.29577951);
    const ImVec2 text = ImGui::CalcTextSize(label), out{middle.x - center.x, middle.y - center.y};
    const float run = std::hypot(out.x, out.y);
    const ImVec2 n = run > 0 ? ImVec2{out.x / run, out.y / run} : ImVec2{0, -1};
    const float reach = ui::met().space_m + std::abs(n.x) * text.x / 2 + std::abs(n.y) * text.y / 2;
    mark_label(d, {middle.x + n.x * reach, middle.y + n.y * reach}, label);
}
// Temporary viewport marks are kept out of the map and its undo history.
void studio_marks(State &s, bool &hovered, ImVec2 origin, ImVec2 size)
{
    auto &rt = layout_rt;
    const bool angle = rt.auxiliary_tool == 4;
    if (rt.auxiliary_tool != 1 && rt.auxiliary_tool != 2 && !angle) // 3 is the Annotate tool (map_editor_annotations.inl)
        return;
    auto &io = ImGui::GetIO();
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    {
        rt.auxiliary_tool = 0;
        rt.marks.clear();
        return;
    }
    std::optional<Vec3> live; // the angle point under the pointer, not placed yet
    if (hovered && !s.flying)
    {
        if (ImGui::IsMouseClicked(0) && (!angle || rt.marks.size() >= 3))
            rt.marks.clear();
        if (angle ? ImGui::IsMouseClicked(0) || (!rt.marks.empty() && rt.marks.size() < 3) : ImGui::IsMouseDown(0))
        {
            const double x = (io.MousePos.x - origin.x - size.x * .5) / (size.y * .8660254);
            const double y = -(io.MousePos.y - origin.y - size.y * .5) / (size.y * .8660254);
            auto ray = normalized(s.camera.forward() + s.camera.right() * x + s.camera.up() * y);
            auto hit = pick_surface(s.geometry(), s.camera.eye, ray, s.camera.forward());
            if (hit.id)
            {
                if (angle)
                {
                    if (ImGui::IsMouseClicked(0))
                        rt.marks.push_back(hit.position);
                    else
                        live = hit.position;
                }
                else if (rt.auxiliary_tool == 1 && rt.marks.size() == 2)
                    rt.marks.back() = hit.position;
                else if (rt.marks.size() < 4096)
                    rt.marks.push_back(hit.position);
            }
        }
        hovered = false;
    }
    auto *d = ImGui::GetWindowDrawList();
    if (angle)
    {
        auto points = rt.marks;
        if (live && points.size() < 3)
            points.push_back(*live);
        for (std::size_t i = 0; i < points.size(); ++i)
        {
            ImVec2 a, b;
            if (!project(s.camera, points[i], origin, size, a))
                continue;
            d->AddCircleFilled(a, studio_px(4), ui::tok().warn);
            if (i && project(s.camera, points[i - 1], origin, size, b))
                d->AddLine(b, a, ui::tok().warn, studio_px(2));
        }
        if (points.size() == 3)
            draw_angle_mark(s, points[0], points[1], points[2], origin, size);
        return;
    }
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
            line_label(d, a, b, label);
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
