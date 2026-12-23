#pragma once
#include "formats/asset_locator.hpp"
#include <set>

namespace rsr
{
// Built on the package worker. Drawing the panel never needs the index lock.
struct LocatorPanelData
{
    LocatorStats stats;
    std::vector<MissingAssetDependency> missing;
    std::set<fs::path> found;
    std::size_t ambiguous = 0;

    LocatorPanelData(const AssetLocator &locator, std::span<const Package> packages) : stats(locator.stats())
    {
        if (packages.empty())
            return;
        missing = locator.missing_dependencies(packages);
        if (missing.empty())
            return;
        std::set<std::string> loaded;
        for (const auto &package : packages)
            loaded.insert(lower(path_text(fs::absolute(package.path))));
        for (const auto &dependency : missing)
        {
            const auto &hits = dependency.lookup;
            if (hits.ambiguous)
            {
                ++ambiguous;
            }
            else if (hits.candidates.size() == 1)
            {
                const auto &path = hits.candidates.front().source.package;
                if (!loaded.contains(lower(path_text(fs::absolute(path)))))
                    found.insert(path);
            }
        }
    }
};

inline LocatorLookup locator_panel_lookup(const AssetLocator &locator, std::string query, bool guid)
{
    if (!guid)
        return locator.find_name(query);
    if (query.starts_with("0x"))
        query.erase(0, 2);
    if (query.empty() || query.size() > 16 || query.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
        throw Error("GUID must contain 1..16 hexadecimal digits");
    return locator.find_guid(std::stoull(query, nullptr, 16));
}
}
