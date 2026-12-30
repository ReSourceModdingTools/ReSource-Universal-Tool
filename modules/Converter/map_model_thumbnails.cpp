// Model thumbnails: reference-posed default-body LOD0 drawn with the model's own
// materials through the shared model-material shader (model_material_shader(),
// the ReMDL viewer program and bindings). Hardware rendering only, no windows.
// Model images stand on the approved preview stage (preview_studio.hpp, the look of material_preview's model mode):
// studio backdrop, floor with the model's sun shadow, the studio's light rig (preview_studio_cube.hpp), bloom, tonemap.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "formats/map_model_thumbnails.hpp"
#include "foundation/runtime_settings.hpp"
#include "foundation/runtime_settings.hpp"
#include <optional>
#include <span>
#include "foundation/publish_rename.hpp"
#include "engine/map_asset_preview.hpp"
#include "formats/animation_preview.hpp"
#include "engine/model_material.hpp"
#include "engine/texture_streaming.hpp"
#include "engine/scene_view.hpp"
#include "engine/shader_compile_cache.hpp"
#include "engine/map_viewport_shadow.hpp"
#include "engine/preview_studio_cube.hpp"
#include "engine/native_draw.hpp"
#include "foundation/core.hpp"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <array>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <cmath>
#include <functional>
#include <future>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <set>
#include <thread>
#include <tuple>
#include <unordered_map>
#include "foundation/thumbnail_view.hpp"
namespace rsr::map
{
namespace
{
using Microsoft::WRL::ComPtr;
// Thumbnail raster size and the version of everything that changes its pixels
// (camera rig, lights, environment, shader inputs). Bump on any such change.
// side: default displayed edge (callers without a display size, scene thumbnails). Every image is rasterised at twice
// its displayed edge with multisampling and box-filtered (in linear light) to exactly that edge, because the UI draws
// it 1:1 through a sampler that reads only mip 0 (imgui_impl_dx11: MaxLOD 0).
constexpr unsigned side = model_thumbnail_pixels;
constexpr unsigned supersample = preview_studio::supersample;
// 12: drawn at the displayed edge (2x supersampled), idle pose fully skinned, written only from LOD 0 with every
// texture at its full-resolution top mip (older images could hold streamed lower mips).
// 13: model images on the preview stage (preview_studio.hpp) instead of studio lights and a reflection cubemap.
// 14: bind (A) pose with only the root carried upright (reference_root); 12-13 skinned the limbs into a sequence pose.
constexpr unsigned renderer_version = 24; // 15: real game shaders (native_draw), reverse-Z
// 16: frame 0 of the model's idle-activity sequence fully skinned (reference_sample); 14-15 drew the bind pose with the
// root of an arbitrary sequence (lying titans, characters facing away, helper-bone pieces at their bind offsets).
// 17-18: bind (A) pose placed rigidly by the root of the model's idle-activity sequence; 16 skinned the limbs into
// that sequence (crouching and attacking characters).
// 19: vertices skinned to the rig's rest pose (bone world x inverse bind), so parts compiled away from their bones'
// rest (titan fingers) sit on their bones.
// 20-21: limbs from the model's reference sequence (single-frame, root at bind) when it declares one, aligned to the
// rest pose on the bone carrying most of the mesh.
// 22: placement from the idle pose of the bone carrying most of the mesh (root-only placement left bodies whose
// upright frame sits below the root lying on their backs).
// Camera rig: the shared three-quarter view from diagonally above, chosen per model (thumbnail_view.hpp).
// 23: the rig is placed by the sequence the game plays on it (its turn is carried by the root); older images followed the
// heaviest bone and any first sequence (loot bins on their side).
// 24: models reflect the studio's prefiltered cube and take its directional ambient (preview_studio_cube.hpp); older
// images reflected a smooth sky under an even ambient, so metal and gloss looked like plastic.
constexpr double field_of_view_degrees = 30, frame_margin = .06;
// Scene thumbnails (map_scene_thumbnail): eye inside the scene, 90 degree field, horizon on the lower third (a shifted
// frustum keeps verticals upright). Version of everything that changes their pixels.
constexpr double scene_field_of_view_degrees = scene_thumbnail_field_of_view, scene_horizon_from_bottom = 1. / 3;
constexpr unsigned scene_version = 5; // 5: eye at the mapped player spawns; 4: real game shaders (native_draw), reverse-Z; 3: 2x supersampled, only from full-resolution top mips
void require(HRESULT hr, const char *text)
{
    if (FAILED(hr))
        throw Error(text);
}
struct GpuVertex
{
    float position[3], normal[3], uv[2];
    std::uint32_t influence[2], color;
}; // color: source COLOR0 RGBA8
struct ModelConstants
{
    float view_projection[16];
    float color[4];
    float options[4];
};
struct LightConstants
{
    float eye[4], direction[4], key[4], ambient[4], environment[4];
};
// Preview stage passes (preview_studio.hpp) in the image's view space: the model projection, the stage frame (floor
// z 0, +Z up) to view space, toward-sun direction (stage frame), sun and sky colours, occluder (stage frame), floor
// albedo, view (raster edge, raster edge, supersample, exposure), post (bloom strength, threshold, blur step) and the
// floor normal in view space.
struct StageConstants
{
    float projection[16];
    float to_view[12];
    float sun[4], sun_color[4], sky[4], occluder[4], floor[4], view[4], post[4], up[4];
};
// Shadow caster stream in the map viewport layout MapViewportShadow reads: position 0, selection 24, UV 40.
struct StageVertex
{
    float position[3], unused0[3], selected, unused1[3], uv[2];
};
static_assert(sizeof(StageVertex) == 48);
// Appended to MapViewportShadow::receiver_hlsl() and preview_studio::hlsl. b4: StageConstants.
constexpr char stage_source[] = R"HLSL(
cbuffer Stage:register(b4){row_major float4x4 stageProjection;float4 toView0;float4 toView1;float4 toView2;
 float4 sunDir;float4 sunColor;float4 skyColor;float4 occluder;float4 floorAlbedo;float4 viewSize;float4 postOptions;
 float4 upView;};
float3 stageToView(float3 s){return float3(dot(toView0.xyz,s)+toView0.w,dot(toView1.xyz,s)+toView1.w,
 dot(toView2.xyz,s)+toView2.w);}
struct GOut{float4 position:SV_POSITION;float3 stage:TEXCOORD0;float3 view:TEXCOORD1;};
GOut groundvs(uint id:SV_VertexID){
 const float2 q[6]={float2(-1,-1),float2(1,-1),float2(1,1),float2(-1,-1),float2(1,1),float2(-1,1)};
 GOut o;o.stage=float3(q[id]*studioFloorExtent(occluder.w),0);o.view=stageToView(o.stage);
 o.position=mul(float4(o.view,1),stageProjection);return o;}
float4 groundps(GOut v):SV_Target{const float shadow=viewport_shadow(v.view,upView.xyz);
 return float4(studioFloor(v.stage,shadow,v.position.xy/viewSize.xy,sunDir.xyz,sunColor.rgb,skyColor.rgb,occluder,
  floorAlbedo.rgb),1);}
struct FOut{float4 position:SV_POSITION;float2 uv:TEXCOORD0;};
FOut fullvs(uint id:SV_VertexID){FOut o;o.uv=float2((id<<1)&2,id&2);
 o.position=float4(o.uv*float2(2,-2)+float2(-1,1),0,1);return o;}
float4 backdropps(FOut v):SV_Target{return float4(studioBackdrop(v.uv),1);}
float4 bright(FOut v):SV_Target{return studioBright(v.uv,postOptions.y);}
float4 blur(FOut v):SV_Target{return studioBlur(v.uv,postOptions.zw);}
float4 compositeps(FOut v):SV_Target{
 return float4(studioComposite(int2(v.position.xy),v.uv,int(viewSize.z),viewSize.w,postOptions.x),1);}
)HLSL";
struct DrawRange
{
    std::uint32_t first{}, count{};
    std::uint64_t guid{};
    std::string name;
    fs::path package; // scene part decoded outside the loaded catalog: its materials come from this package
    bool mirrored = false; // the scene part's transform mirrors: its triangles wind the other way on screen
};
struct Prepared
{
    std::vector<GpuVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<DrawRange> ranges;
    std::array<float, 16> view_projection{};
    std::array<float, 3> eye{};
    // Perspective planes (eye distance) view_projection was made from; 0 for the orthographic elevation.
    double near_plane = 0, far_plane = 0;
    fs::path cache; // empty: never written to disk
    Bytes cached;   // disk hit, pixels*pixels display-encoded RGBA
    unsigned pixels = side; // displayed edge of the image
    std::string pose;
    // GPU skinning (as-given frames with a pose): bind-space vertices whose influence = {first, count} into
    // influences; bone_bounds[b] = bind-space box (low xyz, high xyz) of the vertices bone b influences, the last
    // entry an identity bone that carries vertices without influences. view_projection/eye are set per pose.
    bool skinned = false;
    std::vector<PreviewInfluence> influences;
    std::vector<std::array<float, 6>> bone_bounds;
    double elevation = 0; // map_model_thumbnail's elevation_extent: 0 = the shared three-quarter view
    // View rotation (rows right, up, forward in Source model space; view = rows * (model - centre)) and the eye
    // azimuth the preview stage turns its sun with (preview_studio::to_sun). Set with view_projection.
    std::array<std::array<double, 3>, 3> rows{};
    double azimuth = 0;

    // Scene thumbnails: the scene's own key light (view space, toward the light) and colours replace the studio ones.
    bool scene = false, scene_sun = false, scene_ambient = false;
    std::array<float, 3> key_direction{}, key_color{}, ambient_color{};
    ThumbnailSceneView scene_view; // the scene's own light and fog in scene space (game shaders)
};
struct Hash
{
    std::uint64_t value = 1469598103934665603ull;
    void bytes(const void *data, std::size_t size)
    {
        auto *b = static_cast<const std::uint8_t *>(data);
        for (std::size_t i = 0; i < size; ++i)
        {
            value ^= b[i];
            value *= 1099511628211ull;
        }
    }
    template <class T> void pod(const T &v) { bytes(&v, sizeof v); }
    void text(std::string_view s)
    {
        pod(s.size());
        bytes(s.data(), s.size());
    }
};
std::uint64_t content_hash(const ModelPreview &m)
{
    Hash h;
    h.text(m.name);
    h.pod(m.source_guid);
    h.pod(m.vertices.size());
    for (const auto &v : m.vertices)
    {
        h.pod(v.position);
        h.pod(v.normal);
        h.pod(v.uv);
        h.pod(v.color);
        h.pod(v.influences.size());
        for (const auto &i : v.influences)
        {
            h.pod(i.bone);
            h.pod(i.weight);
        }
    }
    h.pod(m.indices.size());
    h.bytes(m.indices.data(), m.indices.size() * sizeof(std::uint32_t));
    h.pod(m.submeshes.size());
    for (const auto &s : m.submeshes)
    {
        h.pod(s.first_index);
        h.pod(s.index_count);
        h.pod(s.lod);
        h.pod(s.bodymodel);
        h.pod(s.material_slot);
    }
    h.pod(m.materials.size());
    for (const auto &x : m.materials)
    {
        h.text(x.name);
        h.pod(x.guid);
    }
    h.pod(m.skin_families.size());
    for (const auto &f : m.skin_families)
    {
        h.pod(f.size());
        h.bytes(f.data(), f.size() * sizeof(std::uint16_t));
    }
    h.pod(m.bones.size());
    for (const auto &b : m.bones)
    {
        h.text(b.name);
        h.pod(b.parent);
        h.pod(b.world);
    }
    return h.value;
}
const fs::path &cache_directory()
{
    static const fs::path dir = [] {
        wchar_t p[32768];
        const DWORD n = GetModuleFileNameW(nullptr, p, 32768);
        if (!n || n == 32768)
            return fs::path{};
        return rsr::workspace_root() / L"cache" / L"thumbnails";
    }();
    return dir;
}
Bytes decode_png(const fs::path &path, unsigned edge)
{
    const auto status = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    struct Apartment
    {
        bool owned;
        ~Apartment()
        {
            if (owned)
                CoUninitialize();
        }
    } apartment{SUCCEEDED(status)};
    if (FAILED(status) && status != RPC_E_CHANGED_MODE)
        throw Error("Thumbnail cache COM initialization failed");
    ComPtr<IWICImagingFactory> factory;
    require(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)),
            "Thumbnail cache decoder unavailable");
    ComPtr<IWICBitmapDecoder> decoder;
    require(
        factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder),
        "Thumbnail cache file unreadable");
    ComPtr<IWICBitmapFrameDecode> frame;
    require(decoder->GetFrame(0, &frame), "Thumbnail cache frame unreadable");
    UINT width{}, height{};
    require(frame->GetSize(&width, &height), "Thumbnail cache size unreadable");
    if (width != height || !width || (edge && width != edge))
        throw Error("Thumbnail cache size differs from renderer");
    edge = width;
    ComPtr<IWICFormatConverter> convert;
    require(factory->CreateFormatConverter(&convert), "Thumbnail cache conversion failed");
    require(convert->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0,
                                WICBitmapPaletteTypeCustom),
            "Thumbnail cache conversion failed");
    Bytes rgba(std::size_t(edge) * edge * 4);
    require(convert->CopyPixels(nullptr, edge * 4, UINT(rgba.size()), rgba.data()),
            "Thumbnail cache pixels unreadable");
    return rgba;
}
// The model's reference pose is its bind (A) pose: every bone stays at bind, no sequence pose is applied to the limbs.
// The whole mesh is carried rigidly by the root bone's frame-0 transform (root pose world x root inverse bind) of the
// sequence the game idles the model in, which stands bone-frame models (meshes stored in a rotated root frame, e.g.
// titans lying on their back) upright and faces them along the format's forward (+X) as the game places them. Source,
// read from the model's own sequence data in its declared order: the first absolute looping sequence whose declared
// activity is an idle activity (the engine's ACT_*IDLE* family), else the first absolute idle-activity sequence, else
// the first absolute sequence (additive layers carry no root). No sequence: the bind pose as stored.
struct ReferenceSample
{
    PreviewMatrix root{};
    std::string source;
    // The model's reference sequence pose (skinning per bone) when it declares one; empty: the rig's rest.
    std::vector<PreviewMatrix> limbs;
    std::string limb_source;
};
PreviewMatrix affine_multiply(const PreviewMatrix &a, const PreviewMatrix &b)
{
    PreviewMatrix out{};
    for (unsigned row = 0; row < 3; ++row)
        for (unsigned c = 0; c < 4; ++c)
        {
            double v = c == 3 ? double(a[row * 4 + 3]) : 0;
            for (unsigned k = 0; k < 3; ++k)
                v += double(a[row * 4 + k]) * double(b[k * 4 + c]);
            out[row * 4 + c] = float(v);
        }
    return out;
}
std::optional<PreviewMatrix> affine_inverse(const PreviewMatrix &m)
{
    const auto at = [&](unsigned r, unsigned c) { return double(m[r * 4 + c]); };
    double inv[3][3];
    inv[0][0] = at(1, 1) * at(2, 2) - at(1, 2) * at(2, 1);
    inv[0][1] = at(0, 2) * at(2, 1) - at(0, 1) * at(2, 2);
    inv[0][2] = at(0, 1) * at(1, 2) - at(0, 2) * at(1, 1);
    inv[1][0] = at(1, 2) * at(2, 0) - at(1, 0) * at(2, 2);
    inv[1][1] = at(0, 0) * at(2, 2) - at(0, 2) * at(2, 0);
    inv[1][2] = at(0, 2) * at(1, 0) - at(0, 0) * at(1, 2);
    inv[2][0] = at(1, 0) * at(2, 1) - at(1, 1) * at(2, 0);
    inv[2][1] = at(0, 1) * at(2, 0) - at(0, 0) * at(2, 1);
    inv[2][2] = at(0, 0) * at(1, 1) - at(0, 1) * at(1, 0);
    const double det = at(0, 0) * inv[0][0] + at(0, 1) * inv[1][0] + at(0, 2) * inv[2][0];
    if (!std::isfinite(det) || det == 0)
        return std::nullopt;
    PreviewMatrix out{};
    for (unsigned r = 0; r < 3; ++r)
    {
        double t = 0;
        for (unsigned c = 0; c < 3; ++c)
        {
            out[r * 4 + c] = float(inv[r][c] / det);
            t -= inv[r][c] / det * at(c, 3);
        }
        out[r * 4 + 3] = float(t);
    }
    return out;
}
// The bones that place a rig: from the root of the bone tree carrying most of the mesh (summed vertex weight) down to the
// lowest bone all of that tree's mesh hangs from. A part that moves on its own (lid, head, blade) is never one of them,
// however many vertices it has.
std::vector<std::size_t> placing_bones(const ModelPreview &model)
{
    const auto count = model.bones.size();
    std::vector<double> weight(count);
    for (const auto &v : model.vertices)
        for (const auto &influence : v.influences)
            if (influence.bone < count && influence.weight > 0)
                weight[influence.bone] += influence.weight;
    const auto chain = [&](std::size_t b) { // root first
        std::vector<std::size_t> out{b};
        while (model.bones[out.back()].parent >= 0 && std::size_t(model.bones[out.back()].parent) < count &&
               out.size() <= count)
            out.push_back(std::size_t(model.bones[out.back()].parent));
        std::reverse(out.begin(), out.end());
        return out;
    };
    std::map<std::size_t, double> trees;
    for (std::size_t b = 0; b < count; ++b)
        trees[chain(b).front()] += weight[b];
    if (trees.empty())
        return {};
    const auto root = std::max_element(trees.begin(), trees.end(), [](const auto &a, const auto &b) {
                          return a.second < b.second;
                      })->first;
    std::vector<std::size_t> out;
    for (std::size_t b = 0; b < count; ++b)
    {
        if (!(weight[b] > 0))
            continue;
        const auto path = chain(b);
        if (path.front() != root)
            continue;
        if (out.empty())
            out = path;
        out.resize(std::size_t(std::mismatch(out.begin(), out.end(), path.begin(), path.end()).first - out.begin()));
    }
    return out.empty() ? std::vector<std::size_t>{root} : out;
}
// Where a sequence stands the whole rig: the transform of the topmost placing bone the sequence turns away from the bind
// frame (rigs are bound y-up; the turn that stands them up sits on the root or on a bone below it), else of the root.
struct Placement
{
    PreviewMatrix transform{};
    std::array<int, 9> frame{}; // rotation snapped to the nearest axes: equal for poses standing the same way up
    bool turned{}, rigid{};
};
std::optional<Placement> placement(const ModelPreview &model, const std::vector<std::size_t> &placing,
                                   const AnimationPose &pose)
{
    static constexpr std::array<int, 9> bind{1, 0, 0, 0, 1, 0, 0, 0, 1};
    std::optional<Placement> top;
    for (const auto b : placing)
    {
        if (b >= pose.skinning.size())
            return std::nullopt;
        PreviewMatrix inverse{};
        for (unsigned k = 0; k < 12; ++k)
            inverse[k] = model.bones[b].inverse_bind[k];
        const auto rest_inverse = affine_inverse(affine_multiply(model.bones[b].world, inverse));
        if (!rest_inverse)
            continue;
        Placement p;
        p.transform = affine_multiply(pose.skinning[b], *rest_inverse);
        if (!std::all_of(p.transform.begin(), p.transform.end(), [](float x) { return std::isfinite(x); }))
            continue;
        p.rigid = true;
        std::array<bool, 3> used{};
        std::array<std::array<double, 3>, 3> unit{};
        for (unsigned c = 0; c < 3; ++c)
        {
            double length = 0;
            for (unsigned r = 0; r < 3; ++r)
                length += double(p.transform[r * 4 + c]) * p.transform[r * 4 + c];
            length = std::sqrt(length);
            // Sequences store scale as half floats: 1/1024 is their precision at 1.
            p.rigid = p.rigid && std::abs(length - 1) <= 1. / 1024;
            for (unsigned r = 0; r < 3; ++r)
                unit[r][c] = length > 0 ? p.transform[r * 4 + c] / length : 0;
        }
        for (unsigned c = 0; c < 3; ++c)
        {
            unsigned best = 3;
            for (unsigned r = 0; r < 3; ++r)
                if (!used[r] && (best == 3 || std::abs(unit[r][c]) > std::abs(unit[best][c])))
                    best = r;
            used[best] = true;
            p.frame[best * 3 + c] = unit[best][c] < 0 ? -1 : 1;
        }
        p.turned = p.frame != bind;
        if (p.turned)
            return p;
        if (!top)
            top = p;
    }
    return top;
}
// 1 sequence of a rig, wherever it is stored: an animation asset of a package or a sequence inside a studio model.
struct RigSequence
{
    std::string name;
    AnimationInfo info;
    std::function<std::shared_ptr<const AnimationClip>()> load;
};
std::optional<ReferenceSample> reference_sample(std::span<const RigSequence> sequences, const ModelPreview &model,
                                                std::string &note)
{
    std::size_t root = model.bones.size();
    for (std::size_t i = 0; i < model.bones.size(); ++i)
        if (model.bones[i].parent < 0)
        {
            root = i;
            break;
        }
    if (root == model.bones.size())
    {
        note = "bind pose: rig declares no root bone";
        return std::nullopt;
    }
    if (sequences.empty())
    {
        note = "bind pose: no sequence of the model is loaded";
        return std::nullopt;
    }
    auto idle_activity = [](std::string_view activity) {
        constexpr std::string_view word = "IDLE";
        return std::search(activity.begin(), activity.end(), word.begin(), word.end(), [](char a, char b) {
                   return std::toupper(static_cast<unsigned char>(a)) == b;
               }) != activity.end();
    };
    using Pick = const RigSequence *;
    std::array<std::vector<Pick>, 4> preferred; // looping idles, idles, other loops, the rest
    std::vector<Pick> singles;
    for (const auto &sequence : sequences)
    {
        const auto &info = sequence.info;
        if (info.delta)
            continue;
        if (info.frames == 1)
            singles.push_back(&sequence);
        preferred[(idle_activity(info.activity) ? 0 : 2) + (info.looping ? 0 : 1)].push_back(&sequence);
    }
    std::vector<Pick> candidates;
    for (const auto &group : preferred)
        candidates.insert(candidates.end(), group.begin(), group.end());
    if (candidates.empty())
    {
        note = "bind pose: no absolute sequence loaded";
        return std::nullopt;
    }
    // The sequence that places the rig: the most preferred one that keeps the body's size (emotes grow a prop out of
    // nothing). One that turns the rig out of its bind frame settles it. One that does not is either a rig standing in its
    // bind frame or a leftover sequence without the turn, so there most of the rig's sequences decide.
    const auto placing = placing_bones(model);
    struct Placed
    {
        Pick pick;
        Placement at;
    };
    std::optional<Placed> chosen, resized;
    std::map<std::array<int, 9>, std::pair<std::size_t, Placed>> votes;
    for (std::size_t i = 0; i < candidates.size(); ++i)
    {
        std::optional<Placement> at;
        try
        {
            if (const auto clip = candidates[i]->load())
                at = placement(model, placing, sample_animation(*clip, 0, false));
        }
        catch (const std::exception &)
        {
        }
        if (!at)
            continue;
        if (!at->rigid)
        {
            if (!resized)
                resized = Placed{candidates[i], *at};
            continue;
        }
        if (votes.empty() && at->turned)
        {
            chosen = Placed{candidates[i], *at};
            break;
        }
        auto &vote = votes.try_emplace(at->frame, std::size_t(0), Placed{candidates[i], *at}).first->second;
        if (++vote.first * 2 > candidates.size())
            break;
    }
    if (!chosen && !votes.empty())
    {
        const auto most = std::max_element(votes.begin(), votes.end(), [](const auto &a, const auto &b) {
            return a.second.first < b.second.first;
        });
        chosen = most->second.second;
    }
    if (!chosen)
        chosen = resized;
    if (!chosen)
    {
        note = "bind pose: no sequence places the rig";
        return std::nullopt;
    }
    PreviewMatrix inverse{};
    for (unsigned k = 0; k < 12; ++k)
        inverse[k] = model.bones[root].inverse_bind[k];
    ReferenceSample out;
    // Callers carry the whole mesh by the root (reference_root) or the rest-skinned mesh (reference_pose).
    out.root = affine_multiply(chosen->at.transform, affine_multiply(model.bones[root].world, inverse));
    for (float x : out.root)
        if (!std::isfinite(x))
        {
            note = "bind pose: root transform is nonfinite";
            return std::nullopt;
        }
    out.source = chosen->pick->name;
    // Reference sequence: the first single-frame absolute sequence whose root rests exactly at bind (root skinning is
    // the identity to float precision), i.e. a pose authored in the rig's own bind frame rather than a placed action.
    // Its bone pose is the engine's reference pose for parts the rest table leaves apart (e.g. titan finger segments).
    for (const auto &single : singles)
    {
        std::shared_ptr<const AnimationClip> limb_clip;
        try
        {
            limb_clip = single->load();
        }
        catch (const std::exception &)
        {
            continue;
        }
        if (!limb_clip)
            continue;
        auto limb = sample_animation(*limb_clip, 0, false);
        if (root >= limb.skinning.size() || limb.skinning.size() < model.bones.size())
            continue;
        bool finite = true;
        for (const auto &m : limb.skinning)
            for (float x : m)
                finite = finite && std::isfinite(x);
        if (!finite)
            continue;
        const auto &r = limb.skinning[root];
        const float precision = 16 * std::numeric_limits<float>::epsilon();
        bool at_bind = true;
        for (unsigned row = 0; row < 3; ++row)
        {
            for (unsigned c = 0; c < 3; ++c)
                at_bind = at_bind && std::abs(r[row * 4 + c] - (row == c ? 1.f : 0.f)) <= precision;
            const float reach = 1 + std::abs(model.bones[root].world[row * 4 + 3]);
            at_bind = at_bind && std::abs(r[row * 4 + 3]) <= precision * reach;
        }
        if (!at_bind)
            continue;
        out.limbs = std::move(limb.skinning);
        out.limb_source = single->name;
        break;
    }
    note = "reference pose: " + (out.limb_source.empty() ? std::string("bind") : out.limb_source) + ", placed by " +
           out.source;
    return out;
}
// The sequences a packaged model declares, as far as the packages hold them. The packages outlive the result.
std::vector<RigSequence> package_sequences(std::span<const Package> packages, const Package &owner, const Asset &mdl,
                                           const ModelPreview &model)
{
    const auto refs = model_animation_guids(packages, owner, mdl);
    std::vector<RigSequence> out;
    if (refs.empty())
        return out;
    std::unordered_map<std::uint64_t, std::pair<const Package *, const Asset *>> providers;
    for (const auto &p : packages)
        for (const auto &a : p.assets)
            providers.try_emplace(a.guid, &p, &a);
    for (const auto guid : refs)
    {
        const auto found = providers.find(guid);
        if (found == providers.end())
            continue;
        const auto *p = found->second.first;
        const auto *a = found->second.second;
        try
        {
            out.push_back({a->name, inspect_animation(packages, *p, *a, model),
                           [packages, p, a, &model] { return load_animation(packages, *p, *a, model); }});
        }
        catch (const std::exception &)
        {
        }
    }
    return out;
}
// The sequences stored inside an MDL. The bytes and the model outlive the result.
std::vector<RigSequence> studio_sequences(std::span<const std::uint8_t> mdl, const ModelPreview &model)
{
    std::vector<RigSequence> out;
    for (auto &entry : inspect_studio_animations(mdl))
        if (entry.blocker.empty())
            out.push_back({entry.info.name, entry.info,
                           [mdl, &model, index = entry.index] { return load_studio_animation(mdl, model, index); }});
    return out;
}
std::optional<PreviewMatrix> reference_root(std::span<const Package> packages, const Package &owner, const Asset &mdl,
                                            const ModelPreview &model, std::string &note)
{
    auto sample = reference_sample(package_sequences(packages, owner, mdl, model), model, note);
    if (!sample)
        return std::nullopt;
    return sample->root;
}
std::shared_ptr<const ModelPreview> reference_pose(std::span<const RigSequence> sequences, const ModelPreview &model,
                                                   std::string &note, std::vector<PreviewMatrix> *palette = nullptr)
{
    const auto sample = reference_sample(sequences, model, note);
    if (!sample)
        return nullptr;
    // The bind pose is the rig's own rest (bone table locals chained to world), not the space the vertices were
    // compiled in: each vertex is skinned by its influences through rest world x inverse bind (pose-to-bone), which
    // puts parts whose bones rest away from their compiled pose (e.g. titan fingers) on their bones as the engine's
    // reference pose does; where rest equals the compile pose this is the identity. The placement then carries the
    // rest root to the idle root rigidly: placement = idle root x inverse rest root world. Vertices without usable
    // influences follow the placement alone (idle root x root inverse bind).
    std::size_t root = 0;
    while (root < model.bones.size() && model.bones[root].parent >= 0)
        ++root;
    std::vector<PreviewMatrix> rest(model.bones.size());
    bool rest_valid = root < model.bones.size();
    for (std::size_t b = 0; b < model.bones.size() && rest_valid; ++b)
    {
        PreviewMatrix inverse{};
        for (unsigned k = 0; k < 12; ++k)
            inverse[k] = model.bones[b].inverse_bind[k];
        rest[b] = affine_multiply(model.bones[b].world, inverse);
        for (float x : rest[b])
            rest_valid = rest_valid && std::isfinite(x);
    }
    PreviewMatrix carry{};
    if (rest_valid)
    {
        // sample root (idle root x root inverse bind) x inverse(rest root world x root inverse bind) = idle root x
        // inverse rest root world; built from the sample root so reference_root callers share the same placement.
        const auto rest_skin_inverse = affine_inverse(rest[root]);
        if (rest_skin_inverse)
            carry = affine_multiply(sample->root, *rest_skin_inverse);
        else
            rest_valid = false;
    }
    // A reference sequence pose replaces the rest pose of the limbs. It is aligned to the rest pose on the bone that
    // carries most of the mesh (largest summed vertex weight), so the body keeps the rest orientation the placement
    // stands upright while every part takes the reference sequence's pose relative to it.
    if (rest_valid && sample->limbs.size() == model.bones.size())
    {
        std::vector<double> carried(model.bones.size());
        for (const auto &v : model.vertices)
            for (const auto &influence : v.influences)
                if (influence.bone < carried.size() && influence.weight > 0)
                    carried[influence.bone] += influence.weight;
        const auto body = std::size_t(std::max_element(carried.begin(), carried.end()) - carried.begin());
        const auto limb_inverse = body < carried.size() && carried[body] > 0 ? affine_inverse(sample->limbs[body])
                                                                           : std::nullopt;
        if (limb_inverse)
        {
            carry = affine_multiply(carry, affine_multiply(rest[body], *limb_inverse));
            rest = sample->limbs;
        }
    }
    if (rest_valid)
        note += ", rest-skinned";
    if (palette)
    {
        palette->assign(model.bones.size(), sample->root);
        if (rest_valid)
            for (std::size_t b = 0; b < rest.size() && b < palette->size(); ++b)
                (*palette)[b] = affine_multiply(carry, rest[b]);
    }
    auto out = std::make_shared<ModelPreview>(model);
    for (auto &v : out->vertices)
    {
        const double p[3]{v.position[0], v.position[1], v.position[2]}, n[3]{v.normal[0], v.normal[1], v.normal[2]};
        PreviewMatrix m = sample->root;
        if (rest_valid && !v.influences.empty())
        {
            double total = 0;
            bool usable = true;
            for (const auto &influence : v.influences)
                if (influence.bone >= rest.size() || !(influence.weight >= 0))
                    usable = false;
                else
                    total += influence.weight;
            if (usable && total > 0)
            {
                PreviewMatrix blend{};
                for (const auto &influence : v.influences)
                    for (unsigned k = 0; k < 12; ++k)
                        blend[k] += float(influence.weight / total) * rest[influence.bone][k];
                m = affine_multiply(carry, blend);
            }
        }
        double nn[3];
        for (unsigned row = 0; row < 3; ++row)
        {
            v.position[row] = float(m[row * 4] * p[0] + m[row * 4 + 1] * p[1] + m[row * 4 + 2] * p[2] + m[row * 4 + 3]);
            nn[row] = m[row * 4] * n[0] + m[row * 4 + 1] * n[1] + m[row * 4 + 2] * n[2];
        }
        const double l = std::sqrt(nn[0] * nn[0] + nn[1] * nn[1] + nn[2] * nn[2]);
        if (l > 0)
            for (unsigned row = 0; row < 3; ++row)
                v.normal[row] = float(nn[row] / l);
    }
    return out;
}
struct Draw
{
    std::uint32_t first, count, slot;
};
std::vector<Draw> gather(const ModelPreview &m)
{
    std::vector<Draw> draws;
    if (m.submeshes.empty())
    {
        if (m.indices.size() % 3 || m.indices.size() > std::numeric_limits<std::uint32_t>::max())
            throw Error("Thumbnail index list is invalid");
        if (!m.indices.empty())
            draws.push_back({0, std::uint32_t(m.indices.size()), 0});
    }
    else
        for (const auto &mesh : m.submeshes)
        {
            if (mesh.lod || mesh.bodymodel || !mesh.index_count)
                continue;
            if (mesh.first_index > m.indices.size() || mesh.index_count > m.indices.size() - mesh.first_index ||
                mesh.index_count % 3)
                throw Error("Thumbnail submesh index range is invalid");
            draws.push_back({mesh.first_index, mesh.index_count, mesh.material_slot});
        }
    if (draws.empty() || m.vertices.empty())
        throw Error("Thumbnail has no default-body LOD0 triangles");
    for (const auto &d : draws)
        for (std::uint32_t i = 0; i < d.count; ++i)
            if (m.indices[d.first + i] >= m.vertices.size())
                throw Error("Thumbnail index exceeds vertex buffer");
    return draws;
}
// View basis in Source model space (+X forward, +Z up): r right, u up, f from the eye toward the model.
struct ViewBasis
{
    std::array<double, 3> r, u, f;
    double azimuth = 0; // eye azimuth (thumbnail_view::Basis::eye_azimuth)
};
ViewBasis view_basis(const thumbnail_view::Footprint &footprint)
{
    const auto b = thumbnail_view::basis(footprint);
    return {b.right, b.up, b.forward, b.eye_azimuth};
}
double dot3(const std::array<double, 3> &a, const auto &b)
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
// Perspective camera on the bounding sphere, then an off-centre projection
// fitted to the projected extents so every model fills the frame. each(visit)
// passes every view-space point (centred on the bounds) to visit(x,y,z).
template <class Each> void fit_projection(Prepared &out, double radius, Each each)
{
    constexpr double rad = std::numbers::pi / 180;
    const double distance = radius / std::sin(field_of_view_degrees * rad * .5);
    double x0 = INFINITY, x1 = -INFINITY, y0 = INFINITY, y1 = -INFINITY, z0 = INFINITY, z1 = -INFINITY;
    each([&](double px, double py, double pz) {
        const double z = pz + distance;
        x0 = std::min(x0, px / z);
        x1 = std::max(x1, px / z);
        y0 = std::min(y0, py / z);
        y1 = std::max(y1, py / z);
        z0 = std::min(z0, z);
        z1 = std::max(z1, z);
    });
    const double cx = (x0 + x1) * .5, cy = (y0 + y1) * .5,
                 h = std::max({x1 - x0, y1 - y0, 1e-9}) * .5 * (1 + frame_margin);
    const double n = z0 * .98, zfar = z1 * 1.02, a = zfar / (zfar - n), b = -n * zfar / (zfar - n);
    out.view_projection = {float(1 / h),
                           0,
                           0,
                           0,
                           0,
                           float(1 / h),
                           0,
                           0,
                           float(-cx / h),
                           float(-cy / h),
                           float(a),
                           1,
                           float(-distance * cx / h),
                           float(-distance * cy / h),
                           float(a * distance + b),
                           float(distance)};
    out.eye = {0, 0, float(-distance)};
    out.near_plane = n;
    out.far_plane = zfar;
}
// The camera of a prepared model: the shared three-quarter view from its footprint, or with out.elevation the front
// elevation (eye on the model's +X, +Z up).
ViewBasis frame_basis(const Prepared &out, const thumbnail_view::Footprint &footprint)
{
    if (out.elevation <= 0)
        return view_basis(footprint);
    const auto b = thumbnail_view::basis(0, 0);
    return {b.right, b.up, b.forward, b.eye_azimuth};
}
// Frames the view-space points each(visit) passes (centred on the bounds, radius bounds them): fit_projection, or
// with out.elevation an orthographic square of out.elevation units, lowest point on the bottom edge, x = 0 centred.
template <class Each> void frame_projection(Prepared &out, double radius, Each each)
{
    if (out.elevation <= 0)
        return fit_projection(out, radius, each);
    double y0 = INFINITY;
    each([&](double, double py, double) { y0 = std::min(y0, py); });
    const double s = 2 / out.elevation, depth = .5 / (radius * (1 + frame_margin));
    out.view_projection = {float(s), 0, 0, 0, 0, float(s), 0, 0, 0, 0, float(depth), 0, 0, float(-y0 * s - 1), .5f, 1};
    out.near_plane = out.far_plane = 0;
    constexpr double rad = std::numbers::pi / 180;
    out.eye = {0, 0, float(-radius / std::sin(field_of_view_degrees * rad * .5))};
}
Prepared prepare(std::shared_ptr<const ModelPreview> model, std::shared_ptr<const std::vector<Package>> packages,
                 bool reference, bool skinned, double elevation, unsigned pixels)
{
    Prepared out;
    out.elevation = elevation;
    out.pixels = pixels;
    auto draws = gather(*model);
    if (reference && !model->name.empty() && !cache_directory().empty())
    {
        Hash name;
        name.text(model->name);
        if (elevation > 0)
            name.pod(elevation); // its own render, never the three-quarter one
        if (pixels != side)
            name.pod(pixels); // each displayed edge is its own render
        out.cache = cache_directory() / (hex64(name.value) + "_" + hex64(content_hash(*model)) + "_v" +
                                         std::to_string(renderer_version) + ".png");
        std::error_code ec;
        if (fs::is_regular_file(out.cache, ec))
        {
            try
            {
                out.cached = decode_png(out.cache, pixels);
                return out;
            }
            catch (const std::exception &)
            {
                fs::remove(out.cache, ec);
            }
        }
    }
    // Many models are authored in a bone frame (characters, weapons) and only
    // stand upright once their rig is posed. Editor models are trimmed of bones
    // and influences, so the full source asset is decoded again for the pose.
    std::shared_ptr<const ModelPreview> base = model, posed;
    out.pose = reference ? "bind pose: no packages or model GUID" : "as given";
    if (reference && packages && model->source_guid)
    {
        try
        {
            // One GUID can ship in several packages (map, patch and staging copies); a copy whose model data does not
            // decode must not cost the model its pose, so every copy is tried in package order until one decodes.
            const Package *owner = nullptr;
            const Asset *mdl = nullptr;
            std::shared_ptr<ModelPreview> full;
            std::string failure;
            for (const auto &p : *packages)
            {
                for (const auto &a : p.assets)
                    if (a.guid == model->source_guid && a.type == "mdl_")
                    {
                        if (!model->bones.empty())
                        {
                            owner = &p;
                            mdl = &a;
                            break;
                        }
                        try
                        {
                            full = std::make_shared<ModelPreview>(preview_model(p, a));
                            owner = &p;
                            mdl = &a;
                            break;
                        }
                        catch (const std::exception &e)
                        {
                            if (failure.empty())
                                failure = e.what();
                        }
                    }
                if (mdl)
                    break;
            }
            if (!mdl)
                out.pose = failure.empty() ? "bind pose: model asset absent from loaded packages"
                                           : "bind pose: " + failure;
            else
            {
                if (full && !full->bones.empty())
                {
                    draws = gather(*full);
                    base = std::move(full);
                }
                if (base->bones.empty())
                    out.pose = "bind pose: model has no bones";
                else
                    posed = reference_pose(package_sequences(*packages, *owner, *mdl, *base), *base, out.pose);
            }
        }
        catch (const std::exception &e)
        {
            posed.reset();
            if (base != model)
            {
                base = model;
                draws = gather(*model);
            }
            out.pose = std::string("bind pose: ") + e.what();
        }
    }
    const auto &m = *base;
    const auto &source = posed && posed->vertices.size() == m.vertices.size() ? *posed : m;
    // Compact the drawn vertices; bounds come from the posed geometry actually drawn.
    std::vector<std::uint32_t> remap(source.vertices.size(), UINT32_MAX);
    std::vector<std::uint32_t> used;
    std::array<double, 3> low{INFINITY, INFINITY, INFINITY}, high{-INFINITY, -INFINITY, -INFINITY};
    for (const auto &d : draws)
        for (std::uint32_t i = 0; i < d.count; ++i)
        {
            const auto index = m.indices[d.first + i];
            if (remap[index] != UINT32_MAX)
                continue;
            remap[index] = std::uint32_t(used.size());
            used.push_back(index);
            const auto &v = source.vertices[index];
            for (unsigned axis = 0; axis < 3; ++axis)
            {
                if (!std::isfinite(v.position[axis]) || !std::isfinite(v.normal[axis]))
                    throw Error("Thumbnail contains invalid position or normal");
                low[axis] = std::min(low[axis], double(v.position[axis]));
                high[axis] = std::max(high[axis], double(v.position[axis]));
            }
        }
    std::array<double, 3> center{};
    for (unsigned axis = 0; axis < 3; ++axis)
        center[axis] = (low[axis] + high[axis]) * .5;
    double radius = 0;
    for (auto index : used)
    {
        const auto &p = source.vertices[index].position;
        double r2 = 0;
        for (unsigned axis = 0; axis < 3; ++axis)
        {
            const double d = p[axis] - center[axis];
            r2 += d * d;
        }
        radius = std::max(radius, r2);
    }
    radius = std::sqrt(radius);
    if (!std::isfinite(radius) || radius < 1e-8)
        throw Error("Thumbnail model has degenerate bounds");
    thumbnail_view::Footprint footprint;
    for (auto index : used)
    {
        const auto &p = source.vertices[index].position;
        footprint.add(p[0] - center[0], p[1] - center[1]);
    }
    const auto basis = frame_basis(out, footprint);
    const auto &r = basis.r;
    const auto &u = basis.u;
    const auto &f = basis.f;
    out.rows = {r, u, f};
    out.azimuth = basis.azimuth;
    out.vertices.reserve(used.size());
    if (skinned)
    {
        // GPU skinning in the shared vertex shader: bind-space vertices with their own influences; the pose palette
        // folds in the view transform, so vertices without influences ride an extra identity bone. A skinned vertex is
        // a convex blend of its bones' images of it, so the transformed per-bone boxes bound every pose.
        const std::size_t rigid = m.bones.size();
        out.skinned = true;
        out.bone_bounds.assign(rigid + 1, {INFINITY, INFINITY, INFINITY, -INFINITY, -INFINITY, -INFINITY});
        auto grow = [&](std::size_t bone, const PreviewVec3 &p) {
            auto &box = out.bone_bounds[bone];
            for (unsigned a = 0; a < 3; ++a)
            {
                box[a] = std::min(box[a], p[a]);
                box[a + 3] = std::max(box[a + 3], p[a]);
            }
        };
        for (auto index : used)
        {
            const auto &v = m.vertices[index];
            const auto first = out.influences.size();
            float sum = 0;
            if (v.influences.empty())
            {
                out.influences.push_back({std::uint32_t(rigid), 1.f});
                grow(rigid, v.position);
            }
            else
            {
                for (const auto &w : v.influences)
                {
                    if (w.bone >= rigid || !std::isfinite(w.weight) || w.weight < 0)
                        throw Error("Thumbnail vertex influence is invalid");
                    out.influences.push_back(w);
                    sum += w.weight;
                    grow(w.bone, v.position);
                }
                if (sum < 1e-8f)
                    throw Error("Thumbnail vertex has zero influence weight");
            }
            if (out.influences.size() > std::numeric_limits<std::uint32_t>::max())
                throw Error("Thumbnail influences exceed the 32-bit GPU reference range");
            out.vertices.push_back({{v.position[0], v.position[1], v.position[2]},
                                    {v.normal[0], v.normal[1], v.normal[2]},
                                    {v.uv[0], v.uv[1]},
                                    {std::uint32_t(first), std::uint32_t(out.influences.size() - first)},
                                    v.color});
        }
    }
    else
        for (auto index : used)
        {
            const auto &v = source.vertices[index];
            const std::array<double, 3> p{v.position[0] - center[0], v.position[1] - center[1],
                                          v.position[2] - center[2]};
            out.vertices.push_back({{float(dot3(r, p)), float(dot3(u, p)), float(dot3(f, p))},
                                    {float(dot3(r, v.normal)), float(dot3(u, v.normal)), float(dot3(f, v.normal))},
                                    {v.uv[0], v.uv[1]},
                                    {0, 0},
                                    v.color});
        }
    for (const auto &d : draws)
    {
        std::uint32_t slot = d.slot;
        if (!m.skin_families.empty() && slot < m.skin_families[0].size())
            slot = m.skin_families[0][slot];
        DrawRange range{std::uint32_t(out.indices.size()), d.count, 0, {}};
        if (slot < m.materials.size())
        {
            range.guid = m.materials[slot].guid;
            range.name = m.materials[slot].name;
        }
        for (std::uint32_t i = 0; i < d.count; ++i)
            out.indices.push_back(remap[m.indices[d.first + i]]);
        out.ranges.push_back(std::move(range));
    }
    if (!skinned)
        frame_projection(out, radius, [&](auto visit) {
            for (const auto &v : out.vertices)
                visit(double(v.position[0]), double(v.position[1]), double(v.position[2]));
        });
    return out;
}
// One GPU-skinned pose: frames the box of every bone's transformed bind bounds and returns the palette with the
// thumbnail view (centre, rotation) folded into each skinning matrix (3x4 rows, the shader's BoneMatrix).
std::vector<PreviewMatrix> frame_skinned(Prepared &p, const std::vector<PreviewMatrix> &skinning)
{
    const std::size_t rigid = p.bone_bounds.size() - 1;
    if (skinning.size() != rigid)
        throw Error("Thumbnail pose skeleton differs from model");
    static constexpr PreviewMatrix identity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    auto matrix = [&](std::size_t bone) -> const PreviewMatrix & {
        return bone < rigid ? skinning[bone] : identity;
    };
    std::vector<std::array<double, 3>> corners;
    std::array<double, 3> low{INFINITY, INFINITY, INFINITY}, high{-INFINITY, -INFINITY, -INFINITY};
    for (std::size_t bone = 0; bone < p.bone_bounds.size(); ++bone)
    {
        const auto &box = p.bone_bounds[bone];
        if (!(box[0] <= box[3]))
            continue;
        const auto &m = matrix(bone);
        for (unsigned c = 0; c < 8; ++c)
        {
            const double q[3]{box[c & 1 ? 3 : 0], box[c & 2 ? 4 : 1], box[c & 4 ? 5 : 2]};
            std::array<double, 3> w{};
            for (unsigned row = 0; row < 3; ++row)
            {
                w[row] = m[row * 4 + 3];
                for (unsigned k = 0; k < 3; ++k)
                    w[row] += double(m[row * 4 + k]) * q[k];
                if (!std::isfinite(w[row]))
                    throw Error("Thumbnail pose transform is nonfinite");
                low[row] = std::min(low[row], w[row]);
                high[row] = std::max(high[row], w[row]);
            }
            corners.push_back(w);
        }
    }
    if (corners.empty())
        throw Error("Thumbnail has no skinned geometry");
    std::array<double, 3> center{};
    for (unsigned a = 0; a < 3; ++a)
        center[a] = (low[a] + high[a]) * .5;
    double radius = 0;
    for (const auto &w : corners)
    {
        double r2 = 0;
        for (unsigned a = 0; a < 3; ++a)
        {
            const double d = w[a] - center[a];
            r2 += d * d;
        }
        radius = std::max(radius, r2);
    }
    radius = std::sqrt(radius);
    if (!std::isfinite(radius) || radius < 1e-8)
        throw Error("Thumbnail model has degenerate bounds");
    thumbnail_view::Footprint footprint;
    for (const auto &w : corners)
        footprint.add(w[0] - center[0], w[1] - center[1]); // the posed bone boxes
    const auto basis = frame_basis(p, footprint);
    const auto &r = basis.r;
    const auto &u = basis.u;
    const auto &f = basis.f;
    p.rows = {r, u, f};
    p.azimuth = basis.azimuth;
    frame_projection(p, radius, [&](auto visit) {
        for (const auto &w : corners)
        {
            const std::array<double, 3> d{w[0] - center[0], w[1] - center[1], w[2] - center[2]};
            visit(dot3(r, d), dot3(u, d), dot3(f, d));
        }
    });
    const std::array<double, 3> *rows[3]{&r, &u, &f};
    std::vector<PreviewMatrix> palette(p.bone_bounds.size());
    for (std::size_t bone = 0; bone < palette.size(); ++bone)
    {
        const auto &m = matrix(bone);
        for (unsigned row = 0; row < 3; ++row)
            for (unsigned col = 0; col < 4; ++col)
            {
                double v = 0;
                for (unsigned k = 0; k < 3; ++k)
                    v += (*rows[row])[k] * (double(m[k * 4 + col]) - (col == 3 ? center[k] : 0));
                palette[bone][row * 4 + col] = float(v);
            }
    }
    return palette;
}
// Scene composition (map_scene_thumbnail) on a background worker: each part's default-body LOD0 placed by its
// transform, the view turned about up toward the most non-enclosing content, then expressed in view space
// (x right, y up, z forward) with the eye at the scene origin.
using SceneVec = std::array<double, 3>;
SceneVec cross3(const SceneVec &a, const SceneVec &b)
{
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
bool unit3(SceneVec &v)
{
    const double l = std::sqrt(dot3(v, v));
    if (!std::isfinite(l) || !(l > 0))
        return false;
    for (auto &c : v)
        c /= l;
    return true;
}
Prepared prepare_scene(std::vector<ThumbnailScenePart> parts, ThumbnailSceneView view, fs::path cache)
{
    constexpr double rad = std::numbers::pi / 180;
    Prepared out;
    out.cache = std::move(cache);
    out.scene = true;
    out.pose = "scene view from its origin";
    SceneVec up = view.up;
    if (!unit3(up))
        up = {0, 0, 1};
    // e1: the default look direction flattened onto the horizon; e2: left of it (Source: cross(+Z, +X) = +Y).
    SceneVec e1 = view.forward;
    for (int attempt = 0; attempt < 3; ++attempt)
    {
        const double along = dot3(e1, up);
        for (unsigned a = 0; a < 3; ++a)
            e1[a] -= up[a] * along;
        if (unit3(e1))
            break;
        e1 = {0, 0, 0};
        e1[std::size_t(attempt)] = 1; // forward parallel to up: any horizontal direction
    }
    const SceneVec e2 = cross3(up, e1);
    std::vector<SceneVec> positions, normals;
    std::vector<std::pair<std::size_t, std::size_t>> scored; // index ranges of parts that do not enclose the eye
    for (const auto &part : parts)
    {
        if (!part.model || !std::isfinite(part.scale) || !(part.scale > 0))
            continue;
        std::vector<Draw> draws;
        try
        {
            draws = gather(*part.model);
        }
        catch (const std::exception &)
        {
            continue; // no default-body LOD0 triangles: the part adds nothing to the view
        }
        const auto &m = *part.model;
        std::vector<std::uint32_t> remap(m.vertices.size(), UINT32_MAX);
        const std::size_t first_index = out.indices.size();
        SceneVec low{INFINITY, INFINITY, INFINITY}, high{-INFINITY, -INFINITY, -INFINITY};
        for (const auto &d : draws)
        {
            std::uint32_t slot = d.slot;
            if (!m.skin_families.empty() && slot < m.skin_families[0].size())
                slot = m.skin_families[0][slot];
            DrawRange range{std::uint32_t(out.indices.size()), d.count, 0, {}};
            if (slot < m.materials.size())
            {
                range.guid = m.materials[slot].guid;
                range.name = m.materials[slot].name;
            }
            range.package = part.package;
            const auto &x = part.axes;
            range.mirrored = x[0][0] * (x[1][1] * x[2][2] - x[1][2] * x[2][1]) -
                                 x[0][1] * (x[1][0] * x[2][2] - x[1][2] * x[2][0]) +
                                 x[0][2] * (x[1][0] * x[2][1] - x[1][1] * x[2][0]) <
                             0;
            if (out.indices.size() + d.count > std::numeric_limits<std::uint32_t>::max())
                throw Error("Scene thumbnail exceeds the 32-bit index range");
            for (std::uint32_t i = 0; i < d.count; ++i)
            {
                const auto index = m.indices[d.first + i];
                if (remap[index] == UINT32_MAX)
                {
                    if (positions.size() >= std::numeric_limits<std::uint32_t>::max())
                        throw Error("Scene thumbnail exceeds the 32-bit vertex range");
                    const auto &v = m.vertices[index];
                    SceneVec p{part.origin[0] - view.eye[0], part.origin[1] - view.eye[1],
                               part.origin[2] - view.eye[2]},
                        n{};
                    for (unsigned a = 0; a < 3; ++a)
                        for (unsigned c = 0; c < 3; ++c)
                        {
                            p[c] += part.axes[a][c] * (part.scale * double(v.position[a]));
                            n[c] += part.axes[a][c] * double(v.normal[a]);
                        }
                    for (unsigned c = 0; c < 3; ++c)
                    {
                        if (!std::isfinite(p[c]))
                            throw Error("Scene thumbnail contains an invalid position");
                        low[c] = std::min(low[c], p[c]);
                        high[c] = std::max(high[c], p[c]);
                    }
                    if (!unit3(n))
                        n = up;
                    remap[index] = std::uint32_t(positions.size());
                    positions.push_back(p);
                    normals.push_back(n);
                    out.vertices.push_back({{0, 0, 0}, {0, 0, 0}, {v.uv[0], v.uv[1]}, {0, 0}, v.color});
                }
                out.indices.push_back(remap[index]);
            }
            out.ranges.push_back(std::move(range));
        }
        const bool encloses = low[0] < 0 && high[0] > 0 && low[1] < 0 && high[1] > 0 && low[2] < 0 && high[2] > 0;
        if (!encloses)
            scored.emplace_back(first_index, out.indices.size());
    }
    if (out.indices.empty())
        throw Error("Scene has no drawable triangles");
    // Shifted frustum: half extent h (tangent), horizon at the lower third; elevations [shift - h, shift + h] show.
    const double h = std::tan(scene_field_of_view_degrees * rad * .5),
                 shift = h * (1 - 2 * scene_horizon_from_bottom);
    // Azimuth histogram, one bin per raster column of a full turn, weighted by each triangle's solid angle.
    const double field = 2 * std::atan(h);
    const auto bins = std::size_t(std::ceil(side * 2 * std::numbers::pi / field));
    const auto window = std::max<std::size_t>(1, std::size_t(std::llround(double(bins) * field / (2 * std::numbers::pi))));
    std::vector<double> weight(bins);
    double total = 0;
    for (const auto &[first, last] : scored)
        for (std::size_t i = first; i + 2 < last; i += 3)
        {
            const auto &a = positions[out.indices[i]], &b = positions[out.indices[i + 1]],
                       &c = positions[out.indices[i + 2]];
            const SceneVec centre{(a[0] + b[0] + c[0]) / 3, (a[1] + b[1] + c[1]) / 3, (a[2] + b[2] + c[2]) / 3};
            const double d2 = dot3(centre, centre);
            const double x = dot3(e1, centre), y = dot3(e2, centre), horizontal = std::hypot(x, y);
            if (!(d2 > 0) || !(horizontal > 0))
                continue;
            const double t = dot3(up, centre) / horizontal;
            if (t < shift - h || t > shift + h)
                continue;
            const auto area = cross3(SceneVec{b[0] - a[0], b[1] - a[1], b[2] - a[2]}, SceneVec{c[0] - a[0], c[1] - a[1], c[2] - a[2]});
            const double w = .5 * std::sqrt(dot3(area, area)) / d2;
            if (!std::isfinite(w))
                continue;
            double turn = std::atan2(y, x) / (2 * std::numbers::pi);
            if (turn < 0)
                turn += 1;
            weight[std::min(bins - 1, std::size_t(turn * double(bins)))] += w;
            total += w;
        }
    // Circular window sum; the default direction (bin 0) wins ties.
    std::size_t best = 0;
    if (total > 0)
    {
        const std::size_t half = window / 2;
        double sum = 0;
        for (std::size_t k = 0; k < window; ++k)
            sum += weight[(bins - half + k) % bins];
        double top = sum;
        for (std::size_t centre = 1; centre < bins; ++centre)
        {
            sum += weight[(centre + bins + window - 1 - half) % bins] - weight[(centre + bins - half - 1) % bins];
            if (sum > top)
            {
                top = sum;
                best = centre;
            }
        }
    }
    const double yaw = 2 * std::numbers::pi * (double(best) + .5 * (total > 0)) / double(bins);
    SceneVec f{}, r{};
    for (unsigned a = 0; a < 3; ++a)
        f[a] = std::cos(yaw) * e1[a] + std::sin(yaw) * e2[a];
    r = cross3(f, up);
    double far_distance = 0, near_distance = INFINITY;
    for (std::size_t i = 0; i < positions.size(); ++i)
    {
        const auto &p = positions[i], &n = normals[i];
        auto &g = out.vertices[i];
        g.position[0] = float(dot3(r, p));
        g.position[1] = float(dot3(up, p));
        g.position[2] = float(dot3(f, p));
        g.normal[0] = float(dot3(r, n));
        g.normal[1] = float(dot3(up, n));
        g.normal[2] = float(dot3(f, n));
        far_distance = std::max(far_distance, std::sqrt(dot3(p, p)));
    }
    // Near plane: half the closest distance from the eye to any triangle's plane, so no visible surface is clipped.
    for (std::size_t i = 0; i + 2 < out.indices.size(); i += 3)
    {
        const auto &a = positions[out.indices[i]], &b = positions[out.indices[i + 1]],
                   &c = positions[out.indices[i + 2]];
        SceneVec n = cross3(SceneVec{b[0] - a[0], b[1] - a[1], b[2] - a[2]}, SceneVec{c[0] - a[0], c[1] - a[1], c[2] - a[2]});
        if (unit3(n))
            near_distance = std::min(near_distance, std::abs(dot3(n, a)));
    }
    if (!(far_distance > 0))
        throw Error("Scene has degenerate bounds");
    // 24-bit depth: keep the near/far ratio within 2^16 so distant layers stay separated.
    const double zfar = far_distance * 1.02,
                 n = std::clamp(near_distance * .5, zfar / 65536., zfar * .5), a = zfar / (zfar - n),
                 b = -n * zfar / (zfar - n);
    out.view_projection = {float(1 / h), 0, 0, 0, 0, float(1 / h), 0, 0, 0, float(-shift / h), float(a), 1,
                           0,            0, float(b), 0};
    out.eye = {0, 0, 0};
    out.near_plane = n;
    out.far_plane = zfar;
    out.rows = {r, up, f};
    out.scene_view = view;
    if (view.sun)
    {
        SceneVec s{dot3(r, view.to_sun), dot3(up, view.to_sun), dot3(f, view.to_sun)};
        if (unit3(s))
        {
            out.scene_sun = true;
            out.key_direction = {float(s[0]), float(s[1]), float(s[2])};
            for (unsigned c = 0; c < 3; ++c)
                out.key_color[c] = 1.15f * view.sun_hue[c];
        }
    }
    if (view.ambient)
    {
        out.scene_ambient = true;
        for (unsigned c = 0; c < 3; ++c)
            out.ambient_color[c] = .30f * view.ambient_hue[c];
    }
    return out;
}
// package: the model was decoded from a package outside the loaded catalog (map_assets_model_package), whose own
// materials it is drawn with.
const ModelMaterialBinding *thumbnail_material(const DrawRange &range, const fs::path &package = {})
{
    if (!package.empty())
        return range.guid           ? map_assets_get_material_guid_from(package, range.guid)
               : range.name.empty() ? nullptr
                                    : map_assets_get_material_from(package, range.name);
    if (range.guid)
        return map_assets_get_material_guid(range.guid);
    return range.name.empty() ? nullptr : map_assets_get_material(range.name);
}
// texture: 2 mips, the supersampled raster (mip 0, supersample x the displayed edge) and the displayed image (mip 1).
// view shows mip 1 only (drawn 1:1 by the UI); full (sRGB, both mips) feeds GenerateMips so the box filter averages
// linear light.
struct Output
{
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> view, full;
    ComPtr<ID3D11RenderTargetView> shown; // mip 1 (display encoded), the preview stage's composite target
    unsigned edge = 0;                    // displayed edge (mip 1)
};
struct Image
{
    std::weak_ptr<const ModelPreview> source;
    fs::path package; // the source's package when it is outside the loaded catalog (map_assets_model_package)
    bool reference = true;
    std::future<Prepared> job;
    bool started = false;
    std::shared_ptr<Prepared> prepared;
    ComPtr<ID3D11Buffer> vertices, indices;
    Output output;
    std::string error;
    std::uint64_t touched{};
    std::size_t rendered_ready = SIZE_MAX;
    std::string pose;
    // GPU skinning: current pose palette (changes per frame without re-preparing the geometry).
    bool skinned = false, pose_dirty = false, final = false;
    // Live scene view: kept geometry re-rendered at its own size whenever the look changes (pose_dirty).
    bool live = false;
    double look_yaw = 0, look_pitch = 0;
    unsigned size = side; // displayed edge in device pixels
    std::string quality;  // what the drawn image was rendered from (ModelThumbnailResult::quality)
    // Derived once from the drawn geometry and its projection (render): which screen winding faces the viewer (the
    // side the authored vertex normals point to), and each range's clip depth for back-to-front translucent order.
    std::shared_ptr<const std::vector<PreviewMatrix>> skinning;
    fs::path cache;        // disk copy of the final render
    bool linked = false;   // also stored under the caller's source identity
    ComPtr<ID3D11Buffer> influences, palette;
    ComPtr<ID3D11ShaderResourceView> influence_view, palette_view;
    // Preview stage: the drawn positions (view space, posed) as shadow casters; refilled per pose when skinned.
    ComPtr<ID3D11Buffer> stage_vertices;
    bool stage_filled = false;
    native_draw::Mesh native_mesh; // world-space (Z up) editor vertex records for the game shaders
    bool native_filled = false;
};
struct Thumbnails
{
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11RasterizerState> raster;
    // Material face culling (ModelMaterialBinding::cull): [front is counter-clockwise][D3D11_CULL_MODE - 1], made on
    // first use from the base raster state.
    std::array<std::array<ComPtr<ID3D11RasterizerState>, 3>, 2> culled;
    ID3D11RasterizerState *cull_state(bool front_ccw, D3D11_CULL_MODE mode)
    {
        auto &state = culled[front_ccw][std::size_t(mode) - 1];
        if (!state)
        {
            D3D11_RASTERIZER_DESC rs{};
            raster->GetDesc(&rs);
            rs.CullMode = mode;
            rs.FrontCounterClockwise = front_ccw;
            require(device->CreateRasterizerState(&rs, &state), "Thumbnail cull state failed");
        }
        return state.Get();
    }
    ComPtr<ID3D11DepthStencilState> depth_write, depth_read;
    ComPtr<ID3D11BlendState> opaque, blended, additive;
    ComPtr<ID3D11Buffer> model_constants, light_constants;
    std::unique_ptr<native_draw::Renderer> native; // real game shaders (native_draw.hpp)
    // Preview stage (preview_studio.hpp): backdrop, floor, bloom and composite programs; the floor's raster state
    // (no depth clip: the floor runs past the model's depth range and its clamped depth keeps it in order: nearer
    // than the near plane is nearer than the model, beyond the far plane is behind it); the stage constants and the
    // sun shadow, released with the raster targets while idle.
    ComPtr<ID3D11VertexShader> full_vs, ground_vs;
    ComPtr<ID3D11PixelShader> backdrop_ps, ground_ps, bright_ps, blur_ps, composite_ps;
    ComPtr<ID3D11RasterizerState> floor_raster;
    ComPtr<ID3D11DepthStencilState> depth_off;
    ComPtr<ID3D11SamplerState> linear_clamp;
    ComPtr<ID3D11Buffer> stage_constants;
    std::unique_ptr<MapViewportShadow> shadow;
    // The studio's reflection cube in the world frame (game shaders) and in view space (shared model shader).
    preview_studio::StudioCube studio_cube, studio_view_cube;
    std::optional<preview_studio::Orientation> fallback_studio; // view space to studio; none: a scene's own light
    std::uint64_t shadow_serial = 0;
    // Multisampled raster targets by raster edge (images are drawn at their displayed edge x supersample). All are
    // released after a UI frame that rendered nothing (begin_frame), so idle thumbnails hold no raster memory.
    UINT target_samples = 1;
    struct Target
    {
        ComPtr<ID3D11Texture2D> color, depth;
        ComPtr<ID3D11RenderTargetView> color_view;
        ComPtr<ID3D11DepthStencilView> depth_view;
        ComPtr<ID3D11ShaderResourceView> depth_source;
        // Preview stage: multisampled HDR raster (shares the depth), its resolve, and the bloom pair at
        // 1 / preview_studio::bloom_divisor of the raster edge.
        ComPtr<ID3D11Texture2D> hdr_msaa, hdr, bloom_a, bloom_b;
        ComPtr<ID3D11RenderTargetView> hdr_msaa_view, bloom_a_view, bloom_b_view;
        ComPtr<ID3D11ShaderResourceView> hdr_source, bloom_a_source, bloom_b_source;
    };
    std::map<unsigned, Target> targets;
    // The parts of a raster target a pass uses, each made on first use: depth always, the RGBA8 colour (scenes) or the
    // HDR set (preview stage).
    void make_target(unsigned size, Target &t, bool stage)
    {
        D3D11_TEXTURE2D_DESC td{};
        td.Width = td.Height = size;
        td.MipLevels = td.ArraySize = 1;
        td.SampleDesc.Count = target_samples;
        if (!t.depth)
        {
            // Reverse-Z float depth (native_draw), readable for the game PSs that sample the opaque scene depth.
            td.Format = DXGI_FORMAT_R32_TYPELESS;
            td.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
            require(device->CreateTexture2D(&td, nullptr, &t.depth), "Thumbnail depth texture failed");
            D3D11_DEPTH_STENCIL_VIEW_DESC dv{};
            dv.Format = DXGI_FORMAT_D32_FLOAT;
            dv.ViewDimension = target_samples > 1 ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
            require(device->CreateDepthStencilView(t.depth.Get(), &dv, &t.depth_view), "Thumbnail depth view failed");
            D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
            sv.Format = DXGI_FORMAT_R32_FLOAT;
            sv.ViewDimension = target_samples > 1 ? D3D11_SRV_DIMENSION_TEXTURE2DMS : D3D11_SRV_DIMENSION_TEXTURE2D;
            sv.Texture2D.MipLevels = 1;
            require(device->CreateShaderResourceView(t.depth.Get(), &sv, &t.depth_source),
                    "Thumbnail depth source failed");
        }
        D3D11_RENDER_TARGET_VIEW_DESC rv{};
        rv.ViewDimension = target_samples > 1 ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D;
        if (!stage && !t.color)
        {
            td.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
            td.BindFlags = D3D11_BIND_RENDER_TARGET;
            require(device->CreateTexture2D(&td, nullptr, &t.color), "Thumbnail colour target failed");
            rv.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
            require(device->CreateRenderTargetView(t.color.Get(), &rv, &t.color_view), "Thumbnail colour view failed");
        }
        if (stage && !t.hdr_msaa)
        {
            td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            td.BindFlags = D3D11_BIND_RENDER_TARGET;
            require(device->CreateTexture2D(&td, nullptr, &t.hdr_msaa), "Thumbnail HDR target failed");
            require(device->CreateRenderTargetView(t.hdr_msaa.Get(), nullptr, &t.hdr_msaa_view),
                    "Thumbnail HDR view failed");
            auto single = [&](unsigned edge, ComPtr<ID3D11Texture2D> &texture, ComPtr<ID3D11RenderTargetView> *view,
                              ComPtr<ID3D11ShaderResourceView> &source) {
                D3D11_TEXTURE2D_DESC sd = td;
                sd.Width = sd.Height = edge;
                sd.SampleDesc.Count = 1;
                sd.BindFlags = D3D11_BIND_SHADER_RESOURCE | (view ? D3D11_BIND_RENDER_TARGET : 0u);
                require(device->CreateTexture2D(&sd, nullptr, &texture), "Thumbnail post texture failed");
                if (view)
                    require(device->CreateRenderTargetView(texture.Get(), nullptr, view->GetAddressOf()),
                            "Thumbnail post view failed");
                require(device->CreateShaderResourceView(texture.Get(), nullptr, &source),
                        "Thumbnail post source failed");
            };
            const unsigned bloom = std::max(1u, size / preview_studio::bloom_divisor);
            single(size, t.hdr, nullptr, t.hdr_source);
            single(bloom, t.bloom_a, &t.bloom_a_view, t.bloom_a_source);
            single(bloom, t.bloom_b, &t.bloom_b_view, t.bloom_b_source);
        }
    }
    std::map<std::tuple<const ModelPreview *, double, unsigned>, Image> images; // by model, elevation extent, edge
    std::vector<std::future<Prepared>> draining;
    std::vector<ComPtr<ID3D11ShaderResourceView>> retired;
    std::uint64_t ui_frame = UINT64_MAX;
    std::uint64_t revision{}, rendered_frame = UINT64_MAX;
    std::size_t touched_this_frame{}, touched_last_frame{};
    std::size_t pending{}; // images whose prepare job is still owned by `images`
    void retire(const Image &image)
    {
        if (image.output.view)
            retired.push_back(image.output.view);
    }
    explicit Thumbnails(ID3D11Device *input) : device(input)
    {
        input->GetImmediateContext(&context);
        const auto shader = model_material_shader();
        ComPtr<ID3DBlob> vb, pb, error;
        require(rsr::compile_shader_cached(shader.data(), shader.size(), "ReSource model thumbnail", nullptr, nullptr,
                                           "vs", "vs_5_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &vb, &error),
                "Thumbnail vertex shader compilation failed");
        require(rsr::compile_shader_cached(shader.data(), shader.size(), "ReSource model thumbnail", nullptr, nullptr,
                                           "ps", "ps_5_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &pb, &error),
                "Thumbnail pixel shader compilation failed");
        require(device->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), nullptr, &vs),
                "Thumbnail vertex shader creation failed");
        require(device->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), nullptr, &ps),
                "Thumbnail pixel shader creation failed");
        const D3D11_INPUT_ELEMENT_DESC elements[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 2, DXGI_FORMAT_R32G32_UINT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0}};
        require(device->CreateInputLayout(elements, UINT(std::size(elements)), vb->GetBufferPointer(),
                                          vb->GetBufferSize(), &layout),
                "Thumbnail input layout failed");
        // Multisampling: the highest count the device supports for every raster target (scene colour, stage HDR, depth).
        UINT samples = 1;
        for (UINT count : {8u, 4u, 2u})
        {
            UINT a{}, b{}, c{};
            if (SUCCEEDED(device->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, count, &a)) && a &&
                SUCCEEDED(device->CheckMultisampleQualityLevels(DXGI_FORMAT_R16G16B16A16_FLOAT, count, &c)) && c &&
                SUCCEEDED(device->CheckMultisampleQualityLevels(DXGI_FORMAT_D32_FLOAT, count, &b)) && b)
            {
                samples = count;
                break;
            }
        }
        D3D11_RASTERIZER_DESC rs{};
        rs.FillMode = D3D11_FILL_SOLID;
        rs.CullMode = D3D11_CULL_NONE;
        rs.DepthClipEnable = TRUE;
        rs.MultisampleEnable = samples > 1;
        require(device->CreateRasterizerState(&rs, &raster), "Thumbnail raster state failed");
        D3D11_DEPTH_STENCIL_DESC ds{};
        ds.DepthEnable = TRUE;
        ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        ds.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL; // reverse-Z, as native_draw draws
        require(device->CreateDepthStencilState(&ds, &depth_write), "Thumbnail depth state failed");
        ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        require(device->CreateDepthStencilState(&ds, &depth_read), "Thumbnail depth state failed");
        // Colour only: thumbnails stay opaque against the cleared studio backdrop.
        auto blend = [&](bool enable, D3D11_BLEND source, D3D11_BLEND target, ComPtr<ID3D11BlendState> &out) {
            D3D11_BLEND_DESC bd{};
            auto &t = bd.RenderTarget[0];
            t.BlendEnable = enable;
            t.SrcBlend = source;
            t.DestBlend = target;
            t.BlendOp = D3D11_BLEND_OP_ADD;
            t.SrcBlendAlpha = D3D11_BLEND_ZERO;
            t.DestBlendAlpha = D3D11_BLEND_ONE;
            t.BlendOpAlpha = D3D11_BLEND_OP_ADD;
            t.RenderTargetWriteMask =
                D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
            require(device->CreateBlendState(&bd, &out), "Thumbnail blend state failed");
        };
        blend(false, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, opaque);
        blend(true, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA, blended);
        blend(true, D3D11_BLEND_ONE, D3D11_BLEND_ONE, additive);
        auto constants = [&](UINT bytes, ComPtr<ID3D11Buffer> &out) {
            D3D11_BUFFER_DESC bd{};
            bd.ByteWidth = bytes;
            bd.Usage = D3D11_USAGE_DEFAULT;
            bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            require(device->CreateBuffer(&bd, nullptr, &out), "Thumbnail constants failed");
        };
        constants(sizeof(ModelConstants), model_constants);
        constants(sizeof(LightConstants), light_constants);
        target_samples = samples;
        make_stage(rs);
    }
    // Preview stage programs and states (preview_studio.hpp after the shadow receiver, stage_source).
    void make_stage(const D3D11_RASTERIZER_DESC &base)
    {
        const std::string source =
            std::string(MapViewportShadow::receiver_hlsl()) + preview_studio::hlsl + stage_source;
        auto program = [&](const char *entry, const char *profile) {
            ComPtr<ID3DBlob> blob, error;
            require(rsr::compile_shader_cached(source.data(), source.size(), "ReSource model thumbnail stage", nullptr,
                                               nullptr, entry, profile, D3DCOMPILE_ENABLE_STRICTNESS, 0, &blob,
                                               &error),
                    "Thumbnail stage shader compilation failed");
            return blob;
        };
        auto vertex = [&](const char *entry, ComPtr<ID3D11VertexShader> &out) {
            const auto blob = program(entry, "vs_5_0");
            require(device->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &out),
                    "Thumbnail stage vertex shader creation failed");
        };
        auto pixel = [&](const char *entry, ComPtr<ID3D11PixelShader> &out) {
            const auto blob = program(entry, "ps_5_0");
            require(device->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &out),
                    "Thumbnail stage pixel shader creation failed");
        };
        vertex("fullvs", full_vs);
        vertex("groundvs", ground_vs);
        pixel("backdropps", backdrop_ps);
        pixel("groundps", ground_ps);
        pixel("bright", bright_ps);
        pixel("blur", blur_ps);
        pixel("compositeps", composite_ps);
        D3D11_RASTERIZER_DESC rs = base;
        rs.DepthClipEnable = FALSE;
        require(device->CreateRasterizerState(&rs, &floor_raster), "Thumbnail floor raster state failed");
        D3D11_DEPTH_STENCIL_DESC ds{};
        ds.DepthEnable = FALSE;
        require(device->CreateDepthStencilState(&ds, &depth_off), "Thumbnail depth state failed");
        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        require(device->CreateSamplerState(&sd, &linear_clamp), "Thumbnail stage sampler failed");
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = sizeof(StageConstants);
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        require(device->CreateBuffer(&bd, nullptr, &stage_constants), "Thumbnail stage constants failed");
    }
    // Scene thumbnails without a sun of their own: key from upper camera-left; the shader's fixed fill
    // (.74,.21,-.64) then falls in from camera-right.
    static std::array<float, 3> normal3(float x, float y, float z)
    {
        const float l = std::sqrt(x * x + y * y + z * z);
        return {x / l, y / l, z / l};
    }
    static std::array<float, 3> light_key() { return normal3(-.55f, .62f, -.56f); }
    Target &target_for(unsigned edge, bool stage = false)
    {
        auto &t = targets[edge];
        if (!t.depth || (stage ? !t.hdr_msaa : !t.color))
            make_target(edge, t, stage);
        return t;
    }
    Output make_output(unsigned size = side)
    {
        Output out;
        out.edge = size;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = td.Height = size * supersample;
        td.MipLevels = 2;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
        td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        require(device->CreateTexture2D(&td, nullptr, &out.texture), "Thumbnail output texture failed");
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
        sv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        sv.Texture2D.MostDetailedMip = 1;
        sv.Texture2D.MipLevels = 1;
        require(device->CreateShaderResourceView(out.texture.Get(), &sv, &out.view), "Thumbnail output view failed");
        sv.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        sv.Texture2D.MostDetailedMip = 0;
        sv.Texture2D.MipLevels = 2;
        require(device->CreateShaderResourceView(out.texture.Get(), &sv, &out.full),
                "Thumbnail output filter view failed");
        return out;
    }
    // A stored render (display-encoded square RGBA) into the displayed mip; its edge comes from the image itself.
    void upload(Image &image, const Bytes &rgba)
    {
        const auto edge = unsigned(std::lround(std::sqrt(double(rgba.size() / 4))));
        if (!edge || std::size_t(edge) * edge * 4 != rgba.size())
            throw Error("Thumbnail cache image is not square");
        if (!image.output.texture || image.output.edge != edge)
        {
            retire(image);
            image.size = edge;
            image.output = make_output(edge);
        }
        context->UpdateSubresource(image.output.texture.Get(), D3D11CalcSubresource(1, 0, 2), nullptr, rgba.data(),
                                   edge * 4, 0);
    }
    // False while the game shader stages of its materials are still compiling (drawn on a later frame).
    bool render(Image &image)
    {
        auto &p = *image.prepared;
        if (!native)
            native = std::make_unique<native_draw::Renderer>(device.Get());
        std::vector<native_draw::Range> ranges(p.ranges.size());
        for (std::size_t i = 0; i < ranges.size(); ++i)
        {
            const auto &range = p.ranges[i];
            ranges[i].first = range.first;
            ranges[i].count = range.count;
            ranges[i].material = thumbnail_material(range, range.package.empty() ? image.package : range.package);
            ranges[i].mirrored = range.mirrored;
        }
        if (!native->ready(ranges))
            return false;
        constexpr std::uint64_t resource_limit =
            std::uint64_t(D3D11_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_A_TERM) * 1024 * 1024;
        if (!image.vertices)
        {
            if (p.vertices.size() * sizeof(GpuVertex) > resource_limit ||
                p.indices.size() * sizeof(std::uint32_t) > resource_limit)
                throw Error("Thumbnail geometry exceeds the D3D11 resource size limit");
            auto buffer = [&](const void *data, std::size_t bytes, UINT bind, ComPtr<ID3D11Buffer> &out) {
                D3D11_BUFFER_DESC bd{};
                bd.ByteWidth = UINT(bytes);
                bd.Usage = D3D11_USAGE_IMMUTABLE;
                bd.BindFlags = bind;
                D3D11_SUBRESOURCE_DATA data_desc{data, 0, 0};
                require(device->CreateBuffer(&bd, &data_desc, &out), "Thumbnail geometry buffer failed");
            };
            buffer(p.vertices.data(), p.vertices.size() * sizeof(GpuVertex), D3D11_BIND_VERTEX_BUFFER, image.vertices);
            buffer(p.indices.data(), p.indices.size() * sizeof(std::uint32_t), D3D11_BIND_INDEX_BUFFER, image.indices);
        }
        std::vector<PreviewMatrix> palette; // the pose's skinning matrices (view folded in), when skinned
        if (p.skinned)
        {
            auto structured = [&](const void *data, std::size_t bytes, UINT stride, D3D11_USAGE usage,
                                  ComPtr<ID3D11Buffer> &out, ComPtr<ID3D11ShaderResourceView> &view) {
                if (bytes > resource_limit)
                    throw Error("Thumbnail skinning data exceeds the D3D11 resource size limit");
                D3D11_BUFFER_DESC bd{};
                bd.ByteWidth = UINT(bytes);
                bd.Usage = usage;
                bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
                bd.StructureByteStride = stride;
                D3D11_SUBRESOURCE_DATA init{data, 0, 0};
                require(device->CreateBuffer(&bd, data ? &init : nullptr, &out), "Thumbnail skinning buffer failed");
                D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
                sv.Format = DXGI_FORMAT_UNKNOWN;
                sv.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
                sv.Buffer.NumElements = UINT(bytes / stride);
                require(device->CreateShaderResourceView(out.Get(), &sv, &view), "Thumbnail skinning view failed");
            };
            if (!image.skinning)
                throw Error("Thumbnail skinned frame has no pose");
            if (!image.influences)
                structured(p.influences.data(), p.influences.size() * sizeof(PreviewInfluence),
                           sizeof(PreviewInfluence), D3D11_USAGE_IMMUTABLE, image.influences, image.influence_view);
            palette = frame_skinned(p, *image.skinning);
            if (!image.palette)
                structured(nullptr, palette.size() * sizeof(PreviewMatrix), sizeof(PreviewMatrix), D3D11_USAGE_DEFAULT,
                           image.palette, image.palette_view);
            context->UpdateSubresource(image.palette.Get(), 0, nullptr, palette.data(), 0, 0);
        }
        if (!image.output.texture || image.output.edge != image.size)
        {
            retire(image);
            image.output = make_output(image.size);
        }
        ModelConstants mc{};
        std::copy(p.view_projection.begin(), p.view_projection.end(), mc.view_projection);
        if (image.live)
        {
            // Look-around (eye at the origin): turn yaw (left positive) about +Y, then pitch (up positive) about the
            // turned right axis; rows of M map a view-space point to look space ahead of the stored projection.
            constexpr double rad = std::numbers::pi / 180;
            const double cy = std::cos(image.look_yaw * rad), sy = std::sin(image.look_yaw * rad),
                         cp = std::cos(image.look_pitch * rad), sp = std::sin(image.look_pitch * rad);
            const double right[3]{cy, 0, sy}, ahead[3]{-sy * cp, sp, cy * cp}, above[3]{sy * sp, cp, -cy * sp};
            double m[16]{};
            for (unsigned i = 0; i < 3; ++i)
            {
                m[i * 4 + 0] = right[i];
                m[i * 4 + 1] = above[i];
                m[i * 4 + 2] = ahead[i];
            }
            m[15] = 1;
            for (unsigned row = 0; row < 4; ++row)
                for (unsigned col = 0; col < 4; ++col)
                {
                    double v = 0;
                    for (unsigned k = 0; k < 4; ++k)
                        v += m[row * 4 + k] * double(p.view_projection[k * 4 + col]);
                    mc.view_projection[row * 4 + col] = float(v);
                }
        }
        const float base[4]{.56f, .58f, .61f, 1};
        std::copy(base, base + 4, mc.color);
        mc.options[1] = p.skinned ? 1.f : 0.f;
        { // reverse-Z (native_draw): game shaders, the fallback model shader and the stage floor share one depth
            std::array<float, 16> standard{};
            std::copy_n(mc.view_projection, 16, standard.begin());
            const auto reversed = native_draw::reverse_depth(standard);
            std::copy(reversed.begin(), reversed.end(), mc.view_projection);
        }
        context->UpdateSubresource(model_constants.Get(), 0, nullptr, &mc, 0, 0);
        // The host renderer rebinds its state after editor UI construction. Release
        // output hazards now so cached textures are safe for the ImGui draw pass.
        ID3D11ShaderResourceView *empty[10]{};
        context->PSSetShaderResources(0, 10, empty);
        render_stage(image, p, mc, palette, image.size * supersample, ranges);
        return true;
    }
    // The model's pipeline: geometry, skinning, the shared model shader and its constants.
    void bind_model(const Image &image)
    {
        context->RSSetState(raster.Get());
        context->IASetInputLayout(layout.Get());
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        auto *vb = image.vertices.Get();
        UINT stride = sizeof(GpuVertex), offset = 0;
        context->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
        context->IASetIndexBuffer(image.indices.Get(), DXGI_FORMAT_R32_UINT, 0);
        context->VSSetShader(vs.Get(), nullptr, 0);
        context->GSSetShader(nullptr, nullptr, 0);
        context->HSSetShader(nullptr, nullptr, 0);
        context->DSSetShader(nullptr, nullptr, 0);
        context->PSSetShader(ps.Get(), nullptr, 0);
        auto *cb = model_constants.Get();
        context->VSSetConstantBuffers(0, 1, &cb);
        context->PSSetConstantBuffers(0, 1, &cb);
        auto *lb = light_constants.Get();
        context->PSSetConstantBuffers(2, 1, &lb);
        ID3D11ShaderResourceView *skin[2]{image.palette_view.Get(), image.influence_view.Get()};
        context->VSSetShaderResources(8, 2, skin);
    }
    void unbind_model()
    {
        ID3D11ShaderResourceView *empty[2]{};
        context->RSSetState(raster.Get());
        clear_model_material(context.Get());
        context->VSSetShaderResources(8, 2, empty);
        context->OMSetBlendState(nullptr, nullptr, UINT_MAX);
    }
    // A range without a drawable game PS (native_draw fallback): the shared model shader with the material's own
    // textures (untextured when it has none), its blend state and face culling.
    void draw_fallback(const Image &image, const native_draw::Range &range, bool translucent, bool front_ccw)
    {
        bind_model(image);
        const auto *binding = range.material;
        const bool usable = binding && *binding;
        if (usable)
        {
            binding->bind(context.Get());
            binding->bind_blend(context.Get());
        }
        else
        {
            clear_model_material(context.Get());
            context->OMSetBlendState(opaque.Get(), nullptr, UINT_MAX);
        }
        if (fallback_studio)
        {
            auto *cube = studio_view_cube.get(device.Get(), context.Get(), *fallback_studio);
            auto *cube_sampler = studio_view_cube.sampler_state();
            context->PSSetShaderResources(4, 1, &cube);
            context->PSSetSamplers(1, 1, &cube_sampler);
        }
        const auto cull = usable ? binding->cull : D3D11_CULL_NONE;
        context->RSSetState(cull == D3D11_CULL_NONE ? raster.Get() : cull_state(front_ccw != range.mirrored, cull));
        context->OMSetDepthStencilState(translucent ? depth_read.Get() : depth_write.Get(), 0);
        context->DrawIndexed(range.count, range.first, 0);
        unbind_model();
    }
    // A model image on the preview stage (preview_studio.hpp), in the order material_preview's model mode draws it:
    // backdrop, opaque ranges, the floor with the model's sun shadow, translucent ranges, then bloom and the tonemap,
    // box-filtered from the raster into the displayed mip. Lit by the studio's key light, reflection cube and ambient,
    // all turned with the view.
    // Draws the image's ranges with their own game shaders (native_draw) in the prepared world frame: Z up, the
    // centred model space (models) or eye-relative scene space (scenes), world = rows^T * view. Ranges with no
    // drawable game PS use the shared model shader (draw_fallback); their materials are logged once.
    void draw_native(Image &image, const Prepared &p, const ModelConstants &mc, const std::vector<PreviewMatrix> &palette,
                     std::vector<native_draw::Range> &ranges, map::NativeFrame frame, const native_draw::Pass &pass,
                     std::function<void()> after_opaque)
    {
        const auto &R = p.rows;
        auto to_world = [&](const double v[3]) {
            std::array<float, 3> w{};
            for (unsigned a = 0; a < 3; ++a)
                w[a] = float(R[0][a] * v[0] + R[1][a] * v[1] + R[2][a] * v[2]);
            return w;
        };
        if (!image.native_filled || p.skinned)
        {
            std::vector<native_draw::Vertex> records(p.vertices.size());
            for (std::size_t i = 0; i < p.vertices.size(); ++i)
            {
                const auto &v = p.vertices[i];
                double at[3]{v.position[0], v.position[1], v.position[2]}, n[3]{v.normal[0], v.normal[1], v.normal[2]};
                if (p.skinned && v.influence[1])
                { // posed exactly as the vertex shader skins them (the palette folds in the view)
                    double sum = 0, pa[3]{}, na[3]{};
                    for (std::uint32_t k = v.influence[0]; k < v.influence[0] + v.influence[1] && k < p.influences.size();
                         ++k)
                    {
                        const auto &w = p.influences[k];
                        if (w.bone >= palette.size())
                            continue;
                        const auto &m = palette[w.bone];
                        for (unsigned row = 0; row < 3; ++row)
                        {
                            pa[row] += (m[row * 4] * at[0] + m[row * 4 + 1] * at[1] + m[row * 4 + 2] * at[2] +
                                        m[row * 4 + 3]) *
                                       w.weight;
                            na[row] += (m[row * 4] * n[0] + m[row * 4 + 1] * n[1] + m[row * 4 + 2] * n[2]) * w.weight;
                        }
                        sum += w.weight;
                    }
                    for (unsigned row = 0; row < 3; ++row)
                    {
                        at[row] = pa[row] / std::max(sum, 1e-8);
                        n[row] = na[row];
                    }
                }
                const double length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                for (auto &c : n)
                    c = length > 0 ? c / length : 0;
                const auto wp = to_world(at), wn = to_world(n);
                records[i] = native_draw::vertex(wp.data(), wn.data(), v.uv, v.color);
            }
            if (!image.native_mesh.vertices)
                image.native_mesh = native->make_mesh(records, p.indices, p.skinned);
            else
                native->update(context.Get(), image.native_mesh, records, p.indices);
            image.native_filled = true;
        }
        native_draw::Camera camera;
        for (unsigned a = 0; a < 3; ++a)
            for (unsigned c = 0; c < 4; ++c)
                camera.view_projection[a * 4 + c] = float(R[0][a] * mc.view_projection[c] +
                                                          R[1][a] * mc.view_projection[4 + c] +
                                                          R[2][a] * mc.view_projection[8 + c]);
        for (unsigned c = 0; c < 4; ++c)
            camera.view_projection[12 + c] = mc.view_projection[12 + c];
        const double eye_view[3]{p.eye[0], p.eye[1], p.eye[2]};
        camera.eye = to_world(eye_view);
        camera.z_near = float(p.near_plane);
        camera.z_far = float(p.far_plane);
        const bool ccw = native_draw::front_counter_clockwise(camera.view_projection);
        for (auto &range : ranges)
        {
            double sum[3]{};
            const std::uint32_t step = std::max<std::uint32_t>(1, range.count / 64);
            unsigned n = 0;
            for (std::uint32_t k = 0; k < range.count; k += step, ++n)
                for (unsigned a = 0; a < 3; ++a)
                    sum[a] += p.vertices[p.indices[range.first + k]].position[a];
            // translucent order: view-space depth of the range's sampled centre
            range.distance = n ? sum[2] / n - p.eye[2] : 0;
        }
        native_draw::Hooks hooks;
        hooks.after_opaque = std::move(after_opaque);
        hooks.fallback = [&](const native_draw::Range &range, bool translucent) {
            draw_fallback(image, range, translucent, ccw);
        };
        const auto stats = native->draw(context.Get(), frame, camera, image.native_mesh, ranges, pass, hooks);
        unbind_model();
        for (const auto &name : stats.fallback_materials)
            if (fallback_logged.insert(name).second)
                std::fprintf(stderr, "[thumbnail] no game pixel shader, editor model shader: %s\n", name.c_str());
        if (!native->last_error().empty() && error_logged.insert(native->last_error()).second)
            std::fprintf(stderr, "[thumbnail] game shaders: %s\n", native->last_error().c_str());
    }
    std::set<std::string> fallback_logged, error_logged;
    void render_stage(Image &image, const Prepared &p, const ModelConstants &mc,
                      const std::vector<PreviewMatrix> &palette, unsigned raster_edge,
                      std::vector<native_draw::Range> &ranges)
    {
        // Positions as drawn, in view space: as stored, or posed exactly as the vertex shader skins them.
        std::vector<StageVertex> drawn(p.vertices.size());
        for (std::size_t i = 0; i < p.vertices.size(); ++i)
        {
            const auto &v = p.vertices[i];
            auto &out = drawn[i];
            std::copy_n(v.position, 3, out.position);
            std::copy_n(v.uv, 2, out.uv);
            if (!p.skinned || !v.influence[1])
                continue;
            double sum = 0, at[3]{};
            for (std::uint32_t k = v.influence[0]; k < v.influence[0] + v.influence[1] && k < p.influences.size(); ++k)
            {
                const auto &w = p.influences[k];
                if (w.bone >= palette.size())
                    continue;
                const auto &m = palette[w.bone];
                for (unsigned row = 0; row < 3; ++row)
                    at[row] += (double(m[row * 4]) * v.position[0] + double(m[row * 4 + 1]) * v.position[1] +
                                double(m[row * 4 + 2]) * v.position[2] + m[row * 4 + 3]) *
                               w.weight;
                sum += w.weight;
            }
            for (unsigned row = 0; row < 3; ++row)
                out.position[row] = float(at[row] / std::max(sum, 1e-8));
        }
        // The stage frame from the drawn box (Source model axes): footprint centred on the floor, floor at its
        // lowest point, +Z up. view = rows * (stage + origin).
        const auto &rows = p.rows;
        double low[3]{INFINITY, INFINITY, INFINITY}, high[3]{-INFINITY, -INFINITY, -INFINITY};
        for (const auto &v : drawn)
            for (unsigned a = 0; a < 3; ++a)
            {
                const double w = rows[0][a] * v.position[0] + rows[1][a] * v.position[1] + rows[2][a] * v.position[2];
                low[a] = std::min(low[a], w);
                high[a] = std::max(high[a], w);
            }
        if (!(low[0] <= high[0] && low[1] <= high[1] && low[2] <= high[2]))
            throw Error("Thumbnail has no drawn geometry");
        const auto stage = preview_studio::model_stage(high[0] - low[0], high[1] - low[1], high[2] - low[2]);
        const std::array<double, 3> origin{(low[0] + high[0]) * .5, (low[1] + high[1]) * .5, low[2]},
            centre{origin[0], origin[1], (low[2] + high[2]) * .5};
        auto to_view = [&](const std::array<double, 3> &w) {
            return std::array<double, 3>{dot3(rows[0], w), dot3(rows[1], w), dot3(rows[2], w)};
        };
        const auto sun = preview_studio::to_sun(p.azimuth);
        const auto sun_view = to_view(sun), centre_view = to_view(centre);
        // The floor is seen from above only (an elevation looks along it).
        const double eye_height =
            p.eye[0] * rows[0][2] + p.eye[1] * rows[1][2] + p.eye[2] * rows[2][2] - origin[2];
        const bool floor_visible = !p.scene && eye_height > 0 && rows[2][2] < 0; // scenes stand on their own ground
        // Sun shadow of the drawn model on the floor (the map viewport shadow system; casters use each material's
        // alpha), in view space.
        bool shadow_ok = false;
        if (floor_visible)
        {
            constexpr std::uint64_t resource_limit =
                std::uint64_t(D3D11_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_A_TERM) * 1024 * 1024;
            if (drawn.size() * sizeof(StageVertex) > resource_limit)
                throw Error("Thumbnail shadow geometry exceeds the D3D11 resource size limit");
            if (!image.stage_vertices)
            {
                D3D11_BUFFER_DESC bd{};
                bd.ByteWidth = UINT(drawn.size() * sizeof(StageVertex));
                bd.Usage = D3D11_USAGE_DEFAULT;
                bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
                require(device->CreateBuffer(&bd, nullptr, &image.stage_vertices), "Thumbnail shadow geometry failed");
                image.stage_filled = false;
            }
            if (p.skinned || !image.stage_filled)
                context->UpdateSubresource(image.stage_vertices.Get(), 0, nullptr, drawn.data(), 0, 0);
            image.stage_filled = true;
            if (!shadow)
                shadow = std::make_unique<MapViewportShadow>(device.Get());
            std::vector<MapViewportShadowRange> casters;
            std::uint64_t material_stamp = 0;
            for (const auto &range : p.ranges)
            {
                const auto *binding = thumbnail_material(range, range.package.empty() ? image.package : range.package);
                MapViewportShadowRange c{};
                c.first = range.first;
                c.count = range.count;
                c.material = binding && *binding ? binding : nullptr;
                casters.push_back(c);
                material_stamp = material_stamp * 1099511628211ull ^ range.guid;
            }
            MapViewportShadowRequest sr{};
            sr.center = {centre_view[0], centre_view[1], centre_view[2]};
            sr.half_extent = stage.shadow_half_extent;
            sr.light = {sun_view[0], sun_view[1], sun_view[2]};
            sr.geometry_stamp = ++shadow_serial;
            sr.material_stamp = material_stamp;
            sr.frame_serial = shadow_serial;
            sr.resolution = preview_studio::shadow_resolution;
            sr.pcf_radius = preview_studio::shadow_pcf_radius;
            sr.vertex_stride = sizeof(StageVertex);
            sr.force_update = true;
            const MapViewportShadowPage page{image.stage_vertices.Get(), image.indices.Get(),
                                             std::uint32_t(p.indices.size())};
            std::string shadow_error;
            shadow_ok = shadow->update(std::span<const MapViewportShadowPage>(&page, 1), casters, sr, shadow_error);
        }
        // The studio around the model, turned with the view; scenes keep their own sun and sky.
        const auto to_studio = preview_studio::orientation(p.azimuth);
        const auto &ambient = preview_studio::studio_ambient();
        auto *cube = p.scene ? nullptr : studio_cube.get(device.Get(), context.Get(), to_studio);
        if (!p.scene && !cube && error_logged.insert(studio_cube.last_error()).second)
            std::fprintf(stderr, "[thumbnail] studio reflections: %s\n", studio_cube.last_error().c_str());
        fallback_studio.reset();
        if (cube)
        {
            auto &turn = fallback_studio.emplace();
            for (unsigned r = 0; r < 3; ++r)
                for (unsigned c = 0; c < 3; ++c)
                    turn[r][c] = dot3(to_studio[r], rows[c]);
        }
        // Fallback model shader (ranges without a game PS): sun (toward the sun, view space) and sky. It reflects the
        // studio cube, or with none that same sky and sun radiance (environment.w).
        LightConstants lc{};
        lc.environment[0] = 1;
        lc.environment[1] = float(preview_studio::cube_mips - 1);
        lc.environment[3] = cube ? 0.f : 1.f;
        for (unsigned c = 0; c < 3; ++c)
        {
            lc.eye[c] = p.eye[c];
            lc.direction[c] = float(sun_view[c]);
            lc.key[c] = preview_studio::key_color;
            lc.ambient[c] = ambient.mean[c];
        }
        context->UpdateSubresource(light_constants.Get(), 0, nullptr, &lc, 0, 0);
        StageConstants sc{};
        std::copy_n(mc.view_projection, 16, sc.projection);
        for (unsigned row = 0; row < 3; ++row)
        {
            for (unsigned c = 0; c < 3; ++c)
                sc.to_view[row * 4 + c] = float(rows[row][c]);
            sc.to_view[row * 4 + 3] = float(dot3(rows[row], origin));
            sc.sun[row] = float(sun[row]);
            sc.sun_color[row] = preview_studio::key_color;
            sc.sky[row] = preview_studio::room_ceiling[row];
            sc.floor[row] = preview_studio::floor_albedo[row];
            sc.up[row] = float(rows[row][2]);
        }
        sc.occluder[2] = float(stage.occluder_z);
        sc.occluder[3] = float(stage.occluder_r);
        sc.view[0] = sc.view[1] = float(raster_edge);
        sc.view[2] = float(supersample);
        sc.view[3] = preview_studio::exposure;
        sc.post[0] = preview_studio::bloom_strength;
        sc.post[1] = preview_studio::bloom_threshold;
        context->UpdateSubresource(stage_constants.Get(), 0, nullptr, &sc, 0, 0);
        auto *sb = stage_constants.Get();
        auto &t = target_for(raster_edge, true);
        const float clear[4]{0, 0, 0, 1};
        auto *rt = t.hdr_msaa_view.Get();
        context->OMSetRenderTargets(1, &rt, t.depth_view.Get());
        context->ClearRenderTargetView(rt, clear);
        context->ClearDepthStencilView(t.depth_view.Get(), D3D11_CLEAR_DEPTH, 0, 0);
        D3D11_VIEWPORT viewport{0, 0, float(raster_edge), float(raster_edge), 0, 1};
        context->RSSetViewports(1, &viewport);
        auto fullscreen = [&](ID3D11PixelShader *program) {
            context->OMSetBlendState(nullptr, nullptr, UINT_MAX);
            context->OMSetDepthStencilState(depth_off.Get(), 0);
            context->RSSetState(raster.Get());
            context->IASetInputLayout(nullptr);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(full_vs.Get(), nullptr, 0);
            context->GSSetShader(nullptr, nullptr, 0);
            context->HSSetShader(nullptr, nullptr, 0);
            context->DSSetShader(nullptr, nullptr, 0);
            context->PSSetShader(program, nullptr, 0);
            context->PSSetConstantBuffers(4, 1, &sb);
            context->Draw(3, 0);
        };
        if (p.scene)
        { // scenes: the display background behind their own geometry
            const auto &display = model_thumbnail_background;
            const float background[4]{std::pow(display[0], 2.2f), std::pow(display[1], 2.2f),
                                      std::pow(display[2], 2.2f), 1};
            context->ClearRenderTargetView(rt, background);
        }
        else
            fullscreen(backdrop_ps.Get());
        // Game shader light: the scene's sun and sky (light_environment radiance when known, else the viewport
        // default tinted by the scene hues) or the studio key; world = the prepared frame (rows^T * view).
        map::NativeFrame frame{};
        const auto &view = p.scene_view;
        std::array<double, 3> to_sun_world = sun;
        if (p.scene && p.scene_sun)
            to_sun_world = view.to_sun;
        else if (p.scene)
        {
            const auto k = light_key();
            for (unsigned a = 0; a < 3; ++a)
                to_sun_world[a] = rows[0][a] * k[0] + rows[1][a] * k[1] + rows[2][a] * k[2];
        }
        for (unsigned c = 0; c < 3; ++c)
        {
            frame.sun_direction[c] = float(to_sun_world[c]);
            frame.sun_color[c] = !p.scene ? preview_studio::key_color
                                 : view.radiance ? view.sun_radiance[c]
                                                 : map::kNativeDefaultSun * (p.scene_sun ? view.sun_hue[c] : 1.f);
            frame.sky_color[c] = !p.scene ? ambient.mean[c]
                                 : view.radiance ? view.ambient_radiance[c]
                                                 : map::kNativeDefaultSky * (p.scene_ambient ? view.ambient_hue[c] : 1.f);
        }
        frame.environment_cube = cube;
        if (cube)
            preview_studio::ambient_gradient(to_studio, frame.sky_color, frame.ambient_gradient);
        if (p.scene) // the fallback shader lights scenes with the same sun and sky (view space)
        {
            for (unsigned c = 0; c < 3; ++c)
            {
                lc.direction[c] = float(dot3(rows[c], to_sun_world));
                lc.key[c] = frame.sun_color[c];
                lc.ambient[c] = frame.sky_color[c];
            }
            context->UpdateSubresource(light_constants.Get(), 0, nullptr, &lc, 0, 0);
        }
        if (p.scene && view.fog)
        {
            for (unsigned k = 0; k < 5; ++k)
                for (unsigned c = 0; c < 4; ++c)
                    frame.fog[k][c] = view.fog_params[k][c];
            // the geometry is drawn relative to the eye: the fog's bottom and top heights (k4.xy) move with it
            frame.fog[4][0] -= float(view.eye[2]);
            frame.fog[4][1] -= float(view.eye[2]);
        }
        native_draw::Pass native_pass;
        native_pass.color = rt;
        native_pass.depth = t.depth_view.Get();
        native_pass.depth_view = t.depth_source.Get();
        native_pass.width = native_pass.height = raster_edge;
        draw_native(image, p, mc, palette, ranges, frame, native_pass, [&] {
            if (!floor_visible)
                return;
            context->OMSetBlendState(nullptr, nullptr, UINT_MAX);
            context->OMSetDepthStencilState(depth_write.Get(), 0);
            context->RSSetState(floor_raster.Get());
            context->IASetInputLayout(nullptr);
            context->VSSetShader(ground_vs.Get(), nullptr, 0);
            context->VSSetConstantBuffers(4, 1, &sb);
            context->PSSetShader(ground_ps.Get(), nullptr, 0);
            context->PSSetConstantBuffers(4, 1, &sb);
            shadow->bind_receiver(shadow_ok);
            context->Draw(6, 0);
        });
        context->OMSetRenderTargets(0, nullptr, nullptr);
        context->ResolveSubresource(t.hdr.Get(), 0, t.hdr_msaa.Get(), 0, DXGI_FORMAT_R16G16B16A16_FLOAT);
        // Bloom (bright pass, then a separable blur) at a fraction of the raster.
        const unsigned bloom_edge = std::max(1u, raster_edge / preview_studio::bloom_divisor);
        auto *sampler = linear_clamp.Get();
        context->PSSetSamplers(0, 1, &sampler);
        ID3D11ShaderResourceView *none[2]{};
        D3D11_VIEWPORT bloom_viewport{0, 0, float(bloom_edge), float(bloom_edge), 0, 1};
        auto pass = [&](ID3D11RenderTargetView *target, ID3D11PixelShader *program, ID3D11ShaderResourceView *source,
                        float dx, float dy) {
            sc.post[2] = dx;
            sc.post[3] = dy;
            context->UpdateSubresource(stage_constants.Get(), 0, nullptr, &sc, 0, 0);
            context->PSSetShaderResources(0, 2, none);
            context->OMSetRenderTargets(1, &target, nullptr);
            context->RSSetViewports(1, &bloom_viewport);
            context->PSSetShaderResources(0, 1, &source);
            fullscreen(program);
        };
        pass(t.bloom_a_view.Get(), bright_ps.Get(), t.hdr_source.Get(), 0, 0);
        pass(t.bloom_b_view.Get(), blur_ps.Get(), t.bloom_a_source.Get(), 1.f / float(bloom_edge), 0);
        pass(t.bloom_a_view.Get(), blur_ps.Get(), t.bloom_b_source.Get(), 0, 1.f / float(bloom_edge));
        // Tonemap and box filter into the displayed mip (display encoded, as the UI and the disk cache read it).
        sc.post[2] = sc.post[3] = 0;
        context->UpdateSubresource(stage_constants.Get(), 0, nullptr, &sc, 0, 0);
        context->PSSetShaderResources(0, 2, none);
        if (!image.output.shown)
        {
            D3D11_RENDER_TARGET_VIEW_DESC rv{};
            rv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            rv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
            rv.Texture2D.MipSlice = 1;
            require(device->CreateRenderTargetView(image.output.texture.Get(), &rv, &image.output.shown),
                    "Thumbnail output target failed");
        }
        auto *shown = image.output.shown.Get();
        context->OMSetRenderTargets(1, &shown, nullptr);
        D3D11_VIEWPORT shown_viewport{0, 0, float(image.size), float(image.size), 0, 1};
        context->RSSetViewports(1, &shown_viewport);
        ID3D11ShaderResourceView *sources[2]{t.hdr_source.Get(), t.bloom_a_source.Get()};
        context->PSSetShaderResources(0, 2, sources);
        fullscreen(composite_ps.Get());
        context->PSSetShaderResources(0, 2, none);
        context->PSSetShaderResources(5, 1, none); // the shadow receiver's map
        context->OMSetRenderTargets(0, nullptr, nullptr);
    }
    // Texture roles a binding samples in the thumbnail shader (ModelMaterialBinding::bind: albedo, normal, emissive,
    // gloss) and their names in quality records.
    static constexpr const char *texture_roles[4]{"albedo", "normal", "emissive", "gloss"};
    // The bound top mip of every texture the binding samples against its full resolution
    // (ModelMaterialBinding::texture_dimensions, independent of streaming). Appends a record of each texture below
    // full resolution to waiting; counts textures checked and those at full resolution.
    static void top_mips(const ModelMaterialBinding &binding, std::size_t &textures, std::size_t &full,
                         std::string &waiting)
    {
        for (unsigned role = 0; role < 4; ++role)
        {
            const auto want = binding.texture_dimensions(role);
            if (!want[0] || !want[1])
                continue;
            ++textures;
            unsigned width = 0, height = 0;
            if (const auto view = binding.texture_hold(role))
            {
                D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
                view->GetDesc(&sd);
                ComPtr<ID3D11Resource> resource;
                view->GetResource(&resource);
                ComPtr<ID3D11Texture2D> texture;
                if (resource && SUCCEEDED(resource.As(&texture)))
                {
                    D3D11_TEXTURE2D_DESC td{};
                    texture->GetDesc(&td);
                    const UINT top = sd.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D ? sd.Texture2D.MostDetailedMip
                                     : sd.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DARRAY
                                         ? sd.Texture2DArray.MostDetailedMip
                                         : 0;
                    width = std::max(1u, td.Width >> top);
                    height = std::max(1u, td.Height >> top);
                }
            }
            if (width >= want[0] && height >= want[1])
                ++full;
            else
                waiting += (waiting.empty() ? "" : ", ") + binding.name + " " + texture_roles[role] + " " +
                           std::to_string(width) + "x" + std::to_string(height) + " of " + std::to_string(want[0]) +
                           "x" + std::to_string(want[1]);
        }
    }
    // Request every material once per visible frame (and every streamed texture of a loaded one at full
    // resolution); count those settled now: loaded with every texture at its full-resolution top mip, or failed for
    // good (a binding with a blocker draws untextured, as it would anywhere). quality: what is bound / waited for.
    std::size_t resident(const Prepared &p, const fs::path &package, std::size_t &total, std::string &quality)
    {
        std::set<std::tuple<std::uint64_t, std::string, fs::path>> keys, ready;
        std::size_t textures = 0, full = 0, failed = 0;
        std::string waiting;
        for (const auto &range : p.ranges)
        {
            if (!range.guid && range.name.empty())
                continue;
            // A scene part's own package (outside the catalog) wins over the image's.
            const fs::path &from = range.package.empty() ? package : range.package;
            std::tuple<std::uint64_t, std::string, fs::path> key{range.guid, range.guid ? std::string{} : range.name,
                                                                 from};
            if (!keys.insert(key).second)
                continue;
            if (!from.empty())
                range.guid ? map_assets_request_material_guid_from(from, range.guid)
                           : map_assets_request_material_from(from, range.name);
            else if (range.guid)
                map_assets_request_material_guid(range.guid);
            else
                map_assets_request_material(range.name);
            const auto *binding = thumbnail_material(range, from);
            if (!binding)
                continue; // still loading
            if (!*binding)
            {
                ++failed;
                ready.insert(key);
                continue;
            }
            tex_stream::request_binding(*binding, UINT32_MAX);
            const std::size_t before = full, checked = textures;
            top_mips(*binding, textures, full, waiting);
            if (full - before == textures - checked)
                ready.insert(key);
        }
        total = keys.size();
        quality = "LOD 0; materials " + std::to_string(ready.size()) + " of " + std::to_string(total) + " settled";
        if (failed)
            quality += " (" + std::to_string(failed) + " unreadable, drawn untextured)";
        quality += "; textures at full-resolution top mip " + std::to_string(full) + " of " + std::to_string(textures);
        if (!waiting.empty())
            quality += "; waiting for " + waiting;
        return ready.size();
    }
    void save(const Image &image, const fs::path &path)
    {
        const unsigned edge = image.output.edge;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = td.Height = edge;
        td.MipLevels = td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_STAGING;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        require(device->CreateTexture2D(&td, nullptr, &staging), "Thumbnail cache staging failed");
        context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, image.output.texture.Get(),
                                       D3D11CalcSubresource(1, 0, 2), nullptr);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        require(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped), "Thumbnail cache readback failed");
        SceneReadback rgba{edge, edge, Bytes(std::size_t(edge) * edge * 4)};
        for (unsigned y = 0; y < edge; ++y)
            std::copy_n(static_cast<const std::uint8_t *>(mapped.pData) + std::size_t(y) * mapped.RowPitch, edge * 4,
                        rgba.rgba.data() + std::size_t(y) * edge * 4);
        context->Unmap(staging.Get(), 0);
        std::error_code ec;
        fs::create_directories(path.parent_path(), ec);
        auto temporary = path;
        temporary += L".tmp";
        save_preview_png(rgba, temporary);
        rsr::publish_rename(temporary, path, ec);
        if (ec)
            fs::remove(temporary, ec);
    }
    std::size_t workers() const { return std::max(1u, std::thread::hardware_concurrency() / 4); }
    // O(1): called once per visible thumbnail per frame.
    std::size_t running() const { return draining.size() + pending; }
    // Renders looked up by source identity, before the model itself is decoded.
    struct Stored
    {
        std::future<Bytes> job;
        Image image;
        std::uint64_t touched{};
    };
    std::map<std::string, Stored> stored;
    // An identity naming a file on disk also carries that file's size and last write, so an edited source never
    // resolves to the render of its previous content. Called once per stored entry or link, never per frame.
    static fs::path stored_path(const std::string &identity)
    {
        if (identity.empty() || cache_directory().empty())
            return {};
        Hash h;
        h.text(identity);
        std::error_code ec;
        const auto source = ::rsr::path_utf8(identity);
        if (fs::is_regular_file(source, ec))
        {
            h.pod(std::uint64_t(fs::file_size(source, ec)));
            h.pod(std::int64_t(fs::last_write_time(source, ec).time_since_epoch().count()));
        }
        return cache_directory() / ("source_" + hex64(h.value) + "_v" + std::to_string(renderer_version) + ".png");
    }
    void begin_frame(std::uint64_t frame)
    {
        if (ui_frame == frame)
            return;
        retired.clear();
        if (rendered_frame != ui_frame)
        {
            targets.clear(); // the previous frame rendered nothing: no raster memory while idle
            shadow.reset();  // nor the stage's shadow map
        }
        ui_frame = frame;
        touched_last_frame = touched_this_frame;
        touched_this_frame = 0;
        std::erase_if(stored, [&](auto &s) {
            return s.second.touched + 120 < frame &&
                   (!s.second.job.valid() || s.second.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready);
        });
        // Scenes leave on the same idle rule as stored renders, once no disk read is in flight.
        for (auto it = scenes.begin(); it != scenes.end();)
        {
            auto next = std::next(it);
            if (it->second.touched + 120 < frame &&
                (!it->second.disk.valid() ||
                 it->second.disk.wait_for(std::chrono::seconds(0)) == std::future_status::ready))
            {
                reset(it->second.image);
                scenes.erase(it);
            }
            it = next;
        }
        std::erase_if(draining,
                      [](auto &job) { return job.wait_for(std::chrono::seconds(0)) == std::future_status::ready; });
        // Working set: twice what was visible last frame; least recently used go first.
        const std::size_t keep = std::max<std::size_t>(1, touched_last_frame) * 2;
        if (images.size() <= keep)
            return;
        // One sort instead of a full scan per evicted image.
        std::vector<decltype(images)::iterator> order;
        order.reserve(images.size());
        for (auto it = images.begin(); it != images.end(); ++it)
            order.push_back(it);
        std::stable_sort(order.begin(), order.end(),
                         [](const auto &a, const auto &b) { return a->second.touched < b->second.touched; });
        for (auto it : order)
        {
            if (images.size() <= keep || it->second.touched + 1 >= frame)
                break;
            drop(it);
        }
    }
    void drop(decltype(images)::iterator it)
    {
        retire(it->second);
        if (it->second.job.valid())
        {
            --pending;
            draining.push_back(std::move(it->second.job));
        }
        images.erase(it);
    }
    // Releases an image's output and hands a running prepare job to draining (never blocks the UI thread).
    void reset(Image &image)
    {
        retire(image);
        if (image.job.valid())
        {
            --pending;
            draining.push_back(std::move(image.job));
        }
        image = Image{};
    }
    // Scene thumbnails (map_scene_thumbnail), keyed by the caller's content identity.
    struct Scene
    {
        Image image;
        std::future<Bytes> disk; // cached render lookup, before any model is resolved
        bool disk_read = false;
        fs::path path;
        std::uint64_t touched{};
    };
    std::map<std::string, Scene> scenes;
    static fs::path scene_path(const std::string &identity)
    {
        if (identity.empty() || cache_directory().empty())
            return {};
        Hash h;
        h.text(identity);
        return cache_directory() / ("scene_" + hex64(h.value) + "_v" + std::to_string(scene_version) + ".png");
    }
    // A new catalog revision: fully textured renders stay; unfinished or failed ones are redone.
    void catalog(std::uint64_t value)
    {
        if (revision == value)
            return;
        for (auto it = images.begin(); it != images.end();)
        {
            auto next = std::next(it);
            if (!it->second.final || it->second.source.expired())
                drop(it);
            it = next;
        }
        for (auto &[identity, scene] : scenes)
            if (scene.disk_read && (!scene.image.final || (scene.image.cache.empty() && !scene.image.live)))
                // unfinished or partial (a finished live view keeps its geometry)
                reset(scene.image);
        revision = value;
    }
    // Collects a finished prepare job, then at most one upload or render per UI frame: the cached render, or the
    // geometry with every material resident so far (re-rendered as more arrive; final once all are, then saved).
    void advance(Image &image, std::uint64_t frame)
    {
        if (image.job.valid() && image.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        {
            try
            {
                image.prepared = std::make_shared<Prepared>(image.job.get());
                image.pose = image.prepared->cached.empty() ? image.prepared->pose : "disk cache";
            }
            catch (const std::exception &e)
            {
                image.error = e.what();
            }
            image.job = std::future<Prepared>{};
            --pending;
        }
        if (!image.prepared || rendered_frame == frame)
            return;
        auto &p = *image.prepared;
        if (!p.cached.empty())
        {
            rendered_frame = frame;
            upload(image, p.cached);
            image.cache = p.cache;
            image.quality = "disk cache (renderer " + std::to_string(renderer_version) +
                            ": written only from LOD 0 with every texture at its full-resolution top mip)";
            image.final = true;
            image.prepared.reset();
            return;
        }
        std::size_t total{};
        std::string quality;
        const auto ready = resident(p, image.package, total, quality);
        if (ready < total)
        {
            // Never a degraded image: nothing is drawn until every material is settled at full resolution.
            if (!image.output.view)
                image.quality = quality;
            return;
        }
        if (image.output.view && ready <= image.rendered_ready && image.rendered_ready != SIZE_MAX && !image.pose_dirty)
            return;
        rendered_frame = frame;
        try
        {
            if (!render(image))
                return; // game shader stages still compiling: drawn on a later frame
            image.rendered_ready = ready;
            image.pose_dirty = false;
            image.final = true;
            image.quality = quality;
            if (char log[2]{}; GetEnvironmentVariableA("RUT_THUMBNAIL_QUALITY_LOG", log, 2) && log[0] != '0')
                std::fprintf(stderr, "[thumbnail] %s %ux%u: %s; %s\n",
                             p.cache.empty() ? "(uncached)" : p.cache.filename().string().c_str(), image.size,
                             image.size, quality.c_str(), image.pose.c_str());
            { // every material settled at full resolution: final image
                if (!p.cache.empty())
                {
                    try
                    {
                        save(image, p.cache);
                        image.cache = p.cache;
                    }
                    catch (const std::exception &)
                    {
                    }
                }
                if (!image.skinned && !image.live)
                {
                    image.prepared.reset();
                    image.vertices.Reset();
                    image.indices.Reset();
                } // skinned geometry stays for the next pose
            }
        }
        catch (const std::exception &e)
        {
            image.error = e.what();
            image.prepared.reset();
            image.vertices.Reset();
            image.indices.Reset();
        }
    }
};
std::unique_ptr<Thumbnails> service;
}
std::shared_ptr<const ModelPreview> model_reference_pose(const std::vector<Package> &packages, const Package &owner,
                                                         const Asset &mdl, const ModelPreview &model, std::string &note)
{
    return model.bones.empty() ? (note = "bind pose: model has no bones", nullptr)
                               : reference_pose(package_sequences(packages, owner, mdl, model), model, note);
}
std::shared_ptr<const ModelPreview> studio_reference_pose(std::span<const std::uint8_t> mdl, const ModelPreview &model,
                                                          std::string &note, std::vector<PreviewMatrix> *palette)
{
    return model.bones.empty() ? (note = "bind pose: model has no bones", nullptr)
                               : reference_pose(studio_sequences(mdl, model), model, note, palette);
}
std::optional<PreviewMatrix> model_reference_root(std::span<const Package> packages, const Package &owner,
                                                  const Asset &mdl, const ModelPreview &model, std::string &note)
{
    if (model.bones.empty())
    {
        note = "bind pose: model has no bones";
        return std::nullopt;
    }
    return reference_root(packages, owner, mdl, model, note);
}
ModelThumbnailResult map_model_thumbnail(ID3D11Device *device, const std::shared_ptr<const ModelPreview> &model,
                                         std::uint64_t revision, std::uint64_t frame, ModelThumbnailPose pose,
                                         std::shared_ptr<const std::vector<PreviewMatrix>> skinning,
                                         const std::string &identity, double elevation, unsigned pixels)
{
    if (!device || !model)
        return {nullptr, false, "Model or hardware device unavailable"};
    // The displayed edge; the raster is supersample x that and must fit the device's texture limit.
    pixels = std::clamp(pixels ? pixels : side, 1u, unsigned(D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION) / supersample);
    try
    {
        if (!service || service->device.Get() != device)
            service = std::make_unique<Thumbnails>(device);
        auto &s = *service;
        s.begin_frame(frame);
        s.catalog(revision);
        const bool reference = pose == ModelThumbnailPose::reference;
        if (reference)
            skinning.reset();
        const bool skinned = bool(skinning);
        auto found = s.images.find({model.get(), elevation, pixels});
        if (found != s.images.end() && (found->second.source.lock() != model || found->second.reference != reference ||
                                        found->second.skinned != skinned))
        {
            s.drop(found);
            found = s.images.end();
        }
        if (found == s.images.end())
        {
            Image image;
            image.source = model;
            image.reference = reference;
            image.skinned = skinned;
            image.package = map_assets_model_package(model.get());
            image.size = pixels;
            found = s.images.emplace(std::tuple{model.get(), elevation, pixels}, std::move(image)).first;
        }
        auto &image = found->second;
        if (image.touched != frame)
        {
            image.touched = frame;
            ++s.touched_this_frame;
        }
        if (skinned && image.skinning != skinning)
        {
            image.skinning = std::move(skinning);
            image.pose_dirty = true;
        }
        if (!image.started && s.running() < s.workers())
        {
            image.started = true;
            image.job = std::async(std::launch::async, prepare, model, map_assets_packages(), reference, skinned,
                                   elevation, pixels);
            ++s.pending;
        }
        s.advance(image, frame);
        if (!image.linked && image.final && !image.cache.empty())
            if (const auto path = Thumbnails::stored_path(identity); !path.empty())
            {
                image.linked = true;
                std::error_code ec;
                fs::copy_file(image.cache, path, fs::copy_options::overwrite_existing, ec);
            }
        if (!image.error.empty())
            return {nullptr, false, image.error};
        return {image.output.view.Get(),
                !image.output.view,
                {},
                image.output.view &&
                    (image.skinned ? image.final && !image.pose_dirty : !image.prepared && !image.job.valid()),
                image.pose,
                image.quality.empty() ? std::string("LOD 0; preparing geometry") : image.quality};
    }
    catch (const std::exception &e)
    {
        return {nullptr, false, e.what()};
    }
}
ID3D11ShaderResourceView *map_model_thumbnail_stored(ID3D11Device *device, const std::string &identity,
                                                     std::uint64_t frame)
{
    if (!device)
        return nullptr;
    try
    {
        if (!service || service->device.Get() != device)
            service = std::make_unique<Thumbnails>(device);
        auto &s = *service;
        s.begin_frame(frame);
        auto found = s.stored.find(identity);
        if (found == s.stored.end())
        {
            const auto path = Thumbnails::stored_path(identity);
            if (path.empty())
                return nullptr;
            std::error_code ec;
            if (!fs::is_regular_file(path, ec))
                return nullptr;
            found = s.stored.try_emplace(identity).first;
            found->second.job = std::async(std::launch::async, [path] { return decode_png(path, 0); });
        }
        auto &entry = found->second;
        entry.touched = frame;
        if (entry.job.valid() && entry.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
            s.upload(entry.image, entry.job.get());
        return entry.image.output.view.Get();
    }
    catch (const std::exception &)
    {
        return nullptr; // unreadable copy: the caller renders from the model
    }
}
ModelThumbnailResult map_scene_thumbnail(ID3D11Device *device, const std::string &identity,
                                         const std::function<ThumbnailSceneParts()> &resolve,
                                         const ThumbnailSceneView &view, std::uint64_t revision, std::uint64_t frame,
                                         const ThumbnailSceneLook *look)
{
    if (!device || identity.empty() || !resolve)
        return {nullptr, false, "Scene or hardware device unavailable"};
    try
    {
        if (!service || service->device.Get() != device)
            service = std::make_unique<Thumbnails>(device);
        auto &s = *service;
        s.begin_frame(frame);
        s.catalog(revision);
        auto &scene = s.scenes[look ? identity + "\nlook" : identity];
        scene.touched = frame;
        auto &image = scene.image;
        if (look)
        {
            // Live view: never cached, its own raster size, re-rendered from the kept geometry on every turn.
            scene.disk_read = true;
            image.live = true;
            const unsigned size = std::clamp(look->pixels ? look->pixels : side, 1u,
                                             unsigned(D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION) / supersample);
            if (image.size != size)
            {
                image.size = size;
                s.retire(image); // the old view may still be in this frame's draw list
                image.output = Output{};
                image.pose_dirty = true;
            }
            if (image.look_yaw != look->yaw || image.look_pitch != look->pitch)
            {
                image.look_yaw = look->yaw;
                image.look_pitch = look->pitch;
                image.pose_dirty = true;
            }
        }
        // The cached render first (read off the UI thread): a cached scene never resolves or decodes a model.
        if (!scene.disk_read)
        {
            if (!scene.disk.valid())
            {
                scene.path = Thumbnails::scene_path(identity);
                if (scene.path.empty())
                    scene.disk_read = true;
                else
                    scene.disk = std::async(std::launch::async, [path = scene.path] {
                        std::error_code ec;
                        if (!fs::is_regular_file(path, ec))
                            return Bytes{};
                        try
                        {
                            return decode_png(path, side);
                        }
                        catch (const std::exception &)
                        {
                            fs::remove(path, ec);
                            return Bytes{};
                        }
                    });
            }
            if (scene.disk.valid() && scene.disk.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
            {
                auto bytes = scene.disk.get();
                scene.disk_read = true;
                if (!bytes.empty())
                {
                    Prepared cached;
                    cached.cached = std::move(bytes);
                    cached.cache = scene.path;
                    image.prepared = std::make_shared<Prepared>(std::move(cached));
                    image.started = true;
                    image.pose = "disk cache";
                }
            }
            if (!scene.disk_read)
                return {nullptr, true, {}};
        }
        if (!image.started && image.error.empty())
        {
            auto parts = resolve();
            if (!parts.waiting)
            {
                if (parts.parts.empty())
                    image.error = parts.blocker.empty() ? "Scene has no drawable models" : parts.blocker;
                else if (s.running() < s.workers())
                {
                    image.started = true;
                    image.job = std::async(std::launch::async, prepare_scene, std::move(parts.parts), view,
                                           parts.complete ? scene.path : fs::path{});
                    ++s.pending;
                }
            }
        }
        s.advance(image, frame);
        if (!image.error.empty())
            return {nullptr, false, image.error};
        return {image.output.view.Get(), !image.output.view, {},
                image.output.view && !image.prepared && !image.job.valid(), image.pose, image.quality};
    }
    catch (const std::exception &e)
    {
        return {nullptr, false, e.what()};
    }
}
void clear_map_model_thumbnails()
{
    service.reset();
}
void test_map_model_thumbnails(ID3D11Device *device)
{
    auto need = [](bool ok, const char *why) {
        if (!ok)
            throw Error(why);
    };
    clear_map_model_thumbnails();
    std::uint64_t frame = 0;
    auto settle = [&](const std::shared_ptr<ModelPreview> &model, std::uint64_t revision) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        for (;;)
        {
            auto r = map_model_thumbnail(device, model, revision, ++frame);
            if (r.image || !r.blocker.empty())
                return r;
            need(r.deferred, "Pending thumbnail was not reported as deferred");
            need(std::chrono::steady_clock::now() < deadline, "Thumbnail preparation did not finish");
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    };
    auto model = std::make_shared<ModelPreview>();
    for (auto p : {PreviewVec3{-1, 0, -1}, PreviewVec3{1, 0, -1}, PreviewVec3{0, 0, 1}})
    {
        PreviewVertex v;
        v.position = p;
        v.normal = {0, -1, 0};
        model->vertices.push_back(v);
    }
    model->indices = {0, 1, 2};
    auto result = settle(model, 1);
    need(result.image && result.blocker.empty(), "Hardware model thumbnail did not render");
    ComPtr<ID3D11Resource> resource;
    result.image->GetResource(&resource);
    ComPtr<ID3D11Texture2D> texture;
    require(resource.As(&texture), "Thumbnail test texture type");
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    // The raster is supersample x the displayed edge; the image view shows the box-filtered mip 1 at that edge.
    need(desc.Width == side * supersample && desc.Height == side * supersample && desc.MipLevels == 2,
         "Thumbnail output dimensions changed");
    D3D11_SHADER_RESOURCE_VIEW_DESC shown{};
    result.image->GetDesc(&shown);
    need(shown.Texture2D.MostDetailedMip == 1 && shown.Texture2D.MipLevels == 1,
         "Thumbnail view is not the displayed-size mip");
    need(result.quality.find("LOD 0") == 0 && result.quality.find("waiting") == std::string::npos,
         "Thumbnail quality record missing or incomplete");
    desc.Width = desc.Height = side;
    desc.MipLevels = 1;
    desc.MiscFlags = 0;
    desc.BindFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    require(device->CreateTexture2D(&desc, nullptr, &staging), "Thumbnail staging failed");
    ComPtr<ID3D11DeviceContext> context;
    device->GetImmediateContext(&context);
    context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, texture.Get(), D3D11CalcSubresource(1, 0, 2), nullptr);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    require(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped), "Thumbnail readback failed");
    const auto *bytes = static_cast<const std::uint8_t *>(mapped.pData);
    const std::array<std::uint8_t, 3> bg{bytes[0], bytes[1], bytes[2]};
    std::size_t changed = 0;
    for (unsigned y = 0; y < side; ++y)
        for (unsigned x = 0; x < side; ++x)
        {
            const auto *p = bytes + y * mapped.RowPitch + x * 4;
            changed += p[0] != bg[0] || p[1] != bg[1] || p[2] != bg[2];
            need(p[3] == 255, "Thumbnail alpha is not opaque");
        }
    context->Unmap(staging.Get(), 0);
    need(changed > side * side / 8 && changed < side * side,
         "Thumbnail failed real GPU silhouette coverage or tight framing");
    need(map_model_thumbnail(device, model, 1, frame).image == result.image,
         "Thumbnail cached image changed within frame");
    {
        // A displayed edge is its own image at exactly that edge.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        ModelThumbnailResult sized;
        while (!(sized = map_model_thumbnail(device, model, 1, ++frame, ModelThumbnailPose::reference, {}, {}, 0, 97))
                    .image &&
               sized.blocker.empty() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        need(sized.image && sized.image != result.image, "Thumbnail at a displayed edge did not render");
        ComPtr<ID3D11Resource> sized_resource;
        sized.image->GetResource(&sized_resource);
        ComPtr<ID3D11Texture2D> sized_texture;
        require(sized_resource.As(&sized_texture), "Thumbnail test texture type");
        D3D11_TEXTURE2D_DESC sized_desc{};
        sized_texture->GetDesc(&sized_desc);
        need(sized_desc.Width == 97 * supersample, "Thumbnail ignored its displayed edge");
    }
    auto bad = std::make_shared<ModelPreview>(*model);
    bad->indices[0] = 99;
    auto rejected = settle(bad, 1);
    need(!rejected.image && !rejected.blocker.empty(), "Thumbnail admitted invalid model indices");
    need(map_model_thumbnail(device, bad, 1, ++frame).blocker == rejected.blocker,
         "Thumbnail retried known failed geometry");
    bad = std::make_shared<ModelPreview>(*model);
    bad->vertices[0].position[0] = NAN;
    need(!settle(bad, 1).image, "Thumbnail admitted NaN geometry");
    auto only_lod = std::make_shared<ModelPreview>(*model);
    PreviewSubmesh mesh;
    mesh.index_count = 3;
    mesh.lod = 1;
    only_lod->submeshes.push_back(mesh);
    need(!settle(only_lod, 1).image, "Thumbnail included non-default LOD");
    need(settle(model, 2).image != nullptr, "Thumbnail catalog invalidation failed");
    clear_map_model_thumbnails();
}
}
