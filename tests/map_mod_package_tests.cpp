#include <set>
// Authored filesystem/format fixtures. No proprietary assets or game launch.
#include "modules/ReBuild/map_mod_package.hpp"
#include "formats/wrap.hpp"
#include "foundation/guid.hpp"
#include "foundation/map_vpk_source.hpp"
#include "foundation/map_naming.hpp"
#include "foundation/map_pak_lists.hpp"
#include "modules/ReBuild/map_ai_settings.hpp"
#include "modules/ReBuild/map_cubemap_vtf.hpp"
#include "formats/map_bsp_job.hpp"
#include "foundation/core.hpp"
#include "formats/map_particle_precache.hpp"
#include <algorithm>
#include <chrono>
#include <fstream>
#include <stdexcept>
namespace rsr::map
{
namespace
{
using Path = std::filesystem::path;
void need(bool good, const std::string &why)
{
    if (!good)
        throw std::runtime_error(why);
}
void put(Bytes &b, std::size_t p, std::uint64_t v, unsigned n)
{
    for (unsigned j = 0; j < n; ++j)
        b.at(p + j) = std::uint8_t(v >> (j * 8));
}
void write(const Path &p, std::span<const std::uint8_t> b)
{
    std::ofstream f(p, std::ios::binary);
    f.write(reinterpret_cast<const char *>(b.data()), static_cast<std::streamsize>(b.size()));
    need(bool(f), "Fixture write failed");
}
void text(const Path &p, std::string_view s)
{
    write(p, {reinterpret_cast<const std::uint8_t *>(s.data()), s.size()});
}
Bytes read(const Path &p)
{
    return read_file(p);
}
Bytes rpak()
{
    std::string streams = "fixture.starpak";
    streams += '\0';
    std::size_t segment = 128 + streams.size(), page = segment + 16, asset = page + 12, payload = asset + 80;
    Bytes b(payload + 4);
    put(b, 0, 0x6b615052, 4);
    put(b, 4, 8, 2);
    put(b, 24, b.size(), 8);
    put(b, 48, b.size(), 8);
    put(b, 72, streams.size(), 2);
    put(b, 76, 1, 2);
    put(b, 78, 1, 2);
    put(b, 88, 1, 4);
    std::copy(streams.begin(), streams.end(), b.begin() + 128);
    put(b, segment + 4, 4, 4);
    put(b, segment + 8, 4, 8);
    put(b, page + 4, 4, 4);
    put(b, page + 8, 4, 4);
    put(b, asset, 0x123456789abcdef0ull, 8);
    put(b, asset + 24, 0xffffffff, 4);
    put(b, asset + 32, UINT64_MAX, 8);
    put(b, asset + 40, UINT64_MAX, 8);
    put(b, asset + 48, 1, 2);
    put(b, asset + 68, 4, 4);
    b[asset + 72] = 1;
    for (unsigned i = 0; i < 4; ++i)
        b[asset + 76 + i] = static_cast<std::uint8_t>("test"[i]);
    return b;
}
Bytes starpak()
{
    Bytes b(4124);
    put(b, 0, 0x6b505253, 4);
    put(b, 4, 1, 4);
    put(b, 4100, 4096, 8);
    put(b, 4108, 4, 8);
    put(b, 4116, 1, 8);
    return b;
}
}
// The same mod with its files in RPAKs: nothing under vpk, every file back out of the level package byte for byte.
static void test_rpak_route(MapModPackageOptions options, const Path &bsp_file)
{
    MapModPackageResult made;
    std::string error;
    options.file_store = MapFileStore::rpak;
    options.archive_map = true;
    need(!options.game_folder.empty(), "The RPAK route needs a stand-in game");
    const auto plugin = options.game_folder / "bin/x64_retail/plugins" / RpakOnlyMapsPlugin::file;
    std::filesystem::create_directories(plugin.parent_path());
    text(options.game_folder / "r5apex.exe", "x");
    need(!package_map_mod(options, made, error) && error.find(RpakOnlyMapsPlugin::file) != std::string::npos &&
             !std::filesystem::exists(options.destination_parent / path_utf8(options.mod_folder)),
         "An RPAK map mod was built for a game without the plugin: " + error);
    text(plugin, "x");
    // The plugin alone changes nothing: RPAK is a choice.
    auto standard = options;
    standard.file_store = MapModPackageOptions{}.file_store;
    standard.mod_folder += "_default";
    need(package_map_mod(standard, made, error), "Default map mod failed: " + error);
    need(std::filesystem::exists(made.output_directory / "vpk") && read_mod_requirements(made.output_directory).files.empty(),
         "The default map mod does not use VPKs");
    need(package_map_mod(options, made, error), "RPAK map mod failed: " + error);
    const auto &mod = made.output_directory;
    const auto paks = mod / map_layout_folder("pakFolder");
    need(!std::filesystem::exists(mod / "vpk"), "The RPAK route wrote a VPK folder");
    const auto wanted = read_mod_requirements(mod);
    need(wanted.plugins.size() == 1 && wanted.plugins[0].file == RpakOnlyMapsPlugin::file &&
             wanted.plugins[0].contract == RpakOnlyMapsPlugin::contract && wanted.files.size() == 2 &&
             wanted.files[0].with == options.map_name + ".rpak",
         "The mod does not declare the plugin and its files");
    const auto file = [&](const std::string &pak, const std::string &path) {
        const auto package = open_rpak(paks / path_utf8(pak));
        for (const auto &asset : package.assets)
            if (asset.guid == string_to_guid(path))
                return read_wrap(package, asset);
        throw std::runtime_error(pak + " does not hold " + path);
    };
    for (const auto &package : wanted.files)
        for (const auto &path : package.paths)
            need(!file(package.pak, path).empty(), "Empty file in an RPAK: " + path);
    need(file(map_files_pak_name(options.map_name), "maps/" + options.map_name + ".bsp") == read(bsp_file),
         "The map in the files package differs from the build");
    // A loose map would start without the plugin and fail later on the files it lacks.
    if (std::filesystem::exists(mod / "maps"))
        for (const auto &left : std::filesystem::directory_iterator(mod / "maps"))
            need(left.path().extension() != ".bsp" && left.path().extension() != ".ent",
                 "A packed map file also stayed loose");
    const auto directory = empty_vpk_directory();
    for (const auto context : RespawnMapVpkNaming::contexts)
        need(file(map_presence_pak_name(options.map_name),
                  "vpk/" + RespawnMapVpkNaming::dir_name(context, options.map_name)) ==
                 Bytes(directory.begin(), directory.end()),
             "The presence package lacks the empty VPK directory");
    const auto preload = read(mod / map_layout_folder("pakFolder") / "preload.rson");
    const std::string preloaded(preload.begin(), preload.end());
    need(preloaded.find(map_presence_pak_name(options.map_name)) != std::string::npos &&
             preloaded.find(map_files_pak_name(options.map_name)) == std::string::npos,
         "The game preloads the wrong packages");
}
static void test_plugin_state(const Path &root)
{
    // A game of the shipped profiles, with nothing in it but what the check reads.
    const auto game = root / "game", loader = game / "bin/x64_retail/plugins",
               managed = game / "bin/x64_retail/plugin-packages", mods = game / "mods";
    for (const auto &folder : {loader, managed, mods})
        std::filesystem::create_directories(folder);
    text(game / "r5apex.exe", "x");
    const auto loads = [&] { return plugin_state(mods, RpakOnlyMapsPlugin::file).loads; };
    need(!loads(), "An absent plugin counts as loaded");
    text(loader / RpakOnlyMapsPlugin::file, "x");
    need(loads(), "A plugin in the plugin folder does not count as loaded");
    std::filesystem::remove(loader / RpakOnlyMapsPlugin::file);
    text(loader / "PluginLoader.dll", "x");
    text(managed / RpakOnlyMapsPlugin::file, "x");
    text(managed / "plugins.txt", std::string("# ") + RpakOnlyMapsPlugin::file + "\n");
    need(!loads(), "A plugin that is turned off counts as loaded");
    text(managed / "plugins.txt", std::string("Other.dll\r\n") + RpakOnlyMapsPlugin::file + "\r\n");
    need(loads(), "A listed plugin does not count as loaded");
    std::filesystem::remove(managed / RpakOnlyMapsPlugin::file);
    need(!loads(), "A listed plugin without its DLL counts as loaded");
    text(managed / "ResourceEngine.dll", "x");
    text(managed / "plugins.txt", "ResourceEngine.dll\n");
    need(loads(), "A plugin inside a loaded pack does not count as loaded");
    text(managed / "plugin_parts.txt", "off ResourceRpakOnlyMaps\n");
    need(!loads(), "A part that is switched off counts as loaded");
}
void test_map_mod_package()
{
    test_map_ai_settings();
    // root stands in for the game's mods folder; rebuild backups must land beside it (fixture_base), never in it.
    auto fixture_base = std::filesystem::temp_directory_path() /
                        path_utf8("resource-map-mod-tests-" +
                                  std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    need(std::filesystem::create_directory(fixture_base), "Cannot reserve mod packaging fixture root");
    auto root = fixture_base / L"mods";
    need(std::filesystem::create_directory(root), "Cannot reserve mod packaging fixture mods folder");
    Editor editor;
    editor.add_box({-32, -32, -8}, {32, 32, 0}, "author/ground");
    editor.add_point_entity("info_player_start", {0, 0, 16});
    bsp::CandidateJobResult candidate;
    std::string error;
    need(bsp::compile_candidate(editor.document(), root / L"candidate", "mp_package_fixture", candidate, error), error);
    MapModPackageOptions options;
    options.candidate_directory = candidate.output_dir;
    options.destination_parent = root;
    options.mod_folder = "test_mod";
    options.map_name = "mp_package_fixture";
    options.map_version = "0.1.0";
    MapModPackageResult result;
    auto initial_ok = package_map_mod(options, result, error);
    need(initial_ok, "Initial mod assembly failed: " + error);
    need(result.published && !result.engine_ready && result.backup_directory.empty() && result.retained_staging.empty(),
         "Mod result publication/readiness mismatch");
    need(read(result.output_directory / L"maps/mp_package_fixture.bsp") ==
             read(candidate.output_dir / L"mp_package_fixture.bsp"),
         "Packaged BSP differs from candidate");
    need(read(result.output_directory / L"vpk/enable.txt") == Bytes{'1', '\n'}, "VPK activation marker absent");
    for (const char *context : {"client", "server"})
    {
        auto filename = "english" + std::string(context) + "_mp_package_fixture.bsp.pak000_dir.vpk";
        auto package = open_vpk(result.output_directory / L"vpk" / path_utf8(filename));
        // The map itself is not archived here, only the textures the game reads by name from the map's VPK.
        need(is_vpk_package(package) &&
                 std::any_of(package.assets.begin(), package.assets.end(),
                             [&](const Asset &asset) { return asset.name == map_cubemap_vtf_route(options.map_name); }) &&
                 std::all_of(package.assets.begin(), package.assets.end(),
                             [](const Asset &asset) {
                                 return asset.name.starts_with("materials/") && asset.name.ends_with(".vtf");
                             }),
             "Generated per-map VPK failed actual UT parser readback");
    }
    auto original_marker = read(result.output_directory / L"ReSourceMapMod.json");
    // Backups that earlier versions left behind: one of this map, one of this map with a user's file, one of another
    // map. The rebuild removes only the first.
    const auto backups = fixture_base / L"resource-map-mod-backups";
    const auto old_backup = backups / L"resource-map-mod-backup-1-1",
               edited_backup = backups / L"resource-map-mod-backup-1-2",
               other_backup = backups / L"resource-map-mod-backup-1-3";
    std::filesystem::create_directory(backups);
    std::filesystem::copy(result.output_directory, old_backup, std::filesystem::copy_options::recursive);
    std::filesystem::copy(result.output_directory, edited_backup, std::filesystem::copy_options::recursive);
    text(edited_backup / L"notes.txt", "mine");
    std::filesystem::create_directory(other_backup);
    text(other_backup / L"ReSourceMapMod.json", R"({"schema":"resource-map-mod-v1","map":"mp_other","files":[]})");
    options.map_version = "0.2.0";
    MapModPackageResult replaced;
    auto replace_ok = package_map_mod(options, replaced, error);
    need(replace_ok, "Owned replacement failed: " + error);
    need(replaced.published && replaced.backup_directory.empty(), "Rebuild did not overwrite the previous mod");
    need(!std::filesystem::exists(old_backup), "Rebuild kept an old backup of the same map");
    need(std::filesystem::exists(edited_backup / L"notes.txt") && std::filesystem::exists(other_backup),
         "Rebuild removed a backup it does not own");
    std::size_t kept_backups = 0;
    for ([[maybe_unused]] const auto &item : std::filesystem::directory_iterator(backups))
        ++kept_backups;
    need(kept_backups == 2, "Rebuild left a backup behind");
    std::filesystem::remove_all(backups);
    // A numbered earlier build goes once a newer one is published, unless the open map or a changed file is in it.
    const auto numbered = [&](const wchar_t *leaf) {
        std::filesystem::copy(candidate.output_dir, root / leaf, std::filesystem::copy_options::recursive);
        return root / leaf;
    };
    const auto plain = numbered(L"mp_package_fixture_2"), opened = numbered(L"mp_package_fixture_3"),
               changed = numbered(L"mp_package_fixture_4");
    text(changed / L"notes.txt", "mine");
    std::vector<std::string> build_notes;
    bsp::remove_superseded_builds(candidate.output_dir, "mp_package_fixture", opened / L"mp_package_fixture.map",
                                  build_notes);
    need(!std::filesystem::exists(plain) && std::filesystem::exists(opened) && std::filesystem::exists(changed) &&
             std::filesystem::exists(candidate.output_dir) && build_notes.size() == 1,
         "Earlier builds were not cleaned up as intended");
    std::filesystem::remove_all(opened);
    std::filesystem::remove_all(changed);
    for (const auto &item : std::filesystem::directory_iterator(root))
        need(item.path().filename().wstring().rfind(L"resource-map-mod-backup", 0) != 0,
             "Rebuild backup was left inside the mods folder (duplicate mod id)");
    need(read(replaced.output_directory / L"ReSourceMapMod.json") != original_marker,
         "Map version metadata did not update");
    text(root / L"unowned.txt", "preserve");
    std::filesystem::create_directory(root / L"unowned");
    text(root / L"unowned/keep.txt", "keep");
    // Lenient checks publish and report a warning containing `warning` instead of refusing.
    auto warned = [&](const MapModPackageOptions &request, const char *label, const char *warning) {
        MapModPackageResult done;
        need(package_map_mod(request, done, error), std::string("Lenient package check refused: ") + label + ": " + error);
        need(std::any_of(done.warnings.begin(), done.warnings.end(),
                         [&](const std::string &w) { return w.find(warning) != std::string::npos; }),
             std::string("Lenient package check did not warn: ") + label);
        return done;
    };
    auto rejected = [&](MapModPackageOptions bad, const char *label) {
        MapModPackageResult failed;
        need(!package_map_mod(bad, failed, error) && !error.empty(),
             std::string("Unsafe mod package request accepted: ") + label);
        need(read(root / L"unowned/keep.txt") == Bytes{'k', 'e', 'e', 'p'},
             "Packaging failure changed unrelated folder");
    };
    auto bad = options;
    bad.mod_folder = "unowned";
    rejected(bad, "unowned-target");
    bad = options;
    bad.map_name = "mp_different";
    rejected(bad, "receipt-map-mismatch");
    bad = options;
    bad.mod_folder = "CON";
    rejected(bad, "reserved-device");
    bad = options;
    bad.destination_parent = candidate.output_dir;
    rejected(bad, "input-output-overlap");
    bad = options;
    bad.map_version = "bad\"value";
    bad.mod_folder = "version_escape_mod";
    {
        auto escaped = warned(bad, "version-escaping", "mod.vdf cannot hold");
        auto vdf = read(escaped.output_directory / L"mod.vdf");
        need(std::string(vdf.begin(), vdf.end()).find("bad'value") != std::string::npos,
             "Escaped mod version was not written as reported");
    }
    test_plugin_state(fixture_base);
    {
        // A rebuild into the same folder replaces the whole earlier build, also files the new one no longer has.
        const auto folder = candidate.output_dir;
        const auto partitions = [&] {
            std::set<std::string> found;
            for (const auto &item : std::filesystem::directory_iterator(folder))
                if (item.path().extension() == ".ent")
                    found.insert(item.path().filename().string());
            return found;
        };
        const auto before = partitions();
        const auto plain_map = editor.document();
        Editor with_door;
        with_door.add_box({-32, -32, -8}, {32, 32, 0}, "author/ground");
        with_door.add_point_entity("info_player_start", {0, 0, 16});
        with_door.add_point_entity("prop_door", {0, 0, 16});
        bsp::CandidateJobResult rebuilt;
        need(bsp::compile_candidate(with_door.document(), folder, "mp_package_fixture", rebuilt, error), error);
        need(partitions().size() > before.size(), "The fixture's door did not add an entity file");
        text(folder / L"mp_package_fixture_older.ent", "left by a build before that");
        text(folder / L"notes.txt", "mine");
        std::filesystem::create_directories(folder / L"mod/mine");
        text(folder / L"mod/mine/keep.txt", "mine");
        need(bsp::compile_candidate(plain_map, folder, "mp_package_fixture", rebuilt, error), error);
        need(partitions() == before, "A rebuild kept entity files of an earlier build");
        need(std::filesystem::exists(folder / L"notes.txt") && std::filesystem::exists(folder / L"mod/mine/keep.txt"),
             "A rebuild removed files no build wrote");
        const auto made = warned(options, "foreign-file", "notes.txt");
        need(!std::filesystem::exists(made.output_directory / L"notes.txt"), "A foreign file went into the mod");
        std::filesystem::remove(folder / L"notes.txt");
        std::filesystem::remove_all(folder / L"mod/mine");
    }
    bad = options;
    bad.mod_folder = "rpak_mod";
    bad.game_folder = fixture_base / "rpak_game";
    test_rpak_route(bad, candidate.output_dir / L"mp_package_fixture.bsp");
    std::atomic_bool cancel{true};
    bad = options;
    bad.cancel = &cancel;
    rejected(bad, "cancellation");
    auto package_path = root / L"fixture.rpak", stream_path = root / L"fixture.starpak";
    write(package_path, rpak());
    write(stream_path, starpak());
    need(open_rpak(package_path).assets.size() == 1, "Synthetic nonempty RPAK fixture is invalid");
    options.mod_folder = "assets_mod";
    options.curated_assets = {package_path, stream_path};
    MapModPackageResult assets;
    auto asset_ok = package_map_mod(options, assets, error);
    need(asset_ok, "Curated package assembly failed: " + error);
    // The installed RPAK declares its STARPAK where the mod installs it; everything after the stream table is as supplied.
    const auto supplied_rpak = read(package_path), installed = read(assets.output_directory / L"paks/Win64/fixture.rpak");
    const auto declared = std::string(RespawnModLayout::mods) + "assets_mod/paks/Win64/fixture.starpak";
    const auto table = [](const Bytes &b) { return std::size_t(b[72] | b[73] << 8); };
    need(assets.rpaks == 1 && table(installed) == declared.size() + 1 &&
             std::string(installed.begin() + 128, installed.begin() + 128 + std::ptrdiff_t(declared.size())) == declared &&
             std::equal(installed.begin() + 128 + std::ptrdiff_t(table(installed)), installed.end(),
                        supplied_rpak.begin() + 128 + std::ptrdiff_t(table(supplied_rpak)), supplied_rpak.end()) &&
             read(assets.output_directory / L"paks/Win64/fixture.starpak") == read(stream_path),
         "Curated package payload changed");
    // An added package loads with the map, unless it was added for every map.
    const auto listed = [&](const MapModPackageResult &made, const std::string &route) {
        const auto path = made.output_directory / path_utf8(route);
        const auto bytes = std::filesystem::exists(path) ? read(path) : Bytes{};
        return std::string(bytes.begin(), bytes.end());
    };
    const auto preload_route = map_layout_folder("pakFolder") + PakLists::preload_file;
    const auto level_rows = level_paks(listed(assets, own_level_list("assets_mod", options.map_name)));
    need(listed(assets, preload_route).empty() && level_rows.size() == 1 && level_rows[0].name == "fixture.rpak" &&
             level_rows[0].context == PakContext::client &&
             assets.receipt_json.find("\"every_map_paks\":[]") != std::string::npos,
         "A package of the map does not load with the map alone");
    auto global = options;
    global.mod_folder = "global_mod";
    std::swap(global.curated_assets, global.every_map_assets);
    MapModPackageResult global_made;
    need(package_map_mod(global, global_made, error), "A package for every map failed: " + error);
    need(preload_paks(listed(global_made, preload_route)) == std::vector<std::string>{"fixture.rpak"} &&
             listed(global_made, own_level_list("global_mod", options.map_name)).empty() &&
             global_made.receipt_json.find("\"every_map_paks\":[\"fixture.rpak\"]") != std::string::npos,
         "A package for every map is not preloaded");
    bad = options;
    bad.mod_folder = "missing_stream";
    bad.curated_assets = {package_path};
    warned(bad, "missing-explicit-starpak", "was not supplied");
    bad = options;
    bad.mod_folder = "duplicate_asset";
    bad.curated_assets.push_back(package_path);
    rejected(bad, "duplicate-asset");
    auto invalid = rpak();
    put(invalid, 80, 1, 2);
    write(root / L"chain.rpak", invalid);
    bad = options;
    bad.mod_folder = "chain_input";
    bad.curated_assets = {root / L"chain.rpak", stream_path};
    rejected(bad, "implicit-chain");
    auto excessive = rpak();
    put(excessive, 88, 262145, 4);
    write(root / L"oversized.rpak", excessive);
    bad = options;
    bad.mod_folder = "oversized_metadata";
    bad.curated_assets = {root / L"oversized.rpak", stream_path};
    rejected(bad, "oversized-declared-assets");
    Editor particle_editor;
    particle_editor.add_box({-32, -32, -8}, {32, 32, 0}, "author/ground");
    auto emitter = particle_editor.add_point_entity("info_particle_system", {0, 0, 8});
    need(particle_editor.set_entity_property(emitter, "effect_name", "synthetic_fixture"),
         "Cannot set synthetic particle effect");
    bsp::CandidateJobOptions particle_options;
    particle_options.particle_precache = [](const Document &, std::string_view map,
                                            bsp::CandidatePrecacheOutput &output, std::string &) {
        ParticlePrecachePlan plan;
        plan.map_name = std::string(map);
        plan.mod_id = bsp::default_map_mod_id(map);
        plan.callback_name = "synthetic_fixture_callback";
        plan.providers_ready = plan.precache_scripts_ready = true;
        plan.effects.push_back({"synthetic_fixture", {1}, true, false});
        plan.providers.push_back({0x123456789abcdef0ull, "efct", "synthetic_fixture", 0, 0});
        auto filename = particle_precache_script_filename(plan.mod_id, plan.map_name);
        std::string source = "// Authored packaging-only fixture; never executed.\n";
        plan.files.push_back({"scripts/vscripts/" + filename, Bytes(source.begin(), source.end())});
        plan.files.push_back({"scripts/vscripts/scripts.rson", Bytes(source.begin(), source.end())});
        output.map_name = plan.map_name;
        output.mod_id = plan.mod_id;
        output.effects = 1;
        output.providers_ready = output.scripts_ready = true;
        output.manifest_json = particle_precache_manifest(plan);
        for (const auto &file : plan.files)
            output.files.push_back({file.path, file.bytes});
        return true;
    };
    bsp::CandidateJobResult particle_candidate;
    need(bsp::compile_candidate(particle_editor.document(), root / L"particle_candidate", "mp_particle_package",
                                particle_candidate, error, particle_options),
         "Synthetic particle candidate failed: " + error);
    auto particle_request = options;
    particle_request.candidate_directory = particle_candidate.output_dir;
    particle_request.map_name = "mp_particle_package";
    particle_request.mod_folder = "particle_mod";
    particle_request.curated_assets.clear();
    particle_request.mod_folder = "particle_nocontract_mod";
    warned(particle_request, "particle-contract-missing", "No particle residency contract");
    particle_request.mod_folder = "particle_mod";
    auto contract = [&](const std::string &mode, const std::string &guid, const std::string &map) {
        return std::string("{\"schema\":\"resource-map-particle-residency-v1\",\"map\":") + json_string(map) +
               ",\"mod_id\":" + json_string(bsp::default_map_mod_id("mp_particle_package")) +
               ",\"mode\":" + json_string(mode) + ",\"caller_attested\":true,\"provider_guids\":[" + json_string(guid) +
               "]}";
    };
    auto contract_path = root / L"particle-contract.json";
    particle_request.particle_residency_contract = contract_path;
    text(contract_path, contract("known-resident", "0000000000000001", "mp_particle_package"));
    particle_request.mod_folder = "particle_guid_mod";
    warned(particle_request, "particle-guid-mismatch", "is not in the residency contract");
    particle_request.mod_folder = "particle_mod";
    text(contract_path, contract("known-resident", "123456789abcdef0", "mp_wrong_map"));
    rejected(particle_request, "particle-scope-mismatch");
    text(contract_path, contract("isolated-packages", "123456789abcdef0", "mp_particle_package"));
    rejected(particle_request, "unsupported-isolation-proof");
    text(contract_path, contract("known-resident", "123456789abcdef0", "mp_particle_package"));
    MapModPackageResult particle_mod;
    auto particle_ok = package_map_mod(particle_request, particle_mod, error);
    need(particle_ok, "Explicit attested particle package failed: " + error);
    need(std::filesystem::exists(particle_mod.output_directory / L"scripts/vscripts/scripts.rson") &&
             std::filesystem::exists(particle_mod.output_directory / L"particle-precache.json") &&
             !std::filesystem::exists(particle_mod.output_directory / L"mod"),
         "Particle mod/ artifact prefix was not stripped");
    auto descriptor = read(particle_mod.output_directory / L"mod.vdf");
    need(std::string(descriptor.begin(), descriptor.end()).find(bsp::default_map_mod_id("mp_particle_package")) !=
             std::string::npos,
         "SDK callback mod ID differs from mod.vdf");
    auto corrupt = read(candidate.output_dir / L"mp_package_fixture.bsp");
    corrupt[0] ^= 1;
    write(candidate.output_dir / L"mp_package_fixture.bsp", corrupt);
    bad = options;
    bad.mod_folder = "corrupt_candidate";
    bad.curated_assets.clear();
    rejected(bad, "candidate-integrity");
    // All fixture directories/staging/backups remain for diagnosis. No recursive
    // removal, antivirus changes or proprietary source reads occur in this test.
}
}
