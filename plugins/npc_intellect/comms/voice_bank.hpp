// The voice bank in the running game, see voice_bank_core.hpp for what it is. While it is in use the game is given the
// second project where it asks its sound library for its own, and the bank stands in the bank list of the mod. Both or
// none: the list is written only when the project can be given, and is taken away again with it. The game's own files
// are never written.
#pragma once

#include "../core/module.hpp"

namespace npci
{
// Once, when the plugin loads: the game loads its sound project later. Says in the log what it did and why.
void voice_bank_start(Host& host, const char* settings_file);

// Gives the game its own project back and takes the bank out of the list.
void voice_bank_stop();

struct VoiceBankState
{
    bool in_use = false;   // the list is written and the project is given when the game asks
    unsigned given = 0;    // how often the game asked so far
};
VoiceBankState voice_bank_state();
} // namespace npci
