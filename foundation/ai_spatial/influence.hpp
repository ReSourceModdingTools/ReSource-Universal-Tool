// Values that lie on the ground, fade with time and spread to the neighbours: threat, fire lanes, losses, traffic.
// Which layers there are is decided by the data. Engine-free.
#pragma once

#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "sources.hpp"

namespace npci::spatial
{
struct LayerSettings
{
    float half_life = 0; // seconds until half is left, 0: stays
    float spread = 0;    // share that reaches the neighbours per second
    float forget = 0;    // smaller values are dropped
};

class InfluenceMap
{
  public:
    void configure(std::map<std::string, LayerSettings> layers);
    std::vector<std::string> layers() const;
    // False when there is no such layer. A side is a team, or 0 for everybody.
    bool add(const std::string& layer, int side, PolyKey polygon, float amount);
    bool set(const std::string& layer, int side, PolyKey polygon, float amount);
    // As `add`, but only up to an amount: a thing that is still there does not pile up.
    bool raise(const std::string& layer, int side, PolyKey polygon, float amount);
    // Spreads an amount over the polygons around a point, less with the distance.
    bool add_around(const NavSource& nav, const std::string& layer, int side, const Vec3& centre, float radius,
                    float amount);
    float value(const std::string& layer, int side, PolyKey polygon) const;
    // What 1 side holds in a layer, for many reads in a row; null when nothing. Good until the next change.
    const std::unordered_map<PolyKey, float>* amounts(const std::string& layer, int side) const;
    std::vector<int> sides(const std::string& layer) const;
    // Every held amount of a layer: side, polygon, amount.
    struct Cell
    {
        int side = 0;
        PolyKey polygon = kNoPolygon;
        float amount = 0;
    };
    std::vector<Cell> held(const std::string& layer) const;
    // Polygons that hold anything in a layer, all sides together.
    std::size_t cells(const std::string& layer) const;
    // Fades and spreads for the time since the last call.
    void update(const NavSource& nav, double now);
    // Own against enemy: above 0 where `side` is stronger. The front line is where it crosses 0.
    float balance(const std::string& layer, int side, int enemy, PolyKey polygon) const;
    std::vector<PolyKey> front(const NavSource& nav, const std::string& layer, int side, int enemy) const;
    void clear();
    bool clear(const std::string& layer);
    bool clear(const std::string& layer, int side);

  private:
    using Cells = std::unordered_map<PolyKey, float>;
    std::map<std::string, LayerSettings> settings_;
    std::map<std::pair<std::string, int>, Cells> cells_;
    double updated_ = -1;
};
} // namespace npci::spatial
