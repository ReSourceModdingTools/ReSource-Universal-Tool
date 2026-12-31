// Original asynchronous compiler-lightmap inspector; no scene effect substitute.
#include "modules/ReBuild/map_baked_preview_ui.hpp"
#include "modules/ReBuild/map_panel_ui.hpp"
#include "foundation/dialogs.hpp"
#include "foundation/core.hpp"
#include "imgui.h"
#include "modules/ReBuild/map_number_fields.hpp"
#include "misc/cpp/imgui_stdlib.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <thread>
namespace rsr::map
{
namespace
{
using Microsoft::WRL::ComPtr;
struct PreviewJob
{
    std::atomic_bool cancel{}, done{};
    BakedLightingPreview result;
    std::string error;
    bool success{};
};
struct Id
{
    Id() { ImGui::PushID("baked-lighting-preview"); }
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
void check(HRESULT value, const char *why)
{
    if (FAILED(value))
        throw std::runtime_error(why);
}
}
struct MapBakedPreviewPanelState::Impl
{
    std::string path, status;
    BakedLightingPreview preview;
    std::shared_ptr<PreviewJob> job;
    std::thread worker;
    int page{};
    float exposure{};
    bool tonemap{true}, charts{}, dirty{};
    ID3D11Device *device{};
    ComPtr<ID3D11ShaderResourceView> image;
    ~Impl()
    {
        if (job)
            job->cancel.store(true, std::memory_order_relaxed);
        if (worker.joinable())
            worker.join();
    }
    void poll()
    {
        if (!job || !job->done.load(std::memory_order_acquire))
            return;
        if (worker.joinable())
            worker.join();
        if (job->success && !job->cancel.load(std::memory_order_relaxed))
        {
            preview = std::move(job->result);
            page = 0;
            for (std::size_t p = 0; p < preview.pages.size(); ++p)
                if (preview.pages[p].baked_surface)
                {
                    page = int(p);
                    break;
                }
            dirty = true;
            image.Reset();
            status = "";
        }
        else
            status = job->cancel.load(std::memory_order_relaxed) ? "Cancelled. The lightmaps loaded before stay."
                                                                 : "The lightmaps cannot be shown: " + job->error;
        job.reset();
    }
    void load()
    {
        if (job)
            return;
        const auto source = path_utf8(path);
        auto next = std::make_shared<PreviewJob>();
        worker = std::thread([next, source] {
            try
            {
                BakedPreviewOptions options;
                options.cancel = &next->cancel;
                next->success = load_baked_lighting_preview(source, next->result, next->error, options);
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
        status = "Reading the lightmaps...";
    }
    void upload(ID3D11Device *requested)
    {
        if (device != requested)
        {
            device = requested;
            image.Reset();
            dirty = true;
        }
        if (!device || !dirty || preview.pages.empty())
            return;
        std::vector<std::uint8_t> rgba;
        std::string error;
        if (!make_baked_preview_rgba(preview, std::size_t(page), exposure, tonemap, rgba, error))
        {
            status = error;
            dirty = false;
            return;
        }
        const auto &selected = preview.pages.at(std::size_t(page));
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = selected.width;
        desc.Height = selected.height;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA data{rgba.data(), UINT(selected.width) * 4, 0};
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11ShaderResourceView> staged;
        check(device->CreateTexture2D(&desc, &data, &texture), "The graphics card could not take the lightmap");
        check(device->CreateShaderResourceView(texture.Get(), nullptr, &staged),
              "The graphics card could not show the lightmap");
        image = std::move(staged);
        dirty = false;
    }
};
MapBakedPreviewPanelState::MapBakedPreviewPanelState() : impl(std::make_unique<Impl>()) {}
MapBakedPreviewPanelState::~MapBakedPreviewPanelState() = default;
MapBakedPreviewPanelState::MapBakedPreviewPanelState(MapBakedPreviewPanelState &&) noexcept = default;
MapBakedPreviewPanelState &MapBakedPreviewPanelState::operator=(MapBakedPreviewPanelState &&) noexcept = default;
void set_map_baked_preview_path(MapBakedPreviewPanelState &state, const std::filesystem::path &path)
{
    if (!state.impl)
        state.impl = std::make_unique<MapBakedPreviewPanelState::Impl>();
    state.impl->path = path_text(path);
}
void draw_map_baked_preview_panel(ID3D11Device *device, MapBakedPreviewPanelState &state)
{
    if (!state.impl)
        state.impl = std::make_unique<MapBakedPreviewPanelState::Impl>();
    auto &s = *state.impl;
    Id id;
    panel_ui::Accent accent(panel_ui::build);
    s.poll();
    ImGui::SeparatorText("Lightmaps");
    bool start = false;
    ImGui::BeginDisabled(bool(s.job));
    ImGui::TextUnformatted("BSP file");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputText("##baked-source", &s.path);
    if (ImGui::Button("Choose a BSP...", {-1, 0}))
    {
        const auto path = browse();
        if (!path.empty())
        {
            s.path = path_text(path);
            start = true;
        }
    }
    ImGui::BeginDisabled(s.path.empty());
    start |= ImGui::Button("Load", {-1, 0});
    ImGui::EndDisabled();
    if (s.path.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Choose a BSP first");
    ImGui::EndDisabled();
    if (start)
    {
        try
        {
            s.load();
        }
        catch (const std::exception &e)
        {
            s.status = e.what();
        }
    }
    if (s.job)
    {
        if (ImGui::Button("Cancel", {-1, 0}))
        {
            s.job->cancel.store(true, std::memory_order_relaxed);
            s.status = "Cancelling...";
        }
    }
    if (!s.status.empty())
        ImGui::TextWrapped("%s", s.status.c_str());
    if (s.preview.pages.empty())
        return;
    ImGui::Separator();
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##baked-page", ("Page " + std::to_string(s.page + 1)).c_str()))
    {
        for (std::size_t p = 0; p < s.preview.pages.size(); ++p)
        {
            const auto &page = s.preview.pages[p];
            const auto label = "Page " + std::to_string(p + 1) + ", " + std::to_string(page.width) + "x" +
                               std::to_string(page.height) +
                               (page.baked_surface ? ", brushes and terrain" : ", decals and overlays");
            if (ImGui::Selectable(label.c_str(), s.page == int(p)))
            {
                s.page = int(p);
                s.dirty = true;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::TextUnformatted("Brightness (stops)");
    ImGui::SetNextItemWidth(-1);
    if (ImGui::SliderFloat("##baked-exposure", &s.exposure, -8, 8, "%+.2f"))
        s.dirty = true;
    if (ImGui::Checkbox("Tone map", &s.tonemap))
        s.dirty = true;
    ImGui::Checkbox("Show UVs", &s.charts);
    try
    {
        s.upload(device);
    }
    catch (const std::exception &e)
    {
        s.status = e.what();
        s.dirty = false;
    }
    if (s.image)
    {
        const auto &page = s.preview.pages.at(std::size_t(s.page));
        const float width = std::max(1.f, ImGui::GetContentRegionAvail().x);
        const ImVec2 origin = ImGui::GetCursorScreenPos(), size{width, width * page.height / page.width};
        ImGui::Image((ImTextureID)(intptr_t)s.image.Get(), size);
        if (s.charts)
        {
            auto *draw = ImGui::GetWindowDrawList();
            draw->PushClipRect(origin, {origin.x + size.x, origin.y + size.y}, true);
            std::size_t count = 0;
            for (const auto &chart : s.preview.charts)
                if (chart.page == s.page)
                {
                    if (count++ >= 8192)
                        break;
                    ImVec2 p[3];
                    for (unsigned j = 0; j < 3; ++j)
                        p[j] = {origin.x + chart.uv[j][0] * size.x, origin.y + chart.uv[j][1] * size.y};
                    draw->AddTriangle(p[0], p[1], p[2], IM_COL32(75, 220, 255, 190));
                }
            draw->PopClipRect();
            if (count > 8192)
                ImGui::TextWrapped("The first 8192 triangles of this page are outlined.");
        }
    }
    else if (!device)
        ImGui::TextWrapped("This needs a graphics card with Direct3D 11.");
}
}
