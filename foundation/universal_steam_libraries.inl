// Shared by ReInterface and ReAudition. Include the primary install even without a VDF.
std::set<fs::path> steamLibraries()
{
    std::set<fs::path> libraries;
    for (const auto &entry : {std::tuple{HKEY_CURRENT_USER, L"SteamPath", LR"(Software\Valve\Steam)"},
                              std::tuple{HKEY_LOCAL_MACHINE, L"InstallPath", LR"(Software\WOW6432Node\Valve\Steam)"},
                              std::tuple{HKEY_LOCAL_MACHINE, L"InstallPath", LR"(Software\Valve\Steam)"}})
    {
        const auto &[hive, key, subkey] = entry;
        wchar_t path[32768]{};
        DWORD bytes = sizeof(path);
        if (RegGetValueW(hive, subkey, key, RRF_RT_REG_SZ, nullptr, path, &bytes) == ERROR_SUCCESS)
            libraries.emplace(path);
    }
    const auto installations = libraries;
    for (const auto &install : installations)
    {
        const auto file = install / "steamapps/libraryfolders.vdf";
        std::error_code error;
        if (!fs::is_regular_file(file, error) || error)
            continue;
        std::ifstream config(file);
        std::string line;
        while (std::getline(config, line))
        {
            const auto key = line.find('"');
            if (key == std::string::npos)
                continue;
            const auto close = line.find('"', key + 1);
            if (close == std::string::npos)
                continue;
            // Older library files use a numeric key directly for each path.
            const auto name = lower(line.substr(key + 1, close - key - 1));
            if (name != "path" && name.find_first_not_of("0123456789") != std::string::npos)
                continue;
            const auto start = line.find('"', close + 1);
            if (start == std::string::npos)
                continue;
            const auto end = line.find('"', start + 1);
            if (end == std::string::npos)
                continue;
            auto path = line.substr(start + 1, end - start - 1);
            for (std::size_t at = 0; (at = path.find("\\\\", at)) != std::string::npos; ++at)
                path.erase(at, 1);
            const auto library = path_utf8(path);
            if (library.is_absolute())
                libraries.insert(library);
        }
    }
    return libraries;
}
