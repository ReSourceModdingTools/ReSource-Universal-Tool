// Original editable quad-face surface authoring. No classic displacement lumps.
#include "modules/ReBuild/map_face_surface.hpp"
#include <algorithm>
#include <cmath>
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
}
bool make_face_surface(const Document &doc, FaceRef ref, const FaceSurfaceOptions &o, FaceSurfaceGeometry &output,
                       std::string &error)
{
    error.clear();
    // Vertex indices are 32-bit; validate_terrain bounds the mesh itself.
    if (!o.columns || !o.rows || !o.material_width || !o.material_height ||
        (std::uint64_t(o.columns) + 1) * (std::uint64_t(o.rows) + 1) > 0xffffffffull ||
        !std::isfinite(o.normal_offset) || !std::isfinite(o.noise_amplitude) || !std::isfinite(o.noise_scale) ||
        o.noise_scale <= 0)
    {
        error = "Use at least 1 cell per axis, finite displacement and positive noise scale / texture dimensions";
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
    if (found == polygonsOut.end() || found->vertices.size() != 4)
    {
        error = "Surface creation currently requires a four-corner brush face";
        return false;
    }
    FaceSurfaceGeometry result;
    result.source = ref;
    result.source_uv = face.uv;
    std::copy(found->vertices.begin(), found->vertices.end(), result.corners.begin());
    result.normal = normalized(cross(face.points[2] - face.points[0], face.points[1] - face.points[0]));
    auto &mesh = result.mesh;
    mesh.materials.push_back(face.material);
    mesh.uv_projection = face.uv;
    auto &corners = result.corners;
    Vec3 tangent = normalized(corners[1] - corners[0]), bitangent = normalized(cross(result.normal, tangent));
    mesh.vertices.reserve(std::size_t(o.columns + 1) * (o.rows + 1));
    mesh.triangles.reserve(std::size_t(o.columns) * o.rows * 2);
    for (unsigned y = 0; y <= o.rows; ++y)
        for (unsigned x = 0; x <= o.columns; ++x)
        {
            double u = double(x) / o.columns, v = double(y) / o.rows;
            Vec3 base = corners[0] * ((1 - u) * (1 - v)) + corners[1] * (u * (1 - v)) + corners[2] * (u * v) +
                        corners[3] * ((1 - u) * v);
            auto texture = uv(base, result.normal, face.uv, o.material_width, o.material_height);
            double displacement =
                o.normal_offset + o.noise_amplitude * noise(dot(base, tangent) / o.noise_scale,
                                                            dot(base, bitangent) / o.noise_scale, o.noise_seed);
            if (o.preserve_boundary)
            {
                if (x == 0 || y == 0 || x == o.columns || y == o.rows)
                    displacement = 0;
                else
                    displacement *= std::sin(std::numbers::pi * u) * std::sin(std::numbers::pi * v);
            }
            auto position = base + result.normal * displacement;
            mesh.vertices.push_back({point(position), texture, point(result.normal)});
        }
    for (unsigned y = 0; y < o.rows; ++y)
        for (unsigned x = 0; x < o.columns; ++x)
        {
            std::uint32_t a = y * (o.columns + 1) + x, b = a + 1, c = a + o.columns + 1, d = c + 1;
            mesh.triangles.push_back({{a, b, d}, 0, face.gameplay_contents});
            mesh.triangles.push_back({{a, d, c}, 0, face.gameplay_contents});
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
