// Authored surfaces (ReDesign, ReShader) and live views. Included by material_preview.cpp inside its anonymous
// namespace, after the layer helpers and before render_job.
//
// An authored surface is a set of loose texture files (albedo, normal, gloss, specular, AO) plus tint and gloss
// scale. Each file is decoded on the U-THUMB workers with every mip it stores (full resolution, no output-size
// selection), uploaded once as an immutable GPU texture and shared by every view through a cache keyed by path,
// write stamp and colour use; a changed file gets a new key and the old texture ages out. It is drawn on the
// studio meshes with the studio sun, sky, sun shadow, HDR, bloom and tonemap, like a game material.

struct LiveParams
{
    MaterialPreviewOrbit orbit;
    unsigned width = 0, height = 0;
    double time = 0; // seconds, for animated designer surfaces (RutSurfaceInput.time)
    bool transparent = false;
    Targets *targets = nullptr;
};
struct LiveView
{
    Targets targets;
    std::uint64_t signature = 0;
    bool has_image = false;
    int last_frame = 0;
    std::string name, family, error;
    std::array<studio_render::Image, 3> studio; // material_preview_studio: textured, wire, clay
    unsigned studio_ready = 0, untextured = 0;
    std::string untextured_reason;
    studio_render::Projection projection;
};

struct SurfaceTexture
{
    enum class State
    {
        Loading,
        Decoded,
        Ready,
        Failed
    } state = State::Loading;
    std::vector<ui::RgbaImage> mips; // stored mip chain, decoded on a worker; released after upload
    std::shared_ptr<const ui::RgbaImage> image; // in-memory source (pinned while cached, so its key stays unique)
    bool colour = false;             // albedo from an sRGB source: sampled through an sRGB view
    ComPtr<ID3D11ShaderResourceView> srv;
    std::uint64_t bytes = 0;
    std::string error;
    int last_frame = 0;
};
enum SurfaceRole : int
{
    kSurfaceAlbedo,
    kSurfaceNormal,
    kSurfaceGloss,
    kSurfaceSpecular,
    kSurfaceAo,
    kSurfaceEmissive,
    kSurfaceRoles
};
struct SurfaceViews
{
    std::array<ComPtr<ID3D11ShaderResourceView>, kSurfaceRoles> srv;
};
struct SurfaceConstants
{
    float tint[4], flags[4], flags2[4], flags3[4];
    float ambient[3][4]; // per colour channel: gradient by direction, mean
};

void decode_surface(const std::shared_ptr<SurfaceTexture> &t, const std::filesystem::path &path,
                    std::uint64_t generation)
{
    auto &s = service();
    {
        std::lock_guard lock(s.mu);
        if (s.generation != generation || !s.awake)
        {
            ++s.skipped;
            return;
        }
    }
    std::vector<ui::RgbaImage> mips;
    std::string error;
    bool srgb = false;
    try
    {
        ui::ThumbSource src;
        src.file = path;
        const auto info = ui::texture_source_info(src);
        srgb = info.srgb;
        // DDS/VTF keep their authored mips; other images have one level and get GPU-generated mips.
        const unsigned levels = info.generated_mips ? 1u : std::max(1u, info.mips);
        for (unsigned m = 0; m < levels; ++m)
        {
            auto img = ui::decode_texture_mip(src, m);
            const bool valid = img.width && img.height && img.rgba.size() >= size_t(img.width) * img.height * 4;
            if (m == 0)
            {
                if (!valid)
                    throw Error("Texture could not be decoded");
            }
            else if (!valid || img.width != std::max(1u, mips[0].width >> m) ||
                     img.height != std::max(1u, mips[0].height >> m))
                break; // keep the consistent part of the chain
            mips.push_back(std::move(img));
        }
    }
    catch (const std::exception &e)
    {
        error = e.what();
        mips.clear();
    }
    std::lock_guard lock(s.mu);
    if (s.generation != generation)
    {
        ++s.drained;
        return;
    }
    t->colour = t->colour && srgb; // decoded pixels carry the sRGB curve only for sRGB sources
    t->mips = std::move(mips);
    t->error = std::move(error);
    t->state = t->error.empty() ? SurfaceTexture::State::Decoded : SurfaceTexture::State::Failed;
}

// Render thread: one texture with the whole decoded chain, or mip 0 plus GPU-generated mips. An in-memory image
// is uploaded straight from the caller's pixels (no copy) with GPU-generated mips.
void upload_surface(Gpu &g, SurfaceTexture &t)
{
    std::vector<const ui::RgbaImage *> chain;
    for (const auto &m : t.mips)
        chain.push_back(&m);
    if (chain.empty() && t.image)
        chain.push_back(t.image.get());
    if (chain.empty())
        throw Error("Texture has no pixels");
    const auto &top = *chain.front();
    const bool generate = chain.size() == 1 && (top.width > 1 || top.height > 1);
    D3D11_TEXTURE2D_DESC d{};
    d.Width = top.width;
    d.Height = top.height;
    d.ArraySize = 1;
    d.SampleDesc.Count = 1;
    d.Format = t.colour ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
    ComPtr<ID3D11Texture2D> tex;
    if (generate)
    {
        d.MipLevels = 0;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        d.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        hr_check(g.device->CreateTexture2D(&d, nullptr, &tex), "Create surface texture");
        hr_check(g.device->CreateShaderResourceView(tex.Get(), nullptr, &t.srv), "Create surface texture view");
        g.context->UpdateSubresource(tex.Get(), 0, nullptr, top.rgba.data(), top.width * 4, 0);
        g.context->GenerateMips(t.srv.Get());
    }
    else
    {
        d.MipLevels = UINT(chain.size());
        d.Usage = D3D11_USAGE_IMMUTABLE;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        std::vector<D3D11_SUBRESOURCE_DATA> init(chain.size());
        for (size_t m = 0; m < chain.size(); ++m)
            init[m] = {chain[m]->rgba.data(), chain[m]->width * 4, 0};
        hr_check(g.device->CreateTexture2D(&d, init.data(), &tex), "Create surface texture");
        hr_check(g.device->CreateShaderResourceView(tex.Get(), nullptr, &t.srv), "Create surface texture view");
    }
    t.bytes = texture_bytes(tex.Get());
    t.mips.clear();
    t.mips.shrink_to_fit();
}

// Identity of an in-memory image: a serial per live object. A freed image's address can be reused by a new one,
// but the old weak reference has expired by then, so the new image gets a new serial (no stale cache hits).
std::uint64_t image_serial(const std::shared_ptr<const ui::RgbaImage> &image)
{
    static std::mutex mu;
    static std::unordered_map<const void *, std::pair<std::weak_ptr<const ui::RgbaImage>, std::uint64_t>> serials;
    static std::uint64_t next = 1;
    static size_t pruned_at = 0;
    std::lock_guard lock(mu);
    auto &e = serials[image.get()];
    if (e.second == 0 || e.first.expired() || e.first.lock() != image)
        e = {image, next++};
    if (serials.size() > 2 * pruned_at)
    { // amortised: drop expired entries whenever the table doubled since the last sweep
        for (auto it = serials.begin(); it != serials.end();)
            it = it->second.first.expired() ? serials.erase(it) : std::next(it);
        pruned_at = std::max<size_t>(serials.size(), 1);
    }
    return e.second;
}
std::string texture_cache_key(const std::filesystem::path &path, const std::shared_ptr<const ui::RgbaImage> &image,
                              bool colour)
{
    const char *use = colour ? "#colour" : "#data";
    if (image)
        return "image:" + std::to_string(image_serial(image)) + use;
    return path.generic_string() + '@' + std::to_string(file_stamp(path)) + use;
}

// One texture slot from a file (decoded on the workers) or an in-memory image (uploaded here). Retry while the
// file decodes; Failed leaves the slot unset and reports the reason.
Step texture_view(Service &s, Gpu &g, const std::filesystem::path &path,
                  const std::shared_ptr<const ui::RgbaImage> &image, bool colour,
                  ComPtr<ID3D11ShaderResourceView> &out, std::string *error)
{
    if (image && (!image->width || !image->height || image->rgba.size() < size_t(image->width) * image->height * 4))
    {
        if (error)
            *error = "Image has no pixels";
        return Step::Failed;
    }
    const int frame = ImGui::GetCurrentContext() ? ImGui::GetFrameCount() : 0;
    const std::string key = texture_cache_key(path, image, colour);
    std::shared_ptr<SurfaceTexture> t;
    bool start = false;
    std::uint64_t generation = 0;
    SurfaceTexture::State state;
    {
        std::lock_guard lock(s.mu);
        auto &e = s.surface_textures[key];
        if (!e)
        {
            e = std::make_shared<SurfaceTexture>();
            e->colour = colour;
            if (image)
            {
                e->image = image;
                e->state = SurfaceTexture::State::Decoded; // pixels are already here
            }
            else
                start = true;
        }
        t = e;
        t->last_frame = frame;
        generation = s.generation;
        state = t->state;
    }
    if (start)
    {
        ++s.resolving;
        ui::thumbnails_post(
            [t, path, generation] {
                decode_surface(t, path, generation);
                --service().resolving;
            },
            true);
    }
    if (state == SurfaceTexture::State::Decoded)
    { // the worker is done with it; only the render thread touches it now
        try
        {
            upload_surface(g, *t);
            std::lock_guard lock(s.mu);
            t->image.reset(); // the GPU copy is the cache now; the key keeps its serial
            t->state = SurfaceTexture::State::Ready;
        }
        catch (const std::exception &e)
        {
            std::lock_guard lock(s.mu);
            t->mips.clear();
            t->error = e.what();
            t->state = SurfaceTexture::State::Failed;
        }
        state = t->state;
    }
    if (state == SurfaceTexture::State::Loading)
        return Step::Retry;
    if (state == SurfaceTexture::State::Failed)
    {
        if (error)
        {
            std::lock_guard lock(s.mu);
            *error = t->error;
        }
        return Step::Failed;
    }
    out = t->srv;
    return Step::Done;
}

// Views of every set slot (in-memory image first, then file); Retry while any file still decodes. An unreadable
// file leaves its slot unset.
Step surface_views(Service &s, Gpu &g, const MaterialPreviewSurface &f, SurfaceViews &out, std::string &error)
{
    (void)error;
    static const std::filesystem::path none;
    const std::filesystem::path *paths[kSurfaceRoles] = {&f.albedo, &f.normal, &f.gloss, &f.specular, &f.ao, &none};
    const std::shared_ptr<const ui::RgbaImage> *images[kSurfaceRoles] = {
        &f.albedo_image, &f.normal_image, &f.gloss_image, &f.specular_image, &f.ao_image, &f.emissive_image};
    bool waiting = false;
    for (int r = 0; r < kSurfaceRoles; ++r)
    {
        if (!*images[r] && paths[r]->empty())
            continue;
        const bool colour = r == kSurfaceAlbedo || r == kSurfaceEmissive;
        if (texture_view(s, g, *images[r] ? none : *paths[r], *images[r], colour, out.srv[size_t(r)], nullptr) ==
            Step::Retry)
            waiting = true;
    }
    return waiting ? Step::Retry : Step::Done;
}

constexpr char kSurfaceSource[] = R"HLSL(
cbuffer Surface:register(b3){float4 surfTint;float4 surfFlags;float4 surfFlags2;float4 surfFlags3;
 float4 surfAmbient[3];};
// surfTint: rgb tint, w gloss scale. surfFlags: albedo, normal, gloss, specular set.
// surfFlags2: x AO set, y flat, w clay grid. surfFlags3: x emissive set, y studio light (surfStudio, surfAmbient).
Texture2D<float4> surfAlbedo:register(t6);Texture2D<float4> surfNormal:register(t7);
Texture2D<float4> surfGloss:register(t8);Texture2D<float4> surfSpecular:register(t9);
Texture2D<float4> surfAo:register(t10);Texture2D<float4> surfEmissive:register(t11);
TextureCube<float4> surfStudio:register(t12);
SamplerState surfSampler:register(s3);
struct SurfVertex {float4 p:SV_Position;float3 w:TEXCOORD0;float3 n:NORMAL;float2 uv:TEXCOORD2;};
SurfVertex surfaceVS(float3 p:POSITION,float3 n:NORMAL,float2 uv:TEXCOORD2){
 SurfVertex o;o.p=editorProject(p);o.w=p;o.n=n;o.uv=uv;return o;}
float3 surfLinear(float3 c){return c<=0.04045?c/12.92:pow((c+0.055)/1.055,2.4);}
// Inverse of the composite tonemap, so flat lighting shows the texture's own colour.
float3 surfUntonemap(float3 y){
 y=clamp(y,0,.98);const float3 a=2.51-2.43*y,b=.03-.59*y,c=-.14*y;return (-b+sqrt(b*b-4*a*c))/(2*a);}
// Studio environment: the sky above the horizon, the lit floor below it, blurred across the horizon by roughness.
// With the studio light it is the reflection cube the game's shaders take: 1 mip per roughness, 8 fully rough.
float3 surfEnvironment(float3 d,float rough){
 if(surfFlags3.y>.5)return surfStudio.SampleLevel(surfSampler,d,rough*8).rgb;
 const float3 ground=floorAlbedo.rgb*(sunColor.rgb*saturate(sunDir.z)+skyColor.rgb);
 const float3 sky=skyColor.rgb*lerp(.7,1.3,saturate(d.z));
 return lerp(ground,sky,smoothstep(-.05-rough*.6,.05+rough*.6,d.z));}
float3 surfDiffuse(float3 N){
 if(surfFlags3.y<.5)return surfEnvironment(N,1);
 return float3(dot(surfAmbient[0],float4(N,1)),dot(surfAmbient[1],float4(N,1)),dot(surfAmbient[2],float4(N,1)));}
// Tangent frame from screen derivatives (dP/du, dP/dv), scaled to unit length of the longer axis; green follows
// +v like the game's normal maps.
void surfFrame(float3 N,float3 w,float2 uv,out float3 T,out float3 B){
 const float3 dp1=ddx(w),dp2=ddy(w);const float2 duv1=ddx(uv),duv2=ddy(uv);
 const float3 dp2perp=cross(dp2,N),dp1perp=cross(N,dp1);
 T=dp2perp*duv1.x+dp1perp*duv2.x;B=dp2perp*duv1.y+dp1perp*duv2.y;
 const float inv=rsqrt(max(max(dot(T,T),dot(B,B)),1e-30));T*=inv;B*=inv;}
// Studio lighting of one surface point: sun (with the viewport shadow) and the studio environment.
float3 surfShade(float3 w,float3 geometric,float3 N,float3 V,float3 base,float rough,float3 f0,float occ){
 const float3 L=normalize(sunDir.xyz),H=normalize(L+V);
 const float ndl=saturate(dot(N,L)),ndv=max(dot(N,V),1e-3),ndh=saturate(dot(N,H)),vdh=saturate(dot(V,H));
 const float a=rough*rough,a2=a*a,dd=ndh*ndh*(a2-1)+1,D=a2/(3.14159265*dd*dd),k=a*.5;
 const float G=1/((ndv*(1-k)+k)*(ndl*(1-k)+k));
 const float3 F=f0+(1-f0)*pow(1-vdh,5);
 const float shadow=viewport_shadow(w,geometric);
 // Same radiance convention as the studio floor (albedo * sun * N.L), so the specular lobe is scaled by pi to match.
 const float3 direct=(base*(1-F)*ndl+3.14159265*D*G*F*.25*ndl)*sunColor.rgb*shadow;
 const float4 c0=float4(-1,-.0275,-.572,.022),c1=float4(1,.0425,1.04,-.04);const float4 r4=rough*c0+c1;
 const float a004=min(r4.x*r4.x,exp2(-9.28*ndv))*r4.x+r4.y;const float2 AB=float2(-1.04,1.04)*a004+r4.zw;
 const float3 R=reflect(-V,N);const float horizon=saturate(1+1.3*dot(R,geometric));
 const float3 envSplit=f0*AB.x+AB.y;
 const float3 ambient=base*surfDiffuse(N)*(1-envSplit)+surfEnvironment(R,rough)*envSplit*horizon*horizon;
 return (direct+ambient)*occ;}
float4 surfacePS(SurfVertex i):SV_Target{
 float3 N=normalize(i.n);const float3 V=normalize(eye.xyz-i.w);const float3 geometric=N;
 float3 base=float3(.30,.30,.31)*surfTint.rgb;float rough=1-.58*surfTint.w;float3 f0=.04;float occ=1;
 if(surfFlags.x>.5){base=surfAlbedo.Sample(surfSampler,i.uv).rgb*surfTint.rgb;rough=1-.55*surfTint.w;}
 else if(surfFlags2.w>.5){
  const float2 g=i.uv*8;const float2 q=abs(g-round(g));const float2 k=saturate((q-.035)/max(fwidth(g),1e-5)+.5);
  base*=lerp(.72,1,min(k.x,k.y));}
 if(surfFlags.y>.5){
  float2 xy=surfNormal.Sample(surfSampler,i.uv).rg*2-1;const float z=sqrt(saturate(1-dot(xy,xy)));
  float3 T,B;surfFrame(N,i.w,i.uv,T,B);N=normalize(T*xy.x+B*xy.y+N*z);}
 if(surfFlags.z>.5)rough=1-surfGloss.Sample(surfSampler,i.uv).r*surfTint.w;
 rough=clamp(rough,.04,1);
 if(surfFlags.w>.5)f0=min(surfLinear(surfSpecular.Sample(surfSampler,i.uv).rgb),.9);
 if(surfFlags2.x>.5)occ=surfAo.Sample(surfSampler,i.uv).r;
 if(surfFlags2.y>.5)return float4(surfUntonemap(base),1);
 const float3 emissive=surfFlags3.x>.5?surfEmissive.Sample(surfSampler,i.uv).rgb:0;
 return float4(surfShade(i.w,geometric,N,V,base,rough,f0,occ)+emissive,1);}
)HLSL";

// first/count select a draw range (models draw one submesh); depth overrides the opaque depth state
// (translucent materials). light: the studio's reflection cube and ambient, as game shaders get them; null keeps the
// environment made from the sun and sky constants.
void draw_surface(Gpu &g, ID3D11DeviceContext &ctx, const Mesh &mesh, ID3D11Buffer **cbs, const SurfaceViews &views,
                  const MaterialPreviewSurface &f, bool grid, UINT first = 0, UINT count = ~0u,
                  ID3D11DepthStencilState *depth = nullptr, const map::NativeFrame *light = nullptr);
// Studio surface shader, its layout, anisotropic wrap sampler and constants (created once per GPU).
void ensure_surface(Gpu &g)
{
    if (!g.surface_ps)
    {
        const std::string source = studio_source() + kSurfaceSource;
        auto vs = compile(source, "surfaceVS", "vs_4_0"), ps = compile(source, "surfacePS", "ps_4_0");
        auto layout = map_viewport_vertex_layout();
        const D3D11_INPUT_ELEMENT_DESC attributes[] = {layout[0], layout[3], layout[4]};
        hr_check(
            g.device->CreateInputLayout(attributes, 3, vs->GetBufferPointer(), vs->GetBufferSize(), &g.surface_layout),
            "Surface layout");
        hr_check(g.device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &g.surface_vs),
                 "Surface VS");
        hr_check(g.device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &g.surface_ps),
                 "Surface PS");
        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_ANISOTROPIC;
        sd.MaxAnisotropy = D3D11_REQ_MAXANISOTROPY;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        hr_check(g.device->CreateSamplerState(&sd, &g.surface_sampler), "Surface sampler");
        D3D11_BUFFER_DESC cb{};
        cb.Usage = D3D11_USAGE_DEFAULT;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cb.ByteWidth = sizeof(SurfaceConstants);
        hr_check(g.device->CreateBuffer(&cb, nullptr, &g.surface_cb), "Surface constants");
    }
}
void draw_surface(Gpu &g, ID3D11DeviceContext &ctx, const Mesh &mesh, ID3D11Buffer **cbs, const SurfaceViews &views,
                  const MaterialPreviewSurface &f, bool grid, UINT first, UINT count, ID3D11DepthStencilState *depth,
                  const map::NativeFrame *light)
{
    ensure_surface(g);
    auto set = [&](int r) {
        return views.srv[size_t(r)] ? 1.f : 0.f;
    };
    SurfaceConstants c{{f.tint[0], f.tint[1], f.tint[2], f.gloss_scale},
                             {set(kSurfaceAlbedo), set(kSurfaceNormal), set(kSurfaceGloss), set(kSurfaceSpecular)},
                             {set(kSurfaceAo), f.flat ? 1.f : 0.f, 0, grid ? 1.f : 0.f},
                             {set(kSurfaceEmissive), light ? 1.f : 0.f, 0, 0}};
    for (int channel = 0; light && channel < 3; ++channel)
    {
        for (int axis = 0; axis < 3; ++axis)
            c.ambient[channel][axis] = light->ambient_gradient[channel][axis];
        c.ambient[channel][3] = light->sky_color[channel];
    }
    ctx.UpdateSubresource(g.surface_cb.Get(), 0, nullptr, &c, 0, 0);
    UINT stride = sizeof(V), offset = 0;
    auto vb = mesh.vertices.Get();
    ctx.IASetInputLayout(g.surface_layout.Get());
    ctx.IASetVertexBuffers(0, 1, &vb, &stride, &offset);
    ctx.VSSetShader(g.surface_vs.Get(), nullptr, 0);
    ctx.VSSetConstantBuffers(0, 2, cbs);
    ctx.PSSetShader(g.surface_ps.Get(), nullptr, 0);
    ctx.PSSetConstantBuffers(0, 2, cbs);
    ID3D11Buffer *sc = g.surface_cb.Get();
    ctx.PSSetConstantBuffers(3, 1, &sc);
    ID3D11ShaderResourceView *srv[kSurfaceRoles];
    for (int r = 0; r < kSurfaceRoles; ++r)
        srv[r] = views.srv[size_t(r)].Get();
    ctx.PSSetShaderResources(6, kSurfaceRoles, srv);
    ID3D11ShaderResourceView *cube = light ? light->environment_cube : nullptr;
    ctx.PSSetShaderResources(12, 1, &cube);
    ID3D11SamplerState *smp = g.surface_sampler.Get();
    ctx.PSSetSamplers(3, 1, &smp);
    ctx.OMSetDepthStencilState(depth ? depth : g.depth_opaque.Get(), 0);
    ctx.Draw(std::min(count, mesh.count - std::min(first, mesh.count)), first);
}

// ---- Authored surface code (ReShader designer) -----------------------------------------------------------------
// The designer's generated rut_surface() is compiled together with engine/res/designer/rut_preview_surface.hlsl, which
// feeds it the studio vertex data and lights its RutSurface with surfShade (the shading of authored surfaces
// under the plain sun and sky). #include directives are expanded here (relative to the including file, then engine/res/designer and its
// shader_families/shader_features folders), so the source is self-contained and the shader compile cache applies.
// Resource registers are not fixed: RUT_TEXTURE2D/RUT_SAMPLER/RUT_PARAM declare plain globals and reflection of
// the compiled pixel shader says where each one landed.
struct ProgramSlot
{
    int index = 0; // RUT_TEXTURE2D / RUT_SAMPLER index
    UINT slot = 0; // reflected bind point
};
struct ProgramEntry
{
    std::string error; // compile or include error (no shaders then)
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> layout;
    std::vector<ProgramSlot> textures, samplers;
    int params_slot = -1, frame_slot = -1; // RUT_PARAM block ($Globals) and RutPreviewFrame bind points
    int view_slot = -1;                    // RutPreviewView bind point
    UINT params_size = 0;
    ComPtr<ID3D11Buffer> params, frame;
    ComPtr<ID3D11Buffer> view;
    bool animated = false; // the surface reads RutSurfaceInput.time
    int last_frame = 0;
};
std::string program_key(const MaterialPreviewProgram &p)
{
    char b[48];
    std::snprintf(b, sizeof b, "%016llx:%016llx", static_cast<unsigned long long>(p.topology_hash),
                  static_cast<unsigned long long>(std::hash<std::string>{}(p.hlsl)));
    return b;
}
// <RUT root>/res/designer: the nearest folder of that name above the executable (installed and build layouts).
std::filesystem::path designer_dir()
{
    static const std::filesystem::path dir = [] {
        wchar_t buffer[32768];
        const auto n = GetModuleFileNameW(nullptr, buffer, DWORD(std::size(buffer)));
        if (!n || n >= std::size(buffer))
            return std::filesystem::path{};
        std::error_code ec;
        for (auto p = std::filesystem::path(buffer).parent_path(); !p.empty(); p = p.parent_path())
        {
            if (std::filesystem::is_directory(p / "engine/res/designer", ec))
                return p / "engine/res/designer";
            if (p == p.parent_path())
                break;
        }
        return std::filesystem::path{};
    }();
    return dir;
}
std::string read_text_file(const std::filesystem::path &path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw Error("Cannot read " + path.generic_string());
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}
// Expands #include "name" / <name> once per file (later includes of the same file are dropped). #line keeps
// compiler messages pointing at the authored file and line.
void expand_includes(const std::string &text, const std::filesystem::path &dir, const std::string &name,
                     std::set<std::string> &seen, std::string &out)
{
    const auto root = designer_dir();
    std::istringstream in(text);
    std::string line;
    int number = 0;
    while (std::getline(in, line))
    {
        ++number;
        const auto first = line.find_first_not_of(" \t");
        if (first == std::string::npos || line.compare(first, 8, "#include") != 0)
        {
            out += line;
            out += '\n';
            continue;
        }
        const auto open = line.find_first_of("\"<", first + 8);
        const auto close = open == std::string::npos ? open : line.find_first_of("\">", open + 1);
        if (close == std::string::npos)
            throw Error(name + "(" + std::to_string(number) + "): malformed #include");
        const std::string target = line.substr(open + 1, close - open - 1);
        std::filesystem::path found;
        std::error_code ec;
        for (const auto &base : {dir, root, root / "shader_families", root / "shader_features"})
            if (!base.empty() && std::filesystem::is_regular_file(base / target, ec))
            {
                found = base / target;
                break;
            }
        if (found.empty())
            throw Error(name + "(" + std::to_string(number) + "): include not found: " + target);
        const auto id = std::filesystem::weakly_canonical(found, ec).generic_string();
        if (seen.insert(id).second)
        {
            out += "#line 1 \"" + target + "\"\n";
            expand_includes(read_text_file(found), found.parent_path(), target, seen, out);
        }
        out += "#line " + std::to_string(number + 1) + " \"" + name + "\"\n";
    }
}
// name -> index of every `macro(name, index)` invocation (the #define lines have no numeric index and are skipped).
std::vector<std::pair<std::string, int>> macro_bindings(const std::string &source, std::string_view macro)
{
    std::vector<std::pair<std::string, int>> out;
    auto ident = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
    };
    for (size_t at = source.find(macro); at != std::string::npos; at = source.find(macro, at + 1))
    {
        if ((at && ident(source[at - 1])) || (at + macro.size() < source.size() && ident(source[at + macro.size()])))
            continue;
        size_t i = at + macro.size();
        auto skip = [&] {
            while (i < source.size() && std::isspace(static_cast<unsigned char>(source[i])))
                ++i;
        };
        skip();
        if (i >= source.size() || source[i++] != '(')
            continue;
        skip();
        const size_t n0 = i;
        while (i < source.size() && ident(source[i]))
            ++i;
        std::string name = source.substr(n0, i - n0);
        skip();
        if (name.empty() || i >= source.size() || source[i++] != ',')
            continue;
        skip();
        const size_t d0 = i;
        while (i < source.size() && std::isdigit(static_cast<unsigned char>(source[i])))
            ++i;
        if (i == d0)
            continue;
        const int index = std::stoi(source.substr(d0, i - d0));
        skip();
        if (i < source.size() && source[i] == ')')
            out.emplace_back(std::move(name), index);
    }
    return out;
}
void build_program(Gpu &g, const MaterialPreviewProgram &p, ProgramEntry &e)
{
    const auto root = designer_dir();
    if (root.empty())
        throw Error("engine/res/designer was not found next to RUT");
    // The parameter block (RUT_PARAM_REGISTER, reference prefix then design parameters, Composed::uber_defaults
    // layout) goes to the first constant buffer register the studio preamble does not declare.
    const std::string preamble = studio_source() + kSurfaceSource;
    std::set<int> taken;
    for (size_t at = preamble.find("register(b"); at != std::string::npos; at = preamble.find("register(b", at + 1))
        taken.insert(std::atoi(preamble.c_str() + at + 10));
    int params_register = 0;
    while (taken.count(params_register))
        ++params_register;
    std::set<std::string> seen;
    std::string body;
    expand_includes("#define RUT_PARAM_REGISTER b" + std::to_string(params_register) +
                        "\n#include \"rut_preview_surface.hlsl\"\n#line 1 \"surface\"\n" + p.hlsl,
                    root, "surface", seen, body);
    ensure_surface(g); // shared sampler and the studio surface helpers' compile check
    const std::string source = preamble + "\n#line 1 \"rut_preview\"\n" + body;
    const bool sm5 = g.device->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_0;
    auto vs = compile(source, "rut_preview_vs", sm5 ? "vs_5_0" : "vs_4_0");
    auto ps = compile(source, "rut_preview_ps", sm5 ? "ps_5_0" : "ps_4_0");
    auto layout = map_viewport_vertex_layout();
    const D3D11_INPUT_ELEMENT_DESC attributes[] = {layout[0], layout[3], layout[4]};
    hr_check(g.device->CreateInputLayout(attributes, 3, vs->GetBufferPointer(), vs->GetBufferSize(), &e.layout),
             "Designer preview layout");
    hr_check(g.device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &e.vs),
             "Designer preview VS");
    hr_check(g.device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &e.ps),
             "Designer preview PS");
    ComPtr<ID3D11ShaderReflection> reflect;
    hr_check(D3DReflect(ps->GetBufferPointer(), ps->GetBufferSize(), __uuidof(ID3D11ShaderReflection),
                        reinterpret_cast<void **>(reflect.GetAddressOf())), "Designer preview reflect");
    const auto textures = macro_bindings(body, "RUT_TEXTURE2D"), samplers = macro_bindings(body, "RUT_SAMPLER");
    D3D11_SHADER_DESC desc{};
    reflect->GetDesc(&desc);
    for (UINT r = 0; r < desc.BoundResources; ++r)
    {
        D3D11_SHADER_INPUT_BIND_DESC b{};
        if (FAILED(reflect->GetResourceBindingDesc(r, &b)) || !b.Name)
            continue;
        const std::string_view name = b.Name;
        auto bind = [&](const std::vector<std::pair<std::string, int>> &list, std::vector<ProgramSlot> &out) {
            for (const auto &[n, index] : list)
                if (n == name)
                {
                    out.push_back({index, b.BindPoint});
                    return;
                }
        };
        if (b.Type == D3D_SIT_TEXTURE)
            bind(textures, e.textures);
        else if (b.Type == D3D_SIT_SAMPLER)
            bind(samplers, e.samplers);
        else if (b.Type == D3D_SIT_CBUFFER && name != "$Globals" && b.BindPoint == UINT(params_register))
        {
            if (e.params_slot >= 0)
                throw Error("Surface declares parameters both in a block and as loose globals");
            D3D11_SHADER_BUFFER_DESC cd{};
            reflect->GetConstantBufferByName(b.Name)->GetDesc(&cd);
            e.params_slot = int(b.BindPoint);
            e.params_size = cd.Size;
        }
        else if (b.Type == D3D_SIT_CBUFFER && name == "$Globals")
        {
            if (e.params_slot >= 0)
                throw Error("Surface declares parameters both in a block and as loose globals");
            D3D11_SHADER_BUFFER_DESC cd{};
            auto *cb = reflect->GetConstantBufferByName("$Globals");
            cb->GetDesc(&cd);
            // The RUT_PARAM block is exactly $Globals: any other loose global would shift the caller's bytes.
            for (UINT v = 0; v < cd.Variables; ++v)
            {
                D3D11_SHADER_VARIABLE_DESC vd{};
                cb->GetVariableByIndex(v)->GetDesc(&vd);
                bool declared = false;
                for (size_t at = body.find("RUT_PARAM"); at != std::string::npos && !declared;
                     at = body.find("RUT_PARAM", at + 1))
                {
                    const auto close = body.find(')', at);
                    const auto args = body.substr(at, close == std::string::npos ? 0 : close - at);
                    const auto comma = args.rfind(',');
                    if (comma == std::string::npos)
                        continue;
                    auto arg = args.substr(comma + 1);
                    arg.erase(0, arg.find_first_not_of(" \t\r\n"));
                    arg.erase(arg.find_last_not_of(" \t\r\n") + 1);
                    declared = arg == vd.Name;
                }
                if (!declared)
                    throw Error(std::string("Surface global outside RUT_PARAM: ") + vd.Name);
            }
            e.params_slot = int(b.BindPoint);
            e.params_size = cd.Size;
        }
        else if (b.Type == D3D_SIT_CBUFFER && name == "RutPreviewFrame")
        {
            e.frame_slot = int(b.BindPoint);
            e.animated = true;
        }
        else if (b.Type == D3D_SIT_CBUFFER && name == "RutPreviewView")
            e.view_slot = int(b.BindPoint);
    }
    auto buffer = [&](UINT bytes, ComPtr<ID3D11Buffer> &out) {
        D3D11_BUFFER_DESC cb{};
        cb.Usage = D3D11_USAGE_DEFAULT;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cb.ByteWidth = (bytes + 15u) & ~15u;
        hr_check(g.device->CreateBuffer(&cb, nullptr, &out), "Designer preview constants");
    };
    if (e.params_slot >= 0 && e.params_size)
        buffer(e.params_size, e.params);
    if (e.frame_slot >= 0)
        buffer(16, e.frame);
    if (e.view_slot >= 0)
        buffer(16, e.view);
}
// Render thread. Compiles once per code (topology hash and source); a failed compile is kept with its error.
std::shared_ptr<ProgramEntry> program_entry(Service &s, Gpu &g, const MaterialPreviewProgram &p)
{
    const auto key = program_key(p);
    const int frame = ImGui::GetCurrentContext() ? ImGui::GetFrameCount() : 0;
    {
        std::lock_guard lock(s.mu);
        if (auto it = s.programs.find(key); it != s.programs.end())
        {
            it->second->last_frame = frame;
            return it->second;
        }
    }
    auto e = std::make_shared<ProgramEntry>();
    try
    {
        build_program(g, p, *e);
    }
    catch (const std::exception &x)
    {
        *e = ProgramEntry{};
        e->error = x.what();
    }
    e->last_frame = frame;
    std::lock_guard lock(s.mu);
    s.programs[key] = e;
    return e;
}
// Texture of a RUT_TEXTURE2D index: the in-memory image wins over a file of the same index.
void program_texture(const MaterialPreviewProgram &p, int index, std::shared_ptr<const ui::RgbaImage> &image,
                     const std::filesystem::path *&file)
{
    for (const auto &[i, img] : p.textures)
        if (i == index && img)
        {
            image = img;
            return;
        }
    for (const auto &[i, path] : p.texture_files)
        if (i == index && !path.empty())
        {
            file = &path;
            return;
        }
}
struct ProgramViews
{
    std::vector<std::pair<UINT, ComPtr<ID3D11ShaderResourceView>>> srv;
};
// Views for every reflected texture; Retry while a file decodes. Missing or failed textures stay unbound.
Step program_views(Service &s, Gpu &g, const ProgramEntry &e, const MaterialPreviewProgram &p, ProgramViews &out)
{
    static const std::filesystem::path none;
    bool waiting = false;
    for (const auto &t : e.textures)
    {
        std::shared_ptr<const ui::RgbaImage> image;
        const std::filesystem::path *file = nullptr;
        program_texture(p, t.index, image, file);
        if (!image && !file)
            continue;
        ComPtr<ID3D11ShaderResourceView> view;
        // Files: sampled through an sRGB view when the file stores sRGB; images: sampled as stored.
        const auto step = texture_view(s, g, file ? *file : none, image, !image, view, nullptr);
        if (step == Step::Retry)
            waiting = true;
        else if (step == Step::Done)
            out.srv.emplace_back(t.slot, std::move(view));
    }
    return waiting ? Step::Retry : Step::Done;
}
void draw_program(Gpu &g, ID3D11DeviceContext &ctx, const Mesh &mesh, ID3D11Buffer **cbs, const ProgramEntry &e,
                  const MaterialPreviewProgram &p, const ProgramViews &views, double time, bool flat)
{
    if (e.params)
    {
        std::vector<std::uint8_t> bytes((e.params_size + 15u) & ~15u, 0);
        std::memcpy(bytes.data(), p.constants.data(), std::min(bytes.size(), p.constants.size()));
        ctx.UpdateSubresource(e.params.Get(), 0, nullptr, bytes.data(), 0, 0);
    }
    if (e.frame)
    {
        const float frame[4] = {float(time), 0, 0, 0};
        ctx.UpdateSubresource(e.frame.Get(), 0, nullptr, frame, 0, 0);
    }
    if (e.view)
    {
        const float view[4] = {flat ? 1.f : 0.f, 0, 0, 0};
        ctx.UpdateSubresource(e.view.Get(), 0, nullptr, view, 0, 0);
    }
    UINT stride = sizeof(V), offset = 0;
    auto vb = mesh.vertices.Get();
    ctx.IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx.IASetInputLayout(e.layout.Get());
    ctx.IASetVertexBuffers(0, 1, &vb, &stride, &offset);
    ctx.VSSetShader(e.vs.Get(), nullptr, 0);
    ctx.VSSetConstantBuffers(0, 2, cbs);
    ctx.PSSetShader(e.ps.Get(), nullptr, 0);
    ctx.PSSetConstantBuffers(0, 2, cbs);
    ID3D11Buffer *no_surface = nullptr; // surfFlags3.y 0: designed code keeps the light of the sun and sky constants
    ctx.PSSetConstantBuffers(3, 1, &no_surface);
    if (e.params)
    {
        ID3D11Buffer *b = e.params.Get();
        ctx.PSSetConstantBuffers(UINT(e.params_slot), 1, &b);
    }
    if (e.frame)
    {
        ID3D11Buffer *b = e.frame.Get();
        ctx.PSSetConstantBuffers(UINT(e.frame_slot), 1, &b);
    }
    if (e.view)
    {
        ID3D11Buffer *b = e.view.Get();
        ctx.PSSetConstantBuffers(UINT(e.view_slot), 1, &b);
    }
    for (const auto &t : e.textures)
    {
        ID3D11ShaderResourceView *srv = nullptr;
        for (const auto &[slot, view] : views.srv)
            if (slot == t.slot)
                srv = view.Get();
        ctx.PSSetShaderResources(t.slot, 1, &srv);
    }
    ID3D11SamplerState *smp = g.surface_sampler.Get();
    for (const auto &t : e.samplers)
        ctx.PSSetSamplers(t.slot, 1, &smp);
    ctx.OMSetDepthStencilState(g.depth_opaque.Get(), 0);
    ctx.Draw(mesh.count, 0);
}

// A game material binding draws through its original game PS when it has one for the colour pass.
bool native_drawable(const ModelMaterialBinding &b)
{
    return b.native && !b.depth_only && !b.shadow_only;
}
// GPU fallback for bindings the game PS cannot draw on a studio mesh (no colour-pass PS, or game vertex stages
// that do not bind, e.g. particle families): the binding's own role textures through the studio surface shader,
// with the material's blend state and the family's lighting trait. Roles come from the binding (albedo 0,
// normal 1, emissive 2, gloss 3).
void draw_binding_surface(Gpu &g, ID3D11DeviceContext &ctx, const Mesh &mesh, ID3D11Buffer **cbs,
                          const ModelMaterialBinding &b, UINT first, UINT count, bool shadow_ok)
{
    SurfaceViews views;
    views.srv[kSurfaceAlbedo] = b.texture_hold(0);
    if (!views.srv[kSurfaceAlbedo])
        views.srv[kSurfaceAlbedo] = b.texture_hold(2);
    views.srv[kSurfaceNormal] = b.texture_hold(1);
    views.srv[kSurfaceGloss] = b.texture_hold(3);
    MaterialPreviewSurface f;
    const auto *family = material_shader_family(b.shader_family);
    f.flat = family && family->unlit;
    ctx.IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx.HSSetShader(nullptr, nullptr, 0);
    ctx.DSSetShader(nullptr, nullptr, 0);
    ctx.GSSetShader(nullptr, nullptr, 0);
    ctx.RSSetState(g.raster.Get());
    const bool translucent = b.transparent || b.additive;
    if (translucent)
        b.bind_blend(&ctx);
    else
        ctx.OMSetBlendState(nullptr, nullptr, 0xffffffff);
    g.shadow->bind_receiver(shadow_ok);
    draw_surface(g, ctx, mesh, cbs, views, f, false, first, count, translucent ? g.depth_transparent.Get() : nullptr);
}

// Live views not drawn for a while release their targets; surface textures unused for the idle period are dropped.
void prune_live(Service &s, int frame)
{
    std::vector<std::shared_ptr<LiveView>> views;
    std::vector<std::shared_ptr<SurfaceTexture>> textures; // released after the lock
    std::vector<std::shared_ptr<ProgramEntry>> programs;
    std::lock_guard lock(s.mu);
    for (auto it = s.live_views.begin(); it != s.live_views.end();)
        if (frame - it->second->last_frame > kIdleFrames / 10)
        {
            views.push_back(std::move(it->second));
            it = s.live_views.erase(it);
        }
        else
            ++it;
    for (auto it = s.surface_textures.begin(); it != s.surface_textures.end();)
        if (frame - it->second->last_frame > kIdleFrames && it->second->state != SurfaceTexture::State::Loading)
        {
            textures.push_back(std::move(it->second));
            it = s.surface_textures.erase(it);
        }
        else
            ++it;
    for (auto it = s.programs.begin(); it != s.programs.end();)
        if (frame - it->second->last_frame > kIdleFrames)
        {
            programs.push_back(std::move(it->second));
            it = s.programs.erase(it);
        }
        else
            ++it;
}
// Caller holds s.mu.
std::uint64_t live_bytes(const Service &s)
{
    std::uint64_t b = 0;
    for (const auto &[k, v] : s.live_views)
    {
        b += v->targets.bytes;
        for (const auto &i : v->studio)
            b += i.bytes();
    }
    for (const auto &[k, t] : s.surface_textures)
        b += t->bytes;
    return b;
}
