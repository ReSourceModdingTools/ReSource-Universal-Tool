// Child surfaces for the editors that use a separate GUI runtime.
struct EmbeddedEditor
{
    const char *name;
    fs::path executablePath;
    std::wstring arguments;
    HWND surface = nullptr;
    HANDLE process = nullptr;
    DWORD processId = 0;
    struct LaunchResult
    {
        HANDLE process;
        DWORD id;
        std::string error;
    };
    std::future<LaunchResult> starting;
    bool attempted = false;
    bool closePosted = false;
    bool usesTk = false;
    std::string error;
    RECT bounds{};
    // Host-rect debounce: the child is resized only once a new rect has held for two
    // frames, so layout settling after a page switch never reaches the editor.
    RECT pendingBounds{};
    int pendingFrames = 0;
    SIZE childRequested{};
    int childRequestAge = 0;
    std::vector<RECT> cutoutRects; // popup areas cut out of the surface region
    SIZE cutoutSize{};

    EmbeddedEditor(const char *label, fs::path executable, std::wstring arguments = {}, bool tk = false)
        : name(label), executablePath(std::move(executable)), arguments(std::move(arguments)), usesTk(tk)
    {
    }

    HWND window() const
    {
        for (auto child = surface ? GetWindow(surface, GW_CHILD) : nullptr; child;
             child = GetWindow(child, GW_HWNDNEXT))
        {
            DWORD pid = 0;
            GetWindowThreadProcessId(child, &pid);
            if (pid == processId)
                return child;
        }
        return nullptr;
    }

    bool running()
    {
        if (starting.valid())
        {
            if (starting.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                return true;
            try
            {
                auto result = starting.get();
                process = result.process;
                processId = result.id;
                error = std::move(result.error);
            }
            catch (const std::exception &e)
            {
                error = e.what();
            }
        }
        if (process && WaitForSingleObject(process, 0) == WAIT_OBJECT_0)
        {
            DWORD code = 0;
            GetExitCodeProcess(process, &code);
            if (code)
                error = std::string(name) + " exited with code " + std::to_string(code) + ".";
            CloseHandle(process);
            process = nullptr;
            processId = 0;
            closePosted = false;
            hide();
        }
        return process != nullptr;
    }

    void hide() const
    {
        if (surface && (GetWindowLongPtrW(surface, GWL_STYLE) & WS_VISIBLE))
        {
            SetPropW(surface, L"ReSource.EditorDormant", reinterpret_cast<HANDLE>(1));
            ShowWindow(surface, SW_HIDE);
        }
    }

    void launch()
    {
        if (starting.valid() || process)
            return;
        attempted = true;
        error.clear();
        RemovePropW(surface, L"ReSource.EditorClosing");
        // The worker owns its launch data. Only the UI polls and publishes
        // the process, including when a close arrives during startup.
        try
        {
            starting =
                std::async(std::launch::async, [label = name, path = executablePath, args = arguments, host = surface] {
                    EmbeddedEditor child(label, path, args);
                    child.surface = host;
                    child.spawn();
                    return LaunchResult{child.process, child.processId, std::move(child.error)};
                });
        }
        catch (const std::exception &e)
        {
            error = e.what();
        }
    }

    void spawn()
    {
        const auto base = root();
        const auto path = base / executablePath;
        if (!fs::is_regular_file(path))
        {
            error = std::string("The bundled ") + name + " is missing.";
            return;
        }

        // Supply the parent only to this child, without changing the environment of other tools.
        constexpr std::wstring_view key = L"RSR_EDITOR_PARENT=";
        const auto inherited = GetEnvironmentStringsW();
        if (!inherited)
        {
            error = "Windows could not read the environment for the editor.";
            return;
        }
        std::vector<std::wstring> values;
        for (auto item = inherited; *item; item += wcslen(item) + 1)
            if (_wcsnicmp(item, key.data(), key.size()) != 0)
                values.emplace_back(item);
        FreeEnvironmentStringsW(inherited);
        values.push_back(std::wstring(key) + std::to_wstring(reinterpret_cast<UINT_PTR>(surface)));
        std::sort(values.begin(), values.end(),
                  [](const auto &a, const auto &b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
        std::vector<wchar_t> environment;
        for (const auto &value : values)
        {
            environment.insert(environment.end(), value.begin(), value.end());
            environment.push_back(0);
        }
        environment.push_back(0);

        auto command = quote(path.wstring()) + L" " + arguments;
        STARTUPINFOW startup{sizeof(startup)};
        PROCESS_INFORMATION child{};
        if (!CreateProcessW(path.c_str(), command.data(), nullptr, nullptr, FALSE,
                            CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT, environment.data(), base.c_str(), &startup,
                            &child))
        {
            error = std::string("Windows could not start ") + name + ".";
            return;
        }
        CloseHandle(child.hThread);
        process = child.hProcess;
        processId = child.dwProcessId;
    }

    void draw(bool launchAllowed);

    void close()
    {
        if (closePosted)
            return;
        if (usesTk && surface)
        {
            SetPropW(surface, L"ReSource.EditorClosing", reinterpret_cast<HANDLE>(1));
            closePosted = true;
        }
        else if (const auto child = window())
        {
            PostMessageW(child, WM_CLOSE, 0, 0);
            closePosted = true;
        }
    }
};

EmbeddedEditor &map_editor()
{
    static EmbeddedEditor editor{"Map Editor", "build/resource_universal.exe", L"map-editor"};
    return editor;
}

HWND editorCloseOwner = nullptr;
std::chrono::steady_clock::time_point editorCloseDeadline;
constexpr UINT_PTR editorCloseTimer = 0x52534545;
float editorRibbonBottom = 0;

// The Win32 container messages used by the bundled Tk 9.0.4 runtime.
LRESULT CALLBACK tk_editor_container(HWND surface, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
    case WM_USER: // TK_CLAIMFOCUS
        if (const auto child = GetWindow(surface, GW_CHILD))
            SetFocus(child);
        return 1;
    case WM_USER + 1: { // TK_GEOMETRYREQ
        if (const auto child = GetWindow(surface, GW_CHILD))
        {
            RECT size{};
            GetClientRect(surface, &size);
            SetWindowPos(child, nullptr, 0, 0, size.right, size.bottom,
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
        }
        return 1;
    }
    case WM_USER + 2: // TK_ATTACHWINDOW
        return static_cast<LONG>(reinterpret_cast<INT_PTR>(surface));
    case WM_USER + 3: // TK_DETACHWINDOW
        return 1;
    case WM_USER + 9: // TK_GETFRAMEWID
        return static_cast<LONG>(reinterpret_cast<INT_PTR>(GetAncestor(surface, GA_ROOT)));
    case WM_USER + 12:   // TK_STATE
        return 2;        // NormalState + 1.
    case WM_USER + 13:   // TK_INFO
        if (wParam == 1) // TK_CONTAINER_VERIFY
            return static_cast<LONG>(reinterpret_cast<INT_PTR>(surface));
        if (wParam == 2) // TK_CONTAINER_ISAVAILABLE
            return GetWindow(surface, GW_CHILD) == nullptr;
        return 0;
    default:
        return DefWindowProcW(surface, message, wParam, lParam);
    }
}

const wchar_t *editor_container_class(bool tk)
{
    if (!tk)
        return L"STATIC";
    static const wchar_t *name = []() -> const wchar_t * {
        WNDCLASSW cls{};
        cls.lpfnWndProc = tk_editor_container;
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.lpszClassName = L"ReSourceTkEditorContainer";
        return RegisterClassW(&cls) ? cls.lpszClassName : nullptr;
    }();
    return name;
}

void EmbeddedEditor::draw(bool launchAllowed)
{
    running();
    if (editorCloseOwner)
        return;

    const auto viewport = ImGui::GetMainViewport();
    const auto owner =
        static_cast<HWND>(viewport->PlatformHandleRaw ? viewport->PlatformHandleRaw : viewport->PlatformHandle);
    const auto cursor = ImGui::GetCursorScreenPos();
    const auto available = ImGui::GetContentRegionAvail();
    RECT client{};
    if (!owner || IsIconic(owner) || !GetClientRect(owner, &client) || viewport->Size.x < 1 || viewport->Size.y < 1)
    {
        hide();
        return;
    }
    // ImGui uses the viewport's origin, which is not necessarily the Win32
    // screen origin. Convert to the owner's client coordinates first.
    const float scaleX = float(client.right) / viewport->Size.x;
    const float scaleY = float(client.bottom) / viewport->Size.y;
    const float top = std::max(cursor.y, editorRibbonBottom);
    RECT desired{
        std::max(0L, LONG(std::ceil((cursor.x - viewport->Pos.x) * scaleX))),
        std::max(0L, LONG(std::ceil((top - viewport->Pos.y) * scaleY))),
        std::min(client.right, LONG(std::floor((cursor.x + available.x - viewport->Pos.x) * scaleX))),
        std::min(client.bottom, LONG(std::floor((cursor.y + available.y - viewport->Pos.y) * scaleY))),
    };
    const LONG width = desired.right - desired.left, height = desired.bottom - desired.top;
    if (width < 1 || height < 1)
    {
        hide();
        return;
    }
    if (!surface)
    {
        const auto containerClass = editor_container_class(usesTk);
        surface = containerClass
                      ? CreateWindowExW(0, containerClass, nullptr, WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
                                        desired.left, desired.top, width, height, owner, nullptr,
                                        GetModuleHandleW(nullptr), nullptr)
                      : nullptr;
        if (!surface)
        {
            ImGui::TextUnformatted("Windows could not create the editor workspace.");
            return;
        }
        SetPropW(surface, L"ReSource.EditorDormant", reinterpret_cast<HANDLE>(1));
        bounds = desired;
    }
    if (!EqualRect(&desired, &bounds))
    {
        if (EqualRect(&desired, &pendingBounds))
        {
            ++pendingFrames;
        }
        else
        {
            pendingBounds = desired;
            pendingFrames = 1;
        }
        if (pendingFrames >= 2)
        {
            SetWindowPos(surface, nullptr, desired.left, desired.top, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
            bounds = desired;
            pendingFrames = 0;
        }
    }
    else
    {
        pendingFrames = 0;
    }
    const bool settled = EqualRect(&desired, &bounds) != FALSE;
    const LONG boundsWidth = bounds.right - bounds.left, boundsHeight = bounds.bottom - bounds.top;
    // The child HWND sits above RUT's swapchain, so ImGui popups, menus, combos and
    // floating windows (palette) in front of this page would be covered. Cut those
    // areas out of the surface with a window region; the editor keeps running and
    // is not marked dormant.
    {
        std::vector<RECT> cutouts;
        ImGuiContext &g = *ImGui::GetCurrentContext();
        ImGuiWindow *page = ImGui::GetCurrentWindow() ? ImGui::GetCurrentWindow()->RootWindow : nullptr;
        const int pageOrder = page ? ImGui::FindWindowDisplayIndex(page) : -1;
        for (ImGuiWindow *w : g.Windows)
        {
            if (!w || w == page || w->Hidden || !(w->Active || w->WasActive) || w->Viewport != viewport ||
                (w->Flags & ImGuiWindowFlags_Tooltip) || (w->RootWindow && w->RootWindow == page))
                continue;
            const bool popup = (w->Flags & (ImGuiWindowFlags_Popup | ImGuiWindowFlags_ChildMenu)) != 0;
            if (!popup && ((w->Flags & ImGuiWindowFlags_ChildWindow) || ImGui::FindWindowDisplayIndex(w) <= pageOrder))
                continue;
            RECT r{LONG(std::floor((w->Pos.x - viewport->Pos.x) * scaleX)) - bounds.left,
                   LONG(std::floor((w->Pos.y - viewport->Pos.y) * scaleY)) - bounds.top,
                   LONG(std::ceil((w->Pos.x + w->Size.x - viewport->Pos.x) * scaleX)) - bounds.left,
                   LONG(std::ceil((w->Pos.y + w->Size.y - viewport->Pos.y) * scaleY)) - bounds.top};
            RECT surfaceRect{0, 0, boundsWidth, boundsHeight}, overlap{};
            if (IntersectRect(&overlap, &r, &surfaceRect) && overlap.right - overlap.left > 1 &&
                overlap.bottom - overlap.top > 1)
                cutouts.push_back(overlap);
        }
        const bool same = cutouts.size() == cutoutRects.size() &&
                          std::equal(cutouts.begin(), cutouts.end(), cutoutRects.begin(),
                                     [](const RECT &a, const RECT &b) { return EqualRect(&a, &b) != FALSE; });
        if (!same || cutoutSize.cx != boundsWidth || cutoutSize.cy != boundsHeight)
        {
            HRGN region = nullptr;
            if (!cutouts.empty())
            {
                region = CreateRectRgn(0, 0, boundsWidth, boundsHeight);
                for (const auto &cut : cutouts)
                {
                    if (const HRGN hole = CreateRectRgn(cut.left, cut.top, cut.right, cut.bottom))
                    {
                        CombineRgn(region, region, hole, RGN_DIFF);
                        DeleteObject(hole);
                    }
                }
            }
            if (SetWindowRgn(surface, region, TRUE) || !region)
            {
                cutoutRects = std::move(cutouts);
                cutoutSize = SIZE{boundsWidth, boundsHeight};
            }
            else if (region)
            {
                DeleteObject(region);
            }
        }
    }
    if (!launchAllowed)
        return; // Hidden capture exercises layout without a child process.
    if (!attempted)
        launch();
    if (starting.valid())
    {
        ImGui::Text("Loading %s...", name);
        return;
    }
    if (const auto editor = window(); editor && (GetWindowLongPtrW(editor, GWL_STYLE) & WS_VISIBLE))
    {
        RECT content{};
        GetClientRect(editor, &content);
        // Asynchronous so a busy editor cannot stall RUT; posted once per size, not every frame.
        if (content.right != boundsWidth || content.bottom != boundsHeight)
        {
            if (childRequested.cx != boundsWidth || childRequested.cy != boundsHeight || ++childRequestAge > 30)
            {
                SetWindowPos(editor, nullptr, 0, 0, boundsWidth, boundsHeight,
                             SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
                childRequested = SIZE{boundsWidth, boundsHeight};
                childRequestAge = 0;
            }
        }
        // Show only at a settled size, so the editor sees no resize on hide/show.
        if (settled && !(GetWindowLongPtrW(surface, GWL_STYLE) & WS_VISIBLE))
        {
            RemovePropW(surface, L"ReSource.EditorDormant");
            ShowWindow(surface, SW_SHOWNA);
        }
    }
    else if (process)
    {
        ImGui::Text("Loading %s...", name);
    }
    else
    {
        if (!error.empty())
            ImGui::TextWrapped("%s", error.c_str());
        if (rsr::primary_button("Restart editor"))
            launch();
    }
}

// The embedded editor never draws the app shell. A page it navigates to is left on the host surface
// ("ReSource.EditorNavigate") and the host opens it. Pages are biased by 2 so the preview (-1) is not zero.
bool forward_embedded_navigation(int page)
{
    const auto viewport = ImGui::GetMainViewport();
    const auto window = static_cast<HWND>(viewport->PlatformHandleRaw ? viewport->PlatformHandleRaw
                                                                      : viewport->PlatformHandle);
    if (!window || !(GetWindowLongPtrW(window, GWL_STYLE) & WS_CHILD))
        return false;
    const auto host = GetParent(window);
    return host && SetPropW(host, L"ReSource.EditorNavigate", reinterpret_cast<HANDLE>(INT_PTR(page) + 2));
}

std::optional<int> take_embedded_editor_navigation()
{
    const auto surface = map_editor().surface;
    const auto value = surface ? RemovePropW(surface, L"ReSource.EditorNavigate") : nullptr;
    if (!value)
        return std::nullopt;
    return int(reinterpret_cast<INT_PTR>(value) - 2);
}

void update_embedded_editor_visibility(int page)
{
    if (page != MapEditorPage)
        map_editor().hide();
}

// Close handshake with the child editor (props on the host surface, written by the child's WM_CLOSE handler):
// "ReSource.EditorClosePrompt" while it asks the user about unsaved work, "ReSource.EditorCloseDeclined" when the
// user chose to keep working. The host waits only while that question is open; an editor that cannot answer
// (no window yet or any more, or Windows reports it hung) is ended, so a requested close always completes.
void poll_embedded_editor_close()
{
    if (!editorCloseOwner)
        return;
    auto &editor = map_editor();
    if (!editor.running())
    {
        const auto owner = std::exchange(editorCloseOwner, nullptr);
        KillTimer(owner, editorCloseTimer);
        PostMessageW(owner, WM_CLOSE, 0, 0);
        return;
    }
    if (editor.surface && RemovePropW(editor.surface, L"ReSource.EditorCloseDeclined"))
    {
        KillTimer(editorCloseOwner, editorCloseTimer);
        editorCloseOwner = nullptr;
        editor.closePosted = false;
        universal_closing_declined();
        return;
    }
    if (!editor.process)
        return; // still launching: the next poll sees the process
    editor.close();
    if (editor.surface && GetPropW(editor.surface, L"ReSource.EditorClosePrompt"))
        return;
    const auto child = editor.window();
    if (!child || IsHungAppWindow(child))
        TerminateProcess(editor.process, 1); // a later poll sees the exit and closes the owner
}

bool request_embedded_editor_close(HWND owner)
{
    if (!map_editor().running())
        return true;
    if (map_editor().surface)
        RemovePropW(map_editor().surface, L"ReSource.EditorCloseDeclined");
    editorCloseOwner = owner;
    SetTimer(owner, editorCloseTimer, 100, nullptr);
    poll_embedded_editor_close();
    return false;
}

// Closing the host ends its child editors: by then their own close was answered or they stopped responding.
void terminate_embedded_editors()
{
    auto &editor = map_editor();
    // A launch still in flight would otherwise publish its process after shutdown and leave it orphaned.
    if (editor.starting.valid())
    {
        editor.starting.wait();
        editor.running();
    }
    if (editor.process)
    {
        TerminateProcess(editor.process, 1);
        CloseHandle(editor.process);
        editor.process = nullptr;
        editor.processId = 0;
    }
}

void shutdown_embedded_editors()
{
    ReAudition::service().shutdown();
    terminate_embedded_editors();
}
