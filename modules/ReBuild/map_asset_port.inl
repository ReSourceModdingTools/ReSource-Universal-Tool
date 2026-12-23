// Included by the headless isolation command. Only converted RPAK8 providers
// enter isolation. Source VPK and RPak payloads are never copied into a mod.
#include "formats/map_audio_entities.hpp"
#include "formats/map_audio_point.hpp"
#include "formats/workflow_bridge.hpp"
#include "foundation/map_material_binding.hpp"
#include "formats/map_material_names.hpp"
#include "foundation/guid.hpp"
#include "foundation/universal.hpp"
#include <rapidjson/document.h>
#include <map>
#include <iostream>
#include <set>
#include <cstring>
#include <algorithm>

namespace rsr::map::asset_port
{
struct Options
{
    fs::path profile, work;
    std::vector<fs::path> sources, banks;
};

std::string normalized(std::string s)
{
    std::replace(s.begin(), s.end(), '\\', '/');
    return lower(std::move(s));
}

using Json = rapidjson::Value;
std::string value(const Json &v)
{
    if (!v.IsString() || !v.GetStringLength() || v.GetStringLength() != strlen(v.GetString()))
        throw Error("Invalid asset profile string");
    return v.GetString();
}

void validate(const Json &p)
{
    if (!p.IsObject())
        throw Error("Expected an asset port profile");
    for (auto key : {"schema", "target", "world_suffix", "physics", "material_policy", "model_routes", "events",
                     "material_version"})
        if (!p.HasMember(key))
            throw Error(std::string("Missing asset profile field ") + key);
    if (value(p["schema"]) != "resource-map-asset-port-v1" || value(p["target"]) != "apex-s3" ||
        !p["material_version"].IsUint() || !p["model_routes"].IsArray() || !p["events"].IsObject())
        throw Error("Unsupported asset port profile");
    for (auto key : {"world_suffix", "physics", "material_policy"})
        value(p[key]);
    for (auto &row : p["model_routes"].GetArray())
    {
        if (!row.IsArray() || row.Size() != 4)
            throw Error("Invalid model route");
        for (auto &item : row.GetArray())
            value(item);
    }
}

struct Roots
{
    std::set<std::string> models;
    std::map<std::uint64_t, std::string> materials;
};

Roots collect(Document &doc, const Json &profile, const std::set<std::string> &events)
{
    std::set<std::uint64_t> point_ids;
    Roots roots;
    const auto suffix = value(profile["world_suffix"]);
    auto material = [&](std::string &name) {
        auto key = normalized(name);
        while (map::MapMaterialNames::strip_front(key, map::map_material_names().source_prefixes))
        {
        }
        if (isolation_tool_surface(key))
            return;
        if (key.ends_with(suffix))
            key.resize(key.size() - suffix.size());
        else
            map::MapMaterialNames::strip_back(key, map::map_material_names().world_suffix());
        WorldMaterialBindingPlan plan;
        std::string why;
        if (!plan_world_material_bindings(std::vector<std::string>{key}, plan, why))
            throw Error(why);
        auto path = map::map_material_names().asset_prefix() + key + suffix + map::map_material_names().packed;
        roots.materials.emplace(string_to_guid(path), path);
        name = key;
    };
    for (auto &e : doc.entities)
    {
        auto cls = lower(e.property("classname"));
        if (cls == "resource_water_volume")
        {
            auto water = e.property("water_material");
            material(water);
            e.set_property("water_material", water);
        }
        auto model = normalized(e.property("model"));
        if (!model.empty() && model.front() != '*')
        {
            checked_relative(model);
            std::string target;
            for (auto &route : profile["model_routes"].GetArray())
            {
                auto prefix = value(route[0]), ext = value(route[1]);
                if (model.starts_with(prefix) && model.ends_with(ext) && model.size() > prefix.size() + ext.size())
                {
                    if (!target.empty())
                        throw Error("Ambiguous model route for " + model);
                    target = value(route[2]) + model.substr(prefix.size(), model.size() - prefix.size() - ext.size()) +
                             value(route[3]);
                }
            }
            if (target.empty())
                throw Error("No model route for " + model);
            checked_relative(target);
            roots.models.insert(model);
            e.set_property("model", target);
        }
        for (auto &brush : e.brushes)
            for (auto &face : brush.faces)
                material(face.material);
        if (auto spec = find_audio_entity(cls))
            for (auto &field : spec->fields)
            {
                if (field.kind != AudioFieldKind::Event)
                    continue;
                const auto key = !spec->event_keys.empty() && field.key == spec->event_keys.front()
                                     ? point_audio::field(e)
                                     : field.key;
                auto event = e.property(key);
                if (event.empty())
                    continue;
                auto &aliases = profile["events"];
                if (aliases.HasMember(event.c_str()))
                    event = value(aliases[event.c_str()]);
                if (cls == "ambient_generic" && (!events.contains(event) || (key == "soundName" && event.size() > 63)))
                {
                    if (point_ids.empty())
                        for (const auto &name : events)
                            point_ids.insert(point_audio::sound_id(name));
                    const auto lookup = key == "soundName" ? point_audio::client_name(event) : std::string_view(event);
                    if (!point_ids.contains(point_audio::sound_id(lookup)))
                        throw Error("Unresolved point sound " + event);
                }
                else if (!events.contains(event))
                    throw Error("Unresolved target Miles event " + event);
                e.set_property(std::string(key), event);
            }
    }
    for (auto &terrain : doc.terrains)
    {
        std::set<std::size_t> used;
        for (auto &tri : terrain.triangles)
        {
            if (tri.material >= terrain.materials.size())
                throw Error("Invalid terrain material index");
            if (used.insert(tri.material).second)
                material(terrain.materials[tri.material]);
        }
    }
    return roots;
}

std::vector<PortingSelection> select_roots(const Roots &roots, std::span<const Package> sources, unsigned version)
{
    std::map<std::string, PortingSelection> matches;
    for (std::size_t i = 0; i < sources.size(); ++i)
    {
        auto &p = sources[i];
        bool vpk = lower(p.format).find("vpk") != std::string::npos;
        for (std::size_t j = 0; j < p.assets.size(); ++j)
        {
            auto &a = p.assets[j];
            std::string key;
            if (vpk)
            {
                key = normalized(a.name);
                if (!roots.models.contains(key))
                    continue;
            }
            else
            {
                auto it = roots.materials.find(a.guid);
                if (it == roots.materials.end())
                    continue;
                key = it->second;
                if (a.type != "matl" || a.version != version)
                    throw Error("Wrong material profile for " + key);
            }
            if (!matches.emplace(key, PortingSelection{i, j}).second)
                throw Error("Ambiguous asset " + key);
        }
    }
    std::vector<PortingSelection> result;
    auto add = [&](const std::string &key) {
        auto it = matches.find(key);
        if (it == matches.end())
            throw Error("Missing source asset " + key);
        result.push_back(it->second);
    };
    for (auto &name : roots.models)
        add(name);
    for (auto &entry : roots.materials)
        add(entry.second);
    // RPak dependency slots include shaders and other material links. Select
    // only texture providers here and leave shader translation to RePort.
    std::set<std::uint64_t> dependencies;
    for (auto root : result)
    {
        auto &asset = sources[root.package].assets[root.asset];
        if (asset.type == "matl")
            for (auto guid : asset.dependencies)
                if (guid)
                    dependencies.insert(guid);
    }
    std::set<std::uint64_t> textures;
    for (std::size_t i = 0; i < sources.size(); ++i)
    {
        auto &assets = sources[i].assets;
        for (std::size_t j = 0; j < assets.size(); ++j)
        {
            auto &asset = assets[j];
            if (asset.type != "txtr" || !dependencies.contains(asset.guid))
                continue;
            if (!textures.insert(asset.guid).second)
                throw Error("Ambiguous texture " + hex64(asset.guid));
            result.push_back({i, j});
        }
    }
    return result;
}

void convert(Document &doc, const Options &options, const std::string &map, std::vector<fs::path> &providers)
{
    if (auto problem = rsr::map::map_name_problem(map); !problem.empty())
        throw Error(problem);
    if (options.profile.empty() || fs::file_size(options.profile) > 1024 * 1024)
        throw Error("Missing or oversized port profile");
    auto data = read_file(options.profile);
    rapidjson::Document profile;
    profile.Parse(reinterpret_cast<const char *>(data.data()), data.size());
    if (profile.HasParseError())
        throw Error("Malformed asset port profile");
    validate(profile);
    std::set<std::string> events;
    for (auto &path : options.banks)
    {
        auto bank = open_audio_package(path);
        for (auto &a : bank.assets)
            if (a.type == "miles_event")
                events.insert(a.name);
    }
    auto roots = collect(doc, profile, events);
    if (roots.models.empty() && roots.materials.empty())
        return;
    if (options.work.empty())
        throw Error("Asset port needs --port-work NEW_DIRECTORY");
    auto work = fs::absolute(options.work);
    std::vector<std::string> args = {"porting",
                                     "port",
                                     "--target",
                                     value(profile["target"]),
                                     "--physics",
                                     value(profile["physics"]),
                                     "--material-policy",
                                     value(profile["material_policy"]),
                                     "--deduplicate",
                                     "--pack",
                                     "--json",
                                     "--name",
                                     map,
                                     "--output",
                                     path_text(work / "converted", false)};
    for (auto &path : providers)
        args.insert(args.end(), {"--target-package", path_text(fs::canonical(path), false)});
    {
        std::vector<Package> sources;
        for (auto &input : options.sources)
        {
            auto path = fs::canonical(input);
            auto ext = lower(path_text(path.extension()));
            if (ext == ".vpk")
                sources.push_back(open_vpk(path));
            else if (ext == ".rpak")
            {
                sources.push_back(open_rpak(path));
                args.insert(args.end(), {"--source-package", path_text(path, false)});
            }
            else
                throw Error("Expected source VPK or RPAK");
        }
        auto selected = select_roots(roots, sources, profile["material_version"].GetUint());
        wchar_t exe[32768];
        auto length = GetModuleFileNameW(nullptr, exe, 32768);
        if (!length || length >= 32768)
            throw Error("Cannot locate RUT reader");
        if (!fs::create_directory(work))
            throw Error("Port work directory must be fresh");
        auto request = write_porting_request(work / "selection.json", sources, selected, exe);
        args.insert(args.end(), {"--request", path_text(request, false)});
    }
    // Reserve stdout for the isolation publication receipt.
    struct WorkerOutput
    {
        std::streambuf *previous = std::cout.rdbuf(std::cerr.rdbuf());
        ~WorkerOutput() { std::cout.rdbuf(previous); }
    } redirect;
    if (universal_run(args) != 0)
        throw Error("RUT porting worker failed. See --port-work for the request");
    auto before = providers.size();
    for (auto &file : fs::recursive_directory_iterator(work / "converted"))
    {
        if (file.is_regular_file() && lower(path_text(file.path().extension())) == ".rpak")
        {
            // Material and texture descriptors also use .rpak names.
            if (file.file_size() >= 128 && read_range(file.path(), 0, 4) == Bytes{'R', 'P', 'a', 'k'})
                providers.push_back(file.path());
        }
    }
    if (before == providers.size())
        throw Error("Port produced no native packages");
}
}
