// RePort Shaders lane and Buffers command row and viewport controls. Included within universal_shader_ui.inl.
/* File, Batch, View and Help menus: in the Buffers area header, and in the RePort Shaders lane command row. */
void reshader_menus(ShaderWorkspace &w, bool uber)
{
    if (ui::header_menu_begin("File"))
    {
        if (ImGui::MenuItem("Open batch..."))
            w.cmd = ShaderCmd::OpenBatch;
        if (uber)
            RSR_TUT_TARGET("buffers.menu.open_batch");
        if (ImGui::MenuItem("Save batch as..."))
            w.cmd = ShaderCmd::SaveBatchAs;
        if (uber)
            RSR_TUT_TARGET("buffers.menu.save_batch");
        if (!uber && ImGui::MenuItem("Convert one shader"))
        {
            w.props = true;
            w.propsTab = 2;
        }
        if (ImGui::MenuItem("Load example batch"))
            w.cmd = ShaderCmd::LoadExample;
        if (uber)
            RSR_TUT_TARGET("buffers.menu.example_batch");
        ImGui::Separator();
        if (ImGui::MenuItem("Convert shader file..."))
            w.cmd = ShaderCmd::ConvertShader;
        if (uber)
            RSR_TUT_TARGET("buffers.menu.convert");
        if (ImGui::MenuItem("Open output folder", nullptr, false, !w.reportPath.empty()))
            w.cmd = ShaderCmd::OpenOutput;
        if (uber)
            RSR_TUT_TARGET("buffers.menu.output");
        if (ImGui::MenuItem("Open batch report", nullptr, false, !w.reportPath.empty()))
            w.cmd = ShaderCmd::OpenReport;
        if (uber)
            RSR_TUT_TARGET("buffers.menu.report");
        ui::header_menu_end();
    }
    if (!uber && ui::header_menu_begin("Batch"))
    {
        if (ImGui::MenuItem("Run all", "Ctrl Enter", false, !w.runPhase && !w.batch["jobs"].Empty()))
            w.cmd = ShaderCmd::RunAll;
        if (ImGui::MenuItem("Cancel jobs", nullptr, false, w.runPhase != 0))
            w.cmd = ShaderCmd::CancelRun;
        if (ImGui::MenuItem("Run settings"))
        {
            w.props = true;
            w.propsTab = 1;
        }
        ImGui::Separator();
        if (ImGui::MenuItem("New job", "Ctrl N"))
            w.cmd = ShaderCmd::NewJob;
        if (ImGui::MenuItem("Add from file..."))
            w.cmd = ShaderCmd::AddJobs;
        if (ImGui::MenuItem("Convert this job", nullptr, false, w.job >= 0 && !w.runPhase))
            w.cmd = ShaderCmd::RunJob;
        if (ImGui::MenuItem("Inspect source contract", nullptr, false, w.job >= 0))
            w.cmd = ShaderCmd::InspectJob;
        if (ImGui::MenuItem("Remove job", nullptr, false, w.job >= 0))
            w.cmd = ShaderCmd::RemoveJob;
        ImGui::Separator();
        if (ImGui::MenuItem("Open batch..."))
            w.cmd = ShaderCmd::OpenBatch;
        if (ImGui::MenuItem("Save batch as..."))
            w.cmd = ShaderCmd::SaveBatchAs;
        if (ImGui::MenuItem("Load example"))
            w.cmd = ShaderCmd::LoadExample;
        ui::header_menu_end();
    }
    if (!uber && ui::header_menu_begin("Tools"))
    {
        if (ImGui::MenuItem("Edit Uber"))
            w.pendingSpace = 1;
        if (ImGui::MenuItem("Convert one shader"))
        {
            w.props = true;
            w.propsTab = 2;
        }
        if (ImGui::MenuItem("Log"))
            w.bench = 1;
        ui::header_menu_end();
    }
    if (ui::header_menu_begin("View"))
    {
        ImGui::MenuItem("Application menus and ribbon", nullptr, &w.showShell);
        if (uber)
            RSR_TUT_TARGET("buffers.menu.shell");
        if (!uber && ImGui::MenuItem("Jobs list", "Shift B", w.shelf))
            w.shelf = !w.shelf;
        if (ImGui::MenuItem("Properties", "N", w.props))
            w.props = !w.props;
        if (uber)
            RSR_TUT_CONTROL("buffers.menu.properties");
        if (ImGui::MenuItem("Cube preview", nullptr, w.mesh == 1))
            w.mesh = w.mesh == 1 ? 0 : 1;
        if (uber)
            RSR_TUT_CONTROL("buffers.menu.cube");
        ui::header_menu_end();
    }
    if (ui::header_menu_begin("Help"))
    {
        ImGui::TextUnformatted("Wheel to zoom, drag to pan, F to fit");
        ImGui::TextUnformatted("O to orbit, L to rotate light, Home to reset");
        ImGui::TextUnformatted("N for properties, Shift B for jobs");
        if (ImGui::MenuItem("Search commands and settings", "F3"))
            ui::palette::open();
        ui::header_menu_end();
    }
}
void reshader_commands(State &s, ShaderWorkspace &w)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    const float width = ImGui::GetContentRegionAvail().x;
    const float right = ImGui::GetCursorScreenPos().x + width - m.space_m;
    ui::area_header_row2_begin("reshader-commands");
    /* Buffers: "Shaders" opens the shader designer (shader_set_uber_tab(s, false) -> ShadersPage). */
    static const char *const spaces[] = {"Shaders", "Uber buffer"};
    static const ui::Icon icons[] = {ui::Icon::ReShader, ui::Icon::Buffers};
    int space = 1;
    if (ui::segmented("workspace", &space, spaces, 2, icons))
        w.pendingSpace = space;

    const bool busy = s.running || !s.queue.empty();
    char status[64];
    if (busy)
        std::snprintf(status, sizeof(status), "Running");
    else
        std::snprintf(status, sizeof(status), "%u edits", w.edits.MemberCount());
    const auto chipWidth = [&](const char *label) {
        return ImGui::CalcTextSize(label).x + 2 * m.space_s;
    };
    const float tail = right - chipWidth(status);
    const char *route = "TF|2 (R2) to Apex Season 3";
    if (tail - ImGui::GetCursorScreenPos().x > chipWidth(route) + 330 * m.scale)
    {
        ui::header_gap();
        ui::chip(route, ui::Tone::Dim);
    }

    // Centre the search target in the free span, even when the error count changes.
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float gap = tail - start.x - m.space_s;
    const float searchText = ImGui::CalcTextSize("Search commands and settings").x;
    const float full = std::max(300 * m.scale, searchText + m.control_h + 70 * m.scale);
    const float sw = std::min(full, gap);
    if (sw >= m.icon_button)
    {
        const ImVec2 p{start.x + (gap - sw) * .5f, start.y};
        ImGui::SetCursorScreenPos(p);
        if (ImGui::InvisibleButton("Search commands and settings", {sw, m.control_h}))
            ui::palette::open();
        RSR_TUT_CONTROL("buffers.search");
        auto *d = ImGui::GetWindowDrawList();
        d->AddRectFilled(p, {p.x + sw, p.y + m.control_h}, ImGui::IsItemHovered() ? t.hover : t.bg, m.radius_m);
        ui::draw_icon(d, ui::Icon::Search, {p.x + m.space_l, p.y + m.control_h * .5f}, m.type_small, t.dim);
        const float y = p.y + (m.control_h - ImGui::GetFontSize()) * .5f;
        if (sw >= full)
        {
            const float key = p.x + sw - 55 * m.scale;
            d->AddRectFilled({key, p.y + m.space_xs}, {p.x + sw - m.space_xs, p.y + m.control_h - m.space_xs}, t.raised,
                             m.radius_s);
            d->AddText({key + m.space_xs, y}, t.dim, "F3");
        }
        if (sw > 95 * m.scale)
            shader_text(d, {p.x + m.control_h, y}, t.dim, sw >= full ? "Search commands and settings" : "Search",
                        p.x + sw - (sw >= full ? 58 * m.scale : m.space_s));
    }
    ImGui::SetCursorScreenPos({std::max(start.x, tail), start.y});
    ui::chip(status, busy ? ui::Tone::Accent : ui::Tone::Dim);
    ui::area_header_row2_end();
}

void reshader_backdrop(const ImRect &bb)
{
    auto *d = ImGui::GetWindowDrawList();
    d->AddRectFilled(bb.Min, bb.Max, IM_COL32(26, 28, 32, 255));
    const ImVec2 c = bb.GetCenter();
    const float rx = bb.GetWidth() * .56f, ry = bb.GetHeight() * .69f;
    for (int i = 72; i > 0; --i)
    {
        const float f = i / 72.f;
        const int shade = int((1.f - f) * 33);
        d->AddEllipseFilled(c, {rx * f, ry * f}, IM_COL32(26 + shade, 28 + shade, 32 + shade + shade / 6, 255), 0, 96);
    }
}

void reshader_grid(const ImRect &bb)
{
    auto *d = ImGui::GetWindowDrawList();
    const auto color = ui::with_alpha(ui::tok().text, .034f);
    const float h = bb.GetHeight() * .14f, cx = bb.GetCenter().x;
    for (int i = 0; i <= 10; ++i)
    {
        const float z = i / 10.f, y = bb.Max.y - h * (2 * z - z * z);
        d->AddLine({bb.Min.x, y}, {bb.Max.x, y}, color);
    }
    const float step = 40 * ui::met().scale;
    for (float x = 0; x < bb.GetWidth(); x += step)
        for (float sign : {-1.f, 1.f})
            d->AddLine({cx + sign * x, bb.Max.y}, {cx + sign * x * .55f, bb.Max.y - h}, color);
}

ShaderMaterialPreview reshader_material(const ShaderWorkspace &w, const ShaderJobView *job = nullptr,
                                        bool output = false)
{
    ShaderMaterialPreview mp;
    if (job)
    {
        const auto &surface = output ? job->outputSurface : job->sourceSurface;
        mp.albedo = surface.albedo;
        mp.normal = surface.normal;
        mp.gloss = surface.gloss;
        mp.spec = surface.spec;
        mp.ao = surface.ao;
        for (int k = 0; k < 3; ++k)
            mp.tint[k] = surface.tint[k];
        mp.gloss_scale = surface.glossScale;
    }
    mp.cutout = true;
    mp.shape = w.mesh;
    mp.orbit = w.orbit;
    mp.light = w.light;
    mp.flat = w.flat;
    return mp;
}

void reshader_toolbar(ShaderWorkspace &w, const ImRect &bb)
{
    const auto &m = ui::met();
    const float width = bb.GetWidth(), pad = m.space_s, h = m.control_h;
    const auto at = [&](float x, float y) {
        ImGui::SetCursorScreenPos({bb.Min.x + x, bb.Min.y + y});
    };
    const bool compact = width < 1040 * m.scale;
    const float y = pad;
    at(pad, y);
    if (!compact)
    {
        if (ui::secondary_button("Material preview", ui::Icon::ChevronDown))
            ImGui::OpenPopup("preview-options");
        if (ImGui::BeginPopup("preview-options"))
        {
            if (ImGui::MenuItem("Sphere", nullptr, w.mesh == 0))
                w.mesh = 0;
            if (ImGui::MenuItem("Cube", nullptr, w.mesh == 1))
                w.mesh = 1;
            ImGui::Checkbox("Flat lighting", &w.flat);
            ImGui::Checkbox("Floor grid", &w.grid);
            ImGui::EndPopup();
        }
        ImGui::SameLine(0, m.space_l);
        if (ui::link_button("View"))
            w.props = !w.props;
        RSR_TUT_CONTROL("buffers.view.side");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Toggle properties (N)");
        ImGui::SameLine(0, m.space_l);
    }
    if (compact && ui::icon_button("fields", ui::Icon::Buffers, "Uber buffer fields"))
    {
        w.props = true;
        w.uberTab = 0;
    }
    const float button = compact ? m.icon_button : 94 * m.scale;
    at(width - pad - m.icon_button - 2 * (button + pad), y);
    const ui::Icon mesh = w.mesh ? ui::Icon::Cube : ui::Icon::Sphere;
    if (compact ? ui::icon_button("shape", mesh, "Switch sphere and cube")
                : ui::secondary_button(w.mesh ? "Cube" : "Sphere", mesh, {button, h}))
        w.mesh = 1 - w.mesh;
    RSR_TUT_TARGET("buffers.view.shape");
    ImGui::SameLine(0, pad);
    if (compact ? ui::icon_button("lighting", ui::Icon::Sun, "Switch studio and flat lighting", !w.flat)
                : ui::secondary_button(w.flat ? "Flat" : "Studio", ui::Icon::Sun, {button, h}))
        w.flat = !w.flat;
    RSR_TUT_TARGET("buffers.view.lighting");
    ImGui::SameLine(0, pad);
    const auto tool = [&](const char *id, ui::Icon icon, const char *tip, bool selected) {
        const auto pos = ImGui::GetCursorScreenPos();
        const bool clicked = ImGui::InvisibleButton(id, {m.icon_button, m.icon_button});
        RSR_TUT_CONTROL_N("buffers.view.", id);
        const auto &t = ui::tok();
        auto *draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(pos, ImGui::GetItemRectMax(),
                            selected                 ? t.accent
                            : ImGui::IsItemHovered() ? t.hover
                                                     : t.raised,
                            m.radius_m);
        ui::draw_icon(draw, icon, {pos.x + m.icon_button * .5f, pos.y + m.icon_button * .5f}, m.type_small,
                      selected ? t.on_accent : t.dim);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", tip);
        return clicked;
    };
    if (tool("grid", ui::Icon::Grid, "Floor grid", w.grid))
        w.grid = !w.grid;

    const float top = std::max(76 * m.scale, y + h + pad);
    at(pad, top);
    if (tool("orbit", ui::Icon::Eye, "Orbit a step (O)", !w.lightTool))
    {
        w.orbit = (w.orbit + 1) % 12;
        w.lightTool = false;
    }
    at(pad, top + h + m.scale);
    if (tool("light", ui::Icon::Sun, "Rotate light (L)", w.lightTool))
    {
        w.light = (w.light + 1) % 12;
        w.lightTool = true;
        w.flat = false;
    }
    at(pad, top + h * 2 + pad);
    if (tool("frame", ui::Icon::Maximize, "Frame preview (Home)", false))
        w.framePreview();
}
