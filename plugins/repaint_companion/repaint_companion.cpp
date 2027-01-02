// RePaintCompanion: the camos of the mods are in the game's camo list, so SetCamo works with them on any model.
// The game reads texture_list/camo_skins.rpak once at start, before the packages of mods load. When a level's scripts
// start, this plugin builds 1 list from the game's own and from the list of every loaded package that carries one,
// named texture_list/camo_skins/<package>.rpak, and gives it to server and client. Nothing changes without such a list.
// Scripts get a camo's number with RePaintCompanion_GetCamoIndex. Writes platform/ResourceRePaintCompanion.log.
// The number has 16 bits on the network instead of 10. A client decodes with the widths of the server: the engine sends
// its tables to every client whose own table file does not match, and a demo or another server uses that file as before.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <detours.h>
#include <atomic>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include "camo_list.hpp"
#include "foundation/guid.hpp"
#include "foundation/plugin_mods.hpp"
#include "foundation/plugin_host.hpp"
#include "foundation/plugin_output.hpp"

namespace
{
namespace fs = std::filesystem;
using namespace repaint_companion;

// ---- The SDK, as much of it as this plugin uses ----

// How the game describes a native function to a script VM.
struct NativeBinding
{
    const char *scriptName, *nativeName, *help, *returns, *parameters;
    bool checkParameters = false, variadic = false;
    std::int32_t devLevel = 0;
    const char *codeHook = nullptr;
    std::int32_t codeHookFlags = 0, returnType = 0x21; // told by `returns`
    std::uint64_t parameterTypes[4] = {};             // a vector the game fills from `parameters`
    void *function = nullptr;
};
static_assert(sizeof(NativeBinding) == 0x68 && offsetof(NativeBinding, function) == 0x60);
// VSquirrelVMBridge001. The order of the functions is the interface.
struct Scripts
{
    virtual long RegisterFunction(void *vm, NativeBinding *binding, const bool useTypeCompiler) = 0;
    virtual long RegisterConstant(void *vm, const char *name, const long value) = 0;
    virtual int ExecuteFunction(void *, void *, const void *, unsigned, void *, void *) = 0;
    virtual bool ExecuteCodeCallback(void *, const char *) = 0;
    virtual bool Run(void *, const char *) = 0;
    virtual long StackGetBool(void *, const long, unsigned long *) = 0;
    virtual long StackGetInteger(void *, const long, long *) = 0;
    virtual long StackGetFloat(void *, const long, float *) = 0;
    virtual long StackGetVector(void *, const long, const float **) = 0;
    virtual long StackGetThread(void *, const long, void **) = 0;
    virtual long StackGetString(void *stack, const long at, const char **out) = 0;
    virtual long StackGetObject(void *, const long, void *) = 0;
    virtual void StackPushBool(void *, const unsigned long) = 0;
    virtual void StackPushInteger(void *stack, const long value) = 0;

  protected:
    ~Scripts() = default;
};
plugin::PluginSystem *pluginSystem = nullptr;
Scripts *scripts = nullptr;

// ---- Log ----

fs::path logPath;
std::mutex logMutex;
ULONGLONG started = 0;
void log(const std::string &message) noexcept
{
    try
    {
        const std::lock_guard lock(logMutex);
        static std::ofstream out(plugin_output::own_file(logPath), std::ios::trunc);
        out << "ms=" << GetTickCount64() - started << ' ' << message << '\n';
        out.flush();
        plugin_output::report(message);
    }
    catch (...)
    {
        plugin_output::warn("The log file could not be written");
    }
}
// For what a player has to know.
void warn(const std::string &message) noexcept
{
    log(message);
}

// ---- Engine memory ----

// Another thread can free engine memory at any time; a failed copy is an answer, not a fault.
bool guardedCopy(void *to, const void *from, std::size_t size) noexcept
{
    __try
    {
        std::memcpy(to, from, size);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}
template <class T> std::optional<T> peek(std::uint64_t address)
{
    T value{};
    return address && guardedCopy(&value, reinterpret_cast<const void *>(address), sizeof(value))
               ? std::optional<T>(value)
               : std::nullopt;
}
std::string peekString(std::uint64_t address)
{
    std::string out;
    for (auto c = peek<char>(address); c && *c; c = peek<char>(++address))
        out += *c;
    return out;
}

// ---- Loaded packages and their assets ----

std::map<std::string_view, std::uint64_t> at; // pattern name to address in this process
constexpr std::uint32_t textureType = 0x72747874; // "txtr"
std::uint64_t target(const char *pattern, int operand, int end)
{
    // Read when it is needed: a capacity plugin may have moved a table by rewriting the operand.
    const auto address = at.at(pattern);
    return address + end + peek<std::int32_t>(address + operand).value_or(0);
}
std::uint32_t typeSlot(std::uint32_t type)
{
    return ((type * 0x1020601u) >> 24) & 0x3f;
}
struct Slots
{
    std::uint64_t first = target("pak slots", 19, 23);
    std::uint32_t mask = peek<std::uint32_t>(at.at("pak slots") + 5).value_or(0),
                  stride = peek<std::uint32_t>(at.at("pak slots") + 12).value_or(0);
    std::uint64_t operator[](std::uint32_t slot) const { return first + std::uint64_t(slot & mask) * stride; }
    // The handle of the package in the slot, when it is loaded.
    std::optional<std::int32_t> loaded(std::uint32_t slot) const
    {
        const auto handle = peek<std::int32_t>((*this)[slot]);
        const auto status = peek<std::uint32_t>((*this)[slot] + 4);
        return handle && status && *status == loadedStatus ? handle : std::nullopt;
    }
};
// The header of an asset that a loaded package holds, 0 when there is none. Packages can hold the same asset: the
// engine keeps 1 header for all of them, at the same address until the last one goes. `leaving` does not count.
std::uint64_t findAsset(const Slots &slots, std::uint64_t guid, std::uint32_t type,
                        std::optional<std::int32_t> leaving = std::nullopt)
{
    const auto registry = target("asset lookup", 5, 9);
    const auto mask = peek<std::uint32_t>(at.at("asset lookup") + 11).value_or(0);
    const auto tracker = peek<std::int32_t>(at.at("asset tracker") + 5);
    for (std::uint64_t i = 0; tracker && i <= mask; ++i)
    {
        const auto entry = registry + 0x1000 + ((guid + i) & mask) * 0x20;
        const auto key = peek<std::uint64_t>(entry);
        if (!key || !*key)
            break;
        if (*key != guid)
            continue;
        const auto header = peek<std::uint64_t>(entry + 0x10).value_or(0);
        // 1 record per package that holds the asset, each with the index of the next.
        for (auto index = peek<std::int32_t>(entry + 8); header && index && *index != -1;)
        {
            const auto record = reinterpret_cast<std::uint64_t>(GetModuleHandleW(nullptr)) + std::int64_t(*tracker) -
                                0x10 + std::uint32_t(*index) * 0x18ull;
            const auto slot = peek<std::uint32_t>(record + 0xc);
            const auto kind = peek<std::uint8_t>(record + 0x10);
            if (!slot || !kind || *kind != typeSlot(type))
                break;
            if (const auto owner = slots.loaded(*slot); owner && owner != leaving)
                return header;
            index = peek<std::int32_t>(record + 8);
        }
        break;
    }
    return 0;
}
struct NativeHeader
{
    std::uint64_t textures = 0, names = 0, count = 0;
};
// A list in engine memory. A package for servers has the names only, so a texture is found by its name.
std::vector<Texture> readList(std::uint64_t header)
{
    std::vector<Texture> out;
    const auto list = peek<NativeHeader>(header);
    for (std::uint64_t i = 0; list && i < list->count; ++i)
    {
        const auto name = peek<std::uint64_t>(list->names + i * 8);
        if (!name)
            break;
        Texture texture{peekString(*name)};
        texture.guid = rsr::string_to_guid(texturePath(texture.name));
        if (list->textures)
            texture.asset = peek<std::uint64_t>(list->textures + i * 8).value_or(0);
        out.push_back(std::move(texture));
    }
    return out;
}

// ---- The merged list ----

std::mutex listMutex;
std::atomic<bool> stopping = false;
bool levelRuns = false; // server scripts started, and no client scripts since
std::uint64_t gameList = 0;
Merged current;
std::vector<std::unique_ptr<Native>> published; // the last is in use; a draw may still read the one before
std::set<std::string> told;
std::uint64_t seenPackages = 0;
std::atomic<std::size_t> room = limit; // how many numbers the network can carry
std::atomic<bool> modCamos = false;    // the list has numbers the game alone does not have

std::uint64_t *listPointer(const char *pattern)
{
    return reinterpret_cast<std::uint64_t *>(target(pattern, 11, 15));
}
// What is loaded, as 1 number.
std::uint64_t packages(const Slots &slots)
{
    std::uint64_t sum = 14695981039346656037ull;
    for (std::uint32_t i = 0; i <= slots.mask; ++i)
        sum = (sum ^ std::uint32_t(slots.loaded(i).value_or(-1))) * 1099511628211ull;
    return sum;
}

// A model drawn on its own keeps the pattern of the model before it when it has no camo: SetupDrawModel leaves out the
// bind at -1, unlike the batched draw, which binds nothing. Without the jump it binds list[-1], and that is empty.
void bindEmptyCamo()
{
    constexpr std::uint8_t jump[2]{0x74, 0x1a}, nothing[2]{0x66, 0x90};
    const auto address = reinterpret_cast<std::uint8_t *>(at.at("model draw") + 7);
    if (std::memcmp(address, nothing, 2) == 0)
        return;
    DWORD before = 0;
    if (!plugin_output::matches("model draw without camo", address, {jump[0], jump[1]}) || !VirtualProtect(address, 2, PAGE_EXECUTE_READWRITE, &before))
        return warn("FAIL a model without a camo can show the camo of the model drawn before it: the draw code could "
                    "not be changed");
    std::uint16_t code = 0;
    std::memcpy(&code, nothing, 2);
    InterlockedExchange16(reinterpret_cast<volatile SHORT *>(address), SHORT(code));
    VirtualProtect(address, 2, before, &before);
    FlushInstructionCache(GetCurrentProcess(), address, 2);
    plugin_output::hook_set("model draw without camo", address, "patch");
    log("models without a camo are drawn without a pattern");
}

// Builds the list anew (`fresh`, when a level starts), or adds to the one the level uses.
void refresh(bool fresh, const std::string &when)
{
    const Slots slots;
    const auto client = listPointer("client list"), server = listPointer("server list");
    if (!gameList)
    {
        gameList = *server ? *server : *client;
        if (!gameList)
            return log(when + ": the game has no camo list yet");
    }
    seenPackages = packages(slots);
    std::vector<List> lists;
    for (std::uint32_t i = 0; i <= slots.mask; ++i)
    {
        if (!slots.loaded(i))
            continue;
        auto path = listPath(peekString(peek<std::uint64_t>(slots[i] + 0x18).value_or(0)));
        const auto list = findAsset(slots, rsr::string_to_guid(path), listType);
        if (!list)
            continue;
        lists.push_back({std::move(path), readList(list)});
        for (auto &texture : lists.back().textures)
            texture.asset = findAsset(slots, texture.guid, textureType);
    }
    if (lists.empty() && published.empty())
        return log(when + ": no loaded package has a camo list, so nothing is changed");
    const auto game = readList(gameList);
    auto next = merge(game, lists, fresh || published.empty() ? nullptr : &current, room);
    const bool same = !published.empty() && next.sameNumbers(current);
    current = std::move(next);
    modCamos = current.entries.size() > game.size();
    if (same)
        for (std::size_t i = 0; i < current.entries.size(); ++i)
            published.back()->set(i, current.entries[i].asset);
    else
    {
        published.push_back(std::make_unique<Native>(current));
        for (const auto pointer : {client, server})
            if (*pointer) // a program without this side never loaded it
                InterlockedExchangePointer(reinterpret_cast<void **>(pointer),
                                           const_cast<void *>(published.back()->header()));
        if (*client)
            bindEmptyCamo();
    }
    plugin_output::value("camos", std::to_string(current.entries.size()));
    plugin_output::value("camo_limit", std::to_string(room));
    plugin_output::value("camo_lists", std::to_string(lists.size()));
    std::string text = when + (same ? ": unchanged, " : ": ") + std::to_string(current.entries.size()) + " of " +
                       std::to_string(room) + " camos, " + std::to_string(game.size()) + " of the game";
    for (const auto &list : lists)
        text += ", " + std::to_string(list.textures.size()) + " in " + list.path;
    log(text);
    for (const auto &name : current.dropped)
        if (told.insert("dropped " + name).second)
            warn("FAIL the camo list is full (" + std::to_string(room) + "), so this camo cannot be used: " + name);
    // Servers do not load textures.
    for (const auto &name : current.missing)
        if (*client && told.insert("missing " + name).second)
            log("the texture of this camo is not loaded: " + name);
}
template <class Work> void guarded(const char *what, Work work) noexcept
{
    try
    {
        const std::lock_guard lock(listMutex);
        work();
    }
    catch (const std::exception &problem)
    {
        log(std::string("FAIL ") + what + ": " + problem.what());
    }
}

// ---- Network ----

// Clients whose table file does not match the server's tables get them sent, instead of being refused.
void sendTables()
{
    const auto value = peek<std::uint64_t>(target("send tables", 3, 7)).value_or(0);
    const auto now = peek<std::int32_t>(value + 0x6c);
    if (!value || !now)
        return warn("FAIL the server cannot send its network tables, so nobody can join");
    if (!*now)
        *reinterpret_cast<std::int32_t *>(value + 0x6c) = 1;
}
std::uint64_t (*originalTables)(void **tables, std::int32_t count) = nullptr;
std::uint64_t hookedTables(void **tables, std::int32_t count)
{
    guarded("network tables", [&] {
        const auto wide = widen(tables, count);
        if (wide.bits < indexBits)
            warn("FAIL the network tables have no camo number to widen");
        if (wide.changed)
            sendTables();
        log("the camo number has " + std::to_string(wide.bits) + " bits in " + std::to_string(count) +
            " network tables, " + std::to_string(wide.changed) + " changed");
    });
    return originalTables(tables, count);
}

// Another client would read past the end of its shorter camo list. CLC_ClientInfo has a text the game leaves empty and
// no server reads; this plugin puts its name there, and its server lets nobody in without it while mods add camos.
constexpr char marker[] = "RePaintCompanion";
constexpr std::size_t infoText = 0x30;
bool (*originalInfoWrite)(char *message, void *buffer) = nullptr;
bool hookedInfoWrite(char *message, void *buffer)
{
    if (!message[infoText])
        std::memcpy(message + infoText, marker, sizeof(marker));
    return originalInfoWrite(message, buffer);
}
bool (*originalInfoRead)(char *handler, const char *message) = nullptr;
bool hookedInfoRead(char *handler, const char *message)
{
    if (modCamos && std::strncmp(message + infoText, marker, sizeof(marker)) != 0)
    {
        constexpr int refuse = 1;       // Reputation_t::REP_REMOVE_ONLY
        constexpr std::size_t base = 8; // the message handler is the second base of CClient
        const auto disconnect = reinterpret_cast<void (*)(void *, int, const char *, ...)>(at.at("disconnect"));
        log("a client without this plugin was refused");
        disconnect(handler - base, refuse, "%s",
                   "This server has camos of mods. To join, install the plugin RePaintCompanion (ReSource Universal "
                   "Tool).");
        return true;
    }
    return originalInfoRead(handler, message);
}

// The list must not point at a texture whose last package goes away. Its number stays; it draws without a pattern.
void (*originalUnload)(std::int32_t handle) = nullptr;
void hookedUnload(std::int32_t handle)
{
    guarded("package unload", [&] {
        if (published.empty())
            return;
        const Slots slots;
        const auto game = peek<NativeHeader>(gameList);
        std::size_t count = 0;
        for (std::size_t i = game ? game->count : 0; i < current.entries.size(); ++i)
            if (auto &entry = current.entries[i];
                entry.asset && !findAsset(slots, entry.guid, textureType, handle))
            {
                published.back()->set(i, 0);
                entry.asset = 0;
                ++count;
            }
        if (count)
            log("a package unloads and takes the textures of " + std::to_string(count) + " camos with it");
    });
    originalUnload(handle);
}

// ---- Scripts ----

long getCamoIndex(void *stack)
{
    const char *name = nullptr;
    long number = -1;
    if (!stopping && scripts->StackGetString(stack, 2, &name) >= 0 && name)
        guarded("lookup", [&] {
            // Packages can finish loading after the scripts started.
            if (packages(Slots()) != seenPackages)
                refresh(false, "packages changed");
            number = published.empty() ? Merged{readList(gameList), {}, {}}.find(name) : current.find(name);
            if (number < 0 && told.insert("asked " + nameKey(name)).second)
                log("a script asked for a camo no list has: " + std::string(name));
        });
    scripts->StackPushInteger(stack, number);
    return 1;
}
void addFunction(void *vm, const std::string &where)
{
    // The game fills in the types while it registers, so every VM gets its own.
    static std::vector<std::unique_ptr<NativeBinding>> bindings;
    bindings.push_back(std::make_unique<NativeBinding>(NativeBinding{
        "RePaintCompanion_GetCamoIndex", "RePaintCompanion_GetCamoIndex",
        "The SetCamo number of a texture of the camo list, -1 when no active list has it", "int", "string texture"}));
    bindings.back()->function = reinterpret_cast<void *>(&getCamoIndex);
    if (scripts->RegisterFunction(vm, bindings.back().get(), true) < 0)
        warn("FAIL RePaintCompanion_GetCamoIndex could not be registered for the " + where + " scripts");
}
void onServer(void *vm)
{
    guarded("server scripts", [&] {
        addFunction(vm, "server");
        refresh(true, "server scripts start");
        sendTables(); // a config can have turned it off
        levelRuns = true;
    });
}
void onClient(void *vm)
{
    guarded("client scripts", [&] {
        addFunction(vm, "client");
        // With a server in this program, its scripts started first and may have given numbers out already.
        refresh(!levelRuns, "client scripts start");
        levelRuns = false;
    });
}
void onUi(void *vm)
{
    guarded("UI scripts", [&] {
        addFunction(vm, "UI");
        refresh(false, "UI scripts start");
    });
}
struct Listener
{
    plugin::Callback callback;
    const char *name;
    void (*function)(void *vm);
};
constexpr Listener listeners[] = {
    {plugin::Callback::server_script_functions, "RePaintCompanion server", &onServer},
    {plugin::Callback::client_script_functions, "RePaintCompanion client", &onClient},
    {plugin::Callback::ui_script_functions, "RePaintCompanion ui", &onUi},
};
void listen(plugin::Command command)
{
    for (const auto &row : listeners)
    {
        plugin::Operation operation{command, row.callback, row.name, reinterpret_cast<void *>(row.function)};
        pluginSystem->RunOperation(&operation);
        if (command == plugin::Command::install)
            plugin_output::hook_set(row.name, reinterpret_cast<const void *>(row.function), "callback");
    }
}

bool connect(const char *sdkModule)
{
    const auto sdk = sdkModule ? GetModuleHandleA(sdkModule) : nullptr;
    const auto get = sdk ? reinterpret_cast<plugin::FactorySystem *(*)()>(GetProcAddress(sdk, "GetFactorySystem"))
                         : nullptr;
    const auto factory = get ? get() : nullptr;
    // Another version lays its functions out differently. Calling into it would crash the game.
    if (!factory || std::strcmp(factory->GetVersion(), "VFactorySystem002") != 0)
        return false;
    pluginSystem = static_cast<plugin::PluginSystem *>(factory->GetFactory("VPluginSystem002"));
    scripts = static_cast<Scripts *>(factory->GetFactory("VSquirrelVMBridge001"));
    return pluginSystem && scripts;
}
}

extern "C" __declspec(dllexport) bool PluginInstance_OnLoad(const char *, const char *sdkModule)
{
    try
    {
        plugin_output::start("RePaintCompanion");
        std::wstring name(32768, L'\0'); // the longest path Windows has
        const auto length = GetModuleFileNameW(nullptr, name.data(), DWORD(name.size()));
        if (!length || length == name.size())
        {
            plugin_output::warn("Not started: Windows does not tell the path of the game");
            return false;
        }
        name.resize(length);
        const fs::path executable(name);
        logPath = executable.parent_path() / "platform" / "ResourceRePaintCompanion.log";
        started = GetTickCount64();
        log("RePaintCompanion in " + modfiles::text(executable.filename()));
        if (!connect(sdkModule))
        {
            log("FAIL not started: this SDK does not offer the plugin or script interface it needs");
            return false;
        }
        const modfiles::Code code(executable);
        const auto image = reinterpret_cast<std::uint64_t>(GetModuleHandleW(nullptr));
        std::string unknown;
        for (const auto &pattern : patterns)
            if (const auto found = code.find(pattern.bytes))
                at[pattern.name] = image + *found;
            else
            {
                unknown += std::string(unknown.empty() ? "" : ", ") + pattern.name;
                plugin_output::hook_failed(pattern.name, nullptr, "its byte pattern is not in this game exactly once",
                                           "address");
            }
        if (!unknown.empty())
        {
            warn("FAIL not started, the game is unchanged: not found in this game: " + unknown);
            return false;
        }
        // The engine keeps pointers to the list and the scripts to the function, so the code stays mapped.
        HMODULE self = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                                reinterpret_cast<const wchar_t *>(&hookedUnload), &self))
        {
            warn("FAIL not started: the plugin could not keep itself loaded");
            return false;
        }
        const struct
        {
            const char *pattern;
            void **original;
            void *hook;
        } hooks[] = {
            {"pak unload", reinterpret_cast<void **>(&originalUnload), reinterpret_cast<void *>(&hookedUnload)},
            {"network tables", reinterpret_cast<void **>(&originalTables), reinterpret_cast<void *>(&hookedTables)},
            {"client info write", reinterpret_cast<void **>(&originalInfoWrite),
             reinterpret_cast<void *>(&hookedInfoWrite)},
            {"client info read", reinterpret_cast<void **>(&originalInfoRead),
             reinterpret_cast<void *>(&hookedInfoRead)},
        };
        LONG error = DetourTransactionBegin();
        if (error == NO_ERROR)
        {
            error = DetourUpdateThread(GetCurrentThread());
            for (const auto &hook : hooks)
                if (error == NO_ERROR)
                {
                    *hook.original = reinterpret_cast<void *>(at.at(hook.pattern));
                    error = DetourAttach(hook.original, hook.hook);
                }
            if (error == NO_ERROR)
                error = DetourTransactionCommit();
            else
                DetourTransactionAbort();
        }
        if (error != NO_ERROR)
        {
            for (const auto &hook : hooks)
                plugin_output::hook_failed(hook.pattern, reinterpret_cast<const void *>(at.at(hook.pattern)),
                                           "Detours error " + std::to_string(error) + ", so no hook is set");
            warn("FAIL not started, the game is unchanged: hook error " + std::to_string(error));
            return false;
        }
        for (const auto &hook : hooks)
            plugin_output::hook_set(hook.pattern, reinterpret_cast<const void *>(at.at(hook.pattern)));
        listen(plugin::Command::install);
        log("started");
        return true;
    }
    catch (const std::exception &problem)
    {
        log(std::string("FAIL not started: ") + problem.what());
        return false;
    }
}

extern "C" __declspec(dllexport) bool PluginInstance_OnUnload()
{
    // The list and the hook that keeps it valid stay, because entities still have numbers from it.
    stopping = true;
    if (pluginSystem)
        listen(plugin::Command::remove);
    log("unloaded");
    plugin_output::stop();
    return true;
}
