#pragma once
// S3 visibility sample positions. Not an admission rule.
#include <array>
#include <vector>
#include <span>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <stdexcept>
namespace EfctPixelVisibilitySamples
{
using Point = std::array<float, 2>;
using Rectangle = std::array<float, 5>;
struct Vertex
{
    int16_t coordinates[8];
    float weight, depth, queryIndexOver32;
};
static_assert(sizeof(Vertex) == 28);
inline void Partition(Point *data, uint32_t count, unsigned axis)
{
    while (count > 1)
    {
        std::sort(data, data + count, [axis](const Point &a, const Point &b) { return a[axis] < b[axis]; });
        axis = 1 - axis;
        auto half = count >> 1;
        Partition(data, half, axis);
        data += half;
        count -= half;
    }
}
inline std::vector<Point> Pattern(uint32_t count)
{
    if (count < 2 || count > 512)
        throw std::invalid_argument("Native visibility sample count");
    std::vector<Point> result(count);
    uint32_t sequence = 1, bits = std::bit_width(count - 1);
    float inverse = 1.f / float(count);
    for (uint32_t i = 0; i < count; ++i)
    {
        uint32_t y;
        do
        {
            uint32_t v = sequence++;
            v = (v >> 1 & 0x5555) | (v & 0x5555) * 2;
            v = (v >> 2 & 0x3333) | (v & 0x3333) << 2;
            v = (v >> 4 & 0xf0f) | (v & 0xf0f) << 4;
            y = (((v & 0xff) << 8 | v >> 8) >> (16 - bits)) - 1;
        } while (count < y);
        result[i] = {(float(i) + .5f) * inverse, (float(y) + .5f) * inverse};
    }
    auto half = count >> 1;
    Partition(result.data(), half, 1);
    Partition(result.data() + half, count - half, 1);
    return result;
}
inline std::vector<Vertex> Pack(std::span<const Rectangle> rectangles, const std::array<float, 4> &viewport,
                                uint32_t sampleCount, std::span<const Point> pattern, uint32_t vertexCapacity,
                                uint32_t queryOffset = 0)
{
    if (rectangles.size() + queryOffset > 1024 || sampleCount < 2 || sampleCount > 512 ||
        pattern.size() != sampleCount || vertexCapacity > 262144)
        throw std::invalid_argument("Native visibility packing bounds");
    for (float v : viewport)
        if (!std::isfinite(v) || v < 0 || v > 16384 || std::floor(v) != v)
            throw std::invalid_argument("Native visibility viewport bounds");
    if (viewport[2] == 0 || viewport[3] == 0)
        throw std::invalid_argument("Native visibility empty viewport");
    float quarterWidth = viewport[2] * .25f, quarterHeight = viewport[3] * .25f;
    std::vector<Vertex> out;
    out.reserve(std::min<uint32_t>(vertexCapacity, 65536));
    for (uint32_t query = 0; query < rectangles.size(); ++query)
    {
        const auto &r = rectangles[query];
        for (float f : r)
            if (!std::isfinite(f))
                throw std::invalid_argument("Native visibility nonfinite rectangle");
        if (r[0] < -1 || r[1] < -1 || r[2] > 1 || r[3] > 1 || r[0] > r[2] || r[1] > r[3])
            throw std::invalid_argument("Native visibility unclipped rectangle");
        uint32_t width = uint32_t(std::floor((r[2] - r[0]) * quarterWidth + .55f)),
                 height = uint32_t(std::floor((r[3] - r[1]) * quarterHeight + .55f));
        uint32_t area = width * height, n = (std::min)({sampleCount, uint32_t(vertexCapacity - out.size()) * 4, area});
        if (!n)
            continue;
        float weight = 1.f / float(n), index = float(queryOffset + query) * .03125f;
        int16_t y0 =
            int16_t(int(float(int(std::nearbyint(quarterHeight + quarterHeight - (r[1] + r[3]) * quarterHeight))) +
                        (viewport[1] - float(height))));
        int16_t x0 =
            int16_t(int(float(int(std::nearbyint((r[0] + r[2]) * quarterWidth + quarterWidth + quarterWidth))) +
                        (viewport[0] - float(width))));
        Vertex vertex{};
        unsigned used = 0;
        auto emit = [&](int16_t x, int16_t y) {
            vertex.coordinates[used * 2] = x;
            vertex.coordinates[used * 2 + 1] = y;
            if (++used == 4)
            {
                vertex.weight = weight;
                vertex.depth = r[4];
                vertex.queryIndexOver32 = index;
                out.push_back(vertex);
                used = 0;
            }
        };
        if (area * 2 < n * 5 || n < sampleCount)
        {
            uint32_t accumulator = area >> 2;
            for (uint32_t y = 0; y < height; ++y)
                for (uint32_t x = 0; x < width; ++x)
                {
                    accumulator += area - n;
                    if (accumulator < area)
                        emit(int16_t((y & 1) ? int(x0) + int(width * 2 - 2) - int(x * 2) : int(x0) + int(x * 2)),
                             int16_t(int(y0) + int(y * 2)));
                    else
                        accumulator -= area;
                }
        }
        else
            for (uint32_t i = 0; i < sampleCount; ++i)
                emit(int16_t(int16_t(int(std::nearbyint(float(width) * pattern[i][0]))) * 2 + x0),
                     int16_t(int16_t(int(std::nearbyint(float(height) * pattern[i][1]))) * 2 + y0));
        if (used)
        {
            if (used == 1)
            {
                for (unsigned i = 1; i < 4; ++i)
                {
                    vertex.coordinates[i * 2] = vertex.coordinates[0];
                    vertex.coordinates[i * 2 + 1] = vertex.coordinates[1];
                }
            }
            else if (used == 2)
            {
                vertex.coordinates[4] = vertex.coordinates[0];
                vertex.coordinates[5] = vertex.coordinates[1];
                vertex.coordinates[6] = vertex.coordinates[2];
                vertex.coordinates[7] = vertex.coordinates[3];
            }
            else
            {
                vertex.coordinates[6] = vertex.coordinates[2];
                vertex.coordinates[7] = vertex.coordinates[3];
            }
            vertex.weight = weight * (float(used) * .25f);
            vertex.depth = r[4];
            vertex.queryIndexOver32 = index;
            out.push_back(vertex);
        }
    }
    return out;
}
}
