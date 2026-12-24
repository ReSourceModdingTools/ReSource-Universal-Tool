// Included inside rsr, alongside run_gui, to share its App and ImGui lifecycle.
bool universal_capture_page(const std::string &name);
void universal_stress_switch(ui::Module module);
void universal_capture_reverb_input(unsigned frame);

namespace igui
{
unsigned capture_number(const std::string &text, unsigned limit = UINT_MAX)
{
    unsigned value = 0;
    for (char c : text)
    {
        if (c < '0' || c > '9' || value > (limit - (c - '0')) / 10)
            throw Error("Invalid UI capture size or frame count");
        value = value * 10 + (c - '0');
    }
    if (!value)
        throw Error("Expected a positive UI capture size or frame count");
    return value;
}

ComPtr<ID3D11Texture2D> capture_target(App &a, unsigned width, unsigned height)
{
    {
        auto gpu = rsr::create_map_hardware_device(D3D11_CREATE_DEVICE_BGRA_SUPPORT);
        a.device = gpu.device;
        a.context = gpu.context;
    }
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> texture;
    if (!a.device || FAILED(a.device->CreateTexture2D(&desc, nullptr, &texture)) ||
        FAILED(a.device->CreateRenderTargetView(texture.Get(), nullptr, &a.target)))
        throw Error("Cannot create offscreen UI target");
    return texture;
}
// Optional offscreen layout exercise. Never entered by the interactive launcher.
void research_capture_fixture(App &a)
{
    auto &package = a.data->packages.emplace_back();
    package.path = L"preview.rpak";
    package.format = "rpak";
    auto add = [&](const char *type, std::string name) {
        auto &asset = package.assets.emplace_back();
        asset.guid = package.assets.size();
        asset.type = type;
        asset.name = std::move(name);
        return asset.guid;
    };
    add("mdl_", "models/preview_cube");
    for (auto name : {"side", "top", "base"})
    {
        auto id = add("matl", name);
        package.assets.front().dependencies.push_back(id);
    }
    for (int i = 1; i <= 8; ++i)
    {
        auto id = add("txtr", "surface_" + std::to_string(i));
        package.assets.front().dependencies.push_back(id);
    }
    for (auto name : {"idle", "turn", "tilt", "spin", "roll", "slide", "bounce", "stop", "rest", "reset"})
    {
        add("aseq", name);
        a.view->animations.push_back({0, package.assets.size() - 1});
    }
    add("efct", "glow");
    add("nut", "preview.nut");
    rebuild(*a.data);
    filter(a);
    a.active = a.selection_anchor = 0;
    a.selected = {0};
    auto model = std::make_shared<ModelPreview>();
    model->name = package.assets.front().name;
    model->source_guid = package.assets.front().guid;
    model->bounds_min = {-32, -32, -32};
    model->bounds_max = {32, 32, 32};
    for (int i = 0; i < 8; ++i)
    {
        auto &vertex = model->vertices.emplace_back();
        vertex.position = {i & 1 ? 1.f : -1.f, i & 2 ? 1.f : -1.f, i & 4 ? 1.f : -1.f};
        vertex.normal = vertex.position;
        for (auto &coord : vertex.position)
            coord *= 32.f;
    }
    model->indices = {0, 2, 1, 1, 2, 3, 4, 5, 6, 6, 5, 7, 0, 1, 4, 4, 1, 5,
                      2, 6, 3, 3, 6, 7, 0, 4, 2, 2, 4, 6, 1, 3, 5, 5, 3, 7};
    model->submeshes.push_back({0, 8, 0, 36});
    model->materials.push_back({"side", 0});
    model->bodyparts.push_back({"cube", 1, {"cube"}});
    model->lod_distances.push_back(0);
    a.view->model = model;
    if (!a.scene)
        throw Error(a.scene_failure);
    a.scene_ready = set_scene_model(a.scene, model, a.data, a.data->packages, model->source_guid).ready;
}
/* Shared capture contract for ReSearch: RUT_CAPTURE_OPEN=<path>[;<path>...] opens through load() (the Open /
   drop path), RUT_CAPTURE_SELECT=<text> selects the first asset whose name contains the text (case-insensitive)
   through select(); RSR_GUI_CAPTURE_ASSET_TYPE optionally restricts the match to one asset type. */
struct ResearchCapture
{
    bool active = false, selecting = false;
    std::string select, type;
    unsigned ready_frames = 0;
};
// ';'-separated path list from an environment or settings value (empty entries skipped).
std::vector<fs::path> capture_path_list(const wchar_t *name)
{
    std::vector<wchar_t> buffer(32768);
    std::vector<fs::path> paths;
    if (const auto length = rsr::env_setting_w(name, buffer.data(), DWORD(buffer.size()));
        length && length < buffer.size())
        for (std::wstring_view list(buffer.data(), length); !list.empty();)
        {
            const auto end = list.find(L';');
            if (const auto part = list.substr(0, end); !part.empty())
                paths.emplace_back(part);
            list = end == std::wstring_view::npos ? std::wstring_view{} : list.substr(end + 1);
        }
    return paths;
}
/* Any other module: RUT_CAPTURE_PACKAGES=<package>[;<package>...] mounts game packages through the same load() as
   ReSearch's Open, which shares them with every module that previews game assets (ReMDL, ReDirect, ...); the
   capture then waits for the load, texture streaming, scene compiles and thumbnails like a ReSearch capture. */
ResearchCapture capture_packages_open(App &a)
{
    ResearchCapture c;
    auto paths = capture_path_list(L"RUT_CAPTURE_PACKAGES");
    c.active = !paths.empty();
    if (c.active)
        load(a, std::move(paths), true, true); // the captured module stays on screen
    return c;
}
ResearchCapture research_capture_open(App &a)
{
    ResearchCapture c;
    std::vector<wchar_t> buffer(32768);
    if (const auto length = rsr::env_setting_w(L"RUT_CAPTURE_SELECT", buffer.data(), DWORD(buffer.size()));
        length && length < buffer.size())
        c.select = lower(utf8(std::wstring_view(buffer.data(), length)));
    if (wchar_t type[16]{}; rsr::env_setting_w(L"RSR_GUI_CAPTURE_ASSET_TYPE", type, 16))
        c.type = utf8(type);
    auto paths = capture_path_list(L"RUT_CAPTURE_OPEN");
    c.selecting = !c.select.empty() || !c.type.empty();
    c.active = c.selecting || !paths.empty();
    if (!paths.empty())
        load(a, std::move(paths));
    return c;
}
/* True while the requested open, selection or its preview is unfinished: packages loading, the selected asset
   decoding, the scene not yet ready, game shader stages compiling or texture upgrades pending. Ready must hold for 4
   frames, the same settle rule as the GUI capture (stable_frames >= 4). */
bool research_capture_pending(App &a, ResearchCapture &c)
{
    if (!c.active)
        return false;
    if (a.busy || a.loading_packages)
    {
        c.ready_frames = 0;
        return true;
    }
    if (c.selecting)
    {
        c.selecting = false;
        c.ready_frames = 0;
        for (std::size_t index = 0; index < a.data->rows.size(); ++index)
        {
            const auto ref = a.data->rows[index];
            const auto &asset = a.data->packages[ref.package].assets[ref.asset];
            if ((c.type.empty() || asset.type == c.type) &&
                (c.select.empty() || lower(asset.name).find(c.select) != std::string::npos))
            {
                a.selected = {index};
                a.selection_anchor = index;
                a.scroll_to_asset = index;
                select(a, index);
                return true;
            }
        }
        std::fprintf(stderr, "RUT_CAPTURE_SELECT: no asset matches\n");
    }
    const bool preview = a.view && (a.view->model || a.view->effect) && a.view->error.empty();
    /* Visible list and inspector thumbnails (textures decode, materials and models render through U-THUMB) must
       also be resident: nothing queued or decoding and no upload in the last frame. */
    const auto thumbs = ui::thumbnail_stats();
    const bool ready = (!preview || a.scene_ready) && tex_stream::settled() && !rsr::scene_views_compiling() &&
                       thumbs.queued == 0 && thumbs.uploads_last_frame == 0;
    c.ready_frames = ready ? c.ready_frames + 1 : 0;
    return c.ready_frames < 4;
}
// --ui-capture switch-stress report.txt [width height [switches]]
int stress_switches(App &a, const fs::path &output, unsigned width, unsigned height, unsigned switches)
{
    std::ofstream report(output);
    if (!report || switches < ui::kModuleCount)
        return 2;
    auto &io = ImGui::GetIO();
    auto draw = [&] {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        tex_stream::frame_tick();
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        io.ClearEventsQueue();
        io.DisplaySize = ImVec2(float(width), float(height));
        io.DeltaTime = 1.f / 60.f;
        render_gui_frame(a);
        // The interactive frame boundary stores recovered exceptions here.
        if (!a.error.empty())
            throw Error(a.error);
        ++a.frames;
    };
    // Prime the font atlas and initial ReSearch view before the first switch.
    universal_stress_switch(ui::Module::ReSearch);
    research_capture_fixture(a);
    draw();
    double worst = 0;
    unsigned slow = 0, measured = 0;
    for (unsigned i = 0; i < switches; ++i)
    {
        const auto module = ui::Module((i + 1) % ui::kModuleCount);
        const char *name = ui::module_info(module).name;
        report << i + 1 << ' ' << name << std::endl;
        for (unsigned j = 0; j < 1 + i % 4; ++j)
        {
            const auto start = std::chrono::steady_clock::now();
            if (!j)
                universal_stress_switch(module);
            draw();
            const double ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            ++measured;
            worst = std::max(worst, ms);
            if (ms > 250.0)
            {
                ++slow;
                report << "slow frame " << j + 1 << " ms=" << ms << std::endl;
            }
        }
    }
    report << "switches=" << switches << " frames=" << measured << " max_ms=" << worst << " over_250ms=" << slow
           << std::endl;
    return slow || !report ? 1 : 0;
}
// Scripted input for a capture, 1 step per line of the file RSR_UI_CAPTURE_INPUT names: "move X Y", "click X Y",
// "double X Y", "right X Y", "drag X Y X2 Y2", "wheel X Y NOTCHES", "type TEXT", "key NAME" (ImGui key name), "wait
// FRAMES", "shot FILE". Input goes to ImGui only, never to the desktop.
struct CaptureInput
{
    std::vector<std::function<void()>> frames; // what each coming frame does before it is drawn
    std::vector<std::pair<std::size_t, std::string>> shots; // saved once this many steps were drawn
    std::size_t at = 0;
    bool done() const { return at >= frames.size(); }
    void step()
    {
        if (!done())
            frames[at++]();
    }
};
CaptureInput capture_input_script(const std::filesystem::path &file)
{
    CaptureInput out;
    std::ifstream in(file);
    if (!in)
        throw Error("Cannot read the UI capture input " + path_text(file, false));
    auto &io = ImGui::GetIO();
    const auto wait = [&](int count) { out.frames.insert(out.frames.end(), std::size_t(std::max(0, count)), [] {}); };
    const auto button = [&](int which, bool down) {
        out.frames.push_back([&io, which, down] { io.AddMouseButtonEvent(which, down); });
        wait(2);
    };
    const auto move = [&](float x, float y) {
        out.frames.push_back([&io, x, y] { io.AddMousePosEvent(x, y); });
        wait(2);
    };
    std::string line;
    for (unsigned number = 1; std::getline(in, line); ++number)
    {
        std::istringstream words(line);
        std::string verb, text;
        if (!(words >> verb) || verb.front() == '#')
            continue;
        float x = 0, y = 0, x2 = 0, y2 = 0;
        const auto fail = [&] { throw Error("UI capture input line " + std::to_string(number) + ": " + line); };
        if (verb == "wait")
        {
            if (!(words >> x))
                fail();
            wait(int(x));
        }
        else if (verb == "type" || verb == "shot" || verb == "key")
        {
            std::getline(words >> std::ws, text);
            while (!text.empty() && text.back() == '\r')
                text.pop_back();
            if (verb == "type")
                out.frames.push_back([&io, text] { io.AddInputCharactersUTF8(text.c_str()); });
            else if (verb == "shot")
                out.shots.emplace_back(out.frames.size(), text);
            else
            {
                ImGuiKey key = ImGuiKey_None;
                for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; ++k)
                    if (text == ImGui::GetKeyName(ImGuiKey(k)))
                        key = ImGuiKey(k);
                if (key == ImGuiKey_None)
                    fail();
                for (const bool down : {true, false})
                    out.frames.push_back([&io, key, down] { io.AddKeyEvent(key, down); });
            }
            wait(2);
        }
        else
        {
            if (!(words >> x >> y))
                fail();
            move(x, y);
            if (verb == "click" || verb == "right")
                for (const bool down : {true, false})
                    button(verb == "right", down);
            else if (verb == "double")
                for (int i = 0; i < 2; ++i)
                    for (const bool down : {true, false})
                        button(0, down);
            else if (verb == "drag" && words >> x2 >> y2)
            {
                button(0, true);
                for (int i = 1; i <= 8; ++i)
                    move(x + (x2 - x) * float(i) / 8, y + (y2 - y) * float(i) / 8);
                button(0, false);
            }
            else if (verb == "wheel" && words >> x2)
            {
                out.frames.push_back([&io, x2] { io.AddMouseWheelEvent(0, x2); });
                wait(4);
            }
            else if (verb != "move")
                fail();
        }
    }
    return out;
}
} // igui

int run_ui_capture(const std::vector<std::string> &args)
{
    using namespace igui;
    if (args.size() < 3 || args.size() > 6 || args[2].empty())
        return 2;
    constexpr unsigned maxSize = D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;
    const unsigned width = args.size() >= 5 ? capture_number(args[3], maxSize) : 1900;
    const unsigned height = args.size() >= 5 ? capture_number(args[4], maxSize) : 1000;
    const unsigned frames = args.size() == 4 || args.size() == 6 ? capture_number(args.back()) : 90;

    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    const bool stress = !_stricmp(args[1].c_str(), "switch-stress");
    if (stress)
    {
        _set_error_mode(_OUT_TO_STDERR);
        _set_abort_behavior(0, _CALL_REPORTFAULT);
    }
    const auto com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ImGui_ImplWin32_EnableDpiAwareness();
    ui::tutorial::capture_run(); // cards stay hidden unless RSR_GUI_CAPTURE_TUTORIAL asks for them
    App a;
    load_gui_preferences(a, {});
    // A message-only HWND gives the backend and scene a host that cannot be shown.
    a.window = CreateWindowExW(0, L"STATIC", nullptr, 0, 0, 0, width, height, HWND_MESSAGE, nullptr,
                               GetModuleHandleW(nullptr), nullptr);
    if (!a.window)
        throw Error("Cannot create UI capture host");
    rsr::alloc_trace_start(); // before the first device creates resources
    auto texture = capture_target(a, width, height);
    initialize_gui(a, false);
    auto &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    int result = 2;
    try
    {
        if (stress)
        {
            result = stress_switches(a, path_utf8(args[2]), width, height,
                                     args.size() == 4 || args.size() == 6 ? frames : 200);
        }
        else if (universal_capture_page(args[1]))
        {
            /* Settings category for this capture (the same RSR_GUI_CAPTURE_PREFS index application_settings reads
               in GUI capture mode, where capture_path is already set). */
            if (wchar_t category[8]{}; rsr::env_setting_w(L"RSR_GUI_CAPTURE_PREFS", category, 8))
                igui::shell().pref_category =
                    std::clamp(int(wcstol(category, nullptr, 10)), 0, int(std::size(igui::kPrefCategories)) - 1);
            const bool researchPage =
                _stricmp(args[1].c_str(), "ReSearch") == 0 || _stricmp(args[1].c_str(), "retriever") == 0;
            if (researchPage && rsr::env_setting_w(L"RSR_UI_CAPTURE_EXPLORER_DEMO", nullptr, 0))
                research_capture_fixture(a);
            auto research = researchPage ? research_capture_open(a) : capture_packages_open(a);
            bool researchPending = research.active;
            /* how long a page that is still loading may extend the capture: RSR_UI_CAPTURE_LOADING_SECONDS (environment
               or settings store), 10 by default */
            double waitSeconds = 10;
            if (const char *w = rsr::env_setting("RSR_UI_CAPTURE_LOADING_SECONDS"); w && std::atof(w) > 0)
                waitSeconds = std::atof(w);
            const auto deadline = GetTickCount64() + std::uint64_t(waitSeconds * 1000);
            /* The saved frame must be drawn after loading ended: work that finishes during or after a frame was drawn
               as still loading in it, so 1 more frame is drawn once nothing is pending. */
            bool drawnLoading = true;
            for (unsigned i = 0; i < frames || ((drawnLoading || universal_capture_loading() || researchPending) &&
                                                GetTickCount64() < deadline);
                 ++i)
            {
                drawnLoading = universal_capture_loading() || researchPending;
                if (i >= frames)
                    Sleep(1);
                tex_stream::frame_tick();
                ImGui_ImplDX11_NewFrame();
                ImGui_ImplWin32_NewFrame();
                io.ClearEventsQueue();
                if (!_stricmp(args[1].c_str(), "ReAudition") || !_stricmp(args[1].c_str(), "reverberate"))
                    universal_capture_reverb_input(i);
                io.DisplaySize = ImVec2(float(width), float(height));
                io.DeltaTime = 1.f / 60.f;
                render_gui_frame(a);
                ++a.frames;
                researchPending = research_capture_pending(a, research);
            }
            if (const char *script = rsr::env_setting("RSR_UI_CAPTURE_INPUT"); script && *script)
            {
                auto input = capture_input_script(path_utf8(script));
                for (auto shot = input.shots.begin(); !input.done() || shot != input.shots.end();)
                {
                    tex_stream::frame_tick();
                    ImGui_ImplDX11_NewFrame();
                    ImGui_ImplWin32_NewFrame();
                    io.ClearEventsQueue();
                    input.step();
                    io.DisplaySize = ImVec2(float(width), float(height));
                    io.DeltaTime = 1.f / 60.f;
                    render_gui_frame(a);
                    ++a.frames;
                    for (; shot != input.shots.end() && shot->first <= input.at; ++shot)
                    {
                        a.capture_path = path_utf8(shot->second);
                        capture(a, texture.Get());
                    }
                }
            }
            a.capture_path = path_utf8(args[2]);
            capture(a, texture.Get());
            rsr::load_trace("capture: saved; " + rsr::map::map_assets_memory_report());
            rsr::alloc_trace_report("capture-saved");
            result = 0;
        }
    }
    catch (const std::exception &e)
    {
        std::fprintf(stderr, "%s\n", e.what());
    }
    a.locator_stop.request_stop();
    if (a.worker.joinable())
        a.worker.join();
    // Same exit contract as the GUI (imgui_gui.cpp): the frame is saved, so the process ends here. Background readers
    // (sky presets, asset index, thumbnails, packages) may still run and use module statics; returning from main would
    // destroy those statics under them during static destruction.
    std::fflush(nullptr);
    TerminateProcess(GetCurrentProcess(), UINT(result));
    universal_shutdown();
    map_editor_set_font(nullptr);
    a.texture.reset();
    DestroyWindow(a.scene);
    shutdown_gui();
    DestroyWindow(a.window);
    if (SUCCEEDED(com))
        CoUninitialize();
    return result;
}
