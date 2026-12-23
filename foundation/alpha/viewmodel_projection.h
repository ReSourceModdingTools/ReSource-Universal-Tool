// Local RSX Alpha projection math. Renderer/parsers: r-ex and RSX contributors.
#pragma once
#include <algorithm>
#include <cmath>

namespace ViewmodelProjection
{
constexpr float Pi = 3.14159265358979323846f;
inline float HalfTangent(float degrees)
{
    return std::tan(degrees * Pi / 360.0f);
}
inline float AngleFromHalfTangent(float tangent)
{
    return std::atan(tangent) * 360.0f / Pi;
}

// Binary-derived normal-player ratio, before horizontal aspect scaling.
// Callers supply the actual world angle and baseline; this does not infer gameplay state.
inline float ReferenceAngle(float baseViewmodel, float worldAngle, float hipWorldAngle)
{
    return AngleFromHalfTangent(HalfTangent(baseViewmodel) * HalfTangent(worldAngle) / HalfTangent(hipWorldAngle));
}
inline float VerticalAngle(float referenceAngle)
{
    return AngleFromHalfTangent(HalfTangent(referenceAngle) * 0.75f);
}
inline float SmoothRemap(float fraction, float start, float end)
{
    if (start == end)
        return fraction >= end ? 1.0f : 0.0f;
    const float t = std::clamp((fraction - start) / (end - start), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
// The supplied build uses a cosine offset blend, distinct from its FOV smoothstep.
inline float OffsetBlend(float fraction, float start, float end)
{
    const float t =
        start == end ? (fraction >= end ? 1.0f : 0.0f) : std::clamp((fraction - start) / (end - start), 0.0f, 1.0f);
    return (1.0f - std::cos(Pi * t)) * 0.5f;
}
}
