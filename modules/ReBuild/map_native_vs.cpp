#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/map_native_shader.hpp"
#include "foundation/map_parallel.hpp"
#include "formats/settings.hpp"
#include "engine/shader_compile_cache.hpp"
#include "foundation/load_trace.hpp"
#include "foundation/model_material_indexed.hpp"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <future>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <typeinfo>
#include <unordered_map>
#include <vector>

#pragma comment(lib, "d3dcompiler.lib")

namespace rsr::map
{
namespace
{
using Microsoft::WRL::ComPtr;

struct VertexConstants
{
    float cameraOrigin[4];
    float lightmapSize[4];
    float nativeTime[4]; // c_gameTime, c_gameTimeLastFrame, displacement enable, 0
};

// asm7 15526500880821791473 VS 181-197 packs UV and lightmap texels into o0,
// raises RGB to 2.2 while preserving alpha in o1, and writes position to o2.
// PS 394 adds cb2[0].yzw to v2 to recover absolute world coordinates.
// PS 473-479 applies the 1024 clamp itself when normalizing lightmap texels.
// Undo the editor's vertex sentinels before interpolation. Water depth in
// weights.y is independent of color alpha and neither replaces nor scales it.
constexpr char vertexSource[] = R"(
cbuffer NativeFrameVS:register(b12){ float4 cameraOrigin; float4 lightmapSize; float4 nativeTime; };
#ifdef RSR_DISP
// Game VS vertex displacement (asm6 VS6 10648327934376715695:274-341, VS19 3737361278506723113,
// VS21 765054335060626970, VS22 8072988584063056204): scrolling BC4 noise at LOD 0, signed by
// 2r-1, scaled by c_vertexDisplacementScale (and COLOR.a), added along a world direction (or the
// normal) to the undisplaced world position. UV record N = (angle, scale.x, half2 pivot, scale.y,
// translate.xy) at its CBufUberStatic byte offset; reads come from the material's raw uber buffer.
cbuffer NativeUberVS:register(b13){ float4 rsrUber[RSR_UBER_REGS]; };
Texture2D rsrDisp:register(t32); Texture2D rsrDist1:register(t33); Texture2D rsrDist2:register(t34);
SamplerState rsrWrap:register(s12);
float rsrU(uint o){ return rsrUber[o>>4][(o>>2)&3]; }
float2 rsrAnim(uint r,float2 q,float t){
    uint pk=asuint(rsrU(r+8));
    float2 pv=float2(f16tof32(pk>>16),f16tof32(pk&0xffff));
    float2 d=q-pv+float2(rsrU(r+16),rsrU(r+20))*t;
    float s,c; sincos(rsrU(r),s,c);
    return pv+float2(rsrU(r+4),rsrU(r+12))*float2(c*d.x-s*d.y,s*d.x+c*d.y);
}
float3 rsrDisplace(float3 w,float3 n,float2 uv,float2 uv2,float a){
    float t=nativeTime.x;
    float2 q=RSR_DISP_WORLD ? float2(w.x,-w.y) : (RSR_DISP_UV2 ? uv2 : uv);
#if RSR_DISP_MATRIX
    // Matrix record (676798828129451867 VS: dp2 v4.xy, cb0[6].xy / cb0[6].zw; mad cb0[7].xy*gameTime).
    float2 duv=float2(dot(q,float2(rsrU(RSR_DISP_REC),rsrU(RSR_DISP_REC+4))),
                      dot(q,float2(rsrU(RSR_DISP_REC+8),rsrU(RSR_DISP_REC+12))))
        +float2(rsrU(RSR_DISP_REC+16),rsrU(RSR_DISP_REC+20))*t;
#else
    float2 duv=rsrAnim(RSR_DISP_REC,q,t);
#endif
#if RSR_DIST_MAPS>0
    float2 auv=rsrAnim(RSR_DIST_REC,uv,t);
    float2 dd=(2*rsrDist1.SampleLevel(rsrWrap,auv,0).xy-1)*float2(rsrU(RSR_DIST1_I),rsrU(RSR_DIST1_I+4));
#if RSR_DIST_MAPS>1
    dd+=(2*rsrDist2.SampleLevel(rsrWrap,auv,0).xy-1)*float2(rsrU(RSR_DIST2_I),rsrU(RSR_DIST2_I+4));
#endif
    duv+=dd*cos(rsrU(RSR_DISP_REC))*float2(rsrU(RSR_DISP_REC+4),rsrU(RSR_DISP_REC+12));
#endif
    float amt=(2*rsrDisp.SampleLevel(rsrWrap,duv,0).x-1)*rsrU(RSR_DISP_SCALE)*(RSR_DISP_ALPHA ? a : 1);
#if RSR_DISP_NORMAL
    float3 dir=n*rsqrt(max(dot(n,n),1e-20));
#else
    float3 dir=float3(rsrU(RSR_DISP_DIR),rsrU(RSR_DISP_DIR+4),rsrU(RSR_DISP_DIR+8));
#endif
    return w+dir*(amt*nativeTime.z);
}
#endif
struct NativeVertex {
    float4 clip:SV_Position;
    float3 world:TEXCOORD0;
    float3 relative:TEXCOORD1;
    float3 normal:NORMAL;
    float2 uv:TEXCOORD2;
    float2 lightmap:TEXCOORD3;
    float4 tint:COLOR;
    float3 rest:TEXCOORD4; // undisplaced position: the game tangent frame is the rest-pose one
    float2 uv2:TEXCOORD5; // model VG uv2 (prop tangent stream), zero elsewhere
    nointerpolation uint record:TEXCOORD6; // probe lighting record index (instance extra.y), 0 = sky record
};
NativeVertex nativeVertexFromEditor(Out v,bool modelColour,float2 uv2){
    NativeVertex o;
    o.clip=v.position;
    o.world=v.world;
    o.rest=v.world;
#ifdef RSR_DISP
    // Displaced in world (camera-relative axes) after the object transform, before projection;
    // editorProject is the editor vs() projection, so rest and displaced vertices never diverge.
    o.world=rsrDisplace(v.world,v.normal,v.uv,uv2,v.weights.x);
    o.clip=editorProject(o.world);
#endif
    o.relative=o.world-cameraOrigin.xyz;
    o.normal=v.normal;
    o.uv=v.uv;
    o.lightmap=v.weights.z<-.5 ? (-1-v.weights.zw)*lightmapSize.xy : float2(0,0);
    // World vertices carry 2+colour; instanced model vertices carry the raw RMDL colour. Both are gamma-encoded like
    // the game COLOR input.
    o.tint.rgb=v.color.r>1.5 ? pow(saturate(v.color-2),2.2)
               : (modelColour ? pow(saturate(v.color),2.2) : float3(1,1,1));
    o.tint.a=v.weights.x;
    o.uv2=uv2;
    o.record=0;
    return o;
}
// Second mesh UV set of a non-instanced editor vertex (game VS TEXCOORD2 -> PS TEXCOORD1.zw: scrolling
// emissive/detail layers, distortion and displacement UVs). Editor sources whose In carries it define
// RSR_EDITOR_UV2(v) before this code; others have none and pass zero.
#ifndef RSR_EDITOR_UV2
#define RSR_EDITOR_UV2(v) float2(0,0)
#endif
NativeVertex nvs(In v){return nativeVertexFromEditor(vs(v),false,RSR_EDITOR_UV2(v));}
NativeVertex nvsi(InstIn v,float2 uv2:TEXCOORD1){NativeVertex o=nativeVertexFromEditor(vsinstanced(v),true,uv2);
    o.record=asuint(v.extra.y);return o;}
)";

// The same VS (229-249) decodes a tangent angle and uses bit 31 for the sign
// of cross(N,T). Editor vertices only carry normals, so recover the signed
// frame from the triangle UV derivatives, including mirrored UV islands.
constexpr char unitSource[] = R"(
float3 nativeUnit(float3 v,float3 fallback){
    float len2=dot(v,v);
    return len2>1e-20 && len2<3.4e38 ? v*rsqrt(max(len2,1e-20)) : fallback;
}
)";
constexpr char geometrySource[] = R"(
[maxvertexcount(3)]
void ngs(triangle NativeVertex vertices[3],inout TriangleStream<NativeOutput> stream){
    float3 e1=vertices[1].rest-vertices[0].rest;
    float3 e2=vertices[2].rest-vertices[0].rest;
    float2 d1=vertices[1].uv-vertices[0].uv;
    float2 d2=vertices[2].uv-vertices[0].uv;
    float det=d1.x*d2.y-d1.y*d2.x;
    float3 face=cross(e1,e2);
    // Test the angle, not just the UV area. A tiny but well-conditioned
    // island is usable, while almost parallel UV edges amplify roundoff.
    bool valid=det*det>1e-12*dot(d1,d1)*dot(d2,d2) && dot(face,face)>1e-20;
    float orientation=valid ? (det<0 ? -1 : 1) : 0;
    float3 dpdu=(e1*d2.y-e2*d1.y)*orientation;
    float3 dpdv=(e2*d1.x-e1*d2.x)*orientation;
    float3 faceNormal=nativeUnit(face,float3(0,0,1));
    // One fallback axis per triangle: per-vertex switching could give antiparallel tangents that interpolate through
    // zero.
    float3 axis=abs(faceNormal.z)<.9 ? float3(0,0,1) : float3(0,1,0);
    [unroll] for(int i=0;i<3;++i){
        NativeVertex v=vertices[i];
        float3 n=nativeUnit(v.normal,faceNormal);
        float3 fallbackT=nativeUnit(cross(axis,n),nativeUnit(cross(float3(1,0,0),n),float3(0,1,0)));
        float3 b=nativeUnit(cross(n,dpdu),cross(n,fallbackT));
        float3 t=cross(b,n);
        b*=dot(b,dpdv)<0 ? -1 : 1;
        stream.Append(nativeEmit(v,n,t,b));
    }
}
)";

// VS-only variant: the frame comes from a per-vertex TANGENT stream (NativeTangent, object space)
// built on the CPU with the GS math, so no GS runs. Same construction as ngs: b=unit(N x dP/du),
// t=b x N, b flipped by the stored sign; w=0 (degenerate UVs, or no stream bound) takes the GS
// fallback axis. Tangents are transformed like the editor transforms positions (instance rows,
// then the selection pivot transform); a mirroring transform flips the stored sign.
constexpr char tangentSource[] = R"(
NativeOutput nativeFromTangent(NativeVertex v,float3 dpdu,float sgn){
    float3 n=nativeUnit(v.normal,float3(0,0,1));
    float3 axis=abs(n.z)<.9 ? float3(0,0,1) : float3(0,1,0);
    float3 fallbackT=nativeUnit(cross(axis,n),nativeUnit(cross(float3(1,0,0),n),float3(0,1,0)));
    float3 b=nativeUnit(cross(n,dpdu),cross(n,fallbackT));
    float3 t=cross(b,n);
    b*=sgn<0 ? -1 : 1;
    return nativeEmit(v,n,t,b);
}
void nativeSelectionTangent(float selected,inout float3 d,inout float s){
    if(pivotActive.w>0 && selected>0){
        float3x3 m=float3x3(transformX.xyz,transformY.xyz,transformZ.xyz);
        d=mul(m,d);
        s*=determinant(m)<0 ? -1 : 1;
    }
}
NativeOutput nvt(In i,float4 tangent:TANGENT){
    float s=tangent.w;
    float3 d=s!=0 ? tangent.xyz : float3(0,0,0);
    nativeSelectionTangent(i.selected,d,s);
    return nativeFromTangent(nativeVertexFromEditor(vs(i),false,RSR_EDITOR_UV2(i)),d,s);
}
NativeOutput nvti(InstIn i,float4 tangent:TANGENT,float2 uv2:TEXCOORD1){
    float s=tangent.w;
    float3 d=s!=0 ? tangent.xyz : float3(0,0,0);
    float3x3 m=float3x3(i.row0.xyz,i.row1.xyz,i.row2.xyz);
    d=mul(m,d);
    s*=determinant(m)<0 ? -1 : 1;
    nativeSelectionTangent(i.extra.x,d,s);
    NativeVertex nv=nativeVertexFromEditor(vsinstanced(i),true,uv2);
    nv.record=asuint(i.extra.y);
    return nativeFromTangent(nv,d,s);
}
)";

bool matches(const std::string &semantic, const char *name)
{
    return _stricmp(semantic.c_str(), name) == 0;
}

// Build a four-lane value before selecting the declared width. Mask lanes
// describe register packing, so even TEXCOORD5.zw takes the first two lanes.
const char *valueFor(const NativeShaderSignatureElement &e)
{
    if (matches(e.semantic, "SV_Position"))
        return "v.clip";
    if (matches(e.semantic, "NORMAL"))
        return "float4(n,0)";
    if (matches(e.semantic, "TANGENT"))
        return "float4(t,0)";
    if (matches(e.semantic, "BINORMAL"))
        return "float4(b,0)";
    if (matches(e.semantic, "TEXCOORD"))
    {
        switch (e.index)
        {
        case 0:
            return "float4(v.uv,0,0)";
        case 1:
            return "float4(v.uv2,0,0)"; // bd239058aeaa766c VS: o0.zw=TEXCOORD2 input (VG uv2)
        case 3:
            return "v.tint";
        case 4:
            return "float4(v.relative,0)";
        case 5:
            return "float4(v.lightmap,0,0)"; // asm6 13302628435280156762 VS 242-243 uses o5.xy
        // asm7 VS 250-263 projects the previous frame. For a static preview
        // current clip gives zero velocity (asm6 10101769237052759022 PS 1039-1045).
        case 6:
            return "v.clip";
        }
    }
    // Probe-indexed PS variants (model_material_indexed.hpp): flat lighting record index.
    if (matches(e.semantic, kIndexedRecordSemantic))
        return "uint4(v.record,0,0,0)";
    return "uint4(0,0,0,0)"; // Includes CUBEMAP_ID (first probe).
}

// asm6 1340367927132092126 PS 262 has SV_IsFrontFace after SV_Position.
// The rasterizer generates it, so it is absent from the paired VS output.
bool rasterizerInput(const NativeShaderSignatureElement &e)
{
    return matches(e.semantic, "SV_IsFrontFace") || matches(e.semantic, "SV_SampleIndex") ||
           matches(e.semantic, "SV_Coverage");
}

using Signature = std::vector<NativeShaderSignatureElement>;

Signature geometryOutputs(const NativeShaderInfo &info)
{
    Signature outputs = info.inputs;
    std::erase_if(outputs, rasterizerInput);
    // FXC packs adjacent float2 fields TEXCOORD0.xy and TEXCOORD5.zw
    // into one register. Preserve the lane order even for unsorted inputs.
    std::sort(outputs.begin(), outputs.end(), [](const auto &a, const auto &b) {
        return a.reg != b.reg ? a.reg < b.reg : std::countr_zero(a.mask) < std::countr_zero(b.mask);
    });
    return outputs;
}

std::string outputShader(const Signature &outputs)
{
    std::string fields = "\nstruct NativeOutput {\n", writes;
    bool position = false;
    unsigned field = 0;
    for (const auto &e : outputs)
    {
        if (e.semantic.empty() ||
            e.semantic.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") !=
                std::string::npos ||
            !e.mask || e.mask > 15)
            throw std::runtime_error("Invalid native shader semantic or mask");
        position |= matches(e.semantic, "SV_Position");
        const char *type;
        switch (e.component)
        {
        case D3D_REGISTER_COMPONENT_FLOAT32:
            type = "float";
            break;
        case D3D_REGISTER_COMPONENT_UINT32:
            type = "nointerpolation uint";
            break;
        case D3D_REGISTER_COMPONENT_SINT32:
            type = "nointerpolation int";
            break;
        default:
            throw std::runtime_error("Unsupported component type for " + e.semantic);
        }
        std::string name = "f" + std::to_string(field++);
        int width = std::popcount(e.mask);
        fields += type;
        if (width > 1)
            fields += std::to_string(width);
        fields += " " + name + ":" + e.semantic + std::to_string(e.index) + ";\n";
        writes += "o." + name + "=" + valueFor(e) + "." + std::string("xyzw", width) + ";\n";
    }
    if (!position)
        throw std::runtime_error("Native shader signature lacks SV_Position");
    return unitSource + fields +
           "};\nNativeOutput nativeEmit(NativeVertex v,float3 n,float3 t,float3 b){\nNativeOutput o;\n" + writes +
           "return o;\n}\n";
}

ComPtr<ID3DBlob> compileStage(const std::string &source, const char *entry, const char *target,
                              const D3D_SHADER_MACRO *defines = nullptr)
{
    ComPtr<ID3DBlob> code, errors;
    if (FAILED(rsr::compile_shader_cached(source.data(), source.size(), "map_native_vs", defines, nullptr, entry,
                                          target, D3DCOMPILE_ENABLE_STRICTNESS, 0, &code, &errors)))
    {
        throw std::runtime_error(
            std::string(entry) + " compilation failed: " +
            (errors ? static_cast<const char *>(errors->GetBufferPointer()) : "unknown compiler error"));
    }
    return code;
}

void verifySignature(ID3DBlob *code, const Signature &outputs)
{
    ComPtr<ID3D11ShaderReflection> reflection;
    if (FAILED(D3DReflect(code->GetBufferPointer(), code->GetBufferSize(), IID_PPV_ARGS(&reflection))))
        throw std::runtime_error("Native stage reflection failed");
    D3D11_SHADER_DESC desc{};
    if (FAILED(reflection->GetDesc(&desc)))
        throw std::runtime_error("Cannot read native GS description");
    if (desc.OutputParameters != outputs.size())
        throw std::runtime_error("Native GS expected " + std::to_string(outputs.size()) + " outputs, got " +
                                 std::to_string(desc.OutputParameters));
    for (UINT i = 0; i < desc.OutputParameters; ++i)
    {
        const auto &e = outputs[i];
        D3D11_SIGNATURE_PARAMETER_DESC d{};
        if (FAILED(reflection->GetOutputParameterDesc(i, &d)) || !d.SemanticName)
            throw std::runtime_error("Cannot reflect native GS output " + std::to_string(i));
        if (!matches(e.semantic, d.SemanticName) || e.index != d.SemanticIndex || e.reg != d.Register ||
            e.mask != d.Mask || e.component != unsigned(d.ComponentType))
        {
            auto describe = [](std::string semantic, unsigned index, unsigned reg, unsigned mask, unsigned component) {
                return semantic + std::to_string(index) + " register " + std::to_string(reg) + " mask " +
                       std::to_string(mask) + " type " + std::to_string(component);
            };
            throw std::runtime_error("Native GS expected " + describe(e.semantic, e.index, e.reg, e.mask, e.component) +
                                     ", got " +
                                     describe(d.SemanticName, d.SemanticIndex, d.Register, d.Mask, d.ComponentType));
        }
    }
}
} // namespace

namespace
{
// Process-wide pool for D3DCompile + Create*Shader, shared by every NativeVertexStages (one per
// canvas) so concurrent canvases neither oversubscribe the CPU nor compile a stage twice. D3DCompile
// is thread-safe and the editor device is free-threaded (assets are created on workers too), so
// stages never compile on the render thread. Jobs run FIFO; a stage a draw is waiting for jumps the
// queue (urgent submit or promote), so on-screen surfaces get their shaders first.
class CompilePool
{
  public:
    // Shared while any owner lives; the last owner joins the workers.
    static std::shared_ptr<CompilePool> acquire()
    {
        static std::mutex m;
        static std::weak_ptr<CompilePool> shared;
        std::lock_guard lock(m);
        auto pool = shared.lock();
        if (!pool)
        {
            pool = std::make_shared<CompilePool>();
            shared = pool;
        }
        return pool;
    }
    CompilePool()
    {
        // Affinity-aware CPU count; one core stays with the submitting UI/render thread.
        const unsigned cpus = std::max(1u, map_available_cpus());
        const unsigned count = cpus > 2 ? cpus - 1 : 1u;
        threads_.reserve(count);
        // A thread that fails to start must not leave joinable threads behind in a throwing constructor
        // (std::terminate): keep the workers that did start; only fail when none started.
        for (unsigned i = 0; i < count; ++i)
        {
            try
            {
                threads_.emplace_back([this] { run(); });
            }
            catch (...)
            {
                if (threads_.empty())
                    throw;
                break;
            }
        }
    }
    ~CompilePool()
    {
        {
            std::lock_guard lock(mutex_);
            stop_ = true;
            queue_.clear();
        }
        cv_.notify_all();
        for (auto &t : threads_)
            t.join();
    }
    // owner_jobs counts the submitter's unfinished jobs (per canvas readiness); it drops after the result is stored.
    template <class F>
    auto submit(F f, bool urgent, std::uint64_t &id, std::shared_ptr<std::atomic<int>> owner_jobs)
        -> std::future<decltype(f())>
    {
        auto task = std::make_shared<std::packaged_task<decltype(f())()>>(std::move(f));
        auto future = task->get_future();
        ++pending_;
        if (owner_jobs)
            ++*owner_jobs;
        {
            std::lock_guard lock(mutex_);
            id = ++next_id_;
            Job job{id, [this, task, owner_jobs] {
                        const auto start = std::chrono::steady_clock::now();
                        (*task)();
                        if (owner_jobs)
                            --*owner_jobs;
                        busy_us_ += std::uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                                                      std::chrono::steady_clock::now() - start)
                                                      .count());
                        const auto done = ++done_;
                        // Load-trace summary each time the pool drains (warm-up accounting: stages built so far, worker
                        // CPU time).
                        if (--pending_ == 0)
                            rsr::load_trace("native-vs: pool idle, " + std::to_string(done) + " stages built, " +
                                            std::to_string(busy_us_.load() / 1000) + " ms worker time; " +
                                            rsr::shader_cache_stats());
                    }};
            if (urgent)
                queue_.push_front(std::move(job));
            else
                queue_.push_back(std::move(job));
        }
        cv_.notify_one();
        return future;
    }
    // Moves a queued job to the front (no-op once a worker has taken it).
    void promote(std::uint64_t id)
    {
        std::lock_guard lock(mutex_);
        if (!queue_.empty() && queue_.front().id == id)
            return;
        const auto it = std::find_if(queue_.begin(), queue_.end(), [&](const Job &j) { return j.id == id; });
        if (it == queue_.end())
            return;
        Job job = std::move(*it);
        queue_.erase(it);
        queue_.push_front(std::move(job));
    }
    bool pending() const { return pending_.load() > 0; }

    // Identical bytecode yields one shader object per device (DXBC carries its own content hash).
    template <class T, class Create> ComPtr<T> shared(ID3D11Device *device, ID3DBlob *code, Create create)
    {
        const auto *p = static_cast<const unsigned char *>(code->GetBufferPointer());
        const std::size_t n = code->GetBufferSize();
        std::string key(reinterpret_cast<const char *>(&device), sizeof device);
        key += typeid(T).name();
        if (n >= 20 && std::memcmp(p, "DXBC", 4) == 0)
            key.append(reinterpret_cast<const char *>(p) + 4, 16);
        else
            key.append(reinterpret_cast<const char *>(p), n);
        key.append(reinterpret_cast<const char *>(&n), sizeof n);
        {
            std::lock_guard lock(objects_mutex_);
            if (auto it = objects_.find(key); it != objects_.end())
            {
                ComPtr<T> out;
                it->second.As(&out);
                if (out)
                    return out;
            }
        }
        ComPtr<T> out;
        if (FAILED(create(p, n, out.GetAddressOf())) || !out)
            return nullptr;
        std::lock_guard lock(objects_mutex_);
        auto [it, inserted] = objects_.try_emplace(key, out);
        if (!inserted)
        {
            ComPtr<T> existing;
            it->second.As(&existing);
            if (existing)
                return existing;
        }
        return out;
    }

  private:
    struct Job
    {
        std::uint64_t id;
        std::function<void()> run;
    };
    void run()
    {
        for (;;)
        {
            std::function<void()> job;
            {
                std::unique_lock lock(mutex_);
                cv_.wait(lock, [&] { return stop_ || !queue_.empty(); });
                if (stop_)
                    return;
                job = std::move(queue_.front().run);
                queue_.pop_front();
            }
            job();
        }
    }
    std::mutex mutex_, objects_mutex_;
    std::condition_variable cv_;
    std::deque<Job> queue_;
    std::vector<std::thread> threads_;
    std::unordered_map<std::string, ComPtr<IUnknown>> objects_;
    std::atomic<int> pending_{0};
    std::atomic<std::uint64_t> busy_us_{0}, done_{0};
    std::uint64_t next_id_ = 0;
    bool stop_ = false;
};

bool envFlag(const char *name)
{
    const char *value = rsr::env_setting(name);
    return value && *value && *value != '0';
}
} // namespace

struct NativeVertexStages::Impl
{
    enum class State
    {
        ready,
        pending,
        failed
    };
    template <class T> struct Built
    {
        ComPtr<T> shader;
        std::string failure;
    };

    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11Buffer> constants;
    std::shared_ptr<const std::string> source;
    std::string error;
    bool async = true;

    // A stage compiles once on the pool; its result (shader or cached failure) is adopted by the
    // render thread on the first ensure() after the worker finishes.
    template <class T> struct Stage
    {
        ComPtr<T> shader;
        std::string failure;
        std::future<Built<T>> job;
        std::uint64_t id = 0;

        // makeBuild() is only called when the compile is launched, so ready stages cost nothing.
        // urgent: a draw is waiting for this stage, so it is compiled before queued warm-up work.
        template <class MakeBuild> State ensure(Impl &owner, MakeBuild makeBuild, bool urgent = false)
        {
            if (shader)
                return State::ready;
            if (!failure.empty())
                return State::failed;
            if (!job.valid())
            {
                auto task = [build = makeBuild()]() -> Built<T> {
                    Built<T> out;
                    try
                    {
                        build(out.shader.GetAddressOf());
                    }
                    catch (const std::exception &e)
                    {
                        out.shader.Reset();
                        out.failure = e.what();
                    }
                    catch (...)
                    {
                        out.shader.Reset();
                        out.failure = "Native shader stage setup failed";
                    }
                    if (!out.shader && out.failure.empty())
                        out.failure = "Native shader stage was not created";
                    return out;
                };
                if (!owner.async || !owner.pool)
                {
                    auto out = task();
                    shader = std::move(out.shader);
                    failure = std::move(out.failure);
                    return shader ? State::ready : State::failed;
                }
                job = owner.pool->submit(std::move(task), urgent, id, owner.jobs);
            }
            if (job.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            {
                if (urgent)
                    owner.pool->promote(id);
                return State::pending;
            }
            auto out = job.get();
            shader = std::move(out.shader);
            failure = std::move(out.failure);
            return shader ? State::ready : State::failed;
        }
    };
    Stage<ID3D11VertexShader> vertex[2];
    // Displacement variants, keyed by (instanced ? 'i' : 'n') + NativeDisplacement::key. A failed or
    // still-compiling variant draws with the plain VS instead (rest pose).
    std::unordered_map<std::string, Stage<ID3D11VertexShader>> displaced;
    std::unordered_map<std::string, Stage<ID3D11GeometryShader>> geometry;
    // VS-only variants, keyed by instanced + displacement key + signature key.
    std::unordered_map<std::string, Stage<ID3D11VertexShader>> tangent;
    struct TangentKeys
    {
        std::string info_key, displacement_key;
        std::array<Stage<ID3D11VertexShader> *, 4> stage{};
    };
    std::unordered_map<const NativeShaderInfo *, TangentKeys> tangent_keys;
    ComPtr<ID3D11SamplerState> wrap;
    bool displacement = true, force_vs_only = false;
    std::string displacement_error;
    // This canvas's unfinished pool jobs (the pool itself is shared between canvases).
    std::shared_ptr<std::atomic<int>> jobs = std::make_shared<std::atomic<int>>(0);
    // Signatures whose VS-only stages were prepared: the GS-path fallback stages are compiled only if
    // a rest-pose VS-only stage fails, and that is resolved while loading (pending() stays true).
    // value: info + instancing modes prepared (bit 0 = per-vertex, bit 1 = instanced)
    std::unordered_map<std::string, std::pair<NativeShaderInfo, unsigned>> watched;
    std::shared_ptr<CompilePool> pool; // last: released (and joined by its last owner) before the stages
    // Creates through the pool's per-device dedupe when there is one (identical bytecode, one object).
    template <class T, class Create>
    static ComPtr<T> createShader(CompilePool *pool, ID3D11Device *device, ID3DBlob *code, Create create)
    {
        if (pool)
            return pool->shared<T>(device, code, create);
        ComPtr<T> out;
        if (FAILED(create(static_cast<const unsigned char *>(code->GetBufferPointer()), code->GetBufferSize(),
                          out.GetAddressOf())))
            return nullptr;
        return out;
    }

    Impl(ID3D11Device *d, std::string_view editor) : device(d)
    {
        auto text = std::make_shared<std::string>(editor);
        *text += vertexSource;
        source = std::move(text);
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = sizeof(VertexConstants);
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        const VertexConstants initial{};
        D3D11_SUBRESOURCE_DATA data{&initial, 0, 0};
        if (!device || FAILED(device->CreateBuffer(&desc, &data, &constants)))
            error = "Cannot create native VS frame buffer";
        // Displacement UVs are unbounded (world position * 0.0005 + scroll), so wrap is required.
        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
        if (device)
            device->CreateSamplerState(&sd, &wrap);
        // A single-threaded device cannot create shaders off the render thread.
        async = device && !(device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED) &&
                !envFlag("RSR_NATIVE_SYNC_COMPILE");
        // Diagnostic: draw every native surface with the VS-only stage (tangent stream absent means
        // the fallback frame), to measure the cost of the GS path on any map.
        force_vs_only = envFlag("RSR_NATIVE_FORCE_VS_ONLY");
        if (async)
            pool = CompilePool::acquire();
    }

    static std::vector<std::string> displacementValues(const NativeDisplacement &d)
    {
        const auto n = [](unsigned v) {
            return std::to_string(v);
        };
        return {n(d.uber_registers),   n(d.world_uv),     n(d.normal_direction), n(d.vertex_alpha),
                n(d.disp_record),      n(d.dist_record),  n(d.distortion_maps),  n(d.scale_offset),
                n(d.direction_offset), n(d.dist1_offset), n(d.dist2_offset),     n(d.matrix_uv),
                n(d.second_uv)};
    }
    // Compiles entry from source(+extra) with optional displacement macros; checks the outputs when given.
    auto vertexBuild(std::string entry, std::string extra, const NativeDisplacement *d, Signature outputs = {})
    {
        std::vector<std::string> values;
        if (d)
            values = displacementValues(*d);
        return [device = device, pool = pool.get(), source = source, entry = std::move(entry), extra = std::move(extra),
                values = std::move(values), outputs = std::move(outputs)](ID3D11VertexShader **out) {
            std::vector<D3D_SHADER_MACRO> macros;
            if (!values.empty())
            {
                const char *names[] = {"RSR_UBER_REGS", "RSR_DISP_WORLD", "RSR_DISP_NORMAL", "RSR_DISP_ALPHA",
                                       "RSR_DISP_REC",  "RSR_DIST_REC",   "RSR_DIST_MAPS",   "RSR_DISP_SCALE",
                                       "RSR_DISP_DIR",  "RSR_DIST1_I",    "RSR_DIST2_I",     "RSR_DISP_MATRIX",
                                       "RSR_DISP_UV2"};
                macros.push_back({"RSR_DISP", "1"});
                for (std::size_t k = 0; k < values.size(); ++k)
                    macros.push_back({names[k], values[k].c_str()});
            }
            macros.push_back({nullptr, nullptr});
            auto code = compileStage(extra.empty() ? *source : *source + extra, entry.c_str(), "vs_5_0", macros.data());
            if (!outputs.empty())
                verifySignature(code.Get(), outputs);
            auto shader = createShader<ID3D11VertexShader>(pool, device.Get(), code.Get(),
                                                           [&](const void *p, std::size_t n, ID3D11VertexShader **o) {
                                                               return device->CreateVertexShader(p, n, nullptr, o);
                                                           });
            if (!shader)
                throw std::runtime_error("Cannot create native VS " + entry);
            *out = shader.Detach();
        };
    }

    bool displacementActive(const NativeDisplacement &d) const { return d.enabled && displacement && wrap; }

    ID3D11VertexShader *displacedVertex(const NativeDisplacement &d, bool instanced, bool urgent = false)
    {
        if (!displacementActive(d))
            return nullptr;
        auto &stage = displaced[std::string(instanced ? "i" : "n") + d.key];
        const State state =
            stage.ensure(*this, [&] { return vertexBuild(instanced ? "nvsi" : "nvs", "", &d); }, urgent);
        if (state == State::failed && displacement_error != stage.failure)
        {
            displacement_error = stage.failure;
            OutputDebugStringA(
                ("[native-vs] displacement variant failed, using rest pose: " + stage.failure + "\n").c_str());
        }
        return state == State::ready ? stage.shader.Get() : nullptr;
    }

    State geometryStage(const NativeShaderInfo &info, bool urgent = false)
    {
        auto &gs = geometry[info.key];
        return gs.ensure(
            *this,
            [&] {
                return [device = device, pool = pool.get(), source = source,
                        outputs = geometryOutputs(info)](ID3D11GeometryShader **out) {
                    auto code = compileStage(*source + outputShader(outputs) + geometrySource, "ngs", "gs_5_0");
                    verifySignature(code.Get(), outputs);
                    auto shader = createShader<ID3D11GeometryShader>(
                        pool, device.Get(), code.Get(), [&](const void *p, std::size_t n, ID3D11GeometryShader **o) {
                            return device->CreateGeometryShader(p, n, nullptr, o);
                        });
                    if (!shader)
                        throw std::runtime_error("Cannot create native GS");
                    *out = shader.Detach();
                };
            },
            urgent);
    }

    // VS-only variant; displacement folds into the same shader. Returns the stage state and shader.
    State tangentStage(const NativeShaderInfo &info, bool instanced, bool moved, ID3D11VertexShader *&shader,
                       bool urgent = false)
    {
        const NativeDisplacement &d = info.displacement;
        // The four (instanced, moved) signature keys are resolved once per info (a string build + hash per bind
        // before); entries of `tangent` are never erased, so the cached stage pointers stay valid.
        auto &keys = tangent_keys[&info];
        if (keys.info_key != info.key || keys.displacement_key != d.key)
        {
            keys.info_key = info.key;
            keys.displacement_key = d.key;
            keys.stage = {};
        }
        auto *&cached = keys.stage[(instanced ? 2 : 0) + (moved ? 1 : 0)];
        if (!cached)
            cached = &tangent[std::string(instanced ? "i" : "n") + (moved ? d.key : std::string()) + "|" + info.key];
        auto &stage = *cached;
        const State state = stage.ensure(
            *this,
            [&] {
                auto outputs = geometryOutputs(info);
                return vertexBuild(instanced ? "nvti" : "nvt", outputShader(outputs) + tangentSource,
                                   moved ? &d : nullptr, outputs);
            },
            urgent);
        shader = stage.shader.Get();
        return state;
    }

    bool bind(ID3D11DeviceContext *context, const NativeShaderInfo &info, bool instanced, bool vertexTangents)
    {
        if (!constants)
            return false;
        if (!context)
        {
            error = "Missing native shader device context";
            return false;
        }
        vertexTangents |= force_vs_only;
        if (vertexTangents)
        {
            ID3D11VertexShader *shader = nullptr;
            const bool moved = displacementActive(info.displacement);
            State state = tangentStage(info, instanced, moved, shader, true);
            if (state != State::ready && moved)
            {
                // Displaced variant pending/failed: the rest-pose VS-only variant still matches the PS.
                state = tangentStage(info, instanced, false, shader, true);
            }
            if (state == State::ready)
            {
                context->VSSetConstantBuffers(12, 1, constants.GetAddressOf());
                if (moved)
                    context->VSSetSamplers(12, 1, wrap.GetAddressOf());
                context->VSSetShader(shader, nullptr, 0);
                context->GSSetShader(nullptr, nullptr, 0);
                error.clear();
                return true;
            }
            if (state == State::pending)
            {
                error = "Native shader stages compiling";
                return false;
            }
            // VS-only compile failed: fall through to the GS path, which needs no tangent stream.
        }
        auto &vs = vertex[instanced ? 1 : 0];
        const State vsState =
            vs.ensure(*this, [&] { return vertexBuild(instanced ? "nvsi" : "nvs", "", nullptr); }, true);
        const State gsState = geometryStage(info, true);
        if (vsState == State::failed)
        {
            error = vs.failure;
            return false;
        }
        if (gsState == State::failed)
        {
            error = geometry[info.key].failure;
            return false;
        }
        if (vsState == State::pending || gsState == State::pending)
        {
            error = "Native shader stages compiling";
            return false;
        }

        context->VSSetConstantBuffers(12, 1, constants.GetAddressOf());
        ID3D11VertexShader *shader = vs.shader.Get();
        if (auto *moved = displacedVertex(info.displacement, instanced, true))
        {
            shader = moved;
            context->VSSetSamplers(12, 1, wrap.GetAddressOf());
        }
        context->VSSetShader(shader, nullptr, 0);
        context->GSSetShader(geometry[info.key].shader.Get(), nullptr, 0);
        error.clear();
        return true;
    }

    // GS path: ordinary VS (+ displaced VS) and the signature's GS.
    void prepareFallback(const NativeShaderInfo &info)
    {
        for (bool instanced : {false, true})
        {
            vertex[instanced ? 1 : 0].ensure(*this,
                                             [&] { return vertexBuild(instanced ? "nvsi" : "nvs", "", nullptr); });
            displacedVertex(info.displacement, instanced);
        }
        geometryStage(info);
    }

    void prepare(const NativeShaderInfo &info, bool vertexTangents, int instancedMode)
    {
        if (!constants)
            return;
        vertexTangents |= force_vs_only;
        if (!vertexTangents)
        {
            prepareFallback(info);
            return;
        }
        const bool moved = displacementActive(info.displacement);
        // Only the instancing mode(s) the caller draws with (both when unknown).
        const unsigned modes = instancedMode < 0 ? 3u : instancedMode ? 2u : 1u;
        for (bool instanced : {false, true})
        {
            if (!(modes >> (instanced ? 1 : 0) & 1u))
                continue;
            ID3D11VertexShader *unused = nullptr;
            tangentStage(info, instanced, false, unused);
            if (moved)
                tangentStage(info, instanced, true, unused);
        }
        watched.try_emplace(info.key, info, 0u).first->second.second |= modes;
        resolveWatched();
    }

    // Drops watched signatures whose rest-pose VS-only stages are built; a failed one queues the fallback.
    void resolveWatched()
    {
        for (auto it = watched.begin(); it != watched.end();)
        {
            bool waiting = false, failed = false;
            for (bool instanced : {false, true})
            {
                if (!(it->second.second >> (instanced ? 1 : 0) & 1u))
                    continue;
                ID3D11VertexShader *unused = nullptr;
                const State state = tangentStage(it->second.first, instanced, false, unused);
                waiting |= state == State::pending;
                failed |= state == State::failed;
            }
            if (failed)
                prepareFallback(it->second.first);
            if (waiting && !failed)
                ++it;
            else
                it = watched.erase(it);
        }
    }

    bool pending()
    {
        if (!watched.empty())
            resolveWatched();
        return !watched.empty() || jobs->load() > 0;
    }
};

NativeVertexStages::NativeVertexStages(ID3D11Device *device, std::string_view editor)
    : impl_(std::make_unique<Impl>(device, editor))
{
}
NativeVertexStages::~NativeVertexStages() = default;

void NativeVertexStages::update(ID3D11DeviceContext *context, const NativeFrame &frame)
{
    if (!context || !impl_->constants)
        return;
    const bool atlas = frame.lightmap_width && frame.lightmap_height;
    const VertexConstants data{{frame.camera_origin[0], frame.camera_origin[1], frame.camera_origin[2], 0},
                               // The game PS divides lightmap texel coordinates by min(atlas size,1024).
                               {atlas ? float(std::min(frame.lightmap_width, 1024u)) : 1.f,
                                atlas ? float(std::min(frame.lightmap_height, 1024u)) : 1.f, 0, 0},
                               // Previous-frame displacement only feeds velocity, which stays zero (TEXCOORD6 = clip).
                               {frame.time, frame.time, frame.vertex_displacement ? 1.f : 0.f, 0}};
    impl_->displacement = frame.vertex_displacement;
    context->UpdateSubresource(impl_->constants.Get(), 0, nullptr, &data, 0, 0);
}

bool NativeVertexStages::bind(ID3D11DeviceContext *context, const NativeShaderInfo &info, bool instanced,
                              bool vertex_tangents)
{
    try
    {
        return impl_->bind(context, info, instanced, vertex_tangents);
    }
    catch (...)
    {
        // Even allocating a cache entry or copying a diagnostic can fail.
        try
        {
            impl_->error = "Native shader stage setup failed";
        }
        catch (...)
        {
        }
        return false;
    }
}

void NativeVertexStages::prepare(const NativeShaderInfo &info, bool vertex_tangents, int instanced)
{
    try
    {
        impl_->prepare(info, vertex_tangents, instanced);
    }
    catch (...)
    {
    }
}

bool NativeVertexStages::pending() const
{
    try
    {
        return impl_->pending();
    }
    catch (...)
    {
        return impl_->jobs->load() > 0;
    }
}

const std::string &NativeVertexStages::last_error() const
{
    return impl_->error;
}

namespace
{
struct FaceFrame
{
    float du[3], dv[3];
    bool valid;
};
void sub3(const float *a, const float *b, float *o)
{
    o[0] = a[0] - b[0];
    o[1] = a[1] - b[1];
    o[2] = a[2] - b[2];
}
float dot3(const float *a, const float *b)
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
void cross3(const float *a, const float *b, float *o)
{
    o[0] = a[1] * b[2] - a[2] * b[1];
    o[1] = a[2] * b[0] - a[0] * b[2];
    o[2] = a[0] * b[1] - a[1] * b[0];
}

// The GS triangle math (ngs): dP/du and dP/dv with the UV orientation folded in.
FaceFrame faceFrame(const float *v0, const float *v1, const float *v2)
{
    FaceFrame f{};
    float e1[3], e2[3], face[3];
    sub3(v1, v0, e1);
    sub3(v2, v0, e2);
    const float d1[2] = {v1[10] - v0[10], v1[11] - v0[11]}, d2[2] = {v2[10] - v0[10], v2[11] - v0[11]};
    const float det = d1[0] * d2[1] - d1[1] * d2[0];
    cross3(e1, e2, face);
    f.valid =
        double(det) * det > 1e-12 * double(d1[0] * d1[0] + d1[1] * d1[1]) * double(d2[0] * d2[0] + d2[1] * d2[1]) &&
        dot3(face, face) > 1e-20f;
    if (!f.valid)
        return f;
    const float o = det < 0 ? -1.f : 1.f;
    for (int k = 0; k < 3; ++k)
    {
        f.du[k] = (e1[k] * d2[1] - e2[k] * d1[1]) * o;
        f.dv[k] = (e2[k] * d1[0] - e1[k] * d2[0]) * o;
    }
    return f;
}

NativeTangent packTangent(const float *normal, const float *du, const float *dv)
{
    float n[3] = {normal[0], normal[1], normal[2]}, b[3];
    const float nn = dot3(n, n);
    if (!(nn > 1e-20f && nn < 3.4e38f))
        return {};
    cross3(n, du, b);
    const float bb = dot3(b, b), uu = dot3(du, du);
    // The GS bound for nativeUnit(cross(unit N,dP/du)), plus a margin so the quantised direction
    // cannot land on the other side of it.
    if (!(bb > 1e-20f * nn) || !(bb > 1e-10f * nn * uu) || !(uu < 3.4e38f) || !std::isfinite(bb))
        return {};
    const float scale = 32767.f / std::sqrt(uu);
    auto q = [&](float x) {
        return std::int16_t(std::lround(std::clamp(x * scale, -32767.f, 32767.f)));
    };
    return {q(du[0]), q(du[1]), q(du[2]), std::int16_t(dot3(b, dv) < 0 ? -32767 : 32767)};
}

template <class F> void parallelChunks(std::size_t count, F f)
{
    constexpr std::size_t grain = 16384;
    if (count <= grain)
    {
        f(std::size_t(0), count);
        return;
    }
    // Shared map worker budget: nested callers stay serial instead of oversubscribing.
    map_parallel_for((count + grain - 1) / grain, {},
                     [&](std::size_t c) { f(c * grain, std::min(count, (c + 1) * grain)); });
}
} // namespace

std::vector<NativeTangent> native_vertex_tangents(const float *vertices, std::size_t stride, std::size_t count,
                                                  const std::uint32_t *indices, std::size_t index_count)
{
    std::vector<NativeTangent> out(count);
    if (!vertices || stride < 12 || !count)
        return out;
    const auto at = [&](std::size_t i) {
        return vertices + i * stride;
    };
    if (!indices)
    {
        // Triangle list: each vertex belongs to one face, so this is exactly the per-face GS frame.
        parallelChunks(count / 3, [&](std::size_t first, std::size_t end) {
            for (std::size_t t = first; t < end; ++t)
            {
                const float *a = at(t * 3), *b = at(t * 3 + 1), *c = at(t * 3 + 2);
                const FaceFrame f = faceFrame(a, b, c);
                if (!f.valid)
                    continue;
                for (std::size_t k = 0; k < 3; ++k)
                    out[t * 3 + k] = packTangent(at(t * 3 + k) + 7, f.du, f.dv);
            }
        });
        return out;
    }
    // Indexed: face frames in parallel, then a serial per-vertex accumulation of unit dP/du, dP/dv.
    const std::size_t faces = index_count / 3;
    std::vector<FaceFrame> frames(faces);
    parallelChunks(faces, [&](std::size_t first, std::size_t end) {
        for (std::size_t t = first; t < end; ++t)
        {
            const std::uint32_t i0 = indices[t * 3], i1 = indices[t * 3 + 1], i2 = indices[t * 3 + 2];
            if (i0 >= count || i1 >= count || i2 >= count)
            {
                frames[t].valid = false;
                continue;
            }
            FaceFrame f = faceFrame(at(i0), at(i1), at(i2));
            if (f.valid)
            {
                const float lu = std::sqrt(dot3(f.du, f.du)), lv = std::sqrt(dot3(f.dv, f.dv));
                if (lu > 0 && lv > 0 && std::isfinite(lu) && std::isfinite(lv))
                    for (int k = 0; k < 3; ++k)
                    {
                        f.du[k] /= lu;
                        f.dv[k] /= lv;
                    }
                else
                    f.valid = false;
            }
            frames[t] = f;
        }
    });
    std::vector<float> sum(count * 6, 0.f);
    for (std::size_t t = 0; t < faces; ++t)
    {
        if (!frames[t].valid)
            continue;
        for (std::size_t k = 0; k < 3; ++k)
        {
            float *s = sum.data() + std::size_t(indices[t * 3 + k]) * 6;
            for (int j = 0; j < 3; ++j)
            {
                s[j] += frames[t].du[j];
                s[3 + j] += frames[t].dv[j];
            }
        }
    }
    parallelChunks(count, [&](std::size_t first, std::size_t end) {
        for (std::size_t i = first; i < end; ++i)
        {
            const float *s = sum.data() + i * 6;
            if (dot3(s, s) > 0)
                out[i] = packTangent(at(i) + 7, s, s + 3);
        }
    });
    return out;
}
} // namespace rsr::map
