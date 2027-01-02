// What R5 Reloaded's engine lacks, 1 fix per source file. Each one finds its own places in the game's file, looks whether the
// running game already has it, and reports for itself. A fix that cannot be set leaves the others alone.
#pragma once

#include "foundation/plugin_mods.hpp"

#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>

namespace fixes
{
enum class Outcome
{
    set,
    notNeeded, // the game, its SDK or another plugin does it already
    watching   // changes nothing, only tells what it reads
};

struct Result
{
    Outcome outcome;
    std::string detail;
};

struct Fix
{
    const char *name;
    Result (*set)(const class Game &); // throws the reason when it cannot be set
    void (*remove)();                  // null when there is nothing to take back; not called after "not needed"
};

// The game's code: looked up in the file, because hooks change the function starts in memory.
class Game
{
public:
    explicit Game(const std::filesystem::path &executable);
    // Throws when the pattern is not there exactly once.
    unsigned char *find(const char *what, const char *pattern) const;
    const std::filesystem::path &folder() const { return folder_; }
    const std::filesystem::path &executable() const { return executable_; }

private:
    modfiles::Code code_;
    unsigned char *image_;
    std::filesystem::path executable_, folder_;
};

template <class Value> Value read(const void *address)
{
    Value value;
    std::memcpy(&value, address, sizeof(value));
    return value;
}
// What an instruction with a 32 bit distance points at. "distance" is where that number stands, at the instruction's end.
inline unsigned char *target(unsigned char *distance)
{
    return distance + 4 + read<std::int32_t>(distance);
}

// The module or place that a changed function start jumps to.
std::string hook_owner(const unsigned char *function);
// The loaded DLL of the game's folder, other than this one, whose file holds the text; empty when there is none. Tells an SDK that
// does something itself from one that does not.
std::string module_with(std::string_view text);
// Throws the reason when it fails.
void attach(void **original, void *replacement);
void detach(void **original, void *replacement);
void write(void *code, std::uint32_t value);

extern const Fix ziplineGuard, itemOwnership, itemLimit, modelTable, modPlaylists, modAutoload, debugBoxes, fakePlayer, chatBuilder,
    serverPassword, networkSlots, networkTables, runningMap;
}
