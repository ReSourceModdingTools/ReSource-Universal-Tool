// PATCH: original, deterministic CPU lighting helpers. No engine/native layouts.
// SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numeric>
#include <vector>

namespace ApexLightingPatch
{
using Color = std::array<float, 3>;
inline float dot(const Color &a, const Color &b)
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
inline Color subtract(const Color &a, const Color &b)
{
    return {{a[0] - b[0], a[1] - b[1], a[2] - b[2]}};
}
inline float safe(float value)
{
    return std::isfinite(value) ? std::max(0.0f, value) : 0.0f;
}
struct Sample
{
    Color position{}, normal{}, reflectance{{0.5f, 0.5f, 0.5f}};
    float area = 0;
    int chart = 0, material = 0;
    bool valid = false;
};

// PATCH: all charts belonging to one BSP mesh must share its one page index.
// Pack padded charts locally before reserving a single atlas rectangle.
struct ChartRect
{
    int x = 0, y = 0, width = 0, height = 0;
};
inline bool packCharts(std::vector<ChartRect> &charts, int limit, int gutter, int &width, int &height)
{
    width = height = 0;
    if (limit <= 0 || gutter < 0 || charts.empty())
        return false;
    int maxWidth = 0;
    double area = 0;
    for (const auto &chart : charts)
    {
        if (chart.width <= 0 || chart.height <= 0 || gutter > limit / 2 || chart.width > limit - 2 * gutter ||
            chart.height > limit - 2 * gutter)
            return false;
        maxWidth = std::max(maxWidth, chart.width + 2 * gutter);
        area += double(chart.width + 2 * gutter) * (chart.height + 2 * gutter);
    }
    if (area > double(limit) * limit)
        return false;
    int candidate = std::min(limit, std::max(maxWidth, int(std::ceil(std::sqrt(area)))));
    for (int attempt = 0; attempt < 2; ++attempt)
    {
        int x = 0, y = 0, row = 0, used = 0;
        for (auto &chart : charts)
        {
            const int w = chart.width + 2 * gutter, h = chart.height + 2 * gutter;
            if (x + w > candidate)
            {
                x = 0;
                y += row;
                row = 0;
            }
            chart.x = x + gutter;
            chart.y = y + gutter;
            x += w;
            row = std::max(row, h);
            used = std::max(used, x);
        }
        if (y + row <= limit)
        {
            width = used;
            height = y + row;
            return true;
        }
        candidate = limit;
    }
    return false;
}

// PATCH: propagate ONLY the previous bounce. Each receiver's nonnegative
// quadrature weights sum to at most one; visibility is required for every link.
// This conservative bound trades accuracy for stability on coarse charts.
template <class Visible>
std::vector<Color> bounce(const std::vector<Sample> &samples, const std::vector<Color> &previous, int sampleCount,
                          float retention, Visible visible)
{
    std::vector<Color> next(samples.size());
    if (samples.size() != previous.size() || samples.empty())
        return next;
    const std::size_t count = std::min(samples.size(), static_cast<std::size_t>(std::max(sampleCount, 1)));
    const float multiplier = static_cast<float>(samples.size()) / static_cast<float>(count);
    retention = std::clamp(safe(retention), 0.0f, 1.0f);
    for (std::size_t i = 0; i < samples.size(); ++i)
    {
        if (!samples[i].valid)
            continue;
        float weightSum = 0;
        for (std::size_t k = 0; k < count; ++k)
        {
            // One deterministic sample per disjoint stratum; no random state.
            const std::size_t begin = k * samples.size() / count;
            const std::size_t end = (k + 1) * samples.size() / count;
            const std::size_t j = begin + (i * 17 + k * 13) % (end - begin);
            if (i == j || !samples[j].valid)
                continue;
            const Color delta = subtract(samples[j].position, samples[i].position);
            const float distance2 = dot(delta, delta);
            if (!std::isfinite(distance2) || distance2 < 0.01f)
                continue;
            const float distance = std::sqrt(distance2);
            Color direction{{delta[0] / distance, delta[1] / distance, delta[2] / distance}};
            const float incoming = std::max(0.0f, dot(samples[i].normal, direction));
            const float outgoing = std::max(0.0f, -dot(samples[j].normal, direction));
            const float weight =
                std::min(1.0f, incoming * outgoing * safe(samples[j].area) / (3.14159265358979323846f * distance2)) *
                multiplier;
            if (!(weight > 0) || !visible(i, j, direction, distance))
                continue;
            weightSum += weight;
            for (int c = 0; c < 3; ++c)
                next[i][c] += safe(previous[j][c]) * std::clamp(safe(samples[j].reflectance[c]), 0.0f, 0.9f) * weight;
        }
        const float scale = retention / std::max(1.0f, weightSum);
        for (float &c : next[i])
            c = safe(c * scale);
    }
    return next;
}

// PATCH: bilateral indirect-only filter. Chart/material identity, geometric
// normal and world-space distance form hard barriers, including invalid padding.
inline std::vector<Color> denoise(const std::vector<Color> &input, const std::vector<Sample> &samples, int width,
                                  int height, int passes, float maxDistance)
{
    if (width <= 0 || height <= 0 || static_cast<std::size_t>(width) * height != input.size() ||
        samples.size() != input.size() || !(maxDistance > 0))
        return input;
    std::vector<Color> result = input, next = input;
    for (int pass = 0; pass < passes; ++pass)
    {
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x)
            {
                const std::size_t i = static_cast<std::size_t>(y) * width + x;
                if (!samples[i].valid)
                    continue;
                Color sum = result[i];
                float weights = 1;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx)
                    {
                        if ((!dx && !dy) || x + dx < 0 || x + dx >= width || y + dy < 0 || y + dy >= height)
                            continue;
                        const std::size_t j = static_cast<std::size_t>(y + dy) * width + x + dx;
                        if (!samples[j].valid || samples[i].chart != samples[j].chart ||
                            samples[i].material != samples[j].material ||
                            dot(samples[i].normal, samples[j].normal) < 0.95f)
                            continue;
                        const Color delta = subtract(samples[i].position, samples[j].position);
                        if (dot(delta, delta) > maxDistance * maxDistance)
                            continue;
                        const Color difference = subtract(result[i], result[j]);
                        const float localScale = 1.0f + dot(result[i], result[i]) + dot(result[j], result[j]);
                        const float weight = 1.0f / (1.0f + 32.0f * dot(difference, difference) / localScale);
                        for (int c = 0; c < 3; ++c)
                            sum[c] += result[j][c] * weight;
                        weights += weight;
                    }
                for (int c = 0; c < 3; ++c)
                    next[i][c] = safe(sum[c] / weights);
            }
        result.swap(next);
    }
    return result;
}

// PATCH: exact nearest visible candidate among the bounded nearest set. A miss
// is explicit so the caller can warn before retaining its legacy fallback.
template <class Visible>
std::size_t nearestVisible(const Color &origin, const std::vector<Color> &points, std::size_t maxChecks,
                           Visible visible)
{
    std::vector<std::pair<float, std::size_t>> ordered;
    ordered.reserve(points.size());
    for (std::size_t i = 0; i < points.size(); ++i)
    {
        const Color delta = subtract(points[i], origin);
        const float d2 = dot(delta, delta);
        if (std::isfinite(d2))
            ordered.emplace_back(d2, i);
    }
    const std::size_t count = std::min(maxChecks, ordered.size());
    std::partial_sort(ordered.begin(), ordered.begin() + count, ordered.end());
    for (std::size_t i = 0; i < count; ++i)
        if (visible(ordered[i].second))
            return ordered[i].second;
    return std::numeric_limits<std::size_t>::max();
}
} // namespace ApexLightingPatch
