
#include "scene_share.hpp"
#include "foundation/plugin_output.hpp"
#include <bcrypt.h>
#include <shellapi.h>
#include <array>
#include <atomic>
#include <cstdio>
#include <cwchar>
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "shell32.lib")

namespace
{
using Draw = void (*)(std::uint16_t, std::uint8_t);
using ResolveTargets = void (*)(const void *, std::uint8_t, const void **, const void **, const void **, const void **);

// Exact executable ABI of the running renderer.
constexpr char expectedHash[] = "40e5bc721cd50341dfce0e7d32419f21d722d56ac2f46f00c83e08f4c1d3955f";
constexpr std::uintptr_t drawDispatch = 0xd410a38;
constexpr std::uintptr_t drawEntry = 0x2fe1c0;
constexpr std::uintptr_t immediateContext = 0xd3f7f10;
constexpr std::uintptr_t renderTargetService = 0xd40b2f0;
constexpr std::uintptr_t resolveEntry = 0x2b1b70;
constexpr unsigned renderTargetMethod = 0x100 / sizeof(void *);
constexpr unsigned textureView = 0x168;
constexpr unsigned worldGroup = 2;

std::uintptr_t module = 0;
Draw drawOriginal = nullptr;
SRWLOCK captureLock = SRWLOCK_INIT;
std::unique_ptr<resource::rui_scene::Capture> capture;
HANDLE initialization = nullptr, stop = nullptr;
std::atomic_bool installed = false;

bool developer_session()
{
    int count = 0;
    auto **args = CommandLineToArgvW(GetCommandLineW(), &count);
    bool offline = false, dev = false, developer = false;
    if (args)
    {
        for (int i = 1; i < count; ++i)
        {
            offline |= _wcsicmp(args[i], L"-offline") == 0;
            dev |= _wcsicmp(args[i], L"-dev") == 0;
            developer |= _wcsicmp(args[i], L"-developer") == 0;
        }
        LocalFree(args);
    }
    return offline || (dev && developer);
}

bool matching_image()
{
    wchar_t path[32768];
    const auto length = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    if (!length || length >= ARRAYSIZE(path))
        return false;
    const auto *name = std::wcsrchr(path, L'\\');
    if (!name || _wcsicmp(name + 1, L"r5apex.exe") != 0)
    {
        plugin_output::log("Nothing to do: this program is not the game's client");
        return false;
    }
    FILE *file = nullptr;
    if (_wfopen_s(&file, path, L"rb") != 0 || !file)
        return false;
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::array<unsigned char, 32> digest{};
    bool good = BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 &&
                BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) >= 0;
    std::array<unsigned char, 65536> bytes{};
    while (good)
    {
        const auto size = fread(bytes.data(), 1, bytes.size(), file);
        if (!size)
            break;
        good = BCryptHashData(hash, bytes.data(), static_cast<ULONG>(size), 0) >= 0;
    }
    good = good && !ferror(file) && BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) >= 0;
    if (hash)
        BCryptDestroyHash(hash);
    if (algorithm)
        BCryptCloseAlgorithmProvider(algorithm, 0);
    fclose(file);
    if (!good)
    {
        plugin_output::warn("Not started: the game's file could not be read to check its version");
        return false;
    }
    constexpr char hex[] = "0123456789abcdef";
    std::string found;
    for (const auto byte : digest)
        found += {hex[byte >> 4], hex[byte & 15]};
    if (found != expectedHash)
        plugin_output::warn("Not started: another build of the game. SHA-256 expected %s, found %s", expectedHash,
                            found.c_str());
    return found == expectedHash;
}

void draw(std::uint16_t group, std::uint8_t buffer)
{
    drawOriginal(group, buffer);
    AcquireSRWLockExclusive(&captureLock);
    if (capture)
    {
        auto *context = *reinterpret_cast<ID3D11DeviceContext **>(module + immediateContext);
        auto *service = *reinterpret_cast<const void ***>(module + renderTargetService);
        if (context && service && context->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE)
        {
            const auto vtable = *reinterpret_cast<const std::uintptr_t *const *>(service);
            const auto entry = vtable[renderTargetMethod];
            if (entry == module + resolveEntry)
            {
                const auto resolve = reinterpret_cast<ResolveTargets>(entry);
                for (unsigned slot = 0; slot < resource::rui_scene::target_count; ++slot)
                {
                    std::array<const void *, resource::rui_scene::target_planes> resources{};
                    bool resolved = false;
                    for (unsigned plane = 0; plane < resources.size(); ++plane)
                    {
                        capture->target(slot, plane, context, [&]() -> ID3D11ShaderResourceView * {
                            if (!resolved)
                            {
                                resolve(service, static_cast<std::uint8_t>(slot), &resources[0], &resources[1],
                                        &resources[2], &resources[3]);
                                resolved = true;
                            }
                            if (!resources[plane])
                                return nullptr;
                            const auto *descriptor = static_cast<const unsigned char *>(resources[plane]);
                            return *reinterpret_cast<ID3D11ShaderResourceView *const *>(descriptor + textureView);
                        });
                    }
                }
            }
            if (group == worldGroup)
                capture->world(context);
        }
    }
    ReleaseSRWLockExclusive(&captureLock);
}

DWORD WINAPI install_when_ready(void *)
{
    auto *entry = reinterpret_cast<void *volatile *>(module + drawDispatch);
    // Plugin loading can precede renderer table initialization.
    while (WaitForSingleObject(stop, 25) == WAIT_TIMEOUT)
    {
        const auto observed = InterlockedCompareExchangePointer(entry, nullptr, nullptr);
        if (observed != reinterpret_cast<void *>(drawOriginal))
            continue;
        AcquireSRWLockExclusive(&captureLock);
        installed = InterlockedCompareExchangePointer(entry, reinterpret_cast<void *>(&draw),
                                                      reinterpret_cast<void *>(drawOriginal)) ==
                    reinterpret_cast<void *>(drawOriginal);
        ReleaseSRWLockExclusive(&captureLock);
        static plugin_output::Counter placed("draw_hook_placed");
        if (installed && placed.hit()) // again when something put the game's own function back
            plugin_output::hook_set("draw dispatch", reinterpret_cast<const void *>(module + drawDispatch));
    }
    return 0;
}
}

extern "C" __declspec(dllexport) bool PluginInstance_OnLoad(const char *, const char *)
{
    plugin_output::start("ResourceRuiCapture");
    if (!developer_session())
    {
        plugin_output::log("Not needed: the game runs without -offline, and without -dev with -developer");
        return false;
    }
    if (!matching_image() || initialization)
        return false;
    module = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    drawOriginal = reinterpret_cast<Draw>(module + drawEntry);
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                            reinterpret_cast<LPCWSTR>(&PluginInstance_OnLoad), &self))
    {
        plugin_output::warn("Not started: the plugin could not keep itself loaded");
        return false;
    }
    stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!stop)
    {
        plugin_output::warn("Not started: no event object, Windows error %lu", GetLastError());
        return false;
    }
    try
    {
        capture = std::make_unique<resource::rui_scene::Capture>();
    }
    catch (...)
    {
        CloseHandle(stop);
        stop = nullptr;
        plugin_output::warn("Not started: the shared memory for ReInterface could not be made");
        return false;
    }
    initialization = CreateThread(nullptr, 0, install_when_ready, nullptr, 0, nullptr);
    if (initialization)
    {
        plugin_output::log("Waiting for the renderer, then the 3D scene is shared with ReInterface");
        return true;
    }
    plugin_output::warn("Not started: no thread, Windows error %lu", GetLastError());
    capture.reset();
    CloseHandle(stop);
    stop = nullptr;
    return false;
}

extern "C" __declspec(dllexport) bool PluginInstance_OnUnload()
{
    if (!initialization)
        return true;
    SetEvent(stop);
    WaitForSingleObject(initialization, INFINITE);
    CloseHandle(initialization);
    CloseHandle(stop);
    initialization = stop = nullptr;
    AcquireSRWLockExclusive(&captureLock);
    if (installed.exchange(false))
        InterlockedCompareExchangePointer(reinterpret_cast<void *volatile *>(module + drawDispatch),
                                          reinterpret_cast<void *>(drawOriginal), reinterpret_cast<void *>(&draw));
    capture.reset();
    ReleaseSRWLockExclusive(&captureLock);
    plugin_output::stop();
    return true;
}
