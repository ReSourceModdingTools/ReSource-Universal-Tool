#include "influence.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <set>

#include "navigation.hpp"

namespace npci::spatial
{
void InfluenceMap::configure(std::map<std::string, LayerSettings> layers)
{
    settings_ = std::move(layers);
    for (auto it = cells_.begin(); it != cells_.end();)
        it = settings_.count(it->first.first) ? std::next(it) : cells_.erase(it);
}

std::vector<std::string> InfluenceMap::layers() const
{
    std::vector<std::string> result;
    for (const auto& [name, settings] : settings_)
        result.push_back(name);
    return result;
}

bool InfluenceMap::add(const std::string& layer, int side, PolyKey polygon, float amount)
{
    if (!settings_.count(layer))
        return false;
    cells_[{layer, side}][polygon] += amount;
    return true;
}

bool InfluenceMap::set(const std::string& layer, int side, PolyKey polygon, float amount)
{
    if (!settings_.count(layer))
        return false;
    cells_[{layer, side}][polygon] = amount;
    return true;
}

bool InfluenceMap::raise(const std::string& layer, int side, PolyKey polygon, float amount)
{
    if (!settings_.count(layer))
        return false;
    float& held = cells_[{layer, side}][polygon];
    held = std::max(held, amount);
    return true;
}

const std::unordered_map<PolyKey, float>* InfluenceMap::amounts(const std::string& layer, int side) const
{
    const auto held = cells_.find({layer, side});
    return held == cells_.end() || held->second.empty() ? nullptr : &held->second;
}

std::vector<int> InfluenceMap::sides(const std::string& layer) const
{
    std::vector<int> result;
    for (const auto& [name, held] : cells_)
        if (name.first == layer && !held.empty())
            result.push_back(name.second);
    return result;
}

bool InfluenceMap::add_around(const NavSource& nav, const std::string& layer, int side, const Vec3& centre,
                              float radius, float amount)
{
    if (!settings_.count(layer))
        return false;
    std::vector<PolyKey> keys;
    nav.around(centre, radius, keys);
    for (const PolyKey key : keys)
        if (const NavPolygon* const polygon = nav.polygon(key))
        {
            const float away = distance(closest_on_polygon(centre, *polygon), centre);
            if (away < radius)
                add(layer, side, key, amount * (1 - away / radius));
        }
    return true;
}

float InfluenceMap::value(const std::string& layer, int side, PolyKey polygon) const
{
    const auto held = cells_.find({layer, side});
    if (held == cells_.end())
        return 0;
    const auto found = held->second.find(polygon);
    return found == held->second.end() ? 0.0f : found->second;
}

std::vector<InfluenceMap::Cell> InfluenceMap::held(const std::string& layer) const
{
    std::vector<Cell> result;
    for (const auto& [name, amounts] : cells_)
        if (name.first == layer)
            for (const auto& [polygon, amount] : amounts)
                result.push_back({name.second, polygon, amount});
    std::sort(result.begin(), result.end(), [](const Cell& a, const Cell& b) {
        return a.side != b.side ? a.side < b.side : a.polygon < b.polygon;
    });
    return result;
}

std::size_t InfluenceMap::cells(const std::string& layer) const
{
    std::size_t count = 0;
    for (const auto& [name, held] : cells_)
        if (name.first == layer)
            count += held.size();
    return count;
}

void InfluenceMap::update(const NavSource& nav, double now)
{
    const double passed = updated_ < 0 || now < updated_ ? 0 : now - updated_;
    updated_ = now;
    if (passed <= 0)
        return;
    for (auto& [name, held] : cells_)
    {
        const LayerSettings& settings = settings_[name.first];
        const float keep = settings.half_life > 0
                               ? static_cast<float>(std::pow(0.5, passed / settings.half_life))
                               : 1.0f;
        const float leave =
            settings.spread > 0
                ? static_cast<float>(1 - std::pow(1.0 - std::min(settings.spread, 0.99f), passed))
                : 0.0f;
        Cells next;
        for (const auto& [key, amount] : held)
        {
            const NavPolygon* const polygon = nav.polygon(key);
            const float left = amount * keep;
            if (!polygon || std::abs(left) <= settings.forget)
                continue;
            float border = 0;
            for (const NavEdge& edge : polygon->edges)
                if (edge.to != kNoPolygon && edge.traverse == kWalk)
                    border += distance_2d(edge.a, edge.b);
            const float going = border > 0 ? left * leave : 0.0f;
            next[key] += left - going;
            if (going == 0)
                continue;
            for (const NavEdge& edge : polygon->edges)
                if (edge.to != kNoPolygon && edge.traverse == kWalk)
                    next[edge.to] += going * distance_2d(edge.a, edge.b) / border;
        }
        held = std::move(next);
    }
}

float InfluenceMap::balance(const std::string& layer, int side, int enemy, PolyKey polygon) const
{
    return value(layer, side, polygon) - value(layer, enemy, polygon);
}

std::vector<PolyKey> InfluenceMap::front(const NavSource& nav, const std::string& layer, int side, int enemy) const
{
    std::set<PolyKey> result;
    const auto held = cells_.find({layer, side});
    if (held == cells_.end())
        return {};
    for (const auto& [key, amount] : held->second)
    {
        const NavPolygon* const polygon = nav.polygon(key);
        if (!polygon || balance(layer, side, enemy, key) <= 0)
            continue;
        for (const NavEdge& edge : polygon->edges)
            if (edge.to != kNoPolygon && balance(layer, side, enemy, edge.to) < 0)
                result.insert(key);
    }
    return {result.begin(), result.end()};
}

void InfluenceMap::clear()
{
    cells_.clear();
    updated_ = -1;
}

bool InfluenceMap::clear(const std::string& layer)
{
    for (auto it = cells_.begin(); it != cells_.end();)
        it = it->first.first == layer ? cells_.erase(it) : std::next(it);
    return settings_.count(layer) != 0;
}

bool InfluenceMap::clear(const std::string& layer, int side)
{
    cells_.erase({layer, side});
    return settings_.count(layer) != 0;
}
} // namespace npci::spatial
