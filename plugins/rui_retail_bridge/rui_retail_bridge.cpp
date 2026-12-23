// ABI adapter for retail v30 callback modules running against S3 v39 services.
// Substitutions are generated from conversion metadata, never widget names.
// @NAME@ placeholders are substituted by rui_retail_bridge.py and must stay intact.
// clang-format off
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <immintrin.h>

using Callback = void (*)(void *, void *, void *, unsigned char *);
using MeasureText = __m128 (*)(void *, unsigned);
using LookupImage = std::uint32_t (*)(void *, const char *);
static HMODULE ownModule = nullptr;
static INIT_ONCE moduleOnce = INIT_ONCE_STATIC_INIT;
static HMODULE retailModule = nullptr;
struct JobOffset
{
    unsigned source, target;
};
static constexpr JobOffset jobOffsets[] = {@JOB_OFFSETS@};

// Roles 0..6 retain their slots. S3 inserts localization/formatting, color and
// trigonometric services. Its final curve entries retain scalar/vector roles.
static constexpr unsigned utilitySlots[21] = {0, 1, 1, 3, 4, 5, 6, 8, 9, 10, 12, 0, 14, 15, 16, 18, 19, 20, 21, 22, 23};
struct Invocation
{
    void **targetApi;
    Invocation *previous;
};
static thread_local Invocation *invocation = nullptr;

static BOOL CALLBACK loadRetail(PINIT_ONCE, PVOID, PVOID *)
{
    wchar_t file[32768];
    const DWORD size = GetModuleFileNameW(ownModule, file, 32768);
    if (!size || size >= 32768)
        return FALSE;
    wchar_t *last = file;
    for (wchar_t *at = file; *at; ++at)
        if (*at == L'\\' || *at == L'/')
            last = at + 1;
    constexpr wchar_t leaf[] = L"@RETAIL_MODULE@";
    if ((last - file) + sizeof(leaf) / sizeof(wchar_t) >= 32768)
        return FALSE;
    std::memcpy(last, leaf, sizeof(leaf));
    // Load only the packaged callback module beside this adapter. A same-named
    // ui.dll from Apex must never satisfy the retail module dependency.
    retailModule = LoadLibraryExW(file, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    return retailModule != nullptr;
}

static __m128 measureText(void *instance, unsigned sourceByte)
{
    if (!invocation)
        return _mm_setzero_ps();
    for (const auto &pair : jobOffsets)
        if (pair.source == sourceByte)
        {
            return reinterpret_cast<MeasureText>(invocation->targetApi[4])(instance, pair.target);
        }
    // A non-boundary source job offset is invalid. Do not pass it to the target.
    OutputDebugStringA("ReSource retail RUI: invalid text job byte offset\n");
    return _mm_setzero_ps();
}

// Retail normalizes the measured range itself. S3 separates the range to
// measure from the first point to translate; its fourth argument is required.
static __m128 measureBounds(void *instance, int first, int end)
{
    if (!invocation)
        return _mm_setzero_ps();
    using Bounds = __m128 (*)(void *, int, int, int);
    return reinterpret_cast<Bounds>(invocation->targetApi[5])(instance, first, end, first);
}

// The retail function is a sine whose phase is in turns, not a void stub
//. Preserve its scalar ABI so
// time inputs cannot leak into color/opacity output.
static float retailSine(float phase)
{
    return std::sin(phase * 6.28318530717958647692f);
}

// Atlas sprite hashes occupy one process-wide registry. Translate typed image
// requests at the image lookup service, before it returns a native 32-bit image
// ID. Callback output fields contain IDs, not string pointers.
struct ImageAlias
{
    const char *source;
    const char *target;
};
static constexpr ImageAlias imageAliases[] = {@IMAGE_ALIASES@};
static bool sameImage(const char *a, const char *b)
{
    if (!a || !b)
        return false;
    // Compare through the terminator in chunks, so alias names of any length
    // work and a mismatch stops reading early.
    const std::size_t length = std::strlen(b) + 1;
    char text[256];
    for (std::size_t done = 0; done < length;)
    {
        const std::size_t count = length - done < sizeof(text) ? length - done : sizeof(text);
        SIZE_T copied = 0;
        // An unreadable optional Image value must not raise a first-chance access
        // violation: the host's crash handler runs before a local SEH handler.
        if (!ReadProcessMemory(GetCurrentProcess(), a + done, text, count, &copied) || copied != count)
            return false;
        for (std::size_t i = 0; i < count; ++i)
        {
            char x = text[i], y = b[done + i];
            if (x == '\\')
                x = '/';
            if (y == '\\')
                y = '/';
            if (x >= 'A' && x <= 'Z')
                x += 'a' - 'A';
            if (y >= 'A' && y <= 'Z')
                y += 'a' - 'A';
            if (x != y)
                return false;
        }
        done += count;
    }
    return true;
}
static std::uint32_t lookupImage(void *instance, const char *name)
{
    if (!invocation)
        return UINT32_MAX;
    const char *resolved = name;
    for (const auto &alias : imageAliases)
    {
        if (sameImage(name, alias.source))
        {
            resolved = alias.target;
            break;
        }
    }
    return reinterpret_cast<LookupImage>(invocation->targetApi[utilitySlots[15]])(instance, resolved);
}

static void invoke(const char *exportName, void *api, void *context, void *instance, unsigned char *data)
{
    if (!InitOnceExecuteOnce(&moduleOnce, loadRetail, nullptr, nullptr))
        return;
    const auto callback = reinterpret_cast<Callback>(GetProcAddress(retailModule, exportName));
    if (!callback)
        return;
    auto **targetApi = static_cast<void **>(api);
    void *retailApi[21];
    for (unsigned slot = 0; slot < 21; ++slot)
        retailApi[slot] = targetApi[utilitySlots[slot]];
    retailApi[4] = reinterpret_cast<void *>(&measureText);
    retailApi[5] = reinterpret_cast<void *>(&measureBounds);
    retailApi[11] = reinterpret_cast<void *>(&retailSine);
    retailApi[15] = reinterpret_cast<void *>(&lookupImage);
    Invocation active{targetApi, invocation};
    invocation = &active;
    // The converted render data keeps source selectors. The engine supplies the
    // v39 instance to target services and the original source data contract to
    // the callback through the separate fourth argument.
    callback(retailApi, context, instance, data);
    invocation = active.previous;
}

extern "C" __declspec(dllexport) void @VISIBLE_EXPORT@(void *api, void *context, void *instance, unsigned char *data)
{
    invoke("@SOURCE_EXPORT@", api, context, instance, data);
}
extern "C" __declspec(dllexport) void @HIDDEN_EXPORT@(void *api, void *context, void *instance, unsigned char *data)
{
    invoke("@SOURCE_EXPORT@__hidden", api, context, instance, data);
}
BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
        ownModule = module;
    return TRUE;
}
// clang-format on
