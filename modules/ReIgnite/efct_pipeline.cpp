#include "formats/efct_pipeline.hpp"
#include "formats/efct_program_internal.hpp"
#include "engine/efct_render.hpp"
#include "engine/efct_material_gpu.hpp"
#include "modules/ReIgnite/alpha/pipeline_d3d_device.h"
#include <foundation/core/render/preview/efct_alternate_view.h>
#include <fstream>
#include <iostream>
#include <iomanip>
#include <cstdlib>
// D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION: the largest 2D render target the preview device can create.
constexpr unsigned kD3D11MaxTexture2D = 16384;
namespace rsr
{
namespace pipeline_detail
{
using Microsoft::WRL::ComPtr;
void Check(bool value, const std::string &why)
{
    if (!value)
        throw Error(why);
}
struct PipelineSceneData
{
    EfctAlternateView::Settings alternateCamera;
    EfctPreviewDraw::Snapshot snapshot;
    EfctPreviewDraw::Renderer renderer;
    float fitDistance = 64, initialElevationRadians = 0, frameDelta = 1.f / 60;
};
std::array<double, 3> lastPixelEnergy{};
bool tracePixelEnergy = false;
// Exact authored HDR readback oracle, adapted only at scene/device data boundary.
#include "modules/ReIgnite/alpha/pipeline_render.inc"
static uint64_t CorpusNumber(const char *key, uint64_t fallback, uint64_t maximum)
{
    const char *raw = std::getenv(key);
    if (!raw)
        return fallback;
    Check(*raw != 0, "Empty corpus shard parameter");
    uint64_t value = 0;
    for (const char *p = raw; *p; ++p)
    {
        Check(*p >= '0' && *p <= '9', "Invalid corpus shard number");
        const uint64_t digit = uint64_t(*p - '0');
        Check(value <= (maximum - digit) / 10, "Corpus shard parameter exceeds bound");
        value = value * 10 + digit;
    }
    Check(value <= maximum, "Corpus shard parameter exceeds bound");
    return value;
}
static uint64_t CorpusMix(uint64_t value)
{
    value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ULL;
    value = (value ^ (value >> 27)) * 0x94d049bb133111ebULL;
    return value ^ (value >> 31);
}
const char *boolean(std::optional<bool> value)
{
    return value ? (*value ? "true" : "false") : "null";
}
}
EfctPipelineReceipt run_efct_pipeline_probe(std::span<const Package> packages, std::size_t effect_package,
                                            const fs::path &output, const EfctPipelineOptions &options)
{
    using namespace pipeline_detail;
    Check(effect_package < packages.size(), "Effect package index is absent");
    Check(options.resolution >= 1 && options.resolution <= kD3D11MaxTexture2D,
          "Offscreen preview resolution exceeds the D3D11 texture dimension");
    Check(!std::getenv("RSX_SCALAR_FORWARD_COUNTERFACTUAL") && !std::getenv("RSX_JOINT_MASK") &&
              !std::getenv("RSX_INVENTORY_CPU"),
          "Actual corpus probe forbids diagnostic counterfactual/CPU-only environment");
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    D3D_FEATURE_LEVEL level;
    Check(SUCCEEDED(RsxEfctCreateD3DDevice(&device, &context, &level)), "Requested corpus D3D device unavailable");
    EfctPipelineReceipt receipt;
    receipt.device = RsxEfctDescribeD3DDevice(device.Get());
    std::cout << "D3D_DEVICE " << receipt.device << '\n';
    const auto &effects = packages[effect_package];
    std::vector<const Asset *> assets;
    for (const auto &asset : effects.assets)
        if (asset.type == "efct" && !asset.part)
            assets.push_back(&asset);
    std::sort(assets.begin(), assets.end(), [](auto *a, auto *b) { return a->guid < b->guid; });
    receipt.total = assets.size();
    // Partition values are bounded only by their 64-bit parse and the shard/bucket relations below.
    constexpr uint64_t any = UINT64_MAX;
    const auto shards = CorpusNumber("RSX_CORPUS_SHARDS", 1, any),
               shard = CorpusNumber("RSX_CORPUS_SHARD_INDEX", 0, any),
               divisor = CorpusNumber("RSX_CORPUS_SAMPLE_DIVISOR", 1, any),
               bucket = CorpusNumber("RSX_CORPUS_SAMPLE_BUCKET", 0, any);
    Check(shards >= 1 && shard < shards && divisor >= 1 && bucket < divisor, "Invalid corpus shard/sample partition");
    Check(assets.size() == CorpusNumber("RSX_CORPUS_EXPECT_TOTAL",
                                        options.expected_effects ? options.expected_effects : assets.size(), any),
          "Corpus universe changed");
    if (!output.parent_path().empty())
        fs::create_directories(output.parent_path());
    std::ofstream out(output, std::ios::binary | std::ios::trunc);
    Check(bool(out), "Cannot open corpus JSONL output");
    out << std::setprecision(17);
    EfctMaterialLibrary materials(packages, device.Get());
    for (size_t index = 0; index < assets.size(); ++index)
    {
        const auto &asset = *assets[index];
        if (index % shards != shard || CorpusMix(asset.guid ^ 0x9e3779b97f4a7c15ULL) % divisor != bucket)
            continue;
        ++receipt.selected;
        bool parseOk = false, simOk = false;
        std::string name = asset.name, parseError, simReason, materialError = "not tested: simulation blocked",
                    materialGuid, materialName, sampleError, rendererFamily = "none",
                    renderError = "not tested: simulation or material blocked";
        std::optional<bool> materialOk, sampleOk, renderOk, pixelsVisible;
        double previewWindowLimit = 120;
        size_t elementCount = 0, maxLive = 0, maxSprites = 0, pixelTotal = 0;
        struct Sample
        {
            double time;
            size_t live, sprites, nonzero, pixels;
        };
        std::vector<Sample> samples;
        try
        {
            auto definition = inspect_efct(effects, asset);
            parseOk = true;
            ++receipt.parsed;
            name = definition.name;
            elementCount = definition.elements.size();
            auto compiled = compile_efct(definition, packages);
            simOk = bool(compiled.program);
            simReason = compiled.blocker;
            if (compiled.program)
            {
                ++receipt.simulation;
                auto info = efct_program_info(*compiled.program);
                previewWindowLimit = info.window_limit;
                bool trails = false, sprites = false;
                for (const auto &layer : info.layers)
                {
                    trails |= layer.trail;
                    sprites |= !layer.trail;
                }
                rendererFamily = trails ? (sprites ? "mixed" : "trail") : "sprite";
                std::vector<EfctMaterialBinding> bindings;
                bool allMaterials = true;
                for (size_t layer = 0; layer < info.layers.size(); ++layer)
                {
                    const auto &description = info.layers[layer];
                    auto binding = materials.resolve(
                        description.material, description.trail ? EfctMaterialKind::Trail : EfctMaterialKind::Sprite);
                    if (layer)
                    {
                        materialGuid += '|';
                        materialName += '|';
                    }
                    materialGuid += hex64(binding.material_guid);
                    auto authoredMaterialName = binding.name;
                    std::replace(authoredMaterialName.begin(), authoredMaterialName.end(), '/', char(92));
                    materialName += authoredMaterialName;
                    if (binding)
                    {
                        try
                        {
                            const auto &leaf = compiled.program->native->layers[layer].spec.leaf;
                            const auto &mat = binding.facade();
                            if (leaf.trailRenderer)
                                ValidateTrailRendererMaterial(mat, *leaf.trailRenderer);
                            ValidateModernSpriteMaterial(
                                mat, leaf.requiresModernSprite || (leaf.nativeScreenYaw && mat.modernSpriteBackend),
                                leaf.spriteRenderer && leaf.spriteRenderer->erosionEnabled);
                            if (leaf.nativeSynthetic2D)
                                EfctSynthetic2D::ValidateMaterial(mat.hardwareDepthEnabled, mat.hardwareDepthWrite,
                                                                  mat.depthFeatherUsed, bool(mat.refraction));
                            if (leaf.generic && leaf.generic->alternateView)
                                EfctAlternateView::ValidateMaterial(mat.hardwareDepthEnabled, mat.hardwareDepthWrite,
                                                                    mat.depthFeatherUsed);
                        }
                        catch (const std::exception &e)
                        {
                            allMaterials = false;
                            materialError = e.what();
                        }
                    }
                    else if (!efct_layer_material_optional(*compiled.program, layer))
                    {
                        allMaterials = false;
                        if (materialError.starts_with("not tested:"))
                            materialError =
                                (info.layers.size() > 1 ? "Collection " + std::to_string(layer) + ": " : "") +
                                binding.blocker;
                    }
                    bindings.push_back(std::move(binding));
                }
                materialOk = allMaterials;
                if (allMaterials)
                {
                    ++receipt.materials;
                    materialError.clear();
                    renderOk = true;
                    pixelsVisible = false;
                    renderError.clear();
                }
                PipelineSceneData scene;
                scene.fitDistance = info.fit_distance;
                if (info.has_plane)
                    scene.initialElevationRadians = .785398163f;
                sampleOk = true;
                try
                {
                    for (double time :
                         efct_sample_times(*compiled.program,
                                           options.extended_indefinite || std::getenv("RSX_INVENTORY_EXTENDED120")))
                    {
                        size_t live = 0, primitive = 0, nonzero = 0, pixels = 0;
                        if (allMaterials)
                        {
                            EfctRenderOptions renderOptions;
                            renderOptions.time = time;
                            renderOptions.source_revision = asset.guid;
                            auto frame = make_efct_render_frame(*compiled.program, bindings, renderOptions);
                            live = frame.live_particles;
                            scene.snapshot = std::move(frame.snapshot);
                            for (const auto &batch : scene.snapshot.batches)
                            {
                                primitive += batch.sprites.size() + batch.trails.size();
                                for (const auto &sprite : batch.sprites)
                                    nonzero += sprite.rgba[3] > 0 && sprite.halfWidth > 0 && sprite.halfHeight > 0;
                                for (const auto &trail : batch.trails)
                                    nonzero += trail.rgba[3] > 0 && trail.fullWidth > 0;
                            }
                            if (renderOk.value_or(false))
                            {
                                try
                                {
                                    pixels =
                                        RenderSnapshot(device.Get(), context.Get(), scene, false, options.resolution);
                                    if (pixels)
                                        *pixelsVisible = true;
                                    pixelTotal += pixels;
                                }
                                catch (const std::exception &e)
                                {
                                    renderOk = false;
                                    renderError = e.what();
                                }
                            }
                        }
                        else
                        {
                            const auto native = sample_efct(*compiled.program, time);
                            live = native.particles.size();
                            primitive += live;
                            for (const auto &p : native.particles)
                                nonzero += p.color[3] > 0 && p.radius > 0;
                        }
                        samples.push_back({time, live, primitive, nonzero, pixels});
                        maxLive = std::max(maxLive, live);
                        maxSprites = std::max(maxSprites, primitive);
                    }
                }
                catch (const std::exception &e)
                {
                    sampleOk = false;
                    sampleError = e.what();
                }
                if (sampleOk.value_or(false))
                    ++receipt.sampled;
                if (renderOk.value_or(false))
                    ++receipt.rendered;
                if (pixelsVisible.value_or(false))
                    ++receipt.pixels_visible;
            }
        }
        catch (const std::exception &e)
        {
            if (!parseOk)
                parseError = e.what();
            else
            {
                simOk = false;
                simReason = e.what();
            }
        }
        out << "{\"guid\":" << json_string(hex64(asset.guid)) << ",\"name\":" << json_string(name)
            << ",\"package\":" << json_string(path_text(effects.path.filename())) << ",\"version\":" << asset.version
            << ",\"parse_ok\":" << (parseOk ? "true" : "false") << ",\"parse_error\":" << json_string(parseError)
            << ",\"element_count\":" << elementCount << ",\"sim_ok\":" << (simOk ? "true" : "false")
            << ",\"sim_reason\":" << json_string(simReason) << ",\"material_ok\":" << boolean(materialOk)
            << ",\"material_error\":" << json_string(materialError)
            << ",\"material_guid\":" << json_string(materialGuid) << ",\"material_name\":" << json_string(materialName)
            << ",\"renderer_family\":" << json_string(rendererFamily)
            << ",\"preview_window_limit\":" << previewWindowLimit << ",\"sample_ok\":" << boolean(sampleOk)
            << ",\"sample_error\":" << json_string(sampleError) << ",\"rendered_ok\":" << boolean(renderOk)
            << ",\"rendered_error\":" << json_string(renderError) << ",\"pixels_visible\":" << boolean(pixelsVisible)
            << ",\"pixel_changed_total\":" << pixelTotal << ",\"max_live\":" << maxLive
            << ",\"max_sprites\":" << maxSprites << ",\"max_primitives\":" << maxSprites << ",\"samples\":[";
        bool comma = false;
        for (const auto &s : samples)
        {
            if (comma)
                out << ',';
            comma = true;
            out << "{\"time\":" << s.time << ",\"live\":" << s.live << ",\"sprites\":" << s.sprites
                << ",\"primitives\":" << s.sprites << ",\"nonzero_alpha\":" << s.nonzero
                << ",\"pixels_changed\":" << s.pixels << '}';
        }
        out << "]}\n";
        Check(bool(out), "Corpus JSONL write failed");
        if (index % 1000 == 0)
        {
            out.flush();
            std::cout << "PROGRESS " << index << '/' << assets.size() << " admitted=" << receipt.simulation << '\n';
        }
    }
    out.flush();
    Check(bool(out), "Corpus JSONL flush failed");
    std::cout << "COMPLETE total=" << receipt.total << " selected=" << receipt.selected << " parsed=" << receipt.parsed
              << " sim=" << receipt.simulation << " material=" << receipt.materials << " sampled=" << receipt.sampled
              << '\n';
    return receipt;
}
}
