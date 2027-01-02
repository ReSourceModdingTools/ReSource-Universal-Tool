#include "plugin_output.hpp"

#include "sdk_sources.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <bcrypt.h>
#include <psapi.h>

#include <algorithm>
#include <charconv>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

#pragma comment(lib, "bcrypt.lib")

namespace
{
using plugin_output::Field;
using plugin_output::Level;

// The plugin interface of the SDK, as far as a line needs it.
struct FactorySystem
{
    virtual void AddFactory(void *(*create)(), const char *name) const = 0;
    virtual void *GetFactory(const char *name) const = 0;
    virtual const char *GetVersion() const = 0;
};

struct PluginSystem
{
    virtual void RunOperation(void *operation) = 0;
    virtual void CoreMsgV(int type, int level, int context, const char *logger, const char *format, va_list args,
                          const unsigned int exit_code, const char *uptime) = 0;
};

struct Line
{
    bool warning;
    std::string text;
};

struct Hook
{
    std::string kind;
    const void *address;
    bool active;
    std::string reason;
};

// What the DLL has once, for all its parts.
struct Shared
{
    std::mutex mutex;
    std::string file;
    std::string build;
    std::deque<Line> held;
    bool handing_over = false;
    std::atomic<PluginSystem *> console{nullptr};
    std::vector<std::pair<std::wstring, std::unique_ptr<plugin_output::Part>>> parts; // the whole is the one without a name
    std::map<std::uintptr_t, std::vector<unsigned char>> originals;
};
} // namespace

struct plugin_output::Part
{
    std::wstring own_file; // of the DLL it is on its own, empty for the whole
    std::string name;
    ULONGLONG started = 0;
    std::atomic<bool> verbose{false};
    std::atomic<std::uint64_t> warnings{0};
    std::string last_error;
    std::string not_needed;
    std::atomic<void (*)(const char *)> warning_reader{nullptr};
    std::vector<std::pair<std::string, Hook>> hooks;
    std::vector<std::pair<std::string, const plugin_output::core::Counter *>> counters;
    std::map<std::string, std::uint64_t, std::less<>> events;
    std::vector<std::pair<std::string, std::function<std::string()>>> values;
};

namespace
{
using plugin_output::Part;

// Never destroyed: the game can still call a hook of the plugin while the process ends.
Shared &shared()
{
    static Shared &made = *new Shared;
    return made;
}

thread_local Part *entered = nullptr;

HMODULE self()
{
    HMODULE module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<const wchar_t *>(&self), &module);
    return module;
}

std::wstring path_of(HMODULE module)
{
    std::wstring path(MAX_PATH, L'\0');
    for (;;)
    {
        const DWORD size = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
        if (size < path.size())
        {
            path.resize(size);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

std::string utf8(std::wstring_view text)
{
    const int length = static_cast<int>(text.size());
    std::string result(WideCharToMultiByte(CP_UTF8, 0, text.data(), length, nullptr, 0, nullptr, nullptr), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), length, result.data(), static_cast<int>(result.size()), nullptr,
                        nullptr);
    return result;
}

std::wstring file_name(const std::wstring &path)
{
    return path.substr(path.find_last_of(L"\\/") + 1);
}

// The name when start was not called yet, so that a line from before it is not without one.
const std::string &name_locked(Part &d)
{
    if (d.name.empty())
    {
        const std::wstring name = d.own_file.empty() ? file_name(path_of(self())) : d.own_file;
        d.name = utf8(name.substr(0, name.find_last_of(L'.')));
    }
    return d.name;
}

std::string file_build(const std::wstring &path)
{
    std::ifstream stream(path.c_str(), std::ios::binary);
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::string text = "unknown";
    if (stream && BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 &&
        BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) >= 0)
    {
        std::vector<char> block(1 << 16);
        bool good = true;
        while (good && (stream.read(block.data(), static_cast<std::streamsize>(block.size())), stream.gcount() > 0))
            good = BCryptHashData(hash, reinterpret_cast<PUCHAR>(block.data()), static_cast<ULONG>(stream.gcount()),
                                  0) >= 0;
        unsigned char digest[32];
        if (good && BCryptFinishHash(hash, digest, sizeof digest, 0) >= 0)
        {
            text.clear();
            for (int i = 0; i < 6; ++i)
            {
                char pair[3];
                std::snprintf(pair, sizeof pair, "%02x", digest[i]);
                text += pair;
            }
        }
    }
    if (hash)
        BCryptDestroyHash(hash);
    if (algorithm)
        BCryptCloseAlgorithmProvider(algorithm, 0);
    return text;
}

bool same(std::string_view left, std::string_view right)
{
    return CompareStringA(LOCALE_INVARIANT, NORM_IGNORECASE, left.data(), static_cast<int>(left.size()), right.data(),
                          static_cast<int>(right.size())) == CSTR_EQUAL;
}

bool contains(std::string_view text, std::string_view part)
{
    for (std::size_t at = 0; at + part.size() <= text.size(); ++at)
        if (part.empty() || same(text.substr(at, part.size()), part))
            return true;
    return false;
}

// plugin_output.txt beside the DLL: 1 plugin name or * per line, # starts a comment.
bool verbose_by_file(const std::wstring &dll, std::string_view name)
{
    std::ifstream stream((dll.substr(0, dll.find_last_of(L"\\/") + 1) + L"plugin_output.txt").c_str());
    for (std::string line; std::getline(stream, line);)
    {
        line.resize((std::min)(line.find('#'), line.size()));
        const auto first = line.find_first_not_of(" \t\r\xef\xbb\xbf");
        if (first == std::string::npos)
            continue;
        line = line.substr(first, line.find_last_not_of(" \t\r") - first + 1);
        if (line == "*" || same(line, name))
            return true;
    }
    return false;
}

// CoreMsgVCallbackSink_t of the SDK (tier0/dbg.h), with its enums as the int they are: every console line goes through.
using Sink = void (*)(int type, int level, int context, const char *logger, const char *format, va_list args,
                      unsigned int exit_code, const char *uptime);

// Where the SDK keeps it. CoreMsgV puts a name of its own in front of a line and knows only the plugins the SDK loaded
// itself; for the others it is "!!! UNKNOWN PLUGIN !!!". PluginLoader, which loads those, therefore offers this way.
std::atomic<Sink *> direct{nullptr};

// Where a line says it comes from: from no part of the game. 3 is the engine, for an SDK without the list of names.
std::atomic<int> source{3};

// The SDK is the module that offers its factories. Its file name differs between builds, so it is not asked for.
PluginSystem *find_console()
{
    std::vector<HMODULE> modules(256);
    for (DWORD needed = 0;;)
    {
        const DWORD size = static_cast<DWORD>(modules.size() * sizeof(HMODULE));
        if (!K32EnumProcessModules(GetCurrentProcess(), modules.data(), size, &needed))
            return nullptr;
        modules.resize(needed / sizeof(HMODULE));
        if (needed <= size)
            break;
    }
    for (const HMODULE module : modules)
        if (const auto way = reinterpret_cast<Sink *(*)()>(GetProcAddress(module, "ResourceConsoleSink")))
            direct = way();
    for (const HMODULE module : modules)
    {
        const auto get = reinterpret_cast<void *(*)()>(GetProcAddress(module, "GetFactorySystem"));
        auto *const factory = get ? static_cast<FactorySystem *>(get()) : nullptr;
        // Another version lays its functions out differently. Calling into it would crash the game.
        if (factory && std::strcmp(factory->GetVersion(), "VFactorySystem002") == 0)
        {
            if (const int common = sdk_sources::read(module).common; common >= 0)
                source = common;
            return static_cast<PluginSystem *>(factory->GetFactory("VPluginSystem002"));
        }
    }
    return nullptr;
}

void send(PluginSystem &console, const Line &line)
{
    const auto pass = [&](const char *format, ...) {
        constexpr int notify = 2;  // LogLevel_t::LEVEL_NOTIFY
        const int common = source;
        va_list values;
        va_start(values, format);
        const int type = line.warning ? 2 : 0;
        const char *const logger = line.warning ? "sdk(warning)" : "sdk";
        Sink *const slot = direct;
        if (const Sink print = slot ? *slot : nullptr) // another plugin can stand in front of it, so it is read each time
            print(type, notify, common, logger, format, values, 0, nullptr);
        else
            console.CoreMsgV(type, notify, common, logger, format, values, 0, nullptr);
        va_end(values);
    };
    pass("%s\n", line.text.c_str());
}

// Sends what is held, in order. The lock is not kept while the SDK writes: another thread can be inside the SDK's log
// and on its way to here.
void hand_over(std::unique_lock<std::mutex> &lock, Shared &d)
{
    if (d.handing_over)
        return;
    PluginSystem *console = d.console;
    if (!console && (console = find_console()) == nullptr)
        return;
    d.handing_over = true;
    while (!d.held.empty())
    {
        std::deque<Line> lines;
        lines.swap(d.held);
        lock.unlock();
        for (const Line &line : lines)
            send(*console, line);
        lock.lock();
    }
    d.console = console;
    d.handing_over = false;
}

// Prints 1 event. "problem" is what went wrong in plain text, empty when nothing did.
void emit(Part &d, const std::string &event_and_fields, const std::string &problem = {})
{
    Shared &all = shared();
    const bool warning = !problem.empty();
    std::unique_lock lock(all.mutex);
    if (warning)
    {
        ++d.warnings;
        d.last_error = problem;
    }
    Line line{warning, "[" + name_locked(d) + "] " + event_and_fields};
    if (!all.console || IsDebuggerPresent())
        OutputDebugStringA((line.text + "\n").c_str());
    all.held.push_back(std::move(line));
    hand_over(lock, all);
    lock.unlock();
    if (const auto reader = warning ? d.warning_reader.load() : nullptr)
        reader(problem.c_str());
}

void write_line(Part &part, Level level, std::string_view text)
{
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
        text.remove_suffix(1);
    if (level == Level::warn)
        emit(part, "warning " + Field("problem", text).text_, text.empty() ? "unknown" : std::string(text));
    else
        emit(part, (level == Level::log ? "log " : "detail ") + Field("text", text).text_);
}

std::string formatted(const char *format, va_list args)
{
    va_list measure;
    va_copy(measure, args);
    const int size = std::vsnprintf(nullptr, 0, format, measure);
    va_end(measure);
    if (size < 0)
        return format;
    std::string text(static_cast<std::size_t>(size) + 1, '\0');
    std::vsnprintf(text.data(), text.size(), format, args);
    text.pop_back();
    return text;
}

bool worth_a_line(std::uint64_t count)
{
    while (count >= 10 && count % 10 == 0)
        count /= 10;
    return count == 1;
}

std::string hex(const std::vector<int> &bytes)
{
    std::string text;
    for (const int byte : bytes)
    {
        char pair[4] = "??";
        if (byte >= 0 && byte <= 0xFF)
            std::snprintf(pair, sizeof pair, "%02X", byte);
        text += (text.empty() ? "" : " ") + std::string(pair);
    }
    return text;
}

void put_hook(Part &d, std::string_view name, Hook hook)
{
    const std::lock_guard lock(shared().mutex);
    for (auto &row : d.hooks)
        if (row.first == name)
        {
            row.second = std::move(hook);
            return;
        }
    d.hooks.emplace_back(std::string(name), std::move(hook));
}

std::string line_of(const std::string &name, const Hook &hook)
{
    std::string text = Field("name", name).text_ + " " + Field("kind", hook.kind).text_;
    if (hook.address)
        text += " " + Field("at", plugin_output::place(hook.address)).text_;
    if (!hook.active)
        text += " " + Field("problem", hook.reason).text_;
    return text;
}

std::vector<std::string> state(Part &d)
{
    const Shared &all = shared();
    std::unique_lock lock(shared().mutex);
    const auto active = std::count_if(d.hooks.begin(), d.hooks.end(), [](const auto &row) { return row.second.active; });
    std::vector<std::string> rows{
        Field("file", all.file).text_,
        Field("build", all.build).text_,
        "running_seconds=" + std::to_string(d.started ? (GetTickCount64() - d.started) / 1000 : 0),
        std::string("verbose=") + (d.verbose ? "true" : "false"),
        "hooks_active=" + std::to_string(active),
        "hooks_not_set=" + std::to_string(static_cast<std::ptrdiff_t>(d.hooks.size()) - active),
    };
    for (const auto &[name, hook] : d.hooks)
        rows.push_back(line_of(name, hook) + (hook.active ? " active=true" : " active=false"));
    for (const auto &[name, counter] : d.counters)
        rows.push_back(Field("count." + name, counter->count()).text_);
    for (const auto &[name, count] : d.events)
        rows.push_back(Field("count." + name, count).text_);
    const auto values = d.values;
    const std::string error = d.last_error;
    lock.unlock(); // a value may print
    for (const auto &[name, read] : values)
    {
        std::string text;
        try
        {
            text = read();
        }
        catch (const std::exception &problem)
        {
            text = std::string("could not be read: ") + problem.what();
        }
        rows.push_back(Field(name, text).text_);
    }
    rows.push_back("warnings=" + std::to_string(d.warnings));
    rows.push_back(Field("last_error", error.empty() ? "none" : error).text_);
    return rows;
}
} // namespace

namespace plugin_output
{
Field::Field(std::string_view name, std::string_view text) : text_(name)
{
    // The name of a value can come from data. Between it and the next name there is only the = sign.
    for (char &letter : text_)
        if (static_cast<unsigned char>(letter) <= ' ' || letter == '=' || letter == '"')
            letter = '_';
    text_ += '=';
    bool plain = !text.empty();
    for (const char letter : text)
        plain = plain && static_cast<unsigned char>(letter) > ' ' && letter != '=' && letter != '"';
    if (plain)
    {
        text_ += text;
        return;
    }
    text_ += '"';
    for (const char letter : text)
        if (letter == '"' || letter == '\\')
            text_ += std::string("\\") + letter;
        else
            text_ += static_cast<unsigned char>(letter) < ' ' ? ' ' : letter; // a line stays 1 line
    text_ += '"';
}

std::string Field::real(std::string_view name, double number)
{
    char text[1100]; // the longest double has 309 digits before the point or 1074 after it
    const auto end = std::to_chars(text, text + sizeof text, number, std::chars_format::fixed).ptr;
    return Field(name, std::string_view(text, static_cast<std::size_t>(end - text))).text_;
}

namespace core
{
Part &part(const wchar_t *file)
{
    Shared &all = shared();
    const std::wstring_view wanted = file ? file : L"";
    const std::lock_guard lock(all.mutex);
    for (const auto &row : all.parts)
        if (row.first == wanted)
            return *row.second;
    auto made = std::make_unique<Part>();
    made->own_file = wanted;
    return *all.parts.emplace_back(std::wstring(wanted), std::move(made)).second;
}

Part &current()
{
    static Part &whole = part(nullptr);
    return entered ? *entered : whole;
}

Part *enter(Part *part)
{
    return std::exchange(entered, part);
}

void start(Part &d, const char *name)
{
    Shared &all = shared();
    const std::wstring path = path_of(self());
    std::unique_lock lock(all.mutex);
    if (all.build.empty())
    {
        all.file = utf8(file_name(path));
        all.build = file_build(path);
    }
    if (name)
        d.name = name;
    d.started = GetTickCount64();
    d.verbose = verbose_by_file(path, name_locked(d)) || verbose_by_file(path, all.file) ||
                (!d.own_file.empty() && verbose_by_file(path, utf8(d.own_file)));
    const std::string text = "started " + Field("build", all.build).text_ + " " + Field("file", all.file).text_ + " " +
                             Field("verbose", d.verbose.load()).text_;
    lock.unlock();
    emit(d, text);
}

void stop(Part &d)
{
    {
        const std::lock_guard lock(shared().mutex);
        d.hooks.clear();
        d.values.clear();
    }
    emit(d, "unloaded");
}

const std::string &name(Part &d)
{
    const std::lock_guard lock(shared().mutex);
    return name_locked(d);
}

std::wstring file(Part &d)
{
    return d.own_file.empty() ? file_name(path_of(self())) : d.own_file;
}

bool verbose(Part &d)
{
    return d.verbose;
}

void write(Part &d, Level level, std::string_view text)
{
    write_line(d, level, text);
}

void write(Part &d, Level level, const char *format, va_list args)
{
    write_line(d, level, formatted(format, args));
}

void line(Part &d, const char *name, std::initializer_list<Field> fields, std::string_view problem)
{
    std::string text = name;
    for (const Field &field : fields)
        text += " " + field.text_;
    if (!problem.empty())
        text += " " + Field("problem", problem).text_;
    emit(d, text, std::string(problem));
}

void warnings_to(Part &d, void (*reader)(const char *text))
{
    d.warning_reader = reader;
}

bool has_hook(std::string_view name)
{
    Shared &all = shared();
    const std::lock_guard lock(all.mutex);
    for (const auto &part : all.parts)
        for (const auto &row : part.second->hooks)
            if (row.second.active && row.first == name)
                return true;
    return false;
}

std::string last_error(Part &d)
{
    const std::lock_guard lock(shared().mutex);
    return d.last_error;
}

void not_needed(Part &d, std::string_view reason)
{
    {
        const std::lock_guard lock(shared().mutex);
        d.not_needed = reason;
    }
    line(d, "not_needed", {{"why", reason}}, {});
}

std::string not_needed(Part &d)
{
    const std::lock_guard lock(shared().mutex);
    return d.not_needed;
}
} // namespace core

std::string place(const void *address)
{
    char text[64];
    HMODULE module = nullptr;
    if (address && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                          GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                      static_cast<const wchar_t *>(address), &module))
    {
        std::snprintf(text, sizeof text, "+0x%llX",
                      static_cast<unsigned long long>(static_cast<const char *>(address) -
                                                      reinterpret_cast<const char *>(module)));
        return utf8(file_name(path_of(module))) + text;
    }
    std::snprintf(text, sizeof text, "0x%llX",
                  static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(address)));
    return text;
}

std::string difference(const void *address, const void *expected, std::size_t size)
{
    const auto *const bytes = static_cast<const unsigned char *>(expected);
    return difference(address, std::vector<int>(bytes, bytes + size));
}

namespace
{
std::string compared(const std::vector<unsigned char> &found, const std::vector<int> &expected)
{
    if (found.size() != expected.size())
        return "expected " + hex(expected) + ", but the memory cannot be read";
    bool same = true;
    for (std::size_t i = 0; i < found.size(); ++i)
        same = same && (expected[i] < 0 || expected[i] > 0xFF || expected[i] == found[i]);
    return same ? std::string()
                : "expected " + hex(expected) + ", found " + hex(std::vector<int>(found.begin(), found.end()));
}

std::vector<unsigned char> bytes_now(const void *address, std::size_t size)
{
    std::vector<unsigned char> found(size);
    SIZE_T read = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), address, found.data(), found.size(), &read) || read != found.size())
        found.clear();
    return found;
}
} // namespace

std::string difference(const void *address, const std::vector<int> &expected)
{
    return compared(original_bytes(address, expected.size()), expected);
}

std::vector<unsigned char> original_bytes(const void *address, std::size_t size)
{
    std::vector<unsigned char> found = bytes_now(address, size);
    const auto at = reinterpret_cast<std::uintptr_t>(address);
    Shared &all = shared();
    const std::lock_guard lock(all.mutex);
    for (const auto &[start, bytes] : all.originals)
        for (std::size_t i = 0; i < bytes.size(); ++i)
            if (start + i >= at && start + i - at < found.size())
                found[start + i - at] = bytes[i];
    return found;
}

void remember_original(const void *address, std::vector<unsigned char> bytes)
{
    Shared &all = shared();
    const std::lock_guard lock(all.mutex);
    if (bytes.empty())
        all.originals.erase(reinterpret_cast<std::uintptr_t>(address));
    else
        all.originals[reinterpret_cast<std::uintptr_t>(address)] = std::move(bytes);
}

namespace core
{
void hook_set(Part &d, std::string_view name, const void *address, const char *kind)
{
    const Hook hook{kind, address, true, {}};
    emit(d, "hook_set " + line_of(std::string(name), hook));
    put_hook(d, name, hook);
}

void hook_failed(Part &d, std::string_view name, const void *address, std::string_view reason, const char *kind)
{
    const Hook hook{kind, address, false, std::string(reason)};
    emit(d, "hook_not_set " + line_of(std::string(name), hook),
         std::string(kind) + " " + std::string(name) + " not set: " + std::string(reason));
    put_hook(d, name, hook);
}

void hook_removed(Part &d, std::string_view name)
{
    const std::lock_guard lock(shared().mutex);
    d.hooks.erase(std::remove_if(d.hooks.begin(), d.hooks.end(), [&](const auto &row) { return row.first == name; }),
                  d.hooks.end());
}

bool matches(Part &d, std::string_view name, const void *address, const std::vector<unsigned char> &expected,
             const char *kind)
{
    const std::vector<int> wanted(expected.begin(), expected.end());
    std::string problem = difference(address, wanted);
    // A patch writes over what is there now, so it needs the bytes themselves, not what is under a hook.
    if (problem.empty() && std::string_view(kind) == "patch" &&
        !(problem = compared(bytes_now(address, wanted.size()), wanted)).empty())
        problem += ", a hook of another part of this plugin";
    if (!problem.empty())
        hook_failed(d, name, address, problem, kind);
    return problem.empty();
}

Counter::Counter(Part &d, const char *name)
{
    const std::lock_guard lock(shared().mutex);
    d.counters.emplace_back(name, this);
}

bool Counter::hit()
{
    return worth_a_line(++count_);
}

void event(Part &d, const char *name, std::initializer_list<Field> fields, std::string_view problem)
{
    std::uint64_t count;
    {
        const std::lock_guard lock(shared().mutex);
        count = ++d.events[name];
    }
    if (!worth_a_line(count) && !d.verbose)
        return;
    std::string text = name;
    for (const Field &field : fields)
        text += " " + field.text_;
    text += " " + Field("count", count).text_;
    if (!problem.empty())
        text += " " + Field("problem", problem).text_;
    emit(d, text, std::string(problem));
}

void value(Part &d, std::string_view name, std::function<std::string()> read)
{
    const std::lock_guard lock(shared().mutex);
    for (auto &row : d.values)
        if (row.first == name)
        {
            row.second = std::move(read);
            return;
        }
    d.values.emplace_back(std::string(name), std::move(read));
}
} // namespace core
} // namespace plugin_output

extern "C" __declspec(dllexport) int ResourcePluginControl(const char *request, const char *part,
                                                           void (*answer)(void *to, const char *line), void *to)
{
    if (!request)
        return 0;
    Shared &all = shared();
    const std::string_view wanted = request;
    if (wanted != "connect" && wanted != "state" && wanted != "verbose_on" && wanted != "verbose_off")
        return 0;
    plugin_output::core::current(); // the whole is always there
    std::vector<Part *> parts;
    {
        const std::lock_guard lock(all.mutex);
        const bool whole_speaks =
            std::none_of(all.parts.begin(), all.parts.end(), [](const auto &row) { return row.second->started; });
        for (const auto &row : all.parts)
            if (row.second->started || (whole_speaks && row.first.empty()))
                parts.push_back(row.second.get());
    }
    int count = 0;
    for (Part *const one : parts)
    {
        Part &d = *one;
        const std::string name = plugin_output::core::name(d);
        if (part && *part && !contains(name, part) && !contains(all.file, part) && !contains(utf8(d.own_file), part))
            continue;
        ++count;
        const auto reply = [&](const std::string &text) {
            if (answer)
                answer(to, ("[" + name + "] " + text).c_str());
        };
        if (wanted == "connect")
        {
            std::unique_lock lock(all.mutex);
            hand_over(lock, all);
        }
        else if (wanted == "state")
        {
            const auto rows = state(d);
            for (const std::string &row : rows)
                reply("state " + row);
            reply("state_end count=" + std::to_string(rows.size()));
        }
        else
        {
            d.verbose = wanted == "verbose_on";
            reply(d.verbose ? "verbose on=true" : "verbose on=false");
        }
    }
    return count;
}
