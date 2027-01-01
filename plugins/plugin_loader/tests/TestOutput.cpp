// foundation/plugin_output: this program is the plugin and the SDK at the same time.
// It runs itself once more with "direct", where the SDK's own sink is offered as PluginLoader does.
#include "../../../foundation/plugin_output.hpp"

#include <windows.h>

#include <process.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace
{
struct Printed
{
    int type;
    std::string text;
};
std::vector<Printed> printed; // what the console got
std::vector<std::string> direct_lines;
bool sdk_ready = false, offer_direct = false;
int failures = 0;

void check(bool good, const std::string &what)
{
    if (!good)
    {
        ++failures;
        std::cout << "FAIL " << what << '\n';
        for (const auto &line : printed)
            std::cout << "  " << line.type << ' ' << line.text;
    }
}

std::string text_of(const char *format, va_list args)
{
    char text[4096];
    std::vsnprintf(text, sizeof text, format, args);
    return text;
}

struct System
{
    virtual void RunOperation(void *)
    {
    }
    virtual void CoreMsgV(int type, int, int, const char *, const char *format, va_list args, unsigned int, const char *)
    {
        printed.push_back({type, text_of(format, args)});
    }
} console;

struct Factory
{
    virtual void AddFactory(void *(*)(), const char *) const
    {
    }
    virtual void *GetFactory(const char *name) const
    {
        return std::strcmp(name, "VPluginSystem002") ? nullptr : &console;
    }
    virtual const char *GetVersion() const
    {
        return "VFactorySystem002";
    }
} factory;

void sink(int type, int, int, const char *, const char *format, va_list args, unsigned int, const char *)
{
    printed.push_back({type, text_of(format, args)});
    direct_lines.push_back(printed.back().text);
}
decltype(&sink) slot = &sink;

std::string last()
{
    return printed.empty() ? "" : printed.back().text;
}

std::vector<std::string> ask(const char *request, const char *part, int expected)
{
    std::vector<std::string> lines;
    const int answered = ResourcePluginControl(
        request, part, [](void *to, const char *line) { static_cast<std::vector<std::string> *>(to)->push_back(line); }, &lines);
    check(answered == expected, std::string("answers to ") + request + " " + part);
    return lines;
}

bool has(const std::vector<std::string> &lines, const std::string &wanted)
{
    for (const auto &line : lines)
        if (line == wanted)
            return true;
    return false;
}
} // namespace

extern "C" __declspec(dllexport) void *GetFactorySystem()
{
    return sdk_ready ? &factory : nullptr;
}

extern "C" __declspec(dllexport) void *ResourceConsoleSink()
{
    return offer_direct ? &slot : nullptr;
}

int main(int count, char **arguments)
{
    using namespace plugin_output;
    offer_direct = count > 1 && !std::strcmp(arguments[count - 1], "direct");

    // Before the SDK is there every line is kept.
    start("Example");
    log("first %d", 1);
    warn("bad \"thing\" in C:\\x\n");
    check(printed.empty(), "nothing is printed without the SDK");
    sdk_ready = true;
    ask("connect", "", 1);
    check(printed.size() == 3, "kept lines are handed over");
    if (printed.size() == 3)
    {
        check(printed[0].text.rfind("[Example] started build=", 0) == 0 && printed[0].type == 0, "the start comes first");
        check(printed[1].text == "[Example] log text=\"first 1\"\n" && printed[1].type == 0, "a line in order");
        check(printed[2].text == "[Example] warning problem=\"bad \\\"thing\\\" in C:\\\\x\"\n" && printed[2].type == 2,
              "a warning with quotes");
    }
    check(direct_lines.size() == (offer_direct ? 3u : 0u), "the way of the lines");

    line("values", {{"whole", -5}, {"big", 18446744073709551615ull}, {"real", 0.5}, {"yes", true}, {"text", "a=b"}, {"none", ""}, {"100% %s", "%s"}});
    check(last() == "[Example] values whole=-5 big=18446744073709551615 real=0.5 yes=true text=\"a=b\" none=\"\" 100%_%s=%s\n",
          "the format of the fields");

    // Detail only while verbose.
    const auto before = printed.size();
    detail("hidden");
    check(printed.size() == before, "detail is off");
    check(has(ask("verbose_on", "exam", 1), "[Example] verbose on=true"), "verbose is confirmed");
    detail("shown");
    check(last() == "[Example] detail text=shown\n", "detail is on");
    ask("verbose_off", "", 1);

    // Hooks and patches.
    const unsigned char code[] = {0x48, 0x8B, 0x05};
    check(difference(code, {0x48, -1, 0x05}).empty(), "any byte");
    check(difference(code, {0x48, -1, 0x06}) == "expected 48 ?? 06, found 48 8B 05", "expected and found bytes");
    check(difference(nullptr, {1}) == "expected 01, but the memory cannot be read", "unreadable memory");
    check(matches("good", code, {0x48, 0x8B}), "the same bytes");
    check(!matches("draw", code, {0x90}) && last().find("hook_not_set name=draw kind=patch at=") != last().npos &&
              last().find("problem=\"expected 90, found 48\"") != last().npos,
          "a patch that does not fit");
    hook_set("tick", reinterpret_cast<const void *>(&sink));
    check(last().find("[Example] hook_set name=tick kind=hook at=") == 0 && last().find("+0x") != last().npos, "a hook");

    // Counted events print at 1, 10, 100.
    const auto start_of_events = printed.size();
    for (int i = 0; i < 100; ++i)
        event("moved", {{"ent", 7}});
    check(printed.size() == start_of_events + 3 && last() == "[Example] moved ent=7 count=100\n", "counted events");
    event("lost", {}, "the entity is gone");
    check(printed.back().type == 2 && last() == "[Example] lost count=1 problem=\"the entity is gone\"\n", "an event that is a problem");
    static Counter calls("calls");
    int worth = 0;
    std::vector<std::thread> threads;
    std::atomic<int> total{0};
    for (int i = 0; i < 4; ++i)
        threads.emplace_back([&] {
            for (int n = 0; n < 250; ++n)
                total += calls.hit();
        });
    for (auto &thread : threads)
        thread.join();
    worth = total;
    check(calls.count() == 1000 && worth == 4, "a counter from several threads");

    // State.
    value("speed", [] { return std::string("12.5"); });
    value("broken", []() -> std::string { throw std::runtime_error("no map"); });
    const auto state = ask("state", "EXAMPLE", 1);
    for (const char *row : {"state hooks_active=1", "state hooks_not_set=1", "state count.calls=1000", "state count.moved=100",
                            "state speed=12.5", "state broken=\"could not be read: no map\"", "state warnings=3",
                            "state last_error=\"the entity is gone\"", "state verbose=false"})
        check(has(state, std::string("[Example] ") + row), row);
    check(!state.empty() && state.back() == "[Example] state_end count=" + std::to_string(state.size() - 1), "the end of the state");
    check(ask("state", "other", 0).empty(), "another plugin was meant");
    check(ask("unknown", "", 0).empty(), "a request it does not know");

    stop();
    check(last() == "[Example] unloaded\n", "the end");
    if (!offer_direct && _spawnl(_P_WAIT, arguments[0], "output", "direct", nullptr) != 0)
        ++failures;
    std::cout << (failures ? "FAIL" : "PASS") << " plugin output" << (offer_direct ? ", direct" : "") << '\n';
    return failures ? 1 : 0;
}
