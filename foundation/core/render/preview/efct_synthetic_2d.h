// Synthetic view + orthographic projection. Input is viewer dimensions, not definition fields.
#pragma once
#include <DirectXMath.h>
#include <cmath>
#include <algorithm>
#include <stdexcept>
namespace EfctSynthetic2D
{
inline DirectX::XMFLOAT4X4 Projection(float width, float height)
{
    if (!std::isfinite(width) || !std::isfinite(height) || width < 1 || height < 1 || width > 65536 || height > 65536)
        throw std::runtime_error("Invalid synthetic particle viewport");
    const float scale = 100.f / std::max(std::max(width, height), 1.f);
    const float x = width * scale, y = height * scale;
    DirectX::XMFLOAT4X4 p{};
    p._11 = float(2. / (double(x) - double(-x)));
    p._32 = float(2. / (double(y) - double(-y)));
    p._23 = float(1. / (-100. - 100.));
    p._43 = .5f;
    p._44 = 1;
    return p;
}
inline void ValidateMaterial(bool depth, bool depthWrite, bool feather, bool refraction)
{
    if (depth || depthWrite || feather || refraction)
        throw std::runtime_error("Synthetic2D particles require a verified depth-free non-refraction material");
}
}
