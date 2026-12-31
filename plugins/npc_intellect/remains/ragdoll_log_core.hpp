// The record of falling bodies: how far each joint of a ragdoll turns past its limits and is pulled apart, and when
// the body comes to rest. Engine-free: the module reads the game, this works the numbers out and writes the rows.
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "../data/settings_json.hpp"
#include "../kernel/types.hpp"

namespace npci
{
struct RagdollLogSettings
{
    bool enabled = true;
    std::string folder; // below the game's folder
    double samples_per_second = 0;
    // The steps of the physics themselves, enough to calculate a fall again outside the game. Takes effect with a start
    // of the game, because the step is only watched when it is wanted.
    bool every_step = false;
    double step_seconds = 0; // every step for so long after the start of a fall, in time of the physics
    double later_steps_per_second = 0;
    double later_seconds = 0; // and then so many, until so long after the start
};
bool read_ragdoll_log_settings(std::string_view text, RagdollLogSettings& out, Problems& problems);

// A turn the way the physics keeps it, w first.
struct Turn
{
    float w = 1, x = 0, y = 0, z = 0;
};
// 4 numbers of the game as a turn. `w_at`: which of them is w, the other 3 are x, y and z in this order.
Turn turn_of(const std::array<float, 4>& numbers, std::size_t w_at);
Turn operator*(const Turn& a, const Turn& b);
Turn inverse(const Turn& turn);
Vec3 turned(const Turn& turn, const Vec3& point);

enum class JointKind
{
    none, // the first body, or a joint of another kind
    ball, // 3 axes, each with its own limits
    hinge // 1 axis
};

struct JointAxis
{
    Vec3 axis;
    float low = 0, high = 0; // radians
    float force = 0;         // what brakes the turn, the friction of the model
};

struct RagdollJoint
{
    JointKind kind = JointKind::none;
    Turn rest; // of the 2 bodies to each other in the pose the model was made in
    std::vector<JointAxis> axes;
};

struct RagdollPart
{
    std::string bone;
    int parent = -1;
    float mass = 0;
    RagdollJoint joint;
};

struct RagdollBody
{
    Turn turn;
    Vec3 at, velocity, spin; // spin in radians per second
};

// The 2 bodies of a joint as the joint names them, with the place it holds on each.
struct JointEnds
{
    RagdollBody reference, moved;
    Vec3 reference_anchor, moved_anchor;
};

// The angles the game compares with the limits, in radians, 1 for each axis. The same formulas as the game's own.
std::vector<double> joint_angles(const RagdollJoint& joint, const Turn& reference, const Turn& moved);
// How far an angle is outside its limits, the shorter way round. 0 inside them and when the limits are off.
double past_limit(double angle, double low, double high);
// The distance between the 2 places that the joint should keep together, in game units.
double joint_gap(const JointEnds& ends);

// 1 part of a ragdoll at a moment.
struct RagdollMoment
{
    RagdollBody body;
    JointEnds ends;
    std::vector<int> pushed; // for each axis what the game's own check said in the last step: 0 inside, 1 below, 2 above
};

// 1 body in 1 step of the physics, read when the step is solved and before the body is moved.
struct StepBody
{
    RagdollBody before;  // where it is, how fast it was when the step began
    Vec3 velocity, spin; // how fast it leaves the step
    Vec3 force, torque;  // everything on it but the joints and contacts
    Vec3 steady_force, steady_torque;
    float mass = 0, gravity_share = 1;
    std::array<float, 12> inertia{}; // 3 rows of 4 in the axes of the body
    std::uint32_t flags = 0;
    int tunnel = 0; // 1: it was put back to where it hit something
};
struct StepPart
{
    StepBody body;
    // 1 for each row the solver has for the joint and for what limits its turn: how hard it held in this step.
    std::vector<float> held, limited;
    std::vector<int> pushed;                // see RagdollMoment
    std::vector<std::vector<float>> limits; // for each axis every number of its limit
    std::string body_bytes, joint_bytes, limiter_bytes; // as the game has them, only in the first step
};
struct StepContact
{
    int part = 0;
    enum class With
    {
        world,
        part,
        body
    } with = With::world;
    int other_part = 0;
    StepBody other; // only With::body: something else that moves
    bool turned_round = false; // the normal points out of the part
    Vec3 at, normal;
    float depth = 0;
    std::uint32_t mode = 0;
    std::vector<float> surface; // friction, bounce and softness, in the order of the game
    std::vector<float> held;    // along the normal and the 2 ways across it
};
struct RagdollStep
{
    double clock = 0; // seconds of real time
    int frames = 0;   // drawn since the start of the fall
    float length = 0, erp = 0, cfm = 0;
    int rounds = 0; // of the solver
    Vec3 gravity;
    std::vector<StepPart> parts;
    std::vector<StepContact> contacts;
};
// What pushes a body besides its weight, its own spin and the steady forces the game keeps on it.
Vec3 added_force(const StepBody& body, const Vec3& gravity);
Vec3 added_torque(const StepBody& body);

// What a ragdoll began with: 0 for a body whose death clip was played first.
struct RagdollPush
{
    Vec3 force;
    int bone = -1; // the one that was hit
};

// Every ragdoll from its start until it rests or is removed. Nothing is kept of it afterwards.
class RagdollLog
{
  public:
    using Key = const void*;

    void configure(const RagdollLogSettings& settings)
    {
        settings_ = settings;
    }
    void begin(Key ragdoll, std::string model, std::vector<RagdollPart> parts, const RagdollPush& push = {});
    bool known(Key ragdoll) const
    {
        return live_.count(ragdoll) != 0;
    }
    // Whether the next sample is wanted at this game time.
    bool due(Key ragdoll, double now) const;
    void sample(Key ragdoll, double now, const std::vector<RagdollMoment>& moments);
    // Called for every step of the physics, also those that are not written: the time of the fall is counted here.
    // True when this step is wanted.
    bool step_due(Key ragdoll, float length);
    bool first_step(Key ragdoll) const;
    void step(Key ragdoll, const RagdollStep& step);
    // The last row of a ragdoll: it lies still, or the game removes it before that.
    void end(Key ragdoll, double now, const std::vector<RagdollMoment>& moments, bool rested);
    // Rows ready for the file, 1 JSON object each.
    std::string take_rows();
    const std::vector<RagdollPart>* parts(Key ragdoll) const;
    std::vector<Key> live() const;

  private:
    struct Worst
    {
        int part = -1, axis = 0;
        double amount = 0;
    };
    struct Row
    {
        std::uint64_t id = 0;
        std::string model;
        std::vector<RagdollPart> parts;
        double started = 0, next = 0;
        unsigned samples = 0;
        unsigned steps = 0, steps_written = 0;
        double fallen = 0, next_step = 0, clock = 0; // time of the physics, and when its first step was
        std::vector<std::vector<std::vector<float>>> limits; // as last written, for each part
        bool sound = true; // false once a number of the physics was not a number
        Worst fall_turn, fall_gap;
    };
    struct Reading
    {
        std::vector<double> angles, past;
        double gap = 0;
    };
    std::vector<Reading> measure(Row& row, const std::vector<RagdollMoment>& moments, Worst& turn, Worst& gap) const;
    void write_start(const Row& row, const RagdollPush& push);

    RagdollLogSettings settings_;
    std::map<Key, Row> live_;
    std::uint64_t last_id_ = 0;
    std::string rows_;
};
} // namespace npci
