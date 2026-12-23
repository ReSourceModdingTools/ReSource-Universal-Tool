namespace preset_pool
{
Library discover(const fs::path &input, bool automatic)
{
    Library result;
    auto check = [&](fs::path root) {
        root = normalize_game_install(root);
        if (root.empty() || !root.is_absolute())
            return false;
        std::error_code ec;
        std::map<std::string, std::pair<unsigned, fs::path>> packages;
        const auto &layout = game_install_layout();
        for (const auto &folder : layout.rpak_directories)
            for (fs::directory_iterator it(root / path_utf8(folder), ec), end; !ec && it != end; it.increment(ec))
            {
                const auto extension = rsr::lower(path_text(it->path().extension()));
                if (std::find(layout.rpak_extensions.begin(), layout.rpak_extensions.end(), extension) ==
                        layout.rpak_extensions.end() ||
                    !it->is_regular_file(ec))
                    continue;
                auto key = rsr::lower(path_text(it->path().stem()));
                unsigned patch = 0;
                // Patch packages are named <name>(<number>); the newest number wins.
                auto at = key.rfind('(');
                if (at != key.npos && key.ends_with(')') && key.size() > at + 2)
                {
                    const auto digits = std::string_view(key).substr(at + 1, key.size() - at - 2);
                    if (std::from_chars(digits.data(), digits.data() + digits.size(), patch).ptr ==
                        digits.data() + digits.size())
                        key.resize(at);
                    else
                        patch = 0;
                }
                if (!packages.contains(key) || patch > packages[key].first)
                    packages[key] = {patch, it->path()};
            }
        if (packages.empty())
            return false;
        std::string error;
        for (auto &map : list_retail_apex_maps_at(root, error))
        {
            auto found = packages.find(map.map);
            if (found != packages.end())
                result.sources.push_back({map.map, found->second.second});
        }
        if (result.sources.empty())
            return false;
        result.maps = result.sources.size();
        result.root = root;
        for (const auto &key : layout.shared_rpaks)
            if (packages.contains(key))
                result.sources.push_back({key, packages[key].second, true});
        return true;
    };
    if (check(input))
        return result;
    if (automatic)
        for (const auto &location : universal_game_candidates())
            if (check(path_utf8(location)))
                break;
    return result;
}
std::vector<fs::path> installed_packages(const fs::path &game, bool automatic)
{
    std::vector<fs::path> paths;
    for (const auto &source : discover(game, automatic).sources)
        paths.push_back(source.path);
    return paths;
}
Library index(fs::path input, bool automatic, Progress &progress)
{
    auto library = discover(input, automatic);
    progress.total = library.sources.size();
    for (size_t i = 0; i < library.sources.size() && !progress.stop; ++i)
    {
        auto &src = library.sources[i];
        try
        {
            auto package = open_rpak_metadata(src.path);
            for (auto &a : package.assets)
            {
                if (!a.guid || a.name.empty() || a.name.size() > 1024)
                    continue;
                if (a.type != "mdl_" && (a.type != "matl" || !rsr::lower(a.name).ends_with("_wldc.rpak")))
                    continue;
                library.rows.push_back({i, a.name, a.guid, a.type == "mdl_"});
            }
        }
        catch (const std::exception &e)
        {
            library.errors.push_back(src.map + "  " + e.what());
        }
        ++progress.done;
    }
    std::sort(library.rows.begin(), library.rows.end(),
              [](auto &a, auto &b) { return std::tie(a.name, a.source) < std::tie(b.name, b.source); });
    return library;
}
}
namespace preset_pool
{
}
