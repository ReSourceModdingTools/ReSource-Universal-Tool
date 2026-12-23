// Authored project -> physical scene for map_rebuild_collision.py.
// Geometry contracts: map_compile.cpp and map_bsp_geometry.cpp. Model bounds
// follow map_static_prop_serialization_cli.cpp, not an engine query proof.
#include "modules/ReBuild/map_rebuild_collision.hpp"
#include "modules/ReBuild/map_flat_collision.hpp"
#include "formats/map_project_io.hpp"
#include "formats/map_static_props.hpp"
#include "foundation/map_parallel.hpp"
#include "formats/model_metadata.hpp"
#include "formats/studio_model.hpp"
#include "foundation/core.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <concepts>
#include <iostream>
#include <string>
#include <vector>

#include "foundation/map_parallel.hpp"
namespace rsr::map
{
namespace
{
bsp::StaticPropModelBounds model_bounds(const fs::path &root, const std::string &model)
{
    const auto path = root / checked_relative(model);
    if (fs::file_size(path) > map_memory_budget(0))
        throw Error("Collision model exceeds the map memory budget");
    const auto data = read_file(path);
    View view{data};
    view.require(0, 548);
    if (view.u32(0) != 0x54534449 || view.u32(4) != 54 || view.u32(80) != data.size())
        throw Error("Expected a complete S3 RMDL54 provider for " + model);
    const auto metadata = static_model_bounds(data);
    if (!(metadata.flags & 0x10))
        throw Error("Static model flag missing for " + model);
    bsp::StaticPropModelBounds result;
    result.model = model;
    result.provider_sha256 = sha256_hex(data);
    const auto skins = view.u32(228);
    if (skins > bsp::static_prop_skin_limit)
        throw Error("Invalid model skin count");
    result.skins = skins ? skins : 1u;
    result.contents = metadata.contents;
    // Studio header values behind the engine's fade distance for a row without an authored one.
    result.studio_flags = metadata.flags;
    result.fade_distance = metadata.fade_distance;
    std::array<double, 3> lo{}, hi{};
    for (unsigned a = 0; a < 3; ++a)
    {
        const auto l = metadata.hull_min[a], h = metadata.hull_max[a];
        const auto v = metadata.view_min[a], w = metadata.view_max[a];
        if (!std::isfinite(l) || !std::isfinite(h) || !std::isfinite(v) || !std::isfinite(w) || l > h || v > w)
            throw Error("Invalid provider bounds for " + model);
        lo[a] = std::min(l, v);
        hi[a] = std::max(h, w);
    }
    if (lo == hi)
        throw Error("Empty provider bounds for " + model);
    result.bounds = {{lo[0], lo[1], lo[2]}, {hi[0], hi[1], hi[2]}};
    return result;
}
}

int run_rebuild_collision_scene(const std::vector<std::string> &args)
{
    if (args.size() != 3)
        throw Error("Use map-rebuilder-collision-scene PROJECT MODEL_ROOT");
    const auto path = path_utf8(args[1]);
    if (fs::file_size(path) > map_project_max_bytes)
        throw Error("Oversized collision project");
    const auto raw = read_file(path);
    Document doc;
    std::string why;
    if (raw.empty() || !parse_project({reinterpret_cast<const char *>(raw.data()), raw.size()}, doc, why))
        throw Error("Invalid collision project " + why);
    CompileOptions options;
    options.plan_lightmap_charts = false;
    const auto scene = compile_scene(doc, options);
    if (!scene.success)
        throw Error(scene.diagnostics.empty() ? "Collision scene failed" : scene.diagnostics.back().message);
    if (!scene.water_volumes.empty())
        throw Error("Solid collision replacement would omit fluid volumes");
    FlatCollisionPlan plan;
    if (!plan_flat_terrain_collision(scene, plan, why))
        throw Error(why);
    bsp::StaticPropDictionary props;
    Bytes payload;
    if (!bsp::collect_static_props(doc, props, why) || !bsp::encode_static_prop_dictionary(props, payload, why))
        throw Error(why);
    std::vector<bsp::StaticPropModelBounds> providers;
    providers.resize(props.models.size());
    const auto model_root = path_utf8(args[2]);
    map_parallel_for(providers.size(), {0, 512u << 20, 128u << 20},
                     [&](std::size_t i) { providers[i] = model_bounds(model_root, props.models[i]); });
    bsp::StaticPropSerializationDescription description;
    if (!bsp::describe_static_prop_serialization(props, payload, description, why, providers))
        throw Error(why);

    // Text is appended with std::to_chars: integers in decimal and doubles in
    // general format at 17 significant digits, which the standard defines as
    // identical to printf("%.17g") in the C locale. The bytes therefore match the
    // previous classic-locale ostream at setprecision(17), without per-value
    // locale facet and stream overhead on scenes with millions of coordinates.
    // The scene is held in memory before it is written, so the map memory budget bounds it.
    const std::size_t transport_budget = map_memory_budget(0);
    std::string out;
    {
        // Capacity hint only (scaled from the rows the loops below emit); the
        // budget check after serialization stays authoritative.
        std::size_t planes = 0;
        for (const auto *hulls : {&scene.collision_primitives, &scene.clip_volumes})
            for (const auto &hull : *hulls)
                if (hull.kind == CompileCollision::Kind::ConvexBrush)
                    planes += 2 + hull.planes.size();
        // Conservative per-row sizes so short integral coordinates do not over-commit;
        // geometric string growth covers longer rows.
        const double hint = 256.0 + 32.0 * double(scene.materials.size()) + 48.0 * double(planes) +
                            160.0 * double(plan.triangles.size()) + 400.0 * double(description.instances.size());
        out.reserve(std::size_t(std::min(hint, double(transport_budget))));
    }
    auto num = [&]<typename T>(T value) {
        static_assert((std::integral<T> && !std::same_as<T, bool> && sizeof(T) >= sizeof(int)) ||
                      std::same_as<T, double>);
        char buffer[64];
        std::to_chars_result r;
        if constexpr (std::same_as<T, double>)
            r = std::to_chars(buffer, buffer + sizeof buffer, value, std::chars_format::general, 17);
        else
            r = std::to_chars(buffer, buffer + sizeof buffer, value);
        if (r.ec != std::errc{})
            throw Error("Collision scene number formatting failed");
        out.append(buffer, r.ptr);
    };
    auto vec = [&](Vec3 p) {
        out += '[';
        num(p.x);
        out += ',';
        num(p.y);
        out += ',';
        num(p.z);
        out += ']';
    };
    out += "{\"source_sha256\":";
    out += json_string(sha256_hex(raw));
    out += ",\"materials\":[";
    bool comma = false;
    for (const auto &material : scene.materials)
    {
        if (comma)
            out += ',';
        comma = true;
        out += json_string(material.name);
    }
    out += "],\"brushes\":[";
    comma = false;
    const auto put_hull = [&](const CompileCollision &hull) {
        if (hull.kind != CompileCollision::Kind::ConvexBrush)
            return;
        if (comma)
            out += ',';
        comma = true;
        out += '[';
        num(hull.object);
        out += ',';
        vec(hull.bounds.minimum);
        out += ',';
        vec(hull.bounds.maximum);
        for (const auto &plane : hull.planes)
        {
            out += ",[";
            vec(plane.normal);
            out += ',';
            num(plane.distance);
            out += ']';
        }
        out += ']';
    };
    for (const auto *hulls : {&scene.collision_primitives, &scene.clip_volumes})
        for (const auto &hull : *hulls)
            put_hull(hull);
    out += "],\"triangles\":[";
    comma = false;
    // Legacy .map face flags have no verified S3 translation. As in the BSP compile path, gameplay_contents
    // carries the surface type that is written; the old flags are not emitted and each object is reported once.
    std::vector<decltype(plan.triangles.front()->object)> flag_objects;
    for (const auto *t : plan.triangles)
    {
        if (t->has_surface_flags && t->surface_flags != std::array<int, 3>{} &&
            std::find(flag_objects.begin(), flag_objects.end(), t->object) == flag_objects.end())
        {
            flag_objects.push_back(t->object);
            std::cerr << "warning: object " << t->object
                      << " carries old imported face flags that this game does not use; they were ignored. Fix: "
                         "set its surface type in ReBuild if it should be clip, ladder or similar.\n";
        }
        if (comma)
            out += ',';
        comma = true;
        out += '[';
        num(t->object);
        out += ',';
        num(t->material);
        out += ',';
        num(triangle_contents(*t));
        out += ',';
        if (t->terrain)
            out += "null";
        else
            vec(t->vertices[0].normal);
        for (const auto &v : t->vertices)
        {
            out += ',';
            vec(v.position);
        }
        out += ']';
    }
    out += "],\"sprp_sha256\":";
    out += json_string(description.canonical_payload_sha256);
    out += ",\"props\":[";
    comma = false;
    for (const auto &p : description.instances)
    {
        if (!p.solid)
            continue;
        if (!p.analysis_bounds)
            throw Error("Unresolved physical static prop");
        if (comma)
            out += ',';
        comma = true;
        out += '[';
        num(p.target_ordinal);
        out += ',';
        out += json_string(p.target_model);
        out += ',';
        out += json_string(p.provider_sha256);
        out += ',';
        vec(p.origin);
        out += ',';
        vec(p.angles);
        out += ',';
        num(p.scale);
        out += ',';
        num(unsigned(p.solid));
        out += ',';
        num(unsigned(p.flags));
        out += ',';
        vec(p.analysis_bounds->minimum);
        out += ',';
        vec(p.analysis_bounds->maximum);
        out += ']';
    }
    out += "]}";
    if (out.size() > transport_budget)
        throw Error("Collision scene exceeds the map memory budget");
    std::cout.write(out.data(), std::streamsize(out.size())) << '\n';
    return 0;
}
}
