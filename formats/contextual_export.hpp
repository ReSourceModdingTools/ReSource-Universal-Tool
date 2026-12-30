#include "formats/studio_model.hpp"
#pragma once
#include "formats/shader.hpp"
#include "formats/structured.hpp"
#include "formats/parallel_open.hpp"
#include <algorithm>
#include <functional>
#include <map>
#include <unordered_map>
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
    for (auto &package : loaded)
        if (package.format == "rpak")
            for (auto &asset : package.assets)
                if (structured_type(asset.type) && (!asset.native_export || asset.contextual_native_export))
                {
                    try
                    {
                        auto preview = preview_structured(std::span<const Package>(loaded), package, asset);
                        asset.name = preview.name;
                        asset.native_export = true;
                        asset.contextual_native_export = true;
                        asset.blocker.clear();
                    }
                    catch (const std::exception &error)
                    {
                        asset.native_export = false;
                        asset.contextual_native_export = false;
                        asset.blocker = error.what();
                    }
                }
}
// A list prints the asset tables, which are a small part of a package. release_contents() gives the unpacked contents back
// as soon as 1 package is read and keeps only what the check of all packages together asks of it.
struct ReleasedPackage
{
    std::shared_ptr<const ShaderFacts> shaders;
    std::vector<std::pair<std::size_t, std::uint64_t>> layouts; // settings asset, its layout in another package
};
inline ReleasedPackage release_contents(Package &package)
{
    ReleasedPackage result;
    result.shaders = shader_facts(package);
    if (package.format == "rpak")
        for (std::size_t i = 0; i < package.assets.size(); ++i)
        {
            const auto &asset = package.assets[i];
            if (asset.type != "stgs" || asset.native_export || asset.header.size < 8)
                continue;
            const auto layout = package.view().u64(asset.header.offset);
            if (std::none_of(package.assets.begin(), package.assets.end(),
                             [&](const Asset &a) { return a.guid == layout; }))
                result.layouts.push_back({i, layout});
        }
    package.storage = make_storage({});
    return result;
}
// refresh_contextual_eligibility() for released packages. Settings need the bytes of their layout: open() reads those
// packages again, 1 layout package at a time.
inline void refresh_released_eligibility(std::span<Package> loaded, std::span<const ReleasedPackage> released,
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
    for (const auto &[provider, users] : work)
    {
        const auto layouts = reopen(provider);
        const std::vector<std::pair<std::size_t, std::vector<std::size_t>>> list(users.begin(), users.end());
        parallel_for_budgeted(
            list.size(), [&](std::size_t i) { return package_file_cost(loaded[list[i].first].path); },
            parallel_package_budget, [&](std::size_t i) {
                const auto package = reopen(list[i].first);
                for (const auto position : list[i].second)
                {
                    auto &asset = loaded[list[i].first].assets[position];
                    try
                    {
                        asset.name = preview_structured(std::span<const Package>(&layouts, 1), package,
                                                        package.assets[position])
                                         .name;
                        asset.native_export = asset.contextual_native_export = true;
                        asset.blocker.clear();
                    }
                    catch (const std::exception &error)
                    {
                        asset.blocker = error.what();
                    }
                }
            });
    }
}
}
