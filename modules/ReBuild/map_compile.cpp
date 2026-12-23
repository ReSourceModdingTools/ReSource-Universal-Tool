// SPDX-License-Identifier: MIT
#include "modules/ReBuild/map_skybox.hpp"
#include "modules/ReBuild/map_face_smoothing.hpp"
#include "foundation/map_material_binding.hpp"
#include "formats/map_material_audit.hpp"
#include "formats/map_compile.hpp"
#include "modules/ReBuild/map_lightmap_format.hpp"
#include "formats/map_terrain_paint.hpp"
#include "formats/map_terrain_cover.hpp"
#include "modules/ReBuild/map_terrain_blend.hpp"
#include "modules/ReBuild/map_tool_contents.hpp"
#include "map_compile_sun.hpp"
#include "rb_compile_lumps_s3.hpp"
#include "modules/ReBuild/map_water_document.hpp"
#include "modules/ReBuild/map_compiler/original_helpers/collision_hull_tree.h"
#include "modules/ReBuild/map_compiler/original_helpers/apex_lighting_patch.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <limits>
#include <rapidjson/document.h>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace rsr::map
{
namespace
{
bool finite(Vec3 p)
{
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) && std::abs(p.x) <= 1e7 &&
           std::abs(p.y) <= 1e7 && std::abs(p.z) <= 1e7;
}
// Footsteps come from what a player stands on, so a clip laid over drawn geometry, such as a ramp over stairs, takes the
// surface type of the highest drawn surface inside it below the middle of its upper faces.
void cover_surfaces(CompileResult &r, const std::vector<std::size_t> &volumes)
{
    struct Probe
    {
        Vec3 at;
        std::size_t volume;
        double height;
        std::optional<std::uint8_t> surface;
    };
    std::vector<Probe> probes;
    for (const auto index : volumes)
    {
        const auto &volume = r.clip_volumes[index];
        for (std::size_t i = 0; i < volume.triangle_count; ++i)
        {
            const auto &v = r.clip_triangles[volume.first_triangle + i].vertices;
            if (v[0].normal.z > 1e-6)
                probes.push_back({(v[0].position + v[1].position + v[2].position) * (1. / 3), index,
                                  volume.bounds.minimum.z, {}});
        }
    }
    if (probes.empty())
        return;
    std::sort(probes.begin(), probes.end(), [](const Probe &a, const Probe &b) { return a.at.x < b.at.x; });
    for (const auto &t : r.world_triangles)
    {
        if (!r.materials[t.material].drawn)
            continue;
        const auto &a = t.vertices[0].position, &b = t.vertices[1].position, &c = t.vertices[2].position;
        const double area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        if (!(area > 0)) // faces up only
            continue;
        const double low = std::min({a.x, b.x, c.x}), high = std::max({a.x, b.x, c.x});
        for (auto p = std::partition_point(probes.begin(), probes.end(), [&](const Probe &q) { return q.at.x < low; });
             p != probes.end() && p->at.x <= high; ++p)
        {
            const double v = ((p->at.x - a.x) * (c.y - a.y) - (p->at.y - a.y) * (c.x - a.x)) / area,
                         w = ((b.x - a.x) * (p->at.y - a.y) - (b.y - a.y) * (p->at.x - a.x)) / area;
            if (v < 0 || w < 0 || v + w > 1)
                continue;
            const double z = a.z + v * (b.z - a.z) + w * (c.z - a.z);
            if (z > p->at.z || z < p->height)
                continue;
            p->height = z;
            p->surface = triangle_surface_id(r.materials[t.material], t);
        }
    }
    // 1 type per volume: the one most of its probes found.
    std::map<std::size_t, std::map<std::uint8_t, std::size_t>> votes;
    for (const auto &p : probes)
        if (p.surface)
            ++votes[p.volume][*p.surface];
    for (const auto &[index, counts] : votes)
    {
        const auto most = std::max_element(counts.begin(), counts.end(),
                                           [](const auto &a, const auto &b) { return a.second < b.second; });
        const auto &volume = r.clip_volumes[index];
        for (std::size_t i = 0; i < volume.triangle_count; ++i)
            r.clip_triangles[volume.first_triangle + i].covered_surface_id = most->first;
    }
}
CompileBounds bounds()
{
    double inf = std::numeric_limits<double>::infinity();
    return {{inf, inf, inf}, {-inf, -inf, -inf}};
}
void extend(CompileBounds &b, Vec3 p)
{
    b.minimum = {std::min(b.minimum.x, p.x), std::min(b.minimum.y, p.y), std::min(b.minimum.z, p.z)};
    b.maximum = {std::max(b.maximum.x, p.x), std::max(b.maximum.y, p.y), std::max(b.maximum.z, p.z)};
}
Vec3 point(TerrainPoint p)
{
    return {p.x, p.y, p.z};
}
bool occludes(const CompileTriangle &triangle, Vec3 origin, Vec3 direction, double maximum)
{
    auto a = triangle.vertices[0].position, b = triangle.vertices[1].position, c = triangle.vertices[2].position;
    auto e1 = b - a, e2 = c - a, h = cross(direction, e2);
    double det = dot(e1, h);
    if (std::abs(det) < 1e-10)
        return false;
    double inv = 1 / det;
    auto s = origin - a;
    double u = inv * dot(s, h);
    if (u < 0 || u > 1)
        return false;
    auto q = cross(s, e1);
    double v = inv * dot(direction, q);
    if (v < 0 || u + v > 1)
        return false;
    double t = inv * dot(e2, q);
    return t > 1e-4 && t < maximum - 1e-4;
}
bool blocked(const CompileResult &r, Vec3 origin, Vec3 direction, double distance, std::size_t ignored)
{
    if (r.collision_bvh.empty())
        return false;
    // Called once per candidate light per triangle from the parallel lighting pass: reuse each
    // worker's traversal stack instead of allocating one per ray.
    thread_local std::vector<std::uint32_t> stack;
    stack.assign(1, 0);
    std::array<double, 3> o = {origin.x, origin.y, origin.z}, d = {direction.x, direction.y, direction.z};
    while (!stack.empty())
    {
        auto index = stack.back();
        stack.pop_back();
        auto &node = r.collision_bvh[index];
        std::array<int, 4> type = {node.childType0, node.childType1, node.childType2, node.childType3};
        std::array<std::uint32_t, 4> child = {node.index0, node.index1, node.index2, node.index3};
        for (std::size_t slot = 0; slot < 4; ++slot)
        {
            if (type[slot] == 1)
                continue;
            double near_t = 0, far_t = distance;
            bool hit = true;
            for (std::size_t axis = 0; axis < 3; ++axis)
            {
                double lo = node.bounds[axis * 8 + slot] * r.collision_quantum,
                       hi = node.bounds[axis * 8 + 4 + slot] * r.collision_quantum;
                if (std::abs(d[axis]) < 1e-15)
                {
                    if (o[axis] < lo || o[axis] > hi)
                    {
                        hit = false;
                        break;
                    }
                }
                else
                {
                    double a = (lo - o[axis]) / d[axis], b = (hi - o[axis]) / d[axis];
                    if (a > b)
                        std::swap(a, b);
                    near_t = std::max(near_t, a);
                    far_t = std::min(far_t, b);
                    if (near_t > far_t)
                    {
                        hit = false;
                        break;
                    }
                }
            }
            if (!hit)
                continue;
            if (type[slot] == 0)
                stack.push_back(child[slot]);
            else
            {
                auto &primitive = r.collision_primitives[child[slot]];
                for (std::size_t j = primitive.first_triangle; j < primitive.first_triangle + primitive.triangle_count;
                     ++j)
                    if (j != ignored && occludes(r.world_triangles[j], origin, direction, distance))
                        return true;
            }
        }
    }
    return false;
}
std::array<double, 2> project(Vec3 p, Vec3 normal, const UVProjection &uv, const CompileMaterial &material)
{
    auto texel = brush_texel_uv(p, normal, uv);
    return {texel[0] / material.width, texel[1] / material.height};
}
}
std::vector<const LightMask *> world_light_masks(const CompileResult &scene)
{
    const auto drawn = [&](const CompileTriangle &t) {
        return t.material < scene.materials.size() && scene.materials[t.material].drawn;
    };
    std::vector<const LightMask *> out;
    if (std::none_of(scene.materials.begin(), scene.materials.end(),
                     [](const auto &material) { return material.drawn && material.light_mask; }))
        return out;
    out.resize(scene.world_triangles.size());
    bool any = false;
    for (std::size_t i = 0; i < out.size(); ++i)
        if (const auto &t = scene.world_triangles[i]; drawn(t))
            any |= (out[i] = scene.materials[t.material].light_mask.get()) != nullptr;
    if (!any)
        return {};
    static const LightMask nothing{{{1, 1, {0}}}};
    for (const auto &brush : scene.collision_primitives)
    {
        if (brush.kind != CompileCollision::Kind::ConvexBrush || brush.first_triangle > out.size() ||
            brush.triangle_count > out.size() - brush.first_triangle)
            continue;
        bool see_through = false, solid = false;
        for (std::size_t i = brush.first_triangle; i < brush.first_triangle + brush.triangle_count; ++i)
            if (drawn(scene.world_triangles[i]))
                (out[i] ? see_through : solid) = true;
        if (see_through && !solid)
            for (std::size_t i = brush.first_triangle; i < brush.first_triangle + brush.triangle_count; ++i)
                if (!out[i])
                    out[i] = &nothing;
    }
    return out;
}
std::array<double, 2> brush_texel_uv(Vec3 p, Vec3 normal, const UVProjection &uv)
{
    Vec3 u, v;
    double x = std::abs(normal.x), y = std::abs(normal.y), z = std::abs(normal.z);
    if (z >= x && z >= y)
    {
        u = {1, 0, 0};
        v = {0, -1, 0};
    }
    else if (x >= y)
    {
        u = {0, 1, 0};
        v = {0, 0, -1};
    }
    else
    {
        u = {1, 0, 0};
        v = {0, 0, -1};
    }
    double angle = uv.rotation * 3.14159265358979323846 / 180, c = std::cos(angle), s = std::sin(angle);
    auto ru = u * c - v * s, rv = u * s + v * c;
    return {dot(p, ru) / uv.scale_u + uv.shift_u, dot(p, rv) / uv.scale_v + uv.shift_v};
}
bool load_terrain_blend_provider(const std::filesystem::path &path, CompileTerrainBlendProvider &output,
                                 std::string &error)
{
    error.clear();
    try
    {
        std::ifstream input(path, std::ios::binary);
        if (!input)
            throw std::runtime_error("Cannot open terrain blend provider descriptor");
        std::string text{std::istreambuf_iterator<char>(input), {}};
        rapidjson::Document json;
        json.Parse(text.data(), text.size());
        if (json.HasParseError() || !json.IsObject() || !json.HasMember("schema") || !json["schema"].IsString() ||
            std::string_view(json["schema"].GetString()) != "resource-authored-world-blend-provider-v1" ||
            !json.HasMember("packed") || !json["packed"].IsBool() || !json["packed"].GetBool())
            throw std::runtime_error("Use a packed authored two-layer world provider");
        CompileTerrainBlendProvider result;
        auto string = [&](const char *key) {
            if (!json.HasMember(key) || !json[key].IsString())
                throw std::runtime_error("Missing terrain blend provider field");
            return std::string(json[key].GetString());
        };
        if (!json.HasMember("layers") || !json["layers"].IsArray() || json["layers"].Size() != 2 ||
            !json["layers"][0].IsString() || !json["layers"][1].IsString())
            throw std::runtime_error("Terrain blend provider requires two ordered layer names");
        if (string("weight_channel") != "native32-COLOR.a" || string("geometry_profile") != "s3-native32-world")
            throw std::runtime_error("Terrain blend provider requires the known native32 COLOR alpha route");
        result.layers = {json["layers"][0].GetString(), json["layers"][1].GetString()};
        result.material = string("runtime_material");
        result.package = string("package");
        if (!std::filesystem::is_regular_file(std::filesystem::u8path(result.package)))
            throw std::runtime_error("Packed terrain blend provider is missing");
        if (json.HasMember("object") && json["object"].IsUint64())
            result.object = json["object"].GetUint64();
        output = std::move(result);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool compute_map_preview_lighting_cpu(CompileResult &scene, CompileOptions options, std::string &error)
{
    error.clear();
    try
    {
        options.parallel_memory_budget = map_memory_budget(options.parallel_memory_budget);
        if (options.parallel_memory_budget < map_parallel_min_memory)
            throw std::runtime_error("Parallel lighting scratch budget must be at least 1 MiB");
        struct Output
        {
            std::array<float, 3> color{};
            std::size_t nearest{std::numeric_limits<std::size_t>::max()};
        };
        const auto stage_bytes = scene.world_triangles.size() * sizeof(Output);
        if (stage_bytes > options.parallel_memory_budget / 2)
            throw std::runtime_error("Preview lighting staging exceeds admitted scratch budget");
        std::vector<Output> staged(scene.world_triangles.size());
        for (const auto &light : scene.lights)
            if (!finite(light.position) || !std::isfinite(light.intensity) || light.intensity < 0)
                throw std::runtime_error("Invalid preview light");
        const auto &curve = bsp::s3_lumps::profile();
        ParallelOptions workers;
        workers.workers = options.workers;
        auto remaining_budget = options.parallel_memory_budget - stage_bytes;
        workers.memory_budget_bytes = std::max(map_parallel_min_memory, remaining_budget);
        workers.bytes_per_worker = 1024 * 1024;
        workers.cancel = options.cancel;
        if (remaining_budget < map_parallel_min_memory || workers.bytes_per_worker > workers.memory_budget_bytes)
        {
            workers.workers = 1;
            workers.bytes_per_worker = workers.memory_budget_bytes;
        }
        auto stats = map_parallel_for(scene.world_triangles.size(), workers, [&](std::size_t index) {
            const auto &triangle = scene.world_triangles[index];
            auto &output = staged[index];
            auto normal = normalized(cross(triangle.vertices[1].position - triangle.vertices[0].position,
                                           triangle.vertices[2].position - triangle.vertices[0].position));
            auto center =
                (triangle.vertices[0].position + triangle.vertices[1].position + triangle.vertices[2].position) *
                    (1.0 / 3) +
                normal * .001;
            // Every visible light adds up, as in the bake and in the game.
            std::array<double, 3> sum{};
            double nearest = std::numeric_limits<double>::infinity();
            for (std::size_t light_index = 0; light_index < scene.lights.size(); ++light_index)
            {
                const auto &light = scene.lights[light_index];
                const auto delta = light.position - center;
                const double distance = length(delta);
                if (distance < 1e-8)
                    continue;
                const auto direction = delta * (1 / distance);
                const double cosine = dot(direction, normal);
                if (cosine <= 0)
                    continue;
                const double energy =
                    light.intensity * cosine * worldlights::cone_weight(light.authored, direction) *
                    worldlights::attenuation(light.authored, distance, curve.light_constant, curve.light_quadratic);
                if (energy <= 0 || blocked(scene, center, direction, distance, index))
                    continue;
                for (std::size_t channel = 0; channel < 3; ++channel)
                    sum[channel] += energy * light.color[channel];
                if (distance < nearest)
                {
                    nearest = distance;
                    output.nearest = light_index;
                }
            }
            for (std::size_t channel = 0; channel < 3; ++channel)
                output.color[channel] = static_cast<float>(sum[channel]);
        });
        merge_parallel_stats(scene.parallel, stats);
        if (stats.cancelled || (options.cancel && options.cancel->load(std::memory_order_acquire)))
            throw std::runtime_error("Preview lighting cancelled");
        for (std::size_t index = 0; index < staged.size(); ++index)
        {
            scene.world_triangles[index].nearest_light = staged[index].nearest;
            scene.world_triangles[index].preview_light = staged[index].color;
        }
        return true;
    }
    catch (const std::exception &exception)
    {
        error = exception.what();
        return false;
    }
}
CompileResult compile_scene(const Document &input, CompileOptions options)
{
    CompileResult r;
    r.provenance = {
        "Original RUT compile-scene adapter, collision_hull_tree.h and apex_lighting_patch.h (MIT). See "
        "modules/ReBuild/map_compiler/original_helpers/PROVENANCE.txt for SHA256 hashes.",
        "Intermediate geometry only: no Apex BSP assembly, engine visibility or baked lightmap serialization."};
    ObjectId active = 0;
    auto warn = [&](ObjectId id, std::string text) {
        r.diagnostics.push_back({CompileDiagnostic::Severity::Warning, id, std::move(text)});
    };
    auto note = [&](std::string text) {
        r.notes.push_back(std::move(text));
    };
    auto fail = [&](std::string text) {
        throw std::runtime_error(std::move(text));
    };
    try
    {
        options.parallel_memory_budget = map_memory_budget(options.parallel_memory_budget);
        if (options.parallel_memory_budget < map_parallel_min_memory)
            fail("Parallel compile scratch budget must be at least 1 MiB");
        auto check_cancel = [&]() {
            if (options.cancel && options.cancel->load(std::memory_order_acquire))
                fail("Map compilation cancelled");
        };
        check_cancel();
        if (!input.entities.empty() &&
            input.entities.front().property("_resource_import_profile") == "titanfall2-render-recovery")
            fail(
                "Recovered TF|2 render geometry requires explicit Apex material, entity and collision conversion "
                "before compilation; this import is an editing workspace.");
        if (!input.entities.empty() &&
            input.entities.front().property("_resource_import_profile") == "apex-s3-render-recovery")
            fail(
                "Imported retail Apex Season 3 maps are an editing workspace: compiled-world surfaces, retail "
                "static-prop records and spawn/script entities need an explicit conversion step before recompiling.");
        {
            std::string error;
            active =
                input.projected_sky.objects.empty() ? input.projected_sky.camera : input.projected_sky.objects.front();
            if (!projected_sky_region_compile_readiness(input, error))
                fail(error);
            active = 0;
        }
        WaterDocumentInput water_input;
        const Document *source = &input;
        if (std::any_of(input.entities.begin(), input.entities.end(),
                        [](const Entity &e) { return e.property("classname") == "resource_water_volume"; }))
        {
            std::string error;
            std::vector<std::pair<ObjectId, std::string>> water_warnings;
            if (!collect_water_volumes(input, water_input, error, &water_warnings))
                fail(error);
            for (auto &[id, text] : water_warnings)
                warn(id, std::move(text));
            source = &water_input.solid_document;
            check_cancel();
        }
        const auto &document = *source;
        // No entity-count cap here: the entity lump is text with no count field, and the compiled
        // scene indexes objects by 64-bit ObjectId, never by a narrow entity index.
        if (options.max_collision_primitives > ApexCollision::MaxChildIndex || !options.terrain_batch_triangles)
            fail("Invalid compile allocation limits");
        const std::size_t collision_limit = options.max_collision_primitives
                                                ? options.max_collision_primitives
                                                : std::size_t(ApexCollision::MaxChildIndex);
        if (!std::isfinite(options.luxel_size) || options.luxel_size <= 0 || options.atlas_limit <= 0 ||
            std::size_t(options.atlas_limit) > lightmap_format().max_page_dimension || options.chart_gutter < 0 || options.chart_gutter > options.atlas_limit / 2)
            fail("Invalid lightmap planning options");
        if (document.entities.empty() || document.entities.front().property("classname") != "worldspawn")
            fail("The map has no world object (worldspawn) at the start. Fix: save and reopen the map, or import it again.");
        std::unordered_set<ObjectId> ids;
        auto admit = [&](ObjectId id) {
            active = id;
            if (!id || !ids.insert(id).second)
                fail("Two objects share the same internal number. Fix: save and reopen the map.");
        };
        std::unordered_map<std::string, std::uint32_t> materials;
        std::unordered_map<std::string, CompileMaterial> dimensions;
        for (auto &dim : options.material_dimensions)
        {
            // A size of 0 cannot scale brush UVs: that material keeps the default size used for unknown
            // textures. Any nonzero size fits the textures lump's 32-bit width/height fields.
            if (dim.name.empty() || !dim.width || !dim.height)
            {
                if (!dim.name.empty())
                    warn(0, "Material " + dim.name + " reports a texture size of 0, so its brush faces use the "
                                                     "default 256x256 texture size.");
                continue;
            }
            auto [found, added] = dimensions.emplace(dim.name, dim);
            if (!added && (found->second.width != dim.width || found->second.height != dim.height))
                warn(0, "Material " + dim.name + " reports two texture sizes; the first (" +
                            std::to_string(found->second.width) + "x" + std::to_string(found->second.height) +
                            ") is used.");
        }
        bool default_dimensions = false;
        // Material slots are keyed the way the engine resolves names: case-insensitive, either slash, with or
        // without the textures/ prefix (the BSP name table stores the folded name). Spellings that differ only
        // there are one engine material and share one slot.
        auto material_key = [](std::string name) {
            for (auto &c : name)
                c = c == '\\' ? '/' : (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
            if (name.rfind("textures/", 0) == 0)
                name.erase(0, 9);
            return name;
        };
        // An empty authored name has no engine material; callers drop that surface with a warning naming it.
        constexpr std::uint32_t no_material = (std::numeric_limits<std::uint32_t>::max)();
        // Decal meshes own their material slot, so a material may be on a decal and on a solid surface at once.
        std::unordered_map<std::string, std::uint32_t> decal_materials;
        auto material = [&](const std::string &authored, bool decal = false) -> std::uint32_t {
            if (authored.empty())
                return no_material;
            const auto name = world_material_name(authored);
            auto &table = decal ? decal_materials : materials;
            auto found = table.find(material_key(name));
            if (found != table.end())
                return found->second;
            if (options.max_materials && r.materials.size() >= options.max_materials)
                fail("The map uses more materials than this build allows. Fix: use fewer different materials.");
            auto slot = static_cast<std::uint32_t>(r.materials.size());
            auto dim = dimensions.find(authored);
            r.materials.push_back(dim == dimensions.end() ? CompileMaterial{name, 256, 256} : dim->second);
            r.materials.back().name = name;
            // Editor-only names (unassigned placeholders and tool surfaces) have no game material: texdata and
            // collision only, never a render mesh, as the game's own maps keep TOOLSNODRAW/TOOLSCLIP.
            r.materials.back().drawn = !world_material_editor_only(authored);
            default_dimensions |= dim == dimensions.end() && r.materials.back().drawn;
            table.emplace(material_key(name), slot);
            return slot;
        };
        // Objects already warned about one kind of adjusted or dropped surface (one message per object and kind).
        std::vector<ObjectId> sliver_objects, flag_objects, contents_objects, broken_objects, normal_objects,
            unnamed_objects, alignment_objects, clamped_objects;
        // The engine packs texture coordinates into fixed point when it loads the map and clamps them to this many
        // texture repeats on either side of 0 (r5apex vertex packing).
        constexpr double engine_uv_repeats = 16383;
        auto warn_once = [&](std::vector<ObjectId> &seen, ObjectId id, const char *text) {
            if (std::find(seen.begin(), seen.end(), id) == seen.end())
            {
                seen.push_back(id);
                warn(id, text);
            }
        };
        // Returns false when the triangle was dropped; callers count only kept triangles.
        auto append_to = [&](std::vector<CompileTriangle> &destination, CompileTriangle triangle) {
            if (triangle.material == no_material)
            {
                warn_once(unnamed_objects, triangle.object,
                          "Some surfaces of this object have no material; they were left out. Fix: select them and "
                          "pick a material.");
                return false;
            }
            if (!valid_gameplay_contents(triangle.gameplay_contents))
            {
                // Only the bits the format defines (map_gameplay_contents.hpp) are kept; the rest have no meaning.
                triangle.gameplay_contents =
                    triangle.gameplay_contents & (GameplayContents::NoGrapple | GameplayContents::NoClimb);
                warn_once(contents_objects, triangle.object,
                          "This object uses gameplay surface flags this map format does not have; they were "
                          "ignored. Fix: choose another surface type for it.");
            }
            if (options.max_triangles && r.world_triangles.size() + r.decal_triangles.size() +
                                                 r.clip_triangles.size() >= options.max_triangles)
                fail("The map has more surface triangles than this build allows. Fix: simplify or remove detailed "
                     "shapes or terrain, or raise the limit in the build settings.");
            for (auto &v : triangle.vertices)
                if (!finite(v.position) || !std::isfinite(v.uv[0]) || !std::isfinite(v.uv[1]))
                {
                    // A non-finite position or UV cannot be stored or drawn: leave this triangle out.
                    warn_once(broken_objects, triangle.object,
                              "This object has broken points (not a number); the faces using them were left out. "
                              "Fix: undo the last change to it or rebuild its shape.");
                    return false;
                }
            {
                // A broken vertex normal is rebuilt from the triangle's own face direction, facing the same side
                // as any intact vertex normal of that triangle.
                auto broken = [](Vec3 n) {
                    return !finite(n) || !std::isfinite(length(n)) || length(n) < 1e-12;
                };
                auto face = cross(triangle.vertices[1].position - triangle.vertices[0].position,
                                  triangle.vertices[2].position - triangle.vertices[0].position);
                for (const auto &v : triangle.vertices)
                    if (!broken(v.normal))
                    {
                        if (dot(face, v.normal) < 0)
                            face = Vec3{-face.x, -face.y, -face.z};
                        break;
                    }
                bool rebuilt = false;
                for (auto &v : triangle.vertices)
                    if (broken(v.normal))
                    {
                        v.normal = normalized(face);
                        rebuilt = true;
                    }
                if (rebuilt && finite(normalized(face)))
                    warn_once(normal_objects, triangle.object,
                              "This object has broken surface normals; they were rebuilt from its face directions. "
                              "Fix: recalculate its normals.");
            }
            {
                // The winding decides which side of a triangle is drawn, and the map file needs its normals on that
                // side. Smooth normals can point away from it where a surface folds over itself, or on an imported
                // mesh: such a triangle is lit by its own face direction instead, with nothing for the author to do.
                // Measured on the stored floats.
                auto stored = [](Vec3 p) {
                    return Vec3{static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)};
                };
                const auto &v = triangle.vertices;
                const auto a = stored(v[0].position), b = stored(v[1].position), c = stored(v[2].position);
                const auto drawn = cross(b - a, c - a);
                const auto lit = stored(v[0].normal) + stored(v[1].normal) + stored(v[2].normal);
                if (length(drawn) >= 1e-8 && dot(drawn, lit) <= 0) // smaller faces are left out below
                {
                    for (auto &vertex : triangle.vertices)
                        vertex.normal = normalized(drawn);
                }
            }
            // A sliver face (zero area here or after the map file's float32 rounding) has no visible or
            // collidable surface: drop it with a warning instead of failing the whole build.
            auto float_point = [](Vec3 p) {
                return Vec3{static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)};
            };
            const auto fa = float_point(triangle.vertices[0].position), fb = float_point(triangle.vertices[1].position),
                       fc = float_point(triangle.vertices[2].position);
            if (length(cross(triangle.vertices[1].position - triangle.vertices[0].position,
                             triangle.vertices[2].position - triangle.vertices[0].position)) < 1e-9 ||
                length(cross(fb - fa, fc - fa)) < 1e-8)
            {
                if (std::find(sliver_objects.begin(), sliver_objects.end(), triangle.object) == sliver_objects.end())
                {
                    sliver_objects.push_back(triangle.object);
                    warn(triangle.object, "This object has paper-thin faces with no area; they were left out. Fix: "
                                          "move its points apart or delete the sliver faces.");
                }
                return false;
            }
            if (triangle.has_surface_flags &&
                (triangle.surface_flags[0] || triangle.surface_flags[1] || triangle.surface_flags[2]))
            {
                // Legacy .map face flags have no verified translation; gameplay_contents carries the surface
                // type that is written, so the old flags are cleared and reported.
                if (std::find(flag_objects.begin(), flag_objects.end(), triangle.object) == flag_objects.end())
                {
                    flag_objects.push_back(triangle.object);
                    warn(triangle.object, "This object carries old imported face flags that this game does not "
                                          "use; they were ignored. Fix: set its surface type in ReBuild if it "
                                          "should be clip, ladder or similar.");
                }
                triangle.surface_flags = {};
                triangle.has_surface_flags = false;
            }
            if (std::any_of(triangle.vertices.begin(), triangle.vertices.end(), [&](const CompileVertex &vertex) {
                    return std::abs(vertex.uv[0]) > engine_uv_repeats || std::abs(vertex.uv[1]) > engine_uv_repeats;
                }))
                warn_once(clamped_objects, triangle.object,
                          "This object's texture is shifted or scaled so far that the game clamps it (more than 16383 "
                          "repeats away from the texture origin), so the texture smears there. Fix: reset its texture "
                          "shift or use a larger texture scale.");
            destination.push_back(std::move(triangle));
            return true;
        };
        auto append = [&](CompileTriangle triangle) {
            return append_to(r.world_triangles, std::move(triangle));
        };
        auto collision = [&](CompileCollision primitive) {
            if (r.collision_primitives.size() >= collision_limit)
                fail("The map has more solid shapes than this build allows. Fix: merge or remove brushes, or simplify terrain.");
            r.collision_primitives.push_back(std::move(primitive));
        };
        auto chart = [&](ObjectId id, std::size_t first) {
            if (!options.plan_lightmap_charts)
                return;
            double area = 0;
            for (std::size_t i = first; i < r.world_triangles.size(); ++i)
            {
                auto &t = r.world_triangles[i];
                area += length(cross(t.vertices[1].position - t.vertices[0].position,
                                     t.vertices[2].position - t.vertices[0].position)) *
                        .5;
            }
            double side = std::ceil(std::sqrt(area) / options.luxel_size);
            if (side > options.atlas_limit)
                fail("A surface is too large for one lighting texture. Fix: raise the light detail size (luxel size) in the build settings, or split the surface.");
            r.chart_plans.push_back(
                {id, 0, 0, std::max(1, static_cast<int>(side)), std::max(1, static_cast<int>(side))});
        };
        // Polygon construction is independent per brush. Retain only a bounded
        // window, then merge into the canonical scene in original source order.
        // Material IDs, diagnostics and triangle ordering never depend on which
        // worker completes first.
        struct PreparedBrush
        {
            std::vector<FacePolygon> faces;
            std::string error;
            bool okay{};
        };
        std::size_t brush_count = 0;
        // No brush-count cap: the compiled scene stores no brush index. The format-bound limit is the
        // collision child-index range (ApexCollision::MaxChildIndex), enforced by collision() below.
        for (const auto &entity : document.entities)
            brush_count += entity.brushes.size();
        const bool cache_refs = brush_count * sizeof(const Brush *) <= options.parallel_memory_budget / 4;
        std::vector<const Brush *> brush_refs;
        if (cache_refs)
        {
            brush_refs.reserve(brush_count);
            for (const auto &entity : document.entities)
                for (const auto &brush : entity.brushes)
                    brush_refs.push_back(&brush);
        }
        const auto reference_bytes = brush_refs.capacity() * sizeof(const Brush *);
        const auto staging_available = options.parallel_memory_budget - reference_bytes;
        std::vector<std::size_t> covering_clips; // clip volumes that take the surface type below them
        std::vector<PreparedBrush> prepared;
        std::size_t next_brush = 0, window_first = 0, window_end = 0;
        auto estimate = [](const Brush &brush) {
            auto planes = brush.faces.size();
            if (planes < brush_min_planes)
                return sizeof(PreparedBrush) + 256;
            // Clip scratch grows with planes^2; saturate so an oversized brush fails memory admission.
            constexpr auto most = (std::numeric_limits<std::size_t>::max)();
            const auto per_plane_fixed = sizeof(FacePolygon) + 64;
            if (planes + 8 > (most / planes - per_plane_fixed) / (2 * sizeof(Vec3)))
                return most;
            const auto clip = planes * (2 * (planes + 8) * sizeof(Vec3) + per_plane_fixed);
            return clip > most - sizeof(PreparedBrush) - 256 ? most : sizeof(PreparedBrush) + 256 + clip;
        };
        auto brush_polygons = [&](const Brush &brush) -> PreparedBrush & {
            check_cancel();
            if (!cache_refs)
            {
                prepared.clear();
                prepared.resize(1);
                ParallelOptions workers;
                workers.workers = 1;
                workers.memory_budget_bytes = options.parallel_memory_budget;
                workers.cancel = options.cancel;
                auto stats = map_parallel_for(1, workers, [&](std::size_t) {
                    prepared[0].okay = polygons(brush, prepared[0].faces, prepared[0].error);
                });
                merge_parallel_stats(r.parallel, stats);
                check_cancel();
                return prepared[0];
            }
            if (next_brush == window_end)
            {
                prepared.clear();
                window_first = next_brush;
                std::size_t stage_bytes = 0;
                while (window_end < brush_refs.size() && window_end - window_first < 1024)
                {
                    auto bytes = estimate(*brush_refs[window_end]);
                    if (bytes > staging_available - stage_bytes)
                        break;
                    if (window_end != window_first && stage_bytes + bytes > staging_available / 2)
                        break;
                    stage_bytes += bytes;
                    ++window_end;
                }
                if (window_end == window_first)
                    fail("Building the brushes needs more working memory than the build is allowed. Fix: raise the memory setting in the build settings.");
                prepared.resize(window_end - window_first);
                ParallelOptions workers;
                workers.workers = options.workers;
                workers.cancel = options.cancel;
                auto spare = staging_available - stage_bytes;
                workers.memory_budget_bytes = std::max(map_parallel_min_memory, spare);
                if (spare < map_parallel_min_memory)
                    workers.workers = 1;
                auto stats = map_parallel_for(prepared.size(), workers, [&](std::size_t index) {
                    const auto &source = *brush_refs[window_first + index];
                    auto &result = prepared[index];
                    result.okay = polygons(source, result.faces, result.error);
                });
                merge_parallel_stats(r.parallel, stats);
                check_cancel();
            }
            if (brush_refs[next_brush] != &brush)
                fail("Brush staging order changed unexpectedly");
            return prepared[next_brush++ - window_first];
        };
        // A terrain that fails validation (out-of-range indices, broken values) cannot be read safely: it is
        // left out with a warning naming it, and every later pass sees only the valid terrains.
        std::vector<char> terrain_valid(document.terrains.size(), 1);
        std::vector<TerrainMesh> valid_terrains;
        for (std::size_t index = 0; index < document.terrains.size(); ++index)
        {
            std::string error;
            if (!validate_terrain(document.terrains[index], error))
            {
                terrain_valid[index] = 0;
                warn(document.terrains[index].id, "This terrain cannot be built (" + error +
                                                      "), so it was left out. Fix: rebuild or delete it.");
            }
        }
        const bool all_terrains_valid = std::all_of(terrain_valid.begin(), terrain_valid.end(), [](char v) { return v; });
        if (!all_terrains_valid)
            for (std::size_t index = 0; index < document.terrains.size(); ++index)
                if (terrain_valid[index])
                    valid_terrains.push_back(document.terrains[index]);
        const auto &terrains = all_terrains_valid ? document.terrains : valid_terrains;
        const TerrainCovers covers(terrains, [&](const std::string &name) {
            const auto it = dimensions.find(name);
            return it != dimensions.end() && it->second.opaque && !world_material_editor_only(name);
        });
        std::size_t ignored_points = 0;
        for (auto &entity : document.entities)
        {
            check_cancel();
            admit(entity.id);
            const auto classname = entity.property("classname");
            // A typeless or second world object is not spawned (the entity emitter reports it); its brushes
            // still build as world geometry like every other brush.
            if (classname.empty())
                warn(entity.id, "This object has no type (classname), so the game cannot spawn it; its shape still "
                                "builds. Fix: select it and set its type, or delete it.");
            if (&entity != &document.entities.front() && classname == "worldspawn")
                warn(entity.id, "The map has a second world object (worldspawn); only the first is used and this "
                                "one's shapes build as world geometry. Fix: delete the second one.");
            if (classname == "light_environment")
            {
                if (r.sun.enabled)
                    warn(entity.id, "Only one sun lights the map, so this extra sun is ignored. Fix: delete it, or move its settings to the first sun.");
                else
                {
                    r.sun = compile_sun(entity);
                    if (!r.sun.enabled)
                        warn(entity.id, "This sun gives no light (its brightness or direction is zero). Fix: set its brightness and angle.");
                }
            }
            if (classname == "info_lightprobe")
            {
                if (const auto p = entity.origin(); finite(p))
                    r.probe_markers.push_back(p);
            }
            if (worldlights::local_light(classname))
            {
                if (options.max_lights && r.lights.size() >= options.max_lights)
                    fail("The map has more lights than this build allows. Fix: remove some lights.");
                CompileLight light;
                light.object = entity.id;
                const auto position = worldlights::placed_light(entity);
                // A light with no readable finite position cannot be placed: it is left out, never moved.
                if (!position)
                    warn(entity.id, "This light has a broken position, so it was left out. Fix: select it and move "
                                    "it, or delete it.");
                else
                {
                    light.position = *position;
                    light.authored = worldlights::authored_light(entity);
                    const bool aimed = classname != "light_spot" || light.authored.cone;
                    if (!aimed)
                        warn(entity.id, "This spotlight's cone or direction is unreadable, so it was left out. Fix: set "
                                        "_cone above 0 and up to 90, _inner_cone from 0 to _cone, and 3 angles.");
                    auto raw = entity.property("_light");
                    if (!raw.empty())
                    {
                        std::istringstream stream(raw);
                        stream.imbue(std::locale::classic());
                        double red, green, blue, power;
                        std::string extra;
                        // Finite and non-negative is the only requirement: HDR colors above 255 are valid.
                        if (!(stream >> red >> green >> blue >> power) || (stream >> extra) || !std::isfinite(red) ||
                            !std::isfinite(green) || !std::isfinite(blue) || !std::isfinite(power) || red < 0 ||
                            green < 0 || blue < 0 || power < 0)
                            warn(entity.id, "This light's color or brightness is unreadable, so it uses white at "
                                            "the default brightness. Fix: set its color to 3 numbers of 0 or more "
                                            "and a brightness of 0 or more.");
                        else
                        {
                            light.color = {static_cast<float>(red / 255), static_cast<float>(green / 255),
                                           static_cast<float>(blue / 255)};
                            light.intensity = power;
                        }
                    }
                    if (aimed)
                        r.lights.push_back(light);
                }
            }
            else if (entity.brushes.empty() && classname != "worldspawn")
                ++ignored_points;
            // Smooth corner normals need every brush of the entity, so they are written once all are placed.
            struct ShadedCorners
            {
                std::size_t triangle, face, k; // corners 0, k, k + 1 of a face polygon
            };
            std::vector<std::pair<const Brush *, std::vector<FacePolygon>>> shaded;
            std::vector<ShadedCorners> shaded_corners;
            // A triangle of a face that terrain covers in part: its corners lie anywhere on the face.
            struct CutCorners
            {
                std::size_t triangle, face;
                std::array<std::size_t, 3> k;                // the fan triangle 0, k, k + 1 each corner lies in
                std::array<std::array<double, 3>, 3> weight; // and where in it
            };
            std::vector<CutCorners> cut_corners;
            std::vector<std::array<Vec3, 3>> uncovered;
            shaded.reserve(entity.brushes.size());
            std::size_t shaded_faces = 0;
            for (auto &brush : entity.brushes)
            {
                admit(brush.id);
                auto &ready = brush_polygons(brush);
                if (!ready.okay)
                {
                    // A brush whose planes do not close a solid has no surface or collision to emit.
                    warn(brush.id, "This brush cannot be built (" + ready.error +
                                       "), so it was left out. Fix: rebuild its shape or delete it.");
                    ready.faces.clear();
                    continue;
                }
                auto &faces = ready.faces;
                CompileCollision hull;
                hull.kind = CompileCollision::Kind::ConvexBrush;
                hull.object = brush.id;
                hull.bounds = bounds();
                // Contents belong to a whole volume, so a brush is a clip only when every face names the same one.
                const auto *clip =
                    faces.empty() ? nullptr : tool_contents(brush.faces[faces.front().face_index].material);
                if (clip && std::any_of(faces.begin(), faces.end(), [&](const FacePolygon &polygon) {
                        return tool_contents(brush.faces[polygon.face_index].material) != clip;
                    }))
                    clip = nullptr;
                auto &solids = clip ? r.clip_triangles : r.world_triangles;
                hull.first_triangle = solids.size();
                hull.planes.reserve(faces.size());
                for (auto &polygon : faces)
                {
                    auto &face = brush.faces[polygon.face_index];
                    auto normal = normalized(cross(face.points[2] - face.points[0], face.points[1] - face.points[0]));
                    hull.planes.push_back({normal, dot(normal, face.points[0])});
                    auto uv = face.uv;
                    {
                        // Each broken alignment field falls back to the document's own default for that field.
                        const decltype(uv) reset{};
                        bool repaired = false;
                        auto mend = [&](double &value, double fallback, bool nonzero) {
                            if (!std::isfinite(value) || (nonzero && value == 0))
                            {
                                value = fallback;
                                repaired = true;
                            }
                        };
                        mend(uv.shift_u, reset.shift_u, false);
                        mend(uv.shift_v, reset.shift_v, false);
                        mend(uv.rotation, reset.rotation, false);
                        mend(uv.scale_u, reset.scale_u, true);
                        mend(uv.scale_v, reset.scale_v, true);
                        if (repaired)
                            warn_once(alignment_objects, brush.id,
                                      "This brush has broken texture alignment (zero scale or not a number); those "
                                      "values were reset. Fix: select the brush and reset its texture alignment.");
                    }
                    auto slot = material(face.material);
                    for (auto p : polygon.vertices)
                        extend(hull.bounds, p);
                    if (slot == no_material)
                    {
                        warn_once(unnamed_objects, brush.id,
                                  "Some surfaces of this object have no material; they were left out. Fix: select "
                                  "them and pick a material.");
                        continue;
                    }
                    const auto &corners = polygon.vertices;
                    const auto face_number = shaded_faces + std::size_t(&polygon - faces.data());
                    const auto add = [&](const std::array<Vec3, 3> &points) {
                        CompileTriangle triangle;
                        triangle.object = brush.id;
                        triangle.material = slot;
                        triangle.surface_flags = face.flags;
                        triangle.has_surface_flags = face.has_flags;
                        triangle.gameplay_contents = face.gameplay_contents;
                        if (clip)
                            triangle.contents = clip->contents;
                        for (std::size_t j = 0; j < 3; ++j)
                            triangle.vertices[j] = {points[j], normal,
                                                    project(points[j], normal, uv, r.materials[slot])};
                        return append_to(solids, std::move(triangle));
                    };
                    if (clip)
                    {
                        for (std::size_t k = 1; k + 1 < corners.size(); ++k)
                            add({corners[0], corners[k], corners[k + 1]});
                        continue;
                    }
                    // Tool surfaces are not drawn, so nothing fights with them and they stay whole.
                    if (r.materials[slot].drawn && covers.cut(corners, normal, uncovered))
                    {
                        for (const auto &points : uncovered)
                        {
                            CutCorners cut{r.world_triangles.size(), face_number, {}, {}};
                            if (!add(points))
                                continue;
                            for (std::size_t j = 0; j < 3; ++j)
                            {
                                double best = -std::numeric_limits<double>::infinity();
                                for (std::size_t k = 1; k + 1 < corners.size(); ++k)
                                {
                                    const auto a = corners[0] - points[j], b = corners[k] - points[j],
                                               c = corners[k + 1] - points[j];
                                    const double area =
                                        dot(cross(corners[k] - corners[0], corners[k + 1] - corners[0]), normal);
                                    if (area == 0)
                                        continue;
                                    const std::array<double, 3> w{dot(cross(b, c), normal) / area,
                                                                  dot(cross(c, a), normal) / area,
                                                                  dot(cross(a, b), normal) / area};
                                    if (const double least = std::min({w[0], w[1], w[2]}); least > best)
                                    {
                                        best = least;
                                        cut.k[j] = k;
                                        cut.weight[j] = w;
                                    }
                                }
                            }
                            cut_corners.push_back(cut);
                        }
                        continue;
                    }
                    for (std::size_t k = 1; k + 1 < corners.size(); ++k)
                    {
                        const auto at = r.world_triangles.size();
                        if (add({corners[0], corners[k], corners[k + 1]}))
                            shaded_corners.push_back({at, face_number, k});
                    }
                }
                if (clip)
                {
                    hull.triangle_count = r.clip_triangles.size() - hull.first_triangle;
                    if (clip->surface_from_below)
                        covering_clips.push_back(r.clip_volumes.size());
                    r.clip_volumes.push_back(std::move(hull));
                    ready.faces.clear();
                    continue;
                }
                shaded_faces += faces.size();
                hull.triangle_count = r.world_triangles.size() - hull.first_triangle;
                chart(brush.id, hull.first_triangle);
                collision(std::move(hull));
                shaded.emplace_back(&brush, std::move(ready.faces));
                ready.faces.clear();
            }
            if (!shaded_corners.empty() || !cut_corners.empty())
            {
                check_cancel();
                std::vector<SmoothingFace> smoothing;
                smoothing.reserve(shaded_faces);
                for (const auto &[brush, polygons_of] : shaded)
                    append_smoothing_faces(*brush, polygons_of, smoothing);
                const auto normals = smooth_corner_normals(smoothing);
                for (const auto &corners : shaded_corners)
                    if (const auto &normal = normals[corners.face]; !normal.empty())
                    {
                        auto &vertices = r.world_triangles[corners.triangle].vertices;
                        vertices[0].normal = normal[0];
                        vertices[1].normal = normal[corners.k];
                        vertices[2].normal = normal[corners.k + 1];
                    }
                for (const auto &corners : cut_corners)
                    if (const auto &normal = normals[corners.face]; !normal.empty())
                        for (std::size_t j = 0; j < 3; ++j)
                        {
                            const auto k = corners.k[j];
                            const auto &w = corners.weight[j];
                            if (k)
                                r.world_triangles[corners.triangle].vertices[j].normal =
                                    normalized(normal[0] * w[0] + normal[k] * w[1] + normal[k + 1] * w[2]);
                        }
            }
        }
        {
            // Terrain triangle and collision-batch counts are known up front:
            // reserve once instead of regrowing the scene arrays per mesh.
            std::size_t terrain_triangles = 0, terrain_batches = 0;
            for (const auto &terrain : terrains)
                if (terrain.kind != TerrainMeshKind::Decal)
                {
                    terrain_triangles += terrain.triangles.size();
                    terrain_batches += (terrain.triangles.size() + options.terrain_batch_triangles - 1) /
                                       options.terrain_batch_triangles;
                }
            if (options.max_triangles)
                terrain_triangles = std::min(terrain_triangles, options.max_triangles);
            r.world_triangles.reserve(r.world_triangles.size() + terrain_triangles);
            const auto collision_room = collision_limit - std::min(collision_limit, r.collision_primitives.size());
            r.collision_primitives.reserve(r.collision_primitives.size() + std::min(terrain_batches, collision_room));
        }
        {
            // Coplanar stacked terrain renders both surfaces at one depth: report it, never drop either.
            TerrainOverlapReport overlaps;
            std::string overlap_error;
            if (!find_terrain_overlaps(terrains, overlaps, overlap_error))
                fail(overlap_error);
            if (overlaps.overlapping_triangles)
                r.diagnostics.push_back(
                    {CompileDiagnostic::Severity::Warning, overlaps.touched.front(),
                     std::to_string(overlaps.overlapping_triangles) + " terrain triangles in " +
                         std::to_string(overlaps.touched.size()) +
                         " terrain objects lie coplanar on other terrain and z-fight; use Terrain > Merge "
                         "overlapping terrain to turn them into material blends"});
        }
        for (const auto &skipped : document.terrains)
            if (!terrain_valid[std::size_t(&skipped - document.terrains.data())])
                admit(skipped.id);
        for (auto &terrain : terrains)
        {
            check_cancel();
            admit(terrain.id);
            std::vector<std::uint32_t> slots;
            for (auto &name : terrain.materials)
                slots.push_back(material(name, terrain.kind == TerrainMeshKind::Decal));
            std::vector<std::uint32_t> layer_slots;
            // Bound pair providers, indexed base * layers + top (terrain_triangle_layers decides each triangle's pair).
            std::vector<const CompileTerrainBlendProvider *> pair_providers;
            const bool blendable = terrain.kind == TerrainMeshKind::Surface;
            std::size_t blended_triangles = 0, unbound_triangles = 0, crowded_triangles = 0;
            float largest_dropped = 0;
            if (!terrain.material_layers.empty())
            {
                CompileTerrainBlend blend;
                blend.object = terrain.id;
                for (const auto &name : terrain.material_layers)
                    blend.material_slots.push_back(material(name, terrain.kind == TerrainMeshKind::Decal));
                layer_slots = blend.material_slots;
                const auto layers = terrain.material_layers.size();
                pair_providers.assign(layers * layers, nullptr);
                for (std::size_t base = 0; blendable && base < layers; ++base)
                    for (std::size_t top = base + 1; top < layers; ++top)
                    {
                        const CompileTerrainBlendProvider *provider = nullptr;
                        for (const auto &candidate : options.terrain_blend_providers)
                            if ((!candidate.object || candidate.object == terrain.id) &&
                                candidate.layers[0] == terrain.material_layers[base] &&
                                candidate.layers[1] == terrain.material_layers[top])
                            {
                                // Providers are listed in caller order: the first match paints the pair.
                                if (provider)
                                {
                                    warn(terrain.id, "More than one game material can paint this terrain's layers; "
                                                     "the first one is used. Fix: pick the terrain layer materials "
                                                     "again.");
                                    break;
                                }
                                provider = &candidate;
                            }
                        // Without a loadable blend material the pair compiles with its strongest layer
                        // (counted and reported by report_layers below).
                        if (provider && (provider->material.empty() ||
                                         (!provider->package.empty() &&
                                          !std::filesystem::is_regular_file(std::filesystem::u8path(provider->package)))))
                        {
                            warn(terrain.id, "The game package with this terrain's blend material is not loaded, so "
                                             "those layers compile without blending. Fix: load it in the ReSearch, or "
                                             "pick other layer materials.");
                            provider = nullptr;
                        }
                        pair_providers[base * layers + top] = provider;
                    }
                r.terrain_blends.push_back(std::move(blend));
            }
            // Layered terrain: each triangle draws its two strongest layers through the bound blend material
            // (top layer weight -> COLOR.a), or its strongest layer when no blend material covers the pair.
            auto triangle_material = [&](const TerrainTriangle &indexed, CompileTriangle &triangle) {
                if (layer_slots.empty())
                    return slots.at(indexed.material);
                const auto split = terrain_triangle_layers(terrain, indexed);
                if (split.top == kNoTerrainLayer)
                    return layer_slots[split.strongest];
                const auto *provider =
                    blendable ? pair_providers[split.base * terrain.material_layers.size() + split.top] : nullptr;
                if (!provider)
                {
                    ++unbound_triangles;
                    return layer_slots[split.strongest];
                }
                ++blended_triangles;
                // Vertex weights are stored in 8 bits: paint that rounds to 0 there cannot be lost.
                if (std::lround(split.dropped * 255) > 0)
                {
                    ++crowded_triangles;
                    largest_dropped = std::max(largest_dropped, split.dropped);
                }
                triangle.layer_blend = true;
                for (std::size_t j = 0; j < 3; ++j)
                    triangle.vertices[j].material_weights = {1 - split.top_weight[j], split.top_weight[j], 0, 0};
                return material(provider->material);
            };
            // Layered terrain projects with the size of its first layer everywhere, so blended and single-layer
            // triangles stay continuous.
            auto project_uvs = [&](const TerrainTriangle &indexed, CompileTriangle &triangle) {
                if (!terrain.uv_projection)
                    return;
                const auto slot = layer_slots.empty() ? slots.at(indexed.material) : layer_slots.front();
                const auto size = slot < r.materials.size() ? r.materials[slot] : CompileMaterial{};
                auto &v = triangle.vertices;
                const auto normal = cross(v[1].position - v[0].position, v[2].position - v[0].position);
                for (auto &corner : v)
                {
                    corner.uv = project(corner.position, normal, *terrain.uv_projection, size);
                    corner.tangent = {};
                }
            };
            auto report_layers = [&] {
                if (unbound_triangles)
                    r.diagnostics.push_back(
                        {CompileDiagnostic::Severity::Warning, terrain.id,
                         std::to_string(unbound_triangles) +
                             " painted triangles blend layers that have no generated blend material: each compiles "
                             "with its strongest layer (hard edges). The build messages name the layers and why"});
                if (crowded_triangles)
                    r.diagnostics.push_back(
                        {CompileDiagnostic::Severity::Warning, terrain.id,
                         std::to_string(crowded_triangles) +
                             " triangles have more than 2 painted layers; the game's blend shader draws 2 per "
                             "triangle, so their 2 strongest are kept (up to " +
                             std::to_string(int(std::lround(largest_dropped * 100))) +
                             "% of a corner's paint is left out). Fix: paint fewer layers over each spot"});
                if (blended_triangles)
                    for (auto &blend : r.terrain_blends)
                        if (blend.object == terrain.id)
                            blend.provider_bound = true;
            };
            if (terrain.kind == TerrainMeshKind::Decal)
            {
                // A decal placed in the editor has no vertex paint until someone paints it, so its material decides
                // the alpha that shows it. Imported decals keep the paint they came with.
                const bool unpainted = terrain.decal_source.valid &&
                                       std::all_of(terrain.vertices.begin(), terrain.vertices.end(), [](const auto &v) {
                                           return v.color == TerrainVertex{}.color;
                                       });
                for (const auto &indexed : terrain.triangles)
                {
                    check_cancel();
                    CompileTriangle triangle;
                    triangle.object = terrain.id;
                    triangle.terrain = true;
                    triangle.gameplay_contents = indexed.gameplay_contents;
                    for (std::size_t j = 0; j < 3; ++j)
                    {
                        const auto &v = terrain.vertices[indexed.indices[j]];
                        triangle.vertices[j] = {point(v.position), normalized(point(v.normal)), v.uv, v.color,
                                                v.material_weights, v.tangent};
                    }
                    triangle.material = triangle_material(indexed, triangle);
                    if (unpainted && triangle.material < r.materials.size())
                        for (auto &v : triangle.vertices)
                            v.color[3] = r.materials[triangle.material].unpainted_alpha;
                    project_uvs(indexed, triangle);
                    append_to(r.decal_triangles, std::move(triangle));
                }
                report_layers();
                continue;
            }
            auto first = r.world_triangles.size();
            CompileCollision batch;
            std::size_t batch_count = 0;
            for (auto &indexed : terrain.triangles)
            {
                check_cancel();
                if (!batch_count)
                {
                    batch = {};
                    batch.kind = CompileCollision::Kind::TerrainTriangles;
                    batch.object = terrain.id;
                    batch.bounds = bounds();
                    batch.first_triangle = r.world_triangles.size();
                }
                CompileTriangle triangle;
                triangle.object = terrain.id;
                triangle.terrain = true;
                triangle.gameplay_contents = indexed.gameplay_contents;
                for (std::size_t j = 0; j < 3; ++j)
                {
                    auto &v = terrain.vertices[indexed.indices[j]];
                    triangle.vertices[j] = {point(v.position), normalized(point(v.normal)), v.uv, v.color,
                                            v.material_weights, v.tangent};
                    extend(batch.bounds, triangle.vertices[j].position);
                }
                triangle.material = triangle_material(indexed, triangle);
                project_uvs(indexed, triangle);
                if (!append(std::move(triangle)))
                    continue; // dropped sliver: the collision batch covers only kept triangles
                ++batch_count;
                if (batch_count == options.terrain_batch_triangles)
                {
                    batch.triangle_count = batch_count;
                    collision(std::move(batch));
                    batch_count = 0;
                }
            }
            if (batch_count)
            {
                batch.triangle_count = batch_count;
                collision(std::move(batch));
            }
            report_layers();
            chart(terrain.id, first);
        }
        // One water entity yields consecutive volumes (one per brush, plus the dry parts of a brush that
        // overlaps earlier water), all carrying the entity's ID: admit each entity once.
        for (std::size_t i = 0; i < water_input.volumes.size(); ++i)
        {
            const auto &water = water_input.volumes[i];
            if (i == 0 || water_input.volumes[i - 1].object != water.object)
                admit(water.object);
            else
                active = water.object;
            if (water.material.empty())
            {
                warn(water.object, "This water volume has no material, so it was left out. Fix: select it and pick "
                                   "a material.");
                continue;
            }
            r.water_volumes.push_back({water.object, water.bounds, material(water.material)});
        }
        if (!r.water_volumes.empty())
            note(
                "Water volumes are separate fluid inputs; they do not produce solid brush collision or runtime "
                "authoring entities");
        if (default_dimensions)
            note("Unknown texture dimensions use 256x256 for legacy brush UV projection; terrain UVs remain unchanged");
        if (ignored_points)
            note(std::to_string(ignored_points) +
                        " point entities have no engine entity serialization in this scene intermediate");
        if (options.plan_lightmap_charts && !r.chart_plans.empty())
        {
            std::vector<ApexLightingPatch::ChartRect> charts;
            for (auto &plan : r.chart_plans)
                charts.push_back({0, 0, plan.width, plan.height});
            if (!ApexLightingPatch::packCharts(charts, options.atlas_limit, options.chart_gutter, r.atlas_width,
                                               r.atlas_height))
                fail("The map's lighting does not fit one lighting texture. Fix: raise the lighting texture limit or the light detail size (luxel size) in the build settings.");
            for (std::size_t i = 0; i < charts.size(); ++i)
            {
                r.chart_plans[i].x = charts[i].x;
                r.chart_plans[i].y = charts[i].y;
            }
            note(
                "Lightmap rectangles estimate surface area; UV unwrapping, texel baking and engine atlas serialization "
                "are pending");
        }
        if (!r.collision_primitives.empty())
        {
            std::vector<ApexCollision::HullBounds> hulls;
            hulls.reserve(r.collision_primitives.size());
            double largest = 1;
            for (auto &primitive : r.collision_primitives)
                for (double value :
                     {primitive.bounds.minimum.x, primitive.bounds.minimum.y, primitive.bounds.minimum.z,
                      primitive.bounds.maximum.x, primitive.bounds.maximum.y, primitive.bounds.maximum.z})
                    largest = std::max(largest, std::abs(value));
            float inverse = static_cast<float>(1 / std::max(1.0, largest / 32760.0 * 1.0001));
            r.collision_quantum = 1.0 / inverse;
            for (std::size_t i = 0; i < r.collision_primitives.size(); ++i)
            {
                auto &b = r.collision_primitives[i].bounds;
                ApexCollision::HullBounds h;
                std::array<double, 3> lo = {b.minimum.x, b.minimum.y, b.minimum.z},
                                      hi = {b.maximum.x, b.maximum.y, b.maximum.z};
                for (std::size_t j = 0; j < 3; ++j)
                {
                    h.mins[j] = std::nextafter(static_cast<float>(lo[j]), -std::numeric_limits<float>::infinity());
                    h.maxs[j] = std::nextafter(static_cast<float>(hi[j]), std::numeric_limits<float>::infinity());
                }
                h.leafDwordOffset = static_cast<std::uint32_t>(i);
                hulls.push_back(h);
            }
            r.collision_bvh = ApexCollision::HullTreeBuilder<CompileBvhNode>(hulls, inverse).build();
        }
        prepared.clear();
        brush_refs.clear();
        if (options.preview_lighting)
        {
            std::string lighting_error;
            if (!compute_map_preview_lighting_cpu(r, options, lighting_error))
                fail(lighting_error);
            note("Preview lighting uses one nearest visible point light per triangle; it is not baked engine lighting");
        }
        check_cancel();
        cover_surfaces(r, covering_clips);
        if (r.world_triangles.empty())
            warn(0, "The map has no visible surfaces yet. Fix: add brushes or terrain.");
        r.success = true;
    }
    catch (const std::exception &e)
    {
        r.diagnostics.push_back({CompileDiagnostic::Severity::Error, active, e.what()});
        r.world_triangles.clear();
        r.decal_triangles.clear();
        r.clip_triangles.clear();
        r.clip_volumes.clear();
        r.materials.clear();
        r.water_volumes.clear();
        r.collision_primitives.clear();
        r.collision_bvh.clear();
        r.chart_plans.clear();
        r.lights.clear();
        r.probe_markers.clear();
        r.atlas_width = r.atlas_height = 0;
        r.success = false;
    }
    return r;
}
void test_map_compile_parallel()
{
    auto need = [](bool pass, const char *why) {
        if (!pass)
            throw std::runtime_error(why);
    };
    Editor source;
    for (int index = 0; index < 24; ++index)
    {
        double x = (index % 6) * 48., y = (index / 6) * 48.;
        source.add_box({x, y, -8}, {x + 24, y + 24, 0}, index % 2 ? "parallel/stone" : "parallel/metal");
    }
    source.add_point_entity("light", {60, 60, 160});
    source.add_point_entity("light", {160, 80, 120});
    CompileOptions serial;
    serial.workers = 1;
    serial.plan_lightmap_charts = false;
    serial.preview_lighting = true;
    auto baseline = compile_scene(source.document(), serial);
    auto options = serial;
    options.workers = 8;
    auto parallel = compile_scene(source.document(), options);
    need(baseline.success && parallel.success && baseline.world_triangles.size() == parallel.world_triangles.size() &&
             baseline.materials.size() == parallel.materials.size(),
         "Serial/parallel compile failed or changed topology");
    auto equal = [](Vec3 a, Vec3 b) {
        return a.x == b.x && a.y == b.y && a.z == b.z;
    };
    for (std::size_t index = 0; index < baseline.materials.size(); ++index)
        need(baseline.materials[index].name == parallel.materials[index].name,
             "Parallel compile changed material ordering");
    for (std::size_t index = 0; index < baseline.world_triangles.size(); ++index)
    {
        const auto &a = baseline.world_triangles[index];
        const auto &b = parallel.world_triangles[index];
        need(a.object == b.object && a.material == b.material && a.terrain == b.terrain &&
                 a.nearest_light == b.nearest_light && a.preview_light == b.preview_light,
             "Parallel compile changed deterministic attributes/lighting");
        for (std::size_t corner = 0; corner < 3; ++corner)
            need(equal(a.vertices[corner].position, b.vertices[corner].position) &&
                     equal(a.vertices[corner].normal, b.vertices[corner].normal) &&
                     a.vertices[corner].uv == b.vertices[corner].uv,
                 "Parallel compile changed deterministic vertices");
    }
    need(parallel.parallel.completed == parallel.parallel.jobs &&
             parallel.parallel.workers <= parallel.parallel.worker_limit &&
             parallel.parallel.worker_limit <= map_worker_hard_limit,
         "Compile parallel statistics violated resource caps");
    std::atomic_bool cancelled{true};
    options.cancel = &cancelled;
    auto refused = compile_scene(source.document(), options);
    need(!refused.success && refused.world_triangles.empty() && refused.collision_primitives.empty(),
         "Cancelled compile did not fail atomically");
    std::string error;
    auto old_color = parallel.world_triangles[0].preview_light;
    auto old_light = parallel.world_triangles[0].nearest_light;
    need(!compute_map_preview_lighting_cpu(parallel, options, error) && !error.empty() &&
             parallel.world_triangles[0].preview_light == old_color &&
             parallel.world_triangles[0].nearest_light == old_light,
         "Cancelled CPU lighting changed staged output");
    options.cancel = nullptr;
    options.parallel_memory_budget = map_parallel_min_memory;
    need(compute_map_preview_lighting_cpu(parallel, options, error), "Minimum admitted CPU scratch budget failed");
}
}
