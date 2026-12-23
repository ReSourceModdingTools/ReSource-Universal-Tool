// Original Universal Tool modular BSP recovery orchestration. No external
// converter, game launch, engine mutation or source-specific asset paths.
#include "modules/ReBuild/map_bsp_recover_cli.hpp"
#include "modules/ReBuild/map_bsp_import.hpp"
#include "modules/ReBuild/map_bsp_import_props.hpp"
#include "formats/map_project_io.hpp"
#include "foundation/map_import_budget.hpp"
#include "foundation/core.hpp"
#include <string_view>
#include <atomic>
#include <chrono>
#include <fstream>
#include <iostream>
#include <sstream>
#include <unordered_map>
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
namespace rsr::map
{
namespace
{
using Path = std::filesystem::path;
// A literal costs nothing while the check passes; a string is read only after the check has filled it.
void need(bool good, const char *why)
{
    if (!good)
        throw Error(std::string(why));
}
void need(bool good, const std::string &why)
{
    if (!good)
        throw Error(std::string(why));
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
    need(h.value != INVALID_HANDLE_VALUE, "Cannot open source recovery input: " + path_text(path));
    BY_HANDLE_FILE_INFORMATION info{};
    need(GetFileInformationByHandle(h.value, &info) &&
             !(info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)),
         "Recovery input is a reparse point/directory or cannot be identified");
    const auto size = (std::uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    need(size <= maximum, "Source recovery input exceeds bounded file size");
    Bytes data(std::size_t(size), 0);
    std::size_t at = 0;
    while (at < data.size())
    {
        DWORD got{}, request = DWORD(std::min<std::size_t>(1024 * 1024, data.size() - at));
        need(ReadFile(h.value, data.data() + at, request, &got, nullptr) && got == request,
             "Recovery source read failed or changed extent");
        at += got;
    }
    std::uint8_t extra;
    DWORD got{};
    need(ReadFile(h.value, &extra, 1, &got, nullptr) && got == 0, "Recovery source extent changed during read");
    return data;
}
void write_new(const Path &path, std::span<const std::uint8_t> b)
{
    Handle h;
    h.value = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    need(h.value != INVALID_HANDLE_VALUE, "Cannot exclusively create recovery artifact");
    for (std::size_t at = 0; at < b.size();)
    {
        DWORD wrote{}, request = DWORD(std::min<std::size_t>(1024 * 1024, b.size() - at));
        need(WriteFile(h.value, b.data() + at, request, &wrote, nullptr) && wrote == request,
             "Recovery artifact write failed");
        at += wrote;
    }
    need(FlushFileBuffers(h.value), "Cannot flush recovery artifact");
}
std::span<const std::uint8_t> raw(std::string_view s)
{
    return {reinterpret_cast<const std::uint8_t *>(s.data()), s.size()};
}
}
int run_map_bsp_recover_cli(const std::vector<std::string> &args)
{
    need(args.size() == 3 || (args.size() == 5 && args[3] == "--partition-root"),
         "Usage: map-recover-bsp INPUT.bsp NEW_OUTPUT_DIR [--partition-root DIR]");
    const auto input = std::filesystem::canonical(path_utf8(args[1]));
    auto target = std::filesystem::absolute(path_utf8(args[2])).lexically_normal();
    need(!target.filename().empty() && target.filename() != "." && target.filename() != "..",
         "Recovery output must name a fresh directory");
    auto parent = std::filesystem::canonical(target.parent_path());
    target = parent / target.filename();
    need(std::filesystem::is_directory(parent) && !std::filesystem::exists(target),
         "Recovery output already exists or parent is not a directory");
    const auto partition_root = std::filesystem::canonical(args.size() == 5 ? path_utf8(args[4]) : input.parent_path());
    need(std::filesystem::is_directory(partition_root), "Source partition root is not a directory");
    const auto bsp = bounded_read(input, MapImportBudgets{}.bytes);
    Document document;
    BspImportReport world;
    std::string error;
    need(import_titanfall2_bsp(bsp, document, world, error), error);
    const auto map_name = path_text(input.stem());
    std::vector<std::string> paths;
    need(discover_titanfall2_entity_partitions(bsp, map_name, paths, error), error);
    std::vector<BspImportEntityPartition> sidecars;
    std::size_t sidecar_bytes = 0;
    for (const auto &relative : paths)
    {
        auto filename = path_utf8(relative).filename();
        const auto suffix = path_text(filename);
        const auto prefix = map_name + "_";
        need(suffix.starts_with(prefix) && suffix.ends_with(".ent"), "Discovered partition filename contract differs");
        auto partition = suffix.substr(prefix.size(), suffix.size() - prefix.size() - 4);
        auto file = partition_root / filename;
        auto data = bounded_read(file, MapImportBudgets{}.bytes - sidecar_bytes);
        sidecar_bytes += data.size();
        sidecars.push_back({partition, std::move(data)});
    }
    BspPropEntityRecovery recovered;
    need(recover_titanfall2_bsp_props_and_sidecars(bsp, sidecars, document.next_id, recovered, error), error);
    need(recovered.entities.size() <= std::size_t(max_object_id) &&
             document.entities.size() <= std::size_t(max_object_id) - recovered.entities.size(),
         "Merged recovery exceeds the editor object ID range");
    const auto source_entities = document.entities.size();
    // The source receipt and binary payload retain whole-table evidence. Exact
    // per-entity recovery fields also remain editable under the shared bounded
    // project persistence profile; no semantic or provenance keys are stripped.
    for (auto &entity : recovered.entities)
        document.entities.push_back(std::move(entity));
    document.next_id = recovered.next_id;
    Editor validator;
    need(validator.load_document(std::move(document), error), error);
    std::string project;
    need(serialize_project(validator.document(), project, error),
         error.empty() ? "Recovery cannot serialize within shared project persistence budget; no output was published"
                       : error + "; no output was published");
    std::ostringstream receipt;
    receipt
        << "{\"schema\":\"resource-bsp-recovery-v1\",\"source_profile\":\"titanfall2-bsp37-sprp13-entities01\","
           "\"source_sha256\":"
        << json_string(world.source_sha256) << ",\"source_bytes\":" << bsp.size()
        << ",\"source_file\":" << json_string(path_text(input))
        << ",\"engine_ready\":false,\"apex_conversion\":false,\"world_meshes\":" << world.meshes
        << ",\"world_vertices\":" << world.vertices << ",\"world_triangles\":" << world.triangles
        << ",\"base_entities\":" << source_entities << ",\"static_props\":" << recovered.static_props
        << ",\"colliding_source_props\":" << recovered.colliding_props
        << ",\"sidecar_entities\":" << recovered.sidecar_entities
        << ",\"raw_parent_records\":" << recovered.parent_records
        << ",\"raw_first_transparent\":" << recovered.raw_first_transparent
        << ",\"raw_first_alpha_sorted\":" << recovered.raw_first_alpha_sorted << ",\"required_model_paths\":[";
    bool comma = false;
    for (const auto &model : recovered.required_model_paths)
    {
        if (comma)
            receipt << ',';
        comma = true;
        receipt << json_string(model);
    }
    receipt << "],\"model_usage\":[";
    comma = false;
    for (const auto &row : recovered.model_usage)
    {
        if (comma)
            receipt << ',';
        comma = true;
        receipt << "{\"model\":" << json_string(row.model) << ",\"classname\":" << json_string(row.classname)
                << ",\"partition\":" << json_string(row.partition) << ",\"spawnclass\":" << json_string(row.spawnclass)
                << ",\"solid\":" << json_string(row.solid) << ",\"entities\":" << row.entities
                << ",\"source_ordinal_samples\":[";
        for (std::size_t i = 0; i < row.source_ordinal_samples.size(); ++i)
        {
            if (i)
                receipt << ',';
            receipt << row.source_ordinal_samples[i];
        }
        receipt << "]}";
    }
    receipt << "],\"static_prop_instances\":[";
    comma = false;
    std::unordered_map<std::uint64_t, const Entity *> recovered_by_id;
    for (const auto &entity : validator.document().entities)
        recovered_by_id.emplace(entity.id, &entity);
    for (const auto &row : recovered.provenance)
    {
        if (row.partition != "sprp13")
            continue;
        const auto found = recovered_by_id.find(row.entity);
        need(found != recovered_by_id.end(), "Recovered static-prop provenance has no entity");
        const auto &entity = *found->second;
        if (comma)
            receipt << ',';
        comma = true;
        receipt << "{\"source_ordinal\":" << row.ordinal << ",\"entity\":" << row.entity;
        for (const auto *key : {"model", "origin", "angles", "modelscale", "skin", "solid", "staticpropflags",
                                "_resource_source_sprp13_model_index", "_resource_source_sprp13_file_offset"})
            receipt << ',' << json_string(key) << ':' << json_string(entity.property(key));
        receipt << '}';
    }
    receipt << "],\"entity_provenance\":[";
    comma = false;
    for (const auto &row : recovered.provenance)
    {
        if (comma)
            receipt << ',';
        comma = true;
        receipt << "{\"entity\":" << row.entity << ",\"partition\":" << json_string(row.partition)
                << ",\"ordinal\":" << row.ordinal << '}';
    }
    receipt << "],\"files\":[";
    comma = false;
    auto file_info = [&](std::string_view name, std::span<const std::uint8_t> bytes) {
        if (comma)
            receipt << ',';
        comma = true;
        receipt << "{\"path\":" << json_string(name) << ",\"bytes\":" << bytes.size()
                << ",\"sha256\":" << json_string(sha256_hex(bytes)) << '}';
    };
    const auto project_name = map_name + ".rmap";
    file_info(project_name, raw(project));
    file_info("source/sprp13.bin", recovered.sprp_payload);
    for (const auto &row : recovered.partitions)
        file_info("source/" + map_name + "_" + row.partition + ".ent", row.bytes);
    receipt << "],\"warnings\":[";
    comma = false;
    auto warning = [&](const std::string &text) {
        if (comma)
            receipt << ',';
        comma = true;
        receipt << json_string(text);
    };
    warning(
        "Compiled render meshes, static props and entity partitions were recovered for editing; this is not a playable "
        "or one-to-one Apex port.");
    for (const auto &text : recovered.warnings)
        warning(text);
    warning(
        "World submodel geometry, collision, lightmaps, portals, sky routing, scripts and game-specific entity "
        "behavior remain separate conversion stages.");
    receipt << "]}\n";
    const auto receipt_text = receipt.str();
    // All reading, parsing, merging and bounded serialization precede staging.
    Path stage;
    static std::atomic_uint64_t serial{};
    while (stage.empty())
    {
        auto candidate = parent / (".resource-recovery-stage-" +
                                   std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
                                   std::to_string(++serial));
        if (CreateDirectoryW(candidate.c_str(), nullptr))
            stage = std::move(candidate);
        else if (GetLastError() != ERROR_ALREADY_EXISTS)
            break;
    }
    need(!stage.empty(), "Cannot reserve owned recovery staging");
    try
    {
        need(CreateDirectoryW((stage / "source").c_str(), nullptr), "Cannot create owned recovery source directory");
        write_new(stage / project_name, raw(project));
        write_new(stage / "source/sprp13.bin", recovered.sprp_payload);
        for (const auto &row : recovered.partitions)
            write_new(stage / "source" / (map_name + "_" + row.partition + ".ent"), row.bytes);
        write_new(stage / "recovery.json", raw(receipt_text));
        need(MoveFileW(stage.c_str(), target.c_str()),
             "Cannot publish fresh recovery output; destination may already exist");
    }
    catch (const std::exception &e)
    {
        throw Error(std::string(e.what()) + "; owned staging retained at " + path_text(stage));
    }
    std::cout << "{\"recovered\":true,\"output\":" << json_string(path_text(target))
              << ",\"project_bytes\":" << project.size() << ",\"static_props\":" << recovered.static_props
              << ",\"sidecar_entities\":" << recovered.sidecar_entities
              << ",\"source_sha256\":" << json_string(world.source_sha256) << ",\"engine_ready\":false}\n";
    return 0;
}
}
