// Original reviewable geometry-derived cover proposals; no game code is used.
#include "modules/ReBuild/map_cover_candidates.hpp"
#include "formats/map_navmesh.hpp"
#include "foundation/map_parallel.hpp"
#include "modules/ReBuild/map_ai_graph_format.hpp"
#include "modules/ReBuild/map_compiler/original_helpers/collision_hull_tree.h"
#include <limits>
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <sstream>
#include <locale>
#include <set>
#include <tuple>
#include <stdexcept>
namespace rsr::map
{
namespace
{
void need(bool pass, const char *why)
{
    if (!pass)
        throw std::runtime_error(why);
}
bool finite(Vec3 p)
{
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) &&
           std::max({std::abs(p.x), std::abs(p.y), std::abs(p.z)}) <= 1e7;
}
struct Budget
{
    const CoverCandidateOptions &o;
    std::atomic_size_t used{};
    void step()
    {
        const auto n = used.fetch_add(1, std::memory_order_relaxed);
        need(n < o.work_limit, "Cover candidate query work budget exhausted; restrict floors or increase spacing");
        if ((n & 255) == 0)
            need(!o.cancel || !o.cancel->load(std::memory_order_relaxed), "Cover candidate generation cancelled");
    }
};
struct Hit
{
    double distance{};
    std::size_t triangle{};
    Vec3 normal{};
};
std::optional<Hit> trace(const CompileResult &scene, Vec3 origin, Vec3 dir, double extent, Budget &budget)
{
    if (scene.collision_bvh.empty())
        return {};
    std::array<std::uint32_t, 256> pending{};
    std::size_t count = 1;
    double closest = extent;
    std::optional<Hit> result;
    const double start[] = {origin.x, origin.y, origin.z}, direction[] = {dir.x, dir.y, dir.z};
    while (count)
    {
        budget.step();
        auto index = pending[--count];
        need(index < scene.collision_bvh.size(), "Invalid cover trace BVH node");
        const auto &node = scene.collision_bvh[index];
        const int types[] = {node.childType0, node.childType1, node.childType2, node.childType3};
        const std::uint32_t children[] = {node.index0, node.index1, node.index2, node.index3};
        for (unsigned slot = 0; slot < 4; ++slot)
        {
            if (types[slot] == 1)
                continue;
            double near_t = 0, far_t = closest;
            bool admitted = true;
            for (unsigned axis = 0; axis < 3; ++axis)
            {
                double low = node.bounds[axis * 8 + slot] * scene.collision_quantum,
                       high = node.bounds[axis * 8 + 4 + slot] * scene.collision_quantum;
                if (std::abs(direction[axis]) < 1e-14)
                {
                    if (start[axis] < low || start[axis] > high)
                    {
                        admitted = false;
                        break;
                    }
                }
                else
                {
                    double a = (low - start[axis]) / direction[axis], b = (high - start[axis]) / direction[axis];
                    if (a > b)
                        std::swap(a, b);
                    near_t = std::max(near_t, a);
                    far_t = std::min(far_t, b);
                    if (near_t > far_t)
                    {
                        admitted = false;
                        break;
                    }
                }
            }
            if (!admitted)
                continue;
            if (types[slot] == 0)
            {
                need(count < pending.size(), "Cover trace BVH stack budget exhausted");
                pending[count++] = children[slot];
                continue;
            }
            need(children[slot] < scene.collision_primitives.size(), "Invalid cover trace primitive");
            const auto &primitive = scene.collision_primitives[children[slot]];
            need(primitive.first_triangle <= scene.world_triangles.size() &&
                     primitive.triangle_count <= scene.world_triangles.size() - primitive.first_triangle,
                 "Invalid cover trace triangle range");
            for (std::size_t i = primitive.first_triangle; i < primitive.first_triangle + primitive.triangle_count; ++i)
            {
                budget.step();
                const auto &t = scene.world_triangles[i];
                const auto a = t.vertices[0].position, e1 = t.vertices[1].position - a, e2 = t.vertices[2].position - a,
                           h = cross(dir, e2);
                const double det = dot(e1, h);
                if (std::abs(det) < 1e-12)
                    continue;
                const auto offset = origin - a;
                const double u = dot(offset, h) / det;
                if (u < -1e-9 || u > 1 + 1e-9)
                    continue;
                const auto q = cross(offset, e1);
                const double v = dot(dir, q) / det;
                if (v < -1e-9 || u + v > 1 + 1e-9)
                    continue;
                const double d = dot(e2, q) / det;
                if (d > 1e-5 && d < closest)
                {
                    closest = d;
                    auto normal = normalized(cross(e1, e2));
                    if (dot(normal, t.vertices[0].normal) < 0)
                        normal = normal * -1;
                    result = Hit{d, i, normal};
                }
            }
        }
    }
    return result;
}
struct Sample
{
    Vec3 origin;
    ObjectId floor;
};
struct Decision
{
    std::optional<CoverCandidate> candidate;
    unsigned reason{};
};
std::array<Vec3, 8> directions()
{
    std::array<Vec3, 8> d;
    for (unsigned i = 0; i < 8; ++i)
    {
        const double a = i * 6.283185307179586 / 8;
        d[i] = {cos(a), sin(a), 0};
    }
    return d;
}
bool cover_class(std::string_view cls)
{
    return cls == "info_node_cover_stand" || cls == "info_node_cover_crouch" || cls == "info_node_cover_vantage";
}
}
bool admit_cover_candidate_source(const Document &d, std::size_t requested, std::string &error)
{
    error.clear();
    try
    {
        const auto budget = map_memory_budget(requested);
        need(budget >= 1024 * 1024, "Cover source memory budget must be at least 1 MiB");
        std::size_t used = 16384;
        auto add = [&](std::size_t n) {
            need(n <= budget / 8 - used, "Cover source snapshot exceeds one-eighth of memory budget");
            used += n;
        };
        add(d.projected_sky.objects.size() * sizeof(ObjectId) + 64);
        add(d.entities.size() * sizeof(Entity));
        add(d.terrains.size() * sizeof(TerrainMesh));
        for (const auto &e : d.entities)
        {
            add(e.properties.size() * sizeof(std::pair<std::string, std::string>));
            add(e.brushes.size() * sizeof(Brush));
            for (const auto &[key, value] : e.properties)
            {
                add(key.size());
                add(value.size());
                add(64);
            }
            for (const auto &b : e.brushes)
            {
                add(b.faces.size() * sizeof(Face));
                for (const auto &f : b.faces)
                {
                    add(f.material.size());
                    add(32);
                }
            }
        }
        for (const auto &mesh : d.terrains)
        {
            need(mesh.vertices.size() <= 262144 && mesh.triangles.size() <= 262144 && mesh.materials.size() <= 65536,
                 "Cover source terrain collection budget exceeded");
            add(mesh.vertices.size() * sizeof(TerrainVertex));
            add(mesh.triangles.size() * sizeof(TerrainTriangle));
            add(mesh.materials.size() * sizeof(std::string));
            for (const auto &material : mesh.materials)
            {
                add(material.size());
                add(32);
            }
        }
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool generate_cover_candidates(const Document &source, const CoverCandidateOptions &requested,
                               CoverCandidateResult &output, std::string &error)
{
    error.clear();
    try
    {
        CoverCandidateOptions o = requested;
        o.memory_budget = map_memory_budget(o.memory_budget);
        const std::size_t per_sample =
                              2 * sizeof(Sample) + 2 * sizeof(Decision) + 128 + 2 * sizeof(CoverCandidate) + 64,
                          fixed = o.floor_objects.size() * 64 + 1024u * 1024u;
        if (!o.sample_limit)
            o.sample_limit = o.memory_budget / 8 > fixed ? (o.memory_budget / 8 - fixed) / per_sample : 0;
        if (!o.candidate_limit)
            o.candidate_limit = o.sample_limit;
        if (!o.work_limit)
            o.work_limit = (std::numeric_limits<std::size_t>::max)();
        if (!admit_cover_candidate_source(source, o.memory_budget, error))
            return false;
        for (double n : {o.spacing, o.radius, o.body_height, o.low_probe, o.high_probe, o.wall_reach, o.support_step})
            need(std::isfinite(n), "Cover candidate parameters must be finite");
        const auto hulls = map_navmesh_hull_specs();
        need(!hulls.empty(), "Cover analysis needs the navmesh hull table");
        float rmin = hulls[0].radius, rmax = rmin, hmin = hulls[0].height, hmax = hmin, climb = hulls[0].climb;
        for (const auto &h : hulls)
        {
            rmin = (std::min)(rmin, h.radius);
            rmax = (std::max)(rmax, h.radius);
            hmin = (std::min)(hmin, h.height);
            hmax = (std::max)(hmax, h.height);
            climb = (std::max)(climb, h.climb);
        }
        need(
            o.spacing > 0 && o.radius >= rmin && o.radius <= rmax && o.body_height >= hmin && o.body_height <= hmax &&
                o.low_probe > 0 && o.low_probe < o.high_probe && o.high_probe <= o.body_height &&
                o.wall_reach > o.radius && o.support_step >= 0 && o.support_step <= climb,
            "Cover radius, body height and step must lie within the navmesh hull range; probes below body height, "
            "reach beyond the radius");
        need(o.sample_limit && o.candidate_limit && o.work_limit, "Cover candidate work/count budget is invalid");
        const auto probe_bytes = o.sample_limit * (2 * sizeof(Sample) + 2 * sizeof(Decision) + 128) +
                                 o.candidate_limit * (2 * sizeof(CoverCandidate) + 64) + o.floor_objects.size() * 64 +
                                 1024u * 1024u;
        need(
            probe_bytes <= o.memory_budget / 8,
            "Cover sample/set/decision storage exceeds its one-eighth memory allocation; reduce sample limit or "
            "increase memory budget");
        std::size_t plane_bytes = 0;
        for (const auto &e : source.entities)
            for (const auto &b : e.brushes)
            {
                need(b.faces.size() * 2 * sizeof(CollisionPlane) <= o.memory_budget / 32 - plane_bytes,
                     "Cover compiled plane storage exceeds preflight memory partition");
                plane_bytes += b.faces.size() * 2 * sizeof(CollisionPlane);
            }
        Budget budget{o};
        budget.step();
        CompileOptions co;
        co.plan_lightmap_charts = false;
        co.workers = o.workers;
        co.cancel = o.cancel;
        co.parallel_memory_budget = o.memory_budget / 8;
        // Memory-derived; collision primitives also stay within the signed 24-bit BVH child index.
        co.max_triangles = o.memory_budget / (sizeof(CompileTriangle) * 32);
        co.max_collision_primitives = std::min<std::size_t>(
            ApexCollision::MaxChildIndex,
            o.memory_budget / (32 * (2 * sizeof(CompileCollision) + 2 * sizeof(CompileBvhNode) + 128)));
        co.max_materials = co.max_triangles;
        const auto scene = compile_scene(source, co);
        if (!scene.success)
        {
            std::string detail = "Cannot compile SOLID geometry for cover proposals";
            for (const auto &d : scene.diagnostics)
                if (d.severity == CompileDiagnostic::Severity::Error)
                {
                    detail += ": " + d.message;
                    break;
                }
            throw std::runtime_error(detail);
        }
        std::size_t retained = scene.world_triangles.capacity() * sizeof(CompileTriangle) +
                               scene.decal_triangles.capacity() * sizeof(CompileTriangle) +
                               scene.collision_primitives.capacity() * sizeof(CompileCollision) +
                               scene.collision_bvh.capacity() * sizeof(CompileBvhNode) +
                               scene.materials.capacity() * sizeof(CompileMaterial) +
                               scene.lights.capacity() * sizeof(CompileLight);
        for (const auto &c : scene.collision_primitives)
            retained += c.planes.capacity() * sizeof(CollisionPlane);
        for (const auto &m : scene.materials)
            retained += m.name.capacity() + 32;
        need(retained <= o.memory_budget / 4,
             "Compiled cover geometry/BVH/material capacities exceed their memory partition");
        std::set<ObjectId> floors(o.floor_objects.begin(), o.floor_objects.end());
        std::vector<Sample> samples;
        std::set<std::tuple<std::int64_t, std::int64_t, std::int64_t>> seen;
        CoverCandidateResult result;
        merge_parallel_stats(result.parallel, scene.parallel);
        std::vector<Vec3> existing;
        for (const auto &e : source.entities)
            if (cover_class(e.property("classname")))
            {
                const auto text = e.property("origin");
                std::istringstream in(text);
                in.imbue(std::locale::classic());
                Vec3 origin;
                std::string extra;
                need(bool(in >> origin.x >> origin.y >> origin.z) && !(in >> extra) && finite(origin),
                     "Existing cover has an invalid origin; repair it before generating proposals");
                existing.push_back(origin);
            }
        need(existing.size() <= ain_format().max_hints, "Source exceeds the engine AI hint table (ain.max_hints)");
        for (const auto &t : scene.world_triangles)
        {
            budget.step();
            if (!floors.empty() && !floors.contains(t.object))
                continue;
            const auto a = t.vertices[0].position, b = t.vertices[1].position, c = t.vertices[2].position;
            auto n = normalized(cross(b - a, c - a));
            if (dot(n, t.vertices[0].normal) < 0)
                n = n * -1;
            if (n.z < .7071067811865476)
            {
                ++result.unsupported_floor;
                continue;
            }
            const double minx = std::min({a.x, b.x, c.x}), maxx = std::max({a.x, b.x, c.x}),
                         miny = std::min({a.y, b.y, c.y}), maxy = std::max({a.y, b.y, c.y}),
                         det = (b.y - c.y) * (a.x - c.x) + (c.x - b.x) * (a.y - c.y);
            if (std::abs(det) < 1e-10)
                continue;
            const auto x0 = std::int64_t(std::ceil(minx / o.spacing)), x1 = std::int64_t(std::floor(maxx / o.spacing)),
                       y0 = std::int64_t(std::ceil(miny / o.spacing)), y1 = std::int64_t(std::floor(maxy / o.spacing));
            if (x1 < x0 || y1 < y0)
                continue;
            need(std::uint64_t(x1 - x0 + 1) <= o.work_limit && std::uint64_t(y1 - y0 + 1) <= o.work_limit &&
                     std::uint64_t(x1 - x0 + 1) * std::uint64_t(y1 - y0 + 1) <= o.work_limit,
                 "Floor sampling grid exceeds work admission; restrict floors or increase spacing");
            for (auto y = y0; y <= y1; ++y)
                for (auto x = x0; x <= x1; ++x)
                {
                    budget.step();
                    const double px = x * o.spacing, py = y * o.spacing,
                                 u = ((b.y - c.y) * (px - c.x) + (c.x - b.x) * (py - c.y)) / det,
                                 v = ((c.y - a.y) * (px - c.x) + (a.x - c.x) * (py - c.y)) / det;
                    if (u < -1e-9 || v < -1e-9 || u + v > 1 + 1e-9)
                        continue;
                    Vec3 p{px, py, u * a.z + v * b.z + (1 - u - v) * c.z};
                    if (!seen.emplace(x, y, std::llround(p.z * 1024)).second)
                        continue;
                    need(samples.size() < o.sample_limit,
                         "Cover floor sample limit exceeded; restrict floors or increase spacing");
                    samples.push_back({p, t.object});
                }
        }
        std::sort(samples.begin(), samples.end(), [](const auto &a, const auto &b) {
            return std::tie(a.origin.x, a.origin.y, a.origin.z, a.floor) <
                   std::tie(b.origin.x, b.origin.y, b.origin.z, b.floor);
        });
        result.samples = samples.size();
        need(!samples.empty(), "No sampled walkable SOLID floor found; select a floor or reduce spacing");
        std::vector<Decision> decisions(samples.size());
        const auto dirs = directions();
        ParallelOptions po;
        po.workers = o.workers ? o.workers : (samples.size() < 128 ? 1u : 0u);
        po.memory_budget_bytes = o.memory_budget;
        po.cancel = o.cancel;
        merge_parallel_stats(
            result.parallel, map_parallel_for(samples.size(), po, [&](std::size_t index) {
                const auto &sample = samples[index];
                auto &decision = decisions[index];
                for (auto p : existing)
                {
                    budget.step();
                    if (length(sample.origin - p) < o.spacing * .75)
                    {
                        decision.reason = 4;
                        return;
                    }
                }
                // Sparse support/body probes are an authoring heuristic, not native NPC hull
                // or tactical-cover probes. They conservatively reject edges and ceilings.
                for (unsigned spot = 0; spot <= 8; ++spot)
                {
                    const auto offset = spot ? dirs[spot - 1] * o.radius : Vec3{};
                    auto p = sample.origin + offset;
                    auto support = trace(scene, p + Vec3{0, 0, 20}, {0, 0, -1}, 40, budget);
                    if (!support || support->normal.z < .7071 ||
                        std::abs((p.z + 20 - support->distance) - sample.origin.z) > o.support_step)
                    {
                        decision.reason = 1;
                        return;
                    }
                    if (trace(scene, p + Vec3{0, 0, 2}, {0, 0, 1}, o.body_height - 2, budget))
                    {
                        decision.reason = 2;
                        return;
                    }
                }
                for (auto direction : dirs)
                    for (double height : {8., o.low_probe, o.high_probe})
                        if (trace(scene, sample.origin + Vec3{0, 0, height}, direction, o.radius + 2, budget))
                        {
                            decision.reason = 2;
                            return;
                        }
                std::optional<CoverCandidate> best;
                for (auto direction : dirs)
                {
                    auto low = trace(scene, sample.origin + Vec3{0, 0, o.low_probe}, direction, o.wall_reach, budget);
                    if (!low || low->distance <= o.radius + 4 || std::abs(low->normal.z) > .35 ||
                        dot(low->normal, direction) > -.4)
                        continue;
                    auto high = trace(scene, sample.origin + Vec3{0, 0, o.high_probe}, direction, o.wall_reach, budget);
                    bool standing = high && std::abs(high->normal.z) <= .35 &&
                                    std::abs(high->distance - low->distance) <= 8 && dot(high->normal, direction) < -.4;
                    CoverCandidate candidate{
                        sample.origin, atan2(direction.y, direction.x) * 57.29577951308232, low->distance,
                        sample.floor,  scene.world_triangles[low->triangle].object,         !standing};
                    if (!best || candidate.wall_distance < best->wall_distance)
                        best = candidate;
                }
                if (best)
                    decision.candidate = *best;
                else
                    decision.reason = 3;
            }));
        for (const auto &d : decisions)
        {
            if (d.candidate)
            {
                if (result.candidates.size() < o.candidate_limit)
                    result.candidates.push_back(*d.candidate);
                else
                    ++result.truncated;
            }
            else if (d.reason == 1)
                ++result.missing_support;
            else if (d.reason == 2)
                ++result.blocked_body;
            else if (d.reason == 3)
                ++result.no_wall;
            else if (d.reason == 4)
                ++result.existing_nearby;
        }
        need(!o.cancel || !o.cancel->load(), "Cover candidate generation cancelled");
        result.work = budget.used.load();
        output = std::move(result);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool place_cover_candidates(Editor &editor, std::span<const CoverCandidate> candidates, std::uint64_t revision,
                            std::vector<ObjectId> &output, std::string &error)
{
    error.clear();
    try
    {
        need(editor.revision() == revision, "Map changed since cover analysis; regenerate proposals before placement");
        need(!candidates.empty() && candidates.size() <= 512, "Choose1..512 reviewed cover candidates");
        if (!admit_cover_candidate_source(editor.document(), 512u * 1024u * 1024u, error))
            return false;
        std::size_t hints = 0;
        std::set<std::string> names;
        for (const auto &e : editor.document().entities)
        {
            auto cls = e.property("classname");
            hints += cls.starts_with("info_node") || cls == "info_hint";
            auto name = e.property("targetname");
            std::transform(name.begin(), name.end(), name.begin(),
                           [](unsigned char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : char(c); });
            if (!name.empty())
                names.insert(name);
        }
        need(hints + candidates.size() <= ain_format().max_hints,
             "Reviewed cover batch exceeds the engine AI hint table (ain.max_hints)");
        const auto &source = editor.document();
        need(source.next_id && source.next_id <= max_object_id - candidates.size(),
             "Cover batch exceeds object ID budget");
        Document next = source;
        std::vector<ObjectId> ids;
        ids.reserve(candidates.size());
        for (const auto &c : candidates)
        {
            need(finite(c.origin) && std::isfinite(c.yaw) && std::abs(c.yaw) <= 360,
                 "Invalid reviewed cover position/yaw");
            NpcPointDraft d;
            d.classname = c.crouching ? "info_node_cover_crouch" : "info_node_cover_stand";
            d.origin = c.origin;
            d.angles = {0, c.yaw, 0};
            const auto id = next.next_id++;
            d.targetname = "generated_cover_" + std::to_string(id);
            while (names.contains(d.targetname))
                d.targetname += '_';
            names.insert(d.targetname);
            Entity entity;
            if (!encode_npc_point(d, id, entity, error))
                return false;
            next.entities.push_back(std::move(entity));
            ids.push_back(id);
        }
        if (!editor.apply_document(std::move(next), error))
            return false;
        output = std::move(ids);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
