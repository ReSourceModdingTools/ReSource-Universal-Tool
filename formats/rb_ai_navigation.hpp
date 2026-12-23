#pragma once
#include "formats/map_navmesh.hpp"
#include "formats/map_npc_authoring.hpp"
#include "foundation/rb_profile.hpp"
#include <limits>
#include <algorithm>
#include <sstream>
#include <cmath>
#include <charconv>
namespace rsr::map
{
// Classes and bounds from foundation/profiles/rebuild/ai-navigation.json; hull bits from the
// generator's hull table, traverse activities from map_navmesh.hpp.
// Root motion of a stock traverse sequence, from foundation/profiles/rebuild/ai-traverse-motion.json. Path points are
// distance toward the lower side, offset to the left and height, relative to the link's reference point.
struct TraverseMotion
{
    std::uint32_t hulls{}, tables{};
    unsigned type{}, slot{}; // slot 0 leaves from the start of the link, 1 from its end
    double tolerance{};
    std::string sequence;
    std::vector<Vec3> path;
};
struct AiNavigationProfile
{
    std::string jump_class, exclusion_class, area_class;
    std::vector<std::string> graph_prefixes, graph_names, mover_names;
    float radius_min{}, radius_max{};
    double extent{}, min_length{};
    std::uint32_t all_hulls{};
    // Traverse types by size, in order of preference, and the types each reachability table of a hull may cross.
    struct TraverseType
    {
        unsigned type{};
        std::string name;
        double rise[2]{}, distance[2]{};
    };
    std::vector<TraverseType> traverse_types;
    std::vector<std::vector<std::uint32_t>> traverse_masks; // [hull][table]
    std::vector<TraverseMotion> traverse_motions;
    AiNavigationProfile()
    {
        const auto hulls = map_navmesh_hull_specs().size();
        all_hulls = hulls >= 32 ? 0xffffffffu : (1u << hulls) - 1u;
        const auto *root = rb_profile_json("rebuild/ai-navigation.json");
        if (!root)
            return;
        using namespace rb_profile;
        jump_class = std::string(text(*root, "jump_class"));
        exclusion_class = std::string(text(*root, "exclusion_class"));
        area_class = std::string(text(*root, "area_class"));
        mover_names = strings(member(root, "mover_classes"));
        graph_prefixes = strings(member(member(root, "graph_classes"), "prefixes"));
        graph_names = strings(member(member(root, "graph_classes"), "names"));
        if (const auto *r = member(root, "traversal_radius"))
        {
            radius_min = float(real(*r, "min", 0));
            radius_max = float(real(*r, "max", 0));
        }
        const auto range = [](const rapidjson::Value &row, const char *key, double (&out)[2]) {
            const auto *v = member(&row, key);
            if (!v || !v->IsArray() || v->Size() != 2 || !(*v)[0].IsNumber() || !(*v)[1].IsNumber())
                return false;
            out[0] = (*v)[0].GetDouble(), out[1] = (*v)[1].GetDouble();
            return out[0] <= out[1];
        };
        if (const auto *rows = member(root, "traverse_types"); rows && rows->IsArray())
            for (const auto &row : rows->GetArray())
            {
                TraverseType t;
                t.type = unsigned(real(row, "type", 0));
                t.name = std::string(text(row, "name"));
                if (t.type && t.type < nav_traverse_types && t.type != nav_reserved_traverse &&
                    range(row, "rise", t.rise) && range(row, "distance", t.distance))
                    traverse_types.push_back(std::move(t));
            }
        for (const auto &hull : map_navmesh_hull_specs())
        {
            auto &masks = traverse_masks.emplace_back();
            for (const auto &mask : strings(member(member(root, "traverse_masks"), std::string(hull.name).c_str())))
                masks.push_back(std::uint32_t(std::strtoul(mask.c_str(), nullptr, 0)));
        }
        extent = real(*root, "world_extent", 0);
        min_length = real(*root, "min_traversal_length", 0);
        load_motions();
    }
    void load_motions()
    {
        using namespace rb_profile;
        const auto *root = rb_profile_json("rebuild/ai-traverse-motion.json");
        const auto *types = member(root, "types"), *rows = member(root, "sequences");
        if (!types || !types->IsArray() || !rows || !rows->IsArray())
            return;
        const auto specs = map_navmesh_hull_specs();
        for (const auto &row : rows->GetArray())
        {
            TraverseMotion m;
            m.sequence = std::string(text(row, "sequence"));
            m.tolerance = real(*root, "tolerance", 0);
            const auto named = strings(member(&row, "hulls"));
            for (const auto &spec : specs)
                if (std::find(named.begin(), named.end(), spec.name) != named.end())
                    m.hulls |= 1u << unsigned(spec.hull);
            if (const auto *tables = member(&row, "tables"); tables && tables->IsArray())
                for (const auto &t : tables->GetArray())
                    if (t.IsUint() && t.GetUint() < 32)
                        m.tables |= 1u << t.GetUint();
            if (const auto *path = member(&row, "path"); path && path->IsArray())
                for (const auto &p : path->GetArray())
                    if (p.IsArray() && p.Size() == 3 && p[0].IsNumber() && p[1].IsNumber() && p[2].IsNumber())
                        m.path.push_back({p[0].GetDouble(), p[1].GetDouble(), p[2].GetDouble()});
            if (m.path.size() < 2 || !m.hulls || !m.tables)
                continue;
            const auto activity = text(row, "activity");
            for (const auto &type : types->GetArray())
            {
                const auto played = strings(member(&type, "activities"));
                for (std::size_t slot = 0; slot < played.size() && slot < 2; ++slot)
                    if (played[slot] == activity)
                    {
                        m.type = unsigned(real(type, "type", 0));
                        m.slot = unsigned(slot);
                        traverse_motions.push_back(m);
                    }
            }
        }
    }
    bool graph_class(const std::string &name) const
    {
        for (const auto &p : graph_prefixes)
            if (name.starts_with(p))
                return true;
        for (const auto &n : graph_names)
            if (name == n)
                return true;
        return false;
    }
    // Entities that move (or tell an NPC where to move) over the NavMesh: every NPC class, plus mover_classes.
    bool needs_navmesh(const std::string &name) const
    {
        return npc_actor_class(name) || std::find(mover_names.begin(), mover_names.end(), name) != mover_names.end();
    }
    bool inside(const Vec3 &v) const
    {
        return std::abs(v.x) <= extent && std::abs(v.y) <= extent && std::abs(v.z) <= extent;
    }
};
inline const AiNavigationProfile &ai_navigation_profile()
{
    static const AiNavigationProfile profile;
    return profile;
}
// The type a link gets when none is chosen (traverse_type 0): the first whose stock range holds the link's height
// difference and length, else the one it misses by the least.
inline unsigned nav_traverse_type(const Vec3 &start, const Vec3 &end)
{
    const double rise = std::abs(end.z - start.z), distance = length(end - start);
    const auto miss = [](double v, const double (&range)[2]) {
        return v < range[0] ? range[0] - v : v > range[1] ? v - range[1] : 0.0;
    };
    unsigned best = 0;
    double least = 0;
    for (const auto &t : ai_navigation_profile().traverse_types)
        if (const double m = miss(rise, t.rise) + miss(distance, t.distance); !best || m < least)
            best = t.type, least = m;
    return best;
}
inline unsigned nav_link_type(const NavTraversal &link)
{
    return link.traverse_type ? link.traverse_type : nav_traverse_type(link.start, link.end);
}
// Whether NPCs that use this reachability table of the hull can cross links of the type.
inline bool nav_table_crosses(std::size_t hull, std::size_t table, unsigned type)
{
    const auto &masks = ai_navigation_profile().traverse_masks;
    return hull >= masks.size() || table >= masks[hull].size() || (masks[hull][table] >> type & 1u);
}
// Tallest link any NPC of the hull can cross between 2 floors `reach` apart on the plan: the largest rise whose length
// is still in the range of a type that a table of the hull may cross.
inline double nav_climb_height(std::size_t hull, double reach)
{
    double height = 0;
    const auto &p = ai_navigation_profile();
    if (hull >= p.traverse_masks.size())
        return 0;
    for (const auto &t : p.traverse_types)
    {
        if (std::hypot(reach, t.rise[1]) < t.distance[0] || std::hypot(reach, t.rise[0]) > t.distance[1])
            continue;
        for (std::size_t table = 0; table < p.traverse_masks[hull].size(); ++table)
            if (nav_table_crosses(hull, table, t.type))
                height = std::max(height, std::min(t.rise[1], std::sqrt(std::max(0.0, t.distance[1] * t.distance[1] -
                                                                                          reach * reach))));
    }
    return height;
}
inline bool nav_position(const std::string &raw, Vec3 &v)
{
    std::istringstream input(raw);
    input.imbue(std::locale::classic());
    if (!(input >> v.x >> v.y >> v.z))
        return false;
    input >> std::ws;
    return input.eof() && std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
inline bool read_nav_jump(const Entity &e, NavTraversal &jump)
{
    const auto &p = ai_navigation_profile();
    auto field = [&](const char *key, auto &out) {
        auto text = e.property(key);
        if (text.empty())
            return true;
        auto end = text.data() + text.size();
        auto parsed = std::from_chars(text.data(), end, out);
        return parsed.ec == std::errc{} && parsed.ptr == end;
    };
    unsigned both = 0;
    if (!e.brushes.empty() || !nav_position(e.property("origin"), jump.start) ||
        !nav_position(e.property("end"), jump.end))
        return false;
    for (auto v : {jump.start, jump.end})
        if (!p.inside(v))
            return false;
    if (!field("bidirectional", both) || both > 1 || !field("hull_mask", jump.hull_mask) ||
        !field("radius", jump.radius) || !field("traverse_type", jump.traverse_type))
        return false;
    jump.bidirectional = both != 0;
    return jump.hull_mask && (jump.hull_mask & ~p.all_hulls) == 0 && jump.radius >= p.radius_min &&
           jump.radius <= p.radius_max && jump.traverse_type < nav_traverse_types &&
           jump.traverse_type != nav_reserved_traverse && length(jump.end - jump.start) > p.min_length;
}
inline bool read_nav_exclusion(const Entity &e, NavExclusion &box)
{
    const auto &p = ai_navigation_profile();
    Vec3 origin, lo, hi;
    if (!e.brushes.empty() || !nav_position(e.property("origin"), origin) || !nav_position(e.property("mins"), lo) ||
        !nav_position(e.property("maxs"), hi))
        return false;
    if (!(lo.x < hi.x && lo.y < hi.y && lo.z < hi.z))
        return false;
    box.bounds = {origin + lo, origin + hi};
    for (auto v : {box.bounds.minimum, box.bounds.maximum})
        if (!p.inside(v))
            return false;
    box.hull_mask = p.all_hulls;
    auto mask = e.property("hull_mask");
    if (mask.empty())
        return true;
    auto end = mask.data() + mask.size();
    auto parsed = std::from_chars(mask.data(), end, box.hull_mask);
    return parsed.ec == std::errc{} && parsed.ptr == end && box.hull_mask > 0 && (box.hull_mask & ~p.all_hulls) == 0;
}
// The 4 sides of an NPC area as exclusions, so its floor is an island of the NavMesh no path leaves. They are as
// thick as the smallest hull's radius, so what stands right beside the area keeps its NavMesh. No jump crosses them:
// the traverse search refuses links that pass an exclusion. Only NPC paths see them: players walk through.
inline void nav_area_walls(const CompileBounds &area, std::uint32_t hulls, std::vector<NavExclusion> &out)
{
    double t = std::numeric_limits<double>::max();
    for (const auto &spec : map_navmesh_hull_specs())
        t = std::min(t, double(spec.radius));
    const auto &a = area.minimum, &b = area.maximum;
    const CompileBounds walls[] = {{{a.x - t, a.y - t, a.z}, {a.x, b.y + t, b.z}},
                                   {{b.x, a.y - t, a.z}, {b.x + t, b.y + t, b.z}},
                                   {{a.x, a.y - t, a.z}, {b.x, a.y, b.z}},
                                   {{a.x, b.y, a.z}, {b.x, b.y + t, b.z}}};
    for (const auto &w : walls)
        out.push_back({w, hulls});
}
inline bool collect_ai_navigation(const Document &doc, NavMeshOptions &options, bool &graph, std::string &error)
{
    const auto &p = ai_navigation_profile();
    for (const auto &e : doc.entities)
    {
        auto name = rsr::lower(e.property("classname"));
        if (p.graph_class(name))
            graph = true;
        const auto editor_class = rsr::lower(e.property("editorclass"));
        if (options.required_by.empty())
            for (const auto &c : {name, editor_class})
                if (!c.empty() && p.needs_navmesh(c))
                {
                    options.required_by = c;
                    break;
                }
        if (!p.area_class.empty() && name == p.area_class)
        {
            NavExclusion area;
            if (!read_nav_exclusion(e, area))
            {
                error = "NPC area " + std::to_string(e.id) + " requires origin and ordered local mins/maxs.";
                return false;
            }
            nav_area_walls(area.bounds, area.hull_mask, options.exclusions);
            continue;
        }
        if (!p.jump_class.empty() && name == p.jump_class)
        {
            NavTraversal link;
            if (!read_nav_jump(e, link))
            {
                error = "Invalid traversal " + std::to_string(e.id) + ". Set distinct world endpoints, radius " +
                        std::to_string(int(p.radius_min)) + "-" + std::to_string(int(p.radius_max)) + ", mask 1-" +
                        std::to_string(p.all_hulls) + ", direction 0/1 and activity 0-" +
                        std::to_string(nav_traverse_types - 1) + " excluding " + std::to_string(nav_reserved_traverse) +
                        ".";
                return false;
            }
            options.traversals.push_back(link);
        }
        if (p.exclusion_class.empty() || name != p.exclusion_class)
            continue;
        NavExclusion box;
        if (!read_nav_exclusion(e, box))
        {
            error = "NavMesh exclusion " + std::to_string(e.id) +
                    " requires origin, ordered local mins/maxs and hull mask 1-" + std::to_string(p.all_hulls) + ".";
            return false;
        }
        options.exclusions.push_back(box);
    }
    collect_nav_props(doc, options);
    return true;
}
// What a build of this map bakes: collect_ai_navigation, plus the NavMesh and hulls its entities and AI graph need on
// top of the ones the caller asked for (navmesh, graph and options.hull_mask on entry).
inline bool select_ai_navigation(const Document &doc, NavMeshOptions &options, bool &navmesh, bool &graph,
                                 std::string &error)
{
    if (!collect_ai_navigation(doc, options, graph, error))
        return false;
    if (!options.required_by.empty())
        options.hull_mask = ai_navigation_profile().all_hulls;
    else if (graph)
        options.hull_mask |= 1u << unsigned(NavHull::Large);
    navmesh |= !options.required_by.empty() || graph || !options.exclusions.empty() || !options.traversals.empty();
    return true;
}
}
