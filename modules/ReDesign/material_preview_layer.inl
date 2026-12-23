// Loose palette sources have no packaged pixel shader. Use the same studio mesh,
// shadow map, HDR targets and post-processing as a resolved material.
ComPtr<ID3D11ShaderResourceView> prepare_layer(Gpu &g, const ui::RgbaImage &image)
{
    if (!image.width || !image.height || image.rgba.size() != size_t(image.width) * image.height * 4)
        throw Error("Invalid palette texture");
    if (!g.layer_ps)
    {
        const std::string source = std::string(MapViewportShadow::receiver_hlsl()) + kStudioSource + R"(
struct LayerVertex {float4 p:SV_Position;float3 w:TEXCOORD0;float3 n:NORMAL;float2 uv:TEXCOORD2;};
LayerVertex layerVS(float3 p:POSITION,float3 n:NORMAL,float2 uv:TEXCOORD2){
 LayerVertex o;o.p=editorProject(p);o.w=p;o.n=n;o.uv=uv;return o;
}
float4 layerPS(LayerVertex i):SV_Target{
 float3 n=normalize(i.n),v=normalize(eye.xyz-i.w),l=sunDir.xyz;
 float3 base=hdrSource.Sample(linearClamp,i.uv).rgb;
 float spec=pow(saturate(dot(normalize(l+v),n)),96);
 float rim=pow(1-saturate(dot(n,v)),4);
 return float4(base*(skyColor.rgb*.62+sunColor.rgb*.45*saturate(dot(n,l)))+
               sunColor.rgb*spec*.32+rim*float3(.12,.15,.19),1);
})";
        auto vs = compile(source, "layerVS", "vs_4_0"), ps = compile(source, "layerPS", "ps_4_0");
        auto layout = map_viewport_vertex_layout();
        const D3D11_INPUT_ELEMENT_DESC attributes[] = {layout[0], layout[3], layout[4]};
        hr_check(
            g.device->CreateInputLayout(attributes, 3, vs->GetBufferPointer(), vs->GetBufferSize(), &g.layer_layout),
            "Palette layout");
        hr_check(g.device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &g.layer_vs),
                 "Palette VS");
        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_ANISOTROPIC;
        sd.MaxAnisotropy = 16;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        hr_check(g.device->CreateSamplerState(&sd, &g.layer_sampler), "Palette sampler");
        hr_check(g.device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &g.layer_ps),
                 "Palette PS");
    }
    D3D11_TEXTURE2D_DESC d{};
    d.Width = image.width;
    d.Height = image.height;
    d.ArraySize = d.SampleDesc.Count = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    d.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> view;
    hr_check(g.device->CreateTexture2D(&d, nullptr, &texture), "Palette texture");
    hr_check(g.device->CreateShaderResourceView(texture.Get(), nullptr, &view), "Palette view");
    ComPtr<ID3D11DeviceContext> context;
    g.device->GetImmediateContext(&context);
    context->UpdateSubresource(texture.Get(), 0, nullptr, image.rgba.data(), image.width * 4, 0);
    context->GenerateMips(view.Get());
    return view;
}
void draw_layer(Gpu &g, ID3D11DeviceContext &ctx, const Mesh &mesh, ID3D11Buffer **cbs, ID3D11ShaderResourceView *view)
{
    UINT stride = sizeof(V), offset = 0;
    auto vb = mesh.vertices.Get();
    auto sampler = g.layer_sampler.Get();
    ctx.IASetInputLayout(g.layer_layout.Get());
    ctx.IASetVertexBuffers(0, 1, &vb, &stride, &offset);
    ctx.VSSetShader(g.layer_vs.Get(), nullptr, 0);
    ctx.VSSetConstantBuffers(0, 2, cbs);
    ctx.PSSetShader(g.layer_ps.Get(), nullptr, 0);
    ctx.PSSetConstantBuffers(0, 2, cbs);
    ctx.PSSetShaderResources(0, 1, &view);
    ctx.PSSetSamplers(0, 1, &sampler);
    ctx.OMSetDepthStencilState(g.depth_opaque.Get(), 0);
    ctx.Draw(mesh.count, 0);
}
