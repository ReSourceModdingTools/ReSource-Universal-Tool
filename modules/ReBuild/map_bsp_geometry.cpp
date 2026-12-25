// Original ReSource BSP encoder, authored from documented field contracts.
// SPDX-License-Identifier: MIT
// Admitted-profile limits: tests/map_bsp_geometry_tests.cpp.
//
// Field-contract inventory (read-only local source review, no engine executed):
// apex_legends.h:329-453 defines texture16, model64,
// bounds24+metadata16 BVH64, unlit20, mesh28, material-sort 12 records.
// apex_legends/apex_legends_bsp.cpp:98-131 combines render/collision float3
// vertices in lump03, then writes world model/collision/normal lumps.
// apex_legends/apex_legends_meshes.cpp:47-142 supplies mesh-relative indices,
// vertex-type1/unlit, unknown fields, 0xFFFFFF00 sentinel, center/extent bounds.
// apex_legends/apex_legends_collisions.cpp:285-313 explicitly packs WORLD
// [lower0..3,upper0..3] axis vectors; :363-410 gives float type4 leaf words
// and collision winding reversal; :1137-1148 assigns model origin/scale/base.
// lump_names.h:165-208
// maps lump IDs; games.h:73,80 supplies UNLIT0x400 / CONTENTS_SOLID1.
// BVH4 collision layout: grouped lower/upper vectors and float type4 decoder.
// Checked for model collision, not yet for world loading.
// Independent literal four-child tests guard the byte order; native-world
// runtime acceptance remains explicitly unverified.
#include "formats/map_bsp.hpp"
#include "modules/ReBuild/map_flat_collision.hpp"
#include "modules/ReBuild/map_tool_contents.hpp"
#include "modules/ReBuild/map_water_candidate_validate.hpp"
#include "foundation/map_bsp_vertex_profile.hpp"
#include "formats/rb_ai_navigation.hpp"
#include "modules/ReBuild/map_compiler/original_helpers/collision_hull_tree.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>
#include <unordered_map>
#include <map>
#include <set>
#include <functional>

namespace rsr::map::bsp
{
namespace
{
// rBSP collision record field widths (format facts, not budgets).
struct CollisionFieldWidths
{
    static constexpr std::size_t contents_indices = 256;         // u8 contents-mask index in each collision leaf
    static constexpr std::size_t surface_properties = 4096;      // 12-bit surface property index in the polygon header
    static constexpr std::size_t mesh_indices = 65535;           // u16 material-sort reference in a mesh
    static constexpr std::size_t float_vertex_base = 65535;      // u16 float vertex base in the leaf header
    static constexpr std::uint32_t polygon_vertex_delta = 0x7ff; // 11-bit per-polygon vertex delta
};
// Engine limits of the render tables.
struct RenderTableLimits
{
    static constexpr std::size_t texture_records = 2048;       // lump 0x02 rows, one more is a fatal error
    static constexpr std::size_t material_sorts = 129 * 64;    // sort bitset on the stack, not checked by the engine
    static constexpr std::size_t vertex_offset = 0x1000000;    // sort vertexOffset, higher bits overlap the type bits
};
// Largest |coordinate| a compiled world admits (foundation/profiles/rebuild/ai-navigation.json world_extent).
double world_extent()
{
    return ai_navigation_profile().extent;
}
constexpr std::array<std::size_t, 15> owned = {0x02, 0x03, 0x0e, 0x0f, 0x10, 0x11, 0x12, 0x13,
                                               0x1e, 0x23, 0x47, 0x4f, 0x50, 0x51, 0x52};
constexpr std::uint32_t unlit_flag = 0x400;
static_assert(vertex_profile47(unlit_flag).lump == 0x47 && vertex_profile47(unlit_flag).stride == 20);
struct Writer
{
    std::vector<std::uint8_t> &out;
    std::size_t &total;
    std::size_t limit;
    // One budget check and one append per field instead of per byte. A field
    // that would cross the budget throws exactly as the per-byte path did
    // (staged output is discarded on any throw).
    void put(const std::uint8_t *data, std::size_t count)
    {
        if (total > limit || limit - total < count)
            throw std::runtime_error("BSP geometry byte budget exceeded");
        out.insert(out.end(), data, data + count);
        total += count;
    }
    void u8(std::uint8_t v)
    {
        put(&v, 1);
    }
    void u16(std::uint16_t v)
    {
        const std::uint8_t b[2] = {static_cast<std::uint8_t>(v), static_cast<std::uint8_t>(v >> 8)};
        put(b, 2);
    }
    void u32(std::uint32_t v)
    {
        const std::uint8_t b[4] = {static_cast<std::uint8_t>(v), static_cast<std::uint8_t>(v >> 8),
                                   static_cast<std::uint8_t>(v >> 16), static_cast<std::uint8_t>(v >> 24)};
        put(b, 4);
    }
    void f32(double value)
    {
        if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max())
            throw std::runtime_error("Value cannot be represented as finite BSP float32");
        u32(std::bit_cast<std::uint32_t>(static_cast<float>(value)));
    }
    void vec(Vec3 v)
    {
        f32(v.x);
        f32(v.y);
        f32(v.z);
    }
};
CompileBounds empty_bounds()
{
    double inf = std::numeric_limits<double>::infinity();
    return {{inf, inf, inf}, {-inf, -inf, -inf}};
}
void extend(CompileBounds &b, Vec3 v)
{
    b.minimum = {std::min(b.minimum.x, v.x), std::min(b.minimum.y, v.y), std::min(b.minimum.z, v.z)};
    b.maximum = {std::max(b.maximum.x, v.x), std::max(b.maximum.y, v.y), std::max(b.maximum.z, v.z)};
}
Vec3 float_position(Vec3 v)
{
    return {static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)};
}
// Smallest power of 2 with which the signed 16-bit node bounds reach radius.
float collision_step(double radius)
{
    float step = 1;
    while (double(step) * 32000 < radius)
        step *= 2;
    return step;
}
std::string surface_name(std::string name)
{
    if (name.rfind("textures/", 0) == 0)
        name.erase(0, 9);
    if (name.empty() || name.size() > 4096)
        throw std::runtime_error("Invalid BSP material name");
    for (char &c : name)
    {
        if (static_cast<unsigned char>(c) < 32)
            throw std::runtime_error("Control character in BSP material name");
        if (c == '/')
            c = '\\';
    }
    return name;
}
struct Leaf
{
    CompileBounds bounds;
    std::uint32_t offset, contents;
};
struct EdgeKey
{
    ObjectId object;
    std::array<std::uint32_t, 6> coordinates;
    auto operator<=>(const EdgeKey &) const = default;
};
struct EdgeUse
{
    EdgeKey key;
    bool direction;
};
std::vector<unsigned> collision_feature_masks(const CompileResult &scene, std::vector<ObjectId> *open_shapes = nullptr)
{
    // Flat sorted edge records instead of a node-per-edge hash map: one
    // allocation, cache-linear grouping. Rejection set is identical: any key
    // used by 3+ triangle edges, or by 2 edges with the same direction.
    std::vector<EdgeUse> edges;
    edges.reserve(scene.world_triangles.size() * 3);
    // Native hull face tests require strictly interior contact. A ray can hit
    // a shared edge/vertex while a player hull needs its feature fallback.
    // These are independent triangle leaves, not merged polygon faces: keep
    // every edge/vertex enabled, including coplanar grid seams and diagonals.
    std::vector<unsigned> masks(scene.world_triangles.size(), 7);
    auto key_point = [](Vec3 p) {
        auto bits = [](double v) {
            float f = static_cast<float>(v);
            return f == 0 ? 0u : std::bit_cast<std::uint32_t>(f);
        };
        return std::array<std::uint32_t, 3>{bits(p.x), bits(p.y), bits(p.z)};
    };
    for (std::size_t i = 0; i < scene.world_triangles.size(); ++i)
    {
        auto &triangle = scene.world_triangles[i];
        for (unsigned edge = 0; edge < 3; ++edge)
        {
            auto a = key_point(triangle.vertices[edge].position),
                 b = key_point(triangle.vertices[(edge + 1) % 3].position);
            bool direction = a < b;
            if (!direction)
                std::swap(a, b);
            edges.push_back({EdgeKey{triangle.object, {a[0], a[1], a[2], b[0], b[1], b[2]}}, direction});
        }
    }
    std::sort(edges.begin(), edges.end(), [](const EdgeUse &x, const EdgeUse &y) { return x.key < y.key; });
    for (std::size_t i = 0; i < edges.size();)
    {
        auto end = i + 1;
        while (end < edges.size() && edges[end].key == edges[i].key)
            ++end;
        // Native collision stores independent triangle leaves, so open, shared or flipped edges are
        // not a format limit: report the object once and keep its collision.
        if ((end - i > 2 || (end - i == 2 && edges[i].direction == edges[i + 1].direction)) && open_shapes &&
            (open_shapes->empty() || open_shapes->back() != edges[i].key.object) &&
            std::find(open_shapes->begin(), open_shapes->end(), edges[i].key.object) == open_shapes->end())
            open_shapes->push_back(edges[i].key.object);
        i = end;
    }
    return masks;
}
}
std::vector<std::size_t> render_triangle_order(const CompileResult &scene)
{
    std::vector<std::size_t> order;
    order.reserve(scene.world_triangles.size());
    for (std::size_t t = 0; t < scene.world_triangles.size(); ++t)
    {
        const auto material = scene.world_triangles[t].material;
        if (material < scene.materials.size() && scene.materials[material].drawn)
            order.push_back(t);
    }
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        return scene.world_triangles[a].material < scene.world_triangles[b].material;
    });
    return order;
}
void match_surface_flags(Container &image)
{
    const auto &textures = image.lumps[0x02].bytes, &names = image.lumps[0x0f].bytes;
    auto &properties = image.lumps[0x11].bytes;
    const auto read = [](const std::vector<std::uint8_t> &b, std::size_t at) {
        return std::uint32_t(b[at]) | std::uint32_t(b[at + 1]) << 8 | std::uint32_t(b[at + 2]) << 16 |
               std::uint32_t(b[at + 3]) << 24;
    };
    // Names compare without case, as the engine resolves them.
    const auto name = [&](std::uint32_t at) {
        std::string out;
        for (std::size_t i = at; i < names.size() && names[i]; ++i)
            out += names[i] >= 'a' && names[i] <= 'z' ? char(names[i] - 'a' + 'A') : char(names[i]);
        return out;
    };
    std::vector<std::string> texture_names;
    std::unordered_map<std::string, std::size_t> first;
    for (std::size_t i = 0; (i + 1) * 16 <= textures.size(); ++i)
    {
        texture_names.push_back(name(read(textures, i * 16)));
        first.try_emplace(texture_names.back(), i);
    }
    for (std::size_t row = 0; (row + 1) * 8 <= properties.size(); ++row)
    {
        const auto wanted = name(read(properties, row * 8 + 4));
        // The first rows follow the texture table; 2 records can share a name (a decal and a solid surface).
        auto at = row;
        if (row >= texture_names.size() || texture_names[row] != wanted)
        {
            const auto found = first.find(wanted);
            if (found == first.end())
                continue;
            at = found->second;
        }
        const auto flags = read(textures, at * 16 + 12);
        properties[row * 8] = std::uint8_t(flags);
        properties[row * 8 + 1] = std::uint8_t(flags >> 8);
    }
}
bool emit_geometry(const CompileResult &scene, Container &image, GeometryInfo &info, std::string &error,
                   GeometryOptions options)
{
    error.clear();
    try
    {
        if (!scene.success)
            throw std::runtime_error("Cannot emit BSP from unsuccessful CompileResult");
        for (const auto &blend : scene.terrain_blends)
            // Unbound pairs were already resolved per triangle to their strongest layer by CompileScene
            // (with a warning); only triangles with a bound blend material consume the weight through COLOR.a.
            if (blend.material_slots.size() > 1 && blend.provider_bound)
            {
                if (!options.native32_blend_staging)
                    throw std::runtime_error(
                        "Painted two-layer terrain requires the native32 baked world path; unlit20 output cannot bind "
                        "its COLOR.a blend input");
            }
        if (image.version != 47 || image.max_lump != 127)
            throw std::runtime_error("Geometry profile requires BSP version 47 with 128 lumps");
        if (!options.max_render_triangles_per_mesh || options.max_render_triangles_per_mesh > 21845)
            throw std::runtime_error("Invalid render-mesh triangle limit");
        if (!options.max_output_bytes || options.max_output_bytes > 0x7fffffffu)
            throw std::runtime_error("Invalid BSP geometry byte budget");
        if (scene.world_triangles.empty() && scene.clip_triangles.empty())
            throw std::runtime_error("Geometry profile requires world triangles");
        if (scene.materials.empty() || scene.materials.size() > RenderTableLimits::texture_records)
            throw std::runtime_error("Map needs 1 to " + std::to_string(RenderTableLimits::texture_records) +
                                     " materials (engine limit), it has " + std::to_string(scene.materials.size()));
        Container staged;
        GeometryInfo result;
        result.world_bounds = empty_bounds();
        std::size_t bytes = 0;
        auto writer = [&](std::size_t lump) {
            return Writer{staged.lumps[lump].bytes, bytes, options.max_output_bytes};
        };
        auto positions = writer(0x03), normals = writer(0x1e), vertices = writer(0x47), indices = writer(0x4f),
             meshes = writer(0x50), mesh_bounds = writer(0x51), sorts = writer(0x52), textures = writer(0x02),
             names = writer(0x0f), properties = writer(0x11), contents = writer(0x10);
        std::vector<std::uint32_t> name_offsets;
        std::unordered_map<std::string, std::uint32_t> name_index;
        auto intern_name = [&](const std::string &name) {
            auto found = name_index.find(name);
            if (found != name_index.end())
                return found->second;
            auto offset = static_cast<std::uint32_t>(staged.lumps[0x0f].bytes.size());
            for (unsigned char c : name)
                names.u8(c);
            names.u8(0);
            name_index.emplace(name, offset);
            return offset;
        };
        for (auto &material : scene.materials)
        {
            // Width and height are 32-bit fields in the textures lump; only 0 (no texture) is invalid.
            if (!material.width || !material.height)
                throw std::runtime_error("Invalid BSP material dimensions");
            auto name = surface_name(material.name);
            auto offset = intern_name(name);
            for (char &c : name)
                if (c >= 'a' && c <= 'z')
                    c = static_cast<char>(c - 'a' + 'A');
            name_offsets.push_back(intern_name(name));
            textures.u32(offset);
            textures.u32(material.width);
            textures.u32(material.height);
            textures.u32(unlit_flag);
        }
        std::vector<std::uint32_t> content_masks{1};
        auto content_index = [&](std::uint32_t mask) {
            auto found = std::find(content_masks.begin(), content_masks.end(), mask);
            if (found != content_masks.end())
                return static_cast<std::uint8_t>(found - content_masks.begin());
            if (content_masks.size() >= CollisionFieldWidths::contents_indices)
                throw std::runtime_error("Collision contents table exceeds native byte index");
            content_masks.push_back(mask);
            return static_cast<std::uint8_t>(content_masks.size() - 1);
        };
        for (std::size_t i = 0; i < name_offsets.size(); ++i)
        {
            properties.u16(static_cast<std::uint16_t>(unlit_flag));
            properties.u8(scene.materials[i].surface_id);
            properties.u8(0);
            properties.u32(name_offsets[i]);
        }
        // (material, surface type, contents mask) -> property row; lookup only, so a hash map
        // keyed by the packed values replaces the ordered tree. Materials number at most 2048 (checked above).
        auto property_key = [](std::uint32_t material, std::uint8_t surface, std::uint32_t mask) {
            return (std::uint64_t(material) << 40) | (std::uint64_t(surface) << 32) | mask;
        };
        std::unordered_map<std::uint64_t, std::uint32_t> property_index;
        property_index.reserve(name_offsets.size() * 2);
        for (std::uint32_t i = 0; i < name_offsets.size(); ++i)
            property_index.emplace(property_key(i, scene.materials[i].surface_id, 1u), i);
        auto collision_property = [&](const CompileTriangle &triangle) {
            if (!valid_gameplay_contents(triangle.gameplay_contents))
                throw std::runtime_error("Unknown authored gameplay contents bits");
            auto mask = triangle_contents(triangle);
            if (triangle.material >= name_offsets.size())
                throw std::runtime_error("Collision material index out of bounds");
            const auto surface = triangle_surface_id(scene.materials[triangle.material], triangle);
            auto identity = property_key(triangle.material, surface, mask);
            auto found = property_index.find(identity);
            if (found != property_index.end())
                return found->second;
            for (std::size_t i = 0; mask != 1u && i < name_offsets.size(); ++i)
                if (i != triangle.material && name_offsets[i] == name_offsets[triangle.material])
                    throw std::runtime_error("Restricted collision needs unambiguous canonical material names");
            auto row = staged.lumps[0x11].bytes.size() / 8;
            if (row >= CollisionFieldWidths::surface_properties)
                throw std::runtime_error("Collision surface property index exceeds native12-bit header");
            properties.u16(static_cast<std::uint16_t>(unlit_flag));
            properties.u8(surface);
            properties.u8(content_index(mask));
            properties.u32(name_offsets[triangle.material]);
            property_index.emplace(identity, static_cast<std::uint32_t>(row));
            return static_cast<std::uint32_t>(row);
        };
        const auto check_triangle = [&](const CompileTriangle &triangle) {
            if (!triangle.object || triangle.material >= scene.materials.size())
                throw std::runtime_error("Triangle object/material index out of bounds");
            (void)collision_property(triangle);
            // Legacy map face flags are not encoded: contents come from gameplay_contents. CompileScene
            // clears them with a warning, so they never block a build here.
            for (auto &vertex : triangle.vertices)
            {
                if (!std::isfinite(vertex.position.x) || !std::isfinite(vertex.position.y) ||
                    !std::isfinite(vertex.position.z) || std::abs(vertex.position.x) > world_extent() ||
                    std::abs(vertex.position.y) > world_extent() || std::abs(vertex.position.z) > world_extent() ||
                    !std::isfinite(length(vertex.normal)) || std::abs(length(vertex.normal) - 1) > 1e-4 ||
                    !std::isfinite(vertex.uv[0]) || !std::isfinite(vertex.uv[1]))
                    throw std::runtime_error("A surface of object #" + std::to_string(triangle.object) +
                                             " lies outside the largest area the game map format can store, or has "
                                             "an invalid point. Fix: move it closer to the map center.");
            }
            // CompileScene drops slivers that collapse at float32 with a warning; reaching here is a RUT bug.
            auto a = float_position(triangle.vertices[0].position), b = float_position(triangle.vertices[1].position),
                 c = float_position(triangle.vertices[2].position);
            if (length(cross(b - a, c - a)) < 1e-8)
                throw std::runtime_error("RUT kept a surface of object #" + std::to_string(triangle.object) +
                                         " that is too thin to store. This is a RUT bug, not your map.");
        };
        for (const auto &triangle : scene.world_triangles)
            check_triangle(triangle);
        if (options.emit_collision)
            for (const auto &triangle : scene.clip_triangles)
                check_triangle(triangle);
        {
            // Render streams have exact per-vertex sizes; reserve once so large
            // worlds do not regrow and copy these lumps repeatedly.
            const auto render_vertices = scene.world_triangles.size() * 3;
            staged.lumps[0x03].bytes.reserve(std::min(render_vertices * 12, options.max_output_bytes));
            staged.lumps[0x1e].bytes.reserve(std::min(render_vertices * 12, options.max_output_bytes));
            staged.lumps[0x47].bytes.reserve(std::min(render_vertices * 20, options.max_output_bytes));
            staged.lumps[0x4f].bytes.reserve(std::min(render_vertices * 2, options.max_output_bytes));
        }
        // Vertex base of the shared sort each material has open, as merge_render_batches folds the sorts below.
        std::map<std::uint32_t, std::size_t> shared_sorts;
        std::size_t shared_sort_count = 0;
        std::vector<std::array<float, 3>> mesh_points;
        // Tool surfaces (not the unassigned placeholder) are collision and navigation only, as tool faces are in the
        // engine: no render mesh, but they still bound the world.
        for (const auto &triangle : scene.world_triangles)
            if (!scene.materials[triangle.material].drawn)
                for (const auto &v : triangle.vertices)
                    extend(result.world_bounds, float_position(v.position));
        if (options.emit_collision)
            for (const auto &triangle : scene.clip_triangles)
                for (const auto &v : triangle.vertices)
                    extend(result.world_bounds, float_position(v.position));
        // The analysis route binds its meshes to source meshes, whose order the source map sets.
        auto order = render_triangle_order(scene);
        if (!options.emit_collision)
            std::sort(order.begin(), order.end());
        for (std::size_t first = 0; first < order.size();)
        {
            auto material = scene.world_triangles[order[first]].material;
            const auto object = scene.world_triangles[order[first]].object;
            // A mesh is one unbroken run of scene triangles, so sorting by material does not join distant surfaces.
            std::size_t end = first + 1;
            while (end < order.size() && end - first < options.max_render_triangles_per_mesh &&
                   order[end] == order[end - 1] + 1 && scene.world_triangles[order[end]].material == material &&
                   (!options.preserve_object_boundaries || scene.world_triangles[order[end]].object == object))
                ++end;
            if (result.meshes.size() >= CollisionFieldWidths::mesh_indices)
                throw std::runtime_error("Mesh count exceeds the 16-bit material-sort reference");
            auto mesh_index = static_cast<std::uint16_t>(result.meshes.size());
            auto count = end - first;
            auto vertex_offset = static_cast<std::uint32_t>(result.render_vertices);
            auto index_offset = static_cast<std::uint32_t>(staged.lumps[0x4f].bytes.size() / 2);
            if (options.emit_collision)
            {
                // Native route only: a port replaces its vertex streams later and is checked when its sorts are merged.
                if (vertex_offset >= RenderTableLimits::vertex_offset)
                    throw std::runtime_error("Render vertices exceed the engine's 24-bit material-sort vertex offset");
                const auto [open, added] = shared_sorts.try_emplace(material, vertex_offset);
                if (added || vertex_offset + count * 3 - 1 - open->second > 65535)
                {
                    open->second = vertex_offset;
                    if (++shared_sort_count > RenderTableLimits::material_sorts)
                        throw std::runtime_error("Map exceeds the engine limit of " +
                                                 std::to_string(RenderTableLimits::material_sorts) +
                                                 " material sorts; use fewer materials or less render geometry");
                }
            }
            CompileBounds bounds = empty_bounds();
            mesh_points.clear();
            // S3 front faces run clockwise against their stored outward normal.
            // Keep canonical vertex/UV order for lightmap chart association and
            // reverse only the draw indices. The user-confirmed room BSP has
            // this negative cross-product/normal sign for all 72 triangles.
            constexpr std::array<unsigned, 3> native_draw_order{0, 2, 1};
            for (std::size_t triangle = first; triangle < end; ++triangle)
            {
                const auto &source = scene.world_triangles[order[triangle]];
                for (std::size_t j = 0; j < 3; ++j)
                {
                    auto &v = source.vertices[j];
                    auto p = float_position(v.position);
                    positions.vec(p);
                    normals.vec(v.normal);
                    vertices.u32(static_cast<std::uint32_t>(result.render_vertices));
                    vertices.u32(static_cast<std::uint32_t>(result.render_vertices));
                    vertices.f32(v.uv[0]);
                    vertices.f32(v.uv[1]);
                    vertices.u32(std::uint32_t(v.color[0]) | std::uint32_t(v.color[1]) << 8 |
                                 std::uint32_t(v.color[2]) << 16 |
                                 std::uint32_t(compile_vertex_alpha(source, j)) << 24);
                    indices.u16(static_cast<std::uint16_t>((triangle - first) * 3 + native_draw_order[j]));
                    ++result.render_vertices;
                    extend(bounds, p);
                    mesh_points.push_back({float(p.x), float(p.y), float(p.z)});
                    extend(result.world_bounds, p);
                }
            }
            // The analysis route (no collision) addresses source triangles by index position, so its lists are padded
            // when its sorts are merged.
            if (options.emit_collision)
                for (auto n = count * 3; n < mesh_index_rows(count); ++n)
                    indices.u16(static_cast<std::uint16_t>((count - 1) * 3 + native_draw_order[2]));
            // Model-local material sort: every mesh starts at its own vertex base.
            sorts.u16(static_cast<std::uint16_t>(material));
            sorts.u16(0xffff);
            sorts.u16(0);
            sorts.u16(static_cast<std::uint16_t>(count * 3 - 1)); // last vertex, relative to the vertex offset
            sorts.u32(vertex_offset);
            // The S3 mesh loader reads uint16 first/last-offset at bytes
            // 6/8, then
            // builds its own vertex-run metadata. Offset8 is inclusive N-1;
            // its run advances only when bound < current vertex. These fields
            // are NOT uint32 at 6/10.
            meshes.u32(index_offset);
            meshes.u16(static_cast<std::uint16_t>(count));
            meshes.u16(0);
            meshes.u16(static_cast<std::uint16_t>(count * 3 - 1));
            meshes.u32(0);
            meshes.u16(1);
            meshes.u16(0);
            meshes.u32(0xffffff00);
            meshes.u16(mesh_index);
            meshes.u32(unlit_flag);
            const auto bounds_row = std::bit_cast<std::array<std::uint8_t, sizeof(MeshBoundsRow)>>(
                mesh_bounds_row(mesh_points, [](const auto &p) -> const auto & { return p; }));
            mesh_bounds.put(bounds_row.data(), bounds_row.size());
            // first_triangle is the render triangle index (index offset / 3). The material order, skipped editor-role
            // runs and the padding of odd meshes make it differ from the scene triangle index.
            result.meshes.push_back({bounds, std::size_t(index_offset) / 3, count, material});
            first = end;
        }

        for (const auto &triangle : scene.decal_triangles)
        {
            if (!triangle.object || triangle.material >= scene.materials.size())
                throw std::runtime_error("Decal object/material index out of bounds");
            for (const auto &vertex : triangle.vertices)
            {
                const auto p = vertex.position;
                for (double value : {p.x, p.y, p.z})
                    if (!std::isfinite(value) || std::abs(value) > world_extent())
                        throw std::runtime_error("Decal world bounds exceed finite coordinate limits");
                extend(result.world_bounds, float_position(p));
            }
        }
        for (const auto &water : scene.water_volumes)
        {
            if (!water.object || water.material >= scene.materials.size())
                throw std::runtime_error("Water object/material index out of bounds");
            const auto lo = water.bounds.minimum, hi = water.bounds.maximum;
            for (double value : {lo.x, lo.y, lo.z, hi.x, hi.y, hi.z})
                if (!std::isfinite(value) || std::abs(value) > world_extent() || double(float(value)) != value)
                    throw std::runtime_error("Water bounds require finite exact float32 coordinates");
            if (lo.x >= hi.x || lo.y >= hi.y || lo.z >= hi.z)
                throw std::runtime_error("Water volume must have positive extent");
            extend(result.world_bounds, lo);
            extend(result.world_bounds, hi);
        }
        if (!scene.water_volumes.empty())
        {
            // Cell BSP queries terminate even outside the finite world AABB.
            // Keep every fluid strictly inside a dry boundary shell so an
            // exterior query cannot inherit a wet extreme leaf indefinitely.
            auto pad = [&](double value, bool lower) {
                const float next =
                    std::nextafter(static_cast<float>(value), lower ? -std::numeric_limits<float>::infinity()
                                                                    : std::numeric_limits<float>::infinity());
                const double expanded = lower ? std::min(value - 1., double(next)) : std::max(value + 1., double(next));
                const float packed = static_cast<float>(expanded);
                if (!std::isfinite(packed) || std::abs(packed) > world_extent())
                    throw std::runtime_error("Water requires a dry envelope inside supported world coordinate limits");
                return double(packed);
            };
            for (unsigned axis = 0; axis < 3; ++axis)
            {
                double *low = axis == 0   ? &result.world_bounds.minimum.x
                              : axis == 1 ? &result.world_bounds.minimum.y
                                          : &result.world_bounds.minimum.z;
                double *high = axis == 0   ? &result.world_bounds.maximum.x
                               : axis == 1 ? &result.world_bounds.maximum.y
                                           : &result.world_bounds.maximum.z;
                bool wet_low = false, wet_high = false;
                for (const auto &water : scene.water_volumes)
                {
                    const auto &a = water.bounds.minimum;
                    const auto &b = water.bounds.maximum;
                    wet_low |= (axis == 0 ? a.x : axis == 1 ? a.y : a.z) == *low;
                    wet_high |= (axis == 0 ? b.x : axis == 1 ? b.y : b.z) == *high;
                }
                if (wet_low)
                    *low = pad(*low, true);
                if (wet_high)
                    *high = pad(*high, false);
            }
            result.warnings.push_back(
                "Base geometry includes fluid extents and a dry boundary envelope but no solid water triangles; the "
                "separate water compiler must supply fluid collision, spatial and rendering records");
        }
        std::vector<Leaf> leaves;
        auto leaf_data = writer(0x13);
        std::uint32_t collision_start = 0;
        Vec3 bvh_origin{};
        float bvh_quantum = 1;
        // 6 inward faces, collision only. They stay one collision step inside the limit: the end point of a long trace is
        // rounded, and it must not pass the limit.
        const auto close_world = [&](std::vector<Leaf> &tree, Writer &words) {
            const auto &shell = world_shell();
            if (shell.material.empty())
                throw std::runtime_error("RUT's tool surface profile has no world_shell, so the map cannot be closed "
                                         "against shots that leave it. Fix: reinstall RUT.");
            const double limit = shell.coordinate_limit, reach = limit - collision_step(limit);
            const auto &inside = result.world_bounds;
            for (double n : {inside.minimum.x, inside.minimum.y, inside.minimum.z, inside.maximum.x, inside.maximum.y,
                             inside.maximum.z})
                if (std::abs(n) >= reach)
                {
                    result.warnings.push_back(
                        "The map reaches beyond " + std::to_string(int(limit)) +
                        " units from its center. The game stops when a shot ends out there. Fix: move everything "
                        "closer to the center.");
                    break;
                }
            const auto row = staged.lumps[0x11].bytes.size() / 8;
            if (row >= CollisionFieldWidths::surface_properties)
                throw std::runtime_error("Collision surface property index exceeds native12-bit header");
            auto name = surface_name(shell.material);
            for (char &c : name)
                if (c >= 'a' && c <= 'z')
                    c = static_cast<char>(c - 'a' + 'A');
            properties.u16(shell.surface_flags);
            properties.u8(shell.surface_id);
            properties.u8(content_index(shell.contents));
            properties.u32(intern_name(name));
            for (unsigned axis = 0; axis < 3; ++axis)
                for (const double side : {-reach, reach})
                {
                    const auto corner = [&](double u, double v) {
                        std::array<double, 3> p{};
                        p[axis] = side;
                        p[(axis + 1) % 3] = side < 0 ? u : v;
                        p[(axis + 2) % 3] = side < 0 ? v : u;
                        return Vec3{p[0], p[1], p[2]};
                    };
                    const std::array<Vec3, 6> corners{corner(-reach, -reach), corner(reach, -reach),
                                                      corner(reach, reach),   corner(-reach, -reach),
                                                      corner(reach, reach),   corner(-reach, reach)};
                    const auto offset = static_cast<std::uint32_t>(staged.lumps[0x13].bytes.size() / 4);
                    const auto first = static_cast<std::uint32_t>(result.collision_vertices - 1), block = first >> 10;
                    if (offset > ApexCollision::MaxChildIndex || block > CollisionFieldWidths::float_vertex_base)
                        throw std::runtime_error("Collision is too large to close the world");
                    words.u32(static_cast<std::uint32_t>(row) | (1u << 12) | (block << 16));
                    // Vertex deltas count from the block, then from the triangle before; every edge can be touched.
                    for (const std::uint32_t delta : {first - (block << 10), 3u})
                        words.u32(delta | (1u << 20) | (7u << 29));
                    CompileBounds bounds = empty_bounds();
                    for (const auto &p : corners)
                    {
                        positions.vec(p);
                        extend(bounds, p);
                        ++result.collision_vertices;
                    }
                    tree.push_back({bounds, offset, shell.contents});
                    extend(result.world_bounds, bounds.minimum);
                    extend(result.world_bounds, bounds.maximum);
                }
        };
        if (options.emit_collision)
        {
            // Retain original authored edge validation before selecting an
            // exact collision-only simplification. Every emitted triangle keeps
            // complete native edge/vertex contact features.
            std::vector<ObjectId> open_shapes;
            (void)collision_feature_masks(scene, &open_shapes);
            for (auto object : open_shapes)
                result.diagnostics.push_back(
                    {CompileDiagnostic::Severity::Warning, object,
                     "This object's shape has overlapping, open or flipped faces. It still builds and players collide "
                     "with it, but they may snag on its edges. Fix: rebuild or simplify the shape, or delete hidden "
                     "inner faces."});
            FlatCollisionPlan collision;
            std::string plan_error;
            if (options.simplify_flat_terrain)
            {
                if (!plan_flat_terrain_collision(scene, collision, plan_error))
                    throw std::runtime_error(plan_error);
            }
            else
            {
                collision.triangles.reserve(scene.world_triangles.size() + scene.clip_triangles.size());
                for (const auto &triangle : scene.world_triangles)
                    collision.triangles.push_back(&triangle);
                for (const auto &triangle : scene.clip_triangles)
                    collision.triangles.push_back(&triangle);
            }
            const auto &collision_triangles = collision.triangles;
            if (collision.merged_regions)
                result.warnings.push_back(
                    "Exact flat rectangular terrain collision reduced from " +
                    std::to_string(collision.source_triangles) + " to " +
                    std::to_string(collision.collision_triangles) + " triangles across " +
                    std::to_string(collision.merged_regions) +
                    " regions; render geometry is unchanged. Native edge contact features remain enabled; movement "
                    "behavior requires in-game validation.");
            collision_start = static_cast<std::uint32_t>(result.render_vertices + 1);
            positions.vec({0, 0, 0});
            result.collision_vertices = 1;
            for (std::size_t first = 0; first < collision_triangles.size();)
            {
                auto property = collision_property(*collision_triangles[first]);
                auto mask = triangle_contents(*collision_triangles[first]);
                std::size_t end = first;
                while (end < collision_triangles.size() && end - first < 16 &&
                       collision_property(*collision_triangles[end]) == property &&
                       // A clip leaf holds 1 brush, so navigation can tell a ramp from a wall.
                       (collision_triangles[end]->contents == 1u ||
                        collision_triangles[end]->object == collision_triangles[first]->object))
                    ++end;
                auto offset = static_cast<std::uint32_t>(staged.lumps[0x13].bytes.size() / 4);
                if (offset > ApexCollision::MaxChildIndex)
                    throw std::runtime_error("Collision leaf DWORD offset exceeds the 24-bit child index range");
                auto base = static_cast<std::uint32_t>(result.collision_vertices - 1), block = base >> 10;
                if (block > CollisionFieldWidths::float_vertex_base)
                    throw std::runtime_error("Collision float vertex base exceeds leaf header range");
                leaf_data.u32(property | (static_cast<std::uint32_t>(end - first - 1) << 12) | (block << 16));
                CompileBounds bounds = empty_bounds();
                std::uint32_t running = block << 10;
                // Authored triangles already have outward counterclockwise
                // winding. Native collision retains it; only render indices
                // use the opposite winding. Keep edge-mask order with vertices.
                for (std::size_t triangle = first; triangle < end; ++triangle)
                {
                    auto v0 = static_cast<std::uint32_t>(result.collision_vertices - 1);
                    if (v0 < running || v0 - running > CollisionFieldWidths::polygon_vertex_delta)
                        throw std::runtime_error("Collision polygon vertex delta exceeds 11 bits");
                    constexpr unsigned mask = 7;
                    leaf_data.u32((v0 - running) | (1u << 20) | (mask << 29));
                    running = v0;
                    for (std::size_t j = 0; j < 3; ++j)
                    {
                        auto p = float_position(collision_triangles[triangle]->vertices[j].position);
                        positions.vec(p);
                        extend(bounds, p);
                        ++result.collision_vertices;
                    }
                }
                leaves.push_back({bounds, offset, mask});
                first = end;
            }
            // Native kind9 world-instance leaves (map_world_collision_packet.cpp
            // instance_leaf): one DWORD, bits 0 to 23 the serialized sprp ordinal and
            // bit 31 set when that prop's solid is 7. `ordinal` carries that DWORD.
            // The engine resolves the prop model's own collision; the leaf bounds are its transformed provider bounds and the contents
            // guard carries the model's own Studio contents mask.
            std::set<std::uint32_t> instance_offsets;
            for (const auto &instance : options.instance_collision)
            {
                if (instance.ordinal & 0x7f000000u)
                    throw std::runtime_error("World-instance collision ordinal exceeds native24-bit range");
                if (!instance.contents)
                    throw std::runtime_error("World-instance collision requires a nonzero model contents mask");
                for (double n : {instance.bounds.minimum.x, instance.bounds.minimum.y, instance.bounds.minimum.z,
                                 instance.bounds.maximum.x, instance.bounds.maximum.y, instance.bounds.maximum.z})
                    if (!std::isfinite(n) || std::abs(n) > world_extent())
                        throw std::runtime_error("World-instance collision bounds exceed finite coordinate profile");
                if (instance.bounds.minimum.x > instance.bounds.maximum.x ||
                    instance.bounds.minimum.y > instance.bounds.maximum.y ||
                    instance.bounds.minimum.z > instance.bounds.maximum.z)
                    throw std::runtime_error("World-instance collision bounds are inverted");
                auto offset = static_cast<std::uint32_t>(staged.lumps[0x13].bytes.size() / 4);
                if (offset > ApexCollision::MaxChildIndex)
                    throw std::runtime_error("Collision leaf DWORD offset exceeds the 24-bit child index range");
                leaf_data.u32(instance.ordinal);
                leaves.push_back({instance.bounds, offset, instance.contents});
                instance_offsets.insert(offset);
                (void)content_index(instance.contents);
            }
            if (!options.instance_collision.empty())
                result.warnings.push_back(
                    std::to_string(options.instance_collision.size()) +
                    " solid static props use native kind9 world-instance collision resolved from each model's own "
                    "collision data; in-game contact remains unverified");
            if (options.close_world)
                close_world(leaves, leaf_data);
            bvh_origin = float_position((result.world_bounds.minimum + result.world_bounds.maximum) * .5);
            double radius = 1;
            for (auto &leaf : leaves)
                for (auto p : {leaf.bounds.minimum - bvh_origin, leaf.bounds.maximum - bvh_origin})
                    radius = std::max({radius, std::abs(p.x), std::abs(p.y), std::abs(p.z)});
            if (!scene.water_volumes.empty())
                for (auto p : {result.world_bounds.minimum - bvh_origin, result.world_bounds.maximum - bvh_origin})
                    radius = std::max({radius, std::abs(p.x), std::abs(p.y), std::abs(p.z)});
            bvh_quantum = collision_step(radius);
            std::vector<ApexCollision::HullBounds> tree_bounds;
            tree_bounds.reserve(leaves.size());
            for (auto &leaf : leaves)
            {
                auto lo = leaf.bounds.minimum - bvh_origin, hi = leaf.bounds.maximum - bvh_origin;
                std::array<double, 3> a = {lo.x, lo.y, lo.z}, b = {hi.x, hi.y, hi.z};
                ApexCollision::HullBounds h;
                for (std::size_t axis = 0; axis < 3; ++axis)
                {
                    h.mins[axis] = std::nextafter(static_cast<float>(a[axis]), -std::numeric_limits<float>::infinity());
                    h.maxs[axis] = std::nextafter(static_cast<float>(b[axis]), std::numeric_limits<float>::infinity());
                }
                h.leafDwordOffset = leaf.offset;
                tree_bounds.push_back(h);
            }
            auto nodes = ApexCollision::HullTreeBuilder<CompileBvhNode>(tree_bounds, 1 / bvh_quantum).build();
            std::unordered_map<std::uint32_t, std::uint32_t> leaf_masks;
            for (const auto &leaf : leaves)
                leaf_masks.emplace(leaf.offset, leaf.contents);
            std::vector<std::uint8_t> node_contents(nodes.size());
            std::function<std::uint32_t(std::uint32_t, unsigned)> union_mask = [&](std::uint32_t index,
                                                                                   unsigned depth) {
                if (index >= nodes.size() || depth >= nodes.size())
                    throw std::runtime_error("Generated collision hierarchy is cyclic or out of bounds");
                const auto &node = nodes[index];
                std::array<int, 4> types = {node.childType0, node.childType1, node.childType2, node.childType3};
                std::array<std::uint32_t, 4> children = {node.index0, node.index1, node.index2, node.index3};
                std::uint32_t mask = 0;
                for (unsigned slot = 0; slot < 4; ++slot)
                    if (types[slot] != 1)
                        mask |=
                            types[slot] == 0 ? union_mask(children[slot], depth + 1) : leaf_masks.at(children[slot]);
                node_contents[index] = content_index(mask);
                return mask;
            };
            union_mask(0, 0);
            // Native type4 callbacks do not filter a leaf's property mask.
            // Traversal filters at node entry, so heterogeneous direct leaves
            // need their own homogeneous guard node. A union on the root alone
            // would make restricted-mask traces hit unrelated SOLID geometry.
            const auto original_nodes = nodes.size();
            for (std::size_t i = 0; i < original_nodes; ++i)
            {
                auto original = nodes[i];
                std::array<int, 4> types = {original.childType0, original.childType1, original.childType2,
                                            original.childType3};
                std::array<std::uint32_t, 4> children = {original.index0, original.index1, original.index2,
                                                         original.index3};
                for (unsigned slot = 0; slot < 4; ++slot)
                    if (types[slot] != 0 && types[slot] != 1 &&
                        leaf_masks.at(children[slot]) != content_masks[node_contents[i]])
                    {
                        if (nodes.size() >= ApexCollision::MaxChildIndex)
                            throw std::runtime_error(
                                "Collision contents guard nodes exceed the 24-bit child index range");
                        CompileBvhNode guard;
                        guard.childType0 = 8;
                        guard.childType1 = guard.childType2 = guard.childType3 = 1;
                        guard.index0 = children[slot];
                        for (unsigned axis = 0; axis < 3; ++axis)
                            for (unsigned j = 0; j < 4; ++j)
                            {
                                guard.bounds[axis * 8 + j] = j == 0 ? original.bounds[axis * 8 + slot] : 1;
                                guard.bounds[axis * 8 + 4 + j] = j == 0 ? original.bounds[axis * 8 + 4 + slot] : -1;
                            }
                        auto index = static_cast<std::uint32_t>(nodes.size());
                        switch (slot)
                        {
                        case 0:
                            nodes[i].childType0 = 0;
                            nodes[i].index0 = index;
                            break;
                        case 1:
                            nodes[i].childType1 = 0;
                            nodes[i].index1 = index;
                            break;
                        case 2:
                            nodes[i].childType2 = 0;
                            nodes[i].index2 = index;
                            break;
                        case 3:
                            nodes[i].childType3 = 0;
                            nodes[i].index3 = index;
                            break;
                        }
                        nodes.push_back(guard);
                        node_contents.push_back(content_index(leaf_masks.at(children[slot])));
                    }
            }
            auto output = writer(0x12);
            for (std::size_t i = 0; i < nodes.size(); ++i)
            {
                auto &node = nodes[i];
                for (auto b : node.bounds)
                    output.u16(static_cast<std::uint16_t>(b));
                auto type = [&](int t, std::uint32_t child) {
                    return t == 8 ? (instance_offsets.contains(child) ? 9u : 4u) : static_cast<std::uint32_t>(t);
                };
                output.u32((node.index0 << 8) | node_contents[i]);
                output.u32(node.index1 << 8);
                output.u32((node.index2 << 8) | type(node.childType0, node.index0) |
                           (type(node.childType1, node.index1) << 4));
                output.u32((node.index3 << 8) | type(node.childType2, node.index2) |
                           (type(node.childType3, node.index3) << 4));
            }
            result.collision_nodes = nodes.size();
            result.collision_leaf_dwords = staged.lumps[0x13].bytes.size() / 4;
            result.warnings.push_back(
                "All admitted surfaces use complete float-triangle collision with CONTENTS_SOLID; convex brush volume "
                "containment and physics parity remain unverified");
        }
        else
            result.warnings.push_back("Collision emission disabled; this candidate has no collision hierarchy");
        auto model = writer(0x0e);
        model.vec(result.world_bounds.minimum);
        model.vec(result.world_bounds.maximum);
        model.u32(0);
        model.u32(static_cast<std::uint32_t>(result.meshes.size()));
        model.u32(0);
        model.u32(0);
        model.u32(collision_start);
        model.u32(0);
        model.vec(bvh_origin);
        model.f32(double(bvh_quantum) / 65536);
        result.warnings.push_back(
            "Experimental S3 unlit vertex profile uses native world lookup type7 (_wldc); shader compatibility, "
            "material packaging and game loading are not verified");
        result.warnings.push_back(
            "Collision surface type ID0 follows the retained world writer default; runtime surface catalog identity is "
            "not verified");
        result.warnings.push_back(
            "BSP geometry records emitted from retained source contracts; no game execution or engine acceptance test "
            "has occurred");
        // Explicit empty S3 static-prop dictionary. An absent game lump skips
        // native prop-state replacement during a map transition.
        auto props = writer(0x23);
        props.u32(1);
        props.u32(0x73707270);
        props.u32(0x002f0000);
        props.u32(20);
        props.u32(20);
        for (unsigned i = 0; i < 5; ++i)
            props.u32(0);
        for (auto mask : content_masks)
            contents.u32(mask);
        if (content_masks.size() > 1)
            result.warnings.push_back(
                "Authored no-grapple/no-climb bits are preserved in per-leaf collision properties and exact BVH "
                "contents unions; in-game gameplay acceptance remains unverified");
        for (auto index : owned)
            image.lumps[index] = std::move(staged.lumps[index]);
        info = std::move(result);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
