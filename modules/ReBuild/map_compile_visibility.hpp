#pragma once
#include "formats/map_static_props.hpp"
#include <memory>
#include "map_portal_load.hpp"
#include <bit>
#include <map>
#include <set>

namespace rsr::map::bsp::compile_visibility
{
inline void check(bool ok, const char *why)
{
    if (!ok)
        throw std::runtime_error(why);
}

// englishclient_mp_rr_canyonlands_mu2.bsp.pak000_dir.vpk lists
// 0075/0076 unpacked sizes 29040/27420. Triangle lists and winding
// follow RUT map_bsp_geometry.cpp. Native bias/culling remain unverified.
inline void validate_occluders(const Lump &vertices, const Lump &indices)
{
    if (vertices.bytes.empty() && indices.bytes.empty())
        return;
    check(!vertices.version && !indices.version && !vertices.four_cc && !indices.four_cc && !vertices.bytes.empty() &&
              vertices.bytes.size() <= 65536 * 12 && vertices.bytes.size() % 12 == 0 && !indices.bytes.empty() &&
              indices.bytes.size() % 6 == 0,
          "Invalid authored occluder buffers");
    portal::Rows<portal::Point> points(vertices.bytes);
    portal::Rows<std::uint16_t> refs(indices.bytes);
    for (std::size_t i = 0; i < points.size(); ++i)
    {
        const auto p = points[i];
        check(std::abs(p.x) <= 1e7 && std::abs(p.y) <= 1e7 && std::abs(p.z) <= 1e7, "Invalid occluder vertex");
    }
    for (std::size_t i = 0; i < refs.size(); i += 3)
    {
        check(refs[i] < points.size() && refs[i + 1] < points.size() && refs[i + 2] < points.size(),
              "Occluder vertex index out of bounds");
        const Vec3 a = points[refs[i]], b = points[refs[i + 1]], c = points[refs[i + 2]];
        check(length(cross(b - a, c - a)) >= 1e-8, "Degenerate float32 occluder triangle");
    }
}

inline void emit_occluders(const CompileResult &scene, std::span<const ObjectId> objects, Container &image)
{
    if (objects.empty())
        return;
    check(scene.success && image.version == 47 && image.lumps[0x75].bytes.empty() && image.lumps[0x76].bytes.empty(),
          "Occluders require a fresh S3 world");
    check(objects.size() <= scene.world_triangles.size(), "Occluder selection exceeds the world triangles");
    std::set<ObjectId> selected(objects.begin(), objects.end()), found;
    check(!selected.contains(0) && selected.size() == objects.size(), "Invalid or repeated occluder object");
    Lump vertices, indices;
    std::map<std::array<float, 3>, std::uint16_t> lookup;
    for (const auto &triangle : scene.world_triangles)
    {
        if (!selected.contains(triangle.object))
            continue;
        found.insert(triangle.object);
        for (unsigned j : {0u, 2u, 1u})
        {
            const auto v = triangle.vertices[j].position;
            check(std::abs(v.x) <= 1e7 && std::abs(v.y) <= 1e7 && std::abs(v.z) <= 1e7, "Invalid occluder coordinates");
            const std::array<float, 3> point{float(v.x), float(v.y), float(v.z)};
            auto [it, added] = lookup.try_emplace(point, std::uint16_t(lookup.size()));
            if (added)
            {
                check(lookup.size() <= 65536, "Occluder vertex index exceeds 16 bits");
                for (float value : point)
                {
                    auto bits = std::bit_cast<std::uint32_t>(value);
                    for (unsigned k = 0; k < 32; k += 8)
                        vertices.bytes.push_back(std::uint8_t(bits >> k));
                }
            }
            indices.bytes.push_back(std::uint8_t(it->second));
            indices.bytes.push_back(std::uint8_t(it->second >> 8));
        }
    }
    check(found == selected, "Occluder selection contains an object without world triangles");
    validate_occluders(vertices, indices);
    image.lumps[0x75] = std::move(vertices);
    image.lumps[0x76] = std::move(indices);
}

// S3 rules. Both authored writers use
// encode_portal_graph (map_water_spatial.cpp): lump 0x71 holds the edge that arrives at the corner and that edge may
// be longer than the side, so its membership is tested through the vertex rows of lump 0x6F.
inline void check_portals(const Container &image)
{
    using namespace portal;
    Rows<CellRow> cells(image.lumps[0x6b].bytes);
    Rows<DoorRow> doors(image.lumps[0x6c].bytes);
    Rows<portal::Face> planes(image.lumps[1].bytes);
    Rows<Point> points(image.lumps[0x6d].bytes);
    Rows<std::array<H, 2>> edges(image.lumps[0x6e].bytes);
    Rows<std::array<H, 8>> incident(image.lumps[0x6f].bytes);
    Rows<H> refs(image.lumps[0x70].bytes), edge_refs(image.lumps[0x71].bytes);
    Rows<std::array<H, 8>> cross_edges(image.lumps[0x72].bytes), cross_points(image.lumps[0x73].bytes);
    Rows<std::array<U, 2>> cross_ranges(image.lumps[0x74].bytes);
    check(cells.size() && incident.size() == points.size() && refs.size() == edge_refs.size() &&
              cross_edges.size() == cross_points.size() && cross_ranges.size() == edges.size(),
          "Mismatched authored portal tables");
    constexpr H empty_lane = 65535;
    auto meets = [&](H vertex, unsigned edge) {
        const auto list = incident[vertex];
        return std::find(list.begin(), list.end(), edge) != list.end();
    };
    // Owner, target, side and shared polygon of every two-way row.
    std::set<std::tuple<std::size_t, std::size_t, unsigned, unsigned, unsigned, U>> two_way;
    std::size_t cursor = 0;
    for (std::size_t i = 0; i < cells.size(); ++i)
    {
        const auto cell = cells[i];
        check(cell.first == cursor && cursor + cell.count <= doors.size(), "Invalid cell portal range");
        for (unsigned j = 0; j < cell.count; ++j)
        {
            const auto door = doors[cursor++];
            check(door.count >= 3 && std::size_t(door.first) + door.count <= refs.size() &&
                      door.reverse <= 1 && door.plane < planes.size() &&
                      door.type <= 3 &&
                      (door.type == 1 ? door.to == cells.size() + 1 : door.to < cells.size() && door.to != i),
                  "Invalid authored portal target or polygon");
            if (!door.type)
                check(two_way.emplace(i, door.to, door.reverse, door.first, door.count, door.plane).second,
                      "Repeated portal row");
            const auto plane = planes[door.plane];
            Vec3 area{};
            for (unsigned k = 0; k < door.count; ++k)
            {
                const auto a = refs[door.first + (k + door.count - 1) % door.count], b = refs[door.first + k];
                const auto ref = edge_refs[door.first + k];
                const unsigned edge = ref >> 1;
                check(a && b && a < points.size() && b < points.size() && a != b && edge < edges.size(),
                      "Invalid portal corner index");
                check(meets(a, edge) && meets(b, edge), "Portal edge does not arrive at its corner");
                const auto pair = edges[edge];
                const Vec3 from = points[a], to = points[b], start = points[pair[0]], end = points[pair[1]];
                const auto along = dot(to - from, end - start);
                check(ref & 1 ? along < 0 : along > 0, "Portal edge direction differs from the corner order");
                const Vec3 origin = points[refs[door.first]];
                area = area + cross(from - origin, to - origin);
                check(std::abs(dot(to, plane.normal) - plane.distance) <= .125, "Portal corner outside its plane");
            }
            check(dot(area, plane.normal) > 0, "Portal corners must run counterclockwise about the plane normal");
        }
    }
    for (const auto &[owner, target, side, first, count, plane] : two_way)
        check(two_way.contains({target, owner, side ^ 1, first, count, plane}),
              "Two-way portal lacks its opposite row over the same polygon");
    for (std::size_t edge = 0; edge < edges.size(); ++edge)
    {
        const auto range = cross_ranges[edge];
        check(range[1] && range[0] <= cross_edges.size() && range[1] <= cross_edges.size() - range[0],
              "Invalid portal edge intersection range");
        for (std::size_t row = range[0]; row < std::size_t(range[0]) + range[1]; ++row)
        {
            const auto others = cross_edges[row], shared = cross_points[row];
            for (unsigned lane = 0; lane < 8; ++lane)
                check(others[lane] == empty_lane
                          ? shared[lane] == empty_lane
                          : others[lane] < edges.size() && others[lane] != edge && shared[lane] < points.size() &&
                                meets(shared[lane], unsigned(edge)) && meets(shared[lane], others[lane]),
                      "Portal edge intersection is not a shared vertex");
        }
    }
    check(cursor == doors.size(), "Orphaned portal rows");
}

// Run after profile validation. Resolve IDs through LevelInfo, never by
// reference order (hierarchies permute rows and water cells repeat meshes).
inline void check_bounds(const Container &image, const GeometryInfo &geometry,
                         std::span<const StaticPropModelBounds> models)
{
    using namespace portal;
    Rows<U> level(image.lumps[0x7b].bytes), ids(image.lumps[0x78].bytes);
    Rows<Box> nodes(image.lumps[0x77].bytes), boxes(image.lumps[0x79].bytes);
    Rows<std::array<float, 8>> meshes(image.lumps[0x51].bytes);
    check(level.size() == 9 && level[2] <= geometry.meshes.size() && level[2] <= meshes.size() &&
              level[2] <= level[3] && ids.size() == boxes.size(),
          "Inconsistent visibility ranges");
    StaticPropDictionary props;
    std::string error;
    if (!validate_static_prop_dictionary(image.lumps[0x23].bytes, props, error))
        throw std::runtime_error(error);
    check(props.instances.size() == level[4], "Visibility count differs from sprp");
    std::map<std::string, const StaticPropModelBounds *> providers;
    for (const auto &model : models)
        providers.emplace(model.model, &model);
    std::vector<CompileBounds> expected(props.instances.size());
    for (std::size_t i = 0; i < expected.size(); ++i)
    {
        const auto &prop = props.instances[i];
        const auto found = providers.find(prop.model);
        // A prop without readable model bounds is referenced as a point at its origin (the emitters' fallback,
        // reported per entity by resolve_static_prop_providers).
        if (found == providers.end() || !static_prop_transformed_bounds(prop, *found->second, expected[i], error))
        {
            expected[i] = {prop.origin, prop.origin};
            continue;
        }
        check(prop.skin < found->second->skins, "Serialized prop skin exceeds its model's skin count");
    }
    for (std::size_t i = 0; i < level[2]; ++i)
    {
        const auto m = meshes[i];
        const Vec3 center{m[0], m[1], m[2]}, extent{m[4], m[5], m[6]};
        const auto lo = center - extent, hi = center + extent;
        const auto &b = geometry.meshes[i].bounds;
        check(lo.x <= b.minimum.x && lo.y <= b.minimum.y && lo.z <= b.minimum.z && hi.x >= b.maximum.x &&
                  hi.y >= b.maximum.y && hi.z >= b.maximum.z,
              "Mesh center and extents shrink compiled bounds");
    }
    // A cell references the part of an object that lies in it; the parts together must cover the whole object.
    std::vector<Box> covered(level[2] + expected.size());
    std::vector<bool> referenced(covered.size());
    for (std::size_t i = 0; i < nodes.size(); ++i)
    {
        const auto node = nodes[i];
        for (U j = 0; j < (node.objects & 255); ++j)
        {
            const auto ref = ((node.objects >> 8) & 0x3fffff) + j;
            const auto box = boxes[ref];
            const auto id = ids[ref];
            // The part of an object clipped to its cell may be inverted, so each side is tested against its own limit.
            for (unsigned axis = 0; axis < 3; ++axis)
                check(box.lo[axis] >= node.lo[axis] && box.hi[axis] <= node.hi[axis],
                      "Reference escapes its cell AABB");
            const bool mesh = id < level[2];
            check(mesh || (id >= level[3] && id - level[3] < expected.size()), "Unknown visibility object");
            const auto object = mesh ? std::size_t(id) : level[2] + std::size_t(id - level[3]);
            auto &whole = covered[object];
            if (!referenced[object])
                whole = box;
            for (unsigned axis = 0; axis < 3; ++axis)
            {
                whole.lo[axis] = std::min(whole.lo[axis], box.lo[axis]);
                whole.hi[axis] = std::max(whole.hi[axis], box.hi[axis]);
            }
            referenced[object] = true;
        }
    }
    for (std::size_t i = 0; i < covered.size(); ++i)
    {
        const auto &b = i < level[2] ? geometry.meshes[i].bounds : expected[i - level[2]];
        check(referenced[i] || i < level[2], "Missing sprp visibility reference");
        check(!referenced[i] || (covered[i].contains(b.minimum) && covered[i].contains(b.maximum)),
              "Visibility references shrink compiled mesh or serialized sprp bounds");
    }
}
}
