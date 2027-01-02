#pragma once
// An asset that holds several named parts (an effect file with its effects) is listed once itself and then once for each
// part, after all assets of the package (Asset::part, foundation/core.hpp).
#include "foundation/core.hpp"
#include <unordered_set>
namespace rsr
{
// The number of assets the package really holds. They are the first ones of the list.
inline std::size_t whole_assets(const Package &package)
{
    auto count = package.assets.size();
    while (count && package.assets[count - 1].part)
        --count;
    return count;
}
// The assets that are listed by their parts: their own name is that of the file, and nothing asks the game for it.
inline std::unordered_set<std::size_t> divided_assets(const Package &package)
{
    std::unordered_set<std::size_t> found;
    for (auto at = whole_assets(package); at < package.assets.size(); ++at)
        found.insert(package.assets[at].index);
    return found;
}
}
