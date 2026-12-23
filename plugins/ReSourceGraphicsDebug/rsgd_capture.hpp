// ReSourceGraphicsDebug: bounded, read-only D3D11 state/resource capture.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11_1.h>
#include <wrl/client.h>
#include <bcrypt.h>
#include <rapidjson/writer.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/document.h>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <array>
#include <mutex>
#include <atomic>
#include <cmath>
#include <cstring>
#include <algorithm>
#pragma comment(lib, "bcrypt.lib")
namespace rsgd
{
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;
using W = rapidjson::Writer<rapidjson::StringBuffer>;
struct State
{
    fs::path dir;
    bool active = false;
    unsigned frame = 0;
    uint64_t event = 0, snapshot = 0, payloadBytes = 0, omissions = 0;
    bool eventLimitReached = false;
    std::ofstream events, resources;
    std::unordered_map<uintptr_t, uint64_t> versions;
    std::unordered_map<std::string, std::string> snapshots;
    std::unordered_set<std::string> blobs;
};
inline State state;
inline uint64_t MaxPayload = 384ull * 1024 * 1024, MaxEvents = 16384;
inline constexpr uint64_t MaxResource = 48ull * 1024 * 1024;
inline std::string engineProfileJson;
inline void SetLimits(uint64_t payloadMiB, uint64_t maxEvents)
{
    if (state.active)
        return;
    MaxPayload = std::max<uint64_t>(payloadMiB, 1) * 1024 * 1024;
    MaxEvents = std::max<uint64_t>(maxEvents, 1);
}
inline bool RecordEngineProfileJson(const std::string &json)
{
    rapidjson::Document d;
    d.Parse(json.data(), json.size());
    if (d.HasParseError() || !d.IsObject())
        return false;
    engineProfileJson = json;
    if (state.active)
    {
        std::ofstream f(state.dir / "engine-profile.json", std::ios::binary);
        f.write(json.data(), std::streamsize(json.size()));
    }
    return true;
}
struct Shader
{
    std::string hash, stage;
    std::vector<unsigned char> code;
};
inline std::mutex shaderMutex;
inline std::unordered_map<uintptr_t, Shader> shaderRegistry;
inline uint64_t shaderBytes = 0;
inline std::string Hex(uint64_t n)
{
    std::ostringstream s;
    s << std::hex << n;
    return s.str();
}
inline void F(W &w, const char *k, const std::string &v)
{
    w.Key(k);
    w.String(v.c_str(), rapidjson::SizeType(v.size()));
}
inline void F(W &w, const char *k, const char *v)
{
    w.Key(k);
    w.String(v);
}
inline void F(W &w, const char *k, uint64_t v)
{
    w.Key(k);
    w.Uint64(v);
}
inline void F(W &w, const char *k, int v)
{
    w.Key(k);
    w.Int(v);
}
inline void F(W &w, const char *k, bool v)
{
    w.Key(k);
    w.Bool(v);
}
inline void F(W &w, const char *k, double v)
{
    w.Key(k);
    if (std::isfinite(v))
        w.Double(v);
    else
        w.String(std::isnan(v) ? "NaN" : v > 0 ? "Infinity" : "-Infinity");
}
inline std::string Raw(const void *p, size_t n)
{
    static const char *h = "0123456789abcdef";
    std::string s;
    s.resize(n * 2);
    auto b = (const unsigned char *)p;
    for (size_t i = 0; i < n; ++i)
    {
        s[i * 2] = h[b[i] >> 4];
        s[i * 2 + 1] = h[b[i] & 15];
    }
    return s;
}
inline std::string Hash(const void *p, size_t n)
{
    // Opening a CNG provider is far more expensive than hashing a small payload, and
    // algorithm handles are safe to share across threads, so open it once per process.
    static const BCRYPT_ALG_HANDLE a = [] {
        BCRYPT_ALG_HANDLE handle{};
        return BCryptOpenAlgorithmProvider(&handle, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0 ? nullptr : handle;
    }();
    if (!a || n > ULONG_MAX)
        return {};
    unsigned char d[32]{};
    auto r = BCryptHash(a, nullptr, 0, (PUCHAR)p, ULONG(n), d, 32);
    return r < 0 ? std::string() : Raw(d, 32);
}
inline void Write(const fs::path &p, const void *b, size_t n)
{
    std::ofstream f(p, std::ios::binary);
    f.write((const char *)b, std::streamsize(n));
}
inline std::string DebugName(ID3D11DeviceChild *p)
{
    if (!p)
        return {};
    UINT n = 0;
    p->GetPrivateData(WKPDID_D3DDebugObjectName, &n, nullptr);
    if (!n || n > 4096)
        return {};
    std::string s(n, '\0');
    if (FAILED(p->GetPrivateData(WKPDID_D3DDebugObjectName, &n, s.data())))
        return {};
    while (!s.empty() && !s.back())
        s.pop_back();
    return s;
}
inline void MarkWritten(ID3D11Resource *r)
{
    if (state.active && r)
        ++state.versions[(uintptr_t)r];
}
inline void RegisterShader(IUnknown *p, const void *bytes, size_t n, const char *stage)
{
    // Every observed shader keeps its identity; only bytecode retention is budgeted below.
    if (!p || !bytes || !n)
        return;
    Shader s;
    s.hash = Hash(bytes, n);
    s.stage = stage;
    std::lock_guard<std::mutex> l(shaderMutex);
    auto it = shaderRegistry.find((uintptr_t)p);
    if (it != shaderRegistry.end())
        shaderBytes -= it->second.code.size();
    if (shaderBytes + n <= 128ull * 1024 * 1024)
    {
        s.code.assign((const unsigned char *)bytes, (const unsigned char *)bytes + n);
        shaderBytes += n;
    }
    shaderRegistry[(uintptr_t)p] = std::move(s);
}
struct InputElement
{
    std::string semantic;
    D3D11_INPUT_ELEMENT_DESC desc{};
};
inline std::unordered_map<uintptr_t, std::vector<InputElement>> layoutRegistry;
inline void RegisterInputLayout(IUnknown *p, const D3D11_INPUT_ELEMENT_DESC *d, UINT n, const void *, size_t)
{
    if (!p || !d || n > D3D11_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT)
        return;
    std::vector<InputElement> rows;
    for (UINT i = 0; i < n; ++i)
    {
        InputElement e;
        e.semantic = d[i].SemanticName ? d[i].SemanticName : "";
        e.desc = d[i];
        e.desc.SemanticName = nullptr;
        rows.push_back(e);
    }
    std::lock_guard<std::mutex> l(shaderMutex);
    layoutRegistry[(uintptr_t)p] = std::move(rows);
}
inline void ShaderInfo(W &w, ID3D11DeviceChild *p)
{
    w.StartObject();
    F(w, "pointer", Hex((uintptr_t)p));
    F(w, "debugName", DebugName(p));
    if (p)
    {
        std::lock_guard<std::mutex> l(shaderMutex);
        auto it = shaderRegistry.find((uintptr_t)p);
        if (it != shaderRegistry.end())
        {
            auto &s = it->second;
            F(w, "sha256", s.hash);
            F(w, "stage", s.stage);
            if (!s.code.empty())
            {
                std::string file = "shaders/" + s.hash + ".dxbc";
                if (state.blobs.insert(file).second)
                    Write(state.dir / file, s.code.data(), s.code.size());
                F(w, "bytecode", file);
            }
            else
                F(w, "bytecodeStatus", "registry_budget");
        }
        else
            F(w, "bytecodeStatus", "created_before_registry_or_unobserved");
    }
    w.EndObject();
}
inline std::string Blob(const void *p, size_t n)
{
    auto h = Hash(p, n);
    std::string f = "payloads/" + h + ".bin";
    if (state.blobs.insert(f).second)
    {
        Write(state.dir / f, p, n);
        state.payloadBytes += n;
    }
    return f;
}
inline unsigned Rows(DXGI_FORMAT f, unsigned h)
{
    bool bc = (f >= 70 && f <= 84) || (f >= 94 && f <= 99);
    return bc ? (h + 3) / 4 : h;
}
// Bits per texel of uncompressed DXGI formats; 0 for block-compressed, video and unknown formats.
inline unsigned BitsPerPixel(DXGI_FORMAT f)
{
    const unsigned v = unsigned(f);
    if (v >= 1 && v <= 4)
        return 128;
    if (v >= 5 && v <= 8)
        return 96;
    if (v >= 9 && v <= 22)
        return 64;
    if ((v >= 23 && v <= 47) || v == 67 || (v >= 87 && v <= 93))
        return 32;
    if ((v >= 48 && v <= 59) || v == 68 || v == 69 || v == 85 || v == 86 || v == DXGI_FORMAT_B4G4R4A4_UNORM)
        return 16;
    if (v >= 60 && v <= 65)
        return 8;
    if (v == 66)
        return 1;
    return 0;
}
// UAV slots shared by the output merger and compute: 64 from feature level 11_1, otherwise 8.
inline constexpr UINT MaxUavSlots = D3D11_1_UAV_SLOT_COUNT;
inline UINT UavSlots(ID3D11DeviceContext *c)
{
    ComPtr<ID3D11Device> dev;
    c->GetDevice(&dev);
    return dev && dev->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_1 ? D3D11_1_UAV_SLOT_COUNT
                                                                   : D3D11_PS_CS_UAV_REGISTER_COUNT;
}
inline std::string Snapshot(ID3D11DeviceContext *c, ID3D11Resource *r)
{
    if (!r)
        return {};
    auto ptr = (uintptr_t)r;
    uint64_t version = state.versions[ptr];
    std::string key = Hex(ptr) + ":" + std::to_string(version);
    auto found = state.snapshots.find(key);
    if (found != state.snapshots.end())
        return found->second;
    std::string id = "resource-" + std::to_string(state.snapshot++);
    state.snapshots[key] = id;
    rapidjson::StringBuffer b;
    W w(b);
    w.StartObject();
    F(w, "id", id);
    F(w, "pointer", Hex(ptr));
    F(w, "version", version);
    F(w, "frame", uint64_t(state.frame));
    F(w, "debugName", DebugName(r));
    D3D11_RESOURCE_DIMENSION type;
    r->GetType(&type);
    F(w, "dimension", int(type));
    ComPtr<ID3D11Device> dev;
    c->GetDevice(&dev);
    auto omit = [&](const char *why) {
        F(w, "status", why);
        ++state.omissions;
    };
    if (type == D3D11_RESOURCE_DIMENSION_BUFFER)
    {
        ComPtr<ID3D11Buffer> src;
        r->QueryInterface(IID_PPV_ARGS(&src));
        D3D11_BUFFER_DESC d{};
        src->GetDesc(&d);
        F(w, "byteWidth", uint64_t(d.ByteWidth));
        F(w, "bindFlags", uint64_t(d.BindFlags));
        F(w, "miscFlags", uint64_t(d.MiscFlags));
        F(w, "stride", uint64_t(d.StructureByteStride));
        if (d.ByteWidth > MaxResource || state.payloadBytes + d.ByteWidth > MaxPayload)
            omit("payload_budget");
        else
        {
            auto sd = d;
            sd.Usage = D3D11_USAGE_STAGING;
            sd.BindFlags = sd.MiscFlags = sd.StructureByteStride = 0;
            sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ComPtr<ID3D11Buffer> stage;
            HRESULT hr = dev->CreateBuffer(&sd, nullptr, &stage);
            if (SUCCEEDED(hr))
            {
                c->CopyResource(stage.Get(), src.Get());
                D3D11_MAPPED_SUBRESOURCE m{};
                hr = c->Map(stage.Get(), 0, D3D11_MAP_READ, 0, &m);
                if (SUCCEEDED(hr))
                {
                    F(w, "file", Blob(m.pData, d.ByteWidth));
                    F(w, "bytes", uint64_t(d.ByteWidth));
                    c->Unmap(stage.Get(), 0);
                    F(w, "status", "saved");
                }
                else
                {
                    F(w, "mapHR", int(hr));
                    omit("map_failed");
                }
            }
            else
            {
                F(w, "createHR", int(hr));
                omit("staging_failed");
            }
        }
    }
    else if (type == D3D11_RESOURCE_DIMENSION_TEXTURE2D)
    {
        ComPtr<ID3D11Texture2D> src;
        r->QueryInterface(IID_PPV_ARGS(&src));
        D3D11_TEXTURE2D_DESC d{};
        src->GetDesc(&d);
        F(w, "width", uint64_t(d.Width));
        F(w, "height", uint64_t(d.Height));
        F(w, "mips", uint64_t(d.MipLevels));
        F(w, "arraySize", uint64_t(d.ArraySize));
        F(w, "format", int(d.Format));
        F(w, "samples", uint64_t(d.SampleDesc.Count));
        F(w, "bindFlags", uint64_t(d.BindFlags));
        if (d.SampleDesc.Count != 1)
            omit("multisample_payload_not_resolved");
        else if (uint64_t(d.Width) * d.Height > 16ull * 1024 * 1024 || state.payloadBytes >= MaxPayload)
            omit("payload_budget");
        else
        {
            auto sd = d;
            sd.Usage = D3D11_USAGE_STAGING;
            sd.BindFlags = sd.MiscFlags = 0;
            sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ComPtr<ID3D11Texture2D> stage;
            HRESULT hr = dev->CreateTexture2D(&sd, nullptr, &stage);
            if (FAILED(hr))
            {
                F(w, "createHR", int(hr));
                omit("staging_failed");
            }
            else
            {
                c->CopyResource(stage.Get(), src.Get());
                w.Key("subresources");
                w.StartArray();
                uint64_t resourceBytes = 0;
                for (unsigned slice = 0; slice < d.ArraySize; ++slice)
                    for (unsigned mip = 0; mip < d.MipLevels; ++mip)
                    {
                        unsigned sub = D3D11CalcSubresource(mip, slice, d.MipLevels);
                        D3D11_MAPPED_SUBRESOURCE m{};
                        hr = c->Map(stage.Get(), sub, D3D11_MAP_READ, 0, &m);
                        w.StartObject();
                        F(w, "mip", uint64_t(mip));
                        F(w, "slice", uint64_t(slice));
                        if (SUCCEEDED(hr))
                        {
                            unsigned height = std::max(1u, d.Height >> mip), rows = Rows(d.Format, height);
                            uint64_t n = uint64_t(m.RowPitch) * rows;
                            F(w, "rowPitch", uint64_t(m.RowPitch));
                            F(w, "rows", uint64_t(rows));
                            F(w, "bytes", n);
                            if (n <= MaxResource && resourceBytes + n <= MaxResource &&
                                state.payloadBytes + n <= MaxPayload)
                            {
                                F(w, "file", Blob(m.pData, size_t(n)));
                                resourceBytes += n;
                                F(w, "status", "saved");
                            }
                            else
                                omit("payload_budget");
                            c->Unmap(stage.Get(), sub);
                        }
                        else
                        {
                            F(w, "mapHR", int(hr));
                            omit("map_failed");
                        }
                        w.EndObject();
                    }
                w.EndArray();
                F(w, "status", "subresources_recorded");
            }
        }
    }
    else
        omit("payload_dimension_not_supported");
    w.EndObject();
    state.resources << b.GetString() << '\n';
    return id;
}
inline void ResourceView(W &w, ID3D11DeviceContext *c, ID3D11ShaderResourceView *v, unsigned slot)
{
    w.StartObject();
    F(w, "slot", uint64_t(slot));
    D3D11_SHADER_RESOURCE_VIEW_DESC d{};
    v->GetDesc(&d);
    F(w, "format", int(d.Format));
    F(w, "viewDimension", int(d.ViewDimension));
    F(w, "descriptorHex", Raw(&d, sizeof d));
    ComPtr<ID3D11Resource> r;
    v->GetResource(&r);
    F(w, "resource", Snapshot(c, r.Get()));
    w.EndObject();
}
inline void Stack(W &w)
{
    void *pcs[20]{};
    auto n = CaptureStackBackTrace(2, 20, pcs, nullptr);
    w.Key("stack");
    w.StartArray();
    for (USHORT i = 0; i < n; ++i)
    {
        w.StartObject();
        F(w, "address", Hex((uintptr_t)pcs[i]));
        MEMORY_BASIC_INFORMATION m{};
        if (VirtualQuery(pcs[i], &m, sizeof m) && m.Type == MEM_IMAGE)
        {
            char name[MAX_PATH]{};
            GetModuleFileNameA((HMODULE)m.AllocationBase, name, MAX_PATH);
            F(w, "module", name);
            F(w, "rva", Hex((uintptr_t)pcs[i] - (uintptr_t)m.AllocationBase));
        }
        w.EndObject();
    }
    w.EndArray();
}
inline void Stage(W &w, ID3D11DeviceContext *c, ID3D11DeviceContext1 *c1, const char *name, int stage)
{
    constexpr UINT cbSlots = D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT;
    constexpr UINT srvSlots = D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT;
    constexpr UINT samplerSlots = D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT;
    ID3D11Buffer *cb[cbSlots]{};
    ID3D11ShaderResourceView *srv[srvSlots]{};
    ID3D11SamplerState *sam[samplerSlots]{};
    UINT first[cbSlots]{}, count[cbSlots]{};
    w.Key(name);
    w.StartObject();
    w.Key("shader");
#define RSGD_STAGE(N, T)                                                                                               \
    {                                                                                                                  \
        ComPtr<T> s;                                                                                                   \
        c->N##GetShader(&s, nullptr, nullptr);                                                                         \
        ShaderInfo(w, s.Get());                                                                                        \
        if (c1)                                                                                                        \
            c1->N##GetConstantBuffers1(0, cbSlots, cb, first, count);                                                  \
        else                                                                                                           \
            c->N##GetConstantBuffers(0, cbSlots, cb);                                                                  \
        c->N##GetShaderResources(0, srvSlots, srv);                                                                    \
        c->N##GetSamplers(0, samplerSlots, sam);                                                                       \
    }
    switch (stage)
    {
    case 0:
        RSGD_STAGE(VS, ID3D11VertexShader);
        break;
    case 1:
        RSGD_STAGE(PS, ID3D11PixelShader);
        break;
    case 2:
        RSGD_STAGE(GS, ID3D11GeometryShader);
        break;
    case 3:
        RSGD_STAGE(HS, ID3D11HullShader);
        break;
    case 4:
        RSGD_STAGE(DS, ID3D11DomainShader);
        break;
    case 5:
        RSGD_STAGE(CS, ID3D11ComputeShader);
        break;
    }
#undef RSGD_STAGE
    w.Key("constantBuffers");
    w.StartArray();
    for (unsigned i = 0; i < cbSlots; ++i)
        if (cb[i])
        {
            w.StartObject();
            F(w, "slot", uint64_t(i));
            F(w, "firstConstant", uint64_t(first[i]));
            F(w, "constantCount", uint64_t(count[i]));
            F(w, "rangeKnown", c1 != nullptr);
            F(w, "resource", Snapshot(c, cb[i]));
            w.EndObject();
            cb[i]->Release();
        }
    w.EndArray();
    w.Key("resources");
    w.StartArray();
    for (unsigned i = 0; i < srvSlots; ++i)
        if (srv[i])
        {
            ResourceView(w, c, srv[i], i);
            srv[i]->Release();
        }
    w.EndArray();
    w.Key("samplers");
    w.StartArray();
    for (unsigned i = 0; i < samplerSlots; ++i)
        if (sam[i])
        {
            D3D11_SAMPLER_DESC d{};
            sam[i]->GetDesc(&d);
            w.StartObject();
            F(w, "slot", uint64_t(i));
            F(w, "filter", int(d.Filter));
            F(w, "addressU", int(d.AddressU));
            F(w, "addressV", int(d.AddressV));
            F(w, "addressW", int(d.AddressW));
            F(w, "minLOD", double(d.MinLOD));
            F(w, "maxLOD", double(d.MaxLOD));
            F(w, "mipLODBias", double(d.MipLODBias));
            F(w, "descriptorHex", Raw(&d, sizeof d));
            w.EndObject();
            sam[i]->Release();
        }
    w.EndArray();
    w.EndObject();
}
inline void Pipeline(W &w, ID3D11DeviceContext *c)
{
    ComPtr<ID3D11DeviceContext1> c1;
    c->QueryInterface(IID_PPV_ARGS(&c1));
    w.Key("stages");
    w.StartObject();
    const char *names[] = {"VS", "PS", "GS", "HS", "DS", "CS"};
    for (int i = 0; i < 6; ++i)
        Stage(w, c, c1.Get(), names[i], i);
    w.EndObject();
    w.Key("inputAssembly");
    w.StartObject();
    D3D11_PRIMITIVE_TOPOLOGY topology;
    c->IAGetPrimitiveTopology(&topology);
    F(w, "topology", int(topology));
    ComPtr<ID3D11InputLayout> layout;
    c->IAGetInputLayout(&layout);
    F(w, "layout", Hex((uintptr_t)layout.Get()));
    F(w, "layoutName", DebugName(layout.Get()));
    w.Key("elements");
    w.StartArray();
    {
        std::lock_guard<std::mutex> l(shaderMutex);
        auto it = layoutRegistry.find((uintptr_t)layout.Get());
        if (it != layoutRegistry.end())
            for (const auto &e : it->second)
            {
                w.StartObject();
                F(w, "semantic", e.semantic);
                F(w, "semanticIndex", uint64_t(e.desc.SemanticIndex));
                F(w, "format", int(e.desc.Format));
                F(w, "inputSlot", uint64_t(e.desc.InputSlot));
                F(w, "offset", uint64_t(e.desc.AlignedByteOffset));
                F(w, "class", int(e.desc.InputSlotClass));
                F(w, "instanceStepRate", uint64_t(e.desc.InstanceDataStepRate));
                w.EndObject();
            }
    }
    w.EndArray();
    constexpr UINT vbSlots = D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT;
    ID3D11Buffer *vb[vbSlots]{};
    UINT strides[vbSlots]{}, offsets[vbSlots]{};
    c->IAGetVertexBuffers(0, vbSlots, vb, strides, offsets);
    w.Key("vertexBuffers");
    w.StartArray();
    for (unsigned i = 0; i < vbSlots; ++i)
        if (vb[i])
        {
            w.StartObject();
            F(w, "slot", uint64_t(i));
            F(w, "stride", uint64_t(strides[i]));
            F(w, "offset", uint64_t(offsets[i]));
            F(w, "resource", Snapshot(c, vb[i]));
            w.EndObject();
            vb[i]->Release();
        }
    w.EndArray();
    ComPtr<ID3D11Buffer> ib;
    DXGI_FORMAT fmt{};
    UINT off{};
    c->IAGetIndexBuffer(&ib, &fmt, &off);
    F(w, "indexFormat", int(fmt));
    F(w, "indexOffset", uint64_t(off));
    F(w, "indexBuffer", Snapshot(c, ib.Get()));
    w.EndObject();
    w.Key("rasterizer");
    w.StartObject();
    ComPtr<ID3D11RasterizerState> rs;
    c->RSGetState(&rs);
    if (rs)
    {
        D3D11_RASTERIZER_DESC d{};
        rs->GetDesc(&d);
        F(w, "fill", int(d.FillMode));
        F(w, "cull", int(d.CullMode));
        F(w, "scissor", d.ScissorEnable != 0);
        F(w, "depthClip", d.DepthClipEnable != 0);
        F(w, "descriptorHex", Raw(&d, sizeof d));
    }
    constexpr UINT viewportSlots = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    UINT n = viewportSlots;
    D3D11_VIEWPORT vp[viewportSlots]{};
    c->RSGetViewports(&n, vp);
    w.Key("viewports");
    w.StartArray();
    for (UINT i = 0; i < n; ++i)
    {
        w.StartArray();
        w.Double(vp[i].TopLeftX);
        w.Double(vp[i].TopLeftY);
        w.Double(vp[i].Width);
        w.Double(vp[i].Height);
        w.Double(vp[i].MinDepth);
        w.Double(vp[i].MaxDepth);
        w.EndArray();
    }
    w.EndArray();
    n = viewportSlots;
    D3D11_RECT rect[viewportSlots]{};
    c->RSGetScissorRects(&n, rect);
    w.Key("scissors");
    w.StartArray();
    for (UINT i = 0; i < n; ++i)
    {
        w.StartArray();
        w.Int(rect[i].left);
        w.Int(rect[i].top);
        w.Int(rect[i].right);
        w.Int(rect[i].bottom);
        w.EndArray();
    }
    w.EndArray();
    w.EndObject();
    w.Key("outputMerger");
    w.StartObject();
    ComPtr<ID3D11BlendState> blend;
    FLOAT factor[4]{};
    UINT mask{};
    c->OMGetBlendState(&blend, factor, &mask);
    F(w, "sampleMask", uint64_t(mask));
    w.Key("blendFactor");
    w.StartArray();
    for (float v : factor)
        w.Double(v);
    w.EndArray();
    if (blend)
    {
        D3D11_BLEND_DESC d{};
        blend->GetDesc(&d);
        F(w, "blendDescriptorHex", Raw(&d, sizeof d));
    }
    ComPtr<ID3D11DepthStencilState> ds;
    UINT ref{};
    c->OMGetDepthStencilState(&ds, &ref);
    F(w, "stencilReference", uint64_t(ref));
    if (ds)
    {
        D3D11_DEPTH_STENCIL_DESC d{};
        ds->GetDesc(&d);
        F(w, "depthEnable", d.DepthEnable != 0);
        F(w, "depthWrite", int(d.DepthWriteMask));
        F(w, "depthComparison", int(d.DepthFunc));
        F(w, "depthStencilDescriptorHex", Raw(&d, sizeof d));
    }
    ID3D11RenderTargetView *rt[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
    ComPtr<ID3D11DepthStencilView> depth;
    c->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rt, &depth);
    w.Key("targets");
    w.StartArray();
    for (unsigned i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i)
        if (rt[i])
        {
            w.StartObject();
            D3D11_RENDER_TARGET_VIEW_DESC d{};
            rt[i]->GetDesc(&d);
            F(w, "slot", uint64_t(i));
            F(w, "format", int(d.Format));
            F(w, "descriptorHex", Raw(&d, sizeof d));
            ComPtr<ID3D11Resource> res;
            rt[i]->GetResource(&res);
            F(w, "resourcePointer", Hex((uintptr_t)res.Get()));
            F(w, "writeVersion", state.versions[(uintptr_t)res.Get()]);
            w.EndObject();
            rt[i]->Release();
        }
    w.EndArray();
    if (depth)
    {
        D3D11_DEPTH_STENCIL_VIEW_DESC d{};
        depth->GetDesc(&d);
        F(w, "depthDescriptorHex", Raw(&d, sizeof d));
        ComPtr<ID3D11Resource> res;
        depth->GetResource(&res);
        F(w, "depthResource", Hex((uintptr_t)res.Get()));
    }
    w.EndObject();
    w.Key("graphicsUAVs");
    w.StartArray();
    const UINT uavSlots = UavSlots(c);
    ID3D11UnorderedAccessView *guav[MaxUavSlots]{};
    c->OMGetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, uavSlots, guav);
    for (unsigned i = 0; i < uavSlots; ++i)
        if (guav[i])
        {
            D3D11_UNORDERED_ACCESS_VIEW_DESC d{};
            guav[i]->GetDesc(&d);
            w.StartObject();
            F(w, "slot", uint64_t(i));
            F(w, "descriptorHex", Raw(&d, sizeof d));
            ComPtr<ID3D11Resource> res;
            guav[i]->GetResource(&res);
            F(w, "resource", Snapshot(c, res.Get()));
            w.EndObject();
            guav[i]->Release();
        }
    w.EndArray();
    ComPtr<ID3D11Predicate> predicate;
    BOOL predicateValue{};
    c->GetPredication(&predicate, &predicateValue);
    F(w, "predicate", Hex((uintptr_t)predicate.Get()));
    F(w, "predicateValue", predicateValue != 0);
    w.Key("computeUAVs");
    w.StartArray();
    ID3D11UnorderedAccessView *uav[MaxUavSlots]{};
    c->CSGetUnorderedAccessViews(0, uavSlots, uav);
    for (unsigned i = 0; i < uavSlots; ++i)
        if (uav[i])
        {
            D3D11_UNORDERED_ACCESS_VIEW_DESC d{};
            uav[i]->GetDesc(&d);
            w.StartObject();
            F(w, "slot", uint64_t(i));
            F(w, "descriptorHex", Raw(&d, sizeof d));
            ComPtr<ID3D11Resource> res;
            uav[i]->GetResource(&res);
            F(w, "resource", Snapshot(c, res.Get()));
            w.EndObject();
            uav[i]->Release();
        }
    w.EndArray();
}
inline float Half(unsigned short x)
{
    unsigned s = x >> 15, e = (x >> 10) & 31, m = x & 1023;
    float v = e == 0    ? std::ldexp(float(m), -24)
              : e == 31 ? (m ? NAN : INFINITY)
                        : std::ldexp(float(m + 1024), int(e) - 25);
    return s ? -v : v;
}
inline void Pixels(W &w, ID3D11DeviceContext *c)
{
    HWND win = GetForegroundWindow();
    POINT p{};
    RECT rc{};
    DWORD pid{};
    GetWindowThreadProcessId(win, &pid);
    w.Key("cursorSamples");
    w.StartArray();
    if (pid != GetCurrentProcessId() || !GetCursorPos(&p) || !ScreenToClient(win, &p) || !GetClientRect(win, &rc) ||
        rc.right <= 0 || rc.bottom <= 0)
    {
        w.EndArray();
        return;
    }
    ID3D11RenderTargetView *rt[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
    c->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rt, nullptr);
    ComPtr<ID3D11Device> dev;
    c->GetDevice(&dev);
    for (unsigned i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i)
        if (rt[i])
        {
            ComPtr<ID3D11Resource> r;
            rt[i]->GetResource(&r);
            D3D11_RENDER_TARGET_VIEW_DESC view{};
            rt[i]->GetDesc(&view);
            ComPtr<ID3D11Texture2D> tex;
            r.As(&tex);
            rt[i]->Release();
            if (!tex)
                continue;
            D3D11_TEXTURE2D_DESC d{};
            tex->GetDesc(&d);
            w.StartObject();
            F(w, "target", uint64_t(i));
            F(w, "format", int(view.Format));
            F(w, "resource", Hex((uintptr_t)r.Get()));
            if (d.SampleDesc.Count != 1 || view.ViewDimension != D3D11_RTV_DIMENSION_TEXTURE2D)
            {
                F(w, "status", "view_not_supported");
                w.EndObject();
                continue;
            }
            unsigned mip = view.Texture2D.MipSlice, width = std::max(1u, d.Width >> mip),
                     height = std::max(1u, d.Height >> mip);
            int x = int(double(p.x) * width / rc.right), y = int(double(p.y) * height / rc.bottom);
            F(w, "x", x);
            F(w, "y", y);
            F(w, "width", uint64_t(width));
            F(w, "height", uint64_t(height));
            if (x < 0 || y < 0 || x >= int(width) || y >= int(height))
            {
                F(w, "status", "outside");
                w.EndObject();
                continue;
            }
            auto sd = d;
            sd.Width = sd.Height = sd.ArraySize = sd.MipLevels = 1;
            sd.BindFlags = sd.MiscFlags = 0;
            sd.Usage = D3D11_USAGE_STAGING;
            sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ComPtr<ID3D11Texture2D> stage;
            HRESULT hr = dev->CreateTexture2D(&sd, nullptr, &stage);
            if (SUCCEEDED(hr))
            {
                D3D11_BOX box{UINT(x), UINT(y), 0, UINT(x + 1), UINT(y + 1), 1};
                c->CopySubresourceRegion(stage.Get(), 0, 0, 0, 0, tex.Get(), D3D11CalcSubresource(mip, 0, d.MipLevels),
                                         &box);
                D3D11_MAPPED_SUBRESOURCE m{};
                hr = c->Map(stage.Get(), 0, D3D11_MAP_READ, 0, &m);
                if (SUCCEEDED(hr))
                {
                    // Read exactly one texel of the staging format, never past the mapped row.
                    const unsigned n = std::min((BitsPerPixel(d.Format) + 7) / 8, unsigned(m.RowPitch));
                    F(w, "raw", Raw(m.pData, n));
                    if (view.Format == DXGI_FORMAT_R16G16B16A16_FLOAT && n >= 8)
                    {
                        w.Key("rgba");
                        w.StartArray();
                        for (int k = 0; k < 4; ++k)
                        {
                            float v = Half(((unsigned short *)m.pData)[k]);
                            if (std::isfinite(v))
                                w.Double(v);
                            else
                                w.String("nonfinite");
                        }
                        w.EndArray();
                    }
                    F(w, "status", "saved");
                    c->Unmap(stage.Get(), 0);
                }
                else
                    F(w, "status", "map_failed");
            }
            else
                F(w, "status", "staging_failed");
            F(w, "HRESULT", int(hr));
            w.EndObject();
        }
    w.EndArray();
}
inline void BeginCapture(const fs::path &dir)
{
    state = State{};
    state.dir = dir;
    fs::create_directories(dir / "payloads");
    fs::create_directories(dir / "shaders");
    state.events.open(dir / "events.jsonl");
    state.resources.open(dir / "resources.jsonl");
    state.active = true;
    if (!engineProfileJson.empty())
        Write(dir / "engine-profile.json", engineProfileJson.data(), engineProfileJson.size());
}
inline void BeginFrame(unsigned frame)
{
    state.frame = frame;
    state.snapshots.clear();
    for (auto &v : state.versions)
        ++v.second;
}
inline uint64_t BeforeDraw(ID3D11DeviceContext *c, const char *kind, const std::vector<uint64_t> &args)
{
    if (!state.active)
        return UINT64_MAX;
    if (state.event >= MaxEvents)
    {
        ++state.omissions;
        if (!state.eventLimitReached)
        {
            state.eventLimitReached = true;
            state.events << "{\"phase\":\"omission\",\"reason\":\"event_limit\",\"limit\":" << MaxEvents << "}\n";
        }
        return UINT64_MAX;
    }
    auto id = state.event++;
    rapidjson::StringBuffer b;
    W w(b);
    w.StartObject();
    F(w, "id", id);
    F(w, "phase", "before");
    F(w, "frame", uint64_t(state.frame));
    F(w, "kind", kind);
    LARGE_INTEGER t{};
    QueryPerformanceCounter(&t);
    F(w, "qpc", uint64_t(t.QuadPart));
    w.Key("args");
    w.StartArray();
    for (auto v : args)
        w.Uint64(v);
    w.EndArray();
    Stack(w);
    Pipeline(w, c);
    Pixels(w, c);
    w.EndObject();
    state.events << b.GetString() << '\n';
    return id;
}
inline void AfterDraw(ID3D11DeviceContext *c, uint64_t id)
{
    if (!state.active || id == UINT64_MAX)
        return;
    ID3D11RenderTargetView *rt[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
    ComPtr<ID3D11DepthStencilView> ds;
    c->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rt, &ds);
    for (auto v : rt)
        if (v)
        {
            ComPtr<ID3D11Resource> r;
            v->GetResource(&r);
            MarkWritten(r.Get());
            v->Release();
        }
    if (ds)
    {
        ComPtr<ID3D11Resource> r;
        ds->GetResource(&r);
        MarkWritten(r.Get());
    }
    const UINT uavSlots = UavSlots(c);
    ID3D11UnorderedAccessView *guav[MaxUavSlots]{};
    c->OMGetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, uavSlots, guav);
    for (auto v : guav)
        if (v)
        {
            ComPtr<ID3D11Resource> r;
            v->GetResource(&r);
            MarkWritten(r.Get());
            v->Release();
        }
    ID3D11UnorderedAccessView *uav[MaxUavSlots]{};
    c->CSGetUnorderedAccessViews(0, uavSlots, uav);
    for (auto v : uav)
        if (v)
        {
            ComPtr<ID3D11Resource> r;
            v->GetResource(&r);
            MarkWritten(r.Get());
            v->Release();
        }
    rapidjson::StringBuffer b;
    W w(b);
    w.StartObject();
    F(w, "id", id);
    F(w, "phase", "after");
    F(w, "frame", uint64_t(state.frame));
    LARGE_INTEGER t{};
    QueryPerformanceCounter(&t);
    F(w, "qpc", uint64_t(t.QuadPart));
    Pixels(w, c);
    w.EndObject();
    state.events << b.GetString() << '\n';
}
inline void EndCapture()
{
    if (!state.active)
        return;
    state.active = false;
    state.events.close();
    state.resources.close();
    rapidjson::StringBuffer b;
    W w(b);
    w.StartObject();
    F(w, "tool", "ReSourceGraphicsDebug");
    F(w, "schema", 1);
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    F(w, "qpcFrequency", uint64_t(frequency.QuadPart));
    F(w, "events", state.event);
    F(w, "frames", uint64_t(state.frame + 1));
    F(w, "payloadBytes", state.payloadBytes);
    F(w, "payloadBudget", MaxPayload);
    F(w, "eventLimit", MaxEvents);
    F(w, "eventLimitReached", state.eventLimitReached);
    F(w, "omissions", state.omissions);
    F(w, "scope", "D3D11 immediate-context state and bounded resource readback; not a replay debugger");
    F(w, "limitations",
      "Texture1D/3D and MSAA payloads omitted; shader bytecode requires observed creation; "
      "CPU timings include capture overhead; output resource versions require write hooks; "
      "cursor coordinates scale client area to each target");
    w.EndObject();
    Write(state.dir / "manifest.json", b.GetString(), b.GetSize());
    std::ofstream h(state.dir / "report.html");
    h << "<!doctype html><meta charset=utf-8><title>ReSourceGraphicsDebug</title>"
         "<style>body{background:#15191f;color:#ddd;font:14px monospace}input{width:90%}"
         "pre{white-space:pre-wrap}button{margin:3px}</style>"
         "<h1>ReSourceGraphicsDebug</h1>"
         "<p>Full bound state, resource snapshots, shader identities and multi-target HDR cursor samples. "
         "Payload omissions are explicit in resources.jsonl.</p>"
         "<input id=f placeholder='Filter kind, shader pointer, debug name, slot, resource...'>"
         "<div id=list></div><pre id=detail></pre><script>const rows=[";
    // The report embeds the "before" events, streamed back from disk so they are never held
    // twice in game memory.
    std::ifstream events(state.dir / "events.jsonl");
    bool first = true;
    for (std::string line; std::getline(events, line);)
    {
        if (line.find("\"phase\":\"before\"") == std::string::npos)
            continue;
        if (!first)
            h << ',';
        first = false;
        size_t from = 0;
        for (size_t at; (at = line.find('<', from)) != std::string::npos; from = at + 1)
            h.write(line.data() + from, at - from) << "\\u003c"; // keeps "</script>" inert
        h.write(line.data() + from, line.size() - from);
    }
    // Each row's search text is built once, not on every filter keystroke.
    h << "];const list=document.querySelector('#list'),d=document.querySelector('#detail');"
         "const text=rows.map(x=>JSON.stringify(x).toLowerCase());"
         "function show(){list.replaceChildren();let q=document.querySelector('#f').value.toLowerCase();"
         "rows.forEach((x,i)=>{if(q&&!text[i].includes(q))return;let b=document.createElement('button');"
         "b.textContent='Frame '+x.frame+' / '+x.id+' '+x.kind;"
         "b.onclick=()=>d.textContent=JSON.stringify(x,null,2);list.append(b)})}"
         "document.querySelector('#f').oninput=show;show()</script>";
}
} // namespace rsgd
