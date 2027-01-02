#include "formats/studio_model.hpp"
#pragma once
#include "formats/shader.hpp"
#include "formats/structured.hpp"
#include "formats/parallel_open.hpp"
#include "formats/rpak_chain.hpp"
#include <algorithm>
#include <atomic>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <unordered_map>
#include <unordered_set>
namespace rsr
{
inline ExportResult export_contextual_rpak(std::span<const Package> loaded, const Package &package, const Asset &asset,
                                           bool raw = false)
{
    if (!raw && asset.type == "mdl_")
        return export_studio_model(loaded, package, asset);
    if (!raw && (asset.type == "shdr" || asset.type == "shds"))
        return export_shader(loaded, package, asset);
    if (!raw && structured_type(asset.type))
        return export_structured(loaded, package, asset);
    return export_rpak(package, asset, raw);
}
inline void refresh_contextual_eligibility(std::span<Package> loaded)
{
    refresh_shader_eligibility(loaded);
    struct Check
    {
        Package *package;
        Asset *asset;
        std::string name, blocker;
        bool native = false;
    };
    std::vector<Check> checks;
    for (auto &package : loaded)
        if (package.format == "rpak")
            for (auto &asset : package.assets)
                if (structured_type(asset.type) && (!asset.native_export || asset.contextual_native_export))
                    checks.push_back({&package, &asset, {}, {}});
    if (checks.empty())
        return;
    // A layout of the package itself comes first, then that of the first package with it.
    const LayoutIndex all(loaded);
    std::map<const Package *, LayoutIndex> own;
    for (const auto &check : checks)
        own.try_emplace(check.package);
    parallel_for_budgeted(own.size(), {}, 0, [&](std::size_t i) {
        auto &[package, index] = *std::next(own.begin(), std::ptrdiff_t(i));
        index = LayoutIndex(std::span<const Package>(package, 1));
    });
    constexpr std::size_t slice = 64;
    parallel_for_budgeted((checks.size() + slice - 1) / slice, {}, 0, [&](std::size_t i) {
        for (auto at = i * slice; at < std::min(checks.size(), (i + 1) * slice); ++at)
        {
            auto &check = checks[at];
            const auto &mine = own.at(check.package);
            const FindLayout find = [&](std::uint64_t guid) {
                const auto found = mine(guid);
                return found.second ? found : all(guid);
            };
            try
            {
                check.name = preview_structured(std::span<const Package>(loaded), *check.package, *check.asset, find).name;
                check.native = true;
            }
            catch (const std::exception &error)
            {
                check.blocker = error.what();
            }
        }
    });
    for (auto &check : checks)
    {
        if (check.native)
            check.asset->name = std::move(check.name);
        check.asset->native_export = check.asset->contextual_native_export = check.native;
        check.asset->blocker = std::move(check.blocker);
    }
}
// A list prints the asset tables, which are a small part of a package. release_contents() gives the unpacked contents back
// as soon as 1 package is read and keeps only what the check of all packages together asks of it.
// Contents that this check reads (settings whose layout is in another package, and layouts) stay while KeptContents has
// room for them, because reading a package again costs as much as the first time.
class KeptContents
{
    std::atomic<std::uint64_t> room_;

  public:
    explicit KeptContents(std::uint64_t room) : room_(room)
    {
    }
    bool take(std::uint64_t bytes)
    {
        for (auto left = room_.load(); left >= bytes;)
            if (room_.compare_exchange_weak(left, left - bytes))
                return true;
        return false;
    }
};
struct ReleasedPackage
{
    std::shared_ptr<const ShaderFacts> shaders;
    std::vector<std::pair<std::size_t, std::uint64_t>> layouts; // settings asset, its layout in another package
    StoragePtr contents;                                        // kept for the check
};
inline ReleasedPackage release_contents(Package &package, KeptContents *keep = nullptr)
{
    ReleasedPackage result;
    result.shaders = shader_facts(package);
    bool layouts = false;
    if (package.format == "rpak")
    {
        std::unordered_set<std::uint64_t> own;
        for (std::size_t i = 0; i < package.assets.size(); ++i)
        {
            const auto &asset = package.assets[i];
            layouts |= asset.type == "stlt";
            if (asset.type != "stgs" || asset.native_export || asset.header.size < 8)
                continue;
            if (own.empty())
                for (const auto &a : package.assets)
                    own.insert(a.guid);
            if (const auto layout = package.view().u64(asset.header.offset); !own.contains(layout))
                result.layouts.push_back({i, layout});
        }
    }
    if (keep && (layouts || !result.layouts.empty()) && keep->take(package.storage->size()))
        result.contents = package.storage;
    package.storage = make_storage({});
    return result;
}
// refresh_contextual_eligibility() for released packages. Settings need the bytes of their layout: open() reads
// the packages again whose contents were not kept, 1 layout package at a time.
inline void refresh_released_eligibility(std::span<Package> loaded, std::span<ReleasedPackage> released,
                                         const std::function<Package(const fs::path &)> &open)
{
    std::vector<std::shared_ptr<const ShaderFacts>> shaders;
    std::unordered_map<std::uint64_t, std::size_t> wanted; // layout, first package that holds it
    for (const auto &package : released)
    {
        shaders.push_back(package.shaders);
        for (const auto &[asset, layout] : package.layouts)
            wanted.try_emplace(layout, loaded.size());
    }
    refresh_shader_eligibility(loaded, shaders);
    if (wanted.empty())
        return;
    for (std::size_t i = loaded.size(); i-- > 0;)
        if (loaded[i].storage_encoding != patch_table_only)
        for (const auto &asset : loaded[i].assets)
            if (const auto it = wanted.find(asset.guid); it != wanted.end())
                it->second = i;
    std::map<std::size_t, std::map<std::size_t, std::vector<std::size_t>>> work; // layout package, package, assets
    for (std::size_t i = 0; i < released.size(); ++i)
        for (const auto &[asset, layout] : released[i].layouts)
            if (const auto provider = wanted.at(layout);
                provider < loaded.size() && loaded[provider].format == "rpak")
                work[provider][i].push_back(asset);
    const auto reopen = [&](std::size_t i) {
        auto package = open(loaded[i].path);
        if (!std::ranges::equal(package.assets, loaded[i].assets, {}, &Asset::guid, &Asset::guid))
            throw Error("Package changed while it was listed: " + path_text(loaded[i].path));
        return package;
    };
    for (std::size_t i = 0; i < released.size(); ++i)
        if (released[i].contents)
            loaded[i].storage = released[i].contents;
    struct Check
    {
        std::size_t provider, user, asset;
        std::string name, blocker;
        bool native = false;
    };
    const auto check = [](Check &one, const Package &package, const Package &layouts, const LayoutIndex &index) {
        try
        {
            one.name = preview_structured(std::span<const Package>(&layouts, 1), package, package.assets[one.asset],
                                          [&](std::uint64_t guid) { return index(guid); })
                           .name;
            one.native = true;
        }
        catch (const std::exception &error)
        {
            one.blocker = error.what();
        }
    };
    std::vector<Check> checks; // those of 1 pair of packages are beside each other
    for (const auto &[provider, users] : work)
        for (const auto &[user, assets] : users)
            for (const auto asset : assets)
                checks.push_back({provider, user, asset, {}, {}});
    std::map<std::size_t, LayoutIndex> indexes;
    std::vector<std::pair<std::size_t, std::size_t>> kept; // checks of packages whose contents were kept
    constexpr std::size_t slice = 64;
    for (std::size_t at = 0; at < checks.size();)
    {
        auto end = at;
        while (end < checks.size() && checks[end].provider == checks[at].provider && checks[end].user == checks[at].user)
            ++end;
        if (released[checks[at].provider].contents && released[checks[at].user].contents)
        {
            auto &index = indexes[checks[at].provider];
            index = LayoutIndex(std::span<const Package>(&loaded[checks[at].provider], 1));
            for (auto from = at; from < end; from += slice)
                kept.push_back({from, std::min(end, from + slice)});
        }
        at = end;
    }
    parallel_for_budgeted(kept.size(), {}, 0, [&](std::size_t i) {
        for (auto at = kept[i].first; at < kept[i].second; ++at)
            check(checks[at], loaded[checks[at].user], loaded[checks[at].provider], indexes.at(checks[at].provider));
    });
    for (const auto &[provider, users] : work)
    {
        std::vector<std::size_t> starts; // the first check of each package that has to be read, or whose layouts have to
        for (std::size_t at = 0; at < checks.size(); ++at)
            if (checks[at].provider == provider && (!at || checks[at - 1].user != checks[at].user || checks[at - 1].provider != provider) &&
                !(released[provider].contents && released[checks[at].user].contents))
                starts.push_back(at);
        if (starts.empty())
            continue;
        std::optional<Package> again;
        if (!released[provider].contents)
            again = reopen(provider);
        const Package &layouts = again ? *again : loaded[provider];
        const LayoutIndex index(std::span<const Package>(&layouts, 1));
        parallel_for_budgeted(
            starts.size(), [&](std::size_t i) { return package_file_cost(loaded[checks[starts[i]].user].path); },
            parallel_package_budget, [&](std::size_t i) {
                const auto user = checks[starts[i]].user;
                std::optional<Package> own;
                if (!released[user].contents)
                    own = reopen(user);
                for (auto at = starts[i]; at < checks.size() && checks[at].provider == provider && checks[at].user == user; ++at)
                    check(checks[at], own ? *own : loaded[user], layouts, index);
            });
    }
    for (auto &one : checks)
    {
        auto &asset = loaded[one.user].assets[one.asset];
        if (one.native)
        {
            asset.name = std::move(one.name);
            asset.native_export = asset.contextual_native_export = true;
        }
        asset.blocker = std::move(one.blocker);
    }
    parallel_for_budgeted(released.size(), {}, 0, [&](std::size_t i) { // large blocks: given back side by side
        if (released[i].contents)
            loaded[i].storage = make_storage({}), released[i].contents.reset();
    });
}
}
