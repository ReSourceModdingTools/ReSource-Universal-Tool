// Original map-editor UI adapter over our existing bounded EFCT renderer.
#include "modules/ReBuild/map_particle_preview.hpp"
#include "engine/map_asset_preview.hpp"
#include "engine/effect_thumbnails.hpp"
#include "engine/scene_view.hpp"
#include "imgui.h"
#include "foundation/resource_pool.hpp"
#include "foundation/map_parallel.hpp"
#include "modules/ReBuild/map_number_fields.hpp"
#include "engine/preview_canvas_input.hpp"
#include <wrl/client.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <future>
#include <memory>
#include <stop_token>
#include <string>
#include <unordered_map>
namespace rsr::map
{
namespace
{
using Microsoft::WRL::ComPtr;
struct Preview
{
    ComPtr<ID3D11Device> device;
    HWND scene{};
    std::string name, error;
    std::uint64_t revision{};
    std::uint32_t seed{};
    bool requested{};
    std::shared_ptr<const MapParticlePreview> snapshot;
    ~Preview()
    {
        if (scene)
            DestroyWindow(scene);
    }
};
std::unique_ptr<Preview> state;
MapParticleEfficiency efficiency;
void apply_efficiency(HWND scene)
{
    SceneEffectEfficiency options;
    options.enabled = efficiency.enabled;
    options.sleep_hidden = efficiency.sleep_hidden;
    options.throttled_hz = efficiency.throttled_hz;
    set_scene_effect_efficiency(scene, options);
}
}
void clear_map_particle_preview()
{
    state.reset();
}
namespace
{
struct Tile
{
    ComPtr<ID3D11Device> device;
    HWND scene{};
    std::uint64_t revision{};
    int last_frame{};
    ID3D11ShaderResourceView *image{};
    unsigned width{}, height{};
    bool still{}, requested{};
    std::string blocker;
    // Where the camera stands and when the effect is at its fullest, measured beside the UI thread.
    struct View
    {
        EffectPeak peak;
        std::optional<EffectShot> shot;
    };
    std::stop_source leave; // ends its wait for the shared job budget
    rsr::map::Task<View> measured;
    double fullest = 0;
    ~Tile()
    {
        leave.request_stop();
        if (scene)
            DestroyWindow(scene);
    }
};
std::unordered_map<std::string, std::unique_ptr<Tile>> tiles;
int tile_sweep_frame = -1;
}
void clear_map_particle_tiles()
{
    tiles.clear();
}
MapParticleTile map_particle_tile(ID3D11Device *device, std::string_view name, unsigned width, unsigned height,
                                  bool playing)
{
    MapParticleTile out;
    if (!device || name.empty() || !width || !height)
    {
        out.blocker = "No effect";
        return out;
    }
    const int frame = ImGui::GetFrameCount();
    if (tile_sweep_frame != frame)
    {
        tile_sweep_frame = frame;
        std::erase_if(tiles, [&](const auto &item) {
            // One that is still being measured goes a moment later: its thread is never waited for here.
            const auto &t = *item.second;
            return t.last_frame < frame - 1 &&
                   (!t.measured.valid() || t.measured.wait_for(std::chrono::seconds(0)) == std::future_status::ready);
        });
    }
    auto &slot = tiles[std::string(name) + '@' + std::to_string(width) + 'x' + std::to_string(height)];
    if (!slot || slot->device.Get() != device || slot->revision != map_assets_catalog_revision())
    {
        slot = std::make_unique<Tile>();
        slot->device = device;
        slot->revision = map_assets_catalog_revision();
    }
    auto &t = *slot;
    t.last_frame = frame;
    if (!t.blocker.empty())
    {
        out.blocker = t.blocker;
        return out;
    }
    try
    {
        if (!t.scene)
        {
            if (!t.requested)
                t.requested = map_assets_request_particle(name);
            auto snapshot = t.requested ? map_assets_get_particle(name) : nullptr;
            if (!snapshot)
            {
                auto status = map_assets_status(name, MapAssetKind::Particle);
                // A refused request (no loaded package has the effect, or no room yet) says so and is made again.
                if (t.requested && !status.pending)
                    t.blocker = status.blocker;
                out.blocker = status.pending ? std::string{} : status.blocker;
                out.pending = out.blocker.empty();
                return out;
            }
            if (!t.measured.valid())
                t.measured = rsr::map::map_async([snapshot, cancel = t.leave.get_token()] {
                    NativeResourceRequest request;
                    request.cancel = cancel;
                    const NativeResourceLease lease(request);
                    Tile::View view;
                    view.peak = effect_peak(*snapshot->program);
                    view.shot = effect_shot(*snapshot->program, view.peak.time, 16);
                    return view;
                });
            if (t.measured.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            {
                out.pending = true;
                return out;
            }
            const auto view = t.measured.get();
            t.fullest = view.peak.time;
            t.scene = create_offscreen_scene_view(HWND_MESSAGE, 0, device);
            if (!t.scene)
            {
                t.blocker = scene_creation_error();
                out.blocker = t.blocker;
                return out;
            }
            auto ready =
                set_scene_effect_prepared(t.scene, snapshot->program, snapshot, snapshot->materials, snapshot->guid);
            if (!ready.ready)
                throw Error(ready.blocker);
            apply_efficiency(t.scene);
            set_scene_camera(t.scene, SceneCameraMode::orbit);
            set_scene_orientation_helpers(t.scene, false, false);
            set_scene_loop(t.scene, true);
            if (view.shot)
                aim_scene(t.scene, *view.shot);
            seek_scene_view(t.scene, view.peak.first); // no wait for an effect that starts late
        }
        auto status = scene_view_status(t.scene);
        if (playing)
        {
            if (!status.playing)
                set_scene_playing(t.scene, true);
            t.still = false;
        }
        else if (status.playing || !t.still)
        {
            set_scene_playing(t.scene, false);
            seek_scene_view(t.scene, t.fullest);
            t.still = false;
        }
        set_scene_effect_visibility(t.scene, SceneEffectVisibility::visible);
        if (playing || !t.still || t.width != width || t.height != height || !t.image)
        {
            t.image = render_scene_canvas(t.scene, width, height);
            t.width = width;
            t.height = height;
            t.still = !playing && t.image;
        }
        out.image = t.image;
    }
    catch (const std::exception &e)
    {
        t.blocker = e.what();
        if (t.scene)
        {
            DestroyWindow(t.scene);
            t.scene = nullptr;
        }
        t.image = nullptr;
        out.blocker = t.blocker;
    }
    return out;
}
void set_map_particle_efficiency(const MapParticleEfficiency &value)
{
    if (!std::isfinite(value.throttled_hz) || value.throttled_hz < .1f || value.throttled_hz > 60)
        throw Error("Particle throttle rate must be between 0.1 and 60 Hz");
    efficiency = value;
    if (state && state->scene)
        apply_efficiency(state->scene);
}
MapParticleEfficiency map_particle_efficiency()
{
    return efficiency;
}
MapParticleEfficiencyStatus map_particle_efficiency_status()
{
    MapParticleEfficiencyStatus out;
    if (state && state->scene)
    {
        auto s = scene_view_status(state->scene);
        out.live_previews = s.ready ? 1 : 0;
        out.sleeping = s.effect_sleeping ? 1 : 0;
        out.throttled = s.effect_throttled ? 1 : 0;
        out.evaluations = s.effect_evaluations;
        out.skipped_frames = s.effect_skipped_frames;
        out.clock_clamps = s.effect_clock_clamps;
    }
    return out;
}
void draw_map_particle_preview(ID3D11Device *device, std::string_view name)
{
    if (name.empty() || name.size() > 1024)
    {
        ImGui::TextDisabled("Choose an effect.");
        return;
    }
    // Another panel may already have queued the single canvas texture for this frame.
    static int canvas_frame = -1;
    if (canvas_frame == ImGui::GetFrameCount())
    {
        ImGui::TextWrapped("Particle preview is open in another panel.");
        return;
    }
    canvas_frame = ImGui::GetFrameCount();
    if (!state || state->device.Get() != device || state->name != name ||
        state->revision != map_assets_catalog_revision())
    {
        state = std::make_unique<Preview>();
        state->device = device;
        state->name = name;
        state->revision = map_assets_catalog_revision();
    }
    auto &s = *state;
    ImGui::PushID("map-particle-preview");
    struct Pop
    {
        ~Pop() { ImGui::PopID(); }
    } pop;
    ImGui::TextColored({.36f, .78f, .94f, 1}, "Particle preview");
    ImGui::BeginDisabled(!device);
    if (ImGui::Button(s.requested ? "Reload preview" : "Preview particle", {-1, 0}))
    {
        if (s.scene)
        {
            DestroyWindow(s.scene);
            s.scene = nullptr;
        }
        s.snapshot.reset();
        s.error.clear();
        s.requested = map_assets_request_particle(name);
        if (!s.requested)
        {
            auto status = map_assets_status(name, MapAssetKind::Particle);
            s.error = status.blocker.empty() ? "Particle preview queue is full or its provider is unavailable."
                                             : status.blocker;
        }
    }
    ImGui::EndDisabled();
    if (!s.requested)
    {
        if (!s.error.empty())
            ImGui::TextWrapped("%s", s.error.c_str());
        return;
    }
    try
    {
        if (!s.snapshot)
        {
            s.snapshot = map_assets_get_particle(name);
            if (!s.snapshot)
            {
                auto status = map_assets_status(name, MapAssetKind::Particle);
                ImGui::TextWrapped("%s", status.pending ? "Preparing effect and materials in the background..."
                                                        : status.blocker.c_str());
                return;
            }
        }
        if (!s.scene)
        {
            // Message-only ownership: no visible window, swapchain or extra GPU device.
            s.scene = create_offscreen_scene_view(HWND_MESSAGE, 0, device);
            if (!s.scene)
            {
                ImGui::TextWrapped("%s", scene_creation_error());
                return;
            }
            auto ready = set_scene_effect_prepared(s.scene, s.snapshot->program, s.snapshot, s.snapshot->materials,
                                                   s.snapshot->guid);
            if (!ready.ready)
                throw Error(ready.blocker);
            apply_efficiency(s.scene);
            set_scene_seed(s.scene, s.seed);
            set_scene_camera(s.scene, SceneCameraMode::orbit);
            set_scene_orientation_helpers(s.scene, false, false);
        }
        auto status = scene_view_status(s.scene);
        if (ImGui::Button(status.playing ? "Pause" : "Play"))
            set_scene_playing(s.scene, !status.playing);
        ImGui::SameLine();
        if (ImGui::Button("Restart"))
            restart_scene_view(s.scene);
        if (ImGui::Button("Reset camera"))
            reset_scene_camera(s.scene);
        auto settings = efficiency;
        bool settingsChanged = ImGui::Checkbox("Efficient particle preview", &settings.enabled);
        if (settings.enabled)
        {
            settingsChanged |= ImGui::Checkbox("Sleep hidden preview", &settings.sleep_hidden);
        }
        if (settingsChanged)
            set_map_particle_efficiency(settings);
        ImGui::SetNextItemWidth(-1);
        auto seed = s.seed;
        if (ImGui::InputScalar("Seed", ImGuiDataType_U32, &seed))
        {
            s.seed = seed;
            set_scene_seed(s.scene, seed);
            restart_scene_view(s.scene);
        }
        const float width = std::clamp(ImGui::GetContentRegionAvail().x, 1.f, 768.f),
                    height = std::min(384.f, std::max(1.f, width * .7f));
        const bool visible = ImGui::IsRectVisible({width, height});
        set_scene_effect_visibility(s.scene, visible ? SceneEffectVisibility::visible : SceneEffectVisibility::hidden);
        if (visible)
        {
            auto *image = render_scene_canvas(s.scene, unsigned(width), unsigned(height));
            ImGui::Image(reinterpret_cast<ImTextureID>(image), {width, height});
            const bool hovered = ImGui::IsItemHovered(),
                       roam = scene_view_status(s.scene).camera == SceneCameraMode::free_roam;
            // The free-roam drag is latched so a fast flick outside the image keeps looking.
            auto *storage = ImGui::GetStateStorage();
            const ImGuiID lookKey = ImGui::GetID("##particle-look");
            bool look = roam && storage->GetBool(lookKey);
            if (roam && hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
                look = true;
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Right))
                look = false;
            storage->SetBool(lookKey, look);
            if (hovered || look)
            {
                SceneCanvasInput input;
                input.wheel = ImGui::GetIO().MouseWheel;
                input.seconds = std::min(.1f, ImGui::GetIO().DeltaTime);
                if (look || (!roam && ImGui::IsMouseDragging(ImGuiMouseButton_Right)))
                {
                    const ImVec2 delta = look ? ::rsr::free_roam_look_delta() : ImGui::GetIO().MouseDelta;
                    input.look_x = delta.x;
                    input.look_y = delta.y;
                }
                scene_canvas_input(s.scene, input);
            }
        }
        else
            ImGui::Dummy({width, height});
        status = scene_view_status(s.scene);
        ImGui::TextWrapped("Time %.2f / %.2f s   %zu particles   %zu layers", status.time, status.window,
                           status.live_particles, status.material_layers);
        ImGui::TextWrapped("%s   %llu updates   %llu skipped",
                           status.effect_sleeping    ? "Sleeping"
                           : status.effect_throttled ? "Throttled"
                                                     : "Active",
                           static_cast<unsigned long long>(status.effect_evaluations),
                           static_cast<unsigned long long>(status.effect_skipped_frames));
        if (!status.blocker.empty())
            ImGui::TextWrapped("%s", status.blocker.c_str());
        if (ImGui::Button("Close particle preview", {-1, 0}))
        {
            DestroyWindow(s.scene);
            s.scene = nullptr;
            s.snapshot.reset();
            s.requested = false;
        }
    }
    catch (const std::exception &e)
    {
        s.error = e.what();
        if (s.scene)
        {
            DestroyWindow(s.scene);
            s.scene = nullptr;
        }
        s.snapshot.reset();
        s.requested = false;
        ImGui::TextWrapped("Preview unavailable: %s", s.error.c_str());
    }
}
}
