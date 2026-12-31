#pragma once
// Moving along paths, evaluated the way the game does it: script movers (moves, round turns, turns in place,
// jumps, waits), trains on curved track, floating physics movers, rotators, air ships and cameras. One evaluator feeds the
// drawn path, the playback, the checks and the script generator. What follows what, and every key each one reads,
// is data: foundation/profiles/rebuild/path-followers.json.
#include "formats/map_document.hpp"

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace rsr::map::path
{
using Properties = std::vector<std::pair<std::string, std::string>>;

struct KeyInfo
{
    std::string id, key, label, tip, unit, type, fallback;
    std::string on{"1"};          // value a toggle writes; empty value = off
    bool more{};                  // rarely needed: the panel keeps it in the last fold
    std::optional<double> above;  // must be greater than this
    std::optional<double> from;   // must be this or greater
    std::vector<std::pair<std::string, std::string>> choices; // value, label
};
struct NodeType
{
    std::string id, label, classname, editorclass;
    bool by_target{};       // linked by target = targetname, otherwise by link_to_guid
    bool first_link_only{}; // the engine follows the first link and ignores the rest
    Properties write;
};
enum class Motion
{
    Mover,
    Physics,
    Train,
    Air,
    Rotate,
    Seesaw,
    Camera
};
// 1 part of the picture of a kind, on a sheet of 100 by 60.
struct PictureStroke
{
    std::string role; // path, arrow, node, body or detail
    std::vector<float> points; // x, y, x, y ...
};
struct FollowerType
{
    std::string about; // 1 plain line for the panel
    std::vector<PictureStroke> picture;
    std::string id, label, editorclass, untested;
    std::vector<std::string> classes, child_classes, car_classes;
    Motion motion{Motion::Mover};
    std::string runtime; // stock or generated
    int node{-1};        // index into Catalog::nodes, -1 when it needs no path
    bool without_editorclass{}, fallback_node{}, needs_model{};
    bool trigger{}; // its first link has to be a trigger
    bool bodiless{};        // nothing to see in the game: gets no model, and selected objects only give the place
    bool path_optional{};   // also works standing still, without a path
    bool attach_children{}; // no stock script attaches what it carries, so the map script does
    std::string children;     // links = what it links to, parents = what links to it, cars, or empty
    std::string children_key; // key that must be 1 before children are carried
    Properties when, write;
    std::vector<std::string> keys, node_keys, car_keys;
};
// Numbers of the engine and of the stock mover script, read from the profile.
struct EngineLimits
{
    double position{}, train_sample_spacing{}, train_samples{}, roll_scale{}, train_stop_speed{}, train_stop_time{},
        physics_think{}, physics_blend{}, arc_least_length{}, arc_least_dot{}, path_ease{}, rotate_ease{},
        server_tick{}, seesaw_sink{}, seesaw_reach{};
};
struct Catalog
{
    EngineLimits limits;
    std::vector<KeyInfo> keys;
    std::vector<NodeType> nodes;
    std::vector<FollowerType> followers;
    Properties carrier; // written to a new mover that has no model of its own
    const KeyInfo *key(std::string_view id) const;
    const FollowerType *follower(std::string_view id) const;
    int node(std::string_view id) const;
    bool ready() const { return !nodes.empty() && !followers.empty(); }
};
// Parsed once. Not ready() when the profile is missing or damaged.
const Catalog &catalog();

std::string value(const Properties &properties, std::string_view key);
// The number in a key, or nothing when the key is absent, empty or not a finite number.
std::optional<double> number(const Properties &properties, std::string_view key);
// The number a key has, else the profile default of that key, else 0.
double setting(const Properties &properties, std::string_view key_id);
bool enabled(const Properties &properties, std::string_view key);

// Index into catalog().nodes, or -1.
int node_type_of(const Entity &entity);

struct Node
{
    ObjectId id{};
    int type{-1};
    Vec3 origin{}, angles{};
    Properties properties;
    std::vector<int> next, previous; // in link order
};
struct Follower
{
    ObjectId id{};
    int type{-1}; // index into catalog().followers
    Vec3 origin{}, angles{};
    Properties properties;
    std::vector<int> first;         // path nodes it links to
    std::vector<ObjectId> children; // what it carries
    int lead{-1};                   // index of the follower in front when this is a train car
    bool trigger{};                 // its first link is a trigger
    std::optional<double> hinge;    // seesaw: height its hinge has to be at, see hinge_height
};
struct PathGraph
{
    std::vector<Node> nodes;
    std::vector<Follower> followers;
    std::unordered_map<ObjectId, int> node_index, follower_index;
    int node(ObjectId id) const;
    int follower(ObjectId id) const;
};
PathGraph build_path_graph(const Document &document);
// Height for the hinge of a seesaw under these brush entities. The stock script takes the height of a plank from its
// own bounds and counts players whose feet are that far above the hinge, so the hinge belongs at its underside.
std::optional<double> hinge_height(const std::vector<const Entity *> &planks);

// Fraction of the way and speed (as a share of the average of the flat part) for a move with easing.
struct Eased
{
    double fraction{}, rate{};
};
Eased eased(double elapsed, double duration, double ease_in, double ease_out);
bool valid_move(double duration, double ease_in, double ease_out, Vec3 destination);

// Track from one train node to its next. samples are what the engine keeps; it travels straight between them.
struct TrainCurve
{
    enum class Shape
    {
        None,
        Straight,
        Hermite,
        Arc
    } shape{Shape::None};
    std::vector<Vec3> samples;
    double length{}, straight{};
};
TrainCurve train_curve(const PathGraph &graph, int node);

enum class LegKind
{
    Line,
    Arc,
    Turn,
    Teleport,
    Curve,
    Drift, // simulated physics mover
    Wait,
    Spline // smooth in time: place and angles with a speed at both ends
};
struct Leg
{
    LegKind kind{LegKind::Line};
    int from{-1}, to{-1}; // graph nodes, -1 = where the follower stands in the map
    double start{}, duration{}, ease_in{}, ease_out{};
    Vec3 a{}, b{}, a_angles{}, b_angles{}, anchor{}, from_angles{}; // from_angles: angles of the node an arc leaves
    double length{}, distance{}; // distance = travelled before this leg
    Vec3 a_speed{}, b_speed{}, a_turn{}, b_turn{}; // Spline: per second at both ends. b_angles counts on from a_angles
    std::vector<Vec3> points;    // Curve and Drift
    std::vector<double> times;   // Drift: time of each point from the start of the leg
};
struct Phase
{
    double start{}, duration{}, distance{}, speed{}, accel{}; // train: constant acceleration piece
};
struct Issue
{
    ObjectId entity{};
    bool error{};
    std::string text;
};
struct Arrival
{
    int node{-1};
    double time{};
};
struct PathPlan
{
    Motion motion{Motion::Mover};
    std::vector<Leg> legs;
    std::vector<Phase> phases;     // train only
    std::vector<Arrival> arrivals; // first arrival at each node, in order
    std::vector<Issue> issues;
    double duration{};             // time of everything in legs/phases
    std::optional<double> loop_start; // with loop_start the time from there to duration repeats
    double track_length{};
    std::optional<double> track_loop; // train: distance where the track joins itself
    Vec3 spin_axis{};
    double spin_speed{}; // rotator that never stops, degrees per second
    double roll_strength{}, roll_max{}, roll_ahead{};
    Vec3 rest{}, rest_angles{};
    bool face_motion{}, estimate{}; // estimate: the engine simulates this, the preview is close but not exact
    bool playable{};
};
// Branches: choices holds the next node wanted after a node (key 0 = the first node of the follower). Without a
// choice a node named for the mover wins, as in the game, then the first link; the game picks the others at random.
using Choices = std::map<ObjectId, ObjectId>;
PathPlan plan_path(const PathGraph &graph, int follower, const Choices &choices = {});

struct Pose
{
    Vec3 position{}, angles{}, direction{};
    double distance{}, speed{};
    int leg{-1};
    bool waiting{};
};
Pose pose_at_time(const PathPlan &plan, double seconds);
Pose pose_at_distance(const PathPlan &plan, double distance);
// A cubic through a and b that has these speeds (per second) at its ends, f of the way through duration seconds. The
// camera script of the game uses the same formula.
Vec3 spline_point(Vec3 a, Vec3 b, Vec3 a_speed, Vec3 b_speed, double duration, double f);
Vec3 spline_speed(Vec3 a, Vec3 b, Vec3 a_speed, Vec3 b_speed, double duration, double f);
// How far from the ends of a leg its direction is read, because at rest there is none.
inline constexpr double spline_edge = 0.001;
// Points to draw for a leg.
std::vector<Vec3> leg_points(const Leg &leg);
// Points to draw between two nodes that nothing travels yet.
std::vector<Vec3> link_points(const PathGraph &graph, int from, int to);
// Where something ends up that is carried from rest to pose.
Pose carried(const Pose &pose, Vec3 rest, Vec3 rest_angles, Vec3 origin, Vec3 angles);

void angle_vectors(Vec3 angles, Vec3 &forward, Vec3 &right, Vec3 &up);
Vec3 direction_angles(Vec3 direction);

// Compares the evaluator with the engine's formulas. Empty when everything matches.
std::string test_map_path_eval();
} // namespace rsr::map::path
