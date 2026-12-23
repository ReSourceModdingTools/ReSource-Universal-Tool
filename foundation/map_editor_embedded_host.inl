// Native child-window hosting for the RUT map-editor process.
// Read the launch contract before creating any editor window; never reparent
// an already-visible standalone window or silently fall back on an invalid host.
struct MapEditorHost
{
    HWND parent = nullptr;
    static MapEditorHost from_environment()
    {
        std::array<wchar_t, 64> text{};
        const auto size = GetEnvironmentVariableW(L"RSR_EDITOR_PARENT", text.data(), DWORD(text.size()));
        if (!size)
            return {};
        if (size >= text.size())
            throw Error("Invalid RUT editor host handle");
        std::size_t consumed = 0;
        const auto number = std::stoull(std::wstring(text.data()), &consumed, 10);
        if (consumed != size || !number)
            throw Error("Invalid RUT editor host handle");
        auto window = reinterpret_cast<HWND>(static_cast<UINT_PTR>(number));
        if (!IsWindow(window))
            throw Error("The RUT editor host window is no longer available");
        return {window};
    }
    HWND create(const WNDCLASSEXW &cls, void *app, const RECT &standalone) const
    {
        RECT bounds = standalone;
        if (parent)
        {
            if (!GetClientRect(parent, &bounds))
                throw Error("Cannot read the RUT editor host bounds");
        }
        const DWORD style = parent ? WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN : WS_OVERLAPPEDWINDOW;
        return CreateWindowExW(0, cls.lpszClassName, L"ReSource Map Editor", style, bounds.left, bounds.top,
                               std::max(1L, bounds.right - bounds.left), std::max(1L, bounds.bottom - bounds.top),
                               parent, nullptr, cls.hInstance, app);
    }
    bool closed() const { return parent && !IsWindow(parent); }
    bool dormant() const
    {
        return parent && (GetPropW(parent, L"ReSource.EditorDormant") || !IsWindowVisible(parent) ||
                          IsIconic(GetAncestor(parent, GA_ROOT)));
    }
};
