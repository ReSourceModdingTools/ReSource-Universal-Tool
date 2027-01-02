// R5 Reloaded Engine Fixes: what R5 Reloaded's engine needs for the content that RUT makes. The fixes are in files of their own,
// fixes.hpp says what each has to do. The start and the state list every fix: set, not needed or refused, and why.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "fixes.hpp"
#include "sdk_link.hpp"
#include "foundation/plugin_output.hpp"

#include <iterator>
#include <vector>

namespace
{
// In order: a later one may need an earlier one and says so when that is missing.
const fixes::Fix *const all[] = {&fixes::ziplineGuard, &fixes::itemOwnership, &fixes::itemLimit, &fixes::modelTable,
                                   &fixes::modPlaylists,  &fixes::modAutoload,   &fixes::debugBoxes, &fixes::fakePlayer,
                                   &fixes::chatBuilder,   &fixes::serverPassword, &fixes::networkSlots,
                                   &fixes::networkTables, &fixes::runningMap};
std::vector<const fixes::Fix *> active;

void start(const fixes::Fix &fix, const fixes::Game &game)
{
    std::string state;
    try
    {
        const auto result = fix.set(game);
        state = result.outcome == fixes::Outcome::set ? "set" : result.outcome == fixes::Outcome::notNeeded ? "not needed" : "watching";
        if (result.outcome != fixes::Outcome::notNeeded && fix.remove)
            active.push_back(&fix);
        plugin_output::line("fix", {{"name", fix.name}, {"state", state}, {"detail", result.detail}});
        state += ": " + result.detail;
    }
    catch (const std::exception &error)
    {
        plugin_output::line("fix", {{"name", fix.name}, {"state", "refused"}}, error.what());
        state = std::string("refused: ") + error.what();
    }
    plugin_output::value(std::string("fix_") + fix.name, state);
}
}

extern "C" __declspec(dllexport) bool PluginInstance_OnLoad(const char *, const char *sdk)
{
    try
    {
        plugin_output::start("ResourceR5Reloaded");
        std::wstring path(32768, L'\0');
        path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
        const fixes::Game game{std::filesystem::path(path)};
        try
        {
            fixes::sdk::connect(sdk);
        }
        catch (const std::exception &error)
        {
            plugin_output::warn("Script functions cannot be added: %s", error.what());
        }
        for (const auto *fix : all)
            start(*fix, game);
        return true;
    }
    catch (const std::exception &error)
    {
        plugin_output::warn("Not started: %s", error.what());
        return false;
    }
}

extern "C" __declspec(dllexport) bool PluginInstance_OnUnload()
{
    fixes::sdk::disconnect();
    for (; !active.empty(); active.pop_back())
    {
        try
        {
            active.back()->remove();
        }
        catch (const std::exception &error)
        {
            plugin_output::warn("The fix %s stays: %s", active.back()->name, error.what());
        }
    }
    plugin_output::stop();
    return true;
}
