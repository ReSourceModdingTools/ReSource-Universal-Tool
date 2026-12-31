// Pushes on the parts of a body that wait until the physics has finished its step. No game code in here.
#pragma once

#include <mutex>
#include <utility>
#include <vector>

#include "../kernel/types.hpp"

namespace npci
{
struct PartPush
{
    void* body = nullptr; // of the physics: the part itself, not whose part it is
    Vec3 force;
    bool at_point = false; // false: at the centre, so it does not turn the part
    Vec3 point;
};

// Any thread may add. A body that is removed takes its pushes along.
class PartPushes
{
  public:
    void add(const PartPush& push)
    {
        const std::lock_guard<std::mutex> held(own_);
        waiting_.push_back(push);
    }

    void forget(const void* body)
    {
        const std::lock_guard<std::mutex> held(own_);
        std::erase_if(waiting_, [body](const PartPush& push) { return push.body == body; });
    }

    // Everything that waits, in the order it came. Nothing is left.
    std::vector<PartPush> take()
    {
        const std::lock_guard<std::mutex> held(own_);
        return std::exchange(waiting_, {});
    }

  private:
    std::mutex own_;
    std::vector<PartPush> waiting_;
};
} // namespace npci
