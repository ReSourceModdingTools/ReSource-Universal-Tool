#pragma once
// Editor-only preview for imported Apex (rpak) water, foam/waterfall and
// atmosphere/fog-card materials. Their native shaders (refraction, depth blend)
// have no editor equivalent, so the generic material path drew them opaque grey.
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>
#include <unordered_map>

#include <string_view>
namespace rsr
{
struct ModelMaterialBinding;
}
namespace rsr::map
{
// 0 = normal material path, 1 = procedural water, 2 = fog/atmosphere card (4 = natively additive one), 3 =
// alpha-blended water texture (foam, waterfall), 5 = ocean water.
int map_water_preview_kind(const ModelMaterialBinding *binding);
// Engine-drawn surfaces whose material is absent from loaded packages (Apex water_body oceans): kind by name.
int map_water_preview_kind_for_name(std::string_view material_name);
// Bumped whenever map_water_set_detected changes the detected sets (callers caching kind-by-name results).
unsigned map_water_detection_serial();
// Surface-water bindings whose normal map can texture the ocean preview (the map's own BSP water materials).
bool map_water_texture_source(const ModelMaterialBinding *binding);
// Water materials detected from map data (Apex importer: texdata water flags -> worldspawn
// _resource_import_water_materials / _resource_import_water_sheets, ';'-separated; water_body entity materials =
// oceans).
// While any are set they take precedence over the material-path heuristic, which stays the fallback for
// materials the map data does not cover (prop materials, maps without water flags).
void map_water_set_detected(std::string_view water, std::string_view sheets, std::string_view oceans,
                            bool bsp_only = false);
class MapWaterPreview
{
  public:
    // Call after the generic bind; switches to the water pixel shader/blend for
    // water-like bindings and restores main_ps otherwise.
    void apply(ID3D11DeviceContext *context, const ModelMaterialBinding *binding, ID3D11PixelShader *main_ps,
               int unresolved_kind = 0);
    // Creates the water pipeline objects up front (map load), so apply() never creates them on first visible water.
    void prepare(ID3D11Device *device);
    // Per frame: game height fog (c_fogParams k0..k4, null = none) and, for the ocean (kind 5), a
    // distance fade [fade_start, fade_end] (fade_start<=0 disables) so a projected sky shows past it.
    void set_environment(const float (*fog)[4], float fade_start, float fade_end);
    // Per frame, ocean (kind 5) inputs: the map's water normal map, the environment cube (null = sky gradient) and its
    // top mip; the opaque scene depth copy once it exists (null = imported per-vertex depth, e.g. cubemap captures).
    void set_ocean(ID3D11ShaderResourceView *normal, ID3D11ShaderResourceView *cube, float cube_mips);
    void set_scene_depth(ID3D11ShaderResourceView *depth) { scene_depth = depth; }

  private:
    float environment[7][4]{};
    ID3D11ShaderResourceView *scene_depth = nullptr, *ocean_normal = nullptr, *ocean_cube = nullptr;
    float ocean_cube_mips = 0;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> ocean_shader;
    Microsoft::WRL::ComPtr<ID3D11BlendState> ocean_blend;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> ocean_sampler;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> shader;
    Microsoft::WRL::ComPtr<ID3D11BlendState> blend;
    Microsoft::WRL::ComPtr<ID3D11Buffer> constants;
    bool active = false, failed = false;
};
}
