// Everything the plugin knows about 1 build of the game: where functions are and which bytes they start with,
// where fields are, and what the game's numbers are called. It all comes from bindings.json, so another game build
// is a new entry in that file and no new code. Engine-free.
// The file is profile/bindings.json, installed as platform/npc_intellect/bindings.json.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "../data/settings_json.hpp"

namespace npci
{
constexpr int kAnyByte = -1;

// A place in the game's code. `bytes` are what the plugin was made for; kAnyByte matches every byte.
struct Site
{
    std::uint32_t rva = 0;
    std::vector<int> bytes;
    // The SDK replaces some functions with a jump at their start. Those may be called and hooked all the same.
    bool may_be_hooked = false;
};

// A field of a game object. Size 0 means the field is an embedded object and only its address is used.
struct Field
{
    std::uint32_t at = 0;
    std::uint32_t size = 0;
};

// 1 step of a write sequence: a fixed value, or a copy of another field of the same object.
struct FieldWrite
{
    std::uint32_t at = 0;
    std::uint32_t size = 0;
    std::uint64_t value = 0;
    bool copy = false;
    std::uint32_t from = 0;
};

// How script may read and write a field of a game object, see "access" in bindings.json.
struct Access
{
    std::string type;      // int, float, bool, handle or vector
    bool direct = false;   // the engine itself writes the field plainly, so a plain write is right
    std::string site;      // or: the engine function that sets the value
    std::string call;      // its shape: this_int, this_float, this_handle or this_vector
    std::string of;        // the field of the NPC that leads to the object, empty when the object is the NPC
    std::string read_only; // or: why there is no safe way to set it
};

struct Build
{
    std::string id;
    std::uint32_t time_date_stamp = 0;
    std::uint32_t size_of_image = 0;
    std::map<std::string, Site, std::less<>> sites;
    std::map<std::string, std::uint32_t, std::less<>> globals;                  // name to RVA
    std::map<std::string, Field, std::less<>> fields;                           // "npc.state"
    std::map<std::string, std::uint32_t, std::less<>> sizes;                    // "npc"
    std::map<std::string, std::vector<std::int64_t>, std::less<>> values;       // "state.combat"
    std::vector<std::string> conditions;                                        // index is the bit number
    std::vector<std::string> schedules;                                         // index is the schedule id
    std::vector<FieldWrite> drop_schedule;                                      // on the NPC, in this order
    std::map<std::string, Access, std::less<>> access;                          // "npc.state"

    const Site* site(std::string_view name) const;
    const Field* field(std::string_view name) const;
    bool global(std::string_view name, std::uint32_t& out) const;
    bool size(std::string_view name, std::uint32_t& out) const;
    // The first number of a value.
    bool value(std::string_view name, std::int64_t& out) const;
    const std::vector<std::int64_t>* list(std::string_view name) const;
    // -1 when the name is unknown. "COND_SEE_ENEMY", "SEE_ENEMY" and "see_enemy" are the same name, as are
    // "SCHED_FAIL" and "FAIL".
    int condition(std::string_view name) const;
    int schedule(std::string_view name) const;
};

struct BuildTable
{
    std::vector<Build> builds;
    const Build* find(std::uint32_t time_date_stamp, std::uint32_t size_of_image) const;
};

// "40 57 48 83 ?? 20" to bytes. Empty when the text is not a byte list.
std::vector<int> parse_bytes(std::string_view text);

// False when nothing usable was read. A build with a mistake is left out and named in `problems`.
bool read_builds(std::string_view text, BuildTable& out, Problems& problems);
} // namespace npci
