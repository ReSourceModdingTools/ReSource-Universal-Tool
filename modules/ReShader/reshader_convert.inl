// The Convert tab of ReShader (TF|2 shader sets and materials to Apex Season 3), the start page, and the page that shows
// the tab in use. The Convert tab and the Shaders lane of RePort are 2 views of the same job list and the same
// commands. Included by universal_shader_ui.inl after reshader_material.inl.

/* ---------------------------------------------------------------- the conversion list */
/* The list, its reports and its options are kept under the page of the lane, so both views see the same run. */
struct ReShaderLaneScope
{
    State &s;
    int page, tool;
    explicit ReShaderLaneScope(State &state) : s(state), page(state.page), tool(state.tool)
    {
        s.page = ReportShadersPage;
        if (const int shaders = catalog_tool_index(s, "shaders"); shaders >= 0)
            s.tool = shaders;
        s.action = 0;
    }
    ~ReShaderLaneScope()
    {
        s.page = page;
        s.tool = tool;
        s.action = 0;
    }
    ReShaderLaneScope(const ReShaderLaneScope &) = delete;
    ReShaderLaneScope &operator=(const ReShaderLaneScope &) = delete;
};
/* What a finished job wrote: the material of its first render pass, the shader set and the textures by slot. */
struct ReShaderConverted
{
    std::string material, shaderset, type;
    std::map<int, std::string> textures;
};
ReShaderConverted reshader_converted(const ShaderJobView &v)
{
    ReShaderConverted out;
    if (v.manifest.empty())
        throw Error("RUT found no converted material for " + v.id + ". Convert it again.");
    J project;
    project.Parse(read(path_utf8(v.manifest)).c_str());
    if (project.HasParseError() || !project.IsObject() || !project.HasMember("files") || !project["files"].IsArray())
        throw Error("The converted files cannot be read. Convert again. " + v.manifest);
    const auto assets = path_utf8(v.manifest).parent_path() / path_utf8(str(project, "assetsDir"));
    const auto file = [&](const std::string &route, const char *extension) {
        return path_text((assets / path_utf8(route)).replace_extension(extension), false);
    };
    for (const auto &row : project["files"].GetArray())
        if (str(row, "_type") == "matl")
        {
            out.material = file(str(row, "_path"), ".json");
            break;
        }
    if (out.material.empty())
        throw Error("The conversion of " + v.id + " has no material. Convert it again, or see the log.");
    J material;
    material.Parse(read(path_utf8(out.material)).c_str());
    if (material.HasParseError() || !material.IsObject())
        throw Error("The converted material cannot be read. Convert again. " + out.material);
    out.type = str(material, "shaderType");
    const auto guid = str(material, "shaderSet");
    for (const auto &row : project["files"].GetArray())
        if (str(row, "_type") == "shds" && lower(str(row, "$guid")) == lower(guid))
            out.shaderset = file(str(row, "_path"), ".msw");
    if (material.HasMember("$textures") && material["$textures"].IsObject())
        for (auto it = material["$textures"].MemberBegin(); it != material["$textures"].MemberEnd(); ++it)
            if (it->value.IsString())
                out.textures[std::atoi(it->name.GetString())] = file(it->value.GetString(), ".dds");
    return out;
}
/* ReDesign gets the converted material with its state, its shader set and its textures. */
void reshader_convert_use(State &s, ShaderWorkspace &w, const ShaderJobView &v)
{
    const auto made = reshader_converted(v);
    if (made.shaderset.empty())
        throw Error("The conversion of " + v.id + " has no shader set. Convert it again, or see the log.");
    J report(rapidjson::kObjectType);
    auto &a = report.GetAllocator();
    shader_string(report, a, "shaderset", made.shaderset);
    V slots(rapidjson::kArrayType);
    for (const auto &[slot, path] : made.textures)
    {
        V row(rapidjson::kObjectType);
        row.AddMember("slot", slot, a);
        slots.PushBack(row, a);
    }
    report.AddMember("textures", slots, a);
    material_designer_open_material(s, made.material);
    material_designer_open_shader(s, json(report));
    for (auto &t : w.textures)
        if (const auto it = made.textures.find(t.slot); it != made.textures.end())
        {
            t.dds = it->second;
            t.enabled = true;
        }
}
/* The Material tab starts from the converted shader set. */
void reshader_convert_open(State &s, ShaderDesigner &d, ShaderWorkspace &w, const ShaderJobView &v)
{
    const auto made = reshader_converted(v);
    if (made.shaderset.empty())
        throw Error("The conversion of " + v.id + " has no shader set. Convert it again, or see the log.");
    const auto &families = sd::library().families;
    const auto family = std::find_if(families.begin(), families.end(),
                                     [&](const auto &f) { return lower(f.material_type) == lower(made.type); });
    reshader_show_tab(w, ReShaderTab::Material);
    if (family != families.end())
        d.family = family->id;
    shader_designer_drop(s, {made.shaderset});
}

/* ---------------------------------------------------------------- job cards */
ImU32 reshader_job_color(const ShaderJobView &v)
{
    namespace look = reshader_look;
    return v.state == 2 ? look::rgb(0x23663f) : v.state == 3 ? look::rgb(0x8a3a10) : look::kInkDim;
}
void reshader_job_menu(ShaderWorkspace &w, int i)
{
    if (!ImGui::BeginPopupContextItem("job-menu"))
        return;
    const auto &v = w.views[i];
    const auto item = [&](const char *label, ShaderCmd cmd, bool enabled = true) {
        if (ImGui::MenuItem(label, nullptr, false, enabled))
        {
            w.cmd = cmd;
            w.cmdArg = i;
        }
    };
    if (v.state == 3 && !v.fix.empty())
        item(v.fix.c_str(), ShaderCmd::FixJob, !w.runPhase);
    item(v.state == 2 ? "Convert again" : "Convert", ShaderCmd::RunJob, !w.runPhase);
    item("Remove", ShaderCmd::RemoveJob, !w.runPhase);
    ImGui::EndPopup();
}
bool reshader_job_card(ShaderWorkspace &w, int i, ImVec2 a, ImVec2 b)
{
    namespace look = reshader_look;
    const float s = look::sc(), foot = 40 * s;
    const auto &v = w.views[i];
    ImGui::PushID(i);
    const bool hit = look::area("job", a, b), over = ImGui::IsItemHovered();
    RSR_TUT_TARGET_N("reshader.convert.job.", v.id.c_str());
    if (over)
    {
        const std::string tip = v.source + (v.profile.empty() ? "" : "\n" + v.profile) +
                                (v.reason.empty() ? "" : "\n" + v.reason);
        ImGui::SetTooltip("%s", tip.c_str());
    }
    reshader_job_menu(w, i);
    const ImVec2 mid{b.x, b.y - foot};
    look::shadow(a, b, 16 * s);
    look::fill(look::plate_shape(a, b, 16 * s), look::rgb(0x17191c));
    const bool picture = v.outputSurface.available || v.sourceSurface.available;
    if (picture)
    {
        const float side = mid.y - a.y - 6 * s, x = (a.x + b.x - side) * .5f;
        shader_preview_thumb(look::dl(), reshader_picture(w, v, v.outputSurface.available), {x, a.y + 3 * s},
                             {x + side, a.y + 3 * s + side});
    }
    else
        ui::draw_icon(look::dl(), v.state == 3 ? ui::Icon::Warning : ui::Icon::ReShader,
                      {(a.x + b.x) * .5f, (a.y + mid.y) * .5f}, 36 * s, v.state == 3 ? look::kGold : look::kSideDim);
    look::bone(look::plate_shape({a.x, mid.y}, b, 0), {a.x, mid.y}, b);
    const auto note = look::type(look::Face::Semi, 15);
    const float state = look::width(note, v.status);
    look::text(note, {b.x - 10 * s - state, mid.y}, foot, reshader_job_color(v), v.status);
    look::text_within(look::type(look::Face::Semi, 17), {a.x + 10 * s, mid.y}, foot, b.x - 20 * s - state, look::kInk, v.id);
    if (i == w.job || over)
        look::dl()->AddRect({a.x - 2 * s, a.y - 2 * s}, {b.x + 2 * s, b.y + 2 * s},
                            look::rgb(0xffffff, i == w.job ? 255 : 110), 0, 0, 3 * s);
    if (i == w.job && w.revealJob)
    {
        ImGui::SetScrollHereY();
        w.revealJob = false;
    }
    ImGui::PopID();
    return hit;
}
void reshader_job_bench(ShaderWorkspace &w, ImVec2 size)
{
    namespace look = reshader_look;
    const float s = look::sc(), gap = 14 * s;
    look::Panel colors(true);
    look::ground(size, true);
    ImGui::BeginChild("jobs", size, ImGuiChildFlags_AlwaysUseWindowPadding);
    look::heading("Materials to convert");
    const ImVec2 after = ImGui::GetCursorScreenPos();
    const float add = look::icon_text_width(ui::Icon::Plus, "Add materials", false);
    if (look::tool("add", ui::Icon::Plus, "Add materials",
                   {after.x + ImGui::GetContentRegionAvail().x - add, after.y - 44 * s}, look::kDark, add))
        w.cmd = ShaderCmd::AddJobs;
    RSR_TUT_TARGET("reshader.convert.add");
    ImGui::SetCursorScreenPos(after);
    ImGui::BeginChild("cards");
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const float room = ImGui::GetContentRegionAvail().x - 6 * s;
    const int columns = std::max(1, int((room + gap) / (240 * s + gap)));
    const float cw = std::min(272 * s, (room - gap * (columns - 1)) / columns), ch = 132 * s;
    const int count = int(w.views.size());
    int picked = -1;
    const auto at = [&](int i) {
        return ImVec2{o.x + 3 * s + (i % columns) * (cw + gap), o.y + 4 * s + (i / columns) * (ch + gap)};
    };
    ImGuiListClipper clipper;
    clipper.Begin(count / columns + 1, ch + gap);
    while (clipper.Step())
        for (int i = clipper.DisplayStart * columns; i < std::min(count + 1, clipper.DisplayEnd * columns); ++i)
        {
            const ImVec2 a = at(i), b{a.x + cw, a.y + ch};
            if (i < count)
            {
                if (reshader_job_card(w, i, a, b))
                    picked = i;
            }
            else
            {
                if (look::slot("drop", "Drop files here", a, b))
                    w.cmd = ShaderCmd::AddJobs;
                RSR_TUT_TARGET("reshader.convert.drop");
            }
        }
    clipper.End();
    look::advance(o, {room, float(count / columns + 1) * (ch + gap)});
    if (picked >= 0)
    {
        shader_select_job(w, picked);
        w.props = true;
    }
    ImGui::EndChild();
    ImGui::EndChild();
}

/* ---------------------------------------------------------------- the selected material (right) */
enum class ReShaderHandoff
{
    None,
    Use,
    Open
};
bool reshader_wide(const char *id, ui::Icon icon, const std::string &label, const reshader_look::Tone &tone, float h = 36)
{
    namespace look = reshader_look;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    const bool hit = look::tool(id, icon, label, p, tone, w, h);
    look::advance(p, {w, (h + 8) * look::sc()});
    return hit;
}
/* Every setting of a job and of the run, the plan and the log: the pages of the lane. */
void reshader_convert_options(State &s, ShaderWorkspace &w, const ShaderJobView *v)
{
    if (reshader_wide("back", ui::Icon::ChevronLeft, "Back to the result", reshader_look::kDark))
        w.convertOptions = false;
    RSR_TUT_TARGET("reshader.convert.back");
    const auto room = ImGui::GetContentRegionAvail();
    stage::pages_begin("options", &w.convertTab, {"Material", "List", "1 file", "Plan", "Log"}, room.x, room.y);
    switch (w.convertTab)
    {
    case 0:
        reshader_job_tab(s, w);
        break;
    case 1:
        reshader_packing_tab(s, w);
        break;
    case 2:
        reshader_single_tab(s, w);
        break;
    case 3:
        if (v)
            stage::plan("plan", reshader_plan(s, w, *v));
        else
            ImGui::TextWrapped("Select a material to see its conversion plan.");
        break;
    default:
        shader_log_tab(s, w);
    }
    stage::pages_end();
}
ReShaderHandoff reshader_convert_side(State &s, ShaderWorkspace &w, const ShaderJobView *v)
{
    namespace look = reshader_look;
    const float sc = look::sc(), foot = 52 * sc;
    auto out = ReShaderHandoff::None;
    ImGui::BeginChild("result", {0, std::max(foot, ImGui::GetContentRegionAvail().y - foot)});
    if (v)
    {
        look::ticket("Selected", v->status, reshader_card_number(w.job), v->id);
        look::heading("Result");
        ImGui::TextWrapped("%s", v->state == 2   ? "Works in Apex Season 3. Compare both spheres on the left."
                                 : v->state == 1 ? "Converting now."
                                 : v->state == 3 ? (v->reason.empty() ? v->status : v->reason).c_str()
                                                 : "Not converted yet.");
        if (!v->profile.empty())
            ImGui::TextDisabled("%s", v->profile.c_str());
        ImGui::Dummy({0, 6 * sc});
        if (v->state == 2)
        {
            if (reshader_wide("use", ui::Icon::ReDesign, "Use on a material", look::kOn, 44))
                out = ReShaderHandoff::Use;
            RSR_TUT_TARGET("reshader.convert.use");
            if (reshader_wide("open", ui::Icon::ReShader, "Open in Material", look::kDark))
                out = ReShaderHandoff::Open;
            RSR_TUT_TARGET("reshader.convert.open");
        }
        else if (v->state == 3 && !v->fix.empty())
        {
            ImGui::BeginDisabled(w.runPhase != 0);
            if (reshader_wide("fix", ui::Icon::None, v->fix, look::kOn, 44))
            {
                w.cmd = ShaderCmd::FixJob;
                w.cmdArg = w.job;
            }
            ImGui::EndDisabled();
        }
        ImGui::BeginDisabled(w.runPhase != 0);
        if (reshader_wide("again", ui::Icon::Play, v->state == 0 ? "Convert" : "Convert again", look::kDark))
        {
            w.cmd = ShaderCmd::RunJob;
            w.cmdArg = w.job;
        }
        RSR_TUT_TARGET("reshader.convert.again");
        if (reshader_wide("remove", ui::Icon::None, "Remove from the list", look::kDark))
        {
            w.cmd = ShaderCmd::RemoveJob;
            w.cmdArg = w.job;
        }
        ImGui::EndDisabled();
    }
    else
        ImGui::TextWrapped("Drop TF|2 materials or shader sets here, or add them from a file. Each one shows the original "
                           "beside the converted result.");
    look::heading("After converting");
    look::Panel dark(false);
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::PushStyleColor(ImGuiCol_Text, look::kSideText);
    look::check("Pack into RPAKs", &w.pack, p);
    RSR_TUT_TARGET("reshader.convert.pack");
    p.y += 40 * sc;
    ImGui::BeginDisabled(!w.pack);
    look::check("Validate", &w.verify, p);
    RSR_TUT_TARGET("reshader.convert.validate");
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Opens every packed RPAK again and reads its assets back");
    ImGui::PopStyleColor();
    p.y += 40 * sc;
    if (w.pack && pack_tool_seen(s).empty())
    {
        ImGui::SetCursorScreenPos(p);
        ImGui::TextWrapped("RePackage was not found. Set its path under More options, List.");
    }
    ImGui::EndChild();
    const ImVec2 q = ImGui::GetCursorScreenPos();
    const float right = q.x + ImGui::GetContentRegionAvail().x,
                folder = look::icon_text_width(ui::Icon::Folder, "Open folder", false),
                more = look::icon_text_width(ui::Icon::List, "More options", false);
    const std::string work = v ? v->work : std::string();
    ImGui::BeginDisabled(work.empty() && w.reportPath.empty());
    if (look::tool("folder", ui::Icon::Folder, "Open folder", {q.x, q.y + 8 * sc}, look::kDark, folder))
    {
        if (work.empty())
            w.cmd = ShaderCmd::OpenOutput;
        else
            shader_open(work + "/x", true);
    }
    ImGui::EndDisabled();
    RSR_TUT_TARGET("reshader.convert.folder");
    if (look::tool("more", ui::Icon::List, "More options", {right - more, q.y + 8 * sc}, look::kDark, more))
        w.convertOptions = true;
    RSR_TUT_TARGET("reshader.convert.more");
    return out;
}
ReShaderHandoff reshader_convert_body(State &s, ShaderWorkspace &w, ImVec2 size)
{
    namespace look = reshader_look;
    const auto &m = ui::met();
    const float split = 6 * m.scale, sc = look::sc();
    const ShaderJobView *v = w.job >= 0 && w.job < int(w.views.size()) ? &w.views[w.job] : nullptr;
    const auto panes = ui::pane_sides(ImGui::GetCursorScreenPos(), size, {},
                                      {w.props && !w.maximized ? "reshader.convert" : nullptr, 400 * m.scale,
                                       ui::pane_form_least()},
                                      m.label_w * 2, split);
    auto out = ReShaderHandoff::None;
    ImGui::BeginChild("convert-centre", {panes.rest, size.y}, ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {ImGui::GetStyle().ItemSpacing.x, 0});
    const float bench = w.maximized || !w.shelf ? 0 : std::min(size.y * .5f, 372 * sc);
    ImGui::BeginChild("compare", {panes.rest, size.y - bench}, ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    {
        const ImVec2 a = ImGui::GetWindowPos(), b{a.x + panes.rest, a.y + size.y - bench};
        const auto shown = reshader_crossing(w, v, true, true, a, b);
        const float edge = 12 * sc;
        if (shown.source)
            look::tag({a.x + edge, b.y - edge - 28 * sc}, "TF|2");
        if (shown.target)
            look::tag({b.x - edge - look::tag_width("Apex Season 3"), b.y - edge - 28 * sc}, "Apex Season 3");
        look::segments("shape", &w.mesh, {"Sphere", "Cube"}, {a.x + edge, a.y + edge});
        int flat = w.flat;
        if (look::segments("light", &flat, {"Studio", "Flat"},
                           {a.x + edge + look::segments_width({"Sphere", "Cube"}) + 10 * sc, a.y + edge}))
            w.flat = flat;
        RSR_TUT_TARGET_RECT("reshader.convert.compare", a, b);
    }
    ImGui::EndChild();
    if (bench > 0)
    {
        [[maybe_unused]] const ImVec2 p = ImGui::GetCursorScreenPos();
        reshader_job_bench(w, {panes.rest, bench});
        RSR_TUT_TARGET_RECT("reshader.convert.jobs", p, ImVec2(p.x + panes.rest, p.y + bench));
    }
    ImGui::PopStyleVar();
    ImGui::EndChild();
    if (panes.second > 0)
    {
        ImGui::SameLine(0, split);
        look::Panel colors(false);
        look::ground({panes.second, size.y}, false);
        ImGui::BeginChild("convert-side", {panes.second, size.y}, ImGuiChildFlags_AlwaysUseWindowPadding);
        if (w.convertOptions)
            reshader_convert_options(s, w, v);
        else
            out = reshader_convert_side(s, w, v);
        RSR_TUT_TARGET_WINDOW("reshader.convert.side");
        ImGui::EndChild();
    }
    return out;
}
ReShaderNote reshader_convert_note(State &s, ShaderWorkspace &w)
{
    namespace look = reshader_look;
    char run[64];
    if (w.runPhase)
        return {std::string(shader_run_text(s, w, run, sizeof run)), look::kAccent};
    for (const auto *error : {&s.error, &w.runError})
        if (!error->empty())
            return {error->substr(0, error->find('\n')), look::kRed};
    if (w.views.empty())
        return {"Drop TF|2 materials or shader sets to convert them", look::kSideDim};
    const int waiting = int(w.views.size()) - w.done - w.failed;
    std::string text;
    const auto add = [&](int count, const std::string &name) {
        if (count)
            text += (text.empty() ? "" : ", ") + std::to_string(count) + " " + name;
    };
    add(w.done, "done");
    add(w.failed, w.failed == 1 ? "needs attention" : "need attention");
    add(waiting, "not converted yet");
    return {text, w.failed ? look::kGold : look::kGreen};
}

/* ---------------------------------------------------------------- the start page */
/* The picture of the start page is a real design of the library, composed and drawn like the user's own. */
std::shared_ptr<const MaterialPreviewProgram> reshader_start_program()
{
    static ShaderDesigner hero;
    static const bool loaded = [] {
        try
        {
            return shader_design_load(hero, read(root() / "engine/res/designer/start_design.json")).empty();
        }
        catch (const std::exception &)
        {
            return false; // the page shows the plain material
        }
    }();
    if (loaded)
        shader_design_compose(hero);
    return hero.program;
}
void reshader_start(ShaderDesigner &d, ShaderWorkspace &w, ImVec2 size)
{
    namespace look = reshader_look;
    const float s = look::sc();
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const float left = std::min(784 * s, size.x * .5f), x = o.x + std::min(64 * s, left * .08f),
                w0 = left - 2 * (x - o.x);
    look::steel(o, {o.x + left, o.y + size.y});
    struct Way
    {
        const char *id, *title, *detail;
        ui::Icon icon;
        void (*go)(ShaderDesigner &, ShaderWorkspace &);
    };
    static constexpr Way ways[] = {
        {"game", "Start from a game material", "Pick any material and change it", ui::Icon::Folder,
         [](ShaderDesigner &design, ShaderWorkspace &) { design.pickMaterial = true; }},
        {"empty", "Start empty", "Add your own textures and effects", ui::Icon::Plus,
         [](ShaderDesigner &design, ShaderWorkspace &space) {
             reshader_show_tab(space, ReShaderTab::Material);
             shader_design_clear(design);
         }},
        {"convert", "Convert TF|2 shaders", "Make them work in Apex Season 3", ui::Icon::RePort,
         [](ShaderDesigner &, ShaderWorkspace &space) { reshader_show_tab(space, ReShaderTab::Convert); }},
        {"open", "Open a saved shader", "Carry on with a shader design", ui::Icon::File,
         [](ShaderDesigner &design, ShaderWorkspace &) { design.cmd = ShaderDesignCmd::Open; }}};
    const auto title = look::type(look::Face::Saira, 38), lead = look::type(look::Face::Body, 19),
               wayTitle = look::type(look::Face::Saira, 24), wayDetail = look::type(look::Face::Body, 17);
    const auto titleLines = look::wrap(title, "Make a surface look the way you want", w0),
               leadLines = look::wrap(lead, "Add effects, move sliders and watch it change on a real material.", w0);
    std::vector<std::vector<std::string>> names, details;
    const float gap = 12 * s, head = 52 * s * float(titleLines.size()) + 30 * s * float(leadLines.size()) + 30 * s;
    float all = head - gap;
    const auto way_height = [&](size_t i) {
        return std::max(88 * s, 28 * s + 34 * s * float(names[i].size()) + 26 * s * float(details[i].size()));
    };
    for (size_t i = 0; i < std::size(ways); ++i)
    {
        names.push_back(look::wrap(wayTitle, ways[i].title, w0 - 104 * s));
        details.push_back(look::wrap(wayDetail, ways[i].detail, w0 - 104 * s));
        all += way_height(i) + gap;
    }
    const float top = std::max(16 * s, (size.y - all) * .5f);
    float y = o.y + top;
    for (size_t i = 0; i < titleLines.size(); ++i)
        for (const auto &[off, ink] : {std::pair{2 * s, look::rgb(0x000000, 120)}, std::pair{0.f, look::kWhite}})
            look::text(title, {x, y + 52 * s * float(i) + off}, 52 * s, ink, titleLines[i]);
    for (size_t i = 0; i < leadLines.size(); ++i)
        look::text(lead, {x, y + 52 * s * float(titleLines.size()) + 2 * s + 30 * s * float(i)}, 30 * s, look::kSteelText,
                   leadLines[i]);
    y += head;
    for (size_t i = 0; i < std::size(ways); ++i)
    {
        const auto &way = ways[i];
        const float rowH = way_height(i);
        const ImVec2 a{x, y}, b{x + w0, y + rowH};
        const bool hit = look::area(way.id, a, b), over = ImGui::IsItemHovered(), first = i == 0;
        RSR_TUT_TARGET_N("reshader.start.", way.id);
        const auto shape = look::plate_shape(a, b, 18 * s);
        look::shadow(a, b, 18 * s);
        if (first)
            look::fill(shape, over ? look::kAccentHover : look::kAccent);
        else
        {
            look::bone(shape, a, b);
            if (over)
                look::fill(shape, look::rgb(0xffffff, 60));
        }
        const ImU32 ink = first ? look::kAccentInk : look::kInk;
        ui::draw_icon(look::dl(), way.icon, {a.x + 43 * s, (a.y + b.y) * .5f}, 30 * s, ink);
        float line = a.y + 14 * s;
        for (const auto &text : names[i])
            look::text(wayTitle, {a.x + 84 * s, line}, 34 * s, ink, text), line += 34 * s;
        for (const auto &text : details[i])
            look::text(wayDetail, {a.x + 84 * s, line - s}, 26 * s, first ? look::kAccentInk : look::kInkDim, text), line += 26 * s;
        y += rowH + gap;
        if (hit)
            way.go(d, w);
    }
    const ImVec2 at{o.x + left, o.y}, room{size.x - left, size.y};
    ImGui::SetCursorScreenPos(at);
    const ImRect bb = shader_stage("start-stage", w, room);
    reshader_backdrop(bb);
    ImGui::SetCursorScreenPos(at);
    MaterialPreviewRequest req;
    req.shape = MaterialPreviewShape::Sphere;
    req.program = reshader_start_program();
    req.full_mips = true;
    shader_live_view("start-preview", req, w.orbit, w.light, room, false);
    ImGui::SetCursorScreenPos({o.x, o.y + size.y});
    ImGui::Dummy({0, 0});
}

/* ---------------------------------------------------------------- the page */
void shader_designer_ui(State &s)
{
    auto &w = shader_workspace();
    auto &d = shader_designer();
    w.previewPending = false; // set again this frame by the live preview while its surface is still loading
    const int tool = catalog_tool_index(s, "shader-design");
    if (tool >= 0)
        s.tool = tool;
    s.action = 0;
    shader_designer_register_palette();
    shader_register_palette();
    ui::palette::set_context(w.convert ? "reshader" : "reshader-design");
    if (w.convert)
    {
        ReShaderLaneScope lane(s);
        shader_lane_work(s, w);
    }
    else
        shader_sync_log(s, w);
    reshader_material_work(s, d, w);
    shader_design_tutorial(s, d, w);
    ImGui::PushID("reshader-design");
    const bool starting = !w.convert && reshader_starting(w, d);
    if (w.convert)
    {
        ReShaderLaneScope lane(s);
        shader_keys(w, false);
    }
    else if (!starting)
        shader_keys(w, true);
    if (rsr::keys::pressed("reshader.maximize"))
        w.maximized = !w.maximized;
    reshader_material_keys(d, w.convert);
    const auto tab = reshader_tab(s, w);
    const auto &m = ui::met();
    ui::HeaderTail tail{};
    const std::string all = "Convert all " + std::to_string(w.views.size());
    if (tab == ReShaderTab::Convert)
    {
        tail.primary_label = w.views.empty() ? "Convert all" : all.c_str();
        tail.primary_icon = ui::Icon::Play;
        tail.primary_enabled = !w.views.empty() && !w.runPhase;
        tail.primary_tooltip = w.runPhase        ? "A conversion is running"
                               : w.views.empty() ? "Add a material first"
                                                 : "Convert every material of the list (Ctrl Enter)";
    }
    else if (!starting)
    {
        const bool busy = d.useWhenBuilt && d.jobActive;
        tail.secondary_label = "Save";
        tail.secondary_enabled = !d.family.empty();
        tail.secondary_tooltip = "Save the shader design (Ctrl S)";
        tail.primary_label = "Use on a material";
        tail.primary_icon = ui::Icon::ReDesign;
        tail.primary_enabled = !d.layers.empty() && !busy;
        tail.primary_tooltip = d.layers.empty()          ? "Add an effect first"
                               : busy                    ? "Compiling for the game, then ReDesign opens"
                               : d.referenceJson.empty() ? "Pick the game material it is built on, then ReDesign opens with it"
                                                         : "Open ReDesign with this shader";
    }
    const int used = reshader_page_header(d, w, tab, tail, starting);
    if (used & ui::HeaderPrimaryClicked)
    {
        if (tab == ReShaderTab::Convert)
            w.cmd = ShaderCmd::RunAll;
        else
            reshader_use(d);
    }
    if (used & ui::HeaderSecondaryClicked)
        d.cmd = ShaderDesignCmd::Save;
    const float statusH = m.chip_h + m.space_xs;
    const ImVec2 start = ImGui::GetCursorPos(), avail = ImGui::GetContentRegionAvail(),
                 size{avail.x, std::max(m.row_h * 4, avail.y - statusH)};
    auto handoff = ReShaderHandoff::None;
    ReShaderNote note{"Ready"};
    if (tab == ReShaderTab::Convert)
    {
        ReShaderLaneScope lane(s);
        handoff = reshader_convert_body(s, w, size);
        note = reshader_convert_note(s, w);
    }
    else if (starting)
        reshader_start(d, w, size);
    else
        reshader_material_body(d, w, size);
    if (tab == ReShaderTab::Material)
    {
        if (!s.error.empty())
            note = {s.error.substr(0, s.error.find('\n')), reshader_look::kRed};
        else if (!starting)
            note = reshader_material_note(d);
    }
    reshader_material_picker(d);
    ImGui::SetCursorPos({start.x, start.y + size.y});
    reshader_status(note, statusH);
    ImGui::PopID();
    if (handoff != ReShaderHandoff::None && w.job >= 0 && w.job < int(w.views.size()))
        try
        {
            const auto job = w.views[w.job];
            if (handoff == ReShaderHandoff::Use)
                reshader_convert_use(s, w, job);
            else
                reshader_convert_open(s, d, w, job);
        }
        catch (const std::exception &e)
        {
            s.error = e.what();
        }
    shader_apply_pending(s, w);
}
