#pragma once
#include "foundation/texture_view.hpp"
#include <memory>
struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11ShaderResourceView;
namespace rsr
{
// Original shared-device GPU canvas. All controls belong to the caller's ImGui UI.
class TextureCanvas
{
    class Impl;
    std::unique_ptr<Impl> impl_;

  public:
    TextureCanvas(ID3D11Device *, ID3D11DeviceContext *);
    ~TextureCanvas();
    TextureCanvas(const TextureCanvas &) = delete;
    TextureCanvas &operator=(const TextureCanvas &) = delete;
    void set(std::span<const std::uint8_t> dds);
    void clear();
    void select(unsigned layer, unsigned mip);
    TextureViewSelection selection() const;
    void background(COLORREF color);
    void alpha(bool show, bool invert = false);
    void checkerboard(bool show);
    void zoom(float factor);
    float zoom() const;
    ID3D11ShaderResourceView *render(unsigned width, unsigned height);
};
}
