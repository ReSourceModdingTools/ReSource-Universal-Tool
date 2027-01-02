#include "engine/material_preview.hpp"
#include "formats/settings.hpp"
#include "foundation/core.hpp"
#include "foundation/map_parallel.hpp"
#include "engine/map_native_shader.hpp"
#include "engine/native_draw.hpp"
#include "engine/map_viewport_shadow.hpp"
#include "engine/map_viewport_source.hpp"
#include "engine/model_material.hpp"
#include "formats/material.hpp"
#include "engine/shader_compile_cache.hpp"
#include "foundation/ui_hibernate.hpp"
#include "engine/texture_streaming.hpp"
#include "formats/model_preview.hpp"
#include "foundation/thumbnail_view.hpp"
#include "formats/map_model_thumbnails.hpp"
#include "engine/preview_studio_cube.hpp"
#include <imgui.h>
#include <imgui_internal.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <bit>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <cctype>
#include <fstream>
#include <future>
#include <set>
#include <list>
#include <map>
#include <mutex>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <utility>

namespace rsr
{
namespace
{
using Microsoft::WRL::ComPtr;
using Clock = std::chrono::steady_clock;

constexpr unsigned kSupersample = preview_studio::supersample, kMsaa = 4,
                   kShadowResolution = preview_studio::shadow_resolution;
constexpr double kModelFill = .97; // model images: the projected model's longer side spans the frame, less room for edge AA
constexpr double kSphereRadius = 40, kCubeHalf = 34; // game units; textures repeat every 128 units like world brushes
constexpr int kIdleFrames = 600;                     // other modules: release after ~5-10 s without a consumer
constexpr std::size_t kImageCacheBytes = 48u << 20;

void hr_check(HRESULT hr, const char *what)
{
    if (FAILED(hr))
        throw Error(std::string(what) + " failed (0x" + [&] {
            std::ostringstream o;
            o << std::hex << unsigned(hr);
            return o.str();
        }() + ")");
}

// Material libraries serialise resolve internally, so a small pool per mip level resolves in parallel on the
// U-THUMB workers. Each library is trimmed after every resolve: the returned binding owns its textures.
// Mip selection by output size (no quality cap): on the preview meshes a texture of size D maps to about
// D*1.06/w texels per pixel of the supersampled render width w (sphere and cube texture repeats are set in
// sphere_vertices/cube_vertices). The GPU therefore never samples above mip size w/1.06; we load up to the next
// power of two of that plus three levels of margin (measured: one or two levels still differ on materials with
// tiled detail or UV transforms; three is identical to all mips over 40 real materials at 128, 256 and 640 px).
// Larger outputs load correspondingly more, up to the full texture.
constexpr unsigned kLibrariesPerLevel = 4, kThumbMaxSide = 256, kLargeBindings = 4;
std::atomic<bool> g_full_mips{false}; // identity check: load every mip
unsigned mip_margin()
{
    static const unsigned m = [] {
        const char *v = rsr::env_setting("RSR_MATERIAL_PREVIEW_MIP_MARGIN");
        return v ? unsigned(std::atoi(v)) : 3u;
    }();
    return m;
}
unsigned mip_limit(unsigned side)
{
    if (g_full_mips.load())
        return 0;
    const double need = double(std::max(side, 1u) * kSupersample) / 1.06;
    unsigned d = 1;
    while (d < need)
        d *= 2;
    // Margin levels are added one at a time: a margin from the environment can exceed the bit width, where a
    // single shift is undefined. Reaching the device maximum means no cap.
    for (unsigned i = mip_margin(); i && d < D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION; --i)
        d *= 2;
    return d >= D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION ? 0 : d;
}
struct LibSlot
{
    std::mutex mu;
    std::unique_ptr<ModelMaterialLibrary> library;
};
struct LibPool
{
    std::array<LibSlot, kLibrariesPerLevel> slots;
    std::atomic<unsigned> next{0};
};
struct Lib
{
    std::mutex mu;
    std::vector<std::filesystem::path> paths;
    std::vector<Package> packages;                   // immutable once opened; outlives libraries and bindings
    std::shared_ptr<const std::vector<Package>> set; // or an already open set (ReSearch)
    const std::vector<Package> &pk() const { return set ? *set : packages; }
    bool opened = false;
    std::string error;
    std::mutex pools_mu;
    std::map<unsigned, std::unique_ptr<LibPool>> pools; // by mip limit
};
struct BindingEntry
{
    enum class State
    {
        Resolving,
        Ready,
        Failed
    } state = State::Resolving;
    ModelMaterialBinding binding;
    std::string error;
    std::shared_ptr<Lib> lib; // keeps packages alive while the binding lives
};
struct Waiter
{
    std::mutex mu;
    std::condition_variable cv;
    bool done = false;
    MaterialPreviewImage result;
};
struct Job
{
    MaterialPreviewRequest req;
    ui::ThumbKey key = 0;
    std::vector<std::string> binding_keys;
    std::string model_key, name, family;
    std::vector<std::shared_ptr<Waiter>> waiters;
    ComPtr<ID3D11Texture2D> staging;
    std::uint64_t readback_frame = 0;
    bool readback = false;
    const struct LiveParams *live = nullptr; // live view: own targets and camera, no readback
    struct StudioParams *studio = nullptr;   // live studio view: own images and camera, no readback
    bool done = false;
};
struct Mesh
{
    ComPtr<ID3D11Buffer> vertices, tangents;
    UINT count = 0;
    std::uint64_t bytes = 0;
};
// Model LOD 0 as editor vertex records: one range per submesh with its material GUID. Placed on the floor,
// centred, so the studio camera frames it from its bounding sphere.
struct ModelRange
{
    std::uint64_t guid = 0;
    UINT first = 0, count = 0;
    std::string material; // Source models name their materials instead of using a GUID
    std::uint32_t slot = 0; // the model's material slot, which a skin row maps to a material
};
struct ModelMesh
{
    Mesh mesh;
    std::vector<ModelRange> ranges;
    double radius = 1, height = 1, half_x = 1, half_y = 1;
    std::array<double, 3> origin{}; // model-space point placed at 0,0,0
    std::vector<std::string> material_search_paths;
    std::vector<float> points; // LOD 0 positions (as placed), for thumbnail framing
};
struct ModelEntry
{
    enum class State
    {
        Parsing,
        Ready,
        Failed
    } state = State::Parsing;
    std::shared_ptr<const ModelPreview> model;
    std::string error;
    std::shared_ptr<const std::vector<Package>> keep;
};

// HDR MSAA scene, supersampled by kSupersample, resolved, bloomed and composited into an RGBA8 output of
// width x height.
struct Targets
{
    unsigned width = 0, height = 0;
    std::uint64_t bytes = 0;
    ComPtr<ID3D11Texture2D> hdr_msaa, depth_msaa, hdr, ldr;
    ComPtr<ID3D11RenderTargetView> hdr_msaa_rtv, ldr_rtv;
    ComPtr<ID3D11DepthStencilView> dsv;
    ComPtr<ID3D11ShaderResourceView> hdr_srv, ldr_srv;
    ComPtr<ID3D11Texture2D> bloom_a, bloom_b;
    ComPtr<ID3D11RenderTargetView> bloom_a_rtv, bloom_b_rtv;
    ComPtr<ID3D11ShaderResourceView> bloom_a_srv, bloom_b_srv;
    // The MSAA depth target's view: native_draw copies the opaque scene depth from it for game PSs that read
    // depthBuffer (t73: depth-blend water, soft particles, fog cards).
    ComPtr<ID3D11ShaderResourceView> depth_msaa_srv;
};
struct Gpu
{
    ComPtr<ID3D11InputLayout> layer_layout;
    ComPtr<ID3D11VertexShader> layer_vs;
    ComPtr<ID3D11PixelShader> layer_ps;
    ComPtr<ID3D11SamplerState> layer_sampler;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    std::unique_ptr<native_draw::Renderer> native; // game-shader draws (stages, engine bindings, pass order)
    std::unique_ptr<MapViewportShadow> shadow;
    ComPtr<ID3D11VertexShader> ground_vs, full_vs;
    ComPtr<ID3D11PixelShader> ground_ps, backdrop_ps, composite_ps;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11PixelShader> bright_ps, blur_ps;
    ComPtr<ID3D11Buffer> post;
    ComPtr<ID3D11SamplerState> linear;
    ComPtr<ID3D11DepthStencilState> depth_opaque, depth_transparent, depth_off;
    ComPtr<ID3D11Buffer> camera, studio, stage; // studio: light of the studio's own surface shaders; stage: of the floor
    preview_studio::StudioCube studio_cube;     // what the game's shaders reflect
    std::array<Mesh, 2> meshes;
    // GPU meshes, most recent first (max 8); each holds its model so a freed model's address is never reused
    // as a key.
    std::list<std::pair<std::shared_ptr<const ModelPreview>, std::shared_ptr<ModelMesh>>> models;
    Targets targets; // job renders (square); live views own their own
    ComPtr<ID3D11PixelShader> surface_ps;
    ComPtr<ID3D11VertexShader> surface_vs;
    ComPtr<ID3D11InputLayout> surface_layout;
    ComPtr<ID3D11SamplerState> surface_sampler;
    ComPtr<ID3D11Buffer> surface_cb;
    std::uint64_t shadow_serial = 0;
    std::unique_ptr<studio_render::Renderer> studio_renderer; // created by the first studio image
    rsr::map::Task<std::unique_ptr<studio_render::Renderer>> studio_start; // compiles its shaders beside the window
};

struct Service
{
    std::mutex mu;
    bool awake = false;
    std::uint64_t epoch = 1;
    bool (*predicate)() = &ui::hibernate::rebuild_active; // central gate; the shell flips it on module change
    ImGuiID hook = 0;
    ImGuiContext *hook_context = nullptr;
    int last_tick = -1000000;
    std::list<std::shared_ptr<Job>> jobs;
    std::unordered_map<std::string, std::shared_ptr<BindingEntry>> bindings;
    std::unordered_map<std::string, std::shared_ptr<Lib>> libs;
    std::list<std::string> large_mru;
    std::list<std::pair<ui::ThumbKey, std::shared_ptr<const MaterialPreviewImage>>> images;
    std::size_t image_bytes = 0;
    std::unique_ptr<Gpu> gpu;
    std::unordered_map<std::string, std::shared_ptr<ModelEntry>> models;
    std::uint64_t generation = 1; // bumped by hibernate; late worker results of an older generation are dropped
    std::atomic<std::uint64_t> skipped{0}, drained{0}, renders{0}, resolves{0}, pumps{0}, cancelled{0}, hibernations{0},
        violations{0};
    std::atomic<int> resolving{0};
    std::unordered_map<std::string, std::shared_ptr<struct SurfaceTexture>>
        surface_textures; // authored textures by path, write stamp and colour use (GPU, full mip chain)
    std::unordered_map<std::string, std::shared_ptr<struct LiveView>>
        live_views; // persistent per-widget targets (material_preview_view)
    std::unordered_map<std::string, std::shared_ptr<struct ProgramEntry>>
        programs; // compiled designer surface code by topology hash and source (material_preview_surface.inl)
};
Service &service()
{
    static Service s;
    return s;
}

std::string package_key(const std::vector<std::filesystem::path> &paths)
{
    std::string k;
    for (const auto &p : paths)
    {
        k += p.generic_string();
        k += '\n';
    }
    return k;
}
bool large_request(const MaterialPreviewRequest &r)
{
    return r.side == 0 || r.side > kThumbMaxSide;
}
std::string set_key(const MaterialPreviewRequest &r)
{
    if (r.package_set)
    {
        char b[32];
        std::snprintf(b, sizeof b, "set:%p", static_cast<const void *>(r.package_set.get()));
        return b;
    }
    return package_key(r.packages);
}
// Live views and full_mips requests sample every mip (no output-size selection).
unsigned request_limit(const MaterialPreviewRequest &r)
{
    return r.full_mips ? 0u : mip_limit(r.side ? r.side : 640);
}
// A material without a GUID: its name, and for a Source model the folders its $cdmaterials list.
struct NamedMaterial
{
    std::string name;
    std::vector<std::string> search_paths;
    bool from_model = false; // a model's own reference: an RPAK material of the same name also serves
};
std::string binding_key(const MaterialPreviewRequest &r, std::uint64_t guid, const NamedMaterial &named)
{
    char g[40];
    std::snprintf(g, sizeof g, "%016llx:%u", static_cast<unsigned long long>(guid), request_limit(r));
    std::string k = set_key(r) + g;
    if (!guid)
    {
        k += (named.from_model ? ":model-vmt:" : ":vmt:") + named.name;
        for (const auto &p : named.search_paths)
            k += '\n' + p;
    }
    return k;
}
std::uint64_t stat_stamp(const std::filesystem::path &p)
{
    std::error_code te, se;
    const auto t = std::filesystem::last_write_time(p, te);
    const auto n = std::filesystem::file_size(p, se);
    if (te && se)
        return 0;
    return (se ? 0 : std::uint64_t(n)) * 1099511628211ull ^ (te ? 0 : std::uint64_t(t.time_since_epoch().count()));
}
// Identity stamp of a source file. material_preview_key runs every UI frame per visible preview, so stats are
// reused until the file is due for revalidation instead of hitting the filesystem 2x per slot per frame.
std::uint64_t file_stamp(const std::filesystem::path &p)
{
    if (p.empty())
        return 0;
    struct Entry
    {
        std::uint64_t stamp = 0;
        Clock::time_point checked{};
    };
    static std::mutex mu;
    static std::unordered_map<std::string, Entry> cache;
    constexpr auto kRevalidate = std::chrono::milliseconds(500);
    const auto now = Clock::now();
    auto key = p.generic_string();
    {
        std::lock_guard lock(mu);
        if (auto it = cache.find(key); it != cache.end() && now - it->second.checked < kRevalidate)
            return it->second.stamp;
    }
    const auto stamp = stat_stamp(p);
    std::lock_guard lock(mu);
    cache[std::move(key)] = {stamp, now};
    return stamp;
}
std::uint64_t image_serial(const std::shared_ptr<const ui::RgbaImage> &image); // material_preview_surface.inl
std::string surface_identity(const MaterialPreviewSurface &f)
{
    std::string k = "surface:";
    for (const auto *p : {&f.albedo, &f.normal, &f.gloss, &f.specular, &f.ao})
    {
        k += p->generic_string();
        k += '@' + std::to_string(file_stamp(*p)) + '|';
    }
    for (const auto *i : {&f.albedo_image, &f.normal_image, &f.gloss_image, &f.specular_image, &f.ao_image,
                          &f.emissive_image})
        k += (*i ? "img" + std::to_string(image_serial(*i)) : std::string("-")) + '|';
    char b[96];
    std::snprintf(b, sizeof b, "%.4f,%.4f,%.4f,%.4f,%d", f.tint[0], f.tint[1], f.tint[2], f.gloss_scale,
                  f.flat ? 1 : 0);
    return k + b;
}
std::string model_key(const MaterialPreviewRequest &r)
{
    char b[48];
    if (r.model)
        std::snprintf(b, sizeof b, "model:%p", static_cast<const void *>(r.model.get()));
    else if (r.model_asset)
        std::snprintf(b, sizeof b, "asset:%p", static_cast<const void *>(r.model_asset));
    else
        return {};
    return set_key(r) + b;
}
// Code, constant values and every texture source; the mesh (shape or model) is part of the key elsewhere.
std::string program_identity(const MaterialPreviewRequest &r)
{
    const auto &p = *r.program;
    char b[80];
    std::snprintf(b, sizeof b, "program:%016llx:%016llx:%016llx|", static_cast<unsigned long long>(p.topology_hash),
                  static_cast<unsigned long long>(std::hash<std::string>{}(p.hlsl)),
                  static_cast<unsigned long long>(p.value_hash));
    std::string k = b;
    k += r.flat ? "flat|" : "";
    k.append(reinterpret_cast<const char *>(p.constants.data()), p.constants.size()); // values win over a stale hash
    for (const auto &[i, img] : p.textures)
        k += '|' + std::to_string(i) + "=img" + (img ? std::to_string(image_serial(img)) : std::string("-"));
    for (const auto &[i, path] : p.texture_files)
        k += '|' + std::to_string(i) + '=' + path.generic_string() + '@' + std::to_string(file_stamp(path));
    return k + model_key(r);
}
std::string request_identity(const MaterialPreviewRequest &r)
{
    if (r.program)
        return program_identity(r);
    if (r.surface)
        return surface_identity(*r.surface);
    auto m = model_key(r);
    auto k = m.empty() ? binding_key(r, r.guid, {r.material_name}) : m + ":skin" + std::to_string(r.skin);
    if (r.camo || !r.camo_file.empty())
        k += ":camo:" + (r.camo ? "img" + std::to_string(image_serial(r.camo))
                                : r.camo_file.generic_string() + '@' + std::to_string(file_stamp(r.camo_file))) +
             (r.camo_srgb ? ":srgb" : "");
    if (r.camo || !r.camo_file.empty())
        for (const auto guid : r.camo_materials)
            k += ":on" + std::to_string(guid);
    for (const auto &o : r.overrides)
    {
        k += ":as" + std::to_string(o.material) + ",cull" + std::to_string(o.cull);
        for (const auto &t : o.textures)
            k += '|' + std::to_string(t.slot) + '=' +
                 (t.image ? "img" + std::to_string(image_serial(t.image)) + (t.srgb ? ":srgb" : "")
                          : t.file.generic_string() + '@' + std::to_string(file_stamp(t.file)));
        for (const auto &p : o.parameters)
        {
            k += '|' + p.name + '=';
            for (const double value : p.values)
                k += std::to_string(std::bit_cast<std::uint64_t>(value)) + ',';
        }
    }
    return k;
}

// ---- geometry (editor vertex records, 16 floats) -------------------------------------------------
struct V
{
    float p[3], c[3], sel, n[3], uv[2], w[4];
};
static_assert(sizeof(V) == kMapViewportVertexFloats * 4);
V vtx(double x, double y, double z, double nx, double ny, double nz, double u, double v)
{
    V o{};
    o.p[0] = float(x);
    o.p[1] = float(y);
    o.p[2] = float(z);
    o.c[0] = o.c[1] = o.c[2] = 1;
    o.n[0] = float(nx);
    o.n[1] = float(ny);
    o.n[2] = float(nz);
    o.uv[0] = float(u);
    o.uv[1] = float(v);
    o.w[0] = 1;
    return o;
}
// Triangles are emitted counter-clockwise seen from outside (right-handed, Z up), like re-wound BSP world triangles.
void tri(std::vector<V> &out, const V &a, const V &b, const V &c)
{
    const float e1[3] = {b.p[0] - a.p[0], b.p[1] - a.p[1], b.p[2] - a.p[2]},
                e2[3] = {c.p[0] - a.p[0], c.p[1] - a.p[1], c.p[2] - a.p[2]};
    const float cr[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
    const float n[3] = {a.n[0] + b.n[0] + c.n[0], a.n[1] + b.n[1] + c.n[1], a.n[2] + b.n[2] + c.n[2]};
    if (cr[0] * n[0] + cr[1] * n[1] + cr[2] * n[2] >= 0)
    {
        out.push_back(a);
        out.push_back(b);
        out.push_back(c);
    }
    else
    {
        out.push_back(a);
        out.push_back(c);
        out.push_back(b);
    }
}
std::vector<V> sphere_vertices()
{
    constexpr int rings = 64, segments = 128;
    const double R = kSphereRadius, pi = 3.14159265358979323846;
    std::vector<V> out;
    out.reserve(size_t(rings) * segments * 6);
    auto at = [&](int i, int j) {
        const double th = pi * i / rings, ph = 2 * pi * j / segments;
        const double nx = std::sin(th) * std::cos(ph), ny = std::sin(th) * std::sin(ph), nz = std::cos(th);
        return vtx(R * nx, R * ny, R + R * nz, nx, ny, nz, 2.0 * j / segments, 1.0 * i / rings);
    };
    for (int i = 0; i < rings; ++i)
        for (int j = 0; j < segments; ++j)
        {
            const V a = at(i, j), b = at(i + 1, j), c = at(i + 1, j + 1), d = at(i, j + 1);
            if (i > 0)
                tri(out, a, b, d);
            if (i < rings - 1)
                tri(out, b, c, d);
        }
    return out;
}
std::vector<V> cube_vertices()
{
    const double h = kCubeHalf, yaw = -0.62, cy = std::cos(yaw), sy = std::sin(yaw), scale = 2 * h / 128.0;
    std::vector<V> out;
    auto rot = [&](double x, double y) {
        return std::array<double, 2>{x * cy - y * sy, x * sy + y * cy};
    };
    const std::array<std::array<double, 3>, 6> normals{
        {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}};
    for (const auto &n : normals)
    {
        std::array<double, 3> u{}, v{};
        if (std::abs(n[2]) > .5)
        {
            u = {1, 0, 0};
            v = {0, n[2] > 0 ? 1.0 : -1.0, 0};
        }
        else
        {
            u = {-n[1], n[0], 0};
            v = {0, 0, -1};
        }
        auto corner = [&](double a, double b) {
            std::array<double, 3> p{n[0] * h + u[0] * a * h + v[0] * b * h, n[1] * h + u[1] * a * h + v[1] * b * h,
                                    n[2] * h + u[2] * a * h + v[2] * b * h};
            const auto r = rot(p[0], p[1]);
            const auto rn = rot(n[0], n[1]);
            return vtx(r[0], r[1], p[2] + h, rn[0], rn[1], n[2], (a * .5 + .5) * scale, (b * .5 + .5) * scale);
        };
        const V a = corner(-1, -1), b = corner(1, -1), c = corner(1, 1), d = corner(-1, 1);
        tri(out, a, b, c);
        tri(out, a, c, d);
    }
    return out;
}

// The stage passes; the look itself (backdrop, floor, bloom, tonemap) is preview_studio::hlsl, shared with the model
// thumbnails. Only the editor camera and the transparent live-view composite are local.
constexpr char kStudioSource[] = R"HLSL(
cbuffer Camera:register(b0){float4 eye;float4 right;float4 up;float4 forward;float4 projection;float4 preview;};
cbuffer Studio:register(b1){float4 sunDir;float4 sunColor;float4 skyColor;float4 occluder;float4 floorAlbedo;
 float4 viewSize;};
float4 editorProject(float3 w){float3 p=w-eye.xyz;float z=dot(p,forward.xyz);
 return float4(dot(p,right.xyz)*projection.x+right.w*z,dot(p,up.xyz)*projection.y+up.w*z,
  z*projection.z+projection.w,z);}
struct GOut{float4 position:SV_POSITION;float3 world:TEXCOORD0;};
GOut groundvs(uint id:SV_VertexID){
 const float2 q[6]={float2(-1,-1),float2(1,-1),float2(1,1),float2(-1,-1),float2(1,1),float2(-1,1)};
 GOut o;o.world=float3(q[id]*studioFloorExtent(occluder.w),0);o.position=editorProject(o.world);return o;}
float4 groundps(GOut v):SV_Target{
 return float4(studioFloor(v.world,viewport_shadow(v.world,float3(0,0,1)),v.position.xy/viewSize.xy,sunDir.xyz,
  sunColor.rgb,skyColor.rgb,occluder,floorAlbedo.rgb),1);}
struct FOut{float4 position:SV_POSITION;float2 uv:TEXCOORD0;};
FOut fullvs(uint id:SV_VertexID){FOut o;o.uv=float2((id<<1)&2,id&2);
 o.position=float4(o.uv*float2(2,-2)+float2(-1,1),0,1);return o;}
float4 backdropps(FOut v):SV_Target{return float4(studioBackdrop(v.uv),1);}
// x bloom strength, y threshold, zw blur step (map viewport post constants)
cbuffer Post:register(b2){float4 postOptions;};
float4 bright(FOut v):SV_Target{return studioBright(v.uv,postOptions.y);}
float4 blur(FOut v):SV_Target{return studioBlur(v.uv,postOptions.zw);}
float4 compositeps(FOut v):SV_Target{const int s=int(viewSize.z);
 // transparent live view: MSAA coverage in alpha, straight (unpremultiplied) colour for the UI's alpha blend
 if(floorAlbedo.w>.5){const int2 base=int2(v.position.xy)*s;float3 t=0;
  float a=0;[loop]for(int y=0;y<s;++y)[loop]for(int x=0;x<s;++x){const float4 h=hdrSource.Load(int3(base+int2(x,y),0));
   const float k=saturate(h.a);if(k>0)t+=tonemap(finite3(h.rgb)/k*viewSize.w)*k;a+=k;}
  return float4(pow(t/max(a,1e-5),1.0/2.2),a/float(s*s));}
 return float4(studioComposite(int2(v.position.xy),v.uv,s,viewSize.w,postOptions.x),1);}
)HLSL";

// Everything a studio pass or surface shader is appended to: the shadow receiver, the look and the stage passes.
std::string studio_source()
{
    return std::string(MapViewportShadow::receiver_hlsl()) + preview_studio::hlsl + kStudioSource;
}

struct CameraConstants
{
    float eye[4], right[4], up[4], forward[4], projection[4], preview[4];
};
struct StudioConstants
{
    float sun[4], sun_color[4], sky[4], occluder[4], floor[4], view[4];
};
// Editor defaults when a map has no light entity (map viewport NativeFrame fallback): sun 3, sky .5.
// Map viewport bloom defaults (ViewEffects): on, strength .08, threshold 1.1, quarter resolution.
constexpr float kBloomStrength = preview_studio::bloom_strength, kBloomThreshold = preview_studio::bloom_threshold;
constexpr float kSunColor = map::kNativeDefaultSun, kSkyColor = map::kNativeDefaultSky;
const map::Vec3 kToSun = map::normalized({map::kNativeDefaultToSun[0], map::kNativeDefaultToSun[1],
                                          map::kNativeDefaultToSun[2]}); // map viewport NativeFrame fallback direction

ComPtr<ID3DBlob> compile(const std::string &source, const char *entry, const char *profile)
{
    ComPtr<ID3DBlob> code, errors;
    const auto hr = compile_shader_cached(source.data(), source.size(), "ReSource material preview", nullptr, nullptr,
                                          entry, profile, D3DCOMPILE_ENABLE_STRICTNESS, 0, &code, &errors);
    if (FAILED(hr))
        throw Error(std::string("Material preview shader ") + entry + ": " +
                    (errors
                         ? std::string(static_cast<const char *>(errors->GetBufferPointer()), errors->GetBufferSize())
                         : "compile failed"));
    return code;
}

std::uint64_t texture_bytes(ID3D11Texture2D *t)
{
    if (!t)
        return 0;
    D3D11_TEXTURE2D_DESC d{};
    t->GetDesc(&d);
    unsigned bpp = 8;
    switch (d.Format)
    {
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
        bpp = 64;
        break;
    case DXGI_FORMAT_D32_FLOAT:
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R32_TYPELESS:
    case DXGI_FORMAT_R32_FLOAT:
        bpp = 32;
        break;
    default:
        break;
    }
    return std::uint64_t(d.Width) * d.Height * d.ArraySize * std::max(1u, d.SampleDesc.Count) * bpp / 8;
}
std::uint64_t view_bytes(ID3D11ShaderResourceView *v)
{
    if (!v)
        return 0;
    ComPtr<ID3D11Resource> r;
    v->GetResource(&r);
    ComPtr<ID3D11Texture2D> t;
    if (FAILED(r.As(&t)))
        return 0;
    D3D11_TEXTURE2D_DESC d{};
    t->GetDesc(&d);
    std::uint64_t bytes = 0, w = d.Width, h = d.Height;
    const bool bc = (d.Format >= DXGI_FORMAT_BC1_TYPELESS && d.Format <= DXGI_FORMAT_BC5_SNORM) ||
                    (d.Format >= DXGI_FORMAT_BC6H_TYPELESS && d.Format <= DXGI_FORMAT_BC7_UNORM_SRGB);
    const bool half = (d.Format >= DXGI_FORMAT_BC1_TYPELESS && d.Format <= DXGI_FORMAT_BC1_UNORM_SRGB) ||
                      (d.Format >= DXGI_FORMAT_BC4_TYPELESS && d.Format <= DXGI_FORMAT_BC4_SNORM);
    for (unsigned m = 0; m < d.MipLevels; ++m)
    {
        bytes += bc ? ((w + 3) / 4) * ((h + 3) / 4) * (half ? 8 : 16) : w * h * 4;
        w = std::max<std::uint64_t>(1, w / 2);
        h = std::max<std::uint64_t>(1, h / 2);
    }
    return bytes * d.ArraySize;
}

void create_gpu(Service &s, ID3D11Device *device, ID3D11DeviceContext *context)
{
    auto g = std::make_unique<Gpu>();
    g->device = device;
    if (context)
        g->context = context;
    else
        device->GetImmediateContext(&g->context);
    g->native = std::make_unique<native_draw::Renderer>(device);
    g->shadow = std::make_unique<MapViewportShadow>(device);
    const std::string studio = studio_source();
    auto b = compile(studio, "groundvs", "vs_4_0");
    hr_check(device->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &g->ground_vs),
             "Create preview floor VS");
    b = compile(studio, "groundps", "ps_4_0");
    hr_check(device->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &g->ground_ps),
             "Create preview floor PS");
    b = compile(studio, "fullvs", "vs_4_0");
    hr_check(device->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &g->full_vs),
             "Create preview fullscreen VS");
    b = compile(studio, "backdropps", "ps_4_0");
    hr_check(device->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &g->backdrop_ps),
             "Create preview backdrop PS");
    b = compile(studio, "bright", "ps_4_0");
    hr_check(device->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &g->bright_ps),
             "Create preview bloom bright PS");
    b = compile(studio, "blur", "ps_4_0");
    hr_check(device->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &g->blur_ps),
             "Create preview bloom blur PS");
    {
        D3D11_BUFFER_DESC pb{};
        pb.Usage = D3D11_USAGE_DEFAULT;
        pb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        pb.ByteWidth = 16;
        hr_check(device->CreateBuffer(&pb, nullptr, &g->post), "Create preview post constants");
        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        hr_check(device->CreateSamplerState(&sd, &g->linear), "Create preview sampler");
    }
    b = compile(studio, "compositeps", "ps_4_1");
    hr_check(device->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &g->composite_ps),
             "Create preview composite PS");
    D3D11_RASTERIZER_DESC rs{};
    rs.FillMode = D3D11_FILL_SOLID;
    rs.CullMode = D3D11_CULL_NONE;
    rs.FrontCounterClockwise = TRUE;
    rs.DepthClipEnable = TRUE;
    rs.MultisampleEnable = TRUE;
    hr_check(device->CreateRasterizerState(&rs, &g->raster), "Create preview rasterizer");
    D3D11_DEPTH_STENCIL_DESC ds{};
    ds.DepthEnable = TRUE;
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    ds.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
    hr_check(device->CreateDepthStencilState(&ds, &g->depth_opaque), "Create preview depth");
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    hr_check(device->CreateDepthStencilState(&ds, &g->depth_transparent), "Create preview transparent depth");
    ds.DepthEnable = FALSE;
    ds.DepthFunc = D3D11_COMPARISON_ALWAYS;
    hr_check(device->CreateDepthStencilState(&ds, &g->depth_off), "Create preview depth off");
    D3D11_BUFFER_DESC cb{};
    cb.Usage = D3D11_USAGE_DEFAULT;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.ByteWidth = sizeof(CameraConstants);
    hr_check(device->CreateBuffer(&cb, nullptr, &g->camera), "Create preview camera");
    cb.ByteWidth = sizeof(StudioConstants);
    hr_check(device->CreateBuffer(&cb, nullptr, &g->studio), "Create preview studio constants");
    hr_check(device->CreateBuffer(&cb, nullptr, &g->stage), "Create preview stage constants");
    for (int shape = 0; shape < 2; ++shape)
    {
        const auto verts = shape == 0 ? sphere_vertices() : cube_vertices();
        auto &m = g->meshes[size_t(shape)];
        m.count = UINT(verts.size());
        D3D11_BUFFER_DESC vd{};
        vd.Usage = D3D11_USAGE_IMMUTABLE;
        vd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        vd.ByteWidth = UINT(verts.size() * sizeof(V));
        D3D11_SUBRESOURCE_DATA init{verts.data(), 0, 0};
        hr_check(device->CreateBuffer(&vd, &init, &m.vertices), "Create preview mesh");
        const auto tangents = map::native_vertex_tangents(reinterpret_cast<const float *>(verts.data()),
                                                          kMapViewportVertexFloats, verts.size());
        vd.ByteWidth = UINT(tangents.size() * sizeof(map::NativeTangent));
        init.pSysMem = tangents.data();
        hr_check(device->CreateBuffer(&vd, &init, &m.tangents), "Create preview tangents");
        m.bytes = verts.size() * sizeof(V) + tangents.size() * sizeof(map::NativeTangent);
    }
    s.gpu = std::move(g);
}

void ensure_targets(ID3D11Device *device, Targets &t, unsigned width, unsigned height, bool shader_output = false)
{
    if (t.width == width && t.height == height && t.hdr_msaa && (!shader_output || t.ldr_srv))
        return;
    t = Targets{};
    const unsigned w = width * kSupersample, h = height * kSupersample;
    D3D11_TEXTURE2D_DESC d{};
    d.Width = w;
    d.Height = h;
    d.MipLevels = d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    d.SampleDesc.Count = kMsaa;
    d.BindFlags = D3D11_BIND_RENDER_TARGET;
    hr_check(device->CreateTexture2D(&d, nullptr, &t.hdr_msaa), "Create preview HDR MSAA target");
    hr_check(device->CreateRenderTargetView(t.hdr_msaa.Get(), nullptr, &t.hdr_msaa_rtv), "Create preview HDR view");
    d.Format = DXGI_FORMAT_R32_TYPELESS;
    d.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    hr_check(device->CreateTexture2D(&d, nullptr, &t.depth_msaa), "Create preview depth");
    {
        D3D11_DEPTH_STENCIL_VIEW_DESC dv{};
        dv.Format = DXGI_FORMAT_D32_FLOAT;
        dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DMS;
        hr_check(device->CreateDepthStencilView(t.depth_msaa.Get(), &dv, &t.dsv), "Create preview depth view");
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
        sv.Format = DXGI_FORMAT_R32_FLOAT;
        sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
        hr_check(device->CreateShaderResourceView(t.depth_msaa.Get(), &sv, &t.depth_msaa_srv),
                 "Create preview depth resource");
    }
    d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    hr_check(device->CreateTexture2D(&d, nullptr, &t.hdr), "Create preview HDR resolve");
    hr_check(device->CreateShaderResourceView(t.hdr.Get(), nullptr, &t.hdr_srv), "Create preview HDR resource");
    d.Width = width;
    d.Height = height;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.BindFlags = D3D11_BIND_RENDER_TARGET | (shader_output ? D3D11_BIND_SHADER_RESOURCE : 0u);
    hr_check(device->CreateTexture2D(&d, nullptr, &t.ldr), "Create preview output");
    hr_check(device->CreateRenderTargetView(t.ldr.Get(), nullptr, &t.ldr_rtv), "Create preview output view");
    if (shader_output)
        hr_check(device->CreateShaderResourceView(t.ldr.Get(), nullptr, &t.ldr_srv), "Create preview output resource");
    {
        D3D11_TEXTURE2D_DESC bd{};
        bd.Width = std::max(1u, w / 4);
        bd.Height = std::max(1u, h / 4);
        bd.MipLevels = bd.ArraySize = 1;
        bd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        bd.SampleDesc.Count = 1;
        bd.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        hr_check(device->CreateTexture2D(&bd, nullptr, &t.bloom_a), "Create preview bloom target");
        hr_check(device->CreateTexture2D(&bd, nullptr, &t.bloom_b), "Create preview bloom target");
        hr_check(device->CreateRenderTargetView(t.bloom_a.Get(), nullptr, &t.bloom_a_rtv), "Create bloom view");
        hr_check(device->CreateRenderTargetView(t.bloom_b.Get(), nullptr, &t.bloom_b_rtv), "Create bloom view");
        hr_check(device->CreateShaderResourceView(t.bloom_a.Get(), nullptr, &t.bloom_a_srv), "Create bloom resource");
        hr_check(device->CreateShaderResourceView(t.bloom_b.Get(), nullptr, &t.bloom_b_srv), "Create bloom resource");
    }
    t.width = width;
    t.height = height;
    t.bytes = texture_bytes(t.hdr_msaa.Get()) + texture_bytes(t.depth_msaa.Get()) + texture_bytes(t.hdr.Get()) +
              texture_bytes(t.ldr.Get()) + texture_bytes(t.bloom_a.Get()) + texture_bytes(t.bloom_b.Get());
}

// ---- material resolve (worker) ------------------------------------------------------------------
void resolve_into(const std::shared_ptr<Lib> &lib, const std::shared_ptr<BindingEntry> &entry, std::uint64_t guid,
                  ID3D11Device *device, std::uint64_t generation, bool count, unsigned limit,
                  const NamedMaterial &named = {})
{
    auto &s = service();
    ModelMaterialBinding binding;
    std::string error;
    {
        std::lock_guard lock(s.mu);
        if (s.generation != generation || !s.awake)
        {
            ++s.skipped;
            return;
        }
    } // queued before hibernation: never starts
    try
    {
        {
            std::lock_guard lock(lib->mu);
            if (!lib->opened && !lib->set)
            {
                lib->opened = true;
                try
                {
                    for (const auto &p : lib->paths)
                        lib->packages.push_back(open_rpak_mapped(p));
                }
                catch (const std::exception &e)
                {
                    lib->error = e.what();
                    lib->packages.clear();
                }
            }
        }
        if (lib->pk().empty())
            error = lib->error.empty() ? "Packages could not be opened" : lib->error;
        else
        {
            LibPool *pool;
            {
                std::lock_guard lock(lib->pools_mu);
                auto &p = lib->pools[limit];
                if (!p)
                    p = std::make_unique<LibPool>();
                pool = p.get();
            }
            LibSlot *slot = nullptr;
            std::unique_lock<std::mutex> hold;
            const unsigned start = pool->next++;
            for (unsigned i = 0; i < kLibrariesPerLevel && !hold; ++i)
            {
                auto &c = pool->slots[(start + i) % kLibrariesPerLevel];
                std::unique_lock l(c.mu, std::try_to_lock);
                if (l)
                {
                    slot = &c;
                    hold = std::move(l);
                }
            }
            if (!hold)
            {
                slot = &pool->slots[start % kLibrariesPerLevel];
                hold = std::unique_lock(slot->mu);
            }
            if (!slot->library)
            {
                slot->library = std::make_unique<ModelMaterialLibrary>(std::span<const Package>(lib->pk()), device);
                slot->library->set_preview_profile(limit, true);
            }
            // No GUID: a VPK (VMT) material by its exact asset name, resolved like ReBuild's catalog does.
            binding = guid ? slot->library->resolve(guid)
                           : slot->library->resolve_vpk(named.name, named.search_paths, named.from_model);
            slot->library->trim();
            // A binding without a drawable game PS (none, depth/shadow only, or stages that do not bind) is
            // drawn with its own textures.
            if (!binding)
                error = binding.blocker.empty() ? "Material did not resolve" : binding.blocker;
        }
    }
    catch (const std::exception &e)
    {
        error = e.what();
    }
    std::lock_guard lock(s.mu);
    if (count)
        ++s.resolves;
    if (s.generation != generation)
    {
        ++s.drained;
        return;
    } // hibernated while running: the result and its textures are dropped here
    entry->binding = std::move(binding);
    entry->error = std::move(error);
    entry->state = entry->error.empty() ? BindingEntry::State::Ready : BindingEntry::State::Failed;
}

// Package sets nothing outside this cache references any more (the map or package snapshot that owned them was
// replaced): their libraries, bindings and model entries are released, so the packages they keep are unmapped.
// Liveness comes from the set's own reference count; sets still in use anywhere stay cached. Caller holds s.mu;
// the released objects are moved into `out` and destroyed after the lock is dropped.
void prune_released_sets(Service &s, std::vector<std::shared_ptr<void>> &out)
{
    const auto same = [](const auto &a, const auto &b) { return !a.owner_before(b) && !b.owner_before(a); };
    for (auto lit = s.libs.begin(); lit != s.libs.end();)
    {
        const auto set = lit->second ? lit->second->set : nullptr;
        if (!set)
        {
            ++lit;
            continue;
        }
        long cached = 2; // the Lib member and the local copy above
        for (const auto &[k, m] : s.models)
            cached += m && m->keep && same(m->keep, set);
        if (set.use_count() > cached)
        {
            ++lit;
            continue;
        }
        const auto lib = lit->second;
        for (auto it = s.bindings.begin(); it != s.bindings.end();)
            if (it->second && it->second->lib == lib)
            {
                s.large_mru.remove(it->first);
                out.push_back(std::move(it->second));
                it = s.bindings.erase(it);
            }
            else
                ++it;
        for (auto it = s.models.begin(); it != s.models.end();)
            if (it->second && it->second->keep && same(it->second->keep, set))
            {
                out.push_back(std::move(it->second));
                it = s.models.erase(it);
            }
            else
                ++it;
        out.push_back(std::move(lit->second));
        lit = s.libs.erase(lit);
    }
}

std::shared_ptr<BindingEntry> binding_for(Service &s, const MaterialPreviewRequest &r, std::uint64_t guid,
                                          const NamedMaterial &named, const std::string &key, bool inline_resolve, ID3D11Device *device)
{
    std::vector<std::shared_ptr<void>> released; // destroyed after s.mu is released (declared before the lock)
    std::shared_ptr<BindingEntry> entry;
    std::shared_ptr<Lib> lib;
    std::uint64_t generation = 0;
    {
        std::lock_guard lock(s.mu);
        if (auto it = s.bindings.find(key); it != s.bindings.end())
            return it->second;
        if (r.package_set && !s.libs.contains(set_key(r)))
            prune_released_sets(s, released); // a new package set: drop the ones nothing uses any more
        auto &l = s.libs[set_key(r)];
        if (!l)
        {
            l = std::make_shared<Lib>();
            l->paths = r.packages;
            l->set = r.package_set;
        }
        lib = l;
        entry = std::make_shared<BindingEntry>();
        entry->lib = lib;
        s.bindings[key] = entry;
        generation = s.generation;
    }
    if ((r.packages.empty() && !r.package_set) || (!guid && named.name.empty()))
    {
        std::lock_guard lock(s.mu);
        entry->error = guid || !named.name.empty() ? "No packages" : "No material";
        entry->state = BindingEntry::State::Failed;
        return entry;
    }
    const unsigned limit = request_limit(r);
    if (inline_resolve)
        resolve_into(lib, entry, guid, device, generation, true, limit, named);
    else
    {
        ++s.resolving;
        ComPtr<ID3D11Device> dev(device);
        ui::thumbnails_post([lib, entry, guid, dev, generation, limit, named] {
            resolve_into(lib, entry, guid, dev.Get(), generation, true, limit, named);
            --service().resolving;
        });
    }
    return entry;
}

// ---- render ---------------------------------------------------------------------------------------
std::shared_ptr<ModelEntry> model_for(Service &s, const MaterialPreviewRequest &r, const std::string &key,
                                      bool inline_parse)
{
    std::shared_ptr<ModelEntry> e;
    std::uint64_t generation = 0;
    {
        std::lock_guard lock(s.mu);
        if (auto it = s.models.find(key); it != s.models.end())
            return it->second;
        e = std::make_shared<ModelEntry>();
        e->keep = r.package_set;
        s.models[key] = e;
        generation = s.generation;
        if (r.model)
        {
            e->model = r.model;
            e->state = ModelEntry::State::Ready;
            return e;
        }
    }
    auto parse = [e, pkg = r.model_package, asset = r.model_asset, set = r.package_set, generation] {
        auto &s = service();
        {
            std::lock_guard lock(s.mu);
            if (s.generation != generation || !s.awake)
            {
                ++s.skipped;
                return;
            }
        }
        std::shared_ptr<const ModelPreview> m;
        std::string error;
        try
        {
            if (!pkg || !asset)
                throw Error("No model");
            m = std::make_shared<const ModelPreview>(preview_model(*pkg, *asset));
            // Thumbnails stand the model in its reference pose, as the map editor thumbnails do.
            if (set)
            {
                std::string note;
                if (auto posed = map::model_reference_pose(*set, *pkg, *asset, *m, note);
                    posed && posed->vertices.size() == m->vertices.size())
                    m = std::move(posed);
            }
        }
        catch (const std::exception &x)
        {
            error = x.what();
        }
        std::lock_guard lock(s.mu);
        if (s.generation != generation)
        {
            ++s.drained;
            return;
        }
        e->model = std::move(m);
        e->error = std::move(error);
        e->state = e->error.empty() ? ModelEntry::State::Ready : ModelEntry::State::Failed;
    };
    if (inline_parse)
        parse();
    else
    {
        ++s.resolving;
        ui::thumbnails_post([parse] {
            parse();
            --service().resolving;
        });
    }
    return e;
}

std::shared_ptr<ModelMesh> model_mesh(Gpu &g, const std::shared_ptr<const ModelPreview> &model)
{
    const ModelPreview &m = *model;
    for (auto it = g.models.begin(); it != g.models.end(); ++it)
        if (it->first == model)
        {
            if (it != g.models.begin())
                g.models.splice(g.models.begin(), g.models, it);
            return g.models.front().second;
        }
    auto out = std::make_shared<ModelMesh>();
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    auto lod0 = [&](const PreviewSubmesh &sm) {
        return sm.lod == 0 && sm.bodymodel == 0;
    };
    // Index count of a submesh clipped to the index buffer: a corrupt range never reads past it.
    auto index_count = [&](const PreviewSubmesh &sm) -> std::uint32_t {
        return sm.first_index >= m.indices.size()
                   ? 0u
                   : std::uint32_t(std::min<std::size_t>(sm.index_count, m.indices.size() - sm.first_index));
    };
    each_shown_vertex(m, [&](const PreviewVertex &v) {
        for (int a = 0; a < 3; ++a)
        {
            lo[a] = std::min(lo[a], v.position[a]);
            hi[a] = std::max(hi[a], v.position[a]);
        }
    });
    if (lo[0] > hi[0])
        throw Error("Model has no LOD 0 geometry");
    const float cx = (lo[0] + hi[0]) * .5f, cy = (lo[1] + hi[1]) * .5f, cz = lo[2];
    std::vector<V> verts;
    each_shown_vertex(m, [&](const PreviewVertex &v) {
        const auto &p = v.position;
        out->points.insert(out->points.end(), {p[0] - cx, p[1] - cy, p[2] - cz});
    });
    for (const auto &sm : m.submeshes)
    {
        if (!lod0(sm))
            continue;
        ModelRange r;
        r.first = UINT(verts.size());
        r.slot = sm.material_slot;
        if (sm.material_slot < m.materials.size())
        {
            r.guid = m.materials[sm.material_slot].guid;
            r.material = m.materials[sm.material_slot].name;
        }
        for (std::uint32_t k = 0, nk = index_count(sm); k + 2 < nk; k += 3)
        {
            std::uint32_t tri3[3] = {
                m.indices[sm.first_index + k], m.indices[sm.first_index + k + 2],
                m.indices[sm.first_index + k + 1]}; // CW model triangles re-wound to CCW like the native world path
            bool ok = true;
            for (auto ix : tri3)
                ok &= ix < m.vertices.size();
            if (!ok)
                continue;
            for (auto ix : tri3)
            {
                const auto &pv = m.vertices[ix];
                verts.push_back(vtx(pv.position[0] - cx, pv.position[1] - cy, pv.position[2] - cz, pv.normal[0],
                                    pv.normal[1], pv.normal[2], pv.uv[0], pv.uv[1]));
            }
        }
        r.count = UINT(verts.size()) - r.first;
        if (r.count)
            out->ranges.push_back(r);
    }
    if (verts.empty())
        throw Error("Model has no LOD 0 triangles");
    const double dx = hi[0] - lo[0], dy = hi[1] - lo[1], dz = hi[2] - lo[2];
    out->origin = {cx, cy, cz};
    out->material_search_paths = m.material_search_paths;
    out->radius = std::max(.5 * std::sqrt(dx * dx + dy * dy + dz * dz), 1.0);
    out->height = std::max(dz, 1e-3);
    out->half_x = dx * .5;
    out->half_y = dy * .5;
    D3D11_BUFFER_DESC vd{};
    vd.Usage = D3D11_USAGE_IMMUTABLE;
    vd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    vd.ByteWidth = UINT(verts.size() * sizeof(V));
    D3D11_SUBRESOURCE_DATA init{verts.data(), 0, 0};
    hr_check(g.device->CreateBuffer(&vd, &init, &out->mesh.vertices), "Create preview model mesh");
    const auto tangents = map::native_vertex_tangents(reinterpret_cast<const float *>(verts.data()),
                                                      kMapViewportVertexFloats, verts.size());
    vd.ByteWidth = UINT(tangents.size() * sizeof(map::NativeTangent));
    init.pSysMem = tangents.data();
    hr_check(g.device->CreateBuffer(&vd, &init, &out->mesh.tangents), "Create preview model tangents");
    out->mesh.count = UINT(verts.size());
    out->mesh.bytes = verts.size() * sizeof(V) + tangents.size() * sizeof(map::NativeTangent);
    g.models.emplace_front(model, out);
    while (g.models.size() > 8)
        g.models.pop_back();
    return out;
}

enum class Step
{
    Retry,
    Done,
    Failed
};
#include "material_preview_layer.inl"
#include "material_preview_surface.inl"
#include "material_preview_studio_job.inl"
Step render_job(Service &s, Job &job, bool blocking, std::string &error)
{
    Gpu &g = *s.gpu;
    auto &ctx = *g.context.Get();
    const LiveParams *live = job.live;
    // Geometry: sphere/cube with one material, or model LOD 0 with each submesh's material.
    const Mesh *mesh = nullptr;
    std::vector<ModelRange> ranges;
    double box[3] = {0, 0, 0};
    double height = 0, target_z = 0, occ_z = 0, occ_r = 0, bound = 0, centre_z = 0;
    std::uint64_t geometry_stamp = 0;
    std::shared_ptr<const ModelMesh> model_shape;
    if (!job.model_key.empty() || !(job.model_key = model_key(job.req)).empty())
    {
        auto me = model_for(s, job.req, job.model_key, blocking);
        {
            std::lock_guard lock(s.mu);
            if (me->state == ModelEntry::State::Parsing)
                return Step::Retry;
            if (me->state == ModelEntry::State::Failed)
            {
                error = me->error;
                return Step::Failed;
            }
        }
        std::shared_ptr<ModelMesh> mm;
        try
        {
            mm = model_mesh(g, me->model);
        }
        catch (const std::exception &e)
        {
            error = e.what();
            return Step::Failed;
        }
        model_shape = mm;
        mesh = &mm->mesh;
        ranges = mm->ranges;
        if (const auto &skins = me->model->skin_families; job.req.skin && job.req.skin < skins.size())
            for (auto &r : ranges)
                if (const auto &row = skins[job.req.skin];
                    r.slot < row.size() && row[r.slot] < me->model->materials.size())
                {
                    r.guid = me->model->materials[row[r.slot]].guid;
                    r.material = me->model->materials[row[r.slot]].name;
                }
        height = mm->radius;
        target_z = mm->height * .5;
        occ_z = std::min(mm->radius, mm->height * .5);
        occ_r = mm->radius * .55;
        geometry_stamp = reinterpret_cast<std::uintptr_t>(me->model.get());
        box[0] = mm->half_x;
        box[1] = mm->half_y;
        box[2] = mm->height * .5;
        job.name = me->model->name;
        job.family = "model";
        centre_z = box[2];
        bound = std::sqrt(box[0] * box[0] + box[1] * box[1] + box[2] * box[2]);
    }
    else
    {
        const int shape = job.req.shape == MaterialPreviewShape::Cube ? 1 : 0;
        mesh = &g.meshes[size_t(shape)];
        ranges.push_back({job.req.guid, 0, mesh->count, {}});
        height = shape ? kCubeHalf : kSphereRadius;
        target_z = height * .95;
        occ_z = shape ? kCubeHalf * .9 : kSphereRadius;
        occ_r = shape ? kCubeHalf * 1.15 : kSphereRadius;
        geometry_stamp = std::uint64_t(shape + 1);
        centre_z = height;
        bound = shape ? kCubeHalf * std::sqrt(3.0) : kSphereRadius;
    } // both meshes rest on the floor (z 0) around the z axis
    // Materials: authored surface textures (decoded on the workers at full resolution), a palette layer, or game
    // bindings (resolved in parallel on the workers).
    std::vector<std::shared_ptr<BindingEntry>> entries(ranges.size());
    bool waiting = false;
    std::string first_error;
    ComPtr<ID3D11ShaderResourceView> layer;
    SurfaceViews surface;
    std::shared_ptr<ProgramEntry> program; // authored surface code (wins over surface, layer and bindings)
    ProgramViews program_textures;
    if (job.req.program)
    {
        program = program_entry(s, g, *job.req.program);
        if (!program->error.empty())
        {
            error = program->error;
            return Step::Failed;
        }
        if (program_views(s, g, *program, *job.req.program, program_textures) == Step::Retry)
            return Step::Retry;
        if (job.name.empty())
            job.name = "Surface";
        if (job.family.empty())
            job.family = "designed";
    }
    else if (job.req.surface)
    {
        const auto state = surface_views(s, g, *job.req.surface, surface, error);
        if (state == Step::Retry)
            return Step::Retry;
        if (state == Step::Failed)
            return Step::Failed;
        if (job.name.empty())
            job.name = "Material";
        if (job.family.empty())
            job.family = "authored";
    }
    else if (job.req.layer)
        layer = prepare_layer(g, *job.req.layer);
    else
        for (size_t i = 0; i < ranges.size(); ++i)
        {
            NamedMaterial named;
            if (!ranges[i].guid)
            {
                if (model_shape)
                    named = {ranges[i].material, model_shape->material_search_paths, true};
                else
                    named.name = job.req.material_name;
            }
            const auto key = binding_key(job.req, ranges[i].guid, named);
            if (std::find(job.binding_keys.begin(), job.binding_keys.end(), key) == job.binding_keys.end())
                job.binding_keys.push_back(key);
            entries[i] = binding_for(s, job.req, ranges[i].guid, named, key, blocking, g.device.Get());
            std::lock_guard lock(s.mu);
            if (entries[i]->state == BindingEntry::State::Resolving)
                waiting = true;
            else if (entries[i]->state == BindingEntry::State::Failed)
            {
                if (first_error.empty())
                    first_error = entries[i]->error;
                entries[i].reset();
            }
        }
    if (job.req.camo || !job.req.camo_file.empty())
    {
        ComPtr<ID3D11ShaderResourceView> pattern;
        const auto state = texture_view(s, g, job.req.camo_file, job.req.camo, job.req.camo_srgb, pattern, &error);
        if (state == Step::Failed)
            return Step::Failed;
        waiting |= state == Step::Retry;
        std::lock_guard lock(s.mu);
        const auto &chosen = job.req.camo_materials;
        for (std::size_t i = 0; i < entries.size(); ++i)
        {
            auto &e = entries[i];
            if (!pattern || !e || e->state != BindingEntry::State::Ready)
                continue;
            const bool own = !chosen.empty();
            if (own ? std::find(chosen.begin(), chosen.end(), ranges[i].guid) == chosen.end() : !e->binding.takes_camo)
                continue;
            auto worn = std::make_shared<BindingEntry>(*e);
            worn->binding = e->binding.with_camo(pattern.Get(), own);
            e = std::move(worn);
        }
    }
    for (const auto &look : job.req.overrides)
    {
        std::vector<ComPtr<ID3D11ShaderResourceView>> held(look.textures.size());
        std::vector<std::pair<unsigned, ID3D11ShaderResourceView *>> views;
        bool read = true;
        for (std::size_t i = 0; i < held.size(); ++i)
        {
            const auto &t = look.textures[i];
            const auto state = texture_view(s, g, t.file, t.image, t.image ? t.srgb : true, held[i], &error);
            if (state == Step::Failed)
                return Step::Failed;
            read &= state == Step::Done;
            views.emplace_back(t.slot, held[i].Get());
        }
        waiting |= !read;
        if (!read)
            continue;
        std::lock_guard lock(s.mu);
        for (std::size_t i = 0; i < entries.size(); ++i)
        {
            auto &e = entries[i];
            if (!e || ranges[i].guid != look.material || e->state != BindingEntry::State::Ready)
                continue;
            auto worn = std::make_shared<BindingEntry>(*e);
            worn->binding = e->binding.with_override(
                g.device.Get(), views, look.parameters,
                look.cull ? std::optional(D3D11_CULL_MODE(look.cull)) : std::nullopt);
            e = std::move(worn);
        }
    }
    if (job.studio || job.req.studio)
        return studio_job(s, g, job, *mesh, ranges, entries, model_shape, waiting, blocking, first_error, surface, error);
    if (waiting)
        return Step::Retry;
    const bool own = bool(layer) || bool(job.req.surface) ||
                     bool(program); // drawn with a studio or designer shader instead of game bindings
    bool any = own;
    for (auto &e : entries)
        any |= e != nullptr;
    if (!any)
    {
        error = first_error.empty() ? "No material" : first_error;
        return Step::Failed;
    }
    if (job.family.empty())
        for (auto &e : entries)
            if (e)
            {
                job.name = e->binding.name;
                job.family = e->binding.shader_family;
                break;
            }
    // Under VRAM pressure the texture streamer starts big textures at their small mips: wait until every mip this
    // output samples is resident, so a preview never shows a streamed-down texture.
    if (!own && tex_stream::active())
    {
        const unsigned limit = request_limit(job.req);
        for (auto &e : entries)
            if (e)
                tex_stream::request_binding(e->binding, limit ? limit : 0xFFFFFFFFu);
        if (!tex_stream::settled())
        {
            if (blocking)
                tex_stream::frame_tick();
            return Step::Retry;
        }
    }
    // Game-shader ranges, in submesh order (translucent ones keep it: equal distances). The studio meshes are wound
    // counter-clockwise from outside (re-wound like the world path), the reverse of the game convention native_draw
    // expects; the sphere and cube are convex, so their blended ranges draw far faces, then near faces.
    std::vector<native_draw::Range> native_ranges;
    for (size_t i = 0; i < ranges.size(); ++i)
        if (entries[i])
        {
            native_draw::Range r;
            r.first = ranges[i].first;
            r.count = ranges[i].count;
            r.material = &entries[i]->binding;
            r.mirrored = true;
            r.convex = job.model_key.empty();
            native_ranges.push_back(r);
        }
    // Stages compile on the native compile pool; draw only once they are ready (no editor-shader stand-in).
    if (!g.native->ready(native_ranges))
        return Step::Retry;
    // Output: a square job image, or a live view's device-pixel rectangle. The supersampled target must fit a
    // D3D11 texture.
    constexpr unsigned kMaxOut = unsigned(D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION / kSupersample);
    const unsigned side = std::clamp(job.req.side ? job.req.side : 640u, 1u, kMaxOut);
    const unsigned out_w = live ? std::clamp(live->width, 1u, kMaxOut) : side,
                   out_h = live ? std::clamp(live->height, 1u, kMaxOut) : side;
    Targets &tg = live ? *live->targets : g.targets;
    ensure_targets(g.device.Get(), tg, out_w, out_h, live != nullptr);
    const unsigned w = out_w * kSupersample, h = out_h * kSupersample;
    const bool transparent = live ? live->transparent : job.req.transparent;
    // Camera: placed on the sun side of ReBuild's default sun (light from the front left), slightly above;
    // reverse-Z finite projection like the map viewport.
    const bool is_model = !job.model_key.empty();
    const double fov = 26 * 3.14159265358979323846 / 180, focal = 1 / std::tan(fov * .5);
    const double pitch = live ? double(live->orbit.pitch) : .25,
                 yaw = 3.1966 + job.req.orbit * .01745329252 + (live ? double(live->orbit.yaw) : 0.0);
    // Model images (thumbnails, inspector renders): the view that shows the most of the model's own box, as every asset
    // thumbnail takes it (thumbnail_view::showing); the request's orbit turns it. Live views keep their orbit.
    const bool model_view = is_model && !live && model_shape && !model_shape->points.empty();
    const auto model_basis =
        model_view ? thumbnail_view::showing({model_shape->half_x * 2, model_shape->half_y * 2, model_shape->height},
                                             job.req.orbit * .01745329252)
                   : thumbnail_view::Basis{};
    const map::Vec3 dir =
        model_view ? map::Vec3{model_basis.forward[0], model_basis.forward[1], model_basis.forward[2]}
                   : map::Vec3{std::sin(yaw) * std::cos(pitch), std::cos(yaw) * std::cos(pitch), -std::sin(pitch)};
    const map::Vec3 forward = map::normalized(dir),
                    right = map::normalized(map::cross(forward, std::abs(forward.z) > .999
                                                                    ? map::Vec3{std::sin(yaw), std::cos(yaw), 0}
                                                                    : map::Vec3{0, 0, 1})),
                    up = map::cross(right, forward);
    map::Vec3 target{0, 0, target_z};
    double model_near = 0, distance = 0, proj_x = focal / job.req.aspect, proj_y = focal / job.req.aspect;
    if (live)
    {
        // Live views frame the mesh's bounding sphere in the shorter side of the view, so no orbit, pitch or
        // aspect ratio crops it; zoom moves the camera.
        const double shorter = double(std::min(out_w, out_h));
        proj_x = focal * shorter / out_w;
        proj_y = focal * shorter / out_h;
        target = {0, 0, centre_z};
        const double fit = bound / std::sin(fov * .5);
        distance = std::max(fit / std::max(double(live->orbit.zoom), 1e-3), bound * 1.02);
    }
    else
    {
        // Models: fit the bounding box. Each of its 8 corners must project inside 80% of the frame (tall thin
        // models fill the height).
        distance = height * (job.req.aspect > 1 && job.req.shape == MaterialPreviewShape::Sphere ? 1.055 : 1.55) /
                   std::tan(fov * .5) * 1.08;
        if (is_model)
        {
            distance = 0;
            for (int c = 0; c < 8; ++c)
            {
                const map::Vec3 p{c & 1 ? box[0] : -box[0], c & 2 ? box[1] : -box[1], (c & 4 ? box[2] : -box[2])};
                const double z = map::dot(p, forward);
                distance = std::max({distance, std::abs(map::dot(p, right)) * focal / .8 - z,
                                     std::abs(map::dot(p, up)) * focal / .8 - z});
            }
            distance = std::max(distance, height * 1.1);
        }
        // Model images: fit the actual LOD 0 points, centred, so the model fills the frame whatever its shape.
        if (model_view)
        {
            const auto &pts = model_shape->points;
            const auto fit = thumbnail_view::fit_centred(model_basis, proj_x, proj_y, kModelFill, [&](auto visit) {
                for (size_t k = 0; k + 2 < pts.size(); k += 3)
                    visit(double(pts[k]), double(pts[k + 1]), double(pts[k + 2]) - target_z);
            });
            if (fit.valid)
            {
                distance = fit.distance;
                model_near = fit.nearest;
                target = {fit.shift[0], fit.shift[1], target_z + fit.shift[2]};
            }
        }
    }
    const map::Vec3 eye = target - dir * distance;
    const double floor_extent = std::max(1200.0, occ_r * 6);
    const double n = live             ? std::max((distance - bound) * .5, distance * .002)
                     : model_near > 0 ? model_near * .5
                     : is_model       ? distance * .03
                                      : distance * .25,
                 f = live       ? distance + bound + floor_extent * 2
                     : is_model ? distance + height * 30
                                : distance * 8,
                 A = -n / (f - n), B = n * f / (f - n);
    CameraConstants cam{
        {float(eye.x), float(eye.y), float(eye.z), 0},      {float(right.x), float(right.y), float(right.z), 0},
        {float(up.x), float(up.y), float(up.z), 0},         {float(forward.x), float(forward.y), float(forward.z), 0},
        {float(proj_x), float(proj_y), float(A), float(B)}, {0, 0, 0, 0}};
    // The same projection as the studio camera (editorProject) as a row-vector matrix for native_draw:
    // clip = (dot(p, right) * x, dot(p, up) * y, dot(p, forward) * A + B, dot(p, forward)), p = world - eye.
    native_draw::Camera native_camera;
    {
        auto &m = native_camera.view_projection;
        const map::Vec3 axes[4] = {right * proj_x, up * proj_y, forward * A, forward};
        for (int c = 0; c < 4; ++c)
        {
            m[0 * 4 + c] = float(axes[c].x);
            m[1 * 4 + c] = float(axes[c].y);
            m[2 * 4 + c] = float(axes[c].z);
            m[3 * 4 + c] = float(-map::dot(eye, axes[c]) + (c == 2 ? B : 0.0));
        }
        native_camera.eye = {float(eye.x), float(eye.y), float(eye.z)};
        native_camera.z_near = float(n);
        native_camera.z_far = float(f);
    }
    // Sun: the editor default, turned about the vertical axis by the view's light angle.
    map::Vec3 sun = kToSun;
    if (model_view)
    {
        const double turn = model_basis.eye_azimuth - std::atan2(-std::cos(3.1966), -std::sin(3.1966)),
                     c = std::cos(turn), sn = std::sin(turn);
        sun = {kToSun.x * c - kToSun.y * sn, kToSun.x * sn + kToSun.y * c, kToSun.z};
    } // same light relative to the camera as the studio view
    if (live && live->orbit.light != 0)
    {
        const double c = std::cos(live->orbit.light), sn = std::sin(live->orbit.light);
        sun = {kToSun.x * c - kToSun.y * sn, kToSun.x * sn + kToSun.y * c, kToSun.z};
    }
    if (job.req.lighting == 2)
        sun = {-sun.x, -sun.y, sun.z}; // rim light: from behind
    map::NativeFrame nf;
    nf.camera_origin[0] = float(eye.x);
    nf.camera_origin[1] = float(eye.y);
    nf.camera_origin[2] = float(eye.z);
    nf.sun_direction[0] = float(sun.x);
    nf.sun_direction[1] = float(sun.y);
    nf.sun_direction[2] = float(sun.z);
    nf.render_target_size[0] = float(w);
    nf.render_target_size[1] = float(h);
    nf.z_near = float(n);
    nf.z_far = float(f);
    // Game shaders and the user's own textures stand in the studio's light rig, as the model thumbnails do: key light,
    // reflection cube and directional ambient, all turned to the sun. Designed surface code and palette layers have an
    // environment made from their sun and sky, so they keep those.
    const float sun_scale = job.req.lighting == 1 ? 1.6f : job.req.lighting == 2 ? .65f : 1.f,
                sky_scale = job.req.lighting == 1 ? 1.45f : job.req.lighting == 2 ? .4f : 1.f;
    const auto to_studio = preview_studio::orientation_for_key(sun.x, sun.y);
    const bool studio_light = !program && !layer;
    nf.environment_cube = studio_light ? g.studio_cube.get(g.device.Get(), &ctx, to_studio) : nullptr;
    if (studio_light && !nf.environment_cube)
    {
        static std::string logged;
        if (std::exchange(logged, g.studio_cube.last_error()) != g.studio_cube.last_error())
            std::fprintf(stderr, "[material preview] studio reflections: %s\n", logged.c_str());
    }
    for (int k = 0; k < 3; ++k)
    {
        nf.sun_color[k] = (nf.environment_cube ? preview_studio::key_color : kSunColor) * sun_scale;
        nf.sky_color[k] = (nf.environment_cube ? preview_studio::studio_ambient().mean[k] : kSkyColor) * sky_scale;
    }
    if (nf.environment_cube)
        preview_studio::ambient_gradient(to_studio, nf.sky_color, nf.ambient_gradient);
    // Saved so the caller's frame (backbuffer, viewport) is untouched.
    ComPtr<ID3D11RenderTargetView> saved_rtv;
    ComPtr<ID3D11DepthStencilView> saved_dsv;
    ctx.OMGetRenderTargets(1, &saved_rtv, &saved_dsv);
    UINT saved_vp_count = 1;
    D3D11_VIEWPORT saved_vp{};
    ctx.RSGetViewports(&saved_vp_count, &saved_vp);
    bool restored = false;
    auto restore = [&] {
        if (std::exchange(restored, true))
            return;
        ID3D11ShaderResourceView *none[D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT] = {};
        ctx.PSSetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, none);
        ID3D11RenderTargetView *rtv = saved_rtv.Get();
        ctx.OMSetRenderTargets(1, &rtv, saved_dsv.Get());
        if (saved_vp_count)
            ctx.RSSetViewports(1, &saved_vp);
        ctx.GSSetShader(nullptr, nullptr, 0);
    };
    // A throw from here on (shadow update, readback texture) must not leave the caller's frame on preview targets.
    struct RestoreOnExit
    {
        decltype(restore) &fn;
        ~RestoreOnExit() { fn(); }
    } restore_on_exit{restore};
    // Sun shadow from the map viewport shadow system (floor and studio surfaces receive; casters use each
    // material's alpha).
    std::vector<MapViewportShadowRange> casters;
    std::uint64_t material_stamp = 0;
    for (size_t i = 0; i < ranges.size(); ++i)
        if (entries[i] || own)
        {
            MapViewportShadowRange c{};
            c.first = ranges[i].first;
            c.count = ranges[i].count;
            c.material = own ? nullptr : &entries[i]->binding;
            c.minimum = {-height * 1.8, -height * 1.8, 0};
            c.maximum = {height * 1.8, height * 1.8, height * 2.1 + target_z};
            c.has_bounds = true;
            casters.push_back(c);
            material_stamp = material_stamp * 1099511628211ull ^
                             (ranges[i].guid ? ranges[i].guid : std::hash<std::string>{}(ranges[i].material));
        }
    MapViewportShadowRequest sr{};
    sr.center = {0, 0, target_z};
    sr.half_extent = std::clamp(height * 2.2, 64.0,
                                16384.0); /* the shadow system accepts 64..16384 units; small props failed below */
    sr.light = sun;
    sr.geometry_stamp = geometry_stamp;
    sr.material_stamp = material_stamp;
    sr.frame_serial = ++g.shadow_serial;
    sr.resolution = kShadowResolution;
    sr.pcf_radius = 2;
    sr.vertex_stride = sizeof(V);
    sr.force_update = true;
    std::string shadow_error;
    const bool shadow_ok = g.shadow->update(mesh->vertices.Get(), mesh->count, casters, sr, shadow_error);
    // Frame constants.
    ctx.UpdateSubresource(g.camera.Get(), 0, nullptr, &cam, 0, 0);
    const float key = kSunColor * sun_scale, fill = kSkyColor * sky_scale;
    StudioConstants st{{float(sun.x), float(sun.y), float(sun.z), 0}, {key, key, key, 0},
                       {fill, fill, fill, 0},          {0, 0, float(occ_z), float(occ_r)},
                       {preview_studio::floor_albedo[0], preview_studio::floor_albedo[1], preview_studio::floor_albedo[2],
                        transparent ? 1.f : 0.f},  {float(w), float(h), float(kSupersample), 1}};
    ctx.UpdateSubresource(g.studio.Get(), 0, nullptr, &st, 0, 0);
    if (nf.environment_cube) // the boxes are aimed at the model: the floor takes the key light and the ceiling's light
        for (int k = 0; k < 3; ++k)
        {
            st.sun_color[k] = nf.sun_color[k];
            st.sky[k] = preview_studio::room_ceiling[k] * sky_scale;
        }
    ctx.UpdateSubresource(g.stage.Get(), 0, nullptr, &st, 0, 0);
    const float clear[4] = {0, 0, 0, transparent ? 0.f : 1.f};
    ID3D11RenderTargetView *rtv = tg.hdr_msaa_rtv.Get();
    ctx.OMSetRenderTargets(1, &rtv, tg.dsv.Get());
    ctx.ClearRenderTargetView(rtv, clear);
    ctx.ClearDepthStencilView(tg.dsv.Get(), D3D11_CLEAR_DEPTH, 0, 0);
    D3D11_VIEWPORT vp{0, 0, float(w), float(h), 0, 1};
    ctx.RSSetViewports(1, &vp);
    ctx.RSSetState(g.raster.Get());
    ctx.HSSetShader(nullptr, nullptr, 0);
    ctx.DSSetShader(nullptr, nullptr, 0);
    ctx.GSSetShader(nullptr, nullptr, 0);
    ID3D11Buffer *cbs[2] = {g.camera.Get(), g.studio.Get()}, *stage[2] = {g.camera.Get(), g.stage.Get()};
    auto draw_backdrop = [&] {
        ctx.OMSetBlendState(nullptr, nullptr, 0xffffffff);
        ctx.OMSetDepthStencilState(g.depth_off.Get(), 0);
        ctx.IASetInputLayout(nullptr);
        ctx.IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx.VSSetShader(g.full_vs.Get(), nullptr, 0);
        ctx.PSSetShader(g.backdrop_ps.Get(), nullptr, 0);
        ctx.PSSetConstantBuffers(0, 2, stage);
        ctx.Draw(3, 0);
    };
    auto draw_floor = [&] {
        ctx.OMSetBlendState(nullptr, nullptr, 0xffffffff);
        ctx.OMSetDepthStencilState(g.depth_opaque.Get(), 0);
        ctx.IASetInputLayout(nullptr);
        ctx.IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx.VSSetShader(g.ground_vs.Get(), nullptr, 0);
        ctx.GSSetShader(nullptr, nullptr, 0);
        ctx.VSSetConstantBuffers(0, 2, stage);
        ctx.PSSetShader(g.ground_ps.Get(), nullptr, 0);
        ctx.PSSetConstantBuffers(0, 2, stage);
        g.shadow->bind_receiver(shadow_ok);
        ctx.Draw(6, 0);
    };
    // The floor is seen from above only; a camera below it looks at the mesh's underside.
    const bool floor_visible = !transparent && eye.z > 0;
    if (!transparent)
        draw_backdrop();
    if (program)
    {
        ctx.OMSetBlendState(nullptr, nullptr, 0xffffffff);
        ctx.RSSetState(g.raster.Get());
        g.shadow->bind_receiver(shadow_ok);
        draw_program(g, ctx, *mesh, cbs, *program, *job.req.program, program_textures, live ? live->time : 0.0,
                     job.req.flat);
    }
    else if (job.req.surface)
    {
        ctx.IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx.OMSetBlendState(nullptr, nullptr, 0xffffffff);
        ctx.RSSetState(g.raster.Get());
        g.shadow->bind_receiver(shadow_ok);
        draw_surface(g, ctx, *mesh, nf.environment_cube ? stage : cbs, surface, *job.req.surface, !transparent, 0, ~0u,
                     nullptr, nf.environment_cube ? &nf : nullptr);
    }
    else if (layer)
        draw_layer(g, ctx, *mesh, cbs, layer.Get());
    // Game PSs through native_draw: opaque ranges, the floor, the opaque scene depth copy for depthBuffer readers
    // (t73: depth-blend water, soft edges, fog cards), then translucent ranges, as the map viewport orders them.
    // Ranges the game PS cannot draw on the studio mesh fall back to the material's own textures through the studio
    // surface shader; a game PS whose stages are still compiling retries the job instead.
    bool stale = false;
    native_draw::Mesh native_mesh;
    native_mesh.vertices = mesh->vertices;
    native_mesh.tangents = mesh->tangents;
    native_mesh.vertex_count = mesh->count; // triangle list without an index buffer
    native_mesh.bytes = std::size_t(mesh->bytes);
    native_draw::Pass native_pass;
    native_pass.color = tg.hdr_msaa_rtv.Get();
    native_pass.depth = tg.dsv.Get();
    native_pass.depth_view = tg.depth_msaa_srv.Get();
    native_pass.width = w;
    native_pass.height = h;
    native_draw::Hooks hooks;
    hooks.draw_non_color = true; // a depth-only or shadow-only material previews its own textures
    if (floor_visible)
        hooks.after_opaque = draw_floor;
    hooks.fallback = [&](const native_draw::Range &r, bool) {
        if (native_drawable(*r.material) && g.native->stages().pending())
        {
            stale = true;
            return;
        }
        draw_binding_surface(g, ctx, *mesh, cbs, *r.material, r.first, r.count, shadow_ok);
    };
    g.native->draw(&ctx, nf, native_camera, native_mesh, native_ranges, native_pass, hooks);
    ctx.RSSetState(g.raster.Get());
    if (stale)
    {
        error = "Game vertex stages are not ready";
        restore();
        return Step::Retry;
    }
    ctx.ResolveSubresource(tg.hdr.Get(), 0, tg.hdr_msaa.Get(), 0, DXGI_FORMAT_R16G16B16A16_FLOAT);
    {
        const unsigned bw = std::max(1u, w / 4), bh = std::max(1u, h / 4);
        ID3D11SamplerState *smp = g.linear.Get();
        ctx.PSSetSamplers(0, 1, &smp);
        ID3D11Buffer *post = g.post.Get();
        ctx.PSSetConstantBuffers(2, 1, &post);
        ctx.OMSetBlendState(nullptr, nullptr, 0xffffffff);
        ctx.OMSetDepthStencilState(g.depth_off.Get(), 0);
        ctx.IASetInputLayout(nullptr);
        ctx.VSSetShader(g.full_vs.Get(), nullptr, 0);
        ctx.GSSetShader(nullptr, nullptr, 0);
        D3D11_VIEWPORT bv{0, 0, float(bw), float(bh), 0, 1};
        ctx.RSSetViewports(1, &bv);
        auto pass = [&](ID3D11RenderTargetView *target, ID3D11PixelShader *ps, ID3D11ShaderResourceView *source,
                        float dx, float dy) {
            const float po[4] = {kBloomStrength, kBloomThreshold, dx, dy};
            ctx.UpdateSubresource(g.post.Get(), 0, nullptr, po, 0, 0);
            ID3D11ShaderResourceView *none[2] = {};
            ctx.PSSetShaderResources(0, 2, none);
            ctx.OMSetRenderTargets(1, &target, nullptr);
            ctx.PSSetShader(ps, nullptr, 0);
            ctx.PSSetShaderResources(0, 1, &source);
            ctx.Draw(3, 0);
        };
        pass(tg.bloom_a_rtv.Get(), g.bright_ps.Get(), tg.hdr_srv.Get(), 0, 0);
        pass(tg.bloom_b_rtv.Get(), g.blur_ps.Get(), tg.bloom_a_srv.Get(), 1.f / bw, 0);
        pass(tg.bloom_a_rtv.Get(), g.blur_ps.Get(), tg.bloom_b_srv.Get(), 0, 1.f / bh);
        const float po[4] = {kBloomStrength, kBloomThreshold, 0, 0};
        ctx.UpdateSubresource(g.post.Get(), 0, nullptr, po, 0, 0);
        ID3D11ShaderResourceView *none[2] = {};
        ctx.PSSetShaderResources(0, 2, none);
    }
    ID3D11RenderTargetView *out = tg.ldr_rtv.Get();
    ctx.OMSetRenderTargets(1, &out, nullptr);
    D3D11_VIEWPORT ov{0, 0, float(out_w), float(out_h), 0, 1};
    ctx.RSSetViewports(1, &ov);
    ctx.OMSetBlendState(nullptr, nullptr, 0xffffffff);
    ctx.OMSetDepthStencilState(g.depth_off.Get(), 0);
    ctx.IASetInputLayout(nullptr);
    ctx.VSSetShader(g.full_vs.Get(), nullptr, 0);
    ctx.GSSetShader(nullptr, nullptr, 0);
    ctx.PSSetShader(g.composite_ps.Get(), nullptr, 0);
    ctx.PSSetConstantBuffers(0, 2, cbs);
    ID3D11ShaderResourceView *srcs[2] = {tg.hdr_srv.Get(), tg.bloom_a_srv.Get()};
    ctx.PSSetShaderResources(0, 2, srcs);
    ctx.Draw(3, 0);
    if (live)
    {
        restore();
        g.native->engine().invalidate();
        ++s.renders;
        {
            std::lock_guard lock(s.mu);
            if (!s.awake)
                ++s.violations;
        }
        return Step::Done;
    } // shown straight from the output texture
    D3D11_TEXTURE2D_DESC sd{};
    tg.ldr->GetDesc(&sd);
    sd.Usage = D3D11_USAGE_STAGING;
    sd.BindFlags = 0;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    job.staging.Reset();
    hr_check(g.device->CreateTexture2D(&sd, nullptr, &job.staging), "Create preview readback");
    ctx.CopyResource(job.staging.Get(), tg.ldr.Get());
    restore();
    g.native->engine().invalidate();
    job.readback = true;
    ++s.renders;
    {
        std::lock_guard lock(s.mu);
        if (!s.awake)
            ++s.violations;
    }
    return Step::Done;
}

bool read_back(Gpu &g, Job &job, bool blocking, MaterialPreviewImage &result)
{
    D3D11_MAPPED_SUBRESOURCE m{};
    const auto hr = g.context->Map(job.staging.Get(), 0, D3D11_MAP_READ, blocking ? 0 : D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING)
        return false;
    hr_check(hr, "Read material preview");
    D3D11_TEXTURE2D_DESC d{};
    job.staging->GetDesc(&d);
    result.image.width = d.Width;
    result.image.height = d.Height;
    result.image.rgba.resize(size_t(d.Width) * d.Height * 4);
    for (unsigned y = 0; y < d.Height; ++y)
        std::memcpy(&result.image.rgba[size_t(y) * d.Width * 4],
                    static_cast<const std::uint8_t *>(m.pData) + size_t(y) * m.RowPitch, size_t(d.Width) * 4);
    g.context->Unmap(job.staging.Get(), 0);
    job.staging.Reset();
    return true;
}

void store_image(Service &s, ui::ThumbKey key, std::shared_ptr<const MaterialPreviewImage> image)
{
    s.image_bytes += image->image.rgba.size();
    s.images.emplace_front(key, std::move(image));
    while (s.image_bytes > kImageCacheBytes && s.images.size() > 1)
    {
        s.image_bytes -= s.images.back().second->image.rgba.size();
        s.images.pop_back();
    }
}
std::shared_ptr<const MaterialPreviewImage> find_image(Service &s, ui::ThumbKey key)
{
    for (auto it = s.images.begin(); it != s.images.end(); ++it)
        if (it->first == key)
        {
            if (it != s.images.begin())
                s.images.splice(s.images.begin(), s.images, it);
            return s.images.front().second;
        }
    return nullptr;
}

void finish(Service &s, Job &job, MaterialPreviewImage result)
{
    auto shared = std::make_shared<const MaterialPreviewImage>(std::move(result));
    // RSR_MATERIAL_TRACE=1: one line per failed preview, the same reason the UI shows.
    if (!shared->cancelled && !shared->error.empty() && rsr::env_setting("RSR_MATERIAL_TRACE"))
        std::fprintf(stderr, "[material-preview-failed] matl %016llx %s: %s\n",
                     static_cast<unsigned long long>(job.req.guid), shared->name.c_str(), shared->error.c_str());
    std::vector<std::shared_ptr<Waiter>> waiters;
    std::vector<std::shared_ptr<BindingEntry>> dropped; // released after the lock
    {
        std::lock_guard lock(s.mu);
        if (!shared->cancelled)
            store_image(s, job.key, shared);
        waiters.swap(job.waiters);
        job.done = true;
        // Thumbnails release their material (textures) at once; large previews keep the last few for re-renders.
        for (const auto &key : job.binding_keys)
        {
            bool shared_key = false;
            for (auto &j : s.jobs)
                if (!j->done && std::find(j->binding_keys.begin(), j->binding_keys.end(), key) != j->binding_keys.end())
                {
                    shared_key = true;
                    break;
                }
            if (shared_key)
                continue;
            if (!large_request(job.req))
            {
                if (auto it = s.bindings.find(key); it != s.bindings.end())
                {
                    dropped.push_back(std::move(it->second));
                    s.bindings.erase(it);
                }
            }
            else
            {
                s.large_mru.remove(key);
                s.large_mru.push_front(key);
                while (s.large_mru.size() > kLargeBindings * 8)
                {
                    if (auto it = s.bindings.find(s.large_mru.back()); it != s.bindings.end())
                    {
                        dropped.push_back(std::move(it->second));
                        s.bindings.erase(it);
                    }
                    s.large_mru.pop_back();
                }
            }
        }
        if (!job.model_key.empty() && !large_request(job.req))
            s.models.erase(job.model_key);
    }
    for (auto &w : waiters)
    {
        std::lock_guard lock(w->mu);
        w->result = *shared;
        w->done = true;
        w->cv.notify_all();
    }
}

void fill_names(Service &, const Job &job, MaterialPreviewImage &r)
{
    r.name = job.name;
    r.family = job.family;
}

// Runs on the render thread. budget_ms bounds CPU time (renders stop once it is spent; hard cap 32).
void pump(Service &s, double budget_ms, bool blocking)
{
    if (!s.gpu)
        return;
    ++s.pumps;
    const auto start = Clock::now();
    int renders = 0;
    std::vector<std::shared_ptr<Job>> work;
    {
        std::lock_guard lock(s.mu);
        if (!s.awake)
        {
            ++s.violations;
            return;
        }
        work.assign(s.jobs.begin(), s.jobs.end());
    }
    for (auto &job : work)
    {
        if (!blocking && std::chrono::duration<double, std::milli>(Clock::now() - start).count() > budget_ms)
            break;
        try
        {
            if (job->readback)
            {
                MaterialPreviewImage r;
                if (!read_back(*s.gpu, *job, blocking, r))
                    continue;
                fill_names(s, *job, r);
                finish(s, *job, std::move(r));
                continue;
            }
            if (renders >= 32 && !blocking)
                break;
            std::string error;
            const auto step = render_job(s, *job, blocking, error);
            if (step == Step::Done)
            {
                ++renders;
                if (blocking)
                {
                    MaterialPreviewImage r;
                    read_back(*s.gpu, *job, true, r);
                    fill_names(s, *job, r);
                    finish(s, *job, std::move(r));
                }
            }
            else if (step == Step::Failed)
            {
                MaterialPreviewImage r;
                r.error = error;
                fill_names(s, *job, r);
                finish(s, *job, std::move(r));
            }
        }
        catch (const std::exception &e)
        {
            MaterialPreviewImage r;
            r.error = e.what();
            finish(s, *job, std::move(r));
        }
    }
    std::lock_guard lock(s.mu);
    s.jobs.remove_if([](const std::shared_ptr<Job> &j) { return j->done; });
}

// Drops pipeline references to preview objects without touching the caller's render target or viewport.
void unbind_all(ID3D11DeviceContext &c)
{
    std::array<ID3D11ShaderResourceView *, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT> srv{};
    std::array<ID3D11Buffer *, D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT> cb{};
    std::array<ID3D11SamplerState *, D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT> smp{};
    std::array<ID3D11Buffer *, D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT> vb{};
    std::array<UINT, D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT> zero{};
    c.PSSetShaderResources(0, UINT(srv.size()), srv.data());
    c.VSSetShaderResources(0, UINT(srv.size()), srv.data());
    c.GSSetShaderResources(0, UINT(srv.size()), srv.data());
    c.PSSetConstantBuffers(0, UINT(cb.size()), cb.data());
    c.VSSetConstantBuffers(0, UINT(cb.size()), cb.data());
    c.GSSetConstantBuffers(0, UINT(cb.size()), cb.data());
    c.PSSetSamplers(0, UINT(smp.size()), smp.data());
    c.VSSetSamplers(0, UINT(smp.size()), smp.data());
    c.IASetVertexBuffers(0, UINT(vb.size()), vb.data(), zero.data(), zero.data());
    c.IASetIndexBuffer(nullptr, DXGI_FORMAT_UNKNOWN, 0);
    c.IASetInputLayout(nullptr);
    c.VSSetShader(nullptr, nullptr, 0);
    c.PSSetShader(nullptr, nullptr, 0);
    c.GSSetShader(nullptr, nullptr, 0);
    c.RSSetState(nullptr);
    c.OMSetBlendState(nullptr, nullptr, 0xffffffff);
    c.OMSetDepthStencilState(nullptr, 0);
    c.Flush();
}
void remove_hook(Service &s)
{
    if (s.hook && s.hook_context)
    {
        ImGui::RemoveContextHook(s.hook_context, s.hook);
    }
    s.hook = 0;
    s.hook_context = nullptr;
}

void release_all(Service &s)
{
    // Caller holds no lock. Cancels waiters, drops jobs, bindings, libraries (packages) and every GPU object.
    std::list<std::shared_ptr<Job>> jobs;
    std::unordered_map<std::string, std::shared_ptr<BindingEntry>> bindings;
    std::unordered_map<std::string, std::shared_ptr<Lib>> libs;
    std::unique_ptr<Gpu> gpu;
    std::unordered_map<std::string, std::shared_ptr<SurfaceTexture>> textures;
    std::unordered_map<std::string, std::shared_ptr<LiveView>> views;
    std::unordered_map<std::string, std::shared_ptr<ProgramEntry>> programs;
    {
        std::lock_guard lock(s.mu);
        if (!s.awake && !s.gpu && s.jobs.empty() && s.bindings.empty() && s.live_views.empty() &&
            s.surface_textures.empty() && s.programs.empty())
            return;
        s.awake = false;
        ++s.generation;
        jobs.swap(s.jobs);
        textures.swap(s.surface_textures);
        views.swap(s.live_views);
        programs.swap(s.programs);
        bindings.swap(s.bindings);
        libs.swap(s.libs);
        s.large_mru.clear();
        s.models.clear();
        gpu = std::move(s.gpu);
        if (!jobs.empty())
        {
            ++s.epoch;
        }
        ++s.hibernations;
    }
    for (auto &job : jobs)
    {
        ++s.cancelled;
        for (auto &w : job->waiters)
        {
            std::lock_guard lock(w->mu);
            w->result.cancelled = true;
            w->result.error = "Preview paused";
            w->done = true;
            w->cv.notify_all();
        }
    }
    jobs.clear();
    bindings.clear();
    libs.clear();
    views.clear();
    programs.clear();
    textures.clear();
    if (gpu && gpu->context)
        unbind_all(*gpu->context.Get());
    gpu.reset();
    remove_hook(s);
}

void frame_hook(ImGuiContext *context, ImGuiContextHook *)
{
    auto &s = service();
    bool awake;
    {
        std::lock_guard lock(s.mu);
        awake = s.awake;
    }
    if (!awake)
    {
        ++s.violations;
        remove_hook(s);
        return;
    }
    const int frame = context->FrameCount;
    if ((s.predicate && s.predicate() && frame - s.last_tick >= 1) || frame - s.last_tick > kIdleFrames)
    {
        material_preview_hibernate();
        return;
    }
    if (frame - s.last_tick <= 1)
        pump(s, 3.0, false);
    prune_live(s, frame);
}

void wake(Service &s)
{
    static const int registered = ui::hibernate::register_service(
        "Material preview", [] { material_preview_hibernate(); }, {},
        [] {
            const auto st = material_preview_stats();
            return ui::hibernate::Usage{unsigned(service().resolving.load()), st.owned_vram};
        });
    (void)registered;
    if (s.predicate && s.predicate())
        return;
    {
        std::lock_guard lock(s.mu);
        s.awake = true;
    }
    if (!s.hook)
    {
        ImGuiContext *ctx = ImGui::GetCurrentContext();
        if (ctx)
        {
            ImGuiContextHook h{};
            h.Type = ImGuiContextHookType_NewFramePre;
            h.Callback = &frame_hook;
            s.hook = ImGui::AddContextHook(ctx, &h);
            s.hook_context = ctx;
        }
    }
    if (!s.gpu)
    {
        if (auto *device = ui::thumbnails_device())
        {
            try
            {
                create_gpu(s, device, ui::thumbnails_context());
            }
            catch (const std::exception &e)
            {
                std::fprintf(stderr, "material preview: %s\n", e.what());
            }
        }
    }
}

std::shared_ptr<Job> enqueue(Service &s, const MaterialPreviewRequest &r, std::shared_ptr<Waiter> waiter)
{
    const auto key = material_preview_key(r);
    std::lock_guard lock(s.mu);
    // Hibernated: nothing is queued (a job would hold work for a sleeping service); a waiter is released at once.
    if (!s.awake)
    {
        ++s.cancelled;
        if (waiter)
        {
            std::lock_guard l(waiter->mu);
            waiter->result.cancelled = true;
            waiter->result.error = "Preview paused";
            waiter->done = true;
        }
        return nullptr;
    }
    for (auto &j : s.jobs)
        if (j->key == key && !j->done)
        {
            if (waiter)
                j->waiters.push_back(std::move(waiter));
            return j;
        }
    auto j = std::make_shared<Job>();
    j->req = r;
    j->key = key;
    if (waiter)
        j->waiters.push_back(std::move(waiter));
    s.jobs.push_back(j);
    return j;
}

std::uint64_t process_vram(ID3D11Device *device)
{
    ComPtr<IDXGIDevice> dx;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&dx))))
        return 0;
    ComPtr<IDXGIAdapter> a;
    if (FAILED(dx->GetAdapter(&a)))
        return 0;
    ComPtr<IDXGIAdapter3> a3;
    if (FAILED(a.As(&a3)))
        return 0;
    DXGI_QUERY_VIDEO_MEMORY_INFO info{};
    if (FAILED(a3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)))
        return 0;
    return info.CurrentUsage;
}
} // namespace

ui::ThumbKey material_preview_key(const MaterialPreviewRequest &r)
{
    return ui::thumb_key("matpreview:" + request_identity(r) + ":" + std::to_string(r.layer_key) + ":" +
                         std::to_string(r.orbit) + ":" + std::to_string(r.lighting) + ":" + std::to_string(r.aspect) +
                         (r.shape == MaterialPreviewShape::Cube ? ":cube:" : ":sphere:") + std::to_string(r.side) +
                         (r.transparent ? ":transparent" : "") + (r.studio ? studio_identity(r.studio) : ""));
}
std::string material_preview_program_error(const MaterialPreviewRequest &r)
{
    if (!r.program)
        return {};
    const auto &p = *r.program;
    std::vector<std::pair<int, std::string>> keys; // texture index -> cache key
    for (const auto &[i, img] : p.textures)
        if (img)
            keys.emplace_back(i, texture_cache_key({}, img, false));
    for (const auto &[i, path] : p.texture_files)
        if (!path.empty())
            keys.emplace_back(i, texture_cache_key(path, nullptr, true));
    auto &s = service();
    std::lock_guard lock(s.mu);
    if (auto it = s.programs.find(program_key(p)); it != s.programs.end() && !it->second->error.empty())
        return it->second->error;
    for (const auto &[i, key] : keys)
        if (auto t = s.surface_textures.find(key);
            t != s.surface_textures.end() && t->second->state == SurfaceTexture::State::Failed)
            return "Texture " + std::to_string(i) + ": " + t->second->error;
    return {};
}
std::uint64_t material_preview_epoch()
{
    auto &s = service();
    std::lock_guard lock(s.mu);
    return s.epoch;
}
void material_preview_set_hibernate_predicate(bool (*predicate)())
{
    service().predicate = predicate;
}
void material_preview_tick()
{
    auto &s = service();
    s.last_tick = ImGui::GetCurrentContext() ? ImGui::GetFrameCount() : s.last_tick;
    bool awake;
    {
        std::lock_guard lock(s.mu);
        awake = s.awake;
    }
    if (!awake || !s.gpu || !s.hook)
        wake(s);
}
void material_preview_hibernate()
{
    release_all(service());
}

std::shared_ptr<const MaterialPreviewImage> material_preview_poll(const MaterialPreviewRequest &r)
{
    auto &s = service();
    {
        std::lock_guard lock(s.mu);
        if (auto im = find_image(s, material_preview_key(r)))
            return im;
    }
    enqueue(s, r, nullptr);
    return {};
}

namespace
{
// A list's picture of a model shows the model alone, as the shared model thumbnails do (map_model_thumbnail): no floor,
// shadow or backdrop, so the card or row that shows it is its ground. Studio images bring their own.
MaterialPreviewRequest thumb_request(const MaterialPreviewRequest &request, unsigned side)
{
    auto r = request;
    r.side = side;
    r.transparent |= !r.studio && (r.model || r.model_asset);
    return r;
}
}

ui::ThumbResult material_preview_thumb(const MaterialPreviewRequest &request, ui::ThumbSize size)
{
    const auto r = thumb_request(request, ui::thumb_side(size));
    const auto key = material_preview_key(r);
    auto cached = ui::thumbnail_cached(key, size);
    if (cached.ready || cached.pending || cached.failed)
        return cached;
    auto &s = service();
    material_preview_tick();
    std::shared_ptr<const MaterialPreviewImage> image;
    {
        std::lock_guard lock(s.mu);
        image = find_image(s, key);
    }
    if (image)
    {
        if (!image->error.empty())
        {
            cached.failed = true;
            return cached;
        }
        ui::ThumbSource src;
        src.rgba = std::make_shared<const ui::RgbaImage>(image->image);
        src.label = image->name;
        return ui::thumbnail_request(key, std::move(src), size);
    }
    enqueue(s, r, nullptr);
    cached.pending = true;
    return cached;
}

namespace
{
// Thumbnails for a displayed size: one texture per request and side on the service's (ImGui) device, kept while drawn
// and released the frame after their last use (render thread only). The interface draws them 1:1, so a small picture
// is never a larger one squeezed through a bilinear sample.
struct SizedThumb
{
    ComPtr<ID3D11ShaderResourceView> srv; // null while the render is pending
    ui::ThumbKey subject = 0;             // the request without its side
    int first = 0, used = 0;
};
std::unordered_map<ui::ThumbKey, SizedThumb> g_sized_thumbs;
std::unordered_map<ui::ThumbKey, ui::ThumbKey> g_sized_latest; // subject to its last finished thumbnail
ID3D11Device *g_sized_device = nullptr;
int g_sized_sweep = -1;
}

unsigned material_preview_thumb_side(unsigned pixels)
{
    // The displayed size itself; above the U-THUMB sides it rounds up to a 64 px step so a resizing grid re-renders in
    // steps.
    constexpr unsigned kMaxSide = unsigned(D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION / kSupersample);
    if (pixels <= ui::thumb_side(ui::ThumbSize::Large))
        return std::max(pixels, 1u);
    return std::min((pixels + 63u) / 64u * 64u, kMaxSide);
}

ui::ThumbResult material_preview_thumb(const MaterialPreviewRequest &request, unsigned pixels)
{
    auto &s = service();
    material_preview_tick();
    const int frame = ImGui::GetCurrentContext() ? ImGui::GetFrameCount() : 0;
    ID3D11Device *device = nullptr;
    {
        std::lock_guard lock(s.mu);
        device = s.gpu ? s.gpu->device.Get() : nullptr;
    }
    if (device != g_sized_device)
    {
        g_sized_thumbs.clear();
        g_sized_latest.clear();
        g_sized_device = device;
    }
    if (frame != g_sized_sweep)
    {
        g_sized_sweep = frame;
        std::erase_if(g_sized_thumbs, [frame](const auto &e) { return frame - e.second.used > 1; });
        std::erase_if(g_sized_latest, [](const auto &e) { return !g_sized_thumbs.contains(e.second); });
    }
    const auto r = thumb_request(request, material_preview_thumb_side(pixels));
    const auto key = material_preview_key(r);
    ui::ThumbResult out;
    auto &entry = g_sized_thumbs[key];
    entry.used = frame;
    if (entry.srv)
    {
        out.texture = ImTextureRef(reinterpret_cast<ImTextureID>(entry.srv.Get()));
        out.ready = true;
        return out;
    }
    if (!entry.subject)
    {
        entry.subject = material_preview_key(thumb_request(request, 0));
        entry.first = frame;
    }
    // Until this size is rendered the subject's last picture stands in, and a size that is still changing (a dragged
    // slider or divider) is not rendered.
    if (const auto latest = g_sized_latest.find(entry.subject); latest != g_sized_latest.end())
        if (const auto found = g_sized_thumbs.find(latest->second); found != g_sized_thumbs.end() && found->second.srv)
        {
            found->second.used = frame;
            out.texture = ImTextureRef(reinterpret_cast<ImTextureID>(found->second.srv.Get()));
            out.ready = out.pending = true;
            if (frame - entry.first < 2)
                return out;
        }
    const auto image = material_preview_poll(r);
    if (!image || image->cancelled)
    {
        out.pending = true;
        return out;
    }
    if (!image->error.empty() || !device || !image->image.width || !image->image.height ||
        image->image.rgba.size() < size_t(image->image.width) * image->image.height * 4)
    {
        out.failed = !image->error.empty();
        out.pending = !out.failed;
        out.ready = false;
        return out;
    }
    D3D11_TEXTURE2D_DESC d{};
    d.Width = image->image.width;
    d.Height = image->image.height;
    d.MipLevels = d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_IMMUTABLE;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{image->image.rgba.data(), d.Width * 4, 0};
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> view;
    if (FAILED(device->CreateTexture2D(&d, &init, &texture)) ||
        FAILED(device->CreateShaderResourceView(texture.Get(), nullptr, &view)))
    {
        out.failed = true;
        out.ready = out.pending = false;
        return out;
    }
    entry.srv = std::move(view);
    g_sized_latest[entry.subject] = key;
    out.texture = ImTextureRef(reinterpret_cast<ImTextureID>(entry.srv.Get()));
    out.ready = true;
    out.pending = false;
    return out;
}

std::string material_preview_failure(const MaterialPreviewRequest &request, unsigned pixels)
{
    const auto r = thumb_request(request, material_preview_thumb_side(pixels));
    const auto key = material_preview_key(r);
    auto &s = service();
    std::lock_guard lock(s.mu);
    const auto image = find_image(s, key);
    return image ? image->error : std::string();
}
std::string material_preview_failure(const MaterialPreviewRequest &request, ui::ThumbSize size)
{
    return material_preview_failure(request, ui::thumb_side(size));
}

ui::ThumbSource material_preview_source(const MaterialPreviewRequest &request)
{
    ui::ThumbSource src;
    src.label = "Material preview";
    src.render = [request](unsigned max_side) -> ui::RgbaImage {
        auto &s = service();
        auto r = request;
        if (max_side)
            r.side = max_side;
        {
            std::lock_guard lock(s.mu);
            if (!s.awake)
            {
                ++s.epoch;
                return {};
            }
            if (auto image = find_image(s, material_preview_key(r)); image)
                return image->image;
        }
        auto waiter = std::make_shared<Waiter>();
        enqueue(s, r, waiter);
        // Sleeps until the render thread or hibernation releases it. It also leaves by itself once the gate reports
        // ReBuild active (set before any service suspends), so a pool that joins this worker during suspend
        // (Thumbnails) never waits on it, whatever the services' suspend order.
        {
            const rsr::map::PermitPause pause;
            std::unique_lock lock(waiter->mu);
            while (!waiter->done)
            {
                waiter->cv.wait_for(lock, std::chrono::milliseconds(50));
                if (!waiter->done && (ui::hibernate::rebuild_active() || ui::thumbnails_stopping()))
                {
                    waiter->result.cancelled = true;
                    waiter->result.error = "Preview paused";
                    waiter->done = true;
                }
            }
        }
        if (waiter->result.cancelled)
        {
            std::lock_guard l(s.mu);
            ++s.epoch;
        }
        return waiter->result.image;
    };
    return src;
}

MaterialPreviewImage material_preview_render_now(const MaterialPreviewRequest &request, ID3D11Device *device,
                                                 ID3D11DeviceContext *context)
{
    auto &s = service();
    if (s.predicate && s.predicate())
    {
        MaterialPreviewImage r;
        r.cancelled = true;
        r.error = "Preview paused while ReBuild is active";
        return r;
    }
    {
        std::lock_guard lock(s.mu);
        s.awake = true;
    }
    if (!s.gpu)
    {
        if (!device)
        {
            device = ui::thumbnails_device();
            context = ui::thumbnails_context();
        }
        if (!device)
        {
            MaterialPreviewImage r;
            r.error = "No GPU device";
            return r;
        }
        create_gpu(s, device, context);
    }
    auto waiter = std::make_shared<Waiter>();
    enqueue(s, request, waiter);
    // The waiter is also released by hibernation on another thread: read it under its lock.
    auto done = [&] {
        std::lock_guard lock(waiter->mu);
        return waiter->done;
    };
    for (int i = 0; i < 100000 && !done(); ++i)
    {
        pump(s, 0, true);
        if (!done())
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    std::lock_guard lock(waiter->mu);
    if (!waiter->done && waiter->result.error.empty())
        waiter->result.error = "Preview did not finish (materials, stages or streaming still pending)";
    return waiter->result;
}

std::vector<std::pair<std::uint64_t, std::string>> material_preview_list(const std::filesystem::path &package)
{
    std::vector<std::pair<std::uint64_t, std::string>> out;
    const auto p = open_rpak_mapped(package);
    for (const auto &a : p.assets)
        if (a.type == "matl")
            out.emplace_back(a.guid, a.name);
    return out;
}

MaterialPreviewStats material_preview_stats()
{
    auto &s = service();
    MaterialPreviewStats st;
    std::lock_guard lock(s.mu);
    st.awake = s.awake;
    st.hook_installed = s.hook != 0;
    st.queued = unsigned(s.jobs.size());
    st.cached_images = unsigned(s.images.size());
    for (auto &j : s.jobs)
        if (j->readback)
            ++st.inflight;
    st.packages = 0;
    // packages grows under lib->mu while a worker opens them; a library still opening is not counted yet.
    for (auto &[k, l] : s.libs)
        if (std::unique_lock open(l->mu, std::try_to_lock); open)
            st.packages += unsigned(l->packages.size());
    st.bindings = unsigned(s.bindings.size());
    if (s.gpu)
    {
        auto &g = *s.gpu;
        st.owned_vram += g.targets.bytes + (g.studio_renderer ? g.studio_renderer->bytes() : 0);
        for (auto &m : g.meshes)
            st.owned_vram += m.bytes;
        for (auto &m : g.models)
            st.owned_vram += m.second->mesh.bytes;
        if (g.shadow && g.shadow->texture())
            st.owned_vram += view_bytes(g.shadow->texture());
    }
    st.owned_vram += live_bytes(s);
    for (auto &[k, b] : s.bindings)
        if (b->state == BindingEntry::State::Ready)
            for (unsigned role = 0; role < 4; ++role)
                st.owned_vram += view_bytes(b->binding.texture_view(role));
    st.renders = s.renders;
    st.resolves = s.resolves;
    st.pumps = s.pumps;
    st.cancelled = s.cancelled;
    st.hibernations = s.hibernations;
    st.work_while_hibernated = s.violations;
    return st;
}

std::string material_preview_hibernation_proof(ID3D11Device *device, ID3D11DeviceContext *context,
                                               const MaterialPreviewRequest &sample)
{
    auto &s = service();
    std::ostringstream log;
    auto mb = [](std::uint64_t b) {
        std::ostringstream o;
        o.setf(std::ios::fixed);
        o.precision(1);
        o << double(b) / 1048576.0 << " MB";
        return o.str();
    };
    if (!ImGui::GetCurrentContext())
        throw Error("Hibernation proof needs an ImGui context");
    material_preview_hibernate();
    context->Flush();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const auto base_vram = process_vram(device);
    // 1) a consumer is visible: wake, render through the frame hook path.
    {
        std::lock_guard lock(s.mu);
        s.awake = true;
    }
    if (!s.gpu)
        create_gpu(s, device, context);
    material_preview_tick();
    auto first = material_preview_render_now(sample, device, context);
    if (!first.error.empty())
        throw Error("Proof sample did not render: " + first.error);
    for (int i = 0; i < 8; ++i)
    {
        auto r = sample;
        r.side = 96 + i * 8;
        r.shape = i % 2 ? MaterialPreviewShape::Cube : MaterialPreviewShape::Sphere;
        enqueue(s, r, nullptr);
    } // leave work queued
    const auto awake = material_preview_stats();
    const auto awake_vram = process_vram(device);
    log << "material-preview awake: owned VRAM " << mb(awake.owned_vram) << ", process VRAM +"
        << mb(awake_vram > base_vram ? awake_vram - base_vram : 0) << ", queued " << awake.queued << ", hook "
        << (awake.hook_installed ? "on" : "off") << "\n";
    // 2) ReBuild becomes active: the hook sees the predicate and no consumer tick.
    // Frames run through ImGui's own NewFramePre hook dispatch (this proof runs inside a frame, so no nested NewFrame).
    ImGuiContext *imgui = ImGui::GetCurrentContext();
    const int saved_frame = imgui->FrameCount;
    auto simulate_frame = [&] {
        ImGui::CallContextHooks(imgui, ImGuiContextHookType_NewFramePre);
        ++imgui->FrameCount;
    };
    const auto before = material_preview_stats();
    const auto drained0 = s.drained.load(), skipped0 = s.skipped.load();
    simulate_frame();                          // one ordinary frame with a consumer: the hook pumps queued work
    ui::hibernate::set_rebuild_active(true); // what the shell does when ReBuild becomes the active module
    for (int f = 0; f < 2; ++f)
        simulate_frame();
    const auto threads_busy = service().resolving.load();
    const auto mid = material_preview_stats();
    const auto calls_before = mid.pumps;
    for (int f = 0; f < 120; ++f)
        simulate_frame(); // 120 ReBuild frames
    // D3D11 frees released resources once the GPU retires the work that used them: wait for idle, then sample.
    auto gpu_idle = [&] {
        D3D11_QUERY_DESC qd{D3D11_QUERY_EVENT, 0};
        ComPtr<ID3D11Query> q;
        if (SUCCEEDED(device->CreateQuery(&qd, &q)))
        {
            context->End(q.Get());
            BOOL done = FALSE;
            while (context->GetData(q.Get(), &done, sizeof done, 0) != S_OK)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    };
    gpu_idle();
    std::uint64_t after_vram = process_vram(device);
    for (int i = 0; i < 50 && after_vram > base_vram + (1u << 20); ++i)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        context->Flush();
        after_vram = process_vram(device);
    }
    for (int i = 0; i < 500 && service().resolving.load(); ++i)
        std::this_thread::sleep_for(
            std::chrono::milliseconds(1)); // test side: let in-flight resolves end before sampling
    const auto after = material_preview_stats();
    log << "material-preview in-flight resolves finished after the switch " << (s.drained.load() - drained0)
        << " (started before it, results dropped), queued resolves skipped " << (s.skipped.load() - skipped0) << "\n";
    log << "material-preview ReBuild active (" << 120 << " frames): awake " << after.awake << ", hook "
        << (after.hook_installed ? "on" : "off") << ", owned VRAM " << mb(after.owned_vram) << ", packages "
        << after.packages << ", bindings " << after.bindings << ", queued " << after.queued << ", cancelled "
        << (after.cancelled - before.cancelled) << ", pumps during ReBuild " << (after.pumps - calls_before)
        << ", renders " << (after.renders - mid.renders) << ", resolves " << (after.resolves - mid.resolves)
        << ", resolve jobs running " << threads_busy << ", work while hibernated " << after.work_while_hibernated
        << ", process VRAM " << mb(after_vram) << " (awake " << mb(awake_vram) << ", base " << mb(base_vram) << ")\n";
    // 3) a hibernated worker-side request returns at once without waking anything.
    auto src = material_preview_source(sample);
    const auto t0 = Clock::now();
    auto img = src.render(128);
    const double wait_ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    const auto final = material_preview_stats();
    log << "material-preview worker request while hibernated: returned in " << wait_ms << " ms, empty "
        << img.rgba.empty() << ", awake " << final.awake << ", work while hibernated " << final.work_while_hibernated
        << "\n";
    const bool ok = !after.awake && !after.hook_installed && after.owned_vram == 0 && after.packages == 0 &&
                    after.bindings == 0 && after.queued == 0 && after.pumps == calls_before &&
                    after.renders == mid.renders && after.resolves - mid.resolves == s.drained.load() - drained0 &&
                    after.work_while_hibernated == 0 && img.rgba.empty() && !final.awake &&
                    final.work_while_hibernated == 0 && wait_ms < 5;
    log << "material-preview hibernation proof: " << (ok ? "PASS" : "FAIL") << "\n";
    ui::hibernate::set_rebuild_active(false);
    imgui->FrameCount = saved_frame;
    if (!ok)
        throw Error(log.str());
    return log.str();
}
}
namespace rsr
{
// Benchmark: count distinct real materials of packages[0] at 256 px. Resolve is warmed first so the numbers are
// render cost only for latency. Throughput is cold: thumbnails release their material after rendering, so each one
// resolves again on the workers in parallel while frames pump renders under the 3 ms CPU budget.
std::string material_preview_benchmark(ID3D11Device *device, ID3D11DeviceContext *context,
                                       const std::vector<std::filesystem::path> &packages, unsigned count)
{
    if (packages.empty())
        throw Error("Material preview benchmark needs a package");
    auto &s = service();
    std::ostringstream log;
    log.setf(std::ios::fixed);
    log.precision(2);
    material_preview_hibernate();
    {
        std::lock_guard lock(s.mu);
        s.awake = true;
    }
    create_gpu(s, device, context);
    const auto base_vram = process_vram(device);
    std::vector<MaterialPreviewRequest> reqs;
    for (auto &[guid, name] : material_preview_list(packages.front()))
    {
        if (name.find("/depth/") != std::string::npos || name.find("colpass") != std::string::npos)
            continue;
        MaterialPreviewRequest r;
        r.packages = packages;
        r.guid = guid;
        r.side = 256;
        reqs.push_back(r);
    }
    // Warm: resolve and compile stages for candidates until count materials render.
    std::vector<MaterialPreviewRequest> ok;
    const auto w0 = Clock::now();
    for (auto &r : reqs)
    {
        if (ok.size() >= count)
            break;
        auto img = material_preview_render_now(r, device, context);
        if (img.error.empty())
            ok.push_back(r);
    }
    const double warm = std::chrono::duration<double, std::milli>(Clock::now() - w0).count();
    {
        std::vector<Package> ps;
        for (auto &p : packages)
            ps.push_back(open_rpak_mapped(p));
        const auto c0 = Clock::now();
        for (int i = 0; i < 5; ++i)
        {
            ModelMaterialLibrary lib(std::span<const Package>(ps), device);
            lib.set_preview_profile(1024, true);
        }
        log << "material-preview bench: library construction "
            << std::chrono::duration<double, std::milli>(Clock::now() - c0).count() / 5 << " ms\n";
        ModelMaterialLibrary lib(std::span<const Package>(ps), device);
        lib.set_preview_profile(1024, true);
        const auto r0 = Clock::now();
        unsigned n = 0;
        for (unsigned i = 20; i < 40 && i < ok.size(); ++i, ++n)
            lib.resolve(ok[i].guid);
        log << "material-preview bench: resolve at 1024 cap "
            << std::chrono::duration<double, std::milli>(Clock::now() - r0).count() / std::max(1u, n)
            << " ms per material\n";
        ModelMaterialLibrary full(std::span<const Package>(ps), device);
        full.set_preview_profile(0, true);
        const auto q0 = Clock::now();
        n = 0;
        for (unsigned i = 40; i < 60 && i < ok.size(); ++i, ++n)
            full.resolve(ok[i].guid);
        log << "material-preview bench: resolve full size "
            << std::chrono::duration<double, std::milli>(Clock::now() - q0).count() / std::max(1u, n)
            << " ms per material\n";
    }
    {
        std::lock_guard lock(s.mu);
        s.images.clear();
        s.image_bytes = 0;
    }
    // Latency.
    const unsigned lat_n = std::min<unsigned>(20, unsigned(ok.size()));
    for (unsigned i = 0; i < lat_n; ++i)
    {
        auto r = ok[i];
        r.side = 257;
        material_preview_render_now(r, device, context);
    } // side 257 is a large request: the last bindings stay in the large MRU for the GPU timing below
    double gpu_ms = 0;
    if (lat_n)
    {
        D3D11_QUERY_DESC dq{D3D11_QUERY_TIMESTAMP_DISJOINT, 0}, tq{D3D11_QUERY_TIMESTAMP, 0};
        ComPtr<ID3D11Query> dj, t0q, t1q;
        if (FAILED(device->CreateQuery(&dq, &dj)) || FAILED(device->CreateQuery(&tq, &t0q)) ||
            FAILED(device->CreateQuery(&tq, &t1q)))
            throw Error("Material preview benchmark: GPU timestamp queries are unavailable");
        // GPU time of render passes only: the last rendered bindings stay resident, so re-render the last
        // (up to) 4 of them 20 times in total.
        const unsigned resident = std::min(4u, lat_n), first = lat_n - resident;
        context->Begin(dj.Get());
        context->End(t0q.Get());
        for (unsigned i = 0; i < 20; ++i)
        {
            auto r = ok[first + i % resident];
            r.side = 257;
            material_preview_render_now(r, device, context);
        }
        context->End(t1q.Get());
        context->End(dj.Get());
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};
        while (context->GetData(dj.Get(), &d, sizeof d, 0) != S_OK)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        UINT64 a0 = 0, a1 = 0;
        context->GetData(t0q.Get(), &a0, sizeof a0, 0);
        context->GetData(t1q.Get(), &a1, sizeof a1, 0);
        if (!d.Disjoint && d.Frequency)
            gpu_ms = double(a1 - a0) * 1000.0 / double(d.Frequency) / 20;
    }
    const auto l0 = Clock::now();
    for (unsigned i = 0; i < lat_n; ++i)
        material_preview_render_now(ok[i], device, context);
    const double latency = std::chrono::duration<double, std::milli>(Clock::now() - l0).count() / std::max(1u, lat_n);
    log << "material-preview bench: GPU time per preview (257 px, render plus shadow, bloom, composite, readback copy) "
        << gpu_ms << " ms (includes CPU gaps between submits)\n";
    {
        std::lock_guard lock(s.mu);
        s.images.clear();
        s.image_bytes = 0;
    }
    // Throughput under the per-frame budget.
    context->Flush();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const auto tp_base = process_vram(device);
    for (auto &r : ok)
        enqueue(s, r, nullptr);
    std::uint64_t peak = 0;
    double worst = 0;
    unsigned frames = 0;
    const auto t0 = Clock::now();
    while (true)
    {
        {
            std::lock_guard lock(s.mu);
            if (s.jobs.empty())
                break;
        }
        if (frames)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        const auto f0 = Clock::now();
        pump(s, 3.0, false);
        context->Flush();
        const double f = std::chrono::duration<double, std::milli>(Clock::now() - f0).count();
        worst = std::max(worst, f);
        ++frames;
        peak = std::max(peak, process_vram(device));
        if (frames > 100000)
            break;
    }
    const double total = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    // Identity check of output-size mip selection against every mip, per output size.
    for (const unsigned side : {128u, 256u, 640u})
    {
        std::uint64_t channels = 0, off = 0;
        unsigned max_diff = 0, n = 0;
        for (unsigned i = 0; i < ok.size() && i < 40; ++i)
        {
            auto r = ok[i];
            r.side = side;
            auto a = material_preview_render_now(r, device, context);
            g_full_mips = true;
            auto b = material_preview_render_now(r, device, context);
            g_full_mips = false;
            if (!a.error.empty() || !b.error.empty() || a.image.rgba.size() != b.image.rgba.size())
                continue;
            ++n;
            for (size_t k = 0; k < a.image.rgba.size(); ++k)
            {
                const unsigned d = unsigned(std::abs(int(a.image.rgba[k]) - int(b.image.rgba[k])));
                max_diff = std::max(max_diff, d);
                off += d > 2;
                ++channels;
            }
        }
        log << "material-preview bench: mip selection at " << side << " px (loads up to " << mip_limit(side)
            << ") vs all mips over " << n << " materials: max channel difference " << max_diff
            << ", channels off by more than 2: " << (channels ? 100.0 * double(off) / double(channels) : 0) << "%\n";
    }
    log << "material-preview bench: " << ok.size() << " materials (warm resolve+compile " << warm << " ms); latency "
        << latency << " ms per preview; throughput " << ok.size() << " in " << total << " ms over " << frames
        << " frames (" << (ok.size() * 1000.0 / std::max(total, 1e-3)) << " per s), worst frame CPU " << worst
        << " ms; peak process VRAM during throughput +" << double(peak > tp_base ? peak - tp_base : 0) / 1048576.0
        << " MB (since bench start +" << double(peak > base_vram ? peak - base_vram : 0) / 1048576.0 << " MB), owned "
        << double(material_preview_stats().owned_vram) / 1048576.0 << " MB\n";
    material_preview_hibernate();
    return log.str();
}
}
#include "material_preview_view.inl"
#include "material_preview_studio.inl"
