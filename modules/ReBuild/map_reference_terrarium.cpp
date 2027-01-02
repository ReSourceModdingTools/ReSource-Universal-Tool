#include "foundation/map_parallel.hpp"
#include "map_reference_terrarium.hpp"
#include "map_reference_exhibits.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include "formats/asset_locator.hpp"
#include "foundation/load_trace.hpp"
#include "formats/map_animated_props.hpp"
#include "formats/map_annotations.hpp"
#include "engine/map_asset_preview.hpp"
#include "foundation/map_data_profile.hpp"
#include "formats/map_material_audit.hpp"
#include "foundation/map_material_binding.hpp"
#include "formats/map_material_names.hpp"
#include "formats/map_material_roles.hpp"
#include "modules/ReBuild/map_water_document.hpp"
#include "formats/material.hpp"
#include "formats/map_prop_seating.hpp"
#include "formats/model_metadata.hpp"
#include "formats/model_preview.hpp"
#include "formats/rpak.hpp"

#include <algorithm>
#include <charconv>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <map>
#include <memory>
#include <mutex>
#include <numbers>
#include <optional>
#include <random>
#include <set>
#include <thread>
#include <unordered_map>

namespace rsr::map
{
namespace
{
namespace fs = std::filesystem;

// ---------------------------------------------------------------- profile
bool has_any(const std::string &text, const std::vector<std::string> &terms)
{
    return std::any_of(terms.begin(), terms.end(),
                       [&](const std::string &t) { return text.find(t) != std::string::npos; });
}
enum class Place
{
    Ground, // on the soil of its bed
    Hang,   // from the beams
    Wall,   // up the walls
    Water,  // on the floor of the pool
    Swim,   // in the water
    Float,  // on the water
    Air     // above its bed
};
struct Kind
{
    std::string name;
    Place place = Place::Ground;
    std::vector<std::string> any, none, motions;
    bool sparse{}, animated{};
    double widest{}; // largest side as a share of the bed; 0 = the terrarium's own
};
struct Bed
{
    std::string name;
    std::array<double, 4> area{}; // x0 y0 x1 y1, shares of the hall
    double pool{};                // share of the bed its water covers
    double pool_depth{};          // of the water; the game has no swimming, so it is waded
    std::vector<std::string> ground, any;
};
struct Profile
{
    std::string name, section, note, error;
    double size{}, cell{}, wall_height{}, wall{}, door_width{}, door_height{}, path_height{}, ramp{}, beam_height{},
        beam{}, beam_spacing{}, hills{}, shoulder{}, spacing{}, coverage{}, tallest{}, widest{}, wall_row{}, air{},
        curb{};
    unsigned wall_rows{};
    std::array<double, 2> scale{1, 1};
    std::vector<std::string> folders, none, path_ground, water;
    std::vector<Kind> kinds;
    std::vector<Bed> beds;
};
const Profile &profile()
{
    static const Profile loaded = [] {
        Profile p;
        rapidjson::Document d;
        p.name = "Terrarium", p.section = "terrarium";
        if (!data_profile::load("rebuild/reference-terrarium.json", "resource-reference-terrarium-v1", d))
        {
            p.error = "foundation/profiles/rebuild/reference-terrarium.json is missing or not valid";
            return p;
        }
        const auto text = [](const rapidjson::Value &o, const char *key) {
            return o.IsObject() && o.HasMember(key) && o[key].IsString() ? std::string(o[key].GetString())
                                                                         : std::string{};
        };
        // A size every layout needs: named in the error when the profile lacks it.
        const auto number = [&](const rapidjson::Value &o, const char *key) {
            if (o.IsObject() && o.HasMember(key) && o[key].IsNumber() && o[key].GetDouble() > 0)
                return o[key].GetDouble();
            if (p.error.empty())
                p.error = std::string("foundation/profiles/rebuild/reference-terrarium.json has no ") + key;
            return 1.;
        };
        const auto flag = [](const rapidjson::Value &o, const char *key) {
            return o.HasMember(key) && o[key].IsBool() && o[key].GetBool();
        };
        static const rapidjson::Value none;
        const auto part = [&](const char *key) -> const rapidjson::Value & {
            return d.HasMember(key) ? d[key] : none;
        };
        if (auto v = text(d, "name"); !v.empty())
            p.name = v;
        if (auto v = text(d, "section"); !v.empty())
            p.section = v;
        p.note = text(d, "note");
        p.size = number(d, "size"), p.cell = number(d, "cell");
        const auto &wall = part("wall"), &path = part("path"), &beams = part("beams");
        p.wall_height = number(wall, "height"), p.wall = number(wall, "thickness");
        p.door_width = number(wall, "door_width"), p.door_height = number(wall, "door_height");
        p.path_height = number(path, "height"), p.ramp = number(path, "ramp");
        p.path_ground = data_profile::strings(path, "ground");
        p.beam_height = number(beams, "height"), p.beam = number(beams, "thickness");
        p.beam_spacing = number(beams, "spacing");
        p.hills = number(d, "hills"), p.shoulder = number(d, "shoulder"), p.spacing = number(d, "spacing");
        p.coverage = number(d, "coverage"), p.tallest = number(d, "tallest"), p.widest = number(d, "widest");
        p.wall_row = number(d, "wall_row"), p.wall_rows = unsigned(std::ceil(number(d, "wall_rows")));
        p.air = number(d, "air"), p.curb = number(d, "curb");
        if (const auto &s = part("scale"); s.IsArray() && s.Size() == 2 && s[0].IsNumber() && s[1].IsNumber() &&
                                           s[0].GetDouble() > 0 && s[1].GetDouble() >= s[0].GetDouble())
            p.scale = {s[0].GetDouble(), s[1].GetDouble()};
        p.folders = data_profile::strings(d, "folders");
        p.none = data_profile::strings(d, "none");
        p.water = data_profile::strings(d, "water");
        static const std::map<std::string, Place> places{
            {"ground", Place::Ground}, {"hang", Place::Hang},   {"wall", Place::Wall}, {"water", Place::Water},
            {"swim", Place::Swim},     {"float", Place::Float}, {"air", Place::Air}};
        if (const auto &list = part("kinds"); list.IsArray())
            for (const auto &v : list.GetArray())
                if (v.IsObject())
                {
                    Kind k;
                    k.name = text(v, "name");
                    if (const auto at = places.find(text(v, "place")); at != places.end())
                        k.place = at->second;
                    k.any = data_profile::strings(v, "any");
                    k.none = data_profile::strings(v, "none");
                    k.motions = data_profile::strings(v, "motions");
                    k.sparse = flag(v, "sparse"), k.animated = flag(v, "animated");
                    if (v.HasMember("widest"))
                        k.widest = number(v, "widest");
                    p.kinds.push_back(std::move(k));
                }
        if (const auto &list = part("beds"); list.IsArray())
            for (const auto &v : list.GetArray())
                if (v.IsObject())
                {
                    Bed b;
                    b.name = text(v, "name");
                    if (!v.HasMember("area") || !v["area"].IsArray() || v["area"].Size() != b.area.size())
                    {
                        p.error = "bed " + b.name + " of the terrarium has no area";
                        break;
                    }
                    for (unsigned i = 0; i < b.area.size(); ++i)
                        b.area[i] = v["area"][i].IsNumber() ? v["area"][i].GetDouble() : 0;
                    if (v.HasMember("pool"))
                        b.pool = number(v, "pool"), b.pool_depth = number(v, "pool_depth");
                    if (b.pool > 0 && b.pool_depth <= 0)
                    {
                        p.error = "bed " + b.name + " of the terrarium has a pool without a pool_depth";
                        break;
                    }
                    b.ground = data_profile::strings(v, "ground");
                    b.any = data_profile::strings(v, "any");
                    p.beds.push_back(std::move(b));
                }
        if (p.error.empty() && (p.kinds.empty() || p.beds.empty() || p.folders.empty()))
            p.error = "foundation/profiles/rebuild/reference-terrarium.json has no kinds, beds or folders";
        return p;
    }();
    return loaded;
}
// First kind whose terms match; -1: not an organism.
int kind_of(const std::string &model)
{
    const auto &p = profile();
    if (std::none_of(p.folders.begin(), p.folders.end(), [&](const auto &f) { return model.starts_with(f); }) ||
        has_any(model, p.none))
        return -1;
    for (std::size_t i = 0; i < p.kinds.size(); ++i)
        if (has_any(model, p.kinds[i].any) && !has_any(model, p.kinds[i].none))
            return int(i);
    return -1;
}

// ---------------------------------------------------------------- layout, relative to the exhibit's corner
struct Rect
{
    double x0{}, y0{}, x1{}, y1{};
    double width() const { return x1 - x0; }
    double depth() const { return y1 - y0; }
    double side() const { return std::min(width(), depth()); }
    double area() const { return std::max(0., width()) * std::max(0., depth()); }
    bool holds(double x, double y) const { return x > x0 && x < x1 && y > y0 && y < y1; }
    Rect inset(double by) const { return {x0 + by, y0 + by, x1 - by, y1 - by}; }
};
struct Layout
{
    Rect hall;
    std::size_t cells{};
    double cell{};
    std::vector<Rect> beds; // as in the profile, on whole cells
    int pool_bed = -1;
    Rect pool; // on whole cells
};
Layout layout()
{
    const auto &p = profile();
    Layout l;
    l.hall = Rect{0, 0, p.size, p.size}.inset(p.wall);
    l.cells = std::size_t(std::max(1., std::round(l.hall.width() / p.cell)));
    l.cell = l.hall.width() / double(l.cells);
    const auto snap = [&](double v) { return l.hall.x0 + std::round((v - l.hall.x0) / l.cell) * l.cell; };
    for (std::size_t i = 0; i < p.beds.size(); ++i)
    {
        const auto &a = p.beds[i].area;
        const auto at = [&](double share) { return snap(l.hall.x0 + share * l.hall.width()); };
        l.beds.push_back({at(a[0]), at(a[1]), at(a[2]), at(a[3])});
        if (p.beds[i].pool > 0 && l.pool_bed < 0)
        {
            const auto &b = l.beds.back();
            const double by = b.side() * (1 - p.beds[i].pool) / 2;
            l.pool_bed = int(i);
            l.pool = {snap(b.x0 + by), snap(b.y0 + by), snap(b.x1 - by), snap(b.y1 - by)};
        }
    }
    return l;
}
// Height of the soil above the floor. The paths rise from the doorway to their level; each bed starts level with the
// path beside it and swells into hills; the pool lies its own depth
// below the water, which stands halfway up its curb.
constexpr double kSkin = 8; // lowest soil above the floor under it, below a player's step
double pool_surface()
{
    const auto &p = profile();
    return std::max(p.path_height, kSkin) + p.curb / 2;
}
double soil(const Layout &l, double x, double y)
{
    const auto &p = profile();
    if (l.pool_bed >= 0 && l.pool.holds(x, y))
        return std::max(kSkin, pool_surface() - p.beds[std::size_t(l.pool_bed)].pool_depth);
    const double base =
        kSkin + (std::max(p.path_height, kSkin) - kSkin) * std::clamp((y - l.hall.y0) / p.ramp, 0., 1.);
    for (std::size_t i = 0; i < l.beds.size(); ++i)
    {
        const auto &b = l.beds[i];
        if (int(i) == l.pool_bed || !b.holds(x, y))
            continue;
        const double edge = std::clamp(std::min({x - b.x0, b.x1 - x, y - b.y0, b.y1 - y}) / p.shoulder, 0., 1.);
        const double rise = edge * edge * (3 - 2 * edge), wave = 2 * p.shoulder, turn = double(i);
        const double swell = .5 + .25 * std::sin(x / wave * 2.1 + turn) * std::cos(y / wave * 1.7 - turn) +
                             .25 * std::sin((x + y) / wave * 3.7 + 2 * turn);
        return base + p.hills * rise * swell;
    }
    return base;
}
// The same height as the terrain mesh shows between its vertices (2 triangles per cell, so off by less than the
// models sink).
double ground(const Layout &l, double x, double y)
{
    const double cx = std::clamp((x - l.hall.x0) / l.cell, 0., double(l.cells) - 1e-6),
                 cy = std::clamp((y - l.hall.y0) / l.cell, 0., double(l.cells) - 1e-6);
    const double ix = std::floor(cx), iy = std::floor(cy), u = cx - ix, v = cy - iy;
    const auto at = [&](double i, double j) { return soil(l, l.hall.x0 + i * l.cell, l.hall.y0 + j * l.cell); };
    return (at(ix, iy) * (1 - u) + at(ix + 1, iy) * u) * (1 - v) +
           (at(ix, iy + 1) * (1 - u) + at(ix + 1, iy + 1) * u) * v;
}

// ---------------------------------------------------------------- species
struct Species
{
    std::string model; // asset name
    fs::path package;
    std::uint64_t guid{};
    std::size_t kind{}, bed{};
    Place place = Place::Ground;
    Vec3 low{}, high{};
    double fit = 1;  // largest scale that fits its place, 1 when it fits as it is
    double core{};   // radius around the origin nothing else grows in
    bool solid{};
    std::string sequence; // looping animation; empty: a static prop
    PropFootprint footprint;    // its base, for a model on the soil or the pool floor
    std::optional<Rect> hold{}; // what a hanging one hangs by, seen from above; the part that goes into the beam
    double hold_line{};         // where that part starts
    double extent() const { return std::max(high.x - low.x, high.y - low.y); }
    double height() const { return high.z - low.z; }
};
struct Ground
{
    std::string material;
    fs::path package;
};
struct Search
{
    std::atomic_bool done{};
    std::string error;
    std::vector<Species> species;
    std::vector<std::optional<Ground>> beds; // by bed
    std::optional<Ground> path, water;
    std::size_t matched{};               // models of the kinds
    std::vector<std::string> incomplete; // those with a missing or unreadable part, and why
};
// The game's packages one search has open, and every asset in them by GUID.
struct Opened
{
    const AssetLocator &index;
    std::shared_ptr<ReferencePackages> shared = ReferencePackages::shared();
    std::vector<Package> packages;
    std::map<fs::path, std::size_t> at;
    std::unordered_map<std::uint64_t, std::pair<std::size_t, std::size_t>> known;

    void open(const fs::path &path)
    {
        if (!at.try_emplace(path, packages.size()).second)
            return;
        try
        {
            packages.push_back(shared->open(path)->front());
        }
        catch (const std::exception &)
        {
            at.erase(path);
            throw;
        }
        const auto &assets = packages.back().assets;
        for (std::size_t i = 0; i < assets.size(); ++i)
            known.try_emplace(assets[i].guid, packages.size() - 1, i);
    }
    // Whether the asset and everything it uses is in the game's own packages; opens the ones that hold them.
    bool complete(std::uint64_t root)
    {
        std::vector<std::uint64_t> todo{root};
        std::set<std::uint64_t> seen{root};
        while (!todo.empty())
        {
            const auto guid = todo.back();
            todo.pop_back();
            if (!known.count(guid))
                for (const auto &path : shared->holders(index, guid))
                    if (!known.count(guid))
                        try
                        {
                            open(path);
                        }
                        catch (const std::exception &)
                        {
                        }
            const auto it = known.find(guid);
            if (it == known.end())
                return false;
            for (const auto next : packages[it->second.first].assets[it->second.second].dependencies)
                if (seen.insert(next).second)
                    todo.push_back(next);
        }
        return true;
    }
};
std::size_t bed_of(const std::string &model)
{
    const auto &beds = profile().beds;
    for (std::size_t i = 0; i < beds.size(); ++i)
        if (has_any(model, beds[i].any))
            return i;
    return 0;
}
// How the model grows, from its shape: one that is almost all below its origin was made to hang from it.
constexpr double kHangs = .85, kSlender = .25;
void fit(Species &s, const Layout &l)
{
    const auto &p = profile();
    const auto &kind = p.kinds[s.kind];
    if (s.place == Place::Ground && s.height() > 0 && -s.low.z >= kHangs * s.height() &&
        s.height() >= kSlender * s.extent())
        s.place = Place::Hang;
    const bool wet = s.place == Place::Water || s.place == Place::Swim || s.place == Place::Float;
    if (wet && l.pool_bed < 0)
        s.place = Place::Ground;
    double room = l.beds[s.bed].side(), tallest = p.tallest;
    if (wet && l.pool_bed >= 0)
        s.bed = std::size_t(l.pool_bed), room = l.pool.side();
    if (s.place == Place::Hang)
    {
        room = l.beds.front().side();
        for (const auto &b : l.beds)
            room = std::min(room, b.side());
        tallest = p.beam_height;
    }
    if (s.place == Place::Swim)
        tallest = p.beds[std::size_t(l.pool_bed)].pool_depth;
    if (s.place == Place::Wall)
        room = std::min(room, p.wall_height - p.path_height), tallest = p.wall_height - p.path_height;
    const double widest = room * (kind.widest > 0 ? kind.widest : p.widest);
    s.fit = std::min({1., s.extent() > 0 ? widest / s.extent() : 1., s.height() > 0 ? tallest / s.height() : 1.});
}
// Room its stem needs at a player's height, from the collision model; a plant without one gets part of its width.
void roots(Species &s, const ModelMetadata &m, const Layout &l)
{
    constexpr double player = 96; // clear height of a path
    const double reach = std::hypot(std::max(std::abs(s.low.x), std::abs(s.high.x)),
                                    std::max(std::abs(s.low.y), std::abs(s.high.y)));
    s.core = std::min(reach / 2, profile().spacing);
    if (!m.collision || m.collision->triangles.empty())
        return;
    double stem = 0;
    for (const auto &t : m.collision->triangles)
        if (std::min({t.a[2], t.b[2], t.c[2]}) * s.fit < std::max(0., double(s.low.z) * s.fit) + player)
            for (const auto *v : {&t.a, &t.b, &t.c})
                stem = std::max(stem, std::hypot(double((*v)[0]), double((*v)[1])));
    const bool grounded = s.place == Place::Ground || s.place == Place::Water;
    if (const double side = (s.place == Place::Water ? l.pool : l.beds[s.bed]).side();
        grounded && 2 * stem * s.fit < side / 2)
        s.solid = true, s.core = std::max(stem, s.core / 2);
}
// The part of the model that has to touch something: the soil below it or the beam above it.
void touch(Species &s, std::vector<Vec3> points)
{
    double low = HUGE_VAL;
    for (const auto &v : points)
        low = std::min(low, v.z);
    if (!s.sequence.empty()) // its animation can stand at another height than the model is built at
        for (auto &v : points)
            v.z += s.low.z - low;
    if (s.place == Place::Hang)
    {
        s.hold_line = std::max(std::min(0., s.high.z), s.high.z - profile().beam / s.fit);
        for (const auto &v : points)
            if (v.z >= s.hold_line)
            {
                if (!s.hold)
                    s.hold = Rect{v.x, v.y, v.x, v.y};
                s.hold = Rect{std::min(s.hold->x0, v.x), std::min(s.hold->y0, v.y), std::max(s.hold->x1, v.x),
                              std::max(s.hold->y1, v.y)};
            }
        return;
    }
    // An origin well inside the model means it was centred on it: it stands on the soil instead, settled in a bit.
    const double tall = s.height();
    s.footprint = prop_footprint(points, -s.low.z > .3 * tall ? s.low.z + .15 * tall : 0);
}
std::string choose_sequence(const std::vector<Package> &packages, std::size_t package, std::size_t asset,
                            const Kind &kind, Species &s)
{
    std::vector<std::string> wanted = kind.motions;
    wanted.push_back({}); // any
    const std::array<float, 3> low{float(s.low.x), float(s.low.y), float(s.low.z)},
        high{float(s.high.x), float(s.high.y), float(s.high.z)};
    for (const auto &term : wanted)
    {
        std::string found;
        double floor = 0;
        animated::looping_sequences(
            packages, package, asset,
            [&](const animated::SequenceMotion &q) {
                if (!(q.travel > 0) || !animated::stands_like(q.low, q.high, low, high))
                    return true;
                found = q.name;
                s.low = {q.low[0], q.low[1], floor}, s.high = {q.high[0], q.high[1], q.high[2]};
                return false;
            },
            [&](const animated::SequenceMotion &q) {
                floor = q.low[2];
                return rsr::lower(q.name).find(term) != std::string::npos;
            });
        if (!found.empty())
            return found;
    }
    return {};
}
// First of `names` that is an opaque, single layer world material which draws by itself (or, for water, a water one).
std::optional<Ground> choose_material(Opened &in, const std::vector<std::string> &names,
                                      const std::map<std::string, std::vector<std::pair<std::string, fs::path>>> &held,
                                      bool water)
{
    for (const auto &name : names)
        if (const auto list = held.find(name); list != held.end())
            for (const auto &[asset, path] : list->second)
                try
                {
                    in.open(path);
                    const auto package = in.at.at(path);
                    const auto &assets = in.packages[package].assets;
                    const auto a = std::find_if(assets.begin(), assets.end(), [&](const Asset &x) {
                        return x.type == "matl" && rsr::lower(x.name) == asset;
                    });
                    if (a == assets.end() || world_material_editor_only(world_material_name(a->name)))
                        continue;
                    const auto exact = a->name;
                    const auto position = std::size_t(a - assets.begin());
                    if (!in.complete(a->guid)) // may open packages: `a` is not used after it
                        continue;
                    const auto shared = std::span<const Package>(in.packages);
                    const auto fluids = map_water_materials_in(path, shared);
                    const bool wet = std::find(fluids.begin(), fluids.end(), exact) != fluids.end();
                    if (wet != water)
                        continue;
                    if (!water)
                    {
                        const auto info =
                            material_preview_info(shared, in.packages[package], in.packages[package].assets[position]);
                        const bool blended =
                            !info.render_states.empty() && ((info.render_states.front().blend_states[0] >> 1) & 1);
                        if (blended || !material_draws_alone(info) || !info.surface_prop2.empty() || !info.width ||
                            !info.height)
                            continue;
                    }
                    return Ground{exact, path};
                }
                catch (const std::exception &)
                {
                }
    return std::nullopt;
}
void find(std::shared_ptr<Search> out, std::shared_ptr<const AssetLocator> index)
{
    try
    {
        const auto &p = profile();
        const auto l = layout();
        const auto start = std::chrono::steady_clock::now();
        // The first game package that holds each name.
        std::map<fs::path, bool> game;
        const auto of_game = [&](const fs::path &package) {
            auto [own, first] = game.try_emplace(package);
            if (first)
                own->second = reference_game_package(package);
            return own->second;
        };
        auto names = index->names_of_type("mdl_");
        std::erase_if(names, [](const std::string &n) { return kind_of(rsr::lower(n)) < 0; });
        std::map<fs::path, std::set<std::string>> models;
        std::size_t taken = names.size();
        index->each_holder(names, [&](std::size_t at, const fs::path &package, std::string_view name,
                                      std::string_view type) {
            if (at != taken && type == "mdl_" && of_game(package))
                models[package].insert(rsr::lower(std::string(name))), taken = at;
        });
        // Every game package that holds one of the ground and water materials.
        const auto suffix = rsr::lower(map_material_names().world_suffix() + map_material_names().packed);
        std::set<std::string> wanted(p.path_ground.begin(), p.path_ground.end());
        wanted.insert(p.water.begin(), p.water.end());
        for (const auto &b : p.beds)
            wanted.insert(b.ground.begin(), b.ground.end());
        const auto key = [&](const std::string &n) {
            const auto name = rsr::lower(n);
            if (!name.ends_with(suffix))
                return std::string{};
            const auto stem = name.substr(0, name.size() - suffix.size());
            const auto leaf = stem.substr(stem.find_last_of("/\\") + 1);
            return wanted.count(leaf) ? leaf : std::string{};
        };
        auto materials = index->names_of_type("matl");
        std::erase_if(materials, [&](const std::string &n) { return key(n).empty(); });
        std::map<std::string, std::vector<std::pair<std::string, fs::path>>> held;
        index->each_holder(materials, [&](std::size_t at, const fs::path &package, std::string_view name,
                                          std::string_view type) {
            if (type == "matl" && of_game(package))
                held[key(materials[at])].emplace_back(rsr::lower(std::string(name)), package);
        });
        Opened in{*index};
        std::string trouble;
        for (const auto &[path, _] : models)
            try
            {
                in.open(path);
            }
            catch (const std::exception &e)
            {
                trouble = e.what();
            }
        for (const auto &[path, list] : models)
        {
            const auto package = in.at.find(path);
            out->matched += list.size();
            if (package == in.at.end())
            {
                for (const auto &name : list)
                    out->incomplete.push_back(name + ": its package did not open");
                continue;
            }
            for (std::size_t i = 0; i < in.packages[package->second].assets.size(); ++i)
            {
                const auto &a = in.packages[package->second].assets[i];
                const auto name = rsr::lower(a.name);
                if (a.type != "mdl_" || !list.count(name))
                    continue;
                Species s;
                s.model = a.name, s.package = path, s.guid = a.guid;
                s.kind = std::size_t(kind_of(name)), s.place = p.kinds[s.kind].place, s.bed = bed_of(name);
                if (in.complete(s.guid))
                    out->species.push_back(std::move(s));
                else
                    out->incomplete.push_back(name + ": something it uses is in no package");
            }
        }
        // Sizes and animations: nothing opens another package from here on.
        std::vector<std::string> bad(out->species.size());
        map_parallel_each(out->species, [&](Species &s) {
            const auto [package, asset] = in.known.at(s.guid);
            try
            {
                const auto m = model_metadata(in.packages[package], in.packages[package].assets[asset]);
                // What is drawn, not the hull around it: the hull is wider, and a prop set by it hangs in the air.
                std::vector<Vec3> points;
                each_shown_vertex(preview_model(in.packages[package], in.packages[package].assets[asset]),
                                  [&](const PreviewVertex &v) {
                                      points.push_back({v.position[0], v.position[1], v.position[2]});
                                  });
                if (points.empty())
                    throw std::runtime_error("no geometry");
                s.low = s.high = points.front();
                for (const auto &v : points)
                {
                    s.low = {std::min(s.low.x, v.x), std::min(s.low.y, v.y), std::min(s.low.z, v.z)};
                    s.high = {std::max(s.high.x, v.x), std::max(s.high.y, v.y), std::max(s.high.z, v.z)};
                }
                if (!(s.extent() > 0))
                    throw std::runtime_error("no size");
                fit(s, l);
                const auto &kind = p.kinds[s.kind];
                if (kind.animated && s.fit >= 1) // only a static prop is known to keep a scale in game
                {
                    s.sequence = choose_sequence(in.packages, package, asset, kind, s);
                    fit(s, l);
                    if (s.fit < 1)
                        s.sequence.clear();
                }
                roots(s, m, l);
                touch(s, points);
            }
            catch (const std::exception &e)
            {
                bad[std::size_t(&s - out->species.data())] = s.model + ": " + e.what();
            }
        });
        std::vector<Species> good;
        for (std::size_t i = 0; i < bad.size(); ++i)
            if (!bad[i].empty())
                out->incomplete.push_back(std::move(bad[i]));
            else
                good.push_back(std::move(out->species[i]));
        out->species = std::move(good);
        std::sort(out->species.begin(), out->species.end(), [](const Species &a, const Species &b) {
            const double x = a.extent() * a.fit, y = b.extent() * b.fit;
            return x != y ? x > y : a.model < b.model;
        });
        for (const auto &b : p.beds)
            out->beds.push_back(choose_material(in, b.ground, held, false));
        out->path = choose_material(in, p.path_ground, held, false);
        out->water = choose_material(in, p.water, held, true);
        if (out->species.empty())
            out->error = "no plant or creature model was found in the game's map packages" +
                         (trouble.empty() ? std::string{} : " (" + trouble + ")");
        rsr::load_trace("reference terrarium: " + std::to_string(out->species.size()) + " of " +
                        std::to_string(out->matched) + " models complete, from " + std::to_string(models.size()) +
                        " packages in " +
                        std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                                           std::chrono::steady_clock::now() - start)
                                           .count()) +
                        " ms");
    }
    catch (const std::exception &e)
    {
        out->error = e.what();
    }
    out->done = true;
}

// ---------------------------------------------------------------- run
struct Run
{
    std::shared_ptr<Search> search;
    std::string why;
    bool made{};
    Vec3 origin{};
    std::map<ObjectId, std::size_t> plants; // species index
    std::vector<ObjectId> walls;
    ObjectId soil{}, water{};
    std::vector<std::string> unplaced;
};
Run &run()
{
    static Run r;
    return r;
}
bool ready()
{
    auto &r = run();
    if (!profile().error.empty())
        return true;
    if (!r.search)
    {
        const auto index = installed_asset_index(&r.why);
        if (!index)
            return !r.why.empty();
        r.search = std::make_shared<Search>();
        rsr::map::Worker(find, r.search, index).detach();
    }
    return r.search->done;
}

// ---------------------------------------------------------------- placement
struct Turned // a model at an angle and scale: its box around its origin, along the world axes
{
    Vec3 low{HUGE_VAL, HUGE_VAL, HUGE_VAL}, high{-HUGE_VAL, -HUGE_VAL, -HUGE_VAL};
};
Turned turned(const Species &s, double pitch, double yaw, double scale)
{
    const double a = pitch * std::numbers::pi / 180, b = yaw * std::numbers::pi / 180;
    const double cp = std::cos(a), sp = std::sin(a), cy = std::cos(b), sy = std::sin(b);
    Turned t;
    for (int i = 0; i < 8; ++i)
    {
        const double x = (i & 1 ? s.high.x : s.low.x) * scale, y = (i & 2 ? s.high.y : s.low.y) * scale,
                     z = (i & 4 ? s.high.z : s.low.z) * scale;
        const Vec3 q{cp * cy * x - sy * y + sp * cy * z, cp * sy * x + cy * y + sp * sy * z, -sp * x + cp * z};
        t.low = {std::min(t.low.x, q.x), std::min(t.low.y, q.y), std::min(t.low.z, q.z)};
        t.high = {std::max(t.high.x, q.x), std::max(t.high.y, q.y), std::max(t.high.z, q.z)};
    }
    return t;
}
struct Plant
{
    std::size_t species{};
    Vec3 at{}; // relative to the exhibit
    double pitch{}, yaw{}, roll{}, scale = 1;
    std::string place; // what its label says it grows in
};
struct Planner
{
    const Search &found;
    const Layout l = layout();
    const Profile &p = profile();
    std::mt19937 random{1}; // the same garden every time
    PropGroundHeight land; // the soil as its mesh shows it, relative to the exhibit
    std::vector<Rect> beams; // the timber overhead
    std::vector<Plant> plants;
    std::vector<Rect> boards; // timber to add where a hanging plant is wider than its beam
    std::vector<std::string> unplaced;

    double roll(double low, double high) // not std::uniform_real_distribution: its result differs per library
    {
        return low + (high - low) * (double(random()) / double(std::mt19937::max()));
    }
    std::vector<std::size_t> all(Place place) const
    {
        std::vector<std::size_t> out;
        for (std::size_t i = 0; i < found.species.size(); ++i)
            if (found.species[i].place == place)
                out.push_back(i);
        return out;
    }
    double surface() const { return pool_surface(); }
    // Sets the plant on what it stands in, swims in or flies over. False: the ground there is too uneven for it.
    bool settle(Plant &plant)
    {
        const auto &s = found.species[plant.species];
        const auto t = turned(s, plant.pitch, plant.yaw, plant.scale);
        const double x = plant.at.x, y = plant.at.y, soil = land({x, y, HUGE_VAL}).value_or(ground(l, x, y));
        plant.at.z = soil;
        switch (s.place)
        {
        case Place::Float:
            plant.at.z = surface();
            return true;
        case Place::Swim:
            plant.at.z = roll(soil - t.low.z, std::max(soil - t.low.z, surface() - t.high.z));
            return true;
        case Place::Air:
            plant.at.z = soil + p.air - t.low.z;
            return true;
        default:
            break;
        }
        Vec3 angles{plant.pitch, plant.yaw, plant.roll};
        const auto seat = seat_prop(s.footprint, land, plant.scale, false, 90, plant.at, angles);
        plant.pitch = angles.x, plant.yaw = angles.y, plant.roll = angles.z;
        return seat == PropSeat::Seated;
    }
    // Fills `area` with the species of `list`, largest first: each once, then more of each by its share of the area.
    void sow(const std::vector<std::size_t> &list, const Rect &area, const std::string &name, double sparse_share)
    {
        if (list.empty())
            return;
        struct Stem
        {
            double x, y, r;
        };
        std::vector<Stem> stems;
        const double share = p.coverage * area.area() / double(list.size());
        const auto add = [&](std::size_t index, double scale, bool must) {
            const auto &s = found.species[index];
            const double core = std::min(s.core * scale, area.side() * .45);
            const bool layered = s.place == Place::Ground || s.place == Place::Water;
            std::optional<Plant> best;
            double worst = HUGE_VAL;
            const int tries = must ? 400 : 60; // spots looked at; the first of a species takes the least crowded
            for (int n = 0; n < tries && worst > 0; ++n)
            {
                const double yaw = roll(0, 360);
                const auto t = turned(s, 0, yaw, scale);
                const Rect in{std::max(area.x0 + core, l.hall.x0 - t.low.x), std::max(area.y0 + core, l.hall.y0 - t.low.y),
                              std::min(area.x1 - core, l.hall.x1 - t.high.x),
                              std::min(area.y1 - core, l.hall.y1 - t.high.y)};
                if (in.width() < 0 || in.depth() < 0)
                    continue;
                const double x = roll(in.x0, in.x1), y = roll(in.y0, in.y1);
                double overlap = 0;
                if (layered)
                    for (const auto &o : stems)
                        overlap = std::max(overlap, core + o.r - std::hypot(o.x - x, o.y - y));
                if (overlap >= worst)
                    continue;
                Plant plant{index, {x, y, 0}, 0, yaw, 0, scale, name};
                if (!settle(plant))
                    continue;
                worst = overlap, best = std::move(plant);
            }
            if (!best || (!must && worst > 0))
                return false;
            if (layered)
                stems.push_back({best->at.x, best->at.y, core});
            plants.push_back(std::move(*best));
            return true;
        };
        for (const auto i : list)
            if (!add(i, found.species[i].fit, true))
                unplaced.push_back(found.species[i].model);
        for (const auto i : list)
        {
            const auto &s = found.species[i];
            const double side = std::max(p.spacing, s.extent() * s.fit);
            const double own = p.kinds[s.kind].sparse ? std::min(share, sparse_share) : share;
            const double most = s.fit < 1 ? s.fit : p.scale[1];
            for (std::size_t n = 1, count = std::size_t(own / (side * side)); n < count; ++n)
                // An animated one keeps its own size: only a static prop has a scale.
                if (!add(i, s.sequence.empty() ? std::min(s.fit * roll(p.scale[0], p.scale[1]), most) : 1, false))
                    break;
        }
    }
    // Sets species side by side along lines, all of them once and then again until the lines are full. `put` gets the
    // line, where the plant starts on it and how long it is along it.
    struct Line
    {
        double length{};
        std::vector<std::array<double, 2>> gaps; // parts to leave free
    };
    template <class Along, class Put>
    void string_up(const std::vector<std::size_t> &list, const std::vector<Line> &lines, double air, Along &&along,
                   Put &&put)
    {
        std::vector<double> next(lines.size());
        const auto hang = [&](std::size_t index) {
            const double need = along(index);
            // The line with the most room left, so the species spread over all of them.
            std::optional<std::size_t> best;
            for (std::size_t n = 0; n < lines.size(); ++n)
            {
                for (const auto &g : lines[n].gaps)
                    if (next[n] < g[1] && next[n] + need > g[0])
                        next[n] = g[1];
                if (next[n] + need <= lines[n].length &&
                    (!best || lines[n].length - next[n] > lines[*best].length - next[*best]))
                    best = n;
            }
            if (!best)
                return false;
            put(index, *best, next[*best]);
            next[*best] += need + std::max(p.beam, need * air);
            return true;
        };
        for (const auto i : list)
            if (!hang(i))
                unplaced.push_back(found.species[i].model);
        for (bool any = !list.empty(); any;)
        {
            any = false;
            for (const auto i : list)
                any |= hang(i);
        }
    }
    double beam_top() const { return std::max(p.path_height, kSkin) + p.beam_height; }
    void hang()
    {
        // Under the 4 beams of every bed.
        struct Beam
        {
            double x, y, yaw;
            std::size_t bed;
        };
        std::vector<Beam> spans;
        std::vector<Line> lines;
        for (std::size_t i = 0; i < l.beds.size(); ++i)
        {
            const auto b = l.beds[i].inset(p.beam / 2);
            for (const auto &[x, y, yaw] : {std::array{b.x0, b.y0, 0.}, std::array{b.x0, b.y1, 0.},
                                            std::array{b.x0, b.y0, 90.}, std::array{b.x1, b.y0, 90.}})
            {
                spans.push_back({x, y, yaw, i});
                lines.push_back({yaw ? b.depth() : b.width(), {}});
            }
        }
        // Its wider side runs along the beam.
        const auto own_yaw = [&](const Species &s) { return s.high.x - s.low.x >= s.high.y - s.low.y ? 0. : 90.; };
        string_up(
            all(Place::Hang), lines, 1 / p.coverage - 1,
            [&](std::size_t i) { return found.species[i].extent() * found.species[i].fit; },
            [&](std::size_t i, std::size_t n, double from) {
                const auto &s = found.species[i];
                const auto &beam = spans[n];
                const double yaw = own_yaw(s) + beam.yaw;
                const auto t = turned(s, 0, yaw, s.fit);
                const auto middle = (t.low + t.high) * .5;
                Vec3 at{beam.x - middle.x, beam.y - middle.y, beam_top() - s.high.z * s.fit};
                if (beam.yaw)
                    at.y = beam.y + from - t.low.y;
                else
                    at.x = beam.x + from - t.low.x;
                // A deep one beside a wall moves into the hall.
                at.x = std::clamp(at.x, l.hall.x0 - t.low.x, std::max(l.hall.x0 - t.low.x, l.hall.x1 - t.high.x));
                at.y = std::clamp(at.y, l.hall.y0 - t.low.y, std::max(l.hall.y0 - t.low.y, l.hall.y1 - t.high.y));
                if (s.hold)
                {
                    // It hangs by its top: that goes into the beam, and into a board beside it where it is wider.
                    const auto turn = [&](double x, double y) { return rotate_prop({x, y, 0}, {0, yaw, 0}) * s.fit; };
                    const auto a = turn(s.hold->x0, s.hold->y0), b = turn(s.hold->x1, s.hold->y1);
                    const Rect held{std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x), std::max(a.y, b.y)};
                    if (beam.yaw)
                        at.x = std::clamp(beam.x - (held.x0 + held.x1) / 2, l.hall.x0 - t.low.x,
                                          std::max(l.hall.x0 - t.low.x, l.hall.x1 - t.high.x));
                    else
                        at.y = std::clamp(beam.y - (held.y0 + held.y1) / 2, l.hall.y0 - t.low.y,
                                          std::max(l.hall.y0 - t.low.y, l.hall.y1 - t.high.y));
                    at.z = beam_top() - s.hold_line * s.fit;
                    board({at.x + held.x0, at.y + held.y0, at.x + held.x1, at.y + held.y1});
                }
                plants.push_back({i, at, 0, yaw, 0, s.fit, "Beams"});
            });
    }
    // Timber over `area` where no beam or board covers it yet.
    void board(Rect area)
    {
        // What hangs by a single point or edge still needs a timber as wide as it is thick.
        const auto widen = [&](double &low, double &high) {
            if (const double lack = profile().beam - (high - low); lack > 0)
                low -= lack / 2, high += lack / 2;
        };
        widen(area.x0, area.x1);
        widen(area.y0, area.y1);
        std::vector<Rect> open{area};
        const auto take = [&](const Rect &solid) {
            std::vector<Rect> rest;
            for (const auto &o : open)
            {
                if (solid.x0 >= o.x1 || solid.x1 <= o.x0 || solid.y0 >= o.y1 || solid.y1 <= o.y0)
                {
                    rest.push_back(o);
                    continue;
                }
                const double y0 = std::max(o.y0, solid.y0), y1 = std::min(o.y1, solid.y1);
                for (const Rect &part : {Rect{o.x0, o.y0, o.x1, y0}, Rect{o.x0, y1, o.x1, o.y1},
                                         Rect{o.x0, y0, solid.x0, y1}, Rect{solid.x1, y0, o.x1, y1}})
                    if (part.side() > 1. / 32) // a BSP coordinate step: a thinner part has no volume once written
                        rest.push_back(part);
            }
            open = std::move(rest);
        };
        for (const auto &b : beams)
            take(b);
        for (const auto &b : boards)
            take(b);
        boards.insert(boards.end(), open.begin(), open.end());
    }
    void climb()
    {
        // Rows on the 4 walls. `inward` is the direction a wall faces.
        struct Row
        {
            int wall;
            double z;
        };
        std::vector<Row> rows;
        std::vector<Line> lines;
        const double middle = p.size / 2, half = p.door_width / 2 + p.wall;
        for (unsigned row = 0; row < p.wall_rows; ++row)
            for (int wall = 0; wall < 4; ++wall)
            {
                const double z = std::max(p.path_height, kSkin) + p.wall_row * (double(row) + .5);
                rows.push_back({wall, z});
                lines.push_back({l.hall.width(), {}});
                if (wall == 0 && z < p.door_height + p.wall) // the doorway
                    lines.back().gaps.push_back({middle - half - l.hall.x0, middle + half - l.hall.x0});
            }
        constexpr double inward[] = {90, 270, 0, 180}; // south, north, west, east
        // Lying flat, its top turns to the hall; standing thin, its front (+X) does.
        const auto pose = [&](const Species &s, int wall) {
            const bool flat = s.height() < std::min(s.high.x - s.low.x, s.high.y - s.low.y);
            return flat ? std::array{-90., inward[wall] + 180} : std::array{0., inward[wall]};
        };
        const auto box = [&](const Species &s, int wall) {
            const auto a = pose(s, wall);
            return turned(s, a[0], a[1], s.fit);
        };
        string_up(
            all(Place::Wall), lines, 1 / p.coverage - 1,
            [&](std::size_t i) {
                const auto t = box(found.species[i], 0);
                return t.high.x - t.low.x;
            },
            [&](std::size_t i, std::size_t n, double from) {
                const auto &s = found.species[i];
                const auto &row = rows[n];
                const auto a = pose(s, row.wall);
                const auto t = box(s, row.wall);
                Vec3 at{l.hall.x0 + from - t.low.x, l.hall.y0 + from - t.low.y,
                        std::min(row.z, p.wall_height - (t.high.z - t.low.z)) - t.low.z};
                if (row.wall == 0)
                    at.y = l.hall.y0 - t.low.y;
                else if (row.wall == 1)
                    at.y = l.hall.y1 - t.high.y;
                else if (row.wall == 2)
                    at.x = l.hall.x0 - t.low.x;
                else
                    at.x = l.hall.x1 - t.high.x;
                plants.push_back({i, at, a[0], a[1], 0, s.fit, "Walls"});
            });
    }
    void plan()
    {
        double planted = 0;
        std::size_t rooted = 0;
        for (std::size_t i = 0; i < l.beds.size(); ++i)
            planted += l.beds[i].area();
        for (const auto &s : found.species)
            rooted += s.place != Place::Hang && s.place != Place::Wall;
        const double sparse = rooted ? p.coverage * planted / double(rooted) : 0;
        for (std::size_t b = 0; b < l.beds.size(); ++b)
        {
            std::vector<std::size_t> list, wet, above;
            for (std::size_t i = 0; i < found.species.size(); ++i)
                if (const auto &s = found.species[i]; s.bed == b)
                {
                    if (s.place == Place::Ground)
                        list.push_back(i);
                    else if (s.place == Place::Air)
                        above.push_back(i);
                    else if (s.place == Place::Water || s.place == Place::Swim || s.place == Place::Float)
                        wet.push_back(i);
                }
            if (int(b) == l.pool_bed)
            {
                sow(wet, l.pool.inset(p.beam), "Pool", sparse);
                bank(list, b, sparse);
            }
            else
                sow(list, l.beds[b], p.beds[b].name, sparse);
            sow(above, l.beds[b], p.beds[b].name, sparse);
        }
        hang();
        climb();
    }
    // The soil around the pool, as 4 strips; each species goes to the next one.
    void bank(const std::vector<std::size_t> &list, std::size_t bed, double sparse)
    {
        const auto &b = l.beds[bed];
        const auto q = l.pool.inset(-p.beam);
        const Rect strips[] = {{b.x0, b.y0, b.x1, q.y0}, {b.x0, q.y1, b.x1, b.y1}, {b.x0, q.y0, q.x0, q.y1},
                               {q.x1, q.y0, b.x1, q.y1}};
        std::vector<Rect> open;
        for (const auto &s : strips)
            if (s.side() > 0)
                open.push_back(s);
        std::vector<std::vector<std::size_t>> own(open.size());
        for (std::size_t n = 0; n < list.size() && !open.empty(); ++n)
            own[n % open.size()].push_back(list[n]);
        for (std::size_t n = 0; n < open.size(); ++n)
            sow(own[n], open[n], p.beds[bed].name, sparse);
    }
};

// ---------------------------------------------------------------- authoring
std::string numbers(std::initializer_list<double> values)
{
    std::string out;
    char text[32];
    for (const double v : values)
    {
        // The shortest text that reads back as the same number: a rounded scale lifts a large model off the ground.
        const auto end = std::to_chars(text, text + sizeof text, v).ptr;
        out += (out.empty() ? "" : " ") + std::string(text, end);
    }
    return out;
}
// "mdl/foliage/tree_fir_large_01.rmdl": "tree fir large".
std::string common_name(const std::string &model)
{
    auto name = rsr::lower(model);
    name = name.substr(name.find_last_of("/\\") + 1);
    name = name.substr(0, name.find('.'));
    std::string out, word;
    for (const char c : name + "_")
        if (c != '_')
            word += c;
        else
        {
            if (word.size() > 1 && std::none_of(word.begin(), word.end(), [](char d) { return d >= '0' && d <= '9'; }))
                out += (out.empty() ? "" : " ") + word;
            word.clear();
        }
    return out.empty() ? name : out;
}
TerrainMesh terrain(const Search &found, const Layout &l, Vec3 origin)
{
    const auto &p = profile();
    auto m = make_flat_terrain_grid(std::uint32_t(l.cells), std::uint32_t(l.cells), l.cell, found.path->material);
    m.uv_projection.emplace();
    m.materials = {found.path->material};
    std::vector<std::uint32_t> slot(l.beds.size());
    for (std::size_t i = 0; i < l.beds.size(); ++i)
        if (found.beds[i])
        {
            const auto &name = found.beds[i]->material;
            auto at = std::find(m.materials.begin(), m.materials.end(), name);
            if (at == m.materials.end())
                at = m.materials.insert(at, name);
            slot[i] = std::uint32_t(at - m.materials.begin());
        }
    for (auto &t : m.triangles)
    {
        double x = 0, y = 0;
        for (const auto i : t.indices)
            x += m.vertices[i].position.x / 3, y += m.vertices[i].position.y / 3;
        t.material = 0;
        for (std::size_t i = 0; i < l.beds.size(); ++i)
            if (l.beds[i].holds(l.hall.x0 + x, l.hall.y0 + y))
                t.material = slot[i];
    }
    for (auto &v : m.vertices)
    {
        const double x = l.hall.x0 + v.position.x, y = l.hall.y0 + v.position.y;
        const double dx = soil(l, x + l.cell, y) - soil(l, x - l.cell, y),
                     dy = soil(l, x, y + l.cell) - soil(l, x, y - l.cell), length = std::hypot(dx, dy, 2 * l.cell);
        v.normal = {-dx / length, -dy / length, 2 * l.cell / length};
        v.position = {origin.x + x, origin.y + y, origin.z + soil(l, x, y)};
        v.uv = {x / p.cell, -y / p.cell};
    }
    fit_terrain_grid_diagonals(m);
    return m;
}
PropGroundHeight land_of(const TerrainMesh &mesh)
{
    std::vector<ScatterSurfaceTriangle> triangles;
    for (const auto &t : mesh.triangles)
    {
        const auto at = [&](int i) {
            const auto &v = mesh.vertices[t.indices[i]].position;
            return Vec3{v.x, v.y, v.z};
        };
        triangles.push_back({at(0), at(1), at(2)});
    }
    return prop_ground_of(triangles);
}
bool build(Editor &e, Vec3 origin, const Layout &l, const std::string &material, Run &r, std::vector<Rect> &beams,
           std::string &error)
{
    const auto &p = profile();
    const auto box = [&](Vec3 low, Vec3 high) {
        if (!error.empty())
            return;
        if (const auto id = e.add_box(origin + low, origin + high, material))
            r.walls.push_back(id);
        else
            error = "a wall of the terrarium could not be placed";
    };
    const double s = p.size, w = p.wall, h = p.wall_height, d0 = (s - p.door_width) / 2, d1 = (s + p.door_width) / 2;
    box({0, 0, 0}, {d0, w, h});
    box({d1, 0, 0}, {s, w, h});
    box({d0, 0, p.door_height}, {d1, w, h});
    box({0, s - w, 0}, {s, s, h});
    box({0, w, 0}, {w, s - w, h});
    box({s - w, w, 0}, {s, s - w, h});
    // A frame over every bed, on 4 posts.
    const double low = std::max(p.path_height, kSkin) + p.beam_height, high = low + p.beam, b = p.beam;
    const auto timber = [&](const Rect &q) {
        box({q.x0, q.y0, low}, {q.x1, q.y1, high});
        beams.push_back(q);
    };
    for (const auto &q : l.beds)
    {
        for (const double x : {q.x0, q.x1 - b})
            for (const double y : {q.y0, q.y1 - b})
                box({x, y, 0}, {x + b, y + b, low});
        timber({q.x0, q.y0, q.x1, q.y0 + b});
        timber({q.x0, q.y1 - b, q.x1, q.y1});
        timber({q.x0, q.y0 + b, q.x0 + b, q.y1 - b});
        timber({q.x1 - b, q.y0 + b, q.x1, q.y1 - b});
    }
    // Slats over the paths, from the frame of a bed to that of its neighbour: open to the sky between them.
    for (std::size_t i = 0; i < l.beds.size(); ++i)
        for (std::size_t j = 0; j < l.beds.size(); ++j)
        {
            const auto &q = l.beds[i], &n = l.beds[j];
            const Rect across{q.x1, std::max(q.y0, n.y0), n.x0, std::min(q.y1, n.y1)},
                along{std::max(q.x0, n.x0), q.y1, std::min(q.x1, n.x1), n.y0};
            const auto free = [&](const Rect &gap) {
                return gap.width() > 0 && gap.depth() > 0 &&
                       std::none_of(l.beds.begin(), l.beds.end(), [&](const Rect &o) {
                           return o.x0 < gap.x1 && o.x1 > gap.x0 && o.y0 < gap.y1 && o.y1 > gap.y0;
                       });
            };
            if (free(across))
                for (double y = across.y0 + p.beam_spacing / 2; y + b <= across.y1; y += p.beam_spacing)
                    timber({across.x0, y, across.x1, y + b});
            if (free(along))
                for (double x = along.x0 + p.beam_spacing / 2; x + b <= along.x1; x += p.beam_spacing)
                    timber({x, along.y0, x + b, along.y1});
        }
    if (l.pool_bed >= 0) // the curb
    {
        const auto &q = l.pool;
        const double top = std::max(p.path_height, kSkin) + p.curb;
        box({q.x0 - b, q.y0 - b, 0}, {q.x1 + b, q.y0, top});
        box({q.x0 - b, q.y1, 0}, {q.x1 + b, q.y1 + b, top});
        box({q.x0 - b, q.y0, 0}, {q.x0, q.y1, top});
        box({q.x1, q.y0, 0}, {q.x1 + b, q.y1, top});
    }
    return error.empty();
}
bool author(Editor &e, Vec3 origin, const std::function<std::string()> &wall_material, std::string &error)
{
    error.clear();
    auto &r = run();
    const auto &p = profile();
    if (!ready())
        error = "the game's models are still being read";
    else if (!p.error.empty())
        error = p.error;
    else if (!r.search)
        error = r.why;
    else if (!r.search->error.empty())
        error = r.search->error;
    else if (!r.search->path)
        error = "none of the path materials of the terrarium is an opaque world material of the installed game";
    if (!error.empty())
        return false;
    const auto &found = *r.search;
    const auto l = layout();
    const Document before = e.document();
    const auto fail = [&] {
        std::string ignored;
        e.apply_document(before, ignored);
        if (error.empty())
            error = "the terrarium could not be placed";
        return false;
    };
    r.made = false;
    r.plants.clear(), r.walls.clear(), r.unplaced.clear();
    r.soil = r.water = 0;
    r.origin = origin;
    auto material = wall_material ? wall_material() : std::string{};
    if (material.empty())
        material = found.path->material;
    std::vector<Rect> beams;
    if (!build(e, origin, l, material, r, beams, error) || !(r.soil = e.add_terrain(terrain(found, l, origin), error)))
        return fail();
    Planner planner{found};
    planner.land = land_of(terrain(found, l, {}));
    planner.beams = std::move(beams);
    planner.plan();
    for (const auto &b : planner.boards)
    {
        const double low = planner.beam_top();
        const auto id = e.add_box(origin + Vec3{b.x0, b.y0, low}, origin + Vec3{b.x1, b.y1, low + p.beam}, material);
        if (!id)
        {
            char text[192];
            std::snprintf(text, sizeof text, "a board over the terrarium could not be placed: %.9g %.9g to %.9g %.9g", b.x0,
                          b.y0, b.x1, b.y1);
            error = text;
            return fail();
        }
        r.walls.push_back(id);
    }
    r.unplaced = planner.unplaced;

    auto next = e.document();
    const auto still = std::string(rb_class_of_kind_s3("static_prop"));
    constexpr std::string_view moving = "prop_dynamic";
    const auto animation = std::string(rb_class_role_key_s3(moving, "default_animation"));
    struct Group
    {
        std::vector<ObjectId> ids;
        std::vector<std::size_t> species;
    };
    std::map<std::pair<std::string, std::string>, Group> groups; // kind, place
    next.entities.reserve(next.entities.size() + planner.plants.size() + 1);
    for (const auto &plant : planner.plants)
    {
        const auto &s = found.species[plant.species];
        const bool moves = !s.sequence.empty() && !animation.empty();
        Entity entity;
        entity.id = next.next_id++;
        entity.set_property("classname", moves ? std::string(moving) : still);
        if (moves)
            for (const auto &[k, v] : rb_class_placement_keys_s3(moving))
                entity.set_property(std::string(k), std::string(v));
        const auto at = origin + plant.at;
        entity.set_property("model", s.model);
        entity.set_property("origin", numbers({at.x, at.y, at.z}));
        entity.set_property("angles", numbers({plant.pitch, plant.yaw, plant.roll}));
        if (moves)
            entity.set_property(animation, s.sequence);
        else
        {
            entity.set_property("modelscale", numbers({plant.scale}));
            entity.set_property("solid", s.solid ? "6" : "0"); // SOLID_VPHYSICS, SOLID_NONE
        }
        auto &group = groups[{p.kinds[s.kind].name, plant.place}];
        if (std::find(group.species.begin(), group.species.end(), plant.species) == group.species.end())
            group.species.push_back(plant.species), group.ids.push_back(entity.id);
        r.plants.emplace(entity.id, plant.species);
        next.entities.push_back(std::move(entity));
    }
    if (l.pool_bed >= 0 && found.water)
    {
        const auto &q = l.pool;
        if (!make_water_volume(next,
                               {origin + Vec3{q.x0, q.y0, 0}, origin + Vec3{q.x1, q.y1, planner.surface()}},
                               found.water->material, r.water, error))
            return fail();
    }
    // 1 note per kind and place, on its largest plant (the species are sorted by size).
    for (const auto &[key, group] : groups)
    {
        const auto &[kind, place] = key;
        std::set<std::string> names, maps, sized;
        for (const auto i : group.species)
        {
            const auto &s = found.species[i];
            names.insert(common_name(s.model));
            maps.insert(path_text(s.package.stem()));
            if (s.fit < 1)
                sized.insert(common_name(s.model) + " at " +
                             std::to_string(std::max(1l, std::lround(s.fit * 100))) + "% of its size");
        }
        const auto list = [](const std::set<std::string> &from) {
            std::string out;
            for (const auto &v : from)
                out += (out.empty() ? "" : ", ") + v;
            return out;
        };
        Annotation a;
        a.id = next_annotation_id(next.annotations);
        a.target = group.ids.front();
        a.position = found.species[group.species.front()].high * .5;
        for (const auto &entity : next.entities)
            if (entity.id == a.target)
                a.position = entity.origin();
        a.text = kind + ": " + place + "\n" + std::to_string(group.species.size()) +
                 (group.species.size() == 1 ? " model: " : " models: ") + list(names) + ".\nFrom " + list(maps) + "." +
                 (sized.empty() ? "" : "\nSized to fit: " + list(sized) + ".");
        next.annotations.push_back(std::move(a));
    }
    if (!e.apply_document(std::move(next), error))
        return fail();
    // Assets of packages that are not open are shown from their own package.
    std::set<fs::path> open;
    if (const auto packages = map_assets_packages())
        for (const auto &package : *packages)
            open.insert(package.path);
    std::set<std::size_t> shown;
    for (const auto &[_, i] : r.plants)
        if (shown.insert(i).second && !open.count(found.species[i].package))
            map_assets_request_model_from(found.species[i].package, found.species[i].model);
    const auto show = [&](const std::optional<Ground> &g) {
        if (g && !open.count(g->package))
            map_assets_request_material_from(g->package, g->material);
    };
    for (const auto &g : found.beds)
        show(g);
    show(found.path), show(found.water);
    rsr::load_trace("reference terrarium: " + std::to_string(shown.size()) + " species, " +
                    std::to_string(r.plants.size()) + " plants and creatures, " + std::to_string(r.unplaced.size()) +
                    " without room");
    r.made = true;
    return true;
}
} // namespace

std::vector<ReferenceExhibit> reference_terrarium_exhibits(std::function<std::string()> wall_material)
{
    auto &r = run();
    r = {};
    const auto &p = profile();
    ReferenceExhibit x;
    x.name = p.name;
    x.section = p.section;
    x.note = p.note;
    x.width = x.depth = p.size;
    x.ready = ready;
    x.author = [wall = std::move(wall_material)](Editor &e, Vec3 origin, std::string &error) {
        return author(e, origin, wall, error);
    };
    std::vector<ReferenceExhibit> out;
    out.push_back(std::move(x));
    return out;
}

std::vector<std::string> reference_terrarium_check(const Document &document)
{
    std::vector<std::string> out;
    const auto &r = run();
    const auto &p = profile();
    const auto bad = [&](const std::string &why) { out.push_back(p.name + ": " + why); };
    if (!p.error.empty())
        bad(p.error);
    if (!r.made || !r.search)
    {
        bad("was not made");
        return out;
    }
    const auto &found = *r.search;
    const auto l = layout();
    for (const auto &model : r.unplaced)
        bad(model + " found no place");
    const auto listed = [](const std::vector<std::string> &from) {
        std::string text;
        for (const auto &v : from)
            text += (text.empty() ? "" : ", ") + v;
        return text;
    };
    if (!found.incomplete.empty())
        bad(std::to_string(found.incomplete.size()) + " of " + std::to_string(found.matched) +
            " models could not be used: " + listed(found.incomplete));
    // Every species stands inside the walls, with the model it was given.
    std::set<std::size_t> placed;
    std::map<std::size_t, std::size_t> kinds;
    std::size_t lost = r.plants.size(), outside = 0, wrong = 0;
    const Vec3 low = r.origin, high = r.origin + Vec3{p.size, p.size, 0};
    for (const auto &e : document.entities)
        if (const auto at = r.plants.find(e.id); at != r.plants.end())
        {
            --lost;
            const auto &s = found.species[at->second];
            const auto o = e.origin();
            wrong += e.property("model") != s.model;
            outside += o.x < low.x || o.y < low.y || o.x > high.x || o.y > high.y;
            if (placed.insert(at->second).second)
                ++kinds[s.kind];
        }
    if (lost)
        bad(std::to_string(lost) + " plants are gone");
    if (wrong)
        bad(std::to_string(wrong) + " plants have another model");
    if (outside)
        bad(std::to_string(outside) + " plants stand outside the walls");
    if (placed.size() + r.unplaced.size() < found.species.size())
        bad(std::to_string(found.species.size() - placed.size()) + " species are missing");
    for (std::size_t i = 0; i < p.kinds.size(); ++i)
        // A kind the installed game has no model of is not grown. Models of it that cannot be used are told above.
        if (!kinds.count(i) && std::any_of(found.species.begin(), found.species.end(),
                                           [&](const auto &s) { return s.kind == i; }))
            bad("no model of " + p.kinds[i].name);
    // The ground: hills, and a material of its own for every bed.
    const TerrainMesh *soil = nullptr;
    for (const auto &t : document.terrains)
        if (t.id == r.soil)
            soil = &t;
    if (!soil)
        bad("the ground is gone");
    else
    {
        // What grows on the ground touches it with its whole base. Written positions keep 1/32 of a unit at least.
        const auto land = land_of(*soil);
        std::vector<std::string> floating;
        for (const auto &e : document.entities)
            if (const auto at = r.plants.find(e.id); at != r.plants.end())
            {
                const auto &s = found.species[at->second];
                if (s.place != Place::Ground && s.place != Place::Water)
                    continue;
                Vec3 angles;
                std::istringstream turn(e.property("angles"));
                turn >> angles.x >> angles.y >> angles.z;
                double scale = 1;
                if (std::istringstream in(e.property("modelscale")); !(in >> scale) || !(scale > 0))
                    scale = 1;
                const auto gap = prop_gap(s.footprint, land, scale, e.origin(), angles, 90);
                if (!gap || *gap > 1. / 32)
                    floating.push_back(s.model + " at " + e.property("origin") + (gap ? " by " + std::to_string(*gap) : " with no ground below"));
            }
        if (!floating.empty())
            bad(std::to_string(floating.size()) + " plants float over the ground: " + listed(floating));
        const auto [lowest, highest] =
            std::minmax_element(soil->vertices.begin(), soil->vertices.end(),
                                [](const auto &a, const auto &b) { return a.position.z < b.position.z; });
        if (!(highest->position.z - lowest->position.z > p.path_height))
            bad("the ground has no hills");
        std::set<std::uint32_t> used;
        for (const auto &t : soil->triangles)
            used.insert(t.material);
        if (used.size() != soil->materials.size())
            bad("a ground material is not used");
    }
    for (std::size_t i = 0; i < p.beds.size(); ++i)
        if (i >= found.beds.size() || !found.beds[i])
            bad("no ground material for " + p.beds[i].name);
    if (l.pool_bed >= 0 && !found.water)
        bad("no water material for the pool");
    const auto exists = [&](ObjectId id) {
        for (const auto &e : document.entities)
            if (e.id == id || std::any_of(e.brushes.begin(), e.brushes.end(), [&](const Brush &b) { return b.id == id; }))
                return true;
        return false;
    };
    if (found.water && l.pool_bed >= 0 && !exists(r.water))
        bad("the water is gone");
    if (const auto gone = std::count_if(r.walls.begin(), r.walls.end(), [&](ObjectId id) { return !exists(id); }))
        bad(std::to_string(gone) + " walls or beams are gone");
    return out;
}
} // namespace rsr::map
