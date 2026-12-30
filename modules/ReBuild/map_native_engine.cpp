#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/map_native_shader.hpp"
#include "modules/ReBuild/map_apex_lightprobes.hpp"
#include "foundation/map_apex_worldlights.hpp"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace rsr::map
{
namespace
{
using Microsoft::WRL::ComPtr;
using View = ComPtr<ID3D11ShaderResourceView>;
using Color = std::array<float, 4>;
constexpr Color white{1, 1, 1, 1}, black{0, 0, 0, 1};
// 0x80 UNORM: the neutral the material code uses (model_material.cpp 0xffff8080 / 0xff808080).
constexpr float grey = 128.f / 255.f;
constexpr unsigned srv_slots = D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT;
constexpr unsigned cb_slots = D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT;
constexpr unsigned sampler_slots = D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT;
constexpr unsigned cube_samples_count = 64;

float sane(float v) noexcept
{
    return std::isfinite(v) ? v : 0.f;
}
float luminance(const float *c) noexcept
{
    return .2126f * c[0] + .7152f * c[1] + .0722f * c[2];
}

// Positive values only (radiance); negatives/NaN give 0, denormal halves flush to 0.
std::uint16_t to_half(float value) noexcept
{
    if (!(value > 0))
        return 0;
    if (value >= 65504.f)
        return 0x7bffu;
    std::uint32_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    if (bits < 0x38800000u)
        return 0;
    return static_cast<std::uint16_t>((bits - 0x38000000u + 0x1000u) >> 13);
}

// ---- Engine constant buffers ------------------------------------------------------------------
enum class Role : std::uint8_t
{
    camera_origin,
    sun_direction,
    sun_color,
    sky_color,
    game_time,
    game_time_last_frame,
    render_target_size,
    rcp_render_target_size,
    z_near,
    viewport_min_max_z,
    unit2,
    one,
    max_lighting,
    min_shadow_variance,
    identity,
    object_to_camera_relative,
    diffuse_modulation,
    ambient_sh,
    packed_sun_data,
    sky_dir_sun_vis,
    fog0,
    fog1,
    fog2,
    fog3,
    fog4,
    csm,
    none
};

Role role_of(std::string_view n) noexcept
{
    if (n == "c_csm.shadowRelConst")
        return Role::csm; // whole CSMConstants_t (288 bytes), layout verified in constants_for
    if (n == "c_cameraOrigin" || n == "c_cameraOriginPrevFrame")
        return Role::camera_origin;
    if (n == "c_sunDir")
        return Role::sun_direction;
    if (n == "c_sunColor")
        return Role::sun_color;
    if (n == "c_skyColor")
        return Role::sky_color;
    if (n == "c_gameTime")
        return Role::game_time;
    if (n == "c_gameTimeLastFrame")
        return Role::game_time_last_frame;
    if (n == "c_renderTargetSize")
        return Role::render_target_size;
    if (n == "c_rcpRenderTargetSize")
        return Role::rcp_render_target_size;
    if (n == "c_zNear")
        return Role::z_near;
    if (n == "c_viewportMinMaxZ")
        return Role::viewport_min_max_z;
    if (n == "c_viewportScale" || n == "c_rcpViewportScale" || n == "c_framebufferViewportScale" ||
        n == "c_rcpFramebufferViewportScale")
        return Role::unit2;
    // c_envMapLightScale (cb2[17].x) is a plain multiplier on the indirect specular sum in every
    // permutation (183x "mad r,r,cb2[17].xxxx,r", 25x "mul"; asm6/10101769237052759022:971).
    if (n == "c_envMapLightScale" || n == "c_cameraLenY" || n == "c_cameraRcpLenY" || n == "c_vsmScale" ||
        n == "c_rcpCloakAberrationScale")
        return Role::one;
    if (n == "c_maxLightingValue")
        return Role::max_lighting;
    if (n.starts_with("c_fogParams.k") && n.size() == 14 && n[13] >= '0' && n[13] <= '4')
        return Role(unsigned(Role::fog0) + unsigned(n[13] - '0'));
    if (n == "c_minShadowVariance")
        return Role::min_shadow_variance;
    if (n == "c_cameraRelativeToClip" || n == "c_cameraRelativeToClipPrevFrame")
        return Role::identity;
    if (n == "c_modelInst.objectToCameraRelative" || n == "c_modelInst.objectToCameraRelativePrevFrame")
        return Role::object_to_camera_relative;
    if (n == "c_modelInst.diffuseModulation")
        return Role::diffuse_modulation;
    if (n == "c_modelInst.lighting.ambientSH")
        return Role::ambient_sh;
    if (n == "c_modelInst.lighting.packedSunData")
        return Role::packed_sun_data;
    // Older FXC blobs declare float4 skyDirSunVis at the same offset (176):
    // xyz = skyDir, w = sun visibility.
    if (n == "c_modelInst.lighting.skyDirSunVis")
        return Role::sky_dir_sun_vis;
    return Role::none;
}

struct Field
{
    Role role;
    unsigned offset, columns, elements;
};

// asm7/15526500880821791473:554,1045-46,1074-90. Zero c_csm.enableShadows
// skips CSM, zero c_separateIndirectDiffuse keeps indirect in RT0, and zero
// c_fogParams.k0 gives (1-exp2(-opticalDepth))*k0.w = 0. The shader clamps
// both fog divisors to 1e-5 (1055-62). Zero cloud transforms sample the
// white mask at (0,0). Light IDs mark every slot empty (see light_map);
// local light lists and c_desaturate stay zero.
// Zero c_modelInst.foliageIDcubemapID selects cube 0 (asm6/10232316306152491564:437).
void fill(std::vector<unsigned char> &bytes, const std::vector<Field> &fields, const NativeFrame &f,
          float previous_time) noexcept
{
    std::fill(bytes.begin(), bytes.end(), std::uint8_t{});
    const float w = std::max(1.f, f.render_target_size[0]), h = std::max(1.f, f.render_target_size[1]);
    for (const auto &v : fields)
    {
        auto put = [&](float x, float y = 0, float z = 0, float a = 0, unsigned row = 0) {
            const float values[]{x, y, z, a};
            const size_t offset = size_t(v.offset) + 16ull * row;
            const size_t count = sizeof(float) * std::min(v.columns, 4u);
            if (offset <= bytes.size() && count <= bytes.size() - offset)
                std::memcpy(bytes.data() + offset, values, count);
        };
        auto rgb = [&](const float *p) {
            put(p[0], p[1], p[2]);
        };
        switch (v.role)
        {
        case Role::camera_origin:
            rgb(f.camera_origin);
            break;
        // asm7:673 uses saturate(dot(N,cb2[18].xyz)), so L points towards the sun.
        case Role::sun_direction:
            rgb(f.sun_direction);
            break;
        case Role::sun_color:
            rgb(f.sun_color);
            break;
        case Role::sky_color:
            rgb(f.sky_color);
            break;
        case Role::game_time:
            put(f.time);
            break;
        case Role::game_time_last_frame:
            put(previous_time);
            break;
        case Role::render_target_size:
            put(w, h);
            break;
        case Role::rcp_render_target_size:
            put(1 / w, 1 / h);
            break;
        // asm6/486764948595626125:424-437: viewZ = c_zNear/(depth - c_viewportMinMaxZ.x).
        case Role::z_near:
            if (f.z_far > f.z_near && f.z_near > 0)
                put(f.z_near * f.z_far / (f.z_far - f.z_near));
            else
                put(std::max(.001f, f.z_near));
            break;
        case Role::viewport_min_max_z:
            if (f.z_far > f.z_near && f.z_near > 0)
                put(-f.z_near / (f.z_far - f.z_near), 1);
            else
                put(0, 1);
            break;
        // asm6/486764948595626125:1078-1120 (exponential height fog applied inside the PS).
        case Role::fog0:
        case Role::fog1:
        case Role::fog2:
        case Role::fog3:
        case Role::fog4: {
            const auto *k = f.fog[unsigned(v.role) - unsigned(Role::fog0)];
            put(sane(k[0]), sane(k[1]), sane(k[2]), sane(k[3]));
            break;
        }
        case Role::unit2:
            put(1, 1);
            break;
        case Role::one:
            put(1);
            break;
        case Role::max_lighting:
            put(65504.f);
            break; // color * limit / max(peak,limit)
        case Role::min_shadow_variance:
            put(.00001f);
            break;
        case Role::identity:
            put(1);
            put(0, 1, 0, 0, 1);
            put(0, 0, 1, 0, 2);
            put(0, 0, 0, 1, 3);
            break;
        // asm6/10717895888980078525:370-376 scales detail UV by the
        // first row's length. Editor positions are already in world space.
        case Role::object_to_camera_relative:
            put(1, 0, 0, -f.camera_origin[0]);
            put(0, 1, 0, -f.camera_origin[1], 1);
            put(0, 0, 1, -f.camera_origin[2], 2);
            break;
        case Role::diffuse_modulation:
            put(1, 1, 1, 1);
            break;
        // asm6/10232316306152491564:450-474 evaluates dot(N,SH.xyz)+SH.w
        // per channel. Zero skyDir suppresses a second directional sky term.
        // Lines 457,524-526 read int packedSunData as float visibility (1.0f
        // bits, not integer 1). Zero packedLightData.x/w exits both light
        // loops before loading any lights (734-737,948-950).
        case Role::ambient_sh:
            for (unsigned i = 0; i < std::min(3u, v.elements); ++i)
                put(f.ambient_gradient[i][0], f.ambient_gradient[i][1], f.ambient_gradient[i][2], f.sky_color[i], i);
            break;
        case Role::packed_sun_data:
            put(1);
            break;
        case Role::sky_dir_sun_vis:
            put(0, 0, 0, 1);
            break;
        // Real cascades (NativeFrame::sun_shadows): the producer's CSMConstants_t verbatim; without
        // an atlas the block stays zero (enableShadows 0 skips the CSM branch).
        case Role::csm:
            if (f.sun_shadows.atlas && size_t(v.offset) + sizeof f.sun_shadows.csm <= bytes.size())
                std::memcpy(bytes.data() + v.offset, f.sun_shadows.csm, sizeof f.sun_shadows.csm);
            break;
        case Role::none:
            break;
        }
    }
}

bool same_layout(const std::vector<NativeShaderVariable> &a, const std::vector<NativeShaderVariable> &b)
{
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const auto &x, const auto &y) {
        return x.name == y.name && x.offset == y.offset && x.columns == y.columns && x.rows == y.rows &&
               x.elements == y.elements && x.type == y.type;
    });
}

// One buffer per distinct (name, size, layout): permutations can share a name and size but move
// individual members, and sharing a buffer between them would re-upload on every switch.
struct Constants
{
    std::string name;
    unsigned size = 0;
    std::vector<NativeShaderVariable> layout;
    std::vector<Field> fields;
    std::vector<unsigned char> bytes, scratch;
    ComPtr<ID3D11Buffer> buffer;
    bool uploaded = false;

    void upload(ID3D11DeviceContext *ctx, const NativeFrame &frame, float previous_time)
    {
        if (!ctx || !buffer)
            return;
        fill(scratch, fields, frame, previous_time);
        if (uploaded && scratch == bytes)
            return;
        bytes.swap(scratch);
        ctx->UpdateSubresource(buffer.Get(), 0, nullptr, bytes.data(), 0, 0);
        uploaded = true;
    }
};

// ---- Placeholder resources --------------------------------------------------------------------
DXGI_FORMAT scalar_format(unsigned type)
{
    if (type == D3D_RETURN_TYPE_UINT)
        return DXGI_FORMAT_R32_UINT;
    if (type == D3D_RETURN_TYPE_SINT)
        return DXGI_FORMAT_R32_SINT;
    return DXGI_FORMAT_R32_FLOAT;
}

bool valid_stride(unsigned stride)
{
    return stride && stride <= D3D11_REQ_MULTI_ELEMENT_STRUCTURE_SIZE_IN_BYTES && stride % 4 == 0;
}

View zero_buffer(ID3D11Device *device, unsigned type, unsigned stride, DXGI_FORMAT format)
{
    const bool structured = type == D3D_SIT_STRUCTURED, raw = type == D3D_SIT_BYTEADDRESS;
    std::array<unsigned, D3D11_REQ_MULTI_ELEMENT_STRUCTURE_SIZE_IN_BYTES / 4> zeros{};
    D3D11_BUFFER_DESC d{};
    d.ByteWidth = structured ? stride : 4;
    d.Usage = D3D11_USAGE_IMMUTABLE;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SHADER_RESOURCE_VIEW_DESC s{};
    s.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    s.Buffer.NumElements = 1;
    if (structured)
    {
        d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        d.StructureByteStride = d.ByteWidth;
    }
    else if (raw)
    {
        d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        s.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
        s.Format = DXGI_FORMAT_R32_TYPELESS;
        s.BufferEx.NumElements = 1;
        s.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
    }
    else
        s.Format = format;
    D3D11_SUBRESOURCE_DATA data{zeros.data(), 0, 0};
    ComPtr<ID3D11Buffer> buffer;
    View view;
    if (SUCCEEDED(device->CreateBuffer(&d, &data, &buffer)))
        device->CreateShaderResourceView(buffer.Get(), &s, &view);
    return view;
}

// Clear on the GPU so atlas-sized placeholders never require a CPU staging image.
View solid(ID3D11Device *device, ID3D11DeviceContext *ctx, unsigned dimension, DXGI_FORMAT format, const Color &color,
           unsigned width = 1, unsigned height = 1, unsigned samples = 1,
           ComPtr<ID3D11RenderTargetView> *keep_target = nullptr)
{
    constexpr UINT flags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Resource> resource;
    D3D11_SHADER_RESOURCE_VIEW_DESC s{};
    s.Format = format;
    s.ViewDimension = static_cast<D3D11_SRV_DIMENSION>(dimension);
    switch (dimension)
    {
    case D3D_SRV_DIMENSION_TEXTURE1D:
    case D3D_SRV_DIMENSION_TEXTURE1DARRAY: {
        D3D11_TEXTURE1D_DESC d{};
        d.Width = d.MipLevels = d.ArraySize = 1;
        d.Format = format;
        d.BindFlags = flags;
        ComPtr<ID3D11Texture1D> texture;
        if (FAILED(device->CreateTexture1D(&d, nullptr, &texture)))
            return {};
        resource = texture;
        if (dimension == D3D_SRV_DIMENSION_TEXTURE1DARRAY)
            s.Texture1DArray = {0, 1, 0, 1};
        else
            s.Texture1D = {0, 1};
        break;
    }
    case D3D_SRV_DIMENSION_TEXTURE3D: {
        D3D11_TEXTURE3D_DESC d{};
        d.Width = d.Height = d.Depth = d.MipLevels = 1;
        d.Format = format;
        d.BindFlags = flags;
        ComPtr<ID3D11Texture3D> texture;
        if (FAILED(device->CreateTexture3D(&d, nullptr, &texture)))
            return {};
        resource = texture;
        s.Texture3D = {0, 1};
        break;
    }
    default: {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = width;
        d.Height = height;
        d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
        d.Format = format;
        d.BindFlags = flags;
        if (dimension == D3D_SRV_DIMENSION_TEXTURECUBE || dimension == D3D_SRV_DIMENSION_TEXTURECUBEARRAY)
        {
            d.ArraySize = 6;
            d.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
            if (dimension == D3D_SRV_DIMENSION_TEXTURECUBEARRAY)
                s.TextureCubeArray = {0, 1, 0, 1};
            else
                s.TextureCube = {0, 1};
        }
        else if (dimension == D3D_SRV_DIMENSION_TEXTURE2DMS || dimension == D3D_SRV_DIMENSION_TEXTURE2DMSARRAY)
        {
            d.SampleDesc.Count = samples >= 2 && samples <= 32 ? samples : 2;
            if (dimension == D3D_SRV_DIMENSION_TEXTURE2DMSARRAY)
                s.Texture2DMSArray = {0, 1};
        }
        else if (dimension == D3D_SRV_DIMENSION_TEXTURE2DARRAY)
            s.Texture2DArray = {0, 1, 0, 1};
        else
        {
            s.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            s.Texture2D = {0, 1};
        }
        ComPtr<ID3D11Texture2D> texture;
        if (FAILED(device->CreateTexture2D(&d, nullptr, &texture)))
            return {};
        resource = texture;
        break;
    }
    }
    ComPtr<ID3D11RenderTargetView> target;
    if (FAILED(device->CreateRenderTargetView(resource.Get(), nullptr, &target)))
        return {};
    ctx->ClearRenderTargetView(target.Get(), color.data());
    View view;
    device->CreateShaderResourceView(resource.Get(), &s, &view);
    if (keep_target && view)
        *keep_target = target;
    return view;
}

// Names the engine binds itself; they keep their established placeholders.
bool engine_texture(std::string_view n)
{
    return n == "CSMDepthAtlasTexture" || n == "staticShadowTexture" || n == "t_shadowMaps" || n == "cloudMaskTexture";
}

// Material-style Texture2D left unbound by the material (slot >= its texture count).
Color material_default(std::string_view name)
{
    std::string n(name);
    for (auto &c : n)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (n.find("normal") != n.npos)
        return {grey, grey, 1, 1};
    if (n.find("distortion") != n.npos || n.find("detail") != n.npos || n.find("layerblend") != n.npos)
        return {grey, grey, grey, 1};
    if (n.find("emissive") != n.npos)
        return black;
    return white;
}

// ---- Indirect specular -------------------------------------------------------------------------
// asm6/10101769237052759022 (world, lightmapped) and 10232316306152491564 (prop):
//   id     = CUBEMAP_ID (v6.x/v7.x, editor VS writes 0) or foliageIDcubemapID&0xffff (437)
//   local  = lum(irr)+sqrt(dot(d,d))*lum(c_skyColor)          (world 445-447; prop: lum(SH.w) 478-482)
//   weight = saturate(local*g_cubemapSamples[id].ambient)*saturate(1+1.3*dot(R,Ngeom)) (442-449)
//   spec   = t40.SampleLevel(s1,float4(R,id),clamp(mip(gloss,NdotV),0,8))*... *weight (450-467)
//   out   += spec*c_envMapLightScale                                                  (971)
// so ambient is the reciprocal of the luminance of the ambient the cube was captured under. The
// editor's ambient is c_skyColor, so 1/lum(sky) gives cube 0 weight 1 for open lightmapped surfaces
// and for props on the global record (SH.w = sky). Probe-lit props (per-instance CBufModelInstance)
// get saturate((|skyDir|*lum(sky)+lum(SH DC))/lum(sky)): 1 when open, lower when occluded.
float cube_ambient(const NativeFrame &f) noexcept
{
    const float sky[3]{std::max(0.f, sane(f.sky_color[0])), std::max(0.f, sane(f.sky_color[1])),
                       std::max(0.f, sane(f.sky_color[2]))};
    return 1.f / std::max(luminance(sky), 1e-4f);
}

using SkyInputs = std::array<float, 9>; // sky rgb, sun rgb, unit direction towards the sun

SkyInputs sky_inputs(const NativeFrame &f) noexcept
{
    SkyInputs v{};
    for (unsigned i = 0; i < 3; ++i)
    {
        v[i] = std::max(0.f, sane(f.sky_color[i]));
        v[3 + i] = std::max(0.f, sane(f.sun_color[i]));
        v[6 + i] = sane(f.sun_direction[i]);
    }
    const float length = std::sqrt(v[6] * v[6] + v[7] * v[7] + v[8] * v[8]);
    for (unsigned i = 6; i < 9; ++i)
        v[i] = length > 1e-6f && std::isfinite(length) ? v[i] / length : 0.f;
    return v;
}

bool sky_changed(const SkyInputs &a, const SkyInputs &b) noexcept
{
    for (unsigned i = 0; i < a.size(); ++i)
        if (std::abs(a[i] - b[i]) > .002f + .01f * std::max(std::abs(a[i]), std::abs(b[i])))
            return true;
    return false;
}

// World-space radiance (Z up): sky above a soft horizon, a sky+sun lit ground below, plus a soft
// aureole around the sun (direct sun specular stays analytic in the PS).
void sky_radiance(const SkyInputs &in, const float d[3], float *out) noexcept
{
    const float z = d[2];
    float blend = std::clamp((z + .04f) / .08f, 0.f, 1.f);
    blend = blend * blend * (3 - 2 * blend);
    const float c = std::max(0.f, d[0] * in[6] + d[1] * in[7] + d[2] * in[8]);
    const float c2 = c * c, c4 = c2 * c2, c8 = c4 * c4, c16 = c8 * c8, c32 = c16 * c16;
    const float lobe = (.5f * c32 + .04f * c4) * blend;
    const float sun_height = std::max(0.f, in[8]);
    for (unsigned i = 0; i < 3; ++i)
    {
        const float sky = in[i] * (1.1f - .2f * std::max(z, 0.f)); // hemisphere mean equals c_skyColor
        const float ground = .2f * (in[i] + in[3 + i] * sun_height);
        out[i] = ground + (sky - ground) * blend + in[3 + i] * lobe;
    }
}

// D3D cube face texel (s,t in [-1,1], t down) to direction.
void face_direction(unsigned face, float s, float t, float *d) noexcept
{
    switch (face)
    {
    case 0:
        d[0] = 1;
        d[1] = -t;
        d[2] = -s;
        break; // +X
    case 1:
        d[0] = -1;
        d[1] = -t;
        d[2] = s;
        break; // -X
    case 2:
        d[0] = s;
        d[1] = 1;
        d[2] = t;
        break; // +Y
    case 3:
        d[0] = s;
        d[1] = -1;
        d[2] = -t;
        break; // -Y
    case 4:
        d[0] = s;
        d[1] = -t;
        d[2] = 1;
        break; // +Z
    default:
        d[0] = -s;
        d[1] = -t;
        d[2] = -1;
        break; // -Z
    }
}

bool build_sky_cube(ID3D11Device *device, const SkyInputs &in, View &array, View &cube)
{
    // 64^2 with a full chain: the PS picks LOD 0-8 assuming a 256^2 prefiltered capture, so
    // the box-filtered mips here are roughly two levels blurrier, which a smooth sky tolerates.
    constexpr unsigned size = 64, levels = 7;
    std::vector<std::vector<std::uint16_t>> texels(6 * levels);
    std::array<D3D11_SUBRESOURCE_DATA, 6 * levels> data{};
    std::vector<float> level, next;
    for (unsigned face = 0; face < 6; ++face)
    {
        level.assign(size_t(size) * size * 3, 0.f);
        for (unsigned y = 0; y < size; ++y)
            for (unsigned x = 0; x < size; ++x)
            {
                float d[3];
                face_direction(face, (2 * x + 1.f) / size - 1, (2 * y + 1.f) / size - 1, d);
                const float rcp = 1 / std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                for (auto &value : d)
                    value *= rcp;
                sky_radiance(in, d, &level[(size_t(y) * size + x) * 3]);
            }
        unsigned n = size;
        for (unsigned mip = 0; mip < levels; ++mip)
        {
            auto &out = texels[face * levels + mip];
            out.resize(size_t(n) * n * 4);
            for (size_t i = 0; i < size_t(n) * n; ++i)
            {
                for (unsigned c = 0; c < 3; ++c)
                    out[i * 4 + c] = to_half(level[i * 3 + c]);
                out[i * 4 + 3] = to_half(1);
            }
            data[face * levels + mip] = {out.data(), n * 4u * unsigned(sizeof(std::uint16_t)), 0};
            if (n > 1)
            { // 2x2 box filter per face for the rough-reflection mips
                const unsigned half_n = n / 2;
                next.assign(size_t(half_n) * half_n * 3, 0.f);
                for (unsigned y = 0; y < half_n; ++y)
                    for (unsigned x = 0; x < half_n; ++x)
                        for (unsigned c = 0; c < 3; ++c)
                        {
                            auto at = [&](unsigned xx, unsigned yy) {
                                return level[(size_t(yy) * n + xx) * 3 + c];
                            };
                            next[(size_t(y) * half_n + x) * 3 + c] =
                                .25f * (at(2 * x, 2 * y) + at(2 * x + 1, 2 * y) + at(2 * x, 2 * y + 1) +
                                        at(2 * x + 1, 2 * y + 1));
                        }
                level.swap(next);
                n = half_n;
            }
        }
    }
    D3D11_TEXTURE2D_DESC d{};
    d.Width = d.Height = size;
    d.MipLevels = levels;
    d.ArraySize = 6;
    d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_IMMUTABLE;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    d.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
    ComPtr<ID3D11Texture2D> texture;
    if (FAILED(device->CreateTexture2D(&d, data.data(), &texture)))
        return false;
    D3D11_SHADER_RESOURCE_VIEW_DESC s{};
    s.Format = d.Format;
    s.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBEARRAY;
    s.TextureCubeArray = {0, levels, 0, 1};
    View made_array, made_cube;
    if (FAILED(device->CreateShaderResourceView(texture.Get(), &s, &made_array)))
        return false;
    s.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
    s.TextureCube = {0, levels};
    device->CreateShaderResourceView(texture.Get(), &s, &made_cube);
    array = made_array;
    cube = made_cube;
    return true;
}

// ---- Binding plans -----------------------------------------------------------------------------
enum class Source : std::uint8_t
{
    fixed,
    global_lights,
    lightmap0,
    lightmap1,
    light_ids,
    light_visibility,
    depth,
    cube_array,
    cube,
    cube_samples,
    csm_atlas
};

struct Run
{
    unsigned begin, end;
};

struct Plan
{
    // Guards against a destroyed NativeShaderInfo whose address was reused.
    const void *buffers_data = nullptr;
    const void *resources_data = nullptr;
    const void *samplers_data = nullptr;
    std::size_t buffer_count = 0, resource_count = 0, sampler_count = 0;
    std::vector<unsigned> buffer_slots, resource_slots, sampler_slots; // ascending, unique
    std::vector<ID3D11Buffer *> buffers;
    std::vector<std::pair<Source, ID3D11ShaderResourceView *>> resources;
    std::vector<ID3D11SamplerState *> samplers;
    std::vector<Run> buffer_runs, resource_runs, sampler_runs; // index ranges of contiguous slots
    // Slots bind_native may write for this shader: CBufUberStatic, and every SRV slot below the
    // first engine Texture2D slot that is not an engine slot (material Texture2D slots < count).
    std::vector<unsigned> material_buffers;
    // 1 for every SRV slot this plan binds itself; apply() keeps knowledge of only these slots
    // (bind_native may have written any other slot), one vectorised AND instead of a 128-slot walk.
    alignas(8) std::array<bool, srv_slots> engine_srv{};
    // plan.samplers with the wrap sampler replaced by the LOD-biased one, valid for bias_generation.
    std::vector<ID3D11SamplerState *> biased_samplers;
    unsigned bias_generation = 0;

    bool matches(const NativeShaderInfo &info) const noexcept
    {
        return buffers_data == info.buffers.data() && buffer_count == info.buffers.size() &&
               resources_data == info.resources.data() && resource_count == info.resources.size() &&
               samplers_data == info.samplers.data() && sampler_count == info.samplers.size();
    }
};

template <class T>
void arrange(std::vector<std::pair<unsigned, T>> &entries, std::vector<unsigned> &slots, std::vector<T> &values,
             std::vector<Run> &runs)
{
    std::stable_sort(entries.begin(), entries.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    entries.erase(
        std::unique(entries.begin(), entries.end(), [](const auto &a, const auto &b) { return a.first == b.first; }),
        entries.end());
    for (const auto &[slot, value] : entries)
    {
        slots.push_back(slot);
        values.push_back(value);
    }
    for (unsigned i = 0; i < unsigned(slots.size()); ++i)
    {
        if (runs.empty() || slots[i] != slots[i - 1] + 1)
            runs.push_back({i, i + 1});
        else
            runs.back().end = i + 1;
    }
}

// One PS*Set call per contiguous slot run, covering only its changed span.
template <class T, std::size_t N, class Set>
void apply_runs(std::array<T *, N> &bound, std::array<bool, N> &known, const std::vector<unsigned> &slots,
                const std::vector<T *> &values, const std::vector<Run> &runs, Set &&set)
{
    for (const auto &run : runs)
    {
        unsigned first = run.end, last = run.begin;
        for (unsigned i = run.begin; i < run.end; ++i)
        {
            if (known[slots[i]] && bound[slots[i]] == values[i])
                continue;
            if (first == run.end)
                first = i;
            last = i;
        }
        if (first == run.end)
            continue;
        set(slots[first], last - first + 1, values.data() + first);
        for (unsigned i = first; i <= last; ++i)
        {
            known[slots[i]] = true;
            bound[slots[i]] = values[i];
        }
    }
}
}

struct NativeEngineState::Impl
{
    ComPtr<ID3D11Device> device;
    NativeFrame frame;
    bool has_frame = false;
    float previous_time = 0;
    View lm0, lm1, ids, visibility, depth, global_lights;

    void refresh_lights(const NativeFrame &next)
    {
        if (frame.lighting == next.lighting)
            return;
        global_lights.Reset();
        if (!device || !next.lighting)
            return;
        const auto rows = worldlights::build(next.lighting->world_light_bytes);
        if (rows.empty())
            return;
        D3D11_BUFFER_DESC d{};
        d.StructureByteStride = sizeof(worldlights::HardwareLight);
        d.ByteWidth = worldlights::capacity * d.StructureByteStride;
        d.Usage = D3D11_USAGE_IMMUTABLE;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        D3D11_SUBRESOURCE_DATA data{rows.data(), 0, 0};
        ComPtr<ID3D11Buffer> buffer;
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        srv.Buffer.NumElements = worldlights::capacity;
        if (SUCCEEDED(device->CreateBuffer(&d, &data, &buffer)))
            device->CreateShaderResourceView(buffer.Get(), &srv, &global_lights);
    }
    View lm0_black, lm1_neutral, lm0_sky;
    ComPtr<ID3D11RenderTargetView> lm0_sky_target;
    Color lm0_sky_value{-1, -1, -1, -1};
    struct Environment
    {
        ComPtr<ID3D11Resource> resource;
        View array, cube;
    };
    Environment environment;
    View sky_array, sky_cube;
    SkyInputs sky_built{};
    bool sky_stale = true;
    ComPtr<ID3D11Buffer> samples_buffer;
    View samples;
    float samples_ambient = -1;
    std::vector<std::unique_ptr<Constants>> constants;
    std::map<std::tuple<unsigned, unsigned, unsigned, unsigned, DXGI_FORMAT, Color>, View> fallbacks;
    ComPtr<ID3D11SamplerState> shadow, linear, wrap;
    // Material wrap sampler with a texture LOD bias (temporal AA); substituted for wrap at apply() so cached plans stay
    // valid.
    ComPtr<ID3D11SamplerState> wrap_biased;
    float lod_bias = 0;
    std::vector<ID3D11SamplerState *> sampler_scratch;
    std::unordered_map<const NativeShaderInfo *, Plan> plans;
    const NativeShaderInfo *last_info = nullptr;
    Plan *last_plan = nullptr;
    unsigned bias_generation = 1; // bumped when wrap_biased is recreated
    std::vector<Run> split_scratch;
    std::uint32_t external_cb = 0; // PS CB slots the caller owns for now (see set_external_constant_buffer)
    std::vector<ID3D11ShaderResourceView *> views;
    std::array<ID3D11ShaderResourceView *, srv_slots> bound_srv{};
    std::array<ID3D11Buffer *, cb_slots> bound_cb{};
    std::array<ID3D11SamplerState *, sampler_slots> bound_sampler{};
    std::array<bool, srv_slots> known_srv{};
    std::array<bool, cb_slots> known_cb{};
    std::array<bool, sampler_slots> known_sampler{};

    explicit Impl(ID3D11Device *d) : device(d)
    {
        if (!d)
            return;
        D3D11_SAMPLER_DESC s{};
        s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        s.MaxLOD = D3D11_FLOAT32_MAX;
        s.MaxAnisotropy = 1;
        s.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
        s.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
        d->CreateSamplerState(&s, &shadow);
        s.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        s.ComparisonFunc = D3D11_COMPARISON_NEVER;
        d->CreateSamplerState(&s, &linear);
        s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        s.Filter = D3D11_FILTER_ANISOTROPIC;
        s.MaxAnisotropy = 16;
        d->CreateSamplerState(&s, &wrap);
    }

    void forget() noexcept
    {
        known_srv.fill(false);
        known_cb.fill(false);
        known_sampler.fill(false);
    }

    // Cached per underlying resource; a failed view creation is remembered (null views).
    void refresh_environment(ID3D11ShaderResourceView *view)
    {
        if (!view)
        {
            environment = Environment{};
            return;
        }
        ComPtr<ID3D11Resource> resource;
        view->GetResource(&resource);
        if (resource && resource.Get() == environment.resource.Get())
            return;
        environment = Environment{};
        environment.resource = resource;
        if (!resource)
            return;
        D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
        view->GetDesc(&desc);
        auto make = [&](D3D11_SRV_DIMENSION dimension, View &out) {
            if (desc.ViewDimension == dimension)
            {
                out = view;
                return;
            }
            D3D11_SHADER_RESOURCE_VIEW_DESC s{};
            s.Format = desc.Format;
            s.ViewDimension = dimension;
            if (dimension == D3D11_SRV_DIMENSION_TEXTURECUBEARRAY)
                s.TextureCubeArray = {0, UINT(-1), 0, 1};
            else
                s.TextureCube = {0, UINT(-1)};
            if (FAILED(device->CreateShaderResourceView(resource.Get(), &s, &out)))
                out.Reset();
        };
        make(D3D11_SRV_DIMENSION_TEXTURECUBEARRAY, environment.array);
        make(D3D11_SRV_DIMENSION_TEXTURECUBE, environment.cube);
    }

    ID3D11ShaderResourceView *constant(ID3D11DeviceContext *ctx, View &view, const Color &color)
    {
        if (!view)
            view = solid(device.Get(), ctx, D3D_SRV_DIMENSION_TEXTURE2D, DXGI_FORMAT_R8G8B8A8_UNORM, color);
        return view.Get();
    }

    // Both lightmaps missing: irr = rgb*(3.984375*a+0.015625) = rgb*4 at a=1
    // (asm6/10101769237052759022:430-431), so rgb = sky/4 reproduces the props' SH.w = sky.
    ID3D11ShaderResourceView *sky_lightmap(ID3D11DeviceContext *ctx)
    {
        Color want{0, 0, 0, 1};
        for (unsigned i = 0; i < 3; ++i)
            want[i] = std::min(65504.f, .25f * std::max(0.f, sane(frame.sky_color[i])));
        if (!lm0_sky)
        {
            lm0_sky = solid(device.Get(), ctx, D3D_SRV_DIMENSION_TEXTURE2D, DXGI_FORMAT_R16G16B16A16_FLOAT, want, 1, 1,
                            1, &lm0_sky_target);
            lm0_sky_value = want;
        }
        else if (want != lm0_sky_value && lm0_sky_target)
        {
            ctx->ClearRenderTargetView(lm0_sky_target.Get(), want.data());
            lm0_sky_value = want;
        }
        return lm0_sky.Get();
    }

    // asm7/15526500880821791473:473-491 normalizes UVs with resinfo(t65)
    // and masks local-light contributions with t66 visibility. IDs pack four
    // 6-bit light slots (63 = empty), two 12-bit visibility IDs (4095 = none)
    // and an 8-bit tile index. Zero would run the light loop on light 0 of the
    // empty light buffer; older FXC blobs turn its rsq(0) falloff into NaN.
    // So IDs clear to 0x00FFFFFF (all slots empty) and visibility stays zero.
    // Every lightmapped PS divides by min(resinfo(t65),1024) (asm6/10101769237052759022:410-413),
    // so a placeholder capped at 1024 normalizes identically at a fraction of the atlas memory.
    ID3D11ShaderResourceView *light_map(ID3D11DeviceContext *ctx, bool id)
    {
        View &v = id ? ids : visibility;
        if (!v)
        {
            const auto format = id ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R8G8_UNORM;
            const unsigned w = std::min(frame.lightmap_width, 1024u), h = std::min(frame.lightmap_height, 1024u);
            const Color clear = id ? Color{16777215.f, 0.f, 0.f, 0.f} : Color{};
            if (w && h)
                v = solid(device.Get(), ctx, D3D_SRV_DIMENSION_TEXTURE2D, format, clear, w, h);
            if (!v)
                v = solid(device.Get(), ctx, D3D_SRV_DIMENSION_TEXTURE2D, format, clear);
        }
        return v.Get();
    }

    // asm6/1340367927132092126:327-340 loads by pixel, then divides
    // zNear by depth-minZ. A 1x1 SRV would return zero outside (0,0).
    // Simulate distant geometry using a small positive reversed depth.
    ID3D11ShaderResourceView *depth_buffer(ID3D11DeviceContext *ctx)
    {
        auto extent = [](float x) {
            return static_cast<UINT>(std::min(std::max(1.f, x), float(D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)));
        };
        if (frame.depth_buffer)
            return frame.depth_buffer;
        if (!depth)
            depth = solid(device.Get(), ctx, D3D_SRV_DIMENSION_TEXTURE2D, DXGI_FORMAT_R32_FLOAT, {1.e-7f, 0, 0, 0},
                          extent(frame.render_target_size[0]), extent(frame.render_target_size[1]));
        return depth.Get();
    }

    ID3D11ShaderResourceView *sky(bool array)
    {
        if (!sky_array || sky_stale)
        {
            const auto inputs = sky_inputs(frame);
            if (build_sky_cube(device.Get(), inputs, sky_array, sky_cube))
                sky_built = inputs;
            sky_stale = false; // retried when the inputs change again
        }
        return (array ? sky_array : sky_cube).Get();
    }

    // CubemapSample_s {float ambient;} (stride 4). Every element gets the same value so any
    // CUBEMAP_ID reads it; the cube array index itself clamps to cube 0.
    ID3D11ShaderResourceView *cube_samples(ID3D11DeviceContext *ctx)
    {
        const float ambient = cube_ambient(frame);
        if (samples && ambient == samples_ambient)
            return samples.Get();
        std::array<float, cube_samples_count> values;
        values.fill(ambient);
        if (!samples)
        {
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = sizeof(values);
            d.Usage = D3D11_USAGE_DEFAULT;
            d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            d.StructureByteStride = sizeof(float);
            D3D11_SHADER_RESOURCE_VIEW_DESC s{};
            s.Format = DXGI_FORMAT_UNKNOWN;
            s.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
            s.Buffer.FirstElement = 0;
            s.Buffer.NumElements = cube_samples_count;
            D3D11_SUBRESOURCE_DATA data{values.data(), 0, 0};
            samples_buffer.Reset();
            if (SUCCEEDED(device->CreateBuffer(&d, &data, &samples_buffer)))
                device->CreateShaderResourceView(samples_buffer.Get(), &s, &samples);
        }
        else
            ctx->UpdateSubresource(samples_buffer.Get(), 0, nullptr, values.data(), 0, 0);
        samples_ambient = ambient;
        return samples.Get();
    }

    ID3D11ShaderResourceView *resolve(ID3D11DeviceContext *ctx, Source source, ID3D11ShaderResourceView *fixed)
    {
        switch (source)
        {
        case Source::fixed:
            return fixed;
        case Source::global_lights:
            return global_lights ? global_lights.Get() : fixed;
        // t41 missing next to a real t42: no extra irradiance (t42 carries the sky term).
        case Source::lightmap0:
            if (lm0)
                return lm0.Get();
            return lm1 ? constant(ctx, lm0_black, black) : sky_lightmap(ctx);
        // t42 is sampled .wxyz (asm6/10101769237052759022:416): a = baked sun visibility
        // (lm1.a>0 gates the sun at 488, sun = saturate(N.L)*a at 609-610), rgb*2.007874-1 =
        // sky direction*visibility (417, 434-441). 127/255*255/127-1 = 0 removes the directional
        // sky term and a = 1 is unshadowed sun, matching the props' skyDir = 0 / packedSunData = 1.
        // (Black gave d = (-1,-1,-1), |d| = 1.73, i.e. saturated sky light on every surface.)
        case Source::lightmap1:
            return lm1 ? lm1.Get() : constant(ctx, lm1_neutral, {127.f / 255, 127.f / 255, 127.f / 255, 1});
        case Source::light_ids:
            return light_map(ctx, true);
        case Source::light_visibility:
            return light_map(ctx, false);
        case Source::depth:
            return depth_buffer(ctx);
        case Source::cube_array:
            return environment.array ? environment.array.Get() : sky(true);
        case Source::cube:
            return environment.cube ? environment.cube.Get() : sky(false);
        case Source::cube_samples:
            return cube_samples(ctx);
        case Source::csm_atlas:
            return frame.sun_shadows.atlas ? frame.sun_shadows.atlas : fixed;
        }
        return nullptr;
    }

    ID3D11ShaderResourceView *fallback(ID3D11DeviceContext *ctx, const NativeShaderResourceInfo &r)
    {
        const std::string_view n = r.name;
        const bool buffer = r.type == D3D_SIT_STRUCTURED || r.type == D3D_SIT_BYTEADDRESS ||
                            r.dimension == D3D_SRV_DIMENSION_BUFFER || r.dimension == D3D_SRV_DIMENSION_BUFFEREX;
        const bool integer = r.return_type == D3D_RETURN_TYPE_UINT || r.return_type == D3D_RETURN_TYPE_SINT;
        // asm7:552-554,677-681,831-840. White t45 passes radiance and t44.xy=(1,1)
        // supplies fully lit variance shadow moments.
        Color color = white;
        if (buffer || integer)
            color = Color{};
        else if (r.dimension == D3D_SRV_DIMENSION_TEXTURE2D && !engine_texture(n))
            color = material_default(n);
        // Comparison samples at t43/t46 need a scalar depth-compatible view,
        // distinct from the white RGBA mask at t45 even with identical reflection.
        const bool scalar = buffer || integer || n == "CSMDepthAtlasTexture" || n == "staticShadowTexture";
        auto format = scalar ? scalar_format(r.return_type) : DXGI_FORMAT_R8G8B8A8_UNORM;
        if (n == "s_realTimeLightIDs")
            format = DXGI_FORMAT_R32_UINT;
        unsigned stride = r.stride;
        if (r.type == D3D_SIT_STRUCTURED && !valid_stride(stride))
        {
            // If NumSamples is unavailable, use the actual load stride at asm7:764.
            if (n == "s_globalLights")
                stride = 128;
            else
                return nullptr;
        }
        auto &v = fallbacks[{r.type, r.dimension, stride, r.return_type, format, color}];
        if (!v)
        {
            if (buffer)
                v = zero_buffer(device.Get(), r.type, stride, format);
            else
                v = solid(device.Get(), ctx, r.dimension, format, color, 1, 1, r.stride);
        }
        return v.Get();
    }

    std::pair<Source, ID3D11ShaderResourceView *> classify(ID3D11DeviceContext *ctx, const NativeShaderResourceInfo &r)
    {
        const std::string_view n = r.name;
        if (r.type == D3D_SIT_TEXTURE && r.dimension == D3D_SRV_DIMENSION_TEXTURE2D)
        {
            if (n == "lightmapTexture0")
                return {Source::lightmap0, nullptr};
            if (n == "lightmapTexture1")
                return {Source::lightmap1, nullptr};
            if (n == "lightmapTexture_RealTimeLightIDs")
                return {Source::light_ids, nullptr};
            if (n == "lightmapTexture_RealTimeLightVisibilities")
                return {Source::light_visibility, nullptr};
            if (n == "depthBuffer")
                return {Source::depth, nullptr};
            // Real cascades when NativeFrame::sun_shadows has an atlas; the scalar placeholder otherwise.
            if (n == "CSMDepthAtlasTexture")
                return {Source::csm_atlas, fallback(ctx, r)};
        }
        if (n == "IndirectSpecularTextureCubeArray" && r.type == D3D_SIT_TEXTURE)
        {
            if (r.dimension == D3D_SRV_DIMENSION_TEXTURECUBEARRAY)
                return {Source::cube_array, nullptr};
            if (r.dimension == D3D_SRV_DIMENSION_TEXTURECUBE)
                return {Source::cube, nullptr};
        }
        if (n == "s_globalLights" && r.type == D3D_SIT_STRUCTURED)
            return {Source::global_lights, fallback(ctx, r)};
        if (n == "g_cubemapSamples" && r.type == D3D_SIT_STRUCTURED && (r.stride == 4 || !valid_stride(r.stride)))
            return {Source::cube_samples, nullptr};
        return {Source::fixed, fallback(ctx, r)};
    }

    Constants *constants_for(ID3D11DeviceContext *ctx, const NativeShaderBufferInfo &b)
    {
        for (const auto &c : constants)
            if (c->size == b.size && c->name == b.name && same_layout(c->layout, b.variables))
                return c.get();
        auto c = std::make_unique<Constants>();
        c->name = b.name;
        c->size = b.size;
        c->layout = b.variables;
        for (const auto &v : b.variables)
        {
            Role role = role_of(v.name);
            // The CSM block is written whole: only for the retail CSMConstants_t member layout.
            if (role == Role::csm)
            {
                static const std::pair<const char *, unsigned> expected[] = {{"c_csm.enableShadows", 12},
                                                                             {"c_csm.shadowRelForX", 16},
                                                                             {"c_csm.cascade3LogicData", 28},
                                                                             {"c_csm.cascadeWeightScale", 44},
                                                                             {"c_csm.normCoordsScale12", 64},
                                                                             {"c_csm.normToAtlasCoordsScale0", 96},
                                                                             {"c_csm.normToAtlasCoordsBias12", 128},
                                                                             {"c_csm.cascade3ZNearFar", 240},
                                                                             {"c_csm.normCoordsScaleBiasStatic", 256},
                                                                             {"c_csm.shadowRelToZStatic", 272}};
                for (const auto &[name, rel] : expected)
                {
                    bool ok = false;
                    for (const auto &w : b.variables)
                        if (w.name == name)
                        {
                            ok = w.offset == v.offset + rel;
                            break;
                        }
                    if (!ok)
                    {
                        role = Role::none;
                        break;
                    }
                }
            }
            if (role != Role::none)
                c->fields.push_back({role, v.offset, v.columns, v.elements});
        }
        D3D11_BUFFER_DESC d{};
        d.ByteWidth = (b.size + 15u) & ~15u;
        d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        c->bytes.assign(d.ByteWidth, 0);
        c->scratch.assign(d.ByteWidth, 0);
        if (FAILED(device->CreateBuffer(&d, nullptr, &c->buffer)))
            return nullptr;
        c->upload(ctx, frame, previous_time);
        constants.push_back(std::move(c));
        return constants.back().get();
    }

    Plan build(ID3D11DeviceContext *ctx, const NativeShaderInfo &info)
    {
        Plan plan;
        plan.buffers_data = info.buffers.data();
        plan.buffer_count = info.buffers.size();
        plan.resources_data = info.resources.data();
        plan.resource_count = info.resources.size();
        plan.samplers_data = info.samplers.data();
        plan.sampler_count = info.samplers.size();

        std::vector<std::pair<unsigned, ID3D11Buffer *>> buffers;
        for (const auto &b : info.buffers)
        {
            if (b.slot >= cb_slots)
                continue;
            if (b.name == "CBufUberStatic")
            {
                plan.material_buffers.push_back(b.slot);
                continue;
            }
            Constants *c = b.size && b.size <= 65536 ? constants_for(ctx, b) : nullptr;
            buffers.push_back({b.slot, c ? c->buffer.Get() : nullptr});
        }
        arrange(buffers, plan.buffer_slots, plan.buffers, plan.buffer_runs);

        std::vector<std::pair<unsigned, std::pair<Source, ID3D11ShaderResourceView *>>> resources;
        unsigned material_end = srv_slots;
        for (const auto &r : info.resources)
        {
            if (r.type == D3D_SIT_TEXTURE && r.dimension == D3D_SRV_DIMENSION_TEXTURE2D)
                material_end = std::min(material_end, r.slot);
            if (r.slot < srv_slots)
                resources.push_back({r.slot, classify(ctx, r)});
        }
        arrange(resources, plan.resource_slots, plan.resources, plan.resource_runs);
        (void)material_end;
        for (unsigned slot : plan.resource_slots)
            plan.engine_srv[slot] = true;

        // asm6/10232316306152491564:283-285 and the other PS permutations
        // use shadowmapSampler, trilinearSampler and allSamplers[2].
        std::vector<std::pair<unsigned, ID3D11SamplerState *>> samplers;
        for (const auto &s : info.samplers)
        {
            if (s.slot >= sampler_slots)
                continue;
            const std::string_view n = s.name;
            auto has = [&](std::string_view part) {
                return n.find(part) != n.npos;
            };
            const bool comparison = has("shadow") || has("Shadow") || has("comparison") || has("Comparison");
            const bool clamp = has("clamp") || has("Clamp") || has("trilinear") || has("Trilinear");
            samplers.push_back({s.slot, comparison ? shadow.Get() : clamp ? linear.Get() : wrap.Get()});
        }
        arrange(samplers, plan.sampler_slots, plan.samplers, plan.sampler_runs);
        return plan;
    }

    Plan *plan_for(ID3D11DeviceContext *ctx, const NativeShaderInfo &info)
    {
        if (last_plan && last_info == &info && last_plan->matches(info))
            return last_plan;
        auto found = plans.find(&info);
        if (found == plans.end() || !found->second.matches(info))
        {
            Plan built = build(ctx, info);
            if (found != plans.end())
                found->second = std::move(built);
            else
            {
                // Plans persist (one per NativeShaderInfo, a few hundred bytes); the old 4,096-entry clear
                // rebuilt every plan each frame once a map used more shader infos than that.
                if (plans.size() >= (1u << 18))
                {
                    plans.clear();
                    last_plan = nullptr;
                    last_info = nullptr;
                }
                found = plans.emplace(&info, std::move(built)).first;
            }
        }
        last_info = &info;
        last_plan = &found->second;
        return last_plan;
    }

    void apply(ID3D11DeviceContext *ctx, Plan &plan)
    {
        // bind_native wrote this material's textures into SRV slots that are not engine slots of this
        // plan; with forget_ps_slots() (no full invalidate between binds) never vouch for any of those.
        static_assert(srv_slots % 8 == 0 && sizeof(bool) == 1);
        for (unsigned k = 0; k < srv_slots; k += 8)
        {
            std::uint64_t a, b;
            std::memcpy(&a, known_srv.data() + k, 8);
            std::memcpy(&b, plan.engine_srv.data() + k, 8);
            a &= b;
            std::memcpy(known_srv.data() + k, &a, 8);
        }
        for (unsigned slot : plan.material_buffers)
            known_cb[slot] = false;
        views.resize(plan.resources.size());
        for (size_t i = 0; i < plan.resources.size(); ++i)
            views[i] = resolve(ctx, plan.resources[i].first, plan.resources[i].second);
        // Externally owned CB slots (draw_props' per-instance b3 windows): leave whatever is bound. The runs are
        // split around them so no batched span can cover one.
        const auto *cb_runs = &plan.buffer_runs;
        auto &split_runs = split_scratch;
        if (external_cb)
        {
            split_runs.clear();
            for (const auto &run : plan.buffer_runs)
            {
                unsigned start = run.begin;
                for (unsigned i = run.begin; i < run.end; ++i)
                    if (external_cb >> plan.buffer_slots[i] & 1u)
                    {
                        if (i > start)
                            split_runs.push_back({start, i});
                        start = i + 1;
                    }
                if (start < run.end)
                    split_runs.push_back({start, run.end});
            }
            cb_runs = &split_runs;
        }
        apply_runs(bound_cb, known_cb, plan.buffer_slots, plan.buffers, *cb_runs,
                   [&](unsigned first, unsigned count, ID3D11Buffer *const *v) {
                       ctx->PSSetConstantBuffers(first, count, v);
                   });
        apply_runs(bound_srv, known_srv, plan.resource_slots, views, plan.resource_runs,
                   [&](unsigned first, unsigned count, ID3D11ShaderResourceView *const *v) {
                       ctx->PSSetShaderResources(first, count, v);
                   });
        const auto *samplers = &plan.samplers;
        if (lod_bias != 0 && wrap_biased)
        {
            if (plan.bias_generation != bias_generation)
            {
                plan.biased_samplers = plan.samplers;
                for (auto &s : plan.biased_samplers)
                    if (s == wrap.Get())
                        s = wrap_biased.Get();
                plan.bias_generation = bias_generation;
            }
            samplers = &plan.biased_samplers;
        }
        apply_runs(
            bound_sampler, known_sampler, plan.sampler_slots, *samplers, plan.sampler_runs,
            [&](unsigned first, unsigned count, ID3D11SamplerState *const *v) { ctx->PSSetSamplers(first, count, v); });
    }
};

NativeEngineState::NativeEngineState(ID3D11Device *device) : impl_(std::make_unique<Impl>(device)) {}
NativeEngineState::~NativeEngineState() = default;

void NativeEngineState::update(ID3D11DeviceContext *ctx, const NativeFrame &f)
{
    auto &p = *impl_;
    if (p.frame.lightmap_width != f.lightmap_width || p.frame.lightmap_height != f.lightmap_height)
    {
        p.ids.Reset();
        p.visibility.Reset();
    }
    if (std::memcmp(p.frame.render_target_size, f.render_target_size, sizeof(f.render_target_size)))
        p.depth.Reset();
    // Several update() calls within one frame keep the same previous time.
    if (!p.has_frame)
        p.previous_time = f.time;
    else if (f.time != p.frame.time)
        p.previous_time = p.frame.time;
    p.has_frame = true;
    p.lm0 = f.lightmap0;
    p.lm1 = f.lightmap1;
    p.refresh_lights(f);
    p.frame = f;
    if (p.device)
    {
        p.refresh_environment(f.environment_cube);
        if (!p.sky_stale && sky_changed(sky_inputs(f), p.sky_built))
            p.sky_stale = true;
    }
    p.forget();
    for (auto &c : p.constants)
        c->upload(ctx, p.frame, p.previous_time);
}

void NativeEngineState::bind(ID3D11DeviceContext *ctx, const NativeShaderInfo &info)
{
    auto &p = *impl_;
    if (!ctx || !p.device)
        return;
    try
    {
        if (Plan *plan = p.plan_for(ctx, info))
            p.apply(ctx, *plan);
    }
    catch (...)
    {
        p.forget(); // allocation failure: rewrite every slot on the next successful bind
    }
}

void NativeEngineState::invalidate()
{
    impl_->forget();
}
void NativeEngineState::set_sun_shadows(ID3D11DeviceContext *ctx, const NativeSunShadows &shadows)
{
    auto &p = *impl_;
    const bool same_atlas = p.frame.sun_shadows.atlas == shadows.atlas;
    if (same_atlas && !std::memcmp(p.frame.sun_shadows.csm, shadows.csm, sizeof shadows.csm))
        return;
    p.frame.sun_shadows = shadows;
    for (auto &c : p.constants)
        for (const auto &f : c->fields)
            if (f.role == Role::csm)
            {
                c->upload(ctx, p.frame, p.previous_time);
                break;
            }
    if (!same_atlas)
        p.forget();
}
void NativeEngineState::set_depth_buffer(ID3D11ShaderResourceView *view)
{
    if (impl_->frame.depth_buffer == view)
        return;
    impl_->frame.depth_buffer = view;
    impl_->forget();
}
void NativeEngineState::set_texture_lod_bias(ID3D11Device *device, float bias)
{
    if (bias == impl_->lod_bias)
        return;
    impl_->lod_bias = bias;
    impl_->wrap_biased.Reset();
    ++impl_->bias_generation;
    if (bias != 0 && device)
    {
        D3D11_SAMPLER_DESC s{};
        s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        s.Filter = D3D11_FILTER_ANISOTROPIC;
        s.MaxAnisotropy = 16;
        s.MaxLOD = D3D11_FLOAT32_MAX;
        s.MipLODBias = bias;
        s.ComparisonFunc = D3D11_COMPARISON_NEVER;
        device->CreateSamplerState(&s, &impl_->wrap_biased);
    }
    impl_->forget();
}
void NativeEngineState::forget_constant_buffer(unsigned slot)
{
    if (slot < cb_slots)
        impl_->known_cb[slot] = false;
}
void NativeEngineState::set_external_constant_buffer(unsigned slot, bool external)
{
    if (slot >= cb_slots)
        return;
    auto &p = *impl_;
    if (external)
        p.external_cb |= 1u << slot;
    else
        p.external_cb &= ~(1u << slot);
    p.known_cb[slot] = false;
}
void NativeEngineState::restore_constant_buffer(ID3D11DeviceContext *ctx, const NativeShaderInfo &info, unsigned slot)
{
    auto &p = *impl_;
    if (!ctx || !p.device || slot >= cb_slots || (p.external_cb >> slot & 1u))
        return;
    try
    {
        Plan *plan = p.plan_for(ctx, info);
        if (!plan)
            return;
        const auto it = std::lower_bound(plan->buffer_slots.begin(), plan->buffer_slots.end(), slot);
        if (it == plan->buffer_slots.end() || *it != slot)
            return;
        ID3D11Buffer *b = plan->buffers[std::size_t(it - plan->buffer_slots.begin())];
        if (p.known_cb[slot] && p.bound_cb[slot] == b)
            return;
        ctx->PSSetConstantBuffers(slot, 1, &b);
        p.known_cb[slot] = true;
        p.bound_cb[slot] = b;
    }
    catch (...)
    {
        p.forget();
    }
}
void NativeEngineState::forget_ps_slots(const NativePsSlots &slots)
{
    auto &p = *impl_;
    for (unsigned i = 0; i < srv_slots && i < slots.srv.size(); ++i)
        if (slots.srv[i])
            p.known_srv[i] = false;
    for (unsigned i = 0; i < cb_slots && i < slots.cb.size(); ++i)
        if (slots.cb[i])
            p.known_cb[i] = false;
    for (unsigned i = 0; i < sampler_slots && i < slots.sampler.size(); ++i)
        if (slots.sampler[i])
            p.known_sampler[i] = false;
}
}
