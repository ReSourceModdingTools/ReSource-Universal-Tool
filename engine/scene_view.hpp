#pragma once
#include "formats/efct.hpp"
#include "formats/model_preview.hpp"
#include "engine/efct_material.hpp"
#include "engine/efct_render.hpp"
#include "formats/scene_viewmodel.hpp"
#include "foundation/alpha/weapon_config_reader.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace rsr
{
struct ModelPreview;
struct PreviewSettings;
struct ModelMaterialBinding;
class AnimationClip;
}
struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11ShaderResourceView;
namespace rsr
{
struct SceneCreateOptions
{
    bool debug_device = false;
    ID3D11Device *shared_device = nullptr;
    ID3D11DeviceContext *shared_context = nullptr;
    bool offscreen = false;
};
struct SceneCanvasInput
{
    float look_x = 0, look_y = 0, forward = 0, right = 0, up = 0, wheel = 0, seconds = 0;
    bool boost = false;
};
enum class SceneCameraMode
{
    free_roam,
    orbit
};
// Hidden is an explicit visibility decision. Unknown bounds must use uncertain,
// which throttles evaluation without asserting that the effect is off screen.
enum class SceneEffectVisibility
{
    visible,
    hidden,
    uncertain
};
struct SceneEffectEfficiency
{
    bool enabled = true, sleep_hidden = true;
    float throttled_hz = 4, max_step_seconds = .1f, idle_seconds = .25f;
};
struct SceneStatus
{
    bool ready = false, playing = false, loop = true, warp = false, debug_available = false;
    std::string blocker;
    double time = 0, window = 10;
    std::uint64_t source_guid = 0, visibility_epoch = 1, frames = 0;
    std::size_t live_particles = 0, geometry_candidates = 0, material_layers = 0, library_builds = 0;
    unsigned width = 0, height = 0, debug_errors = 0;
    SceneCameraMode camera = SceneCameraMode::free_roam;
    bool model = false;
    std::uint32_t model_lod = 0, model_skin = 0;
    bool effect_sleeping = false, effect_throttled = false;
    std::uint64_t effect_evaluations = 0, effect_skipped_frames = 0, effect_clock_clamps = 0;
    std::size_t model_vertices = 0, model_triangles = 0, model_bones = 0;
    std::size_t model_materials = 0, model_textured = 0; // declared materials and those resolved to textures
    std::array<float, 3> eye{0, 0, 25}, forward{0, 0, -1};
};
struct SceneLighting
{
    bool bloom = true;
    float exposure = 1, bloom_strength = .35f, bloom_threshold = .9f, bloom_radius = 1.5f;
    bool reflections = true, use_game_environment = true;
    float reflection_strength = .8f, ambient = .25f, key_intensity = .75f, fill_intensity = .15f;
    std::uint64_t environment_guid = 0;
    std::array<float, 3> key_direction{-.4f, .7f, .6f}, key_color{1, 1, 1}, ambient_color{1, 1, 1};
};
struct SceneReadback
{
    unsigned width = 0, height = 0;
    Bytes rgba;
}; // display-encoded RGBA8, actual GPU readback
// Failure leaves no partial view. Display scene_creation_error() and retry on a subsequent frame.
HWND create_scene_view(HWND parent, int controlid, const SceneCreateOptions &options = {}) noexcept;
HWND create_offscreen_scene_view(HWND parent, int controlid, ID3D11Device *device) noexcept;
// Models an effect draws load on a worker and appear when they are there, instead of holding the window until then.
// scene_views_compiling() is true meanwhile.
void set_scene_background_loading(HWND window, bool enabled);
const char *scene_creation_error() noexcept;
void scene_views_hibernate(bool suspend); // posts to every windowed view: stop/restart its 16 ms timer
unsigned scene_views_windowed();
unsigned scene_views_parked();
// True while any scene view still compiles game shader stages for its drawn materials (headless capture waits for it).
bool scene_views_compiling();
// What showing an effect costs, done ahead on a worker: its materials on the view's device and the bounds its
// playback reaches. Owner keeps the packages.
struct SceneEffectFraming
{
    bool found = false;
    std::array<float, 3> low{}, high{};
    float minimum_distance = 0;
};
struct SceneEffectPreparation
{
    std::shared_ptr<const void> owner;
    std::span<const Package> packages;
    ID3D11Device *device = nullptr; // held by the library
    std::shared_ptr<EfctMaterialLibrary> library;
    std::shared_ptr<const EfctProgram> program;
    std::optional<SceneEffectFraming> framing;
};
// How long the preview plays an effect before it starts again.
double effect_window(const EfctProgramInfo &info);
// Previous: an earlier preparation whose materials are used again when it has the same packages and device.
std::shared_ptr<const SceneEffectPreparation> prepare_scene_effect(
    ID3D11Device *device, std::shared_ptr<const EfctProgram> program, std::shared_ptr<const void> owner,
    std::span<const Package> packages, bool framing, const std::shared_ptr<const SceneEffectPreparation> &previous = {});
// The camera stays when this is another version of the effect on show, by its guid.
SceneStatus set_scene_effect(HWND view, std::shared_ptr<const EfctProgram> program,
                             std::shared_ptr<const void> snapshot_owner, std::span<const Package> packages,
                             std::uint64_t source_guid,
                             const std::shared_ptr<const SceneEffectPreparation> &prepared = {});
// Same-device material bindings prepared by a background worker; this route
// never parses packages/materials on the render thread. Owner retains inputs.
SceneStatus set_scene_effect_prepared(HWND view, std::shared_ptr<const EfctProgram>,
                                      std::shared_ptr<const void> snapshot_owner, std::span<const EfctMaterialBinding>,
                                      std::uint64_t source_guid);
SceneStatus set_scene_model(HWND view, std::shared_ptr<const ModelPreview> model,
                            std::shared_ptr<const void> snapshot_owner, std::span<const Package> packages,
                            std::uint64_t source_guid);
enum class SceneShading
{
    Wire,
    Solid,
    Textured
};
SceneShading scene_model_shading(HWND view);
void set_scene_model_shading(HWND view, SceneShading mode);
void set_scene_model_lod(HWND view, std::uint32_t lod);
void set_scene_model_skin(HWND view, std::uint32_t skin);
void set_scene_model_body(HWND view, std::uint32_t bodypart, std::uint32_t bodymodel);
void set_scene_model_bones(HWND view, bool visible);
// Whether the primary model's own mesh is drawn; on for every newly selected model. Its bones, the overlays and the
// companion (e.g. a collision mesh) are drawn either way.
void set_scene_model_mesh(HWND view, bool visible);
// Source XYZ row-major 3x4 skinning matrices (world * inverse_bind). Only the
// bone palette and optional bone-overlay vertices change; mesh data stays fixed.
// An empty palette restores the bind pose. Every stored vertex influence is used.
void set_scene_model_pose(HWND view, std::span<const PreviewMatrix> skinning);
// Model framing: the shared thumbnail three-quarter view (thumbnail_view.hpp) of the posed model instead of the
// front view. Applies from the next camera reset.
void set_scene_three_quarter(HWND view, bool enabled);
// A second immutable GPU model (e.g. pilot hands), using the primary snapshot
// materials and camera. Sample its bound animation with the same clock.
void set_scene_companion_model(HWND view, std::shared_ptr<const ModelPreview> model);
void set_scene_companion_pose(HWND view, std::span<const PreviewMatrix> skinning);
// Scene actors: further immutable models placed in Source world space (e.g. sequence actors), each with
// its own world matrix and skinning palette, drawn with the shared camera, lighting and the material library
// of the given snapshot. The view is a ready stage with any number of actors, 0 included (bind pose at identity until
// posed; the camera is kept, frame with frame_scene_actors). Replaces the previous actor list; an empty list removes
// all actors.
// actor_packages: where the materials of these actors are, when that is not `packages`; the shown effect or model keeps
// its own packages and materials.
void set_scene_actors(HWND view, std::span<const std::shared_ptr<const ModelPreview>> models,
                      std::shared_ptr<const void> snapshot_owner, std::span<const Package> packages,
                      std::shared_ptr<const std::vector<Package>> actor_packages = {});
// world: Source 3x4 row-major actor transform. skinning: AnimationPose::skinning of that model (empty = bind pose).
void set_scene_actor_pose(HWND view, std::size_t actor, const PreviewMatrix &world,
                          std::span<const PreviewMatrix> skinning, bool visible);
// Frames the visible actors at their current transforms.
void frame_scene_actors(HWND view);
// Source-space axis-aligned bounds of an actor's vertices as posed now (world and skinning); false when the actor has
// no vertices. Measured once per pose.
bool scene_actor_bounds(HWND view, std::size_t actor, std::array<float, 3> &low, std::array<float, 3> &high);
// Static world geometry (e.g. an opened map) drawn in Source space with the actors, the shared camera, lighting and
// game shader pass. Immutable once prepared; any number of views may show the same world on the same device.
struct SceneWorld;
// Largest vertex and index counts 1 GPU chunk can hold (32-bit buffer byte ranges); split larger geometry into
// several chunks.
std::array<std::size_t, 2> scene_world_chunk_limits();
// Uploads chunks on any thread (the device must be thread-safe). Every chunk is static (no bones, lod 0, bodymodel 0)
// and its submesh material_slot indexes materials, which apply to all chunks; draw order follows the chunk and
// submesh order. owner keeps whatever the bindings read alive. Chunk vertex data is released after upload.
std::shared_ptr<const SceneWorld> prepare_scene_world(ID3D11Device *device, std::vector<ModelPreview> chunks,
                                                      std::span<const ModelMaterialBinding> materials,
                                                      std::shared_ptr<const void> owner);
std::size_t scene_world_triangles(const SceneWorld &);
// Shows a prepared world (nullptr removes it). No upload: a pointer swap on the owning thread. The world stays across
// set_scene_actors and model changes; it is drawn while the view is a ready stage. Its device must be the view's.
void set_scene_world(HWND view, std::shared_ptr<const SceneWorld> world);
// Source-space ray under a screen position in the last drawn frame (same mapping as unproject_scene_point): origin on
// the near plane, unit direction away from the camera.
bool scene_view_ray(HWND view, std::array<float, 2> minimum, std::array<float, 2> screen,
                    std::array<float, 3> &origin, std::array<float, 3> &direction);
// Dear ImGui controls and overlay reused from our Alpha attachment diagnostics.
// Draw the overlay immediately after ImGui::Image, in that same ImGui window.
void scene_attachment_controls(HWND view);
void set_scene_orientation_helpers(HWND view, bool grid, bool axes);
bool scene_overlay_wants_mouse(HWND view, std::array<float, 2> minimum, std::array<float, 2> maximum);
void draw_scene_overlay(HWND view, std::array<float, 2> minimum, std::array<float, 2> maximum);
// Screen overlay of the model skeleton. skeleton draws joints and parent links; axes and names apply to
// every bone independently of skeleton. selected and hovered (-1 none) always show their own axes and name.
// joint_radius and line_width are screen pixels supplied by the caller's UI metrics (DPI-scaled).
// Persists across model changes. Source-space bones are drawn through the viewer's Source basis.
struct SceneBoneOverlay
{
    bool skeleton = false, axes = false, names = false;
    int selected = -1, hovered = -1;
    float joint_radius = 0, line_width = 0;
};
void set_scene_bone_overlay(HWND view, const SceneBoneOverlay &overlay);
// Bone nearest the screen point within radius pixels, or -1: the nearest projected joint wins; when no
// joint is in range, the nearest parent-to-child link in range picks its parent bone (the bone it leaves).
int scene_pick_bone(HWND view, std::array<float, 2> minimum, std::array<float, 2> maximum, std::array<float, 2> point,
                    float radius);
void clear_scene_view(HWND view);
void set_scene_background(HWND view, COLORREF color);
// Opacity of the empty part of the view, 1 by default. Below 1 the image's alpha is the scene's coverage, so the UI
// under the view shows through where nothing is drawn.
void set_scene_background_alpha(HWND view, float alpha);
void set_scene_playing(HWND view, bool playing);
void set_scene_loop(HWND view, bool loop);
void restart_scene_view(HWND view);
void seek_scene_view(HWND view, double seconds);
void set_scene_effect_efficiency(HWND view, const SceneEffectEfficiency &settings);
void set_scene_effect_visibility(HWND view, SceneEffectVisibility visibility);
void set_scene_seed(HWND view, std::uint32_t seed);
// For single pictures of an effect: particles whose material cannot be drawn are left out instead of standing in as
// plain glows, and glows that fade in over several frames are there at once.
struct SceneStill
{
    std::array<float, 3> other_points{}, velocity{}; // EfctRenderOptions
    float brightness = 1;                            // of the particles, not of the backdrop
    unsigned checks = 0; // squares of a chequered backdrop from top to bottom, for effects that bend what is behind them
};
void set_scene_still(HWND view, const SceneStill &still);
// A model the open effect draws, loaded when it was not yet: how far it reaches from its origin, or why it is not drawn.
struct SceneEffectModelInfo
{
    float radius = 0;
    bool found = false; // in the packages the effect was opened with
    std::string error;
};
SceneEffectModelInfo scene_effect_model(HWND view, const std::string &model);
void reset_scene_camera(HWND view, const std::shared_ptr<const SceneEffectPreparation> &prepared = {});
void set_scene_camera(HWND view, SceneCameraMode mode);
// The opening camera, around a Source-space point and as far away as shows this radius. Keeps the camera mode.
void frame_scene_sphere(HWND view, std::array<double, 3> middle, double radius);
// Free-roam camera at a Source-space origin looking along Source angles (pitch, yaw, roll degrees). fov_degrees: Source
// FOV (horizontal at 4:3), 0 = preview default. Roll and FOV hold until the user looks or moves, frames or resets the
// camera.
void set_scene_camera_pose(HWND view, std::array<float, 3> origin, std::array<float, 3> angles, float fov_degrees = 0);
// Screen position of a Source-space point in the last drawn frame (same mapping as draw_scene_overlay); false behind
// the camera.
bool project_scene_point(HWND view, std::array<float, 2> minimum, std::array<float, 3> point,
                         std::array<float, 2> &screen);
/* Source-space point under a screen position on the horizontal plane z = plane_z (inverse of project_scene_point). */
bool unproject_scene_point(HWND view, std::array<float, 2> minimum, std::array<float, 2> screen, float plane_z,
                           std::array<float, 3> &point);
/* World transform of a named attachment on a posed scene actor; false when the actor has no such attachment. */
bool scene_actor_attachment(HWND view, std::size_t index, const std::string &name, PreviewMatrix &world);
void set_scene_lighting(HWND view, const SceneLighting &lighting);
SceneLighting scene_lighting_settings(HWND view);
void scene_capture_preview_settings(HWND view, PreviewSettings &settings);
void scene_restore_preview_settings(HWND view, const PreviewSettings &settings);
bool scene_viewmodel_controls(HWND view);
SceneViewmodelSettings scene_viewmodel_settings(HWND view);
void set_scene_viewmodel_settings(HWND view, const SceneViewmodelSettings &settings);
// A clip is held only to cache authored motion-settling timing; changing the
// clip, tracking bone or tolerance recomputes it once, never per frame.
void set_scene_viewmodel_animation_clip(HWND view, std::shared_ptr<const AnimationClip> clip);
// Exact grid sampler at the common animation clock, including the optional base
// pose for additive corners. Unchanged tuples reuse the cached settling result.
void set_scene_viewmodel_animation_grid(HWND view, std::span<const std::shared_ptr<const AnimationClip>> variants,
                                        const std::array<float, 2> &parameters,
                                        std::shared_ptr<const AnimationClip> base = {}, float additive_weight = 1,
                                        unsigned selected_variant = 0);
// Loads an authored weapon config, resolving #base files beside it. Modifier
// selection/exclusivity and timing arithmetic are the original Alpha code.
void load_scene_viewmodel_config(HWND view, const fs::path &path);
// Applies an already parsed weapon config from any source (loose file, loaded RPAK WEPN/WRAP, VPK script). fetch
// resolves each #base by name from the same source; failures leave the previous selection cleared with a status.
void apply_scene_viewmodel_config(HWND view, const AlphaConfig::Document &config, const AlphaConfig::Fetch &fetch);
void clear_scene_viewmodel_config(HWND view, std::string status = {});
// The selected config's resolved viewmodel key (WeaponData/viewmodel), empty when none.
std::string scene_viewmodel_config_model(HWND view);
// Inline config details shared by every host: status, ADS modifiers and calculation order, timing, value sources and
// the Inspect values table. No windows or popups.
void scene_viewmodel_config_details(HWND view);
// View/ADS options without the config tree (scene_viewmodel_tool_options = these + loose config path + details).
bool scene_viewmodel_view_options(HWND view);
// Companion (hands) skin family; drawn with the companion's own skin table.
void set_scene_companion_skin(HWND view, std::uint32_t skin);
std::uint32_t scene_companion_skin(HWND view);
void set_scene_viewmodel_animation(HWND view, std::string_view name, std::string_view activity, double seconds,
                                   double duration);
SceneStatus scene_view_status(HWND view);
// Explicit snapshot export. Captures current camera/time/postprocess without
// advancing playback; saves display-encoded RGBA as PNG. Current backdrop is opaque.
void save_scene_preview_png(HWND view, const fs::path &path);
void save_preview_png(const SceneReadback &image, const fs::path &path);
// Returns true when the copied Alpha bloom/exposure controls change settings.
bool scene_lighting_controls(HWND view);
bool scene_camera_controls(HWND view);
bool scene_effect_controls(HWND view);
// Granular scene controls (ReIgnite viewport header and its popovers). Each returns true on change.
// The aggregate *_controls functions above are kept and built from these.
bool scene_lighting_popover(HWND view);                     // ambient, key and fill lights
bool scene_environment_popover(HWND view);                  // reflections, cubemap source, reflection strength
bool scene_post_popover(HWND view);                         // bloom and exposure
bool scene_camera_tool_options(HWND view, float width = 0); // inline header row: camera speed
bool scene_effect_tool_options(HWND view, float width = 0); // inline header row: particle seed, preview window
bool scene_visualization_options(HWND view);                // particle lighting, visualization size, brightness, tint
bool scene_viewmodel_tool_options(HWND view); // first-person and ADS options without the collapsing header
void scene_projection_flags(HWND view, bool &firstPerson, bool &frame, bool &game, bool apply = false);
void scene_orientation_helpers(HWND view, bool &grid, bool &axes);
// The same preview values as plain data, for pages that draw their own controls. A setter restarts what depends on it.
struct SceneEffectOptions
{
    std::uint32_t seed = 0;
    float window = 0, window_least = 0, window_limit = 0; // seconds; editable only for looping emitters
    bool looping = false;
    float camera_speed = 0, camera_speed_least = 0, camera_speed_limit = 0;
    std::array<float, 3> particle_lighting{1, 1, 1};
    std::array<float, 4> tint{1, 1, 1, 1};
    float size = 1, brightness = 1;
    std::vector<EfctControlPoint> control_points; // Source space; one that is not in the list is at the origin
};
SceneEffectOptions scene_effect_options(HWND view);
void set_scene_effect_options(HWND view, const SceneEffectOptions &options);
struct SceneEnvironments
{
    struct Cubemap
    {
        std::uint64_t guid = 0;
        std::string package;
    };
    std::vector<Cubemap> cubemaps; // in the packages of the shown effect
    bool from_game = false;        // a loaded cubemap lights the scene, not the generated studio
    std::string error;
};
SceneEnvironments scene_environments(HWND view, bool retry = false);
// Test seam: the ReIgnite page registers a headless page render; efct-ui-self-test <out.png> runs it.
using SceneUiTestHook = void (*)(const char *png_path);
void set_scene_ui_test_hook(SceneUiTestHook hook);
void run_scene_ui_test(const char *png_path);
SceneReadback read_scene_view(
    HWND view); // explicit synchronous diagnostic capture, no automatic pixel-visibility claim
// Same-device GPU texture for an ImGui image. No swapchain, native toolbar or
// CPU readback is used by offscreen mode. Pointer is borrowed until resize/clear.
ID3D11ShaderResourceView *render_scene_canvas(HWND view, unsigned width, unsigned height);
void scene_canvas_input(HWND view, const SceneCanvasInput &input);
void test_scene_view();
}
