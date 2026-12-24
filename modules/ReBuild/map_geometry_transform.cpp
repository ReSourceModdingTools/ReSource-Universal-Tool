// Original bounded numerical transforms; no external geometry code used.
#include "modules/ReBuild/map_geometry_transform.hpp"
#include "foundation/core.hpp"
#include "formats/map_decal_tool.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include <charconv>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <new>
#include <numbers>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>

namespace rsr::map
{
namespace
{
bool finite(Vec3 p, double limit = 1e7)
{
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) &&
           (std::max)({std::abs(p.x), std::abs(p.y), std::abs(p.z)}) <= limit;
}
bool equal(Vec3 a, Vec3 b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}
Vec3 point(TerrainPoint p)
{
    return {p.x, p.y, p.z};
}
TerrainPoint terrain(Vec3 p)
{
    return {p.x, p.y, p.z};
}
Vec3 packed(Vec3 p)
{
    return {double(float(p.x)), double(float(p.y)), double(float(p.z))};
}
Vec3 unit(Vec3 p)
{
    const auto largest = (std::max)({std::abs(p.x), std::abs(p.y), std::abs(p.z)});
    if (!std::isfinite(largest) || largest == 0)
        throw std::runtime_error("Transform produced an invalid normal");
    p = {p.x / largest, p.y / largest, p.z / largest};
    const auto n = length(p);
    if (!std::isfinite(n) || n == 0)
        throw std::runtime_error("Transform produced a zero normal");
    return p * (1 / n);
}
struct Budget
{
    // Zero options resolve from the machine (available RAM) and the input (no work cap; cancel governs).
    explicit Budget(const GeometryTransformOptions &o)
        : options(o),
          memory_limit(o.memory_budget
                           ? o.memory_budget
                           : std::size_t((std::min<std::uint64_t>)(rsr::available_physical_memory(),
                                                                   (std::numeric_limits<std::size_t>::max)()))),
          work_limit(o.work_budget ? o.work_budget : (std::numeric_limits<std::size_t>::max)())
    {
    }
    const GeometryTransformOptions &options;
    std::size_t memory_limit, work_limit, bytes{}, work{};
    void memory(std::size_t count, std::size_t width = 1)
    {
        if (count > (memory_limit - bytes) / width)
            throw std::runtime_error(
                "Transform exceeds its document staging and scratch memory budget; select smaller geometry or reduce "
                "the document");
        bytes += count * width;
    }
    void step(std::size_t count = 1)
    {
        if (count > work_limit - work)
            throw std::runtime_error("Transform exceeds its bounded geometry validation work budget");
        work += count;
        if (options.cancel && options.cancel->load(std::memory_order_relaxed))
            throw std::runtime_error("Geometry transform cancelled");
    }
    void cancelled() const
    {
        if (options.cancel && options.cancel->load(std::memory_order_relaxed))
            throw std::runtime_error("Geometry transform cancelled");
    }
};
// Admission estimate includes repeated plane intersections and closure checks;
// like the existing clip tool, it is deliberately not a wall-clock guarantee.
std::size_t plane_work(std::size_t faces)
{
    if (faces < 4 || faces > 128)
        throw std::runtime_error("Transformed brushes require4..128 planes");
    const auto n = faces + 1;
    return 3 * n * n * n * n / 6;
}
void entity_memory(const Entity &e, Budget &budget)
{
    budget.memory(1, sizeof(Entity));
    budget.memory(e.properties.capacity(), sizeof(std::pair<std::string, std::string>));
    budget.memory(e.brushes.capacity(), sizeof(Brush));
    for (const auto &p : e.properties)
    {
        budget.memory(p.first.capacity() + 1);
        budget.memory(p.second.capacity() + 1);
        budget.memory(128);
    }
    for (const auto &b : e.brushes)
    {
        budget.memory(b.faces.capacity(), sizeof(Face));
        for (const auto &f : b.faces)
            budget.memory(f.material.capacity() + 64);
    }
}
void terrain_memory(const TerrainMesh &t, Budget &budget)
{
    budget.memory(1, sizeof(TerrainMesh));
    budget.memory(t.vertices.capacity(), sizeof(TerrainVertex));
    budget.memory(t.triangles.capacity(), sizeof(TerrainTriangle));
    budget.memory(t.materials.capacity(), sizeof(std::string));
    for (const auto &m : t.materials)
        budget.memory(m.capacity() + 64);
}
struct Transform
{
    Vec3 pivot, scale, angles;
    std::array<double, 3> sine{}, cosine{};
    explicit Transform(const GeometryTransformOptions &o) : pivot(o.pivot), scale(o.scale)
    {
        angles = {std::remainder(o.rotation_degrees.x, 360.), std::remainder(o.rotation_degrees.y, 360.),
                  std::remainder(o.rotation_degrees.z, 360.)};
        const std::array<double, 3> a{angles.x, angles.y, angles.z};
        auto exact = [](double x) {
            if (std::abs(x) < 1e-15)
                return 0.;
            if (std::abs(std::abs(x) - 1) < 1e-15)
                return std::copysign(1., x);
            return x;
        };
        for (unsigned i = 0; i < 3; ++i)
        {
            const auto radians = a[i] * std::numbers::pi / 180.;
            sine[i] = exact(std::sin(radians));
            cosine[i] = exact(std::cos(radians));
        }
    }
    bool identity() const { return equal(scale, {1, 1, 1}) && equal(angles, {}); }
    Vec3 rotate(Vec3 p) const
    {
        auto q = Vec3{p.x, cosine[0] * p.y - sine[0] * p.z, sine[0] * p.y + cosine[0] * p.z};
        auto r = Vec3{cosine[1] * q.x + sine[1] * q.z, q.y, -sine[1] * q.x + cosine[1] * q.z};
        return {cosine[2] * r.x - sine[2] * r.y, sine[2] * r.x + cosine[2] * r.y, r.z};
    }
    Vec3 position(Vec3 p) const
    {
        const auto d = p - pivot;
        const auto q = pivot + rotate({d.x * scale.x, d.y * scale.y, d.z * scale.z});
        if (!finite(q))
            throw std::runtime_error("Transform leaves the supported coordinate range");
        return q;
    }
    Vec3 normal(Vec3 n) const
    {
        n = unit(n);
        return unit(rotate({n.x / scale.x, n.y / scale.y, n.z / scale.z}));
    }
    // The linear part as 3 columns, for directions that follow the surface (rsr/map_terrain.hpp transformed_tangent).
    std::array<TerrainPoint, 3> columns() const
    {
        const auto x = rotate({scale.x, 0, 0}), y = rotate({0, scale.y, 0}), z = rotate({0, 0, scale.z});
        return {TerrainPoint{x.x, x.y, x.z}, TerrainPoint{y.x, y.y, y.z}, TerrainPoint{z.x, z.y, z.z}};
    }
};
// Whole-entity rotation (keys "origin", "angles", legacy "angle"; Source pitch yaw roll in degrees).
bool read_vec3(const std::string &text, Vec3 &v)
{
    std::istringstream in(text);
    in.imbue(std::locale::classic());
    return bool(in >> v.x >> v.y >> v.z) && finite(v);
}
std::string vec3_text(Vec3 v)
{
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o.precision(17);
    o << v.x << ' ' << v.y << ' ' << v.z;
    return o.str();
}
// Entity angles to forward/left/up and back (the engine's AngleVectors convention).
std::array<Vec3, 3> angle_axes(Vec3 a)
{
    const double k = std::numbers::pi / 180., sp = std::sin(a.x * k), cp = std::cos(a.x * k), sy = std::sin(a.y * k),
                 cy = std::cos(a.y * k), sr = std::sin(a.z * k), cr = std::cos(a.z * k);
    return {Vec3{cp * cy, cp * sy, -sp}, Vec3{sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, sr * cp},
            Vec3{cr * sp * cy + sr * sy, cr * sp * sy - sr * cy, cr * cp}};
}
Vec3 axes_angle(const std::array<Vec3, 3> &m)
{
    const double k = 180. / std::numbers::pi, flat = std::sqrt(m[0].x * m[0].x + m[0].y * m[0].y);
    auto clean = [](double v) {
        const double r = std::round(v * 1e9) / 1e9;
        return r == 0 ? 0. : r;
    };
    if (flat > 1e-6)
        return {clean(std::atan2(-m[0].z, flat) * k), clean(std::atan2(m[0].y, m[0].x) * k),
                clean(std::atan2(m[1].z, m[2].z) * k)};
    return {clean(std::atan2(-m[0].z, flat) * k), clean(std::atan2(-m[1].x, m[1].y) * k), 0.};
}
bool uniform(Vec3 k)
{
    return std::abs(k.x - k.y) <= 1e-12 * std::max(1., std::abs(k.x)) &&
           std::abs(k.x - k.z) <= 1e-12 * std::max(1., std::abs(k.x));
}
// Rotates and scales a whole entity's placement about the pivot (origin here, orientation in turn_entity_angles,
// model size in "modelscale"; brushes are transformed by the caller).
bool transform_entity_placement(Entity &e, const Transform &transform)
{
    if (e.property("classname") == "worldspawn")
        return false;
    bool changed = false;
    if (Vec3 o; read_vec3(e.property("origin"), o))
    {
        e.move([&](Vec3 q) { return transform.position(q); });
        changed = true;
    }
    if (!equal(transform.scale, {1, 1, 1}) && e.brushes.empty() && entity_has_model_scale(e))
    {
        double current = 1;
        if (const auto &text = e.property("modelscale"); !text.empty())
        {
            std::istringstream in(text);
            in.imbue(std::locale::classic());
            if (!(in >> current) || !std::isfinite(current) || current <= 0)
                throw std::runtime_error("Entity has an invalid modelscale; fix it in the inspector before scaling");
        }
        const double next = current * transform.scale.x;
        // The model renderer's and compiler's accepted range (parse_prop_transform).
        if (next < .001 || next > 10000)
            throw std::runtime_error("Scale would put modelscale outside .001..10000");
        char text[64];
        const auto end = std::to_chars(text, text + sizeof text, next).ptr;
        e.set_property("modelscale", std::string(text, end));
        changed = true;
    }
    const std::array<Vec3, 3> columns{transform.rotate({1, 0, 0}), transform.rotate({0, 1, 0}),
                                      transform.rotate({0, 0, 1})};
    return turn_entity_angles(e, columns) || changed;
}
void triangle_precision(Vec3 a, Vec3 b, Vec3 c, Vec3 expected)
{
    const auto area = cross(b - a, c - a), native = cross(packed(b) - packed(a), packed(c) - packed(a));
    const auto size = length(area), native_size = length(native);
    const auto edge = (std::max)({dot(b - a, b - a), dot(c - a, c - a), dot(c - b, c - b)});
    if (!std::isfinite(size) || size <= 1e-9 || dot(area, expected) <= 0 || size < edge * 1e-8)
        throw std::runtime_error("Transform would create an inverted, degenerate or sliver triangle");
    if (!std::isfinite(native_size) || native_size <= 1e-9 || dot(native, area) <= 0)
        throw std::runtime_error("Transform would collapse or invert geometry at engine float precision");
}
bool transform_mesh(const TerrainMesh &source, TerrainMesh &mesh, const Transform &transform, Budget &budget,
                    GeometryTransformStats &stats, std::string &error)
{
    if (!validate_terrain(source, error))
        return false;
    if (mesh.kind != TerrainMeshKind::Surface && mesh.kind != TerrainMeshKind::Decal)
    {
        error = "Unsupported transformed mesh classification";
        return false;
    }
    // Transform all vertices before checking triangles; aliases and UV islands
    // retain separate indices and authored vertex attributes.
    bool changed = false;
    const auto columns = transform.columns();
    for (auto &v : mesh.vertices)
    {
        budget.step();
        if (!std::isfinite(float(v.uv[0])) || !std::isfinite(float(v.uv[1])))
            throw std::runtime_error("Transformed mesh UVs exceed engine float precision");
        const auto old = point(v.position), normal = point(v.normal), next = transform.position(old),
                   next_normal = transform.normal(normal);
        if (!equal(old, next))
        {
            ++stats.changed_points;
            changed = true;
        }
        changed |= !equal(normal, next_normal);
        v.position = terrain(next);
        v.normal = terrain(next_normal);
        v.tangent = transformed_tangent(v.tangent, columns);
    }
    // A decal's projector record follows the same transform so it can still be resized and re-projected.
    if (!transform_decal_source(mesh.decal_source, [&](Vec3 p) { return transform.position(p); }))
        throw std::runtime_error("Transform would collapse the decal projector");
    for (const auto &t : mesh.triangles)
    {
        budget.step();
        const auto a = point(mesh.vertices[t.indices[0]].position), b = point(mesh.vertices[t.indices[1]].position),
                   c = point(mesh.vertices[t.indices[2]].position);
        const auto old_a = point(source.vertices[t.indices[0]].position),
                   old_b = point(source.vertices[t.indices[1]].position),
                   old_c = point(source.vertices[t.indices[2]].position);
        triangle_precision(a, b, c, transform.normal(cross(old_b - old_a, old_c - old_a)));
    }
    if (!validate_terrain(mesh, error))
        return false;
    if (changed)
        ++stats.changed_meshes;
    return true;
}
bool transform_brush(Brush &brush, const Transform &transform, Budget &budget, GeometryTransformStats &stats,
                     std::string &error)
{
    // Source validity and all plane-work admission precede document copying in
    // the caller. This validation runs against the untouched staged brush.
    std::vector<FacePolygon> original;
    if (!polygons(brush, original, error))
        return false;
    for (auto &face : brush.faces)
    {
        budget.step();
        const auto expected = transform.normal(cross(face.points[2] - face.points[0], face.points[1] - face.points[0]));
        for (auto &p : face.points)
        {
            const auto next = transform.position(p);
            if (!equal(p, next))
                ++stats.changed_points;
            p = next;
        }
        const auto plane = cross(face.points[2] - face.points[0], face.points[1] - face.points[0]);
        if (length(plane) <= 1e-9 || dot(plane, expected) <= 0)
            throw std::runtime_error("Transform would collapse or invert a brush plane");
    }
    std::vector<FacePolygon> result;
    if (!polygons(brush, result, error))
        return false;
    for (const auto &f : result)
    {
        const auto n = cross(brush.faces[f.face_index].points[2] - brush.faces[f.face_index].points[0],
                             brush.faces[f.face_index].points[1] - brush.faces[f.face_index].points[0]);
        for (std::size_t i = 1; i + 1 < f.vertices.size(); ++i)
        {
            budget.step();
            triangle_precision(f.vertices[0], f.vertices[i], f.vertices[i + 1], n);
        }
    }
    Brush native = brush;
    for (auto &f : native.faces)
        for (auto &p : f.points)
            p = packed(p);
    std::vector<FacePolygon> native_faces;
    if (!polygons(native, native_faces, error))
    {
        error = "Transform invalid at engine float precision: " + error;
        return false;
    }
    for (const auto &f : native_faces)
    {
        budget.step();
        const auto &reference = result[f.face_index];
        const auto n = cross(brush.faces[f.face_index].points[2] - brush.faces[f.face_index].points[0],
                             brush.faces[f.face_index].points[1] - brush.faces[f.face_index].points[0]);
        Vec3 sum{};
        for (std::size_t i = 1; i + 1 < f.vertices.size(); ++i)
            sum = sum + cross(f.vertices[i] - f.vertices[0], f.vertices[i + 1] - f.vertices[0]);
        if (length(sum) <= 1e-9 || dot(sum, n) <= 0 || reference.vertices.size() != f.vertices.size())
            throw std::runtime_error("Transform collapses a brush face at engine float precision");
    }
    ++stats.changed_brushes;
    return true;
}
// An entity's stated orientation: "angles", else legacy "angle" (-1 up, -2 down, else yaw), else 0 0 0.
Vec3 entity_angles(const Entity &e, bool *stated = nullptr)
{
    Vec3 a{};
    const bool angled = read_vec3(e.property("angles"), a);
    const auto legacy = e.property("angle");
    if (stated)
        *stated = angled || !legacy.empty();
    if (angled)
        return a;
    a = {};
    std::istringstream in(legacy);
    in.imbue(std::locale::classic());
    if (double yaw = 0; !legacy.empty() && (in >> yaw) && std::isfinite(yaw))
        a = yaw == -1 ? Vec3{-90, 0, 0} : yaw == -2 ? Vec3{90, 0, 0} : Vec3{0, yaw, 0};
    return a;
}
}
std::array<Vec3, 3> entity_axes(const Entity &e)
{
    return angle_axes(entity_angles(e));
}
bool turn_entity_angles(Entity &e, const std::array<Vec3, 3> &columns)
{
    const auto rotate = [&](Vec3 v) { return columns[0] * v.x + columns[1] * v.y + columns[2] * v.z; };
    if (equal(columns[0], {1, 0, 0}) && equal(columns[1], {0, 1, 0}) && equal(columns[2], {0, 0, 1}))
        return false;
    bool stated = false;
    const Vec3 a = entity_angles(e, &stated);
    // Brush entities: the geometry is the brushes; only an orientation the entity already states (a move or
    // facing direction) turns with them. Point entities: absent angles mean 0 0 0, so the turn is always written.
    if (!e.brushes.empty() && !stated)
        return false;
    std::erase_if(e.properties, [](const auto &kv) { return kv.first == "angle"; });
    auto axes = angle_axes(a);
    for (auto &v : axes)
        v = rotate(v);
    e.set_property("angles", vec3_text(axes_angle(axes)));
    return true;
}
bool entity_has_model_scale(const Entity &e)
{
    if (!e.property("modelscale").empty())
        return true;
    // A model key that is not an inline brush model ("*N") is drawn with modelscale.
    if (const auto &model = e.property("model"); !model.empty() && model.front() != '*')
        return true;
    if (const auto *cls = rb_find_entity_s3(e.property("classname")))
        for (const auto &field : cls->fields)
            if (field.is_key() && field.name == "modelscale")
                return true;
    return false;
}
Vec3 transform_point(const GeometryTransformOptions &options, Vec3 p)
{
    return Transform(options).position(p);
}
std::string transform_summary(const GeometryTransformStats &s)
{
    std::string out = "Transform applied";
    auto part = [&](std::size_t n, const char *what) {
        if (n)
            out += (out.back() == 'd' ? ": " : ", ") + std::to_string(n) + " " + what;
    };
    part(s.changed_brushes, "brushes");
    part(s.changed_meshes, "meshes");
    part(s.resized_entities, "entities resized");
    out += ".";
    if (s.position_only_entities)
        out += " " + std::to_string(s.position_only_entities) +
               " entities have no size in the format (no brushes or modelscale); only their positions moved.";
    return out + " Ctrl+Z undoes it.";
}
bool transform_selected_geometry(Editor &editor, const GeometryTransformOptions &options,
                                 GeometryTransformStats &output, std::string &error)
{
    error.clear();
    try
    {
        if (editor.selection().empty())
            throw std::runtime_error("Select individual brushes or mesh layers to transform");
        if (!finite(options.pivot) || !finite(options.rotation_degrees, geometry_max_degrees) ||
            !finite(options.scale, geometry_max_scale) ||
            (std::min)({options.scale.x, options.scale.y, options.scale.z}) < geometry_min_scale)
            throw std::runtime_error("Invalid transform: use positive scales 1e-4..1e4 and finite pivot/angles");
        Budget budget(options);
        budget.cancelled();
        const auto &document = editor.document();
        std::set<ObjectId> wanted(editor.selection().begin(), editor.selection().end());
        std::size_t matched = 0;
        const bool scaled = !equal(options.scale, {1, 1, 1});
        for (const auto &e : document.entities)
        {
            if (wanted.contains(e.id))
            {
                if (scaled && e.brushes.empty() && entity_has_model_scale(e) && !uniform(options.scale))
                    throw std::runtime_error(
                        "\"" + e.property("classname") +
                        "\" sizes its model with modelscale, which the format only stores uniformly: scale it on "
                        "all axes (centre handle) or scale only the brushes");
                ++matched;
            }
            for (const auto &b : e.brushes)
                matched += wanted.contains(b.id);
        }
        for (const auto &t : document.terrains)
            if (wanted.contains(t.id))
            {
                if (t.kind != TerrainMeshKind::Surface && t.kind != TerrainMeshKind::Decal)
                    throw std::runtime_error("Unsupported transformed mesh classification");
                ++matched;
            }
        if (matched != wanted.size())
            throw std::runtime_error("Transform selection contains missing or unsupported objects");
        const Transform transform(options);
        if (transform.identity())
            return false;
        // Only the touched objects are staged: the commit replaces them by id (no document copy or diff).
        budget.memory(1024u * 1024u);
        budget.memory(wanted.size(), 64);
        budget.memory(1024u * 1024u); // plane/polygon/native-copy scratch
        std::vector<Entity> staged_entities;
        std::vector<TerrainMesh> staged_terrains;
        GeometryTransformStats stats;
        std::size_t changed_entities = 0;
        for (const auto &source : document.entities)
        {
            const bool whole = wanted.contains(source.id);
            bool touched = whole;
            for (const auto &b : source.brushes)
                touched = touched || wanted.contains(b.id);
            if (!touched)
                continue;
            entity_memory(source, budget);
            // Selected-brush passes (clone, intersect, close) plus the commit's validation pass.
            for (const auto &b : source.brushes)
                if (whole || wanted.contains(b.id))
                    budget.step(4 * plane_work(b.faces.size()));
            auto &e = staged_entities.emplace_back(source);
            if (whole && transform_entity_placement(e, transform))
                ++changed_entities;
            if (whole && scaled && e.property("classname") != "worldspawn")
            {
                if (!e.brushes.empty() || entity_has_model_scale(e))
                    ++stats.resized_entities;
                else
                    ++stats.position_only_entities;
            }
            for (auto &b : e.brushes)
                if (whole || wanted.contains(b.id))
                    if (!transform_brush(b, transform, budget, stats, error))
                        return false;
        }
        for (const auto &source : document.terrains)
            if (wanted.contains(source.id))
            {
                terrain_memory(source, budget);
                const auto checks = source.vertices.size() + source.triangles.size();
                budget.step(3 * checks);
                auto &mesh = staged_terrains.emplace_back(source);
                if (!transform_mesh(source, mesh, transform, budget, stats, error))
                    return false;
            }
        if (!stats.changed_brushes && !stats.changed_meshes && !changed_entities)
            return false;
        budget.cancelled();
        stats.work_units = budget.work;
        if (!editor.replace_objects(std::move(staged_entities), std::move(staged_terrains), error))
            return false;
        output = stats;
        return true;
    }
    catch (const std::bad_alloc &)
    {
        error = "Insufficient memory for bounded geometry transform";
        return false;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
