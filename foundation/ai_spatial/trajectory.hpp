// Thrown things: which arcs reach a point, whether ceilings, walls and lintels let them through, where the thing
// ends after its bounces, and whether anybody on the thrower's side is hurt. Engine-free.
#pragma once

#include <string>
#include <vector>

#include "sources.hpp"

namespace npci::spatial
{
// How 1 kind of grenade flies and bursts. Comes from the weapon's own data.
struct Projectile
{
    float speed = 0;   // the fastest throw
    float slowest = 0; // the slowest throw the thrower can make; equal to speed for a fixed launch speed
    float gravity = 0; // units per second squared, above 0
    float radius = 0;  // of the thing itself
    float fuse = 0;    // seconds from the throw to the burst; 0: bursts on impact
    float bounce_shallow = 0, bounce_sharp = 0; // speed kept along the surface at a glancing and a square hit
    float bounce_normal = 0;                    // speed kept away from the surface
    float bounce_randomness = 0;
    float roll_keep = 0;        // share of the speed left after 1 second of rolling
    float bounce_speed = 0;     // on a floor, slower than this it rolls
    float inner_radius = 0, outer_radius = 0;   // full damage, no damage
    // The surface that ends the flight, by how much it faces up (1: a level floor). 0: every surface, it sticks or
    // goes off there. Above 1: none does, only the fuse.
    float stops_on = 0;
};

struct Friend
{
    Handle who = kNoHandle;
    Vec3 position; // where the feet will be when it bursts
};

// When surfaces are used to get to the target.
enum class Banking
{
    blocked, // only when nothing else gets there
    first,   // off a wall or a ceiling when 1 leads there, else straight
    only     // never straight
};

struct ThrowSettings
{
    float chord_error = 0;     // how far a straight piece of the sweep may cut the arc
    float aim_error = 0;       // degrees the thrower's hand is off
    float friend_margin = 0;   // room between a burst and a teammate past the damage radius
    float arc_margin = 0;      // room between the arc and a teammate's body
    float floor_normal = 0;    // a surface flatter than this is a floor
    float rest_speed = 0;      // slower than this on a floor it lies still
    float squeeze = 0;         // the share of the time range at which bisection stops
    float settle_seconds = 0;  // how long a thing without a fuse is followed after the first hit
    float bank_step = 0;       // degrees between 2 looks for a surface to bounce it off, 0: no banked throws
    Banking bank = Banking::blocked;
};

struct Throw
{
    bool found = false;
    std::string reason;       // why not: "reach", "blocked", "friend_arc", "friend_burst", "short_fuse", "off_target"
    Vec3 from;
    Vec3 velocity;
    float seconds = 0;        // to the first landing
    float burst_seconds = 0;
    Vec3 landing;
    Vec3 burst;               // where it goes off, bounces included
    float error_radius = 0;   // how far the burst may be off, honestly
    bool banked = false;      // it reaches the target off a wall, a ceiling or a floor
    Vec3 aim;                 // the point the hand throws at: the landing, or the surface of a banked throw
    std::vector<Vec3> points; // the flown line, bounces included
};

Vec3 arc_point(const Vec3& from, const Vec3& velocity, float gravity, float seconds);
// The shortest and longest flight between 2 points that the speed allows. False when out of reach.
bool flight_times(const Vec3& from, const Vec3& to, const Projectile& projectile, float& shortest, float& longest);
Vec3 launch_velocity(const Vec3& from, const Vec3& to, float gravity, float seconds);

// What a burst does to a person at `feet`: 0 none to 1 full. Tries the lines the game tries.
float burst_share(TraceSource& traces, const Vec3& burst, const Vec3& feet, const Body& body,
                  const Projectile& projectile);

// The best throw from a hand at `from` to `to`. A flat quick arc is preferred, a high one is taken when something is
// in the way. `tolerance` is how far from `to` the burst may be. The thrower counts as a friend too.
Throw solve_throw(TraceSource& traces, const Vec3& from, const Vec3& to, float tolerance, const Projectile& projectile,
                  const Body& body, const std::vector<Friend>& friends, const ThrowSettings& settings, Handle thrower,
                  const More& more);

// The same for a hand that has 1 launch per point, the slowest one that gets there. That is how the game's NPCs throw.
// When that arc is blocked, surfaces around the hand are tried as a bank: the thing is thrown at the surface and comes
// to the target after 1 or more bounces. ThrowSettings::bank can ask for that before the straight arc is tried.
Throw solve_toss(TraceSource& traces, const Vec3& from, const Vec3& to, float tolerance, const Projectile& projectile,
                 const Body& body, const std::vector<Friend>& friends, const ThrowSettings& settings, Handle thrower,
                 const More& more);
// The flight time of that launch.
float toss_seconds(const Vec3& from, const Vec3& to, float gravity);

// Follows a flying thing to where it will burst or come to rest.
struct Prediction
{
    Vec3 burst;
    float seconds = 0;
    float error_radius = 0;
    std::vector<Vec3> points;
};
Prediction predict(TraceSource& traces, const Vec3& position, const Vec3& velocity, const Projectile& projectile,
                   float fuse_left, const ThrowSettings& settings, Handle ignore);
} // namespace npci::spatial
