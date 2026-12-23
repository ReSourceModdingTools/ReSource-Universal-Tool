// Brush entities as S3 brush models (see the header).
// Includes meshes, trees and props that ride a brush model.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "modules/ReBuild/map_brush_models.hpp"
#include "formats/map_lighting_volumes.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include "modules/ReBuild/map_bsp_mesh_bounds.hpp"
#include "foundation/map_bsp_vertex_profile.hpp"
#include "modules/ReBuild/map_lightmap_format.hpp"
#include "modules/ReBuild/map_water_candidate_validate.hpp"
#include "modules/ReBuild/map_world_collision_packet.hpp"
#include <string_view>
#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <limits>
#include <map>
#include <numbers>
#include <set>
#include <stdexcept>
#include <unordered_set>

namespace rsr::map::bsp
{
namespace
{
using Bytes = std::vector<std::uint8_t>;
constexpr std::size_t model_bytes = 64, mesh_bytes = 28, sort_bytes = 12, texture_bytes = 16, property_bytes = 8,
                      node_bytes = 64, page_row_bytes = 8, point_bytes = 12, parent_bytes = 64;
// Field widths and engine tables these records are stored in (the same ones map_bsp_geometry.cpp writes to).
constexpr std::size_t contents_rows = 256, property_rows = 4096, sort_rows = 129 * 64, texture_rows = 2048,
                      mesh_rows = 65535;
constexpr std::uint32_t vertex_offset_end = 0x1000000, lit_vertex_bits = 0x600, world_mesh_flag = 0x100000;
constexpr std::uint16_t no_page = 0xffff;

// A literal costs nothing while the check passes; a string is read only after the check has filled it.
void need(bool ok, const char *why)
{
    if (!ok)
        throw std::runtime_error(std::string(why));
}
void need(bool ok, const std::string &why)
{
    if (!ok)
        throw std::runtime_error(std::string(why));
}
std::uint32_t u32(const Bytes &b, std::size_t p)
{
    need(p <= b.size() && b.size() - p >= 4, "Brush model data ends early");
    return std::uint32_t(b[p]) | std::uint32_t(b[p + 1]) << 8 | std::uint32_t(b[p + 2]) << 16 |
           std::uint32_t(b[p + 3]) << 24;
}
std::uint16_t u16(const Bytes &b, std::size_t p)
{
    need(p <= b.size() && b.size() - p >= 2, "Brush model data ends early");
    return std::uint16_t(b[p] | b[p + 1] << 8);
}
void set32(Bytes &b, std::size_t p, std::uint32_t v)
{
    need(p <= b.size() && b.size() - p >= 4, "Brush model data ends early");
    for (unsigned i = 0; i < 4; ++i)
        b[p + i] = std::uint8_t(v >> (8 * i));
}
void set16(Bytes &b, std::size_t p, std::size_t v)
{
    need(p <= b.size() && b.size() - p >= 2 && v <= 0xffff, "Brush model value exceeds its 16-bit field");
    b[p] = std::uint8_t(v), b[p + 1] = std::uint8_t(v >> 8);
}
void add32(Bytes &b, std::uint32_t v)
{
    for (unsigned i = 0; i < 4; ++i)
        b.push_back(std::uint8_t(v >> (8 * i)));
}
void add_float(Bytes &b, double v)
{
    add32(b, std::bit_cast<std::uint32_t>(float(v)));
}
void add_point(Bytes &b, Vec3 v)
{
    add_float(b, v.x), add_float(b, v.y), add_float(b, v.z);
}
Vec3 point(const Bytes &b, std::size_t row)
{
    const auto at = [&](std::size_t n) { return double(std::bit_cast<float>(u32(b, row * point_bytes + n * 4))); };
    return {at(0), at(1), at(2)};
}
Vec3 stored(Vec3 v)
{
    return {double(float(v.x)), double(float(v.y)), double(float(v.z))};
}
std::uint32_t row32(std::size_t v)
{
    need(v <= (std::numeric_limits<std::uint32_t>::max)(), "Brush model tables exceed the 32-bit map file fields");
    return std::uint32_t(v);
}
std::string float_text(double v)
{
    char text[64];
    const auto end = std::to_chars(text, text + sizeof(text), float(v == 0 ? 0 : v));
    return std::string(text, end.ptr);
}
std::string point_text(Vec3 v)
{
    return float_text(v.x) + " " + float_text(v.y) + " " + float_text(v.z);
}
std::optional<Vec3> read_point(const std::string &text)
{
    std::array<double, 3> v{};
    const char *p = text.data(), *end = p + text.size();
    for (auto &n : v)
    {
        while (p != end && (*p == ' ' || *p == '\t'))
            ++p;
        if (p != end && *p == '+')
            ++p;
        const auto read = std::from_chars(p, end, n);
        if (read.ec != std::errc{} || !std::isfinite(n))
            return std::nullopt;
        p = read.ptr;
    }
    while (p != end && (*p == ' ' || *p == '\t'))
        ++p;
    return p == end ? std::optional<Vec3>{Vec3{v[0], v[1], v[2]}} : std::nullopt;
}
struct Box
{
    CompileBounds bounds;
    bool any{};
    void add(Vec3 p)
    {
        if (!any)
            bounds = {p, p}, any = true;
        bounds.minimum = {std::min(bounds.minimum.x, p.x), std::min(bounds.minimum.y, p.y),
                          std::min(bounds.minimum.z, p.z)};
        bounds.maximum = {std::max(bounds.maximum.x, p.x), std::max(bounds.maximum.y, p.y),
                          std::max(bounds.maximum.z, p.z)};
    }
};
std::string label(const Entity &entity)
{
    const auto name = entity.property("targetname");
    return entity.property("classname") + (name.empty() ? std::string() : " \"" + name + "\"");
}
CompileTriangle to_local(const CompileTriangle &source, const BrushPlacement &at)
{
    auto out = source;
    for (auto &v : out.vertices)
    {
        v.position = at.to_local(v.position);
        v.normal = at.to_local_direction(v.normal);
        const auto t = at.to_local_direction({v.tangent[0], v.tangent[1], v.tangent[2]});
        v.tangent[0] = float(t.x), v.tangent[1] = float(t.y), v.tangent[2] = float(t.z);
    }
    return out;
}
// A triangle the float32 points of the map file can hold: the test every geometry reader applies.
bool has_area(Vec3 a, Vec3 b, Vec3 c)
{
    a = stored(a), b = stored(b), c = stored(c);
    return length(cross(b - a, c - a)) >= 1e-8;
}
bool has_area(const CompileTriangle &t)
{
    return has_area(t.vertices[0].position, t.vertices[1].position, t.vertices[2].position);
}
// The prop's 3x4 transform in its entity's space, row-major, scale included.
std::array<double, 12> ride_transform(const StaticPropInstance &prop, const BrushPlacement &entity)
{
    const BrushPlacement at{prop.origin, prop.angles};
    std::array<double, 12> m{};
    const std::array<Vec3, 3> axes{Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}};
    const auto put = [&](std::size_t column, Vec3 v) { m[column] = v.x, m[4 + column] = v.y, m[8 + column] = v.z; };
    for (std::size_t n = 0; n < 3; ++n)
        put(n, entity.to_local_direction(at.to_world_direction(axes[n])) * prop.scale);
    put(3, entity.to_local(prop.origin));
    return m;
}
Vec3 transform(const std::array<double, 12> &m, Vec3 p)
{
    const auto row = [&](std::size_t r) { return m[r * 4] * p.x + m[r * 4 + 1] * p.y + m[r * 4 + 2] * p.z + m[r * 4 + 3]; };
    return {row(0), row(1), row(2)};
}
// The map's name table with every string that starts a name.
class Names
{
  public:
    explicit Names(Bytes &table) : table_(table)
    {
        for (std::size_t at = 0; at < table_.size();)
        {
            const auto text = read(table_, at);
            rows_.emplace(text, row32(at));
            at += text.size() + 1;
        }
    }
    static std::string read(const Bytes &table, std::size_t at)
    {
        need(at < table.size(), "Surface name is outside the name table");
        const auto begin = table.begin() + std::ptrdiff_t(at), end = std::find(begin, table.end(), std::uint8_t(0));
        need(end != table.end(), "Surface name table is not terminated");
        return {begin, end};
    }
    std::uint32_t add(const std::string &name)
    {
        const auto [found, added] = rows_.try_emplace(name, row32(table_.size()));
        if (added)
        {
            table_.insert(table_.end(), name.begin(), name.end());
            table_.push_back(0);
        }
        return found->second;
    }

  private:
    Bytes &table_;
    std::map<std::string, std::uint32_t> rows_;
};
void append_lump(Container &image, const Container &from, unsigned id)
{
    auto &to = image.lumps[id];
    if (to.bytes.empty())
        to.version = from.lumps[id].version;
    to.bytes.insert(to.bytes.end(), from.lumps[id].bytes.begin(), from.lumps[id].bytes.end());
}
struct Model
{
    CompileBounds bounds;
    Container image; // its own collision, model space
    std::size_t instance_words{};
};
} // namespace

Vec3 BrushPlacement::to_world_direction(Vec3 v) const
{
    constexpr double degree = std::numbers::pi / 180;
    const double cr = std::cos(angles.z * degree), sr = std::sin(angles.z * degree), cp = std::cos(angles.x * degree),
                 sp = std::sin(angles.x * degree), cy = std::cos(angles.y * degree), sy = std::sin(angles.y * degree);
    v = {v.x, cr * v.y - sr * v.z, sr * v.y + cr * v.z};
    v = {cp * v.x + sp * v.z, v.y, -sp * v.x + cp * v.z};
    return {cy * v.x - sy * v.y, sy * v.x + cy * v.y, v.z};
}
Vec3 BrushPlacement::to_local_direction(Vec3 v) const
{
    if (angles == Vec3{})
        return v;
    // The inverse of a rotation is its transpose: its rows are the rotated axes.
    return {dot(to_world_direction({1, 0, 0}), v), dot(to_world_direction({0, 1, 0}), v),
            dot(to_world_direction({0, 0, 1}), v)};
}
bool is_brush_model_entity(const Entity &entity)
{
    return !entity.brushes.empty() && rb_class_is_s3("brush_model", entity.property("classname"));
}
bool split_brush_models(const Document &document, const StaticPropDictionary &props, BrushModelInput &output,
                        BrushModelWarnings &warnings)
{
    if (std::none_of(document.entities.begin(), document.entities.end(), is_brush_model_entity))
        return false;
    BrushModelInput next;
    next.world_document = document;
    std::erase_if(next.world_document.entities, is_brush_model_entity);
    std::unordered_map<std::string, std::size_t> names;
    std::unordered_map<ObjectId, std::size_t> entities;
    for (const auto &entity : document.entities)
    {
        if (!is_brush_model_entity(entity))
            continue;
        BrushModel model;
        model.entity = entity;
        const auto placed = [&](const char *key, Vec3 &value) {
            const auto text = entity.property(key);
            if (text.empty())
                return false;
            const auto read = read_point(text);
            if (!read)
                warnings.emplace_back(entity.id, "The \"" + std::string(key) + "\" of this " + label(entity) +
                                                     " is not 3 numbers, so it is not used. Fix: type x y z.");
            else
                value = stored(*read);
            return read.has_value();
        };
        placed("angles", model.placement.angles);
        if (!placed("origin", model.placement.origin))
        {
            Box box;
            std::vector<FacePolygon> faces;
            std::string ignored;
            for (const auto &brush : entity.brushes)
                if (polygons(brush, faces, ignored))
                    for (const auto &face : faces)
                        for (const auto &p : face.vertices)
                            box.add(p);
            if (box.any)
                model.placement.origin = stored((box.bounds.minimum + box.bounds.maximum) * .5);
        }
        const auto index = next.models.size();
        entities.emplace(entity.id, index);
        if (const auto name = entity.property("targetname"); !name.empty())
            names.emplace(name, index);
        next.models.push_back(std::move(model));
    }
    std::unordered_map<ObjectId, std::string> parents;
    for (const auto &entity : document.entities)
        if (entity.brushes.empty() && entity.property("classname") == "prop_static")
            if (auto parent = entity.property("parentname"); !parent.empty())
                parents.emplace(entity.id, std::move(parent));
    for (std::size_t i = 0; i < props.instances.size(); ++i)
    {
        const auto &prop = props.instances[i];
        const auto by_id = entities.find(prop.parent_entity);
        if (prop.parent_entity && by_id != entities.end())
        {
            next.models[by_id->second].props.push_back(i);
            continue;
        }
        const auto parent = parents.find(prop.entity);
        if (parent == parents.end())
            continue;
        const auto by_name = names.find(parent->second);
        if (by_name != names.end())
            next.models[by_name->second].props.push_back(i);
    }
    output = std::move(next);
    return true;
}
bool compile_brush_scenes(const CompileResult &world, CompileOptions options, BrushModelInput &input,
                          BrushModelWarnings &warnings, std::string &error)
{
    error.clear();
    // Painted blends belong to terrain, which stays in the world.
    options.terrain_blend_providers.clear();
    const auto document = [&](bool navigation) {
        Document out = input.world_document;
        for (const auto &model : input.models)
            if (const auto ignore = model.entity.property("navMeshIgnore");
                !navigation || ignore.empty() || ignore == "0")
                out.entities.push_back(model.entity);
        return out;
    };
    const auto compile = [&](const Document &source, CompileResult &scene) {
        scene = compile_scene(source, options);
        for (const auto &d : scene.diagnostics)
            if (!scene.success && d.severity == CompileDiagnostic::Severity::Error)
                error += d.message + "\n";
        if (!scene.success && error.empty())
            error = "The brush entities could not be compiled";
        // The world compile draws the terrain and reports on it, with the blends this compile goes without.
        std::erase_if(scene.diagnostics, [&](const CompileDiagnostic &d) {
            return std::any_of(source.terrains.begin(), source.terrains.end(),
                               [&](const auto &terrain) { return terrain.id == d.object; });
        });
        return scene.success;
    };
    if (!compile(document(false), input.solids))
        return false;
    std::set<std::pair<ObjectId, std::string>> known;
    for (const auto &d : world.diagnostics)
        known.emplace(d.object, d.message);
    for (const auto &d : input.solids.diagnostics)
        if (known.emplace(d.object, d.message).second)
            warnings.emplace_back(d.object, d.message);
    const auto own = [&] {
        input.owner.clear();
        for (std::size_t m = 0; m < input.models.size(); ++m)
        {
            input.owner.emplace(input.models[m].entity.id, m);
            for (const auto &brush : input.models[m].entity.brushes)
                input.owner.emplace(brush.id, m);
        }
    };
    own();
    std::vector<bool> solid(input.models.size()), overlay(input.models.size());
    for (const auto &t : input.solids.world_triangles)
        if (const auto found = input.owner.find(t.object); found != input.owner.end() && !solid[found->second])
            solid[found->second] = has_area(to_local(t, input.models[found->second].placement));
    for (const auto &t : input.solids.clip_triangles)
        if (const auto found = input.owner.find(t.object); found != input.owner.end() && !solid[found->second])
            solid[found->second] = has_area(to_local(t, input.models[found->second].placement));
    for (const auto &t : input.solids.decal_triangles)
        if (const auto found = input.owner.find(t.object); found != input.owner.end())
            overlay[found->second] = true;
    for (const auto &w : input.solids.water_volumes)
        if (const auto found = input.owner.find(w.object); found != input.owner.end())
            overlay[found->second] = true;
    std::vector<BrushModel> kept;
    for (std::size_t m = 0; m < input.models.size(); ++m)
    {
        auto &model = input.models[m];
        if (overlay[m])
            warnings.emplace_back(model.entity.id,
                                  "Decal and water surfaces cannot move with a brush entity, so those of this " +
                                      label(model.entity) + " were left out. Fix: make them world brushes.");
        if (!solid[m])
        {
            warnings.emplace_back(model.entity.id, "This " + label(model.entity) +
                                                       " has no usable surface, so it was left out. Fix: rebuild its "
                                                       "brushes or delete it.");
            continue;
        }
        kept.push_back(std::move(model));
        kept.back().row = std::uint32_t(kept.size());
    }
    input.models = std::move(kept);
    own();
    const bool ignored = std::any_of(input.models.begin(), input.models.end(), [](const BrushModel &m) {
        const auto value = m.entity.property("navMeshIgnore");
        return !value.empty() && value != "0";
    });
    if (ignored && !compile(document(true), input.navigation.emplace()))
        return false;
    return true;
}
std::vector<std::vector<GeometryOptions::InstanceCollision>>
split_prop_collision(const BrushModelInput &input, std::vector<GeometryOptions::InstanceCollision> &world)
{
    std::vector<std::vector<GeometryOptions::InstanceCollision>> out(input.models.size());
    std::unordered_map<std::uint32_t, std::size_t> riders;
    for (std::size_t m = 0; m < input.models.size(); ++m)
        for (const auto prop : input.models[m].props)
            riders.emplace(std::uint32_t(prop), m);
    std::erase_if(world, [&](const auto &leaf) {
        const auto found = riders.find(leaf.ordinal & 0xffffffu);
        if (found == riders.end())
            return false;
        out[found->second].push_back(leaf);
        return true;
    });
    return out;
}

namespace
{
// Collision tree of 1 entity in its own space, with the leaves of the props that ride it.
Model compile_collision(const BrushModel &source, const CompileResult &solids,
                        const std::vector<const CompileTriangle *> &triangles, const StaticPropDictionary &props,
                        const std::map<std::string, const StaticPropModelBounds *> &providers,
                        std::vector<GeometryOptions::InstanceCollision> leaves, BrushModelReport &report)
{
    CompileResult scene;
    scene.success = true;
    std::map<std::uint32_t, std::uint32_t> slots;
    for (const auto *triangle : triangles)
    {
        auto t = to_local(*triangle, source.placement);
        if (!has_area(t))
            continue;
        const auto [slot, added] = slots.try_emplace(t.material, std::uint32_t(scene.materials.size()));
        if (added)
            scene.materials.push_back(solids.materials.at(t.material));
        t.material = slot->second;
        (t.contents == 1u ? scene.world_triangles : scene.clip_triangles).push_back(std::move(t));
    }
    Box rides;
    for (auto &leaf : leaves)
    {
        const auto &prop = props.instances.at(leaf.ordinal & 0xffffffu);
        const auto &box = providers.at(prop.model)->bounds;
        const auto matrix = ride_transform(prop, source.placement);
        Box local;
        for (unsigned corner = 0; corner < 8; ++corner)
            local.add(transform(matrix, {corner & 1 ? box.maximum.x : box.minimum.x,
                                         corner & 2 ? box.maximum.y : box.minimum.y,
                                         corner & 4 ? box.maximum.z : box.minimum.z}));
        const auto out = [](double v, float to) { return double(std::nextafter(float(v), to)); };
        constexpr float high = std::numeric_limits<float>::infinity();
        const auto &b = local.bounds;
        leaf.bounds = {{out(b.minimum.x, -high), out(b.minimum.y, -high), out(b.minimum.z, -high)},
                       {out(b.maximum.x, high), out(b.maximum.y, high), out(b.maximum.z, high)}};
        rides.add(leaf.bounds.minimum), rides.add(leaf.bounds.maximum);
    }
    Model out;
    out.instance_words = leaves.size();
    GeometryOptions options;
    options.simplify_flat_terrain = false;
    options.instance_collision = std::move(leaves);
    GeometryInfo info;
    std::string error;
    need(emit_geometry(scene, out.image, info, error, options),
         "Brush entity " + label(source.entity) + " (#" + std::to_string(source.entity.id) + "): " + error);
    report.diagnostics.insert(report.diagnostics.end(), info.diagnostics.begin(), info.diagnostics.end());
    Box all;
    all.add(info.world_bounds.minimum), all.add(info.world_bounds.maximum);
    if (rides.any)
        all.add(rides.bounds.minimum), all.add(rides.bounds.maximum);
    out.bounds = all.bounds;
    return out;
}
// Every drawn brush face in world space, lit with the whole map around it. The meshes of 1 entity never hold faces of
// another; `order` gives the scene triangle behind each run of 3 vertices.
bool compile_render(const BrushModelInput &input, const CandidateBakedLightingCallback &lighting, Container &image,
                    std::vector<std::size_t> &order, CompileResult &scene, BrushModelReport &report,
                    const std::atomic_bool *cancel)
{
    const auto &solids = input.solids;
    scene.success = true;
    scene.materials = solids.materials;
    for (const auto &t : solids.world_triangles)
        if (const auto owner = input.owner.find(t.object); owner != input.owner.end())
        {
            scene.world_triangles.push_back(t);
            scene.world_triangles.back().object = input.models[owner->second].entity.id;
            scene.world_triangles.back().gameplay_contents = {}; // the entity's own collision keeps them
        }
    order = render_triangle_order(scene);
    if (order.empty())
        return false;
    GeometryOptions options;
    options.simplify_flat_terrain = false;
    options.preserve_object_boundaries = true;
    if (lighting)
    {
        options.max_render_triangles_per_mesh = 1024; // lightmap charts per mesh, as in the world
        options.native32_blend_staging = true;
    }
    GeometryInfo info;
    std::string error;
    need(emit_geometry(scene, image, info, error, options), "Brush entities: " + error);
    if (!lighting)
        return true;
    need(emit_single_cell_world(info, image, error), "Brush entities: " + error);
    Document text;
    for (const auto &entity : input.world_document.entities)
        if (rb_is_world_class_s3(entity.property("classname")))
        {
            text.entities.push_back(entity);
            text.entities.back().brushes.clear();
            break;
        }
    std::vector<EntitySidecar> sidecars;
    BrushModelWarnings reported; // the world's own pass shows them
    need(emit_entities(text, image, sidecars, error, 1, false, false, &reported), "Brush entities: " + error);
    // The world shades the brush entities but gets no lightmap here: its faces use undrawn twins of their materials.
    auto lit = solids;
    lit.decal_triangles.clear();
    lit.water_volumes.clear();
    lit.terrain_blends.clear();
    const auto count = std::uint32_t(lit.materials.size());
    for (std::uint32_t m = 0; m < count; ++m)
    {
        auto twin = lit.materials[m];
        twin.drawn = false;
        lit.materials.push_back(std::move(twin));
    }
    for (auto &t : lit.world_triangles)
        if (!input.owner.contains(t.object))
            t.material += count;
    CandidateBakedLightingOutput baked;
    need(lighting(lit, image, info, baked, error, cancel),
         "Brush entity lighting: " + (error.empty() ? std::string("the bake failed") : error));
    report.alerts = std::move(baked.alerts);
    report.lightmap_pages = baked.pages;
    return true;
}
} // namespace

bool append_brush_models(const BrushModelInput &input, const StaticPropDictionary &props,
                         std::span<const StaticPropModelBounds> provider_rows,
                         const std::vector<std::vector<GeometryOptions::InstanceCollision>> &prop_collision,
                         const CandidateBakedLightingCallback &lighting, Container &image, BrushModelReport &output,
                         std::string &error, const std::atomic_bool *cancel)
{
    error.clear();
    try
    {
        const auto stop = [&] {
            need(!cancel || !cancel->load(std::memory_order_relaxed), "Map build cancelled before publication");
        };
        BrushModelReport report;
        if (input.models.empty())
        {
            output = std::move(report);
            return true;
        }
        need(prop_collision.size() == input.models.size(), "Brush model prop collision does not match the models");
        Container next = image;
        auto &models = next.lumps[0x0e].bytes;
        auto &meshes = next.lumps[0x50].bytes;
        need(models.size() == model_bytes && u32(models, 24) == 0 && u32(models, 28) * mesh_bytes == meshes.size(),
             "Brush models must follow a finished world model");
        const auto &solids = input.solids;
        std::vector<std::vector<const CompileTriangle *>> triangles(input.models.size());
        for (const auto *list : {&solids.world_triangles, &solids.clip_triangles})
            for (const auto &t : *list)
                if (const auto owner = input.owner.find(t.object); owner != input.owner.end())
                    triangles[owner->second].push_back(&t);

        std::map<std::string, const StaticPropModelBounds *> providers;
        for (const auto &row : provider_rows)
            providers.emplace(row.model, &row);
        std::vector<Model> compiled;
        compiled.reserve(input.models.size());
        for (std::size_t m = 0; m < input.models.size(); ++m)
        {
            stop();
            compiled.push_back(compile_collision(input.models[m], solids, triangles[m], props, providers,
                                                 prop_collision[m], report));
        }
        stop();
        Container render;
        CompileResult drawn;
        std::vector<std::size_t> order;
        const bool visible = compile_render(input, lighting, render, order, drawn, report, cancel);
        stop();

        Names names(next.lumps[0x0f].bytes);
        // Meshes, grouped by model in row order.
        std::vector<std::vector<std::size_t>> owned(input.models.size());
        const auto &from_meshes = render.lumps[0x50].bytes, &from_sorts = render.lumps[0x52].bytes;
        if (visible)
            for (std::size_t mesh = 0; mesh < from_meshes.size() / mesh_bytes; ++mesh)
            {
                const auto sort = u16(from_meshes, mesh * mesh_bytes + 22);
                const auto vertex = u32(from_sorts, sort * sort_bytes + 8);
                const auto &t = drawn.world_triangles.at(order.at(vertex / 3));
                owned[input.owner.at(t.object)].push_back(mesh);
            }
        const auto pages = next.lumps[0x53].bytes.size() / page_row_bytes;
        if (visible)
        {
            const auto added = render.lumps[0x53].bytes.size() / page_row_bytes;
            need(pages + added <= lightmap_format().max_pages,
                 "The map needs " + std::to_string(pages + added) + " lightmap pages and the engine holds " +
                     std::to_string(lightmap_format().max_pages) +
                     ". Fix: use a coarser lightmap scale or fewer brush entity surfaces.");
            for (unsigned id : {0x53u, 0x62u, 0x69u})
                append_lump(next, render, id);
        }
        std::map<std::array<std::uint32_t, 4>, std::uint32_t> textures;
        auto &texture_table = next.lumps[0x02].bytes;
        const auto texture_key = [](const Bytes &table, std::size_t row, std::uint32_t name) {
            return std::array<std::uint32_t, 4>{name, u32(table, row * texture_bytes + 4),
                                                u32(table, row * texture_bytes + 8),
                                                u32(table, row * texture_bytes + 12)};
        };
        for (std::size_t row = 0; row < texture_table.size() / texture_bytes; ++row)
            textures.emplace(texture_key(texture_table, row, u32(texture_table, row * texture_bytes)),
                             std::uint32_t(row));
        const auto texture = [&](std::size_t row) {
            const auto &table = render.lumps[0x02].bytes;
            const auto name = names.add(Names::read(render.lumps[0x0f].bytes, u32(table, row * texture_bytes)));
            const auto key = texture_key(table, row, name);
            const auto [found, added] =
                textures.try_emplace(key, std::uint32_t(texture_table.size() / texture_bytes));
            if (added)
            {
                need(found->second < texture_rows, "Map exceeds the engine limit of " + std::to_string(texture_rows) +
                                                       " material records; use fewer materials");
                for (const auto word : key)
                    add32(texture_table, word);
            }
            return found->second;
        };
        auto &positions = next.lumps[0x03].bytes, &normals = next.lumps[0x1e].bytes,
             &indices = next.lumps[0x4f].bytes, &sorts = next.lumps[0x52].bytes, &bounds = next.lumps[0x51].bytes;
        struct Range
        {
            std::uint32_t first{}, count{};
        };
        std::vector<Range> ranges;
        for (std::size_t m = 0; m < input.models.size(); ++m)
        {
            const auto &placement = input.models[m].placement;
            Range range{row32(meshes.size() / mesh_bytes), 0};
            for (const auto mesh : owned[m])
            {
                const auto from = mesh * mesh_bytes;
                const auto sort = std::size_t(u16(from_meshes, from + 22)) * sort_bytes;
                const auto flags = u32(from_meshes, from + 24);
                const auto profile = vertex_profile47(flags);
                const auto &source = render.lumps[profile.lump].bytes;
                auto &target = next.lumps[profile.lump].bytes;
                const std::size_t base = u32(from_sorts, sort + 8), count = u16(from_meshes, from + 4);
                const auto offset = target.size() / profile.stride;
                need(offset < vertex_offset_end, "Render vertices exceed the engine's 24-bit material-sort vertex "
                                                 "offset");
                const auto first_index = row32(indices.size() / 2);
                std::vector<Vec3> points;
                Box world_box;
                std::uint16_t last = 0;
                for (std::size_t t = 0; t < count; ++t)
                {
                    std::array<Vec3, 3> world, local;
                    for (std::size_t j = 0; j < 3; ++j)
                    {
                        world[j] = point(render.lumps[0x03].bytes, u32(source, (base + t * 3 + j) * profile.stride));
                        local[j] = stored(placement.to_local(world[j]));
                    }
                    // Turning a face into the entity's space can round a sliver away.
                    if (!has_area(local[0], local[1], local[2]))
                        continue;
                    const auto corner = points.size();
                    for (std::size_t j = 0; j < 3; ++j)
                    {
                        const auto record = (base + t * 3 + j) * profile.stride;
                        const auto at = target.size();
                        need(record + profile.stride <= source.size(), "Brush model vertex is outside its table");
                        target.insert(target.end(), source.begin() + std::ptrdiff_t(record),
                                      source.begin() + std::ptrdiff_t(record + profile.stride));
                        set32(target, at, row32(positions.size() / point_bytes));
                        add_point(positions, local[j]);
                        const auto direction = [&](std::uint32_t row) {
                            const auto to = row32(normals.size() / point_bytes);
                            add_point(normals, placement.to_local_direction(point(render.lumps[0x1e].bytes, row)));
                            return to;
                        };
                        set32(target, at + 4, direction(u32(source, record + 4)));
                        if (profile.tangent_offset)
                        {
                            const auto tangent = u32(source, record + profile.tangent_offset);
                            set32(target, at + profile.tangent_offset,
                                  direction(tangent & 0x7fffffffu) | (tangent & 0x80000000u));
                        }
                        points.push_back(local[j]);
                        world_box.add(world[j]);
                    }
                    // Draw order of the world's meshes: clockwise against the stored normal.
                    for (const std::size_t j : {std::size_t(0), std::size_t(2), std::size_t(1)})
                    {
                        last = std::uint16_t(corner + j);
                        indices.push_back(std::uint8_t(last)), indices.push_back(std::uint8_t(last >> 8));
                    }
                }
                const auto kept = points.size() / 3;
                if (!kept)
                    continue;
                // The drawn faces went through the world's 32-bit positions, so they can end a rounding step outside.
                Box around{compiled[m].bounds, true};
                for (const auto &p : points)
                    around.add(p);
                compiled[m].bounds = around.bounds;
                for (auto n = kept * 3; n < mesh_index_rows(kept); ++n)
                    indices.push_back(std::uint8_t(last)), indices.push_back(std::uint8_t(last >> 8));
                const auto sort_row = sorts.size() / sort_bytes, mesh_row = meshes.size() / mesh_bytes;
                need(mesh_row < mesh_rows, "Mesh count exceeds the 16-bit material-sort reference");
                sorts.insert(sorts.end(), from_sorts.begin() + std::ptrdiff_t(sort),
                             from_sorts.begin() + std::ptrdiff_t(sort + sort_bytes));
                const auto page = u16(from_sorts, sort + 2);
                set16(sorts, sort_row * sort_bytes, texture(u16(from_sorts, sort)));
                set16(sorts, sort_row * sort_bytes + 2, page == no_page ? page : pages + page);
                set16(sorts, sort_row * sort_bytes + 6, points.size() - 1);
                set32(sorts, sort_row * sort_bytes + 8, std::uint32_t(offset));
                const auto to = meshes.size();
                meshes.insert(meshes.end(), from_meshes.begin() + std::ptrdiff_t(from),
                              from_meshes.begin() + std::ptrdiff_t(from + mesh_bytes));
                set32(meshes, to, first_index);
                set16(meshes, to + 4, kept);
                set16(meshes, to + 6, 0);
                set16(meshes, to + 8, points.size() - 1);
                const auto centre = (world_box.bounds.minimum + world_box.bounds.maximum) * .5;
                meshes[to + 11] =
                    mesh_cubemap_row(next, {float(centre.x), float(centre.y), float(centre.z)});
                set16(meshes, to + 22, sort_row);
                set32(meshes, to + 24, flags & ~world_mesh_flag);
                append_mesh_bounds(bounds, mesh_bounds_row(points, [](const Vec3 &p) {
                    return std::array<double, 3>{p.x, p.y, p.z};
                }));
                ++range.count;
                report.triangles += kept;
            }
            report.meshes += range.count;
            ranges.push_back(range);
        }
        // Collision: every tree keeps its own indices; only the shared property and contents rows are renumbered.
        auto &masks = next.lumps[0x10].bytes, &properties = next.lumps[0x11].bytes, &nodes = next.lumps[0x12].bytes,
             &leaves = next.lumps[0x13].bytes;
        std::map<std::uint32_t, std::uint8_t> mask_rows;
        for (std::size_t row = 0; row < masks.size() / 4; ++row)
            mask_rows.emplace(u32(masks, row * 4), std::uint8_t(row));
        const auto mask_row = [&](std::uint32_t mask) {
            const auto rows = masks.size() / 4;
            const auto [found, added] = mask_rows.try_emplace(mask, std::uint8_t(rows));
            if (added)
            {
                need(rows < contents_rows, "Collision contents table exceeds native byte index");
                add32(masks, mask);
            }
            return found->second;
        };
        using Property = std::tuple<std::uint8_t, std::uint8_t, std::uint32_t>; // surface type, contents row, name
        std::map<Property, std::uint32_t> property_index;
        for (std::size_t row = 0; row < properties.size() / property_bytes; ++row)
            property_index.emplace(Property{properties[row * property_bytes + 2], properties[row * property_bytes + 3],
                                            u32(properties, row * property_bytes + 4)},
                                   std::uint32_t(row));
        for (std::size_t m = 0; m < compiled.size(); ++m)
        {
            const auto &from = compiled[m].image.lumps;
            const auto &own = from[0x0e].bytes;
            const auto contents = [&](std::size_t row) { return mask_row(u32(from[0x10].bytes, row * 4)); };
            std::map<std::uint32_t, std::uint32_t> used;
            const auto property = [&](std::uint32_t row) {
                if (const auto found = used.find(row); found != used.end())
                    return found->second;
                const auto &table = from[0x11].bytes;
                const auto at = std::size_t(row) * property_bytes;
                const Property key{table.at(at + 2), contents(table.at(at + 3)),
                                   names.add(Names::read(from[0x0f].bytes, u32(table, at + 4)))};
                const auto rows = properties.size() / property_bytes;
                const auto [found, added] = property_index.try_emplace(key, std::uint32_t(rows));
                if (added)
                {
                    need(rows < property_rows, "Collision surface property index exceeds native12-bit header");
                    properties.insert(properties.end(), {table[at], table[at + 1], std::get<0>(key), std::get<1>(key)});
                    add32(properties, std::get<2>(key));
                }
                return used.emplace(row, found->second).first->second;
            };
            const auto node_base = row32(nodes.size() / node_bytes), leaf_base = row32(leaves.size() / 4),
                       vertex_base = row32(positions.size() / point_bytes);
            const auto collision_start = std::size_t(u32(own, 40)) * point_bytes;
            need(collision_start <= from[0x03].bytes.size(), "Brush model collision points are missing");
            positions.insert(positions.end(), from[0x03].bytes.begin() + std::ptrdiff_t(collision_start),
                             from[0x03].bytes.end());
            auto tree = from[0x12].bytes;
            for (std::size_t at = 0; at < tree.size(); at += node_bytes)
                tree.at(at + 48) = contents(tree.at(at + 48));
            auto words = from[0x13].bytes;
            const auto packed = words.size() / 4 - compiled[m].instance_words;
            for (std::size_t word = 0; word < packed;)
            {
                const auto header = u32(words, word * 4);
                set32(words, word * 4, (header & ~0xfffu) | property(header & 0xfffu));
                word += 2 + ((header >> 12) & 15);
            }
            nodes.insert(nodes.end(), tree.begin(), tree.end());
            leaves.insert(leaves.end(), words.begin(), words.end());
            add_point(models, compiled[m].bounds.minimum);
            add_point(models, compiled[m].bounds.maximum);
            add32(models, ranges[m].first);
            add32(models, ranges[m].count);
            add32(models, node_base);
            add32(models, leaf_base);
            add32(models, vertex_base);
            add32(models, 0); // float points
            models.insert(models.end(), own.begin() + 48, own.begin() + 64); // tree origin and scale
            report.collision_nodes += tree.size() / node_bytes;
        }
        report.models = compiled.size();
        need(sorts.size() / sort_bytes <= mesh_rows, "Mesh count exceeds the 16-bit material-sort reference");
        need(leading_model_rows(models) == compiled.size() + 1, "Brush model rows were not written completely");
        set32(next.lumps[0x7b].bytes, 32, std::uint32_t(compiled.size() + 1));

        // Props that ride an entity: 1 parent row each, ascending by prop.
        std::map<std::size_t, std::size_t> riders;
        for (std::size_t m = 0; m < input.models.size(); ++m)
            for (const auto prop : input.models[m].props)
                riders.emplace(prop, m);
        if (!riders.empty())
        {
            auto &game = next.lumps[0x23].bytes;
            const auto counts = 24 + std::size_t(u32(game, 20)) * 128;
            const auto rows = u32(game, counts);
            const auto parents = counts + 12 + std::size_t(rows) * 64;
            need(rows == props.instances.size() && u32(game, parents) == 0 && game.size() == parents + 4,
                 "Static props must be written without parents before the brush models");
            set32(game, parents, row32(riders.size()));
            for (const auto &[prop, m] : riders)
            {
                for (const auto value : ride_transform(props.instances[prop], input.models[m].placement))
                    add_float(game, value);
                add32(game, input.models[m].row);
                add32(game, row32(prop));
                add32(game, 0), add32(game, 0);
            }
            set32(game, 16, row32(u32(game, 16) + riders.size() * parent_bytes));
            report.props = riders.size();
        }
        image = std::move(next);
        output = std::move(report);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
void append_brush_entities(const BrushModelInput &input, Document &document)
{
    for (const auto &model : input.models)
    {
        auto entity = model.entity;
        entity.brushes.clear();
        entity.set_property("model", "*" + std::to_string(model.row));
        entity.set_property("origin", point_text(model.placement.origin));
        document.entities.push_back(std::move(entity));
    }
}
bool has_brush_models(const Container &image)
{
    return leading_model_rows(image.lumps[0x0e].bytes) > 1;
}
bool world_without_brush_models(const Container &image, Container &output, std::string &error)
{
    error.clear();
    try
    {
        Container next = image;
        auto &models = next.lumps[0x0e].bytes;
        const auto rows = leading_model_rows(models);
        need(rows, "Map file requires a 64-byte world model");
        keep_probe_parents(next, 1);
        const std::size_t world = u32(models, 28), all = next.lumps[0x50].bytes.size() / mesh_bytes;
        need(u32(models, 24) == 0 && world <= all, "The world must own the first meshes");
        // Where the brush models start in every table they were appended to.
        std::map<unsigned, std::size_t> starts;
        const auto starts_at = [&](unsigned id, std::size_t row) {
            const auto [found, added] = starts.try_emplace(id, row);
            if (!added)
                found->second = std::min(found->second, row);
        };
        std::size_t sort_end = 0;
        const auto &meshes = next.lumps[0x50].bytes, &sorts = next.lumps[0x52].bytes;
        for (std::size_t mesh = 0; mesh < world; ++mesh)
            sort_end = std::max<std::size_t>(sort_end, std::size_t(u16(meshes, mesh * mesh_bytes + 22)) + 1);
        for (std::size_t mesh = world; mesh < all; ++mesh)
        {
            const auto at = mesh * mesh_bytes, sort = std::size_t(u16(meshes, at + 22));
            need(sort >= sort_end, "A brush model shares a material sort with the world");
            const auto profile = vertex_profile47(u32(meshes, at + 24));
            const auto &vertices = next.lumps[profile.lump].bytes;
            const std::size_t base = u32(sorts, sort * sort_bytes + 8), first = u32(meshes, at),
                              count = std::size_t(u16(meshes, at + 4)) * 3;
            starts_at(0x4f, first);
            if (const auto page = u16(sorts, sort * sort_bytes + 2); page != no_page)
                starts_at(0x53, page);
            for (std::size_t i = 0; i < count; ++i)
            {
                const auto vertex = base + u16(next.lumps[0x4f].bytes, (first + i) * 2);
                starts_at(profile.lump, vertex);
                starts_at(0x03, u32(vertices, vertex * profile.stride));
                starts_at(0x1e, u32(vertices, vertex * profile.stride + 4));
                if (profile.tangent_offset)
                    starts_at(0x1e, u32(vertices, vertex * profile.stride + profile.tangent_offset) & 0x7fffffffu);
            }
        }
        for (std::size_t m = 1; m < rows; ++m)
        {
            const auto at = m * model_bytes;
            need(!(u32(models, at + 44) & 1), "Brush model collision must use float points");
            starts_at(0x12, u32(models, at + 32));
            starts_at(0x13, u32(models, at + 36));
            starts_at(0x03, u32(models, at + 40));
        }
        // Lightmap data has the sizes of its pages.
        if (const auto page = starts.find(0x53); page != starts.end())
        {
            const auto headers = next.lumps[0x53].bytes;
            need(page->second * page_row_bytes <= headers.size(), "Brush model lightmap page is missing");
            std::size_t sky = 0;
            for (std::size_t p = 0; p < page->second; ++p)
                sky += std::size_t(u16(headers, p * page_row_bytes + 4)) * u16(headers, p * page_row_bytes + 6) * 8;
            const auto realtime =
                realtime_lightmap_bytes(std::span(headers).first(page->second * page_row_bytes)).full;
            if (!next.lumps[0x62].bytes.empty())
                starts_at(0x62, sky);
            if (!next.lumps[0x69].bytes.empty())
                starts_at(0x69, realtime);
        }
        const auto row_size = [](unsigned id) -> std::size_t {
            switch (id)
            {
            case 0x4f: return 2;
            case 0x03:
            case 0x1e: return point_bytes;
            case 0x12: return node_bytes;
            case 0x13: return 4;
            case 0x53: return page_row_bytes;
            case 0x62:
            case 0x69: return 1;
            default: break;
            }
            for (std::uint32_t bits = 0; bits <= lit_vertex_bits; bits += 0x200)
                if (vertex_profile47(bits).lump == id)
                    return vertex_profile47(bits).stride;
            throw std::runtime_error("Brush model table has no known row size");
        };
        for (const auto &[id, row] : starts)
        {
            auto &bytes = next.lumps[id].bytes;
            need(row <= bytes.size() / row_size(id), "Brush model data starts outside its table");
            bytes.resize(row * row_size(id));
        }
        next.lumps[0x50].bytes.resize(world * mesh_bytes);
        next.lumps[0x51].bytes.resize(world * sizeof(MeshBoundsRow));
        if (all != world)
            next.lumps[0x52].bytes.resize(sort_end * sort_bytes);
        models.resize(model_bytes);
        set32(next.lumps[0x7b].bytes, 32, 1);
        if (auto &game = next.lumps[0x23].bytes; game.size() > 24)
        {
            const auto counts = 24 + std::size_t(u32(game, 20)) * 128;
            const auto parents = counts + 12 + std::size_t(u32(game, counts)) * 64;
            const auto extra = std::size_t(u32(game, parents)) * parent_bytes;
            need(game.size() == parents + 4 + extra, "Static prop parent table length mismatch");
            set32(game, parents, 0);
            set32(game, 16, std::uint32_t(u32(game, 16) - extra));
            game.resize(parents + 4);
        }
        output = std::move(next);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
