#pragma once

#include "lstar_render_input.h"

#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <memory>
#include <vector>

namespace resource_heat
{

class RowBindingCache
{
  public:
    void Reset() noexcept;

  private:
    friend class ScopedBinding;
    struct Entry
    {
        UINT bytes{}, count{}, stride{};
        std::vector<unsigned char> data;
        Microsoft::WRL::ComPtr<ID3D11Buffer> command;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> rows;
    };
    std::array<Entry, 8> entries_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    std::size_t next_{};
};

// Scope must cover the synchronous Draw/DrawIndexed calls on the validated
// render thread, after native shader setup. A different shader, context or
// occupied slot means the caller leaves the draw untouched.
class ScopedBinding
{
  public:
    static std::unique_ptr<ScopedBinding> Bind(ID3D11DeviceContext *immediate, ID3D11PixelShader *knownMaterialShader,
                                               const DrawInputs &inputs);
    static std::unique_ptr<ScopedBinding> BindOrdinary(ID3D11DeviceContext *immediate,
                                                       ID3D11PixelShader *knownMaterialShader, const void *command,
                                                       UINT bytes);
    static std::unique_ptr<ScopedBinding> BindRows(ID3D11DeviceContext *immediate,
                                                   ID3D11PixelShader *knownMaterialShader, const void *command,
                                                   UINT bytes, const void *rows, UINT rowCount, UINT rowStride,
                                                   RowBindingCache *cache = nullptr);
    static std::unique_ptr<ScopedBinding> BindTexture(ID3D11DeviceContext *immediate,
                                                      ID3D11PixelShader *knownMaterialShader, const void *command,
                                                      UINT bytes, ID3D11ShaderResourceView *texture);
    ScopedBinding(const ScopedBinding &) = delete;
    ScopedBinding &operator=(const ScopedBinding &) = delete;
    ~ScopedBinding();

  private:
    static std::unique_ptr<ScopedBinding> BindInputs(ID3D11DeviceContext *immediate,
                                                     ID3D11PixelShader *knownMaterialShader, const void *command,
                                                     UINT bytes, const void *rows, UINT rowCount, UINT rowStride,
                                                     RowBindingCache *cache, ID3D11ShaderResourceView *texture);
    explicit ScopedBinding(ID3D11DeviceContext *immediate) : context_(immediate) {}
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> command_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> rows_;
};

} // namespace resource_heat
