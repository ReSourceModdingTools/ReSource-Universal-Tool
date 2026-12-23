#include "ordinary_queue_ownership.h"

#include <utility>

namespace resource::materials
{
namespace
{
bool Valid(const QueueCommandIdentity &value)
{
    return value.queueStorage && value.command && value.modelHeader && value.queueGeneration &&
           value.opcodeRva == OrdinaryQueueOwnership::CommandOpcode &&
           (reinterpret_cast<std::uintptr_t>(value.command) & 15) == 0;
}

bool Same(const QueueCommandIdentity &a, const QueueCommandIdentity &b)
{
    return a.queueStorage == b.queueStorage && a.command == b.command && a.modelHeader == b.modelHeader &&
           a.queueGeneration == b.queueGeneration;
}
} // namespace

bool OrdinaryQueueOwnership::Track(const QueueCommandIdentity &identity, DrawLease owner,
                                   const void *expectedModelHeader, std::shared_ptr<const Snapshot> snapshot)
{
    if (!Valid(identity) || identity.modelHeader != expectedModelHeader || !owner.session || !owner.generation ||
        !owner.entitySerial || !owner.renderable || !snapshot)
        return false;
    std::lock_guard guard(lock_);
    std::optional<Entry> *free = nullptr;
    for (auto &item : entries_)
    {
        if (item && item->identity.command == identity.command)
            return false;
        if (!item && !free)
            free = &item;
    }
    if (!free)
        return false;
    *free = Entry{identity, {owner, std::move(snapshot)}};
    return true;
}

std::optional<QueuedOrdinaryModel> OrdinaryQueueOwnership::Consume(const QueueCommandIdentity &identity,
                                                                   std::uint64_t activeSession)
{
    if (!Valid(identity) || !activeSession)
        return std::nullopt;
    std::lock_guard guard(lock_);
    for (auto &item : entries_)
    {
        if (!item || item->identity.command != identity.command)
            continue;
        if (!Same(item->identity, identity) || item->model.owner.session != activeSession)
            return std::nullopt;
        auto model = std::move(item->model);
        item.reset();
        return model;
    }
    return std::nullopt;
}

std::optional<QueuedOrdinaryModel> OrdinaryQueueOwnership::ConsumeWrapped(const void *queueStorage, const void *command,
                                                                          const void *modelHeader,
                                                                          std::uint32_t opcodeRva,
                                                                          std::uint64_t activeSession)
{
    if (!queueStorage || !command || !modelHeader || opcodeRva != CommandOpcode || !activeSession ||
        (reinterpret_cast<std::uintptr_t>(command) & 15) != 0)
        return std::nullopt;
    std::lock_guard guard(lock_);
    for (auto &entry : entries_)
    {
        if (!entry || entry->identity.command != command)
            continue;
        auto saved = std::move(*entry);
        entry.reset();
        if (saved.identity.queueStorage != queueStorage || saved.identity.modelHeader != modelHeader ||
            saved.model.owner.session != activeSession)
            return std::nullopt;
        return std::move(saved.model);
    }
    return std::nullopt;
}

void OrdinaryQueueOwnership::ForgetWrapped(const void *command)
{
    std::lock_guard guard(lock_);
    for (auto &entry : entries_)
    {
        if (entry && entry->identity.command == command)
        {
            entry.reset();
            return;
        }
    }
}

void OrdinaryQueueOwnership::Retire(const void *base, std::uint64_t generation)
{
    std::lock_guard guard(lock_);
    for (auto &item : entries_)
    {
        if (item && item->identity.queueStorage == base && item->identity.queueGeneration == generation)
            item.reset();
    }
}

void OrdinaryQueueOwnership::Clear()
{
    std::lock_guard guard(lock_);
    for (auto &item : entries_)
        item.reset();
}

} // namespace resource::materials
