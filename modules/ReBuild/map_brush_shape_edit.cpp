// Extrude, inset and bevel on convex plane-set brushes, built from the shared half-space clip (map_brush_clip.cpp).
#include "modules/ReBuild/map_brush_shape_edit.hpp"
#include "modules/ReBuild/map_brush_clip.hpp"
#include "formats/map_compile.hpp"
#include "modules/ReBuild/map_face_edit.hpp"
#include <string_view>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>
namespace rsr::map
{
namespace
{
constexpr double tolerance = brush_vertex_tolerance;
// A literal costs nothing while the check passes; a string is read only after the check has filled it.
void need(bool pass, const char *why)
{
    if (!pass)
        throw std::runtime_error(std::string(why));
}
void need(bool pass, const std::string &why)
{
    if (!pass)
        throw std::runtime_error(std::string(why));
}
std::string units(double value)
{
    char text[64];
    std::snprintf(text, sizeof(text), "%.6g", value);
    return text;
}
bool same_point(Vec3 a, Vec3 b)
{
    return length(a - b) <= tolerance;
}
struct HalfSpace // keeps dot(normal, p) <= distance
{
    Vec3 normal;
    double distance{};
    HalfSpace flipped() const
    {
        return {normal * -1., -distance};
    }
    double side(Vec3 p) const
    {
        return dot(normal, p) - distance;
    }
};
HalfSpace through(Vec3 normal, Vec3 point)
{
    return {normal, dot(normal, point)};
}
Vec3 outward(const Face &f)
{
    return normalized(cross(f.points[2] - f.points[0], f.points[1] - f.points[0]));
}
std::vector<FacePolygon> faces_of(const Brush &b)
{
    std::vector<FacePolygon> out;
    std::string error;
    need(polygons(b, out, error), error);
    return out;
}
// The record's material, projection, flags and contents on the plane of a counterclockwise triangle.
Face face_on(Face record, Vec3 a, Vec3 b, Vec3 c)
{
    record.points = {a, c, b};
    return record;
}
// The texture travels with a face that moves by `offset`.
Face moved_texture(Face record, Vec3 normal, Vec3 offset)
{
    const auto before = brush_texel_uv({}, normal, record.uv), after = brush_texel_uv(offset, normal, record.uv);
    record.uv.shift_u += before[0] - after[0];
    record.uv.shift_v += before[1] - after[1];
    return record;
}
// Cuts `brush` down to the half space; the cut face takes `record`. False when nothing solid is left.
bool keep(Brush &brush, const HalfSpace &space, const Face &record)
{
    double low = INFINITY, high = -INFINITY;
    for (const auto &f : faces_of(brush))
        for (auto v : f.vertices)
        {
            low = std::min(low, space.side(v));
            high = std::max(high, space.side(v));
        }
    if (low >= -tolerance)
        return false;
    if (high <= tolerance)
        return true;
    BrushClipOptions o;
    o.normal = space.normal;
    o.distance = space.distance;
    o.cap_material = record.material;
    Brush next;
    std::string error;
    if (!clip_brush(brush, o, next, error))
    {
        need(error.empty(), error);
        return true;
    }
    // The cut plane is defined by its widest-spread corners, so later cuts and saving keep it exact.
    const std::size_t cap = next.faces.size() - 1;
    for (const auto &f : faces_of(next))
        if (f.face_index == cap)
        {
            const Vec3 a = f.vertices[0];
            Vec3 b = a, c = a;
            for (auto v : f.vertices)
                if (length(v - a) > length(b - a))
                    b = v;
            for (auto v : f.vertices)
                if (length(cross(b - a, v - a)) > length(cross(b - a, c - a)))
                    c = v;
            next.faces[cap] = dot(cross(b - a, c - a), space.normal) > 0 ? face_on(record, a, b, c)
                                                                          : face_on(record, a, c, b);
        }
    brush = std::move(next);
    return true;
}
struct Outline // one face to edit: polygon counterclockwise around the outward normal, walls[i] on edge i -> i+1
{
    FacePolygon polygon;
    Vec3 normal;
    Face record;
    std::vector<HalfSpace> walls;
};
std::vector<Outline> outlines(const Brush &source, std::span<const std::size_t> wanted)
{
    const auto all = faces_of(source);
    std::vector<Outline> out;
    std::vector<std::size_t> seen;
    for (auto index : wanted)
    {
        if (std::find(seen.begin(), seen.end(), index) != seen.end())
            continue;
        seen.push_back(index);
        const auto it =
            std::find_if(all.begin(), all.end(), [&](const FacePolygon &f) { return f.face_index == index; });
        need(it != all.end(), "The selected face no longer exists.");
        Outline o{*it, outward(source.faces[index]), source.faces[index], {}};
        const auto &v = o.polygon.vertices;
        for (std::size_t i = 0; i < v.size(); ++i)
            o.walls.push_back(through(normalized(cross(v[(i + 1) % v.size()] - v[i], o.normal)), v[i]));
        out.push_back(std::move(o));
    }
    return out;
}
// Where an edited face ends up: every result polygon on this plane inside these walls belongs to it.
struct Target
{
    HalfSpace plane;
    std::vector<HalfSpace> walls;
};
void collect_picks(BrushShapeResult &result, const std::vector<Target> &targets)
{
    for (std::size_t i = 0; i < result.brushes.size(); ++i)
        for (auto &f : faces_of(result.brushes[i]))
        {
            const Vec3 n = outward(result.brushes[i].faces[f.face_index]);
            if (std::any_of(targets.begin(), targets.end(), [&](const Target &t) {
                    return dot(n, t.plane.normal) > 0 &&
                           std::all_of(f.vertices.begin(), f.vertices.end(), [&](Vec3 v) {
                               return std::abs(t.plane.side(v)) <= tolerance &&
                                      std::all_of(t.walls.begin(), t.walls.end(),
                                                  [&](const HalfSpace &w) { return w.side(v) <= tolerance; });
                           });
                }))
                result.picks.push_back({i, std::move(f)});
        }
}
template <class Edit> bool run(BrushShapeResult &result, std::string &error, Edit edit)
{
    error.clear();
    result = {};
    try
    {
        if (edit())
            return true;
    }
    catch (const std::exception &x)
    {
        error = x.what();
    }
    result = {};
    return false;
}
bool shares_edge(const FacePolygon &f, Vec3 a, Vec3 b)
{
    const auto has = [&](Vec3 p) {
        return std::any_of(f.vertices.begin(), f.vertices.end(), [&](Vec3 v) { return same_point(v, p); });
    };
    return has(a) && has(b);
}
struct Cut
{
    HalfSpace space;
    Face record;
};
}
bool extrude_brush_faces(const Brush &source, std::span<const std::size_t> faces, double distance,
                         BrushShapeResult &result, std::string &error)
{
    return run(result, error, [&] {
        need(std::isfinite(distance), "The extrude distance must be a number.");
        const auto open = outlines(source, faces);
        if (open.empty() || std::abs(distance) <= tolerance)
            return false;
        std::vector<Target> targets;
        result.brushes.push_back(source);
        const auto around = faces_of(source);
        for (const auto &o : open)
        {
            const auto &v = o.polygon.vertices;
            const Vec3 move = o.normal * distance;
            const Face front = moved_texture(o.record, o.normal, move);
            targets.push_back({through(o.normal, v[0] + move), o.walls});
            if (distance > 0)
            {
                Brush prism;
                prism.id = source.id;
                prism.faces.push_back(face_on(front, v[0] + move, v[1] + move, v[2] + move));
                prism.faces.push_back(face_on(o.record, v[0], v[2], v[1]));
                for (std::size_t i = 0; i < v.size(); ++i)
                {
                    const Vec3 a = v[i], b = v[(i + 1) % v.size()];
                    const auto beside = std::find_if(around.begin(), around.end(), [&](const FacePolygon &f) {
                        return f.face_index != o.polygon.face_index && shares_edge(f, a, b);
                    });
                    prism.faces.push_back(face_on(
                        beside == around.end() ? o.record : source.faces[beside->face_index], a, b, b + move));
                }
                faces_of(prism);
                result.brushes.push_back(std::move(prism));
                continue;
            }
            std::vector<Brush> pieces;
            for (auto rest : result.brushes)
            {
                bool solid = true;
                for (const auto &wall : o.walls)
                {
                    Brush beside = rest;
                    if (keep(beside, wall.flipped(), o.record))
                        pieces.push_back(std::move(beside));
                    if (!(solid = keep(rest, wall, o.record)))
                        break;
                }
                if (solid && keep(rest, through(o.normal, v[0] + move), front))
                    pieces.push_back(std::move(rest));
            }
            need(!pieces.empty(), "Extruding " + units(-distance) +
                                      " units inward removes the whole brush. Use a smaller distance.");
            result.brushes = std::move(pieces);
        }
        collect_picks(result, targets);
        return true;
    });
}
bool inset_brush_faces(const Brush &source, std::span<const std::size_t> faces, double amount,
                       BrushShapeResult &result, std::string &error)
{
    return run(result, error, [&] {
        need(std::isfinite(amount) && amount >= 0, "The inset must be 0 or more.");
        const auto open = outlines(source, faces);
        if (open.empty() || amount <= tolerance)
            return false;
        std::vector<Target> targets;
        result.brushes.push_back(source);
        for (const auto &o : open)
        {
            // Inner outline: the face cut by every edge line moved inward. Short edges can vanish on the way.
            const std::string wide = "An inset of " + units(amount) + " units is wider than the face.";
            std::vector<HalfSpace> inner = o.walls;
            std::vector<Vec3> polygon = o.polygon.vertices;
            for (auto &wall : inner)
            {
                wall.distance -= amount;
                std::vector<Vec3> cut;
                for (std::size_t i = 0; i < polygon.size(); ++i)
                {
                    const Vec3 a = polygon[i], b = polygon[(i + 1) % polygon.size()];
                    const double da = wall.side(a), db = wall.side(b);
                    if (da <= 0)
                        cut.push_back(a);
                    if ((da < 0 && db > 0) || (da > 0 && db < 0))
                        cut.push_back(a + (b - a) * (da / (da - db)));
                }
                polygon = std::move(cut);
                need(polygon.size() >= 3, wide);
            }
            struct Edge
            {
                HalfSpace wall;
                Vec3 end;
            };
            std::vector<Edge> edges;
            for (const auto &wall : inner)
            {
                const Vec3 along = cross(o.normal, wall.normal);
                double from = INFINITY, to = -INFINITY;
                Vec3 end{};
                for (auto p : polygon)
                    if (std::abs(wall.side(p)) <= tolerance)
                    {
                        from = std::min(from, dot(along, p));
                        if (dot(along, p) > to)
                        {
                            to = dot(along, p);
                            end = p;
                        }
                    }
                if (to - from > tolerance)
                    edges.push_back({wall, end});
            }
            need(edges.size() >= 3, wide);
            // Mitre planes run outward from each inner corner; past them starts the next edge's piece.
            std::vector<HalfSpace> mitres;
            for (std::size_t i = 0; i < edges.size(); ++i)
                mitres.push_back(through(
                    cross(o.normal, normalized(edges[i].wall.normal + edges[(i + 1) % edges.size()].wall.normal)),
                    edges[i].end));
            std::vector<Brush> pieces;
            const auto part = [&](Brush piece, const std::vector<HalfSpace> &spaces) {
                for (const auto &space : spaces)
                    if (!keep(piece, space, o.record))
                        return;
                pieces.push_back(std::move(piece));
            };
            std::vector<HalfSpace> column;
            for (const auto &edge : edges)
                column.push_back(edge.wall);
            for (const auto &piece : result.brushes)
            {
                part(piece, column);
                for (std::size_t i = 0; i < edges.size(); ++i)
                    part(piece, {edges[i].wall.flipped(), mitres[i],
                                 mitres[(i + edges.size() - 1) % edges.size()].flipped()});
            }
            result.brushes = std::move(pieces);
            targets.push_back({through(o.normal, o.polygon.vertices[0]), std::move(column)});
        }
        collect_picks(result, targets);
        return true;
    });
}
bool bevel_brush(const Brush &source, std::span<const std::array<Vec3, 2>> edges, std::span<const Vec3> vertices,
                 double width, int segments, BrushShapeResult &result, std::string &error)
{
    return run(result, error, [&] {
        need(std::isfinite(width) && width >= 0, "The bevel width must be 0 or more.");
        need(segments >= 1, "A bevel needs at least 1 segment.");
        if ((edges.empty() && vertices.empty()) || width <= tolerance)
            return false;
        const auto all = faces_of(source);
        const auto too_wide = [&](double most, const char *what) {
            need(width <= most + tolerance, "A bevel of " + units(width) + " units is wider than " + what +
                                                " allows (" + units(most) + ").");
        };
        std::vector<Cut> cuts;
        for (const auto &edge : edges)
        {
            const Vec3 a = edge[0], along = normalized(edge[1] - edge[0]);
            Vec3 normal[2], inward[2];
            const Face *record[2]{};
            int sides = 0;
            for (const auto &f : all)
                if (sides < 2 && shares_edge(f, edge[0], edge[1]))
                {
                    const Vec3 n = outward(source.faces[f.face_index]);
                    Vec3 u = cross(n, along);
                    double reach = 0;
                    for (auto v : f.vertices)
                        if (const double d = dot(v - a, u); std::abs(d) > std::abs(reach))
                            reach = d;
                    if (reach < 0)
                        u = u * -1.;
                    too_wide(std::abs(reach), "a face beside the edge");
                    normal[sides] = n;
                    inward[sides] = u;
                    record[sides++] = &source.faces[f.face_index];
                }
            need(sides == 2, "The selected edge no longer exists.");
            // Profile: the circle that touches both faces `width` from the edge, as `segments` chords.
            const double turn = std::atan2(length(cross(normal[0], normal[1])), dot(normal[0], normal[1]));
            const double radius = width * std::tan((std::acos(-1.) - turn) / 2);
            const auto toward = [&](double t) {
                return normalized(normal[0] * std::sin((1 - t) * turn) + normal[1] * std::sin(t * turn));
            };
            const Vec3 center = a + inward[0] * width - normal[0] * radius;
            for (int k = 0; k < segments; ++k)
            {
                Face facet = *record[2 * k < segments ? 0 : 1];
                // The facets of a round profile are 1 curve; a single facet or turns of 90 degrees or more are corners.
                facet.smoothing = segments > 1 && turn / segments < std::acos(0.) ? 1 : 0;
                cuts.push_back({through(toward((k + .5) / segments), center + toward(double(k) / segments) * radius),
                                std::move(facet)});
            }
        }
        for (std::size_t vi = 0; vi < vertices.size(); ++vi)
        {
            const Vec3 at = vertices[vi];
            std::vector<Vec3> ends; // neighbours along the brush edges
            std::vector<const FacePolygon *> fan;
            for (const auto &f : all)
                for (std::size_t i = 0; i < f.vertices.size(); ++i)
                    if (same_point(f.vertices[i], at))
                    {
                        fan.push_back(&f);
                        for (auto j : {(i + 1) % f.vertices.size(), (i + f.vertices.size() - 1) % f.vertices.size()})
                            if (std::none_of(ends.begin(), ends.end(),
                                             [&](Vec3 p) { return same_point(p, f.vertices[j]); }))
                                ends.push_back(f.vertices[j]);
                    }
            need(ends.size() >= 3, "The selected vertex no longer exists.");
            for (auto &p : ends)
            {
                // Two bevelled ends share the edge between them.
                const bool shared =
                    std::any_of(vertices.begin(), vertices.end(), [&](Vec3 v) { return same_point(v, p); });
                too_wide(length(p - at) / (shared ? 2 : 1), "an edge at the vertex");
                p = at + normalized(p - at) * width;
            }
            // Facets of the hull of the edge points that face the vertex: 1 when they are coplanar.
            const std::size_t first = cuts.size();
            for (std::size_t i = 0; i < ends.size(); ++i)
                for (std::size_t j = i + 1; j < ends.size(); ++j)
                    for (std::size_t k = j + 1; k < ends.size(); ++k)
                    {
                        const Vec3 c = cross(ends[j] - ends[i], ends[k] - ends[i]);
                        if (length(c) <= tolerance * width)
                            continue;
                        auto space = through(normalized(c), ends[i]);
                        if (space.side(at) < 0)
                            space = space.flipped();
                        if (space.side(at) <= tolerance ||
                            std::any_of(ends.begin(), ends.end(),
                                        [&](Vec3 p) { return space.side(p) > tolerance; }) ||
                            std::any_of(cuts.begin() + std::ptrdiff_t(first), cuts.end(), [&](const Cut &x) {
                                return std::all_of(ends.begin(), ends.end(), [&](Vec3 p) {
                                    return (std::abs(space.side(p)) <= tolerance) ==
                                           (std::abs(x.space.side(p)) <= tolerance);
                                });
                            }))
                            continue;
                        const auto *parent = *std::max_element(
                            fan.begin(), fan.end(), [&](const FacePolygon *l, const FacePolygon *r) {
                                return dot(outward(source.faces[l->face_index]), space.normal) + 1e-9 <
                                       dot(outward(source.faces[r->face_index]), space.normal);
                            });
                        cuts.push_back({space, source.faces[parent->face_index]});
                    }
            need(cuts.size() > first, "The bevel is too small for this vertex.");
        }
        Brush next = source;
        for (const auto &cut : cuts)
            need(keep(next, cut.space, cut.record), "The bevel removes the whole brush. Use a smaller width.");
        if (next == source)
            return false;
        result.brushes.push_back(std::move(next));
        return true;
    });
}
void test_map_brush_shape_edit()
{
    const auto volume = [](const std::vector<Brush> &brushes) {
        double sum = 0;
        for (const auto &b : brushes)
            for (const auto &f : faces_of(b))
                for (std::size_t i = 1; i + 1 < f.vertices.size(); ++i)
                    sum += dot(f.vertices[0], cross(f.vertices[i], f.vertices[i + 1])) / 6;
        return sum;
    };
    const auto near_to = [](double a, double b) { return std::abs(a - b) <= 1e-3 * std::max(1., std::abs(b)); };
    const auto facing = [](const Brush &b, Vec3 n) {
        for (std::size_t i = 0; i < b.faces.size(); ++i)
            if (dot(outward(b.faces[i]), n) > 1 - 1e-9)
                return i;
        throw std::runtime_error("Shape edit test: no face with that direction");
    };
    std::string error;
    Editor editor;
    const auto id = editor.add_box({0, 0, 0}, {64, 64, 64}, "world/test");
    Brush box;
    for (const auto &e : editor.document().entities)
        for (const auto &b : e.brushes)
            if (b.id == id)
                box = b;
    const std::size_t top = facing(box, {0, 0, 1}), side = facing(box, {1, 0, 0});
    box.faces[top].material = "world/top";
    box.faces[top].uv.shift_u = 13;
    box.faces[side].material = "world/side";
    const double solid = 64. * 64 * 64;
    BrushShapeResult out, inner;
    const auto pick_face = [](const BrushShapeResult &r) { return std::array{r.picks.at(0).polygon.face_index}; };
    // Extrude outward: walls continue the neighbours, the picked face is the moved one.
    need(extrude_brush_faces(box, std::array{top}, 32, out, error), "Extrude: " + error);
    need(out.brushes.size() == 2 && out.brushes[0] == box && out.brushes[1].id == id &&
             near_to(volume(out.brushes), solid * 1.5) && out.picks.size() == 1 && out.picks[0].brush == 1,
         "Extrude outward built the wrong solid");
    need(out.brushes[1].faces[facing(out.brushes[1], {0, 0, 1})].uv == box.faces[top].uv &&
             out.brushes[1].faces[facing(out.brushes[1], {1, 0, 0})].material == "world/side",
         "Extrude lost the texture alignment");
    // Inward over the whole face lowers it; through the brush it is refused.
    need(extrude_brush_faces(box, std::array{top}, -16, out, error) && out.brushes.size() == 1 &&
             near_to(volume(out.brushes), solid * .75),
         "Extrude inward did not lower the face: " + error);
    need(!extrude_brush_faces(box, std::array{top}, -64, out, error) && !error.empty() && out.brushes.empty(),
         "Extrude erased a brush");
    need(!extrude_brush_faces(box, std::array{top}, 0, out, error) && error.empty(), "Extrude by 0 was not a no-op");
    // Inset, then a pocket and a hole through the inner brush.
    need(inset_brush_faces(box, std::array{top}, 16, out, error), "Inset: " + error);
    need(out.brushes.size() == 5 && near_to(volume(out.brushes), solid) && out.picks.size() == 1 &&
             near_to(volume({out.brushes[out.picks[0].brush]}), 32. * 32 * 64),
         "Inset built the wrong pieces");
    for (const auto &b : out.brushes)
        need(b.faces[facing(b, {0, 0, 1})].uv == box.faces[top].uv &&
                 b.faces[facing(b, {0, 0, 1})].material == "world/top",
             "Inset lost the texture alignment");
    need(extrude_brush_faces(out.brushes[out.picks[0].brush], pick_face(out), -8, inner, error) &&
             near_to(volume(inner.brushes), 32. * 32 * 56),
         "Pocket after an inset failed: " + error);
    need(!inset_brush_faces(box, std::array{top}, 32, out, error) && !error.empty(),
         "An inset wider than the face was accepted");
    need(inset_brush_faces(box, std::array{top, side}, 8, out, error) && near_to(volume(out.brushes), solid) &&
             out.picks.size() >= 2,
         "Inset of 2 faces changed the solid: " + error);
    // Bevels: 1 flat face, a rounded edge, corners, and a width no face can hold.
    const std::array<std::array<Vec3, 2>, 1> edge{{{Vec3{64, 0, 64}, Vec3{64, 64, 64}}}};
    need(bevel_brush(box, edge, {}, 16, 1, out, error) && out.brushes[0].faces.size() == 7 &&
             near_to(volume(out.brushes), solid - 16. * 16 / 2 * 64),
         "Edge bevel is wrong: " + error);
    need(bevel_brush(box, edge, {}, 16, 4, out, error) && out.brushes[0].faces.size() == 10,
         "Rounded edge bevel is wrong: " + error);
    need(!bevel_brush(box, edge, {}, 65, 1, out, error) && !error.empty(), "An impossible bevel was accepted");
    need(bevel_brush(box, {}, std::array{Vec3{64, 64, 64}}, 16, 1, out, error) && out.brushes[0].faces.size() == 7 &&
             near_to(volume(out.brushes), solid - 16. * 16 * 16 / 6),
         "Vertex bevel is wrong: " + error);
    need(!bevel_brush(box, {}, std::array{Vec3{64, 64, 64}, Vec3{64, 64, 0}}, 33, 1, out, error) && !error.empty(),
         "Overlapping vertex bevels were accepted");
    // A slanted face with an uneven outline: every operation keeps valid solids.
    need(bevel_brush(box, edge, std::array{Vec3{0, 0, 64}}, 24, 1, out, error), "Slanted source: " + error);
    const Brush slanted = out.brushes[0];
    const double slanted_solid = volume({slanted});
    for (std::size_t i = 0; i < slanted.faces.size(); ++i)
    {
        need(inset_brush_faces(slanted, std::array{i}, 4, out, error) && near_to(volume(out.brushes), slanted_solid),
             "Inset of a slanted brush: " + error);
        need(extrude_brush_faces(slanted, std::array{i}, 12, out, error) && volume(out.brushes) > slanted_solid,
             "Extrude of a slanted brush: " + error);
        const auto &face = slanted.faces[i];
        const Vec3 n = outward(face);
        const auto was = brush_texel_uv(face.points[0], n, face.uv);
        const auto &front = out.brushes.at(out.picks.at(0).brush).faces[out.picks[0].polygon.face_index];
        const auto now = brush_texel_uv(face.points[0] + n * 12, n, front.uv);
        need(near_to(was[0], now[0]) && near_to(was[1], now[1]), "Extrude slid the texture of a slanted face");
        need(extrude_brush_faces(slanted, std::array{i}, -12, out, error) && volume(out.brushes) < slanted_solid,
             "Carve of a slanted brush: " + error);
    }
    // Published as 1 undo step.
    const auto before = editor.document();
    need(inset_brush_faces(box, std::array{top}, 16, out, error), error);
    std::vector<ObjectId> added;
    need(editor.replace_brushes({out.brushes[0]}, error, {out.brushes.begin() + 1, out.brushes.end()}, &added) &&
             added.size() == 4 && editor.undo() && editor.document().entities == before.entities,
         "Shape edit is not 1 undo step: " + error);
}
}
