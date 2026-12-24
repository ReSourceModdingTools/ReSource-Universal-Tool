// How much of a person others can see and hit from where they are believed to be. Engine-free.
#pragma once

#include <map>
#include <tuple>
#include <vector>

#include "sources.hpp"

namespace npci::spatial
{
// Shares from 0 to 1. Smoke hides from eyes and stops no bullet, so there are 2 numbers.
struct Exposure
{
    float seen = 0;
    float hittable = 0;
};

struct ExposureSettings
{
    float reuse_seconds = 0; // how long a ray's answer stays good
    float reuse_grid = 0;    // points closer than this share an answer
};

// The points of a body a threat looks for, from the ground up.
std::vector<float> body_points(const Body& body, Stance stance);

class ExposureTracer
{
  public:
    ExposureTracer(TraceSource& traces, const Body& body, const ExposureSettings& settings);
    void configure(const Body& body, const ExposureSettings& settings);
    // Lets go of old answers.
    void begin(double now);
    void clear();

    // Of a person whose feet are at `feet`. A threat's position is where its feet are believed to be. A threat whose
    // place is uncertain looks from 3 places across its error, so half a guess counts half.
    Exposure at(const Vec3& feet, Stance stance, const std::vector<Threat>& threats);
    Exposure to(const Vec3& feet, Stance stance, const Threat& threat);
    // The share of a standing person a soldier's eyes can make out: chest and head, each in the middle and at both
    // sides. Sight rays only.
    float shown(const Vec3& viewer_feet, const Vec3& feet);
    // Where a shot from an eye can hit a person: of the points of the body that a bullet reaches, the one nearest to
    // the middle of all of those. `share` is how many of the points that are. False when nothing shows.
    bool visible_part(const Vec3& eye, const Vec3& feet, Stance stance, Vec3& out, float& share);
    // Eye to eye or muzzle to body, 1 ray, answered from memory when it was asked a moment ago.
    bool clear_line(const Vec3& from, const Vec3& to, Ray kind);
    std::size_t rays() const; // cast so far, not counting remembered ones

  private:
    using Key = std::tuple<int, int, int, int, int, int, int>;
    TraceSource& traces_;
    Body body_;
    ExposureSettings settings_;
    std::map<Key, std::pair<double, bool>> answers_;
    double now_ = 0;
    double cleaned_ = 0;
    std::size_t rays_ = 0;
};
} // namespace npci::spatial
