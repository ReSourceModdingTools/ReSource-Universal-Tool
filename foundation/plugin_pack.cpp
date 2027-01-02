#include "plugin_pack.hpp"

#include "plugin_output.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdio>
#include <exception>
#include <fstream>
#include <string>
#include <vector>

namespace
{
using plugin_output::Level;
using resource::kPackPartCount;
using resource::kPackParts;
using resource::PackPart;

enum class State
{
    waiting,
    running,
    off,
    covered,
    elsewhere,
    failed
};
const char *const kWords[] = {"waiting", "running", "off", "not_needed", "already_loaded", "failed"};

struct Row
{
    State state = State::waiting;
    std::string why;
};

std::vector<Row> g_rows;
bool g_loaded = false;

std::wstring own_path()
{
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<const wchar_t *>(&own_path), &self);
    std::wstring path(MAX_PATH, L'\0');
    for (;;)
    {
        const DWORD size = GetModuleFileNameW(self, path.data(), static_cast<DWORD>(path.size()));
        if (size < path.size())
        {
            path.resize(size);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

bool same(const std::wstring &left, const std::wstring &right)
{
    return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_EQUAL;
}

std::wstring stem(const std::wstring &file)
{
    const std::wstring ending = L".dll";
    return file.size() > ending.size() && same(file.substr(file.size() - ending.size()), ending)
               ? file.substr(0, file.size() - ending.size())
               : file;
}

std::string text_of(const std::wstring &text)
{
    std::string out(WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), static_cast<int>(out.size()), nullptr, nullptr);
    return out;
}

std::wstring wide_of(const std::string &text)
{
    std::wstring out(MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), static_cast<int>(out.size()));
    return out;
}

// Which parts are wanted. The file is shared by every pack beside it, so a name from another pack is not an error.
std::vector<bool> wanted_parts(const std::wstring &dll)
{
    std::vector<bool> wanted;
    for (std::size_t i = 0; i < kPackPartCount; ++i)
        wanted.push_back(kPackParts[i].on);
    std::ifstream stream((dll.substr(0, dll.find_last_of(L"\\/") + 1) + L"plugin_parts.txt").c_str());
    int number = 0;
    for (std::string line; std::getline(stream, line);)
    {
        ++number;
        if (number == 1 && line.rfind("\xef\xbb\xbf", 0) == 0)
            line.erase(0, 3);
        line.erase(std::min(line.find('#'), line.size()));
        const auto first = line.find_first_not_of(" \t\r");
        if (first == std::string::npos)
            continue;
        line = line.substr(first, line.find_last_not_of(" \t\r") - first + 1);
        const auto gap = line.find_first_of(" \t");
        const std::string word = line.substr(0, gap);
        const std::string name = gap == std::string::npos ? "" : line.substr(line.find_first_not_of(" \t", gap));
        if ((word != "on" && word != "off") || name.empty())
        {
            plugin_output::warn("plugin_parts.txt line %d is not \"on NAME\" or \"off NAME\": %s", number, line.c_str());
            continue;
        }
        for (std::size_t i = 0; i < kPackPartCount; ++i)
            if (same(stem(kPackParts[i].file), stem(wide_of(name))))
                wanted[i] = word == "on";
    }
    return wanted;
}

// What a broken part did. The codes of Windows are not C++ exceptions, so they are caught apart.
struct Broken
{
    DWORD code = 0;
    void *at = nullptr;
};

int note(const EXCEPTION_POINTERS *what, Broken &broken)
{
    broken.code = what->ExceptionRecord->ExceptionCode;
    broken.at = what->ExceptionRecord->ExceptionAddress;
    return broken.code == EXCEPTION_BREAKPOINT ? EXCEPTION_CONTINUE_SEARCH : EXCEPTION_EXECUTE_HANDLER;
}

template <class Call> bool call_cpp(Call &call, std::string &why)
{
    try
    {
        return call();
    }
    catch (const std::exception &problem)
    {
        why = std::string("it threw: ") + problem.what();
    }
    catch (...)
    {
        why = "it threw something that is not a std::exception";
    }
    return false;
}

template <class Call> bool call_guarded(Call &call, std::string &why, Broken &broken)
{
    __try
    {
        return call_cpp(call, why);
    }
    __except (note(GetExceptionInformation(), broken))
    {
        return false;
    }
}

// Runs 1 function of a part as that part, and never lets what goes wrong there reach the others.
template <class Call> bool run_as(const PackPart &part, Call call, std::string &why)
{
    auto &speaker = plugin_output::core::part(part.file);
    auto *const before = plugin_output::core::enter(&speaker);
    Broken broken;
    const bool good = call_guarded(call, why, broken);
    plugin_output::core::enter(before);
    if (broken.code)
    {
        char code[32];
        std::snprintf(code, sizeof code, "0x%08lX", broken.code);
        why = std::string("it broke with ") + code + " at " + plugin_output::place(broken.at);
    }
    return good;
}

void start_part(std::size_t i, const char *self, const char *sdk, bool wanted)
{
    const PackPart &part = kPackParts[i];
    const std::string name = text_of(stem(part.file));
    Row &row = g_rows[i];
    const auto done = [&](State state, std::string why) {
        row = {state, why};
        plugin_output::line("part", {{"name", name}, {"state", kWords[static_cast<int>(state)]}, {"why", why}});
    };
    if (!wanted)
        return done(State::off, part.on ? "switched off in plugin_parts.txt" : "off unless plugin_parts.txt says on");
    if (GetModuleHandleW(part.file))
    {
        row = {State::elsewhere, text_of(part.file) + " is loaded as a plugin of its own"};
        plugin_output::line("part", {{"name", name}, {"state", "already_loaded"}},
                            row.why + ", so it is left out here. Take its line out of plugins.txt");
        return;
    }
    if (part.unless && plugin_output::core::has_hook(part.unless))
        return done(State::covered, std::string("another part has the hook ") + part.unless + ", which does the same");
    std::string why;
    if (run_as(part, [&] { return part.load(self, sdk); }, why))
    {
        row = {State::running, {}};
        plugin_output::line("part", {{"name", name}, {"state", "running"}});
        return;
    }
    if (const auto reason = plugin_output::core::not_needed(plugin_output::core::part(part.file)); why.empty() && !reason.empty())
        return done(State::covered, reason);
    if (why.empty())
        why = plugin_output::core::last_error(plugin_output::core::part(part.file));
    if (why.empty())
        why = "it did not say why";
    row = {State::failed, why};
    plugin_output::line("part", {{"name", name}, {"state", "failed"}}, name + " does not run: " + why);
}

std::string names_of(State state)
{
    std::string names;
    for (std::size_t i = 0; i < g_rows.size(); ++i)
        if (g_rows[i].state == state)
            names += (names.empty() ? "" : ", ") + text_of(stem(kPackParts[i].file));
    return names.empty() ? "none" : names;
}

std::size_t count_of(State state)
{
    std::size_t count = 0;
    for (const Row &row : g_rows)
        count += row.state == state;
    return count;
}
} // namespace

extern "C" __declspec(dllexport) bool ResourcePackRuns(const wchar_t *file)
{
    for (std::size_t i = 0; file && i < g_rows.size(); ++i)
        if (g_rows[i].state == State::running && same(stem(kPackParts[i].file), stem(file)))
            return true;
    return false;
}

extern "C" __declspec(dllexport) bool PluginInstance_OnLoad(const char *self, const char *sdk)
{
    if (g_loaded)
    {
        plugin_output::warn("Loaded a 2nd time. The 2nd start does nothing");
        return false;
    }
    g_loaded = true;
    plugin_output::start(resource::kPackName);
    g_rows.assign(kPackPartCount, {});
    for (const State state : {State::running, State::failed, State::off, State::covered, State::elsewhere})
        plugin_output::value(std::string("parts_") + kWords[static_cast<int>(state)], [state] { return names_of(state); });
    const std::vector<bool> wanted = wanted_parts(own_path());
    for (std::size_t i = 0; i < kPackPartCount; ++i)
        start_part(i, self, sdk, wanted[i]);
    plugin_output::line("parts", {{"total", kPackPartCount},
                                  {"running", count_of(State::running)},
                                  {"failed", count_of(State::failed)},
                                  {"off", count_of(State::off)},
                                  {"not_needed", count_of(State::covered)},
                                  {"already_loaded", count_of(State::elsewhere)}});
    // A failed part can have left something in the game that points here, so the DLL stays in any case.
    return true;
}

extern "C" __declspec(dllexport) bool PluginInstance_OnUnload()
{
    if (!g_loaded)
        return false;
    bool good = true;
    for (std::size_t i = g_rows.size(); i-- > 0;)
    {
        if (g_rows[i].state != State::running)
            continue;
        std::string why;
        if (!run_as(kPackParts[i], [&] { return kPackParts[i].unload(); }, why))
        {
            good = false; // the whole DLL stays then, as the part's own one would
            const std::string name = text_of(stem(kPackParts[i].file));
            plugin_output::line("part", {{"name", name}, {"state", "stays_loaded"}},
                                why.empty() ? std::string() : name + " could not be unloaded: " + why);
        }
        g_rows[i].state = State::waiting;
    }
    g_loaded = false;
    plugin_output::stop();
    return good;
}
