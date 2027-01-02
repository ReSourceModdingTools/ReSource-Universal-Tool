#include "foundation/map_vpk_source.hpp"
#include "foundation/core.hpp"
#include "foundation/crc32.hpp"
#include "foundation/publish_rename.hpp"
#include "formats/rb_audio_zones_scripts.hpp"
#include "formats/map_scripts.hpp"
#include "formats/map_requirements.hpp"
#include "formats/map_scene_models.hpp"
#include "formats/map_audio_entities.hpp"
#include "modules/ReBuild/map_skybox.hpp"
#include "modules/ReBuild/map_skybox_compile.hpp"
#include "modules/ReBuild/map_skybox_spatial.hpp"
// Original atomic directory publication for experimental authored Apex BSPs.
#include "formats/map_bsp_job.hpp"
#include "formats/scratch.hpp"
#include "formats/map_asset_isolation_pipeline.hpp"
#include "modules/ReBuild/map_cubemap_vtf.hpp"
#include "modules/ReBuild/map_bsp_source_world_render.hpp"
#include "modules/ReBuild/map_entity_partition_header.hpp"
#include "modules/ReBuild/map_world_collision_packet.hpp"
#include "foundation/map_naming.hpp"
#include "foundation/rb_profile.hpp"
#include <charconv>
#include <bit>
#include "map_compile_visibility.hpp"
#include "rb_compile_lumps_s3.hpp"
#include "modules/ReBuild/map_spawn_profile.hpp"
#include "formats/map_project_io.hpp"
#include "modules/ReBuild/map_water_document.hpp"
#include "modules/ReBuild/map_water_compiler.hpp"
#include "modules/ReBuild/map_water_pipeline.hpp"
#include "modules/ReBuild/map_water_profile.hpp"
#include "modules/ReBuild/map_water_candidate_validate.hpp"
#include "formats/map_material_audit.hpp"
#include "modules/ReBuild/map_decal_compile.hpp"
#include "formats/map_lighting_volumes.hpp"
#include "formats/map_trigger_compile.hpp"
#include "formats/rb_triggers_profile.hpp"
#include "formats/map_places.hpp"
#include "modules/ReBuild/map_brush_models.hpp"
#include "modules/ReBuild/map_zipline.hpp"
#include "modules/ReBuild/map_geometry_transform.hpp"
#include "modules/ReBuild/map_ai_graph_bake.hpp"
#include "modules/ReBuild/map_ai_graph_entities.hpp"
#include "formats/map_navmesh.hpp"
#include "formats/rb_ai_navigation.hpp"
#include "modules/ReBuild/map_ai_graph_format.hpp"
#include "foundation/map_parallel.hpp"
#include "foundation/squirrel_compile.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cmath>
#include <charconv>
#include <fstream>
#include <functional>
#include <future>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <map>
#include <optional>
#include <set>
#include <rapidjson/document.h>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__)
#include <cerrno>
#include <fcntl.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif
namespace rsr::map::bsp
{
namespace
{
using Bytes = std::vector<std::uint8_t>;
bool present(const std::filesystem::path &p)
{
    auto status = std::filesystem::symlink_status(p);
    return status.type() != std::filesystem::file_type::not_found;
}
bool map_name(std::string_view name)
{
    return map_name_valid(name);
}
std::string quote(std::string_view text)
{
    std::ostringstream s;
    s << '"';
    for (unsigned char c : text)
    {
        if (c == '"' || c == '\\')
            s << '\\' << char(c);
        else if (c < 32)
            s << "\\u00" << std::hex << std::setw(2) << std::setfill('0') << unsigned(c) << std::dec;
        else
            s << char(c);
    }
    s << '"';
    return s.str();
}
std::string hex32(std::uint32_t n)
{
    std::ostringstream s;
    s << std::hex << std::setw(8) << std::setfill('0') << n;
    return s.str();
}
constexpr std::size_t staged_block_bytes = std::size_t(4) << 20; // work per CRC job, not a limit
void write_file(const std::filesystem::path &path, std::span<const std::uint8_t> bytes)
{
    // All names are internal known-safe relative paths in a newly owned staging
    // directory. Publication happens only after every stream is closed.
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
        throw std::runtime_error("Cannot create staged map file");
    out.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
    out.flush();
    if (!out)
        throw std::runtime_error("Cannot write/flush staged map file");
    out.close();
    if (!out)
        throw std::runtime_error("Cannot close staged map file");
}
void text_file(const std::filesystem::path &path, std::string_view text)
{
    write_file(path, {reinterpret_cast<const std::uint8_t *>(text.data()), text.size()});
}
void publish(const std::filesystem::path &stage, const std::filesystem::path &target);
struct Listed
{
    std::uint64_t bytes;
    std::string crc32;
};
std::optional<std::map<std::string, Listed>> receipt_files(const std::filesystem::path &folder);
std::string relative_name(const std::filesystem::path &file, const std::filesystem::path &folder)
{
    const auto utf8 = file.lexically_relative(folder).generic_u8string();
    return {utf8.begin(), utf8.end()};
}
// A newer build takes the place of an earlier one: everything the earlier build wrote goes, also what the newer one
// no longer has. Files no build wrote stay in the folder, and the earlier build comes back if publication fails.
void publish_over(const std::filesystem::path &stage, const std::filesystem::path &target, std::string_view map_name)
{
    std::map<std::string, Listed> written;
    if (auto files = receipt_files(target))
        written = std::move(*files);
    // The entity partitions of the map are the compiler's by name, whichever build left them.
    const auto from_build = [&](const std::string &name) {
        return name == "receipt.json" || written.contains(name) ||
               (name.starts_with(std::string(map_name) + "_") && name.ends_with(".ent") &&
                name.find('/') == std::string::npos);
    };
    auto old = stage;
    old += "-old";
    std::filesystem::rename(target, old);
    try
    {
        publish(stage, target);
    }
    catch (...)
    {
        std::error_code ec;
        std::filesystem::rename(old, target, ec);
        throw;
    }
    std::error_code ec;
    std::vector<std::filesystem::path> foreign;
    for (std::filesystem::recursive_directory_iterator item(old, ec), end; !ec && item != end; item.increment(ec))
    {
        const auto kind = item->symlink_status().type();
        if (kind != std::filesystem::file_type::directory && !from_build(relative_name(item->path(), old)))
            foreign.push_back(item->path());
    }
    bool moved = !ec;
    for (const auto &file : foreign)
    {
        const auto kept = target / file.lexically_relative(old);
        std::error_code problem;
        if (std::filesystem::exists(kept, problem))
            continue;
        std::filesystem::create_directories(kept.parent_path(), problem);
        std::filesystem::rename(file, kept, problem);
        moved &= !problem;
    }
    // A file that could not be moved back stays in the old folder.
    if (moved)
        std::filesystem::remove_all(old, ec);
}
void publish(const std::filesystem::path &stage, const std::filesystem::path &target)
{
#ifdef _WIN32
    // A directory target is never replaced: an existing file/directory/symlink wins the race. A scanner or
    // indexer holding a handle inside the fresh stage does not fail the build (published entry by entry).
    std::error_code moved;
    publish_rename(stage, target, moved);
    if (moved)
        throw std::system_error(moved, "Publish map file without replacement");
#elif defined(__linux__)
    // rename() alone may replace an empty destination directory. Require the
    // kernel no-replace primitive; fail safely if unavailable.
    constexpr unsigned no_replace = 1;
    if (::syscall(SYS_renameat2, AT_FDCWD, stage.c_str(), AT_FDCWD, target.c_str(), no_replace))
        throw std::system_error(errno, std::generic_category(), "Publish map file without replacement");
#else
    (void)stage;
    (void)target;
    throw std::runtime_error("Atomic no-replace directory publication is not implemented on this platform");
#endif
}
void validate_precache_output(const CandidatePrecacheOutput &output, std::string_view name, std::size_t effects)
{
    // Provider coverage is reported by the caller as a warning; only the generated script contract is checked here.
    if (!output.scripts_ready || output.effects != effects)
        throw std::runtime_error("Particle provider/script gate did not cover every requested effect");
    if (output.map_name != name || output.mod_id != default_map_mod_id(name))
        throw std::runtime_error("Particle callback map/mod identity differs from map file packaging");
    if (output.manifest_json.empty() || output.manifest_json.find('\0') != std::string::npos)
        throw std::runtime_error("Particle manifest is empty or contains NUL");
    if (output.files.size() != 2)
        throw std::runtime_error("Particle service must provide exactly one bounded script and compile list");
    std::set<std::string> paths;
    bool script = false, list = false;
    std::size_t bytes = 0;
    constexpr std::string_view prefix = "scripts/vscripts/resource_particles_";
    for (const auto &file : output.files)
    {
        if (!paths.insert(file.path).second)
            throw std::runtime_error("Duplicate particle generated file");
        if (file.path == "scripts/vscripts/scripts.rson")
            list = true;
        else
        {
            if (!file.path.starts_with(prefix) || !file.path.ends_with(".gnut") ||
                file.path.size() != prefix.size() + 24 + 5)
                throw std::runtime_error("Unsafe or unsupported particle generated path");
            auto hash = std::string_view(file.path).substr(prefix.size(), 24);
            if (hash.find_first_not_of("0123456789abcdef") != hash.npos)
                throw std::runtime_error("Particle filename hash is not bounded lowercase hexadecimal");
            script = true;
        }
        if (file.bytes.empty())
            throw std::runtime_error("Particle generated script is empty");
        bytes += file.bytes.size();
        for (auto c : file.bytes)
            if ((c < 32 && c != '\n' && c != '\r' && c != '\t') || c >= 127)
                throw std::runtime_error("Particle generated script is outside the supported ASCII text profile");
    }
    if (!script || !list)
        throw std::runtime_error("Particle generated output lacks script/compile list");
}
void validate_auxiliary_files(const std::vector<CandidateGeneratedFile> &files, bool assets, std::string_view mapname)
{
    // Navmesh output is 1 file per generator hull; pak output has no count bound beyond unique safe names.
    if (files.empty() || (!assets && files.size() > map_navmesh_hull_specs().size()))
        throw std::runtime_error("Generated map component file count outside bounds");
    std::set<std::string> seen;
    std::uint64_t total = 0;
    for (const auto &file : files)
    {
        const std::string prefix_text = map_layout_folder(assets ? "pakFolder" : "navmesh");
        std::string_view path = file.path, prefix = prefix_text;
        if (!path.starts_with(prefix))
            throw std::runtime_error("Generated map component has an unsafe directory");
        auto leaf = path.substr(prefix.size());
        if (leaf.empty() ||
            leaf.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") != leaf.npos ||
            leaf.find("..") != leaf.npos || !seen.insert(file.path).second)
            throw std::runtime_error("Unsafe or duplicate generated component filename");
        if (assets)
        {
            if (!leaf.ends_with(".rpak") && !leaf.ends_with(".starpak"))
                throw std::runtime_error("Unsupported isolated asset extension");
        }
        else
        {
            bool found = false;
            for (const auto &hull : map_navmesh_hull_specs())
                found |= leaf == std::string(mapname) + "_" + std::string(hull.name) + ".nm";
            if (!found)
                throw std::runtime_error("Unexpected native NavMesh basename");
        }
        if (file.bytes.empty())
            throw std::runtime_error("Generated component is empty");
        total += file.bytes.size();
    }
}
void validate_auxiliary_manifest(std::string_view manifest)
{
    if (manifest.empty() || manifest.find('\0') != manifest.npos)
        throw std::runtime_error("Generated component manifest is empty or contains NUL");
}
// The measured parts of a stage as a JSON array, each with the parts it consists of.
void write_phases(std::ostream &s, const std::vector<PhaseTiming> &phases)
{
    s << '[';
    bool comma = false;
    for (const auto &phase : phases)
    {
        if (comma)
            s << ',';
        comma = true;
        s << "{\"phase\":" << quote(phase.name) << ",\"ms\":" << std::setprecision(6) << phase.ms
          << ",\"cpu_ms\":" << std::setprecision(6) << phase.cpu_ms << ",\"calls\":" << phase.calls
          << ",\"memory_bytes\":" << phase.memory << ",\"peak_memory_bytes\":" << phase.peak_memory;
        if (!phase.parts.empty())
        {
            s << ",\"parts\":";
            write_phases(s, phase.parts);
        }
        s << '}';
    }
    s << ']';
}
std::string receipt(const CandidateJobResult &result, std::string_view name, const Container &image)
{
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << "{\"schema\":\"resource-map-bsp-candidate-v1\",\"map\":" << quote(name)
      << ",\"profile\":" << quote(result.profile)
      << ",\"bsp_version\":" << image.version << ",\"map_revision\":" << image.map_revision
      << ",\"lump_count\":" << image.max_lump + 1
      << ",\"engine_ready\":false,"
         "\"full_physics_parity\":false,\"materials_verified\":false,\"render_triangles\":"
      << result.triangles << ",\"render_meshes\":" << result.meshes << ",\"water_volumes\":" << result.water_volumes
      << ",\"static_prop_instances\":" << result.static_prop_instances
      << ",\"lighting_probes\":" << result.lighting_probes
      << ",\"static_prop_lighting_ready\":" << (result.static_prop_lighting_ready ? "true" : "false")
      << ",\"decal_triangles\":" << result.decal_triangles << ",\"decal_meshes\":" << result.decal_meshes
      << ",\"decal_render_ready\":" << (result.decal_render_ready ? "true" : "false")
      << ",\"water_collision_ready\":" << (result.water_collision_ready ? "true" : "false")
      << ",\"water_spatial_ready\":" << (result.water_spatial_ready ? "true" : "false")
      << ",\"water_render_ready\":" << (result.water_render_ready ? "true" : "false")
      << ",\"particle_effects\":" << result.particle_effects
      << ",\"particle_providers_ready\":" << (result.particle_providers_ready ? "true" : "false")
      << ",\"particle_precache_ready\":" << (result.particle_precache_ready ? "true" : "false")
      << ",\"map_mod_id\":" << quote(default_map_mod_id(name))
      << ",\"checksum_kind\":\"CRC32 IEEE; integrity only, not cryptographic\",\"files\":[";
    bool comma = false;
    for (const auto &file : result.files)
    {
        if (comma)
            s << ',';
        comma = true;
        s << "{\"name\":" << quote(file.name) << ",\"bytes\":" << file.bytes
          << ",\"crc32\":" << quote(hex32(file.crc32)) << '}';
    }
    s << "],\"stage_timings_ms\":{";
    comma = false;
    for (const auto &timing : result.stage_timings)
    {
        if (comma)
            s << ',';
        comma = true;
        s << quote(timing.first) << ':' << std::setprecision(6) << timing.second;
    }
    s << "},\"concurrent_stage_timings_ms\":{";
    comma = false;
    for (const auto &timing : result.concurrent_stage_timings)
    {
        if (comma)
            s << ',';
        comma = true;
        s << quote(timing.first) << ':' << std::setprecision(6) << timing.second;
    }
    s << "},\"staging_write_ms\":" << std::setprecision(6) << result.staging_write_ms;
    s << ",\"stage_phases\":{";
    comma = false;
    for (const auto &[stage, phases] : result.stage_phases)
    {
        if (comma)
            s << ',';
        comma = true;
        s << quote(stage) << ':';
        write_phases(s, phases);
    }
    s << '}';
    s << ",\"stage_timings_scope\":\"Before staging writes, CRC verification and "
         "publication\",\"parallel\":{\"workers\":"
      << result.parallel.workers << ",\"available_cpus\":" << result.parallel.allowed_cpus
      << ",\"clamped\":" << (result.parallel.clamped ? "true" : "false")
      << "},\"preview_backend\":" << quote(result.preview_backend) << ",\"warnings\":[";
    comma = false;
    for (const auto &warning : result.warnings)
    {
        if (comma)
            s << ',';
        comma = true;
        s << quote(warning);
    }
    s << "],\"outside_assets\":" << outside_assets_json(result.outside_assets) << ",\"isolated_assets\":" << result.isolated_assets
      << ",\"baked_lighting\":" << (result.baked_lighting ? "true" : "false")
      << ",\"lighting_samples\":" << result.lighting_samples
      << ",\"lighting_shadow_rays\":" << result.lighting_shadow_rays
      << ",\"lighting_shadowed_rays\":" << result.lighting_shadowed_rays
      << ",\"lighting_pages\":" << result.lighting_pages << ",\"lighting_workers\":" << result.lighting_parallel.workers
      << ",\"lighting_reused\":" << (result.lighting_reused ? "true" : "false")
      << ",\"navmesh_workers\":" << result.navmesh_parallel.workers << ",\"navmesh_hulls\":" << result.navmesh_hulls
      << ",\"navmesh_tiles\":" << result.navmesh_tiles << ",\"navmesh_polygons\":" << result.navmesh_polygons
      << ",\"navmesh_islands\":" << result.navmesh_islands << ",\"navmesh_backend\":" << quote(result.navmesh_backend)
      << ",\"ai_graph_ready\":" << (result.ai_graph_ready ? "true" : "false")
      << ",\"ai_graph_nodes\":" << result.ai_graph_nodes << ",\"ai_graph_links\":" << result.ai_graph_links
      << ",\"ai_graph_traverses\":" << result.ai_graph_traverses << ",\"ai_graph_hints\":" << result.ai_graph_hints
      << ",\"ai_graph_profile\":" << quote(result.ai_graph_profile)
      << ",\"ai_graph_map_files_crc\":" << quote(hex32(result.ai_graph_map_files_crc))
      << ",\"ai_graph_navmesh_crc\":" << quote(hex32(result.ai_graph_navmesh_crc)) << ",\"stages\":[";
    comma = false;
    for (const auto &timing : result.stage_timings)
    {
        if (comma)
            s << ',';
        comma = true;
        s << quote(timing.first);
    }
    s << "],\"diagnostics\":[";
    comma = false;
    for (const auto &diagnostic : result.diagnostics)
    {
        if (comma)
            s << ',';
        comma = true;
        s << "{\"severity\":" << quote(diagnostic.severity == CompileDiagnostic::Severity::Error ? "error" : "warning")
          << ",\"object\":" << diagnostic.object << ",\"message\":" << quote(diagnostic.message) << '}';
    }
    s << "],\"receipt_self_hashed\":false}\n";
    return s.str();
}
}
bool assemble_candidate_ai_graph_entities(const Container &image, std::span<const EntitySidecar> sidecars,
                                          std::string &output, std::string &error)
{
    error.clear();
    try
    {
        std::string staged;
        auto append = [&](std::span<const std::uint8_t> bytes) {
            while (!bytes.empty() && bytes.back() == 0)
                bytes = bytes.first(bytes.size() - 1);
            if (std::find(bytes.begin(), bytes.end(), 0) != bytes.end())
                throw std::runtime_error("AI graph entity body contains embedded NUL");
            staged.append(reinterpret_cast<const char *>(bytes.data()), bytes.size());
        };
        if (image.lumps[0].bytes.empty() || image.lumps[0].bytes.back() != 0)
            throw std::runtime_error("AI graph requires a terminated emitted BSP entity body");
        append(image.lumps[0].bytes);
        const auto &descriptor = image.lumps[0x18].bytes;
        if (descriptor.empty() || descriptor.back() != 0 ||
            std::find(descriptor.begin(), descriptor.end() - 1, 0) != descriptor.end() - 1)
            throw std::runtime_error("AI graph entity partition descriptor is invalid");
        std::istringstream input(std::string(descriptor.begin(), descriptor.end() - 1));
        std::string token;
        if (!(input >> token) || token != "01*")
            throw std::runtime_error("AI graph entity partition version is unsupported");
        std::set<std::string> listed;
        std::vector<bool> used(sidecars.size());
        while (input >> token)
        {
            if (!(!token.empty() &&
                  token.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") == std::string::npos) ||
                !listed.insert(token).second)
                throw std::runtime_error("AI graph entity partition name is unsupported or repeated");
            auto suffix = "_" + token + ".ent";
            std::size_t match = sidecars.size();
            for (std::size_t i = 0; i < sidecars.size(); ++i)
                if (sidecars[i].suffix.ends_with(suffix))
                {
                    if (match != sidecars.size())
                        throw std::runtime_error("AI graph entity partition has duplicate sidecars");
                    match = i;
                }
            if (match == sidecars.size())
                throw std::runtime_error("AI graph entity partition sidecar is missing");
            used[match] = true;
            const auto &bytes = sidecars[match].bytes;
            const auto header = read_entity_partition_header(bytes);
            const auto &models = image.lumps[0x0e].bytes;
            if (!header || bytes.size() <= header->bytes || bytes.back() != 0)
                throw std::runtime_error("AI graph partition header is not one the game reads");
            if (header->num_models && !models.empty() && std::size_t(*header->num_models) != leading_model_rows(models))
                throw std::runtime_error("AI graph partition header has another model count than the map");
            append(std::span<const std::uint8_t>(bytes).subspan(header->bytes));
        }
        if (std::any_of(used.begin(), used.end(), [](bool value) { return !value; }))
            throw std::runtime_error("AI graph assembly received an unlisted entity partition");
        output = std::move(staged);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
namespace
{
const CandidateGeneratedFile &graph_large_navmesh(const CandidateNavmeshOutput &navigation, std::string_view mapname)
{
    if (navigation.hulls != navigation.files.size() || !navigation.hulls || navigation.hulls > 5)
        throw std::runtime_error("AI graph requires matching generated navigation files/counts");
    const CandidateGeneratedFile *large = nullptr;
    for (const auto &file : navigation.files)
        if (file.path == map_ai_graph_navmesh_path(mapname))
        {
            if (large)
                throw std::runtime_error("AI graph received duplicate Large NavMesh");
            large = &file;
        }
    if (!large)
        throw std::runtime_error("AI graph requires a generated matching Large NavMesh");
    return *large;
}
std::string ai_graph_manifest(const CandidateAiGraphOutput &graph, std::string_view mapname, std::uint32_t revision)
{
    std::ostringstream s;
    s << "{\"schema\":\"resource-map-ai-graph-v1\",\"map\":" << quote(mapname)
      << ",\"profile\":" << quote(graph.profile) << ",\"version\":57,\"map_revision\":" << revision
      << ",\"nodes\":" << graph.nodes << ",\"links\":" << graph.links << ",\"traverses\":" << graph.traverses
      << ",\"hints\":" << graph.hints << ",\"map_files_crc\":" << quote(hex32(graph.map_files_crc))
      << ",\"navmesh_crc\":" << quote(hex32(graph.navmesh_crc))
      << ",\"graph\":" << quote(map_layout_path("aiGraph", mapname))
      << ",\"large_navmesh\":" << quote(map_ai_graph_navmesh_path(mapname)) << ",\"bytes\":" << graph.bytes.size()
      << ",\"crc32\":" << quote(hex32(crc32_of(graph.bytes))) << ",\"engine_ready\":false}\n";
    return s.str();
}
// Independently admit the runtime cover schema after auditing its exact bytes.
// A CRC match proves identity, not that a custom callback supplied safe fields.
void validate_cover_entity(const AiGraphEntityRecord &entity)
{
    bool origin = false;
    std::set<std::string> seen;
    for (const auto &[key, value] : entity.fields)
    {
        if (!seen.insert(key).second)
            throw std::runtime_error("AI graph cover entity has duplicate fields");
        if (key == "classname")
            continue;
        if (key == "origin" || key == "angles")
        {
            std::istringstream input(value);
            input.imbue(std::locale::classic());
            double x{}, y{}, z{};
            std::string extra;
            if (!(input >> x >> y >> z) || (input >> extra))
                throw std::runtime_error("AI graph cover vector requires exactly three finite numeric components");
            double bound = key == "origin" ? ai_navigation_profile().extent : 360.;
            for (double number : {x, y, z})
                if (!std::isfinite(number) || std::abs(number) > bound)
                    throw std::runtime_error("AI graph cover origin/angles exceed finite profile bounds");
            if (key == "origin")
                origin = true;
        }
        else if (key == "targetname")
        {
            if (value.empty() || value.size() > 128 ||
                value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") !=
                    std::string::npos)
                throw std::runtime_error("AI graph cover targetname must be a bounded identifier");
        }
        else
            throw std::runtime_error("AI graph cover entity contains an unsupported field: " + key);
    }
    if (!origin)
        throw std::runtime_error("AI graph cover entity requires an explicit finite origin");
}
}
bool validate_candidate_ai_graph(const Container &image, std::span<const EntitySidecar> sidecars,
                                 const CandidateNavmeshOutput &navigation, std::string_view mapname,
                                 const CandidateAiGraphOutput &graph, std::string &error,
                                 const std::atomic_bool *cancel)
{
    error.clear();
    try
    {
        if (cancel && cancel->load(std::memory_order_relaxed))
            throw std::runtime_error("AI graph validation canceled");
        const bool scripted = graph.profile == "s3-scripted-ai-graph-v3";
        const bool expanded = scripted || graph.profile == "s3-authored-ai-graph-v2";
        if (!map_name(mapname) || (!expanded && graph.profile != "s3-manual-cover-stand-crouch-vantage-v1"))
            throw std::runtime_error("AI graph map name or measured authoring profile is unsupported");
        if (graph.bytes.empty() || graph.manifest_json.find('\0') != std::string::npos)
            throw std::runtime_error("AI graph callback output is empty or contains NUL");
        for (const auto &warning : graph.warnings)
            if (warning.find('\0') != std::string::npos)
                throw std::runtime_error("AI graph warning contains NUL");
        const auto &large = graph_large_navmesh(navigation, mapname);
        if (large.bytes.empty())
            throw std::runtime_error("AI graph Large NavMesh is empty");
        NavHullOutput parsed_nav;
        if (!validate_map_navmesh(large.bytes, parsed_nav, error, cancel) || parsed_nav.hull != NavHull::Large ||
            parsed_nav.name != "large")
            throw std::runtime_error(error.empty() ? "AI graph navigation does not encode the Large hull" : error);
        AiGraphReadback readback;
        if (!validate_ai_graph_bytes(graph.bytes, readback, error))
            throw std::runtime_error(error);
        if (readback.map_revision != image.map_revision || !readback.navmesh_crc ||
            *readback.navmesh_crc != crc32_of(large.bytes) || graph.navmesh_crc != *readback.navmesh_crc ||
            graph.map_files_crc != readback.map_files_crc || (!scripted && readback.compatibility != -1))
            throw std::runtime_error(
                "AI graph revision, SDK Large CRC footer or script version does not match the map file");
        std::size_t nodes = 0, hints = 0, links = 0, traverses = 0;
        for (const auto &section : readback.sections)
        {
            if (section.name == "path_nodes")
                nodes = section.count;
            else if (section.name == "path_links")
                links = section.count;
            else if (section.name == "traverses")
                traverses = section.count;
            else if (scripted && section.name == "script_nodes")
                continue;
            else if (section.name == "editor_ids")
                continue; // native parser reads one per path node
            else if (section.name == "hints" || section.name.starts_with("hull_"))
            {
                if (section.name == "hints")
                    hints = section.count;
                for (std::size_t i = section.offset; i < section.offset + section.bytes; ++i)
                    if (graph.bytes[i])
                        throw std::runtime_error("Authored graph expects initial hint state and empty hull analysis");
            }
            else if (section.name != "header" && section.name != "compatibility" && section.name != "navmesh_crc" &&
                     section.count)
                throw std::runtime_error("Authored graph contains unsupported script or cluster analysis");
        }
        if ((!expanded && (nodes || links || traverses)) || graph.nodes != nodes || graph.links != links ||
            graph.traverses != traverses || graph.hints != hints)
            throw std::runtime_error("AI graph counts differ from the selected profile or native bytes");
        std::string entities;
        if (!assemble_candidate_ai_graph_entities(image, sidecars, entities, error))
            throw std::runtime_error(error);
        AiGraphEntityAudit audit;
        if (!audit_ai_graph_entities({reinterpret_cast<const std::uint8_t *>(entities.data()), entities.size()}, 0,
                                     audit, error))
            throw std::runtime_error(error);
        if (audit.crc != readback.map_files_crc)
            throw std::runtime_error("AI graph map-files CRC does not match the exact emitted entity stream");
        std::size_t authored_nodes = 0, authored_hints = 0, authored_links = 0, authored_traverses = 0;
        for (const auto &entity : audit.entities)
        {
            auto kind = entity.classname;
            std::transform(kind.begin(), kind.end(), kind.begin(),
                           [](unsigned char c) { return char(std::tolower(c)); });
            if (!kind.starts_with("info_node") && kind != "info_hint" && kind != "traverse")
                continue;
            const auto *point = ai_graph_point_profile(kind);
            if (!point || !entity.checksummed || entity.classname != kind)
                throw std::runtime_error("AI graph cannot bind entity " + entity.classname);
            if (expanded && point->node)
            {
                for (auto key : {"origin", "angles"})
                {
                    auto raw = entity.field(key);
                    if (raw.empty() && std::string_view(key) == "angles")
                        continue;
                    std::istringstream input{std::string(raw)};
                    input.imbue(std::locale::classic());
                    double x{}, y{}, z{};
                    std::string extra;
                    if (!(input >> x >> y >> z) || (input >> extra))
                        throw std::runtime_error("Invalid emitted AI node vector");
                    for (double n : {x, y, z})
                        if (!std::isfinite(n) || std::abs(n) > (std::string_view(key) == "angles" ? 360. : 1e6))
                            throw std::runtime_error("Emitted AI vector out of bounds");
                }
                for (auto key : {"nodeid", "hinttype"})
                {
                    auto raw = entity.field(key);
                    if (raw.empty())
                        continue;
                    int value{};
                    auto end = raw.data() + raw.size();
                    auto parsed = std::from_chars(raw.data(), end, value);
                    if (parsed.ec != std::errc{} || parsed.ptr != end ||
                        (std::string_view(key) == "nodeid" ? value < -1 : (value < -32768 || value > 32767)))
                        throw std::runtime_error("Invalid emitted AI node or hint ID");
                }
            }
            if (!expanded)
            {
                if (kind != "info_node_cover_stand" && kind != "info_node_cover_crouch" &&
                    kind != "info_node_cover_vantage")
                    throw std::runtime_error("Entity requires the expanded AI graph profile: " + kind);
                validate_cover_entity(entity);
            }
            authored_nodes += expanded && point->node;
            authored_hints += expanded ? ai_graph_has_hint(entity) : point->hint;
            authored_links += kind == "info_node_link";
            authored_traverses += kind == "traverse";
        }
        if (authored_nodes != nodes || authored_hints != hints || authored_links > links ||
            authored_traverses != traverses)
            throw std::runtime_error("AI graph counts differ from emitted nodes, hints, links or traverses");
        if (cancel && cancel->load(std::memory_order_relaxed))
            throw std::runtime_error("AI graph validation canceled");
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
static void append_script_nodes(const Document &source, CandidateAiGraphOutput &output, std::string &error)
{
    AiGraph graph;
    for (const auto &entity : source.entities)
    {
        if (lower(entity.property("classname")) != ain_format().script_node_class)
            continue;
        auto number = [&](const char *key, auto &value) {
            auto raw = entity.property(key);
            if (raw.empty())
                return;
            auto end = raw.data() + raw.size();
            auto parsed = std::from_chars(raw.data(), end, value);
            if (parsed.ec != std::errc{} || parsed.ptr != end)
                throw std::runtime_error("Invalid AIN script node data");
        };
        std::int32_t version = -1;
        std::uint64_t bits{};
        number("script_version", version);
        number("script_bits", bits);
        if (graph.script_nodes.empty())
        {
            if (!parse_ai_graph(output.bytes, graph, error))
                throw std::runtime_error(error);
            graph.compatibility = version;
        }
        if (version != graph.compatibility)
            throw std::runtime_error("AIN script nodes must share the same script version");
        auto origin = entity.origin();
        for (double v : {origin.x, origin.y, origin.z})
        {
            auto word = std::bit_cast<std::uint32_t>(static_cast<float>(v));
            for (unsigned shift = 0; shift < 32; shift += 8)
                graph.script_nodes.push_back(static_cast<std::uint8_t>(word >> shift));
        }
        for (unsigned shift = 0; shift < 64; shift += 8)
            graph.script_nodes.push_back(static_cast<std::uint8_t>(bits >> shift));
    }
    if (graph.script_nodes.empty())
        return;
    output.profile = "s3-scripted-ai-graph-v3";
    if (!encode_ai_graph(graph, output.bytes, error))
        throw std::runtime_error(error);
    output.warnings = {"Script nodes retain authored order and data. A compatible map script is required."};
}
CandidateAiGraphCallback make_candidate_ai_graph_callback()
{
    return [](const Document &source, const Document &, const Container &image, std::span<const EntitySidecar> sidecars,
              const CandidateNavmeshOutput &navigation, std::string_view mapname, CandidateAiGraphOutput &output,
              std::string &error, const std::atomic_bool *cancel) {
        try
        {
            if (cancel && cancel->load(std::memory_order_relaxed))
            {
                error = "AI graph bake canceled";
                return false;
            }
            std::string entities;
            if (!assemble_candidate_ai_graph_entities(image, sidecars, entities, error))
                return false;
            const auto &large = graph_large_navmesh(navigation, mapname);
            CandidateAiGraphOutput next;
            AiCoverBakeStats stats;
            if (!bake_manual_cover_graph(entities, large.bytes, image.map_revision, next.bytes, stats, error, cancel,
                                         &image))
                return false;
            next.profile = stats.profile;
            next.nodes = stats.path_nodes;
            next.links = stats.path_links;
            next.traverses = stats.traverses;
            next.hints = stats.cover_hints;
            next.map_files_crc = stats.map_files_crc;
            next.navmesh_crc = stats.navmesh_crc;
            if (next.profile == "s3-authored-ai-graph-v2")
                next.warnings = {
                    "Baked authored nodes, explicit and generated links, traverses and hints. Air links use collision "
                    "checks. Tactical clusters and script analysis remain unavailable. Native NPC use remains "
                    "unverified."};
            else
                next.warnings = {
                    "Measured manual stand/crouch/vantage cover graph emitted; automatic path, flight, tactical and "
                    "script analysis are not generated. Native NPC use remains unverified."};
            append_script_nodes(source, next, error);
            if (!validate_candidate_ai_graph(image, sidecars, navigation, mapname, next, error, cancel))
                return false;
            next.manifest_json = ai_graph_manifest(next, mapname, image.map_revision);
            output = std::move(next);
            return true;
        }
        catch (const std::exception &e)
        {
            error = e.what();
            return false;
        }
    };
}
std::string default_map_mod_id(std::string_view name)
{
    if (!map_name(name))
        throw std::runtime_error(map_name_problem(name));
    // The SDK accepts only letters, periods and underscores in mod IDs.
    // A period escapes each decimal digit. Map filenames never contain periods.
    std::string id = "ReSource.Map.";
    for (char c : name)
    {
        if (c >= '0' && c <= '9')
        {
            id += '.';
            id += char('a' + (c - '0'));
        }
        else
            id += c;
    }
    if (id.size() <= 64)
        return id;
    std::uint64_t hash = 14695981039346656037ull;
    for (unsigned char c : name)
    {
        hash ^= c;
        hash *= 1099511628211ull;
    }
    id.resize(45);
    id += "..";
    for (int shift = 60; shift >= 0; shift -= 4)
        id += char('a' + ((hash >> shift) & 15));
    return id;
}
bool previous_build(const std::filesystem::path &folder, std::string_view map_name)
{
    std::error_code ec;
    if (std::filesystem::symlink_status(folder, ec).type() != std::filesystem::file_type::directory)
        return false;
    const auto head = R"({"schema":"resource-map-bsp-candidate-v1","map":")" + std::string(map_name) + '"';
    std::string read(head.size(), '\0');
    std::ifstream receipt(folder / "receipt.json", std::ios::binary);
    return receipt.read(read.data(), std::streamsize(read.size())) && read == head;
}
namespace
{
// The files the receipt of a build lists, by their name in its folder.
std::optional<std::map<std::string, Listed>> receipt_files(const std::filesystem::path &folder)
{
    const auto text = read_file(folder / "receipt.json");
    rapidjson::Document receipt;
    receipt.Parse(reinterpret_cast<const char *>(text.data()), text.size());
    if (receipt.HasParseError() || !receipt.IsObject())
        return {};
    const auto rows = receipt.FindMember("files");
    if (rows == receipt.MemberEnd() || !rows->value.IsArray())
        return {};
    std::map<std::string, Listed> listed;
    for (const auto &row : rows->value.GetArray())
    {
        if (!row.IsObject())
            return {};
        const auto name = row.FindMember("name"), bytes = row.FindMember("bytes"), crc = row.FindMember("crc32");
        if (name == row.MemberEnd() || !name->value.IsString() || bytes == row.MemberEnd() ||
            !bytes->value.IsUint64() || crc == row.MemberEnd() || !crc->value.IsString())
            return {};
        listed[name->value.GetString()] = {bytes->value.GetUint64(), crc->value.GetString()};
    }
    return listed;
}
// True when the folder holds only the files its receipt lists, byte for byte as the build wrote them.
bool untouched_build(const std::filesystem::path &folder)
{
    const auto read = receipt_files(folder);
    if (!read)
        return false;
    const auto &listed = *read;
    std::vector<std::pair<std::filesystem::path, Listed>> files;
    for (const auto &item : std::filesystem::recursive_directory_iterator(folder))
    {
        const auto kind = item.symlink_status().type();
        if (kind == std::filesystem::file_type::directory)
            continue;
        const auto name = relative_name(item.path(), folder);
        if (name == "receipt.json")
            continue;
        const auto row = listed.find(name);
        if (kind != std::filesystem::file_type::regular || row == listed.end() || row->second.bytes != item.file_size())
            return false;
        files.emplace_back(item.path(), row->second);
    }
    if (files.size() != listed.size())
        return false;
    std::atomic<bool> same{true};
    map_parallel_for(files.size(), {}, [&](std::size_t i) {
        std::ifstream in(files[i].first, std::ios::binary);
        Bytes block(staged_block_bytes);
        std::uint32_t crc = 0;
        for (auto left = files[i].second.bytes; left && same.load(std::memory_order_relaxed);)
        {
            const auto take = std::size_t(std::min<std::uint64_t>(left, block.size()));
            if (!in.read(reinterpret_cast<char *>(block.data()), std::streamsize(take)))
            {
                same = false;
                return;
            }
            crc = crc32_of(std::span(block).first(take), crc);
            left -= take;
        }
        if (hex32(crc) != files[i].second.crc32)
            same = false;
    });
    return same;
}
}
void remove_superseded_builds(const std::filesystem::path &published, std::string_view map_name,
                              const std::filesystem::path &open_file, std::vector<std::string> &warnings)
{
    const auto parent = published.parent_path();
    const auto text = [](const std::filesystem::path &path) {
        const auto utf8 = path.u8string();
        return std::string(utf8.begin(), utf8.end());
    };
    const auto numbered = [&](std::string_view leaf) {
        if (!leaf.starts_with(map_name))
            return false;
        leaf.remove_prefix(map_name.size());
        return leaf.empty() || (leaf.size() > 1 && leaf.front() == '_' &&
                                leaf.find_first_not_of("0123456789", 1) == leaf.npos);
    };
    std::error_code ec;
    std::vector<std::filesystem::path> earlier;
    for (std::filesystem::directory_iterator item(parent, ec), end; !ec && item != end; item.increment(ec))
    {
        const auto leaf = text(item->path().filename());
        const bool stage = leaf.starts_with(".resource-bsp-stage-");
        if (item->path().filename() != published.filename() && (stage || numbered(leaf)) &&
            previous_build(item->path(), map_name))
            earlier.push_back(item->path());
    }
    for (const auto &folder : earlier)
        try
        {
            std::error_code none;
            if (!open_file.empty() && std::filesystem::equivalent(open_file.parent_path(), folder, none))
                continue;
            if (untouched_build(folder))
                std::filesystem::remove_all(folder);
            else
                warnings.push_back("Earlier build kept because its files were changed: " + text(folder));
        }
        catch (const std::exception &problem)
        {
            warnings.push_back("Earlier build could not be removed from " + text(folder) + ": " + problem.what());
        }
}
// Puts the light of every placed model where the game looks for it: the model's own lighting origin, turned and scaled
// with the entity. Static props keep an authored lighting origin (collect_static_props stores the prop's origin when
// there is none). Returns the models that are not static props. stand gets the static props that stay in place, which
// block light and send it on.
static std::vector<CompileLightSpace> place_model_lighting(const Document &document,
                                                           std::span<const ModelLighting> models,
                                                           std::span<const CompileModelSurface> surfaces,
                                                           StaticPropDictionary &props,
                                                           std::vector<CompileModelInstance> &stand)
{
    std::map<std::string_view, std::uint32_t> shapes;
    for (std::size_t i = 0; i < surfaces.size(); ++i)
        if (!surfaces[i].triangles.empty())
            shapes.emplace(surfaces[i].model, std::uint32_t(i));
    std::map<std::string_view, const ModelLighting *> known;
    for (const auto &model : models)
        known.emplace(model.model, &model);
    std::map<ObjectId, StaticPropInstance *> rows;
    for (auto &prop : props.instances)
        rows.emplace(prop.entity, &prop);
    const auto finite = [](Vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
    std::vector<CompileLightSpace> placed;
    for (const auto &entity : document.entities)
    {
        const std::string name(entity.property("model"));
        const auto found = known.find(name);
        if (found == known.end())
            continue;
        const auto row = rows.find(entity.id);
        double scale = 1;
        if (row != rows.end())
            scale = row->second->scale;
        else
        {
            const std::string text(entity.property("modelscale"));
            double value = 0;
            if (std::from_chars(text.data(), text.data() + text.size(), value).ec == std::errc{} &&
                std::isfinite(value) && value > 0)
                scale = value;
        }
        const auto axes = entity_axes(entity);
        const auto at = entity.origin();
        const auto &model = *found->second;
        const auto world = [&](Vec3 v) { return at + (axes[0] * v.x + axes[1] * v.y + axes[2] * v.z) * scale; };
        const auto half = (model.bounds.maximum - model.bounds.minimum) * (.5 * scale);
        CompileLightSpace space{world(model.origin),
                                world((model.bounds.minimum + model.bounds.maximum) * .5),
                                {axes[0] * half.x, axes[1] * half.y, axes[2] * half.z}};
        if (!finite(space.origin) || !finite(space.center) || !finite(half))
            continue; // an unreadable placement is reported where the entity is written
        if (row == rows.end())
        {
            placed.push_back(space);
            continue;
        }
        auto &prop = *row->second;
        if (const auto shape = shapes.find(prop.model); shape != shapes.end() && !prop.parent_model && !prop.parent_entity)
        {
            CompileModelInstance instance{prop.entity, shape->second, prop.skin, at, axes, scale};
            for (std::size_t c = 0; c < 3; ++c)
            {
                const double value = prop.tint[c] / 255.;
                instance.tint[c] = float(value <= .04045 ? value / 12.92 : std::pow((value + .055) / 1.055, 2.4));
            }
            stand.push_back(instance);
        }
        if (prop.lighting_origin.x == prop.origin.x && prop.lighting_origin.y == prop.origin.y &&
            prop.lighting_origin.z == prop.origin.z)
            prop.lighting_origin = space.origin;
        prop.light_space = space;
    }
    return placed;
}
bool compile_candidate(const Document &project, const std::filesystem::path &fresh_output_dir,
                       std::string_view mp_name, CandidateJobResult &result, std::string &error,
                       CandidateJobOptions job_options)
{
    // The isolation and precache stages read the same provider packages: opened once, closed when the build ends.
    const DocumentProvidersHold providers_hold;
    result = {};
    result.stage = "Preflight";
    result.profile = "s3-unlit-float-triangle-collision-experimental";
    error.clear();
    // warnings = every note (receipt); diagnostics = what the build panel always shows. Data-derived warnings
    // (producer alerts) get severity Warning there, so they are never only in the collapsed details.
    const auto alert = [&](std::string text, ObjectId object = {}) {
        result.warnings.push_back(text);
        result.diagnostics.push_back({CompileDiagnostic::Severity::Warning, object, std::move(text)});
    };
    const auto raise = [&](const std::vector<std::string> &alerts) {
        for (const auto &text : alerts)
            result.diagnostics.push_back({CompileDiagnostic::Severity::Warning, ObjectId{}, text});
    };
    result.warnings = {
        "Experimental offline authored map file; no engine load or gameplay acceptance has occurred.",
        "engine_ready=false and full_physics_parity=false; this is not a playable-map claim.",
        "Unlit world rendering only; baked lightmaps, probes, shadows and reflection cubemaps are not emitted.",
        "Single-cell visibility supports at most 255 meshes; all world meshes are visible, with no portal/occlusion "
        "partitioning.",
        "Collision uses the supported float triangle profile; full convex/heightfield physics and runtime surface "
        "identity remain unverified.",
        "Native world lookup requests type7 (_wldc) materials even with unlit vertices; providers, shader "
        "compatibility and runtime residency remain unverified.",
        "One world model and supported point entities; static props admit only validated opaque noncolliding "
        "unparented instances. Brush submodels and engine cubemaps remain unsupported.",
        "This build writes 1 version 47 .bsp with all lumps inside it, uncompressed. RUT can also read and write split "
        "maps (.bsp_lump files) of this format.",
        "CRC32 detects ordinary data changes; it is not an authenticity or cryptographic hash guarantee."};
    using Clock = std::chrono::steady_clock;
    const auto place = rsr::job_log::here; // work beside the stages belongs to the job, not to 1 of them
    Clock::time_point stage_started{};
    const char *measured_stage = nullptr;
    std::optional<rsr::job_log::Item> stage_item; // stages differ too much to compare their times
    std::size_t told = result.warnings.size();    // the notes above are the same for every map
    auto finish_stage = [&]() {
        for (told = std::min(told, result.warnings.size()); told < result.warnings.size(); ++told)
            rsr::job_log::warn(result.warnings[told]);
        stage_item.reset();
        if (measured_stage)
        {
            auto now = Clock::now();
            result.stage_timings.emplace_back(measured_stage,
                                              std::chrono::duration<double, std::milli>(now - stage_started).count());
            measured_stage = nullptr;
        }
    };
    auto begin_stage = [&](const char *name) {
        finish_stage();
        result.stage = name;
        stage_started = Clock::now();
        measured_stage = name;
        stage_item.emplace("stage", name, false, false);
        if (job_options.on_stage)
            job_options.on_stage(result.stage_timings.size() + 1, name);
    };
    try
    {
        auto cancelled = [&]() {
            if (job_options.cancel && job_options.cancel->load(std::memory_order_relaxed))
                throw std::runtime_error("Map build cancelled before publication");
        };
        cancelled();
        if (job_options.parallel_memory_budget < map_parallel_min_memory ||
            job_options.parallel_memory_budget > map_parallel_max_memory)
            throw std::runtime_error("Parallel staging budget must be at least 1 MiB and fit installed memory");
        if (job_options.ai_graph && !job_options.navmesh)
            throw std::runtime_error("AI graph generation requires generated Large NavMesh output");
        if (!map_name(mp_name))
            throw std::runtime_error(map_name_problem(mp_name));
        if (fresh_output_dir.empty() || fresh_output_dir.filename().empty() || fresh_output_dir.filename() == "." ||
            fresh_output_dir.filename() == "..")
            throw std::runtime_error("Map file output must name a fresh directory");
        auto parent = fresh_output_dir.parent_path();
        if (parent.empty())
            parent = ".";
        parent = std::filesystem::canonical(parent);
        if (!std::filesystem::is_directory(parent))
            throw std::runtime_error("Map file parent must be an existing directory");
        auto target = parent / fresh_output_dir.filename();
        result.output_dir = target;
        if (present(target) && !previous_build(target, mp_name))
            throw std::runtime_error("Map file output already exists; no files were replaced");
        static std::atomic<std::uint64_t> serial{};
        auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        bool reserved = false;
        while (!reserved)
        {
            auto stage = parent / (".resource-bsp-stage-" + std::to_string(stamp) + "-" + std::to_string(++serial));
            if (std::filesystem::create_directory(stage))
            {
                result.retained_staging = stage;
                own_scratch(stage);
                reserved = true;
            }
        }
        if (!reserved)
            throw std::runtime_error("Cannot reserve owned map file staging directory");
        begin_stage("SkyRegionPreflight");
        std::vector<PhaseTiming> preflight_phases, event_phases;
        PhaseClock preflight{preflight_phases};
        // Scenes get the installed models of their characters in this build only; the project keeps its text.
        std::vector<std::pair<ObjectId, std::string>> scene_warnings;
        // The catalog of the game's scripts reads nothing of the map, so it is made while the scenes get their models.
        auto script_catalog = rsr::map::map_async([] { return map_scripts::shipped_catalog(); });
        auto scene_models = installed_scene_models(job_options.cancel, std::string(mp_name));
        preflight.mark("installed scene models");
        const auto cast = with_scene_models(project, scene_models, scene_warnings);
        for (auto &[object, text] : scene_warnings)
            alert(std::move(text), object);
        const Document &document = cast ? *cast : project;
        preflight.mark("scene casting");
        SkyStaticCompilePlan sky;
        std::vector<std::pair<ObjectId, std::string>> sky_warnings;
        if (!prepare_projected_sky_static_compile(document, sky, error, &sky_warnings))
        {
            const auto object = document.projected_sky.objects.empty() ? document.projected_sky.camera
                                                                       : document.projected_sky.objects.front();
            result.diagnostics.push_back({CompileDiagnostic::Severity::Error, object, error});
            throw std::runtime_error(error);
        }
        for (auto &[object, text] : sky_warnings)
            alert(std::move(text), object);
        sky_warnings.clear();
        preflight.mark("projected sky");
        const auto zone_files = audio_zones::compile(document, mp_name);
        preflight.mark("audio zones");
        // The map's own scripts (scripts/levels/<map>.rson, shipped layout); empty for maps without any.
        std::vector<std::pair<ObjectId, std::string>> script_warnings;
        const auto catalog = script_catalog.get();
        preflight.mark("catalog of the game's scripts");
        auto script_files = map_scripts::compile(document, mp_name, catalog.get(), &script_warnings);
        for (auto &[object, text] : script_warnings)
            alert(std::move(text), object);
        preflight.mark("map scripts");
        result.stage_phases.emplace_back("SkyRegionPreflight", std::move(preflight_phases));
        // Side jobs: work that reads only what no later stage changes, and writes only its own output, runs beside the
        // stages that do not read that output, as NavMesh does. Its report lines stay where the serial order had them:
        // the place is noted when the job starts, and every line added while a SerialOrder lives moves to that place,
        // ahead of the lines later stages added meanwhile.
        struct SerialOrder
        {
            struct Place
            {
                std::size_t warnings{}, diagnostics{};
            };
            CandidateJobResult &report;
            Place place, end;
            SerialOrder(CandidateJobResult &into, Place noted)
                : report(into), place(noted), end{into.warnings.size(), into.diagnostics.size()}
            {
                if (place.warnings > end.warnings || place.diagnostics > end.diagnostics)
                    throw std::logic_error("Build report lines were removed while a side job ran");
            }
            ~SerialOrder()
            {
                std::rotate(report.warnings.begin() + std::ptrdiff_t(place.warnings),
                            report.warnings.begin() + std::ptrdiff_t(end.warnings), report.warnings.end());
                std::rotate(report.diagnostics.begin() + std::ptrdiff_t(place.diagnostics),
                            report.diagnostics.begin() + std::ptrdiff_t(end.diagnostics), report.diagnostics.end());
            }
        };
        // Wall time of a side job, also when it ends by throwing.
        struct Stopwatch
        {
            Clock::time_point started;
            double &ms;
            ~Stopwatch() { ms = std::chrono::duration<double, std::milli>(Clock::now() - started).count(); }
        };
        // Runs when the build leaves this scope. A build that ends before a join still waits for the side job and adds
        // its lines in their place; the error that ended the build stays the reported one.
        struct Reap
        {
            std::function<void()> run;
            ~Reap()
            {
                try
                {
                    run();
                }
                catch (...)
                { /* the build already ends with an earlier error */
                }
            }
        };
        // The audio event check and the animation event names read only the document, the map's scripts and the
        // installed game, so both run beside the stages up to EventNames, which joins them. AudioEvents is the check's
        // name among the concurrent timings; it has no stage of its own.
        std::vector<std::pair<ObjectId, std::string>> silent_events;
        std::set<map_scripts::EventName> event_names;
        std::vector<std::string> unread_events;
        std::atomic_bool events_cancel{false};
        double silent_events_ms = 0, event_names_ms = 0;
        const SerialOrder::Place silent_events_place{result.warnings.size(), result.diagnostics.size()};
        rsr::map::Task<void> silent_events_job, event_names_job;
        // Waits for the check and adds its warnings where SkyRegionPreflight added them.
        const auto place_silent_events = [&] {
            if (!silent_events_job.valid())
                return;
            auto finished = std::move(silent_events_job);
            rsr::job_log::result_of(finished);
            result.concurrent_stage_timings.emplace_back("AudioEvents", silent_events_ms);
            const SerialOrder lines(result, silent_events_place);
            for (auto &[object, text] : silent_events)
                alert(std::move(text), object);
        };
        const Reap preflight_reap{[&] {
            events_cancel.store(true, std::memory_order_relaxed);
            if (event_names_job.valid())
                event_names_job.wait();
            place_silent_events();
        }};
        silent_events_job = rsr::map::map_async([&] {
            const rsr::job_log::Bind bound(place);
            const rsr::job_log::Item task("task", "SilentEvents", false, false);
            const Stopwatch watch{Clock::now(), silent_events_ms};
            silent_events = silent_audio_event_warnings(document);
        });
        event_names_job = rsr::map::map_async([&] {
            const rsr::job_log::Bind bound(place);
            const rsr::job_log::Item task("task", "EventNames", false, false);
            const Stopwatch watch{Clock::now(), event_names_ms};
            PhaseClock clock{event_phases};
            const auto npc_models = installed_npc_models(&events_cancel, std::string(mp_name));
            clock.mark("installed characters");
            event_names = collect_event_names(document, script_files, npc_models, unread_events, &events_cancel,
                                              job_options.keep);
            clock.mark("animation event names");
        });
        begin_stage("Snapshot");
        std::string snapshot;
        if (!serialize_project(map_scripts::packaged_project(document), snapshot, error, false))
        {
            // Failure path only: re-validate to name the zero or duplicated object, so the diagnostic and the
            // failure receipt point at it like every later stage's refusal.
            ObjectId object = 0;
            std::string ignored;
            validate_native_document(document, ignored, &object);
            result.diagnostics.push_back({CompileDiagnostic::Severity::Error, object, error});
            throw std::runtime_error(error);
        }
        Document zipline_runtime;
        const Document *authored_runtime = sky.use_runtime_document ? &sky.runtime_document : &document;
        if (std::any_of(authored_runtime->entities.begin(), authored_runtime->entities.end(), [](const auto &entity) {
                auto name = entity.property("classname");
                std::transform(name.begin(), name.end(), name.begin(),
                               [](unsigned char c) { return char(std::tolower(c)); });
                return name == "zipline" || name == "zipline_end";
            }))
        {
            begin_stage("Ziplines");
            std::vector<std::pair<ObjectId, std::string>> zipline_warnings;
            const bool zipline_ok = prepare_zipline_runtime(*authored_runtime, zipline_runtime, error, &zipline_warnings);
            for (auto &[object, text] : zipline_warnings)
                alert(std::move(text), object);
            if (!zipline_ok)
            {
                ObjectId object = 0;
                for (const auto &entity : document.entities)
                    if (error.starts_with("zipline entity " + std::to_string(entity.id) + ":"))
                    {
                        object = entity.id;
                        break;
                    }
                result.diagnostics.push_back({CompileDiagnostic::Severity::Error, object, error});
                throw std::runtime_error(error);
            }
            authored_runtime = &zipline_runtime;
            result.warnings.push_back(
                "Native zipline rest paths regenerated. Mount, travel, dismount and material residency require runtime "
                "validation.");
        }
        // Volumes only the compiler reads are resolved from the document; their brushes are not world geometry.
        Document without_compile_volumes;
        if (std::any_of(authored_runtime->entities.begin(), authored_runtime->entities.end(), compile_only_volume))
        {
            without_compile_volumes = *authored_runtime;
            std::erase_if(without_compile_volumes.entities, compile_only_volume);
            authored_runtime = &without_compile_volumes;
        }
        // Location triggers become the zone triggers the game knows. The scripts stage reported what is wrong with them.
        Document with_places;
        if (const auto places = plan_places(document, document.scripts); apply_places(*authored_runtime, places, with_places))
        {
            authored_runtime = &with_places;
            for (const auto &place : places.places)
                result.reclassed[place.entity] = rb_triggers::trigger_profile().places.classname;
        }
        TriggerCompileInput triggers;
        const Document *runtime_document = authored_runtime;
        if (std::any_of(authored_runtime->entities.begin(), authored_runtime->entities.end(), [](const auto &entity) {
                auto name = entity.property("classname");
                std::transform(name.begin(), name.end(), name.begin(),
                               [](unsigned char c) { return char(std::tolower(c)); });
                return name.starts_with("trigger_") || rb_triggers::trigger_profile().client_volume(name) ||
                       has_trigger_planes(entity) || carries_brush_collision(entity);
            }))
        {
            begin_stage("Triggers");
            std::vector<std::pair<ObjectId, std::string>> trigger_warnings;
            if (!validate_audio_entities(*authored_runtime, error, &trigger_warnings))
                throw std::runtime_error(error);
            const bool triggers_ok = collect_trigger_volumes(*authored_runtime, triggers, error, &trigger_warnings);
            for (auto &[object, text] : trigger_warnings)
                alert(std::move(text), object);
            if (!triggers_ok)
            {
                ObjectId object = 0;
                for (const auto &entity : document.entities)
                    if (error.starts_with("trigger entity " + std::to_string(entity.id) + ":"))
                    {
                        object = entity.id;
                        break;
                    }
                result.diagnostics.push_back({CompileDiagnostic::Severity::Error, object, error});
                throw std::runtime_error(error);
            }
            for (const auto &volume : triggers.volumes)
            {
                const auto &authored = volume.properties.property("classname");
                if (const auto stored = rb_triggers::trigger_profile().compiled_class(authored); stored != authored)
                    result.reclassed[volume.entity] = stored;
            }
            for (const auto &volume : triggers.script_volumes)
                result.scripted.insert(volume.entity);
            runtime_document = &triggers.world_document;
        }
        CandidateAssetIsolationOutput isolation;
        // Blend materials are generated only when CompileScene binds them (native32 baked world path, below);
        // otherwise they would be private materials the BSP texture data never names.
        isolation.bind_terrain_blends = bool(job_options.baked_lighting);
        if (sky.enabled)
            isolation.keep_static.insert(sky.props.begin(), sky.props.end());
        if (cubemap_projection_authored(document))
        {
            if (!job_options.baked_lighting || job_options.runtime_cubemap_vtf.empty() ||
                job_options.runtime_cubemap_samples.empty())
                alert("Cubemap projection boxes are not used: this build has no captured cubemaps, so reflections stay "
                      "flat. Fix: turn on baked lighting and build from the editor.");
            else if (!job_options.asset_isolation)
                alert("Cubemap projection boxes are not used: they are written into the shaders packed with the map, and "
                      "this build packs none. Fix: turn on asset packing in the build settings.");
            else
            {
                CubemapProjectionReport boxes;
                isolation.cubemap_projections =
                    resolve_cubemap_projections(document, job_options.runtime_cubemap_samples, boxes);
                for (auto &[object, text] : boxes.problems)
                    alert(std::move(text), object);
                result.warnings.insert(result.warnings.end(), boxes.notes.begin(), boxes.notes.end());
            }
        }
        const bool projects_cubemaps = !isolation.cubemap_projections.empty();
        if (job_options.asset_isolation)
        {
            cancelled();
            begin_stage("AssetIsolation");
            if (!job_options.asset_isolation(*runtime_document, mp_name, isolation, error, job_options.cancel))
                throw std::runtime_error(error.empty() ? "Referenced asset isolation failed" : error);
            if (!isolation.phases.empty())
                result.stage_phases.emplace_back("AssetIsolation", std::move(isolation.phases));
            if (isolation.assets)
            {
                validate_auxiliary_files(isolation.files, true, mp_name);
                validate_auxiliary_manifest(isolation.manifest_json);
                runtime_document = &isolation.runtime_document;
                result.isolated_assets = isolation.assets;
                for (const auto &[id, stored] : isolation.reclassed)
                    result.reclassed[id] = stored;
                result.warnings.insert(result.warnings.end(), isolation.warnings.begin(), isolation.warnings.end());
                raise(isolation.alerts);
            }
            else if (projects_cubemaps)
                alert("Cubemap projection boxes have no effect: this map packs no materials of its own, and only packed "
                      "shaders can follow a box. Fix: load the game packages its materials come from.");
            // Object-tied isolation problems (e.g. a material the game packages lack) are shown even when
            // nothing else needed isolation.
            result.diagnostics.insert(result.diagnostics.end(), isolation.diagnostics.begin(),
                                      isolation.diagnostics.end());
        }
        // What a player needs beside this mod: in the report, and on a label at the player start. The packager makes the
        // scripts again from the packaged project, so that project carries the label's text.
        {
            begin_stage("Requirements");
            const auto npc_models = installed_npc_models(job_options.cancel, std::string(mp_name));
            const auto sources = installed_model_sources(job_options.cancel, std::string(mp_name));
            std::set<std::string> packed;
            if (isolation.assets)
            {
                rapidjson::Document manifest;
                manifest.Parse(isolation.manifest_json.data(), isolation.manifest_json.size());
                if (const auto *identities = manifest.HasParseError() ? nullptr : rb_profile::member(&manifest, "identities");
                    identities && identities->IsArray())
                    for (const auto &identity : identities->GetArray())
                    {
                        auto name = lower(std::string(rb_profile::text(identity, "private_name")));
                        std::replace(name.begin(), name.end(), '\\', '/');
                        packed.insert(std::move(name));
                    }
                // The scripts below name the packed ones instead of these.
                for (const auto &[original, name] : isolation.script_models)
                    packed.insert(original);
            }
            std::vector<std::string> unread_sources;
            result.outside_assets = collect_outside_assets(*runtime_document, script_files, packed, mp_name, sources,
                                                           unread_sources, job_options.cancel);
            result.warnings.insert(result.warnings.end(), unread_sources.begin(), unread_sources.end());
            for (const auto &a : result.outside_assets)
            {
                std::string mods, where;
                for (const auto &m : a.mods)
                    mods += (mods.empty() ? "" : " or ") + m;
                for (const auto &w : a.used_in)
                    where += (where.empty() ? "" : ", ") + w;
                alert("\"" + a.name + "\" (" + a.type + "), used in " + where + ", is not part of this map: " +
                          (!mods.empty()         ? "players also need the mod " + mods + "."
                           : !a.package.empty() ? "it is in " + a.package + ", which this map does not load."
                                                : "no installed package holds it."),
                      a.object);
            }
            const auto needs = collect_map_requirements(document, isolation.unpacked, npc_models, sources,
                                                        result.outside_assets, packed);
            for (const auto &r : needs.needs)
                result.warnings.push_back("This map needs " + r.need + ": " + r.affects + ".");
            for (const auto &[object, text] : needs.problems)
                alert(text, object);
            const auto text = map_requirements_label(document, needs);
            const auto world = std::find_if(document.entities.begin(), document.entities.end(), [](const Entity &e) {
                return rb_is_world_class_s3(e.property("classname"));
            });
            // The game stops when an animation sends a signal, or sets a flag, that no script registered.
            begin_stage("EventNames");
            // Critical-path wait for the 2 side jobs of SkyRegionPreflight; each one's own wall time is a concurrent
            // timing. User cancellation is forwarded to the event names job; the audio check takes no cancel flag.
            while (event_names_job.wait_for(std::chrono::milliseconds(10)) != std::future_status::ready)
            {
                rsr::job_log::waits_for(rsr::job_log::pulse());
                if (job_options.cancel && job_options.cancel->load(std::memory_order_relaxed))
                    events_cancel.store(true, std::memory_order_relaxed);
            }
            try
            {
                place_silent_events();
            }
            catch (...)
            {
                // The check is SkyRegionPreflight's work, so its failure is reported as that stage's.
                result.stage = "SkyRegionPreflight";
                throw;
            }
            auto finished = std::move(event_names_job);
            rsr::job_log::result_of(finished);
            result.concurrent_stage_timings.emplace_back("EventNames", event_names_ms);
            result.stage_phases.emplace_back("EventNames", std::move(event_phases));
            result.warnings.insert(result.warnings.end(), unread_events.begin(), unread_events.end());
            Entity named = world != document.entities.end() ? *world : Entity{};
            bool renamed = map_scripts::store_event_names(named, event_names);
            renamed |= map_scripts::store_packed_models(named, isolation.script_models);
            if (world != document.entities.end() &&
                (renamed || world->property(map_scripts::requirements_key) != text))
            {
                auto packaged = map_scripts::packaged_project(document);
                auto &packaged_world = packaged.entities[std::size_t(world - document.entities.begin())];
                map_scripts::store_event_names(packaged_world, event_names);
                map_scripts::store_packed_models(packaged_world, isolation.script_models);
                packaged_world.set_property(std::string(map_scripts::requirements_key), text);
                script_files = map_scripts::compile(packaged, mp_name, map_scripts::shipped_catalog().get());
                if (!serialize_project(packaged, snapshot, error, false))
                    throw std::runtime_error(error);
            }
        }
        Document gameplay;
        std::vector<size_t> authored_spawns;
        if (job_options.s3_gameplay)
        {
            begin_stage("SpawnRoles");
            gameplay = *runtime_document;
            auto added = prepare_spawns(gameplay, s3_spawns, authored_spawns);
            runtime_document = &gameplay;
            result.warnings.push_back("Season 3 runtime added " + std::to_string(added) +
                                      " spawn points for missing roles. Verify team and playlist behavior in game.");
        }
        StaticPropDictionary static_props;
        begin_stage("StaticProps");
        std::vector<std::pair<ObjectId, std::string>> prop_warnings;
        if (!collect_static_props(*runtime_document, static_props, error, &prop_warnings))
        {
            ObjectId object = 0;
            for (const auto &entity : runtime_document->entities)
                if (error.starts_with("prop_static entity " + std::to_string(entity.id) + ":"))
                {
                    object = entity.id;
                    break;
                }
            result.diagnostics.push_back({CompileDiagnostic::Severity::Error, object, error});
            throw std::runtime_error(error);
        }
        // Out-of-range skins and props without model bounds are resolved once here, so every emitter and the
        // lighting binder encode the same dictionary bytes.
        resolve_static_prop_providers(static_props, isolation.static_prop_models, &prop_warnings);
        for (auto &[object, text] : prop_warnings)
        {
            result.warnings.push_back(text);
            result.diagnostics.push_back({CompileDiagnostic::Severity::Warning, object, std::move(text)});
        }
        std::vector<CompileModelInstance> standing_models;
        auto lit_models = place_model_lighting(*runtime_document, isolation.model_lighting, isolation.model_surfaces,
                                               static_props, standing_models);
        // Every solid static prop (authored or recovered) collides through a native
        // kind9 world-instance leaf at its serialized sprp ordinal. Contents and
        // bounds come from the prop model's own native Studio header, the same
        // collision source the engine uses for a dynamic prop of that model. A
        // model declaring no collision contents stays non-solid, as it would as
        // a dynamic prop; solid 0 on the entity is the per-prop non-solid choice.
        std::vector<GeometryOptions::InstanceCollision> instance_collision;
        {
            std::map<std::string, const StaticPropModelBounds *> providers;
            for (const auto &model : isolation.static_prop_models)
                providers.emplace(model.model, &model);
            for (std::size_t ordinal = 0; ordinal < static_props.instances.size(); ++ordinal)
            {
                const auto &prop = static_props.instances[ordinal];
                if (!prop.solid)
                    continue;
                const auto context = "prop_static entity " + std::to_string(prop.entity) + ": ";
                auto found = providers.find(prop.model);
                if (found == providers.end() || !found->second->contents.has_value())
                {
                    // Same outcome as a model without collision contents: the prop is kept, non-solid.
                    alert("This prop's model (" + prop.model +
                              ") has no collision data RUT can read, so players walk through it. Fix: pick a model "
                              "with collision, or block it with a clip brush.",
                          prop.entity);
                    continue;
                }
                if (!*found->second->contents)
                {
                    alert("This prop's model (" + prop.model +
                              ") has no collision, so players walk through it. Fix: pick a model with collision, or "
                              "block it with a clip brush.",
                          prop.entity);
                    continue;
                }
                CompileBounds bounds;
                if (!static_prop_transformed_bounds(prop, *found->second, bounds, error))
                {
                    // Same outcome as a model without collision: the prop is kept and drawn, non-solid.
                    alert(context + "collision bounds could not be derived (" + error +
                              "), so players walk through it. Fix: check the prop's scale and angles, or block it "
                              "with a clip brush.",
                          prop.entity);
                    error.clear();
                    continue;
                }
                // Leaf contents are the model contents without the bits the prop clears; no contents, no leaf.
                const auto contents = *found->second->contents & ~prop.contents_remove;
                if (!contents)
                    continue;
                // Bit 31 marks solid 7: the engine then never traces the prop with its low detail shape.
                const auto word = static_cast<std::uint32_t>(ordinal) | (prop.solid == 7 ? 0x80000000u : 0u);
                instance_collision.push_back({word, bounds, contents});
            }
        }
        if (!job_options.ai_graph &&
            std::any_of(runtime_document->entities.begin(), runtime_document->entities.end(),
                        [](const auto &e) { return ai_graph_point_profile(e.property("classname")) != nullptr; }))
            result.warnings.push_back("Recovered AI points retained without a baked AI graph.");
        result.static_prop_instances = static_props.instances.size();
        Document static_entities;
        const Document *runtime_compile = runtime_document;
        if (result.static_prop_instances)
        {
            static_entities = *runtime_document;
            std::erase_if(static_entities.entities, [](const auto &entity) {
                auto classname = entity.property("classname");
                std::transform(classname.begin(), classname.end(), classname.begin(),
                               [](unsigned char c) { return char(std::tolower(c)); });
                return classname == "prop_static";
            });
            runtime_compile = &static_entities;
        }
        // Brush entities leave the world here and come back as models of their own in the BrushModels stage.
        BrushModelInput brush_models;
        BrushModelWarnings brush_warnings;
        const auto flush_brush_warnings = [&] {
            for (auto &[object, text] : brush_warnings)
                alert(std::move(text), object);
            brush_warnings.clear();
        };
        if (split_brush_models(*runtime_document, static_props, brush_models, brush_warnings))
        {
            if (result.static_prop_instances)
                std::erase_if(brush_models.world_document.entities, [](const auto &entity) {
                    return lower(entity.property("classname")) == "prop_static";
                });
            runtime_compile = &brush_models.world_document;
            flush_brush_warnings();
        }
        CandidatePrecacheOutput particle;
        std::set<std::string> particle_names;
        for (auto &entity : runtime_document->entities)
        {
            auto kind = entity.property("classname");
            if (kind == "info_particle_system" || kind == "info_particle_system_clientside")
                particle_names.insert(entity.property("effect_name"));
        }
        // The particle entities are always emitted; without a precache script the game may not draw their
        // effects, which is a visual gap, not an unloadable map.
        const auto unprecached = [&, runtime = runtime_document](const std::string &why) {
            for (const auto &entity : runtime->entities)
            {
                const auto kind = entity.property("classname");
                if (kind == "info_particle_system" || kind == "info_particle_system_clientside")
                    alert("Particle effect \"" + entity.property("effect_name") + "\" was not precached (" + why +
                              "), so it may not appear in game. Fix: load the game packages that provide it, "
                              "then build again.",
                          entity.id);
            }
        };
        // The provider inspection reads only the document as it is here and the provider packages, and nothing before
        // staging reads its output, so it runs beside the stages from CompileScene on. The ParticlePrecache stage
        // before Validate joins it.
        std::string particle_error;
        bool particle_okay = false;
        double particle_ms = 0;
        SerialOrder::Place particle_place;
        rsr::map::Task<void> particle_job;
        // Waits for the inspection and reports it where the serial order did.
        const auto place_particle = [&] {
            if (!particle_job.valid())
                return;
            auto finished = std::move(particle_job);
            rsr::job_log::result_of(finished);
            result.concurrent_stage_timings.emplace_back("ParticlePrecache", particle_ms);
            const SerialOrder lines(result, particle_place);
            if (!particle_okay)
                unprecached(particle_error.empty() ? "particle provider inspection failed" : particle_error);
            else
            {
                validate_precache_output(particle, mp_name, particle_names.size());
                result.particle_providers_ready = particle.providers_ready;
                result.particle_precache_ready = true;
                result.warnings.insert(result.warnings.end(), particle.warnings.begin(), particle.warnings.end());
                raise(particle.alerts);
            }
        };
        const Reap particle_reap{[&] { place_particle(); }};
        if (!particle_names.empty())
        {
            cancelled();
            result.particle_effects = particle_names.size();
            result.particle_precache_ready = false;
            if (!job_options.particle_precache)
            {
                begin_stage("ParticlePrecache");
                unprecached("no particle provider service is loaded");
            }
            else
            {
                particle_place = {result.warnings.size(), result.diagnostics.size()};
                particle_job = rsr::map::map_async([&, runtime = runtime_document] {
                    const rsr::job_log::Bind bound(place);
                    const rsr::job_log::Item task("task", "ParticlePrecache", false, false);
                    const Stopwatch watch{Clock::now(), particle_ms};
                    particle_okay = job_options.particle_precache(*runtime, mp_name, particle, particle_error);
                });
            }
            cancelled();
        }
        begin_stage("CompileScene");
        CompileOptions options;
        options.workers = job_options.workers;
        options.parallel_memory_budget = job_options.parallel_memory_budget;
        options.cancel = job_options.cancel;
        options.plan_lightmap_charts = false;
        options.preview_lighting = false;
        options.material_dimensions = isolation.material_dimensions;
        options.material_dimensions.insert(options.material_dimensions.end(), isolation.surface_only_materials.begin(),
                                           isolation.surface_only_materials.end());
        // Generated terrain blends read COLOR.a, which only the native32 (baked) world path binds.
        if (job_options.baked_lighting)
            options.terrain_blend_providers = isolation.terrain_blend_providers;
        else if (!isolation.terrain_blend_providers.empty())
            // The isolation provider packed blend materials although bind_terrain_blends was false: no triangle
            // would draw them, so the private package would name materials missing from the BSP texture data.
            throw std::runtime_error("Asset isolation generated terrain blend materials for an unlit build; painted "
                                     "blends need Build panel > Lighting > Baked");
        auto scene = compile_scene(*runtime_compile, options);
        scene.lit_models = std::move(lit_models);
        if (job_options.baked_lighting)
        {
            scene.model_surfaces = std::move(isolation.model_surfaces);
            scene.model_instances = std::move(standing_models);
        }
        result.diagnostics.insert(result.diagnostics.end(), scene.diagnostics.begin(), scene.diagnostics.end());
        for (const auto &diagnostic : scene.diagnostics)
        {
            if (diagnostic.severity == CompileDiagnostic::Severity::Warning)
                result.warnings.push_back("CompileScene: " + diagnostic.message);
            else if (!scene.success)
                error += diagnostic.message + "\n";
        }
        for (const auto &note : scene.notes)
            result.warnings.push_back("CompileScene: " + note);
        result.parallel = scene.parallel;
        if (!scene.success)
            throw std::runtime_error(error.empty() ? "CompileScene rejected document" : error);
        result.decal_triangles = scene.decal_triangles.size();
        result.water_volumes = scene.water_volumes.size();
        result.triangles = scene.world_triangles.size();
        result.parallel = scene.parallel;
        std::vector<std::vector<GeometryOptions::InstanceCollision>> riding_collision;
        if (!brush_models.models.empty())
        {
            if (!compile_brush_scenes(scene, options, brush_models, brush_warnings, error))
                throw std::runtime_error(error);
            flush_brush_warnings();
            riding_collision = split_prop_collision(brush_models, instance_collision);
        }
        // What stands in the map when it starts: the world and its brush entities.
        const CompileResult &solids = brush_models.models.empty() ? scene : brush_models.solids;
        const CompileResult &walkable = brush_models.navigation ? *brush_models.navigation : solids;
        cancelled();
        if (job_options.preview_lighting)
        {
            const auto previous_diagnostics = scene.diagnostics.size();
            begin_stage("LightingPreview");
            if (!job_options.preview_lighting(scene, result.preview_backend, error))
                throw std::runtime_error(error.empty() ? "Lighting preview failed" : error);
            result.parallel = scene.parallel;
            for (std::size_t i = previous_diagnostics; i < scene.diagnostics.size(); ++i)
            {
                result.diagnostics.push_back(scene.diagnostics[i]);
                result.warnings.push_back("LightingPreview: " + scene.diagnostics[i].message);
            }
        }
        cancelled();
        // NavMesh reads only the finished scene (immutable after LightingPreview)
        // and writes only its own output, so it runs beside the Geometry..WorldLumps
        // chain. map_parallel's process-wide worker gate shares the cores. Its
        // results merge at the original NavMesh position, so warnings, alerts,
        // diagnostics, error precedence and staged bytes keep their order.
        CandidateNavmeshOutput navigation;
        std::atomic_bool navmesh_cancel{false};
        std::string navmesh_error;
        bool navmesh_okay = false;
        double navmesh_ms = 0;
        rsr::map::Task<void> navmesh_job;
        struct NavmeshJoin
        {
            std::atomic_bool &cancel;
            rsr::map::Task<void> &job;
            ~NavmeshJoin()
            {
                // Failure or cancellation before the join: stop and reap the worker;
                // the earlier stage's error stays the reported one.
                if (job.valid())
                {
                    cancel.store(true, std::memory_order_relaxed);
                    job.wait();
                }
            }
        } navmesh_join{navmesh_cancel, navmesh_job};
        if (job_options.navmesh)
            navmesh_job = rsr::map::map_async([&] {
                const rsr::job_log::Bind bound(place);
                const rsr::job_log::Item task("task", "NavMesh", false, false);
                const auto started = Clock::now();
                struct Elapsed
                {
                    Clock::time_point started;
                    double &ms;
                    ~Elapsed() { ms = std::chrono::duration<double, std::milli>(Clock::now() - started).count(); }
                } elapsed{started, navmesh_ms};
                if (navmesh_cancel.load(std::memory_order_relaxed))
                    throw std::runtime_error("Map build cancelled before publication");
                navmesh_okay = job_options.navmesh(walkable, mp_name, navigation, navmesh_error, &navmesh_cancel);
            });
        if (job_options.s3_gameplay)
        {
            begin_stage("MaterialProviders");
            std::set<std::string> bound;
            for (const auto &material : isolation.material_dimensions)
                bound.insert(material.name);
            // A surface without a packaged material keeps its name and draws the game's missing-material look;
            // that is not a format limit, so it never stops the build. Tool surfaces are silent and asset
            // isolation already warned about other unbound materials. Unassigned placeholders (the default face
            // material) stay drawn with the checkerboard, and no other stage reports them, so they are named here.
            for (const auto &material : solids.materials)
                if (bound.contains(material.name))
                    continue;
                else if (world_material_placeholder(material.name))
                    alert("Some surfaces have no material chosen yet (\"" + material.name +
                          "\"), so they will show the game's missing-material checkerboard. Fix: select them and pick a "
                          "material from the loaded game packages.");
                else if (!job_options.asset_isolation && !world_material_editor_only(material.name))
                    alert("Material \"" + material.name +
                          "\" was not packaged with the map, so surfaces using it will show the game's "
                          "missing-texture look. Fix: pick a material from the loaded game packages.");
            begin_stage("SpawnCollision");
            for (auto index : authored_spawns)
            {
                cancelled();
                const auto &entity = gameplay.entities[index];
                // A blocked or floating spawn is a gameplay problem the player can see, not an unloadable map.
                try
                {
                    check_spawn(spawn_vector(entity, "origin"), solids, s3_spawns, entity.id);
                }
                catch (const std::exception &e)
                {
                    alert(std::string(e.what()) + ". Players spawning here may be stuck or fall. Fix: move the spawn "
                                                  "onto open floor.",
                          entity.id);
                }
            }
        }
        Container image;
        GeometryInfo geometry;
        begin_stage("Geometry");
        GeometryOptions geometry_options;
        if (job_options.baked_lighting)
            geometry_options.max_render_triangles_per_mesh = 1024;
        geometry_options.instance_collision = std::move(instance_collision);
        geometry_options.native32_blend_staging = bool(job_options.baked_lighting);
        geometry_options.close_world = true;
        if (!emit_geometry(scene, image, geometry, error, geometry_options))
            throw std::runtime_error(error);
        result.meshes = geometry.meshes.size();
        result.warnings.insert(result.warnings.end(), geometry.warnings.begin(), geometry.warnings.end());
        result.diagnostics.insert(result.diagnostics.end(), geometry.diagnostics.begin(), geometry.diagnostics.end());
        cancelled();
        begin_stage("Spatial");
        if (!emit_single_cell_world(geometry, image, error))
            throw std::runtime_error(error);
        cancelled();
        {
            LightingVolumeProblems problems;
            auto volumes = resolve_cubemap_volumes(document, job_options.runtime_cubemap_samples, problems);
            for (auto &[object, text] : problems)
                alert(std::move(text), object);
            if (!volumes.empty())
                image.cubemap_volumes = std::make_shared<const std::vector<CubemapVolume>>(std::move(volumes));
        }
        begin_stage("Entities");
        WaterDocumentInput water_document;
        const Document *runtime_entities = runtime_compile;
        if (result.water_volumes)
        {
            // CompileScene already reported these water findings with their objects.
            std::vector<std::pair<ObjectId, std::string>> water_findings;
            if (!collect_water_volumes(*runtime_compile, water_document, error, &water_findings))
                throw std::runtime_error(error);
            runtime_entities = &water_document.solid_document;
        }
        std::vector<EntitySidecar> companions;
        std::vector<std::pair<ObjectId, std::string>> entity_warnings;
        const auto flush_entity_warnings = [&]() {
            for (auto &[object, text] : entity_warnings)
                alert(std::move(text), object);
            entity_warnings.clear();
        };
        if (!emit_entities(*runtime_entities, image, companions, error,
                           std::uint32_t(leading_model_rows(image.lumps[0x0e].bytes)), bool(job_options.ai_graph), false,
                           &entity_warnings))
            throw std::runtime_error(error);
        flush_entity_warnings();
        WaterPipelineInfo water;
        if (result.water_volumes)
        {
            cancelled();
            begin_stage("WaterProfile");
            S3WaterProfileBindings profile;
            if (!make_s3_depth_blend_water_profile(scene, profile, error))
                throw std::runtime_error(error);
            result.warnings.insert(result.warnings.end(), profile.warnings.begin(), profile.warnings.end());
            begin_stage("Water");
            if (!compile_water_pipeline(scene, geometry, image, profile.meshes, profile.opaque_row_words, water, error))
                throw std::runtime_error(error);
            result.water_collision_ready = water.collision_ready;
            result.water_spatial_ready = water.spatial_ready;
            result.water_render_ready = water.surface_ready;
            for (auto &warning : result.warnings)
                if (warning.starts_with("Base geometry includes fluid extents"))
                    warning =
                        "Water surfaces, fluid collision and connected cells were emitted separately from the original "
                        "SOLID geometry.";
            result.profile = geometry.profile;
            result.triangles += result.water_volumes * 2;
            result.meshes = geometry.meshes.size();
            result.warnings.insert(result.warnings.end(), water.warnings.begin(), water.warnings.end());
            result.warnings[2] =
                "Unlit solids and depth-blend water with a native fullbright water atlas; scene baking, probes and "
                "engine cubemap output are not provided.";
            result.warnings[3] =
                "Connected water-aware cells use conservative mesh references; visibility occlusion optimization is "
                "not provided.";
            result.warnings[4] =
                "SOLID triangle and WATER convex collision are encoded separately; full physics parity and runtime "
                "behavior require game validation.";
        }
        if (result.decal_triangles)
        {
            cancelled();
            begin_stage("Decals");
            DecalCompileInfo decals;
            if (!append_decal_bsp(scene.decal_triangles, image, geometry, decals, error,
                                  result.water_volumes ? &water.partition : nullptr))
                throw std::runtime_error(error);
            result.decal_meshes = decals.added_meshes;
            result.decal_render_ready = decals.structural_ready;
            result.triangles += decals.added_triangles;
            result.meshes = geometry.meshes.size();
            result.profile = result.water_volumes ? "s3-unlit-decal-water-experimental" : "s3-unlit-decal-experimental";
            result.warnings.insert(result.warnings.end(), decals.warnings.begin(), decals.warnings.end());
            result.warnings[2] =
                "Unlit solids and native32 overlay surfaces use a native fullbright atlas; this is not scene-baked "
                "lighting.";
            result.warnings[3] =
                result.water_volumes
                    ? "Water-aware visibility includes opaque, decal and water meshes; occlusion optimization is not "
                      "provided."
                    : "Single-cell visibility includes opaque and decal meshes; occlusion optimization is not "
                      "provided.";
        }
        CandidateBakedLightingOutput baked_output;
        if (job_options.baked_lighting)
        {
            cancelled();
            begin_stage("BakedLighting");
            if (!job_options.baked_lighting(scene, image, geometry, baked_output, error, job_options.cancel))
                throw std::runtime_error(error.empty() ? "Native lighting bake failed" : error);
            if (!baked_output.phases.empty())
                result.stage_phases.emplace_back("BakedLighting", std::move(baked_output.phases));
            result.baked_lighting = true;
            // Probes and brush entities take the light the world's surfaces send on from the same solve.
            scene.surface_light = baked_output.surface_light;
            if (!brush_models.models.empty())
                brush_models.solids.surface_light = baked_output.surface_light;
            result.profile = geometry.profile;
            result.lighting_samples = baked_output.samples;
            result.lighting_shadow_rays = baked_output.shadow_rays;
            result.lighting_shadowed_rays = baked_output.shadowed_rays;
            result.lighting_pages = baked_output.pages;
            result.lighting_parallel = baked_output.parallel;
            result.lighting_reused = baked_output.reused;
            result.warnings[2] =
                "Direct and bounced light and shadows were baked into native S3 atlas pages.";
            result.warnings.insert(result.warnings.end(), baked_output.warnings.begin(), baked_output.warnings.end());
            raise(baked_output.alerts);
        }
        if (result.static_prop_instances)
        {
            cancelled();
            begin_stage("StaticPropBinding");
            const WaterPartition *water_cells = result.water_volumes ? &water.partition : nullptr;
            // The game reads an unassigned prop as cubemap row 0, so every prop names the row of the envmap_volume its
            // lighting point is in, else the row the source map stated when this map has it, else the nearest row.
            const auto &cube_rows = image.lumps[0x2a].bytes;
            for (auto &prop : static_props.instances)
                if (const auto chosen = cubemap_volume_row(image, prop.lighting_origin, 0xffff))
                    prop.cubemap = std::uint16_t(*chosen);
                else if (prop.cubemap >= cube_rows.size() / s3_lumps::cube_row_bytes)
                    prop.cubemap = mesh_cubemap_row(cube_rows, {float(prop.lighting_origin.x),
                                                                float(prop.lighting_origin.y),
                                                                float(prop.lighting_origin.z)});
            if (!(sky.enabled ? emit_projected_sky_static_props(static_props, isolation.static_prop_models, geometry,
                                                                sky.camera, sky.props, image, error, water_cells)
                              : emit_static_prop_visibility(static_props, isolation.static_prop_models, geometry, image,
                                                            error, StaticPropFormatPolicy::opaque_authored,
                                                            std::nullopt, water_cells)))
                throw std::runtime_error(error);
            if (job_options.static_prop_lighting)
            {
                if (!job_options.static_prop_lighting(static_props, image, error, job_options.cancel))
                    throw std::runtime_error(error.empty() ? "Static-prop native lighting binding failed" : error);
            }
            else
            {
                if (!bind_static_prop_default_lighting(static_props, image, error))
                    throw std::runtime_error(error);
                if (!baked_output.bake_probes)
                    result.warnings.push_back(
                        "Static props use the native empty-probe neutral lighting fallback; spatial baked prop "
                        "lighting and runtime appearance remain unverified.");
            }
            result.static_prop_lighting_ready = true;
            result.warnings.push_back(
                "Experimental noncolliding opaque static props were written into the native dictionary and "
                "visibility references; parenting, wind, set dressing, physics and engine acceptance remain "
                "unsupported/unverified.");
        }
        if (baked_output.bake_probes && !(result.static_prop_instances && job_options.static_prop_lighting))
        {
            cancelled();
            begin_stage("LightProbes");
            if (!baked_output.bake_probes(scene, static_props, image, result.lighting_probes, error,
                                          job_options.cancel))
                throw std::runtime_error(error.empty() ? "Native probe bake failed" : error);
            if (baked_output.probe_phases && !baked_output.probe_phases->empty())
                result.stage_phases.emplace_back("LightProbes", std::move(*baked_output.probe_phases));
            if (baked_output.probe_notes)
                result.warnings.insert(result.warnings.end(), baked_output.probe_notes->begin(),
                                       baked_output.probe_notes->end());
            result.warnings.push_back(
                "Baked probes approximate visible point lights, light from surfaces and ambient irradiance with "
                "first-order spherical harmonics, and store the sky and sun each one sees.");
        }
        Document brush_entities;
        if (!brush_models.models.empty())
        {
            cancelled();
            begin_stage("BrushModels");
            BrushModelReport report;
            if (!append_brush_models(brush_models, static_props, isolation.static_prop_models, riding_collision,
                                     job_options.baked_lighting, image, report, error, job_options.cancel))
                throw std::runtime_error(error.empty() ? "Brush entities could not be written" : error);
            result.triangles += report.triangles;
            result.meshes += report.meshes;
            result.diagnostics.insert(result.diagnostics.end(), report.diagnostics.begin(), report.diagnostics.end());
            result.warnings.insert(result.warnings.end(), report.warnings.begin(), report.warnings.end());
            // The bake sees the whole map again, so what it said about the world is not repeated.
            std::erase_if(report.alerts, [&](const auto &text) {
                return std::find(baked_output.alerts.begin(), baked_output.alerts.end(), text) !=
                       baked_output.alerts.end();
            });
            raise(report.alerts);
            brush_entities = *runtime_entities;
            append_brush_entities(brush_models, brush_entities);
            runtime_entities = &brush_entities;
        }
        if (!triggers.volumes.empty() || !brush_models.models.empty())
        {
            begin_stage("TriggerBinding");
            std::vector<BrushParent> parents;
            for (const auto &model : brush_models.models)
                parents.push_back({model.entity.property("targetname"), model.entity.property("classname"), model.row});
            bind_brush_parents(triggers, parents, entity_warnings);
            if (!bind_trigger_volumes(triggers, *runtime_entities, image, companions, bool(job_options.ai_graph), error,
                                      &entity_warnings))
                throw std::runtime_error(error);
            flush_entity_warnings();
            if (!append_probe_parents(triggers.volumes, image, error))
                throw std::runtime_error(error);
        }
        if (!validate_projected_sky_runtime_entities(image, companions, error, &sky_warnings))
            throw std::runtime_error(error);
        for (auto &[object, text] : sky_warnings)
            alert(std::move(text), object);
        if (sky.enabled)
            result.warnings[3] =
                "Two-cell visibility separates sky props from world geometry; six virtual sky apertures admit the "
                "experimental transformed pass, without general visibility optimization.";
        if (sky.enabled)
            result.warnings.push_back(
                "Experimental projected sky routes explicit noncolliding static props through a separate native cell "
                "and six virtual sky apertures; engine rendering and fog parity remain unverified.");
        if (!validate_zipline_sidecars(companions, error))
            throw std::runtime_error(error);
        if (!validate_trigger_sidecars(image, companions, error))
            throw std::runtime_error(error);
        {
            std::vector<std::string_view> texts;
            for (const auto &companion : companions)
                texts.emplace_back(reinterpret_cast<const char *>(companion.bytes.data()), companion.bytes.size());
            for (const auto &file : script_files)
                texts.emplace_back(file.text);
            const auto slots = installed_model_slots(environment_game_folder());
            const auto models = count_map_models(image.lumps[0x0e].bytes.size() / 64, texts);
            result.warnings.push_back("The map uses " + std::to_string(models) + " different models. The game can hold " +
                                      std::to_string(slots.limit) + " at once" +
                                      (slots.read ? "." : ", the number used when the game's own one cannot be read."));
            if (const auto problem = model_slots_problem(models, slots); !problem.empty())
                alert(problem);
        }
        if (!triggers.volumes.empty())
            result.warnings.push_back(
                "Native collision-only trigger volumes use unique BSP model contexts and inline S3 collision; runtime "
                "touch/class behavior remains unverified.");
        if (job_options.navmesh)
        {
            cancelled();
            begin_stage("NavMesh");
            // Critical-path wait; the worker's own wall time is a concurrent timing.
            // User cancellation is forwarded while waiting.
            while (navmesh_job.wait_for(std::chrono::milliseconds(10)) != std::future_status::ready)
            {
                rsr::job_log::waits_for(rsr::job_log::pulse());
                if (job_options.cancel && job_options.cancel->load(std::memory_order_relaxed))
                    navmesh_cancel.store(true, std::memory_order_relaxed);
            }
            auto finished = std::move(navmesh_job);
            rsr::job_log::result_of(finished);
            result.concurrent_stage_timings.emplace_back("NavMesh", navmesh_ms);
            if (!navmesh_okay)
            {
                error = std::move(navmesh_error);
                throw std::runtime_error(error.empty() ? "Native NavMesh generation failed" : error);
            }
            validate_auxiliary_files(navigation.files, false, mp_name);
            validate_auxiliary_manifest(navigation.manifest_json);
            result.navmesh_hulls = navigation.hulls;
            result.navmesh_tiles = navigation.tiles;
            result.navmesh_polygons = navigation.polygons;
            result.navmesh_islands = navigation.islands;
            result.navmesh_backend = navigation.backend;
            result.navmesh_parallel = navigation.parallel;
            result.warnings.insert(result.warnings.end(), navigation.warnings.begin(), navigation.warnings.end());
            raise(navigation.alerts);
        }
        cancelled();
        begin_stage("WorldLumps");
        {
            // Every s3_lumps warning is data-derived (authored BSP budget exceeded).
            std::vector<std::string> lump_alerts;
            s3_lumps::emit(image, scene, lump_alerts);
            for (auto &text : lump_alerts)
                alert(std::move(text));
        }
        if (!job_options.occluder_objects.empty())
        {
            cancelled();
            begin_stage("Occluders");
            compile_visibility::emit_occluders(scene, job_options.occluder_objects, image);
            result.warnings[3] = "Explicit occluders emitted. Verify opacity, winding and depth bias in game.";
        }
        // Every stage above needs 1 material sort per mesh; the finished map shares them, as native maps do.
        rsr::map::merge_render_batches(image);
        // Lighting, decals and water have set their texture flags by now; collision carries the same ones.
        match_surface_flags(image);
        // Bake against the finalized world geometry used by the package and standalone CLI.
        CandidateAiGraphOutput ai_graph;
        if (job_options.ai_graph)
        {
            cancelled();
            begin_stage("AiGraph");
            if (!job_options.ai_graph(document, *runtime_document, image, companions, navigation, mp_name, ai_graph,
                                      error, job_options.cancel))
                throw std::runtime_error(error.empty() ? "AI graph generation failed" : error);
            if (!validate_candidate_ai_graph(image, companions, navigation, mp_name, ai_graph, error,
                                             job_options.cancel))
                throw std::runtime_error(error);
            ai_graph.manifest_json = ai_graph_manifest(ai_graph, mp_name, image.map_revision);
            result.ai_graph_ready = true;
            result.ai_graph_nodes = ai_graph.nodes;
            result.ai_graph_links = ai_graph.links;
            result.ai_graph_traverses = ai_graph.traverses;
            result.ai_graph_hints = ai_graph.hints;
            result.ai_graph_profile = ai_graph.profile;
            result.ai_graph_map_files_crc = ai_graph.map_files_crc;
            result.ai_graph_navmesh_crc = ai_graph.navmesh_crc;
            result.warnings.insert(result.warnings.end(), ai_graph.warnings.begin(), ai_graph.warnings.end());
        }
        if (particle_job.valid())
        {
            cancelled();
            begin_stage("ParticlePrecache");
            // Critical-path wait; the worker's own wall time is a concurrent timing. The provider inspection takes no
            // cancel flag, so a cancelled build stops at the check after it.
            place_particle();
        }
        cancelled();
        begin_stage("Validate");
        if (!validate_authored_candidate(image, error))
            throw std::runtime_error(error);
        compile_visibility::check_portals(image);
        compile_visibility::check_bounds(image, geometry, isolation.static_prop_models);
        begin_stage("Container");
        auto missing = readiness(image);
        if (!missing.empty())
        {
            std::string message = "Incomplete supported map file:";
            for (const auto &issue : missing)
                message += " " + issue + ";";
            throw std::runtime_error(message);
        }
        Bytes bsp;
        if (!encode_container(image, bsp, error))
            throw std::runtime_error(error);
        begin_stage("Readback");
        if (!verify_container_readback(bsp, image, error))
            throw std::runtime_error(error);
        finish_stage();
        result.stage = "Staging";
        stage_item.emplace("stage", "Staging", false, false);
        const auto staging_started = Clock::now();
        // Entries keep their declared order in result.files and the receipt;
        // independent files are written and CRC'd in parallel after all are known.
        std::vector<std::span<const std::uint8_t>> staged_bytes;
        auto add = [&](std::string name, std::span<const std::uint8_t> bytes) {
            // Every staged VScript passes the game-free structure check, so a script the game's compiler would
            // refuse fails the build here with its file and line instead of at map load.
            if (const auto ext = lower(std::filesystem::path(name).extension().string()); ext == ".nut" || ext == ".gnut")
                if (const auto found = rewire::check_structure(
                        std::string(reinterpret_cast<const char *>(bytes.data()), bytes.size()), name);
                    !found.empty())
                {
                    const auto &d = found.front();
                    const auto why = "Script " + name + " line " + std::to_string(d.line) +
                                     (d.vm.empty() ? "" : " (" + d.vm + ")") + ": " + d.message;
                    result.diagnostics.push_back({CompileDiagnostic::Severity::Error, 0, why});
                    throw std::runtime_error(why);
                }
            result.files.push_back({std::move(name), std::uint64_t(bytes.size()), 0});
            staged_bytes.push_back(bytes);
        };
        std::string lighting_text;
        add(std::string(mp_name) + ".rmap", {reinterpret_cast<const std::uint8_t *>(snapshot.data()), snapshot.size()});
        add(std::string(mp_name) + ".bsp", bsp);
        for (const auto &companion : companions)
            add(std::string(mp_name) + companion.suffix, companion.bytes);
        for (const auto &[path, body] : zone_files)
            add("mod/" + path, {reinterpret_cast<const std::uint8_t *>(body.data()), body.size()});
        for (const auto &file : script_files)
            add("mod/" + file.path, {reinterpret_cast<const std::uint8_t *>(file.text.data()), file.text.size()});
        if (!script_files.empty())
            result.warnings.push_back("Map scripts load through scripts/levels/" + std::string(mp_name) +
                                      ".rson; check the game console for script compile errors on first load.");
        if (!zone_files.empty())
            result.warnings.push_back(
                "Map soundscapes load after the stock manifest on the S3 server. Use unique names. Client playback "
                "requires runtime validation.");
        if (result.particle_precache_ready)
        {
            for (const auto &file : particle.files)
                add("mod/" + file.path, file.bytes);
            add("mod/particle-precache.json",
                {reinterpret_cast<const std::uint8_t *>(particle.manifest_json.data()), particle.manifest_json.size()});
        }
        if (result.isolated_assets)
        {
            for (const auto &file : isolation.files)
                add("mod/" + file.path, file.bytes);
            add("mod/asset-isolation.json", {reinterpret_cast<const std::uint8_t *>(isolation.manifest_json.data()),
                                             isolation.manifest_json.size()});
        }
        // The cubemap texture is only meaningful beside its lump 42 samples, which baked lighting writes; the game
        // indexes its frames with them.
        Bytes cubemap_vtf;
        if (!job_options.runtime_cubemap_vtf.empty() && !result.baked_lighting)
            alert("env_cubemap reflections were captured but not packed: the game reads them through baked lighting "
                  "samples, which this build did not write. Fix: turn on baked lighting in the build settings.");
        else if (!job_options.runtime_cubemap_vtf.empty())
        {
            cubemap_vtf = job_options.runtime_cubemap_vtf;
            MapCubemapVtfInfo cube_info;
            if (!map_cubemap_vtf_inspect(cubemap_vtf, cube_info, error))
                throw std::runtime_error(error);
            const auto &lumps = image.lumps;
            if (cube_info.frames != lumps[0x2a].bytes.size() / 16)
                throw std::runtime_error("The cubemap texture holds " + std::to_string(cube_info.frames) +
                                         " cubes but the map has " + std::to_string(lumps[0x2a].bytes.size() / 16) +
                                         " cubemap samples");
            // The packed shaders hold the boxes by sample row, so the map must have exactly the rows they were made for.
            if (isolation.projected_shaders)
            {
                const auto &written = lumps[0x2a].bytes;
                const auto &expected = job_options.runtime_cubemap_samples;
                bool equal = written.size() == expected.size();
                for (std::size_t row = 0; equal && row + 16 <= written.size(); row += 16)
                    equal = std::equal(written.begin() + std::ptrdiff_t(row), written.begin() + std::ptrdiff_t(row + 12),
                                       expected.begin() + std::ptrdiff_t(row));
                if (!equal)
                    throw std::runtime_error("The cubemap projection boxes were made for other cubemap samples than the "
                                             "map holds, so they would reach the wrong cubemaps");
            }
            if (job_options.runtime_cubemap_bake_ambient &&
                !map_cubemap_vtf_set_ambients(cubemap_vtf,
                                              map_cubemap_ambients(lumps[0x2a].bytes, lumps[0x65].bytes,
                                                                   lumps[0x68].bytes, lumps[0x36].bytes),
                                              error))
                throw std::runtime_error(error);
            add("mod/" + map_cubemap_vtf_route(mp_name), cubemap_vtf);
            result.warnings.push_back("env_cubemap reflections are captured in the editor and delivered as the map's "
                                      "cubemaps.hdr.vtf, which the mod packager puts in the map VPK; they are not yet "
                                      "checked in game.");
        }
        if (result.navmesh_hulls)
        {
            for (const auto &file : navigation.files)
                add("mod/" + file.path, file.bytes);
            add("mod/navmesh.json", {reinterpret_cast<const std::uint8_t *>(navigation.manifest_json.data()),
                                     navigation.manifest_json.size()});
        }
        if (result.ai_graph_ready)
        {
            add("mod/" + map_layout_path("aiGraph", mp_name), ai_graph.bytes);
            add("mod/ai-graph.json",
                {reinterpret_cast<const std::uint8_t *>(ai_graph.manifest_json.data()), ai_graph.manifest_json.size()});
        }
        if (job_options.preview_lighting)
        {
            // Same bytes as the former classic-locale ostream (%.6g floats, plain
            // integers) via to_chars into one reserved buffer.
            auto &text = lighting_text;
            text = "{\"schema\":\"resource-map-lighting-preview-v1\",\"engine_lightmap\":false,\"backend\":" +
                   quote(result.preview_backend) + ",\"triangles\":[";
            text.reserve(text.size() + scene.world_triangles.size() * 96 + 4);
            char number[64];
            const auto put_float = [&](float value) {
                auto [end, code] = std::to_chars(number, number + sizeof(number), value, std::chars_format::general, 6);
                if (code != std::errc{})
                    throw std::runtime_error("Lighting preview number formatting failed");
                text.append(number, end);
            };
            const auto put_integer = [&](auto value) {
                auto [end, code] = std::to_chars(number, number + sizeof(number), value);
                if (code != std::errc{})
                    throw std::runtime_error("Lighting preview number formatting failed");
                text.append(number, end);
            };
            bool comma = false;
            for (const auto &triangle : scene.world_triangles)
            {
                if (comma)
                    text += ',';
                comma = true;
                text += "{\"object\":";
                put_integer(triangle.object);
                text += ",\"rgb\":[";
                put_float(triangle.preview_light[0]);
                text += ',';
                put_float(triangle.preview_light[1]);
                text += ',';
                put_float(triangle.preview_light[2]);
                text += "],\"light\":";
                if (triangle.nearest_light == std::numeric_limits<std::size_t>::max())
                    text += "null";
                else
                    put_integer(triangle.nearest_light);
                text += '}';
            }
            text += "]}\n";
            add(std::string(mp_name) + "_lighting_preview.json",
                {reinterpret_cast<const std::uint8_t *>(text.data()), text.size()});
        }
        struct Block
        {
            std::size_t file{}, offset{}, bytes{};
        };
        std::vector<Block> blocks; // in file order
        for (std::size_t i = 0; i < result.files.size(); ++i)
            for (std::size_t at = 0; at < staged_bytes[i].size(); at += staged_block_bytes)
                blocks.push_back({i, at, std::min(staged_block_bytes, staged_bytes[i].size() - at)});
        const auto staged_crc = [&](std::size_t file, const std::vector<std::uint32_t> &crcs) {
            std::uint32_t crc = 0;
            for (std::size_t i = 0; i < blocks.size(); ++i)
                if (blocks[i].file == file)
                    crc = crc32_combine(crc, crcs[i], blocks[i].bytes);
            return crc;
        };
        {
            // Directories first (serial, no create race), then independent write+CRC.
            std::set<std::filesystem::path> directories;
            for (const auto &file : result.files)
                directories.insert((result.retained_staging / file.name).parent_path());
            for (const auto &directory : directories)
                std::filesystem::create_directories(directory);
            // Each file is written by 1 job; its CRC is taken in blocks beside it, so 1 large file uses every core.
            const auto files = result.files.size();
            std::vector<std::uint32_t> crcs(blocks.size());
            map_parallel_for(files + blocks.size(), {}, [&](std::size_t i) {
                if (i < files)
                    return write_file(result.retained_staging / result.files[i].name, staged_bytes[i]);
                const auto &block = blocks[i - files];
                crcs[i - files] = crc32_of(staged_bytes[block.file].subspan(block.offset, block.bytes));
            });
            for (std::size_t i = 0; i < files; ++i)
                result.files[i].crc32 = staged_crc(i, crcs);
            result.staging_write_ms =
                std::chrono::duration<double, std::milli>(Clock::now() - staging_started).count();
        }
        result.receipt_json = receipt(result, mp_name, image);
        text_file(result.retained_staging / "receipt.json", result.receipt_json);
        // Verify actual staged bytes, not just the buffers that were encoded.
        // Blocks are read back and checked in parallel, then joined into the CRC of each file.
        for (const auto &file : result.files)
        {
            std::error_code missing;
            if (const auto bytes = std::filesystem::file_size(result.retained_staging / file.name, missing);
                missing || bytes != file.bytes)
                throw std::runtime_error("Staged file verification failed");
        }
        std::vector<std::uint32_t> read_back(blocks.size());
        map_parallel_for(blocks.size(), {}, [&](std::size_t i) {
            const auto &block = blocks[i];
            std::ifstream in(result.retained_staging / result.files[block.file].name, std::ios::binary);
            Bytes disk(block.bytes);
            if (!in.seekg(std::streamoff(block.offset)) ||
                !in.read(reinterpret_cast<char *>(disk.data()), std::streamsize(disk.size())))
                throw std::runtime_error("Staged file verification failed");
            read_back[i] = crc32_of(disk);
        });
        for (std::size_t i = 0; i < result.files.size(); ++i)
            if (staged_crc(i, read_back) != result.files[i].crc32)
                throw std::runtime_error("Staged file verification failed");
        cancelled();
        stage_item.reset();
        stage_item.emplace("stage", "Publication", false, false);
        result.stage = "Publication";
        if (previous_build(target, mp_name))
            publish_over(result.retained_staging, target, mp_name);
        else
            publish(result.retained_staging, target);
        result.retained_staging.clear();
        result.published = true;
        result.stage = "Published";
        error.clear();
        return true;
    }
    catch (const std::exception &exception)
    {
        if (stage_item)
            stage_item->fail(exception.what());
        try
        {
            finish_stage();
        }
        catch (...)
        { /* timings must not replace the build error */
        }
        error = exception.what();
        if (job_options.cancel && job_options.cancel->load(std::memory_order_relaxed))
        {
            result.parallel.cancelled = true;
            result.stage = "Cancelled";
        }
        if (!result.retained_staging.empty())
        {
            try
            {
                result.receipt_json = receipt(result, mp_name, Container{});
                text_file(result.retained_staging / "failure-receipt.json", result.receipt_json);
                text_file(
                    result.retained_staging / "failure.txt",
                    result.stage + "\n" + error +
                        "\nNo map file output directory was published. Owned staging is retained for diagnosis.\n");
            }
            catch (...)
            { /* preserve the original error and owned staging path */
            }
        }
        return false;
    }
}
}
