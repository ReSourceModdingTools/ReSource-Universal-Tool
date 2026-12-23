// Original static-prop transform bounds and single-cell object references.
#include "formats/map_static_props.hpp"
#include "modules/ReBuild/map_bsp_hierarchy.hpp"
#include "modules/ReBuild/map_bsp_node_fade.hpp"
#include "modules/ReBuild/map_tf2_s3_visibility.hpp"
#include "modules/ReBuild/map_water_spatial.hpp"
#include <string_view>
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <map>
#include <stdexcept>
namespace rsr::map::bsp
{
namespace
{
using Bytes = std::vector<std::uint8_t>;
void need(bool pass, const char *why)
{
    if (!pass)
        throw std::runtime_error(why);
}
void need(bool passed, const std::string &text)
{
    if (!passed)
        need(false, std::string(text).c_str());
}
std::uint32_t get(const Bytes &data, std::size_t at)
{
    need(at <= data.size() && data.size() - at >= 4, "Truncated static-prop spatial relationship");
    return std::uint32_t(data[at]) | (std::uint32_t(data[at + 1]) << 8) | (std::uint32_t(data[at + 2]) << 16) |
           (std::uint32_t(data[at + 3]) << 24);
}
void word(Bytes &data, std::uint32_t n)
{
    for (unsigned i = 0; i < 4; ++i)
        data.push_back(std::uint8_t(n >> (i * 8)));
}
void put(Bytes &data, std::size_t at, std::uint32_t n)
{
    need(at <= data.size() && data.size() - at >= 4, "Static-prop spatial field is absent");
    for (unsigned i = 0; i < 4; ++i)
        data[at + i] = std::uint8_t(n >> (i * 8));
}
void extend(CompileBounds &b, Vec3 p)
{
    b.minimum = {std::min(b.minimum.x, p.x), std::min(b.minimum.y, p.y), std::min(b.minimum.z, p.z)};
    b.maximum = {std::max(b.maximum.x, p.x), std::max(b.maximum.y, p.y), std::max(b.maximum.z, p.z)};
}
// Visibility bounds are serialized as float32 (lumps 0x77/0x79), so the only coordinate
// limit is finite float32 range; anything else would write inf/NaN into the BSP.
void finite(CompileBounds b)
{
    for (double n : {b.minimum.x, b.minimum.y, b.minimum.z, b.maximum.x, b.maximum.y, b.maximum.z})
        need(std::isfinite(n) && std::abs(n) <= double((std::numeric_limits<float>::max)()),
             "Static-prop bounds are not finite float32 coordinates");
}
void valid(CompileBounds b)
{
    finite(b);
    need(b.minimum.x <= b.maximum.x && b.minimum.y <= b.maximum.y && b.minimum.z <= b.maximum.z,
         "Inverted static-prop model bounds");
}
void point(Bytes &bytes, Vec3 p, bool lower)
{
    for (double n : {p.x, p.y, p.z})
    {
        float value = float(n);
        if ((lower && double(value) > n) || (!lower && double(value) < n))
            value = std::nextafter(value, lower ? -INFINITY : INFINITY);
        word(bytes, std::bit_cast<std::uint32_t>(value));
    }
}
CompileBounds corner_union(const StaticPropInstance &prop, CompileBounds local)
{
    // The 8-corner union is independent of min/max order, so provider bounds only need
    // finite corners; the result below is rebuilt in min/max order.
    finite(local);
    const double rad = 3.14159265358979323846 / 180., p = prop.angles.x * rad, y = prop.angles.y * rad,
                 r = prop.angles.z * rad;
    const double cp = std::cos(p), sp = std::sin(p), cy = std::cos(y), sy = std::sin(y), cr = std::cos(r),
                 sr = std::sin(r);
    auto rotate = [&](Vec3 v) {
        v = v * prop.scale;
        const Vec3 rolled{v.x, cr * v.y - sr * v.z, sr * v.y + cr * v.z};
        const Vec3 pitched{cp * rolled.x + sp * rolled.z, rolled.y, -sp * rolled.x + cp * rolled.z};
        return Vec3{cy * pitched.x - sy * pitched.y, sy * pitched.x + cy * pitched.y, pitched.z} + prop.origin;
    };
    auto first = rotate(local.minimum);
    CompileBounds result{first, first};
    for (unsigned corner = 1; corner < 8; ++corner)
        extend(result,
               rotate({corner & 1 ? local.maximum.x : local.minimum.x, corner & 2 ? local.maximum.y : local.minimum.y,
                       corner & 4 ? local.maximum.z : local.minimum.z}));
    valid(result);
    return result;
}
// S3 uses the serialized transform (map_static_props.cpp).
// Preserve the authored envelope too. Native trig precision remains unknown.
CompileBounds transformed(const StaticPropInstance &prop, CompileBounds local)
{
    auto result = corner_union(prop, local);
    auto packed = [](Vec3 v) -> Vec3 {
        return {float(v.x), float(v.y), float(v.z)};
    };
    StaticPropInstance row;
    row.origin = packed(prop.origin);
    row.angles = packed(prop.angles);
    row.scale = float(prop.scale);
    if (row.origin.x != prop.origin.x || row.origin.y != prop.origin.y || row.origin.z != prop.origin.z ||
        row.angles.x != prop.angles.x || row.angles.y != prop.angles.y || row.angles.z != prop.angles.z ||
        row.scale != prop.scale)
    {
        const auto serialized = corner_union(row, local);
        extend(result, serialized.minimum);
        extend(result, serialized.maximum);
    }
    return result;
}
// Provider rows keyed by model. A model listed more than once keeps a conservative merge:
// union of its bounds (visibility must enclose every listed shape) and the smallest skin
// count (no prop may select a skin some listing lacks). Bounds/skins are checked per
// prop where they are used, so an unused bad provider never blocks the build.
std::map<std::string, StaticPropModelBounds> provider_lookup(std::span<const StaticPropModelBounds> models)
{
    std::map<std::string, StaticPropModelBounds> lookup;
    for (const auto &model : models)
    {
        // Same 8-corner envelope in min/max order (corner_union does not depend on it).
        CompileBounds box{model.bounds.minimum, model.bounds.minimum};
        extend(box, model.bounds.maximum);
        auto [at, fresh] = lookup.emplace(model.model, model);
        auto &row = at->second;
        if (fresh)
        {
            row.bounds = box;
            continue;
        }
        extend(row.bounds, box.minimum);
        extend(row.bounds, box.maximum);
        row.skins = std::min(row.skins, model.skins);
    }
    return lookup;
}
bool finite_bounds(const CompileBounds &b)
{
    for (double n : {b.minimum.x, b.minimum.y, b.minimum.z, b.maximum.x, b.maximum.y, b.maximum.z})
        if (!(std::isfinite(n) && std::abs(n) <= double((std::numeric_limits<float>::max)())))
            return false;
    return true;
}
using ProviderLookup = std::map<std::string, StaticPropModelBounds>;
// World visibility bounds of one instance. A prop whose model has no provider row or no
// finite bounds keeps its place in the dictionary and is referenced by a point bound at
// its own origin (the only source-derived extent left); resolve_static_prop_providers
// reports it. An out-of-range skin is resolved there before encoding, never here.
CompileBounds prop_world_bounds(const StaticPropInstance &prop, const ProviderLookup &lookup)
{
    const auto found = lookup.find(prop.model);
    if (found != lookup.end() && finite_bounds(found->second.bounds))
    {
        need(!found->second.skins || prop.skin < found->second.skins,
             "Static-prop model '" + prop.model + "' does not have skin " + std::to_string(prop.skin) +
                 "; resolve providers before placing props");
        return transformed(prop, found->second.bounds);
    }
    const CompileBounds point{prop.origin, prop.origin};
    valid(point);
    return point;
}
}
bool static_prop_transformed_bounds(const StaticPropInstance &prop, const StaticPropModelBounds &provider,
                                    CompileBounds &output, std::string &error)
{
    error.clear();
    try
    {
        need(prop.model == provider.model, "Static-prop bounds provider model mismatch");
        const auto value = transformed(prop, provider.bounds);
        auto next = value;
        auto outward = [](double n, bool lower) {
            float v = float(n);
            if ((lower && double(v) > n) || (!lower && double(v) < n))
                v = std::nextafter(v, lower ? -INFINITY : INFINITY);
            return double(v);
        };
        next.minimum = {outward(value.minimum.x, true), outward(value.minimum.y, true), outward(value.minimum.z, true)};
        next.maximum = {outward(value.maximum.x, false), outward(value.maximum.y, false),
                        outward(value.maximum.z, false)};
        valid(next);
        output = next;
        return true;
    }
    catch (const std::exception &exception)
    {
        error = exception.what();
        return false;
    }
}
bool static_prop_visibility_objects(const StaticPropDictionary &dictionary, std::span<const StaticPropModelBounds> models,
                                    std::uint32_t first_object,
                                    std::vector<std::pair<std::uint32_t, CompileBounds>> &objects, std::string &error)
{
    error.clear();
    try
    {
        need(first_object <= HierarchyFieldWidths::indices &&
                 dictionary.instances.size() <= HierarchyFieldWidths::indices - first_object,
             "Static-prop object identities exceed the native 22-bit reference range");
        const auto lookup = provider_lookup(models);
        std::vector<std::pair<std::uint32_t, CompileBounds>> result;
        result.reserve(dictionary.instances.size());
        for (std::size_t n = 0; n < dictionary.instances.size(); ++n)
        {
            const auto &prop = dictionary.instances[n];
            result.emplace_back(first_object + std::uint32_t(n), prop_world_bounds(prop, lookup));
        }
        objects = std::move(result);
        return true;
    }
    catch (const std::exception &exception)
    {
        error = exception.what();
        return false;
    }
}
bool emit_static_prop_visibility(const StaticPropDictionary &dictionary, std::span<const StaticPropModelBounds> models,
                                 const GeometryInfo &geometry, Container &image, std::string &error,
                                 StaticPropFormatPolicy policy,
                                 std::optional<std::array<std::uint32_t, 3>> render_boundaries,
                                 const WaterPartition *water)
{
    error.clear();
    try
    {
        need(image.version == 47, "Static-prop visibility supports S3 BSP47 only");
        Bytes dictionary_bytes;
        if (!encode_static_prop_dictionary(dictionary, dictionary_bytes, error, policy))
            return false;
        if (dictionary.instances.empty())
        {
            image.lumps[0x23] = {std::move(dictionary_bytes), 0, 0};
            return true;
        }
        if (water)
        {
            // Water maps publish a multi-cell visibility graph; props join it as extra cell
            // objects after the render meshes instead of a separate single-cell hierarchy.
            const auto &level = image.lumps[0x7b].bytes;
            need(level.size() == 36 && get(level, 8) == geometry.meshes.size() && get(level, 16) == 0,
                 "Static props must be placed after water and before any other prop stage");
            const auto first = (std::uint32_t(geometry.meshes.size()) + 63u) & ~63u;
            need(get(level, 12) == first, "Static-prop object base differs from the render mesh count");
            StaticPropDictionary previous;
            if (!validate_static_prop_dictionary(image.lumps[0x23].bytes, previous, error))
                return false;
            need(previous.instances.empty(), "Static props were already placed in this map");
            std::vector<std::pair<std::uint32_t, CompileBounds>> found;
            if (!static_prop_visibility_objects(dictionary, models, first, found, error))
                return false;
            // Each prop carries the distance the engine fades it at, so the node words of lump 0x27 can cull it.
            const auto fades = tf2_visibility::prop_fades(dictionary, models);
            std::vector<WaterSpatialObject> objects;
            objects.reserve(found.size());
            for (std::size_t n = 0; n < found.size(); ++n)
                objects.push_back({found[n].first, found[n].second, -1, fades[n]});
            Bytes info = level;
            put(info, 16, std::uint32_t(dictionary.instances.size()));
            if (!republish_water_spatial(*water, *water, geometry, objects, image, error))
                return false;
            image.lumps[0x23] = {std::move(dictionary_bytes), 0, 0};
            image.lumps[0x7b] = {std::move(info), 0, 0};
            return true;
        }
        // Without explicit boundaries, keep the renderer intervals an earlier stage already
        // published (e.g. a decal overlay interval) instead of assuming one opaque interval.
        auto published = std::array<std::uint32_t, 3>{std::uint32_t(geometry.meshes.size()),
                                                      std::uint32_t(geometry.meshes.size()),
                                                      std::uint32_t(geometry.meshes.size())};
        if (const auto &level = image.lumps[0x7b].bytes; level.size() == 36 && get(level, 8) == geometry.meshes.size() &&
                                                          get(level, 0) <= get(level, 4) && get(level, 4) <= get(level, 8))
            published = {get(level, 0), get(level, 4), get(level, 8)};
        const auto ranges = render_boundaries.value_or(published);
        need(ranges[0] <= ranges[1] && ranges[1] <= ranges[2] && ranges[2] <= geometry.meshes.size(),
             "Static-prop renderer intervals are invalid");
        const auto object_count = ranges[2] + dictionary.instances.size();
        // 1 childless node holds at most the u8 object count of a leaf; more objects need the node hierarchy.
        if (render_boundaries || object_count > HierarchyFieldWidths::leaf_objects ||
            image.lumps[0x77].bytes.size() > 32)
        {
            const auto &level = image.lumps[0x7b].bytes;
            need(level.size() == 36 && get(level, 0) == ranges[0] && get(level, 4) == ranges[1] &&
                     get(level, 8) == ranges[2] && get(level, 16) == 0,
                 "Static-prop hierarchy cannot overwrite water/decal/prop intervals");
            need(image.lumps[0x24].bytes.empty(), "Static-prop hierarchy cannot overwrite fluid spatial profiles");
            for (unsigned n = 0x6c; n <= 0x74; ++n)
                need(image.lumps[n].bytes.empty(), "Static-prop hierarchy cannot overwrite portal graphs");
            StaticPropDictionary previous;
            if (!validate_static_prop_dictionary(image.lumps[0x23].bytes, previous, error))
                return false;
            need(previous.instances.empty(), "Static-prop hierarchy cannot overwrite a nonempty dictionary");
            const auto lookup = provider_lookup(models);
            const auto base = (ranges[2] + 63u) & ~63u;
            const auto fades = tf2_visibility::prop_fades(dictionary, models);
            std::vector<VisibilityObjectBounds> references;
            references.reserve(dictionary.instances.size());
            for (std::size_t n = 0; n < dictionary.instances.size(); ++n)
            {
                const auto &prop = dictionary.instances[n];
                references.push_back({base + std::uint32_t(n), prop_world_bounds(prop, lookup), fades[n]});
            }
            Container staged;
            staged.version = image.version;
            staged.map_revision = image.map_revision;
            staged.max_lump = image.max_lump;
            staged.lumps[0xe] = image.lumps[0xe];
            staged.lumps[0x50] = image.lumps[0x50];
            staged.lumps[0x23] = {std::move(dictionary_bytes), 0, 0};
            HierarchicalVisibilityOptions hierarchy_options;
            hierarchy_options.static_prop_policy = policy;
            hierarchy_options.render_boundaries = ranges;
            if (!emit_hierarchical_single_cell_world(geometry, references, staged, error, hierarchy_options))
                return false;
            constexpr std::array<unsigned, 9> owned{0x23, 0x25, 0x27, 0x6a, 0x6b, 0x77, 0x78, 0x79, 0x7b};
            for (auto n : owned)
                image.lumps[n] = std::move(staged.lumps[n]);
            return true;
        }
        const auto meshes = geometry.meshes.size(), props = dictionary.instances.size(), count = meshes + props;
        need(count <= HierarchyFieldWidths::leaf_objects,
             "Static props plus render meshes exceed the object count 1 visibility node can hold");
        const auto &level = image.lumps[0x7b].bytes;
        // Decal overlay intervals are plain single-cell render objects; they are preserved verbatim.
        need(level.size() == 36 && get(level, 0) == ranges[0] && get(level, 4) == ranges[1] &&
                 get(level, 8) == meshes && ranges[2] == meshes && get(level, 16) == 0,
             "Static-prop visibility cannot overwrite props or overlay/water spatial layouts");
        need(image.lumps[0x24].bytes.empty(), "Static-prop single-cell visibility cannot overwrite fluid spatial profiles");
        need(image.lumps[0x77].bytes.size() == 32 && image.lumps[0x78].bytes.size() == meshes * 4 &&
                 image.lumps[0x79].bytes.size() == meshes * 32,
             "Static-prop visibility requires matching initial mesh references");
        StaticPropDictionary previous;
        need(validate_static_prop_dictionary(image.lumps[0x23].bytes, previous, error) && previous.instances.empty(),
             "Static-prop visibility cannot overwrite an existing nonempty dictionary");
        const auto lookup = provider_lookup(models);
        Bytes refs = image.lumps[0x78].bytes, bounds = image.lumps[0x79].bytes, total, root, fade, info = level;
        auto cell = geometry.world_bounds;
        const auto first_prop = (std::uint32_t(meshes) + 63u) & ~63u;
        for (std::size_t i = 0; i < props; ++i)
        {
            const auto &prop = dictionary.instances[i];
            const auto world = prop_world_bounds(prop, lookup);
            extend(cell, world.minimum);
            extend(cell, world.maximum);
            word(refs, first_prop + std::uint32_t(i));
            point(bounds, world.minimum, true);
            word(bounds, 0);
            point(bounds, world.maximum, false);
            word(bounds, 0);
        }
        valid(cell);
        point(root, cell.minimum, true);
        word(root, 0x40000000u);
        point(root, cell.maximum, false);
        word(root, 0x40000000u | std::uint32_t(count));
        word(total, std::uint32_t(count));
        // Lump 0x27: the engine skips the node with all its objects beyond this word. A world mesh never fades; props
        // alone fade at the largest of their distances, measured from the stored (rounded) box.
        {
            double largest = meshes ? NodeFadeInfinite : 0;
            for (const double distance : tf2_visibility::prop_fades(dictionary, models))
                largest = std::max(largest, distance);
            std::array<double, 3> low{}, high{};
            for (std::size_t axis = 0; axis < 3; ++axis)
            {
                low[axis] = std::bit_cast<float>(get(root, axis * 4));
                high[axis] = std::bit_cast<float>(get(root, 16 + axis * 4));
            }
            const auto stored = node_fade_word(count, largest, node_box_half_diagonal(low, high));
            fade = {std::uint8_t(stored), std::uint8_t(stored >> 8)};
        }
        put(info, 12, first_prop);
        put(info, 16, std::uint32_t(props));
        // All validation/allocation precedes no-throw publication of owned buffers.
        image.lumps[0x23] = {std::move(dictionary_bytes), 0, 0};
        image.lumps[0x25] = {std::move(total), 0, 0};
        image.lumps[0x27] = {std::move(fade), 0, 0};
        image.lumps[0x77] = {std::move(root), 0, 0};
        image.lumps[0x78] = {std::move(refs), 0, 0};
        image.lumps[0x79] = {std::move(bounds), 0, 0};
        image.lumps[0x7b] = {std::move(info), 0, 0};
        return true;
    }
    catch (const std::exception &exception)
    {
        error = exception.what();
        return false;
    }
}
void resolve_static_prop_providers(StaticPropDictionary &dictionary, std::span<const StaticPropModelBounds> models,
                                   std::vector<std::pair<ObjectId, std::string>> *warnings)
{
    const auto lookup = provider_lookup(models);
    auto note = [&](const StaticPropInstance &prop, std::string text) {
        if (warnings)
            warnings->emplace_back(prop.entity, std::move(text));
    };
    for (auto &prop : dictionary.instances)
    {
        const auto found = lookup.find(prop.model);
        if (found == lookup.end() || !finite_bounds(found->second.bounds))
        {
            note(prop, "prop_static entity " + std::to_string(prop.entity) + ": model " + prop.model +
                           " has no bounds RUT can read, so the prop is culled as a point at its origin. Fix: pick "
                           "a model RUT can load.");
            continue;
        }
        if (found->second.skins && prop.skin >= found->second.skins)
        {
            note(prop, "prop_static entity " + std::to_string(prop.entity) + ": model " + prop.model +
                           " has " + std::to_string(found->second.skins) + " skins, so skin " +
                           std::to_string(prop.skin) + " was replaced by skin 0.");
            prop.skin = 0;
        }
        if (const auto &groups = found->second.render_groups; !prop.render_group && prop.skin < groups.size())
            prop.render_group = groups[prop.skin];
    }
    // A replaced skin can join rows of the same model.
    order_static_prop_rows(dictionary);
}
bool bind_static_prop_default_lighting(const StaticPropDictionary &dictionary, const Container &image,
                                       std::string &error, StaticPropFormatPolicy policy)
{
    try
    {
        need(image.version == 47, "Default static-prop lighting requires S3 BSPv47");
        std::vector<std::uint8_t> expected;
        need(encode_static_prop_dictionary(dictionary, expected, error, policy), error);
        need(image.lumps[0x23].bytes == expected,
             "Default static-prop lighting dictionary differs from the validated instances");
        for (const auto lump : {4, 0x65, 0x66, 0x67, 0x68})
            need(image.lumps[lump].bytes.empty(),
                 "Default static-prop lighting requires empty probe storage, index mapping and spatial tables; a "
                 "populated probe profile needs its own verified binder");
        error.clear();
        return true;
    }
    catch (const std::exception &exception)
    {
        error = exception.what();
        return false;
    }
}

}
