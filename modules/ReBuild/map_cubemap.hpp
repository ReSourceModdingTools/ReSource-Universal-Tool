#pragma once
#include "formats/map_document.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace rsr
{
enum class MapCubemapProfile
{
    ApexSeason3,
    Titanfall2
};
struct MapCubemapOptions
{
    map::Vec3 position{0, 0, 128};
    unsigned resolution{256};
    std::size_t memory_budget{}; // 0: the adapter's dedicated (else shared) video memory
    MapCubemapProfile profile{MapCubemapProfile::ApexSeason3};
};
struct MapCubemapStatus
{
    bool busy{}, ready{};
    unsigned completed_faces{}, resolution{}, mip_levels{}, published_mip_levels{};
    std::size_t texture_bytes{};
    std::string message;
};
struct MapCubemapFace
{
    map::Vec3 position, forward, right, up;
    unsigned index{}, resolution{};
    ID3D11RenderTargetView *target{};
    ID3D11DepthStencilView *depth{};
};
// Original UI-thread GPU service. Renders one face per call, publishes only a
// complete cube, and preserves the previous published cube on cancel/failure.
// Profiles describe authoring metadata only, not verified native asset layouts.
class MapCubemapService
{
  public:
    explicit MapCubemapService(ID3D11Device *device);
    ~MapCubemapService();
    bool begin(const MapCubemapOptions &options, std::uint64_t revision, std::string &error);
    bool capture_next(std::uint64_t revision, const std::function<void(const MapCubemapFace &)> &render,
                      std::string &error);
    void cancel();
    const MapCubemapStatus &status() const;
    ID3D11ShaderResourceView *texture() const;
    bool dds_bytes(std::vector<std::uint8_t> &output, std::string &error);
    bool export_dds(const std::filesystem::path &destination, std::string &error);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
// env_cubemap marker origins in document order. This order is the S3 sample
// order and the cube-array layer order (map_source_cubemap_runtime.cpp).
std::vector<map::Vec3> map_cubemap_markers(const map::Document &document);
// S3 BSP47 lump 42 rows, 16 bytes each: int32 x, y, z, then a 4-byte tail.
// The loader reads the int3 and ignores the tail; it is written as 0
// (as in the installed mp_eden route). Fails on non-finite or out-of-range points.
bool map_cubemap_samples(std::span<const map::Vec3> points, std::vector<std::uint8_t> &rows, std::string &error);
// Merge single-cube DX10 DDS files (MapCubemapService::dds_bytes) into one
// DX10 cube-array DDS: arraySize = cubes, layer i = cubes[i]. All headers must match.
bool map_cubemap_array_dds(std::span<const std::vector<std::uint8_t>> cubes, std::vector<std::uint8_t> &array,
                           std::string &error);
// Capture each point with `service` (6 faces each, synchronously, on the
// thread that owns the device context) and merge them in point order.
bool capture_map_cubemap_array(MapCubemapService &service, std::span<const map::Vec3> points, unsigned resolution,
                               std::uint64_t revision, const std::function<void(const MapCubemapFace &)> &render,
                               std::vector<std::uint8_t> &array, std::string &error);
void test_map_cubemap();
}
