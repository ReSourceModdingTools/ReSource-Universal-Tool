#include "sound_ways.hpp"

#include <utility>

namespace npci
{
void SoundWays::configure(const WallSettings& settings)
{
    const std::lock_guard<std::mutex> guard(lock_);
    settings_ = settings;
    known_.clear();
    wanted_.clear();
}

void SoundWays::set_look(LookFn look)
{
    const std::lock_guard<std::mutex> guard(lock_);
    look_ = std::move(look);
}

void SoundWays::clear()
{
    const std::lock_guard<std::mutex> guard(lock_);
    known_.clear();
    wanted_.clear();
}

double SoundWays::look_at(const Pair& pair, const Vec3& source, const Vec3& ear, double now)
{
    const double straight = static_cast<double>(distance(source, ear));
    Way way;
    Known fresh{source, ear, 1, now};
    if (straight > 0 && look_ && look_(source, ear, way))
        fresh.factor = std::max(1.0, way.length / straight);
    known_[pair] = fresh;
    return fresh.factor;
}

std::optional<double> SoundWays::length(Handle listener, Handle owner, const Vec3& source, const Vec3& ear, double now,
                                        bool look)
{
    const std::lock_guard<std::mutex> guard(lock_);
    const double straight = static_cast<double>(distance(source, ear));
    if (!settings_.enabled)
        return straight;
    const Pair pair{listener, owner};
    const auto held = known_.find(pair);
    const bool recent = held != known_.end() && now - held->second.at < settings_.again;
    const bool same = recent && static_cast<double>(distance(held->second.source, source)) <= settings_.moved &&
                      static_cast<double>(distance(held->second.ear, ear)) <= settings_.moved;
    if (same)
        return straight * held->second.factor;
    if (look)
        return straight * look_at(pair, source, ear, now);
    wanted_[pair] = {source, ear};
    if (recent)
        return straight * held->second.factor;
    return std::nullopt;
}

void SoundWays::tick(double now)
{
    const std::lock_guard<std::mutex> guard(lock_);
    for (const auto& [pair, ends] : wanted_)
        look_at(pair, ends.first, ends.second, now);
    wanted_.clear();
    std::erase_if(known_, [&](const auto& entry) { return now - entry.second.at >= settings_.again; });
}
} // namespace npci
