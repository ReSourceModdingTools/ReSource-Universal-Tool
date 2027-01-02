// Optional allocation attribution, see foundation/alloc_trace.hpp. Development builds replace the global operator
// new/delete with malloc/free forwarders (identical behaviour to the CRT defaults); only when RUT_ALLOC_TRACE is set do
// they record each live block against its call stack. The tracker's own tables live on a private Win32 heap, so they
// never recurse into operator new and are reported separately from the program's memory.
#include "foundation/part_version.hpp"
#include "foundation/alloc_trace.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <dbghelp.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <new>
#include <string>
#include <unordered_map>
#include <vector>

RUT_ASIDE_FROM_PARTS(alloc_trace);

#ifndef RUT_RELEASE
#pragma comment(lib, "dbghelp.lib")
#pragma comment(lib, "d3d11.lib")

namespace
{
HANDLE trace_heap()
{
    static const HANDLE heap = HeapCreate(0, 0, 0);
    return heap;
}
template <class T> struct PrivateAlloc
{
    using value_type = T;
    PrivateAlloc() = default;
    template <class U> PrivateAlloc(const PrivateAlloc<U> &) noexcept {}
    T *allocate(std::size_t n)
    {
        if (void *p = HeapAlloc(trace_heap(), 0, n * sizeof(T)))
            return static_cast<T *>(p);
        throw std::bad_alloc();
    }
    void deallocate(T *p, std::size_t) noexcept { HeapFree(trace_heap(), 0, p); }
    template <class U> bool operator==(const PrivateAlloc<U> &) const noexcept { return true; }
};

std::atomic<int> trace_state{-1};
bool tracing()
{
    int s = trace_state.load(std::memory_order_relaxed);
    if (s < 0)
    {
        wchar_t probe[2];
        s = GetEnvironmentVariableW(L"RUT_ALLOC_TRACE", probe, 2) ? 1 : 0;
        trace_state.store(s, std::memory_order_relaxed);
    }
    return s == 1;
}
thread_local bool inside = false; // the tracker's own work (and report temporaries) is never recorded

constexpr USHORT stack_depth = 32;
struct Stack
{
    void *frames[stack_depth]{};
    USHORT depth{};
    bool gpu{};
    std::atomic<long long> bytes{0}, count{0};
};
struct Live
{
    std::size_t size;
    Stack *stack;
};
struct Shard
{
    SRWLOCK lock = SRWLOCK_INIT;
    std::unordered_map<void *, Live, std::hash<void *>, std::equal_to<void *>, PrivateAlloc<std::pair<void *const, Live>>>
        live;
};
struct State
{
    SRWLOCK stacks_lock = SRWLOCK_INIT;
    std::unordered_map<std::uint64_t, Stack *, std::hash<std::uint64_t>, std::equal_to<std::uint64_t>,
                       PrivateAlloc<std::pair<const std::uint64_t, Stack *>>>
        stacks;
    Shard shards[256];
    std::atomic<unsigned> reports{0};
};
State &state()
{
    // Constructed on first use (operator new can run before this file's static initialisers) and never destroyed.
    static State *s = new (HeapAlloc(trace_heap(), HEAP_ZERO_MEMORY, sizeof(State))) State();
    return *s;
}
Shard &shard_of(void *p)
{
    return state().shards[(reinterpret_cast<std::uintptr_t>(p) >> 4) * 0x9E3779B97F4A7C15ull >> 56];
}
Stack *intern(void *const *frames, USHORT depth, bool gpu)
{
    std::uint64_t hash = gpu ? 0x51ED270B27u : 0xCBF29CE484222325ull;
    for (USHORT i = 0; i < depth; ++i)
        hash = (hash ^ reinterpret_cast<std::uintptr_t>(frames[i])) * 0x100000001B3ull;
    auto &s = state();
    AcquireSRWLockShared(&s.stacks_lock);
    auto found = s.stacks.find(hash);
    Stack *stack = found == s.stacks.end() ? nullptr : found->second;
    ReleaseSRWLockShared(&s.stacks_lock);
    if (stack)
        return stack;
    AcquireSRWLockExclusive(&s.stacks_lock);
    auto &slot = s.stacks[hash];
    if (!slot)
    {
        slot = new (HeapAlloc(trace_heap(), HEAP_ZERO_MEMORY, sizeof(Stack))) Stack();
        std::copy(frames, frames + depth, slot->frames);
        slot->depth = depth;
        slot->gpu = gpu;
    }
    stack = slot;
    ReleaseSRWLockExclusive(&s.stacks_lock);
    return stack;
}
Stack *capture(ULONG skip, bool gpu)
{
    void *frames[stack_depth];
    const auto depth = RtlCaptureStackBackTrace(skip + 1, stack_depth, frames, nullptr);
    return intern(frames, depth, gpu);
}
void record(void *p, std::size_t size)
{
    if (!p || !tracing() || inside)
        return;
    inside = true;
    auto *stack = capture(2, false);
    stack->bytes += static_cast<long long>(size);
    ++stack->count;
    auto &shard = shard_of(p);
    AcquireSRWLockExclusive(&shard.lock);
    shard.live[p] = {size, stack};
    ReleaseSRWLockExclusive(&shard.lock);
    inside = false;
}
void release(void *p)
{
    if (!p || !tracing() || inside)
        return;
    inside = true;
    auto &shard = shard_of(p);
    AcquireSRWLockExclusive(&shard.lock);
    if (auto found = shard.live.find(p); found != shard.live.end())
    {
        found->second.stack->bytes -= static_cast<long long>(found->second.size);
        --found->second.stack->count;
        shard.live.erase(found);
    }
    ReleaseSRWLockExclusive(&shard.lock);
    inside = false;
}
void *allocate(std::size_t size)
{
    for (;;)
    {
        if (void *p = std::malloc(size ? size : 1))
            return p;
        auto handler = std::get_new_handler();
        if (!handler)
            throw std::bad_alloc();
        handler();
    }
}
void *allocate_aligned(std::size_t size, std::align_val_t alignment)
{
    for (;;)
    {
        if (void *p = _aligned_malloc(size ? size : 1, static_cast<std::size_t>(alignment)))
            return p;
        auto handler = std::get_new_handler();
        if (!handler)
            throw std::bad_alloc();
        handler();
    }
}

// ---- D3D11 resources: tagged with a private-data object whose final release marks the resource destroyed.
constexpr GUID tag_guid = {0x6c1f3a52, 0x8d0e, 0x4b7a, {0x9e, 0x21, 0x5a, 0x77, 0x3c, 0x40, 0xd1, 0x8b}};
struct Tag final : IUnknown
{
    std::atomic<ULONG> references{1};
    Stack *stack{};
    long long bytes{};
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override
    {
        if (!out)
            return E_POINTER;
        *out = id == __uuidof(IUnknown) ? static_cast<IUnknown *>(this) : nullptr;
        if (!*out)
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const auto left = --references;
        if (!left)
        {
            stack->bytes -= bytes;
            --stack->count;
            this->~Tag();
            HeapFree(trace_heap(), 0, this);
        }
        return left;
    }
};
std::uint64_t format_bits(DXGI_FORMAT f, bool &block)
{
    // Bits per texel, or bytes per 4x4 block for block-compressed formats (DXGI format definitions).
    const auto v = static_cast<unsigned>(f);
    block = (v >= 70 && v <= 84) || (v >= 94 && v <= 99);
    if (block)
        return (v >= 70 && v <= 72) || (v >= 79 && v <= 81) ? 8 : 16;
    if (v >= 1 && v <= 4)
        return 128;
    if (v >= 5 && v <= 8)
        return 96;
    if (v >= 9 && v <= 22)
        return 64;
    if ((v >= 48 && v <= 59) || v == 85 || v == 86 || v == 115)
        return 16;
    if (v >= 60 && v <= 65)
        return 8;
    if (v == 66)
        return 1;
    return 32;
}
std::uint64_t texture_bytes(DXGI_FORMAT format, UINT width, UINT height, UINT depth, UINT mips, UINT layers)
{
    bool block = false;
    const auto bits = format_bits(format, block);
    if (!mips)
        for (UINT largest = std::max({width, height, depth}); largest; largest >>= 1)
            ++mips;
    std::uint64_t total = 0;
    for (UINT level = 0; level < mips; ++level)
    {
        const std::uint64_t w = std::max(1u, width >> level), h = std::max(1u, height >> level),
                            d = std::max(1u, depth >> level);
        total += block ? ((w + 3) / 4) * ((h + 3) / 4) * d * bits : (w * h * d * bits + 7) / 8;
    }
    return total * std::max(1u, layers);
}
void tag(ID3D11DeviceChild *resource, std::uint64_t bytes)
{
    if (!resource || !tracing() || inside)
        return;
    inside = true;
    auto *t = new (HeapAlloc(trace_heap(), HEAP_ZERO_MEMORY, sizeof(Tag))) Tag();
    t->stack = capture(2, true);
    t->bytes = static_cast<long long>(bytes);
    t->stack->bytes += t->bytes;
    ++t->stack->count;
    if (FAILED(resource->SetPrivateDataInterface(tag_guid, t)))
    {
        t->stack->bytes -= t->bytes;
        --t->stack->count;
    }
    t->Release(); // the resource holds the only reference now
    inside = false;
}
using CreateBufferFn = HRESULT(STDMETHODCALLTYPE *)(ID3D11Device *, const D3D11_BUFFER_DESC *,
                                                     const D3D11_SUBRESOURCE_DATA *, ID3D11Buffer **);
using CreateTexture1DFn = HRESULT(STDMETHODCALLTYPE *)(ID3D11Device *, const D3D11_TEXTURE1D_DESC *,
                                                        const D3D11_SUBRESOURCE_DATA *, ID3D11Texture1D **);
using CreateTexture2DFn = HRESULT(STDMETHODCALLTYPE *)(ID3D11Device *, const D3D11_TEXTURE2D_DESC *,
                                                        const D3D11_SUBRESOURCE_DATA *, ID3D11Texture2D **);
using CreateTexture3DFn = HRESULT(STDMETHODCALLTYPE *)(ID3D11Device *, const D3D11_TEXTURE3D_DESC *,
                                                        const D3D11_SUBRESOURCE_DATA *, ID3D11Texture3D **);
CreateBufferFn original_buffer{};
CreateTexture1DFn original_texture1d{};
CreateTexture2DFn original_texture2d{};
CreateTexture3DFn original_texture3d{};
HRESULT STDMETHODCALLTYPE hooked_buffer(ID3D11Device *device, const D3D11_BUFFER_DESC *desc,
                                        const D3D11_SUBRESOURCE_DATA *data, ID3D11Buffer **out)
{
    const auto hr = original_buffer(device, desc, data, out);
    if (SUCCEEDED(hr) && out && *out && desc)
        tag(*out, desc->ByteWidth);
    return hr;
}
HRESULT STDMETHODCALLTYPE hooked_texture1d(ID3D11Device *device, const D3D11_TEXTURE1D_DESC *desc,
                                           const D3D11_SUBRESOURCE_DATA *data, ID3D11Texture1D **out)
{
    const auto hr = original_texture1d(device, desc, data, out);
    if (SUCCEEDED(hr) && out && *out && desc)
        tag(*out, texture_bytes(desc->Format, desc->Width, 1, 1, desc->MipLevels, desc->ArraySize));
    return hr;
}
HRESULT STDMETHODCALLTYPE hooked_texture2d(ID3D11Device *device, const D3D11_TEXTURE2D_DESC *desc,
                                           const D3D11_SUBRESOURCE_DATA *data, ID3D11Texture2D **out)
{
    const auto hr = original_texture2d(device, desc, data, out);
    if (SUCCEEDED(hr) && out && *out && desc)
        tag(*out, texture_bytes(desc->Format, desc->Width, desc->Height, 1, desc->MipLevels, desc->ArraySize) *
                      std::max(1u, desc->SampleDesc.Count));
    return hr;
}
HRESULT STDMETHODCALLTYPE hooked_texture3d(ID3D11Device *device, const D3D11_TEXTURE3D_DESC *desc,
                                           const D3D11_SUBRESOURCE_DATA *data, ID3D11Texture3D **out)
{
    const auto hr = original_texture3d(device, desc, data, out);
    if (SUCCEEDED(hr) && out && *out && desc)
        tag(*out, texture_bytes(desc->Format, desc->Width, desc->Height, desc->Depth, desc->MipLevels, 1));
    return hr;
}
template <class F> void patch(void **table, std::size_t slot, F hook, F &original)
{
    DWORD old = 0;
    if (!VirtualProtect(&table[slot], sizeof(void *), PAGE_READWRITE, &old))
        return;
    original = reinterpret_cast<F>(table[slot]);
    table[slot] = reinterpret_cast<void *>(hook);
    VirtualProtect(&table[slot], sizeof(void *), old, &old);
}
std::string sanitize(std::string_view text)
{
    std::string out;
    for (char c : text)
        out += (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_') ? c : '_';
    return out;
}
} // namespace

void *operator new(std::size_t size)
{
    void *p = allocate(size);
    record(p, size);
    return p;
}
void *operator new[](std::size_t size)
{
    void *p = allocate(size);
    record(p, size);
    return p;
}
void *operator new(std::size_t size, const std::nothrow_t &) noexcept
{
    try
    {
        return operator new(size);
    }
    catch (...)
    {
        return nullptr;
    }
}
void *operator new[](std::size_t size, const std::nothrow_t &) noexcept
{
    try
    {
        return operator new[](size);
    }
    catch (...)
    {
        return nullptr;
    }
}
void *operator new(std::size_t size, std::align_val_t alignment)
{
    void *p = allocate_aligned(size, alignment);
    record(p, size);
    return p;
}
void *operator new[](std::size_t size, std::align_val_t alignment)
{
    void *p = allocate_aligned(size, alignment);
    record(p, size);
    return p;
}
void *operator new(std::size_t size, std::align_val_t alignment, const std::nothrow_t &) noexcept
{
    try
    {
        return operator new(size, alignment);
    }
    catch (...)
    {
        return nullptr;
    }
}
void *operator new[](std::size_t size, std::align_val_t alignment, const std::nothrow_t &) noexcept
{
    try
    {
        return operator new[](size, alignment);
    }
    catch (...)
    {
        return nullptr;
    }
}
void operator delete(void *p) noexcept
{
    release(p);
    std::free(p);
}
void operator delete[](void *p) noexcept
{
    release(p);
    std::free(p);
}
void operator delete(void *p, std::size_t) noexcept
{
    release(p);
    std::free(p);
}
void operator delete[](void *p, std::size_t) noexcept
{
    release(p);
    std::free(p);
}
void operator delete(void *p, const std::nothrow_t &) noexcept
{
    release(p);
    std::free(p);
}
void operator delete[](void *p, const std::nothrow_t &) noexcept
{
    release(p);
    std::free(p);
}
void operator delete(void *p, std::align_val_t) noexcept
{
    release(p);
    _aligned_free(p);
}
void operator delete[](void *p, std::align_val_t) noexcept
{
    release(p);
    _aligned_free(p);
}
void operator delete(void *p, std::size_t, std::align_val_t) noexcept
{
    release(p);
    _aligned_free(p);
}
void operator delete[](void *p, std::size_t, std::align_val_t) noexcept
{
    release(p);
    _aligned_free(p);
}
void operator delete(void *p, std::align_val_t, const std::nothrow_t &) noexcept
{
    release(p);
    _aligned_free(p);
}
void operator delete[](void *p, std::align_val_t, const std::nothrow_t &) noexcept
{
    release(p);
    _aligned_free(p);
}

namespace rsr
{
bool alloc_trace_enabled()
{
    return tracing();
}
void alloc_trace_start()
{
    static bool started = false;
    if (started || !tracing())
        return;
    started = true;
    // Every hardware D3D11 device of this d3d11.dll shares one ID3D11Device vtable: patch it through a throwaway device.
    ID3D11Device *device = nullptr;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device,
                                 nullptr, nullptr)) ||
        !device)
        return;
    auto **table = *reinterpret_cast<void ***>(device);
    patch(table, 3, &hooked_buffer, original_buffer);
    patch(table, 4, &hooked_texture1d, original_texture1d);
    patch(table, 5, &hooked_texture2d, original_texture2d);
    patch(table, 6, &hooked_texture3d, original_texture3d);
    device->Release();
}
void alloc_trace_report(std::string_view label)
{
    // RUT_HEAP_REPORT=<prefix> writes only the address-space and heap split, without per-allocation tracking (which
    // itself changes heap layout); RUT_ALLOC_TRACE adds the live bytes per call stack.
    wchar_t prefix[MAX_PATH];
    auto length = GetEnvironmentVariableW(tracing() ? L"RUT_ALLOC_TRACE" : L"RUT_HEAP_REPORT", prefix, MAX_PATH);
    if (!length || length >= MAX_PATH)
        return;
    inside = true;
    auto &s = state();
    const unsigned number = ++s.reports;
    // Address-space split: private committed memory, the part inside process heaps, the rest (VirtualAlloc users such
    // as graphics drivers and memory-mapped staging).
    std::uint64_t private_committed = 0, heap_committed = 0, heap_busy = 0, heap_free = 0, heap_large = 0,
                  tracker_committed = 0;
    std::string heap_lines;
    std::vector<std::uint64_t> large_blocks;
    for (std::uintptr_t address = 0;;)
    {
        MEMORY_BASIC_INFORMATION info{};
        if (!VirtualQuery(reinterpret_cast<void *>(address), &info, sizeof(info)))
            break;
        if (info.State == MEM_COMMIT && info.Type == MEM_PRIVATE)
            private_committed += info.RegionSize;
        const auto next = reinterpret_cast<std::uintptr_t>(info.BaseAddress) + info.RegionSize;
        if (next <= address)
            break;
        address = next;
    }
    std::vector<HANDLE> heaps(GetProcessHeaps(0, nullptr) + 16);
    heaps.resize(GetProcessHeaps(DWORD(heaps.size()), heaps.data()));
    for (auto heap : heaps)
    {
        if (!HeapLock(heap))
            continue;
        // Blocks inside a region are busy or free (committed, reusable, not returned to the system); busy blocks outside
        // every region are the heap's own VirtualAlloc'd large blocks.
        PROCESS_HEAP_ENTRY entry{};
        std::uint64_t committed = 0, busy = 0, free = 0, large = 0;
        const char *first = nullptr, *last = nullptr;
        while (HeapWalk(heap, &entry))
        {
            const auto *at = static_cast<const char *>(entry.lpData);
            if (entry.wFlags & PROCESS_HEAP_REGION)
            {
                committed += entry.Region.dwCommittedSize;
                first = static_cast<const char *>(entry.Region.lpFirstBlock);
                last = static_cast<const char *>(entry.Region.lpLastBlock);
            }
            else if (entry.wFlags & PROCESS_HEAP_UNCOMMITTED_RANGE)
                continue;
            else if (!(at >= first && at < last))
            {
                if (entry.wFlags & PROCESS_HEAP_ENTRY_BUSY)
                {
                    large += entry.cbData;
                    large_blocks.push_back(entry.cbData);
                }
            }
            else if (entry.wFlags & PROCESS_HEAP_ENTRY_BUSY)
                busy += entry.cbData;
            else
                free += entry.cbData;
        }
        HeapUnlock(heap);
        if (committed + large >= (std::uint64_t(1) << 20) && heap != trace_heap())
            heap_lines += "# heap " + std::to_string(reinterpret_cast<std::uintptr_t>(heap)) + ": committed " +
                          std::to_string(committed >> 20) + " MiB, busy " + std::to_string(busy >> 20) + " MiB, free " +
                          std::to_string(free >> 20) + " MiB, large blocks " + std::to_string(large >> 20) + " MiB\n";
        if (heap == trace_heap())
        {
            tracker_committed = committed;
            continue;
        }
        heap_committed += committed;
        heap_busy += busy;
        heap_free += free;
        heap_large += large;
    }
    // Symbolise every live stack once; stacks with the same function chain are merged.
    static bool symbols = false;
    if (!symbols && tracing())
    {
        SymSetOptions(SYMOPT_DEFERRED_LOADS | SYMOPT_UNDNAME);
        symbols = SymInitialize(GetCurrentProcess(), nullptr, TRUE) != FALSE;
    }
    std::vector<Stack *> live;
    AcquireSRWLockShared(&s.stacks_lock);
    if (tracing())
    for (const auto &[hash, stack] : s.stacks)
        if (stack->bytes.load() != 0 || stack->count.load() != 0)
            live.push_back(stack);
    ReleaseSRWLockShared(&s.stacks_lock);
    std::unordered_map<void *, std::string> names;
    alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 512];
    const auto name_of = [&](void *address) -> const std::string & {
        auto [found, inserted] = names.try_emplace(address);
        if (inserted)
        {
            auto *symbol = reinterpret_cast<SYMBOL_INFO *>(buffer);
            *symbol = {};
            symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
            symbol->MaxNameLen = 511;
            DWORD64 displacement = 0;
            if (symbols && SymFromAddr(GetCurrentProcess(), reinterpret_cast<DWORD64>(address), &displacement, symbol))
                found->second.assign(symbol->Name, symbol->NameLen);
            else
            {
                HMODULE module{};
                char path[MAX_PATH] = "?";
                if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                       static_cast<const char *>(address), &module))
                    GetModuleFileNameA(module, path, MAX_PATH);
                const char *base = std::max(std::strrchr(path, '\\'), std::strrchr(path, '/'));
                found->second = base ? base + 1 : path;
            }
        }
        return found->second;
    };
    struct Total
    {
        long long bytes = 0, count = 0;
    };
    std::map<std::string, Total> merged;
    long long cpu_bytes = 0, gpu_bytes = 0, cpu_count = 0, gpu_count = 0;
    for (auto *stack : live)
    {
        std::string key = stack->gpu ? "gpu" : "cpu";
        key += " |";
        for (USHORT i = 0; i < stack->depth; ++i)
        {
            key += i ? " < " : " ";
            key += name_of(stack->frames[i]);
        }
        auto &total = merged[key];
        total.bytes += stack->bytes.load();
        total.count += stack->count.load();
        (stack->gpu ? gpu_bytes : cpu_bytes) += stack->bytes.load();
        (stack->gpu ? gpu_count : cpu_count) += stack->count.load();
    }
    std::vector<std::pair<std::string, Total>> rows(merged.begin(), merged.end());
    std::sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) { return a.second.bytes > b.second.bytes; });
    std::wstring path(prefix, length);
    path += L"." + std::to_wstring(number) + L".";
    for (char c : sanitize(label))
        path += wchar_t(c);
    path += L".txt";
    if (std::FILE *file = _wfopen(path.c_str(), L"wb"))
    {
        std::fprintf(file,
                     "# private committed %llu MiB; heaps committed %llu MiB (busy %llu MiB, free %llu MiB) + large blocks %llu MiB; "
                     "other private %llu MiB; tracker %llu MiB\n# tracked cpu %lld MiB in %lld blocks; tracked gpu %lld "
                     "MiB in %lld resources\n",
                     private_committed >> 20, heap_committed >> 20, heap_busy >> 20, heap_free >> 20, heap_large >> 20,
                     (private_committed - std::min(private_committed, heap_committed + heap_large + tracker_committed)) >> 20,
                     tracker_committed >> 20, cpu_bytes >> 20, cpu_count, gpu_bytes >> 20, gpu_count);
        std::fputs(heap_lines.c_str(), file);
        // Sizes of the live large blocks, largest first, down to those of 1 MiB.
        std::sort(large_blocks.rbegin(), large_blocks.rend());
        std::fputs("# large blocks MiB:", file);
        for (auto n : large_blocks)
            if (n >> 20)
                std::fprintf(file, " %llu", static_cast<unsigned long long>(n >> 20));
        std::fputs("\n", file);
        for (const auto &[key, total] : rows)
            std::fprintf(file, "%lld %lld %s\n", total.bytes, total.count, key.c_str());
        std::fclose(file);
    }
    inside = false;
}
} // namespace rsr
#else
namespace rsr
{
bool alloc_trace_enabled()
{
    return false;
}
void alloc_trace_start() {}
void alloc_trace_report(std::string_view) {}
} // namespace rsr
#endif
