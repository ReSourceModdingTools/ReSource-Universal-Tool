#include "engine/effect_thumbnails.hpp"
#include "engine/ui_kit.hpp"
#include "foundation/cpu_sample.hpp"
#include "foundation/dialogs.hpp"
#include "foundation/job_log.hpp"
#include "foundation/part_version.hpp"
#include "foundation/target_game.hpp"
#include "foundation/ui_tutorial.hpp"
#include "foundation/ui_drive.hpp"
#include "foundation/local_folder.hpp"
#include "engine/ui_thumbnails.hpp"
#include "foundation/background.hpp"
#include "engine/ui_command_palette.hpp"
#include "formats/parallel_open.hpp"
#include "formats/bc_decode.hpp"
#include <charconv>
#include "formats/file_stat_cache.hpp"
#include "formats/game_material_packages.hpp"
#include "engine/model_material.hpp"
#include "engine/material_preview.hpp"
#include "engine/studio_render.hpp"
#include "formats/map_model_thumbnails.hpp"
#include "rapidjson/document.h"
#include "foundation/resource_pool.hpp"
#include "foundation/process_lock.hpp"
#include <wrl/client.h>
#include "formats/atlas.hpp"
#include "engine/scene_view.hpp"
#include "foundation/universal.hpp"
#include "formats/contextual_export.hpp"
#include "formats/model_metadata.hpp"
#include "formats/rig_profile.hpp"
#include "formats/datapoint_animation.hpp"
#include "foundation/core.hpp"
#include "formats/staging.hpp"
#include "formats/datatable.hpp"
#include "foundation/text.hpp"
#include "formats/efct.hpp"
#include "formats/efct_edit.hpp"
#include "foundation/guid.hpp"
#include "formats/rpak_codec.hpp"
#include "formats/patch_document.hpp"
#include "formats/rpak_chain.hpp"
#include "formats/audio.hpp"
#include "formats/settings.hpp"
#include "formats/rpak_resident_models.hpp"
#include "formats/wrap.hpp"
#include "formats/blender_bridge.hpp"
#include "formats/cast_export.hpp"
#include "formats/rmax_export.hpp"
#include "formats/model_script_export.hpp"
#include "formats/asset_locator.hpp"
#include "formats/collision.hpp"
#include "formats/texture_export_options.hpp"
#include "formats/efct_pipeline.hpp"
#include "formats/alpha_cli_formats.hpp"
#include "formats/export_dedup.hpp"
#include "formats/sequence_context.hpp"
#include "formats/sequence.hpp"
#include "formats/tf2_model_preview.hpp"
#include <cmath>
#include <limits>
#include <atomic>
#include <chrono>
#include <fstream>
#include <cstdio>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <thread>
#include <mutex>
#include "formats/map_audio_entities.hpp"
#include "modules/ReWire/script_check.hpp"
#include "modules/ReBuild/map_collision_check.hpp"
#include "modules/ReBuild/map_bsp_source_world_native32.hpp"
#include "modules/ReBuild/map_bsp_source_lighting.hpp"
#include "modules/ReBuild/map_tf2_s3_lighting.hpp"
#include "formats/native_package_revision.hpp"
#include "modules/ReBuild/map_source_scene_assembly.hpp"
#include "modules/ReBuild/map_source_environment_volume.hpp"
#include "modules/ReBuild/map_source_sky_routing.hpp"
#include "modules/ReBuild/map_source_cubemap_runtime.hpp"
#include "modules/ReBuild/map_source_audio.hpp"
#include "modules/ReBuild/map_source_color_correction.hpp"
#include "formats/color_lut.hpp"
#include "modules/ReBuild/map_bsp_source_world_render.hpp"
#include "modules/ReBuild/map_bsp_source_render_bindings.hpp"
#include "modules/ReBuild/map_entity_inspection_cli.hpp"
#include "modules/ReBuild/map_editor_quick_presets.hpp"
#include "modules/ReBuild/map_static_prop_serialization_cli.hpp"
#include "modules/ReBuild/map_world_collision_packet.hpp"
#include "modules/ReBuild/map_rebuild_collision.hpp"
#include "modules/ReBuild/map_cover_candidates.hpp"
#include "modules/ReBuild/map_bsp_import.hpp"
#include "modules/ReBuild/map_bsp_import_props.hpp"
#include "modules/ReBuild/map_bsp_recover_cli.hpp"
#include "modules/ReBuild/map_bsp_hierarchy.hpp"
#include "modules/ReBuild/map_bsp_split.hpp"
#include "engine/map_graphics_device.hpp"
#include "modules/ReBuild/map_terrain_preview_lod.hpp"
#include "modules/ReBuild/map_baked_scene.hpp"
#include "modules/ReBuild/map_ai_graph_inspect.hpp"
#include "modules/ReBuild/map_baked_preview.hpp"
#include "modules/ReBuild/map_ai_graph_bake.hpp"
#include "modules/ReBuild/map_ai_graph_entities.hpp"
#include "modules/ReBuild/map_ai_graph.hpp"
#include "modules/ReBuild/map_ai_graph_cli.hpp"
#include "formats/map_guard_duty.hpp"
#include "formats/map_npc_authoring.hpp"
#include "formats/map_path_eval.hpp"
#include "modules/ReBuild/map_face_edit.hpp"
#include "modules/ReBuild/map_gameplay_surface_ui.hpp"
#include "modules/ReBuild/map_zipline_ui.hpp"
#include "modules/ReBuild/map_geometry_transform_ui.hpp"
#include "modules/ReBuild/map_skybox.hpp"
#include "modules/ReBuild/map_sky_presets.hpp"
#include "modules/ReBuild/map_skybox_compile.hpp"
#include "modules/ReBuild/map_skybox_spatial.hpp"
#include "modules/ReBuild/map_cell_box_classifier.hpp"
#include "modules/ReBuild/map_terrain_hydraulic.hpp"
#include "modules/ReBuild/map_move_snap.hpp"
#include "modules/ReBuild/map_move_targets.hpp"
#include "modules/ReBuild/map_move_collide.hpp"
#include "modules/ReBuild/map_marquee.hpp"
#include "modules/ReBuild/map_zipline.hpp"
#include "modules/ReBuild/map_trigger_placement.hpp"
#include "formats/map_lighting_volumes.hpp"
#include "modules/ReBuild/map_entity_previews.hpp"
#include "formats/map_trigger_compile.hpp"
#include "modules/ReBuild/map_brush_models.hpp"
#include "modules/ReBuild/map_terrain_stitch.hpp"
#include "formats/map_static_props.hpp"
#include "modules/ReBuild/map_brush_clip.hpp"
#include "foundation/map_asset_browser.hpp"
#include "formats/map_trigger_designer.hpp"
#include "formats/map_material_audit.hpp"
#include "modules/ReBuild/map_flat_collision.hpp"
#include "formats/map_editor.hpp"
#include "modules/ReBuild/map_recovery.hpp"
#include "modules/ReBuild/map_empty_map.hpp"
#include "modules/ReBuild/map_starting_map.hpp"
#include "modules/ReBuild/map_editor_preview.hpp"
#include "modules/ReBuild/map_compute_backend.hpp"
#include "modules/ReBuild/map_gpu_compute.hpp"
#include "modules/ReBuild/map_gpu_surface.hpp"
#include "formats/map_authoring_tools.hpp"
#include "modules/ReBuild/map_water_compile.hpp"
#include "modules/ReBuild/map_decal_compile.hpp"
#include "formats/map_particle_precache.hpp"
#include "modules/ReBuild/map_mod_package.hpp"
#include "modules/ReBuild/map_mod_vpk_convert.hpp"
#include "modules/ReBuild/map_build_pipeline.hpp"
#include "formats/map_baked_lighting.hpp"
#include "modules/ReBuild/map_baked_cache.hpp"
#include "formats/map_navmesh.hpp"
#include "formats/map_streamdb.hpp"
#include "formats/rb_ai_navigation.hpp"
#include "modules/ReBuild/map_navmesh_gpu.hpp"
#include "formats/map_asset_isolation_pipeline.hpp"
#include "engine/map_asset_preview.hpp"
#include "formats/rpak.hpp"
#include "modules/ReBuild/map_asset_preview_probe.hpp"
#include "modules/ReBuild/map_water_partition.hpp"
#include "modules/ReBuild/map_water_spatial.hpp"
#include "modules/ReBuild/map_water_bsp_collision.hpp"
#include "modules/ReBuild/map_water_document.hpp"
#include "modules/ReBuild/map_water_render.hpp"
#include "modules/ReBuild/map_water_compiler.hpp"
#include "modules/ReBuild/map_water_material_report.hpp"
#include "modules/ReBuild/map_water_vertex.hpp"
#include "modules/ReBuild/map_water_bsp_render.hpp"
#include "modules/ReBuild/map_water_atlas.hpp"
#include "modules/ReBuild/map_water_records.hpp"
#include "modules/ReBuild/map_water_pipeline.hpp"
#include "modules/ReBuild/map_water_profile.hpp"
#include "modules/ReBuild/map_water_candidate_validate.hpp"
#include "modules/ReBuild/map_cubemap.hpp"
#include "modules/ReBuild/map_blender_bridge.hpp"
#include "formats/map_project_io.hpp"
#include "formats/map_compile.hpp"
#include "formats/map_bsp_job.hpp"
#include "formats/map_compile_panel.hpp"
#include "foundation/map_material_binding.hpp"
#include "formats/map_material_roles.hpp"
#include "modules/ReBuild/map_face_surface.hpp"
#include "formats/material.hpp"
#include "formats/animation_preview.hpp"
#include "foundation/keybindings.hpp"
#include <memory>
#include <unordered_map>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace rsr
{
void test_game_material_packages();
void test_text_file_kinds();
void test_script_api();
void test_map_script_links();
void test_map_cheat_sheet(const std::filesystem::path &copy = {});
void test_convar_catalog();
int run_job_log_case(const std::string &name);
int run_material_census(const std::vector<std::string> &args);
}
namespace rsr::map
{
void test_map_bsp_spatial();
}
// The asset CLI (parse, run, self-test) lives in main_cli_run.cpp. This keeps the global using-directive the
// anonymous namespace carried, so unqualified lookup in wmain is unchanged.
namespace
{
using namespace rsr;
}
namespace rsr
{
int run_cli_checked(const std::vector<std::string> &arguments);
}
namespace
{
// A GUI-subsystem application never allocates a console on desktop launch.
// CLI invocations may attach to the caller's terminal, preserving redirections.
void attach_command_console()
{
    const auto output = GetStdHandle(STD_OUTPUT_HANDLE), error = GetStdHandle(STD_ERROR_HANDLE);
    const auto usable = [](HANDLE h) {
        return h && h != INVALID_HANDLE_VALUE && GetFileType(h) != FILE_TYPE_UNKNOWN;
    };
    const bool redirectedOutput = usable(output), redirectedError = usable(error);
    if (AttachConsole(ATTACH_PARENT_PROCESS))
    {
        FILE *file = nullptr;
        if (redirectedOutput)
            SetStdHandle(STD_OUTPUT_HANDLE, output);
        else
            _wfreopen_s(&file, L"CONOUT$", L"w", stdout);
        if (redirectedError)
            SetStdHandle(STD_ERROR_HANDLE, error);
        else
            _wfreopen_s(&file, L"CONOUT$", L"w", stderr);
    }
}
// Commands say on the error stream when they first have to read game files, and what went wrong with them.
void report_index_progress()
{
    rsr::watch_installed_asset_index([](const rsr::InstalledIndexStatus &now) {
        static std::mutex mutex;
        static auto last = std::chrono::steady_clock::now();
        std::lock_guard lock(mutex);
        const auto time = std::chrono::steady_clock::now();
        if (now.reading && now.read && time - last >= std::chrono::seconds(1))
        {
            last = time;
            std::cerr << "Reading game files: " << now.done << " of " << now.total << std::endl;
        }
        if (!now.reading && now.read && !now.notice.empty())
            std::cerr << "Game files with problems:\n" << now.notice << std::endl;
    });
}
bool gui_arguments(const std::vector<std::string> &args)
{
    if (args.empty() || args[0] == "gui" || args[0] == "--open" || args[0] == "map-editor")
        return true;
    for (const auto &arg : args)
    {
        auto ext = rsr::lower(rsr::path_text(rsr::path_utf8(arg).extension()));
        if (ext != ".rpak" && ext != ".vpk" && ext != ".wav" && ext != ".mbnk")
            return false;
    }
    return true;
}
}
namespace rsr
{
int run_ui_capture(const std::vector<std::string> &args);
}

static int run_command(int argc, wchar_t **argv);
namespace rsr::map { int run_map_reference_self_test(const std::string &save_path = {}); }
namespace rsr { void list_rui_images(const std::filesystem::path &folder, std::ostream &out); }
#ifndef RUT_RELEASE
namespace rsr::ui { int effect_pictures_self_test(std::size_t cards); }
namespace rsr { void test_rui_preview_values(const std::filesystem::path &game, const std::string &python); }
#endif
// The unpacked image of a package, for the tools that read its contents themselves.
static void write_decoded(const std::string &from, const std::string &to)
{
    auto destination = rsr::path_utf8(to);
    if (rsr::fs::exists(destination))
        throw rsr::Error("Decoder destination exists");
    auto package = rsr::open_rpak(rsr::path_utf8(from));
    std::ofstream output(destination, std::ios::binary);
    if (!output.write(reinterpret_cast<const char *>(package.storage->data()),
                      std::streamsize(package.storage->size())))
        throw rsr::Error("Cannot write normalized RUI package");
}
RUT_VERSIONED_PART(decode, (const void *)write_decoded);
// Same exit contract as the GUI (imgui_gui.cpp) and --ui-capture: once a command has its result, the process ends
// here. Detached background readers (shared asset index and its package scans, sky presets, prop pick trees) may
// still run and use module statics; returning would destroy those statics under them during static destruction.
// Every command's own files are closed by the time it returns; flushing covers the standard streams.
int wmain(int argc, wchar_t **argv)
{
    rsr::prepare_process_lock();
    rsr::CpuSample processor_time;
    const int result = run_command(argc, argv);
    processor_time.finish();
    rsr::job_log::close();
    std::cout.flush();
    std::cerr.flush();
    std::fflush(nullptr);
    TerminateProcess(GetCurrentProcess(), UINT(result));
    return result;
}
namespace rsr::universal_internal
{
bool start_job_report(const std::string &id); // app/universal.cpp
}
static int run_command(int argc, wchar_t **argv)
{
    // Join the thumbnail workers before the CRT starts exit: a worker that initialises a static (or waits on a
    // service) while static destructors run never comes back. Covers every command, including early returns.
    struct JoinWorkers
    {
        ~JoinWorkers()
        {
            rsr::ui::effect_pictures_shutdown();
            rsr::ui::thumbnails_shutdown();
            rsr::background::finish();
        }
    } join_workers;
    bool gui_launch = argc <= 1;
    rsr::job_log::reports_with(&rsr::universal_internal::start_job_report);
    try
    {
        std::vector<std::string> args;
        for (int i = 1; i < argc; ++i)
        {
            auto length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, argv[i], -1, nullptr, 0, nullptr, nullptr);
            if (length <= 0)
                throw rsr::Error("Invalid command-line Unicode");
            std::string value(static_cast<std::size_t>(length), '\0');
            if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, argv[i], -1, value.data(), length, nullptr,
                                     nullptr))
                throw rsr::Error("Cannot decode command line");
            value.pop_back();
            args.push_back(std::move(value));
        }
        if (args.size() == 2 && args.front() == "--retriever-argv")
        {
            const auto response = rsr::path_utf8(args[1]);
            const auto raw = rsr::read_file(response);
            rapidjson::Document values;
            values.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(
                reinterpret_cast<const char *>(raw.data()), raw.size());
            if (!values.IsArray() || values.Empty())
                throw rsr::Error("Invalid ReSearch arguments");
            args.clear();
            for (const auto &value : values.GetArray())
            {
                if (!value.IsString() ||
                    std::string_view(value.GetString(), value.GetStringLength()).find('\0') != std::string_view::npos)
                    throw rsr::Error("Invalid ReSearch argument");
                args.emplace_back(value.GetString(), value.GetStringLength());
            }
            // Response files use exactly the ReSearch parser and dispatcher.
            // Do not reinterpret their contents as GUI or desktop tool requests.
            attach_command_console();
            rsr::universal_find_game_install();
            report_index_progress();
            return rsr::run_cli_checked(args);
        }

        // The game, before any command: a name (target-games.json) or a folder. A command keeps it to its end; a window
        // that is opened with it shows it as the chosen one.
        std::string game;
        if (!args.empty() && (args.front() == "--game" || args.front().starts_with("--game=")))
        {
            const bool joined = args.front() != "--game";
            if (!joined && args.size() < 2)
                throw rsr::Error("Missing value after --game");
            game = joined ? args.front().substr(7) : args[1];
            if (const auto *named = rsr::target_games::find(game))
                game = named->id;
            else if (std::error_code ec; !fs::is_directory(rsr::path_utf8(game), ec))
            {
                std::string names;
                for (const auto &one : rsr::target_games::all())
                    names += (names.empty() ? "" : ", ") + one.id;
                throw rsr::Error("No game is named " + game + ". Names: " + names + ", or its folder");
            }
            const int taken = joined ? 1 : 2;
            args.erase(args.begin(), args.begin() + taken);
            argv += taken; // some commands read it themselves
            argc -= taken;
            SetEnvironmentVariableW(L"RUT_BUILD_GAME", rsr::path_utf8(game).c_str());
        }

        // Before anything reads the settings: the driver works on settings of its own.
        if (!args.empty() && (args.front() == "ui-drive" || args.front() == "ui-drive-self-test"))
        {
            attach_command_console();
            return args.front() == "ui-drive" ? rsr::ui_drive::command(args) : rsr::ui_drive::self_test();
        }
        rsr::universal_find_game_install();
        if (!args.empty() && args.front() == "--ui-capture")
            return rsr::run_ui_capture(args);
        gui_launch = gui_arguments(args);
        if (gui_launch && !game.empty())
        {
            SetEnvironmentVariableW(L"RUT_BUILD_GAME", nullptr);
            if (rsr::target_games::find(game))
                rsr::universal_choose_game(game);
            else
                rsr::universal_save_game_install(rsr::path_text(fs::absolute(rsr::path_utf8(game)), false));
        }
        if (!gui_launch)
        {
            // Another game that is chosen while the command runs is for the next one.
            if (const auto now = rsr::target_games::token(); !now.empty())
                SetEnvironmentVariableW(L"RUT_BUILD_GAME", now.c_str());
            SetEnvironmentVariableW(L"RUT_SAY_GAME", L"1");
            attach_command_console();
            report_index_progress();
        }
        if (!args.empty() && args[0] == "setup")
            return rsr::universal_setup(args);
        if (!args.empty() && (args[0] == "efct-new" || args[0] == "efct-pack" || args[0] == "efct-unpack" ||
                              args[0] == "efct-templates" || args[0] == "efct-encode-check"))
        {
            std::vector<std::wstring> wide(argv + 1, argv + argc);
            return rsr::efct_edit::run_cli(wide);
        }
        if (!args.empty() && args[0] == "model-material-census")
            return rsr::run_material_census(args);
        if (args.size() >= 3 && args[0] == "model-material-probe")
        {
            std::vector<rsr::Package> packages;
            packages.push_back(rsr::open_vpk(rsr::path_utf8(args[1])));
            for (std::size_t i = 3; i < args.size(); ++i)
                packages.push_back(rsr::open_rpak(rsr::path_utf8(args[i])));
            const rsr::Asset *asset = nullptr;
            const auto wanted = rsr::lower(args[2]);
            for (const auto &a : packages[0].assets)
                if (rsr::lower(a.name) == wanted)
                    asset = &a;
            if (!asset)
                throw rsr::Error("Model not found");
            auto model = rsr::preview_tf2_model(packages[0], *asset);
            auto gpu = rsr::create_map_hardware_device();
            Microsoft::WRL::ComPtr<ID3D11Device> device = gpu.device;
            Microsoft::WRL::ComPtr<ID3D11DeviceContext> context = gpu.context;
            rsr::ModelMaterialLibrary library(packages, device.Get());
            bool ready = true;
            std::cout << "{\"materials\":[";
            bool comma = false;
            for (const auto &m : model.materials)
            {
                auto b = m.guid ? library.resolve(m.guid) : library.resolve_vpk(m.name, model.material_search_paths);
                if (comma)
                    std::cout << ",";
                comma = true;
                std::cout << "{\"declared\":" << rsr::json_string(m.name)
                          << ",\"resolved\":" << rsr::json_string(b.name) << ",\"ready\":" << (b ? "true" : "false")
                          << ",\"blocker\":" << rsr::json_string(b.blocker) << "}";
                if (!b)
                    ready = false;
            }
            std::cout << "]}\n";
            return ready ? 0 : 1;
        }
        // The studio renderer (engine/studio_render.hpp) without a window: 1 model of a package, its materials found in
        // that package and the others given.
        if (!args.empty() && args[0] == "model-studio-render")
        {
            if (args.size() < 4)
                throw rsr::Error("model-studio-render PACKAGE MODEL OUT.png [PACKAGE...] [--style textured|wire|clay] "
                                 "[--side PIXELS]");
            auto packages = std::make_shared<std::vector<rsr::Package>>();
            const auto open = [&](const std::string &path) {
                const auto file = rsr::path_utf8(path);
                packages->push_back(rsr::lower(rsr::path_text(file.extension(), false)) == ".vpk"
                                        ? rsr::open_vpk(file)
                                        : rsr::open_rpak_mapped(file));
            };
            rsr::MaterialPreviewRequest request;
            request.studio = rsr::studio_render::Textured;
            request.side = 1024;
            open(args[1]);
            for (std::size_t i = 4; i < args.size(); ++i)
                if (args[i] == "--style" && i + 1 < args.size())
                {
                    const auto &style = args[++i];
                    request.studio = style == "textured" ? rsr::studio_render::Textured
                                     : style == "wire"   ? rsr::studio_render::Wire
                                     : style == "clay"   ? rsr::studio_render::Clay
                                                         : 0u;
                    if (!request.studio)
                        throw rsr::Error("Unknown studio style: " + style);
                }
                else if (args[i] == "--side" && i + 1 < args.size())
                    request.side = unsigned(std::stoul(args[++i]));
                else
                    open(args[i]);
            const auto wanted = rsr::lower(args[2]);
            const auto &first = packages->front();
            const auto asset = std::find_if(first.assets.begin(), first.assets.end(),
                                            [&](const rsr::Asset &a) { return rsr::lower(a.name) == wanted; });
            if (asset == first.assets.end())
                throw rsr::Error("Model not found: " + args[2]);
            rsr::Bytes source;
            const bool studio = rsr::is_vpk_package(first);
            request.model = std::make_shared<const rsr::ModelPreview>(
                studio ? rsr::preview_tf2_model(first, *asset, &source) : rsr::preview_model(first, *asset));
            std::string pose;
            if (auto posed = studio ? rsr::map::studio_reference_pose(source, *request.model, pose)
                                    : rsr::map::model_reference_pose(*packages, first, *asset, *request.model, pose))
                request.model = std::move(posed);
            request.package_set = packages;
            auto gpu = rsr::create_map_hardware_device();
            const auto result = rsr::material_preview_render_now(request, gpu.device.Get(), gpu.context.Get());
            if (!result.error.empty())
                throw rsr::Error(result.error);
            const auto png = rsr::encode_texture_png(unsigned(result.image.width), unsigned(result.image.height),
                                                     result.image.rgba);
            std::ofstream out(rsr::path_utf8(args[3]), std::ios::binary);
            out.write(reinterpret_cast<const char *>(png.data()), std::streamsize(png.size()));
            if (!out)
                throw rsr::Error("Could not write " + args[3]);
            std::cout << "{\"model\":" << rsr::json_string(asset->name) << ",\"pose\":" << rsr::json_string(pose)
                      << ",\"width\":" << result.image.width
                      << ",\"height\":" << result.image.height << "}\n";
            return 0;
        }
        if (!args.empty() && args[0] == "command-palette-self-test" && args.size() <= 2)
        {
            rsr::ui::palette::self_test(args.size() > 1 ? args[1].c_str() : nullptr);
            return 0;
        }
        if (!args.empty() && args[0] == "tutorial-self-test" && args.size() <= 2)
            return rsr::ui::tutorial::self_test(args.size() > 1 && args[1] == "--list");
#ifndef RUT_RELEASE // release builds leave tests/ out
        if (!args.empty() && args[0] == "effect-pictures-self-test" && args.size() <= 2)
            return rsr::ui::effect_pictures_self_test(args.size() > 1 ? std::stoul(args[1]) : 60);
#endif
        if (!args.empty() && args[0] == "ui-kit-self-test" && args.size() <= 2)
        {
            rsr::ui::test_ui_kit(args.size() > 1 ? args[1].c_str() : nullptr);
            std::cout << "{\"passed\":true,\"suite\":\"ui-kit\"}\n";
            return 0;
        }
        if (args.size() >= 3 && args[0] == "map-model-tiles-self-test")
        {
            std::vector<std::string> models;
            unsigned pixels = 0;
            for (std::size_t i = 2; i < args.size(); ++i)
                if (!args[i].empty() && std::isdigit(static_cast<unsigned char>(args[i][0])))
                    pixels = unsigned(std::stoul(args[i]));
                else
                    models.push_back(args[i]);
            const int failed = rsr::map::map_model_tiles_self_test(rsr::path_utf8(args[1]), pixels, models);
            std::cout << "{\"passed\":" << (failed ? "false" : "true") << ",\"suite\":\"map-model-tiles\",\"failed\":"
                      << failed << "}\n";
            return failed ? 1 : 0;
        }
        if (args.size() >= 2 && args[0] == "map-sky-preview-self-test")
        {
            std::vector<std::string> maps;
            unsigned pixels = 0;
            for (std::size_t i = 2; i < args.size(); ++i)
                if (!args[i].empty() && std::isdigit(static_cast<unsigned char>(args[i][0])))
                    pixels = unsigned(std::stoul(args[i]));
                else
                    maps.push_back(args[i]);
            const int failed = rsr::map::map_sky_presets_preview_self_test(rsr::path_utf8(args[1]), pixels, maps);
            std::cout << "{\"passed\":" << (failed ? "false" : "true") << ",\"suite\":\"map-sky-preview\",\"failed\":"
                      << failed << "}\n";
            return failed ? 1 : 0;
        }
        if (!args.empty() && args[0] == "ui-thumbnails-self-test" && args.size() <= 2)
        {
            rsr::ui::test_ui_thumbnails(args.size() > 1 ? args[1].c_str() : nullptr);
            std::cout << "{\"passed\":true,\"suite\":\"ui-thumbnails\"}\n";
            return 0;
        }
        if (args.size() == 2 && args[0] == "efct-ui-self-test")
        {
            rsr::run_scene_ui_test(args[1].c_str());
            std::cout << "{\"passed\":true,\"suite\":\"efct-ui\"}\n";
            return 0;
        }
#ifndef RUT_RELEASE
        if (args.size() == 3 && args[0] == "rui-preview-values-self-test")
        {
            rsr::test_rui_preview_values(rsr::path_utf8(args[1]), args[2]);
            std::cout << "{\"passed\":true,\"suite\":\"rui-preview-values\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"scene-self-test"})
        {
            rsr::test_scene_view();
            std::cout << "{\"passed\":true,\"suite\":\"scene\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-audio-compile-test"})
        {
            rsr::map::test_map_audio_compile();
            std::cout << "{\"passed\":true,\"suite\":\"native-map-audio-compilation\",\"classes\":8}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-particle-self-test"})
        {
            rsr::map::test_map_particle_precache();
            std::cout << "{\"passed\":true,\"suite\":\"map-particle-precache\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-tf2-s3-lighting-self-test"})
            return rsr::map::test_tf2_s3_lighting();
        if (args == std::vector<std::string>{"map-source-scene-assembly-self-test"})
        {
            rsr::map::test_map_source_scene_assembly();
            std::cout << "{\"passed\":true}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-source-world-native32-self-test"})
        {
            rsr::map::test_map_source_world_native32_analysis();
            std::cout << "{\"passed\":true}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-source-world-render-self-test"})
        {
            rsr::map::test_map_source_world_render_analysis();
            std::cout << "{\"passed\":true}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-source-render-bindings-self-test"})
        {
            rsr::map::test_map_bsp_source_render_bindings();
            std::cout << "{\"passed\":true}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-render-attributes-self-test"})
        {
            rsr::map::test_map_bsp_import_render_attributes();
            std::cout << "{\"passed\":true}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-entity-inspection-self-test"})
        {
            rsr::map::test_map_entity_inspection();
            std::cout << "{\"passed\":true}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-world-collision-self-test"})
        {
            rsr::map::bsp::test_world_collision_packet();
            std::cout << "{\"passed\":true,\"suite\":\"independent-world-collision-packet\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-bsp-hierarchy-self-test"})
        {
            rsr::map::bsp::test_map_bsp_hierarchy();
            rsr::map::bsp::test_map_static_props();
            std::cout << "{\"passed\":true,\"suite\":\"scalable-native-map-visibility\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-vertex-color-self-test"})
        {
            rsr::map::test_map_vertex_color();
            std::cout << "{\"passed\":true,\"suite\":\"native-map-vertex-rgba\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-bsp-recovery-self-test"})
        {
            rsr::map::test_map_bsp_import_props();
            std::cout << "{\"passed\":true,\"suite\":\"native-map-prop-entity-recovery\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-bsp-import-self-test"})
        {
            rsr::map::test_map_bsp_import();
            std::cout << "{\"passed\":true,\"suite\":\"compiled-world-import\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-skybox-native-self-test"})
        {
            rsr::map::test_map_cell_box_classifier();
            rsr::map::bsp::test_map_skybox_spatial();
            rsr::map::test_map_skybox_compile();
            std::cout << "{\"passed\":true,\"suite\":\"native-sky-structure-and-source-admission\","
                         "\"runtime_verified\":false}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-cover-candidates-self-test"})
        {
            rsr::map::test_map_cover_candidates();
            std::cout << "{\"passed\":true,\"suite\":\"cover-candidate-generation\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-terrain-lod-self-test"})
        {
            rsr::map::test_map_terrain_preview_lod();
            std::cout << "{\"passed\":true,\"suite\":\"terrain-preview-lod\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-baked-scene-self-test"})
        {
            rsr::map::test_map_baked_scene();
            std::cout << "{\"passed\":true,\"suite\":\"compiled-baked-scene\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-ai-graph-inspect-self-test"})
        {
            rsr::map::test_map_ai_graph_inspection();
            std::cout << "{\"passed\":true,\"suite\":\"ai-graph-readonly-inspector\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-baked-preview-self-test"})
        {
            rsr::map::test_map_baked_preview();
            std::cout << "{\"passed\":true,\"suite\":\"baked-atlas-preview\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-editor-improvements-self-test"})
        {
            rsr::map::test_map_geometry_transform();
            rsr::map::test_map_geometry_transform_ui();
            rsr::map::test_map_skybox();
            rsr::map::test_map_terrain_hydraulic();
            std::cout << "{\"passed\":true,\"suite\":\"editor-transform-sky-camera-hydraulic\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-ai-graph-bake-self-test"})
        {
            rsr::map::test_map_ai_graph_entities();
            rsr::map::test_map_ai_graph_bake();
            rsr::map::bsp::test_map_ai_graph_candidate();
            std::cout << "{\"passed\":true,\"suite\":\"native-cover-graph-bake-and-package\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-ai-graph-self-test"})
        {
            rsr::map::test_map_ai_graph();
            std::cout << "{\"passed\":true,\"suite\":\"native-ai-graph-codec\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-gameplay-collision-self-test"})
        {
            rsr::map::test_map_gameplay_collision();
            std::cout << "{\"passed\":true,\"suite\":\"gameplay-collision-contents\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-face-edit-self-test"})
        {
            rsr::map::test_map_npc_authoring();
            rsr::map::duty::test_map_guard_duty();
            if (const auto why = rsr::map::path::test_map_path_eval(); !why.empty())
                throw std::runtime_error("path evaluator: " + why);
            rsr::map::test_map_face_edit();
            rsr::map::test_map_gameplay_surface();
            rsr::map::test_map_gameplay_surface_ui();
            std::cout << "{\"passed\":true,\"suite\":\"face-edit-and-gameplay-authoring\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-splice-self-test"})
        {
            rsr::test_map_rebuild_splice();
            std::cout << "{\"passed\":true,\"suite\":\"map-rebuild-splice\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-move-self-test"})
        {
            rsr::map::test_map_move_snap();
            rsr::map::test_map_move_targets();
            rsr::map::test_map_move_collide();
            rsr::map::test_map_marquee();
            std::cout << "{\"passed\":true,\"suite\":\"map-move-snap-marquee\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-brush-clip-self-test"})
        {
            rsr::map::test_map_brush_clip();
            std::cout << "{\"passed\":true,\"suite\":\"convex-brush-clipping\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-asset-browser-self-test"})
        {
            rsr::map::test_map_asset_browser();
            std::cout << "{\"passed\":true,\"suite\":\"unified-map-asset-browser\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-trigger-designer-self-test"})
        {
            rsr::map::test_map_trigger_designer();
            std::cout << "{\"passed\":true,\"suite\":\"trigger-browser-designer\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-trigger-designer-ui-self-test"})
        {
            rsr::map::test_map_trigger_designer_ui();
            std::cout << "{\"passed\":true,\"suite\":\"trigger-designer-ui\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-terrain-stitch-self-test"})
        {
            rsr::map::test_map_terrain_stitch();
            std::cout << "{\"passed\":true,\"suite\":\"terrain-stitch\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-material-audit-self-test"})
        {
            rsr::map::test_map_material_audit();
            std::cout << "{\"passed\":true,\"suite\":\"material-audit\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-recovery-self-test"})
        {
            rsr::map::test_map_recovery();
            rsr::test_map_editor_recovery();
            std::cout << "{\"passed\":true,\"suite\":\"map-recovery\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-terrain-brush-self-test"})
        {
            rsr::map::test_map_terrain_brush();
            rsr::map::test_map_terrain_refine();
            rsr::map::test_map_terrain_layers();
            std::cout << "{\"passed\":true,\"suite\":\"terrain-brush\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-zipline-self-test"})
        {
            rsr::map::test_map_zipline();
            rsr::map::test_map_zipline_ui();
            std::cout << "{\"passed\":true,\"suite\":\"zipline\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-trigger-place-self-test"})
        {
            rsr::map::test_map_trigger_placement();
            std::cout << "{\"passed\":true,\"suite\":\"trigger-placement\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-brush-models-self-test"})
        {
            rsr::map::bsp::test_map_brush_models();
            std::cout << "{\"passed\":true,\"suite\":\"brush-models\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-trigger-compile-self-test"})
        {
            rsr::map::bsp::test_map_trigger_compile();
            rsr::map::bsp::test_map_lighting_volumes();
            rsr::map::entity_previews::test_entity_previews();
            std::cout << "{\"passed\":true,\"suite\":\"trigger-compile\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-static-props-self-test"})
        {
            rsr::map::bsp::test_map_static_props();
            std::cout << "{\"passed\":true,\"suite\":\"static-props\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-flat-collision-self-test"})
        {
            rsr::map::test_map_flat_collision();
            std::cout << "{\"passed\":true,\"suite\":\"flat-collision-coverage\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-lighting-self-test"})
        {
            rsr::map::test_map_baked_lighting();
            std::cout << "{\"passed\":true,\"suite\":\"native-baked-lighting\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-asset-isolation-self-test"})
        {
            rsr::map::test_map_asset_isolation();
            rsr::map::test_map_cubemap_projection();
            std::cout << "{\"passed\":true,\"suite\":\"native-asset-isolation\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-navmesh-gpu-self-test"})
        {
            rsr::map::test_map_navmesh_gpu_prepass();
            std::cout << "{\"passed\":true,\"suite\":\"native-navmesh-gpu-walkability\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-collision-check-self-test"})
        {
            rsr::map::collision_check::test_map_collision_check();
            std::cout << "{\"passed\":true,\"suite\":\"map-collision-check\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-navmesh-self-test"})
        {
            rsr::map::test_map_navmesh();
            std::cout << "{\"passed\":true,\"suite\":\"native-navmesh\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"text-tools-self-test"})
        {
            rsr::test_text_file_kinds();
            rsr::test_script_api();
            rsr::test_map_script_links();
            rsr::test_map_cheat_sheet();
            rsr::test_convar_catalog();
            std::cout << "{\"passed\":true,\"suite\":\"text-tools\"}\n";
            return 0;
        }
        if (args.size() == 2 && args[0] == "job-log-self-test")
            return rsr::run_job_log_case(args[1]);
        if (args == std::vector<std::string>{"map-streamdb-self-test"})
        {
            rsr::map::test_map_streamdb();
            std::cout << "{\"passed\":true,\"suite\":\"map-streamdb\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-live-terrain-self-test"})
        {
            rsr::test_map_live_terrain_paint();
            std::cout << "{\"passed\":true,\"suite\":\"live-terrain-drag\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-mod-self-test"})
        {
            rsr::map::test_map_mod_package();
            rsr::map::test_map_mod_vpk_convert();
            rsr::test_rpak_resident_models();
            std::cout << "{\"passed\":true,\"suite\":\"map-mod-package\"}\n";
            return 0;
        }
        // rui-images FOLDER: the hash of every UI atlas image the folder's packages hold, 1 per line.
        if (args.size() == 2 && args[0] == "rui-images")
        {
            rsr::list_rui_images(std::filesystem::u8path(args[1]), std::cout);
            return 0;
        }
        // map-reference-self-test [--save RMAP]: --save also writes the authored reference map project.
        if (!args.empty() && args[0] == "map-reference-self-test" &&
            (args.size() == 1 || (args.size() == 3 && args[1] == "--save")))
            return rsr::map::run_map_reference_self_test(args.size() == 3 ? args[2] : std::string{});
        // starting-map-self-test [--save RMAP]: --save also writes the empty map project.
        if (!args.empty() && args[0] == "starting-map-self-test" &&
            (args.size() == 1 || (args.size() == 3 && args[1] == "--save")))
        {
            rsr::map::test_starting_map();
            rsr::test_map_editor_start();
            rsr::map::test_empty_map(args.size() == 3 ? rsr::path_utf8(args[2]) : rsr::fs::path{});
            std::cout << "{\"passed\":true,\"suite\":\"starting-map\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-authoring-self-test"})
        {
            rsr::map::test_map_numeric_parsing();
            rsr::map::test_map_decal_tool();
            rsr::map::bsp::test_map_decal_compile();
            rsr::map::test_map_terrain_paint();
            rsr::map::test_map_terrain_brush();
            rsr::map::test_map_vegetation_scatter();
            rsr::map::test_map_authoring_tools();
            rsr::map::test_map_water_document();
            rsr::map::test_map_water_render();
            rsr::map::test_map_water_vertex();
            rsr::map::test_map_water_atlas();
            rsr::map::test_map_water_records();
            rsr::map::test_map_water_pipeline();
            rsr::map::test_map_water_profile();
            rsr::map::bsp::test_map_water_candidate_validate();
            rsr::map::bsp::test_map_water_bsp_render();
            rsr::map::test_map_water_compiler();
            rsr::map::test_map_water_compile();
            rsr::map::test_map_water_partition();
            rsr::map::test_map_water_spatial();
            rsr::map::bsp::test_map_water_bsp_collision();
            rsr::map::test_map_bsp_spatial();
            std::cout << "{\"passed\":true,\"suite\":\"map-authoring-tools\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-compute-self-test"})
        {
            rsr::map::test_map_parallel();
            rsr::map::test_map_compile_parallel();
            rsr::map::test_map_gpu_compute();
            rsr::map::test_map_gpu_surface();
            std::cout << "{\"passed\":true,\"suite\":\"map-cpu-and-gpu-compute\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"keybindings-self-test"})
            return rsr::keys::self_test();
        if (args == std::vector<std::string>{"map-editor-self-test"})
        {
            // One progress line per stage on stderr, flushed, so a crash names the stage it happened in.
            auto stage = [](const char *name, auto &&run) {
                std::cerr << "[map-editor-self-test] " << name << std::endl;
                run();
            };
            stage("docked layout", [] { rsr::test_map_editor_docked_layout(); });
            stage("canvas", [] { rsr::test_map_editor_canvas(); });
            stage("cubemap", [] { rsr::test_map_cubemap(); });
            stage("compile panel", [] { rsr::test_map_compile_panel(); });
            stage("material binding", [] { rsr::map::test_map_material_binding(); });
            std::cout << "{\"passed\":true,\"suite\":\"map-editor-canvas-build-and-materials\"}\n";
            return 0;
        }
        if (args == std::vector<std::string>{"map-bridge-self-test"})
        {
            rsr::map::test_map_blender_bridge();
            std::cout << "{\"passed\":true,\"suite\":\"map-bridge\"}\n";
            return 0;
        }
#endif
        if (args.size() == 2 && args[0] == "map-ai-graph-inspect")
        {
            rsr::map::AiGraphInspection graph;
            std::string error;
            if (!rsr::map::load_ai_graph_inspection(rsr::path_utf8(args[1]), graph, error))
                throw rsr::Error(error);
            std::cout << "{\"valid\":true,\"engine_ready\":false,\"source_sha256\":"
                      << rsr::json_string(graph.source_sha256) << ",\"map_revision\":" << graph.readback.map_revision
                      << ",\"script_revision\":" << graph.readback.compatibility
                      << ",\"legacy_nodes\":" << graph.path_nodes.size()
                      << ",\"legacy_links\":" << graph.path_links.size()
                      << ",\"script_nodes\":" << graph.script_nodes.size() << ",\"clusters\":" << graph.clusters.size()
                      << ",\"hints\":" << graph.raw_hints.size() << ",\"hulls\":[";
            bool comma = false;
            for (const auto &hull : graph.hulls)
            {
                if (comma)
                    std::cout << ',';
                comma = true;
                std::cout << "{\"zones\":" << hull.zones << ",\"raw_bits\":" << hull.bits << ",\"words\":" << hull.words
                          << ",\"set_bits\":" << hull.set_bits << '}';
            }
            std::cout << "],\"raw_script_bit_counts\":[";
            comma = false;
            for (auto count : graph.script_bit_counts)
            {
                if (comma)
                    std::cout << ',';
                comma = true;
                std::cout << count;
            }
            std::cout << "]}\n";
            return 0;
        }
        if (!args.empty() && args[0] == "map-cover-candidates")
            return rsr::map::run_map_cover_candidates_cli(args);
        if (args.size() == 2 && args[0] == "map-bsp-inventory")
            return rsr::map::run_map_bsp_import_cli(args);
        if (!args.empty() && args[0] == "map-recover-bsp")
            return rsr::map::run_map_bsp_recover_cli(args);
        if (!args.empty() && args[0] == "native-package-revise")
            return rsr::map::run_native_package_revision_cli(args);
        if (!args.empty() && args[0] == "map-source-lightmap-bindings")
            return rsr::map::run_map_source_lightmap_bindings_cli(args);
        if (!args.empty() && args[0] == "map-tf2-s3-lighting")
            return rsr::map::run_tf2_s3_lighting_cli(args);
        if (!args.empty() && args[0] == "map-source-scene-assembly")
            return rsr::map::run_map_source_scene_assembly_cli(args);
        if (!args.empty() && args[0] == "map-source-environment")
            return rsr::map::run_map_source_environment_assembly_cli(args);
        if (!args.empty() && args[0] == "map-source-sky-routing")
            return rsr::map::run_map_source_sky_routing_cli(args);
        if (!args.empty() && args[0] == "map-source-cubemaps")
            return rsr::map::run_map_source_cubemap_runtime_cli(args);
        if (!args.empty() && args[0] == "map-source-audio")
            return rsr::map::run_map_source_audio_assembly_cli(args);
        if (args == std::vector<std::string>{"color-lut-self-test"})
        {
            rsr::color_lut::self_test();
            std::cout << "{\"passed\":true}\n";
            return 0;
        }
        if (!args.empty() && args[0] == "color-lut")
            return rsr::color_lut::run_cli(args);
        if (!args.empty() && args[0] == "map-source-color-correction")
            return rsr::map::run_map_source_color_correction_cli(args);
        if (!args.empty() && args[0] == "map-source-world-render-native32-analysis")
            return rsr::map::run_map_source_world_native32_analysis_cli(args);
        if (!args.empty() && args[0] == "map-source-world-render-analysis")
            return rsr::map::run_map_source_world_render_analysis_cli(args);
        if (!args.empty() && args[0] == "map-bsp-render-bindings")
            return rsr::map::run_map_bsp_source_render_bindings_cli(args);
        if (!args.empty() && args[0] == "map-bsp-render-attributes")
            return rsr::map::run_map_bsp_render_attributes_cli(args);
        if (!args.empty() && args[0] == "map-harvest-presets")
            return rsr::map::quick_presets::run_cli(args);
        if (!args.empty() && args[0] == "map-inspect-entities")
            return rsr::map::run_map_entity_inspection_cli(args);
        if (!args.empty() && args[0] == "map-rebuilder-collision-scene")
            return rsr::map::run_rebuild_collision_scene(args);
        if (!args.empty() && (args[0] == "map-collision-binding-base" || args[0] == "map-apply-world-collision"))
            return rsr::map::bsp::run_world_collision_packet_cli(args);
        if (args.size() >= 3 && args[0] == "map-material-source-report")
        {
            rsr::map::Document document;
            rsr::map::BspImportReport source;
            std::string error;
            if (!rsr::map::load_titanfall2_bsp(rsr::path_utf8(args[1]), document, source, error))
                throw rsr::Error(error);
            std::set<std::string> unique;
            for (const auto &mesh : document.terrains)
                for (const auto &material : mesh.materials)
                    unique.insert(material);
            std::vector<std::string> names(unique.begin(), unique.end());
            std::vector<rsr::fs::path> paths;
            bool gpu = false;
            for (std::size_t n = 2; n < args.size(); ++n)
            {
                if (args[n] == "--gpu")
                    gpu = true;
                else
                    paths.push_back(rsr::path_utf8(args[n]));
            }
            auto packages = rsr::map::load_map_asset_provider_packages(paths);
            rsr::MapGraphicsDevice device;
            if (gpu)
                device = rsr::create_map_hardware_device();
            std::cout << rsr::map::map_material_source_report(packages, device.device.Get(), names) << '\n';
            return 0;
        }
        if (!args.empty() && args[0] == "map-import-bsp")
            return rsr::map::run_map_bsp_import_cli(args);
        if (args.size() == 2 && args[0] == "map-baked-lighting-inspect")
        {
            rsr::map::BakedLightingPreview preview;
            std::string error;
            if (!rsr::map::load_baked_lighting_preview(rsr::path_utf8(args[1]), preview, error))
                throw rsr::Error(error);
            std::cout << "{\"valid\":true,\"engine_ready\":false,\"source_sha256\":"
                      << rsr::json_string(preview.source_sha256) << ",\"map_revision\":" << preview.map_revision
                      << ",\"charts\":" << preview.charts.size() << ",\"pages\":[";
            bool comma = false;
            for (const auto &page : preview.pages)
            {
                if (comma)
                    std::cout << ',';
                comma = true;
                std::cout << "{\"width\":" << page.width << ",\"height\":" << page.height
                          << ",\"baked_surface\":" << (page.baked_surface ? "true" : "false") << '}';
            }
            std::cout << "]}\n";
            return 0;
        }
        if (!args.empty() &&
            (args[0] == "map-ai-graph-validate" || args[0] == "map-navmesh-from-bsp" || args[0] == "map-ai-graph-bake"))
            return rsr::map::run_map_ai_graph_cli(args);
        if (!args.empty() &&
            (args[0] == "map-navmesh-generate" || args[0] == "map-navmesh-validate" || args[0] == "map-navmesh-query"))
            return rsr::map::run_map_navmesh_cli(args);
        if (!args.empty() && args[0] == "map-surface-types")
            return rsr::map::collision_check::run_map_surface_types_cli(args);
        if (!args.empty() && args[0] == "map-collision-check")
            return rsr::map::collision_check::run_map_collision_check_cli(args);
        if (!args.empty() && args[0] == "map-streamdb-inspect")
            return rsr::map::run_map_streamdb_cli(args);
        if (!args.empty() && args[0] == "map-asset-preview-probe")
            return rsr::map::run_map_asset_preview_probe(args);
        if (!args.empty() && args[0] == "map-face-surface")
        {
            // The ReBuild "Create displacement from brush face" edit, headless.
            if (args.size() < 5)
                throw rsr::Error("map-face-surface MAP.rmap OUT.rmap BRUSH_ID FACE_INDEX [--cells COLUMNS ROWS] "
                                 "[--offset N] [--noise AMPLITUDE SCALE SEED] [--anchor-boundary] [--replace-brush] "
                                 "[--material-size WIDTH HEIGHT]");
            auto path = rsr::path_utf8(args[1]);
            auto bytes = rsr::read_file(path);
            rsr::map::Document document;
            std::string error;
            if (!rsr::map::parse_project(std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()),
                                         document, error))
                throw rsr::Error(error);
            rsr::map::FaceSurfaceOptions options;
            auto value = [&](std::size_t &i) {
                if (++i == args.size())
                    throw rsr::Error("Missing map-face-surface option value");
                return std::stod(args[i]);
            };
            for (std::size_t i = 5; i < args.size(); ++i)
            {
                if (args[i] == "--cells")
                {
                    options.columns = unsigned(value(i));
                    options.rows = unsigned(value(i));
                }
                else if (args[i] == "--offset")
                    options.normal_offset = value(i);
                else if (args[i] == "--noise")
                {
                    options.noise_amplitude = value(i);
                    options.noise_scale = value(i);
                    options.noise_seed = std::uint64_t(value(i));
                }
                else if (args[i] == "--anchor-boundary")
                    options.preserve_boundary = true;
                else if (args[i] == "--replace-brush")
                    options.keep_original_brush = false;
                else if (args[i] == "--material-size")
                {
                    options.material_width = unsigned(value(i));
                    options.material_height = unsigned(value(i));
                }
                else
                    throw rsr::Error("Unknown map-face-surface option: " + args[i]);
            }
            rsr::map::Editor editor;
            if (!editor.load_document(std::move(document), error))
                throw rsr::Error(error);
            rsr::map::ObjectId created{};
            const rsr::map::FaceRef face{rsr::map::ObjectId(std::stoull(args[3])), std::size_t(std::stoull(args[4]))};
            if (!rsr::map::apply_face_surface(editor, face, options, created, error))
                throw rsr::Error(error);
            std::string text;
            if (!rsr::map::serialize_project(editor.document(), text, error))
                throw rsr::Error(error);
            {
                std::ofstream out(rsr::path_utf8(args[2]), std::ios::binary | std::ios::trunc);
                if (!out.write(text.data(), std::streamsize(text.size())))
                    throw rsr::Error("Cannot write the output map project");
            }
            std::cout << "{\"surface\":" << created << "}\n";
            return 0;
        }
        if (!args.empty() && args[0] == "map-serialize-static-props")
            return rsr::map::run_static_prop_serialization_cli(args);
        if (!args.empty() && (args[0] == "map-isolate-assets" || args[0] == "map-isolate-package"))
            return rsr::map::run_map_asset_isolation(args);
        if (!args.empty() && args[0] == "map-particle-precache")
            return rsr::map::run_map_particle_precache(args);
        if (!args.empty() && args[0] == "map-package-mod")
            return rsr::map::run_map_mod_package(std::span<const std::string>(args).subspan(1));
        if (!args.empty() && args[0] == "map-mod-repair")
            return rsr::map::run_map_mod_repair(std::span<const std::string>(args).subspan(1));
        if (!args.empty() && args[0] == "model-pak-check")
            return rsr::run_model_pak_check(std::span<const std::string>(args).subspan(1));
        if (!args.empty() && args[0] == "script-check")
            return rsr::rewire::run_script_check(std::span<const std::string>(args).subspan(1));
        if (!args.empty() && args[0] == "map-mod-to-rpak")
            return rsr::map::run_map_mod_vpk_convert(std::span<const std::string>(args).subspan(1));
        if (!args.empty() && args[0] == "water-material-report")
            return rsr::run_water_material_report(args);
        if (!args.empty() && args[0] == "--map-capture")
            return rsr::run_map_capture(args); // headless map screenshot (map_editor_preview.cpp)
        if (args.size() >= 2 && args[0] == "map-editor-render")
        {
            bool demo = false, has_eye = false, has_target = false;
            rsr::map::Vec3 preview_eye{}, preview_target{};
            unsigned width = 1912, height = 1020;
            std::string mapfile, preview_panel;
            std::vector<rsr::fs::path> paths;
            // Bounded by the D3D11 render-target size the preview renders into, not by a fixed digit count.
            auto dimension = [](const std::string &value) {
                constexpr unsigned maximum = D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;
                if (value.empty() || value.size() > std::to_string(maximum).size() ||
                    value.find_first_not_of("0123456789") != std::string::npos)
                    throw rsr::Error("Preview dimensions must be positive integers up to " + std::to_string(maximum));
                const auto number = std::stoul(value);
                if (!number || number > maximum)
                    throw rsr::Error("Preview dimensions must be positive integers up to " + std::to_string(maximum));
                return static_cast<unsigned>(number);
            };
            std::size_t next = 2;
            if (next < args.size() && !args[next].starts_with("--"))
            {
                if (next + 1 >= args.size())
                    throw rsr::Error("Preview width requires height");
                width = dimension(args[next]);
                height = dimension(args[next + 1]);
                next += 2;
            }
            for (; next < args.size(); ++next)
            {
                if (args[next] == "--demo")
                    demo = true;
                else if (args[next] == "--map")
                {
                    if (++next == args.size() || !mapfile.empty())
                        throw rsr::Error("Use one --map FILE");
                    mapfile = args[next];
                }
                else if (args[next] == "--panel")
                {
                    if (++next == args.size())
                        throw rsr::Error("--panel requires an inspector name");
                    preview_panel = args[next];
                }
                else if (args[next] == "--eye" || args[next] == "--look-at")
                {
                    bool eye = args[next] == "--eye";
                    if (next + 3 >= args.size() || (eye ? has_eye : has_target))
                        throw rsr::Error("Camera requires exactly three coordinates per option");
                    auto number = [&]() {
                        auto value = args[++next];
                        std::size_t end{};
                        double n = std::stod(value, &end);
                        if (end != value.size() || !std::isfinite(n) || std::abs(n) > 1e7)
                            throw rsr::Error("Invalid preview camera coordinate");
                        return n;
                    };
                    rsr::map::Vec3 value;
                    value.x = number();
                    value.y = number();
                    value.z = number();
                    if (eye)
                    {
                        preview_eye = value;
                        has_eye = true;
                    }
                    else
                    {
                        preview_target = value;
                        has_target = true;
                    }
                }
                else if (args[next] == "--provider")
                {
                    if (++next == args.size())
                        throw rsr::Error("Use explicit --provider RPAKs");
                    paths.push_back(rsr::path_utf8(args[next]));
                }
                else
                    throw rsr::Error("Unknown map preview option " + args[next]);
            }
            if (demo && !mapfile.empty())
                throw rsr::Error("Choose a demo or an authored map, not both");
            // Reject an existing output before loading anything: failing later (after the map, asset workers and GPU
            // state are live) tore the process down mid-load and crashed (rc 139) instead of reporting the error.
            if (std::error_code ec; rsr::fs::exists(rsr::path_utf8(args[1]), ec))
                throw rsr::Error("Map preview requires a new output file");
            if (!paths.empty())
                rsr::map::map_assets_set_packages(rsr::map::load_map_asset_provider_packages(paths));
            if (!mapfile.empty())
            {
                std::string error;
                if (!rsr::map_editor_load_path(rsr::path_utf8(mapfile), error))
                    throw rsr::Error(error);
            }
            if (demo)
            {
                rsr::map::Editor sample;
                sample.add_box({-256, -256, -24}, {256, 256, 0}, "authored/floor");
                sample.add_box({-80, -50, 0}, {16, 46, 96}, "authored/block");
                sample.add_box({80, 60, 0}, {144, 124, 160}, "authored/pillar");
                auto light = sample.add_point_entity("light", {100, -100, 180});
                sample.set_entity_property(light, "_light", "255 205 155 400");
                std::string error;
                if (!rsr::map_editor_replace_document(sample.document(), error))
                    throw rsr::Error(error);
                rsr::map_editor_enable_demo_effects();
            }
            if (!preview_panel.empty() && !rsr::map_editor_select_inspector(preview_panel))
                throw rsr::Error("Unknown map inspector " + preview_panel);
            if (has_eye != has_target)
                throw rsr::Error("Use --eye and --look-at together");
            if (has_eye)
            {
                std::string error;
                if (!rsr::map_editor_set_camera(preview_eye, preview_target, error))
                    throw rsr::Error(error);
            }
            if (const char *select = rsr::env_setting("RSR_PREVIEW_SELECT"))
            { /* "a-b" or "a,b,c" object ids */
                std::vector<rsr::map::ObjectId> ids;
                std::string list = select;
                std::size_t at = 0;
                while (at < list.size())
                {
                    auto end = list.find(',', at);
                    auto item = list.substr(at, end == std::string::npos ? std::string::npos : end - at);
                    if (auto dash = item.find('-'); dash != std::string::npos && dash > 0)
                    {
                        auto a = std::stoull(item.substr(0, dash)), b = std::stoull(item.substr(dash + 1));
                        for (auto id = a; id <= b; ++id)
                        {
                            ids.push_back(id);
                            if (id == b) // b may be the largest id; stop before ++id wraps
                                break;
                        }
                    }
                    else if (!item.empty())
                        ids.push_back(std::stoull(item));
                    if (end == std::string::npos)
                        break;
                    at = end + 1;
                }
                std::string error;
                if (!rsr::map_editor_select_objects(ids, error))
                    throw rsr::Error(error);
            }
            rsr::render_map_editor_preview(rsr::path_utf8(args[1]), width, height, demo);
            std::cout << "{\"rendered\":true,\"window_created\":false}\n";
            return 0;
        }
        if (args.size() == 2 && args[0] == "map-validate-candidate")
        {
            auto path = rsr::path_utf8(args[1]);
            rsr::map::bsp::Container image;
            std::string error;
            bool okay = rsr::map::bsp::read_container(path, image, error) &&
                        rsr::map::bsp::validate_authored_candidate(image, error);
            std::cout << "{\"schema\":\"resource-map-candidate-validation-v1\",\"valid\":" << (okay ? "true" : "false")
                      << ",\"engine_ready\":false,\"materials_verified\":false,\"error\":" << rsr::json_string(error)
                      << "}\n";
            return okay ? 0 : 1;
        }
        if (args.size() >= 2 && (args[0] == "map-material-plan" || args[0] == "map-material-probe"))
        {
            const bool probe = args[0] == "map-material-probe";
            if ((!probe && args.size() != 2) || (probe && args.size() < 3))
                throw rsr::Error("Use map-material-plan BSP or map-material-probe BSP RPAK [RPAK...]");
            auto path = rsr::path_utf8(args[1]);
            rsr::map::bsp::Container image;
            std::string error;
            if (!rsr::map::bsp::read_container(path, image, error) ||
                !rsr::map::bsp::validate_authored_candidate(image, error))
                throw rsr::Error(error);
            rsr::View textures{image.lumps[2].bytes}, names{image.lumps[15].bytes};
            std::vector<std::string> surfaces;
            // Names are bounded by their lump, the real extent of the string table.
            for (std::size_t offset = 0; offset < textures.bytes.size(); offset += 16)
                surfaces.push_back(names.cstring(textures.u32(offset), names.bytes.size()));
            rsr::map::WorldMaterialBindingPlan plan;
            if (!rsr::map::plan_world_material_bindings(surfaces, plan, error))
                throw rsr::Error(error);
            std::vector<rsr::Package> packages;
            std::set<rsr::fs::path> paths;
            for (std::size_t i = 2; i < args.size(); ++i)
            {
                auto provider = rsr::fs::canonical(rsr::path_utf8(args[i]));
                if (!paths.insert(provider).second)
                    throw rsr::Error("The same material provider was supplied twice");
                auto header_bytes = rsr::read_range(provider, 0, 128);
                rsr::View header{header_bytes};
                if (header.u32(0) != 0x6b615052 || header.u16(4) != 8)
                    throw rsr::Error("World material probe requires an S3 version 8 RPAK");
                auto p = rsr::open_rpak_mapped(provider);
                packages.push_back(std::move(p));
            }
            struct Ref
            {
                std::size_t package, index;
            };
            std::unordered_map<std::uint64_t, std::vector<Ref>> providers;
            for (std::size_t pi = 0; pi < packages.size(); ++pi)
                for (std::size_t ai = 0; ai < packages[pi].assets.size(); ++ai)
                {
                    auto id = packages[pi].assets[ai].guid;
                    if (id && !packages[pi].assets[ai].part)
                        providers[id].push_back({pi, ai});
                }
            struct ProbeResult
            {
                std::string status, provider_path, detail;
                std::size_t missing = 0;
                std::vector<std::uint64_t> unresolved;
            };
            // Requirements are independent reads of the mapped providers: probe in parallel, print in plan order.
            std::vector<ProbeResult> results(plan.requirements.size());
            rsr::parallel_for_budgeted(results.size(), {}, 0, [&](std::size_t r) {
                const auto &requirement = plan.requirements[r];
                auto &[status, provider_path, detail, missing, unresolved] = results[r];
                status = probe ? "missing-provider" : "not-probed";
                auto found = providers.find(requirement.guid);
                if (probe && found != providers.end())
                {
                    if (found->second.size() != 1)
                        status = "duplicate-providers";
                    else
                    {
                        auto ref = found->second.front();
                        const auto &p = packages[ref.package];
                        const auto &asset = p.assets[ref.index];
                        provider_path = rsr::path_text(p.path);
                        if (asset.type != "matl")
                            status = "wrong-asset-type";
                        else
                            try
                            {
                                auto info = rsr::material_preview_info(p, asset);
                                if (rsr::string_to_guid(info.name) != asset.guid)
                                {
                                    status = "material-identity-mismatch";
                                }
                                else if (!info.shader_set)
                                {
                                    status = "missing-shader-set";
                                }
                                else if (info.shader_family != "wldc")
                                    status = "wrong-shader-family";
                                else
                                {
                                    status = "provider-found";
                                    std::vector<std::uint64_t> pending = asset.dependencies;
                                    pending.push_back(info.shader_set);
                                    pending.push_back(info.snapshot);
                                    pending.push_back(info.texture_animation);
                                    pending.insert(pending.end(), info.textures.begin(), info.textures.end());
                                    std::set<std::uint64_t> seen;
                                    seen.insert(asset.guid);
                                    while (!pending.empty())
                                    {
                                        auto id = pending.back();
                                        pending.pop_back();
                                        if (!id || !seen.insert(id).second)
                                            continue;
                                        auto dep = providers.find(id);
                                        if (dep == providers.end() || dep->second.size() != 1)
                                        {
                                            ++missing;
                                            unresolved.push_back(id);
                                            continue;
                                        }
                                        auto next = dep->second.front();
                                        const auto &dependency = packages[next.package].assets[next.index];
                                        pending.insert(pending.end(), dependency.dependencies.begin(),
                                                       dependency.dependencies.end());
                                    }
                                    if (missing)
                                        status = "unresolved-dependencies";
                                }
                            }
                            catch (const std::exception &e)
                            {
                                status = "material-decode-failed";
                                detail = e.what();
                            }
                    }
                }
            });
            std::cout
                << "{\"schema\":\"resource-world-material-bindings-v1\",\"engine_ready\":false,"
                    "\"materials_verified\":false,\"runtime_residency_verified\":false,\"requirements\":[";
            bool comma = false, complete = probe;
            for (std::size_t r = 0; r < results.size(); ++r)
            {
                const auto &requirement = plan.requirements[r];
                const auto &[status, provider_path, detail, missing, unresolved] = results[r];
                if (comma)
                    std::cout << ',';
                comma = true;
                if (probe && status != "provider-found")
                    complete = false;
                std::cout << "{\"surface\":" << rsr::json_string(requirement.surface_name)
                          << ",\"asset\":" << rsr::json_string(requirement.asset_path)
                          << ",\"guid\":" << rsr::json_string("0x" + rsr::hex64(requirement.guid))
                          << ",\"status\":" << rsr::json_string(status)
                          << ",\"provider\":" << rsr::json_string(provider_path)
                          << ",\"unresolved_dependencies\":" << missing << ",\"detail\":" << rsr::json_string(detail)
                          << ",\"unresolved_guids\":[";
                bool guid_comma = false;
                for (auto id : unresolved)
                {
                    if (guid_comma)
                        std::cout << ',';
                    guid_comma = true;
                    std::cout << rsr::json_string("0x" + rsr::hex64(id));
                }
                std::cout << "]}";
            }
            std::cout << "],\"provider_closure_found\":" << (complete ? "true" : "false") << ",\"warnings\":[";
            comma = false;
            for (const auto &warning : plan.warnings)
            {
                if (comma)
                    std::cout << ',';
                comma = true;
                std::cout << rsr::json_string(warning);
            }
            std::cout << "]}\n";
            return !probe || complete ? 0 : 1;
        }
        if ((args.size() == 2 && args[0] == "map-inspect") || (args.size() >= 2 && args[0] == "map-compile-plan") ||
            (args.size() >= 4 && args[0] == "map-compile-candidate"))
        {
            rsr::map::MapBuildRequest build_request;
            bool package_s3 = false;
            rsr::map::bsp::CandidateJobOptions job_options;
            bool gpu_preview = false, bake_lighting = false, generate_navmesh = false, isolate_assets = false,
                 nav_gpu = false, generate_ai_graph = false;
            rsr::map::BakedLightingOptions baked_options;
            rsr::map::NavMeshOptions nav_options;
            std::vector<rsr::fs::path> particle_providers;
            auto number = [](const std::string &text) {
                if (text.empty() || text.size() > 10 || text.find_first_not_of("0123456789") != std::string::npos)
                    throw rsr::Error("Invalid parallel resource value");
                auto value = std::stoull(text);
                if (value > UINT32_MAX)
                    throw rsr::Error("Parallel resource value exceeds uint32");
                return static_cast<unsigned>(value);
            };
            for (std::size_t i = args[0] == "map-compile-candidate" ? 4 : 2; i < args.size(); ++i)
            {
                if (args[i] == "--s3-mod")
                {
                    if (package_s3 || args[0] != "map-compile-candidate" || i + 4 >= args.size())
                        throw rsr::Error(
                            "Use --s3-mod MOD_PARENT MOD_FOLDER VERSION MATCH.gnut once with map-compile-candidate");
                    package_s3 = true;
                    build_request.package.archive_map = true;
                    auto &package = build_request.package;
                    package.candidate_directory = rsr::path_utf8(args[2]);
                    package.map_name = args[3];
                    package.destination_parent = rsr::path_utf8(args[++i]);
                    package.mod_folder = args[++i];
                    package.map_version = args[++i];
                    build_request.server_script = rsr::path_utf8(args[++i]);
                }
                else if (args[i] == "--mod-asset")
                {
                    if (++i >= args.size())
                        throw rsr::Error("Expected --mod-asset RPAK_OR_STARPAK");
                    build_request.package.curated_assets.push_back(rsr::path_utf8(args[i]));
                }
                else if (args[i] == "--cube-provider")
                {
                    if (!baked_options.cube_samples.empty())
                        throw rsr::Error("Only 1 map cube array is supported");
                    if (i + 2 >= args.size())
                        throw rsr::Error("Expected --cube-provider SAMPLES.bin CUBEMAPS.vtf");
                    // Lump 42 samples and the cubemaps.hdr.vtf whose frames they index; the game reads both or
                    // neither. The job checks the cube count and stages the VTF for the map VPK.
                    baked_options.cube_samples = rsr::path_utf8(args[++i]);
                    job_options.runtime_cubemap_samples = rsr::read_file(baked_options.cube_samples);
                    job_options.runtime_cubemap_vtf = rsr::read_file(rsr::path_utf8(args[++i]));
                    if (job_options.runtime_cubemap_vtf.empty())
                        throw rsr::Error("--cube-provider cubemap VTF is empty");
                    bake_lighting = true;
                }
                else if (args[i] == "--residency-contract")
                {
                    if (++i >= args.size())
                        throw rsr::Error("Missing residency contract path");
                    build_request.package.particle_residency_contract = rsr::path_utf8(args[i]);
                }
                else if (args[i] == "--bake-lighting")
                    bake_lighting = true;
                else if (args[i] == "--ai-graph")
                {
                    generate_ai_graph = true;
                    generate_navmesh = true;
                }
                else if (args[i] == "--navmesh")
                    generate_navmesh = true;
                else if (args[i] == "--auto-traversal")
                {
                    if (i + 2 >= args.size())
                        throw rsr::Error("--auto-traversal needs jump and drop activity IDs");
                    nav_options.discover_traversals = generate_navmesh = true;
                    nav_options.jump_type = number(args[++i]);
                    nav_options.drop_type = number(args[++i]);
                }
                else if (args[i] == "--nav-gpu")
                {
                    nav_gpu = true;
                    generate_navmesh = true;
                }
                else if (args[i] == "--isolate-assets")
                    isolate_assets = true;
                else if (args[i] == "--luxel-size" || args[i] == "--ambient")
                {
                    auto flag = args[i];
                    if (++i == args.size())
                        throw rsr::Error("Missing lighting option value");
                    std::size_t parsed = 0;
                    double value = std::stod(args[i], &parsed);
                    if (parsed != args[i].size() || !std::isfinite(value))
                        throw rsr::Error("Invalid lighting option");
                    if (flag == "--luxel-size")
                        baked_options.luxel_size = value;
                    else
                        baked_options.ambient = value;
                }
                else if (args[i] == "--nav-hulls" || args[i] == "--nav-memory-mib")
                {
                    auto flag = args[i];
                    if (++i == args.size())
                        throw rsr::Error("Missing navigation option value");
                    auto value = number(args[i]);
                    if (flag == "--nav-hulls")
                        nav_options.hull_mask = value;
                    else
                    {
                        if (value < 64)
                            throw rsr::Error("Navigation memory must be at least 64 MiB");
                        nav_options.memory_budget_bytes = std::size_t(value) * 1024 * 1024;
                    }
                }
                else if (args[i] == "--particle-provider" || args[i] == "--asset-provider")
                {
                    if (args[0] != "map-compile-candidate" || ++i == args.size())
                        throw rsr::Error("Use --particle-provider RPAK arguments with map-compile-candidate");
                    particle_providers.push_back(rsr::path_utf8(args[i]));
                }
                else if (args[i] == "--gpu-preview")
                    gpu_preview = true;
                else if (args[i] == "--threads" || args[i] == "--memory-mib")
                {
                    auto option = args[i];
                    if (++i == args.size())
                        throw rsr::Error("Missing parallel resource value");
                    auto value = number(args[i]);
                    if (option == "--threads")
                        job_options.workers = value;
                    else
                    {
                        if (value < 1)
                            throw rsr::Error("Parallel staging memory must be at least 1 MiB");
                        job_options.parallel_memory_budget = std::size_t(value) * 1024 * 1024;
                    }
                }
                else
                    throw rsr::Error("Unknown map compiler option: " + args[i]);
            }
            if (!package_s3 && !build_request.package.particle_residency_contract.empty())
                throw rsr::Error("--residency-contract requires --s3-mod");
            std::shared_ptr<const std::vector<rsr::Package>> candidate_providers;
            // What unchanged parts of this map made last time, in the folder that the build panel uses too.
            const auto kept = rsr::map::baked_cache::folder_of(args[3]);
            job_options.keep = kept;
            if (!package_s3 && args[0] == "map-compile-candidate")
            {
                // Explicit providers are optional: complete_document_providers adds what the installed game holds.
                auto providers = std::make_shared<const std::vector<rsr::Package>>(
                    rsr::map::load_particle_provider_packages(particle_providers));
                candidate_providers = providers;
                job_options.particle_precache = rsr::map::make_candidate_particle_precache_callback(providers);
                if (isolate_assets)
                    job_options.asset_isolation = rsr::map::make_candidate_asset_isolation_callback(providers, kept);
            }
            if (!build_request.package.curated_assets.empty() && !package_s3)
                throw rsr::Error("--mod-asset requires --s3-mod");
            if ((bake_lighting || generate_navmesh || isolate_assets) && args[0] != "map-compile-candidate")
                throw rsr::Error("Baking, isolation and NavMesh generation require map-compile-candidate");
            if (bake_lighting)
            {
                baked_options.workers = job_options.workers;
                baked_options.memory_budget = job_options.parallel_memory_budget;
                baked_options.cache = kept;
                job_options.baked_lighting = rsr::map::make_candidate_baked_lighting_callback(baked_options);
            }
            if (gpu_preview)
                job_options.preview_lighting = [](rsr::map::CompileResult &scene, std::string &backend,
                                                  std::string &error) {
                    return rsr::run_map_lighting_preview(scene, nullptr, backend, error);
                };
            auto path = rsr::path_utf8(args[1]);
            if (rsr::fs::file_size(path) > rsr::map::map_project_max_bytes)
                throw rsr::Error("Map input exceeds the map project size bound");
            auto bytes = rsr::read_file(path);
            std::string_view text(reinterpret_cast<const char *>(bytes.data()), bytes.size());
            rsr::map::Document document;
            std::string error;
            const bool okay = rsr::lower(rsr::path_text(path.extension())) == ".rmap"
                                  ? rsr::map::parse_project(text, document, error)
                                  : rsr::map::parse(text, document, error);
            if (!okay)
                throw rsr::Error(error);
            // Same rule as the ReBuild compile panel: placed package models are always isolated into the map's
            // private packages (a prop_static has no other runtime emission).
            if (candidate_providers && !job_options.asset_isolation &&
                std::any_of(document.entities.begin(), document.entities.end(), [](const auto &e) {
                    auto model = e.property("model");
                    return !model.empty() && model.front() != '*';
                }))
                job_options.asset_isolation = rsr::map::make_candidate_asset_isolation_callback(candidate_providers, kept);
            if (args[0] == "map-compile-candidate")
            {
                if (!rsr::map::collect_ai_navigation(document, nav_options, generate_ai_graph, error))
                    throw rsr::Error(error);
                // Same rule as the compile panel: a map whose entities need a NavMesh to move gets one, for all hulls.
                if (!nav_options.required_by.empty())
                {
                    generate_navmesh = true;
                    nav_options.hull_mask = rsr::map::ai_navigation_profile().all_hulls;
                }
                generate_navmesh |=
                    generate_ai_graph || !nav_options.exclusions.empty() || !nav_options.traversals.empty();
                if (generate_ai_graph)
                {
                    nav_options.hull_mask |= 8;
                    job_options.ai_graph = rsr::map::bsp::make_candidate_ai_graph_callback();
                }
                if (generate_navmesh)
                {
                    nav_options.workers = job_options.workers;
                    job_options.navmesh = nav_gpu ? rsr::map::make_gpu_candidate_navmesh_callback(nav_options)
                                                  : rsr::map::make_candidate_navmesh_callback(nav_options);
                }
                rsr::job_log::Job log("rebuild", "build " + args[3], job_options.cancel);
                rsr::target_games::tell();
                if (package_s3)
                {
                    rsr::map::MapBuildResult build;
                    bool ok = rsr::map::build_s3_mod(document, std::move(build_request), std::move(job_options),
                                                     particle_providers, build);
                    if (!ok)
                        log.fail(build.error);
                    std::cout << "{\"published\":" << (ok ? "true" : "false")
                              << ",\"engine_ready\":false,\"stage\":" << rsr::json_string(build.stage)
                              << ",\"error\":" << rsr::json_string(build.error)
                              << ",\"candidate_published\":" << (build.candidate.published ? "true" : "false")
                              << ",\"candidate\":" << rsr::json_string(rsr::path_text(build.candidate.output_dir))
                              << ",\"mod\":" << rsr::json_string(rsr::path_text(build.mod.output_directory))
                              << ",\"outside_assets\":" << rsr::map::outside_assets_json(build.candidate.outside_assets)
                              << ",\"retained_staging\":"
                              << rsr::json_string(rsr::path_text(build.stage == "Package"
                                                                     ? build.mod.retained_staging
                                                                     : build.candidate.retained_staging))
                              << "}\n";
                    return ok ? 0 : 1;
                }
                rsr::map::bsp::CandidateJobResult result;
                if (!rsr::map::bsp::compile_candidate(document, rsr::path_utf8(args[2]), args[3], result, error,
                                                      job_options))
                {
                    log.fail(error);
                    std::cout << "{\"published\":false,\"stage\":" << rsr::json_string(result.stage)
                              << ",\"water_volumes\":" << result.water_volumes
                              << ",\"water_collision_ready\":" << (result.water_collision_ready ? "true" : "false")
                              << ",\"water_spatial_ready\":" << (result.water_spatial_ready ? "true" : "false")
                              << ",\"water_render_ready\":" << (result.water_render_ready ? "true" : "false")
                              << ",\"error\":" << rsr::json_string(error)
                              << ",\"retained_staging\":" << rsr::json_string(rsr::path_text(result.retained_staging))
                              << "}\n";
                    return 1;
                }
                std::cout << result.receipt_json << '\n';
                return 0;
            }
            if (args[0] == "map-inspect")
            {
                std::size_t brushes = 0, vertices = 0, triangles = 0;
                for (auto &entity : document.entities)
                    brushes += entity.brushes.size();
                for (auto &terrain : document.terrains)
                {
                    vertices += terrain.vertices.size();
                    triangles += terrain.triangles.size();
                }
                std::cout << "{\"target\":\"apex-s3\",\"entities\":" << document.entities.size()
                          << ",\"brushes\":" << brushes << ",\"terrains\":" << document.terrains.size()
                          << ",\"terrain_vertices\":" << vertices << ",\"terrain_triangles\":" << triangles << "}\n";
                return 0;
            }
            rsr::map::CompileOptions compile_options;
            compile_options.workers = job_options.workers;
            compile_options.parallel_memory_budget = job_options.parallel_memory_budget;
            auto plan = rsr::map::compile_scene(document, compile_options);
            std::string preview_backend, preview_error;
            if (plan.success && gpu_preview &&
                !rsr::run_map_lighting_preview(plan, nullptr, preview_backend, preview_error))
            {
                plan.success = false;
                plan.diagnostics.push_back({rsr::map::CompileDiagnostic::Severity::Error, 0, preview_error});
            }
            std::cout << "{\"schema\":\"resource-map-compile-stage-v1\",\"success\":"
                      << (plan.success ? "true" : "false") << ",\"workers\":" << plan.parallel.workers
                      << ",\"available_cpus\":" << plan.parallel.allowed_cpus
                      << ",\"clamped\":" << (plan.parallel.clamped ? "true" : "false")
                      << ",\"preview_backend\":" << rsr::json_string(preview_backend)
                      << ",\"engine_bsp_ready\":false,\"triangles\":" << plan.world_triangles.size()
                      << ",\"decal_triangles\":" << plan.decal_triangles.size()
                      << ",\"materials\":" << plan.materials.size()
                      << ",\"collision_primitives\":" << plan.collision_primitives.size()
                      << ",\"collision_bvh_nodes\":" << plan.collision_bvh.size()
                      << ",\"water_volumes\":" << plan.water_volumes.size() << ",\"diagnostics\":[";
            bool comma = false;
            for (auto &diagnostic : plan.diagnostics)
            {
                if (comma)
                    std::cout << ',';
                comma = true;
                std::cout << rsr::json_string(diagnostic.message);
            }
            std::cout << "]}\n";
            return plan.success ? 0 : 1;
        }
        if (!args.empty() && args[0] == "map-editor")
        {
            if (args.size() > 2)
                throw rsr::Error("Usage: map-editor [MAP.rmap|MAP.map|MAP.bsp|englishclient_MAP.bsp.pak000_dir.vpk]");
            if (args.size() == 2)
            {
                std::string error;
                if (!rsr::map_editor_load_path(rsr::path_utf8(args[1]), error))
                    throw rsr::Error(error);
            }
            rsr::universal_open_map_editor();
            return rsr::run_gui();
        }
        if (rsr::universal_command(args))
            return rsr::universal_run(args);
        if (GetEnvironmentVariableW(L"RUT_RUI_DECODE", nullptr, 0) && args.size() == 2)
        {
            write_decoded(args[0], args[1]);
            return 0;
        }
        if (args.empty() || (args.size() == 1 && args.front() == "gui"))
            return rsr::run_gui();
        if (!args.empty() && args[0] == "gui")
        {
            std::string settings;
            std::vector<rsr::fs::path> paths;
            for (std::size_t i = 1; i < args.size(); ++i)
            {
                if (args[i] == "--settings")
                {
                    if (++i == args.size())
                        throw rsr::Error("Missing GUI settings path");
                    settings = args[i];
                }
                else if (args[i] == "--open")
                    continue;
                else
                {
                    if (args[i].starts_with("-"))
                        throw rsr::Error("Unknown GUI option: " + args[i]);
                    paths.push_back(rsr::path_utf8(args[i]));
                }
            }
            return rsr::run_gui(settings, paths);
        }
        if (!args.empty())
        {
            std::vector<rsr::fs::path> paths;
            const auto first = args.front() == "--open" ? 1u : 0u;
            bool files = first < args.size();
            for (std::size_t i = first; i < args.size(); ++i)
            {
                auto path = rsr::path_utf8(args[i]);
                const auto extension = rsr::lower(rsr::path_text(path.extension()));
                if (extension != ".rpak" && extension != ".vpk" && extension != ".wav" && extension != ".mbnk")
                {
                    files = false;
                    break;
                }
                paths.push_back(std::move(path));
            }
            if (files)
                return rsr::run_gui({}, paths);
        }
        return rsr::run_cli(args);
    }
    catch (const std::exception &e)
    {
        if (gui_launch)
            rsr::dialogs::message(nullptr, rsr::path_utf8(e.what()).c_str(), L"ReSource Universal Tool",
                                  MB_OK | MB_ICONERROR);
        std::cerr << "{\"passed\":false,\"error\":" << rsr::json_string(e.what()) << "}\n";
        return 2;
    }
}
