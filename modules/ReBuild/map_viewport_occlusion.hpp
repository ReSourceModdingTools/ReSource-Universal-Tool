#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>
#include <cstdint>
#include <memory>
#include <string>
namespace rsr
{
// Conservative standard-Z depth hierarchy: 1 is uncovered/far. Reversed inputs are converted on GPU. No CPU readback.
// The caller must invalidate its visibility result whenever the view or scene changes.
class MapViewportOcclusion
{
  public:
    explicit MapViewportOcclusion(ID3D11Device *);
    ~MapViewportOcclusion();
    MapViewportOcclusion(const MapViewportOcclusion &) = delete;
    MapViewportOcclusion &operator=(const MapViewportOcclusion &) = delete;
    // view24 (optional) records the camera block the depth was rendered with; readback() hands it back.
    bool build(ID3D11ShaderResourceView *depth, std::string &error, bool reversed_z = false,
               const float *view24 = nullptr);
    // Ignore every CPU copy of builds made before this call (scene edit); the next build becomes the oldest usable one.
    void discard_cpu();
    void reset();
    ID3D11ShaderResourceView *texture() const;
    unsigned width() const;
    unsigned height() const;
    unsigned mips() const;
    // Each build() also queues a copy of one coarse level (<=320 texels wide) for CPU tests. readback() maps it without
    // stalling and returns the build generation, or 0 while the copy of the latest build is still in flight.
    // With view24, the newest completed copy of any recent build is returned together with its camera (for reprojected
    // tests while the camera moves); without it only a copy of the latest build is returned.
    std::uint64_t readback(const float *&data, unsigned &width, unsigned &height, float *view24 = nullptr);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
// Conservative CPU visibility test against a read-back level. view is the 24-float viewport camera block the
// hierarchy was built from (eye.xyz,near | right | up | forward | projX,projY,depthA,depthB | ...), reversed-Z input.
struct OcclusionCpuView
{
    const float *depth = nullptr;
    unsigned width = 0, height = 0;
    float view[24]{};
    // Extra radius for a camera that moved since the depth was rendered: the distance between the current eye and
    // view's eye.
    double pad = 0;
    // True only when the whole sphere lies behind the furthest recorded depth over its (padded) screen footprint.
    bool hidden(const float center[3], double radius) const;
};
}
