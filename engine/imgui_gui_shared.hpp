// Shared declarations for the ReSearch frontend translation units (split from imgui_gui.cpp).
#pragma once
#include "engine/package_saving.hpp"
#include "engine/texture_streaming.hpp"
#include "foundation/close_questions.hpp"
#include "foundation/map_parallel.hpp"
#include "foundation/dialogs.hpp"
#include "foundation/job_log.hpp"
#include "foundation/local_folder.hpp"
#include "formats/game_material_packages.hpp"
#include "foundation/load_progress.hpp"
#include "formats/parallel_open.hpp"
#include "foundation/universal.hpp"
#include "formats/map_editor.hpp"
#include "formats/map_authoring_tools.hpp"
#include "engine/map_graphics_device.hpp"
#include "formats/map_compile_panel.hpp"
#include "formats/map_particle_precache.hpp"
#include "formats/map_asset_isolation_pipeline.hpp"
#include "engine/map_asset_preview.hpp"
#include "rapidjson/document.h"
#include "formats/contextual_export.hpp"
#include "engine/imgui_appearance.hpp"
// Original ReSource ReSearch application frontend. Dear ImGui is MIT licensed.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define IMGUI_DEFINE_MATH_OPERATORS
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <dwmapi.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include "imgui.h"
#include "engine/gui_actions.hpp"
#include "engine/preview_canvas_input.hpp"
#include "engine/preview_scene_camera.hpp"
#include "imgui_internal.h"
#include "backends/imgui_impl_win32.h"
#include "backends/imgui_impl_dx11.h"
#include "misc/cpp/imgui_stdlib.h"
#include "engine/code_editor.hpp"
#include "foundation/core.hpp"
#include "formats/settings.hpp"
#include "foundation/text.hpp"
#include "formats/datatable.hpp"
#include "formats/structured.hpp"
#include "formats/auxiliary.hpp"
#include "formats/patch_document.hpp"
#include "formats/model_preview.hpp"
#include "engine/scene_view.hpp"
#include "formats/gpu_canvas.hpp"
#include "formats/audio.hpp"
#include "formats/animation_preview.hpp"
#include "formats/ui_preview.hpp"
#include "formats/ui_image_profiles.hpp"
#include "formats/wrap.hpp"
#include "formats/companion.hpp"
#include "formats/tf2_model_preview.hpp"
#include "formats/workflow_bridge.hpp"
#include "formats/animation_audio.hpp"
#include "engine/alpha/preview_builder.hpp"
#include "formats/imgui_script_search.hpp"
#include "engine/texture_gpu.hpp"
#include "formats/blender_bridge.hpp"
#include "formats/preview_defaults.hpp"
#include "formats/vtf_preview.hpp"
#include "formats/loose_preview.hpp"
#include "formats/locator_panel_data.hpp"
#include "formats/collision.hpp"
#include "formats/imgui_blender.hpp"
#include "formats/imgui_audio.hpp"
#include "formats/animation_composition.hpp"
#include "formats/preview_settings.hpp"
#include "engine/alpha/preview_frame_rate.hpp"
#include "engine/alpha/local_text_search.hpp"
#include <atomic>
#include <thread>
#include <mutex>
#include <map>
#include <set>
#include <sstream>
#include <numeric>
#include <cmath>
#include <fstream>
#include "rapidjson/document.h"
#include "foundation/load_trace.hpp"
#include "foundation/keybindings.hpp"
#include "engine/ui_command_palette.hpp"
#include "foundation/ui_tutorial.hpp"
#include "engine/ui_kit.hpp"
#include "engine/ui_panes.hpp"
#include "formats/material_texture_slots.hpp"
#include "engine/ui_hint.hpp"
#include "engine/ui_thumbnails.hpp"
#include "engine/effect_thumbnails.hpp"
#include "engine/material_preview.hpp"
#include "engine/ui_texture_inspector.hpp"
#include <ole2.h>
#include <array>
#include <cstdio>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);
namespace rsr
{
bool universal_engineer_status();
bool universal_job_status(float height); // the line of the job that runs, when there is one
void universal_job_log_button();
void universal_job_log_below(ImVec2 min, ImVec2 &size);
bool universal_reaudition_status();
Package open_rpak_mapped(const fs::path &);
int run_cli_checked(const std::vector<std::string> &arguments);
bool universal_request_editor_close(HWND owner);
bool universal_editor_timer(UINT_PTR timer);
bool universal_close_later(HWND owner, std::function<CloseAnswer()> poll); // close_later of app/universal_internal.hpp
}
namespace rsr
{
namespace igui
{

using Microsoft::WRL::ComPtr;
std::wstring wide(std::string_view s);
std::string utf8(std::wstring_view s);
ImVec4 color(std::uint32_t c, float a = 1);
void hint(const char *s);
// "1 package", "3 packages": the name in the singular, its plural when it is not only an s.
inline std::string counted(std::size_t n, std::string_view one, std::string_view many = {})
{
    std::string text = std::to_string(n) + " ";
    text += n == 1 || many.empty() ? one : many;
    return n == 1 || !many.empty() ? text : text + "s";
}
struct Ref
{
    std::size_t package = 0, asset = 0;
};
struct Snapshot
{
    std::vector<Package> packages;
    std::vector<Ref> rows;
    std::map<std::uint64_t, Ref> guids;
    std::map<std::uint64_t, std::vector<Ref>> rigs, dependents;
    std::map<std::string, Ref> names;
    std::map<std::string, std::vector<Ref>> named_dependents;
    std::vector<std::map<std::tuple<std::string, std::uint32_t, std::uint64_t>, std::size_t>> profiles;
    alpha::PreviewInventory builder_inventory; // derived in rebuild(), off the UI thread for loads
};
void synchronize_map_authoring_catalog(const std::shared_ptr<Snapshot> &snapshot);
// One sequence of the previewed model, from any source: rpak reference, loose file or embedded studio data.
struct SequenceItem
{
    std::string key, name, blocker;
    bool delta = false;
    std::optional<Ref> ref;
    std::function<std::vector<std::shared_ptr<const AnimationClip>>(bool blends)> variants;
};
struct Preview
{
    std::optional<Ref> initial_sequence;
    std::optional<EfctDefinition> effect_definition;
    std::string text, error;
    bool initial_draw = false;
    std::optional<AnimationComposition> prepared_composition;
    std::optional<PreviewDescriptor> saved_descriptor;
    std::optional<bool> first_person;
    std::optional<PreviewSettings> saved_settings;
    Bytes texture, vtf;
    VtfPreviewInfo vtf_info{};
    std::vector<std::string> columns;
    std::vector<std::vector<std::string>> cells;
    std::vector<std::vector<std::size_t>> fields;
    std::shared_ptr<PatchDocument> document;
    std::size_t script = SIZE_MAX;
    std::shared_ptr<const ModelPreview> collision, companion, animation_rig;
    std::shared_ptr<Bytes> studio_source;
    std::vector<StudioAnimationEntry> studio_animations;
    std::vector<LooseAnimation> loose_animations;
    std::shared_ptr<UiPreview> ui;
    std::vector<Ref> animations;
    std::shared_ptr<const AnimationClip> animation, restored_base;
    std::shared_ptr<const EfctProgram> effect;
    std::shared_ptr<const ModelPreview> model;
    std::shared_ptr<AudioClip> clip;
};
struct Result
{
    std::optional<Ref> sequence;
    enum Kind
    {
        load,
        preview,
        exported,
        saved,
        animation,
        base_animation,
        located,
        lookup,
        collision
    } kind = load;
    std::shared_ptr<Snapshot> data;
    std::shared_ptr<Preview> view;
    std::shared_ptr<const AnimationClip> clip;
    std::vector<std::shared_ptr<const AnimationClip>> variants;
    std::optional<LocatorPanelData> panel;
    LocatorLookup matches;
    std::string message, error;
    std::string what;          // the work itself, in words that follow "Could not"
    std::string index_warning; // the asset index works in memory but could not be saved
    std::string graphModule, graphAction;
    std::vector<std::string> graphInputs, graphOutputs;
    std::vector<fs::path> saved_outputs;
    std::vector<std::pair<fs::path, std::shared_ptr<PatchDocument>>> overwritten;
    std::vector<std::pair<fs::path, std::string>> copied; // the changes each patched copy holds
    std::size_t save_failures = 0;
};
// Asset info tabs, in order of importance.
enum InfoTabId
{
    info_tab_asset = 0,
    info_tab_materials = 1,
    info_tab_sequences = 2,
    info_tab_blender = 3,
    info_tab_details = 4
};
struct InspectorSlots
{
    std::vector<MaterialTextureSlot> slots;
    std::string note;
    bool linked = false;
};
struct App
{
    ULONGLONG scene_retry = 0;
    std::string scene_failure;
    HWND window = nullptr, scene = nullptr;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGISwapChain> swap;
    ComPtr<ID3D11RenderTargetView> target;
    UINT swapFlags = 0;
    HANDLE frameReady = nullptr;
    bool tearing = false, occluded = false;
    unsigned frameOwed =
        1; /* latency-waitable signals not yet consumed: one per queued Present, plus the initial admission */
    std::unique_ptr<TextureCanvas> texture;
    std::shared_ptr<Snapshot> data = std::make_shared<Snapshot>();
    std::shared_ptr<Preview> view = std::make_shared<Preview>();
    std::map<std::string, std::size_t> type_counts;
    std::map<std::string, bool> type_vpk;
    std::size_t type_total = 0, scroll_to_asset = SIZE_MAX;
    std::atomic_size_t load_done{0}, load_total{0};
    std::atomic<unsigned> load_percent{0};
    std::atomic_uint64_t load_units{0}, load_units_total{0};
    std::string load_stage;
    double load_started = 0;
    bool loading_packages = false;
    bool background_load = false; /* provider packages a module asked for: loads without the modal */
    std::string load_file;
    double load_notice_until = 0;
    std::map<const Package *, std::vector<bool>> silent_events;
    std::vector<std::size_t> visible;
    std::set<std::size_t> selected;
    std::size_t active = SIZE_MAX, selection_anchor = SIZE_MAX;
    std::map<fs::path, std::shared_ptr<PatchDocument>> documents;
    std::map<fs::path, std::string> saved_changes; // the changes that the last patched copy of a package holds
    bool closing_save = false;                     // Yes was answered when RUT was closed
    rsr::map::StopWorker worker;
    std::mutex mutex;
    std::unique_ptr<Result> result;
    ImGuiAudioPanel audio_panel;
    ImGuiBlenderPanel blender;
    std::shared_ptr<AssetLocator> locator;
    std::vector<fs::path> locator_roots;
    std::optional<LocatorPanelData> panel;
    LocatorLookup locator_matches;
    std::string locator_query;
    int locator_selected = -1;
    bool locator_open = false, locator_guid = false;
    std::stop_source locator_stop, work_stop;
    std::mutex export_mutex;
    std::shared_ptr<struct ExportRun> export_run;
    /* View and ADS weapon config source (Cached / RPAK / Loose), catalog and selection; imgui_gui_research.cpp. */
    std::shared_ptr<struct ViewConfigState> view_config;
    std::atomic_size_t locator_done{0}, locator_total{0};
    bool custom_palette_open = false;
    int info_tab = 0;
    std::uint64_t info_material = 0;
    const void *info_material_model = nullptr;
    std::map<std::uint64_t, InspectorSlots> material_slots;
    const void *material_slots_data = nullptr;
    std::optional<Ref> playing_sequence;
    int preview_focus = 0;
    std::set<std::string> hidden_types;
    std::size_t file_info_package = 0;
    bool camera_focus = false, camera_drag = false, asset_sort_dirty = true;
    bool busy = false, quit = false, layout_reset = false, activity_open = false, show_find = false,
         paused = false, scene_ready = false, preferences_failed = false;
    std::string scene_note;
    std::shared_ptr<const AnimationClip> animation, base_animation;
    float base_frame = 0;
    bool restore_frame = false, show_hands = true;
    float additive_weight = 1;
    double animation_time = 0, animation_uploaded = -1;
    bool animation_playing = false, animation_loop = true;
    float animation_speed = 1;
    std::string animation_filter;
    std::map<unsigned, unsigned> model_bodies;
    std::map<std::uint64_t, GpuTexture> ui_textures;
    std::size_t ui_image = 0;
    std::string ui_filter;
    std::optional<PreviewDescriptor> pending_descriptor;
    ImGuiScriptSearchPanel script_search;
    std::optional<ScriptSearchNavigation> pending_navigation;
    std::size_t goto_offset = SIZE_MAX, goto_length = 0;
    alpha::PreviewBuilder builder;
    AnimationAudioPlayer animation_audio;
    std::vector<AnimationAudioCue> audio_cues;
    fs::path animation_bank;
    float animation_volume = .5f;
    std::string animation_audio_key;
    // Sequence events of the shown clip (cached by clip), each event's last firing (UI clock, -1 = not fired) fed by
    // the audio crossing rule, and the bodygroup choices event playback overrides (bodypart -> choice) on the model.
    struct EventFire
    {
        double at = -1;
        unsigned count = 0;
    };
    std::weak_ptr<const AnimationClip> event_clip;
    std::weak_ptr<const ModelPreview> event_model;
    std::vector<AnimationEvent> animation_event_list;
    std::vector<AnimationAudioCue> event_cues;
    std::vector<EventFire> event_fires;
    std::map<unsigned, std::array<unsigned, 2>> event_bodies; // bodypart -> {applied choice, user choice then}
    double event_expected = 0;
    bool event_was_playing = false;
    std::shared_ptr<const AnimationClip> companion_clip, companion_base;
    // Autolayer and IK simulation of the playing sequence, for the model and the hands; reloaded when the clip or
    // base changes (simulation_keys). animation_simulate is the Sequences tab toggle; simulation_state its readout.
    std::shared_ptr<const AnimationSimulation> animation_simulation, companion_simulation;
    std::array<const void *, 3> simulation_keys{};
    AnimationSimulationState simulation_state;
    std::string simulation_error;
    std::vector<std::shared_ptr<const AnimationClip>> animation_variants, companion_variants;
    std::array<float, 2> pose_parameters{};
    // Every blend variant of the additive base sequence and the chosen one; rig pose-parameter values by rig index.
    std::vector<std::shared_ptr<const AnimationClip>> base_variants;
    unsigned base_variant = 0;
    std::vector<float> rig_pose_values;
    bool pose_grid = false;
    unsigned active_variant = 0;
    bool collision_view = false;
    std::optional<SceneViewmodelSettings> collision_viewmodel;
    bool show_bones = false;
    int texture_frame = 0, texture_face = 0, texture_slice = 0, texture_layer = 0, texture_mip = 0;
    float volume = 1;
    AudioPlayer player;
    SceneLighting lighting;
    alpha_search::ScriptSearch local_search;
    std::vector<alpha_search::ScriptPreviewLine> local_lines;
    std::vector<std::size_t> local_offsets;
    std::string local_source;
    std::string search, type_filter, package_filter, find, error, status = "Ready", log;
    Preferences preferences;
    // Options of the Settings page and view choices live in the preferences, so every place that changes one changes what is saved.
    bool &research_paths = preferences.full_paths, &show_rui_package_copies = preferences.rui_package_copies,
         &research_table = preferences.details_table, &raw = preferences.export_raw,
         &texture_export_all_mips = preferences.export_all_mips, &hide_silent_events = preferences.hide_silent_events,
         &info_open = preferences.asset_info, &animation_sounds = preferences.animation_audio,
         &animation_simulate = preferences.animation_simulation, &texture_alpha = preferences.texture_alpha,
         &texture_invert = preferences.texture_invert, &texture_checker = preferences.texture_checker;
    int &export_dependency_scope = preferences.export_scope, &texture_export_format = preferences.texture_format,
        &model_export_format = preferences.model_format;
    Palette palette;
    fs::path settings_path;
    ImFont *font = nullptr;
    ImFont *mono = nullptr;
    ImFont *title = nullptr;
    ImFont *mapfont = nullptr;
    std::string ini_path;
    fs::path capture_path;
    std::string capture_name;
    std::uint64_t capture_asset = 0;
    std::optional<std::size_t> blender_export_row, asset_context_row;
    std::shared_ptr<const std::vector<SequenceItem>> sequence_items;
    std::shared_ptr<const std::vector<BlenderAnimationEntry>> blender_entries;
    const void *sequence_view = nullptr;
    const void *sequence_data = nullptr;
    std::size_t sequence_count = 0;
    bool blender_capture_done = false;
    std::optional<Ref> rui_decompile_requested;
    unsigned frames = 0, stable_frames = 0;
    std::string notification;
    double notification_until = 0;
    std::string failed_work; // what the error in `error` stopped; empty = no job
    void notify(std::string text)
    {
        notification = std::move(text);
        notification_until = ImGui::GetTime() + 6;
        ui::notify(ui::NotifyKind::Ok, notification.c_str());
    }
    void message(std::string s)
    {
        status = s.substr(0, s.find('\n'));
        log += s + "\n";
        if (log.size() > 65536)
            log.erase(0, log.find('\n', log.size() - 65536) + 1);
    }
};
std::string relationship_name(std::string name);
void rebuild(Snapshot &s);
void filter(App &a);
// work_stop is replaced only here, before the worker starts (the previous worker has been joined), so the worker
// may read a.work_stop.get_token() while the UI thread only calls request_stop() (closing cancels the job).
// what: the name of the job in the job log.
template <class F> void work(App &a, std::string what, F f)
{
    if (a.busy)
        return;
    a.busy = true;
    a.work_stop = std::stop_source{};
    a.worker = rsr::map::StopWorker([&a, what = std::move(what), f = std::move(f)]() mutable {
        auto r = std::make_unique<Result>();
        rsr::job_log::Job log("research", what, a.work_stop.get_token());
        try
        {
            f(*r);
        }
        catch (const std::exception &e)
        {
            r->error = e.what();
        }
        catch (...)
        {
            r->error = "RUT met an error it cannot name. Try again, and look in the Job log if it comes back.";
        }
        r->what = what;
        if (!r->error.empty())
            log.fail(r->error);
        rsr::load_trace("worker: f returned");
        std::lock_guard lock(a.mutex);
        a.result = std::move(r);
    });
}
std::vector<fs::path> pick_files(HWND owner);
fs::path pick_folder(HWND owner, const wchar_t *title, const fs::path &remember = {});
fs::path folder_memory(const App &a, const char *purpose);
void choose_codec(App &a);
bool unsaved(const App &a);
std::string staged_changes(const PatchDocument &doc);
void load(App &a, std::vector<fs::path> paths, bool editor = false, bool append = false);
// Another game was chosen: its packages take the place of the same ones of the game before. What the user opened stays.
void follow_game(App &a, const fs::path &from, const fs::path &to);
bool auxiliary(std::string_view type);
std::string cell_text(const DataValue &value);
std::shared_ptr<Preview> decode(const Snapshot &data, Ref ref, std::shared_ptr<PatchDocument> doc);
void prepare_initial_draw(const Snapshot &data, Preview &view);
void select(App &a, std::size_t index);
void adopt_animation(App &a, std::shared_ptr<const AnimationClip> clip,
                     std::vector<std::shared_ptr<const AnimationClip>> variants = {});
const AnimationInfo &clock_info(const App &a);
// Events of the shown sequence clip (refreshed when the clip changes); empty without a clip or on decode failure.
const std::vector<AnimationEvent> &animation_event_list(App &a);
// True while event index was crossed by playback recently enough to stay highlighted.
bool animation_event_lit(const App &a, std::size_t index);
std::vector<std::shared_ptr<const AnimationClip>> load_variants(const Snapshot &data, Ref ref, const Preview &view,
                                                                bool blends = true);
std::vector<std::shared_ptr<const AnimationClip>> load_loose_variants(const Preview &preview, const fs::path &path);
std::vector<std::shared_ptr<const AnimationClip>> load_studio_variants(const Bytes &source, const ModelPreview &model,
                                                                       unsigned index, bool blends = true);
void build_preview(App &a);
void restore_descriptor(App &a);
void saved_result(App &a, Result &r);
void collect(App &a);
// Patched RPak saving: every package with staged edits is saved in one background job.
// Streamed (STARPAK) edits cannot overwrite the original, so those packages always become copies.
struct PatchSaveState
{
    std::size_t documents = 0, changes = 0;
    std::vector<fs::path> invalid;
};
PatchSaveState patch_save_state(const App &a);
bool streamed_changes(const PatchDocument &doc);
void save(App &a, PackageSave how);
// Assets taken out of a loaded package, replaced from another package, or added from it.
void package_change_menu(App &a, std::size_t package, const std::vector<std::uint64_t> &guids);
void patch_save_button(App &a, const char *id);
rapidjson::Document read_export_report(const fs::path &report);
std::vector<std::string> project_export_outputs(const fs::path &output, const rapidjson::Document &data,
                                                std::vector<std::string> *source_inputs = nullptr);
void export_scope_controls(App &a);
fs::path folder_memory(const App &a, const char *purpose);
// ReSearch exports run in a child process of this executable (the --research-argv entry: same parser and dispatcher
// as the in-process CLI) inside a kill-on-close job object. Closing RUT ends that job at once instead of waiting for
// the export. The exporter writes only to its private "<output>.partial-*" staging directory until publication, so a
// cancelled export is discarded by removing its staging paths, plus any output or report this run created.
struct ExportRun
{
    HANDLE job = nullptr, process = nullptr;
    fs::path output, report;
    bool hadOutput = false, hadReport = false;
    void cancel() const
    {
        if (job)
            TerminateJobObject(job, 130);
    }
    void discard() const
    {
        if (process)
            WaitForSingleObject(process,
                                INFINITE); // terminated processes release their files once the kernel ends them
        std::error_code e;
        if (!hadOutput)
            fs::remove_all(output, e);
        if (!hadReport)
            fs::remove(report, e);
        if (!process)
            return;
        const auto prefix = output.filename().wstring() + L".partial-" + std::to_wstring(GetProcessId(process)) + L"-";
        for (const auto &parent : {output.parent_path(), output})
            for (fs::directory_iterator it(parent, e), end; !e && it != end; it.increment(e))
                if (it->path().filename().wstring().starts_with(prefix))
                {
                    std::error_code r;
                    fs::remove_all(it->path(), r);
                }
    }
    ~ExportRun()
    {
        if (process)
            CloseHandle(process);
        if (job)
            CloseHandle(job);
    }
};
void discard_running_export(App &a);
void run_export_isolated(App &a, const std::vector<std::string> &args, const fs::path &output, const fs::path &report,
                         std::stop_token stop);
void export_selection(App &a);
void theme(App &a);
bool code_editor(App &a, std::string &text, bool editable);
void table(App &a);
void animation_audio_controls(App &a);
void animation_controls(App &a, bool options_only = false);
// Sequences tab sections (inline, no windows): first-person/ADS/config/attachments and the preview creator.
void sequences_view_section(App &a);
void sequences_builder_section(App &a);
// Sequences tab: header-derived type of a listed sequence (null while reading or unreadable), list refresh, and the
// Animation and Model sections.
const AnimationInfo *sequence_type(App &a, const SequenceItem &item);
void refresh_sequences(App &a);
void sequence_animation_section(App &a);
void sequence_model_section(App &a);
void ui_gallery(App &a);
void collision_toggle(App &a, bool enabled);
AnimationPose sample_current_animation(const App &a, bool companion = false, AnimationSimulationState *simulation = nullptr);
void refresh_animation_simulation(App &a);
void model_properties(App &a);
void preview_same_line(float width);
void free_roam_binding_control(App &a);
std::string research_type_name(const std::string &type);
void research_header(App &a);
float research_timeline_height(App &a);
bool research_timeline_visible(App &a);
void research_timeline(App &a);
void research_home(App &a);
void scene_controls(App &);
bool material_inspector_view(App &a);
extern bool research_texture_classic;
bool texture_inspector_view(App &a);
void research_badges(App &a, const Asset &asset);
void snapshot(App &a);
float visible_height();
bool blender_dock_visible(const App &a);
struct PaneSpan
{
    float extent = 0, least = 0, most = 0;
};
PaneSpan blender_dock_span(float avail, float timeline);
void blender_dock(App &a, float height);
const char *const blender_layout_names[]{"Side panel with send list", "Side panel", "Bottom dock"};
void preview_panel(App &a);
void unload(App &a, bool all, std::optional<std::size_t> package = {}, bool confirm = true);
void open_blender_panel(App &a);
bool can_export_to_blender(const Package &package, const Asset &asset);
void asset_row_menu(App &a);
void asset_list_contents(App &a);
void package_overview(App &a);
/* ---- M1 ReSearch (ui3 4.4): Blender-style preview header, timeline, merged browser column ---- */
void port_selection(App &a);
void research_palette(App &a);
extern bool research_focus_filter;
void preview_descriptor_dialog(App &a, bool saving);
void snapshot(App &a);
void open_module(ui::Module module);
std::optional<Ref> selected_rui(const App &a);
std::optional<Ref> selected_efct(const App &a);
// side: the edge the picture is drawn at. Materials and models are rendered at exactly that size.
bool asset_thumbnail(App &a, Ref ref, ImTextureRef &texture, float side,
                     std::array<unsigned, 2> *source = nullptr);
bool research_thumbnail(App &a, std::size_t row, ImTextureRef &texture, float side);
ui::Icon asset_icon(std::string_view type);
struct TypeChip
{
    const char *label;
    const char *types[4];
};
constexpr TypeChip kTypeChips[]{
    {"Models", {"mdl_", "mdl", nullptr, nullptr}},    {"Textures", {"txtr", "vtf", "txan", nullptr}},
    {"Materials", {"matl", "vmt", nullptr, nullptr}}, {"Effects", {"efct", "pcf", nullptr, nullptr}},
    {"Sequences", {"aseq", "arig", "anim", nullptr}}, {"Scripts", {"nut", "gnut", "wrap", nullptr}}};
bool chip_has(const TypeChip &chip, const std::string &type);
void research_type_chips(App &a);
void click_asset_row(App &a, int i, std::size_t index);
void asset_list_contents(App &a);
void research_packages(App &a);
void research_rows(App &a);
void research_panel(App &a);
void research_header(App &a);
const std::vector<SequenceItem> &sequences(App &a);
bool sequence_playing(const App &a, const SequenceItem &item, const std::string &playing);
bool capture_action(const App &a, const wchar_t *action);
void sync_blender(App &a);
bool blender_dock_visible(const App &a);
PaneSpan blender_dock_span(float avail, float timeline);
void play_sequence(App &a, const SequenceItem &item);
void blender_dock(App &a, float height);
void bind_pose(App &a);
void show_info_tab(App &a, int tab);
bool research_transport_visible(App &a);
float research_transport_row();
float research_timeline_height(App &a);
bool research_timeline_visible(App &a);
std::size_t fit_prefix(std::string_view text, float width);
std::string fit_text(const std::string &text, float width);
bool seek_bar(const char *id, float *time, float duration, float width);
void research_timeline(App &a);
void research_home(App &a);
void navigate_asset(App &a, Ref ref);
void asset_field(const char *label, const std::string &value);
void relationship_table(App &a, const Asset &source, const std::vector<std::uint64_t> *dependencies,
                        const std::vector<Ref> *dependants);
void effect_hierarchy(const EfctDefinition &definition);
/* ---- M1 Asset info: actions, material and texture thumbnails, file info ---- */
bool capture_action(const App &a, const wchar_t *action);
void pack_selection(App &a);
void info_actions(App &a, Ref ref);
void file_info_contents(App &a, std::size_t package);
extern bool research_focus_filter;
extern bool research_texture_classic;
void research_solo_chip(App &a, int chip);
void research_palette(App &a);
void dim_text(const char *text);
std::string break_at_separators(const std::string &text, float width);
float visible_height();
std::string grouped(std::size_t value);
std::string leaf_name(const std::string &name);
std::optional<Ref> loaded_ref(const App &a, std::uint64_t guid);
// One inspector row: a square thumbnail (the image keeps its own aspect inside it) and full, wrapped text beside it.
struct InfoRow
{
    std::optional<Ref> ref;
    ui::Icon icon = ui::Icon::File;
    std::string title, line, detail;
    bool selected = false;
    float side = 0;
};
bool info_row(App &a, const char *id, const InfoRow &r, std::array<unsigned, 2> *source = nullptr);
void stat_tiles(const std::vector<std::pair<std::string, std::string>> &stats);
void asset_fields(const Package &p, const Asset &asset);
void model_view_controls(App &a);
void model_bodygroups(App &a);
void model_tab(App &a, const Package &p, const Asset &asset);
const InspectorSlots &material_slots(App &a, Ref ref);
void material_textures(App &a, std::uint64_t guid, const std::string &fallback_name);
void model_materials_tab(App &a);
bool asset_has_material_links(const App &a, const Asset &asset);
void asset_materials_tab(App &a, const Asset &asset);
void sequences_tab(App &a);
void details_tab(App &a, Ref ref);
void info_panel(App &a);
void unload(App &a, bool all, std::optional<std::size_t> package, bool confirm);
void saved_result(App &a, Result &r);
void choose_associations(App &a);
void choose_codec(App &a);
void choose_oodle(App &a);
std::optional<Ref> selected_rui(const App &a);
std::optional<Ref> selected_efct(const App &a);
void decompile_selected_rui(const App &a, const Ref &ref);
void port_selection(App &a);
void preview_descriptor_dialog(App &a, bool saving);
void snapshot(App &a);
void custom_palette_contents(App &a);
void custom_palette(App &a);
void locator_window(App &a);
void open_blender_panel(App &a);
bool capture_action(const App &a, const wchar_t *action);
void capture_click(App &a, const wchar_t *action);
// Capture only: index of the tab label equal (case-insensitive) to RUT_CAPTURE_INFO_TAB, or -1. Consumed on the
// first match so an interactive capture can still change tabs afterwards.
int capture_info_tab(const App &a, const std::vector<const char *> &labels);
// Skin picker shared by the Model and Materials tabs (one skin state: the preview scene's).
void model_skin_combo(App &a);
/* ---- S3 shell: notifications, top bar, status bar and the searchable Settings page ---- */
struct ShellState
{
    int pref_category = 0;
    char pref_search[64]{};
    bool about = false;
    bool open_center = false;
    bool open_jobs = false;
    double path_check = 0;
    std::array<int, 16> path_state{};
    char chips[2][48]{};
    std::size_t chip_packages = SIZE_MAX, chip_assets = SIZE_MAX, chip_selected = SIZE_MAX;
    char chip_sel[32]{};
    double save_at = 0;
};
ShellState &shell();
extern App *shell_app;
void open_activity_action(void *);
ui::Icon notice_icon(ui::NotifyKind kind);
ui::Tone notice_tone(ui::NotifyKind kind);
void notification_toasts();
void notification_center();
int module_page(ui::Module module);
void open_module(ui::Module module);
void open_preferences(int category);
void new_window();
fs::path layout_file(const App &a);
bool shell_icon(const char *id, ui::Icon icon, const char *tooltip, int badge);
void menu(App &a);
void status_bar(App &a);
// Draws an option of settings_table: a tick, or a list of its choices. True when it was changed.
bool setting_control(App &a, const char *key, const char *label = nullptr);
bool contains_text(const char *hay, const char *needle);
struct PrefCategory
{
    const char *name;
    ui::Icon icon;
    const char *blurb;
    const char *keywords;
};
constexpr PrefCategory kPrefCategories[]{
    {"Interface", ui::Icon::Layers, "Layout, lists, the status bar and tutorials.",
     "interface full asset paths rui package copies status bar layout reset panel view rows details list table "
     "tutorials tutorial help first time guide"},
    {"Theme", ui::Icon::Sun, "ReSearch colours and the asset type palette.",
     "theme dark light custom palette colours colors asset type alpha appearance studio font"},
    {"Keymap", ui::Icon::Sliders, "Every shortcut, including the palette key.",
     "keymap keyboard shortcuts keys bindings palette hotkeys controls"},
    {"Paths", ui::Icon::Folder, "External programs and game files",
     "paths game folder python tool blender oodle miles decoder audio codec "
     "locate missing dependencies parsing"},
    {"Export", ui::Icon::Upload, "How exported files are written.",
     "export include referenced assets dependencies raw diagnostic data texture format dds png mips model rig smd cast "
     "rmax qc collision"},
    {"Preview", ui::Icon::Eye, "3D preview display and camera.",
     "preview display frame rate fps vsync free roam mouse button background 3d camera"},
    {"Blender", ui::Icon::Link, "Send models to Blender.", "blender connection transfer receiver executable"},
    {"Files", ui::Icon::File, "Windows file associations.", "files associations open with"},
};
enum PathState : int
{
    PathFound = 0,
    PathMissing = 1,
    PathOptional = 2
};
void path_chip(int state);
int path_state(const std::string &value, bool optional);
void pref_section(const char *title);
void path_display_row(const char *id, const char *label, std::string text, ui::Icon action, const char *tooltip,
                      int state, bool &clicked);
void pref_category_body(App &a, int category);
void application_settings(App &a);
void publish_editor_asset_load(App &a);
void loading_window(App &a);
void project_preview(App &a, const std::vector<std::string> &files);
void ensure_research_scene(App &a);
void frame(App &a);
void create_flip_swap_chain(App &a, IDXGIFactory *base);
void resize(App &a);
void capture(App &a, ID3D11Texture2D *offscreen = nullptr);
std::vector<fs::path> dropped_files(HDROP drop);
void drop_paths(App &a, std::vector<fs::path> paths);
struct WindowDropTarget final : IDropTarget
{
    LONG refs = 1;
    App *app = nullptr;
    HWND hwnd = nullptr;
    DWORD effect = DROPEFFECT_NONE;
    static bool has_files(IDataObject *data)
    {
        FORMATETC f{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        return data && data->QueryGetData(&f) == S_OK;
    }
    void hover(POINTL pt)
    {
        POINT p{pt.x, pt.y};
        ScreenToClient(hwnd, &p);
        if (ImGui::GetCurrentContext())
            ImGui::GetIO().AddMousePosEvent(float(p.x), float(p.y));
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override
    {
        if (!out)
            return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDropTarget)
        {
            *out = static_cast<IDropTarget *>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ULONG(InterlockedIncrement(&refs)); }
    ULONG STDMETHODCALLTYPE Release() override { return ULONG(InterlockedDecrement(&refs)); }
    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject *data, DWORD, POINTL pt, DWORD *out) override
    {
        effect = has_files(data) ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        ui::set_os_drag_active(effect != DROPEFFECT_NONE);
        if (effect == DROPEFFECT_COPY && universal_packing_active())
        {
            FORMATETC f{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
            STGMEDIUM medium{};
            if (SUCCEEDED(data->GetData(&f, &medium)))
            {
                ui::set_os_drag_count(DragQueryFileW(static_cast<HDROP>(medium.hGlobal), 0xffffffff, nullptr, 0));
                ReleaseStgMedium(&medium);
            }
        }
        hover(pt);
        *out = effect;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL pt, DWORD *out) override
    {
        hover(pt);
        *out = effect;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragLeave() override
    {
        ui::set_os_drag_active(false);
        effect = DROPEFFECT_NONE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Drop(IDataObject *data, DWORD, POINTL pt, DWORD *out) override
    {
        ui::set_os_drag_active(false);
        hover(pt);
        *out = DROPEFFECT_NONE;
        FORMATETC f{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        STGMEDIUM medium{};
        if (!app || !data || FAILED(data->GetData(&f, &medium)))
            return S_OK;
        auto paths = dropped_files(static_cast<HDROP>(medium.hGlobal));
        ReleaseStgMedium(&medium);
        if (!paths.empty())
        {
            *out = DROPEFFECT_COPY;
            try
            {
                drop_paths(*app, std::move(paths));
            }
            catch (const std::exception &e)
            {
                app->error = e.what();
            }
        }
        return S_OK;
    }
};
extern WindowDropTarget window_drop_target;
LRESULT CALLBACK procedure(HWND hwnd, UINT msg, WPARAM w, LPARAM l);
} // igui
} // rsr
