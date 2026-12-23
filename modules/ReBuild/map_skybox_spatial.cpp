// Original two-cell assembly from measured loader/render contracts.
#include "modules/ReBuild/map_skybox_spatial.hpp"
#include "modules/ReBuild/map_bsp_hierarchy.hpp"
#include "modules/ReBuild/map_cell_box_classifier.hpp"
#include "modules/ReBuild/map_tf2_s3_visibility.hpp"
#include "modules/ReBuild/map_water_spatial.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <map>
#include <limits>
#include <set>
#include <stdexcept>
namespace rsr::map::bsp
{
namespace
{
using Bytes = std::vector<std::uint8_t>;
constexpr auto owned = std::to_array<unsigned>(
    {1, 0x23, 0x25, 0x27, 0x6a, 0x6b, 0x6c, 0x6d, 0x6e, 0x6f, 0x70, 0x71, 0x72, 0x73, 0x74, 0x77, 0x78, 0x79, 0x7b});
void need(bool pass, const char *why)
{
    if (!pass)
        throw std::runtime_error(why);
}
std::uint32_t get(const Bytes &b, std::size_t p)
{
    need(p <= b.size() && b.size() - p >= 4, "Truncated projected-sky record");
    return std::uint32_t(b[p]) | std::uint32_t(b[p + 1]) << 8 | std::uint32_t(b[p + 2]) << 16 |
           std::uint32_t(b[p + 3]) << 24;
}
void word(Bytes &b, std::uint32_t x)
{
    for (unsigned n = 0; n < 4; ++n)
        b.push_back(std::uint8_t(x >> (n * 8)));
}
void half(Bytes &b, unsigned x)
{
    b.push_back(std::uint8_t(x));
    b.push_back(std::uint8_t(x >> 8));
}
Vec3 point(const Bytes &b, std::size_t p)
{
    return {std::bit_cast<float>(get(b, p)), std::bit_cast<float>(get(b, p + 4)), std::bit_cast<float>(get(b, p + 8))};
}
CompileBounds bounds(const Bytes &b, std::size_t p)
{
    return {point(b, p), point(b, p + 16)};
}
void valid(CompileBounds b)
{
    for (double n : {b.minimum.x, b.minimum.y, b.minimum.z, b.maximum.x, b.maximum.y, b.maximum.z})
        // Bounds are stored as float32 AABB fields (rounded() already narrowed them).
        need(std::isfinite(n) && std::abs(n) <= double(std::numeric_limits<float>::max()),
             "Projected-sky bounds exceed the float32 AABB field range");
    need(b.minimum.x <= b.maximum.x && b.minimum.y <= b.maximum.y && b.minimum.z <= b.maximum.z,
         "Inverted projected-sky bounds");
}
void extend(CompileBounds &b, Vec3 p)
{
    b.minimum = {std::min(b.minimum.x, p.x), std::min(b.minimum.y, p.y), std::min(b.minimum.z, p.z)};
    b.maximum = {std::max(b.maximum.x, p.x), std::max(b.maximum.y, p.y), std::max(b.maximum.z, p.z)};
}
// A lump 0x79 row may be clipped to its cell and come out inverted, so each side is tested against its own limit.
bool within(CompileBounds a, CompileBounds b)
{
    return b.minimum.x >= a.minimum.x && b.minimum.y >= a.minimum.y && b.minimum.z >= a.minimum.z &&
           b.maximum.x <= a.maximum.x && b.maximum.y <= a.maximum.y && b.maximum.z <= a.maximum.z;
}
// The origin lies in the box on every axis where the box is not inverted.
bool holds_origin(CompileBounds b, Vec3 p)
{
    auto axis = [](double lo, double hi, double v) { return lo > hi || (lo <= v && v <= hi); };
    return axis(b.minimum.x, b.maximum.x, p.x) && axis(b.minimum.y, b.maximum.y, p.y) &&
           axis(b.minimum.z, b.maximum.z, p.z);
}
// Static props with this flag belong to the 3D sky cell and to no other cell (every retail S3 map checked). A prop
// without it may be there too.
constexpr std::uint8_t sky_prop_flag = 0x40;
// The compile rule of this cell flag is unknown: either value is valid.
constexpr std::uint32_t open_cell_flag = 4;
// The six-halfspace classifier puts on-face points inside the box, so a world-cell
// object must be strictly apart from the sky box on at least one axis.
bool disjoint(CompileBounds a, CompileBounds b)
{
    return a.maximum.x < b.minimum.x || b.maximum.x < a.minimum.x || a.maximum.y < b.minimum.y ||
           b.maximum.y < a.minimum.y || a.maximum.z < b.minimum.z || b.maximum.z < a.minimum.z;
}
// Bounds of the sky members. flagged: members through sky_prop_flag only, not in the sky prop list.
constexpr double sky_margin = 32;
struct SkyBox
{
    CompileBounds listed, all;
    std::vector<std::pair<ObjectId, CompileBounds>> flagged;
    explicit SkyBox(Vec3 camera) : listed{camera, camera}, all{camera, camera}
    {
    }
    static void join(CompileBounds &box, CompileBounds b)
    {
        extend(box, b.minimum);
        extend(box, b.maximum);
    }
    void add(ObjectId entity, CompileBounds b, bool in_list)
    {
        join(all, b);
        if (in_list)
            join(listed, b);
        else
            flagged.emplace_back(entity, b);
    }
    static CompileBounds grown(CompileBounds b);
    // The box must stay clear of an object of the world cells.
    void clear_of(CompileBounds object, CompileBounds sky, const char *why) const
    {
        if (disjoint(object, sky))
            return;
        if (flagged.empty() || !disjoint(object, grown(listed)))
            throw std::runtime_error(why);
        // Name the props that reach the object on their own, else all that take part in the box.
        std::vector<ObjectId> causes;
        for (const auto &[entity, b] : flagged)
        {
            auto box = listed;
            join(box, b);
            if (!disjoint(object, grown(box)))
                causes.push_back(entity);
        }
        if (causes.empty())
            for (const auto &[entity, b] : flagged)
                causes.push_back(entity);
        throw std::runtime_error(
            "prop_static entity " + std::to_string(causes.front()) +
            (causes.size() > 1 ? " (and " + std::to_string(causes.size() - 1) + " more)" : std::string{}) +
            " has staticpropflags 0x40, which marks it as a 3D sky prop, but it is in the world. Remove the flag or move "
            "the prop into the sky_camera area");
    }
};
void encoded_point(Bytes &b, Vec3 p, bool lower)
{
    for (double v : {p.x, p.y, p.z})
    {
        float f = float(v);
        if (lower ? double(f) > v : double(f) < v)
            f = std::nextafter(f, lower ? -INFINITY : INFINITY);
        word(b, std::bit_cast<std::uint32_t>(f));
    }
}
CompileBounds rounded(CompileBounds b)
{
    Bytes raw;
    encoded_point(raw, b.minimum, true);
    word(raw, 0);
    encoded_point(raw, b.maximum, false);
    word(raw, 0);
    return bounds(raw, 0);
}
CompileBounds SkyBox::grown(CompileBounds b)
{
    constexpr Vec3 margin{sky_margin, sky_margin, sky_margin};
    return rounded({b.minimum - margin, b.maximum + margin});
}
void header(const Container &image)
{
    need(image.version == 47 && image.max_lump == 127,
         "Projected sky requires the authored S3 BSP47 profile");
}
// One-way sky apertures target native virtual cell numCells+1, never the
// miniature cell itself. Six authored rectangles surround the world root.
void sky_portals(Container &staged, CompileBounds box)
{
    std::vector<PortalRow> rows;
    for (unsigned axis = 0; axis < 3; ++axis)
        for (unsigned high = 0; high < 2; ++high)
        {
            auto face = box;
            const auto &from = high ? box.maximum : box.minimum;
            if (axis == 0)
                face.minimum.x = face.maximum.x = from.x;
            else if (axis == 1)
                face.minimum.y = face.maximum.y = from.y;
            else
                face.minimum.z = face.maximum.z = from.z;
            // The world is on the positive side of its low faces.
            rows.push_back({face, axis, std::uint8_t(high), 1, 3});
        }
    PortalGraphCounts counts;
    std::string error;
    if (!encode_portal_graph(rows, staged.lumps, counts, error))
        throw std::runtime_error(error);
}
}
bool emit_projected_sky_static_props(const StaticPropDictionary &props, std::span<const StaticPropModelBounds> models,
                                     const GeometryInfo &geometry, const SkyCameraDraft &camera,
                                     std::span<const ObjectId> ids, Container &image, std::string &error,
                                     const WaterPartition *water)
{
    error.clear();
    try
    {
        header(image);
        // Structural camera needs only; semantic camera warnings were reported by
        // prepare_projected_sky_static_compile for the same draft.
        std::vector<std::pair<ObjectId, std::string>> camera_notes;
        if (water)
        {
            // Water maps already publish a multi-cell graph: the sky box becomes one more
            // detached cell of it and every prop an extra object (sky members pinned there).
            if (!validate_sky_camera_draft(camera, error, &camera_notes))
                throw std::runtime_error(error);
            need(!ids.empty(), "Projected sky requires at least one sky prop");
            std::set<ObjectId> wanted;
            for (auto id : ids)
                need(id && wanted.insert(id).second, "Duplicate or missing sky member identity");
            const auto &level = image.lumps[0x7b].bytes;
            need(level.size() == 36 && get(level, 8) == geometry.meshes.size() && get(level, 16) == 0,
                 "Static props must be placed after water and before any other prop stage");
            const auto first = (std::uint32_t(geometry.meshes.size()) + 63u) & ~63u;
            need(get(level, 12) == first, "Static-prop object base differs from the render mesh count");
            StaticPropDictionary previous;
            if (!validate_static_prop_dictionary(image.lumps[0x23].bytes, previous, error))
                throw std::runtime_error(error);
            need(previous.instances.empty(), "Static props were already placed in this map");
            Bytes dictionary;
            if (!encode_static_prop_dictionary(props, dictionary, error))
                throw std::runtime_error(error);
            std::vector<std::pair<std::uint32_t, CompileBounds>> found;
            if (!static_prop_visibility_objects(props, models, first, found, error))
                throw std::runtime_error(error);
            const auto fades = tf2_visibility::prop_fades(props, models);
            SkyBox members(camera.origin);
            std::vector<WaterSpatialObject> objects;
            objects.reserve(found.size());
            std::size_t matched = 0;
            for (std::size_t i = 0; i < found.size(); ++i)
            {
                auto b = found[i].second;
                const bool listed = wanted.contains(props.instances[i].entity);
                const bool member = listed || (props.instances[i].flags & sky_prop_flag);
                if (member)
                {
                    extend(b, props.instances[i].origin);
                    b = rounded(b);
                    members.add(props.instances[i].entity, b, listed);
                    matched += listed;
                }
                objects.push_back({found[i].first, b, member ? 0 : -1, fades[i]});
            }
            need(matched == wanted.size(),
                 "Every projected-sky member must be a collected noncolliding prop_static entity");
            const auto sky = SkyBox::grown(members.all);
            valid(sky);
            // Same per-object ownership rule as the two-cell path: world meshes and non-sky props stay out of the box.
            for (const auto &mesh : geometry.meshes)
                members.clear_of(mesh.bounds, sky,
                                 "World geometry reaches the sky_camera area; move the sky_camera and its sky props "
                                 "clear of the map's brushes, terrain and water");
            for (const auto &object : objects)
                if (object.cell != 0)
                    members.clear_of(object.bounds, sky,
                                     "A non-sky prop_static reaches the sky_camera area; move it or add it to the sky "
                                     "props");
            WaterPartition composed;
            if (!compose_projected_sky_partition(*water, sky, composed, error))
                throw std::runtime_error(error);
            const auto sky_cell = std::int32_t(composed.cells.size() - 1);
            for (auto &object : objects)
                if (object.cell == 0)
                    object.cell = sky_cell;
                else
                    object.cell = -1;
            Bytes info = level;
            for (unsigned i = 0; i < 4; ++i)
                info[16 + i] = std::uint8_t(props.instances.size() >> (i * 8));
            if (!republish_water_spatial(*water, composed, geometry, objects, image, error))
                throw std::runtime_error(error);
            image.lumps[0x23] = {std::move(dictionary), 0, 0};
            image.lumps[0x7b] = {std::move(info), 0, 0};
            return true;
        }
        for (unsigned i = 0x6c; i <= 0x74; ++i)
            need(image.lumps[i].bytes.empty(), "Projected sky cannot compose existing portal graphs");
        need(image.lumps[1].bytes.empty(), "Projected-sky first profile cannot compose existing plane/water layouts");
        if (!validate_sky_camera_draft(camera, error, &camera_notes))
            throw std::runtime_error(error);
        need(!ids.empty(), "Projected sky requires at least one sky prop");
        std::set<ObjectId> wanted;
        for (auto id : ids)
            need(id && wanted.insert(id).second, "Duplicate or missing sky member identity");
        // Reuse our validated single-cell prop encoder as the source for exact native
        // provider transforms, skins, dictionary and aligned object IDs. Only small
        // owned streams are staged; the world geometry is never copied here.
        Container staged;
        staged.version = image.version;
        staged.map_revision = image.map_revision;
        staged.max_lump = image.max_lump;
        for (auto id : owned)
            staged.lumps[id] = image.lumps[id];
        if (!emit_static_prop_visibility(props, models, geometry, staged, error))
            throw std::runtime_error(error);
        // Meshes after the visible interval are special draw records, not cell references.
        const std::size_t meshes = get(staged.lumps[0x7b].bytes, 8);
        need(meshes <= geometry.meshes.size(), "Projected-sky visible mesh interval exceeds the world meshes");
        std::vector<CellVisibilityReference> objects;
        for (std::size_t i = 0; i < meshes; ++i)
            objects.push_back({std::uint32_t(i), rounded(geometry.meshes[i].bounds), NodeFadeInfinite});
        std::vector<std::pair<std::uint32_t, CompileBounds>> found;
        if (!static_prop_visibility_objects(props, models, get(staged.lumps[0x7b].bytes, 12), found, error))
            throw std::runtime_error(error);
        auto world = rounded(geometry.world_bounds);
        const auto fades = tf2_visibility::prop_fades(props, models);
        SkyBox members(camera.origin);
        std::vector<unsigned> membership(meshes + props.instances.size(), 0);
        std::size_t matched = 0;
        for (std::size_t i = 0; i < props.instances.size(); ++i)
        {
            auto b = found[i].second;
            extend(b, props.instances[i].origin);
            b = rounded(b);
            objects.push_back({found[i].first, b, fades[i]});
            const bool listed = wanted.contains(props.instances[i].entity);
            if (listed || (props.instances[i].flags & sky_prop_flag))
            {
                matched += listed;
                membership[meshes + i] = 1;
                members.add(props.instances[i].entity, b, listed);
            }
            else
            {
                extend(world, b.minimum);
                extend(world, b.maximum);
            }
        }
        need(matched == wanted.size(),
             "Every projected-sky member must be a collected noncolliding prop_static entity");
        const auto sky = SkyBox::grown(members.all);
        world.minimum = world.minimum - Vec3{1024, 1024, 1024};
        world.maximum = world.maximum + Vec3{1024, 1024, 1024};
        world = rounded(world);
        valid(sky);
        valid(world);
        // Cell ownership is per object: the world root may enclose the sky box (the classifier
        // routes only points inside the box to the sky cell), but no world-cell object may reach it.
        for (std::size_t i = 0; i < membership.size(); ++i)
            if (!membership[i])
                members.clear_of(objects[i].bounds, sky,
                                 i < meshes ? "World geometry reaches the sky_camera area; move the sky_camera and its "
                                              "sky props clear of the map's brushes, terrain and water"
                                            : "A non-sky prop_static reaches the sky_camera area; move it or add it to "
                                              "the sky props");
        CellBoxClassifier classifier;
        CellBoxClassifierOptions options;
        options.world_bounds = world;
        options.box_bounds = sky;
        options.box_camera = camera.origin;
        if (!make_cell_box_classifier({}, options, classifier, error))
            throw std::runtime_error(error);
        Bytes cells;
        std::vector<CellVisibilityRoot> roots(2);
        roots[0].bounds = world;
        roots[1].bounds = sky;
        for (std::size_t i = 0; i < membership.size(); ++i)
            roots[membership[i]].references.push_back(objects[i]);
        for (unsigned cell = 0; cell < 2; ++cell)
        {
            half(cells, cell ? 0 : 6);
            half(cells, cell ? 6 : 0);
            half(cells, cell ? 3 : 1);
            half(cells, 65535);
        }
        staged.lumps[1] = {std::move(classifier.planes), 0, 0};
        staged.lumps[0x6a] = {std::move(classifier.nodes), 0, 0};
        staged.lumps[0x6b] = {std::move(cells), 0, 0};
        if (!encode_cell_visibility(std::move(roots), staged.lumps, error))
            throw std::runtime_error(error);
        sky_portals(staged, world);
        for (auto id : owned)
            image.lumps[id] = std::move(staged.lumps[id]);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool validate_projected_sky_static_props_candidate(const Container &image, std::string &error)
{
    error.clear();
    try
    {
        header(image);
        for (auto id : owned)
            need(image.lumps[id].version == 0 && image.lumps[id].four_cc == 0,
                 "Unsupported projected-sky spatial lump metadata");
        need(image.lumps[1].bytes.size() == 192 && image.lumps[0x6a].bytes.size() == 104,
             "Projected-sky classifier and portal planes require twelve planes and 13 nodes");
        const auto &cells = image.lumps[0x6b].bytes;
        need(cells.size() == 16, "Projected sky requires exactly two cells");
        for (unsigned c = 0; c < 2; ++c)
        {
            need(get(cells, c * 8) == (c ? 0x60000u : 6u) && (get(cells, c * 8 + 4) & ~open_cell_flag) == (0xffff0000u | (c ? 3u : 1u)),
                 "Projected-sky cell flags/portal/water fields differ");
        }
        const auto &roots = image.lumps[0x77].bytes;
        need(roots.size() >= 64 && roots.size() % 32 == 0, "Projected sky requires two AABB roots");
        auto world = bounds(roots, 0), sky = bounds(roots, 32);
        valid(world);
        valid(sky);
        CellBoxClassifier classifier;
        classifier.planes.assign(image.lumps[1].bytes.begin(), image.lumps[1].bytes.begin() + 96);
        classifier.nodes = image.lumps[0x6a].bytes;
        classifier.options.world_bounds = world;
        classifier.options.box_bounds = sky;
        classifier.options.box_camera = (sky.minimum + sky.maximum) * .5;
        classifier.first_appended_plane = 0;
        if (!validate_cell_box_classifier({}, classifier, error))
            throw std::runtime_error(error);
        Container expected;
        expected.lumps[1].bytes = classifier.planes;
        sky_portals(expected, world);
        need(expected.lumps[1].bytes == image.lumps[1].bytes, "Projected-sky aperture plane mismatch");
        for (unsigned i = 0x6c; i <= 0x74; ++i)
            need(expected.lumps[i].bytes == image.lumps[i].bytes,
                 "Projected-sky aperture topology/winding/incidence mismatch");
        StaticPropDictionary props;
        if (!validate_static_prop_dictionary(image.lumps[0x23].bytes, props, error))
            throw std::runtime_error(error);
        const auto &level = image.lumps[0x7b].bytes;
        need(level.size() == 36, "Projected-sky LevelInfo is absent");
        // Opaque, decal-overlay and total render intervals; every render mesh is a world-cell object.
        const auto opaque = get(level, 0), overlay_end = get(level, 4), meshes = get(level, 8),
                   base = (meshes + 63u) & ~63u;
        need(opaque && opaque <= overlay_end && overlay_end <= meshes && get(level, 12) == base &&
                 get(level, 16) == props.instances.size(),
             "Projected-sky opaque mesh/prop intervals differ");
        const auto count = std::size_t(meshes) + props.instances.size();
        need(count <= HierarchyFieldWidths::indices && !props.instances.empty(),
             "Projected-sky object count exceeds the native 22-bit reference range");
        const auto &refs = image.lumps[0x78].bytes;
        const auto &object_bounds = image.lumps[0x79].bytes;
        need(refs.size() == count * 4 && object_bounds.size() == count * 32 &&
                 image.lumps[0x25].bytes.size() == roots.size() / 8,
             "Projected-sky reference/totals size mismatch");
        std::vector<CellVisibilityRoot> trees(2);
        trees[0].bounds = world;
        trees[1].bounds = sky;
        std::vector<std::size_t> order(count, count);
        std::size_t offset = 0, sky_count = 0;
        auto all = world;
        for (unsigned c = 0; c < 2; ++c)
        {
            const std::size_t n = get(image.lumps[0x25].bytes, c * 4);
            need(n <= count - offset, "Projected-sky root reference interval overflow");
            for (std::size_t i = offset; i < offset + n; ++i)
            {
                const auto id = get(refs, i * 4);
                const auto ordinal = id < meshes ? id : id >= base ? std::size_t(meshes) + id - base : count;
                need(ordinal < count && order[ordinal] == count, "Unknown or duplicate projected-sky object reference");
                need(c == 0 || ordinal >= meshes, "World geometry was routed to the prop-only sky cell");
                auto b = bounds(object_bounds, i * 32);
                for (double side : {b.minimum.x, b.minimum.y, b.minimum.z, b.maximum.x, b.maximum.y, b.maximum.z})
                    need(std::isfinite(side), "Projected-sky object bounds are not finite");
                need(get(object_bounds, i * 32 + 12) == 0 && get(object_bounds, i * 32 + 28) == 0 &&
                         within(c ? sky : world, b) && (c || disjoint(b, sky)),
                     "Projected-sky object bounds escape owning cell");
                if (ordinal >= meshes)
                {
                    const auto &prop = props.instances[ordinal - meshes];
                    need(holds_origin(b, prop.origin),
                         "Projected-sky prop origin escapes conservative provider reference bounds");
                    need(c || !(prop.flags & sky_prop_flag), "A 3D sky static prop is referenced outside the sky cell");
                }
                order[ordinal] = i;
                trees[c].references.push_back({id, b,
                                               ordinal < meshes
                                                   ? NodeFadeInfinite
                                                   : tf2_visibility::prop_fade(props.instances[ordinal - meshes],
                                                                               tf2_visibility::prop_fade_floor())});
                extend(all, b.minimum);
                extend(all, b.maximum);
            }
            if (c)
                sky_count = n;
            offset += n;
        }
        need(offset == count && sky_count > 0 &&
                 std::none_of(order.begin(), order.end(), [&](auto n) { return n == count; }),
             "Projected-sky cells omit objects or sky is empty");
        // The trees are a function of the cell boxes and their references: rebuild and compare every node. The map does
        // not hold the model fade distances, so the fades are compared with the least ones the engine can give.
        if (!encode_cell_visibility(std::move(trees), expected.lumps, error))
            throw std::runtime_error(error);
        for (auto id : {0x25u, 0x77u, 0x78u, 0x79u})
            need(expected.lumps[id].bytes == image.lumps[id].bytes, "Projected-sky visibility tree mismatch");
        if (!validate_visibility_fades(image.lumps, expected.lumps, error))
            throw std::runtime_error(error);
        // Restore canonical one-cell spatial representation, retaining every render,
        // collision, baking, material and entity stream for its existing validators.
        Container normalized = image;
        normalized.lumps[1] = {};
        for (unsigned i = 0x6c; i <= 0x74; ++i)
            normalized.lumps[i] = {};
        for (auto id : {0x25u, 0x27u, 0x6au, 0x6bu, 0x77u, 0x78u, 0x79u})
            normalized.lumps[id] = {};
        if (count > HierarchyFieldWidths::leaf_objects)
        {
            // Too many objects for one leaf: the one-cell form is the hierarchy.
            GeometryInfo world_meshes;
            world_meshes.world_bounds = all;
            world_meshes.meshes.resize(image.lumps[0x50].bytes.size() / 28);
            std::vector<VisibilityObjectBounds> single_props;
            for (std::size_t n = 0; n < count; ++n)
            {
                // The one-cell form takes ordered boxes only.
                const auto row = bounds(object_bounds, order[n] * 32);
                CompileBounds b{row.minimum, row.minimum};
                extend(b, row.maximum);
                if (n < meshes)
                {
                    world_meshes.meshes[n].bounds = b;
                    world_meshes.meshes[n].triangle_count = 1;
                }
                else
                    single_props.push_back({get(refs, order[n] * 4), b});
            }
            HierarchicalVisibilityOptions options;
            options.render_boundaries = std::array<std::uint32_t, 3>{opaque, overlay_end, meshes};
            if (!emit_hierarchical_single_cell_world(world_meshes, single_props, normalized, error, options))
                throw std::runtime_error(error);
            normalized.lumps[0x7b] = image.lumps[0x7b];
        }
        else
        {
            std::vector<CellVisibilityRoot> single(1);
            single[0].bounds = all;
            for (auto i : order)
                single[0].references.push_back({get(refs, i * 4), bounds(object_bounds, i * 32), NodeFadeInfinite});
            if (!encode_cell_visibility(std::move(single), normalized.lumps, error))
                throw std::runtime_error(error);
            Bytes single_nodes, single_cells;
            word(single_nodes, 0xffffffff);
            word(single_nodes, 0);
            half(single_cells, 0);
            half(single_cells, 0);
            half(single_cells, 1);
            half(single_cells, 65535);
            normalized.lumps[0x6a] = {std::move(single_nodes), 0, 0};
            normalized.lumps[0x6b] = {std::move(single_cells), 0, 0};
        }
        return validate_authored_candidate(normalized, error);
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
