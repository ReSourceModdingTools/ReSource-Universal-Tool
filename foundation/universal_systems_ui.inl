// Systems guidance is keyed by catalog IDs. The catalog owns fields, defaults and commands.
namespace systems
{
using ui::Icon;
struct Guide
{
    std::string title, description, verb, output, note, check;
};
const std::map<std::string, Guide> guides = {
    {"menu-lighting/run",
     {"Convert menu lighting", "Move the lighting of a TF|2 menu scene to a Season 3 map. Both files must be BSP maps.",
      "Convert lighting", "The map lighting files and menu-lighting-report.json",
      "Use the result as the lighting files of your menu mod.",
      "menu-lighting-report.json lists how many spotlights were moved."}},
    {"runtime-diagnostics/build",
     {"Build runtime plugins",
      "Compile the plugins that measure graphics (RSGD) and the processor (RSCPUD), or the one that raises engine "
      "limits.",
      "Build plugins", "The plugin DLLs and build.log", "Nothing is installed yet. The next step does that.",
      "If a build fails, build.log says why."}},
    {"runtime-diagnostics/install",
     {"Install runtime plugins",
      "Copy the built plugins into the game. The plugin that raises engine limits works only with Season 3.",
      "Install plugins", "The plugins in the game folder", "Close the game first. The plugins load at the next start.",
      "Runtime status shows whether the game has the plugins you built."}},
    {"runtime-diagnostics/inspect",
     {"Inspect a capture", "See what a capture holds and whether all of it can be read.", "Inspect capture",
      "A count of the measurements in each file", "This only reads the folder.",
      "A few broken lines are normal when the game closed while it was writing."}},
    {"runtime-diagnostics/report",
     {"Create a capture report", "Turn a capture into a page you can read in a web browser.", "Create report",
      "rut-report.html for a graphics capture, report.html for a processor capture",
      "The report is saved in the capture folder.", "Open the .html file in a web browser."}},
    {"runtime-diagnostics/settings",
     {"Capture settings",
      "Leave Changes empty to read the settings. To change one, write its name, = and a whole number, 1 per line.",
      "Read settings", "The settings of the plugin", "Changes apply when the game starts the next time.",
      "In the game, F9 opens the live settings."}},
    {"runtime-diagnostics/status",
     {"Check runtime plugin status",
      "See which plugins the game has, and whether they are the ones RUT built.", "Check status",
      "For each plugin: installed or not, and the same as the built one or not",
      "This only reads files. It cannot tell what a running game has loaded.",
      "If a plugin differs from the built one, install it again to update it."}},
    {"runtime-diagnostics/sdk-accessor",
     {"Check the SDK accessor",
      "For people who build the SDK: check pakparse.cpp for a known mistake. For a corrected copy, "
      "fill in Save to under Advanced options.",
      "Check source", "Whether the file has the mistake", "The SDK source is never changed.",
      "Compare the corrected copy with your file before you use it."}},
    {"runtime-diagnostics/configure",
     {"Set up the build tools",
      "Tell RUT where the SDK source, the compiler and the Windows SDK are. Once is enough.", "Save paths",
      "The saved paths", "The build step uses these paths.", "The paths are kept in tool-settings.json."}},
    {"particles/inspect",
     {"Read particle files", "Read PCF files, or every PCF file in a folder. This is step 1 of 3.", "Read files",
      "1 JSON file with the particle systems", "The PCF files are not changed.",
      "Files that could not be read are listed in it under failures."}},
    {"particles/convert",
     {"Convert to Season 3 effects", "Convert the particle systems that step 1 found. Leave Effects empty for all.",
      "Convert effects", "1 JSON file with the converted effects",
      "Effects that Season 3 cannot show are left out and listed with the reason.",
      "Effects that were left out are listed in it under blockedEffects."}},
    {"particles/pack",
     {"Pack the effects", "Write the converted effects into an RPAK. ReIgnite can open and edit it.", "Pack effects",
      "1 RPAK with its reports", "Materials and models are not included.", "Open the RPAK in ReIgnite."}},
    {"particles/dependencies",
     {"List what the effects need", "List the materials, models and other effects that converted effects use.",
      "List dependencies", "1 JSON file", "It reads the file that Convert effects wrote.",
      "Anything that is missing is listed in it under issues."}},
    {"particles/census",
     {"Check what can be converted", "Try every particle system without writing effects.", "Check effects",
      "1 JSON file with counts and reasons", "It reads the file that Read files wrote.",
      "The file says why an effect cannot be converted."}},
    {"particles/validate",
     {"Check an effect package", "Compare an RPAK with the JSON file that it was packed from.", "Check package",
      "1 JSON report", "The RPAK is not changed.", "The file has 1 result for each package."}},
    {"source-bloom/build",
     {"Build a bloom shader with both looks",
      "Combine the bloom shader of 2 games. A ConVar then chooses which look the game uses.", "Build shader",
      "shaders\\fxc\\downsample_bloom_ps50.vcs and its 2 .vcssubfile files",
      "Keep the 2 .vcssubfile files beside the .vcs file.",
      "In the game, mat_bloom_streak_cutoff_exposure_adapt -1 turns the source look on."}},
};
const std::map<std::string, std::string> labels = {
    {"game_root", "Game folder"},
    {"package", "Built package"},
    {"asset_bundle", "Converted assets"},
    {"lighting_bundle", "Lighting bundle"},
    {"output", "Save to"},
    {"out", "Output folder"},
    {"sdk_source", "SDK source folder"},
    {"msvc_root", "MSVC folder"},
    {"windows_sdk_root", "Windows SDK folder"},
    {"windows_sdk_version", "Windows SDK version"},
    {"source_map", "TF|2 frontend BSP"},
    {"target_map", "Apex Season 3 BSP"},
    {"values", "Changes"},
    {"model_root", "Original model folders"},
    {"source_vcs", "Source bloom VCS"},
    {"target_vcs", "Target bloom VCS"},
    {"palette_guid", "Palette GUID"},
    {"source_guid", "Source GUID"},
    {"apply", "Apply in place"},
    {"layers", "Layer count"},
    {"request", "Project JSON"},
    {"particles/inspect/input", "PCF files or folders"},
    {"particles/inspect/out", "Save JSON file as"},
    {"particles/convert/manifest", "JSON file from Read files"},
    {"particles/convert/out", "Save JSON file as"},
    {"particles/convert/system", "Effects"},
    {"particles/pack/manifest", "JSON file from Convert effects"},
    {"particles/pack/out", "Save RPAK as"},
    {"particles/dependencies/manifest", "JSON file from Convert effects"},
    {"particles/dependencies/out", "Save JSON file as"},
    {"particles/census/manifest", "JSON file from Read files"},
    {"particles/census/out", "Save JSON file as"},
    {"particles/validate/rpak", "RPAK"},
    {"particles/validate/expected_manifest", "JSON file from Convert effects"},
    {"particles/validate/out", "Save JSON file as"},
};
// A field of 1 action, else a field of this name in any action, else the name in the catalog.
std::string field_title(const std::string &id, const V &f)
{
    const auto k = str(f, "key");
    if (auto it = labels.find(id + "/" + k); it != labels.end())
        return it->second;
    auto it = labels.find(k);
    return it != labels.end() ? it->second : str(f, "label");
}

struct Task
{
    Icon icon;
    const char *name, *hint, *tool, *start;
    std::vector<std::string> steps;
};
const Task tasks[] = {
    {Icon::Wave,
     "Runtime status",
     "See which measuring plugins a game has",
     "runtime-diagnostics",
     "status",
     {"status", "settings"}},
    {Icon::Gear,
     "Runtime plugins",
     "Build and install plugins that measure the game or raise engine limits",
     "runtime-diagnostics",
     "build",
     {"configure", "build", "install"}},
    {Icon::File,
     "Capture reports",
     "Read what the plugins measured",
     "runtime-diagnostics",
     "inspect",
     {"inspect", "report"}},
    {Icon::ReIgnite,
     "Particle effects",
     "Convert PCF files and pack them",
     "particles",
     "inspect",
     {"inspect", "convert", "pack"}},
};
struct Action
{
    int tool = -1, index = -1;
    bool valid() const { return index >= 0; }
};
Action find(State &s, const std::string &tool, const std::string &op)
{
    auto &groups = s.catalog["tools"];
    for (int i = 0; i < int(groups.Size()); ++i)
        if (flag(groups[i], "game_system") && str(groups[i], "id") == tool)
        {
            auto &ops = groups[i]["actions"];
            for (int j = 0; j < int(ops.Size()); ++j)
                if (str(ops[j], "id") == op)
                    return {i, j};
        }
    return {};
}
std::string caption(const V &a)
{
    return field_is(a, "id", "sdk-accessor") ? "Check the SDK accessor" : action_name(a);
}
State::SystemsRun snapshot(State &s, int tool, int index)
{
    auto &group = s.catalog["tools"][tool];
    auto &a = group["actions"][index];
    State::SystemsRun run{str(group, "id") + "/" + str(a, "id"), s.extra};
    for (auto &f : a["fields"].GetArray())
    {
        auto k = str(f, "key");
        auto it = s.values.find(run.id + "/" + k);
        run.fields[k] = it == s.values.end() ? field_default(f) : it->second;
    }
    return run;
}
std::map<std::string, std::string> origins;
void event(State &s, int code)
{
    SYSTEMTIME now{};
    GetLocalTime(&now);
    char stamp[16];
    std::snprintf(stamp, sizeof stamp, "%02d:%02d:%02d", now.wHour, now.wMinute, now.wSecond);
    const std::string message = code == -1  ? "Started"
                                : code == 0 ? "Completed"
                                            : "Failed. The reason is in the lines below";
    s.systemsEvents.push_back({stamp, s.activeSystem->id, message, code});
    if (s.systemsEvents.size() > 256)
        s.systemsEvents.pop_front();
}
void finished(State &s)
{
    event(s, s.result.load());
    // Called after join, before the next job starts. Never read the current selection here.
    auto r = std::move(*s.activeSystem);
    s.activeSystem.reset();
    int code = s.result.load();
    s.systemResults[r.id] = {r, code};
    if (code || !r.extra.empty())
        return;
    auto pass = [&](std::string dest, std::string key, std::string v, std::string origin) {
        auto path = dest + "/" + key;
        if (origins.contains(path) && origins.at(path).empty())
            return;
        if (!origins.contains(path) && s.values.contains(path) && !s.values.at(path).empty())
        {
            const auto action = find(s, dest.substr(0, dest.find('/')), dest.substr(dest.find('/') + 1));
            if (!action.valid())
                return;
            for (auto &field : s.catalog["tools"][action.tool]["actions"][action.index]["fields"].GetArray())
                if (str(field, "key") == key && s.values.at(path) != field_default(field))
                    return;
        }
        s.values[path] = v;
        origins[path] = origin;
    };
    if (r.id == "runtime-diagnostics/status")
        for (auto k : {"game", "game_root"})
            pass("runtime-diagnostics/settings", k, r.fields[k], "From Runtime status");
    if (r.id == "runtime-diagnostics/configure")
        for (auto &[k, v] : r.fields)
            if (!v.empty())
                pass("runtime-diagnostics/build", k, v, "From Configure");
    if (r.id == "runtime-diagnostics/build")
    {
        pass("runtime-diagnostics/install", "build_dir", r.fields["out"], "From Build");
        pass("runtime-diagnostics/install", "component", r.fields["component"], "From Build");
    }
    if (r.id == "runtime-diagnostics/inspect")
        pass("runtime-diagnostics/report", "capture", r.fields["capture"], "From Inspect");
}
fs::path absolute_path(const std::string &v)
{
    return v.empty() ? fs::path{} : root() / path_utf8(v);
}
/* Walks up from start to the first folder holding one of the module's game executables (module_game_executables). */
bool detect_at(State &s, const std::string &id, fs::path start)
{
    const auto k = id + "/game_root", g = id + "/game";
    // Read the effective game without inserting an empty value, which would hide the catalog default.
    std::string game;
    if (const auto it = s.values.find(g); it != s.values.end())
        game = it->second;
    else if (const auto slash = id.find('/'); slash != std::string::npos)
        if (const auto action = find(s, id.substr(0, slash), id.substr(slash + 1)); action.valid())
            for (auto &f : s.catalog["tools"][action.tool]["actions"][action.index]["fields"].GetArray())
                if (str(f, "key") == "game")
                    game = field_default(f);
    std::error_code ec;
    const auto candidates = module_game_executables(id.substr(0, id.find('/')));
    for (auto p = start; !p.empty() && p != p.parent_path(); p = p.parent_path())
    {
        for (const auto &candidate : candidates)
        {
            if (!candidate.game.empty() && !game.empty() && game != candidate.game)
                continue;
            if (!fs::is_regular_file(p / path_utf8(candidate.executable), ec))
                continue;
            s.values[k] = path_text(p, false);
            origins[k] = "Detected";
            if (!candidate.game.empty())
                s.values[g] = candidate.game;
            return true;
        }
    }
    return false;
}
void detect(State &s, const std::string &id)
{
    if (s.values.contains(id + "/game_root"))
        return;
    auto dep = s.deps.find("gamePaks");
    if (dep == s.deps.end() || dep->second.empty())
        return;
    detect_at(s, id, absolute_path(dep->second));
}
std::string missing(const V &a, const State::SystemsRun &r)
{
    for (auto &f : a["fields"].GetArray())
        if (flag(f, "required") && r.fields.at(str(f, "key")).find_first_not_of(" \n\r\t") == std::string::npos)
            return "Fill in " + field_title(r.id, f) + " first";
    if (r.fields.contains("game") && r.fields.contains("component"))
    {
        auto *game = game_profile(r.fields.at("game"));
        const auto &c = r.fields.at("component");
        if (game && !game->components.empty() && !c.empty() &&
            std::find(game->components.begin(), game->components.end(), c) == game->components.end())
        {
            std::string list;
            for (const auto &x : game->components)
            {
                if (!list.empty())
                    list += ", ";
                auto l = profile_choice_label(x);
                list += l.empty() ? x : l;
            }
            return "This does not work with " + game->label + ". Choose " + list;
        }
    }
    return {};
}
std::string command(State &s)
{
    std::string cmd;
    for (auto &arg : arguments(s))
    {
        if (!cmd.empty())
            cmd += ' ';
        cmd += arg.empty() || arg.find_first_of(" \t\"") != std::string::npos
                   ? path_text(fs::path(quote(wide(arg))), false)
                   : arg;
    }
    return cmd;
}
void text(const std::string &line, ImU32 color = 0)
{
    if (color)
        ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(line.c_str());
    ImGui::PopTextWrapPos();
    if (color)
        ImGui::PopStyleColor();
}
void heading(const std::string &line)
{
    ui::push_font_semibold();
    text(line);
    ui::pop_font();
}
void secondary_text(const std::string &line)
{
    ui::push_font_small();
    text(line, ui::tok().dim);
    ui::pop_font();
}
void gap(float h)
{
    ImGui::Dummy({0, h * ui::met().scale});
}
void pane(const char *name, float w, float h, float x, float y, ImU32 bg)
{
    float z = ui::met().scale;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, bg);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {x * z, y * z});
    ImGui::BeginChild(name, {w, h}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}
void field(State &s, const V &f, const std::string &id)
{
    auto &t = ui::tok();
    float z = ui::met().scale;
    auto k = str(f, "key"), path = key(s, f);
    auto &v = value(s, f);
    bool many = flag(f, "multiple"), required = flag(f, "required");
    auto title = field_title(id, f);
    auto note = !v.empty() && origins.contains(path) && !origins[path].empty() ? origins[path]
                : many                                                         ? "One per line"
                : required                                                     ? ""
                                                                               : "Optional";
    ImGui::PushID(k.c_str());
    auto before = v;
    auto top = ImGui::GetCursorPosX(), width = ImGui::GetContentRegionAvail().x;
    heading(title);
    tip(field_text(f, "help"));
    ui::push_font_small();
    float nw = ImGui::CalcTextSize(note.c_str()).x;
    if (nw && nw + ImGui::GetItemRectSize().x + 8 * z < width)
    {
        ImGui::SameLine(top + width - nw);
        text(note, t.dim);
    }
    ui::pop_font();
    gap(6);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {12 * z, 10 * z});
    ImGui::PushStyleColor(ImGuiCol_FrameBg, t.bg);
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (field_is(f, "kind", "boolean"))
    {
        bool on = v == "true";
        bool toggled = ImGui::Checkbox("Enabled", &on);
        toggled |= RSR_TUT_BOOL_N("systems.check.", k, &on);
        if (toggled)
            v = on ? "true" : "false";
    }
    else if (f.HasMember("choices") && !f["choices"].Empty())
    {
        auto label = [&](std::string c) {
            return choice_name(f, c);
        };
        const auto at = ImGui::GetCursorScreenPos();
        RSR_TUT_TARGET_RECT_N("systems.choice.", k, at, (ImVec2{at.x + width, at.y + ImGui::GetFrameHeight()}));
        if (ImGui::BeginCombo("##choice",
                              v.empty() ? (required ? "Select an option" : "Use default") : label(v).c_str()))
        {
            if (ImGui::Selectable("Use default", v.empty()))
                v.clear();
            for (auto &c : f["choices"].GetArray())
                if (ImGui::Selectable(label(c.GetString()).c_str(), v == c.GetString()))
                    v = c.GetString();
            ImGui::EndCombo();
        }
    }
    else
    {
        ui::push_font_mono();
        auto p = ImGui::GetCursorScreenPos();
        float h = many ? 72 * z : 40 * z;
        auto d = ImGui::GetWindowDrawList();
        d->AddRectFilled(p, {p.x + width, p.y + h}, t.bg, 6 * z);
        d->AddRect(p, {p.x + width, p.y + h}, t.line, 6 * z);
        if (k == "game_root")
        {
            d->AddRect({p.x + 12 * z, p.y + 13 * z}, {p.x + 28 * z, p.y + 23 * z}, t.dim, 1 * z);
            d->AddLine({p.x + 20 * z, p.y + 23 * z}, {p.x + 20 * z, p.y + 27 * z}, t.dim);
            d->AddLine({p.x + 16 * z, p.y + 27 * z}, {p.x + 24 * z, p.y + 27 * z}, t.dim);
        }
        else
            ui::draw_icon(d, Icon::Folder, {p.x + 20 * z, p.y + 20 * z}, 17 * z, t.dim);
        ImGui::SetCursorPosX(top + 30 * z);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
        ImGui::SetNextItemWidth(width - 75 * z);
        if (many)
            ImGui::InputTextMultiline("##edit", &v, {width - 75 * z, h});
        else
            ImGui::InputTextWithHint("##edit", required ? ("Enter " + lower(title)).c_str() : "Use default", &v);
        RSR_TUT_STRING_N("systems.field.", k, &v);
        tip(v.c_str());
        ImGui::PopStyleVar();
        ui::pop_font();
        ImGui::SameLine(top + width - 39 * z);
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4 * z);
        const bool browse = ui::icon_button("browse", Icon::Edit, "Choose a file or folder, or clear the box");
        RSR_TUT_TARGET_N("systems.browse.", k);
        if (browse)
            ImGui::OpenPopup("picker");
        if (ImGui::BeginPopup("picker"))
        {
            for (int i = 0; i < 3; i++)
                if (ImGui::MenuItem(i == 0 ? "Choose file..." : i == 1 ? "Choose folder..." : "Save as..."))
                {
                    auto file = pick(i == 1, i == 2);
                    if (!file.empty())
                        v = many && !v.empty() ? v + "\n" + file : file;
                }
            if (ImGui::MenuItem("Clear"))
                v.clear();
            ImGui::EndPopup();
        }
    }
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    if (before != v)
    {
        origins[path] = "";
        if (k == "game")
        {
            if (s.values[id + "/game_root"].empty() ||
                (origins.contains(id + "/game_root") && origins.at(id + "/game_root") == "Detected"))
            {
                origins.erase(id + "/game_root");
                s.values.erase(id + "/game_root");
            }
            if (auto *game = game_profile(v); game && !game->components.empty() && s.values.contains(id + "/component"))
            {
                auto &component = s.values[id + "/component"];
                if (!component.empty() &&
                    std::find(game->components.begin(), game->components.end(), component) == game->components.end())
                    component = game->components.front();
            }
            detect(s, id);
        }
    }
    ImGui::PopID();
    gap(14);
}

void links(State &s, int tool, Action &next)
{
    auto &ops = s.catalog["tools"][tool]["actions"];
    float end = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    ImGui::PushID(tool);
    for (int j = 0; j < int(ops.Size()); ++j)
    {
        auto title = caption(ops[j]);
        float w = ImGui::CalcTextSize(title.c_str()).x + 28 * ui::met().scale;
        if (j && ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + w + 8 * ui::met().scale < end)
            ImGui::SameLine(0, 8 * ui::met().scale);
        ImGui::PushID(j);
        ImGui::PushStyleColor(ImGuiCol_Button,
                              s.tool == tool && s.action == j ? ui::tok().accent_soft : ui::tok().raised);
        if (ImGui::Button(title.c_str(), {w, ui::met().button_h}))
            next = {tool, j};
        if (ui::tutorial::g_live)
            RSR_TUT_CONTROL_N("systems.action.", str(s.catalog["tools"][tool], "id") + "/" + str(ops[j], "id"));
        tip(field_text(ops[j], "description"));
        ImGui::PopStyleColor();
        ImGui::PopID();
    }
    ImGui::PopID();
}
void item(Icon icon, const std::string &line, const std::string &detail = {})
{
    if (line.empty())
        return;
    gap(12);
    ui::icon(icon, ui::tok().dim);
    ImGui::SameLine(0, 10 * ui::met().scale);
    ImGui::BeginGroup();
    ui::push_font_mono();
    text(line);
    ui::pop_font();
    if (!detail.empty())
    {
        gap(4);
        secondary_text(detail);
    }
    ImGui::EndGroup();
}
void divider()
{
    gap(18);
    ImGui::Separator();
    gap(16);
}
/* Folder probes and the package listing run on a worker thread; the page draws the last finished snapshot. */
struct SystemsListing
{
    fs::path folder;
    bool folderIsDir = false;
    std::vector<std::pair<std::string, bool>> entries;
    std::string count;
};
using SystemsListingKey = std::tuple<fs::path, bool, fs::path>;
SystemsListing systems_listing(const SystemsListingKey &key)
{
    const auto &[raw, resolve, dir] = key;
    SystemsListing out;
    out.folder = raw;
    std::error_code ec;
    if (resolve && fs::is_regular_file(out.folder, ec))
        out.folder = out.folder.parent_path();
    out.folderIsDir = resolve && fs::is_directory(out.folder, ec);
    if (dir.empty())
        return out;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        out.entries.emplace_back(path_text(it->path().filename(), false), it->is_directory(ec));
    if (ec)
        out.count = ec.message();
    return out;
}
void output(State &s, const Guide &guide, State::SystemsRun r, bool complete, Action &next)
{
    auto &v = r.fields;
    bool runtime = r.id == "runtime-diagnostics/install";
    std::string dest;
    for (auto k : {"output", "out", "output_dir", "game_root", "capture", "sdk_source"})
        if (!v[k].empty())
        {
            dest = v[k];
            break;
        }
    fs::path dir;
    if (runtime)
    {
        dir = absolute_path(v["build_dir"]);
        if (dir.empty())
            dir = root() / "foundation/runtime_diagnostics/build";
    }
    const SystemsListingKey key{absolute_path(dest), runtime || complete, dir};
    static rsr::ui::BackgroundLoad<SystemsListingKey, SystemsListing> listing;
    static SystemsListingKey shownKey;
    static SystemsListing shown;
    static double refresh = 0;
    if (auto done = listing.take(); done && done->value)
    {
        shownKey = std::move(done->key);
        shown = std::move(*done->value);
    }
    if (!listing.busy() && (shownKey != key || ImGui::GetTime() >= refresh))
    {
        refresh = ImGui::GetTime() + 2;
        listing.start(key, systems_listing);
    }
    const SystemsListing pending{std::get<0>(key)};
    const auto &cache = shownKey == key ? shown : pending;
    const auto &folder = cache.folder;
    heading(complete ? "Result" : "Expected result");
    if (cache.folderIsDir)
    {
        if (ImGui::GetContentRegionAvail().x > 320 * ui::met().scale)
            ImGui::SameLine(ImGui::GetWindowWidth() - 160 * ui::met().scale);
        if (ui::link_button("Open folder", Icon::Folder))
            ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
    divider();
    if (runtime)
    {
        heading("Files to install");
        if (dir.empty())
            secondary_text("Build the plugins first, or choose a folder with built plugins.");
        else
        {
            heading(path_text(dir.filename(), false));
            secondary_text(cache.count);
            for (auto &[name, isDir] : cache.entries)
                item(isDir ? Icon::Folder : Icon::File, name);
        }
        divider();
        heading(complete ? "Installed in" : "Install to");
        secondary_text(v["game_root"]);
        if (auto *game = game_profile(v["game"]); game && !game->pluginDir.empty())
        {
            auto pluginDir = game->pluginDir;
            std::replace(pluginDir.begin(), pluginDir.end(), '/', '\\');
            item(Icon::Folder, pluginDir);
        }
        else
            secondary_text("Choose a game.");
        divider();
        ui::icon(Icon::Shield, ui::tok().ok);
        ImGui::SameLine();
        heading("Automatic backup");
        gap(6);
        secondary_text("Files that are replaced are kept in this folder of the game");
        item(Icon::Folder, "platform\\runtime-diagnostics-backups");
    }
    else
    {
        heading(caption(s.catalog["tools"][s.tool]["actions"][s.action]));
        item(Icon::File, guide.output);
        item(Icon::Folder, dest);
        rsr::ui::help_tooltip(guide.check.c_str());
        divider();
        heading("Related actions");
        gap(12);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ui::met().space_s, ui::met().space_s));
        links(s, s.tool, next);
        ImGui::PopStyleVar();
    }
}
void steps(State &s, const std::vector<Action> &flow, Action &next)
{
    auto &t = ui::tok();
    float z = ui::met().scale;
    auto width = ImGui::GetContentRegionAvail().x / flow.size();
    bool stack = width < 164 * z;
    if (stack)
        width = ImGui::GetContentRegionAvail().x;
    int number = 0;
    for (auto op : flow)
    {
        if (number && !stack)
            ImGui::SameLine(0, 0);
        auto r = snapshot(s, op.tool, op.index);
        auto &a = s.catalog["tools"][op.tool]["actions"][op.index];
        auto result = s.systemResults.find(r.id);
        bool selected = op.index == s.action, done = result != s.systemResults.end() && result->second.first == r;
        bool running = s.activeSystem && *s.activeSystem == r;
        bool queued =
            std::any_of(s.queue.begin(), s.queue.end(), [&](auto &job) { return job.system && *job.system == r; });
        bool failed = done && result->second.second != 0;
        auto status = running    ? "Running"
                      : queued   ? "Queued"
                      : done     ? (failed ? "Failed" : "Complete")
                      : selected ? (missing(a, r).empty() ? "Ready" : "Fill in the boxes")
                      : field_is(a, "id", "configure") || field_is(a, "id", "settings") ? "Optional"
                                                                                        : "Not run yet";
        auto p = ImGui::GetCursorScreenPos();
        auto d = ImGui::GetWindowDrawList();
        ImVec2 hi{p.x + width, p.y + 69 * z};
        ImGui::PushID(++number);
        if (ImGui::InvisibleButton("step", {width, 69 * z}))
            next = op;
        if (ui::tutorial::g_live)
            RSR_TUT_CONTROL_N("systems.step.", str(a, "id"));
        ImGui::PopID();
        auto tint = selected ? t.accent : t.line;
        d->AddRectFilled(p, hi, selected ? t.accent_soft : ImGui::IsItemHovered() ? t.hover : t.raised, 5 * z);
        d->AddRect(p, hi, tint, 5 * z);
        ImVec2 c{p.x + 30 * z, p.y + 34 * z};
        bool success = done && !failed && !running && !queued;
        d->AddCircleFilled(c, 15 * z, success ? t.ok : selected ? t.accent : t.hover);
        if (success)
            ui::draw_icon(d, Icon::Check, c, 15 * z, t.on_accent);
        else
        {
            auto n = std::to_string(number);
            auto size = ImGui::CalcTextSize(n.c_str());
            d->AddText({c.x - size.x / 2, c.y - size.y / 2}, t.text, n.c_str());
        }
        ui::push_font_semibold();
        ui::text_fit(d, {p.x + 56 * z, p.y + 11 * z}, hi.x - 8 * z, t.text, caption(a).c_str());
        ui::pop_font();
        ui::push_font_small();
        ui::text_fit(d, {p.x + 56 * z, p.y + 36 * z}, hi.x - 8 * z,
                   running || queued ? t.accent
                   : failed          ? t.err
                   : success         ? t.ok
                   : selected        ? t.text
                                     : t.dim,
                   status);
        ui::pop_font();
    }
}
void task_list(State &s, const Task *active, Action &next)
{
    float z = ui::met().scale;
    auto &t = ui::tok();
    gap(14);
    ImGui::SetCursorPosX(20 * z);
    heading("Tasks");
    gap(14);
    float h = std::max(98 * z, ImGui::GetContentRegionAvail().y / std::size(tasks));
    for (auto &task : tasks)
    {
        auto p = ImGui::GetCursorScreenPos();
        auto d = ImGui::GetWindowDrawList();
        auto w = ImGui::GetContentRegionAvail().x;
        auto op = find(s, task.tool, task.start);
        bool selected = active == &task;
        ui::push_font_small();
        auto lines = ImGui::CalcTextSize(task.hint, nullptr, false, w - 76 * z).y;
        ui::pop_font();
        float height = std::max(h, lines + 55 * z);
        if (ImGui::InvisibleButton(task.name, {w, height}) && op.valid())
            next = op;
        RSR_TUT_CONTROL_N("systems.task.", task.name);
        if (!op.valid())
            tip("This install of RUT does not have this task");
        if (selected || ImGui::IsItemHovered())
            d->AddRectFilled(p, {p.x + w, p.y + height}, selected ? t.accent_soft : t.hover);
        if (selected)
        {
            d->AddRectFilled(p, {p.x + 3 * z, p.y + height}, t.accent);
            ui::draw_icon(d, Icon::ChevronRight, {p.x + w - 26 * z, p.y + height / 2}, 14 * z, t.accent);
        }
        d->AddLine(p, {p.x + w, p.y}, t.line);
        ui::draw_icon(d, task.icon, {p.x + 28 * z, p.y + height / 2}, 21 * z, selected ? t.accent : t.dim);
        float top = p.y + (height - lines - 26 * z) / 2;
        ui::push_font_semibold();
        d->AddText({p.x + 56 * z, top}, selected ? t.accent : t.text, task.name);
        ui::pop_font();
        ui::push_font_small();
        d->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {p.x + 56 * z, top + 26 * z}, selected ? t.text : t.dim,
                   task.hint, nullptr, w - 76 * z);
        ui::pop_font();
    }
}

void run(State &s)
{
    if (!s.systemsSelected || s.tool < 0 || s.tool >= int(s.catalog["tools"].Size()))
        return;
    auto &group = s.catalog["tools"][s.tool];
    if (!flag(group, "game_system") || field_is(group, "id", "source-customization") || s.action < 0 ||
        s.action >= int(group["actions"].Size()))
        return;
    auto error = missing(group["actions"][s.action], snapshot(s, s.tool, s.action));
    if (!error.empty())
    {
        s.error = error;
        return;
    }
    enqueue(s, arguments(s));
    s.systemsTab = 0;
    s.systemsLog = true;
}
/* --ui-capture input (capture_sample, applied on the first Systems frame so the page owns the job):
   RUT_CAPTURE_SELECT picks the first task whose name, then the first action whose tool/op id or caption, contains
   the text; RUT_CAPTURE_OPEN is a path inside the game installation, walked up like the project's game paks to fill
   the action's game root; RUT_CAPTURE_RUN=1 then runs the selected action through run(). Nothing runs without
   RUT_CAPTURE_RUN, so the caller chooses a read-only action (for example runtime Status). */
std::string captureSelect, captureOpen;
bool capturePending = false, captureRun = false, captureStarted = false;
void capture_sample(State &)
{
    std::vector<wchar_t> buffer(32768);
    auto env = [&](const wchar_t *name) {
        const auto n = rsr::env_setting_w(name, buffer.data(), DWORD(buffer.size()));
        return n && n < buffer.size() ? path_text(fs::path(std::wstring(buffer.data(), n)), false) : std::string();
    };
    captureSelect = lower(env(L"RUT_CAPTURE_SELECT"));
    captureOpen = env(L"RUT_CAPTURE_OPEN");
    captureOpen = captureOpen.substr(0, captureOpen.find(';'));
    captureRun = env(L"RUT_CAPTURE_RUN") == "1";
    capturePending = !captureSelect.empty() || !captureOpen.empty() || captureRun;
    captureStarted = false;
}
void apply_capture(State &s)
{
    if (!capturePending)
        return;
    capturePending = false;
    auto &groups = s.catalog["tools"];
    Action pick;
    if (!captureSelect.empty())
    {
        for (auto &task : tasks)
            if (!pick.valid() && lower(task.name).find(captureSelect) != std::string::npos)
                pick = find(s, task.tool, task.start);
        for (int i = 0; !pick.valid() && i < int(groups.Size()); ++i)
        {
            if (!flag(groups[i], "game_system") || field_is(groups[i], "id", "source-customization"))
                continue;
            auto &ops = groups[i]["actions"];
            for (int j = 0; !pick.valid() && j < int(ops.Size()); ++j)
                if (lower(str(groups[i], "id") + "/" + str(ops[j], "id")).find(captureSelect) != std::string::npos ||
                    lower(caption(ops[j])).find(captureSelect) != std::string::npos)
                    pick = {i, j};
        }
        if (!pick.valid())
        {
            s.error = "No Systems task or action matches RUT_CAPTURE_SELECT";
            return;
        }
        s.systemsSelected = true;
        s.tool = pick.tool;
        s.action = pick.index;
    }
    if (!s.systemsSelected || s.tool < 0 || s.tool >= int(groups.Size()) || s.action < 0 ||
        s.action >= int(groups[s.tool]["actions"].Size()))
        return;
    const auto id = str(groups[s.tool], "id") + "/" + str(groups[s.tool]["actions"][s.action], "id");
    if (!captureOpen.empty())
        detect_at(s, id, fs::absolute(path_utf8(captureOpen)));
    if (captureRun)
    {
        run(s);
        captureStarted = !s.queue.empty();
    }
}
bool capture_loading(State &s)
{
    return capturePending || (captureStarted && (s.running || !s.queue.empty() || s.activeSystem));
}
void activity(State &s, const std::string &tool, const std::string &label)
{
    auto &t = ui::tok();
    float z = ui::met().scale;
    bool cmd = s.systemsTab == 2;
    pane("tabs", 0, 45 * z, 20, 5, t.panel);
    for (int i = 0; i < 2; ++i)
    {
        if (i)
            ImGui::SameLine(0, 20 * z);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_Text, int(cmd) == i ? t.text : t.dim);
        if (ImGui::Button(i ? "Command" : "Activity log", {0, 34 * z}))
        {
            s.systemsTab = i ? 2 : 0;
            s.systemsLog = true;
        }
        RSR_TUT_CONTROL_N("systems.tab_button.", i ? "Command" : "Activity log");
        ImGui::PopStyleColor(2);
        if (int(cmd) == i)
        {
            auto p = ImGui::GetItemRectMax();
            ImGui::GetWindowDrawList()->AddLine({ImGui::GetItemRectMin().x, p.y + 4 * z}, {p.x, p.y + 4 * z}, t.accent,
                                                2 * z);
        }
    }
    ImGui::SameLine(ImGui::GetWindowWidth() - (cmd ? 189 : 130) * z);
    bool copy = ui::link_button(cmd ? "Copy command" : "Copy log", Icon::Copy);
    RSR_TUT_TARGET("systems.copy");
    ImGui::EndChild();
    if (!s.systemsLog)
        return;
    pane("content", 0, 0, 24, 12, t.bg);
    RSR_TUT_TARGET_WINDOW("systems.panel.log");
    if (cmd)
    {
        auto line = command(s);
        if (copy)
            ImGui::SetClipboardText(line.c_str());
        ui::push_font_mono();
        text(line);
        ui::pop_font();
        gap(10);
        heading("Additional arguments");
        gap(6);
        ImGui::InputTextMultiline("##extra", &s.extra, {-1, 60 * z});
        RSR_TUT_STRING("systems.extra", &s.extra);
    }
    else
    {
        ui::push_font_mono();
        bool any = false;
        std::string copied;
        for (auto &row : s.systemsEvents)
            if (row.id.starts_with(tool + "/"))
            {
                any = true;
                auto action = find(s, tool, row.id.substr(tool.size() + 1));
                auto name = action.valid() ? caption(s.catalog["tools"][action.tool]["actions"][action.index]) : row.id;
                if (copy)
                    copied += row.time + "  " + name + "  " + row.message + "\n";
                text(row.time, t.dim);
                ImGui::SameLine(0, 20 * z);
                ui::icon(row.code < 0 ? Icon::ChevronRight
                         : row.code   ? Icon::Error
                                      : Icon::Check,
                         row.code < 0 ? t.accent
                         : row.code   ? t.err
                                      : t.ok);
                ImGui::SameLine(0, 10 * z);
                text(name, t.accent);
                ImGui::SameLine(0, 20 * z);
                text(row.message);
                gap(5);
            }
        {
            std::scoped_lock lock(s.mutex);
            auto &log = s.systemsOutput[tool];
            if (copy)
                ImGui::SetClipboardText((copied + log).c_str());
            if (!any)
                text("Nothing has run yet. The lines of " + label + " appear here", t.dim);
            if (!log.empty())
            {
                ImGui::PushTextWrapPos(0);
                ImGui::TextUnformatted(log.c_str());
                ImGui::PopTextWrapPos();
            }
        }
        ui::pop_font();
        if (s.running && ImGui::GetScrollY() >= ImGui::GetScrollMaxY())
            ImGui::SetScrollHereY(1);
        if (any && !s.systemsEvents.empty() && s.systemsEvents.back().id.starts_with(tool + "/") && !s.activeSystem)
            results(s);
    }
    ImGui::EndChild();
}
/* Interactive tutorials (app/tutorials/tut_systems.cpp): the states their steps wait for and the requests they make.
   Requests only select actions and fill fields with example paths from the tutorial workspace; every action is run by
   the user. The selection and all Systems fields return to what they were when the tutorial ends. */
struct TutorialBefore
{
    int tool = -1, action = -1, tab = 0;
    bool log = true;
    std::string extra;
    std::map<std::string, std::string> values, origins;
};
bool tutorialRemembered = false, tutorialAdvanced = false;
std::optional<TutorialBefore> tutorialAgain; // a job still ran when the tutorial ended: its hand-off is undone too
bool tutorial_owned(State &s, const std::string &path)
{
    for (auto &group : s.catalog["tools"].GetArray())
        if (flag(group, "game_system") && path.starts_with(str(group, "id") + "/"))
            return true;
    return false;
}
void tutorial_restore(State &s, const TutorialBefore &before)
{
    std::erase_if(s.values, [&](const auto &entry) { return tutorial_owned(s, entry.first); });
    for (const auto &[k, v] : before.values)
        s.values[k] = v;
    origins = before.origins;
}
void systems_tutorial(State &s)
{
    namespace tut = ui::tutorial;
    const bool idle = !s.running && s.queue.empty() && !s.activeSystem;
    if (tutorialAgain && idle)
    {
        tutorial_restore(s, *tutorialAgain);
        tutorialAgain.reset();
    }
    const auto *open = RSR_TUT_REQUEST("systems.open");
    const auto *fill = RSR_TUT_REQUEST("systems.fill");
    const auto *tab = RSR_TUT_REQUEST("systems.show_tab");
    const bool clear = RSR_TUT_DO("systems.clear_extra");
    if (!tut::g_live)
        return;
    if (!tutorialRemembered)
    {
        tutorialRemembered = true;
        TutorialBefore before{s.tool, s.action, s.systemsTab, s.systemsLog, s.extra, {}, origins};
        for (const auto &[k, v] : s.values)
            if (tutorial_owned(s, k))
                before.values[k] = v;
        tut::on_exit([&s, before] {
            tutorial_restore(s, before);
            s.tool = before.tool;
            s.action = before.action;
            s.systemsTab = before.tab;
            s.systemsLog = before.log;
            s.extra = before.extra;
            tutorialRemembered = false;
            if (s.running || !s.queue.empty() || s.activeSystem)
                tutorialAgain = before;
        });
    }
    if (open)
    {
        const std::string id = open;
        const auto slash = id.find('/');
        if (const auto to = slash == std::string::npos ? Action{} : find(s, id.substr(0, slash), id.substr(slash + 1));
            to.valid())
        {
            s.tool = to.tool;
            s.action = to.index;
        }
    }
    if (fill)
    {
        const std::string op = fill, base = "runtime-diagnostics/" + op + "/";
        auto put = [&](const char *k, const std::string &v) {
            s.values[base + k] = v;
            origins[base + k] = "";
        };
        if (op == "inspect" || op == "report")
            put("capture", path_text(tut::example("systems/capture"), false));
        else if (op == "status" || op == "settings")
        {
            put("game_root", path_text(tut::example("systems/practice_game"), false));
            for (const auto &candidate : module_game_executables("runtime-diagnostics"))
                if (fs::exists(tut::example("systems/practice_game") / path_utf8(candidate.executable)))
                    put("game", candidate.game);
            if (op == "settings")
                put("component", "graphics");
        }
    }
    if (tab)
    {
        s.systemsTab = std::string_view(tab) == "command" ? 2 : 0;
        s.systemsLog = true;
    }
    if (clear)
        s.extra.clear();

    auto &group = s.catalog["tools"][s.tool];
    if (s.action < 0 || s.action >= int(group["actions"].Size()))
        return;
    const auto r = snapshot(s, s.tool, s.action);
    const auto result = s.systemResults.find(r.id);
    const bool done = idle && result != s.systemResults.end() && result->second.first == r && !result->second.second;
    auto on = [&](const char *op) { return r.id == std::string("runtime-diagnostics/") + op; };
    auto example = [&](const char *k) {
        const auto it = r.fields.find(k);
        return it != r.fields.end() && !it->second.empty() && tut::in_workspace(absolute_path(it->second));
    };
    RSR_TUT_STATE("systems.idle", idle);
    RSR_TUT_STATE("systems.on.status", on("status"));
    RSR_TUT_STATE("systems.on.settings", on("settings"));
    RSR_TUT_STATE("systems.on.inspect", on("inspect"));
    RSR_TUT_STATE("systems.on.report", on("report"));
    RSR_TUT_STATE("systems.on.configure", on("configure"));
    RSR_TUT_STATE("systems.on.build", on("build"));
    RSR_TUT_STATE("systems.on.install", on("install"));
    RSR_TUT_STATE("systems.on.accessor", on("sdk-accessor"));
    RSR_TUT_STATE("systems.on.lighting", r.id.starts_with("menu-lighting/"));
    RSR_TUT_STATE("systems.example.inspect", on("inspect") && example("capture"));
    RSR_TUT_STATE("systems.example.report", on("report") && example("capture"));
    RSR_TUT_STATE("systems.example.status", on("status") && example("game_root") && !r.fields.at("game").empty());
    RSR_TUT_STATE("systems.example.settings", on("settings") && example("game_root") && !r.fields.at("game").empty());
    RSR_TUT_STATE("systems.changes", on("settings") && !r.fields.at("values").empty());
    RSR_TUT_STATE("systems.no_changes", on("settings") && r.fields.at("values").empty());
    RSR_TUT_STATE("systems.done.inspect", on("inspect") && done);
    RSR_TUT_STATE("systems.done.report", on("report") && done);
    RSR_TUT_STATE("systems.done.status", on("status") && done);
    RSR_TUT_STATE("systems.done.settings", on("settings") && r.fields.at("values").empty() && done);
    RSR_TUT_STATE("systems.done.saved", on("settings") && !r.fields.at("values").empty() && done);
    RSR_TUT_STATE("systems.tab.command", s.systemsTab == 2);
    RSR_TUT_STATE("systems.tab.log", s.systemsTab == 0 && s.systemsLog);
    RSR_TUT_STATE("systems.extra_set", !s.extra.empty());
    RSR_TUT_STATE("systems.extra_empty", s.extra.empty());
    RSR_TUT_STATE("systems.advanced_open", tutorialAdvanced);
    RSR_TUT_STATE("systems.advanced_closed", !tutorialAdvanced);
    tutorialAdvanced = false;
}
void draw(State &s)
{
    apply_capture(s);
    auto &groups = s.catalog["tools"];
    auto eligible = [&](int i) {
        return i >= 0 && i < int(groups.Size()) && flag(groups[i], "game_system") &&
               !field_is(groups[i], "id", "source-customization") && !groups[i]["actions"].Empty();
    };
    if (!s.systemsSelected || !eligible(s.tool))
    {
        auto def = find(s, tasks[0].tool, tasks[0].start);
        for (int i = 0; !def.valid() && i < int(groups.Size()); ++i)
            if (eligible(i))
                def = {i, 0};
        if (!def.valid())
        {
            text("Systems cannot be shown, because the list of its actions was not loaded. Restart RUT. If it stays "
                 "empty, install RUT again.");
            return;
        }
        s.systemsSelected = true;
        s.tool = def.tool;
        s.action = def.index;
    }
    systems_tutorial(s);
    auto &group = groups[s.tool];
    if (s.action < 0 || s.action >= int(group["actions"].Size()))
        s.action = 0;
    auto &a = group["actions"][s.action];
    auto tool = str(group, "id"), op = str(a, "id"), id = tool + "/" + op;
    if (op == "status" || op == "install" || op == "settings")
        detect(s, id);
    rsr::ui::palette::set_context("catalog");
    register_catalog_operations(s);
    const Task *task = nullptr;
    std::vector<std::string> ids{op};
    for (auto &row : tasks)
        if (tool == row.tool && std::find(row.steps.begin(), row.steps.end(), op) != row.steps.end())
        {
            task = &row;
            ids = row.steps;
        }
    std::vector<Action> flow;
    for (auto &step : ids)
    {
        auto it = find(s, tool, step);
        if (it.valid())
            flow.push_back(it);
    }
    Action next;
    Guide guide = guides.contains(id) ? guides.at(id) : Guide{caption(a), str(a, "description"), "Run", "",
                                                              "",         str(a, "description")};
    auto &t = ui::tok();
    float z = ui::met().scale;
    auto avail = ImGui::GetContentRegionAvail();
    float w = std::max(1150 * z, avail.x), h = std::max(630 * z, avail.y);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0);
    ImGui::PushStyleColor(ImGuiCol_Separator, t.line);
    bool scroll = w > avail.x || h > avail.y;
    if (scroll)
        ImGui::BeginChild("systems-scroll", {0, 0}, 0, ImGuiWindowFlags_HorizontalScrollbar);
    pane("systems", w, h, 0, 0, t.line);
    pane("header", w, 54 * z, 20, 10, t.raised);
    ImGui::AlignTextToFramePadding();
    ui::icon(Icon::GameSystems, ui::module_color(ui::Module::GameSystems), 26 * z);
    ImGui::SameLine(0, 10 * z);
    ImGui::AlignTextToFramePadding();
    heading("Systems");
    ImGui::SameLine(0, 16 * z);
    auto sep = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddLine({sep.x, sep.y + 6 * z}, {sep.x, sep.y + 29 * z}, t.line);
    ImGui::Dummy({14 * z, 1});
    ImGui::SameLine();
    ui::icon(Icon::Folder, t.dim);
    ImGui::SameLine(0, 10 * z);
    auto project = path_text(path_utf8(s.projectFile).stem(), false);
    if (project.ends_with(".resource-project"))
        project.resize(project.size() - 17);
    ImGui::AlignTextToFramePadding();
    if (ImGui::CalcTextSize(project.c_str()).x > w - 435 * z)
    {
        ImGui::TextUnformatted("Project");
        tip(("Project: " + project).c_str());
    }
    else
        ImGui::TextUnformatted(project.c_str());
    ImGui::SameLine(w - 187 * z);
    const bool all_actions = ui::link_button("All actions", Icon::Grid);
    RSR_TUT_CONTROL("systems.all_actions");
    if (all_actions)
        ImGui::OpenPopup("All actions");
    ImGui::SameLine(0, 10 * z);
    ui::icon(Icon::ChevronDown);
    if (ImGui::BeginPopup("All actions"))
    {
        RSR_TUT_TARGET_WINDOW("systems.all_actions_popup");
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {8 * z, 8 * z});
        for (int i = 0; i < int(groups.Size()); ++i)
            if (flag(groups[i], "game_system") && !field_is(groups[i], "id", "source-customization"))
            {
                heading(str(groups[i], "label"));
                links(s, i, next);
                if (groups[i]["actions"].Empty())
                    secondary_text(str(groups[i], "error"));
            }
        if (next.valid())
            ImGui::CloseCurrentPopup();
        ImGui::PopStyleVar();
        ImGui::EndPopup();
    }
    ImGui::EndChild();
    gap(1);
    const float body = h - 88 * z, form = rsr::ui::pane_form_least();
    const auto columns = rsr::ui::pane_sides(ImGui::GetCursorScreenPos(), {w, body},
                                             {"systems.tasks", w * .22f, rsr::ui::pane_list_least()}, {}, 2 * form, 1);
    const float left = columns.first;
    pane("tasks", left, body, 0, 0, t.panel);
    RSR_TUT_TARGET_WINDOW("systems.panel.tasks");
    task_list(s, task, next);
    ImGui::EndChild();
    ImGui::SameLine(0, 1);
    pane("work", 0, body, 0, 0, t.line);
    // A closed log leaves only its tab row.
    const float tabs = 45 * z;
    const auto rows = rsr::ui::pane_sides(
        ImGui::GetCursorScreenPos(), {columns.rest, body}, {},
        {s.systemsLog ? "systems.log" : nullptr, std::clamp(body * .266f, 145 * z, 240 * z), 2 * tabs}, form, 1, true);
    const float stage = s.systemsLog ? rows.rest : body - tabs - 1;
    const auto panes = rsr::ui::pane_sides(ImGui::GetCursorScreenPos(), {columns.rest, stage}, {},
                                           {"systems.output", w * .28f, form}, form, 1);
    const float center = panes.rest;
    pane("center", center, stage, 0, 0, t.panel);
    ImGui::PushID(id.c_str());
    pane("fields", 0, stage - 78 * z, 26, 8, t.panel);
    RSR_TUT_TARGET_WINDOW("systems.panel.fields");
    gap(12);
    heading(guide.title);
    gap(8);
    rsr::ui::hint(guide.description.c_str());
    gap(18);
    steps(s, flow, next);
    gap(16);
    for (auto &f : a["fields"].GetArray())
    {
        auto k = str(f, "key");
        if (flag(f, "required") || k == "component" || k == "asset_bundle" || k == "lighting_bundle" || k == "values" ||
            k == "sdk_source" || op == "configure")
            field(s, f, id);
    }
    const bool advanced = ui::link_button("Advanced options", Icon::Sliders);
    RSR_TUT_CONTROL("systems.advanced");
    if (advanced || s.systemsTab == 1)
    {
        ImGui::OpenPopup("Advanced options");
        s.systemsTab = 0;
    }
    ImGui::SameLine(0, 10 * z);
    ui::icon(Icon::ChevronRight, t.dim);
    ImGui::SetNextWindowSize({std::min(w - 60 * z, 780 * z), h - 80 * z});
    bool open = true;
    if (ImGui::BeginPopupModal("Advanced options", &open))
    {
        tutorialAdvanced = true;
        RSR_TUT_TARGET_WINDOW("systems.advanced_window");
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {8 * z, 5 * z});
        heading(str(group, "label"));
        links(s, s.tool, next);
        if (next.valid())
            ImGui::CloseCurrentPopup();
        for (auto &f : a["fields"].GetArray())
            field(s, f, id);
        rsr::ui::hint(str(a, "description").c_str());
        const bool changes = ImGui::CollapsingHeader("What will change");
        RSR_TUT_CONTROL("systems.what_changes");
        if (changes)
        {
            for (auto &f : a["fields"].GetArray())
                if (flag(f, "required") || value(s, f) != field_default(f))
                    text(str(f, "label") + "   " + value(s, f));
        }
        heading("Command preview");
        ui::push_font_mono();
        text(command(s));
        ui::pop_font();
        heading("Additional arguments");
        ImGui::InputTextMultiline("##arguments", &s.extra, {-1, 65 * z});
        RSR_TUT_STRING("systems.advanced_extra", &s.extra);
        if (ImGui::CollapsingHeader("Job output and results"))
        {
            {
                std::scoped_lock lock(s.mutex);
                text(s.log);
            }
            results(s);
        }
        if (ui::primary_button("Done"))
            ImGui::CloseCurrentPopup();
        ImGui::PopStyleVar();
        ImGui::EndPopup();
    }
    ImGui::EndChild();
    auto r = snapshot(s, s.tool, s.action);
    if (op == "settings" && !r.fields["values"].empty())
        guide.verb = "Save settings";
    if (op == "sdk-accessor")
    {
        if (!r.fields["output"].empty())
        {
            guide.verb = "Export copy";
            guide.output = "A corrected copy of the file";
        }
    }
    auto error = missing(a, r);
    pane("run", 0, 0, 26, 0, t.panel);
    ImGui::Separator();
    gap(16);
    float bw = std::max(184 * z, ImGui::CalcTextSize(guide.verb.c_str()).x + 72 * z);
    pane("note", center - 64 * z - bw, 0, 0, 4, t.panel);
    ui::icon(Icon::Info, t.dim);
    ImGui::SameLine(0, 8 * z);
    // What is missing takes the place of the note, so the reason is there without pointing at the button.
    rsr::ui::hint(error.empty() ? guide.note.c_str() : error.c_str());
    ImGui::EndChild();
    ImGui::SameLine(0, 12 * z);
    bool clicked = ui::primary_button(guide.verb.c_str(), Icon::Download, {bw, 43 * z}, error.empty());
    RSR_TUT_TARGET("systems.run");
    rsr::ui::item_tooltip(error.empty() ? guide.description.c_str() : error.c_str());
    ImGui::EndChild();
    ImGui::PopID();
    ImGui::EndChild();
    ImGui::SameLine(0, 1);
    ImGui::PushID(id.c_str());
    pane("output", 0, stage, 20, 17, t.panel);
    RSR_TUT_TARGET_WINDOW("systems.panel.output");
    auto last = s.systemResults.find(id);
    output(s, guide, r, last != s.systemResults.end() && last->second.first == r && !last->second.second, next);
    ImGui::EndChild();
    ImGui::PopID();
    gap(1);
    activity(s, tool, caption(a));
    ImGui::EndChild();
    gap(1);
    pane("status", 0, 0, 16, 0, t.raised);
    RSR_TUT_TARGET_WINDOW("systems.panel.status");
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {8 * z, 4 * z});
    job_status_row(s);
    ImGui::SameLine(0, 18 * z);
    secondary_text("Systems  /  " + (task ? std::string(task->name) : str(group, "label")) + "  /  " + caption(a));
    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::EndChild();
    if (scroll)
        ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    if (clicked || (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput &&
                    ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Enter)))
    {
        run(s);
    }
    if (next.valid())
    {
        if (next.tool == s.tool)
            select_action(s, next.index);
        else
        {
            s.tool = next.tool;
            s.action = next.index;
        }
    }
}
} // namespace systems
