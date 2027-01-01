// RSGD shared D3D11 overlay and capture scheduling, SDK / Northstar startup.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi.h>
#include <wrl/client.h>
#include <tlhelp32.h>
#include <detours.h>
#include <filesystem>
#include <fstream>
#include <atomic>
#include <mutex>
#include <algorithm>
#include <rapidjson/document.h>
#include <imgui/imgui.h>
#include <imgui/backends/imgui_impl_dx11.h>
#include <imgui/backends/imgui_impl_win32.h>
#include "rsgd_capture.hpp"
#include "rsgd_screens.hpp"
#include "rsgd_compare.hpp"
#include "engine_profile.hpp"
#include "../../foundation/plugin_output.hpp"
#include "../../foundation/runtime_diagnostics/sources/RSCPUD/rscpud_panel.hpp"
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);
namespace
{
thread_local bool internal = false;
std::atomic<bool> started{}, armed{}, cancelled{}, visible{};
ID3D11DeviceContext *ctx{};
ComPtr<ID3D11Device> device;
ComPtr<IDXGISwapChain> swap;
HWND win{};
WNDPROC oldWnd{};
ImGuiContext *gui{};
HMODULE self{}, cpu{};
std::recursive_mutex uiMutex;
fs::path output, latest;
std::string status = "Starting";
bool active = false, sampling = false;
// Never destroyed: its threads end with the game.
auto &screens = *new rsgd_screens::Series;
int screenCount = 1, screenInterval = 250;
bool screenSheet = true;
std::atomic<bool> screensArmed{};
unsigned sampled = 0;
uint64_t frame = 0;
ULONGLONG nextSample = 0;
int frameCount = 3, cadence = 0, delayMs = 250, payloadMiB = 384, eventLimit = 16384;
LARGE_INTEGER frequency{}, last{};
float frameMs = 0;
using LayoutFn = HRESULT(STDMETHODCALLTYPE *)(ID3D11Device *, const D3D11_INPUT_ELEMENT_DESC *, UINT, const void *,
                                              SIZE_T, ID3D11InputLayout **);
LayoutFn originalLayout{};
using ResolveFn = void(STDMETHODCALLTYPE *)(ID3D11DeviceContext *, ID3D11Resource *, UINT, ID3D11Resource *, UINT,
                                            DXGI_FORMAT);
ResolveFn originalResolve{};
using PresentFn = HRESULT(STDMETHODCALLTYPE *)(IDXGISwapChain *, UINT, UINT);
PresentFn originalPresent{};
using DIF = void(STDMETHODCALLTYPE *)(ID3D11DeviceContext *, UINT, UINT, INT);
DIF originalDI{};
using DF = void(STDMETHODCALLTYPE *)(ID3D11DeviceContext *, UINT, UINT);
DF originalD{};
using DIIF = void(STDMETHODCALLTYPE *)(ID3D11DeviceContext *, UINT, UINT, UINT, INT, UINT);
DIIF originalDII{};
using DINF = void(STDMETHODCALLTYPE *)(ID3D11DeviceContext *, UINT, UINT, UINT, UINT);
DINF originalDIN{};
using AutoFn = void(STDMETHODCALLTYPE *)(ID3D11DeviceContext *);
AutoFn originalAuto{};
using IndirectFn = void(STDMETHODCALLTYPE *)(ID3D11DeviceContext *, ID3D11Buffer *, UINT);
IndirectFn originalIndexedIndirect{}, originalIndirect{}, originalDispatchIndirect{};
using DispatchFn = void(STDMETHODCALLTYPE *)(ID3D11DeviceContext *, UINT, UINT, UINT);
DispatchFn originalDispatch{};
using UpdateFn = void(STDMETHODCALLTYPE *)(ID3D11DeviceContext *, ID3D11Resource *, UINT, const D3D11_BOX *,
                                           const void *, UINT, UINT);
UpdateFn originalUpdate{};
using UnmapFn = void(STDMETHODCALLTYPE *)(ID3D11DeviceContext *, ID3D11Resource *, UINT);
UnmapFn originalUnmap{};
using CopyFn = void(STDMETHODCALLTYPE *)(ID3D11DeviceContext *, ID3D11Resource *, ID3D11Resource *);
CopyFn originalCopy{};
using RegionFn = void(STDMETHODCALLTYPE *)(ID3D11DeviceContext *, ID3D11Resource *, UINT, UINT, UINT, UINT,
                                           ID3D11Resource *, UINT, const D3D11_BOX *);
RegionFn originalRegion{};
using ClearRTFn = void(STDMETHODCALLTYPE *)(ID3D11DeviceContext *, ID3D11RenderTargetView *, const FLOAT *);
ClearRTFn originalClearRT{};
using ClearDSFn = void(STDMETHODCALLTYPE *)(ID3D11DeviceContext *, ID3D11DepthStencilView *, UINT, FLOAT, UINT8);
ClearDSFn originalClearDS{};
using ClearUIFn = void(STDMETHODCALLTYPE *)(ID3D11DeviceContext *, ID3D11UnorderedAccessView *, const UINT *);
ClearUIFn originalClearUI{};
using ClearUFFn = void(STDMETHODCALLTYPE *)(ID3D11DeviceContext *, ID3D11UnorderedAccessView *, const FLOAT *);
ClearUFFn originalClearUF{};
using ExecFn = void(STDMETHODCALLTYPE *)(ID3D11DeviceContext *, ID3D11CommandList *, BOOL);
ExecFn originalExec{};
template <class T>
using CreateFn = HRESULT(STDMETHODCALLTYPE *)(ID3D11Device *, const void *, SIZE_T, ID3D11ClassLinkage *, T **);
CreateFn<ID3D11VertexShader> originalVS{};
CreateFn<ID3D11GeometryShader> originalGS{};
CreateFn<ID3D11PixelShader> originalPS{};
CreateFn<ID3D11HullShader> originalHS{};
CreateFn<ID3D11DomainShader> originalDS{};
CreateFn<ID3D11ComputeShader> originalCS{};
// Do not mistake our intentional GPU readbacks/report IO for a game hang.
struct WatchdogScope
{
    RSCPUDSuppressWatchdogFn suppress{};
    WatchdogScope()
    {
        if (cpu)
            suppress = reinterpret_cast<RSCPUDSuppressWatchdogFn>(GetProcAddress(cpu, "RSCPUD_SuppressWatchdog"));
        if (suppress)
            suppress(true);
    }
    ~WatchdogScope()
    {
        if (suppress)
            suppress(false);
    }
};
void Log(const std::string &s, plugin_output::Level level = plugin_output::Level::log)
{
    status = s;
    plugin_output::say(level, s);
    std::ofstream(output / "status.txt", std::ios::app) << s << '\n';
}
void Save()
{
    std::ofstream(output / "settings.json")
        << "{\"frames\":" << frameCount << ",\"cadence\":" << cadence << ",\"delayMs\":" << delayMs
        << ",\"payloadMiB\":" << payloadMiB << ",\"eventLimit\":" << eventLimit << "}";
}
void Load()
{
    std::ifstream f(output / "settings.json");
    std::string s((std::istreambuf_iterator<char>(f)), {});
    rapidjson::Document d;
    d.Parse(s.c_str());
    if (d.IsObject())
    {
        if (d.HasMember("frames") && d["frames"].IsInt())
            frameCount = std::max(d["frames"].GetInt(), 1);
        if (d.HasMember("cadence") && d["cadence"].IsInt())
            cadence = std::clamp(d["cadence"].GetInt(), 0, 1);
        if (d.HasMember("delayMs") && d["delayMs"].IsInt())
            delayMs = std::max(d["delayMs"].GetInt(), 1);
        if (d.HasMember("payloadMiB") && d["payloadMiB"].IsInt())
            payloadMiB = std::max(d["payloadMiB"].GetInt(), 1);
        if (d.HasMember("eventLimit") && d["eventLimit"].IsInt())
            eventLimit = std::max(d["eventLimit"].GetInt(), 1);
    }
}
void Finish()
{
    if (!active)
        return;
    WatchdogScope watchdog;
    internal = true;
    rsgd::EndCapture();
    if (device)
        std::ofstream(latest / "device-status.json")
            << "{\"deviceRemovedReason\":" << device->GetDeviceRemovedReason()
            << ",\"featureLevel\":" << unsigned(device->GetFeatureLevel()) << "}";
    internal = false;
    active = sampling = false;
    Log("Capture complete: " + latest.string());
}
uint64_t Before(ID3D11DeviceContext *c, const char *k, std::initializer_list<uint64_t> a)
{
    if (internal || c != ctx || !sampling)
        return UINT64_MAX;
    WatchdogScope watchdog;
    internal = true;
    uint64_t id = UINT64_MAX;
    try
    {
        id = rsgd::BeforeDraw(c, k, std::vector<uint64_t>(a));
    }
    catch (...)
    {
        cancelled = true;
    }
    internal = false;
    return id;
}
void After(ID3D11DeviceContext *c, uint64_t id)
{
    if (id == UINT64_MAX)
        return;
    WatchdogScope watchdog;
    internal = true;
    try
    {
        rsgd::AfterDraw(c, id);
    }
    catch (...)
    {
        cancelled = true;
    }
    internal = false;
}
void Dirty(ID3D11Resource *r)
{
    if (!internal && active && r)
    {
        internal = true;
        rsgd::MarkWritten(r);
        internal = false;
    }
}
template <class T> void DirtyView(T *v)
{
    if (v)
    {
        ComPtr<ID3D11Resource> r;
        v->GetResource(&r);
        Dirty(r.Get());
    }
}
void STDMETHODCALLTYPE DI(ID3D11DeviceContext *c, UINT n, UINT first, INT base)
{
    auto id = Before(c, "DrawIndexed", {n, first, uint64_t(int64_t(base))});
    originalDI(c, n, first, base);
    After(c, id);
}
void STDMETHODCALLTYPE D(ID3D11DeviceContext *c, UINT n, UINT first)
{
    auto id = Before(c, "Draw", {n, first});
    originalD(c, n, first);
    After(c, id);
}
void STDMETHODCALLTYPE DII(ID3D11DeviceContext *c, UINT n, UINT instances, UINT first, INT base, UINT start)
{
    auto id = Before(c, "DrawIndexedInstanced", {n, instances, first, uint64_t(int64_t(base)), start});
    originalDII(c, n, instances, first, base, start);
    After(c, id);
}
void STDMETHODCALLTYPE DIN(ID3D11DeviceContext *c, UINT n, UINT instances, UINT first, UINT start)
{
    auto id = Before(c, "DrawInstanced", {n, instances, first, start});
    originalDIN(c, n, instances, first, start);
    After(c, id);
}
void STDMETHODCALLTYPE Auto(ID3D11DeviceContext *c)
{
    auto id = Before(c, "DrawAuto", {});
    originalAuto(c);
    After(c, id);
}
void STDMETHODCALLTYPE IndexedIndirect(ID3D11DeviceContext *c, ID3D11Buffer *b, UINT off)
{
    auto id = Before(c, "DrawIndexedInstancedIndirect", {uintptr_t(b), off});
    originalIndexedIndirect(c, b, off);
    After(c, id);
}
void STDMETHODCALLTYPE Indirect(ID3D11DeviceContext *c, ID3D11Buffer *b, UINT off)
{
    auto id = Before(c, "DrawInstancedIndirect", {uintptr_t(b), off});
    originalIndirect(c, b, off);
    After(c, id);
}
void STDMETHODCALLTYPE Dispatch(ID3D11DeviceContext *c, UINT x, UINT y, UINT z)
{
    auto id = Before(c, "Dispatch", {x, y, z});
    originalDispatch(c, x, y, z);
    After(c, id);
}
void STDMETHODCALLTYPE DispatchIndirect(ID3D11DeviceContext *c, ID3D11Buffer *b, UINT off)
{
    auto id = Before(c, "DispatchIndirect", {uintptr_t(b), off});
    originalDispatchIndirect(c, b, off);
    After(c, id);
}
void STDMETHODCALLTYPE Update(ID3D11DeviceContext *c, ID3D11Resource *r, UINT sub, const D3D11_BOX *b, const void *p,
                              UINT row, UINT depth)
{
    originalUpdate(c, r, sub, b, p, row, depth);
    Dirty(r);
}
void STDMETHODCALLTYPE Unmap(ID3D11DeviceContext *c, ID3D11Resource *r, UINT sub)
{
    originalUnmap(c, r, sub);
    Dirty(r);
}
void STDMETHODCALLTYPE Copy(ID3D11DeviceContext *c, ID3D11Resource *d, ID3D11Resource *s)
{
    originalCopy(c, d, s);
    Dirty(d);
}
void STDMETHODCALLTYPE Region(ID3D11DeviceContext *c, ID3D11Resource *d, UINT ds, UINT x, UINT y, UINT z,
                              ID3D11Resource *s, UINT ss, const D3D11_BOX *b)
{
    originalRegion(c, d, ds, x, y, z, s, ss, b);
    Dirty(d);
}
void STDMETHODCALLTYPE ClearRT(ID3D11DeviceContext *c, ID3D11RenderTargetView *v, const FLOAT *a)
{
    originalClearRT(c, v, a);
    DirtyView(v);
}
void STDMETHODCALLTYPE ClearDS(ID3D11DeviceContext *c, ID3D11DepthStencilView *v, UINT flags, FLOAT depth,
                               UINT8 stencil)
{
    originalClearDS(c, v, flags, depth, stencil);
    DirtyView(v);
}
void STDMETHODCALLTYPE ClearUI(ID3D11DeviceContext *c, ID3D11UnorderedAccessView *v, const UINT *a)
{
    originalClearUI(c, v, a);
    DirtyView(v);
}
void STDMETHODCALLTYPE ClearUF(ID3D11DeviceContext *c, ID3D11UnorderedAccessView *v, const FLOAT *a)
{
    originalClearUF(c, v, a);
    DirtyView(v);
}
HRESULT STDMETHODCALLTYPE Layout(ID3D11Device *d, const D3D11_INPUT_ELEMENT_DESC *e, UINT n, const void *b,
                                 SIZE_T bytes, ID3D11InputLayout **l)
{
    auto hr = originalLayout(d, e, n, b, bytes, l);
    if (SUCCEEDED(hr) && l && *l)
        rsgd::RegisterInputLayout(*l, e, n, b, bytes);
    return hr;
}
void STDMETHODCALLTYPE Resolve(ID3D11DeviceContext *c, ID3D11Resource *d, UINT ds, ID3D11Resource *source, UINT ss,
                               DXGI_FORMAT f)
{
    originalResolve(c, d, ds, source, ss, f);
    Dirty(d);
}
void STDMETHODCALLTYPE Exec(ID3D11DeviceContext *c, ID3D11CommandList *l, BOOL restore)
{
    auto id = Before(c, "ExecuteCommandList_OPAQUE", {uintptr_t(l), uint64_t(restore)});
    originalExec(c, l, restore);
    After(c, id);
}
#define SH(NAME, TYPE)                                                                                                 \
    HRESULT STDMETHODCALLTYPE NAME(ID3D11Device *d, const void *b, SIZE_T n, ID3D11ClassLinkage *l, TYPE **s)          \
    {                                                                                                                  \
        HRESULT hr = original##NAME(d, b, n, l, s);                                                                    \
        if (SUCCEEDED(hr) && s && *s)                                                                                  \
        {                                                                                                              \
            try                                                                                                        \
            {                                                                                                          \
                rsgd::RegisterShader(*s, b, n, #NAME);                                                                 \
            }                                                                                                          \
            catch (...)                                                                                                \
            {                                                                                                          \
            }                                                                                                          \
        }                                                                                                              \
        return hr;                                                                                                     \
    }
// clang-format off
SH(VS, ID3D11VertexShader)
SH(GS, ID3D11GeometryShader)
SH(PS, ID3D11PixelShader)
SH(HS, ID3D11HullShader)
SH(DS, ID3D11DomainShader)
SH(CS, ID3D11ComputeShader)
// clang-format on
#undef SH
LRESULT CALLBACK Wnd(HWND h, UINT m, WPARAM w, LPARAM l)
{
    std::lock_guard lock(uiMutex);
    if (gui && visible)
    {
        auto old = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(gui);
        bool handled = ImGui_ImplWin32_WndProcHandler(h, m, w, l) != 0;
        auto &io = ImGui::GetIO();
        bool swallow = (io.WantCaptureMouse && (m >= WM_MOUSEFIRST && m <= WM_MOUSELAST)) ||
                       (io.WantCaptureKeyboard && (m >= WM_KEYFIRST && m <= WM_KEYLAST));
        ImGui::SetCurrentContext(old);
        if (handled || swallow)
            return 1;
    }
    return CallWindowProc(oldWnd, h, m, w, l);
}
void Panel()
{
    ImGui::SetNextWindowSize(ImVec2(700, 580), ImGuiCond_FirstUseEver);
    bool show = visible;
    if (ImGui::Begin("ReSource Diagnostics - RSGD / RSCPUD", &show))
    {
        if (ImGui::BeginTabBar("Diagnostics"))
        {
            if (ImGui::BeginTabItem("Graphics - RSGD"))
            {
                ImGui::TextUnformatted("ReSourceGraphicsDebug");
                ImGui::Text("Frame %llu | %.2f ms", (unsigned long long)frame, frameMs);
                ImGui::TextWrapped("F8 captures. F9 opens settings. Capture state, bindings and versioned data "
                                   "without per-issue runners.");
                if (!active)
                {
                    ImGui::InputInt("Frame count", &frameCount);
                    frameCount = std::max(frameCount, 1);
                    ImGui::Combo("Timing", &cadence, "Consecutive frames\0Staggered frames\0");
                    if (cadence)
                    {
                        ImGui::InputInt("Delay between frames (ms)", &delayMs);
                        delayMs = std::max(delayMs, 1);
                    }
                    ImGui::InputInt("Resource budget (MiB)", &payloadMiB);
                    payloadMiB = std::max(payloadMiB, 1);
                    ImGui::InputInt("Event limit", &eventLimit);
                    eventLimit = std::max(eventLimit, 1);
                    if (ImGui::Button("Capture"))
                        armed = true;
                    ImGui::SameLine();
                    if (ImGui::Button("Save settings"))
                        Save();
                }
                else
                {
                    ImGui::Text("Completed %u / %d", sampled, frameCount);
                    if (ImGui::Button("Finish / cancel remaining"))
                        cancelled = true;
                }
                ImGui::Separator();
                ImGui::TextWrapped("%s", status.c_str());
                ImGui::TextWrapped("Output: %s", latest.string().c_str());
                ImGui::TextWrapped("All six shader stages; constants and ranges; SRVs/samplers; geometry; "
                                   "MRT/depth/UAV; calls and stacks; cursor HDR; available shader bytecode; "
                                   "automatic HTML and machine-readable data.");
                ImGui::TextWrapped("Coverage limits and budget omissions are explicit. Deferred command lists are "
                                   "opaque. Readback may pause rendering; CPU/frame timings during capture include "
                                   "diagnostic overhead.");
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Screenshots"))
            {
                ImGui::TextWrapped("Saves the picture you see as PNG, without this window. A series can also be put on "
                                   "1 contact sheet.");
                if (!screens.busy)
                {
                    ImGui::InputInt("Pictures", &screenCount);
                    screenCount = std::max(screenCount, 1);
                    ImGui::InputInt("Time between pictures (ms), 0 is every frame", &screenInterval);
                    screenInterval = std::max(screenInterval, 0);
                    ImGui::Checkbox("Make a contact sheet", &screenSheet);
                    if (ImGui::Button("Take screenshots"))
                        screensArmed = true;
                }
                else
                {
                    ImGui::Text("%u of %u", screens.taken.load(), screens.Count());
                    if (ImGui::Button("Stop"))
                        screens.Stop();
                }
                if (!screens.Folder().empty())
                    ImGui::TextWrapped("Saved in: %s", rsgd_screens::Utf8(screens.Folder().wstring()).c_str());
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("CPU - RSCPUD"))
            {
                DrawRSCPUDPanel(cpu);
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
    }
    ImGui::End();
    visible = show;
}
void Overlay()
{
    if (!visible)
        return;
    WatchdogScope watchdog;
    std::lock_guard lock(uiMutex);
    internal = true;
    auto old = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(gui);
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    if (visible)
        Panel();
    ImGui::Render();
    ID3D11RenderTargetView *saved[8]{};
    ComPtr<ID3D11DepthStencilView> depth;
    ctx->OMGetRenderTargets(8, saved, &depth);
    ID3D11UnorderedAccessView *savedUav[8]{};
    ctx->OMGetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, 8, savedUav);
    ComPtr<ID3D11Texture2D> back;
    ComPtr<ID3D11RenderTargetView> rt;
    if (SUCCEEDED(swap->GetBuffer(0, IID_PPV_ARGS(&back))) &&
        SUCCEEDED(device->CreateRenderTargetView(back.Get(), nullptr, &rt)))
    {
        auto raw = rt.Get();
        ctx->OMSetRenderTargets(1, &raw, nullptr);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    }
    UINT rtCount = 0;
    for (UINT i = 0; i < 8; ++i)
        if (saved[i])
            rtCount = i + 1;
    UINT counts[8] = {UINT(-1), UINT(-1), UINT(-1), UINT(-1), UINT(-1), UINT(-1), UINT(-1), UINT(-1)};
    ctx->OMSetRenderTargetsAndUnorderedAccessViews(rtCount, saved, depth.Get(), rtCount, 8 - rtCount,
                                                   savedUav + rtCount, counts);
    for (auto p : saved)
        if (p)
            p->Release();
    for (auto p : savedUav)
        if (p)
            p->Release();
    ImGui::SetCurrentContext(old);
    internal = false;
}
// 1 request file starts a series. It is removed first, so a request that cannot be done is not tried again.
void StartScreens()
{
    rsgd_screens::Order order;
    const auto request = output / "screenshots.request";
    std::error_code missing;
    if (fs::exists(request, missing))
    {
        std::ifstream file(request, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(file)), {});
        // The tool that renamed it into place can still hold it for a moment; the next frame takes it then.
        if (!file.is_open())
            return;
        file.close();
        if (!fs::remove(request, missing))
            return;
        order = rsgd_screens::ReadOrder(text);
    }
    else if (screensArmed.exchange(false))
    {
        order.count = unsigned(screenCount);
        order.intervalMs = screenInterval;
        order.sheet = screenSheet && screenCount > 1;
    }
    else
        return;
    if (order.folder.empty())
        order.folder = output / ("screenshots-" + std::to_string(GetTickCount64()));
    screens.Start(order);
    Log("Screenshots: " + rsgd_screens::Utf8(screens.Folder().wstring()));
}
bool Foreground()
{
    DWORD pid{};
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}
HRESULT STDMETHODCALLTYPE Present(IDXGISwapChain *s, UINT interval, UINT flags)
{
    if (internal || (flags & DXGI_PRESENT_TEST))
        return originalPresent(s, interval, flags);
    bool called = false;
    HRESULT result = S_OK;
    try
    {
        if (!ctx)
        {
            DXGI_SWAP_CHAIN_DESC desc{};
            s->GetDesc(&desc);
            if (!desc.OutputWindow)
                return originalPresent(s, interval, flags);
            if (FAILED(s->GetDevice(IID_PPV_ARGS(&device))))
                return originalPresent(s, interval, flags);
            device->GetImmediateContext(&ctx);
            swap = s;
            win = desc.OutputWindow;
            {
                std::lock_guard lock(uiMutex);
                auto old = ImGui::GetCurrentContext();
                gui = ImGui::CreateContext();
                ImGui::GetIO().IniFilename = nullptr;
                ImGui::StyleColorsDark();
                ImGui_ImplWin32_Init(win);
                ImGui_ImplDX11_Init(device.Get(), ctx);
                ImGui::SetCurrentContext(old);
            }
            oldWnd = reinterpret_cast<WNDPROC>(SetWindowLongPtr(win, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(Wnd)));
            Log("Ready: F8 capture, F9 in-game settings");
        }
        if (s != swap.Get())
            return originalPresent(s, interval, flags);
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        if (last.QuadPart)
            frameMs = float(1000. * (now.QuadPart - last.QuadPart) / frequency.QuadPart);
        last = now;
        ++frame;
        if (cpu)
        {
            using F = void (*)(uint64_t);
            static auto f = reinterpret_cast<F>(GetProcAddress(cpu, "RSCPUD_Frame"));
            if (f)
                f(now.QuadPart);
        }
        if (sampling)
        {
            sampling = false;
            ++sampled;
            if (sampled >= unsigned(frameCount))
                Finish();
            else
                nextSample = GetTickCount64() + (cadence ? delayMs : 0);
        }
        if (cancelled.exchange(false))
            Finish();
        // The keys are followed in the background too, and start as held: a key that is already down when the game
        // starts or comes back to the front is no new press.
        static bool old8 = true, old9 = true;
        const bool front = Foreground();
        const bool k8 = (GetAsyncKeyState(VK_F8) & 0x8000) != 0, k9 = (GetAsyncKeyState(VK_F9) & 0x8000) != 0;
        if (front && k8 && !old8)
            armed = true;
        if (front && k9 && !old9)
            visible = !visible;
        old8 = k8;
        old9 = k9;
        // Polled every Present: use the non-throwing overload so a transient FS error never aborts a capture.
        std::error_code requestError;
        if (fs::remove(output / "capture.request", requestError))
            armed = true;
        if (armed.exchange(false) && !active)
        {
            WatchdogScope watchdog;
            latest = output / ("capture-" + std::to_string(GetTickCount64()));
            internal = true;
            rsgd::SetLimits(payloadMiB, eventLimit);
            rsgd::RecordEngineProfileJson(RSGDEngineProfile());
            rsgd::BeginCapture(latest);
            internal = false;
            active = true;
            sampled = 0;
            nextSample = 0;
            Save();
            fs::copy_file(output / "settings.json", latest / "settings.json", fs::copy_options::overwrite_existing);
            Log("Armed: " + latest.string());
        }
        internal = true;
        try
        {
            if (!screens.busy)
                StartScreens();
            screens.Frame(device.Get(), ctx, s, frame);
        }
        catch (const std::exception &e)
        {
            Log(std::string("Screenshots: ") + e.what(), plugin_output::Level::warn);
        }
        internal = false;
        Overlay();
        result = originalPresent(s, interval, flags);
        called = true;
        if (active && GetTickCount64() >= nextSample)
        {
            internal = true;
            rsgd::BeginFrame(sampled);
            LARGE_INTEGER selected{};
            QueryPerformanceCounter(&selected);
            std::ofstream(latest / "frames.jsonl", std::ios::app)
                << "{\"sample\":" << sampled << ",\"presentOrdinal\":" << frame << ",\"qpc\":" << selected.QuadPart
                << ",\"tickMs\":" << GetTickCount64() << "}\n";
            internal = false;
            sampling = true;
        }
        return result;
    }
    catch (...)
    {
        internal = false;
        sampling = false;
        Log("Present diagnostics exception: partial capture retained", plugin_output::Level::warn);
        if (active)
        {
            try
            {
                Finish();
            }
            catch (...)
            {
                active = false;
            }
        }
        return called ? result : originalPresent(s, interval, flags);
    }
}
template <class T> bool Attach(T &original, T hook)
{
    return DetourAttach(reinterpret_cast<PVOID *>(&original), reinterpret_cast<PVOID>(hook)) == NO_ERROR;
}
// What this plugin hooks in the D3D11 runtime: where the original is kept, and the replacement.
#define HOOKS(ROW) \
    ROW(originalPresent, Present) \
    ROW(originalDI, DI) \
    ROW(originalD, D) \
    ROW(originalDII, DII) \
    ROW(originalDIN, DIN) \
    ROW(originalAuto, Auto) \
    ROW(originalIndexedIndirect, IndexedIndirect) \
    ROW(originalIndirect, Indirect) \
    ROW(originalDispatch, Dispatch) \
    ROW(originalDispatchIndirect, DispatchIndirect) \
    ROW(originalUpdate, Update) \
    ROW(originalUnmap, Unmap) \
    ROW(originalCopy, Copy) \
    ROW(originalRegion, Region) \
    ROW(originalClearRT, ClearRT) \
    ROW(originalClearDS, ClearDS) \
    ROW(originalClearUI, ClearUI) \
    ROW(originalClearUF, ClearUF) \
    ROW(originalExec, Exec) \
    ROW(originalResolve, Resolve) \
    ROW(originalLayout, Layout) \
    ROW(originalVS, VS) \
    ROW(originalPS, PS) \
    ROW(originalGS, GS) \
    ROW(originalHS, HS) \
    ROW(originalDS, DS) \
    ROW(originalCS, CS)
DWORD WINAPI Start(void *)
{
    try
    {
        wchar_t exe[32768]{};
        GetModuleFileNameW(nullptr, exe, 32768);
        output = fs::path(exe).parent_path() / "platform/ReSourceGraphicsDebug";
        fs::create_directories(output);
        Load();
        QueryPerformanceFrequency(&frequency);
        wchar_t dll[32768]{};
        GetModuleFileNameW(self, dll, 32768);
        auto cpuPath = fs::path(dll).parent_path() / "RSGD/RSCPUD.dll";
        if (fs::exists(cpuPath))
            cpu = LoadLibraryW(cpuPath.c_str());
        if (!cpu)
            plugin_output::warn("No CPU captures: RSGD/RSCPUD.dll beside this plugin is missing or cannot be loaded");
        Log("Waiting for the game D3D11 runtime; software bootstrap only");
        for (unsigned i = 0; i < 1200 && !GetModuleHandleW(L"d3d11.dll"); ++i)
            Sleep(100);
        if (!GetModuleHandleW(L"d3d11.dll"))
        {
            Log("Game D3D11 runtime unavailable; no graphics hooks installed", plugin_output::Level::warn);
            return 0;
        }
        WNDCLASSW wc{};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = self;
        wc.lpszClassName = L"RSGD_D3D11_Bootstrap";
        RegisterClassW(&wc);
        HWND hidden = CreateWindowW(wc.lpszClassName, L"", WS_OVERLAPPED, 0, 0, 1, 1, nullptr, nullptr, self, nullptr);
        DXGI_SWAP_CHAIN_DESC desc{};
        desc.BufferCount = 1;
        desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.OutputWindow = hidden;
        desc.SampleDesc.Count = 1;
        desc.Windowed = TRUE;
        desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        ComPtr<ID3D11Device> dev;
        ComPtr<ID3D11DeviceContext> ic;
        ComPtr<IDXGISwapChain> sc;
        auto hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                                D3D11_SDK_VERSION, &desc, &sc, &dev, nullptr, &ic);
        if (FAILED(hr))
        {
            DestroyWindow(hidden);
            Log("D3D11 bootstrap failed: " + std::to_string(hr), plugin_output::Level::warn);
            return 0;
        }
        auto v = *reinterpret_cast<void ***>(ic.Get());
        auto dv = *reinterpret_cast<void ***>(dev.Get());
        auto sv = *reinterpret_cast<void ***>(sc.Get());
#define RES(VAR, IDX) VAR = reinterpret_cast<decltype(VAR)>(v[IDX])
        RES(originalDI, 12);
        RES(originalD, 13);
        RES(originalDII, 20);
        RES(originalDIN, 21);
        RES(originalAuto, 38);
        RES(originalIndexedIndirect, 39);
        RES(originalIndirect, 40);
        RES(originalDispatch, 41);
        RES(originalDispatchIndirect, 42);
        RES(originalUnmap, 15);
        RES(originalRegion, 46);
        RES(originalCopy, 47);
        RES(originalUpdate, 48);
        RES(originalClearRT, 50);
        RES(originalClearUI, 51);
        RES(originalClearUF, 52);
        RES(originalClearDS, 53);
        RES(originalExec, 58);
        RES(originalResolve, 57);
#undef RES
        originalLayout = reinterpret_cast<LayoutFn>(dv[11]);
        originalPresent = reinterpret_cast<PresentFn>(sv[8]);
        originalVS = reinterpret_cast<decltype(originalVS)>(dv[12]);
        originalGS = reinterpret_cast<decltype(originalGS)>(dv[13]);
        originalPS = reinterpret_cast<decltype(originalPS)>(dv[15]);
        originalHS = reinterpret_cast<decltype(originalHS)>(dv[16]);
        originalDS = reinterpret_cast<decltype(originalDS)>(dv[17]);
        originalCS = reinterpret_cast<decltype(originalCS)>(dv[18]);
#define PLACE(VAR, FN) {#FN, reinterpret_cast<const void *>(VAR)},
        const std::pair<const char *, const void *> places[] = {HOOKS(PLACE)};
#undef PLACE
        bool ok = DetourTransactionBegin() == NO_ERROR;
        ok = ok && DetourUpdateThread(GetCurrentThread()) == NO_ERROR;
        std::vector<HANDLE> threads;
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        THREADENTRY32 e{sizeof(e)};
        if (snap != INVALID_HANDLE_VALUE)
        {
            if (Thread32First(snap, &e))
                do
                {
                    if (e.th32OwnerProcessID == GetCurrentProcessId() && e.th32ThreadID != GetCurrentThreadId())
                    {
                        HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT |
                                                  THREAD_QUERY_INFORMATION,
                                              FALSE, e.th32ThreadID);
                        if (h)
                        {
                            threads.push_back(h);
                            ok = ok && DetourUpdateThread(h) == NO_ERROR;
                        }
                        else
                            ok = false;
                    }
                } while (Thread32Next(snap, &e));
            CloseHandle(snap);
        }
        else
            ok = false;
#define HOOK(VAR, FN) ok = ok && Attach(VAR, FN);
        HOOKS(HOOK)
#undef HOOK
        if (ok)
            ok = DetourTransactionCommit() == NO_ERROR;
        else
            DetourTransactionAbort();
        for (auto h : threads)
            CloseHandle(h);
        ic.Reset();
        dev.Reset();
        sc.Reset();
        DestroyWindow(hidden);
        for (const auto &[name, at] : places)
            if (ok)
                plugin_output::hook_set(name, at);
            else
                plugin_output::hook_failed(name, at, "Detours could not set all hooks, so none is");
        if (ok)
            Log("Hooks installed; waiting for game Present");
        else
            Log("Hook transaction failed", plugin_output::Level::warn);
    }
    catch (...)
    {
        Log("RSGD startup failed", plugin_output::Level::warn);
    }
    return 0;
}
bool Begin()
{
    if (started.exchange(true))
        return true;
    plugin_output::start("ReSourceGraphicsDebug");
    plugin_output::value("frames", [] { return std::to_string(frame); });
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                            reinterpret_cast<LPCWSTR>(&Begin), &self))
    {
        plugin_output::warn("Not started: the plugin could not keep itself loaded");
        return false;
    }
    HANDLE h = CreateThread(nullptr, 0, Start, nullptr, 0, nullptr);
    if (!h)
    {
        plugin_output::warn("Not started: no thread, Windows error %lu", GetLastError());
        return false;
    }
    CloseHandle(h);
    return true;
}
struct PluginId
{
    virtual const char *GetString(int id)
    {
        return id == 0 ? "ReSourceGraphicsDebug" : id == 1 ? "RSGD" : id == 2 ? "RSGD_PRESENT" : nullptr;
    }
    virtual int64_t GetField(int id) { return id == 0 ? 2 : 0; }
} pluginId;
struct PluginCallbacks
{
    virtual void Init(HMODULE, const void *, bool) { Begin(); }
    virtual void Finalize() {}
    virtual bool Unload() { return false; }
    virtual void OnSqvmCreated(void *) {}
    virtual void OnSqvmDestroying(void *) {}
    virtual void OnLibraryLoaded(HMODULE, char *) {}
    virtual void RunFrame() {}
} callbacks;
}
extern "C" __declspec(dllexport) bool PluginInstance_OnLoad(const char *, const char *)
{
    return Begin();
}
extern "C" __declspec(dllexport) bool PluginInstance_OnUnload()
{
    return true;
}
extern "C" __declspec(dllexport) void *CreateInterface(const char *name, int *result)
{
    void *p = (!strcmp(name, "PluginId001") || !strcmp(name, "IPluginId001")) ? static_cast<void *>(&pluginId)
              : (!strcmp(name, "PluginCallbacks001") || !strcmp(name, "IPluginCallbacks001"))
                  ? static_cast<void *>(&callbacks)
                  : nullptr;
    if (result)
        *result = p ? 0 : 1;
    return p;
}

extern "C" __declspec(dllexport) void RSGD_RequestCapture()
{
    armed = true;
}
extern "C" __declspec(dllexport) void RSGD_ShowPanel(bool show)
{
    visible = show;
}
// A list of a caller outside the game: 1 entry per line.
static std::vector<std::wstring> Lines(const std::wstring &text)
{
    std::vector<std::wstring> out;
    for (size_t at = 0; at < text.size();)
    {
        const size_t end = std::min(text.find(L'\n', at), text.size());
        out.push_back(text.substr(at, end - at));
        at = end + 1;
    }
    return out;
}
template <class Work> static bool Try(char *error, unsigned errorSize, Work work)
{
    try
    {
        work();
        return true;
    }
    catch (const std::exception &e)
    {
        if (error && errorSize)
            strncpy_s(error, errorSize, e.what(), _TRUNCATE);
        return false;
    }
}
// The same contact sheet for any folder of pictures; RUT calls it without a game.
extern "C" __declspec(dllexport) bool RSGD_ContactSheet(const wchar_t *pictures, const wchar_t *labels,
                                                        const wchar_t *file, unsigned columns, unsigned tileWidth,
                                                        char *error, unsigned errorSize)
{
    return Try(error, errorSize, [&] {
        const auto names = Lines(pictures);
        rsgd_screens::ContactSheet({names.begin(), names.end()}, Lines(labels), file, columns, tileWidth);
    });
}
// What changed between pictures from before and after something; RUT calls it without a game. Width 0: whole picture.
extern "C" __declspec(dllexport) bool RSGD_Compare(const wchar_t *before, const wchar_t *after, const wchar_t *folder,
                                                   int x, int y, int width, int height, unsigned tileWidth, char *error,
                                                   unsigned errorSize)
{
    return Try(error, errorSize, [&] {
        const auto old = Lines(before), now = Lines(after);
        rsgd_compare::Compare({old.begin(), old.end()}, {now.begin(), now.end()}, folder, {x, y, width, height}, tileWidth);
    });
}
