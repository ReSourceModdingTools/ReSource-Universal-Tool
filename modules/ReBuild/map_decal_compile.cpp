// Original non-SOLID decal surface compiler. Native S3 measured flags0x100210,
//32B converter, ordinal1 mesh interval. No external editor/compiler code used.
#include "modules/ReBuild/map_decal_compile.hpp"
#include "rb_compile_lumps_s3.hpp"
#include "modules/ReBuild/map_bsp_hierarchy.hpp"
#include "formats/map_lighting_volumes.hpp"
#include "formats/map_static_props.hpp"
#include "modules/ReBuild/map_water_candidate_validate.hpp"
#include "modules/ReBuild/map_water_atlas.hpp"
#include "modules/ReBuild/map_water_bsp_collision.hpp"
#include "modules/ReBuild/map_water_spatial.hpp"
#include "modules/ReBuild/map_water_vertex.hpp"
#include <string_view>
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <map>
#include <set>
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
void need(bool passed, const std::string &text)
{
    if (!passed)
        need(false, std::string(text).c_str());
}
std::uint16_t w16(const Bytes &b, std::size_t p)
{
    need(p <= b.size() && 2 <= b.size() - p, "Truncated decal candidate ushort");
    return std::uint16_t(b[p]) | std::uint16_t(b[p + 1]) << 8;
}
std::uint32_t w32(const Bytes &b, std::size_t p)
{
    return w16(b, p) | (std::uint32_t(w16(b, p + 2)) << 16);
}
void put(Bytes &b, std::size_t p, std::uint32_t v)
{
    need(p <= b.size() && 4 <= b.size() - p, "Invalid decal patch offset");
    for (unsigned j = 0; j < 4; ++j)
        b[p + j] = std::uint8_t(v >> (j * 8));
}
void u16(Bytes &b, std::uint16_t v)
{
    b.push_back(std::uint8_t(v));
    b.push_back(std::uint8_t(v >> 8));
}
void u32(Bytes &b, std::uint32_t v)
{
    for (unsigned j = 0; j < 4; ++j)
        b.push_back(std::uint8_t(v >> (j * 8)));
}
double f32(const Bytes &b, std::size_t p)
{
    auto v = std::bit_cast<float>(w32(b, p));
    need(std::isfinite(v), "Nonfinite decal field");
    return v;
}
void f32(Bytes &b, double v)
{
    auto f = float(v);
    need(std::isfinite(v) && std::isfinite(f), "Decal float32 overflow");
    u32(b, std::bit_cast<std::uint32_t>(f));
}
Vec3 point(const Bytes &b, std::size_t p)
{
    return {f32(b, p), f32(b, p + 4), f32(b, p + 8)};
}
void point(Bytes &b, Vec3 p)
{
    f32(b, p.x);
    f32(b, p.y);
    f32(b, p.z);
}
CompileBounds empty()
{
    double inf = std::numeric_limits<double>::infinity();
    return {{inf, inf, inf}, {-inf, -inf, -inf}};
}
void extend(CompileBounds &b, Vec3 p)
{
    b.minimum = {std::min(b.minimum.x, p.x), std::min(b.minimum.y, p.y), std::min(b.minimum.z, p.z)};
    b.maximum = {std::max(b.maximum.x, p.x), std::max(b.maximum.y, p.y), std::max(b.maximum.z, p.z)};
}
bool encloses(CompileBounds a, CompileBounds b)
{
    return a.minimum.x <= b.minimum.x && a.minimum.y <= b.minimum.y && a.minimum.z <= b.minimum.z &&
           a.maximum.x >= b.maximum.x && a.maximum.y >= b.maximum.y && a.maximum.z >= b.maximum.z;
}
std::array<unsigned, 4> types(const Bytes &b, std::size_t n)
{
    auto c = w32(b, n * 64 + 56), d = w32(b, n * 64 + 60);
    return {c & 15, (c >> 4) & 15, d & 15, (d >> 4) & 15};
}
constexpr std::array<unsigned, 16> spatial{0x25, 0x27, 0x6a, 0x6b, 0x6c, 0x6d, 0x6e, 0x6f,
                                           0x70, 0x71, 0x72, 0x73, 0x74, 0x77, 0x78, 0x79};
GeometryInfo decode_geometry(const Container &image)
{
    GeometryInfo g;
    g.world_bounds = {point(image.lumps[0xe].bytes, 0), point(image.lumps[0xe].bytes, 12)};
    auto n = image.lumps[0x50].bytes.size() / 28;
    need(n && image.lumps[0x51].bytes.size() == n * 32, "Invalid decal mesh/bounds count");
    const auto &meshes = image.lumps[0x50].bytes;
    const auto &sorts = image.lumps[0x52].bytes;
    for (std::size_t m = 0; m < n; ++m)
    {
        auto at = m * 28, sort = std::size_t(w16(meshes, at + 22));
        need(sort < sorts.size() / 12, "Decal sort reference out of bounds");
        auto flags = w32(meshes, at + 24);
        auto stream = (flags & 0x600u) == 0x400u ? 0x47 : 0x49;
        auto stride = stream == 0x47 ? 20u : 32u;
        need((flags & 0x600u) == 0x400u || (flags & 0x600u) == 0x200u, "Unsupported vertex stream in decal candidate");
        auto first = w32(meshes, at);
        auto tri = std::size_t(w16(meshes, at + 4)), base = std::size_t(w32(sorts, sort * 12 + 8));
        need(tri && first <= image.lumps[0x4f].bytes.size() / 2 &&
                 tri * 3 <= image.lumps[0x4f].bytes.size() / 2 - first,
             "Invalid decal candidate index range");
        auto b = empty();
        std::vector<Vec3> points;
        points.reserve(tri * 3);
        for (std::size_t j = 0; j < tri * 3; ++j)
        {
            auto v = base + w16(image.lumps[0x4f].bytes, (std::size_t(first) + j) * 2);
            need(v < image.lumps[stream].bytes.size() / stride, "Decal vertex reference out of bounds");
            auto p = w32(image.lumps[stream].bytes, v * stride);
            need(p < image.lumps[3].bytes.size() / 12, "Decal position reference out of bounds");
            points.push_back(point(image.lumps[3].bytes, std::size_t(p) * 12));
            extend(b, points.back());
        }
        need(encloses(g.world_bounds, b), "Decal geometry extends outside world bounds");
        need(mesh_bounds_cover(image.lumps[0x51].bytes, m, points), "Decal mesh bounds do not enclose geometry");
        g.meshes.push_back({b, std::size_t(first) / 3, tri, w16(sorts, sort * 12)});
    }
    return g;
}
WaterPartition partition_from_collision(const Container &image, CompileBounds world)
{
    const auto &nodes = image.lumps[0x12].bytes;
    const auto &leaves = image.lumps[0x13].bytes;
    auto rows = image.lumps[0x24].bytes.size() / 12, properties = image.lumps[0x11].bytes.size() / 8;
    need(rows && properties >= rows, "Invalid decal/water row count");
    auto firstwater = properties - rows;
    auto root = w32(nodes, 52) >> 8;
    std::vector<WaterPartitionVolume> volumes(rows);
    std::vector<bool> used(rows);
    for (std::size_t n = root; n < nodes.size() / 64; ++n)
    {
        auto tag = types(nodes, n);
        for (unsigned slot = 0; slot < 4; ++slot)
            if (tag[slot] == 8)
            {
                auto at = std::size_t(w32(nodes, n * 64 + 48 + slot * 4) >> 8) * 4;
                auto property = std::size_t(w32(leaves, at + 88) & 4095);
                need(property >= firstwater && property < properties && !used[property - firstwater],
                     "Invalid decal/water collision identity");
                auto row = property - firstwater;
                used[row] = true;
                auto base = point(leaves, at + 4);
                float scale = float(f32(leaves, at + 16));
                auto b = empty();
                for (unsigned j = 0; j < 8; ++j)
                {
                    std::array<double, 3> p;
                    std::array<double, 3> o{base.x, base.y, base.z};
                    for (unsigned axis = 0; axis < 3; ++axis)
                    {
                        auto q = static_cast<std::int16_t>(w16(leaves, at + 20 + j * 6 + axis * 2));
                        volatile float v = static_cast<float>(int(q) * 65536) * scale;
                        p[axis] = v + float(o[axis]);
                    }
                    extend(b, {p[0], p[1], p[2]});
                }
                volumes[row] = {b, static_cast<std::int16_t>(row)};
            }
    }
    need(std::all_of(used.begin(), used.end(), [](bool v) { return v; }), "Unreachable decal/water identity");
    WaterPartition result;
    std::string error;
    need(partition_water_cells(world, volumes, result, error), error);
    return result;
}
void rebuild_spatial(Container &image, const GeometryInfo &g, const WaterPartition *partition, std::uint32_t opaque,
                     std::uint32_t decalend)
{
    std::string e;
    // This stage owns only the renderer intervals and prop-ID base (LevelInfo bytes 0..15). The
    // single-cell emitter writes a default LevelInfo (zero props, default sun, one model); keep the
    // fields later stages own (static-prop count, sun normal, model count) as already published.
    const Bytes published = image.lumps[0x7b].bytes;
    image.lumps[1].bytes.clear();
    for (auto id : spatial)
        image.lumps[id].bytes.clear();
    if (partition)
        need(emit_water_spatial(*partition, g, image, e), e.c_str());
    else
        need(emit_single_cell_world(g, image, e), e.c_str());
    if (published.size() == image.lumps[0x7b].bytes.size())
        std::copy(published.begin() + 16, published.end(), image.lumps[0x7b].bytes.begin() + 16);
    put(image.lumps[0x7b].bytes, 0, opaque);
    put(image.lumps[0x7b].bytes, 4, decalend);
    put(image.lumps[0x7b].bytes, 8, static_cast<std::uint32_t>(g.meshes.size()));
    put(image.lumps[0x7b].bytes, 12, (static_cast<std::uint32_t>(g.meshes.size()) + 63) & ~63u);
}
void bounded(const Container &image)
{
    need(image.version == 47 && image.max_lump == 127,
         "Unsupported decal container header");
    constexpr std::size_t container_limit = (std::numeric_limits<std::uint32_t>::max)();
    std::size_t bytes = 2064;
    for (const auto &l : image.lumps)
    {
        // Format bound: lump offsets and sizes are u32 fields.
        need(l.version == 0 && !l.four_cc && bytes <= container_limit && l.bytes.size() <= container_limit - bytes,
             "Invalid decal descriptor or byte budget");
        bytes = (bytes + l.bytes.size() + 3) & ~std::size_t(3);
    }
    need(bytes <= container_limit, "Decal aligned byte budget exceeded");
}
}
bool validate_complete_decal_candidate(const Container &source, std::string &error)
{
    error.clear();
    try
    {
        need(source.lumps[0xe].bytes.size() == 64 && source.lumps[0x7b].bytes.size() == 36,
             "Decal model/level metadata missing");
        Container canonical;
        const Container &image = canonical_render_tables(source, canonical);
        bounded(image);
        const auto &level = image.lumps[0x7b].bytes;
        auto opaque = std::size_t(w32(level, 0)), end = std::size_t(w32(level, 4)), total = std::size_t(w32(level, 8));
        need(opaque && opaque < end && end <= total, "Invalid decal LevelInfo interval");
        auto water = total - end;
        need(water == image.lumps[0x24].bytes.size() / 12, "Decal/water tail count mismatch");
        // Static props (and an optional projected-sky cell) are extra visibility objects after the
        // render meshes. Recover them from the published graph and prove that graph with them; the
        // decal-free projection below re-enters the same props so collision ordinals stay valid.
        StaticPropDictionary props;
        WaterPartition prop_partition;
        std::vector<WaterSpatialObject> water_props;
        std::vector<CompileBounds> dry_prop_bounds;
        {
            std::string prop_error;
            need(validate_static_prop_dictionary(image.lumps[0x23].bytes, props, prop_error), prop_error);
            need(w32(level, 16) == props.instances.size(), "Decal LevelInfo static-prop count mismatch");
            if (!props.instances.empty())
            {
                auto pg = decode_geometry(image);
                need(pg.meshes.size() == total, "Decal world mesh count mismatch");
                if (water)
                {
                    prop_partition = partition_from_collision(image, pg.world_bounds);
                    std::vector<CompileBounds> unused;
                    need(recover_water_spatial_objects(image, total, props.instances.size(), prop_partition,
                                                       water_props, unused, prop_error),
                         prop_error);
                    WaterPortalEncoding published;
                    need(encode_water_spatial(prop_partition, pg, water_props, published, prop_error), prop_error);
                    need(published.lumps[1].bytes == image.lumps[1].bytes,
                         "Decal/water plane table differs from the reconstructed props-inclusive graph");
                    // The rebuild knows only the map, so its node fade words are the least the engine can need
                    // (a prop's model can give a larger distance): the stored words may be larger, never smaller.
                    for (auto id : spatial)
                        if (id == 0x27)
                            need(validate_visibility_fades(image.lumps, published.lumps, prop_error), prop_error);
                        else
                            need(published.lumps[id].bytes == image.lumps[id].bytes,
                                 "Decal/water props-inclusive visibility graph differs from reconstructed geometry");
                }
                else
                {
                    need(validate_hierarchical_world_visibility(
                             pg, image, prop_error, StaticPropFormatPolicy::opaque_authored,
                             std::array<std::uint32_t, 3>{static_cast<std::uint32_t>(opaque),
                                                          static_cast<std::uint32_t>(end),
                                                          static_cast<std::uint32_t>(total)}),
                         prop_error);
                    // The hierarchy proof above guarantees each prop is referenced exactly once.
                    const auto &refs = image.lumps[0x78].bytes;
                    const auto base = std::size_t(w32(level, 12));
                    dry_prop_bounds.resize(props.instances.size());
                    for (std::size_t i = 0; i < refs.size() / 4; ++i)
                        if (const auto id = std::size_t(w32(refs, i * 4)); id >= base)
                            dry_prop_bounds[id - base] = {point(image.lumps[0x79].bytes, i * 32),
                                                          point(image.lumps[0x79].bytes, i * 32 + 16)};
                }
            }
        }
        std::string collision_error;
        if (water)
            need(validate_mixed_water_collision(image, collision_error), collision_error);
        auto g = decode_geometry(image);
        need(g.meshes.size() == total && w32(image.lumps[0xe].bytes, 28) == total, "Decal world mesh count mismatch");
        const auto &sorts = image.lumps[0x52].bytes;
        const auto &meshes = image.lumps[0x50].bytes;
        const auto &v = image.lumps[0x49].bytes;
        need(sorts.size() == total * 12 && v.size() % 32 == 0, "Decal stream/sort ownership mismatch");
        auto nv = image.lumps[0x47].bytes.size() / 20, basev = water * 4, basep = dry_position_rows(image) + water * 4,
             basen = nv + water * 8;
        // Index rows the opaque and water meshes own, padding included; the decal rows follow them.
        std::size_t base_indices = 0;
        for (std::size_t m = 0; m < total; ++m)
            if (m < opaque || m >= end)
                base_indices += mesh_index_rows(g.meshes[m].triangle_count);
        std::size_t decalverts = 0, decalindices = 0;
        std::set<std::uint32_t> materials;
        for (std::size_t m = opaque; m < end; ++m)
        {
            auto at = m * 28;
            auto sort = std::size_t(w16(meshes, at + 22));
            need(sort == opaque + water + (m - opaque), "Decal sort is not in owned append order");
            auto material = w16(sorts, sort * 12);
            need(material < image.lumps[2].bytes.size() / 16 && materials.insert(material).second,
                 "Decal material ownership duplicated or out of range");
            auto n = g.meshes[m].triangle_count * 3;
            // Format bound: the mesh stores its last vertex index (n - 1) and the index buffer stores mesh-relative
            // u16 indices, so one decal mesh holds at most 65536 vertices. No cumulative cap.
            need(n && n <= 65536, "Decal mesh exceeds its u16 vertex range");
            need(w32(meshes, at) == base_indices + decalindices && w16(meshes, at + 6) == 0 &&
                     w16(meshes, at + 8) == n - 1 && w32(meshes, at + 24) == 0x100210,
                 "Invalid native decal mesh fields");
            need(meshes[at + 10] == 2 && mesh_cubemap_valid(image.lumps[0x2a].bytes, meshes[at + 11]) &&
                     std::all_of(meshes.begin() + static_cast<std::ptrdiff_t>(at + 12),
                                 meshes.begin() + static_cast<std::ptrdiff_t>(at + 22), [](auto x) { return x == 0; }),
                 "Unsupported decal mesh metadata");
            need(w16(sorts, sort * 12 + 2) == 0 && w16(sorts, sort * 12 + 4) == 0 &&
                     w16(sorts, sort * 12 + 6) == n - 1 && w32(sorts, sort * 12 + 8) == basev + decalverts &&
                     w32(image.lumps[2].bytes, std::size_t(material) * 16 + 12) == 0x210,
                 "Invalid decal sort/atlas/material route");
            for (std::size_t j = 0; j < n; ++j)
            {
                auto p = (basev + decalverts + j) * 32;
                need(w16(image.lumps[0x4f].bytes, (base_indices + decalindices + j) * 2) == j,
                     "Decal index is not in owned triangle order");
                auto pi = w32(v, p), ni = w32(v, p + 4), ti = w32(v, p + 28);
                need(pi == basep + decalverts + j && ni == basen + (decalverts + j) * 2 && (ti & 0x7fffffff) == ni + 1,
                     "Decal position/normal/tangent index ownership mismatch");
                auto normal = point(image.lumps[0x1e].bytes, std::size_t(ni) * 12),
                     tangent = point(image.lumps[0x1e].bytes, std::size_t(ni + 1) * 12);
                need(std::abs(length(normal) - 1) < 1e-4 && std::abs(length(tangent) - 1) < 1e-4 &&
                         std::abs(dot(normal, tangent)) < 1e-4,
                     "Invalid decal normal/tangent basis");
                f32(v, p + 8);
                f32(v, p + 12);
                need(f32(v, p + 20) == .125 && f32(v, p + 24) == .125,
                     "Invalid decal atlas UV profile");
                auto position = point(image.lumps[3].bytes, std::size_t(pi) * 12);
                // Read back from float32 storage: finiteness is the format bound (no extra coordinate cap).
                need(std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z),
                     "Decal position is not finite");
                if (j % 3 == 2)
                {
                    auto a = point(image.lumps[3].bytes, std::size_t(pi - 2) * 12),
                         b = point(image.lumps[3].bytes, std::size_t(pi - 1) * 12);
                    const auto face = cross(b - a, position - a);
                    need(length(face) >= 1e-8, "Degenerate decal triangle");
                    need(dot(face, normal) < 0,
                         "Decal triangle faces away from its stored normal under the native clockwise convention");
                }
            }
            decalverts += n;
            decalindices += mesh_index_rows(g.meshes[m].triangle_count);
        }
        need(v.size() == (basev + decalverts) * 32 && image.lumps[3].bytes.size() == (basep + decalverts) * 12 &&
                 image.lumps[0x1e].bytes.size() == (basen + decalverts * 2) * 12 &&
                 image.lumps[0x4f].bytes.size() == (base_indices + decalindices) * 2,
             "Unowned appended decal table records");
        for (std::size_t m = 0; m < total; ++m)
            if (m < opaque || m >= end)
                need(!materials.contains(g.meshes[m].material),
                     "Decal material also routes to solid or water geometry");
        std::string why;
        need(validate_water_lightmap_atlas(image, why), why);
        const auto &atlas = image.lumps[0x53].bytes;
        need(atlas.size() == 8 && atlas[0] == 1 && atlas[1] == 0 && atlas[2] == 0 && atlas[3] == 0 &&
                 w16(atlas, 4) == 4 && w16(atlas, 6) == 4,
             "Decal atlas is not canonical4x4");
        for (std::size_t p = 0; p < 16; ++p)
            need(w32(image.lumps[0x62].bytes, p * 4) == 0x3fffffff &&
                     w32(image.lumps[0x62].bytes, (p + 16) * 4) == 0x007f7f7f,
                 "Decal atlas pixel profile differs");
        WaterPartition partition;
        if (water)
            partition = partition_from_collision(image, g.world_bounds);
        Container expected;
        for (auto id : {0xe, 0x50, 0x7b})
            expected.lumps[static_cast<std::size_t>(id)] = image.lumps[static_cast<std::size_t>(id)];
        rebuild_spatial(expected, g, water ? &partition : nullptr, static_cast<std::uint32_t>(opaque),
                        static_cast<std::uint32_t>(end));
        need(expected.lumps[0x7b].bytes == level, "Decal LevelInfo differs from reconstructed geometry");
        // With props the published graph was already proven props-inclusive above.
        if (props.instances.empty())
        {
            need(expected.lumps[1].bytes == image.lumps[1].bytes, "Decal planes differ from reconstructed geometry");
            for (auto id : spatial)
                need(expected.lumps[id].bytes == image.lumps[id].bytes,
                     "Decal spatial visibility or portal graph differs from reconstructed geometry");
        }
        Container projection = image;
        auto erase = [&](unsigned id, std::size_t stride) {
            auto &b = projection.lumps[id].bytes;
            b.erase(b.begin() + static_cast<std::ptrdiff_t>(opaque * stride),
                    b.begin() + static_cast<std::ptrdiff_t>(end * stride));
        };
        erase(0x50, 28);
        erase(0x51, 32);
        projection.lumps[0x52].bytes.resize((opaque + water) * 12);
        projection.lumps[0x49].bytes.resize(basev * 32);
        projection.lumps[3].bytes.resize(basep * 12);
        projection.lumps[0x1e].bytes.resize(basen * 12);
        projection.lumps[0x4f].bytes.resize(base_indices * 2);
        for (auto material : materials)
            put(projection.lumps[2].bytes, std::size_t(material) * 16 + 12, 0x400);
        put(projection.lumps[0xe].bytes, 28, static_cast<std::uint32_t>(opaque + water));
        g.meshes.erase(g.meshes.begin() + static_cast<std::ptrdiff_t>(opaque),
                       g.meshes.begin() + static_cast<std::ptrdiff_t>(end));
        if (!water)
        {
            projection.lumps[0x49].bytes.clear();
            projection.lumps[0x53].bytes.clear();
            projection.lumps[0x62].bytes.clear();
            projection.lumps[0x69].bytes.clear();
        }
        if (props.instances.empty())
        {
            rebuild_spatial(projection, g, water ? &partition : nullptr, static_cast<std::uint32_t>(opaque),
                            static_cast<std::uint32_t>(opaque));
            need(water ? validate_complete_water_candidate(projection, why) : validate_candidate(projection, why),
                 why);
            return true;
        }
        // Re-enter the same props (dictionary-order ids rebased past the decal-free mesh table)
        // through the encoder each prop route uses, then hand off to that route's validator.
        const auto meshes_left = static_cast<std::uint32_t>(g.meshes.size());
        const auto prop_base = (meshes_left + 63u) & ~63u;
        projection.lumps[1].bytes.clear();
        for (auto id : spatial)
            projection.lumps[id].bytes.clear();
        if (water)
        {
            auto rebased = water_props;
            for (std::size_t n = 0; n < rebased.size(); ++n)
                rebased[n].object = prop_base + static_cast<std::uint32_t>(n);
            need(emit_water_spatial(prop_partition, g, rebased, projection, why), why);
            put(projection.lumps[0x7b].bytes, 0, static_cast<std::uint32_t>(opaque));
            put(projection.lumps[0x7b].bytes, 4, static_cast<std::uint32_t>(opaque));
            put(projection.lumps[0x7b].bytes, 8, meshes_left);
            put(projection.lumps[0x7b].bytes, 12, prop_base);
            s3_lumps::carry_level_sun(image, projection);
            need(validate_complete_water_candidate(projection, why), why);
            return true;
        }
        std::vector<VisibilityObjectBounds> rebased;
        rebased.reserve(dry_prop_bounds.size());
        for (std::size_t n = 0; n < dry_prop_bounds.size(); ++n)
            rebased.push_back({prop_base + static_cast<std::uint32_t>(n), dry_prop_bounds[n]});
        need(emit_hierarchical_single_cell_world(g, rebased, projection, why), why);
        s3_lumps::carry_level_sun(image, projection);
        need(validate_hierarchical_candidate(projection, why), why);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool append_decal_bsp(std::span<const CompileTriangle> triangles, Container &image, GeometryInfo &geometry,
                      DecalCompileInfo &out, std::string &error, const WaterPartition *water_partition)
{
    error.clear();
    try
    {
        std::string why;
        bool water = !image.lumps[0x24].bytes.empty();
        need(water ? validate_complete_water_candidate(image, why) : validate_candidate(image, why), why);
        // Repair what the source data determines and report it; only geometry that cannot be drawn is left out.
        std::vector<std::string> notes;
        std::vector<CompileTriangle> kept;
        kept.reserve(triangles.size());
        for (std::size_t t = 0; t < triangles.size(); ++t)
        {
            auto triangle = triangles[t];
            const auto label =
                "decal triangle " + std::to_string(t) + " (material " + std::to_string(triangle.material) + "): ";
            auto face = cross(triangle.vertices[1].position - triangle.vertices[0].position,
                              triangle.vertices[2].position - triangle.vertices[0].position);
            if (!(length(face) >= 1e-8))
            {
                notes.push_back(label + "degenerate (no area), not emitted");
                continue;
            }
            face = normalized(face);
            bool renormalized = false;
            for (auto &vertex : triangle.vertices)
            {
                const auto size = length(vertex.normal);
                if (!std::isfinite(size) || size < 1e-8)
                {
                    vertex.normal = face;
                    renormalized = true;
                }
                else if (std::abs(size - 1) >= 1e-5)
                {
                    vertex.normal = vertex.normal * (1 / size);
                    renormalized = true;
                }
            }
            double facing = 0;
            for (const auto &vertex : triangle.vertices)
                facing += dot(vertex.normal, face);
            if (facing < 0)
            {
                // The authored normals state the visible side, so the winding follows them.
                std::swap(triangle.vertices[1], triangle.vertices[2]);
                face = face * -1;
                notes.push_back(label + "winding opposed its normals; winding reversed to match them");
            }
            for (auto &vertex : triangle.vertices)
                if (dot(vertex.normal, face) <= 0)
                {
                    vertex.normal = face;
                    renormalized = true;
                }
            if (renormalized)
                notes.push_back(label + "vertex normals were not unit length or opposed the face; normalized");
            kept.push_back(triangle);
        }
        if (kept.empty())
        {
            out = {};
            out.warnings = std::move(notes);
            return true;
        }
        need(water == (water_partition != nullptr),
             "Combined decal/water append requires matching validated partition metadata");
        auto old = image.lumps[0x50].bytes.size() / 28;
        need(geometry.meshes.size() == old, "Decal host geometry does not match BSP");
        auto opaque = w32(image.lumps[0x7b].bytes, 0);
        need(w32(image.lumps[0x7b].bytes, 4) == opaque, "Decal append requires no existing decal interval");
        std::map<std::uint32_t, std::vector<const CompileTriangle *>> groups;
        std::set<std::uint32_t> used;
        for (const auto &m : geometry.meshes)
            used.insert(m.material);
        for (const auto &triangle : kept)
        {
            need(triangle.material < image.lumps[2].bytes.size() / 16 && !used.contains(triangle.material),
                 "Decal material missing or also used by collision/water surface");
            groups[triangle.material].push_back(&triangle);
        }
        // Format bound: one mesh per decal material, and its last vertex index and mesh-relative indices are u16.
        for (const auto &[material, list] : groups)
            need(list.size() * 3 <= 65536, "Decal material " + std::to_string(material) +
                                               " exceeds the u16 vertex range of one mesh; split it across materials");
        Container next = image;
        GeometryInfo g = geometry;
        if (!water)
        {
            WaterAtlasInfo atlas;
            need(append_water_lightmap_atlas(next, native_fullbright_water_atlas(), atlas, why), why);
        }
        Bytes appended_meshes, appended_bounds;
        std::vector<MeshInfo> appended_geometry;
        for (const auto &[material, list] : groups)
        {
            auto first = next.lumps[0x4f].bytes.size() / 2, base = next.lumps[0x49].bytes.size() / 32,
                 sort = next.lumps[0x52].bytes.size() / 12;
            std::vector<WaterVertex32> records;
            records.reserve(list.size() * 3);
            auto b = empty();
            for (const auto *triangle : list)
            {
                auto a = triangle->vertices[0], c = triangle->vertices[1], d = triangle->vertices[2];
                auto edge1 = c.position - a.position, edge2 = d.position - a.position;
                need(length(cross(edge1, edge2)) >= 1e-8, "Degenerate decal triangle");
                const auto label = "decal triangle " + std::to_string(std::size_t(triangle - kept.data())) +
                                   " (material " + std::to_string(triangle->material) + "): ";
                // Any unit vector perpendicular to n: the tangent when the UVs carry no direction.
                auto perpendicular = [](Vec3 n) {
                    return normalized(cross(n, std::abs(n.z) < .9 ? Vec3{0, 0, 1} : Vec3{1, 0, 0}));
                };
                double du1 = c.uv[0] - a.uv[0], dv1 = c.uv[1] - a.uv[1], du2 = d.uv[0] - a.uv[0],
                       dv2 = d.uv[1] - a.uv[1], det = du1 * dv2 - du2 * dv1;
                // A tangent the source vertex carries (an imported map) is kept with its binormal sign. Only the
                // other vertices take theirs from the UVs, and only they are reported when the UVs give none.
                std::array<std::optional<CarriedTangent>, 3> carried;
                for (std::size_t j = 0; j < 3; ++j)
                    carried[j] = carried_tangent(triangle->vertices[j].tangent, triangle->vertices[j].normal);
                const bool derived = !(carried[0] && carried[1] && carried[2]);
                Vec3 rawt, rawb;
                if (std::isfinite(det) && std::abs(det) > 1e-12)
                {
                    rawt = (edge1 * dv2 - edge2 * dv1) * (1 / det);
                    rawb = (edge2 * du1 - edge1 * du2) * (1 / det);
                }
                else
                {
                    const auto face = normalized(cross(edge1, edge2));
                    rawt = perpendicular(face);
                    rawb = cross(face, rawt);
                    if (derived)
                        notes.push_back(label + "UVs define no tangent direction; a tangent perpendicular to the "
                                                "face is used");
                }
                // Source order faces the normal counterclockwise; the engine draws clockwise faces, as solid and water
                // meshes do, so the last 2 vertices trade places.
                for (const std::size_t j : {0, 2, 1})
                {
                    const auto &vertex = triangle->vertices[j];
                    auto normal = vertex.normal;
                    need(std::abs(length(normal) - 1) < 1e-5, "Decal normal must be unit length");
                    auto tangent = carried[j] ? carried[j]->direction : rawt - normal * dot(rawt, normal);
                    if (!(length(tangent) > 1e-8))
                    {
                        tangent = perpendicular(normal);
                        notes.push_back(label + "UV tangent is parallel to the normal; a perpendicular tangent is used");
                    }
                    tangent = normalized(tangent);
                    need(dot(normal, cross(edge1, edge2)) > 0, "Decal normal opposes triangle winding");
                    auto pi = next.lumps[3].bytes.size() / 12, ni = next.lumps[0x1e].bytes.size() / 12;
                    need(pi < INT32_MAX && ni + 1 < INT32_MAX, "Decal table index overflow");
                    for (double coordinate : {vertex.position.x, vertex.position.y, vertex.position.z})
                        need(std::isfinite(coordinate) && std::isfinite(float(coordinate)),
                             "Decal position does not fit finite float32");
                    point(next.lumps[3].bytes, vertex.position);
                    point(next.lumps[0x1e].bytes, normal);
                    point(next.lumps[0x1e].bytes, tangent);
                    auto p = point(next.lumps[3].bytes, pi * 12);
                    extend(b, p);
                    WaterVertex32 record;
                    record.position_index = static_cast<std::uint32_t>(pi);
                    record.normal_index = static_cast<std::uint32_t>(ni);
                    record.uv_at8 = vertex.uv;
                    record.uv_at20 = {.125, .125};
                    record.color = vertex.color;
                    const bool negative =
                        carried[j] ? carried[j]->negative : dot(cross(normal, tangent), rawb) < 0;
                    record.second_normal_with_sign =
                        static_cast<std::uint32_t>(ni + 1) | (negative ? 0x80000000u : 0);
                    records.push_back(record);
                    u16(next.lumps[0x4f].bytes, static_cast<std::uint16_t>(records.size() - 1));
                }
            }
            for (auto n = records.size(); n < mesh_index_rows(list.size()); ++n)
                u16(next.lumps[0x4f].bytes, static_cast<std::uint16_t>(records.size() - 1));
            const auto bounds_row = mesh_bounds_row(records, [&](const WaterVertex32 &record) {
                const auto p = point(next.lumps[3].bytes, std::size_t(record.position_index) * 12);
                return std::array<double, 3>{p.x, p.y, p.z};
            });
            need(!water || encloses(g.world_bounds, b), "Decal extends outside the existing water cell envelope");
            extend(g.world_bounds, b.minimum);
            extend(g.world_bounds, b.maximum);
            Bytes encoded;
            need(encode_water_vertices32(records, next.lumps[3].bytes.size() / 12, next.lumps[0x1e].bytes.size() / 12,
                                         encoded, why, 65536),
                 why);
            next.lumps[0x49].bytes.insert(next.lumps[0x49].bytes.end(), encoded.begin(), encoded.end());
            auto &sorts = next.lumps[0x52].bytes;
            u16(sorts, static_cast<std::uint16_t>(material));
            u16(sorts, 0);
            u16(sorts, 0);
            u16(sorts, static_cast<std::uint16_t>(records.size() - 1));
            u32(sorts, static_cast<std::uint32_t>(base));
            u32(appended_meshes, static_cast<std::uint32_t>(first));
            u16(appended_meshes, static_cast<std::uint16_t>(list.size()));
            u16(appended_meshes, 0);
            u16(appended_meshes, static_cast<std::uint16_t>(records.size() - 1));
            appended_meshes.insert(appended_meshes.end(),
                                   {2, mesh_cubemap_row(image, bounds_row.center), 0, 0, 0, 0, 0, 0,
                                    0, 0, 0, 0});
            u16(appended_meshes, static_cast<std::uint16_t>(sort));
            u32(appended_meshes, 0x100210);
            append_mesh_bounds(appended_bounds, bounds_row);
            appended_geometry.push_back({b, first / 3, list.size(), material});
            put(next.lumps[2].bytes, std::size_t(material) * 16 + 12, 0x210);
        }
        next.lumps[0x50].bytes.insert(next.lumps[0x50].bytes.begin() + static_cast<std::ptrdiff_t>(opaque * 28),
                                      appended_meshes.begin(), appended_meshes.end());
        next.lumps[0x51].bytes.insert(next.lumps[0x51].bytes.begin() + static_cast<std::ptrdiff_t>(opaque * 32),
                                      appended_bounds.begin(), appended_bounds.end());
        g.meshes.insert(g.meshes.begin() + opaque, appended_geometry.begin(), appended_geometry.end());
        g.render_vertices += kept.size() * 3;
        put(next.lumps[0xe].bytes, 28, static_cast<std::uint32_t>(g.meshes.size()));
        Bytes wb;
        point(wb, g.world_bounds.minimum);
        point(wb, g.world_bounds.maximum);
        std::copy(wb.begin(), wb.end(), next.lumps[0xe].bytes.begin());
        rebuild_spatial(next, g, water_partition, opaque, opaque + static_cast<std::uint32_t>(groups.size()));
        need(validate_complete_decal_candidate(next, why), why);
        DecalCompileInfo result;
        result.added_meshes = groups.size();
        result.added_triangles = kept.size();
        result.added_vertices = kept.size() * 3;
        result.structural_ready = true;
        result.warnings = {
            "Experimental measured S3 decal32/material profile; engine rendering and provider residency require "
            "user-run validation",
            "Decal surfaces have no SOLID collision; native fullbright atlas is fallback lighting, not a scene bake",
            "Sort inclusive spans and opaque mesh metadata follow the bounded source profile, not a universal BSP "
            "specification"};
        result.warnings.insert(result.warnings.end(), notes.begin(), notes.end());
        g.engine_ready = false;
        g.profile = water ? "s3-solid-decal-water-experimental" : "s3-solid-decal-experimental";
        bounded(next);
        image = std::move(next);
        geometry = std::move(g);
        out = std::move(result);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
