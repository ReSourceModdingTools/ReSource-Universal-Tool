#pragma once
// The preview studio's reflection cube and the ambient light that belongs to it. The game's pixel shaders take
// specular light from a prefiltered capture (256 texels, 9 mips, one roughness per mip) and diffuse light from a
// directional ambient; both come from the one light rig below, so metal, gloss and shape read as they do in a studio.
// Renderers with a real capture (a map's or a package's cubemap) use that one instead.
#include "engine/preview_studio.hpp"
#include "engine/shader_compile_cache.hpp"
#include <DirectXPackedVector.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

namespace rsr::preview_studio
{
// A soft box of the rig. Studio frame: +Z up, the eye toward +X, the picture's right toward +Y. azimuth turns from the
// eye to the right, half_width and half_height are half angles, all in degrees; soft is the part of the half size over
// which the edge fades.
struct SoftBox
{
    float azimuth, elevation, half_width, half_height, soft;
    std::array<float, 3> radiance;
};
inline constexpr SoftBox rig[]{
    {-28, 50, 44, 15, .30f, {4.6f, 4.5f, 4.35f}},  // key: wide box above the eye, on the sun's side
    {118, 30, 12, 42, .30f, {14.f, 14.6f, 15.5f}},  // rim: upright strip behind, right
    {-124, 22, 10, 40, .30f, {12.f, 12.5f, 13.2f}}, // rim: upright strip behind, left
    {180, 58, 50, 12, .40f, {13.f, 13.4f, 14.f}},   // top light: wide box above and behind, outlines upper edges
    {25, -10, 36, 30, .80f, {2.8f, 2.84f, 2.93f}}, // fill: broad box below the eye, what upright metal reflects
};
// The grey room around the boxes, by height: floor, horizon, ceiling. Its walls keep plain metal, which shows only what
// it reflects, brighter than a dark panel.
inline constexpr std::array<float, 3> room_floor{.33f, .333f, .342f}, room_horizon{.33f, .334f, .347f},
    room_ceiling{.16f, .162f, .169f};
// The studio's sun (the analytic key light): the boxes carry the rest of the light.
inline constexpr float key_color = 1.2f;
// The capture layout the game's shaders read: 256 texels, LOD 0-8, LOD 8 fully rough.
inline constexpr unsigned cube_size = 256, cube_mips = 9;

inline std::array<float, 3> studio_radiance(const std::array<double, 3> &d)
{
    constexpr double rad = 3.14159265358979323846 / 180;
    std::array<float, 3> out{};
    const float up = float(std::max(d[2], 0.)), down = float(std::max(-d[2], 0.));
    for (unsigned c = 0; c < 3; ++c)
        out[c] = room_horizon[c] + (room_ceiling[c] - room_horizon[c]) * up + (room_floor[c] - room_horizon[c]) *
                                                                                 std::min(1.f, down * 3);
    for (const auto &box : rig)
    {
        const double ca = std::cos(box.azimuth * rad), sa = std::sin(box.azimuth * rad),
                     ce = std::cos(box.elevation * rad), se = std::sin(box.elevation * rad);
        const double depth = d[0] * ce * ca + d[1] * ce * sa + d[2] * se;
        if (depth <= 1e-4)
            continue;
        const double x = (-d[0] * sa + d[1] * ca) / depth, y = (-d[0] * se * ca - d[1] * se * sa + d[2] * ce) / depth;
        auto edge = [&](double at, double half) {
            const double t = std::clamp((1 - std::abs(at) / std::tan(half * rad)) / box.soft, 0., 1.);
            return t * t * (3 - 2 * t);
        };
        const float cover = float(edge(x, box.half_width) * edge(y, box.half_height));
        for (unsigned c = 0; c < 3; ++c)
            out[c] += box.radiance[c] * cover;
    }
    return out;
}
// Unit direction of a texel of a D3D cube face (s, t in [-1, 1], t down).
inline std::array<double, 3> cube_direction(unsigned face, double s, double t)
{
    const std::array<double, 3> faces[6]{{1, -t, -s}, {-1, -t, s}, {s, 1, t}, {s, -1, -t}, {s, -t, 1}, {-s, -t, -1}};
    auto d = faces[face];
    const double l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    for (auto &v : d)
        v /= l;
    return d;
}
// Diffuse light of the rig as the game's props take it: dot(normal, gradient) + mean, per colour channel. The gradient
// is limited to the mean, so no normal receives negative light.
struct Ambient
{
    std::array<float, 3> mean{};
    std::array<std::array<float, 3>, 3> gradient{}; // [channel][axis], studio frame
};
inline const Ambient &studio_ambient()
{
    static const Ambient ambient = [] {
        constexpr unsigned n = 64;
        double sum[3]{}, moment[3][3]{}, total = 0;
        for (unsigned face = 0; face < 6; ++face)
            for (unsigned y = 0; y < n; ++y)
                for (unsigned x = 0; x < n; ++x)
                {
                    const double s = (2 * x + 1.) / n - 1, t = (2 * y + 1.) / n - 1;
                    const auto d = cube_direction(face, s, t);
                    const double weight = std::pow(1 + s * s + t * t, -1.5); // solid angle
                    const auto light = studio_radiance(d);
                    total += weight;
                    for (unsigned c = 0; c < 3; ++c)
                    {
                        sum[c] += light[c] * weight;
                        for (unsigned a = 0; a < 3; ++a)
                            moment[c][a] += light[c] * d[a] * weight;
                    }
                }
        Ambient out;
        for (unsigned c = 0; c < 3; ++c)
        {
            const double mean = sum[c] / total;
            double g[3], length = 0;
            for (unsigned a = 0; a < 3; ++a)
            {
                g[a] = 2 * moment[c][a] / total; // first-order radiance (3) times the cosine lobe (2/3)
                length += g[a] * g[a];
            }
            const double limit = std::min(1., mean / std::max(std::sqrt(length), 1e-9));
            out.mean[c] = float(mean);
            for (unsigned a = 0; a < 3; ++a)
                out.gradient[c][a] = float(g[a] * limit);
        }
        return out;
    }();
    return ambient;
}
// Rows that take a direction of the drawing's own space to the studio frame.
using Orientation = std::array<std::array<double, 3>, 3>;
// A Z-up space whose eye stands at eye_azimuth (thumbnail_view.hpp).
inline Orientation orientation(double eye_azimuth)
{
    const double c = std::cos(eye_azimuth), s = std::sin(eye_azimuth);
    return {{{c, s, 0}, {-s, c, 0}, {0, 0, 1}}};
}
// A Z-up space whose key light comes from to_key: the rig's key side is turned to it.
inline Orientation orientation_for_key(double key_x, double key_y)
{
    const auto key = to_sun(0);
    return orientation(std::atan2(key_y, key_x) - std::atan2(key[1], key[0]));
}

// The rig as a cube SRV in one orientation, prefiltered on the GPU. A changed orientation refilters the same texture.
class StudioCube
{
    template <class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    struct Constants
    {
        float to_studio[3][4];
        float size, roughness, texel_angle, pad;
    };
    Ptr<ID3D11Device> owner;
    Ptr<ID3D11ShaderResourceView> source, view;
    Ptr<ID3D11UnorderedAccessView> targets[cube_mips];
    Ptr<ID3D11ComputeShader> filter;
    Ptr<ID3D11SamplerState> sampler;
    Ptr<ID3D11Buffer> constants;
    Orientation built{};
    bool filled = false;
    std::string error;

    static constexpr char shader[] = R"HLSL(
cbuffer Filter:register(b0){float4 toStudio[3];float size;float roughness;float texelAngle;float pad;};
TextureCube source:register(t0);SamplerState linearClamp:register(s0);
RWTexture2DArray<float4> target:register(u0);
float3 faceDirection(uint face,float2 p){
 if(face==0)return float3(1,-p.y,-p.x);if(face==1)return float3(-1,-p.y,p.x);
 if(face==2)return float3(p.x,1,p.y);if(face==3)return float3(p.x,-1,-p.y);
 if(face==4)return float3(p.x,-p.y,1);return float3(-p.x,-p.y,-1);}
// GGX lobe around the reflection (normal = view = reflection), each sample read at the mip that covers its share.
[numthreads(8,8,1)]void main(uint3 id:SV_DispatchThreadID){
 if(any(id.xy>=uint(size)))return;
 const float3 own=faceDirection(id.z,(float2(id.xy)+.5)/size*2-1);
 const float3 n=normalize(float3(dot(toStudio[0].xyz,own),dot(toStudio[1].xyz,own),dot(toStudio[2].xyz,own)));
 if(roughness<=0){target[id]=float4(source.SampleLevel(linearClamp,n,0).rgb,1);return;}
 const float a=roughness*roughness,a2=a*a;const uint count=512;
 const float3 t=normalize(cross(abs(n.z)<.9?float3(0,0,1):float3(1,0,0),n)),b=cross(n,t);
 float3 sum=0;float total=0;
 [loop]for(uint i=0;i<count;++i){
  const float2 u=float2((i+.5)/count,float(reversebits(i))*2.3283064365386963e-10);
  const float cosH=sqrt((1-u.y)/(1+(a2-1)*u.y)),sinH=sqrt(saturate(1-cosH*cosH)),phi=6.28318531*u.x;
  const float3 h=t*(sinH*cos(phi))+b*(sinH*sin(phi))+n*cosH;
  const float3 l=2*cosH*h-n;const float ndl=dot(n,l);
  if(ndl<=0)continue;
  const float q=cosH*cosH*(a2-1)+1;const float pdf=a2/(3.14159265*q*q)*.25;
  const float lod=max(0,.5*log2(1/(count*pdf*texelAngle))+1);
  sum+=source.SampleLevel(linearClamp,l,lod).rgb*ndl;total+=ndl;}
 target[id]=float4(sum/max(total,1e-6),1);}
)HLSL";

    static void check(HRESULT hr, const char *what)
    {
        if (FAILED(hr))
            throw std::string(what) + " failed (0x" + [hr] {
                char text[9];
                std::snprintf(text, sizeof text, "%08lx", static_cast<unsigned long>(hr));
                return std::string(text);
            }() + ")";
    }
    // What every cube needs and no device decides, made once. A failure is thrown and tried again by the next caller.
    static const Ptr<ID3DBlob> &filter_code()
    {
        static const Ptr<ID3DBlob> code = [] {
            Ptr<ID3DBlob> made, messages;
            const HRESULT compiled =
                compile_shader_cached(shader, sizeof(shader) - 1, "preview_studio_cube", nullptr, nullptr, "main",
                                      "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &made, &messages);
            if (FAILED(compiled))
                throw "Studio cube shader: " +
                    (messages ? std::string(static_cast<const char *>(messages->GetBufferPointer()))
                              : std::string("compile failed"));
            return made;
        }();
        return code;
    }
    static const std::vector<DirectX::PackedVector::HALF> &source_texels()
    {
        static const auto texels = [] {
            std::vector<DirectX::PackedVector::HALF> made(std::size_t(cube_size) * cube_size * 4 * 6);
            auto *out = made.data();
            for (unsigned face = 0; face < 6; ++face)
                for (unsigned y = 0; y < cube_size; ++y)
                    for (unsigned x = 0; x < cube_size; ++x, out += 4)
                    {
                        const auto radiance = studio_radiance(
                            cube_direction(face, (2 * x + 1.) / cube_size - 1, (2 * y + 1.) / cube_size - 1));
                        for (unsigned c = 0; c < 3; ++c)
                            out[c] = DirectX::PackedVector::XMConvertFloatToHalf(radiance[c]);
                        out[3] = DirectX::PackedVector::XMConvertFloatToHalf(1);
                    }
            return made;
        }();
        return texels;
    }
    void create(ID3D11Device *device, ID3D11DeviceContext *context)
    {
        *this = StudioCube{};
        owner = device;
        const auto &code = filter_code();
        const auto &light = source_texels();
        check(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &filter),
              "Studio cube shader");
        D3D11_TEXTURE2D_DESC d{};
        d.Width = d.Height = cube_size;
        d.ArraySize = 6;
        d.MipLevels = cube_mips;
        d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE | D3D11_RESOURCE_MISC_GENERATE_MIPS;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        D3D11_SHADER_RESOURCE_VIEW_DESC s{};
        s.Format = d.Format;
        s.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
        s.TextureCube = {0, cube_mips};
        Ptr<ID3D11Texture2D> unfiltered, filtered;
        check(device->CreateTexture2D(&d, nullptr, &unfiltered), "Studio cube source");
        check(device->CreateShaderResourceView(unfiltered.Get(), &s, &source), "Studio cube source view");
        for (unsigned face = 0; face < 6; ++face)
            context->UpdateSubresource(unfiltered.Get(), D3D11CalcSubresource(0, face, cube_mips), nullptr,
                                       light.data() + std::size_t(face) * cube_size * cube_size * 4,
                                       cube_size * 4 * sizeof(light[0]), 0);
        context->GenerateMips(source.Get());
        d.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        check(device->CreateTexture2D(&d, nullptr, &filtered), "Studio cube");
        check(device->CreateShaderResourceView(filtered.Get(), &s, &view), "Studio cube view");
        for (unsigned mip = 0; mip < cube_mips; ++mip)
        {
            D3D11_UNORDERED_ACCESS_VIEW_DESC u{};
            u.Format = d.Format;
            u.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2DARRAY;
            u.Texture2DArray = {mip, 0, 6};
            check(device->CreateUnorderedAccessView(filtered.Get(), &u, &targets[mip]), "Studio cube target");
        }
        D3D11_BUFFER_DESC b{};
        b.ByteWidth = sizeof(Constants);
        b.Usage = D3D11_USAGE_DEFAULT;
        b.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        check(device->CreateBuffer(&b, nullptr, &constants), "Studio cube constants");
        D3D11_SAMPLER_DESC m{};
        m.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        m.AddressU = m.AddressV = m.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        m.MaxLOD = D3D11_FLOAT32_MAX;
        check(device->CreateSamplerState(&m, &sampler), "Studio cube sampler");
    }

  public:
    // The slow part of the first get(), for a worker.
    static void prepare() noexcept
    {
        try
        {
            filter_code();
            source_texels();
        }
        catch (const std::string &)
        {
            // get() meets it again and keeps the text.
        }
    }
    // Why get() returned null, or empty.
    const std::string &last_error() const { return error; }
    ID3D11SamplerState *sampler_state() const { return sampler.Get(); }
    // The cube for directions of the space `to_studio` describes, or null (last_error). Uses the compute stage of the
    // immediate context; an unchanged orientation costs nothing. A device that failed is not tried again.
    ID3D11ShaderResourceView *get(ID3D11Device *device, ID3D11DeviceContext *context, const Orientation &to_studio)
    {
        if (owner.Get() != device)
        {
            try
            {
                create(device, context);
            }
            catch (const std::string &message)
            {
                *this = StudioCube{};
                owner = device;
                error = message;
            }
        }
        if (!error.empty())
            return nullptr;
        bool same = filled;
        for (unsigned r = 0; r < 3; ++r)
            for (unsigned c = 0; c < 3; ++c)
                same = same && std::abs(to_studio[r][c] - built[r][c]) < 1e-4;
        if (same)
            return view.Get();
        Constants k{};
        for (unsigned r = 0; r < 3; ++r)
            for (unsigned c = 0; c < 3; ++c)
                k.to_studio[r][c] = float(to_studio[r][c]);
        k.texel_angle = 4 * 3.14159265f / (6.f * cube_size * cube_size);
        context->CSSetShader(filter.Get(), nullptr, 0);
        context->CSSetConstantBuffers(0, 1, constants.GetAddressOf());
        context->CSSetSamplers(0, 1, sampler.GetAddressOf());
        context->CSSetShaderResources(0, 1, source.GetAddressOf());
        for (unsigned mip = 0; mip < cube_mips; ++mip)
        {
            const unsigned size = cube_size >> mip;
            k.size = float(size);
            k.roughness = float(mip) / float(cube_mips - 1);
            context->UpdateSubresource(constants.Get(), 0, nullptr, &k, 0, 0);
            context->CSSetUnorderedAccessViews(0, 1, targets[mip].GetAddressOf(), nullptr);
            context->Dispatch((size + 7) / 8, (size + 7) / 8, 6);
        }
        ID3D11UnorderedAccessView *no_target = nullptr;
        ID3D11ShaderResourceView *no_source = nullptr;
        context->CSSetUnorderedAccessViews(0, 1, &no_target, nullptr);
        context->CSSetShaderResources(0, 1, &no_source);
        context->CSSetShader(nullptr, nullptr, 0);
        built = to_studio;
        filled = true;
        return view.Get();
    }
};
// The rig's directional ambient turned into the space `to_studio` describes, for a mean of `mean` per channel.
inline void ambient_gradient(const Orientation &to_studio, const float (&mean)[3], float (&out)[3][3])
{
    const auto &ambient = studio_ambient();
    for (unsigned c = 0; c < 3; ++c)
        for (unsigned a = 0; a < 3; ++a)
        {
            double v = 0;
            for (unsigned r = 0; r < 3; ++r)
                v += to_studio[r][a] * ambient.gradient[c][r];
            out[c][a] = float(v * mean[c] / std::max(ambient.mean[c], 1e-6f));
        }
}
} // namespace rsr::preview_studio
