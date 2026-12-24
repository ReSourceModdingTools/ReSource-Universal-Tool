// What 1 soldier or 1 squad remembers: opponents with an honest error radius, and facts. Both fade. Nothing gets in
// except through perceive() and learn(), so a holder that perceived nothing knows nothing. Engine-free.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "knowledge_api.hpp"
#include "settings_section.hpp"

namespace npci
{
struct FactRow
{
    double half_life = 0; // seconds, 0 never fades
};

struct MemorySettings
{
    double position_half_life = 4;
    double forget_after = 180;
    double walk_speed = 120;   // the error grows at the speed last observed, at least this
    double sprint_speed = 300; // and at most this
    double visible_window = 1; // seen this recently still counts as in sight
    double velocity_window = 1;
    double velocity_blend = 0.5;
    double moved_distance = 400;
    double inferred_confidence = 0.4;
    double inferred_error = 400;
    double seen_confidence = 1;
    double heard_confidence = 0.6;
    double hurt_confidence = 0.8;
    std::map<std::string, FactRow, std::less<>> facts;
};

void read_memory_settings(const Json* object, MemorySettings& out, SettingsReport& report);

struct Perception
{
    Handle who = kNoHandle;
    Vec3 position;
    float error_radius = 0;
    double time = 0;
    double confidence = 1;
    KnownBy by = KnownBy::seen;
    Handle told_by = kNoHandle;
    int hops = 0;
};

// What a perception changed, so a voice can call it out.
struct ContactChange
{
    bool taken = false;      // false: what is known is better than this
    bool first = false;      // nothing was known before
    bool reacquired = false; // in sight again
    bool moved = false;      // far from where it was called out last
};

class Memory
{
  public:
    ContactChange perceive(const MemorySettings& settings, const Perception& perception);
    // Drops what is too old. Returns who went out of sight since the last call.
    std::vector<Handle> update(const MemorySettings& settings, double now);
    void forget(Handle who);
    bool forget_fact(std::string_view kind, std::uint64_t subject);
    bool empty() const;

    // The contact as it stands at `now`. False when nothing is known.
    bool contact(const MemorySettings& settings, Handle who, double now, Contact& out) const;
    // Best known first.
    std::vector<Contact> contacts(const MemorySettings& settings, double now) const;
    std::vector<Threat> threats(const MemorySettings& settings, double now) const;
    void rate(Handle who, double threat, const std::string& threat_class);

    // False when the kind has no row in the settings.
    bool learn(const MemorySettings& settings, const Fact& fact);
    // An empty kind takes every kind.
    std::vector<Fact> facts(const MemorySettings& settings, std::string_view kind, double now) const;

    // Takes over what another holder knows. The newest wins per opponent and fact. 2 places that cannot both be
    // right stay 2 contacts.
    void merge(const MemorySettings& settings, const Memory& other, double now);

  private:
    struct Held
    {
        Contact contact;
        Vec3 announced;
        std::vector<Contact> disputes;
    };
    static Contact aged(const MemorySettings& settings, const Contact& contact, double now);
    static bool apart(const Contact& a, const Contact& b);

    std::map<Handle, Held> contacts_;
    std::map<std::pair<std::string, std::uint64_t>, Fact> facts_;
};
} // namespace npci
