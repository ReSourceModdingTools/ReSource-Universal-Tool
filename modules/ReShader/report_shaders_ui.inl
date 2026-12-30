// RePort shader conversion UI (legacy ReShader layout) and the Buffers (Uber) page.
// Merge 2026-12-19 split (research/merge-20261219/SPEC.md). Owner: P3 RePort shaders. Included by universal_shader_ui.inl in a fixed order.

/* ---------------------------------------------------------------- ReShader: Shaders and Uber buffer workspaces */
#include "universal_reshader_layout.inl"

void reshader_header(State &s, ShaderWorkspace &w)
{
    ui::Module next = ui::Module::ReShader;
    ui::area_header_begin("reshader-header", ui::Module::ReShader, &next);
    reshader_menus(w, true);
    ui::HeaderTail tail{};
    tail.primary_label = "Export .uber";
    tail.primary_icon = ui::Icon::Download;
    tail.primary_enabled = true;
    if (ui::area_header_end(tail) & ui::HeaderPrimaryClicked)
        w.cmd = ShaderCmd::ExportUber;
    reshader_commands(s, w);
    if (next != ui::Module::ReShader)
        w.pendingModule = int(next);
}
bool shader_native_request(const ShaderLibraryItem &it, MaterialPreviewShape shape, MaterialPreviewRequest &r); // same
/* The material the shared workspace edits (ReDesign slots) binds to the Uber preview by slot role, the same mapping
   the designer's own preview uses; returns true when any authored slot file was bound. */
bool shader_bind_slot_textures(const ShaderWorkspace &w, ShaderMaterialPreview &mp)
{
    bool bound = false;
    for (const auto &tex : w.textures)
    {
        if (tex.dds.empty() || !tex.enabled)
            continue;
        std::string *slot = tex.role == "albedo" && mp.albedo.empty()          ? &mp.albedo
                            : tex.role == "normal"                             ? &mp.normal
                            : tex.role == "gloss"                              ? &mp.gloss
                            : tex.role == "specular" || tex.role == "spec"     ? &mp.spec
                            : tex.role == "ao"                                 ? &mp.ao
                                                                               : nullptr;
        if (slot)
        {
            *slot = tex.dds;
            bound = true;
        }
    }
    return bound;
}
void reshader_preview(ShaderWorkspace &w, ImVec2 size)
{
    const auto &m = ui::met();
    ImGui::BeginChild("preview", size, ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const ImRect bb = shader_stage("##stage", w, size);
    RSR_TUT_TARGET_RECT("buffers.preview", bb.Min, bb.Max);
    auto *d = ImGui::GetWindowDrawList();
    reshader_backdrop(bb);
    if (w.grid)
        reshader_grid(bb);
    ImGui::PushID(w.frameId); // A fresh inspector ID resets pan and zoom on Home.
    shader_update_tint(w);
    static ShaderPreviewView pv;
    auto mp = reshader_material(w);
    const bool authored = shader_bind_slot_textures(w, mp);
    mp.tint[0] = w.ballTint.x / .72f;
    mp.tint[1] = w.ballTint.y / .70f;
    mp.tint[2] = w.ballTint.z / .67f;
    mp.gloss_scale = w.ballGloss / .45f * .75f;
    const float side = std::max(32.f, std::min(size.x - 2 * m.ribbon_w, size.y * .72f));
    ImGui::SetCursorScreenPos({bb.Min.x + m.ribbon_w, bb.GetCenter().y - side * .5f});
    /* As in ReDesign: a game material without authored slot files renders through its native game shader. */
    MaterialPreviewRequest native;
    auto *ref = !authored && w.materialTab == 0 ? shader_current_reference(w) : nullptr;
    if (ref && shader_native_request(*ref,
                                     w.mesh == 1 ? MaterialPreviewShape::Cube : MaterialPreviewShape::Sphere, native))
        shader_live_view("uber-native", native, w.orbit, w.light, {size.x - 2 * m.ribbon_w, side}, false);
    else
    {
        shader_preview_update(pv, mp, "Uber buffer preview");
        shader_preview_draw("uber-preview", pv, {size.x - 2 * m.ribbon_w, side});
    }
    shader_stage_label(d, {bb.GetCenter().x, bb.Max.y - m.space_xl * 1.6f},
                       shader_has_fields(w) ? "Uber buffer preview" : "Load reflected fields to tint the preview");
    ImGui::PopID();
    reshader_toolbar(w, bb);
    ImGui::EndChild();
}
bool g_shaderTutorialAdvanced = false; // a tutorial step asked to see Advanced open
void reshader_job_tab(State &, ShaderWorkspace &w)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    auto &jobs = w.batch["jobs"];
    if (w.job < 0 || w.job >= int(jobs.Size()) || w.job >= int(w.views.size()))
    {
        stage::heading("Job");
        ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
        ImGui::TextUnformatted("Pick or add a job");
        ImGui::PopStyleColor();
        ImGui::Dummy({0, m.space_s});
        if (ui::primary_button("Add job from file", ui::Icon::Plus, {-FLT_MIN, 0}))
            w.cmd = ShaderCmd::AddJobs;
        if (ui::secondary_button("New empty job", ui::Icon::Plus, {-FLT_MIN, 0}))
            w.cmd = ShaderCmd::NewJob;
        ImGui::Dummy({0, m.space_l});
        shader_uber_summary(w);
        return;
    }
    const auto &v = w.views[w.job];
    stage::Sheet sheet;
    sheet.name = v.id;
    sheet.status = v.status;
    sheet.tip = v.reason;
    sheet.blocked = v.state == 3;
    sheet.removable = !w.runPhase;
    sheet.remove_tip = "Remove job";
    sheet.rows = {{w.fields["source_material"].empty() ? "Shader set" : "Material",
                   v.source.empty() ? "No source" : v.source, "",
                   w.fields[w.fields["source_material"].empty() ? "source_wrapper" : "source_material"]},
                  {"Output", "Apex Season 3", "", ""}};
    if (stage::sheet("job", sheet) == stage::kSheetRemove)
    {
        w.cmd = ShaderCmd::RemoveJob;
        w.cmdArg = w.job;
    }
    bool changed = false;
    const auto fieldLabel = [&](const char *name) {
        const float x = ImGui::GetCursorPosX();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", name);
        ImGui::SameLine(x + 94 * m.scale);
        ImGui::SetNextItemWidth(-FLT_MIN);
    };
    fieldLabel("Recipe");
    if (ImGui::BeginCombo("##recipe", shader_recipe_label(w.fields["profile"])))
    {
        for (auto p : {"auto", "effects-white-gen", "revenge-fix"})
            if (ImGui::Selectable(shader_recipe_label(p), w.fields["profile"] == p))
            {
                w.fields["profile"] = p;
                changed = true;
            }
        ImGui::EndCombo();
    }
    RSR_TUT_TARGET("report.shaders.recipe");
    {
        fieldLabel("Source");
        const bool wrapper =
            w.fields["source_material"].empty() || (w.showWrapper && !w.fields["source_wrapper"].empty());
        auto &path = w.fields[wrapper ? "source_wrapper" : "source_material"];
        ImGui::SetNextItemWidth(-ImGui::GetFrameHeight() - m.space_s);
        char shown[160];
        std::snprintf(shown, sizeof(shown), "%s", path.empty() ? "" : shader_file_name(path));
        ImGui::InputTextWithHint("##file", "Not set", shown, sizeof(shown), ImGuiInputTextFlags_ReadOnly);
        RSR_TUT_TARGET("report.shaders.source");
        if (ImGui::IsItemHovered() && !path.empty())
            ImGui::SetTooltip("%s", path.c_str());
        ImGui::SameLine(0, m.space_s);
        if (rsr::browse_icon(false))
        {
            auto p = pick();
            if (!p.empty())
            {
                w.showWrapper = lower(path_text(path_utf8(p).extension())) == ".msw";
                w.fields[w.showWrapper ? "source_wrapper" : "source_material"] = p;
                changed = true;
            }
        }
    }
    ImGui::Checkbox("Pack into RPAKs", &w.pack);
    RSR_TUT_TARGET("report.shaders.pack");
    ImGui::SameLine(0, m.space_l);
    ImGui::BeginDisabled(!w.pack);
    ImGui::Checkbox("Verify", &w.verify);
    RSR_TUT_TARGET("report.shaders.verify");
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip(
            "Verify with ReSource ReSearch: bundled package validation and native payload readback after packing.");
    [[maybe_unused]] const ImVec2 advancedAt = ImGui::GetCursorScreenPos();
    if (std::exchange(g_shaderTutorialAdvanced, false))
        ImGui::GetStateStorage()->SetBool(ImGui::GetID("job-advanced"), true);
    RSR_TUT_STATE("report.shaders.advanced_open", ImGui::GetStateStorage()->GetBool(ImGui::GetID("job-advanced")));
    if (ui::more_options("job-advanced", -1,
                         ImGui::GetContentRegionAvail().x >
                                 ImGui::CalcTextSize("Advanced   slots, settings JSON, output folder").x + m.space_xl
                             ? "Advanced   slots, settings JSON, output folder"
                             : "Advanced"))
    {
        ui::prop_label("Job ID");
        changed |= ImGui::InputText("##id", &w.fields["id"]);
        RSR_TUT_TARGET("report.shaders.job_id");
        [[maybe_unused]] const ImVec2 slotsAt = ImGui::GetCursorScreenPos();
        ui::prop_label("Pixel shader slot");
        changed |= ImGui::InputText("##pixel", &w.fields["pixel"], ImGuiInputTextFlags_CharsDecimal);
        ui::prop_label("Vertex shader slot");
        changed |= ImGui::InputText("##vertex", &w.fields["vertex"], ImGuiInputTextFlags_CharsDecimal);
        RSR_TUT_TARGET_RECT("report.shaders.slots", slotsAt, ImVec2(slotsAt.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y));
        [[maybe_unused]] const ImVec2 pathsAt = ImGui::GetCursorScreenPos();
        for (auto [label, key] :
             {std::pair{"Shader set path", "source_wrapper"}, std::pair{"Material path", "source_material"}})
        {
            ImGui::PushID(key);
            ui::prop_label(label);
            ImGui::SetNextItemWidth(-ImGui::GetFrameHeight() - m.space_s);
            changed |= ImGui::InputText("##path", &w.fields[key]);
            ImGui::SameLine(0, m.space_s);
            if (rsr::browse_icon(false))
            {
                auto p = pick();
                if (!p.empty())
                {
                    w.fields[key] = p;
                    w.showWrapper = std::string_view(key) == "source_wrapper";
                    changed = true;
                }
            }
            ImGui::PopID();
        }
        RSR_TUT_TARGET_RECT("report.shaders.paths", pathsAt, ImVec2(pathsAt.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y));
        ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
        ImGui::TextUnformatted("Settings JSON");
        ImGui::PopStyleColor();
        ui::push_font_mono();
        changed |= ImGui::InputTextMultiline("##settings", &w.settings, {-FLT_MIN, ImGui::GetTextLineHeight() * 4.5f});
        ui::pop_font();
        shader_input("Output folder", w.output, true, true);
    }
    RSR_TUT_TARGET_RECT("report.shaders.advanced", advancedAt, ImVec2(advancedAt.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y));
    if (changed)
        shader_commit_job(w);
    if (!w.jobError.empty())
        ui::hint_box(w.jobError.c_str(), ui::Tone::Err, ui::Icon::Error);
    if (v.state == 3)
    {
        ui::hint_box(v.reason.c_str(), v.tone, ui::Icon::Warning);
        ImGui::BeginDisabled(w.runPhase != 0);
        if (ui::secondary_button(v.fix.c_str(), ui::Icon::Wrench, {-FLT_MIN, 0}))
        {
            w.cmd = ShaderCmd::FixJob;
            w.cmdArg = w.job;
        }
        ImGui::EndDisabled();
    }
    ImGui::Dummy({0, m.space_xs});
    if (ui::secondary_button("Inspect", ui::Icon::Info, {88 * m.scale, m.control_h}))
        w.cmd = ShaderCmd::InspectJob;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Inspect the source contract of this job's shader set");
    ImGui::SameLine();
    if (ui::primary_button("Convert this job", ui::Icon::Play, {-FLT_MIN, m.control_h},
                           w.jobError.empty() && !w.runPhase))
        w.cmd = ShaderCmd::RunJob;
    if (w.runPhase && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("A conversion is running");
    ImGui::Dummy({0, m.space_s});
    [[maybe_unused]] const ImVec2 resultAt = ImGui::GetCursorScreenPos();
    stage::heading("Result");
    const auto row = [&](ui::Icon icon, const char *label, const char *value, ui::Tone tone) {
        const auto p = ImGui::GetCursorScreenPos();
        const float width = ImGui::GetContentRegionAvail().x;
        const float end = p.x + width - ImGui::CalcTextSize(value).x;
        auto *draw = ImGui::GetWindowDrawList();
        ui::draw_icon(draw, icon, {p.x + m.space_s, p.y + m.space_m}, m.type_small, ui::tone_color(tone));
        shader_text(draw, {p.x + m.space_xl, p.y + m.space_xs}, t.text, label, end - m.space_s);
        draw->AddText({end, p.y + m.space_xs}, t.dim, value);
        ImGui::Dummy({width, m.chip_h});
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", label);
    };
    if (v.state == 0)
    {
        ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
        ImGui::TextUnformatted("Results appear after a run");
        ImGui::PopStyleColor();
    }
    else
    {
        row(ui::Icon::ReShader, "Pixel and vertex shaders", v.stages.empty() ? v.status.c_str() : v.stages.c_str(),
            v.tone);
        std::string packageStatus = w.pack && v.state == 1 ? "pending" : "not packed";
        if (!v.package.empty())
        {
            std::error_code ec;
            const auto bytes = fs::file_size(path_utf8(v.package), ec);
            if (ec)
                packageStatus = "packed";
            else
            {
                char size[48];
                std::snprintf(size, sizeof(size), "%.1f MB", double(bytes) / 1000000.);
                packageStatus = size;
            }
        }
        row(ui::Icon::RePackage, v.package.empty() ? "Package" : shader_file_name(v.package), packageStatus.c_str(),
            v.package.empty() ? ui::Tone::Dim : ui::Tone::Ok);
        row(v.verified ? ui::Icon::Check : ui::Icon::Minus, "ReSearch check",
            v.verified           ? "verified"
            : w.verify && w.pack ? "after packing"
                                 : "off",
            v.verified ? ui::Tone::Ok : ui::Tone::Dim);
        if (!v.work.empty() && ui::link_button("Open work folder", ui::Icon::Folder))
            shader_open(v.work + "/x", true);
    }
    RSR_TUT_TARGET_RECT("report.shaders.result", resultAt, ImVec2(resultAt.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y));
    ImGui::Dummy({0, m.space_s});
    stage::heading("Uber buffer");
    if (shader_has_fields(w))
    {
        ImGui::Text("%u fields", w.uberDoc["fields"].Size());
        if (w.uberDoc.HasMember("bytes") && w.uberDoc["bytes"].IsUint())
        {
            char bytes[32];
            std::snprintf(bytes, sizeof(bytes), "%u bytes", w.uberDoc["bytes"].GetUint());
            ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - ImGui::CalcTextSize(bytes).x);
            ImGui::TextDisabled("%s", bytes);
        }
        if (w.edits.IsObject() && w.edits.MemberCount())
            ImGui::TextDisabled("%u edited", w.edits.MemberCount());
    }
    else
        ImGui::TextDisabled("No reflected fields loaded");
    if (ui::secondary_button("Edit in Uber buffer", ui::Icon::Buffers, {-FLT_MIN, 0}))
        w.cmd = ShaderCmd::OpenUber;
}
void reshader_packing_tab(State &s, ShaderWorkspace &w)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    stage::heading("Packing");
    ImGui::Checkbox("Pack into RPAKs", &w.pack);
    ImGui::BeginDisabled(!w.pack);
    ImGui::Checkbox("Verify with ReSource ReSearch", &w.verify);
    RSR_TUT_TARGET("report.shaders.verify_packed");
    ImGui::EndDisabled();
    tip("Uses bundled package validation and native payload readback. Runs when Pack into RPAKs is enabled; no "
        "separate executable is needed.");
    const bool found = shader_pack_found(s, w);
    ui::prop_label("RePackage");
    ui::chip(found ? "Found" : "Missing", found ? ui::Tone::Ok : ui::Tone::Warn, true,
             "RePackage path, shared with Preferences, Paths");
    if (ui::more_options("repackage-path", 1, "RePackage path"))
    {
        ImGui::SetNextItemWidth(-ImGui::GetFrameHeight() - m.space_s);
        if (ImGui::InputText("##repackage", &s.deps["repackage"]))
            w.packCheck = 0;
        ImGui::SameLine(0, m.space_s);
        if (rsr::browse_icon(false))
        {
            auto p = pick();
            if (!p.empty())
            {
                s.deps["repackage"] = p;
                w.packCheck = 0;
            }
        }
    }
    ImGui::Dummy({0, m.space_m});
    stage::heading("Batch run");
    ui::prop_label("Run ID");
    ImGui::InputText("##run-id", &w.run);
    RSR_TUT_TARGET("report.shaders.run_id");
    if (!shader_valid_id(w.run))
    {
        ImGui::PushStyleColor(ImGuiCol_Text, t.warn);
        ImGui::TextWrapped("Use a lowercase letter first and at most 12 letters, digits or underscores.");
        ImGui::PopStyleColor();
    }
    shader_input("Batch output directory (new)", w.output, true, true);
    RSR_TUT_TARGET("report.shaders.run_output");
    ImGui::PushStyleColor(ImGuiCol_Text, t.faint);
    ImGui::TextUnformatted(w.output.empty() ? "Empty: auto run folder" : "Must be a new folder");
    ImGui::PopStyleColor();
    ui::prop_label("Manifest");
    ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
    ImGui::TextUnformatted(w.manifest.empty() ? "Unsaved batch" : shader_file_name(w.manifest));
    ImGui::PopStyleColor();
    RSR_TUT_TARGET("report.shaders.manifest");
    if (ImGui::IsItemHovered() && !w.manifest.empty())
        ImGui::SetTooltip("%s", w.manifest.c_str());
    ImGui::Dummy({0, m.space_s});
    if (ui::secondary_button("Open batch", ui::Icon::Folder))
        w.cmd = ShaderCmd::OpenBatch;
    if (ui::secondary_button("Save batch as", ui::Icon::Download))
        w.cmd = ShaderCmd::SaveBatchAs;
    if (ui::link_button("Load example"))
        w.cmd = ShaderCmd::LoadExample;
    ImGui::Dummy({0, m.space_s});
    if (ui::primary_button("Run all", ui::Icon::Play, {-FLT_MIN, 0}, !w.batch["jobs"].Empty() && !w.runPhase))
        w.cmd = ShaderCmd::RunAll;
}
void reshader_single_tab(State &s, ShaderWorkspace &w)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    stage::heading("Convert one shader");
    ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
    ImGui::TextWrapped("Convert a single shader file directly, without a batch.");
    ImGui::PopStyleColor();
    ImGui::Dummy({0, m.space_xs});
    shader_option(s, "shader");
    shader_option(s, "output");
    shader_option(s, "workspace_reflection");
    ImGui::Dummy({0, m.space_s});
    if (ui::secondary_button("Inspect source contract", ui::Icon::Info))
        w.cmd = ShaderCmd::InspectContract;
    if (ui::primary_button("Convert shader", ui::Icon::Play, {-FLT_MIN, 0}))
        w.cmd = ShaderCmd::ConvertShader;
}
void shader_log_tab(State &s, ShaderWorkspace &w)
{
    const auto &m = ui::met();
    ui::section_title("Log", int(w.logLines.size()));
    ImGui::BeginDisabled(w.reportPath.empty());
    if (ui::secondary_button("Open output folder", ui::Icon::Folder))
        w.cmd = ShaderCmd::OpenOutput;
    if (ui::secondary_button("Open report", ui::Icon::File))
        w.cmd = ShaderCmd::OpenReport;
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ui::icon_button("copy-log", ui::Icon::Copy, "Copy log"))
        ImGui::SetClipboardText(w.logText.c_str());
    ImGui::Dummy({0, m.space_xs});
    shader_log_view(w, std::max(120.f, ImGui::GetContentRegionAvail().y * .62f));
    results(s);
}
void reshader_uber_tab(State &s, ShaderWorkspace &w)
{
    const auto &m = ui::met();
    ui::section_title("Uber buffer");
    shader_option(s, "shader");
    RSR_TUT_TARGET_RECT("buffers.shader", ImVec2(ImGui::GetWindowPos().x, ImGui::GetItemRectMin().y),
                        ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowSize().x, ImGui::GetItemRectMax().y));
    shader_option(s, "buffer");
    RSR_TUT_TARGET_RECT("buffers.buffer", ImVec2(ImGui::GetWindowPos().x, ImGui::GetItemRectMin().y),
                        ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowSize().x, ImGui::GetItemRectMax().y));
    if (ui::secondary_button("Load reflected fields", ui::Icon::Refresh, {-FLT_MIN, 0}))
        w.cmd = ShaderCmd::LoadUber;
    ImGui::Dummy({0, m.space_xs});
    shader_uber_summary(w);
    RSR_TUT_TARGET_RECT("buffers.summary", ImVec2(ImGui::GetWindowPos().x, ImGui::GetItemRectMin().y),
                        ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowSize().x, ImGui::GetItemRectMax().y));
    if (w.edits.IsObject() && w.edits.MemberCount())
    {
        ImGui::SameLine();
        if (ui::link_button("Reset edits"))
        {
            w.edits.SetObject();
            ++w.uberRev;
        }
        RSR_TUT_TARGET("buffers.reset");
    }
    ImGui::Dummy({0, m.space_xs});
    [[maybe_unused]] const ImVec2 fieldsTop = ImGui::GetCursorScreenPos();
    ui::section_title("Fields");
    shader_uber_fields(w, false);
    RSR_TUT_TARGET_RECT("buffers.fields", ImVec2(ImGui::GetWindowPos().x, fieldsTop.y),
                        ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowSize().x, ImGui::GetCursorScreenPos().y));
    ImGui::Dummy({0, m.space_m});
    shader_option(s, "output");
    RSR_TUT_TARGET_RECT("buffers.output", ImVec2(ImGui::GetWindowPos().x, ImGui::GetItemRectMin().y),
                        ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowSize().x, ImGui::GetItemRectMax().y));
    if (ui::primary_button("Export .uber", ui::Icon::Download, {-FLT_MIN, 0}))
        w.cmd = ShaderCmd::ExportUber;
}
/* --ui-capture Buffers: RUT_CAPTURE_OPEN files or folders go through the Buffers drop path (a shader set .msw fills
   Shader, buffers stage into Buffer, RUT_CAPTURE_SELECT picks the staged buffer); the reflected fields then load as
   with "Load reflected fields". */
struct BuffersCapture
{
    bool load = false, wait = false;
};
BuffersCapture &buffers_capture()
{
    static BuffersCapture capture;
    return capture;
}
void redesign_library_index(ShaderWorkspace &w); // material_designer_ui.inl
void buffers_capture_open(State &s)
{
    auto paths = capture_open_paths();
    if (paths.empty())
        return;
    /* A saved material design opens as the shared workspace's material; a game material JSON becomes it through the
       game library row with the same material name and shader type (the library's own LoadLibrary command), so the
       Uber preview draws that material; everything else goes through the Buffers drop path. */
    auto &w = shader_workspace();
    const int tool = catalog_tool_index(s, "material-buffer"); // field writes below land on the Buffers tool
    for (auto &path : paths)
    {
        if (tool >= 0 && lower(path_text(path_utf8(path).extension())) == ".json")
        {
            J doc;
            doc.Parse(read(path_utf8(path)).c_str());
            if (!doc.HasParseError() && doc.IsObject() && str(doc, "schema") == "resource-material-design-v1")
            {
                s.tool = tool;
                s.action = 0;
                md_load_design(s, w, doc); // a saved material design: its slot files and roles
                continue;
            }
            if (!doc.HasParseError() && doc.IsObject() && shader_is_reference(doc))
            {
                (void)wait_material_references();
                redesign_library_index(w);
                const auto name = str(doc, "name"), family = str(doc, "shaderType");
                int row = -1;
                for (int i = 0; i < int(w.library_items.size()) && row < 0; ++i)
                    if (w.library_items[i].label == name && w.library_items[i].family == family)
                        row = i;
                if (row >= 0)
                {
                    w.cmd = ShaderCmd::LoadLibrary;
                    w.cmdArg = row;
                    continue;
                }
            }
        }
        s.dropped[BuffersPage].push_back(path);
    }
    capture_select() = capture_select_env();
    buffers_capture().load = buffers_capture().wait = true;
}
/* True until the capture input was consumed and its reflected Uber fields arrived (or the load failed). */
bool buffers_capture_loading(const State &s)
{
    auto &c = buffers_capture();
    if (!c.wait || s.page != BuffersPage)
        return false;
    if (!s.error.empty() || (!c.load && shader_has_fields(shader_workspace())))
        c.wait = false;
    return c.wait;
}
/* Tutorial support for Buffers (research/tutorials/API.md). s.tool is the material-buffer tool here. */
void shader_buffers_tutorial(State &s, ShaderWorkspace &w)
{
    namespace tut = rsr::ui::tutorial;
    shader_view_tutorial(w);
    if (!tut::g_live)
        return;
    auto &shader = shader_value(s, "shader");
    auto &buffer = shader_value(s, "buffer");
    auto &output = shader_value(s, "output");
    const auto practice = [](const std::string &path) { return !path.empty() && tut::in_workspace(path_utf8(path)); };
    const auto is = [](const std::string &path, const char *file) {
        return !path.empty() && path_utf8(path) == tut::example(file);
    };
    /* The report names no owner, so remember which shader was chosen when its fields arrived. */
    static std::string seen, fieldsOf;
    if (seen != w.uberReport)
    {
        seen = w.uberReport;
        fieldsOf = shader;
        if (!seen.empty())
            RSR_TUT_EVENT("buffers.loaded");
    }
    const bool edited = w.edits.IsObject() && w.edits.MemberCount();
    const bool unsaved = edited && !practice(shader);
    const auto keep_view = [&w] {
        tut::on_exit([&w, props = w.props, tab = w.uberTab, maximized = w.maximized, mesh = w.mesh, flat = w.flat,
                      grid = w.grid] {
            w.props = props;
            w.uberTab = tab;
            w.maximized = maximized;
            w.mesh = mesh;
            w.flat = flat;
            w.grid = grid;
        });
    };
    if (const char *arg = RSR_TUT_REQUEST("buffers.show"))
    {
        keep_view();
        w.props = true;
        w.maximized = false;
        w.uberTab = std::string(arg) == "log" ? 1 : 0;
    }
    if (RSR_TUT_DO("buffers.hide"))
    {
        keep_view();
        w.props = false;
    }
    const bool idle = !s.running && s.queue.empty();
    if (idle && practice(shader))
        if (RSR_TUT_DO("buffers.load_fields"))
            w.cmd = ShaderCmd::LoadUber;
    if (idle && !unsaved)
        if (RSR_TUT_DO("buffers.load_example"))
        {
            tut::on_exit([&w, &shader, &buffer, &output, oldShader = shader, oldBuffer = buffer, oldOutput = output,
                          report = w.uberReport, doc = json(w.uberDoc), edits = json(w.edits)] {
                shader = oldShader;
                buffer = oldBuffer;
                output = oldOutput;
                w.uberReport = report;
                w.uberDoc.Parse(doc.c_str());
                w.edits.Parse(edits.c_str());
                ++w.uberRev;
            });
            shader = path_text(tut::example("buffers/example_shaderset.msw"), false);
            buffer.clear();
            w.uberReport.clear();
            w.uberDoc.SetObject();
            w.edits.SetObject();
            ++w.uberRev;
        }
    if (RSR_TUT_DO("buffers.use_saved") && practice(shader))
        buffer = path_text(tut::example("buffers/saved_values.uber"), false);
    if (RSR_TUT_DO("buffers.use_practice_output") && practice(shader))
    {
        /* The writer never replaces a file: take the first free name. */
        const auto folder = tut::workspace() / "buffers" / "out";
        std::error_code ec;
        fs::create_directories(folder, ec);
        auto file = folder / "example.uber";
        for (unsigned n = 2; fs::exists(file, ec); ++n)
            file = folder / ("example-" + std::to_string(n) + ".uber");
        output = path_text(file, false);
    }
    /* "name=value", stored in the same way as an edit in the Fields list. */
    if (const char *arg = RSR_TUT_REQUEST("buffers.set_field"); arg && practice(shader) && shader_has_fields(w))
    {
        const std::string all = arg;
        const auto at = all.find('=');
        if (at != std::string::npos)
        {
            shader_string(w.edits, w.edits.GetAllocator(), all.substr(0, at).c_str(), all.substr(at + 1));
            ++w.uberRev;
        }
    }
    if (RSR_TUT_DO("buffers.reset_edits") && practice(shader))
    {
        w.edits.SetObject();
        ++w.uberRev;
    }
    /* 1 event per finished edit in the Fields list. */
    static unsigned rev = 0;
    static size_t count = 0;
    const size_t edits = w.edits.IsObject() ? w.edits.MemberCount() : 0;
    if (rev != w.uberRev && !ImGui::IsAnyItemActive())
    {
        const bool changed = rev && edits && edits >= count && seen == w.uberReport;
        rev = w.uberRev;
        count = edits;
        if (changed)
            RSR_TUT_EVENT("buffers.field_edited");
    }
    const bool example = is(shader, "buffers/example_shaderset.msw");
    RSR_TUT_STATE("buffers.idle", idle);
    RSR_TUT_STATE("buffers.unsaved", unsaved);
    RSR_TUT_STATE("buffers.example_open", example);
    RSR_TUT_STATE("buffers.example_fields", example && fieldsOf == shader && shader_has_fields(w));
    RSR_TUT_STATE("buffers.saved_open", is(buffer, "buffers/saved_values.uber"));
    RSR_TUT_STATE("buffers.has_edits", edits > 0);
    RSR_TUT_STATE("buffers.no_edits", edits == 0);
    std::error_code ec;
    RSR_TUT_STATE("buffers.output_in_practice", practice(output));
    RSR_TUT_STATE("buffers.exported", practice(output) && idle && fs::is_regular_file(path_utf8(output), ec));
    RSR_TUT_STATE("buffers.tab_log", w.props && w.uberTab == 1);
    RSR_TUT_STATE("buffers.side_hidden", !w.props);
    RSR_TUT_STATE("buffers.side_shown", w.props);
}
/* The preview of a lane picture: orbit and light belong to the lane's camera, so turning never makes a new picture. */
ShaderMaterialPreview reshader_picture(const ShaderWorkspace &w, const ShaderJobView &job, bool output)
{
    auto mp = reshader_material(w, &job, output);
    mp.orbit = mp.light = 0;
    return mp;
}
void reshader_lane_column(State &s, ShaderWorkspace &w, ImVec2 size)
{
    stage::Column c;
    c.id = "jobs";
    c.title = "Jobs";
    c.count = std::to_string(w.views.size());
    c.filter = w.filter;
    c.filter_size = int(sizeof w.filter);
    c.drop = "Drop materials or shadersets";
    c.empty = "No jobs yet.";
    c.can_add = true;
    c.add_tip = "Add a job from a file";
    c.folder_tip = "Open batch";
    c.more_tip = "Job commands";
    c.groups = {{"Needs attention"}, {"Converting"}, {"Not converted yet"}, {"Converted"}};
    for (int i = 0; i < int(w.views.size()); ++i)
    {
        const auto &v = w.views[i];
        if (contains_nocase(v.id.c_str(), w.filter) || contains_nocase(v.source.c_str(), w.filter))
            c.groups[v.state == 3 ? 0 : v.state == 1 ? 1 : v.state == 2 ? 3 : 2].rows.push_back(i);
    }
    if (!w.views.empty())
    {
        c.foot = std::to_string(w.done) + " of " + std::to_string(w.views.size()) + " converted";
        if (w.failed)
            c.foot_lines.push_back(std::to_string(w.failed) + (w.failed == 1 ? " needs attention" : " need attention"));
    }
    if (w.revealJob)
    {
        c.reveal = w.job;
        w.revealJob = false;
    }
    c.row = [&](int i) {
        const auto &v = w.views[i];
        stage::ColumnRow r;
        r.title = v.id;
        r.detail = v.state == 3 && !v.reason.empty() ? v.reason : v.status;
        r.tip = v.source.empty() ? v.profile : v.source + "\n" + v.profile;
        if (!v.reason.empty())
            r.tip += "\n" + v.reason;
        r.state = v.state == 3   ? stage::RowState::Blocked
                  : v.state == 1 ? stage::RowState::Working
                  : v.state == 2 ? stage::RowState::Done
                                 : stage::RowState::Waiting;
        r.selected = i == w.job;
        r.icon = ui::Icon::ReShader;
        if (v.outputSurface.available || v.sourceSurface.available)
        {
            const auto mp = reshader_picture(w, v, v.outputSurface.available);
            char id[48];
            std::snprintf(id, sizeof(id), "material-thumb:%016llx", (unsigned long long)shader_preview_hash(mp));
            r.image = ui::thumbnail(ui::thumb_key(id), [&] { return shader_gpu_source(mp); }, ui::ThumbSize::Small);
        }
        return r;
    };
    c.picked = [&](int i) {
        shader_select_job(w, i);
        w.props = true;
        w.propsTab = 0;
    };
    c.menu = [&](int i) {
        const auto &v = w.views[i];
        if (v.state == 3 && !v.fix.empty() && ImGui::MenuItem(v.fix.c_str(), nullptr, false, !w.runPhase))
        {
            w.cmd = ShaderCmd::FixJob;
            w.cmdArg = i;
        }
        if (ImGui::MenuItem("Convert this job", nullptr, false, !w.runPhase))
        {
            w.cmd = ShaderCmd::RunJob;
            w.cmdArg = i;
        }
        if (ImGui::MenuItem("Remove job"))
        {
            w.cmd = ShaderCmd::RemoveJob;
            w.cmdArg = i;
        }
    };
    c.mark = [](stage::ColumnPart part) {
        if (part == stage::ColumnPart::Folder)
            RSR_TUT_TARGET("report.shaders.open_batch");
        else if (part == stage::ColumnPart::Drop)
            RSR_TUT_TARGET("report.shaders.add");
        else if (part == stage::ColumnPart::List)
            RSR_TUT_TARGET_WINDOW("report.shaders.cards");
    };
    [[maybe_unused]] const ImVec2 at = ImGui::GetCursorScreenPos();
    const auto used = stage::column(c, size.x, size.y);
    RSR_TUT_TARGET_RECT("report.shaders.shelf", at, ImVec2(at.x + size.x, at.y + size.y));
    if (used.add)
        w.cmd = ShaderCmd::AddJobs;
    if (used.folder)
        w.cmd = ShaderCmd::OpenBatch;
    if (used.more)
        ImGui::OpenPopup("jobs-menu");
    if (ImGui::BeginPopup("jobs-menu"))
    {
        if (ImGui::MenuItem("New job", "Ctrl N"))
            w.cmd = ShaderCmd::NewJob;
        if (ImGui::MenuItem("Load example batch"))
            w.cmd = ShaderCmd::LoadExample;
        if (ImGui::MenuItem("Hide jobs", "Shift B"))
            w.shelf = false;
        ImGui::EndPopup();
    }
}
/* What the selected job does, from the job, the run settings and the results of the converter. */
std::vector<stage::PlanRow> reshader_plan(State &s, ShaderWorkspace &w, const ShaderJobView &v)
{
    std::vector<stage::PlanRow> plan;
    if (!v.reason.empty())
        plan.push_back({"Problem", v.status, "", "", v.reason, v.reason, true});
    for (const auto &[key, kind] : {std::pair{"source_wrapper", "Shader set"}, std::pair{"source_material", "Material"}})
        if (const auto &file = w.fields[key]; !file.empty())
            plan.push_back({kind, shader_file_name(file), "TF|2", "Season 3", v.profile, file});
        else
            plan.push_back({kind, "Not set", "TF|2", "Season 3", "Choose the file on the Job page"});
    plan.push_back({"Pixel shader", "Slot " + w.fields["pixel"], "TF|2", "Season 3", v.stages.empty() ? v.status : v.stages});
    plan.push_back({"Vertex shader", "Slot " + w.fields["vertex"], "TF|2", "Season 3", v.stages.empty() ? v.status : v.stages});
    const bool found = shader_pack_found(s, w);
    plan.push_back({"Package", v.package.empty() ? v.id : shader_file_name(v.package), "", w.pack ? "RPAK" : "Not packed",
                    !w.pack               ? "Turn on Pack into RPAKs to build a package"
                    : !v.package.empty()  ? "Packed"
                    : found               ? "Packed after converting"
                                          : "RePackage was not found",
                    v.package, w.pack && !found && v.package.empty()});
    if (w.pack && w.verify)
        plan.push_back({"Check", "ReSearch", "", "RPAK", v.verified ? "Verified" : "Opened again after packing"});
    return plan;
}
void reshader_lane_centre(State &s, ShaderWorkspace &w, const stage::LaneSize &size)
{
    const auto &m = ui::met();
    const ShaderJobView *v = w.job >= 0 && w.job < int(w.views.size()) ? &w.views[w.job] : nullptr;
    ImGui::BeginChild("shaders-centre", {size.centre, size.height}, 0,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
    ImGui::BeginChild("shaders-stage", {0, size.height - size.bench}, 0,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    {
        const ImVec2 a = ImGui::GetWindowPos(), all = ImGui::GetWindowSize(), b{a.x + all.x, a.y + all.y};
        const float edge = 16 * m.scale, tall = 40 * m.scale;
        /* The O, L and Home keys act on the lane's own camera. */
        constexpr double step = std::numbers::pi / 6;
        if (w.cameraFrame != w.frameId)
        {
            w.camera.view = {};
            w.cameraOrbit = 0;
            w.cameraFrame = w.frameId;
        }
        w.camera.view.yaw += (w.orbit - w.cameraOrbit) * step;
        w.cameraOrbit = w.orbit;
        w.camera.view.light = w.light * step;
        stage::SurfaceCrossing crossing;
        crossing.pair = true;
        crossing.position = report_view::number("stage", "surface_position");
        crossing.wide = report_view::number("stage", "surface_width");
        const bool source = v && v->sourceSurface.available && w.previewMode != 2;
        const bool target = v && v->outputSurface.available && w.previewMode != 0;
        if (source)
            crossing.source = shader_gpu_request(reshader_picture(w, *v, false), 0);
        if (target)
            crossing.target = shader_gpu_request(reshader_picture(w, *v, true), 0);
        crossing.blocked = v && v->state == 3;
        crossing.empty = !v                 ? "Drop materials or shadersets to create jobs"
                         : v->state == 3    ? "Conversion failed"
                         : v->state == 1    ? "Converting"
                         : v->state == 2    ? "The converter reported no textures to preview"
                         : w.previewMode == 0 ? "The job names no textures to preview"
                                            : "Not converted yet";
        const auto shown = stage::crossing("shader", crossing, w.camera, a, b);
        reportSettling |= shown.pending;
        if (!v)
        {
            /* The same 2 ways in as the job list, where the eye already is. */
            const std::string add = "Add job from file", open = "Open batch";
            const float wa = stage::small_button_width(add), wo = stage::small_button_width(open), gap = 8 * m.scale;
            const float x = (a.x + b.x - wa - wo - gap) * .5f, y = (a.y + b.y) * .5f + tall;
            if (stage::small_button("add", add, {x, y}, {x + wa, y + tall}))
                w.cmd = ShaderCmd::AddJobs;
            if (stage::small_button("open", open, {x + wa + gap, y}, {x + wa + gap + wo, y + tall}))
                w.cmd = ShaderCmd::OpenBatch;
        }
        else
        {
            const std::vector<std::string> modes{"TF|2", "Side by side", "Apex Season 3"}, shapes{"Sphere", "Cube"},
                lights{"Lit", "Textures"};
            ImVec2 at{a.x + edge, a.y + edge};
            const float modesW = stage::choice_width(modes);
            stage::choice("comparison", &w.previewMode, modes, at);
            RSR_TUT_TARGET_RECT("report.shaders.comparison", at, ImVec2(at.x + modesW, at.y + tall));
            const float frameW = stage::small_button_width("Frame"), shapesW = stage::choice_width(shapes),
                        lightsW = stage::choice_width(lights), gap = 8 * m.scale;
            const float right = shapesW + lightsW + frameW + 2 * gap;
            if (at.x + modesW + gap + right > b.x - edge)
                at.y += tall + gap;
            at.x = std::max(a.x + edge, b.x - edge - right);
            stage::choice("shape", &w.mesh, shapes, at);
            at.x += shapesW + gap;
            int flat = w.flat ? 1 : 0;
            if (stage::choice("light", &flat, lights, at))
                w.flat = flat == 1;
            at.x += lightsW + gap;
            if (stage::small_button("frame", "Frame", at, {at.x + frameW, at.y + tall}))
                w.framePreview();
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Reset the view (Home). Drag to turn, scroll to zoom, O turns, L moves the light");
            const float y = b.y - 58 * m.scale - edge;
            if (source)
                stage::sign({a.x + edge, y}, "TF|2 source", v->source, stage::kOrange);
            if (target)
            {
                const std::string title = "Apex Season 3 result", detail = v->status;
                stage::sign({b.x - edge - stage::sign_size(title, detail).x, y}, title, detail, stage::kMint);
            }
        }
    }
    RSR_TUT_TARGET_WINDOW("report.shaders.stage");
    ImGui::EndChild();
    const std::vector<std::string> tabs{"Conversion plan", "Log"};
    auto bench = stage::bench_begin("shaders-bench", &w.bench, tabs);
    if (bench.button("uber", "Edit Uber", true, "Open the Buffers page"))
        w.pendingSpace = 1;
    RSR_TUT_TARGET("report.shaders.edit_uber");
    if (bench.button("inspect", "Inspect", v != nullptr, "Inspect the source contract of this job's shader set"))
        w.cmd = ShaderCmd::InspectJob;
    RSR_TUT_TARGET("report.shaders.inspect");
    if (w.runPhase || !w.runError.empty())
    {
        char run[64];
        bench.note(w.runPhase ? std::string(shader_run_text(s, w, run, sizeof(run)))
                              : w.runError.substr(0, w.runError.find('\n')),
                   stage::choice_width(tabs));
    }
    bench.body();
    [[maybe_unused]] const ImVec2 bodyAt = ImGui::GetCursorScreenPos(), bodySize = ImGui::GetContentRegionAvail();
    if (w.bench == 0 && v)
        stage::plan("plan", reshader_plan(s, w, *v));
    else
    {
        stage::ink_begin("log");
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {m.space_s, m.space_s});
        if (w.bench == 0)
            ImGui::TextWrapped("Drop materials or shadersets to create jobs, then run them all at once. Each job shows the "
                               "source next to the Apex Season 3 result.");
        else
            shader_log_tab(s, w);
        ImGui::PopStyleVar();
        stage::ink_end();
    }
    RSR_TUT_TARGET_RECT("report.shaders.bench", bodyAt, ImVec2(bodyAt.x + bodySize.x, bodyAt.y + bodySize.y));
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::EndChild();
}
/* The Shaders lane under the RePort header: jobs, the crossing with its bench, and the pages of the job and the run. */
void reshader_lane_body(State &s, ShaderWorkspace &w)
{
    ui::HeaderTail tail;
    char run[64];
    std::string log = "Log";
    if (w.runPhase)
        log = shader_run_text(s, w, run, sizeof(run));
    else if (w.failed)
        log = w.attention;
    tail.log_label = log.c_str();
    tail.log_tone = w.runPhase ? ui::Tone::Accent : w.failed ? ui::Tone::Err : ui::Tone::Dim;
    tail.secondary_label = "Save batch";
    tail.secondary_enabled = !w.views.empty();
    tail.secondary_tooltip = "Write the job list to a file";
    const std::string primary = w.views.empty() ? "Run all" : "Run all " + std::to_string(w.views.size());
    tail.primary_label = w.runPhase ? "Cancel" : primary.c_str();
    tail.primary_icon = w.runPhase ? ui::Icon::Stop : ui::Icon::Play;
    tail.primary_enabled = w.runPhase || !w.views.empty();
    tail.primary_tooltip = w.runPhase ? "Cancel this lane's jobs" : w.views.empty() ? "Add a job first" : "Convert every job";
    int used = 0;
    if (!report_header(s, [&] { reshader_menus(w, false); }, tail, &used))
        return;
    if (used & ui::HeaderSecondaryClicked)
        w.cmd = ShaderCmd::SaveBatchAs;
    if (used & ui::HeaderPrimaryClicked)
        w.cmd = w.runPhase ? ShaderCmd::CancelRun : ShaderCmd::RunAll;
    if (used & ui::HeaderLogClicked)
    {
        const auto failed = std::find_if(w.views.begin(), w.views.end(), [](const auto &v) { return v.state == 3; });
        if (!w.runPhase && failed != w.views.end())
        {
            shader_select_job(w, int(failed - w.views.begin()));
            w.props = w.shelf = w.revealJob = true;
            w.propsTab = 0;
        }
        else
            w.bench = 1;
    }
    /* The log lives under the picture; the page on the right stays as it was. */
    if (w.propsTab == 3)
    {
        w.bench = 1;
        w.propsTab = w.page;
    }
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {ImGui::GetStyle().ItemSpacing.x, 4 * ui::met().scale});
    const auto size = stage::lane_size(w.shelf && !w.maximized ? "report.shaders.shelf" : nullptr,
                                       w.props && !w.maximized ? "report.shaders.props" : nullptr);
    if (size.queue > 0)
    {
        reshader_lane_column(s, w, {size.queue, size.height});
        ImGui::SameLine(0, 0);
    }
    reshader_lane_centre(s, w, size);
    if (size.props > 0)
    {
        ImGui::SameLine(0, 0);
        [[maybe_unused]] const ImVec2 at = ImGui::GetCursorScreenPos();
        stage::pages_begin("props", &w.propsTab, {"Job", "Batch", "Single shader"}, size.props, size.height);
        if (w.propsTab == 0)
            reshader_job_tab(s, w);
        else if (w.propsTab == 1)
            reshader_packing_tab(s, w);
        else
            reshader_single_tab(s, w);
        stage::pages_end();
        RSR_TUT_TARGET_RECT("report.shaders.props", at, ImVec2(at.x + size.props, at.y + size.height));
    }
    w.page = w.propsTab == 3 ? w.page : w.propsTab;
    ImGui::PopStyleVar();
}
void reshader_layout(State &s, bool uber)
{
    auto &w = shader_workspace();
    /* Lane state keys by page (reports, staging, run tracking); fields come from the catalog group by id. */
    const int page = uber ? BuffersPage : ReportShadersPage;
    const int tool = catalog_tool_index(s, uber ? "material-buffer" : "shaders");
    if (tool < 0)
    {
        int used = 0;
        if (!uber && !report_header(s, [] {}, {}, &used))
            return;
        ui::empty_state(uber ? "reshader-uber-missing" : "reshader-missing", ui::Icon::Error, "Catalog tool missing",
                        uber ? "catalog.json has no material-buffer tool" : "catalog.json has no shaders tool",
                        nullptr, 0);
        return;
    }
    s.tool = tool;
    s.action = 0;
    shader_register_palette();
    ui::palette::set_context(uber ? "reshader-uber" : "reshader");
    shader_sync_log(s, w);
    try
    {
        shader_poll_report(s, w);
        if (!uber)
            shader_new_prepared(s, w, page, [&](const std::string &path) { shader_add_job(w, path); });
        if (auto &capture = buffers_capture(); uber && capture.load && w.cmd == ShaderCmd::None)
        {
            const auto queued = s.dropped.find(BuffersPage);
            if (queued == s.dropped.end() || queued->second.empty())
            {
                capture.load = false;
                w.cmd = ShaderCmd::LoadUber;
            }
        }
        shader_run_command(s, w);
    }
    catch (const std::exception &e)
    {
        s.error = e.what();
    }
    if (!uber)
    {
        shader_build_views(s, w);
        if (w.job < 0 && !w.views.empty())
            shader_select_job(w, 0);
    }
    if (uber)
        shader_buffers_tutorial(s, w);
    ImGui::PushID(uber ? "reshader-uber" : "reshader");
    shader_keys(w, false);
    if (rsr::keys::pressed("reshader.maximize"))
        w.maximized = !w.maximized;
    w.previewPending = false;
    if (!uber)
    {
        reshader_lane_body(s, w);
        ImGui::PopID();
        shader_apply_pending(s, w);
        return;
    }
    reshader_header(s, w);
    const auto &m = ui::met();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float statusH = 28 * m.scale, bodyH = std::max(330 * m.scale, avail.y - statusH);
    const float split = 6 * m.scale;
    const auto panes = ui::pane_sides(
        ImGui::GetCursorScreenPos(), {avail.x, bodyH}, {},
        {!w.maximized && w.props ? "reshader.props" : nullptr, 378 * m.scale, ui::pane_props_least()},
        ui::pane_form_least(), split);
    const float propsW = panes.second, centreW = panes.rest;
    const ImVec2 start = ImGui::GetCursorPos();
    reshader_preview(w, {centreW, bodyH});
    if (propsW > 0)
    {
        ImGui::SameLine(0, split);
        static const ui::PropTab tabs[] = {{ui::Icon::Sliders, "Uber buffer fields"}, {ui::Icon::Log, "Log"}};
        const int tab = ui::properties_column_begin("props", tabs, 2, &w.uberTab, {propsW, bodyH});
        if (tab == 0)
            reshader_uber_tab(s, w);
        else
            shader_log_tab(s, w);
        ui::properties_column_end();
    }
    ImGui::SetCursorPos({start.x, start.y + bodyH});
    shader_status_bar(s, w, statusH, false);
    ImGui::PopID();
    shader_apply_pending(s, w);
}
/* RePort Shaders lane (ReportShadersPage): the shader conversion workspace under report_ui's lane strip. */
void report_shaders_lane(State &s)
{
    auto &w = shader_workspace();
    if (const char *arg = RSR_TUT_REQUEST("report.shaders"))
    {
        auto batch = std::make_shared<J>();
        batch->CopyFrom(w.batch, batch->GetAllocator());
        ui::tutorial::on_exit([batch, manifest = w.manifest, job = w.job, output = w.output, run = w.run,
                               reportPath = w.reportPath, results = w.results, pack = w.pack, verify = w.verify] {
            auto &w = shader_workspace();
            w.batch.CopyFrom(*batch, w.batch.GetAllocator());
            w.manifest = manifest;
            w.output = output;
            w.run = run;
            w.reportPath = reportPath;
            w.results = results;
            w.pack = pack;
            w.verify = verify;
            ++w.batchRev;
            shader_select_job(w, job);
        });
        const std::string_view request(arg);
        auto &jobs = w.batch["jobs"];
        if (request == "batch" && !w.runPhase)
        {
            shader_load_batch(w, ui::tutorial::example("report/lists/shader_batch.json"));
            w.output = path_text(ui::tutorial::workspace() / "report" / "output" / "shaders", false);
            w.pack = w.verify = false;
        }
        else if (!w.manifest.empty() && ui::tutorial::in_workspace(path_utf8(w.manifest)))
        {
            if (request == "select")
            {
                shader_select_job(w, 0);
                w.props = true;
                w.propsTab = 0;
            }
            else if (request == "deselect") // the lane selects job 0 by itself when none is selected
                shader_select_job(w, int(jobs.Size()) - 1);
            else if (request == "rename" && !jobs.Empty())
            {
                if (w.job < 0)
                    shader_select_job(w, 0);
                w.fields["id"] = "tile_a";
                shader_commit_job(w);
            }
            else if (request == "add")
                shader_add_job(w, "");
            else if (request == "remove")
                for (unsigned i = jobs.Size(); i-- > 0;)
                    if (str(jobs[i], "source_wrapper").empty() && str(jobs[i], "source_material").empty())
                    {
                        w.results.erase(str(jobs[i], "id"));
                        jobs.Erase(jobs.Begin() + i);
                        ++w.batchRev;
                        shader_select_job(w, std::min(int(i), int(jobs.Size()) - 1));
                        break;
                    }
        }
    }
    auto practice = [&] { return !w.manifest.empty() && ui::tutorial::in_workspace(path_utf8(w.manifest)); };
    auto emptyJob = [](const V &job) { return str(job, "source_wrapper").empty() && str(job, "source_material").empty(); };
    auto hasJob = [&](auto &&test) {
        for (auto &job : w.batch["jobs"].GetArray())
            if (test(job))
                return true;
        return false;
    };
    RSR_TUT_STATE("report.shaders.idle", !w.runPhase && !s.running && s.queue.empty());
    RSR_TUT_STATE("report.shaders.batch_loaded", practice());
    RSR_TUT_STATE("report.shaders.first_selected", practice() && w.job == 0);
    RSR_TUT_STATE("report.shaders.renamed", practice() && hasJob([](const V &job) { return str(job, "id") == "tile_a"; }));
    RSR_TUT_STATE("report.shaders.empty_job", practice() && hasJob(emptyJob));
    RSR_TUT_STATE("report.shaders.no_empty_job", practice() && !hasJob(emptyJob));
    RSR_TUT_STATE("report.shaders.side_by_side", w.previewMode == 1);
    RSR_TUT_STATE("report.shaders.cube", w.mesh == 1);
    RSR_TUT_STATE("report.shaders.tab_packing", w.propsTab == 1);
    RSR_TUT_STATE("report.shaders.tab_log", w.bench == 1 || w.propsTab == 3);
    RSR_TUT_STATE("report.shaders.tab_single", w.propsTab == 2);
    reshader_layout(s, false);
}
/* Kept for callers that still name the conversion workspace (reshader test page). */
void shader_converter_ui(State &s)
{
    report_shaders_lane(s);
}
/* Buffers module (BuffersPage): Uber buffer fields with its own area header; "Shaders" opens the shader designer. */
void material_buffer_ui(State &s)
{
    reshader_layout(s, true);
}
