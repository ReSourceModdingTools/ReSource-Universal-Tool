// Multi-part entity assemblies from foundation/profiles/rebuild/assemblies.json (resource-assemblies-v1), written by
// `map-harvest-presets --assemblies` from vanilla maps; never authored by hand. A missing or invalid file loads as
// no assemblies, so callers report "no assembly" instead of failing.
#pragma once
#include "formats/map_document.hpp"
#include "foundation/rb_profile.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rsr::map::assemblies
{
using Rows = std::vector<std::pair<std::string, std::string>>;
struct RestTable
{
    double length{};
    std::vector<std::pair<std::string, Vec3>> points; // key -> seed-local position
};
struct Hull
{
    std::vector<Vec3> vertices;                    // around the part's offset
    std::vector<std::array<std::size_t, 3>> faces; // 3 vertices each, cross(b - a, c - a) points outward
};
struct Part
{
    std::string classname, script_name;
    bool end_anchor{}, is_static{}, cable{}, guid{}, box{}, turned{}; // turned: vanilla parts state "angles"
    Vec3 offset{};   // from the seed (or the end part), in the seed's frame
    Vec3 angles{};   // pitch, yaw relative to the seed, roll
    Vec3 box_half{}; // trigger volume half size (box parts)
    std::vector<Hull> hulls; // trigger convexes (parts measured from inline collision)
    bool hull_world{};       // the hulls keep world axes instead of turning with the seed
    Vec3 brush_origin{};     // brush entity: its origin from `offset`, in the seed's frame
    std::string collision;   // brush entity: its collision block (base64), empty when it could not be carried
    std::string left_out;    // brush entity: why there is no collision block
    std::vector<std::pair<double, Vec3>> offset_by_length; // cable length -> offset (parts that follow the cable)
    Rows keyvalues;
    std::vector<std::pair<std::string, std::size_t>> links; // link key -> part index
    std::vector<RestTable> rest;                            // per cable length
    double coverage{};
    std::size_t instances{};
};
struct Assembly
{
    std::string classname, script_name;
    std::size_t instances{};
    std::vector<std::pair<double, std::size_t>> lengths; // cable length -> seed count
    std::vector<Part> parts;                             // parts[0] is the seed
    long end_part{-1};
};

namespace detail
{
inline Vec3 vec(const rapidjson::Value *v)
{
    Vec3 out{};
    if (v && v->IsArray() && v->Size() == 3 && (*v)[0].IsNumber() && (*v)[1].IsNumber() && (*v)[2].IsNumber())
        out = {(*v)[0].GetDouble(), (*v)[1].GetDouble(), (*v)[2].GetDouble()};
    return out;
}
inline bool flag(const rapidjson::Value &v, const char *key)
{
    const auto *m = rb_profile::member(&v, key);
    return m && m->IsBool() && m->GetBool();
}
inline std::vector<Assembly> load()
{
    std::vector<Assembly> out;
    const auto *root = rb_profile_json("rebuild/assemblies.json");
    if (!root || rb_profile::text(*root, "schema") != "resource-assemblies-v1")
        return out;
    const auto *list = rb_profile::member(root, "assemblies");
    if (!list || !list->IsArray())
        return out;
    for (const auto &a : list->GetArray())
    {
        if (!a.IsObject())
            continue;
        Assembly as;
        as.classname = rb_profile::text(a, "classname");
        as.script_name = rb_profile::text(a, "script_name");
        as.instances = std::size_t(rb_profile::real(a, "instances", 0));
        as.end_part = long(rb_profile::real(a, "end_part", -1));
        if (const auto *l = rb_profile::member(&a, "lengths"); l && l->IsArray())
            for (const auto &g : l->GetArray())
                as.lengths.emplace_back(rb_profile::real(g, "length", 0),
                                        std::size_t(rb_profile::real(g, "instances", 0)));
        const auto *parts = rb_profile::member(&a, "parts");
        if (!parts || !parts->IsArray())
            continue;
        for (const auto &p : parts->GetArray())
        {
            if (!p.IsObject())
                continue;
            Part part;
            part.end_anchor = rb_profile::text(p, "anchor") == "end";
            part.is_static = flag(p, "static");
            part.cable = flag(p, "cable");
            part.guid = flag(p, "guid");
            part.offset = vec(rb_profile::member(&p, "offset"));
            if (const auto *an = rb_profile::member(&p, "angles"))
            {
                part.turned = true;
                part.angles = vec(an);
            }
            if (const auto *b = rb_profile::member(&p, "box_half"))
            {
                part.box = true;
                part.box_half = vec(b);
            }
            if (const auto *b = rb_profile::member(&p, "brush_model"); b && b->IsObject())
            {
                part.brush_origin = vec(rb_profile::member(b, "origin"));
                part.collision = rb_profile::text(*b, "collision");
                part.left_out = rb_profile::text(*b, "left_out");
            }
            part.hull_world = rb_profile::text(p, "hull_frame") == "world";
            if (const auto *hs = rb_profile::member(&p, "hulls"); hs && hs->IsArray())
                for (const auto &h : hs->GetArray())
                {
                    Hull hull;
                    if (const auto *vs = rb_profile::member(&h, "vertices"); vs && vs->IsArray())
                        for (const auto &v : vs->GetArray())
                            hull.vertices.push_back(vec(&v));
                    if (const auto *fs = rb_profile::member(&h, "faces"); fs && fs->IsArray())
                        for (const auto &f : fs->GetArray())
                            if (f.IsArray() && f.Size() == 3 && f[0].IsUint() && f[1].IsUint() && f[2].IsUint() &&
                                f[0].GetUint() < hull.vertices.size() && f[1].GetUint() < hull.vertices.size() &&
                                f[2].GetUint() < hull.vertices.size())
                                hull.faces.push_back({f[0].GetUint(), f[1].GetUint(), f[2].GetUint()});
                    part.hulls.push_back(std::move(hull));
                }
            part.coverage = rb_profile::real(p, "coverage", 0);
            part.instances = std::size_t(rb_profile::real(p, "instances", 0));
            if (const auto *o = rb_profile::member(&p, "offset_by_length"); o && o->IsArray())
                for (const auto &g : o->GetArray())
                    part.offset_by_length.emplace_back(rb_profile::real(g, "length", 0),
                                                       vec(rb_profile::member(&g, "offset")));
            if (const auto *kv = rb_profile::member(&p, "keyvalues"); kv && kv->IsObject())
                for (auto m = kv->MemberBegin(); m != kv->MemberEnd(); ++m)
                    if (m->value.IsString())
                        part.keyvalues.emplace_back(std::string(m->name.GetString(), m->name.GetStringLength()),
                                                    std::string(m->value.GetString(), m->value.GetStringLength()));
            if (const auto *l = rb_profile::member(&p, "links"); l && l->IsArray())
                for (const auto &k : l->GetArray())
                    part.links.emplace_back(std::string(rb_profile::text(k, "key")),
                                            std::size_t(rb_profile::real(k, "part", -1)));
            if (const auto *r = rb_profile::member(&p, "rest"); r && r->IsArray())
                for (const auto &g : r->GetArray())
                {
                    RestTable t;
                    t.length = rb_profile::real(g, "length", 0);
                    if (const auto *pts = rb_profile::member(&g, "points"); pts && pts->IsObject())
                        for (auto m = pts->MemberBegin(); m != pts->MemberEnd(); ++m)
                            t.points.emplace_back(std::string(m->name.GetString(), m->name.GetStringLength()),
                                                  vec(&m->value));
                    part.rest.push_back(std::move(t));
                }
            for (const auto &[k, v] : part.keyvalues)
                if (k == "classname")
                    part.classname = v;
                else if (k == "script_name")
                    part.script_name = v;
            as.parts.push_back(std::move(part));
        }
        // Links that name a part outside the assembly are dropped, not followed.
        for (auto &p : as.parts)
            std::erase_if(p.links, [&](const auto &l) { return l.second >= as.parts.size(); });
        if (as.end_part >= long(as.parts.size()))
            as.end_part = -1;
        if (!as.parts.empty())
            out.push_back(std::move(as));
    }
    return out;
}
} // namespace detail

inline const std::vector<Assembly> &all()
{
    static const std::vector<Assembly> loaded = detail::load();
    return loaded;
}
inline const Assembly *find(std::string_view classname, std::string_view script_name)
{
    for (const auto &a : all())
        if (a.classname == classname && a.script_name == script_name)
            return &a;
    return nullptr;
}
// "classname\x1fscript_name" of every cable part (zipline endpoints owned by an assembly).
inline const std::set<std::string, std::less<>> &cable_ids()
{
    static const auto ids = [] {
        std::set<std::string, std::less<>> out;
        for (const auto &a : all())
            for (const auto &p : a.parts)
                if (p.cable && !p.script_name.empty())
                    out.insert(p.classname + '\x1f' + p.script_name);
        return out;
    }();
    return ids;
}
// Keys whose values are positions that follow the placement (rest tables of every part).
inline std::vector<std::string> point_keys(const Assembly &a)
{
    std::set<std::string> keys;
    for (const auto &p : a.parts)
        for (const auto &t : p.rest)
            for (const auto &pt : t.points)
                keys.insert(pt.first);
    return {keys.begin(), keys.end()};
}
// Measured cable length nearest the request; <= 0 (or no lengths) takes the length most seeds use.
inline double pick_length(const Assembly &a, double wanted)
{
    if (a.lengths.empty())
        return 0;
    if (wanted <= 0)
        return std::max_element(a.lengths.begin(), a.lengths.end(),
                                [](const auto &x, const auto &y) { return x.second < y.second; })
            ->first;
    return std::min_element(a.lengths.begin(), a.lengths.end(),
                            [&](const auto &x, const auto &y) {
                                return std::abs(x.first - wanted) < std::abs(y.first - wanted);
                            })
        ->first;
}
inline Vec3 turn(Vec3 v, double yaw_degrees)
{
    const double r = yaw_degrees * 3.14159265358979323846 / 180, c = std::cos(r), s = std::sin(r);
    return {c * v.x - s * v.y, s * v.x + c * v.y, v.z};
}
inline Vec3 offset_at(const Part &p, double length)
{
    for (const auto &[l, o] : p.offset_by_length)
        if (l == length)
            return o;
    return p.offset;
}
template <class T> inline const T *at_length(const std::vector<T> &tables, double length)
{
    for (const auto &t : tables)
        if (t.length == length)
            return &t;
    return nullptr;
}
// Seed-local position of part i (no yaw) at a cable length.
inline Vec3 part_local(const Assembly &a, std::size_t i, double length)
{
    const auto &p = a.parts[i];
    auto o = offset_at(p, length);
    if (p.end_anchor && a.end_part >= 0 && std::size_t(a.end_part) != i)
        o = offset_at(a.parts[std::size_t(a.end_part)], length) + o;
    return o;
}
// Seed-local bounds of every part, rest point and trigger box at a cable length (no yaw).
inline void extent(const Assembly &a, double length, Vec3 &lo, Vec3 &hi)
{
    lo = hi = Vec3{};
    auto add = [&](Vec3 v) {
        lo = {std::min(lo.x, v.x), std::min(lo.y, v.y), std::min(lo.z, v.z)};
        hi = {std::max(hi.x, v.x), std::max(hi.y, v.y), std::max(hi.z, v.z)};
    };
    for (std::size_t i = 0; i < a.parts.size(); ++i)
    {
        const auto c = part_local(a, i, length);
        add(c);
        // box_half bounds the hulls in the frame they were measured in, so it covers both part kinds.
        if (a.parts[i].box)
        {
            add(c - a.parts[i].box_half);
            add(c + a.parts[i].box_half);
        }
        if (const auto *t = at_length(a.parts[i].rest, length))
            for (const auto &pt : t->points)
                add(pt.second);
    }
}
} // namespace rsr::map::assemblies
