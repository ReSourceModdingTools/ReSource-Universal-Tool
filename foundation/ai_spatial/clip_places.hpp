// Places a clip fits: at a railing, at the edge of a drop, before a seat, at a corner. What such a place looks like is
// told by a few probes around a person, so a new kind needs no code. Engine-free.
#pragma once

#include <string>
#include <vector>

#include "clearing.hpp"
#include "navigation.hpp"

namespace npci::spatial
{
// 1 ray from his feet's point of view: x is ahead of him, y to his left, z up.
struct Probe
{
    Vec3 from, to;
    float size = 0;             // half the width of what is moved along it, 0: a thin ray
    bool hits = false;          // true: something has to be there. False: nothing may be
    float least = 0, most = 0;  // how far along it the hit has to be; most 0: anywhere on it
};

enum class PlaceSource : std::uint8_t
{
    ground,   // the middle of open ground, every way he can face
    wall,     // before the edge of the ground, facing it
    wall_end, // where such an edge ends, facing along it
    opening   // before a narrow place, facing through it
};

struct PlaceKind
{
    std::string id;
    PlaceSource source = PlaceSource::ground;
    float off = 0;     // how far back from the edge or the opening he stands
    float yaw = 0;     // turned left from what the source faces
    float step = 0;    // along an edge; on open ground the degrees between 2 tries
    float spacing = 0; // to the next place of this kind
    std::vector<Probe> probes;
};

struct ClipPlace
{
    PolyKey polygon = kNoPolygon;
    Vec3 position;
    float yaw = 0;
    float seconds = 0; // the way there
};

struct ClipQuery
{
    Vec3 around;
    float within = 0;
    std::vector<Vec3> taken;
    std::vector<Threshold> openings; // only read for PlaceSource::opening
};

// Whether somebody who stands there and faces that way finds what the kind asks for.
bool fits(TraceSource& rays, const PlaceKind& kind, const Vec3& feet, float yaw);
// Reachable places of `travel` only, the soonest first, `wanted` at most. `open` is set when time ran out first.
std::vector<ClipPlace> find_clip_places(const NavSource& nav, TraceSource& rays, const Flood& travel,
                                        const Body& body, const PlaceKind& kind, const ClipQuery& query,
                                        std::size_t wanted, const More& more, bool& open);
} // namespace npci::spatial
