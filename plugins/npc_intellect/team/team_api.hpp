// Service "team": what squads of 1 side do for each other. Link-ups, honest backup requests and the pace of
// the fight. Engine-free. Null when the module is off.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "../kernel/types.hpp"

namespace npci
{
class TeamService
{
  public:
    // A squad asks for help. `type` is a key of team.json, such as "reinforcements" or "mechanized". Returns the
    // number of the request, 0 when it was not sent (the last 1 is too recent, or the type is unknown).
    virtual std::uint32_t request_backup(SquadId squad, Handle caller, std::string_view type, const Vec3& where) = 0;

    // Only a party that really will come calls this: another squad, or the script that spawns the drop.
    // `eta` is in seconds. This is the only thing that leads to a positive answer on the radio.
    virtual bool commit_backup(std::uint32_t request, Handle provider, double eta) = 0;
    virtual void backup_arrived(std::uint32_t request) = 0;
    // The promise cannot be kept.
    virtual void backup_failed(std::uint32_t request, std::string_view reason) = 0;

    // Ends a call that is still being made, before anything came of it. `why` goes out with "backup.call_cut". False
    // when nobody is calling under that number.
    virtual bool cut_call(std::uint32_t request, std::string_view why)
    {
        (void)request, (void)why;
        return false;
    }

    // 0 when the squad has no open request.
    virtual std::uint32_t open_request(SquadId squad) const = 0;

    // A soldier now fights for another team (a hacked machine). Nobody is told: his old squad has to notice.
    virtual void changed_side(Handle soldier, int old_team, int new_team) = 0;

    // The share of attackers and pace the director allows against a player now, 0 to 1.
    virtual double pressure_on(Handle player) const = 0;

  protected:
    ~TeamService() = default;
};
} // namespace npci
