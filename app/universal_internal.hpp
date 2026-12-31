#pragma once
// Declarations shared by universal.cpp and the workspace pages compiled as their own translation units
// (universal_efct_editor_ui.cpp, universal_redirect_ui.cpp). Everything here lives in
// rsr::universal_internal, the namespace universal.cpp and its .inl pages are defined in.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <future>
#include <optional>
#include <windows.h>
#include "formats/parallel_open.hpp"
#include "foundation/close_questions.hpp"
#include "foundation/job_log.hpp"
#include "foundation/job_queue.hpp"
#include "foundation/prepared_record.hpp"
#include "foundation/publish_rename.hpp"
#include "formats/settings.hpp"
#include <cstdio>
#include "engine/ui_panes.hpp"
#include "foundation/ui_tutorial.hpp"
#include "engine/alpha/preview_builder.hpp"
#include "formats/animation_preview.hpp"
#include "engine/map_graphics_device.hpp"
#include <mmsystem.h>
#include <commdlg.h>
#include <tlhelp32.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <chrono>
#include <cmath>
#include <limits>
#include <numbers>
#include <charconv>
#include <initializer_list>
#include <cstdlib>
#include <cctype>
#include <deque>
#include <condition_variable>
#include <cstring>
#include <d3dcompiler.h>
#include "foundation/local_folder.hpp"
#include "modules/ReInterface/rui_scene_protocol.hpp"
#include "backends/imgui_impl_dx11.h"
#include "foundation/guid.hpp"
#include "formats/audio.hpp"
#include "formats/ui_preview.hpp"
#include "formats/auxiliary.hpp"
#include <set>
#include <cfloat>
#include "foundation/universal.hpp"
#include "foundation/keybindings.hpp"
#include "foundation/core.hpp"
#include "engine/code_editor.hpp"
#include "modules/ReWire/rewire.hpp"
#include "foundation/squirrel_compile.hpp"
#include "imgui.h"
#include "engine/gui_actions.hpp"
#include "engine/tool_theme.hpp"
#include "engine/ui_job_log.hpp"
#include "engine/ui_kit.hpp"
#include "engine/ui_hint.hpp"
#include "engine/ui_command_palette.hpp"
#include "engine/ui_thumbnails.hpp"
#include "engine/ui_texture_inspector.hpp"
#include "foundation/ui_hibernate.hpp"
#include "foundation/ui_background.hpp"
#include <dxgi1_4.h>
#include "formats/texture_export_options.hpp"
#include <wrl/client.h>
#include "imgui_internal.h"
#include "misc/cpp/imgui_stdlib.h"
#include "rapidjson/document.h"
#include "rapidjson/writer.h"
#include "rapidjson/prettywriter.h"
#include "rapidjson/stringbuffer.h"
#include "modules/RePackage/packing/json_preview.h"
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <thread>
#include <atomic>
#include <sstream>
#include <optional>
#include <future>
#include <bit>
#include <array>
#include <tuple>
#include "formats/atlas.hpp"
#include "modules/ReShader/shader_composer.hpp"
#include "formats/rpak.hpp"
#include "formats/staging.hpp"
#include "formats/studio_model.hpp"
#include "formats/structured.hpp"
#include "engine/texture_gpu.hpp"
#include "formats/vtf_preview.hpp"
#include "formats/map_editor.hpp"
#include "modules/ReBuild/map_gizmo_ui.hpp"
#include "modules/ReBuild/map_geometry_transform.hpp"
#include "modules/ReBuild/map_world_view.hpp"
#include "modules/ReBuild/map_compute_backend.hpp"
#include "modules/ReBuild/map_blender_bridge.hpp"
#include "formats/map_project_io.hpp"
#include "formats/map_compile_panel.hpp"
#include "modules/ReBuild/map_mod_package_panel.hpp"
#include "engine/map_asset_preview.hpp"
#include "formats/map_model_thumbnails.hpp"
#include "foundation/map_vpk_source.hpp"
#include "formats/asset_locator.hpp"
#include "formats/material_references.hpp"
#include "formats/material_texture_slots.hpp"
#include <d3d11.h>
#include "formats/efct_edit.hpp"
#include "modules/ReIgnite/efct_rpak_patch.hpp"
#include "engine/scene_view.hpp"
#include "formats/animation_audio.hpp"
#include "modules/ReBuild/map_particle_preview.hpp"
#include "engine/texture_streaming.hpp"
#include "engine/preview_scene_camera.hpp"
// Headers the universal.cpp .inl pages include at global scope.
#include "engine/ui_thumbnails.hpp"
#include "engine/ui_texture_inspector.hpp"
#include "engine/ui_command_palette.hpp"
#include <memory>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include "formats/loose_preview.hpp"
#include "formats/collision.hpp"
#include "formats/tf2_model_preview.hpp"
#include "engine/preview_canvas_input.hpp"
#include "engine/material_preview.hpp"
namespace rsr
{
namespace igui
{
bool research_confirm_close(HWND owner); // engine/imgui_gui_load.cpp
}
namespace universal_internal
{
/* For a question that was answered with a save that runs as a job: returns false, and RUT closes by itself when poll()
   says Done. Another page, a failed save or a cancelled file dialog keeps RUT open. */
bool close_when_saved(HWND owner, std::function<CloseAnswer()> poll);
bool close_later(HWND owner, std::function<CloseAnswer()> poll); // the same for a window that asks by itself
using J = rapidjson::Document;
using V = rapidjson::Value;
// Workspace IDs also appear in saved manifests. Keep them independent of the catalog length.
enum WorkspacePage : int
{
    PortingPage = 0,
    StudioPage = 1,
    ModelsPage = 2,
    NativeRuiPage = 3,
    ShadersPage = 4,
    MaterialsPage = 5,
    BuffersPage = 6,
    PackingPage = 7,
    RuiEditorPage = 8,
    SettingsPage = 9,
    AtlasPage = 10,
    ProjectPage = 11,
    NativeAnalysisPage = 12,
    AudioPage = 13,
    MapEditorPage = 14,
    GameSystemsPage = 15,
    EfctEditorPage = 16,
    HomePage = 17,
    RePaintPage = 18,
    ReDirectPage = 19,
    ReConnectPage = 20,
    ReWirePage = 21,
    /* Merge 2026-12-19: RePort lane pages (routed by P1). */
    ReportShadersPage = 22,
    ReportMaterialsPage = 23,
    ReDeployPage = 24,
    ReLocalizePage = 25,
    ReArmoryPage = 26,
    RePlugPage = 27,
    LastWorkspacePage = RePlugPage, // clamps of saved or requested page ids
};

static_assert(ui::kModuleCount <= 32, "shell pins hold one bit per module");
constexpr std::uint32_t shell_pin_bits(std::initializer_list<ui::Module> modules)
{
    std::uint32_t bits = 0;
    for (const auto m : modules)
        bits |= 1u << int(m);
    return bits;
}
const char *shell_module_brand(ui::Module m);
int shell_module_by_brand(std::string_view brand);
std::uint32_t shell_legacy_pins(const rapidjson::Value &shell);

struct State
{
    std::vector<fs::path> milesFolders;
    bool open = true, loaded = false, focus = true, workspace = true;
    int focusFrames = 0;
    int tool = 0, action = 0, page = HomePage;
    /* RePort remembers its last lane, every page of a catalog tool its last action, also for the next start. */
    int reportLane = PortingPage;
    std::map<int, int> pageAction;
    J catalog;
    std::map<std::string, std::string> values, deps;
    std::string pythonChoice; // the Python chosen in Settings; empty while RUT finds one itself
    std::string python, extra, error, log, lastReport, project, queuedSelection;
    std::string projectFile, projectFilter, projectSelected, projectNotice, projectPendingArtifact, projectPendingTool;
    J projectGraph;
    fs::file_time_type projectStamp{};
    std::string projectLoadedFile;
    unsigned long long projectAwaiting = 0;
    std::optional<std::pair<std::string, std::string>> ruiDecompile;
    std::shared_ptr<const std::vector<Package>> ruiPackages;
    std::vector<std::string> previewFiles;
    bool researchBusy = false, ruiViewPending = false;
    struct PreparedAsset
    {
        std::string path;
        unsigned long long id = 0;
        int state = 0;
        std::string output;
        prepared_record::Record made; // what the last conversion of this row was made from
        bool stale = false;           // converted, but its output, source or options changed since
    };
    unsigned long long nextPreparedId = 1;
    struct PreparedCompletion
    {
        int page;
        unsigned long long id;
        int code;
    };
    std::vector<PreparedCompletion> preparedCompletions;
    std::string declaredOutput; // folder or file the running worker says it made
    std::vector<std::string> studioArtifactEvents;
    std::map<int, std::vector<PreparedAsset>> prepared;
    std::map<int, std::vector<std::string>> dropped;
    std::map<int, int> preparedSelection;
    std::set<std::string> portConvertedPaths;
    struct SystemsRun
    {
        std::string id, extra;
        std::map<std::string, std::string> fields;
        bool operator==(const SystemsRun &) const = default;
    };
    bool jobLogOpen = false;  // log of the jobs below the page, in every module
    float jobLogHeight = .4f; // part of the window
    bool systemsSelected = false, systemsLog = true;
    int systemsTab = 0;
    struct SystemsEvent
    {
        std::string time, id, message;
        int code;
    };
    std::deque<SystemsEvent> systemsEvents;
    std::map<std::string, std::string> systemsOutput;
    // The UI owns activeSystem until the worker joins. Output is protected by mutex.
    void append_system_output(const std::string &chunk)
    {
        if (!activeSystem)
            return;
        auto &log = systemsOutput[activeSystem->id.substr(0, activeSystem->id.find('/'))];
        log += chunk;
        if (log.size() > 4 * 1024 * 1024)
            log.erase(0, log.size() - 2 * 1024 * 1024);
    }
    std::optional<SystemsRun> activeSystem;
    std::map<std::string, std::pair<SystemsRun, int>> systemResults;
    // 1 queued command, for the page that asked for it. The other members are valid once state is Finished; a run
    // whose job is cancelled or gone from the queue while it is still Waiting never starts.
    struct JobRun
    {
        enum
        {
            Waiting,
            Running,
            Finished
        };
        std::atomic<int> state{Waiting};
        int code = 2;
        unsigned long long began = 0, ended = 0; // system time in 100 ns, as Windows stamps files
        std::string report;
        std::vector<std::string> artifacts; // artifact events of this run
    };
    struct QueuedJob
    {
        std::vector<std::string> args;
        int page;
        int preparedPage = -1;
        std::vector<unsigned long long> preparedRows; // rows of the prepared list this job works on
        std::string output; // where a job of 1 row was asked to write
        bool cancelled = false;
        bool looks = false; // reads or checks its input and makes nothing
        std::string projectFile;
        std::shared_future<void> settings; // the save the command waits for before it starts
        std::optional<SystemsRun> system;
        std::shared_ptr<JobRun> run;
    };
    std::shared_future<void> settingsSave; // the last save of the settings file, until it has ended
    std::vector<QueuedJob> queue;
    QueuedJob current; // the job that runs; the UI thread owns it
    std::map<int, std::string> reports;
    std::map<int, int> reportCodes;
    std::vector<job_queue::Finished> history;
    std::thread worker;
    std::mutex mutex;
    std::atomic<bool> running = false, cancel = false;
    std::atomic<HANDLE> job = nullptr;
    std::atomic<int> result = 0;
    std::atomic<size_t> completed = 0;
    PackingJson::Preview preview;
    /* Shell (ui3 S2): module switcher mode (0 ribbon, 1 tabs) and pinned modules (bit per ui::Module). */
    bool shellCollapsed = false;
    int shellMode = 0;
    std::uint32_t shellPins = shell_pin_bits({ui::Module::ReSearch, ui::Module::RePort, ui::Module::RePackage,
                                              ui::Module::ReIgnite, ui::Module::ReMDL, ui::Module::ReShader,
                                              ui::Module::ReBuild, ui::Module::ReInterface, ui::Module::ReAudition});
    bool shellGridRequest = false;
    ~State()
    {
        cancel = true;
        if (auto h = job.load())
            TerminateJobObject(h, 130);
        if (worker.joinable())
            worker.join();
    }
};
State &state();
// Defined in universal.cpp.
fs::path executable();
fs::path root();
std::string read(const fs::path &p);
// False when the file cannot be opened or read right now, with the reason in why. For files another process rewrites.
bool try_read(const fs::path &p, std::string &out, std::string *why = nullptr);
void write(const fs::path &p, const std::string &s);
std::string str(const V &v, const char *key);
std::wstring wide(const std::string &s);
std::string pick(bool folder = false, bool save = false);
void tip(const char *s);
const std::string &python_in_use();
int process(const std::vector<std::string> &args, const std::string &python, std::string *output, State *owner,
            const std::string &projectFile = {}, bool mergeStderr = false);
std::shared_ptr<State::JobRun> enqueue(State &s, std::vector<std::string> args, bool recordInProject = true);
void switch_module(State &s, ui::Module m);
std::string json(const V &v);
bool flag(const V &v, const char *key);
std::vector<std::string> strings(const V &v, const char *key);
std::wstring quote(const std::wstring &s);
std::vector<std::string> split(const std::string &s);
void load(State &s);
void settings(State &s);
std::string effective_pack_tool(const State &s);
std::string pack_tool_seen(const State &s); // for a page that draws it: never waits for the disk; empty: not there
void tick(State &s);
// Cancels the jobs of 1 page: the running one and those still waiting. Jobs of other pages go on.
void cancel_jobs(State &s, int page);
bool jobs_active(const State &s, int page); // a job of this page runs or waits
// Cancels the running job, for controls that belong to no page.
void cancel_current_job(State &s);
std::string key(State &s, const V &f);
std::string &value(State &s, const V &f);
std::vector<std::string> arguments(State &s);
void select_action(State &s, unsigned nextIndex);
void command_field(State &s, const V &f);
bool properties(V &v, J::AllocatorType &a, const char *name, int depth = 0);
void project(State &s, bool save);
bool report(State &s, J &d);
ImU32 hex(const std::string &color);
void results(State &s);
/* ---------------------------------------------------------------- catalog routing (merge 2026-12-19)
   research/merge-20261219/SPEC.md section 2. Every workspace page that hosts a catalog form names its catalog
   group by id; the group index comes from catalog.json, never from the page number. */
struct CatalogRoute
{
    const char *tool; // catalog group id (or a native designer id without a catalog group)
    int page;         // workspace page that hosts the tool
    bool pageTool;    // this tool is the page's own catalog group
};
inline constexpr CatalogRoute kCatalogRoutes[] = {
    {"porting", PortingPage, true},
    {"studio", StudioPage, true},
    {"models", ModelsPage, true},
    {"rui", NativeRuiPage, true},
    {"shaders", ReportShadersPage, true},
    {"materials", ReportMaterialsPage, true},
    {"material-buffer", BuffersPage, true},
    {"packing", PackingPage, true},
    {"shader-design", ShadersPage, true},
    /* The material designer authors through the catalog `materials` group (create, particle, opaque). */
    {"materials", MaterialsPage, true},
    {"material-design", MaterialsPage, false},
};
/* RePort lanes in strip order. Labels are the lane strip labels. */
struct ReportLane
{
    int page;
    const char *tool;
    const char *label;
};
inline constexpr ReportLane kReportLanes[] = {
    {PortingPage, "porting", "Packages"},
    {ModelsPage, "models", "Models"},
    {ReportShadersPage, "shaders", "Shaders"},
    {ReportMaterialsPage, "materials", "Materials"},
};
bool report_lane_page(int page);
int catalog_tool_index(const State &s, std::string_view id);
const char *page_catalog_tool(int page);
int page_tool_index(const State &s, int page);
int catalog_action_count(const State &s, int tool);
void open_report_lane(State &s, int page);
void open_catalog_tool(State &s, std::string_view tool);
ui::Module current_module(const State &s);
void shader_set_uber_tab(State &s, bool uber);
void shell_save(State &s);
bool contains_nocase(const char *text, const char *needle);
void module_context_menu(State &s, ui::Module m);
// Catalog form parts and universal_steam_libraries.inl (compiled with universal.cpp).
const char *field_text(const V &f, const char *key);
bool field_is(const V &f, const char *key, const char *value);
const char *field_label(const V &f);
std::string field_default(const V &f);
bool primary_field(const V &f);
std::string choice_name(const V &field, const std::string &value);
std::string action_name(const V &action);
std::string action_group(const V &action);
void property_field(State &s, const V &f);
void register_catalog_operations(State &s);
void job_status_row(State &s);
extern const char *catalogHint;
extern bool catalogShowLog;
extern int catalogTab;
std::set<fs::path> steamLibraries();

/* Workspace pages compiled as their own translation units. Each TU defines RUT_UNIVERSAL_TU_<NAME> before
   including this header so it never sees declarations of its own definitions (default arguments stay single). */
// Defined in universal_studio_ui.inl.
ID3D11Device *studio_device();
HWND studio_owner_window();
#ifndef RUT_UNIVERSAL_TU_STUDIO
// universal_studio.cpp: universal_studio_ui.inl, universal_manifest_ui.inl.
struct StudioPageUi;
StudioPageUi &studio_page();
void studio_open_path(State &s, StudioPageUi &v, const V &actions, const std::string &path,
                      const char *preferred = nullptr);
void studio_tool_layout(State &s);
void studio_capture_open(State &s);
void studio_remove_scratch();
bool studio_capture_loading(const State &s);
bool studio_confirm_close_qcs(HWND owner);
bool manifest_page(int page);
void stage_asset(State &s, const std::string &input, bool select);
void process_conversion_drops(State &s);
void conversion_manifest(State &s);
const char *prepared_primary_field(int page);
void apply_prepared_asset(State &s, const std::string &path);
void prepared_add_files(State &s);
void prepared_add_folder(State &s);
void prepared_remove_selected(State &s);
void prepared_again(State &s);
void prepared_convert(State &s);
void prepared_cancel(State &s);
prepared_record::Record prepared_record_of(State &s, const std::string &path);
int prepared_state(const State::PreparedAsset &row);
void prepared_watch(State &s);
bool prepared_busy(const State &s);
void prepared_menu_items(State &s);
void prepared_register_palette();
#endif
#ifndef RUT_UNIVERSAL_TU_PORT
// universal_porting.cpp: universal_packing_ui.inl, universal_porting_ui.inl, report_shell_ui.inl.
std::vector<std::string> porting_pick_files();
bool queue_icontains(std::string_view text, const char *needle);
std::vector<std::string> capture_open_paths();
std::string &capture_select();
std::string capture_select_env();
bool queue_thumbable(std::string_view ext);
ui::Icon queue_icon(std::string_view type, std::string_view ext);
void queue_filter_bar(const char *id, char *filter, int size, int *mode, int all, int attention);
void brand_marker();
bool brand_section(const char *label, int count = -1, ui::Icon action = ui::Icon::None,
                   const char *tooltip = nullptr);
void queue_section_label(const char *text);
void report_ui(State &s);
/* The RePort header of a lane: its menus, the lane strip, the log chip and its actions (ui::HeaderResult bits in used).
   False when another module or lane was opened; the lane then draws nothing more this frame. */
bool report_header(State &s, const std::function<void()> &menus, const ui::HeaderTail &tail, int *used);
extern bool reportSettling; // a picture of the lane is still being made; captures wait for it
const std::string &report_log_text(); // the job log as the lanes show it
std::string port_count(std::size_t n, const std::string &one);
bool report_capture_open(State &s, int page);
bool report_capture_loading(const State &s);
void packing_tool_layout(State &);
namespace PackingOriginal
{
extern rapidjson::Document state;
extern HANDLE worker;
extern bool initialized;
extern int captureVariant;
void clearSelection();
std::vector<std::string> pick(bool folder = false, bool save = false, bool multiple = false,
                              const wchar_t *extension = nullptr);
bool run(const char *action, const std::vector<std::string> &paths = {}, const std::string &path = "",
         bool edit = false, const char *type = nullptr, int row = -1);
void poll();
void capture_sample(State &);
bool capture_loading();
bool building(); // a package is being built
bool confirm_close(HWND owner);
void shutdown();
} // namespace PackingOriginal
#endif
#ifndef RUT_UNIVERSAL_TU_SHADER
// universal_shader.cpp: universal_shader_ui.inl.
struct ShaderWorkspace;
ShaderWorkspace &shader_workspace();
std::string &shader_value(State &s, const char *name);
void shader_test_fixture(ShaderWorkspace &w);
bool shader_design_confirm_close(HWND owner);
bool shader_parameters_confirm_close(HWND owner);
bool material_designer_confirm_close(HWND owner);
void material_designer_ui(State &s);
void material_designer_drop(State &s, const std::vector<std::string> &files);
bool material_designer_loading();
void material_designer_capture(int variant);
void report_materials_lane(State &s);
void buffers_capture_open(State &s);
bool buffers_capture_loading(const State &s);
void report_shaders_lane(State &s);
void material_buffer_ui(State &s);
void shader_designer_drop(State &s, const std::vector<std::string> &paths);
void shader_designer_capture(int variant);
bool shader_designer_capture_loading();
void shader_designer_ui(State &s);
#endif
#ifndef RUT_UNIVERSAL_TU_RUI
// universal_rui.cpp: universal_rui_ui.inl, prompts/prompts_ui.inl, prompts/prompts_screen.inl.
bool is_rui_image_file(const std::string &extension);
void rui_capture_sample(State &s);
void rui_tool_layout(State &s, ID3D11Device *device);
bool rui_widget_confirm_close(HWND owner);
bool rui_native_confirm_close(HWND owner);
namespace interact
{
extern Microsoft::WRL::ComPtr<ID3D11Device> previewDeviceHud;
bool loading();
void draw(State &s);
bool confirm_close(HWND owner);
void capture_sample(State &s, bool flow);
} // namespace interact
#endif
#ifndef RUT_UNIVERSAL_TU_REWIRE
// universal_rewire.cpp: universal_rewire_ui.inl.
namespace sqre_ui
{
void draw(State &s);
bool loading();
bool confirm_close(HWND owner);
void capture_sample(State &s);
} // namespace sqre_ui
#endif
#ifndef RUT_UNIVERSAL_TU_REDEPLOY
// universal_redeploy.cpp: redeploy_ui.inl.
namespace redeploy
{
void draw(State &s);
bool loading();
void capture_sample(State &s);
void show_plugins();
} // namespace redeploy
#endif
#ifndef RUT_UNIVERSAL_TU_REARMORY
// universal_rearmory.cpp: rearmory_ui.inl.
namespace rearmory
{
bool confirm_close(HWND owner);
void draw(State &s);
bool loading();
void shutdown();
void capture_sample(State &s);
} // namespace rearmory
#endif
#ifndef RUT_UNIVERSAL_TU_RELOCALIZE
// universal_relocalize.cpp: relocalize_ui.inl.
namespace reloc_ui
{
void draw(State &s);
bool confirm_close(HWND owner);
bool loading();
void capture_sample(State &s);
} // namespace reloc_ui
#endif
#ifndef RUT_UNIVERSAL_TU_CAMO
// universal_camo.cpp: universal_camo_data.inl, universal_camo_ui.inl.
namespace camo
{
void draw(State &s);
bool confirm_close(HWND owner);
bool loading();
void capture_sample(State &s);
void shutdown();
} // namespace camo
#endif
#ifndef RUT_UNIVERSAL_TU_ATLAS
// universal_atlas.cpp: universal_atlas_ui.inl.
namespace AtlasWorkspace
{
bool busy();
void shutdown();
void add(std::vector<fs::path> paths);
void collect_exports();
bool confirm_close(HWND owner);
void collect(ID3D11Device *device);
extern bool captureRequested;
extern int captureVariant;
void draw(ID3D11Device *device);
} // namespace AtlasWorkspace
#endif
#ifndef RUT_UNIVERSAL_TU_AUDIO
// universal_reaudition.cpp: universal_reaudition.inl, universal_embedded_editor.inl and the bridges that
// keep the ReAudition and EmbeddedEditor types inside that TU.
bool reaudition_capture_loading();
void reaudition_park(bool parked);
void reaudition_capture_view(const char *view);
void reaudition_wait_discovery();
void reaudition_draw(State &s);
bool reaudition_confirm_close(HWND owner);
void map_editor_draw(bool live);
extern float editorRibbonBottom;
void update_embedded_editor_visibility(int page);
bool forward_embedded_navigation(int page);
std::optional<int> take_embedded_editor_navigation();
bool request_embedded_editor_close(HWND owner);
void terminate_embedded_editors();
void shutdown_embedded_editors();
#endif
#ifndef RUT_UNIVERSAL_TU_REENGINEER
// universal_reengineer.cpp: project graph read/poll and ReEngineer (was universal_project_ui.inl part 1).
bool project_capture_loading();
void project_poll(State &s);
void native_analysis_workspace_ui(State &s);
#endif
#ifndef RUT_UNIVERSAL_TU_PROJECT
// universal_project.cpp: Project workspace and its capture fixtures (was universal_project_ui.inl part 2).
bool project_capture_demo();
void project_workspace_ui(State &s);
bool project_confirm_close(HWND owner);
void reengineer_capture_data(State &s, int variant);
bool reengineer_capture_sample(State &s);
bool reengineer_capture_loading(State &s);
void project_fixture(int variant, bool capture);
#endif
} // namespace universal_internal
using namespace universal_internal;
} // namespace rsr
