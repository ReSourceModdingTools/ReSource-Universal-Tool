// The running game: which build it is, whether a place in its code still holds the expected bytes, and detours.
// The plugin binds to the game's own code in 1 way only: an address from bindings.json, used after the image was
// identified and the bytes at that address were compared. Nothing there is found by name, pattern or guess.
// A function the game imports from a library is the other case: the image names it in its import table, which
// the system itself fills, so the cell is found there by that name and is exact for every build.
#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "bindings.hpp"

namespace npci
{
struct Image
{
    std::uintptr_t base = 0;
    std::uint32_t time_date_stamp = 0;
    std::uint32_t size = 0;
};

Image game_image();

enum class SiteState
{
    ok,      // the expected bytes
    hooked,  // starts with a jump: the SDK or another plugin replaced or wrapped it
    mismatch // anything else: never touched
};

SiteState site_state(const Image& image, const Site& site);

// The expected bytes, or a jump where the bindings allow one.
bool usable(const Image& image, const Site& site);

// Where the call instruction at a site goes. 0 when the site is not a relative call.
std::uintptr_t call_target(const Image& image, const Site& site);

template <class Value> Value read(const void* object, std::size_t at)
{
    Value value;
    std::memcpy(&value, static_cast<const unsigned char*>(object) + at, sizeof(value));
    return value;
}

template <class Value> void write(void* object, std::size_t at, const Value& value)
{
    std::memcpy(static_cast<unsigned char*>(object) + at, &value, sizeof(value));
}

struct Detour
{
    void** original = nullptr; // in: the function, out: how to call it past the detour
    void* replacement = nullptr;
    std::string site; // its name in bindings.json
};

// All in 1 transaction: either every detour is changed or none.
bool change_detours(const std::vector<Detour>& detours, bool attach);

// The cell of the game's import table through which it calls `function` of the library `module`. Null when the
// game does not import that function.
void** import_cell(const Image& image, std::string_view module, std::string_view function);

// Puts another function into such a cell. False when the cell cannot be written; it then holds what it held.
bool set_import(void** cell, void* function);
} // namespace npci
