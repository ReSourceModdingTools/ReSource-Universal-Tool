#pragma once
#include "tracker_storage.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <vector>
#include <cstring>
#include <stdexcept>
#include <cstdio>
#include <iterator>
#include <intrin.h>

namespace resource::assettracker
{
// UIMG atlases live in a native fixed pool (30 x 0x48 in the image). Its pop
// returns 0xffffffff when empty and the allocator masks that into a slot
// outside the pool, so a launch holding more than 30 atlases wrote out of
// bounds. The pool is relocated into plugin-owned storage sized by the native
// atlas index, a 1-byte field of every image lookup entry. Every native operand
// that addresses the pool is verified before any write; any mismatch rejects
// the whole startup transaction.
//
// Native UIMG change callback removes image hashes using the old pak header.
// Pak replacement may have released that header's hash payload already. Keep
// the removal metadata owned by the destination atlas until its next change.
// Rendering continues to use the native new header and its original payload.
//
// An image name belongs to 1 atlas. A later atlas with the same name takes it,
// so a mod can replace a stock image. The native removal does not know that:
// it removes the names of an atlas whoever owns them now, and searches forever
// for a name that is not registered. The callback is given only names it can
// remove, and a name goes back to the atlas it was taken from.
class AtlasMetadataLifetime
{
  public:
    static constexpr std::uintptr_t bindingRva = 0x27240af0;
    static constexpr std::uintptr_t callbackRva = 0x2f39c0;
    static constexpr std::uintptr_t allocatorRva = 0x270f4cf0;
    static constexpr std::uintptr_t backingRva = 0x270f5060;
    static constexpr std::uintptr_t allocateRva = 0x43c220, freeRva = 0x43c270, errorRva = 0x1eaf50;
    static constexpr std::uint32_t nativeCapacity = 30, atlasStride = 0x48;
    // Change callback stores the atlas index as one byte (hash entry +6):
    // mov byte ptr [r9+6],bpl. Every reader uses movzx of that byte.
    static constexpr std::uint32_t indexStoreRva = 0x2f3c58;
    static constexpr const char *indexStore = "41886906";
    static constexpr std::uint32_t atlasIndexLimit = 1u << (8 * sizeof(std::uint8_t));
    // Image names: a native hash of 8-byte records.
    static constexpr std::uintptr_t registryRva = 0xc05f298;
    struct Code
    {
        std::uint32_t rva;
        const char *bytes;
    };
    // What the callback reads of an old header, where it finds a name and how
    // it writes a record. Displacements to the registry are part of the bytes.
    static constexpr Code registryCode[] = {
        {0x2f39f0, "66453b780c"},
        {0x2f3a00, "488b46284c8b1d95b8d60b8bcf8b04c8448bc0"},
        {0x2f3a20, "44230599b8d60b488b0d7ab8d60b4e630c81"},
        {0x2f3c49, "498b46288b0c06418909664189790441886906498b46280fb654060441885107"},
    };
    using ChangeFn = void (*)(void *, const void *, const void *);
    using AllocateFn = void *(*)(void *, std::size_t, std::size_t);
    using FreeFn = void (*)(void *, void *);
    using ErrorFn = void (*)(int, const char *, ...);
    struct Allocator
    {
        AllocateFn allocate;
        FreeFn free;
        NativeFixedArray pool;
    };
    static_assert(sizeof(Allocator) == 48 && offsetof(Allocator, pool) == 16);
    struct Patch
    {
        std::uintptr_t address;
        std::vector<unsigned char> before, after;
    };
    struct Region
    {
        const unsigned char *data;
        std::size_t bytes;
    };

    // owners: native loaded-asset records; ownerOffset is their native data
    // pointer. foreign: other native records that must not hold pool pointers.
    std::vector<Patch> Prepare(std::uintptr_t host, Region owners, std::size_t ownerStride, std::size_t ownerOffset,
                               const std::vector<Region> &foreign)
    {
        Need(!prepared_ && !published_, "Atlas metadata lifetime already prepared");
        callbackSlot_ = reinterpret_cast<ChangeFn *>(host + bindingRva + 0x20);
        original_ = reinterpret_cast<ChangeFn>(host + callbackRva);
        error_ = reinterpret_cast<ErrorFn>(host + errorRva);
        allocate_ = reinterpret_cast<AllocateFn>(host + allocateRva);
        free_ = reinterpret_cast<FreeFn>(host + freeRva);
        allocator_ = reinterpret_cast<Allocator *>(host + allocatorRva);
        auto *backing = reinterpret_cast<unsigned char *>(host + backingRva);
        host_ = host;
        Need(*callbackSlot_ == original_, "UIMG change callback differs from reviewed S3 profile");
        const auto *binding = reinterpret_cast<const unsigned char *>(host + bindingRva);
        Need(Read<std::uint32_t>(binding) == 0x676d6975 && Read<std::uint32_t>(binding + 4) == 10,
             "UIMG binding type/version differs from reviewed S3 profile");
        Need(Read<std::uint32_t>(binding + 0x30) == 0x40 && Read<std::uint32_t>(binding + 0x34) == atlasStride,
             "UIMG binding size differs from reviewed S3 profile");
        Need(Read<const void *>(binding + 0x28) == allocator_,
             "UIMG binding allocator differs from reviewed S3 profile");
        Need(allocator_->allocate == allocate_ && allocator_->free == free_,
             "UIMG allocator callbacks differ from reviewed S3 profile");
        const auto &pool = allocator_->pool;
        Need(pool.capacity == nativeCapacity && pool.stride == atlasStride && pool.buffer == backing,
             "UIMG allocator layout differs from reviewed S3 profile");
        Need(pool.head <= nativeCapacity && pool.highWater <= nativeCapacity && pool.used <= nativeCapacity,
             "UIMG allocator metadata out of range");
        Need(Matches(host + indexStoreRva, indexStore),
             "UIMG atlas index store differs from reviewed S3 profile; no changes made");
        for (const auto &code : registryCode)
            Need(Matches(host + code.rva, code.bytes),
                 "UIMG image name code differs from reviewed S3 profile; no changes made");
        std::vector<Patch> patches;
        for (const auto &operand : operands)
            Need(Matches(host + operand.rva, operand.before),
                 "UIMG atlas pool operand differs from reviewed S3 profile; no changes made");

        // Walk the native free chain under the native mask; snapshot live atlases.
        const auto oldMask = MaskFor(nativeCapacity), newMask = MaskFor(atlasIndexLimit);
        const auto shift = std::countr_one(newMask) - std::countr_one(oldMask);
        std::array<bool, nativeCapacity> free{};
        auto cursor = pool.head;
        std::uint32_t freeCount = 0, last = nativeCapacity;
        while (cursor != nativeCapacity)
        {
            Need(cursor < nativeCapacity && !free[cursor], "Invalid UIMG free chain before metadata snapshot");
            free[cursor] = true;
            ++freeCount;
            last = cursor;
            cursor = Read<std::uint32_t>(backing + std::size_t(cursor) * atlasStride) & oldMask;
        }
        Need(freeCount == nativeCapacity - pool.used, "UIMG free chain does not match live atlas count");
        Need(pool.highWater == (freeCount ? last : nativeCapacity),
             "UIMG free chain tail does not match allocator metadata");
        for (std::size_t i = 0; i < nativeCapacity; ++i)
            if (!free[i])
                snapshots_[i] = Snapshot::Capture(backing + i * atlasStride);

        // Storage near the image: native operands are signed 32-bit displacements.
        capacity_ = atlasIndexLimit;
        storage_ = AllocateNear(host, host + backingRva, std::size_t(capacity_) * atlasStride);
        Need(storage_ != nullptr, "Could not allocate UIMG atlas pool within native displacement range");
        // Live atlases keep their index. The old sentinel index now names the first
        // new slot, so the existing FIFO continues into the added slots.
        std::memcpy(storage_, backing, std::size_t(nativeCapacity) * atlasStride);
        for (cursor = pool.head; cursor != nativeCapacity;)
        {
            auto *record = storage_ + std::size_t(cursor) * atlasStride;
            const auto word = Read<std::uint32_t>(record), next = word & oldMask;
            const std::uint32_t encoded = next | ((word & ~oldMask) << shift);
            std::memcpy(record, &encoded, 4);
            cursor = next;
        }
        for (std::uint32_t i = nativeCapacity; i < capacity_; ++i)
        {
            const std::uint32_t next = i + 1;
            std::memcpy(storage_ + std::size_t(i) * atlasStride, &next, 4);
        }
        NativeFixedArray relocated = pool;
        relocated.buffer = storage_;
        relocated.capacity = capacity_;
        relocated.highWater = capacity_ - 1;

        // Every native operand addressing the pool moves by the same distance.
        for (const auto &operand : operands)
        {
            const auto address = host + operand.rva;
            auto bytes = Unhex(operand.before);
            const auto value = Checked32(Displacement(host, operand, reinterpret_cast<std::int64_t>(storage_)));
            auto after = bytes;
            std::memcpy(after.data() + operand.offset, &value, 4);
            patches.push_back({address, std::move(bytes), std::move(after)});
        }
        // Native records that own a live atlas move to the same index.
        const auto oldBase = reinterpret_cast<std::uintptr_t>(backing),
                   oldBytes = std::size_t(nativeCapacity) * atlasStride;
        std::array<bool, nativeCapacity> held{};
        Need(ownerStride % 8 == 0 && ownerOffset % 8 == 0 && ownerOffset < ownerStride &&
                 owners.bytes % ownerStride == 0,
             "Invalid UIMG owner layout");
        for (std::size_t offset = 0; offset < owners.bytes; offset += 8)
        {
            const auto value = Read<std::uintptr_t>(owners.data + offset);
            if (value - oldBase >= oldBytes)
                continue;
            Need(offset % ownerStride == ownerOffset && (value - oldBase) % atlasStride == 0,
                 "Unreviewed native reference into UIMG atlas pool; no changes made");
            const auto index = (value - oldBase) / atlasStride;
            if (!free[index])
                held[index] = true;
            const auto moved = reinterpret_cast<std::uintptr_t>(storage_) + (value - oldBase);
            Patch patch{reinterpret_cast<std::uintptr_t>(owners.data + offset), std::vector<unsigned char>(8),
                        std::vector<unsigned char>(8)};
            std::memcpy(patch.before.data(), &value, 8);
            std::memcpy(patch.after.data(), &moved, 8);
            patches.push_back(std::move(patch));
            ++ownersMoved_;
        }
        for (std::size_t i = 0; i < nativeCapacity; ++i)
            Need(free[i] || held[i], "Live UIMG atlas has no native owner record; no changes made");
        for (const auto &region : foreign)
            for (std::size_t offset = 0; offset + 8 <= region.bytes; offset += 8)
                Need(Read<std::uintptr_t>(region.data + offset) - oldBase >= oldBytes,
                     "Unreviewed native reference into UIMG atlas pool; no changes made");
        liveAtPrepare_ = pool.used;

        // Allocator callbacks, pool metadata and the change callback commit together.
        auto words = [&](std::uintptr_t address, const void *before, const void *after, std::size_t size) {
            Patch patch{address, std::vector<unsigned char>(size), std::vector<unsigned char>(size)};
            std::memcpy(patch.before.data(), before, size);
            std::memcpy(patch.after.data(), after, size);
            patches.push_back(std::move(patch));
        };
        const AllocateFn allocate = &Allocate;
        const FreeFn release = &Free;
        const ChangeFn change = &Change;
        words(reinterpret_cast<std::uintptr_t>(&allocator_->allocate), &allocator_->allocate, &allocate,
              sizeof(allocate));
        words(reinterpret_cast<std::uintptr_t>(&allocator_->free), &allocator_->free, &release, sizeof(release));
        words(reinterpret_cast<std::uintptr_t>(&allocator_->pool), &allocator_->pool, &relocated, sizeof(relocated));
        words(reinterpret_cast<std::uintptr_t>(callbackSlot_), callbackSlot_, &change, sizeof(change));
        current_ = this;
        prepared_ = true;
        return patches;
    }
    // Publish with native asset jobs drained and pak FIFO held, after the
    // prepared patches are committed. The same serialized native callback order
    // owns all subsequent snapshots and allocations.
    void Publish()
    {
        current_ = this;
        published_ = true;
    }
    void DiscardUnpublished()
    {
        if (published_)
            return;
        for (auto &snapshot : snapshots_)
            snapshot = Snapshot{};
        if (storage_)
            VirtualFree(storage_, 0, MEM_RELEASE);
        storage_ = nullptr;
        capacity_ = 0;
        ownersMoved_ = 0;
        prepared_ = false;
    }
    bool Active() const
    {
        return published_ && *callbackSlot_ == &Change && allocator_->allocate == &Allocate &&
               allocator_->free == &Free && allocator_->pool.buffer == storage_ &&
               allocator_->pool.capacity == capacity_;
    }
    std::uint32_t Capacity() const { return capacity_; }
    std::uint32_t LiveAtPrepare() const { return liveAtPrepare_; }
    std::uint32_t OwnersMoved() const { return ownersMoved_; }
    std::uint32_t OperandCount() const { return std::uint32_t(std::size(operands)); }
    const void *Storage() const { return storage_; }
    std::uint32_t SnapshotCount() const
    {
        std::uint32_t count = 0;
        for (const auto &item : snapshots_)
            if (item.valid)
                ++count;
        return count;
    }

  private:
    friend struct AtlasMetadataLifetimeTest;
    struct Operand
    {
        std::uint32_t rva;
        const char *before;
        unsigned offset;
        bool rip;
    };
    // Every reference into [backingRva, backingRva+30*0x48) in .text except the
    // one-time binding initializer (0x2f42ce..0x2f4482), which has already run:
    // Prepare requires its initialized allocator state.
    static constexpr Operand operands[] = {
        {0x2f3b1e, "488d053b15e026", 3, true}, // change callback: index=(dest-pool)/0x48
        {0x2f54aa, "4b8b84c578500f27", 4, false},   {0x2f54be, "66473b8cc56e500f27", 5, false},
        {0x2f54d4, "4b038cc580500f27", 4, false},   {0x2f5f6d, "4a8b84c978500f27", 4, false},
        {0x2f5f87, "66463b9cc96e500f27", 5, false}, {0x2f5f92, "4a8b8cc980500f27", 4, false},
        {0x2f61ad, "66433b84c26e500f27", 5, false}, {0x2f61bc, "4b8b84c278500f27", 4, false},
        {0x2f61c8, "4b8b84c280500f27", 4, false},   {0x2f68de, "4c8db260500f27", 3, false},
        {0x2f6902, "4c8dba60500f27", 3, false},     {0x2f8194, "4c0384c870500f27", 4, false},
        {0x2f9399, "4b8b8cc278500f27", 4, false},   {0x2f93c3, "66473b8cc26e500f27", 5, false},
        {0x2f93d7, "4b0394c280500f27", 4, false},   {0x2f97c4, "490394cb70500f27", 4, false},
        {0x2f9b9d, "4f038cc370500f27", 4, false},   {0x2f9fec, "4d8dad60500f27", 3, false},
        {0x2faab8, "498dad60500f27", 3, false},
    };
    template <class T> static T Read(const void *ptr)
    {
        T value;
        std::memcpy(&value, ptr, sizeof(value));
        return value;
    }
    static void Need(bool condition, const char *why)
    {
        if (!condition)
            throw std::runtime_error(why);
    }
    static std::vector<unsigned char> Unhex(const char *s)
    {
        std::vector<unsigned char> out;
        auto digit = [](char c) {
            return unsigned(c <= '9' ? c - '0' : c - 'a' + 10);
        };
        for (std::size_t i = 0; s[i] && s[i + 1]; i += 2)
            out.push_back(static_cast<unsigned char>(digit(s[i]) * 16 + digit(s[i + 1])));
        return out;
    }
    static bool Matches(std::uintptr_t address, const char *hex)
    {
        const auto bytes = Unhex(hex);
        return !std::memcmp(reinterpret_cast<const void *>(address), bytes.data(), bytes.size());
    }
    static std::int32_t Checked32(std::int64_t value)
    {
        Need(value >= INT32_MIN && value <= INT32_MAX,
             "Relocated UIMG atlas pool does not fit native signed32 operand");
        return static_cast<std::int32_t>(value);
    }
    // Native fixed-array mask: one bit above the bits needed for capacity-1.
    static constexpr std::uint32_t MaskFor(std::uint32_t capacity)
    {
        return (1u << (std::bit_width(capacity - 1) + 1)) - 1;
    }
    // New displacement of one reviewed operand for a pool placed at storage.
    static std::int64_t Displacement(std::uintptr_t host, const Operand &operand, std::int64_t storage)
    {
        const auto bytes = Unhex(operand.before);
        const auto disp = Read<std::int32_t>(bytes.data() + operand.offset);
        const auto end = static_cast<std::int64_t>(host + operand.rva + bytes.size());
        const std::int64_t target = operand.rip ? end + disp : static_cast<std::int64_t>(host) + disp;
        const auto field = target - static_cast<std::int64_t>(host + backingRva);
        Need(field >= 0 && field < std::int64_t(atlasStride), "UIMG atlas operand does not address an atlas field");
        return operand.rip ? storage + field - end : storage + field - static_cast<std::int64_t>(host);
    }
    static bool Fits(std::uintptr_t host, std::uintptr_t storage)
    {
        for (const auto &operand : operands)
        {
            const auto value = Displacement(host, operand, static_cast<std::int64_t>(storage));
            if (value < INT32_MIN || value > INT32_MAX)
                return false;
        }
        return true;
    }
    // Search outward from the native pool for storage every operand can reach.
    static unsigned char *AllocateNear(std::uintptr_t host, std::uintptr_t center, std::size_t bytes)
    {
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        const std::uintptr_t gran = info.dwAllocationGranularity, start = center & ~(gran - 1);
        for (std::uintptr_t delta = gran; delta <= std::uintptr_t(INT32_MAX); delta += gran)
            for (int sign : {1, -1})
            {
                if (sign < 0 && delta > start - gran)
                    continue;
                const auto candidate = sign > 0 ? start + delta : start - delta;
                if (!Fits(host, candidate))
                    continue;
                if (auto *raw = VirtualAlloc(reinterpret_cast<void *>(candidate), bytes, MEM_RESERVE | MEM_COMMIT,
                                             PAGE_READWRITE))
                    return static_cast<unsigned char *>(raw);
            }
        return nullptr;
    }
    struct Snapshot
    {
        std::array<unsigned char, atlasStride> header{};
        std::vector<std::uint64_t> imageHashes;
        std::uint64_t order = 0; // the later of 2 atlases was applied last
        bool valid = false;
        static Snapshot Capture(const void *source)
        {
            Snapshot result;
            std::memcpy(result.header.data(), source, atlasStride);
            const auto count = Read<std::uint16_t>(result.header.data() + 0x0c);
            const auto *hashes = Read<const std::uint64_t *>(result.header.data() + 0x28);
            Need(!count || hashes, "Live UIMG header has no image hash metadata");
            // The serialized eight-byte records can be only four-byte aligned.
            if (count)
            {
                result.imageHashes.resize(count);
                std::memcpy(result.imageHashes.data(), hashes, std::size_t(count) * 8);
            }
            result.valid = true;
            return result;
        }
        const void *Header()
        {
            const auto *hashes = imageHashes.empty() ? nullptr : imageHashes.data();
            std::memcpy(header.data() + 0x28, &hashes, sizeof(hashes));
            return header.data();
        }
    };
    struct ImageRecord
    {
        std::uint32_t hash;
        std::uint16_t image;
        std::uint8_t atlas, flags;
    };
    static_assert(sizeof(ImageRecord) == 8);
    // The record of a registered name, or null.
    ImageRecord *Find(std::uint32_t hash) const
    {
        const auto &names = *reinterpret_cast<const NativeHash *>(host_ + registryRva);
        if (!names.buckets || !names.items)
            return nullptr;
        for (std::uint32_t i = 0; i <= names.bucketMask; ++i)
        {
            const auto item = names.buckets[(hash + i) & names.bucketMask];
            if (item == -1)
                return nullptr;
            auto *record = reinterpret_cast<ImageRecord *>(names.items) + item;
            if (item >= 0 && record->hash == hash)
                return record;
        }
        return nullptr;
    }
    // The names to remove before an atlas changes: those it owns, and those the
    // incoming atlas takes from others, so that each is registered once.
    std::vector<std::uint64_t> Removable(std::size_t slot, const Snapshot &previous, const Snapshot &next) const
    {
        const auto byName = [](std::uint64_t a, std::uint64_t b) { return std::uint32_t(a) < std::uint32_t(b); };
        const auto sameName = [](std::uint64_t a, std::uint64_t b) { return std::uint32_t(a) == std::uint32_t(b); };
        const auto sorted = [&](std::vector<std::uint64_t> names, auto keep) {
            std::erase_if(names, [&](std::uint64_t name) {
                const auto *record = Find(std::uint32_t(name));
                return !record || !keep(*record);
            });
            std::sort(names.begin(), names.end(), byName);
            names.erase(std::unique(names.begin(), names.end(), sameName), names.end());
            return names;
        };
        const auto taken = sorted(next.imageHashes, [](const ImageRecord &) { return true; });
        const auto owned = sorted(previous.imageHashes, [&](const ImageRecord &r) { return r.atlas == slot; });
        std::vector<std::uint64_t> released, result;
        std::set_difference(owned.begin(), owned.end(), taken.begin(), taken.end(), std::back_inserter(released),
                            byName);
        // The last other atlas that holds a released name gets it back.
        struct Heir
        {
            std::uint64_t order = 0;
            ImageRecord record{};
        };
        std::vector<Heir> heirs(released.size());
        for (std::size_t other = 0; other < snapshots_.size(); ++other)
        {
            const auto &snapshot = snapshots_[other];
            if (other == slot || !snapshot.valid)
                continue;
            for (std::size_t image = 0; image < snapshot.imageHashes.size(); ++image)
            {
                const auto name = snapshot.imageHashes[image];
                const auto at = std::lower_bound(released.begin(), released.end(), name, byName);
                if (at == released.end() || !sameName(*at, name))
                    continue;
                auto &heir = heirs[std::size_t(at - released.begin())];
                if (heir.order <= snapshot.order)
                    heir = {snapshot.order,
                            {std::uint32_t(name), std::uint16_t(image), std::uint8_t(other), std::uint8_t(name >> 32)}};
            }
        }
        result = taken;
        for (std::size_t i = 0; i < released.size(); ++i)
            if (heirs[i].order)
                // 1 aligned write: a reader sees the old or the new image.
                InterlockedExchange64(reinterpret_cast<volatile LONG64 *>(Find(std::uint32_t(released[i]))),
                                      std::bit_cast<LONG64>(heirs[i].record));
            else
                result.push_back(released[i]);
        return result;
    }
    inline static AtlasMetadataLifetime *current_ = nullptr;
    ChangeFn *callbackSlot_ = nullptr;
    ChangeFn original_ = nullptr;
    AllocateFn allocate_ = nullptr;
    FreeFn free_ = nullptr;
    ErrorFn error_ = nullptr;
    Allocator *allocator_ = nullptr;
    unsigned char *storage_ = nullptr;
    std::uint32_t capacity_ = 0, liveAtPrepare_ = 0, ownersMoved_ = 0;
    std::uintptr_t host_ = 0, caller_ = 0;
    std::uint64_t changes_ = 0;
    std::array<Snapshot, atlasIndexLimit> snapshots_{};
    bool prepared_ = false, published_ = false;
    // The pool must still be the relocated one: patched operands index storage_.
    bool PoolIntact() const
    {
        return allocator_->pool.buffer == storage_ && allocator_->pool.capacity == capacity_ &&
               allocator_->pool.stride == atlasStride;
    }
    bool Contains(const void *pointer) const
    {
        const auto address = reinterpret_cast<std::uintptr_t>(pointer),
                   base = reinterpret_cast<std::uintptr_t>(storage_);
        return address - base < std::size_t(capacity_) * atlasStride && (address - base) % atlasStride == 0;
    }
    void Apply(void *destination, const void *newHeader, const void *oldHeader)
    {
        Need(PoolIntact(), "UIMG atlas pool was reset after relocation");
        if (!Contains(destination))
        {
            char why[320];
            std::snprintf(
                why, sizeof(why),
                "UIMG change destination is outside the atlas pool: destination=%p new=%p old=%p "
                "pool=[%p,%p) stride=0x%x caller=r5apex+0x%llx",
                destination, newHeader, oldHeader, storage_, storage_ + std::size_t(capacity_) * atlasStride,
                atlasStride, static_cast<unsigned long long>(caller_ - host_));
            throw std::runtime_error(why);
        }
        const auto slot =
            (reinterpret_cast<std::uintptr_t>(destination) - reinterpret_cast<std::uintptr_t>(storage_)) / atlasStride;
        auto &previous = snapshots_[slot];
        // Capture before the native call. Allocation failures cannot leave the
        // registry half-mutated; incoming payload is still live at this point.
        Snapshot next;
        if (newHeader)
        {
            next = Snapshot::Capture(newHeader);
            next.order = ++changes_;
        }
        if (oldHeader)
            Need(previous.valid, "UIMG replacement has no owned old image metadata");
        // Never read oldHeader, which may contain a dangling +0x28 payload pointer.
        // The callback reads only the count and the names of an old header.
        Snapshot removed;
        removed.imageHashes = Removable(slot, oldHeader ? previous : Snapshot{}, next);
        const auto count = static_cast<std::uint16_t>(removed.imageHashes.size());
        Need(count == removed.imageHashes.size(), "Too many UIMG image names to replace at once");
        std::memcpy(removed.header.data() + 0x0c, &count, sizeof(count));
        original_(destination, newHeader, count ? removed.Header() : nullptr);
        previous = std::move(next);
    }
    static void Change(void *destination, const void *newHeader, const void *oldHeader)
    {
        auto &self = *current_;
        self.caller_ = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
        try
        {
            self.Apply(destination, newHeader, oldHeader);
        }
        catch (const std::exception &e)
        {
            self.error_(5, "UIMG metadata lifetime: %s", e.what());
        }
    }
    static void *Allocate(void *owner, std::size_t size, std::size_t alignment)
    {
        auto &self = *current_;
        if (owner != self.allocator_ || size != atlasStride || !self.PoolIntact())
        {
            self.error_(5, "UIMG atlas allocator received an incompatible request or its pool was reset");
            return nullptr;
        }
        // Native pop returns 0xffffffff when empty and the allocator would mask it
        // into a slot past the pool. Report the real limit instead.
        if (self.allocator_->pool.head == self.allocator_->pool.capacity)
        {
            self.error_(5, "Tried to load more than %u UI image atlases at once; the native atlas index is 1 byte",
                        self.capacity_);
            return nullptr;
        }
        return self.allocate_(owner, size, alignment);
    }
    static void Free(void *owner, void *pointer)
    {
        auto &self = *current_;
        if (!pointer)
            return;
        if (owner == self.allocator_ && self.PoolIntact() && self.Contains(pointer))
        {
            self.free_(owner, pointer);
            return;
        }
        self.error_(5, "UIMG atlas allocator received a pointer outside its pool: %p", pointer);
    }
};
} // namespace resource::assettracker
