// S3 first person camera pass. Camera inputs belong to the viewer,
// not the effect. Preserve view/viewport/targets and reverse-Z depth range0..1.
#pragma once
#include <DirectXMath.h>
#include <cmath>
#include <stdexcept>
namespace EfctAlternateView
{
struct Settings
{
    float horizontalFovDegrees = 90.f, nearPlane = .1f;
    bool overrideNear = false;
};
inline DirectX::XMFLOAT4X4 Projection(const DirectX::XMFLOAT4X4 &world, const Settings &settings, float worldNear)
{
    for (const auto &row : world.m)
        for (float v : row)
            if (!std::isfinite(v))
                throw std::runtime_error("Invalid world projection for alternate particle view");
    if (!(world._11 > 0 && world._22 > 0 && world._34 == 1 && world._44 == 0 && world._43 > 0))
        throw std::runtime_error("Alternate particle view requires left-handed reverse-Z perspective");
    if (!std::isfinite(settings.horizontalFovDegrees) || settings.horizontalFovDegrees < 5 ||
        settings.horizontalFovDegrees > 170 || !std::isfinite(settings.nearPlane) || settings.nearPlane < .001f ||
        settings.nearPlane > 1000)
        throw std::runtime_error("Alternate particle lens is outside local camera bounds");
    const float x = std::tan(settings.horizontalFovDegrees * (DirectX::XM_PI / 360.f));
    // Native scaleY=(worldScaleY/worldScaleX)*alternateScaleX.
    const float y = (world._11 / world._22) * x;
    if (!std::isfinite(worldNear) || worldNear <= 0)
        throw std::runtime_error("Invalid world camera near plane");
    const float nearPlane = settings.overrideNear ? settings.nearPlane : worldNear;
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(nearPlane) || x <= 0 || y <= 0 || nearPlane <= 0)
        throw std::runtime_error("Invalid alternate particle perspective scales");
    DirectX::XMFLOAT4X4 out{};
    out._11 = 1.f / x;
    out._22 = 1.f / y;
    out._34 = 1;
    out._43 = nearPlane;
    return out; // Source's RH perspective -1 becomes +1 in the preview LH camera.
}
inline void ValidateMaterial(bool depthEnabled, bool depthWrite, bool featherUsed)
{
    if (featherUsed)
        throw std::runtime_error(
            "Alternate-view particle material uses unsupported shared-depth feathering (including a used zero value)");
    if (depthEnabled || depthWrite)
        throw std::runtime_error("Alternate-view particle material requires an unsupported hardware depth path");
}
}
