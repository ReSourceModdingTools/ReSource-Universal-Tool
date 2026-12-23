#pragma once
#include "modules/ReBuild/map_baked_scene.hpp"
#include <memory>
struct ID3D11Device;
struct ID3D11ShaderResourceView;
namespace rsr::map
{
struct BakedSceneView
{
    Vec3 eye{}, right{1, 0, 0}, up{0, 0, 1}, forward{0, 1, 0};
    float exposure{};
    bool tonemap{true}, irradiance_only{};
};
struct BakedSceneGpuStatus
{
    std::size_t material_ranges{}, textured_ranges{}, missing_albedo_ranges{};
};
class MapBakedSceneCanvas
{
    struct Impl;
    std::unique_ptr<Impl> impl;

  public:
    explicit MapBakedSceneCanvas(ID3D11Device *);
    ~MapBakedSceneCanvas();
    // Atomic GPU source replacement; previous immutable scene survives failure.
    void set_scene(std::shared_ptr<const BakedSceneSnapshot>);
    ID3D11ShaderResourceView *render(unsigned width, unsigned height, const BakedSceneView &);
    const BakedSceneGpuStatus &status() const;
};
void test_map_baked_scene_gpu(ID3D11Device *);
}
