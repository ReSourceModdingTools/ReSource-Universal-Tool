// RePort Shaders lane menus, and the preview stage it shares with ReShader. Included within universal_shader_ui.inl.
/* File, Batch, Tools, View and Help menus of the RePort Shaders lane. */
void reshader_menus(ShaderWorkspace &w)
{
    if (ui::header_menu_begin("File"))
    {
        if (ImGui::MenuItem("Open batch..."))
            w.cmd = ShaderCmd::OpenBatch;
        if (ImGui::MenuItem("Save batch as..."))
            w.cmd = ShaderCmd::SaveBatchAs;
        if (ImGui::MenuItem("Convert one shader"))
        {
            w.props = true;
            w.propsTab = 2;
        }
        if (ImGui::MenuItem("Load example batch"))
            w.cmd = ShaderCmd::LoadExample;
        ImGui::Separator();
        if (ImGui::MenuItem("Convert shader file..."))
            w.cmd = ShaderCmd::ConvertShader;
        if (ImGui::MenuItem("Open output folder", nullptr, false, !w.reportPath.empty()))
            w.cmd = ShaderCmd::OpenOutput;
        if (ImGui::MenuItem("Open batch report", nullptr, false, !w.reportPath.empty()))
            w.cmd = ShaderCmd::OpenReport;
        ui::header_menu_end();
    }
    if (ui::header_menu_begin("Batch"))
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
    if (ui::header_menu_begin("Tools"))
    {
        if (ImGui::MenuItem("Edit parameters"))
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
        if (ImGui::MenuItem("Jobs list", "Shift B", w.shelf))
            w.shelf = !w.shelf;
        if (ImGui::MenuItem("Properties", "N", w.props))
            w.props = !w.props;
        if (ImGui::MenuItem("Cube preview", nullptr, w.mesh == 1))
            w.mesh = w.mesh == 1 ? 0 : 1;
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
