// Logs what decides whether WRAP assets in an RPAK can stand in for VPK and loose files:
// the engine's WRAP binding, every pak status change, and every file open in the order the engine makes them.
// A read that nothing else can satisfy is served from the WRAP asset whose GUID is the hash of the requested path.
// Addresses come from the operands of unique instructions, so nothing is tied to 1 executable.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>
#include "foundation/guid.hpp"
#include "foundation/plugin_output.hpp"

namespace fs = std::filesystem;
namespace
{
using Bytes = std::vector<std::uint8_t>;
struct Factory
{
    virtual void AddFactory(void *(*)(), const char *) const = 0;
    virtual void *GetFactory(const char *) const = 0;
    virtual const char *GetVersion() const = 0;
};

fs::path logPath;
std::mutex logMutex, pakMutex;
ULONGLONG started = 0;

void writeLog(const std::string &message)
{
    const std::lock_guard lock(logMutex);
    static std::ofstream out(plugin_output::own_file(logPath), std::ios::trunc);
    static std::uint64_t sequence = 0;
    out << ++sequence << " ms=" << GetTickCount64() - started << " thread=" << GetCurrentThreadId() << ' ' << message
        << '\n';
    out.flush();
}
void log(const std::string &message)
{
    writeLog(message);
    plugin_output::report(message);
}
std::string hex(std::uint64_t value)
{
    std::ostringstream out;
    out << "0x" << std::hex << value;
    return out.str();
}

// Engine memory can be freed by another thread at any time; a failed copy is an answer, not a fault.
bool copyMemory(std::uint64_t address, void *to, std::size_t size)
{
    SIZE_T got = 0;
    return !size || (ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void *>(address), to, size, &got) &&
                     got == size);
}
template <class T> std::optional<T> peek(std::uint64_t address)
{
    T value{};
    return copyMemory(address, &value, sizeof(value)) ? std::optional<T>(value) : std::nullopt;
}
std::string peekString(std::uint64_t address)
{
    std::string out;
    for (auto c = peek<char>(address); address && c && *c; c = peek<char>(++address))
        out += *c;
    return out;
}

struct Section
{
    const std::uint8_t *begin, *end;
    bool code;
};
std::vector<Section> sections()
{
    const auto image = reinterpret_cast<const std::uint8_t *>(GetModuleHandleW(nullptr));
    const auto nt =
        reinterpret_cast<const IMAGE_NT_HEADERS *>(image + reinterpret_cast<const IMAGE_DOS_HEADER *>(image)->e_lfanew);
    std::vector<Section> out;
    for (auto s = IMAGE_FIRST_SECTION(nt); out.size() < nt->FileHeader.NumberOfSections; ++s)
        out.push_back({image + s->VirtualAddress, image + s->VirtualAddress + s->Misc.VirtualSize,
                       (s->Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0});
    return out;
}
// -1 is any byte. Null unless the pattern occurs exactly once in the code.
const std::uint8_t *findUnique(const std::vector<int> &pattern)
{
    const std::uint8_t *found = nullptr;
    for (const auto &s : sections())
    {
        if (!s.code)
            continue;
        for (auto at = s.begin; at != s.end;)
        {
            at = std::search(at, s.end, pattern.begin(), pattern.end(),
                             [](std::uint8_t byte, int want) { return want < 0 || byte == want; });
            if (at == s.end)
                break;
            if (found)
                return nullptr;
            found = at++;
        }
    }
    return found;
}
std::int32_t operand(const std::uint8_t *at)
{
    std::int32_t value;
    std::memcpy(&value, at, 4);
    return value;
}

struct Binding
{
    std::uint32_t type, version;
    std::uint64_t name, load, unload, replace, allocator;
    std::uint32_t diskSize, nativeSize, align, kind;
};
static_assert(sizeof(Binding) == 0x40);
struct PakSlot
{
    std::int32_t handle = -1, status = 0;
    bool operator==(const PakSlot &) const = default;
};

struct PakRuntime
{
    std::uint64_t registry = 0, slots = 0, slotStride = 0;
    std::uint32_t guidMask = 0, slotMask = 0;
    const std::uint8_t *trackerOperand = nullptr;
    std::vector<PakSlot> seen;
    std::string bindingSeen;

    static constexpr std::uint32_t wrapType = 0x70617277; // "wrap"
    static constexpr int loaded = 9;

    bool resolve()
    {
        constexpr int any = -1;
        const auto lookup = findUnique(
            {0x8b, 0xd1, 0x4c, 0x8d, 0x0d, any, any, any, any, 0x81, 0xe2, 0xff, 0xff, 0x03, 0x00});
        const auto tracker = findUnique({0x41, 0x0f, 0xb6, 0x94, 0xcf, any, any, any, any});
        const auto pak = findUnique({0x8b, 0xc1, 0x8b, 0xf9, 0x25, 0xff, 0x01, 0x00, 0x00, 0x48, 0x69, 0xc8,
                                     any,  any,  any,  any,  0x48, 0x8d, 0x05, any,  any,  any,  any,  0x39,
                                     0x3c, 0x01});
        log("engine code: guid lookup " + std::string(lookup ? "found" : "MISSING") + ", asset tracker " +
            (tracker ? "found" : "MISSING") + ", pak slots " + (pak ? "found" : "MISSING"));
        const auto note = [](const char *name, const std::uint8_t *at) {
            if (at)
                plugin_output::hook_set(name, at, "address");
            else
                plugin_output::hook_failed(name, nullptr, "its byte pattern is not in this game exactly once",
                                           "address");
        };
        note("guid lookup", lookup);
        note("asset tracker", tracker);
        note("pak slots", pak);
        if (!lookup || !tracker || !pak)
            return false;
        registry = reinterpret_cast<std::uint64_t>(lookup + 9) + operand(lookup + 5);
        guidMask = std::uint32_t(operand(lookup + 11));
        trackerOperand = tracker + 5;
        slotMask = std::uint32_t(operand(pak + 5));
        slotStride = std::uint32_t(operand(pak + 12));
        slots = reinterpret_cast<std::uint64_t>(pak + 23) + operand(pak + 19);
        seen.resize(std::size_t(slotMask) + 1);
        return true;
    }
    std::optional<Binding> binding(std::uint32_t slot) const { return peek<Binding>(registry + slot * 0x40ull); }
    static std::uint32_t slotOf(std::uint32_t type) { return ((type * 0x1020601u) >> 24) & 0x3f; }
    std::optional<Binding> wrap() const
    {
        const auto b = binding(slotOf(wrapType));
        return b && b->type == wrapType ? b : std::nullopt;
    }

    struct Found
    {
        std::uint64_t header = 0;
        std::uint32_t pakSlot = 0, typeSlot = 0;
    };
    std::optional<Found> find(std::uint64_t guid) const
    {
        const auto table = registry + 0x1000;
        for (std::uint64_t i = 0; i <= guidMask; ++i)
        {
            const auto entry = table + ((guid + i) & guidMask) * 0x20;
            const auto key = peek<std::uint64_t>(entry);
            if (!key || !*key)
                return std::nullopt;
            if (*key != guid)
                continue;
            const auto index = peek<std::uint32_t>(entry + 8);
            const auto header = peek<std::uint64_t>(entry + 0x10);
            if (!index || !header)
                return std::nullopt;
            // Read live: a capacity plugin may have moved the tracker table by rewriting this operand.
            const auto record = reinterpret_cast<std::uint64_t>(GetModuleHandleW(nullptr)) +
                                std::int64_t(operand(trackerOperand)) - 0x10 + *index * 0x18ull;
            const auto pakSlot = peek<std::uint32_t>(record + 0xc);
            const auto typeSlot = peek<std::uint8_t>(record + 0x10);
            if (!pakSlot || !typeSlot)
                return std::nullopt;
            return Found{*header, *pakSlot & slotMask, *typeSlot};
        }
        return std::nullopt;
    }
    std::uint64_t slotAddress(std::uint32_t slot) const { return slots + slot * slotStride; }

    // The payload of a WRAP asset of a loaded pak, copied so that a later unload cannot pull it away.
    std::optional<Bytes> payload(std::uint64_t guid, std::string &why) const
    {
        const auto type = wrap();
        const auto found = find(guid);
        if (!type || !found || found->typeSlot != slotOf(wrapType))
            return std::nullopt; // the ordinary case: no such asset
        if (type->version != 1 || type->nativeSize != 16)
        {
            why = "the engine's WRAP layout is not version 1 with a 16-byte header";
            return std::nullopt;
        }
        const auto ready = [&] { return peek<std::int32_t>(slotAddress(found->pakSlot) + 4) == loaded; };
        const auto size = peek<std::uint32_t>(found->header);
        const auto data = peek<std::uint64_t>(found->header + 8);
        if (!ready() || !size || !data)
        {
            why = "its pak is not loaded";
            return std::nullopt;
        }
        Bytes out;
        // Commit is checked before allocating, so a damaged size cannot request memory the pak does not hold.
        for (std::uint64_t at = *data, end = *data + *size; at < end;)
        {
            MEMORY_BASIC_INFORMATION region{};
            if (!VirtualQuery(reinterpret_cast<const void *>(at), &region, sizeof(region)) ||
                region.State != MEM_COMMIT)
            {
                why = "its payload is outside committed memory";
                return std::nullopt;
            }
            at = reinterpret_cast<std::uint64_t>(region.BaseAddress) + region.RegionSize;
        }
        out.resize(*size);
        if (!copyMemory(*data, out.data(), out.size()) || !ready())
        {
            why = "its pak changed during the copy";
            return std::nullopt;
        }
        return out;
    }

    // Log what changed since the last call. Called before each open, so the log orders paks against files.
    void observe()
    {
        const std::lock_guard lock(pakMutex);
        std::string now = "wrap binding: none";
        if (const auto b = wrap())
            now = "wrap binding: slot " + std::to_string(slotOf(wrapType)) + " version " + std::to_string(b->version) +
                  " name \"" + peekString(b->name) + "\" disk " + std::to_string(b->diskSize) + " native " +
                  std::to_string(b->nativeSize) + " align " + std::to_string(b->align) + " kind " +
                  std::to_string(b->kind) + " load " + hex(b->load);
        if (now != bindingSeen)
            log(bindingSeen = now);
        for (std::uint32_t i = 0; i <= slotMask; ++i)
        {
            const auto at = slotAddress(i);
            PakSlot state; // the slot table is part of the executable image, so it is always mapped
            std::memcpy(&state, reinterpret_cast<const void *>(at), sizeof(state));
            if (state == seen[i])
                continue;
            const bool first = seen[i].status == 0 && state.status == 0;
            seen[i] = state;
            if (first)
                continue; // a slot never used
            const auto name = peek<std::uint64_t>(at + 0x18);
            const auto count = peek<std::uint32_t>(at + 0x14);
            log("pak \"" + (name ? peekString(*name) : std::string()) + "\" handle " + std::to_string(state.handle) +
                " status " + std::to_string(state.status) + (state.status == loaded ? " LOADED" : "") + " assets " +
                std::to_string(count.value_or(0)));
            if (state.status == loaded && count)
                listWraps(at, *count);
        }
    }
    void listWraps(std::uint64_t slot, std::uint32_t count) const
    {
        const auto guids = peek<std::uint64_t>(slot + 0x28);
        for (std::uint32_t i = 0; guids && i < count; ++i)
        {
            const auto guid = peek<std::uint64_t>(*guids + i * 8ull);
            if (!guid)
                return log("  asset list unreadable at " + std::to_string(i));
            const auto found = find(*guid);
            if (!found || found->typeSlot != slotOf(wrapType))
                continue;
            std::string why;
            const auto bytes = payload(*guid, why);
            log("  wrap asset " + hex(*guid) +
                (bytes ? " size " + std::to_string(bytes->size()) : " NOT READABLE: " + why));
        }
    }
};
PakRuntime paks;
bool paksReady = false;

// Slot order of the engine's CStdFilesystemFile. The engine closes a file with FS_fclose and then the deleting
// destructor, so the object owns its bytes and frees itself with this module's allocator.
class MemoryFile
{
  public:
    explicit MemoryFile(Bytes bytes) : bytes_(std::move(bytes)) {}
    virtual ~MemoryFile() = default;
    virtual void FS_setbufsize(unsigned) {}
    virtual void FS_fclose() {}
    virtual void FS_fseek(std::int64_t to, int origin)
    {
        const auto base = origin == SEEK_SET ? 0 : origin == SEEK_CUR ? std::int64_t(at_) : std::int64_t(bytes_.size());
        at_ = std::size_t(std::clamp<std::int64_t>(base + to, 0, std::int64_t(bytes_.size())));
        end_ = false;
    }
    virtual std::int64_t FS_ftell() { return std::int64_t(at_); }
    virtual int FS_feof() { return end_; }
    virtual std::size_t FS_fread(void *to, std::size_t room, std::size_t size)
    {
        const auto count = (std::min)({room, size, bytes_.size() - at_});
        if (count)
            std::memcpy(to, bytes_.data() + at_, count);
        at_ += count;
        end_ = end_ || count < size;
        return count;
    }
    virtual std::size_t FS_fwrite(const void *, std::size_t) { return 0; }
    virtual bool FS_setmode(int) { return true; }
    virtual std::size_t FS_vfprintf(const char *, va_list) { return 0; }
    virtual int FS_ferror() { return 0; }
    virtual int FS_fflush() { return 0; }
    virtual char *FS_fgets(char *to, int size)
    {
        if (size <= 0)
            return nullptr;
        int n = 0;
        while (n + 1 < size && at_ < bytes_.size())
            if ((to[n++] = char(bytes_[at_++])) == '\n')
                break;
        to[n] = 0;
        end_ = end_ || (n + 1 < size && at_ == bytes_.size() && (!n || to[n - 1] != '\n'));
        return n ? to : nullptr;
    }
    virtual int FS_GetSectorSize() { return 1; }

  private:
    Bytes bytes_;
    std::size_t at_ = 0;
    bool end_ = false;
};

constexpr std::size_t openExSlot = 59, fopenSlot = 108;
using OpenEx = void *(*)(void *, const char *, const char *, unsigned, const char *, char **);
using Fopen = void *(*)(void *, const char *, const char *, unsigned, std::int64_t *);
OpenEx originalOpenEx = nullptr;
Fopen originalFopen = nullptr;
void **object = nullptr;
void *originalTable = nullptr;
std::vector<void *> table;

// The bytes the current thread's second OpenEx pass hands to FS_fopen.
thread_local const Bytes *offered = nullptr;
thread_local bool taken = false;

void *hookedFopen(void *self, const char *name, const char *options, unsigned flags, std::int64_t *size)
{
    if (const auto file = originalFopen(self, name, options, flags, size); file || !offered || taken)
        return file;
    taken = true;
    if (size)
        *size = std::int64_t(offered->size());
    return new MemoryFile(*offered);
}

// //PATHID/relative and relative name the same game file.
std::string_view relativeName(std::string_view name)
{
    const auto slash = [](char c) { return c == '/' || c == '\\'; };
    if (name.size() > 2 && slash(name[0]) && slash(name[1]))
        if (const auto end = name.find_first_of("/\\", 2); end != name.npos)
            return name.substr(end + 1);
    return name;
}
std::string describe(void *file)
{
    const auto at = reinterpret_cast<std::uint64_t>(file);
    if (!file)
        return "missing";
    if (peek<std::uint32_t>(at + 0x88) != 0x43464861u)
        return "open, unknown handle layout";
    const auto size = " size " + std::to_string(peek<std::int64_t>(at + 0x68).value_or(-1));
    if (peek<std::int32_t>(at + 0x18) == -1)
        return "disk" + size;
    return "vpk " + std::to_string(peek<std::int32_t>(at + 0x64).value_or(-1));
}

void *hookedOpenEx(void *self, const char *name, const char *options, unsigned flags, const char *pathID,
                   char **resolved)
{
    if (paksReady)
        paks.observe();
    auto file = originalOpenEx(self, name, options, flags, pathID, resolved);
    std::string result = describe(file);
    const std::string_view mode = options ? options : "";
    if (!file && paksReady && name && mode.starts_with('r') && mode.find('+') == mode.npos)
    {
        std::string why;
        const auto guid = rsr::string_to_guid(relativeName(name));
        if (const auto bytes = paks.payload(guid, why))
        {
            const auto outer = offered;
            const auto outerTaken = taken;
            offered = &*bytes, taken = false;
            file = originalOpenEx(self, name, options, flags, pathID, resolved);
            result = file && taken ? "PAK MEMORY guid " + hex(guid) + " size " + std::to_string(bytes->size())
                                   : "wrap asset " + hex(guid) + " exists but the engine " +
                                         (taken ? "refused the memory file" : "never reached FS_fopen");
            offered = outer, taken = outerTaken;
        }
        else if (!why.empty())
            result = "missing; wrap asset " + hex(guid) + " not served: " + why;
    }
    const auto line = "open \"" + std::string(name ? name : "") + "\" mode " + std::string(mode) + " path " +
                      (pathID ? pathID : "-") + " -> " + result;
    writeLog(line);
    static plugin_output::Counter opens("file_opens");
    opens.hit();
    plugin_output::say(plugin_output::Level::detail, line);
    return file;
}

bool hook(void *files)
{
    object = static_cast<void **>(files);
    originalTable = *object;
    const auto from = static_cast<void **>(originalTable);
    const auto all = sections();
    // The table ends at the first entry that is not engine code.
    std::size_t count = 0;
    for (;; ++count)
    {
        const auto entry = peek<const std::uint8_t *>(reinterpret_cast<std::uint64_t>(from + count));
        if (!entry || std::none_of(all.begin(), all.end(), [&](const Section &s) {
                return s.code && *entry >= s.begin && *entry < s.end;
            }))
            break;
    }
    log("filesystem table: " + std::to_string(count) + " functions");
    if (count <= fopenSlot)
        return false;
    table.assign(from - 1, from + count); // the entry before a table is its type information
    originalOpenEx = reinterpret_cast<OpenEx>(table[1 + openExSlot]);
    originalFopen = reinterpret_cast<Fopen>(table[1 + fopenSlot]);
    table[1 + openExSlot] = reinterpret_cast<void *>(&hookedOpenEx);
    table[1 + fopenSlot] = reinterpret_cast<void *>(&hookedFopen);
    const bool set = InterlockedCompareExchangePointer(object, table.data() + 1, originalTable) == originalTable;
    for (const auto &[name, slot] : {std::pair{"file open", openExSlot}, std::pair{"file open on disk", fopenSlot}})
        if (set)
            plugin_output::hook_set(name, from + slot);
        else
            plugin_output::hook_failed(name, from + slot, "another plugin changed the filesystem's table meanwhile");
    return set;
}
}

extern "C" __declspec(dllexport) bool PluginInstance_OnLoad(const char *, const char *sdkName)
{
    try
    {
        plugin_output::start("ResourcePakFileProbe");
        std::wstring executable(32768, L'\0'); // the longest path Windows has
        const auto length = GetModuleFileNameW(nullptr, executable.data(), DWORD(executable.size()));
        if (!length || length == executable.size())
        {
            plugin_output::warn("Not started: Windows does not tell the path of the game");
            return false;
        }
        executable.resize(length);
        logPath = fs::path(executable).parent_path() / "platform" / "ResourcePakFileProbe.log";
        started = GetTickCount64();
        using GetFactory = const Factory *(*)();
        const auto sdk = GetModuleHandleA(sdkName);
        const auto getFactory = sdk ? reinterpret_cast<GetFactory>(GetProcAddress(sdk, "GetFactorySystem")) : nullptr;
        const auto factory = getFactory ? getFactory() : nullptr;
        if (!factory || std::string_view(factory->GetVersion()) != "VFactorySystem002")
        {
            log("FAIL not started: the SDK does not offer VFactorySystem002");
            return false;
        }
        const auto files = factory->GetFactory("VFileSystem017");
        if (!files)
        {
            log("FAIL not started: the SDK does not offer VFileSystem017");
            return false;
        }
        log("probe loaded in " + fs::path(executable).filename().string());
        paksReady = paks.resolve();
        if (paksReady)
            paks.observe();
        // Open files and threads inside a hook can outlive an unload, so the code stays mapped.
        HMODULE self = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                                reinterpret_cast<const wchar_t *>(&hookedOpenEx), &self))
        {
            log("FAIL not started: the plugin could not keep itself loaded");
            return false;
        }
        const bool hooked = hook(files);
        log(hooked ? "file opens are logged" : "FAIL file opens are NOT logged: the filesystem table was not recognised");
        return hooked;
    }
    catch (const std::exception &error)
    {
        plugin_output::warn("Not started: %s", error.what());
        return false;
    }
}

extern "C" __declspec(dllexport) bool PluginInstance_OnUnload()
{
    if (object && !table.empty())
        InterlockedCompareExchangePointer(object, originalTable, table.data() + 1);
    plugin_output::stop();
    return true;
}
