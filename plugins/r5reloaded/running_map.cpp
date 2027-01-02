// A new playlist, the matchmaking and menus mount the archive of a map they expect, to save time later. Mounting one releases the
// other, and with it the files the engine uses in place: the nodes of the world's collision are read straight from the archive's
// memory. The engine holds this back only by the state of its client, which a dedicated server does not have, so "launchplaylist"
// with players in the level took the world from under them and the next movement crashed. While a level runs, its archive stays. The
// start of the next level mounts what it needs itself, after the old world is gone.
#include "fixes.hpp"
#include "foundation/plugin_output.hpp"

namespace
{
using Mount = std::uintptr_t(const char *archive, const char *map, bool optional);
Mount *original = nullptr;
const char *mounted = nullptr;
const int *serverState = nullptr, *hostState = nullptr;
constexpr int serverActive = 2, hostRuns = 4; // ss_active and HS_RUN of the engine

plugin_output::Counter &kept()
{
    static plugin_output::Counter counter("running_map_kept");
    return counter;
}

std::uintptr_t mount(const char *archive, const char *map, bool optional)
{
    // A level change has left the run state when it mounts, so only requests from the middle of a level are held back.
    if (*serverState < serverActive || *hostState != hostRuns || !*mounted || std::strcmp(archive, mounted) == 0)
        return original(archive, map, optional);
    if (kept().hit())
        plugin_output::line("running_map_kept", {{"count", kept().count()}, {"runs", mounted}, {"asked", archive}});
    return 0;
}

fixes::Result set(const fixes::Game &game)
{
    auto *function = game.find("the mount of a map's archive", "44 88 44 24 18 53 55 56 57 41 57 48 83 EC 20 48 8B E9 48 8B F2 48 8B 0D");
    auto *name = game.find("the name of the mounted archive",
                           "48 8D 1D ?? ?? ?? ?? 4C 8B C5 48 85 C0 48 8B C3 44 0F 45 FF 4C 2B C3");
    // "Is a local server active": cmp state, 2; setge al; ret
    auto *server = game.find("the state of the server", "83 3D ?? ?? ?? ?? 02 0F 9D C0 C3 CC CC CC CC CC 80 3D ?? ?? ?? ?? 00 74");
    // "Is the game shutting down": the current or the next state of the host is 5
    auto *host = game.find("the state of the host", "83 3D ?? ?? ?? ?? 05 74 0C 83 3D ?? ?? ?? ?? 05 74 03 32 C0 C3 B0 01 C3");
    mounted = reinterpret_cast<const char *>(fixes::target(name + 3));
    // The distance counts from the instruction's end, which is 1 byte after it here.
    serverState = reinterpret_cast<const int *>(fixes::target(server + 2) + 1);
    hostState = reinterpret_cast<const int *>(fixes::target(host + 2) + 1);
    // The SDK hooks this place too, for the packages of mods. This hook goes in front of it, so nothing of a held back request runs.
    const auto before = fixes::hook_owner(function);
    original = reinterpret_cast<Mount *>(function);
    fixes::attach(reinterpret_cast<void **>(&original), reinterpret_cast<void *>(mount));
    plugin_output::hook_set("mount of a map's archive", function);
    plugin_output::value("running_map", [] {
        return std::string(mounted) + ", server state " + std::to_string(*serverState) + ", host state " + std::to_string(*hostState) +
               ", kept " + std::to_string(kept().count());
    });
    return {fixes::Outcome::set, "the archive of a running level stays mounted, in front of: " + before};
}

void remove()
{
    fixes::detach(reinterpret_cast<void **>(&original), reinterpret_cast<void *>(mount));
}
}

const fixes::Fix fixes::runningMap{"running_map", set, remove};
