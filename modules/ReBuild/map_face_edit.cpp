// Original bounded convex-face offset and projection editing.
#include "modules/ReBuild/map_face_edit.hpp"
#include "foundation/map_parallel.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <stdexcept>
#include <unordered_map>
namespace rsr::map
{
namespace
{
// Staging is admitted against the RAM available when the edit runs.
std::size_t memory_limit()
{
    return map_memory_budget(0);
}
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
Vec3 native(Vec3 p)
{
    return {double(float(p.x)), double(float(p.y)), double(float(p.z))};
}
const Brush *find(const Document &d, FaceRef ref, std::string &error)
{
    const Brush *found = nullptr;
    for (const auto &e : d.entities)
        for (const auto &b : e.brushes)
            if (b.id == ref.brush_id)
            {
                if (found)
                {
                    error = "Ambiguous brush identity.";
                    return nullptr;
                }
                found = &b;
            }
    if (!found || ref.face_index >= found->faces.size())
    {
        error = "The selected face no longer exists.";
        return nullptr;
    }
    return found;
}
void admit(const Document &d)
{
    for (const auto &e : d.entities)
        for (const auto &b : e.brushes)
        {
            need(b.faces.size() >= brush_min_planes,
                 "Face edit found an invalid brush plane count.");
        }
    std::size_t bytes = 1024u * 1024u;
    auto charge = [&](std::size_t count, std::size_t stride = 1) {
        need(count <= (memory_limit() - bytes) / stride, "Face edit exceeds the available memory.");
        bytes += count * stride;
    };
    charge(d.entities.capacity(), sizeof(Entity));
    charge(d.terrains.capacity(), sizeof(TerrainMesh));
    for (const auto &e : d.entities)
    {
        charge(e.properties.capacity(), sizeof(std::pair<std::string, std::string>));
        for (const auto &p : e.properties)
        {
            charge(p.first.capacity());
            charge(p.second.capacity() + 64);
        }
        charge(e.brushes.capacity(), sizeof(Brush));
        for (const auto &b : e.brushes)
        {
            charge(b.faces.capacity(), sizeof(Face));
            for (const auto &f : b.faces)
                charge(f.material.capacity() + 64);
        }
    }
    for (const auto &t : d.terrains)
    {
        charge(t.vertices.capacity(), sizeof(TerrainVertex));
        charge(t.triangles.capacity(), sizeof(TerrainTriangle));
        charge(t.materials.capacity(), sizeof(std::string));
        for (const auto &m : t.materials)
            charge(m.capacity() + 64);
    }
}
bool publish(Editor &e, FaceRef ref, Brush next, std::string &error)
{
    admit(e.document());
    auto staged = e.document();
    for (auto &owner : staged.entities)
        for (auto &b : owner.brushes)
            if (b.id == ref.brush_id)
            {
                b = std::move(next);
                return e.apply_document(std::move(staged), error);
            }
    error = "The selected brush no longer exists.";
    return false;
}
}
bool offset_brush_face(Editor &e, FaceRef ref, std::uint64_t revision, double distance, std::string &error)
{
    error.clear();
    try
    {
        need(e.revision() == revision, "Face selection is stale. Pick the face again.");
        need(std::isfinite(distance) && std::abs(distance) <= 65536,
             "Face offset must be finite and within +/-65536 units.");
        auto *source = find(e.document(), ref, error);
        if (!source)
            return false;
        if (std::abs(distance) < 1e-10)
            return false;
        const auto count = source->faces.size();
        need(count >= brush_min_planes, "Face offset needs a brush with at least 4 planes.");
        std::vector<FacePolygon> original;
        need(polygons(*source, original, error), "Source brush is not a valid convex solid.");
        const auto &face = source->faces[ref.face_index];
        auto normal = normalized(cross(face.points[2] - face.points[0], face.points[1] - face.points[0]));
        need(finite(normal) && length(normal) > .99, "Selected face has no valid outward normal.");
        Brush next = *source;
        for (auto &p : next.faces[ref.face_index].points)
        {
            p = p + normal * distance;
            need(finite(p), "Face offset exceeds coordinate limits.");
        }
        std::vector<FacePolygon> result;
        need(polygons(next, result, error), "Face offset would erase or invalidate the brush.");
        need(result.size() == original.size(), "Face offset would erase an adjacent face; reduce the offset.");
        Brush packed = next;
        for (auto &f : packed.faces)
            for (auto &p : f.points)
                p = native(p);
        std::vector<FacePolygon> packed_faces;
        need(polygons(packed, packed_faces, error) && packed_faces.size() == result.size(),
             "Face offset collapses the native brush planes.");
        for (std::size_t i = 0; i < result.size(); ++i)
        {
            const auto &polygon = result[i];
            const auto &encoded = packed_faces[i];
            need(polygon.face_index == original[i].face_index && encoded.face_index == polygon.face_index &&
                     encoded.vertices.size() == polygon.vertices.size(),
                 "Face offset changed or collapsed the native face topology.");
            const auto &plane = next.faces[polygon.face_index];
            auto outward = cross(plane.points[2] - plane.points[0], plane.points[1] - plane.points[0]);
            for (const auto *contour : {&polygon, &encoded})
            {
                for (auto p : contour->vertices)
                    need(finite(p), "Face offset intersections exceed coordinate limits.");
                auto a = contour->vertices[0];
                for (std::size_t j = 1; j + 1 < contour->vertices.size(); ++j)
                {
                    auto b = contour->vertices[j], c = contour->vertices[j + 1];
                    auto area = cross(b - a, c - a), packed_area = cross(native(b) - native(a), native(c) - native(a));
                    need(length(area) > 1e-8 && dot(area, outward) > 0 && length(packed_area) > 1e-8 &&
                             dot(area, packed_area) > 0,
                         "Face offset collapses or inverts a native face triangle.");
                }
            }
        }
        return publish(e, ref, std::move(next), error);
    }
    catch (const std::exception &ex)
    {
        error = ex.what();
        return false;
    }
}
bool edit_brush_face_uv(Editor &e, FaceRef ref, std::uint64_t revision, const UVProjection &uv, std::string &error)
{
    error.clear();
    try
    {
        need(e.revision() == revision, "Face selection is stale. Pick the face again.");
        for (double value : {uv.shift_u, uv.shift_v, uv.rotation, uv.scale_u, uv.scale_v})
            need(std::isfinite(value) && std::abs(value) <= 1e7,
                 "UV values must be finite and within coordinate limits.");
        need(std::abs(uv.scale_u) >= 1e-6 && std::abs(uv.scale_v) >= 1e-6, "UV scale cannot be zero or nearly zero.");
        auto *source = find(e.document(), ref, error);
        if (!source)
            return false;
        const auto &old = source->faces[ref.face_index].uv;
        if (old.shift_u == uv.shift_u && old.shift_v == uv.shift_v && old.rotation == uv.rotation &&
            old.scale_u == uv.scale_u && old.scale_v == uv.scale_v)
            return false;
        Brush next = *source;
        next.faces[ref.face_index].uv = uv;
        return publish(e, ref, std::move(next), error);
    }
    catch (const std::exception &ex)
    {
        error = ex.what();
        return false;
    }
}
bool edit_faces_uv(Editor &e, const std::vector<FaceRef> &faces, std::uint64_t revision,
                   const std::function<void(UVProjection &)> &edit, std::string &error)
{
    error.clear();
    try
    {
        need(e.revision() == revision, "Face selection is stale. Pick the faces again.");
        if (faces.empty())
            return false;
        std::vector<Brush> staged;
        std::unordered_map<ObjectId, std::size_t> slot;
        for (const auto &ref : faces)
        {
            auto [it, fresh] = slot.emplace(ref.brush_id, staged.size());
            if (fresh)
            {
                const auto *source = find(e.document(), ref, error);
                if (!source)
                    return false;
                staged.push_back(*source);
            }
            auto &b = staged[it->second];
            need(ref.face_index < b.faces.size(), "Face index is out of range.");
            auto &uv = b.faces[ref.face_index].uv;
            edit(uv);
            for (double value : {uv.shift_u, uv.shift_v, uv.rotation, uv.scale_u, uv.scale_v})
                need(std::isfinite(value) && std::abs(value) <= 1e7,
                     "UV values must be finite and within coordinate limits.");
            need(std::abs(uv.scale_u) >= 1e-6 && std::abs(uv.scale_v) >= 1e-6,
                 "UV scale cannot be zero or nearly zero.");
        }
        return e.replace_brushes(std::move(staged), error);
    }
    catch (const std::exception &ex)
    {
        error = ex.what();
        return false;
    }
}
namespace
{
constexpr double vertex_tolerance = brush_vertex_tolerance;
bool same_point(Vec3 a, Vec3 b)
{
    return length(a - b) <= vertex_tolerance;
}
void add_unique(std::vector<Vec3> &points, Vec3 v)
{
    if (std::none_of(points.begin(), points.end(), [&](Vec3 p) { return same_point(p, v); }))
        points.push_back(v);
}
Vec3 face_normal(const Face &f)
{
    return normalized(cross(f.points[2] - f.points[0], f.points[1] - f.points[0]));
}
}
bool brush_vertices(const Brush &brush, std::vector<Vec3> &vertices, std::string &error)
{
    vertices.clear();
    std::vector<FacePolygon> faces;
    if (!polygons(brush, faces, error))
        return false;
    for (const auto &f : faces)
        for (auto v : f.vertices)
            add_unique(vertices, v);
    return true;
}
bool move_brush_vertices(const Brush &source, const std::vector<Vec3> &selected,
                         const std::function<Vec3(Vec3)> &transform, Brush &result, std::string &error)
{
    error.clear();
    try
    {
        std::vector<FacePolygon> old;
        if (!polygons(source, old, error))
            return false;
        std::vector<Vec3> before;
        for (const auto &f : old)
            for (auto v : f.vertices)
                add_unique(before, v);
        std::vector<Vec3> after = before;
        bool moved = false;
        for (std::size_t i = 0; i < before.size(); ++i)
            if (std::any_of(selected.begin(), selected.end(), [&](Vec3 p) { return same_point(p, before[i]); }))
            {
                after[i] = transform(before[i]);
                need(finite(after[i]), "Vertex edit leaves the supported coordinate range.");
                moved |= length(after[i] - before[i]) > 1e-10;
            }
        if (!moved)
            return false;
        std::vector<Vec3> points;
        for (auto p : after)
            add_unique(points, p);
        need(points.size() >= 4, "Vertex edit collapses the brush.");
        Vec3 lo = points[0], hi = points[0];
        for (auto p : points)
        {
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
        }
        const double extent = length(hi - lo);
        need(extent > vertex_tolerance, "Vertex edit collapses the brush.");
        // Convex hull: every point triple whose plane leaves all points on one side. A hull face is identified
        // by its on-plane point set, so nearly coplanar triples never produce redundant planes.
        struct HullFace
        {
            Vec3 normal;
            std::vector<std::size_t> on;
        };
        std::vector<HullFace> hull;
        const std::size_t n = points.size();
        for (std::size_t i = 0; i < n; ++i)
            for (std::size_t j = i + 1; j < n; ++j)
                for (std::size_t k = j + 1; k < n; ++k)
                {
                    Vec3 c = cross(points[j] - points[i], points[k] - points[i]);
                    const double area = length(c);
                    if (area <= vertex_tolerance * extent)
                        continue;
                    c = c * (1 / area);
                    const double d = dot(c, points[i]);
                    bool above = false, below = false;
                    for (std::size_t m = 0; m < n && !(above && below); ++m)
                    {
                        const double s = dot(c, points[m]) - d;
                        above |= s > vertex_tolerance;
                        below |= s < -vertex_tolerance;
                    }
                    if (above && below)
                        continue;
                    if (above)
                        c = c * -1.;
                    std::vector<std::size_t> on;
                    const double plane = dot(c, points[i]);
                    for (std::size_t m = 0; m < n; ++m)
                        if (std::abs(dot(c, points[m]) - plane) <= vertex_tolerance)
                            on.push_back(m);
                    if (std::none_of(hull.begin(), hull.end(), [&](const HullFace &h) { return h.on == on; }))
                        hull.push_back({c, std::move(on)});
                }
        need(hull.size() >= 4, "Vertex edit flattens the brush.");
        auto edited = [&](Vec3 v) {
            for (std::size_t i = 0; i < before.size(); ++i)
                if (same_point(before[i], v))
                    return after[i];
            return v;
        };
        Brush next;
        next.id = source.id;
        next.faces.reserve(hull.size());
        for (const auto &h : hull)
        {
            // Well-spread defining points: the first, the farthest from it, the farthest from that line.
            const Vec3 a = points[h.on[0]];
            Vec3 b = a, c = a;
            double far_d = -1, wide = -1;
            for (auto m : h.on)
                if (const double l = length(points[m] - a); l > far_d)
                {
                    far_d = l;
                    b = points[m];
                }
            for (auto m : h.on)
                if (const double w = length(cross(b - a, points[m] - a)); w > wide)
                {
                    wide = w;
                    c = points[m];
                }
            std::size_t parent = old.front().face_index;
            double score = -1e300;
            for (const auto &f : old)
            {
                int shared = 0;
                for (auto v : f.vertices)
                {
                    const auto t = edited(v);
                    if (std::any_of(h.on.begin(), h.on.end(), [&](std::size_t m) { return same_point(points[m], t); }))
                        ++shared;
                }
                const double s = shared * 4. + dot(face_normal(source.faces[f.face_index]), h.normal);
                if (s > score)
                {
                    score = s;
                    parent = f.face_index;
                }
            }
            Face face = source.faces[parent];
            // Quake winding: cross(p2-p0,p1-p0) points outward.
            face.points =
                dot(cross(b - a, c - a), h.normal) > 0 ? std::array<Vec3, 3>{a, c, b} : std::array<Vec3, 3>{a, b, c};
            next.faces.push_back(std::move(face));
        }
        std::vector<FacePolygon> check;
        if (!polygons(next, check, error))
        {
            error = "Vertex edit makes an invalid brush: " + error;
            return false;
        }
        Brush packed = next;
        for (auto &f : packed.faces)
            for (auto &p : f.points)
                p = native(p);
        if (!polygons(packed, check, error) || check.size() != next.faces.size())
        {
            error = "Vertex edit collapses at engine float precision." + (error.empty() ? std::string{} : " " + error);
            return false;
        }
        if (next == source)
            return false;
        result = std::move(next);
        return true;
    }
    catch (const std::exception &x)
    {
        error = x.what();
        return false;
    }
}
}
