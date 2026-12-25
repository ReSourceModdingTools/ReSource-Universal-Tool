// Service "outfit": what sets 1 soldier apart from the next. Which roles there are, what they carry and can do, how
// seniority shapes a man and what he gives to those near him are rows of outfit.json; no role has code of its own.
// A missing service, trait or ability means the caller's fallback. Engine-free. Entries are added, never renamed.
// Events it publishes:
//   "outfit.assigned"   the soldier got his outfit. Source him, squad. Texts role, weapon, label. Number seniority.
//   the event of an effect row ("soldier.stimmed"): source who gave it, subject who got it, squad. Text effect,
//                       number seconds.
#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../kernel/types.hpp"

namespace npci
{
struct Outfit
{
    std::string role;                   // row of outfit.json "roles"
    std::string weapon;                 // what he was given, empty: his own
    std::string second_weapon;          // carried besides it, empty: none
    double seniority = 0;               // 0 to 1
    std::string label;                  // row of "experience" his seniority falls into, only a name for it
    std::vector<std::string> ordnance;  // weapon names of what he throws, the preferred first. Empty: no preference
    std::vector<std::string> purposes;  // what for, the preferred first
    std::vector<std::pair<std::string, double>> traits; // his own values, margins applied
};

class Outfits
{
  public:
    // False while he has none: he is somebody the outfits leave alone, or he has not been looked at yet.
    virtual bool of(Handle npc, Outfit& out) const = 0;
    // His own value, or `fallback` when he has none, with what others near him and effects on him make of it.
    virtual double trait(Handle npc, std::string_view name, double fallback) const = 0;
    // His role lists the ability.
    virtual bool can(Handle npc, std::string_view ability) const = 0;
    virtual double ability(Handle npc, std::string_view name, double fallback) const = 0;

  protected:
    ~Outfits() = default;
};
} // namespace npci
