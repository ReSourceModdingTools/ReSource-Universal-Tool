#include "foundation/demand_image.hpp"
#include "foundation/core.hpp"
#include "foundation/load_trace.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#pragma comment(lib, "synchronization.lib")
namespace rsr
{
namespace
{
constexpr auto part = DemandImage::part;
enum State : std::uint8_t
{
    unread,
    filling,
    ready,
};
}
struct DemandImage::Impl
{
    std::size_t size = 0;
    std::vector<DemandPiece> pieces;
    std::shared_ptr<const void> owner;
    HANDLE section = nullptr;
    // The same memory twice: a part is filled through one and becomes readable in the other when it is complete, so that
    // no thread sees a half filled one.
    std::uint8_t *fill = nullptr, *read = nullptr;
    std::unique_ptr<std::atomic<State>[]> states;
    std::atomic_size_t filled{0};
    Impl *next = nullptr;

    ~Impl()
    {
        if (read)
            UnmapViewOfFile(read);
        if (fill)
            UnmapViewOfFile(fill);
        if (section)
            CloseHandle(section);
    }
    void copy(std::size_t at, std::uint8_t *to, std::size_t left) const
    {
        for (auto piece = std::ranges::upper_bound(pieces, at, {}, &DemandPiece::at) - 1; left; ++piece)
        {
            const auto inside = at - piece->at, count = std::min(piece->count - inside, left);
            std::memcpy(to, piece->from + inside, count);
            at += count, to += count, left -= count;
        }
    }
    // Runs inside an exception handler, maybe in the middle of an allocation: no heap, no locks of the program.
    bool make_ready(std::size_t index)
    {
        auto &state = states[index];
        for (auto seen = state.load(std::memory_order_acquire); seen != ready; seen = state.load(std::memory_order_acquire))
        {
            if (seen == filling)
            {
                WaitOnAddress(&state, &seen, sizeof seen, INFINITE);
                continue;
            }
            if (!state.compare_exchange_strong(seen, filling))
                continue;
            const auto begin = index * part, end = std::min(size, begin + part);
            copy(begin, fill + begin, end - begin);
            DWORD before = 0;
            const bool opened = VirtualProtect(read + begin, end - begin, PAGE_READONLY, &before) != FALSE;
            filled.fetch_add(opened ? end - begin : 0, std::memory_order_relaxed);
            state.store(opened ? ready : unread, std::memory_order_release);
            WakeByAddressAll(&state);
            if (!opened)
                return false;
        }
        return true;
    }
};
namespace
{
// Found by every thread that reads a new part, so it is a list that needs no memory of its own.
SRWLOCK images_lock = SRWLOCK_INIT;
}
struct DemandImages
{
    static inline void *first = nullptr;
};
template <class Impl> static Impl *find_image(const void *address)
{
    AcquireSRWLockShared(&images_lock);
    auto *image = static_cast<Impl *>(DemandImages::first);
    const auto at = static_cast<const std::uint8_t *>(address);
    while (image && !(at >= image->read && at < image->read + image->size))
        image = image->next;
    ReleaseSRWLockShared(&images_lock);
    return image; // whoever reads it keeps it
}
DemandImage::DemandImage(std::size_t size, std::vector<DemandPiece> pieces, std::shared_ptr<const void> owner)
    : impl(std::make_unique<Impl>())
{
    std::size_t end = 0;
    for (const auto &piece : pieces)
    {
        if (piece.at != end || !piece.count || piece.count > size - end)
            throw Error("The parts of a package image do not join");
        end += piece.count;
    }
    if (!size || end != size)
        throw Error("The parts of a package image do not fill it");
    impl->size = size;
    // A piece of another such image is taken from what that one is made of.
    for (const auto &piece : pieces)
    {
        const auto *const made = find_image<Impl>(piece.from);
        if (!made)
        {
            impl->pieces.push_back(piece);
            continue;
        }
        auto inside = std::size_t(piece.from - made->read);
        auto from = std::ranges::upper_bound(made->pieces, inside, {}, &DemandPiece::at) - 1;
        for (std::size_t done = 0; done < piece.count; ++from)
        {
            const auto skip = inside - from->at, count = std::min(from->count - skip, piece.count - done);
            impl->pieces.push_back({piece.at + done, from->from + skip, count});
            done += count, inside += count;
        }
    }
    impl->owner = std::move(owner);
    impl->states = std::make_unique<std::atomic<State>[]>((size + part - 1) / part);
    impl->section = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, DWORD(std::uint64_t(size) >> 32),
                                       DWORD(size), nullptr);
    if (impl->section)
    {
        impl->fill = static_cast<std::uint8_t *>(MapViewOfFile(impl->section, FILE_MAP_WRITE, 0, 0, size));
        impl->read = static_cast<std::uint8_t *>(MapViewOfFile(impl->section, FILE_MAP_READ, 0, 0, size));
    }
    DWORD before = 0;
    if (!impl->fill || !impl->read || !VirtualProtect(impl->read, size, PAGE_NOACCESS, &before))
        throw Error("No memory for a package image of " + std::to_string(size) + " bytes, system error " +
                    std::to_string(GetLastError()));
    static const bool handles = AddVectoredExceptionHandler(1, [](EXCEPTION_POINTERS *info) -> LONG {
        const auto &what = *info->ExceptionRecord;
        if (what.ExceptionCode != EXCEPTION_ACCESS_VIOLATION || what.NumberParameters < 2 || what.ExceptionInformation[0])
            return EXCEPTION_CONTINUE_SEARCH; // only reading fills
        const auto address = reinterpret_cast<const std::uint8_t *>(what.ExceptionInformation[1]);
        auto *const image = find_image<Impl>(address);
        return image && image->make_ready(std::size_t(address - image->read) / part) ? EXCEPTION_CONTINUE_EXECUTION
                                                                                     : EXCEPTION_CONTINUE_SEARCH;
    }) != nullptr;
    if (!handles)
        throw Error("The system does not take the reader of package images");
    AcquireSRWLockExclusive(&images_lock);
    impl->next = static_cast<Impl *>(std::exchange(DemandImages::first, impl.get()));
    ReleaseSRWLockExclusive(&images_lock);
}
DemandImage::~DemandImage()
{
    AcquireSRWLockExclusive(&images_lock);
    if (DemandImages::first == impl.get())
        DemandImages::first = impl->next;
    else
        for (auto *at = static_cast<Impl *>(DemandImages::first); at; at = at->next)
            if (at->next == impl.get())
            {
                at->next = impl->next;
                break;
            }
    ReleaseSRWLockExclusive(&images_lock);
    load_trace("image: " + std::to_string(filled_bytes()) + " of " + std::to_string(impl->size) + " bytes made");
}
ImageReader::ImageReader(std::span<const std::uint8_t> whole)
    : image(whole), parts(whole.empty() ? nullptr : find_image<DemandImage::Impl>(whole.data()))
{
}
void ImageReader::copy(std::size_t at, void *to, std::size_t count) const
{
    if (at > image.size() || count > image.size() - at)
        throw Error("A reading behind the end of a package image");
    if (const auto *made = static_cast<const DemandImage::Impl *>(parts))
        made->copy(std::size_t(image.data() - made->read) + at, static_cast<std::uint8_t *>(to), count);
    else
        std::memcpy(to, image.data() + at, count);
}
std::span<const std::uint8_t> DemandImage::span() const
{
    return {impl->read, impl->size};
}
std::size_t DemandImage::filled_bytes() const
{
    return impl->filled.load(std::memory_order_relaxed);
}
bool DemandImage::holds(const void *address)
{
    return find_image<Impl>(address) != nullptr;
}
}
