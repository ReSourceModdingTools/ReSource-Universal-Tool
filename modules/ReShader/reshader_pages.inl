// The ReShader page: 1 header with the tabs Material, Parameters and Convert, the start page and the Code panel.
// The Parameters tab runs on BuffersPage, so saved windows, projects and drops of the old Buffers module end up there.
// Included by universal_shader_ui.inl after the designer and the conversion lane, whose operations it uses.

/* ---------------------------------------------------------------- tabs, header and status */
enum class ReShaderTab
{
    Material,
    Parameters,
    Convert
};
ReShaderTab reshader_tab(const State &s, const ShaderWorkspace &w)
{
    return s.page == BuffersPage ? ReShaderTab::Parameters : w.convert ? ReShaderTab::Convert : ReShaderTab::Material;
}
void reshader_show_tab(ShaderWorkspace &w, ReShaderTab tab)
{
    w.start = false;
    w.convert = tab == ReShaderTab::Convert;
    w.pendingSpace = tab == ReShaderTab::Parameters;
}
/* The start page shows until there is a material to work on. */
bool reshader_starting(const ShaderWorkspace &w, const ShaderDesigner &d)
{
    return w.start && d.designPath.empty() && d.layers.empty() && d.referenceJson.empty();
}
void reshader_file_menu(ShaderDesigner &d, ShaderWorkspace &w, ReShaderTab tab)
{
    if (!ui::header_menu_begin("File"))
        return;
    const auto material = [&](ShaderDesignCmd cmd) {
        reshader_show_tab(w, ReShaderTab::Material);
        d.cmd = cmd;
    };
    if (ImGui::MenuItem("New"))
        material(ShaderDesignCmd::New);
    RSR_TUT_TARGET("reshader.menu.new");
    const bool empty = d.designPath.empty() && d.layers.empty() && d.referenceJson.empty();
    if (ImGui::MenuItem("Start page", nullptr, false, empty && (w.convert || !w.start)))
    {
        reshader_show_tab(w, ReShaderTab::Material);
        w.start = true;
    }
    if (ImGui::MenuItem("Open...", "Ctrl O"))
        material(ShaderDesignCmd::Open);
    RSR_TUT_TARGET("reshader.menu.open");
    if (ImGui::MenuItem("Save", "Ctrl S", false, !d.family.empty()))
        d.cmd = ShaderDesignCmd::Save;
    RSR_TUT_TARGET("reshader.menu.save");
    if (ImGui::MenuItem("Save as...", nullptr, false, !d.family.empty()))
        d.cmd = ShaderDesignCmd::SaveAs;
    RSR_TUT_TARGET("reshader.menu.save_as");
    ImGui::Separator();
    if (ImGui::MenuItem("Start from a game material..."))
    {
        reshader_show_tab(w, ReShaderTab::Material);
        d.pickMaterial = true;
    }
    RSR_TUT_TARGET("reshader.menu.open_reference");
    if (ImGui::MenuItem("Start from a shader set file..."))
        material(ShaderDesignCmd::OpenReference);
    if (ImGui::MenuItem("Open parameters..."))
    {
        reshader_show_tab(w, ReShaderTab::Parameters);
        w.openParameters = true;
    }
    if (ImGui::BeginMenu("Conversion list"))
    {
        const auto list = [&](const char *label, ShaderCmd cmd, bool enabled = true) {
            if (ImGui::MenuItem(label, nullptr, false, enabled))
            {
                reshader_show_tab(w, ReShaderTab::Convert);
                w.cmd = cmd;
            }
        };
        list("Open...", ShaderCmd::OpenBatch);
        list("Save as...", ShaderCmd::SaveBatchAs);
        list("Open the example", ShaderCmd::LoadExample);
        ImGui::Separator();
        if (ImGui::MenuItem("Convert 1 shader file..."))
        {
            reshader_show_tab(w, ReShaderTab::Convert);
            w.convertOptions = true;
            w.convertTab = 2; // 1 file
        }
        list("Open the report", ShaderCmd::OpenReport, !w.reportPath.empty());
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("TF|2 light for Season 3"))
    {
        const bool game = !skit::game_root(state()).empty();
        const auto light = [&](const char *label, ShaderCmd cmd, const char *help) {
            if (ImGui::MenuItem(label, nullptr, false, game && !w.gamesRun))
                w.cmd = cmd;
            ui::item_tooltip(!game ? "Set the folder of the Season 3 game in Settings first."
                                   : w.gamesRun ? "Wait until the shaders in work are done." : help);
        };
        light("Bloom...", ShaderCmd::GameBloom,
              "Choose where to save. RUT makes 1 bloom shader from both installed games. In a mod, it blooms as TF|2 does "
              "once mat_bloom_streak_cutoff_exposure_adapt is -1.");
        light("Exposure...", ShaderCmd::GameExposure,
              "Choose where to save. RUT makes the 2 shaders that set the brightness as TF|2 does. In a mod, they change "
              "every scene of the game.");
        ImGui::EndMenu();
    }
    RSR_TUT_TARGET("reshader.menu.light");
    ImGui::Separator();
    if (ImGui::MenuItem("Open work folder"))
        d.cmd = ShaderDesignCmd::OpenWork;
    RSR_TUT_TARGET("reshader.menu.work");
    if (ImGui::MenuItem("Reload effects", nullptr, false, !d.jobActive))
        d.cmd = ShaderDesignCmd::ReloadLibrary;
    ImGui::Separator();
    ImGui::MenuItem("Application menus and ribbon", nullptr, &w.showShell);
    RSR_TUT_TARGET("reshader.menu.shell");
    if (tab == ReShaderTab::Material)
    {
        if (ImGui::MenuItem("Effects", "T", w.library))
            w.library = !w.library;
        RSR_TUT_CONTROL("reshader.menu.library");
    }
    if (ImGui::MenuItem("Side panel", "N", w.props))
        w.props = !w.props;
    if (tab != ReShaderTab::Convert && ImGui::MenuItem("Full view", "Ctrl Space", w.maximized))
        w.maximized = !w.maximized;
    RSR_TUT_CONTROL("reshader.menu.maximize");
    ImGui::MenuItem("Floor grid", nullptr, &w.grid);
    ImGui::Separator();
    if (ImGui::MenuItem("Search commands and settings", "F3"))
        ui::palette::open();
    RSR_TUT_CONTROL("reshader.menu.search");
    ui::header_menu_end();
}
/* Selector, File and name at the left, the tabs in the middle, Code, Save and the main action at the right. */
int reshader_page_header(ShaderDesigner &d, ShaderWorkspace &w, ReShaderTab tab, ui::HeaderTail tail, bool starting)
{
    namespace look = reshader_look;
    const auto &m = ui::met();
    const float s = look::sc(), h = m.control_h / s;
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float right = start.x + ImGui::GetContentRegionAvail().x;
    ui::Module next = ui::Module::ReShader;
    ui::area_header_begin("reshader-page-header", ui::Module::ReShader, &next);
    reshader_file_menu(d, w, tab);
    if (!starting)
    {
        if (tab == ReShaderTab::Material)
        {
            ui::header_gap();
            ImGui::SetNextItemWidth(m.label_w * 1.5f);
            const bool bad = !shader_design_name_valid(d.name);
            if (bad)
                ImGui::PushStyleColor(ImGuiCol_Text, ui::tok().err);
            if (ImGui::InputTextWithHint("##name", "shader_name", &d.name, ImGuiInputTextFlags_CallbackCharFilter,
                                         shader_design_name_filter))
                shader_design_changed(d);
            if (bad)
                ImGui::PopStyleColor();
            RSR_TUT_TARGET("reshader.name");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Shader name: starts with a lower case letter, then lower case letters, digits and _");
            ImGui::SameLine(0, 0);
        }
        static constexpr std::pair<const char *, const char *> tabs[] = {
            {"material", "Material"}, {"parameters", "Parameters"}, {"convert", "Convert"}};
        float width = 0;
        for (const auto &[id, label] : tabs)
            width += look::icon_text_width(ui::Icon::None, label, true);
        const ImVec2 from = ImGui::GetCursorScreenPos();
        float x = std::max(from.x + m.space_m, (start.x + right - width) * .5f);
        look::fill({x, start.y}, {x + width, start.y + m.control_h}, look::rgb(0x111215), 5 * s);
        for (int i = 0; i < 3; ++i)
        {
            const auto &[id, label] = tabs[i];
            const float each = look::icon_text_width(ui::Icon::None, label, true);
            if (look::tool(id, ui::Icon::None, label, {x, start.y}, int(tab) == i ? look::kOn : look::kFlat, each, h))
                reshader_show_tab(w, ReShaderTab(i));
            RSR_TUT_TARGET_N("reshader.tab.", id);
            x += each;
        }
        ImGui::SameLine(0, m.space_m);
        if (tab == ReShaderTab::Material)
        {
            const float code = look::icon_text_width(ui::Icon::List, "Code", true);
            const float buttons = 4 * m.space_m + 3 * m.space_s + 2 * m.type_body +
                                  ImGui::CalcTextSize(tail.secondary_label ? tail.secondary_label : "").x +
                                  ImGui::CalcTextSize(tail.primary_label ? tail.primary_label : "").x * 1.1f;
            const float at = std::max(ImGui::GetCursorScreenPos().x, right - buttons - code - m.space_s);
            if (look::tool("code", ui::Icon::List, "Code", {at, start.y}, d.bottom ? look::kOn : look::kFlat, code, h))
                d.bottom = !d.bottom;
            RSR_TUT_TARGET("reshader.menu.code");
            ImGui::SameLine(0, m.space_s);
        }
    }
    const int hit = ui::area_header_end(tail);
    if (next != ui::Module::ReShader)
        w.pendingModule = int(next);
    return hit;
}
struct ReShaderNote
{
    std::string text;
    ImU32 dot = reshader_look::kGreen;
};
void reshader_status(const ReShaderNote &note, float height)
{
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    reshader_look::status(note.text, note.dot, height);
    RSR_TUT_TARGET_RECT("reshader.status", p, ImVec2(p.x + width, p.y + height));
}
/* What a running job or an error says before the page's own sentence. */
std::optional<ReShaderNote> reshader_job_note(const State &s)
{
    if (!s.error.empty())
        return ReShaderNote{s.error.substr(0, s.error.find('\n')), reshader_look::kRed};
    if (s.running || !s.queue.empty())
        return ReShaderNote{"Working", reshader_look::kAccent};
    return {};
}
/* Shape and light at the top left of a preview, home and full view at the top right, a hint at the bottom left. */
void reshader_view_tools(ShaderWorkspace &w, int *mesh, const ImRect &bb, const char *hint)
{
    namespace look = reshader_look;
    const float s = look::sc(), pad = 12 * s;
    ImGui::PushID("view-tools");
    const ImVec2 p{bb.Min.x + pad, bb.Min.y + pad};
    look::segments("shape", mesh, {"Sphere", "Cube"}, p);
    RSR_TUT_TARGET("reshader.view.shape");
    const float first = look::segments_width({"Sphere", "Cube"}) + 10 * s;
    const float second = look::segments_width({"Studio", "Flat"});
    const float full = look::icon_text_width(ui::Icon::Maximize, "Full view", false), home = 36 * s;
    int flat = w.flat;
    const bool below = first + second + full + home + 4 * pad > bb.GetWidth(); // a narrow preview stacks them
    if (look::segments("light", &flat, {"Studio", "Flat"}, below ? ImVec2{p.x, p.y + 40 * s} : ImVec2{p.x + first, p.y}))
        w.flat = flat;
    RSR_TUT_TARGET("reshader.view.lighting");
    const float x = bb.Max.x - pad - full;
    if (look::tool("full", ui::Icon::Maximize, "Full view", {x, p.y}, w.maximized ? look::kOn : look::kDark, full, 32))
        w.maximized = !w.maximized;
    RSR_TUT_TARGET("reshader.view.full");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Full view (Ctrl Space)");
    if (look::tool("home", ui::Icon::Home, "", {x - home - 6 * s, p.y}, look::kDark, home, 32))
        w.framePreview();
    RSR_TUT_TARGET("reshader.view.home");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Reset the view (Home)");
    if (look::tag_width(hint) + 2 * pad < bb.GetWidth())
        look::tag({p.x, bb.Max.y - pad - 28 * s}, hint);
    ImGui::PopID();
}

/* ---------------------------------------------------------------- Parameters tab */
/* Names and groups of known parameters: engine/res/designer/shader_parameters.json. A parameter the file does not list keeps
   the name its shader gives it. */
struct ReShaderParam
{
    std::string label;
    std::vector<std::string> fields; // 1 field, or the 2 axes and the offset of a texture's UV transform
    bool common = false;
};
struct ReShaderParamGroup
{
    std::string label;
    std::vector<ReShaderParam> params;
};
const std::vector<ReShaderParamGroup> &reshader_param_groups()
{
    static const auto groups = [] {
        std::vector<ReShaderParamGroup> out;
        const auto file = root() / "engine/res/designer/shader_parameters.json";
        J doc;
        try
        {
            doc.Parse(read(file).c_str());
        }
        catch (const std::exception &e)
        {
            state().error = e.what();
            return out;
        }
        if (doc.HasParseError() || !doc.IsObject() || str(doc, "schema") != "resource-shader-parameters-v1" ||
            !doc.HasMember("groups") || !doc["groups"].IsArray())
        {
            state().error = "This is not a parameter list of RUT: " + path_text(file);
            return out;
        }
        for (const auto &g : doc["groups"].GetArray())
        {
            ReShaderParamGroup group{str(g, "label"), {}};
            if (g.HasMember("parameters") && g["parameters"].IsArray())
                for (const auto &p : g["parameters"].GetArray())
                {
                    ReShaderParam param{str(p, "label"), {}, flag(p, "common")};
                    if (p.HasMember("uv") && p["uv"].IsArray() && p["uv"].Size() == 3)
                    {
                        for (const auto &name : p["uv"].GetArray())
                            param.fields.push_back(name.IsString() ? name.GetString() : "");
                    }
                    else
                        param.fields.push_back(str(p, "name"));
                    group.params.push_back(std::move(param));
                }
            out.push_back(std::move(group));
        }
        return out;
    }();
    return groups;
}
bool reshader_param_changed(const ShaderWorkspace &w, const V &f)
{
    return w.edits.IsObject() && w.edits.HasMember(str(f, "name").c_str());
}
/* Keeps an edit only while it differs from the value in the file. */
void reshader_param_write(ShaderWorkspace &w, const V &f, const std::string &text)
{
    const std::string name = str(f, "name"), original = str(f, "value");
    float a[4]{}, b[4]{};
    const int na = shader_parse_floats(text.c_str(), a, 4), nb = shader_parse_floats(original.c_str(), b, 4);
    const bool same = na > 0 && na == nb ? std::equal(a, a + na, b) : text == original;
    if (!same)
        shader_string(w.edits, w.edits.GetAllocator(), name.c_str(), text);
    else if (w.edits.HasMember(name.c_str()))
        w.edits.RemoveMember(name.c_str());
    ++w.uberRev;
}
void reshader_param_write(ShaderWorkspace &w, const V &f, const float *v, int n)
{
    std::string text;
    char one[40];
    for (int i = 0; i < n; ++i)
    {
        std::snprintf(one, sizeof(one), "%s%.6g", i ? ", " : "", v[i]);
        text += one;
    }
    reshader_param_write(w, f, text);
}
/* Slider ends for a value whose limits nothing states: room around the value in the file. They hold while dragging,
   and the box beside the slider takes any number. */
std::pair<float, float> reshader_param_range(const std::string &name, float original, float value)
{
    static std::map<std::string, std::pair<float, float>> ranges;
    auto &r = ranges[name];
    if (r.second <= r.first || !ImGui::IsAnyItemActive())
        r = {std::min({0.f, 2 * original, value}), std::max({1.f, 2 * original, value})};
    return r;
}
bool reshader_numbers(float *v, int n, float w, float speed = .005f)
{
    const float gap = ImGui::GetStyle().ItemInnerSpacing.x, each = (w - gap * (n - 1)) / n;
    bool changed = false;
    for (int k = 0; k < n; ++k)
    {
        if (k)
            ImGui::SameLine(0, gap);
        ImGui::PushID(k);
        ImGui::SetNextItemWidth(each);
        changed |= ImGui::DragFloat("##n", v + k, speed, 0, 0, "%.3f");
        ImGui::PopID();
    }
    return changed;
}
void reshader_param_label(const std::string &label, float room, bool changed, const char *name)
{
    namespace look = reshader_look;
    const float s = look::sc();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    look::label(label, room, changed ? look::kGold : look::kSideText);
    if (changed)
        look::fill({p.x, p.y + 30 * s}, {p.x + std::min(room - 12 * s, look::width(look::type(look::Face::Body, 19), label)),
                                       p.y + 32 * s},
                   look::kGold);
    if (label != name && ImGui::IsMouseHoveringRect(p, {p.x + room - 8 * s, p.y + 32 * s}) && ImGui::IsWindowHovered())
        ImGui::SetTooltip("%s", name);
}
/* 1 parameter: a switch, a colour, a slider with its number, or numbers. */
void reshader_param_row(ShaderWorkspace &w, const V &f, const std::string &label, float labelW)
{
    namespace look = reshader_look;
    const float s = look::sc();
    const std::string name = str(f, "name");
    ImGui::PushID(name.c_str());
    reshader_param_label(label, labelW, reshader_param_changed(w, f), name.c_str());
    const std::string value = shader_uber_value(w, f);
    const float room = std::max(60 * s, ImGui::GetContentRegionAvail().x);
    float v[4]{}, original[4]{};
    const int k = shader_parse_floats(value.c_str(), v, 4);
    shader_parse_floats(str(f, "value").c_str(), original, 4);
    ImGui::BeginGroup();
    if (!flag(f, "editable"))
        ImGui::TextDisabled("%s", value.c_str());
    else if (value == "true" || value == "false")
    {
        bool on = value == "true";
        const ImVec2 p = ImGui::GetCursorScreenPos();
        if (look::power("on", &on, look::at(p, 0, 7)))
            reshader_param_write(w, f, on ? "true" : "false");
        ImGui::SetCursorScreenPos(p);
        ImGui::Dummy({40 * s, 32 * s});
    }
    else if (k >= 3 && shader_colorish(name.c_str()))
    {
        const auto flags = ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR |
                           (k == 3 ? ImGuiColorEditFlags_NoAlpha : ImGuiColorEditFlags_AlphaPreviewHalf);
        if (ImGui::ColorButton("##color", {v[0], v[1], v[2], k == 4 ? v[3] : 1.f}, flags, {room, 32 * s}))
            ImGui::OpenPopup("pick");
        if (ImGui::BeginPopup("pick"))
        {
            if (k == 3 ? ImGui::ColorPicker3("##picker", v, flags) : ImGui::ColorPicker4("##picker", v, flags))
                reshader_param_write(w, f, v, k);
            ImGui::EndPopup();
        }
    }
    else if (k == 1)
    {
        const float box = 96 * s;
        const auto [low, high] = reshader_param_range(name, original[0], v[0]);
        bool changed = look::track("slide", v, low, high, room - box - 12 * s);
        ImGui::SameLine(0, 12 * s);
        changed |= reshader_numbers(v, 1, box);
        if (changed)
            reshader_param_write(w, f, v, 1);
    }
    else if (k > 1)
    {
        if (reshader_numbers(v, k, room))
            reshader_param_write(w, f, v, k);
    }
    else
    {
        std::string text = value;
        ImGui::SetNextItemWidth(room);
        if (ImGui::InputText("##text", &text, ImGuiInputTextFlags_EnterReturnsTrue))
            reshader_param_write(w, f, text);
    }
    ImGui::EndGroup();
    RSR_TUT_TARGET_N("buffers.field.", name.c_str());
    if (reshader_param_changed(w, f) && ImGui::BeginPopupContextItem("reset"))
    {
        if (ImGui::MenuItem("Reset to the value in the file"))
            reshader_param_write(w, f, str(f, "value"));
        ImGui::EndPopup();
    }
    ImGui::PopID();
}
/* The UV transform of 1 texture as tiling, rotation and scroll. Axes that are not at a right angle have no such
   reading and show as they are. */
void reshader_param_uv(ShaderWorkspace &w, const V *const (&f)[3], const std::string &label, float labelW)
{
    float x[4]{1, 0}, y[4]{0, 1}, t[4]{};
    const bool pairs = shader_parse_floats(shader_uber_value(w, *f[0]), x, 4) == 2 &&
                       shader_parse_floats(shader_uber_value(w, *f[1]), y, 4) == 2 &&
                       shader_parse_floats(shader_uber_value(w, *f[2]), t, 4) == 2;
    const float lx = std::hypot(x[0], x[1]), ly = std::hypot(y[0], y[1]);
    if (!pairs || lx <= 0 || ly <= 0 || std::abs(x[0] * y[0] + x[1] * y[1]) > 1e-3f * lx * ly || !flag(*f[0], "editable") ||
        !flag(*f[1], "editable"))
    {
        for (const auto *field : f)
            reshader_param_row(w, *field, str(*field, "name"), labelW);
        return;
    }
    const float room = std::max(60.f, ImGui::GetContentRegionAvail().x - labelW);
    float tiling[2]{lx, x[0] * y[1] - x[1] * y[0] < 0 ? -ly : ly};
    float turn = std::atan2(x[1], x[0]) * 180 / std::numbers::pi_v<float>;
    const bool changed = reshader_param_changed(w, *f[0]) || reshader_param_changed(w, *f[1]);
    ImGui::PushID(label.c_str());
    reshader_param_label(label + " UV tiling", labelW, changed, (str(*f[0], "name") + ", " + str(*f[1], "name")).c_str());
    ImGui::BeginGroup();
    bool edit = reshader_numbers(tiling, 2, room);
    ImGui::EndGroup();
    RSR_TUT_TARGET_N("buffers.field.", str(*f[0], "name").c_str());
    reshader_param_label(label + " UV rotation", labelW, changed, (str(*f[0], "name") + ", " + str(*f[1], "name")).c_str());
    ImGui::PushID("turn");
    const float box = 96 * reshader_look::sc(), gap = 12 * reshader_look::sc();
    edit |= reshader_look::track("slide", &turn, -180, 180, room - box - gap);
    ImGui::SameLine(0, gap);
    edit |= reshader_numbers(&turn, 1, box, .25f);
    ImGui::PopID();
    if (edit && tiling[0] != 0 && tiling[1] != 0)
    {
        const float a = turn * std::numbers::pi_v<float> / 180, c = std::cos(a), n = std::sin(a);
        const float nx[2]{tiling[0] * c, tiling[0] * n}, ny[2]{-tiling[1] * n, tiling[1] * c};
        reshader_param_write(w, *f[0], nx, 2);
        reshader_param_write(w, *f[1], ny, 2);
    }
    reshader_param_row(w, *f[2], label + " UV scroll", labelW);
    ImGui::PopID();
}
void reshader_parameters_list(ShaderWorkspace &w)
{
    namespace look = reshader_look;
    const float s = look::sc(), labelW = std::min(260 * s, ImGui::GetContentRegionAvail().x * .42f);
    const auto &fields = w.uberDoc["fields"];
    std::map<std::string, const V *, std::less<>> byName;
    for (const auto &f : fields.GetArray())
        byName[str(f, "name")] = &f;
    struct Row
    {
        std::string label;
        const V *f[3]{};
        bool common = false, changed = false;
    };
    std::vector<std::pair<std::string, std::vector<Row>>> groups;
    std::set<std::string, std::less<>> placed;
    bool anyCommon = false;
    for (const auto &g : reshader_param_groups())
    {
        std::vector<Row> rows;
        for (const auto &p : g.params)
        {
            Row row{p.label, {}, p.common};
            size_t found = 0;
            for (size_t i = 0; i < p.fields.size() && i < 3; ++i)
                if (const auto it = byName.find(p.fields[i]); it != byName.end())
                {
                    row.f[i] = it->second;
                    row.changed |= reshader_param_changed(w, *it->second);
                    ++found;
                }
            if (!found || found != p.fields.size())
                continue;
            for (const auto &name : p.fields)
                placed.insert(name);
            anyCommon |= p.common;
            rows.push_back(std::move(row));
        }
        if (!rows.empty())
            groups.emplace_back(g.label, std::move(rows));
    }
    std::vector<Row> other;
    for (const auto &f : fields.GetArray())
        if (const auto name = str(f, "name"); !placed.contains(name))
            other.push_back({name, {&f}, false, reshader_param_changed(w, f)});
    if (!other.empty())
        groups.emplace_back(groups.empty() ? "Parameters" : "Other parameters", std::move(other));

    const std::string q = lower(w.paramFilter);
    const auto matches = [&](const Row &row, const std::string &group) {
        if (q.empty())
            return w.rare || row.common || row.changed || !anyCommon;
        bool hit = lower(row.label).find(q) != std::string::npos || lower(group).find(q) != std::string::npos;
        for (const auto *f : row.f)
            hit |= f && lower(str(*f, "name")).find(q) != std::string::npos;
        return hit;
    };
    const float footer = 36 * s;
    ImGui::BeginChild("list", {0, std::max(footer, ImGui::GetContentRegionAvail().y - footer - ImGui::GetStyle().ItemSpacing.y)});
    const ImVec2 top = ImGui::GetWindowPos();
    unsigned shown = 0;
    const unsigned edits = w.edits.IsObject() ? w.edits.MemberCount() : 0;
    bool first = true;
    for (const auto &[label, rows] : groups)
    {
        if (std::none_of(rows.begin(), rows.end(), [&](const Row &r) { return matches(r, label); }))
            continue;
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float w0 = ImGui::GetContentRegionAvail().x;
        look::heading(label);
        if (first && edits)
        {
            const std::string count = std::to_string(edits) + (edits == 1 ? " parameter changed" : " parameters changed");
            const float reset = look::icon_text_width(ui::Icon::None, "Reset all", false);
            const auto body = look::type(look::Face::Body, 17);
            look::text(body, {p.x + w0 - reset - 12 * s - look::width(body, count), p.y}, 44 * s, look::kGold, count);
            const ImVec2 back = ImGui::GetCursorScreenPos();
            if (look::tool("reset", ui::Icon::None, "Reset all", {p.x + w0 - reset, p.y + 6 * s}, look::kDark, reset, 32))
            {
                w.edits.SetObject();
                ++w.uberRev;
            }
            RSR_TUT_TARGET("buffers.reset");
            ImGui::SetCursorScreenPos(back);
        }
        first = false;
        for (const auto &row : rows)
        {
            if (!matches(row, label))
                continue;
            if (row.f[1])
                reshader_param_uv(w, row.f, row.label, labelW);
            else
                reshader_param_row(w, *row.f[0], row.label, labelW);
            shown += row.f[1] ? 3 : 1;
        }
        ImGui::Dummy({0, 6 * s});
    }
    if (!shown)
        ImGui::TextDisabled(fields.Empty() ? "This shader has no parameters." : "No parameter matches the search.");
    RSR_TUT_TARGET_RECT("buffers.fields", top, ImVec2(top.x + ImGui::GetWindowWidth(), top.y + ImGui::GetWindowHeight()));
    ImGui::EndChild();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const std::string count = std::to_string(shown) + " of " + std::to_string(fields.Size()) + " shown";
    const auto body = look::type(look::Face::Body, 16);
    const float right = p.x + ImGui::GetContentRegionAvail().x;
    if (anyCommon)
        look::check("Show rarely used parameters", &w.rare, p);
    look::text(body, {right - look::width(body, count), p.y}, footer, look::kSideDim, count);
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy({right - p.x, footer});
}
/* The shader set and the saved parameters to read. */
void reshader_parameters_files(State &s)
{
    const auto row = [&](const char *key) {
        shader_option(s, key);
        return ImRect({ImGui::GetWindowPos().x, ImGui::GetItemRectMin().y},
                      {ImGui::GetWindowPos().x + ImGui::GetWindowSize().x, ImGui::GetItemRectMax().y});
    };
    [[maybe_unused]] const auto shader = row("shader");
    RSR_TUT_TARGET_RECT("buffers.shader", shader.Min, shader.Max);
    [[maybe_unused]] const auto buffer = row("buffer");
    RSR_TUT_TARGET_RECT("buffers.buffer", buffer.Min, buffer.Max);
}
void reshader_parameters_side(State &s, ShaderWorkspace &w)
{
    namespace look = reshader_look;
    const float sc = look::sc();
    const bool ready = shader_has_fields(w);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float room = ImGui::GetContentRegionAvail().x;
    const float open = look::icon_text_width(ui::Icon::Folder, "Open parameters", false),
                save = look::icon_text_width(ui::Icon::Download, "Save parameters", false);
    const bool wide = room > open + save + 200 * sc;
    if (ready)
        ui::search_field("##parameter-search", w.paramFilter, int(sizeof w.paramFilter), "Search parameters", nullptr,
                         wide ? room - open - save - 16 * sc : room);
    const ImVec2 q{wide ? p.x + room - open - save - 8 * sc : p.x, wide || !ready ? p.y : p.y + 40 * sc};
    if (look::tool("open", ui::Icon::Folder, "Open parameters", q, w.openParameters ? look::kOn : look::kDark, open))
        w.openParameters = !w.openParameters;
    RSR_TUT_CONTROL("buffers.open");
    ImGui::BeginDisabled(!ready);
    if (look::tool("save", ui::Icon::Download, "Save parameters", {q.x + open + 8 * sc, q.y}, look::kDark, save))
        w.cmd = ShaderCmd::ExportUber;
    RSR_TUT_TARGET("buffers.save");
    ImGui::EndDisabled();
    ImGui::SetCursorScreenPos({p.x, q.y + 44 * sc});
    ImGui::Dummy({0, 0});
    if (!ready || w.openParameters)
    {
        look::heading("Open");
        reshader_parameters_files(s);
        if (!shader_value(s, "shader").empty() && ui::link_button("Read the files again", ui::Icon::Refresh))
            w.cmd = ShaderCmd::LoadUber;
        ImGui::Dummy({0, 6 * sc});
    }
    if (ready)
    {
        if (std::exchange(w.uberTab, 0)) // the log or the output file was asked for
            ImGui::GetStateStorage()->SetBool(ImGui::GetID("shader-details"), true);
        const bool details = ui::more_options("shader-details", -1, "Shader details");
        if (details)
        {
            shader_uber_summary(w);
            shader_option(s, "output");
            [[maybe_unused]] const ImVec2 a{ImGui::GetWindowPos().x, ImGui::GetItemRectMin().y},
                b{ImGui::GetWindowPos().x + ImGui::GetWindowSize().x, ImGui::GetItemRectMax().y};
            RSR_TUT_TARGET_RECT("buffers.output", a, b);
            shader_log_view(w, 120 * sc, true);
        }
        reshader_parameters_list(w);
    }
    else if (s.running || !s.queue.empty())
        ImGui::TextDisabled("Reading the parameters.");
    else
        ImGui::TextWrapped("Choose the shader set (.msw) of a material. Its parameters show here.");
}
/* The parameters are read as soon as another shader set or parameter file is chosen. */
void reshader_parameters_read(State &s, ShaderWorkspace &w)
{
    const auto &shader = shader_value(s, "shader"), &buffer = shader_value(s, "buffer");
    if (shader.empty() || w.cmd != ShaderCmd::None || buffers_capture().load || ImGui::IsAnyItemActive() || s.running ||
        !s.queue.empty() || (shader == w.fieldsShader && buffer == w.fieldsBuffer))
        return;
    std::error_code ec;
    if (fs::is_regular_file(path_utf8(shader), ec) && (buffer.empty() || fs::is_regular_file(path_utf8(buffer), ec)))
        w.cmd = ShaderCmd::LoadUber;
}
void reshader_parameters_preview(ShaderWorkspace &w, ImVec2 size)
{
    ImGui::BeginChild("preview", size, ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const ImRect bb = shader_stage("##stage", w, size);
    RSR_TUT_TARGET_RECT("buffers.preview", bb.Min, bb.Max);
    reshader_backdrop(bb);
    if (w.grid)
        reshader_grid(bb);
    ImGui::PushID(w.frameId); // a fresh id resets pan and zoom on Home
    shader_update_tint(w);
    static ShaderPreviewView pv;
    auto mp = reshader_material(w);
    const bool authored = shader_bind_slot_textures(w, mp);
    mp.tint[0] = w.ballTint.x / .72f;
    mp.tint[1] = w.ballTint.y / .70f;
    mp.tint[2] = w.ballTint.z / .67f;
    mp.gloss_scale = w.ballGloss / .45f * .75f;
    ImGui::SetCursorScreenPos(bb.Min);
    /* As in ReDesign: a game material without its own texture files renders through its native game shader. */
    MaterialPreviewRequest native;
    auto *ref = !authored && w.materialTab == 0 ? shader_current_reference(w) : nullptr;
    if (ref && shader_native_request(*ref, w.mesh == 1 ? MaterialPreviewShape::Cube : MaterialPreviewShape::Sphere, native))
        shader_live_view("uber-native", native, w.orbit, w.light, size, w.grid);
    else
    {
        shader_preview_update(pv, mp, "Parameters preview");
        shader_preview_draw("uber-preview", pv, size);
    }
    ImGui::PopID();
    reshader_view_tools(w, &w.mesh, bb,
                        shader_has_fields(w) ? "Every change shows here at once" : "Open parameters to change them");
    ImGui::EndChild();
}
/* The Parameters tab, and the old Buffers module. */
void material_buffer_ui(State &s)
{
    auto &w = shader_workspace();
    auto &d = shader_designer();
    const int tool = catalog_tool_index(s, "material-buffer");
    if (tool < 0)
    {
        ui::empty_state("reshader-uber-missing", ui::Icon::Error, "Part of RUT is missing",
                        "Install RUT again to use the parameters.", nullptr, 0);
        return;
    }
    s.tool = tool;
    s.action = 0;
    shader_register_palette();
    shader_designer_register_palette();
    ui::palette::set_context("reshader-uber");
    shader_sync_log(s, w);
    try
    {
        shader_poll_report(s, w);
        if (auto &capture = buffers_capture(); capture.load && w.cmd == ShaderCmd::None)
        {
            const auto queued = s.dropped.find(BuffersPage);
            if (queued == s.dropped.end() || queued->second.empty())
            {
                capture.load = false;
                w.cmd = ShaderCmd::LoadUber;
            }
        }
        reshader_parameters_read(s, w);
        shader_run_command(s, w);
        shader_design_run(s, d, w); // Save in the header saves the open material from here too
    }
    catch (const std::exception &e)
    {
        s.error = e.what();
    }
    shader_buffers_tutorial(s, w);
    ImGui::PushID("reshader-uber");
    shader_keys(w, false);
    if (rsr::keys::pressed("reshader.maximize"))
        w.maximized = !w.maximized;
    w.previewPending = false;
    ui::HeaderTail tail{};
    tail.primary_label = "Save parameters";
    tail.primary_icon = ui::Icon::Download;
    tail.primary_enabled = shader_has_fields(w);
    if (reshader_page_header(d, w, ReShaderTab::Parameters, tail, false) & ui::HeaderPrimaryClicked)
        w.cmd = ShaderCmd::ExportUber;
    const auto &m = ui::met();
    const float statusH = m.chip_h + m.space_xs, split = 6 * m.scale;
    const ImVec2 avail = ImGui::GetContentRegionAvail(), size{avail.x, std::max(m.row_h * 4, avail.y - statusH)};
    const auto panes = ui::pane_sides(ImGui::GetCursorScreenPos(), size, {},
                                      {!w.maximized && w.props ? "reshader.parameters" : nullptr, 760 * m.scale,
                                       ui::pane_form_least()},
                                      ui::pane_form_least(), split);
    const ImVec2 start = ImGui::GetCursorPos();
    reshader_parameters_preview(w, {panes.rest, size.y});
    if (panes.second > 0)
    {
        ImGui::SameLine(0, split);
        reshader_look::Panel colors(false);
        reshader_look::ground({panes.second, size.y}, false);
        ImGui::BeginChild("parameters", {panes.second, size.y}, ImGuiChildFlags_AlwaysUseWindowPadding);
        reshader_parameters_side(s, w);
        ImGui::EndChild();
    }
    ImGui::SetCursorPos({start.x, start.y + size.y});
    const unsigned edits = w.edits.IsObject() ? w.edits.MemberCount() : 0;
    const auto job = reshader_job_note(s);
    reshader_status(job     ? *job
                    : edits ? ReShaderNote{std::to_string(edits) + (edits == 1 ? " parameter changed" : " parameters changed")}
                    : shader_has_fields(w) ? ReShaderNote{"Ready. These are the values in the file"}
                                           : ReShaderNote{"Open a shader set to see its parameters", reshader_look::kSideDim},
                    statusH);
    ImGui::PopID();
    shader_apply_pending(s, w);
}
