// The game-free half of the debugger: a flight recorder. It keeps the timeline of every NPC (what the game and each
// module decided, which clip came from whom, how long it ran and who ended it, what the player's side showed of it and
// how late), finds what is wrong in it and sums it up in a report. Engine-free; the glue reads the game and writes
// the lines.
#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "../data/settings_json.hpp"
#include "../kernel/types.hpp"

namespace npci
{
// debugger.json
struct DebuggerSettings
{
    // Relative to the game folder. Each start of the game gets its own files in it.
    std::string folder = "platform/npc_intellect/debugger";
    bool console = true;               // findings also go to the game's console
    int callers = 0;                   // how many callers in the game's code are kept with a clip
    std::vector<std::string> leave_out; // kinds of rows not written, a kind or a prefix ending in '.'
    std::vector<std::int64_t> npcs;     // entity numbers to record, empty for all
    double report_seconds = 0;          // between 2 writings of the report, 0 for only at the end
    std::int64_t report_rows = 0;       // per part of the report, 0 for all
    bool every_tick = true;             // an "anim" row per NPC and tick with everything his body plays
    bool models = true;                 // every clip of each model and the ways between its nodes go to a file
    int shown_layers = 0;               // the game's player side shows this many layers of an NPC, 0 for all

    // When something is a finding.
    double cut_share = 0;       // a clip that ends by itself ended before this share of its length
    double cut_least_s = 0;     // shorter clips are not judged
    double flip_s = 0;          // the same clip started again within this time
    double flip_count = 0;      // this many times
    double unseen_s = 0;        // the player's side shows another clip for longer than this
    double frozen_s = 0;        // a clip that does not repeat stands still this long after its end
    double reaction_s = 0;      // a hit shows no reaction in this time
    std::vector<std::string> reactions; // parts of the names of clips that are a reaction to a hit
    std::vector<std::string> faces; // parts of the names of clips that are a face, empty judges none
    double no_face_s = 0;       // a living soldier shows no face for longer than this
    double jump_speed = 0;      // units a second, faster is a jump
    double jump_least = 0;      // units, shorter ones are not judged
    double slide_speed = 0;     // units a second between how he moves and how his clip walks
    double slide_s = 0;         // for this long
    double apart = 0;           // units between his place and where the player sees him
    double passive_s = 0;       // sees his enemy in combat and does not attack for this long
    double thrash_s = 0;        // the same schedule chosen again within this time
    double thrash_count = 0;    // this many times
    double burst_gap_s = 0;     // a longer time between 2 shots begins a new burst
};

bool read_debugger_settings(std::string_view text, DebuggerSettings& out, Problems& problems);

// A clip the way the recorder needs it.
struct SeenClip
{
    std::string name; // empty when unknown
    int number = -1;
    double seconds = 0;
    bool loop = false;
    double fade_in = 0, fade_out = 0; // as its model says
    // The model's own transition matrix: where the clip begins and ends in it, 0 for nowhere, and the clip the model
    // has for going from the clip before to this one, empty when it has none.
    int entry_node = 0, exit_node = 0;
    std::string way;
};

// 1 clip that is at work on a body: the main one, one on top of it, or one that still fades out.
struct LayerLook
{
    int slot = 0;
    std::string clip;
    double weight = 0, cycle = 0, rate = 0;
    double started = 0, fades = 0; // game time, seconds; of a clip that fades out
};

// What is read of an NPC every tick.
struct NpcLook
{
    std::string model;
    std::string schedule, state;
    std::vector<std::string> conditions;
    int task = -1;
    int efficiency = -1; // the game's class of how often he thinks, -1: not read
    std::int64_t health = 0;
    bool alive = true;
    Vec3 at;
    double yaw = 0;
    double pitch = 0, roll = 0;
    // The main clip on the game's own side.
    double cycle = 0, rate = 0;
    bool finished = false;
    int activity = -1, ideal_activity = -1;
    std::vector<double> poses;        // pose parameters, 0 to 1
    std::vector<LayerLook> blends;    // clips that fade out under the main one
    // How the main clip itself moved the body since the look before, in the world. False when it cannot be told.
    bool walked_known = false;
    Vec3 walked;
    double walked_yaw = 0;
    bool fights = false;      // combat, and he sees his enemy
    double last_attack = 0;   // game time
    std::vector<LayerLook> layers;
    // The player's side. False: he is not there.
    bool shown = false;
    std::string shown_clip;
    double shown_cycle = 0, shown_rate = 0, shown_yaw = 0;
    std::vector<double> shown_poses;
    std::vector<LayerLook> shown_blends;
    Vec3 shown_at;
    std::vector<LayerLook> shown_layers;
};

// What else has a model and an event was about: the body a soldier leaves, a drone, a door.
struct ThingLook
{
    std::string model, clip, shown_clip;
    double cycle = 0, rate = 0, shown_cycle = 0, shown_rate = 0;
    bool shown = false;       // the player's side has it
    bool shown_model = false; // and its model
    Vec3 at, shown_at;
};

// Everything a model says about its clips, for the model file.
struct ModelClipRow
{
    SeenClip look;
    int flags = 0, activity = -1, activity_weight = 0, layer_count = 0;
    Vec3 moved, turned; // over the whole clip
};
struct ModelWay
{
    int from = 0, to = 0; // nodes
    std::string clip;     // what the model has to go from one to the other
};
// 1 row for the model, 1 per clip, 1 per way between its nodes.
std::vector<std::string> model_rows(std::string_view model, const std::vector<ModelClipRow>& clips,
                                    const std::vector<ModelWay>& ways);

// The parts of a clip that ran between 2 looks at it, in their order.
struct ClipSpan
{
    double from = 0, to = 0;
};
// The game measures how far a clip walks only within 1 pass of it, so a look on each side of its end gives 2 parts.
// None: it was set back, nobody knows how far it walked.
std::vector<ClipSpan> clip_spans(double from, double to, double rate);

class DebuggerCore
{
  public:
    void configure(const DebuggerSettings& settings);
    const DebuggerSettings& settings() const
    {
        return settings_;
    }
    // The number the handle of an NPC is written as.
    void index_bits(unsigned bits)
    {
        mask_ = bits > 0 && bits < 32 ? (1u << bits) - 1 : ~0u;
    }
    bool records(Handle npc) const;

    // Every call takes the game time and who caused it ("" for the game itself).
    // An event of the bus, or a row a module traced ("trace." in front of its kind).
    void event(const Event& event, std::string_view by);
    void message(double now, std::string_view text, std::string_view by);
    // Every tick. 1 row when it is new, and when what it plays, stands still or shows changes.
    void thing(double now, Handle who, const ThingLook& look);
    void thing_gone(double now, Handle who);
    void clip(double now, Handle npc, const SeenClip& look, std::string_view by, std::string_view callers);
    void layer(double now, Handle npc, int slot, std::string_view clip, std::string_view by,
               std::string_view callers);
    void activity(double now, Handle npc, int number, std::string_view by);
    // The player's side started a clip.
    void shown(double now, Handle npc, std::string_view clip);
    void sample(double now, Handle npc, const NpcLook& look);
    void removed(double now, Handle npc);
    // The user saw something and wants to find the place in the file again.
    void mark(double now, Handle npc, std::string_view text);
    void level(double now);

    std::vector<std::string> report() const;
    // The transition matrix of the run as a table with ';' between the columns: every pair of clips that followed each
    // other, how often, who asked, how long the first ran, whether the player's side blended and for how long.
    std::vector<std::string> transitions() const;
    // Rows to write and findings to show since the last call. The glue empties both.
    std::vector<std::string>& rows()
    {
        return rows_;
    }
    std::vector<std::string>& findings()
    {
        return findings_;
    }
    std::uint64_t count() const
    {
        return number_;
    }

  private:
    class Row;
    struct Repeat
    {
        std::string text;
        std::int64_t times = 0;
    };
    struct Npc
    {
        bool known = false;
        SeenClip clip;
        std::string by;          // who started the clip
        double since = 0;
        std::string clip_before; // the last one that was on him for longer than 1 tick's work
        double ran_before = 0, fade_before = 0;
        bool cut_before = false;
        bool judged_unseen = false, judged_frozen = false;
        double seen_at = -1;     // when the player's side first showed it
        std::map<std::string, std::vector<double>, std::less<>> starts;   // clip to when
        std::map<std::string, std::vector<double>, std::less<>> schedules; // schedule to when
        std::map<std::string, Repeat, std::less<>> last;                   // kind and topic to what was written last
        NpcLook look;
        double looked = -1;
        double slides_since = -1;
        bool slides = false;
        std::string shown_clip;
        std::string blend_from, blend_to; // the change on the player's side that fades now
        double blend_since = -1, blend_fade = -1; // the fade is the one the game gave the old clip
        int snap_wait = 0;       // looks left in which a blend may still show
        std::string snap_from;
        bool apart = false;
        double passive_since = -1;
        bool passive = false;
        // The hit that waits for its reaction.
        double hit_at = -1;
        std::string hit_part;
        std::string hit_shows;   // the first clip or layer after it
        double first_after = -1;
        // The body clip that shows the hit, until nothing fades out under it any more.
        std::string late_clip;
        double late_hit = 0, late_set = 0, late_shown = -1;
        double late_in = 0, late_under = 0;
        // The last jolt on the player's own screen: when it was asked for, how long its clip is, whether his shot asked,
        // and how long after that he saw it move and saw it whole.
        double jolt_at = -1, jolt_seconds = 0, jolt_moves = -1, jolt_full = -1;
        bool jolt_by_shot = false;
    };
    struct Way
    {
        std::int64_t times = 0, cut = 0, blended = 0, snapped = 0;
        double ran = 0, ran_least = 0, blend = 0, blend_most = 0, fade_least = 0, late = 0;
        std::int64_t seen = 0;
        double fade_out = 0, fade_in = 0;
        std::string by, way;
    };
    struct Reaction
    {
        std::int64_t times = 0;
        double sum = 0, most = 0;
    };

    struct Bare
    {
        double sum = 0, longest = 0, since = -1;
        std::int64_t times = 0;
        bool judged = false;
        std::string last; // the face he had
    };
    struct Faces
    {
        double lived = 0;
        Bare game, shown;
        std::string layer_by; // who last put something that is no face on a layer
    };

    // How often an NPC shoots while he sees his enemy, and what holds him when he does not.
    struct Fire
    {
        std::string model, weapon_gate, own_gate; // the last 2 as told by the hands and by his planner
        double fights = 0, last_shot = -1, rested = 0;
        std::int64_t shots = 0, bursts = 0, rests = 0;
        std::map<std::string, double> held; // reason to seconds
    };
    void fire(double now, Handle npc, const NpcLook& look, double passed);
    void shot(Fire& of, double at) const;
    bool shots_told_ = false; // each round is told of, else only the last attack of every look is known

    void write(Row& row);
    // Writes a finding and counts it under `about`, which holds no numbers so the same trouble falls together.
    void find(double now, Handle npc, std::string_view kind, std::string_view about, std::string_view detail);
    bool repeats(std::vector<double>& times, double now, double span, double count) const;
    void anim(double now, Handle npc, const Npc& row, const NpcLook& look, const Vec3& moved, double slide);
    // Where the time from the hit to its reaction goes, 1 row for each hit.
    void latency(double now, Handle npc, Npc& row, const NpcLook& look);
    void reacts(double now, Handle npc, Npc& row, std::string_view clip);
    // The time a living soldier has no face on top of his body, on either side of the game.
    void face(double now, Handle npc, const NpcLook& look, double passed);
    const LayerLook* face_of(const std::vector<LayerLook>& layers) const;
    bool is_reaction(std::string_view clip) const;
    bool left_out(std::string_view kind) const;
    void hit(double now, Handle npc, std::string_view part);
    std::string who(Handle npc) const;

    DebuggerSettings settings_;
    std::uint32_t mask_ = ~0u;
    std::uint64_t number_ = 0;
    struct Thing
    {
        ThingLook look;
        std::string written;
    };
    std::map<Handle, Thing> things_;
    std::map<Handle, Faces> faces_; // stays when he is gone, for the report
    std::map<Handle, Npc> npcs_;
    std::map<Handle, Fire> fires_;
    std::vector<std::pair<Handle, Fire>> past_fires_; // of those who are gone, for the report
    double watched_ = 0; // seconds, of all living soldiers together
    std::map<std::string, std::map<std::string, std::int64_t>> found_; // kind to about to times
    std::map<std::string, std::int64_t> refused_;
    std::map<std::string, std::map<std::string, Reaction>> reactions_; // part to clip
    std::map<std::pair<std::string, std::string>, Way> ways_; // from, to
    std::vector<std::string> marks_;
    std::vector<std::string> rows_, findings_;
    double first_ = -1, last_ = 0;
};
} // namespace npci
