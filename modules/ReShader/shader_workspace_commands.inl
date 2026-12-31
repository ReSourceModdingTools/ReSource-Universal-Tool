// Shared workspace command dispatcher, palette, status bar and keys.
// Merge 2026-12-19 split (research/merge-20261219/SPEC.md). Owner: P9 designer preview and workspace core. Included by universal_shader_ui.inl in a fixed order.
/* Makes a shader pair from the 2 installed games in a new folder under the one the person chooses. */
void shader_from_games(State &s, ShaderWorkspace &w, const char *tool, const std::string &name)
{
    const auto game = skit::game_root(s);
    if (game.empty())
    {
        universal_settings();
        return;
    }
    const auto folder = pick(true);
    if (folder.empty())
        return;
    std::error_code ec;
    fs::path out = path_utf8(folder) / path_utf8(name);
    for (int i = 2; fs::exists(out, ec); ++i)
        out = path_utf8(folder) / path_utf8(name + "_" + std::to_string(i));
    w.gamesOutput = path_text(out, false);
    std::vector<std::string> args{tool, "from-games", "--target-game", game, "--output-dir", w.gamesOutput};
    if (const auto it = s.values.find("redeploy/tf2"); it != s.values.end() && !it->second.empty())
        args.insert(args.end(), {"--source-game", it->second}); // the folder chosen in ReDeploy
    w.gamesRun = enqueue(s, args);
}
/* Shows the new folder once its job is done; what failed is in the job log. */
void shader_games_poll(ShaderWorkspace &w)
{
    if (!w.gamesRun || w.gamesRun->state != State::JobRun::Finished)
        return;
    if (w.gamesRun->code == 0)
        ShellExecuteW(nullptr, L"open", path_utf8(w.gamesOutput).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    w.gamesRun.reset();
}
void shader_run_command(State &s, ShaderWorkspace &w)
{
    shader_games_poll(w);
    if (w.loadAfterExport && w.cmd == ShaderCmd::None && !shader_parameters_saving(s, w))
    {
        const auto files = *std::exchange(w.loadAfterExport, std::nullopt);
        if (!shader_parameters_unsaved(w))
        {
            shader_value(s, "shader") = files.first;
            shader_value(s, "buffer") = files.second;
            w.cmd = ShaderCmd::LoadUber;
        }
    }
    const auto cmd = w.cmd;
    const int arg = w.cmdArg;
    w.cmd = ShaderCmd::None;
    w.cmdArg = -1;
    auto &jobs = w.batch["jobs"];
    switch (cmd)
    {
    case ShaderCmd::None:
        break;
    case ShaderCmd::OpenBatch: {
        auto p = pick();
        if (!p.empty())
            shader_load_batch(w, path_utf8(p));
        break;
    }
    case ShaderCmd::SaveBatchAs: {
        auto p = pick(false, true);
        if (!p.empty())
        {
            write(path_utf8(p), json(w.batch));
            w.manifest = p;
        }
        break;
    }
    case ShaderCmd::LoadExample:
        shader_load_batch(w, shader_home() / "example.json");
        break;
    case ShaderCmd::GameBloom:
        shader_from_games(s, w, "source-bloom", "tf2_bloom");
        break;
    case ShaderCmd::GameExposure:
        shader_from_games(s, w, "source-exposure", "tf2_exposure");
        break;
    case ShaderCmd::RunAll:
        shader_run_batch(s, w, w.batch, false);
        break;
    case ShaderCmd::CancelRun:
        if (w.runPhase)
            cancel_jobs(s, w.runPage);
        break;
    case ShaderCmd::RunJob:
        shader_run_one(s, w, arg < 0 ? w.job : arg);
        break;
    case ShaderCmd::NewJob:
        shader_add_job(w, {});
        break;
    case ShaderCmd::RemoveJob: {
        const int i = arg < 0 ? w.job : arg;
        if (i >= 0 && i < int(jobs.Size()))
        {
            w.results.erase(str(jobs[i], "id"));
            jobs.Erase(jobs.Begin() + i);
            ++w.batchRev;
            shader_select_job(w, std::min(i, int(jobs.Size()) - 1));
        }
        break;
    }
    case ShaderCmd::AddJobs: {
        auto p = pick();
        if (!p.empty())
            shader_add_job(w, p);
        break;
    }
    case ShaderCmd::FixJob: {
        if (w.runPhase)
            throw Error("A conversion is already running. Wait for it to finish.");
        if (arg < 0 || arg >= int(jobs.Size()) || arg >= int(w.views.size()))
            break;
        const int kind = w.views[arg].fixKind;
        auto &a = w.batch.GetAllocator();
        if (kind == 1)
        {
            for (auto k : {"pixel", "vertex"})
            {
                if (jobs[arg].HasMember(k))
                    jobs[arg][k].SetUint(0);
                else
                    jobs[arg].AddMember(V(k, a), V(0u), a);
            }
        }
        else if (kind == 2)
        {
            auto p = pick();
            if (p.empty())
                break;
            const bool wrapper = lower(path_text(path_utf8(p).extension())) == ".msw";
            shader_string(jobs[arg], a, wrapper ? "source_wrapper" : "source_material", p);
        }
        else if (kind == 3)
            w.pack = false;
        ++w.batchRev;
        if (w.job == arg)
            shader_select_job(w, arg);
        shader_run_one(s, w, arg);
        break;
    }
    case ShaderCmd::ConvertShader: {
        if (shader_value(s, "shader").empty())
        {
            auto p = pick();
            if (p.empty())
                break;
            shader_value(s, "shader") = p;
        }
        if (shader_field(s, "verify_research"))
            shader_value(s, "verify_research") = w.verify && w.pack ? "true" : "false";
        shader_value(s, "repak") = w.pack ? effective_pack_tool(s) : "";
        shader_value(s, "inspect") = "false";
        enqueue(s, arguments(s));
        break;
    }
    case ShaderCmd::PickShader: {
        auto p = pick();
        if (!p.empty())
            shader_value(s, "shader") = p;
        break;
    }
    case ShaderCmd::InspectJob: {
        if (w.job < 0 || w.job >= int(jobs.Size()))
            break;
        const auto wrapper = str(jobs[w.job], "source_wrapper");
        if (wrapper.empty())
            throw Error("This job has no shader set. Choose one, or a material with one, first.");
        shader_value(s, "shader") = wrapper;
    }
        [[fallthrough]];
    case ShaderCmd::InspectContract: {
        shader_value(s, "inspect") = "true";
        shader_value(s, "repak").clear();
        enqueue(s, arguments(s));
        shader_value(s, "inspect") = "false";
        break;
    }
    case ShaderCmd::OpenOutput:
        shader_open(w.reportPath, true);
        break;
    case ShaderCmd::OpenReport:
        shader_open(w.reportPath, false);
        break;
    case ShaderCmd::LoadUber: {
        if (shader_materials_context(s))
        {
            shader_load_uber(s, w, shader_value(s, "shaderset"), shader_value(s, "uber"));
            break;
        }
        if (shader_parameters_unsaved(w))
            if (const int answer = shader_parameters_question(GetActiveWindow()); answer != IDNO)
            {
                if (answer == IDYES)
                    w.loadAfterExport.emplace(shader_value(s, "shader"), shader_value(s, "buffer"));
                // The changed parameters belong to the files they were read from.
                shader_value(s, "shader") = w.fieldsShader;
                shader_value(s, "buffer") = w.fieldsBuffer;
                if (answer == IDYES)
                    w.cmd = ShaderCmd::ExportUber;
                break;
            }
        shader_load_uber(s, w, {}, {});
        break;
    }
    case ShaderCmd::ExportUber: {
        /* The writer never replaces a file, so a file that is there already asks for another name. */
        auto &output = shader_value(s, "output");
        std::error_code ec;
        if (output.empty() || fs::exists(path_utf8(output), ec))
        {
            output = pick(false, true);
            if (!output.empty() && !path_utf8(output).has_extension())
                output += ".uber";
        }
        if (!output.empty())
        {
            auto path = rsr::workspace_root() / "projects" / ("uber-values-" + std::to_string(GetTickCount64()) + ".json");
            write(path, json(w.edits));
            shader_value(s, "values") = path_text(path, false);
            w.sentRun = enqueue(s, arguments(s));
            w.sentEdits = json(w.edits);
            w.sentOutput = output;
        }
        break;
    }
    case ShaderCmd::SaveProject:
        shader_save_material(s, w, false);
        break;
    case ShaderCmd::SavePack:
        shader_save_material(s, w, true);
        break;
    case ShaderCmd::Validate: {
        shader_check_sources(s, w);
        auto req = shader_material_request(s, w, false);
        shader_request(s, "validate", req);
        break;
    }
    case ShaderCmd::LoadMaterial: {
        auto p = pick();
        if (!p.empty())
        {
            shader_render_reference(w, path_utf8(p), shader_value(s, "type"));
            shader_adopt_reference(s, w, read(path_utf8(p)));
        }
        break;
    }
    case ShaderCmd::ResetReference:
        w.renderState = w.reference;
        break;
    case ShaderCmd::ReflectSlots: {
        if (shader_value(s, "shaderset").empty())
            throw Error("Choose File under Shader and its shader set (.msw) first.");
        J req;
        req.SetObject();
        shader_string(req, req.GetAllocator(), "shader", shader_value(s, "shaderset"));
        shader_request(s, "slots", req);
        break;
    }
    case ShaderCmd::AddSlot: {
        ShaderWorkspace::Texture t;
        t.slot = w.textures.empty() ? 0 : w.textures.back().slot + 1;
        w.textures.push_back(t);
        w.slot = int(w.textures.size()) - 1;
        break;
    }
    case ShaderCmd::EditUber:
    case ShaderCmd::OpenUber: {
        if (const int buffers = catalog_tool_index(s, "material-buffer");
            buffers >= 0 && shader_materials_context(s) && shader_field(s, "shaderset"))
        {
            auto shader = shader_value(s, "shaderset"), uber = shader_value(s, "uber");
            const int tool = s.tool, action = s.action;
            s.tool = buffers;
            s.action = 0;
            shader_value(s, "shader") = shader;
            shader_value(s, "buffer") = uber;
            s.tool = tool;
            s.action = action;
        }
        w.uberTab = 0;
        w.props = true;
        w.pendingSpace = 1;
        break;
    }
    case ShaderCmd::InspectSource: {
        J req;
        req.SetObject();
        shader_string(req, req.GetAllocator(), "source", shader_value(s, "source"));
        shader_string(req, req.GetAllocator(), "target", shader_value(s, "target"));
        shader_request(s, "describe", req);
        break;
    }
    case ShaderCmd::Routes: {
        J req;
        req.SetObject();
        shader_request(s, "routes", req);
        break;
    }
    case ShaderCmd::PickSlot: {
        auto p = pick();
        if (p.empty())
            break;
        if (auto *special = shader_special_slot(s, w))
            *special = p;
        else if (arg >= 0 && arg < int(w.textures.size()))
        {
            w.textures[arg].dds = p;
            w.slot = arg;
        }
        else
            shader_assign_texture(s, w, p);
        break;
    }
    case ShaderCmd::LoadLibrary: {
        // The new material's state replaces an edited one; slot files stay.
        if (shader_materials_context(s) && w.renderState != w.reference && !md_confirm_leave(s, w, GetActiveWindow()))
            break;
        shader_load_library(s, w, arg);
        break;
    }
    }
}
void shader_apply_pending(State &s, ShaderWorkspace &w)
{
    if (w.pendingSpace >= 0)
    {
        const int space = w.pendingSpace;
        w.pendingSpace = -1;
        if (space == 2)
        {
            switch_module(s, ui::Module::ReDesign);
        }
        else
            shader_set_uber_tab(s, space == 1);
    }
    if (w.pendingModule >= 0)
    {
        const auto m = ui::Module(w.pendingModule);
        w.pendingModule = -1;
        switch_module(s, m);
    }
}
void shader_register_palette()
{
    static bool done = false;
    if (done)
        return;
    done = true;
    namespace pal = ui::palette;
    struct Item
    {
        const char *id;
        const char *label;
        const char *context;
        ui::Module module;
        ShaderCmd cmd;
        int space;
        ui::Icon icon;
        const char *keywords;
        int lane = -1; // RePort lane page the command runs in (conversion moved to RePort), -1 = module page
    };
    static const Item items[] = {
        {"reshader.run-all", "Run all shader jobs", "reshader", ui::Module::RePort, ShaderCmd::RunAll, 0, ui::Icon::Play,
         "batch convert run", ReportShadersPage},
        {"reshader.cancel", "Cancel shader jobs", "reshader", ui::Module::RePort, ShaderCmd::CancelRun, 0, ui::Icon::Stop,
         "stop abort", ReportShadersPage},
        {"reshader.run-job", "Convert this shader job", "reshader", ui::Module::RePort, ShaderCmd::RunJob, 0, ui::Icon::Play,
         "job convert single", ReportShadersPage},
        {"reshader.open-batch", "Open shader batch", "reshader", ui::Module::RePort, ShaderCmd::OpenBatch, 0,
         ui::Icon::Folder, "manifest load", ReportShadersPage},
        {"reshader.save-batch", "Save shader batch as", "reshader", ui::Module::RePort, ShaderCmd::SaveBatchAs, 0,
         ui::Icon::Download, "manifest save", ReportShadersPage},
        {"reshader.example", "Load example shader batch", "reshader", ui::Module::RePort, ShaderCmd::LoadExample, 0,
         ui::Icon::File, "sample", ReportShadersPage},
        {"reshader.new-job", "New shader job", "reshader", ui::Module::RePort, ShaderCmd::NewJob, 0, ui::Icon::Plus, "add", ReportShadersPage},
        {"reshader.add-jobs", "Add shader job from file", "reshader", ui::Module::RePort, ShaderCmd::AddJobs, 0,
         ui::Icon::Plus, "material shaderset drop", ReportShadersPage},
        {"reshader.remove-job", "Remove shader job", "reshader", ui::Module::RePort, ShaderCmd::RemoveJob, 0,
         ui::Icon::Trash, "delete", ReportShadersPage},
        {"reshader.convert-shader", "Convert shader file", "reshader", ui::Module::RePort, ShaderCmd::ConvertShader,
         0, ui::Icon::ReShader, "single shader", ReportShadersPage},
        {"reshader.inspect", "Inspect shader file", "reshader", ui::Module::RePort, ShaderCmd::InspectContract, 0,
         ui::Icon::Info, "source contract reflection", ReportShadersPage},
        {"reshader.open-output", "Open shader output folder", "reshader", ui::Module::RePort, ShaderCmd::OpenOutput, 0,
         ui::Icon::Folder, "results", ReportShadersPage},
        {"reshader.open-report", "Open shader batch report", "reshader", ui::Module::RePort, ShaderCmd::OpenReport, 0,
         ui::Icon::File, "results json", ReportShadersPage},
        {"reshader.game-bloom", "Make the TF|2 bloom for Season 3", "", ui::Module::ReShader, ShaderCmd::GameBloom, -1,
         ui::Icon::ReShader, "source bloom shader game"},
        {"reshader.game-exposure", "Make the TF|2 exposure for Season 3", "", ui::Module::ReShader,
         ShaderCmd::GameExposure, -1, ui::Icon::ReShader, "source exposure shaders brightness adaptation game"},
        {"reshader.uber", "Parameters of a material", "", ui::Module::ReShader, ShaderCmd::None, 1, ui::Icon::Buffers,
         "buffers uber buffer material fields values"},
        {"reshader.load-uber", "Read the parameters again", "", ui::Module::ReShader, ShaderCmd::LoadUber, 1,
         ui::Icon::Refresh, "load reflected uber fields buffers"},
        {"reshader.export-uber", "Save parameters", "", ui::Module::ReShader, ShaderCmd::ExportUber, 1, ui::Icon::Download,
         "export .uber buffer buffers"},
        {"redesign.save-pack", "Pack material into RPAKs", "redesign", ui::Module::ReDesign, ShaderCmd::SavePack, -1,
         ui::Icon::RePackage, "rpak save and pack"},
        {"redesign.save", "Save material", "redesign", ui::Module::ReDesign, ShaderCmd::SaveProject, -1,
         ui::Icon::Download, ""},
        {"redesign.validate", "Validate material", "redesign", ui::Module::ReDesign, ShaderCmd::Validate, -1,
         ui::Icon::Check, "check"},
        {"redesign.load-json", "Open material file", "redesign", ui::Module::ReDesign, ShaderCmd::LoadMaterial, -1,
         ui::Icon::Folder, "load json reference render state"},
        {"redesign.reset", "Reset render states to the game material", "redesign", ui::Module::ReDesign,
         ShaderCmd::ResetReference, -1, ui::Icon::Refresh, ""},
        {"redesign.reflect", "Read the texture slots from the shader", "redesign", ui::Module::ReDesign,
         ShaderCmd::ReflectSlots, -1, ui::Icon::Texture, "reflect slots"},
        {"redesign.add-slot", "Add texture slot", "redesign", ui::Module::ReDesign, ShaderCmd::AddSlot, -1,
         ui::Icon::Plus, "texture"},
        {"redesign.load-uber", "Load parameters", "redesign", ui::Module::ReDesign, ShaderCmd::LoadUber, -1,
         ui::Icon::Sliders, "uber buffer reflect fields"},
        {"redesign.edit-uber", "Edit all parameters", "redesign", ui::Module::ReDesign, ShaderCmd::EditUber, -1,
         ui::Icon::Buffers, "uber buffer"},
        {"redesign.inspect", "Inspect TF|2 material source", "", ui::Module::RePort,
         ShaderCmd::InspectSource, -1, ui::Icon::Info, "describe", ReportMaterialsPage},
        {"redesign.routes", "Supported material conversions", "", ui::Module::RePort, ShaderCmd::Routes, -1,
         ui::Icon::List, "routes", ReportMaterialsPage}};
    for (const auto &it : items)
    {
        pal::Entry e;
        e.id = it.id;
        e.label = it.label;
        e.group = ui::module_info(it.module).name;
        e.keywords = it.keywords;
        e.context = it.context;
        e.kind = ui::palette::Kind::Command;
        e.icon = it.icon;
        const Item *item = &it;
        e.run = [item] {
            auto &s = state();
            auto &w = shader_workspace();
            if (item->lane >= 0)
                open_report_lane(s, item->lane);
            else
                switch_module(s, item->module);
            if (item->space == 1)
                shader_set_uber_tab(s, true);
            w.cmd = item->cmd;
        };
        pal::add(std::move(e));
    }
    for (bool verify : {false, true})
    {
        pal::Entry e;
        e.id = verify ? "reshader.verify" : "reshader.pack";
        e.context = "reshader"; // conversion settings of the RePort Shaders lane
        e.group = ui::module_info(ui::Module::RePort).name;
        e.label = verify ? "Verify with ReSource ReSearch" : "Pack into RPAKs";
        e.kind = pal::Kind::Setting;
        e.keep_open = true;
        const auto field = verify ? &ShaderWorkspace::verify : &ShaderWorkspace::pack;
        e.enabled = [verify] {
            return !verify || shader_workspace().pack;
        };
        e.run = [field] {
            auto &setting = shader_workspace().*field;
            setting = !setting;
        };
        e.value = [field](char *out, int size) {
            std::snprintf(out, size, "%s", shader_workspace().*field ? "On" : "Off");
        };
        pal::add(std::move(e));
    }
    /* Designer flows 0-2 (md_flow_ids order), then the TF|2 convert entry that opens the RePort Materials lane. */
    static const char *const flows[] = {"Create material", "Create particle material", "Create opaque material",
                                        "Convert TF|2 (R2) material"};
    static_assert(std::size(flows) == std::size(md_flow_ids) + 1);
    for (int i = 0; i < int(std::size(flows)); ++i)
    {
        pal::Entry e;
        e.id = "redesign.flow." + std::to_string(i);
        e.label = flows[i];
        e.group = "ReDesign";
        e.keywords = "workflow material";
        e.kind = ui::palette::Kind::Tool;
        e.icon = ui::Icon::ReDesign;
        // The TF|2 convert flow moved to the RePort Materials lane; the authoring flows stay in the designer.
        const bool convert = i == int(std::size(flows)) - 1;
        if (convert)
        {
            e.group = ui::module_info(ui::Module::RePort).name;
            e.icon = ui::Icon::RePort;
        }
        e.run = [i, convert] {
            auto &s = state();
            if (convert)
            {
                open_report_lane(s, ReportMaterialsPage);
                return;
            }
            switch_module(s, ui::Module::ReDesign);
            md_set_flow(shader_workspace(), i);
        };
        pal::add(std::move(e));
    }
}
void shader_status_bar(State &s, ShaderWorkspace &w, float height, bool design)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    auto *d = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    d->AddRectFilled(p, {p.x + width, p.y + height}, t.panel);
    d->AddLine(p, {p.x + width, p.y}, t.line);
    RSR_TUT_TARGET_RECT("shaderworkspace.status", p, ImVec2(p.x + width, p.y + height));
    ImGui::SetCursorScreenPos({p.x + m.space_m, p.y + (height - ImGui::GetFrameHeight()) * .5f});
    ImGui::BeginGroup();
    ui::push_font_small();
    if (design)
    {
        ui::status_hint("Wheel", "Zoom preview");
        ImGui::SameLine(0, m.space_l);
        ui::status_hint("Click slot", "Inspect texture");
        ImGui::SameLine(0, m.space_l);
        ui::status_hint("Drop", "Assign texture");
    }
    else
    {
        if (ui::link_button("Log"))
        {
            w.props = true;
            if (s.page == BuffersPage)
                w.uberTab = 1;
            else
                w.propsTab = 3;
        }
        RSR_TUT_CONTROL("shaderworkspace.log");
        const auto &lines = w.logLines;
        int i = int(lines.size()) - 1;
        if (i >= 0 && size_t(lines[i]) == w.logText.size())
            --i;
        const auto pos = ImGui::GetItemRectMax();
        const float ty = p.y + (height - ImGui::GetFontSize()) * .5f, clipX = p.x + width - 220 * m.scale;
        if (w.runPhase)
        {
            char run[64];
            const float fs = ImGui::GetFontSize();
            shader_spinner(d, {pos.x + m.space_l + fs * .4f, p.y + height * .5f}, fs * .35f, t.accent);
            shader_text(d, {pos.x + m.space_l + fs * 1.2f, ty}, t.text, shader_run_text(s, w, run, sizeof(run)), clipX);
        }
        else if (!w.runError.empty())
        {
            const auto nl = w.runError.find('\n');
            const std::string first = w.runError.substr(0, nl);
            shader_text(d, {pos.x + m.space_l, ty}, t.err, first.c_str(), clipX);
            if (ImGui::IsMouseHoveringRect({pos.x, p.y}, {clipX, p.y + height}))
                ImGui::SetTooltip("%s", w.runError.c_str());
        }
        else if (i >= 0)
            shader_text(d, {pos.x + m.space_l, ty}, t.dim, w.logText.c_str() + lines[i], clipX);
        else
        {
            ImGui::SameLine(0, m.space_m);
            ui::status_hint("F3", "Commands");
        }
    }
    const bool found = !pack_tool_seen(s).empty();
    const char *pack = found ? "RePackage ready" : "RePackage not found";
    const float pw = ImGui::CalcTextSize(pack).x + m.space_l * 2;
    ui::same_line_right(pw + m.space_m, m.space_l);
    ui::status_dot(found ? ui::Tone::Ok : ui::Tone::Warn);
    ImGui::SameLine(0, m.space_s);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float room = std::max(1.f, std::min(ImGui::CalcTextSize(pack).x, p.x + width - m.space_s - at.x));
    ImGui::Dummy({room, ImGui::GetTextLineHeight()});
    ui::text_fit(d, at, at.x + room, t.dim, pack);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(found
                              ? "RePackage packs the converted files into RPAKs. Change its path in Settings, Paths."
                              : "Set the RePackage path in Settings, Paths to pack RPAKs.");
    ui::pop_font();
    ImGui::EndGroup();
    ImGui::SetCursorScreenPos({p.x, p.y + height});
    ImGui::Dummy({0, 0});
}
void shader_keys(ShaderWorkspace &w, bool design)
{
    const auto &io = ImGui::GetIO();
    if (io.WantTextInput || (!design && ui::palette::is_open()) ||
        !ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))
        return;
    if (!design && state().page == ReportShadersPage && io.KeyCtrl && !io.KeyAlt && !io.KeyShift)
    {
        if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) && !w.batch["jobs"].Empty() && !w.runPhase)
            w.cmd = ShaderCmd::RunAll;
        if (ImGui::IsKeyPressed(ImGuiKey_N, false))
            w.cmd = ShaderCmd::NewJob;
    }
    if (!io.KeyCtrl && !io.KeyShift && !io.KeyAlt)
    {
        if (ImGui::IsKeyPressed(ImGuiKey_O, false))
        {
            w.orbit = (w.orbit + 1) % 12;
            w.lightTool = false;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_L, false))
        {
            w.light = (w.light + 1) % 12;
            w.lightTool = true;
            w.flat = false;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Home, false))
            w.framePreview();
    }
    if (ImGui::IsKeyPressed(ImGuiKey_N, false) && !io.KeyCtrl && !io.KeyShift && !io.KeyAlt)
        w.props = !w.props;
    if (ImGui::IsKeyPressed(ImGuiKey_B, false) && io.KeyShift && !io.KeyCtrl && !design)
        w.shelf = !w.shelf;
    if (ImGui::IsKeyPressed(ImGuiKey_T, false) && !io.KeyCtrl && !io.KeyShift && !io.KeyAlt && design)
        w.library = !w.library;
}
/* Tutorial support for the preview buttons of ReShader and Buffers (research/tutorials/API.md): does what a button
   does when a step asks for it, and reports each change, whether it came from a button, a key or a step. */
void shader_view_tutorial(ShaderWorkspace &w)
{
    namespace tut = rsr::ui::tutorial;
    struct View
    {
        int orbit, light, frame, mesh;
        bool flat, grid;
    };
    static std::optional<View> seen;
    if (!tut::g_live)
    {
        seen.reset();
        return;
    }
    if (const char *arg = RSR_TUT_REQUEST("shaderworkspace.view"))
    {
        tut::on_exit([&w, orbit = w.orbit, light = w.light, lightTool = w.lightTool, mesh = w.mesh, flat = w.flat,
                      grid = w.grid, maximized = w.maximized, cam = w.cam] {
            w.orbit = orbit;
            w.light = light;
            w.lightTool = lightTool;
            w.mesh = mesh;
            w.flat = flat;
            w.grid = grid;
            w.maximized = maximized;
            w.cam = cam;
        });
        const std::string what = arg;
        if (what == "orbit")
        {
            w.orbit = (w.orbit + 1) % 12;
            w.lightTool = false;
        }
        else if (what == "light")
        {
            w.light = (w.light + 1) % 12;
            w.lightTool = true;
            w.flat = false;
        }
        else if (what == "lighting")
            w.flat = !w.flat;
        else if (what == "grid")
            w.grid = !w.grid;
        else if (what == "frame")
            w.framePreview();
        else if (what == "maximize")
            w.maximized = !w.maximized;
        else if (what == "shape")
            w.mesh = 1 - w.mesh;
    }
    if (seen && seen->orbit != w.orbit)
        RSR_TUT_EVENT("shaderworkspace.turned");
    if (seen && seen->light != w.light)
        RSR_TUT_EVENT("shaderworkspace.light_moved");
    if (seen && seen->flat != w.flat)
        RSR_TUT_EVENT("shaderworkspace.lighting_switched");
    if (seen && seen->grid != w.grid)
        RSR_TUT_EVENT("shaderworkspace.grid_switched");
    if (seen && seen->frame != w.frameId)
        RSR_TUT_EVENT("shaderworkspace.view_reset");
    if (seen && seen->mesh != w.mesh)
        RSR_TUT_EVENT("shaderworkspace.shape_switched");
    seen = View{w.orbit, w.light, w.frameId, w.mesh, w.flat, w.grid};
}
