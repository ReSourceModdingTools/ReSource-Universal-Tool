#pragma once
// Explicit local viewer event bridge. Native pool/projection/sample/GPU/history
// operations remain distinct; GPU completion never acquires an invented frame age.
#include "foundation/core/render/preview/efct_pixel_visibility_projection.h"
#include "foundation/core/render/preview/efct_pixel_visibility_samples.h"
#include "foundation/core/render/preview/efct_pixel_visibility_pool.h"
#include "foundation/core/render/preview/efct_pixel_visibility_frames.h"
#include "efct_pixel_visibility_gpu.h"
#include "foundation/core/render/preview/efct_pixel_visibility_history.h"
#include <map>
#include <memory>
namespace EfctPixelVisibilityContext
{
class Context
{
    struct Collection
    {
        EfctPixelVisibilityPool::Handle handle;
        std::array<float, 12> history{};
    };
    struct Batch
    {
        std::vector<EfctPixelVisibilityPool::Completion> completions;
    };
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    EfctPixelVisibilityPool::Pool pool_{1024, 1024};
    std::unique_ptr<EfctPixelVisibilityGpu::QueryPass> gpu_;
    std::map<uint64_t, Collection> collections_;
    std::map<uint64_t, Batch> batches_;
    uint64_t next_ = 0;
    EfctPixelVisibilityFrames::Events<EfctPixelVisibilityGpu::Result> frames_;
    std::optional<uint64_t> copied_;
    std::vector<EfctPixelVisibilitySamples::Point> pattern_ = EfctPixelVisibilitySamples::Pattern(256);

  public:
    Context(ID3D11Device *device, ID3D11DeviceContext *context)
        : device_(device), context_(context), gpu_(std::make_unique<EfctPixelVisibilityGpu::QueryPass>(device, context))
    {
    }
    Context(const Context &) = delete;
    Context &operator=(const Context &) = delete;
    void Invalidate()
    {
        pool_.Invalidate();
        frames_.Invalidate();
        copied_.reset();
        collections_.clear();
        batches_.clear();
        gpu_ = std::make_unique<EfctPixelVisibilityGpu::QueryPass>(device_.Get(), context_.Get());
    }
    void BeginCpuFrame(float actualFrameSeconds)
    {
        for (const auto &result : frames_.BeginCpuFrame())
        {
            auto found = batches_.find(result.token);
            if (found == batches_.end())
                throw std::runtime_error("Visibility callback token ownership mismatch");
            for (size_t i = 0; i < found->second.completions.size(); ++i)
                if (!pool_.Complete(found->second.completions[i], result.fractions[i], actualFrameSeconds))
                    throw std::runtime_error("Visibility query completion became stale");
            batches_.erase(found);
        }
        pool_.BeginFrame();
    }
    void BeginRenderFrame()
    {
        if (auto token = frames_.BeginRenderFrame())
        {
            EfctPixelVisibilityGpu::Result result{};
            if (gpu_->Poll(result, true) != EfctPixelVisibilityGpu::Completion::Ready || result.token != *token)
                throw std::runtime_error("Visibility staging token ownership mismatch");
            frames_.QueueReadback(std::move(result));
        }
        copied_.reset();
    }
    void EndRenderFrame() { frames_.EndRenderFrame(copied_); }
    void RestartCollection(uint64_t key) { collections_.erase(key); }
    // The native collection clears the complete context storage before the
    // operator initializer. Fresh rings/cursor and the pooled cached result are zero.
    float Request(uint64_t collection, uint16_t viewKey, const std::array<float, 3> &point,
                  const EfctPixelVisibilityPool::Parameters &parameters, float threshold, bool resetOnZero)
    {
        if (!collection || collections_.size() >= 256 && !collections_.contains(collection))
            throw std::runtime_error("Visibility collection identity/budget");
        auto &state = collections_[collection];
        float cached = pool_.Request(state.handle, viewKey, point, parameters);
        return EfctPixelVisibilityHistory::UpdateQueryHistory(state.history.data(), cached, threshold, resetOnZero);
    }
    // Caller supplies the actual camera matrices and real opaque depth after its
    // opaque pass. This mutates the isolated query graphics pipeline; caller owns
    // restoration of targets/viewport before drawing translucent particles.
    bool SubmitView(uint16_t viewKey, const EfctPixelVisibilityProjection::View &view,
                    const std::array<float, 4> &viewport, ID3D11ShaderResourceView *realDepth)
    {
        if (copied_)
            throw std::runtime_error("Visibility requires one aggregate view submission per frame");
        if (!gpu_->CanSubmit())
            return false;
        auto prepared = pool_.Collect(viewKey);
        std::vector<EfctPixelVisibilitySamples::Rectangle> rectangles;
        std::vector<EfctPixelVisibilityPool::Prepared> accepted;
        std::vector<float> clips;
        for (const auto &p : prepared)
        {
            EfctPixelVisibilityProjection::Rect rectangle{};
            float clip = EfctPixelVisibilityProjection::Project(view, p.point, p.parameters.radius, p.parameters.aspect,
                                                                p.parameters.pixelUnits,
                                                                p.parameters.alternateProjection, rectangle);
            if (clip > 0)
            {
                rectangles.push_back(rectangle);
                accepted.push_back(p);
                clips.push_back(clip);
            }
            else
                pool_.RejectProjection(p);
        }
        if (rectangles.empty())
            return true;
        auto vertices = EfctPixelVisibilitySamples::Pack(rectangles, viewport, 256, pattern_, 65536);
        std::vector<EfctPixelVisibilityGpu::SampleVertex> samples(vertices.size());
        static_assert(sizeof(samples[0]) == sizeof(vertices[0]));
        std::memcpy(samples.data(), vertices.data(), vertices.size() * sizeof(vertices[0]));
        if (next_ == UINT64_MAX)
            throw std::runtime_error("Visibility GPU batch identity exhausted");
        const auto token = ++next_;
        if (!gpu_->Submit(samples, realDepth, token))
            throw std::runtime_error("Visibility query submission lost capacity");
        Batch batch;
        for (size_t i = 0; i < accepted.size(); ++i)
            batch.completions.push_back(pool_.Submit(accepted[i], clips[i]));
        batches_.emplace(token, std::move(batch));
        copied_ = token;
        return true;
    }
    bool CanSubmit() const { return gpu_->CanSubmit(); }
    size_t PendingCount() const { return pool_.PendingCount(); }
};
}
