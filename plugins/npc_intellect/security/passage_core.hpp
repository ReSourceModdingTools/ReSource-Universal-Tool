#pragma once

// Whoever walks through a doorway, a chokepoint or out of a corridor looks into the corners behind it. A squad shares
// them: each takes the next one nobody has, and the last man watches behind them. Free of the engine.
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../../../foundation/ai_spatial/clearing.hpp"
#include "security_core.hpp"

namespace npci
{
struct PassageSettings
{
    bool enabled = false;
    double calm = 0;    // how likely, by how alert he is
    double alert = 0;
    double look = 0;    // seconds between 2 looks for a passage ahead of him
    double ahead = 0;   // units from which he sees one coming
    double begin = 0;   // units before it from where he looks into the corners
    double past = 0;    // units behind it where he is done
    double aside = 0;   // units his way may miss its middle, besides half its width
    double speed = 0;   // units per second that count as walking
    Between dwell;      // seconds for 1 corner
    double height = 0;  // above the ground
    double rear = 0;    // so many men or more: the last one looks behind them. 0: nobody does
    double back = 0;    // units behind him where he looks
    double again = 0;   // seconds until the same passage is new to them again
};

// False: the file is unusable. Reads "passing" of breach.json.
bool read_passage_settings(std::string_view text, PassageSettings& out, Problems& problems);

class PassageWorld
{
  public:
    virtual ~PassageWorld() = default;
    virtual std::vector<spatial::Threshold> passages(const Vec3& at, double radius) = 0;
    virtual spatial::ClearingPlan plan(const Vec3& from, const Vec3& through, std::size_t people) = 0;
    virtual void look(Handle who, const Vec3& at, double seconds, bool turn) = 0;
};

class PassageCore
{
  public:
    explicit PassageCore(Kernel& kernel) : kernel_(kernel)
    {
    }
    void configure(PassageSettings settings);
    void clear();
    // `busy`: squads that are told where to look by somebody else.
    void tick(PassageWorld& world, const std::vector<SecuritySquad>& squads, const std::vector<SquadId>& busy,
              double now);
    std::size_t count() const
    {
        return ways_.size();
    }

  private:
    struct Way
    {
        SquadId squad = kNoSquad;
        std::uint64_t id = 0;
        Vec3 at, inward;
        std::vector<Vec3> corners;
        std::vector<Handle> taken;  // who looks into each, kNoHandle: nobody yet
        std::vector<Handle> through; // in the order they came
        double until = 0;
    };
    struct Walker
    {
        std::uint64_t way = 0;
        bool checks = false;  // he drew that he looks
        bool rear = false;
        double next = 0;      // look for a passage
        double look_until = 0;
    };

    Way* find(SquadId squad, std::uint64_t id);
    void approach(PassageWorld& world, const SecuritySquad& squad, const SecurityMan& man, Walker& walker, double now);
    void pass(PassageWorld& world, const SecuritySquad& squad, const SecurityMan& man, Walker& walker, double now);

    Kernel& kernel_;
    PassageSettings settings_;
    std::vector<Way> ways_;
    std::map<Handle, Walker> walkers_;
};
} // namespace npci
