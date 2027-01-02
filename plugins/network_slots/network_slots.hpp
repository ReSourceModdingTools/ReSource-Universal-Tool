// Script network variables without the engine's fixed room: more variables per category and kind, more names, and more variables
// with a change callback. The same code works on the client and on the server, and needs no sizes: both sides count the variables
// that the scripts register, so a client and a server with the same scripts always agree.
//
// Used by the plugin that carries it on each game. It needs foundation/plugin_mods.cpp, foundation/plugin_output.cpp and Detours.
#pragma once

#include <filesystem>
#include <string>

namespace network_slots
{
// A text that is in every program file with this code. RUT and its modules look for it to know that a game has the room.
inline constexpr char marker[] = "resource-network-slots-unbounded-v1";

struct Result
{
    bool set = false; // false: another plugin of this game does it already, nothing was changed
    std::string detail;
};

// Before the first level starts. Throws the reason when it cannot be set; then nothing is changed.
Result start(const std::filesystem::path &executable);
// What is used now on both sides, for the console.
std::string state();
// Takes everything back. Only between levels.
void stop();
}
