#pragma once

#include "ordinary_draw_adapter.h"

#include <mutex>
#include <optional>

namespace resource::materials
{

struct QueueCommandIdentity
{
    const void *queueStorage{};
    const void *command{};
    const void *modelHeader{};
    std::uint64_t queueGeneration{};
    std::uint32_t opcodeRva{};
};

struct QueuedOrdinaryModel
{
    DrawLease owner;
    std::shared_ptr<const Snapshot> snapshot;
};

// One-command, one-replay ownership. These inputs come from audited SDK tap
// sites. A caller must supply the same queue generation on both threads.
class OrdinaryQueueOwnership
{
  public:
    static constexpr std::uint32_t CommandOpcode = 0x4528c0;
    static constexpr std::uint32_t Executor = 0x458b10;
    static constexpr std::uint32_t AllocateReturn = 0x458042;
    static constexpr std::uint32_t CommitReturn = 0x458176;
    static constexpr std::uint32_t CommandBytes = 0x1e0;
    static constexpr std::size_t Capacity = 128;

    bool Track(const QueueCommandIdentity &identity, DrawLease owner, const void *expectedModelHeader,
               std::shared_ptr<const Snapshot> snapshot);
    std::optional<QueuedOrdinaryModel> Consume(const QueueCommandIdentity &identity, std::uint64_t activeSession);
    // For a callback registered exclusively by the bridge after each reuse
    // invalidates the old command address.
    std::optional<QueuedOrdinaryModel> ConsumeWrapped(const void *queueStorage, const void *command,
                                                      const void *modelHeader, std::uint32_t opcodeRva,
                                                      std::uint64_t activeSession);
    void ForgetWrapped(const void *command);
    void Retire(const void *queueStorage, std::uint64_t queueGeneration);
    void Clear();

  private:
    struct Entry
    {
        QueueCommandIdentity identity;
        QueuedOrdinaryModel model;
    };
    std::mutex lock_;
    std::array<std::optional<Entry>, Capacity> entries_{};
};

} // namespace resource::materials
