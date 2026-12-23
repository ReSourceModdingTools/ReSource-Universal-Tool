// Shared RePort queue/brand helpers. Merge 2026-12-19 split. Owner: P1 UI shell (read-only for lanes).
// Native adaptation of modules/porting/porting_gui.py. Conversion stays in porting_cli.
// Include inside rsr::universal_internal (universal_porting.cpp); document/result helpers come from universal_internal.hpp.
// ui3 M2 (RePort D): queue with thumbnails, preview with the source to target diagram, dependency
// graph with Locate, properties tabs. The S4 thumbnail and inspector headers come from universal.cpp.
// Common item dialog: returns every selected file with no fixed-size name buffer (the legacy OPENFILENAME
// buffer silently returned nothing once the joined names of a large selection overflowed it).
std::vector<std::string> porting_pick_files()
{
    std::vector<std::string> paths;
    Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
        return paths;
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_ALLOWMULTISELECT | FOS_FILEMUSTEXIST | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR);
    const COMDLG_FILTERSPEC filter{L"Asset files", L"*.*"};
    dialog->SetFileTypes(1, &filter);
    Microsoft::WRL::ComPtr<IShellItemArray> items;
    DWORD count = 0;
    if (dialog->Show(nullptr) != S_OK || FAILED(dialog->GetResults(&items)) || FAILED(items->GetCount(&count)))
        return paths;
    paths.reserve(count);
    for (DWORD i = 0; i < count; ++i)
    {
        Microsoft::WRL::ComPtr<IShellItem> item;
        PWSTR raw = nullptr;
        if (FAILED(items->GetItemAt(i, &item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &raw)))
            continue;
        paths.push_back(path_text(fs::path(raw), false));
        CoTaskMemFree(raw);
    }
    return paths;
}

std::string porting_cell(const V &row, const char *name)
{
    if (!row.IsObject() || !row.HasMember(name) || row[name].IsNull())
        return "";
    return row[name].IsString() ? row[name].GetString() : json(row[name]);
}

// ---------------------------------------------------------------- shared queue pattern
// Used by the RePort queue and the prepared sidebar of the catalog pages (universal_manifest_ui.inl).
bool queue_ieq(std::string_view a, std::string_view b)
{
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower((unsigned char)x) == std::tolower((unsigned char)y);
           });
}
bool queue_icontains(std::string_view text, const char *needle)
{
    const size_t n = std::strlen(needle);
    if (!n)
        return true;
    if (n > text.size())
        return false;
    for (size_t i = 0; i + n <= text.size(); ++i)
        if (queue_ieq(text.substr(i, n), needle))
            return true;
    return false;
}
/* --ui-capture input shared by RePort, ReMDL and Buffers. RUT_CAPTURE_OPEN lists ';'-separated files or folders that
   each module opens through its own drop path; RUT_CAPTURE_SELECT names the item to select. Empty outside capture. */
std::string capture_env_text(const wchar_t *name)
{
    std::vector<wchar_t> buffer(32768);
    const auto n = rsr::env_setting_w(name, buffer.data(), DWORD(buffer.size()));
    return n && n < buffer.size() ? path_text(fs::path(std::wstring(buffer.data(), n)), false) : std::string();
}
std::vector<std::string> capture_open_paths()
{
    std::vector<std::string> paths;
    const auto all = capture_env_text(L"RUT_CAPTURE_OPEN");
    for (size_t at = 0; at <= all.size();)
    {
        const auto cut = std::min(all.find(';', at), all.size());
        auto part = all.substr(at, cut - at);
        part.erase(0, part.find_first_not_of(" \t\""));
        part.erase(part.find_last_not_of(" \t\"") + 1);
        if (!part.empty())
            paths.push_back(part);
        at = cut + 1;
    }
    return paths;
}
/* Set by a module's capture hook; consumed by the first selection that matches (prepared rows, RePort queue). */
std::string &capture_select()
{
    static std::string text;
    return text;
}
std::string capture_select_env()
{
    return capture_env_text(L"RUT_CAPTURE_SELECT");
}
std::string queue_ext(const std::string &path)
{
    return lower(path_text(path_utf8(path).extension()));
}
bool queue_thumbable(std::string_view ext)
{
    const auto &list = ::rsr::ui::thumbnail_file_extensions();
    return std::find(list.begin(), list.end(), ext) != list.end();
}
ui::Icon queue_icon(std::string_view type, std::string_view ext)
{
    auto has = [&](const char *word) {
        return queue_icontains(type, word) || queue_icontains(ext, word);
    };
    if (has("model") || has("mdl") || has(".vvd") || has(".vtx") || has(".phy"))
        return ui::Icon::Cube;
    if (has("texture") || queue_thumbable(ext))
        return ui::Icon::Texture;
    if (has("material") || has("vmt") || has("uber"))
        return ui::Icon::Material;
    if (has("sequence") || has("seq") || has("anim"))
        return ui::Icon::Sequence;
    if (has("rrig") || has("rig ("))
        return ui::Icon::Graph;
    if (has("shader") || has("vcs") || has("fxc"))
        return ui::Icon::ReShader;
    if (has("particle") || has("pcf") || has("efct"))
        return ui::Icon::ReIgnite;
    if (has("rpak") || has("vpk") || has("starpak"))
        return ui::Icon::RePackage;
    if (has("rui"))
        return ui::Icon::ReInterface;
    return ui::Icon::File;
}
// Filter field plus All and Needs attention chips. Labels go to stack buffers (no allocation).
void queue_filter_bar(const char *id, char *filter, int size, int *mode, int all, int attention)
{
    ImGui::PushID(id);
    ui::search_field("##filter", filter, size, "Filter");
    char label[48];
    std::snprintf(label, sizeof label, "All %d##all", all);
    if (ui::chip(label, *mode == 0 ? ui::Tone::Accent : ui::Tone::Neutral))
        *mode = 0;
    RSR_TUT_CONTROL("report.filter.all");
    if (attention)
    {
        ImGui::SameLine(0, ui::met().space_s);
        std::snprintf(label, sizeof label, "%d need attention##attention", attention);
        if (ui::chip(label, *mode == 1 ? ui::Tone::Accent : ui::Tone::Warn, *mode != 1,
                     "Show only assets that need attention"))
            *mode = *mode == 1 ? 0 : 1;
        RSR_TUT_CONTROL("report.filter.attention");
    }
    ImGui::PopID();
}
// Brand-page section marker: small orange square before a short caps title (kit fonts only).
void brand_marker()
{
    const auto &m = ui::met();
    const float sq = 7 * m.scale, h = ImGui::GetTextLineHeight();
    ImVec2 p = ImGui::GetCursorScreenPos();
    p.y += ImGui::GetCurrentWindow()->DC.CurrLineTextBaseOffset;
    ImGui::GetWindowDrawList()->AddRectFilled({p.x, p.y + (h - sq) * .5f}, {p.x + sq, p.y + (h + sq) * .5f},
                                              ui::brand_tok().orange);
    ImGui::Dummy({sq, h});
    ImGui::SameLine(0, m.space_s);
}
// Section header in the brand page style: marker, title, optional count and action icon, hairline below.
bool brand_section(const char *label, int count = -1, ui::Icon action = ui::Icon::None, const char *tooltip = nullptr)
{
    const auto &t = ui::tok();
    const auto &m = ui::met();
    ImGui::PushID(label);
    const float startX = ImGui::GetCursorPosX(), width = ImGui::GetContentRegionAvail().x;
    const ImVec2 start = ImGui::GetCursorScreenPos();
    ui::push_font_title();
    ImGui::AlignTextToFramePadding();
    brand_marker();
    ImGui::PushStyleColor(ImGuiCol_Text, t.text);
    ImGui::TextUnformatted(label);
    ImGui::PopStyleColor();
    ui::pop_font();
    if (count >= 0)
    {
        ImGui::SameLine(0, m.space_s);
        ui::count_badge(count);
    }
    bool clicked = false;
    if (action != ui::Icon::None)
    {
        ImGui::SameLine(startX + width - m.icon_button);
        clicked = ui::icon_button("##action", action, tooltip);
    }
    const float y = std::max(ImGui::GetItemRectMax().y, start.y + ImGui::GetFrameHeight()) + 2 * m.scale;
    ImGui::GetWindowDrawList()->AddLine({start.x, y}, {start.x + width, y}, t.line);
    ImGui::Dummy({0, 4 * m.scale});
    ImGui::PopID();
    return clicked;
}
void queue_section_label(const char *text)
{
    ui::push_font_title();
    brand_marker();
    ImGui::PushStyleColor(ImGuiCol_Text, ui::tok().dim);
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
    ui::pop_font();
}
// Thin chamfered frame (brand plates): top-left and bottom-right corners cut.
void chamfer_points(ImVec2 a, ImVec2 b, float cut, ImVec2 *pts)
{
    pts[0] = {a.x + cut, a.y};
    pts[1] = {b.x, a.y};
    pts[2] = {b.x, b.y - cut};
    pts[3] = {b.x - cut, b.y};
    pts[4] = {a.x, b.y};
    pts[5] = {a.x, a.y + cut};
}
void chamfer_frame(ImDrawList *d, ImVec2 a, ImVec2 b, ImU32 fill, ImU32 line, float cut)
{
    ImVec2 pts[6];
    chamfer_points(a, b, cut, pts);
    if (fill)
        d->AddConvexPolyFilled(pts, 6, fill);
    if (line)
    {
        chamfer_points({a.x + .5f, a.y + .5f}, {b.x - .5f, b.y - .5f}, cut, pts);
        d->AddPolyline(pts, 6, line, ImDrawFlags_Closed, 1.f);
    }
}
// Tutorial support, one part per lane: package lane, materials and shaders lanes, models lane.
std::function<void()> port_tutorial_snapshot();
void port_tutorial_show(std::string_view view);
std::function<void()> shader_lanes_tutorial_snapshot();
void materials_tutorial_show(std::string_view view);
void shaders_tutorial_show(std::string_view view);
std::function<void()> models_tutorial_snapshot();
void models_tutorial_show(std::string_view view);
void report_tutorial_show(State &s)
{
    const char *arg = RSR_TUT_REQUEST("report.show");
    if (!arg)
        return;
    // Settings of the RePort lanes: the native port, the prepared lists and the catalog group of every lane.
    std::vector<std::string> prefixes{"porting/", "manifest/"};
    for (const auto &lane : kReportLanes)
        if (const int tool = page_tool_index(s, lane.page); tool >= 0)
            prefixes.push_back(str(s.catalog["tools"][tool], "id") + "/");
    auto owned = [prefixes](const std::string &key) {
        return std::any_of(prefixes.begin(), prefixes.end(), [&](const auto &p) { return key.starts_with(p); });
    };
    std::map<std::string, std::string> values;
    for (const auto &[key, text] : s.values)
        if (owned(key))
            values.emplace(key, text);
    ui::tutorial::on_exit([owned, values, extra = s.extra, page = s.page, tool = s.tool, action = s.action,
                           lane = s.reportLane, actions = s.reportLaneAction, port = port_tutorial_snapshot(),
                           shaders = shader_lanes_tutorial_snapshot(), models = models_tutorial_snapshot()] {
        auto &s = state();
        std::erase_if(s.values, [&](const auto &entry) { return owned(entry.first) && !values.contains(entry.first); });
        for (const auto &[key, text] : values)
            s.values[key] = text;
        s.extra = extra;
        if (report_lane_page(s.page) && report_lane_page(page))
        {
            s.page = page;
            s.tool = tool;
            s.action = action;
        }
        s.reportLane = lane;
        s.reportLaneAction = actions;
        port();
        shaders();
        models();
    });
    const std::string_view request(arg);
    const auto slash = request.find('/');
    const auto lane = request.substr(0, slash);
    const auto view = slash == std::string_view::npos ? std::string_view{} : request.substr(slash + 1);
    if (lane == "packages")
    {
        open_report_lane(s, PortingPage);
        port_tutorial_show(view);
    }
    else if (lane == "materials")
    {
        open_report_lane(s, ReportMaterialsPage);
        materials_tutorial_show(view);
    }
    else if (lane == "shaders")
    {
        open_report_lane(s, ReportShadersPage);
        shaders_tutorial_show(view);
    }
    else if (lane == "models")
    {
        open_report_lane(s, ModelsPage);
        models_tutorial_show(view);
    }
}
/* Merge 2026-12-19: RePort lane strip, drawn inside the RePort area header on every lane (labels and order from
   kReportLanes in universal.cpp). Picking a lane goes through open_report_lane so each lane keeps its action. */
void port_leave_start(); // the Packages lane, not the start page
void report_lane_strip(State &s, bool start = false)
{
    constexpr int count = int(std::size(kReportLanes));
    const auto &m = ui::met();
    const char *labels[count];
    int current = 0;
    float wide = 4 * m.scale; // width of ui::segmented: its inset and each label with its padding
    for (int i = 0; i < count; ++i)
    {
        labels[i] = kReportLanes[i].label;
        wide += 2 * m.space_m + ImGui::CalcTextSize(labels[i], nullptr, true).x;
        if (kReportLanes[i].page == s.page)
            current = i;
    }
    if (start)
        current = -1;
    // Centred in the header where the menus left of it leave the room.
    if (const float x = std::floor((ImGui::GetWindowWidth() - wide) * .5f); x > ImGui::GetCursorPosX())
        ImGui::SetCursorPosX(x);
    int picked = current;
    [[maybe_unused]] const ImVec2 lanesAt = ImGui::GetCursorScreenPos();
    if (ui::segmented("##report-lanes", &picked, labels, count) && picked != current)
    {
        port_leave_start();
        open_report_lane(s, kReportLanes[picked].page);
    }
    RSR_TUT_TARGET_RECT("report.lanes", lanesAt, ImGui::GetItemRectMax());
    RSR_TUT_STATE("report.lane.packages", s.page == PortingPage);
    RSR_TUT_STATE("report.lane.materials", s.page == ReportMaterialsPage);
    RSR_TUT_STATE("report.lane.shaders", s.page == ReportShadersPage);
    report_tutorial_show(s);
    ui::header_gap();
}
bool reportSettling = false;
bool report_header(State &s, const std::function<void()> &menus, const ui::HeaderTail &tail, int *used)
{
    ui::Module next = ui::Module::RePort;
    const int page = s.page;
    ImGui::PushID(page);
    ui::area_header_begin("report-header", ui::Module::RePort, &next);
    if (menus)
        menus();
    report_lane_strip(s);
    *used = ui::area_header_end(tail);
    ImGui::PopID();
    if (next != ui::Module::RePort)
        switch_module(s, next);
    return next == ui::Module::RePort && s.page == page;
}
