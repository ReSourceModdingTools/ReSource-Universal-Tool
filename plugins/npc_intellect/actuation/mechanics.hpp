// What only a living body does, by the names of "mechanical_lacks" in actuation.json. Whether somebody is a machine is
// the game's own word: the flag "mechanical" of his AI settings, the same one IsMechanical() of the scripts reads.
#pragma once

#include <cstdint>
#include <iterator>
#include <optional>
#include <string_view>

namespace npci
{
enum class Mechanic : std::uint8_t
{
    surrender,   // he gives himself up
    drop_weapon, // a hit takes the weapon out of his hands
    down,        // he lies wounded instead of dying, or his legs do not carry him any more
    dying_clip,  // he dies in a clip instead of at once
    stumble,     // a hit makes him trip, and he limps
    flinch,      // the plugin's clips for hits, near misses and fire. The game's own flinches stay
    cower,
    daze,   // the plugin's clips and pauses for a stun
    stress, // fire at him makes his aim worse
    face,
    pastime, // he sits, leans, drinks and chats while all is calm
    corpse,  // his body is one to find, check, search and carry off
    chosen_clip // the plugin picks him a clip made for soldiers. What the game itself lets him play stays
};

inline constexpr std::string_view kMechanicNames[] = {"surrender", "drop_weapon", "down",   "dying_clip",
                                                      "stumble",   "flinch",      "cower",  "daze",
                                                      "stress",    "face",        "pastime", "corpse",
                                                      "chosen_clip"};

inline std::optional<Mechanic> mechanic_named(std::string_view name)
{
    for (std::size_t i = 0; i < std::size(kMechanicNames); ++i)
        if (kMechanicNames[i] == name)
            return static_cast<Mechanic>(i);
    return std::nullopt;
}

class Mechanics
{
  public:
    void add(Mechanic one)
    {
        bits_ |= bit(one);
    }
    bool has(Mechanic one) const
    {
        return (bits_ & bit(one)) != 0;
    }

  private:
    static std::uint32_t bit(Mechanic one)
    {
        return 1u << static_cast<unsigned>(one);
    }
    std::uint32_t bits_ = 0;
};
} // namespace npci
