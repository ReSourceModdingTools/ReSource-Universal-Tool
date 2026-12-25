// world.json: every number the spatial queries use. Engine-free.
#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "../data/settings_json.hpp"
#include "../../../foundation/ai_spatial/clip_places.hpp"
#include "../../../foundation/ai_spatial/danger.hpp"
#include "../../../foundation/ai_spatial/influence.hpp"
#include "../../../foundation/ai_spatial/lines.hpp"
#include "../../../foundation/ai_spatial/routes.hpp"
#include "../../../foundation/ai_spatial/terrain.hpp"
#include "opponent_watch.hpp"

namespace npci
{
// Where in the time of 1 query (work.query_seconds) a stage has to end, 0 to 1. The last stage has the rest.
struct WorkShares
{
    float cover_flood = 0, cover_gather = 0;
    float way_path = 0, way_gather = 0;
    float flank_goals = 0;
    float vantage_flood = 0, vantage_gather = 0;
    float rally_first = 0, rally_second = 0, rally_gather = 0;
    float entries_flood = 0;
    float clearing_thresholds = 0;
    float dead_ground_flood = 0;
    float drop_flood = 0;
    float drop_weigh = 0;
    float escape_flood = 0, escape_gather = 0;
};
struct ShareName
{
    const char* name;
    float WorkShares::*to;
};
const std::vector<ShareName>& share_names();

// Whose amounts of a layer count for somebody.
enum class LayerSide : std::uint8_t
{
    group, // what his own squad laid there, or he alone when he has none
    team,  // what his team laid there
    others // what every side but his team laid there, and nobody's
};
struct LayerUse
{
    LayerSide whose = LayerSide::team;
    bool wanted = false; // more of it is better
    float full = 0;      // the amount that counts whole
    float spot = 0;      // weight in what a cover spot's ground is worth, against the other layers and openness
    float route = 0;     // seconds of detour 1 second on full ground is worth
    float retreat = 0;   // score a place to flee to loses, against the weights of `escape`
};
struct FeedSettings
{
    float seconds = 0;      // between 2 rounds for the same squad
    // Where an opponent threatens no more whose weapon is not known. A known weapon brings its own curve.
    float threat_reach = 0;
    float sight_some = 0, sight_unknown = 0; // what such a line of sight counts against a full one
    float strength_reach = 0;
    float loss_reach = 0, loss_amount = 0;
    float fire_reach = 0, fire_amount = 0; // of 1 hit
    float traffic_amount = 0;              // of 1 round an opponent was seen there
};
struct ClaimSettings
{
    float way_seconds = 0, lane_seconds = 0, threshold_seconds = 0; // what crossing a teammate's costs
    float hold = 0;        // seconds a polygon of a way stays taken
    float lane_hold = 0;   // seconds a line of fire counts after somebody aimed along it
    float lane_half_width = 0;
};
struct DoorSettings
{
    float seconds = 0;      // between 2 looks at the doorways near soldiers
    float open_seconds = 0; // what a closed one costs on a way
    float sound_length = 0; // how much longer it makes the way of a sound
};
struct ShieldSettings
{
    float seconds = 0; // between 2 looks for a carried shield
    float reach = 0;   // how far in front of its carrier
    float moved = 0;   // the carrier went this far and the thing came along
    float step = 0;    // between the rays that measure its width, above 0
};
struct SurveySettings
{
    bool enabled = false;
    float write_seconds = 0; // between 2 writes while more is learned
    std::string folder;      // below the game's folder
};
// A kind of danger and the weapons that make it. A row without weapons is for all others.
struct DangerRow
{
    std::string kind;
    std::vector<std::string> weapons;
    std::string projectile; // a row of `projectiles`, empty: its flight is not known
    std::string grenade;    // what a soldier calls such a grenade: frag, arc, ... Empty: he has no word for it
    float damage = 0;       // at the centre, the game does not say
    bool lasting = false, blocks_sight = false;
};

struct WorldSettings
{
    spatial::Body body;
    spatial::ExposureSettings exposure;
    spatial::CoverSettings cover;
    spatial::CoverWeights cover_weights;
    float cover_switch_margin = 0;
    float cover_crowded_seconds = 0; // a corner the game gave up since the enemy came too close is avoided this long
    float cover_retest_seconds = 0;  // a door or a prop may have moved: his cover is tested anew after this long
    float cover_settle_seconds = 0;  // who comes to standing cover stays on his feet this long between 2 decisions
    spatial::RouteSettings routes;
    spatial::ClearingSettings clearing;
    spatial::VantageSettings vantage;
    spatial::ThrowSettings throwing;
    spatial::EscapeWeights escape;
    float escape_horizon = 0, escape_reaction = 0, escape_dodge = 0;
    float cornered_distance = 0, cornered_seconds = 0;
    spatial::LineSettings lines;
    float line_look_seconds = 0, line_move = 0;
    std::string line_class; // the C++ class of a zipline in the game
    float drop_seconds = 0, drop_exposure_seconds = 0;

    float run_speed = 0;
    std::uint32_t traverse_mask = 0; // used for somebody whose own mask cannot be read
    std::map<std::uint8_t, float> traverse_seconds;

    float query_seconds = 0;  // real time 1 query may take, 0: no end
    int job_priority = 0;
    int watch_priority = 0; // of looking at opponents, before the ground that is worked out ahead
    OpponentSettings opponents;
    float ground_reach = 0;   // how far off the mesh a point may lie
    float ground_height = 0;
    float travel_seconds = 0; // how far floods go when nobody says
    float prepare_radius = 0; // around a fight
    float mirrored_error = 0; // added to dangers the game tells about
    float area_seconds = 0;   // an area nobody asked for this long is let go, 0: never
    float influence_seconds = 0; // game time between 2 updates of the layers
    float danger_detour = 0;  // seconds of detour 1 point of expected damage is worth
    float retry_growth = 0;   // times more time for a query that ran out of it, each time it is asked again
    float ground_weight = 0;  // of what lies on a cover spot's ground, against the other cover weights
    float openness_weight = 0; // of how open the ground is, against the layers' `spot`
    WorkShares shares;
    FeedSettings feeds;
    ClaimSettings claims;
    DoorSettings doors;
    ShieldSettings shields;
    SurveySettings survey;
    std::vector<DangerRow> dangers;

    std::map<std::string, spatial::LayerSettings> layers;
    std::map<std::string, LayerUse> layer_uses; // the same names
    std::map<std::string, spatial::Projectile> projectiles;
    std::vector<spatial::EntryKind> entries;
    std::map<std::string, spatial::PlaceKind> clip_places;
};

// False when nothing usable was read. `out` is only changed on success.
bool read_world_settings(std::string_view text, WorldSettings& out, Problems& problems);
} // namespace npci
