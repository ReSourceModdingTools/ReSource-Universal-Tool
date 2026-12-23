#pragma once
#include "tracker_storage.hpp"
#include <cstring>
#include <stdexcept>

namespace resource::assettracker
{
// Hash-pinned S3 native material allocator.
// Keep its original live records where they are: renderer and pak objects
// already hold pointers to them. Only allocations after that pool fills use
// the additional storage. Both pools keep the native allocator's layout.
class MaterialAllocatorExtension
{
  public:
    static constexpr std::uintptr_t allocatorRva = 0x27181348;
    static constexpr std::uintptr_t backingRva = 0x235c7990;
    static constexpr std::uintptr_t allocateRva = 0x43c220, freeRva = 0x43c270, errorRva = 0x1eaf50;
    // The separate material registry uses native 16-bit IDs. Match its full
    // capacity rather than the larger general-purpose asset tracker capacity.
    // 0xfffe and 0xffff are reserved by the material-variant index cache.
    static constexpr std::uint32_t nativeCapacity = 32000, totalMaterialCapacity = 65534, materialStride = 0x130;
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

    void Prepare(std::uintptr_t host, std::uint32_t totalCapacity = totalMaterialCapacity)
    {
        auto need = [](bool ok, const char *why) {
            if (!ok)
                throw std::runtime_error(why);
        };
        need(!storage_ && !published_, "Material allocator expansion already prepared");
        original_ = reinterpret_cast<Allocator *>(host + allocatorRva);
        allocate_ = reinterpret_cast<AllocateFn>(host + allocateRva);
        free_ = reinterpret_cast<FreeFn>(host + freeRva);
        error_ = reinterpret_cast<ErrorFn>(host + errorRva);
        need(original_->allocate == allocate_ && original_->free == free_,
             "Material allocator callbacks differ from reviewed S3 profile");
        const auto &p = original_->pool;
        need(p.capacity == nativeCapacity && p.stride == materialStride &&
                 p.buffer == reinterpret_cast<void *>(host + backingRva),
             "Material allocator backing differs from reviewed S3 profile");
        need(p.head <= nativeCapacity && p.highWater <= nativeCapacity && p.used <= nativeCapacity,
             "Material allocator metadata out of range");
        need(totalCapacity > nativeCapacity && totalCapacity <= totalMaterialCapacity,
             "Material allocator expansion capacity out of range");
        const auto count = totalCapacity - nativeCapacity;
        storage_ = VirtualAlloc(nullptr, std::size_t(count) * materialStride, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        need(storage_ != nullptr, "Could not allocate expanded material storage");
        overflow_ = {allocate_, free_, {0, count - 1, materialStride, count, storage_, 0, 0}};
        for (std::uint32_t i = 0; i < count; ++i)
        {
            const auto next = i + 1;
            std::memcpy(static_cast<unsigned char *>(storage_) + std::size_t(i) * materialStride, &next, 4);
        }
    }
    // Caller holds the same native pak FIFO used for asset allocation/free and
    // has drained asset jobs. Prepare performs every fallible allocation/check.
    void Publish()
    {
        current_ = this;
        original_->allocate = &Allocate;
        original_->free = &Free;
        published_ = true;
    }
    void DiscardUnpublished()
    {
        if (!published_ && storage_)
        {
            VirtualFree(storage_, 0, MEM_RELEASE);
            storage_ = nullptr;
        }
    }
    bool Active() const { return published_ && original_->allocate == &Allocate && original_->free == &Free; }
    std::uint32_t Capacity() const { return nativeCapacity + overflow_.pool.capacity; }
    std::uint32_t OriginalUsed() const { return original_ ? original_->pool.used : 0; }
    std::uint32_t OverflowUsed() const { return overflow_.pool.used; }
    void *OriginalData() const { return original_->pool.buffer; }
    void *OverflowData() const { return storage_; }

  private:
    friend struct MaterialAllocatorBoundaryTest;
    inline static MaterialAllocatorExtension *current_ = nullptr;
    Allocator *original_ = nullptr;
    Allocator overflow_{};
    AllocateFn allocate_ = nullptr;
    FreeFn free_ = nullptr;
    ErrorFn error_ = nullptr;
    void *storage_ = nullptr;
    bool published_ = false;
    static bool Contains(const NativeFixedArray &pool, const void *pointer)
    {
        const auto address = reinterpret_cast<std::uintptr_t>(pointer),
                   base = reinterpret_cast<std::uintptr_t>(pool.buffer);
        return address >= base && address - base < std::size_t(pool.capacity) * pool.stride &&
               (address - base) % pool.stride == 0;
    }
    static void *Allocate(void *owner, std::size_t size, std::size_t alignment)
    {
        auto &self = *current_;
        if (owner != self.original_ || size != materialStride || alignment > 16)
        {
            self.error_(5, "Material allocator received an incompatible allocation request");
            return nullptr;
        }
        if (self.original_->pool.head != self.original_->pool.capacity)
            return self.allocate_(self.original_, size, alignment);
        if (self.overflow_.pool.head != self.overflow_.pool.capacity)
            return self.allocate_(&self.overflow_, size, alignment);
        // The unwrapped native allocator masks FindSlot's -1 and returns a pointer
        // outside its backing allocation. Never allow that operation on either pool.
        self.error_(5, "Tried to allocate more than %u material assets", self.Capacity());
        return nullptr;
    }
    static void Free(void *owner, void *pointer)
    {
        auto &self = *current_;
        if (!pointer)
            return;
        if (owner == self.original_ && Contains(self.original_->pool, pointer))
        {
            self.free_(self.original_, pointer);
            return;
        }
        if (owner == self.original_ && Contains(self.overflow_.pool, pointer))
        {
            self.free_(&self.overflow_, pointer);
            return;
        }
        self.error_(5, "Material allocator received a pointer outside its owned pools");
    }
};
} // namespace resource::assettracker
