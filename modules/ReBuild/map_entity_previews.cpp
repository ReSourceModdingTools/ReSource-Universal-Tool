#include "modules/ReBuild/map_entity_previews.hpp"
#include "formats/map_audio_entities.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include "foundation/rb_profile.hpp"
#include "modules/ReBuild/map_ai_graph_entities.hpp"
#include "modules/ReBuild/map_particle_viewport.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <mutex>
#include <numbers>
namespace rsr::map::entity_previews
{
namespace
{
std::string folded(std::string_view v)
{
    std::string out(v);
    for (char &c : out)
        if (c >= 'A' && c <= 'Z')
            c = char(c + 32);
    return out;
}
std::string value_of(const Entity &e, std::string_view key)
{
    if (key.empty())
        return {};
    const auto wanted = folded(key);
    for (const auto &[k, v] : e.properties)
        if (k.size() == key.size() && folded(k) == wanted)
            return v;
    return {};
}
// False when the text is not `count` finite numbers or more. Empty text leaves the values alone.
bool read(const std::string &text, double *values, std::size_t count)
{
    const char *at = text.c_str();
    if (text.find_first_not_of(" \t\r\n") == text.npos)
        return true;
    for (std::size_t i = 0; i < count; ++i)
    {
        char *end = nullptr;
        const double v = std::strtod(at, &end);
        if (end == at || !std::isfinite(v))
            return false;
        values[i] = v;
        at = end;
    }
    return true;
}
double number(const Entity &e, std::string_view key, double fallback)
{
    double v = fallback;
    return read(value_of(e, key), &v, 1) ? v : fallback;
}
struct LightKeys
{
    std::vector<std::string> colors;
    std::string exponent, range, outer, inner;
};
struct WindKeys
{
    std::vector<std::string> steady;
    std::string gust, turn, yaw;
    Vec3 color, gust_color;
};
struct SpriteKeys
{
    std::vector<std::string> keys, materials;
};
template <class T> struct Rule
{
    std::vector<std::string> known_by;
    T data;
};
struct Profile
{
    std::vector<Rule<Beam>> beams;
    std::vector<Rule<LightKeys>> lights;
    std::vector<Rule<WindKeys>> winds;
<<<<<<< origin/main
=======
    std::vector<TypeStyle> types;
>>>>>>> 1dfba1289247efffe35883b7a90aaed2a9743044
    std::vector<Rule<SpriteKeys>> sprites;
    std::vector<unsigned> rope_nodes;
    std::array<double, 2> subdivision{};
};
template <class T, class F> void rules(const rapidjson::Value *root, const char *name, std::vector<Rule<T>> &out, F fill)
{
    if (const auto *rows = rb_profile::member(root, name); rows && rows->IsArray())
        for (const auto &row : rows->GetArray())
            if (auto keys = rb_profile::strings(rb_profile::member(&row, "known_by")); !keys.empty())
                out.push_back({std::move(keys), fill(row)});
}
std::vector<double> reals(const rapidjson::Value *v)
{
    std::vector<double> out;
    if (v && v->IsArray())
        for (const auto &n : v->GetArray())
            out.push_back(n.IsNumber() ? n.GetDouble() : 0);
    return out;
}
const Profile &profile()
{
    static const Profile loaded = [] {
        Profile p;
        const auto *root = rb_profile_json("rebuild/entity-previews.json");
        const auto text = [](const rapidjson::Value &row, const char *key) {
            return std::string(rb_profile::text(row, key));
        };
        const auto color = [](const rapidjson::Value &row, const char *key) {
            const auto v = reals(rb_profile::member(&row, key));
            return v.size() == 3 ? Vec3{v[0], v[1], v[2]} : Vec3{1, 1, 1};
        };
        rules(root, "beams", p.beams, [&](const rapidjson::Value &row) {
            return Beam{text(row, "texture_key"),
                        text(row, "texture"),
                        text(row, "width_key"),
                        text(row, "end_target_key"),
                        text(row, "length_key"),
                        rb_profile::real(row, "width_default", 0),
                        rb_profile::real(row, "width_limit", 0),
                        rb_profile::real(row, "length_default", 0)};
        });
        rules(root, "lights", p.lights, [&](const rapidjson::Value &row) {
            return LightKeys{rb_profile::strings(rb_profile::member(&row, "color_keys")), text(row, "exponent_key"),
                             text(row, "range_key"), text(row, "outer_key"), text(row, "inner_key")};
        });
        rules(root, "winds", p.winds, [&](const rapidjson::Value &row) {
            return WindKeys{rb_profile::strings(rb_profile::member(&row, "steady_keys")),
                            text(row, "gust_key"),
                            text(row, "turn_key"),
                            text(row, "yaw_key"),
                            color(row, "color"),
                            color(row, "gust_color")};
        });
<<<<<<< origin/main
=======
        if (const auto *rows = rb_profile::member(root, "type_colors"); rows && rows->IsArray())
            for (const auto &row : rows->GetArray())
                p.types.push_back({text(row, "label"), color(row, "color"), rb_profile::real(row, "fill", 0),
                                   text(row, "source"), rb_profile::strings(rb_profile::member(&row, "kinds"))});
>>>>>>> 1dfba1289247efffe35883b7a90aaed2a9743044
        rules(root, "sprites", p.sprites, [&](const rapidjson::Value &row) {
            return SpriteKeys{rb_profile::strings(rb_profile::member(&row, "keys")),
                              rb_profile::strings(rb_profile::member(&row, "materials"))};
        });
        const auto *ropes = rb_profile::member(root, "ropes");
        for (const auto n : reals(rb_profile::member(ropes, "nodes_by_type")))
            p.rope_nodes.push_back(unsigned(std::max(n, 2.)));
        if (const auto s = reals(rb_profile::member(ropes, "subdivision")); s.size() == 2 && s[0] >= 0 && s[1] >= s[0])
            p.subdivision = {s[0], s[1]};
        return p;
    }();
    return loaded;
}
bool reads(std::string_view classname, const std::vector<std::string> &keys)
{
    const auto *schema = rb_find_entity_s3(classname);
    return schema && std::all_of(keys.begin(), keys.end(), [&](const std::string &key) {
               return std::any_of(schema->fields.begin(), schema->fields.end(), [&](const S3EntityField &f) {
                   return f.is_key() && f.name.size() == key.size() && folded(f.name) == folded(key);
               });
           });
}
struct Found
{
    const Beam *beam{};
    const LightKeys *light{};
    const WindKeys *wind{};
    const SpriteKeys *sprites{};
};
const Found &find(std::string_view classname)
{
    static std::mutex mutex;
    static std::map<const void *, std::map<std::string, Found>> cache; // per installed key tables
    std::lock_guard lock(mutex);
    auto &classes = cache[rb_entity_schema_s3().data()];
    auto name = folded(classname);
    if (const auto known = classes.find(name); known != classes.end())
        return known->second;
    const auto pick = [&](const auto &rows) -> decltype(&rows.front().data) {
        const auto row = std::find_if(rows.begin(), rows.end(), [&](const auto &r) { return reads(name, r.known_by); });
        return row == rows.end() ? nullptr : &row->data;
    };
    const auto &p = profile();
    Found found{pick(p.beams), pick(p.lights), pick(p.winds), pick(p.sprites)};
    return classes.emplace(std::move(name), found).first->second;
}
LightState read_light(const Entity &e, const LightKeys &keys, environment_lights::Light &out)
{
    out = {};
    out.id = e.id;
    out.position = e.origin();
    double color[3]{}, range = 0, exponent = 0, outer = 0;
    for (const auto &key : keys.colors)
        if (const auto text = value_of(e, key); !text.empty())
        {
            if (!read(text, color, 3))
                return LightState::invalid;
            break;
        }
    if (!read(value_of(e, keys.range), &range, 1) || !read(value_of(e, keys.exponent), &exponent, 1) ||
        !read(value_of(e, keys.outer), &outer, 1))
        return LightState::invalid;
    for (std::size_t c = 0; c < 3; ++c)
        out.color[c] = float(std::max(color[c], 0.) / 255);
    if (!(range > 0) || !std::isnormal(float(1 / (range * range))) ||
        !(out.color[0] > 0 || out.color[1] > 0 || out.color[2] > 0))
        return LightState::dark;
    // The scale of the 4th number of a placed light: 255 draws the color once.
    out.intensity = float(255 * std::exp2(exponent));
    if (!std::isfinite(out.intensity))
        return LightState::invalid;
    out.shape[2] = float(range);
    out.shape[3] = float(worldlights::half_bright_linear(out.half_fraction) - 1);
    if (!(outer > 0))
        return LightState::lit;
    Entity spot;
    spot.set_property("angles", value_of(e, "angles"));
    if (const auto pitch = value_of(e, "pitch"); !pitch.empty())
    {
        double angles[3]{}, turned = 0;
        if (!read(value_of(e, "angles"), angles, 3) || !read(pitch, &turned, 1))
            return LightState::invalid;
        spot.set_property("angles", std::to_string(-turned) + " " + std::to_string(angles[1]) + " " +
                                        std::to_string(angles[2]));
    }
    spot.set_property("_cone", value_of(e, keys.outer));
    spot.set_property("_inner_cone", value_of(e, keys.inner));
    environment_lights::Cone cone;
    if (!environment_lights::read_cone(spot, cone))
        return LightState::invalid;
    out.axis_outer = {float(cone.forward.x), float(cone.forward.y), float(cone.forward.z), float(cone.outer)};
    const auto shape = environment_lights::cone_shape(cone);
    out.shape[0] = float(shape[0]);
    out.shape[1] = float(shape[1]);
    return LightState::lit;
}
std::vector<Segment> wind_arrows(const Entity &e, const WindKeys &keys)
{
    std::vector<Segment> out;
    double angles[3]{};
    if (!read(value_of(e, keys.yaw), angles, 3))
        return out;
    const auto from = e.origin();
    const auto arrow = [&](double yaw, double reach, Vec3 color) {
        if (!(reach > 0))
            return;
        const double a = yaw * std::numbers::pi / 180;
        const Vec3 along{std::cos(a), std::sin(a), 0}, side{-along.y, along.x, 0};
        const auto tip = from + along * reach;
        out.push_back({from, tip, color});
        for (const double sign : {-1., 1.})
            out.push_back({tip, tip - along * (reach / 8) + side * (sign * reach / 16), color});
    };
    double steady = 0;
    for (const auto &key : keys.steady)
        steady = std::max(steady, number(e, key, 0));
    arrow(angles[1], steady, keys.color);
    // A gust turns the wind by up to the turn key to either side.
    const double gust = number(e, keys.gust, 0), turn = std::abs(number(e, keys.turn, 0));
    for (const double yaw : {angles[1] - turn, angles[1] + turn})
        if (gust > steady || turn > 0)
        {
            arrow(yaw, gust, keys.gust_color);
            if (!(turn > 0))
                break;
        }
    return out;
}
}
double Beam::width(const Entity &e) const
{
    auto v = number(e, width_key, width_default);
    if (!(v > 0))
        v = width_default;
    return width_limit > 0 ? std::min(v, width_limit) : v;
}
double Beam::length(const Entity &e) const
{
    const auto v = number(e, length_key, length_default);
    return v > 0 ? v : length_default;
}
const TypeStyle *type_style(std::string_view classname)
{
    static std::mutex mutex;
    static std::map<const void *, std::map<std::string, const TypeStyle *>> cache; // per installed key tables
    const auto *tables = rb_entity_schema_s3().data();
    auto name = folded(classname);
    {
        std::lock_guard lock(mutex);
        const auto &classes = cache[tables];
        if (const auto known = classes.find(name); known != classes.end())
            return known->second;
    }
    const auto from = [&](std::string_view source) {
        return source == "audio"        ? find_audio_entity(name) != nullptr
               : source == "effect"     ? placed_effect_class(name)
               : source == "navigation" ? ai_graph_point_profile(name) != nullptr
                                        : false;
    };
    const TypeStyle *found = nullptr;
    for (const auto &type : profile().types)
        if (from(type.source) || std::any_of(type.kinds.begin(), type.kinds.end(),
                                             [&](const std::string &kind) { return rb_class_is_s3(kind, name); }))
        {
            found = &type;
            break;
        }
    std::lock_guard lock(mutex);
    return cache[tables].emplace(std::move(name), found).first->second;
}
const TypeStyle *type_style_of(std::string_view source_or_kind)
{
    for (const auto &type : profile().types)
        if (type.source == source_or_kind ||
            std::find(type.kinds.begin(), type.kinds.end(), source_or_kind) != type.kinds.end())
            return &type;
    return nullptr;
}
const Beam *beam(std::string_view classname)
{
    return find(classname).beam;
}
std::string sprite_material(std::string_view model)
{
    // How the game reads a sprite name: a .vmt name with a folder is used as it is, every other sprite name is looked up
    // in sprites/. The extension selects the loader.
    auto name = folded(model);
    std::replace(name.begin(), name.end(), '\\', '/');
    const bool vmt = name.ends_with(".vmt");
    if (!vmt && !name.ends_with(".spr"))
        return {};
    name.resize(name.size() - 4);
    if (name.empty() || name.ends_with('/'))
        return {};
    if (!vmt || name.find('/') == name.npos)
        return "sprites/" + name;
    constexpr std::string_view folder = "materials/";
    return name.starts_with(folder) ? name.substr(folder.size()) : name;
}
std::vector<std::string> sprite_materials(const Entity &e)
{
    std::vector<std::string> out;
    const auto add = [&](std::string_view model) {
        if (auto name = sprite_material(model); !name.empty() && std::find(out.begin(), out.end(), name) == out.end())
            out.push_back(std::move(name));
    };
    add(value_of(e, "model"));
    if (const auto *sprites = find(value_of(e, "classname")).sprites)
    {
        for (const auto &key : sprites->keys)
            add(value_of(e, key));
        for (const auto &material : sprites->materials)
            add(material);
    }
    return out;
}
bool light(std::string_view classname)
{
    return find(classname).light != nullptr;
}
LightState read_light(const Entity &e, environment_lights::Light &out)
{
    const auto *keys = find(e.property("classname")).light;
    return keys ? read_light(e, *keys, out) : LightState::invalid;
}
bool wind(std::string_view classname)
{
    return find(classname).wind != nullptr;
}
std::vector<Segment> wind_arrows(const Entity &e)
{
    const auto *keys = find(e.property("classname")).wind;
    return keys ? wind_arrows(e, *keys) : std::vector<Segment>{};
}
std::vector<Segment> beam_guide(const Entity &e)
{
    const auto *rule = beam(e.property("classname"));
    double angles[3]{};
    if (!rule || !rule->end_target_key.empty() || !read(value_of(e, "angles"), angles, 3))
        return {};
    const double pitch = angles[0] * std::numbers::pi / 180, yaw = angles[1] * std::numbers::pi / 180;
    const Vec3 forward{std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), -std::sin(pitch)};
    double color[3]{255, 255, 255};
    if (!read(value_of(e, "rendercolor"), color, 3))
        return {};
    return {{e.origin(), e.origin() + forward * rule->length(e), {color[0] / 255, color[1] / 255, color[2] / 255}}};
}
std::vector<Vec3> rope_path(const Entity &start, Vec3 end)
{
    const auto &p = profile();
    const auto from = start.origin();
    const auto across = end - from;
    const double distance = length(across), slack = std::max(number(start, "Slack", 0), 0.);
    if (number(start, "Dangling", 0) != 0) // the end is not attached, so the rope hangs from its start
        return {from, from - Vec3{0, 0, distance + slack}};
    if (p.rope_nodes.empty())
        return {from, end};
    const double type = number(start, "Type", 0);
    const auto nodes = p.rope_nodes[type >= 0 && type < double(p.rope_nodes.size()) ? std::size_t(type)
                                                                                   : p.rope_nodes.size() - 1];
    const auto parts = std::size_t(
        (nodes - 1) * (1 + std::clamp(number(start, "Subdiv", p.subdivision[0]), p.subdivision[0], p.subdivision[1])));
    const auto path = [&](double sag) {
        std::vector<Vec3> out;
        for (std::size_t i = 0; i <= parts; ++i)
        {
            const double t = double(i) / double(parts);
            out.push_back(from + across * t - Vec3{0, 0, 4 * sag * t * (1 - t)});
        }
        out.back() = end;
        return out;
    };
    // A rope that ends straight below its start has no sag to either side.
    const bool level = std::hypot(across.x, across.y) > 0;
    double sag = 0;
    if (number(start, "Zipline", 0) != 0)
        sag = level && number(start, "ZiplineSagEnable", 0) != 0 ? number(start, "ZiplineSagHeight", 0) : 0;
    else if (level && slack > 0 && nodes > 2) // 2 nodes are 1 stiff piece
    {
        // The sag whose curve is as long as the rope. A curve is at least as long as it is deep.
        double low = 0, high = distance + slack;
        for (int i = 0; i < 48; ++i)
        {
            const double middle = (low + high) / 2;
            const auto curve = path(middle);
            double total = 0;
            for (std::size_t k = 1; k < curve.size(); ++k)
                total += length(curve[k] - curve[k - 1]);
            (total < distance + slack ? low : high) = middle;
        }
        sag = low;
    }
    return sag ? path(sag) : std::vector<Vec3>{from, end};
}
}
