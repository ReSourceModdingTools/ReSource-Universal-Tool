namespace native_rui_preview
{

struct TextPipeline;

// One glyph of the installed game's FONT asset. `left/top/right/bottom` and `uv0/uv1` include the
// distance padding of the atlas cell; `min/max` are the bare outline extents the engine lays out with.
struct NativeGlyph
{
    float advance = 0.f;
    float left = 0.f, top = 0.f, right = 0.f, bottom = 0.f;
    ImVec2 uv0{}, uv1{};
    ImVec2 base{}, min{}, max{};
    // Atlas bounds the shader tests against (S3 loader); an empty glyph has inverted bounds.
    std::array<float, 4> bounds{1.f, 1.f, 0.f, 0.f};
    float proportion = 1.f;
    unsigned breakClass = 0;
    std::vector<std::pair<unsigned, float>> kerning; // previous code point, em adjustment

    bool empty() const { return min.x == max.x; }
    float kern(unsigned previous) const
    {
        for (const auto &[codepoint, adjust] : kerning)
            if (codepoint == previous)
                return adjust;
        return 0.f;
    }
};

struct NativeTypeface
{
    float ascent = 0.f, descent = 0.f;
    // ui_rgdu decodes distance = sample * 12.75 - 10, so the outline sits at 10 / 12.75.
    float contour = 10.f / 12.75f;
    std::shared_ptr<GpuTexture> atlas;
    std::map<unsigned, NativeGlyph> glyphs;
    ImVec2 proportionScale{}, headerScale{};
    float atlasWidth = 0.f;
    unsigned breakClasses = 0, firstClass = 0;
    Bytes breakBits;
    std::shared_ptr<TextPipeline> pipeline;

    // A missing code point draws U+25A1.
    const NativeGlyph *glyph(unsigned codepoint) const
    {
        auto found = glyphs.find(codepoint);
        if (found == glyphs.end())
            found = glyphs.find(0x25a1);
        return found == glyphs.end() ? nullptr : &found->second;
    }
    bool breaks(unsigned previousClass, unsigned nextClass, bool afterSpace) const
    {
        const auto bit = (std::size_t(breakClasses) * previousClass + nextClass) * 2 + (afterSpace ? 1 : 0);
        return bit / 8 < breakBits.size() && (breakBits[bit / 8] >> (bit & 7) & 1);
    }
};

using TypefaceMap = std::map<unsigned, std::shared_ptr<NativeTypeface>>;

// Everything that differs between the 2 native text handlers (S3 and
// TF|2). All values are byte offsets of u16 selectors; 0 = absent.
struct TextFormat
{
    unsigned text, fit, fitHeight, wrap, align, gap;                     // job
    unsigned stride, tint, blend, hue, saturation, brightness, font;     // style
    unsigned shadowOpacity, shadowX, shadowY, shadowBlur, height, xScale;
    unsigned outline, dilate, softness, shift, tracking;
    bool punctuationEndsCode; // "% ", "%!", "%,", "%." and "%?" are literal, not only "% "
};
const TextFormat &text_format(const Layout &layout)
{
    static constexpr TextFormat s3{0x0a, 0x0c, 0x0e, 0x10, 0x12, 0x14, 68,   0x1a, 0x22, 0x26, 0x28, 0x2a,
                                   0x2c, 0x2e, 0x30, 0x32, 0x34, 0x36, 0x38, 0x3a, 0x3c, 0x3e, 0x40, 0x42,
                                   false};
    static constexpr TextFormat tf2{0x08, 0x0a, 0,    0x0c, 0x0e, 0x10, 52,   0,    0,    0,    0, 0,
                                    0x1e, 0x20, 0x22, 0x24, 0x26, 0x28, 0x2a, 0x2c, 0x2e, 0x30, 0x32, 0,
                                    true};
    return layout.retail ? tf2 : s3;
}
constexpr unsigned textStyleSlots = 4;

unsigned text_style_index(const Layout &layout, const Job &job, unsigned slot)
{
    return View{layout.renderJobs}.u8(job.offset + (layout.retail ? 4 : 6) + slot);
}

// A style selects its font by engine font index: stored in the style in TF|2, read from the instance in S3.
std::optional<unsigned> text_font_index(const Layout &layout, unsigned style)
{
    const auto &format = text_format(layout);
    const auto at = std::size_t(style) * format.stride + format.font;
    if (at + 2 > layout.styles.size())
        return {};
    const unsigned word = View{layout.styles}.u16(at);
    if (layout.retail)
        return word;
    if (word + 2 > layout.defaultsSize)
        return {};
    return View{layout.defaults}.u16(word);
}

// Every font a text job can reach through its 4 style slots.
std::set<unsigned> job_font_indices(const Layout &layout, const Job &job)
{
    std::set<unsigned> result;
    if (job.type != 0 || job.size != (layout.retail ? 18u : 22u))
        return result;
    for (unsigned slot = 0; slot < textStyleSlots; ++slot)
        if (const auto font = text_font_index(layout, text_style_index(layout, job, slot)))
            result.insert(*font);
    return result;
}

// GPU work of the text branch of the installed game's RUI shaders (S3 ui_rgdu shaderset 0x7e5e1b5e49279c60,
// TF|2 ui_mrt 0x122f5e43393e9168 / 0x7e5e1b5e49279c60: the same instructions). Structures match the HLSL below.
struct TextStyleData
{
    std::array<float, 4> fill{}, outlineInner{}, outlineOuter{};
    std::array<float, 12> matrix{1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f};
    std::array<float, 4> tint{1.f, 1.f, 1.f, 1.f};
    float blend = 1.f;
    std::array<float, 2> shadowOffset{};
    float shadowOpacity = 0.f, shadowScale = 0.f, outline = 0.f, dilate = 0.f, softScale = 0.f;
    float desaturate = 0.f;
};
struct TextSegment
{
    // Text-space pixels to atlas UV (scale, offset) for the 2 glyphs that can touch this strip.
    std::array<float, 4> mapA{}, mapB{}, boundsA{}, boundsB{};
    std::array<float, 2> proportion{};
    std::uint32_t style = 0, displayEncoded = 1;
};
static_assert(sizeof(TextStyleData) == 148 && sizeof(TextSegment) == 80);

struct TextPipeline
{
    Microsoft::WRL::ComPtr<ID3D11PixelShader> shader;
    Microsoft::WRL::ComPtr<ID3D11BlendState> blend;
    struct Table
    {
        Microsoft::WRL::ComPtr<ID3D11Buffer> buffer;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
        std::size_t capacity = 0;

        bool upload(ID3D11Device *device, ID3D11DeviceContext *context, const void *data, std::size_t count,
                    unsigned stride)
        {
            if (count > capacity)
            {
                *this = {};
                D3D11_BUFFER_DESC desc{};
                const auto grown = std::bit_ceil(count);
                desc.ByteWidth = static_cast<UINT>(grown * stride);
                desc.Usage = D3D11_USAGE_DYNAMIC;
                desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
                desc.StructureByteStride = stride;
                if (FAILED(device->CreateBuffer(&desc, nullptr, &buffer)) ||
                    FAILED(device->CreateShaderResourceView(buffer.Get(), nullptr, &view)))
                {
                    *this = {};
                    return false;
                }
                capacity = grown;
            }
            D3D11_MAPPED_SUBRESOURCE map{};
            if (FAILED(context->Map(buffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &map)))
                return false;
            std::memcpy(map.pData, data, count * stride);
            context->Unmap(buffer.Get(), 0);
            return true;
        }
    };
    Table styles, segments;

    explicit TextPipeline(ID3D11Device *device)
    {
        constexpr char source[] = R"hlsl(
struct Style {
    float4 fill, outlineInner, outlineOuter;
    float4 row0, row1, row2;
    float4 tint;
    float blend;
    float2 shadowOffset;
    float shadowOpacity, shadowScale, outline, dilate, softScale, desaturate;
};
struct Segment {
    float4 mapA, mapB, boundsA, boundsB;
    float2 proportion;
    uint style, displayEncoded;
};
Texture2D<float4> atlas : register(t0);
StructuredBuffer<Style> styles : register(t1);
StructuredBuffer<Segment> segments : register(t2);
SamplerState bilinear : register(s0);

float3 toDisplay(float3 color) {
    color = saturate(color);
    return lerp(color * 12.92, 1.055 * pow(color, 1.0 / 2.4) - 0.055, step(0.0031308, color));
}
float distanceAt(float2 uv, float dilate) {
    return atlas.SampleLevel(bilinear, uv, 0).x * 12.75 + dilate - 10;
}
bool inside(float2 uv, float4 bounds) {
    return all(uv >= bounds.xy) && all(bounds.zw >= uv);
}
// x = fill, y = fill + outline, z = outline gradient (0 at its outer edge, 1 at the fill).
float3 glyph(float2 uv, float2 dx, float2 dy, float texels, float4 bounds, float proportion, Style s) {
    if (!inside(uv, bounds)) return 0;
    float sharp = texels * 2.236068;
    float soft = min(sharp, s.softScale / proportion);
    float dilate = s.dilate * proportion, outline = s.outline * proportion;
    float d = distanceAt(uv, dilate);
    if (d * soft + outline * soft < -1) return 0;
    if (d * soft > 1) return 1;
    float2 taps[4] = { -0.4 * dx - 0.2 * dy, -0.2 * dx + 0.4 * dy, 0.2 * dx - 0.4 * dy, 0.4 * dx + 0.2 * dy };
    float fill = saturate(d * soft + 0.5), outer = saturate((d + outline) * soft + 0.5);
    [unroll] for (uint i = 0; i < 4; ++i) {
        float tap = distanceAt(uv + taps[i], dilate);
        fill += saturate(tap * soft + 0.5);
        outer += saturate((tap + outline) * sharp + 0.5);
    }
    return float3(fill * 0.2, outer * 0.2, saturate(d / max(outline, 0) + 1));
}
float shadowAt(float2 uv, float texels, float4 bounds, float proportion, Style s) {
    uv -= s.shadowOffset * proportion;
    if (!inside(uv, bounds)) return 0;
    float scale = min(s.shadowScale / proportion, texels * 2.236068);
    return saturate(distanceAt(uv, s.dilate * proportion) * scale + 0.5);
}
float4 main(float4 position : SV_Position, float4 color : COLOR0, float2 at : TEXCOORD0) : SV_Target {
    // The quad carries its segment number in the vertex colour and its text-space pixel in the UV.
    uint3 id = uint3(round(color.rgb * 255));
    Segment g = segments[id.x | id.y << 8 | id.z << 16];
    Style s = styles[g.style];
    float2 uvA = at * g.mapA.xy + g.mapA.zw, uvB = at * g.mapB.xy + g.mapB.zw;
    float2 dxA = ddx_coarse(uvA), dyA = ddy_coarse(uvA), dxB = ddx_coarse(uvB), dyB = ddy_coarse(uvB);
    float2 size;
    atlas.GetDimensions(size.x, size.y);
    float texelsA = rsqrt(max(dot(dxA * size, dxA * size), dot(dyA * size, dyA * size)));
    float texelsB = rsqrt(max(dot(dxB * size, dxB * size), dot(dyB * size, dyB * size)));
    float3 cover = max(glyph(uvA, dxA, dyA, texelsA, g.boundsA, g.proportion.x, s),
                       glyph(uvB, dxB, dyB, texelsB, g.boundsB, g.proportion.y, s));
    float4 edge = lerp(s.outlineOuter, s.outlineInner, cover.z);
    float ring = (cover.y - cover.x) * edge.a, fill = cover.x * s.fill.a;
    float3 rgb = edge.rgb * ring + s.fill.rgb * fill;
    float alpha = ring + fill;
    if (alpha < 1 && s.shadowOpacity > 0) {
        float shadow = max(shadowAt(uvA, texelsA, g.boundsA, g.proportion.x, s),
                           shadowAt(uvB, texelsB, g.boundsB, g.proportion.y, s)) * s.shadowOpacity;
        alpha += shadow * (1 - alpha);
    }
    rgb = float3(dot(s.row0.rgb, rgb), dot(s.row1.rgb, rgb), dot(s.row2.rgb, rgb)) +
          alpha * float3(s.row0.w, s.row1.w, s.row2.w);
    rgb *= s.tint.rgb * s.tint.a;
    rgb = lerp(rgb, dot(rgb, float3(0.2126, 0.7152, 0.0722)), s.desaturate);
    alpha *= s.tint.a;
    // A target holding display-encoded values needs the encode here; a linear or sRGB target does not.
    if (g.displayEncoded && alpha > 0) rgb = toDisplay(rgb / alpha) * alpha;
    return float4(rgb, alpha * s.blend);
}
)hlsl";
        Microsoft::WRL::ComPtr<ID3DBlob> code;
        D3D11_BLEND_DESC desc{};
        auto &target = desc.RenderTarget[0];
        target.BlendEnable = TRUE;
        target.SrcBlend = target.SrcBlendAlpha = D3D11_BLEND_ONE;
        target.DestBlend = target.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        target.BlendOp = target.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        target.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (!device ||
            FAILED(rsr::compile_shader_cached(source, sizeof(source) - 1, nullptr, nullptr, nullptr, "main", "ps_5_0",
                              D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, nullptr)) ||
            FAILED(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader)) ||
            FAILED(device->CreateBlendState(&desc, &blend)))
            throw Error("Cannot create the RUI text shader");
    }

    // One pipeline per device, kept alive by the typefaces that use it.
    static std::shared_ptr<TextPipeline> of(ID3D11Device *device)
    {
        static std::mutex guard; // RUIs are read side by side
        static std::map<ID3D11Device *, std::weak_ptr<TextPipeline>> shared;
        const std::lock_guard lock(guard);
        auto &slot = shared[device];
        auto pipeline = slot.lock();
        if (!pipeline)
            slot = pipeline = std::make_shared<TextPipeline>(device);
        return pipeline;
    }

    struct Command
    {
        TextPipeline *pipeline;
        std::size_t styleCount, segmentCount;
    };

    static void bind(const ImDrawList *, const ImDrawCmd *cmd)
    {
        auto *state = static_cast<ImGui_ImplDX11_RenderState *>(ImGui::GetPlatformIO().Renderer_RenderState);
        if (!state)
            return;
        Command command{};
        const auto *data = static_cast<const std::uint8_t *>(cmd->UserCallbackData);
        std::memcpy(&command, data, sizeof(command));
        data += sizeof(command);
        auto &self = *command.pipeline;
        auto *context = state->DeviceContext;
        ID3D11ShaderResourceView *views[2]{};
        if (self.styles.upload(state->Device, context, data, command.styleCount, sizeof(TextStyleData)) &&
            self.segments.upload(state->Device, context, data + command.styleCount * sizeof(TextStyleData),
                                 command.segmentCount, sizeof(TextSegment)))
        {
            views[0] = self.styles.view.Get();
            views[1] = self.segments.view.Get();
        }
        // Without tables every read returns 0, so nothing is drawn.
        context->PSSetShaderResources(1, 2, views);
        context->PSSetShader(self.shader.Get(), nullptr, 0);
        context->OMSetBlendState(self.blend.Get(), nullptr, UINT_MAX);
    }

    static void unbind(const ImDrawList *, const ImDrawCmd *)
    {
        auto *state = static_cast<ImGui_ImplDX11_RenderState *>(ImGui::GetPlatformIO().Renderer_RenderState);
        if (!state)
            return;
        ID3D11ShaderResourceView *views[2]{};
        state->DeviceContext->PSSetShaderResources(1, 2, views);
    }
};

std::uint64_t font_pointer(const Package &package, std::uint64_t field, std::uint64_t length)
{
    const auto data = package.view();
    const auto page = data.u32(field), offset = data.u32(field + 4);
    if (page >= package.segments.size() || offset > package.segments[page].size ||
        length > package.segments[page].size - offset)
        throw Error("Font table extends beyond its page.");
    const auto at = package.segments[page].file_offset + offset;
    data.require(at, length);
    return at;
}

std::string font_fingerprint(const View &data, std::uint64_t at)
{
    const auto bytes = data.slice(at + 8, 40).bytes;
    constexpr std::string_view hex = "0123456789abcdef";
    std::string key;
    key.reserve(bytes.size() * 2);
    for (const auto byte : bytes)
    {
        key.push_back(hex[byte >> 4]);
        key.push_back(hex[byte & 15]);
    }
    return key;
}

// Auxiliary glyph rows are text; a malformed cell skips the row instead of aborting the preview.
std::optional<unsigned long> glyph_row_number(const std::string &text)
{
    unsigned long value = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size())
        return std::nullopt;
    return value;
}

TypefaceMap resolve_typefaces(const V &manifest, const V *state, SpriteCatalog &catalog,
                              const std::vector<const Package *> &packages, const std::set<unsigned> &wanted)
{
    // The engine keeps 32 font slots.
    constexpr unsigned fontSlots = 32;
    std::map<unsigned, std::string> requested;
    const auto add = [&](const V *faces) {
        for (auto &[id, fingerprint] : indexed_strings(faces, fontSlots))
            if (fingerprint.size() == 80)
                requested.insert_or_assign(id, lower(std::move(fingerprint)));
    };
    if (state)
        add(field(*state, "font_faces"));
    add(field(manifest, "preview_font_faces"));
    TypefaceMap result;
    if (wanted.empty())
        return result;
    for (const auto *package : packages)
    {
        const auto data = package->view();
        const auto scalar = [&](std::uint64_t at) {
            return std::bit_cast<float>(data.u32(at));
        };
        for (const auto &asset : package->assets)
        {
            // The 40-byte header declares the glyph-table layout (same gate as the shared font exporter).
            if (asset.type != "font" || asset.header.size != 40)
                continue;
            try
            {
                const auto header = asset.header.offset;
                const auto count = data.u16(header);
                if (!count)
                    continue;
                const auto descriptor = font_pointer(*package, header + 16, std::uint64_t(count) * 96);
                std::map<unsigned, std::vector<unsigned>> matches;
                for (unsigned index = 0; index < count; ++index)
                {
                    const auto key = font_fingerprint(data, descriptor + index * 96);
                    const auto id = data.u16(descriptor + index * 96 + 8);
                    if (id < fontSlots && wanted.contains(id) && !result.contains(id) && !requested.contains(id))
                        matches[index].push_back(id);
                    for (const auto &[mappedId, hash] : requested)
                        if (wanted.contains(mappedId) && !result.contains(mappedId) && key == hash)
                            matches[index].push_back(mappedId);
                }
                for (auto match = matches.begin(); match != matches.end();)
                {
                    const auto built = catalog.typefaces.find({package, descriptor + match->first * 96});
                    if (built == catalog.typefaces.end())
                    {
                        ++match;
                        continue;
                    }
                    for (auto id : match->second)
                        result.try_emplace(id, built->second);
                    match = matches.erase(match);
                }
                if (matches.empty())
                {
                    if (result.size() == wanted.size())
                        return result;
                    continue;
                }
                GlyphPlane plane;
                auto atlas = catalog.font_texture(*package, data.u64(header + 32), packages, plane);
                if (!atlas)
                    continue;
                Microsoft::WRL::ComPtr<ID3D11Device> device;
                atlas->view->GetDevice(&device);
                const auto pipeline = TextPipeline::of(device.Get());
                const auto classes = data.u16(header + 2);
                Bytes breakBits;
                if (classes)
                {
                    const auto length = (std::uint64_t(classes) * classes * 2 + 7) / 8;
                    const auto bits = data.slice(font_pointer(*package, header + 24, length), length).bytes;
                    breakBits.assign(bits.begin(), bits.end());
                }
                const auto document = inspect_auxiliary(*package, asset);
                for (const auto &[index, ids] : matches)
                {
                    auto face = std::make_shared<NativeTypeface>();
                    face->atlas = atlas;
                    face->pipeline = pipeline;
                    face->atlasWidth = data.u16(header + 4);
                    face->headerScale = {scalar(header + 8), scalar(header + 12)};
                    face->breakClasses = classes;
                    face->breakBits = breakBits;
                    const auto base = descriptor + index * 96;
                    const auto glyphCount = data.u32(base + 24);
                    const auto proportionCount = data.u16(base + 10);
                    const auto glyphs = font_pointer(*package, base + 80, std::uint64_t(glyphCount) * 32);
                    const auto proportions = font_pointer(*package, base + 72, std::uint64_t(proportionCount) * 8);
                    face->proportionScale = {scalar(base + 28), scalar(base + 32)};
                    if (glyphCount)
                        face->firstClass = data.u8(glyphs + 6);
                    // Glyph i owns the kerning pairs from its own start up to the start of glyph i + 1.
                    const auto kerning = [&](std::uint64_t glyphId) {
                        std::vector<std::pair<unsigned, float>> pairs;
                        const auto at = glyphs + glyphId * 32;
                        const unsigned first = data.u16(at + 4);
                        const unsigned last = glyphId + 1 < glyphCount ? data.u16(at + 36) : first;
                        if (last <= first)
                            return pairs;
                        const auto table = font_pointer(*package, base + 88, std::uint64_t(last) * 8);
                        for (auto pair = first; pair < last; ++pair)
                            pairs.emplace_back(data.u32(table + pair * 8), scalar(table + pair * 8 + 4));
                        return pairs;
                    };
                    for (const auto &row : document.rows)
                    {
                        if (row.size() < 12 || row[1].empty() || glyph_row_number(row[11]) != index)
                            continue;
                        const auto codepoint = glyph_row_number(row[1]);
                        const auto glyphId = glyph_row_number(row[3]);
                        if (!codepoint || !glyphId || *glyphId >= glyphCount)
                            continue;
                        const auto at = glyphs + std::uint64_t(*glyphId) * 32;
                        const auto proportion = data.u8(at + 7);
                        if (proportion >= proportionCount)
                            continue;
                        NativeGlyph glyph;
                        glyph.proportion = scalar(proportions + proportion * 8);
                        const auto padding = scalar(proportions + proportion * 8 + 4);
                        const auto sx = glyph.proportion * face->proportionScale.x;
                        const auto sy = glyph.proportion * face->proportionScale.y;
                        glyph.advance = scalar(at);
                        glyph.breakClass = data.u8(at + 6);
                        glyph.kerning = kerning(*glyphId);
                        glyph.base = {scalar(at + 8), scalar(at + 12)};
                        glyph.min = {scalar(at + 16), scalar(at + 20)};
                        glyph.max = {scalar(at + 24), scalar(at + 28)};
                        if (!std::isfinite(glyph.advance) || !finite(glyph.min) || !finite(glyph.max))
                            continue;
                        if (!glyph.empty())
                        {
                            glyph.left = glyph.min.x - padding;
                            glyph.top = glyph.min.y - padding;
                            glyph.right = glyph.max.x + padding;
                            glyph.bottom = glyph.max.y + padding;
                            glyph.uv0 = {glyph.base.x + sx * glyph.left, glyph.base.y + sy * glyph.top};
                            glyph.uv1 = {glyph.base.x + sx * glyph.right, glyph.base.y + sy * glyph.bottom};
                            if (!finite(glyph.uv0) || !finite(glyph.uv1))
                                continue;
                            glyph.bounds = {glyph.uv0.x, glyph.uv0.y, glyph.uv1.x, glyph.uv1.y};
                        }
                        face->glyphs.try_emplace(static_cast<unsigned>(*codepoint), std::move(glyph));
                    }
                    face->ascent = scalar(base + 36);
                    face->descent = std::abs(scalar(base + 40));
                    if (!std::isfinite(face->ascent) || !std::isfinite(face->descent) || face->glyphs.empty())
                        continue;
                    catalog.typefaces.emplace(std::pair{static_cast<const Package *>(package), std::uint64_t(base)},
                                              face);
                    for (auto id : ids)
                        result.try_emplace(id, face);
                }
            }
            catch (const Error &)
            {
            }
            if (result.size() == wanted.size())
                return result;
        }
    }
    return result;
}

// What the text of a job can refer to outside its own string. Every callback is optional.
struct InlineImage
{
    float width = 0.f, height = 0.f;       // the image's logical size
    float cutLeft = 0.f, cutRight = 0.f;   // stretch-border fractions, used by "%<%%$image%...%>%" frames
};
struct TextSources
{
    std::function<std::optional<InlineImage>(const std::string &name)> image; // %$name%
    std::function<std::optional<InlineImage>(const std::string &name)> nested; // %@name%, layout size
    // %name%; `alternate` is the "%&name%" form. Returns text, which may hold more codes.
    std::function<std::optional<std::string>(const std::string &name, bool alternate)> binding;
    bool gamepad = false; // chooses A in "%[A|B]%"; keyboard and mouse choose B
};

InlineImage inline_image(const Sprite &sprite)
{
    // The size the atlas states, which can differ from the texels it stores. A plain texture has only its texels.
    const auto &image = sprite.image;
    const bool sized = image.size[0] > 0.f && image.size[1] > 0.f;
    return {sized ? image.size[0] : std::abs(image.uv1[0] - image.uv0[0]) * sprite.atlas->width,
            sized ? image.size[1] : std::abs(image.uv1[1] - image.uv0[1]) * sprite.atlas->height, image.slices[0],
            image.slices[2]};
}

enum class TextUnitKind
{
    Glyph,
    Style,
    Image,
    Nested,
    FrameBegin,
    FrameEnd
};
struct TextUnit
{
    TextUnitKind kind = TextUnitKind::Glyph;
    unsigned codepoint = 0, slot = 0; // slot: which of the job's 4 styles applies from here on
    std::string name;
    InlineImage image;
};

// Text codes, as the engine reads them. Bound text is read in place, so it
// can hold codes itself. A code the engine rejects ends the text there, like in game.
std::vector<TextUnit> parse_text(const std::string &content, const TextFormat &format, const TextSources &sources)
{
    std::vector<TextUnit> units;
    struct Level
    {
        std::string text, name;
        std::size_t at = 0;
    };
    std::vector<Level> levels;
    levels.push_back({content, {}, 0});
    unsigned slot = 0;
    const auto emit = [&](TextUnitKind kind, unsigned codepoint = 0) -> TextUnit & {
        return units.emplace_back(TextUnit{kind, codepoint, slot, {}, {}});
    };
    while (!levels.empty())
    {
        auto &level = levels.back();
        const auto &text = level.text;
        unsigned codepoint = 0;
        if (level.at < text.size())
        {
            const auto *from = text.data() + level.at;
            const auto length = ImTextCharFromUtf8(&codepoint, from, text.data() + text.size());
            // ImGui reports a broken sequence as U+FFFD; the engine reads it as the end of the string.
            const bool genuine = codepoint != 0xfffd || std::string_view(from, std::size_t(std::max(length, 0))) ==
                                                            "\xef\xbf\xbd";
            if (length <= 0 || !genuine)
                codepoint = 0;
            else
                level.at += std::size_t(length);
        }
        if (codepoint == 0)
        {
            levels.pop_back();
            continue;
        }
        const char next = level.at < text.size() ? text[level.at] : '\0';
        if (codepoint == '`')
        {
            if (next < '0' || next >= char('0' + textStyleSlots))
                return units;
            ++level.at;
            slot = unsigned(next - '0');
            emit(TextUnitKind::Style);
            continue;
        }
        const bool literal =
            next <= ' ' || (format.punctuationEndsCode && (next == '!' || next == ',' || next == '.' || next == '?'));
        if (codepoint != '%' || literal)
        {
            emit(TextUnitKind::Glyph, codepoint);
            continue;
        }
        if (next == '%')
        {
            ++level.at;
            emit(TextUnitKind::Glyph, codepoint);
            continue;
        }
        const auto close = text.find('%', level.at);
        if (close == std::string::npos)
            return units;
        std::string code = text.substr(level.at, close - level.at);
        level.at = close + 1;
        const auto item = [&](TextUnitKind kind, std::string name,
                              const std::function<std::optional<InlineImage>(const std::string &)> &find) {
            if (name.ends_with('['))
                name.pop_back();
            if (const auto found = find ? find(name) : std::nullopt)
            {
                auto &unit = emit(kind);
                unit.name = std::move(name);
                unit.image = *found;
            }
        };
        if (code[0] == '$')
        {
            item(TextUnitKind::Image, code.substr(1), sources.image);
            continue;
        }
        if (code[0] == '@')
        {
            item(TextUnitKind::Nested, code.substr(1), sources.nested);
            continue;
        }
        if (code[0] == '<' || code[0] == '>')
        {
            if (code.size() != 1)
                return units;
            emit(code[0] == '<' ? TextUnitKind::FrameBegin : TextUnitKind::FrameEnd);
            continue;
        }
        bool alternate = false;
        if ((code[0] == '[' || code[0] == '{') && !(code.size() > 1 && code[1] == code[0]))
        {
            const auto bar = code.find('|');
            if (code.back() != char(code[0] + 2) || bar == std::string::npos)
                return units;
            const auto second = code.substr(bar + 1, code.size() - bar - 2);
            code = !sources.gamepad && !second.empty() ? second : code.substr(1, bar - 1);
        }
        if (code.starts_with('&'))
        {
            alternate = true;
            code.erase(0, 1);
        }
        if (code.starts_with('@'))
        {
            item(TextUnitKind::Nested, code.substr(1), sources.nested);
            continue;
        }
        const auto bound = sources.binding ? sources.binding(code, alternate) : std::nullopt;
        if (!bound)
        {
            // Key bindings live in the player's running game; show which one belongs here.
            for (const auto *at = code.data(), *end = at + code.size(); at < end;)
            {
                unsigned character = 0;
                const auto length = ImTextCharFromUtf8(&character, at, end);
                if (length <= 0)
                    break;
                at += length;
                emit(TextUnitKind::Glyph, character);
            }
            continue;
        }
        // Text bound to itself would never end.
        if (std::any_of(levels.begin() + 1, levels.end(), [&](const Level &open) { return open.name == code; }))
            return units;
        levels.push_back({*bound, code, 0});
    }
    return units;
}

// 3x4 affine colour rows, applied after `first`.
std::array<float, 12> color_rows(const std::array<float, 12> &rows, const std::array<float, 12> &first)
{
    std::array<float, 12> result{};
    for (unsigned r = 0; r < 3; ++r)
        for (unsigned c = 0; c < 4; ++c)
        {
            auto &cell = result[r * 4 + c];
            for (unsigned k = 0; k < 3; ++k)
                cell += rows[r * 4 + k] * first[k * 4 + c];
            if (c == 3)
                cell += rows[r * 4 + 3];
        }
    return result;
}

// Hue in turns, saturation and brightness of a style (hue rotation).
std::array<float, 12> style_color_rows(float hue, float saturation, float brightness)
{
    const float keep = std::min(brightness, 0.f) + 1.f, add = std::max(brightness, 0.f);
    const float grey = (1.f - saturation) * keep, own = saturation * keep;
    const std::array<float, 3> luma{grey * .2126f, grey * .7152f, grey * .0722f};
    std::array<float, 12> rows{};
    for (unsigned r = 0; r < 3; ++r)
    {
        for (unsigned c = 0; c < 3; ++c)
            rows[r * 4 + c] = luma[c] + (r == c ? own : 0.f);
        rows[r * 4 + 3] = add;
    }
    if (hue == 0.f)
        return rows;
    const float angle = hue * 2.f * std::numbers::pi_v<float>, c = std::cos(angle), n = std::sin(angle);
    const std::array<float, 12> turn{c * .70104426f + .2989557f + n * .1678049f,
                                     c * -.58713096f + .58713096f + n * .32912394f,
                                     c * -.11391333f + .11391333f + n * -.49692884f,
                                     0.f,
                                     c * -.2989557f + .2989557f + n * -.32799903f,
                                     c * .41286904f + .58713096f + n * .03552336f,
                                     c * -.11391333f + .11391333f + n * .29247567f,
                                     0.f,
                                     c * -.2989557f + .2989557f + n * 1.2501799f,
                                     c * -.58713096f + .58713096f + n * -1.0468516f,
                                     c * .88608664f + .11391333f + n * -.20332827f,
                                     0.f};
    return color_rows(turn, rows);
}

struct TextStyle
{
    std::shared_ptr<NativeTypeface> face;
    TextStyleData gpu;
    float height = 0.f, xScale = 1.f, shift = 0.f, tracking = 0.f;
    float outline = 0.f, dilate = 0.f, softness = 0.f, blur = 0.f, shadowX = 0.f, shadowY = 0.f;

    float baseline() const { return height * face->ascent - shift; }
    bool visible() const
    {
        return std::max(gpu.fill[3], std::min(std::max(gpu.outlineInner[3], gpu.outlineOuter[3]), outline)) > 0.f;
    }
};

struct TextItem
{
    TextUnitKind kind = TextUnitKind::Image; // Image or Nested
    std::string name;
    unsigned style = 0;  // style index of the layout, for the item's colour and blend
    bool frame = false;  // stretches around the text between %<% and %>%
    ImVec2 min{}, max{}; // text-space pixels
};

struct TextLayout
{
    TextFormat format{};
    bool retail = false;
    std::array<TextStyle, textStyleSlots> styles;
    std::vector<TextUnit> units;
    struct Line
    {
        std::size_t start; // unit that opens the next line
        float width;       // width of the line it closes
    };
    std::vector<Line> lines;
    float lastWidth = 0.f, fit = 1.f, fitHeight = 0.f, align = 0.f, gap = 0.f, firstBaseline = 0.f;
    std::vector<TextItem> items;
    // What the engine's measure service returns to a RUI callback for this job: width, width, height, height.
    std::array<float, 4> measured{};
};

// Line breaking, alignment records, fit and inline item placement of a text job (TF|2).
// Empty when a font the job uses is not in the loaded packages.
std::optional<TextLayout> layout_text(const Layout &layout, const Job &job, const std::string &content,
                                      const TypefaceMap &typefaces, const TextSources &sources = {})
{
    if (job.type != 0 || job.size != (layout.retail ? 18u : 22u))
        return {};
    TextLayout result;
    const auto &format = result.format = text_format(layout);
    result.retail = layout.retail;
    const View jobs{layout.renderJobs}, styles{layout.styles};
    const auto number = [&](unsigned selector, float missing) {
        const auto found = value(layout, selector);
        return std::isfinite(found) ? found : missing;
    };
    const auto job_value = [&](unsigned at) {
        return at ? number(jobs.u16(job.offset + at), 0.f) : 0.f;
    };
    for (unsigned slot = 0; slot < textStyleSlots; ++slot)
    {
        const auto index = text_style_index(layout, job, slot);
        const auto base = std::size_t(index) * format.stride;
        const auto font = text_font_index(layout, index);
        const auto face = font ? typefaces.find(*font) : typefaces.end();
        auto &style = result.styles[slot];
        if (base + format.stride > layout.styles.size())
        {
            if (slot == 0)
                return {};
            style = result.styles[0];
            continue;
        }
        // Slot 0 supplies the atlas and break rules; another slot may name a font no package holds.
        if (face == typefaces.end() && slot == 0)
            return {};
        style.face = face != typefaces.end() ? face->second : result.styles[0].face;
        const auto read = [&](unsigned at, float missing = 0.f) {
            return at ? number(styles.u16(base + at), missing) : missing;
        };
        auto &gpu = style.gpu;
        for (unsigned c = 0; c < 4; ++c)
        {
            gpu.fill[c] = read(2 + c * 2);
            gpu.outlineInner[c] = read(10 + c * 2);
            gpu.outlineOuter[c] = read(18 + c * 2);
            if (format.tint)
                gpu.tint[c] = read(format.tint + c * 2, 1.f);
        }
        gpu.blend = read(format.blend, 1.f);
        if (format.hue)
            gpu.matrix = style_color_rows(read(format.hue), read(format.saturation, 1.f), read(format.brightness));
        style.height = read(format.height);
        style.xScale = read(format.xScale, 1.f);
        style.shift = read(format.shift);
        style.tracking = read(format.tracking);
        style.outline = read(format.outline);
        style.dilate = read(format.dilate);
        style.softness = read(format.softness);
        style.blur = read(format.shadowBlur);
        style.shadowX = read(format.shadowX);
        style.shadowY = read(format.shadowY);
        // Pixels at this height to distance units of the atlas.
        const float unit = style.height != 0.f
                               ? style.face->atlasWidth * style.face->proportionScale.x / style.height
                               : 0.f;
        constexpr auto least = std::numeric_limits<float>::min();
        gpu.shadowOffset = {unit * style.shadowX * style.face->headerScale.x,
                            unit * style.shadowY * style.face->headerScale.y};
        gpu.shadowOpacity = read(format.shadowOpacity);
        gpu.shadowScale = 1.f / std::max(least, unit * style.blur);
        gpu.outline = unit * style.outline;
        gpu.dilate = unit * style.dilate;
        gpu.softScale = 1.f / std::max(least, unit * style.softness);
    }
    result.units = parse_text(content, format, sources);
    result.fitHeight = job_value(format.fitHeight);
    result.align = job_value(format.align);
    result.gap = job_value(format.gap);
    const float wrap = job_value(format.wrap), fitWidth = job_value(format.fit);

    // TF|2 spaces every line for the tallest of the 4 styles; S3 for the tallest style met in the line.
    float tallest = result.styles[0].height;
    unsigned baselineSlot = 0;
    result.firstBaseline = result.styles[0].baseline();
    if (layout.retail)
    {
        float below = 0.f;
        for (unsigned slot = 0; slot < textStyleSlots; ++slot)
        {
            const auto &style = result.styles[slot];
            result.firstBaseline = std::max(result.firstBaseline, style.baseline());
            below = slot ? std::max(below, style.height - style.baseline()) : style.height - style.baseline();
        }
        tallest = result.firstBaseline + below;
    }
    struct Placed
    {
        std::size_t item, line;
    };
    std::vector<Placed> placed;
    const auto &lineFace = *result.styles[0].face; // break rules come from the first style's font atlas
    unsigned slot = 0, previous = 0, previousClass = lineFace.firstClass, usedSlots = 0;
    float pen = 0.f, y = 0.f, width = 0.f, widest = 0.f, breakWidth = 0.f, breakPen = 0.f;
    std::size_t breakUnit = 0, breakItem = 0;
    bool afterSpace = false, afterFrameBegin = false;
    std::optional<std::size_t> open;
    float openRight = 0.f;
    const auto inline_done = [&] {
        previous = previousClass = 0;
        afterSpace = false;
        width = pen;
    };
    const auto next_line = [&](std::size_t unit, float closed) {
        result.lines.push_back({unit, closed});
        widest = std::max(widest, closed);
        y += result.gap + tallest;
        if (!layout.retail)
            tallest = result.styles[slot].height;
    };
    for (std::size_t i = 0; i < result.units.size(); ++i)
    {
        const auto &unit = result.units[i];
        const auto &style = result.styles[unit.slot];
        const bool framed = std::exchange(afterFrameBegin, unit.kind == TextUnitKind::FrameBegin);
        if (unit.kind == TextUnitKind::Style)
        {
            slot = unit.slot;
            usedSlots |= 1u << slot;
            previous = 0;
            if (!layout.retail && style.height > tallest)
            {
                tallest = style.height;
                baselineSlot = slot;
            }
            continue;
        }
        if (unit.kind == TextUnitKind::FrameBegin)
        {
            previous = 0;
            continue;
        }
        if (unit.kind == TextUnitKind::FrameEnd)
        {
            if (!open)
                continue;
            pen += openRight;
            float top = y, bottom = y;
            for (unsigned used = 0; used < textStyleSlots; ++used)
                if (usedSlots >> used & 1)
                {
                    const auto from = y - result.styles[used].baseline();
                    top = std::min(top, from);
                    bottom = std::max(bottom, from + result.styles[used].height);
                }
            auto &item = result.items[*open];
            item.min.y = top;
            item.max = {pen, bottom};
            open.reset();
            inline_done();
            continue;
        }
        if (unit.kind == TextUnitKind::Image || unit.kind == TextUnitKind::Nested)
        {
            TextItem item{unit.kind, unit.name, text_style_index(layout, job, unit.slot), false, {pen, 0.f}, {}};
            const float aspect = unit.image.height > 0.f ? unit.image.width / unit.image.height : 0.f;
            if (framed && unit.kind == TextUnitKind::Image)
            {
                item.frame = true;
                item.max.x = pen;
                open = result.items.size();
                usedSlots = 1u << unit.slot;
                openRight = unit.image.width * unit.image.cutRight;
                pen += unit.image.width * unit.image.cutLeft;
            }
            else
            {
                pen += aspect * style.height * style.xScale;
                item.min.y = y - style.baseline();
                item.max = {pen, item.min.y + style.height};
            }
            placed.push_back({result.items.size(), result.lines.size()});
            result.items.push_back(std::move(item));
            inline_done();
            continue;
        }
        const auto *glyph = style.face->glyph(unit.codepoint);
        if (!glyph)
            continue;
        const float scale = style.height * style.xScale;
        const float start = pen + glyph->kern(previous) * scale;
        pen = start + glyph->advance * scale;
        previous = unit.codepoint;
        if (open)
            continue;
        if (unit.codepoint == ' ')
        {
            afterSpace = true;
            continue;
        }
        if (unit.codepoint == '\n')
        {
            next_line(i, width);
            pen = 0.f;
            breakItem = result.items.size();
        }
        else
        {
            if (lineFace.breaks(previousClass, glyph->breakClass, afterSpace))
            {
                breakWidth = width;
                breakPen = start;
                breakUnit = i;
                breakItem = result.items.size();
            }
            if (wrap < pen)
            {
                const float down = result.gap + tallest;
                for (auto moved = breakItem; moved < result.items.size(); ++moved)
                {
                    auto &item = result.items[moved];
                    item.min = {item.min.x - breakPen, item.min.y + down};
                    item.max = {item.max.x - breakPen, item.max.y + down};
                    placed[moved].line = result.lines.size() + 1;
                }
                next_line(breakUnit, breakWidth);
                pen -= breakPen;
                breakItem = result.items.size();
            }
        }
        previousClass = glyph->breakClass;
        afterSpace = false;
        width = pen;
    }
    widest = std::max(widest, pen);
    result.lastWidth = pen;
    const auto most = std::max(fitWidth, widest);
    result.fit = most > 0.f ? fitWidth / most : 1.f;
    result.measured = {result.fit * widest, result.fit * widest, y + tallest, y + tallest};
    if (!layout.retail)
    {
        result.firstBaseline = result.styles[baselineSlot].baseline();
        for (const auto &[index, line] : placed)
        {
            auto &item = result.items[index];
            // S3 aligns inline items to the widest line and shrinks them around their own centre.
            const auto closed = line < result.lines.size() ? result.lines[line].width : result.lastWidth;
            float move = result.lines.empty() ? 0.f : (widest - closed) * result.align;
            const float across = item.max.x - item.min.x;
            if (result.fit < 1.f)
                move -= (across - across * result.fit) * .5f;
            item.min = times({item.min.x + move, item.min.y}, result.fit);
            item.max = times({item.max.x + move, item.max.y}, result.fit);
        }
    }
    for (auto &item : result.items)
    {
        item.min.y += result.firstBaseline;
        item.max.y += result.firstBaseline;
    }
    return result;
}

// A nested RUI multiplies its own colours by those of the layout that hosts it.
struct TextParent
{
    std::array<float, 12> matrix{1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f};
    std::array<float, 4> tint{1.f, 1.f, 1.f, 1.f};
    float blend = 1.f, desaturate = 0.f;
};
struct TextOptions
{
    std::optional<TextParent> parent;
    bool displayEncoded = true; // false when the target is linear or sRGB, as in game
    bool forceVisible = false;  // an explicit text sample shows even where the callback would fade it in
};

struct TextRun
{
    std::shared_ptr<NativeTypeface> face;
    ImVec2 size{1.f, 1.f}; // transform size the quads are relative to, pixels
    std::vector<TextStyleData> styles;
    std::vector<TextSegment> segments;
    std::vector<std::array<ImVec2, 4>> quads; // text-space pixels: top left, top right, bottom right, bottom left
};

// The engine's strips: each quad spans from one glyph gap to the next and samples both neighbours, so
// overlapping outlines and shadows merge instead of blending twice.
TextRun build_text(const TextLayout &text, ImVec2 pixels, const TextOptions &options = {})
{
    TextRun run;
    run.face = text.styles[0].face;
    run.size = pixels;
    for (const auto &style : text.styles)
    {
        auto gpu = style.gpu;
        if (options.parent)
        {
            gpu.matrix = color_rows(options.parent->matrix, gpu.matrix);
            for (unsigned c = 0; c < 4; ++c)
                gpu.tint[c] *= options.parent->tint[c];
            gpu.blend *= options.parent->blend;
            gpu.desaturate = options.parent->desaturate;
        }
        run.styles.push_back(gpu);
    }
    const bool reveal = options.forceVisible && std::none_of(text.styles.begin(), text.styles.end(),
                                                             [](const TextStyle &style) { return style.visible(); });
    if (reveal)
        for (auto &style : run.styles)
            style.fill[3] = 1.f;
    if (!(pixels.x != 0.f && pixels.y != 0.f))
        return run;

    struct Placed
    {
        const NativeGlyph *glyph;
        float pen;
    };
    struct Edge
    {
        float x = 0.f, top = 0.f, bottom = 0.f;
    };
    std::array<Placed, 2> held{}; // the last 2 visible glyphs, older first
    unsigned count = 0;
    Edge left;
    float baseline = text.firstBaseline, pen = 0.f;
    std::size_t line = 0;
    if (!text.lines.empty())
        pen = (pixels.x - text.lines[0].width) * text.align;

    unsigned slot = 0, previous = 0;
    float xs = 0.f, ys = 0.f;
    std::array<float, 4> pad{};
    const TextStyle *style = nullptr;
    const auto select = [&](unsigned next) {
        slot = next;
        style = &text.styles[slot];
        xs = text.fit * style->xScale * style->height;
        ys = style->height + (style->height * text.fit - style->height) * text.fitHeight;
        const float grow = style->outline + std::max(style->dilate, 0.f);
        const float blur = style->blur * .5f, soft = style->softness * .5f;
        pad = {std::max(blur - style->shadowX, soft) + grow, std::max(blur - style->shadowY, soft) + grow,
               std::max(blur + style->shadowX, soft) + grow, std::max(blur + style->shadowY, soft) + grow};
    };
    select(0);
    const auto strip = [&](const Placed &a, const Placed &b, const Edge &right) {
        TextSegment segment;
        const auto map = [&](const Placed &placed) {
            const auto &glyph = *placed.glyph;
            const float sx = xs != 0.f ? style->face->proportionScale.x * glyph.proportion / xs : 0.f;
            const float sy = ys != 0.f ? style->face->proportionScale.y * glyph.proportion / ys : 0.f;
            return std::array<float, 4>{sx, sy, glyph.base.x - placed.pen * sx, glyph.base.y - baseline * sy};
        };
        segment.mapA = map(a);
        segment.mapB = map(b);
        segment.boundsA = a.glyph->bounds;
        segment.boundsB = b.glyph->bounds;
        segment.proportion = {a.glyph->proportion, b.glyph->proportion};
        segment.style = slot;
        segment.displayEncoded = options.displayEncoded;
        run.segments.push_back(segment);
        run.quads.push_back({ImVec2{left.x, baseline + left.top}, ImVec2{right.x, baseline + right.top},
                             ImVec2{right.x, baseline + right.bottom}, ImVec2{left.x, baseline + left.bottom}});
        left = right;
    };
    const auto across = [&](std::initializer_list<const NativeGlyph *> glyphs, float x) {
        Edge edge{x, std::numeric_limits<float>::max(), std::numeric_limits<float>::lowest()};
        for (const auto *glyph : glyphs)
        {
            edge.top = std::min(edge.top, glyph->min.y * ys - pad[1]);
            edge.bottom = std::max(edge.bottom, glyph->max.y * ys + pad[3]);
        }
        return edge;
    };
    const auto flush = [&] {
        if (!count)
            return;
        const auto &last = held[1];
        const auto &first = count > 1 ? held[0] : last;
        // S3 leaves one more pixel at the end of a run.
        const float x = last.glyph->max.x * xs + last.pen + pad[2] + (text.retail ? 0.f : 1.f);
        strip(first, last, across({first.glyph, last.glyph}, x));
        count = 0;
    };
    const auto add = [&](const NativeGlyph &glyph, float at) {
        if (glyph.empty() || !(style->visible() || reveal))
            return;
        if (!count)
            left = across({&glyph}, glyph.min.x * xs + at - pad[0]);
        else if (count == 1)
        {
            const auto both = across({held[1].glyph, &glyph}, left.x);
            left = both;
        }
        else
            strip(held[0], held[1],
                  across({held[0].glyph, held[1].glyph, &glyph},
                         ((held[0].glyph->max.x + glyph.min.x) * xs + held[0].pen + at) * .5f));
        held = {held[1], Placed{&glyph, at}};
        count = std::min(count + 1, 2u);
    };

    bool afterFrameBegin = false;
    float openRight = 0.f;
    for (std::size_t i = 0; i < text.units.size(); ++i)
    {
        const auto &unit = text.units[i];
        const bool framed = std::exchange(afterFrameBegin, unit.kind == TextUnitKind::FrameBegin);
        if (unit.kind != TextUnitKind::Glyph)
        {
            flush();
            previous = 0;
            if (unit.kind == TextUnitKind::Style)
                select(unit.slot);
            else if (unit.kind == TextUnitKind::FrameEnd)
                pen += std::exchange(openRight, 0.f);
            else if (unit.kind == TextUnitKind::Image && framed)
            {
                pen += unit.image.width * unit.image.cutLeft;
                openRight = unit.image.width * unit.image.cutRight;
            }
            else if (unit.kind != TextUnitKind::FrameBegin && unit.image.height > 0.f)
                pen += unit.image.width / unit.image.height * xs;
            continue;
        }
        const auto *glyph = style->face->glyph(unit.codepoint);
        const bool turn = line < text.lines.size() && i >= text.lines[line].start;
        if (turn)
        {
            flush();
            ++line;
            baseline += ys + text.gap;
            pen = (pixels.x - (line < text.lines.size() ? text.lines[line].width : text.lastWidth)) * text.align;
        }
        if (!glyph)
            continue;
        if (!turn)
            pen += (style->tracking + glyph->kern(previous)) * xs;
        add(*glyph, pen);
        pen += glyph->advance * xs;
        previous = unit.codepoint;
    }
    flush();
    return run;
}

// Transform size in the pixels a RUI is authored in, from the evaluated frame.
ImVec2 text_pixels(const Layout &layout, const Frame &frame)
{
    return {length({frame.x.x * layout.width, frame.x.y * layout.height}),
            length({frame.y.x * layout.width, frame.y.y * layout.height})};
}

// Draws a run with the native shader. `quad(texture, xy, uv, color)` puts 1 quad in the draw list; xy is in
// layout space (Frame::at), and it may cut the quad as long as it interpolates uv with xy.
template <class Quad> void draw_text(ImDrawList &painter, const TextRun &run, const Frame &frame, Quad &&quad)
{
    if (run.segments.empty() || !run.face || !run.face->pipeline || !run.face->atlas)
        return;
    const auto texture = reinterpret_cast<ImTextureID>(run.face->atlas->view.Get());
    // The segment number travels in 24 bits of vertex colour; longer text uses more than 1 table.
    constexpr std::size_t addressable = std::size_t(1) << 24;
    for (std::size_t first = 0; first < run.segments.size(); first += addressable)
    {
        const auto count = std::min(addressable, run.segments.size() - first);
        const TextPipeline::Command command{run.face->pipeline.get(), run.styles.size(), count};
        const auto styleBytes = run.styles.size() * sizeof(TextStyleData), segmentBytes = count * sizeof(TextSegment);
        Bytes data(sizeof(command) + styleBytes + segmentBytes);
        std::memcpy(data.data(), &command, sizeof(command));
        std::memcpy(data.data() + sizeof(command), run.styles.data(), styleBytes);
        std::memcpy(data.data() + sizeof(command) + styleBytes, run.segments.data() + first, segmentBytes);
        painter.AddCallback(TextPipeline::bind, data.data(), data.size());
        for (std::size_t i = 0; i < count; ++i)
        {
            const auto &uv = run.quads[first + i];
            std::array<ImVec2, 4> xy;
            for (unsigned corner = 0; corner < 4; ++corner)
                xy[corner] = frame.at(uv[corner].x / run.size.x, uv[corner].y / run.size.y);
            quad(texture, xy, uv, IM_COL32(i & 255, i >> 8 & 255, i >> 16 & 255, 255));
        }
        painter.AddCallback(TextPipeline::unbind, nullptr);
        painter.AddCallback(ImDrawCallback_ResetRenderState, nullptr);
    }
}

template <class Callback> void visit_glyphs(const NativeTypeface &face, const std::string &text, Callback &&callback)
{
    const auto *cursor = text.data();
    const auto *end = cursor + text.size();
    while (cursor < end)
    {
        unsigned codepoint = 0;
        const auto length = ImTextCharFromUtf8(&codepoint, cursor, end);
        if (length <= 0)
            break;
        cursor += length;
        callback(codepoint, face.glyph(codepoint));
    }
}

// Plain-string measure of 1 font: em width and line count times height.
ImVec2 native_text_size(const NativeTypeface &face, const std::string &text, float height)
{
    float width = 0.f, current = 0.f;
    unsigned rows = 1, previous = 0;
    visit_glyphs(face, text, [&](unsigned codepoint, const NativeGlyph *glyph) {
        if (codepoint == '\n')
        {
            width = std::max(width, current);
            current = 0.f;
            ++rows;
        }
        else if (glyph)
            current += glyph->advance + glyph->kern(previous);
        previous = codepoint;
    });
    if (text.ends_with('\n'))
        --rows;
    return {std::max(width, current) * height, rows * height};
}

} // namespace native_rui_preview
