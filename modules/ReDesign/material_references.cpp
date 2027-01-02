// Material reference library: made from the packages of the installed game, never shipped.
#include "formats/material_references.hpp"
#include "formats/asset_locator.hpp"
#include "formats/material.hpp"
#include "foundation/map_vpk_source.hpp"
#include "foundation/map_parallel.hpp"
#include "foundation/runtime_settings.hpp"
#include "rapidjson/document.h"
#include "rapidjson/stringbuffer.h"
#include "rapidjson/writer.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#undef GetObject // rapidjson has a member of that name
#include <algorithm>
#include <charconv>
#include <condition_variable>
#include <fstream>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>
#include <tuple>
#include <unordered_map>
namespace rsr
{
namespace
{
constexpr const char *cache_schema = "rut-material-references-v1";
// The material with the most textures shows the shader best; the name decides between equals.
bool shows_better(const MaterialReferenceGroup &a, const MaterialReferenceGroup &b)
{
    return std::tuple(b.textures.size(), std::string_view(a.material), a.guid) <
           std::tuple(a.textures.size(), std::string_view(b.material), b.guid);
}
void add_line(std::string &text, const std::string &line)
{
    text += (text.empty() ? "" : "\n") + line;
}
std::uint64_t hex_guid(const rapidjson::Value &v)
{
    std::uint64_t guid = 0;
    if (v.IsString())
        std::from_chars(v.GetString(), v.GetString() + v.GetStringLength(), guid, 16);
    return guid;
}
bool inside(const fs::path &file, const fs::path &folder)
{
    const auto parts = [](const fs::path &p) {
        std::vector<std::string> out;
        for (const auto &part : fs::absolute(p).lexically_normal())
            if (!part.empty())
                out.push_back(lower(path_text(part)));
        return out;
    };
    const auto a = parts(file), b = parts(folder);
    return a.size() > b.size() && std::equal(b.begin(), b.end(), a.begin());
}
struct Library
{
    std::mutex mutex;
    std::condition_variable finished;
    std::shared_ptr<const MaterialReferences> references;
    MaterialReferencesStatus status;
    std::uint64_t index_version = 0; // the installed asset index the library was made from
    bool started = false, running = false;
};
Library &library()
{
    // Never destroyed: the detached reader may still be running when static destruction runs at exit.
    static Library &value = *new Library;
    return value;
}
// Packages of the installed game that hold materials.
std::set<fs::path> material_packages(const AssetLocator &index)
{
    const auto game = map::environment_game_folder();
    std::map<fs::path, bool> wanted;
    const auto names = index.names_of_type("matl");
    index.each_holder(names, [&](std::size_t, const fs::path &package, std::string_view, std::string_view type) {
        if (type != "matl")
            return;
        const auto [at, first] = wanted.try_emplace(package, false);
        if (first)
            at->second = base_game_package(package) && (game.empty() || inside(package, game));
    });
    std::set<fs::path> out;
    for (const auto &[package, use] : wanted)
        if (use)
            out.insert(package);
    return out;
}
// Adds the packages that hold the shader set and the textures of each reference.
void find_reference_packages(const AssetLocator &index, MaterialReferences &references)
{
    std::vector<std::uint64_t> ids;
    for (const auto &r : references)
    {
        ids.push_back(r.group.shader_set);
        ids.insert(ids.end(), r.group.textures.begin(), r.group.textures.end());
    }
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    const auto found = index.find_guids(ids);
    std::unordered_map<std::uint64_t, const LocatorLookup *> by_guid;
    for (std::size_t i = 0; i < ids.size(); ++i)
        by_guid.emplace(ids[i], &found.at(i));
    for (auto &r : references)
    {
        r.packages = {r.package};
        const auto holder = [&](std::uint64_t guid) -> fs::path {
            const auto &copies = by_guid.at(guid)->candidates;
            if (copies.empty())
                return {};
            for (const auto &have : r.packages)
                for (const auto &copy : copies)
                    if (copy.source.package == have)
                        return have;
            r.packages.push_back(copies.front().source.package);
            return r.packages.back();
        };
        r.shader_package = holder(r.group.shader_set);
        for (const auto guid : r.group.textures)
            holder(guid);
        // Shader stages can be shared through the game's common package.
        std::error_code ec;
        if (const auto common = r.package.parent_path() / "common.rpak";
            std::find(r.packages.begin(), r.packages.end(), common) == r.packages.end() && fs::is_regular_file(common, ec))
            r.packages.push_back(common);
    }
}
void read_library(Library &lib)
{
    std::shared_ptr<const MaterialReferences> references;
    std::string failure, notice;
    std::uint64_t index_version = 0;
    try
    {
        std::string why;
        const auto index = wait_installed_asset_index(&why);
        index_version = installed_asset_index_status().version;
        if (!index)
            throw Error(why);
        const auto file = workspace_root() / "cache" / "material-references.json";
        const auto known = load_material_reference_packages(file);
        const auto packages = material_packages(*index);
        if (packages.empty())
            throw Error("The game folder has no packages with materials. Check the game folder in Settings.");
        MaterialReferencePackages current;
        std::vector<fs::path> changed;
        for (const auto &path : packages)
        {
            std::error_code ec;
            MaterialReferencePackage package;
            package.size = fs::file_size(path, ec);
            if (!ec)
                package.modified = std::int64_t(fs::last_write_time(path, ec).time_since_epoch().count());
            const auto key = path_text(path);
            const auto old = known.find(key);
            if (!ec && old != known.end() && old->second.size == package.size &&
                old->second.modified == package.modified)
                current.emplace(key, old->second);
            else
            {
                changed.push_back(path);
                current.emplace(key, std::move(package));
            }
        }
        if (!changed.empty())
        {
            std::mutex mutex;
            std::set<std::string> read;
            LocatorScanOptions options;
            options.retain = [&](Package &&package, std::uint64_t) {
                auto groups = material_reference_groups(package);
                std::lock_guard lock(mutex);
                const auto at = current.find(path_text(package.path));
                if (at == current.end())
                    throw Error("The package was opened under another path");
                at->second.groups = std::move(groups.groups);
                at->second.problems = std::move(groups.problems);
                read.insert(at->first);
            };
            AssetLocator reader(fs::path{}); // only opens the packages; its own index is never saved
            const auto progress = reader.scan(changed, options, {}, [&](const LocatorProgress &now) {
                std::lock_guard lock(lib.mutex);
                lib.status.done = now.completed;
                lib.status.total = changed.size();
            });
            for (const auto &error : progress.errors)
                add_line(notice, error);
            for (const auto &path : changed)
                if (!read.contains(path_text(path)))
                    current.erase(path_text(path)); // tried again next time
        }
        for (const auto &[path, package] : current)
            for (const auto &problem : package.problems)
                add_line(notice, path + ": " + problem);
        if (!changed.empty() || known.size() != current.size())
            try
            {
                save_material_reference_packages(file, current);
            }
            catch (const std::exception &e)
            {
                add_line(notice, std::string("The material library could not be saved, so the next start reads the game "
                                             "materials again: ") +
                                     e.what());
            }
        auto merged = merge_material_references(current);
        if (merged.empty())
            throw Error("No material of the game could be read." + (notice.empty() ? "" : "\n" + notice));
        find_reference_packages(*index, merged);
        references = std::make_shared<const MaterialReferences>(std::move(merged));
    }
    catch (const std::exception &e)
    {
        failure = e.what();
    }
    {
        std::lock_guard lock(lib.mutex);
        lib.references = std::move(references);
        lib.index_version = index_version;
        lib.status.failure = std::move(failure);
        lib.status.notice = std::move(notice);
        lib.status.reading = lib.running = false;
        ++lib.status.version;
    }
    lib.finished.notify_all();
}
// The caller holds the lock. Starts a read when there was none or the index of the game files changed since.
void bring_up_to_date(Library &lib)
{
    if (lib.running || (lib.started && installed_asset_index_status().version == lib.index_version))
        return;
    lib.started = lib.running = lib.status.reading = true;
    lib.status.done = lib.status.total = 0;
    rsr::map::Worker([&lib] { read_library(lib); }).detach();
}
}
MaterialReferencePackage material_reference_groups(const Package &package)
{
    MaterialReferencePackage out;
    std::map<std::pair<std::string, std::uint64_t>, MaterialReferenceGroup> groups;
    for (const auto &asset : package.assets)
    {
        if (asset.type != "matl")
            continue;
        try
        {
            auto info = material_preview_info(package, asset);
            if (info.shader_family.empty() || !info.shader_set)
                continue;
            MaterialReferenceGroup one;
            one.family = std::move(info.shader_family);
            one.material = info.name.empty() ? asset.name : std::move(info.name);
            one.shader_set = info.shader_set;
            one.guid = asset.guid;
            for (const auto guid : info.textures)
                if (guid)
                    one.textures.push_back(guid);
            auto &group = groups[{one.family, one.shader_set}];
            const auto count = group.materials + 1;
            if (count == 1 || shows_better(one, group))
                group = std::move(one);
            group.materials = count;
        }
        catch (const std::exception &e)
        {
            out.problems.push_back(asset.name + ": " + e.what());
        }
    }
    for (auto &[key, group] : groups)
        out.groups.push_back(std::move(group));
    return out;
}
MaterialReferences merge_material_references(const MaterialReferencePackages &packages)
{
    std::map<std::pair<std::string, std::uint64_t>, MaterialReference> merged;
    for (const auto &[path, package] : packages)
        for (const auto &group : package.groups)
        {
            auto &one = merged[{group.family, group.shader_set}];
            const auto count = one.group.materials + group.materials;
            if (one.package.empty() || shows_better(group, one.group))
            {
                one.group = group;
                one.package = path_utf8(path);
            }
            one.group.materials = count;
        }
    MaterialReferences out;
    for (auto &[key, one] : merged)
        out.push_back(std::move(one));
    std::sort(out.begin(), out.end(), [](const MaterialReference &a, const MaterialReference &b) {
        return std::tie(a.group.family, b.group.materials, a.group.material, a.group.shader_set) <
               std::tie(b.group.family, a.group.materials, b.group.material, b.group.shader_set);
    });
    return out;
}
MaterialReferencePackages load_material_reference_packages(const fs::path &file)
{
    MaterialReferencePackages out;
    std::ifstream in(file, std::ios::binary);
    if (!in)
        return out;
    std::stringstream text;
    text << in.rdbuf();
    const auto body = text.str();
    rapidjson::Document doc;
    if (doc.Parse(body.c_str(), body.size()).HasParseError() || !doc.IsObject() || !doc.HasMember("schema") ||
        !doc["schema"].IsString() || std::string_view(doc["schema"].GetString()) != cache_schema ||
        !doc.HasMember("packages") || !doc["packages"].IsObject())
        return out;
    const auto text_of = [](const rapidjson::Value &v, const char *key) {
        return v.HasMember(key) && v[key].IsString() ? std::string(v[key].GetString(), v[key].GetStringLength())
                                                     : std::string{};
    };
    for (const auto &member : doc["packages"].GetObject())
    {
        const auto &v = member.value;
        if (!v.IsObject() || !v.HasMember("size") || !v["size"].IsUint64() || !v.HasMember("modified") ||
            !v["modified"].IsInt64() || !v.HasMember("groups") || !v["groups"].IsArray() || !v.HasMember("problems") ||
            !v["problems"].IsArray())
            continue;
        MaterialReferencePackage package;
        package.size = v["size"].GetUint64();
        package.modified = v["modified"].GetInt64();
        bool valid = true;
        for (const auto &g : v["groups"].GetArray())
        {
            MaterialReferenceGroup group;
            if (g.IsObject() && g.HasMember("shaderSet") && g.HasMember("guid") && g.HasMember("materials") &&
                g["materials"].IsUint64() && g.HasMember("textures") && g["textures"].IsArray())
            {
                group.family = text_of(g, "family");
                group.material = text_of(g, "material");
                group.shader_set = hex_guid(g["shaderSet"]);
                group.guid = hex_guid(g["guid"]);
                group.materials = std::size_t(g["materials"].GetUint64());
                for (const auto &texture : g["textures"].GetArray())
                    group.textures.push_back(hex_guid(texture));
            }
            valid &= !group.family.empty() && group.shader_set && group.guid && group.materials;
            package.groups.push_back(std::move(group));
        }
        for (const auto &problem : v["problems"].GetArray())
            if (problem.IsString())
                package.problems.emplace_back(problem.GetString(), problem.GetStringLength());
        if (valid)
            out.emplace(std::string(member.name.GetString(), member.name.GetStringLength()), std::move(package));
    }
    return out;
}
void save_material_reference_packages(const fs::path &file, const MaterialReferencePackages &packages)
{
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> out(buffer);
    const auto text = [&](const std::string &value) { out.String(value.c_str(), rapidjson::SizeType(value.size())); };
    out.StartObject();
    out.Key("schema");
    out.String(cache_schema);
    out.Key("packages");
    out.StartObject();
    for (const auto &[path, package] : packages)
    {
        out.Key(path.c_str(), rapidjson::SizeType(path.size()));
        out.StartObject();
        out.Key("size");
        out.Uint64(package.size);
        out.Key("modified");
        out.Int64(package.modified);
        out.Key("groups");
        out.StartArray();
        for (const auto &group : package.groups)
        {
            out.StartObject();
            out.Key("family");
            text(group.family);
            out.Key("shaderSet");
            text(hex64(group.shader_set));
            out.Key("material");
            text(group.material);
            out.Key("guid");
            text(hex64(group.guid));
            out.Key("materials");
            out.Uint64(group.materials);
            out.Key("textures");
            out.StartArray();
            for (const auto guid : group.textures)
                text(hex64(guid));
            out.EndArray();
            out.EndObject();
        }
        out.EndArray();
        out.Key("problems");
        out.StartArray();
        for (const auto &problem : package.problems)
            text(problem);
        out.EndArray();
        out.EndObject();
    }
    out.EndObject();
    out.EndObject();
    fs::create_directories(file.parent_path());
    // A name of its own for each process, so 2 of them never write the same file.
    auto temporary = file;
    temporary += "." + std::to_string(GetCurrentProcessId()) + ".tmp";
    try
    {
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        stream.write(buffer.GetString(), std::streamsize(buffer.GetSize()));
        stream.close();
        if (!stream)
            throw Error("Could not write " + path_text(temporary));
        fs::rename(temporary, file);
    }
    catch (...)
    {
        std::error_code ec;
        fs::remove(temporary, ec);
        throw;
    }
}
std::shared_ptr<const MaterialReferences> material_references(std::string *why)
{
    auto &lib = library();
    std::lock_guard lock(lib.mutex);
    bring_up_to_date(lib);
    if (why)
        *why = lib.running ? std::string{} : lib.status.failure;
    return lib.references;
}
std::shared_ptr<const MaterialReferences> wait_material_references(std::string *why)
{
    auto &lib = library();
    std::unique_lock lock(lib.mutex);
    bring_up_to_date(lib);
    lib.finished.wait(lock, [&] { return !lib.running; });
    if (why)
        *why = lib.status.failure;
    return lib.references;
}
MaterialReferencesStatus material_references_status()
{
    MaterialReferencesStatus status;
    {
        auto &lib = library();
        std::lock_guard lock(lib.mutex);
        status = lib.status;
    }
    // The library waits for the index of the game files, so its progress is the one to show.
    if (status.reading && !status.total)
        if (const auto index = installed_asset_index_status(); index.reading)
        {
            status.done = index.done;
            status.total = index.total;
        }
    return status;
}
}
