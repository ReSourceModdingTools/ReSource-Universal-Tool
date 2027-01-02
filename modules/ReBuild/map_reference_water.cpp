// Water section of the reference map (see the header).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "map_reference_water.hpp"
#include "map_reference_exhibits.hpp"

#include "foundation/rb_entity_schema_s3.hpp"
#include "foundation/map_parallel.hpp"
#include "engine/map_asset_preview.hpp"
#include "formats/map_audio_entities.hpp"
#include "formats/map_authoring_tools.hpp"
#include "foundation/map_data_profile.hpp"
#include "foundation/map_material_binding.hpp"
#include "formats/map_material_roles.hpp"
#include "formats/map_terrain.hpp"
#include "foundation/map_vpk_source.hpp"
#include "modules/ReBuild/map_stair_ramp.hpp"
#include "modules/ReBuild/map_water_document.hpp"
#include "formats/material.hpp"
#include "formats/model_metadata.hpp"
#include "formats/rpak.hpp"

#include <string_view>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <mutex>
#include <numbers>
#include <set>
#include <sstream>
#include <stdexcept>
#include <thread>

namespace rsr::map
{
namespace
{
namespace fs = std::filesystem;
struct Pool
{
    double length{}, surface{}, depth{};
    double floor() const { return surface - depth; }
};
struct Prop
{
    std::string model, solid;
    std::size_t count{};
    double shallow{}, deep{}, least{1}, most{1}, spacing{1}, lift{};
    bool floats{};
};
struct Effect
{
    std::string name;
    bool falls{};
    std::size_t count{1};
    double lift{};
};
struct Sound
{
    std::vector<std::string> events;
    bool falls{};
};
struct Kind
{
    std::string name, note, fall, foam;
    std::vector<std::string> water, bed;
    double width{}, bank{}, crest{}, inner{}, outer{};
    std::vector<Pool> pools; // near side first
    std::vector<Prop> props;
    std::vector<Effect> effects;
    std::vector<Sound> sounds;
};
struct Profile
{
    std::string error, section, shared;
    std::vector<std::string> maps;
    double cell{}, lip{}, wall{}, rim{}, step{}, tread{};
    std::vector<Kind> kinds;
};
std::string text(const rapidjson::Value &o, const char *key)
{
    return o.IsObject() && o.HasMember(key) && o[key].IsString() ? std::string(o[key].GetString()) : std::string{};
}
double number(const rapidjson::Value &o, const char *key, double fallback = 0)
{
    return o.IsObject() && o.HasMember(key) && o[key].IsNumber() ? o[key].GetDouble() : fallback;
}
template <class Read> void rows(const rapidjson::Value &o, const char *key, Read &&read)
{
    if (o.IsObject() && o.HasMember(key) && o[key].IsArray())
        for (const auto &v : o[key].GetArray())
            read(v);
}
std::pair<double, double> range(const rapidjson::Value &o, const char *key)
{
    if (!o.HasMember(key) || !o[key].IsArray() || o[key].Size() != 2 || !o[key][0].IsNumber() || !o[key][1].IsNumber() ||
        o[key][0].GetDouble() > o[key][1].GetDouble())
        throw std::runtime_error(std::string("reference-water.json: a model needs \"") + key + "\" as [from, to]");
    return {o[key][0].GetDouble(), o[key][1].GetDouble()};
}
const Profile &profile()
{
    static const Profile loaded = [] {
        Profile p;
        try
        {
            rapidjson::Document d;
            if (!data_profile::load("rebuild/reference-water.json", "resource-reference-water-v1", d))
                throw std::runtime_error("foundation/profiles/rebuild/reference-water.json is missing or has another schema");
            p.section = text(d, "section");
            p.shared = text(d, "shared_packages");
            p.maps = data_profile::strings(d, "maps");
            p.cell = number(d, "cell");
            p.lip = number(d, "lip");
            if (d.HasMember("basin"))
            {
                const auto &b = d["basin"];
                p.wall = number(b, "wall"), p.rim = number(b, "rim");
                p.step = number(b, "step"), p.tread = number(b, "tread");
            }
            if (!(p.cell > p.lip && p.lip > 0 && p.wall > 0 && p.rim > 0 && p.step > 0 && p.tread > 0))
                throw std::runtime_error("reference-water.json: cell, lip and every basin size must be above 0, and lip below cell");
            rows(d, "types", [&](const rapidjson::Value &t) {
                Kind k;
                k.name = text(t, "name"), k.note = text(t, "note");
                k.fall = text(t, "fall"), k.foam = text(t, "foam");
                k.water = data_profile::strings(t, "water"), k.bed = data_profile::strings(t, "bed");
                k.width = number(t, "width"), k.bank = number(t, "bank"), k.crest = number(t, "crest");
                k.inner = number(t, "inner_slope"), k.outer = number(t, "outer_slope");
                rows(t, "pools", [&](const rapidjson::Value &v) {
                    k.pools.push_back({number(v, "length"), number(v, "surface"), number(v, "depth")});
                });
                rows(t, "models", [&](const rapidjson::Value &v) {
                    Prop m;
                    m.model = text(v, "model");
                    m.solid = std::to_string(int(number(v, "solid")));
                    m.count = std::size_t(std::max(0., number(v, "count")));
                    std::tie(m.shallow, m.deep) = range(v, "water");
                    std::tie(m.least, m.most) = range(v, "scale");
                    m.spacing = number(v, "spacing", 1);
                    m.lift = number(v, "lift");
                    m.floats = v.HasMember("float") && v["float"].IsBool() && v["float"].GetBool();
                    if (m.model.empty() || m.least <= 0)
                        throw std::runtime_error("reference-water.json: a model needs a name and a scale above 0");
                    k.props.push_back(std::move(m));
                });
                rows(t, "effects", [&](const rapidjson::Value &v) {
                    k.effects.push_back({text(v, "effect"), text(v, "at") == "falls",
                                         std::size_t(std::max(1., number(v, "count", 1))), number(v, "lift")});
                });
                rows(t, "sounds", [&](const rapidjson::Value &v) {
                    k.sounds.push_back({data_profile::strings(v, "events"), text(v, "at") == "falls"});
                });
                bool good = !k.name.empty() && !k.water.empty() && !k.bed.empty() && !k.pools.empty() && k.width > 0 &&
                            k.bank > 0 && k.crest > 0 && k.inner > 0 && k.outer > 0;
                for (std::size_t i = 0; i < k.pools.size(); ++i)
                    good &= k.pools[i].length > 0 && k.pools[i].depth > p.lip && k.pools[i].floor() > 0 &&
                            (!i || k.pools[i].surface - p.lip > k.pools[i - 1].surface);
                if (!good)
                    throw std::runtime_error("reference-water.json: \"" + k.name +
                                             "\" needs materials, sizes above 0 and pools that rise from near to far");
                p.kinds.push_back(std::move(k));
            });
            if (p.section.empty() || p.kinds.empty())
                throw std::runtime_error("reference-water.json has no section or no types");
        }
        catch (const std::exception &e)
        {
            p.error = e.what();
        }
        return p;
    }();
    return loaded;
}

// ---------------------------------------------------------------- shape: 1 height field per exhibit
struct Shape
{
    const Kind &kind;
    double cell{}, lip{};
    double side{}, near_side{}, far_side{}; // width of the outer slopes
    double width{}, depth{};
    std::vector<double> starts; // y where each pool begins
    std::size_t columns{}, lines{};
    std::vector<double> line_y; // y of each line of points: even, but the one before a drop stands at its foot
    std::vector<double> heights;

    explicit Shape(const Kind &k, double grid, double edge) : kind(k), cell(grid), lip(edge)
    {
        const auto whole = [&](double v) { return std::ceil(v / cell) * cell; };
        const auto slope = [&](const Pool &p) { return whole((p.surface + k.bank) * k.outer); };
        side = slope(k.pools.back());
        near_side = slope(k.pools.front());
        far_side = side;
        columns = std::size_t(std::ceil((2 * (side + k.crest + k.bank * k.inner) + k.width) / cell));
        width = double(columns) * cell;
        double y = near_side + whole(k.crest);
        for (const auto &p : k.pools)
            starts.push_back(y), y += whole(p.length);
        lines = std::size_t(std::ceil((y + k.crest + far_side) / cell));
        depth = double(lines) * cell;
        for (std::size_t row = 0; row <= lines; ++row)
            line_y.push_back(double(row) * cell);
        for (std::size_t i = 1; i < starts.size(); ++i)
            line_y[std::size_t(std::lround(starts[i] / cell)) - 1] = starts[i] - lip;
        for (const double line : line_y)
            for (std::size_t column = 0; column <= columns; ++column)
                heights.push_back(shaped(double(column) * cell, line));
    }
    std::size_t pool_at(double y) const
    {
        const auto next = std::upper_bound(starts.begin(), starts.end(), y);
        return next == starts.begin() ? 0 : std::size_t(next - starts.begin()) - 1;
    }
    // Distance to the outside of the shore's crest: below 0 on the outer slope.
    double inside(double x, double y) const
    {
        return std::min({std::min(x, width - x) - side, y - near_side, depth - y - far_side});
    }
    double shaped(double x, double y) const
    {
        const auto i = pool_at(y);
        const auto &p = kind.pools[i];
        const double rim = p.surface + kind.bank;
        double outer = std::min(x, width - x) / side;
        if (i == 0)
            outer = std::min(outer, y / near_side);
        if (i + 1 == kind.pools.size())
            outer = std::min(outer, (depth - y) / far_side);
        if (outer < 1)
            return rim * std::max(outer, 0.);
        double floor = p.floor();
        if (i > 0) // the edge the pool spills over, then down to its floor
            floor = std::max(floor, p.surface - lip - std::max(0., y - starts[i] - cell) / kind.inner);
        double in = std::min(x, width - x) - side;
        if (i == 0)
            in = std::min(in, y - near_side);
        if (i + 1 == kind.pools.size())
            in = std::min(in, depth - y - far_side);
        return std::max(floor, rim - std::max(0., in - kind.crest) / kind.inner);
    }
    double height(double x, double y) const // as the mesh has it
    {
        const double u = std::clamp(x / cell, 0., double(columns)), v = std::clamp(y, 0., depth);
        const auto c = std::min(std::size_t(u), columns - 1);
        const auto r = std::min(std::size_t(std::upper_bound(line_y.begin(), line_y.end(), v) - line_y.begin()) - 1,
                                lines - 1);
        const double a = u - double(c), b = (v - line_y[r]) / (line_y[r + 1] - line_y[r]);
        const auto at = [&](std::size_t i, std::size_t j) { return heights[j * (columns + 1) + i]; };
        return (at(c, r) * (1 - a) + at(c + 1, r) * a) * (1 - b) + (at(c, r + 1) * (1 - a) + at(c + 1, r + 1) * a) * b;
    }
    // The volume ends inside the bank, where the ground is already above the surface.
    CompileBounds water(std::size_t i) const
    {
        const double into = kind.crest + kind.bank * kind.inner / 2;
        const auto &p = kind.pools[i];
        return {{side + into, i ? starts[i] : near_side + into, p.floor()},
                {width - side - into, i + 1 < starts.size() ? starts[i + 1] : depth - far_side - into, p.surface}};
    }
    TerrainMesh mesh(Vec3 origin, const std::string &material, unsigned texels_x, unsigned texels_y) const
    {
        auto m = make_flat_terrain_grid(std::uint32_t(columns), std::uint32_t(lines), cell, material);
        const auto &uv = m.uv_projection.emplace();
        for (auto &v : m.vertices)
        {
            const double x = v.position.x;
            const auto row = std::min(std::size_t(std::lround(v.position.y / cell)), lines);
            const auto column = std::min(std::size_t(std::lround(x / cell)), columns);
            v.position = {origin.x + x, origin.y + line_y[row],
                          origin.z + heights[row * (columns + 1) + column]};
            v.uv = {v.position.x / (texels_x * uv.scale_u), -v.position.y / (texels_y * uv.scale_v)};
        }
        fit_terrain_grid_diagonals(m);
        return m;
    }
};

// ---------------------------------------------------------------- assets, read in the background
struct Asset3d
{
    std::string name;
    Vec3 low{}, high{};
};
struct Ground
{
    std::string name;
    unsigned width{}, height{};
};
struct Found
{
    std::map<std::string, std::string> water; // wanted -> asset
    std::map<std::string, Ground> ground;
    std::map<std::string, Asset3d> models;
    std::map<std::string, fs::path> source; // asset -> package
    std::string trouble;
};
struct Search
{
    fs::path game;
    std::mutex mutex;
    Found found;
    std::atomic_bool done{};
    rsr::map::StopWorker worker; // last: joined before what it uses goes
};
struct Wanted
{
    std::set<std::string> water, ground, models;
};
Wanted wanted()
{
    Wanted w;
    for (const auto &k : profile().kinds)
    {
        w.water.insert(k.water.begin(), k.water.end());
        w.ground.insert(k.bed.begin(), k.bed.end());
        for (const auto &m : k.props)
            w.models.insert(rsr::lower(m.model));
        for (const auto &m : {k.fall, k.foam})
            if (!m.empty())
                w.models.insert(rsr::lower(m));
    }
    return w;
}
void read_package(const fs::path &path, std::span<const Package> packages, const Wanted &want, Found &f)
{
    const auto &own = packages.front();
    const auto waters = map_water_materials_in(path, packages);
    for (const auto &name : waters)
        if (const auto key = rsr::lower(world_material_name(name)); want.water.contains(key))
            if (f.water.try_emplace(key, name).second)
                f.source.try_emplace(name, path);
    for (const auto &a : own.assets)
        try
        {
            if (a.type == "matl")
            {
                const auto key = rsr::lower(world_material_name(a.name));
                if (!want.ground.contains(key) || f.ground.contains(key) || key == rsr::lower(a.name))
                    continue; // an unpacked name is not a world material asset
                const auto info = material_preview_info(packages, own, a);
                const bool blended =
                    !info.render_states.empty() && ((info.render_states.front().blend_states[0] >> 1) & 1);
                if (blended || !material_draws_alone(info) || !info.width || !info.height)
                    continue;
                f.ground[key] = {a.name, info.width, info.height};
                f.source.try_emplace(a.name, path);
            }
            else if (a.type == "mdl_")
            {
                const auto key = rsr::lower(a.name);
                if (!want.models.contains(key) || f.models.contains(key))
                    continue;
                const auto m = model_metadata(own, a);
                f.models[key] = {a.name,
                                 {m.hull_min[0], m.hull_min[1], m.hull_min[2]},
                                 {m.hull_max[0], m.hull_max[1], m.hull_max[2]}};
                f.source.try_emplace(a.name, path);
            }
        }
        catch (const std::exception &e)
        {
            f.trouble = a.name + ": " + e.what();
        }
}
void run(std::stop_token stop, Search &s)
{
    Found f;
    try
    {
        const auto &p = profile();
        const auto want = wanted();
        const auto folder = s.game / "paks" / "Win64";
        const auto opened = ReferencePackages::shared();
        std::vector<Package> shared; // shaders and textures the map packages refer to
        std::error_code listing;
        for (const auto &entry : fs::directory_iterator(folder, listing))
            if (!p.shared.empty() && entry.path().extension() == ".rpak" &&
                rsr::lower(path_text(entry.path().stem())).starts_with(p.shared))
                try
                {
                    shared.push_back(opened->open(entry.path())->front());
                }
                catch (const std::exception &e)
                {
                    f.trouble = e.what();
                }
        auto maps = p.maps;
        for (const auto &v : list_retail_apex_maps_at(s.game, f.trouble))
            if (std::find(maps.begin(), maps.end(), v.map) == maps.end())
                maps.push_back(v.map);
        for (const auto &map : maps)
        {
            if (stop.stop_requested())
                return;
            if (f.water.size() == want.water.size() && f.ground.size() == want.ground.size() &&
                f.models.size() == want.models.size())
                break;
            const auto path = folder / (map + ".rpak");
            std::error_code ec;
            if (!fs::is_regular_file(path, ec))
                continue;
            try
            {
                std::vector<Package> packages{opened->open(path)->front()};
                packages.insert(packages.end(), shared.begin(), shared.end());
                read_package(path, packages, want, f);
            }
            catch (const std::exception &e)
            {
                f.trouble = e.what();
            }
        }
    }
    catch (const std::exception &e)
    {
        f.trouble = e.what();
    }
    {
        std::lock_guard lock(s.mutex);
        s.found = std::move(f);
    }
    s.done = true;
}
std::unique_ptr<Search> &running()
{
    static std::unique_ptr<Search> search;
    return search;
}
bool search_ready()
{
    auto &s = running();
    if (const auto game = environment_game_folder(); !s || s->game != game)
    {
        s = std::make_unique<Search>();
        s->game = game;
        s->worker = rsr::map::StopWorker([&state = *s](std::stop_token stop) { run(std::move(stop), state); });
    }
    return s->done;
}

// ---------------------------------------------------------------- authoring
// A literal costs nothing while the check passes; a string is read only after the check has filled it.
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(std::string(why));
}
void need(bool good, const std::string &why)
{
    if (!good)
        throw std::runtime_error(std::string(why));
}
std::string words(Vec3 v)
{
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << v.x << ' ' << v.y << ' ' << v.z;
    return o.str();
}
std::string words(double v)
{
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << v;
    return o.str();
}
double halton(std::size_t index, unsigned base)
{
    double out = 0, part = 1;
    for (; index; index /= base)
        part /= base, out += part * double(index % base);
    return out;
}
struct Build
{
    Editor &editor;
    const Kind &kind;
    const Found &found;
    Vec3 origin;
    Shape shape;
    std::string error;

    const Asset3d &model(const std::string &name) const
    {
        const auto it = found.models.find(rsr::lower(name));
        need(it != found.models.end(), "no installed map package holds the model " + name +
                                           (found.trouble.empty() ? "" : " (" + found.trouble + ")"));
        return it->second;
    }
    void prop(const std::string &name, Vec3 at, double yaw, double scale, const std::string &solid)
    {
        const std::string cls{rb_class_of_kind_s3("static_prop")};
        const auto id = editor.add_point_entity(cls, origin + at);
        need(id != 0, "the editor refused a static prop");
        for (const auto &[k, v] : rb_class_placement_keys_s3(cls))
            editor.set_entity_property(id, std::string(k), std::string(v));
        editor.set_entity_property(id, "model", name);
        editor.set_entity_property(id, "angles", words(Vec3{0, yaw, 0}));
        editor.set_entity_property(id, "modelscale", words(scale));
        editor.set_entity_property(id, "solid", solid);
    }
    // A model that flows away from its origin, turned so that it flows to the near side: `scale` and the width it
    // then has across the flow come from its own hull.
    struct Flow
    {
        double yaw{}, across{}, shift{};
    };
    static Flow flow_of(const Asset3d &m)
    {
        const double x = (m.low.x + m.high.x) / 2, y = (m.low.y + m.high.y) / 2;
        if (std::abs(x) > std::abs(y))
            return {x < 0 ? 90. : -90., m.high.y - m.low.y, x < 0 ? -y : y};
        return {y < 0 ? 0. : 180., m.high.x - m.low.x, y < 0 ? x : -x};
    }
    void water()
    {
        std::string material;
        for (const auto &name : kind.water)
            if (const auto it = found.water.find(name); it != found.water.end())
            {
                material = it->second;
                break;
            }
        need(!material.empty(), "no installed map package holds the water material " + kind.water.front() +
                                    (found.trouble.empty() ? "" : " (" + found.trouble + ")"));
        Document next = editor.document();
        for (std::size_t i = 0; i < kind.pools.size(); ++i)
        {
            auto b = shape.water(i);
            b.minimum = b.minimum + origin, b.maximum = b.maximum + origin;
            ObjectId id{};
            need(make_water_volume(next, b, material, id, error), error);
        }
        need(editor.apply_document(std::move(next), error), error);
    }
    void ground()
    {
        for (const auto &name : kind.bed)
            if (const auto it = found.ground.find(name); it != found.ground.end())
            {
                const auto &g = it->second;
                need(editor.add_terrain(shape.mesh(origin, g.name, g.width, g.height), error) != 0, error);
                return;
            }
        need(false, "no installed map package holds the ground material " + kind.bed.front() +
                        (found.trouble.empty() ? "" : " (" + found.trouble + ")"));
    }
    void falls()
    {
        for (std::size_t i = 1; i < kind.pools.size(); ++i)
        {
            const auto b = shape.water(i);
            const double drop = kind.pools[i].surface - kind.pools[i - 1].surface;
            const double middle = (b.minimum.x + b.maximum.x) / 2;
            const double open = kind.width;
            if (!kind.fall.empty())
            {
                const auto &m = model(kind.fall);
                const auto flow = flow_of(m);
                need(m.low.z < 0 && flow.across > 0, "the model " + m.name + " does not fall from its origin");
                const double scale = drop / -m.low.z, wide = flow.across * scale;
                const auto count = std::size_t(std::max(1., std::round(open / wide)));
                for (std::size_t n = 0; n < count; ++n)
                    prop(m.name,
                         {middle + open * ((double(n) + .5) / double(count) - .5) - flow.shift * scale, shape.starts[i],
                          kind.pools[i].surface},
                         flow.yaw, scale, "0");
            }
            if (!kind.foam.empty())
            {
                const auto &m = model(kind.foam);
                const auto flow = flow_of(m);
                need(flow.across > 0, "the model " + m.name + " has no width");
                const double scale = open / flow.across;
                prop(m.name,
                     {middle - flow.shift * scale, shape.starts[i] - shape.cell / 2, kind.pools[i - 1].surface + 1},
                     flow.yaw, scale, "0");
            }
        }
    }
    void props()
    {
        struct Taken
        {
            double x, y, radius;
            bool solid;
        };
        std::vector<Taken> taken;
        std::size_t seed = 0;
        for (const auto &p : kind.props)
        {
            const auto &m = model(p.model);
            const double reach = std::hypot(std::max(std::abs(m.low.x), std::abs(m.high.x)),
                                            std::max(std::abs(m.low.y), std::abs(m.high.y)));
            const auto first = taken.size();
            // As many tries as the ground has places for the model at half its own size.
            const auto tries = p.count + std::size_t(shape.width * shape.depth /
                                                     std::max(1., reach * reach * p.least * p.least / 4)) * 4;
            for (std::size_t n = 0, made = 0; n < tries && made < p.count; ++n)
            {
                ++seed;
                const double x = halton(seed, 2) * shape.width, y = halton(seed, 3) * shape.depth;
                const double scale = p.least + (p.most - p.least) * halton(seed, 5), yaw = 360 * halton(seed, 7);
                const double radius = reach * scale * p.spacing;
                if (shape.inside(x, y) < 0)
                    continue;
                const auto i = shape.pool_at(y);
                const double surface = kind.pools[i].surface, ground = shape.height(x, y), deep = surface - ground;
                if (deep < p.shallow || deep > p.deep)
                    continue;
                if (p.floats)
                {
                    const auto b = shape.water(i);
                    if (y - reach * scale < b.minimum.y || y + reach * scale > b.maximum.y)
                        continue;
                }
                const bool solid = p.solid != "0";
                bool free = true;
                for (std::size_t t = 0; t < taken.size() && free; ++t)
                    if (t >= first || (solid && taken[t].solid))
                        free = std::hypot(taken[t].x - x, taken[t].y - y) >= radius + taken[t].radius;
                if (!free)
                    continue;
                taken.push_back({x, y, radius, solid});
                prop(m.name, {x, y, p.floats ? surface + p.lift : ground + p.lift}, yaw, scale, p.solid);
                ++made;
            }
            need(taken.size() > first, "no place in the exhibit fits the model " + m.name);
        }
    }
    // Evenly spread spots: across the foot of every drop, or along the middle of the water.
    std::vector<Vec3> spots(bool at_falls, std::size_t count, double lift) const
    {
        std::vector<Vec3> out;
        const auto first = shape.water(0), last = shape.water(kind.pools.size() - 1);
        const double middle = (first.minimum.x + first.maximum.x) / 2;
        for (std::size_t n = 0; n < count; ++n)
        {
            const double part = (double(n) + .5) / double(count);
            if (!at_falls)
            {
                const double y = first.minimum.y + (last.maximum.y - first.minimum.y) * part;
                out.push_back({middle, y, kind.pools[shape.pool_at(y)].surface + lift});
            }
            else
                for (std::size_t i = 1; i < kind.pools.size(); ++i)
                    out.push_back({middle + kind.width * (part - .5), shape.starts[i] - shape.cell,
                                   kind.pools[i - 1].surface + lift});
        }
        return out;
    }
    void effects()
    {
        for (const auto &x : kind.effects)
            for (const auto &at : spots(x.falls, x.count, x.lift))
            {
                ParticlePlacementOptions options;
                options.effect_name = x.name;
                ObjectId id{};
                need(place_particle(editor, origin + at, options, id, error), error);
            }
    }
    void sounds()
    {
        const auto *spec = audio_role_class(AudioRole::Emitter);
        need(spec && !spec->event_keys.empty(), "audio-entities.json has no class for the role emitter");
        for (const auto &s : kind.sounds)
        {
            const auto places = spots(s.falls, s.events.size(), 0);
            for (std::size_t n = 0; n < places.size(); ++n)
            {
                // At falls the spots come drop by drop for each event, so neighbours differ.
                const auto &event = s.events[s.falls ? n / (kind.pools.size() - 1) : n];
                auto d = default_audio_entity(spec->classname, origin + places[n]);
                for (const auto key : spec->event_keys)
                {
                    const auto it = std::find_if(d.properties.begin(), d.properties.end(),
                                                 [&](const auto &kv) { return kv.first == key; });
                    if (it != d.properties.end())
                        it->second = event;
                    else
                        d.properties.emplace_back(std::string(key), event);
                }
                ObjectId id{};
                need(place_audio_entity(editor, d, id, error), error);
            }
        }
    }
    // Assets of packages that are not open need a preview request against their own package.
    void previews() const
    {
        std::set<fs::path> open;
        if (const auto packages = map_assets_packages())
            for (const auto &p : *packages)
                open.insert(p.path);
        const auto ask = [&](const std::string &asset, bool is_model) {
            if (const auto it = found.source.find(asset); it != found.source.end() && !open.contains(it->second))
                is_model ? map_assets_request_model_from(it->second, asset)
                         : map_assets_request_material_from(it->second, asset);
        };
        for (const auto &name : kind.water)
            if (const auto it = found.water.find(name); it != found.water.end())
                ask(it->second, false);
        for (const auto &name : kind.bed)
            if (const auto it = found.ground.find(name); it != found.ground.end())
                ask(it->second.name, false);
        for (const auto &m : kind.props)
            ask(model(m.model).name, true);
        for (const auto &name : {kind.fall, kind.foam})
            if (!name.empty())
                ask(model(name).name, true);
    }
};
std::map<std::string, std::string> &outcomes() // exhibit -> why it failed, empty when it was made
{
    static std::map<std::string, std::string> o;
    return o;
}
bool author(Editor &editor, const Kind &kind, Vec3 origin, std::string &error)
{
    const auto before = editor.document();
    try
    {
        Found found;
        {
            auto &s = running();
            need(s && s->done, "the water of the game was not searched");
            std::lock_guard lock(s->mutex);
            found = s->found;
        }
        const auto &p = profile();
        Build b{editor, kind, found, origin, Shape(kind, p.cell, p.lip), {}};
        b.ground();
        b.water();
        b.falls();
        b.props();
        b.effects();
        b.sounds();
        b.previews();
        outcomes()[kind.name].clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        if (error.empty())
            error = "the editor gave no reason";
    }
    outcomes()[kind.name] = error;
    std::string ignored;
    editor.apply_document(before, ignored);
    return false;
}

// ---------------------------------------------------------------- check
// Height of everything that can hold water at a spot: ground, brushes, and other water.
struct Holders
{
    struct Box
    {
        ObjectId water{};
        Vec3 low, high;
    };
    std::vector<Box> boxes, ground; // `ground`: 1 per terrain of the document, in order
    const Document &document;
    explicit Holders(const Document &d, const std::vector<WaterVolumeInput> &volumes) : document(d)
    {
        for (const auto &v : volumes)
            boxes.push_back({v.object, v.bounds.minimum, v.bounds.maximum});
        for (const auto &e : d.entities)
            if (e.property("classname") == "worldspawn")
                for (const auto &b : e.brushes)
                {
                    std::vector<FacePolygon> polys;
                    std::string error;
                    if (!polygons(b, polys, error))
                        continue;
                    Box box{0, {1e300, 1e300, 1e300}, {-1e300, -1e300, -1e300}};
                    for (const auto &p : polys)
                        for (const auto &v : p.vertices)
                        {
                            box.low = {std::min(box.low.x, v.x), std::min(box.low.y, v.y), std::min(box.low.z, v.z)};
                            box.high = {std::max(box.high.x, v.x), std::max(box.high.y, v.y),
                                        std::max(box.high.z, v.z)};
                        }
                    boxes.push_back(box);
                }
        for (const auto &t : d.terrains)
        {
            Box box{0, {1e300, 1e300, 1e300}, {-1e300, -1e300, -1e300}};
            for (const auto &v : t.vertices)
            {
                box.low.x = std::min(box.low.x, v.position.x), box.low.y = std::min(box.low.y, v.position.y);
                box.high.x = std::max(box.high.x, v.position.x), box.high.y = std::max(box.high.y, v.position.y);
            }
            ground.push_back(box);
        }
    }
    double top(double x, double y, ObjectId not_this) const
    {
        double best = -1e300;
        for (const auto &b : boxes)
            if ((!b.water || b.water != not_this) && x >= b.low.x && x <= b.high.x && y >= b.low.y && y <= b.high.y)
                best = std::max(best, b.high.z);
        for (std::size_t i = 0; i < document.terrains.size(); ++i)
        {
            const auto &t = document.terrains[i];
            const auto &area_of = ground[i];
            if (t.kind == TerrainMeshKind::Decal || x < area_of.low.x || x > area_of.high.x || y < area_of.low.y ||
                y > area_of.high.y)
                continue;
            for (const auto &tri : t.triangles)
            {
                const auto &a = t.vertices[tri.indices[0]].position, &b = t.vertices[tri.indices[1]].position,
                           &c = t.vertices[tri.indices[2]].position;
                if (x < std::min({a.x, b.x, c.x}) || x > std::max({a.x, b.x, c.x}) || y < std::min({a.y, b.y, c.y}) ||
                    y > std::max({a.y, b.y, c.y}))
                    continue;
                const double area = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
                if (area == 0)
                    continue;
                const double v = ((x - a.x) * (c.y - a.y) - (c.x - a.x) * (y - a.y)) / area;
                const double w = ((b.x - a.x) * (y - a.y) - (x - a.x) * (b.y - a.y)) / area;
                if (v < -1e-9 || w < -1e-9 || v + w > 1 + 1e-9)
                    continue;
                best = std::max(best, a.z + v * (b.z - a.z) + w * (c.z - a.z));
            }
        }
        return best;
    }
};
} // namespace
bool reference_water_basin(Editor &editor, CompileBounds cell, double depth, const std::string &water_material,
                           const std::string &wall_material, std::string &error)
{
    const auto before = editor.document();
    try
    {
        const auto &p = profile();
        need(p.error.empty(), p.error);
        const Vec3 lo = cell.minimum;
        const double top = depth + p.rim;
        const auto count = std::size_t(std::ceil(top / p.step)); // the last step is the rim itself
        const double rise = top / double(count), stairs = double(count - 1) * p.tread;
        const double front = lo.y + stairs, inner = front + p.wall;
        const Vec3 hi{cell.maximum.x, cell.maximum.y, lo.z + top};
        need(depth > 0 && hi.x - lo.x > 2 * p.wall && hi.y - p.wall > inner + stairs,
             "the ground of the pool is too small for its walls and stairs");
        const auto material = wall_material.empty() ? Face{}.material : wall_material;
        const auto box = [&](Vec3 a, Vec3 b) {
            need(editor.add_box(a, b, material) != 0, "the editor refused a wall of the pool");
            return CompileBounds{a, b};
        };
        // The front wall is the last step of the stairs outside and of those inside.
        const auto rim = box({lo.x, front, lo.z}, {hi.x, inner, hi.z});
        std::vector<CompileBounds> outside{rim}, inside{rim};
        box({lo.x, hi.y - p.wall, lo.z}, hi);
        box({lo.x, inner, lo.z}, {lo.x + p.wall, hi.y - p.wall, hi.z});
        box({hi.x - p.wall, inner, lo.z}, {hi.x, hi.y - p.wall, hi.z});
        for (std::size_t n = 1; n < count; ++n)
        {
            const double height = lo.z + rise * double(n), away = double(count - n) * p.tread;
            outside.push_back(box({lo.x, front - away, lo.z}, {hi.x, front - away + p.tread, height}));
            inside.push_back(
                box({lo.x + p.wall, inner + away - p.tread, lo.z}, {hi.x - p.wall, inner + away, height}));
        }
        Document next = editor.document();
        const auto world = std::find_if(next.entities.begin(), next.entities.end(),
                                        [](const Entity &e) { return e.property("classname") == "worldspawn"; });
        need(world != next.entities.end(), "the map has no worldspawn");
        for (const auto *flight : {&outside, &inside})
            for (auto &ramp : stair_ramps(*flight))
            {
                ramp.id = next.next_id++;
                world->brushes.push_back(std::move(ramp));
            }
        ObjectId id{};
        need(make_water_volume(next,
                               {{lo.x + p.wall, inner, lo.z}, {hi.x - p.wall, hi.y - p.wall, lo.z + depth}},
                               water_material, id, error),
             error);
        need(editor.apply_document(std::move(next), error), error);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
    }
    std::string ignored;
    editor.apply_document(before, ignored);
    return false;
}
std::vector<ReferenceExhibit> reference_water_exhibits()
{
    const auto &p = profile();
    if (!p.error.empty())
        throw std::runtime_error(p.error);
    outcomes().clear();
    std::vector<ReferenceExhibit> out;
    for (const auto &kind : p.kinds)
    {
        const Shape shape(kind, p.cell, p.lip);
        ReferenceExhibit x;
        x.name = kind.name;
        x.section = p.section;
        x.note = kind.note;
        x.width = shape.width;
        x.depth = shape.depth;
        x.ready = search_ready;
        x.author = [&kind](Editor &editor, Vec3 origin, std::string &error) {
            return author(editor, kind, origin, error);
        };
        out.push_back(std::move(x));
    }
    return out;
}
std::vector<std::string> reference_water_check(const Document &document)
{
    const auto &p = profile();
    if (!p.error.empty())
        return {p.error};
    std::vector<std::string> faults;
    for (const auto &k : p.kinds)
    {
        const auto it = outcomes().find(k.name);
        if (it == outcomes().end())
            faults.push_back(k.name + ": never authored");
        else if (!it->second.empty())
            faults.push_back(k.name + ": " + it->second);
    }
    WaterDocumentInput water;
    std::string error;
    if (!collect_water_volumes(document, water, error))
    {
        faults.push_back("water volumes: " + error);
        return faults;
    }
    const Holders holders(document, water.volumes);
    for (const auto &v : water.volumes)
    {
        const auto &a = v.bounds.minimum, &b = v.bounds.maximum;
        const auto held = [&](double x, double y) { return holders.top(x, y, v.object) >= b.z - p.lip - .01; };
        std::size_t open = 0, spots = 0;
        const auto side = [&](Vec3 from, Vec3 to) {
            const double length = std::hypot(to.x - from.x, to.y - from.y);
            const auto count = std::size_t(std::ceil(length / p.cell));
            for (std::size_t n = 0; n < count; ++n)
            {
                const double at = (double(n) + .5) / double(count);
                ++spots;
                open += !held(from.x + (to.x - from.x) * at, from.y + (to.y - from.y) * at);
            }
        };
        side(a, {b.x, a.y, 0});
        side({a.x, b.y, 0}, b);
        side(a, {a.x, b.y, 0});
        side({b.x, a.y, 0}, b);
        if (open)
            faults.push_back("water volume " + std::to_string(v.object) + ": " + std::to_string(open) + " of " +
                             std::to_string(spots) + " spots along its sides stand free");
    }
    return faults;
}
} // namespace rsr::map
