// Lets a Titan use its own weapons.
// Season 3 kept the Titan class but refuses an attack to every weapon whose owner is a Titan. Weapons that are drawn
// first (cores, sonar, rockets) therefore never start. In Titanfall 2 the class of the weapon decides, and Season 3
// still reads that class ("weaponClass" of the weapon file). At each place of the .profile the call that asks "is the
// owner a Titan" becomes a call that asks "is the owner a Titan and the weapon not one of a Titan". Owners that are no
// Titan get the same answer as before.
// Season 3 also takes the sprint button of a Titan for its dash. The "dash" places of the .profile hold the buttons that
// start a dash and get the ones without sprint.
// The client of Season 3 keeps the animation state of its own player only in third person. In first person nothing moves
// the body on, and the prediction puts an old pose back on every frame without news from the server: the shadow stands
// still as soon as the game draws more frames than the server sends. The "body" places keep that state at all times.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "foundation/plugin_output.hpp"

namespace
{
using Bytes = std::vector<unsigned char>;
constexpr std::size_t CALL_SIZE = 6; // call qword ptr [rax + disp32]
struct Site
{
    std::uintptr_t offset = 0, settings = 0, classPlace = 0, texts = 0, isTitan = 0;
    Bytes before, after, loadWeapon; // loadWeapon: mov rdx, REGISTER
    std::string name;
};
struct Change
{
    std::uintptr_t offset = 0;
    Bytes before, after;
    std::string name;
};
std::vector<Site> sites;
std::vector<Change> changes;
std::string titanClass;
std::filesystem::path gameRoot;
std::uintptr_t image = 0;
std::string profileRow; // the last one read, for the message when it is wrong
unsigned char *stubs = nullptr;

void writeLog(const std::string &message)
{
    std::ofstream(gameRoot / "platform/ResourceTitanWeaponUse.log", std::ios::app) << message << '\n';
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
std::string trim(const std::string &value)
{
    const auto first = value.find_first_not_of(" \t\r");
    return first == std::string::npos ? "" : value.substr(first, value.find_last_not_of(" \t\r") - first + 1);
}
Bytes bytesOf(const std::string &text)
{
    Bytes bytes;
    std::istringstream code(text);
    for (std::string token; code >> token;)
        bytes.push_back(static_cast<unsigned char>(std::stoul(token, nullptr, 16)));
    return bytes;
}
std::vector<std::string> fieldsOf(const std::string &row)
{
    std::vector<std::string> fields;
    std::istringstream split(row);
    for (std::string field; std::getline(split, field, '|');)
        fields.push_back(trim(field));
    return fields;
}
bool loadChange(const std::string &name, const std::string &row)
{
    const auto fields = fieldsOf(row);
    if (fields.size() != 3)
        return false;
    Change change{std::stoull(fields[0], nullptr, 0), bytesOf(fields[1]), bytesOf(fields[2])};
    if (change.before.empty() || change.before.size() != change.after.size())
        return false;
    change.name = name;
    changes.push_back(std::move(change));
    return true;
}
bool loadSite(const std::string &name, const std::string &row)
{
    // The registers a function keeps over a call; only one of them can hold the weapon here.
    static const std::map<std::string, Bytes> registers{
        {"rbx", {0x48, 0x89, 0xda}}, {"rbp", {0x48, 0x89, 0xea}}, {"rsi", {0x48, 0x89, 0xf2}},
        {"rdi", {0x48, 0x89, 0xfa}}, {"r12", {0x4c, 0x89, 0xe2}}, {"r13", {0x4c, 0x89, 0xea}},
        {"r14", {0x4c, 0x89, 0xf2}}, {"r15", {0x4c, 0x89, 0xfa}}};
    const auto fields = fieldsOf(row);
    if (fields.size() != 6 || !registers.contains(fields[2]))
        return false;
    Site site;
    site.offset = std::stoull(fields[0], nullptr, 0);
    site.before = bytesOf(fields[1]);
    if (site.before.size() < CALL_SIZE || site.before[0] != 0xff || site.before[1] != 0x90)
        return false;
    std::uint32_t slot = 0;
    std::memcpy(&slot, site.before.data() + 2, sizeof(slot));
    site.isTitan = slot;
    site.loadWeapon = registers.at(fields[2]);
    site.settings = std::stoull(fields[3], nullptr, 0);
    site.classPlace = std::stoull(fields[4], nullptr, 0);
    site.texts = std::stoull(fields[5], nullptr, 0);
    site.name = name;
    sites.push_back(std::move(site));
    return true;
}
bool loadProfile(const std::filesystem::path &path)
{
    std::ifstream input(path);
    try
    {
        for (std::string row; std::getline(input, row);)
        {
            row = trim(row);
            profileRow = row;
            if (row.empty() || row[0] == '#')
                continue;
            const auto split = row.find('=');
            if (split == std::string::npos)
                return false;
            const auto value = trim(row.substr(split + 1));
            const auto name = trim(row.substr(0, split));
            if (name == "titan_class")
                titanClass = value;
            else if (fieldsOf(value).size() == 3)
            {
                if (!loadChange(name, value))
                    return false;
            }
            else if (!loadSite(name, value))
                return false;
        }
    }
    catch (const std::exception &)
    {
        return false;
    }
    return !sites.empty() && !titanClass.empty();
}
// Takes the place of owner->IsTitan(). True refuses the attack.
bool refuses(void *owner, const unsigned char *weapon, const Site *site)
{
    static plugin_output::Counter asked("titan_attacks_asked"), refused("titan_attacks_refused");
    const auto table = *reinterpret_cast<const std::uintptr_t *>(owner);
    if (!(*reinterpret_cast<bool (**)(void *)>(table + site->isTitan))(owner))
        return false;
    asked.hit();
    const auto *settings = *reinterpret_cast<const unsigned char *const *>(weapon + site->settings);
    if (!settings)
        return true;
    const auto place = *reinterpret_cast<const std::uint16_t *>(settings + site->classPlace);
    const auto *weaponClass = reinterpret_cast<const char *>(settings + site->texts + place);
    if (_stricmp(weaponClass, titanClass.c_str()) == 0)
        return false;
    if (refused.hit())
        plugin_output::log("A Titan's attack was refused at %s: its weapon has the class \"%s\", %llu so far",
                           site->name.c_str(), weaponClass, static_cast<unsigned long long>(refused.count()));
    return true;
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
bool makeStubs()
{
    Bytes code;
    std::vector<std::size_t> starts;
    auto pointer = [&](std::uint64_t value) {
        for (int i = 0; i < 8; ++i)
            code.push_back(static_cast<unsigned char>(value >> (8 * i)));
    };
    for (const auto &site : sites)
    {
        starts.push_back(code.size());
        code.insert(code.end(), site.loadWeapon.begin(), site.loadWeapon.end());
        code.insert(code.end(), {0x49, 0xb8}); // mov r8, site
        pointer(reinterpret_cast<std::uintptr_t>(&site));
        code.insert(code.end(), {0x48, 0xb8}); // mov rax, refuses
        pointer(reinterpret_cast<std::uintptr_t>(&refuses));
        code.insert(code.end(), {0xff, 0xe0}); // jmp rax
    }
    stubs = nearMemory(code.size());
    if (!stubs)
        return false;
    std::memcpy(stubs, code.data(), code.size());
    DWORD old = 0;
    if (!VirtualProtect(stubs, code.size(), PAGE_EXECUTE_READ, &old))
        return false;
    FlushInstructionCache(GetCurrentProcess(), stubs, code.size());
    for (std::size_t i = 0; i < sites.size(); ++i)
    {
        const auto next = image + sites[i].offset + 5, target = reinterpret_cast<std::uintptr_t>(stubs + starts[i]);
        if (!reaches(next, target))
            return false;
        const auto distance = static_cast<std::int32_t>(static_cast<std::int64_t>(target) - static_cast<std::int64_t>(next));
        sites[i].after = sites[i].before;
        sites[i].after[0] = 0xe8; // call rel32, nop
        std::memcpy(sites[i].after.data() + 1, &distance, sizeof(distance));
        sites[i].after[5] = 0x90;
    }
    return true;
}
// Puts the game's code back. The stubs stay, a thread of the game may still be in one.
void restore()
{
    for (const auto &site : sites)
        if (!site.after.empty() && holds(site.offset, site.after))
            write(site.offset, site.before);
    for (const auto &change : changes)
        if (holds(change.offset, change.after))
            write(change.offset, change.before);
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
    plugin_output::start("ResourceTitanWeaponUse");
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
    changes.clear();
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
    for (const auto &change : changes)
        known = plugin_output::matches(change.name, placeOf(change.offset), change.before) && known;
    if (!known)
    {
        fail("This build of the game is not the one of the profile; nothing changed");
        return false;
    }
    bool done = makeStubs();
    for (std::size_t i = 0; done && i < sites.size(); ++i)
        done = write(sites[i].offset, sites[i].after);
    for (std::size_t i = 0; done && i < changes.size(); ++i)
        done = write(changes[i].offset, changes[i].after);
    if (!done)
    {
        restore();
        fail("The game code could not be changed");
        return false;
    }
    for (const auto &site : sites)
        plugin_output::hook_set(site.name, placeOf(site.offset), "patch");
    for (const auto &change : changes)
        plugin_output::hook_set(change.name, placeOf(change.offset), "patch");
    plugin_output::value("titan_class", titanClass);
    line("Titans can use their own weapons; " + std::to_string(changes.size()) + " other places changed");
    return true;
}
extern "C" __declspec(dllexport) bool PluginInstance_OnUnload()
{
    restore();
    plugin_output::stop();
    return true;
}
