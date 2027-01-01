#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

// Writes down what happens in the game: 1 record per call of a described function, into a ring in a file mapping, so a
// tool reads it at any time without asking the game, also after a crash or while the game hangs.
//
// Which functions, which values of them and where the time of the game is all comes from events-plan.json, which
// foundation/runtime_diagnostics/live_events.py makes from data files (RUT's own and those of mods) for exactly this
// program. Nothing about a game is known here.
namespace recorder
{
struct Source
{
    std::string name, problem; // problem: why it records nothing
};

// What the script values need to know of the game: the side a script machine belongs to, as 0, 1, 2, or -1.
using Side = int (*)(const void* vm);

// False with a reason when nothing is recorded at all. A source that cannot be used costs only itself.
bool open(const std::filesystem::path& folder, void* game, std::uint64_t started, Side side, std::string& reason);
const std::vector<Source>& sources();

// Switches a source on or off. `field` empty: every call; otherwise only calls whose field fits `wanted`, where * stands
// for any text. False: there is no such source or field.
bool set(const std::string& source, bool on, const std::string& field = {}, const std::string& wanted = {});

// Once per frame, so the cost of every source can be told in time.
void frame();
} // namespace recorder
