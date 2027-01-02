#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <detours.h>
#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>
#include "foundation/plugin_mods.hpp"
#include "foundation/plugin_output.hpp"
#include "vendor/rapidjson/document.h"

namespace fs = std::filesystem;
namespace
{
using CreateInterface = void *(*)(const char *, int *);
struct Factory
{
    virtual void AddFactory(void *(*)(), const char *) const = 0;
    virtual void *GetFactory(const char *) const = 0;
    virtual const char *GetVersion() const = 0;
};

// Initial virtual slots of the DEVSDKBUILD IFileSystem interface, in SDK order.
struct GameFileSystem
{
    virtual ~GameFileSystem() = default;
    virtual bool Connect(CreateInterface) = 0;
    virtual void Disconnect() = 0;
    virtual void *QueryInterface(const char *) = 0;
    virtual int Init() = 0;
    virtual void Shutdown() = 0;
    virtual const void *GetDependencies() = 0;
    virtual void Reconnect(CreateInterface, const char *) = 0;
    virtual bool IsSteam() const = 0;
    virtual int MountSteamContent(int) = 0;
    virtual bool InitFeatureFlags() = 0;
    virtual bool InitFeatureFlags(const char *) = 0;
    virtual void AddSearchPath(const char *, const char *, int) = 0;
    virtual bool RemoveSearchPath(const char *, const char *) = 0;
    virtual void RemoveAllSearchPaths() = 0;
    virtual void RemoveSearchPaths(const char *) = 0;
    virtual void MarkPathIDByRequestOnly(const char *, bool) = 0;
    virtual const char *RelativePathToFullPath(const char *, const char *, char *, ptrdiff_t, int, int *) = 0;
};

constexpr int addToHead = 0;
GameFileSystem *gameFiles = nullptr;
fs::path gameRoot;
std::vector<std::string> mounted;

void writeLog(std::string_view message)
{
    // One append stream for the plugin lifetime; mounting logs every override file.
    static std::ofstream out;
    if (!out.is_open())
        out.open(plugin_output::own_file(gameRoot / "platform" / "ResourceCoreScriptOverrides.log"), std::ios::app);
    out << message << '\n';
    out.flush();
}
void log(std::string_view message)
{
    writeLog(message);
    plugin_output::report(message);
}

std::string lower(std::string value)
{
    for (char &ch : value)
        if (ch >= 'A' && ch <= 'Z')
            ch = static_cast<char>(ch - 'A' + 'a');
    return value;
}

bool isReparsePoint(const fs::path &path)
{
    const auto flags = GetFileAttributesW(path.c_str());
    return flags == INVALID_FILE_ATTRIBUTES || (flags & FILE_ATTRIBUTE_REPARSE_POINT);
}

// Valve KeyValues: collect only the requested object's direct scalar metadata;
// nested ConVars/settings remain owned by the SDK rather than flattening them.
struct VdfToken
{
    std::string text;
    bool brace = false;
};
std::vector<VdfToken> tokenizeVdf(std::istream &input)
{
    std::vector<VdfToken> tokens;
    for (int c; (c = input.get()) != EOF;)
    {
        if (std::isspace(static_cast<unsigned char>(c)))
            continue;
        if (c == '/' && input.peek() == '/')
        {
            std::string ignored;
            std::getline(input, ignored);
            continue;
        }
        if (c == '{' || c == '}')
        {
            tokens.push_back({std::string(1, char(c)), true});
            continue;
        }
        std::string value;
        if (c == '"')
        {
            bool closed = false;
            while ((c = input.get()) != EOF)
            {
                if (c == '"')
                {
                    closed = true;
                    break;
                }
                if (c == '\\' && (input.peek() == '"' || input.peek() == '\\'))
                    c = input.get();
                value.push_back(char(c));
            }
            if (!closed)
                throw std::runtime_error("Unterminated VDF string");
        }
        else
        {
            value.push_back(char(c));
            while ((c = input.peek()) != EOF && !std::isspace(static_cast<unsigned char>(c)) && c != '{' && c != '}')
                value.push_back(char(input.get()));
        }
        tokens.push_back({value, false});
    }
    return tokens;
}
std::map<std::string, std::string> readVdf(const fs::path &path, std::string_view expectedHeader)
{
    std::ifstream input(path);
    if (!input)
        return {};
    // Skip a UTF-8 byte order mark written by common text editors.
    char bom[3]{};
    if (!input.read(bom, 3) || std::string_view(bom, 3) != "\xEF\xBB\xBF")
    {
        input.clear();
        input.seekg(0);
    }
    auto tokens = tokenizeVdf(input);
    if (tokens.size() < 3 || tokens[0].brace || lower(tokens[0].text) != expectedHeader || tokens[1].text != "{" ||
        !tokens[1].brace)
        return {};
    std::map<std::string, std::string> entries;
    size_t i = 2;
    while (i < tokens.size())
    {
        if (tokens[i].brace)
        {
            if (tokens[i].text == "}" && i + 1 == tokens.size())
                return entries;
            return {};
        }
        auto key = lower(tokens[i++].text);
        if (i == tokens.size())
            return {};
        if (!tokens[i].brace)
        {
            if (!entries.emplace(key, tokens[i++].text).second)
                return {};
        }
        else
        {
            if (tokens[i++].text != "{")
                return {};
            unsigned depth = 1;
            while (i < tokens.size() && depth)
            {
                if (tokens[i].brace)
                    depth += tokens[i].text == "{" ? 1 : -1;
                ++i;
            }
            if (depth)
                return {};
        }
    }
    return {};
}

bool isWithin(const fs::path &child, const fs::path &parent)
{
    auto item = child.begin();
    for (auto part = parent.begin(); part != parent.end(); ++part, ++item)
        if (item == child.end() || _wcsicmp(item->c_str(), part->c_str()) != 0)
            return false;
    return true;
}

std::vector<std::string> overrideFiles(const fs::path &root)
{
    if (isReparsePoint(root) || !fs::is_directory(root))
        return {};
    const auto canonicalRoot = fs::canonical(root);
    const auto canonicalMods = fs::canonical(gameRoot / "mods");
    if (!isWithin(canonicalRoot, canonicalMods) || canonicalRoot == canonicalMods)
        return {};

    std::vector<std::string> files;
    for (const auto &entry : fs::recursive_directory_iterator(root))
    {
        if (isReparsePoint(entry.path()))
            return {};
        if (entry.is_directory())
            continue;
        if (!entry.is_regular_file())
            return {};

        const auto relative = entry.path().lexically_relative(root);
        if (relative.empty() || relative.is_absolute() || relative.has_root_name() || relative.has_root_directory())
            return {};
        for (const auto &part : relative)
            if (part.empty() || part == L"." || part == L"..")
                return {};
        const auto canonicalFile = fs::canonical(entry.path());
        if (!isWithin(canonicalFile, canonicalRoot) || canonicalFile == canonicalRoot)
            return {};
        // The native GAME filesystem owns format interpretation. Every ordinary
        // file in an explicit enabled-mod override root is eligible, including
        // core scripts, manifests, native configs, UI resources and sidecars.
        files.push_back(relative.generic_string());
    }
    std::sort(files.begin(), files.end());
    return files;
}

// The engine finds its own files on either of these: scripts and most others on GAME, the shader files on PLATFORM.
constexpr const char *PathIds[] = {"GAME", "PLATFORM"};

void unmount()
{
    for (auto it = mounted.rbegin(); gameFiles && it != mounted.rend(); ++it)
        for (const char *id : PathIds)
            gameFiles->RemoveSearchPath(it->c_str(), id);
    mounted.clear();
}

// ---- An overridden file also wins over the archives ----
// The engine asks its VPKs before the search paths, and the SDK lets files on disk go first for 1 folder only. So a file that
// is also in a VPK would never come from a mod: for the files of the overrides folders the archives say that they have none.

std::set<std::string> overridden; // written before the hooks go in, only read after

bool isOverridden(const char *path)
{
    if (!path)
        return false;
    auto name = lower(path);
    std::replace(name.begin(), name.end(), '\\', '/');
    if (const auto any = name.rfind("*/"); any != std::string::npos)
        name.erase(0, any + 2);
    name.erase(0, name.find_first_not_of('/'));
    return overridden.contains(name);
}

void *(*openInArchive)(void *files, void *result, const char *path) = nullptr;
bool (*findInArchive)(void *files, const char *path, void *entry) = nullptr;

void *openUnlessOverridden(void *files, void *result, const char *path)
{
    if (!isOverridden(path))
        return openInArchive(files, result, path);
    *static_cast<std::int64_t *>(result) = -1; // not in an archive
    return result;
}

bool findUnlessOverridden(void *files, const char *path, void *entry)
{
    return !isOverridden(path) && findInArchive(files, path, entry);
}

struct Hook
{
    const char *name, *bytes; // looked up in the game's file: the SDK changes the function starts in memory
    void **original;
    void *replacement;
} hooks[] = {
    {"open in archive", "48 89 5C 24 ?? 57 48 81 EC ?? ?? ?? ?? 49 8B C0 4C 8D 8C 24",
     reinterpret_cast<void **>(&openInArchive), reinterpret_cast<void *>(openUnlessOverridden)},
    {"find in archive", "40 53 48 81 EC ?? ?? ?? ?? 80 3D ?? ?? ?? ?? ?? 49 8B D8",
     reinterpret_cast<void **>(&findInArchive), reinterpret_cast<void *>(findUnlessOverridden)},
};

LONG changeHooks(LONG (WINAPI *change)(void **, void *))
{
    LONG error = DetourTransactionBegin();
    if (error != NO_ERROR)
        return error;
    error = DetourUpdateThread(GetCurrentThread());
    for (auto &hook : hooks)
        if (error == NO_ERROR)
            error = change(hook.original, hook.replacement);
    if (error == NO_ERROR)
        return DetourTransactionCommit();
    DetourTransactionAbort();
    return error;
}

bool archivesHooked = false;

void putBeforeArchives(const fs::path &executable)
{
    if (overridden.empty())
        return;
    const modfiles::Code code(executable);
    const auto image = reinterpret_cast<std::uint64_t>(GetModuleHandleW(nullptr));
    for (auto &hook : hooks)
    {
        const auto found = code.find(hook.bytes);
        if (!found)
        {
            plugin_output::hook_failed(hook.name, nullptr, "its byte pattern is not in this game exactly once");
            return log(std::string("FAIL files that are also in a VPK are not overridden: not found in this game: ") + hook.name);
        }
        *hook.original = reinterpret_cast<void *>(image + *found);
    }
    std::vector<const void *> places;
    for (const auto &hook : hooks)
        places.push_back(*hook.original);
    const auto error = changeHooks(DetourAttach);
    for (std::size_t i = 0; i < std::size(hooks); ++i)
        if (error == NO_ERROR)
            plugin_output::hook_set(hooks[i].name, places[i]);
        else
            plugin_output::hook_failed(hooks[i].name, places[i], "Detours error " + std::to_string(error));
    archivesHooked = error == NO_ERROR;
    log(archivesHooked ? std::string("Override files win over the VPKs")
                       : "FAIL files that are also in a VPK are not overridden: hook error " + std::to_string(error));
}

// 1 mod folder that cannot be read costs only that mod its overrides: the reason goes to the log, the others still mount.
template <class Read> void readMod(const fs::path &folder, Read &&read)
{
    try
    {
        read();
    }
    catch (const std::exception &error)
    {
        const auto name = folder.filename().wstring();
        std::string text(name.size() * 3, '\0'); // UTF-8 takes at most 3 bytes for each of these
        text.resize(WideCharToMultiByte(CP_UTF8, 0, name.data(), int(name.size()), text.data(), int(text.size()), nullptr, nullptr));
        log("FAIL skipped the mod folder " + text + ", it cannot be read: " + error.what());
    }
}

constexpr const char *MergedFor = "merged_for.vdf";
constexpr const char *PartsFolder = "platform/RUT-mod-parts/parts"; // the mods a pack was made of, see foundation/profiles/redeploy/mod-system.json

// The mods in a pack that are on: their IDs and folder names. None when the folder is no pack.
std::vector<std::pair<std::string, fs::path>> packParts(const fs::path &folder)
{
    std::vector<std::pair<std::string, fs::path>> result;
    const auto list = folder / "pack.json";
    if (!fs::is_regular_file(list))
        return result;
    rapidjson::Document pack;
    pack.Parse(modfiles::readText(list).c_str());
    const auto parts = pack.IsObject() ? pack.FindMember("parts") : rapidjson::Value::MemberIterator();
    if (!pack.IsObject() || parts == pack.MemberEnd() || !parts->value.IsArray())
        throw std::runtime_error("its pack.json has no list of parts");
    for (const auto &part : parts->value.GetArray())
        if (part.IsObject() && part.HasMember("id") && part["id"].IsString() && part.HasMember("folder") && part["folder"].IsString() &&
            part.HasMember("on") && part["on"].IsBool() && part["on"].GetBool())
            result.emplace_back(lower(part["id"].GetString()), modfiles::pathOf(part["folder"].GetString()));
    return result;
}

void mountEnabledMods()
{
    const auto mods = gameRoot / "mods";
    const auto statuses = readVdf(mods / "mods.vdf", "modlist");
    struct ModRoot
    {
        std::string id;
        fs::path root;
        int priority;
    };
    std::map<std::string, ModRoot> roots;
    std::map<std::string, fs::path> enabled; // every mod that is on, also one without overrides: its lines can be in a merge of another
    std::set<std::string> duplicateIds;
    for (const auto &folder : modfiles::modFolders(mods, [](const std::string &text) { log(text); }))
        readMod(folder, [&] {
            const auto root = folder / "overrides";
            const auto metadata = readVdf(folder / "mod.vdf", "mod");
            const auto id = metadata.find("id");
            if (id == metadata.end())
                return;
            const auto normalized = lower(id->second);
            const auto status = statuses.find(normalized);
            if (status == statuses.end() || status->second != "1")
                return;
            enabled.emplace(normalized, folder);
            if (!fs::is_directory(root))
                return;
            int priority = 0;
            const auto configured = metadata.find("overridepriority");
            if (configured != metadata.end())
            {
                try
                {
                    size_t used = 0;
                    priority = std::stoi(configured->second, &used);
                    if (used != configured->second.size())
                        throw std::invalid_argument("priority");
                }
                catch (...)
                {
                    log("FAIL skipped invalid overridePriority: " + normalized);
                    return;
                }
            }
            if (!roots.emplace(normalized, ModRoot{normalized, root, priority}).second)
                duplicateIds.insert(normalized);
        });

    std::vector<ModRoot> ordered;
    for (const auto &[id, mod] : roots)
        ordered.push_back(mod);
    std::sort(ordered.begin(), ordered.end(), [](const ModRoot &a, const ModRoot &b) {
        return a.priority != b.priority ? a.priority < b.priority : a.id < b.id;
    });
    // ReSource writes into its merge which mods each file was merged from. Lines of a mod that is off now call what nothing defines,
    // so the server would not compile: a merge of other mods stays out as a whole. A pack stands for the mods it was made of.
    const auto otherMerge = [&](const ModRoot &merge) -> std::string {
        const auto record = merge.root.parent_path() / MergedFor;
        if (!fs::is_regular_file(record))
            return {};
        std::set<std::string> on;
        std::map<std::string, fs::path> holders; // the mods with files of their own that can be looked at, without the merge itself
        for (const auto &[modId, folder] : enabled)
        {
            const auto parts = packParts(folder);
            on.insert(modId);
            if (parts.empty() && folder != merge.root.parent_path() && !duplicateIds.contains(modId))
                holders.emplace(modId, folder / "overrides");
            for (const auto &[id, name] : parts)
            {
                on.insert(id);
                const auto part = gameRoot / PartsFolder / folder.filename() / name;
                if (!fs::is_regular_file(part / MergedFor))
                    holders.emplace(id, part / "overrides");
            }
        }
        size_t wrong = 0;
        std::string first;
        const auto tell = [&](const std::string &problem) {
            if (!wrong++)
                first = problem;
        };
        for (const auto &[path, made] : readVdf(record, "mergedfor"))
        {
            std::set<std::string> from;
            std::istringstream names(made);
            for (std::string id; std::getline(names, id, '|');)
                from.insert(id);
            for (const auto &id : from)
                if (!on.contains(id))
                    tell(path + " has lines of " + id + ", which is off");
            for (const auto &[id, root] : holders)
                if (!from.contains(id) && fs::is_regular_file(root / modfiles::pathOf(path)))
                    tell(path + " lacks the lines of " + id + ", which is on");
        }
        return wrong ? std::to_string(wrong) + " differences to the mods that are on now: " + first : std::string();
    };
    std::map<std::string, std::string> claimed;
    for (const auto &mod : ordered)
    {
        const auto &id = mod.id;
        const auto &root = mod.root;
        std::string other;
        readMod(root.parent_path(), [&] { other = otherMerge(mod); });
        if (!other.empty())
        {
            log("FAIL left out the merged files of " + id + ": " + other + ". Open ReSource to merge again");
            continue;
        }
        if (duplicateIds.contains(id))
        {
            log("FAIL skipped duplicate mod ID: " + id);
            continue;
        }
        std::vector<std::string> files;
        std::string folder; // stays empty when the folder cannot be read
        readMod(root.parent_path(), [&] {
            files = overrideFiles(root);
            folder = root.string();
        });
        if (folder.empty())
            continue;
        if (files.empty())
        {
            log("FAIL skipped empty or invalid override directory: " + id);
            continue;
        }
        mounted.push_back(folder);
        for (const char *pathId : PathIds)
            gameFiles->AddSearchPath(mounted.back().c_str(), pathId, addToHead);
        for (const auto &path : files)
        {
            const auto key = lower(path);
            const auto previous = claimed.find(key);
            if (previous != claimed.end())
                log("Override conflict " + path + ": " + id + " (priority " + std::to_string(mod.priority) +
                    ") wins over " + previous->second);
            claimed[key] = id;
            overridden.insert(key);
            for (const char *pathId : PathIds)
            {
                char resolved[4096]{};
                const char *chosen =
                    gameFiles->RelativePathToFullPath(path.c_str(), pathId, resolved, sizeof(resolved), 0, nullptr);
                const auto line = id + " " + path + " (" + pathId + ") -> " + (chosen ? chosen : "<unresolved>");
                writeLog(line);
                plugin_output::say(plugin_output::Level::detail, line);
            }
        }
    }
}
}

extern "C" __declspec(dllexport) bool PluginInstance_OnLoad(const char *, const char *sdkName)
{
    try
    {
        plugin_output::start("ResourceCoreScriptOverrides");
        wchar_t executable[32768]{};
        const auto length = GetModuleFileNameW(nullptr, executable, static_cast<DWORD>(std::size(executable)));
        if (!length || length == std::size(executable))
        {
            plugin_output::warn("Not started: Windows does not tell the path of the game");
            return false;
        }
        const auto filename = fs::path(executable).filename();
        if (_wcsicmp(filename.c_str(), L"r5apex.exe") != 0 && _wcsicmp(filename.c_str(), L"r5apex_ds.exe") != 0)
        {
            plugin_output::log("Nothing to do: this program is not the game");
            return true;
        }
        gameRoot = fs::path(executable).parent_path();
        const auto sdk = GetModuleHandleA(sdkName);
        using GetFactory = Factory *(*)();
        const auto getFactory = sdk ? reinterpret_cast<GetFactory>(GetProcAddress(sdk, "GetFactorySystem")) : nullptr;
        const auto factory = getFactory ? getFactory() : nullptr;
        if (!factory || std::string_view(factory->GetVersion()) != "VFactorySystem002")
        {
            log("FAIL not started: the SDK does not offer VFactorySystem002");
            return false;
        }
        gameFiles = static_cast<GameFileSystem *>(factory->GetFactory("VFileSystem017"));
        if (!gameFiles)
        {
            log("FAIL not started: the SDK does not offer VFileSystem017");
            return false;
        }

        log("Loading enabled mod native filesystem overrides");
        mountEnabledMods();
        plugin_output::value("folders_mounted", std::to_string(mounted.size()));
        plugin_output::value("files_overridden", std::to_string(overridden.size()));
        log("Mounted " + std::to_string(mounted.size()) + " override folders with " + std::to_string(overridden.size()) +
            " files");
        putBeforeArchives(executable);
        return true;
    }
    catch (const std::exception &error)
    {
        log(std::string("FAIL not started: ") + error.what());
        unmount();
        return false;
    }
}

extern "C" __declspec(dllexport) bool PluginInstance_OnUnload()
{
    if (archivesHooked)
        changeHooks(DetourDetach);
    archivesHooked = false;
    unmount();
    plugin_output::stop();
    return true;
}
