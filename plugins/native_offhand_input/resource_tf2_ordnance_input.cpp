#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "foundation/mod_packages.hpp"
#include "foundation/plugin_mods.hpp"
#include "foundation/plugin_output.hpp"
#include "foundation/game_code.hpp"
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
                   offhand0Handle = 0, offhand1Handle = 0, thirdWeaponHandle = 0, weaponClassName = 0, weaponClassNameBytes = 0,
                   weaponTypeFlags = 0, grenadeTypeFlag = 0;
    std::uintptr_t thirdWeaponSlot = 0;
    std::uintptr_t selectSlot = 0;
    std::uintptr_t selectBlocked = 0;
    std::uintptr_t selectMode = 0;
    std::uintptr_t selectModeBlocked = 0;
    std::uintptr_t selectLocked = 0;
    std::uintptr_t selectUnchecked = 0;
    std::uintptr_t selectState = 0;
    std::uintptr_t selectStateKept = 0;
    std::uintptr_t input = 0;
    std::uintptr_t inputSelectSlot = 0;
    std::uintptr_t inputSelectDone = 0;
    std::vector<unsigned char> verifySelectSlot;
    std::vector<unsigned char> verifyKeyDispatch, verifyClassNameGetter;
    std::size_t heldButtonCount = 0;
} profile;
std::set<std::string> weaponClasses;
std::string profileProblem;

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
    {
        profileProblem = "the file is missing";
        return false;
    }
    std::map<std::string, std::string> values;
    for (std::string row; std::getline(input, row);)
    {
        row = trim(row);
        if (row.empty() || row[0] == '#')
            continue;
        const auto split = row.find('=');
        if (split == std::string::npos)
        {
            profileProblem = "this row has no = sign: " + row;
            return false;
        }
        values[trim(row.substr(0, split))] = trim(row.substr(split + 1));
    }
    try
    {
        auto number = [&](const char *key) {
            profileProblem = std::string("no valid value for ") + key;
            return static_cast<std::uintptr_t>(std::stoull(values.at(key), nullptr, 0));
        };
        auto bytes = [&](const char *key) {
            profileProblem = std::string("no valid value for ") + key;
            std::vector<unsigned char> result;
            std::istringstream stream(values.at(key));
            for (std::string token; stream >> token;)
                result.push_back(static_cast<unsigned char>(std::stoul(token, nullptr, 16)));
            return result;
        };
        std::istringstream mods(values["weapon_mods"]);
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
        profile.weaponTypeFlags = number("weapon_type_flags");
        profile.grenadeTypeFlag = number("grenade_type_flag");
        profile.thirdWeaponSlot = number("third_weapon_slot");
        profile.selectSlot = number("select_slot");
        profile.selectBlocked = number("select_blocked");
        profile.selectMode = number("select_mode");
        profile.selectModeBlocked = number("select_mode_blocked");
        profile.selectLocked = number("select_locked");
        profile.selectUnchecked = number("select_unchecked");
        profile.selectState = number("select_state");
        profile.selectStateKept = number("select_state_kept");
        profile.input = number("input");
        profile.inputSelectSlot = number("input_select_slot");
        profile.inputSelectDone = number("input_select_done");
        profile.verifySelectSlot = bytes("verify_select_slot");
        profile.heldButtonCount = number("held_button_count");
        profile.verifyKeyDispatch = bytes("verify_key_dispatch");
        profile.verifyClassNameGetter = bytes("verify_class_name_getter");
    }
    catch (const std::exception &)
    {
        return false;
    }
    profileProblem = "a list is empty or a size is 0";
    return !profile.verifyKeyDispatch.empty() && !profile.verifyClassNameGetter.empty() &&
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
void writeLog(const std::string &message)
{
    std::ofstream(plugin_output::own_file(gameRoot / "platform/ResourceTitanfallOrdnanceInput.log"), std::ios::app) << message << '\n';
}
void line(const std::string &message)
{
    writeLog(message);
    plugin_output::report(message);
}
bool fail(const std::string &message)
{
    writeLog(message);
    plugin_output::say(plugin_output::Level::warn, message);
    return false;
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
// Titanfall 2 has the anti-Titan weapon on the key after the 2 main weapons. Season 3 has no key that selects
// this slot: weaponSelectPrimary2 asks for slot 2, and weaponSelectOrdnance only finds weapons whose weaponType is
// anti_titan, which Titanfall 2's launchers are not.
// What is in the slot decides, whatever mod it comes from and whatever else the player carries. The grenades that
// Season 3 keeps in the same slot stay on the ordnance key.
bool hasThirdWeapon()
{
    const auto weapon = heldWeapon(localPlayer(), profile.thirdWeaponHandle);
    std::uint32_t flags = 0;
    return weapon && read(weapon + profile.weaponTypeFlags, flags) && !(flags & profile.grenadeTypeFlag);
}
// The same steps as the game's own weaponSelectPrimary2, with the slot of the third weapon.
void selectThirdWeapon()
{
    const auto player = localPlayer();
    std::uint8_t locked = 0, checked = 0;
    std::uint32_t state = 0;
    if (!player || !read(player + profile.selectLocked, locked) || !read(player + profile.selectUnchecked, checked) ||
        !read(player + profile.selectState, state))
        return;
    const auto asks = [&](std::uintptr_t rva) {
        return reinterpret_cast<unsigned char (*)(std::uintptr_t)>(image + rva)(player);
    };
    if (asks(profile.selectBlocked) || locked == 1 || (!checked && asks(profile.selectMode) == profile.selectModeBlocked))
        return;
    const auto input = image + profile.input;
    const auto table = *reinterpret_cast<std::uintptr_t *>(input);
    const auto method = [&](std::uintptr_t offset) { return *reinterpret_cast<std::uintptr_t *>(table + offset); };
    reinterpret_cast<void (*)(std::uintptr_t, int, int)>(method(profile.inputSelectSlot))(
        input, 0, static_cast<int>(profile.thirdWeaponSlot));
    if (state != profile.selectStateKept)
        reinterpret_cast<void (*)(std::uintptr_t)>(method(profile.inputSelectDone))(input);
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
    if (event.down && thirdHeld[event.button])
        return true;
    // Key repeat must not press again.
    if (event.down && held[event.button])
        return consumed[event.button];
    if (!event.down && thirdHeld[event.button])
    {
        thirdHeld[event.button] = false;
        return true;
    }
    if (event.down && event.command)
    {
        if (_stricmp(event.command, "weaponSelectOrdnance") == 0 && isPorted(localPlayer(), profile.offhand0Handle))
        {
            held[event.button] = true;
            static plugin_output::Counter thrown("ordnance_presses");
            if (thrown.hit())
                plugin_output::log("The ordnance key throws ported ordnance, %llu presses so far",
                                   static_cast<unsigned long long>(thrown.count()));
            return consumed[event.button] = send(event, "+offhand0");
        }
        if (_stricmp(event.command, "weaponSelectPrimary2") == 0 && hasThirdWeapon())
        {
            thirdHeld[event.button] = true;
            static plugin_output::Counter drawn("third_weapon_presses");
            if (drawn.hit())
                plugin_output::log("The second weapon key draws the third weapon, %llu presses so far",
                                   static_cast<unsigned long long>(drawn.count()));
            selectThirdWeapon();
            return true;
        }
    }
    return originalDispatch(event);
}
bool supportedImage()
{
    // Fail closed on another game build before touching executable code.
    const auto at = [](std::uintptr_t rva) { return reinterpret_cast<const void *>(image + rva); };
    const bool keys =
        plugin_output::matches("key_dispatch", at(profile.keyDispatch), profile.verifyKeyDispatch, "hook");
    const bool select =
        plugin_output::matches("select_slot", at(profile.selectSlot), profile.verifySelectSlot, "address");
    return plugin_output::matches("class_name_getter", at(profile.classNameGetter), profile.verifyClassNameGetter,
                                  "address") &&
           keys && select;
}
}

extern "C" __declspec(dllexport) bool PluginInstance_OnLoad(const char *, const char *)
{
    plugin_output::start("ResourceTitanfallOrdnanceInput");
    std::wstring file(32768, L'\0');
    file.resize(GetModuleFileNameW(nullptr, file.data(), static_cast<DWORD>(file.size())));
    if (file.empty())
    {
        plugin_output::warn("Not started: Windows does not tell the path of the game");
        return false;
    }
    gameRoot = std::filesystem::path(file).parent_path();
    if (!game_code::draws())
    {
        plugin_output::not_needed("a dedicated server has no input of its own");
        return false;
    }
    if (!loadProfile(gameRoot / "platform" / std::filesystem::path(plugin_output::file()).replace_extension(L".profile")))
        return fail("Missing or invalid native input profile; no hook installed: " + profileProblem);
    const auto say = [](const std::string &text) { line(text); };
    const auto mods = modfiles::findRoots(gameRoot, {}, say);
    std::vector<std::filesystem::path> folders;
    for (const auto &mod : mods)
        folders.push_back(mod.path);
    weaponClasses = mod_packages::readWords(folders, "ordnanceWeapons", say);
    plugin_output::value("weapon_classes_named_by_mods", std::to_string(weaponClasses.size()));
    for (const auto &mod : mods)
    {
        if (!mod.mod || !profile.weaponMods.contains(modfiles::lower(mod.id)))
            continue;
        std::error_code error;
        for (const auto &entry : std::filesystem::directory_iterator(mod.path / "scripts/weapons", error))
            if (entry.is_regular_file() && entry.path().extension() == ".txt")
                weaponClasses.insert(modfiles::lower(modfiles::text(entry.path().stem())));
    }
    plugin_output::value("weapon_mods", std::to_string(profile.weaponMods.size()));
    plugin_output::value("weapon_classes", std::to_string(weaponClasses.size()));
    if (weaponClasses.empty())
        line("No enabled mod has ordnance for the ordnance key; the key of the third weapon works without it");
    held.assign(profile.heldButtonCount, false);
    consumed = thirdHeld = held;
    image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    if (!supportedImage())
        return fail("Unsupported native input profile; no hook installed");
    originalDispatch = reinterpret_cast<Dispatch>(image + profile.keyDispatch);
    const auto *const place = reinterpret_cast<const void *>(originalDispatch);
    LONG error = DetourTransactionBegin();
    if (error == NO_ERROR)
    {
        DetourUpdateThread(GetCurrentThread());
        error = DetourAttach(reinterpret_cast<PVOID *>(&originalDispatch), dispatch);
        if (error == NO_ERROR)
            error = DetourTransactionCommit();
        else
            DetourTransactionAbort();
    }
    if (error != NO_ERROR)
    {
        originalDispatch = nullptr; // no hook: OnUnload must not detach or replay releases
        plugin_output::hook_failed("key_dispatch", place, "Detours error " + std::to_string(error));
        return fail("The keys of the game could not be hooked");
    }
    plugin_output::hook_set("key_dispatch", place);
    line("The ordnance key throws ported ordnance of " + std::to_string(weaponClasses.size()) +
         " weapon classes; bindings unchanged");
    return true;
}
extern "C" __declspec(dllexport) bool PluginInstance_OnUnload()
{
    if (!originalDispatch)
    {
        plugin_output::stop();
        return true;
    }
    for (std::size_t button = 0; button < held.size(); ++button)
        if (held[button])
        {
            const KeyEvent release{"+offhand0", static_cast<int>(button), false};
            originalDispatch(release);
            held[button] = false;
        }
    plugin_output::stop();
    if (DetourTransactionBegin() != NO_ERROR)
        return false;
    DetourUpdateThread(GetCurrentThread());
    DetourDetach(reinterpret_cast<PVOID *>(&originalDispatch), dispatch);
    return DetourTransactionCommit() == NO_ERROR;
}
