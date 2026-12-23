#pragma once
#include <array>
#include <cmath>
#include <limits>
// Pixel visibility projection, matching the engine.
namespace EfctPixelVisibilityProjection
{
using Matrix = std::array<float, 16>;
using Rect = std::array<float, 5>;
struct View
{
    const Matrix *ordinary;
    const Matrix *alternative;
    float pixelXScale, pixelYScale, pixelXInv, pixelYInv;
};
inline float Project(const View &v, const std::array<float, 3> &p, float radius, float aspect, int pixelUnits,
                     int alternative, Rect &out)
{
    const auto &m = *(alternative ? v.alternative : v.ordinary);
    const float x = p[0], y = p[1], z = p[2];
    const float cz = x * m[8] + y * m[9] + z * m[10] + m[11];
    float cw = x * m[12] + y * m[13] + z * m[14] + m[15];
    if (!(cw > .5f))
        return -1.f;
    const float inv = 1.f / cw, nx = (y * m[1] + x * m[0] + z * m[2] + m[3]) * inv,
                ny = (x * m[4] + y * m[5] + z * m[6] + m[7]) * inv;
    const float diagonal = std::sqrt(ny * ny + nx * nx + 1.f);
    if (m[15] != 1.f)
        cw = cw - radius / diagonal;
    if (!(cz < cw))
        return -1.f;
    float sx = radius * v.pixelXScale, sy = radius * v.pixelYScale;
    if (!pixelUnits)
    {
        sx = sx * inv;
        sy = sy * inv;
        if (sx < 5.f)
            sx = 5.f;
        if (sy < 5.f)
            sy = 5.f;
    }
    const float rx = sx * v.pixelXInv, ry = (sy * v.pixelYInv) / aspect, l = nx - rx, r = nx + rx, b = ny - ry,
                t = ny + ry;
    out = {l <= -1.f ? -1.f : l, b <= -1.f ? -1.f : b, r >= 1.f ? 1.f : r, t >= 1.f ? 1.f : t, cz / cw};
    float width = out[2] - out[0], height = out[3] - out[1];
    if (width <= 0)
        width = 0;
    if (height <= 0)
        height = 0;
    return (height * width) / ((t - b) * (r - l) + (std::numeric_limits<float>::min)());
}
inline float CompleteResult(float gpu, float clip, float previous, float reciprocalFade, float dt, bool particleBypass)
{
    float result = gpu * clip;
    if (!particleBypass)
    {
        if (result >= .95f)
            result = 1;
        else if (result < 0)
            result = 0;
        const float maximum = dt * reciprocalFade;
        if (result - previous > maximum)
            result = previous + maximum;
        else if (result - previous < -maximum)
            result = previous - maximum;
    }
    return result;
}
}
