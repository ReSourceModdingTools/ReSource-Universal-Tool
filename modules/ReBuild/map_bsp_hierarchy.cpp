// Original bounded spatial hierarchy; target data/code are not bundled.
#include "modules/ReBuild/map_bsp_hierarchy.hpp"
#include "formats/map_static_props.hpp"
#include "modules/ReBuild/map_bsp_node_fade.hpp"
#include "modules/ReBuild/map_tf2_s3_visibility.hpp"
#include "formats/rb_ai_navigation.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <stdexcept>
namespace rsr::map::bsp
{
namespace
{
using Bytes = std::vector<std::uint8_t>;
void need(bool p, const char *why)
{
    if (!p)
        throw std::runtime_error(why);
}
std::uint32_t read(const Bytes &b, std::size_t p)
{
    need(p <= b.size() && b.size() - p >= 4, "Truncated hierarchy record");
    return std::uint32_t(b[p]) | std::uint32_t(b[p + 1]) << 8 | std::uint32_t(b[p + 2]) << 16 |
           std::uint32_t(b[p + 3]) << 24;
}
void u32(Bytes &b, std::uint32_t n)
{
    for (unsigned k = 0; k < 4; ++k)
        b.push_back(std::uint8_t(n >> (k * 8)));
}
void u16(Bytes &b, unsigned n)
{
    b.push_back(std::uint8_t(n));
    b.push_back(std::uint8_t(n >> 8));
}
void extend(CompileBounds &b, Vec3 p)
{
    b.minimum = {std::min(b.minimum.x, p.x), std::min(b.minimum.y, p.y), std::min(b.minimum.z, p.z)};
    b.maximum = {std::max(b.maximum.x, p.x), std::max(b.maximum.y, p.y), std::max(b.maximum.z, p.z)};
}
bool contains(CompileBounds a, CompileBounds b)
{
    return a.minimum.x <= b.minimum.x && a.minimum.y <= b.minimum.y && a.minimum.z <= b.minimum.z &&
           a.maximum.x >= b.maximum.x && a.maximum.y >= b.maximum.y && a.maximum.z >= b.maximum.z;
}
void in_extent(CompileBounds b)
{
    for (double n : {b.minimum.x, b.minimum.y, b.minimum.z, b.maximum.x, b.maximum.y, b.maximum.z})
        need(std::isfinite(n) && std::abs(n) <= ai_navigation_profile().extent,
             "Hierarchy coordinate is outside the world extent");
}
void valid(CompileBounds b)
{
    in_extent(b);
    need(b.minimum.x <= b.maximum.x && b.minimum.y <= b.maximum.y && b.minimum.z <= b.maximum.z,
         "Inverted hierarchy bounds");
}
// A lump 0x79 row may be inverted on an axis: shipped rows are clipped to their cell and miss by up to 0.026
//. Such an axis holds no extent and takes no part in a containment test.
bool row_within(CompileBounds outer, CompileBounds row)
{
    const auto axis = [](double low, double high, double row_low, double row_high) {
        return row_low > row_high || (low <= row_low && high >= row_high);
    };
    return axis(outer.minimum.x, outer.maximum.x, row.minimum.x, row.maximum.x) &&
           axis(outer.minimum.y, outer.maximum.y, row.minimum.y, row.maximum.y) &&
           axis(outer.minimum.z, outer.maximum.z, row.minimum.z, row.maximum.z);
}
bool row_encloses(CompileBounds row, CompileBounds inner)
{
    const auto axis = [](double row_low, double row_high, double low, double high) {
        return row_low > row_high || (row_low <= low && row_high >= high);
    };
    return axis(row.minimum.x, row.maximum.x, inner.minimum.x, inner.maximum.x) &&
           axis(row.minimum.y, row.maximum.y, inner.minimum.y, inner.maximum.y) &&
           axis(row.minimum.z, row.maximum.z, inner.minimum.z, inner.maximum.z);
}
void point(Bytes &b, Vec3 p, bool lower)
{
    for (double n : {p.x, p.y, p.z})
    {
        float f = float(n);
        if (lower ? double(f) > n : double(f) < n)
            f = std::nextafter(f, lower ? -INFINITY : INFINITY);
        u32(b, std::bit_cast<std::uint32_t>(f));
    }
}
Vec3 point(const Bytes &b, std::size_t p)
{
    return {std::bit_cast<float>(read(b, p)), std::bit_cast<float>(read(b, p + 4)),
            std::bit_cast<float>(read(b, p + 8))};
}
CompileBounds bounds(const Bytes &b, std::size_t p)
{
    return {point(b, p), point(b, p + 16)};
}
// Lump 0x27 word of node i from its stored box.
std::uint16_t fade_word(const Bytes &nodes, std::size_t i, std::size_t objects, double largest_fade)
{
    const auto b = bounds(nodes, i * 32);
    const std::array lo{b.minimum.x, b.minimum.y, b.minimum.z}, hi{b.maximum.x, b.maximum.y, b.maximum.z};
    return node_fade_word(objects, largest_fade, node_box_half_diagonal(lo, hi));
}
constexpr std::array<unsigned, 8> owned{0x25, 0x27, 0x6a, 0x6b, 0x77, 0x78, 0x79, 0x7b};
struct Node
{
    std::size_t begin{}, end{}, children{}, child_count{};
    CompileBounds bounds;
};
std::array<std::uint32_t, 3> ranges(std::size_t meshes, std::optional<std::array<std::uint32_t, 3>> explicit_ranges)
{
    auto r = explicit_ranges.value_or(
        std::array<std::uint32_t, 3>{std::uint32_t(meshes), std::uint32_t(meshes), std::uint32_t(meshes)});
    need(r[0] <= r[1] && r[1] <= r[2] && r[2] <= meshes,
         "Hierarchy renderer intervals are nonmonotone or exceed world mesh table");
    return r;
}
}
bool emit_hierarchical_single_cell_world(const GeometryInfo &geometry, std::span<const VisibilityObjectBounds> props,
                                         Container &image, std::string &error, HierarchicalVisibilityOptions options)
{
    error.clear();
    try
    {
        need(image.version == 47 && image.max_lump == 127,
             "Hierarchy supports authored S3 BSP47 only");
        using W = HierarchyFieldWidths;
        need(options.leaf_objects && options.leaf_objects <= W::leaf_objects && options.max_objects &&
                 options.max_objects <= W::indices && options.max_nodes && options.max_nodes <= W::indices &&
                 options.max_bytes && options.max_bytes <= W::lump_bytes,
             "Hierarchy budgets exceed the format field widths");
        // Zero render meshes is valid (a world of editor-role faces only): the engine mesh loader guards every
        // per-mesh loop on count > 0 (Mod_LoadMeshesAndMaterialSorts). Props alone fill the tree.
        need(geometry.meshes.size() <= options.max_objects &&
                 props.size() <= options.max_objects - geometry.meshes.size(),
             "Hierarchy object budget exceeded");
        // Row 0 is the world. The meshes of brush models follow its own: they draw with their entity, not from cells.
        const auto &models = image.lumps[0xe].bytes;
        need(!models.empty() && models.size() % 64 == 0 && read(models, 24) == 0 &&
                 read(models, 28) == geometry.meshes.size(),
             "Hierarchy geometry stream mismatch");
        std::uint64_t model_meshes = 0;
        for (std::size_t row = 0; row < models.size(); row += 64)
        {
            const auto count = read(models, row + 28);
            need(!count || read(models, row + 24) == model_meshes, "Hierarchy model mesh ranges are not contiguous");
            model_meshes += count;
        }
        need(image.lumps[0x50].bytes.size() == model_meshes * 28, "Hierarchy geometry stream mismatch");
        for (unsigned i = 0x6c; i <= 0x74; ++i)
            need(image.lumps[i].bytes.empty(), "Hierarchy cannot overwrite portal graphs");
        const auto render_ranges = ranges(geometry.meshes.size(), options.render_boundaries);
        const auto visible = render_ranges[2];
        StaticPropDictionary dictionary;
        if (!validate_static_prop_dictionary(image.lumps[0x23].bytes, dictionary, error, options.static_prop_policy))
            return false;
        need(dictionary.instances.size() == props.size(), "Provider bounds must cover every encoded static prop");
        const auto base = (visible + 63u) & ~63u;
        need(visible || !props.empty(), "Hierarchy has no cell-referenced meshes or props");
        std::vector<VisibilityObjectBounds> objects;
        objects.reserve(visible + props.size());
        for (std::size_t i = 0; i < visible; ++i)
        {
            auto b = geometry.meshes[i].bounds;
            valid(b);
            need(geometry.meshes[i].triangle_count && contains(geometry.world_bounds, b),
                 "Invalid hierarchy source mesh bounds");
            objects.push_back({std::uint32_t(i), b});
        }
        for (std::size_t i = 0; i < props.size(); ++i)
        {
            valid(props[i].bounds);
            need(props[i].object == base + i, "Static-prop bounds require exact aligned dictionary-order IDs");
            need(props[i].fade >= 0, "Static-prop fade distance is invalid");
            objects.push_back(props[i]);
        }
        std::vector<Node> nodes{{0, objects.size()}};
        nodes.reserve(std::min(options.max_nodes, objects.size() * 2));
        for (std::size_t current = 0; current < nodes.size(); ++current)
        {
            auto begin = nodes[current].begin, end = nodes[current].end;
            auto box = objects[begin].bounds;
            for (std::size_t i = begin + 1; i < end; ++i)
            {
                extend(box, objects[i].bounds.minimum);
                extend(box, objects[i].bounds.maximum);
            }
            nodes[current].bounds = box;
            if (end - begin > options.leaf_objects)
            {
                const auto size = box.maximum - box.minimum;
                unsigned axis = size.y > size.x ? 1 : 0;
                if (size.z > (axis ? size.y : size.x))
                    axis = 2;
                auto center = [axis](const auto &v) {
                    auto p = v.bounds.minimum + v.bounds.maximum;
                    return axis == 0 ? p.x : axis == 1 ? p.y : p.z;
                };
                // Object IDs are unique (meshes < base <= props) and bounds are finite, so this
                // comparator is a strict total order: unstable sort yields the identical order
                // without stable_sort's scratch buffer.
                std::sort(objects.begin() + begin, objects.begin() + end, [&](const auto &a, const auto &b) {
                    auto x = center(a), y = center(b);
                    return x == y ? a.object < b.object : x < y;
                });
                const auto children =
                    std::min<std::size_t>(4, (end - begin + options.leaf_objects - 1) / options.leaf_objects);
                need(children <= options.max_nodes - nodes.size(), "Hierarchy node budget exceeded");
                nodes[current].children = nodes.size();
                nodes[current].child_count = children;
                for (std::size_t c = 0; c < children; ++c)
                    nodes.push_back({begin + (end - begin) * c / children, begin + (end - begin) * (c + 1) / children});
            }
        }
        std::array<Lump, 8> staged;
        auto &totals = staged[0].bytes;
        auto &fades = staged[1].bytes;
        auto &tree = staged[2].bytes;
        auto &cells = staged[3].bytes;
        auto &aabbs = staged[4].bytes;
        auto &refs = staged[5].bytes;
        auto &ref_bounds = staged[6].bytes;
        auto &level = staged[7].bytes;
        for (const auto &n : nodes)
        {
            point(aabbs, n.bounds.minimum, true);
            u32(aabbs, 0x40000000u | std::uint32_t(n.children << 8) | std::uint32_t(n.child_count));
            point(aabbs, n.bounds.maximum, false);
            u32(aabbs, 0x40000000u | std::uint32_t(n.begin << 8) | std::uint32_t(n.child_count ? 0 : n.end - n.begin));
            u32(totals, std::uint32_t(n.end - n.begin));
        }
        // Children follow their parent, so a reverse pass sees every subtree before its root.
        std::vector<double> largest(nodes.size());
        fades.resize(nodes.size() * 2);
        for (std::size_t i = nodes.size(); i-- > 0;)
        {
            const auto &n = nodes[i];
            for (std::size_t c = 0; c < n.child_count; ++c)
                largest[i] = std::max(largest[i], largest[n.children + c]);
            if (!n.child_count)
                for (std::size_t r = n.begin; r < n.end; ++r)
                    largest[i] = std::max(
                        largest[i], objects[r].object < base
                                        ? NodeFadeInfinite
                                        : tf2_visibility::prop_fade(dictionary.instances[objects[r].object - base],
                                                                    objects[r].fade));
            const auto fade = fade_word(aabbs, i, n.end - n.begin, largest[i]);
            fades[i * 2] = std::uint8_t(fade);
            fades[i * 2 + 1] = std::uint8_t(fade >> 8);
        }
        for (const auto &object : objects)
        {
            u32(refs, object.object);
            point(ref_bounds, object.bounds.minimum, true);
            u32(ref_bounds, 0);
            point(ref_bounds, object.bounds.maximum, false);
            u32(ref_bounds, 0);
        }
        u32(tree, 0xffffffff);
        u32(tree, 0);
        u16(cells, 0);
        u16(cells, 0);
        u16(cells, 1);
        u16(cells, 65535);
        for (auto boundary : render_ranges)
            u32(level, boundary);
        u32(level, base);
        u32(level, std::uint32_t(props.size()));
        u32(level, 0);
        u32(level, 0);
        u32(level, std::bit_cast<std::uint32_t>(-1.f));
        u32(level, tf2_visibility::models_with_data(image.lumps[0xe].bytes));
        std::size_t bytes = 0;
        for (auto &lump : staged)
        {
            need(lump.bytes.size() <= options.max_bytes - bytes, "Hierarchy byte budget exceeded");
            bytes += lump.bytes.size();
        }
        for (std::size_t n = 0; n < owned.size(); ++n)
            image.lumps[owned[n]] = std::move(staged[n]);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool validate_hierarchical_world_visibility(const GeometryInfo &geometry, const Container &image, std::string &error,
                                            StaticPropFormatPolicy policy,
                                            std::optional<std::array<std::uint32_t, 3>> explicit_ranges)
{
    error.clear();
    try
    {
        StaticPropDictionary props;
        if (!validate_static_prop_dictionary(image.lumps[0x23].bytes, props, error, policy))
            return false;
        const auto render_ranges = ranges(geometry.meshes.size(), explicit_ranges);
        const std::size_t visible = render_ranges[2];
        const auto count = visible + props.instances.size(), base = (visible + 63) & ~std::size_t(63);
        need(count && count <= HierarchyFieldWidths::indices, "Hierarchy object count exceeds the 22-bit index range");
        const auto &a = image.lumps[0x77].bytes;
        need(a.size() % 32 == 0 && a.size() >= 32 && a.size() / 32 <= HierarchyFieldWidths::indices,
             "Hierarchy node storage invalid");
        const auto nodes = a.size() / 32;
        // The engine reads 0x25 only for nodes with children, so the array may end after the last of those.
        const auto &totals = image.lumps[0x25].bytes;
        const auto &fades = image.lumps[0x27].bytes;
        need(totals.size() % 4 == 0 && totals.size() / 4 <= nodes && fades.size() == nodes * 2,
             "Hierarchy totals/fades size mismatch");
        const auto child_word = [&](std::size_t i) { return read(a, i * 32 + 12); };
        const auto object_word = [&](std::size_t i) { return read(a, i * 32 + 28); };
        const auto subtree = [&](std::size_t i) -> std::size_t {
            return child_word(i) & 255 ? read(totals, i * 4) : object_word(i) & 255;
        };
        const auto fade_at = [&](std::size_t i) { return unsigned(fades[i * 2]) | unsigned(fades[i * 2 + 1]) << 8; };
        const auto &refs = image.lumps[0x78].bytes;
        const auto &rb = image.lumps[0x79].bytes;
        need(refs.size() == count * 4 && rb.size() == count * 32, "Hierarchy reference coverage size mismatch");
        const auto &tree = image.lumps[0x6a].bytes;
        const auto &cells = image.lumps[0x6b].bytes;
        // Cell flag value 4 has an open compile rule and no known engine effect: either value is valid.
        need(tree.size() == 8 && read(tree, 0) == 0xffffffff && read(tree, 4) == 0 && cells.size() == 8 &&
                 read(cells, 0) == 0 && (read(cells, 4) & ~4u) == 0xffff0001u,
             "Hierarchy one-cell classification mismatch");
        const auto &level = image.lumps[0x7b].bytes;
        need(level.size() == 36 && read(level, 0) == render_ranges[0] && read(level, 4) == render_ranges[1] &&
                 read(level, 8) == render_ranges[2] && read(level, 12) == base &&
                 read(level, 16) == props.instances.size() && 
                 read(level, 32) == tf2_visibility::models_with_data(image.lumps[0xe].bytes),
             "Hierarchy LevelInfo mismatch");
        need(std::abs(length(point(level, 20)) - 1) <= 1e-4, "Hierarchy LevelInfo sun normal is not unit length");
        std::vector<bool> visited(nodes), references(count), identities(count);
        struct Pending
        {
            std::size_t node, begin, end;
        };
        std::vector<Pending> pending{{0, 0, count}};
        std::vector<std::size_t> order; // parents before children
        std::vector<double> largest(nodes);
        while (!pending.empty())
        {
            const auto p = pending.back();
            pending.pop_back();
            need(p.node < nodes && !visited[p.node], "Hierarchy cycle or shared node");
            visited[p.node] = true;
            order.push_back(p.node);
            const auto box = bounds(a, p.node * 32);
            valid(box);
            const auto child = child_word(p.node), object = object_word(p.node), children = child & 255,
                       own = object & 255, first_child = (child >> 8) & 0x3fffff, first_ref = (object >> 8) & 0x3fffff;
            // Bit 30 is never read by the engine; bit 31 belongs to its loader.
            need(!((child | object) & 0x80000000) && first_ref == p.begin && own <= p.end - p.begin &&
                     subtree(p.node) == p.end - p.begin &&
                     (p.node >= totals.size() / 4 || read(totals, p.node * 4) == p.end - p.begin),
                 "Hierarchy metadata/subtree total mismatch");
            if (children)
            {
                need(first_child > p.node && first_child <= nodes && children <= nodes - first_child,
                     "Hierarchy child range invalid");
                std::size_t next = p.begin + own; // own references come before those of the children
                for (unsigned c = 0; c < children; ++c)
                {
                    const auto id = first_child + c;
                    const auto b = bounds(a, id * 32);
                    valid(b);
                    need(contains(box, b), "Hierarchy child escapes parent bounds");
                    const auto total = subtree(id);
                    need(total && total <= p.end - next &&
                             ((read(a, id * 32 + 28) >> 8) & HierarchyFieldWidths::indices) == next,
                         "Hierarchy child references are not contiguous");
                    pending.push_back({id, next, next + total});
                    next += total;
                }
                need(next == p.end, "Hierarchy child intervals omit references");
            }
            else
                need(first_child == 0 && own == p.end - p.begin && own, "Hierarchy leaf count mismatch");
            for (std::size_t r = p.begin; r < p.begin + own; ++r)
            {
                need(!references[r], "Hierarchy reference shared by leaves");
                references[r] = true;
                auto b = bounds(rb, r * 32);
                in_extent(b);
                need(read(rb, r * 32 + 12) == 0 && read(rb, r * 32 + 28) == 0 && row_within(box, b),
                     "Hierarchy object bounds escape owning leaf");
                const auto id = read(refs, r * 4);
                const auto ordinal = id < visible ? id : id >= base ? visible + id - base : count;
                need(ordinal < count && !identities[ordinal], "Hierarchy duplicate or unknown object ID");
                identities[ordinal] = true;
                if (id < visible)
                    need(row_encloses(b, geometry.meshes[id].bounds),
                         "Hierarchy mesh reference shrinks actual render geometry");
                // A prop without an authored distance fades by its model, never below the engine floor.
                largest[p.node] = std::max(
                    largest[p.node], id < visible ? NodeFadeInfinite
                                                  : tf2_visibility::prop_fade(props.instances[id - base],
                                                                              tf2_visibility::prop_fade_floor()));
            }
        }
        // The engine skips a node with its whole subtree by this word, so it may be larger than the rule asks, never smaller.
        for (auto n = order.rbegin(); n != order.rend(); ++n)
        {
            const auto child = child_word(*n), children = child & 255, first_child = (child >> 8) & 0x3fffff;
            for (std::size_t c = first_child; c < first_child + children; ++c)
            {
                largest[*n] = std::max(largest[*n], largest[c]);
                need(fade_at(c) <= fade_at(*n), "Hierarchy node fades before its child");
            }
            need(fade_at(*n) >= fade_word(a, *n, subtree(*n), largest[*n]),
                 "Hierarchy node fades before its objects");
        }
        need(std::all_of(visited.begin(), visited.end(), [](bool p) { return p; }) &&
                 std::all_of(references.begin(), references.end(), [](bool p) { return p; }) &&
                 std::all_of(identities.begin(), identities.end(), [](bool p) { return p; }),
             "Hierarchy has unreachable nodes or omitted references");
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool validate_hierarchical_candidate(const Container &image, std::string &error)
{
    GeometryInfo geometry;
    if (!validate_candidate_geometry(image, geometry, error))
        return false;
    return validate_hierarchical_world_visibility(geometry, image, error);
}

}
