// Original asynchronous editor adapter over immutable ReSearch package services.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <dxgi1_2.h>
#include "formats/package_parts.hpp"
#include "foundation/map_vpk_source.hpp"
#include "foundation/guid.hpp"
#include "formats/map_animated_props.hpp"
#include "formats/file_stat_cache.hpp"
#include "foundation/publish_rename.hpp"
#include <wrl/client.h>
#pragma comment(lib, "dxgi.lib")
#include "foundation/local_folder.hpp"
#include "formats/settings.hpp"
#include "engine/texture_streaming.hpp"
#include "engine/map_asset_preview.hpp"
#include "foundation/map_parallel.hpp"
#include "formats/rpak.hpp"
#include "formats/package_edit.hpp"
#include "formats/map_material_names.hpp"
#include "formats/map_material_audit.hpp"
#include <dxgi1_4.h>
#include "formats/audio.hpp"
#include "formats/map_model_thumbnails.hpp"
#include "modules/ReBuild/map_particle_preview.hpp"
#include "modules/ReBuild/map_terrain_blend.hpp"
#include "foundation/map_naming.hpp"
#include "engine/efct_material_gpu.hpp"
#include "engine/efct_render.hpp"
#include "foundation/map_material_binding.hpp"
#include "foundation/map_import_budget.hpp"
#include "formats/material.hpp"
#include "foundation/universal.hpp"
#include "foundation/target_game.hpp"
#include <rapidjson/document.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>
#include <charconv>
#include <fstream>
#include <sstream>
#include <wrl/client.h>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#include <tuple>
#include <limits>
#include <unordered_map>
#include <set>
#include "foundation/load_trace.hpp"
namespace rsr
{
std::string texture_upload_stats();
} // texture_gpu.cpp diagnostic
#include <psapi.h>
#include <algorithm>
#include <chrono>
#include <future>
#include <unordered_set>
#include <vector>
namespace rsr
{
Package open_rpak_mapped(const fs::path &);
std::vector<std::uint64_t> rpak_asset_guids(const fs::path &);
}
namespace rsr::map
{
namespace
{
using Microsoft::WRL::ComPtr;
// Retail Apex maps reference hundreds of materials/models; a small cache thrashes
// (visible assets evict each other and reload). Override with environment variables.
// The display adapter can differ from the D3D device that owns the textures.
// The cache uses the OS video-memory budget of the device's adapter (DXGI 1.4), else its dedicated
// (or shared) memory; without an adapter it falls back to the RAM available now.
std::size_t gpu_texture_budget(ID3D11Device *device)
{
    ComPtr<IDXGIDevice> dx;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC desc{};
    if (!device || FAILED(device->QueryInterface(IID_PPV_ARGS(&dx))) || FAILED(dx->GetAdapter(&adapter)) ||
        FAILED(adapter->GetDesc(&desc)))
        return map_import_budget("RESOURCE_MAP_PREVIEW_CACHE_BYTES", map_memory_budget(0));
    std::size_t capacity = desc.DedicatedVideoMemory ? desc.DedicatedVideoMemory : desc.SharedSystemMemory;
    ComPtr<IDXGIAdapter3> adapter3;
    DXGI_QUERY_VIDEO_MEMORY_INFO info{};
    if (SUCCEEDED(adapter.As(&adapter3)) &&
        SUCCEEDED(adapter3->QueryVideoMemoryInfo(
            0, desc.DedicatedVideoMemory ? DXGI_MEMORY_SEGMENT_GROUP_LOCAL : DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL,
            &info)) &&
        info.Budget)
        capacity = std::size_t(info.Budget);
    return map_import_budget("RESOURCE_MAP_PREVIEW_CACHE_BYTES", capacity);
}
const std::size_t cache_entries =
    map_import_budget("RESOURCE_MAP_PREVIEW_CACHE_ENTRIES", ~std::size_t(0)); /* the byte budget governs eviction */
std::uint64_t catalog_sequence{};
std::string key(std::string_view input)
{
    if (input.empty())
        throw Error("Asset name is empty");
    std::string result(input);
    for (auto &c : result)
    {
        if (static_cast<unsigned char>(c) < 32)
            throw Error("Asset name contains control characters");
        if (c == '\\')
            c = '/';
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    return result;
}
// VPK materials have path identity, never an invented Apex asset GUID.
std::string vpk_material_key(std::string_view input)
{
    auto result = map::map_material_names().source_key(key(input));
    if (result.empty())
        throw Error("VPK material path is empty");
    checked_relative(result);
    return result;
}
std::string record_key(MapAssetKind kind, std::string_view name)
{
    return std::string(kind == MapAssetKind::Material ? "M:"
                       : kind == MapAssetKind::Model  ? "R:"
                                                      : "P:") +
           std::string(name);
}
struct Ref
{
    std::size_t package{}, asset{};
};
struct Catalog
{
    std::shared_ptr<const std::vector<Package>> packages;
    std::vector<MapAssetEntry> entries;
    std::vector<Ref> refs;
    std::map<std::string, std::vector<std::size_t>> names;
    std::map<std::uint64_t, std::vector<std::size_t>> materials, identities;
    std::map<std::string, std::vector<std::size_t>> source_world_materials;
    // RPAK materials by shader-family-free key ("material/cable/cable_rgbs.rpak" -> "cable/cable"):
    // the runtime material system resolves a source-style name plus the caller's shader type
    // to "material/<key>_<family>.rpak", so entity and source names without a family find them.
    std::map<std::string, std::vector<std::size_t>> material_families;
};
// Shader-family-free material key of an RPAK material name (families from material.cpp).
std::string material_family_key(std::string name)
{
    const auto &names = map::map_material_names();
    MapMaterialNames::strip_front(name, names.prefixes);
    MapMaterialNames::strip_back(name, names.packed);
    const auto u = name.find_last_of('_');
    if (u != std::string::npos && name.find('/', u) == std::string::npos)
        for (const auto &family : material_shader_families())
            if (std::string_view(name).substr(u + 1) == family.code)
            {
                name.resize(u);
                break;
            }
    return name;
}
// ---- Level dependency packages ----------------------------------------------------------
// A level RPAK is not self-contained: the runtime mounts a generic common profile before it
// (common_early, common, then common_<mode> named by the level's mode prefix, e.g. "mp_" ->
// common_mp), what the game's own modules add to it, and the level's LevelSet "PakList" (<game>/platform/scripts/levels/settings/
// <level>.kv). Each family resolves to its highest numbered patch "<family>(NN).rpak", as the
// runtime does. Candidates are opened in parallel and kept only while they provide a GUID the
// loaded set references but lacks (iterated to a fixpoint); unneeded packs are released at once.
// Assets are only indexed here; decoding stays on demand in the preview workers.
namespace level_deps
{
std::string family_of(const fs::path &path, unsigned *patch = nullptr)
{
    auto stem = lower(path_text(path.stem()));
    unsigned n = 0;
    auto open = stem.rfind('(');
    if (open != std::string::npos && open > 0 && stem.ends_with(')') && open + 2 < stem.size())
    {
        bool digits = true;
        for (auto i = open + 1; i + 1 < stem.size(); ++i)
            if (stem[i] < '0' || stem[i] > '9')
                digits = false;
        if (digits && stem.size() - open - 2 <= 5)
        {
            n = unsigned(std::stoul(stem.substr(open + 1, stem.size() - open - 2)));
            stem.resize(open);
        }
    }
    if (patch)
        *patch = n;
    return stem;
}
std::uint64_t memory_budget()
{
    if (const char *v = std::getenv("RESOURCE_MAP_DEPENDENCY_BYTES"))
    {
        auto n = std::strtoull(v, nullptr, 10);
        if (n)
            return n;
    }
    // Retained RPAK images are file-sized: admitted against the RAM available now.
    return map_memory_budget(0);
}
// Process-wide cache: reopening a map (or switching between levels sharing common packs)
// must not re-read gigabytes. Weak references release packs once no catalog uses them.
struct Cached
{
    std::uint64_t size{};
    std::int64_t time{};
    std::weak_ptr<const Package> package;
};
std::mutex cache_mutex;
std::condition_variable cache_opened;
std::set<std::string> cache_opening; // packages being opened now: other requests of one wait and share it
std::map<std::string, Cached> cache;
// The packs of the latest resolution stay strongly held: a superseded catalog (device change,
// document reload) would otherwise drop them just before the next index reopens them.
std::vector<std::shared_ptr<const Package>> recent;
// Opens an RPAK or VPK once per process while any user holds it; `path` names the package file itself.
// `mapped`: an uncompressed RPAK stays mapped, which keeps other programs from writing the file.
std::shared_ptr<const Package> open_cached(const fs::path &path, bool mapped = true)
{
    std::error_code e1, e2;
    const auto size = fs::file_size(path, e1);
    const auto time = fs::last_write_time(path, e2).time_since_epoch().count();
    const auto id = lower(path_text(path)) + (mapped ? "" : " in memory");
    {
        std::unique_lock lock(cache_mutex);
        for (;;)
        {
            auto found = cache.find(id);
            if (found != cache.end() && found->second.size == size && found->second.time == time)
                if (auto live = found->second.package.lock())
                    return live;
            if (cache_opening.insert(id).second)
                break;
            cache_opened.wait(lock);
        }
    }
    struct Opening
    {
        const std::string &id;
        ~Opening()
        {
            {
                std::lock_guard lock(cache_mutex);
                cache_opening.erase(id);
            }
            cache_opened.notify_all();
        }
    } opening{id};
    auto package = std::make_shared<const Package>(mapped                                        ? open_package_file(path)
                                                   : lower(path_text(path.extension())) == ".vpk" ? open_vpk(path)
                                                                                                  : open_rpak(path));
    std::lock_guard lock(cache_mutex);
    std::erase_if(cache, [](const auto &entry) { return entry.second.package.expired(); }); // released packs
    cache[id] = {size, time, package};
    return package;
}
// True when the pack is open already (a live reference elsewhere): mounting it again costs no memory.
bool open_now(const fs::path &path)
{
    std::lock_guard lock(cache_mutex);
    auto found = cache.find(lower(path_text(path)));
    return found != cache.end() && !found->second.package.expired();
}
// Another level resolution starts: release the held packs of the previous one that the new level does not mount
// (`needed`: its own packages and mount-profile candidates). Shared packs stay open and are reused, not reread.
void release_unneeded(const std::set<std::string> &needed)
{
    std::vector<std::shared_ptr<const Package>> released;
    {
        std::lock_guard lock(cache_mutex);
        for (auto it = recent.begin(); it != recent.end();)
            if (*it && !needed.contains(lower(path_text((*it)->path))))
            {
                released.push_back(std::move(*it));
                it = recent.erase(it);
            }
            else
                ++it;
    }
    if (!released.empty())
        rsr::load_trace("assets: released " + std::to_string(released.size()) +
                        " dependency packs of the previous level resolution");
}
// Opens packs concurrently on the shared map worker budget (not one thread per pack); a pack that fails to open is
// traced with `failure` as prefix and left null at its index.
std::vector<std::shared_ptr<const Package>> open_packs(const std::vector<fs::path> &paths, std::string_view failure)
{
    std::vector<std::shared_ptr<const Package>> opened(paths.size());
    map_parallel_for(paths.size(), {}, [&](std::size_t i) {
        try
        {
            opened[i] = open_cached(paths[i]);
        }
        catch (const std::exception &e)
        {
            rsr::load_trace(std::string(failure) + path_text(paths[i].filename()) + ": " + e.what());
        }
    });
    return opened;
}
std::vector<std::string> level_pak_list(const fs::path &kv)
{
    std::vector<std::string> out;
    std::error_code ec;
    if (!fs::is_regular_file(kv, ec) || fs::file_size(kv, ec) > map_memory_budget(0))
        return out;
    std::ifstream stream(kv, std::ios::binary);
    std::string text{std::istreambuf_iterator<char>(stream), {}};
    std::vector<std::string> tokens;
    for (std::size_t i = 0; i < text.size();)
    {
        char c = text[i];
        if (c == '/' && i + 1 < text.size() && text[i + 1] == '/')
        {
            while (i < text.size() && text[i] != '\n')
                ++i;
            continue;
        }
        if (c == '"')
        {
            auto end = text.find('"', i + 1);
            if (end == std::string::npos)
                break;
            tokens.push_back(text.substr(i + 1, end - i - 1));
            i = end + 1;
            continue;
        }
        if (c == '{' || c == '}')
        {
            tokens.emplace_back(1, c);
            ++i;
            continue;
        }
        if (std::isspace(static_cast<unsigned char>(c)))
        {
            ++i;
            continue;
        }
        auto start = i;
        while (i < text.size() && !std::isspace(static_cast<unsigned char>(text[i])) && text[i] != '{' &&
               text[i] != '}' && text[i] != '"')
            ++i;
        tokens.push_back(text.substr(start, i - start));
    }
    for (std::size_t i = 0; i + 1 < tokens.size(); ++i)
        if (lower(tokens[i]) == "paklist" && tokens[i + 1] == "{")
        {
            for (std::size_t j = i + 2; j + 1 < tokens.size() && tokens[j] != "}"; j += 2)
            {
                auto name = lower(tokens[j]);
                if (name.ends_with(".rpak"))
                    out.push_back(family_of(path_utf8(name)));
            }
        }
    return out;
}
// Directory-wide GUID -> package index (newest patch of each family), so references that the
// implicit mount profile leaves unresolved find their owning package without per-map lists.
// Built lazily on first need; persisted per directory keyed by each file's size and mtime.
using GuidIndex = std::unordered_map<std::uint64_t, std::vector<fs::path>>;
std::mutex index_mutex;
std::map<std::string, std::pair<std::size_t, std::shared_ptr<const GuidIndex>>> index_memo;
fs::path index_cache_file(const fs::path &dir)
{
    auto base = rsr::local_data_folder();
    fs::path root =
        !base.empty() ? base / "ReSource Universal Tool" / "guid-index" : fs::temp_directory_path() / "rut-guid-index";
    return root / (hex64(std::hash<std::string>{}(lower(path_text(dir)))) + ".txt");
}
std::shared_ptr<const GuidIndex> guid_index(const fs::path &dir)
{
    if (const char *v = std::getenv("RESOURCE_MAP_GUID_INDEX"); v && std::string_view(v) == "0")
        return {};
    struct File
    {
        fs::path path;
        std::uint64_t size{};
        std::int64_t time{};
        std::vector<std::uint64_t> guids;
        bool fresh{}, failed{};
    };
    std::map<std::string, std::pair<unsigned, fs::path>> newest;
    std::error_code ec;
    for (const auto &entry : fs::directory_iterator(dir, ec))
    {
        if (!entry.is_regular_file(ec) || lower(path_text(entry.path().extension())) != ".rpak" || !game_opens(entry.path()))
            continue;
        unsigned patch = 0;
        auto f = family_of(entry.path(), &patch);
        auto &slot = newest[f];
        if (slot.second.empty() || patch > slot.first)
            slot = {patch, entry.path()};
    }
    std::vector<File> files;
    std::size_t stamp = 0;
    for (const auto &[family, slot] : newest)
    {
        File f;
        f.path = slot.second;
        f.size = fs::file_size(f.path, ec);
        f.time = fs::last_write_time(f.path, ec).time_since_epoch().count();
        stamp = stamp * 1000003u ^ std::hash<std::string>{}(lower(path_text(f.path.filename()))) ^
                std::size_t(f.size) * 31u ^ std::size_t(f.time);
        files.push_back(std::move(f));
    }
    const auto key = lower(path_text(dir));
    std::lock_guard lock(index_mutex);
    if (auto found = index_memo.find(key); found != index_memo.end() && found->second.first == stamp)
        return found->second.second;
    const auto started = std::chrono::steady_clock::now();
    const auto cache_path = index_cache_file(dir);
    {
        std::map<std::string, File> cached;
        std::ifstream in(cache_path);
        std::string line;
        while (std::getline(in, line))
        {
            const auto tab = line.find('\t');
            if (tab == std::string::npos)
                continue;
            const std::string name = line.substr(0, tab);
            const char *at = line.data() + tab + 1;
            const char *const end = line.data() + line.size();
            const auto number = [&](auto &value, int base) {
                while (at != end && *at == ' ')
                    ++at;
                const auto parsed = std::from_chars(at, end, value, base);
                at = parsed.ptr;
                return parsed.ec == std::errc{};
            };
            File f;
            std::size_t count = 0;
            // Every GUID takes at least a separator and 1 digit, so the row itself bounds the count.
            if (!number(f.size, 10) || !number(f.time, 10) || !number(count, 10) || count > std::size_t(end - at) / 2)
                continue;
            f.guids.resize(count);
            if (std::all_of(f.guids.begin(), f.guids.end(), [&](std::uint64_t &g) { return number(g, 16); }))
                cached[lower(name)] = std::move(f);
        }
        for (auto &f : files)
        {
            auto found = cached.find(lower(path_text(f.path.filename())));
            if (found != cached.end() && found->second.size == f.size && found->second.time == f.time)
                f.guids = std::move(found->second.guids);
            else
                f.fresh = true;
        }
    }
    std::vector<File *> todo;
    for (auto &f : files)
        if (f.fresh)
            todo.push_back(&f);
    if (!todo.empty())
    {
        map_parallel_for(todo.size(), {}, [&](std::size_t i) {
            try
            {
                todo[i]->guids = rpak_asset_guids(todo[i]->path);
            }
            catch (const std::exception &e)
            {
                todo[i]->failed = true;
                rsr::load_trace("assets: guid index skipped " + path_text(todo[i]->path.filename()) + ": " + e.what());
            }
        });
        fs::create_directories(cache_path.parent_path(), ec);
        auto temp = cache_path;
        temp += ".tmp";
        {
            std::ofstream out(temp, std::ios::trunc);
            for (const auto &f : files)
            {
                if (f.failed)
                    continue; /* failed scans retry next time, not cached as empty */
                out << path_text(f.path.filename()) << '\t' << std::dec << f.size << ' ' << f.time << ' '
                    << f.guids.size() << std::hex;
                for (auto g : f.guids)
                    out << ' ' << g;
                out << std::dec << '\n';
            }
        }
        rsr::publish_rename(temp, cache_path, ec);
    }
    auto index = std::make_shared<GuidIndex>();
    for (const auto &f : files)
        for (auto g : f.guids)
            (*index)[g].push_back(f.path);
    rsr::load_trace(
        "assets: guid index " + path_text(dir.filename()) + " " + std::to_string(files.size()) + " packs (" +
        std::to_string(todo.size()) + " scanned), " + std::to_string(index->size()) + " GUIDs in " +
        std::to_string(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count()) +
        " ms");
    if (std::none_of(files.begin(), files.end(), [](const File &f) { return f.failed; }))
        index_memo[key] = {stamp, index};
    return index;
}
std::uint64_t private_mb()
{
    PROCESS_MEMORY_COUNTERS_EX c{};
    c.cb = sizeof(c);
    return K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&c), sizeof(c))
               ? c.PrivateUsage >> 20
               : 0;
}
std::shared_ptr<const std::vector<Package>> with_dependencies(std::shared_ptr<const std::vector<Package>> packages,
                                                              const std::atomic_uint64_t &current,
                                                              std::uint64_t generation)
{
    if (!packages || packages->empty())
        return packages;
    if (const char *v = std::getenv("RESOURCE_MAP_DEPENDENCY_PAKS"); v && std::string_view(v) == "0")
        return packages;
    const auto started = std::chrono::steady_clock::now();
    std::set<std::string> loaded;
    std::map<fs::path, std::vector<std::string>> wanted; // directory -> families in mount order
    for (const auto &p : *packages)
        if (p.format == "rpak")
            loaded.insert(lower(path_text(p.path.parent_path())) + "|" + family_of(p.path));
    for (const auto &p : *packages)
    {
        if (p.format != "rpak" || p.path.empty())
            continue;
        const auto dir = p.path.parent_path();
        const auto family = family_of(p.path);
        const auto root = dir.parent_path().parent_path();
        const auto levels = root / "platform" / "scripts" / "levels";
        std::error_code ec;
        auto under = family.find('_');
        const std::string mode = under != std::string::npos && under > 0 ? family.substr(0, under) : std::string();
        const bool scripted = fs::is_regular_file(levels / "settings" / path_utf8(family + ".kv"), ec) ||
                              fs::is_regular_file(levels / path_utf8(family + ".rson"), ec);
        const bool mode_profile = !mode.empty() && family.size() > mode.size() + 1 &&
                                  fs::is_regular_file(dir / path_utf8("common_" + mode + ".rpak"), ec);
        if (!scripted && !mode_profile)
            continue; // not a level package: no implicit mount profile
        auto &list = wanted[dir];
        auto add = [&](const std::string &f) {
            if (f != family && std::find(list.begin(), list.end(), f) == list.end())
                list.push_back(f);
        };
        add("common_early");
        add("common");
        if (!mode.empty())
            add("common_" + mode);
        for (const auto &f : game_module_paks(root))
            add(f);
        for (const auto &f : level_pak_list(levels / "settings" / path_utf8(family + ".kv")))
            add(f);
    }
    if (wanted.empty())
        return packages;
    // Resolve families to their newest patch file present on disk.
    std::vector<fs::path> candidates;
    for (const auto &[dir, families] : wanted)
    {
        std::map<std::string, std::pair<unsigned, fs::path>> newest;
        std::error_code ec;
        for (const auto &entry : fs::directory_iterator(dir, ec))
        {
            if (!entry.is_regular_file(ec) || lower(path_text(entry.path().extension())) != ".rpak" || !game_opens(entry.path()))
                continue;
            unsigned patch = 0;
            auto f = family_of(entry.path(), &patch);
            if (std::find(families.begin(), families.end(), f) == families.end())
                continue;
            auto &slot = newest[f];
            if (slot.second.empty() || patch > slot.first)
                slot = {patch, entry.path()};
        }
        for (const auto &f : families)
        {
            auto found = newest.find(f);
            if (found != newest.end() && !loaded.contains(lower(path_text(dir)) + "|" + f))
                candidates.push_back(found->second.second);
        }
    }
    std::unordered_set<std::uint64_t> provided, missing;
    for (const auto &p : *packages)
        for (const auto &a : p.assets)
            if (a.guid)
                provided.insert(a.guid);
    for (const auto &p : *packages)
        for (const auto &a : p.assets)
            for (auto g : a.dependencies)
                if (g && !provided.contains(g))
                    missing.insert(g);
    rsr::load_trace("assets: level dependencies " + std::to_string(candidates.size()) + " candidate packs, " +
                    std::to_string(missing.size()) + " missing GUIDs");
    {
        std::set<std::string> needed;
        for (const auto &p : *packages)
            needed.insert(lower(path_text(p.path)));
        if (!missing.empty())
            for (const auto &c : candidates)
                needed.insert(lower(path_text(c)));
        release_unneeded(needed);
    }
    if (missing.empty())
        return packages;
    // Bound retained bytes by available memory; skip later packs in mount order that do not fit.
    const auto budget = memory_budget();
    std::uint64_t planned = 0;
    std::vector<fs::path> admitted;
    for (const auto &c : candidates)
    {
        std::error_code ec;
        auto size = open_now(c) ? 0 : fs::file_size(c, ec); // a pack already open is reused at no cost
        if (ec || size > budget - planned)
        {
            rsr::load_trace("assets: dependency pack skipped (memory budget) " + path_text(c.filename()));
            continue;
        }
        planned += size;
        admitted.push_back(c);
    }
    auto opened = open_packs(admitted, "assets: dependency pack failed ");
    if (current.load() != generation)
        return packages;
    std::vector<bool> kept(opened.size());
    for (bool changed = true; changed && !missing.empty();)
    {
        changed = false;
        for (std::size_t i = 0; i < opened.size(); ++i)
        {
            if (kept[i] || !opened[i])
                continue;
            bool useful = false;
            for (const auto &a : opened[i]->assets)
                if (a.guid && missing.contains(a.guid))
                {
                    useful = true;
                    break;
                }
            if (!useful)
                continue;
            kept[i] = changed = true;
            for (const auto &a : opened[i]->assets)
                if (a.guid)
                {
                    provided.insert(a.guid);
                    missing.erase(a.guid);
                }
            for (const auto &a : opened[i]->assets)
                for (auto g : a.dependencies)
                    if (g && !provided.contains(g))
                        missing.insert(g);
        }
    }
    // Whatever the mount profile left unresolved: consult the directory GUID index and mount the
    // packages covering the most missing GUIDs (greedy), repeating for their own dependencies.
    // Runs to a fixed point: every round mounts only packages never tried before (visited set), so it
    // ends when nothing is missing, no unseen package covers a missing GUID, or the budget is spent.
    std::set<std::string> tried;
    while (!missing.empty() && current.load() == generation)
    {
        std::map<fs::path, std::size_t> cover;
        std::set<std::string> &have = tried;
        for (const auto &p : *packages)
            have.insert(lower(path_text(p.path)));
        for (const auto &o : opened)
            if (o)
                have.insert(lower(path_text(o->path)));
        for (const auto &[dir, families] : wanted)
        {
            auto index = guid_index(dir);
            if (!index)
                continue;
            for (auto g : missing)
                if (auto found = index->find(g); found != index->end())
                    for (const auto &path : found->second)
                        if (!have.contains(lower(path_text(path))))
                            ++cover[path];
        }
        std::vector<fs::path> picks;
        std::unordered_set<std::uint64_t> covered;
        while (!cover.empty())
        {
            auto best = std::max_element(cover.begin(), cover.end(),
                                         [](const auto &a, const auto &b) { return a.second < b.second; });
            if (!best->second)
                break;
            picks.push_back(best->first);
            cover.erase(best);
            // recount the rest against GUIDs not yet covered by picked packs
            for (const auto &[dir, families] : wanted)
            {
                auto index = guid_index(dir);
                if (!index)
                    continue;
                for (auto g : missing)
                    if (auto found = index->find(g);
                        found != index->end() &&
                        std::find(found->second.begin(), found->second.end(), picks.back()) != found->second.end() &&
                        covered.insert(g).second)
                        for (const auto &path : found->second)
                            if (auto c = cover.find(path); c != cover.end() && c->second)
                                --c->second;
            }
        }
        if (picks.empty())
            break;
        std::uint64_t extra = 0;
        std::vector<fs::path> admit;
        for (const auto &c : picks)
        {
            std::error_code ec;
            auto size = open_now(c) ? 0 : fs::file_size(c, ec);
            tried.insert(lower(path_text(c)));
            if (ec || size > budget - planned - std::min(budget - planned, extra))
                continue;
            extra += size;
            admit.push_back(c);
        }
        if (admit.empty())
            break;
        planned += extra;
        for (auto &pkg : open_packs(admit, "assets: indexed pack failed "))
        {
            opened.push_back(pkg);
            kept.push_back(false);
            if (!pkg)
                continue;
            kept.back() = true;
            for (const auto &a : pkg->assets)
                if (a.guid)
                {
                    provided.insert(a.guid);
                    missing.erase(a.guid);
                }
        }
        for (std::size_t i = 0; i < opened.size(); ++i)
            if (kept[i] && opened[i])
                for (const auto &a : opened[i]->assets)
                    for (auto g : a.dependencies)
                        if (g && !provided.contains(g))
                            missing.insert(g);
    }
    if (!missing.empty())
    {
        std::string list;
        std::size_t n = 0;
        for (auto g : missing)
        {
            if (n++ == 48)
            {
                list += " ...";
                break;
            }
            list += " " + hex64(g);
        }
        rsr::load_trace("assets: unresolved GUIDs:" + list);
    }
    if (current.load() != generation)
        return packages;
    {
        std::vector<std::shared_ptr<const Package>> hold;
        for (std::size_t i = 0; i < opened.size(); ++i)
            if (kept[i])
                hold.push_back(opened[i]);
        std::lock_guard lock(cache_mutex);
        recent.swap(hold);
    }
    struct Bundle
    {
        std::vector<Package> packages;
        std::vector<std::shared_ptr<const Package>> keep;
    };
    auto bundle = std::make_shared<Bundle>();
    bundle->packages = *packages;
    std::string names;
    for (std::size_t i = 0; i < opened.size(); ++i)
        if (kept[i])
        {
            bundle->packages.push_back(*opened[i]);
            bundle->keep.push_back(opened[i]);
            names += " " + path_text(opened[i]->path.filename());
        }
    rsr::load_trace(
        "assets: level dependencies kept" + names + " in " +
        std::to_string(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count()) +
        " ms; still missing " + std::to_string(missing.size()) + " GUIDs; private " + std::to_string(private_mb()) +
        " MiB");
    if (bundle->keep.empty())
        return packages;
    return std::shared_ptr<const std::vector<Package>>(bundle, &bundle->packages);
}
}
std::shared_ptr<Catalog> make_catalog(std::shared_ptr<const std::vector<Package>> packages,
                                      const std::atomic_uint64_t &current, std::uint64_t generation)
{
    auto output = std::make_shared<Catalog>();
    output->packages = std::move(packages);
    if (!output->packages)
        return output;
    struct Row
    {
        MapAssetEntry entry;
        Ref ref;
    };
    std::vector<Row> rows;
    std::unordered_map<std::uint64_t, std::size_t> providers;
    for (std::size_t p = 0; p < output->packages->size(); ++p)
    {
        const auto &package = (*output->packages)[p];
        if (is_vpk_package(package))
        {
            auto path = path_text(package.path);
            for (std::size_t a = 0; a < package.assets.size(); ++a)
            {
                if ((a & 1023) == 0 && current.load() != generation)
                    return {};
                const auto &asset = package.assets[a];
                if (lower(asset.type) != "vmt")
                    continue;
                auto normalized = vpk_material_key(asset.name);
                MapAssetEntry entry;
                entry.kind = MapAssetKind::Material;
                entry.name = normalized;
                entry.package = path;
                rows.push_back({std::move(entry), {p, a}});
            }
            continue;
        }
        if (package.format != "rpak")
            continue;
        if (!package.storage)
            throw Error("Editor RPAK snapshot has no decoded immutable storage");
        auto path = path_text(package.path);
        const auto divided = divided_assets(package);
        for (std::size_t a = 0; a < package.assets.size(); ++a)
        {
            if ((a & 1023) == 0 && current.load() != generation)
                return {};
            const auto &asset = package.assets[a];
            if (asset.guid && !asset.part)
                ++providers[asset.guid];
            if (!asset.part && divided.contains(a))
                continue;
            if (asset.type != "matl" && asset.type != "mdl_" && asset.type != "efct")
                continue;
            if (asset.name.empty())
                continue;
            auto normalized = key(asset.name);
            MapAssetEntry entry;
            entry.kind = asset.type == "matl"   ? MapAssetKind::Material
                         : asset.type == "mdl_" ? MapAssetKind::Model
                                                : MapAssetKind::Particle;
            entry.name = asset.name;
            entry.guid = asset.guid;
            entry.package = path;
            if (!asset.guid)
                entry.blocker = "Native asset has no exact GUID";
            rows.push_back({std::move(entry), {p, a}});
        }
    }

    for (auto &row : rows)
    {
        if (current.load() != generation)
            return {};
        const auto &source_package = (*output->packages)[row.ref.package];
        const auto &source = source_package.assets[row.ref.asset];
        if (is_vpk_package(source_package))
            continue; // VMT include/texture dependencies are resolved by exact path on the worker.

        std::set<std::uint64_t> unique;
        for (auto guid : source.dependencies)
            if (guid && guid != source.guid)
                unique.insert(guid);
        row.entry.dependency_count = unique.size();
        for (auto guid : unique)
        {
            auto found = providers.find(guid);
            if (found == providers.end())
            {
                ++row.entry.missing_dependencies;
                if (row.entry.missing_dependency_guids.size() < 8)
                    row.entry.missing_dependency_guids.push_back(guid);
            }
            else
                ++row.entry.resolved_dependencies; // copies in several packages: the canonical copy
        }
    }
    std::sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) {
        return std::tie(a.entry.kind, a.entry.name, a.entry.guid, a.entry.package) <
               std::tie(b.entry.kind, b.entry.name, b.entry.guid, b.entry.package);
    });
    for (auto &row : rows)
    {
        auto index = output->entries.size();
        output->names[record_key(row.entry.kind, key(row.entry.name))].push_back(index);
        if (row.entry.guid)
        {
            output->identities[row.entry.guid].push_back(index);
            if (row.entry.kind == MapAssetKind::Material)
            {
                output->materials[row.entry.guid].push_back(index);
                output->material_families[material_family_key(key(row.entry.name))].push_back(index);
            }
        }
        output->entries.push_back(std::move(row.entry));
        output->refs.push_back(row.ref);
        const auto &source = (*output->packages)[row.ref.package].assets[row.ref.asset];
        auto name = key(output->entries.back().name);
        // TF2 material v12 world names are retained source identities, distinct from
        // the S3 compiler's measured type7/_wldc lookup contract.
        if (source.type == "matl" && source.version == 12 &&
            name.starts_with(map::map_material_names().asset_prefix()) &&
            name.ends_with(map::map_material_names().legacy_world_suffix() + map::map_material_names().packed))
        {
            name.erase(0, map::map_material_names().asset_prefix().size());
            name.resize(name.size() - map::map_material_names().legacy_world_suffix().size() -
                        map::map_material_names().packed.size());
            output->source_world_materials[name].push_back(index);
        }
    }
    // The GUID is the native identity; the stored name is a label. Respawn ships one GUID in several rpaks
    // (interchangeable copies, sometimes under different labels) and reuses one label for different GUIDs.
    // A name lookup resolves to the asset whose GUID is the hash of that name, the engine's own name rule.
    auto one_identity = [&](const std::vector<std::size_t> &rows) {
        for (auto i : rows)
        {
            const auto &a = output->entries[i];
            const auto &z = output->entries[rows.front()];
            if (!a.guid || a.guid != z.guid || a.kind != z.kind)
                return false;
        }
        return true;
    };
    for (auto &[name_key, matches] : output->names)
    {
        if (matches.size() < 2 || one_identity(matches))
            continue;
        std::vector<std::size_t> canonical;
        for (auto i : matches)
            if (output->entries[i].guid && output->entries[i].guid == string_to_guid(output->entries[i].name))
                canonical.push_back(i);
        // The other GUIDs stay reachable by exact GUID. With no canonical GUID the name alone stays ambiguous
        // (locate_catalog reports it for that lookup); the assets themselves are not blocked.
        if (!canonical.empty())
            matches = std::move(canonical);
    }
    for (auto &entry : output->entries)
        if (entry.guid)
        {
            auto &ids = output->identities.at(entry.guid);
            if (ids.size() > 1 && !one_identity(ids))
                entry.blocker = "Exact asset GUID has multiple loaded package providers; choose a unique provider set";
        }
    return output;
}
std::pair<std::size_t, std::string> locate_catalog(const std::shared_ptr<const Catalog> &catalog, std::string_view name,
                                                   MapAssetKind kind, std::uint64_t guid = 0, bool indexing = false,
                                                   const std::string &catalog_error = {})
{
    if (!catalog)
        return {SIZE_MAX, indexing ? "Loaded package catalog is indexing"
                                   : (catalog_error.empty() ? "No package catalog is loaded" : catalog_error)};
    std::vector<std::size_t> world; // world-family subset of a family-free material name
    const std::vector<std::size_t> *rows = nullptr;
    std::string normalized;
    if (guid)
    {
        auto match = catalog->materials.find(guid);
        if (match != catalog->materials.end())
            rows = &match->second;
    }
    else
    {
        try
        {
            normalized = key(name);
            if (kind == MapAssetKind::Material)
                while (MapMaterialNames::strip_front(normalized, map::map_material_names().source_prefixes))
                {
                }
            auto match = catalog->names.find(record_key(kind, normalized));
            if (match != catalog->names.end())
                rows = &match->second;
            if (!rows && kind == MapAssetKind::Material)
            {
                auto exact = catalog->names.find(record_key(kind, vpk_material_key(normalized)));
                if (exact != catalog->names.end())
                    rows = &exact->second;
            }
            if (!rows && kind == MapAssetKind::Material)
            {
                auto legacy = catalog->source_world_materials.find(normalized);
                if (legacy != catalog->source_world_materials.end())
                    rows = &legacy->second;
                WorldMaterialBindingPlan plan;
                std::string error;
                std::vector<std::string> names{normalized};
                if (plan_world_material_bindings(names, plan, error))
                {
                    match = catalog->names.find(record_key(kind, key(plan.requirements.front().asset_path)));
                    if (match != catalog->names.end())
                    {
                        if (rows)
                            return {
                                SIZE_MAX,
                                "World material has both TF|2 source and S3 target providers; choose one source "
                                "snapshot"};
                        rows = &match->second;
                    }
                }
            }
            if (!rows && kind == MapAssetKind::Material)
            {
                // Family-free source-style names (entity RopeMaterial "cable/cable.vmt", TF|2 names):
                // every loaded shader family of that key. One identity resolves; several prefer the
                // world family the compiler binds, otherwise the choice stays explicit.
                auto family = catalog->material_families.find(map::map_material_names().source_key(normalized));
                if (family != catalog->material_families.end() && !family->second.empty())
                {
                    auto one_identity = [&](const std::vector<std::size_t> &list) {
                        return std::all_of(list.begin(), list.end(), [&](std::size_t i) {
                            return catalog->entries[i].guid == catalog->entries[list.front()].guid;
                        });
                    };
                    const auto suffix = map::map_material_names().world_suffix() + map::map_material_names().packed;
                    for (auto i : family->second)
                        if (key(catalog->entries[i].name).ends_with(suffix))
                            world.push_back(i);
                    if (one_identity(family->second))
                        rows = &family->second;
                    else if (!world.empty() && one_identity(world))
                        rows = &world;
                    else
                        return {SIZE_MAX, "Material name has providers in several shader families; choose the exact "
                                          "material"};
                }
            }
        }
        catch (const std::exception &e)
        {
            return {SIZE_MAX, e.what()};
        }
    }
    if (!rows || rows->empty())
        return {SIZE_MAX, "No loaded package has this asset"};
    auto index = rows->front();
    if (rows->size() != 1)
    {
        const auto &z = catalog->entries[rows->front()];
        for (auto i : *rows)
        {
            const auto &a = catalog->entries[i];
            if (!a.guid || a.guid != z.guid || a.kind != z.kind)
                return {SIZE_MAX, "2 loaded packages hold different assets of this name"};
        }
        // One GUID in several loaded packages is one asset: the shared canonical copy.
        const auto &packages = *catalog->packages;
        for (auto i : *rows)
        {
            const auto p = catalog->refs[i].package, q = catalog->refs[index].package;
            if (package_supersedes(packages[p], p, packages[q], q))
                index = i;
        }
    }
    const auto &row = catalog->entries[index];
    if (!row.blocker.empty())
        return {SIZE_MAX, row.blocker};
    return {index, {}};
}
// Map-preview only: the editor renderer, picking and thumbnails read bodymodel 0 (all LODs) through
// global indices, so drop other bodymodels.
void drop_other_bodymodels(ModelPreview &model)
{
    bool other = false;
    for (const auto &mesh : model.submeshes)
        if (mesh.bodymodel)
        {
            other = true;
            break;
        }
    if (other)
    {
        const std::size_t count = model.vertices.size();
        std::vector<std::uint8_t> keep(count, 0);
        bool valid = true;
        for (const auto &mesh : model.submeshes)
        {
            if (mesh.bodymodel)
                continue;
            if (std::size_t(mesh.first_vertex) + mesh.vertex_count > count ||
                std::size_t(mesh.first_index) + mesh.index_count > model.indices.size())
            {
                valid = false;
                break;
            }
            for (std::uint32_t v = 0; v < mesh.vertex_count; ++v)
                keep[mesh.first_vertex + v] = 1;
            for (std::uint32_t i = 0; i < mesh.index_count; ++i)
            {
                auto x = model.indices[mesh.first_index + i];
                if (x >= count)
                {
                    valid = false;
                    break;
                }
                keep[x] = 1;
            }
            if (!valid)
                break;
        }
        if (valid)
        {
            std::vector<std::uint32_t> remap(count, 0);
            std::vector<PreviewVertex> vertices;
            std::size_t kept = 0;
            for (auto k : keep)
                kept += k;
            vertices.reserve(kept);
            for (std::size_t v = 0; v < count; ++v)
                if (keep[v])
                {
                    remap[v] = std::uint32_t(vertices.size());
                    vertices.push_back(std::move(model.vertices[v]));
                }
            std::vector<std::uint32_t> indices;
            std::vector<PreviewSubmesh> submeshes;
            std::size_t index_total = 0;
            for (const auto &mesh : model.submeshes)
                if (!mesh.bodymodel)
                {
                    index_total += mesh.index_count;
                    submeshes.push_back(mesh);
                }
            indices.reserve(index_total);
            for (auto &mesh : submeshes)
            {
                const std::uint32_t first = std::uint32_t(indices.size());
                for (std::uint32_t i = 0; i < mesh.index_count; ++i)
                    indices.push_back(remap[model.indices[mesh.first_index + i]]);
                mesh.first_index = first;
                mesh.first_vertex = mesh.vertex_count ? remap[mesh.first_vertex] : 0;
            }
            model.vertices = std::move(vertices);
            model.indices = std::move(indices);
            model.submeshes = std::move(submeshes);
        }
    }
}
// The static model never skins either: no per-vertex influences and bones.
void trim_map_model(ModelPreview &model)
{
    drop_other_bodymodels(model);
    for (auto &vertex : model.vertices)
        std::vector<PreviewInfluence>().swap(vertex.influences);
    std::vector<PreviewBone>().swap(model.bones);
    model.vertices.shrink_to_fit();
    model.indices.shrink_to_fit();
    model.submeshes.shrink_to_fit();
}
bool map_model_trim()
{
    static const bool trim = [] {
        const char *e = std::getenv("RUT_MAP_MODEL_TRIM");
        return !(e && *e == '0');
    }();
    return trim;
}
std::size_t model_bytes(const ModelPreview &model)
{
    std::size_t bytes = model.vertices.capacity() * sizeof(PreviewVertex) + model.indices.capacity() * 4 +
                        model.submeshes.capacity() * sizeof(PreviewSubmesh) +
                        model.bones.capacity() * sizeof(PreviewBone);
    for (auto &vertex : model.vertices)
    {
        bytes += vertex.influences.capacity() * sizeof(PreviewInfluence);
    }
    return bytes;
}
std::size_t material_bytes(const ModelMaterialBinding &material, std::size_t cache_budget)
{
    std::size_t bytes = 0;
    for (unsigned i = 0; i < 4; ++i)
    {
        const auto held = material.texture_hold(i);
        auto *view = held.Get();
        if (!view)
            continue;
        ComPtr<ID3D11Resource> resource;
        view->GetResource(&resource);
        ComPtr<ID3D11Texture2D> texture;
        if (FAILED(resource.As(&texture)))
            throw Error("Editor material texture is not a2D resource");
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        unsigned block = 0, pixel = 16;
        switch (unsigned(desc.Format))
        {
        case 71:
        case 72:
        case 80:
        case 81:
            block = 8;
            break;
        case 74:
        case 75:
        case 77:
        case 78:
        case 83:
        case 84:
        case 95:
        case 96:
        case 98:
        case 99:
            block = 16;
            break;
        case 6:
            pixel = 12;
            break;
        case 10:
        case 11:
        case 13:
        case 16:
            pixel = 8;
            break;
        case 24:
        case 26:
        case 28:
        case 29:
        case 31:
        case 34:
        case 35:
        case 37:
        case 40:
        case 41:
        case 67:
        case 87:
        case 89:
        case 91:
            pixel = 4;
            break;
        case 49:
        case 51:
        case 54:
        case 55:
        case 56:
        case 58:
            pixel = 2;
            break;
        case 61:
        case 63:
        case 65:
            pixel = 1;
            break;
        default:
            break;
        }
        std::uint64_t estimate = 0;
        unsigned width = desc.Width, height = desc.Height;
        for (unsigned mip = 0; mip < desc.MipLevels; ++mip)
        {
            estimate += block ? std::uint64_t((width + 3) / 4) * ((height + 3) / 4) * block
                              : std::uint64_t(width) * height * pixel;
            width = std::max(1u, width / 2);
            height = std::max(1u, height / 2);
        }
        estimate *= desc.ArraySize;
        if (estimate > cache_budget || estimate > cache_budget - bytes)
            throw Error("Editor material exceeds the preview texture cache budget");
        bytes += static_cast<std::size_t>(estimate);
    }
    return bytes;
}

struct Record
{
    std::shared_ptr<const MapParticlePreview> particle;
    bool pending{}, sky_priority{};
    std::string blocker;
    std::shared_ptr<const ModelPreview> model;
    std::shared_ptr<const ModelMaterialBinding> material;
    std::shared_ptr<const void> keep; // external-package assets: their opened package and material library
    fs::path source;                  // external-package assets: the package they were decoded from
    std::size_t bytes{};
    std::uint64_t touched{};
    bool urgent{}; // asked for by visible UI; moved to the queue front once
};
// A package outside the loaded catalog (installed-game library), opened once and shared by every material decoded
// from it. The records decoded from it keep this entry and its uploaded textures; the packages and the library close
// when nothing is left to decode (release) and open again with the next request.
struct ExternalSource
{
    std::mutex mutex;
    std::shared_ptr<void> textures;
    std::shared_ptr<const std::vector<Package>> packages;
    std::unique_ptr<ModelMaterialLibrary> library;
    ID3D11Device *device = nullptr;
    std::string error;
    bool opened = false;
    // Caller holds `mutex`.
    std::shared_ptr<const std::vector<Package>> open(const fs::path &path)
    {
        if (!opened)
        {
            opened = true;
            error.clear();
            try
            {
                const fs::path paths[] = {path};
                // Same mount rule as the catalog: a level package brings the packs the game mounts with it
                // (shaders, shared textures), so its materials resolve their dependencies like in game.
                const std::atomic_uint64_t current{1};
                packages = level_deps::with_dependencies(load_map_asset_provider_packages(paths), current, 1);
            }
            catch (const std::exception &e)
            {
                error = e.what();
            }
        }
        return packages;
    }
    bool release()
    {
        std::shared_ptr<const std::vector<Package>> old_packages;
        std::unique_ptr<ModelMaterialLibrary> old_library; // closes before the packages it reads
        {
            std::lock_guard lock(mutex);
            if (!packages)
                return false; // closed already; a failed open is not tried again
            if (library)
                textures = library->take_textures();
            old_packages = std::move(packages);
            old_library = std::move(library);
            opened = false;
        }
        return true;
    }
};
// The generated two-layer materials of painted terrain (map_terrain_blend.hpp): the catalog's packages plus one place
// for the pair being decoded. A decoded material keeps its uploaded textures, so nothing else stays.
struct BlendSource
{
    std::mutex mutex; // held while a pair is generated and decoded
    std::uint64_t generation{};
    std::vector<Package> packages;
    std::shared_ptr<void> textures; // shared by the pairs, as many of them use the same layers
    void close()
    {
        generation = 0;
        packages = {};
        textures.reset();
    }
};
struct Job
{
    std::size_t blend_top = SIZE_MAX; // blended pair: `row` is the base layer, this row the layer over it
    fs::path external;          // external-package asset: provider package path
    std::string external_name;  // and the asset's exact name in it (or its GUID, external_guid)
    std::uint64_t external_guid{};
    MapAssetKind external_kind = MapAssetKind::Material;
    std::size_t cache_budget{};
    std::uint64_t generation{};
    bool index{};
    std::shared_ptr<const std::vector<Package>> packages;
    std::shared_ptr<const Catalog> catalog;
    ComPtr<ID3D11Device> device;
    std::size_t row{};
    std::string cache_key;
};
struct Done
{
    std::uint64_t generation{};
    bool index{};
    std::string cache_key, error;
    std::shared_ptr<Catalog> catalog;
    Record value;
};
// Finished results waiting for the main thread's poll(). Records are shared_ptrs, so this bounds memory, not work:
// a small cap ties decode throughput to the editor frame rate (nothing decodes during long frames).
constexpr std::size_t kDoneQueue = 512;
// In-flight decode byte budget shared by all decodes: the RAM available at startup (RESOURCE_MAP_PREVIEW_DECODE_BYTES
// overrides).
std::uint64_t preview_decode_budget()
{
    if (const char *v = std::getenv("RESOURCE_MAP_PREVIEW_DECODE_BYTES"))
    {
        auto n = std::strtoull(v, nullptr, 10);
        if (n)
            return n;
    }
    return map_memory_budget(0);
}
// Rough decoded-size estimate from the asset's stored ranges/chunks; decode typically expands ~3x, floor 4 MiB.
std::uint64_t preview_decode_cost(const Catalog &catalog, std::size_t row)
{
    const auto ref = catalog.refs.at(row);
    const auto &asset = (*catalog.packages)[ref.package].assets[ref.asset];
    std::uint64_t n = asset.header.size + asset.data.size + asset.preload.size;
    for (const auto &c : asset.chunks)
        n += c.expanded ? c.expanded : c.stored;
    return std::max<std::uint64_t>(4ull << 20, n * 3);
}
class Service
{
    std::mutex budget_mutex;
    std::condition_variable budget_changed;
    std::uint64_t inflight_bytes{};
    bool budget_stopping{}; // guarded by budget_mutex; set by stop_workers so waiting decodes give up
    const std::uint64_t decode_budget = preview_decode_budget();
    struct DecodeSlot
    {
        Service &s;
        std::uint64_t n;
        bool stopped{};
        DecodeSlot(Service &owner, std::uint64_t bytes) : s(owner), n(std::min(bytes, owner.decode_budget))
        {
            if (!n)
                return;
            const auto room = [&] {
                return s.budget_stopping || s.inflight_bytes == 0 || s.inflight_bytes + n <= s.decode_budget;
            };
            std::unique_lock lock(s.budget_mutex);
            if (!room())
            {
                lock.unlock();
                const PermitPause pause; // others work while this one waits for memory
                lock.lock();
                s.budget_changed.wait(lock, room);
            }
            if (s.budget_stopping)
            {
                stopped = true;
                n = 0;
                return;
            }
            s.inflight_bytes += n;
        }
        ~DecodeSlot()
        {
            if (!n)
                return;
            {
                std::lock_guard lock(s.budget_mutex);
                s.inflight_bytes -= n;
            }
            s.budget_changed.notify_all();
        }
        DecodeSlot(const DecodeSlot &) = delete;
        DecodeSlot &operator=(const DecodeSlot &) = delete;
    };
    std::mutex mutex;
    std::deque<Job> jobs;
    std::deque<Done> done;
    bool stopping{};
    std::atomic_uint active{};
    // Material libraries between 2 jobs: a decode takes 1 and gives it back, so that its packages stay open. Those of
    // a superseded package set (another map opened) must not stay resident until the next decode.
    struct Library
    {
        std::uint64_t generation{};
        std::shared_ptr<const Catalog> catalog;
        std::unique_ptr<ModelMaterialLibrary> library;
    };
    std::vector<Library> libraries;
    bool release_libraries{};
    PoolQueue queue{[this] { return take(); }, true, map_available_cpus()}; // also counts decodes that wait for memory
    std::size_t trace_jobs{};
    // External-package material sources by package path (weak: owned by the records decoded from them).
    std::mutex external_mutex;
    std::map<std::string, std::weak_ptr<ExternalSource>> externals;
    std::atomic_bool externals_open{};
    bool release_externals{};
    // Closes the external packages (on the pool: closing a large package takes time).
    void close_externals()
    {
        std::vector<std::shared_ptr<ExternalSource>> sources;
        {
            std::lock_guard lock(external_mutex);
            for (const auto &[path, weak] : externals)
                if (auto source = weak.lock())
                    sources.push_back(std::move(source));
        }
        std::size_t closed = 0;
        for (const auto &source : sources)
            closed += source->release();
        rsr::load_trace("assets: closed the packages of " + std::to_string(closed) + " external sources");
    }
    std::shared_ptr<ExternalSource> external_source(const fs::path &path)
    {
        std::lock_guard lock(external_mutex);
        std::erase_if(externals, [](const auto &e) { return e.second.expired(); }); // sources no record holds now
        auto &slot = externals[path_text(path)];
        auto source = slot.lock();
        if (!source)
        {
            source = std::make_shared<ExternalSource>();
            slot = source;
        }
        return source;
    }
    // Model preview as the editor draws it: reference-posed (rig dropped), trimmed, sized for the cache. Shared by
    // catalog models and models of a package outside the catalog (request_external).
    static void decode_model(const std::shared_ptr<const std::vector<Package>> &packages, const Package &package,
                             const Asset &asset, const std::string &name, Done &result,
                             const std::shared_ptr<const void> &owner = {},
                             std::function<std::shared_ptr<const std::vector<Package>>()> reopen = {})
    {
        auto model = std::make_shared<ModelPreview>(preview_model(package, asset));
        // Rigged models are authored in a bone frame; the editor never skins, so bake the same
        // reference pose the Models thumbnails use (bind + root from the model's own sequence)
        // into the vertices. Rendering, bounds, picking and placement ghosts then share the
        // standing pose at true size. Posed vertices leave bind space, so the rig is dropped.
        if (!model->bones.empty())
        {
            std::string pose_note;
            try
            {
                if (auto posed = model_reference_pose(*packages, package, asset,
                                                      *model, pose_note, UnplacedRig::as_stored);
                    posed && posed->vertices.size() == model->vertices.size())
                {
                    for (std::size_t v = 0; v < posed->vertices.size(); ++v)
                    {
                        model->vertices[v].position = posed->vertices[v].position;
                        model->vertices[v].normal = posed->vertices[v].normal;
                    }
                    for (std::size_t v = 0; v < model->vertices.size(); ++v)
                        for (int k = 0; k < 3; ++k)
                        {
                            const float p = model->vertices[v].position[k];
                            model->bounds_min[k] = v ? std::min(model->bounds_min[k], p) : p;
                            model->bounds_max[k] = v ? std::max(model->bounds_max[k], p) : p;
                        }
                    for (auto &vertex : model->vertices)
                        std::vector<PreviewInfluence>().swap(vertex.influences);
                    std::vector<PreviewBone>().swap(model->bones);
                }
            }
            catch (const std::exception &e)
            {
                pose_note = std::string("bind pose: ") + e.what();
            }
            rsr::load_trace("assets: model pose " + name + ": " + pose_note);
        }
        (void)model_bytes(*model);
        if (map_model_trim())
            trim_map_model(*model);
        map::animated::register_source(model->source_guid, packages, std::size_t(&package - packages->data()),
                                       std::size_t(&asset - package.assets.data()), owner, std::move(reopen));
        result.value.bytes = model_bytes(*model);
        result.value.model = std::move(model);
    }
    // Decodes one model or material of a package outside the loaded catalog with the same model decode, material
    // library and preview profile as catalog assets. Dependencies the package does not hold degrade per dependency
    // (library rules).
    void decode_external(const Job &job, Done &result)
    {
        const bool model = job.external_kind == MapAssetKind::Model;
        result.value.source = job.external;
        if (!model && !job.device)
            throw Error("Editor material preview requires an active D3D11 device");
        if (!model && job.device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)
            throw Error("Editor background uploads require a thread-safe D3D11 device");
        auto source = external_source(job.external);
        std::unique_lock lock(source->mutex, std::defer_lock); // one open per package; other assets of it wait for that
        lock_paused(lock);
        externals_open = true;
        source->open(job.external);
        if (!source->packages || source->packages->empty())
            throw Error(source->error.empty() ? "Package could not be opened" : source->error);
        if (model)
        {
            // Opened packages are immutable: models of one package decode in parallel once it is open.
            const auto packages = source->packages;
            lock.unlock();
            const auto wanted = key(job.external_name);
            for (const auto &package : *packages)
                for (const auto &asset : package.assets)
                    if (asset.type == "mdl_" && !asset.name.empty() && key(asset.name) == wanted)
                    {
                        decode_model(packages, package, asset, job.external_name, result, source,
                                     [this, weak = std::weak_ptr(source), path = job.external] {
                                         const auto live = weak.lock();
                                         if (!live)
                                             return std::shared_ptr<const std::vector<Package>>();
                                         std::lock_guard open(live->mutex);
                                         externals_open = true;
                                         return live->open(path);
                                     });
                        result.value.keep = source;
                        return;
                    }
            throw Error("Model is not in its package: " + job.external_name);
        }
        if (!source->library || source->device != job.device.Get())
        {
            if (source->device != job.device.Get())
                source->textures.reset();
            source->library = std::make_unique<ModelMaterialLibrary>(source->packages, job.device.Get());
            source->library->set_preview_profile(
                unsigned(map_import_budget("RESOURCE_MAP_PREVIEW_TEXTURE_MAX", D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)),
                true, std::move(source->textures));
            source->device = job.device.Get();
        }
        // GUID requests carry no name: key() rejects empty names, so only name requests build one.
        const auto wanted = job.external_guid ? std::string{} : key(job.external_name);
        std::uint64_t guid = 0;
        bool vpk = false;
        std::string vpk_name;
        for (const auto &package : *source->packages)
            for (const auto &asset : package.assets)
                if (!guid && vpk_name.empty() &&
                    (job.external_guid ? asset.guid == job.external_guid && asset.type == "matl"
                                       : !asset.name.empty() && key(asset.name) == wanted &&
                                             (asset.type == "matl" ||
                                              (is_vpk_package(package) && lower(asset.type) == "vmt"))))
                {
                    vpk = is_vpk_package(package);
                    guid = asset.guid;
                    if (vpk)
                        vpk_name = asset.name;
                }
        if (!guid && vpk_name.empty())
            throw Error("Material is not in its package: " +
                        (job.external_guid ? "GUID " + hex64(job.external_guid) : job.external_name));
        auto material = std::make_shared<ModelMaterialBinding>(vpk ? source->library->resolve_vpk(vpk_name, {}, false)
                                                                   : source->library->resolve(guid));
        if (!*material)
            throw Error(material->blocker.empty() ? "Material is unavailable for preview" : material->blocker);
        result.value.bytes = material_bytes(*material, job.cache_budget);
        result.value.material = std::move(material);
        result.value.keep = source;
    }
    // Gives the core away while another job holds the lock.
    static void lock_paused(std::unique_lock<std::mutex> &lock)
    {
        if (lock.try_lock())
            return;
        const PermitPause pause;
        lock.lock();
    }
    BlendSource blends;
    std::atomic_bool blend_cancel{};
    // Another package set is open: the previous one must not stay resident here.
    void close_stale_blends()
    {
        std::unique_lock lock(blends.mutex, std::defer_lock);
        lock_paused(lock);
        if (blends.generation && blends.generation != generation.load())
            blends.close();
    }
    // A pair of painted layers through the game's own two-layer world shader: the material the map build generates
    // for them, decoded like every catalog material.
    void decode_blend(const Job &job, Done &result)
    {
        if (!job.device)
            throw Error("Editor material preview requires an active D3D11 device");
        if (job.device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)
            throw Error("Editor background uploads require a thread-safe D3D11 device");
        const auto &base = job.catalog->entries.at(job.row), &top = job.catalog->entries.at(job.blend_top);
        for (const auto *layer : {&base, &top})
            if (!layer->guid)
                throw Error("Layer " + layer->name + " is not a game RPAK material, so it has no game blend shader");
        std::unique_lock lock(blends.mutex, std::defer_lock);
        lock_paused(lock);
        if (job.generation != generation.load())
            return;
        const std::vector<Package> &loaded = *job.catalog->packages;
        const std::array<std::string, 2> pair[] = {{base.name, top.name}};
        const std::array<std::uint64_t, 2> guids[] = {{base.guid, top.guid}};
        map::TerrainBlendSynthesis made;
        std::string error;
        if (!map::synthesize_terrain_blend_materials(loaded, map::map_name_from_stem("blend_preview"), pair, guids, made, error,
                                                     &blend_cancel))
            throw Error(error);
        if (made.materials.empty())
            throw Error(made.problems.empty() ? "The game blend material could not be generated"
                                              : made.problems.front().text);
        if (blends.generation != job.generation)
        {
            blends.close();
            blends.packages.reserve(loaded.size() + 1);
            blends.packages.assign(loaded.begin(), loaded.end());
            blends.packages.emplace_back();
            blends.generation = job.generation;
        }
        blends.packages.back() = std::move(made.packages.at(made.materials.front().package));
        {
            ModelMaterialLibrary library(blends.packages, job.device.Get());
            library.set_preview_profile(
                unsigned(map_import_budget("RESOURCE_MAP_PREVIEW_TEXTURE_MAX", D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)), true,
                blends.textures);
            auto material = std::make_shared<ModelMaterialBinding>(library.resolve(made.materials.front().guid));
            blends.textures = library.take_textures();
            if (!*material)
                throw Error(material->blocker.empty() ? "The game blend material is unavailable for preview"
                                                      : material->blocker);
            result.value.bytes = material_bytes(*material, job.cache_budget);
            result.value.material = std::move(material);
        }
    }
    struct LibraryLease
    {
        Service &s;
        std::unique_ptr<Library> held = std::make_unique<Library>();
        LibraryLease(Service &owner, std::uint64_t generation) : s(owner)
        {
            held->generation = generation;
            std::lock_guard lock(s.mutex);
            const auto it = std::find_if(s.libraries.rbegin(), s.libraries.rend(),
                                         [&](const Library &l) { return l.generation == generation; });
            if (it == s.libraries.rend())
                return;
            *held = std::move(*it); // the one used last
            s.libraries.erase(std::next(it).base());
        }
        ~LibraryLease()
        {
            std::lock_guard lock(s.mutex);
            if (held->library && !s.stopping && held->generation == s.generation.load())
                s.libraries.push_back(std::move(*held));
        }
        LibraryLease(const LibraryLease &) = delete;
        LibraryLease &operator=(const LibraryLease &) = delete;
    };
    // The queue below asks for 1 job at a time; decode is background work: the UI/render thread keeps its core.
    PoolQueue::Job take()
    {
        std::lock_guard lock(mutex);
        if (stopping)
            return {};
        if (std::exchange(release_externals, false))
        {
            ask();
            return [this] { close_externals(); };
        }
        if (std::exchange(release_libraries, false))
        {
            std::vector<Library> old;
            for (auto &l : libraries)
                if (l.generation != generation.load())
                    old.push_back(std::move(l));
            std::erase_if(libraries, [](const Library &l) { return !l.library; });
            ask();
            return [this, old = std::make_shared<std::vector<Library>>(std::move(old))] {
                old->clear(); // final package releases happen outside the queue lock
                close_stale_blends();
            };
        }
        if (jobs.empty() || done.size() >= kDoneQueue)
            return {};
        auto job = std::make_shared<Job>(std::move(jobs.front()));
        jobs.pop_front();
        ++active;
        ask();
        return [this, job] { decode(*job); };
    }
    // mutex held: how many jobs could start now.
    void ask(bool prompt = false)
    {
        queue.ready((done.size() < kDoneQueue ? jobs.size() : 0) + release_externals + release_libraries, prompt);
    }
    void decode(const Job &job)
    {
            struct Busy
            {
                std::atomic_uint &count;
                ~Busy() { --count; }
            } busy{active};
            // Jobs at the same time share 1 open handle per STARPAK/VPK part; an idle queue holds none.
            const CompanionReadScope companion_reads;
            if (job.generation != generation.load())
                return;
            std::uint64_t decode_cost = 0;
            if (!job.index && job.catalog)
            {
                try
                {
                    decode_cost = preview_decode_cost(*job.catalog, job.row);
                }
                catch (...)
                {
                    decode_cost = 4ull << 20;
                }
            }
            else if (!job.external.empty())
                decode_cost = 4ull << 20; // same floor as a catalog material; the package opens once per source
            DecodeSlot decode_slot{*this, decode_cost};
            if (decode_slot.stopped || job.generation != generation.load())
                return;
            Done result;
            result.generation = job.generation;
            result.index = job.index;
            result.cache_key = job.cache_key;
            try
            {
                if (job.index)
                {
                    close_stale_blends();
                    rsr::load_trace("assets: make_catalog start");
                    result.catalog =
                        make_catalog(level_deps::with_dependencies(job.packages, generation, job.generation),
                                     generation, job.generation);
                    rsr::load_trace("assets: make_catalog done entries=" +
                                    std::to_string(result.catalog ? result.catalog->entries.size() : 0));
                }
                else if (!job.external.empty())
                    decode_external(job, result);
                else if (job.blend_top != SIZE_MAX)
                    decode_blend(job, result);
                else
                {
                    const auto &row = job.catalog->entries.at(job.row);
                    auto ref = job.catalog->refs.at(job.row);
                    const auto &package = (*job.catalog->packages)[ref.package];
                    const auto &asset = package.assets[ref.asset];
                    if (row.kind == MapAssetKind::Particle)
                    {
                        if (!job.device)
                            throw Error("Particle preview requires a hardware D3D11 device");
                        if (job.device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)
                            throw Error("Particle background uploads require a thread-safe D3D11 device");
                        auto definition = inspect_efct(package, asset);
                        auto compiled = compile_efct(definition, job.packages ? std::span<const Package>(*job.packages)
                                                                              : std::span<const Package>());
                        if (!compiled.program)
                            throw Error(compiled.blocker.empty() ? "Particle operators are not supported by the preview"
                                                                 : compiled.blocker);
                        auto info = efct_program_info(*compiled.program);
                        auto particle = std::make_shared<MapParticlePreview>();
                        particle->program = std::move(compiled.program);
                        particle->packages = job.catalog->packages;
                        particle->guid = row.guid;
                        EfctMaterialLibrary materials(*particle->packages, job.device.Get());
                        std::set<ID3D11Resource *> resources;
                        std::size_t retained = 4 * 1024 * 1024;
                        for (std::size_t layerIndex = 0; layerIndex < info.layers.size(); ++layerIndex)
                        {
                            const auto &layer = info.layers[layerIndex];
                            if (job.generation != generation.load())
                                throw Error("Particle preview snapshot was superseded");
                            auto binding = materials.resolve(layer.material, layer.trail ? EfctMaterialKind::Trail
                                                                                         : EfctMaterialKind::Sprite);
                            if (!binding && efct_layer_material_optional(*particle->program, layerIndex))
                            {
                                particle->materials.push_back(std::move(binding));
                                continue;
                            }
                            if (!binding)
                                throw Error(binding.blocker.empty() ? "Particle material is unavailable"
                                                                    : binding.blocker);
                            const auto &facade = binding.facade();
                            for (const auto &texture : {facade.texture, facade.rampTexture})
                                if (texture && texture->GetSRV())
                                {
                                    ComPtr<ID3D11Resource> resource;
                                    texture->GetSRV()->GetResource(&resource);
                                    if (resources.insert(resource.Get()).second)
                                    {
                                        ComPtr<ID3D11Texture2D> image;
                                        if (FAILED(resource.As(&image)))
                                            throw Error("Particle preview material texture is not2D");
                                        D3D11_TEXTURE2D_DESC desc{};
                                        image->GetDesc(&desc);
                                        std::uint64_t estimate = 0;
                                        unsigned w = desc.Width, h = desc.Height;
                                        for (unsigned mip = 0; mip < desc.MipLevels; ++mip)
                                        {
                                            estimate += std::uint64_t(w) * h * 16 * desc.ArraySize;
                                            w = std::max(1u, w / 2);
                                            h = std::max(1u, h / 2);
                                        }
                                        retained += std::size_t(estimate);
                                    }
                                }
                            particle->materials.push_back(std::move(binding));
                        }
                        result.value.bytes = retained;
                        result.value.particle = std::move(particle);
                    }
                    else if (row.kind == MapAssetKind::Model)
                    {
                        // One GUID can ship in several packages; the canonical copy is tried first, then every other
                        // loaded copy of the same identity (newest first), so a copy whose model data does not decode
                        // does not hide an asset another package provides intact.
                        try
                        {
                            decode_model(job.catalog->packages, package, asset, row.name, result);
                        }
                        catch (const std::exception &)
                        {
                            const auto &packages = *job.catalog->packages;
                            std::vector<std::size_t> copies;
                            if (row.guid)
                                if (const auto found = job.catalog->identities.find(row.guid);
                                    found != job.catalog->identities.end())
                                    for (const auto other : found->second)
                                        if (other != job.row && job.catalog->entries.at(other).kind == MapAssetKind::Model)
                                            copies.push_back(other);
                            std::stable_sort(copies.begin(), copies.end(), [&](std::size_t a, std::size_t b) {
                                const auto pa = job.catalog->refs.at(a).package, pb = job.catalog->refs.at(b).package;
                                return package_supersedes(packages[pa], pa, packages[pb], pb);
                            });
                            bool decoded = false;
                            for (const auto other : copies)
                            {
                                const auto copy = job.catalog->refs.at(other);
                                try
                                {
                                    decode_model(job.catalog->packages, packages[copy.package],
                                                 packages[copy.package].assets[copy.asset], row.name, result);
                                    decoded = true;
                                    break;
                                }
                                catch (const std::exception &)
                                {
                                }
                            }
                            if (!decoded)
                                throw;
                        }
                    }
                    else
                    {
                        if (!job.device)
                            throw Error("Editor material preview requires an active D3D11 device");
                        if (job.device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)
                            throw Error("Editor background uploads require a thread-safe D3D11 device");
                        const LibraryLease lease(*this, job.generation);
                        auto &library = lease.held->library;
                        if (!library)
                        {
                            library = std::make_unique<ModelMaterialLibrary>(*job.catalog->packages, job.device.Get());
                            library->set_preview_profile(
                                unsigned(map_import_budget("RESOURCE_MAP_PREVIEW_TEXTURE_MAX",
                                                           D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)),
                                true);
                            lease.held->catalog = job.catalog;
                        }
                        auto material = std::make_shared<ModelMaterialBinding>(
                            is_vpk_package(package) ? library->resolve_vpk(asset.name, {}, false)
                                                    : library->resolve(row.guid));
                        if (!*material)
                            throw Error(material->blocker.empty() ? "Loaded material is unavailable for preview"
                                                                  : material->blocker);
                        result.value.bytes = material_bytes(*material, job.cache_budget);
                        result.value.material = std::move(material);
                    }
                }
            }
            catch (const std::exception &e)
            {
                result.error = e.what();
                if (result.error.size() > 2048)
                    result.error.resize(2048);
            }
            catch (...)
            {
                // Any throw still completes the job (a failed record, not a terminated process or a record left
                // pending forever).
                result.error = "Asset decode failed with an unknown error";
            }
            if (job.generation != generation.load())
                return;
            {
                std::lock_guard lock(mutex);
                if (!stopping)
                    done.push_back(std::move(result));
                if (!job.index)
                {
                    ++trace_jobs;
                    if (jobs.empty())
                        rsr::load_trace("assets: decode queue drained, jobs so far=" + std::to_string(trace_jobs) +
                                        ", failures=" + std::to_string(traced_failures.load()));
                }
            }
    }

  public:
    std::atomic_uint64_t generation{1};
    MapAssetProgress progress;
    std::uint64_t revision = 1, material_revision = 1, geometry_revision = 1, catalog_revision = 1, clock{};
    std::size_t cache_budget = gpu_texture_budget(nullptr), resident_bytes = 0;
    // A request turned away by the byte budget since the last poll, and the record clock when that poll ended (a
    // record touched after it was used during the frame now being drawn).
    bool admission_refused = false;
    std::uint64_t polled_clock = 0;
    std::shared_ptr<const std::vector<Package>> packages;
    std::shared_ptr<const Catalog> catalog;
    ComPtr<ID3D11Device> device;
    std::map<std::string, Record> records;
    std::string catalog_error;
    bool indexing{};
    ~Service() { stop(); }
    void stop()
    {
        blend_cancel = true;
        {
            std::lock_guard lock(mutex);
            stopping = true;
            jobs.clear();
        }
        {
            std::lock_guard lock(budget_mutex);
            budget_stopping = true;
        }
        budget_changed.notify_all();
        queue.close();
    }
    void reset()
    {
        progress = {};
        ++material_revision;
        failed_total = ready_total = 0;
        drained_logged = true;
        ++geometry_revision;
        missing_requests.clear();
        auto next = ++generation;
        // When packages were only added, decoded assets stay usable: keep them and the current catalog until the new
        // index arrives, then drop just the ones whose source changed (see retain()).
        std::set<fs::path> present;
        if (packages)
            for (const auto &p : *packages)
                present.insert(p.path);
        const bool appended = catalog && catalog->packages &&
                              std::all_of(catalog->packages->begin(), catalog->packages->end(),
                                          [&](const Package &p) { return present.count(p.path) != 0; });
        if (!appended)
        {
            catalog.reset();
            records.clear();
        }
        std::erase_if(records, [](const auto &r) { return r.second.pending || !r.second.blocker.empty(); });
        resident_bytes = 0;
        for (const auto &r : records)
            resident_bytes += r.second.bytes;
        catalog_error.clear();
        indexing = bool(packages);
        ++revision;
        catalog_revision = ++catalog_sequence;
        {
            std::lock_guard lock(mutex);
            jobs.clear();
            done.clear();
            {
                Job job;
                job.generation = next;
                job.index = true;
                job.packages = packages;
                jobs.push_back(std::move(job));
            }
            release_libraries = true;
            ask();
        }
    }
    std::map<std::string, std::string> aliases, missing_requests;
    std::vector<std::string> document_providers;
    bool document_providers_pending = false;
    fs::path document; // the open map; decoded assets of a previous map are released when another one opens
    std::pair<std::size_t, std::string> locate(std::string_view name, MapAssetKind kind, std::uint64_t guid = 0) const
    {
        if (!guid && !name.empty())
        {
            auto normalized = key(name);
            if (kind == MapAssetKind::Material)
                while (MapMaterialNames::strip_front(normalized, map::map_material_names().source_prefixes))
                {
                }
            auto found = aliases.find(record_key(kind, normalized));
            if (found != aliases.end())
                return locate_catalog(catalog, found->second, kind, 0, indexing, catalog_error);
        }
        return locate_catalog(catalog, name, kind, guid, indexing, catalog_error);
    }
    // Editor roles (format placeholders such as the default face material, embedded tool
    // surfaces) never need a game package provider: the one shared rule of the material audit.
    static bool editor_only(std::string_view name, MapAssetKind kind, std::uint64_t guid)
    {
        return kind == MapAssetKind::Material && !guid && !name.empty() && map::world_material_editor_only(name);
    }
    bool request(std::string_view name, MapAssetKind kind, std::uint64_t guid = 0, bool sky = false,
                 bool urgent = false)
    {
        if (editor_only(name, kind, guid))
            return false;
        auto [row, why] = locate(name, kind, guid);
        if (row == SIZE_MAX)
        {
            if (catalog && !indexing && missing_requests.size() < 512)
            {
                auto identity = record_key(kind, guid ? "GUID " + hex64(guid) : std::string(name));
                missing_requests.insert_or_assign(std::move(identity), why);
            }
            return false;
        }
        if (kind != MapAssetKind::Model && !device)
            return false;
        const auto cache = record_key(kind, key(catalog->entries[row].name));
        if (indexing)
            return records.count(cache) != 0; // admitted again once the new catalog is in
        if (auto it = records.find(cache); it != records.end())
        {
            auto &record = it->second;
            if (urgent && !record.urgent && record.pending)
            {
                // Visible in the UI now: decode before queued background work (once per record).
                record.urgent = true;
                std::lock_guard lock(mutex);
                auto queued =
                    std::find_if(jobs.begin(), jobs.end(), [&](const Job &job) { return job.cache_key == cache; });
                if (queued != jobs.end())
                    std::rotate(jobs.begin(), queued, std::next(queued));
            }
            if (sky && !record.sky_priority)
            {
                record.sky_priority = true;
                if (record.pending)
                {
                    // A shared dependency may already be queued for an ordinary prop.
                    std::lock_guard lock(mutex);
                    auto queued =
                        std::find_if(jobs.begin(), jobs.end(), [&](const Job &job) { return job.cache_key == cache; });
                    if (queued != jobs.end())
                        std::rotate(jobs.begin(), queued, std::next(queued));
                }
                else if (record.model)
                    request_model_materials(*record.model, true);
            }
            return true;
        }
        if (records.size() >= cache_entries || resident_bytes >= cache_budget)
        {
            admission_refused = true; // poll() makes room from unused preview-only records
            return false;
        }
        // Each queued job owns one admitted record. The cache bounds this FIFO,
        // while DecodeSlot and kDoneQueue bound work in flight and completed results.
        std::lock_guard lock(mutex);
        Job job;
        job.cache_budget = cache_budget;
        job.generation = generation.load();
        job.catalog = catalog;
        job.device = device;
        job.row = row;
        job.cache_key = cache;
        if (sky || urgent)
            jobs.push_front(std::move(job));
        else
            jobs.push_back(std::move(job));
        Record record;
        record.sky_priority = sky;
        record.urgent = urgent;
        record.pending = true;
        record.touched = ++clock;
        records.emplace(cache, std::move(record));
        if (kind == MapAssetKind::Model)
            ++progress.models;
        else if (kind == MapAssetKind::Material)
            ++progress.materials;
        else
            ++progress.particles;
        ask(sky || urgent);
        return true;
    }
    // Two painted terrain layers drawn by the game's two-layer world shader. The key is no catalog name, so a changed
    // catalog drops the record (retain) and the next request generates it from the new packages.
    std::string blend_key(std::string_view base, std::string_view top, std::array<std::size_t, 2> &rows) const
    {
        rows = {locate(base, MapAssetKind::Material).first, locate(top, MapAssetKind::Material).first};
        if (!catalog || rows[0] == SIZE_MAX || rows[1] == SIZE_MAX)
            return {};
        return record_key(MapAssetKind::Material,
                          "blend " + catalog->entries[rows[0]].name + " + " + catalog->entries[rows[1]].name);
    }
    bool request_blend(std::string_view base, std::string_view top)
    {
        std::array<std::size_t, 2> rows;
        const auto cache = blend_key(base, top, rows);
        if (cache.empty() || indexing || !device)
            return false;
        if (records.contains(cache))
            return true;
        if (records.size() >= cache_entries || resident_bytes >= cache_budget)
        {
            admission_refused = true;
            return false;
        }
        std::lock_guard lock(mutex);
        Job job;
        job.cache_budget = cache_budget;
        job.generation = generation.load();
        job.catalog = catalog;
        job.device = device;
        job.row = rows[0];
        job.blend_top = rows[1];
        job.cache_key = cache;
        jobs.push_back(std::move(job));
        Record record;
        record.pending = true;
        record.touched = ++clock;
        records.emplace(cache, std::move(record));
        ++progress.materials;
        ask();
        return true;
    }
    Record *get_blend(std::string_view base, std::string_view top)
    {
        std::array<std::size_t, 2> rows;
        const auto cache = blend_key(base, top, rows);
        const auto found = cache.empty() ? records.end() : records.find(cache);
        if (found == records.end())
            return nullptr;
        found->second.touched = ++clock;
        return &found->second;
    }
    // Model or material of a package outside the loaded catalog, decoded at the queue front (visible UI only). Its
    // record key carries the package, so it never stands in for a catalog asset of the same name or GUID.
    static std::string external_key(MapAssetKind kind, const fs::path &package, std::string_view name,
                                    std::uint64_t guid = 0)
    {
        return record_key(kind, "@" + path_text(package) + "|" + (guid ? "GUID " + hex64(guid) : key(name)));
    }
    bool request_external(const fs::path &package, std::string_view name, MapAssetKind kind = MapAssetKind::Material,
                          std::uint64_t guid = 0)
    {
        if (package.empty() || (name.empty() && !guid) || indexing ||
            (kind != MapAssetKind::Model && !device) || kind == MapAssetKind::Particle)
            return false;
        const auto cache = external_key(kind, package, name, guid);
        if (records.contains(cache))
            return true;
        if (records.size() >= cache_entries || resident_bytes >= cache_budget)
        {
            admission_refused = true; // poll() makes room from unused preview-only records
            return false;
        }
        std::lock_guard lock(mutex);
        Job job;
        job.cache_budget = cache_budget;
        job.generation = generation.load();
        job.device = device;
        job.cache_key = cache;
        job.external = package;
        job.external_name = std::string(name);
        job.external_guid = guid;
        job.external_kind = kind;
        jobs.push_front(std::move(job));
        Record record;
        record.pending = true;
        record.urgent = true;
        record.source = package;
        record.touched = ++clock;
        records.emplace(cache, std::move(record));
        ++(kind == MapAssetKind::Model ? progress.models : progress.materials);
        ask(true);
        return true;
    }
    Record *get_external(const fs::path &package, std::string_view name, MapAssetKind kind = MapAssetKind::Material,
                         std::uint64_t guid = 0)
    {
        if (package.empty() || (name.empty() && !guid))
            return nullptr;
        auto found = records.find(external_key(kind, package, name, guid));
        if (found == records.end())
            return nullptr;
        found->second.touched = ++clock;
        return &found->second;
    }
    Record *get(std::string_view name, MapAssetKind kind, std::uint64_t guid = 0)
    {
        auto [row, why] = locate(name, kind, guid);
        if (row == SIZE_MAX)
            return nullptr;
        auto found = records.find(record_key(kind, key(catalog->entries[row].name)));
        if (found == records.end())
            return nullptr;
        found->second.touched = ++clock;
        return &found->second;
    }
    // Materials of every bodymodel-0 submesh (all LODs, default skin), as the editor binds them. A model decoded from
    // a package outside the catalog (source) takes them from that package.
    void request_model_materials(const ModelPreview &model, bool sky, const fs::path &source = {})
    {
        std::set<std::uint64_t> guids;
        std::set<std::string> names;
        for (const auto &mesh : model.submeshes)
        {
            if (mesh.bodymodel)
                continue;
            std::uint32_t slot = mesh.material_slot;
            if (!model.skin_families.empty() && slot < model.skin_families[0].size())
                slot = model.skin_families[0][slot];
            if (slot >= model.materials.size())
                continue;
            const auto &material = model.materials[slot];
            if (material.guid)
                guids.insert(material.guid);
            else if (!material.name.empty())
                names.insert(material.name);
        }
        if (!source.empty())
        {
            for (auto guid : guids)
                request_external(source, {}, MapAssetKind::Material, guid);
            for (const auto &name : names)
                request_external(source, name);
            return;
        }
        for (auto guid : guids)
            request({}, MapAssetKind::Material, guid, sky);
        for (const auto &name : names)
            request(name, MapAssetKind::Material, 0, sky);
    }
    std::atomic_size_t traced_failures{};
    void trace_failure(const std::string &key, const std::string &why)
    {
        if (key.starts_with("M:") && rsr::env_setting("RSR_MATERIAL_TRACE"))
            std::fprintf(stderr, "[material-fallback-trace] asset %s: BLOCKED: %s\n", key.c_str() + 2, why.c_str());
        if (++traced_failures <= 64)
        {
            rsr::load_trace("assets: failed " + key + ": " + why);
        }
    }
    bool sources_open() const { return externals_open; }
    void close_sources()
    {
        if (pending() || indexing || active || map::animated::pending() || !externals_open.exchange(false))
            return;
        {
            std::lock_guard lock(mutex);
            release_externals = true;
            ask();
        }
    }
    std::size_t pending()
    {
        std::lock_guard lock(mutex);
        return jobs.size() + done.size() + active.load();
    }
    // Drains finished results under a per-frame time budget (RESOURCE_MAP_PREVIEW_POLL_MS, default 4 ms) so a burst of
    // completions never hitches the editor; leftovers stay queued in order for the next frame. The catalog result is
    // cheap
    // and always applied. At least one result is applied per call so progress is guaranteed.
    static double poll_budget_ms()
    {
        static const double ms = [] {
            if (const char *v = std::getenv("RESOURCE_MAP_PREVIEW_POLL_MS"))
            {
                double n = std::atof(v);
                if (n > 0)
                    return n;
            }
            // A quarter of the primary display's frame period, so applying results never takes a whole frame.
            DEVMODEW mode{};
            mode.dmSize = sizeof(mode);
            const double hz = EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1
                                  ? double(mode.dmDisplayFrequency)
                                  : 60.;
            return 1000. / hz / 4.;
        }();
        return ms;
    }
    // Records decoded from the previous catalog survive while the new one resolves their name to the same source.
    // Materials and particles that had missing dependencies are decoded again: an added package may supply them.
    void retain(const Catalog *previous)
    {
        const auto entry = [](const Catalog *c, const std::string &name) -> const MapAssetEntry * {
            if (!c)
                return nullptr;
            const auto found = c->names.find(name);
            return found == c->names.end() || found->second.empty() ? nullptr : &c->entries[found->second.front()];
        };
        std::erase_if(records, [&](const auto &r) {
            if (r.second.keep)
                return false; // decoded from a package outside the catalog (request_external): catalog-independent
            const auto *was = entry(previous, r.first), *now = entry(catalog.get(), r.first);
            return !was || !now || was->guid != now->guid || was->package != now->package ||
                   was->blocker != now->blocker || (!r.second.model && was->missing_dependencies);
        });
        resident_bytes = 0;
        std::vector<std::pair<std::shared_ptr<const ModelPreview>, bool>> models;
        for (const auto &r : records)
        {
            resident_bytes += r.second.bytes;
            if (r.second.model && r.second.source.empty()) // external models keep their own package's materials
                models.emplace_back(r.second.model, r.second.sky_priority);
        }
        for (const auto &[model, sky] : models)
            request_model_materials(*model, sky);
    }
    std::size_t failed_total = 0, ready_total = 0;
    bool drained_logged = true;
    std::size_t trace_model_bytes = 0, trace_material_bytes = 0;
    void poll(double budget_ms = 0)
    {
        const auto deadline =
            std::chrono::steady_clock::now() +
            std::chrono::microseconds(std::int64_t((budget_ms > 0 ? budget_ms : poll_budget_ms()) * 1000));
        std::deque<Done> completed;
        {
            std::lock_guard lock(mutex);
            completed.swap(done);
        }
        std::size_t applied = 0;
        while (!completed.empty())
        {
            if (applied && std::chrono::steady_clock::now() >= deadline)
            {
                std::lock_guard lock(mutex);
                while (!completed.empty())
                {
                    done.push_front(std::move(completed.back()));
                    completed.pop_back();
                }
                break;
            }
            ++applied;
            Done result = std::move(completed.front());
            completed.pop_front();
            if (result.generation != generation.load())
                continue;
            if (result.index)
            {
                ++geometry_revision;
                ++material_revision;
            }
            else if (result.cache_key.starts_with("R:"))
            {
                --progress.models;
                ++geometry_revision;
            }
            else if (result.cache_key.starts_with("M:"))
            {
                --progress.materials;
                ++material_revision;
            }
            else
                --progress.particles;
            if (result.index)
            {
                const auto previous = std::move(catalog);
                catalog = std::move(result.catalog);
                catalog_error = std::move(result.error);
                indexing = false;
                catalog_revision = ++catalog_sequence;
                retain(previous.get());
            }
            else
            {
                auto found = records.find(result.cache_key);
                if (found == records.end())
                    continue;
                result.value.blocker = std::move(result.error);
                if (!result.value.blocker.empty())
                    trace_failure(result.cache_key, result.value.blocker);
                result.value.touched = ++clock;
                resident_bytes += result.value.bytes;
                (result.value.model ? trace_model_bytes : trace_material_bytes) += result.value.bytes;
                result.value.sky_priority = found->second.sky_priority;
                found->second = std::move(result.value);
                if (found->second.blocker.empty())
                    ++ready_total;
                else
                    ++failed_total;
                if (found->second.model)
                {
                    if (found->second.sky_priority)
                        rsr::load_trace("assets: sky model decoded " + result.cache_key);
                    request_model_materials(*found->second.model, found->second.sky_priority,
                                            found->second.source);
                }
            }
            ++revision;
            drained_logged = false;
        }
        {
            std::lock_guard lock(mutex);
            ask(); // there is room for results again
        }
        if (!drained_logged && pending() == 0)
        {
            drained_logged = true;
            rsr::load_trace("assets: queue drained ready=" + std::to_string(ready_total) + " failed=" +
                            std::to_string(failed_total) + " model MiB=" + std::to_string(trace_model_bytes >> 20) +
                            " other MiB=" + std::to_string(trace_material_bytes >> 20) + " private MiB=" +
                            std::to_string(level_deps::private_mb()) + " " + rsr::texture_upload_stats());
        }
        // The budget admits (see request()); catalog records are never erased here: the editor caches their binding
        // pointers and the open map would reload them. A refusal would otherwise last the whole session (every later
        // preview model, ghost and tile stays empty until restart), so room comes from records decoded for previews
        // alone (external packages, outside the open map) that nobody holds and nothing used since the previous poll,
        // least recently used first. Their bindings are fetched per use (valid until the next poll, see the header)
        // and asked for again when shown. A package's materials go only once no resident model of it remains.
        if (admission_refused)
            make_room();
        admission_refused = false;
        polled_clock = clock;
    }
    void make_room()
    {
        const auto idle = [&](const Record &r) {
            return !r.pending && !r.source.empty() && r.touched <= polled_clock && (!r.model || r.model.use_count() == 1) &&
                   (!r.material || r.material.use_count() == 1) && (!r.particle || r.particle.use_count() == 1);
        };
        std::vector<std::map<std::string, Record>::iterator> models, materials;
        for (auto it = records.begin(); it != records.end(); ++it)
            if (idle(it->second))
                (it->second.model ? models : materials).push_back(it);
        const auto oldest = [](const auto &a, const auto &b) { return a->second.touched < b->second.touched; };
        std::sort(models.begin(), models.end(), oldest);
        std::sort(materials.begin(), materials.end(), oldest);
        std::size_t released = 0, freed = 0;
        const auto release = [&](std::map<std::string, Record>::iterator it) {
            resident_bytes -= std::min(resident_bytes, it->second.bytes);
            freed += it->second.bytes;
            records.erase(it);
            ++released;
        };
        for (auto it : models)
        {
            if (resident_bytes < cache_budget)
                break;
            release(it);
        }
        if (resident_bytes >= cache_budget)
        {
            std::set<fs::path> with_models;
            for (const auto &[key, r] : records)
                if (r.model && !r.source.empty())
                    with_models.insert(r.source);
            for (auto it : materials)
            {
                if (resident_bytes < cache_budget)
                    break;
                if (!with_models.contains(it->second.source))
                    release(it);
            }
        }
        if (released)
        {
            ++revision;
            ++material_revision;
            ++geometry_revision;
            rsr::load_trace("assets: budget released " + std::to_string(released) + " unused preview assets, MiB=" +
                            std::to_string(freed >> 20));
        }
    }
};
std::unique_ptr<Service> state;
bool service_shut_down = false; // both guarded by map_assets_mutex()
// Never recreated after shutdown_map_assets(): a late caller (e.g. a build worker that was blocked on the mutex) gets
// an error instead.
Service &service()
{
    if (!state)
    {
        if (service_shut_down)
            throw Error("Map asset service is shut down");
        state = std::make_unique<Service>();
    }
    return *state;
}
}
std::recursive_mutex &map_assets_mutex()
{
    static std::recursive_mutex mutex;
    return mutex;
}
void map_assets_set_packages(std::shared_ptr<const std::vector<Package>> packages)
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    auto &s = service();
    if (s.packages == packages)
        return;
    clear_map_particle_preview();
    s.packages = std::move(packages);
    s.document_providers_pending = false;
    s.reset();
}
MapAssetSidecar read_map_asset_sidecar(const fs::path &document)
{
    auto sidecar = document;
    sidecar += L".assets.json";
    MapAssetSidecar out;
    auto &aliases = out.aliases;
    auto &providers = out.providers;
    if (fs::exists(sidecar))
    {
        if (fs::file_size(sidecar) > map_memory_budget(0))
            throw Error("Map asset bindings exceed the available memory");
        std::ifstream stream(sidecar, std::ios::binary);
        std::string text{std::istreambuf_iterator<char>(stream), {}};
        if (stream.bad())
            throw Error("Cannot read map asset bindings");
        rapidjson::Document json;
        json.Parse(text.data(), text.size());
        if (json.HasParseError() || !json.IsObject() || !json.HasMember("schema") || !json["schema"].IsString() ||
            std::string_view(json["schema"].GetString()) != "resource-map-editor-assets-v1" ||
            !json.HasMember("providers") || !json["providers"].IsArray() || !json.HasMember("bindings") ||
            !json["bindings"].IsArray())
            throw Error("Unsupported map asset bindings");
        for (const auto &item : json["providers"].GetArray())
        {
            if (!item.IsString())
                throw Error("Invalid map package path");
            auto path = path_utf8(item.GetString());
            if (path.is_relative())
                path = sidecar.parent_path() / path;
            providers.push_back(path_text(target_games::here(fs::absolute(path)))); // never another game's files
        }
        for (const auto &item : json["bindings"].GetArray())
        {
            if (!item.IsObject() || !item.HasMember("kind") || !item["kind"].IsString() || !item.HasMember("source") ||
                !item["source"].IsString() || !item.HasMember("target") || !item["target"].IsString())
                throw Error("Invalid map asset alias");
            auto kind = std::string_view(item["kind"].GetString());
            if (kind != "material" && kind != "model" && kind != "particle")
                throw Error("Unsupported map asset kind");
            auto type = kind == "material" ? MapAssetKind::Material
                        : kind == "model"  ? MapAssetKind::Model
                                           : MapAssetKind::Particle;
            auto source = key(item["source"].GetString());
            if (type == MapAssetKind::Material && source.starts_with("textures/"))
                source.erase(0, 9);
            auto target = key(item["target"].GetString());
            auto [found, inserted] = aliases.emplace(record_key(type, source), target);
            if (!inserted && found->second != target)
                throw Error("Conflicting map asset bindings");
        }
    }
    return out;
}
void map_assets_open_document(const fs::path &document)
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    auto &s = service();
    auto sidecar = read_map_asset_sidecar(document);
    auto &aliases = sidecar.aliases;
    auto &providers = sidecar.providers;
    if (s.aliases != aliases)
    {
        ++s.material_revision;
        s.catalog_revision = ++catalog_sequence;
    }
    s.aliases = std::move(aliases);
    s.document_providers = providers;
    // Until the new document's provider set is mounted (even an empty one), the mounted snapshot belongs to the
    // previous document and must not be saved into this one's sidecar.
    s.document_providers_pending = s.document != document || !providers.empty();
    if (!s.document.empty() && s.document != document)
    {
        // A different map: its assets are requested afresh, so drop everything decoded for the previous one (models,
        // materials and the textures and external packages they hold). In-flight decodes stay and finish normally.
        const auto before = s.records.size();
        std::erase_if(s.records, [](const auto &r) { return !r.second.pending; });
        s.resident_bytes = 0;
        for (const auto &r : s.records)
            s.resident_bytes += r.second.bytes;
        ++s.material_revision;
        rsr::load_trace("assets: map change released " + std::to_string(before - s.records.size()) +
                        " decoded assets of the previous map");
    }
    s.document = document;
    s.missing_requests.clear();
    ++s.revision;
    universal_queue_map_providers(std::move(providers));
}
fs::path map_assets_document_file()
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    const auto &s = service();
    return s.document.empty() ? fs::path{} : fs::path(s.document.wstring() + L".assets.json");
}
void map_assets_save_document(const fs::path &document)
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    if (document.empty())
        throw Error("Cannot save asset bindings without a map path");
    auto &s = service();
    auto sidecar = fs::absolute(document);
    sidecar += L".assets.json";
    rapidjson::Document json;
    json.SetObject();
    if (fs::exists(sidecar))
    {
        auto attributes = GetFileAttributesW(sidecar.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            !fs::is_regular_file(sidecar) || fs::file_size(sidecar) > map_memory_budget(0))
            throw Error("Cannot replace map asset bindings: companion is not a regular owned metadata file");
        std::ifstream input(sidecar, std::ios::binary);
        if (!input)
            throw Error("Cannot read existing map asset bindings: " + path_text(sidecar));
        std::string text{std::istreambuf_iterator<char>(input), {}};
        if (input.bad())
            throw Error("Cannot read existing map asset bindings: " + path_text(sidecar));
        json.Parse(text.data(), text.size());
        if (json.HasParseError() || !json.IsObject() || !json.HasMember("schema") || !json["schema"].IsString() ||
            std::string_view(json["schema"].GetString()) != "resource-map-editor-assets-v1")
            throw Error("Existing .assets.json belongs to another format; it was preserved: " + path_text(sidecar));
    }
    std::map<std::string, std::string> providers;
    auto add = [&](const std::string &path) {
        auto absolute = path_text(fs::absolute(path_utf8(path)).lexically_normal());
        auto identity = lower(absolute);
        std::replace(identity.begin(), identity.end(), '\\', '/');
        providers.emplace(std::move(identity), std::move(absolute));
    };
    for (const auto &path : s.document_providers)
        add(path);
    // While opening another document, the retained snapshot still belongs to the
    // previous document. Keep the newly declared providers rather than that snapshot.
    if (!s.document_providers_pending && s.packages)
        for (const auto &package : *s.packages)
            add(path_text(package.path));
    if (providers.empty() && s.aliases.empty())
        return;
    auto &allocator = json.GetAllocator();
    auto replace = [&](const char *name, rapidjson::Value value) {
        if (json.HasMember(name))
            json[name] = std::move(value);
        else
            json.AddMember(rapidjson::Value(name, allocator), std::move(value), allocator);
    };
    replace("schema", rapidjson::Value("resource-map-editor-assets-v1", allocator));
    if (const auto *game = target_games::current().game; game && !json.HasMember("game")) // changed only when the user says so
        json.AddMember("game", rapidjson::Value(game->id.c_str(), allocator), allocator);
    auto absoluteDocument = path_text(fs::absolute(document).lexically_normal());
    replace("document", rapidjson::Value(absoluteDocument.c_str(), allocator));
    rapidjson::Value list(rapidjson::kArrayType);
    for (const auto &[identity, path] : providers)
        list.PushBack(rapidjson::Value(path.c_str(), allocator), allocator);
    replace("providers", std::move(list));
    rapidjson::Value bindings(rapidjson::kArrayType);
    for (const auto &[source, target] : s.aliases)
    {
        rapidjson::Value row(rapidjson::kObjectType);
        const char *kind = source.starts_with("R:") ? "model" : source.starts_with("M:") ? "material" : "particle";
        row.AddMember("kind", rapidjson::Value(kind, allocator), allocator);
        row.AddMember("source", rapidjson::Value(source.c_str() + 2, allocator), allocator);
        row.AddMember("target", rapidjson::Value(target.c_str(), allocator), allocator);
        bindings.PushBack(std::move(row), allocator);
    }
    replace("bindings", std::move(bindings));
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
    json.Accept(writer);

    auto temporary = sidecar;
    temporary += L".tmp-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        throw Error("Cannot create map asset bindings: Windows error " + std::to_string(GetLastError()));
    DWORD written = 0;
    bool okay = WriteFile(file, buffer.GetString(), static_cast<DWORD>(buffer.GetSize()), &written, nullptr) &&
                written == buffer.GetSize() && FlushFileBuffers(file);
    auto error = GetLastError();
    CloseHandle(file);
    if (!okay)
    {
        DeleteFileW(temporary.c_str());
        throw Error("Cannot write map asset bindings: Windows error " + std::to_string(error));
    }
    if (!MoveFileExW(temporary.c_str(), sidecar.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        error = GetLastError();
        DeleteFileW(temporary.c_str());
        throw Error("Cannot publish map asset bindings; previous file preserved: Windows error " +
                    std::to_string(error));
    }
}
void map_assets_poll(ID3D11Device *device, double budget_ms)
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    if (device && FAILED(device->GetDeviceRemovedReason()))
        device = nullptr;
    auto &s = service();
    if (s.device.Get() != device)
    {
        s.cache_budget = gpu_texture_budget(device);
        rsr::load_trace("assets: device cache budget MiB=" + std::to_string(s.cache_budget >> 20));
        clear_map_particle_preview();
        // Catalog indexing is CPU-only. Keep an existing or in-flight index
        // on first device attachment, before any preview records exist.
        const bool keep_index = !s.device && device && s.packages && s.records.empty();
        s.device = device;
        if (!keep_index)
            s.reset();
    }
    s.poll(budget_ms);
}
bool map_assets_sources_open()
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    return state && state->sources_open();
}
void map_assets_close_sources()
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    if (state)
        state->close_sources();
}
std::uint64_t map_assets_revision()
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    return state ? state->revision : 0;
}
std::uint64_t map_assets_material_revision()
{
    std::lock_guard lock(map_assets_mutex());
    return state ? state->material_revision : 0;
}
MapAssetProgress map_assets_progress()
{
    std::lock_guard lock(map_assets_mutex());
    if (!state)
        return {};
    auto result = state->progress;
    result.indexing = state->indexing;
    return result;
}
ModelPreview map_model_bind_space(const Package &package, const Asset &asset)
{
    auto model = preview_model(package, asset);
    if (map_model_trim())
        drop_other_bodymodels(model);
    return model;
}
std::uint64_t map_assets_geometry_revision()
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    return (state ? state->geometry_revision : 0) + map::animated::revision();
}
std::uint64_t map_assets_catalog_revision()
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    return state ? state->catalog_revision : 0;
}
std::size_t map_assets_pending()
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    return state ? state->pending() : 0;
}
std::shared_ptr<const std::vector<Package>> map_assets_resolved_packages()
{
    std::lock_guard lock(map_assets_mutex());
    return state && state->catalog && !state->indexing ? state->catalog->packages : nullptr;
}
std::shared_ptr<const std::vector<Package>> map_assets_packages()
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    return state ? state->packages : nullptr;
}
std::string map_assets_memory_report()
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    std::string out = "private MiB=" + std::to_string(level_deps::private_mb());
    if (state && state->device)
    {
        ComPtr<IDXGIDevice> dx;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIAdapter3> adapter3;
        DXGI_QUERY_VIDEO_MEMORY_INFO local{}, shared{};
        if (SUCCEEDED(state->device.As(&dx)) && SUCCEEDED(dx->GetAdapter(&adapter)) &&
            SUCCEEDED(adapter.As(&adapter3)) &&
            SUCCEEDED(adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local)) &&
            SUCCEEDED(adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &shared)))
            out += " vram MiB=" + std::to_string(local.CurrentUsage >> 20) +
                   " shared-gpu MiB=" + std::to_string(shared.CurrentUsage >> 20);
    }
    std::size_t live = 0, held = 0;
    {
        std::lock_guard lock(level_deps::cache_mutex);
        for (const auto &[id, entry] : level_deps::cache)
            live += !entry.package.expired();
        held = level_deps::recent.size();
    }
    out += " open packs=" + std::to_string(live) + " held deps=" + std::to_string(held);
    if (state)
        out += " providers=" + std::to_string(state->packages ? state->packages->size() : 0) +
               " catalog packs=" +
               std::to_string(state->catalog && state->catalog->packages ? state->catalog->packages->size() : 0) +
               " records=" + std::to_string(state->records.size()) +
               " resident MiB=" + std::to_string(state->resident_bytes >> 20);
    std::uint64_t expanded = 0;
    std::string images;
    for (const auto &image : expanded_images())
    {
        expanded += image.bytes;
        images += " " + path_text(image.path.filename()) + ":" + std::to_string(image.bytes >> 20) + "x" +
                  std::to_string(image.holders);
    }
    out += " expanded MiB=" + std::to_string(expanded >> 20) + " [" + images + " ]";
    const auto ts = rsr::tex_stream::stats();
    return out + " streamed MiB=" + std::to_string(ts.resident_bytes >> 20) +
           " stream pending=" + std::to_string(ts.pending + ts.in_flight);
}
MapAssetLoadingSummary map_assets_loading_summary()
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    MapAssetLoadingSummary out;
    if (!state)
        return out;
    auto &s = *state;
    out.indexing = s.indexing;
    out.catalog_ready = bool(s.catalog) && !s.indexing;
    out.catalog_error = s.catalog_error;
    out.packages = s.packages ? s.packages->size() : 0;
    out.jobs = s.pending();
    auto counts = [&](MapAssetKind kind) -> MapAssetLoadingSummary::Counts & {
        return kind == MapAssetKind::Model      ? out.models
               : kind == MapAssetKind::Material ? out.materials
                                                : out.particles;
    };
    auto error = [&](const std::string &value) { out.errors.push_back(value); };
    if (s.catalog)
        for (const auto &row : s.catalog->entries)
        {
            ++counts(row.kind).catalog;
            if (!row.blocker.empty())
                out.blocked.push_back(row.name + " (" + path_text(fs::path(path_utf8(row.package)).filename()) + ", GUID " +
                                      hex64(row.guid) + "): " + row.blocker);
        }
    for (const auto &[name, record] : s.records)
    {
        auto kind = name.starts_with("R:")   ? MapAssetKind::Model
                    : name.starts_with("M:") ? MapAssetKind::Material
                                             : MapAssetKind::Particle;
        auto &c = counts(kind);
        if (record.pending)
            ++c.pending;
        else if (!record.blocker.empty())
        {
            ++c.failed;
            error(name.substr(2) + ": " + record.blocker);
        }
        else if (record.model || record.material || record.particle)
            ++c.ready;
    }
    // Only classify absent providers after indexing has finished; queued work is not missing.
    std::set<std::string> missing_names;
    if (out.catalog_ready)
        for (const auto &[source, target] : s.aliases)
        {
            auto kind = source.starts_with("R:")   ? MapAssetKind::Model
                        : source.starts_with("M:") ? MapAssetKind::Material
                                                   : MapAssetKind::Particle;
            if (s.editor_only(source.substr(2), kind, 0))
                continue;
            auto [row, why] = s.locate(source.substr(2), kind);
            if (row == SIZE_MAX)
            {
                ++counts(kind).missing;
                missing_names.insert(source);
                error(source.substr(2) + ": " + why);
            }
        }
    for (const auto &[source, why] : s.missing_requests)
        if (!missing_names.contains(source))
        {
            auto kind = source.starts_with("R:")   ? MapAssetKind::Model
                        : source.starts_with("M:") ? MapAssetKind::Material
                                                   : MapAssetKind::Particle;
            ++counts(kind).missing;
            error(source.substr(2) + ": " + why);
        }
    return out;
}
bool map_assets_have_packages()
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    return state && state->packages && !state->packages->empty();
}
bool map_assets_catalog_ready()
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    return state && state->catalog && !state->indexing;
}
const std::vector<MapAssetEntry> &map_assets_catalog()
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    static const std::vector<MapAssetEntry> empty;
    return state && state->catalog ? state->catalog->entries : empty;
}
bool map_assets_request_material(std::string_view name)
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    return service().request(name, MapAssetKind::Material);
}
bool map_assets_request_material_visible(std::string_view name)
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    auto &s = service();
    if (s.request(name, MapAssetKind::Material, 0, false, true))
        return true;
    return s.indexing || s.locate(name, MapAssetKind::Material).first != SIZE_MAX;
}
int map_assets_material_identity(std::string_view name, MapAssetMaterialIdentity &out)
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    out = {};
    if (!state || !state->catalog || state->indexing || !state->catalog->packages)
        return -1;
    const auto &catalog = *state->catalog;
    const auto row = state->locate(name, MapAssetKind::Material).first;
    if (row == SIZE_MAX || row >= catalog.refs.size() || row >= catalog.entries.size())
        return 0;
    const auto ref = catalog.refs[row];
    if (ref.package >= catalog.packages->size() || ref.asset >= (*catalog.packages)[ref.package].assets.size())
        return 0;
    const auto &package = (*catalog.packages)[ref.package];
    out.packages = catalog.packages;
    if (is_vpk_package(package))
        out.vmt_name = package.assets[ref.asset].name;
    else
        out.guid = catalog.entries[row].guid;
    return 1;
}
const ModelMaterialBinding *map_assets_get_material_from(const fs::path &package, std::string_view name)
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    if (!state)
        return nullptr;
    auto *value = state->get_external(package, name);
    return value && value->material ? value->material.get() : nullptr;
}
bool map_assets_request_material_from(const fs::path &package, std::string_view name)
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    return service().request_external(package, name);
}
const ModelMaterialBinding *map_assets_get_material_guid_from(const fs::path &package, std::uint64_t guid)
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    if (!state || !guid)
        return nullptr;
    auto *value = state->get_external(package, {}, MapAssetKind::Material, guid);
    return value && value->material ? value->material.get() : nullptr;
}
bool map_assets_request_material_guid_from(const fs::path &package, std::uint64_t guid)
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    return guid && service().request_external(package, {}, MapAssetKind::Material, guid);
}
bool map_assets_request_material_blend(std::string_view base, std::string_view top)
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    return service().request_blend(base, top);
}
const ModelMaterialBinding *map_assets_get_material_blend(std::string_view base, std::string_view top)
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    if (!state)
        return nullptr;
    auto *value = state->get_blend(base, top);
    return value && value->material ? value->material.get() : nullptr;
}
bool map_assets_request_model_from(const fs::path &package, std::string_view name)
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    return service().request_external(package, name, MapAssetKind::Model);
}
std::shared_ptr<const ModelPreview> map_assets_get_model_from(const fs::path &package, std::string_view name)
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    if (!state)
        return {};
    auto *value = state->get_external(package, name, MapAssetKind::Model);
    return value ? value->model : nullptr;
}
MapAssetStatus map_assets_status_from(const fs::path &package, std::string_view name, MapAssetKind kind)
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    MapAssetStatus out;
    if (!state)
        return out;
    const auto found = state->records.find(Service::external_key(kind, package, name));
    if (found == state->records.end())
        return out;
    out.requested = true;
    out.pending = found->second.pending;
    out.blocker = found->second.blocker;
    return out;
}
fs::path map_assets_model_package(const ModelPreview *model)
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    if (!state || !model)
        return {};
    const std::string prefix = record_key(MapAssetKind::Model, "@");
    for (auto it = state->records.lower_bound(prefix); it != state->records.end() && it->first.starts_with(prefix);
         ++it)
        if (it->second.model.get() == model)
            return it->second.source;
    return {};
}
bool map_assets_request_material_guid(std::uint64_t guid)
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    return guid && service().request({}, MapAssetKind::Material, guid);
}
bool map_assets_request_sky_model(std::string_view name)
{
    std::lock_guard lock(map_assets_mutex());
    return service().request(name, MapAssetKind::Model, 0, true);
}
bool map_assets_request_model(std::string_view name)
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    return service().request(name, MapAssetKind::Model);
}
bool map_assets_request_model_visible(std::string_view name)
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    return service().request(name, MapAssetKind::Model, 0, false, true);
}
bool map_assets_request_particle(std::string_view name)
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    return service().request(name, MapAssetKind::Particle);
}
std::shared_ptr<const MapParticlePreview> map_assets_get_particle(std::string_view name)
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    if (!state)
        return {};
    auto *value = state->get(name, MapAssetKind::Particle);
    return value ? value->particle : nullptr;
}
const ModelMaterialBinding *map_assets_get_material(std::string_view name)
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    if (!state)
        return nullptr;
    auto *value = state->get(name, MapAssetKind::Material);
    return value && value->material ? value->material.get() : nullptr;
}
const ModelMaterialBinding *map_assets_get_material_guid(std::uint64_t guid)
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    if (!state || !guid)
        return nullptr;
    auto *value = state->get({}, MapAssetKind::Material, guid);
    return value && value->material ? value->material.get() : nullptr;
}
std::shared_ptr<const ModelPreview> map_assets_get_model(std::string_view name)
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    if (!state)
        return {};
    auto *value = state->get(name, MapAssetKind::Model);
    return value ? value->model : nullptr;
}
std::vector<std::string> map_assets_missing_models()
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    std::vector<std::string> out;
    if (state && !state->indexing)
        for (const auto &[identity, why] : state->missing_requests)
            if (identity.starts_with("R:") && !identity.starts_with("R:GUID "))
                out.push_back(identity.substr(2));
    return out;
}
std::vector<std::string> map_assets_missing_particles()
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    std::vector<std::string> out;
    if (!state || state->indexing)
        return out;
    const auto prefix = record_key(MapAssetKind::Particle, {});
    for (const auto &[identity, why] : state->missing_requests)
        if (identity.starts_with(prefix) && !identity.starts_with(prefix + "GUID "))
            out.push_back(identity.substr(prefix.size()));
    for (auto it = state->records.lower_bound(prefix); it != state->records.end() && it->first.starts_with(prefix); ++it)
        if (!it->second.pending && !it->second.blocker.empty())
            out.push_back(it->first.substr(prefix.size()));
    return out;
}
std::string map_assets_particle_package(std::string_view name)
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    const auto row = state ? state->locate(name, MapAssetKind::Particle).first : SIZE_MAX;
    return row == SIZE_MAX ? std::string{} : state->catalog->entries[row].package;
}
MapAssetStatus map_assets_status(std::string_view name, MapAssetKind kind)
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    if (!state)
        return {false, "No package catalog is loaded"};
    if (state->editor_only(name, kind, 0))
        return {false, {}};
    auto [row, why] = state->locate(name, kind);
    if (row == SIZE_MAX)
        return {state->indexing, std::move(why)};
    auto *record = state->get(name, kind);
    if (!record)
        return {false, kind != MapAssetKind::Model && !state->device ? "Preview awaits an active D3D11 device"
                                                                     : "Preview not requested"};
    return {record->pending, record->blocker, true};
}
Package open_package_file(const fs::path &path)
{
    const auto size = fs::file_size(path);
    const auto head = read_range(path, 0, std::min<std::uint64_t>(4, size));
    View v{head};
    if (v.size() < 4)
        throw Error("Truncated input");
    if (v.u32(0) == 0x6b615052)
        return open_rpak_mapped(path);
    if (v.u32(0) == 0x55aa1234)
        return open_vpk(path);
    return open_audio_package(path);
}
std::shared_ptr<const Package> open_package_shared(const fs::path &path)
{
    return level_deps::open_cached(path, false);
}
std::shared_ptr<const std::vector<Package>> load_map_asset_provider_packages(std::span<const fs::path> paths)
{
    if (paths.empty())
        throw Error("Map asset providers require explicitly selected packages");
    // No size or count budget: providers are memory-mapped/decoded exactly as the GUI package load opens them.
    std::set<fs::path> unique;
    // RPAK and VPK providers come from the process package cache: a package another open map (or its dependency resolution)
    // already holds is reused, not reread, and is released with its last user. `keep` holds those references.
    struct Bundle
    {
        std::vector<Package> packages;
        std::vector<std::shared_ptr<const Package>> keep;
    };
    auto bundle = std::make_shared<Bundle>();
    std::vector<fs::path> wanted;
    wanted.reserve(paths.size());
    for (const auto &selected : paths)
    {
        auto path = fs::canonical(selected);
        // A picked X.rpak (or older X(NN).rpak) loads the newest X(NN).rpak patch beside it, the same rule as
        // dependency packs.
        if (lower(path_text(path.extension())) == ".rpak")
        {
            unsigned patch = 0;
            const auto family = level_deps::family_of(path, &patch);
            std::error_code ec;
            const auto picked = path;
            for (const auto &entry : fs::directory_iterator(path.parent_path(), ec))
            {
                unsigned n = 0;
                if (entry.is_regular_file(ec) && lower(path_text(entry.path().extension())) == ".rpak" &&
                    level_deps::family_of(entry.path(), &n) == family && n > patch && game_opens(entry.path()))
                {
                    patch = n;
                    path = fs::canonical(entry.path());
                }
            }
            if (path != picked)
                rsr::load_trace("assets: provider " + path_text(picked.filename()) + " upgraded to patch " +
                                path_text(path.filename()));
        }
        if (!fs::is_regular_file(path))
            throw Error("Map asset provider must be a regular file: " + path_text(path));
        if (!unique.insert(path).second)
            continue;
        wanted.push_back(std::move(path));
    }
    // Providers are independent: open them concurrently, keep the selection order, and report the first failure in
    // that order.
    bundle->keep.resize(wanted.size());
    std::vector<std::exception_ptr> failures(wanted.size());
    map_parallel_for(wanted.size(), {}, [&](std::size_t i) {
        try
        {
            bundle->keep[i] = level_deps::open_cached(wanted[i]);
        }
        catch (...)
        {
            failures[i] = std::current_exception();
        }
    });
    for (const auto &failure : failures)
        if (failure)
            std::rethrow_exception(failure);
    bundle->packages.reserve(wanted.size());
    for (const auto &package : bundle->keep)
        bundle->packages.push_back(*package);
    return std::shared_ptr<const std::vector<Package>>(bundle, &bundle->packages);
}
std::string map_material_source_report(std::shared_ptr<const std::vector<Package>> packages, ID3D11Device *device,
                                       std::span<const std::string> names)
{
    if (!packages || names.empty() || names.size() > 2048)
        throw Error("Material source report requires loaded packages and 1..2048 source names");
    if (device && (device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED))
        throw Error("Material source report requires a thread-safe D3D11 device");
    std::atomic_uint64_t generation{1};
    auto catalog = make_catalog(packages, generation, 1);
    std::unique_ptr<ModelMaterialLibrary> library;
    if (device)
        library = std::make_unique<ModelMaterialLibrary>(*packages, device);
    std::ostringstream out;
    std::size_t located = 0, ready = 0;
    bool comma = false;
    out << "{\"schema\":\"resource-map-material-source-report-v1\",\"native_shader_executed\":false,"
           "\"target_engine_ready\":false,\"preview_semantics\":\"Original source textures and reflected roles "
           "rendered by the local editor shader; native lighting, blend layers and full source shader parity are not "
           "claimed.\",\"materials\":[";
    for (const auto &name : names)
    {
        if (comma)
            out << ',';
        comma = true;
        out << "{\"source_name\":" << json_string(name);
        auto [index, why] = locate_catalog(catalog, name, MapAssetKind::Material);
        if (index == SIZE_MAX)
        {
            out << ",\"provider_exact\":false,\"preview_binding_ready\":false,\"target_convertible\":false,\"blocker\":"
                << json_string(why) << '}';
            continue;
        }
        ++located;
        const auto &entry = catalog->entries[index];
        auto ref = catalog->refs[index];
        const auto &package = (*packages)[ref.package];
        const auto &asset = package.assets[ref.asset];
        const bool legacy = asset.type == "matl" && asset.version == 12;
        out << ",\"provider_exact\":true,\"provider_name\":" << json_string(asset.name)
            << ",\"provider_package\":" << json_string(path_text(package.path))
            << ",\"package_version\":" << package.version << ",\"asset_version\":" << asset.version
            << ",\"guid\":" << (entry.guid ? json_string("0x" + hex64(entry.guid)) : "null")
            << ",\"direct_dependencies\":" << entry.dependency_count
            << ",\"missing_direct_dependencies\":" << entry.missing_dependencies
            << ",\"ambiguous_direct_dependencies\":" << entry.ambiguous_dependencies;
        out << ",\"requires_target_conversion\":" << (legacy || is_vpk_package(package) ? "true" : "false")
            << ",\"target_convertible\":false,\"target_isolation_verified\":false,\"target_conversion_status\":"
            << json_string(
                   legacy
                       ? "TF|2 MATL12 requires an independently validated S3 material/shader/vertex-input adapter; "
                         "package isolation cannot copy this layout"
                   : is_vpk_package(package)
                       ? "Legacy VMT/VTF requires an explicit target material shader contract"
                       : "S3 layout alone does not establish a validated dependency closure or runtime shader "
                         "compatibility");
        std::string metadata_error;
        if (asset.type == "matl")
            try
            {
                auto info = material_preview_info(*packages, package, asset);
                out << ",\"shader_family\":" << json_string(info.shader_family)
                    << ",\"shader_set\":" << json_string("0x" + hex64(info.shader_set))
                    << ",\"uber_bytes\":" << info.uber.size() << ",\"glue_flags\":" << info.glue_flags
                    << ",\"glue_flags2\":" << info.glue_flags2 << ",\"samplers\":" << info.samplers
                    << ",\"texture_slots\":" << info.textures.size() << ",\"source_texture_guids\":[";
                bool c = false;
                for (auto id : info.textures)
                {
                    if (c)
                        out << ',';
                    c = true;
                    out << json_string("0x" + hex64(id));
                }
                out << ']';
            }
            catch (const std::exception &e)
            {
                metadata_error = e.what();
            }
        ModelMaterialBinding binding;
        if (library)
            binding =
                is_vpk_package(package) ? library->resolve_vpk(asset.name, {}, false) : library->resolve(asset.guid);
        else
            binding.blocker = "GPU preview not requested; metadata and provider identity only";
        if (binding)
            ++ready;
        out << ",\"preview_binding_ready\":" << (binding ? "true" : "false")
            << ",\"preview_albedo\":" << (binding.textured ? "true" : "false")
            << ",\"preview_normal\":" << (binding.normal_mapped ? "true" : "false")
            << ",\"preview_emissive\":" << (binding.emissive ? "true" : "false")
            << ",\"preview_transparent\":" << (binding.transparent ? "true" : "false")
            << ",\"resolved_texture_guids\":[";
        for (unsigned i = 0; i < 4; ++i)
        {
            if (i)
                out << ',';
            out << json_string("0x" + hex64(binding.texture_guids[i]));
        }
        out << "],\"warnings\":[";
        bool c = false;
        for (const auto &warning : binding.warnings)
        {
            if (c)
                out << ',';
            c = true;
            out << json_string(warning);
        }
        out << "],\"metadata_blocker\":" << json_string(metadata_error)
            << ",\"blocker\":" << json_string(binding.blocker) << '}';
    }
    out << "],\"source_names\":" << names.size() << ",\"located_materials\":" << located
        << ",\"preview_ready_materials\":" << ready << "}\n";
    return out.str();
}
MapMaterialSet resolve_map_materials(std::shared_ptr<const std::vector<Package>> packages, ID3D11Device *device,
                                     std::span<const std::string> names,
                                     const std::map<std::string, std::string> &aliases)
{
    MapMaterialSet out;
    out.bindings.resize(names.size());
    if (!packages || packages->empty())
    {
        for (std::size_t i = 0; i < names.size(); ++i)
        {
            out.bindings[i].name = names[i];
            out.bindings[i].blocker = "No game files are loaded to find this surface";
        }
        return out;
    }
    if (!device)
        throw Error("Map surfaces require an active D3D11 device");
    if (device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)
        throw Error("Map surfaces load in the background and require a thread-safe D3D11 device");
    std::atomic_uint64_t generation{1};
    out.packages = level_deps::with_dependencies(std::move(packages), generation, 1);
    auto catalog = make_catalog(out.packages, generation, 1);
    out.library = std::make_shared<ModelMaterialLibrary>(*out.packages, device);
    for (std::size_t i = 0; i < names.size(); ++i)
    {
        auto &binding = out.bindings[i];
        const auto &name = names[i];
        try
        {
            std::pair<std::size_t, std::string> found{SIZE_MAX, "Surface has no material name"};
            if (!name.empty())
            {
                auto normalized = key(name);
                while (MapMaterialNames::strip_front(normalized, map::map_material_names().source_prefixes))
                {
                }
                auto alias = aliases.find(record_key(MapAssetKind::Material, normalized));
                found = locate_catalog(catalog, alias != aliases.end() ? std::string_view(alias->second)
                                                                        : std::string_view(name),
                                       MapAssetKind::Material);
            }
            if (found.first == SIZE_MAX)
            {
                binding.name = name;
                binding.blocker = found.second;
                continue;
            }
            const auto ref = catalog->refs[found.first];
            const auto &package = (*out.packages)[ref.package];
            const auto &asset = package.assets[ref.asset];
            binding = is_vpk_package(package) ? out.library->resolve_vpk(asset.name, {}, false)
                                              : out.library->resolve(catalog->entries[found.first].guid);
        }
        catch (const std::exception &e)
        {
            binding = {};
            binding.name = name;
            binding.blocker = e.what();
        }
    }
    return out;
}
void test_map_asset_catalog()
{
    auto need = [](bool value, const char *why) {
        if (!value)
            throw Error(why);
    };
    auto input = std::make_shared<std::vector<Package>>(2);
    for (std::size_t p = 0; p < 2; ++p)
    {
        auto &package = (*input)[p];
        package.format = "rpak";
        package.path = p ? "catalog/provider-b.rpak" : "catalog/provider-a.rpak";
        package.storage = make_storage({});
    }
    auto add = [&](std::size_t p, std::uint64_t guid, std::string name, std::string type,
                   std::vector<std::uint64_t> deps = {}) {
        Asset asset;
        asset.guid = guid;
        asset.name = std::move(name);
        asset.type = std::move(type);
        asset.dependencies = std::move(deps);
        (*input)[p].assets.push_back(std::move(asset));
    };
    add(0, 101, "mdl/catalog-test.rmdl", "mdl_", {11, 11, 101, 0});
    add(0, 102, "material/catalog-test_wldc.rpak", "matl", {12, 13});
    add(0, 103, "particles/catalog-test", "efct", {11});
    add(0, 11, "texture/present", "txtr");
    add(0, 13, "texture/duplicate-a", "txtr");
    add(1, 13, "texture/duplicate-b", "txtr");
    std::atomic_uint64_t generation{7};
    auto catalog = make_catalog(input, generation, 7);
    need(catalog && catalog->entries.size() == 3, "Unified catalog omitted a loaded material/model/particle");
    auto find = [&](const auto &indexed, MapAssetKind kind) -> const MapAssetEntry & {
        auto row = std::find_if(indexed.entries.begin(), indexed.entries.end(),
                                [&](const auto &entry) { return entry.kind == kind; });
        need(row != indexed.entries.end(), "Catalog kind missing");
        return *row;
    };
    const auto &model = find(*catalog, MapAssetKind::Model);
    need(model.dependency_count == 1 && model.resolved_dependencies == 1 && !model.missing_dependencies &&
             !model.ambiguous_dependencies,
         "Direct dependency deduplication/self-reference handling failed");
    const auto &material = find(*catalog, MapAssetKind::Material);
    // GUID 13 is in both packages: one asset resolved to its canonical copy, never ambiguous.
    need(material.dependency_count == 2 && material.missing_dependencies == 1 && !material.ambiguous_dependencies &&
             material.resolved_dependencies == 1 && material.missing_dependency_guids == std::vector<std::uint64_t>{12},
         "Missing/duplicate dependency identity not retained");
    const auto &particle = find(*catalog, MapAssetKind::Particle);
    need(particle.guid == 103 && particle.package == "catalog/provider-a.rpak" && particle.resolved_dependencies == 1 &&
             catalog->names.contains("P:particles/catalog-test"),
         "Particle owner/GUID or separate catalog namespace lost");
    // Independent path identities must remain usable without being collapsed under GUID zero.
    auto legacy = std::make_shared<std::vector<Package>>(1);
    (*legacy)[0].format = "Respawn VPK";
    (*legacy)[0].path = "catalog/source_dir.vpk";
    for (auto name : {"materials/world/source_a.vmt", "materials/world/source_b.vmt"})
    {
        Asset a;
        a.name = name;
        a.type = "vmt";
        (*legacy)[0].assets.push_back(std::move(a));
    }
    auto vpk = make_catalog(legacy, generation, 7);
    need(vpk && vpk->entries.size() == 2 && vpk->materials.empty() && vpk->identities.empty(),
         "VPK materials acquired invented GUID identities");
    for (const auto &e : vpk->entries)
        need(e.blocker.empty() && !e.guid && e.kind == MapAssetKind::Material,
             "Independent VPK materials were marked ambiguous under GUID zero");
    need(vpk->names.contains("M:world/source_a") &&
             vpk_material_key("Textures/Materials/World/Source_A.VMT") == "world/source_a",
         "VPK world material canonical identity was lost");
    legacy->push_back((*legacy)[0]);
    (*legacy)[1].path = "catalog/conflicting_dir.vpk";
    auto conflict = make_catalog(legacy, generation, 7);
    // Two packages with one exact VPK path: neither asset is blocked, but a lookup by that name stays explicit.
    for (const auto &e : conflict->entries)
        need(e.blocker.empty(), "Duplicate exact VPK paths blocked the assets themselves");
    {
        const auto [index, why] = locate_catalog(conflict, "world/source_a", MapAssetKind::Material);
        need(index == SIZE_MAX && why.find("ambiguous") != std::string::npos,
             "Duplicate exact VPK paths silently selected a provider");
    }
    auto world_source = std::make_shared<std::vector<Package>>(1);
    (*world_source)[0].format = "rpak";
    (*world_source)[0].path = "catalog/source.rpak";
    (*world_source)[0].storage = make_storage({});
    Asset world_asset;
    world_asset.name = "material/world/original_wld.rpak";
    world_asset.type = "matl";
    world_asset.guid = 991;
    world_asset.version = 12;
    (*world_source)[0].assets.push_back(world_asset);
    auto source_world = make_catalog(world_source, generation, 7);
    need(source_world->source_world_materials.at("world/original").size() == 1 &&
             source_world->entries.front().guid == 991,
         "TF|2 v12 source-world alias changed exact identity");
    need(locate_catalog(source_world, "world/original", MapAssetKind::Material).first == 0,
         "TF|2 source-world name failed exact loaded-provider resolution");
    Asset target = world_asset;
    target.guid = 992;
    target.version = 15;
    target.name = "material/world/original_wldc.rpak";
    (*world_source)[0].assets.push_back(target);
    auto mixed = make_catalog(world_source, generation, 7);
    need(locate_catalog(mixed, "world/original", MapAssetKind::Material).first == SIZE_MAX,
         "Mixed source/target world providers silently substituted one another");
    (*world_source)[0].assets.pop_back();
    (*world_source)[0].assets[0].version = 15;
    need(make_catalog(world_source, generation, 7)->source_world_materials.empty(),
         "Source-world alias leaked into an unverified material version");
    need(!make_catalog(input, generation, 6), "Cancelled snapshot catalog was published");
    add(1, 101, "mdl/catalog-alias.rmdl", "mdl_");
    auto duplicate = make_catalog(input, generation, 7);
    // One GUID in two loaded packages (under two labels) is one asset: never blocked, both labels resolve to it.
    for (const auto &entry : duplicate->entries)
        need(entry.guid != 101 || entry.blocker.empty(), "Shared exact GUID copies were blocked as a conflict");
    for (auto label : {"mdl/catalog-test.rmdl", "mdl/catalog-alias.rmdl"})
    {
        const auto found = locate_catalog(duplicate, label, MapAssetKind::Model).first;
        need(found != SIZE_MAX && duplicate->entries[found].guid == 101,
             "Shared exact GUID copy did not resolve to its canonical asset");
    }
    (*input)[0].assets[0].dependencies.assign(65537, 11);
    auto bounded = make_catalog(input, generation, 7);
    auto oversized = std::find_if(bounded->entries.begin(), bounded->entries.end(), [](const auto &entry) {
        return entry.guid == 101 && entry.name == "mdl/catalog-test.rmdl" && entry.package == "catalog/provider-a.rpak";
    });
    need(oversized != bounded->entries.end() && oversized->dependency_blocker.empty(),
         "A large direct dependency list was not resolved");
}
void shutdown_map_assets()
{
    std::lock_guard map_assets_lock(map_assets_mutex());
    clear_map_particle_preview();
    clear_map_model_thumbnails();
    service_shut_down = true;
    state.reset();
}
}
