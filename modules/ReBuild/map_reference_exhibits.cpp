#include "map_reference_exhibits.hpp"

#include "map_reference_animated.hpp"
#include "map_reference_doors.hpp"
#include "map_reference_lighting.hpp"
#include "map_reference_npc.hpp"
#include "map_reference_paths.hpp"
#include "map_reference_particles.hpp"
#include "map_reference_props.hpp"
#include "map_reference_rui.hpp"
#include "map_reference_sequences.hpp"
#include "map_reference_sky.hpp"
#include "map_reference_terrarium.hpp"
#include "map_reference_textures.hpp"
#include "map_reference_water.hpp"
#include "map_reference_brush_models.hpp"
#include "map_reference_world.hpp"
#include "formats/map_navmesh.hpp"
#include "foundation/load_trace.hpp"
#include "foundation/map_vpk_source.hpp"
#include "formats/rpak.hpp"
#include <algorithm>
#include <cmath>
#include <set>
#include <utility>

namespace rsr::map
{
namespace
{
std::string game_packages_folder()
{
    const auto game = environment_game_folder();
    return game.empty() ? std::string() : rsr::lower(path_text((game / "paks" / "Win64").lexically_normal()));
}
struct GamePackages
{
    std::mutex mutex;
    std::shared_ptr<const std::string> folder;
};
GamePackages &game_packages()
{
    static GamePackages g;
    return g;
}
} // namespace
bool reference_game_package(const std::filesystem::path &package)
{
    std::shared_ptr<const std::string> folder;
    {
        auto &g = game_packages();
        std::lock_guard lock(g.mutex);
        if (!g.folder)
            g.folder = std::make_shared<const std::string>(game_packages_folder());
        folder = g.folder;
    }
    return !folder->empty() && rsr::lower(path_text(package.parent_path().lexically_normal())) == *folder;
}
std::vector<std::filesystem::path> ReferencePackages::holders(const AssetLocator &index, std::uint64_t guid)
{
    {
        std::lock_guard lock(mutex_);
        if (const auto known = holders_.find(guid); known != holders_.end())
            return known->second;
    }
    std::vector<std::filesystem::path> out;
    for (const auto &c : index.find_guid(guid).candidates)
        if (reference_game_package(c.source.package))
            out.push_back(c.source.package);
    std::lock_guard lock(mutex_);
    return holders_.emplace(guid, std::move(out)).first->second;
}
std::shared_ptr<ReferencePackages> ReferencePackages::shared()
{
    static std::mutex mutex;
    static std::weak_ptr<ReferencePackages> current;
    std::lock_guard lock(mutex);
    auto packages = current.lock();
    if (!packages)
    {
        current = packages = std::make_shared<ReferencePackages>();
        auto folder = std::make_shared<const std::string>(game_packages_folder());
        std::lock_guard game(game_packages().mutex);
        game_packages().folder = std::move(folder);
    }
    return packages;
}
std::shared_ptr<const std::vector<Package>> ReferencePackages::open(const std::filesystem::path &path)
{
    std::promise<std::shared_ptr<const std::vector<Package>>> mine;
    std::shared_future<std::shared_ptr<const std::vector<Package>>> result;
    bool first = false;
    {
        std::lock_guard lock(mutex_);
        auto &slot = open_[path.lexically_normal()];
        if ((first = !slot.valid()))
            slot = mine.get_future().share();
        result = slot;
    }
    if (first)
        try
        {
            const auto start = std::chrono::steady_clock::now();
            auto packages = std::make_shared<std::vector<Package>>();
            packages->push_back(open_rpak_metadata(path));
            rsr::load_trace("reference map: opened " + path_text(path.filename()) + " in " +
                            std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                                               std::chrono::steady_clock::now() - start)
                                               .count()) +
                            " ms");
            mine.set_value(std::move(packages));
        }
        catch (...)
        {
            mine.set_exception(std::current_exception());
        }
    map_wait(result);
    return result.get();
}
void pack_areas(std::vector<PackedArea> &areas, double gap_x, double gap_y, double &width, double &depth)
{
    double widest = 0;
    for (auto &a : areas)
    {
        a.width = std::ceil(a.width), a.depth = std::ceil(a.depth);
        widest = std::max(widest, a.width);
    }
    const auto fill = [&](double row_width) {
        double x = 0, y = 0, row_depth = 0;
        width = 0;
        for (auto &a : areas)
        {
            if (x > 0 && x + a.width > row_width)
                x = 0, y += row_depth + gap_y, row_depth = 0;
            a.x = x, a.y = y;
            x += a.width + gap_x;
            width = std::max(width, x - gap_x);
            row_depth = std::max(row_depth, a.depth);
        }
        depth = y + row_depth;
    };
    // The only row widths that differ are those of neighbours that stand in 1 row.
    std::set<double> rows{widest};
    for (std::size_t i = 0; i < areas.size(); ++i)
    {
        double row = -gap_x;
        for (std::size_t j = i; j < areas.size(); ++j)
            if ((row += gap_x + areas[j].width) > widest)
                rows.insert(row);
    }
    double best = widest;
    std::pair<double, double> least{HUGE_VAL, HUGE_VAL}; // longer side, then area
    for (const auto row : rows)
    {
        fill(row);
        if (const std::pair size{std::max(width, depth), width * depth}; size < least)
            least = size, best = row;
    }
    fill(best);
}
double reference_passage()
{
    double radius = 0;
    for (const auto &hull : map_navmesh_hull_specs())
        radius = hull.hull == NavHull::Small ? hull.radius : radius;
    return 4 * radius;
}
std::vector<ReferenceExhibit> reference_exhibits(std::function<std::string()> wall_material)
{
    std::vector<ReferenceExhibit> out;
    const auto add = [&](std::vector<ReferenceExhibit> area) {
        for (auto &x : area)
            out.push_back(std::move(x));
    };
    auto terrarium = reference_terrarium_exhibits(wall_material);
    auto brush_models = reference_brush_model_exhibits([floor = wall_material] {
        auto material = reference_world_wall(0);
        return material.empty() ? floor() : material;
    });
    ReferenceDoorOptions doors;
    doors.wall_material = [floor = std::move(wall_material), n = std::size_t(0)]() mutable {
        auto material = reference_world_wall(n++); // every door stands in another wall
        return material.empty() ? floor() : material;
    };
    doors.shipped_model_names = true; // the build keeps names that game scripts compare
    auto door_area = reference_door_exhibits(std::move(doors));
    for (auto &x : door_area)
        x.ready = [ready = std::move(x.ready)] { return reference_world_materials_ready() && (!ready || ready()); };
    add(std::move(door_area));
    add(reference_npc_exhibits());
    add(reference_path_exhibits());
    add(reference_sequence_exhibits());
    add(reference_world_exhibits());
    add(reference_lighting_exhibits());
    add(reference_water_exhibits());
    add(std::move(brush_models));
    add(reference_particle_exhibits());
    add(reference_sky_exhibits());
    add(reference_textures_exhibits());
    add(reference_animated_exhibits());
    add(reference_rui_exhibits());
    add(reference_props_exhibits());
    add(std::move(terrarium));
    return out;
}
bool check_reference_exhibits(const Document &document, std::vector<std::string> &failures)
{
    bool ok = true;
    ok &= check_reference_doors(document, failures);
    ok &= check_reference_animated(document, failures);
    ok &= check_reference_rui(document, failures);
    const auto faults = [&](const std::vector<std::string> &found) {
        failures.insert(failures.end(), found.begin(), found.end());
        ok &= found.empty();
    };
    faults(reference_npc_check(document));
    faults(reference_path_check(document));
    faults(reference_sequence_check(document));
    faults(reference_particle_check(document));
    faults(reference_props_check(document));
    faults(reference_lighting_check(document));
    faults(reference_water_check(document));
    faults(reference_brush_model_check(document));
    faults(reference_sky_check(document));
    faults(reference_textures_check(document));
    faults(reference_terrarium_check(document));
    for (const auto &row : check_reference_world(document))
        if (!row.ok)
            faults({row.name + ": " + row.reason});
    return ok;
}
} // namespace rsr::map
