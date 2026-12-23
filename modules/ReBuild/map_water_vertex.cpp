// Original explicit serialization of the S3 fields; no engine code.
#include "modules/ReBuild/map_water_vertex.hpp"
#include <bit>
#include <cmath>
#include <limits>
namespace rsr::map
{
bool encode_water_vertices28(std::span<const WaterVertex28> vertices, std::size_t positions, std::size_t normals,
                             Bytes &out, std::string &error, std::size_t max_vertices)
{
    error.clear();
    try
    {
        if (!max_vertices || max_vertices > 1000000 || vertices.empty() || vertices.size() > max_vertices)
            throw Error("Water vertex count exceeds its bounded budget");
        if (!positions || !normals || positions > INT32_MAX || normals > INT32_MAX)
            throw Error("Water vertex tables exceed native signed-index limits");
        Bytes staged;
        staged.reserve(vertices.size() * 28);
        auto u32 = [&](std::uint32_t value) {
            for (unsigned n = 0; n < 4; ++n)
                staged.push_back(std::uint8_t(value >> (n * 8)));
        };
        auto pair = [&](const std::optional<std::array<double, 2>> &values) {
            if (!values)
                throw Error("Both water vertex UV pairs must be supplied explicitly");
            for (double value : *values)
            {
                float encoded = float(value);
                if (!std::isfinite(value) || !std::isfinite(encoded))
                    throw Error("Water vertex UV cannot be encoded as finite float32");
                u32(std::bit_cast<std::uint32_t>(encoded));
            }
        };
        for (const auto &vertex : vertices)
        {
            if (vertex.position_index >= positions || vertex.normal_index >= normals)
                throw Error("Water vertex references an absent position/normal");
            u32(vertex.position_index);
            u32(vertex.normal_index);
            pair(vertex.uv_at8);
            for (auto value : vertex.color)
                staged.push_back(value);
            pair(vertex.uv_at20);
        }
        out = std::move(staged);
        return true;
    }
    catch (const std::exception &exception)
    {
        error = exception.what();
        return false;
    }
}
bool encode_water_vertices32(std::span<const WaterVertex32> vertices, std::size_t positions, std::size_t normals,
                             Bytes &out, std::string &error, std::size_t max_vertices)
{
    error.clear();
    try
    {
        if (!max_vertices || max_vertices > 1000000 || vertices.empty() || vertices.size() > max_vertices)
            throw Error("Water32 vertex count exceeds its bounded budget");
        Bytes staged;
        staged.reserve(vertices.size() * 32);
        for (const auto &vertex : vertices)
        {
            if (!vertex.second_normal_with_sign || (*vertex.second_normal_with_sign & 0x7fffffffu) >= normals)
                throw Error("Water32 requires an explicit in-range second normal index/sign");
            Bytes record;
            std::string detail;
            if (!encode_water_vertices28({static_cast<const WaterVertex28 *>(&vertex), 1}, positions, normals, record,
                                         detail, 1))
                throw Error(detail);
            staged.insert(staged.end(), record.begin(), record.end());
            auto second = *vertex.second_normal_with_sign;
            for (unsigned n = 0; n < 4; ++n)
                staged.push_back(std::uint8_t(second >> (n * 8)));
        }
        out = std::move(staged);
        return true;
    }
    catch (const std::exception &exception)
    {
        error = exception.what();
        return false;
    }
}
}
