#pragma once
#include "formats/map_bsp.hpp"
#include "foundation/map_apex_worldlights.hpp"
#include "foundation/map_bsp_vertex_profile.hpp"
#include "formats/map_static_props.hpp"
#include "foundation/rb_profile.hpp"
#include <algorithm>
#include <bit>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>

namespace rsr::map::bsp::s3_lumps
{
// Lump IDs, strides, encodings and bounds come from
// foundation/profiles/rebuild/bsp47-world-companions.json (evidence listed there).
// Leave atlas and probe ownership with the existing lighting passes.
using Buffer = std::vector<std::uint8_t>;

struct Profile
{
    unsigned vertices{}, vertex_indices{}, attributes{}, meshes{}, sorts{}, level{}, lights{};
    unsigned env{}, totals{}, cube{}, tree{}, refs{}, positions{}, indices{}, rows{};
    unsigned props{}, cells{}, cell_tree{}, object_refs{}, object_bounds{};
    std::vector<unsigned> companions;
    std::size_t level_bytes{}, level_count{}, prop_base{}, prop_count{}, direction_begin{}, direction_end{};
    std::size_t mesh_stride{}, mesh_first{}, mesh_tris{}, mesh_sort{};
    std::size_t vertex_stride{}, index_stride{}, attribute_stride{}, sort_stride{}, sort_base{};
    std::size_t header_bytes{}, alignment{1}, budget{};
    std::uint32_t max_objects{}, max_tris{}, row_suffix{}, leaf_max{}, children{}, env_zero_words{};
    std::uint32_t prop_mode_shift{}, prop_mode_mask{}, prop_mode_unlisted{}, sky_cell_flag{};
    double extent{};
    std::uint32_t light_type{};
    float light_direction[3]{}, light_constant{}, light_quadratic{}, light_min_radius{};
    double color_scale{}, max_intensity{};
    std::uint32_t ambient_type{}, sun_type{}, sun_flags{};

    Profile()
    {
        using namespace rb_profile;
        const auto *root = rb_profile_json("rebuild/bsp47-world-companions.json");
        if (!root)
            throw std::runtime_error("Missing profile rebuild/bsp47-world-companions.json");
        const auto *lumps = member(root, "lumps");
        const auto id = [&](const char *name) {
            const auto *v = member(lumps, name);
            if (!v)
                throw std::runtime_error(std::string("BSP lump profile lacks ") + name);
            const auto n = number(*v);
            if (n >= std::size(Container{}.lumps))
                throw std::runtime_error(std::string("BSP lump profile ID out of range: ") + name);
            return static_cast<unsigned>(n);
        };
        vertices = id("vertices");
        vertex_indices = id("vertex_indices");
        attributes = id("mesh_attributes");
        meshes = id("meshes");
        sorts = id("material_sorts");
        level = id("level_info");
        lights = id("world_lights");
        env = id("env_header");
        totals = id("node_totals");
        cube = id("cubemap_origin");
        tree = id("shadow_tree");
        refs = id("shadow_refs");
        positions = id("shadow_positions");
        indices = id("shadow_indices");
        rows = id("shadow_rows");
        props = id("static_props");
        cells = id("cells");
        cell_tree = id("cell_tree");
        object_refs = id("object_refs");
        object_bounds = id("object_bounds");
        for (const auto &name : strings(member(root, "companions")))
            companions.push_back(id(name.c_str()));
        const auto *l = member(root, "layout");
        const auto size = [&](const rapidjson::Value *o, const char *k) {
            const auto *v = member(o, k);
            if (!v)
                throw std::runtime_error(std::string("BSP lump profile lacks ") + k);
            return static_cast<std::size_t>(number(*v));
        };
        level_bytes = size(l, "level_info_bytes");
        level_count = size(l, "level_info_opaque_count");
        prop_base = size(l, "level_info_prop_base");
        prop_count = size(l, "level_info_prop_count");
        if (const auto *d = member(l, "level_info_direction"); d && d->IsArray() && d->Size() == 2)
        {
            direction_begin = number((*d)[0]);
            direction_end = number((*d)[1]);
        }
        if (direction_begin > direction_end || direction_end > level_bytes)
            throw std::runtime_error("BSP lump profile level direction range");
        mesh_stride = size(l, "mesh_stride");
        mesh_first = size(l, "mesh_first_index");
        mesh_tris = size(l, "mesh_triangles");
        mesh_sort = size(l, "mesh_material_sort");
        vertex_stride = size(l, "vertex_stride");
        index_stride = size(l, "index_stride");
        attribute_stride = size(l, "attribute_stride");
        sort_stride = size(l, "material_sort_stride");
        sort_base = size(l, "material_sort_vertex_base");
        header_bytes = size(l, "header_bytes");
        alignment = size(l, "lump_alignment");
        if (!alignment || (alignment & (alignment - 1)))
            throw std::runtime_error("BSP lump profile alignment");
        const auto *s = member(root, "shadow");
        max_objects = static_cast<std::uint32_t>(size(s, "max_objects"));
        prop_mode_shift = static_cast<std::uint32_t>(size(s, "prop_mode_shift"));
        prop_mode_mask = static_cast<std::uint32_t>(size(s, "prop_mode_mask"));
        prop_mode_unlisted = static_cast<std::uint32_t>(size(s, "prop_mode_unlisted"));
        sky_cell_flag = static_cast<std::uint32_t>(size(s, "sky_cell_flag"));
        max_tris = static_cast<std::uint32_t>(size(s, "max_mesh_triangles"));
        row_suffix = static_cast<std::uint32_t>(size(s, "row_suffix"));
        leaf_max = static_cast<std::uint32_t>(size(s, "leaf_max_objects"));
        children = static_cast<std::uint32_t>(size(s, "node_children"));
        env_zero_words = static_cast<std::uint32_t>(size(s, "env_leading_zero_words"));
        if (!children)
            throw std::runtime_error("BSP lump profile node_children");
        extent = real(*root, "world_extent", 0);
        budget = size(root, "file_budget_bytes");
        const auto *p = member(root, "point_light");
        light_type = static_cast<std::uint32_t>(size(p, "type"));
        if (const auto *d = member(p, "direction"); d && d->IsArray() && d->Size() == 3)
            for (unsigned a = 0; a < 3; ++a)
                light_direction[a] = static_cast<float>((*d)[a].GetDouble());
        light_constant = static_cast<float>(real(*p, "constant", 0));
        light_quadratic = static_cast<float>(real(*p, "quadratic", 0));
        light_min_radius = static_cast<float>(real(*p, "min_radius", 0));
        color_scale = real(*p, "color_scale", 0);
        max_intensity = real(*p, "max_intensity", 0);
        if (!(color_scale > 0))
            throw std::runtime_error("BSP lump profile color_scale");
        const auto *e = member(root, "environment_lights");
        if (!e)
            throw std::runtime_error("BSP lump profile lacks environment_lights");
        ambient_type = static_cast<std::uint32_t>(size(e, "ambient_type"));
        sun_type = static_cast<std::uint32_t>(size(e, "sun_type"));
        sun_flags = static_cast<std::uint32_t>(size(e, "sun_flags"));
    }
    std::size_t aligned(std::size_t n) const { return (n + alignment - 1) & ~(alignment - 1); }
};

inline const Profile &profile()
{
    static const Profile instance;
    return instance;
}

// One cubemap sample row: signed xyz origin and a zero tail word.
inline constexpr std::size_t cube_row_bytes = 16;

inline void admit(std::array<bool, 128> &mask)
{
    const auto &p = profile();
    for (auto id : p.companions)
        mask[id] = true;
    mask[p.lights] = true;
}

// Little-endian u32 at byte p; one bounds check per word (hot in the shadow bounds scan).
inline std::uint32_t word(const Buffer &b, std::size_t p)
{
    if (p > b.size() || b.size() - p < 4)
        throw std::out_of_range("BSP lump word read past end");
    static_assert(std::endian::native == std::endian::little);
    std::uint32_t value;
    std::memcpy(&value, b.data() + p, 4);
    return value;
}
inline void append(Buffer &b, std::uint32_t x)
{
    for (unsigned shift = 0; shift < 32; shift += 8)
        b.push_back(std::uint8_t(x >> shift));
}

// Sun frame of the shadow environment. Retail S3 (mp_rr_arena_empty, mp_rr_aqueduct): LevelInfo
// bytes level_info_direction, the shadow environment direction and the type-3 sun world light
// direction are the same vector, and the CSM AABB root mins equal the shadow vertices projected
// onto these axes (z = -sun; same axes as map_tf2_s3_shadows.inl Axes). The default downward
// sun (0,0,-1) is the identity frame.
struct SunFrame
{
    std::array<std::array<double, 3>, 3> axis{};
    bool identity = true;
};
inline std::array<float, 3> level_sun(const Buffer &level)
{
    const auto &p = profile();
    if (p.direction_end - p.direction_begin != 12 || level.size() < p.direction_end)
        throw std::runtime_error("BSP lump profile level direction is not one vector");
    std::array<float, 3> s{};
    std::memcpy(s.data(), level.data() + p.direction_begin, 12);
    return s;
}
// Shipped copies of the sun direction can differ by 1 float step, so 2 copies agree within the float precision of a
// unit vector. a and b are 3 packed floats each.
inline bool same_sun(const std::uint8_t *a, const std::uint8_t *b)
{
    std::array<float, 3> x{}, y{};
    std::memcpy(x.data(), a, 12);
    std::memcpy(y.data(), b, 12);
    for (unsigned axis = 0; axis < 3; ++axis)
        if (!(std::abs(double(x[axis]) - y[axis]) <= std::numeric_limits<float>::epsilon()))
            return false;
    return true;
}
inline SunFrame sun_frame(const Buffer &level)
{
    const auto s = level_sun(level);
    SunFrame f;
    if (s[0] == 0 && s[1] == 0 && s[2] == -1)
        return f;
    const double z[3] = {-double(s[0]), -double(s[1]), -double(s[2])};
    const double h = std::hypot(z[0], z[1]);
    if (!(std::abs(std::hypot(h, z[2]) - 1) <= 1e-4))
        throw std::runtime_error("LevelInfo sun normal is not unit length");
    const double x[3] = {h > 0 ? -z[1] / h : 1, h > 0 ? z[0] / h : 0, 0};
    f.axis[0] = {x[0], x[1], x[2]};
    f.axis[1] = {-z[2] * x[1], z[2] * x[0], z[0] * x[1] - z[1] * x[0]};
    f.axis[2] = {z[0], z[1], z[2]};
    f.identity = false;
    return f;
}

struct Box
{
    std::array<float, 3> lo{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                            std::numeric_limits<float>::max()},
        hi{-std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max()};
    void include(const Box &box)
    {
        for (unsigned a = 0; a < 3; ++a)
        {
            lo[a] = std::min(lo[a], box.lo[a]);
            hi[a] = std::max(hi[a], box.hi[a]);
        }
    }
    void add(const std::array<float, 3> &point) { include({point, point}); }
    // World-space point into the sun frame, rounded outward.
    void add(const std::array<float, 3> &point, const SunFrame &frame)
    {
        if (frame.identity)
            return add(point);
        Box at;
        for (unsigned a = 0; a < 3; ++a)
        {
            const double s =
                frame.axis[a][0] * point[0] + frame.axis[a][1] * point[1] + frame.axis[a][2] * point[2];
            at.lo[a] = at.hi[a] = static_cast<float>(s);
            if (double(at.lo[a]) > s)
                at.lo[a] = std::nextafter(at.lo[a], -std::numeric_limits<float>::infinity());
            if (double(at.hi[a]) < s)
                at.hi[a] = std::nextafter(at.hi[a], std::numeric_limits<float>::infinity());
        }
        include(at);
    }
};

struct ShadowProp
{
    std::uint32_t ordinal{}; // static prop row
    Box bounds;              // world space
};

// Static props that belong in the sun shadow tree, by row: every prop whose shadow mode is not "unlisted" and that a
// cell other than the 3D sky cell references. Bounds are the union of its object bounds in those cells, which the
// static prop stage computed from the provider model and the serialized transform.
inline std::vector<ShadowProp> shadow_props(const Container &image)
{
    const auto &p = profile();
    const auto &level = image.lumps[p.level].bytes;
    const auto base = word(level, p.prop_base), count = word(level, p.prop_count);
    std::vector<ShadowProp> out;
    if (!count)
        return out;
    StaticPropDictionary dictionary;
    std::string why;
    if (!validate_static_prop_dictionary(image.lumps[p.props].bytes, dictionary, why))
        throw std::runtime_error(why);
    if (dictionary.instances.size() != count)
        throw std::runtime_error("LevelInfo static prop count differs from the prop dictionary");
    const auto &cells = image.lumps[p.cells].bytes, &nodes = image.lumps[p.cell_tree].bytes,
               &refs = image.lumps[p.object_refs].bytes, &bounds = image.lumps[p.object_bounds].bytes;
    constexpr std::size_t cell_bytes = 8, node_bytes = 32;
    std::vector<ShadowProp> found(count);
    std::vector<bool> listed(count), visited(nodes.size() / node_bytes);
    std::vector<std::size_t> pending;
    // Node i is the root of cell i.
    for (std::size_t cell = 0; cell < cells.size() / cell_bytes; ++cell)
    {
        if (word(cells, cell * cell_bytes + 4) & p.sky_cell_flag)
            continue;
        pending.push_back(cell);
        while (!pending.empty())
        {
            const auto node = pending.back();
            pending.pop_back();
            if (node >= visited.size() || visited[node])
                throw std::runtime_error("Shared, cyclic or missing cell tree node");
            visited[node] = true;
            const auto children = word(nodes, node * node_bytes + 12), own = word(nodes, node * node_bytes + 28);
            for (std::uint32_t c = 0; c < (children & 255u); ++c)
                pending.push_back(std::size_t((children >> 8) & 0x3fffffu) + c);
            for (std::uint32_t r = 0; r < (own & 255u); ++r)
            {
                const auto row = std::size_t((own >> 8) & 0x3fffffu) + r;
                const auto id = word(refs, row * 4);
                if (id < base)
                    continue;
                const auto ordinal = id - base;
                if (ordinal >= count)
                    throw std::runtime_error("Cell tree references a static prop outside the dictionary");
                Box box;
                for (unsigned a = 0; a < 3; ++a)
                {
                    box.lo[a] = std::bit_cast<float>(word(bounds, row * 32 + a * 4));
                    box.hi[a] = std::bit_cast<float>(word(bounds, row * 32 + 16 + a * 4));
                    if (!std::isfinite(box.lo[a]) || !std::isfinite(box.hi[a]))
                        throw std::runtime_error("Nonfinite static prop bounds in the cell tree");
                }
                found[ordinal].bounds.include(box);
                listed[ordinal] = true;
            }
        }
    }
    for (std::uint32_t i = 0; i < count; ++i)
        if (listed[i] && ((dictionary.instances[i].flags >> p.prop_mode_shift) & p.prop_mode_mask) !=
                             p.prop_mode_unlisted)
            out.push_back({i, found[i].bounds});
    return out;
}

// One shadow row per opaque mesh: vertex base, triangle count, row suffix.
// emit_geometry emits one position per opaque corner before collision data.
// The water and decal appenders retain this prefix, as does the lighting bake.
// Render meshes with an odd triangle count carry a padding triangle in their index list and can share a vertex base.
// Shadow rows have neither: their indices are relative to the row's first vertex and follow each other without gaps
//, so they are repacked here.
struct World
{
    Container records;
    std::size_t corners{};
    std::uint32_t count{}; // shadow mesh rows
    SunFrame frame;
    std::vector<Box> boxes; // sun frame, one per shadow mesh

    explicit World(const Container &image)
    {
        const auto &p = profile();
        const auto &level = image.lumps[p.level].bytes;
        const auto &meshes = image.lumps[p.meshes].bytes;
        const auto &xyz = image.lumps[p.vertices].bytes;
        const auto &indices = image.lumps[p.vertex_indices].bytes;
        const auto &sorts = image.lumps[p.sorts].bytes;
        const auto index_rows = indices.size() / p.index_stride;
        constexpr std::size_t mesh_flags = 24;
        if (level.size() != p.level_bytes)
            throw std::runtime_error("Invalid opaque world range for S3 shadow meshes");
        count = word(level, p.level_count);
        if (!count || count > p.max_objects || count > meshes.size() / p.mesh_stride)
            throw std::runtime_error("Invalid opaque world range for S3 shadow meshes");
        frame = sun_frame(level);
        auto &rows = records.lumps[p.rows].bytes;
        auto &packed = records.lumps[p.indices].bytes;
        Box world;
        boxes.resize(count);
        for (std::uint32_t m = 0; m < count; ++m)
        {
            const auto tris = word(meshes, m * p.mesh_stride + p.mesh_tris) & 0xffffu;
            const std::size_t first = word(meshes, m * p.mesh_stride + p.mesh_first);
            const std::size_t sort = word(meshes, m * p.mesh_stride + p.mesh_sort) & 0xffffu;
            if (!tris || tris > p.max_tris || first > index_rows || std::size_t(tris) * 3 > index_rows - first ||
                sort >= sorts.size() / p.sort_stride)
                throw std::runtime_error("Invalid opaque index range for S3 shadow meshes");
            const std::uint64_t base = word(sorts, sort * p.sort_stride + p.sort_base);
            // The mesh flags select the vertex lump; the sort's vertex base counts rows of that lump.
            const auto layout = vertex_profile47(word(meshes, m * p.mesh_stride + mesh_flags));
            if (image.version < 47 && layout.lump != p.attributes)
                throw std::runtime_error("Lit and tangent vertex lumps are only readable at map version 47");
            const auto &attributes = image.lumps[layout.lump].bytes;
            append(rows, static_cast<std::uint32_t>(corners));
            append(rows, tris);
            append(rows, p.row_suffix);
            const auto start = corners;
            corners += tris * 3;
            if (corners > xyz.size() / p.vertex_stride)
                throw std::runtime_error("Truncated S3 opaque shadow geometry");
            for (std::size_t k = first; k < first + std::size_t(tris) * 3; ++k)
            {
                const auto at = k * p.index_stride;
                const auto row = base + (indices[at] | std::uint32_t(indices[at + 1]) << 8);
                if (row >= attributes.size() / layout.stride)
                    throw std::runtime_error("S3 shadow mesh vertex lies outside its vertex lump");
                const std::size_t vertex = word(attributes, static_cast<std::size_t>(row) * layout.stride);
                if (vertex < start || vertex >= corners)
                    throw std::runtime_error("S3 shadow positions differ from opaque vertex order");
                packed.push_back(static_cast<std::uint8_t>(vertex - start));
                packed.push_back(static_cast<std::uint8_t>((vertex - start) >> 8));
            }
            for (std::size_t v = start; v < corners; ++v)
            {
                std::array<float, 3> w{};
                for (unsigned a = 0; a < 3; ++a)
                {
                    w[a] = std::bit_cast<float>(word(xyz, v * p.vertex_stride + a * 4));
                    if (!std::isfinite(w[a]) || std::abs(w[a]) > static_cast<float>(p.extent))
                        throw std::runtime_error("Invalid S3 shadow vertex");
                }
                world.add(w);
                boxes[m].add(w, frame);
            }
        }
        // World midpoint as signed xyz and a zero tail (cube_row_bytes).
        auto &cube = records.lumps[p.cube].bytes;
        for (unsigned a = 0; a < 3; ++a)
            append(cube, static_cast<std::uint32_t>(std::lround((world.lo[a] + world.hi[a]) * 0.5)));
        append(cube, 0);
    }

    // Shadow tree over the mesh rows followed by the props, whose reference ids start at first_prop.
    void tree(const Container &image, std::span<const ShadowProp> props, std::uint32_t first_prop)
    {
        const auto &p = profile();
        const auto &level = image.lumps[p.level].bytes;
        if (props.size() > p.max_objects - count)
            throw std::runtime_error("S3 shadow tree exceeds its 22-bit reference range");
        auto &refs = records.lumps[p.refs].bytes;
        auto &nodes = records.lumps[p.tree].bytes;
        auto &totals = records.lumps[p.totals].bytes;
        auto &env = records.lumps[p.env].bytes;
        for (auto *lump : {&refs, &nodes, &totals, &env})
            lump->clear();
        auto objects = boxes;
        objects.reserve(count + props.size());
        for (std::uint32_t m = 0; m < count; ++m)
            append(refs, m);
        for (const auto &prop : props)
        {
            append(refs, first_prop + prop.ordinal);
            const auto &b = prop.bounds;
            Box box;
            for (unsigned corner = 0; corner < 8; ++corner)
                box.add({corner & 1 ? b.hi[0] : b.lo[0], corner & 2 ? b.hi[1] : b.lo[1],
                         corner & 4 ? b.hi[2] : b.lo[2]},
                        frame);
            objects.push_back(box);
        }
        const auto total = static_cast<std::uint32_t>(objects.size());

        // Totals count the references of the whole subtree, as in the cell tree (lumps 77 and 25). Packed child and
        // object words are at +12 and +28.
        struct Range
        {
            std::uint32_t first, end;
        };
        std::vector<Range> ranges{{0, total}};
        for (std::size_t n = 0; n < ranges.size(); ++n)
        {
            const auto [first, end] = ranges[n];
            const auto size = end - first;
            std::uint32_t children = 0;
            if (size > p.leaf_max)
            {
                children = (static_cast<std::uint32_t>(ranges.size()) << 8) | p.children;
                for (std::uint64_t i = 0; i < p.children; ++i)
                    ranges.push_back({first + static_cast<std::uint32_t>(size * i / p.children),
                                      first + static_cast<std::uint32_t>(size * (i + 1) / p.children)});
            }
            Box box;
            for (auto i = first; i < end; ++i)
                box.include(objects[i]);
            for (float x : box.lo)
                append(nodes, std::bit_cast<std::uint32_t>(x));
            append(nodes, children);
            for (float x : box.hi)
                append(nodes, std::bit_cast<std::uint32_t>(x));
            append(nodes, (first << 8) | (children ? 0u : size));
            append(totals, size);
        }
        env.resize(std::size_t(p.env_zero_words) * 4);
        append(env, static_cast<std::uint32_t>(ranges.size()));
        append(env, total);
        append(env, count);
        env.insert(env.end(), level.begin() + p.direction_begin, level.begin() + p.direction_end);
    }

    // Rebuilds the tree from the props that the image's own references list. A projection of a candidate can hold
    // fewer render meshes, which lowers its prop base, and can fold the 3D sky cell into the world cell. So the base is
    // the one that reproduces the image, and a prop without a reference is not an error here; every listed prop must be
    // one that shadow_props accepts, with its exact box.
    void tree_from_references(const Container &image)
    {
        const auto &p = profile();
        const auto &refs = image.lumps[p.refs].bytes;
        const auto listed = refs.size() / 4;
        const auto base = word(image.lumps[p.level].bytes, p.prop_base);
        if (refs.size() % 4 || listed <= count)
            return tree(image, {}, base);
        const auto candidates = shadow_props(image);
        const auto rows = word(image.lumps[p.level].bytes, p.prop_count);
        std::vector<const ShadowProp *> by_row(rows);
        for (const auto &prop : candidates)
            by_row[prop.ordinal] = &prop;
        const auto first = word(refs, std::size_t(count) * 4), last = word(refs, refs.size() - 4);
        constexpr std::uint64_t prop_alignment = 64; // first prop id = align64(end of the visible meshes)
        for (std::uint64_t start = base; start <= first; start += prop_alignment)
        {
            if (last < start || last - start >= rows)
                continue;
            std::vector<ShadowProp> props;
            props.reserve(listed - count);
            for (std::size_t i = count; i < listed; ++i)
            {
                const auto id = word(refs, i * 4);
                const auto *prop = id >= start && id - start < rows ? by_row[id - start] : nullptr;
                if (!prop || (!props.empty() && prop->ordinal <= props.back().ordinal))
                    break;
                props.push_back(*prop);
            }
            if (props.size() != listed - count)
                continue;
            tree(image, props, static_cast<std::uint32_t>(start));
            if (records.lumps[p.tree].bytes == image.lumps[p.tree].bytes)
                return;
        }
        throw std::runtime_error("S3 shadow tree lists static props that do not match the map");
    }

    std::span<const std::uint8_t> payload(const Container &image, unsigned id) const
    {
        const auto &p = profile();
        if (id == p.positions)
            return std::span(image.lumps[p.vertices].bytes).first(corners * p.vertex_stride);
        return records.lumps[id].bytes;
    }
};

// RUT's worldlights::Record describes the world light row. Classnames light and light_spot
// enter CompileLight. Constants: profile point_light.
inline worldlights::Record point_light(const CompileLight &light)
{
    const auto &p = profile();
    const auto &v = light.position;
    const double scale = light.intensity * worldlights::color_scale(light.authored) / p.color_scale;
    worldlights::Record row{};
    row.position[0] = static_cast<float>(v.x);
    row.position[1] = static_cast<float>(v.y);
    row.position[2] = static_cast<float>(v.z);
    for (unsigned c = 0; c < 3; ++c)
        row.rgb[c] = static_cast<float>(light.color[c] * scale);
    row.type = p.light_type;
    std::copy(std::begin(p.light_direction), std::end(p.light_direction), row.direction);
    double radius = light.authored.radius, fraction = light.authored.half_fraction;
    if (!(radius > 0))
    {
        // No authored range: end the profile curve where the engine ends a light without a radius, but keep at
        // least the bake's half-energy distance for dim points.
        row.constant = p.light_constant;
        row.quadratic = p.light_quadratic;
        radius = (std::max)(p.light_min_radius, worldlights::radius(row, p.light_min_radius));
        fraction = p.light_min_radius / radius;
    }
    worldlights::set_falloff(row, radius, fraction, light.authored.inverse_square);
    if (light.authored.script_tweakable)
        row.flags |= worldlights::flag_tweakable;
    if (light.authored.cone)
        worldlights::set_cone(row, *light.authored.cone);
    return row;
}

// light_environment rows as retail S3 lump 0x36 has them (profile environment_lights):
// ambient prefix row, then the sun row, both at the light_environment origin.
inline worldlights::Record ambient_light(const CompileResult::Sun &sun)
{
    worldlights::Record row{};
    row.type = profile().ambient_type;
    row.position[0] = static_cast<float>(sun.origin.x);
    row.position[1] = static_cast<float>(sun.origin.y);
    row.position[2] = static_cast<float>(sun.origin.z);
    for (unsigned c = 0; c < 3; ++c)
        row.rgb[c] = static_cast<float>(sun.ambient[c]);
    return row;
}

// Sun row: direction toward the light, colour as compiled.
inline worldlights::Record sun_light(const CompileResult::Sun &sun)
{
    worldlights::Record row{};
    row.type = profile().sun_type;
    row.flags = profile().sun_flags;
    row.position[0] = static_cast<float>(sun.origin.x);
    row.position[1] = static_cast<float>(sun.origin.y);
    row.position[2] = static_cast<float>(sun.origin.z);
    row.direction[0] = static_cast<float>(-sun.direction.x);
    row.direction[1] = static_cast<float>(-sun.direction.y);
    row.direction[2] = static_cast<float>(-sun.direction.z);
    for (unsigned c = 0; c < 3; ++c)
        row.rgb[c] = static_cast<float>(sun.rgb[c]);
    return row;
}

// Number of light_environment rows that prefix the table (ambient + sun).
inline std::size_t environment_rows(const CompileResult &scene)
{
    return scene.sun.enabled ? 2 : 0;
}

// Appends the light_environment prefix (ambient, then sun). Call on an empty table.
inline void append_environment(Buffer &bytes, const CompileResult &scene)
{
    if (!scene.sun.enabled)
        return;
    for (const auto &row : {ambient_light(scene.sun), sun_light(scene.sun)})
    {
        const auto offset = bytes.size();
        bytes.resize(offset + sizeof(row));
        std::memcpy(bytes.data() + offset, &row, sizeof(row));
    }
}

inline Buffer lights(const CompileResult &scene)
{
    if (const auto rows = scene.lights.size() + environment_rows(scene); rows > worldlights::row_limit)
        throw std::runtime_error("Too many world lights for the engine: " + std::to_string(rows) + " of " +
                                 std::to_string(worldlights::row_limit));
    Buffer bytes;
    append_environment(bytes, scene);
    for (const auto index : worldlights::light_order(
             scene.lights.size(), [&](std::size_t i) { return scene.lights[i].authored.script_tweakable; }))
    {
        const auto row = point_light(scene.lights[index]);
        const auto offset = bytes.size();
        bytes.resize(offset + sizeof(row));
        std::memcpy(bytes.data() + offset, &row, sizeof(row));
    }
    return bytes;
}

// Sun index is ambientCount + environment; the first sun row is the
// light the shadow environment belongs to. Null when the table has no light_environment.
inline const std::uint8_t *first_sun(const Buffer &points)
{
    const auto &p = profile();
    if (!worldlights::valid(points))
        return nullptr;
    const std::size_t rows = points.size() / sizeof(worldlights::Record);
    std::size_t ambients = 0;
    while (ambients < rows && worldlights::read(points, ambients).type == p.ambient_type)
        ++ambients;
    if (!ambients || ambients >= rows || worldlights::read(points, ambients).type != p.sun_type)
        return nullptr;
    return points.data() + ambients * sizeof(worldlights::Record) + offsetof(worldlights::Record, direction);
}

// Publish the sun row direction as the LevelInfo sun (retail invariant, see SunFrame). Tables
// without a sun keep the LevelInfo sun the spatial emitter wrote.
inline void publish_level_sun(Container &image)
{
    const auto &p = profile();
    const auto *sun = first_sun(image.lumps[p.lights].bytes);
    if (!sun)
        return;
    auto &level = image.lumps[p.level].bytes;
    level_sun(level);
    std::memcpy(level.data() + p.direction_begin, sun, 12);
}

// Projections that re-emit the spatial lumps (default LevelInfo sun) keep the companion group, whose
// shadow environment and CSM frame belong to the source sun; carry that sun into the projection.
inline void carry_level_sun(const Container &source, Container &projection)
{
    const auto &p = profile();
    const auto sun = level_sun(source.lumps[p.level].bytes);
    auto &level = projection.lumps[p.level].bytes;
    level_sun(level);
    std::memcpy(level.data() + p.direction_begin, sun.data(), 12);
}

inline void emit(Container &image, const CompileResult &scene, std::vector<std::string> &warnings)
{
    const auto &p = profile();
    auto points = lights(scene);
    // A lighting bake owns its light table and cubemap sample stream. Keep both.
    if (!image.lumps[p.lights].bytes.empty())
        points.clear();
    std::size_t total = p.header_bytes;
    for (const auto &lump : image.lumps)
        total += p.aligned(lump.bytes.size());
    auto tweaks = worldlights::tweak_table(points);
    if (total + p.aligned(points.size()) + p.aligned(tweaks.size()) <= p.budget)
    {
        total += p.aligned(points.size()) + p.aligned(tweaks.size());
        if (!points.empty())
        {
            image.lumps[p.lights].bytes = std::move(points);
            image.lumps[worldlights::tweak_lump].bytes = std::move(tweaks);
        }
    }
    else if (!points.empty())
    {
        warnings.emplace_back("World lights exceed the authored BSP budget. Retained the original entity lighting.");
    }
    // The shadow environment and CSM frame (World) read the LevelInfo sun; publish it first.
    publish_level_sun(image);
    World world(image);
    world.tree(image, shadow_props(image), word(image.lumps[p.level].bytes, p.prop_base));
    for (auto id : p.companions)
    {
        if (!image.lumps[id].bytes.empty())
        {
            if (id == p.cube)
                continue;
            throw std::runtime_error("S3 world companion lump already populated");
        }
        total += p.aligned(world.payload(image, id).size());
    }
    if (total > p.budget)
    {
        warnings.emplace_back("S3 shadow and cubemap records exceed the authored BSP budget. "
                              "Retained the original candidate without them.");
        return;
    }
    for (auto id : p.companions)
    {
        if (id == p.cube && !image.lumps[id].bytes.empty())
            continue;
        const auto bytes = world.payload(image, id);
        image.lumps[id].bytes.assign(bytes.begin(), bytes.end());
    }
}

// True when any companion besides the cubemap sample stream is present. A lone
// sample stream belongs to the lighting bake, not to this group.
inline bool has_records(const Container &image)
{
    const auto &p = profile();
    for (auto id : p.companions)
        if (id != p.cube && !image.lumps[id].bytes.empty())
            return true;
    return false;
}

// Called on the dry opaque projection, including during mod packaging.
// Accept pre-existing candidates without this group, never partial groups.
inline void check(const Container &image)
{
    const auto &p = profile();
    const auto &points = image.lumps[p.lights].bytes;
    if (!worldlights::valid(points))
        throw std::runtime_error("Invalid S3 world light table");
    if (image.lumps[worldlights::tweak_lump].bytes != worldlights::tweak_table(points))
        throw std::runtime_error("Tweak light table differs from the script-tweakable world lights");
    const float extent = static_cast<float>(p.extent), channel = float(p.max_intensity / p.color_scale);
    const std::size_t rows = points.size() / sizeof(worldlights::Record);
    // light_environment prefix: ambient rows, then one sun row per ambient row in the same order.
    std::size_t ambients = 0;
    while (ambients < rows && worldlights::read(points, ambients).type == p.ambient_type)
        ++ambients;
    if (2 * ambients > rows)
        throw std::runtime_error("S3 ambient world lights lack their sun rows");
    auto finite_position = [&](const worldlights::Record &row) {
        for (unsigned axis = 0; axis < 3; ++axis)
            if (!std::isfinite(row.position[axis]) || std::abs(row.position[axis]) > extent)
                return false;
        return true;
    };
    for (std::size_t e = 0; e < ambients; ++e)
    {
        const auto ambient = worldlights::read(points, e), sun_row = worldlights::read(points, ambients + e);
        if (sun_row.type != p.sun_type || !finite_position(ambient) ||
            std::memcmp(ambient.position, sun_row.position, sizeof(ambient.position)) != 0)
            throw std::runtime_error("S3 ambient and sun world lights are not paired");
        CompileResult::Sun sun;
        sun.origin = {ambient.position[0], ambient.position[1], ambient.position[2]};
        sun.direction = {-sun_row.direction[0], -sun_row.direction[1], -sun_row.direction[2]};
        for (unsigned c = 0; c < 3; ++c)
        {
            if (!std::isfinite(ambient.rgb[c]) || ambient.rgb[c] < 0 || !std::isfinite(sun_row.rgb[c]) ||
                sun_row.rgb[c] < 0)
                throw std::runtime_error("Invalid S3 sun or ambient light colour");
            sun.ambient[c] = ambient.rgb[c];
            sun.rgb[c] = sun_row.rgb[c];
        }
        const double n = std::sqrt(double(sun_row.direction[0]) * sun_row.direction[0] +
                                   double(sun_row.direction[1]) * sun_row.direction[1] +
                                   double(sun_row.direction[2]) * sun_row.direction[2]);
        const auto expected_ambient = ambient_light(sun), expected_sun = sun_light(sun);
        if (!(std::abs(n - 1) < 1e-3) || std::memcmp(&ambient, &expected_ambient, sizeof(ambient)) != 0 ||
            std::memcmp(&sun_row, &expected_sun, sizeof(sun_row)) != 0)
            throw std::runtime_error("Unexpected authored S3 sun or ambient light encoding");
    }
    if (const auto *sun = first_sun(points))
    {
        const auto &level = image.lumps[p.level].bytes;
        level_sun(level);
        if (!same_sun(level.data() + p.direction_begin, sun))
            throw std::runtime_error("LevelInfo sun differs from the S3 sun world light");
    }
    for (std::size_t i = 2 * ambients; i < rows; ++i)
    {
        const auto row = worldlights::read(points, i);
        const double brightest =
            channel * (row.flags & worldlights::flag_inverse_square ? worldlights::inverse_square_color_scale : 1.);
        for (unsigned axis = 0; axis < 3; ++axis)
            if (!std::isfinite(row.position[axis]) || std::abs(row.position[axis]) > extent ||
                !std::isfinite(row.rgb[axis]) || row.rgb[axis] < 0 || row.rgb[axis] > brightest)
                throw std::runtime_error("Invalid S3 point light position or intensity");
        // Every field besides position, color, falloff and the cone of a spot light has 1 value.
        auto expected = point_light({});
        std::copy_n(row.position, 3, expected.position);
        std::copy_n(row.rgb, 3, expected.rgb);
        expected.radius = row.radius;
        expected.linear = row.linear;
        expected.quadratic = row.quadratic;
        expected.flags = row.flags & (worldlights::flag_half_bright | worldlights::flag_inverse_square |
                                      worldlights::flag_tweakable);
        if (row.type == worldlights::type_spot)
        {
            std::copy_n(row.direction, std::size(row.direction), expected.direction);
            expected.exponent = row.exponent;
            expected.inner = row.inner;
            expected.outer = row.outer;
            expected.type = row.type;
        }
        if (!worldlights::valid_cone(row) || !worldlights::valid_falloff(row) ||
            std::memcmp(&row, &expected, sizeof(row)) != 0)
            throw std::runtime_error("Unexpected authored S3 world light encoding");
    }
    bool present = false;
    for (auto id : p.companions)
        present = present || !image.lumps[id].bytes.empty();
    if (!present)
        return;
    World world(image);
    world.tree_from_references(image);
    // World matched every opaque corner with the vertex lump of its mesh. Vertices after the opaque world belong to the
    // meshes after it (brush models).
    std::size_t attribute_rows = 0;
    for (std::uint32_t selector = 0; selector < 4; ++selector)
    {
        const auto layout = vertex_profile47(selector << 9);
        attribute_rows += image.lumps[layout.lump].bytes.size() / layout.stride;
    }
    const bool only_opaque = world.count == image.lumps[p.meshes].bytes.size() / p.mesh_stride;
    if (world.corners > attribute_rows || (only_opaque && world.corners != attribute_rows))
        throw std::runtime_error("S3 shadow vertex count differs from the opaque world");
    for (auto id : p.companions)
    {
        const auto expected = world.payload(image, id);
        const auto &actual = image.lumps[id].bytes;
        // Supplied cubemap samples replace the default world midpoint sample.
        if (id == p.cube && !actual.empty() && actual.size() % cube_row_bytes == 0)
            continue;
        // The shadow environment row ends with its copy of the sun direction.
        const std::size_t direction = id == p.env && expected.size() >= 12 && expected.size() == actual.size() ? 12 : 0;
        if (!std::equal(expected.begin(), expected.end() - direction, actual.begin(), actual.end() - direction) ||
            (direction && !same_sun(expected.data() + expected.size() - direction,
                                    actual.data() + actual.size() - direction)))
            throw std::runtime_error("Inconsistent S3 world companion lump " + std::to_string(id));
    }
}
}
