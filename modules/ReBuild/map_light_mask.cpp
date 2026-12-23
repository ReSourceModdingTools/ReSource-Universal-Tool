#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <wrl/client.h>
#include "modules/ReBuild/map_light_mask.hpp"
#include "engine/ui_thumbnails.hpp"
#include "formats/map_material_roles.hpp"
#include "formats/material.hpp"
#include "formats/shader_vertex_alpha.hpp"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstring>
#include <optional>

namespace rsr::map
{
namespace
{
double linear(double x)
{
    return x <= .04045 ? x / 12.92 : std::pow((x + .055) / 1.055, 2.4);
}
struct Picture
{
    unsigned width{}, height{};
    bool srgb{};
    std::vector<std::uint8_t> rgba;
    // 0-1, between texels when the pictures of a material differ in size. u and v are in 0-1.
    double at(double u, double v, unsigned channel) const
    {
        const double x = u * width - .5, y = v * height - .5, left = std::floor(x), top = std::floor(y), a = x - left,
                     b = y - top;
        const auto texel = [&](int i, int j) {
            const int w = int(width), h = int(height);
            return rgba[(std::size_t((j + h) % h) * width + std::size_t((i + w) % w)) * 4 + channel] / 255.;
        };
        const int i = int(left), j = int(top);
        if (a == 0 && b == 0)
            return texel(i, j);
        return (texel(i, j) * (1 - a) + texel(i + 1, j) * a) * (1 - b) +
               (texel(i, j + 1) * (1 - a) + texel(i + 1, j + 1) * a) * b;
    }
};
struct Bindings
{
    std::map<std::string, unsigned, std::less<>> textures; // slots
    std::optional<ShaderFloat> opacity;                    // the opacity constant, when it is used
};
Bindings bindings(const Bytes &code)
{
    Bindings out;
    Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;
    D3D11_SHADER_DESC desc{};
    if (FAILED(D3DReflect(code.data(), code.size(), __uuidof(ID3D11ShaderReflection),
                          reinterpret_cast<void **>(reflection.GetAddressOf()))) ||
        FAILED(reflection->GetDesc(&desc)))
        throw Error("its pixel shader cannot be read");
    for (unsigned i = 0; i < desc.BoundResources; ++i)
        if (D3D11_SHADER_INPUT_BIND_DESC bind{};
            SUCCEEDED(reflection->GetResourceBindingDesc(i, &bind)) && bind.Type == D3D_SIT_TEXTURE && bind.Name)
            out.textures.emplace(bind.Name, bind.BindPoint);
    for (unsigned i = 0; i < desc.ConstantBuffers; ++i)
    {
        auto *buffer = reflection->GetConstantBufferByIndex(i);
        D3D11_SHADER_BUFFER_DESC bd{};
        if (!buffer || FAILED(buffer->GetDesc(&bd)) || !bd.Name)
            continue;
        std::string name(bd.Name);
        for (auto &c : name)
            c = char(std::tolower(static_cast<unsigned char>(c)));
        D3D11_SHADER_VARIABLE_DESC vd{};
        if (material_constant_buffer(name) &&
            SUCCEEDED(buffer->GetVariableByName("c_opacity")->GetDesc(&vd)) && vd.uFlags & D3D_SVF_USED)
            out.opacity = ShaderFloat{std::nullopt, name, vd.StartOffset};
    }
    return out;
}
std::optional<float> number(const ShaderFloat &from, const MaterialPreviewInfo &info)
{
    if (from.value)
        return from.value;
    float value = 0;
    if (!material_constant_buffer(from.buffer) || from.offset + sizeof(value) > info.uber.size())
        return std::nullopt;
    std::memcpy(&value, info.uber.data() + from.offset, sizeof(value));
    return std::isfinite(value) ? std::optional(value) : std::nullopt;
}
}
LightMask make_light_mask(unsigned width, unsigned height, std::vector<std::uint8_t> share)
{
    if (!width || !height || share.size() != std::size_t(width) * height)
        throw Error("its picture is empty");
    LightMask out;
    out.levels.push_back({width, height, std::move(share)});
    // Means are made from full precision values, so rounding does not add up over the levels.
    std::vector<float> values(out.levels[0].share.begin(), out.levels[0].share.end());
    while (width > 1 || height > 1)
    {
        // Every texel is the mean of the part of the level below it covers, also where a size is odd.
        const auto shrink = [&](unsigned &size, std::size_t lines, auto &&at) {
            const unsigned half = std::max(1u, size / 2);
            const double each = double(size) / half;
            std::vector<float> next(std::size_t(half) * lines);
            for (std::size_t line = 0; line < lines; ++line)
                for (unsigned i = 0; i < half; ++i)
                {
                    const double from = i * each, to = from + each;
                    double sum = 0;
                    for (auto k = unsigned(from); k < size && k < to; ++k)
                        sum += (std::min(to, k + 1.) - std::max(from, double(k))) * values[at(line, k, size)];
                    next[at(line, i, half)] = float(sum / each);
                }
            values = std::move(next);
            size = half;
        };
        if (width > 1)
            shrink(width, height, [](std::size_t line, unsigned i, unsigned size) { return line * size + i; });
        if (height > 1)
            shrink(height, width,
                   [w = width](std::size_t line, unsigned i, unsigned) { return std::size_t(i) * w + line; });
        LightMask::Level level{width, height, std::vector<std::uint8_t>(values.size())};
        for (std::size_t i = 0; i < values.size(); ++i)
            level.share[i] = std::uint8_t(std::lround(values[i]));
        out.levels.push_back(std::move(level));
    }
    return out;
}
LightMasks::LightMasks(std::span<const Package> source, Find finder) : packages(source), find(std::move(finder)) {}
std::shared_ptr<const LightMask> LightMasks::read(std::uint64_t material) const
{
    const auto [owner, asset] = find(material, "matl");
    if (!asset)
        throw Error("it is not in the loaded game packages");
    auto info = material_preview_info(packages, *owner, *asset);
    if (!info.shader_set)
        throw Error("it has no shader");
    auto code = native_pixel_shader_code(packages, info.shader_set, owner);
    // What a blended material leaves of the light behind it.
    enum class Behind
    {
        none,
        opacity,         // 1 - opacity
        reverse_opacity, // opacity
        color,           // the colour drawn over it
        reverse_color,
        all // it only adds light
    } behind = Behind::none;
    const auto state = info.render_states.empty() ? 0u : std::uint32_t(info.render_states.front().blend_states[0]);
    if (state >> 1 & 1)
    {
        const auto source = D3D11_BLEND((state >> 2 & 31) + 1), target = D3D11_BLEND((state >> 7 & 31) + 1);
        if (D3D11_BLEND_OP((state >> 12 & 7) + 1) != D3D11_BLEND_OP_ADD)
            throw Error("its blend mode does not say how much light passes");
        switch (target)
        {
        case D3D11_BLEND_ZERO:
            behind = source == D3D11_BLEND_DEST_COLOR ? Behind::color : Behind::none;
            break;
        case D3D11_BLEND_ONE:
            behind = Behind::all;
            break;
        case D3D11_BLEND_SRC_COLOR:
            behind = Behind::color;
            break;
        case D3D11_BLEND_INV_SRC_COLOR:
            behind = Behind::reverse_color;
            break;
        case D3D11_BLEND_SRC_ALPHA:
            behind = Behind::reverse_opacity;
            break;
        case D3D11_BLEND_INV_SRC_ALPHA:
            behind = Behind::opacity;
            break;
        default:
            throw Error("its blend mode does not say how much light passes");
        }
    }
    if (behind == Behind::all)
        return std::make_shared<const LightMask>(make_light_mask(1, 1, {0}));
    // Cutouts drop their pixels in the colour pass, or in the depth prepass, which can be a material of its own. The
    // prepass only counts when the colour pass draws where it left its depth.
    bool cut = !code.empty() && shader_discards(code);
    std::string unknown; // why nobody can tell whether the prepass drops pixels
    if (const auto pass = info.pass_materials[unsigned(MaterialPass::depth_prepass)];
        !cut && behind == Behind::none && pass && !material_draws_alone(info))
    {
        const auto [from, prepass] = find(pass, "matl");
        if (!prepass)
            unknown = "its depth prepass material " + hex64(pass) + " is not in the loaded game packages";
        else
        {
            auto depth = material_preview_info(packages, *from, *prepass);
            auto drops = depth.shader_set ? native_pixel_shader_code(packages, depth.shader_set, from) : Bytes{};
            if (!drops.empty() && shader_discards(drops))
            {
                cut = true;
                info = std::move(depth);
                code = std::move(drops);
            }
        }
    }
    if (!cut && behind == Behind::none && unknown.empty())
        return nullptr;
    if (code.empty())
        throw Error(unknown.empty() ? "its shader draws no colour" : unknown);
    // A pixel stays when it passes every test, so the highest reference counts.
    std::optional<float> reference;
    if (cut)
        for (const auto &limit : discard_references(code))
            if (const auto value = number(limit, info))
                reference = std::max(reference.value_or(*value), *value);
    if (behind == Behind::none && !reference && unknown.empty())
        throw Error("its shader drops pixels by something else than an alpha limit");
    const auto names = bindings(code);
    const auto picture = [&](std::string_view name) -> std::optional<Picture> {
        const auto slot = names.textures.find(name);
        if (slot == names.textures.end() || slot->second >= info.textures.size() || !info.textures[slot->second])
            return std::nullopt;
        const auto [package, texture] = find(info.textures[slot->second], "txtr");
        if (!texture)
            throw Error("its texture \"" + std::string(name) + "\" is not in the loaded game packages");
        auto exported = export_rpak_texture(*package, *texture);
        ui::ThumbSource source;
        source.dds = std::make_shared<const std::vector<std::uint8_t>>(std::move(exported.files.at(0).bytes));
        const auto shape = ui::texture_source_info(source);
        if (shape.cube || shape.volume)
            throw Error("its texture \"" + std::string(name) + "\" is not a flat picture");
        auto image = ui::decode_texture_mip(source, 0);
        if (!image.width || !image.height || image.rgba.size() < std::size_t(image.width) * image.height * 4)
            throw Error("its texture \"" + std::string(name) + "\" is empty");
        return Picture{unsigned(image.width), unsigned(image.height), shape.srgb, std::move(image.rgba)};
    };
    const auto albedo = picture("albedoTexture"), multiplied = picture("opacityMultiplyTexture");
    if (!unknown.empty())
    {
        // Pictures without a single see-through texel leave nothing to drop.
        for (const auto &[from, channel] : {std::pair(&albedo, 3u), std::pair(&multiplied, 0u)})
            for (std::size_t i = channel; *from && i < (*from)->rgba.size(); i += 4)
                if ((*from)->rgba[i] != 255)
                    throw Error(unknown);
        return nullptr;
    }
    if (!albedo)
        throw Error("its shader has no albedo texture");
    double constant = 1;
    if (names.opacity && behind != Behind::none)
        if (const auto value = number(*names.opacity, info))
            constant = *value;
    const unsigned width = std::max(albedo->width, multiplied ? multiplied->width : 0u),
                   height = std::max(albedo->height, multiplied ? multiplied->height : 0u);
    std::vector<std::uint8_t> share(std::size_t(width) * height);
    bool passes = false;
    const bool colored = behind == Behind::color || behind == Behind::reverse_color;
    for (unsigned y = 0; y < height; ++y)
        for (unsigned x = 0; x < width; ++x)
        {
            const double u = (x + .5) / width, v = (y + .5) / height;
            double opacity = albedo->at(u, v, 3);
            if (multiplied)
                opacity *= multiplied->at(u, v, 0);
            double stops = 1;
            if (reference && opacity < *reference)
                stops = 0;
            else if (colored)
            {
                double color = 0;
                for (unsigned c = 0; c < 3; ++c)
                {
                    const double value = albedo->at(u, v, c);
                    color += (albedo->srgb ? linear(value) : value) / 3;
                }
                stops = behind == Behind::color ? 1 - color : color;
            }
            else if (behind == Behind::opacity)
                stops = opacity * constant;
            else if (behind == Behind::reverse_opacity)
                stops = 1 - opacity * constant;
            const auto stored = std::uint8_t(std::lround(std::clamp(stops, 0., 1.) * 255));
            passes |= stored != 255;
            share[std::size_t(y) * width + x] = stored;
        }
    if (!passes)
        return nullptr;
    auto out = make_light_mask(width, height, std::move(share));
    if (const auto placed = texture_placement(code, names.textures.find("albedoTexture")->second))
        for (std::size_t axis = 0; axis < 2; ++axis)
        {
            const auto &from = (*placed)[axis];
            const auto a = number(from.scale[0], info), b = number(from.scale[1], info);
            const auto moved = from.offset ? number(*from.offset, info) : std::optional(0.f);
            if (!a || !b || !moved)
                throw Error("its shader places the texture by values the material does not hold");
            out.placement[axis] = {*a, *b, *moved};
        }
    return std::make_shared<const LightMask>(std::move(out));
}
void LightMasks::read(std::span<const std::uint64_t> materials, const ParallelOptions &options)
{
    std::vector<std::pair<std::uint64_t, Entry *>> work;
    for (const auto material : materials)
        if (const auto [at, added] = entries.try_emplace(material); added)
            work.push_back({material, &at->second});
    // 1 job per worker: each keeps its texture decoder for all the materials it takes.
    const std::size_t threads = options.workers ? std::min(options.workers, map_available_cpus()) : map_available_cpus();
    std::atomic_size_t next{0};
    const auto stats = map_parallel_for(std::min(threads, work.size()), options, [&](std::size_t) {
        const ui::TextureDecodeSession session;
        for (std::size_t i; (i = next.fetch_add(1)) < work.size();)
        {
            if (options.cancel && options.cancel->load())
                return;
            try
            {
                work[i].second->mask = read(work[i].first);
            }
            catch (const std::exception &e)
            {
                work[i].second->problem = e.what();
            }
        }
    });
    if (stats.cancelled || (options.cancel && options.cancel->load()))
        throw Error("Reading see-through surfaces was cancelled");
}
std::shared_ptr<const LightMask> LightMasks::mask(std::uint64_t material) const
{
    const auto at = entries.find(material);
    return at == entries.end() ? nullptr : at->second.mask;
}
std::string LightMasks::problem(std::uint64_t material) const
{
    const auto at = entries.find(material);
    return at == entries.end() ? "it was not read" : at->second.problem;
}
}
