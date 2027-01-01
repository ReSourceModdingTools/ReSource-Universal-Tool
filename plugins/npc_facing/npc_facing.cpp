// NPCs judge where they face as in Titanfall 2.
// Before an NPC uses an ability, takes a hint place or shoots on the move, the engine asks whether it faces the target.
// Titanfall 2 asks 1 shared function that looks from above: height and pitch do not count. Season 3 has a copy of it
// in each of the 3 functions and measures from the feet of the NPC to the eyes of the target, so a tall target nearby
// is always "too high" for a level body. The .profile names the instructions that add height and pitch.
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

namespace
{
using Bytes = std::vector<unsigned char>;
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

void writeLog(const std::string &message)
{
    std::ofstream(gameRoot / "platform/ResourceNpcFacing.log", std::ios::app) << message << '\n';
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
Bytes bytesOf(const std::string &text)
{
    Bytes result;
    std::istringstream input(text);
    for (std::string token; input >> token;)
        result.push_back(static_cast<unsigned char>(std::stoul(token, nullptr, 16)));
    return result;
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
            const auto name = row.find('='), before = row.find('|', name + 1), after = row.find('|', before + 1);
            if (name == std::string::npos || before == std::string::npos || after == std::string::npos)
                return false;
            Site site{std::stoull(row.substr(name + 1, before - name - 1), nullptr, 0),
                      bytesOf(row.substr(before + 1, after - before - 1)), bytesOf(row.substr(after + 1))};
            if (site.before.empty() || site.before.size() != site.after.size())
                return false;
            site.name = row.substr(first, row.find_last_not_of(" \t", name - 1) - first + 1);
            sites.push_back(std::move(site));
        }
    }
    catch (const std::exception &)
    {
        return false;
    }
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
void restore()
{
    for (const auto &site : sites)
        if (holds(site.offset, site.after))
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
    plugin_output::start("ResourceNpcFacing");
    const auto program = modulePath(nullptr);
    gameRoot = program.parent_path();
    if (_wcsicmp(program.filename().c_str(), L"r5apex.exe") != 0)
    {
        plugin_output::log("Nothing to do: this program is not the game's client");
        return true;
    }
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&loadProfile), &self);
    sites.clear();
    profileRow.clear();
    const auto profile = gameRoot / "platform" / modulePath(self).filename().replace_extension(L".profile");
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
    for (const auto &site : sites)
        if (!write(site.offset, site.after))
        {
            restore();
            fail("The game code could not be changed");
            return false;
        }
    for (const auto &site : sites)
        plugin_output::hook_set(site.name, placeOf(site.offset), "patch");
    line("NPCs judge where they face from above");
    return true;
}
extern "C" __declspec(dllexport) bool PluginInstance_OnUnload()
{
    restore();
    plugin_output::stop();
    return true;
}
