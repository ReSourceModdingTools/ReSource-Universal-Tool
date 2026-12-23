#include <fstream>
#include "foundation/publish_rename.hpp"
#include "formats/settings.hpp"
#include <optional>
#include "formats/parallel_open.hpp"
#include "foundation/map_parallel.hpp"
#include <cstdlib>
#include <cstdio>
#include <chrono>
#include "formats/game_material_packages.hpp"
#include "formats/asset_locator.hpp"
#include "engine/model_material.hpp"
#include "formats/tf2_model_preview.hpp"
#include <mutex>
#include <thread>
#include <atomic>
#include <unordered_map>
#include <algorithm>
#include <charconv>
#include <map>
#include <set>
namespace rsr
{
namespace
{
struct Family
{
    std::string key;
    unsigned patch = 0;
};
Family family(const fs::path &input)
{
    auto path = fs::absolute(input).lexically_normal();
    auto stem = lower(path_text(path.stem()));
    unsigned patch = 0;
    auto open = stem.rfind('(');
    if (open != std::string::npos && stem.ends_with(')'))
    {
        auto end = stem.data() + stem.size() - 1;
        auto result = std::from_chars(stem.data() + open + 1, end, patch);
        if (result.ec == std::errc{} && result.ptr == end)
            stem.resize(open);
        else
            patch = 0;
    }
    return {lower(path_text(path.parent_path() / path_utf8(stem))), patch};
}
bool managed(const fs::path &path)
{
    auto key = family(path).key;
    auto name = path_text(path_utf8(key).filename());
    return lower(path_text(path.extension())) == ".rpak" &&
           (name == "common" || name == "common_mp" || name == "common_sp");
}
}
std::vector<fs::path> discover_vpk_material_packages(std::span<const fs::path> sources)
{
    std::vector<fs::path> candidates(sources.begin(), sources.end());
    std::set<std::string> inspected;
    for (const auto &input : sources)
    {
        auto path = fs::absolute(input).lexically_normal();
        if (lower(path_text(path.extension())) != ".vpk" || lower(path_text(path.parent_path().filename())) != "vpk")
            continue;
        auto directory = path.parent_path().parent_path() / "r2/paks/Win64";
        if (!fs::is_directory(directory) || !inspected.insert(lower(path_text(directory))).second)
            continue;
        auto base = directory / "common.rpak";
        if (!fs::is_regular_file(base))
            continue;
        auto header = read_range(base, 0, 8);
        if (header.size() != 8 || View{header}.u32(0) != 0x6b615052 || View{header}.u16(4) != 7)
            continue;
        for (const auto &entry : fs::directory_iterator(directory))
            if (entry.is_regular_file() && managed(entry.path()))
                candidates.push_back(entry.path());
    }
    std::map<std::string, std::pair<unsigned, fs::path>> selected;
    for (const auto &path : candidates)
        if (lower(path_text(path.extension())) == ".rpak")
        {
            auto f = family(path);
            auto found = selected.find(f.key);
            if (found == selected.end() || f.patch > found->second.first)
                selected[f.key] = {f.patch, path};
        }
    std::vector<fs::path> result;
    std::set<std::string> seen;
    for (auto path : candidates)
    {
        if (lower(path_text(path.extension())) == ".rpak")
            path = selected.at(family(path).key).second;
        auto key = lower(path_text(fs::absolute(path).lexically_normal()));
        if (seen.insert(key).second)
            result.push_back(std::move(path));
    }
    return result;
}
void remove_shadowed_material_packages(std::vector<Package> &loaded, std::span<const fs::path> sources)
{
    std::map<std::string, unsigned> replacements;
    for (const auto &path : sources)
        if (lower(path_text(path.extension())) == ".rpak")
        {
            auto f = family(path);
            replacements[f.key] = std::max(replacements[f.key], f.patch);
        }
    std::erase_if(loaded, [&](const Package &p) {
        if (lower(path_text(p.path.extension())) != ".rpak")
            return false;
        auto f = family(p.path);
        auto found = replacements.find(f.key);
        return found != replacements.end() && f.patch < found->second;
    });
}

// Uses the existing bounded, parallel, persistent asset locator. Only matching
// material packages and their actual GUID dependencies are retained in memory.
namespace
{
struct MaterialUse
{
    std::uint64_t guid{};
    std::string name;
    std::vector<std::string> candidates;
};
struct MaterialCacheEntry
{
    std::uint64_t size{};
    std::int64_t modified{};
    std::vector<MaterialUse> uses;
};
std::string material_use_key(const MaterialUse &use)
{
    std::string key = use.name;
    key += '\x1f';
    key += std::to_string(use.guid);
    for (auto &c : use.candidates)
    {
        key += '\x1f';
        key += c;
    }
    return key;
}
std::pair<std::uint64_t, std::int64_t> material_cache_identity(const fs::path &path)
{
    std::error_code e1, e2;
    auto size = fs::file_size(path, e1);
    auto time = fs::last_write_time(path, e2);
    return {e1 ? 0 : size, e2 ? 0 : std::int64_t(time.time_since_epoch().count())};
}
std::vector<std::string> split_fields(std::string_view text, char separator)
{
    std::vector<std::string> out;
    std::size_t at = 0;
    for (;;)
    {
        auto end = text.find(separator, at);
        out.emplace_back(text.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at));
        if (end == std::string_view::npos)
            return out;
        at = end + 1;
    }
}
// Text format: "RSEMMR1" line, then per VPK "P<US>path<US>size<US>modified<US>count" followed by count lines of
// "guid<US>name<US>candidate<RS>candidate...". A damaged or unknown file is ignored and rebuilt.
std::map<std::string, MaterialCacheEntry> load_material_reference_cache(const fs::path &file)
{
    std::map<std::string, MaterialCacheEntry> result;
    if (file.empty())
        return result;
    std::error_code error;
    if (!fs::is_regular_file(file, error))
        return result;
    try
    {
        std::ifstream in(file, std::ios::binary);
        std::string line;
        if (!std::getline(in, line) || line != "RSEMMR1")
            return {};
        while (std::getline(in, line))
        {
            auto head = split_fields(line, '\x1f');
            if (head.size() != 5 || head[0] != "P")
                return {};
            MaterialCacheEntry entry;
            entry.size = std::stoull(head[2]);
            entry.modified = std::stoll(head[3]);
            const auto count = std::stoull(head[4]);
            for (std::uint64_t i = 0; i < count; ++i)
            {
                if (!std::getline(in, line))
                    return {};
                auto f = split_fields(line, '\x1f');
                if (f.size() != 3)
                    return {};
                MaterialUse use;
                use.guid = std::stoull(f[0]);
                use.name = f[1];
                if (!f[2].empty())
                    use.candidates = split_fields(f[2], '\x1e');
                entry.uses.push_back(std::move(use));
            }
            result[head[1]] = std::move(entry);
        }
    }
    catch (...)
    {
        return {};
    }
    return result;
}
void save_material_reference_cache(const fs::path &file, const std::map<std::string, MaterialCacheEntry> &cache)
{
    std::string out = "RSEMMR1\n";
    for (auto &[key, entry] : cache)
    {
        out += "P\x1f" + key + '\x1f' + std::to_string(entry.size) + '\x1f' + std::to_string(entry.modified) + '\x1f' +
               std::to_string(entry.uses.size()) + '\n';
        for (auto &use : entry.uses)
        {
            out += std::to_string(use.guid) + '\x1f' + use.name + '\x1f';
            for (std::size_t i = 0; i < use.candidates.size(); ++i)
            {
                if (i)
                    out += '\x1e';
                out += use.candidates[i];
            }
            out += '\n';
        }
    }
    if (!file.parent_path().empty())
        fs::create_directories(file.parent_path());
    auto temporary = file;
    temporary += L".tmp-" + std::to_wstring(std::hash<std::thread::id>{}(std::this_thread::get_id()));
    {
        std::ofstream o(temporary, std::ios::binary | std::ios::trunc);
        if (!o.write(out.data(), std::streamsize(out.size())) || !o.flush())
            throw Error("Cannot write model material cache");
    }
    std::error_code moved;
    rsr::publish_rename(temporary, file, moved);
    if (moved)
    {
        std::error_code e;
        fs::remove(temporary, e);
        throw Error("Cannot replace model material cache");
    }
}
}
std::string recover_model_material_packages(std::vector<Package> &loaded, AssetLocator &locator,
                                            std::function<void(std::size_t, std::size_t, std::string_view)> progress,
                                            const fs::path &reference_cache, std::stop_token stop)
{
    const auto checkpoint = [&] {
        if (stop.stop_requested())
            throw Error("Material package recovery cancelled");
    };
    const bool profile = rsr::env_setting("RSR_LOAD_PROFILE") != nullptr;
    auto mark = std::chrono::steady_clock::now();
    auto lap = [&](const char *stage) {
        if (!profile)
            return;
        auto now = std::chrono::steady_clock::now();
        std::fprintf(stderr, "  [materials] %s: %.3f s\n", stage, std::chrono::duration<double>(now - mark).count());
        mark = now;
    };
    auto normalized = [](std::string text) {
        std::replace(text.begin(), text.end(), '\\', '/');
        return lower(std::move(text));
    };
    std::set<fs::path> directories;
    for (auto &p : loaded)
        if (is_vpk_package(p) && lower(path_text(p.path.parent_path().filename())) == "vpk")
        {
            auto dir = p.path.parent_path().parent_path() / "r2/paks/Win64";
            if (fs::is_regular_file(dir / "common.rpak"))
            {
                auto header = read_range(dir / "common.rpak", 0, 8);
                if (header.size() == 8 && View{header}.u16(4) == 7)
                    directories.insert(dir);
            }
        }
    if (directories.empty())
        return {};
    struct Ref
    {
        std::size_t package, index;
    };
    std::vector<Ref> models;
    std::set<std::string> names, vmtPaths;
    std::unordered_map<std::uint64_t, Ref> guids;
    std::map<std::string, std::uint64_t> namedIds;
    std::set<std::string> loadedPaths;
    auto indexPackage = [&](std::size_t index) {
        const auto &p = loaded[index];
        loadedPaths.insert(normalized(path_text(fs::absolute(p.path))));
        for (auto &a : p.assets)
        {
            if (a.guid)
                guids.try_emplace(a.guid, Ref{index, a.index});
            if (a.type == "matl")
            {
                auto name = material_asset_key(a.name);
                names.insert(name);
                namedIds[name] = a.guid;
            }
            if (is_vpk_package(p) && a.type == "vmt")
                vmtPaths.insert(normalized(a.name));
        }
    };
    for (std::size_t p = 0; p < loaded.size(); ++p)
    {
        indexPackage(p);
        if (is_vpk_package(loaded[p]))
            for (auto &a : loaded[p].assets)
                if (a.type == "mdl")
                    models.push_back({p, a.index});
    }
    // Material references per VPK, cached by the VPK directory file's size and timestamp. Only VPKs that are new or
    // changed are decoded (in parallel); the "missing" decision is recomputed every load from the current package set.
    std::map<std::size_t, std::vector<MaterialUse>> uses;
    std::map<std::string, MaterialCacheEntry> cache = load_material_reference_cache(reference_cache);
    std::map<std::size_t, MaterialCacheEntry> fresh;
    std::vector<Ref> pendingModels;
    std::size_t reused = 0;
    {
        std::set<std::size_t> vpks;
        for (auto &m : models)
            vpks.insert(m.package);
        for (auto package : vpks)
        {
            auto key = normalized(path_text(fs::absolute(loaded[package].path)));
            auto id = material_cache_identity(loaded[package].path);
            auto found = cache.find(key);
            if (!reference_cache.empty() && found != cache.end() && found->second.size == id.first &&
                found->second.modified == id.second)
            {
                uses[package] = found->second.uses;
                ++reused;
                continue;
            }
            fresh[package] = MaterialCacheEntry{id.first, id.second, {}};
        }
        for (auto &m : models)
            if (fresh.contains(m.package))
                pendingModels.push_back(m);
    }
    {
        // Shared CPU pool (affinity-aware worker count); the per-VPK lists are sorted below,
        // so completion order does not affect the result.
        std::mutex mutex;
        std::map<std::size_t, std::set<std::string>> seen;
        map::map_parallel_for(pendingModels.size(), {}, [&](std::size_t n) {
            if (stop.stop_requested())
                return;
            const auto ref = pendingModels[n];
            try
            {
                auto metadata =
                    tf2_model_material_references(loaded[ref.package], loaded[ref.package].assets[ref.index]);
                for (auto &material : metadata.materials)
                {
                    MaterialUse use{material.guid, material.name,
                                    model_material_candidates(material.name, metadata.material_search_paths)};
                    auto key = material_use_key(use);
                    std::lock_guard lock(mutex);
                    if (seen[ref.package].insert(key).second)
                        fresh[ref.package].uses.push_back(std::move(use));
                }
            }
            catch (const std::exception &)
            { /* Other model profiles keep their existing decoder and diagnostics. */
            }
        });
    }
    checkpoint(); // A cancelled decode leaves partial reference lists; never cache them.
    for (auto &[package, entry] : fresh)
    {
        std::sort(entry.uses.begin(), entry.uses.end(),
                  [](const MaterialUse &x, const MaterialUse &y) { return material_use_key(x) < material_use_key(y); });
        uses[package] = entry.uses;
        cache[normalized(path_text(fs::absolute(loaded[package].path)))] = std::move(entry);
    }
    if (!reference_cache.empty() && !fresh.empty())
    {
        try
        {
            save_material_reference_cache(reference_cache, cache);
        }
        catch (const std::exception &e)
        {
            if (!loaded.empty())
                loaded.front().warnings.push_back(std::string("Model material cache not saved: ") + e.what());
        }
    }
    if (profile)
        std::fprintf(stderr, "  [materials] material reference cache: %zu VPK(s) reused, %zu decoded (%zu models)\n",
                     reused, fresh.size(), pendingModels.size());
    std::map<std::string, std::vector<std::string>> missing;
    for (auto &[package, list] : uses)
        for (auto &use : list)
        {
            bool present = use.guid && guids.contains(use.guid);
            for (auto &candidate : use.candidates)
                present |= names.contains(candidate) || vmtPaths.contains(material_path(candidate, ".vmt"));
            if (!present)
                missing.try_emplace(normalized(use.name), use.candidates);
        }
    lap("decode model material references");
    if (missing.empty())
        return {};
    if (profile)
        std::fprintf(stderr, "  [materials] %zu missing material name(s) from %zu model(s)\n", missing.size(),
                     models.size());
    checkpoint();
    locator.index(loaded);
    std::map<std::string, std::pair<unsigned, fs::path>> families;
    for (auto &directory : directories)
        for (auto &entry : fs::directory_iterator(directory))
            if (entry.is_regular_file() && lower(path_text(entry.path().extension())) == ".rpak")
            {
                auto f = family(entry.path());
                auto found = families.find(f.key);
                if (found == families.end() || f.patch > found->second.first)
                    families[f.key] = {f.patch, entry.path()};
            }
    std::vector<fs::path> roots;
    std::set<std::string> allowed;
    for (auto &[key, item] : families)
    {
        roots.push_back(item.second);
        allowed.insert(normalized(path_text(fs::absolute(item.second))));
    }
    LocatorScanOptions options;
    options.workers = map::map_available_cpus();
    options.recursive = false;
    auto scan = locator.scan(roots, options, stop, [&](const LocatorProgress &p) {
        if (progress)
            progress(p.completed, p.discovered, "Indexing installed material packages");
    });
    lap("scan installed RPAKs");
    checkpoint();
    if (!scan.errors.empty() && !loaded.empty())
        loaded.front().warnings.push_back("Material package index: " + std::to_string(scan.rejected) +
                                          " package(s) unavailable; see dependency locator for details.");
    std::vector<std::uint64_t> pending;
    std::uint64_t resident = 0;
    for (auto &p : loaded)
        if (p.storage)
            resident += p.storage->size();
    auto integrate = [&](const fs::path &path, Package package) {
        auto key = normalized(path_text(fs::absolute(path)));
        if (loadedPaths.contains(key))
            return;
        if (package.storage && package.storage->size() > available_physical_memory())
            throw Error("Discovered material package exceeds the RAM available to retain it");
        auto incoming = family(path);
        for (std::size_t i = 0; i < loaded.size(); ++i)
            if (loaded[i].format == "rpak")
            {
                auto previous = family(loaded[i].path);
                if (previous.key == incoming.key && previous.patch < incoming.patch)
                {
                    if (loaded[i].storage)
                        resident -= loaded[i].storage->size();
                    if (package.storage)
                        resident += package.storage->size();
                    loaded[i] = std::move(package);
                    names.clear();
                    namedIds.clear();
                    guids.clear();
                    loadedPaths.clear();
                    for (std::size_t j = 0; j < loaded.size(); ++j)
                        indexPackage(j);
                    return;
                }
            }
        if (package.storage)
            resident += package.storage->size();
        loaded.push_back(std::move(package));
        indexPackage(loaded.size() - 1);
    };
    auto candidatesFor = [&](LocatorLookup lookup) {
        std::erase_if(lookup.candidates, [&](const LocatedAsset &a) {
            return !allowed.contains(normalized(path_text(fs::absolute(a.source.package))));
        });
        std::sort(lookup.candidates.begin(), lookup.candidates.end(), [&](auto &a, auto &b) {
            return normalized(path_text(a.source.package)) < normalized(path_text(b.source.package));
        });
        return lookup.candidates;
    };
    // Opens a batch of RPAKs in parallel, then integrates them in sorted path order so patch-family resolution and
    // package order stay deterministic. Failures become warnings, as before.
    auto open_batch = [&](std::vector<fs::path> paths) {
        checkpoint();
        std::set<std::string> keys;
        std::vector<fs::path> unique;
        for (auto &path : paths)
        {
            auto key = normalized(path_text(fs::absolute(path)));
            if (loadedPaths.contains(key) || !keys.insert(key).second)
                continue;
            unique.push_back(path);
        }
        std::sort(unique.begin(), unique.end(), [&](const fs::path &x, const fs::path &y) {
            return normalized(path_text(x)) < normalized(path_text(y));
        });
        std::vector<std::optional<Package>> opened(unique.size());
        std::vector<std::string> errors(unique.size());
        parallel_for_budgeted(
            unique.size(), [&](std::size_t i) { return package_file_cost(unique[i]); }, parallel_package_budget,
            [&](std::size_t i) {
                if (stop.stop_requested())
                    return;
                try
                {
                    opened[i] = open_rpak(unique[i]);
                }
                catch (const std::exception &e)
                {
                    errors[i] = e.what();
                }
            });
        checkpoint();
        for (std::size_t i = 0; i < unique.size(); ++i)
        {
            if (!errors[i].empty())
            {
                loaded.front().warnings.push_back(errors[i]);
                continue;
            }
            try
            {
                integrate(unique[i], std::move(*opened[i]));
            }
            catch (const std::exception &e)
            {
                loaded.front().warnings.push_back(e.what());
            }
        }
    };
    // A package already chosen in this batch is preferred, matching the old one-at-a-time order where it would
    // already have been loaded.
    {
        std::vector<fs::path> batch;
        std::vector<std::uint64_t> requested;
        std::set<std::string> chosen;
        for (auto &[name, variants] : missing)
        {
            for (auto &candidate : variants)
            {
                if (auto present = namedIds.find(candidate); present != namedIds.end())
                {
                    pending.push_back(present->second);
                    break;
                }
                auto found = candidatesFor(locator.find_name("material/" + candidate + ".rpak"));
                std::erase_if(found, [](auto &a) { return a.type != "matl"; });
                if (found.empty())
                    continue;
                auto hit = std::find_if(found.begin(), found.end(), [&](auto &a) {
                    return chosen.contains(normalized(path_text(fs::absolute(a.source.package))));
                });
                if (hit == found.end())
                {
                    hit = found.begin();
                    chosen.insert(normalized(path_text(fs::absolute(hit->source.package))));
                    batch.push_back(hit->source.package);
                }
                requested.push_back(hit->guid);
                break;
            }
        }
        open_batch(std::move(batch));
        pending.insert(pending.end(), requested.begin(), requested.end());
    }
    // Dependency closure in rounds: everything already loaded is expanded;
    // every package still needed is opened together.
    std::set<std::uint64_t> visited;
    for (;;)
    {
        checkpoint();
        std::vector<fs::path> batch;
        std::vector<std::uint64_t> deferred;
        std::set<std::string> chosen;
        for (std::size_t i = 0; i < pending.size(); ++i)
        {
            auto id = pending[i];
            if (!id || visited.contains(id))
                continue;
            auto found = guids.find(id);
            if (found == guids.end())
            {
                auto hits = candidatesFor(locator.find_guid(id));
                if (hits.empty())
                {
                    visited.insert(id);
                    continue;
                }
                auto hit = std::find_if(hits.begin(), hits.end(), [&](auto &h) {
                    return chosen.contains(normalized(path_text(fs::absolute(h.source.package))));
                });
                if (hit == hits.end())
                {
                    hit = hits.begin();
                    chosen.insert(normalized(path_text(fs::absolute(hit->source.package))));
                    batch.push_back(hit->source.package);
                }
                deferred.push_back(id);
                continue;
            }
            visited.insert(id);
            auto ref = found->second;
            auto dependencies = loaded[ref.package].assets[ref.index].dependencies;
            pending.insert(pending.end(), dependencies.begin(), dependencies.end());
        }
        if (batch.empty())
            break;
        const auto before = loaded.size();
        open_batch(std::move(batch));
        pending = std::move(deferred);
        if (loaded.size() == before)
        {
            bool progressed = false;
            for (auto id : pending)
                if (guids.contains(id))
                {
                    progressed = true;
                    break;
                }
            if (!progressed)
                break;
        }
    }
    lap("resolve and open material RPAKs");
    locator.index(loaded);
    auto unsaved = locator.persist();
    lap("index and save locator");
    return unsaved;
}
}
