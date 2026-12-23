#pragma once
#include "formats/map_compile.hpp"
#include "formats/map_spawn_markers.hpp"
#include "modules/ReBuild/map_tool_contents.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cctype>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace rsr::map
{
// Conservative authoring checks, independent of engine movement settings:
// foundation/profiles/rebuild/spawn-markers.json "spawn_check" (roles in onboarding order).
using SpawnProfile = spawn_markers::SpawnCheck;
inline const SpawnProfile &s3_spawns = spawn_markers::profile().check;

inline Vec3 spawn_vector(const Entity &e, std::string_view key)
{
    std::istringstream input(e.property(key));
    input.imbue(std::locale::classic());
    Vec3 p;
    std::string extra;
    if (!(input >> p.x >> p.y >> p.z) || input >> extra || !std::isfinite(p.x) || !std::isfinite(p.y) ||
        !std::isfinite(p.z))
        throw std::runtime_error("Spawn " + std::to_string(e.id) + " has invalid " + std::string(key));
    return p;
}

// Work on a runtime copy. Preserve explicit spawn sets and never clone I/O or target names.
inline size_t prepare_spawns(Document &runtime, const SpawnProfile &profile, std::vector<size_t> &authored)
{
    if (profile.roles.empty())
        throw std::runtime_error("The spawn marker profile lists no spawn roles");
    std::vector<std::vector<size_t>> groups(profile.roles.size());
    size_t count = 0;
    for (size_t i = 0; i < runtime.entities.size(); ++i)
    {
        const auto &e = runtime.entities[i];
        auto name = e.property("classname");
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        auto role = std::find(profile.roles.begin(), profile.roles.end(), name);
        if (role == profile.roles.end())
            continue;
        ++count;
        spawn_vector(e, "origin");
        if (!e.property("angles").empty())
            spawn_vector(e, "angles");
        groups[role - profile.roles.begin()].push_back(i);
        authored.push_back(i);
    }
    if (!count)
        throw std::runtime_error("Add a player start or human spawn to the map");
    const auto &seeds = *std::find_if(groups.begin(), groups.end(), [](const auto &g) { return !g.empty(); });
    size_t added = 0;
    for (size_t role = 0; role < groups.size(); ++role)
        if (groups[role].empty())
        {
            for (auto index : seeds)
            {
                if (runtime.next_id > max_object_id)
                    throw std::runtime_error("Cannot allocate generated spawn: object IDs exhausted");
                Entity point{};
                point.id = runtime.next_id++;
                point.set_property("classname", profile.roles[role]);
                for (const auto &key : profile.copied_keys)
                {
                    auto value = runtime.entities[index].property(key);
                    if (!value.empty())
                        point.set_property(key, value);
                }
                runtime.entities.push_back(std::move(point));
                ++added;
            }
        }
    return added;
}

// Clip a triangle to the standing footprint, then test its vertical interval.
// A center ray alone would miss low overhangs and thin walls.
inline bool touches_spawn(const CompileTriangle &t, Vec3 p, const SpawnProfile &profile)
{
    std::array<Vec3, 8> a{}, b{};
    size_t n = 3;
    for (size_t i = 0; i < n; ++i)
        a[i] = t.vertices[i].position - p;
    for (Vec3 axis : {Vec3{1, 0, 0}, Vec3{-1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, -1, 0}})
    {
        size_t out = 0;
        for (size_t i = 0; i < n; ++i)
        {
            auto u = a[i], v = a[(i + 1) % n];
            double d = dot(u, axis) - profile.radius, e = dot(v, axis) - profile.radius;
            if (d <= 0)
                b[out++] = u;
            if ((d <= 0) != (e <= 0))
                b[out++] = u + (v - u) * (d / (d - e));
        }
        if (!out)
            return false;
        a = b;
        n = out;
    }
    auto [lo, hi] = std::minmax_element(a.begin(), a.begin() + n, [](Vec3 u, Vec3 v) { return u.z < v.z; });
    return hi->z > 0.01 && lo->z < profile.height;
}

inline void check_spawn(Vec3 p, const CompileResult &scene, const SpawnProfile &profile, ObjectId id)
{
    bool floor = false;
    const auto check = [&](const CompileCollision &hull, const std::vector<CompileTriangle> &triangles) {
        auto lo = hull.bounds.minimum - p, hi = hull.bounds.maximum - p;
        if (lo.x > profile.radius || hi.x < -profile.radius || lo.y > profile.radius || hi.y < -profile.radius ||
            lo.z > profile.height || hi.z < -profile.max_drop)
            return;
        if (!hull.planes.empty() &&
            std::all_of(hull.planes.begin(), hull.planes.end(),
                        [&](const CollisionPlane &plane) { return dot(plane.normal, p) < plane.distance - 0.01; }))
            throw std::runtime_error("Spawn " + std::to_string(id) + " is inside solid " + std::to_string(hull.object));
        for (size_t i = 0; i < hull.triangle_count; ++i)
        {
            const auto &t = triangles.at(hull.first_triangle + i);
            if (touches_spawn(t, p, profile))
                throw std::runtime_error("Spawn " + std::to_string(id) + " intersects object " +
                                         std::to_string(t.object));
            auto a = t.vertices[0].position - p, b = t.vertices[1].position - p, c = t.vertices[2].position - p;
            auto normal = cross(b - a, c - a);
            if (std::abs(normal.z) < 1e-8 || std::abs(normal.z) < profile.min_floor_normal * length(normal))
                continue;
            double z = dot(normal, a) / normal.z;
            if (z > 0.01 || z < -profile.max_drop)
                continue;
            if (cross(a, b).z * normal.z >= 0 && cross(b, c).z * normal.z >= 0 && cross(c, a).z * normal.z >= 0)
                floor = true;
        }
    };
    for (const auto &hull : scene.collision_primitives)
        check(hull, scene.world_triangles);
    for (const auto &clip : scene.clip_volumes)
        if (clip.triangle_count && scene.clip_triangles.at(clip.first_triangle).contents & contents_player_clip)
            check(clip, scene.clip_triangles);
    if (!floor)
        throw std::runtime_error("Spawn " + std::to_string(id) + " has no walkable floor within profile drop limit");
}
}
