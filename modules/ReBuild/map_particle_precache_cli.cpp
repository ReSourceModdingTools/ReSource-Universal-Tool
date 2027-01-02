#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "formats/package_parts.hpp"
#include "foundation/publish_rename.hpp"
#include "formats/map_particle_precache.hpp"
#include "formats/map_project_io.hpp"
#include "formats/map_bsp_job.hpp"
#include "foundation/map_parallel.hpp"
#include <atomic>
#include <optional>
#include <chrono>
#include <fstream>
#include <iostream>
#include <set>
#include <mutex>
#include <deque>
#include <map>
#include <algorithm>
#include <unordered_map>
#include <unordered_set>
#include "formats/asset_locator.hpp"
#include "formats/map_asset_isolation_pipeline.hpp"
#include "foundation/map_pak_lists.hpp"
#include "foundation/map_vpk_source.hpp"
#include "foundation/game_session.hpp"
namespace rsr::map
{
namespace
{
std::string provider_key(const fs::path &path)
{
    std::error_code ec;
    auto full = fs::weakly_canonical(path, ec);
    return lower(path_text((ec ? fs::absolute(path) : full).lexically_normal()));
}
// What one completion asks the file system about its packages. Resolving a path asks about each of its parts, and a
// completion names the same few hundred packages many thousand times: each path is resolved and measured once.
struct ProviderFiles
{
    std::mutex mutex; // the packages are opened by several workers at once
    std::unordered_map<std::wstring, std::string> keys;
    std::unordered_map<std::wstring, std::uintmax_t> sizes;
    std::string key(const fs::path &path) // provider_key(path)
    {
        std::lock_guard lock(mutex);
        const auto [known, fresh] = keys.try_emplace(path.native());
        if (fresh)
            known->second = provider_key(path);
        return known->second;
    }
    std::uintmax_t bytes(const fs::path &path) // UINTMAX_MAX: the size cannot be read
    {
        std::lock_guard lock(mutex);
        const auto [known, fresh] = sizes.try_emplace(path.native(), UINTMAX_MAX);
        if (fresh)
        {
            std::error_code ec;
            if (const auto size = fs::file_size(path, ec); !ec)
                known->second = size;
        }
        return known->second;
    }
};
// The latest completed provider set: found again while a user of it is alive, kept open only while a job holds it.
struct ProvidersMemo
{
    std::mutex mutex; // one completion at a time
    std::weak_ptr<const std::vector<Package>> base, result;
    MapDocumentAssetRoots roots;
    std::mutex hold_mutex; // short: a hold never waits for a completion
    std::size_t holds{};
    std::shared_ptr<const std::vector<Package>> held;
    std::string notice; // for the next caller that shows it (guarded by mutex)
};
ProvidersMemo &providers_memo()
{
    static ProvidersMemo memo;
    return memo;
}
}
DocumentProvidersHold::DocumentProvidersHold()
{
    auto &memo = providers_memo();
    std::lock_guard lock(memo.hold_mutex);
    ++memo.holds;
}
DocumentProvidersHold::~DocumentProvidersHold()
{
    std::shared_ptr<const std::vector<Package>> released; // closed outside the lock
    auto &memo = providers_memo();
    std::lock_guard lock(memo.hold_mutex);
    if (!--memo.holds)
        released.swap(memo.held);
}
namespace
{
// open_now: packages somebody holds open; those among the providers are not opened again.
std::shared_ptr<const std::vector<Package>> complete_asset_roots(
    const MapDocumentAssetRoots &roots, std::shared_ptr<const std::vector<Package>> packages,
    const std::shared_ptr<const std::vector<Package>> &open_now)
{
    std::deque<Package> added; // stable addresses: the index below points into these packages
    std::set<std::string> loaded, failed;
    ProviderFiles files;
    for (const auto &p : *packages)
        loaded.insert(files.key(p.path));
    const auto game = environment_game_folder();
    std::error_code ec;
    const auto client = game.empty() ? fs::path{} : game / "paks" / "Win64";
    const auto client_key = client.empty() || !fs::is_directory(client, ec) ? std::string{} : files.key(client);
    std::shared_ptr<const AssetLocator> locator;
    // Present assets: given packages, then each added package as it is opened.
    std::unordered_map<std::uint64_t, const Package *> owners;
    std::unordered_map<std::uint64_t, const Asset *> guids;
    std::unordered_map<std::string, const Asset *> names; // lower case, forward slashes
    std::unordered_map<std::string, const Asset *> effects; // exact EFCT names (the planner's rule)
    auto present = [&](const Package &p) {
        const auto divided = divided_assets(p);
        for (const auto &a : p.assets)
        {
            if (a.guid && guids.try_emplace(a.guid, &a).second)
                owners.emplace(a.guid, &p);
            auto key = lower(a.name);
            std::replace(key.begin(), key.end(), '\\', '/');
            names.try_emplace(std::move(key), &a);
            if (a.type == "efct" && (a.part || !divided.contains(a.index)))
                effects.try_emplace(a.name, &a);
        }
    };
    for (const auto &p : *packages)
        present(p);
    for (;;)
    {
        // A missing item is a GUID or a set of acceptable native names of one type.
        struct Missing
        {
            std::uint64_t guid{};
            std::vector<std::string> names;
            std::string type;
            bool exact{};
        };
        std::vector<Missing> missing;
        std::vector<std::uint64_t> queue = roots.guids;
        std::unordered_set<std::uint64_t> visited;
        std::set<std::string> asked;
        auto by_name = [&](std::vector<std::string> alternatives, std::string type) {
            for (const auto &n : alternatives)
                if (auto found = names.find(n); found != names.end() && found->second->type == type)
                {
                    queue.push_back(found->second->guid);
                    return;
                }
            if (asked.insert(type + '|' + alternatives.front()).second)
                missing.push_back({0, std::move(alternatives), std::move(type), false});
        };
        for (const auto &alternatives : roots.surface_types)
            by_name(alternatives, "matl");
        for (const auto &e : roots.effects)
            if (auto found = effects.find(e); found != effects.end())
                queue.push_back(found->second->guid);
            else
                missing.push_back({0, {e}, "efct", true});
        while (!queue.empty())
        {
            auto guid = queue.back();
            queue.pop_back();
            if (!guid || !visited.insert(guid).second)
                continue;
            auto found = guids.find(guid);
            if (found == guids.end())
            {
                missing.push_back({guid});
                continue;
            }
            const auto &asset = *found->second;
            for (auto dependency : asset.dependencies)
                queue.push_back(dependency);
            if (asset.type == "efct")
            {
                // EFCT materials and render models are bound by name, not by GUID dependency.
                EfctProviderReferences references;
                try
                {
                    references = efct_provider_references(*owners.at(guid), asset);
                }
                catch (const std::exception &)
                {
                    continue; // the planner reports the undecodable effect
                }
                for (auto &alternatives : references.materials)
                    by_name(std::move(alternatives), "matl");
                for (const auto &model : references.models)
                    by_name({model}, "mdl_");
            }
        }
        if (missing.empty())
            break;
        if (!locator)
        {
            std::string why;
            locator = wait_installed_asset_index(&why);
            if (!locator)
                throw Error(why);
        }
        // Candidate providers per missing item; the game's own client package folder is preferred, and a dedicated
        // server's packages, which leave out what only a client draws, come last.
        auto lookup = [&](std::vector<std::vector<fs::path>> &items) {
            items.clear();
            std::size_t unresolved = 0;
            std::vector<std::uint64_t> ids;
            for (const auto &m : missing)
                if (m.guid)
                    ids.push_back(m.guid);
            auto found_ids = locator->find_guids(ids);
            std::size_t next_id = 0;
            for (const auto &m : missing)
            {
                std::vector<LocatedAsset> candidates;
                if (m.guid)
                    candidates = std::move(found_ids[next_id++].candidates);
                else
                    for (const auto &n : m.names) // in preference order; the first indexed name is the one bound
                    {
                        for (auto &c : locator->find_name(n).candidates)
                            if (c.type == m.type && (!m.exact || c.name == n))
                                candidates.push_back(std::move(c));
                        if (!candidates.empty())
                            break;
                    }
                std::vector<fs::path> all, drawable, client_only;
                for (const auto &c : candidates)
                {
                    if (c.source.format != "rpak")
                        continue;
                    auto key = files.key(c.source.package);
                    if (loaded.contains(key) || failed.contains(key))
                        continue;
                    all.push_back(c.source.package);
                    if (!dedicated_server_package(c.source.package))
                        drawable.push_back(c.source.package);
                    if (!client_key.empty() && files.key(c.source.package.parent_path()) == client_key)
                        client_only.push_back(c.source.package);
                }
                if (all.empty())
                    ++unresolved;
                items.push_back(!client_only.empty() ? std::move(client_only)
                                : !drawable.empty()  ? std::move(drawable)
                                                     : std::move(all));
            }
            return unresolved;
        };
        std::vector<std::vector<fs::path>> items;
        lookup(items);
        // Fewest packages covering every missing item: most items first, then the smaller file.
        std::vector<fs::path> chosen;
        std::vector<bool> covered(items.size());
        for (;;)
        {
            std::map<std::string, std::pair<std::size_t, fs::path>> counts;
            for (std::size_t i = 0; i < items.size(); ++i)
                if (!covered[i])
                    for (const auto &path : items[i])
                    {
                        auto &entry = counts[files.key(path)];
                        ++entry.first;
                        entry.second = path;
                    }
            if (counts.empty())
                break;
            const std::pair<std::size_t, fs::path> *best = nullptr;
            std::uintmax_t best_size = 0;
            for (const auto &[key, entry] : counts)
            {
                const auto size = files.bytes(entry.second);
                if (!best || entry.first > best->first || (entry.first == best->first && size < best_size))
                {
                    best = &entry;
                    best_size = size;
                }
            }
            const auto best_key = files.key(best->second);
            for (std::size_t i = 0; i < items.size(); ++i)
                if (!covered[i])
                    for (const auto &path : items[i])
                        if (files.key(path) == best_key)
                        {
                            covered[i] = true;
                            break;
                        }
            chosen.push_back(best->second);
        }
        if (chosen.empty())
            break; // the rest is not in the installed game; the compile stages report it
        std::vector<std::optional<Package>> opened(chosen.size());
        // Packages that are still open, with the same contents.
        std::unordered_map<std::string, const Package *> open;
        if (open_now)
            for (const auto &p : *open_now)
                open.emplace(files.key(p.path), &p);
        map_parallel_for(chosen.size(), {}, [&](std::size_t i) {
            try
            {
                if (const auto known = open.find(files.key(chosen[i])); known != open.end())
                {
                    opened[i] = *known->second;
                    return;
                }
                opened[i] = open_rpak_mapped(chosen[i]);
            }
            catch (const std::exception &)
            {
                // Reported below as a failed provider.
            }
        });
        for (std::size_t i = 0; i < chosen.size(); ++i)
        {
            auto key = files.key(chosen[i]);
            if (!opened[i])
            {
                failed.insert(key);
                continue;
            }
            added.push_back(std::move(*opened[i]));
            present(added.back());
            loaded.insert(key);
        }
    }
    std::shared_ptr<const std::vector<Package>> result = packages;
    if (!added.empty())
    {
        auto combined = std::make_shared<std::vector<Package>>(*packages);
        for (auto &p : added)
            combined->push_back(std::move(p));
        result = std::move(combined);
    }
    return result;
}
}
std::shared_ptr<const std::vector<Package>> without_own_build(std::shared_ptr<const std::vector<Package>> packages,
                                                              std::string_view map_name)
{
    if (!packages)
        return packages;
    const auto own_mod = bsp::default_map_mod_id(map_name);
    std::map<fs::path, bool> folders; // the mod folders asked before
    const auto own = [&](const Package &p) {
        const auto mod = p.path.parent_path().parent_path().parent_path(); // <mod>/paks/Win64/<file>
        if (mod.empty())
            return false;
        const auto [at, fresh] = folders.try_emplace(mod, false);
        if (fresh)
            at->second = rsr::game::vdf_value(mod / "mod.vdf", "id") == own_mod;
        return at->second;
    };
    if (std::none_of(packages->begin(), packages->end(), own))
        return packages;
    // The stages of 1 compile ask in turn and share the result, and with it the index of its GUIDs.
    static std::mutex mutex;
    static std::weak_ptr<const std::vector<Package>> base, kept;
    static std::string kept_mod;
    std::lock_guard lock(mutex);
    if (base.lock() == packages && kept_mod == own_mod)
        if (auto known = kept.lock())
            return known;
    auto others = std::make_shared<std::vector<Package>>();
    others->reserve(packages->size());
    std::remove_copy_if(packages->begin(), packages->end(), std::back_inserter(*others), own);
    base = packages;
    kept = others;
    kept_mod = own_mod;
    return others;
}
std::shared_ptr<const std::vector<Package>> complete_effect_providers(
    std::span<const std::string> effects, std::shared_ptr<const std::vector<Package>> packages)
{
    if (!packages)
        packages = std::make_shared<const std::vector<Package>>();
    MapDocumentAssetRoots roots;
    roots.effects.assign(effects.begin(), effects.end());
    return roots.effects.empty() ? packages : complete_asset_roots(roots, packages, {});
}
std::shared_ptr<const std::vector<Package>> complete_document_providers(
    const Document &document, std::shared_ptr<const std::vector<Package>> packages, std::string *notice)
{
    if (notice)
        notice->clear();
    if (!packages)
        packages = std::make_shared<const std::vector<Package>>();
    const auto roots = document_asset_roots(document);
    if (roots.guids.empty() && roots.effects.empty() && roots.surface_types.empty())
        return packages;
    // The precache and isolation stages of one compile share the result.
    auto &memo = providers_memo();
    std::lock_guard memo_lock(memo.mutex);
    struct Deliver // on every way out; destroyed before the lock
    {
        std::string &pending, *to;
        ~Deliver()
        {
            if (to)
                to->swap(pending);
        }
    } deliver{memo.notice, notice};
    if (memo.base.lock() == packages && memo.roots.guids == roots.guids && memo.roots.effects == roots.effects &&
        memo.roots.surface_types == roots.surface_types)
        if (auto known = memo.result.lock())
            return known;
    auto result = complete_asset_roots(roots, packages, memo.result.lock());
    memo.base = packages;
    memo.roots = roots;
    memo.result = result;
    {
        std::shared_ptr<const std::vector<Package>> previous; // closed outside the lock
        std::lock_guard lock(memo.hold_mutex);
        if (memo.holds)
        {
            previous = std::move(memo.held);
            memo.held = result;
        }
    }
    return result;
}
std::vector<Package> load_particle_provider_packages(std::span<const fs::path> paths)
{
    std::set<fs::path> unique;
    std::uint64_t total = 0, assets = 0;
    std::vector<Package> packages;
    for (auto path : paths)
    {
        path = fs::canonical(path);
        if (!unique.insert(path).second)
            throw Error("Duplicate particle provider package path");
        auto size = fs::file_size(path);
        if (size < 128)
            throw Error("Particle provider stored size exceeds bounds");
        auto header = read_range(path, 0, 128);
        View h{header};
        if (h.u32(0) != 0x6b615052 || h.u16(4) != 8)
            throw Error("Particle provider requires native RPAK8");
        auto decoded = h.u64(48);
        auto count = h.u32(88);
        if (decoded < 128 || size > UINT64_MAX - total || decoded > UINT64_MAX - total - size ||
            count > 10000000 - assets)
            throw Error("Particle provider aggregate byte/asset budget exceeded");
        total += size + decoded;
        assets += count;
        packages.push_back(open_rpak_mapped(path));
    }
    return packages;
}
int run_map_particle_precache(const std::vector<std::string> &args)
{
    if (args.size() < 2)
        throw Error(
            "map-particle-precache MAP --map-name MAP_NAME [--mod-id NAME] [--provider FILE.rpak ...] [--out "
            "NEW_DIRECTORY]");
    std::string mapname, modid;
    fs::path output;
    std::vector<fs::path> paths;
    for (std::size_t i = 2; i < args.size(); ++i)
    {
        auto flag = args[i];
        if (++i == args.size())
            throw Error("Missing particle planner option value");
        if (flag == "--map-name")
            mapname = args[i];
        else if (flag == "--mod-id")
            modid = args[i];
        else if (flag == "--provider")
        {
            paths.push_back(path_utf8(args[i]));
        }
        else if (flag == "--out")
            output = path_utf8(args[i]);
        else
            throw Error("Unknown particle planner option " + flag);
    }
    auto input = path_utf8(args[1]);
    auto storage = file_view(input);
    auto raw = storage->span();
    std::string_view text(reinterpret_cast<const char *>(raw.data()), raw.size());
    Document document;
    std::string error;
    bool okay = lower(path_text(input.extension())) == ".rmap" ? parse_project(text, document, error)
                                                               : parse(text, document, error);
    if (!okay)
        throw Error(error);
    std::string notice;
    auto packages = without_own_build(
        complete_document_providers(
            document, std::make_shared<const std::vector<Package>>(load_particle_provider_packages(paths)), &notice),
        mapname);
    if (!notice.empty())
        std::cerr << notice << '\n';
    if (modid.empty())
        modid = bsp::default_map_mod_id(mapname);
    ParticlePrecachePlan plan;
    if (!plan_particle_precache(document, mapname, modid, *packages, plan, error))
        throw Error(error);
    auto manifest = particle_precache_manifest(plan);
    if (!output.empty() && plan.providers_ready)
    {
        output = fs::absolute(output).lexically_normal();
        if (fs::exists(output) || !fs::is_directory(output.parent_path()))
            throw Error("Particle integration output must be a fresh directory beneath an existing parent");
        static std::atomic_uint64_t serial{};
        fs::path staging;
        for (unsigned attempt = 0; attempt < 32; ++attempt)
        {
            staging =
                output.parent_path() / (output.filename().wstring() + L".particle-staging-" +
                                        std::to_wstring(std::chrono::steady_clock::now().time_since_epoch().count()) +
                                        L"-" + std::to_wstring(++serial));
            std::error_code ec;
            if (fs::create_directory(staging, ec))
                break;
            staging.clear();
        }
        if (staging.empty())
            throw Error("Cannot reserve particle integration staging folder");
        auto write = [&](const fs::path &path, std::span<const std::uint8_t> bytes) {
            fs::create_directories(path.parent_path());
            std::ofstream stream(path, std::ios::binary);
            if (!stream ||
                !stream.write(reinterpret_cast<const char *>(bytes.data()),
                              static_cast<std::streamsize>(bytes.size())) ||
                !stream.flush())
                throw Error("Particle integration write failed; retained staging " + path_text(staging));
        };
        for (auto &file : plan.files)
            write(staging / checked_relative(file.path), file.bytes);
        write(staging / "particle-precache.json",
              std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(manifest.data()), manifest.size()));
        if (std::error_code moved; publish_rename(staging, output, moved), moved)
            throw Error("Cannot publish fresh particle integration bundle; staging retained at " + path_text(staging));
    }
    std::cout << manifest << '\n';
    return plan.providers_ready ? 0 : 1;
}
}
