#include "foundation/map_mod_rpak_only.hpp"
#include "formats/wrap.hpp"
#include "foundation/map_vpk_source.hpp"
#include "foundation/runtime_settings.hpp"
#include "rapidjson/document.h"
#include <algorithm>
#include <array>
#include <sstream>
namespace rsr::map
{
namespace
{
using Path = std::filesystem::path;
using V = rapidjson::Value;
std::string text(const V &object, const char *key)
{
    const auto it = object.FindMember(key);
    return it != object.MemberEnd() && it->value.IsString()
               ? std::string(it->value.GetString(), it->value.GetStringLength())
               : std::string();
}
bool regular(const Path &path)
{
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec);
}
rapidjson::Document parse(const Path &path)
{
    const auto bytes = read_file(path);
    rapidjson::Document d;
    d.Parse<rapidjson::kParseValidateEncodingFlag>(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    if (d.HasParseError() || !d.IsObject())
        throw Error(path_text(path) + " is not a valid JSON object");
    return d;
}
// A line of the plugin list that is neither blank nor a comment.
std::vector<std::string> listed_plugins(const Path &listing)
{
    std::vector<std::string> out;
    if (!regular(listing))
        return out;
    const auto bytes = read_file(listing);
    std::string all(bytes.begin(), bytes.end());
    if (all.starts_with("\xef\xbb\xbf"))
        all.erase(0, 3);
    std::istringstream lines(all);
    for (std::string line; std::getline(lines, line);)
    {
        const auto from = line.find_first_not_of(" \t\r"), to = line.find_last_not_of(" \t\r");
        if (from != line.npos && line[from] != '#')
            out.push_back(lower(line.substr(from, to - from + 1)));
    }
    return out;
}
// Whether the lines switch this plugin on or off: "on NAME" or "off NAME", the last one counts.
bool switched_on(const std::vector<std::string> &lines, std::string file, bool usual)
{
    const auto stem = [](std::string name) { return name.ends_with(".dll") ? name.substr(0, name.size() - 4) : name; };
    file = stem(lower(file));
    for (const auto &line : lines)
    {
        std::istringstream words(line.substr(0, line.find('#')));
        std::string state, name;
        words >> state >> name;
        if ((state == "on" || state == "off") && stem(name) == file)
            usual = state == "on";
    }
    return usual;
}
}
std::vector<PluginPack> packs_with(std::string_view plugin_file)
{
    const auto dll = [](const rapidjson::Document &d) {
        const auto files = d.FindMember("files");
        return files != d.MemberEnd() && files->value.IsArray() && !files->value.Empty() && files->value[0].IsString()
                   ? std::string(files->value[0].GetString())
                   : std::string();
    };
    std::vector<PluginPack> out;
    for (const auto &folder : tool_folders())
    {
        if (!regular(folder / "plugin.json"))
            continue;
        const auto pack = parse(folder / "plugin.json");
        const auto parts = pack.FindMember("parts");
        if (parts == pack.MemberEnd() || !parts->value.IsArray())
            continue;
        for (const auto &part : parts->value.GetArray())
        {
            if (!part.IsObject())
                continue;
            const auto own = folder.parent_path() / path_utf8(text(part, "plugin")) / "plugin.json";
            if (!regular(own) || lower(dll(parse(own))) != lower(std::string(plugin_file)))
                continue;
            const auto on = part.FindMember("on");
            out.push_back({dll(pack), on == part.MemberEnd() || !on->value.IsBool() || on->value.GetBool()});
        }
    }
    return out;
}
namespace
{
std::string plugins_json()
{
    return std::string("[{\"file\":") + json_string(RpakOnlyMapsPlugin::file) +
           ",\"contract\":" + std::to_string(RpakOnlyMapsPlugin::contract) + "}]";
}
}
PluginState plugin_state(const Path &inside, std::string_view plugin_file)
{
    std::vector<rapidjson::Document> profiles;
    for (const auto &folder : tool_folders())
        if (regular(folder / "game-profiles.json"))
            profiles.push_back(parse(folder / "game-profiles.json"));
    std::error_code ec;
    auto folder = std::filesystem::absolute(inside, ec).lexically_normal();
    for (; !inside.empty() && !folder.empty(); folder = folder.parent_path())
    {
        for (const auto &d : profiles)
        {
            const auto games = d.FindMember("games");
            if (games == d.MemberEnd() || !games->value.IsObject())
                continue;
            for (const auto &game : games->value.GetObject())
            {
                if (!game.value.IsObject())
                    continue;
                const auto executable = text(game.value, "executable"), managed = text(game.value, "pluginDir");
                if (executable.empty() || managed.empty() || !regular(folder / path_utf8(executable)))
                    continue;
                PluginState out;
                out.game = folder;
                const auto loader = game.value.FindMember("pluginLoader");
                const bool has_loader = loader != game.value.MemberEnd() && loader->value.IsObject();
                const auto direct = folder / path_utf8(has_loader ? text(loader->value, "dir") : managed);
                const auto listing = text(game.value, "pluginListing");
                // Without its loader DLL the listing is never read: the game loads the plugin folder itself.
                const bool listed =
                    !listing.empty() && has_loader && regular(direct / path_utf8(text(loader->value, "file")));
                const auto place = listed ? folder / path_utf8(managed) : direct;
                const auto names = listed ? listed_plugins(place / path_utf8(listing)) : std::vector<std::string>{};
                const auto problem = [&](const std::string &name) -> std::string {
                    if (!regular(place / path_utf8(name)))
                        return "is not installed";
                    if (listed && std::find(names.begin(), names.end(), lower(name)) == names.end())
                        return "is installed but not in " + listing;
                    return {};
                };
                out.problem = problem(std::string(plugin_file));
                if (!out.problem.empty())
                    for (const auto &pack : packs_with(plugin_file))
                    {
                        if (!problem(pack.file).empty())
                            continue;
                        const auto states = listed_plugins(place / "plugin_parts.txt");
                        out.problem = switched_on(states, std::string(plugin_file), pack.on)
                                          ? std::string()
                                          : "is switched off in " + pack.file;
                        break;
                    }
                out.loads = out.problem.empty();
                return out;
            }
        }
        if (folder == folder.parent_path())
            break;
    }
    return {{}, false, "no game was found for this folder"};
}
std::string plugin_problem(std::string_view what, std::string_view plugin_file, const PluginState &state)
{
    if (state.loads)
        return {};
    // A mod names the plugins it needs by file; people know this one by its label.
    const auto name = plugin_file == RpakOnlyMapsPlugin::file
                          ? std::string(RpakOnlyMapsPlugin::label) + " (" + std::string(plugin_file) + ")"
                          : std::string(plugin_file);
    return std::string(what) + " needs the plugin " + name +
           (state.game.empty() ? ", but " + state.problem : ", which " + state.problem + ". Install it in ReDeploy") + ".";
}
std::string map_presence_pak_name(std::string_view map)
{
    return std::string(map) + "_presence.rpak";
}
std::string map_files_pak_name(std::string_view map)
{
    return std::string(map) + "_files.rpak";
}
std::vector<std::string> map_presence_routes(std::string_view map)
{
    std::vector<std::string> out;
    for (const auto context : RespawnMapVpkNaming::contexts)
        out.push_back("vpk/" + RespawnMapVpkNaming::dir_name(context, map));
    return out;
}
std::span<const std::uint8_t> empty_vpk_directory()
{
    // Signature, version, tree size 2, no data; then the 2 bytes of a tree without entries.
    static constexpr std::array<std::uint8_t, 18> bytes{0x34, 0x12, 0xaa, 0x55, 2, 0, 3, 0, 2,
                                                        0,    0,    0,    0,    0, 0, 0, 0, 0};
    return bytes;
}
Bytes map_presence_pak(std::string_view map, std::uint64_t created)
{
    const auto directory = empty_vpk_directory();
    std::vector<WrapSource> sources;
    for (auto &route : map_presence_routes(map))
        sources.push_back({std::move(route), Bytes(directory.begin(), directory.end())});
    return write_wrap_pak(sources, created);
}
std::string map_mod_plugin_requirement_json()
{
    return plugins_json();
}
std::string mod_requirements_json(std::span<const ModRpakContents> packages)
{
    std::string out = "{\n  \"format\": \"resource-mod-requirements-v1\",\n  \"plugins\": " + plugins_json() +
                      ",\n  \"files\": [";
    for (std::size_t i = 0; i < packages.size(); ++i)
    {
        out += std::string(i ? "," : "") + "\n    {\"pak\": " + json_string(packages[i].pak) +
               (packages[i].with.empty() ? std::string() : ", \"with\": " + json_string(packages[i].with)) + ", \"paths\": [";
        for (std::size_t j = 0; j < packages[i].paths.size(); ++j)
            out += std::string(j ? ", " : "") + json_string(packages[i].paths[j]);
        out += "]}";
    }
    return out + "\n  ]\n}\n";
}
ModRequirements read_mod_requirements(const Path &mod)
{
    ModRequirements out;
    const auto path = mod / mod_requirements_file;
    if (!regular(path))
        return out;
    const auto d = parse(path);
    if (text(d, "format") != "resource-mod-requirements-v1")
        throw Error(path_text(path) + " is in a format this version of RUT does not know");
    if (const auto rows = d.FindMember("plugins"); rows != d.MemberEnd() && rows->value.IsArray())
        for (const auto &row : rows->value.GetArray())
        {
            if (!row.IsObject() || text(row, "file").empty())
                throw Error(path_text(path) + " names a plugin without a file");
            const auto contract = row.FindMember("contract");
            out.plugins.push_back(
                {text(row, "file"), contract != row.MemberEnd() && contract->value.IsUint() ? contract->value.GetUint() : 0});
        }
    if (const auto rows = d.FindMember("files"); rows != d.MemberEnd() && rows->value.IsArray())
        for (const auto &row : rows->value.GetArray())
        {
            if (!row.IsObject() || !row.HasMember("paths") || !row["paths"].IsArray())
                throw Error(path_text(path) + " has a package without its paths");
            ModRpakContents files{text(row, "pak"), {}, text(row, "with")};
            for (const auto &name : row["paths"].GetArray())
                if (name.IsString())
                    files.paths.emplace_back(name.GetString(), name.GetStringLength());
            out.files.push_back(std::move(files));
        }
    return out;
}
std::vector<std::string> missing_mod_plugins(const Path &mod)
{
    std::vector<std::string> out;
    for (const auto &plugin : read_mod_requirements(mod).plugins)
        if (auto problem = plugin_problem("This mod", plugin.file, plugin_state(mod, plugin.file)); !problem.empty())
            out.push_back(std::move(problem));
    return out;
}
}
