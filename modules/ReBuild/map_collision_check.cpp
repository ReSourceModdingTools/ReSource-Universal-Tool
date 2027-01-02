#include "modules/ReBuild/map_collision_check.hpp"
#include "formats/asset_locator.hpp"
#include "formats/collision.hpp"
#include "formats/map_material_names.hpp"
#include "formats/map_navmesh.hpp"
#include "formats/map_static_props.hpp"
#include "formats/material.hpp"
#include "formats/rpak.hpp"
#include "foundation/map_bsp_collision_read.hpp"
#include "foundation/map_parallel.hpp"
#include "modules/ReBuild/map_bsp_split.hpp"
#include "modules/ReBuild/map_entity_partition_header.hpp"
#include "modules/ReBuild/map_surface_types.hpp"
#include "modules/ReBuild/map_world_collision_packet.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <numbers>
#include <set>
#include <sstream>

namespace rsr::map::collision_check
{
namespace
{
namespace col = bsp::collision;
constexpr double inf = std::numeric_limits<double>::infinity();
void need(bool okay, const std::string &why)
{
    if (!okay)
        throw Error(why);
}
Vec3 vec(const col::Point &p)
{
    return {p[0], p[1], p[2]};
}
double axis(const Vec3 &v, unsigned k)
{
    return k == 0 ? v.x : k == 1 ? v.y : v.z;
}
Vec3 unit(const Vec3 &v)
{
    const double l = length(v);
    return l > 0 ? v * (1 / l) : v;
}
std::array<Vec3, 3> angle_axes(const Vec3 &angles)
{
    const double r = std::numbers::pi / 180, sp = std::sin(angles.x * r), cp = std::cos(angles.x * r),
                 sy = std::sin(angles.y * r), cy = std::cos(angles.y * r), sr = std::sin(angles.z * r),
                 cr = std::cos(angles.z * r);
    return {Vec3{cp * cy, cp * sy, -sp}, Vec3{sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, sr * cp},
            Vec3{cr * sp * cy + sr * sy, cr * sp * sy - sr * cy, cr * cp}};
}
// Nodes over boxes, split at the middle of the longest side of the centres.
template <class Bounds>
void build_nodes(std::size_t count, std::vector<std::uint32_t> &order, std::vector<Shape::Node> &nodes,
                 std::size_t leaf, Bounds &&box)
{
    order.resize(count);
    for (std::size_t i = 0; i < count; ++i)
        order[i] = std::uint32_t(i);
    nodes.clear();
    if (!count)
        return;
    nodes.reserve(count * 2);
    nodes.push_back({});
    struct Work
    {
        std::uint32_t node, first, count;
    };
    std::vector<Work> stack{{0, 0, std::uint32_t(count)}};
    while (!stack.empty())
    {
        const auto w = stack.back();
        stack.pop_back();
        Vec3 lo{inf, inf, inf}, hi{-inf, -inf, -inf}, clo = lo, chi = hi;
        for (auto i = w.first; i < w.first + w.count; ++i)
        {
            const Box b = box(order[i]);
            const Vec3 c = (b.mins + b.maxs) * 0.5;
            lo = {std::min(lo.x, b.mins.x), std::min(lo.y, b.mins.y), std::min(lo.z, b.mins.z)};
            hi = {std::max(hi.x, b.maxs.x), std::max(hi.y, b.maxs.y), std::max(hi.z, b.maxs.z)};
            clo = {std::min(clo.x, c.x), std::min(clo.y, c.y), std::min(clo.z, c.z)};
            chi = {std::max(chi.x, c.x), std::max(chi.y, c.y), std::max(chi.z, c.z)};
        }
        auto &n = nodes[w.node];
        for (unsigned k = 0; k < 3; ++k)
        {
            n.mins[k] = std::nextafter(float(axis(lo, k)), -std::numeric_limits<float>::infinity());
            n.maxs[k] = std::nextafter(float(axis(hi, k)), std::numeric_limits<float>::infinity());
        }
        n.first = w.first;
        n.count = w.count;
        if (w.count <= leaf)
            continue;
        const Vec3 d = chi - clo;
        const unsigned k = d.x >= d.y && d.x >= d.z ? 0 : d.y >= d.z ? 1 : 2;
        const auto key = [&](std::uint32_t i) {
            const Box b = box(i);
            return axis(b.mins, k) + axis(b.maxs, k);
        };
        const auto begin = order.begin() + w.first, end = begin + w.count;
        auto split = std::partition(begin, end,
                                    [&](std::uint32_t i) { return key(i) < axis(clo, k) + axis(chi, k); });
        if (split == begin || split == end)
        {
            split = begin + w.count / 2;
            std::nth_element(begin, split, end, [&](std::uint32_t a, std::uint32_t b) { return key(a) < key(b); });
        }
        const auto left = std::uint32_t(split - begin), child = std::uint32_t(nodes.size());
        n.first = child;
        n.count = 0;
        nodes.push_back({});
        nodes.push_back({});
        stack.push_back({child, w.first, left});
        stack.push_back({child + 1, w.first + left, w.count - left});
    }
}
Box face_bounds(const Face &f)
{
    const auto &[a, b, c] = f.points;
    return {{std::min({a.x, b.x, c.x}), std::min({a.y, b.y, c.y}), std::min({a.z, b.z, c.z})},
            {std::max({a.x, b.x, c.x}), std::max({a.y, b.y, c.y}), std::max({a.z, b.z, c.z})}};
}
// Where a line enters a box grown by `grow`, above `limit` when it does not.
double enter(const Shape::Node &n, const Vec3 &from, const Vec3 &step, double grow, double limit)
{
    double in = 0, out = limit;
    for (unsigned k = 0; k < 3; ++k)
    {
        const double s = axis(from, k), d = axis(step, k), lo = n.mins[k] - grow, hi = n.maxs[k] + grow;
        if (d == 0)
        {
            if (s < lo || s > hi)
                return inf;
            continue;
        }
        double a = (lo - s) / d, b = (hi - s) / d;
        if (a > b)
            std::swap(a, b);
        in = std::max(in, a);
        out = std::min(out, b);
    }
    return in <= out ? in : inf;
}
template <class Visit>
void walk_nodes(const std::vector<Shape::Node> &nodes, const Vec3 &from, const Vec3 &step, double grow,
                const double &limit, Visit &&visit)
{
    if (nodes.empty())
        return;
    std::vector<std::uint32_t> stack{0};
    while (!stack.empty())
    {
        const auto &n = nodes[stack.back()];
        stack.pop_back();
        if (enter(n, from, step, grow, limit) > limit)
            continue;
        if (n.count)
            for (auto i = n.first; i < n.first + n.count; ++i)
                visit(i);
        else
        {
            const bool near_first = enter(nodes[n.first], from, step, grow, limit) <=
                                    enter(nodes[n.first + 1], from, step, grow, limit);
            stack.push_back(n.first + (near_first ? 1 : 0));
            stack.push_back(n.first + (near_first ? 0 : 1));
        }
    }
}
bool line_face(const Face &f, const Vec3 &from, const Vec3 &step, double &at, bool &behind)
{
    const Vec3 u = f.points[1] - f.points[0], v = f.points[2] - f.points[0], p = cross(step, v);
    const double det = dot(u, p);
    if (det == 0)
        return false;
    const Vec3 s = from - f.points[0];
    const double a = dot(s, p) / det;
    if (a < 0 || a > 1)
        return false;
    const Vec3 q = cross(s, u);
    const double b = dot(step, q) / det;
    if (b < 0 || a + b > 1)
        return false;
    at = dot(v, q) / det;
    behind = det < 0;
    return at >= 0;
}
// Closest points of 2 segments; the squared distance.
double segments(const Vec3 &p, const Vec3 &q, const Vec3 &a, const Vec3 &b, Vec3 &on_first, Vec3 &on_second)
{
    const Vec3 d = q - p, e = b - a, r = p - a;
    const double dd = dot(d, d), ee = dot(e, e), f = dot(e, r);
    double s = 0, t = 0;
    if (dd <= 1e-18)
        t = ee > 1e-18 ? std::clamp(f / ee, 0.0, 1.0) : 0;
    else
    {
        const double c = dot(d, r);
        if (ee <= 1e-18)
            s = std::clamp(-c / dd, 0.0, 1.0);
        else
        {
            const double g = dot(d, e), den = dd * ee - g * g;
            s = den > 1e-12 * dd * ee ? std::clamp((g * f - c * ee) / den, 0.0, 1.0) : 0;
            t = (g * s + f) / ee;
            if (t < 0 || t > 1)
            {
                t = std::clamp(t, 0.0, 1.0);
                s = std::clamp((g * t - c) / dd, 0.0, 1.0);
            }
        }
    }
    on_first = p + d * s;
    on_second = a + e * t;
    const Vec3 w = on_first - on_second;
    return dot(w, w);
}
// Distance of a segment to a triangle and the direction from the triangle to the segment.
double segment_face(const Face &f, const Vec3 &p, const Vec3 &q, Vec3 &away)
{
    const Vec3 n = cross(f.points[1] - f.points[0], f.points[2] - f.points[0]);
    const double nn = dot(n, n);
    double best = inf;
    const auto inside = [&](const Vec3 &x) {
        for (unsigned k = 0; k < 3; ++k)
            if (dot(cross(f.points[(k + 1) % 3] - f.points[k], x - f.points[k]), n) < 0)
                return false;
        return true;
    };
    if (nn > 0)
    {
        const double a = dot(p - f.points[0], n), b = dot(q - f.points[0], n);
        if ((a < 0) != (b < 0) && inside(p + (q - p) * (a / (a - b))))
        {
            away = unit(n) * (a + b >= 0 ? 1 : -1);
            return 0;
        }
        for (const auto &[x, h] : {std::pair{p, a}, std::pair{q, b}})
            if (const double d = std::abs(h) / std::sqrt(nn); d < best && inside(x - n * (h / nn)))
            {
                best = d;
                away = unit(n) * (h >= 0 ? 1 : -1);
            }
    }
    for (unsigned k = 0; k < 3; ++k)
    {
        Vec3 x, y;
        if (const double d = std::sqrt(segments(p, q, f.points[k], f.points[(k + 1) % 3], x, y)); d < best)
        {
            best = d;
            if (d > 0)
                away = (x - y) * (1 / d);
        }
    }
    return best;
}
struct Found
{
    double at{inf};
    Vec3 normal{};
    const Face *face{};
    bool solid{};
};
bool starts_in_hull(const Shape &shape, const Vec3 &from, std::uint32_t mask)
{
    // The first face of a hull that a line from inside it meets is met from behind.
    std::map<std::int32_t, std::pair<double, bool>> first;
    const Vec3 up{0.013, 0.021, 1e6};
    const double limit = 1;
    walk_nodes(shape.nodes, from, up, 0, limit, [&](std::uint32_t i) {
        const Face &f = shape.faces[i];
        double at;
        bool behind;
        if (f.hull < 0 || !(f.gate & mask) || !line_face(f, from, up, at, behind))
            return;
        auto [row, fresh] = first.try_emplace(f.hull, at, behind);
        if (!fresh && at < row->second.first)
            row->second = {at, behind};
    });
    return std::any_of(first.begin(), first.end(), [](const auto &row) { return row.second.second; });
}
Found trace_shape(const Shape &shape, const Vec3 &from, const Vec3 &step, const Vec3 &up, double radius,
                  double limit, std::uint32_t mask)
{
    Found best;
    best.at = limit;
    if (shape.empty())
        return best;
    if (starts_in_hull(shape, from, mask))
    {
        best.at = 0;
        best.solid = true;
        return best;
    }
    if (radius == 0)
    {
        walk_nodes(shape.nodes, from, step, 0, best.at, [&](std::uint32_t i) {
            const Face &f = shape.faces[i];
            double at;
            bool behind;
            if (!(f.gate & mask) || !line_face(f, from, step, at, behind) || at > best.at ||
                (at == best.at && best.face))
                return;
            best.at = at;
            best.face = &f;
            best.normal = unit(cross(f.points[1] - f.points[0], f.points[2] - f.points[0])) * (behind ? -1 : 1);
            if (dot(best.normal, step) > 0)
                best.normal = best.normal * -1;
        });
        return best;
    }
    const double speed = length(step), reach = radius + length(up);
    walk_nodes(shape.nodes, from, step, reach, best.at, [&](std::uint32_t i) {
        const Face &f = shape.faces[i];
        if (!(f.gate & mask))
            return;
        // Move on by the free distance until the body touches. `touch` is far below what the comparison allows.
        constexpr double touch = 0.001, least = 0.01;
        double at = 0;
        for (;;)
        {
            const Vec3 c = from + step * at;
            Vec3 away{};
            const double free = segment_face(f, c - up, c + up, away) - radius;
            if (free <= touch)
            {
                if (at == 0)
                {
                    best.at = 0;
                    best.face = &f;
                    best.normal = away;
                    best.solid = true;
                }
                else if (at < best.at && dot(away, step) < 0)
                {
                    best.at = at;
                    best.face = &f;
                    best.normal = away;
                }
                return;
            }
            if (speed == 0)
                return;
            at += std::max(free, least) / speed;
            if (at >= best.at)
                return;
        }
    });
    return best;
}
std::string text(std::string_view name)
{
    return std::string(name);
}
bool read_shape(const col::Tree &tree, Shape &out, std::vector<Placed> *props, std::string &error)
{
    std::map<std::uint32_t, std::uint32_t> surfaces; // property row to surface name
    std::vector<std::uint32_t> contents;
    std::int32_t hulls = 0;
    std::string why;
    bool good = true;
    col::Hull hull;
    const auto mask = [&](std::size_t i) { return col::contents_mask(tree, i).value_or(0); };
    const auto add = [&](const col::Primitive &p, std::uint32_t gate, std::int32_t of) {
        const auto row = col::surface_property(tree, p.surface_property);
        if (!row)
        {
            good = false;
            why = "A collision face names a surface the map does not have";
            return;
        }
        auto [at, fresh] = surfaces.try_emplace(p.surface_property, std::uint32_t(out.surfaces.size()));
        if (fresh)
        {
            out.surfaces.push_back('#' + std::to_string(row->id));
            contents.push_back(mask(row->contents_mask));
        }
        Face f;
        f.gate = gate;
        f.contents = contents[at->second];
        f.surface = at->second;
        f.hull = of;
        f.points = {vec(p.corners[0]), vec(p.corners[1]), vec(p.parallelogram ? p.corners[3] : p.corners[2])};
        out.faces.push_back(f);
        if (p.parallelogram)
        {
            f.points = {vec(p.corners[0]), vec(p.corners[3]), vec(p.corners[2])};
            out.faces.push_back(f);
        }
    };
    const bool walked = col::walk(
        tree,
        [&](const col::Leaf &leaf) {
            if (!good)
                return;
            const auto gate = mask(leaf.contents_mask);
            if (leaf.kind == col::Kind::static_prop)
            {
                if (props)
                {
                    const auto row = col::read_static_prop(tree, leaf);
                    auto &p = props->emplace_back();
                    p.kind = Placed::Kind::prop;
                    p.index = row.prop;
                    p.always_high = row.high_detail;
                    p.gate = gate;
                }
            }
            else if (leaf.kind == col::Kind::hull)
            {
                good = col::read_hull(tree, leaf, hull, why);
                if (good)
                    for (const auto &face : hull.faces)
                        add(face, gate, hulls);
                ++hulls;
            }
            else
                good = col::read_primitives(tree, leaf, [&](const col::Primitive &p) { add(p, gate, -1); }, why) && good;
        },
        error);
    if (walked && !good)
        error = why;
    return walked && good;
}
struct ModelShapes
{
    std::shared_ptr<const Shape> low, high;
    std::string problem; // why there is none
    bool read{};
};
// The detail levels of a model, as the game picks them: studio header +0x218, 2 tree numbers, negative = no shape.
ModelShapes model_shapes(const Package &package, const Asset &asset)
{
    ModelShapes out;
    out.read = true;
    const auto block = model_collision_block(package, asset);
    if (block.empty())
    {
        out.problem = "the model has no collision";
        return out;
    }
    const auto v = package.view();
    const auto page = v.u32(asset.header.offset), offset = v.u32(asset.header.offset + 4);
    need(page < package.segments.size(), "Model header is absent");
    const auto studio = package.segments[page].file_offset + offset;
    const std::int16_t levels[2]{std::int16_t(v.u16(studio + 0x218)), std::int16_t(v.u16(studio + 0x21a))};
    std::vector<col::Tree> trees;
    std::string why;
    need(col::block_trees(block, trees, why), why);
    std::shared_ptr<const Shape> made[2];
    for (unsigned k = 0; k < 2; ++k)
    {
        if (levels[k] < 0)
            continue;
        if (k && levels[1] == levels[0])
        {
            made[1] = made[0];
            continue;
        }
        need(std::size_t(levels[k]) < trees.size(), "The model names a collision shape it does not have");
        auto shape = std::make_shared<Shape>();
        need(read_shape(trees[std::size_t(levels[k])], *shape, nullptr, why), why);
        shape->build();
        made[k] = shape;
    }
    out.low = made[0];
    out.high = made[1];
    if (!out.low && !out.high)
        out.problem = "the model names no collision shape";
    return out;
}
// The kept index also knows packages of earlier checks, which this game does not load.
bool among(const fs::path &file, std::span<const fs::path> packages)
{
    const auto plain = [](const fs::path &p) {
        auto text = rsr::lower(path_text(fs::absolute(p).lexically_normal()));
        std::replace(text.begin(), text.end(), '\\', '/');
        while (text.ends_with('/'))
            text.pop_back();
        return text;
    };
    const auto name = plain(file);
    return std::any_of(packages.begin(), packages.end(), [&](const fs::path &p) {
        const auto folder = plain(p);
        return name == folder || name.starts_with(folder + '/');
    });
}
std::size_t package_room(const fs::path &path)
{
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    return ec ? 1 : std::size_t(size) * 3 + 1; // expanded image beside the file
}
std::map<std::string, ModelShapes> read_models(const std::set<std::string> &names, std::span<const fs::path> packages,
                                               const fs::path &cache, std::vector<std::string> &notes)
{
    std::map<std::string, ModelShapes> out;
    if (names.empty())
        return out;
    AssetLocator index(cache);
    std::error_code ec;
    if (fs::exists(cache, ec))
        index.load();
    const auto scanned = index.scan(packages);
    for (const auto &e : scanned.errors)
        notes.push_back("Package not read: " + e);
    if (const auto why = index.persist(); !why.empty())
        notes.push_back("Package index not kept: " + why);
    const std::vector<std::string> wanted(names.begin(), names.end());
    std::vector<std::vector<fs::path>> holders(wanted.size());
    index.each_holder(wanted, [&](std::size_t m, const fs::path &path, std::string_view, std::string_view type) {
        if (type == "mdl_" && among(path, packages))
            holders[m].push_back(path);
    });
    // Every model from its first package; what that cannot give, from the next one.
    for (std::size_t round = 0;; ++round)
    {
        std::map<fs::path, std::vector<std::size_t>> jobs;
        for (std::size_t m = 0; m < wanted.size(); ++m)
            if (!out[wanted[m]].read && round < holders[m].size())
                jobs[holders[m][round]].push_back(m);
        if (jobs.empty())
            break;
        std::vector<std::pair<const fs::path, std::vector<std::size_t>> *> list;
        ParallelOptions work;
        for (auto &job : jobs)
        {
            list.push_back(&job);
            work.bytes_per_worker = std::max(work.bytes_per_worker, package_room(job.first));
        }
        work.bytes_per_worker = std::min(work.bytes_per_worker, map_parallel_max_memory);
        work.memory_budget_bytes = std::clamp(map_memory_budget(0), work.bytes_per_worker, map_parallel_max_memory);
        std::vector<std::vector<std::pair<std::size_t, ModelShapes>>> read(list.size());
        map_parallel_for(list.size(), work, [&](std::size_t j) {
            std::map<std::string, std::size_t> mine;
            for (const auto m : list[j]->second)
                mine[wanted[m]] = m;
            try
            {
                const auto package = open_rpak_metadata(list[j]->first);
                for (const auto &asset : package.assets)
                {
                    const auto at = asset.type == "mdl_" ? mine.find(rsr::lower(asset.name)) : mine.end();
                    if (at == mine.end())
                        continue;
                    try
                    {
                        read[j].push_back({at->second, model_shapes(package, asset)});
                    }
                    catch (const std::exception &e)
                    {
                        read[j].push_back({at->second, {{}, {}, e.what(), false}});
                    }
                }
            }
            catch (const std::exception &e)
            {
                for (const auto m : list[j]->second)
                    read[j].push_back({m, {{}, {}, e.what(), false}});
            }
        });
        for (auto &rows : read)
            for (auto &[m, shapes] : rows)
                out[wanted[m]] = std::move(shapes);
    }
    for (auto &[_, shapes] : out)
        if (!shapes.read && shapes.problem.empty())
            shapes.problem = "no package of the game holds the model";
    return out;
}
// Key and value pairs of entity text.
std::vector<std::vector<std::pair<std::string, std::string>>> entity_rows(std::string_view s)
{
    std::vector<std::vector<std::pair<std::string, std::string>>> out;
    std::vector<std::string> words;
    for (std::size_t i = 0; i < s.size(); ++i)
    {
        if (s[i] == '{')
            words.clear();
        else if (s[i] == '}')
        {
            auto &row = out.emplace_back();
            for (std::size_t k = 0; k + 1 < words.size(); k += 2)
                row.push_back({rsr::lower(words[k]), words[k + 1]});
            words.clear();
        }
        else if (s[i] == '"')
        {
            const auto end = s.find('"', i + 1);
            if (end == s.npos)
                break;
            words.push_back(std::string(s.substr(i + 1, end - i - 1)));
            i = end;
        }
    }
    return out;
}
Vec3 vector_value(const std::string &s)
{
    Vec3 v{};
    std::istringstream in(s);
    in.imbue(std::locale::classic());
    in >> v.x >> v.y >> v.z;
    return v;
}
} // namespace
void Shape::build()
{
    std::vector<std::uint32_t> order;
    std::vector<Box> boxes;
    boxes.reserve(faces.size());
    for (const auto &f : faces)
        boxes.push_back(face_bounds(f));
    build_nodes(faces.size(), order, nodes, 4, [&](std::uint32_t i) { return boxes[i]; });
    std::vector<Face> sorted;
    sorted.reserve(faces.size());
    for (const auto i : order)
        sorted.push_back(faces[i]);
    faces = std::move(sorted);
}
void Scene::build()
{
    for (auto &p : placed)
    {
        Box b{{inf, inf, inf}, {-inf, -inf, -inf}};
        for (const auto *shape : {p.low.get(), p.high.get()})
            if (shape && !shape->nodes.empty())
                for (unsigned corner = 0; corner < 8; ++corner)
                {
                    const auto &n = shape->nodes.front();
                    const Vec3 v{corner & 1 ? n.maxs[0] : n.mins[0], corner & 2 ? n.maxs[1] : n.mins[1],
                                 corner & 4 ? n.maxs[2] : n.mins[2]};
                    const Vec3 w = p.origin + p.axes[0] * (v.x * p.scale) + p.axes[1] * (v.y * p.scale) +
                                   p.axes[2] * (v.z * p.scale);
                    b.mins = {std::min(b.mins.x, w.x), std::min(b.mins.y, w.y), std::min(b.mins.z, w.z)};
                    b.maxs = {std::max(b.maxs.x, w.x), std::max(b.maxs.y, w.y), std::max(b.maxs.z, w.z)};
                }
        p.bounds = b;
    }
    std::erase_if(placed, [](const Placed &p) { return !(p.bounds.mins.x <= p.bounds.maxs.x); });
    build_nodes(placed.size(), order, nodes, 2, [&](std::uint32_t i) { return placed[i].bounds; });
}
Hit Scene::trace(const Query &q) const
{
    Hit best;
    const Vec3 step = q.end - q.start;
    double limit = 1;
    walk_nodes(nodes, q.start, step, q.radius + q.half, limit, [&](std::uint32_t slot) {
        const auto i = order[slot];
        const auto &p = placed[i];
        if (!(p.gate & q.mask) || (p.kind == Placed::Kind::entity && !q.entities) || best.starts_solid)
            return;
        const auto *shape = (p.always_high || q.high_detail ? p.high : p.low).get();
        if (!shape)
            return;
        const auto local = [&](const Vec3 &v) {
            return Vec3{dot(v, p.axes[0]), dot(v, p.axes[1]), dot(v, p.axes[2])} * (1 / p.scale);
        };
        const auto found = trace_shape(*shape, local(q.start - p.origin), local(step), local(Vec3{0, 0, q.half}),
                                       q.radius / p.scale, limit, q.mask);
        if (!found.solid && !found.face)
            return;
        limit = found.at;
        best.fraction = found.at;
        best.starts_solid = found.solid;
        best.placed = std::int32_t(i);
        best.normal = p.axes[0] * found.normal.x + p.axes[1] * found.normal.y + p.axes[2] * found.normal.z;
        if (found.face)
        {
            best.gate = found.face->gate;
            best.contents = found.face->contents;
            best.surface = shape->surfaces[found.face->surface];
        }
    });
    return best;
}
std::vector<Hit> Scene::answers(const Query &q, double slack) const
{
    std::vector<Hit> out{trace(q)};
    const Vec3 d = unit(q.end - q.start), side = unit(cross(d, std::abs(d.z) < 0.9 ? Vec3{0, 0, 1} : Vec3{1, 0, 0})),
               up = cross(side, d);
    const double size = length(q.end - q.start);
    const auto same = [&](const Hit &a, const Hit &b) {
        return a.starts_solid == b.starts_solid && (a.placed < 0) == (b.placed < 0) && a.contents == b.contents &&
               a.gate == b.gate && a.surface == b.surface && std::abs(a.fraction - b.fraction) * size < slack &&
               dot(a.normal, b.normal) > 0.999;
    };
    const auto also = [&](Query moved, const Vec3 &by) {
        moved.start = moved.start + by;
        moved.end = moved.end + by;
        const auto hit = trace(moved);
        if (std::none_of(out.begin(), out.end(), [&](const Hit &h) { return same(h, hit); }))
            out.push_back(hit);
    };
    for (const auto &by : {side * slack, side * -slack, up * slack, up * -slack})
        also(q, by);
    if (q.radius > 0)
        for (const double grow : {slack, -slack})
        {
            Query other = q;
            other.radius = std::max(0.0, q.radius + grow);
            also(other, {});
        }
    return out;
}
bool load_scene(const bsp::Container &image, std::span<const std::vector<std::uint8_t>> entity_files,
                std::span<const fs::path> packages, const fs::path &cache, Scene &out,
                std::vector<std::string> &notes, std::string &error)
{
    try
    {
        out = {};
        const auto lumps = bsp::collision_lumps(image);
        std::string why;
        const auto shape_of = [&](std::size_t model, std::vector<Placed> *props) {
            auto shape = std::make_shared<Shape>();
            col::Tree tree;
            need(col::model_tree(lumps, model, tree, why), why);
            if (!tree.empty())
                need(read_shape(tree, *shape, props, why), why);
            shape->build();
            return shape;
        };
        std::vector<Placed> props;
        auto &world = out.placed.emplace_back();
        world.low = world.high = shape_of(0, &props);
        world.name = "world";
        bsp::StaticPropDictionary rows;
        need(bsp::validate_static_prop_dictionary(image.lumps[0x23].bytes, rows, why,
                                                  bsp::StaticPropFormatPolicy::source_render_subdivisions),
             why);
        std::set<std::string> names;
        std::vector<bool> has(rows.instances.size());
        for (const auto &p : props)
        {
            need(p.index < rows.instances.size(), "A collision leaf names a static prop the map does not have");
            has[p.index] = true;
            names.insert(rsr::lower(rows.instances[p.index].model));
        }
        auto models = read_models(names, packages, cache, notes);
        for (std::size_t i = 0; i < rows.instances.size(); ++i)
        {
            const auto &row = rows.instances[i];
            const bool loaded = bsp::static_prop_solid_loaded(row.solid) && row.solid;
            if (loaded && !has[i])
                out.issues.push_back({"prop-without-collision", "Solid prop has no collision in the map: " + row.model,
                                      std::int64_t(i), row.origin});
            if (!loaded && has[i])
                out.issues.push_back({"prop-not-solid-in-game",
                                      "Prop has collision in the map, but the game does not load its solid value " +
                                          std::to_string(row.solid) + ": " + row.model,
                                      std::int64_t(i), row.origin});
        }
        for (auto &p : props)
        {
            const auto &row = rows.instances[p.index];
            const auto &model = models[rsr::lower(row.model)];
            p.name = row.model;
            p.axes = angle_axes(row.angles);
            p.origin = row.origin;
            p.scale = row.scale;
            p.low = model.low;
            p.high = model.high;
            if (!model.problem.empty())
                out.issues.push_back({"prop-model-without-collision", row.model + ": " + model.problem,
                                      std::int64_t(p.index), row.origin});
            else if (!p.low || !p.high)
                out.issues.push_back({"prop-model-1-shape",
                                      row.model + (p.low ? ": no collision for detailed traces"
                                                         : ": no collision for bodies and plain traces"),
                                      std::int64_t(p.index), row.origin});
            out.placed.push_back(std::move(p));
        }
        const auto &entities = image.lumps[0].bytes;
        auto entity_list = entity_rows({reinterpret_cast<const char *>(entities.data()), entities.size()});
        for (const auto &file : entity_files)
        {
            const auto part = bsp::read_entity_partition_file(file);
            need(part.has_value(), "An entity file beside the map cannot be read");
            auto more = entity_rows(part->body);
            std::move(more.begin(), more.end(), std::back_inserter(entity_list));
        }
        for (const auto &row : entity_list)
        {
            std::string model, classname;
            Vec3 origin{}, angles{};
            for (const auto &[k, v] : row)
                if (k == "model")
                    model = v;
                else if (k == "classname")
                    classname = v;
                else if (k == "origin")
                    origin = vector_value(v);
                else if (k == "angles")
                    angles = vector_value(v);
            std::uint32_t number{};
            if (model.size() < 2 || model[0] != '*' ||
                std::from_chars(model.data() + 1, model.data() + model.size(), number).ec != std::errc{})
                continue;
            Placed p;
            p.kind = Placed::Kind::entity;
            p.index = number;
            p.low = p.high = shape_of(number, nullptr);
            p.axes = angle_axes(angles);
            p.origin = origin;
            p.name = classname;
            out.placed.push_back(std::move(p));
        }
        out.build();
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
namespace
{
struct Row
{
    std::string from;
    Query query;
};
struct Body
{
    std::string name;
    double radius, height;
    std::uint32_t mask;
};
void number(std::ostream &o, double v)
{
    char b[32];
    const auto r = std::to_chars(b, b + sizeof b, float(v));
    o.write(b, r.ptr - b);
}
void point(std::ostream &o, const Vec3 &v)
{
    number(o, v.x);
    o << ' ';
    number(o, v.y);
    o << ' ';
    number(o, v.z);
}
double value(const std::string &s)
{
    double v{};
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    need(r.ec == std::errc{} && r.ptr == s.data() + s.size() && std::isfinite(v), "Not a number: " + s);
    return v;
}
} // namespace
std::vector<SurfaceRow> surface_rows(const bsp::Container &image, std::span<const fs::path> packages,
                                     const fs::path &cache, const fs::path &game, std::vector<std::string> &notes)
{
    const auto types = surface_types_of(game);
    need(!types.empty(), "The game's surface type list was not found: " + path_text(game / surface_types_path));
    col::Tree tree;
    tree.surface_properties = image.lumps[0x11].bytes;
    tree.surface_names = image.lumps[0x0f].bytes;
    std::vector<SurfaceRow> out;
    for (std::size_t i = 0; i < tree.surface_properties.size() / col::surface_property_bytes; ++i)
    {
        const auto row = col::surface_property(tree, i);
        need(row.has_value(), "The surface table of the map is damaged");
        auto &to = out.emplace_back();
        to.name = text(col::surface_name(tree, *row));
        to.id = to.wanted = row->id;
    }
    // The packed names a row can have: its own shader family first, when it writes one.
    const auto &forms = map_material_names();
    std::vector<std::string> names;
    std::vector<std::pair<std::size_t, std::size_t>> of; // row and rank of each name
    for (std::size_t i = 0; i < out.size(); ++i)
    {
        auto key = rsr::lower(out[i].name);
        std::replace(key.begin(), key.end(), '\\', '/');
        key = forms.source_key(key);
        std::vector<std::string> codes{forms.world_family};
        for (const auto &family : material_shader_families())
            if (const auto tail = "_" + std::string(family.code); key.ends_with(tail))
            {
                key.resize(key.size() - tail.size());
                codes.insert(codes.begin(), std::string(family.code));
                break;
            }
        for (const auto &family : material_shader_families())
            if (std::find(codes.begin(), codes.end(), family.code) == codes.end())
                codes.push_back(std::string(family.code));
        for (std::size_t k = 0; k < codes.size(); ++k)
        {
            names.push_back(forms.packed_path(key, codes[k]));
            of.push_back({i, k});
        }
    }
    AssetLocator index(cache);
    std::error_code ec;
    if (fs::exists(cache, ec))
        index.load();
    for (const auto &e : index.scan(packages).errors)
        notes.push_back("Package not read: " + e);
    if (const auto why = index.persist(); !why.empty())
        notes.push_back("Package index not kept: " + why);
    struct Holder
    {
        std::size_t rank{SIZE_MAX};
        fs::path path;
        std::string asset;
    };
    std::vector<Holder> best(out.size());
    index.each_holder(names, [&](std::size_t n, const fs::path &path, std::string_view asset, std::string_view type) {
        const auto [row, rank] = of[n];
        if (type == "matl" && rank < best[row].rank && among(path, packages))
            best[row] = {rank, path, rsr::lower(std::string(asset))};
    });
    std::map<fs::path, std::map<std::string, std::vector<std::size_t>>> wanted;
    for (std::size_t i = 0; i < best.size(); ++i)
        if (best[i].rank != SIZE_MAX)
            wanted[best[i].path][best[i].asset].push_back(i);
    std::vector<const std::pair<const fs::path, std::map<std::string, std::vector<std::size_t>>> *> list;
    ParallelOptions work;
    for (const auto &job : wanted)
    {
        list.push_back(&job);
        work.bytes_per_worker = std::max(work.bytes_per_worker, package_room(job.first));
    }
    work.bytes_per_worker = std::min(work.bytes_per_worker, map_parallel_max_memory);
    work.memory_budget_bytes = std::clamp(map_memory_budget(0), work.bytes_per_worker, map_parallel_max_memory);
    std::vector<std::string> failed(list.size());
    map_parallel_for(list.size(), work, [&](std::size_t j) {
        try
        {
            const auto package = open_rpak_metadata(list[j]->first);
            for (const auto &asset : package.assets)
                if (const auto at = asset.type == "matl" ? list[j]->second.find(rsr::lower(asset.name)) : list[j]->second.end();
                    at != list[j]->second.end())
                {
                    const auto type = material_surface_props(package, asset).primary;
                    for (const auto i : at->second)
                        out[i].type = type.empty() ? "default" : type;
                }
        }
        catch (const std::exception &e)
        {
            failed[j] = "Materials not read from " + path_text(list[j]->first) + ": " + e.what();
        }
    });
    for (auto &why : failed)
        if (!why.empty())
            notes.push_back(std::move(why));
    // A painted blend has 1 row per layer: the compiler gave each the type of its layer, which the material cannot tell.
    std::map<std::string, std::set<std::uint8_t>> given;
    for (const auto &row : out)
        given[rsr::lower(row.name)].insert(row.id);
    for (auto &row : out)
    {
        if (row.type.empty())
            continue;
        if (given[rsr::lower(row.name)].size() > 1)
        {
            row.game_type = row.type;
            continue;
        }
        const auto known = surface_type_id(types, row.type);
        const auto *parent = known ? nullptr : surface_type_parent(types, row.type);
        row.game_type = known ? row.type : parent ? parent->name : "default";
        row.wanted = known ? *known : parent ? *parent->id : surface_type_id(types, "default").value_or(std::uint8_t{});
    }
    return out;
}
int run_map_surface_types_cli(const std::vector<std::string> &args)
{
    try
    {
        const std::string usage = "map-surface-types MAP.bsp [NEW.bsp] --game FOLDER --packages FOLDER "
                                  "[--packages FOLDER] --index FILE";
        std::vector<fs::path> files, packages;
        fs::path game, cache;
        for (std::size_t i = 1; i < args.size(); ++i)
        {
            const auto next = [&]() -> fs::path {
                need(i + 1 < args.size(), usage);
                return path_utf8(args[++i]);
            };
            if (args[i] == "--game")
                game = next();
            else if (args[i] == "--packages")
                packages.push_back(next());
            else if (args[i] == "--index")
                cache = next();
            else
                files.push_back(path_utf8(args[i]));
        }
        need(!files.empty() && files.size() < 3 && !game.empty() && !packages.empty() && !cache.empty(), usage);
        bsp::Container image;
        std::string why;
        need(bsp::read_container(files[0], image, why, bsp::ContainerProfilePolicy::source_analysis), why);
        std::vector<std::string> notes;
        const auto rows = surface_rows(image, packages, cache, game, notes);
        std::size_t changed = 0, unknown = 0, missing = 0;
        auto lump = image.lumps[0x11].bytes;
        for (std::size_t i = 0; i < rows.size(); ++i)
        {
            changed += rows[i].id != rows[i].wanted;
            unknown += rows[i].type.empty();
            missing += !rows[i].type.empty() && rows[i].type != rows[i].game_type;
            lump[i * col::surface_property_bytes + 2] = rows[i].wanted;
        }
        if (files.size() == 2)
        {
            need(!fs::exists(files[1]), "The new map exists already: " + path_text(files[1]));
            auto bytes = read_file(files[0]);
            const auto word = [&](std::size_t at) {
                need(at + 4 <= bytes.size(), "The map file is too short");
                return std::size_t(bytes[at]) | std::size_t(bytes[at + 1]) << 8 | std::size_t(bytes[at + 2]) << 16 |
                       std::size_t(bytes[at + 3]) << 24;
            };
            const auto at = word(16 + 16 * 0x11), size = word(16 + 16 * 0x11 + 4);
            const auto &old = image.lumps[0x11].bytes;
            need(size == old.size() && at <= bytes.size() && size <= bytes.size() - at &&
                     std::equal(old.begin(), old.end(), bytes.begin() + std::ptrdiff_t(at)),
                 "The surface table of this map lies in a file of its own beside the map, which is not written here");
            std::copy(lump.begin(), lump.end(), bytes.begin() + std::ptrdiff_t(at));
            std::ofstream file(files[1], std::ios::binary);
            file.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
            file.close();
            need(bool(file), "Cannot write " + path_text(files[1]));
        }
        std::cout << "{\"rows\":" << rows.size() << ",\"changed\":" << changed << ",\"material_not_found\":" << unknown
                  << ",\"type_not_in_game\":" << missing << ",\"surfaces\":[";
        for (std::size_t i = 0; i < rows.size(); ++i)
            std::cout << (i ? "," : "") << "{\"name\":" << json_string(rows[i].name) << ",\"type\":"
                      << json_string(rows[i].type) << ",\"game_type\":" << json_string(rows[i].game_type)
                      << ",\"id\":" << unsigned(rows[i].id) << ",\"wanted\":" << unsigned(rows[i].wanted) << '}';
        std::cout << "],\"notes\":[";
        for (std::size_t i = 0; i < notes.size(); ++i)
            std::cout << (i ? "," : "") << json_string(notes[i]);
        std::cout << "]}\n";
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << "{\"error\":" << json_string(e.what()) << "}\n";
        return 2;
    }
}
int run_map_collision_check_cli(const std::vector<std::string> &args)
{
    try
    {
        const std::string usage = "map-collision-check MAP.bsp NEW_TABLE.tsv --packages FOLDER [--packages FOLDER] "
                                  "--index FILE [--game FOLDER] [--step UNITS] [--per-prop COUNT] [--body NAME RADIUS HEIGHT MASK]";
        need(args.size() >= 3, usage);
        std::vector<fs::path> packages;
        std::vector<Body> bodies;
        fs::path index, game;
        double step = 256;
        std::size_t per_prop = 4;
        for (std::size_t i = 3; i < args.size(); ++i)
        {
            const auto next = [&]() -> const std::string & {
                need(i + 1 < args.size(), usage);
                return args[++i];
            };
            if (args[i] == "--packages")
                packages.push_back(path_utf8(next()));
            else if (args[i] == "--index")
                index = path_utf8(next());
            else if (args[i] == "--game")
                game = path_utf8(next());
            else if (args[i] == "--step")
                step = value(next());
            else if (args[i] == "--per-prop")
                per_prop = std::size_t(value(next()));
            else if (args[i] == "--body")
            {
                Body b;
                b.name = next();
                b.radius = value(next());
                b.height = value(next());
                b.mask = std::uint32_t(value(next()));
                bodies.push_back(b);
            }
            else
                throw Error(usage);
        }
        need(!packages.empty() && !index.empty() && step >= 0, usage);
        const auto begin = std::chrono::steady_clock::now();
        const auto seconds = [&] {
            return std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
        };
        bsp::Container image;
        std::string why;
        {
            // With the lump files beside the map, where its game keeps them there.
            need(bsp::read_container(path_utf8(args[1]), image, why, bsp::ContainerProfilePolicy::source_analysis), why);
        }
        Scene scene;
        std::vector<std::string> notes;
        std::vector<std::vector<std::uint8_t>> parts;
        {
            const auto map = path_utf8(args[1]);
            const auto stem = rsr::lower(path_text(map.stem())) + "_";
            for (const auto &file : fs::directory_iterator(map.has_parent_path() ? map.parent_path() : fs::path(".")))
                if (rsr::lower(path_text(file.path().extension())) == ".ent" &&
                    rsr::lower(path_text(file.path().filename())).starts_with(stem))
                {
                    const auto bytes = file_view(file.path());
                    parts.emplace_back(bytes->span().begin(), bytes->span().end());
                }
        }
        need(load_scene(image, parts, packages, index, scene, notes, why), why);
        std::vector<SurfaceType> types;
        if (!game.empty())
        {
            types = surface_types_of(game);
            for (const auto &row : surface_rows(image, packages, index, game, notes))
                if (row.type.empty())
                    notes.push_back("No package holds the material of surface " + row.name);
                else if (row.id != row.wanted)
                    scene.issues.push_back({"other-surface-type", "Surface " + row.name + " sounds as type " +
                                                                      std::to_string(row.id) + ", its material says " +
                                                                      row.game_type + " (" +
                                                                      std::to_string(row.wanted) + ")"});
        }
        const double loaded = seconds();
        need(!scene.placed.empty(), "The map has no collision");
        constexpr std::uint32_t every = 0xffffffffu, solid = 0x2400b, shot = 0x46404033;
        std::vector<Row> rows;
        // Columns over the whole map, down through every floor.
        Vec3 lo{inf, inf, inf}, hi{-inf, -inf, -inf};
        for (const auto &p : scene.placed)
        {
            lo = {std::min(lo.x, p.bounds.mins.x), std::min(lo.y, p.bounds.mins.y), std::min(lo.z, p.bounds.mins.z)};
            hi = {std::max(hi.x, p.bounds.maxs.x), std::max(hi.y, p.bounds.maxs.y), std::max(hi.z, p.bounds.maxs.z)};
        }
        // A sky box reaches the edge of the world: measured is where things stand, and 8 columns around them.
        Vec3 low{inf, inf, 0}, high{-inf, -inf, 0};
        for (const auto &p : scene.placed)
            if (p.kind != Placed::Kind::world)
            {
                low = {std::min(low.x, p.bounds.mins.x), std::min(low.y, p.bounds.mins.y), 0};
                high = {std::max(high.x, p.bounds.maxs.x), std::max(high.y, p.bounds.maxs.y), 0};
            }
        if (low.x <= high.x)
        {
            lo.x = std::max(lo.x, low.x - 8 * step), lo.y = std::max(lo.y, low.y - 8 * step);
            hi.x = std::min(hi.x, high.x + 8 * step), hi.y = std::min(hi.y, high.y + 8 * step);
        }
        const auto nx = step > 0 ? std::size_t((hi.x - lo.x) / step) + 1 : 0,
                   ny = step > 0 ? std::size_t((hi.y - lo.y) / step) + 1 : 0;
        ParallelOptions work;
        work.bytes_per_worker = 1;
        std::vector<std::vector<Row>> columns(nx * ny);
        map_parallel_for(columns.size(), work, [&](std::size_t c) {
            auto &out = columns[c];
            // Off the round numbers on which maps have their edges.
            const double x = lo.x + (double(c % nx) + 0.5) * step + 0.37, y = lo.y + (double(c / nx) + 0.5) * step + 0.61;
            Vec3 from{x, y, hi.z + 1};
            while (from.z > lo.z - 1)
            {
                Query q{from, {x, y, lo.z - 2}, 0, 0, every, false, false};
                const auto hit = scene.trace(q);
                q.mask = solid;
                out.push_back({"column", q});
                if (hit.placed < 0 || hit.starts_solid)
                    break;
                const double z = q.start.z + (q.end.z - q.start.z) * hit.fraction;
                // Around each floor: walls for eyes and bullets, and every body down and to the sides.
                if (hit.normal.z > 0.5)
                {
                    const Vec3 eye{x, y, z + 48};
                    for (unsigned k = 0; k < 4; ++k)
                    {
                        const double a = (k + 0.13) * std::numbers::pi / 2;
                        const Vec3 way{std::cos(a), std::sin(a), 0.05};
                        out.push_back({"wall", {eye, eye + way * 2048, 0, 0, solid, false, false}});
                        out.push_back({"bullet", {eye, eye + way * 2048, 0, 0, shot, true, false}});
                    }
                    for (const auto &b : bodies)
                    {
                        const double half = std::max(b.height / 2 - b.radius, 0.0), middle = b.height / 2;
                        const Vec3 c0{x, y, z + middle + 24};
                        out.push_back({b.name + "-down", {c0, c0 - Vec3{0, 0, 64}, b.radius, half, b.mask, false, false}});
                        for (unsigned k = 0; k < 2; ++k)
                        {
                            const double a = (k + 0.29) * std::numbers::pi;
                            const Vec3 way{std::cos(a), std::sin(a), 0};
                            out.push_back({b.name + "-side", {c0, c0 + way * 512, b.radius, half, b.mask, false, false}});
                        }
                    }
                }
                from.z = z - 1;
            }
        });
        for (auto &c : columns)
            std::move(c.begin(), c.end(), std::back_inserter(rows));
        // Every prop and brush model, on faces spread over its own shapes.
        for (std::size_t i = 0; i < scene.placed.size(); ++i)
        {
            const auto &p = scene.placed[i];
            if (p.kind == Placed::Kind::world)
                continue;
            for (const bool high : {false, true})
            {
                const auto *shape = (high ? p.high : p.low).get();
                if (!shape || shape->faces.empty())
                    continue;
                const auto count = std::min(per_prop, shape->faces.size());
                for (std::size_t k = 0; k < count; ++k)
                {
                    const auto &f = shape->faces[k * shape->faces.size() / count];
                    const auto world = [&](const Vec3 &v) {
                        return p.origin + (p.axes[0] * v.x + p.axes[1] * v.y + p.axes[2] * v.z) * p.scale;
                    };
                    const Vec3 a = world(f.points[0]), b = world(f.points[1]), c = world(f.points[2]),
                               n = unit(cross(b - a, c - a)), m = a * 0.41 + b * 0.33 + c * 0.26;
                    if (length(n) == 0)
                        continue;
                    const bool entity = p.kind == Placed::Kind::entity;
                    rows.push_back({(entity ? "entity " : "prop ") + std::to_string(p.index),
                                    {m + n * 40, m - n * 40, 0, 0, high ? shot : solid, high, entity}});
                }
            }
        }
        // Traces name the surface type the game has under the id; without its list the id stays.
        const auto type_name = [&](std::string_view id) {
            for (const auto &t : types)
                if (t.id && '#' + std::to_string(*t.id) == id)
                    return t.name;
            return std::string(id.empty() ? "-" : id);
        };
        std::vector<std::string> lines(rows.size());
        map_parallel_for(rows.size(), work, [&](std::size_t i) {
            const auto &r = rows[i];
            std::ostringstream o;
            o.imbue(std::locale::classic());
            o << i << '\t' << r.from << '\t' << (r.query.radius > 0 ? "body" : r.query.high_detail ? "detail" : "line")
              << '\t' << (r.query.entities ? 1 : 0) << '\t';
            point(o, r.query.start);
            o << '\t';
            point(o, r.query.end);
            o << '\t';
            number(o, r.query.radius);
            o << ' ';
            number(o, r.query.half);
            o << '\t' << r.query.mask << '\t';
            // A line that begins in the box of a prop is answered by its detailed shape; both are possible there.
            auto hits = scene.answers(r.query, 0.1);
            if (!r.query.high_detail)
            {
                auto other = r.query;
                other.high_detail = true;
                const auto inside = [&](const Placed &p) {
                    const double g = r.query.radius + r.query.half + 1;
                    const auto &s = r.query.start;
                    return p.kind == Placed::Kind::prop && s.x > p.bounds.mins.x - g && s.x < p.bounds.maxs.x + g &&
                           s.y > p.bounds.mins.y - g && s.y < p.bounds.maxs.y + g && s.z > p.bounds.mins.z - g &&
                           s.z < p.bounds.maxs.z + g;
                };
                bool near = false;
                const double zero = 0;
                walk_nodes(scene.nodes, r.query.start, Vec3{}, r.query.radius + r.query.half + 1, zero,
                           [&](std::uint32_t s) { near |= inside(scene.placed[scene.order[s]]); });
                if (near)
                    for (const auto &h : scene.answers(other, 0.1))
                        hits.push_back(h);
            }
            bool comma = false;
            for (const auto &h : hits)
            {
                if (comma)
                    o << '|';
                comma = true;
                if (h.starts_solid)
                    o << "solid";
                else if (h.placed < 0)
                    o << "none";
                else
                {
                    number(o, h.fraction);
                    o << ' ';
                    point(o, h.normal);
                    o << ' ' << h.gate << ' ' << h.contents << ' ' << type_name(h.surface)
                      << ' ' << h.placed;
                }
            }
            lines[i] = o.str();
        });
        const auto target = path_utf8(args[2]);
        need(!fs::exists(target), "The table exists already: " + path_text(target));
        std::ofstream file(target, std::ios::binary);
        for (const auto &line : lines)
            file << line << '\n';
        file.close();
        need(bool(file), "Cannot write " + path_text(target));
        std::size_t kinds[3]{}, faces = 0;
        for (const auto &p : scene.placed)
        {
            ++kinds[std::size_t(p.kind)];
            if (p.low)
                faces += p.low->faces.size();
        }
        std::cout << "{\"traces\":" << rows.size() << ",\"faces\":" << faces << ",\"props\":" << kinds[1]
                  << ",\"brush_entities\":" << kinds[2] << ",\"load_seconds\":" << loaded << ",\"seconds\":" << seconds()
                  << ",\"bounds\":[" << lo.x << ',' << lo.y << ',' << lo.z << ',' << hi.x << ',' << hi.y << ',' << hi.z
                  << "],\"placed\":[";
        for (std::size_t i = 0; i < scene.placed.size(); ++i)
            std::cout << (i ? "," : "") << json_string(scene.placed[i].name);
        std::cout << "],\"issues\":[";
        for (std::size_t i = 0; i < scene.issues.size(); ++i)
        {
            const auto &s = scene.issues[i];
            std::cout << (i ? "," : "") << "{\"kind\":" << json_string(s.kind) << ",\"text\":" << json_string(s.text)
                      << ",\"prop\":" << s.prop << ",\"at\":[" << s.at.x << ',' << s.at.y << ',' << s.at.z << "]}";
        }
        std::cout << "],\"notes\":[";
        for (std::size_t i = 0; i < notes.size(); ++i)
            std::cout << (i ? "," : "") << json_string(notes[i]);
        std::cout << "]}\n";
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << "{\"error\":" << json_string(e.what()) << "}\n";
        return 2;
    }
}
void test_map_collision_check()
{
    const auto close = [](double a, double b, const char *what) {
        if (std::abs(a - b) > 0.02)
            throw Error(std::string(what) + ": " + std::to_string(a) + " instead of " + std::to_string(b));
    };
    auto floor = std::make_shared<Shape>();
    floor->surfaces = {"concrete"};
    floor->faces = {{{Vec3{-64, -64, 0}, Vec3{64, -64, 0}, Vec3{64, 64, 0}}, 1, 1, 0, -1},
                    {{Vec3{-64, -64, 0}, Vec3{64, 64, 0}, Vec3{-64, 64, 0}}, 1, 1, 0, -1}};
    floor->build();
    Scene scene;
    Placed p;
    p.low = p.high = floor;
    scene.placed.push_back(p);
    // The same floor twice as large, turned into a wall at x = 200.
    p.axes = angle_axes({90, 0, 0});
    p.origin = {200, 0, 0};
    p.scale = 2;
    scene.placed.push_back(p);
    scene.build();
    close(scene.trace({{5, 3, 100}, {5, 3, -100}, 0, 0, 1}).fraction, 0.5, "line to a floor");
    close(scene.trace({{5, 3, -100}, {5, 3, 100}, 0, 0, 1}).fraction, 0.5, "line from below");
    close(scene.trace({{5, 3, 100}, {5, 3, -100}, 0, 0, 2}).fraction, 1, "line of another kind");
    close(scene.trace({{5, 3, 100}, {5, 3, -100}, 16, 20, 1}).fraction, 64.0 / 200, "standing body");
    close(scene.trace({{0, 3, 20}, {400, 3, 20}, 0, 0, 1}).fraction, 0.5, "line to a turned, scaled wall");
    close(scene.trace({{90, 3, 60}, {290, 3, 60}, 16, 20, 1}).fraction, 94.0 / 200, "body to a turned, scaled wall");
    close(scene.trace({{90, 100, 60}, {290, 100, 60}, 16, 20, 1}).normal.x, -1, "normal of a turned wall");
    if (!scene.trace({{5, 3, 10}, {5, 3, 90}, 16, 20, 1}).starts_solid)
        throw Error("a body in a floor does not start solid");
}
}
