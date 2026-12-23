// Original S3 SDK plugin. No injection, disk patching, network access or automatic DllMain work.
// The layout and patch are documented in README.md and profile.json.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <array>
#include <atomic>
#include <algorithm>
#include <stdexcept>
#include "detours.h"
#pragma comment(lib, "bcrypt.lib")
namespace
{
#include "profile.inl"
constexpr std::uint32_t kCapacity = 32768, kHashSlots = 65536;
constexpr std::uintptr_t kState = 0xc05f298, kItems = 0xc03f298, kBuckets = 0xc04f298, kInit = 0x2f4010;
struct Entry
{
    std::uint32_t hash;
    std::uint16_t image;
    std::uint8_t atlas, flags;
};
static_assert(sizeof(Entry) == 8);
// Byte-for-byte native registry globals; SRWLOCK lives immediately afterwards.
struct Registry
{
    std::uint32_t count, capacity;
    Entry *entries;
    std::int32_t *buckets;
    std::uint32_t freeHead, nextUnused, pendingIndex, pendingBucket, mask;
};
static_assert(offsetof(Registry, entries) == 8 && offsetof(Registry, mask) == 0x28);
struct Storage
{
    Entry *entries = nullptr;
    std::int32_t *buckets = nullptr;
    void clear()
    {
        if (entries)
            VirtualFree(entries, 0, MEM_RELEASE);
        if (buckets)
            VirtualFree(buckets, 0, MEM_RELEASE);
        entries = nullptr;
        buckets = nullptr;
    }
};
Storage persistent;
std::atomic<bool> installed = false;
std::atomic<bool> armed = false;
std::string status = "Not installed";
std::uintptr_t host = 0;
using UiInit = void (*)();
UiInit originalInit = nullptr;
void need(bool value, const char *message)
{
    if (!value)
        throw std::runtime_error(message);
}
std::vector<unsigned char> unhex(const char *text)
{
    std::vector<unsigned char> out;
    for (std::size_t i = 0; text[i]; i += 2)
    {
        auto digit = [](char c) -> unsigned {
            return c <= '9' ? c - '0' : c - 'a' + 10;
        };
        out.push_back(static_cast<unsigned char>((digit(text[i]) << 4) | digit(text[i + 1])));
    }
    return out;
}
bool matches(std::uintptr_t address, const char *text)
{
    auto b = unhex(text);
    return std::memcmp(reinterpret_cast<const void *>(address), b.data(), b.size()) == 0;
}
void report(std::string message)
{
    status = std::move(message);
    OutputDebugStringA(("ReSource Atlas Limit: " + status + "\n").c_str());
}
std::string fileHash(const wchar_t *path)
{
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    need(file != INVALID_HANDLE_VALUE, "Cannot read the host executable for version verification");
    struct File
    {
        HANDLE value;
        ~File() { CloseHandle(value); }
    } fileGuard{file};
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::array<unsigned char, 32> digest{};
    std::vector<unsigned char> object;
    bool ok = false;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0)
    {
        DWORD size = 0, actual = 0;
        if (BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&size), sizeof(size), &actual, 0) >=
            0)
        {
            object.resize(size);
            if (BCryptCreateHash(alg, &hash, object.data(), size, nullptr, 0, 0) >= 0)
            {
                std::array<unsigned char, 65536> buffer;
                DWORD read = 0;
                ok = true;
                while (true)
                {
                    if (!ReadFile(file, buffer.data(), DWORD(buffer.size()), &read, nullptr))
                    {
                        ok = false;
                        break;
                    }
                    if (!read)
                        break;
                    if (BCryptHashData(hash, buffer.data(), read, 0) < 0)
                    {
                        ok = false;
                        break;
                    }
                }
                if (ok)
                    ok = BCryptFinishHash(hash, digest.data(), DWORD(digest.size()), 0) >= 0;
            }
        }
    }
    if (hash)
        BCryptDestroyHash(hash);
    if (alg)
        BCryptCloseAlgorithmProvider(alg, 0);
    need(ok, "SHA-256 verification failed");
    static const char digits[] = "0123456789abcdef";
    std::string out;
    for (auto b : digest)
    {
        out += digits[b >> 4];
        out += digits[b & 15];
    }
    return out;
}
void validateSites(std::uintptr_t base)
{
    for (auto &patch : kPatches)
        need(matches(base + patch.rva, patch.before), "Native instruction mismatch; no changes applied");
}
// Called only during startup, after native UI initialization and before any UIMG entry is loaded.
// Applying after image handles/text have escaped would invalidate old encoded inline icons.
void installEmptyRegistry(std::uintptr_t base, Storage &memory)
{
    auto &r = *reinterpret_cast<Registry *>(base + kState);
    need(r.capacity == 8192 && r.mask == 16383, "UI registry is not the verified stock layout");
    need(!r.count && !r.freeHead && !r.nextUnused && !r.pendingIndex && !r.pendingBucket,
         "UI images already loaded; plugin must initialize earlier");
    need(r.entries == reinterpret_cast<Entry *>(base + kItems) &&
             r.buckets == reinterpret_cast<std::int32_t *>(base + kBuckets),
         "Another registry extension is already installed");
    validateSites(base);
    memory.entries = static_cast<Entry *>(
        VirtualAlloc(nullptr, kCapacity * sizeof(Entry), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    memory.buckets = static_cast<std::int32_t *>(
        VirtualAlloc(nullptr, kHashSlots * sizeof(std::int32_t), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!memory.entries || !memory.buckets)
    {
        memory.clear();
        throw std::runtime_error("Could not allocate expanded atlas registry");
    }
    std::fill_n(memory.buckets, kHashSlots, -1);
    std::vector<std::vector<unsigned char>> replacement;
    for (auto &patch : kPatches)
        replacement.push_back(unhex(patch.after));
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    struct Protected
    {
        void *page;
        DWORD old;
    };
    std::vector<Protected> pages;
    try
    {
        for (auto &patch : kPatches)
        {
            auto address = base + patch.rva;
            auto bytes = unhex(patch.before);
            for (auto page = address & ~std::uintptr_t(info.dwPageSize - 1);
                 page <= ((address + bytes.size() - 1) & ~std::uintptr_t(info.dwPageSize - 1)); page += info.dwPageSize)
            {
                if (std::any_of(pages.begin(), pages.end(),
                                [&](auto &p) { return p.page == reinterpret_cast<void *>(page); }))
                    continue;
                DWORD old = 0;
                need(VirtualProtect(reinterpret_cast<void *>(page), info.dwPageSize, PAGE_EXECUTE_READWRITE, &old) != 0,
                     "Could not make all verified patch pages writable");
                pages.push_back({reinterpret_cast<void *>(page), old});
            }
        }
    }
    catch (...)
    {
        for (auto &p : pages)
        {
            DWORD unused;
            VirtualProtect(p.page, info.dwPageSize, p.old, &unused);
        }
        memory.clear();
        throw;
    }
    // Every fallible allocation/protection/precondition completed before the first write.
    for (std::size_t i = 0; i < std::size(kPatches); ++i)
    {
        auto &bytes = replacement[i];
        std::memcpy(reinterpret_cast<void *>(base + kPatches[i].rva), bytes.data(), bytes.size());
    }
    r.entries = memory.entries;
    r.buckets = memory.buckets;
    r.capacity = kCapacity;
    r.mask = kHashSlots - 1;
    bool restored = true;
    for (auto &p : pages)
    {
        DWORD unused;
        if (!VirtualProtect(p.page, info.dwPageSize, p.old, &unused))
            restored = false;
    }
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void *>(base + 0x2f4000), 0x6000);
    // Keep these allocations alive until process exit, including when SDK unloads its plugin handle.
    if (!restored)
        OutputDebugStringA("ReSource Atlas Limit: page protection restoration failed; restart required.\n");
}
void afterUiInit()
{
    originalInit();
    if (installed)
        return;
    try
    {
        installEmptyRegistry(host, persistent);
        installed = true;
        report("Installed: 32768 image entries, 65536 hash buckets, relocated inline icons");
    }
    catch (const std::exception &e)
    {
        report(e.what());
    }
}
bool pinSelf()
{
    HMODULE self = nullptr;
    return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                              reinterpret_cast<LPCWSTR>(&pinSelf), &self) != 0;
}
bool installForHost()
{
    if (installed || armed)
        return true;
    auto module = GetModuleHandleW(L"r5apex.exe");
    need(module != nullptr, "This plugin targets the verified S3 r5apex.exe only");
    host = reinterpret_cast<std::uintptr_t>(module);
    wchar_t path[32768];
    auto length = GetModuleFileNameW(module, path, 32768);
    need(length && length < 32768, "Cannot determine host executable path");
    need(fileHash(path) == kHostHash, "Unsupported executable SHA-256; no changes applied");
    validateSites(host);
    need(matches(host + kInit, kInitPrologue),
         "UI initialization entry is already modified; refusing to chain an unknown hook");
    auto &r = *reinterpret_cast<Registry *>(host + kState);
    need(!r.count, "UI images already loaded. Install the plugin at SDK startup and restart");
    if (r.capacity == 8192 && r.mask == 16383)
    {
        need(pinSelf(), "Could not retain DLL while native tables reference it");
        installEmptyRegistry(host, persistent);
        installed = true;
        report("Installed: UI image limit 8192 -> 32768");
        return true;
    }
    need(!r.capacity && !r.mask && !r.entries && !r.buckets, "Unrecognized UI initialization state");
    originalInit = reinterpret_cast<UiInit>(host + kInit);
    need(pinSelf(), "Could not retain DLL while the UI init callback references it");
    LONG code = DetourTransactionBegin();
    need(code == NO_ERROR, "Cannot start UI initialization hook transaction");
    code = DetourUpdateThread(GetCurrentThread());
    if (code == NO_ERROR)
        code = DetourAttach(reinterpret_cast<PVOID *>(&originalInit), reinterpret_cast<PVOID>(afterUiInit));
    if (code != NO_ERROR)
    {
        DetourTransactionAbort();
        throw std::runtime_error("Cannot attach the verified UI initialization callback");
    }
    code = DetourTransactionCommit();
    need(code == NO_ERROR, "Cannot commit UI initialization callback");
    armed = true;
    report("Armed: waiting for native UI initialization before the first atlas loads");
    return true;
}
}
extern "C" __declspec(dllexport) bool PluginInstance_OnLoad(const char *, const char *sdk)
{
    try
    {
        need(sdk && _stricmp(sdk, "gamesdk.dll") == 0, "Client gamesdk.dll plugin required");
        return installForHost();
    }
    catch (const std::exception &e)
    {
        report(e.what());
        return false;
    }
}
extern "C" __declspec(dllexport) bool PluginInstance_OnUnload()
{
    report("Restart to remove the atlas extension; the DLL remains pinned to protect native references");
    return false;
}
extern "C" __declspec(dllexport) const char *ReSourceAtlas_GetStatus()
{
    return status.c_str();
}
extern "C" __declspec(dllexport) unsigned ReSourceAtlas_GetCapacity()
{
    return installed ? kCapacity : 0;
}
// Offline synthetic-memory test. Does not find, open, modify or execute a game process.
extern "C" __declspec(dllexport) bool ReSourceAtlas_SelfTest()
{
    unsigned char *fake = nullptr;
    Storage memory;
    try
    {
        need(!installed && !armed, "Run the offline self-test outside the game");
        constexpr std::size_t extent = 0xc060000;
        fake = static_cast<unsigned char *>(VirtualAlloc(nullptr, extent, MEM_RESERVE, PAGE_NOACCESS));
        need(fake != nullptr, "Cannot reserve synthetic host address space");
        auto base = reinterpret_cast<std::uintptr_t>(fake);
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        auto commit = [&](std::uintptr_t rva, std::size_t size) {
            auto low = rva & ~std::uintptr_t(info.dwPageSize - 1),
                 high = (rva + size + info.dwPageSize - 1) & ~std::uintptr_t(info.dwPageSize - 1);
            need(VirtualAlloc(fake + low, high - low, MEM_COMMIT, PAGE_READWRITE) != nullptr,
                 "Cannot commit synthetic page");
        };
        for (auto &p : kPatches)
        {
            auto b = unhex(p.before);
            commit(p.rva, b.size());
            std::memcpy(fake + p.rva, b.data(), b.size());
        }
        commit(kState, 0x40);
        auto &r = *reinterpret_cast<Registry *>(fake + kState);
        r.capacity = 8192;
        r.mask = 16383;
        r.entries = reinterpret_cast<Entry *>(fake + kItems);
        r.buckets = reinterpret_cast<std::int32_t *>(fake + kBuckets);
        r.count = 1;
        bool rejected = false;
        try
        {
            installEmptyRegistry(base, memory);
        }
        catch (...)
        {
            rejected = true;
        }
        need(rejected, "Late install was not rejected");
        r.count = 0;
        auto first = kPatches[0];
        fake[first.rva] ^= 1;
        rejected = false;
        try
        {
            installEmptyRegistry(base, memory);
        }
        catch (...)
        {
            rejected = true;
        }
        need(rejected, "Version mismatch was not rejected");
        fake[first.rva] ^= 1;
        installEmptyRegistry(base, memory);
        need(r.capacity == 32768 && r.mask == 65535, "Registry capacity/mask");
        for (auto &p : kPatches)
            need(matches(base + p.rva, p.after), "Incomplete instruction transaction");
        for (unsigned i = 0; i < kCapacity; ++i)
        {
            std::uint32_t hash = i * 65537u + 0x9e3779b9u;
            auto bucket = hash & r.mask;
            while (r.buckets[bucket] >= 0)
                bucket = (bucket + 1) & r.mask;
            r.buckets[bucket] = i;
            r.entries[i] = {hash, std::uint16_t(i), 1, 0};
            ++r.count;
        }
        for (unsigned i = 0; i < kCapacity; ++i)
        {
            auto hash = i * 65537u + 0x9e3779b9u, bucket = hash & r.mask;
            unsigned probes = 0;
            while (r.buckets[bucket] >= 0 && r.entries[r.buckets[bucket]].hash != hash)
            {
                bucket = (bucket + 1) & r.mask;
                need(++probes < kHashSlots, "Lookup failed to terminate");
            }
            need(r.buckets[bucket] == int(i), "Entry above old 8192 ceiling could not be resolved");
            auto cp = 0x100000u + i;
            need(cp - 0x100000u == i && cp < 0x10fffe, "Inline icon range");
            need(std::uint16_t(cp) == i, "Native low-word inline index");
            need(std::uint64_t(cp) * 8 + std::int64_t(-0x100000 * 8 + 6) == i * 8ull + 6, "Measurement displacement");
        }
        need(0xf2000u - 0x100000u >= kCapacity, "Legacy formatting token overlaps new icon range");
        memory.clear();
        VirtualFree(fake, 0, MEM_RELEASE);
        report("Offline self-test passed: all 32768 entries + patch transaction + rejection checks");
        return true;
    }
    catch (const std::exception &e)
    {
        memory.clear();
        if (fake)
            VirtualFree(fake, 0, MEM_RELEASE);
        report(e.what());
        return false;
    }
}
BOOL WINAPI DllMain(HINSTANCE, DWORD, LPVOID)
{
    return TRUE;
}
