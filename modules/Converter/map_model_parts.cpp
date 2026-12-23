#include "formats/map_model_parts.hpp"

#include "formats/map_animated_props.hpp"
#include "foundation/map_bsp_collision_read.hpp"
#include "formats/model_metadata.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <stdexcept>

namespace rsr::map
{
namespace
{
constexpr double kDegrees = 57.29577951308232;
// Positions are stored packed, so points of 1 flat face differ by a little. Units, not a size limit.
constexpr double kFlat = 0.1;
// Faces of 1 end point the same way within half a degree.
constexpr double kSameWay = 0.99996;
// An end is as wide as its part. A face narrower than half the widest end is trim: a flange facet, a valve's rim.
constexpr double kTrim = 0.5;
// Upright faces are 1 thickness within this ratio: trims and tapers make the ends of 1 wall differ a little.
constexpr double kThickness = 1.25;

using Studio = std::span<const std::uint8_t>;
Vec3 vec(const PreviewVec3 &p) { return {p[0], p[1], p[2]}; }
double cross2(Vec3 a, Vec3 b, Vec3 c) { return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x); }

std::vector<Vec3> distinct(const std::vector<Vec3> &in)
{
    std::set<std::array<double, 3>> seen;
    std::vector<Vec3> out;
    for (const auto &p : in)
        if (seen.insert({p.x, p.y, p.z}).second)
            out.push_back(p);
    return out;
}
void bounds(const std::vector<Vec3> &points, Vec3 &low, Vec3 &high)
{
    if (points.empty())
        return;
    low = high = points.front();
    for (const auto &p : points)
    {
        low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
    }
}
// Convex outline, counterclockwise, of points in a plane given by x and y; points on a straight side are dropped.
std::vector<Vec3> outline(std::vector<Vec3> p)
{
    std::sort(p.begin(), p.end(), [](Vec3 a, Vec3 b) { return a.x != b.x ? a.x < b.x : a.y < b.y; });
    p.erase(std::unique(p.begin(), p.end(), [](Vec3 a, Vec3 b) { return a.x == b.x && a.y == b.y; }), p.end());
    if (p.size() < 3)
        return p;
    std::vector<Vec3> h;
    const auto half = [&](auto first, auto last) {
        const auto base = h.size();
        for (; first != last; ++first)
        {
            const auto off = [&] {
                const auto a = h[h.size() - 2], b = h.back();
                return cross2(a, b, *first) / std::max(std::hypot(first->x - a.x, first->y - a.y), kFlat);
            };
            while (h.size() >= base + 2 && off() <= kFlat)
                h.pop_back();
            h.push_back(*first);
        }
        h.pop_back();
    };
    half(p.begin(), p.end());
    half(p.rbegin(), p.rend());
    return h;
}
double narrowest(const std::vector<Vec3> &hull)
{
    double least = INFINITY;
    for (std::size_t i = 0; i < hull.size(); ++i)
    {
        const auto a = hull[i], b = hull[(i + 1) % hull.size()];
        const double side = std::hypot(b.x - a.x, b.y - a.y);
        double most = 0;
        for (const auto &p : hull)
            most = std::max(most, cross2(a, b, p) / side);
        least = std::min(least, most);
    }
    return hull.size() < 3 ? 0 : least;
}
Vec3 any_across(Vec3 n)
{
    const double x = std::abs(n.x), y = std::abs(n.y), z = std::abs(n.z);
    return normalized(cross(n, x <= y && x <= z ? Vec3{1, 0, 0} : y <= z ? Vec3{0, 1, 0} : Vec3{0, 0, 1}));
}
// `side` squared up against `axis`; any direction across it when they run together.
Vec3 across(Vec3 side, Vec3 axis)
{
    const Vec3 v = side - axis * dot(side, axis);
    return length(v) > 1e-3 ? normalized(v) : any_across(axis);
}
std::vector<PartJoint> tube_joints(const ModelPart &part)
{
    struct Plane
    {
        Vec3 out{};
        double at{};
        bool outer{};
        std::vector<Vec3> points;
    };
    std::vector<Plane> planes;
    for (const auto &f : part.faces)
    {
        const Vec3 n = cross(f[1] - f[0], f[2] - f[0]);
        if (!(length(n) > 1e-6))
            continue;
        const Vec3 out = normalized(n);
        const double at = dot(out, f[0]);
        auto known = std::find_if(planes.begin(), planes.end(), [&](const Plane &p) {
            return dot(p.out, out) > kSameWay && std::abs(p.at - at) <= kFlat;
        });
        if (known == planes.end())
        {
            Plane p{out, at, true, {}};
            for (const auto &v : part.mesh)
                if (dot(out, v) > at + kFlat)
                {
                    p.outer = false;
                    break;
                }
            planes.push_back(std::move(p));
            known = std::prev(planes.end());
        }
        if (known->outer)
            known->points.insert(known->points.end(), f.begin(), f.end());
    }
    std::vector<PartJoint> out;
    double widest = 0;
    for (const auto &p : planes)
    {
        if (!p.outer)
            continue;
        const Vec3 u = any_across(p.out), v = cross(p.out, u);
        std::vector<Vec3> flat;
        for (const auto &q : p.points)
            flat.push_back({dot(q, u), dot(q, v), 0});
        Vec3 low, high;
        bounds(flat, low, high);
        const Vec3 middle = (low + high) * 0.5;
        const double width = narrowest(outline(std::move(flat)));
        widest = std::max(widest, width);
        out.push_back({u * middle.x + v * middle.y + p.out * p.at, p.out, width});
    }
    std::erase_if(out, [&](const PartJoint &j) { return j.width < widest * kTrim; });
    return out;
}
std::vector<PartJoint> wall_joints(const ModelPart &part, double width)
{
    const auto shape = outline(part.hull);
    std::vector<PartJoint> out;
    double least = INFINITY;
    for (std::size_t i = 0; shape.size() > 2 && i < shape.size(); ++i)
    {
        const auto a = shape[i], b = shape[(i + 1) % shape.size()];
        const Vec3 side{b.x - a.x, b.y - a.y, 0};
        PartJoint j;
        j.width = length(side);
        j.out = normalized({side.y, -side.x, 0});
        j.position = {(a.x + b.x) / 2, (a.y + b.y) / 2, part.solid_low.z};
        least = std::min(least, j.width);
        out.push_back(j);
    }
    const double wanted = width > 0 ? width : least;
    std::erase_if(out, [&](const PartJoint &j) { return j.width > wanted * kThickness || j.width * kThickness < wanted; });
    return out;
}
// Surface type ids of a collision tree, each once, the one with the most faces first.
std::vector<std::uint8_t> tree_surfaces(const bsp::collision::Tree &tree)
{
    std::map<std::uint8_t, std::size_t> faces;
    std::string error;
    if (!bsp::collision::read_triangles(
            tree,
            [&](const bsp::collision::Triangle &t) {
                if (const auto row = bsp::collision::surface_property(tree, t.surface_property))
                    ++faces[row->id];
            },
            error))
        throw std::runtime_error(error);
    std::vector<std::uint8_t> out;
    for (const auto &[id, n] : faces)
        out.push_back(id);
    std::stable_sort(out.begin(), out.end(), [&](std::uint8_t x, std::uint8_t y) { return faces[x] > faces[y]; });
    return out;
}
} // namespace

ModelPart read_model_part(const Package &package, const Asset &asset)
{
    ModelPart out;
    const auto drawn = map_model_bind_space(package, asset);
    const auto metadata = model_metadata(package, asset);
    std::uint32_t first = UINT32_MAX;
    for (const auto &s : drawn.submeshes)
        first = std::min(first, s.lod);
    std::vector<Vec3> points;
    for (const auto &s : drawn.submeshes)
        for (std::uint32_t i = 0; s.lod == first && i + 2 < s.index_count; i += 3)
        {
            std::array<Vec3, 3> f;
            Vec3 facing{};
            for (std::uint32_t k = 0; k < 3; ++k)
            {
                const auto &v = drawn.vertices.at(drawn.indices.at(s.first_index + i + k));
                f[k] = vec(v.position);
                facing = facing + vec(v.normal);
                points.push_back(f[k]);
            }
            if (dot(cross(f[1] - f[0], f[2] - f[0]), facing) < 0)
                std::swap(f[1], f[2]);
            out.faces.push_back(f);
        }
    out.mesh = distinct(points);
    if (out.mesh.empty())
        throw std::runtime_error("the model draws nothing");
    bounds(out.mesh, out.low, out.high);
    points.clear();
    if (metadata.collision)
        for (const auto &t : metadata.collision->triangles)
            for (const auto &p : {t.a, t.b, t.c})
                points.push_back(vec(p));
    out.solid = !points.empty();
    out.hull = out.solid ? distinct(points) : out.mesh;
    bounds(out.hull, out.solid_low, out.solid_high);
    if (out.solid)
        if (const auto block = model_collision_block(package, asset); !block.empty())
        {
            std::vector<bsp::collision::Tree> trees;
            std::string error;
            if (!bsp::collision::block_trees(block, trees, error))
                throw std::runtime_error(error);
            if (!trees.empty())
            {
                out.detailed_surfaces = tree_surfaces(trees.front());
                out.simple_surfaces = tree_surfaces(trees.back());
            }
        }
    return out;
}
std::vector<PartJoint> part_joints(const ModelPart &part, PartForm form, double width)
{
    auto out = form == PartForm::tube ? tube_joints(part) : wall_joints(part, width);
    std::sort(out.begin(), out.end(), [](const PartJoint &a, const PartJoint &b) {
        const auto differs = [](double x, double y) { return std::abs(x - y) > kFlat; };
        return differs(a.position.z, b.position.z)   ? a.position.z < b.position.z
               : differs(a.position.x, b.position.x) ? a.position.x < b.position.x
                                                     : a.position.y < b.position.y;
    });
    return out;
}
int ModelPart::solid_mode() const
{
    if (!solid)
        return 0;
    return std::all_of(detailed_surfaces.begin(), detailed_surfaces.end(), [&](std::uint8_t id) {
        return std::find(simple_surfaces.begin(), simple_surfaces.end(), id) != simple_surfaces.end();
    })
               ? 6
               : 7;
}
Vec3 PartPose::turn(Vec3 v) const { return axes[0] * v.x + axes[1] * v.y + axes[2] * v.z; }
Vec3 PartPose::place(Vec3 v) const { return origin + turn(v); }
PartJoint PartPose::place(const PartJoint &j) const { return {place(j.position), turn(j.out), j.width}; }
Vec3 PartPose::angles() const
{
    const auto &[x, y, z] = axes;
    const double level = std::hypot(x.x, x.y);
    Vec3 out;
    out.x = std::atan2(-x.z, level) * kDegrees;
    if (level > 1e-6)
        out.y = std::atan2(x.y, x.x) * kDegrees, out.z = std::atan2(y.z, z.z) * kDegrees;
    else // looking straight up or down: yaw and roll turn about the same line, so yaw carries both
        out.y = std::atan2(-y.x, y.y) * kDegrees;
    return out;
}
PartPose PartPose::upright(double yaw, Vec3 origin)
{
    const double c = std::cos(yaw / kDegrees), s = std::sin(yaw / kDegrees);
    return {{Vec3{c, s, 0}, Vec3{-s, c, 0}, Vec3{0, 0, 1}}, origin};
}
PartPose PartPose::from_angles(Vec3 angles, Vec3 origin)
{
    const auto q = angles * (1 / kDegrees);
    const double sp = std::sin(q.x), cp = std::cos(q.x), sy = std::sin(q.y), cy = std::cos(q.y), sr = std::sin(q.z),
                 cr = std::cos(q.z);
    return {{Vec3{cp * cy, cp * sy, -sp}, Vec3{sp * sr * cy - cr * sy, sp * sr * sy + cr * cy, sr * cp},
             Vec3{sp * cr * cy + sr * sy, sp * cr * sy - sr * cy, cr * cp}},
            origin};
}
PartPose attach_part(const PartJoint &joint, const PartJoint &onto, Vec3 local_side, Vec3 world_side)
{
    // Frame of the part's own space and of the world: along the run, then the side it is rolled by.
    const Vec3 a = joint.out * -1, b = across(local_side, a), c = cross(a, b);
    const Vec3 to = onto.out, side = across(world_side, to), up = cross(to, side);
    PartPose out;
    const auto turned = [&](Vec3 v) { return to * dot(v, a) + side * dot(v, b) + up * dot(v, c); };
    out.axes = {turned({1, 0, 0}), turned({0, 1, 0}), turned({0, 0, 1})};
    out.origin = onto.position - out.turn(joint.position);
    return out;
}
PartJoint turn_wall(const PartJoint &end, Vec3 heading)
{
    const Vec3 way = normalized({heading.x, heading.y, 0});
    return {end.position + (way - end.out) * (end.width / 2), way, end.width};
}
PartJoint wall_side(const PartJoint &end, Vec3 heading)
{
    const Vec3 way = normalized({heading.x, heading.y, 0});
    return {end.position + way * (end.width / 2), way, end.width};
}
std::vector<Vec3> ground_outline(const std::vector<Vec3> &points) { return outline(points); }
bool outlines_overlap(const std::vector<Vec3> &a, const std::vector<Vec3> &b)
{
    if (a.size() < 3 || b.size() < 3)
        return false;
    const auto apart = [](const std::vector<Vec3> &p, const std::vector<Vec3> &q) {
        for (std::size_t i = 0; i < p.size(); ++i)
        {
            const auto s = p[i], e = p[(i + 1) % p.size()];
            const double side = std::hypot(e.x - s.x, e.y - s.y);
            if (std::all_of(q.begin(), q.end(), [&](Vec3 v) { return cross2(s, e, v) <= kFlat * side; }))
                return true; // all of q lies outside this side
        }
        return false;
    };
    return !apart(a, b) && !apart(b, a);
}
bool outline_holds(const std::vector<Vec3> &shape, Vec3 point)
{
    for (std::size_t i = 0; i < shape.size(); ++i)
        if (cross2(shape[i], shape[(i + 1) % shape.size()], point) < 0)
            return false;
    return shape.size() > 2;
}

void test_model_parts()
{
    const auto need = [](bool ok, const char *what) {
        if (!ok)
            throw std::runtime_error(std::string("model parts: ") + what);
    };
    const auto near_to = [](Vec3 a, Vec3 b) { return length(a - b) < 1e-3; };
    // Prism of `sides` around +z from 0 to `tall`, with a small square stub on its +x side.
    const auto prism = [](int sides, double radius, double tall, bool stub) {
        ModelPart p;
        const auto quad = [&](Vec3 a, Vec3 b, Vec3 c, Vec3 d) {
            p.faces.push_back({a, b, c});
            p.faces.push_back({a, c, d});
        };
        for (int i = 0; i < sides; ++i)
        {
            const double s = 2 * 3.14159265358979 * i / sides, e = 2 * 3.14159265358979 * (i + 1) / sides;
            const Vec3 a{radius * std::cos(s), radius * std::sin(s), 0}, b{radius * std::cos(e), radius * std::sin(e), 0};
            const Vec3 lift{0, 0, tall};
            quad(a, b, b + lift, a + lift);
            p.faces.push_back({Vec3{0, 0, 0}, b, a});
            p.faces.push_back({lift, a + lift, b + lift});
        }
        if (stub)
            quad({radius * 2, -1, 1}, {radius * 2, 1, 1}, {radius * 2, 1, 3}, {radius * 2, -1, 3});
        std::vector<Vec3> points;
        for (const auto &f : p.faces)
            points.insert(points.end(), f.begin(), f.end());
        p.mesh = p.hull = distinct(points);
        bounds(p.mesh, p.low, p.high);
        p.solid_low = p.low, p.solid_high = p.high;
        return p;
    };
    const auto pipe = part_joints(prism(16, 8, 64, true), PartForm::tube);
    need(pipe.size() == 2, "a pipe with a stub has 2 ends");
    need(near_to(pipe[0].position, {0, 0, 0}) && near_to(pipe[0].out, {0, 0, -1}), "a pipe is entered at its foot");
    need(near_to(pipe[1].position, {0, 0, 64}) && near_to(pipe[1].out, {0, 0, 1}), "a pipe is left at its top");
    for (const Vec3 way : {Vec3{0, 0, 1}, Vec3{0, 0, -1}, Vec3{1, 0, 0}, normalized({1, -2, 3})})
    {
        const PartJoint end{{10, 20, 30}, way, 16};
        const auto pose = attach_part(pipe[0], end, {1, 0, 0}, {0, 1, 0});
        const auto entry = pose.place(pipe[0]), exit = pose.place(pipe[1]);
        need(near_to(entry.position, end.position) && near_to(entry.out, way * -1), "ends meet face to face");
        need(near_to(exit.position, end.position + way * 64) && near_to(exit.out, way), "a run goes on straight");
        need(near_to(cross(pose.axes[0], pose.axes[1]), pose.axes[2]), "a pose never mirrors a part");
        need(dot(pose.axes[0], {0, 1, 0}) >= -1e-9, "a part rolls towards its side");
        // The angles are what the map stores, so they have to give the same axes back.
        const auto stored = PartPose::from_angles(pose.angles(), pose.origin);
        need(near_to(stored.axes[0], pose.axes[0]) && near_to(stored.axes[1], pose.axes[1]) &&
                 near_to(stored.axes[2], pose.axes[2]),
             "angles repeat the axes");
    }
    ModelPart panel;
    for (const double x : {0., 128.})
        for (const double y : {-8., 8.})
            for (const double z : {0., 72.})
                panel.hull.push_back({x, y, z});
    bounds(panel.hull, panel.solid_low, panel.solid_high);
    const auto ends = part_joints(panel, PartForm::wall);
    need(ends.size() == 2 && near_to(ends[0].position, {0, 0, 0}) && near_to(ends[1].out, {1, 0, 0}),
         "a panel ends at its 2 narrow sides");
    need(part_joints(panel, PartForm::wall, 128).size() == 2 &&
             near_to(part_joints(panel, PartForm::wall, 128)[0].out, {0, -1, 0}),
         "a thicker wall enters the panel by its wide sides");
    need(near_to(wall_side(ends[1], {0, 1, 0}).position, {128, 8, 0}), "a side wall starts on the face of the wall");
    const auto turned = turn_wall(ends[1], {0, 1, 0});
    need(near_to(turned.position, {120, 8, 0}), "a turned wall starts flush beside the last one");
    const auto next = attach_part(ends[0], turned, {0, 0, 1}, {0, 0, 1});
    std::vector<Vec3> moved;
    for (const auto &p : panel.hull)
        moved.push_back(next.place(p));
    need(!outlines_overlap(ground_outline(panel.hull), ground_outline(moved)), "turned panels do not overlap");
    for (auto &p : moved)
        p.y -= 2;
    need(outlines_overlap(ground_outline(panel.hull), ground_outline(moved)), "overlapping panels are found");
}
} // namespace rsr::map
