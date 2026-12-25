// The part of comms.json the glue needs, and what a speaker can truthfully say about the place of somebody he knows.
// Engine-free.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>

#include "facts.hpp"
#include "scene_core.hpp"

namespace npci
{
// An event that jams radios around a place, such as the burst of an electric grenade.
struct JamRow
{
    enum class Who
    {
        nobody,
        source,
        subject
    };
    std::string event;           // a kind, or a prefix that ends in '.'
    std::vector<LineClaim> when;
    bool at_position = false;    // of the event, else where `at` stands
    Who at = Who::source;
    Who by = Who::source;        // who caused it
    double radius = 0;           // units. 0: only the radio of `at` himself
    std::string radius_from;     // a number of the event that is taken instead when it has it
    double seconds = 0;
    std::string seconds_from;    // a number of the event that is taken instead when it has it
    // The carrier's trait that shortens its reach and its time, empty: none does. Left out: the one of `radio`.
    std::optional<std::string> resist;
};

struct CommsWorldSettings
{
    std::string catalog;            // file name of the voice catalog
    double earshot = 0;             // units, between soldiers
    double voice_range = 0;         // units, a player farther away is not played a line
    double sight = 0;               // units
    double sight_dot = 0;           // how far to the side of his view a player notices somebody
    double metres_per_unit = 0;
    double ahead_dot = 0;
    double height = 0;              // units
    double moving_speed = 0;        // units per second
    double fast_speed = 0;
    double roof = 0;                // units above a place: a ceiling this near makes it a building
    std::set<std::string> people;   // AI classes that are a person to them
    GivenFacts facts;               // true of every speaker
    GivenFacts opponent_facts;      // true of everybody of another team
    SceneSettings scene;
    std::set<std::string> decoys;   // C++ classes of what only looks like an opponent
    bool leaders_carry = true;      // a radio
    std::string radio_suffix;
    std::vector<JamRow> jams;
    std::string jam_resist;         // the trait of a carrier that works against a jam, 0 to 1. Empty: none
    BanterSettings banter;
    std::string object_key;         // key of a comms object that names its squad
    std::map<std::int64_t, std::string> engine_dialogue; // the game's own dialogue number to a kind
};

// Reports keys the whole file does not know, those of the bus included.
bool read_comms_world(const Json& document, CommsWorldSettings& out, Problems& problems);

// A place as the speaker believes it to be. Zero vectors are unknown.
struct SpeakerView
{
    Vec3 here;
    Vec3 aim;
    Vec3 there;
    Vec3 velocity;     // of the other
    Vec3 own_velocity;
    bool has_place = false;
    bool has_velocity = false;
};

// distance_m, bearing, bearing_height, target_moving, target_fast and chased. Only what the event does not say itself.
void place_facts(const SpeakerView& view, const CommsWorldSettings& settings, Event& event);

// "ahead", "behind" or "side" of a direction, by the flat angle to `aim`. Empty when it cannot be told.
std::string bearing(const Vec3& aim, const Vec3& way, double ahead_dot);
} // namespace npci
