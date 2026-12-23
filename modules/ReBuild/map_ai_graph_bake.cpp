// S3 AIN57 baker. Authored topology uses the SDK ai_networkmanager.cpp wire order.
#include "modules/ReBuild/map_ai_graph_bake.hpp"
#include "modules/ReBuild/map_ai_graph_entities.hpp"
#include "formats/map_bsp.hpp"
#include "modules/ReBuild/map_navigation_contents.hpp"
#include "formats/map_spawn_markers.hpp"
#include "foundation/core.hpp"
#include "formats/rb_ai_navigation.hpp"
#include "modules/ReBuild/map_ai_graph_format.hpp"
#include "foundation/map_parallel.hpp"
#include <array>
#include <bit>
#include <exception>
#include <optional>
#include <charconv>
#include <cmath>
#include <map>
#include <numbers>
#include <algorithm>
#include <locale>
#include <set>
#include <sstream>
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
std::string lower(std::string s)
{
    for (char &c : s)
        if (c >= 'A' && c <= 'Z')
            c = char(c + 32);
    return s;
}
constexpr auto crc_table()
{
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t n = 0; n < 256; ++n)
    {
        auto state = n;
        for (unsigned bit = 0; bit < 8; ++bit)
            state = (state >> 1) ^ ((0u - (state & 1u)) & 0xedb88320u);
        table[n] = state;
    }
    return table;
}
constexpr auto table = crc_table();
void cancelled(const std::atomic_bool *cancel)
{
    need(!cancel || !cancel->load(std::memory_order_relaxed), "AI graph bake cancelled");
}
using Triple = std::array<double, 3>;
Triple vector_value(std::string_view value, double bound)
{
    need(!value.empty(), "AI graph requires a 3-component vector");
    std::istringstream in{std::string(value)};
    in.imbue(std::locale::classic());
    Triple v{};
    std::string extra;
    need(bool(in >> v[0] >> v[1] >> v[2]) && !(in >> extra), "AI graph requires exactly 3 numeric components");
    for (double n : v)
        need(std::isfinite(n) && std::abs(n) <= bound, "AI graph vector exceeds finite coordinate range");
    return v;
}
int integer(std::string_view value, const char *why)
{
    need(!value.empty(), why);
    int n{};
    auto result = std::from_chars(value.data(), value.data() + value.size(), n);
    need(result.ec == std::errc{} && result.ptr == value.data() + value.size(), why);
    return n;
}
void put32(AiGraphBytes &out, std::uint32_t n)
{
    for (unsigned shift = 0; shift < 32; shift += 8)
        out.push_back(static_cast<std::uint8_t>(n >> shift));
}
void put_float(AiGraphBytes &out, double n)
{
    put32(out, std::bit_cast<std::uint32_t>(static_cast<float>(n)));
}
void put_traverse(AiGraphBytes &out, const Triple &angles, int type)
{
    need(type >= 0 && type <= 31, "traverseType must be 0..31");
    // Source pitch/yaw/roll in degrees, ZYX rotation, disk order x y z w.
    constexpr double half = std::numbers::pi / 360.;
    const auto p = angles[0] * half, y = angles[1] * half, r = angles[2] * half;
    const auto sp = std::sin(p), cp = std::cos(p), sy = std::sin(y), cy = std::cos(y), sr = std::sin(r),
               cr = std::cos(r);
    put_float(out, sr * cp * cy - cr * sp * sy);
    put_float(out, cr * sp * cy + sr * cp * sy);
    put_float(out, cr * cp * sy - sr * sp * cy);
    put_float(out, cr * cp * cy + sr * sp * sy);
    put32(out, static_cast<std::uint32_t>(type));
}
struct PathNode
{
    Vec3 position;
    std::uint8_t type;
    bool skip_auto;
};
struct PathLink
{
    int from, to;
    std::string_view packed;
    unsigned hull_mask;
    std::uint8_t override_move;
};
void unpack(std::string_view hex, std::span<std::uint8_t> bytes)
{
    need(hex.size() == bytes.size() * 2, "Imported AIN record length mismatch");
    auto nibble = [](char c) -> unsigned {
        if (c >= '0' && c <= '9')
            return unsigned(c - '0');
        if (c >= 'a' && c <= 'f')
            return unsigned(c - 'a' + 10);
        if (c >= 'A' && c <= 'F')
            return unsigned(c - 'A' + 10);
        throw std::runtime_error("Malformed imported AIN record");
    };
    for (std::size_t i = 0; i < bytes.size(); ++i)
        bytes[i] = std::uint8_t(nibble(hex[2 * i]) * 16 + nibble(hex[2 * i + 1]));
}
unsigned flags_of(const AiGraphEntityRecord &entity)
{
    auto v = entity.field("spawnflags");
    if (v.empty())
        return 0;
    unsigned flags{};
    auto r = std::from_chars(v.data(), v.data() + v.size(), flags);
    need(r.ec == std::errc{} && r.ptr == v.data() + v.size(), "Invalid AI spawnflags");
    return flags;
}
struct ActorHull
{
    double radius, height, step;
};
// Same order and dimensions as the Recast profiles in map_navmesh.cpp.
constexpr ActorHull actor_hulls[] = {{16, 72, 18}, {40, 72, 18}, {48, 150, 32}, {60, 235, 80}, {80, 235, 80}};
struct Triangle
{
    Vec3 a, b, c;
    bool converted{};
};
struct Box
{
    Vec3 lo, hi;
};
bool overlaps(const Box &a, const Box &b)
{
    return a.lo.x <= b.hi.x && a.hi.x >= b.lo.x && a.lo.y <= b.hi.y && a.hi.y >= b.lo.y && a.lo.z <= b.hi.z &&
           a.hi.z >= b.lo.z;
}
Box range(Vec3 a, Vec3 b, Vec3 half)
{
    return {Vec3{std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)} - half,
            Vec3{std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)} + half};
}
// Continuous box/triangle separating-axis test. Clip the shared time interval
// on each axis, so thin walls cannot vanish between samples.
bool sweep(const Triangle &tri, Vec3 start, Vec3 delta, Vec3 half)
{
    const Vec3 a = tri.a - start, b = tri.b - start, c = tri.c - start;
    double entry = 0, exit = 1;
    auto clip = [&](Vec3 axis) {
        double radius = std::abs(axis.x) * half.x + std::abs(axis.y) * half.y + std::abs(axis.z) * half.z;
        double x = dot(axis, a), y = dot(axis, b), z = dot(axis, c);
        double lo = std::min({x, y, z}) - radius, hi = std::max({x, y, z}) + radius;
        double speed = dot(axis, delta);
        if (std::abs(speed) < 1e-10)
            return lo <= 0 && hi >= 0;
        lo /= speed;
        hi /= speed;
        if (lo > hi)
            std::swap(lo, hi);
        entry = std::max(entry, lo);
        exit = std::min(exit, hi);
        return entry <= exit;
    };
    if (!clip({1, 0, 0}) || !clip({0, 1, 0}) || !clip({0, 0, 1}) || !clip(cross(b - a, c - a)))
        return false;
    for (Vec3 e : {b - a, c - b, a - c})
        if (!clip({0, e.z, -e.y}) || !clip({-e.z, 0, e.x}) || !clip({e.y, -e.x, 0}))
            return false;
    return true;
}
struct Corridor
{
    std::vector<Triangle> triangles;
    std::vector<Box> obstacles, titan_clip;
    // Converted ground markers can be placed above the physical floor.
    // Resolve feet against the uppermost upward face within one 32-unit
    // placement offset. Keep authored and imported AIN coordinates intact.
    Vec3 ground_contact(Vec3 p) const
    {
        double floor = p.z - 32.;
        bool found = false;
        for (const auto &tri : triangles)
        {
            if (!tri.converted)
                continue;
            Vec3 e = tri.b - tri.a, f = tri.c - tri.a, n = cross(e, f);
            if (n.z < 1e-8 || n.z * n.z < .49 * dot(n, n))
                continue;
            auto r = p - tri.a;
            double u = (r.x * f.y - r.y * f.x) / n.z, v = (e.x * r.y - e.y * r.x) / n.z;
            if (u < -.00001 || v < -.00001 || u + v > 1.00001)
                continue;
            double z = tri.a.z + e.z * u + f.z * v;
            if (z >= floor && z <= p.z + .25)
            {
                floor = z;
                found = true;
            }
        }
        if (found)
            p.z = floor;
        return p;
    }
    // Check floor continuity at 8-unit spacing, including both endpoints.
    bool supported(Vec3 a, Vec3 delta, double tolerance) const
    {
        const auto steps = std::max(1, int(std::ceil(std::hypot(delta.x, delta.y) / 8.)));
        if (steps > 8192)
            return false;
        std::vector<double> heights(std::size_t(steps) + 1, -1e30);
        const double reach = tolerance + .25, low_z = std::min(a.z, a.z + delta.z) - reach,
                     high_z = std::max(a.z, a.z + delta.z) + reach;
        for (const auto &tri : triangles)
        {
            Vec3 e = tri.b - tri.a, f = tri.c - tri.a, n = cross(e, f);
            if ((tri.converted ? n.z : std::abs(n.z)) < 1e-8 || n.z * n.z < .49 * dot(n, n))
                continue;
            // Exact prefilter. A sample passes the barycentric test below only inside the
            // triangle bounds widened by its 1e-5 tolerance; the margin covers that with
            // headroom, so skipped samples are exactly those that could never contribute.
            const double margin =
                1e-4 * (std::abs(e.x) + std::abs(e.y) + std::abs(e.z) + std::abs(f.x) + std::abs(f.y) + std::abs(f.z)) +
                1e-6;
            const Vec3 lo{std::min({tri.a.x, tri.b.x, tri.c.x}) - margin, std::min({tri.a.y, tri.b.y, tri.c.y}) - margin,
                          std::min({tri.a.z, tri.b.z, tri.c.z}) - margin},
                hi{std::max({tri.a.x, tri.b.x, tri.c.x}) + margin, std::max({tri.a.y, tri.b.y, tri.c.y}) + margin,
                   std::max({tri.a.z, tri.b.z, tri.c.z}) + margin};
            if (hi.z < low_z || lo.z > high_z)
                continue;
            double t0 = 0, t1 = 1;
            auto window = [&](double origin, double d, double low, double high) {
                if (std::abs(d) < 1e-9)
                    return origin >= low - 1e-9 && origin <= high + 1e-9;
                double s0 = (low - origin) / d, s1 = (high - origin) / d;
                if (s0 > s1)
                    std::swap(s0, s1);
                t0 = std::max(t0, s0);
                t1 = std::min(t1, s1);
                return t0 <= t1;
            };
            if (!window(a.x, delta.x, lo.x, hi.x) || !window(a.y, delta.y, lo.y, hi.y))
                continue;
            // One extra sample on each side absorbs rounding of the window parameters.
            const int first = std::max(0, int(std::floor(t0 * steps)) - 1),
                      last = std::min(steps, int(std::ceil(t1 * steps)) + 1);
            for (int i = first; i <= last; ++i)
            {
                Vec3 point = a + delta * (double(i) / steps), r = point - tri.a;
                double u = (r.x * f.y - r.y * f.x) / n.z, v = (e.x * r.y - e.y * r.x) / n.z;
                if (u < -.00001 || v < -.00001 || u + v > 1.00001)
                    continue;
                double z = tri.a.z + e.z * u + f.z * v;
                if (std::abs(z - point.z) <= tolerance + .25)
                    heights[i] = std::max(heights[i], z);
            }
        }
        for (int i = 0; i <= steps; ++i)
            if (heights[i] < -1e20 || (i && std::abs(heights[i] - heights[i - 1]) > tolerance + .25))
                return false;
        return true;
    }
    bool traversable(Vec3 a, Vec3 b, const ActorHull &hull, bool air) const
    {
        // Ground origins are feet; air origins are the flying hull's center.
        const double bottom = air ? -hull.height * .5 : hull.step + .25, top = air ? hull.height * .5 : hull.height;
        const Vec3 offset{0, 0, (top + bottom) * .5}, half{hull.radius, hull.radius, (top - bottom) * .5};
        auto bounds = range(a + offset, b + offset, half);
        if (hull.radius >= 60)
            for (const auto &clip : titan_clip)
                if (overlaps(bounds, clip))
                    return false;
        for (auto &obstruction : obstacles)
            if (overlaps(bounds, obstruction))
                return false;
        for (auto &tri : triangles)
            if (sweep(tri, a + offset, b - a, half))
                return false;
        return air || supported(a, b - a, hull.step);
    }
};
// Walk the emitted world's 4-way collision BVH, excluding trigger submodels.
// Decode only float triangle leaves inside the candidate corridor. Prop instances
// conservatively block at their quantized bounds.
struct CollisionWorld
{
    View model, positions, nodes, leaves, contents;
    Vec3 origin;
    double quantum;
    std::size_t base, root;
    const std::atomic_bool *cancel;
    static double scalar(View view, std::size_t at)
    {
        auto value = std::bit_cast<float>(view.u32(at));
        need(std::isfinite(value) && std::abs(value) <= 1e7, "Invalid BSP collision coordinate");
        return value;
    }
    static Vec3 point(View v, std::size_t at) { return {scalar(v, at), scalar(v, at + 4), scalar(v, at + 8)}; }
    CollisionWorld(const bsp::Container &bsp, const std::atomic_bool *token)
        : model{bsp.lumps[14].bytes}, positions{bsp.lumps[3].bytes}, nodes{bsp.lumps[18].bytes},
          leaves{bsp.lumps[19].bytes}, contents{bsp.lumps[16].bytes}, origin(point(model, 48)),
          quantum(scalar(model, 60) * 65536.), base(model.u32(40)), root(model.u32(32)), cancel(token)
    {
        need(quantum > 0 && model.u32(36) == 0 && model.u32(44) == 0 && root < nodes.size() / 64,
             "Unsupported BSP world collision layout for AI links");
    }
    void gather(Corridor &output, Vec3 a, Vec3 b) const
    {
        output.triangles.clear();
        output.obstacles.clear();
        output.titan_clip.clear();
        // Corridor half extent: the widest and tallest hull of the generator hull table.
        static const Vec3 widest = [] {
            Vec3 r{};
            for (const auto &h : map_navmesh_hull_specs())
            {
                r.x = (std::max)(r.x, double(h.radius));
                r.z = (std::max)(r.z, double(h.height));
            }
            r.y = r.x;
            return r;
        }();
        auto bounds = range(a, b, widest);
        const double floor_normal = spawn_markers::profile().check.min_floor_normal;
        std::size_t visited = 0;
        auto visit = [&](auto &&self, std::size_t index, unsigned depth) -> void {
            need(depth < 256 && ++visited <= nodes.size() / 64, "Invalid BSP collision hierarchy during AI bake");
            if ((visited & 255) == 0)
                cancelled(cancel);
            const auto at = index * 64;
            auto mask = contents.u32((nodes.u32(at + 48) & 255) * 4);
            if (!bsp::navigation_surface(mask) && !(mask & 0x220000u))
                return;
            for (unsigned slot = 0; slot < 4; ++slot)
            {
                auto type = (nodes.u32(at + 56 + (slot / 2) * 4) >> (4 * (slot % 2))) & 15;
                if (type == 1)
                    continue;
                auto corner = [&](std::size_t s) {
                    auto component = [&](std::size_t d) {
                        return double(std::int16_t(nodes.u16(at + s + d * 16 + slot * 2))) * quantum;
                    };
                    return origin + Vec3{component(0), component(1), component(2)};
                };
                Box box{corner(0), corner(8)};
                if (!overlaps(bounds, box))
                    continue;
                auto child = std::size_t(nodes.u32(at + 48 + slot * 4) >> 8);
                if (type == 0)
                {
                    self(self, child, depth + 1);
                    continue;
                }
                // A clip NPCs can climb is ground; any other clip blocks as its box.
                const bool climbs = bsp::navigation_climbs(mask) && (type == 4 || type == 8);
                const auto first_triangle = output.triangles.size();
                const auto settle = [&] {
                    if (!climbs || std::any_of(output.triangles.begin() + std::ptrdiff_t(first_triangle),
                                               output.triangles.end(), [&](const Triangle &t) {
                                                   return bsp::navigation_slope(t.a, t.b, t.c, floor_normal);
                                               }))
                        return;
                    output.triangles.resize(first_triangle);
                    output.obstacles.push_back(box);
                };
                if (!climbs && !bsp::navigation_surface(mask))
                {
                    if (mask & 0x20000u)
                        output.obstacles.push_back(box);
                    else if (mask & 0x200000u)
                        output.titan_clip.push_back(box);
                    continue;
                }
                if (type == 8)
                {
                    auto atLeaf = child * 4;
                    const auto packed = leaves.u32(atLeaf);
                    unsigned nv = packed & 255, nf = (packed >> 8) & 255, nb = (packed >> 16) & 255;
                    need(nv >= 4 && nf >= 4 && nb && !(packed >> 24), "Invalid AIN convex collision header");
                    auto center = point(leaves, atLeaf + 4);
                    double scale = scalar(leaves, atLeaf + 16) * 65536.;
                    need(scale > 0, "Invalid AIN convex scale");
                    auto vertex = [&](std::size_t n) {
                        need(n < nv, "Invalid AIN convex index");
                        auto p = atLeaf + 20 + 6 * n;
                        return center + Vec3{double(std::int16_t(leaves.u16(p))),
                                             double(std::int16_t(leaves.u16(p + 2))),
                                             double(std::int16_t(leaves.u16(p + 4)))} *
                                            scale;
                    };
                    auto p = atLeaf + 20 + ((6 * nv + 3 * nf + 3u) & ~3u);
                    for (unsigned batch = 0; batch < nb; ++batch)
                    {
                        auto header = leaves.u32(p);
                        p += 4;
                        std::size_t first = (header >> 16) * 1024;
                        for (unsigned n = 0; n <= ((header >> 12) & 15); ++n)
                        {
                            auto word = leaves.u32(p);
                            p += 4;
                            first += word & 2047;
                            output.triangles.push_back({vertex(first), vertex(first + 1 + ((word >> 11) & 511)),
                                                        vertex(first + 1 + ((word >> 20) & 511))});
                        }
                    }
                    settle();
                    continue;
                }
                if (type != 4)
                {
                    output.obstacles.push_back(box);
                    continue;
                }
                auto header = leaves.u32(child * 4);
                std::size_t running = base + (header >> 16) * 1024;
                for (unsigned t = 0; t <= ((header >> 12) & 15); ++t)
                {
                    auto word = leaves.u32(4 * (child + t + 1));
                    running += word & 2047;
                    output.triangles.push_back({point(positions, running * 12),
                                                point(positions, (running + 1 + ((word >> 11) & 511)) * 12),
                                                point(positions, (running + 1 + ((word >> 20) & 511)) * 12)});
                    if (bsp::navigation_reverse_winding(mask))
                    {
                        auto &triangle = output.triangles.back();
                        std::swap(triangle.b, triangle.c);
                        triangle.converted = true;
                    }
                }
                settle();
            }
        };
        visit(visit, root, 0);
    }
};
struct AuthoredTopology
{
    std::map<int, std::size_t> indices;
    std::vector<int> ids;
    std::vector<PathNode> nodes;
    std::vector<PathLink> links;
    void node(int id, const Triple &origin, double yaw, std::uint8_t type, const AiGraphEntityRecord &entity,
              AiGraphBytes &out)
    {
        if (ids.size() >= ain_format().max_path_nodes)
            throw std::runtime_error("The map has more than " + std::to_string(ain_format().max_path_nodes) +
                                     " AI path nodes, the most the game loads. Fix: remove some info_node entities.");
        need(id >= -1, "nodeid must be nonnegative or -1 for automatic assignment");
        if (id >= 0 && !indices.emplace(id, ids.size()).second)
            throw std::runtime_error("Duplicate path nodeid " + std::to_string(id));
        ids.push_back(id);
        const auto base = out.size();
        for (double n : origin)
            put_float(out, n);
        put_float(out, yaw);
        auto packed = entity.field("rb_ain_node");
        auto info = ai_graph_node_info(flags_of(entity));
        if (!packed.empty())
        {
            std::array<std::uint8_t, 68> record{};
            unpack(packed, record);
            out.insert(out.end(), record.begin() + 16, record.end());
            out[base + 36] = type;
        }
        else
        {
            // CAI_Node constructor defaults.
            out.resize(base + 36, 0);
            out.push_back(type);
            put32(out, info);
            out.insert(out.end(), 10, 0);
            out.insert(out.end(), 5, 10);
            put32(out, 0xffffffffu);
            out.resize(base + 68, 0);
        }
        nodes.push_back({{origin[0], origin[1], origin[2]}, type, !packed.empty() || bool(info & 0x80000000u)});
    }
    void link(const AiGraphEntityRecord &entity)
    {
        int from = integer(entity.field("startnode"), "info_node_link needs a startnode ID");
        int to = integer(entity.field("endnode"), "info_node_link needs an endnode ID");
        need(from >= 0 && to >= 0 && from != to, "Link must connect distinct nonnegative editor node IDs");
        auto type = entity.field("linktype");
        links.push_back({from, to, entity.field("rb_ain_link"), flags_of(entity) & 31,
                         std::uint8_t(type.empty() ? 0 : integer(type, "Invalid dynamic linktype"))});
    }
    std::size_t endpoint(int id) const
    {
        auto it = indices.find(id);
        if (it == indices.end())
            throw std::runtime_error("info_node_link references missing explicit nodeid " + std::to_string(id));
        return it->second;
    }
    void finish(AiGraph &graph, const std::atomic_bool *cancel, const bsp::Container *image) const
    {
        int automatic = 1;
        for (int id : ids)
        {
            if (id < 0)
            {
                while (indices.contains(automatic))
                    ++automatic;
                id = automatic++;
            }
            put32(graph.editor_ids, static_cast<std::uint32_t>(id));
        }
        std::optional<CollisionWorld> world;
        if (image && nodes.size() > 1 &&
            (!links.empty() || std::any_of(nodes.begin(), nodes.end(), [](auto &n) { return !n.skip_auto; })))
            world.emplace(*image, cancel);
        using Record = std::array<std::uint8_t, 10>;
        // Link evaluation is a pure function of its endpoints: each gathered corridor
        // contains both endpoints with full hull clearance, so a ground contact resolves
        // identically from any corridor holding that node. That lets corridor gathers and
        // hull sweeps run in parallel; emission order and graph decisions stay serial.
        auto evaluate = [&](std::size_t a, std::size_t b, const PathLink *explicit_link) {
            const auto &from = nodes[a];
            const auto &to = nodes[b];
            Record record{};
            if (explicit_link && !explicit_link->packed.empty())
            {
                unpack(explicit_link->packed, record);
                return record;
            }
            auto move = ai_graph_default_move(from.type, to.type);
            Corridor corridor;
            if (world && move)
                world->gather(corridor, from.position, to.position);
            std::optional<Vec3> contact_a, contact_b;
            auto contact = [&](std::optional<Vec3> &slot, const PathNode &node) {
                if (!slot)
                    slot = node.type == 2 ? corridor.ground_contact(node.position) : node.position;
                return *slot;
            };
            for (unsigned h = 0; h < 5; ++h)
            {
                if (explicit_link && (explicit_link->hull_mask & (1u << h)))
                    record[h + 5] = explicit_link->override_move;
                else if (move && (!world || corridor.traversable(contact(contact_a, from), contact(contact_b, to),
                                                                 actor_hulls[h], move == 4)))
                    record[h + 5] = move;
            }
            return record;
        };
        // Staged evaluation result; a job's exception is rethrown only when the serial
        // pass reaches it, so failures surface in the original order.
        struct Staged
        {
            Record record{};
            std::exception_ptr error;
            bool ready{};
        };
        auto stage = [&](Staged &slot, std::size_t a, std::size_t b, const PathLink *explicit_link) {
            try
            {
                slot.record = evaluate(a, b, explicit_link);
            }
            catch (...)
            {
                slot.error = std::current_exception();
            }
            slot.ready = true;
        };
        auto take = [&](const Staged &slot, std::size_t a, std::size_t b, const PathLink *explicit_link) {
            if (!slot.ready)
                return evaluate(a, b, explicit_link);
            if (slot.error)
                std::rethrow_exception(slot.error);
            return slot.record;
        };
        ParallelOptions parallel;
        parallel.cancel = cancel;
        using Edge = std::pair<std::size_t, std::size_t>;
        std::set<Edge> emitted;
        std::vector<std::vector<std::size_t>> neighbors(nodes.size());
        auto connect = [&](std::size_t a, std::size_t b, const PathLink *explicit_link, const Record &record) {
            const bool moves = std::any_of(record.begin() + 5, record.end(), [](auto m) { return m != 0; });
            // Keep authored disabled links for dynamic activation. A zero mask never
            // grants movement through an obstruction.
            if (!moves && !explicit_link)
                return;
            put32(graph.path_links, static_cast<std::uint32_t>(a | (b << 16)));
            graph.path_links.insert(graph.path_links.end(), record.begin() + 4, record.end());
            emitted.emplace(std::min(a, b), std::max(a, b));
            if (moves)
            {
                neighbors[a].push_back(b);
                neighbors[b].push_back(a);
            }
        };
        {
            std::vector<Edge> ends(links.size());
            std::vector<std::exception_ptr> missing(links.size());
            for (std::size_t k = 0; k < links.size(); ++k)
                try
                {
                    const auto a = endpoint(links[k].from), b = endpoint(links[k].to);
                    ends[k] = {a, b};
                }
                catch (...)
                {
                    missing[k] = std::current_exception();
                }
            std::vector<Staged> staged(links.size());
            if (world)
                map_parallel_for(links.size(), parallel, [&](std::size_t k) {
                    if (!missing[k])
                        stage(staged[k], ends[k].first, ends[k].second, &links[k]);
                });
            for (std::size_t k = 0; k < links.size(); ++k)
            {
                cancelled(cancel);
                if (missing[k])
                    std::rethrow_exception(missing[k]);
                const auto [a, b] = ends[k];
                need(!emitted.contains({std::min(a, b), std::max(a, b)}), "Duplicate bidirectional AI node link");
                connect(a, b, &links[k], take(staged[k], a, b, &links[k]));
            }
        }
        if (!world)
            return;
        // S3 neighbor radii. Separate cell sizes keep air and ground
        // lookups local even on maps with several superimposed navigation layers.
        using Cell = std::array<int, 4>;
        std::map<Cell, std::vector<std::size_t>> grid;
        auto cell = [](const PathNode &n) {
            int r = n.type == 3 ? 1440 : 720;
            return Cell{int(std::floor(n.position.x / r)), int(std::floor(n.position.y / r)),
                        int(std::floor(n.position.z / r)), r};
        };
        for (std::size_t i = 0; i < nodes.size(); ++i)
            if (!nodes[i].skip_auto)
                grid[cell(nodes[i])].push_back(i);
        auto redundant = [&](std::size_t i, Vec3 v, double distance2) {
            for (auto j : neighbors[i])
            {
                auto u = nodes[j].position - nodes[i].position;
                auto d2 = dot(u, u);
                if (d2 > 0 && d2 <= distance2 && dot(u, v) > .92387998 * std::sqrt(d2 * distance2))
                    return true;
            }
            return false;
        };
        auto gather_candidates = [&](std::size_t i, std::vector<std::pair<double, std::size_t>> &candidates) {
            candidates.clear();
            auto [x, y, z, r] = cell(nodes[i]);
            for (int dx = -1; dx <= 1; ++dx)
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dz = -1; dz <= 1; ++dz)
                    {
                        auto bucket = grid.find({x + dx, y + dy, z + dz, r});
                        if (bucket == grid.end())
                            continue;
                        for (auto j : bucket->second)
                        {
                            if (j <= i || !ai_graph_default_move(nodes[i].type, nodes[j].type))
                                continue;
                            auto v = nodes[j].position - nodes[i].position;
                            double d2 = dot(v, v);
                            if (d2 < 1e-8 || d2 > r * r)
                                continue;
                            if (nodes[i].type != 4 && nodes[j].type != 4 && v.x * v.x + v.y * v.y < 1 &&
                                std::abs(v.z) < 30)
                                continue;
                            candidates.emplace_back(d2, j);
                        }
                    }
            // Bound dense neighborhoods without losing deterministic tie breaking.
            const auto limit = std::min<std::size_t>(candidates.size(), 64);
            std::partial_sort(candidates.begin(), candidates.begin() + limit, candidates.end());
            candidates.resize(limit);
        };
        // A candidate is rejected once either endpoint is full, the pair is emitted, or
        // both directions are redundant. Neighbor lists and emitted pairs only grow, so a
        // candidate rejected now stays rejected for the rest of the pass.
        auto rejected = [&](std::size_t i, double d2, std::size_t j) {
            if (neighbors[j].size() >= 16 || emitted.contains({i, j}))
                return true;
            auto v = nodes[j].position - nodes[i].position;
            return redundant(i, v, d2) && redundant(j, v * (-1), d2);
        };
        // Process nodes in blocks of one node per available CPU. Each block speculatively
        // evaluates every candidate still admissible at block start in parallel; the serial
        // pass then makes exactly the original decisions in the original order and only
        // consumes staged records (any unstaged pair is evaluated inline).
        const std::size_t block = std::max<std::size_t>(1, map_available_cpus());
        std::vector<std::vector<std::pair<double, std::size_t>>> lists(block);
        std::vector<std::vector<Staged>> staged(block);
        std::vector<std::pair<std::size_t, std::size_t>> jobs;
        for (std::size_t first = 0; first < nodes.size(); first += block)
        {
            const auto count = std::min(block, nodes.size() - first);
            jobs.clear();
            for (std::size_t local = 0; local < count; ++local)
            {
                const auto i = first + local;
                lists[local].clear();
                staged[local].clear();
                if (nodes[i].skip_auto)
                    continue;
                gather_candidates(i, lists[local]);
                staged[local].resize(lists[local].size());
                if (neighbors[i].size() >= 16)
                    continue;
                for (std::size_t k = 0; k < lists[local].size(); ++k)
                    if (!rejected(i, lists[local][k].first, lists[local][k].second))
                        jobs.emplace_back(local, k);
            }
            map_parallel_for(jobs.size(), parallel, [&](std::size_t n) {
                const auto [local, k] = jobs[n];
                stage(staged[local][k], first + local, lists[local][k].second, nullptr);
            });
            for (std::size_t local = 0; local < count; ++local)
            {
                const auto i = first + local;
                cancelled(cancel);
                if (nodes[i].skip_auto)
                    continue;
                const auto &candidates = lists[local];
                for (std::size_t k = 0; k < candidates.size() && neighbors[i].size() < 16; ++k)
                {
                    auto [d2, j] = candidates[k];
                    if (rejected(i, d2, j))
                        continue;
                    cancelled(cancel);
                    connect(i, j, nullptr, take(staged[local][k], i, j, nullptr));
                }
            }
        }
    }
};
std::uint32_t large_crc(std::span<const std::uint8_t> bytes, const std::atomic_bool *cancel)
{
    std::uint32_t state = 0xffffffffu;
    for (std::size_t begin = 0; begin < bytes.size();)
    {
        cancelled(cancel);
        const auto count = std::min<std::size_t>(65536, bytes.size() - begin);
        for (auto b : bytes.subspan(begin, count))
            state = (state >> 8) ^ table[(state ^ b) & 255];
        begin += count;
    }
    cancelled(cancel);
    return ~state;
}
}
bool bake_manual_cover_graph(std::string_view entities, std::span<const std::uint8_t> large, std::uint32_t revision,
                             AiGraphBytes &output, AiCoverBakeStats &stats, std::string &error,
                             const std::atomic_bool *cancel, const bsp::Container *image)
{
    try
    {
        error.clear();
        cancelled(cancel);
        need(!large.empty() && large.size() <= 512u * 1024u * 1024u,
             "AI graph baking needs bounded matching large-hull NavMesh bytes");
        AiGraphEntityAudit audit;
        auto raw =
            std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(entities.data()), entities.size());
        if (!audit_ai_graph_entities(raw, 0, audit, error))
            return false;
        AiCoverBakeStats next;
        next.crc_entities = audit.checksummed_entities;
        next.map_files_crc = audit.crc;
        next.navmesh_crc = large_crc(large, cancel);
        AiGraph graph;
        AuthoredTopology topology;
        for (const auto &entity : audit.entities)
        {
            cancelled(cancel);
            const auto canonical = lower(entity.classname);
            const bool participant = ai_graph_checksummed_class(canonical) ||
                                     (canonical == ai_graph_schema.runtime_hint && entity.checksummed);
            if (!participant)
                continue;
            // Indoor volumes are hashed here. They are not cover hint records.
            if (canonical == ai_graph_schema.indoor_volume)
            {
                need(entity.checksummed, "Indoor trigger missing from raw AI checksum");
                // The trigger validator checks the complete model and collision payload.
                // Refuse point entities even when the baker is called independently.
                bool model = false, collision = false;
                for (const auto &[key, value] : entity.fields)
                {
                    if (key == "model")
                        model = value.size() > 1 && value.front() == '*' && value != "*0";
                    if (key == "*coll0")
                        collision = !value.empty();
                }
                need(model && collision, "Indoor trigger requires an emitted collision model");
                continue;
            }
            const auto *profile = ai_graph_point_profile(entity.classname);
            if (!profile || !entity.checksummed)
                throw std::runtime_error("Unsupported AI graph participant: " + entity.classname);
            next.profile = "s3-authored-ai-graph-v2";
            if (canonical == ai_graph_schema.link)
            {
                topology.link(entity);
                continue;
            }
            if (canonical == ai_graph_schema.link_controller)
                continue; // runtime control only
            const auto origin = vector_value(entity.field("origin"), ai_navigation_profile().extent);
            Triple angles{};
            int id = -1;
            for (const auto &[key, value] : entity.fields)
            {
                const auto name = lower(key);
                if (name == "angles")
                    angles = vector_value(value, 360);
                else if (name == "nodeid")
                    id = integer(value, "Invalid AI nodeid");
                else if (name == "hinttype")
                {
                    auto hint = integer(value, "Invalid AI hinttype");
                    need(hint >= -32768 && hint <= 32767, "AI hinttype exceeds native short range");
                }
            }
            if (canonical == "traverse")
            {
                need(++next.traverses <= ain_format().max_traverses, "AIN traverses exceed the i16 traverse range");
                put_traverse(graph.traverses, angles,
                             integer(entity.field("traverseType"), "traverse needs an explicit traverseType"));
                continue;
            }
            if (ai_graph_has_hint(entity))
                need(++next.cover_hints <= ain_format().max_hints, "AIN hints exceed the engine hint table (ai-navigation.json ain.max_hints)");
            if (profile->node)
            {
                topology.node(id, origin, angles[1], profile->type, entity, graph.path_nodes);
            }
        }
        topology.finish(graph, cancel, image);
        next.path_nodes = topology.ids.size();
        next.path_links = graph.path_links.size() / 10;
        // Hint metadata remains in the checksummed runtime entity stream.
        graph.map_revision = revision;
        graph.map_files_crc = next.map_files_crc;
        graph.compatibility = -1;
        graph.navmesh_crc = next.navmesh_crc;
        graph.hints.resize(next.cover_hints * 2, 0);
        AiGraphBytes candidate;
        if (!encode_ai_graph(graph, candidate, error))
            return false;
        AiGraphReadback readback;
        if (!validate_ai_graph_bytes(candidate, readback, error))
            return false;
        need(readback.map_revision == revision && readback.map_files_crc == next.map_files_crc &&
                 readback.compatibility == -1 && readback.navmesh_crc == graph.navmesh_crc,
             "Independent AI graph readback disagrees with authored metadata");
        cancelled(cancel);
        output = std::move(candidate);
        stats = std::move(next);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
