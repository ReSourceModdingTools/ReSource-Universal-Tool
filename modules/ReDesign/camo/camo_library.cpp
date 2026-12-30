#include "modules/ReDesign/camo/camo_library.hpp"
#include "formats/asset_locator.hpp"
#include "formats/companion.hpp"
#include "formats/material.hpp"
#include "formats/model_metadata.hpp"
#include "formats/parallel_open.hpp"
#include "formats/studio_model.hpp"
#include "foundation/guid.hpp"
#include "foundation/map_pak_lists.hpp"
#include "modules/ReDesign/camo/camo_design.hpp"
#include <algorithm>
#include <cstdlib>
#include <map>
#include <queue>
#include <set>
#include <unordered_set>
namespace rsr
{
namespace
{
// The game's list. A mod has its own under the name of its package (plugins/repaint_companion/camo_list.cpp).
constexpr std::string_view kList = "texture_list/camo_skins";
struct Found
{
    struct Model
    {
        std::string name;
        std::uint64_t guid = 0;
        std::vector<std::vector<std::uint64_t>> skins;
    };
    std::vector<Model> models;
    std::vector<std::pair<std::uint64_t, std::string>> materials;
    std::vector<std::uint64_t> camo_materials;
    std::vector<std::pair<std::string, CompanionDocument>> lists;
    std::string error;
};
std::string lowered(std::string name)
{
    for (char &c : name)
        c = c == '\\' ? '/' : c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c;
    return name;
}
Found read_package(const fs::path &path, const std::stop_token &stop)
{
    Found out;
    // A texture list has no name of its own, only the GUID of the name.
    const std::string mod_list = std::string(kList) + '/' + lowered(path_text(path.stem()));
    const auto game_guid = string_to_guid(std::string(kList) + ".rpak"), mod_guid = string_to_guid(mod_list + ".rpak");
    std::size_t failed = 0;
    std::string why;
    try
    {
        const auto package = open_rpak_mapped(path);
        for (const auto &asset : package.assets)
        {
            if (stop.stop_requested())
                return out;
            // 1 asset that cannot be read must not hide the others of its package.
            try
            {
                if (asset.type == "mdl_")
                {
                    const auto studio = native_model_studio_bytes(package, asset);
                    auto skins = static_model_materials(studio).skins;
                    const auto drawn = static_model_drawn_columns(studio);
                    for (auto &skin : skins)
                    {
                        std::vector<std::uint64_t> shown;
                        for (const auto column : drawn)
                            if (column < skin.size())
                                shown.push_back(skin[column]);
                        skin = std::move(shown);
                    }
                    if (!skins.empty() && !skins.front().empty())
                        out.models.push_back({asset.name, asset.guid, std::move(skins)});
                }
                else if (asset.type == "matl")
                {
                    out.materials.emplace_back(asset.guid, asset.name);
                    if (material_takes_camo(material_glue_flags(package, asset)))
                        out.camo_materials.push_back(asset.guid);
                }
                else if (asset.type == "txls")
                {
                    if (asset.guid == game_guid || asset.guid == mod_guid)
                        out.lists.emplace_back(asset.guid == game_guid ? std::string(kList) : mod_list,
                                               inspect_companion(package, asset));
                }
            }
            catch (const std::exception &e)
            {
                if (!failed++)
                    why = asset.name + ": " + e.what();
            }
        }
    }
    catch (const std::exception &e)
    {
        out.error = path_text(path.filename()) + ": " + e.what();
        return out;
    }
    if (failed)
        out.error = path_text(path.filename()) + ": " + std::to_string(failed) + " assets, first " + why;
    return out;
}
using Held = std::vector<std::size_t>; // what a package has of the things that are looked for
// Packages that together have everything any of them has, for little reading.
std::vector<fs::path> cover(const std::map<fs::path, Held> &packages)
{
    struct Row
    {
        const fs::path *path;
        const Held *held;
        double cost, value;
        bool operator<(const Row &o) const { return value < o.value; }
    };
    std::priority_queue<Row> queue;
    std::unordered_set<std::size_t> have;
    const auto rate = [&](Row row) {
        const auto fresh = std::count_if(row.held->begin(), row.held->end(), [&](auto id) { return !have.count(id); });
        row.value = double(fresh) / row.cost;
        return row;
    };
    for (const auto &[path, held] : packages)
        queue.push(rate({&path, &held, double(package_file_cost(path)) + 1, 0}));
    std::vector<fs::path> out;
    while (!queue.empty())
    {
        // What a package adds only shrinks as others are taken, so the best one still on top after counting again is it.
        const auto row = rate(queue.top());
        queue.pop();
        if (row.value <= 0)
            continue;
        if (!queue.empty() && row < queue.top())
        {
            queue.push(row);
            continue;
        }
        have.insert(row.held->begin(), row.held->end());
        out.push_back(*row.path);
    }
    return out;
}
}
const CamoModel *CamoLibrary::model(std::string_view name) const
{
    const auto it = std::lower_bound(models.begin(), models.end(), name,
                                     [](const CamoModel &m, std::string_view n) { return m.name < n; });
    return it != models.end() && it->name == name ? &*it : nullptr;
}
const CamoEntry *CamoLibrary::camo(std::string_view name) const
{
    const auto it = std::find_if(camos.begin(), camos.end(), [&](const CamoEntry &c) { return c.name == name; });
    return it == camos.end() ? nullptr : &*it;
}
CamoLibrary read_camo_library(const AssetLocator &index, std::stop_token stop,
                              const std::function<void(std::size_t, std::size_t)> &progress)
{
    CamoLibrary out;
    std::vector<Found> found;
    std::vector<fs::path> packages;
    std::unordered_set<std::uint64_t> takes, read;
    const auto open = [&](std::vector<fs::path> add) {
        const auto first = packages.size();
        std::move(add.begin(), add.end(), std::back_inserter(packages));
        found.resize(packages.size());
        std::atomic_size_t done{first};
        parallel_for_budgeted(
            packages.size() - first, [&](std::size_t i) { return package_file_cost(packages[first + i]); },
            parallel_package_budget, [&](std::size_t i) {
                if (!stop.stop_requested())
                    found[first + i] = read_package(packages[first + i], stop);
                if (progress)
                    progress(++done, packages.size());
            });
        for (auto i = first; i < packages.size(); ++i)
        {
            takes.insert(found[i].camo_materials.begin(), found[i].camo_materials.end());
            for (auto &[guid, name] : found[i].materials)
            {
                read.insert(guid);
                out.materials.emplace(guid, std::move(name));
            }
            if (!found[i].error.empty())
                out.warning += (out.warning.empty() ? "" : "\n") + found[i].error;
        }
    };
    // The levels of the game hold the same models again and again: 1 copy of each is enough. A mod can change a model
    // of the game, so every mod with models is read.
    {
        std::map<fs::path, Held> game;
        std::set<fs::path> mods, lists;
        const auto collect = [&](const char *type, bool every) {
            const fs::path *last = nullptr;
            Held *held = nullptr;
            index.each_holder(index.names_of_type(type),
                              [&](std::size_t name, const fs::path &package, std::string_view, std::string_view) {
                                  if (!last || *last != package)
                                  {
                                      if (lowered(path_text(package.extension())) != ".rpak" ||
                                          map::dedicated_server_package(package))
                                          return;
                                      if (every)
                                      {
                                          lists.insert(package);
                                          return;
                                      }
                                      auto at = game.find(package);
                                      if (at == game.end() && !mods.count(package))
                                      {
                                          if (base_game_package(package))
                                              at = game.emplace(package, Held{}).first;
                                          else
                                              mods.insert(package);
                                      }
                                      last = &package;
                                      held = at == game.end() ? nullptr : &at->second;
                                  }
                                  if (held)
                                      held->push_back(name);
                              });
        };
        collect("mdl_", false);
        collect("txls", true);
        auto first = cover(game);
        for (const auto *more : {&lists, &mods})
            for (const auto &package : *more)
                if (std::find(first.begin(), first.end(), package) == first.end())
                    first.push_back(package);
        std::stable_partition(first.begin(), first.end(), [](const fs::path &p) { return base_game_package(p); });
        open(std::move(first));
    }
    // Materials that the models take from other packages.
    if (!stop.stop_requested())
    {
        std::vector<std::uint64_t> missing;
        for (const auto &f : found)
            for (const auto &m : f.models)
                for (const auto &skin : m.skins)
                    for (const auto guid : skin)
                        if (guid && read.insert(guid).second)
                            missing.push_back(guid);
        const auto places = index.find_guids(missing);
        std::map<fs::path, Held> holders;
        for (std::size_t i = 0; i < places.size(); ++i)
            for (const auto &candidate : places[i].candidates)
                if (candidate.type == "matl" && candidate.source.format == "rpak")
                    holders[candidate.source.package].push_back(i);
        for (const auto &package : packages)
            holders.erase(package);
        open(cover(holders));
    }
    std::map<std::string, CamoModel> models;
    for (std::size_t i = 0; i < found.size(); ++i)
        for (auto &m : found[i].models)
        {
            const auto copy = std::uint32_t(out.copies.size());
            out.copies.push_back({m.name, m.guid, packages[i]});
            for (std::size_t k = 0; k < m.skins.size(); ++k)
                for (const auto guid : m.skins[k])
                    if (guid)
                        if (auto &uses = out.uses[guid]; uses.empty() || uses.back().copy != copy)
                            uses.push_back({copy, std::uint32_t(k)});
            CamoModel model{m.name, m.guid, packages[i], unsigned(m.skins.size())};
            for (std::size_t k = 0; k < m.skins.size() && model.camo_skin < 0; ++k)
                if (std::any_of(m.skins[k].begin(), m.skins[k].end(), [&](auto guid) { return takes.count(guid) > 0; }))
                {
                    model.camo_skin = int(k);
                    model.camo = m.skins[k];
                }
            model.plain = std::move(m.skins.front());
            auto [it, fresh] = models.try_emplace(model.name, model);
            if (!fresh && it->second.camo_skin < 0 && model.camo_skin >= 0)
                it->second = std::move(model);
        }
    std::unordered_set<std::uint64_t> used;
    out.models.reserve(models.size());
    for (auto &[name, model] : models)
    {
        used.insert(model.plain.begin(), model.plain.end());
        out.models.push_back(std::move(model));
    }
    std::erase_if(out.materials, [&](const auto &row) { return !used.count(row.first); });
    std::vector<const std::pair<std::string, CompanionDocument> *> lists;
    for (const auto &f : found)
        for (const auto &list : f.lists)
            lists.push_back(&list);
    std::stable_sort(lists.begin(), lists.end(), [](const auto *a, const auto *b) { return a->first < b->first; });
    std::unordered_set<std::string> have;
    for (const auto *list : lists)
        for (const auto &row : list->second.rows)
        {
            if (row.size() < 3)
                continue;
            CamoEntry camo{camo_list_name(row[1]), std::strtoull(row[2].c_str(), nullptr, 16)};
            if (list->first == kList)
                camo.number = std::atoi(row[0].c_str());
            if (camo.guid && !camo.name.empty() && have.insert(camo.name).second)
                out.camos.push_back(std::move(camo));
        }
    return out;
}
}
