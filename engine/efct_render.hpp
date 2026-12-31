#pragma once
#include "formats/efct.hpp"
#include "engine/efct_material.hpp"
#include <engine/core/render/preview/particle_draw.h>
#include <foundation/core/render/preview/efct_native_draw.h>
#include <memory>
#include <optional>

namespace rsr
{
struct EfctControlPoint
{
    int index = 0;
    std::array<float, 3> position{}, forward{1, 0, 0}, right{0, -1, 0}, up{0, 0, 1}; // Source XYZ
    bool operator==(const EfctControlPoint &) const = default;
};
struct EfctRenderOptions
{
    double time = 0;
    std::uint32_t seed = 0;
    std::vector<EfctControlPoint> control_points; // of the root effect; one that is not in the list is at the origin
    std::array<float, 3> lighting{1, 1, 1};
    std::array<float, 4> tint{1, 1, 1, 1};
    float size = 1, brightness = 1;
    std::uint64_t source_revision = 0, visibility_epoch = 1;
    // Native runtime only: viewer camera position (Source XYZ) used as the
    // "player" by Set Control Point To Player / Orient Toward Player etc.
    std::optional<std::array<float, 3>> camera_source;
    // Native runtime only: viewer forward direction (Source XYZ) for render-time
    // view-space operators (render_screen_velocity_rotate).
    std::optional<std::array<float, 3>> camera_forward_source;
    // Native runtime only, preview-owned (same D3D device as the bindings):
    // glow_texture draws Render light source glows and is the fallback for decal
    // layers whose material does not resolve; strip_texture is the rope fallback.
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> glow_texture, strip_texture;
    // Particle layers whose material is unresolved draw as additive glow_texture
    // placeholders instead of rejecting the frame (scene preview only).
    bool placeholder_materials = false;
    // Such layers are left out instead: a picture of the effect shows only what is really it.
    bool skip_unresolved_materials = false;
    // Effects that need a host: where it puts every control point after the first (beam ends, colours, scales), and how
    // fast the first one travels (trails, drips). Source XYZ, units and units per second.
    std::array<float, 3> other_points{}, velocity{};
    // Viewer camera for screen-space operators (Remap World CP to Screen CP). Matrices
    // map Source XYZ world points, row-major with column vectors: out = M * (p,1).
    bool has_view = false;
    std::array<float, 16> world_to_view{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1},
        world_to_clip{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    float screen_width = 1920, screen_height = 1080, fov_degrees = 90; // fov: horizontal
    // World height of the ground plane the trace operators collide with (Source Z).
    float ground_height = 0;
    // Added to every batch's visibility collection key, so several effects can share one renderer.
    std::uint64_t collection_key_base = 0;
};
struct EfctRenderFrame
{
    EfctPreviewDraw::Snapshot snapshot;
    std::size_t live_particles = 0;
    double effect_time = 0;
    // Native runtime only: non-sprite/trail draw items (ropes, models, lights,
    // decals) for a renderer to draw; the D3D11 snapshot path ignores them.
    EfctNativeDraw::List extra;
    std::string runtime = "native";
};
// Bindings use efct_program_info().layers order and the viewport's D3D device.
EfctRenderFrame make_efct_render_frame(const EfctProgram &program, std::span<const EfctMaterialBinding> materials,
                                       const EfctRenderOptions &options);
// Native runtime: rope/decal carrier layers (render_rope, Emit Decal) may draw
// with a fallback texture, so a failed binding for them must not reject the effect.
bool efct_layer_material_optional(const EfctProgram &program, std::size_t layer);
// Native runtime: the program has Render models renderers (EfctRenderFrame::extra.models).
bool efct_program_draws_models(const EfctProgram &program);
// Draw and sleep rules of the root element header (what the engine reads for the collection).
struct EfctCullRules
{
    float minimum_distance = 0, maximum_distance = 0; // viewer to collection bounds
    float sleep_seconds = 0;                          // simulated this long after it was last drawn
    bool distance_exempt = false;                     // view model or screen space effect
};
EfctCullRules efct_cull_rules(const EfctProgram &program);
// One placed effect stepped with wall time (the same runner, operators and frame conversion as
// make_efct_render_frame, which replays from 0 for a requested time). Not thread safe; any thread may own it.
class EfctLiveEffect
{
  public:
    // Starts the effect and runs its authored warm-up.
    EfctLiveEffect(std::shared_ptr<const EfctProgram> program, std::uint32_t seed,
                   std::vector<EfctControlPoint> control_points, const EfctRenderOptions &view);
    ~EfctLiveEffect();
    EfctLiveEffect(EfctLiveEffect &&) noexcept;
    EfctLiveEffect &operator=(EfctLiveEffect &&) noexcept;
    // Moves the control points on the next step (the operators see the motion).
    void set_control_points(std::vector<EfctControlPoint> control_points);
    // An effect that has finished starts again, so one-shot effects stay visible in an editor.
    void advance(double seconds, const EfctRenderOptions &view);
    EfctRenderFrame frame(std::span<const EfctMaterialBinding> materials, const EfctRenderOptions &options);
    // Source XYZ bounds of the live particles including their radius; false when there are none.
    bool bounds(std::array<float, 3> &minimum, std::array<float, 3> &maximum) const;
    std::size_t live_particles() const;
    std::uint64_t completed_runs() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
