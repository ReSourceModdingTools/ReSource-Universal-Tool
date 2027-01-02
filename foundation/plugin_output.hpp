// What a native plugin tells whoever debugs the game: lines in the console and the log file, and its state on request.
// Every plugin in plugins/ uses this file. It needs Windows only, not the SDK's source.
//
// Each line is "[PluginName] event name=value name=value", so that a program can read it. Text with spaces or = stands
// in double quotes, with \" and \\ inside. Something wrong has problem="what and why". Lines from before the SDK is there are kept and handed over, in order,
// when it is; the debugger gets them at once. The console commands plugin_state and plugin_verbose of PluginLoader
// reach every loaded DLL that was built with this file.
#pragma once

#include "own_file.hpp"

#include <atomic>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

// What 1 part of the DLL has to say. A plugin of its own has 1 part. In a pack (foundation/plugin_pack.hpp) each part is
// compiled with RUT_PART, its name as an identifier, and RUT_PART_FILE, the file name of the DLL it is on its own: every
// call of its sources then goes to its own lines and its own state. Code that the parts share speaks for the part that is
// being started on that thread, else for the pack.
#ifndef RUT_PART
#define RUT_PART whole_plugin
#define RUT_PART_FILE nullptr
#endif

namespace plugin_output
{
struct Part;

// 1 name=value of a line. Numbers, true and false, or text, which gets its quotes here.
struct Field
{
    Field(std::string_view name, std::string_view text);
    Field(std::string_view name, const char *text) : Field(name, std::string_view(text ? text : ""))
    {
    }
    Field(std::string_view name, const std::string &text) : Field(name, std::string_view(text))
    {
    }
    template <class Number, std::enable_if_t<std::is_arithmetic_v<Number>, int> = 0>
    Field(std::string_view name, Number number)
    {
        if constexpr (std::is_same_v<Number, bool>)
            text_ = std::string(name) + (number ? "=true" : "=false");
        else if constexpr (std::is_floating_point_v<Number>)
            text_ = real(name, static_cast<double>(number));
        else
            text_ = std::string(name) + "=" + std::to_string(number);
    }
    std::string text_;

private:
    static std::string real(std::string_view name, double number);
};

enum class Level
{
    detail,
    log,
    warn
};

// "r5apex.exe+0x1234", or the bare address when it belongs to no module.
std::string place(const void *address);

// Empty when the bytes at the address are the expected ones, otherwise "expected 48 8B, found 90 90".
// In a list, a number outside of 0 to 255 stands for any byte and is shown as ??.
std::string difference(const void *address, const void *expected, std::size_t size);
std::string difference(const void *address, const std::vector<int> &expected);

// The bytes at an address without the jumps that hooks of this DLL put there, so that a 2nd part on the same function still
// knows it. Shorter than "size" when the memory cannot be read.
std::vector<unsigned char> original_bytes(const void *address, std::size_t size);
// What the hook manager of a pack keeps for that: the bytes from before its hook, and nothing once it is gone.
void remember_original(const void *address, std::vector<unsigned char> bytes);

namespace core
{
// The part with this file name, made at the first call. Null is the DLL as a whole.
Part &part(const wchar_t *file);
// The part that this thread starts now, else the whole.
Part &current();
// Makes "part" the current one of this thread and returns the one before. Null for the whole.
Part *enter(Part *part);

void start(Part &part, const char *name);
void stop(Part &part);
const std::string &name(Part &part);
std::wstring file(Part &part);
bool verbose(Part &part);
void write(Part &part, Level level, std::string_view text);
void write(Part &part, Level level, const char *format, va_list args);
void line(Part &part, const char *name, std::initializer_list<Field> fields, std::string_view problem);
void warnings_to(Part &part, void (*reader)(const char *text));
void hook_set(Part &part, std::string_view name, const void *address, const char *kind);
void hook_failed(Part &part, std::string_view name, const void *address, std::string_view reason, const char *kind);
void hook_removed(Part &part, std::string_view name);
bool matches(Part &part, std::string_view name, const void *address, const std::vector<unsigned char> &expected,
             const char *kind);
void event(Part &part, const char *name, std::initializer_list<Field> fields, std::string_view problem);
void value(Part &part, std::string_view name, std::function<std::string()> read);
bool has_hook(std::string_view name); // set by any part
std::string last_error(Part &part);
void not_needed(Part &part, std::string_view reason);
std::string not_needed(Part &part); // the reason, empty when the part did not say it

class Counter
{
public:
    Counter(Part &part, const char *name);
    Counter(const Counter &) = delete;
    Counter &operator=(const Counter &) = delete;
    // True when the new count is 1, 10, 100 and so on, the moments worth a line.
    bool hit();
    std::uint64_t count() const
    {
        return count_;
    }

private:
    std::atomic<std::uint64_t> count_{0};
};
} // namespace core

inline namespace RUT_PART
{
inline Part &part()
{
    static Part &made = core::part(RUT_PART_FILE);
    return RUT_PART_FILE ? made : core::current();
}

// First call of a plugin. Prints the name and the build, which is the start of the SHA-256 of the DLL as
// plugins/build_plugin.ps1 prints it. Without a name the file name of the DLL is used.
inline void start(const char *name = nullptr)
{
    core::start(part(), name);
}

// Last call of a plugin.
inline void stop()
{
    core::stop(part());
}

inline const std::string &name()
{
    return core::name(part());
}

// The file name of the DLL that holds only this plugin, which data files are named after. In a pack it is still that one.
inline std::wstring file()
{
    return core::file(part());
}

// Free text, which always comes: "log text=..." and "warning problem=...". It needs no line end and no name of the
// plugin. A warning is also counted, and kept as "last_error" of the state.
inline void log(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    core::write(part(), Level::log, format, args);
    va_end(args);
}

inline void warn(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    core::write(part(), Level::warn, format, args);
    va_end(args);
}

// This program has nothing for the plugin to do, for example a dedicated server for a part that draws. Say it and let
// PluginInstance_OnLoad return false: a pack then lists the part as "not_needed" and not as failed.
inline void not_needed(std::string_view reason)
{
    core::not_needed(part(), reason);
}

// Lines ("detail text=...") that come only while the plugin is verbose: a line "*" or its name in plugin_output.txt beside the DLL, or the
// console command plugin_verbose.
inline bool verbose()
{
    return core::verbose(part());
}

inline void detail(const char *format, ...)
{
    if (!verbose())
        return;
    va_list args;
    va_start(args, format);
    core::write(part(), Level::detail, format, args);
    va_end(args);
}

// 1 line that always comes: "name fields". With a problem it is a warning.
inline void line(const char *name, std::initializer_list<Field> fields, std::string_view problem = {})
{
    core::line(part(), name, fields, problem);
}

// For a plugin that builds its text itself.
inline void say(Level level, std::string_view text)
{
    if (level != Level::detail || verbose())
        core::write(part(), level, text);
}

// For a plugin whose own log starts a line with "FAIL" when something did not work: such a line is a warning.
inline void report(std::string_view text)
{
    say(text.rfind("FAIL", 0) == 0 ? Level::warn : Level::log, text);
}

// Also gets the text of every warning. Null for nobody.
inline void warnings_to(void (*reader)(const char *text))
{
    core::warnings_to(part(), reader);
}

// A hook, a patch or a callback of this plugin. "kind" is the word that stands in the line and in the state.
inline void hook_set(std::string_view name, const void *address, const char *kind = "hook")
{
    core::hook_set(part(), name, address, kind);
}
inline void hook_failed(std::string_view name, const void *address, std::string_view reason, const char *kind = "hook")
{
    core::hook_failed(part(), name, address, reason, kind);
}
inline void hook_removed(std::string_view name)
{
    core::hook_removed(part(), name);
}

// True when the bytes at the address are the expected ones. Otherwise the hook or patch is reported as not set, with the
// expected and the found bytes.
inline bool matches(std::string_view name, const void *address, const std::vector<unsigned char> &expected,
                    const char *kind = "patch")
{
    return core::matches(part(), name, address, expected, kind);
}

// Something that can happen often. Lives as long as the plugin; its count is part of the state.
class Counter : public core::Counter
{
public:
    explicit Counter(const char *name) : core::Counter(part(), name)
    {
    }
};

// The same for an event that is not in a hot path: counts it and prints "name fields count=N" at those moments, or each
// time while the plugin is verbose. The name is 1 word in lower case with _. With a problem it is a warning.
inline void event(const char *name, std::initializer_list<Field> fields = {}, std::string_view problem = {})
{
    core::event(part(), name, fields, problem);
}

// A row of the state. A function is asked each time the state is read, on the game's main thread.
inline void value(std::string_view name, std::function<std::string()> read)
{
    core::value(part(), name, std::move(read));
}
inline void value(std::string_view name, std::string text)
{
    value(name, std::function<std::string()>([text = std::move(text)] { return text; }));
}
} // namespace RUT_PART
} // namespace plugin_output

// What PluginLoader calls in each loaded DLL. "request" is state, verbose_on, verbose_off or connect; "part" is a part
// of the plugin's name or of the DLL's, empty for every plugin. Each line of the answer goes to "answer"; the
// state ends with "state_end count=N". Returns how many parts of the
// DLL were meant and know the request, 1 at most for a plugin of its own.
extern "C" __declspec(dllexport) int ResourcePluginControl(const char *request, const char *part,
                                                           void (*answer)(void *to, const char *line), void *to);
