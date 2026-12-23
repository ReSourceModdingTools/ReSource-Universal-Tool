// Explicit local scene event ordering derived from native415D70/403A10 and
// callback-queue drain3DEE90. This is not an engine worker scheduler replica.
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>
namespace EfctPixelVisibilityFrames
{
template <class Result> class Events
{
    enum class Phase
    {
        Idle,
        Cpu,
        Render
    };
    Phase phase_ = Phase::Idle;
    std::array<std::optional<uint64_t>, 2> slots_{};
    unsigned slot_ = 0;
    std::vector<Result> callbacks_;
    static void Need(bool value, const char *text)
    {
        if (!value)
            throw std::runtime_error(text);
    }

  public:
    // Deliver these results to Pool::Complete using this CPU frame's delta.
    std::vector<Result> BeginCpuFrame()
    {
        Need(phase_ == Phase::Idle, "Visibility CPU frame order");
        phase_ = Phase::Cpu;
        std::vector<Result> ready;
        ready.swap(callbacks_);
        return ready;
    }
    // Native toggles FIRST, then maps the selected old staging slot. A returned
    // token must be resolved before completing this render frame. A caller may
    // block on its actual GPU copy, matching native Map(READ,flags0).
    std::optional<uint64_t> BeginRenderFrame()
    {
        Need(phase_ == Phase::Cpu, "Visibility render frame order");
        phase_ = Phase::Render;
        slot_ ^= 1;
        return slots_[slot_];
    }
    void QueueReadback(Result result)
    {
        Need(phase_ == Phase::Render && slots_[slot_] && *slots_[slot_] == result.token,
             "Visibility staging token mismatch");
        callbacks_.push_back(std::move(result));
        slots_[slot_].reset();
    }
    // One aggregate query target/copy per bounded local scene frame. No query
    // batch still advances the staging selector, just as the native frame does.
    void EndRenderFrame(std::optional<uint64_t> copiedToken = {})
    {
        Need(phase_ == Phase::Render && !slots_[slot_], "Visibility old readback unresolved");
        if (copiedToken)
            Need(*copiedToken != 0, "Invalid visibility copy token");
        slots_[slot_] = copiedToken;
        phase_ = Phase::Idle;
    }
    void EndRenderFrame(uint64_t copiedToken)
    {
        EndRenderFrame(copiedToken ? std::optional<uint64_t>(copiedToken) : std::nullopt);
    }
    void Invalidate()
    {
        slots_ = {};
        callbacks_.clear();
        slot_ = 0;
        phase_ = Phase::Idle;
    }
};
}
