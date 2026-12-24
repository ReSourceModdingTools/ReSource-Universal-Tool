// Service "comms": everything soldiers say to each other. An order, a report, a loss or a change of mood is a
// communication event: it is voiced first and acted on after a human delay. A line is only spoken when everything
// it claims is true. Without a fitting line there is a gesture, or silence, and the message still arrives.
// Engine-free. Entries are added, never renamed.
// A module may use say(), or just publish an event whose kind comms.json lists; both take the same way.
// Results come back as kernel events:
//   "comm.voiced"  source speaker, subject as said, squad. Numbers id, duration, result. Texts of (the kind that was
//                  said), result ("played", "generic", "gesture", "dropped"), reason.
//   "comm.obey"    subject 1 addressee, source speaker, squad. Number id. Text of. Sent when he has heard and
//                  understood it. Never sent when the message did not arrive. Only for kinds that are obeyed.
//   "comm.heard"   the same for every other kind: a report reached him. Carries the facts and position as said.
//   "comm.lost"    the speaker died or the message expired first. Number id. Texts of, reason.
//   "comm.gesture" source who shows it. Texts gesture, of. The actuation or member module plays it.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "../kernel/types.hpp"

namespace npci
{
enum class CommResult : std::uint8_t
{
    played,  // the line that fits
    generic, // a line of the same meaning that claims less
    gesture, // shown, not said
    dropped  // neither; the reason is in the event
};

using CommId = std::uint64_t; // 0: none

struct CommRequest
{
    // kind such as "order.flank", source the speaker, subject, squad, position. Numbers and texts are the facts the
    // line may claim, such as direction, distance or threat_class. What is not given is not claimed.
    Event what;
    std::vector<Handle> addressees; // empty: the whole squad
    double priority = -1;           // below 0: as in comms.json
    double expires_in = -1;         // seconds, below 0: as in comms.json
    CommId answers = 0;             // the message this one answers
};

struct LineQuery
{
    bool available = false; // a line exists whose claims hold for the facts given
    double duration = 0;    // seconds it would take, an estimate from the catalog
    CommResult result = CommResult::dropped; // what say() would lead to now
};

struct TapRequest
{
    std::string kind; // a row of taps in comms.json: "hack_radio", "leech_spectre", "dead_radio", "comms_object"
    Handle player = kNoHandle;
    SquadId squad = kNoSquad;
    Handle carrier = kNoHandle; // what the tap runs through, kNoHandle for none
    double seconds = -1;        // below 0: as in comms.json, 0: until it is stopped
};

struct TapView
{
    std::string kind;
    Handle player = kNoHandle;
    SquadId squad = kNoSquad;
    Handle carrier = kNoHandle;
    double started = 0;
    double ends = 0; // 0: until it is stopped
};

class CommsApi
{
  public:
    // 0 when the kind is not in comms.json or the speaker is unknown. Then the caller acts at once.
    virtual CommId say(const CommRequest& request) = 0;
    virtual LineQuery query(const Event& what) const = 0;
    // False when it was already said. A spoken order can no longer be taken back.
    virtual bool cancel(CommId id) = 0;

    // The voice a soldier keeps for life, -1 when he has none.
    virtual int voice_of(Handle soldier) const = 0;
    // Tells the module who belongs where. The squad module's events do the same.
    virtual void enlist(Handle soldier, SquadId squad, bool leader) = 0;
    virtual void forget(Handle soldier) = 0;

    virtual bool speaking(Handle soldier) const = 0;
    virtual bool net_busy(SquadId squad) const = 0;

    // Only a soldier who carries a radio keeps his squad's net open to a tap.
    virtual void set_radio_carrier(Handle soldier, SquadId squad, bool carries) = 0;
    virtual bool tapped(SquadId squad) const = 0;
    virtual bool tapped_by(SquadId squad, Handle player) const = 0;
    virtual std::vector<TapView> taps() const = 0;
    // False with the reason in `why` (may be null).
    virtual bool start_tap(const TapRequest& request, std::string* why) = 0;
    // kNoSquad: every tap of the player.
    virtual bool stop_tap(Handle player, SquadId squad) = 0;
    // False while the squad is jammed, or when none of them has a radio that works.
    virtual bool radio_works(SquadId squad) const = 0;
    // Cuts off every radio inside for so long. `by`: who caused it, kNoHandle: nobody. False when there is none.
    virtual bool jam(const Vec3& place, float radius, double seconds, Handle by) = 0;

  protected:
    ~CommsApi() = default;
};
} // namespace npci
