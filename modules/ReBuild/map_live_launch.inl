// Live test launch: checks that the installed mod can carry the map, starts the game with the
// configured arguments and follows its log through the shared launcher (rsr/game_session.hpp).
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
// Starts the game and waits for the outcome. Success means the game reported the level as loaded.
bool launch_game(const std::filesystem::path &root, const MapLiveTestSettings &set, const std::string &map,
                 const std::atomic<bool> &stop, std::atomic<bool> &launched, std::string &message)
{
    rsr::game::Process process;
    return rsr::game::launch_map(
        {root, set.executable, set.launch_arguments, map}, stop,
        [&](rsr::game::Stage, const std::string &) {
            if (process.handle)
                launched.store(true, std::memory_order_release);
        },
        process, message);
}
