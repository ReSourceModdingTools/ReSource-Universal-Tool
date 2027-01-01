// Live test launch: checks that the installed mod can carry the map, starts the game with the
// configured arguments and follows it through the shared launcher (foundation/game_session.hpp).
// Included by map_compile_panel.cpp inside its anonymous namespace (uses utf8).

std::string live_lower(std::string text)
{
    for (auto &c : text)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return text;
}
// The installed mod must name itself, be enabled in the game's mod list and contain the level.
bool live_preflight(const std::filesystem::path &install_dir, const std::string &map, std::string &error)
{
    std::error_code ec;
    const auto id = rsr::game::vdf_value(install_dir / "mod.vdf", "id");
    if (id.empty())
    {
        error = "The installed mod has no mod.vdf id";
        return false;
    }
    const auto list = install_dir.parent_path() / "mods.vdf";
    if (std::filesystem::is_regular_file(list, ec) && rsr::game::vdf_value(list, id) == "0")
    {
        error = "The mod " + id + " is turned off in mods.vdf";
        return false;
    }
    try
    {
        const auto missing = map::missing_mod_plugins(install_dir);
        if (!missing.empty())
        {
            error = missing.front();
            return false;
        }
        for (const auto &package : map::read_mod_requirements(install_dir).files)
            for (const auto &path : package.paths)
                if (live_lower(path) == live_lower("maps/" + map + ".bsp"))
                    return true;
    }
    catch (const std::exception &problem)
    {
        error = problem.what();
        return false;
    }
    if (std::filesystem::is_regular_file(install_dir / "maps" / (map + ".bsp"), ec))
        return true;
    const auto suffix = live_lower("client_" + map + ".bsp.pak000_dir.vpk");
    for (const auto &entry : std::filesystem::directory_iterator(install_dir / "vpk", ec))
    {
        const auto name = live_lower(utf8(entry.path().filename()));
        if (name.size() >= suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0)
            return true;
    }
    error = "The installed mod has no level named " + map;
    return false;
}
// What the game tells goes into the job log of this test at once, and the last of it to the message line of the panel.
void live_told(LiveTest &l, const rsr::game::Notice &notice)
{
    using Kind = rsr::game::Notice::Kind;
    if (notice.kind == Kind::Problem)
        rsr::job_log::error(notice.detail);
    else if (!notice.detail.empty())
        rsr::job_log::info(notice.detail);
    const std::scoped_lock lock(l.told_mutex);
    if (notice.kind == Kind::Problem)
    {
        ++l.problems;
        l.problem = notice.text;
    }
    if (l.ended)
        return; // the last word about the game stands
    l.ended = notice.kind == Kind::Ended;
    const auto count = std::to_string(l.problems);
    if (l.problems)
        l.told = (l.ended ? notice.text + ". " : "") + (l.problems > 1 ? count + " problems, the last one: " : "") + l.problem;
    else if (notice.kind == Kind::Started)
        l.told = "Waiting for the game to load " + l.map;
    else if (!notice.text.empty())
        l.told = notice.text;
}
// Starts the game and waits for the outcome. Success means that the level can be played.
bool launch_game(LiveTest &l, const MapLiveTestSettings &set, std::string &message)
{
    rsr::game::Process process;
    return rsr::game::launch_map(
        {l.root, set.executable, set.launch_arguments, l.map, false, rsr::universal_python()}, l.stop,
        [&](rsr::game::Stage stage, const rsr::game::Notice &notice) {
            if (stage != rsr::game::Stage::Checking)
                live_told(l, notice);
        },
        process, l.follower, message);
}
