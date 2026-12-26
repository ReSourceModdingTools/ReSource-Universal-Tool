// Lets a Titan use the weapons it carries.
// Season 3 kept the Titan class but refuses an attack to every weapon whose owner is a Titan. Weapons that are drawn
// first (cores, sonar, rockets) therefore never start. The places and their bytes are in the .profile next to the
// plugin's settings, so another build of the game needs another profile and no other plugin.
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

namespace
{
using Bytes = std::vector<unsigned char>;
struct Patch
{
    std::uintptr_t offset = 0;
    Bytes before, after;
};
std::vector<Patch> patches;
std::filesystem::path gameRoot;
std::uintptr_t image = 0;
bool applied = false;

void line(const std::string &message)
{
    std::ofstream(gameRoot / "platform/ResourceTitanWeaponUse.log", std::ios::app) << message << '\n';
}
bool bytes(const std::string &text, Bytes &out)
{
    std::istringstream stream(text);
    for (std::string token; stream >> token;)
    {
        if (token.size() != 2 || token.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
            return false;
        out.push_back(static_cast<unsigned char>(std::stoul(token, nullptr, 16)));
    }
    return !out.empty();
}
bool loadProfile(const std::filesystem::path &path)
{
    std::ifstream input(path);
    for (std::string row; std::getline(input, row);)
    {
        const auto first = row.find_first_not_of(" \t\r");
        if (first == std::string::npos || row[first] == '#')
            continue;
        const auto split = row.find('=');
        if (split == std::string::npos)
            return false;
        std::istringstream fields(row.substr(split + 1));
        std::string offset, before, after;
        std::getline(fields, offset, '|');
        std::getline(fields, before, '|');
        std::getline(fields, after);
        Patch patch;
        try
        {
            patch.offset = static_cast<std::uintptr_t>(std::stoull(offset, nullptr, 0));
        }
        catch (const std::exception &)
        {
            return false;
        }
        if (!bytes(before, patch.before) || !bytes(after, patch.after) || patch.before.size() != patch.after.size())
            return false;
        patches.push_back(std::move(patch));
    }
    return !patches.empty();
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
// Puts back every place that holds our bytes.
void restore()
{
    for (const auto &patch : patches)
        if (holds(patch.offset, patch.after))
            write(patch.offset, patch.before);
    applied = false;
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
    const auto program = modulePath(nullptr);
    gameRoot = program.parent_path();
    if (_wcsicmp(program.filename().c_str(), L"r5apex.exe") != 0)
        return true;
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&loadProfile), &self);
    patches.clear();
    if (!loadProfile(gameRoot / "platform" / modulePath(self).filename().replace_extension(L".profile")))
    {
        line("Missing or invalid profile; nothing changed");
        return false;
    }
    image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    for (const auto &patch : patches)
        if (!holds(patch.offset, patch.before))
        {
            line("This build of the game is not the one of the profile; nothing changed");
            return false;
        }
    for (const auto &patch : patches)
        if (!write(patch.offset, patch.after))
        {
            restore();
            line("The game code could not be changed");
            return false;
        }
    applied = true;
    line("Titans can use the weapons they carry");
    return true;
}
extern "C" __declspec(dllexport) bool PluginInstance_OnUnload()
{
    if (applied)
        restore();
    return true;
}
