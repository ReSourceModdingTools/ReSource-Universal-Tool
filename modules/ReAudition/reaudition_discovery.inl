// Authoring gain range of the bank format, used by every ReAudition gain control.
static constexpr float gainFloorDb = rsr::MilesBankProfile::gain_db_min,
                       gainCeilDb = rsr::MilesBankProfile::gain_db_max;
struct FoundBank
{
    fs::path path;
    std::string install;
    int events = -1;
};

// Only touch the directory count (audio.cpp and miles_v13_import.py).
// Unknown formats are still selectable and go through the normal importer.
static int bankEventCount(const fs::path &path)
{
    std::ifstream stream(path, std::ios::binary);
    uint32_t header[2]{}, count{};
    if (!stream.read(reinterpret_cast<char *>(header), sizeof header) || header[0] != 0x43424e4b ||
        (header[1] != 40 && header[1] != 13))
        return -1;
    stream.seekg(header[1] == 40 ? 0xb0 : 0xa8);
    // Each event needs an 8-byte name/offset directory row, so the file size bounds the count.
    std::error_code error;
    const auto size = fs::file_size(path, error);
    if (!stream.read(reinterpret_cast<char *>(&count), sizeof count) || error || std::uint64_t(count) * 8 > size)
        return -1;
    return static_cast<int>(count);
}

struct AudioGame
{
    std::string label;
    std::vector<std::string> folders, banks;
    std::vector<std::wstring> registry;
};
struct AudioProfiles
{
    std::vector<AudioGame> games;
    std::vector<std::wstring> clients, clientValues, companies, gameValues;
    std::vector<std::pair<std::string, std::string>> aliases; // alias or label -> canonical label
};
static AudioProfiles audioProfiles()
{
    AudioProfiles out;
    try
    {
        J d;
        auto text = read(root() / "modules/ReAudition/audio_authoring/audio_profiles.json");
        d.Parse(text.c_str(), text.size());
        if (d.HasParseError() || !d.IsObject())
            return out;
        auto strings = [](const V &v, const char *key) {
            std::vector<std::string> list;
            if (v.IsObject() && v.HasMember(key) && v[key].IsArray())
                for (auto &item : v[key].GetArray())
                    if (item.IsString())
                        list.push_back(item.GetString());
            return list;
        };
        auto wide = [&](const V &v, const char *key) {
            std::vector<std::wstring> list;
            for (const auto &item : strings(v, key))
                list.push_back(fs::u8path(item).wstring());
            return list;
        };
        if (d.HasMember("profiles") && d["profiles"].IsArray())
            for (auto &p : d["profiles"].GetArray())
            {
                if (!p.IsObject())
                    continue;
                AudioGame g{str(p, "install_label"), strings(p, "install_folders"), strings(p, "bank_folders"),
                            wide(p, "registry_names")};
                if (g.label.empty())
                    g.label = str(p, "label");
                out.games.push_back(std::move(g));
                // ReAudition shows the short label; the full label and aliases are older saved names.
                auto canonical = str(p, "short_label");
                if (canonical.empty())
                    canonical = str(p, "label");
                for (auto alias : strings(p, "aliases"))
                    out.aliases.emplace_back(std::move(alias), canonical);
                out.aliases.emplace_back(str(p, "label"), canonical);
            }
        if (d.HasMember("install_registry") && d["install_registry"].IsObject())
        {
            const auto &r = d["install_registry"];
            out.clients = wide(r, "clients");
            out.clientValues = wide(r, "client_values");
            out.companies = wide(r, "companies");
            out.gameValues = wide(r, "game_values");
        }
    }
    catch (const std::exception &)
    {
    }
    return out;
}
// Saved profile names written by older builds map to the profile's current label.
static std::string canonicalProfile(const std::string &name)
{
    for (const auto &[alias, label] : audioProfiles().aliases)
        if (alias == name)
            return label;
    return name;
}

static std::vector<FoundBank> discoverBanks(std::vector<fs::path> recent)
{
    std::vector<FoundBank> result;
    std::set<std::string> visited;
    auto visit = [](const fs::path &directory, auto each) {
        std::error_code error;
        for (fs::directory_iterator it(directory, fs::directory_options::skip_permission_denied, error), end;
             !error && it != end; it.increment(error))
        {
            std::error_code kind;
            each(*it, kind);
        }
    };
    auto scan = [&](const fs::path &directory, const std::string &label) {
        if (directory.empty())
            return;
        auto folder = directory.lexically_normal();
        if (!folder.has_filename() && folder != folder.root_path())
            folder = folder.parent_path();
        if (!visited.insert(lower(path_text(folder))).second)
            return;
        visit(folder, [&](const fs::directory_entry &file, std::error_code &error) {
            if (lower(path_text(file.path().extension())) == ".mbnk" && file.is_regular_file(error))
                result.push_back({file.path(), label, bankEventCount(file.path())});
        });
    };
    // Game installs, bank folders and registry keys are data: modules/ReAudition/audio_authoring/audio_profiles.json.
    const auto profiles = audioProfiles();
    auto games = [&](const fs::path &base, const std::string &source) {
        for (const auto &game : profiles.games)
            for (const auto &name : game.folders)
                for (const auto &banks : game.banks)
                    scan(base / fs::u8path(name) / fs::u8path(banks), source + " / " + game.label);
    };
    wchar_t buffer[32768]{};
    // Launcher libraries and registry rows of every game: RUT's one list of places (game-profiles.json), as every module.
    // The chosen game is the first; a game that RUT can build for goes by its name.
    auto installs = universal_game_candidates(false);
    if (const auto chosen = target_games::folder(); !chosen.empty())
        installs.insert(installs.begin(), path_text(chosen, false));
    for (const auto &candidate : installs)
    {
        const auto install = fs::u8path(candidate);
        const auto *known = target_games::recognise(install);
        for (const auto &game : profiles.games)
            for (const auto &banks : game.banks)
                scan(install / fs::u8path(banks),
                     known ? known->label : path_text(install.parent_path().filename()) + " / " + path_text(install.filename()));
    }
    for (const auto &library : steamLibraries())
        games(library / "steamapps/common", "Steam");

    // Both game-specific paths and client-wide install directories occur on EA/Origin.
    for (auto hive : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER})
    {
        for (DWORD view : {RRF_SUBKEY_WOW6432KEY, RRF_SUBKEY_WOW6464KEY})
        {
            auto registry = [&](const std::wstring &key, const std::wstring &name) -> fs::path {
                DWORD bytes = sizeof buffer;
                if (RegGetValueW(hive, (L"Software\\" + key).c_str(), name.c_str(),
                                 view | RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, buffer, &bytes) != ERROR_SUCCESS)
                    return {};
                fs::path folder(buffer);
                return folder.is_absolute() ? folder : fs::path{};
            };
            for (const auto &client : profiles.clients)
                for (const auto &name : profiles.clientValues)
                {
                    auto base = registry(client, name);
                    if (!base.empty())
                        games(base, "EA / Origin");
                }
            for (const auto &company : profiles.companies)
                for (const auto &game : profiles.games)
                    for (const auto &title : game.registry)
                        for (const auto &name : profiles.gameValues)
                        {
                            auto folder = registry(company + title, name);
                            if (folder.empty())
                                continue;
                            for (const auto &banks : game.banks)
                                scan(folder / fs::u8path(banks), "EA / " + game.label);
                        }
        }
    }
    for (const auto &folder : rsr::map::chosen_source_folders())
    {
        const auto label = "Chosen / " + path_text(folder.filename());
        scan(folder, label);
        for (const auto &game : profiles.games)
            for (const auto &banks : game.banks)
                scan(folder / fs::u8path(banks), label);
    }
    for (const auto &folder : recent)
        scan(folder, "Recent / " + path_text(folder.filename()));
    std::sort(result.begin(), result.end(), [](const FoundBank &a, const FoundBank &b) {
        return std::tie(a.install, a.path) < std::tie(b.install, b.path);
    });
    return result;
}
