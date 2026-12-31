#pragma once
#include "foundation/core.hpp"
#include "engine/efct_render.hpp"
#include "engine/map_native_shader.hpp"
#include <memory>
#include <span>
#include <string>
#include <vector>
namespace rsr
{
namespace scene_detail
{
struct State;
}
// Render models items of placed effects through ReIgnite's effect model path (scene_detail::State), for a viewport
// that owns its own camera and targets. One per device and package set. Loading (model, materials, animation, game
// shader stages) runs in prepare() on any one worker thread at a time; adopt() and draw() belong to the UI thread.
class SceneEffectModels
{
  public:
    SceneEffectModels(ID3D11Device *device, std::shared_ptr<const std::vector<Package>> packages);
    // packages stay valid as long as owner lives.
    SceneEffectModels(ID3D11Device *device, std::shared_ptr<const void> owner, std::span<const Package> packages);
    ~SceneEffectModels();
    // Loads what these items need and was not loaded yet, including the animation they play. Worker thread.
    void prepare(const std::vector<EfctNativeDraw::Model> &items);
    // Models of finished prepare() calls become drawable. No decoding here.
    void adopt();
    // The same for a scene view that draws the models itself: they, and the game shader stages, become its own.
    void adopt(scene_detail::State &view);
    // Items whose model was not adopted yet, for prepare().
    std::vector<EfctNativeDraw::Model> missing(const std::vector<EfctNativeDraw::Model> &items) const;
    // Items whose model is not ready are left out and returned, so the caller can prepare them.
    // view_projection: preview axes (Source XZY), row vectors. The caller's context state is kept.
    std::vector<EfctNativeDraw::Model> draw(ID3D11DeviceContext *context,
                                            const std::vector<EfctNativeDraw::Model> &items,
                                            const DirectX::XMFLOAT4X4 &view_projection, const map::NativeFrame &frame,
                                            ID3D11RenderTargetView *color, ID3D11DepthStencilView *depth);
    // Reason a model cannot be drawn; empty when it can or is not loaded yet.
    std::string problem(const std::string &model) const;
    // Distance from the model origin to its farthest vertex, 0 until loaded. Any thread.
    float radius(const std::string &model) const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
// The preview-owned glow and strip textures ReIgnite draws light glows and unresolved rope layers with.
void scene_effect_textures(ID3D11Device *device, Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> &glow,
                           Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> &strip);
}
