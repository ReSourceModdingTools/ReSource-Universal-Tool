// Original complete S3 refraction VS/PS; host supplies the opaque viewer scene.
#pragma once
#include <engine/core/render/preview/trail_material_contract.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <memory>
#include <optional>
namespace EfctRefraction
{
using Microsoft::WRL::ComPtr;
inline void Need(bool b, const char *s)
{
    if (!b)
        throw std::runtime_error(s);
}
inline std::string Disassemble(const void *bytes, size_t size)
{
    Need(bytes && size >= 32 && size <= 32 * 1024 * 1024, "Invalid native refraction shader extent");
    ComPtr<ID3DBlob> blob;
    Need(SUCCEEDED(D3DDisassemble(bytes, size, 0, nullptr, &blob)) && blob,
         "Native refraction disassembly unavailable");
    return EfctTrailMaterialContract::Canonical(
        {static_cast<const char *>(blob->GetBufferPointer()), blob->GetBufferSize()});
}
inline std::optional<uint32_t> PixelProgram(const void *bytes, size_t size)
{
    const auto code = Disassemble(bytes, size);
    if (code ==
        R"EFCT(ps_5_0dcl_globalFlagsrefactoringAlloweddcl_constantbufferCB2[44],immediateIndexeddcl_constantbufferCB0[4],immediateIndexeddcl_samplers0,mode_defaultdcl_samplers2,mode_defaultdcl_resource_texture2d(float,float,float,float)t0dcl_resource_texture2darray(float,float,float,float)t1dcl_resource_texture2darray(float,float,float,float)t6dcl_input_pslinearv0.xydcl_input_pslinearv1.xyzwdcl_input_pslinearv2.xyzdcl_outputo0.xyzwdcl_outputo4.xyzwdcl_temps5movr0.xy,v0.xyxxmovr0.z,l(0)sample_indexable(texture2darray)(float,float,float,float)r1.xyz,r0.xyzx,t1.xyzw,s2sample_indexable(texture2darray)(float,float,float,float)r0.x,r0.xyzx,t6.xyzw,s2madr0.yzw,r1.xxyz,l(0.000000,2.867661,2.867661,2.867661),l(0.000000,-1.439453,-1.439453,-1.439453)dp3r0.w,r0.yzwy,r0.yzwyrsqr0.w,r0.wmulr0.yz,r0.wwww,r0.yyzydivr1.xy,v2.xyxx,v2.zzzzmulr0.w,r0.x,cb0[3].wmulr0.w,r0.w,v1.wmulr1.zw,r0.wwww,cb2[43].xxxymadr0.yz,r0.yyzy,r1.zzwz,r1.xxyxmulr1.xy,cb2[38].zwzz,l(0.500000,0.500000,0.000000,0.000000)madr1.zw,-r1.xxxy,v1.wwww,r0.yyyzmadr2.xy,-cb2[38].zwzz,l(0.500000,0.500000,0.000000,0.000000),cb2[43].xyxxminr1.zw,r1.zzzw,r2.xxxysample_indexable(texture2d)(float,float,float,float)r3.xyz,r1.zwzz,t0.xyzw,s0mulr4.xy,r1.xyxx,v1.wwwwmadr1.xy,r1.xyxx,v1.wwww,r0.yzyyminr1.xy,r1.xyxx,r2.xyxxsample_indexable(texture2d)(float,float,float,float)r1.xyz,r1.xyxx,t0.xyzw,s0movr4.zw,-r4.xxxyaddr4.xyzw,r0.yzyz,r4.zyxwminr2.xyzw,r2.xyxy,r4.xyzwsample_indexable(texture2d)(float,float,float,float)r0.yzw,r2.xyxx,t0.wxyz,s0sample_indexable(texture2d)(float,float,float,float)r2.xyz,r2.zwzz,t0.xyzw,s0addr0.yzw,r0.yyzw,r3.xxyzaddr0.yzw,r2.xxyz,r0.yyzwaddr0.yzw,r1.xxyz,r0.yyzwmadr1.xyz,cb0[3].xyzx,v1.xyzx,l(-1.000000,-1.000000,-1.000000,0.000000)madr1.xyz,v1.wwww,r1.xyzx,l(1.000000,1.000000,1.000000,0.000000)mulr0.yzw,r0.yyzw,r1.xxyzmulo0.xyz,r0.yzwy,l(0.250000,0.250000,0.250000,0.000000)movo0.w,r0.xmovo4.w,r0.xmovo4.xyz,l(0,0,0,0)ret)EFCT")
        return 0;
    if (code ==
        R"EFCT(ps_5_0dcl_globalFlagsrefactoringAlloweddcl_constantbufferCB2[44],immediateIndexeddcl_constantbufferCB0[4],immediateIndexeddcl_samplers0,mode_defaultdcl_samplers2,mode_defaultdcl_resource_texture2d(float,float,float,float)t0dcl_resource_texture2darray(float,float,float,float)t1dcl_resource_texture2darray(float,float,float,float)t6dcl_input_pslinearv0.xydcl_input_pslinearv1.xyzwdcl_input_pslinearv2.xyzdcl_outputo0.xyzwdcl_outputo4.xyzwdcl_temps2movr0.xy,v0.xyxxmovr0.z,l(0)sample_indexable(texture2darray)(float,float,float,float)r1.xyz,r0.xyzx,t1.xyzw,s2sample_indexable(texture2darray)(float,float,float,float)r0.x,r0.xyzx,t6.xyzw,s2madr0.yzw,r1.xxyz,l(0.000000,2.867661,2.867661,2.867661),l(0.000000,-1.439453,-1.439453,-1.439453)dp3r0.w,r0.yzwy,r0.yzwyrsqr0.w,r0.wmulr0.yz,r0.wwww,r0.yyzydivr1.xy,v2.xyxx,v2.zzzzmulr0.w,r0.x,cb0[3].wmulr0.w,r0.w,v1.wmulr1.zw,r0.wwww,cb2[43].xxxymadr0.yz,r0.yyzy,r1.zzwz,r1.xxyxmadr1.xy,-cb2[38].zwzz,l(0.500000,0.500000,0.000000,0.000000),cb2[43].xyxxminr0.yz,r0.yyzy,r1.xxyxsample_indexable(texture2d)(float,float,float,float)r0.yzw,r0.yzyy,t0.wxyz,s0madr1.xyz,cb0[3].xyzx,v1.xyzx,l(-1.000000,-1.000000,-1.000000,0.000000)madr1.xyz,v1.wwww,r1.xyzx,l(1.000000,1.000000,1.000000,0.000000)mulo0.xyz,r0.yzwy,r1.xyzxmovo0.w,r0.xmovo4.w,r0.xmovo4.xyz,l(0,0,0,0)ret)EFCT")
        return 1;
    return std::nullopt;
}
inline void ValidateVertex(const void *bytes, size_t size)
{
    auto code = Disassemble(bytes, size);
    Need(
        code ==
            R"EFCT(vs_5_0dcl_globalFlagsrefactoringAlloweddcl_constantbufferCB2[44],immediateIndexeddcl_constantbufferCB3[3],immediateIndexeddcl_inputv0.xyzdcl_inputv1.xyzwdcl_inputv2.xydcl_outputo0.xydcl_outputo1.xyzwdcl_outputo2.xyzdcl_output_sivo3.xyzw,positiondcl_temps2movo0.xy,v2.xyxxmulr0.xyz,v1.xyzx,v1.xyzxmulo1.xyz,r0.xyzx,l(4.000000,4.000000,4.000000,0.000000)movo1.w,v1.wdp3r0.x,v0.xyzx,cb3[0].xyzxaddr0.x,r0.x,cb3[0].wdp3r0.w,v0.xyzx,cb3[1].xyzxaddr0.y,r0.w,cb3[1].wdp3r0.w,v0.xyzx,cb3[2].xyzxaddr0.z,r0.w,cb3[2].wdp3r0.w,r0.xyzx,cb2[2].xyzxaddr0.w,r0.w,cb2[2].wmovr1.y,-r0.wmovo3.y,r0.wdp3r0.w,r0.xyzx,cb2[1].xyzxaddr1.x,r0.w,cb2[1].wdp3r0.w,r0.xyzx,cb2[4].xyzxdp3r0.x,r0.xyzx,cb2[3].xyzxaddo3.z,r0.x,cb2[3].waddr1.z,r0.w,cb2[4].waddr0.xyz,r1.zzzz,r1.xyzxmovo3.xw,r1.xxxzmulr1.xy,r0.zzzz,cb2[42].zwzzmado2.xy,r0.xyxx,cb2[43].xyxx,r1.xyxxmovo2.z,r0.zret)EFCT",
        "Unknown complete native refraction vertex program");
}
struct Resources
{
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> pixel;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11Buffer> material;
    ComPtr<ID3D11ShaderResourceView> normal, opacity;
};
inline ComPtr<ID3D11ShaderResourceView> ArrayView(ID3D11Device *device, ID3D11ShaderResourceView *input)
{
    Need(input, "Missing native refraction texture");
    D3D11_SHADER_RESOURCE_VIEW_DESC d{};
    input->GetDesc(&d);
    ComPtr<ID3D11Resource> resource;
    input->GetResource(&resource);
    if (d.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D)
    {
        auto old = d.Texture2D;
        d.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
        d.Texture2DArray = {old.MostDetailedMip, old.MipLevels, 0, 1};
    }
    else
        Need(d.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DARRAY && d.Texture2DArray.ArraySize == 1,
             "Refraction texture requires one bounded array slice");
    ComPtr<ID3D11ShaderResourceView> out;
    Need(SUCCEEDED(device->CreateShaderResourceView(resource.Get(), &d, &out)),
         "Cannot create native refraction array view");
    return out;
}
inline std::shared_ptr<Resources> Create(ID3D11Device *device, const void *vs, size_t vsSize, const void *ps,
                                         size_t psSize, const void *uber, size_t uberSize,
                                         ID3D11ShaderResourceView *normal, ID3D11ShaderResourceView *opacity)
{
    Need(device && uber && uberSize == 192, "Native refraction requires complete192-byte material constants");
    ValidateVertex(vs, vsSize);
    Need(bool(PixelProgram(ps, psSize)), "Unknown complete native refraction pixel program");
    auto out = std::make_shared<Resources>();
    Need(SUCCEEDED(device->CreateVertexShader(vs, vsSize, nullptr, &out->vertex)) &&
             SUCCEEDED(device->CreatePixelShader(ps, psSize, nullptr, &out->pixel)),
         "Cannot create original refraction shaders");
    const D3D11_INPUT_ELEMENT_DESC layout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 20, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    Need(SUCCEEDED(device->CreateInputLayout(layout, 3, vs, vsSize, &out->layout)),
         "Native refraction input layout unavailable");
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = UINT(uberSize);
    bd.Usage = D3D11_USAGE_IMMUTABLE;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA data{uber, 0, 0};
    Need(SUCCEEDED(device->CreateBuffer(&bd, &data, &out->material)), "Native refraction constants unavailable");
    out->normal = ArrayView(device, normal);
    out->opacity = ArrayView(device, opacity);
    return out;
}
struct SceneColor
{
    ComPtr<ID3D11Device> owner;
    ComPtr<ID3D11Texture2D> copy;
    ComPtr<ID3D11ShaderResourceView> view;
    UINT width = 0, height = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    void Reset()
    {
        view.Reset();
        copy.Reset();
        owner.Reset();
        width = height = 0;
        format = DXGI_FORMAT_UNKNOWN;
    }
    void Capture(ID3D11Device *device, ID3D11DeviceContext *context)
    {
        ComPtr<ID3D11RenderTargetView> target;
        context->OMGetRenderTargets(1, &target, nullptr);
        Need(target, "Refraction requires an opaque viewer color target");
        ComPtr<ID3D11Resource> resource;
        target->GetResource(&resource);
        ComPtr<ID3D11Texture2D> source;
        Need(SUCCEEDED(resource.As(&source)), "Refraction scene color must be Texture2D");
        D3D11_TEXTURE2D_DESC d{};
        source->GetDesc(&d);
        D3D11_RENDER_TARGET_VIEW_DESC rt{};
        target->GetDesc(&rt);
        Need(d.ArraySize == 1 && d.MipLevels == 1 && d.SampleDesc.Count == 1 &&
                 rt.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D && rt.Texture2D.MipSlice == 0,
             "Unsupported refraction scene target shape");
        D3D11_VIEWPORT vp{};
        UINT count = 1;
        context->RSGetViewports(&count, &vp);
        Need(count == 1 && vp.TopLeftX == 0 && vp.TopLeftY == 0 && vp.Width == float(d.Width) &&
                 vp.Height == float(d.Height) && vp.MinDepth == 0 && vp.MaxDepth == 1,
             "Refraction requires a full standalone viewer viewport");
        if (owner.Get() != device || !copy || width != d.Width || height != d.Height || format != rt.Format)
        {
            Reset();
            d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            d.Usage = D3D11_USAGE_DEFAULT;
            d.CPUAccessFlags = d.MiscFlags = 0;
            Need(SUCCEEDED(device->CreateTexture2D(&d, nullptr, &copy)), "Cannot allocate opaque scene-color copy");
            D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
            sd.Format = rt.Format;
            sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            sd.Texture2D.MipLevels = 1;
            Need(SUCCEEDED(device->CreateShaderResourceView(copy.Get(), &sd, &view)),
                 "Cannot view opaque scene-color copy");
            owner = device;
            width = d.Width;
            height = d.Height;
            format = rt.Format;
        }
        // CopyResource is ordered between submissions and changes no pipeline bindings.
        context->CopyResource(copy.Get(), source.Get());
    }
};

}
