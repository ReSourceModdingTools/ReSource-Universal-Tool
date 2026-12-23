// Smooth shading normals of brush faces, from authored smoothing groups or from the shape of the brushes.
#include "modules/ReBuild/map_face_smoothing.hpp"
#include "modules/ReBuild/map_brush_primitives.hpp"
#include "formats/map_project_io.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
namespace rsr::map
{
namespace
{
constexpr std::uint32_t none = (std::numeric_limits<std::uint32_t>::max)();
bool axial(Vec3 n)
{
    return int(n.x == 0) + int(n.y == 0) + int(n.z == 0) >= 2;
}
// Points closer than the map file can tell apart (float32) are 1 corner; never tighter than the polygon clipper.
double weld_distance(std::span<const SmoothingFace> faces)
{
    double reach = 0;
    for (const auto &f : faces)
        for (const auto &p : f.points)
            reach = std::max({reach, std::abs(p.x), std::abs(p.y), std::abs(p.z)});
    return std::max(1e-5, reach * double(std::numeric_limits<float>::epsilon()));
}
double edge_length(const SmoothingFace &f, std::size_t i)
{
    return length(f.points[(i + 1) % f.points.size()] - f.points[i]);
}
Vec3 middle(const SmoothingFace &f)
{
    Vec3 sum{};
    for (const auto &p : f.points)
        sum = sum + p;
    return sum * (1. / double(f.points.size()));
}
// Two equal segments of a curve: the same outline on both sides of the shared edge, turning by less than 90 degrees.
bool curve_pair(const SmoothingFace &a, std::size_t ea, const SmoothingFace &b, std::size_t eb, double weld)
{
    const auto count = a.points.size();
    const double turn = dot(a.normal, b.normal);
    if (count != b.points.size() || turn <= 0 || length(cross(a.normal, b.normal)) <= weld)
        return false;
    bool same = true, mirrored = true;
    for (std::size_t k = 0; k < count && (same || mirrored); ++k)
    {
        const double wanted = edge_length(a, (ea + k) % count);
        same = same && std::abs(wanted - edge_length(b, (eb + k) % count)) <= 4 * weld;
        mirrored = mirrored && std::abs(wanted - edge_length(b, (eb + count - k) % count)) <= 4 * weld;
    }
    return same || mirrored;
}
// The next segment turns the same way by the same angle about the axis of the run, and by less than 90 degrees.
bool same_run(const SmoothingFace &a, const SmoothingFace &b, const SmoothingFace &c, double weld)
{
    const auto first = b.normal - a.normal, second = c.normal - b.normal;
    auto axis = cross(first, second);
    double shortest = std::numeric_limits<double>::infinity();
    for (const auto *f : {&a, &b, &c})
        for (std::size_t i = 0; i < f->points.size(); ++i)
            shortest = std::min(shortest, edge_length(*f, i));
    const double slack = 8 * weld / std::max(shortest, weld);
    if (length(axis) <= 1e-12 || std::abs(dot(a.normal, b.normal) - dot(b.normal, c.normal)) > slack)
        return false;
    axis = normalized(axis);
    auto across = [&](Vec3 n) { return n - axis * dot(n, axis); };
    const bool bulges = dot(b.normal, middle(a) - middle(b)) < 0;
    return bulges == (dot(b.normal, middle(c) - middle(b)) < 0) && dot(across(a.normal), across(b.normal)) > slack;
}
struct Welder
{
    struct Key
    {
        std::int64_t x, y, z;
        bool operator==(const Key &) const = default;
    };
    struct Hash
    {
        std::size_t operator()(const Key &k) const
        {
            std::uint64_t h = 1469598103934665603ull;
            for (auto v : {k.x, k.y, k.z})
                h = (h ^ std::uint64_t(v)) * 0x9e3779b97f4a7c15ull, h ^= h >> 29;
            return std::size_t(h);
        }
    };
    double distance, cell;
    std::vector<Vec3> nodes;
    std::vector<std::uint32_t> next;
    std::unordered_map<Key, std::uint32_t, Hash> cells;
    explicit Welder(double by) : distance(by), cell(by * 4) {}
    std::uint32_t add(Vec3 p)
    {
        auto at = [&](double v) { return std::int64_t(std::floor(v / cell)); };
        for (auto x = at(p.x - distance); x <= at(p.x + distance); ++x)
            for (auto y = at(p.y - distance); y <= at(p.y + distance); ++y)
                for (auto z = at(p.z - distance); z <= at(p.z + distance); ++z)
                    if (const auto found = cells.find({x, y, z}); found != cells.end())
                        for (auto i = found->second; i != none; i = next[i])
                            if (length(nodes[i] - p) <= distance)
                                return i;
        const auto id = std::uint32_t(nodes.size());
        nodes.push_back(p);
        auto [slot, fresh] = cells.emplace(Key{at(p.x), at(p.y), at(p.z)}, id);
        next.push_back(fresh ? none : slot->second);
        slot->second = id;
        return id;
    }
};
}
std::vector<std::vector<Vec3>> smooth_corner_normals(std::span<const SmoothingFace> faces)
{
    std::vector<std::vector<Vec3>> out(faces.size());
    // A brush with only axis-aligned faces and no setting has no curve segment: every corner of it is hard.
    std::vector<std::uint32_t> used;
    for (std::size_t first = 0; first < faces.size();)
    {
        std::size_t end = first;
        bool candidate = false;
        for (; end < faces.size() && faces[end].brush_id == faces[first].brush_id; ++end)
            candidate = candidate || faces[end].smoothing || !axial(faces[end].normal);
        for (; first < end; ++first)
            if (candidate && faces[first].points.size() >= 3 && faces[first].smoothing.value_or(1) != 0 &&
                std::isfinite(length(faces[first].normal)))
                used.push_back(std::uint32_t(first));
    }
    if (used.empty())
        return out;
    const double weld = weld_distance(faces);
    Welder welder(weld);
    struct Corner
    {
        std::uint32_t face, at;
    };
    std::vector<std::vector<std::uint32_t>> nodes(faces.size());
    for (const auto f : used)
        for (const auto &p : faces[f].points)
            nodes[f].push_back(welder.add(p));
    {
        // Faces of 2 solids lying on each other are inside the shape: they join nothing.
        std::map<std::vector<std::uint32_t>, std::vector<std::uint32_t>> outlines;
        for (const auto f : used)
        {
            auto key = nodes[f];
            std::sort(key.begin(), key.end());
            outlines[std::move(key)].push_back(f);
        }
        std::vector<char> hidden(faces.size());
        for (const auto &[outline, same] : outlines)
            for (std::size_t i = 0; i < same.size(); ++i)
                for (std::size_t j = i + 1; j < same.size(); ++j)
                    if (dot(faces[same[i]].normal, faces[same[j]].normal) < 0)
                        hidden[same[i]] = hidden[same[j]] = 1;
        std::erase_if(used, [&](std::uint32_t f) { return hidden[f] != 0; });
    }
    std::vector<std::vector<Corner>> at_node(welder.nodes.size());
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::vector<Corner>> edges;
    for (const auto f : used)
        for (std::uint32_t i = 0; i < nodes[f].size(); ++i)
        {
            at_node[nodes[f][i]].push_back({f, i});
            const auto a = nodes[f][i], b = nodes[f][(i + 1) % nodes[f].size()];
            if (!faces[f].smoothing && a != b)
                edges[std::minmax(a, b)].push_back({f, i});
        }
    // Smooth edges of faces without a setting: a segment pair that continues into a third equal segment.
    struct Link
    {
        std::uint32_t face, a, b;
    };
    std::vector<std::vector<Link>> pairs(faces.size()), smooth(faces.size());
    for (const auto &[edge, sides] : edges)
        for (std::size_t i = 0; i < sides.size(); ++i)
            for (std::size_t j = i + 1; j < sides.size(); ++j)
                if (curve_pair(faces[sides[i].face], sides[i].at, faces[sides[j].face], sides[j].at, weld))
                {
                    pairs[sides[i].face].push_back({sides[j].face, edge.first, edge.second});
                    pairs[sides[j].face].push_back({sides[i].face, edge.first, edge.second});
                }
    for (const auto f : used)
        for (const auto &link : pairs[f])
        {
            auto continues = [&](std::uint32_t from, std::uint32_t through) {
                return std::any_of(pairs[through].begin(), pairs[through].end(), [&](const Link &other) {
                    return other.face != from && (other.a != link.a || other.b != link.b) &&
                           same_run(faces[from], faces[through], faces[other.face], weld);
                });
            };
            if (continues(f, link.face) || continues(link.face, f))
                smooth[f].push_back(link);
        }
    std::vector<std::uint32_t> fan;
    for (const auto f : used)
    {
        const auto &face = faces[f];
        if (!face.smoothing && smooth[f].empty())
            continue;
        std::vector<Vec3> normals(face.points.size(), face.normal);
        bool curved = false;
        for (std::size_t i = 0; i < face.points.size(); ++i)
        {
            const auto node = nodes[f][i];
            fan.assign(1, f);
            if (face.smoothing)
            {
                for (const auto &corner : at_node[node])
                    if (corner.face != f && (faces[corner.face].smoothing.value_or(0) & *face.smoothing))
                        fan.push_back(corner.face);
            }
            else
                for (std::size_t k = 0; k < fan.size(); ++k)
                    for (const auto &link : smooth[fan[k]])
                        if ((link.a == node || link.b == node) &&
                            std::find(fan.begin(), fan.end(), link.face) == fan.end())
                            fan.push_back(link.face);
            Vec3 sum{};
            std::sort(fan.begin(), fan.end());
            for (const auto other : fan)
            {
                const auto &g = faces[other];
                // Faces turned 90 degrees or more apart have no common tangent surface.
                if (dot(g.normal, face.normal) <= 0)
                    continue;
                const auto at = std::size_t(std::find(nodes[other].begin(), nodes[other].end(), node) -
                                            nodes[other].begin());
                const auto count = g.points.size();
                const auto a = g.points[(at + 1) % count] - g.points[at],
                           b = g.points[(at + count - 1) % count] - g.points[at];
                sum = sum + g.normal * std::atan2(length(cross(a, b)), dot(a, b));
            }
            const auto normal = normalized(sum);
            if (!std::isfinite(length(normal)) || dot(normal, face.normal) <= 0 ||
                length(normal - face.normal) <= double(std::numeric_limits<float>::epsilon()))
                continue;
            normals[i] = normal;
            curved = true;
        }
        if (curved)
            out[f] = std::move(normals);
    }
    return out;
}
bool smoothing_linked(std::span<const SmoothingFace> a, std::span<const SmoothingFace> b)
{
    const double weld = std::max(weld_distance(a), weld_distance(b));
    for (const auto &f : a)
        for (const auto &g : b)
        {
            if (f.smoothing.has_value() != g.smoothing.has_value() || dot(f.normal, g.normal) <= 0)
                continue;
            for (std::size_t i = 0; i < f.points.size(); ++i)
                for (std::size_t j = 0; j < g.points.size(); ++j)
                {
                    if (f.smoothing)
                    {
                        if ((*f.smoothing & *g.smoothing) && length(f.points[i] - g.points[j]) <= weld)
                            return true;
                        continue;
                    }
                    const auto &p = f.points[i], &q = f.points[(i + 1) % f.points.size()];
                    const auto &r = g.points[j], &s = g.points[(j + 1) % g.points.size()];
                    if (((length(p - r) <= weld && length(q - s) <= weld) ||
                         (length(p - s) <= weld && length(q - r) <= weld)) &&
                        curve_pair(f, i, g, j, weld))
                        return true;
                }
        }
    return false;
}
void append_smoothing_faces(const Brush &brush, std::span<const FacePolygon> polygons, std::vector<SmoothingFace> &out)
{
    for (const auto &polygon : polygons)
    {
        const auto &face = brush.faces[polygon.face_index];
        out.push_back({brush.id, polygon.vertices,
                       normalized(cross(face.points[2] - face.points[0], face.points[1] - face.points[0])),
                       face.smoothing});
    }
}
bool assign_face_smoothing(Editor &editor, std::span<const FaceRef> faces, std::uint64_t revision,
                           std::optional<std::uint32_t> smoothing, std::string &error)
{
    error.clear();
    if (!faces.empty() && editor.revision() != revision)
    {
        error = "The picked face is stale; pick it again";
        return false;
    }
    std::set<std::pair<ObjectId, std::size_t>> picked;
    for (const auto &f : faces)
        picked.emplace(f.brush_id, f.face_index);
    const std::unordered_set<ObjectId> wanted(editor.selection().begin(), editor.selection().end());
    auto visit = [&](auto &document, auto &&act) {
        for (auto &entity : document.entities)
            for (auto &brush : entity.brushes)
                for (std::size_t i = 0; i < brush.faces.size(); ++i)
                    if (faces.empty() ? wanted.contains(brush.id) || wanted.contains(entity.id)
                                      : picked.contains({brush.id, i}))
                        act(brush.faces[i]);
    };
    std::size_t targets = 0, changed = 0;
    visit(editor.document(), [&](const Face &face) {
        ++targets;
        changed += face.smoothing != smoothing;
    });
    if (!targets)
    {
        error = "Select brushes or pick a face";
        return false;
    }
    if (!changed)
        return false;
    Document staged = editor.document();
    visit(staged, [&](Face &face) { face.smoothing = smoothing; });
    return editor.apply_document(std::move(staged), error);
}
void test_map_face_smoothing()
{
    auto need = [](bool ok, const std::string &what) {
        if (!ok)
            throw std::runtime_error(what);
    };
    auto shade = [&](const std::vector<Brush> &brushes) {
        std::vector<std::vector<FacePolygon>> polygons_of(brushes.size());
        std::vector<SmoothingFace> faces;
        std::string error;
        for (std::size_t i = 0; i < brushes.size(); ++i)
        {
            need(polygons(brushes[i], polygons_of[i], error), "smoothing test brush: " + error);
            append_smoothing_faces(brushes[i], polygons_of[i], faces);
        }
        struct Result
        {
            std::vector<std::vector<Vec3>> normals;
            std::vector<Vec3> points, flat;
        } out;
        out.normals = smooth_corner_normals(faces);
        for (std::size_t f = 0; f < faces.size(); ++f)
        {
            // The caps of an upright shape stay hard.
            need(std::abs(faces[f].normal.z) < .999 || out.normals[f].empty(), "a cap was smoothed");
            for (std::size_t k = 0; k < faces[f].points.size(); ++k)
            {
                out.points.push_back(faces[f].points[k]);
                out.flat.push_back(out.normals[f].empty() ? faces[f].normal : out.normals[f][k]);
            }
        }
        return out;
    };
    auto smoothed = [](const auto &result) {
        return std::size_t(std::count_if(result.normals.begin(), result.normals.end(),
                                         [](const auto &n) { return !n.empty(); }));
    };
    auto build = [&](BrushPrimitiveKind kind, unsigned segments) {
        BrushPrimitiveOptions o;
        o.kind = kind;
        o.segments = segments;
        o.radius = 128;
        o.top_radius = 32;
        o.height = 96;
        o.thickness = 16;
        o.start_angle = 0;
        o.end_angle = 180;
        BrushPrimitiveGeometry geometry;
        std::string error;
        need(make_brush_primitive(o, geometry, error), "smoothing test shape: " + error);
        for (std::size_t i = 0; i < geometry.brushes.size(); ++i)
            geometry.brushes[i].id = i + 1;
        return geometry.brushes;
    };
    for (const auto &[kind, segments, sides] :
         {std::tuple{BrushPrimitiveKind::CurvedWall, 8u, std::size_t(16)},
          std::tuple{BrushPrimitiveKind::Cylinder, 16u, std::size_t(16)},
          std::tuple{BrushPrimitiveKind::Cone, 16u, std::size_t(16)}})
    {
        auto brushes = build(kind, segments);
        const auto authored = shade(brushes);
        need(smoothed(authored) == sides, "a curve kept hard segments");
        for (auto &brush : brushes)
            for (auto &face : brush.faces)
                face.smoothing.reset();
        const auto derived = shade(brushes);
        need(derived.flat.size() == authored.flat.size(), "smoothing changed the shape");
        for (std::size_t i = 0; i < derived.flat.size(); ++i)
            need(length(derived.flat[i] - authored.flat[i]) < 1e-6, "a curve without the setting shades differently");
        for (auto &brush : brushes)
            for (auto &face : brush.faces)
                face.smoothing = 0;
        need(smoothed(shade(brushes)) == 0, "hard faces were smoothed");
    }
    // 4-sided shapes have real corners.
    for (const auto kind : {BrushPrimitiveKind::Cylinder, BrushPrimitiveKind::Cone})
    {
        auto brushes = build(kind, 4);
        need(smoothed(shade(brushes)) == 0, "a square shape was smoothed");
        for (auto &face : brushes.front().faces)
            face.smoothing.reset();
        need(smoothed(shade(brushes)) == 0, "a square shape without the setting was smoothed");
    }
    // The setting survives a project save.
    Document document;
    Entity world;
    world.id = 1;
    world.set_property("classname", "worldspawn");
    world.brushes = build(BrushPrimitiveKind::Cylinder, 12);
    world.brushes.front().id = 2;
    world.brushes.front().faces.back().smoothing.reset();
    world.brushes.front().faces.front().smoothing = 6;
    document.next_id = 3;
    document.entities.push_back(world);
    std::string text, error;
    Document read;
    need(serialize_project(document, text, error) && parse_project(text, read, error), "smoothing project: " + error);
    const auto &before = document.entities.front().brushes.front().faces;
    const auto &after = read.entities.front().brushes.front().faces;
    need(before.size() == after.size(), "smoothing project lost faces");
    for (std::size_t i = 0; i < before.size(); ++i)
        need(before[i].smoothing == after[i].smoothing, "smoothing was lost in the project");
}
}
