// How knowledge gets from 1 head into another: by word, with the time that takes, and only as far as a voice or a
// radio reaches. A report whose speaker is lost before it was said is never delivered. Engine-free.
#pragma once

#include <cstddef>
#include <map>
#include <utility>
#include <vector>

#include "knowledge_api.hpp"
#include "memory_core.hpp"
#include "settings_section.hpp"

namespace npci
{
struct PropagationSettings
{
    double speak_min = 0.6; // seconds from perceiving something to having said it
    double speak_max = 1.4;
    double told_factor = 0.85; // confidence left after each hop
    double told_error = 60;    // added to the error by each hop
    double voice_distance = 1200;
    double repeat_after = 2; // a speaker does not repeat the same contact sooner
    double briefing_per_second = 1.5;
    double refresh_below = 0.6; // a contact in sight is said again when the squad is less sure of it than this
};

void read_propagation_settings(const Json* object, PropagationSettings& out, SettingsReport& report);

struct Report
{
    Handle speaker = kNoHandle;
    Handle receiver = kNoHandle; // kNoHandle: everybody of the squad who can hear it
    SquadId squad = kNoSquad;
    Contact contact;
    double emitted = 0;
    double due = 0;
};

// `luck` is 0 to 1. The result is never 0.
double speak_delay(const PropagationSettings& settings, double luck);
// Whether a voice gets from 1 soldier to another.
bool can_tell(const PropagationSettings& settings, bool speaker_comms, bool receiver_comms, float gap);
// The contact as a listener takes it.
Perception heard_from(const PropagationSettings& settings, const Contact& contact, Handle speaker, double emitted);

class Reports
{
  public:
    // False when the speaker already is about to say this. A pending report takes over a newer position, because the
    // speaker calls out what it knows when it speaks. Somebody who said it a moment ago waits before he says it
    // again, he does not drop it: `report.due` is moved accordingly.
    bool say(const PropagationSettings& settings, Report& report);
    // Whatever the speaker is about to say has to be begun again.
    void interrupted(const PropagationSettings& settings, Handle speaker, double now, double luck);
    // Tells `receiver` everything `known` holds, the newest first, at the pace of speech.
    void brief(const PropagationSettings& settings, Handle speaker, Handle receiver, SquadId squad,
               std::vector<Contact> known, double now, double luck);
    // What the soldier did not get to say is lost, and nobody can tell it anything.
    void lost(Handle soldier);
    // What the speaker had begun to say got lost, the speaker did not.
    void unsaid(Handle speaker);
    // Whether somebody of the squad is about to say something about `who`.
    bool waiting(SquadId squad, Handle who) const;
    void end_squad(SquadId squad);
    // In the order they were said.
    std::vector<Report> take_due(double now);
    std::size_t pending() const;
    void clear();

  private:
    std::vector<Report> pending_;
    std::map<std::pair<Handle, Handle>, double> said_; // speaker and opponent to the time it was said
};
} // namespace npci
