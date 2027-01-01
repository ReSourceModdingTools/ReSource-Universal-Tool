// What a native plugin tells whoever debugs the game: lines in the console and the log file, and its state on request.
// Every plugin in plugins/ uses this file. It needs Windows only, not the SDK's source.
//
// Each line is "[PluginName] event name=value name=value", so that a program can read it. Text with spaces or = stands
// in double quotes, with \" and \\ inside. Something wrong has problem="what and why". Lines from before the SDK is there are kept and handed over, in order,
// when it is; the debugger gets them at once. The console commands plugin_state and plugin_verbose of PluginLoader
// reach every loaded DLL that was built with this file.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace plugin_output
{
// First call of a plugin. Prints the name and the build, which is the start of the SHA-256 of the DLL as
// plugins/build_plugin.ps1 prints it. Without a name the file name of the DLL is used.
void start(const char *name = nullptr);

// Last call of a plugin.
void stop();

const std::string &name();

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

// Free text, which always comes: "log text=..." and "warning problem=...". It needs no line end and no name of the
// plugin. A warning is also counted, and kept as "last_error" of the state.
void log(const char *format, ...);
void warn(const char *format, ...);

// Lines ("detail text=...") that come only while the plugin is verbose: a line "*" or its name in plugin_output.txt beside the DLL, or the
// console command plugin_verbose.
void detail(const char *format, ...);
bool verbose();

// 1 line that always comes: "name fields". With a problem it is a warning.
void line(const char *name, std::initializer_list<Field> fields, std::string_view problem = {});

// For a plugin that builds its text itself.
enum class Level
{
    detail,
    log,
    warn
};
void say(Level level, std::string_view text);

// For a plugin whose own log starts a line with "FAIL" when something did not work: such a line is a warning.
void report(std::string_view text);

// Also gets the text of every warning. Null for nobody.
void warnings_to(void (*reader)(const char *text));

// A hook, a patch or a callback of this plugin. "kind" is the word that stands in the line and in the state.
void hook_set(std::string_view name, const void *address, const char *kind = "hook");
void hook_failed(std::string_view name, const void *address, std::string_view reason, const char *kind = "hook");
void hook_removed(std::string_view name);

// "r5apex.exe+0x1234", or the bare address when it belongs to no module.
std::string place(const void *address);

// Empty when the bytes at the address are the expected ones, otherwise "expected 48 8B, found 90 90".
// In a list, a number outside of 0 to 255 stands for any byte and is shown as ??.
std::string difference(const void *address, const void *expected, std::size_t size);
std::string difference(const void *address, const std::vector<int> &expected);

// True when the bytes at the address are the expected ones. Otherwise the hook or patch is reported as not set, with the
// expected and the found bytes.
bool matches(std::string_view name, const void *address, const std::vector<unsigned char> &expected,
             const char *kind = "patch");

// Something that can happen often. Lives as long as the plugin; its count is part of the state.
class Counter
{
public:
    explicit Counter(const char *name);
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

// The same for an event that is not in a hot path: counts it and prints "name fields count=N" at those moments, or each
// time while the plugin is verbose. The name is 1 word in lower case with _. With a problem it is a warning.
void event(const char *name, std::initializer_list<Field> fields = {}, std::string_view problem = {});

// A row of the state. A function is asked each time the state is read, on the game's main thread.
void value(std::string_view name, std::string text);
void value(std::string_view name, std::function<std::string()> read);
} // namespace plugin_output

// What PluginLoader calls in each loaded DLL. "request" is state, verbose_on, verbose_off or connect; "part" is a part
// of the plugin's name or of the DLL's, empty for every plugin. Each line of the answer goes to "answer"; the
// state ends with "state_end count=N". Returns 1 when this plugin was meant and knows the request.
extern "C" __declspec(dllexport) int ResourcePluginControl(const char *request, const char *part,
                                                           void (*answer)(void *to, const char *line), void *to);
