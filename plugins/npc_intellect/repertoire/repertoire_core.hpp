// The rules of the repertoire: which classes a clip belongs to by what its model says about it, which clip a use may
// take, what a clip must not do to a living man, and what is left without a behaviour. Everything that names something
// of the game is a row of repertoire.json. Engine-free.
#pragma once

#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "../data/settings_json.hpp"
#include "../knowledge/settings_section.hpp"
#include "repertoire_api.hpp"

namespace npci
{
struct Range
{
    double low = -std::numeric_limits<double>::infinity();
    double high = std::numeric_limits<double>::infinity();
    bool holds(double value) const
    {
        return value >= low && value <= high;
    }
};

// Whether `text` fits a pattern in which '*' stands for anything. Upper and lower case are the same.
bool fits_pattern(std::string_view text, std::string_view pattern);
bool fits_any(std::string_view text, const std::vector<std::string>& patterns);

// Every member that is set has to hold. Lists of texts hold when 1 pattern fits.
struct ClipTest
{
    std::vector<std::string> activities;
    std::vector<std::string> modifiers;
    std::vector<std::string> events; // "NAME" or "NAME(options)"
    std::vector<std::string> names;  // only asked for a clip no other test gave a class
    std::vector<std::string> starts, ends; // stances
    std::vector<std::string> headings;     // forward, back, left or right
    std::optional<bool> loop, layer, additive, moves;
    std::optional<Range> seconds, distance, turn; // turn without its direction
};

struct ClipClass
{
    std::string id;
    std::vector<ClipTest> any;
};

struct StanceRow
{
    std::string id;
    double from = 0; // hip height against the hip of the reference clip
};

struct ClipUseRow
{
    std::string id;
    std::vector<std::string> classes;
    std::string asked_by; // the behaviour that asks for it. Empty: nobody does
    int actors = 1;
    std::optional<ClipTest> only;
    bool layer = false;
    bool turns = false;      // his body is turned so that the clip moves, or without movement looks, to `toward`
    bool any_stance = false; // his stance before the clip does not matter
    bool leaves_ground = false; // the way of the clip is not walked, only its end has to be ground
    bool shoots = false;        // shots of the clip are wanted
    bool varied = false;        // a soldier shows each of its clips once before any comes again
    bool holds_death = false;   // events that kill do nothing while it plays
    std::vector<int> dying;     // actors who die of it, 0 is the asker
    double weight = 1, fade = 0; // of a layer
};

struct ApprovedScene
{
    std::string stem;
    std::string use;
    int actors = 1;
};

struct ReasonRow
{
    std::vector<std::string> classes;
    std::string reason;
};

struct RepertoireSettings
{
    std::string scene_class; // also of every clip no rule knows
    std::string reference_activity; // its clips show how the rig stands
    std::vector<StanceRow> stances; // highest first
    std::vector<std::string> actors; // words of a clip name that tell the parts of 1 act apart
    double same_length = 0;          // seconds the parts of 1 act may differ
    std::vector<std::string> kills;  // events
    std::vector<std::string> shots;
    // Clips made for 2 or more, by what they do and by their names. Alone nobody gets one.
    std::vector<std::string> shared_events, shared_names;
    double moves_from = 0;           // units of movement from which a clip counts as moving
    double margin = 0;        // seconds a clip is cut before such an event
    double shortest = 0;      // seconds a cut clip must still have
    double patience = 1;      // seconds of clip that count as long for an urgent man
    double direction_least = 0; // share of agreement below which a clip goes the wrong way
    std::vector<ClipClass> classes;
    std::vector<ClipUseRow> uses;
    std::vector<ApprovedScene> approved_scenes;
    std::vector<ReasonRow> reasons;

    const ClipUseRow* use(std::string_view id) const;
};

void read_clip_test(const Json& object, const std::string& where, ClipTest& out, SettingsReport& report);
// Reads everything but `faces`, see faces_core.hpp.
bool read_repertoire_settings(const Json& document, RepertoireSettings& out, Problems& problems);

struct KnownClip
{
    ClipFacts facts;
    std::vector<std::string> classes;
    bool by_name = false; // only its name told what it is
    bool unknown = false; // no rule knows it. It counts as a scene, so that nobody ever gets it
    std::string starts, middle, ends;
    std::string act;   // its name without the word of the actor, empty when it has no such word
    std::string actor; // that word
    std::vector<std::string> worn_by; // classes of the clips that play it as a layer

    bool is(std::string_view id) const;
    bool layer() const
    {
        return facts.additive || !facts.moves_body;
    }
};

// Every clip of 1 model with its classes.
class ModelRepertoire
{
  public:
    static ModelRepertoire build(const RepertoireSettings& settings, std::vector<ClipFacts> facts);

    const std::vector<KnownClip>& clips() const
    {
        return clips_;
    }
    const KnownClip* find(std::string_view name) const;
    // The other parts of the act `clip` belongs to that this model has, 1 per actor, in the order of the actors.
    std::vector<const KnownClip*> parts(const RepertoireSettings& settings, const KnownClip& clip) const;

  private:
    std::vector<KnownClip> clips_;
    std::map<std::string, std::size_t, std::less<>> names_;
    std::map<std::string, std::vector<std::pair<std::string, std::size_t>>, std::less<>> acts_;
};

struct Safety
{
    bool safe = true;
    double until = 0; // 0: to its end
    std::string reason;
};
// What has to happen for actor number `actor` of a use to survive the clip.
Safety safety_of(const RepertoireSettings& settings, const ClipUseRow& use, const KnownClip& clip, int actor);

// How far a clip carries him in his own directions when it is cut at `until` (0: not cut), as if he moved evenly.
Vec3 way_of(const RepertoireSettings& settings, const KnownClip& clip, double until);
// The same in the world for a man who faces `yaw`.
Vec3 turned(const Vec3& of, double yaw);

struct AskState
{
    const ModelRepertoire* own = nullptr;
    std::vector<const ModelRepertoire*> partners;
    std::string stance; // empty: unknown, then it does not count
    Vec3 origin;
    double yaw = 0;
    std::vector<std::string> modifiers;
};

struct ClipCandidate
{
    ClipPick pick;
    double worth = 0;
};
// Every clip the use may take for this ask with how well it fits. `why_not` tells what kept most clips out.
std::vector<ClipCandidate> candidates(const RepertoireSettings& settings, const ClipAsk& ask, const AskState& state,
                                  std::string& why_not);
// Draws by worth. `roll` gives numbers from 0 to 1. `reachable` is asked for clips that move him, and may be costly.
// What a soldier has shown of a use, the last one at the end.
using ShownClips = std::vector<std::string>;
// The clips he has not shown come first, then the others, then his last one.
std::vector<std::vector<ClipCandidate>> by_novelty(std::vector<ClipCandidate> from, const ShownClips& shown);
// When he shows one again he had none left, so he begins anew.
void note_shown(ShownClips& shown, const std::string& clip);

bool draw(std::vector<ClipCandidate> from, const std::function<double()>& roll,
          const std::function<bool(const ClipPick& pick)>& reachable, ClipPick& out, std::string& why_not);

struct CoverageRow
{
    std::string clip;
    std::vector<std::string> classes;
    std::vector<std::string> uses; // that can take it
    std::vector<std::string> asked_by;
    bool by_name = false;
    bool scene = false;
    std::string reason;    // why no behaviour gets it, empty when 1 does
    bool recorded = false; // the reason is a row of `reasons`, or it is a scene a rule knows
};
// `also` are classes asked for outside the uses, such as those of the faces: class to who asks.
std::vector<CoverageRow> coverage(const RepertoireSettings& settings, const ModelRepertoire& model,
                                  const std::map<std::string, std::string>& also);
} // namespace npci
