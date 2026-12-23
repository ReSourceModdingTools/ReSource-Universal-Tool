#pragma once
#include "formats/map_bsp.hpp"
#include "modules/ReBuild/map_bsp_mesh_bounds.hpp"
#include "modules/ReBuild/map_bsp_node_fade.hpp"
#include "foundation/map_bsp_vertex_profile.hpp"
#include "formats/map_static_props.hpp"
#include "modules/ReBuild/map_world_collision_packet.hpp"
#include "modules/ReBuild/bsp_visibility_format.hpp"
#include "foundation/rb_profile.hpp"
#include "foundation/core.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace rsr::map::bsp::tf2_visibility
{
using U = std::uint32_t;
using View = std::span<const std::uint8_t>;
using Buffer = std::vector<std::uint8_t>;
using Ordinals = std::map<U, U>;
struct Counts
{
    std::size_t meshes{}, props{}, deferred_water{};
};

inline void check(bool valid, const char *message)
{
    if (!valid)
        throw std::runtime_error(message);
}
template <class T> inline T read(View bytes, std::size_t at)
{
    check(at <= bytes.size() && sizeof(T) <= bytes.size() - at, "Truncated visibility record");
    T value;
    std::memcpy(&value, bytes.data() + at, sizeof value);
    return value;
}
inline U word(View b, std::size_t p)
{
    return read<U>(b, p);
}
inline U half(View b, std::size_t p)
{
    return read<std::uint16_t>(b, p);
}
inline void put(Buffer &b, std::size_t p, U value)
{
    check(p <= b.size() && b.size() - p >= 4, "Visibility write outside table");
    std::memcpy(b.data() + p, &value, 4);
}
inline std::size_t rows(View b, std::size_t stride)
{
    check(b.size() % stride == 0, "Partial visibility record");
    return b.size() / stride;
}
inline float coordinate(View b, std::size_t p)
{
    const auto value = read<float>(b, p);
    check(std::isfinite(value), "Nonfinite visibility coordinate");
    return value;
}
// AABB extents may be +/-infinity (unbounded root cells in TF|2 BSPs); only NaN is invalid.
inline float extent(View b, std::size_t p)
{
    const auto value = read<float>(b, p);
    check(!std::isnan(value), "NaN visibility bound");
    return value;
}

// modules/ReBuild/map_bsp_apex_meshes.inl and map_bsp_geometry.cpp. Measure target
// triangles so stream repacking and submodel retention cannot stale 51.
inline Buffer mesh_bounds(const Container &image)
{
    const auto &l = image.lumps;
    const View m = l[0x50].bytes, s = l[0x52].bytes, ix = l[0x4f].bytes, pos = l[3].bytes;
    const auto count = rows(m, 28), indices = rows(ix, 2), positions = rows(pos, 12), sorts = rows(s, 12);
    check(count && count <= visibility_format::packed_index_rows, "Invalid visibility mesh count");
    Buffer out(count * 32);
    if (l[0x51].bytes.size() == out.size())
        out = l[0x51].bytes;
    for (std::size_t i = 0; i < count; ++i)
    {
        const auto p = i * 28;
        const auto profile = vertex_profile47(word(m, p + 24));
        const View vertices = l[profile.lump].bytes;
        const auto n = rows(vertices, profile.stride);
        const std::size_t first = word(m, p), size = 3u * half(m, p + 4), sort = half(m, p + 22);
        check(sort < sorts && first <= indices && size <= indices - first, "Invalid mesh bounds input range");
        const std::size_t base = word(s, sort * 12 + 8);
        std::vector<std::array<float, 3>> points(size);
        for (std::size_t j = 0; j < size; ++j)
        {
            const auto v = base + half(ix, (first + j) * 2);
            check(v < n, "Mesh bounds vertex outside stream");
            const std::size_t id = word(vertices, v * profile.stride);
            check(id < positions, "Mesh bounds position outside stream");
            for (unsigned k = 0; k < 3; ++k)
                points[j][k] = coordinate(pos, id * 12 + k * 4);
        }
        // A source row stays when its box, which may be yawed, holds every vertex. The radius must reach the farthest
        // vertex from the row's own center. Any other row is measured again as a whole, so its 4 fields always agree.
        auto row = read<MeshBoundsRow>(out, i * 32);
        const auto fields = std::bit_cast<std::array<float, 8>>(row);
        const auto kept = std::all_of(fields.begin(), fields.end(), [](float x) { return std::isfinite(x); }) &&
                          row.radius >= 0 &&
                          std::all_of(row.extents, row.extents + 3, [](float x) { return x >= 0; }) &&
                          std::all_of(points.begin(), points.end(),
                                      [&](const auto &point) { return mesh_bounds_contains(row, point); });
        if (kept)
            for (const auto &point : points)
                row.radius = std::max(row.radius, mesh_bounds_round_up(std::hypot(double(point[0]) - row.center[0],
                                                                                 double(point[1]) - row.center[1],
                                                                                 double(point[2]) - row.center[2])));
        else
            row = mesh_bounds_row(points, [](const auto &point) -> const auto & { return point; });
        const auto stored = std::bit_cast<std::array<U, 8>>(row);
        for (unsigned k = 0; k < 8; ++k)
        {
            check(std::isfinite(std::bit_cast<float>(stored[k])), "Unrepresentable mesh bounds");
            put(out, i * 32 + k * 4, stored[k]);
        }
    }
    return out;
}

// LevelInfo +32: leading lump 0x0E rows with meshes (+28) or collision data (+32 to +63, all 0 in a bounds-only row).
// Bounds-only trigger volumes follow them.
inline U models_with_data(View models)
{
    rows(models, 64);
    return U(leading_model_rows(models));
}

// Fade distance of a static prop for lump 0x27. A row without an authored distance takes it from its model, which the
// row does not hold: `unauthored` is the caller's bound for that case. The engine floor is the
// lowest distance any prop can have.
inline double prop_fade_floor()
{
    static const double floor = [] {
        const auto *root = rb_profile_json("formats/rbsp47.json");
        const auto *fade = root ? rb_profile::member(root, "static_prop_fade") : nullptr;
        return fade ? rb_profile::real(*fade, "floor", 0) : 0.0;
    }();
    return floor;
}
// Distance the engine gives a row without an authored one: from the model's studio flags and
// fadeDistance, else from half the diagonal of its unscaled bounds.
inline double model_prop_fade(U studio_flags, double fade_distance, double half_diagonal, double scale)
{
    const auto *root = rb_profile_json("formats/rbsp47.json");
    const auto *rule = root ? rb_profile::member(root, "static_prop_fade") : nullptr;
    if (!rule)
        return NodeFadeInfinite;
    const auto value = [&](const char *key) { return rb_profile::real(*rule, key, 0); };
    const double fade = studio_flags & U(value("noForcedFadeFlag")) ? value("noFadeDistance")
                        : fade_distance > 0                         ? fade_distance * scale
                                            : std::max(value("defaultMin"), half_diagonal * scale * value("defaultScale"));
    return std::max(fade, prop_fade_floor());
}
inline double prop_fade(const StaticPropInstance &prop, double unauthored)
{
    return prop.fade > 0 ? std::max(double(prop.fade), prop_fade_floor()) : unauthored;
}
// Fade distance of every row as the engine derives it: the authored distance, else the model rule when the row's
// provider carries the studio header values, else never. A model listed more than once keeps its largest distance,
// because a node word may be larger than the rule asks and never smaller. A checker that has only the map (no
// providers) uses prop_fade(row, prop_fade_floor()) as the least distance a row can have.
inline std::vector<double> prop_fades(const StaticPropDictionary &dictionary,
                                      std::span<const StaticPropModelBounds> models)
{
    std::map<std::string_view, std::vector<const StaticPropModelBounds *>> listings;
    for (const auto &model : models)
        listings[model.model].push_back(&model);
    std::vector<double> fades;
    fades.reserve(dictionary.instances.size());
    for (const auto &prop : dictionary.instances)
    {
        double fade = prop_fade(prop, NodeFadeInfinite);
        const auto found = prop.fade > 0 ? listings.end() : listings.find(prop.model);
        if (found != listings.end())
        {
            // The row stores its scale as a float; take the larger of both readings.
            const double scale = std::max(double(prop.scale), double(float(prop.scale)));
            fade = 0;
            for (const auto *model : found->second)
            {
                const auto &b = model->bounds;
                const std::array<double, 3> lo{b.minimum.x, b.minimum.y, b.minimum.z},
                    hi{b.maximum.x, b.maximum.y, b.maximum.z};
                const double half = node_box_half_diagonal(lo, hi);
                fade = std::max(fade, model->studio_flags && std::isfinite(half) && std::isfinite(scale)
                                          ? model_prop_fade(*model->studio_flags, model->fade_distance, half, scale)
                                          : NodeFadeInfinite);
            }
        }
        fades.push_back(fade);
    }
    return fades;
}

// The S3 view setup sets (cell count + 2) * 4 bytes in a 1024-entry stack array without a size check.
inline constexpr std::size_t engine_cells = 1024 - 2;

// S3 loads 75/76 as 12-byte vertices and 16-bit indices.
// and passes those exact pointers/counts to occluder buffer creation.
// BSP37 compatibility is conditional on the same spans and valid indices.
inline void occlusion(View vertices, View indices)
{
    const auto n = rows(vertices, 12);
    check(vertices.empty() == indices.empty(), "Incomplete occluder buffers");
    for (std::size_t i = 0; i < vertices.size(); i += 4)
        coordinate(vertices, i);
    rows(indices, 2);
    for (std::size_t i = 0; i < indices.size(); i += 2)
        check(half(indices, i) < n, "Occluder index outside vertex buffer");
}

// Exact portal edge intersections: 72 holds 8 u16 edges per row, 73 the vertex of each, 74 one {first row, row count}
// per edge of 6E. The engine loop reads at least 1 row and stops on an exact compare.
inline void intersections(View hits, View points, View ranges, std::size_t edges, std::size_t vertices)
{
    const auto n = rows(hits, 16);
    check(rows(points, 16) == n && rows(ranges, 8) == edges, "Invalid portal intersection table sizes");
    for (std::size_t p = 0; p < hits.size(); p += 2)
    {
        const auto edge = half(hits, p);
        check(edge == visibility_format::u16_none || (edge < edges && half(points, p) < vertices),
              "Invalid portal intersection reference");
    }
    for (std::size_t p = 0; p < ranges.size(); p += 8)
    {
        const std::size_t first = word(ranges, p), count = word(ranges, p + 4);
        check(count && first <= n && count <= n - first, "Invalid portal intersection range");
    }
}

// S3 visibility and modules/ReBuild/map_portal_load.hpp.
inline void portals(Container &image, std::size_t plane_base, std::size_t plane_count)
{
    auto &l = image.lumps;
    auto &splits = l[0x6a].bytes;
    auto &doors = l[0x6c].bytes;
    const View cells = l[0x6b].bytes, points = l[0x6d].bytes, edges = l[0x6e].bytes, vertices = l[0x70].bytes,
               links = l[0x71].bytes;
    const auto ns = rows(splits, 8), nc = rows(cells, 8), nd = rows(doors, 12), np = rows(points, 12),
               ne = rows(edges, 4), nr = rows(vertices, 2);
    check(ns && nc && nc <= engine_cells && nd <= visibility_format::u16_none &&
              rows(l[0x6f].bytes, 16) == np && rows(links, 2) == nr,
          "Invalid portal table sizes");
    auto relocate = [&](Buffer &b, std::size_t p) {
        const auto id = word(b, p);
        check(id < plane_count && plane_base + id < UINT32_MAX, "Invalid visibility plane");
        put(b, p, U(plane_base + id));
    };
    std::vector<bool> reached(ns), terminal(nc);
    reached[0] = true;
    for (std::size_t i = 0; i < ns; ++i)
    {
        const std::size_t child = word(splits, i * 8 + 4);
        check(reached[i], "Unreachable cell split");
        if (word(splits, i * 8) == UINT32_MAX)
        {
            check(child < nc, "Invalid terminal cell");
            terminal[child] = true;
        }
        else
        {
            relocate(splits, i * 8);
            check(child > i && child < ns - 1 && !reached[child] && !reached[child + 1], "Cyclic or shared cell split");
            reached[child] = reached[child + 1] = true;
        }
    }
    for (std::size_t i = 0; i < points.size(); i += 4)
        coordinate(points, i);
    for (std::size_t i = 0; i < edges.size(); i += 2)
        check(half(edges, i) < np, "Invalid portal edge endpoint");
    std::size_t cursor = 0;
    for (std::size_t i = 0; i < nc; ++i)
    {
        const auto count = half(cells, i * 8);
        check(terminal[i] && half(cells, i * 8 + 2) == cursor && count <= nd - cursor, "Invalid cell portal range");
        for (unsigned j = 0; j < count; ++j, ++cursor)
        {
            const auto p = cursor * 12;
            const std::size_t first = half(doors, p + 4), size = doors[p + 2], to = half(doors, p + 6);
            // Types: 0 opening, 1 sky, 2 and 3 water surfaces. Only sky leads to the pseudo cell after the real ones.
            const unsigned type = doors[p + 1];
            check(doors[p] <= 1 && type <= 3 && size >= 3 && first <= nr && size <= nr - first &&
                      (type == 1 ? to == nc + 1 : to < nc && to != i),
                  "Invalid portal destination or polygon");
            relocate(doors, p + 8);
            for (auto k = first; k < first + size; ++k)
                check(half(vertices, k * 2) < np && (half(links, k * 2) >> 1) < ne, "Invalid portal reference");
        }
    }
    check(cursor == nd, "Unowned portal records");
    intersections(l[0x72].bytes, l[0x73].bytes, l[0x74].bytes, ne, np);
}

// Operates on a private staging image with converted meshes, prop dictionary
// and 36-byte level info. Discard the staging image on failure. Plane prefix
// belongs to other conversion stages. Mesh and prop maps are source -> target.
inline Counts convert(View source, Container &image, const Ordinals &meshes, const Ordinals &props)
{
    check(source.size() >= 2064 && word(source, 0) == 0x50534272 && word(source, 4) == 37 && word(source, 12) == 127 &&
              image.version == 47 && image.max_lump == 127,
          "Expected decoded BSP37 and BSP47 staging image");
    auto get = [&](unsigned id) {
        const auto d = 16 + id * 16;
        const std::size_t p = word(source, d), size = word(source, d + 4);
        check(!word(source, d + 12) && p <= source.size() && size <= source.size() - p && (!size || p >= 2064),
              "Invalid internal visibility descriptor");
        return source.subspan(p, size);
    };
    auto &l = image.lumps;
    auto &level = l[0x7b].bytes;
    const auto old = get(0x7b);
    check(old.size() == 28 && level.size() == 36, "Invalid visibility level info");
    const auto visible = word(old, 8), prop_count = word(old, 12), target_visible = word(level, 8),
               target_base = word(level, 12), target_props = word(level, 16);
    check(visible <= visibility_format::u16_rows && prop_count <= visibility_format::u16_rows &&
              target_visible <= rows(l[0x50].bytes, 28) && target_visible <= target_base &&
              target_base <= visibility_format::packed_index_rows &&
              target_props <= visibility_format::packed_index_rows,
          "Invalid visibility object intervals");
    const auto base = (visible + 63u) & ~63u;
    const auto planes = get(1), nodes = get(0x77), ids = get(0x78), boxes = get(0x79);
    const auto plane_count = rows(planes, 16), prefix = rows(l[1].bytes, 16);
    const auto n = rows(nodes, 32), refs = rows(ids, 2), cells = rows(get(0x6b), 8);
    check(plane_count && cells && cells <= engine_cells && cells <= n &&
              n <= visibility_format::packed_index_rows && refs <= visibility_format::packed_range_rows &&
              rows(boxes, 32) == refs,
          "Invalid cell AABB table sizes");
    // Staged copies of the source streams must fit in free physical memory.
    std::size_t budget = std::size_t(rsr::available_physical_memory());
    for (unsigned id : {1u, 0x6au, 0x6bu, 0x6cu, 0x6du, 0x6eu, 0x6fu, 0x70u, 0x71u, 0x72u, 0x73u, 0x74u, 0x75u, 0x76u,
                        0x77u, 0x78u, 0x79u})
    {
        const auto b = get(id);
        check(b.size() <= budget, "Source visibility streams exceed free memory");
        budget -= b.size();
        if (id == 1 || id == 0x78 || id == 0x79)
            continue;
        if ((id == 0x75 || id == 0x76) && b.empty())
            continue;
        l[id] = {Buffer(b.begin(), b.end()), word(source, 24 + id * 16), 0};
    }
    occlusion(get(0x75), get(0x76));
    occlusion(l[0x75].bytes, l[0x76].bytes);
    for (std::size_t p = 0; p < planes.size(); p += 4)
        coordinate(planes, p);
    portals(image, prefix, plane_count);
    l[1].bytes.insert(l[1].bytes.end(), planes.begin(), planes.end());
    l[0x51] = {mesh_bounds(image), 0, 0};
    Counts counts;
    // Cell +6 water keys stay intact here; map_source_sky_routing.cpp maps them
    // through route_environment_water or defers them when no binding is given.
    put(level, 32, models_with_data(l[0x0e].bytes));

    // TF2: +12/+13 counts, +28/+30
    // ushort starts. S3: 8/22 packed ranges.
    // Use map_bsp_hierarchy.cpp's flag convention and contiguous subtree
    // layout for the bulk path. 27: rsr/map_bsp_node_fade.hpp.
    l[0x25] = {Buffer(n * 4), 0, 0};
    l[0x27] = {Buffer(n * 2), 0, 0};
    l[0x78] = {Buffer(refs * 4), 0, 0};
    l[0x79] = {Buffer(boxes.size()), word(source, 24 + 0x79 * 16), 0};
    auto &packed = l[0x77].bytes;
    StaticPropDictionary dictionary;
    std::string why;
    const bool read = !target_props || validate_static_prop_dictionary(l[0x23].bytes, dictionary, why,
                                                                       StaticPropFormatPolicy::source_render_subdivisions);
    check(read, ("Visibility static prop dictionary: " + why).c_str());
    check(!target_props || dictionary.instances.size() == target_props,
          "Visibility props differ from the static prop dictionary");
    std::vector<bool> visited(n), used(refs);
    std::size_t cursor = 0, visited_count = 0;
    struct Open
    {
        std::size_t node, begin, child, end;
        double fade; // largest fade distance in the subtree so far
        U word;      // largest child word so far
    };
    std::vector<Open> open; // path from the cell root; the format has no depth limit
    auto enter = [&](std::size_t i) {
        check(i < n && !visited[i], "Shared or cyclic cell AABB tree");
        double fade = 0;
        visited[i] = true;
        ++visited_count;
        const auto p = i * 32, begin = cursor;
        const std::size_t children = nodes[p + 12], own = nodes[p + 13], child = half(nodes, p + 28),
                          first = half(nodes, p + 30);
        check((!children || (child >= cells && child > i && child + children <= n)) && (!own || first + own <= refs),
              "Invalid cell AABB child or reference range");
        for (unsigned k = 0; k < 12; k += 4)
        {
            const auto lo = extent(nodes, p + k), hi = extent(nodes, p + k + 16);
            check(!(children || own) || lo <= hi, "Inverted nonempty cell AABB");
        }
        put(packed, p + 12, 0x40000000u | (U(children ? child : 0) << 8) | U(children));
        put(packed, p + 28, 0x40000000u | (U(begin) << 8) | U(own));
        for (std::size_t j = first; j < first + own; ++j)
        {
            check(!used[j], "Shared cell reference slot");
            used[j] = true;
            const auto id = half(ids, j * 2);
            U target;
            if (id < visible)
            {
                const auto it = meshes.find(id);
                check(it != meshes.end() && it->second < target_visible, "Unmapped visibility mesh");
                target = it->second;
                fade = NodeFadeInfinite;
                ++counts.meshes;
            }
            else
            {
                check(id >= base && id - base < prop_count, "Invalid source visibility prop");
                const auto it = props.find(id - base);
                check(it != props.end() && it->second < target_props, "Unmapped visibility prop");
                target = target_base + it->second;
                fade = std::max(fade, prop_fade(dictionary.instances[it->second], NodeFadeInfinite));
                ++counts.props;
            }
            put(l[0x78].bytes, cursor * 4, target);
            // Source bounds are copied verbatim. TF|2 compilers emit slightly inverted
            // (epsilon-shrunk) boxes for flat geometry, so inversion is valid source data.
            for (unsigned k = 0; k < 32; k += 4)
                extent(boxes, j * 32 + k);
            std::memcpy(l[0x79].bytes.data() + cursor * 32, boxes.data() + j * 32, 32);
            ++cursor;
        }
        open.push_back({i, begin, child, child + children, fade, 0});
    };
    for (std::size_t i = 0; i < cells; ++i)
    {
        enter(i);
        while (!open.empty())
        {
            if (auto &top = open.back(); top.child < top.end)
            {
                enter(top.child++); // `top` is stale after this
                continue;
            }
            const auto done = open.back();
            open.pop_back();
            const std::array lo{extent(nodes, done.node * 32), extent(nodes, done.node * 32 + 4),
                                extent(nodes, done.node * 32 + 8)};
            const std::array hi{extent(nodes, done.node * 32 + 16), extent(nodes, done.node * 32 + 20),
                                extent(nodes, done.node * 32 + 24)};
            // Source boxes need not nest, so the parent also takes its largest child word.
            const auto fade = std::max(
                done.word, U(node_fade_word(cursor - done.begin, done.fade, node_box_half_diagonal(lo, hi))));
            put(l[0x25].bytes, done.node * 4, U(cursor - done.begin));
            const auto stored = std::uint16_t(fade);
            std::memcpy(l[0x27].bytes.data() + done.node * 2, &stored, 2);
            if (!open.empty())
            {
                open.back().fade = std::max(open.back().fade, done.fade);
                open.back().word = std::max(open.back().word, fade);
            }
        }
    }
    check(visited_count == n && cursor == refs, "Orphan cell nodes or references");
    return counts;
}
} // namespace rsr::map::bsp::tf2_visibility
