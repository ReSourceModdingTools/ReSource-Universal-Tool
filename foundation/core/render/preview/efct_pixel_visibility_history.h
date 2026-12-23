// Outer query filter, conditioned on an actual query result.
// This does not produce visibility or claim a GPU/frame scheduling contract.
#pragma once
#include <bit>
#include <cmath>
#include <cstdint>
#include <stdexcept>
namespace EfctPixelVisibilityHistory
{
struct Outputs
{
    float opacity = 1, size = 1;
};
inline float Weight(float value, float minimum, float maximum)
{
    if (minimum == maximum)
        return 1;
    float valueScaled = (value - minimum) / (maximum - minimum);
    if (valueScaled <= 0)
        valueScaled = 0;
    if (valueScaled >= 1)
        valueScaled = 1;
    return valueScaled + 0.f;
}
// Root/fixed-CP route with neutral facing/FOV. Equal endpoints bypass their
// native outer branch; they do not make a step function.
inline Outputs Remap(float filtered, float queryMinimum, float queryMaximum, float alphaMinimum, float alphaMaximum,
                     float sizeMinimum, float sizeMaximum, float distance, float distanceMinimum, float distanceMaximum)
{
    for (float v : {filtered, queryMinimum, queryMaximum, alphaMinimum, alphaMaximum, sizeMinimum, sizeMaximum,
                    distance, distanceMinimum, distanceMaximum})
        if (!std::isfinite(v))
            throw std::runtime_error("Nonfinite visibility remap input");
    if (!std::isfinite(queryMaximum - queryMinimum) || !std::isfinite(alphaMaximum - alphaMinimum) ||
        !std::isfinite(sizeMaximum - sizeMinimum) || !std::isfinite(distanceMaximum - distanceMinimum))
        throw std::runtime_error("Visibility remap interval overflows");
    float weight = Weight(filtered, queryMinimum, queryMaximum);
    if (distanceMinimum != distanceMaximum)
        weight = weight * Weight(distance, distanceMinimum, distanceMaximum);
    const float alphaDifference = alphaMaximum - alphaMinimum, alphaScaled = alphaDifference * weight;
    float opacity = alphaScaled + alphaMinimum;
    if (opacity <= 0)
        opacity = 0;
    if (opacity >= 1)
        opacity = 1;
    const float sizeDifference = sizeMaximum - sizeMinimum, sizeScaled = sizeDifference * weight,
                size = sizeScaled + sizeMinimum;
    if (!std::isfinite(size))
        throw std::runtime_error("Visibility size overflows");
    return {opacity, size};
}
inline float Mean(const float *state)
{
    return ((((((((state[0] + 0.f) + state[1]) + state[2]) + state[3]) + state[4]) + state[5]) + state[6]) + state[7]) *
           .125f;
}
inline float UpdateQueryHistory(float *state, float query, float threshold, bool resetOnZero)
{
    // Additive GPU reductions can slightly exceed1; preserve that native value.
    if (!state || !std::isfinite(query) || query < 0 || query > 2 || !std::isfinite(threshold))
        throw std::runtime_error("Invalid pixel visibility filter input");
    for (unsigned i = 0; i < 8; ++i)
        if (!std::isfinite(state[i]) || state[i] < 0 || state[i] > 2)
            throw std::runtime_error("Invalid pixel visibility history sample");
    // Original309C/30A5 use integer loads; the cursor occupies a float-sized slot.
    const auto cursor = std::bit_cast<uint32_t>(state[8]);
    if (cursor >= 8)
        throw std::runtime_error("Invalid pixel visibility history cursor");
    float result = query;
    if (resetOnZero && query == 0)
    {
        for (unsigned i = 0; i < 8; ++i)
            state[i] = 0;
        state[8] = 0;
        result = 0;
    }
    else if (std::abs(query - Mean(state)) < threshold)
    {
        state[cursor] = query;
        state[8] = std::bit_cast<float>((cursor + 1u) & 7u);
        result = Mean(state);
    }
    else
    {
        for (unsigned i = 0; i < 8; ++i)
            state[i] = query;
        state[8] = 0;
    }
    state[9] = result;
    return result;
}
}
