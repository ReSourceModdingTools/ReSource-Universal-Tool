// Original headless full-workspace renderer. Draws production UI; no mockup UI.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3d11_4.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <backends/imgui_impl_dx11.h>
#include "modules/ReBuild/map_editor_preview.hpp"
#include "formats/settings.hpp"
#include "engine/map_graphics_device.hpp"
#include "formats/map_editor.hpp"
#include "engine/map_asset_preview.hpp"
#include <chrono>
#include <thread>
#include "engine/scene_view.hpp"
#include "foundation/universal.hpp"
#include <cstring>
#include <limits>
#include <algorithm>
#include <cmath>
#include <vector>
#include "foundation/alloc_trace.hpp"
#include "modules/ReBuild/load_sampler.hpp"
#include "foundation/load_trace.hpp"
#include "modules/ReBuild/map_gpu_profile.hpp"
#include "modules/ReBuild/crash_trace.hpp"
#include "engine/texture_streaming.hpp"
#include "foundation/core.hpp"
#include <iostream>
#include <string>

namespace rsr
{
namespace
{
using Microsoft::WRL::ComPtr;
void preview_check(HRESULT result, const char *operation)
{
    if (FAILED(result))
        throw Error(std::string(operation) + " (HRESULT " + std::to_string(static_cast<unsigned long>(result)) + ")");
}

struct PreviewContext
{
    ImGuiContext *context{};
    bool backend{};
    ~PreviewContext()
    {
        // The CLI has its own global module state; never call from a live GUI.
        if (context)
        {
            ImGui::SetCurrentContext(context);
            universal_shutdown();
            if (backend)
                ImGui_ImplDX11_Shutdown();
            map_editor_set_font(nullptr);
            ImGui::DestroyContext(context);
        }
        universal_set_map_preview(false);
    }
};
}
unsigned map_editor_temporal_settle_frames();
void map_editor_bench_turn(double radians);
void map_editor_bench_fly(double units);
void map_editor_bench_event(const char *kind); // map_editor.cpp: benchmark edit (rebuild) or selection change
bool map_editor_bench_drag(const char *kinds); // map_editor.cpp: per-frame drag benchmark (RSR_PREVIEW_BENCH_DRAG); false when finished
void map_editor_bench_event_prepare(
    const char *kind);                   // map_editor.cpp: bench-only target search, run before the frame timer
// Bench event frames: count/4, count/2 and 3count/4, or with RSR_PREVIEW_BENCH_EVENT_EVERY=K every K frames from
// count/4 on (scripted edit sequences such as RSR_PREVIEW_BENCH_EVENT=edits).
static bool bench_event_frame(std::size_t frame, std::size_t count)
{
    static const std::size_t every = [] {
        const char *v = rsr::env_setting("RSR_PREVIEW_BENCH_EVENT_EVERY");
        return v ? std::size_t(std::strtoull(v, nullptr, 10)) : std::size_t{0};
    }();
    if (every)
        return frame >= count / 4 && (frame - count / 4) % every == 0;
    return frame == count / 4 || frame == count / 2 || frame == 3 * count / 4;
}
bool map_editor_loading_screen_active(); // map_editor.cpp: the full-viewport loading screen is still up (fading
                                         // included)
// map_editor.cpp: headless map-capture hooks (framing, toolbar shading mode, viewport rectangle, status line).
bool map_editor_capture_frame(std::string_view query, unsigned &framed, double bounds[6], std::string &error);
void map_editor_capture_camera(double out[5]);
bool map_editor_capture_shading(std::string_view mode, std::string &error);
bool map_editor_capture_viewport(float rect[4]);
void map_editor_capture_visibility(std::string_view prefixes, bool hide_triggers);
std::string map_editor_capture_status();
std::string map_editor_capture_probe();
bool map_editor_busy(); // map_editor.cpp: a background scene build is still running // map_editor.cpp: benchmark camera
                        // motion // map_editor.cpp: extra static frames for temporal AA convergence
void map_editor_bench_flying(); // map_editor.cpp: interactive fly state for the next frame (present benchmark)
namespace
{
// Nearest-rank percentile of a sorted sample: sorted[ceil(q*N)-1].
double bench_percentile(const std::vector<double> &sorted, double q)
{
    if (sorted.empty())
        return 0;
    const std::size_t n = sorted.size();
    const auto rank = std::size_t(std::ceil(q * double(n)));
    return sorted[std::min(n - 1, rank ? rank - 1 : 0)];
}
// Bench flight puts the viewport in interactive fly state each frame (marker regeneration and terrain-LOD rebuilds are
// suppressed exactly as when the user flies). RSR_PREVIEW_BENCH_FLY_LEGACY=1 restores the old eye-only motion.
bool bench_fly_legacy()
{
    static const bool legacy = [] {
        const char *v = rsr::env_setting("RSR_PREVIEW_BENCH_FLY_LEGACY");
        return v && *v == '1';
    }();
    return legacy;
}
LRESULT CALLBACK bench_window_proc(HWND window, UINT message, WPARAM w, LPARAM l)
{
    return DefWindowProcW(window, message, w, l);
}
// RSR_PREVIEW_BENCH_MODE=present: production-equivalent benchmark. Same frame as the GUI loop (texture-streaming tick,
// real DeltaTime, ImGui into a waitable FLIP_DISCARD swap chain, tearing Present when vsync is off), no CPU/GPU
// serialisation. Frame time = Present-to-Present interval. GPU span from non-blocking timestamps read back frames
// later. The window is never shown (RSR_PREVIEW_BENCH_WINDOW=offscreen: shown far outside the desktop, no activation).
// RSR_PREVIEW_BENCH_WARMUP (default 300 untimed frames), RSR_PREVIEW_BENCH_LATENCY (1..16, default 1),
// RSR_PREVIEW_BENCH_VSYNC=1, RSR_PREVIEW_BENCH_CSV=<file> (raw chronological samples).
void present_benchmark(ID3D11Device *device, ID3D11DeviceContext *context, unsigned width, unsigned height,
                       unsigned count)
{
    using Clock = std::chrono::steady_clock;
    const auto env_int = [](const char *name, int fallback) {
        const char *v = rsr::env_setting(name);
        return v && *v ? std::atoi(v) : fallback;
    };
    const auto ms = [](Clock::duration d) {
        return std::chrono::duration<double, std::milli>(d).count();
    };
    const unsigned warmup = unsigned(std::clamp(env_int("RSR_PREVIEW_BENCH_WARMUP", 300), 0, 100000));
    const UINT latency = UINT(std::clamp(env_int("RSR_PREVIEW_BENCH_LATENCY", 1), 1, 16));
    const bool vsync = env_int("RSR_PREVIEW_BENCH_VSYNC", 0) != 0;
    const bool offscreen = [] {
        const char *v = rsr::env_setting("RSR_PREVIEW_BENCH_WINDOW");
        return v && std::strcmp(v, "offscreen") == 0;
    }();
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = bench_window_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"RsrPresentBenchmark";
    RegisterClassExW(&wc);
    HWND window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"RUT present benchmark",
                                  WS_POPUP, offscreen ? -32000 : 0, offscreen ? -32000 : 0, int(width), int(height),
                                  nullptr, nullptr, wc.hInstance, nullptr);
    if (!window)
        throw Error("Cannot create the present benchmark window");
    struct WindowGuard
    {
        HWND window;
        ~WindowGuard() { DestroyWindow(window); }
    } window_guard{window};
    if (offscreen)
        ShowWindow(window, SW_SHOWNOACTIVATE);
    ComPtr<IDXGIDevice> dxgi;
    preview_check(device->QueryInterface(IID_PPV_ARGS(&dxgi)), "Read benchmark DXGI device");
    ComPtr<IDXGIAdapter> adapter;
    preview_check(dxgi->GetAdapter(&adapter), "Read benchmark adapter");
    ComPtr<IDXGIFactory2> factory;
    preview_check(adapter->GetParent(IID_PPV_ARGS(&factory)), "Read benchmark DXGI factory");
    BOOL tearing = FALSE;
    {
        ComPtr<IDXGIFactory5> f5;
        if (FAILED(factory.As(&f5)) ||
            FAILED(f5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof tearing)))
            tearing = FALSE;
    }
    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = width;
    sd.Height = height;
    sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    sd.Scaling = DXGI_SCALING_STRETCH;
    sd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT | (tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0);
    ComPtr<IDXGISwapChain1> swap;
    preview_check(factory->CreateSwapChainForHwnd(device, window, &sd, nullptr, nullptr, &swap),
                  "Create flip-model benchmark swap chain");
    factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);
    ComPtr<IDXGISwapChain2> swap2;
    preview_check(swap.As(&swap2), "Read waitable benchmark swap chain");
    preview_check(swap2->SetMaximumFrameLatency(latency), "Set benchmark frame latency");
    HANDLE ready = swap2->GetFrameLatencyWaitableObject();
    struct HandleGuard
    {
        HANDLE handle;
        ~HandleGuard()
        {
            if (handle)
                CloseHandle(handle);
        }
    } ready_guard{ready};
    ComPtr<ID3D11Texture2D> back;
    preview_check(swap->GetBuffer(0, IID_PPV_ARGS(&back)), "Read benchmark back buffer");
    ComPtr<ID3D11RenderTargetView> rtv;
    preview_check(device->CreateRenderTargetView(back.Get(), nullptr, &rtv), "Create benchmark back buffer view");
    const double turn = [] {
        const char *v = rsr::env_setting("RSR_PREVIEW_BENCH_TURN");
        return v ? std::atof(v) : 0.;
    }();
    const double fly = [] {
        const char *v = rsr::env_setting("RSR_PREVIEW_BENCH_FLY");
        return v ? std::atof(v) : 0.;
    }();
    const char *bench_event = rsr::env_setting("RSR_PREVIEW_BENCH_EVENT");
    // RSR_PREVIEW_BENCH_FLY_PHASE=N: fly N frames, then hold the camera still N frames, repeating, so the
    // camera-stop work (anything that waits for the view to settle) is measured too.
    const unsigned fly_phase = unsigned(std::clamp(env_int("RSR_PREVIEW_BENCH_FLY_PHASE", 0), 0, 100000));
    {
        char line[256];
        std::snprintf(line, sizeof line,
                      "bench-present: start (warm-up %u, frames %u, latency %u, tearing %d, vsync %d, window %s)",
                      warmup, count, unsigned(latency), int(tearing), int(vsync), offscreen ? "offscreen" : "hidden");
        rsr::load_trace(line);
    }
    rsr::map_profile::GpuFrameTimer gpu;
    gpu.init(device);
    std::vector<double> interval, cpu, present, wait, thread_cpu,
        process_cpu; /* CSV diagnostics: main-thread and whole-process CPU time per frame (wall time far above these =
                        preempted by other processes) */
    auto cpu_times = [] {
        ULONG64 t = 0, p = 0;
        QueryThreadCycleTime(GetCurrentThread(), &t);
        QueryProcessCycleTime(GetCurrentProcess(), &p);
        return std::pair<double, double>{double(t) / 1e6, double(p) / 1e6}; /* Mcycles (TSC) */
    };
    std::pair<double, double> previous_cpu{};
    interval.reserve(count);
    cpu.reserve(count);
    present.reserve(count);
    wait.reserve(count);
    unsigned occluded = 0, timeouts = 0;
    auto &io = ImGui::GetIO();
    Clock::time_point previous_entry{}, previous_start = Clock::now();
    for (unsigned i = 0; i < warmup + count; ++i)
    {
        const bool measuring = i >= warmup;
        const unsigned frame = measuring ? i - warmup : 0;
        const bool event_frame =
            measuring && bench_event && bench_event_frame(frame, count);
        if (measuring && frame == 0)
            rsr::map_profile::profiler().reset();
        /* Bench-only event target search: excluded from the interval like the serial bench excludes it. */
        double excluded = 0;
        if (event_frame)
        {
            const auto t = Clock::now();
            map_editor_bench_event_prepare(bench_event);
            excluded = ms(Clock::now() - t);
        }
        const auto wait_start = Clock::now();
        if (ready && WaitForSingleObjectEx(ready, 1000, FALSE) != WAIT_OBJECT_0)
            ++timeouts; /* non-alertable: an APC must not end the admission wait early */
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        const auto start = Clock::now();
        if (measuring)
        {
            if (turn != 0)
                map_editor_bench_turn(frame < count / 2 ? turn : -turn);
            if (fly != 0 && (!fly_phase || (frame / fly_phase) % 2 == 0))
            {
                if (!bench_fly_legacy())
                    map_editor_bench_flying();
                map_editor_bench_fly(fly);
                if (turn == 0)
                    map_editor_bench_turn(.0015);
            }
            if (event_frame)
                map_editor_bench_event(bench_event);
        }
        io.DeltaTime = float(std::clamp(ms(start - previous_start) / 1000., 1e-4, .1));
        previous_start = start;
        rsr::tex_stream::frame_tick();
        gpu.begin(context, measuring ? frame : ~0u); /* warm-up spans are labelled ~0 and ignored */
        ImGui_ImplDX11_NewFrame();
        ImGui::NewFrame();
        universal_map_menu();
        universal_navigation();
        const auto bounds = static_cast<ImGuiViewportP *>(ImGui::GetMainViewport())->GetBuildWorkRect();
        ImGui::SetNextWindowPos(bounds.Min);
        ImGui::SetNextWindowSize(bounds.GetSize());
        universal_draw({}, device);
        ImGui::Render();
        const float clear[] = {.118f, .133f, .157f, 1};
        auto *target = rtv.Get();
        rsr::map_profile::profiler().mark(context, "", "imgui");
        context->OMSetRenderTargets(1, &target, nullptr);
        context->ClearRenderTargetView(target, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        rsr::map_profile::profiler().close(context);
        gpu.end(context);
        const auto entry = Clock::now();
        const HRESULT hr = swap->Present(vsync ? 1 : 0, (!vsync && tearing) ? DXGI_PRESENT_ALLOW_TEARING : 0);
        const auto exit = Clock::now();
        if (hr == DXGI_STATUS_OCCLUDED)
            ++occluded;
        else
            preview_check(hr, "Present benchmark frame");
        if (measuring && previous_entry != Clock::time_point{})
        {
            interval.push_back(std::max(0., ms(entry - previous_entry) - excluded));
            cpu.push_back(ms(entry - start));
            {
                const auto now_cpu = cpu_times();
                thread_cpu.push_back(now_cpu.first - previous_cpu.first);
                process_cpu.push_back(now_cpu.second - previous_cpu.second);
            }
            present.push_back(ms(exit - entry));
            wait.push_back(ms(start - wait_start));
            if (interval.back() > 16.7)
                rsr::load_trace("bench-present: slow frame " + std::to_string(frame) + " " +
                                std::to_string(int(interval.back())) + " ms (cpu " + std::to_string(int(cpu.back())) +
                                ")");
            if (event_frame)
                rsr::load_trace("bench-present: event frame " + std::to_string(frame) + " " +
                                std::to_string(int(interval.back())) + " ms");
        }
        previous_entry = entry;
        previous_cpu = cpu_times();
    }
    gpu.finish(context);
    rsr::map_profile::profiler().flush_reports();
    if (const char *csv = rsr::env_setting("RSR_PREVIEW_BENCH_CSV"); csv && *csv)
    {
        if (FILE *out = std::fopen(csv, "w"))
        {
            std::fprintf(out,
                         "frame,interval_ms,cpu_ms,present_ms,wait_ms,gpu_span_ms,thread_mcycles,process_mcycles\n");
            std::vector<double> span(interval.size(), -1);
            for (const auto &[f, g] : gpu.samples)
                if (f < span.size())
                    span[f] = g;
            for (std::size_t k = 0; k < interval.size(); ++k)
                std::fprintf(out, "%zu,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f\n", k, interval[k], cpu[k], present[k],
                             wait[k], span[k], k < thread_cpu.size() ? thread_cpu[k] : -1.,
                             k < process_cpu.size() ? process_cpu[k] : -1.);
            std::fclose(out);
        }
    }
    std::vector<double> gpu_span;
    for (const auto &sample : gpu.samples)
        if (sample.first != ~0u)
            gpu_span.push_back(sample.second);
    const unsigned measured = unsigned(interval.size());
    for (auto *v : {&interval, &cpu, &present, &wait, &gpu_span})
        std::sort(v->begin(), v->end());
    const auto over = [&](double limit) {
        return unsigned(std::count_if(interval.begin(), interval.end(), [limit](double t) { return t > limit; }));
    };
    double sum = 0;
    for (double t : interval)
        sum += t;
    const std::size_t slow = std::max<std::size_t>(1, measured / 100);
    double slow_sum = 0;
    for (std::size_t k = 0; k < slow && k < interval.size(); ++k)
        slow_sum += interval[interval.size() - 1 - k];
    const auto P = bench_percentile;
    char line[768];
    std::snprintf(
        line, sizeof line,
        "bench-present: %u frames%s | p50 %.2f p95 %.2f p99 %.2f p99.9 %.2f max %.2f avg %.2f | >16.7ms %u >5ms %u | "
        "1%%-low %.0f fps | cpu p50 %.2f p99 %.2f | gpu span p50 %.2f p99 %.2f max %.2f (n %u dropped %u) | present "
        "p50 %.2f p99 %.2f | wait p50 %.2f p99 %.2f | latency %u tearing %d occluded %u timeouts %u",
        measured,
        fly != 0    ? " (fly)"
        : turn != 0 ? " (turn)"
                    : "",
        P(interval, .5), P(interval, .95), P(interval, .99), P(interval, .999), interval.empty() ? 0. : interval.back(),
        measured ? sum / measured : 0., over(16.7), over(5.0),
        slow_sum > 0 ? 1000. * double(std::min<std::size_t>(slow, measured)) / slow_sum : 0., P(cpu, .5), P(cpu, .99),
        P(gpu_span, .5), P(gpu_span, .99), gpu_span.empty() ? 0. : gpu_span.back(), unsigned(gpu_span.size()),
        gpu.dropped, P(present, .5), P(present, .99), P(wait, .5), P(wait, .99), unsigned(latency), int(tearing),
        occluded, timeouts);
    rsr::load_trace(line);
    std::fprintf(stderr, "%s\n", line);
    context->OMSetRenderTargets(0, nullptr, nullptr);
}
}
void render_map_editor_preview(const std::filesystem::path &output, unsigned width, unsigned height, bool demo_effects,
                               MapCaptureOptions *capture)
{
    rsr::crash_trace::install();
    if (ImGui::GetCurrentContext())
        throw Error("Map preview requires a fresh process without a live GUI context");
    // The only bound is the largest render target the D3D11 preview device can create.
    if (!width || !height || width > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION || height > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)
        throw Error("Map preview dimensions must be 1.." + std::to_string(D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION) +
                    " pixels per side");
    if (output.empty() || std::filesystem::exists(output))
        throw Error("Map preview requires a new output file");
    auto parent = output.parent_path();
    if (parent.empty())
        parent = ".";
    if (!std::filesystem::is_directory(parent))
        throw Error("Map preview parent directory does not exist");

    auto graphics = create_map_hardware_device(D3D11_CREATE_DEVICE_BGRA_SUPPORT);
    auto &device = graphics.device;
    auto &context = graphics.context;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> target;
    ComPtr<ID3D11RenderTargetView> view;
    preview_check(device->CreateTexture2D(&desc, nullptr, &target), "Create offscreen map preview target");
    preview_check(device->CreateRenderTargetView(target.Get(), nullptr, &view), "Create offscreen map preview view");

    PreviewContext ui;
    ui.context = ImGui::CreateContext();
    auto &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags = ImGuiConfigFlags_None;
    io.DisplaySize = {float(width), float(height)};
    io.DisplayFramebufferScale = {1, 1};
    io.DeltaTime = 1.f / 60;
    ImGui::StyleColorsDark();
    // The map's own production style scopes supply its palette and dimensions.
    // A standard Windows UI font for the exported text.
    wchar_t windows[MAX_PATH]{};
    auto length = GetWindowsDirectoryW(windows, MAX_PATH);
    ImFont *map_font = nullptr;
    if (length && length < MAX_PATH)
    {
        auto font = std::filesystem::path(windows) / L"Fonts/segoeui.ttf";
        if (std::filesystem::is_regular_file(font))
        {
            auto utf8 = font.u8string();
            std::string path(reinterpret_cast<const char *>(utf8.data()), utf8.size());
            ImFontConfig config;
            config.OversampleH = 2;
            config.OversampleV = 1;
            config.PixelSnapH = true;
            map_font = io.Fonts->AddFontFromFileTTF(path.c_str(), 20.f, &config);
        }
    }
    if (!map_font)
        map_font = io.Fonts->AddFontDefault();
    map_editor_set_font(map_font);
    if (!ImGui_ImplDX11_Init(device.Get(), context.Get()))
        throw Error("Cannot initialize headless ImGui D3D11 backend");
    ui.backend = true;
    universal_set_map_preview(true);
    universal_open_map_editor();
    if (capture && (capture->hide_triggers || !capture->hidden_prefixes.empty()))
        map_editor_capture_visibility(capture->hidden_prefixes, capture->hide_triggers);
    if (capture && !capture->shading.empty())
    {
        std::string error;
        if (!map_editor_capture_shading(capture->shading, error))
            throw Error(error);
    }

    // Tables and menu work rectangles settle after their initial appearance.
    // Each frame calls the same menu/navigation/workspace used by the app.
    // Six amortized capture faces plus layout/publication frames, all offscreen.
    const auto settle_budget =
        std::chrono::seconds(capture && capture->budget_seconds ? int(capture->budget_seconds) : [] {
            const char *v = rsr::env_setting("RSR_PREVIEW_SECONDS");
            int n = v ? std::atoi(v) : 0;
            return n > 30 && n <= 900 ? n : 30;
        }());
    auto deadline = std::chrono::steady_clock::now() + settle_budget;
    unsigned settled_frames = 0;
    bool pending_before = false;
    rsr::LoadSampler sampler;
    // RSR_PREVIEW_CAPTURE_EARLY_MS=N: capture the first frame after N ms even if loading is still in progress
    // (verifies the mid-load viewport, e.g. the background loading indicator).
    const auto capture_early = []() -> std::optional<std::chrono::milliseconds> {
        const char *v = rsr::env_setting("RSR_PREVIEW_CAPTURE_EARLY_MS");
        if (!v || std::atoi(v) <= 0)
            return std::nullopt;
        return std::chrono::milliseconds(std::atoi(v));
    }();
    const auto loop_start = std::chrono::steady_clock::now();
    unsigned load_over16 = 0, load_over33 = 0, load_frames = 0;
    long long load_max = 0;
    // Temporal AA accumulates over static frames: keep rendering until its history has converged.
    const unsigned settle_target = 9 + map_editor_temporal_settle_frames();
    for (unsigned frame = 0; settled_frames < settle_target; ++frame)
    {
        if ((!(capture && capture->budget_seconds) &&
             frame >= (rsr::env_setting("RSR_PREVIEW_SECONDS") ? 20000u : 2000u)) ||
            std::chrono::steady_clock::now() > deadline)
        {
            // Only texture streaming still upgrading: capture what is resident rather than failing.
            if (map::map_assets_pending() == 0 && !map_editor_busy() && !rsr::tex_stream::settled() &&
                !(capture && capture->strict))
            {
                rsr::load_trace("preview: texture streaming did not settle before the deadline");
                break;
            }
            throw Error("Offscreen asset preview did not settle within its frame/time budget (models pending " +
                        std::to_string(map::map_assets_pending()) + ", scene busy " +
                        std::to_string(int(map_editor_busy())) + ", textures settled " +
                        std::to_string(int(rsr::tex_stream::settled())) + ")");
        }
        ImGui_ImplDX11_NewFrame();
        ImGui::NewFrame();
        universal_map_menu();
        universal_navigation();
        const auto bounds = static_cast<ImGuiViewportP *>(ImGui::GetMainViewport())->GetBuildWorkRect();
        ImGui::SetNextWindowPos(bounds.Min);
        ImGui::SetNextWindowSize(bounds.GetSize());
        const auto trace_frame = std::chrono::steady_clock::now();
        universal_draw({}, device.Get());
        if (const auto ms =
                std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - trace_frame)
                    .count();
            true)
        {
            ++load_frames;
            load_over16 += ms > 16;
            load_over33 += ms > 33;
            load_max = std::max<long long>(load_max, ms);
            if (ms > 100)
                rsr::load_trace("preview: frame " + std::to_string(frame) + " took " + std::to_string(ms) + " ms");
        }
        ImGui::Render();
        if (!ImGui::GetDrawData() || ImGui::GetDrawData()->TotalVtxCount == 0)
            throw Error("Production map workspace emitted no draw data");
        const float clear[] = {.118f, .133f, .157f, 1};
        auto *rtv = view.Get();
        context->OMSetRenderTargets(1, &rtv, nullptr);
        context->ClearRenderTargetView(rtv, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        // Texture streaming upgrades also hold the capture (settled_frames counts consecutive quiet frames).
        const bool pending = map::map_assets_pending() != 0 || map_editor_busy() || !rsr::tex_stream::settled() ||
                             map_editor_loading_screen_active();
        {
            static int last_why = -1;
            const int why =
                (map::map_assets_pending() != 0) | (map_editor_busy() ? 2 : 0) | (!rsr::tex_stream::settled() ? 4 : 0);
            if (why != last_why)
            {
                last_why = why;
                rsr::load_trace("preview: pending assets=" + std::to_string(why & 1) +
                                " busy=" + std::to_string((why >> 1) & 1) + " texstream=" + std::to_string(why >> 2));
            }
        }
        if (capture_early && std::chrono::steady_clock::now() - loop_start >= *capture_early)
        {
            rsr::load_trace(std::string("preview: early capture") + (pending ? " (still loading)" : ""));
            break;
        }
        if (pending)
        {
            pending_before = true;
            settled_frames = 0;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        else
        {
            if (pending_before && demo_effects)
            {
                // Refresh reflections once after assets arrive. The capture itself
                // schedules more work, which must not rearm the same capture.
                map_editor_enable_demo_effects();
                demo_effects = false;
                settled_frames = 0;
            }
            ++settled_frames;
        }
        // Map switch checks: each settled map may open the next one in this process; it settles under a fresh
        // budget. Once the callback reports no further map it is dropped (later re-settles are view changes).
        if (capture && capture->map_settled && settled_frames >= settle_target)
        {
            if (capture->map_settled())
            {
                settled_frames = 0;
                pending_before = true;
                deadline = std::chrono::steady_clock::now() + settle_budget;
                continue;
            }
            capture->map_settled = nullptr;
        }
        // Map capture: frame once the loaded scene has fully settled (built bounds exist), then settle the new view.
        if (capture && capture->frame && settled_frames >= settle_target)
        {
            std::string error;
            if (!map_editor_capture_frame(capture->frame_query, capture->framed_objects, capture->bounds, error))
                throw Error(error);
            capture->frame = false;
            settled_frames = 0;
            pending_before = true;
        }
    }
    if (capture)
    {
        capture->textures_settled = rsr::tex_stream::settled();
        capture->status = map_editor_capture_status();
        capture->probe = map_editor_capture_probe();
        map_editor_capture_camera(capture->camera);
        capture->seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - loop_start).count();
    }
    float crop[4]{};
    const bool cropped = capture && capture->viewport_only && map_editor_capture_viewport(crop);

    rsr::load_trace("preview: settled (load frames " + std::to_string(load_frames) + " >16ms " +
                    std::to_string(load_over16) + " >33ms " + std::to_string(load_over33) + " max " +
                    std::to_string(load_max) + " ms)");
    {
        const auto ts = rsr::tex_stream::stats();
        char line[160];
        std::snprintf(line, sizeof line, "tex-stream: resident %.1f MiB of %.1f MiB, pending %u (%s)",
                      double(ts.resident_bytes) / 1048576.0, double(ts.full_bytes) / 1048576.0,
                      unsigned(ts.pending + ts.in_flight), "settle");
        rsr::load_trace(line);
    }
    // Optional steady-state benchmark (RSR_PREVIEW_BENCH_FRAMES=N): N more full frames, each synchronised with
    // the GPU through an event query so the logged time is the real CPU+GPU frame cost.
    // RSR_PREVIEW_BENCH_MODE=present: production-equivalent Present-to-Present benchmark (see present_benchmark);
    // the default serial mode below stays for diagnostics (frame = CPU + GPU completion, no Present).
    const bool present_mode = [] {
        const char *v = rsr::env_setting("RSR_PREVIEW_BENCH_MODE");
        return v && std::strcmp(v, "present") == 0;
    }();
    if (const char *bench = rsr::env_setting("RSR_PREVIEW_BENCH_FRAMES"); present_mode && bench && std::atoi(bench) > 0)
    {
        present_benchmark(device.Get(), context.Get(), width, height, unsigned(std::min(std::atoi(bench), 100000)));
        /* One more production frame into the offscreen target so the capture shows the final benchmark state. */
        ImGui_ImplDX11_NewFrame();
        ImGui::NewFrame();
        universal_map_menu();
        universal_navigation();
        const auto bounds = static_cast<ImGuiViewportP *>(ImGui::GetMainViewport())->GetBuildWorkRect();
        ImGui::SetNextWindowPos(bounds.Min);
        ImGui::SetNextWindowSize(bounds.GetSize());
        universal_draw({}, device.Get());
        ImGui::Render();
        const float clear[] = {.118f, .133f, .157f, 1};
        auto *rtv = view.Get();
        context->OMSetRenderTargets(1, &rtv, nullptr);
        context->ClearRenderTargetView(rtv, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    }
    if (const char *bench = rsr::env_setting("RSR_PREVIEW_BENCH_FRAMES");
        !present_mode && bench && std::atoi(bench) > 0)
    {
        // The drag bench spans scene rebuilds between its runs (many cheap frames on big maps).
        const unsigned count =
            unsigned(std::min(std::atoi(bench), rsr::env_setting("RSR_PREVIEW_BENCH_DRAG") ? 100000 : 2000));
        D3D11_QUERY_DESC qd{D3D11_QUERY_EVENT, 0};
        ComPtr<ID3D11Query> fence;
        preview_check(device->CreateQuery(&qd, &fence), "Create preview benchmark query");
        // Kernel-event fence wait: polling an event query lets the driver sleep on the 15.6 ms
        // Windows timer tick, which inflated every bench frame to ~15.6 ms.
        ComPtr<ID3D11Device5> sync_device;
        ComPtr<ID3D11DeviceContext4> sync_context;
        ComPtr<ID3D11Fence> sync_fence;
        UINT64 sync_value = 0;
        HANDLE sync_event = nullptr;
        if (SUCCEEDED(device.As(&sync_device)) && SUCCEEDED(context.As(&sync_context)) &&
            SUCCEEDED(sync_device->CreateFence(0, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(&sync_fence))))
        {
            sync_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (!sync_event)
                sync_fence.Reset();
        }
        std::vector<double> times;
        times.reserve(count);
        std::vector<double> cpu_part;
        cpu_part.reserve(count);
        rsr::map_profile::profiler().reset();
        const double turn = [] {
            const char *v = rsr::env_setting("RSR_PREVIEW_BENCH_TURN");
            return v ? std::atof(v) : 0.;
        }();
        const char *bench_event = rsr::env_setting("RSR_PREVIEW_BENCH_EVENT");
        // Fly-through (RSR_PREVIEW_BENCH_FLY=units per frame): moves forward with a gentle yaw so new regions load
        // mid-bench.
        const double fly = [] {
            const char *v = rsr::env_setting("RSR_PREVIEW_BENCH_FLY");
            return v ? std::atof(v) : 0.;
        }();
        // RSR_PREVIEW_BENCH_PIPELINE=1: each frame waits only for the previous frame's GPU work (one frame in flight,
        // like a presenting app), so frame time ~ max(CPU, GPU) instead of CPU + GPU tail. Default stays fully
        // serialised.
        const bool pipeline = [] {
            const char *v = rsr::env_setting("RSR_PREVIEW_BENCH_PIPELINE");
            return v && *v == '1';
        }();
        if (pipeline)
            rsr::load_trace("bench: pipelined (1 frame in flight)");
        for (unsigned frame = 0; frame < count; ++frame)
        {
            if (bench_event && bench_event_frame(frame, count))
                map_editor_bench_event_prepare(bench_event);
            const auto start = std::chrono::steady_clock::now();
            if (turn != 0)
                map_editor_bench_turn(frame < count / 2 ? turn : -turn);
            if (fly != 0)
            {
                if (!bench_fly_legacy())
                    map_editor_bench_flying();
                map_editor_bench_fly(fly);
                if (turn == 0)
                    map_editor_bench_turn(.0015);
            }
            if (bench_event && bench_event_frame(frame, count))
                map_editor_bench_event(bench_event);
            if (static const char *bench_drag = rsr::env_setting("RSR_PREVIEW_BENCH_DRAG");
                bench_drag && !map_editor_bench_drag(bench_drag))
                break;
            ImGui_ImplDX11_NewFrame();
            ImGui::NewFrame();
            universal_map_menu();
            universal_navigation();
            const auto bounds = static_cast<ImGuiViewportP *>(ImGui::GetMainViewport())->GetBuildWorkRect();
            ImGui::SetNextWindowPos(bounds.Min);
            ImGui::SetNextWindowSize(bounds.GetSize());
            universal_draw({}, device.Get());
            ImGui::Render();
            const float clear[] = {.118f, .133f, .157f, 1};
            auto *rtv = view.Get();
            rsr::map_profile::profiler().mark(context.Get(), "", "imgui");
            context->OMSetRenderTargets(1, &rtv, nullptr);
            context->ClearRenderTargetView(rtv, clear);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData()); /* close here: the fence wait and next frame preamble
                                                                    are GPU idle, not GPU work (was "wait+ui") */
            rsr::map_profile::profiler().close(context.Get());

            // Bounded GPU sync: 2 s waits re-checking device removal, 60 s overall (streaming stalls can take seconds);
            // a failed Signal/SetEventOnCompletion falls back to the query; device removal or timeout ends the bench.
            cpu_part.push_back(
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
            bool synced = false;
            const auto sync_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
            if (sync_fence)
            {
                ++sync_value;
                if (SUCCEEDED(sync_context->Signal(sync_fence.Get(), sync_value)) &&
                    SUCCEEDED(sync_fence->SetEventOnCompletion(pipeline && sync_value > 1 ? sync_value - 1 : sync_value,
                                                               sync_event)))
                {
                    context->Flush();
                    for (;;)
                    {
                        const DWORD w = WaitForSingleObject(sync_event, 2000);
                        if (w == WAIT_OBJECT_0)
                        {
                            synced = true;
                            break;
                        }
                        if (w != WAIT_TIMEOUT || FAILED(device->GetDeviceRemovedReason()) ||
                            std::chrono::steady_clock::now() > sync_deadline)
                            break;
                    }
                }
            }
            if (!synced && SUCCEEDED(device->GetDeviceRemovedReason()) &&
                std::chrono::steady_clock::now() < sync_deadline)
            {
                context->End(fence.Get());
                context->Flush();
                BOOL done = FALSE;
                for (;;)
                {
                    const HRESULT hr =
                        context->GetData(fence.Get(), &done, sizeof done, D3D11_ASYNC_GETDATA_DONOTFLUSH);
                    if (hr == S_OK && done)
                    {
                        synced = true;
                        break;
                    }
                    if (FAILED(hr) || std::chrono::steady_clock::now() > sync_deadline)
                        break;
                    std::this_thread::yield();
                }
            }
            if (!synced)
            {
                char why[160];
                std::snprintf(why, sizeof why, "bench: GPU sync failed at frame %u (device 0x%08lx); stopping", frame,
                              static_cast<unsigned long>(device->GetDeviceRemovedReason()));
                rsr::load_trace(why);
                std::fprintf(stderr, "%s\n", why);
                times.push_back(
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
                break;
            }
            times.push_back(
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
            if (times.back() > 16.7)
                rsr::load_trace("bench: slow frame " + std::to_string(frame) + " " + std::to_string(int(times.back())) +
                                " ms");
            if (bench_event && bench_event_frame(frame, count))
                rsr::load_trace("bench: event frame " + std::to_string(frame) + " " +
                                std::to_string(int(times.back())) + " ms");
        }
        rsr::map_profile::profiler().flush_reports();
        // Consistency metrics: jitter = mean |dt[i]-dt[i-1]| in frame order (taken before the sort), percentiles,
        // stddev.
        /* RSR_PREVIEW_BENCH_CSV in serial mode: frame,total_ms,cpu_ms (CPU submit part; total-cpu = GPU tail). */
        if (const char *csv = rsr::env_setting("RSR_PREVIEW_BENCH_CSV"); csv && *csv)
            if (FILE *out = std::fopen(csv, "w"))
            {
                std::fprintf(out, "frame,total_ms,cpu_ms\n");
                for (std::size_t k = 0; k < times.size(); ++k)
                    std::fprintf(out, "%zu,%.4f,%.4f\n", k, times[k], k < cpu_part.size() ? cpu_part[k] : -1.);
                std::fclose(out);
            }
        double jitter = 0;
        for (std::size_t i = 1; i < times.size(); ++i)
            jitter += std::abs(times[i] - times[i - 1]);
        if (times.size() > 1)
            jitter /= double(times.size() - 1);
        std::sort(times.begin(), times.end());
        double sum = 0;
        for (double t : times)
            sum += t;
        char line[512];
        const unsigned measured = unsigned(times.size());
        const auto over = [&](double ms) {
            return unsigned(std::count_if(times.begin(), times.end(), [ms](double t) { return t > ms; }));
        };
        const unsigned over16 = over(16), over33 = over(33), over167 = over(16.7);
        if (!measured)
            times.push_back(0);
        const auto pct = [&](double q) {
            return times[std::min(times.size() - 1, std::size_t(q * double(times.size() - 1) + .5))];
        };
        const double mean = measured ? sum / measured : 0.;
        double var = 0;
        for (double t : times)
            var += (t - mean) * (t - mean);
        const double sd = measured ? std::sqrt(var / measured) : 0.;
        std::snprintf(
            line, sizeof line,
            "bench: %u frames avg %.2f ms median %.2f ms min %.2f ms max %.2f ms >16ms %u >33ms %u%s | p50 %.2f p95 "
            "%.2f p99 %.2f p99.9 %.2f sd %.2f jitter %.2f >16.7ms %u >5ms %u (serial)",
            measured, mean, times[times.size() / 2], times.front(), times.back(), over16, over33,
            fly != 0 ? " (fly)" : "", pct(.5), pct(.95), pct(.99), pct(.999), sd, jitter, over167, over(5.0));
        rsr::load_trace(line);
        std::fprintf(stderr, "%s\n", line);
        if (sync_event)
            CloseHandle(sync_event);
    }
    desc.BindFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    preview_check(device->CreateTexture2D(&desc, nullptr, &staging), "Create map preview readback");
    context->CopyResource(staging.Get(), target.Get());
    D3D11_MAPPED_SUBRESOURCE memory{};
    preview_check(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &memory), "Read map preview pixels");
    SceneReadback image;
    image.width = width;
    image.height = height;
    try
    {
        image.rgba.resize(std::size_t(width) * height * 4);
        for (unsigned row = 0; row < height; ++row)
            std::memcpy(image.rgba.data() + std::size_t(row) * width * 4,
                        static_cast<const unsigned char *>(memory.pData) + std::size_t(row) * memory.RowPitch,
                        std::size_t(width) * 4);
    }
    catch (...)
    {
        context->Unmap(staging.Get(), 0);
        throw;
    }
    {
        const auto ts = rsr::tex_stream::stats();
        char line[224];
        std::snprintf(
            line, sizeof line,
            "tex-stream: resident %.1f MiB of %.1f MiB, pending %u, demoted %u, below-demand %u, vram %.0f/%.0f MiB "
            "(%s)",
            double(ts.resident_bytes) / 1048576.0, double(ts.full_bytes) / 1048576.0,
            unsigned(ts.pending + ts.in_flight), unsigned(ts.demoted), unsigned(ts.below),
            double(ts.vram_use) / 1048576.0, double(ts.vram_budget) / 1048576.0, "exit");
        rsr::load_trace(line);
    }
    context->Unmap(staging.Get(), 0);
    if (cropped)
    { /* the 3D viewport rectangle of the last frame, clamped to the target */
        const unsigned x0 = unsigned(std::clamp(crop[0], 0.f, float(width))),
                       y0 = unsigned(std::clamp(crop[1], 0.f, float(height)));
        const unsigned x1 = unsigned(std::clamp(crop[0] + crop[2], 0.f, float(width))),
                       y1 = unsigned(std::clamp(crop[1] + crop[3], 0.f, float(height)));
        if (x1 > x0 && y1 > y0)
        {
            SceneReadback view_image;
            view_image.width = x1 - x0;
            view_image.height = y1 - y0;
            view_image.rgba.resize(std::size_t(view_image.width) * view_image.height * 4);
            for (unsigned row = 0; row < view_image.height; ++row)
                std::memcpy(view_image.rgba.data() + std::size_t(row) * view_image.width * 4,
                            image.rgba.data() + (std::size_t(y0 + row) * width + x0) * 4,
                            std::size_t(view_image.width) * 4);
            image = std::move(view_image);
        }
    }
    save_preview_png(image, output);
}
}

namespace rsr
{
// Headless map screenshot for agents and scripts. Loads MAP with all of its normal content (the same
// map_editor_load_path as the GUI: sidecars, streamed models, texture streaming), waits until every async
// stream has finished, frames the view and writes the 3D viewport (or the whole workspace) to PNG.
int run_map_capture(const std::vector<std::string> &args)
{
    static constexpr const char *usage =
        "Usage: --map-capture MAP --out PNG [--camera X,Y,Z,PITCH,YAW | --frame-selection ID|CLASSNAME|TARGETNAME] "
        "[--size WxH] [--mode wire|solid|textured|lit] [--hide-triggers] [--hide PREFIX,...] [--full-ui] [--settle] "
        "[--timeout SECONDS]\n"
        "  MAP: .rmap, .map, .bsp or englishclient_<map>.bsp.pak000_dir.vpk. Default view frames the whole map.\n"
        "  --camera: eye position and Source-style angles in degrees (positive pitch looks down).\n"
        "  --frame-selection: selects and frames every entity whose id, classname or targetname matches.\n"
        "  --size: workspace size (default 1912x1020); the PNG is the 3D viewport crop unless --full-ui.\n"
        "  --hide-triggers, --hide: the editor's Hide triggers toggle and Hide classnames prefixes (also excluded from "
        "framing).\n"
        "  --settle: fail instead of capturing if texture streaming has not fully settled within the timeout.\n"
        "  --timeout: settle budget in seconds (default 600).";
    std::string map, out, camera_text;
    bool has_camera = false;
    unsigned width = 1912, height = 1020;
    MapCaptureOptions options;
    options.frame = true;
    options.budget_seconds = 600;
    const auto fail = [&](const std::string &message) -> int {
        std::cerr << "map-capture: " << message << "\n" << usage << "\n";
        return 2;
    };
    const auto number = [](const std::string &text, double &value) {
        if (text.empty())
            return false;
        std::size_t end{};
        try
        {
            value = std::stod(text, &end);
        }
        catch (...)
        {
            return false;
        }
        return end == text.size() && std::isfinite(value);
    };
    for (std::size_t i = 1; i < args.size(); ++i)
    {
        const auto &a = args[i];
        const auto value = [&]() -> const std::string * {
            return i + 1 < args.size() ? &args[++i] : nullptr;
        };
        if (a == "--out")
        {
            auto v = value();
            if (!v)
                return fail("--out requires a PNG path");
            out = *v;
        }
        else if (a == "--camera")
        {
            auto v = value();
            if (!v)
                return fail("--camera requires X,Y,Z,PITCH,YAW");
            camera_text = *v;
            has_camera = true;
        }
        else if (a == "--frame-selection")
        {
            auto v = value();
            if (!v || v->empty())
                return fail("--frame-selection requires an entity id, classname or targetname");
            options.frame_query = *v;
        }
        else if (a == "--size")
        {
            auto v = value();
            const auto x = v ? v->find_first_of("xX") : std::string::npos;
            double w{}, h{};
            if (x == std::string::npos || !number(v->substr(0, x), w) || !number(v->substr(x + 1), h) || w < 1 ||
                h < 1 || w != std::floor(w) || h != std::floor(h))
                return fail("--size requires WIDTHxHEIGHT");
            width = unsigned(w);
            height = unsigned(h);
        }
        else if (a == "--mode")
        {
            auto v = value();
            if (!v)
                return fail("--mode requires wire, solid, textured or lit");
            options.shading = *v;
        }
        else if (a == "--full-ui")
            options.viewport_only = false;
        else if (a == "--hide-triggers")
            options.hide_triggers = true;
        else if (a == "--hide")
        {
            auto v = value();
            if (!v || v->empty())
                return fail("--hide requires comma-separated classname prefixes");
            options.hidden_prefixes = *v;
        }
        else if (a == "--settle")
            options.strict = true;
        else if (a == "--timeout")
        {
            auto v = value();
            double t{};
            if (!v || !number(*v, t) || t < 1 || t != std::floor(t))
                return fail("--timeout requires whole seconds");
            options.budget_seconds = unsigned(std::min(t, double(std::numeric_limits<int>::max())));
        }
        else if (!a.starts_with("--") && map.empty())
            map = a;
        else
            return fail("unknown or repeated argument " + a);
    }
    if (map.empty() || out.empty())
        return fail("MAP and --out PNG are required");
    if (has_camera && !options.frame_query.empty())
        return fail("use --camera or --frame-selection, not both");
    map::Vec3 eye{}, target{};
    if (has_camera)
    {
        std::vector<double> v;
        std::size_t at = 0;
        for (;;)
        {
            const auto end = camera_text.find(',', at);
            double n{};
            if (!number(camera_text.substr(at, end == std::string::npos ? std::string::npos : end - at), n))
            {
                v.clear();
                break;
            }
            v.push_back(n);
            if (end == std::string::npos)
                break;
            at = end + 1;
        }
        if (v.size() != 5)
            return fail("--camera requires exactly 5 comma-separated numbers X,Y,Z,PITCH,YAW");
        const double pitch = -v[3] * .017453292519943295, yaw = v[4] * .017453292519943295;
        eye = {v[0], v[1], v[2]};
        target = {eye.x + std::cos(pitch) * std::cos(yaw), eye.y + std::cos(pitch) * std::sin(yaw),
                  eye.z + std::sin(pitch)};
        options.frame = false;
    }
    const auto output = path_utf8(out);
    std::error_code ec;
    if (std::filesystem::exists(output, ec))
    {
        if (!std::filesystem::is_regular_file(output, ec) || !std::filesystem::remove(output, ec))
            return fail("cannot replace existing output " + out);
    }
    // RSR_CAPTURE_FIRST_MAP="A;B;...": open these maps first, each after the previous one fully settled, then MAP
    // (map-switch hang and leak checks in one process). Every settle traces the memory state (RUT_LOADTIME_LOG).
    rsr::alloc_trace_start(); // before the first device creates resources
    std::vector<std::string> sequence;
    if (const char *first = rsr::env_setting("RSR_CAPTURE_FIRST_MAP"); first && *first)
        for (std::string_view rest = first; !rest.empty();)
        {
            const auto end = rest.find(';');
            if (auto item = rest.substr(0, end); !item.empty())
                sequence.emplace_back(item);
            rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
        }
    sequence.push_back(map);
    std::size_t opened = 0;
    std::string open_error;
    const auto open_next = [&]() -> bool {
        const auto &name = sequence[opened];
        rsr::load_trace("capture: opening map " + std::to_string(opened + 1) + "/" +
                        std::to_string(sequence.size()) + " " + name + "; " + map::map_assets_memory_report());
        if (!map_editor_load_path(path_utf8(name), open_error))
        {
            open_error = "cannot load " + name + ": " + open_error;
            return false;
        }
        // The GUI mounts the map's own asset providers (its .assets.json sidecar) through the app worker; a
        // headless capture has no app, so it mounts the same queued providers through the shared provider loader.
        // A map without providers unmounts the previous map's packages instead of inheriting them.
        if (const auto queued = universal_take_map_providers())
        {
            std::vector<std::filesystem::path> providers;
            for (const auto &path : *queued)
                providers.push_back(path_utf8(path));
            map::map_assets_set_packages(providers.empty() ? nullptr
                                                           : map::load_map_asset_provider_packages(providers));
        }
        ++opened;
        if (opened == sequence.size() && has_camera && !map_editor_set_camera(eye, target, open_error))
            return false;
        return true;
    };
    if (!open_next())
    {
        std::cerr << "map-capture: " << open_error << "\n";
        return opened ? 2 : 1;
    }
    const auto switch_start = std::chrono::steady_clock::now();
    options.map_settled = [&]() -> bool {
        rsr::load_trace("capture: map settled " + sequence[opened - 1] + " after " +
                        std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                                           std::chrono::steady_clock::now() - switch_start)
                                           .count()) +
                        " ms; " + map::map_assets_memory_report());
        // RUT_ALLOC_TRACE: live memory per call stack at every settle (compare a switch against a fresh load).
        rsr::alloc_trace_report("settled-" + std::to_string(opened) + "-" +
                                path_text(path_utf8(sequence[opened - 1]).stem()));
        if (opened == sequence.size())
            return false;
        if (!open_next())
            throw Error(open_error);
        return true;
    };
    render_map_editor_preview(output, width, height, false, &options);
    if (opened != sequence.size())
    {
        std::cerr << "map-capture: only " << opened << " of " << sequence.size()
                  << " maps opened (the render loop did not report a settled map)\n";
        return 2;
    }
    std::cout << "{\"captured\":true,\"output\":" << json_string(out)
              << ",\"framed_objects\":" << options.framed_objects
              << ",\"textures_settled\":" << (options.textures_settled ? "true" : "false") << ",\"camera\":\""
              << options.camera[0] << "," << options.camera[1] << "," << options.camera[2] << "," << options.camera[3]
              << "," << options.camera[4] << "\",\"bounds\":[" << options.bounds[0] << "," << options.bounds[1] << ","
              << options.bounds[2] << "," << options.bounds[3] << "," << options.bounds[4] << "," << options.bounds[5]
              << "],\"seconds\":" << options.seconds << ",\"status\":" << json_string(options.status)
              << ",\"centre\":" << (options.probe.empty() ? std::string("null") : options.probe) << "}\n";
    return 0;
}
}
