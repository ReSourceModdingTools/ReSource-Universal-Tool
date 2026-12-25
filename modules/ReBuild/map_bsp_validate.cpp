// Original independent, bounded cross-lump checker for our emitted S3 profile.
// Format facts are catalogued in map_bsp_geometry.cpp and map-bsp-spatial.md.
// Does not assert universal BSP validity, shader compatibility or engine parity.
#include "formats/map_lighting_volumes.hpp"
#include "formats/map_bsp.hpp"
#include "map_compile_visibility.hpp"
#include "rb_compile_lumps_s3.hpp"
#include "modules/ReBuild/map_bsp_hierarchy.hpp"
#include "formats/rb_ai_navigation.hpp"
#include <limits>
#include "modules/ReBuild/map_skybox_spatial.hpp"
#include "formats/map_static_props.hpp"
#include "formats/map_trigger_compile.hpp"
#include "modules/ReBuild/map_brush_models.hpp"
#include "modules/ReBuild/map_decal_compile.hpp"
#include "formats/map_baked_lighting.hpp"
#include "modules/ReBuild/map_water_candidate_validate.hpp"
#include "foundation/map_parallel.hpp"
#include "modules/ReBuild/map_bsp_mesh_bounds.hpp"
#include "modules/ReBuild/map_bsp_node_fade.hpp"
#include "foundation/map_bsp_vertex_profile.hpp"
#include "modules/ReBuild/map_lightmap_format.hpp"
#include "modules/ReBuild/map_tf2_s3_visibility.hpp"
#include "modules/ReBuild/map_world_collision_packet.hpp"
#include "formats/map_material_audit.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <functional>
#include <map>
#include <stdexcept>

namespace rsr::map::bsp
{
namespace
{
using Bytes = std::vector<std::uint8_t>;
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
std::uint16_t u16(const Bytes &b, std::size_t p)
{
    need(p <= b.size() && b.size() - p >= 2, "Truncated map file uint16");
    return std::uint16_t(b[p]) | std::uint16_t(b[p + 1]) << 8;
}
std::uint32_t u32(const Bytes &b, std::size_t p)
{
    return std::uint32_t(u16(b, p)) | std::uint32_t(u16(b, p + 2)) << 16;
}
double f32(const Bytes &b, std::size_t p)
{
    double v = std::bit_cast<float>(u32(b, p));
    need(std::isfinite(v), "Invalid (not a number) map file float32");
    return v;
}
Vec3 vec(const Bytes &b, std::size_t p)
{
    return {f32(b, p), f32(b, p + 4), f32(b, p + 8)};
}
// Record counts with no format field width are bounded only by the lump extent.
constexpr std::size_t unbounded = (std::numeric_limits<std::size_t>::max)();
std::size_t records(const Bytes &b, std::size_t stride, std::size_t limit)
{
    need(b.size() % stride == 0 && b.size() / stride <= limit, "Invalid map file record stride or allocation count");
    return b.size() / stride;
}
CompileBounds empty_bounds()
{
    double inf = std::numeric_limits<double>::infinity();
    return {{inf, inf, inf}, {-inf, -inf, -inf}};
}
void extend(CompileBounds &b, Vec3 p)
{
    b.minimum = {std::min(b.minimum.x, p.x), std::min(b.minimum.y, p.y), std::min(b.minimum.z, p.z)};
    b.maximum = {std::max(b.maximum.x, p.x), std::max(b.maximum.y, p.y), std::max(b.maximum.z, p.z)};
}
void ordered(CompileBounds b)
{
    need(b.minimum.x <= b.maximum.x && b.minimum.y <= b.maximum.y && b.minimum.z <= b.maximum.z,
         "Inverted map file bounds");
}
bool contains(CompileBounds outer, CompileBounds inner)
{
    return outer.minimum.x <= inner.minimum.x && outer.minimum.y <= inner.minimum.y &&
           outer.minimum.z <= inner.minimum.z && outer.maximum.x >= inner.maximum.x &&
           outer.maximum.y >= inner.maximum.y && outer.maximum.z >= inner.maximum.z;
}
std::string name(const Bytes &names, std::uint32_t offset)
{
    need(offset < names.size() && (offset == 0 || names[offset - 1] == 0), "Invalid surface-name start reference");
    auto end = offset;
    while (end < names.size() && names[end])
    {
        need(names[end] >= 32, "Invalid surface name");
        ++end;
    }
    need(end < names.size() && end > offset, "Unterminated or empty surface name");
    return std::string(names.begin() + offset, names.begin() + end);
}
std::string upper(std::string text)
{
    for (char &c : text)
        if (c >= 'a' && c <= 'z')
            c = static_cast<char>(c - 'a' + 'A');
    return text;
}
struct TriangleKey
{
    std::array<std::uint32_t, 9> points;
    std::uint32_t material;
    auto operator<=>(const TriangleKey &) const = default;
};
TriangleKey key(std::array<Vec3, 3> vertices, std::uint32_t material)
{
    std::array<std::array<std::uint32_t, 3>, 3> bits;
    for (std::size_t i = 0; i < 3; ++i)
    {
        auto encode = [](double v) {
            float f = static_cast<float>(v);
            return f == 0 ? 0u : std::bit_cast<std::uint32_t>(f);
        };
        bits[i] = {encode(vertices[i].x), encode(vertices[i].y), encode(vertices[i].z)};
    }
    std::size_t first = 0;
    for (std::size_t i = 1; i < 3; ++i)
        if (bits[i] < bits[first])
            first = i;
    TriangleKey result{{}, material};
    for (std::size_t i = 0; i < 3; ++i)
        for (std::size_t axis = 0; axis < 3; ++axis)
            result.points[i * 3 + axis] = bits[(first + i) % 3][axis];
    return result;
}
// Independent serialized-geometry coverage proof. No compiler optimizer is
// consulted: unchanged 3D triangles still require exact oriented/material keys.
struct FlatCoverageGroup
{
    std::uint32_t z, material;
    bool positive;
    auto operator<=>(const FlatCoverageGroup &) const = default;
};
struct FlatCoverageSides
{
    std::vector<const TriangleKey *> render, collision;
};
std::array<Vec3, 3> decode_key(const TriangleKey &triangle)
{
    std::array<Vec3, 3> points;
    for (std::size_t j = 0; j < 3; ++j)
        points[j] = {std::bit_cast<float>(triangle.points[j * 3]), std::bit_cast<float>(triangle.points[j * 3 + 1]),
                     std::bit_cast<float>(triangle.points[j * 3 + 2])};
    return points;
}
FlatCoverageGroup flat_group(const TriangleKey &triangle)
{
    const auto p = decode_key(triangle);
    need(p[0].z == p[1].z && p[0].z == p[2].z,
         "Render/collision mismatch is not a supported flat horizontal rectangle");
    const double orientation = cross(p[1] - p[0], p[2] - p[0]).z;
    need(orientation != 0, "Flat collision coverage has a degenerate triangle");
    return {triangle.points[2], triangle.material, orientation > 0};
}
std::array<double, 4> complete_rectangle(const std::vector<const TriangleKey *> &triangles)
{
    need(triangles.size() >= 2 && triangles.size() % 2 == 0,
         "Flat collision coverage needs complementary triangle pairs, not missing faces");
    // The number of cells is proven from triangle count before allocating the
    // Cartesian grid. An adversarial sparse coordinate set cannot explode it.
    std::vector<double> xs, ys;
    xs.reserve(triangles.size() * 3);
    ys.reserve(triangles.size() * 3);
    for (const auto *triangle : triangles)
        for (const auto p : decode_key(*triangle))
        {
            xs.push_back(p.x);
            ys.push_back(p.y);
        }
    auto unique = [](auto &values) {
        std::sort(values.begin(), values.end());
        values.erase(std::unique(values.begin(), values.end()), values.end());
    };
    unique(xs);
    unique(ys);
    need(xs.size() >= 2 && ys.size() >= 2, "Flat collision rectangle has no area");
    const auto nx = xs.size() - 1, ny = ys.size() - 1, cells = triangles.size() / 2;
    need(nx <= cells / ny && nx * ny == cells,
         "Flat collision coverage is not a complete rectangle; cells are missing or overlapping");
    struct Cell
    {
        unsigned char first_missing = 255, count = 0;
    };
    std::vector<Cell> covered(cells);
    for (const auto *triangle : triangles)
    {
        const auto p = decode_key(*triangle);
        double xmin = std::min({p[0].x, p[1].x, p[2].x}), xmax = std::max({p[0].x, p[1].x, p[2].x}),
               ymin = std::min({p[0].y, p[1].y, p[2].y}), ymax = std::max({p[0].y, p[1].y, p[2].y});
        auto xi = std::lower_bound(xs.begin(), xs.end(), xmin) - xs.begin(),
             yi = std::lower_bound(ys.begin(), ys.end(), ymin) - ys.begin();
        need(std::size_t(xi) < nx && std::size_t(yi) < ny && xmax == xs[xi + 1] && ymax == ys[yi + 1],
             "Flat collision triangle spans coordinate cells or is not an axis-aligned cell half");
        unsigned mask = 0;
        for (auto v : p)
        {
            need((v.x == xmin || v.x == xmax) && (v.y == ymin || v.y == ymax),
                 "Flat collision triangle does not use three rectangular cell corners");
            unsigned corner = v.y == ymin ? (v.x == xmin ? 0 : 1) : (v.x == xmax ? 2 : 3);
            need(!(mask & (1u << corner)), "Flat collision triangle repeats a cell corner");
            mask |= 1u << corner;
        }
        need(std::popcount(mask) == 3, "Flat collision cell half has invalid topology");
        unsigned missing = 0;
        while (mask & (1u << missing))
            ++missing;
        auto &cell = covered[std::size_t(yi) * nx + std::size_t(xi)];
        need(cell.count < 2, "Overlapping flat collision cell triangles");
        if (!cell.count)
            cell.first_missing = static_cast<unsigned char>(missing);
        else
            need((unsigned(cell.first_missing) ^ missing) == 2, "Flat collision cell halves overlap or leave a hole");
        ++cell.count;
    }
    need(std::all_of(covered.begin(), covered.end(), [](const auto &cell) { return cell.count == 2; }),
         "Flat collision rectangle contains holes");
    return {xs.front(), ys.front(), xs.back(), ys.back()};
}
// Sorts on the shared map executor: one sorted run per available worker, then pairwise merge rounds. TriangleKey
// order is total over every field (equal keys are identical), so the result equals std::sort's.
void parallel_sort(std::vector<TriangleKey> &values)
{
    const std::size_t runs = std::min<std::size_t>(map_worker_hard_limit, values.size());
    if (runs < 2)
    {
        std::sort(values.begin(), values.end());
        return;
    }
    std::vector<std::size_t> bounds(runs + 1);
    for (std::size_t i = 0; i <= runs; ++i)
        bounds[i] = values.size() / runs * i + std::min(i, values.size() % runs);
    const ParallelOptions options;
    map_parallel_for(runs, options, [&](std::size_t r) {
        std::sort(values.begin() + std::ptrdiff_t(bounds[r]), values.begin() + std::ptrdiff_t(bounds[r + 1]));
    });
    std::vector<TriangleKey> scratch(values.size());
    auto *from = &values, *to = &scratch;
    for (std::size_t width = 1; width < runs; width *= 2)
    {
        map_parallel_for((runs + 2 * width - 1) / (2 * width), options, [&](std::size_t pair) {
            const auto lo = bounds[pair * 2 * width], mid = bounds[std::min(runs, pair * 2 * width + width)],
                       hi = bounds[std::min(runs, pair * 2 * width + 2 * width)];
            std::merge(from->begin() + std::ptrdiff_t(lo), from->begin() + std::ptrdiff_t(mid),
                       from->begin() + std::ptrdiff_t(mid), from->begin() + std::ptrdiff_t(hi),
                       to->begin() + std::ptrdiff_t(lo));
        });
        std::swap(from, to);
    }
    if (from != &values)
        values.swap(scratch);
}
void same_triangle_coverage(std::vector<TriangleKey> &render, std::vector<TriangleKey> &collision)
{
    parallel_sort(render);
    parallel_sort(collision);
    std::map<FlatCoverageGroup, FlatCoverageSides> changed;
    auto remainder = [&](const TriangleKey &triangle, bool draw) {
        auto group = flat_group(triangle);
        auto found = changed.find(group);
        if (found == changed.end())
        {
            found = changed.emplace(group, FlatCoverageSides{}).first;
        }
        auto &side = draw ? found->second.render : found->second.collision;
        side.push_back(&triangle);
    };
    std::size_t ri = 0, ci = 0;
    while (ri < render.size() && ci < collision.size())
    {
        if (render[ri] == collision[ci])
        {
            ++ri;
            ++ci;
        }
        else if (render[ri] < collision[ci])
            remainder(render[ri++], true);
        else
            remainder(collision[ci++], false);
    }
    while (ri < render.size())
        remainder(render[ri++], true);
    while (ci < collision.size())
        remainder(collision[ci++], false);
    for (const auto &[group, sides] : changed)
    {
        need(!sides.render.empty() && !sides.collision.empty(),
             "Flat render/collision plane, orientation or material differs");
        // Each side proves complete exactly-once coverage independently. Matching
        // area, bounds or boundary edges alone would admit compensating holes and
        // overlaps; complementary halves in every elementary cell do not.
        need(complete_rectangle(sides.render) == complete_rectangle(sides.collision),
             "Flat render/collision rectangular coverage bounds differ");
    }
}
}
// Rows after the models with data are entity-only placeholders; normalize_trigger_models removes them.
bool has_placeholder_models(const Container &image)
{
    const auto &models = image.lumps[0x0e].bytes;
    return models.size() / 64 > leading_model_rows(models);
}
// Lump 0x7B by file version: from 46 on the first prop bit is stored at +0xC, before that the
// engine derives it as align64(transparentEnd) and every later field sits 4 bytes lower.
struct LevelInfo
{
    std::uint32_t opaque_end{}, decal_end{}, transparent_end{}, first_prop{}, props{}, models{};
    Vec3 sun{};
};
LevelInfo read_level_info(const Container &image)
{
    const auto &level = image.lumps[0x7b].bytes;
    need(level.size() >= 36, "LevelInfo is shorter than the 36 bytes the engine reads");
    const std::size_t shift = image.version < 46 ? 0 : 4;
    LevelInfo out;
    out.opaque_end = u32(level, 0);
    out.decal_end = u32(level, 4);
    out.transparent_end = u32(level, 8);
    out.first_prop = shift ? u32(level, 12) : (out.transparent_end + 63) & ~63u;
    out.props = u32(level, 12 + shift);
    out.sun = vec(level, 16 + shift);
    out.models = u32(level, 28 + shift);
    return out;
}
// Material sorts the world draw setup holds in its fixed bitset (129 qwords, no check). More
// overwrite saved registers.
constexpr std::size_t engine_material_sorts = 129 * 64;
// Records of lump 0x02 the engine accepts; one more is fatal.
constexpr std::size_t engine_texture_records = 2048;
// Prop table order of the static prop game lump (0x23): alpha sorted props start at or before the transparent ones,
// and rows that follow a brush model are looked up by ascending prop index.
void check_prop_table_order(const Bytes &game, std::size_t model_rows)
{
    constexpr std::size_t engine_props = 500000; // engine limit on static props
    std::size_t at = 24 + std::size_t(u32(game, 20)) * 128;
    const std::size_t props = u32(game, at), transparent = u32(game, at + 4), alpha_sorted = u32(game, at + 8);
    need(props <= engine_props, "Static prop count exceeds the engine limit of 500000");
    need(alpha_sorted <= transparent && transparent <= props, "Static prop render intervals are out of order");
    at += 12 + props * 64;
    const std::size_t parents = u32(game, at);
    at += 4;
    need(parents <= props && game.size() - at == parents * 64, "Static prop parent table length mismatch");
    std::uint32_t previous = 0;
    for (std::size_t i = 0; i < parents; ++i)
    {
        const auto prop = u32(game, at + i * 64 + 52);
        need(prop < props && (!i || prop > previous), "Static prop parent rows are not sorted by prop index");
        need(u32(game, at + i * 64 + 48) < model_rows, "Static prop parent row names a missing brush model");
        previous = prop;
    }
}
// One render mesh: triangle ownership, index/vertex ranges, winding and exact coverage keys.
// Returns the bounds of every position the mesh references.
struct RenderMeshRange
{
    std::uint32_t first, count, base, relative, declared_count, material;
};
// One of the vertex lumps 0x47 to 0x4A.
struct VertexStream
{
    const Bytes *bytes{};
    std::size_t stride{}, uv_offset{}, tangent_offset{}, count{};
    std::uint32_t position(std::size_t vertex) const { return u32(*bytes, vertex * stride); }
    std::uint32_t normal(std::size_t vertex) const { return u32(*bytes, vertex * stride + 4); }
};
CompileBounds walk_render_mesh(const RenderMeshRange &range, const Bytes &indices, const VertexStream &vertices,
                               const Bytes &positions, const Bytes &normals,
                               std::vector<std::uint8_t> &render_owned, std::vector<TriangleKey> &render_keys)
{
    const auto first = range.first, count = range.count, base = range.base, relative = range.relative,
               declared_count = range.declared_count, material = range.material;
    CompileBounds bounds = empty_bounds();
    for (std::size_t t = 0; t < count; ++t)
    {
        need(!render_owned[first / 3 + t]++, "Overlapping mesh triangle ownership");
        std::array<Vec3, 3> triangle;
        Vec3 normal_sum{};
        for (std::size_t j = 0; j < 3; ++j)
        {
            auto local = u16(indices, (std::size_t(first) + t * 3 + j) * 2);
            need(local >= relative && std::uint64_t(local) <= std::uint64_t(relative) + declared_count,
                 "Mesh index outside declared vertex range");
            auto attr = std::size_t(base) + local;
            need(attr < vertices.count, "Mesh vertex reference exceeds its vertex lump");
            auto p = vec(positions, std::size_t(vertices.position(attr)) * 12);
            triangle[j] = p;
            normal_sum = normal_sum + vec(normals, std::size_t(vertices.normal(attr)) * 12);
            extend(bounds, p);
        }
        need(length(cross(triangle[1] - triangle[0], triangle[2] - triangle[0])) >= 1e-8,
             "Degenerate render triangle in map file");
        if (length(normal_sum) != 0 &&
            !(dot(cross(triangle[1] - triangle[0], triangle[2] - triangle[0]), normal_sum) < 0))
            throw std::runtime_error("Render triangle winding faces away from its stored outward normal under the native "
                                     "clockwise convention: material " + std::to_string(material) + ", triangle " +
                                     std::to_string(first / 3 + t) + " at " + std::to_string(triangle[0].x) + " " +
                                     std::to_string(triangle[0].y) + " " + std::to_string(triangle[0].z));
        std::swap(triangle[1], triangle[2]);
        render_keys.push_back(key(triangle, material));
    }
    return bounds;
}
bool validate_candidate_geometry(const Container &image, GeometryInfo &output, std::string &error, bool layers_apart)
{
    if (has_placeholder_models(image))
    {
        Container world;
        if (!normalize_trigger_models(image, world, error))
            return false;
        return validate_candidate_geometry(world, output, error, layers_apart);
    }
    error.clear();
    try
    {
        GeometryInfo next;
        // The engine loads versions 44 to 47 and does not check the map revision.
        need(image.version >= 44 && image.version <= 47 && image.max_lump == 127,
             "Unsupported map file header profile");
        std::array<bool, 128> admitted{};
        for (auto id : {0,    2,    3,    0x0e, 0x0f, 0x10, 0x11, 0x12, 0x13, 0x14, 0x18, 0x1e, 0x23, 0x25,
                        0x27, 0x47, 0x48, 0x49, 0x4a, 0x4f, 0x50, 0x51, 0x52, 0x53, 0x62, 0x69, 0x6a, 0x6b, 0x77, 0x78, 0x79, 0x7b})
            admitted[static_cast<std::size_t>(id)] = true;
        s3_lumps::admit(admitted);
        admitted[0x75] = admitted[0x76] = true;
        std::size_t budget = 2064;
        for (std::size_t i = 0; i < 128; ++i)
        {
            auto &lump = image.lumps[i];
            // The engine never reads the descriptor version of a lump.
            need(!lump.four_cc, "Unsupported map file lump compression");
            if (!layers_apart && !admitted[i] && !lump.bytes.empty())
                throw std::runtime_error("Nonempty lump " + std::to_string(i) + " outside supported map format");
            need(lump.bytes.size() <= HierarchyFieldWidths::lump_bytes, "Map file lump exceeds the i32 lump length");
            budget = (budget + lump.bytes.size() + 3) & ~std::size_t(3);
        }
        compile_visibility::validate_occluders(image.lumps[0x75], image.lumps[0x76]);
        StaticPropDictionary static_props;
        if (!validate_static_prop_dictionary(image.lumps[0x23].bytes, static_props, error))
            return false;
        check_prop_table_order(image.lumps[0x23].bytes, image.lumps[0x0e].bytes.size() / 64);
        auto missing = readiness(image);
        std::string absent = "Required map file lumps or text terminators missing";
        for (const auto &item : missing)
            absent += "; " + item;
        need(missing.empty(), absent.c_str());
        auto &model = image.lumps[0x0e].bytes;
        const auto model_count = records(model, 64, unbounded);
        need(model_count, "Map file requires a 64-byte world model");
        auto &positions = image.lumps[3].bytes;
        auto position_count = records(positions, 12, unbounded);
        auto &normals = image.lumps[0x1e].bytes;
        auto normal_count = records(normals, 12, unbounded);
        std::array<VertexStream, 4> streams;
        std::size_t vertex_count = 0;
        for (std::uint32_t selector = 0; selector < streams.size(); ++selector)
        {
            const auto layout = vertex_profile47(selector << 9);
            const auto &bytes = image.lumps[layout.lump].bytes;
            // Versions 44 to 46 store the other 3 lumps with strides the shared layouts do not hold.
            need(image.version >= 47 || layout.lump == 0x47 || bytes.empty(),
                 "Lit and tangent vertex lumps are only readable at map version 47");
            streams[layout.index] = {&bytes, layout.stride, layout.uv_offset, layout.tangent_offset,
                                     records(bytes, layout.stride, unbounded)};
            vertex_count += streams[layout.index].count;
        }
        auto &indices = image.lumps[0x4f].bytes;
        auto index_count = records(indices, 2, unbounded);
        // Zero render triangles is valid: a world of editor-role faces is collision only.
        need(index_count % 3 == 0, "Map file triangle index stream invalid");
        auto triangle_count = index_count / 3;
        auto &mesh = image.lumps[0x50].bytes;
        auto mesh_count = records(mesh, 28, 65535);
        need(records(image.lumps[0x51].bytes, 32, 65535) == mesh_count, "Mesh bounds count mismatch");
        auto &sorts = image.lumps[0x52].bytes;
        auto sort_count = records(sorts, 12, 65535);
        auto &textures = image.lumps[2].bytes;
        auto material_count = records(textures, 16, unbounded);
        auto &properties = image.lumps[0x11].bytes;
        need(material_count && material_count <= engine_texture_records,
             "Render material table is empty or over the engine limit of 2048 records");
        auto property_count = records(properties, 8, 4096);
        const auto &contents = image.lumps[0x10].bytes;
        auto content_count = records(contents, 4, 256);
        // Any mask in any order: the engine only tests query & mask. The collision tree check compares every leaf and
        // node with the masks below it.
        need(content_count, "Map file has no collision contents masks");
        // Of a texture record the engine reads only the name offset: size and flags are free. Slots sharing a name are
        // one engine material, so both sides of the coverage comparison use the first slot with that name.
        constexpr std::uint32_t no_material = 0xffffffffu;
        std::map<std::string, std::uint32_t> material_by_name;
        std::vector<std::uint32_t> material_route(material_count);
        // Tool-surface materials (not the unassigned placeholder) are collision only and have no render twin.
        std::vector<bool> material_drawn(material_count);
        for (std::size_t i = 0; i < material_count; ++i)
        {
            const auto texture_name = name(image.lumps[0x0f].bytes, u32(textures, i * 16));
            material_drawn[i] = !world_material_editor_only(texture_name);
            material_route[i] =
                material_by_name.try_emplace(upper(texture_name), static_cast<std::uint32_t>(i)).first->second;
        }
        // Surface flags and the u8 prop id are plain data. The table is independent of the material table: rows come
        // in any order, may name surfaces that are never drawn, and may have an empty name.
        std::vector<std::uint32_t> property_material(property_count, no_material);
        // Tool surfaces are never drawn: without a texture record they have no render triangles to compare with.
        std::vector<bool> property_undrawn(property_count);
        for (std::size_t i = 0; i < property_count; ++i)
        {
            need(properties[i * 8 + 3] < content_count, "Collision property contents index exceeds the mask table");
            const auto &names = image.lumps[0x0f].bytes;
            const std::size_t name_at = u32(properties, i * 8 + 4);
            need(name_at < names.size(), "Collision surface name is outside the name table");
            const auto begin = names.begin() + std::ptrdiff_t(name_at), end = std::find(begin, names.end(), 0);
            need(end != names.end(), "Unterminated collision surface name");
            const std::string surface(begin, end);
            const auto found = material_by_name.find(upper(surface));
            if (found != material_by_name.end())
                property_material[i] = found->second;
            else
                property_undrawn[i] = world_material_editor_only(surface);
        }
        // Any number of meshes may share a sort. +4 and +6 have no engine reader.
        need(sort_count <= engine_material_sorts, "Map file exceeds the engine limit of 8256 material sorts");
        const auto &lightmap_pages = image.lumps[0x53].bytes;
        const auto lightmap_page_count = records(lightmap_pages, 8, unbounded);
        for (std::size_t i = 0; i < sort_count; ++i)
        {
            const auto page = u16(sorts, i * 12 + 2);
            need(u16(sorts, i * 12) < material_count && (page == 65535 || page < lightmap_page_count) &&
                     u32(sorts, i * 12 + 8) < 0x1000000u,
                 "Invalid map file material sort route");
        }
        // From version 47 on the engine stops on any other size of the 2 lightmap data lumps.
        if (image.version >= 47)
        {
            std::size_t baked_bytes = 0;
            for (std::size_t i = 0; i < lightmap_page_count; ++i)
                if (realtime_lightmap_page(lightmap_pages[i * 8]))
                    baked_bytes += std::size_t(u16(lightmap_pages, i * 8 + 4)) * u16(lightmap_pages, i * 8 + 6) * 8;
            const auto &baked = image.lumps[0x62].bytes, &realtime = image.lumps[0x69].bytes;
            need(baked.empty() || baked.size() == baked_bytes, "Lightmap data does not match the lightmap pages");
            need(realtime.empty() || realtime.size() == realtime_lightmap_bytes(lightmap_pages).full,
                 "Realtime lightmap data does not match the lightmap pages");
        }
        // Mesh +0xB is a row of the cubemap sample lump, 63 to 255 is none: the engine turns values above 63 into
        // 0xFFFF and the 6 bits kept per vertex use 63 for none.
        const auto cubemap_count = records(image.lumps[0x2a].bytes, s3_lumps::cube_row_bytes, unbounded);
        const auto coordinate_extent = ai_navigation_profile().extent;
        for (std::size_t i = 0; i < position_count; ++i)
        {
            auto p = vec(positions, i * 12);
            need(std::abs(p.x) <= coordinate_extent && std::abs(p.y) <= coordinate_extent && std::abs(p.z) <= coordinate_extent,
                 "Map file position outside supported coordinate range");
        }
        for (std::size_t i = 0; i < normal_count; ++i)
        {
            // Shipped maps hold a zero row.
            const auto size = length(vec(normals, i * 12));
            need(size == 0 || std::abs(size - 1) <= 1e-4, "Map file normal is not unit length");
        }
        // Row 0 is the world, the rows after it are brush models. Their mesh ranges follow each other and cover all
        // meshes; collision vertices are lump 0x03 rows, or 6-byte rows of lump 0x14 when flags bit 0 is set.
        const auto packed_count = records(image.lumps[0x14].bytes, 6, unbounded);
        std::vector<CompileBounds> model_bounds;
        std::vector<std::size_t> mesh_model(mesh_count);
        std::size_t model_mesh_end = 0, world_meshes = 0;
        for (std::size_t m = 0; m < model_count; ++m)
        {
            const auto at = m * 64;
            const std::size_t first = u32(model, at + 24), count = u32(model, at + 28);
            need((!count || first == model_mesh_end) && count <= mesh_count - model_mesh_end,
                 "Model mesh ranges are not contiguous");
            std::fill_n(mesh_model.begin() + std::ptrdiff_t(model_mesh_end), count, m);
            model_mesh_end += count;
            if (!m)
                world_meshes = count;
            const auto flags = u32(model, at + 44);
            need(flags <= 1 && u32(model, at + 40) <= ((flags & 1) ? packed_count : position_count),
                 "Model collision vertex base or flags out of range");
            model_bounds.push_back({vec(model, at), vec(model, at + 12)});
            ordered(model_bounds.back());
        }
        need(model_mesh_end == mesh_count, "Meshes outside every model range");
        const std::uint32_t collision_base = u32(model, 40);
        const bool world_packed = (u32(model, 44) & 1) != 0;
        for (const auto &stream : streams)
            for (std::size_t i = 0; i < stream.count; ++i)
            {
                need(stream.position(i) < position_count && stream.normal(i) < normal_count,
                     "Invalid vertex position/normal reference");
                need(!stream.tangent_offset ||
                         (u32(*stream.bytes, i * stream.stride + stream.tangent_offset) & 0x7fffffffu) < normal_count,
                     "Invalid vertex tangent reference");
                f32(*stream.bytes, i * stream.stride + stream.uv_offset);
                f32(*stream.bytes, i * stream.stride + stream.uv_offset + 4);
            }
        // The engine takes the vertex lump of a sort from the first mesh that uses it.
        std::vector<unsigned> sort_lump(sort_count);
        std::vector<std::uint8_t> render_owned(triangle_count);
        std::vector<CompileBounds> actual_mesh_bounds;
        actual_mesh_bounds.reserve(mesh_count);
        std::vector<TriangleKey> render_keys;
        render_keys.reserve(triangle_count);
        // Triangle slot after a mesh with an odd count -> last index of that mesh, which fills the slot as padding.
        std::map<std::size_t, std::uint16_t> odd_padding;
        std::size_t missing_radius = 0, tool_meshes = 0;
        for (std::size_t i = 0; i < mesh_count; ++i)
        {
            auto at = i * 28;
            auto first = u32(mesh, at);
            auto count = u16(mesh, at + 4);
            need(count && first % 3 == 0 && first <= index_count && std::size_t(count) * 3 <= index_count - first,
                 "Mesh triangle range out of bounds");
            auto sort = u16(mesh, at + 22);
            need(sort < sort_count, "Mesh material sort index out of bounds");
            auto material = u16(sorts, std::size_t(sort) * 12);
            std::uint32_t base = u32(sorts, std::size_t(sort) * 12 + 8), relative = u16(mesh, at + 6),
                          declared_count = u16(mesh, at + 8);
            // +6 is the smallest index and +8 the distance to the largest one: both feed the draw call. Of +0xA to
            // +0x15 the engine reads only the cubemap row at +0xB.
            std::uint16_t lowest = 65535, highest = 0;
            for (std::size_t n = 0; n < std::size_t(count) * 3; ++n)
            {
                const auto index = u16(indices, (std::size_t(first) + n) * 2);
                lowest = std::min(lowest, index);
                highest = std::max(highest, index);
            }
            // Mesh flag bits 9 and 10 pick the vertex lump; the texture record flags have no say.
            const auto layout = vertex_profile47(u32(mesh, at + 24));
            const auto &vertices = streams[layout.index];
            need(!sort_lump[sort] || sort_lump[sort] == layout.lump, "Meshes of one material sort use different vertex lumps");
            sort_lump[sort] = layout.lump;
            need(relative == lowest && relative + declared_count == highest &&
                     std::uint64_t(base) + highest < vertices.count,
                 "Invalid mesh vertex range");
            const auto cubemap = mesh[at + 11];
            need(!cubemap_count || cubemap >= 63 || cubemap < cubemap_count, "Mesh cubemap row out of range");
            if (count & 1)
                odd_padding.emplace(first / 3 + count, u16(indices, (std::size_t(first) + std::size_t(count) * 3 - 1) * 2));
            const CompileBounds bounds =
                walk_render_mesh({first, count, base, relative, declared_count, material_route[material]}, indices,
                                 vertices, positions, normals, render_owned, render_keys);
            const auto &rows = image.lumps[0x51].bytes;
            const auto center = vec(rows, i * 32), extent = vec(rows, i * 32 + 16);
            const double radius = f32(rows, i * 32 + 12);
            const MeshBoundsRow row{{float(center.x), float(center.y), float(center.z)},
                                    float(radius),
                                    {float(extent.x), float(extent.y), float(extent.z)},
                                    float(f32(rows, i * 32 + 28))};
            bool enclosed = true;
            double farthest = 0;
            for (std::size_t n = 0; n < std::size_t(count) * 3; ++n)
            {
                const auto vertex = std::size_t(base) + u16(indices, (std::size_t(first) + n) * 2);
                const auto p = vec(positions, std::size_t(vertices.position(vertex)) * 12);
                enclosed = enclosed && mesh_bounds_contains(row, std::array<double, 3>{p.x, p.y, p.z});
                farthest = std::max(farthest, length(p - center));
            }
            need(radius >= 0 && (radius == 0 || float(farthest) <= float(radius)),
                 "Mesh bounds radius does not reach every vertex");
            if (radius == 0 && farthest > 0)
                ++missing_radius;
            const auto text = [](Vec3 v) {
                return std::to_string(v.x) + " " + std::to_string(v.y) + " " + std::to_string(v.z);
            };
            if (!(extent.x >= 0 && extent.y >= 0 && extent.z >= 0 && enclosed))
            {
                throw std::runtime_error("Mesh " + std::to_string(i) + " of " + std::to_string(mesh_count) +
                                         " float center/extents shrink or fail to enclose referenced geometry: stored " +
                                         text(center - extent) + " to " + text(center + extent) + ", geometry " +
                                         text(bounds.minimum) + " to " + text(bounds.maximum) + " [first " +
                                         std::to_string(first) + " count " + std::to_string(count) + " sort " +
                                         std::to_string(sort) + " base " + std::to_string(base) + " material " +
                                         std::to_string(material) + " position " +
                                         std::to_string(vertices.position(base)) + " of " +
                                         std::to_string(position_count) + ", vertices " +
                                         std::to_string(vertices.count) + "]");
            }
            if (const auto &around = model_bounds[mesh_model[i]]; !contains(around, bounds))
                throw std::runtime_error("Model " + std::to_string(mesh_model[i]) + " bounds " + text(around.minimum) +
                                         " to " + text(around.maximum) + " fail to enclose render mesh " +
                                         std::to_string(i) + " of " + std::to_string(mesh_count) + ", " +
                                         text(bounds.minimum) + " to " + text(bounds.maximum));
            tool_meshes += !material_drawn[material];
            // Brush model meshes are drawn with their entity: they are no world objects and have their own collision.
            if (i >= world_meshes)
            {
                render_keys.resize(render_keys.size() - count);
                continue;
            }
            actual_mesh_bounds.push_back(bounds);
            next.meshes.push_back({bounds, first / 3, count, material});
        }
        if (missing_radius)
            next.warnings.push_back(std::to_string(missing_radius) +
                                    " mesh bounds have radius 0: dynamic lights and sphere queries skip those meshes");
        if (tool_meshes)
            next.warnings.push_back(std::to_string(tool_meshes) + " render meshes use a tool material");
        for (std::size_t slot = 0; slot < triangle_count; ++slot)
        {
            if (render_owned[slot])
                continue;
            const auto padding = odd_padding.find(slot);
            need(padding != odd_padding.end() && u16(indices, slot * 6) == padding->second &&
                     u16(indices, slot * 6 + 2) == padding->second && u16(indices, slot * 6 + 4) == padding->second,
                 "Unreferenced render triangles in map file");
        }
        CompileBounds actual_world = empty_bounds();
        for (const auto &mesh_bounds : actual_mesh_bounds)
        {
            extend(actual_world, mesh_bounds.minimum);
            extend(actual_world, mesh_bounds.maximum);
        }
        const auto node_count = records(image.lumps[0x12].bytes, 64, unbounded);
        const auto leaf_words = records(image.lumps[0x13].bytes, 4, unbounded);
        need(node_count && leaf_words, "Missing map file collision streams");
        std::vector<TriangleKey> collision_keys;
        collision_keys.reserve(triangle_count);
        const auto lumps = collision_lumps(image);
        CollisionTreeUse use(lumps);
        // The stored float triangles repeat the render triangles exactly. Packed vertices, parallelograms and hulls
        // describe the same surface with other corners, so only a tree of kind 4 can be compared with the render mesh.
        // A surface name without a texture record leaves nothing to compare its triangles with.
        bool comparable = true;
        std::size_t unmarked_solids = 0, loose_models = 0;
        for (std::size_t m = 0; m < model_count; ++m)
        {
            if (m && !collision::read_model(lumps.models, m)->has_collision())
                continue;
            collision::Tree tree;
            need(collision::model_tree(lumps, m, tree, error) && !tree.empty(), "World collision tree is missing");
            const auto facts = check_collision_tree(
                lumps, m, use,
                [&](const collision::Leaf &leaf, std::uint32_t, std::span<const collision::Primitive> faces) {
                    if (leaf.kind == collision::Kind::static_prop)
                    {
                        // The extent is the prop model's own collision, so it adds no world bounds. Before
                        // static-prop binding the dictionary is the explicit empty one; once bound, every leaf
                        // must address a solid serialized prop.
                        const auto prop = collision::read_static_prop(tree, leaf);
                        const auto &rows = static_props.instances;
                        need(rows.empty() || (prop.prop < rows.size() && rows[prop.prop].solid != 0),
                             "World-instance leaf has no solid written prop");
                        unmarked_solids += !rows.empty() && prop.high_detail != (rows[prop.prop].solid == 7);
                        return empty_bounds();
                    }
                    comparable = comparable && (m || leaf.kind == collision::Kind::triangles);
                    if (leaf.kind != collision::Kind::triangles)
                        return empty_bounds();
                    for (const auto &face : faces)
                    {
                        std::array<Vec3, 3> triangle;
                        for (std::size_t j = 0; j < 3; ++j)
                            triangle[j] = {face.corners[j][0], face.corners[j][1], face.corners[j][2]};
                        need(length(cross(triangle[1] - triangle[0], triangle[2] - triangle[0])) >= 1e-8,
                             "Degenerate map file collision triangle");
                        if (m)
                            continue;
                        const auto surface_material = property_material[face.surface_property];
                        if (surface_material == no_material)
                            comparable = comparable && property_undrawn[face.surface_property];
                        else
                            collision_keys.push_back(key(triangle, surface_material));
                    }
                    return empty_bounds();
                });
            // Shipped brush models miss their packed geometry by several grid steps; the world never does.
            const bool enclosed = contains(model_bounds[m], facts.bounds);
            need(m || enclosed, "World bounds fail to enclose collision");
            loose_models += !enclosed;
        }
        need(use.complete(), "Unreachable collision node/leaf data");
        if (loose_models)
            next.warnings.push_back(std::to_string(loose_models) +
                                    " brush models have collision that reaches past their stored bounds");
        if (unmarked_solids)
            next.warnings.push_back(std::to_string(unmarked_solids) +
                                    " prop collision leaves do not match solid 7 in bit 31: the engine may trace those "
                                    "props with their low detail shape");
        const auto undrawn = [&](const TriangleKey &k) { return !material_drawn[k.material]; };
        std::erase_if(render_keys, undrawn);
        std::erase_if(collision_keys, undrawn);
        if (comparable)
            same_triangle_coverage(render_keys, collision_keys);
        s3_lumps::check(image);
        next.world_bounds = actual_world;
        next.render_vertices = vertex_count;
        next.collision_vertices = (world_packed ? packed_count : position_count) - collision_base;
        next.collision_nodes = node_count;
        next.collision_leaf_dwords = leaf_words;
        output = std::move(next);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool validate_candidate(const Container &image, std::string &error)
{
    if (has_placeholder_models(image))
    {
        Container world;
        if (!normalize_trigger_models(image, world, error))
            return false;
        return validate_candidate(world, error);
    }
    // The spatial emitter writes an AABB hierarchy whenever the world has more objects than one u8 leaf holds;
    // validate the candidate in the profile it was written in, not only the one-leaf single cell.
    const auto &root = image.lumps[0x77].bytes;
    if (root.size() > 32 && root[12] != 0)
        return validate_hierarchical_candidate(image, error);
    GeometryInfo geometry;
    if (!validate_candidate_geometry(image, geometry, error))
        return false;
    try
    {
        StaticPropDictionary static_props;
        if (!validate_static_prop_dictionary(image.lumps[0x23].bytes, static_props, error))
            return false;
        const auto mesh_count = geometry.meshes.size();
        need(mesh_count <= HierarchyFieldWidths::leaf_objects,
             "Single-cell map file exceeds the u8 per-cell mesh reference count");
        const auto actual_world = geometry.world_bounds;
        std::vector<CompileBounds> actual_mesh_bounds;
        for (const auto &mesh : geometry.meshes)
            actual_mesh_bounds.push_back(mesh.bounds);
        // Validate the bounded spatial writer's actual mesh references/bounds.
        const auto prop_count = static_props.instances.size(), object_count = mesh_count + prop_count,
                   prop_base = (mesh_count + 63) & ~std::size_t(63);
        need(object_count <= 255, "Static props and meshes exceed single-cell reference capacity");
        // Totals are read for nodes with children only, so the row of this childless node may be absent.
        need(image.lumps[0x25].bytes.empty() ||
                 (image.lumps[0x25].bytes.size() == 4 && u32(image.lumps[0x25].bytes, 0) == object_count),
             "Cell object-reference total mismatch");
        need(image.lumps[0x27].bytes.size() == 2, "Single-node fade count mismatch");
        need(image.lumps[0x6a].bytes.size() == 8 && u32(image.lumps[0x6a].bytes, 0) == 0xffffffff &&
                 u32(image.lumps[0x6a].bytes, 4) == 0,
             "Invalid terminal cell BSP node");
        auto &cells = image.lumps[0x6b].bytes;
        // Flag bit 2 has no known engine effect.
        need(cells.size() == 8 && u16(cells, 0) == 0 && u16(cells, 2) == 0 && (u16(cells, 4) & ~4) == 1 &&
                 u16(cells, 6) == 65535,
             "Unsupported single-cell flags/portals profile");
        auto &cell = image.lumps[0x77].bytes;
        // Bit 30 of both words is optional.
        need(cell.size() == 32 && (u32(cell, 12) & ~0x40000000u) == 0 &&
                 (u32(cell, 28) & ~0x40000000u) == object_count,
             "Invalid single-cell AABB reference metadata");
        CompileBounds cell_bounds{vec(cell, 0), vec(cell, 16)};
        ordered(cell_bounds);
        need(contains(cell_bounds, actual_world), "Cell AABB fails to enclose world geometry");
        // The engine skips the node with all its objects by this word: it may be larger than the rule asks, never
        // smaller. A prop without an authored distance fades by its model, never below the engine floor.
        double largest_fade = mesh_count ? NodeFadeInfinite : 0;
        for (const auto &prop : static_props.instances)
            largest_fade = std::max(largest_fade, tf2_visibility::prop_fade(prop, tf2_visibility::prop_fade_floor()));
        const std::array<double, 3> cell_low{cell_bounds.minimum.x, cell_bounds.minimum.y, cell_bounds.minimum.z},
            cell_high{cell_bounds.maximum.x, cell_bounds.maximum.y, cell_bounds.maximum.z};
        need(u16(image.lumps[0x27].bytes, 0) >=
                 node_fade_word(object_count, largest_fade, node_box_half_diagonal(cell_low, cell_high)),
             "Node fade distance hides objects in range");
        auto &refs = image.lumps[0x78].bytes;
        auto &ref_bounds = image.lumps[0x79].bytes;
        need(records(refs, 4, 255) == object_count && records(ref_bounds, 32, 255) == object_count,
             "Cell reference/bounds count mismatch");
        std::vector<bool> referenced(mesh_count), referenced_props(prop_count);
        for (std::size_t i = 0; i < object_count; ++i)
        {
            auto object = u32(refs, i * 4);
            CompileBounds b{vec(ref_bounds, i * 32), vec(ref_bounds, i * 32 + 16)};
            // Rows are clipped to the cell. Shipped maps hold rows the clipping left inverted on an axis: such an axis
            // has no extent to test.
            CompileBounds outer = cell_bounds;
            const auto skip_inverted = [&](double Vec3::*axis) {
                if (b.minimum.*axis <= b.maximum.*axis)
                    return;
                outer.minimum.*axis = b.minimum.*axis = -std::numeric_limits<double>::infinity();
                outer.maximum.*axis = b.maximum.*axis = std::numeric_limits<double>::infinity();
            };
            skip_inverted(&Vec3::x);
            skip_inverted(&Vec3::y);
            skip_inverted(&Vec3::z);
            need(u32(ref_bounds, i * 32 + 12) == 0 && u32(ref_bounds, i * 32 + 28) == 0 && contains(outer, b),
                 "Invalid cell object bounds");
            if (object < mesh_count)
            {
                need(!referenced[object] && contains(b, actual_mesh_bounds[object]),
                     "Invalid, duplicate or unbounded cell mesh reference");
                referenced[object] = true;
            }
            else
            {
                need(object >= prop_base && object - prop_base < prop_count && !referenced_props[object - prop_base],
                     "Invalid or duplicate static-prop object reference");
                referenced_props[object - prop_base] = true;
            }
        }
        const auto level = read_level_info(image);
        need(level.opaque_end == mesh_count && level.decal_end == mesh_count && level.transparent_end == mesh_count &&
                 level.first_prop == prop_base && level.props == prop_count &&
                 level.models == leading_model_rows(image.lumps[0x0e].bytes),
             "LevelInfo world/mesh/model counts inconsistent");
        need(std::abs(length(level.sun) - 1) <= 1e-4, "LevelInfo sun normal is not unit length");
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}

namespace rsr::map::bsp
{
bool validate_authored_candidate(const Container &image, std::string &error)
{
    if (!check_probe_parents(image, error))
        return false;
    if (has_brush_models(image))
    {
        // All models are checked as geometry; the checks of the world's own tables then run without brush models.
        Container models, world;
        const bool placeholders = has_placeholder_models(image);
        if (placeholders && !normalize_trigger_models(image, models, error))
            return false;
        const auto &full = placeholders ? models : image;
        GeometryInfo geometry;
        return validate_candidate_geometry(full, geometry, error, true) &&
               world_without_brush_models(full, world, error) &&
               validate_authored_candidate(world, error);
    }
    const auto &sky_cells = image.lumps[0x6b].bytes;
    if (sky_cells.size() == 16 && (sky_cells[12] & ~4) == 3 && sky_cells[13] == 0 && image.lumps[0x24].bytes.empty())
        return validate_projected_sky_static_props_candidate(image, error);
    if (has_placeholder_models(image))
    {
        Container world;
        if (!normalize_trigger_models(image, world, error))
            return false;
        return validate_authored_candidate(world, error);
    }
    const auto &mesh = image.lumps[0x50].bytes;
    if (mesh.size() >= 28)
    {
        auto flags = std::uint32_t(mesh[24]) | (std::uint32_t(mesh[25]) << 8) | (std::uint32_t(mesh[26]) << 16) |
                     (std::uint32_t(mesh[27]) << 24);
        if ((flags & 0x600u) == 0x200u)
            return ::rsr::map::validate_baked_candidate(image, error);
    }
    const auto &level = image.lumps[0x7b].bytes;
    if (level.size() == 36)
    {
        auto read = [&](std::size_t at) {
            return std::uint32_t(level[at]) | (std::uint32_t(level[at + 1]) << 8) |
                   (std::uint32_t(level[at + 2]) << 16) | (std::uint32_t(level[at + 3]) << 24);
        };
        if (read(4) > read(0))
            return validate_complete_decal_candidate(image, error);
    }
    if (!image.lumps[0x24].bytes.empty())
        return validate_complete_water_candidate(image, error);
    const auto &hierarchy = image.lumps[0x77].bytes;
    if (hierarchy.size() > 32 && hierarchy[12] != 0)
        return validate_hierarchical_candidate(image, error);
    return validate_candidate(image, error);
}
}
