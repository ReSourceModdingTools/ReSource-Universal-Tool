namespace native_rui_preview
{

struct CompositePipeline
{
    Microsoft::WRL::ComPtr<ID3D11PixelShader> shader;
    Microsoft::WRL::ComPtr<ID3D11Buffer> constants;
    Microsoft::WRL::ComPtr<ID3D11BlendState> addBlend, nativeBlend;

    explicit CompositePipeline(ID3D11Device *device)
    {
        constexpr char shaderSource[] = R"hlsl(
Texture2D image : register(t0);
Texture2D mask : register(t1);
SamplerState linearClamp : register(s0);
cbuffer Composite : register(b1) {
    float4 imageRect;
    float4 maskRect;
    uint useMask;
    uint useEllipse;
    uint useClip;
    float fontContour;
    float4 clipOriginAndX;
    float4 clipY;
    float4 imageSourceCuts, imageDestCuts;
    float4 maskSourceCuts, maskDestCuts;
    float4 imageClip;
    float4 maskTransform;
    float4 imageIntensity;
};
float3 fromDisplay(float3 color) {
    return lerp(color / 12.92, pow((color + 0.055) / 1.055, 2.4), step(0.04045, color));
}
float3 toDisplay(float3 color) {
    color = saturate(color);
    return lerp(color * 12.92, 1.055 * pow(color, 1.0 / 2.4) - 0.055, step(0.0031308, color));
}
float stretchAxis(float position, float first, float last, float destFirst, float destLast) {
    if (destFirst > 0 && position < destFirst) return first * position / destFirst;
    if (destLast > 0 && position > 1 - destLast) return 1 - last * (1 - position) / destLast;
    return first + (1 - first - last) * saturate((position - destFirst) / max(0.00001, 1 - destFirst - destLast));
}
float2 stretchUv(float2 local, float4 source, float4 dest) {
    return float2(stretchAxis(local.x, source.x, source.z, dest.x, dest.z),
        stretchAxis(local.y, source.y, source.w, dest.y, dest.w));
}
// imageIntensity.z = 1: native RUI output (ui_rgdu): rgb * alpha, alpha * style blend factor (.y),
// composited ONE / INV_SRC_ALPHA.
float4 nativeOutput(float4 pixel) {
    return imageIntensity.z > 0 ? float4(pixel.rgb * pixel.a, pixel.a * imageIntensity.y) : pixel;
}
float4 main(float4 position : SV_Position, float4 color : COLOR0, float2 uv : TEXCOORD0) : SV_Target {
    if (fontContour > 0) {
        float distance = image.Sample(linearClamp, uv).r;
        float coverage = saturate((distance - fontContour) / max(fwidth(distance), 1.0 / 255.0) + 0.5);
        return nativeOutput(float4(toDisplay(color.rgb), color.a * coverage));
    }
    float2 local = (uv - imageRect.xy) / (imageRect.zw - imageRect.xy);
    clip(min(local - imageClip.xy, imageClip.zw - local));
    if (useClip) {
        float2 inClip = clipOriginAndX.xy + local.x * clipOriginAndX.zw + local.y * clipY.xy;
        clip(min(inClip, 1 - inClip));
    }
    float2 imageUv = lerp(imageRect.xy, imageRect.zw, stretchUv(local, imageSourceCuts, imageDestCuts));
    float4 sampled = image.Sample(linearClamp, imageUv);
    float alpha = color.a;
    if (imageIntensity.x > 1)
        alpha = min(1.0, alpha * imageIntensity.x);
    float4 pixel = float4(toDisplay(fromDisplay(sampled.rgb) * color.rgb), sampled.a * alpha);
    if (useMask) {
        float2 maskLocal = local * maskTransform.xy + maskTransform.zw;
        maskLocal = lerp(saturate(maskLocal), frac(maskLocal), step(1.001, maskTransform.xy));
        float2 maskUv = lerp(maskRect.xy, maskRect.zw, stretchUv(maskLocal, maskSourceCuts, maskDestCuts));
        float4 maskPixel = mask.Sample(linearClamp, maskUv);
        // Native RUI atlases can store coverage in RGB with opaque alpha.
        pixel.a *= useMask == 2 ? maskPixel.r * maskPixel.a : maskPixel.a;
    }
    if (useEllipse) {
        float distanceFromCenter = length(local * 2 - 1);
        float edge = max(fwidth(distanceFromCenter), 0.0001);
        pixel.a *= saturate((1 - distanceFromCenter) / edge + 0.5);
    }
    return nativeOutput(pixel);
}
)hlsl";
        Microsoft::WRL::ComPtr<ID3DBlob> code;
        if (!device ||
            FAILED(rsr::compile_shader_cached(shaderSource, sizeof(shaderSource) - 1, nullptr, nullptr, nullptr, "main", "ps_4_0",
                              D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, nullptr)) ||
            FAILED(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader)))
            throw Error("Cannot create the RUI compositing shader");
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = sizeof(Parameters);
        desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        if (FAILED(device->CreateBuffer(&desc, nullptr, &constants)))
            throw Error("Cannot create RUI compositing constants");
        D3D11_BLEND_DESC blend{};
        auto &target = blend.RenderTarget[0];
        target.BlendEnable = TRUE;
        target.SrcBlend = D3D11_BLEND_SRC_ALPHA;
        target.DestBlend = D3D11_BLEND_ONE;
        target.BlendOp = D3D11_BLEND_OP_ADD;
        target.SrcBlendAlpha = D3D11_BLEND_ZERO;
        target.DestBlendAlpha = D3D11_BLEND_ONE;
        target.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        target.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (FAILED(device->CreateBlendState(&blend, &addBlend)))
            throw Error("Cannot create the additive RUI preview blend state");
        // ui_rgdu material blend state 0xf0100286: RGB ONE / INV_SRC_ALPHA (premultiplied).
        target.SrcBlend = D3D11_BLEND_ONE;
        target.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        target.SrcBlendAlpha = D3D11_BLEND_ONE;
        target.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        if (FAILED(device->CreateBlendState(&blend, &nativeBlend)))
            throw Error("Cannot create the native RUI preview blend state");
    }

    struct Parameters
    {
        std::array<float, 4> image{}, mask{};
        std::uint32_t useMask = 0, useEllipse = 0, useClip = 0;
        float fontContour = 0.f;
        std::array<float, 4> clipOriginAndX{}, clipY{};
        std::array<float, 4> imageSourceCuts{}, imageDestCuts{}, maskSourceCuts{}, maskDestCuts{};
        std::array<float, 4> imageClip{0.f, 0.f, 1.f, 1.f};
        std::array<float, 4> maskTransform{1.f, 1.f, 0.f, 0.f};
        std::array<float, 4> imageIntensity{1.f, 0.f, 0.f, 0.f};
    };

    struct Draw
    {
        ID3D11PixelShader *shader;
        ID3D11Buffer *constants;
        ID3D11ShaderResourceView *mask;
        ID3D11BlendState *blend;
        Parameters parameters;
    };

    static void bind(const ImDrawList *, const ImDrawCmd *cmd)
    {
        Draw draw{};
        std::memcpy(&draw, cmd->UserCallbackData, sizeof(draw));
        auto *state = static_cast<ImGui_ImplDX11_RenderState *>(ImGui::GetPlatformIO().Renderer_RenderState);
        if (!state)
            return;
        auto *context = state->DeviceContext;
        context->UpdateSubresource(draw.constants, 0, nullptr, &draw.parameters, 0, 0);
        context->PSSetConstantBuffers(1, 1, &draw.constants);
        context->PSSetShaderResources(1, 1, &draw.mask);
        context->PSSetShader(draw.shader, nullptr, 0);
        if (draw.blend)
            context->OMSetBlendState(draw.blend, nullptr, UINT_MAX);
    }

    static void unbind(const ImDrawList *, const ImDrawCmd *)
    {
        auto *state = static_cast<ImGui_ImplDX11_RenderState *>(ImGui::GetPlatformIO().Renderer_RenderState);
        if (!state)
            return;
        ID3D11Buffer *buffer = nullptr;
        ID3D11ShaderResourceView *resource = nullptr;
        state->DeviceContext->PSSetConstantBuffers(1, 1, &buffer);
        state->DeviceContext->PSSetShaderResources(1, 1, &resource);
    }

    static std::array<float, 4> uv(const UiQuad &image)
    {
        return {image.uv0[0], image.uv0[1], image.uv1[0], image.uv1[1]};
    }

    static void stretch(const UiQuad &image, ImVec2 pixels, std::array<float, 4> &source,
                        std::array<float, 4> &destination)
    {
        const auto &cuts = image.slices;
        if (cuts[4] <= 0.f || cuts[5] <= 0.f)
            return;
        const auto width = std::max({pixels.x * cuts[4], cuts[6], cuts[0] + cuts[2]});
        const auto height = std::max({pixels.y * cuts[5], cuts[7], cuts[1] + cuts[3]});
        if (width <= 0.f || height <= 0.f)
            return;
        source = {cuts[0], cuts[1], cuts[2], cuts[3]};
        destination = {cuts[0] / width, cuts[1] / height, cuts[2] / width, cuts[3] / height};
    }

    bool begin(ImDrawList &painter, const Sprite &sprite, const Sprite *mask, bool ellipse, const Frame &frame,
               const std::optional<Frame> &clipFrame, float fontContour = 0.f, ImVec2 pixels = {},
               std::array<float, 4> imageClip = {0.f, 0.f, 1.f, 1.f}, bool nativeMask = false,
               std::array<float, 4> maskTransform = {1.f, 1.f, 0.f, 0.f}, float intensity = 1.f,
               bool additive = false, float styleBlend = 1.f) const
    {
        // The additive preview stays an explicit opt-in; otherwise the native ui_rgdu output and blend apply.
        Draw draw{shader.Get(),
                  constants.Get(),
                  mask ? mask->atlas->view.Get() : nullptr,
                  additive ? addBlend.Get() : nativeBlend.Get(),
                  {}};
        draw.parameters.imageIntensity[1] = styleBlend;
        draw.parameters.imageIntensity[2] = additive ? 0.f : 1.f;
        draw.parameters.image = uv(sprite.image);
        draw.parameters.useEllipse = ellipse;
        draw.parameters.imageClip = imageClip;
        draw.parameters.maskTransform = maskTransform;
        draw.parameters.imageIntensity[0] = intensity;
        draw.parameters.fontContour = fontContour;
        stretch(sprite.image, pixels, draw.parameters.imageSourceCuts, draw.parameters.imageDestCuts);
        if (mask)
        {
            const auto format = mask->atlas->format;
            draw.parameters.useMask = nativeMask || format == DXGI_FORMAT_BC4_UNORM ||
                                              format == DXGI_FORMAT_BC4_SNORM || format == DXGI_FORMAT_R8_UNORM ||
                                              format == DXGI_FORMAT_R16_UNORM
                                          ? 2
                                          : 1;
            draw.parameters.mask = uv(mask->image);
            stretch(mask->image, pixels, draw.parameters.maskSourceCuts, draw.parameters.maskDestCuts);
        }
        if (clipFrame)
        {
            const auto &clip = *clipFrame;
            const auto determinant = clip.x.x * clip.y.y - clip.x.y * clip.y.x;
            if (!std::isfinite(determinant) || determinant == 0.f)
                return false;
            const auto inverse = [&](ImVec2 axis) {
                return ImVec2{(axis.x * clip.y.y - axis.y * clip.y.x) / determinant,
                              (clip.x.x * axis.y - clip.x.y * axis.x) / determinant};
            };
            const auto origin = inverse(minus(frame.origin, clip.origin));
            const auto x = inverse(frame.x);
            const auto y = inverse(frame.y);
            draw.parameters.useClip = true;
            draw.parameters.clipOriginAndX = {origin.x, origin.y, x.x, x.y};
            draw.parameters.clipY = {y.x, y.y, 0.f, 0.f};
        }
        painter.AddCallback(bind, &draw, sizeof(draw));
        return true;
    }

    static void end(ImDrawList &painter)
    {
        painter.AddCallback(unbind, nullptr);
        painter.AddCallback(ImDrawCallback_ResetRenderState, nullptr);
    }
};

// Area a RUI draws in, in 0..1 canvas space.
struct ContentBounds
{
    ImVec2 low{FLT_MAX, FLT_MAX}, high{-FLT_MAX, -FLT_MAX};

    static bool valid(ImVec2 a, ImVec2 b) { return b.x > a.x && b.y > a.y; }
    bool any() const { return valid(low, high); }
    void include(ImVec2 a, ImVec2 b)
    {
        low = {std::min(low.x, a.x), std::min(low.y, a.y)};
        high = {std::max(high.x, b.x), std::max(high.y, b.y)};
    }
    std::pair<ImVec2, ImVec2> area() const
    {
        return any() ? std::pair{low, high} : std::pair{ImVec2{0.f, 0.f}, ImVec2{1.f, 1.f}};
    }
};

// The live stage. RUIs draw into their own target at the stage's pixel size, in draw order, with the native
// blend; whatever the editor adds (reference image, zoom, checkerboard) is applied when that target is
// presented, so it can never change a RUI pixel. Stills and video read the same target.
struct StageTarget
{
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture, staging;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
    unsigned width = 0, height = 0;
    bool measuring = false; // a copy for measure() is on its way

    // It holds display-encoded colour. RUI jobs write it through an sRGB view, as they write the game's
    // R8G8B8A8_UNORM_SRGB target, so they blend in linear light; the interface uses the plain view.
    static constexpr DXGI_FORMAT storage = DXGI_FORMAT_R8G8B8A8_TYPELESS, format = DXGI_FORMAT_R8G8B8A8_UNORM;

    void resize(ID3D11Device *device, unsigned w, unsigned h)
    {
        if (texture && w == width && h == height)
            return;
        *this = {};
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = w;
        desc.Height = h;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = storage;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        auto readback = desc;
        readback.BindFlags = 0;
        readback.Usage = D3D11_USAGE_STAGING;
        readback.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        const CD3D11_RENDER_TARGET_VIEW_DESC drawn(D3D11_RTV_DIMENSION_TEXTURE2D, format);
        const CD3D11_SHADER_RESOURCE_VIEW_DESC shown(D3D11_SRV_DIMENSION_TEXTURE2D, format, 0, 1);
        if (!device || FAILED(device->CreateTexture2D(&desc, nullptr, &texture)) ||
            FAILED(device->CreateTexture2D(&readback, nullptr, &staging)) ||
            FAILED(device->CreateRenderTargetView(texture.Get(), &drawn, &target)) ||
            FAILED(device->CreateShaderResourceView(texture.Get(), &shown, &view)))
        {
            *this = {};
            throw Error("Cannot create a " + std::to_string(w) + " x " + std::to_string(h) + " RUI stage");
        }
        width = w;
        height = h;
    }

    // `corner` is the point of the list shown at the target's top left.
    void render(ID3D11Device *device, ImDrawList &list, const std::array<float, 4> &clear, ImVec2 corner = {})
    {
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
        device->GetImmediateContext(&context);
        std::array<ID3D11RenderTargetView *, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT> targets{};
        ID3D11DepthStencilView *depth = nullptr;
        context->OMGetRenderTargets(UINT(targets.size()), targets.data(), &depth);
        context->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
        context->ClearRenderTargetView(target.Get(), clear.data());
        ImDrawData data;
        data.Valid = true;
        data.DisplayPos = corner;
        data.DisplaySize = {float(width), float(height)};
        data.FramebufferScale = {1.f, 1.f};
        // The atlas can be made or grow during a frame; the platform list only learns of that when the frame ends.
        data.Textures = &ImGui::GetIO().Fonts->TexList;
        data.AddDrawList(&list);
        ImGui_ImplDX11_RenderDrawData(&data);
        context->OMSetRenderTargets(UINT(targets.size()), targets.data(), depth);
        for (auto *bound : targets)
            if (bound)
                bound->Release();
        if (depth)
            depth->Release();
    }

    // Starts measuring what was drawn over a transparent clear; measure() takes the answer without stalling the GPU.
    void begin_measure(ID3D11Device *device)
    {
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
        device->GetImmediateContext(&context);
        context->CopyResource(staging.Get(), texture.Get());
        measuring = true;
    }

    // Grows `bounds` by every pixel that was drawn. False while the copy is still on its way.
    bool measure(ID3D11Device *device, ContentBounds &bounds, bool wait)
    {
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
        device->GetImmediateContext(&context);
        D3D11_MAPPED_SUBRESOURCE map{};
        const auto result =
            context->Map(staging.Get(), 0, D3D11_MAP_READ, wait ? 0u : UINT(D3D11_MAP_FLAG_DO_NOT_WAIT), &map);
        if (result == DXGI_ERROR_WAS_STILL_DRAWING)
            return false;
        measuring = false;
        if (FAILED(result))
            throw Error("Cannot read the RUI stage");
        unsigned left = width, right = 0, top = height, bottom = 0;
        if (bounds.any())
        {
            left = unsigned(std::lround(bounds.low.x * float(width)));
            right = unsigned(std::lround(bounds.high.x * float(width)));
            top = unsigned(std::lround(bounds.low.y * float(height)));
            bottom = unsigned(std::lround(bounds.high.y * float(height)));
        }
        const auto drawn = [](std::uint32_t pixel) { return pixel != 0; };
        for (unsigned y = 0; y < height; ++y)
        {
            const auto *row = reinterpret_cast<const std::uint32_t *>(static_cast<const std::uint8_t *>(map.pData) +
                                                                      std::size_t(y) * map.RowPitch);
            if (!row[0] && !std::memcmp(row, row + 1, std::size_t(width - 1) * sizeof(*row)))
                continue; // nothing drawn on this row
            top = std::min(top, y);
            bottom = std::max(bottom, y + 1);
            left = unsigned(std::find_if(row, row + left, drawn) - row);
            for (unsigned x = width; x > right; --x)
                if (drawn(row[x - 1]))
                    right = x;
        }
        context->Unmap(staging.Get(), 0);
        if (right > left && bottom > top)
            bounds.include({float(left) / float(width), float(top) / float(height)},
                           {float(right) / float(width), float(bottom) / float(height)});
        return true;
    }

    // The texels as they are, premultiplied, top row first: what the last copy to `staging` holds. Empty while that
    // copy is still on its way.
    Bytes texels(ID3D11Device *device, bool wait) const
    {
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
        device->GetImmediateContext(&context);
        D3D11_MAPPED_SUBRESOURCE map{};
        const auto result =
            context->Map(staging.Get(), 0, D3D11_MAP_READ, wait ? 0u : UINT(D3D11_MAP_FLAG_DO_NOT_WAIT), &map);
        if (result == DXGI_ERROR_WAS_STILL_DRAWING)
            return {};
        if (FAILED(result))
            throw Error("Cannot read the RUI stage");
        Bytes out(std::size_t(width) * height * 4);
        for (unsigned y = 0; y < height; ++y)
            std::memcpy(out.data() + std::size_t(y) * width * 4,
                        static_cast<const std::uint8_t *>(map.pData) + std::size_t(y) * map.RowPitch,
                        std::size_t(width) * 4);
        context->Unmap(staging.Get(), 0);
        return out;
    }

    // Straight-alpha pixels, top row first.
    Bytes pixels(ID3D11Device *device) const
    {
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
        device->GetImmediateContext(&context);
        context->CopyResource(staging.Get(), texture.Get());
        auto out = texels(device, true);
        // Colour was multiplied by alpha in linear light, so it is divided there too.
        static const auto decoded = [] {
            std::array<float, 256> table{};
            for (unsigned i = 0; i < table.size(); ++i)
            {
                const float c = float(i) / 255.f;
                table[i] = c <= .04045f ? c / 12.92f : std::pow((c + .055f) / 1.055f, 2.4f);
            }
            return table;
        }();
        const auto encoded = [](float c) {
            c = std::min(c, 1.f);
            return std::uint8_t(std::lround(
                255.f * (c <= .0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.f / 2.4f) - .055f)));
        };
        for (std::size_t i = 0; i < out.size(); i += 4)
        {
            // Light added without coverage has more colour than its alpha can hold, so alpha rises to hold it.
            const float light = decoded[std::max({out[i], out[i + 1], out[i + 2]})] * 255.f;
            const unsigned alpha = std::max(unsigned(out[i + 3]), unsigned(std::ceil(light)));
            out[i + 3] = std::uint8_t(alpha);
            if (alpha == 0 || alpha == 255)
                continue;
            for (unsigned c = 0; c < 3; ++c)
                out[i + c] = encoded(decoded[out[i + c]] * 255.f / float(alpha));
        }
        return out;
    }
};

// Shows the premultiplied stage target on the canvas, or its difference from a reference image. Light that a RUI adds
// without covering anything has no alpha, so ImGui's own straight-alpha blend would drop it.
struct StagePresenter
{
    struct Parameters
    {
        std::array<float, 4> referenceRect{0.f, 0.f, 1.f, 1.f}; // reference area in stage 0..1 space
        float difference = 0.f, gain = 1.f, padding[2]{};
    };
    struct Draw
    {
        ID3D11PixelShader *shader;
        ID3D11Buffer *constants;
        ID3D11ShaderResourceView *reference;
        ID3D11BlendState *blend;
        Parameters parameters;
    };
    Microsoft::WRL::ComPtr<ID3D11PixelShader> shader;
    Microsoft::WRL::ComPtr<ID3D11Buffer> constants;
    Microsoft::WRL::ComPtr<ID3D11BlendState> blend;

    explicit StagePresenter(ID3D11Device *device)
    {
        constexpr char source[] = R"hlsl(
Texture2D stage : register(t0);
Texture2D reference : register(t1);
SamplerState linearClamp : register(s0);
cbuffer Present : register(b1) { float4 referenceRect; float difference; float gain; float2 unused; };
float4 main(float4 position : SV_Position, float4 color : COLOR0, float2 uv : TEXCOORD0) : SV_Target {
    float4 pixel = stage.Sample(linearClamp, uv);
    if (difference <= 0) return pixel * float4(color.rgb * color.a, color.a);
    float2 at = (uv - referenceRect.xy) / referenceRect.zw;
    float4 other = reference.Sample(linearClamp, at);
    bool outside = any(at < 0) || any(at > 1);
    return outside ? float4(0, 0, 0, 1) : float4(saturate(abs(pixel.rgb - other.rgb * other.a) * gain), 1);
}
)hlsl";
        Microsoft::WRL::ComPtr<ID3DBlob> code;
        D3D11_BUFFER_DESC buffer{};
        buffer.ByteWidth = sizeof(Parameters);
        buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        D3D11_BLEND_DESC desc{};
        auto &target = desc.RenderTarget[0];
        target.BlendEnable = TRUE;
        target.SrcBlend = target.SrcBlendAlpha = D3D11_BLEND_ONE;
        target.DestBlend = target.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        target.BlendOp = target.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        target.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (!device ||
            FAILED(rsr::compile_shader_cached(source, sizeof(source) - 1, nullptr, nullptr, nullptr, "main", "ps_4_0",
                              D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, nullptr)) ||
            FAILED(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader)) ||
            FAILED(device->CreateBuffer(&buffer, nullptr, &constants)) ||
            FAILED(device->CreateBlendState(&desc, &blend)))
            throw Error("Cannot create the RUI stage presenter");
    }

    static void bind(const ImDrawList *, const ImDrawCmd *cmd)
    {
        Draw draw{};
        std::memcpy(&draw, cmd->UserCallbackData, sizeof(draw));
        auto *state = static_cast<ImGui_ImplDX11_RenderState *>(ImGui::GetPlatformIO().Renderer_RenderState);
        if (!state)
            return;
        auto *context = state->DeviceContext;
        context->UpdateSubresource(draw.constants, 0, nullptr, &draw.parameters, 0, 0);
        context->PSSetConstantBuffers(1, 1, &draw.constants);
        context->PSSetShaderResources(1, 1, &draw.reference);
        context->PSSetShader(draw.shader, nullptr, 0);
        context->OMSetBlendState(draw.blend, nullptr, UINT_MAX);
    }

    // Between begin and CompositePipeline::end, images of a stage's view can be drawn in any shape.
    void begin(ImDrawList &painter, ID3D11ShaderResourceView *reference = nullptr,
               const Parameters &parameters = {}) const
    {
        const Draw command{shader.Get(), constants.Get(), reference, blend.Get(), parameters};
        painter.AddCallback(bind, const_cast<Draw *>(&command), sizeof(command));
    }

    void draw(ImDrawList &painter, const StageTarget &stage, ImVec2 origin, ImVec2 end,
              ID3D11ShaderResourceView *reference = nullptr, const Parameters &parameters = {}) const
    {
        begin(painter, reference, parameters);
        painter.AddImage(reinterpret_cast<ImTextureID>(stage.view.Get()), origin, end);
        CompositePipeline::end(painter);
    }
};

// Encodes captured stage frames on its own thread: H.264 in MP4, or numbered lossless PNG files.
struct CaptureWriter
{
    std::mutex guard;
    std::condition_variable changed;
    std::optional<Bytes> waiting;
    std::string error;
    bool closing = false, finished = false, busy = false;
    std::atomic_bool cancelled{false};
    fs::path path;
    unsigned width, height;
    double rate;
    bool video;
    int quality;
    std::thread worker;

    CaptureWriter(fs::path file, unsigned w, unsigned h, double framesPerSecond, bool asVideo, int videoQuality)
        : path(std::move(file)), width(w), height(h), rate(framesPerSecond), video(asVideo), quality(videoQuality),
          worker([this] { run(); })
    {
    }
    ~CaptureWriter()
    {
        cancel();
        worker.join();
    }
    void cancel()
    {
        std::scoped_lock lock(guard);
        if (!finished)
            cancelled = closing = true;
        changed.notify_all();
    }
    void close()
    {
        std::scoped_lock lock(guard);
        closing = true;
        changed.notify_all();
    }
    bool ready()
    {
        std::scoped_lock lock(guard);
        return !waiting && !busy && !closing && !finished;
    }
    bool ended(std::string &problem)
    {
        std::scoped_lock lock(guard);
        problem = error;
        return finished;
    }
    void submit(Bytes frame)
    {
        std::scoped_lock lock(guard);
        waiting = std::move(frame);
        changed.notify_all();
    }

    static void check(HRESULT result, const char *step)
    {
        if (SUCCEEDED(result))
            return;
        char code[16];
        std::snprintf(code, sizeof code, "0x%08lX", static_cast<unsigned long>(result));
        throw Error(std::string("Video capture could not ") + step + " (" + code +
                    "). Capture a PNG sequence instead.");
    }

    // H.264 stores 4:2:0 colour, so odd sizes gain one repeated edge pixel.
    unsigned encodedWidth() const { return width + (width & 1); }
    unsigned encodedHeight() const { return height + (height & 1); }

    void open(Microsoft::WRL::ComPtr<IMFSinkWriter> &writer, DWORD &stream) const
    {
        check(MFCreateSinkWriterFromURL(path.c_str(), nullptr, nullptr, &writer), "create the MP4 file");
        const auto type = [&](const GUID &format) {
            Microsoft::WRL::ComPtr<IMFMediaType> media;
            check(MFCreateMediaType(&media), "describe the video");
            media->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            media->SetGUID(MF_MT_SUBTYPE, format);
            media->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
            media->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
            MFSetAttributeSize(media.Get(), MF_MT_FRAME_SIZE, encodedWidth(), encodedHeight());
            MFSetAttributeRatio(media.Get(), MF_MT_FRAME_RATE, UINT32(std::lround(rate * 1000.)), 1000);
            MFSetAttributeRatio(media.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
            return media;
        };
        const auto encoded = type(MFVideoFormat_H264);
        encoded->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
        encoded->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
        encoded->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
        // The container wants an average; quality rate control below decides the real size.
        encoded->SetUINT32(MF_MT_AVG_BITRATE,
                           UINT32(std::min(double(std::numeric_limits<UINT32>::max()),
                                           std::max(1., double(encodedWidth()) * encodedHeight() * rate))));
        check(writer->AddStream(encoded.Get(), &stream), "use this size and frame rate");
        const auto raw = type(MFVideoFormat_RGB32);
        raw->SetUINT32(MF_MT_DEFAULT_STRIDE, encodedWidth() * 4);
        raw->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_0_255);
        Microsoft::WRL::ComPtr<IMFAttributes> settings;
        check(MFCreateAttributes(&settings, 2), "configure the encoder");
        settings->SetUINT32(CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_Quality);
        settings->SetUINT32(CODECAPI_AVEncCommonQuality, UINT32(quality));
        check(writer->SetInputMediaType(stream, raw.Get(), settings.Get()), "start the encoder");
        check(writer->BeginWriting(), "start writing");
    }

    void add(IMFSinkWriter *writer, DWORD stream, const Bytes &frame, std::uint64_t index) const
    {
        const auto w = encodedWidth(), h = encodedHeight();
        Microsoft::WRL::ComPtr<IMFMediaBuffer> buffer;
        check(MFCreateMemoryBuffer(w * h * 4, &buffer), "allocate a frame");
        BYTE *to = nullptr;
        check(buffer->Lock(&to, nullptr, nullptr), "lock a frame");
        for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < w; ++x, to += 4)
            {
                const auto *from =
                    frame.data() + (std::size_t(std::min(y, height - 1)) * width + std::min(x, width - 1)) * 4;
                to[0] = from[2];
                to[1] = from[1];
                to[2] = from[0];
                to[3] = 255;
            }
        buffer->Unlock();
        buffer->SetCurrentLength(w * h * 4);
        Microsoft::WRL::ComPtr<IMFSample> sample;
        check(MFCreateSample(&sample), "create a frame");
        sample->AddBuffer(buffer.Get());
        const auto at = [&](std::uint64_t i) { return LONGLONG(std::llround(double(i) * 1e7 / rate)); };
        sample->SetSampleTime(at(index));
        sample->SetSampleDuration(at(index + 1) - at(index));
        check(writer->WriteSample(stream, sample.Get()), "encode a frame");
    }

    void run()
    {
        const auto com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const auto media = video ? MFStartup(MF_VERSION, MFSTARTUP_LITE) : E_NOTIMPL;
        std::string problem;
        std::vector<fs::path> written;
        rsr::job_log::Job log("reinterface", "capture " + path_text(path.filename()), &cancelled);
        std::optional<rsr::job_log::Item> capture(std::in_place, video ? "video" : "frames", path_text(path, false));
        try
        {
            Microsoft::WRL::ComPtr<IMFSinkWriter> writer;
            DWORD stream = 0;
            if (video)
            {
                check(media, "start Media Foundation");
                written.push_back(path);
                open(writer, stream);
            }
            for (std::uint64_t index = 0;; ++index)
            {
                Bytes frame;
                {
                    std::unique_lock lock(guard);
                    busy = false;
                    changed.wait(lock, [&] { return waiting || closing; });
                    if (cancelled || !waiting)
                        break;
                    frame = std::move(*waiting);
                    waiting.reset();
                    busy = true;
                }
                rsr::job_log::beat();
                if (video)
                {
                    add(writer.Get(), stream, frame, index);
                    continue;
                }
                auto number = std::to_string(index);
                number.insert(0, number.size() < 6 ? 6 - number.size() : 0, '0');
                auto file = path;
                file.replace_filename(path.stem().wstring() + L"_" + wide(number) + L".png");
                if (fs::exists(file)) // the save dialog only asked about the base name
                    throw Error(path_text(file, false) + " already exists. Choose another name.");
                written.push_back(file);
                save_png(file, width, height, frame);
            }
            if (writer && !cancelled)
                check(writer->Finalize(), "finish the MP4 file");
        }
        catch (const std::exception &cause)
        {
            problem = cause.what();
            capture->fail(problem);
            log.fail(problem);
        }
        capture.reset();
        if (cancelled) // an abandoned capture leaves none of its own files behind
            for (const auto &file : written)
            {
                std::error_code ignored;
                fs::remove(file, ignored);
            }
        if (SUCCEEDED(media))
            MFShutdown();
        if (SUCCEEDED(com))
            CoUninitialize();
        std::scoped_lock lock(guard);
        error = std::move(problem);
        finished = true;
    }

    static void save_png(const fs::path &file, unsigned w, unsigned h, const Bytes &rgba)
    {
        const auto png = encode_texture_png(w, h, rgba);
        std::ofstream output(file, std::ios::binary);
        output.write(reinterpret_cast<const char *>(png.data()), std::streamsize(png.size()));
        if (!output.flush())
            throw Error("Could not write " + path_text(file, false));
    }
};

struct PlaybackMark
{
    double time;
    std::string label;
    ImU32 color;
};

struct Playback
{
    double time = 0., length = 5., speed = 1., rate = 60.;
    bool playing = false, reverse = false, loop = true;

    long long frame() const { return std::llround(std::floor(time * rate + 1e-4)); }
    void seek(double to) { time = std::max(0., to); }
    void step(int frames)
    {
        playing = false;
        seek(double(frame() + frames) / rate);
    }
    // `open` timelines have no authored end: playing past it without a loop extends them.
    void advance(double delta, bool open)
    {
        if (!playing || length <= 0.)
            return;
        time += delta * speed * (reverse ? -1. : 1.);
        if (loop)
        {
            time = std::fmod(time, length);
            if (time < 0.)
                time += length;
        }
        else if (time < 0.)
        {
            time = 0.;
            playing = false;
        }
        else if (time >= length)
        {
            if (open)
                length = time;
            else
            {
                time = length;
                playing = false;
            }
        }
    }
    void toggle(bool backwards)
    {
        if (playing && reverse == backwards)
        {
            playing = false;
            return;
        }
        if (!loop && !backwards && time >= length)
            time = 0.;
        if (!loop && backwards && time <= 0.)
            time = length;
        reverse = backwards;
        playing = true;
    }
};

struct PlaybackChange
{
    bool loop = false, seeked = false;
    ImVec2 low{}, high{}; // the rows with the controls, on the screen
};

/* Where the parts of the bench go. The controls take another row when they do not fit in one. */
struct PlaybackBench
{
    enum Part
    {
        Play,
        Reverse,
        Stop,
        Back,
        Forward,
        Time,
        Loop,
        Speed,
        Rate,
        Length,
        Count
    };
    std::array<ImVec2, Count> at{}; // from the bench's top left corner
    std::array<float, Count> wide{};
    float controls = 0, ruler = 0, height = 0;
    std::string now, whole;

    PlaybackBench(float width, const Playback &play, bool marks, bool open)
    {
        using namespace rui_look;
        const float s = sc(), side = 24 * s, right = width - side;
        char number[96];
        const auto seconds = [&](double value) {
            std::snprintf(number, sizeof number, "%.2f", value);
            return std::string(number);
        };
        now = seconds(play.time);
        whole = "s of " + seconds(play.length) + " s";
        const auto figures = type(Face::Stencil, 30);
        const auto field = [&](const char *sample) { return plate::width(type(Face::Saira, 19), sample) + 24 * s; };
        wide[Play] = 72 * s;
        wide[Reverse] = std::max(plate::width(type(Face::Body, 19), "Reverse"), plate::width(type(Face::Body, 19), "Pause")) + 28 * s;
        wide[Stop] = wide[Back] = wide[Forward] = 36 * s;
        wide[Time] = std::max(plate::width(figures, now), plate::width(figures, seconds(std::max(play.time, play.length)))) + 8 * s +
                     plate::width(type(Face::Body, 17), whole);
        wide[Loop] = check_width("Loop");
        const auto fitted = [&](const char *format, double value, const char *sample) {
            std::snprintf(number, sizeof number, format, value);
            return std::max(field(number), field(sample));
        };
        wide[Speed] = fitted("%.2f x", play.speed, "0.00 x");
        wide[Rate] = fitted("%.2f fps", play.rate, "00.00 fps");
        wide[Length] = open ? fitted("%.2f s", play.length, "00.00 s") : 0;

        const float gap = 8 * s, line = 60 * s, first = 3 * s;
        float x = side, y = first;
        const auto put = [&](int part, float space) {
            if (x > side && x + space + wide[part] > right)
            {
                x = side;
                y += line;
            }
            else if (x > side)
                x += space;
            at[part] = {x, y};
            x += wide[part];
        };
        for (int part = Play; part <= Time; ++part)
            put(part, part == Time ? 20 * s : gap);
        float options = 0;
        const int last = open ? Length : Rate;
        for (int part = Loop; part <= last; ++part)
            options += wide[part] + gap * (part == Loop ? 0.f : part == Speed ? 2.f : 1.f);
        if (x + 20 * s + options <= right)
            x = right - options - gap;
        for (int part = Loop; part <= last; ++part)
            put(part, part == Speed ? gap * 2 : gap);
        controls = y + line;
        ruler = controls + 36 * s;
        height = ruler + (marks ? 30 * s : 0);
    }
};

float playback_timeline_height(float width, const Playback &play, bool marks, bool open)
{
    return PlaybackBench(width, play, marks, open).height;
}

/* The bench under a preview: the controls, a ruler to drag along and the marks. It joins the item above it. `open`
   timelines have no authored end, so their length can be set. */
PlaybackChange playback_timeline(Playback &play, const std::vector<PlaybackMark> &marks, bool open)
{
    using namespace rui_look;
    using Icon = ui::Icon;
    using Part = PlaybackBench::Part;
    PlaybackChange result;
    ImGui::PushID("playback timeline");
    const float s = sc(), width = std::max(1.f, ImGui::GetContentRegionAvail().x);
    const PlaybackBench bench(width, play, !marks.empty(), open);
    ImVec2 o = ImGui::GetCursorScreenPos();
    o.y -= ImGui::GetStyle().ItemSpacing.y;
    const ImVec2 end{o.x + width, o.y + bench.height};
    const auto part = [&](Part which, float height) {
        const auto &p = bench.at[which];
        return ImVec2{o.x + p.x, o.y + p.y + (60 - height) * .5f * s};
    };
    result.low = o;
    result.high = {end.x, o.y + bench.controls};
    steel(o, result.high);
    fill(o, {end.x, o.y + 3 * s}, kFrame);

    const bool forwards = play.playing && !play.reverse, back = play.playing && play.reverse;
    const ImVec2 main = part(Part::Play, 44);
    if (tool("play", forwards ? Icon::Pause : Icon::Play, {}, main, kOn, 72 * s, 44,
             plate_shape(main, plate::at(main, 72, 44), 12 * s)))
        play.toggle(false);
    tip("Play or pause. Shortcut: Space.");
    if (tool("reverse", Icon::None, back ? "Pause" : "Reverse", part(Part::Reverse, 36), back ? kOn : kDark,
             bench.wide[Part::Reverse]))
        play.toggle(true);
    tip("Play backwards.");
    if (tool("stop", Icon::Stop, {}, part(Part::Stop, 36), kDark))
    {
        play.playing = false;
        play.seek(0.);
        result.seeked = true;
    }
    tip("Stop and return to 0 seconds");
    ImGui::PushItemFlag(ImGuiItemFlags_ButtonRepeat, true);
    if (tool("back", Icon::ChevronLeft, {}, part(Part::Back, 36), kDark))
    {
        play.step(-1);
        result.seeked = true;
    }
    tip("Previous frame");
    if (tool("forward", Icon::ChevronRight, {}, part(Part::Forward, 36), kDark))
    {
        play.step(1);
        result.seeked = true;
    }
    tip("Next frame");
    ImGui::PopItemFlag();

    const ImVec2 clock = part(Part::Time, 44);
    ImGui::SetCursorScreenPos(clock);
    ImGui::Dummy({bench.wide[Part::Time], 44 * s});
    char exact[96];
    std::snprintf(exact, sizeof exact, "Frame %lld\n%.3f s", play.frame(), play.time);
    tip(exact);
    const auto unit = type(Face::Body, 17);
    const float unitLeft = clock.x + bench.wide[Part::Time] - plate::width(unit, bench.whole);
    const auto figures = type(Face::Stencil, 30);
    text(figures, {unitLeft - 8 * s - plate::width(figures, bench.now), clock.y}, 44 * s, kWhite, bench.now);
    text(unit, {unitLeft, clock.y + 3 * s}, 44 * s, kSteelText, bench.whole);

    result.loop = check("Loop", &play.loop, part(Part::Loop, 36));
    tip("Repeat when the end is reached.");
    const auto font = type(Face::Saira, 19);
    ImGui::PushFont(font.font, font.size);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {8 * s, std::max(0.f, (36 * s - font.size) * .5f)});
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5 * s);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, kTool);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, kToolHover);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, kToolHover);
    ImGui::PushStyleColor(ImGuiCol_Text, kWhite);
    const auto number = [&](Part which, const char *label, double &value, float speed, double least, const char *format,
                            const char *help) {
        ImGui::SetCursorScreenPos(part(which, 36));
        ImGui::SetNextItemWidth(bench.wide[which]);
        auto edited = value;
        if (ImGui::DragScalar(label, ImGuiDataType_Double, &edited, speed, &least, nullptr, format) &&
            std::isfinite(edited))
            value = std::max(least, edited);
        ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase);
        tip(help);
        ImGui::PopFont();
    };
    number(Part::Speed, "##speed", play.speed, .01f, 0., "%.2f x",
           "Playback speed. Drag, or double-click to type any speed.");
    number(Part::Rate, "##rate", play.rate, .5f, .001, "%.2f fps", "Frames per second used for stepping and capture.");
    if (open)
        number(Part::Length, "##length", play.length, .02f, 1. / play.rate, "%.2f s", "Timeline length.");
    ImGui::PopStyleColor(4);
    ImGui::PopStyleVar(2);
    ImGui::PopFont();

    // The ruler. Numbers stand at 1, 2 or 5 times a power of 10, as close as they can be read.
    const float from = o.x + 24 * s, span = std::max(1.f, width - 48 * s), top = o.y + bench.controls,
                bottom = o.y + bench.ruler;
    area("time", {o.x, top}, {end.x, bottom});
    if (ImGui::IsItemActive())
    {
        play.playing = false;
        play.seek(std::clamp((ImGui::GetIO().MousePos.x - from) / span, 0.f, 1.f) * play.length);
        result.seeked = true;
    }
    const auto position = [&](double time) {
        return from + span * float(std::clamp(time / std::max(play.length, 1e-9), 0., 1.));
    };
    gradient(plate_shape({o.x, top}, {end.x, bottom}, 0), {o.x, top}, {end.x, bottom}, 180,
             {{0, 0xdfe2e2}, {1, 0xa9afb2}});
    const double least = std::max(play.length, 1e-9) * std::min(1.f, 90 * s / span), power = std::pow(10., std::floor(std::log10(least)));
    const double step = power * (least <= power ? 1. : least <= power * 2. ? 2. : least <= power * 5. ? 5. : 10.);
    const int digits = std::max(0, int(-std::floor(std::log10(step) + 1e-9)));
    const auto fine = type(Face::Saira, 16);
    for (long long i = 0; double(i) * step * .1 <= play.length * (1. + 1e-9); ++i)
    {
        const float x = position(double(i) * step * .1);
        const bool whole = i % 10 == 0;
        dl()->AddLine({x, bottom - (whole ? 16 : i % 5 == 0 ? 11 : 7) * s}, {x, bottom}, whole ? kInk : rgb(0x5d6366),
                      whole ? 2 * s : s);
        if (!whole)
            continue;
        char label[64];
        std::snprintf(label, sizeof label, "%.*f", digits, double(i) * step * .1);
        if (x + 5 * s + plate::width(fine, label) <= end.x)
            text(fine, {x + 5 * s, top}, 22 * s, kInk, label);
    }

    if (!marks.empty())
    {
        const ImVec2 lane{o.x, bottom};
        fill(lane, end, kBay);
        const auto names = type(Face::Semi, 16);
        auto ordered = marks;
        std::stable_sort(ordered.begin(), ordered.end(),
                         [](const auto &a, const auto &b) { return a.time < b.time; });
        float free = lane.x;
        for (std::size_t i = 0; i < ordered.size(); ++i)
        {
            const auto &mark = ordered[i];
            if (mark.time < 0. || mark.time > play.length)
                continue;
            const float x = position(mark.time), named = plate::width(names, mark.label) + 22 * s;
            const bool left = x + named > end.x; // points the other way at the end of the lane
            const bool room = !mark.label.empty() && (left ? x - named : x) >= free;
            const float w = room ? named : 12 * s;
            const ImVec2 low{left ? x - w : x, lane.y + 4 * s}, high{low.x + w, lane.y + 26 * s};
            ImGui::PushID(int(i));
            if (area("mark", low, high))
            {
                play.playing = false;
                play.seek(mark.time);
                result.seeked = true;
            }
            const bool over = ImGui::IsItemHovered();
            if (over)
                ImGui::SetTooltip("%s\n%.3f s", mark.label.c_str(), mark.time);
            ImGui::PopID();
            const float point = std::min(8 * s, w * .5f), mid = (low.y + high.y) * .5f;
            const Points flag = left ? Points{{low.x + point, low.y}, {high.x, low.y}, high,
                                              {low.x + point, high.y}, {low.x, mid}}
                                     : Points{low, {high.x - point, low.y}, {high.x, mid}, {high.x - point, high.y},
                                              {low.x, high.y}};
            fill(flag, mark.color);
            if (over)
                fill(flag, rgb(0xffffff, 60));
            const auto rgba = ImGui::ColorConvertU32ToFloat4(mark.color);
            const bool light = rgba.x * .2126f + rgba.y * .7152f + rgba.z * .0722f > .45f;
            if (room)
                text(names, {low.x + (left ? 14 : 8) * s, low.y}, high.y - low.y, light ? kInk : kWhite, mark.label);
            free = std::max(free, high.x + 4 * s);
        }
    }

    const float head = position(play.time);
    fill({head - 2 * s, top}, {head + 2 * s, end.y}, kWhite);
    const float tag = std::min(8 * s, (bottom - top) * .5f);
    fill(Points{{head - tag, top}, {head + tag, top}, {head + tag, top + tag}, {head, top + tag * 2}, {head - tag, top + tag}},
         kCyan);
    ImGui::SetCursorScreenPos({o.x, end.y});
    ImGui::Dummy({width, 0});
    ImGui::PopID();
    return result;
}

} // namespace native_rui_preview
