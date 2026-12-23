#include "map_reference_exhibits.hpp"
#include "formats/map_material_tiling.hpp"
#include "map_reference_world.hpp"
#include "foundation/load_trace.hpp"
#include "map_editor_internal.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include "formats/map_annotations.hpp"
#include "engine/map_asset_preview.hpp"
#include "formats/map_authoring_tools.hpp"
#include "modules/ReBuild/map_brush_primitives.hpp"
#include "foundation/map_data_profile.hpp"
#include "modules/ReBuild/map_face_surface.hpp"
#include "modules/ReBuild/map_light_mask.hpp"
#include "engine/map_graphics_device.hpp"
#include "formats/map_material_audit.hpp"
#include "foundation/map_material_binding.hpp"
#include "formats/map_material_names.hpp"
#include "formats/map_material_roles.hpp"
#include "modules/ReBuild/map_prop_scatter.hpp"
#include "modules/ReBuild/map_terrain_hydraulic.hpp"
#include "formats/map_terrain_material_paint.hpp"
#include "modules/ReBuild/map_terrain_stitch.hpp"
#include "foundation/map_vpk_source.hpp"
#include "formats/material.hpp"
#include "engine/model_material.hpp"
#include "formats/model_metadata.hpp"
#include "formats/model_preview.hpp"
#include "formats/rpak.hpp"
#include "engine/ui_thumbnails.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <thread>
#include <tuple>

namespace rsr::map
{
namespace
{
namespace fs = std::filesystem;
namespace presets = map_editor_detail::brush_presets;
constexpr double grid = 16; // terrain cell of every patch, a power of 2 like the editor grid
constexpr double ramp = 64; // width of the sloped rim that joins a patch to the floor
constexpr double plateau = 128; // height of a patch above the floor, so tools can also dig

// ---------------------------------------------------------------- profile
struct ModelRule
{
    std::string name, folder;
    std::vector<std::string> any, none;
    std::size_t count = 1;
    double size = 0; // side of the exhibit
    bool varied = false; // `count` different plants (1 model of each) from as many maps as that takes
    bool operator()(const std::string &model) const
    {
        const auto has = [&](const std::string &term) { return model.find(term) != std::string::npos; };
        return model.starts_with(folder) && std::any_of(any.begin(), any.end(), has) &&
               std::none_of(none.begin(), none.end(), has);
    }
};
struct Profile
{
    std::vector<std::string> maps, structure, layers, gloss, walls, grounds;
    std::string shared, building_folder, base, floor, crown;
    std::size_t layer_count = 0;
    double contrast = 0; // CIELAB distance at which 1 surface stands out from another
    double wall_cell = 16; // size of 1 square of the sculpted wall
    int floors = 0;
    double building_size = 0;
    ModelRule grass;
    std::vector<std::string> trees; // models, lower case, in the order they stand
    std::vector<Vec3> crowns;       // width and depth of each: the layout is made before the models are read
    std::vector<ModelRule> litter, meadows; // dropped at random; painted on ground
    std::string error;
};
std::string text(const rapidjson::Value &o, const char *key)
{
    return o.IsObject() && o.HasMember(key) && o[key].IsString() ? std::string(o[key].GetString()) : std::string{};
}
double number(const rapidjson::Value &o, const char *key)
{
    return o.IsObject() && o.HasMember(key) && o[key].IsNumber() ? o[key].GetDouble() : 0;
}
ModelRule rule(const rapidjson::Value &o)
{
    return {text(o, "name"),
            text(o, "folder"),
            data_profile::strings(o, "any"),
            data_profile::strings(o, "none"),
            std::size_t(std::max(1., number(o, "count"))),
            number(o, "size"),
            o.IsObject() && o.HasMember("varied") && o["varied"].IsBool() && o["varied"].GetBool()};
}
const Profile &profile()
{
    static const Profile loaded = [] {
        Profile p;
        rapidjson::Document d;
        if (!data_profile::load("rebuild/reference-world.json", "resource-reference-world-v1", d) ||
            !d.HasMember("materials") || !d.HasMember("building") || !d.HasMember("grass") || !d.HasMember("trees") ||
            !d.HasMember("litter") || !d["litter"].IsArray())
        {
            p.error = "foundation/profiles/rebuild/reference-world.json is missing or incomplete";
            return p;
        }
        p.maps = data_profile::strings(d, "maps");
        p.shared = text(d, "shared_packages");
        const auto &m = d["materials"];
        p.structure = data_profile::strings(m, "structure");
        p.layers = data_profile::strings(m, "layers");
        p.gloss = data_profile::strings(m, "gloss");
        p.walls = data_profile::strings(m, "walls");
        p.grounds = data_profile::strings(m, "grounds");
        p.layer_count = std::clamp<std::size_t>(std::size_t(number(m, "layer_count")), 2,
                                                std::tuple_size_v<decltype(TerrainVertex::material_weights)>);
        p.contrast = number(m, "contrast");
        if (!(p.contrast > 0))
            p.error = "foundation/profiles/rebuild/reference-world.json: materials needs a contrast above 0";
        if (d.HasMember("sculpted_wall") && number(d["sculpted_wall"], "cell") > 0)
            p.wall_cell = number(d["sculpted_wall"], "cell");
        const auto &b = d["building"];
        p.building_folder = text(b, "folder");
        p.base = text(b, "base");
        p.floor = text(b, "floor");
        p.crown = text(b, "crown");
        p.floors = std::max(1, int(number(b, "floors")));
        p.building_size = number(b, "size");
        p.grass = rule(d["grass"]);
        for (const auto &v : d["trees"]["models"].GetArray())
        {
            p.trees.push_back(rsr::lower(text(v, "model")));
            p.crowns.push_back({number(v, "width"), number(v, "depth"), 0});
        }
        if (p.trees.empty() || std::any_of(p.crowns.begin(), p.crowns.end(), [](const Vec3 &c) { return !(c.x > 0 && c.y > 0); }))
            p.error = "foundation/profiles/rebuild/reference-world.json: trees needs models with a width and depth";
        for (const auto &v : d["litter"].GetArray())
            p.litter.push_back(rule(v));
        if (d.HasMember("meadows") && d["meadows"].IsArray())
            for (const auto &v : d["meadows"].GetArray())
                p.meadows.push_back(rule(v));
        return p;
    }();
    return loaded;
}

// ---------------------------------------------------------------- asset search
struct Model
{
    std::string name;
    Vec3 low{}, high{};
    std::shared_ptr<const PropFootprint> footprint{}; // of the plants and litter: what of them stands on the ground
    double radius() const // farthest hull corner from the origin, seen from above: safe at every yaw
    {
        return std::hypot(std::max(std::abs(low.x), std::abs(high.x)), std::max(std::abs(low.y), std::abs(high.y)));
    }
};
struct Surface
{
    std::string name, prop;
    unsigned width = 0, height = 0; // mapping size in texels
    bool blend = false;             // holds 2 surfaces of its own
    std::optional<Vec3> lab{};      // CIELAB mean of the colour texture; the named walls have it
};
struct Found
{
    std::vector<Surface> structure, layers; // at most 1 per surface property, in profile order
    std::vector<Surface> walls, grounds;    // the named ones of the profile that exist and repeat, in its order
    std::vector<Model> building;            // base, floor, crown
    std::vector<Model> grass, trees;
    std::map<std::string, std::vector<Model>> litter; // litter and meadows, by rule name
    std::vector<std::pair<double, Surface>> gloss;    // dullest, middle, shiniest; mean 0..1
    std::optional<std::pair<double, Surface>> fence;  // stops this share of the light, 0..1
    std::map<std::string, fs::path> source;           // every asset picked, with its package
    std::string error, material_error;
    std::string tree_error;  // why an installed tree cannot be shown
    std::string fence_error; // why no fence was found, when reading the materials failed
};
struct Search
{
    std::mutex mutex;
    Found found;
    fs::path game;
    std::atomic_bool assets{}, materials{}; // stage 1: names, sizes and properties; stage 2: decoded materials
    std::atomic_bool trees{}; // the trees of the profile are looked up, after stage 2
    std::jthread worker, tree_worker;
};
Search &search()
{
    static Search s;
    return s;
}
bool surfaces_done(const Found &f)
{
    return !f.structure.empty() && f.layers.size() >= profile().layer_count;
}
bool models_done(const Found &f)
{
    const auto &p = profile();
    return !f.building.empty() && f.grass.size() >= p.grass.count &&
           std::all_of(p.litter.begin(), p.litter.end(), [&](const ModelRule &r) {
               const auto it = f.litter.find(r.name);
               return it != f.litter.end() && !it->second.empty();
           }) &&
           std::all_of(p.meadows.begin(), p.meadows.end(), [&](const ModelRule &r) {
               const auto it = f.litter.find(r.name);
               return it != f.litter.end() && it->second.size() >= (r.varied ? r.count : 1);
           });
}
struct Candidate
{
    const Asset *asset;
    Surface surface;
    std::uint64_t color{}; // colour texture
};
// Opaque, single layer world materials that draw by themselves (no pass of another material), sorted by name.
std::vector<Candidate> world_materials(std::span<const Package> own, std::stop_token stop)
{
    const auto &names = map_material_names();
    const std::string suffix = rsr::lower(names.world_suffix() + names.packed);
    std::vector<Candidate> out;
    std::set<std::uint64_t> passes;
    const auto water = map_water_materials_in(own.front().path, own);
    for (const auto &a : own.front().assets)
    {
        if (stop.stop_requested())
            return {};
        if (a.type != "matl")
            continue;
        try
        {
            const auto info = material_preview_info(own, own.front(), a);
            for (const auto pass : info.pass_materials)
                if (pass && pass != a.guid)
                    passes.insert(pass);
            const bool blended = !info.render_states.empty() && ((info.render_states.front().blend_states[0] >> 1) & 1);
            if (blended || !material_draws_alone(info) || !info.width || !info.height ||
                !rsr::lower(a.name).ends_with(suffix) ||
                world_material_editor_only(world_material_name(a.name)) || std::find(water.begin(), water.end(), a.name) != water.end())
                continue;
            out.push_back({&a,
                           {a.name, rsr::lower(info.surface_prop), info.width, info.height, !info.surface_prop2.empty()},
                           info.textures.empty() ? 0 : info.textures.front()});
        }
        catch (const std::exception &)
        {
        }
    }
    std::erase_if(out, [&](const Candidate &c) { return passes.count(c.asset->guid) > 0; });
    std::sort(out.begin(), out.end(),
              [](const Candidate &a, const Candidate &b) { return a.surface.name < b.surface.name; });
    return out;
}
// Whether the colour texture of a surface is a plain repeating one, remembered for the run.
struct Tiling
{
    std::span<const Package> packages;
    std::map<std::uint64_t, bool> known;
    bool operator()(const Candidate &c)
    {
        auto [it, fresh] = known.try_emplace(c.color);
        if (fresh)
            it->second = texture_tiles(packages, c.color).value_or(false);
        return it->second;
    }
};
// 1 surface per wanted type: the first by name whose image repeats, or the first when none of the type does.
void pick_surfaces(const std::vector<std::string> &props, std::size_t wanted, const std::vector<Candidate> &from,
                   std::vector<Surface> &out, const std::set<std::string> &skip, Tiling &tiles, std::stop_token stop)
{
    for (const auto &prop : props)
    {
        if (out.size() >= wanted)
            return;
        if (std::any_of(out.begin(), out.end(), [&](const Surface &s) { return s.prop == prop; }))
            continue;
        const auto fits = [&](const Candidate &c) {
            return !c.surface.blend && c.surface.prop == prop && !skip.count(c.surface.name);
        };
        auto it = std::find_if(from.begin(), from.end(),
                               [&](const Candidate &c) { return !stop.stop_requested() && fits(c) && tiles(c); });
        if (it == from.end())
            it = std::find_if(from.begin(), from.end(), fits);
        if (it != from.end())
            out.push_back(it->surface);
    }
}
std::optional<Vec3> texture_mean(std::span<const Package> packages, std::uint64_t guid);
// CIELAB (D65) of an sRGB colour with parts 0..1: equal distances look equally different.
Vec3 lab_of(Vec3 c)
{
    const auto linear = [](double v) { return v <= .04045 ? v / 12.92 : std::pow((v + .055) / 1.055, 2.4); };
    const auto curve = [](double v) { return v > 216. / 24389 ? std::cbrt(v) : (24389. / 27 * v + 16) / 116; };
    const double r = linear(c.x), g = linear(c.y), b = linear(c.z);
    const double x = curve((.4124 * r + .3576 * g + .1805 * b) / .9505), y = curve(.2126 * r + .7152 * g + .0722 * b),
                 z = curve((.0193 * r + .1192 * g + .9505 * b) / 1.089);
    return {116 * y - 16, 500 * (x - y), 200 * (y - z)};
}
// The named materials (as a map names them: world/walls/x) that `from` holds and whose image repeats. The rest are
// left out, so a player without them gets the ones there are.
void pick_named(const std::vector<std::string> &names, const std::vector<Candidate> &from, std::vector<Surface> &out,
                Tiling &tiles, std::stop_token stop)
{
    for (const auto &name : names)
    {
        if (stop.stop_requested())
            return;
        const auto it = std::find_if(from.begin(), from.end(),
                                     [&](const Candidate &c) { return world_material_name(c.surface.name) == name; });
        if (it != from.end() && tiles(*it) && std::none_of(out.begin(), out.end(), [&](const Surface &s) {
                return s.name == it->surface.name;
            }))
        {
            out.push_back(it->surface);
            if (const auto mean = texture_mean(tiles.packages, it->color))
                out.back().lab = lab_of(*mean);
        }
    }
}
std::vector<Model> models_of(const Package &pkg, std::stop_token stop)
{
    const auto &p = profile();
    std::vector<Model> out;
    for (const auto &a : pkg.assets)
    {
        if (stop.stop_requested())
            return {};
        if (a.type != "mdl_")
            continue;
        const auto name = rsr::lower(a.name);
        if (!(name.starts_with(p.building_folder) || p.grass(name) ||
              std::any_of(p.litter.begin(), p.litter.end(), [&](const ModelRule &r) { return r(name); }) ||
              std::any_of(p.meadows.begin(), p.meadows.end(), [&](const ModelRule &r) { return r(name); })))
            continue;
        try
        {
            const auto m = model_metadata(pkg, a);
            Model model{a.name,
                        {m.hull_min[0], m.hull_min[1], m.hull_min[2]},
                        {m.hull_max[0], m.hull_max[1], m.hull_max[2]}};
            if (model.high.x > model.low.x && model.high.y > model.low.y && model.high.z > model.low.z)
                out.push_back(std::move(model));
        }
        catch (const std::exception &)
        {
        }
    }
    std::sort(out.begin(), out.end(), [](const Model &a, const Model &b) { return a.name < b.name; });
    return out;
}
// A family is the name up to its role term; it needs all 3 roles, each inside the exhibit's footprint.
std::vector<Model> pick_building(const std::vector<Model> &models)
{
    const auto &p = profile();
    std::map<std::string, std::array<const Model *, 3>> families;
    const std::string *roles[] = {&p.base, &p.floor, &p.crown};
    for (const auto &m : models)
    {
        const auto name = rsr::lower(m.name);
        if (!name.starts_with(p.building_folder) || m.high.x - m.low.x > p.building_size ||
            m.high.y - m.low.y > p.building_size)
            continue;
        for (std::size_t i = 0; i < std::size(roles); ++i)
            if (const auto at = name.rfind(*roles[i]); at != std::string::npos)
            {
                auto &slot = families[name.substr(0, at)][i];
                if (!slot)
                    slot = &m;
                break;
            }
    }
    const std::array<const Model *, 3> *best = nullptr;
    double best_area = 0;
    for (const auto &[_, f] : families)
        if (f[0] && f[1] && f[2])
        {
            const double area = (f[0]->high.x - f[0]->low.x) * (f[0]->high.y - f[0]->low.y);
            if (area > best_area)
                best = &f, best_area = area;
        }
    return best ? std::vector<Model>{*(*best)[0], *(*best)[1], *(*best)[2]} : std::vector<Model>{};
}
// Reads the shape of the picked models this package holds.
void measure_footprints(const Package &pkg, std::vector<Model> &models)
{
    for (auto &m : models)
        if (!m.footprint)
            if (const auto a = std::find_if(pkg.assets.begin(), pkg.assets.end(),
                                            [&](const Asset &x) { return x.type == "mdl_" && x.name == m.name; });
                a != pkg.assets.end())
                m.footprint = std::make_shared<const PropFootprint>(prop_footprint(preview_model(pkg, *a)));
}
// The name without its numbers: the same for all variants of 1 plant.
std::string family(const std::string &model)
{
    auto name = rsr::lower(model);
    std::erase_if(name, [](char c) { return c == '_' || (c >= '0' && c <= '9'); });
    return name;
}
void pick_models(const ModelRule &r, const std::vector<Model> &models, std::vector<Model> &out)
{
    if (r.varied)
    {
        std::set<std::string> have;
        for (const auto &m : out)
            have.insert(family(m.name));
        for (const auto &m : models)
            if (out.size() < r.count && r(rsr::lower(m.name)) && m.radius() <= r.size / 4 &&
                have.insert(family(m.name)).second)
                out.push_back(m);
        return;
    }
    if (!out.empty())
        return; // 1 package supplies a whole set, so a map using it depends on 1 package for it
    for (const auto &m : models)
        if (out.size() < r.count && r(rsr::lower(m.name)) && m.radius() <= r.size / 4)
            out.push_back(m);
}
// Mean of a texture's smallest mip, each part 0..1. A gloss texture has 0 (dull) to 1 (mirror) in x.
std::optional<Vec3> texture_mean(std::span<const Package> packages, std::uint64_t guid)
{
    for (const auto &pkg : packages)
        for (const auto &a : pkg.assets)
            if (a.guid == guid && a.type == "txtr")
            {
                const auto result = export_rpak_texture(pkg, a);
                for (const auto &f : result.files)
                {
                    constexpr std::size_t mip_field = 28; // DDS_HEADER.dwMipMapCount after the 4 byte magic
                    if (!rsr::lower(f.path).ends_with(".dds") || f.bytes.size() < 128)
                        continue;
                    std::uint32_t mips = 0;
                    std::memcpy(&mips, f.bytes.data() + mip_field, sizeof mips);
                    ui::ThumbSource source;
                    source.dds = std::make_shared<const std::vector<std::uint8_t>>(f.bytes.begin(), f.bytes.end());
                    const auto image = ui::decode_texture_mip(source, mips ? mips - 1 : 0);
                    Vec3 sum{};
                    for (std::size_t i = 0; i + 3 < image.rgba.size(); i += 4)
                        sum = sum + Vec3{double(image.rgba[i]), double(image.rgba[i + 1]), double(image.rgba[i + 2])};
                    if (image.rgba.size() >= 4)
                        return sum * (1 / (double(image.rgba.size() / 4) * 255));
                }
                return std::nullopt;
            }
    return std::nullopt;
}
// Needs the material decoded: how shiny the surfaces are.
void read_materials(std::span<const Package> packages, const std::vector<Candidate> &surfaces, Found &f,
                    std::stop_token stop)
{
    const auto &p = profile();
    const ui::TextureDecodeSession decoder;
    auto gpu = create_map_hardware_device();
    ModelMaterialLibrary library(packages, gpu.device.Get());
    library.set_preview_profile(64, true);
    const auto &own = packages.front();
    std::vector<std::pair<double, const Candidate *>> measured;
    std::map<std::uint64_t, std::optional<double>> seen;
    for (const auto &c : surfaces)
    {
        if (stop.stop_requested())
            return;
        if (std::find(p.gloss.begin(), p.gloss.end(), c.surface.prop) == p.gloss.end())
            continue;
        try
        {
            const auto b = library.resolve(c.asset->guid);
            constexpr std::size_t gloss_role = 3;
            const auto texture = b.texture_guids[gloss_role];
            if (!b || b.transparent || b.decal || b.alpha_tested || b.prepass || b.additive || !texture)
                continue;
            auto [it, fresh] = seen.try_emplace(texture);
            if (fresh)
                it->second = std::nullopt;
                if (const auto mean = texture_mean(packages, texture))
                    it->second = mean->x;
            if (it->second)
                measured.push_back({*it->second, &c});
        }
        catch (const std::exception &)
        {
        }
    }
    std::stable_sort(measured.begin(), measured.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    if (measured.size() >= 3 && measured.front().first < measured.back().first)
    {
        // The dullest, the middle and the shiniest surface, each the nearest one whose image repeats.
        Tiling tiles{packages, {}};
        std::set<const Candidate *> used;
        const auto nearest = [&](double value) {
            auto order = measured;
            std::stable_sort(order.begin(), order.end(), [&](const auto &a, const auto &b) {
                return std::abs(a.first - value) < std::abs(b.first - value);
            });
            std::erase_if(order, [&](const auto &m) { return used.count(m.second) > 0; });
            const auto at = std::find_if(order.begin(), order.end(), [&](const auto &m) {
                return !stop.stop_requested() && tiles(*m.second);
            });
            const auto &m = at == order.end() ? order.front() : *at;
            used.insert(m.second);
            return std::pair{m.first, m.second->surface};
        };
        const double low = measured.front().first, high = measured.back().first;
        f.gloss = {nearest(low), nearest(high), nearest((low + high) / 2)};
        std::stable_sort(f.gloss.begin(), f.gloss.end(),
                         [](const auto &a, const auto &b) { return a.first < b.first; });
        for (const auto &[_, s] : f.gloss)
            f.source[s.name] = own.path;
    }
}
// The cutout surface that stops nearest to half of the light: both its shadow and its holes show best. A cutout has
// only holes and solid texels; a surface that blends has texels between.
void read_fence(std::span<const Package> own, const std::vector<Candidate> &surfaces, Found &f, std::stop_token stop)
{
    const auto index = loaded_guid_index(own);
    LightMasks masks(own, [&](std::uint64_t guid, std::string_view type) -> LightMasks::Provided {
        const auto refs = index->find(guid);
        const auto chosen = canonical_provider(own, refs);
        if (chosen >= refs.size() || own[refs[chosen].first].assets[refs[chosen].second].type != type)
            return {nullptr, nullptr};
        const auto &package = own[refs[chosen].first];
        return {&package, &package.assets[refs[chosen].second]};
    });
    std::vector<std::uint64_t> guids;
    std::vector<const Candidate *> standing; // a decal needs a surface to lie on
    for (const auto &c : surfaces)
        if (!material_is_decal(material_preview_info(own, own.front(), *c.asset).glue_flags))
        {
            standing.push_back(&c);
            guids.push_back(c.asset->guid);
        }
    std::atomic_bool cancel{};
    const std::stop_callback stopped(stop, [&] { cancel = true; });
    ParallelOptions reading;
    reading.cancel = &cancel;
    masks.read(guids, reading);
    for (const auto *c : standing)
        if (const auto mask = masks.mask(c->asset->guid))
        {
            const double share = mask->levels.back().share.front() / 255.;
            if (share > 0 && share < 1 &&
                std::ranges::all_of(mask->levels.front().share, [](auto v) { return v == 0 || v == 255; }) &&
                (!f.fence || std::abs(share - .5) < std::abs(f.fence->first - .5)))
                f.fence = {share, c->surface};
        }
    if (f.fence)
        f.source[f.fence->second.name] = own.front().path;
}
void run(std::stop_token stop, fs::path game)
{
    auto &s = search();
    Found f;
    const auto publish = [&](std::atomic_bool &flag) {
        {
            std::lock_guard lock(s.mutex);
            s.found = f;
        }
        flag = true;
    };
    std::string trouble;
    try
    {
        const auto &p = profile();
        const auto folder = game / "paks" / "Win64";
        const auto opened = ReferencePackages::shared();
        // Only maps the game itself ships (a map VPK and its package), never mod packages. The profile's maps come
        // first; the others are listed only when those leave something open.
        std::vector<Package> shared; // the game's common packages: shaders and textures the map packages refer to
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
                    trouble = e.what();
                }
        auto maps = p.maps;
        bool listed = false;
        for (std::size_t i = 0;; ++i)
        {
            if (i == maps.size() && !listed)
            {
                listed = true;
                for (const auto &v : list_retail_apex_maps_at(game, trouble))
                    if (std::find(maps.begin(), maps.end(), v.map) == maps.end())
                        maps.push_back(v.map);
            }
            if (stop.stop_requested())
                return;
            if (i >= maps.size() || (surfaces_done(f) && models_done(f) && s.assets && !f.gloss.empty() && f.fence))
                break;
            const auto path = folder / (maps[i] + ".rpak");
            std::error_code ec;
            if (!fs::is_regular_file(path, ec))
                continue;
            std::vector<Package> own;
            try
            {
                own.push_back(opened->open(path)->front());
                own.insert(own.end(), shared.begin(), shared.end());
            }
            catch (const std::exception &e)
            {
                trouble = e.what();
                continue;
            }
            const auto materials = world_materials(own, stop);
            const auto models = models_of(own.front(), stop);
            Tiling tiles{own, {}};
            const auto keep = [&](const auto &list) {
                for (const auto &a : list)
                    f.source.try_emplace(a.name, path);
            };
            pick_named(p.walls, materials, f.walls, tiles, stop);
            pick_named(p.grounds, materials, f.grounds, tiles, stop);
            keep(f.walls);
            keep(f.grounds);
            if (f.structure.empty())
                pick_surfaces(p.structure, 1, materials, f.structure, {}, tiles, stop);
            if (f.layers.size() < p.layer_count)
            {
                // All layers come from 1 package where possible; a later one only fills what is left.
                pick_surfaces(p.layers, p.layer_count, materials, f.layers,
                              f.structure.empty() ? std::set<std::string>{}
                                                  : std::set<std::string>{f.structure.front().name},
                              tiles, stop);
            }
            if (f.building.empty())
                f.building = pick_building(models);
            pick_models(p.grass, models, f.grass);
            for (const auto &r : p.litter)
                pick_models(r, models, f.litter[r.name]);
            for (const auto &r : p.meadows)
                pick_models(r, models, f.litter[r.name]);
            measure_footprints(own.front(), f.grass);
            for (auto &[_, l] : f.litter)
                measure_footprints(own.front(), l);
            keep(f.structure);
            keep(f.layers);
            keep(f.building);
            keep(f.grass);
            for (const auto &[_, l] : f.litter)
                keep(l);
            if (!s.assets && surfaces_done(f) && models_done(f))
                publish(s.assets);
            if (f.gloss.empty())
                try
                {
                    read_materials(own, materials, f, stop);
                }
                catch (const std::exception &e)
                {
                    f.material_error = e.what();
                }
            if (!f.fence)
                try
                {
                    read_fence(own, materials, f, stop);
                }
                catch (const std::exception &e)
                {
                    f.fence_error = e.what();
                }
        }
    }
    catch (const std::exception &e)
    {
        trouble = e.what();
    }
    if (f.source.empty())
        f.error = "No game map package could be read" + (trouble.empty() ? std::string{} : " (" + trouble + ")");
    publish(s.assets);
    publish(s.materials);
}
// The profile's trees that an installed package holds. The index names the packages, so only those are opened; a copy in
// one of the profile's maps goes first, in their order.
void find_trees(std::stop_token stop, fs::path game, std::shared_ptr<const AssetLocator> index)
{
    auto &s = search();
    const auto &p = profile();
    std::vector<Model> trees;
    std::map<std::string, fs::path> source;
    std::string trouble;
    try
    {
        const auto rank = [&](const fs::path &package) {
            return std::find(p.maps.begin(), p.maps.end(), rsr::lower(path_text(package.stem()))) - p.maps.begin();
        };
        std::vector<fs::path> holder(p.trees.size());
        index->each_holder(p.trees, [&](std::size_t at, const fs::path &package, std::string_view,
                                        std::string_view type) {
            if (type == "mdl_" && reference_game_package(package) &&
                (holder[at].empty() || rank(package) < rank(holder[at])))
                holder[at] = package;
        });
        const auto opened = ReferencePackages::shared();
        std::vector<Package> shared;
        std::error_code listing;
        for (const auto &entry : fs::directory_iterator(game / "paks" / "Win64", listing))
            if (!p.shared.empty() && entry.path().extension() == ".rpak" &&
                rsr::lower(path_text(entry.path().stem())).starts_with(p.shared))
                try
                {
                    shared.push_back(opened->open(entry.path())->front());
                }
                catch (const std::exception &e)
                {
                    trouble = e.what();
                }
        auto gpu = create_map_hardware_device();
        for (std::size_t i = 0; i < p.trees.size(); ++i)
        {
            if (stop.stop_requested())
                return;
            if (holder[i].empty())
                continue;
            try
            {
                std::vector<Package> own{opened->open(holder[i])->front()};
                own.insert(own.end(), shared.begin(), shared.end());
                const auto &assets = own.front().assets;
                const auto asset = std::find_if(assets.begin(), assets.end(), [&](const Asset &a) {
                    return a.type == "mdl_" && rsr::lower(a.name) == p.trees[i];
                });
                if (asset == assets.end())
                    throw std::runtime_error("is not in " + path_text(holder[i].filename()));
                // What is drawn: the hull is wider, and the crowns stand close together.
                const auto shape = preview_model(own.front(), *asset);
                Model tree{asset->name, {HUGE_VAL, HUGE_VAL, HUGE_VAL}, {-HUGE_VAL, -HUGE_VAL, -HUGE_VAL}};
                each_shown_vertex(shape, [&](const PreviewVertex &v) {
                    const auto &q = v.position;
                    tree.low = {std::min<double>(tree.low.x, q[0]), std::min<double>(tree.low.y, q[1]), std::min<double>(tree.low.z, q[2])};
                    tree.high = {std::max<double>(tree.high.x, q[0]), std::max<double>(tree.high.y, q[1]), std::max<double>(tree.high.z, q[2])};
                });
                if (!(tree.high.x - tree.low.x <= p.crowns[i].x && tree.high.y - tree.low.y <= p.crowns[i].y))
                    throw std::runtime_error("is wider than its width and depth in reference-world.json");
                ModelMaterialLibrary library(own, gpu.device.Get());
                library.set_preview_profile(64, true);
                const auto &materials = shape.materials;
                if (std::none_of(materials.begin(), materials.end(), [&](const auto &material) {
                        const auto b = library.resolve(material.guid);
                        return b && (b.alpha_tested || b.prepass);
                    }))
                    throw std::runtime_error("has no alpha tested material");
                source[tree.name] = holder[i];
                trees.push_back(std::move(tree));
            }
            catch (const std::exception &e)
            {
                trouble = p.trees[i] + " " + e.what();
                rsr::load_trace("reference map: tree " + trouble);
            }
        }
    }
    catch (const std::exception &e)
    {
        trouble = e.what();
    }
    {
        std::lock_guard lock(s.mutex);
        s.found.trees = std::move(trees);
        s.found.tree_error = std::move(trouble);
        s.found.source.merge(source);
    }
    s.trees = true;
}
void start_search()
{
    auto &s = search();
    const auto game = environment_game_folder();
    if (s.worker.joinable() && s.game == game)
        return;
    if (s.worker.joinable())
    {
        s.worker.request_stop();
        s.worker.join();
    }
    if (s.tree_worker.joinable())
    {
        s.tree_worker.request_stop();
        s.tree_worker.join();
    }
    s.game = game;
    s.found = {};
    s.assets = s.materials = s.trees = false;
    s.worker = std::jthread([game](std::stop_token stop) { run(stop, game); });
}
bool assets_ready()
{
    start_search();
    return search().assets;
}
bool materials_ready()
{
    start_search();
    return search().materials;
}
Found found()
{
    std::lock_guard lock(search().mutex);
    return search().found;
}
bool trees_ready()
{
    if (!materials_ready())
        return false;
    auto &s = search();
    if (s.trees || s.tree_worker.joinable())
        return s.trees;
    std::string why;
    const auto index = installed_asset_index(&why);
    if (index)
        s.tree_worker = std::jthread([game = s.game, index](std::stop_token stop) { find_trees(stop, game, index); });
    else if (!why.empty())
    {
        {
            std::lock_guard lock(s.mutex);
            s.found.tree_error = why;
        }
        s.trees = true;
    }
    return s.trees;
}
// None of the profile's trees is installed, which is no fault.
bool trees_missing()
{
    const auto f = found();
    return f.trees.empty() && f.tree_error.empty();
}

// ---------------------------------------------------------------- authored record, read back by the check
struct Record
{
    bool ok = false, sculpt = false;
    std::string why;
    std::vector<ObjectId> ids;
    std::map<ObjectId, std::vector<TerrainVertex>> before; // sculpted terrain as it was before the tool
};
std::map<std::string, Record> &records()
{
    static std::map<std::string, Record> r;
    return r;
}
std::set<ObjectId> object_ids(const Document &d)
{
    std::set<ObjectId> out;
    for (const auto &e : d.entities)
    {
        out.insert(e.id);
        for (const auto &b : e.brushes)
            out.insert(b.id);
    }
    for (const auto &t : d.terrains)
        out.insert(t.id);
    return out;
}
// Every model and material the listed objects use.
std::set<std::string> assets_used(const Document &d, const std::set<ObjectId> &ids)
{
    std::set<std::string> out;
    for (const auto &e : d.entities)
    {
        if (ids.count(e.id) && !e.property("model").empty() && e.property("model").front() != '*')
            out.insert(e.property("model"));
        for (const auto &b : e.brushes)
            if (ids.count(b.id))
                for (const auto &face : b.faces)
                    out.insert(face.material);
    }
    for (const auto &t : d.terrains)
        if (ids.count(t.id))
        {
            out.insert(t.materials.begin(), t.materials.end());
            out.insert(t.material_layers.begin(), t.material_layers.end());
        }
    return out;
}

// ---------------------------------------------------------------- shared authoring steps
std::string &floor_under() // material of the floor the current exhibit is built on
{
    static thread_local std::string material;
    return material;
}
// Place in the list of the first surface from `index` on that stands out from the floor under the exhibit. When none
// is different enough it is the one that differs most.
std::size_t standing_out(const std::vector<Surface> &list, std::size_t index)
{
    const auto &under = floor_under();
    const auto floor = std::find_if(list.begin(), list.end(), [&](const Surface &s) { return s.name == under; });
    std::size_t best = index % list.size();
    if (under.empty() || floor == list.end())
        return best; // another material than every one of the list
    double most = -1;
    for (std::size_t i = 0; i < list.size(); ++i)
    {
        const auto at = (index + i) % list.size();
        const auto &s = list[at];
        if (s.name == under)
            continue;
        if (!s.lab || !floor->lab)
            return at; // colours that cannot be read: another material has to do
        const auto apart = *s.lab - *floor->lab;
        const double distance = std::sqrt(apart.x * apart.x + apart.y * apart.y + apart.z * apart.z);
        if (distance >= profile().contrast)
            return at;
        if (distance > most)
            most = distance, best = at;
    }
    return best;
}
using Author = std::function<bool(Editor &, Vec3, const Found &, Record &, std::string &)>;
// Every exhibit is built from other materials: the named ones, starting at a different one each time. The surfaces the
// search picked by type stand in when none of the named ones exists.
void vary(Found &f, std::size_t turn)
{
    const auto turned = [turn](std::vector<Surface> v) {
        if (!v.empty())
            std::rotate(v.begin(), v.begin() + std::ptrdiff_t(turn % v.size()), v.end());
        return v;
    };
    if (!f.walls.empty())
    {
        f.structure = f.walls;
        std::rotate(f.structure.begin(), f.structure.begin() + std::ptrdiff_t(standing_out(f.walls, turn)),
                    f.structure.end());
    }
    auto plain = f.grounds;
    std::erase_if(plain, [](const Surface &s) { return s.blend; });
    if (plain.size() >= profile().layer_count)
        f.layers = turned(std::move(plain));
}
std::size_t &exhibits_made() // number of the next exhibit of the list being made
{
    static thread_local std::size_t n = 0;
    return n;
}
ReferenceExhibit exhibit(std::string name, std::string section, std::string note, double width, double depth,
                         Author author, bool needs_materials = false)
{
    ReferenceExhibit x;
    x.name = name;
    x.section = std::move(section);
    x.note = std::move(note);
    x.width = width;
    x.depth = depth;
    x.ready = needs_materials ? materials_ready : assets_ready;
    x.author = [name, author = std::move(author), turn = exhibits_made()++](Editor &e, Vec3 origin, std::string &error) {
        error.clear();
        Record r;
        auto f = found();
        vary(f, turn);
        const auto before = object_ids(e.document());
        try
        {
            if (!f.error.empty())
                error = f.error;
            else
                r.ok = author(e, origin, f, r, error);
        }
        catch (const std::exception &x)
        {
            error = x.what();
            r.ok = false;
        }
        if (!r.ok && error.empty())
            error = "The tool made nothing";
        r.why = r.ok ? std::string{} : error;
        for (const auto id : object_ids(e.document()))
            if (!before.count(id))
                r.ids.push_back(id);
        // Assets of packages that are not open need a preview request against their own package.
        std::set<fs::path> open;
        if (const auto packages = map_assets_packages())
            for (const auto &p : *packages)
                open.insert(p.path);
        for (const auto &asset : assets_used(e.document(), {r.ids.begin(), r.ids.end()}))
            if (const auto it = f.source.find(asset); it != f.source.end() && !open.count(it->second))
                rsr::lower(asset).ends_with(".rmdl") ? map_assets_request_model_from(it->second, asset)
                                                      : map_assets_request_material_from(it->second, asset);
        const bool ok = r.ok;
        records()[name] = std::move(r);
        return ok;
    };
    return x;
}
bool note(Editor &e, ObjectId target, Vec3 at, std::string words, std::string &error)
{
    auto notes = e.document().annotations;
    Annotation a;
    for (const auto &n : notes)
        a.id = std::max(a.id, n.id);
    ++a.id;
    a.target = target;
    a.position = at;
    a.text = std::move(words);
    notes.push_back(std::move(a));
    return e.set_annotations(std::move(notes), error) || error.empty();
}
const Surface *structure(const Found &f, std::string &error)
{
    if (!f.structure.empty())
        return &f.structure.front();
    error = "No opaque world material with a structure surface was found in the game's map packages";
    return nullptr;
}
const Surface *ground(const Found &f, std::string &error)
{
    if (!f.layers.empty())
        return &f.layers.front();
    error = "No opaque world material with a ground surface was found in the game's map packages";
    return nullptr;
}
// Height field on a uniform lattice. `rim` picks the sides that slope down to the floor: west, east, south, north.
TerrainMesh patch(Vec3 at, double width, double depth, const Surface &s, double height = plateau, double cell = grid,
                  std::array<bool, 4> rim = {true, true, true, true})
{
    auto m = make_flat_terrain_grid(std::uint32_t(std::lround(width / cell)), std::uint32_t(std::lround(depth / cell)),
                                    cell, s.name);
    const auto &uv = m.uv_projection.emplace();
    for (auto &v : m.vertices)
    {
        const double x = v.position.x, y = v.position.y;
        double edge = ramp;
        if (rim[0])
            edge = std::min(edge, x);
        if (rim[1])
            edge = std::min(edge, width - x);
        if (rim[2])
            edge = std::min(edge, y);
        if (rim[3])
            edge = std::min(edge, depth - y);
        v.position = {at.x + x, at.y + y, at.z + height * std::clamp(edge / ramp, 0., 1.)};
        v.uv = {v.position.x / (s.width * uv.scale_u), -v.position.y / (s.height * uv.scale_v)};
    }
    fit_terrain_grid_diagonals(m);
    return m;
}
const TerrainMesh *terrain(const Editor &e, ObjectId id)
{
    for (const auto &t : e.document().terrains)
        if (t.id == id)
            return &t;
    return nullptr;
}
bool moved(const std::vector<TerrainVertex> &a, const std::vector<TerrainVertex> &b)
{
    if (a.size() != b.size())
        return true;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (a[i].position.x != b[i].position.x || a[i].position.y != b[i].position.y ||
            a[i].position.z != b[i].position.z)
            return true;
    return false;
}
// The brush held still for `time` seconds, as the editor applies it: 1 dab of the default length after another.
template <class Dab> bool hold(double time, Dab &&dab)
{
    const double step = TerrainBrushOptions{}.seconds;
    for (double left = time; left > 1e-9; left -= step)
        if (!dab(std::min(step, left)))
            return false;
    return true;
}
bool sculpt(Editor &e, ObjectId id, TerrainBrushOptions o, double time, std::string &error)
{
    return hold(time, [&](double seconds) {
        o.seconds = seconds;
        error.clear();
        return e.terrain_brush(id, o, error) || error.empty();
    });
}
std::vector<TerrainVertex> scratch(const TerrainMesh &mesh, TerrainBrushOptions o, double time)
{
    TerrainSurface s;
    std::string error;
    if (!s.reset(mesh, error))
        return mesh.vertices;
    hold(time, [&](double seconds) {
        TerrainEdit edit;
        o.seconds = seconds;
        return s.brush(o, edit, error);
    });
    return s.mesh().vertices;
}
void remember(const Editor &e, ObjectId id, Record &r)
{
    r.sculpt = true;
    if (const auto *t = terrain(e, id))
        r.before[id] = t->vertices;
}
bool roughen(Editor &e, ObjectId id, Vec3 centre, double radius, std::string &error)
{
    TerrainBrushOptions o;
    o.mode = TerrainBrushMode::Noise;
    o.center = {centre.x, centre.y, centre.z};
    o.radius = radius;
    o.noise_scale = ramp;
    o.shape = TerrainBrushShape::Square;
    o.projected_xy = true;
    return sculpt(e, id, o, 1, error);
}
ObjectId place(Editor &e, const std::string &cls, Vec3 at)
{
    const auto id = e.add_point_entity(cls, at);
    if (id)
        for (const auto &[k, v] : rb_class_placement_keys_s3(cls))
            e.set_entity_property(id, std::string(k), std::string(v));
    return id;
}
bool face_towards(const Editor &e, ObjectId brush, Vec3 direction, std::size_t &face, std::string &error)
{
    for (const auto &ent : e.document().entities)
        for (const auto &b : ent.brushes)
        {
            if (b.id != brush)
                continue;
            std::vector<FacePolygon> faces;
            if (!polygons(b, faces, error))
                return false;
            double best = -HUGE_VAL;
            for (const auto &f : faces)
            {
                double low = HUGE_VAL; // the face whose every point lies farthest along the direction
                for (const auto v : f.vertices)
                    low = std::min(low, dot(v, direction));
                if (!f.vertices.empty() && low > best)
                    best = low, face = f.face_index;
            }
            return best > -HUGE_VAL;
        }
    error = "The base brush is missing";
    return false;
}

// ---------------------------------------------------------------- brushes
presets::Assets preset_assets(const Found &f)
{
    presets::Assets a;
    a.model = [f](const std::string &name) {
        presets::Resolved r;
        for (const auto &m : f.building)
            if (m.name == name)
                return r = {presets::Resolved::Ready, {}, m.low, m.high};
        r.why = "not found in the game's map packages";
        return r;
    };
    a.material = [f](const std::string &name) {
        presets::Resolved r;
        for (const auto &s : f.structure)
            if (s.name == name)
                return r = {presets::Resolved::Ready, {}, {}, {double(s.width), double(s.height), 0}};
        r.why = "not found in the game's map packages";
        return r;
    };
    return a;
}
bool insert_preset(Editor &e, presets::Panel &p, Vec3 origin, double width, double depth, const Surface &s,
                   const Found &f, std::string &error)
{
    const auto assets = preset_assets(f);
    if (!presets::generate(p, s.name, &assets))
    {
        error = p.error;
        return false;
    }
    const auto &g = p.preview;
    if (g.high.x - g.low.x > width || g.high.y - g.low.y > depth)
    {
        error = "The template came out larger than its exhibit";
        return false;
    }
    p.origin = {origin.x + width / 2 - (g.low.x + g.high.x) / 2, origin.y + depth / 2 - (g.low.y + g.high.y) / 2,
                origin.z - g.low.z};
    return presets::insert(e, p, error);
}
void add_templates(std::vector<ReferenceExhibit> &out)
{
    const auto &p = profile();
    for (std::size_t k = 0; k < std::size(presets::names); ++k)
    {
        const auto kind = presets::Kind(k);
        const std::string name = presets::names[k];
        const std::string how = "Made with Place > Presets > " + name +
                                ". Set the size in the panel, then click where it should stand.";
        if (kind == presets::Building)
        {
            out.push_back(exhibit(
                "Building from game models", "brushes",
                "A tower stacked from World's Edge building models: 1 base, " + std::to_string(p.floors) +
                    " floors and 1 crown.\nMade with Place > Presets > " + name +
                    ". Pick a model for each tier and set how often the middle tier repeats.",
                p.building_size, p.building_size,
                [size = p.building_size, floors = p.floors](Editor &e, Vec3 at, const Found &f, Record &,
                                                            std::string &error) {
                    const auto *s = structure(f, error);
                    if (!s)
                        return false;
                    if (f.building.size() != 3)
                    {
                        error = "No building model family with a base, a floor and a crown that fits was found";
                        return false;
                    }
                    presets::Panel panel;
                    panel.options = presets::defaults(presets::Building);
                    auto &tiers = panel.options.building.tiers;
                    tiers.assign(3, {});
                    for (std::size_t i = 0; i < tiers.size(); ++i)
                        tiers[i].asset = f.building[i].name;
                    tiers[1].repeat = floors;
                    return insert_preset(e, panel, at, size, size, *s, f, error);
                }));
            const auto o = presets::defaults(kind);
            const double w = o.width + 2. * o.building.ledge, d = o.depth + 2. * o.building.ledge;
            out.push_back(exhibit("Building from brushes", "brushes",
                                  "The same template with brush tiers: solid floors with a ledge between them and a "
                                  "roof cap.\nIn the tier list, switch a tier from model to brushes, then pick the "
                                  "facade, band and roof materials.",
                                  w, d,
                                  [w, d, floors = p.floors](Editor &e, Vec3 at, const Found &f, Record &,
                                                            std::string &error) {
                                      const auto *s = structure(f, error);
                                      if (!s)
                                          return false;
                                      presets::Panel panel;
                                      panel.options = presets::defaults(presets::Building);
                                      auto &b = panel.options.building;
                                      presets::Tier tier;
                                      tier.model = false;
                                      tier.repeat = floors;
                                      b.tiers = {tier};
                                      b.roof = b.band;
                                      const auto part = [&](std::size_t i) { return f.structure[i % f.structure.size()].name; };
                                      b.facade = part(0);
                                      b.band_material = part(1);
                                      b.roof_material = part(2);
                                      return insert_preset(e, panel, at, w, d, *s, f, error);
                                  }));
            continue;
        }
        if (kind == presets::Custom)
        {
            const auto o = presets::defaults(presets::Block);
            const double w = o.width * 3., d = o.depth;
            out.push_back(exhibit(
                name, "brushes",
                "Any brushes can become a template. The stepped block on the left was drawn by hand, the one on the "
                "right is the saved copy.\nSelect brushes, open Place > Presets and press Save selection, then place it "
                "like any other preset.",
                w, d, [o](Editor &e, Vec3 at, const Found &f, Record &, std::string &error) {
                    const auto *s = structure(f, error);
                    if (!s)
                        return false;
                    const double w = o.width, d = o.depth, h = o.height / 2.;
                    std::vector<Brush> drawn{
                        make_box(0, at, {at.x + w, at.y + d, at.z + h}, s->name),
                        make_box(0, {at.x + w / 4, at.y + d / 4, at.z + h}, {at.x + w * .75, at.y + d * .75, at.z + 2 * h},
                                 s->name)};
                    std::vector<ObjectId> ids;
                    if (!e.insert_entities(drawn, {}, ids, error) ||
                        !note(e, ids.front(), {at.x + w / 2, at.y + d / 2, at.z + 2 * h},
                              "The original brushes this template was saved from.", error))
                        return false;
                    presets::Panel panel;
                    return presets::capture(panel, drawn, false, error) &&
                           insert_preset(e, panel, {at.x + 2 * w, at.y, at.z}, w, d, *s, f, error);
                }));
            continue;
        }
        presets::Panel measured;
        measured.options = presets::defaults(kind);
        if (!presets::generate(measured, terrain_default_material))
            continue; // the check reports the template as missing
        const double w = measured.preview.high.x - measured.preview.low.x,
                     d = measured.preview.high.y - measured.preview.low.y;
        out.push_back(exhibit(name, "brushes", "The " + name + " template at its default size.\n" + how, w, d,
                              [kind, w, d](Editor &e, Vec3 at, const Found &f, Record &, std::string &error) {
                                  const auto *s = structure(f, error);
                                  presets::Panel panel;
                                  panel.options = presets::defaults(kind);
                                  return s && insert_preset(e, panel, at, w, d, *s, f, error);
                              }));
    }
}
void add_curves(std::vector<ReferenceExhibit> &out)
{
    struct Shape
    {
        const char *name, *note;
        std::vector<BrushPrimitiveOptions> parts;
    };
    BrushPrimitiveOptions wall, arch, cylinder, cone;
    arch.kind = BrushPrimitiveKind::Arch;
    arch.axis = BrushPrimitiveAxis::Y;
    arch.end_angle = 180;
    cylinder.kind = BrushPrimitiveKind::Cylinder;
    cylinder.radius = 96;
    cone = cylinder;
    cone.kind = BrushPrimitiveKind::Cone;
    // 2 quarter turns that share 1 end: the second is centred across the first one's end and sweeps back.
    BrushPrimitiveOptions bend = wall, back = wall;
    back.pivot = {0, 2 * wall.radius - wall.thickness, 0};
    back.start_angle = 180;
    back.end_angle = 270;
    const Shape shapes[] = {
        {"Curved wall",
         "A wall bent along an arc, made of straight pieces.\nPlace > Curved wall. Outer radius sets the size, Start "
         "and End angle how far it turns, Curve segments how smooth it is.",
         {wall}},
        {"S-shaped wall",
         "2 curved walls joined end to end.\nPlace the first with angles 0 to 90, then the second with 180 to 270 and "
         "its centre moved 2 radii minus the thickness.",
         {bend, back}},
        {"Arch",
         "A curved opening.\nPlace > Arch. It is the curved wall turned on its side: the Extrusion axis is Y and the "
         "angles run from 0 to 180.",
         {arch}},
        {"Cylinder", "A round column.\nPlace > Cylinder. More Curve segments make it rounder and cost more faces.",
         {cylinder}},
        {"Cone", "A pointed column.\nPlace > Cone. Raise the top radius above 0 for a cut-off cone.", {cone}}};
    for (const auto &shape : shapes)
    {
        Vec3 low{HUGE_VAL, HUGE_VAL, HUGE_VAL}, high{-HUGE_VAL, -HUGE_VAL, -HUGE_VAL};
        std::string error;
        bool valid = true;
        for (auto o : shape.parts)
        {
            o.snap_pivot = false;
            BrushPrimitiveGeometry g;
            valid &= make_brush_primitive(o, g, error);
            low = {std::min(low.x, g.minimum.x), std::min(low.y, g.minimum.y), std::min(low.z, g.minimum.z)};
            high = {std::max(high.x, g.maximum.x), std::max(high.y, g.maximum.y), std::max(high.z, g.maximum.z)};
        }
        if (!valid)
            continue;
        out.push_back(exhibit(
            shape.name, "brushes", shape.note, high.x - low.x, high.y - low.y,
            [parts = shape.parts, low](Editor &e, Vec3 at, const Found &f, Record &, std::string &error) {
                const auto *s = structure(f, error);
                if (!s)
                    return false;
                for (auto o : parts)
                {
                    o.snap_pivot = false;
                    o.material = s->name;
                    o.pivot = o.pivot + at - low;
                    std::vector<ObjectId> created;
                    if (!apply_brush_primitive(e, o, created, error))
                        return false;
                }
                return true;
            }));
    }
}

// ---------------------------------------------------------------- terrain
constexpr double spot = 128; // brush radius of the sculpting exhibits
std::string sculpt_name(const map_editor_detail::TerrainBrushEntry &b) { return std::string("Sculpt: ") + b.label; }
void add_terrain_tools(std::vector<ReferenceExhibit> &out)
{
    const double margin = ramp + grid, width = 2 * margin + 4 * spot + 2 * ramp, depth = 2 * margin + 2 * spot;
    for (const auto &b : map_editor_detail::terrain_brushes)
        out.push_back(exhibit(
            sculpt_name(b), "terrain",
            std::string(b.tip) +
                "\nThe left spot shows the tool. Where holding invert does something else, the right spot shows that; "
                "the rest is untouched ground.\nTerrain brush > " +
                b.label + ", then drag over a terrain tile.",
            width, depth,
            [mode = b.mode, width, depth, margin](Editor &e, Vec3 at, const Found &f, Record &r, std::string &error) {
                const auto *s = ground(f, error);
                if (!s)
                    return false;
                const auto id = e.add_terrain(patch(at, width, depth, *s), error);
                if (!id)
                    return false;
                TerrainBrushOptions o;
                o.mode = mode;
                o.radius = spot;
                o.center = {at.x + margin + spot, at.y + depth / 2, at.z + plateau};
                o.target_height = at.z + plateau;
                o.terrace_offset = at.z;
                o.projected_xy = true;
                // A tool that only reworks existing relief does nothing on flat ground: give it bumps first.
                if (!moved(terrain(e, id)->vertices, scratch(*terrain(e, id), o, 1)) &&
                    !roughen(e, id, {at.x + width / 2, at.y + depth / 2, at.z + plateau}, width / 2, error))
                    return false;
                remember(e, id, r);
                auto other = o;
                other.center.x = at.x + width - margin - spot;
                other.inverse = true;
                auto same = other;
                same.inverse = false;
                const bool inverts = moved(scratch(*terrain(e, id), other, 1), scratch(*terrain(e, id), same, 1));
                return sculpt(e, id, o, 1, error) && (!inverts || sculpt(e, id, other, 1, error));
            }));
    out.push_back(exhibit(
        "Water erosion", "terrain",
        "Rain is simulated over the bumps in front: water carves channels and drops the soil lower down.\nSelect a "
        "terrain tile, then Terrain > Selected terrain > Erode. The tile must be an even grid. The one behind is the "
        "same ground without it.",
        768, 1024, [](Editor &e, Vec3 at, const Found &f, Record &r, std::string &error) {
            const auto *s = ground(f, error);
            if (!s)
                return false;
            for (const bool eroded : {false, true})
            {
                const Vec3 base{at.x, at.y + (eroded ? 0. : 512.), at.z};
                const auto id = e.add_terrain(patch(base, 768, 512, *s), error);
                if (!id || !roughen(e, id, {base.x + 384, base.y + 256, base.z + plateau}, 384, error))
                    return false;
                if (!note(e, id, {base.x + 384, base.y + 256, base.z + plateau + ramp},
                          eroded ? "After water erosion." : "Before water erosion.", error))
                    return false;
                if (!eroded)
                    continue;
                remember(e, id, r);
                e.select(id);
                HydraulicErosionStats stats;
                if (!erode_selected_terrain_hydraulic(e, {}, stats, error))
                    return false;
            }
            return true;
        }));
    const auto row = [&](std::string name, std::string words, std::vector<TerrainBrushOptions> dabs) {
        const double w = 2 * ramp + double(dabs.size()) * 2 * spot, d = 2 * ramp + 2 * spot;
        out.push_back(exhibit(std::move(name), "terrain", std::move(words), w, d,
                              [dabs, w, d](Editor &e, Vec3 at, const Found &f, Record &r, std::string &error) {
                                  const auto *s = ground(f, error);
                                  const auto id = s ? e.add_terrain(patch(at, w, d, *s, grid), error) : ObjectId{};
                                  if (!id)
                                      return false;
                                  remember(e, id, r);
                                  for (std::size_t i = 0; i < dabs.size(); ++i)
                                  {
                                      auto o = dabs[i];
                                      o.radius = spot;
                                      o.projected_xy = true;
                                      o.center = {at.x + ramp + spot * (2. * double(i) + 1), at.y + d / 2, at.z + grid};
                                      if (!sculpt(e, id, o, 1, error))
                                          return false;
                                  }
                                  return true;
                              }));
    };
    std::vector<TerrainBrushOptions> falloffs, shapes(2);
    for (int i = 0; i <= int(TerrainFalloff::Constant); ++i)
    {
        TerrainBrushOptions o;
        o.falloff = TerrainFalloff(i);
        falloffs.push_back(o);
    }
    shapes[1].shape = TerrainBrushShape::Square;
    row("Brush falloff",
        "The same Raise stroke with every falloff, from left to right: Smooth, Linear, Sharp, Soft, Constant.\nFalloff "
        "sets how the brush fades towards its edge. It is under Advanced in the Terrain panel.",
        falloffs);
    row("Brush shape", "The same Raise stroke with a circle and a square brush.\nPick the shape in the Terrain panel.",
        shapes);
}

// ---------------------------------------------------------------- displacements
void add_displacements(std::vector<ReferenceExhibit> &out)
{
    const auto samples = profile().grounds.size();
    if (samples)
        out.push_back(exhibit(
            "Ground types", "displacements",
            "Sculpted ground in many materials: rock, dirt, sand, mud, snow and more.\nWalk over each piece: the shape "
            "you see should be the shape you stand on, and the footsteps should fit the ground.",
            std::ceil(std::sqrt(double(samples))) * 384, std::ceil(std::sqrt(double(samples))) * 512,
            [columns = std::size_t(std::ceil(std::sqrt(double(samples))))](Editor &e, Vec3 at, const Found &f, Record &, std::string &error) {
                std::size_t made = 0;
                for (const auto &s : f.grounds.empty() ? f.layers : f.grounds)
                {
                    const double x = at.x + double(made % columns) * 384, y = at.y + double(made / columns) * 512;
                    const auto id = e.add_terrain(patch({x, y, at.z}, 384, 512, s), error);
                    if (!id || !roughen(e, id, {x + 192, y + 256, at.z + plateau}, 256, error))
                        return false;
                    auto kind = s.prop;
                    std::replace(kind.begin(), kind.end(), '_', ' ');
                    if (!kind.empty())
                        kind.front() = char(std::toupper(static_cast<unsigned char>(kind.front())));
                    if (!note(e, id, {x + 192, y + 256, at.z + plateau + ramp},
                              kind + " ground, sculpted with the Noise brush. Walk over it and listen to your steps.",
                              error))
                        return false;
                    ++made;
                }
                return made > 0;
            }));
    out.push_back(exhibit(
        "Displaced floor", "displacements",
        "The top face of this brush became a surface with noise.\nSelect a face, choose Displacement surface from face, "
        "set rows, columns and noise. The brush stays below it as collision.",
        512, 512, [](Editor &e, Vec3 at, const Found &f, Record &, std::string &error) {
            const auto *s = ground(f, error);
            if (!s)
                return false;
            const auto brush = e.add_box(at, {at.x + 512, at.y + 512, at.z + 32}, s->name);
            FaceSurfaceOptions o;
            o.columns = o.rows = 32;
            o.noise_amplitude = 24;
            o.normal_offset = o.noise_amplitude; // noise goes both ways: keep the surface outside the brush
            o.material_width = s->width;
            o.material_height = s->height;
            FaceRef face{brush, 0};
            ObjectId created{};
            return brush && face_towards(e, brush, {0, 0, 1}, face.face_index, error) &&
                   apply_face_surface(e, face, o, created, error);
        }));
    out.push_back(exhibit(
        "Sculpted wall", "displacements",
        "Displacements also work on walls. This face was made a surface, then sculpted straight out of the wall and "
        "carved in.\nTurn on Follow surface under Advanced in the Terrain panel, then use any sculpting tool.",
        512, 128, [](Editor &e, Vec3 at, const Found &f, Record &r, std::string &error) {
            const auto *s = structure(f, error);
            if (!s)
                return false;
            // The front face stands behind the room the bulge needs.
            const auto brush = e.add_box({at.x, at.y + 96, at.z}, {at.x + 512, at.y + 128, at.z + 320}, s->name);
            FaceSurfaceOptions o;
            o.columns = unsigned(std::lround(512 / profile().wall_cell));
            o.rows = unsigned(std::lround(320 / profile().wall_cell));
            o.normal_offset = 24; // carving in stays in front of the brush
            o.material_width = s->width;
            o.material_height = s->height;
            FaceRef face{brush, 0};
            ObjectId id{};
            if (!brush || !face_towards(e, brush, {0, -1, 0}, face.face_index, error) ||
                !apply_face_surface(e, face, o, id, error))
                return false;
            remember(e, id, r);
            TerrainBrushOptions b;
            b.displacement_direction = {0, -1, 0};
            b.projected_direction_plane = true;
            b.radius = 112;
            b.center = {at.x + 144, at.y + 72, at.z + 160};
            auto in = b;
            in.center.x = at.x + 368;
            in.inverse = true;
            return sculpt(e, id, b, .75, error) && sculpt(e, id, in, .3, error);
        }));
    out.push_back(exhibit(
        "Refined terrain", "displacements",
        "Both tiles started with the same large cells and got the same noise. The right one was refined first, so it "
        "has more points and shows finer bumps.\nSelect a tile, then Terrain > Selected terrain > Refine.",
        1088, 512, [](Editor &e, Vec3 at, const Found &f, Record &r, std::string &error) {
            const auto *s = ground(f, error);
            if (!s)
                return false;
            for (int side = 0; side < 2; ++side)
            {
                const Vec3 base{at.x + side * 576., at.y, at.z};
                auto mesh = patch(base, 512, 512, *s, plateau, 64);
                if (side)
                    for (int pass = 0; pass < 2; ++pass)
                    {
                        TerrainMesh fine;
                        if (!refine_terrain(mesh, fine, error))
                            return false;
                        mesh = std::move(fine);
                    }
                const auto id = e.add_terrain(std::move(mesh), error);
                if (!id)
                    return false;
                remember(e, id, r);
                if (!roughen(e, id, {base.x + 256, base.y + 256, base.z + plateau}, 256, error) ||
                    !note(e, id, {base.x + 256, base.y + 256, base.z + plateau + ramp},
                          side ? "Refined 2 times before adding noise." : "Not refined.", error))
                    return false;
            }
            return true;
        }));
    out.push_back(exhibit(
        "Thickened terrain", "displacements",
        "A terrain sheet has no underside. This one was given 32 units of thickness, so it can hang in the air as a "
        "ledge or a cave roof.\nSelect a tile, set Thickness, then Terrain > Selected terrain > Thicken.",
        512, 512, [](Editor &e, Vec3 at, const Found &f, Record &, std::string &error) {
            const auto *s = ground(f, error);
            if (!s)
                return false;
            const auto id =
                e.add_terrain(patch({at.x, at.y, at.z + 2 * plateau}, 512, 512, *s, ramp), error);
            if (!id || !roughen(e, id, {at.x + 256, at.y + 256, at.z + 2 * plateau + ramp}, 256 - ramp, error))
                return false;
            TerrainMesh thick;
            TerrainThickenStats stats;
            return thicken_terrain(*terrain(e, id), 32, thick, stats, error) && e.replace_terrain(std::move(thick), error);
        }));
    out.push_back(exhibit(
        "Stitched tiles", "displacements",
        "2 tiles with different cell sizes, joined so that no gap opens between them, then raised across the seam."
        "\nSelect both tiles, turn on Match density when their cells differ, then Terrain > Stitch tiles > Stitch.",
        1024, 512, [](Editor &e, Vec3 at, const Found &f, Record &r, std::string &error) {
            const auto *s = ground(f, error);
            if (!s)
                return false;
            const auto left = e.add_terrain(patch(at, 512, 512, *s, plateau, 2 * grid, {true, false, true, true}), error);
            const auto right = left ? e.add_terrain(patch({at.x + 512, at.y, at.z}, 512, 512, *s, plateau, grid,
                                                          {false, true, true, true}),
                                                    error)
                                    : ObjectId{};
            const ObjectId both[] = {left, right};
            if (!left || !right || !e.select_many(both, error))
                return false;
            TerrainStitchOptions o;
            o.resample_boundaries = true;
            TerrainStitchStats stats;
            if (!stitch_selected_terrain(e, o, stats, error))
            {
                if (error.empty())
                    error = "The tiles were already joined";
                return false;
            }
            TerrainBrushOptions b;
            b.center = {at.x + 512, at.y + 256, at.z + plateau};
            b.radius = 160;
            b.projected_xy = true;
            for (const auto id : both)
            {
                remember(e, id, r);
                if (!sculpt(e, id, b, 1, error) ||
                    !note(e, id, {at.x + (id == left ? 256 : 768), at.y + 256, at.z + plateau},
                          id == left ? "Tile with 32 unit cells." : "Tile with 16 unit cells.", error))
                    return false;
            }
            return true;
        }));
}

// ---------------------------------------------------------------- blend painting
bool paint(Editor &e, ObjectId id, TerrainMaterialPaintOptions o, double time, std::string &error)
{
    return hold(time, [&](double seconds) {
        o.seconds = seconds;
        error.clear();
        return e.terrain_material_brush(id, o, error) || error.empty();
    });
}
ObjectId blend_patch(Editor &e, Vec3 at, double width, double depth, const Found &f, std::size_t count,
                     std::string &error)
{
    if (f.layers.size() < count)
    {
        error = "Only " + std::to_string(f.layers.size()) + " of " + std::to_string(count) +
                " different ground materials were found in the game's map packages";
        return 0;
    }
    const auto id = e.add_terrain(patch(at, width, depth, f.layers.front(), grid), error);
    std::vector<std::string> names;
    for (std::size_t i = 0; i < count; ++i)
        names.push_back(f.layers[i].name);
    if (id && !e.set_terrain_material_layers(id, names, error) && !error.empty())
        return 0;
    return id;
}
bool painted(const Editor &e, ObjectId id, const std::vector<TerrainVertex> &before, std::string &error)
{
    const auto *t = terrain(e, id);
    if (t && !std::equal(t->vertices.begin(), t->vertices.end(), before.begin(), before.end(),
                         [](const TerrainVertex &a, const TerrainVertex &b) {
                             return a.material_weights == b.material_weights;
                         }))
        return true;
    error = "The paint tool changed nothing";
    return false;
}
void add_blend(std::vector<ReferenceExhibit> &out)
{
    const double width = 512, depth = 512;
    for (const auto &m : terrain_material_paint_modes)
        out.push_back(exhibit(
            std::string("Blend: ") + m.label, "blend",
            std::string(m.tip) + ".\nThe right half was painted with a second material first, then the " + m.label +
                " brush was held on the border in the middle.\nSelect a surface, open Blending, add a layer, pick " +
                m.label + " and drag.",
            width, depth, [mode = m.mode, width, depth](Editor &e, Vec3 at, const Found &f, Record &, std::string &error) {
                const auto id = blend_patch(e, at, width, depth, f, 2, error);
                if (!id)
                    return false;
                TerrainMaterialPaintOptions half;
                half.shape = TerrainBrushShape::Square;
                half.falloff = TerrainFalloff::Constant;
                half.radius = depth / 2;
                half.center = {at.x + width, at.y + depth / 2, at.z + grid};
                if (!paint(e, id, half, 1, error))
                    return false;
                const auto before = terrain(e, id)->vertices;
                TerrainMaterialPaintOptions o;
                o.mode = mode;
                o.radius = spot;
                o.center = {at.x + width / 2, at.y + depth / 2, at.z + grid};
                return paint(e, id, o, 1, error) && painted(e, id, before, error);
            }));
    const auto layers = profile().layer_count;
    // Strokes far enough apart that no triangle sees 2 painted layers: the shader draws 2 layers per triangle.
    const double side = 2 * spot + 2 * grid, row = double(layers - 1) * side + 2 * ramp;
    out.push_back(exhibit("Blend: " + std::to_string(layers) + " materials", "blend",
                          std::to_string(layers) + " materials on 1 surface: the base and " + std::to_string(layers - 1) +
                              " painted layers.\nIn Blending, use Add layer for each material, click the layer, then "
                              "paint. Each triangle shows its 2 strongest layers, so keep 3 materials from meeting in "
                              "1 spot.",
                          row, side + 2 * ramp,
                          [layers, side](Editor &e, Vec3 at, const Found &f, Record &, std::string &error) {
                              const double row = double(layers - 1) * side + 2 * ramp, depth = side + 2 * ramp;
                              const auto id = blend_patch(e, at, row, depth, f, layers, error);
                              if (!id)
                                  return false;
                              const auto before = terrain(e, id)->vertices;
                              for (unsigned i = 1; i < layers; ++i)
                              {
                                  TerrainMaterialPaintOptions o;
                                  o.layer = i;
                                  o.radius = spot;
                                  o.center = {at.x + ramp + side * (i - .5), at.y + depth / 2, at.z + grid};
                                  if (!paint(e, id, o, 1, error))
                                      return false;
                              }
                              return painted(e, id, before, error);
                          }));
    const int kinds = int(TerrainFalloff::Constant) + 1;
    out.push_back(exhibit("Blend: falloff", "blend",
                          "The same paint stroke with every falloff, from left to right: Smooth, Linear, Sharp, Soft, "
                          "Constant.\nPick the falloff in the Blending panel. Constant leaves a hard edge.",
                          kinds * side + 2 * ramp, side + 2 * ramp,
                          [kinds, side](Editor &e, Vec3 at, const Found &f, Record &, std::string &error) {
                              const double depth = side + 2 * ramp;
                              const auto id = blend_patch(e, at, kinds * side + 2 * ramp, depth, f, 2, error);
                              if (!id)
                                  return false;
                              const auto before = terrain(e, id)->vertices;
                              for (int i = 0; i < kinds; ++i)
                              {
                                  TerrainMaterialPaintOptions o;
                                  o.falloff = TerrainFalloff(i);
                                  o.radius = spot;
                                  o.center = {at.x + ramp + side * (i + .5), at.y + depth / 2, at.z + grid};
                                  if (!paint(e, id, o, 1, error))
                                      return false;
                              }
                              return painted(e, id, before, error);
                          }));
}

// ---------------------------------------------------------------- vegetation, trees, scatter
bool grow(Editor &e, ObjectId id, Vec3 at, double size, const std::vector<Model> &plants, double max_slope, std::string &error)
{
    if (plants.empty())
    {
        error = "No plant model that fits was found in the game's map packages";
        return false;
    }
    VegetationScatterOptions o;
    double reach = 0;
    std::vector<double> radii;
    for (const auto &m : plants)
        o.model_paths.push_back(m.name), reach = std::max(reach, m.radius()), radii.push_back(m.radius());
    std::nth_element(radii.begin(), radii.begin() + radii.size() / 2, radii.end());
    o.min_scale = .8;
    o.max_scale = 1.2;
    reach = std::max(reach * o.max_scale, ramp); // keep the blades inside the exhibit
    std::vector<ScatterSurfaceTriangle> triangles, whole;
    const auto *t = terrain(e, id);
    for (const auto &tri : t->triangles)
    {
        std::array<Vec3, 3> p;
        bool inside = true;
        for (int i = 0; i < 3; ++i)
        {
            const auto &v = t->vertices[tri.indices[i]].position;
            p[i] = {v.x, v.y, v.z};
            inside &= v.x >= at.x + reach && v.y >= at.y + reach && v.x <= at.x + size - reach && v.y <= at.y + size - reach;
        }
        whole.push_back({p[0], p[1], p[2]});
        if (inside)
            triangles.push_back(whole.back());
    }
    auto seating = std::make_shared<PropSeating>();
    for (const auto &m : plants)
        if (m.footprint)
            seating->footprints[rsr::lower(m.name)] = *m.footprint;
    seating->ground = prop_ground_of(whole);
    o.seating = std::move(seating);
    // A stroke that covers the patch: brush centres 1 radius apart.
    o.radius = spot;
    o.max_slope_degrees = max_slope;
    o.min_spacing = std::max(grid, radii[radii.size() / 2] / 4); // larger plants stand further apart
    // The count is for the whole stroke: 1 plant per square of twice the spacing.
    o.count = std::uint32_t(std::ceil(std::pow((size - 2 * reach) / (2 * o.min_spacing), 2)));
    std::vector<Vec3> stroke;
    for (double y = reach; y <= size - reach; y += o.radius)
        for (double x = reach; x <= size - reach; x += o.radius)
        {
            const Vec3 want{at.x + x, at.y + y, 0};
            double best = HUGE_VAL, z = at.z;
            for (const auto &v : t->vertices)
                if (const double d = std::hypot(v.position.x - want.x, v.position.y - want.y); d < best)
                    best = d, z = v.position.z;
            stroke.push_back({want.x, want.y, z});
        }
    VegetationScatterResult result;
    if (!commit_vegetation_stroke(e, triangles, stroke, o, result, error))
        return false;
    if (result.placements.empty())
        error = "The vegetation tool found no room for a plant";
    return !result.placements.empty();
}
void add_vegetation(std::vector<ReferenceExhibit> &out)
{
    const double size = profile().grass.size;
    out.push_back(exhibit(
        "Painted grass", "vegetation",
        "Grass painted with the Vegetation tool as static props without collision, the cheapest prop this game "
        "has.\nPick 1 or more models, set radius, density, spacing and scale, then drag over the ground. This note "
        "covers the whole patch.",
        size, size, [size](Editor &e, Vec3 at, const Found &f, Record &, std::string &error) {
            const auto *s = ground(f, error);
            const auto id = s ? e.add_terrain(patch(at, size, size, *s, grid), error) : ObjectId{};
            return id && grow(e, id, at, size, f.grass, VegetationScatterOptions{}.max_slope_degrees, error);
        }));
    out.push_back(exhibit(
        "Grass that avoids slopes", "vegetation",
        "The same tool with Max slope at 25 degrees: grass grows on the flat ground and the hilltop and leaves the "
        "steep sides bare.\nSet Max slope in the Vegetation tool before you paint. This note covers the whole patch.",
        size, size, [size](Editor &e, Vec3 at, const Found &f, Record &, std::string &error) {
            const auto *s = ground(f, error);
            const auto id = s ? e.add_terrain(patch(at, size, size, *s, grid), error) : ObjectId{};
            if (!id)
                return false;
            TerrainBrushOptions o;
            o.center = {at.x + size / 2, at.y + size / 2, at.z + grid};
            o.radius = size / 4;
            o.strength = size / 4;
            o.projected_xy = true;
            return sculpt(e, id, o, 1, error) && grow(e, id, at, size, f.grass, 25, error);
        }));
    for (const auto &r : profile().meadows)
        out.push_back(exhibit(
            "Painted: " + r.name, "vegetation",
            r.name + " painted together with the Vegetation tool, at random sizes and angles.\nPick several models at "
                     "once and each click mixes them. This note covers the whole patch.",
            r.size, r.size, [r](Editor &e, Vec3 at, const Found &f, Record &, std::string &error) {
                const auto *s = ground(f, error);
                const auto id = s ? e.add_terrain(patch(at, r.size, r.size, *s, grid), error) : ObjectId{};
                const auto it = f.litter.find(r.name);
                return id && grow(e, id, at, r.size, it == f.litter.end() ? std::vector<Model>{} : it->second,
                                  VegetationScatterOptions{}.max_slope_degrees, error);
            }));
}
void add_trees(std::vector<ReferenceExhibit> &out)
{
    // Rows of crowns with room to walk between them, as every section is packed.
    std::vector<PackedArea> crowns;
    for (const auto &c : profile().crowns)
        crowns.push_back({c.x, c.y});
    double width = 0, depth = 0;
    pack_areas(crowns, reference_passage(), reference_passage(), width, depth);
    out.push_back(exhibit(
        "Trees with cutout leaves", "trees",
        "The leaves are flat cards with holes cut by the alpha channel of their texture. You should see through the "
        "gaps between the leaves, both here and in game.\nPlace > Props, search for tree, then click the ground.",
        width, depth,
        [crowns](Editor &e, Vec3 at, const Found &f, Record &, std::string &error) {
            if (f.trees.empty())
            {
                error = f.tree_error.empty() ? "None of the trees is installed" : f.tree_error;
                return false;
            }
            const std::string cls{rb_class_of_kind_s3("static_prop")};
            const auto &names = profile().trees;
            for (const auto &tree : f.trees)
            {
                const auto &area = crowns[std::size_t(std::find(names.begin(), names.end(), rsr::lower(tree.name)) - names.begin())];
                // The crown, not the trunk, is centred on the tree's ground.
                const Vec3 spot_at{at.x + area.x + (area.width - tree.low.x - tree.high.x) / 2,
                                   at.y + area.y + (area.depth - tree.low.y - tree.high.y) / 2, at.z};
                const auto id = place(e, cls, spot_at);
                if (!id || !e.set_entity_property(id, "model", tree.name) ||
                    !note(e, id, spot_at, "Static prop with an alpha tested leaf material: " + tree.name, error))
                    return false;
            }
            return true;
        },
        true));
    out.back().ready = trees_ready;
    out.back().missing = trees_missing;
}
void add_scatter(std::vector<ReferenceExhibit> &out)
{
    std::size_t index = 0;
    for (const auto &r : profile().litter)
    {
        const bool circle = index++ % 2;
        out.push_back(exhibit(
            "Scatter: " + r.name, "scatter",
            r.name + " dropped at random with the Vegetation tool's Fill area, inside a " +
                (circle ? "circle" : "rectangle") +
                ".\nPick the models, choose the shape and size, set spacing, scale and turn, then Preview fill and Create "
                "static props. Change the seed for another layout. This note covers the whole group.",
            r.size, r.size,
            [r, circle, seed = index](Editor &e, Vec3 at, const Found &f, Record &, std::string &error) {
                const auto *s = structure(f, error);
                const auto it = f.litter.find(r.name);
                if (!s)
                    return false;
                if (it == f.litter.end() || it->second.empty())
                {
                    error = "No model for " + r.name + " that fits was found in the game's map packages";
                    return false;
                }
                const double top = at.z + 8;
                const auto slab = e.add_box(at, {at.x + r.size, at.y + r.size, top}, s->name);
                if (!slab)
                {
                    error = "The ground under the props could not be placed";
                    return false;
                }
                PropScatterOptions o;
                double reach = 0;
                for (const auto &m : it->second)
                {
                    o.palette.push_back({m.name, 1, m.radius(), m.footprint});
                    reach = std::max(reach, m.radius());
                }
                o.shape = circle ? PropScatterShape::Circle : PropScatterShape::Rectangle;
                o.center = {at.x + r.size / 2, at.y + r.size / 2, top};
                o.half_width = o.half_depth = o.radius = r.size / 2 - reach;
                o.min_spacing = reach;
                o.count = unsigned(std::ceil(4 * o.half_width * o.half_depth / (reach * reach)));
                o.seed = seed;
                PropScatterResult preview;
                const auto on_slab = [top](Vec3 probe, Vec3 &position, Vec3 &normal) {
                    position = {probe.x, probe.y, top};
                    normal = {0, 0, 1};
                    return true;
                };
                if (!generate_prop_scatter(o, on_slab, {}, preview, error))
                    return false;
                preview.source_state_id = e.document_state_id();
                if (preview.placements.empty())
                {
                    error = "The scatter tool found no room for a prop";
                    return false;
                }
                const auto before = object_ids(e.document());
                if (!commit_prop_scatter(e, preview, error))
                    return false;
                // Small props fade early by their own model distance; an exhibit is looked at from far away too.
                std::vector<ObjectId> placed;
                for (const auto &entity : e.document().entities)
                    if (!before.count(entity.id) && entity.property("classname") == "prop_static")
                        placed.push_back(entity.id);
                for (const auto id : placed)
                    if (!e.set_entity_property(id, "fademaxdist", "inf"))
                    {
                        error = "A scattered prop refused its fade distance";
                        return false;
                    }
                return true;
            }));
    }
}

// ---------------------------------------------------------------- reflections
constexpr double panel_width = 128, panel_gap = 64, room_depth = 512, wall = 16, room_height = 256;
bool gloss_panels(Editor &e, Vec3 at, const Found &f, std::string &error)
{
    if (f.gloss.size() < 3)
    {
        error = "No 3 world materials with different gloss were found in the game's map packages" +
                (f.material_error.empty() ? std::string{} : " (" + f.material_error + ")");
        return false;
    }
    const char *words[] = {"Dull", "Half glossy", "Shiny"};
    for (std::size_t i = 0; i < f.gloss.size(); ++i)
    {
        const Vec3 low{at.x + double(i) * (panel_width + panel_gap), at.y, at.z},
            high{low.x + panel_width, low.y + wall, low.z + room_height * .75};
        const auto id = e.add_box(low, high, f.gloss[i].second.name);
        if (!id ||
            !note(e, id, {(low.x + high.x) / 2, (low.y + high.y) / 2, high.z},
                  std::string(words[i]) + ": its gloss texture averages " +
                      std::to_string(int(std::lround(f.gloss[i].first * 100))) +
                      " percent. The higher, the sharper the reflection.",
                  error))
            return false;
    }
    return true;
}
// A fence between a lamp and open ground: the bake has to let the light through its holes.
void add_fence(std::vector<ReferenceExhibit> &out)
{
    constexpr double width = 384, depth = 512, height = 192;
    out.push_back(exhibit(
        "Fence that light passes", "lighting",
        "A lamp stands behind a brush with a cutout material. The ground in front gets the light that comes through the "
        "holes: it is darker than the ground beside it, not black.\nGive any brush a material with holes and bake the "
        "light.",
        width, depth,
        [](Editor &e, Vec3 at, const Found &f, Record &, std::string &error) {
            if (!f.fence)
            {
                error = "No world material with holes was found in the game's map packages" +
                        (f.fence_error.empty() ? std::string{} : " (" + f.fence_error + ")");
                return false;
            }
            const double y = at.y + depth / 2;
            const auto id = e.add_box({at.x + width / 6, y, at.z}, {at.x + width * 5 / 6, y + wall, at.z + height},
                                      f.fence->second.name);
            const Vec3 lamp{at.x + width / 2, at.y + depth * 3 / 4, at.z + height / 2};
            const auto light = id ? place(e, "light", lamp) : 0;
            if (!light)
            {
                error = "The fence and its lamp could not be placed";
                return false;
            }
            return note(e, light, lamp,
                        "Shines through the fence, which stops " + std::to_string(int(std::lround(f.fence->first * 100))) +
                            " percent of the light on each side.",
                        error);
        },
        true));
}
bool cubemap(Editor &e, Vec3 at, std::string words, std::string &error)
{
    const auto id = place(e, "env_cubemap", at);
    if (!id)
        error = "The env_cubemap could not be placed";
    return id && note(e, id, at, std::move(words), error);
}
void add_reflections(std::vector<ReferenceExhibit> &out)
{
    const double panels = 3 * panel_width + 2 * panel_gap, width = panels + 2 * panel_gap + 2 * wall;
    const std::string steps =
        "\n1. Place an env_cubemap near the shiny surface, at eye height.\n2. In the Build panel set Lighting to Baked. "
        "Unlit builds have no reflections.\n3. Leave Cubemaps on None under Advanced: every env_cubemap is captured and "
        "each surface uses one near it.\nTurn on Live reflections in the view options to preview them.";
    out.push_back(exhibit(
        "Reflections in the open", "cubemaps",
        "3 materials from dull to shiny that reflect the sky and the map around them." + steps, width, room_depth,
        [=](Editor &e, Vec3 at, const Found &f, Record &, std::string &error) {
            return gloss_panels(e, {at.x + wall + panel_gap, at.y + room_depth - 2 * wall, at.z}, f, error) &&
                   cubemap(e, {at.x + width / 2, at.y + room_depth / 2, at.z + 64},
                           "Captures the open surroundings for the 3 panels.", error);
        },
        true));
    out.push_back(exhibit(
        "Reflections in a room", "cubemaps",
        "The same 3 materials indoors. This room has its own cubemap, so they reflect its walls and not the sky." + steps +
            "\nGive every room its own cubemap, or its surfaces may reflect the outside.",
        width, room_depth,
        [=](Editor &e, Vec3 at, const Found &f, Record &, std::string &error) {
            const auto *s = structure(f, error);
            if (!s)
                return false;
            const double x = at.x + width, y = at.y + room_depth, z = at.z + room_height, door = 96;
            const double middle = at.x + width / 2;
            const std::pair<Vec3, Vec3> boxes[] = {
                {at, {at.x + wall, y, z}},
                {{x - wall, at.y, at.z}, {x, y, z}},
                {{at.x + wall, y - wall, at.z}, {x - wall, y, z}},
                {{at.x + wall, at.y, at.z}, {middle - door / 2, at.y + wall, z}},
                {{middle + door / 2, at.y, at.z}, {x - wall, at.y + wall, z}},
                {{middle - door / 2, at.y, at.z + 1.5 * door}, {middle + door / 2, at.y + wall, z}},
                {{at.x, at.y, z}, {x, y, z + wall}}};
            for (const auto &[low, high] : boxes)
                if (!e.add_box(low, high, s->name))
                {
                    error = "The room could not be built";
                    return false;
                }
            const Vec3 lamp{middle, at.y + room_depth / 3, z - 32};
            const auto light = place(e, "light", lamp);
            if (!light)
            {
                error = "The light could not be placed";
                return false;
            }
            return note(e, light, lamp, "Lights the closed room, so there is something to reflect.", error) &&
                   gloss_panels(e, {at.x + wall + panel_gap, y - 3 * wall, at.z}, f, error) &&
                   cubemap(e, {middle, at.y + room_depth / 2, at.z + 64}, "Captures the inside of this room.", error);
        },
        true));
}
} // namespace

bool reference_world_materials_ready() { return !profile().error.empty() || assets_ready(); }
bool reference_world_surfaces_ready() { return !profile().error.empty() || materials_ready(); }
// Asks for the preview of an asset whose package is not open.
static std::string requested(const Found &f, const std::string &name)
{
    const auto at = f.source.find(name);
    if (at == f.source.end())
        return name;
    const auto packages = map_assets_packages();
    if (!packages || std::none_of(packages->begin(), packages->end(), [&](const auto &p) { return p.path == at->second; }))
        rsr::lower(name).ends_with(".rmdl") ? map_assets_request_model_from(at->second, name)
                                            : map_assets_request_material_from(at->second, name);
    return name;
}
std::string reference_world_wall(std::size_t index)
{
    const auto f = found();
    return f.walls.empty() ? std::string{} : requested(f, f.walls[standing_out(f.walls, index)].name);
}
ReferenceFloor::ReferenceFloor(std::string material) { floor_under() = std::move(material); }
ReferenceFloor::~ReferenceFloor() { floor_under().clear(); }
std::string reference_world_wall_named(const std::string &part)
{
    const auto f = found();
    const auto at = std::find_if(f.walls.begin(), f.walls.end(),
                                 [&](const Surface &s) { return s.name.find(part) != std::string::npos; });
    return at == f.walls.end() ? std::string{} : requested(f, at->name);
}
std::vector<std::string> reference_world_gloss()
{
    const auto f = found();
    std::vector<std::string> out;
    for (const auto &[mean, surface] : f.gloss)
        out.push_back(requested(f, surface.name));
    return out;
}
ReferenceWorldProp reference_world_prop(double radius, double height)
{
    const auto f = found();
    const Model *best = nullptr;
    for (const auto &[rule, models] : f.litter)
        for (const auto &m : models)
            if (m.radius() <= radius && m.high.z - m.low.z <= height &&
                (!best || m.high.z - m.low.z > best->high.z - best->low.z))
                best = &m;
    if (!best)
        return {};
    return {requested(f, best->name), best->low, best->high};
}
std::vector<ReferenceExhibit> reference_world_exhibits()
{
    std::vector<ReferenceExhibit> out;
    if (!profile().error.empty())
        return out;
    exhibits_made() = 0;
    add_templates(out);
    add_curves(out);
    add_vegetation(out);
    add_trees(out);
    add_scatter(out);
    add_terrain_tools(out);
    add_displacements(out);
    add_blend(out);
    add_reflections(out);
    add_fence(out);
    return out;
}
// Plants of an exhibit whose base does not reach its terrain everywhere.
static std::size_t floating_plants(const Document &document, const std::set<ObjectId> &ids, const Found &f)
{
    std::map<std::string, std::shared_ptr<const PropFootprint>> shapes;
    const auto add = [&](const std::vector<Model> &models) {
        for (const auto &m : models)
            if (m.footprint)
                shapes[rsr::lower(m.name)] = m.footprint;
    };
    add(f.grass);
    for (const auto &[_, models] : f.litter)
        add(models);
    std::vector<ScatterSurfaceTriangle> land;
    for (const auto &t : document.terrains)
        if (ids.count(t.id))
            for (const auto &tri : t.triangles)
            {
                const auto at = [&](int i) {
                    const auto &p = t.vertices[tri.indices[i]].position;
                    return Vec3{p.x, p.y, p.z};
                };
                land.push_back({at(0), at(1), at(2)});
            }
    if (land.empty())
        return 0;
    const auto ground = prop_ground_of(land);
    std::size_t out = 0;
    for (const auto &e : document.entities)
        if (const auto shape = shapes.find(rsr::lower(e.property("model"))); ids.count(e.id) && shape != shapes.end())
        {
            Vec3 angles;
            std::istringstream turn(e.property("angles"));
            turn >> angles.x >> angles.y >> angles.z;
            double scale = 1;
            if (std::istringstream in(e.property("modelscale")); !(in >> scale) || !(scale > 0))
                scale = 1;
            const auto gap = prop_gap(*shape->second, ground, scale, e.origin(), angles, 90);
            out += !gap || *gap > 1. / 32; // written positions keep at least 1/32 of a unit
        }
    return out;
}
std::vector<ReferenceMapItem> check_reference_world(const Document &document)
{
    std::vector<ReferenceMapItem> out;
    if (!profile().error.empty())
        return {{"world exhibits", false, profile().error}};
    const auto exhibits = reference_world_exhibits();
    const auto present = object_ids(document);
    const auto f = found();
    for (const auto &x : exhibits)
    {
        ReferenceMapItem item{x.name, false, {}};
        const auto it = records().find(x.name);
        if (it == records().end() && x.missing && x.missing())
            continue;
        if (it == records().end())
            item.reason = "never authored";
        else if (!it->second.ok)
            item.reason = it->second.why;
        else
        {
            const auto &r = it->second;
            const std::set<ObjectId> ids(r.ids.begin(), r.ids.end());
            if (ids.empty())
                item.reason = "made no object";
            else if (const auto lost = std::count_if(ids.begin(), ids.end(), [&](ObjectId id) { return !present.count(id); }))
                item.reason = std::to_string(lost) + " of " + std::to_string(ids.size()) + " objects are gone";
            for (const auto &asset : assets_used(document, ids))
                // A tool surface is the editor's own; no game package holds it.
                if (item.reason.empty() && !f.source.count(asset) && !world_material_editor_only(asset))
                    item.reason = "uses an unresolved asset: " + (asset.empty() ? std::string("(no name)") : asset);
            if (r.sculpt && r.before.empty())
                item.reason = "has no terrain";
            for (const auto &[id, before] : r.before)
                for (const auto &t : document.terrains)
                    if (item.reason.empty() && t.id == id && !moved(before, t.vertices))
                        item.reason = "its terrain is the same as before the tool ran";
            if (const auto floating = floating_plants(document, ids, f); item.reason.empty() && floating)
                item.reason = std::to_string(floating) + " plants float over the ground";
            item.ok = item.reason.empty();
            if (item.ok)
                item.reason = std::to_string(ids.size()) + " objects";
        }
        out.push_back(std::move(item));
    }
    // Every tool and template the editor lists needs an exhibit of its own.
    const auto require = [&](const std::string &name) {
        if (std::none_of(exhibits.begin(), exhibits.end(), [&](const ReferenceExhibit &x) { return x.name == name; }))
            out.push_back({name, false, "has no exhibit"});
    };
    for (const auto &b : map_editor_detail::terrain_brushes)
        require(sculpt_name(b));
    for (std::size_t k = 0; k < std::size(presets::names); ++k)
        require(k == presets::Building ? std::string("Building from game models") : std::string(presets::names[k]));
    return out;
}
} // namespace rsr::map
