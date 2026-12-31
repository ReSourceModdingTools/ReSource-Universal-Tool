// RePort Packages lane: the map work of the Output tab. A map of the installed TF|2 is converted, and the light of a
// TF|2 menu map is given to a Season 3 one. Both start 1 worker job and follow it by its run.
/* 1 path of a map block: a label, the path and the dialog that fits. Empty shows the hint. */
void report_map_path(const char *label, std::string &value, bool folder, const char *hint)
{
    const auto &m = ui::met();
    ImGui::PushID(label);
    ui::prop_label(label);
    ImGui::SetNextItemWidth(-m.icon_button - m.space_s);
    ImGui::InputTextWithHint("##path", hint, &value);
    ImGui::SameLine(0, m.space_s);
    if (rsr::browse_icon(folder))
        if (auto chosen = pick(folder); !chosen.empty())
            value = chosen;
    ImGui::PopID();
}
struct ReportMapJob
{
    std::shared_ptr<State::JobRun> run;
    std::string output, text;
    bool made = false;
    bool busy() const { return run != nullptr; }
    void start(State &s, std::vector<std::string> args, const std::string &folder)
    {
        output = folder;
        made = false;
        text = "Working. The log shows each step.";
        run = enqueue(s, std::move(args));
    }
    /* The words for the end of the job: done, done in part (code 2 of a map) or stopped. */
    void poll(const char *done, const char *partial)
    {
        if (!run || run->state != State::JobRun::Finished)
            return;
        const bool part = partial && run->code == 2 && !run->report.empty();
        made = run->code == 0 || part;
        text = part ? partial : made ? done
               : run->code == job_queue::kCancelled ? "Cancelled." : "It stopped. The log says why.";
        run.reset();
    }
    void show() const
    {
        if (text.empty())
            return;
        ImGui::TextWrapped("%s", text.c_str());
        if (made && ui::link_button("Open folder", ui::Icon::Folder))
            ShellExecuteW(nullptr, L"open", path_utf8(output).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
};
/* The maps of the installed TF|2, read by the worker again after the folders of the source games changed. */
struct ReportInstalledMaps
{
    std::string source, game, error; // source: the id of the game in rsr::source_games
    std::vector<std::string> maps;
    std::future<skit::Run> job;
    unsigned revision = 0;
    void load(const State &s)
    {
        if (job.valid())
        {
            if (!skit::ready(job))
                return;
            const auto answer = job.get();
            J d;
            d.Parse(answer.out.c_str(), answer.out.size());
            maps.clear();
            game.clear();
            error.clear();
            if (d.HasParseError() || !d.IsObject() || !d.HasMember("maps") || !d["maps"].IsArray())
                error = "The list of maps could not be read. Start RUT again, or choose the TF|2 folder.";
            else
            {
                source = str(d, "source");
                game = str(d, "game");
                error = str(d, "error");
                for (auto &map : d["maps"].GetArray())
                    maps.push_back(map.GetString());
            }
        }
        if (!source_games::read() || std::exchange(revision, source_games::revision()) == source_games::revision())
            return;
        job = std::async(std::launch::async, [python = s.python] { return skit::run(python, {"maps", "installed-maps"}); });
    }
};
void report_convert_map(State &s, bool active)
{
    static ReportMapJob job;
    static ReportInstalledMaps installed;
    static std::string map, script, output;
    static bool prepare = false;
    job.poll("Done. The converted map is in the folder.",
             "Converted, but some parts of the map are missing. The log lists them. Check it before you build the mod.");
    if (!ImGui::CollapsingHeader("Convert an installed TF|2 map"))
        return;
    ImGui::PushID("installed-map");
    installed.load(s);
    const auto target = skit::game_root(s);
    const bool reading = installed.job.valid() || !source_games::read();
    ImGui::BeginDisabled(active || job.busy());
    {
        const auto &m = ui::met();
        const bool checking = source_games::checking(installed.source);
        ImGui::PushID("game");
        ui::prop_label("TF|2 folder");
        ImGui::SetNextItemWidth(-m.icon_button - m.space_s);
        ImGui::InputTextWithHint("##path", checking ? "Checking the folder..." : "The folder of the game", &installed.game, ImGuiInputTextFlags_ReadOnly);
        ImGui::SameLine(0, m.space_s);
        ImGui::BeginDisabled(reading || checking || installed.source.empty());
        if (rsr::browse_icon(true))
            source_games::choose(installed.source);
        ImGui::EndDisabled();
        ImGui::PopID();
        if (const auto &problem = source_games::problem(installed.source); !problem.empty())
            ImGui::TextWrapped("%s", problem.c_str());
    }
    ui::prop_label("Map");
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##map", reading ? "Reading the maps..." : map.empty() ? "Choose a map" : map.c_str()))
    {
        for (const auto &name : installed.maps)
            if (ImGui::Selectable(name.c_str(), name == map))
                map = name;
        ImGui::EndCombo();
    }
    if (!reading && !installed.error.empty())
        ImGui::TextWrapped("%s", installed.error.c_str());
    const auto folder = output.empty() ? path_text(rsr::workspace_root() / "projects" / "maps", false) : output;
    report_map_path("Save in", output, true, folder.c_str());
    tip("The map gets its own folder in here. A conversion that stopped goes on where it was.");
    report_map_path("Match script", script, false, "Optional: a server script of your own");
    tip("A script that defines ReSourceMatchInit. Without one, RUT writes a simple match with the player starts of the map.");
    ImGui::Checkbox("Only prepare", &prepare);
    tip("Take the map out of the game and write its settings (recipe.json), so that you can change them before converting.");
    const char *missing = target.empty()                                              ? "Set the folder of the Season 3 game in Settings first."
                          : reading                                                   ? "Wait until the maps are read."
                          : std::ranges::find(installed.maps, map) == installed.maps.end() ? "Choose a map first."
                                                                                      : nullptr;
    ImGui::BeginDisabled(missing != nullptr);
    if (ImGui::Button(prepare ? "Prepare the map" : "Convert the map"))
    {
        const auto out = path_utf8(folder) / path_utf8(map);
        std::vector<std::string> args{"maps",  "convert-installed", "--source-game", installed.game, "--target-install", target,
                                      "--map", map,                 "--out",         path_text(out, false), "--verbose"};
        if (!script.empty())
            args.insert(args.end(), {"--match-script", script});
        if (prepare)
            args.push_back("--prepare-only");
        std::error_code ec;
        if (fs::exists(out / "inputs", ec))
            args.push_back("--resume");
        job.start(s, std::move(args), path_text(out, false));
    }
    ImGui::EndDisabled();
    if (missing)
        ui::item_tooltip(missing);
    ImGui::EndDisabled();
    job.show();
    ImGui::PopID();
}
void report_menu_light(State &s, bool active)
{
    static ReportMapJob job;
    static std::string source, target, script, reflections, output;
    static bool keep = false;
    job.poll("Done. The light is in the folder. Nothing was installed.", nullptr);
    if (!ImGui::CollapsingHeader("TF|2 menu light for a Season 3 map"))
        return;
    ImGui::PushID("menu-light");
    ImGui::BeginDisabled(active || job.busy());
    report_map_path("TF|2 map", source, true, "Folder of the exported menu map");
    tip("Export the map with ReSearch first. The folder must hold 1 BSP.");
    report_map_path("Season 3 map", target, true, "Folder of the exported menu map");
    tip("Export the map with ReSearch first. The folder must hold 1 BSP.");
    report_map_path("Script entities", script, false, "Found beside the Season 3 map");
    report_map_path("Reflections", reflections, false, "Taken from the Season 3 map");
    tip("The cubemaps.hdr.vtf of the Season 3 map, when the map file does not hold it.");
    const auto name = path_text(path_utf8(target).filename(), false);
    const auto folder = output.empty() ? path_text(rsr::workspace_root() / "projects" / "maps" / path_utf8(name + "_light"), false) : output;
    report_map_path("Save in", output, true, folder.c_str());
    tip("The folder must be empty or new.");
    ImGui::Checkbox("Keep the files in between", &keep);
    const char *missing = source.empty() ? "Choose the TF|2 map first." : target.empty() ? "Choose the Season 3 map first." : nullptr;
    ImGui::BeginDisabled(missing != nullptr);
    if (ImGui::Button("Build the light"))
    {
        std::vector<std::string> args{"menu-lighting", "--source-map", source, "--target-map", target, "--out", folder};
        if (!script.empty())
            args.insert(args.end(), {"--target-script", script});
        if (!reflections.empty())
            args.insert(args.end(), {"--target-cubemap", reflections});
        if (keep)
            args.push_back("--keep-intermediates");
        job.start(s, std::move(args), folder);
    }
    ImGui::EndDisabled();
    if (missing)
        ui::item_tooltip(missing);
    ImGui::EndDisabled();
    job.show();
    ImGui::PopID();
}
