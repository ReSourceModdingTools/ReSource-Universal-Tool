// Original source spatial relocation, following the native loader contracts.
// S3 loads the cell/portal streams and consumes portal refs.
// Dedicated portal point positions are lump6D float3, not world vertex indices.
#include "modules/ReBuild/map_source_sky_routing.hpp"
#include "modules/ReBuild/map_entity_partition_header.hpp"
#include "modules/ReBuild/map_water_records.hpp"
#include "modules/ReBuild/map_tf2_s3_visibility.hpp"
#include "modules/ReBuild/map_bsp_import_render.hpp"
#include "formats/map_static_props.hpp"
#include "foundation/core.hpp"
#include "rapidjson/document.h"
#include <string_view>
#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
namespace rsr::map
{
namespace
{
// Input files and staged text are bounded by free physical memory, not fixed caps.
std::size_t ram_budget()
{
    return std::size_t(rsr::available_physical_memory());
}
using Data = std::span<const std::uint8_t>;
using Path = std::filesystem::path;
// A literal costs nothing while the check passes; a string is read only after the check has filled it.
void need(bool pass, const char *why)
{
    if (!pass)
        throw Error(std::string(why));
}
void need(bool pass, const std::string &why)
{
    if (!pass)
        throw Error(std::string(why));
}
std::uint32_t u32(Data b, std::size_t p)
{
    need(p <= b.size() && b.size() - p >= 4, "Truncated source sky DWORD");
    return std::uint32_t(b[p]) | std::uint32_t(b[p + 1]) << 8 | std::uint32_t(b[p + 2]) << 16 |
           std::uint32_t(b[p + 3]) << 24;
}
std::uint16_t u16(Data b, std::size_t p)
{
    need(p <= b.size() && b.size() - p >= 2, "Truncated source sky ushort");
    return b[p] | std::uint16_t(b[p + 1]) << 8;
}
float f32(Data b, std::size_t p)
{
    return std::bit_cast<float>(u32(b, p));
}
Bytes load(const Path &p, std::size_t max)
{
    need(std::filesystem::is_regular_file(p) && std::filesystem::file_size(p) <= max,
         "Sky-routing input absent or excessive");
    auto b = read_file(p);
    need(b.size() <= max, "Sky-routing input grew beyond budget");
    return b;
}
Data source_lump(Data b, unsigned n)
{
    const auto at = 16 + n * 16;
    const std::size_t p = u32(b, at), size = u32(b, at + 4);
    need(!u32(b, at + 12) && p <= b.size() && size <= b.size() - p && (!size || p >= 2064),
         "Source sky lump is compressed/out of bounds");
    return b.subspan(p, size);
}
rapidjson::Document json(const Bytes &b)
{
    rapidjson::Document d;
    d.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(
        reinterpret_cast<const char *>(b.data()), b.size());
    need(!d.HasParseError() && d.IsObject(), "Malformed sky-routing receipt");
    return d;
}
std::string text(const rapidjson::Value &v, const char *key)
{
    need(v.IsObject() && v.HasMember(key) && v[key].IsString() && v[key].GetStringLength() <= 32768,
         "Missing/excessive sky-routing receipt string");
    std::string s(v[key].GetString(), v[key].GetStringLength());
    need(s.find('\0') == s.npos, "NUL in sky-routing receipt string");
    return s;
}
std::uint32_t ordinal(const rapidjson::Value &v, const char *key)
{
    need(v.IsObject() && v.HasMember(key) && v[key].IsUint(), "Missing source sky ordinal");
    return v[key].GetUint();
}
std::string path_key(std::string s)
{
    for (auto &c : s)
    {
        if (c == '\\')
            c = '/';
        else if (c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
    }
    return s;
}
std::string entity_text(Data bytes)
{
    if (!bytes.empty() && bytes.back() == 0)
        bytes = bytes.first(bytes.size() - 1);
    need(std::find(bytes.begin(), bytes.end(), 0) == bytes.end(), "Embedded NUL in sky-routing entities");
    return {reinterpret_cast<const char *>(bytes.data()), bytes.size()};
}
void write(const Path &p, Data b)
{
    need(!std::filesystem::exists(p), "Sky-routing output already exists");
    std::ofstream f(p, std::ios::binary);
    need(bool(f), "Cannot create sky-routing output");
    f.write(reinterpret_cast<const char *>(b.data()), std::streamsize(b.size()));
    f.close();
    need(bool(f), "Cannot finish sky-routing output");
}
void write(const Path &p, const std::string &s)
{
    write(p, std::span(reinterpret_cast<const std::uint8_t *>(s.data()), s.size()));
}
Entity source_camera(const rapidjson::Value &row, std::string_view sha)
{
    Entity e;
    e.id = ordinal(row, "entity");
    need(row.HasMember("source_properties") && row["source_properties"].IsArray(),
         "Source camera KVs absent/excessive");
    std::set<std::string> seen;
    for (const auto &pair : row["source_properties"].GetArray())
    {
        need(pair.IsArray() && pair.Size() == 2 && pair[0].IsString() && pair[1].IsString(),
             "Invalid source camera KV");
        std::string k(pair[0].GetString(), pair[0].GetStringLength()),
            v(pair[1].GetString(), pair[1].GetStringLength());
        need(!k.empty() && seen.insert(k).second, "Duplicate/excessive source camera KV");
        e.properties.emplace_back(std::move(k), std::move(v));
    }
    need(e.property("classname") == "sky_camera" && e.property("_resource_import_sha256") == sha,
         "Camera source provenance differs from pinned BSP");
    return e;
}
#include "modules/ReBuild/map_source_environment_water.inl"
Vec3 point(std::string_view value)
{
    std::istringstream s{std::string(value)};
    s.imbue(std::locale::classic());
    Vec3 p;
    need(bool(s >> p.x >> p.y >> p.z), "Invalid source camera origin");
    std::string extra;
    need(!(s >> extra), "Excess source camera coordinates");
    for (double f : {p.x, p.y, p.z})
        need(std::isfinite(f) && std::abs(f) <= 1e7, "Nonfinite/excessive source camera origin");
    return p;
}
std::uint32_t classify(Data planes, Data tree, Vec3 p, std::size_t cells)
{
    std::uint32_t node = 0;
    std::set<std::uint32_t> seen;
    for (unsigned depth = 0; depth < 128; ++depth)
    {
        need(std::size_t(node) * 8 < tree.size() && seen.insert(node).second,
             "Source camera cell BSP is cyclic/outside bounded depth");
        const auto plane = u32(tree, std::size_t(node) * 8), child = u32(tree, std::size_t(node) * 8 + 4);
        if (plane == 0xffffffffu)
        {
            need(child < cells, "Source camera cell BSP terminal exceeds actual cells");
            return child;
        }
        need(std::size_t(plane) * 16 + 16 <= planes.size() && std::size_t(child) * 8 + 16 <= tree.size(),
             "Source camera plane/children exceed native streams");
        volatile float x = f32(planes, std::size_t(plane) * 16) * float(p.x),
                       y = f32(planes, std::size_t(plane) * 16 + 4) * float(p.y),
                       z = f32(planes, std::size_t(plane) * 16 + 8) * float(p.z);
        volatile float xy = x + y;
        const float distance = (xy + z) - f32(planes, std::size_t(plane) * 16 + 12);
        need(std::isfinite(distance), "Nonfinite source camera cell plane");
        node = child + (distance < 0 ? 1u : 0u);
    }
    throw Error("Source camera cell depth exceeded");
}
}
int run_map_source_sky_routing_cli(const std::vector<std::string> &args)
{
    need((args.size() == 9 || (args.size() == 11 && args[9] == "--water-bindings")) &&
             args[0] == "map-source-sky-routing",
         "Usage: map-source-sky-routing INPUT.bsp INPUT_SPAWN.ent BOOTSTRAP.json SOURCE.bsp RENDER.rattrs "
         "SERIALIZATION.json MODEL_BINDINGS.json NEW_OUT_DIR [--water-bindings FILE]");
    const auto input_path = std::filesystem::canonical(path_utf8(args[1])),
               spawn_path = std::filesystem::canonical(path_utf8(args[2])),
               bootstrap_path = std::filesystem::canonical(path_utf8(args[3])),
               source_path = std::filesystem::canonical(path_utf8(args[4]));
    auto output = std::filesystem::absolute(path_utf8(args[8])).lexically_normal();
    need(!output.filename().empty() && output.filename() != "." && output.filename() != "..",
         "Sky-routing output must name a fresh directory");
    output = std::filesystem::canonical(output.parent_path()) / output.filename();
    need(!std::filesystem::exists(output), "Sky-routing output directory already exists");
    const auto input_bytes = load(input_path, ram_budget()), source_bytes = load(source_path, ram_budget()),
               bootstrap_bytes = load(bootstrap_path, ram_budget()),
               attribute_bytes = load(path_utf8(args[5]), ram_budget()),
               serialization_bytes = load(path_utf8(args[6]), ram_budget()),
               binding_bytes = load(path_utf8(args[7]), ram_budget());
    const auto source_sha = sha256_hex(source_bytes);
    need(source_bytes.size() >= 2064 && u32(source_bytes, 0) == 0x50534272 && u32(source_bytes, 4) == 37 &&
             u32(source_bytes, 12) == 127,
         "Source sky routing requires internal TF|2 BSP37");
    auto bootstrap = json(bootstrap_bytes), serialization = json(serialization_bytes), bindings = json(binding_bytes);
    need(text(bootstrap, "source_sha256") == source_sha && text(serialization, "source_sha256") == source_sha &&
             text(bindings, "source_sha256") == source_sha,
         "Sky-routing source receipts differ");
    std::string error;
    BspImportRenderAttributes attrs;
    need(parse_bsp_import_render_attributes(attribute_bytes, attrs, error), error);
    need(attrs.source_sha256 == source_sha && attrs.source_bytes == source_bytes.size(),
         "Source sky attributes differ from pinned BSP");
    bsp::Container input;
    need(bsp::parse_container(input_bytes, input, error, bsp::ContainerProfilePolicy::source_analysis), error);
    const auto source_level = source_lump(source_bytes, 123), source_models = source_lump(source_bytes, 14);
    need(source_level.size() == 28 && source_models.size() >= 32 && input.lumps[123].bytes.size() == 36 &&
             input.lumps[14].bytes.size() >= 64,
         "Source/target sky renderer metadata absent");
    const auto source_first = u32(source_models, 24), source_meshes = u32(source_models, 28),
               source_props = u32(source_level, 12);
    need(source_meshes == attrs.meshes.size() && input.lumps[80].bytes.size() == attrs.meshes.size() * 28 &&
             u32(input.lumps[14].bytes, 24) == 0 && u32(input.lumps[14].bytes, 28) == attrs.meshes.size(),
         "Source sky first profile requires one retained target batch per source world mesh");
    std::vector<const BspImportMeshRenderAttributes *> ordered;
    for (const auto &a : attrs.meshes)
        ordered.push_back(&a);
    std::sort(ordered.begin(), ordered.end(), [](auto a, auto b) { return a->source_mesh < b->source_mesh; });
    std::map<std::uint32_t, std::uint32_t> mesh_map;
    for (std::size_t n = 0; n < ordered.size(); ++n)
    {
        const auto &a = *ordered[n];
        need(a.source_mesh == source_first + n &&
                 a.source_triangle_ordinals.size() == u16(input.lumps[80].bytes, n * 28 + 4),
             "Target sky mesh is split/reordered relative to source ownership; stable native source batches required");
        mesh_map.emplace(a.source_mesh, std::uint32_t(n));
    }
    for (unsigned n = 0; n < 3; ++n)
        need(u32(source_level, n * 4) >= source_first &&
                 u32(input.lumps[123].bytes, n * 4) == u32(source_level, n * 4) - source_first,
             "Sky routing renderer intervals changed source ownership");
    bsp::StaticPropDictionary props;
    need(bsp::validate_static_prop_dictionary(input.lumps[35].bytes, props, error,
                                              bsp::StaticPropFormatPolicy::source_render_subdivisions),
         error);
    need(text(serialization, "target_sprp_payload_sha256") == sha256_hex(input.lumps[35].bytes) &&
             serialization.HasMember("instances") && serialization["instances"].IsArray() &&
             serialization["instances"].Size() == props.instances.size(),
         "Sky prop ordinal receipt differs from actual dictionary");
    std::map<std::uint32_t, std::uint32_t> prop_map;
    std::set<std::uint32_t> targets;
    for (const auto &row : serialization["instances"].GetArray())
    {
        const auto from = ordinal(row, "source_ordinal"), to = ordinal(row, "target_ordinal");
        need(from < source_props && to < props.instances.size() && prop_map.emplace(from, to).second &&
                 targets.insert(to).second,
             "Duplicate/out-of-range source sky prop ordinal");
    }
    need(prop_map.size() == source_props, "Source sky routing cannot silently omit original static props");
    const auto planes = source_lump(source_bytes, 1), tree = source_lump(source_bytes, 0x6a),
               cells = source_lump(source_bytes, 0x6b);
    const auto cell_count = cells.size() / 8;
    auto image = input;
    const auto [mesh_refs, prop_refs, converted_water_cells] =
        bsp::tf2_visibility::convert(source_bytes, image, mesh_map, prop_map);
    (void)converted_water_cells;
    const auto routed_water = route_environment_water(image, source_sha, args);
    const auto deferred_water_cells = routed_water.deferred;
    // Restore all existing entity partitions, including environment and client FX.
    auto body = entity_text(input.lumps[0].bytes);
    const auto filename = spawn_path.filename().string();
    need(filename.ends_with("_spawn.ent"), "Sky input spawn sidecar must retain generated suffix");
    const auto prefix = filename.substr(0, filename.size() - 10);
    const auto partition_text = entity_text(input.lumps[24].bytes);
    need(partition_text.starts_with("01*"), "Sky input entity partition header differs");
    std::istringstream partition_names(partition_text.substr(3));
    std::string partition;
    while (partition_names >> partition)
    {
        need((!partition.empty() &&
              partition.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") == std::string::npos),
             "Unknown input entity partition");
        auto raw = entity_text(load(spawn_path.parent_path() / (prefix + "_" + partition + ".ent"), ram_budget()));
        // Any header the engine reads: the model count belongs to the map, not to this stage.
        const auto header = bsp::read_entity_partition_header(
            std::span(reinterpret_cast<const std::uint8_t *>(raw.data()), raw.size()));
        need(header.has_value(), "Sky input sidecar does not start with an entity header the game reads");
        body += raw.substr(header->bytes);
    }
    Document runtime;
    need(parse(body, runtime, error), error);
    std::map<std::string, std::pair<std::string, std::pair<Path, std::string>>> models;
    need(bindings.HasMember("required_models") && bindings["required_models"].IsArray(),
         "Source camera model bindings absent");
    for (const auto &row : bindings["required_models"].GetArray())
        if (text(row, "status") == "resolved")
        {
            const auto &b = row["binding"];
            models.emplace(path_key(text(row, "model")),
                           std::pair{text(b, "target_model"),
                                     std::pair{path_utf8(text(b, "target_file")), text(b, "target_sha256")}});
        }
    need(bootstrap.HasMember("deferred_entities") && bootstrap["deferred_entities"].IsArray(),
         "Source camera inventory absent");
    struct CameraResult
    {
        ObjectId source{};
        std::uint32_t cell{}, flags{};
        bool emitted{};
        std::string reason;
    };
    std::vector<CameraResult> camera_results;
    ObjectId next = 1;
    for (const auto &e : runtime.entities)
        next = std::max(next, e.id + 1);
    for (const auto &row : bootstrap["deferred_entities"].GetArray())
    {
        if (text(row, "classname") != "sky_camera")
            continue;
        auto camera = source_camera(row, source_sha);
        const auto source_id = camera.id;
        const auto cell = classify(planes, tree, point(camera.property("origin")), cell_count);
        const auto flags = u16(cells, std::size_t(cell) * 8 + 4);
        CameraResult result{source_id, cell, flags};
        if (!(flags & 2))
        {
            result.reason = "Original camera cell has no native sky ownership flag";
            camera_results.push_back(std::move(result));
            continue;
        }
        const auto model = camera.property("model");
        if (!model.empty())
        {
            const auto found = models.find(path_key(model));
            if (found == models.end())
            {
                result.reason = "Source camera model lacks an exact converted provider";
                camera_results.push_back(std::move(result));
                continue;
            }
            need(sha256_hex(load(found->second.second.first, ram_budget())) == found->second.second.second,
                 "Converted sky camera model provider changed");
            camera.set_property("model", found->second.first);
        }
        camera.properties.erase(std::remove_if(camera.properties.begin(), camera.properties.end(),
                                               [](const auto &p) { return p.first.starts_with("_resource_"); }),
                                camera.properties.end());
        need(next < max_object_id, "Sky entity identity budget exhausted");
        camera.id = next++;
        runtime.entities.push_back(std::move(camera));
        result.emitted = true;
        camera_results.push_back(std::move(result));
    }
    std::vector<bsp::EntitySidecar> sidecars;
    need(bsp::emit_entities(runtime, image, sidecars, error,
                            bsp::tf2_visibility::models_with_data(image.lumps[14].bytes), false, true),
         error);
    Bytes encoded;
    need(bsp::encode_container(image, encoded, error, bsp::ContainerProfilePolicy::source_analysis), error);
    need(std::filesystem::create_directory(output), "Cannot reserve fresh sky-routing output directory");
    const auto target = output / "sky-routed.bsp";
    write(target, encoded);
    for (const auto &sidecar : sidecars)
        write(output / ("sky-routed" + sidecar.suffix), sidecar.bytes);
    std::ostringstream report;
    report
        << "{\"schema\":\"resource-source-sky-routing-v1\",\"source_sha256\":" << json_string(source_sha)
        << ",\"input\":" << json_string(path_text(input_path))
        << ",\"input_sha256\":" << json_string(sha256_hex(input_bytes))
        << ",\"output\":" << json_string(path_text(target)) << ",\"sha256\":" << json_string(sha256_hex(encoded))
        << ",\"cells\":" << cell_count << ",\"cell_bsp_nodes\":" << tree.size() / 8
        << ",\"render_references\":" << mesh_refs << ",\"prop_references\":" << prop_refs
        << ",\"source_cell_ownership_preserved\":true,\"source_portal_topology_preserved\":true,\"source_aabb_ownership_preserved\":true,\"target_node_totals_and_default_fades_derived\":true,\"deferred_source_water_cells\":"
        << deferred_water_cells << ",\"mapped_source_water_cells\":" << routed_water.mapped
        << ",\"water_bindings_sha256\":" << json_string(routed_water.binding_sha) << ",\"cameras\":[";
    for (std::size_t n = 0; n < camera_results.size(); ++n)
    {
        if (n)
            report << ',';
        const auto &c = camera_results[n];
        report << "{\"source_entity\":" << c.source << ",\"cell\":" << c.cell << ",\"cell_flags\":" << c.flags
               << ",\"emitted\":" << (c.emitted ? "true" : "false") << ",\"reason\":" << json_string(c.reason) << '}';
    }
    report << "],\"sidecars\":[";
    for (std::size_t n = 0; n < sidecars.size(); ++n)
    {
        if (n)
            report << ',';
        report << "{\"suffix\":" << json_string(sidecars[n].suffix)
               << ",\"path\":" << json_string(path_text(output / ("sky-routed" + sidecars[n].suffix)))
               << ",\"sha256\":" << json_string(sha256_hex(sidecars[n].bytes)) << '}';
    }
    report << "],\"geometry_lighting_collision_and_props_unchanged\":"
           << (image.lumps[0x51].bytes == input.lumps[0x51].bytes ? "true" : "false")
           << ",\"occluder_vertices\":" << image.lumps[0x75].bytes.size() / 12
           << ",\"occluder_indices\":" << image.lumps[0x76].bytes.size() / 2 << ",\"engine_ready\":false}\n";
    write(output / "sky-routing.json", report.str());
    std::cout << report.str();
    return 0;
}
}
