// The voice bank: the recorded lines live in a sound bank that RUT makes from the user's own game files. The game
// plays a bank only when its sound project has a row for it and its bank list names it. The game's own project file is
// never changed: RUT writes a second project that has the row, and a list of what it wrote (voice-bank.json). This part
// decides whether that second project may be used, and what the bank list says. Engine-free.
//
// The second project is made from 1 state of the game's project. When that file is another one today (a sound mod was
// added or removed, the game was repaired), the second project is stale and is not used, and the bank is not listed:
// the game then starts as if the voice bank was never made, and soldiers stay silent until RUT makes it again.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "../data/settings_json.hpp"

namespace npci
{
// voice-bank.json. Every path is inside the game folder, written from it.
struct VoiceBank
{
    std::string project;            // the project that has the rows of the banks
    std::string stock_file;         // the game's project it was made from
    std::uint64_t stock_size = 0;
    std::string stock_sha256;       // lower case hex
    std::string bank_list;          // the bank list of the mod, written while the project is in use
    std::vector<std::string> banks; // names in that list
    std::vector<std::string> files; // everything RUT wrote
};

bool read_voice_bank(std::string_view text, VoiceBank& out, Problems& problems);

// A path the plugin may read or write: inside the game folder, nothing that leads out of it.
bool inside_game(std::string_view path);

// The same file of the game, whatever the case and the slashes.
bool same_game_path(std::string_view left, std::string_view right);

// The text of a bank list with these banks, in the form the game's own list has.
std::string bank_list_text(const std::vector<std::string>& banks);

// Lower case hex of the SHA-256 of `size` bytes.
std::string sha256_hex(const unsigned char* bytes, std::size_t size);

// Empty when the second project fits the game as it is now and every file is there. Else the reason, ready to log.
std::string why_not_usable(const VoiceBank& bank, const std::filesystem::path& game);
} // namespace npci
