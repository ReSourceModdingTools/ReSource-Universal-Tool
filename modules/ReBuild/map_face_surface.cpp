// Original editable quad-face surface authoring. No classic displacement lumps.
#include "modules/ReBuild/map_face_surface.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numbers>
namespace rsr::map
{
namespace
{
Vec3 vector(TerrainPoint p)
{
    return {p.x, p.y, p.z};
}
TerrainPoint point(Vec3 p)
{
    return {p.x, p.y, p.z};
}
std::uint64_t hash(std::uint64_t x)
{
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}
double value(std::int64_t x, std::int64_t y, std::uint64_t seed)
{
    return double(hash(static_cast<std::uint64_t>(x) ^ hash(static_cast<std::uint64_t>(y) + seed)) >> 11) *
               (2. / 9007199254740991.) -
           1;
}
double noise(double x, double y, std::uint64_t seed)
{
    auto ix = static_cast<std::int64_t>(std::floor(x)), iy = static_cast<std::int64_t>(std::floor(y));
    x -= ix;
    y -= iy;
    x = x * x * (3 - 2 * x);
    y = y * y * (3 - 2 * y);
    double a = value(ix, iy, seed), b = value(ix + 1, iy, seed), c = value(ix, iy + 1, seed),
           d = value(ix + 1, iy + 1, seed);
    return (a + (b - a) * x) * (1 - y) + (c + (d - c) * x) * y;
}
std::array<double, 2> uv(Vec3 p, Vec3 normal, const UVProjection &q, unsigned width, unsigned height)
{
    Vec3 u, v;
    double x = std::abs(normal.x), y = std::abs(normal.y), z = std::abs(normal.z);
    if (z >= x && z >= y)
    {
        u = {1, 0, 0};
        v = {0, -1, 0};
    }
    else if (x >= y)
    {
        u = {0, 1, 0};
        v = {0, 0, -1};
    }
    else
    {
        u = {1, 0, 0};
        v = {0, 0, -1};
    }
    double angle = q.rotation * std::numbers::pi / 180., c = std::cos(angle), s = std::sin(angle);
    return {(dot(p, u * c - v * s) / q.scale_u + q.shift_u) / width,
            (dot(p, u * s + v * c) / q.scale_v + q.shift_v) / height};
}
using Flat = std::array<double, 2>; // a point in the plane of the face
// The part of a convex polygon below (or above) a line across an axis. Both sides get the very same crossing points,
// so neighbouring cells share their corners.
std::vector<Flat> cut(const std::vector<Flat> &polygon, std::size_t axis, double at, bool below)
{
    std::vector<Flat> out;
    for (std::size_t i = 0; i < polygon.size(); ++i)
    {
        const auto &p = polygon[i], &q = polygon[(i + 1) % polygon.size()];
        if (below ? p[axis] <= at : p[axis] >= at)
            out.push_back(p);
        if ((p[axis] < at && q[axis] > at) || (p[axis] > at && q[axis] < at))
        {
            const auto &a = std::min(p, q), &b = std::max(p, q);
            Flat crossing;
            crossing[axis] = at;
            crossing[1 - axis] = a[1 - axis] + (b[1 - axis] - a[1 - axis]) * ((at - a[axis]) / (b[axis] - a[axis]));
            out.push_back(crossing);
        }
    }
    return out;
}
double edge_distance(const std::vector<Flat> &polygon, Flat p)
{
    double nearest = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < polygon.size(); ++i)
    {
        const auto &a = polygon[i], &b = polygon[(i + 1) % polygon.size()];
        const double x = b[0] - a[0], y = b[1] - a[1], size = std::hypot(x, y);
        if (size > 0)
            nearest = std::min(nearest, std::abs(x * (p[1] - a[1]) - y * (p[0] - a[0])) / size);
    }
    return nearest;
}
}
bool make_face_surface(const Document &doc, FaceRef ref, const FaceSurfaceOptions &requested,
                       FaceSurfaceGeometry &output, std::string &error)
{
    error.clear();
    auto o = requested;
    if (!o.material_width || !o.material_height || !std::isfinite(o.normal_offset) ||
        !std::isfinite(o.noise_amplitude) || !std::isfinite(o.noise_scale) || o.noise_scale <= 0 ||
        !std::isfinite(o.cell_size) || o.cell_size < 0)
    {
        error = "Use finite heights, a bump size above 0 and a known texture size";
        return false;
    }
    const Brush *source = nullptr;
    for (const auto &entity : doc.entities)
        for (const auto &brush : entity.brushes)
            if (brush.id == ref.brush_id)
                source = &brush;
    if (!source || ref.face_index >= source->faces.size())
    {
        error = "Select an existing brush face first";
        return false;
    }
    const auto &face = source->faces[ref.face_index];
    if (face.has_flags && face.flags != std::array<int, 3>{})
    {
        error = "This face has legacy surface flags that an editable terrain surface cannot retain";
        return false;
    }
    if (!std::isfinite(face.uv.scale_u) || !std::isfinite(face.uv.scale_v) || face.uv.scale_u == 0 ||
        face.uv.scale_v == 0)
    {
        error = "Source face has invalid UV scale";
        return false;
    }
    std::vector<FacePolygon> polygonsOut;
    if (!polygons(*source, polygonsOut, error))
        return false;
    auto found = std::find_if(polygonsOut.begin(), polygonsOut.end(),
                              [&](const auto &p) { return p.face_index == ref.face_index; });
    if (found == polygonsOut.end() || found->vertices.size() < 3)
    {
        error = "This face has no area";
        return false;
    }
    FaceSurfaceGeometry result;
    result.source = ref;
    result.source_uv = face.uv;
    result.normal = normalized(cross(face.points[2] - face.points[0], face.points[1] - face.points[0]));
    auto &mesh = result.mesh;
    mesh.materials.push_back(face.material);
    mesh.uv_projection = face.uv;
    auto &corners = result.corners;
    const auto &outline = found->vertices;
    const bool quad = outline.size() == 4;
    const Vec3 tangent = normalized(outline[1] - outline[0]), bitangent = normalized(cross(result.normal, tangent));
    std::vector<Flat> polygon;
    Flat low{0, 0}, high{0, 0};
    for (const auto &p : outline)
    {
        polygon.push_back({dot(p - outline[0], tangent), dot(p - outline[0], bitangent)});
        for (std::size_t i = 0; i < 2; ++i)
        {
            low[i] = std::min(low[i], polygon.back()[i]);
            high[i] = std::max(high[i], polygon.back()[i]);
        }
    }
    const auto in_plane = [&](Flat p) { return outline[0] + tangent * p[0] + bitangent * p[1]; };
    if (quad)
        std::copy(outline.begin(), outline.end(), corners.begin());
    else
        corners = {in_plane(low), in_plane({high[0], low[1]}), in_plane(high), in_plane({low[0], high[1]})};
    if (o.cell_size > 0)
    {
        const auto cells = [&](double size) {
            return unsigned(std::clamp(std::ceil(size / o.cell_size), 1., double(std::numeric_limits<unsigned>::max())));
        };
        o.columns = cells(quad ? std::max(length(corners[1] - corners[0]), length(corners[2] - corners[3]))
                               : high[0] - low[0]);
        o.rows = cells(quad ? std::max(length(corners[2] - corners[1]), length(corners[3] - corners[0]))
                            : high[1] - low[1]);
    }
    // Vertex indices are 32-bit; validate_terrain bounds the mesh itself.
    if (!o.columns || !o.rows ||
        (std::uint64_t(o.columns) + 1) * (std::uint64_t(o.rows) + 1) > std::numeric_limits<std::uint32_t>::max())
    {
        error = "Use at least 1 square each way, and squares large enough for the size of this face";
        return false;
    }
    // edge: 0 on the rim of the face, 1 in its middle.
    const auto add = [&](Vec3 base, double edge) {
        double displacement = o.normal_offset + o.noise_amplitude * noise(dot(base, tangent) / o.noise_scale,
                                                                          dot(base, bitangent) / o.noise_scale,
                                                                          o.noise_seed);
        if (o.preserve_boundary)
            displacement *= edge;
        mesh.vertices.push_back({point(base + result.normal * displacement),
                                 uv(base, result.normal, face.uv, o.material_width, o.material_height),
                                 point(result.normal)});
    };
    if (quad)
    {
        mesh.vertices.reserve((std::size_t(o.columns) + 1) * (std::size_t(o.rows) + 1));
        mesh.triangles.reserve(std::size_t(o.columns) * o.rows * 2);
        for (unsigned y = 0; y <= o.rows; ++y)
            for (unsigned x = 0; x <= o.columns; ++x)
            {
                const double u = double(x) / o.columns, v = double(y) / o.rows;
                const bool rim = x == 0 || y == 0 || x == o.columns || y == o.rows;
                add(corners[0] * ((1 - u) * (1 - v)) + corners[1] * (u * (1 - v)) + corners[2] * (u * v) +
                        corners[3] * ((1 - u) * v),
                    rim ? 0 : std::sin(std::numbers::pi * u) * std::sin(std::numbers::pi * v));
            }
        for (unsigned y = 0; y < o.rows; ++y)
            for (unsigned x = 0; x < o.columns; ++x)
            {
                std::uint32_t a = y * (o.columns + 1) + x, b = a + 1, c = a + o.columns + 1, d = c + 1;
                mesh.triangles.push_back({{a, b, d}, 0, face.gameplay_contents});
                mesh.triangles.push_back({{a, d, c}, 0, face.gameplay_contents});
            }
    }
    else
    {
        // Any other shape: a grid over the rectangle around the face, cut to its outline.
        std::map<Flat, std::uint32_t> known;
        std::vector<Flat> points;
        const auto corner = [&](Flat p) {
            const auto [it, fresh] = known.try_emplace(p, std::uint32_t(points.size()));
            if (fresh)
                points.push_back(p);
            return it->second;
        };
        const Flat cell{(high[0] - low[0]) / o.columns, (high[1] - low[1]) / o.rows};
        const double least = cell[0] * cell[1] * 1e-9; // a sliver of rounding, not a triangle
        auto rest = polygon;
        for (unsigned x = 0; x < o.columns && rest.size() >= 3; ++x)
        {
            const bool last_column = x + 1 == o.columns;
            const double right = low[0] + cell[0] * (x + 1);
            auto strip = last_column ? rest : cut(rest, 0, right, true);
            rest = last_column ? std::vector<Flat>{} : cut(rest, 0, right, false);
            for (unsigned y = 0; y < o.rows && strip.size() >= 3; ++y)
            {
                const bool last_row = y + 1 == o.rows;
                const double top = low[1] + cell[1] * (y + 1);
                const auto piece = last_row ? strip : cut(strip, 1, top, true);
                strip = last_row ? std::vector<Flat>{} : cut(strip, 1, top, false);
                for (std::size_t i = 1; i + 1 < piece.size(); ++i)
                {
                    const auto &a = piece[0], &b = piece[i], &c = piece[i + 1];
                    if (std::abs((b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1])) <= least)
                        continue;
                    const std::uint32_t ia = corner(a), ib = corner(b), ic = corner(c);
                    mesh.triangles.push_back({{ia, ib, ic}, 0, face.gameplay_contents});
                }
            }
        }
        double deepest = 0;
        std::vector<double> depth;
        for (const auto &p : points)
            deepest = std::max(deepest, depth.emplace_back(edge_distance(polygon, p)));
        for (std::size_t i = 0; i < points.size(); ++i)
            add(in_plane(points[i]), deepest > 0 ? std::sin(std::numbers::pi / 2 * (depth[i] / deepest)) : 0);
    }
    std::vector<Vec3> normals(mesh.vertices.size());
    for (const auto &triangle : mesh.triangles)
    {
        auto a = vector(mesh.vertices[triangle.indices[0]].position),
             b = vector(mesh.vertices[triangle.indices[1]].position),
             c = vector(mesh.vertices[triangle.indices[2]].position);
        auto n = cross(b - a, c - a);
        for (auto id : triangle.indices)
            normals[id] = normals[id] + n;
    }
    for (std::size_t i = 0; i < normals.size(); ++i)
        mesh.vertices[i].normal = point(length(normals[i]) > 1e-12 ? normalized(normals[i]) : result.normal);
    if (!validate_terrain(mesh, error))
        return false;
    output = std::move(result);
    return true;
}
bool apply_face_surface(Editor &editor, FaceRef ref, const FaceSurfaceOptions &options, ObjectId &created,
                        std::string &error)
{
    FaceSurfaceGeometry geometry;
    if (!make_face_surface(editor.document(), ref, options, geometry, error))
        return false;
    Document next = editor.document();
    if (!next.next_id || next.next_id > max_object_id)
    {
        error = "Object ID range exhausted";
        return false;
    }
    if (!options.keep_original_brush)
    {
        for (auto &entity : next.entities)
        {
            auto it = std::find_if(entity.brushes.begin(), entity.brushes.end(),
                                   [&](const auto &b) { return b.id == ref.brush_id; });
            if (it == entity.brushes.end())
                continue;
            auto type = entity.property("classname");
            if (type != "worldspawn" && type != "func_group")
            {
                error =
                    "Keep the source brush for gameplay brush entities; replacing their volume would remove behavior";
                return false;
            }
            entity.brushes.erase(it);
            break;
        }
    }
    geometry.mesh.id = next.next_id++;
    auto id = geometry.mesh.id;
    next.terrains.push_back(std::move(geometry.mesh));
    if (!editor.apply_document(std::move(next), error))
        return false;
    editor.select(id);
    created = id;
    return true;
}
}
