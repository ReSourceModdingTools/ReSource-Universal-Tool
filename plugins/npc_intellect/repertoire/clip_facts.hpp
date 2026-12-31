// What a loaded model says about its own clips, and the calls that put a clip on a soldier's body. The module that
// holds the engine offers the calls as the service "clips"; the repertoire decides which clip and when. Engine-free.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "../kernel/types.hpp"

namespace npci
{
struct ClipEvent
{
    std::string name;
    std::string options;
    double at = 0; // seconds from the start
};

// 1 clip of a model. Everything is read from the model that is loaded, nothing from a list of the plugin.
struct ClipFacts
{
    std::string name; // the way play_sequence takes it
    bool readable = true;
    std::string activity; // empty when the model binds none
    double activity_weight = 0;
    std::vector<std::string> modifiers; // of the activity, "!" in front of one that must not be there
    double seconds = 0;
    bool loop = false;
    bool additive = false;   // added on top of a pose
    bool moves_body = true;  // false: the bone weights of legs and spine are 0
    bool has_movement = false;
    Vec3 movement;   // of the root over the whole clip: x forward, y left, z up
    double turn = 0; // degrees over the whole clip, left is positive
    bool has_hip = false;
    double hip_start = 0, hip_middle = 0, hip_end = 0; // height over the root
    std::vector<ClipEvent> events;
    std::vector<std::string> layers; // names of the clips it plays on top of itself
};

// What a clip is played for, a name of "priorities" in actuation.json. This one when nobody says.
inline constexpr char kPlainAction[] = "script";

struct ClipPart
{
    Handle npc = kNoHandle;
    std::string sequence;
    double until_s = 0; // 0: to its end, which is 1 pass of a loop
    bool holds = false; // a loop goes on until clear_clip or the next clip instead
    double repeats_s = 0; // a clip that ends earlier begins again where he is, for so many seconds in all
    bool steady = false; // part of an act with others: no suspicion ends it
    std::string action = kPlainAction;
    double begin_s = 0; // it begins so far in. Of what until_s and events count nothing changes
    double blend_s = 0; // of a part around a place: the time into it, 0: as every clip
    bool leaves_ground = false; // it carries him over what he cannot walk through: the world does not stop him
};

// Where a clip takes who plays it.
struct ClipWay
{
    Vec3 from;
    double yaw = 0;     // what the clip counts as ahead
    double seconds = 0; // so much of it is played
    double step = 0;    // looked at so often on the way
    double spare = 0;   // what is left of the way behind something solid may be so long
};
// Whether nothing solid is in that way, bends and all. `carries`: how far the clip has come after so many seconds,
// false when nobody can say. `clear`: whether somebody can walk from the one to the other.
bool clip_has_room(const ClipWay& way, const std::function<bool(double, Vec3&)>& carries,
                   const std::function<bool(const Vec3&, const Vec3&)>& clear);

// Service "clips".
class ClipHands
{
  public:
    // A name that is the same for every soldier with the same model. Empty when it cannot be read.
    virtual std::string model_of(Handle npc) const = 0;
    // Every clip of his model. False when the model cannot be read now.
    virtual bool clip_facts(Handle npc, std::vector<ClipFacts>& out) const = 0;
    // The clip his body plays under every layer. Empty when unknown.
    virtual std::string current_clip(Handle npc) const = 0;
    // The activity modifiers in force for him, such as those of his weapon.
    virtual std::vector<std::string> modifiers(Handle npc) const = 0;
    // How many more layers the engine can put on him now.
    virtual int free_layers(Handle npc) const = 0;

    // `seconds` includes both fades of `fade` seconds. The layer ends by itself; a clip shorter than that
    // stays on its last frame.
    virtual bool play_layer(Handle npc, const std::string& sequence, double weight, double seconds, double fade) = 0;
    // Ends only the layer that still plays this clip.
    virtual bool stop_layer(Handle npc, const std::string& sequence, double fade) = 0;
    // His face has a layer of its own that nothing else takes and that never ends. The clip fades in over the one
    // before; when every other layer is taken it waits `wait` seconds for one and then replaces it at once.
    virtual bool wear_face(Handle npc, const std::string& sequence, double weight, double fade, double wait) = 0;
    // The clip on that layer now. Empty when he has none.
    virtual std::string worn_face(Handle npc) const = 0;
    // `yaw` may be null: he keeps his own. `hold_death`: an event of the clip that would kill him does nothing.
    virtual bool play_clip(const ClipPart& part, const double* yaw, bool hold_death, std::string& error) = 0;
    // Where his body begins in the clip, seen from the place the clip is played around, and how far it is turned
    // there. False when nobody can say.
    virtual bool clip_begins(Handle npc, const std::string& sequence, Vec3& offset, double& turn) const = 0;
    // How far the clip has carried him `seconds` after its start: x forward, y left, z up. False when nobody can say.
    virtual bool clip_carries(Handle npc, const std::string& sequence, double seconds, Vec3& out) const = 0;
    // Whether play_clip would show it: a clip that lays him down is none for some actions, and what is in its way
    // rules it out.
    virtual bool may_play(const ClipPart&, const double* /*yaw*/, std::string& /*error*/) const
    {
        return true;
    }
    // All parts start in the same tick around `at`.
    virtual bool play_parts(const std::vector<ClipPart>& parts, const Vec3& at, double yaw, bool hold_death,
                            std::string& error) = 0;

  protected:
    ~ClipHands() = default;
};
} // namespace npci
