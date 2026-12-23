// Original post-collision environment assembly. No game or engine changes.
#include "modules/ReBuild/map_source_environment_volume.hpp"
#include "modules/ReBuild/map_tf2_s3_visibility.hpp"
#include "foundation/core.hpp"
#include "rapidjson/document.h"
#include <string_view>
#include <algorithm>
#include <charconv>
#include <fstream>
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
Bytes load(const Path &path, std::size_t limit)
{
    need(std::filesystem::is_regular_file(path) && std::filesystem::file_size(path) <= limit,
         "Environment input is absent or exceeds its byte budget");
    auto b = read_file(path);
    need(b.size() <= limit, "Environment input grew beyond its byte budget");
    return b;
}
rapidjson::Document json(const Bytes &b)
{
    rapidjson::Document d;
    d.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(
        reinterpret_cast<const char *>(b.data()), b.size());
    need(!d.HasParseError() && d.IsObject(), "Malformed environment bootstrap receipt");
    return d;
}
std::string text(const rapidjson::Value &v, const char *key)
{
    need(v.IsObject() && v.HasMember(key) && v[key].IsString() && v[key].GetStringLength() <= 32768,
         "Missing/excessive environment receipt string");
    std::string s(v[key].GetString(), v[key].GetStringLength());
    need(s.find('\0') == s.npos, "NUL in environment receipt string");
    return s;
}
Entity source_entity(const rapidjson::Value &row)
{
    need(row.IsObject() && row.HasMember("entity") && row["entity"].IsUint() && row["entity"].GetUint() != 0 &&
             row.HasMember("source_properties") && row["source_properties"].IsArray(),
         "Environment source entity is incomplete");
    Entity out;
    out.id = row["entity"].GetUint();
    std::set<std::string> seen;
    for (const auto &pair : row["source_properties"].GetArray())
    {
        need(pair.IsArray() && pair.Size() == 2 && pair[0].IsString() && pair[1].IsString(),
             "Invalid environment source KV pair");
        const std::string key(pair[0].GetString(), pair[0].GetStringLength()),
            value(pair[1].GetString(), pair[1].GetStringLength());
        need(!key.empty() && key.find('\0') == key.npos && value.find('\0') == value.npos && seen.insert(key).second,
             "Duplicate/excessive source environment KV");
        out.properties.emplace_back(key, value);
    }
    need(out.property("classname") == text(row, "classname"), "Environment source class differs from provenance");
    return out;
}
void clean(Entity &e)
{
    e.properties.erase(std::remove_if(e.properties.begin(), e.properties.end(),
                                      [](const auto &pair) {
                                          return pair.first.starts_with("_resource_") ||
                                                 pair.first.starts_with("*trigger_");
                                      }),
                       e.properties.end());
}
void write(const Path &path, std::span<const std::uint8_t> b)
{
    need(!std::filesystem::exists(path), "Environment output file already exists");
    std::ofstream f(path, std::ios::binary);
    need(bool(f), "Cannot create environment output");
    f.write(reinterpret_cast<const char *>(b.data()), std::streamsize(b.size()));
    f.close();
    need(bool(f), "Cannot finish environment output");
}
void write(const Path &p, const std::string &s)
{
    write(p, std::span(reinterpret_cast<const std::uint8_t *>(s.data()), s.size()));
}
// S3 light_environment cloudoffset "x y z size": applied only when a component of xyz exceeds 0.01
// and size is not 0. Otherwise the cloud mask keeps the level-start offset and size, which are 0.
bool usable_cloud_offset(const std::string &value)
{
    std::istringstream input(value);
    input.imbue(std::locale::classic());
    std::array<float, 4> v{};
    for (auto &x : v)
        if (!(input >> x))
            return false;
    return std::max({std::abs(v[0]), std::abs(v[1]), std::abs(v[2])}) > 0.01f && v[3] != 0;
}
std::uint32_t environment_index(std::string_view value)
{
    need(value.size() > 1 && value.front() == '*', "Source indexed light lacks explicit *N environment binding");
    std::uint32_t index{};
    const auto [end, error] = std::from_chars(value.data() + 1, value.data() + value.size(), index);
    need(error == std::errc{} && end == value.data() + value.size(),
         "Source environment index outside native bounded profile");
    return index;
}
}
int run_map_source_environment_assembly_cli(const std::vector<std::string> &args)
{
    need(
        args.size() >= 6 && args[0] == "map-source-environment",
        "Usage: map-source-environment INPUT.bsp INPUT_SPAWN.ent BOOTSTRAP.json SOURCE.bsp NEW_OUT_DIR "
        "[--halfspace-error-budget FLOAT] [--model-bindings FILE]");
    SourceEnvironmentVolumeOptions options;
    options.source_float32_redundant_planes = true;
    Path model_bindings, environment_assets;
    for (std::size_t n = 6; n < args.size(); n += 2)
    {
        need(n + 1 < args.size(), "Missing environment stage option value");
        if (args[n] == "--halfspace-error-budget")
        {
            std::istringstream input(args[n + 1]);
            input.imbue(std::locale::classic());
            need(bool(input >> options.halfspace_error_budget) && input.peek() == std::char_traits<char>::eof(),
                 "Invalid explicit environment halfspace budget");
        }
        else if (args[n] == "--model-bindings")
            model_bindings = path_utf8(args[n + 1]);
        else if (args[n] == "--environment-assets")
            environment_assets = path_utf8(args[n + 1]);
        else
            throw Error("Unknown environment stage option: " + args[n]);
    }
    const auto input_path = std::filesystem::canonical(path_utf8(args[1])),
               spawn_path = std::filesystem::canonical(path_utf8(args[2])),
               bootstrap_path = std::filesystem::canonical(path_utf8(args[3])),
               source_path = std::filesystem::canonical(path_utf8(args[4]));
    auto output = std::filesystem::absolute(path_utf8(args[5])).lexically_normal();
    need(!output.filename().empty() && output.filename() != "." && output.filename() != "..",
         "Environment output must name a fresh directory");
    const auto parent = std::filesystem::canonical(output.parent_path());
    output = parent / output.filename();
    need(!std::filesystem::exists(output), "Environment output already exists");
    const auto input_bytes = load(input_path, ram_budget()), bootstrap_bytes = load(bootstrap_path, ram_budget()),
               source_bytes = load(source_path, ram_budget());
    auto bootstrap = json(bootstrap_bytes);
    const auto source_sha = sha256_hex(source_bytes);
    need(text(bootstrap, "schema") == "resource-map-world-bootstrap-entities-v1" &&
             text(bootstrap, "source_sha256") == source_sha,
         "Environment bootstrap differs from exact source BSP");
    need(bootstrap.HasMember("entity_text") && bootstrap["entity_text"].IsString() &&
             bootstrap["entity_text"].GetStringLength() <= ram_budget(),
         "Environment entity text absent/excessive");
    const std::string body(bootstrap["entity_text"].GetString(), bootstrap["entity_text"].GetStringLength());
    need(sha256_hex(std::span(reinterpret_cast<const std::uint8_t *>(body.data()), body.size())) ==
             text(bootstrap, "entity_text_sha256"),
         "Environment base entity text differs from receipt");
    std::map<std::string, std::string> cloud_bindings;
    std::string environment_assets_sha;
    if (!environment_assets.empty())
    {
        const auto asset_bytes = load(environment_assets, ram_budget());
        auto contract = json(asset_bytes);
        need(text(contract, "schema") == "resource-map-environment-assets-v1" &&
                 text(contract, "source_sha256") == source_sha,
             "Environment texture contract differs from source BSP");
        need(contract.HasMember("bindings") && contract["bindings"].IsArray(),
             "Environment texture bindings are absent/excessive");
        for (const auto &row : contract["bindings"].GetArray())
        {
            need(text(row, "field") == "cloudmask", "Unsupported native environment texture field");
            need(cloud_bindings.emplace(lower(text(row, "source_runtime_name")), text(row, "target_runtime_name"))
                     .second,
                 "Duplicate environment texture binding");
        }
        environment_assets_sha = sha256_hex(asset_bytes);
    }
    std::string error;
    Document runtime;
    need(parse(body, runtime, error), error);
    bsp::Container input;
    need(bsp::parse_container(input_bytes, input, error, bsp::ContainerProfilePolicy::source_analysis), error);
    auto original_entities = input;
    std::vector<bsp::EntitySidecar> existing;
    need(bsp::emit_entities(runtime, original_entities, existing, error), error);
    need(original_entities.lumps[0].bytes == input.lumps[0].bytes &&
             original_entities.lumps[24].bytes == input.lumps[24].bytes,
         "Environment bootstrap does not reproduce actual input entities/partitions");
    const auto spawn_name = spawn_path.filename().string();
    need(spawn_name.ends_with("_spawn.ent"), "Environment input spawn sidecar must retain its generated suffix");
    const auto prefix = spawn_name.substr(0, spawn_name.size() - 10);
    for (const auto &sidecar : existing)
    {
        const auto bytes = load(spawn_path.parent_path() / (prefix + sidecar.suffix), ram_budget());
        need(bytes == sidecar.bytes, "Environment bootstrap does not reproduce an existing generated sidecar");
    }
    need(bootstrap.HasMember("deferred_entities") && bootstrap["deferred_entities"].IsArray(),
         "Environment source deferred inventory absent/excessive");
    Document selected;
    std::vector<Entity> candidates;
    std::vector<std::pair<ObjectId, std::string>> deferred;
    std::set<std::uint32_t> light_indices;
    std::vector<std::string> unresolved_cloud_masks;
    std::vector<ObjectId> masks_without_offset;
    for (const auto &row : bootstrap["deferred_entities"].GetArray())
    {
        const auto name = text(row, "classname");
        if (name != "light_environment_volume" && name != "light_environment" && name != "sky_camera" &&
            name != "env_fog_controller" && name != "fog_controller")
            continue;
        auto entity = source_entity(row);
        need(entity.property("_resource_import_sha256") == source_sha,
             "Environment source entity provenance differs from pinned BSP");
        if (name == "sky_camera")
        {
            deferred.emplace_back(
                entity.id,
                "Dedicated source sky-camera cell/prop ownership is not yet rebuilt; original source camera retained "
                "in bootstrap");
            continue;
        }
        const bool server_registered =
            row.HasMember("native_factory_registered") && row["native_factory_registered"].IsBool() &&
            row["native_factory_registered"]
                // S3 client factory directly constructs the model-bound volume; the old server census does not
                // cover this route.
                .GetBool();
        if (!server_registered && name != "light_environment_volume")
        {
            deferred.emplace_back(entity.id,
                                  "Source environment class has no resolved native client/server factory adapter");
            continue;
        }
        if (name == "light_environment")
            need(light_indices.insert(environment_index(entity.property("lightEnvironmentIndex"))).second,
                 "Duplicate source light-environment index");
        if (!entity.property("cloudmask").empty())
        {
            auto binding = cloud_bindings.find(lower(entity.property("cloudmask")));
            if (binding != cloud_bindings.end())
                entity.set_property("cloudmask", binding->second);
            else
                unresolved_cloud_masks.push_back(entity.property("cloudmask"));
            // An authored cloudoffset is carried through unchanged with the other source keys.
            if (!usable_cloud_offset(entity.property("cloudoffset")))
                masks_without_offset.push_back(entity.id);
        }
        selected.entities.push_back(entity);
        candidates.push_back(std::move(entity));
    }
    std::vector<SourceEnvironmentVolume> volumes;
    need(bind_source_environment_box_volumes(selected, source_sha, volumes, error, options), error);
    for (const auto &volume : volumes)
        need(light_indices.contains(volume.environment_index),
             "Environment query volume has no matching indexed source light");
    auto image = input;
    SourceEnvironmentVolumeAssembly assembled;
    need(emit_source_environment_box_submodels(volumes, image, assembled, error, options), error);
    std::map<ObjectId, Entity> volume_entities;
    for (std::size_t n = 0; n < assembled.volumes.size(); ++n)
        volume_entities.emplace(assembled.volumes[n].entity, std::move(assembled.runtime_entities[n]));
    ObjectId next = 1;
    for (const auto &entity : runtime.entities)
        next = std::max(next, entity.id + 1);
    for (auto entity : candidates)
    {
        if (entity.property("classname") == "light_environment_volume")
            entity = volume_entities.at(entity.id);
        else
            clean(entity);
        need(next < max_object_id, "Environment entity identity budget exhausted");
        entity.id = next++;
        runtime.entities.push_back(std::move(entity));
    }
    std::vector<bsp::EntitySidecar> sidecars;
    // The .ent headers carry the LevelInfo model count, which now includes the appended volume models.
    need(bsp::emit_entities(runtime, image, sidecars, error,
                            bsp::tf2_visibility::models_with_data(image.lumps[14].bytes), false, true),
         error);
    Bytes encoded;
    need(bsp::encode_container(image, encoded, error, bsp::ContainerProfilePolicy::source_analysis), error);
    // Publication happens once after composition. Every existing render, prop and
    // collision stream remains an exact prefix; only native query submodels and
    // the explicit environment entity partition have been appended.
    need(std::filesystem::create_directory(output), "Cannot reserve fresh environment output directory");
    const auto bsp_path = output / "environment.bsp";
    write(bsp_path, encoded);
    for (const auto &sidecar : sidecars)
        write(output / ("environment" + sidecar.suffix), sidecar.bytes);
    std::ostringstream report;
    report.imbue(std::locale::classic());
    report.precision(17);
    report << "{\"schema\":\"resource-source-environment-assembly-v1\",\"source_sha256\":" << json_string(source_sha)
           << ",\"input\":" << json_string(path_text(input_path))
           << ",\"input_sha256\":" << json_string(sha256_hex(input_bytes))
           << ",\"bootstrap\":" << json_string(path_text(bootstrap_path))
           << ",\"bootstrap_sha256\":" << json_string(sha256_hex(bootstrap_bytes))
           << ",\"output\":" << json_string(path_text(bsp_path)) << ",\"sha256\":" << json_string(sha256_hex(encoded))
           << ",\"model_count\":" << image.lumps[14].bytes.size() / 64
           << ",\"base_model_count\":" << input.lumps[14].bytes.size() / 64 << ",\"volume_count\":" << volumes.size()
           << ",\"indexed_lights\":" << light_indices.size()
           << ",\"source_float32_redundant_planes\":true,\"halfspace_error_budget\":" << options.halfspace_error_budget
           << ",\"volumes\":[";
    for (std::size_t n = 0; n < volumes.size(); ++n)
    {
        if (n)
            report << ',';
        report << "{\"source_entity\":" << volumes[n].entity
               << ",\"environment_index\":" << volumes[n].environment_index
               << ",\"model_index\":" << assembled.model_indices[n] << ",\"plane_count\":" << volumes[n].planes.size()
               << ",\"maximum_decimal_corner_disagreement\":" << volumes[n].maximum_box_corner_violation << '}';
    }
    report << "],\"sidecars\":[";
    for (std::size_t n = 0; n < sidecars.size(); ++n)
    {
        if (n)
            report << ',';
        report << "{\"suffix\":" << json_string(sidecars[n].suffix)
               << ",\"path\":" << json_string(path_text(output / ("environment" + sidecars[n].suffix)))
               << ",\"sha256\":" << json_string(sha256_hex(sidecars[n].bytes)) << '}';
    }
    report << "],\"deferred_environment_entities\":[";
    for (std::size_t n = 0; n < deferred.size(); ++n)
    {
        if (n)
            report << ',';
        report << "{\"source_entity\":" << deferred[n].first << ",\"reason\":" << json_string(deferred[n].second)
               << '}';
    }
    report << "],\"environment_assets_sha256\":" << json_string(environment_assets_sha)
           << ",\"cloudmask_references\":[";
    for (std::size_t n = 0; n < unresolved_cloud_masks.size(); ++n)
    {
        if (n)
            report << ',';
        report << json_string(unresolved_cloud_masks[n]);
    }
    report << "],\"cloudmasks_without_cloudoffset\":[";
    for (std::size_t n = 0; n < masks_without_offset.size(); ++n)
    {
        if (n)
            report << ',';
        report << masks_without_offset[n];
    }
    report
        << "],\"render_and_existing_collision_preserved\":true,\"shadow_environment_streams_converted\":false,"
           "\"engine_ready\":false}\n";
    write(output / "environment.json", report.str());
    std::cout << report.str();
    return 0;
}
}
