// Original asynchronous read-only compiled-world mode. Never replaces source map.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "modules/ReBuild/map_baked_scene_ui.hpp"
#include "engine/map_asset_preview.hpp"
#include "modules/ReBuild/map_panel_ui.hpp"
#include "imgui.h"
#include "modules/ReBuild/map_number_fields.hpp"
#include "engine/preview_canvas_input.hpp"
#include "misc/cpp/imgui_stdlib.h"
#include "foundation/dialogs.hpp"
#include "foundation/keybindings.hpp"
#include <windows.h>
#include <commdlg.h>
#include <algorithm>
#include <cmath>
#include <thread>
namespace rsr::map
{
namespace
{
struct Job
{
    std::atomic_bool cancel{}, done{};
    std::shared_ptr<BakedSceneSnapshot> scene;
    std::string error;
};
struct Id
{
    Id() { ImGui::PushID("baked-scene-preview"); }
    ~Id() { ImGui::PopID(); }
};
std::filesystem::path browse()
{
    wchar_t path[32768]{};
    OPENFILENAMEW dialog{sizeof(dialog)};
    dialog.lpstrFile = path;
    dialog.nMaxFile = 32768;
    dialog.lpstrFilter = L"Compiled baked Apex BSP (*.bsp)\0*.bsp\0\0";
    dialog.lpstrDefExt = L"bsp";
    dialog.Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST;
    return rsr::dialogs::open_file(&dialog) ? std::filesystem::path(path) : std::filesystem::path{};
}
}
struct MapBakedScenePanelState::Impl
{
    std::string path, status;
    std::shared_ptr<Job> job;
    std::thread worker;
    std::shared_ptr<const BakedSceneSnapshot> scene, pending;
    std::unique_ptr<MapBakedSceneCanvas> canvas;
    ID3D11Device *device{};
    bool active{}, flying{};
    float exposure{}, speed{320};
    bool tonemap{true}, irradiance{};
    Vec3 eye{};
    double yaw{}, pitch{};
    ~Impl()
    {
        if (job)
            job->cancel = true;
        if (worker.joinable())
            worker.join();
    }
    Vec3 forward() const { return {std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), std::sin(pitch)}; }
    Vec3 right() const { return {std::sin(yaw), -std::cos(yaw), 0}; }
    void frame()
    {
        if (!scene)
            return;
        const auto center = (scene->bounds.minimum + scene->bounds.maximum) * .5;
        const auto radius = std::max(32., length(scene->bounds.maximum - scene->bounds.minimum) * .5);
        eye = center + normalized(Vec3{1, -1, .7}) * std::min(radius * 2.7 + 32, 100000.);
        const auto direction = normalized(center - eye);
        yaw = std::atan2(direction.y, direction.x);
        pitch = std::asin(std::clamp(direction.z, -1., 1.));
        speed = float(std::clamp(radius, 32., 8192.));
    }
    void poll()
    {
        if (!job || !job->done.load(std::memory_order_acquire))
            return;
        if (worker.joinable())
            worker.join();
        if (job->scene && !job->cancel.load())
        {
            pending = std::move(job->scene);
            status = "Read. Sending it to the graphics card...";
        }
        else
            status = job->cancel.load() ? "Cancelled. The map loaded before stays."
                                        : "This compiled map cannot be shown: " + job->error;
        job.reset();
    }
    void load()
    {
        if (job)
            return;
        const auto source = path_utf8(path);
        auto next = std::make_shared<Job>();
        worker = std::thread([next, source] {
            try
            {
                auto scene = std::make_shared<BakedSceneSnapshot>();
                BakedPreviewOptions options;
                options.cancel = &next->cancel;
                if (load_baked_scene(source, *scene, next->error, options))
                    next->scene = std::move(scene);
            }
            catch (const std::exception &e)
            {
                next->error = e.what();
            }
            catch (...)
            {
                next->error = "the file could not be read";
            }
            next->done.store(true, std::memory_order_release);
        });
        job = std::move(next);
        status = "Reading the compiled map...";
    }
    void prepare(ID3D11Device *requested)
    {
        poll();
        if (!requested)
            return;
        if (device != requested)
        {
            device = requested;
            canvas.reset();
            if (scene)
                pending = scene;
        }
        if (!pending)
            return;
        try
        {
            if (!canvas)
                canvas = std::make_unique<MapBakedSceneCanvas>(requested);
            canvas->set_scene(pending);
            scene = std::move(pending);
            frame();
            status = "Ready. Turn on Show compiled map to see its baked lighting in the 3D view.";
        }
        catch (const std::exception &e)
        {
            pending.reset();
            status = "The graphics card could not take the map, the one loaded before stays: " + std::string(e.what());
        }
    }
};
MapBakedScenePanelState::MapBakedScenePanelState() : impl(std::make_unique<Impl>()) {}
MapBakedScenePanelState::~MapBakedScenePanelState() = default;
MapBakedScenePanelState::MapBakedScenePanelState(MapBakedScenePanelState &&) noexcept = default;
MapBakedScenePanelState &MapBakedScenePanelState::operator=(MapBakedScenePanelState &&) noexcept = default;
void set_map_baked_scene_path(MapBakedScenePanelState &s, const std::filesystem::path &path)
{
    if (!s.impl)
        s.impl = std::make_unique<MapBakedScenePanelState::Impl>();
    s.impl->path = path_text(path);
}
void draw_map_baked_scene_panel(ID3D11Device *device, MapBakedScenePanelState &state, bool can_activate)
{
    if (!state.impl)
        state.impl = std::make_unique<MapBakedScenePanelState::Impl>();
    auto &s = *state.impl;
    Id id;
    s.prepare(device);
    ImGui::SeparatorText("Compiled map");
    bool load = false;
    ImGui::BeginDisabled(bool(s.job));
    ImGui::TextUnformatted("BSP file");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputText("##baked-scene-source", &s.path);
    if (ImGui::Button("Choose a BSP...", {-1, 0}))
    {
        const auto path = browse();
        if (!path.empty())
        {
            s.path = path_text(path);
            load = true;
        }
    }
    ImGui::BeginDisabled(s.path.empty());
    load |= ImGui::Button("Load", {-1, 0});
    ImGui::EndDisabled();
    if (s.path.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Choose a BSP first");
    ImGui::EndDisabled();
    if (load)
        try
        {
            s.load();
        }
        catch (const std::exception &e)
        {
            s.status = e.what();
        }
    if (s.job && ImGui::Button("Cancel", {-1, 0}))
        s.job->cancel = true;
    if (!s.status.empty())
        ImGui::TextWrapped("%s", s.status.c_str());
    if (!s.scene)
        return;
    ImGui::BeginDisabled(!s.canvas || !can_activate);
    if (ImGui::Checkbox("Show compiled map", &s.active))
        s.flying = false;
    ImGui::EndDisabled();
    if (!can_activate)
        ImGui::TextWrapped("Finish what you are drawing or moving first");
    ImGui::TextUnformatted("Brightness (stops)");
    ImGui::SetNextItemWidth(-1);
    ImGui::SliderFloat("##compiled-exposure", &s.exposure, -8, 8, "%+.2f");
    ImGui::Checkbox("Tone map", &s.tonemap);
    ImGui::Checkbox("Lighting only", &s.irradiance);
    if (ImGui::Button("Frame the compiled map", {-1, 0}))
        s.frame();
}
bool draw_map_baked_scene_viewport(ID3D11Device *device, MapBakedScenePanelState &state, float width, float height)
{
    if (!state.impl || !state.impl->active)
        return false;
    auto &s = *state.impl;
    s.prepare(device);
    if (!s.canvas || !s.scene)
    {
        s.active = false;
        return false;
    }
    Id id;
    const auto origin = ImGui::GetCursorScreenPos();
    auto &io = ImGui::GetIO();
    try
    {
        width = std::clamp(width, 1.f, 4096.f);
        height = std::clamp(height, 1.f, 4096.f);
        if (double(width) * height > 8388608)
        {
            const auto scale = float(std::sqrt(8388608. / (double(width) * height)));
            width *= scale;
            height *= scale;
        }
        BakedSceneView view;
        view.eye = s.eye;
        view.right = s.right();
        view.forward = s.forward();
        view.up = cross(view.right, view.forward);
        view.exposure = s.exposure;
        view.tonemap = s.tonemap;
        view.irradiance_only = s.irradiance;
        auto *image = s.canvas->render(unsigned(width), unsigned(height), view);
        ImGui::Image((ImTextureID)(intptr_t)image, {width, height});
        const bool hovered = ImGui::IsItemHovered();
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
            s.flying = true;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Right))
            s.flying = false;
        if (s.flying)
        {
            ImGui::SetMouseCursor(ImGuiMouseCursor_None);
            const ImVec2 look = ::rsr::free_roam_look_delta();
            s.yaw -= look.x * .004;
            s.pitch = std::clamp(s.pitch - look.y * .004, -1.55, 1.55);
            const auto step = s.speed * std::min(io.DeltaTime, .1f) * (rsr::keys::held("camera.boost") ? 4 : 1);
            auto pressed = [](const char *id) {
                return rsr::keys::down(id) ? 1. : 0.;
            };
            s.eye = s.eye + s.forward() * ((pressed("camera.forward") - pressed("camera.backward")) * step) +
                    s.right() * ((pressed("camera.right") - pressed("camera.left")) * step) +
                    Vec3{0, 0, (pressed("camera.up") - pressed("camera.down")) * step};
        }
        if (hovered && !s.flying && rsr::keys::pressed("rebuild.baked.frame", true))
            s.frame();
        if (hovered && ImGui::IsKeyPressed(ImGuiKey_Escape))
        {
            s.active = false;
            s.flying = false;
        }
        auto *draw = ImGui::GetWindowDrawList();
        draw->PushClipRect(origin, {origin.x + width, origin.y + height}, true);
        const char *what = "Compiled map with its baked lighting. It cannot be edited here.";
        const char *keys = "Right mouse and WASD to fly, Q and E for up and down, F to frame, Esc to go back to your map.";
        const float wrap = std::max(1.f, width - 24), line = ImGui::GetTextLineHeight();
        const int first = int(rsr::ui::wrap_lines(what, wrap).size()), second = int(rsr::ui::wrap_lines(keys, wrap).size());
        draw->AddRectFilled({origin.x + 6, origin.y + 6}, {origin.x + width - 6, origin.y + 16 + line * (first + second)},
                            IM_COL32(17, 25, 32, 220));
        rsr::ui::text_fit_lines(draw, {origin.x + 12, origin.y + 10}, wrap, first, IM_COL32(127, 225, 199, 255), what);
        rsr::ui::text_fit_lines(draw, {origin.x + 12, origin.y + 12 + line * first}, wrap, second,
                                IM_COL32(208, 220, 229, 255), keys);
        draw->PopClipRect();
    }
    catch (const std::exception &e)
    {
        s.status = e.what();
        ImGui::TextWrapped("The compiled map cannot be shown: %s", s.status.c_str());
        if (ImGui::Button("Back to your map"))
        {
            s.active = false;
            s.flying = false;
        }
    }
    return true;
}
}
