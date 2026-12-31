// Build one already simulated collection batch; preserves authored DFS ordering.
#pragma once
#include <foundation/core/render/preview/efct_synthetic_2d.h>
#include <engine/core/render/preview/particle_draw.h>
#include <foundation/core/render/preview/efct_sheet_timing.h>
#include <foundation/core/render/preview/efct_alternate_view.h>
#include <formats/core/render/preview/efct_trail_renderer.h>
#include <foundation/core/render/preview/efct_particle_age.h>
namespace EfctLayerSnapshot
{
template <class State, class Config, class Material>
inline EfctPreviewDraw::SnapshotBatch Build(std::vector<EfctPreviewGeometry::Sprite> sprites, const State &state,
                                            const Config &cfg, const Material &material)
{
    EfctPreviewDraw::SnapshotBatch batch;
    batch.visibilityClock = state.effectTime;
    if constexpr (requires { cfg.drawStartThreshold; })
        batch.suppressDraw = float(state.effectTime) < cfg.drawStartThreshold;
    if constexpr (requires { cfg.commonView; })
        batch.commonView = cfg.commonView;
    if constexpr (requires { cfg.nativeSynthetic2D; })
    {
        batch.synthetic2D = cfg.nativeSynthetic2D;
        if (batch.synthetic2D)
            EfctSynthetic2D::ValidateMaterial(material.hardwareDepthEnabled, material.hardwareDepthWrite,
                                              material.depthFeatherUsed, false);
    }
    batch.sprites = std::move(sprites);
    batch.nativeSortedAlpha2 = cfg.nativeSortedAlpha2;
    batch.collectionBounds = state.collectionBounds;
    // Sampler variant from the bound material (render-context init): MATL+0xF3 == 4
    // selects the blending packers (rate/frameSpan in FPS mode). Other materials (mosaic_distort)
    // draw one slice: orientation 0 -> variant 7 (or 4 with fit), FPS = rate*frameCount/frameSpan;
    // orientations 1/2 -> variants 5/6, which ignore FPS.
    auto animation = cfg.animation;
    if constexpr (requires {
                      material.modernSpriteBackend;
                      cfg.spriteRenderer;
                  })
        if (!material.modernSpriteBackend)
        {
            animation.singleSlice = true;
            const bool screen = !cfg.spriteRenderer || cfg.spriteRenderer->orientation == 0;
            // The FPS flag is read from the renderer config because fit-to-lifetime clears it in
            // cfg.animation (variant 4 keeps it: rate = 1/lifetime, then *frameCount/frameSpan).
            const bool fps = cfg.spriteRenderer ? cfg.spriteRenderer->animateInFps : animation.divideByDuration;
            animation.divideByDuration = screen && fps;
            animation.countScaledFps = animation.divideByDuration;
        }
    if (material.sheet)
        for (size_t i = 0; i < state.particles.size(); ++i)
        {
            const auto &p = state.particles[i];
            const auto frame = EfctSheetTiming::SelectValidated(material.sheet->sequences, material.sheet->slots,
                                                                animation, EfctParticleAge::At(state.effectTime, p),
                                                                p.sequence, material.arraySlices);
            batch.sprites[i].frames = {float(frame.first), float(frame.second), frame.blend};
        }
    if constexpr (requires {
                      cfg.requiresModernSprite;
                      cfg.spriteRenderer;
                      material.modernSpriteBackend;
                      material.nativeSpriteErosion;
                      material.nativeSpritePixelProgram;
                      material.modernSpriteParams;
                  })
    {
        const bool erosion = cfg.spriteRenderer && cfg.spriteRenderer->erosionEnabled;
        bool modernGeometry = cfg.requiresModernSprite;
        if constexpr (requires { cfg.nativeScreenYaw; })
            modernGeometry |= cfg.nativeScreenYaw && material.modernSpriteBackend;
        // Use the shared authoritative resource guard when this is the real RSX
        // material adapter. Lightweight family fixtures retain explicit equivalent
        // boolean checks without importing the application asset loader.
        if constexpr (requires { ValidateModernSpriteMaterial(material, modernGeometry, erosion); })
            ValidateModernSpriteMaterial(material, modernGeometry, erosion);
        else
        {
            if (modernGeometry && !material.modernSpriteBackend)
                throw std::runtime_error("Modern sprite layer requires S3 MATL v15 uberBufferFlags == 4");
            if (erosion && (!modernGeometry || !material.modernSpriteBackend || !material.nativeSpriteErosion))
                throw std::runtime_error(
                    "Sprite erosion layer requires a verified modern backend and complete pixel/blend program");
        }
        if (modernGeometry)
        {
            if (!material.nativeSpritePixelProgram || !material.modernSpriteParams || !cfg.spriteRenderer)
                throw std::runtime_error(
                    "Modern sprite layer requires complete native vertex/pixel contracts and renderer configuration");
            auto params = *material.modernSpriteParams;
            params.orientation = cfg.spriteRenderer->orientation;
            EfctSpriteModern::SetAxes(params, cfg.spriteRenderer->axisEnum);
            params.sizeFade = cfg.spriteRenderer->sizeFade;
            batch.modernSprite = params;
            batch.spriteNativePixelProgram = true;
        }
        if (erosion)
        {
            batch.spriteNativeErosion = true;
            batch.spriteErosionHardness = cfg.spriteRenderer->erosionHardness;
        }
    }
    if constexpr (requires { material.refraction; })
        batch.refraction = material.refraction;
    if constexpr (requires { material.uvAffine; })
        batch.uvAffine = material.uvAffine;
    if constexpr (requires { material.spriteTargetAlphaMaxRgb; })
    {
        batch.spriteTargetAlphaMaxRgb = material.spriteTargetAlphaMaxRgb;
        batch.spriteAdditiveBlendWeight = material.additiveBlendWeight;
        batch.spriteDepthFeatherUsed = material.depthFeatherUsed;
    }
    batch.rgbaTexture = material.texture->GetSRV();
    if (material.rampTexture)
        batch.colorRamp = material.rampTexture->GetSRV();
    if constexpr (requires { material.rampChannels; })
        batch.rampChannels = material.rampChannels;
    batch.overbrightFactor = material.overbrightFactor;
    batch.alphaTestRef = material.alphaTestRef;
    batch.depthFeatherScale = material.depthFeatherScale;
    batch.blend =
        material.additive ? EfctPreviewDraw::Blend::PremultipliedAdd : EfctPreviewDraw::Blend::PremultipliedOver;
    batch.alternateView = cfg.generic && cfg.generic->alternateView;
    if (batch.alternateView)
    {
        EfctAlternateView::ValidateMaterial(material.hardwareDepthEnabled, material.hardwareDepthWrite,
                                            material.depthFeatherUsed);
        batch.depthEnabled = false;
        batch.depthFeatherScale = 0;
    }
    batch.sortBackToFront = (cfg.generic && cfg.generic->sortParticles) && !material.additive;
    return batch;
}
template <class State, class Config, class Material>
inline EfctPreviewDraw::SnapshotBatch BuildTrail(std::vector<EfctTrailGeometry::Particle> trails, const State &state,
                                                 const Config &cfg, const Material &material)
{
    if (!cfg.trailRenderer)
        throw std::runtime_error("Trail layer has no verified renderer configuration");
    if constexpr (requires { ValidateTrailRendererMaterial(material, *cfg.trailRenderer); })
        ValidateTrailRendererMaterial(material, *cfg.trailRenderer);
    else if (EfctTrailGeometry::ModernParameters(cfg.trailRenderer->geometry))
        throw std::runtime_error("Trail modes require actual verified material metadata");
    if (!material.nativeTrailTargetAlpha)
        throw std::runtime_error("Trail layer requires its verified native PTCS pixel/blend contract");
    if (trails.size() != state.particles.size())
        throw std::runtime_error("Trail packet lost collection particle identity");
    EfctPreviewDraw::SnapshotBatch batch;
    batch.visibilityClock = state.effectTime;
    if constexpr (requires { cfg.drawStartThreshold; })
        batch.suppressDraw = float(state.effectTime) < cfg.drawStartThreshold;
    if constexpr (requires { cfg.commonView; })
        batch.commonView = cfg.commonView;
    batch.family = EfctPreviewDraw::Family::Trail;
    batch.trails = std::move(trails);
    batch.trailConfig = cfg.trailRenderer->geometry;
    // The tail colour scale exists only on the modern packer route (material route byte); the
    // legacy CPU packer writes one colour per particle.
    if constexpr (requires { material.nativeTrailModernRoute; })
    {
        if (!material.nativeTrailModernRoute)
            batch.trailConfig.tailColorScale = {1, 1, 1};
    }
    else
        batch.trailConfig.tailColorScale = {1, 1, 1};
    batch.trailNativeSorted = cfg.generic && cfg.generic->sortParticles;
    batch.collectionBounds = state.collectionBounds;
    batch.trailErosionEnabled = cfg.trailRenderer->erosionEnabled;
    batch.trailErosionHardness = cfg.trailRenderer->erosionHardness;
    batch.trailAdditiveBlendWeight = material.additiveBlendWeight;
    batch.trailDepthFeatherUsed = material.depthFeatherUsed;
    if constexpr (requires { material.trailTargetAlphaMaxRgb; })
        batch.trailTargetAlphaMaxRgb = material.trailTargetAlphaMaxRgb;
    if (material.sheet)
        for (size_t i = 0; i < state.particles.size(); ++i)
        {
            const auto &p = state.particles[i];
            const auto frame = EfctTrailRenderer::SelectValidated(
                material.sheet->sequences, material.sheet->slots, *cfg.trailRenderer,
                EfctParticleAge::At(state.effectTime, p), p.sequence, material.arraySlices);
            batch.trails[i].frames = {float(frame.first), float(frame.second), 0};
        }
    if constexpr (requires { material.refraction; })
        batch.refraction = material.refraction;
    if constexpr (requires { material.uvAffine; })
        batch.uvAffine = material.uvAffine;
    if constexpr (requires { material.spriteTargetAlphaMaxRgb; })
    {
        batch.spriteTargetAlphaMaxRgb = material.spriteTargetAlphaMaxRgb;
        batch.spriteAdditiveBlendWeight = material.additiveBlendWeight;
        batch.spriteDepthFeatherUsed = material.depthFeatherUsed;
    }
    batch.rgbaTexture = material.texture->GetSRV();
    if (material.rampTexture)
        batch.colorRamp = material.rampTexture->GetSRV();
    if constexpr (requires { material.rampChannels; })
        batch.rampChannels = material.rampChannels;
    batch.overbrightFactor = material.overbrightFactor;
    batch.alphaTestRef = material.alphaTestRef;
    batch.depthFeatherScale = material.depthFeatherScale;
    batch.blend =
        material.additive ? EfctPreviewDraw::Blend::PremultipliedAdd : EfctPreviewDraw::Blend::PremultipliedOver;
    batch.alternateView = cfg.generic && cfg.generic->alternateView;
    if (batch.alternateView)
    {
        EfctAlternateView::ValidateMaterial(material.hardwareDepthEnabled, material.hardwareDepthWrite,
                                            material.depthFeatherUsed);
        batch.depthEnabled = false;
        batch.depthFeatherScale = 0;
        batch.trailDepthFeatherUsed = false;
    }
    return batch;
}
}
