// NPCs see free ground as in Titanfall 2 and in the unchanged Season 3.
// Before a special attack, an animation that moves the NPC or an execution, the engine asks for a free straight way
// over the navmesh. The SDK has its own copy of that ray, which stops at the first polygon when the caller wants no
// list of polygons. None of the callers in the game wants one, so every way that left the first polygon was refused.
// The .profile names these callers. Each one now gets the answer of the whole ray, see whole_ray.hpp.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "foundation/plugin_output.hpp"

#include "whole_ray.hpp"

namespace
{
using Bytes = std::vector<unsigned char>;
constexpr std::size_t CALL_SIZE = 5; // call rel32
struct Site
{
    std::uintptr_t offset = 0;
    Bytes before, after;
    std::string name;
};
std::vector<Site> sites;
std::filesystem::path gameRoot;
std::uintptr_t image = 0;
std::string profileRow; // the last one read, for the message when it is wrong
nav::RayFn gameRay = nullptr;

void writeLog(const std::string &message)
{
    std::ofstream(plugin_output::own_file(gameRoot / "platform/ResourceNpcNavRay.log"), std::ios::app) << message << '\n';
}
void line(const std::string &message)
{
    writeLog(message);
    plugin_output::say(plugin_output::Level::log, message);
}
void fail(const std::string &message)
{
    writeLog(message);
    plugin_output::say(plugin_output::Level::warn, message);
}
const void *placeOf(std::uintptr_t offset)
{
    return reinterpret_cast<const void *>(image + offset);
}
std::uintptr_t targetOf(const Site &site)
{
    std::int32_t distance = 0;
    std::memcpy(&distance, site.before.data() + 1, sizeof(distance));
    return site.offset + CALL_SIZE + distance;
}
bool loadProfile(const std::filesystem::path &path)
{
    std::ifstream input(path);
    try
    {
        for (std::string row; std::getline(input, row);)
        {
            profileRow = row;
            const auto first = row.find_first_not_of(" \t\r");
            if (first == std::string::npos || row[first] == '#')
                continue;
            const auto name = row.find('='), split = row.find('|', name + 1);
            if (name == std::string::npos || split == std::string::npos)
                return false;
            Site site{std::stoull(row.substr(name + 1, split - name - 1), nullptr, 0), {}, {}};
            std::istringstream code(row.substr(split + 1));
            for (std::string token; code >> token;)
                site.before.push_back(static_cast<unsigned char>(std::stoul(token, nullptr, 16)));
            if (site.before.size() != CALL_SIZE || site.before[0] != 0xe8)
                return false;
            site.name = row.substr(first, row.find_last_not_of(" \t", name - 1) - first + 1);
            sites.push_back(std::move(site));
        }
    }
    catch (const std::exception &)
    {
        return false;
    }
    // All of them call the same function: the ray.
    for (const auto &site : sites)
        if (targetOf(site) != targetOf(sites.front()))
            return false;
    return !sites.empty();
}
bool holds(std::uintptr_t offset, const Bytes &expected)
{
    Bytes actual(expected.size());
    SIZE_T copied = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void *>(image + offset), actual.data(),
                             actual.size(), &copied) &&
           copied == actual.size() && actual == expected;
}
bool write(std::uintptr_t offset, const Bytes &data)
{
    auto *place = reinterpret_cast<void *>(image + offset);
    DWORD old = 0;
    if (!VirtualProtect(place, data.size(), PAGE_EXECUTE_READWRITE, &old))
        return false;
    std::memcpy(place, data.data(), data.size());
    VirtualProtect(place, data.size(), old, &old);
    FlushInstructionCache(GetCurrentProcess(), place, data.size());
    return true;
}
bool reaches(std::uintptr_t from, std::uintptr_t to)
{
    const auto wide = static_cast<std::int64_t>(to) - static_cast<std::int64_t>(from);
    return wide >= INT32_MIN && wide <= INT32_MAX;
}
// Memory a 32-bit call at every site can reach.
unsigned char *nearMemory(std::size_t size)
{
    MEMORY_BASIC_INFORMATION info;
    SYSTEM_INFO system;
    GetSystemInfo(&system);
    const std::uintptr_t step = system.dwAllocationGranularity;
    for (auto at = image; VirtualQuery(reinterpret_cast<void *>(at), &info, sizeof(info));)
    {
        const auto base = reinterpret_cast<std::uintptr_t>(info.BaseAddress);
        const auto start = (base + step - 1) / step * step;
        if (!reaches(image, start + size))
            break;
        if (info.State == MEM_FREE && start + size <= base + info.RegionSize)
            if (auto *memory = VirtualAlloc(reinterpret_cast<void *>(start), size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE))
                return static_cast<unsigned char *>(memory);
        at = base + info.RegionSize;
    }
    return nullptr;
}
}

// Also for test plugins, which ask it the same question as the game does.
extern "C" __declspec(dllexport) std::uint32_t ResourceNavRay(void *query, std::uint32_t start, const float *from,
                                                              const float *to, void *filter, nav::RayHit *hit)
{
    static plugin_output::Counter rays("rays"), whole("rays_past_the_first_polygon");
    if (rays.hit())
        plugin_output::detail("%llu rays asked", static_cast<unsigned long long>(rays.count()));
    bool wentOn = false;
    const auto answer = nav::whole_ray(gameRay, query, start, from, to, filter, hit, &wentOn);
    if (wentOn && whole.hit())
        plugin_output::log("%llu rays that ended at the first polygon went on to their end, the last one %s",
                           static_cast<unsigned long long>(whole.count()), hit->t > 1.0f ? "is free" : "meets a wall");
    return answer;
}

namespace
{
bool makeStub()
{
    Bytes code{0x48, 0xb8}; // mov rax, ResourceNavRay
    for (int i = 0; i < 8; ++i)
        code.push_back(static_cast<unsigned char>(reinterpret_cast<std::uintptr_t>(&ResourceNavRay) >> (8 * i)));
    code.insert(code.end(), {0xff, 0xe0}); // jmp rax
    auto *stub = nearMemory(code.size());
    if (!stub)
        return false;
    std::memcpy(stub, code.data(), code.size());
    DWORD old = 0;
    if (!VirtualProtect(stub, code.size(), PAGE_EXECUTE_READ, &old))
        return false;
    FlushInstructionCache(GetCurrentProcess(), stub, code.size());
    for (auto &site : sites)
    {
        const auto next = image + site.offset + CALL_SIZE, target = reinterpret_cast<std::uintptr_t>(stub);
        if (!reaches(next, target))
            return false;
        const auto distance = static_cast<std::int32_t>(static_cast<std::int64_t>(target) - static_cast<std::int64_t>(next));
        site.after = site.before;
        std::memcpy(site.after.data() + 1, &distance, sizeof(distance));
    }
    return true;
}
// Puts the game's code back. The stub stays, a thread of the game may still be in it.
void restore()
{
    for (const auto &site : sites)
        if (!site.after.empty() && holds(site.offset, site.after))
            write(site.offset, site.before);
}
std::filesystem::path modulePath(HMODULE module)
{
    std::wstring file(32768, L'\0');
    file.resize(GetModuleFileNameW(module, file.data(), static_cast<DWORD>(file.size())));
    return file;
}
}

extern "C" __declspec(dllexport) bool PluginInstance_OnLoad(const char *, const char *)
{
    plugin_output::start("ResourceNpcNavRay");
    const auto program = modulePath(nullptr);
    gameRoot = program.parent_path();
    sites.clear();
    profileRow.clear();
    const auto profile = gameRoot / "platform" / std::filesystem::path(plugin_output::file()).replace_extension(L".profile");
    if (!loadProfile(profile))
    {
        fail(std::filesystem::exists(profile)
                 ? "The profile platform/" + profile.filename().string() + " is not valid, last row read: \"" +
                       profileRow + "\"; nothing changed"
                 : "The profile platform/" + profile.filename().string() + " is missing; nothing changed");
        return false;
    }
    image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    bool known = true;
    for (const auto &site : sites)
        known = plugin_output::matches(site.name, placeOf(site.offset), site.before) && known;
    if (!known)
    {
        fail("This build of the game is not the one of the profile; nothing changed");
        return false;
    }
    // The start of the function, so what the SDK and other plugins put there still runs.
    gameRay = reinterpret_cast<nav::RayFn>(image + targetOf(sites.front()));
    bool done = makeStub();
    for (std::size_t i = 0; done && i < sites.size(); ++i)
        done = write(sites[i].offset, sites[i].after);
    if (!done)
    {
        restore();
        fail("The game code could not be changed");
        return false;
    }
    for (const auto &site : sites)
        plugin_output::hook_set(site.name, placeOf(site.offset), "patch");
    plugin_output::value("ray", plugin_output::place(reinterpret_cast<const void *>(gameRay)));
    line("Rays over the navmesh go to their end");
    return true;
}
extern "C" __declspec(dllexport) bool PluginInstance_OnUnload()
{
    restore();
    plugin_output::stop();
    return true;
}
