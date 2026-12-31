// Lists of effects show pictures: cards spread over every installed effect are asked for the way a list asks, frame by
// frame and 1 screen of cards after the other. A card must end with its picture or with the reason why there is none, never with a generic icon, and an
// effect the renderer can draw must have its picture.
#include "engine/effect_thumbnails.hpp"
#include "formats/asset_locator.hpp"
#include "formats/map_asset_isolation_pipeline.hpp"
#include <d3d11.h>
#include <dxgi1_4.h>
#include <imgui.h>
#include <psapi.h>
#include <wrl/client.h>
#include <chrono>
#include <iostream>
#include <thread>

namespace rsr::ui
{
int effect_pictures_self_test(std::size_t cards)
{
    using Microsoft::WRL::ComPtr;
    std::string why;
    const auto index = wait_installed_asset_index(&why);
    const auto all = index ? index->names_of_type("efct") : std::vector<std::string>{};
    if (all.empty())
    {
        std::cout << "{\"skipped\":true,\"suite\":\"effect-pictures\",\"reason\":" << json_string(why) << "}\n";
        return 0;
    }
    std::vector<std::string> shown;
    cards = std::clamp<std::size_t>(cards, 1, all.size());
    for (std::size_t i = 0; i < cards; ++i)
        shown.push_back(all[i * all.size() / cards]);

    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                 D3D11_SDK_VERSION, &device, nullptr, &context)))
        throw Error("Effect pictures test: no graphics device");
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIAdapter3> memory;
    if (SUCCEEDED(device.As(&dxgi)) && SUCCEEDED(dxgi->GetAdapter(&adapter)))
        (void)adapter.As(&memory);
    struct Session
    {
        ImGuiContext *imgui = ImGui::CreateContext();
        ~Session()
        {
            effect_pictures_shutdown();
            thumbnails_shutdown();
            ImGui::DestroyContext(imgui);
        }
    } session;
    auto &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {1600, 900};
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    thumbnails_attach(device.Get(), context.Get());

    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    const auto since = [&] { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); };
    constexpr std::size_t kScreen = 60; // cards
    struct Seen
    {
        bool picture = false;
        std::string reason;
    };
    std::vector<Seen> seen(shown.size());
    double first = 0, screen = 0, longest_frame = 0;
    std::uint64_t vram = 0;
    for (std::size_t from = 0; from < shown.size();)
    {
        ImGui::NewFrame();
        bool waiting = false;
        const auto to = std::min(shown.size(), from + kScreen);
        const auto frame = since();
        for (std::size_t i = from; i < to; ++i)
        {
            const auto picture = effect_picture(shown[i], 160);
            ThumbCard card;
            apply_effect_picture(card, picture);
            seen[i] = {card.has_texture, card.reason ? card.reason : ""};
            waiting = waiting || picture.pending;
            if (!first && card.has_texture)
                first = since();
        }
        longest_frame = std::max(longest_frame, since() - frame);
        DXGI_QUERY_VIDEO_MEMORY_INFO info{};
        if (memory && SUCCEEDED(memory->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)))
            vram = std::max(vram, info.CurrentUsage);
        ImGui::EndFrame();
        if (!waiting)
        {
            from = to;
            if (!screen)
                screen = since();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
    const double every = since();
    PROCESS_MEMORY_COUNTERS used{sizeof used};
    GetProcessMemoryInfo(GetCurrentProcess(), &used, sizeof used);

    std::size_t drawn = 0, failed = 0;
    std::vector<std::string> spelled = shown;
    index->each_holder(shown, [&](std::size_t n, const fs::path &, std::string_view asset, std::string_view type) {
        if (type == "efct" && spelled[n] == shown[n])
            spelled[n] = asset;
    });
    std::unique_ptr<EffectStillRenderer> renderer;
    for (std::size_t i = 0; i < shown.size(); ++i)
    {
        if (seen[i].picture)
        {
            ++drawn;
            continue;
        }
        std::string fault;
        if (seen[i].reason.empty())
            fault = "shows a generic icon";
        else
        {
            if (!renderer)
                renderer = std::make_unique<EffectStillRenderer>();
            const auto packages = map::complete_effect_providers(std::span(&spelled[i], 1), {});
            if (renderer->draw(spelled[i], packages).kind == EffectPictureKind::Drawn)
                fault = std::string("can be drawn but its card says: ") + seen[i].reason;
        }
        if (!fault.empty())
        {
            ++failed;
            std::cout << "FAIL effect pictures: " << spelled[i] << ' ' << fault << '\n';
        }
    }
    if (!drawn)
    {
        ++failed;
        std::cout << "FAIL effect pictures: not 1 of " << shown.size() << " effects has a picture\n";
    }
    std::cout << "{\"passed\":" << (failed ? "false" : "true") << ",\"suite\":\"effect-pictures\",\"installed\":"
              << all.size() << ",\"cards\":" << shown.size() << ",\"drawn\":" << drawn << ",\"first_ms\":" << int(first)
              << ",\"screen_ms\":" << int(screen) << ",\"all_ms\":" << int(every) << ",\"longest_ui_ms\":" << longest_frame
              << ",\"peak_mb\":" << (used.PeakWorkingSetSize >> 20) << ",\"commit_mb\":" << (used.PeakPagefileUsage >> 20)
              << ",\"vram_mb\":" << (vram >> 20) << "}\n";
    return failed ? 1 : 0;
}
}
