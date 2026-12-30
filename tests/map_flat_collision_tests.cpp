// Original regression checks for collision-only exact flat-region coalescing.
// No engine routines or external compiler implementation are reproduced here.
#include "modules/ReBuild/map_flat_collision.hpp"
#include "formats/map_bsp.hpp"
#include "modules/ReBuild/map_tool_contents.hpp"
#include "modules/ReBuild/map_water_candidate_validate.hpp"
#include "modules/ReBuild/map_world_collision_packet.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace rsr::map
{
namespace
{
void require_flat(bool condition, const char *why)
{
    if (!condition)
        throw std::runtime_error(why);
}
bool same(Vec3 a, Vec3 b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}
bool same(const CompileVertex &a, const CompileVertex &b)
{
    return same(a.position, b.position) && same(a.normal, b.normal) && a.uv == b.uv;
}
bool same(const CompileTriangle &a, const CompileTriangle &b)
{
    if (a.material != b.material || a.object != b.object || a.terrain != b.terrain ||
        a.surface_flags != b.surface_flags || a.has_surface_flags != b.has_surface_flags ||
        a.preview_light != b.preview_light || a.nearest_light != b.nearest_light)
        return false;
    for (unsigned i = 0; i < 3; ++i)
        if (!same(a.vertices[i], b.vertices[i]))
            return false;
    return true;
}
bool same(const std::vector<CompileTriangle> &a, const std::vector<CompileTriangle> &b)
{
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (!same(a[i], b[i]))
            return false;
    return true;
}
double twice_xy_area(const CompileTriangle &triangle)
{
    const auto a = triangle.vertices[0].position, b = triangle.vertices[1].position, c = triangle.vertices[2].position;
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}
CompileResult flat_scene(std::uint32_t cells = 4, bool post = false)
{
    Editor editor;
    std::string error;
    auto terrain = make_flat_terrain_grid(cells, cells, 32, "terrain/flat-test");
    for (auto &vertex : terrain.vertices)
    {
        vertex.position.x -= double(cells) * 16;
        vertex.position.y -= double(cells) * 16;
    }
    require_flat(editor.add_terrain(terrain, error) != 0, error.c_str());
    if (post)
        require_flat(editor.add_box({-16, -16, 0}, {16, 16, 160}, "terrain/post-test") != 0,
                     "Flat collision post creation failed");
    CompileOptions options;
    options.plan_lightmap_charts = false;
    auto scene = compile_scene(editor.document(), options);
    require_flat(scene.success, "Flat collision fixture compile failed");
    return scene;
}
void fallback_unchanged(const CompileResult &scene, const char *why)
{
    FlatCollisionPlan plan;
    std::string error;
    require_flat(plan_flat_terrain_collision(scene, plan, error), error.c_str());
    require_flat(plan.merged_regions == 0 && plan.triangles.size() == scene.world_triangles.size(), why);
    for (std::size_t i = 0; i < plan.triangles.size(); ++i)
        require_flat(plan.triangles[i] == &scene.world_triangles[i],
                     "Fallback changed source triangle ownership or order");
}
std::uint16_t read16(const std::vector<std::uint8_t> &b, std::size_t at)
{
    require_flat(at + 2 <= b.size(), "Flat collision uint16 decode bounds");
    return std::uint16_t(b[at]) | (std::uint16_t(b[at + 1]) << 8);
}
std::uint32_t read32(const std::vector<std::uint8_t> &b, std::size_t at)
{
    return std::uint32_t(read16(b, at)) | (std::uint32_t(read16(b, at + 2)) << 16);
}
Vec3 read_position(const std::vector<std::uint8_t> &b, std::size_t at)
{
    return {std::bit_cast<float>(read32(b, at)), std::bit_cast<float>(read32(b, at + 4)),
            std::bit_cast<float>(read32(b, at + 8))};
}
void write32(std::vector<std::uint8_t> &b, std::size_t at, std::uint32_t value)
{
    require_flat(at + 4 <= b.size(), "Flat collision uint32 mutation bounds");
    for (unsigned i = 0; i < 4; ++i)
        b[at + i] = static_cast<std::uint8_t>(value >> (i * 8));
}
}

namespace
{
void candidate_entities(bsp::Container &image, std::string &error)
{
    Editor editor;
    std::vector<bsp::EntitySidecar> sidecars;
    if (!bsp::emit_entities(editor.document(), image, sidecars, error))
        throw std::runtime_error(error);
}
}
void test_map_flat_collision()
{
    std::string error;
    auto scene = flat_scene(64, true);
    auto original = scene.world_triangles;
    FlatCollisionPlan plan;
    require_flat(plan_flat_terrain_collision(scene, plan, error), error.c_str());
    require_flat(original.size() == 8204 && plan.merged_regions == 1 && plan.triangles.size() == 14 &&
                     plan.collision_triangles == 14,
                 "64x64 floor was not reduced to two collision triangles beside twelve post triangles");
    require_flat(same(original, scene.world_triangles),
                 "Collision simplification changed render geometry or vertex attributes");
    double source_area = 0, collision_area = 0;
    std::size_t posts = 0, terrain_triangles = 0;
    for (const auto &triangle : original)
        if (triangle.terrain)
            source_area += twice_xy_area(triangle);
    for (const auto *triangle : plan.triangles)
    {
        if (!triangle->terrain)
        {
            ++posts;
            require_flat(std::any_of(original.begin(), original.end(),
                                     [&](const auto &source) { return same(source, *triangle); }),
                         "Collision simplification changed a post triangle");
            continue;
        }
        ++terrain_triangles;
        require_flat(twice_xy_area(*triangle) > 0, "Merged floor collision winding reversed");
        collision_area += twice_xy_area(*triangle);
        for (const auto &corner : triangle->vertices)
            require_flat(std::any_of(original.begin(), original.end(),
                                     [&](const auto &source) {
                                         if (source.object != triangle->object || source.material != triangle->material)
                                             return false;
                                         return std::any_of(source.vertices.begin(), source.vertices.end(),
                                                            [&](const auto &vertex) { return same(corner, vertex); });
                                     }),
                         "Merged collision corner lost its source material, normal or UV attributes");
    }
    require_flat(posts == 12 && terrain_triangles == 2 && source_area == collision_area &&
                     collision_area == 2. * 2048 * 2048,
                 "Collision simplification changed exact planar area or post coverage");
    // Owned-pair pointers must remain valid after moving a plan and destroying
    // its previous container; source references still borrow the live scene.
    FlatCollisionPlan moved;
    {
        FlatCollisionPlan temporary;
        require_flat(plan_flat_terrain_collision(scene, temporary, error), error.c_str());
        moved = std::move(temporary);
    }
    require_flat(moved.triangles.size() == 14 && moved.merged.size() == 1,
                 "Moved flat collision plan lost its owned pair");
    std::size_t owned = 0;
    for (const auto *triangle : moved.triangles)
        for (const auto &pair : moved.merged)
            for (const auto &member : pair)
                if (triangle == &member)
                {
                    ++owned;
                    require_flat(twice_xy_area(*triangle) > 0,
                                 "Moved owned collision pointer no longer addresses its triangle");
                }
    require_flat(owned == 2, "Moved plan pointers failed to retain their owned collision triangles");
    FlatCollisionPlan moved_again(std::move(moved));
    require_flat(moved_again.triangles.size() == 14 && moved_again.merged.size() == 1,
                 "Move-constructed flat collision plan lost geometry ownership");
    auto invalid = scene;
    invalid.success = false;
    const auto previous = moved_again.triangles;
    require_flat(!plan_flat_terrain_collision(invalid, moved_again, error) && !error.empty() &&
                     moved_again.triangles == previous,
                 "Failed flat collision planning modified the previous output plan");

    // Missing halves, holes and duplicate triangle coverage must not be hidden by
    // an equal total area or an enclosing axis-aligned bounding rectangle.
    auto missing = flat_scene();
    missing.world_triangles.erase(missing.world_triangles.begin() + 10);
    fallback_unchanged(missing, "Missing cell half was incorrectly filled by simplification");
    auto hole = flat_scene();
    hole.world_triangles.erase(hole.world_triangles.begin() + 10, hole.world_triangles.begin() + 12);
    fallback_unchanged(hole, "Interior terrain hole was incorrectly filled by simplification");
    auto duplicate = flat_scene();
    duplicate.world_triangles[11] = duplicate.world_triangles[10];
    fallback_unchanged(duplicate, "Duplicate half-cell hid an equal-area missing half-cell");
    auto extra = flat_scene();
    extra.world_triangles.push_back(extra.world_triangles[0]);
    fallback_unchanged(extra, "Overlapping duplicate triangle was discarded by simplification");
    auto split = flat_scene();
    split.materials.push_back({"terrain/second-test", 256, 256});
    split.world_triangles[0].material = 1;
    fallback_unchanged(split, "Mixed-material terrain group was incorrectly merged");
    auto irregular = flat_scene();
    for (auto &triangle : irregular.world_triangles)
        for (auto &vertex : triangle.vertices)
            if (vertex.position.x == 0)
                vertex.position.x = 8;
    fallback_unchanged(irregular, "Nonuniform grid spacing was incorrectly admitted as a complete regular rectangle");
    auto sculpted = flat_scene();
    for (auto &triangle : sculpted.world_triangles)
        for (auto &vertex : triangle.vertices)
            if (vertex.position.x == 0 && vertex.position.y == 0)
                vertex.position.z = 1;
    fallback_unchanged(sculpted, "Sculpted terrain was flattened by collision simplification");
    auto authored_flags = flat_scene();
    authored_flags.world_triangles[0].has_surface_flags = true;
    authored_flags.world_triangles[0].surface_flags = {1, 0, 0};
    fallback_unchanged(authored_flags, "Distinct authored surface semantics were incorrectly merged");
    auto decals = flat_scene();
    decals.decal_triangles.push_back(decals.world_triangles.front());
    fallback_unchanged(decals, "Decal context was simplified despite overlay serialization limits");
    auto fluids = flat_scene();
    fluids.water_volumes.push_back({100, {{-32, -32, -8}, {32, 32, 0}}, 0});
    fallback_unchanged(fluids, "Fluid context was simplified despite overlay serialization limits");
    auto noncontiguous = flat_scene();
    auto intervening = noncontiguous.world_triangles.front();
    intervening.object += 100;
    intervening.terrain = false;
    noncontiguous.world_triangles.insert(noncontiguous.world_triangles.begin() + 16, intervening);
    fallback_unchanged(noncontiguous, "Separated runs with the same object identity were merged independently");
    auto down = flat_scene();
    for (auto &triangle : down.world_triangles)
    {
        std::swap(triangle.vertices[1], triangle.vertices[2]);
        for (auto &vertex : triangle.vertices)
            vertex.normal = {0, 0, -1};
    }
    FlatCollisionPlan downward;
    require_flat(plan_flat_terrain_collision(down, downward, error), error.c_str());
    for (const auto *triangle : downward.triangles)
        require_flat(twice_xy_area(*triangle) < 0, "Downward-facing source collision was silently turned upward");
    auto alternate = flat_scene();
    for (std::size_t n = 0; n < alternate.world_triangles.size(); n += 2)
    {
        auto a = alternate.world_triangles[n].vertices[0], b = alternate.world_triangles[n].vertices[1],
             d = alternate.world_triangles[n].vertices[2], c = alternate.world_triangles[n + 1].vertices[2];
        alternate.world_triangles[n].vertices = {a, b, c};
        alternate.world_triangles[n + 1].vertices = {b, d, c};
    }
    FlatCollisionPlan other_diagonal;
    require_flat(plan_flat_terrain_collision(alternate, other_diagonal, error) && other_diagonal.merged_regions == 1 &&
                     other_diagonal.triangles.size() == 2,
                 "Valid complementary alternate cell diagonals were not recognized");
    auto two_objects = flat_scene();
    auto more = two_objects.world_triangles;
    for (auto &triangle : more)
    {
        triangle.object += 100;
        for (auto &vertex : triangle.vertices)
            vertex.position.x += 256;
    }
    two_objects.world_triangles.insert(two_objects.world_triangles.end(), more.begin(), more.end());
    FlatCollisionPlan separate;
    require_flat(plan_flat_terrain_collision(two_objects, separate, error) && separate.merged_regions == 1 &&
                     separate.triangles.size() == 34,
                 "Multiple objects on one exact plane violated the one changed rectangle validation scope");

    auto template_region = flat_scene(2);
    CompileResult many_planes;
    many_planes.success = true;
    many_planes.materials = template_region.materials;
    for (unsigned group = 0; group < 257; ++group)
        for (auto triangle : template_region.world_triangles)
        {
            triangle.object = ObjectId(group) + 1;
            for (auto &vertex : triangle.vertices)
                vertex.position.z = double(group) * 16;
            many_planes.world_triangles.push_back(triangle);
        }
    FlatCollisionPlan capped_regions;
    require_flat(plan_flat_terrain_collision(many_planes, capped_regions, error) &&
                     capped_regions.merged_regions == 257 && capped_regions.triangles.size() == 257 * 2,
                 "Flat collision did not merge every flat region");
    bsp::Container capped_image;
    bsp::GeometryInfo capped_info;
    require_flat(bsp::emit_geometry(many_planes, capped_image, capped_info, error), error.c_str());
    require_flat(bsp::emit_single_cell_world(capped_info, capped_image, error), error.c_str());
    candidate_entities(capped_image, error);
    require_flat(bsp::validate_candidate(capped_image, error),
                 "Producer region cap emitted more residual coverage groups than validator admits");
    // A repeated source that is not a complete cell grid must fall back unchanged.
    CompileResult oversized;
    oversized.success = true;
    oversized.materials = {{"terrain/capped-test", 256, 256}};
    auto sample = flat_scene(1).world_triangles.front();
    oversized.world_triangles.assign(131073, sample);
    fallback_unchanged(oversized, "Oversized flat collision candidate did not retain unchanged fallback geometry");

    // Read actual emitted BSP data independently. Rendering keeps every source
    // triangle, while collision alone changes density and retains all features.
    bsp::Container image;
    bsp::GeometryInfo info;
    require_flat(bsp::emit_geometry(scene, image, info, error), error.c_str());
    require_flat(info.render_vertices == original.size() * 3 && info.collision_vertices == 14 * 3 + 1,
                 "BSP changed render density or failed to reduce collision density");
    const auto &positions = image.lumps[3].bytes;
    const auto &render = image.lumps[0x47].bytes;
    const auto order = bsp::render_triangle_order(scene);
    require_flat(order.size() == original.size(), "BSP render order lost source triangles");
    for (std::size_t i = 0; i < original.size(); ++i)
        for (unsigned j = 0; j < 3; ++j)
        {
            const auto &v = original[order[i]].vertices[j];
            const auto index = i * 3 + j;
            const auto p = read_position(positions, index * 12);
            require_flat(p.x == double(float(v.position.x)) && p.y == double(float(v.position.y)) &&
                             p.z == double(float(v.position.z)),
                         "BSP render positions changed during collision coalescing");
            require_flat(std::bit_cast<float>(read32(render, index * 20 + 8)) == float(v.uv[0]) &&
                             std::bit_cast<float>(read32(render, index * 20 + 12)) == float(v.uv[1]),
                         "BSP render UVs changed during collision coalescing");
        }
    const auto &nodes = image.lumps[0x12].bytes;
    const auto &leaves = image.lumps[0x13].bytes;
    const auto base = read32(image.lumps[14].bytes, 40);
    std::size_t emitted_triangles = 0, mutate_at = 0;
    for (std::size_t at = 0; at < nodes.size(); at += 64)
    {
        std::array<std::uint32_t, 4> metadata = {read32(nodes, at + 48), read32(nodes, at + 52), read32(nodes, at + 56),
                                                 read32(nodes, at + 60)};
        std::array<unsigned, 4> kinds = {metadata[2] & 15, (metadata[2] >> 4) & 15, metadata[3] & 15,
                                         (metadata[3] >> 4) & 15};
        for (unsigned child = 0; child < 4; ++child)
        {
            if (kinds[child] != 4)
                continue;
            const auto start = std::size_t(metadata[child] >> 8) * 4;
            auto header = read32(leaves, start), running = (header >> 16) << 10;
            for (unsigned n = 0; n < ((header >> 12) & 15) + 1; ++n)
            {
                const auto word = read32(leaves, start + 4 + n * 4);
                require_flat(word >> 29 == 7, "Simplified collision dropped edge or vertex contact features");
                running += word & 2047;
                std::array<std::uint32_t, 3> ids = {running, running + 1 + ((word >> 11) & 511),
                                                    running + 1 + ((word >> 20) & 511)};
                auto a = read_position(positions, std::size_t(base + ids[0]) * 12),
                     b = read_position(positions, std::size_t(base + ids[1]) * 12),
                     c = read_position(positions, std::size_t(base + ids[2]) * 12);
                if (a.z == 0 && b.z == 0 && c.z == 0 && cross(b - a, c - a).z > 0)
                    mutate_at = std::size_t(base + ids[0]) * 12;
                ++emitted_triangles;
            }
        }
    }
    require_flat(emitted_triangles == 14 && mutate_at > 0,
                 "Independent BSP decoder did not find the simplified floor plus post");
    require_flat(bsp::emit_single_cell_world(info, image, error), error.c_str());
    candidate_entities(image, error);
    require_flat(bsp::validate_candidate(image, error), error.c_str());
    auto bad_render = image;
    const auto floor_slot = std::size_t(
        std::find_if(order.begin(), order.end(), [&](std::size_t t) { return original[t].terrain; }) - order.begin());
    // Padding of odd meshes sits between the drawn triangles of the index lump, so go through the mesh.
    std::size_t first_floor = 0, drawn_before = 0;
    for (const auto &mesh : info.meshes)
    {
        if (floor_slot < drawn_before + mesh.triangle_count)
        {
            first_floor = mesh.first_triangle + (floor_slot - drawn_before);
            break;
        }
        drawn_before += mesh.triangle_count;
    }
    for (unsigned byte = 0; byte < 6; ++byte)
        bad_render.lumps[0x4f].bytes[(first_floor + 1) * 6 + byte] =
            bad_render.lumps[0x4f].bytes[first_floor * 6 + byte];
    require_flat(!bsp::validate_candidate(bad_render, error),
                 "Validator accepted duplicated render coverage with a missing half-cell");
    auto bad_collision = image;
    const auto old = std::bit_cast<float>(read32(bad_collision.lumps[3].bytes, mutate_at));
    write32(bad_collision.lumps[3].bytes, mutate_at, std::bit_cast<std::uint32_t>(old + 32));
    require_flat(!bsp::validate_candidate(bad_collision, error),
                 "Validator accepted a changed collision footprint under unchanged render geometry");
    auto reversed = image;
    const auto index_at = first_floor * 6;
    for (unsigned byte = 0; byte < 2; ++byte)
        std::swap(reversed.lumps[0x4f].bytes[index_at + 2 + byte], reversed.lumps[0x4f].bytes[index_at + 4 + byte]);
    require_flat(!bsp::validate_candidate(reversed, error),
                 "Validator accepted a reversed render triangle beneath unchanged simplified collision");
    auto wrong_material = image;
    std::size_t floor_mesh = 0;
    while (floor_mesh < info.meshes.size() &&
           !(info.meshes[floor_mesh].first_triangle <= first_floor &&
             first_floor < info.meshes[floor_mesh].first_triangle + info.meshes[floor_mesh].triangle_count))
        ++floor_mesh;
    require_flat(floor_mesh < info.meshes.size(), "Material mutation could not locate the floor render mesh");
    const auto sort_at = std::size_t(read16(image.lumps[0x50].bytes, floor_mesh * 28 + 22)) * 12;
    const auto other_material = std::uint16_t((read16(image.lumps[0x52].bytes, sort_at) + 1) % scene.materials.size());
    wrong_material.lumps[0x52].bytes[sort_at] = static_cast<std::uint8_t>(other_material);
    wrong_material.lumps[0x52].bytes[sort_at + 1] = static_cast<std::uint8_t>(other_material >> 8);
    require_flat(!bsp::validate_candidate(wrong_material, error),
                 "Validator accepted changed render material routing over unchanged collision");

    // The game stops when a shot ends outside its coordinate range, so a playable world is closed on every side: a ray
    // from anywhere inside meets the sky surface before the limit, also in a map that has no sky brush of its own.
    namespace collision = bsp::collision;
    const auto &shell = world_shell();
    require_flat(!shell.material.empty(), "The tool surface profile has no world_shell");
    bsp::Container closed;
    bsp::GeometryInfo closed_info;
    bsp::GeometryOptions closing;
    closing.close_world = true;
    require_flat(bsp::emit_geometry(scene, closed, closed_info, error, closing), error.c_str());
    require_flat(closed_info.render_vertices == info.render_vertices && closed_info.meshes.size() == info.meshes.size(),
                 "Closing the world changed what is drawn");
    collision::Tree tree;
    require_flat(collision::model_tree(bsp::collision_lumps(closed), 0, tree, error), error.c_str());
    std::vector<std::array<Vec3, 3>> sky;
    std::size_t others = 0;
    require_flat(collision::read_triangles(
                     tree,
                     [&](const collision::Triangle &found) {
                         const auto row = collision::surface_property(tree, found.surface_property);
                         if (!row || row->flags != shell.surface_flags || row->id != shell.surface_id)
                         {
                             ++others;
                             return;
                         }
                         require_flat(collision::contents_mask(tree, found.contents_mask) == shell.contents &&
                                          collision::surface_name(tree, *row) == "TOOLS\\TOOLSSKYBOX",
                                      "The closing surface is not the game's sky surface");
                         std::array<Vec3, 3> corners;
                         for (unsigned i = 0; i < 3; ++i)
                             corners[i] = {found.points[i][0], found.points[i][1], found.points[i][2]};
                         sky.push_back(corners);
                     },
                     error),
                 error.c_str());
    require_flat(others == 14 && sky.size() == 12, "Closing the world changed its other collision");
    for (const Vec3 start : {Vec3{0, 0, 64}, Vec3{-10070.77, -433.48, 53256.04}, Vec3{60000, -60000, -60000}})
        for (int pitch = -90; pitch <= 90; pitch += 15)
            for (int yaw = 0; yaw < 360; yaw += 15)
            {
                const double p = pitch * 3.14159265358979 / 180, y = yaw * 3.14159265358979 / 180;
                const Vec3 way{std::cos(p) * std::cos(y), std::cos(p) * std::sin(y), std::sin(p)};
                bool stopped = false;
                for (const auto &[a, b, c] : sky)
                {
                    const auto across = cross(b - a, c - a);
                    const double along = dot(way, across);
                    if (std::abs(along) < 1e-3)
                        continue;
                    const double distance = dot(a - start, across) / along;
                    const auto hit = start + way * distance;
                    const double slack = -1e-6 * dot(across, across);
                    if (distance <= 0 || dot(cross(b - a, hit - a), across) < slack ||
                        dot(cross(c - b, hit - b), across) < slack || dot(cross(a - c, hit - c), across) < slack)
                        continue;
                    stopped = std::max({std::abs(hit.x), std::abs(hit.y), std::abs(hit.z)}) < shell.coordinate_limit;
                    if (stopped)
                        break;
                }
                require_flat(stopped, "A shot can leave a compiled world");
            }
    require_flat(bsp::emit_single_cell_world(closed_info, closed, error), error.c_str());
    candidate_entities(closed, error);
    require_flat(bsp::validate_candidate(closed, error), error.c_str());
    // The sky surface has no render twin; the check of all other collision against the drawn geometry stays on.
    auto closed_and_bad = closed;
    const auto shifted = std::bit_cast<float>(read32(closed_and_bad.lumps[3].bytes, mutate_at));
    write32(closed_and_bad.lumps[3].bytes, mutate_at, std::bit_cast<std::uint32_t>(shifted + 32));
    require_flat(!bsp::validate_candidate(closed_and_bad, error),
                 "Closing the world turned off the check of collision against the drawn geometry");
}
}
