// ReSearch frontend translation unit split from imgui_gui.cpp; shared types in imgui_gui_shared.hpp.
#include "imgui_gui_shared.hpp"
#include "foundation/alloc_trace.hpp"
#include "foundation/ui_tutorial.hpp"
#include "foundation/ui_drive.hpp"
#include "formats/scratch.hpp"
#include <thread>
namespace rsr
{
namespace igui
{
/* Waitable FLIP_DISCARD swap chain (tearing allowed when supported, for uncapped/VRR presentation with vsync
   off). Frame latency 1 (RSR_GUI_FRAME_LATENCY=1..3 overrides): the loop waits for the queue before sampling
   input, so the CPU never runs ahead of the display queue. Leaves a.swap empty on failure so the caller falls
   back to the legacy blit model. */
void create_flip_swap_chain(App &a, IDXGIFactory *base)
{
    ComPtr<IDXGIFactory2> factory;
    if (FAILED(base->QueryInterface(IID_PPV_ARGS(&factory))))
        return;
    BOOL tearing = FALSE;
    {
        ComPtr<IDXGIFactory5> f5;
        if (FAILED(factory.As(&f5)) ||
            FAILED(f5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof tearing)))
            tearing = FALSE;
    }
    RECT r{};
    GetClientRect(a.window, &r);
    DXGI_SWAP_CHAIN_DESC1 d{};
    d.Width = UINT(std::max<LONG>(1, r.right));
    d.Height = UINT(std::max<LONG>(1, r.bottom));
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.BufferCount = 2;
    d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    d.Scaling = DXGI_SCALING_STRETCH;
    d.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    d.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT | (tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0);
    ComPtr<IDXGISwapChain1> swap;
    ComPtr<IDXGISwapChain2> swap2;
    if (FAILED(factory->CreateSwapChainForHwnd(a.device.Get(), a.window, &d, nullptr, nullptr, &swap)) ||
        FAILED(swap.As(&swap2)))
        return;
    const UINT latency = [] {
        wchar_t v[8]{};
        const auto n = rsr::env_setting_w(L"RSR_GUI_FRAME_LATENCY", v, 8);
        const int x = n && n < 8 ? _wtoi(v) : 0;
        return UINT(x >= 1 && x <= 3 ? x : 1);
    }();
    if (FAILED(swap2->SetMaximumFrameLatency(latency)))
        return;
    a.frameReady = swap2->GetFrameLatencyWaitableObject();
    factory->MakeWindowAssociation(a.window, DXGI_MWA_NO_ALT_ENTER);
    a.swapFlags = d.Flags;
    a.tearing = tearing != FALSE;
    a.swap = swap;
}
void resize(App &a)
{
    if (!a.swap)
        return;
    a.target.Reset();
    if (a.context)
    {
        a.context->OMSetRenderTargets(0, nullptr, nullptr);
        a.context->Flush();
    }
    RECT r{};
    GetClientRect(a.window, &r);
    if (r.right <= 0 || r.bottom <= 0)
        return;
    auto hr = a.swap->ResizeBuffers(0, UINT(r.right), UINT(r.bottom), DXGI_FORMAT_UNKNOWN, a.swapFlags);
    if (FAILED(hr))
        throw Error("Cannot resize GUI swap chain");
    ComPtr<ID3D11Texture2D> b;
    if (FAILED(a.swap->GetBuffer(0, IID_PPV_ARGS(&b))) ||
        FAILED(a.device->CreateRenderTargetView(b.Get(), nullptr, &a.target)))
        throw Error("Cannot create GUI render target");
}
// Explicit diagnostic capture of the actual composed GPU frame, not the desktop.
void capture(App &a, ID3D11Texture2D *offscreen)
{
    if (a.view->model)
    {
        const auto &model = *a.view->model;
        auto camera = scene_view_status(a.scene);
        // Append on the wide path: path::string() throws for names outside the active code page.
        std::ofstream report(fs::path(a.capture_path) += L".json");
        report << "{\"name\":" << json_string(model.name) << ",\"minimum\":[" << model.bounds_min[0] << ","
               << model.bounds_min[1] << "," << model.bounds_min[2] << "],\"maximum\":[" << model.bounds_max[0] << ","
               << model.bounds_max[1] << "," << model.bounds_max[2] << "],\"eye\":[" << camera.eye[0] << ","
               << camera.eye[1] << "," << camera.eye[2] << "],\"forward\":[" << camera.forward[0] << ","
               << camera.forward[1] << "," << camera.forward[2] << "],\"bones\":[";
        bool comma = false;
        for (std::size_t index = 0; index < model.bones.size(); ++index)
        {
            const auto &bone = model.bones[index];
            if (index && lower(bone.name).find("head") == std::string::npos)
                continue;
            if (comma)
                report << ",";
            comma = true;
            report << "{\"name\":" << json_string(bone.name) << ",\"position\":[" << bone.world[3] << ","
                   << bone.world[7] << "," << bone.world[11] << "]}";
        }
        report << "]}";
    }
    ComPtr<ID3D11Texture2D> back, read;
    if (offscreen)
        back = offscreen;
    else if (FAILED(a.swap->GetBuffer(0, IID_PPV_ARGS(&back))))
        throw Error("Cannot capture GUI backbuffer");
    D3D11_TEXTURE2D_DESC d{};
    back->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.MiscFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(a.device->CreateTexture2D(&d, nullptr, &read)))
        throw Error("Cannot allocate GUI capture");
    a.context->CopyResource(read.Get(), back.Get());
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(a.context->Map(read.Get(), 0, D3D11_MAP_READ, 0, &m)))
        throw Error("Cannot read GUI capture");
    // PNG stores RGBA and BMP stores BGRA: the channel order is chosen once from the source format and the target,
    // so each pixel is converted in a single pass.
    const bool png = offscreen || lower(path_text(a.capture_path.extension())) == ".png";
    const bool source_bgra = d.Format == DXGI_FORMAT_B8G8R8A8_UNORM || d.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
                             d.Format == DXGI_FORMAT_B8G8R8X8_UNORM || d.Format == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB;
    const bool swap_red_blue = png == source_bgra;
    Bytes pixels(std::size_t(d.Width) * d.Height * 4);
    for (unsigned y = 0; y < d.Height; ++y)
    {
        const auto *source = static_cast<const unsigned char *>(m.pData) + std::size_t(y) * m.RowPitch;
        auto *dest = pixels.data() + std::size_t(y) * d.Width * 4;
        for (unsigned x = 0; x < d.Width; ++x, source += 4, dest += 4)
        {
            dest[0] = source[swap_red_blue ? 2 : 0];
            dest[1] = source[1];
            dest[2] = source[swap_red_blue ? 0 : 2];
            dest[3] = 255;
        }
    }
    a.context->Unmap(read.Get(), 0);
    if (png)
    {
        save_preview_png({d.Width, d.Height, std::move(pixels)}, a.capture_path);
        return;
    }
    BITMAPFILEHEADER file{};
    file.bfType = 0x4d42;
    file.bfOffBits = sizeof(file) + sizeof(BITMAPINFOHEADER);
    file.bfSize = DWORD(file.bfOffBits + pixels.size());
    BITMAPINFOHEADER info{};
    info.biSize = sizeof(info);
    info.biWidth = LONG(d.Width);
    info.biHeight = -LONG(d.Height);
    info.biPlanes = 1;
    info.biBitCount = 32;
    info.biSizeImage = DWORD(pixels.size());
    std::ofstream output(a.capture_path, std::ios::binary);
    if (!output.write(reinterpret_cast<const char *>(&file), sizeof(file)) ||
        !output.write(reinterpret_cast<const char *>(&info), sizeof(info)) ||
        !output.write(reinterpret_cast<const char *>(pixels.data()), std::streamsize(pixels.size())))
        throw Error("Cannot save GUI capture");
}
/* S0/S3: OLE drop target for the main window, so hover is known while files are dragged in
   (ui::drop_overlay and drop zones). Drop forwards the same paths WM_DROPFILES handled. */
// Every file named by a shell drop handle, in drop order (shared by OLE drops and WM_DROPFILES).
std::vector<fs::path> dropped_files(HDROP drop)
{
    std::vector<fs::path> paths;
    if (!drop)
        return paths;
    const UINT count = DragQueryFileW(drop, 0xffffffff, nullptr, 0);
    paths.reserve(count);
    for (UINT i = 0; i < count; ++i)
    {
        std::wstring path(DragQueryFileW(drop, i, nullptr, 0) + 1, 0);
        path.resize(DragQueryFileW(drop, i, path.data(), UINT(path.size())));
        paths.emplace_back(std::move(path));
    }
    return paths;
}
void drop_paths(App &a, std::vector<fs::path> paths)
{
    std::vector<std::string> dropped;
    for (const auto &path : paths)
        dropped.push_back(path_text(path, false));
    if (!universal_drop_files(dropped))
        load(a, std::move(paths));
}
WindowDropTarget window_drop_target;
// The window that takes the keyboard also gets the release of the keys that are down. A dialog opened by a key keeps the
// interface from drawing until it closes, so ImGui sees the focus leave and return within 1 frame, drops both, and would
// hold the key down and ignore its next press.
void release_keys()
{
    auto &io = ImGui::GetIO();
    for (int key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_GamepadStart; ++key)
        io.AddKeyEvent(ImGuiKey(key), false);
    for (const auto mod : {ImGuiMod_Ctrl, ImGuiMod_Shift, ImGuiMod_Alt, ImGuiMod_Super})
        io.AddKeyEvent(ImGuiKey(mod), false);
}
LRESULT CALLBACK procedure(HWND hwnd, UINT msg, WPARAM w, LPARAM l)
{
    auto *a = reinterpret_cast<App *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE)
    {
        a = static_cast<App *>(reinterpret_cast<CREATESTRUCTW *>(l)->lpCreateParams);
        a->window = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(a));
    }
    // An embedded (WS_CHILD) editor window never gets keyboard focus from activation, so take it on any click;
    // otherwise WASD and other keys keep going to RUT and fly mode cannot move.
    if ((msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN || msg == WM_XBUTTONDOWN) &&
        (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CHILD) && GetFocus() != hwnd)
        SetFocus(hwnd);
    // RSR_GUI_DRIVEN: a test posts input while the real pointer and keyboard stay free, so the window neither forgets
    // the posted pointer nor reads the modifier keys from the keyboard.
    static const bool driven = [] {
        wchar_t value[4]{};
        return rsr::env_setting_w(L"RSR_GUI_DRIVEN", value, 4) != 0;
    }();
    if (driven && msg == WM_MOUSELEAVE)
        return 0;
    if (msg == WM_KILLFOCUS && ImGui::GetCurrentContext())
        release_keys();
    if (ImGui::GetCurrentContext() && ImGui_ImplWin32_WndProcHandler(hwnd, msg, w, l))
        return 1;
    if (driven && ImGui::GetCurrentContext())
    {
        const bool down = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
        if ((down || msg == WM_KEYUP || msg == WM_SYSKEYUP) && (w == VK_MENU || w == VK_SHIFT || w == VK_CONTROL))
            ImGui::GetIO().AddKeyEvent(w == VK_MENU ? ImGuiMod_Alt : w == VK_SHIFT ? ImGuiMod_Shift : ImGuiMod_Ctrl,
                                       down);
    }
    if (a)
    {
        try
        {
            switch (msg)
            {
            case WM_GETMINMAXINFO: {
                // Minimum size in 96-DPI units, scaled to the window's monitor like the UI itself.
                auto *bounds = reinterpret_cast<MINMAXINFO *>(l);
                const UINT window_dpi = GetDpiForWindow(hwnd);
                const int dpi = window_dpi ? int(window_dpi) : USER_DEFAULT_SCREEN_DPI;
                bounds->ptMinTrackSize = {MulDiv(640, dpi, USER_DEFAULT_SCREEN_DPI),
                                          MulDiv(400, dpi, USER_DEFAULT_SCREEN_DPI)};
                return 0;
            }
            case WM_DPICHANGED: {
                if (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CHILD)
                    return 0;
                const auto *r = reinterpret_cast<RECT *>(l);
                SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
                return 0;
            }
            case WM_SIZE:
                if (w != SIZE_MINIMIZED)
                    resize(*a);
                return 0;
            case WM_DROPFILES: {
                auto drop = reinterpret_cast<HDROP>(w);
                auto paths = dropped_files(drop);
                DragFinish(drop);
                drop_paths(*a, std::move(paths));
                return 0;
            }
            case WM_TIMER:
                if (universal_editor_timer(w))
                    return 0;
                break;
            case WM_CLOSE: {
                // A running job never blocks closing: it is cancelled and the loop exits. An embedded editor tells
                // its host (surface props) while it asks about unsaved work and when the user keeps working, so the
                // host waits only for that answer.
                const HWND host = (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CHILD) ? GetParent(hwnd) : nullptr;
                if (host)
                    SetPropW(host, L"ReSource.EditorClosePrompt", HANDLE(1));
                const bool closing = universal_request_editor_close(hwnd);
                if (host)
                {
                    RemovePropW(host, L"ReSource.EditorClosePrompt");
                    if (!closing)
                        SetPropW(host, L"ReSource.EditorCloseDeclined", HANDLE(1));
                }
                if (!closing)
                    return 0;
                a->work_stop.request_stop();
                a->locator_stop.request_stop();
                a->quit = true;
                return 0;
            }
            case WM_DESTROY:
                PostQuitMessage(0);
                return 0;
            case WM_SYSCOMMAND:
                if ((w & 0xfff0) == SC_KEYMENU)
                    return 0;
                break;
            }
        }
        catch (const std::exception &e)
        {
            a->error = e.what();
        }
    }
    return DefWindowProcW(hwnd, msg, w, l);
}
} // igui
#include "foundation/map_editor_embedded_host.inl"
namespace igui
{
void load_gui_preferences(App &a, std::string_view explicit_settings)
{
    std::array<wchar_t, 32768> module{};
    GetModuleFileNameW(nullptr, module.data(), DWORD(module.size()));
    a.settings_path = explicit_settings.empty() ? fs::path(module.data()).parent_path() / "resource-universal.ini"
                                                : path_utf8(explicit_settings);
    a.blender.configure(a.settings_path.parent_path());
    a.locator = shared_asset_locator(a.settings_path.parent_path() / "resource-assets.cache"); /* the 33 MB index is read on first use, not at startup */
    try
    {
        a.preferences = load_preferences(a.settings_path);
    }
    catch (const std::exception &e)
    {
        a.preferences_failed = true;
        a.message(e.what());
    }
    publish_free_roam_look_button(a.preferences.free_roam_button);
    publish_scene_background(a.preferences.scene_background);
    if (!a.preferences.audio_codec.empty())
        set_audio_codec_path(path_utf8(a.preferences.audio_codec));
    if (!a.preferences.wrap_codec.empty())
        try
        {
            set_wrap_oodle_library(path_utf8(a.preferences.wrap_codec));
        }
        catch (const std::exception &e)
        {
            a.message(e.what());
        }
}
void initialize_gui(App &a, bool embedded)
{
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    PreviewFrameRate::Register();
    auto &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
    a.ini_path = path_text(a.settings_path.parent_path() /
                               (embedded ? "resource-map-editor-layout.ini" : "resource-universal-layout.ini"),
                           false);
    io.IniFilename = a.ini_path.c_str();
    rsr::keys::set_user_file(a.settings_path.parent_path() / "resource-keybindings.json");
    std::array<wchar_t, MAX_PATH> windows{};
    GetWindowsDirectoryW(windows.data(), DWORD(windows.size()));
    auto fonts = fs::path(windows.data()) / "Fonts";
    a.font = io.Fonts->AddFontFromFileTTF(path_text(fonts / "segoeui.ttf", false).c_str(), 19);
    std::error_code font_error;
    if (a.font && fs::exists(fonts / "seguiemj.ttf", font_error))
    {
        ImFontConfig emoji{};
        emoji.MergeMode = true;
        emoji.PixelSnapH = true;
        emoji.GlyphMinAdvanceX = 24.f;
        emoji.GlyphMaxAdvanceX = 24.f;
        emoji.GlyphOffset = ImVec2(-3.f, 0);
        static const ImWchar emojiRanges[] = {0x1F4C1, 0x1F4C1, 0x1F4C4, 0x1F4C4, 0};
        io.Fonts->AddFontFromFileTTF(path_text(fonts / "seguiemj.ttf", false).c_str(), 19, &emoji, emojiRanges);
    }
    a.mono = io.Fonts->AddFontFromFileTTF(path_text(fonts / "consola.ttf", false).c_str(), 17);
    a.title = io.Fonts->AddFontFromFileTTF(path_text(fonts / "seguisb.ttf", false).c_str(), 21);
    if (!a.font)
        a.font = io.Fonts->AddFontDefault();
    if (!a.mono)
        a.mono = a.font;
    if (!a.title)
        a.title = a.font;
    // The dedicated editor uses the same readable font as the offscreen reference
    // renderer; other Universal workspaces keep their existing 19px default.
    a.mapfont = ui::load_map_editor_font();
    map_editor_set_font(a.mapfont);
    io.FontDefault = a.font;
    theme(a);
    appearance_register();
    if (!ImGui_ImplWin32_Init(a.window) || !ImGui_ImplDX11_Init(a.device.Get(), a.context.Get()))
        throw Error("Cannot initialize Dear ImGui backends");
    ui::thumbnails_attach(a.device.Get(), a.context.Get());
    ui::set_palette_opener([] { ui::palette::open(); });
    ensure_research_scene(a);
    a.texture = std::make_unique<TextureCanvas>(a.device.Get(), a.context.Get());
    {
        a.texture->background(RGB((a.preferences.texture_background >> 16) & 255,
                                  (a.preferences.texture_background >> 8) & 255,
                                  a.preferences.texture_background & 255));
    }
}
void render_gui_frame(App &a)
{
    appearance_begin_frame();
    if (!a.capture_path.empty())
        ui::tutorial::capture_input();
    ui_drive::frame_begin();
    ImGui::NewFrame();
    free_roam_new_frame();
    ImGuiErrorRecoveryState guiState;
    ImGui::ErrorRecoveryStoreState(&guiState);
    const auto trace_frame = std::chrono::steady_clock::now();
    try
    {
        frame(a);
    }
    catch (const std::exception &e)
    {
        a.error = e.what();
        ui::recover_after_exception(guiState);
    }
    if (const auto ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - trace_frame)
                .count();
        ms > 150)
        rsr::load_trace("ui: slow frame " + std::to_string(ms) + " ms");
    ImGui::Render();
    const float clear[] = {.07f, .075f, .10f, 1};
    auto *target = a.target.Get();
    a.context->OMSetRenderTargets(1, &target, nullptr);
    a.context->ClearRenderTargetView(target, clear);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    ui_drive::frame_end();
}
void shutdown_gui()
{
    ui::texture_inspector_release_all();
    ui::thumbnails_shutdown();
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
}
} // igui
#include "foundation/ui_capture.inl"

int run_gui(std::string_view explicit_settings, const std::vector<fs::path> &startup)
{
    using namespace igui;
    ui_drive::begin();
    // Work folders of runs that crashed or were killed.
    const std::jthread scratch_cleanup([] { sweep_scratch(); });
    const auto com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ImGui_ImplWin32_EnableDpiAwareness();
    const auto editorHost = MapEditorHost::from_environment();
    App a;
    {
        std::array<wchar_t, 32768> captureName{};
        const auto length = rsr::env_setting_w(L"RSR_GUI_CAPTURE_PATH", captureName.data(), DWORD(captureName.size()));
        if (length && length < captureName.size())
            a.capture_path = captureName.data();
        if (!a.capture_path.empty())
        {
            wchar_t guid[32]{};
            if (rsr::env_setting_w(L"RSR_GUI_CAPTURE_ASSET", guid, 32))
                a.capture_asset = std::wcstoull(guid, nullptr, 16); // non-throwing: a bad value selects nothing
            wchar_t name[32768]{};
            if (rsr::env_setting_w(L"RSR_GUI_CAPTURE_ASSET_NAME", name, 32768))
                a.capture_name = path_text(fs::path(name));
        }
    }
    load_gui_preferences(a, explicit_settings);
    WNDCLASSEXW wc{sizeof(wc)};
    wc.style = CS_CLASSDC;
    wc.lpfnWndProc = procedure;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"ReSourceReSearchImGui";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON,
                                             GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0));
    wc.hIconSm = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON,
                                               GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
    RegisterClassExW(&wc);
    POINT cursor{};
    GetCursorPos(&cursor);
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST), &monitor);
    const int availableWidth = monitor.rcWork.right - monitor.rcWork.left,
              availableHeight = monitor.rcWork.bottom - monitor.rcWork.top;
    const int initialWidth = std::min(availableWidth, int(std::max(640u, a.preferences.window_width))),
              initialHeight = std::min(availableHeight, int(std::max(400u, a.preferences.window_height)));
    const LONG initialLeft = monitor.rcWork.left + (availableWidth - initialWidth) / 2,
               initialTop = monitor.rcWork.top + (availableHeight - initialHeight) / 2;
    const RECT initialBounds{initialLeft, initialTop, initialLeft + initialWidth, initialTop + initialHeight};
    a.window = editorHost.parent ? editorHost.create(wc, &a, initialBounds)
                                 : CreateWindowExW(0, wc.lpszClassName, L"ReSource Universal Tool",
                                                   WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, initialLeft, initialTop,
                                                   initialWidth, initialHeight, nullptr, nullptr, wc.hInstance, &a);
    if (!a.window)
        throw Error("Cannot create Dear ImGui application window");
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = a.window;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    auto graphics = create_map_hardware_device(D3D11_CREATE_DEVICE_BGRA_SUPPORT);
    a.device = graphics.device;
    a.context = graphics.context;
    ComPtr<IDXGIFactory> graphics_factory;
    if (FAILED(graphics.adapter->GetParent(IID_PPV_ARGS(&graphics_factory))))
        throw Error("Cannot initialize hardware Direct3D11 swap chain");
    create_flip_swap_chain(a, graphics_factory.Get());
    if (!a.swap && FAILED(graphics_factory->CreateSwapChain(a.device.Get(), &sd, &a.swap)))
        throw Error("Cannot initialize hardware Direct3D11 swap chain");
    resize(a);
    initialize_gui(a, editorHost.parent != nullptr);
    if (!a.capture_path.empty())
    {
        wchar_t workspace[64]{};
        if (rsr::env_setting_w(L"RSR_GUI_CAPTURE_WORKSPACE", workspace, 64) &&
            std::wstring_view(workspace) == L"settings")
            universal_settings();
    }
    DragAcceptFiles(a.window, TRUE);
    {
        const auto ole = OleInitialize(nullptr);
        window_drop_target.app = &a;
        window_drop_target.hwnd = a.window;
        if (SUCCEEDED(ole) && FAILED(RegisterDragDrop(a.window, &window_drop_target)))
            window_drop_target.app = nullptr;
    }
    ui_drive::attach(a.window, &window_drop_target, [&a](const fs::path &path) {
        const auto before = std::exchange(a.capture_path, path);
        capture(a);
        a.capture_path = before;
    });
    ShowWindow(a.window, GetEnvironmentVariableW(L"RUT_LOADTIME_HIDDEN", nullptr, 0) ? SW_HIDE
                         : editorHost.parent                                         ? SW_SHOWNOACTIVATE
                                                                                     : SW_SHOW);
    UpdateWindow(a.window);
    if (!startup.empty())
        load(a, startup);
    a.message("Open packages or drag files into the window to begin.");
    while (!a.quit)
    {
        const auto frame_start = PreviewFrameRate::Clock::now();
        MSG m{};
        const auto pump = [&] {
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE))
            {
                if (m.message == WM_QUIT)
                    a.quit = true;
                TranslateMessage(&m);
                DispatchMessageW(&m);
            }
        };
        pump();
        if (a.quit || editorHost.closed())
            break;
        if (editorHost.dormant() || IsIconic(a.window))
        {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 50, QS_ALLINPUT);
            continue;
        }
        /* Occluded window: probe with DXGI_PRESENT_TEST instead of rendering frames nobody sees. */
        if (a.occluded)
        {
            if (a.swap->Present(0, DXGI_PRESENT_TEST) == DXGI_STATUS_OCCLUDED)
            {
                MsgWaitForMultipleObjects(0, nullptr, FALSE, 50, QS_ALLINPUT);
                continue;
            }
            a.occluded = false;
        }
        // Frame admission: consume one latency-waitable signal per queued Present (non-alertable, so no early
        // returns), servicing input while blocked; then pump once more so the frame samples the freshest input. A GPU
        // stall longer than 1 s renders anyway (UI stays alive) and the unconsumed signals stay owed, so the queue
        // depth never silently grows.
        if (a.frameReady && a.frameOwed)
        {
            const auto deadline = GetTickCount64() + 1000;
            while (a.frameOwed && !a.quit)
            {
                const auto now = GetTickCount64();
                const DWORD r = MsgWaitForMultipleObjectsEx(
                    1, &a.frameReady, now < deadline ? DWORD(deadline - now) : 0, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
                if (r == WAIT_OBJECT_0)
                    --a.frameOwed;
                else if (r == WAIT_OBJECT_0 + 1)
                    pump();
                else
                    break;
            }
            pump();
            if (a.quit || editorHost.closed())
                break;
        }
        ::rsr::tex_stream::frame_tick();
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        render_gui_frame(a);
        ++a.frames;
        if (a.busy)
            a.stable_frames = 0;
        else
            ++a.stable_frames;
        // Capture runs only: the environment is not queried on ordinary frames.
        if (!a.capture_path.empty() &&
            a.frames >= (rsr::env_setting_w(L"RSR_GUI_CAPTURE_INTERACTIVE", nullptr, 0) ? 360u : 60u) &&
            ((a.loading_packages && a.load_percent.load() >= 1000 &&
              rsr::env_setting_w(L"RSR_GUI_CAPTURE_LOADING", nullptr, 0)) ||
             (a.stable_frames >= 4 && !a.rui_decompile_requested && universal_capture_ready() &&
              !rsr::scene_views_compiling())))
        {
            capture(a);
            a.quit = true;
        }
        {
            const bool vsync = PreviewFrameRate::Settings().vsync;
            const HRESULT hr = a.swap->Present(vsync ? 1 : 0, !vsync && a.tearing ? DXGI_PRESENT_ALLOW_TEARING : 0);
            if (hr == DXGI_STATUS_OCCLUDED)
                a.occluded = !ui_drive::active(); // a driven window has no viewer and is drawn all the same
            else if (FAILED(hr))
            {
                static bool logged = false;
                if (!logged)
                {
                    logged = true;
                    char line[64];
                    std::snprintf(line, sizeof line, "ui: Present failed 0x%08lX", static_cast<unsigned long>(hr));
                    rsr::load_trace(line);
                }
            }
            else if (a.frameReady)
                ++a.frameOwed;
        }
        PreviewFrameRate::Wait(frame_start, bool(a.view->model));
        // ReBuild hibernation: the host redraws on input, else 4 Hz.
        if (universal_host_hibernating())
            MsgWaitForMultipleObjectsEx(0, nullptr, 250, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }
    a.locator_stop.request_stop();
    a.work_stop.request_stop();
    discard_running_export(a);
    if (a.frameReady)
    {
        CloseHandle(a.frameReady);
        a.frameReady = nullptr;
    }
    a.player.stop();
    WINDOWPLACEMENT placement{sizeof(placement)};
    if (!editorHost.parent)
    {
        GetWindowPlacement(a.window, &placement);
        const auto rect = placement.rcNormalPosition;
        a.preferences.window_width = unsigned(std::max(640L, rect.right - rect.left));
        a.preferences.window_height = unsigned(std::max(400L, rect.bottom - rect.top));
    }
    try
    {
        if (!a.preferences_failed)
            save_preferences_preserving_roam(a.settings_path, a.preferences);
    }
    catch (...)
    {
    }
    // Exit never waits on work or memory teardown: needed state is saved above and by universal_persist_for_exit
    // (module state, in-flight document saves; child editors and job processes end). Joining cancelled workers and
    // destroying multi-GB package caches would only delay the exit, so the process ends here and Windows reclaims
    // everything.
    try
    {
        universal_persist_for_exit();
    }
    catch (...)
    {
    }
    job_log::close();
    std::fflush(nullptr);
    ShowWindow(a.window, SW_HIDE);
    TerminateProcess(GetCurrentProcess(), 0);
    universal_shutdown();
    map_editor_set_font(nullptr);
    a.texture.reset();
    DestroyWindow(a.scene);
    if (window_drop_target.app)
    {
        RevokeDragDrop(a.window);
        window_drop_target.app = nullptr;
    }
    shutdown_gui();
    DestroyWindow(a.window);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    if (SUCCEEDED(com))
        CoUninitialize();
    return 0;
}
int run_gui(std::string_view settings)
{
    return run_gui(settings, {});
}
int run_gui()
{
    return run_gui({}, {});
}
} // rsr
