// The part of comms.json the glue needs, and what a speaker can truthfully say about the place of somebody he knows.
// Engine-free.
#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>

#include "facts.hpp"
#include "scene_core.hpp"

namespace npci
{
struct CommsWorldSettings
{
    std::string catalog;            // file name of the voice catalog
    double earshot = 0;             // units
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
