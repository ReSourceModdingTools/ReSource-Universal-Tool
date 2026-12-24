#pragma once
// How far off a noise sounds: through the walls between, or around them through the open, whichever is louder.
// Walls are looked at on the frame thread. What a job of the engine asks for is looked up before the next tick.
#include "perception_core.hpp"
#include "senses_board.hpp"

#include <functional>
#include <map>
#include <mutex>
#include <optional>

namespace npci
{
class SoundWays
{
  public:
    using Way = SensesBoard::SoundWay;
    // False: nobody can say, the straight line counts.
    using LookFn = std::function<bool(const Vec3& source, const Vec3& ear, Way& out)>;

    void configure(const WallSettings& settings);
    void set_look(LookFn look);
    void clear();

    // Units the noise seems to come from. Empty: not looked at yet, which only happens without `look`.
    std::optional<double> length(Handle listener, Handle owner, const Vec3& source, const Vec3& ear, double now,
                                 bool look);
    // Looks at what was asked for, and forgets what is old.
    void tick(double now);

  private:
    struct Known
    {
        Vec3 source, ear;
        double factor = 1; // of the straight line
        double at = 0;
    };
    using Pair = std::pair<Handle, Handle>;

    double look_at(const Pair& pair, const Vec3& source, const Vec3& ear, double now);

    mutable std::mutex lock_;
    WallSettings settings_;
    LookFn look_;
    std::map<Pair, Known> known_;
    std::map<Pair, std::pair<Vec3, Vec3>> wanted_;
};
} // namespace npci
