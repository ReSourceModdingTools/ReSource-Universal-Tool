// Offline BSP build and NavMesh preview jobs. No external processes or window automation.
#include "foundation/map_naming.hpp"
#include "foundation/job_log.hpp"
// The ReBuild Build and NavMesh tool panels draw the controls; this file owns the jobs.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include "formats/map_compile_panel.hpp"
#include "formats/scratch.hpp"
#include "foundation/game_session.hpp"
#include "engine/ui_kit.hpp"
#include "engine/map_asset_preview.hpp"
#include "formats/map_asset_isolation_pipeline.hpp"
#include "formats/map_particle_precache.hpp"
#include "foundation/universal.hpp"
#include "formats/map_editor.hpp"
#include "modules/ReBuild/map_mod_package_panel.hpp"
#include "foundation/map_mod_rpak_only.hpp"
#include "formats/map_bsp_job.hpp"
#include "formats/map_baked_lighting.hpp"
#include "modules/ReBuild/map_baked_cache.hpp"
#include "modules/ReBuild/map_cubemap.hpp"
#include "modules/ReBuild/map_cubemap_vtf.hpp"
#include "formats/map_navmesh.hpp"
#include "formats/rb_ai_navigation.hpp"
#include "modules/ReBuild/map_navmesh_gpu.hpp"
#include "foundation/map_vpk_source.hpp"
#include "imgui.h"
#include <atomic>
#include <bit>
#include <chrono>
#include <memory>
#include <mutex>
#include <limits>
#include <optional>
#include <regex>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <fstream>
#include <cctype>
#include <map>
#include <set>
#include <rapidjson/document.h>

namespace rsr
{
namespace
{
// Snapshot admission: the document copy must fit the RAM available when the compile starts.
struct SourceBudget
{
    std::size_t bytes{}, limit{map::map_memory_budget(0)};
    bool add(std::size_t count, std::size_t width = 1)
    {
        if (width && (bytes > limit || count > (limit - bytes) / width))
            return false;
        bytes += count * width;
        return true;
    }
};
bool source_size(const map::Document &document, std::size_t &bytes)
{
    SourceBudget b;
    bool okay = b.add(sizeof(document) + 128) && b.add(document.entities.capacity(), sizeof(map::Entity)) &&
                b.add(document.terrains.capacity(), sizeof(map::TerrainMesh));
    for (const auto &entity : document.entities)
    {
        if (!okay)
            break;
        okay = b.add(128) && b.add(entity.properties.capacity(), sizeof(std::pair<std::string, std::string>)) &&
               b.add(entity.brushes.capacity(), sizeof(map::Brush));
        for (const auto &property : entity.properties)
            okay = okay && b.add(property.first.capacity() + 1) && b.add(property.second.capacity() + 1) && b.add(128);
        for (const auto &brush : entity.brushes)
        {
            okay = okay && b.add(64) && b.add(brush.faces.capacity(), sizeof(map::Face));
            for (const auto &face : brush.faces)
                okay = okay && b.add(face.material.capacity() + 1) && b.add(64);
        }
    }
    for (const auto &terrain : document.terrains)
    {
        if (!okay)
            break;
        okay = b.add(192) && b.add(terrain.vertices.capacity(), sizeof(map::TerrainVertex)) &&
               b.add(terrain.triangles.capacity(), sizeof(map::TerrainTriangle)) &&
               b.add(terrain.materials.capacity(), sizeof(std::string));
        for (const auto &material : terrain.materials)
            okay = okay && b.add(material.capacity() + 1) && b.add(64);
    }
    bytes = b.bytes;
    return okay;
}
bool map_name(std::string_view name)
{
    return map::map_name_valid(name);
}
bool folder_name(std::string_view name)
{
    return !name.empty() && name.size() <= 128 && name != "." && name != ".." &&
           name.find_first_of("\\/:*?\"<>|") == name.npos && name.back() != '.' && name.back() != ' ';
}
std::string utf8(const std::filesystem::path &path)
{
    auto s = path.u8string();
    return {s.begin(), s.end()};
}
std::filesystem::path map_panel_path(std::string_view text)
{
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t *>(text.data()), text.size()));
}
std::string first_line(std::string_view text)
{
    const auto end = text.find_first_of("\r\n");
    return std::string(text.substr(0, end));
}
constexpr std::uint32_t large_hull = 1u << unsigned(map::NavHull::Large);
struct Completion
{
    map::bsp::CandidateJobResult result;
    std::filesystem::path source_map_path, source_project_path;
    std::string source_project_fingerprint, error, map_name;
    std::uint64_t source_revision{};
    std::size_t source_bytes{};
    double seconds{};
    bool succeeded{};
};
struct NavJob
{
    std::thread worker;
    std::atomic<bool> finished{false};
    std::atomic_bool cancel{false};
    std::atomic<float> progress{0};
    MapNavPreview pending, last;
    bool busy{};
    ~NavJob()
    {
        cancel.store(true, std::memory_order_release);
        if (worker.joinable())
            worker.join();
    }
};
struct State
{
    MapBuildSettings set;
    std::string error;
    std::thread worker;
    std::atomic<bool> finished{false};
    std::atomic_bool cancel{false};
    std::atomic<std::size_t> stages{0};
    std::atomic<const char *> stage_name{nullptr};
    std::size_t expected_stages{};
    bool mod_requested{}, mod_started{};
    Completion pending;
    std::optional<Completion> last;
    MapLightingPreviewCallback preview_callback;
    std::string preview_device;
    MapCubemapCaptureCallback cubemap_capture;
    map::bsp::CandidatePrecacheCallback particle_callback;
    std::string particle_provider_label;
    map::bsp::CandidateAssetIsolationCallback isolation_callback;
    std::string isolation_provider_label;
    std::filesystem::path project_path;
    std::string project_fingerprint;
    std::vector<MapCompileCompletion> completions;
    bool busy = false;
    std::uint64_t source_revision{};
    std::size_t source_bytes{};
    std::chrono::steady_clock::time_point started{};
    NavJob nav;
    ~State()
    {
        cancel.store(true, std::memory_order_release);
        if (worker.joinable())
            worker.join();
    }
};
std::unique_ptr<State> state;
State &ensure()
{
    if (!state)
        state = std::make_unique<State>();
    return *state;
}
unsigned cpu_choices()
{
    const auto allowed = map::map_available_cpus();
    return std::min(map::map_worker_hard_limit, allowed);
}
void poll(State &s)
{
    if (!s.busy || !s.finished.load(std::memory_order_acquire))
        return;
    if (s.worker.joinable())
        s.worker.join();
    s.last = std::move(s.pending);
    s.busy = false;
    if (s.last->result.published)
    {
        set_map_mod_package_candidate(s.last->result.output_dir, s.last->map_name);
        if (s.mod_requested && s.last->succeeded)
            s.mod_started = start_map_mod_package();
    }
    s.mod_requested = false;
    s.completions.push_back({s.last->result, s.last->source_map_path, s.last->source_project_path,
                             s.last->source_project_fingerprint, s.last->error, s.last->source_revision});
}
void poll_nav(NavJob &job)
{
    if (job.busy && job.finished.load(std::memory_order_acquire))
    {
        if (job.worker.joinable())
            job.worker.join();
        job.last = std::move(job.pending);
        job.busy = false;
    }
}
bool has_package_models(const map::Document &doc)
{
    for (const auto &e : doc.entities)
    {
        auto name = e.property("model");
        if (!name.empty() && !name.starts_with("*"))
            return true;
    }
    return false;
}
// A map that has never been saved has no folder of its own; its builds go to the user's local data.
std::filesystem::path unsaved_build_folder()
{
    const auto size = GetEnvironmentVariableW(L"LOCALAPPDATA", nullptr, 0);
    if (!size)
        return {};
    std::wstring value(size, L'\0');
    value.resize(GetEnvironmentVariableW(L"LOCALAPPDATA", value.data(), size));
    const auto folder = std::filesystem::path(value) / "ReSource" / "builds";
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    return ec ? std::filesystem::path() : folder;
}
std::string last_line(const std::string &text);
void begin(State &s, const std::filesystem::path &source_map_path)
{
    const auto &set = s.set;
    s.error.clear();
    if (s.busy)
    {
        s.error = "A build is already running";
        return;
    }
    const auto name = set.name.empty() ? map_build_default_name(source_map_path) : set.name;
    if (!map_name(name))
    {
        s.error = map::map_name_problem(name);
        return;
    }
    if (set.workers > map::map_worker_hard_limit || set.scratch_mib < int(map::map_parallel_min_memory >> 20) ||
        set.scratch_mib > int(map::map_parallel_max_memory >> 20))
    {
        s.error = "This computer cannot give the build that many CPU threads or that much memory. Lower them under Advanced";
        return;
    }
    const auto chosen = map_build_parent(source_map_path);
    if (chosen.empty())
    {
        s.error = "Choose an output folder first";
        return;
    }
    std::error_code ec;
    auto parent = std::filesystem::canonical(chosen, ec);
    if (ec || !std::filesystem::is_directory(parent, ec) || ec)
    {
        s.error = "The output folder no longer exists: " + utf8(chosen) + ". Choose another one";
        return;
    }
    // A new build replaces the earlier build of this map, also when the open map is the copy inside that build.
    // A folder that is something else keeps its files: the build takes the first free numbered name.
    if (map::bsp::previous_build(parent, name))
        parent = parent.parent_path();
    // Refused before the map is built, not after it.
    if (set.make_mod && map_mod_package_settings().file_store == map::MapFileStore::rpak)
        if (s.error = map_mod_rpak_problem(parent); !s.error.empty())
            return;
    std::filesystem::path output;
    for (unsigned n = 1;; ++n)
    {
        output = parent / map_panel_path(n == 1 ? name : name + "_" + std::to_string(n));
        ec.clear();
        const auto kind = std::filesystem::symlink_status(output, ec).type();
        if (kind == std::filesystem::file_type::not_found || map::bsp::previous_build(output, name))
            break;
        if (ec && ec != std::errc::no_such_file_or_directory)
        {
            s.error = "Windows does not let RUT read the output folder: " + ec.message() + ". Choose another one";
            return;
        }
    }
    const auto &editor = map_editor_session();
    std::size_t bytes{};
    if (!source_size(editor.document(), bytes))
    {
        s.error = "The map is too large to build";
        return;
    }
    // Only the explicit Build handler copies source data. The worker receives no
    // editor references and never applies results back to the shared document.
    map::Document snapshot = editor.document();
    s.source_revision = editor.revision();
    s.source_bytes = bytes;
    s.finished.store(false, std::memory_order_relaxed);
    s.cancel.store(false, std::memory_order_release);
    s.started = std::chrono::steady_clock::now();
    auto revision = s.source_revision;
    auto started = s.started;
    auto project_path = s.project_path;
    auto project_fingerprint = s.project_fingerprint;
    map::bsp::CandidateJobOptions options;
    options.workers = set.workers;
    options.parallel_memory_budget = std::size_t(set.scratch_mib) * 1024 * 1024;
    options.cancel = &s.cancel;
    // Without a ReSearch package set the installed game provides the used assets (complete_document_providers).
    options.particle_precache = s.particle_callback
                                    ? s.particle_callback
                                    : map::make_candidate_particle_precache_callback(
                                          std::make_shared<const std::vector<Package>>());
    s.expected_stages = s.last && s.last->succeeded ? s.last->result.stage_timings.size() : 0;
    s.stages.store(0, std::memory_order_relaxed);
    s.stage_name.store(nullptr, std::memory_order_relaxed);
    options.on_stage = [owner = &s](std::size_t started_stages, const char *name) {
        owner->stage_name.store(name, std::memory_order_relaxed);
        owner->stages.store(started_stages, std::memory_order_relaxed);
    };
    const bool models = has_package_models(snapshot);
    if (models || set.isolate_assets)
    {
        if (universal_map_packages_pending() || map::map_assets_progress().indexing)
        {
            s.error = "Wait for the game packages to finish loading";
            return;
        }
        options.keep = map::baked_cache::folder_of(name);
        auto resolved = map::map_assets_resolved_packages();
        if (resolved && !resolved->empty())
            options.asset_isolation = map::make_candidate_asset_isolation_callback(std::move(resolved),
                                                                                  map::baked_cache::folder_of(name));
        else if (s.isolation_callback)
            options.asset_isolation = s.isolation_callback;
        else
            options.asset_isolation =
                map::make_candidate_asset_isolation_callback(std::make_shared<const std::vector<Package>>(),
                                                               map::baked_cache::folder_of(name));
        if (models && !options.asset_isolation)
        {
            s.error = "Load the game packages of the placed models first";
            return;
        }
    }
    std::filesystem::path cube_work; // owned folder for captured env_cubemaps; removed after the build
    std::string cube_note;           // why env_cubemap reflections are absent from this build
    std::vector<std::uint8_t> cube_rows, cube_dds;
    if (set.bake_lighting)
    {
        map::BakedLightingOptions lighting;
        lighting.workers = options.workers;
        lighting.memory_budget = options.parallel_memory_budget;
        lighting.luxel_size = set.luxel_size;
        lighting.ambient = set.ambient;
        // The last bakes of this map are kept in the workspace. A build whose bake reads the same takes them back.
        lighting.cache = map::baked_cache::folder_of(name);
        lighting.cube_samples = set.cube_samples;
        // Explicitly chosen samples keep precedence; otherwise every env_cubemap
        // marker is captured now, on the main thread, from the snapshot's scene.
        if (!lighting.cube_samples.empty())
        {
            // A samples file indexes the frames of its own cubemap texture; the game reads both or neither.
            try
            {
                options.runtime_cubemap_vtf = read_file(set.cube_vtf);
                options.runtime_cubemap_samples = read_file(set.cube_samples);
            }
            catch (const std::exception &)
            {
            }
            if (options.runtime_cubemap_vtf.empty())
            {
                s.error = "Choose the cubemaps.hdr.vtf that belongs to the cubemap samples file";
                return;
            }
        }
        else
        {
            auto points = map_cubemap_markers(snapshot);
            // No env_cubemap authored: capture where the player starts instead of leaving every
            // reflective material (water, metal, glass) on engine/defaultcubemap.
            if (points.empty())
                for (const auto &entity : snapshot.entities)
                    if (entity.property("classname") == "info_player_start")
                        points.push_back(entity.origin());
            if (!points.empty())
            {
                // Samples (lump 42) and the texture they index are written together or not at all: without
                // both the map stays valid and the game uses its default reflection.
                std::string error = "no viewport renderer is available to capture them";
                if (s.cubemap_capture && map_cubemap_samples(points, cube_rows, error) &&
                    s.cubemap_capture(points, cube_dds, error) &&
                    map_cubemap_vtf_from_dds(cube_dds, options.workers, options.runtime_cubemap_vtf, error))
                {
                    options.runtime_cubemap_bake_ambient = true;
                    options.runtime_cubemap_samples = cube_rows;
                    cube_work = std::filesystem::temp_directory_path() /
                                ("rut-cubemaps-" + name + "-" + std::to_string(GetTickCount64()));
                    lighting.cube_samples = cube_work / "cubemap-samples.bin";
                }
                else
                {
                    cube_rows.clear();
                    options.runtime_cubemap_vtf.clear();
                    cube_note = "The reflections of the env_cubemap markers are not in this build: " + error +
                                ". The map is built without them and uses the game's default reflection.";
                }
                cube_dds = {};
            }
        }
        options.baked_lighting = map::make_candidate_baked_lighting_callback(lighting);
    }
    map::NavMeshOptions navigation;
    navigation.hull_mask = set.nav_hulls;
    bool graph = set.ai_graph, navmesh = set.navmesh || set.discover_jumps;
    if (!map::select_ai_navigation(snapshot, navigation, navmesh, graph, s.error))
        return;
    if (graph)
    {
        options.ai_graph = map::bsp::make_candidate_ai_graph_callback();
    }
    if (navmesh)
    {
        navigation.discover_traversals = set.discover_jumps;
        navigation.jump_type = set.jump_type;
        navigation.drop_type = set.drop_type;
        navigation.workers = options.workers;
        navigation.memory_budget_bytes = std::size_t(set.nav_memory_mib) * 1024 * 1024;
        navigation.max_slope_degrees = set.nav_slope;
        options.navmesh = set.nav_gpu ? map::make_gpu_candidate_navmesh_callback(navigation)
                                      : map::make_candidate_navmesh_callback(navigation);
    }
    if (set.gpu_preview && s.preview_callback)
    {
        auto preview = s.preview_callback;
        options.preview_lighting = [preview = std::move(preview), cancel = &s.cancel](
                                       map::CompileResult &scene, std::string &backend, std::string &error) {
            return preview(scene, cancel, backend, error);
        };
    }
    if (!cube_work.empty())
    {
        std::error_code cube_ec;
        if (!std::filesystem::create_directory(cube_work, cube_ec) || cube_ec)
        {
            s.error = "Cannot create the cubemap work folder";
            return;
        }
        own_scratch(cube_work);
        std::ofstream stream(cube_work / "cubemap-samples.bin", std::ios::binary);
        stream.write(reinterpret_cast<const char *>(cube_rows.data()), std::streamsize(cube_rows.size()));
        if (!stream)
        {
            stream.close();
            std::filesystem::remove_all(cube_work, cube_ec);
            s.error = "Cannot write the captured cubemap samples";
            return;
        }
        cube_dds = {};
    }
    s.mod_requested = set.make_mod;
    s.mod_started = false;
    s.worker =
        std::thread([owner = &s, snapshot = std::move(snapshot), output = std::move(output), name, revision, bytes,
                     started, source_map_path, project_path = std::move(project_path),
                     project_fingerprint = std::move(project_fingerprint), options = std::move(options),
                     cube_work = std::move(cube_work), cube_note = std::move(cube_note)]() mutable {
            Completion completion;
            completion.map_name = name;
            completion.source_revision = revision;
            completion.source_bytes = bytes;
            completion.source_map_path = std::move(source_map_path);
            completion.source_project_path = std::move(project_path);
            completion.source_project_fingerprint = std::move(project_fingerprint);
            rsr::job_log::Job log("rebuild", "build " + name, &owner->cancel);
            try
            {
                completion.succeeded = map::bsp::compile_candidate(snapshot, output, name, completion.result,
                                                                   completion.error, std::move(options));
                if (completion.succeeded)
                    map::bsp::remove_superseded_builds(completion.result.output_dir, name, completion.source_map_path,
                                                       completion.result.warnings);
                if (!cube_note.empty())
                {
                    completion.result.warnings.push_back(cube_note);
                    completion.result.diagnostics.push_back(
                        {map::CompileDiagnostic::Severity::Warning, {}, cube_note});
                }
            }
            catch (const std::exception &e)
            {
                completion.error = e.what();
            }
            catch (...)
            {
                completion.error = "The build stopped on an unknown error. The log under Details says how far it came";
            }
            if (!completion.succeeded)
                log.fail(completion.error);
            if (!cube_work.empty())
            {
                std::error_code ignored;
                std::filesystem::remove_all(cube_work, ignored);
            }
            completion.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
            owner->pending = std::move(completion);
            owner->finished.store(true, std::memory_order_release);
        });
    s.busy = true;
}
// Plain words for where a build stopped. The last stages re-read the map file RUT itself wrote, so a failure
// there is a RUT problem, not the author's map.
struct StageWords
{
    const char *doing;
    bool self_check;
};
StageWords stage_words(std::string_view stage)
{
    struct Row
    {
        std::string_view stage;
        StageWords words;
    };
    static constexpr Row rows[] = {
        {"Preflight", {"checking the map before building", false}},
        {"SkyRegionPreflight", {"checking the sky area", false}},
        {"Snapshot", {"taking a copy of the map", false}},
        {"Ziplines", {"building ziplines", false}},
        {"Triggers", {"building trigger volumes", false}},
        {"TriggerBinding", {"building trigger volumes", false}},
        {"AssetIsolation", {"packing the materials and models the map uses", false}},
        {"MaterialProviders", {"packing the materials the map uses", false}},
        {"Requirements", {"listing what the map needs", false}},
        {"EventNames", {"reading the animation events", false}},
        {"SpawnRoles", {"placing spawn points", false}},
        {"SpawnCollision", {"checking spawn points", false}},
        {"StaticProps", {"building props", false}},
        {"StaticPropBinding", {"building props", false}},
        {"ParticlePrecache", {"preparing particle effects", false}},
        {"CompileScene", {"turning shapes into game surfaces", false}},
        {"Geometry", {"turning shapes into game surfaces", false}},
        {"Spatial", {"sorting surfaces for the game", false}},
        {"WorldLumps", {"writing the map's world data", false}},
        {"Occluders", {"writing visibility blockers", false}},
        {"LightingPreview", {"lighting the map", false}},
        {"BakedLighting", {"baking lighting", false}},
        {"LightProbes", {"baking light probes", false}},
        {"Entities", {"writing objects and their settings", false}},
        {"WaterProfile", {"adding water", false}},
        {"Water", {"adding water", false}},
        {"Decals", {"adding decals", false}},
        {"NavMesh", {"building AI navigation", false}},
        {"AiGraph", {"building AI navigation", false}},
        {"Validate", {"checking the finished map file", true}},
        {"Container", {"checking the finished map file", true}},
        {"Readback", {"checking the finished map file", true}},
        {"Staging", {"saving the map files", false}},
        {"Publication", {"saving the map files", false}},
    };
    for (const auto &row : rows)
        if (row.stage == stage)
            return row.words;
    return {"building the map", false};
}
// What a map author calls the object: its class and name for entities, "Brush" or "Terrain" for shapes.
std::string object_label(map::ObjectId id)
{
    const auto &document = map_editor_session().document();
    for (const auto &entity : document.entities)
    {
        const auto classname = entity.property("classname");
        if (entity.id == id)
        {
            const auto name = entity.property("targetname");
            return (classname.empty() ? std::string("Object") : classname) +
                   (name.empty() ? std::string{} : " \"" + name + "\"") + " (" + std::to_string(id) + ")";
        }
        for (const auto &brush : entity.brushes)
            if (brush.id == id)
                return "Brush " + std::to_string(id) +
                       (classname.empty() || classname == "worldspawn" ? std::string{} : " of " + classname);
    }
    for (const auto &terrain : document.terrains)
        if (terrain.id == id)
            return (terrain.kind == map::TerrainMeshKind::Decal ? "Decal " : "Terrain ") + std::to_string(id);
    return "Object " + std::to_string(id);
}
// One message: what is wrong, which object (click to select it), how to fix it.
void issue_row(map::CompileDiagnostic::Severity severity, const std::string &message, map::ObjectId object,
               const std::string &stopped, bool current, std::uint64_t revision)
{
    const bool error = severity == map::CompileDiagnostic::Severity::Error;
    ImGui::TextColored(error ? ImVec4{1, .4f, .35f, 1} : ImVec4{1, .77f, .3f, 1}, "%s",
                       error ? "Error" : "Warning");
    if (object)
    {
        ImGui::SameLine();
        ImGui::BeginDisabled(!current);
        // The object reads as a link: click selects and frames it in the viewport.
        if (ImGui::SmallButton(object_label(object).c_str()))
            map_editor_select_build_object(object, revision);
        ImGui::EndDisabled();
        if (current && ImGui::IsItemHovered())
            ImGui::SetTooltip("Select this object in the map");
    }
    // Messages carry their fix after "Fix:"; show it on its own line.
    const auto fix_at = message.find("Fix:");
    std::string what = message.substr(0, fix_at), fix;
    if (fix_at != std::string::npos)
        fix = message.substr(fix_at + 4);
    while (!what.empty() && (what.back() == ' ' || what.back() == '\n'))
        what.pop_back();
    while (!fix.empty() && fix.front() == ' ')
        fix.erase(0, 1);
    ImGui::TextWrapped("%s", what.c_str());
    if (object && current && ImGui::IsItemClicked())
        map_editor_select_build_object(object, revision);
    if (!stopped.empty())
        ImGui::TextWrapped("%s", stopped.c_str());
    if (!fix.empty())
        ImGui::TextWrapped("How to fix: %s", fix.c_str());
    ImGui::Separator();
}
// Errors and warnings of a build, always visible: the failure first, then errors, then warnings.
void issues(const Completion &completion)
{
    const auto &result = completion.result;
    const bool failed = !completion.succeeded && !completion.error.empty() && !result.parallel.cancelled;
    if (result.parallel.cancelled)
        ImGui::TextWrapped("The build was cancelled.");
    if (result.diagnostics.empty() && !failed)
        return;
    const bool current = map_editor_session().revision() == completion.source_revision;
    if (!current)
        ImGui::TextWrapped("The map changed since this build. Build again to select the objects named here.");
    using Severity = map::CompileDiagnostic::Severity;
    std::string stopped;
    if (failed)
    {
        const auto words = stage_words(result.stage);
        stopped = std::string("The build stopped while ") + words.doing + ".";
        if (words.self_check)
            stopped += " This check catches RUT writing a broken map file, so it is a RUT problem, not your map. "
                       "Send the build details below to the RUT developer; removing the last object you added may "
                       "work around it.";
    }
    // The failure itself first. When an error message already states it (with its object), that row carries
    // the stop reason; otherwise the failure gets its own row.
    bool failure_shown = false;
    if (failed)
        for (const auto &issue : result.diagnostics)
            if (issue.severity == Severity::Error && issue.message == completion.error)
            {
                ImGui::PushID("failure");
                issue_row(issue.severity, issue.message, issue.object, stopped, current, completion.source_revision);
                ImGui::PopID();
                failure_shown = true;
                break;
            }
    if (failed && !failure_shown)
    {
        ImGui::PushID("failure");
        issue_row(Severity::Error, completion.error, {}, stopped, current, completion.source_revision);
        ImGui::PopID();
    }
    for (const auto severity : {Severity::Error, Severity::Warning})
        for (std::size_t n = 0; n < result.diagnostics.size(); ++n)
        {
            const auto &issue = result.diagnostics[n];
            if (issue.severity != severity ||
                (failed && issue.severity == Severity::Error && issue.message == completion.error))
                continue;
            ImGui::PushID(static_cast<int>(n));
            issue_row(issue.severity, issue.message, issue.object, {}, current, completion.source_revision);
            ImGui::PopID();
        }
}
void details(const Completion &completion)
{
    const auto &result = completion.result;
    if (!completion.succeeded && !completion.error.empty())
        ImGui::TextWrapped("%s", completion.error.c_str());
    ImGui::TextWrapped("Build time %.2f s. Last step: %s.", completion.seconds, result.stage.c_str());
    ImGui::TextWrapped("%zu triangles, %zu meshes.", result.triangles, result.meshes);
    if (result.parallel.worker_limit)
    {
        const auto &stats = result.parallel;
        ImGui::TextWrapped("CPU: %u of %u threads used, %zu of %zu jobs finished in %.2f ms.", stats.workers,
                           stats.worker_limit, stats.completed, stats.jobs, stats.milliseconds);
        if (stats.clamped)
            ImGui::TextWrapped("Fewer threads ran than asked for: this computer has no more CPUs or memory to give.");
        if (stats.nested_serial)
            ImGui::TextWrapped("Some steps ran on 1 thread because the others were already busy.");
    }
    if (result.particle_effects)
        ImGui::TextWrapped("Particles: %zu effects. Their files were %s, their load scripts were %s.", result.particle_effects,
                           result.particle_providers_ready ? "found" : "not found",
                           result.particle_precache_ready ? "written" : "not written");
    if (result.static_prop_instances)
        ImGui::TextWrapped("Static props: %zu baked, without collision. Their lighting is %s.", result.static_prop_instances,
                           result.static_prop_lighting_ready ? "ready" : "missing");
    if (result.ai_graph_ready)
        ImGui::TextWrapped("AI node graph: %zu hints, %zu nodes, %zu links, %zu jumps and climbs.", result.ai_graph_hints,
                           result.ai_graph_nodes, result.ai_graph_links, result.ai_graph_traverses);
    if (result.isolated_assets)
        ImGui::TextWrapped("Models and materials packed with the map: %zu", result.isolated_assets);
    if (result.baked_lighting)
        ImGui::TextWrapped(
            "Baked lighting: %zu samples, %zu shadow rays (%zu in shadow), %zu lightmap pages, %zu light probes.",
            result.lighting_samples, result.lighting_shadow_rays, result.lighting_shadowed_rays, result.lighting_pages,
            result.lighting_probes);
    if (result.navmesh_hulls)
        ImGui::TextWrapped("NavMesh: %zu hulls, %zu tiles, %zu polygons, %zu separate areas. Made on: %s", result.navmesh_hulls,
                           result.navmesh_tiles, result.navmesh_polygons, result.navmesh_islands,
                           result.navmesh_backend.c_str());
    if (!result.preview_backend.empty())
        ImGui::TextWrapped("Lighting preview: %s", result.preview_backend.c_str());
    if (!result.output_dir.empty())
    {
        ImGui::TextUnformatted("Output folder");
        ImGui::TextWrapped("%s", utf8(result.output_dir).c_str());
    }
    if (!result.retained_staging.empty())
    {
        ImGui::TextUnformatted("Files kept from the failed build");
        ImGui::TextWrapped("%s", utf8(result.retained_staging).c_str());
    }
    if (!result.files.empty() && ImGui::TreeNode("Output files"))
    {
        for (const auto &file : result.files)
            ImGui::TextWrapped("%s (%llu bytes)", file.name.c_str(), static_cast<unsigned long long>(file.bytes));
        if (result.published)
            ImGui::TextWrapped("receipt.json (build settings, checksums and messages)");
        ImGui::TreePop();
    }
    if (!result.warnings.empty() && ImGui::TreeNode("Notes from the compiler"))
    {
        for (const auto &warning : result.warnings)
            ImGui::TextWrapped("%s", warning.c_str());
        ImGui::TreePop();
    }
}
void navmesh_job(NavJob &job, map::Document snapshot, MapBuildSettings set, std::uint64_t revision)
{
    MapNavPreview out;
    out.source_revision = revision;
    rsr::job_log::Job log("rebuild", "navmesh preview", &job.cancel);
    try
    {
        map::CompileOptions compile;
        compile.workers = set.workers;
        compile.parallel_memory_budget = std::size_t(set.scratch_mib) * 1024 * 1024;
        compile.cancel = &job.cancel;
        compile.plan_lightmap_charts = false;
        compile.preview_lighting = false;
        auto scene = rsr::job_log::item("stage", "CompileScene", [&] { return map::compile_scene(snapshot, compile); }, false);
        if (!scene.success || scene.world_triangles.empty())
        {
            std::string why = "There is no solid ground to walk on";
            for (const auto &issue : scene.diagnostics)
                if (issue.severity == map::CompileDiagnostic::Severity::Error)
                {
                    why = issue.message;
                    break;
                }
            throw std::runtime_error(why);
        }
        map::NavMeshOptions nav;
        bool graph = set.ai_graph;
        std::string error;
        if (!map::collect_ai_navigation(snapshot, nav, graph, error))
            throw std::runtime_error(error);
        nav.hull_mask = !nav.required_by.empty() ? map::ai_navigation_profile().all_hulls
                                                 : set.nav_hulls | (graph ? large_hull : 0u);
        nav.workers = set.workers;
        nav.memory_budget_bytes = std::size_t(set.nav_memory_mib) * 1024 * 1024;
        nav.max_slope_degrees = set.nav_slope;
        nav.discover_traversals = set.discover_jumps;
        nav.jump_type = set.jump_type;
        nav.drop_type = set.drop_type;
        nav.cancel = &job.cancel;
        // Steps: scene, each hull, outlines.
        const float steps = float(std::popcount(nav.hull_mask) + 2);
        job.progress.store(1 / steps, std::memory_order_relaxed);
        nav.progress = [&job, steps](std::size_t done, std::size_t) {
            job.progress.store(float(done + 1) / steps, std::memory_order_relaxed);
        };
        if (set.nav_gpu)
            nav.walkability_prepass = [cancel = &job.cancel](std::span<const map::CompileTriangle> triangles,
                                                             float slope, std::vector<std::uint8_t> &classes,
                                                             std::string &backend, std::string &why) {
                return map::run_map_navmesh_gpu_prepass(triangles, slope, classes, backend, why, cancel);
            };
        map::NavMeshResult result;
        if (!map::generate_map_navmeshes(scene, nav, result, error))
            throw std::runtime_error(error);
        const auto specs = map::map_navmesh_hull_specs();
        auto hulls = std::make_shared<std::vector<MapNavPreviewHull>>();
        for (auto &hull : result.hulls)
        {
            MapNavPreviewHull item;
            item.spec = specs.at(unsigned(hull.hull));
            item.polygons = hull.polygons;
            item.islands = hull.islands;
            if (!map::map_navmesh_polygons(hull.bytes, item.shape, error, &job.cancel) ||
                !map::map_navmesh_cells(hull.bytes, item.cells, error, &job.cancel))
                throw std::runtime_error(error);
            hulls->push_back(std::move(item));
        }
        out.hulls = std::move(hulls);
        out.succeeded = true;
    }
    catch (const std::exception &e)
    {
        out.message = first_line(e.what());
        log.fail(e.what());
    }
    catch (...)
    {
        out.message = "The NavMesh could not be made";
        log.fail(out.message);
    }
    if (job.cancel.load(std::memory_order_acquire) && !out.succeeded)
        out.message = "Cancelled";
    out.has_result = true;
    job.pending = std::move(out);
    job.progress.store(1, std::memory_order_relaxed);
    job.finished.store(true, std::memory_order_release);
}
}
void set_map_compile_project_path(std::string path, std::string fingerprint)
{
    auto &s = ensure();
    s.project_path = map_panel_path(path);
    s.project_fingerprint = std::move(fingerprint);
}
std::vector<MapCompileCompletion> take_map_compile_completions()
{
    if (!state)
        return {};
    poll(*state);
    auto result = std::move(state->completions);
    state->completions.clear();
    return result;
}
void set_map_compile_lighting_preview(MapLightingPreviewCallback callback, std::string device_label)
{
    auto &s = ensure();
    s.preview_callback = std::move(callback);
    s.preview_device = std::move(device_label);
    if (!s.preview_callback)
        s.set.gpu_preview = false;
}
void set_map_compile_cubemap_capture(MapCubemapCaptureCallback callback)
{
    ensure().cubemap_capture = std::move(callback);
}
void set_map_compile_particle_precache(map::bsp::CandidatePrecacheCallback callback, std::string provider_label)
{
    auto &s = ensure();
    s.particle_callback = std::move(callback);
    s.particle_provider_label = std::move(provider_label);
}
void set_map_compile_asset_isolation(map::bsp::CandidateAssetIsolationCallback callback, std::string label)
{
    auto &s = ensure();
    s.isolation_callback = std::move(callback);
    s.isolation_provider_label = std::move(label);
}
namespace
{
std::wstring wide(const std::string &text)
{
    if (text.empty())
        return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), w.data(), n);
    return w;
}
// The chosen folder may be any folder inside the game install, such as its mods folder.
std::filesystem::path live_game_root(const std::filesystem::path &chosen, const std::string &executable)
{
    std::error_code ec;
    for (auto folder = chosen; !folder.empty(); folder = folder.parent_path())
    {
        if (std::filesystem::is_regular_file(folder / wide(executable), ec))
            return folder;
        if (folder == folder.parent_path())
            break;
    }
    return chosen;
}
// The saved game install, re-read at most once a second because the panel asks every frame.
std::filesystem::path default_game_folder()
{
    static std::filesystem::path folder;
    static ULONGLONG read_at;
    if (const auto now = GetTickCount64(); !read_at || now - read_at >= 1000)
    {
        folder = map::environment_game_folder();
        read_at = now;
    }
    return folder;
}
} // namespace
std::filesystem::path map_live_game_folder(const MapLiveTestSettings &settings)
{
    if (!settings.game_root.empty())
        return live_game_root(settings.game_root, settings.executable);
    // A chosen mods folder inside an install names that install; otherwise the saved install is used.
    if (!settings.mods_folder.empty())
    {
        auto found = live_game_root(settings.mods_folder, settings.executable);
        std::error_code ec;
        if (std::filesystem::is_regular_file(found / wide(settings.executable), ec))
            return found;
    }
    const auto saved = default_game_folder();
    return saved.empty() ? saved : live_game_root(saved, settings.executable);
}
std::filesystem::path map_live_mods_folder(const MapLiveTestSettings &settings)
{
    if (!settings.mods_folder.empty())
        return settings.mods_folder;
    const auto game = map_live_game_folder(settings);
    return game.empty() ? game : game / "mods";
}
MapBuildSettings &map_build_settings()
{
    return ensure().set;
}
bool map_build_preview_available()
{
    return bool(ensure().preview_callback);
}
std::filesystem::path map_build_parent(const std::filesystem::path &source_map_path)
{
    const auto &set = map_build_settings();
    const auto chosen = set.output.empty() ? source_map_path.parent_path() : set.output;
    return chosen.empty() ? unsaved_build_folder() : chosen;
}
std::string map_build_default_name(const std::filesystem::path &source_map_path)
{
    return map::map_name_from_stem(utf8(source_map_path.stem()));
}
void start_map_build(const std::filesystem::path &source_map_path)
{
    auto &s = ensure();
    poll(s);
    try
    {
        begin(s, source_map_path);
    }
    catch (const std::exception &e)
    {
        s.error = first_line(e.what());
    }
}
MapBuildStatus map_build_status()
{
    auto &s = ensure();
    poll(s);
    MapBuildStatus status;
    const auto mod = s.mod_started ? map_mod_package_status() : MapModPackageStatus{};
    if (s.busy)
    {
        status.busy = true;
        status.cancelling = s.cancel.load(std::memory_order_acquire);
        status.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - s.started).count();
        status.progress =
            s.expected_stages
                ? std::min(.99f, float(s.stages.load(std::memory_order_relaxed)) / float(s.expected_stages))
                : -1.f;
        status.message = status.cancelling ? "Cancelling" : "Building the map";
        status.step = 1;
        status.steps = s.mod_requested ? 2 : 1;
        const auto started = s.stages.load(std::memory_order_relaxed);
        if (const char *name = s.stage_name.load(std::memory_order_relaxed); name && started)
        {
            status.stage = "Stage " + std::to_string(started);
            if (s.expected_stages)
                status.stage += " of " + std::to_string(std::max(started, s.expected_stages));
            status.stage += std::string(": ") + name;
        }
        return status;
    }
    if (mod.busy)
    {
        status.busy = true;
        status.step = status.steps = 2;
        status.message = "Making the game mod";
        status.stage = mod.log.empty() ? "Packing the map into a game mod" : first_line(mod.log.back());
        return status;
    }
    if (!s.error.empty())
    {
        status.has_result = true;
        status.message = s.error;
        return status;
    }
    if (!s.last)
        return status;
    const auto &last = *s.last;
    status.has_result = true;
    status.seconds = last.seconds;
    if (!last.succeeded)
    {
        const bool cancelled = last.result.parallel.cancelled || last.result.stage == "Cancelled";
        status.message = cancelled ? "Build cancelled" : last.error.empty() ? "Build failed" : first_line(last.error);
        return status;
    }
    status.output = last.result.output_dir;
    char line[96];
    if (s.mod_started)
    {
        status.succeeded = mod.succeeded;
        if (mod.succeeded)
        {
            status.output = mod.output;
            std::snprintf(line, sizeof line, "Map and mod ready in %.1f s", last.seconds);
            status.message = line;
        }
        else
            status.message = mod.error.empty() ? "The mod could not be made" : first_line(mod.error);
        return status;
    }
    status.succeeded = true;
    std::snprintf(line, sizeof line, "Map ready in %.1f s", last.seconds);
    status.message = line;
    return status;
}

namespace
{
struct LiveTest
{
    MapLiveTestSettings set; // empty game_root: the saved game install (gamePaks) is used at start
    int stage = 0; // 0 idle, 1 building, 2 installing, 3 finished
    std::thread worker;
    std::atomic<bool> done{false};
    std::atomic<bool> stop{false}; // set on shutdown: the worker stops waiting for the game
    rsr::game::Follower follower;  // the worker's while it runs
    std::mutex told_mutex;
    std::string told, problem; // what the game told last, and the last that went wrong; guarded by told_mutex
    std::size_t problems = 0;
    bool ended = false;
    std::chrono::steady_clock::time_point looked;
    bool ok{};
    std::string message, map;
    std::filesystem::path package, root;
    ~LiveTest()
    {
        stop.store(true, std::memory_order_release);
        if (worker.joinable())
            worker.join();
    }
};
LiveTest &live()
{
    static LiveTest l;
    return l;
}
std::string last_line(const std::string &text)
{
    auto end = text.find_last_not_of("\r\n ");
    if (end == std::string::npos)
        return {};
    const auto newline = text.find_last_of("\r\n", end);
    const auto begin = newline == std::string::npos ? 0 : newline + 1;
    return text.substr(begin, end + 1 - begin);
}
#include "map_live_launch.inl"
void live_fail(LiveTest &l, std::string message)
{
    l.ok = false;
    l.message = std::move(message);
    l.stage = 3;
}
void live_poll(LiveTest &l)
{
    if (l.stage == 1)
    {
        const auto b = map_build_status();
        if (b.busy)
            return;
        if (!b.succeeded)
        {
            live_fail(l, b.message.empty() ? "Build failed" : b.message);
            return;
        }
        auto &s = ensure();
        if (!s.last || b.output.empty())
        {
            live_fail(l, "The mod was not produced");
            return;
        }
        l.map = s.last->map_name;
        l.package = b.output;
        l.root = map_live_game_folder(l.set);
        if (l.root.empty())
        {
            live_fail(l, "Choose the game folder");
            return;
        }
        l.stage = 2;
        l.done = false;
        {
            const std::scoped_lock lock(l.told_mutex);
            l.told = "Installing the mod";
            l.problem.clear();
            l.problems = 0;
            l.ended = false;
        }
        // The worker gets its own copy of the settings; the panel may edit them while it runs.
        l.worker = std::thread([&l, set = l.set, mods = map_live_mods_folder(l.set)] {
            rsr::job_log::Job log("rebuild", "live test " + l.map, &l.stop);
            std::string out;
            const auto receipt = std::filesystem::temp_directory_path() /
                                 ("rut-live-install-" + std::to_string(GetTickCount64()) + ".json");
            std::optional<rsr::job_log::Item> doing(std::in_place, "stage", "Install", false, false);
            const int code =
                // The installed folder keeps the published mod's own folder name (one folder per mod id); a
                // package published straight into the game mods folder is then registered in place.
                universal_run_capture({"maps", "install-published", "--package", utf8(l.package), "--install-dir",
                                       utf8(mods / l.package.filename()), "--out", utf8(receipt)},
                                      out);
            std::error_code ignored;
            std::filesystem::remove(receipt, ignored);
            if (code)
            {
                l.ok = false;
                const auto line = last_line(out);
                l.message = "Install failed" + (line.empty() ? std::string() : ": " + line);
                doing->fail(out);
                log.fail(l.message);
            }
            else
            {
                const auto install_dir = mods / l.package.filename();
                std::string message;
                doing.reset();
                doing.emplace("stage", "Start the game", false, false);
                l.ok = live_preflight(install_dir, l.map, message) &&
                       launch_game(l, set, message);
                l.message = message;
                if (!l.ok && !l.stop)
                {
                    doing->fail(message);
                    log.fail(message);
                }
            }
            doing.reset();
            l.done.store(true, std::memory_order_release);
        });
    }
    if (l.stage == 2 && l.done.load(std::memory_order_acquire))
    {
        if (l.worker.joinable())
            l.worker.join();
        l.stage = 3;
    }
    // The game runs on, and so does what it tells.
    const auto now = std::chrono::steady_clock::now();
    if (l.stage == 3 && !l.ended && now - l.looked > std::chrono::milliseconds(250))
    {
        l.looked = now;
        for (const auto &notice : l.follower.read())
        {
            live_told(l, notice);
            l.ok = l.ok && !l.problems && (notice.kind != rsr::game::Notice::Kind::Ended || notice.passed);
            l.message = l.told;
        }
    }
}
}
MapLiveTestSettings &map_live_test_settings()
{
    return live().set;
}
void start_map_live_test(const std::filesystem::path &source_map_path)
{
    auto &l = live();
    live_poll(l);
    if (l.stage == 1 || l.stage == 2)
        return;
    if (map_build_status().busy)
    {
        live_fail(l, "A build is already running");
        return;
    }
    map_build_settings().make_mod = true;
    l.ok = false;
    l.message.clear();
    l.stage = 1;
    start_map_build(source_map_path);
    const auto b = map_build_status();
    if (!b.busy && !b.succeeded && b.has_result)
        live_fail(l, b.message);
}
MapLiveTestStatus map_live_test_status()
{
    auto &l = live();
    live_poll(l);
    MapLiveTestStatus st;
    if (l.stage == 1)
    {
        const auto b = map_build_status();
        st.busy = true;
        st.message = b.busy ? b.message : "Building the mod";
        st.stage = b.stage;
        st.progress = b.busy ? b.progress : -1.f;
        st.step = b.busy ? b.step : 2;
        st.steps = 3;
    }
    else if (l.stage == 2)
    {
        st.busy = true;
        st.step = st.steps = 3;
        const std::scoped_lock lock(l.told_mutex);
        st.message = l.told;
    }
    else if (l.stage == 3)
    {
        st.has_result = true;
        st.succeeded = l.ok;
        st.message = l.message;
    }
    return st;
}
void draw_map_build_issues()
{
    auto &s = ensure();
    poll(s);
    if (s.last && !s.busy)
        issues(*s.last);
    // A failed mod package is an error of this build: always visible, not only in Details.
    if (s.mod_started && !s.busy)
        if (const auto mod = map_mod_package_status(); !mod.error.empty())
        {
            ImGui::TextColored(ImVec4{1, .4f, .35f, 1}, "%s", "Error");
            ImGui::TextWrapped("%s", mod.error.c_str());
            ImGui::Separator();
        }
}
void draw_map_build_log()
{
    auto &s = ensure();
    poll(s);
    bool any = false;
    if (!s.error.empty())
    {
        ImGui::TextWrapped("%s", s.error.c_str());
        any = true;
    }
    if (s.last)
    {
        details(*s.last);
        any = true;
    }
    if (s.mod_started)
    {
        const auto mod = map_mod_package_status();
        ImGui::SeparatorText("Game mod");
        if (!mod.output.empty())
            ImGui::TextWrapped("%s", utf8(mod.output).c_str());
        if (!mod.log.empty() && ImGui::TreeNode("Mod notes"))
        {
            for (const auto &line : mod.log)
            {
                rsr::ui::log_entry_separator(&line == &mod.log.front());
                ImGui::TextWrapped("%s", line.c_str());
            }
            ImGui::TreePop();
        }
        any = true;
    }
    if (!any)
        ImGui::TextDisabled("No builds yet");
}
void open_map_build_output()
{
    const auto output = map_build_status().output;
    if (!output.empty())
        ShellExecuteW(nullptr, L"open", output.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
void start_map_navmesh_preview()
{
    auto &s = ensure();
    auto &job = s.nav;
    poll_nav(job);
    if (job.busy)
        return;
    const auto &editor = map_editor_session();
    std::size_t bytes{};
    if (!source_size(editor.document(), bytes))
    {
        job.last = {};
        job.last.has_result = true;
        job.last.message = "The map is too large to build";
        return;
    }
    job.cancel.store(false, std::memory_order_release);
    job.finished.store(false, std::memory_order_relaxed);
    job.progress.store(0, std::memory_order_relaxed);
    job.busy = true;
    job.worker = std::thread(navmesh_job, std::ref(job), editor.document(), s.set, editor.revision());
}
void cancel_map_navmesh_preview()
{
    if (state)
        state->nav.cancel.store(true, std::memory_order_release);
}
MapNavPreview map_navmesh_preview()
{
    auto &job = ensure().nav;
    poll_nav(job);
    auto preview = job.last;
    preview.busy = job.busy;
    if (job.busy)
        preview.progress = job.progress.load(std::memory_order_relaxed);
    return preview;
}
void set_map_compile_ai_graph_enabled(bool enabled)
{
    auto &s = ensure();
    s.set.ai_graph = enabled;
    if (enabled)
    {
        s.set.navmesh = true;
        s.set.nav_hulls |= large_hull;
    }
}
bool map_compile_running()
{
    if (!state)
        return false;
    poll(*state);
    return state->busy;
}
bool cancel_map_compile()
{
    if (!state)
        return false;
    poll(*state);
    if (!state->busy)
        return false;
    return !state->cancel.exchange(true, std::memory_order_acq_rel);
}
void draw_map_build_messages()
{
    if (!state)
    {
        ImGui::TextDisabled("No builds yet");
        return;
    }
    auto &s = *state;
    poll(s);
    if (s.busy)
        ImGui::TextUnformatted("Building the map...");
    if (!s.error.empty())
        ImGui::TextWrapped("%s", s.error.c_str());
    if (s.last)
    {
        issues(*s.last);
        details(*s.last);
    }
    else if (!s.busy && s.error.empty())
        ImGui::TextDisabled("No builds yet");
}

void shutdown_map_compile_panel()
{
    state.reset();
}
void test_map_compile_panel()
{
    std::size_t bytes{};
    map::Document document;
    map::Editor editor;
    document = editor.document();
    if (!source_size(document, bytes) || bytes == 0)
        throw std::runtime_error("Build snapshot estimator rejected a normal document");
    SourceBudget budget;
    if (!budget.add(budget.limit) || budget.add(1) || budget.add(std::numeric_limits<std::size_t>::max(), 2))
        throw std::runtime_error("Build source admission overflow/budget checks failed");
    if (!map_name("mp_unit_test") || map_name("../mp_test") || map_name("mp_") || folder_name("../test") ||
        folder_name("test/") || folder_name("test.") || !folder_name("candidate_1"))
        throw std::runtime_error("Build map/folder field admission failed");
    if (cpu_choices() < 1 || cpu_choices() > map::map_worker_hard_limit)
        throw std::runtime_error("Build CPU choice admission failed");
    // A source may still hold a fatal per-object error (two objects sharing one ObjectId stays fatal; broken
    // light values only warn). Preserve that failure's exact source identity through result and disk receipt.
    auto light = editor.add_point_entity("light", {0, 0, 64});
    auto duplicated = editor.document();
    duplicated.entities.push_back(duplicated.entities.back());
    const auto root = std::filesystem::absolute(
        std::filesystem::path("build") /
        ("diagnostic-self-test-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64())));
    std::filesystem::create_directories(root);
    map::bsp::CandidateJobResult failed;
    std::string failure;
    // Duplicate IDs are refused by document validation (Snapshot stage). Lenient builds also carry warnings in
    // diagnostics; exactly one Error must name the duplicated object.
    const bool compiled = map::bsp::compile_candidate(duplicated, root / "candidate",
                                                      map::map_name_from_stem("diagnostic"), failed, failure);
    std::size_t errors = 0;
    bool names_light = false;
    std::string seen;
    for (auto &d : failed.diagnostics)
    {
        seen += " [" + std::to_string(int(d.severity)) + " " + std::to_string(d.object) + " " + d.message + "]";
        if (d.severity == map::CompileDiagnostic::Severity::Error)
            ++errors, names_light = d.object == light;
    }
    if (compiled || failed.stage != "Snapshot" || failed.published || errors != 1 || !names_light)
        throw std::runtime_error("Failed build lost its source geometry diagnostic (stage " + failed.stage + ":" +
                                 seen + ")");
    std::ifstream input(failed.retained_staging / "failure-receipt.json", std::ios::binary);
    std::string json{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    rapidjson::Document receipt;
    receipt.Parse(json.data(), json.size());
    // The receipt mirrors the result: every diagnostic, of which exactly one error names the duplicated object.
    bool receipt_good = !receipt.HasParseError() && receipt.IsObject() && receipt.HasMember("diagnostics") &&
                        receipt["diagnostics"].IsArray() && receipt["diagnostics"].Size() == failed.diagnostics.size();
    std::size_t receipt_errors = 0;
    if (receipt_good)
        for (auto &d : receipt["diagnostics"].GetArray())
        {
            if (!d.IsObject() || !d.HasMember("severity") || !d["severity"].IsString())
            {
                receipt_good = false;
                break;
            }
            if (std::string_view(d["severity"].GetString()) == "error")
            {
                ++receipt_errors;
                receipt_good = receipt_good && d.HasMember("object") && d["object"].IsUint64() &&
                               d["object"].GetUint64() == light;
            }
        }
    if (!receipt_good || receipt_errors != 1 || std::filesystem::exists(root / "candidate"))
        throw std::runtime_error("Failed build diagnostic receipt was lost or a failed candidate was published");
    std::atomic_bool cancelled{false};
    {
        State owner;
        owner.worker = std::thread([&] {
            auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
            while (!owner.cancel.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            cancelled.store(owner.cancel.load(std::memory_order_acquire), std::memory_order_release);
        });
    }
    if (!cancelled.load(std::memory_order_acquire))
        throw std::runtime_error("Build owner did not request cancellation before joining its worker");
}
}
