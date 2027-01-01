// ResourceSquirrelCompile: rewire compile host for RUT.
// Loaded by the SDK PluginLoader from plugin-packages/plugins.txt, only while RUT runs a compile.
// Inert unless RUT_SQUIRREL_COMPILE names a job folder (the variable is set only on processes RUT starts).
// The game's own VMs compile; this plugin records results, file writes and window behaviour:
//  - functions are found by the r5sdk byte patterns, never by address
//  - SQCONTEXT comes from CSquirrelVM::Init(s, context, time);
//    the file from Script_LoadScriptFile(s, path, name, flags)
//  - every file the process writes after load is journaled (first touch backed up) so RUT can restore it
//  - in the client, top-level windows stay hidden and never take focus
#include <windows.h>
#include <winternl.h>
#include <detours.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "../../foundation/plugin_output.hpp"

namespace fs = std::filesystem;
namespace
{

// ---------------------------------------------------------------- job files
fs::path job;
std::mutex lock;
std::set<std::wstring> touched; // lower-case paths already journaled
unsigned reportContexts = 0;    // bit per SQCONTEXT index this process reports
bool hideWindows = false;
size_t backups = 0;
thread_local bool inside = false; // our own file work must not journal itself

std::string utf8(std::wstring_view w)
{
    if (w.empty())
        return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}
std::string field(std::string_view v)
{ // tab separated records: escape separators
    std::string o;
    o.reserve(v.size());
    for (char c : v)
    {
        if (c == '\\')
            o += "\\\\";
        else if (c == '\t')
            o += "\\t";
        else if (c == '\n')
            o += "\\n";
        else if (c == '\r')
            o += "\\r";
        else
            o += c;
    }
    return o;
}
void append(const wchar_t *file, const std::string &line)
{
    const bool was = inside;
    inside = true;
    if (FILE *f = _wfopen((job / file).c_str(), L"ab"))
    {
        fwrite(line.data(), 1, line.size(), f);
        fputc('\n', f);
        fclose(f);
    }
    inside = was;
}
void event(const std::string &line)
{
    {
        std::lock_guard g(lock);
        append(L"events.txt", line);
    }
    // The files the SDK's log writes are no part of the compile.
    const bool was = inside;
    inside = true;
    const bool failed = line.rfind("fail\t", 0) == 0 || line.rfind("error\t", 0) == 0 || line.rfind("fatal\t", 0) == 0;
    plugin_output::say(failed ? plugin_output::Level::warn : plugin_output::Level::log, line);
    inside = was;
}

// ---------------------------------------------------------------- write journal
std::wstring lower(std::wstring s)
{
    for (auto &c : s)
        c = (wchar_t)towlower(c);
    return s;
}
std::optional<std::wstring> drivePath(std::wstring p)
{ // NT or Win32 path to X:\..., nothing for devices and pipes
    if (p.rfind(L"\\??\\", 0) == 0 || p.rfind(L"\\\\?\\", 0) == 0)
        p = p.substr(4);
    if (p.size() < 3 || !iswalpha(p[0]) || p[1] != L':' || (p[2] != L'\\' && p[2] != L'/'))
        return std::nullopt;
    for (auto &c : p)
        if (c == L'/')
            c = L'\\';
    return p;
}
std::optional<std::wstring> handlePath(HANDLE h)
{
    std::wstring b(1024, L'\0');
    for (;;)
    {
        const DWORD n = GetFinalPathNameByHandleW(h, b.data(), (DWORD)b.size(), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
        if (!n)
            return std::nullopt;
        if (n < b.size())
        {
            b.resize(n);
            return drivePath(b);
        }
        b.resize(n + 1);
    }
}
std::optional<std::wstring> objectPath(const OBJECT_ATTRIBUTES *a)
{
    if (!a || !a->ObjectName || !a->ObjectName->Buffer)
        return std::nullopt;
    std::wstring name(a->ObjectName->Buffer, a->ObjectName->Length / sizeof(wchar_t));
    if (a->RootDirectory)
    {
        auto root = handlePath(a->RootDirectory);
        if (!root)
            return std::nullopt;
        return drivePath(*root + L"\\" + name);
    }
    return drivePath(name);
}
bool ours(const std::wstring &p)
{
    const auto j = lower(job.wstring());
    const auto l = lower(p);
    return l.rfind(j, 0) == 0;
}
// First touch of an existing file: copy it aside. Later touches are already covered.
void beforeWrite(const std::wstring &p)
{
    if (ours(p))
        return;
    std::lock_guard g(lock);
    const auto key = lower(p);
    if (touched.count(key))
        return;
    const DWORD attributes = GetFileAttributesW(p.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES)
        return; // created later; journaled as new after the call
    touched.insert(key);
    if (attributes & FILE_ATTRIBUTE_DIRECTORY)
        return;
    const bool was = inside;
    inside = true;
    const auto copy = job / L"backup" / std::to_wstring(++backups);
    const bool ok = CopyFileW(p.c_str(), copy.c_str(), FALSE) != 0;
    append(L"journal.txt", ok ? "M\t" + field(utf8(p)) + "\t" + field(utf8(copy.wstring())) : "X\t" + field(utf8(p)));
    inside = was;
}
void created(const std::wstring &p, bool directory)
{
    if (ours(p))
        return;
    std::lock_guard g(lock);
    const auto key = lower(p);
    if (!touched.insert(key).second)
        return;
    append(L"journal.txt", (directory ? "D\t" : "N\t") + field(utf8(p)));
}

constexpr ULONG writeAccess = FILE_WRITE_DATA | FILE_APPEND_DATA | GENERIC_WRITE | GENERIC_ALL | DELETE;
constexpr ULONG openOnly = 1; // FILE_OPEN
constexpr ULONG directoryFile = 0x1, deleteOnClose = 0x1000;
constexpr ULONG_PTR fileCreated = 2;

using NtCreateFileFn = NTSTATUS(NTAPI *)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK, PLARGE_INTEGER,
                                         ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);
using NtOpenFileFn = NTSTATUS(NTAPI *)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK, ULONG, ULONG);
using NtSetInformationFileFn = NTSTATUS(NTAPI *)(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG, ULONG);
NtCreateFileFn realCreate = nullptr;
NtOpenFileFn realOpen = nullptr;
NtSetInformationFileFn realSetInformation = nullptr;

NTSTATUS NTAPI hookCreate(PHANDLE h, ACCESS_MASK access, POBJECT_ATTRIBUTES a, PIO_STATUS_BLOCK io, PLARGE_INTEGER size,
                          ULONG attributes, ULONG share, ULONG disposition, ULONG options, PVOID ea, ULONG eaLength)
{
    if (inside)
        return realCreate(h, access, a, io, size, attributes, share, disposition, options, ea, eaLength);
    inside = true;
    const bool writes = (access & writeAccess) || disposition != openOnly || (options & deleteOnClose);
    std::optional<std::wstring> path = writes ? objectPath(a) : std::nullopt;
    if (path && !(options & directoryFile))
        beforeWrite(*path);
    const NTSTATUS status = realCreate(h, access, a, io, size, attributes, share, disposition, options, ea, eaLength);
    if (path && NT_SUCCESS(status) && io && io->Information == fileCreated)
        created(*path, (options & directoryFile) != 0);
    inside = false;
    return status;
}
NTSTATUS NTAPI hookOpen(PHANDLE h, ACCESS_MASK access, POBJECT_ATTRIBUTES a, PIO_STATUS_BLOCK io, ULONG share,
                        ULONG options)
{
    if (inside || !((access & writeAccess) || (options & deleteOnClose)) || (options & directoryFile))
        return realOpen(h, access, a, io, share, options);
    inside = true;
    if (auto path = objectPath(a))
        beforeWrite(*path);
    inside = false;
    return realOpen(h, access, a, io, share, options);
}
struct RenameInformation
{
    union {
        BOOLEAN ReplaceIfExists;
        ULONG Flags;
    };
    HANDLE RootDirectory;
    ULONG FileNameLength;
    WCHAR FileName[1];
};
NTSTATUS NTAPI hookSetInformation(HANDLE h, PIO_STATUS_BLOCK io, PVOID info, ULONG length, ULONG klass)
{
    constexpr ULONG rename = 10, link = 11, disposition = 13, dispositionEx = 64, renameEx = 65;
    if (inside || !info ||
        (klass != rename && klass != link && klass != disposition && klass != dispositionEx && klass != renameEx))
        return realSetInformation(h, io, info, length, klass);
    inside = true;
    std::optional<std::wstring> target;
    if (auto source = handlePath(h); source && klass != link)
        beforeWrite(*source);
    if (klass == rename || klass == renameEx || klass == link)
    {
        const auto *r = static_cast<const RenameInformation *>(info);
        UNICODE_STRING name{(USHORT)r->FileNameLength, (USHORT)r->FileNameLength, const_cast<PWSTR>(r->FileName)};
        OBJECT_ATTRIBUTES a{sizeof(a), r->RootDirectory, &name};
        if ((target = objectPath(&a)))
            beforeWrite(*target);
    }
    const NTSTATUS status = realSetInformation(h, io, info, length, klass);
    if (target && NT_SUCCESS(status))
        created(*target, false);
    inside = false;
    return status;
}

// ---------------------------------------------------------------- unobtrusive client window
using CreateWindowExWFn = HWND(WINAPI *)(DWORD, LPCWSTR, LPCWSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE,
                                         LPVOID);
using CreateWindowExAFn = HWND(WINAPI *)(DWORD, LPCSTR, LPCSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE,
                                         LPVOID);
using ShowWindowFn = BOOL(WINAPI *)(HWND, int);
using SetForegroundWindowFn = BOOL(WINAPI *)(HWND);
using SetWindowPosFn = BOOL(WINAPI *)(HWND, HWND, int, int, int, int, UINT);
using HwndFn = HWND(WINAPI *)(HWND);
CreateWindowExWFn realCreateWindowW = CreateWindowExW;
CreateWindowExAFn realCreateWindowA = CreateWindowExA;
ShowWindowFn realShowWindow = ShowWindow;
SetForegroundWindowFn realSetForeground = SetForegroundWindow;
SetWindowPosFn realSetWindowPos = SetWindowPos;
HwndFn realSetActiveWindow = SetActiveWindow;
HwndFn realSetFocus = SetFocus;
bool topLevel(HWND w)
{
    return w && !(GetWindowLongPtrW(w, GWL_STYLE) & WS_CHILD);
}
HWND WINAPI hookCreateWindowW(DWORD ex, LPCWSTR c, LPCWSTR n, DWORD style, int x, int y, int w, int h, HWND parent,
                              HMENU m, HINSTANCE i, LPVOID p)
{
    if (!(style & WS_CHILD))
    {
        style &= ~WS_VISIBLE;
        ex |= WS_EX_NOACTIVATE;
    }
    return realCreateWindowW(ex, c, n, style, x, y, w, h, parent, m, i, p);
}
HWND WINAPI hookCreateWindowA(DWORD ex, LPCSTR c, LPCSTR n, DWORD style, int x, int y, int w, int h, HWND parent,
                              HMENU m, HINSTANCE i, LPVOID p)
{
    if (!(style & WS_CHILD))
    {
        style &= ~WS_VISIBLE;
        ex |= WS_EX_NOACTIVATE;
    }
    return realCreateWindowA(ex, c, n, style, x, y, w, h, parent, m, i, p);
}
BOOL WINAPI hookShowWindow(HWND w, int command)
{
    return realShowWindow(w, topLevel(w) ? SW_HIDE : command);
}
BOOL WINAPI hookSetForeground(HWND)
{
    return TRUE;
}
HWND WINAPI hookSetActiveWindow(HWND w)
{
    return topLevel(w) ? GetActiveWindow() : realSetActiveWindow(w);
}
HWND WINAPI hookSetFocus(HWND w)
{
    return topLevel(w) ? GetFocus() : realSetFocus(w);
}
BOOL WINAPI hookSetWindowPos(HWND w, HWND after, int x, int y, int cx, int cy, UINT flags)
{
    if (topLevel(w))
    {
        flags &= ~SWP_SHOWWINDOW;
        flags |= SWP_NOACTIVATE;
        if (after == HWND_TOPMOST || after == HWND_TOP)
            flags |= SWP_NOZORDER;
    }
    return realSetWindowPos(w, after, x, y, cx, cy, flags);
}
// Engine errors end the process; record them and return instead of waiting on a dialog nobody sees.
using MessageBoxAFn = int(WINAPI *)(HWND, LPCSTR, LPCSTR, UINT);
using MessageBoxWFn = int(WINAPI *)(HWND, LPCWSTR, LPCWSTR, UINT);
MessageBoxAFn realMessageBoxA = MessageBoxA;
MessageBoxWFn realMessageBoxW = MessageBoxW;
void event(const std::string &line);
std::string field(std::string_view v);
int WINAPI hookMessageBoxA(HWND, LPCSTR body, LPCSTR title, UINT)
{
    event("fatal\t" + field(title ? title : "") + "\t" + field(body ? body : ""));
    return IDOK;
}
int WINAPI hookMessageBoxW(HWND, LPCWSTR body, LPCWSTR title, UINT)
{
    event("fatal\t" + field(utf8(title ? title : L"")) + "\t" + field(utf8(body ? body : L"")));
    return IDOK;
}
BOOL CALLBACK hideExisting(HWND w, LPARAM)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid == GetCurrentProcessId() && topLevel(w))
        realShowWindow(w, SW_HIDE);
    return TRUE;
}

// ---------------------------------------------------------------- patterns (r5sdk definitions)
// Patterns describe the shipped code, so scan the executable's file image: the SDK has already detoured
// some of these functions in memory. Matches are mapped back to the loaded module by RVA.
struct Image
{
    uint8_t *base = nullptr;
    std::vector<uint8_t> code;
    size_t rva = 0;
};
Image text()
{
    Image m;
    m.base = reinterpret_cast<uint8_t *>(GetModuleHandleW(nullptr));
    wchar_t exe[32768]{};
    GetModuleFileNameW(nullptr, exe, (DWORD)std::size(exe));
    std::vector<uint8_t> file;
    std::error_code size_error;
    const auto size = fs::file_size(exe, size_error);
    if (FILE *f = size_error ? nullptr : _wfopen(exe, L"rb"))
    {
        file.resize(size_t(size));
        file.resize(fread(file.data(), 1, file.size(), f));
        fclose(f);
    }
    if (file.size() < sizeof(IMAGE_DOS_HEADER))
        return m;
    const auto lfanew = reinterpret_cast<const IMAGE_DOS_HEADER *>(file.data())->e_lfanew;
    if (lfanew < 0 || size_t(lfanew) > file.size() || file.size() - size_t(lfanew) < sizeof(IMAGE_NT_HEADERS))
        return m;
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(file.data() + lfanew);
    const auto *s = IMAGE_FIRST_SECTION(nt);
    const size_t table = size_t(reinterpret_cast<const uint8_t *>(s) - file.data());
    if (table > file.size() ||
        (file.size() - table) / sizeof(IMAGE_SECTION_HEADER) < nt->FileHeader.NumberOfSections)
        return m;
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s)
        if (!memcmp(s->Name, ".text", 6) && s->PointerToRawData <= file.size() &&
            s->SizeOfRawData <= file.size() - s->PointerToRawData)
        {
            m.code.assign(file.begin() + s->PointerToRawData, file.begin() + s->PointerToRawData + s->SizeOfRawData);
            m.rva = s->VirtualAddress;
        }
    return m;
}
std::vector<int> parse(std::string_view p)
{
    std::vector<int> out;
    for (size_t i = 0; i < p.size();)
    {
        if (p[i] == ' ')
        {
            ++i;
            continue;
        }
        if (p[i] == '?')
        {
            out.push_back(-1);
            while (i < p.size() && p[i] == '?')
                ++i;
            continue;
        }
        out.push_back(std::stoi(std::string(p.substr(i, 2)), nullptr, 16));
        i += 2;
    }
    return out;
}
// The pattern must match exactly once; anything else means the build differs from what the SDK describes.
std::optional<size_t> findOffset(const Image &m, std::string_view pattern)
{
    const auto p = parse(pattern);
    std::optional<size_t> hit;
    if (p.empty() || p.size() > m.code.size())
        return std::nullopt;
    // Jump between occurrences of the first fixed byte instead of testing every offset.
    const auto anchor = std::find_if(p.begin(), p.end(), [](int b) { return b >= 0; });
    const size_t lead = size_t(anchor - p.begin()), last = m.code.size() - p.size();
    for (size_t i = 0; i <= last; ++i)
    {
        if (anchor != p.end())
        {
            const auto *at = static_cast<const uint8_t *>(
                memchr(m.code.data() + i + lead, *anchor, last - i + 1));
            if (!at)
                break;
            i = size_t(at - m.code.data()) - lead;
        }
        size_t k = 0;
        while (k < p.size() && (p[k] < 0 || m.code[i + k] == p[k]))
            ++k;
        if (k == p.size())
        {
            if (hit)
                return std::nullopt;
            hit = i;
        }
    }
    return hit;
}
uint8_t *find(const Image &m, std::string_view pattern)
{
    const auto o = findOffset(m, pattern);
    return o ? m.base + m.rva + *o : nullptr;
}
uint8_t *call(const Image &m, std::string_view pattern)
{ // follow the E8 the pattern starts with, using the file bytes
    const auto o = findOffset(m, pattern);
    if (!o || m.code[*o] != 0xE8)
        return nullptr;
    int32_t rel;
    memcpy(&rel, &m.code[*o + 1], 4);
    return m.base + m.rva + *o + 5 + rel;
}

// ---------------------------------------------------------------- script hooks
enum : int
{
    server = 0,
    client = 1,
    ui = 2
};
const char *contextName(int c)
{
    return c == server ? "SERVER" : c == client ? "CLIENT" : c == ui ? "UI" : "UNKNOWN";
}
std::unordered_map<void *, int> vmContext;
thread_local int currentContext = -1;
thread_local const char *currentPath = nullptr;
bool reported(int c)
{
    return c >= 0 && (reportContexts >> c & 1);
}
int contextOf(void *vm)
{
    std::lock_guard g(lock);
    auto it = vmContext.find(vm);
    return it == vmContext.end() ? -1 : it->second;
}

struct GameFileSystem;
GameFileSystem *gameFiles = nullptr;
using CreateInterface = void *(*)(const char *, int *);
struct Factory
{
    virtual void AddFactory(void *(*)(), const char *) const = 0;
    virtual void *GetFactory(const char *) const = 0;
    virtual const char *GetVersion() const = 0;
};
struct GameFileSystem
{ // initial IFileSystem slots, SDK order (as in core_script_overrides)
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

using InitFn = bool (*)(void *, int, float);
using PrecompileFn = bool (*)(void *);
using LoadFileFn = bool (*)(void *, const char *, const char *, int64_t);
using CompileErrorFn = void (*)(void *, const char *, const char *, uint64_t, int64_t);
using ErrorLineFn = void (*)(const char *, uint64_t, char *, int64_t);
InitFn realInit = nullptr;
PrecompileFn realServerPrecompile = nullptr, realClientPrecompile = nullptr;
LoadFileFn realLoadFile = nullptr;
CompileErrorFn realCompileError = nullptr;
ErrorLineFn errorLine = nullptr;

bool hookInit(void *s, int context, float time)
{
    {
        std::lock_guard g(lock);
        vmContext[s] = context;
    }
    const int was = currentContext;
    currentContext = context;
    if (reported(context))
        event(std::string("vm\t") + contextName(context));
    const bool ok = realInit(s, context, time);
    currentContext = was;
    return ok;
}
bool precompile(PrecompileFn real, void *vm, int context)
{
    const int was = currentContext;
    currentContext = context;
    if (reported(context))
        event(std::string("begin\t") + contextName(context));
    const bool ok = real(vm);
    if (reported(context))
        event(std::string("end\t") + contextName(context) + (ok ? "\t1" : "\t0"));
    currentContext = was;
    return ok;
}
bool hookServerPrecompile(void *vm)
{
    return precompile(realServerPrecompile, vm, server);
} // SDK: the server variant ignores vm
bool hookClientPrecompile(void *vm)
{
    return precompile(realClientPrecompile, vm, contextOf(vm));
}
bool hookLoadFile(void *s, const char *path, const char *name, int64_t flags)
{
    const char *was = currentPath;
    const int context = currentContext;
    currentPath = path;
    if (currentContext < 0)
        currentContext = contextOf(s);
    const bool ok = realLoadFile(s, path, name, flags);
    currentPath = was;
    currentContext = context;
    return ok;
}
void hookCompileError(void *v, const char *error, const char *file, uint64_t line, int64_t column)
{
    if (reported(currentContext))
    {
        char source[1024]{};
        if (errorLine && file)
            errorLine(file, (uint32_t)line, source, sizeof(source) - 1);
        std::string relative = currentPath ? currentPath : "", full;
        if (gameFiles && currentPath)
        {
            char resolved[4096]{};
            const bool was = inside;
            inside = true;
            if (const char *r =
                    gameFiles->RelativePathToFullPath(currentPath, "GAME", resolved, sizeof(resolved), 0, nullptr))
                full = r;
            inside = was;
        }
        // SDK prints line and column with %d: both are 32-bit values in wider registers
        event(std::string("error\t") + contextName(currentContext) + "\t" + std::to_string((uint32_t)line) + "\t" +
              std::to_string((int32_t)column) + "\t" + field(full) + "\t" + field(relative) + "\t" +
              field(file ? file : "") + "\t" + field(error ? error : "") + "\t" + field(source));
    }
    realCompileError(v, error, file, line, column);
}

// ---------------------------------------------------------------- session log folder
// The SDK opens platform/logs/<session> before plugins load; report it from our own open handles.
void reportLogFolder(const fs::path &game)
{
    using Query = NTSTATUS(NTAPI *)(HANDLE, ULONG, PVOID, ULONG, PULONG);
    auto query = reinterpret_cast<Query>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess"));
    if (!query)
        return;
    struct Entry
    {
        HANDLE value;
        ULONG_PTR count, pointers;
        ULONG access, type, attributes, reserved;
    };
    struct Snapshot
    {
        ULONG_PTR count, reserved;
        Entry entries[1];
    };
    std::vector<uint8_t> buffer(1 << 16);
    ULONG needed = 0;
    NTSTATUS st;
    while ((st = query(GetCurrentProcess(), 51, buffer.data(), (ULONG)buffer.size(), &needed)) == (NTSTATUS)0xC0000004L)
        buffer.resize((std::max)(size_t(needed), buffer.size() * 2));
    if (!NT_SUCCESS(st))
        return;
    const auto logs = lower((game / L"platform" / L"logs").wstring()) + L"\\";
    std::set<std::wstring> folders;
    const auto *s = reinterpret_cast<const Snapshot *>(buffer.data());
    for (ULONG_PTR i = 0; i < s->count; ++i)
    {
        const HANDLE h = s->entries[i].value;
        if (GetFileType(h) != FILE_TYPE_DISK)
            continue;
        if (auto p = handlePath(h); p && lower(*p).rfind(logs, 0) == 0)
            folders.insert(fs::path(*p).parent_path().wstring());
    }
    for (const auto &f : folders)
        event("logdir\t" + field(utf8(f)));
}

template <class T> bool attach(T &real, T hook)
{
    return DetourAttach(reinterpret_cast<PVOID *>(&real), reinterpret_cast<PVOID>(hook)) == NO_ERROR;
}
template <class T> void detach(T &real, T hook)
{
    if (real)
        DetourDetach(reinterpret_cast<PVOID *>(&real), reinterpret_cast<PVOID>(hook));
}
bool attached = false;

std::string readAll(const fs::path &p)
{
    std::string s;
    if (FILE *f = _wfopen(p.c_str(), L"rb"))
    {
        char b[4096];
        size_t n;
        while ((n = fread(b, 1, sizeof(b), f)))
            s.append(b, n);
        fclose(f);
    }
    return s;
}
} // namespace

extern "C" __declspec(dllexport) bool PluginInstance_OnLoad(const char *, const char *sdkName)
{
    plugin_output::start("ResourceSquirrelCompile");
    wchar_t value[32768]{};
    const DWORD n = GetEnvironmentVariableW(L"RUT_SQUIRREL_COMPILE", value, (DWORD)std::size(value));
    if (!n || n >= std::size(value))
    {
        plugin_output::log("Not needed: RUT did not start this game to compile scripts (RUT_SQUIRREL_COMPILE is not set)");
        return false; // stay unloaded
    }
    job = value;
    fs::create_directories(job / L"backup");

    // request.txt: key=value lines written by RUT
    std::string overlay;
    const auto request = readAll(job / L"request.txt");
    for (size_t at = 0; at < request.size();)
    {
        size_t end = request.find('\n', at);
        if (end == std::string::npos)
            end = request.size();
        std::string line = request.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        const auto eq = line.find('=');
        if (eq == std::string::npos)
            continue;
        const auto key = line.substr(0, eq), v = line.substr(eq + 1);
        if (key == "report")
            for (int c : {server, client, ui})
                if (v.find(contextName(c)) != std::string::npos)
                    reportContexts |= 1u << c;
        if (key == "overlay")
            overlay = v;
        if (key == "hide_windows")
            hideWindows = v == "1";
    }

    wchar_t exe[32768]{};
    GetModuleFileNameW(nullptr, exe, (DWORD)std::size(exe));
    const fs::path game = fs::path(exe).parent_path();
    if (HMODULE sdk = sdkName ? GetModuleHandleA(sdkName) : nullptr)
    {
        using GetFactory = Factory *(*)();
        auto get = reinterpret_cast<GetFactory>(GetProcAddress(sdk, "GetFactorySystem"));
        if (Factory *f = get ? get() : nullptr; f && std::string_view(f->GetVersion()) == "VFactorySystem002")
            gameFiles = static_cast<GameFileSystem *>(f->GetFactory("VFileSystem017"));
    }

    const Image m = text();
    realCompileError = reinterpret_cast<CompileErrorFn>(find(
        m, "48 89 5C 24 ?? 48 89 6C 24 ?? 48 89 74 24 ?? 48 89 7C 24 ?? 41 56 48 81 EC ?? ?? ?? ?? 48 8B D9 4C 8B F2"));
    errorLine =
        reinterpret_cast<ErrorLineFn>(find(m, "48 8B C4 55 56 48 8D A8 ?? ?? ?? ?? 48 81 EC ?? ?? ?? ?? 83 65 90 FC"));
    realInit = reinterpret_cast<InitFn>(call(m, "E8 ?? ?? ?? ?? 0F 28 74 24 ?? 48 89 1D ?? ?? ?? ??"));
    realServerPrecompile = reinterpret_cast<PrecompileFn>(call(m, "E8 ?? ?? ?? ?? 33 DB 88 05 ?? ?? ?? ??"));
    realClientPrecompile = reinterpret_cast<PrecompileFn>(call(m, "E8 ?? ?? ?? ?? 88 05 ?? ?? ?? ?? 33 C0"));
    realLoadFile = reinterpret_cast<LoadFileFn>(find(m, "48 8B C4 48 89 48 08 55 41 56 48 8D 68"));
    const std::pair<const char *, void *> needed[] = {{"SQVM_CompileError", (void *)realCompileError},
                                                      {"SQVM_GetErrorLine", (void *)errorLine},
                                                      {"CSquirrelVM::Init", (void *)realInit},
                                                      {"Script_PrecompileServerScripts", (void *)realServerPrecompile},
                                                      {"Script_PrecompileClientScripts", (void *)realClientPrecompile},
                                                      {"Script_LoadScriptFile", (void *)realLoadFile}};
    for (const auto &[name, at] : needed)
        if (!at)
        {
            plugin_output::hook_failed(name, nullptr, "its byte pattern is not in this game exactly once");
            event(std::string("fail\tpattern for ") + name + " did not match exactly once");
            return false;
        }

    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    realCreate = reinterpret_cast<NtCreateFileFn>(GetProcAddress(ntdll, "NtCreateFile"));
    realOpen = reinterpret_cast<NtOpenFileFn>(GetProcAddress(ntdll, "NtOpenFile"));
    realSetInformation = reinterpret_cast<NtSetInformationFileFn>(GetProcAddress(ntdll, "NtSetInformationFile"));

    DetourTransactionBegin();
    DetourUpdateThread(GetCurrentThread());
    bool ok = attach(realInit, hookInit) && attach(realServerPrecompile, hookServerPrecompile) &&
              attach(realClientPrecompile, hookClientPrecompile) && attach(realLoadFile, hookLoadFile) &&
              attach(realCompileError, hookCompileError) && attach(realCreate, hookCreate) &&
              attach(realOpen, hookOpen) && attach(realSetInformation, hookSetInformation) &&
              attach(realMessageBoxA, hookMessageBoxA) && attach(realMessageBoxW, hookMessageBoxW);
    if (ok && hideWindows)
        ok = attach(realCreateWindowW, hookCreateWindowW) && attach(realCreateWindowA, hookCreateWindowA) &&
             attach(realShowWindow, hookShowWindow) && attach(realSetForeground, hookSetForeground) &&
             attach(realSetWindowPos, hookSetWindowPos) && attach(realSetActiveWindow, hookSetActiveWindow) &&
             attach(realSetFocus, hookSetFocus);
    if (!ok || DetourTransactionCommit() != NO_ERROR)
    {
        DetourTransactionAbort();
        for (const auto &[name, at] : needed)
            plugin_output::hook_failed(name, at, "Detours could not set all hooks, so none is");
        event("fail\tcould not install hooks");
        return false;
    }
    attached = true;
    for (const auto &[name, at] : needed)
        plugin_output::hook_set(name, at, at == (void *)errorLine ? "address" : "hook");
    for (const auto &[name, at] : {std::pair{"NtCreateFile", (void *)realCreate}, std::pair{"NtOpenFile", (void *)realOpen},
                                   std::pair{"NtSetInformationFile", (void *)realSetInformation}})
        plugin_output::hook_set(name, at);
    plugin_output::value("windows", hideWindows ? "hidden" : "shown");
    if (hideWindows)
        EnumWindows(hideExisting, 0);

    if (!overlay.empty())
    {
        if (!gameFiles)
        {
            event("fail\tgame filesystem interface unavailable for the workspace overlay");
            return false;
        }
        gameFiles->AddSearchPath(overlay.c_str(), "GAME", 0 /*head*/);
        event("overlay\t" + field(overlay));
    }
    reportLogFolder(game);
    event("ready");
    return true;
}

extern "C" __declspec(dllexport) bool PluginInstance_OnUnload()
{
    if (!attached)
        return true;
    DetourTransactionBegin();
    DetourUpdateThread(GetCurrentThread());
    detach(realInit, hookInit);
    detach(realServerPrecompile, hookServerPrecompile);
    detach(realClientPrecompile, hookClientPrecompile);
    detach(realLoadFile, hookLoadFile);
    detach(realCompileError, hookCompileError);
    detach(realCreate, hookCreate);
    detach(realOpen, hookOpen);
    detach(realSetInformation, hookSetInformation);
    detach(realMessageBoxA, hookMessageBoxA);
    detach(realMessageBoxW, hookMessageBoxW);
    if (hideWindows)
    {
        detach(realCreateWindowW, hookCreateWindowW);
        detach(realCreateWindowA, hookCreateWindowA);
        detach(realShowWindow, hookShowWindow);
        detach(realSetForeground, hookSetForeground);
        detach(realSetWindowPos, hookSetWindowPos);
        detach(realSetActiveWindow, hookSetActiveWindow);
        detach(realSetFocus, hookSetFocus);
    }
    DetourTransactionCommit();
    attached = false;
    return true;
}
