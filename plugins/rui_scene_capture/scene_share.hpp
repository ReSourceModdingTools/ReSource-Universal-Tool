#pragma once
#include "../../modules/ReInterface/rui_scene_protocol.hpp"

namespace resource::rui_scene
{
// Call on the owning render thread at native RUI's scene-texture submission.
// The SRV is the scene input bound by the renderer, whose owning context
// records the GPU copy. Keep the publisher alive alongside that renderer.
class Publisher
{
    std::wstring channel_;
    ComPtr<ID3D11Texture2D> texture_;
    ComPtr<IDXGIKeyedMutex> mutex_;
    D3D11_TEXTURE2D_DESC layout_{};
    HANDLE handle_ = nullptr, request_ = nullptr, ready_ = nullptr;

    void reset()
    {
        if (handle_)
            CloseHandle(handle_);
        handle_ = nullptr;
        mutex_.Reset();
        texture_.Reset();
        layout_ = {};
    }

  public:
    explicit Publisher(unsigned channel = scene_channel) : channel_(name(GetCurrentProcessId(), channel))
    {
        request_ = CreateEventW(nullptr, FALSE, FALSE, (channel_ + L".Request").c_str());
        ready_ = CreateEventW(nullptr, TRUE, FALSE, (channel_ + L".Ready").c_str());
    }
    Publisher(const Publisher &) = delete;
    Publisher &operator=(const Publisher &) = delete;
    ~Publisher()
    {
        reset();
        if (request_)
            CloseHandle(request_);
        if (ready_)
            CloseHandle(ready_);
    }

    bool available() const { return request_ && ready_; }

    template <class Resolve> HRESULT publish_target(ID3D11DeviceContext *context, Resolve &&resolve)
    {
        if (!requested())
            return S_FALSE;
        auto *scene = resolve();
        if (!scene)
            return E_INVALIDARG;
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        scene->GetDesc(&view);
        if (view.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D)
            return E_NOTIMPL;
        ComPtr<ID3D11Resource> resource;
        scene->GetResource(&resource);
        return copy(context, resource.Get(), view.Format, view.Texture2D.MostDetailedMip);
    }

    HRESULT publish(ID3D11DeviceContext *context, ID3D11ShaderResourceView *scene)
    {
        return publish_target(context, [scene] { return scene; });
    }

    HRESULT publish_world(ID3D11DeviceContext *context, WorldState &state)
    {
        if (!requested())
            return S_FALSE;
        if (!context)
            return E_INVALIDARG;
        ComPtr<ID3D11RenderTargetView> target;
        ComPtr<ID3D11DepthStencilView> depthView;
        context->OMGetRenderTargets(1, &target, &depthView);
        if (!target)
            return E_NOTIMPL;
        ComPtr<ID3D11DepthStencilState> depth;
        UINT stencilRef = 0;
        context->OMGetDepthStencilState(&depth, &stencilRef);
        ComPtr<ID3D11RasterizerState> raster;
        context->RSGetState(&raster);
        D3D11_DEPTH_STENCIL_DESC depthDesc{};
        depthDesc.DepthEnable = TRUE;
        depthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        depthDesc.DepthFunc = D3D11_COMPARISON_LESS;
        if (depth)
            depth->GetDesc(&depthDesc);
        D3D11_DEPTH_STENCIL_VIEW_DESC depthViewDesc{};
        if (depthView)
            depthView->GetDesc(&depthViewDesc);
        D3D11_RASTERIZER_DESC rasterDesc{};
        rasterDesc.DepthClipEnable = TRUE;
        if (raster)
            raster->GetDesc(&rasterDesc);
        state.depthEnabled = depthDesc.DepthEnable;
        state.depthWrite = depthDesc.DepthWriteMask;
        state.depthFunction = depthDesc.DepthFunc;
        state.depthFormat = depthViewDesc.Format;
        state.depthViewFlags = depthViewDesc.Flags;
        state.stencilEnabled = depthDesc.StencilEnable;
        state.stencilRef = stencilRef;
        state.depthClip = rasterDesc.DepthClipEnable;
        state.scissorEnabled = rasterDesc.ScissorEnable;
        D3D11_RENDER_TARGET_VIEW_DESC view{};
        target->GetDesc(&view);
        if (view.ViewDimension != D3D11_RTV_DIMENSION_TEXTURE2D &&
            view.ViewDimension != D3D11_RTV_DIMENSION_TEXTURE2DMS)
            return E_NOTIMPL;
        ComPtr<ID3D11Resource> resource;
        target->GetResource(&resource);
        return copy(context, resource.Get(), view.Format,
                    view.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D ? view.Texture2D.MipSlice : 0);
    }

  private:
    bool requested() const { return request_ && ready_ && WaitForSingleObject(request_, 0) == WAIT_OBJECT_0; }

    HRESULT copy(ID3D11DeviceContext *context, ID3D11Resource *resource, DXGI_FORMAT format, unsigned mip)
    {
        if (!resource || !context || context->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
            return E_INVALIDARG;
        if (!supported(format))
            return E_NOTIMPL;
        ComPtr<ID3D11Texture2D> source;
        if (FAILED(resource->QueryInterface(IID_PPV_ARGS(&source))))
            return E_NOTIMPL;
        D3D11_TEXTURE2D_DESC input{};
        source->GetDesc(&input);
        if (input.ArraySize != 1 || mip >= input.MipLevels)
            return E_NOTIMPL;
        if (input.SampleDesc.Count > 1)
        {
            ComPtr<ID3D11Device> device;
            context->GetDevice(&device);
            UINT support = 0;
            if (FAILED(device->CheckFormatSupport(format, &support)) ||
                !(support & D3D11_FORMAT_SUPPORT_MULTISAMPLE_RESOLVE))
                return E_NOTIMPL;
        }
        auto width = input.Width >> mip, height = input.Height >> mip;
        width = width ? width : 1;
        height = height ? height : 1;
        if (width > 8192 || height > 8192)
            return E_INVALIDARG;

        if (!texture_ || layout_.Width != width || layout_.Height != height || layout_.Format != format)
        {
            reset();
            ComPtr<ID3D11Device> device;
            context->GetDevice(&device);
            layout_.Width = width;
            layout_.Height = height;
            layout_.MipLevels = layout_.ArraySize = 1;
            layout_.Format = format;
            layout_.SampleDesc.Count = 1;
            layout_.Usage = D3D11_USAGE_DEFAULT;
            layout_.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            layout_.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
            auto status = device->CreateTexture2D(&layout_, nullptr, &texture_);
            if (FAILED(status))
            {
                reset();
                return status;
            }
            status = texture_.As(&mutex_);
            if (FAILED(status))
            {
                reset();
                return status;
            }
        }
        const auto status = mutex_->AcquireSync(0, 0);
        if (status != S_OK)
        {
            if (status == WAIT_ABANDONED)
                reset();
            return status;
        }
        if (input.SampleDesc.Count > 1)
            context->ResolveSubresource(texture_.Get(), 0, source.Get(), mip, format);
        else
            context->CopySubresourceRegion(texture_.Get(), 0, 0, 0, 0, source.Get(), mip, nullptr);
        context->Flush();
        const auto released = mutex_->ReleaseSync(0);
        if (FAILED(released))
        {
            reset();
            return released;
        }
        if (!handle_)
        {
            ComPtr<IDXGIResource1> shared;
            auto result = texture_.As(&shared);
            if (SUCCEEDED(result))
                result = shared->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ, channel_.c_str(), &handle_);
            if (FAILED(result))
            {
                reset();
                return result;
            }
        }
        return SetEvent(ready_) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
    }
};

// Keep one instance on the renderer thread and pass live SRVs while they are valid.
class Capture
{
    std::array<std::unique_ptr<Publisher>, scene_channel> targets_;
    Publisher world_{world_channel};
    HANDLE metadata_ = nullptr;
    WorldState *worldState_ = nullptr;

  public:
    Capture()
    {
        for (unsigned channel = 0; channel < scene_channel; ++channel)
            targets_[channel] = std::make_unique<Publisher>(channel);
        const auto channel = name(GetCurrentProcessId(), world_channel) + L".State";
        metadata_ =
            CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(WorldState), channel.c_str());
        if (metadata_)
            worldState_ = static_cast<WorldState *>(MapViewOfFile(metadata_, FILE_MAP_WRITE, 0, 0, sizeof(WorldState)));
        if (worldState_)
            *worldState_ = {};
    }

    ~Capture()
    {
        if (worldState_)
            UnmapViewOfFile(worldState_);
        if (metadata_)
            CloseHandle(metadata_);
    }

    template <class Resolve> void target(unsigned slot, unsigned plane, ID3D11DeviceContext *context, Resolve &&resolve)
    {
        if (slot < target_count && plane < target_planes)
            targets_[target_channel(slot, plane)]->publish_target(context, resolve);
    }

    void world(ID3D11DeviceContext *context)
    {
        WorldState unused{};
        world_.publish_world(context, worldState_ ? *worldState_ : unused);
    }
};
}
