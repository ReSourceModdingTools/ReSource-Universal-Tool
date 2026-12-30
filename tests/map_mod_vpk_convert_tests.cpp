// Authored mod fixtures in a temporary folder. No game files.
#include "formats/wrap.hpp"
#include "foundation/core.hpp"
#include "foundation/crc32.hpp"
#include "foundation/guid.hpp"
#include "foundation/map_naming.hpp"
#include "foundation/map_pak_lists.hpp"
#include "foundation/map_vpk_source.hpp"
#include "modules/ReBuild/map_mod_package.hpp"
#include "foundation/map_mod_rpak_only.hpp"
#include "modules/ReBuild/map_mod_vpk_convert.hpp"
#include <algorithm>
#include <chrono>
#include <fstream>
#include <map>
#include <rapidjson/document.h>
namespace rsr
{
Bytes resident_model_fixture(std::uint32_t first, std::uint32_t second, std::uint64_t slab_extra);
}
namespace rsr::map
{
namespace
{
using Files = std::map<std::string, Bytes>;
constexpr const char *map_name = "mp_convert_fixture";
void need(bool good, const std::string &why)
{
    if (!good)
        throw Error("Map mod VPK conversion test: " + why);
}
Bytes bytes(std::string_view text)
{
    return Bytes(text.begin(), text.end());
}
void write(const fs::path &path, const Bytes &data)
{
    fs::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
    file.close();
    need(bool(file), "fixture write failed");
}
// Every file and folder below root; folders have a trailing slash and no bytes.
Files snapshot(const fs::path &root)
{
    Files out;
    for (const auto &item : fs::recursive_directory_iterator(root))
    {
        const auto name = path_text(item.path().lexically_relative(root));
        if (item.is_directory())
            out[name + "/"];
        else
            out[name] = read_file(item.path());
    }
    return out;
}
// A stored Respawn VPK directory and its archive, with entries of up to 2 chunks.
std::pair<Bytes, Bytes> vpk(const Files &members)
{
    Bytes tree, data;
    const auto word = [](Bytes &to, std::uint64_t value, unsigned width) {
        for (unsigned i = 0; i < width; ++i)
            to.push_back(std::uint8_t(value >> (8 * i)));
    };
    const auto token = [&](std::string_view value) {
        tree.insert(tree.end(), value.begin(), value.end());
        tree.push_back(0);
    };
    for (const auto &[name, content] : members)
    {
        const auto path = path_utf8(name);
        token(path_text(path.extension()).substr(1));
        token(path_text(path.parent_path()));
        token(path_text(path.stem()));
        word(tree, crc32_of(content, 0), 4);
        word(tree, 0, 2);
        const auto first = (content.size() + 1) / 2;
        for (const auto &[at, count] : {std::pair{std::size_t(0), first}, std::pair{first, content.size() - first}})
        {
            if (!count)
                continue;
            word(tree, 0, 2), word(tree, 257, 4), word(tree, 0, 2);
            word(tree, data.size() + at, 8), word(tree, count, 8), word(tree, count, 8);
        }
        word(tree, 0xffff, 2);
        data.insert(data.end(), content.begin(), content.end());
        token(""), token("");
    }
    token("");
    Bytes directory;
    word(directory, RespawnMapVpkNaming::dir_signature, 4), word(directory, RespawnMapVpkNaming::dir_version, 4);
    word(directory, tree.size(), 4), word(directory, 0, 4);
    directory.insert(directory.end(), tree.begin(), tree.end());
    return {directory, data};
}
std::string pak_route(const std::string &name)
{
    return map_layout_folder("pakFolder") + name;
}
std::string vpk_route(const std::string &name)
{
    return "vpk/" + name;
}
struct Fixture
{
    fs::path base, mod;
    Files members, files;
    // Files of the mod, before install() writes them with their receipt.
    explicit Fixture(const std::string &name)
    {
        static const auto stamp = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        base = fs::temp_directory_path() / path_utf8("resource-map-mod-convert-" + stamp) / path_utf8(name);
        mod = base / L"mods" / L"fixture_mod";
        Bytes large(300000);
        for (std::size_t i = 0; i < large.size(); ++i)
            large[i] = std::uint8_t(i * 31 + i / 251);
        members[map_layout_path("bsp", map_name)] = large;
        members["materials/maps/" + std::string(map_name) + "/screen.vmt"] =
            bytes("\"UnlitGeneric\"\n{\n\"$basetexture\" \"maps/screen\"\n}\n");
        members["scripts/aisettings/npc_fixture.txt"] = bytes("x");
        archive("client", members), archive("server", members);
        files[vpk_route("enable.txt")] = bytes("1\n");
        files[map_layout_path("bsp", map_name)] = large;
        const std::vector<WrapSource> authored{{"scripts/fixture_base.txt", bytes("kept")}};
        files[pak_route(std::string(map_name) + ".rpak")] = write_wrap_pak(authored, 1);
        const std::vector<WrapSource> extra{{"scripts/fixture_extra.txt", bytes("extra")}};
        files[pak_route("fixture_extra.rpak")] = write_wrap_pak(extra, 1);
        files[pak_route("preload.rson")] = bytes("Paks:\n[\n    \"fixture_extra.rpak\"\n]\n");
        files["mod.vdf"] = bytes("\"Mod\"\n{\n}\n");
    }
    void archive(std::string_view context, const Files &content)
    {
        auto [directory, data] = vpk(content);
        if (content.empty())
        {
            const auto empty = empty_vpk_directory();
            directory.assign(empty.begin(), empty.end());
        }
        files[vpk_route(RespawnMapVpkNaming::dir_name(context, map_name))] = directory;
        files[vpk_route(RespawnMapVpkNaming::archive_name(context, map_name, 0))] = data;
    }
    fs::path plugin() const { return base / "bin/x64_retail/plugins" / RpakOnlyMapsPlugin::file; }
    void install()
    {
        // A stand-in for the game around the mods folder, with the plugin; the check reads only the names.
        write(base / "r5apex.exe", bytes("x"));
        write(plugin(), bytes("x"));
        std::string rows;
        for (const auto &[path, data] : files)
        {
            write(mod / path_utf8(path), data);
            rows += (rows.empty() ? "" : ",") + std::string("{\"path\":") + json_string(path) +
                    ",\"bytes\":" + std::to_string(data.size()) + ",\"sha256\":" + json_string(sha256_hex(data)) + "}";
        }
        write(mod / path_utf8(MapModReceipt::file),
              bytes("{\"schema\":" + json_string(MapModReceipt::schema) + ",\"map\":" + json_string(map_name) +
                    ",\"map_version\":\"0.1.0\",\"engine_ready\":false,\"files\":[" + rows +
                    "],\"marker_self_hashed\":false,\"warnings\":[]}\n"));
    }
    MapModVpkConvertResult accept(bool dry_run = false) const
    {
        MapModVpkConvertResult result;
        std::string error;
        need(convert_map_mod_vpks(mod, result, error, dry_run), "conversion failed: " + error);
        return result;
    }
    void refuse(const std::string &expected) const
    {
        const auto before = snapshot(base);
        MapModVpkConvertResult result;
        std::string error;
        need(!convert_map_mod_vpks(mod, result, error) && !result.converted, "accepted: " + expected);
        need(error.find(expected) != error.npos, "expected \"" + expected + "\", got \"" + error + "\"");
        need(snapshot(base) == before, "a refused conversion changed files: " + expected);
    }
    ~Fixture()
    {
        std::error_code ec;
        fs::remove_all(base, ec);
        fs::remove(base.parent_path(), ec); // only when empty
    }
};
rapidjson::Document receipt_of(const fs::path &mod)
{
    const auto text = read_file(mod / path_utf8(MapModReceipt::file));
    rapidjson::Document json;
    json.Parse(reinterpret_cast<const char *>(text.data()), text.size());
    need(!json.HasParseError() && json.IsObject(), "receipt is not JSON");
    return json;
}
// The receipt lists exactly the files on disk, with their hashes. Returns the packages in its order.
std::vector<std::string> check_receipt(const fs::path &mod)
{
    auto disk = snapshot(mod);
    need(disk.erase(MapModReceipt::file) == 1, "no receipt");
    std::erase_if(disk, [](const auto &item) { return item.first.ends_with('/'); });
    std::vector<std::string> paks;
    const auto json = receipt_of(mod);
    for (const auto &row : json["files"].GetArray())
    {
        const std::string path = row["path"].GetString();
        const auto found = disk.find(path);
        need(found != disk.end() && row["bytes"].GetUint64() == found->second.size() &&
                 row["sha256"].GetString() == sha256_hex(found->second),
             "receipt does not match the disk: " + path);
        if (path.ends_with(".rpak"))
            paks.push_back(path_text(path_utf8(path).filename()));
        disk.erase(found);
    }
    need(disk.empty(), "a file is not in the receipt");
    return paks;
}
void check_file(const Package &pak, const std::string &path, const Bytes &expected)
{
    const auto found = std::ranges::find(pak.assets, string_to_guid(path), &Asset::guid);
    need(found != pak.assets.end() && read_wrap(pak, *found) == expected, "wrong file in the pak: " + path);
}
void test_convert()
{
    Fixture f("convert");
    f.install();
    fs::remove(f.plugin());
    f.refuse("Install it in ReDeploy");
    fs::remove(f.base / "r5apex.exe");
    f.refuse("no game was found");
    write(f.base / "r5apex.exe", bytes("x"));
    write(f.plugin(), bytes("x"));
    // The installed level pak is a hard link to build output, as the packager makes it.
    const auto level = f.mod / path_utf8(pak_route(std::string(map_name) + ".rpak")), output = f.base / L"output.rpak";
    fs::create_hard_link(level, output);
    const auto before = snapshot(f.base);
    const auto planned = f.accept(true);
    need(!planned.converted && !planned.already && planned.members == f.members.size() && planned.loose_copies == 1 &&
             snapshot(f.base) == before,
         "a dry run changed files or miscounted");

    const auto earlier = snapshot(f.mod);
    const auto result = f.accept();
    need(result.converted && result.map == map_name && result.members == f.members.size() &&
             result.loose_copies == 1 && result.vpk_files == 5 && result.warnings.empty(),
         "wrong result");
    need(!fs::exists(f.mod / L"vpk"), "the VPK folder is still there");
    need(read_file(output) == before.at("output.rpak") && read_file(level) == before.at("output.rpak"),
         "the level pak was written to");
    need(!fs::exists(f.mod / L"maps"), "the loose copy of the packed map is still there");
    {
        const auto pak = open_rpak(f.mod / path_utf8(pak_route(map_files_pak_name(map_name))));
        need(pak.assets.size() == f.members.size(), "wrong number of files in the files pak");
        for (const auto &[path, data] : f.members)
            check_file(pak, path, data);
        const auto presence = open_rpak(f.mod / path_utf8(pak_route(map_presence_pak_name(map_name))));
        const auto empty = empty_vpk_directory();
        for (const auto &route : map_presence_routes(map_name))
            check_file(presence, route, Bytes(empty.begin(), empty.end()));
    }
    const auto paks = check_receipt(f.mod);
    need(!paks.empty() && paks.back() == map_presence_pak_name(map_name), "the presence pak is not last in the receipt");
    // preload.rson lists the receipt's packages in order, without the level pak the engine opens itself.
    std::string preload = "Paks:\n[\n";
    for (const auto &pak : paks)
        if (pak != std::string(map_name) + ".rpak" && pak != map_files_pak_name(map_name))
            preload += "    \"" + pak + "\"\n";
    need(read_file(f.mod / path_utf8(pak_route("preload.rson"))) == bytes(preload + "]\n"), "wrong preload.rson");
    need(receipt_of(f.mod).HasMember("requires_plugins"), "the receipt does not name the plugin");
    const auto requirements = read_mod_requirements(f.mod);
    need(requirements.plugins.size() == 1 && requirements.plugins[0].file == RpakOnlyMapsPlugin::file &&
             requirements.files.size() == 2 && requirements.files[0].paths.size() == f.members.size() &&
             requirements.files[0].pak == map_files_pak_name(map_name) &&
             requirements.files[0].with == std::string(map_name) + ".rpak" && requirements.files[1].with.empty() &&
             requirements.files[1].paths == map_presence_routes(map_name),
         "wrong plugin requirements");

    // The backup is the whole earlier mod, beside the mods folder.
    need(result.backup_directory.parent_path() == map_mod_backup_root(f.mod.parent_path()) &&
             snapshot(result.backup_directory) == earlier,
         "the backup is not the earlier mod");
    const auto converted = snapshot(f.base);
    const auto again = f.accept();
    need(again.already && !again.converted && snapshot(f.base) == converted, "a second run was not a no-op");
}
void test_empty_vpk()
{
    Fixture f("empty");
    f.archive("client", {}), f.archive("server", {});
    f.files.erase(pak_route("fixture_extra.rpak"));
    f.files.erase(pak_route("preload.rson"));
    f.install();
    const auto level = path_utf8(pak_route(std::string(map_name) + ".rpak"));
    const auto before = read_file(f.mod / level);
    const auto result = f.accept();
    need(result.converted && !result.members && !fs::exists(f.mod / L"vpk") && read_file(f.mod / level) == before,
         "an empty VPK was not removed cleanly");
    need(read_file(f.mod / path_utf8(pak_route("preload.rson"))) ==
             bytes("Paks:\n[\n    \"" + map_presence_pak_name(map_name) + "\"\n]\n"),
         "preload.rson was not made");
    check_receipt(f.mod);
}
void test_union_and_own_files()
{
    Fixture f("union");
    auto server = f.members;
    server.erase("scripts/aisettings/npc_fixture.txt");
    server["scripts/server_only.txt"] = bytes("server");
    f.archive("server", server);
    // The packager's level pak without assets: a version 8 header with the file size in its 2 size fields.
    Bytes header(128);
    for (const auto &[at, value] : {std::pair{0, 'R'}, {1, 'P'}, {2, 'a'}, {3, 'k'}, {4, '\x08'}, {24, '\x80'}, {48, '\x80'}})
        header[std::size_t(at)] = std::uint8_t(value);
    f.files[pak_route(std::string(map_name) + ".rpak")] = header;
    f.install();
    write(f.mod / L"vpk" / L"notes.txt", bytes("mine"));
    const auto result = f.accept();
    need(result.converted && result.members == f.members.size() + 1, "client and server files were not joined");
    need(result.warnings.size() == 1 && read_file(f.mod / L"vpk" / L"notes.txt") == bytes("mine") &&
             fs::exists(f.mod / L"vpk" / L"enable.txt"),
         "a user's file in the VPK folder was not respected");
}
void test_loose_and_no_level_pak()
{
    // A loose file that differs from the packed one stays, and a missing level pak is made: the files depend on it.
    Fixture f("loose");
    f.files[map_layout_path("bsp", map_name)] = bytes("another map");
    f.files.erase(pak_route(std::string(map_name) + ".rpak"));
    f.install();
    const auto result = f.accept();
    need(result.converted && !result.loose_copies && result.warnings.size() == 1 &&
             read_file(f.mod / path_utf8(map_layout_path("bsp", map_name))) == bytes("another map"),
         "a loose file with other content was not respected");
    need(open_rpak(f.mod / path_utf8(pak_route(std::string(map_name) + ".rpak"))).assets.empty(),
         "no level pak was made");
    check_receipt(f.mod);
}
void test_refusals()
{
    {
        Fixture f("different");
        auto server = f.members;
        server["scripts/aisettings/npc_fixture.txt"] = bytes("y");
        f.archive("server", server);
        f.install();
        f.refuse("different versions of scripts/aisettings/npc_fixture.txt");
    }
    {
        Fixture f("same-name");
        const std::vector<WrapSource> authored{{"scripts/fixture_own.txt", bytes("other")}};
        f.files[pak_route(map_files_pak_name(map_name))] = write_wrap_pak(authored, 1);
        f.install();
        f.refuse("already has a package with this name");
    }
    // Any file that would be replaced or removed, changed at the same size.
    for (const auto &route : {pak_route(std::string(map_name) + ".rpak"), pak_route("preload.rson"),
                              vpk_route("enable.txt"), vpk_route(RespawnMapVpkNaming::archive_name("client", map_name, 0))})
    {
        Fixture f("changed");
        f.install();
        auto changed = f.files.at(route);
        changed.back() ^= 1;
        write(f.mod / path_utf8(route), changed);
        f.refuse("was changed after RUT built the mod");
    }
    {
        Fixture f("unlisted");
        f.install();
        write(f.mod / path_utf8(mod_requirements_file), bytes("{}"));
        f.refuse("not in the mod receipt");
    }
    {
        Fixture f("foreign");
        f.install();
        write(f.mod / path_utf8(MapModReceipt::file), bytes("{\"schema\":\"another-tool\"}"));
        f.refuse("not a map mod RUT built");
    }
}
void test_rollback()
{
    Fixture f("rollback");
    f.install();
    {
        // An open file that does not share deletion cannot be moved. The receipt goes last, so all else is undone.
        std::ifstream hold(f.mod / path_utf8(MapModReceipt::file), std::ios::binary);
        need(bool(hold), "cannot hold the receipt open");
        f.refuse("Cannot move");
    }
    need(f.accept().converted, "the mod could not be converted after a rollback");
}
MapModRepairResult repaired(const Fixture &f, bool dry_run = false)
{
    MapModRepairResult result;
    std::string error;
    need(repair_map_mod(f.mod, result, error, dry_run), "the repair failed: " + error);
    return result;
}
std::string text_of(const fs::path &path)
{
    const auto data = read_file(path);
    return {data.begin(), data.end()};
}
void test_list_text()
{
    const std::string list = "// mine\r\nPaks:\r\n[\r\n    \"A.rpak\",\r\n    b.rpak // kept\r\n    \"c.rpak\"\r\n]\r\nOther: 1\r\n";
    need(preload_paks(list) == std::vector<std::string>{"A.rpak", "b.rpak", "c.rpak"}, "a preload list was misread");
    need(preload_without(list, {"a.rpak", "c.rpak"}) ==
             "// mine\r\nPaks:\r\n[\r\n    b.rpak // kept\r\n]\r\nOther: 1\r\n",
         "taking packages out changed other text");
    need(preload_without(preload_list({"a.rpak"}), {"a.rpak"}).empty(), "an empty preload list was kept");
    need(preload_without("Paks: [ a.rpak b.rpak ]", {"a.rpak"}) == "Paks: [ b.rpak ]", "a list on 1 line was damaged");
    const std::string level = "\"LevelSet\"\n{\n\t\"Fog\" { \"PakList\" \"no\" }\n\t\"PakList\"\n\t{\n\t\t\"own.rpak\" \"0\"\n\t}\n}\n";
    const auto both = level_list_with(level, {{"new.rpak", PakContext::both}, {"OWN.rpak", PakContext::client}});
    const auto rows = level_paks(both);
    need(rows.size() == 2 && rows[0].name == "own.rpak" && rows[0].context == PakContext::server &&
             rows[1].name == "new.rpak" && rows[1].context == PakContext::both &&
             both.find("\"Fog\" { \"PakList\" \"no\" }") != both.npos,
         "rows were not added to a level list as they should");
    need(level_paks(level_list_with("LevelSet { Fog { A 1 } }", {{"n.rpak", PakContext::client}})).size() == 1,
         "a level file without a list did not get one");
    bool refused = false;
    try
    {
        level_list_with("\"LevelSet\" {", {{"n.rpak", PakContext::client}});
    }
    catch (const Error &)
    {
        refused = true;
    }
    need(refused, "a damaged level file was changed");
}
void test_repair()
{
    const auto own_list = own_level_list("fixture_mod", map_name), preload = pak_route("preload.rson");
    {
        // An earlier mod: every package loads on every map. The mod keeps nothing global, so the preload list goes.
        Fixture f("repair");
        f.install();
        const auto before = snapshot(f.base);
        need(!repaired(f, true).repaired && snapshot(f.base) == before, "a dry run of the repair changed files");
        const auto earlier = snapshot(f.mod);
        const auto result = repaired(f);
        need(result.repaired && result.map_paks == std::vector<std::string>{"fixture_extra.rpak"} &&
                 !fs::exists(f.mod / path_utf8(preload)),
             "the package still loads on every map");
        const auto rows = level_paks(text_of(f.mod / path_utf8(own_list)));
        need(rows.size() == 1 && rows[0].name == "fixture_extra.rpak" && rows[0].context == PakContext::client,
             "the package does not load with its map");
        check_receipt(f.mod);
        need(receipt_of(f.mod)["every_map_paks"].Empty() && snapshot(result.backup_directory) == earlier,
             "the repair declared the wrong packages or kept no backup");
        const auto pak = f.mod / path_utf8(pak_route("fixture_extra.rpak"));
        need(mod_loads_pak(f.mod, pak, map_name) && !mod_loads_pak(f.mod, pak, {}) &&
                 !mod_loads_pak(f.mod, pak, "mp_another"),
             "the lists are read wrongly");
        const auto done = snapshot(f.base);
        need(repaired(f).already && snapshot(f.base) == done, "a second repair was not a no-op");
        // A conversion afterwards declares its own package for every map.
        need(f.accept().converted && receipt_of(f.mod)["every_map_paks"].Size() == 1, "conversion after repair failed");
        need(repaired(f).already, "a converted mod needs repair");
    }
    {
        // Converted first: the package that shows the map to the game stays global.
        Fixture f("repair-converted");
        f.install();
        need(f.accept().converted, "conversion failed");
        need(repaired(f).repaired &&
                 preload_paks(text_of(f.mod / path_utf8(preload))) ==
                     std::vector<std::string>{map_presence_pak_name(map_name)},
             "a package every map needs was moved");
        check_receipt(f.mod);
    }
    {
        // The user's own rows, his level list and a dedicated server's packages.
        Fixture f("repair-own");
        const std::string server = "paks/Win64_server/";
        f.files[server + "fixture_extra.rpak"] = f.files[pak_route("fixture_extra.rpak")];
        f.files[server + "preload.rson"] = f.files[preload];
        f.install();
        write(f.mod / path_utf8(preload), bytes("Paks:\n[\n    \"fixture_extra.rpak\"\n    \"mine.rpak\"\n]\n"));
        write(f.mod / path_utf8(shared_level_list(map_name)), bytes("\"LevelSet\"\n{\n\t\"Mine\" \"1\"\n}\n"));
        const auto result = repaired(f);
        need(preload_paks(text_of(f.mod / path_utf8(preload))) == std::vector<std::string>{"mine.rpak"} &&
                 !fs::exists(f.mod / path_utf8(server + "preload.rson")),
             "a row of the user's was lost");
        const auto list = text_of(f.mod / path_utf8(shared_level_list(map_name)));
        const auto rows = level_paks(list);
        need(rows.size() == 1 && rows[0].context == PakContext::both && list.find("\"Mine\" \"1\"") != list.npos &&
                 !fs::exists(f.mod / path_utf8(own_list)) && result.warnings.size() == 1,
             "the user's level list was not kept and used");
        need(fs::exists(result.backup_directory / path_utf8(shared_level_list(map_name))),
             "the user's level list is not in the backup");
        for (const auto &row : receipt_of(f.mod)["files"].GetArray())
            need(std::string(row["path"].GetString()) != shared_level_list(map_name), "a file of the user's was claimed");
    }
    {
        // Work done on the mod after RUT built it: a new model package, and copies for a dedicated server. The map has a
        // name that is no longer given to new maps.
        Fixture f("repair-changed");
        f.install();
        const auto pak = pak_route("fixture_extra.rpak");
        const std::string server = "paks/Win64_server/";
        const auto faulty = resident_model_fixture(4096, 1000, 0), good = resident_model_fixture(4096, 1000, 3096);
        for (const auto &route : {pak, server + "fixture_extra.rpak"})
            write(f.mod / path_utf8(route), faulty);
        write(f.mod / path_utf8(server + "preload.rson"), f.files[preload]);
        const auto receipt = f.mod / path_utf8(MapModReceipt::file);
        auto text = text_of(receipt);
        const std::string earlier = "mp_pve_fixture", field = std::string("\"map\":\"") + map_name;
        const auto at = text.find(field);
        need(at != text.npos, "the fixture's receipt has another form");
        write(receipt, bytes(text.replace(at, field.size(), "\"map\":\"" + earlier)));
        const auto result = repaired(f);
        need(result.model_paks.size() == 2 && read_file(f.mod / path_utf8(pak)) == good &&
                 read_file(f.mod / path_utf8(server + "fixture_extra.rpak")) == good,
             "a package that was changed later was not repaired");
        const auto rows = level_paks(text_of(f.mod / path_utf8(own_level_list("fixture_mod", earlier))));
        need(rows.size() == 1 && rows[0].context == PakContext::both &&
                 preload_paks(text_of(f.mod / path_utf8(server + "preload.rson"))).empty(),
             "the server's copy still loads on every map");
        for (const auto &row : receipt_of(f.mod)["files"].GetArray())
            if (const std::string route = row["path"].GetString(); route == pak)
                need(sha256_hex(faulty) != row["sha256"].GetString() && sha256_hex(good) != row["sha256"].GetString(),
                     "the receipt hides that the package was changed");
            else
                need(!route.starts_with(server), "a file of the user's was claimed");
        need(read_file(result.backup_directory / path_utf8(pak)) == faulty && repaired(f).already,
             "no backup was kept, or the repair is not complete");
    }
    {
        // A package that was added to the mod later: only its declaration moves it, before or after the first repair.
        Fixture f("repair-declared");
        f.install();
        const std::string late = "fixture_late.rpak";
        write(f.mod / path_utf8(pak_route(late)), resident_model_fixture(4096, 1000, 3096));
        auto names = preload_paks(text_of(f.mod / path_utf8(preload)));
        names.push_back(late);
        write(f.mod / path_utf8(preload), bytes(preload_list(names)));
        const auto lists = [&](std::string_view where) {
            const auto file = f.mod / path_utf8(preload); // goes away with its last package
            const auto global = fs::exists(file) ? preload_paks(text_of(file)) : std::vector<std::string>{};
            const auto level = level_paks(text_of(f.mod / path_utf8(own_level_list("fixture_mod", map_name))));
            const bool with_map = std::ranges::any_of(level, [&](const LevelPak &pak) { return pak.name == late; });
            need((std::ranges::find(global, late) != global.end()) == !with_map, "the package is in 2 lists or in none");
            return with_map == (where == "map");
        };
        const auto first = repaired(f);
        need(lists("every map") && std::ranges::any_of(first.warnings, [&](const auto &w) { return w.find(late) != w.npos; }),
             "a package without a declaration was moved or not reported");
        MapModRepairResult result;
        std::string error;
        const auto before = snapshot(f.base);
        need(!repair_map_mod(f.mod, result, error, false, {"not_there.rpak"}) && snapshot(f.base) == before,
             "a package that is not in the mod was accepted");
        need(repair_map_mod(f.mod, result, error, false, {late}) && result.map_paks == std::vector{late} && lists("map"),
             "the declared package did not move: " + error);
        need(repair_map_mod(f.mod, result, error, false, {late}) && result.already, "a second declaration changed the mod");
    }
    {
        Fixture f("repair-rollback");
        f.install();
        const auto before = snapshot(f.base);
        MapModRepairResult result;
        std::string error;
        {
            std::ifstream hold(f.mod / path_utf8(MapModReceipt::file), std::ios::binary);
            need(!repair_map_mod(f.mod, result, error) && error.find("Cannot move") != error.npos,
                 "a repair that cannot finish succeeded: " + error);
        }
        need(snapshot(f.base) == before, "a failed repair changed the mod");
        need(run_map_mod_repair(std::vector<std::string>{"--mods", path_text(f.base / L"mods")}) == 0 &&
                 !fs::exists(f.mod / path_utf8(preload)),
             "a mods folder was not repaired");
    }
}
void test_cli()
{
    Fixture f("cli");
    f.install();
    write(f.base / L"mods" / L"other_mod" / L"mod.vdf", bytes("x"));
    const auto mods = path_text(f.base / L"mods");
    const auto before = snapshot(f.base);
    need(run_map_mod_vpk_convert(std::vector<std::string>{"--mods", mods, "--dry-run"}) == 0 &&
             snapshot(f.base) == before,
         "the dry run of a mods folder failed");
    need(run_map_mod_vpk_convert(std::vector<std::string>{}) == 2 &&
             run_map_mod_vpk_convert(std::vector<std::string>{"--mod", mods, "--mods", mods}) == 2,
         "wrong arguments were accepted");
    need(run_map_mod_vpk_convert(std::vector<std::string>{"--mods", mods}) == 0 && !fs::exists(f.mod / L"vpk"),
         "a mods folder was not converted");
}
}
void test_map_mod_vpk_convert()
{
    test_convert();
    test_empty_vpk();
    test_union_and_own_files();
    test_loose_and_no_level_pak();
    test_refusals();
    test_rollback();
    test_list_text();
    test_repair();
    test_cli();
}
}
