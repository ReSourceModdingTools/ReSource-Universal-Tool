#include "foundation/texture_view.hpp"
#include "engine/shader_compile_cache.hpp"
#include "foundation/core.hpp"
#include "engine/texture_gpu.hpp"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <array>
#include <cmath>
#include <cstring>

namespace rsr
{
namespace
{
template <class T> struct Com
{
    T *value = nullptr;
    ~Com() { reset(); }
    Com() = default;
    Com(const Com &) = delete;
    Com &operator=(const Com &) = delete;
    void reset()
    {
        if (value)
        {
            value->Release();
            value = nullptr;
        }
    }
    T **receive()
    {
        reset();
        return &value;
    }
    T *operator->() const { return value; }
};
void check(HRESULT result, const char *operation)
{
    if (FAILED(result))
        throw Error(std::string(operation) + " failed: HRESULT 0x" + hex64(static_cast<std::uint32_t>(result)));
}
struct Format
{
    DXGI_FORMAT dxgi;
    unsigned block;
    bool compressed, srgb;
};
Format format(View dds, std::uint64_t &start)
{
    const auto fourcc = dds.u32(84);
    start = 128;
    if (dds.u32(80) & 4)
    {
        if (fourcc == 0x31545844)
            return {DXGI_FORMAT_BC1_UNORM, 8, true, false};
        if (fourcc == 0x33545844)
            return {DXGI_FORMAT_BC2_UNORM, 16, true, false};
        if (fourcc == 0x35545844)
            return {DXGI_FORMAT_BC3_UNORM, 16, true, false};
        if (fourcc == 0x31495441 || fourcc == 0x55344342)
            return {DXGI_FORMAT_BC4_UNORM, 8, true, false};
        if (fourcc == 0x32495441 || fourcc == 0x55354342)
            return {DXGI_FORMAT_BC5_UNORM, 16, true, false};
        if (fourcc == 0x30315844)
        {
            dds.require(128, 20);
            start = 148;
            if (dds.u32(132) != 3 || !dds.u32(140) || dds.u32(140) > D3D11_REQ_TEXTURE2D_ARRAY_AXIS_DIMENSION ||
                dds.u32(136) & 4)
                throw Error("Texture preview currently requires bounded 2D DDS layers");
            const auto f = static_cast<DXGI_FORMAT>(dds.u32(128));
            switch (f)
            {
            case DXGI_FORMAT_BC1_UNORM:
            case DXGI_FORMAT_BC1_UNORM_SRGB:
                return {f, 8, true, f == DXGI_FORMAT_BC1_UNORM_SRGB};
            case DXGI_FORMAT_BC2_UNORM:
            case DXGI_FORMAT_BC2_UNORM_SRGB:
                return {f, 16, true, f == DXGI_FORMAT_BC2_UNORM_SRGB};
            case DXGI_FORMAT_BC3_UNORM:
            case DXGI_FORMAT_BC3_UNORM_SRGB:
                return {f, 16, true, f == DXGI_FORMAT_BC3_UNORM_SRGB};
            case DXGI_FORMAT_BC4_UNORM:
            case DXGI_FORMAT_BC4_SNORM:
                return {f, 8, true, false};
            case DXGI_FORMAT_R8G8_UNORM:
                return {f, 2, false, false};
            case DXGI_FORMAT_BC5_UNORM:
            case DXGI_FORMAT_BC5_SNORM:
                return {f, 16, true, false};
            case DXGI_FORMAT_BC6H_UF16:
            case DXGI_FORMAT_BC6H_SF16:
                return {f, 16, true, false};
            case DXGI_FORMAT_BC7_UNORM:
            case DXGI_FORMAT_BC7_UNORM_SRGB:
                return {f, 16, true, f == DXGI_FORMAT_BC7_UNORM_SRGB};
            case DXGI_FORMAT_R8G8B8A8_UNORM:
            case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
                return {f, 4, false, f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB};
            case DXGI_FORMAT_B8G8R8A8_UNORM:
            case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
                return {f, 4, false, f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB};
            case DXGI_FORMAT_R8_UNORM:
                return {f, 1, false, false};
            default:
                throw Error("Unsupported DDS DXGI format for texture preview");
            }
        }
    }
    else if ((dds.u32(80) & 0x40) && dds.u32(88) == 32 && dds.u32(96) == 0xff00 && dds.u32(104) == 0xff000000)
    {
        if (dds.u32(92) == 0xff && dds.u32(100) == 0xff0000)
            return {DXGI_FORMAT_R8G8B8A8_UNORM, 4, false, false};
        if (dds.u32(92) == 0xff0000 && dds.u32(100) == 0xff)
            return {DXGI_FORMAT_B8G8R8A8_UNORM, 4, false, false};
    }
    throw Error("Unsupported DDS pixel format for texture preview");
}
constexpr char shader[] = R"(
Texture2DArray sourceTexture : register(t0);
SamplerState sourceSampler : register(s0);
cbuffer Display : register(b0) { float4 background; float4 options; };
struct Vertex { float4 position:SV_Position; float2 uv:TEXCOORD0; };
Vertex vs(uint id:SV_VertexID) {
    Vertex result;
    result.uv=float2(id==2?2:0,id==1?2:0);
    result.position=float4(result.uv.x*2-1,1-result.uv.y*2,0,1);
    return result;
}
float4 ps(Vertex input):SV_Target {
    float4 color=sourceTexture.SampleLevel(sourceSampler,float3(input.uv,0),0);
    if(options.x>0.5)
        color.rgb=lerp(12.92*color.rgb,1.055*pow(max(color.rgb,0),1.0/2.4)-0.055,step(0.0031308,color.rgb));
    float cell=fmod(floor(input.position.x/12)+floor(input.position.y/12),2);
    float3 base=saturate(background.rgb+(cell<0.5?0.04:-0.04));
    return float4(lerp(base,color.rgb,saturate(color.a)),1);
}
)";
struct State
{
    HWND window = nullptr;
    Com<ID3D11Device> device;
    Com<ID3D11DeviceContext> context;
    Com<IDXGISwapChain> swap;
    Com<ID3D11RenderTargetView> target;
    Com<ID3D11VertexShader> vertex;
    Com<ID3D11PixelShader> pixel;
    Com<ID3D11SamplerState> sampler;
    Com<ID3D11RasterizerState> raster;
    Com<ID3D11Buffer> constants;
    Com<ID3D11ShaderResourceView> image, full_image;
    HWND layer_control = nullptr, mip_control = nullptr, layer_label = nullptr, mip_label = nullptr;
    unsigned width = 0, height = 0, layers = 0, mips = 0, layer = 0, mip = 0;
    float zoom = 1;
    float background[4] = {0.075f, 0.08f, 0.1f, 1};
    bool srgb = false, initialized = false;
    std::wstring failure;
    void initialize()
    {
        if (initialized)
            return;
        if (context.value)
            context->ClearState();
        image.reset();
        full_image.reset();
        target.reset();
        vertex.reset();
        pixel.reset();
        sampler.reset();
        raster.reset();
        constants.reset();
        context.reset();
        swap.reset();
        device.reset();
        DXGI_SWAP_CHAIN_DESC desc{};
        desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 1;
        desc.OutputWindow = window;
        desc.Windowed = TRUE;
        desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        D3D_FEATURE_LEVEL feature{};
        auto result =
            D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                          &desc, swap.receive(), device.receive(), &feature, context.receive());
        check(result, "D3D11 texture view creation");
        Com<ID3DBlob> vs, ps, errors;
        check(rsr::compile_shader_cached(shader, sizeof(shader) - 1, nullptr, nullptr, nullptr, "vs", "vs_4_0",
                                         D3DCOMPILE_ENABLE_STRICTNESS, 0, vs.receive(), errors.receive()),
              "Texture vertex shader compilation");
        check(rsr::compile_shader_cached(shader, sizeof(shader) - 1, nullptr, nullptr, nullptr, "ps", "ps_4_0",
                                         D3DCOMPILE_ENABLE_STRICTNESS, 0, ps.receive(), errors.receive()),
              "Texture pixel shader compilation");
        check(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, vertex.receive()),
              "Texture vertex shader creation");
        check(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, pixel.receive()),
              "Texture pixel shader creation");
        D3D11_SAMPLER_DESC sample{};
        sample.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sample.AddressU = sample.AddressV = sample.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sample.MaxLOD = D3D11_FLOAT32_MAX;
        check(device->CreateSamplerState(&sample, sampler.receive()), "Texture sampler creation");
        D3D11_RASTERIZER_DESC raster_desc{};
        raster_desc.FillMode = D3D11_FILL_SOLID;
        raster_desc.CullMode = D3D11_CULL_NONE;
        raster_desc.DepthClipEnable = TRUE;
        check(device->CreateRasterizerState(&raster_desc, raster.receive()), "Texture rasterizer creation");
        D3D11_BUFFER_DESC buffer{};
        buffer.ByteWidth = 32;
        buffer.Usage = D3D11_USAGE_DEFAULT;
        buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        check(device->CreateBuffer(&buffer, nullptr, constants.receive()), "Texture display constants");
        resize();
        initialized = true;
    }
    void resize()
    {
        if (!device.value)
            return;
        RECT rect{};
        GetClientRect(window, &rect);
        if (rect.right <= 0 || rect.bottom <= 0)
            return;
        context->OMSetRenderTargets(0, nullptr, nullptr);
        target.reset();
        check(swap->ResizeBuffers(0, static_cast<UINT>(rect.right), static_cast<UINT>(rect.bottom), DXGI_FORMAT_UNKNOWN,
                                  0),
              "Texture view resize");
        Com<ID3D11Texture2D> back;
        check(swap->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void **>(back.receive())),
              "Texture view back buffer");
        check(device->CreateRenderTargetView(back.value, nullptr, target.receive()), "Texture view target");
    }
    void controls()
    {
        if (layer_control)
            return;
        auto child = [&](const wchar_t *cls, const wchar_t *text, DWORD style, int id) {
            auto handle = CreateWindowExW(0, cls, text, WS_CHILD | style, 0, 0, 1, 1, window,
                                          reinterpret_cast<HMENU>(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
            if (!handle)
                throw Error("Cannot create texture selector");
            SendMessageW(handle, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
            return handle;
        };
        layer_label = child(L"STATIC", L"Layer", 0, 101);
        mip_label = child(L"STATIC", L"Mip", 0, 102);
        layer_control = child(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, 103);
        mip_control = child(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, 104);
    }
    bool selectors() const { return layers > 1 || mips > 1; }
    void layout_controls()
    {
        if (!layer_control)
            return;
        int show = selectors() ? SW_SHOW : SW_HIDE;
        for (HWND h : {layer_label, mip_label, layer_control, mip_control})
            ShowWindow(h, show);
        MoveWindow(layer_label, 6, 5, 38, 20, TRUE);
        MoveWindow(layer_control, 46, 2, 78, 240, TRUE);
        MoveWindow(mip_label, 138, 5, 28, 20, TRUE);
        MoveWindow(mip_control, 170, 2, 136, 280, TRUE);
    }
    void select(unsigned selected_layer, unsigned selected_mip)
    {
        if (!full_image.value || selected_layer >= layers || selected_mip >= mips)
            throw Error("Texture layer/mip selection is out of range");
        auto selected = texture_subresource_view(device.value, full_image.value, selected_layer, selected_mip);
        ID3D11ShaderResourceView *empty = nullptr;
        context->PSSetShaderResources(0, 1, &empty);
        image.reset();
        image.value = selected.Detach();
        layer = selected_layer;
        mip = selected_mip;
        failure.clear();
        SendMessageW(layer_control, CB_SETCURSEL, layer, 0);
        SendMessageW(mip_control, CB_SETCURSEL, mip, 0);
        InvalidateRect(window, nullptr, FALSE);
    }
    void set(std::span<const std::uint8_t> bytes)
    {
        View dds{bytes};
        dds.require(0, 128);
        if (dds.u32(0) != 0x20534444 || dds.u32(4) != 124 || dds.u32(76) != 32)
            throw Error("Invalid DDS texture preview header");
        if (dds.u32(112) & 0x20fe00 || dds.u32(24) > 1)
            throw Error("Texture preview does not support cube/volume DDS");
        std::uint64_t start = 0;
        auto f = format(dds, start);
        Bytes normalized;
        if (start == 128)
        {
            normalized.resize(bytes.size() + 20);
            std::copy_n(bytes.begin(), 128, normalized.begin());
            std::copy(bytes.begin() + 128, bytes.end(), normalized.begin() + 148);
            auto put = [&](size_t at, unsigned value) {
                for (unsigned i = 0; i < 4; ++i)
                    normalized[at + i] = uint8_t(value >> (8 * i));
            };
            put(80, 4);
            put(84, 0x30315844);
            put(128, unsigned(f.dxgi));
            put(132, 3);
            put(136, 0);
            put(140, 1);
            bytes = normalized;
        }
        initialize();
        controls();
        auto uploaded = upload_dds(device.value, bytes);
        ID3D11ShaderResourceView *empty = nullptr;
        context->PSSetShaderResources(0, 1, &empty);
        image.reset();
        full_image.reset();
        full_image.value = uploaded.view.Detach();
        View native{bytes};
        width = uploaded.width;
        height = uploaded.height;
        layers = uploaded.slices;
        mips = std::max(1u, native.u32(28));
        zoom = 1;
        srgb = f.srgb;
        SendMessageW(layer_control, CB_RESETCONTENT, 0, 0);
        SendMessageW(mip_control, CB_RESETCONTENT, 0, 0);
        for (unsigned i = 0; i < layers; ++i)
        {
            auto label = std::to_wstring(i);
            SendMessageW(layer_control, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        }
        for (unsigned i = 0; i < mips; ++i)
        {
            auto label = std::to_wstring(i) + L"  (" + std::to_wstring(std::max(1u, width >> i)) + L" x " +
                         std::to_wstring(std::max(1u, height >> i)) + L")";
            SendMessageW(mip_control, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        }
        layout_controls();
        select(0, 0);
    }
    void draw()
    {
        if (!initialized || !device.value || !target.value)
            return;
        context->OMSetRenderTargets(1, &target.value, nullptr);
        context->ClearRenderTargetView(target.value, background);
        if (image.value && width && height)
        {
            RECT r{};
            GetClientRect(window, &r);
            const unsigned mw = std::max(1u, width >> mip), mh = std::max(1u, height >> mip);
            const int toolbar = selectors() ? 28 : 0;
            if (r.right <= 0 || r.bottom <= toolbar)
            {
                check(swap->Present(1, 0), "Texture preview presentation");
                return;
            }
            auto scale = std::min(float(r.right) / mw, float(r.bottom - toolbar) / mh) * zoom;
            scale = std::min(scale, 32767.f / std::max(mw, mh));
            D3D11_VIEWPORT viewport{};
            viewport.Width = mw * scale;
            viewport.Height = mh * scale;
            viewport.TopLeftX = (r.right - viewport.Width) / 2;
            viewport.TopLeftY = toolbar + (r.bottom - toolbar - viewport.Height) / 2;
            viewport.MaxDepth = 1;
            context->RSSetViewports(1, &viewport);
            context->RSSetState(raster.value);
            std::array<float, 8> values{background[0], background[1], background[2], 1, srgb ? 1.0f : 0.0f, 0, 0, 0};
            context->UpdateSubresource(constants.value, 0, nullptr, values.data(), 0, 0);
            context->IASetInputLayout(nullptr);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(vertex.value, nullptr, 0);
            context->PSSetShader(pixel.value, nullptr, 0);
            context->PSSetShaderResources(0, 1, &image.value);
            context->PSSetSamplers(0, 1, &sampler.value);
            context->PSSetConstantBuffers(0, 1, &constants.value);
            context->Draw(3, 0);
        }
        check(swap->Present(1, 0), "Texture preview presentation");
    }
};
LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM w, LPARAM l)
{
    auto *s = reinterpret_cast<State *>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE)
    {
        s = new State;
        s->window = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(s));
    }
    if (message == WM_NCDESTROY)
    {
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        delete s;
        return DefWindowProcW(window, message, w, l);
    }
    if (s)
        try
        {
            if (message == WM_SIZE)
            {
                s->resize();
                s->layout_controls();
                InvalidateRect(window, nullptr, FALSE);
                return 0;
            }
            if (message == WM_COMMAND && HIWORD(w) == CBN_SELCHANGE)
            {
                if (LOWORD(w) == 103)
                    s->select(unsigned(SendMessageW(s->layer_control, CB_GETCURSEL, 0, 0)), s->mip);
                else if (LOWORD(w) == 104)
                    s->select(s->layer, unsigned(SendMessageW(s->mip_control, CB_GETCURSEL, 0, 0)));
                return 0;
            }
            if (message == WM_MOUSEWHEEL)
            {
                s->zoom = std::clamp(s->zoom * (GET_WHEEL_DELTA_WPARAM(w) > 0 ? 1.2f : 1 / 1.2f), .125f, 8.f);
                InvalidateRect(window, nullptr, FALSE);
                return 0;
            }
            if (message == WM_LBUTTONDBLCLK)
            {
                s->zoom = 1;
                InvalidateRect(window, nullptr, FALSE);
                return 0;
            }
            if (message == WM_ERASEBKGND)
                return 1;
            if (message == WM_PAINT)
            {
                PAINTSTRUCT p{};
                BeginPaint(window, &p);
                if (!s->device.value || !s->failure.empty())
                {
                    RECT r{};
                    GetClientRect(window, &r);
                    auto brush = CreateSolidBrush(RGB(20, 22, 28));
                    FillRect(p.hdc, &r, brush);
                    DeleteObject(brush);
                    if (!s->failure.empty())
                    {
                        SetTextColor(p.hdc, RGB(245, 190, 130));
                        SetBkMode(p.hdc, TRANSPARENT);
                        DrawTextW(p.hdc, s->failure.c_str(), -1, &r, DT_CENTER | DT_WORDBREAK);
                    }
                }
                EndPaint(window, &p);
                if (s->failure.empty())
                    s->draw();
                return 0;
            }
        }
        catch (const std::exception &e)
        {
            auto description = path_utf8(e.what()).wstring();
            s->failure = description;
            InvalidateRect(window, nullptr, FALSE);
            return 0;
        }
    return DefWindowProcW(window, message, w, l);
}
State &state(HWND window)
{
    auto *s = reinterpret_cast<State *>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!s)
        throw Error("Invalid texture preview control");
    return *s;
}
}
HWND create_texture_view(HWND parent, int controlid)
{
    static const bool registered = [] {
        WNDCLASSW c{};
        c.style = CS_DBLCLKS;
        c.lpfnWndProc = procedure;
        c.hInstance = GetModuleHandleW(nullptr);
        c.lpszClassName = L"ReSourceReSearchTexture";
        c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        return RegisterClassW(&c) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    }();
    if (!registered)
        throw Error("Cannot register texture preview window");
    auto window = CreateWindowExW(0, L"ReSourceReSearchTexture", L"", WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN, 0,
                                  0, 1, 1, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(controlid)),
                                  GetModuleHandleW(nullptr), nullptr);
    if (!window)
        throw Error("Cannot create texture preview control");
    return window;
}
void set_texture_view(HWND window, std::span<const std::uint8_t> dds)
{
    state(window).set(dds);
}
TextureViewSelection texture_view_selection(HWND window)
{
    auto &s = state(window);
    return {s.width, s.height, s.layers, s.mips, s.layer, s.mip};
}
void set_texture_layer(HWND window, unsigned layer)
{
    auto &s = state(window);
    s.select(layer, s.mip);
}
void set_texture_mip(HWND window, unsigned mip)
{
    auto &s = state(window);
    s.select(s.layer, mip);
}
void clear_texture_view(HWND window)
{
    auto &s = state(window);
    if (s.context.value)
    {
        ID3D11ShaderResourceView *empty = nullptr;
        s.context->PSSetShaderResources(0, 1, &empty);
    }
    s.image.reset();
    s.full_image.reset();
    s.width = s.height = s.layers = s.mips = s.layer = s.mip = 0;
    s.layout_controls();
    s.failure.clear();
    InvalidateRect(window, nullptr, FALSE);
}
void set_texture_background(HWND window, COLORREF color)
{
    auto &s = state(window);
    s.background[0] = GetRValue(color) / 255.0f;
    s.background[1] = GetGValue(color) / 255.0f;
    s.background[2] = GetBValue(color) / 255.0f;
    InvalidateRect(window, nullptr, FALSE);
}
}
