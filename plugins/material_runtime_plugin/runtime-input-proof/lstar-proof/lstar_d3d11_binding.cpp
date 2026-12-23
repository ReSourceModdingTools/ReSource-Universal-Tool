#include "lstar_d3d11_binding.h"
#include <cstring>
#include <utility>

namespace resource_heat
{
namespace
{
using Microsoft::WRL::ComPtr;
constexpr UINT CommandSlot = 13;
constexpr UINT RowSlot = 127;
} // namespace

void RowBindingCache::Reset() noexcept
{
    entries_ = {};
    context_.Reset();
    next_ = 0;
}

std::unique_ptr<ScopedBinding> ScopedBinding::Bind(ID3D11DeviceContext *immediate,
                                                   ID3D11PixelShader *knownMaterialShader, const DrawInputs &inputs)
{
    if (inputs.sidecar.size() > 65536)
        return {};
    return BindRows(immediate, knownMaterialShader, &inputs.command, sizeof(inputs.command), inputs.sidecar.data(),
                    static_cast<UINT>(inputs.sidecar.size()), sizeof(ProxyRow));
}

std::unique_ptr<ScopedBinding> ScopedBinding::BindOrdinary(ID3D11DeviceContext *immediate,
                                                           ID3D11PixelShader *knownMaterialShader, const void *command,
                                                           UINT bytes)
{
    return BindRows(immediate, knownMaterialShader, command, bytes, nullptr, 0, 0);
}

std::unique_ptr<ScopedBinding> ScopedBinding::BindRows(ID3D11DeviceContext *immediate,
                                                       ID3D11PixelShader *knownMaterialShader, const void *packet,
                                                       UINT bytes, const void *sidecar, UINT count, UINT stride,
                                                       RowBindingCache *cache)
{
    return BindInputs(immediate, knownMaterialShader, packet, bytes, sidecar, count, stride, cache, nullptr);
}

std::unique_ptr<ScopedBinding> ScopedBinding::BindTexture(ID3D11DeviceContext *immediate,
                                                          ID3D11PixelShader *knownMaterialShader, const void *packet,
                                                          UINT bytes, ID3D11ShaderResourceView *texture)
{
    if (!texture)
        return {};
    return BindInputs(immediate, knownMaterialShader, packet, bytes, nullptr, 0, 0, nullptr, texture);
}

std::unique_ptr<ScopedBinding> ScopedBinding::BindInputs(ID3D11DeviceContext *immediate,
                                                         ID3D11PixelShader *knownMaterialShader, const void *packet,
                                                         UINT bytes, const void *sidecar, UINT count, UINT stride,
                                                         RowBindingCache *cache, ID3D11ShaderResourceView *texture)
{
    if (!immediate || !knownMaterialShader || immediate->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE || !packet ||
        bytes == 0 || bytes % 16 || bytes > D3D11_REQ_CONSTANT_BUFFER_ELEMENT_COUNT * 16 || count > 65536 ||
        (count && (!sidecar || !stride || stride > 2048 || stride % 4)))
        return {};

    ComPtr<ID3D11PixelShader> activeShader;
    immediate->PSGetShader(&activeShader, nullptr, nullptr);
    if (activeShader.Get() != knownMaterialShader)
        return {};

    ComPtr<ID3D11Buffer> existingCommand;
    immediate->PSGetConstantBuffers(CommandSlot, 1, &existingCommand);
    if (existingCommand)
        return {};
    ComPtr<ID3D11ShaderResourceView> existingRows;
    immediate->PSGetShaderResources(RowSlot, 1, &existingRows);
    if (existingRows)
        return {};

    ComPtr<ID3D11Buffer> command;
    ComPtr<ID3D11ShaderResourceView> rows(texture);
    const auto rowBytes = count * stride;
    if (cache && (bytes > 256 || rowBytes > 4096))
        cache = nullptr;
    if (cache)
    {
        if (cache->context_.Get() != immediate)
        {
            cache->Reset();
            cache->context_ = immediate;
        }
        for (const auto &entry : cache->entries_)
        {
            if (entry.command && entry.bytes == bytes && entry.count == count && entry.stride == stride &&
                std::memcmp(entry.data.data(), packet, bytes) == 0 &&
                (!count || std::memcmp(entry.data.data() + bytes, sidecar, rowBytes) == 0))
            {
                command = entry.command;
                rows = entry.rows;
                break;
            }
        }
    }
    if (!command)
    {
        ComPtr<ID3D11Device> device;
        immediate->GetDevice(&device);
        const D3D11_BUFFER_DESC commandDesc{bytes, D3D11_USAGE_IMMUTABLE, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
        const D3D11_SUBRESOURCE_DATA commandData{packet, 0, 0};
        if (FAILED(device->CreateBuffer(&commandDesc, &commandData, &command)))
            return {};
        if (count)
        {
            const D3D11_BUFFER_DESC desc{
                rowBytes, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED,
                stride};
            const D3D11_SUBRESOURCE_DATA data{sidecar, 0, 0};
            ComPtr<ID3D11Buffer> buffer;
            if (FAILED(device->CreateBuffer(&desc, &data, &buffer)))
                return {};

            D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc{};
            viewDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
            viewDesc.Buffer.NumElements = count;
            if (FAILED(device->CreateShaderResourceView(buffer.Get(), &viewDesc, &rows)))
                return {};
        }
        if (cache)
        {
            try
            {
                RowBindingCache::Entry entry;
                entry.bytes = bytes;
                entry.count = count;
                entry.stride = stride;
                entry.data.resize(bytes + rowBytes);
                std::memcpy(entry.data.data(), packet, bytes);
                if (count)
                    std::memcpy(entry.data.data() + bytes, sidecar, rowBytes);
                entry.command = command;
                entry.rows = rows;
                cache->entries_[cache->next_] = std::move(entry);
                cache->next_ = (cache->next_ + 1) % cache->entries_.size();
            }
            catch (const std::bad_alloc &)
            {
                // The newly created resources can still cover this draw.
            }
        }
    }

    auto scope = std::unique_ptr<ScopedBinding>(new ScopedBinding(immediate));
    scope->command_ = std::move(command);
    scope->rows_ = std::move(rows);
    auto *commandBuffer = scope->command_.Get();
    auto *rowView = scope->rows_.Get();
    immediate->PSSetConstantBuffers(CommandSlot, 1, &commandBuffer);
    if (rowView)
        immediate->PSSetShaderResources(RowSlot, 1, &rowView);
    if (texture)
    {
        ComPtr<ID3D11ShaderResourceView> bound;
        immediate->PSGetShaderResources(RowSlot, 1, &bound);
        if (bound.Get() != texture)
            return {};
    }
    return scope;
}

ScopedBinding::~ScopedBinding()
{
    ComPtr<ID3D11Buffer> activeCommand;
    context_->PSGetConstantBuffers(CommandSlot, 1, &activeCommand);
    if (activeCommand.Get() == command_.Get())
    {
        ID3D11Buffer *emptyCommand = nullptr;
        context_->PSSetConstantBuffers(CommandSlot, 1, &emptyCommand);
    }
    if (rows_)
    {
        ComPtr<ID3D11ShaderResourceView> activeRows;
        context_->PSGetShaderResources(RowSlot, 1, &activeRows);
        if (activeRows.Get() == rows_.Get())
        {
            ID3D11ShaderResourceView *emptyRows = nullptr;
            context_->PSSetShaderResources(RowSlot, 1, &emptyRows);
        }
    }
}

} // namespace resource_heat
