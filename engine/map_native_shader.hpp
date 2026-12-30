#pragma once
// Native game-shader preview: runs a material's original Apex pixel shader (from its RPAK shader set)
// in the map editor. The editor supplies geometry through a generated vertex (+geometry) stage whose
// output signature matches the game pixel shader's input signature exactly, and supplies the engine
// constant buffers / resources / samplers the game renderer would normally bind.
#include "engine/model_material.hpp"
#include <wrl/client.h>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace rsr::map
{

struct ApexLightProbeSet;

// Retail cascaded sun shadows for game shaders (CBufCommonPerCamera c_csm + CSMDepthAtlasTexture).
// atlas: R32_FLOAT depth atlas sampled with the engine comparison sampler (lit where receiver depth <=
// stored depth). csm: the 288-byte CSMConstants_t exactly as the game PS reads it (shadowRelConst at
// [0..2], enableShadows bits at [3], ..., shadowRelToZStatic at [68..71]); shadowRel = const +
// p.x*ForX + p.y*ForY + p.z*ForZ with p = camera-relative world position. Null atlas = no CSM
// (enableShadows 0). Produced by MapSunCascades (map_viewport_shadow.hpp); any producer may fill it.
// The engine light game shaders get when no map light applies (map editor fallback, material previews and
// thumbnails, scene views): linear sun radiance and sky ambient per channel, sun towards +Z tilted to x .4, y .3.
inline constexpr float kNativeDefaultSun = 3.f, kNativeDefaultSky = .5f;
inline constexpr float kNativeDefaultToSun[3]{.4f, .3f, .866f};
struct NativeSunShadows
{
    ID3D11ShaderResourceView *atlas = nullptr;
    float csm[72]{};
};

// Per-frame engine state, all in the editor's world space (Z up, Source units).
struct NativeFrame
{
    float camera_origin[3]{};        // world eye position (c_cameraOrigin)
    float sun_direction[3]{0, 0, 1}; // unit vector pointing from the surface TOWARDS the sun
    float sun_color[3]{};            // linear radiance multiplier (already includes brightness/exposure)
    float sky_color[3]{};            // linear sky/ambient colour
    float render_target_size[2]{1, 1};
    // Camera projection planes. RUT projects finite reverse-Z (device d = A + B/z with
    // A=-n/(f-n), B=n*f/(f-n)); the game linearizes depth as c_zNear/(d-c_viewportMinMaxZ.x),
    // so c_zNear=B and c_viewportMinMaxZ.x=A reproduce view z exactly. z_far<=z_near keeps the
    // legacy infinite form (c_zNear=z_near, minZ=0).
    float z_near = 4;
    float z_far = 0;
    // Exponential height fog (c_fogParams k0..k4, see map_import_lighting.hpp); zero = no fog.
    float fog[5][4]{};
    // Opaque scene depth (R32_FLOAT, render-target size, single sample) for depthBuffer (t73),
    // or null for a constant "far" placeholder. Never the depth target currently bound.
    ID3D11ShaderResourceView *depth_buffer = nullptr;
    float time = 0;                  // seconds (c_gameTime; c_gameTimeLastFrame is the previous distinct value)
    bool vertex_displacement = true; // run material VS displacement (NativeShaderInfo::displacement); false = rest pose
    // Imported sky lightmap atlas images (lump 0x62 image 0 / image 1), or null. When both are null
    // the world PS gets the same non-directional sky ambient as props (CBufModelInstance).
    ID3D11ShaderResourceView *lightmap0 = nullptr;
    ID3D11ShaderResourceView *lightmap1 = nullptr;
    unsigned lightmap_width = 0, lightmap_height = 0; // texel size of the atlas the lightmap UVs index
    // Editor HDR reflection capture (TextureCube SRV, any mip count), or null. Bound as cube 0 of
    // IndirectSpecularTextureCubeArray (t40); null selects a synthesized sky/ground/sun cube. Must
    // not be the cube currently being rendered into.
    ID3D11ShaderResourceView *environment_cube = nullptr;
    std::shared_ptr<const ApexLightProbeSet> lighting;
    NativeSunShadows sun_shadows; // real CSM, or none (see NativeSunShadows)
    // Directional part of the props' ambient, per colour channel: ambient(normal) = sky_color + dot(normal, gradient).
    // Zero is an even ambient. The preview studio sets it from its light rig (preview_studio_cube.hpp).
    float ambient_gradient[3][3]{};
};

// ---- Half A (modules/ReBuild/map_native_vs.cpp): generated vertex/geometry stages -------------------------
// Builds, compiles (vs_5_0/gs_5_0) and caches, per NativeShaderInfo::key, a VS that consumes the
// editor's own vertex input (struct In / InstIn of the editor viewport shader, entry points vs and
// vsinstanced, which return the editor struct Out) and a GS that emits exactly the game PS input
// signature (same semantic/index/register/mask/component type, verified by reflection).
class NativeVertexStages
{
  public:
    NativeVertexStages(ID3D11Device *device, std::string_view editor_shader_source);
    ~NativeVertexStages();
    // Updates the VS-side constant buffer (register b12) with camera origin and lightmap size.
    void update(ID3D11DeviceContext *context, const NativeFrame &frame);
    // Binds VS (+GS) for this signature; instanced selects the InstIn variant. False if the
    // signature cannot be matched/compiled (failure is cached; reason in last_error()) or if its
    // stages are still compiling on the worker pool (pending()==true; draw with the editor path
    // this frame and retry next frame). vertex_tangents selects the VS-only variant (no GS): the
    // caller's input layout must then carry a TANGENT0 element and a NativeTangent stream
    // (see native_vertex_tangents) bound at kNativeTangentSlot for every mesh drawn with it.
    bool bind(ID3D11DeviceContext *context, const NativeShaderInfo &info, bool instanced, bool vertex_tangents = false);
    // Starts compiling every stage this signature can need (both VS layouts, GS, displacement
    // variants) on the worker pool without binding anything. Render-thread only, like bind.
    // instanced: 1 = only the instanced variants, 0 = only per-vertex, -1 = both.
    void prepare(const NativeShaderInfo &info, bool vertex_tangents = false, int instanced = -1);
    // True while any stage compile is queued or running (headless capture can keep rendering).
    bool pending() const;
    const std::string &last_error() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Per-vertex tangent stream for the VS-only native path. Vertex-buffer slot kNativeTangentSlot,
// DXGI_FORMAT_R16G16B16A16_SNORM, semantic TANGENT0, per-vertex. xyz = direction of dP/du in the
// vertex's own (object) space, w = +-32767 for the sign of dot(cross(N,dP/du),dP/dv), w = 0 when
// the UV frame is degenerate (the VS then builds the same fallback frame as the GS).
// Adding this element to the editor's input layouts is harmless for the editor VS (it ignores it).
constexpr unsigned kNativeTangentSlot = 2;
struct NativeTangent
{
    std::int16_t x = 0, y = 0, z = 0, w = 0;
};
// Prop (instanced) variant of the same stream: the tangent frame followed by the model's second
// UV set (VG uv2, R32G32_FLOAT TEXCOORD1 at byte 8 of the instanced layout). Retail model VSs
// forward that set to the PS as TEXCOORD1 (e.g. distortion UVs of storm/cloud shaders).
struct NativePropTangent
{
    NativeTangent frame;
    float uv2[2]{};
};
// vertices: editor map vertex records (float position at [0..2], normal at [7..9], uv at [10..11])
// with stride_floats floats per vertex. Without indices the data is a triangle list and every
// vertex gets its own face's frame, identical to the GS. With indices, face frames are accumulated
// per shared vertex (mirrored seams that cancel fall back). Runs in parallel over large inputs.
std::vector<NativeTangent> native_vertex_tangents(const float *vertices, std::size_t stride_floats,
                                                  std::size_t vertex_count, const std::uint32_t *indices = nullptr,
                                                  std::size_t index_count = 0);

// ---- Half B (modules/ReBuild/map_native_engine.cpp): engine-owned PS bindings ------------------------------
// Fills every engine constant buffer a game PS declares (CBufCommonPerCamera, CBufModelInstance,
// CBufUberDynamic, ...) by reflected variable name/offset from NativeShaderInfo::buffers, and binds
// engine resources (lightmaps, real-time light ID maps, cube arrays, shadow atlases, cloud mask,
// structured light lists, ...) and samplers by reflected name/type/dimension/slot. Unknown
// bindings get safe neutral defaults so the shader never reads garbage or NaN-producing zeros.
// A set of pixel-shader slots (D3D11 SRV / constant buffer / sampler slot spaces).
struct NativePsSlots
{
    std::bitset<128> srv;
    std::bitset<16> cb;
    std::bitset<16> sampler;
    NativePsSlots &operator|=(const NativePsSlots &o)
    {
        srv |= o.srv;
        cb |= o.cb;
        sampler |= o.sampler;
        return *this;
    }
};

class NativeEngineState
{
  public:
    explicit NativeEngineState(ID3D11Device *device);
    ~NativeEngineState();
    // Once per frame before drawing; also performs invalidate().
    void update(ID3D11DeviceContext *context, const NativeFrame &frame);
    // Binds all engine PS constant buffers/resources/samplers listed in info. Does not touch the
    // material textures or CBufUberStatic (ModelMaterialBinding::bind_native owns those). The
    // binding plan is cached per NativeShaderInfo address and calls are batched per contiguous
    // slot run; slots this object already set to the same value are skipped until invalidate().
    void bind(ID3D11DeviceContext *context, const NativeShaderInfo &info);
    // Forgets which engine bindings are already set. Call it after anything other than
    // ModelMaterialBinding::bind_native writes PS SRV / constant buffer / sampler slots (the
    // editor's own PS state, bind_map/bind_map_layer, render-target changes that unbind an SRV).
    void invalidate();
    // Forgets one PS constant-buffer slot only, e.g. after the caller bound a per-instance
    // CBufModelInstance window with PSSetConstantBuffers1; the next bind() restores the global one.
    void forget_constant_buffer(unsigned slot);
    // While external, bind() leaves this PS constant-buffer slot to the caller (e.g. per-instance
    // CBufModelInstance windows); turning it on or off forgets the slot.
    void set_external_constant_buffer(unsigned slot, bool external);
    // Rebinds only info's own buffer at this PS constant-buffer slot if it is not known to be bound.
    void restore_constant_buffer(ID3D11DeviceContext *context, const NativeShaderInfo &info, unsigned slot);
    // Forgets exactly these PS slots (the caller overwrote them); every other slot this object
    // already set stays known, so the next bind() rewrites only these.
    void forget_ps_slots(const NativePsSlots &slots);
    // Replaces NativeFrame::depth_buffer mid-frame (e.g. after the opaque-depth copy); null
    // restores the placeholder. The next bind() rebinds depthBuffer.
    void set_depth_buffer(ID3D11ShaderResourceView *view);
    // Replaces NativeFrame::sun_shadows mid-frame (after the cascades were rendered): re-uploads the
    // engine constant buffers holding c_csm and rebinds CSMDepthAtlasTexture on the next bind().
    void set_sun_shadows(ID3D11DeviceContext *context, const NativeSunShadows &shadows);
    // Mip LOD bias for material textures sampled through the engine wrap sampler (0 = none), e.g. -0.5 under temporal
    // AA.
    void set_texture_lod_bias(ID3D11Device *device, float bias);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
