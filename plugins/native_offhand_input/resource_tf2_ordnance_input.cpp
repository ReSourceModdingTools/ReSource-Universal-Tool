#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "foundation/plugin_mods.hpp"
#include <windows.h>
#include <detours.h>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace
{
// Mods, layouts and image offsets are data: platform/<dll stem>.profile (key=value).
// KeyEvent mirrors SDK engine/keys.h.
struct KeyEvent
{
    const char *command;
    int button;
    bool down;
};
static_assert(offsetof(KeyEvent, button) == 8 && offsetof(KeyEvent, down) == 12);
using Dispatch = bool (*)(const KeyEvent &);
Dispatch originalDispatch = nullptr;
std::uintptr_t image = 0;
std::vector<bool> held, consumed, thirdHeld;
std::filesystem::path gameRoot;
struct Profile
{
    std::set<std::string> weaponMods;
    std::uintptr_t keyDispatch = 0, classNameGetter = 0, entityList = 0, entityStride = 0, localPlayerHandle = 0,
                   offhand0Handle = 0, offhand1Handle = 0, thirdWeaponHandle = 0, weaponClassName = 0, weaponClassNameBytes = 0;
    std::vector<unsigned char> verifyKeyDispatch, verifyClassNameGetter;
    std::size_t heldButtonCount = 0;
} profile;
std::set<std::string> weaponClasses;

std::string trim(const std::string &value)
{
    const auto first = value.find_first_not_of(" \t\r");
    if (first == std::string::npos)
        return {};
    return value.substr(first, value.find_last_not_of(" \t\r") - first + 1);
}
bool loadProfile(const std::filesystem::path &path)
{
    std::ifstream input(path);
    if (!input)
        return false;
    std::map<std::string, std::string> values;
    for (std::string row; std::getline(input, row);)
    {
        row = trim(row);
        if (row.empty() || row[0] == '#')
            continue;
        const auto split = row.find('=');
        if (split == std::string::npos)
            return false;
        values[trim(row.substr(0, split))] = trim(row.substr(split + 1));
    }
    try
    {
        auto number = [&](const char *key) {
            return static_cast<std::uintptr_t>(std::stoull(values.at(key), nullptr, 0));
        };
        auto bytes = [&](const char *key) {
            std::vector<unsigned char> result;
            std::istringstream stream(values.at(key));
            for (std::string token; stream >> token;)
                result.push_back(static_cast<unsigned char>(std::stoul(token, nullptr, 16)));
            return result;
        };
        std::istringstream mods(values.at("weapon_mods"));
        for (std::string id; mods >> id;)
            profile.weaponMods.insert(modfiles::lower(id));
        profile.keyDispatch = number("key_dispatch");
        profile.classNameGetter = number("class_name_getter");
        profile.entityList = number("entity_list");
        profile.entityStride = number("entity_list_stride");
        profile.localPlayerHandle = number("local_player_handle");
        profile.offhand0Handle = number("offhand0_handle");
        profile.offhand1Handle = number("offhand1_handle");
        profile.thirdWeaponHandle = number("third_weapon_handle");
        profile.weaponClassName = number("weapon_class_name");
        profile.weaponClassNameBytes = number("weapon_class_name_bytes");
        profile.heldButtonCount = number("held_button_count");
        profile.verifyKeyDispatch = bytes("verify_key_dispatch");
        profile.verifyClassNameGetter = bytes("verify_class_name_getter");
    }
    catch (const std::exception &)
    {
        return false;
    }
    return !profile.weaponMods.empty() && !profile.verifyKeyDispatch.empty() && !profile.verifyClassNameGetter.empty() &&
           profile.weaponClassNameBytes > 1 && profile.heldButtonCount > 0 && profile.entityStride > 0;
}

template <class T> bool read(std::uintptr_t address, T &value)
{
    SIZE_T copied = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void *>(address), &value, sizeof(value),
                             &copied) &&
           copied == sizeof(value);
}
bool readBytes(std::uintptr_t address, void *out, std::size_t size)
{
    SIZE_T copied = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void *>(address), out, size, &copied) &&
           copied == size;
}
void line(const char *message)
{
    std::ofstream(gameRoot / "platform/ResourceTitanfallOrdnanceInput.log", std::ios::app) << message << '\n';
}
std::uintptr_t resolve(std::uint32_t handle)
{
    if (handle == 0xffffffffu)
        return 0;
    const auto entry = image + profile.entityList + (handle & 0xffffu) * profile.entityStride;
    std::uint32_t serial = 0;
    std::uintptr_t entity = 0;
    if (!read(entry + 8, serial) || serial != (handle >> 16) || !read(entry, entity))
        return 0;
    return entity;
}
std::uintptr_t localPlayer()
{
    std::uint32_t local = 0xffffffffu;
    return read(image + profile.localPlayerHandle, local) ? resolve(local) : 0;
}
std::uintptr_t heldWeapon(std::uintptr_t player, std::uintptr_t slot)
{
    std::uint32_t handle = 0xffffffffu;
    return player && read(player + slot, handle) ? resolve(handle) : 0;
}
// The weapon in this slot comes from one of the mods of the profile.
bool isPorted(std::uintptr_t player, std::uintptr_t slot)
{
    const auto weapon = heldWeapon(player, slot);
    if (!weapon)
        return false;
    std::string name(profile.weaponClassNameBytes, '\0');
    if (!readBytes(weapon + profile.weaponClassName, name.data(), name.size()))
        return false;
    name.back() = '\0';
    return weaponClasses.contains(modfiles::lower(name.c_str()));
}
// Titanfall 2 has the anti-Titan weapon on the second weapon key. Season 3 selects that slot with the ordnance key.
bool hasThirdWeapon()
{
    const auto player = localPlayer();
    return heldWeapon(player, profile.thirdWeaponHandle) &&
           (isPorted(player, profile.offhand0Handle) || isPorted(player, profile.offhand1Handle));
}
bool send(const KeyEvent &event, const char *command)
{
    KeyEvent native = event;
    native.command = command;
    return originalDispatch(native);
}
bool dispatch(const KeyEvent &event)
{
    if (event.button < 0 || static_cast<std::size_t>(event.button) >= held.size())
        return originalDispatch(event);
    // A routed press gets its release even when equipment, player or mode changed while the key was held.
    if (!event.down && held[event.button])
    {
        held[event.button] = false;
        return send(event, "+offhand0");
    }
    // Key repeat must not press again.
    if (event.down && held[event.button])
        return consumed[event.button];
    if (!event.down && thirdHeld[event.button])
    {
        thirdHeld[event.button] = false;
        return send(event, "weaponSelectOrdnance");
    }
    if (event.down && event.command)
    {
        if (_stricmp(event.command, "weaponSelectOrdnance") == 0 && isPorted(localPlayer(), profile.offhand0Handle))
        {
            held[event.button] = true;
            return consumed[event.button] = send(event, "+offhand0");
        }
        if (_stricmp(event.command, "weaponSelectPrimary2") == 0 && hasThirdWeapon())
        {
            thirdHeld[event.button] = true;
            return send(event, "weaponSelectOrdnance");
        }
    }
    return originalDispatch(event);
}
bool matches(std::uintptr_t rva, const std::vector<unsigned char> &expected)
{
    std::vector<unsigned char> actual(expected.size());
    return readBytes(image + rva, actual.data(), actual.size()) && actual == expected;
}
bool supportedImage()
{
    // Fail closed on another game build before touching executable code.
    return matches(profile.keyDispatch, profile.verifyKeyDispatch) &&
           matches(profile.classNameGetter, profile.verifyClassNameGetter);
}
std::filesystem::path modulePath()
{
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&modulePath), &self);
    std::wstring file(32768, L'\0');
    file.resize(GetModuleFileNameW(self, file.data(), static_cast<DWORD>(file.size())));
    return file;
}
}

extern "C" __declspec(dllexport) bool PluginInstance_OnLoad(const char *, const char *)
{
    std::wstring file(32768, L'\0');
    file.resize(GetModuleFileNameW(nullptr, file.data(), static_cast<DWORD>(file.size())));
    if (file.empty())
        return false;
    gameRoot = std::filesystem::path(file).parent_path();
    if (_wcsicmp(std::filesystem::path(file).filename().c_str(), L"r5apex.exe") != 0)
        return true;
    const auto self = modulePath();
    if (!loadProfile(gameRoot / "platform" / self.filename().replace_extension(L".profile")))
    {
        line("Missing or invalid native input profile; no hook installed");
        return false;
    }
    for (const auto &mod : modfiles::findRoots(gameRoot, {}, [](const std::string &text) { line(text.c_str()); }))
    {
        if (!mod.mod || !profile.weaponMods.contains(modfiles::lower(mod.id)))
            continue;
        std::error_code error;
        for (const auto &entry : std::filesystem::directory_iterator(mod.path / "scripts/weapons", error))
            if (entry.is_regular_file() && entry.path().extension() == ".txt")
                weaponClasses.insert(modfiles::lower(modfiles::text(entry.path().stem())));
    }
    if (weaponClasses.empty())
    {
        line("No enabled mod of the profile has weapon configs; no hook installed");
        return true;
    }
    held.assign(profile.heldButtonCount, false);
    consumed = thirdHeld = held;
    image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    if (!supportedImage())
    {
        line("Unsupported native input profile; no hook installed");
        return false;
    }
    originalDispatch = reinterpret_cast<Dispatch>(image + profile.keyDispatch);
    if (DetourTransactionBegin() != NO_ERROR)
        return false;
    DetourUpdateThread(GetCurrentThread());
    if (DetourAttach(reinterpret_cast<PVOID *>(&originalDispatch), dispatch) != NO_ERROR)
    {
        DetourTransactionAbort();
        originalDispatch = nullptr; // no hook: OnUnload must not detach or replay releases
        return false;
    }
    if (DetourTransactionCommit() != NO_ERROR)
    {
        originalDispatch = nullptr;
        return false;
    }
    line("The ordnance key throws ported ordnance; bindings unchanged");
    return true;
}
extern "C" __declspec(dllexport) bool PluginInstance_OnUnload()
{
    if (!originalDispatch)
        return true;
    for (std::size_t button = 0; button < held.size(); ++button)
        if (held[button])
        {
            const KeyEvent release{"+offhand0", static_cast<int>(button), false};
            originalDispatch(release);
            held[button] = false;
        }
    if (DetourTransactionBegin() != NO_ERROR)
        return false;
    DetourUpdateThread(GetCurrentThread());
    DetourDetach(reinterpret_cast<PVOID *>(&originalDispatch), dispatch);
    return DetourTransactionCommit() == NO_ERROR;
}
