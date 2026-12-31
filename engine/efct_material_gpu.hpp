#pragma once
#include "engine/efct_material.hpp"
#include "engine/texture_gpu.hpp"
#include <formats/core/render/preview/efct_sheet_data.h>
#include <engine/core/render/preview/particle_refraction.h>
#include <formats/core/render/preview/efct_sprite_modern.h>
#include <formats/core/render/preview/efct_trail_renderer.h>
#include <optional>
namespace rsr
{
EfctSheetData::Sheet inspect_efct_sheet(const Package &, const Asset &, unsigned arraySlices);
struct EfctMaterialFacade
{
    std::shared_ptr<const GpuTexture> texture, rampTexture;
    std::shared_ptr<EfctRefraction::Resources> refraction;
    std::optional<EfctSheetData::Sheet> sheet;
    unsigned arraySlices = 1;
    bool hardwareDepthEnabled = false, hardwareDepthWrite = false, depthFeatherUsed = false;
    bool modernSpriteBackend = false, nativeSpriteErosion = false, nativeSpritePixelProgram = false;
    bool nativeTrailTargetAlpha = false, nativeTrailModeProgram = false, nativeTrailModernRoute = false;
    bool spriteTargetAlphaMaxRgb = true, trailTargetAlphaMaxRgb = true, additive = false;
    unsigned rampChannels = 1; // of the albedo: red alone; red and green look up the ramp; and alpha is its own
    float overbrightFactor = 1, alphaTestRef = 0, depthFeatherScale = 0, additiveBlendWeight = 0;
    std::optional<EfctSpriteModern::Params> modernSpriteParams;
    std::optional<std::array<float, 6>> uvAffine;
    explicit operator bool() const { return texture && texture->GetSRV(); }
};
void ValidateModernSpriteMaterial(const EfctMaterialFacade &, bool requiresModern, bool erosionEnabled = false);
void ValidateTrailRendererMaterial(const EfctMaterialFacade &, const EfctTrailRenderer::Config &);
}
