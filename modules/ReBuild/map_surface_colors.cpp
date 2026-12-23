#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <wrl/client.h>
#include "modules/ReBuild/map_surface_colors.hpp"
#include "modules/ReBuild/map_light_mask.hpp"
#include "engine/ui_thumbnails.hpp"
#include "formats/map_material_roles.hpp"
#include "formats/material.hpp"
#include "formats/model_preview.hpp"
#include "formats/shader_vertex_alpha.hpp"
#include "foundation/load_trace.hpp"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <vector>

namespace rsr::map
{
namespace
{
// Texels per axis a material is read at. Light mixes over whole surfaces, so a small mip holds all that counts.
constexpr unsigned sample_edge = 64;

double linear(double x)
{
    return x <= .04045 ? x / 12.92 : std::pow((x + .055) / 1.055, 2.4);
}
struct Names
{
    std::map<std::string, unsigned, std::less<>> textures; // bind points
    std::map<std::string, unsigned, std::less<>> colors;   // byte offsets of float3 and float4 constants
};
Names shader_names(const Bytes &code)
{
    Names out;
    Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;
    D3D11_SHADER_DESC desc{};
    if (FAILED(D3DReflect(code.data(), code.size(), __uuidof(ID3D11ShaderReflection),
                          reinterpret_cast<void **>(reflection.GetAddressOf()))) ||
        FAILED(reflection->GetDesc(&desc)))
        throw Error("its pixel shader cannot be read");
    for (unsigned i = 0; i < desc.BoundResources; ++i)
    {
        D3D11_SHADER_INPUT_BIND_DESC bind{};
        if (SUCCEEDED(reflection->GetResourceBindingDesc(i, &bind)) && bind.Type == D3D_SIT_TEXTURE && bind.Name)
            out.textures.emplace(bind.Name, bind.BindPoint);
    }
    for (unsigned i = 0; i < desc.ConstantBuffers; ++i)
    {
        auto *buffer = reflection->GetConstantBufferByIndex(i);
        D3D11_SHADER_BUFFER_DESC bd{};
        if (!buffer || FAILED(buffer->GetDesc(&bd)) || !bd.Name)
            continue;
        std::string name(bd.Name);
        for (auto &c : name)
            c = char(std::tolower(static_cast<unsigned char>(c)));
        if (!material_constant_buffer(name))
            continue;
        for (unsigned v = 0; v < bd.Variables; ++v)
        {
            D3D11_SHADER_VARIABLE_DESC vd{};
            if (SUCCEEDED(buffer->GetVariableByIndex(v)->GetDesc(&vd)) && vd.Name && vd.Size >= 3 * sizeof(float))
                out.colors.emplace(vd.Name, vd.StartOffset);
        }
        break;
    }
    return out;
}
struct Image
{
    unsigned width{}, height{};
    std::vector<std::array<float, 4>> texels; // linear colour, alpha as stored
    const std::array<float, 4> &at(double u, double v) const
    {
        const auto wrap = [](double x, unsigned size) {
            return std::min(size - 1, unsigned((x - std::floor(x)) * size));
        };
        return texels[std::size_t(wrap(v, height)) * width + wrap(u, width)];
    }
};
// One texture of a material: the mip it is read at, before and after it is decoded with all the others.
struct Picture
{
    std::string name; // what the shader calls it
    bool srgb{};
    ui::TexturePlane plane;
    ui::DecodedPlane decoded;
};
// The decoded mip as linear colour, alpha as stored.
Image linear_image(const Picture &from)
{
    if (!from.decoded.problem.empty())
        throw Error(from.decoded.problem);
    const auto &picture = from.decoded.image;
    Image result{picture.width, picture.height, {}};
    const auto count = std::size_t(picture.width) * picture.height;
    if (!count || picture.rgba.size() < count * 4)
        throw Error("its texture \"" + from.name + "\" is empty");
    result.texels.resize(count);
    for (std::size_t i = 0; i < count; ++i)
        for (std::size_t c = 0; c < 4; ++c)
        {
            const double value = picture.rgba[i * 4 + c] / 255.;
            result.texels[i][c] = float(c < 3 && from.srgb ? linear(value) : value);
        }
    return result;
}
long long milliseconds_since(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
}
}
struct SurfaceColors::Entry
{
    std::optional<CompileSurfaceColor> mean;
    std::string problem;
    Image image; // colour x tint, share of each texel that is there
    bool two_sided{};
};
// A material between the steps of a read: prepared on a worker, its textures decoded with those of every other
// material, finished on a worker.
struct SurfaceColors::Job
{
    std::uint64_t material{};
    Entry *entry{};
    std::optional<Picture> albedo, opacity; // no albedo: the material cannot be read, its entry says why
    std::array<float, 3> tint{1, 1, 1};
    bool open{}, two_sided{};
    // What else is wrong with it. Told when the albedo itself can be read: that is looked at first.
    std::optional<std::string> later;
};
struct SurfaceColors::Decoder
{
    ui::TextureBatchDecoder gpu;
};
SurfaceColors::SurfaceColors(std::span<const Package> source, Find finder)
    : packages(source), find(std::move(finder)), decoder(std::make_unique<Decoder>())
{
}
SurfaceColors::~SurfaceColors() = default;
void SurfaceColors::prepare(Job &job) const
{
    const auto [owner, asset] = find(job.material, "matl");
    if (!asset)
        throw Error("it is not in the loaded game packages");
    const auto info = material_preview_info(packages, *owner, *asset);
    if (!info.shader_set)
        throw Error("it has no shader");
    const auto code = native_pixel_shader_code(packages, info.shader_set, owner);
    if (code.empty())
        throw Error("its shader draws no colour");
    const auto names = shader_names(code);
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
        unsigned mip = 0;
        while (mip + 1 < shape.mips && (std::max(shape.width, shape.height) >> mip) > sample_edge)
            ++mip;
        Picture result;
        result.name = std::string(name);
        result.srgb = shape.srgb;
        result.plane = ui::texture_mip_plane(source, mip);
        return result;
    };
    job.albedo = picture("albedoTexture");
    if (!job.albedo)
        throw Error("its shader has no albedo texture");
    try
    {
        for (const std::string_view name : {"c_albedoTint", "c_L0_albedoTint"})
            if (const auto at = names.colors.find(name);
                at != names.colors.end() && at->second + sizeof(job.tint) <= info.uber.size())
            {
                std::memcpy(job.tint.data(), info.uber.data() + at->second, sizeof(job.tint));
                break;
            }
        for (const float c : job.tint)
            if (!std::isfinite(c) || c < 0)
                throw Error("its colour constant is not a colour");
        // Coverage counts only where the game uses it: blended materials, and cutouts, which can drop their pixels in
        // the depth prepass.
        bool open = false;
        if (!info.render_states.empty())
        {
            const auto &state = info.render_states.front();
            open = (state.blend_states[0] >> 1) & 1;
            job.two_sided = material_rasterizer_cull(state.rasterizer_flags) == unsigned(D3D11_CULL_NONE);
        }
        open = open || shader_discards(code);
        if (const auto pass = info.pass_materials[unsigned(MaterialPass::depth_prepass)]; !open && pass)
            if (const auto [from, prepass] = find(pass, "matl"); prepass)
                if (const auto set = material_preview_info(packages, *from, *prepass).shader_set)
                    if (const auto drops = native_pixel_shader_code(packages, set, from); !drops.empty())
                        open = shader_discards(drops);
        job.open = open;
        if (open)
            job.opacity = picture("opacityMultiplyTexture");
    }
    catch (const std::exception &e)
    {
        job.opacity.reset();
        job.later = e.what();
    }
}
void SurfaceColors::finish(Job &job) const
{
    auto &out = *job.entry;
    auto albedo = linear_image(*job.albedo);
    out.two_sided = job.two_sided;
    if (job.later)
        throw Error(*job.later);
    const auto opacity = job.opacity ? std::optional<Image>(linear_image(*job.opacity)) : std::nullopt;
    const auto &tint = job.tint;
    const bool open = job.open;
    std::array<double, 3> sum{}, plain{};
    double covered = 0;
    for (std::size_t i = 0; i < albedo.texels.size(); ++i)
    {
        auto &texel = albedo.texels[i];
        texel[3] = open ? texel[3] : 1;
        if (opacity)
            texel[3] *= opacity->at((double(i % albedo.width) + .5) / albedo.width,
                                    (double(i / albedo.width) + .5) / albedo.height)[0];
        for (std::size_t c = 0; c < 3; ++c)
        {
            // No surface sends back more light than it gets.
            texel[c] = std::min(texel[c] * tint[c], 1.f);
            sum[c] += double(texel[c]) * texel[3];
            plain[c] += texel[c];
        }
        covered += texel[3];
    }
    CompileSurfaceColor mean;
    for (std::size_t c = 0; c < 3; ++c)
        mean.albedo[c] = float(covered > 0 ? sum[c] / covered : plain[c] / double(albedo.texels.size()));
    mean.coverage = float(covered / double(albedo.texels.size()));
    mean.two_sided = out.two_sided;
    out.image = std::move(albedo);
    out.mean = mean;
}
void SurfaceColors::read(std::span<const std::uint64_t> materials, const ParallelOptions &options)
{
    std::vector<Job> jobs;
    for (const auto material : materials)
        if (const auto [at, added] = entries.try_emplace(material); added)
        {
            at->second = std::make_unique<Entry>();
            jobs.emplace_back();
            jobs.back().material = material;
            jobs.back().entry = at->second.get();
        }
    const auto start = std::chrono::steady_clock::now();
    const std::size_t threads = options.workers ? std::min(options.workers, map_available_cpus()) : map_available_cpus();
    const auto cancelled = [&] { return options.cancel && options.cancel->load(); };
    // 1 job per worker: each takes the next of `count` until none is left. A worker that decodes keeps 1 texture
    // decoder for all it takes.
    const auto each = [&](std::size_t count, bool decodes, const std::function<void(std::size_t)> &one) {
        std::atomic_size_t next{0};
        const auto stats = map_parallel_for(std::min(threads, count), options, [&](std::size_t) {
            std::optional<ui::TextureDecodeSession> session;
            if (decodes)
                session.emplace();
            for (std::size_t i; (i = next.fetch_add(1)) < count;)
            {
                if (cancelled())
                    return;
                one(i);
            }
        });
        if (stats.cancelled || cancelled())
            throw Error("Reading surface colours was cancelled");
    };
    const auto failed = [](Job &job, const std::exception &e) {
        job.albedo.reset();
        job.opacity.reset();
        job.entry->mean.reset();
        job.entry->problem = e.what();
    };
    // Shaders, constants and the stored texture planes: everything but the decoding.
    each(jobs.size(), false, [&](std::size_t i) {
        try
        {
            prepare(jobs[i]);
        }
        catch (const std::exception &e)
        {
            failed(jobs[i], e);
        }
    });
    const auto prepared = milliseconds_since(start);
    // The planes of all materials in 1 decode: 1 GPU device and 1 wait for it. A device per worker and a wait per
    // texture cost more than the decoding itself.
    std::vector<ui::TexturePlane> planes;
    std::vector<Picture *> owners;
    for (auto &job : jobs)
        for (auto *picture : {&job.albedo, &job.opacity})
            if (*picture)
            {
                planes.push_back(std::move((*picture)->plane));
                owners.push_back(&**picture);
            }
    std::vector<ui::DecodedPlane> decoded;
    bool together = true;
    if (!planes.empty())
    {
        try
        {
            decoded = decoder->gpu.decode(planes);
        }
        catch (const std::exception &e)
        {
            decoded.clear();
            load_trace(std::string("surface colours: the shared texture decode failed (") + e.what() +
                       "), each worker decodes its own");
        }
        if (decoded.size() != planes.size())
        {
            // As before the planes were decoded together: a decoder per worker, 1 plane at a time, the same pixels.
            together = false;
            decoded.assign(planes.size(), ui::DecodedPlane{});
            each(planes.size(), true, [&](std::size_t i) {
                try
                {
                    decoded[i].image = ui::decode_texture_plane(planes[i]);
                }
                catch (const std::exception &e)
                {
                    decoded[i].problem = e.what();
                }
            });
        }
    }
    for (std::size_t i = 0; i < owners.size(); ++i)
        owners[i]->decoded = std::move(decoded[i]);
    const auto drawn = milliseconds_since(start);
    each(jobs.size(), false, [&](std::size_t i) {
        if (!jobs[i].albedo)
            return; // prepare said why
        try
        {
            finish(jobs[i]);
        }
        catch (const std::exception &e)
        {
            failed(jobs[i], e);
        }
    });
    load_trace("surface colours: " + std::to_string(jobs.size()) + " materials, " + std::to_string(planes.size()) +
               " texture planes decoded " + (together ? "together" : "1 by 1") + "; prepare " +
               std::to_string(prepared) + " ms, decode " + std::to_string(drawn - prepared) + " ms, colours " +
               std::to_string(milliseconds_since(start) - drawn) + " ms");
}
std::optional<CompileSurfaceColor> SurfaceColors::color(std::uint64_t material) const
{
    const auto at = entries.find(material);
    return at == entries.end() ? std::nullopt : at->second->mean;
}
std::string SurfaceColors::problem(std::uint64_t material) const
{
    const auto at = entries.find(material);
    return at == entries.end() ? "it was not read" : at->second->problem;
}
CompileModelSurface SurfaceColors::surface(const ModelPreview &model, const LightMasks &masks) const
{
    CompileModelSurface out;
    out.model = model.name;
    // The coarsest detail level that draws anything: later ones can be empty.
    std::optional<std::uint32_t> lod;
    for (const auto &part : model.submeshes)
        if (part.bodymodel == 0 && part.index_count >= 3 && (!lod || part.lod > *lod))
            lod = part.lod;
    if (!lod)
        return out;
    struct Corner
    {
        std::array<std::array<float, 2>, 3> uv;
        std::uint32_t slot;
    };
    std::vector<Corner> corners;
    for (const auto &part : model.submeshes)
    {
        if (part.bodymodel || part.lod != *lod)
            continue;
        for (std::size_t i = part.first_index, end = i + part.index_count / 3 * 3; i < end; i += 3)
        {
            if (i + 2 >= model.indices.size())
                throw Error("Model \"" + model.name + "\" has triangles outside its index list");
            std::array<std::array<float, 3>, 3> triangle;
            Corner corner{{}, part.material_slot};
            for (std::size_t k = 0; k < 3; ++k)
            {
                const auto &vertex = model.vertices.at(model.indices[i + k]);
                triangle[k] = {float(vertex.position[0]), float(vertex.position[1]), float(vertex.position[2])};
                corner.uv[k] = vertex.uv;
                for (const float p : triangle[k])
                    if (!std::isfinite(p))
                        throw Error("Model \"" + model.name + "\" has a vertex that is not a number");
            }
            out.triangles.push_back(triangle);
            corners.push_back(corner);
        }
    }
    const auto families = std::max<std::size_t>(1, model.skin_families.size());
    out.skins.resize(families);
    out.skin_masks.resize(families);
    std::map<const LightMask *, std::uint32_t> places; // of the masks in out.masks
    for (std::size_t skin = 0; skin < families; ++skin)
        for (std::size_t triangle = 0; triangle < corners.size(); ++triangle)
        {
            const auto &corner = corners[triangle];
            std::size_t slot = corner.slot;
            if (skin < model.skin_families.size() && slot < model.skin_families[skin].size())
                slot = model.skin_families[skin][slot];
            CompileSurfaceColor color; // unread materials block light and send none on
            const auto entry = slot < model.materials.size() ? entries.find(model.materials[slot].guid) : entries.end();
            if (entry != entries.end() && entry->second->mean)
            {
                color = *entry->second->mean;
                const auto &image = entry->second->image;
                // Centres of 16 equal parts of the triangle.
                constexpr int parts = 4;
                std::array<double, 3> sum{}, plain{};
                double covered = 0;
                int count = 0;
                const auto add = [&](double a, double b) {
                    std::array<double, 2> uv{};
                    for (std::size_t k = 0; k < 2; ++k)
                        uv[k] = corner.uv[0][k] * (1 - a - b) + corner.uv[1][k] * a + corner.uv[2][k] * b;
                    if (!std::isfinite(uv[0]) || !std::isfinite(uv[1]))
                        return;
                    const auto &texel = image.at(uv[0], uv[1]);
                    for (std::size_t c = 0; c < 3; ++c)
                    {
                        sum[c] += double(texel[c]) * texel[3];
                        plain[c] += texel[c];
                    }
                    covered += texel[3];
                    ++count;
                };
                for (int i = 0; i < parts; ++i)
                    for (int j = 0; i + j < parts; ++j)
                    {
                        add((i + 1. / 3) / parts, (j + 1. / 3) / parts);
                        if (i + j + 1 < parts)
                            add((i + 2. / 3) / parts, (j + 2. / 3) / parts);
                    }
                if (count)
                {
                    for (std::size_t c = 0; c < 3; ++c)
                        color.albedo[c] = float(covered > 0 ? sum[c] / covered : plain[c] / count);
                    color.coverage = float(covered / count);
                }
            }
            if (slot < model.materials.size())
            {
                const auto guid = model.materials[slot].guid;
                if (auto mask = masks.mask(guid))
                {
                    const auto [at, added] = places.try_emplace(mask.get(), std::uint32_t(out.masks.size()));
                    if (added)
                        out.masks.push_back(std::move(mask));
                    out.skin_masks[skin].resize(corners.size(), CompileModelSurface::no_mask);
                    out.skin_masks[skin][triangle] = at->second;
                }
                else if (!masks.problem(guid).empty())
                    color.coverage = 1; // light stops where nobody knows what lets it through
            }
            out.skins[skin].push_back(color);
        }
    if (!out.masks.empty())
        for (const auto &corner : corners)
            out.uvs.push_back(corner.uv);
    return out;
}
}
