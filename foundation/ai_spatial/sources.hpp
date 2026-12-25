// What the spatial core needs from a world: a navigation mesh and rays. The plugin answers from the running game,
// a bake command from files, a test from a few numbers. Nothing in the core knows which one it is.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "geometry.hpp"

namespace npci::spatial
{
// A polygon by the engine's own reference. 0 is no polygon.
using PolyKey = std::uint32_t;
constexpr PolyKey kNoPolygon = 0;
// The traverse type of a plain walking link.
constexpr std::uint8_t kWalk = 0xff;
// The type of a link along a zipline. No type of the engine is that high.
constexpr std::uint8_t kRide = 0xfe;

// A ride along a zipline.
struct Ride
{
    Handle line = kNoHandle;
    Vec3 on, off;          // the ground where he gets on, and where he lands
    float seconds = 0;     // getting on and off included
    std::vector<Vec3> way; // where his feet are, from the first hold to the last
};

struct NavEdge
{
    PolyKey to = kNoPolygon; // kNoPolygon: a wall, nobody walks across
    Vec3 a, b;               // in the direction of the polygon's outline
    std::uint8_t traverse = kWalk;
    std::shared_ptr<const Ride> ride; // of a link with kRide, none otherwise
};

struct NavPolygon
{
    PolyKey key = kNoPolygon;
    Vec3 centre;
    float radius = 0; // from the centre to the farthest vertex
    std::vector<Vec3> outline;
    std::vector<NavEdge> edges; // walls and links; a side can have several of each
    std::uint16_t group = 0;
};

class NavSource
{
  public:
    virtual ~NavSource() = default;
    // Null when the polygon is gone or may not be used now. The pointer is good until revision() changes.
    virtual const NavPolygon* polygon(PolyKey key) const = 0;
    // Every usable polygon that may lie within `radius` of the point on the ground plane.
    virtual void around(const Vec3& centre, float radius, std::vector<PolyKey>& out) const = 0;
    // Another number whenever polygons or links may have changed.
    virtual std::uint64_t revision() const = 0;
};

// What a ray stops at.
enum class Ray
{
    shot,   // bullets
    sight,  // eyes
    body,   // a person's movement
    ground, // the world alone
    thrown  // a grenade
};

struct Hit
{
    bool hit = false;
    bool inside = false; // started inside something solid
    float fraction = 1;
    Vec3 position;
    Vec3 normal;
    Handle entity = kNoHandle; // kNoHandle: the world itself, or nothing
    bool sky = false;          // what it met is the sky, not something to bump into
    int surface = -1;          // for surface_name, below 0: not known
};

class TraceSource
{
  public:
    virtual ~TraceSource() = default;
    // People never stop a ray: a teammate is not cover. `ignore` is an entity to pass through.
    virtual Hit line(const Vec3& from, const Vec3& to, Ray kind, Handle ignore = kNoHandle) = 0;
    // A body of the given bounds around the moving point.
    virtual Hit hull(const Vec3& from, const Vec3& to, const Vec3& mins, const Vec3& maxs, Ray kind,
                     Handle ignore = kNoHandle) = 0;
    // What a surface is made of, in the words of the game's list of surfaces. Empty when nobody knows.
    virtual std::string surface_name(int) const
    {
        return {};
    }
    bool clear(const Vec3& from, const Vec3& to, Ray kind)
    {
        const Hit hit = line(from, to, kind);
        return !hit.hit && !hit.inside;
    }
};

// Asked between 2 steps of a long search. False: stop and return the best so far, marked open.
using More = std::function<bool()>;
inline bool go_on(const More& more)
{
    return !more || more();
}

// The person the geometry is for. The game's hull replaces radius, height and step when it can be read.
struct Body
{
    float radius = 0;
    float height = 0;
    float step = 0;
    float crouched_height = 0;
    float crouched_eye = 0;
    float standing_eye = 0;
    float muzzle = 0;     // standing, weapon up
    float mesh_voxel = 0; // the mesh keeps the radius and up to this much more away from a wall
};

enum class Stance
{
    standing,
    crouched
};
} // namespace npci::spatial
