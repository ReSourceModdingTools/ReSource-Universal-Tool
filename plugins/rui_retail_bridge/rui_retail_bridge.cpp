// Runs the callback program of a converted widget on the services of Season 3.
// 1 prebuilt DLL for any set of widgets: rui_adapter.py copies it and appends the exports with 1 Record each.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "../../foundation/plugin_output.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <immintrin.h>
#include <mutex>
#include <string>
#include <string_view>

namespace
{
using Callback = void (*)(void *, void *, void *, unsigned char *);
constexpr std::uint32_t none = UINT32_MAX;
constexpr unsigned maxSlots = 24; // the service count of the classic v39 table, the larger one

// Written by rui_adapter.py (_record). Offsets are signed and count from the start of the Record.
struct Record
{
    std::uint32_t cache, module, name;
    std::uint32_t slotCount, slots;
    std::uint32_t text, bounds, sine, image; // source slots served here, or none
    std::uint32_t jobCount, jobs;
    std::uint32_t aliasCount, aliases;
    std::uint32_t scalarCount, scalars;
    std::uint32_t lightCount, lights; // colours of a widget on a mesh

    template <class T> const T *at(std::uint32_t offset) const
    {
        return reinterpret_cast<const T *>(reinterpret_cast<const unsigned char *>(this) + static_cast<std::int32_t>(offset));
    }
};
struct Job
{
    std::uint32_t source, target;
};
struct Alias
{
    std::uint64_t source;
    std::uint32_t target, reserved; // target counts from the start of the table, which several Records share
};
struct Scalar
{
    std::uint32_t offset;
    float value;
};
struct Light
{
    std::uint32_t channels[3]; // offsets of red, green and blue
};
struct Invocation
{
    const Record *record;
    void **api;
    Invocation *previous;

    template <class T> T target(std::uint32_t slot) const
    {
        return reinterpret_cast<T>(api[record->at<std::uint32_t>(record->slots)[slot]]);
    }
};
thread_local Invocation *invocation = nullptr;
HMODULE ownModule = nullptr;

__m128 measureText(void *instance, unsigned sourceByte)
{
    if (!invocation)
        return _mm_setzero_ps();
    const Record &record = *invocation->record;
    const Job *jobs = record.at<Job>(record.jobs);
    for (std::uint32_t i = 0; i < record.jobCount; ++i)
        if (jobs[i].source == sourceByte)
            return invocation->target<__m128 (*)(void *, unsigned)>(record.text)(instance, jobs[i].target);
    plugin_output::event("text_not_measured", {{"widget", record.at<char>(record.name)}, {"offset_bytes", sourceByte}},
                         "the widget has no text job at this offset");
    return _mm_setzero_ps();
}

// Retail normalizes the measured range itself. S3 separates the range to
// measure from the first point to translate; its fourth argument is required.
__m128 measureBounds(void *instance, int first, int end)
{
    if (!invocation)
        return _mm_setzero_ps();
    return invocation->target<__m128 (*)(void *, int, int, int)>(invocation->record->bounds)(instance, first, end, first);
}

// The retail service takes its phase in turns.
float retailSine(float phase)
{
    return std::sin(phase * 6.28318530717958647692f);
}

// FNV-1a 64 of the name in lower case with '/' (rui_adapter.image_key). False when the text cannot be read.
bool imageKey(const char *name, std::uint64_t &key)
{
    key = 14695981039346656037ull;
    if (!name)
        return false;
    char text[256];
    for (;;)
    {
        // Never read past the page of the current character: the next page can be missing.
        SIZE_T count = 4096 - (reinterpret_cast<std::uintptr_t>(name) & 4095), copied = 0;
        if (count > sizeof(text))
            count = sizeof(text);
        // An unreadable optional Image value must not raise a first-chance access
        // violation: the host's crash handler runs before a local SEH handler.
        if (!ReadProcessMemory(GetCurrentProcess(), name, text, count, &copied) || copied != count)
            return false;
        for (SIZE_T i = 0; i < count; ++i)
        {
            unsigned char x = static_cast<unsigned char>(text[i]);
            if (!x)
                return true;
            if (x == '\\')
                x = '/';
            if (x >= 'A' && x <= 'Z')
                x += 'a' - 'A';
            key = (key ^ x) * 1099511628211ull;
        }
        name += count;
    }
}

// Atlas sprite hashes occupy one process-wide registry, so converted images have
// names of their own. They are translated here, before the engine makes an image ID.
std::uint32_t lookupImage(void *instance, const char *name)
{
    if (!invocation)
        return none;
    const Record &record = *invocation->record;
    const Alias *aliases = record.at<Alias>(record.aliases);
    std::uint64_t key;
    if (record.aliasCount && imageKey(name, key))
    {
        std::uint32_t low = 0, high = record.aliasCount;
        while (low < high)
        {
            const std::uint32_t middle = low + (high - low) / 2;
            if (aliases[middle].source < key)
                low = middle + 1;
            else
                high = middle;
        }
        if (low < record.aliasCount && aliases[low].source == key)
            name = reinterpret_cast<const char *>(aliases) + static_cast<std::int32_t>(aliases[low].target);
    }
    return invocation->target<std::uint32_t (*)(void *, const char *)>(record.image)(instance, name);
}

Callback load(const Record &record)
{
    // Only the packaged program beside this adapter. A same-named ui.dll of the
    // game must never satisfy the dependency.
    static wchar_t file[32768];
    static SRWLOCK lock = SRWLOCK_INIT;
    AcquireSRWLockExclusive(&lock);
    Callback callback = nullptr;
    DWORD error = ERROR_BUFFER_OVERFLOW;
    bool loaded = false;
    const DWORD size = GetModuleFileNameW(ownModule, file, 32768);
    const wchar_t *leaf = record.at<wchar_t>(record.module);
    DWORD folder = size;
    while (folder && file[folder - 1] != L'\\' && file[folder - 1] != L'/')
        --folder;
    if (size && size < 32768 && folder + std::wcslen(leaf) < 32768)
    {
        std::memcpy(file + folder, leaf, (std::wcslen(leaf) + 1) * sizeof(wchar_t));
        if (HMODULE program = LoadLibraryExW(file, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32))
        {
            loaded = true;
            callback = reinterpret_cast<Callback>(GetProcAddress(program, record.at<char>(record.name)));
        }
        error = GetLastError();
    }
    ReleaseSRWLockExclusive(&lock);
    // Once per widget: the caller keeps the result.
    static std::once_flag started;
    std::call_once(started, [] { plugin_output::start("ResourceRetailRui"); });
    const char *widget = record.at<char>(record.name);
    std::string problem;
    // A widget without a program for its hidden state is normal; the adapter offers that export for every widget.
    if (!callback && !(loaded && std::string_view(widget).ends_with("__hidden")))
        problem = std::string(loaded ? "the program of the widget is not in its DLL" : "the DLL with the program of the widget could not be loaded") +
                  ", Windows error " + std::to_string(error) + "; the widget stays empty";
    plugin_output::line("widget", {{"name", widget}, {"has_program", callback != nullptr}, {"dll", std::filesystem::path(leaf).string()}}, problem);
    return callback;
}
} // namespace

extern "C" void resourceRetailDispatch(void *api, void *context, void *instance, unsigned char *data, const Record *record)
{
    auto *cache = const_cast<void *volatile *>(record->at<void *volatile>(record->cache));
    void *found = ReadPointerAcquire(cache);
    if (!found)
    {
        found = reinterpret_cast<void *>(load(*record));
        InterlockedExchangePointer(cache, found ? found : INVALID_HANDLE_VALUE);
    }
    if (!found || found == INVALID_HANDLE_VALUE)
        return;
    Invocation active{record, static_cast<void **>(api), invocation};
    void *services[maxSlots] = {};
    const std::uint32_t *slots = record->at<std::uint32_t>(record->slots);
    for (std::uint32_t slot = 0; slot < record->slotCount; ++slot)
        services[slot] = active.api[slots[slot]];
    const auto serve = [&](std::uint32_t slot, void *service) {
        if (slot != none)
            services[slot] = service;
    };
    serve(record->text, reinterpret_cast<void *>(&measureText));
    serve(record->bounds, reinterpret_cast<void *>(&measureBounds));
    serve(record->sine, reinterpret_cast<void *>(&retailSine));
    serve(record->image, reinterpret_cast<void *>(&lookupImage));
    invocation = &active;
    reinterpret_cast<Callback>(found)(services, context, instance, data);
    invocation = active.previous;
    const Scalar *scalars = record->at<Scalar>(record->scalars);
    for (std::uint32_t i = 0; i < record->scalarCount; ++i)
        std::memcpy(data + scalars[i].offset, &scalars[i].value, sizeof(float));
    // The tone curve of Titanfall 2, x(10x + 0.3) / (x(10x + 0.5) + 1.5), shows light of -c about as bright as c, and widgets on
    // meshes use that. Season 3 shows it black. A colour that takes away less than white (1) only dims what is behind it, in both.
    const Light *lights = record->at<Light>(record->lights);
    for (std::uint32_t i = 0; i < record->lightCount; ++i)
    {
        float value[3];
        for (int c = 0; c < 3; ++c)
            std::memcpy(&value[c], data + lights[i].channels[c], sizeof(float));
        if (value[0] > 0 || value[1] > 0 || value[2] > 0 || !(value[0] < -1 || value[1] < -1 || value[2] < -1))
            continue;
        for (int c = 0; c < 3; ++c)
        {
            value[c] = -value[c];
            std::memcpy(data + lights[i].channels[c], &value[c], sizeof(float));
        }
    }
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
        ownModule = module;
    return TRUE;
}
