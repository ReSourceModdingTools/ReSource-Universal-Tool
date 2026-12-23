// Original closed convex brush primitives. Curves are segmented solid volumes.
#include "modules/ReBuild/map_brush_primitives.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <numbers>
#include <set>
namespace rsr::map
{
namespace
{
bool finite(Vec3 p)
{
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}
Vec3 mapped(Vec3 p, const BrushPrimitiveOptions &o, Vec3 pivot)
{
    switch (o.axis)
    {
    case BrushPrimitiveAxis::X:
        return pivot + Vec3{p.z, p.x, p.y};
    case BrushPrimitiveAxis::Y:
        return pivot + Vec3{p.y, p.z, p.x};
    default:
        return pivot + p;
    }
}
bool material_ok(std::string_view text)
{
    if (text.empty() || text.size() > 1024)
        return false;
    for (unsigned char c : text)
        if (c <= 32 || c == '"' || c == '{' || c == '}' || c == '(' || c == ')')
            return false;
    return true;
}
void face(Brush &brush, std::vector<Vec3> points, Vec3 inside, const std::string &material,
          BrushPrimitiveGeometry &geometry, std::uint32_t smoothing = 0)
{
    std::vector<Vec3> unique;
    for (auto p : points)
        if (unique.empty() || length(p - unique.back()) > 1e-8)
            unique.push_back(p);
    if (unique.size() > 1 && length(unique.front() - unique.back()) < 1e-8)
        unique.pop_back();
    if (unique.size() < 3)
        return;
    std::array<Vec3, 3> plane{};
    bool found = false;
    for (std::size_t i = 1; i + 1 < unique.size(); ++i)
        if (length(cross(unique[i] - unique[0], unique[i + 1] - unique[0])) > 1e-8)
        {
            plane = {unique[0], unique[i], unique[i + 1]};
            found = true;
            break;
        }
    if (!found)
        return;
    // Native classic .map convention uses cross(p2-p0,p1-p0) outward.
    if (dot(cross(plane[2] - plane[0], plane[1] - plane[0]), inside - plane[0]) > 0)
    {
        std::reverse(unique.begin(), unique.end());
        std::swap(plane[1], plane[2]);
    }
    Face f;
    f.points = plane;
    f.material = material;
    f.smoothing = smoothing;
    brush.faces.push_back(std::move(f));
    for (std::size_t i = 0; i < unique.size(); ++i)
        geometry.edges.push_back({unique[i], unique[(i + 1) % unique.size()]});
    for (std::size_t i = 1; i + 1 < unique.size(); ++i)
        geometry.triangles.push_back({unique[0], unique[i + 1], unique[i]});
}
}
bool make_brush_primitive(const BrushPrimitiveOptions &o, BrushPrimitiveGeometry &output, std::string &error)
{
    error.clear();
    if (!finite(o.pivot) || !std::isfinite(o.radius) || !std::isfinite(o.top_radius) || !std::isfinite(o.height) ||
        !std::isfinite(o.thickness) || !std::isfinite(o.start_angle) || !std::isfinite(o.end_angle) ||
        !std::isfinite(o.grid))
    {
        error = "Primitive dimensions and pivot must be finite";
        return false;
    }
    bool ring = o.kind == BrushPrimitiveKind::CurvedWall || o.kind == BrushPrimitiveKind::Arch;
    // A cylinder/cone is one brush with segments + 2 planes; brushes have no plane-count bound.
    // Curved walls and arches emit 1 brush per segment, so only the per-segment angle bounds them.
    if (o.radius < .01 || o.height < .01 || o.top_radius < 0 || o.segments < 1 || !material_ok(o.material))
    {
        error = "Use positive dimensions and a valid material";
        return false;
    }
    double sweep = o.end_angle - o.start_angle;
    if (ring && (o.thickness < .01 || o.thickness >= o.radius || std::abs(sweep) < .01 ||
                 std::abs(sweep) > 360.000001 || std::abs(sweep) / o.segments >= 179))
    {
        error =
            "Wall thickness must be smaller than radius; use a nonzero sweep up to 360 degrees with segments below 179 "
            "degrees";
        return false;
    }
    if (!ring && o.segments < 3)
    {
        error = "Cylinder and cone require at least three sides";
        return false;
    }
    if (static_cast<unsigned>(o.axis) > 2 || static_cast<unsigned>(o.kind) > 3)
    {
        error = "Unknown primitive type or axis";
        return false;
    }
    Vec3 pivot = o.pivot;
    if (o.snap_pivot && o.grid > 0)
    {
        pivot.x = std::round(pivot.x / o.grid) * o.grid;
        pivot.y = std::round(pivot.y / o.grid) * o.grid;
        pivot.z = std::round(pivot.z / o.grid) * o.grid;
    }
    BrushPrimitiveGeometry result;
    // The segments of the curve share a smoothing group; caps and ends stay hard. Segments that turn by 90 degrees
    // or more make corners, not a curve.
    const std::uint32_t curve = (ring ? std::abs(sweep) : 360.) / o.segments < 90 ? 1 : 0;
    auto point = [&](double radius, double angle, double z) {
        double a = angle * std::numbers::pi / 180.;
        return mapped({radius * std::cos(a), radius * std::sin(a), z}, o, pivot);
    };
    if (ring)
    {
        for (unsigned i = 0; i < o.segments; ++i)
        {
            double a = o.start_angle + sweep * i / o.segments, b = o.start_angle + sweep * (i + 1) / o.segments;
            std::array<Vec3, 8> v{point(o.radius, a, 0),
                                  point(o.radius, b, 0),
                                  point(o.radius - o.thickness, b, 0),
                                  point(o.radius - o.thickness, a, 0),
                                  point(o.radius, a, o.height),
                                  point(o.radius, b, o.height),
                                  point(o.radius - o.thickness, b, o.height),
                                  point(o.radius - o.thickness, a, o.height)};
            Vec3 center{};
            for (auto p : v)
                center = center + p * (1. / 8.);
            Brush brush;
            face(brush, {v[0], v[1], v[2], v[3]}, center, o.material, result);
            face(brush, {v[4], v[5], v[6], v[7]}, center, o.material, result);
            for (unsigned side = 0; side < 4; ++side)
            {
                auto next = (side + 1) % 4;
                face(brush, {v[side], v[next], v[next + 4], v[side + 4]}, center, o.material, result,
                     side % 2 ? 0 : curve);
            }
            result.brushes.push_back(std::move(brush));
        }
    }
    else
    {
        Brush brush;
        std::vector<Vec3> bottom, top;
        double upper = o.kind == BrushPrimitiveKind::Cylinder ? o.radius : o.top_radius;
        for (unsigned i = 0; i < o.segments; ++i)
        {
            double angle = o.start_angle + 360. * i / o.segments;
            bottom.push_back(point(o.radius, angle, 0));
            top.push_back(point(upper, angle, o.height));
        }
        Vec3 center = mapped({0, 0, o.height * .5}, o, pivot);
        face(brush, bottom, center, o.material, result);
        if (upper > 0)
            face(brush, top, center, o.material, result);
        for (unsigned i = 0; i < o.segments; ++i)
        {
            auto next = (i + 1) % o.segments;
            face(brush, {bottom[i], bottom[next], top[next], top[i]}, center, o.material, result, curve);
        }
        result.brushes.push_back(std::move(brush));
    }
    bool first = true;
    for (const auto &edge : result.edges)
        for (auto p : edge)
        {
            if (!finite(p) || std::max({std::abs(p.x), std::abs(p.y), std::abs(p.z)}) > 1e7)
            {
                error = "Primitive extends outside supported map coordinates";
                return false;
            }
            if (first)
            {
                result.minimum = result.maximum = p;
                first = false;
            }
            else
            {
                result.minimum = {std::min(result.minimum.x, p.x), std::min(result.minimum.y, p.y),
                                  std::min(result.minimum.z, p.z)};
                result.maximum = {std::max(result.maximum.x, p.x), std::max(result.maximum.y, p.y),
                                  std::max(result.maximum.z, p.z)};
            }
        }
    output = std::move(result);
    return true;
}
bool apply_brush_primitive(Editor &editor, const BrushPrimitiveOptions &options, std::vector<ObjectId> &created,
                           std::string &error)
{
    BrushPrimitiveGeometry geometry;
    if (!make_brush_primitive(options, geometry, error))
        return false;
    const auto &original = editor.document();
    std::size_t needed = geometry.brushes.size() + (options.group_as_entity ? 1 : 0);
    if (!original.next_id || original.next_id > max_next_id || needed > max_next_id - original.next_id)
    {
        error = "Not enough object IDs remain";
        return false;
    }
    Document next = original;
    std::vector<ObjectId> ids;
    Entity *target = nullptr;
    if (options.group_as_entity)
    {
        if (options.group_classname.empty() || options.group_classname == "worldspawn")
        {
            error = "Brush group requires a non-world entity classname";
            return false;
        }
        Entity group;
        group.id = next.next_id++;
        group.set_property("classname", options.group_classname);
        ids.push_back(group.id);
        next.entities.push_back(std::move(group));
        target = &next.entities.back();
    }
    else
    {
        for (auto &entity : next.entities)
            if (entity.property("classname") == "worldspawn")
            {
                target = &entity;
                break;
            }
        if (!target)
        {
            error = "Map has no worldspawn for the new brushes";
            return false;
        }
    }
    for (auto &brush : geometry.brushes)
    {
        brush.id = next.next_id++;
        if (!options.group_as_entity)
            ids.push_back(brush.id);
        target->brushes.push_back(std::move(brush));
    }
    if (!editor.apply_document(std::move(next), error))
        return false;
    std::string selection_error;
    editor.select_many(ids, selection_error);
    created = std::move(ids);
    return true;
}
namespace
{
// Visits every selected brush (directly or through its entity), point entity origin and mesh layer.
template <class Brushes, class Origins, class Meshes>
void visit_selection(const Document &d, const std::vector<ObjectId> &selection, Brushes &&brush, Origins &&origin,
                     Meshes &&mesh)
{
    std::set<ObjectId> wanted(selection.begin(), selection.end());
    for (std::size_t e = 0; e < d.entities.size(); ++e)
    {
        const auto &entity = d.entities[e];
        const bool whole = wanted.contains(entity.id) && entity.property("classname") != "worldspawn";
        if (whole && !entity.property("origin").empty())
            origin(e);
        for (std::size_t b = 0; b < entity.brushes.size(); ++b)
            if (whole || wanted.contains(entity.brushes[b].id))
                brush(e, b);
    }
    for (std::size_t t = 0; t < d.terrains.size(); ++t)
        if (wanted.contains(d.terrains[t].id))
            mesh(t);
}
// The same visit, in the same document order, over only the entities holding the selection (located through the
// editor's id index): the cost follows the selection, not the document. Mesh layers are searched only for ids that
// name no entity or brush.
template <class Brushes, class Origins, class Meshes>
void visit_selection(const Editor &editor, const std::vector<ObjectId> &selection, Brushes &&brush, Origins &&origin,
                     Meshes &&mesh)
{
    const auto &d = editor.document();
    std::set<ObjectId> wanted(selection.begin(), selection.end());
    std::vector<std::size_t> holders;
    holders.reserve(selection.size());
    bool unresolved = false;
    for (const auto id : selection)
        if (const auto at = editor.entity_holding(id); at < d.entities.size())
            holders.push_back(at);
        else
            unresolved = true;
    std::sort(holders.begin(), holders.end());
    holders.erase(std::unique(holders.begin(), holders.end()), holders.end());
    for (const auto e : holders)
    {
        const auto &entity = d.entities[e];
        const bool whole = wanted.contains(entity.id) && entity.property("classname") != "worldspawn";
        if (whole && !entity.property("origin").empty())
            origin(e);
        for (std::size_t b = 0; b < entity.brushes.size(); ++b)
            if (whole || wanted.contains(entity.brushes[b].id))
                brush(e, b);
    }
    if (unresolved)
        for (std::size_t t = 0; t < d.terrains.size(); ++t)
            if (wanted.contains(d.terrains[t].id))
                mesh(t);
}
template <class Visit> bool selection_extent_of(const Document &d, Visit &&visit, Vec3 &minimum, Vec3 &maximum)
{
    constexpr double inf = std::numeric_limits<double>::infinity();
    Vec3 lo{inf, inf, inf}, hi{-inf, -inf, -inf};
    auto grow = [&](Vec3 p) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    };
    std::vector<FacePolygon> faces;
    std::string error;
    visit(
        [&](std::size_t e, std::size_t b) {
            if (polygons(d.entities[e].brushes[b], faces, error))
                for (const auto &f : faces)
                    for (const auto &v : f.vertices)
                        grow(v);
        },
        [&](std::size_t e) {
            const auto &entity = d.entities[e];
            // A brush entity's extent is its brushes; its origin key is only a pivot.
            if (entity.brushes.empty())
                grow(entity.origin());
        },
        [&](std::size_t t) {
            for (const auto &v : d.terrains[t].vertices)
                grow({v.position.x, v.position.y, v.position.z});
        });
    if (!(lo.x <= hi.x && lo.y <= hi.y && lo.z <= hi.z))
        return false;
    minimum = lo;
    maximum = hi;
    return true;
}
std::string origin_text(Vec3 p)
{
    char text[96];
    std::snprintf(text, sizeof text, "%.10g %.10g %.10g", p.x, p.y, p.z);
    return text;
}
}
bool selection_extent(const Document &d, const std::vector<ObjectId> &selection, Vec3 &minimum, Vec3 &maximum)
{
    return selection_extent_of(
        d, [&](auto &&brush, auto &&origin, auto &&mesh) { visit_selection(d, selection, brush, origin, mesh); },
        minimum, maximum);
}
bool selection_extent(const Editor &editor, const std::vector<ObjectId> &selection, Vec3 &minimum, Vec3 &maximum)
{
    return selection_extent_of(
        editor.document(),
        [&](auto &&brush, auto &&origin, auto &&mesh) { visit_selection(editor, selection, brush, origin, mesh); },
        minimum, maximum);
}
bool resize_selection(Editor &editor, Vec3 from_lo, Vec3 from_hi, Vec3 to_lo, Vec3 to_hi, std::string &error)
{
    error.clear();
    if (!finite(from_lo) || !finite(from_hi) || !finite(to_lo) || !finite(to_hi))
    {
        error = "Size must be a finite number";
        return false;
    }
    // Per axis: p' = to_lo + (p - from_lo) * k. An axis the selection has no extent on (a point, a flat layer) moves
    // with the box but cannot be stretched.
    Vec3 k{1, 1, 1};
    for (auto axis : {&Vec3::x, &Vec3::y, &Vec3::z})
    {
        const double from = from_hi.*axis - from_lo.*axis, to = to_hi.*axis - to_lo.*axis;
        if (!(to > 0) && from > 0)
        {
            error = "Width, depth and height must stay above 0";
            return false;
        }
        k.*axis = from > 0 ? to / from : 1;
    }
    if (k.x == 1 && k.y == 1 && k.z == 1 && to_lo.x == from_lo.x && to_lo.y == from_lo.y && to_lo.z == from_lo.z &&
        to_hi.x == from_hi.x && to_hi.y == from_hi.y && to_hi.z == from_hi.z)
        return false;
    // An axis without extent has every point on one coordinate: it lands on the middle of the new box.
    auto axis_map = [&](double p, double from0, double from1, double to0, double to1, double scale) {
        return from1 > from0 ? to0 + (p - from0) * scale : (to0 + to1) * .5;
    };
    auto map = [&](Vec3 p) {
        return Vec3{axis_map(p.x, from_lo.x, from_hi.x, to_lo.x, to_hi.x, k.x),
                    axis_map(p.y, from_lo.y, from_hi.y, to_lo.y, to_hi.y, k.y),
                    axis_map(p.z, from_lo.z, from_hi.z, to_lo.z, to_hi.z, k.z)};
    };
    const auto &document = editor.document();
    std::vector<Brush> brushes;
    bool whole_document = false;
    visit_selection(
        editor, editor.selection(),
        [&](std::size_t e, std::size_t b) {
            Brush brush = document.entities[e].brushes[b];
            // Plane points map affinely; a positive per-axis scale keeps every plane's outward winding.
            for (auto &f : brush.faces)
                for (auto &p : f.points)
                    p = map(p);
            brushes.push_back(std::move(brush));
        },
        [&](std::size_t) { whole_document = true; }, [&](std::size_t) { whole_document = true; });
    if (brushes.empty() && !whole_document)
    {
        error = "Select brushes, brush entities or mesh layers to resize";
        return false;
    }
    if (!whole_document)
        return editor.replace_brushes(std::move(brushes), error);
    // Entity origins or mesh layers change too: one validated document edit.
    Document next = document;
    std::size_t next_brush = 0;
    visit_selection(
        document, editor.selection(),
        [&](std::size_t e, std::size_t b) { next.entities[e].brushes[b] = std::move(brushes[next_brush++]); },
        [&](std::size_t e) { next.entities[e].move([&](Vec3 q) { return map(q); }); },
        [&](std::size_t t) {
            for (auto &v : next.terrains[t].vertices)
            {
                const Vec3 p = map({v.position.x, v.position.y, v.position.z});
                v.position = {p.x, p.y, p.z};
                // Normals transform by the inverse scale.
                Vec3 n{v.normal.x / k.x, v.normal.y / k.y, v.normal.z / k.z};
                const double length = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
                if (length > 0)
                    v.normal = {n.x / length, n.y / length, n.z / length};
            }
        });
    return editor.apply_document(std::move(next), error);
}
}
