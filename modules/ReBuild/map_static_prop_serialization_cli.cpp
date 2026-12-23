// Original receipt-driven static-prop serialization. No converter/game launch.
#include "foundation/core.hpp"
#include "modules/ReBuild/map_static_prop_serialization_cli.hpp"
#include "formats/map_static_props.hpp"
#include "modules/ReBuild/map_tf2_direct_props.hpp"
#include "formats/map_project_io.hpp"
#include "formats/model_metadata.hpp"
#include "formats/studio_model.hpp"
#include "rapidjson/document.h"
#include <string_view>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <cmath>
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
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
void need(bool good, const char *message)
{
    if (!good)
        throw Error(std::string(message));
}
void need(bool good, const std::string &message)
{
    if (!good)
        throw Error(std::string(message));
}
struct Handle
{
    HANDLE value{INVALID_HANDLE_VALUE};
    ~Handle()
    {
        if (value != INVALID_HANDLE_VALUE)
            CloseHandle(value);
    }
};
Bytes bounded_read(const Path &path, std::size_t maximum)
{
    Handle h;
    h.value = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                          FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    need(h.value != INVALID_HANDLE_VALUE, "Cannot open static-prop serialization input: " + path_text(path));
    BY_HANDLE_FILE_INFORMATION info{};
    need(GetFileInformationByHandle(h.value, &info) &&
             !(info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)),
         "Serialization input is not a regular non-reparse file");
    const auto count = (std::uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    need(count <= maximum, "Static-prop serialization input exceeds bounded size");
    Bytes bytes(std::size_t(count), 0);
    for (std::size_t at = 0; at < bytes.size();)
    {
        DWORD got{}, request = DWORD(std::min<std::size_t>(1024 * 1024, bytes.size() - at));
        need(ReadFile(h.value, bytes.data() + at, request, &got, nullptr) && got == request,
             "Serialization input changed/truncated");
        at += got;
    }
    std::uint8_t extra;
    DWORD got{};
    need(ReadFile(h.value, &extra, 1, &got, nullptr) && got == 0, "Serialization input grew during read");
    return bytes;
}
void write_new(const Path &path, std::span<const std::uint8_t> bytes)
{
    Handle h;
    h.value = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    need(h.value != INVALID_HANDLE_VALUE, "Cannot exclusively create serialized static-prop artifact");
    for (std::size_t at = 0; at < bytes.size();)
    {
        DWORD wrote{}, request = DWORD(std::min<std::size_t>(1024 * 1024, bytes.size() - at));
        need(WriteFile(h.value, bytes.data() + at, request, &wrote, nullptr) && wrote == request,
             "Static-prop artifact write failed");
        at += wrote;
    }
    need(FlushFileBuffers(h.value), "Cannot flush static-prop artifact");
}
std::string text(const rapidjson::Value &object, const char *key)
{
    need(object.IsObject() && object.HasMember(key) && object[key].IsString(),
         std::string("Missing bounded text field: ") + key);
    const auto &value = object[key];
    need(value.GetStringLength() <= 32768, "Serialization metadata string too long");
    return {value.GetString(), value.GetStringLength()};
}
bool digest(const std::string &value)
{
    return value.size() == 64 && std::all_of(value.begin(), value.end(),
                                             [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}
std::string key(std::string value)
{
    need(!value.empty() && value.size() <= 32767, "Model source key is empty/excessive");
    for (char &c : value)
    {
        need(static_cast<unsigned char>(c) >= 33 && static_cast<unsigned char>(c) <= 126,
             "Model source key is not bounded ASCII");
        if (c == '\\')
            c = '/';
        if (c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
    }
    return value;
}
void depth_guard(std::span<const std::uint8_t> input)
{
    unsigned depth = 0;
    bool quoted = false, escaped = false;
    for (auto value : input)
    {
        const char c = char(value);
        if (quoted)
        {
            if (escaped)
                escaped = false;
            else if (c == '\\')
                escaped = true;
            else if (c == '"')
                quoted = false;
            continue;
        }
        if (c == '"')
            quoted = true;
        else if (c == '{' || c == '[')
            need(++depth <= 256, "Model-binding JSON nesting exceeds 256");
        else if (c == '}' || c == ']')
        {
            need(depth > 0, "Unbalanced model-binding JSON");
            --depth;
        }
    }
    need(!depth && !quoted, "Unbalanced model-binding JSON");
}
struct Binding
{
    std::string source_model, source_sha, target_model, target_file, target_sha;
};
void vec(std::ostream &out, Vec3 v)
{
    out << '[' << v.x << ',' << v.y << ',' << v.z << ']';
}
}
int run_static_prop_serialization_cli(const std::vector<std::string> &args)
{
    if (args.size() == 3 && args[1] == "--inventory")
    {
        const auto bytes = bounded_read(std::filesystem::canonical(path_utf8(args[2])), ram_budget());
        write_tf2_prop_inventory(bytes, std::cout);
        return 0;
    }
    need(
        args.size() == 4 || (args.size() == 6 && args[4] == "--preserve-source-render-classes"),
        "Usage: map-serialize-static-props RECOVERY.rmap/TF2.bsp MODEL_BINDINGS.json FRESH_OUT_DIR "
        "[--preserve-source-render-classes RECOVERY.json]");
    const auto project_path = std::filesystem::canonical(path_utf8(args[1])),
               bindings_path = std::filesystem::canonical(path_utf8(args[2]));
    auto output = std::filesystem::absolute(path_utf8(args[3])).lexically_normal();
    need(!output.filename().empty() && output.filename() != "." && output.filename() != "..",
         "Static-prop output must name a fresh directory");
    const auto parent = std::filesystem::canonical(output.parent_path());
    output = parent / output.filename();
    need(std::filesystem::is_directory(parent) && !std::filesystem::exists(output),
         "Static-prop output exists or parent is not a directory");
    const bool direct = lower(path_text(project_path.extension())) == ".bsp";
    need(!direct || args.size() == 4, "Direct BSP input already supplies render classes. Omit the recovery receipt.");
    const auto project_bytes = bounded_read(project_path, direct ? 0x7fffffffu : map_project_max_bytes),
               binding_bytes = bounded_read(bindings_path, ram_budget());
    depth_guard(binding_bytes);
    rapidjson::Document json;
    json.Parse(reinterpret_cast<const char *>(binding_bytes.data()), binding_bytes.size());
    need(!json.HasParseError() && json.IsObject(), "Malformed model-binding receipt");
    need(text(json, "schema") == "resource-map-model-bindings-v1", "Unsupported model-binding schema");
    const auto source_sha = text(json, "source_sha256");
    need(digest(source_sha), "Model bindings have no exact source BSP SHA256");
    need(json.HasMember("required_models") && json["required_models"].IsArray(),
         "Model-binding requirement count exceeds bounded contract");
    std::map<std::string, Binding> resolved;
    std::size_t unresolved = 0;
    for (const auto &row : json["required_models"].GetArray())
    {
        const auto source_model = text(row, "model"), status = text(row, "status");
        if (status != "resolved")
        {
            ++unresolved;
            continue;
        }
        need(row.HasMember("binding") && row["binding"].IsObject(), "Resolved model has no native binding");
        const auto &value = row["binding"];
        Binding b{source_model, text(row, "source_sha256"), text(value, "target_model"), text(value, "target_file"),
                  text(value, "target_sha256")};
        need(digest(b.source_sha) && digest(b.target_sha), "Model binding lacks source/provider SHA256");
        const auto route = key(source_model);
        const auto [found, inserted] = resolved.emplace(route, b);
        if (!inserted)
            need(found->second.source_sha == b.source_sha && found->second.target_model == b.target_model &&
                     found->second.target_sha == b.target_sha,
                 "Conflicting model aliases in binding receipt");
    }
    const bool preserve_render_classes = direct || args.size() == 6;
    std::uint32_t source_count{}, source_first_transparent{}, source_first_alpha_sorted{};
    std::string source_recovery_sha;
    Document document;
    std::string error;
    DirectPropSource source;
    if (direct)
    {
        source.load(project_bytes, source_sha, document);
        source_count = source.count;
        source_first_transparent = source.first_transparent;
        source_first_alpha_sorted = source.first_alpha_sorted;
    }
    else if (preserve_render_classes)
    {
        const auto recovery_bytes = bounded_read(std::filesystem::canonical(path_utf8(args[5])), ram_budget());
        depth_guard(recovery_bytes);
        rapidjson::Document recovery;
        recovery.Parse(reinterpret_cast<const char *>(recovery_bytes.data()), recovery_bytes.size());
        need(!recovery.HasParseError() && recovery.IsObject() &&
                 text(recovery, "schema") == "resource-bsp-recovery-v1" &&
                 text(recovery, "source_sha256") == source_sha,
             "Source render subdivision receipt does not identify this BSP");
        auto number = [&](const char *name) {
            need(recovery.HasMember(name) && recovery[name].IsUint(),
                 std::string("Missing source render counter: ") + name);
            return recovery[name].GetUint();
        };
        source_count = number("static_props");
        source_first_transparent = number("raw_first_transparent");
        source_first_alpha_sorted = number("raw_first_alpha_sorted");
        need(source_count <= bsp::static_prop_count_limit && source_first_transparent <= source_count &&
                 source_first_alpha_sorted <= source_count,
             "Source render subdivision counts are invalid");
        need(recovery.HasMember("files") && recovery["files"].IsArray(),
             "Source recovery artifact identities are missing/excessive");
        std::size_t matching_project = 0;
        const auto project_sha = sha256_hex(project_bytes);
        for (const auto &row : recovery["files"].GetArray())
            if (text(row, "path").ends_with(".rmap") && text(row, "sha256") == project_sha)
            {
                need(row.HasMember("bytes") && row["bytes"].IsUint64() &&
                         row["bytes"].GetUint64() == project_bytes.size(),
                     "Source project identity has mismatched byte extent");
                ++matching_project;
            }
        need(matching_project == 1,
             "Source render classification requires the exact retained recovered project identity");
        source_recovery_sha = sha256_hex(recovery_bytes);
    }
    if (!direct)
    {
        const bool parsed =
            parse_project(std::string_view(reinterpret_cast<const char *>(project_bytes.data()), project_bytes.size()),
                          document, error);
        need(parsed, error);
    }
    std::map<std::string, bsp::StaticPropModelBounds> models;
    std::map<std::string, std::string> model_files;
    std::map<ObjectId, const Binding *> instance_bindings;
    std::size_t prop_count = 0;
    std::size_t model_bytes = 0;
    for (auto &entity : document.entities)
    {
        if (lower(entity.property("classname")) != "prop_static")
            continue;
        ++prop_count;
        need(entity.property("_resource_import_sha256") == source_sha &&
                 entity.property("_resource_import_partition") == "sprp13",
             "Recovered static prop does not match model-binding source BSP/partition");
        const auto source_model = entity.property("model");
        const auto found = resolved.find(key(source_model));
        need(found != resolved.end(), "Static prop has no exact converted source binding: " + source_model);
        const auto &b = found->second;
        if (!models.contains(b.target_model))
        {
            const auto provider = std::filesystem::canonical(path_utf8(b.target_file));
            const auto storage = file_view(provider);
            const auto bytes = storage->span();
            need(bytes.size() <= UINT64_MAX - model_bytes, "Static-prop provider batch size overflow");
            model_bytes += bytes.size();
            need(sha256_hex(bytes) == b.target_sha, "Converted native model bytes do not match exact provider SHA256");
            View v{bytes};
            v.require(0, 548);
            need(v.u32(0) == 0x54534449 && v.u32(4) == 54 && v.u32(80) == bytes.size(),
                 "Static-prop provider must be complete classic S3 RMDL54");
            const auto metadata = static_model_bounds(bytes);
            need(metadata.flags & 0x10, "prop_static requires a model declared static in its native Studio header");
            bsp::StaticPropModelBounds bounds;
            bounds.model = b.target_model;
            bounds.provider_sha256 = b.target_sha;
            // Studio header values behind the engine's fade distance for a row without an authored one.
            bounds.studio_flags = metadata.flags;
            bounds.fade_distance = metadata.fade_distance;
            for (unsigned axis = 0; axis < 3; ++axis)
                need(std::isfinite(metadata.hull_min[axis]) && std::isfinite(metadata.hull_max[axis]) &&
                         std::isfinite(metadata.view_min[axis]) && std::isfinite(metadata.view_max[axis]) &&
                         metadata.hull_min[axis] <= metadata.hull_max[axis] &&
                         metadata.view_min[axis] <= metadata.view_max[axis],
                     "Actual native model bounds are nonfinite/inverted");
            bounds.bounds.minimum = {std::min(metadata.hull_min[0], metadata.view_min[0]),
                                     std::min(metadata.hull_min[1], metadata.view_min[1]),
                                     std::min(metadata.hull_min[2], metadata.view_min[2])};
            bounds.bounds.maximum = {std::max(metadata.hull_max[0], metadata.view_max[0]),
                                     std::max(metadata.hull_max[1], metadata.view_max[1]),
                                     std::max(metadata.hull_max[2], metadata.view_max[2])};
            need(bounds.bounds.minimum.x < bounds.bounds.maximum.x ||
                     bounds.bounds.minimum.y < bounds.bounds.maximum.y ||
                     bounds.bounds.minimum.z < bounds.bounds.maximum.z,
                 "Actual native provider has empty bounds");
            const auto skins = v.u32(228);
            bounds.skins = skins ? std::min(skins, 256u) : 1u;
            const auto target_name = bounds.model;
            models.emplace(target_name, std::move(bounds));
            model_files.emplace(target_name, b.target_file);
        }
        else
            need(models.at(b.target_model).provider_sha256 == b.target_sha &&
                     model_files.at(b.target_model) == b.target_file,
                 "Private model route has conflicting providers/paths");
        instance_bindings.emplace(entity.id, &b);
        entity.set_property("_resource_source_model", source_model);
        entity.set_property("model", b.target_model);
    }
    need(prop_count > 0 && prop_count <= bsp::static_prop_count_limit,
         "Recovered map must contain a bounded nonempty static-prop set");
    bsp::StaticPropDictionary props;
    need(bsp::collect_static_props(document, props, error), error);
    need(props.instances.size() == prop_count, "Static-prop collection dropped source instances");
    const auto render_policy = preserve_render_classes ? bsp::StaticPropFormatPolicy::source_render_subdivisions
                                                       : bsp::StaticPropFormatPolicy::opaque_authored;
    if (preserve_render_classes)
    {
        need(props.instances.size() == source_count,
             "Source render subdivisions require every source instance, without omissions/additions");
        std::vector<bool> ordinals(source_count);
        for (const auto &prop : props.instances)
        {
            need(prop.source_ordinal && *prop.source_ordinal < source_count && !ordinals[*prop.source_ordinal],
                 "Source render classification has missing/duplicate/out-of-range original ordinal");
            ordinals[*prop.source_ordinal] = true;
        }
        // The raw endpoints index source order, including any overlapping interval.
        std::sort(props.instances.begin(), props.instances.end(),
                  [](const auto &a, const auto &b) { return *a.source_ordinal < *b.source_ordinal; });
        props.first_transparent = source_first_transparent;
        props.first_alpha_sorted = source_first_alpha_sorted;
    }
    std::vector<std::uint8_t> payload;
    need(bsp::encode_static_prop_dictionary(props, payload, error, render_policy), error);
    std::vector<bsp::StaticPropModelBounds> providers;
    for (auto &[name, bounds] : models)
        providers.push_back(bounds);
    bsp::StaticPropSerializationDescription description;
    need(bsp::describe_static_prop_serialization(props, payload, description, error, providers, render_policy), error);
    std::ostringstream report;
    report << std::setprecision(17)
           << "{\"schema\":\"resource-static-prop-serialization-v1\",\"source_sha256\":" << json_string(source_sha);
    if (direct)
        report << ",\"source_sprp_version\":13,\"target_sprp_version\":47,\"direct_source_prop_lighting\":"
               << (source.source_lighting ? "true" : "false");
    else
        report << ",\"project_sha256\":" << json_string(sha256_hex(project_bytes));
    report << ",\"bindings_sha256\":" << json_string(sha256_hex(binding_bytes))
           << ",\"target_sprp_payload_sha256\":" << json_string(description.canonical_payload_sha256)
           << ",\"target_sprp_payload_bytes\":" << payload.size()
           << ",\"first_transparent\":" << description.first_transparent
           << ",\"first_alpha_sorted\":" << description.first_alpha_sorted
           << ",\"source_render_subdivisions_preserved\":" << (preserve_render_classes ? "true" : "false")
           << ",\"source_recovery_sha256\":" << json_string(source_recovery_sha)
           << ",\"engine_ready\":false,\"world_collision_bound\":false,\"flag_semantics_unverified_instances\":"
           << description.unverified_flag_instances << ",\"unresolved_model_requirements\":" << unresolved
           << ",\"instances\":[";
    bool comma = false;
    for (const auto &row : description.instances)
    {
        need(row.source_ordinal.has_value(), "Recovered prop has no original source ordinal");
        const auto &binding = *instance_bindings.at(row.entity);
        if (comma)
            report << ',';
        comma = true;
        report << "{\"source_ordinal\":" << *row.source_ordinal << ",\"target_ordinal\":" << row.target_ordinal
               << ",\"entity\":" << row.entity << ",\"source_model\":" << json_string(row.source_model)
               << ",\"source_model_sha256\":" << json_string(binding.source_sha)
               << ",\"target_model\":" << json_string(row.target_model)
               << ",\"provider_sha256\":" << json_string(row.provider_sha256)
               << ",\"provider_file\":" << json_string(binding.target_file) << ",\"origin\":";
        vec(report, row.origin);
        report << ",\"angles\":";
        vec(report, row.angles);
        report << ",\"scale\":" << row.scale << ",\"solid\":" << unsigned(row.solid)
               << ",\"flags\":" << unsigned(row.flags) << ",\"render_group\":" << unsigned(row.render_group)
               << ",\"render_acceptance_unverified\":true,\"flag_semantics_unverified\":true";
        if (row.analysis_bounds)
        {
            report << ",\"analysis_bounds\":{\"minimum\":";
            vec(report, row.analysis_bounds->minimum);
            report << ",\"maximum\":";
            vec(report, row.analysis_bounds->maximum);
            report << "},\"bounds_policy\":" << json_string(row.bounds_policy);
        }
        report << '}';
    }
    report
        << "],\"limitations\":[\"Literal native solid/flags serialization only; no native world query or engine "
           "acceptance claim\",\"Bounds use authored double-trig corner union/outward float32; native EA8/query parity "
           "remains unverified\",\"Raw render subdivisions are preserved only under explicit source-receipt policy; "
           "native render acceptance remains unverified\"]}\n";
    const auto receipt = report.str();
    need(receipt.size() <= ram_budget(), "Serialized prop receipt exceeds 512 MiB");
    Path stage;
    static std::atomic_uint64_t serial{};
    for (unsigned attempt = 0; attempt < 32 && stage.empty(); ++attempt)
    {
        auto candidate = parent / (".resource-static-props-stage-" +
                                   std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
                                   std::to_string(++serial));
        if (CreateDirectoryW(candidate.c_str(), nullptr))
            stage = std::move(candidate);
    }
    need(!stage.empty(), "Cannot reserve owned static-prop staging");
    try
    {
        write_new(stage / "sprp.bin", payload);
        write_new(stage / "serialization.json",
                  std::span(reinterpret_cast<const std::uint8_t *>(receipt.data()), receipt.size()));
        need(MoveFileW(stage.c_str(), output.c_str()), "Cannot publish fresh static-prop artifacts");
    }
    catch (const std::exception &e)
    {
        throw Error(std::string(e.what()) + "; owned staging retained at " + path_text(stage));
    }
    std::cout << "{\"schema\":\"resource-static-prop-serialization-v1\",\"serialized\":true,\"output\":"
              << json_string(path_text(output)) << ",\"instances\":" << props.instances.size()
              << ",\"providers\":" << providers.size()
              << ",\"target_sprp_payload_sha256\":" << json_string(description.canonical_payload_sha256)
              << ",\"engine_ready\":false}\n";
    return 0;
}
}
