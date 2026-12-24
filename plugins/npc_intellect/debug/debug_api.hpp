// Service "debug": the 1 debug view and log of the plugin (S20 start). Every module shows its live data through
// it. It costs 1 test when it is off: ask on() first and build no text or shape when it says no.
#pragma once

#include <cstdint>
#include <string_view>

#include "../kernel/types.hpp"

namespace npci
{
class Debug
{
  public:
    // False: nothing is drawn, logged or counted for the view.
    virtual bool on() const = 0;
    // Whether the user's filter lets this squad and soldier through. kNoSquad and kNoHandle ask for "any".
    virtual bool shows(SquadId squad, Handle soldier) const = 0;
    // A line in the world. Colour is 0xRRGGBBAA. 0 seconds lasts until the next tick.
    virtual void line(const Vec3& from, const Vec3& to, std::uint32_t colour, double seconds = 0) = 0;
    // A small cross at a point, for a reserved spot, a believed position or a route end.
    virtual void marker(const Vec3& at, float size, std::uint32_t colour, double seconds = 0) = 0;
    // What a soldier or squad is doing under 1 topic ("role", "order", "morale", "plan"). The log gets a line
    // when the text of a topic changes, so calling this every tick is fine.
    virtual void text(Handle soldier, SquadId squad, std::string_view topic, std::string_view text) = 0;
    virtual void count(std::string_view counter, std::int64_t by = 1) = 0;
    // A counter that is a fault when it is not 0 (a soldier standing in the open, fire through a squadmate).
    // It is counted even while the view is off, and the first fault of each counter is always logged.
    virtual void fault(std::string_view counter, Handle soldier, std::string_view detail) = 0;
    // A module says at load which counters and measures it feeds. A check of debug.json on a name nobody
    // declared or fed is reported as not checked; it does not pass.
    virtual void declare(std::string_view name)
    {
        (void)name;
    }
    // 1 reading of something that varies: a reaction time, the seconds a soldier stood in the open, or 1 and 0
    // for a share (a shot from cover, a flank that worked). Kept as a distribution, never as a list of readings.
    virtual void measure(std::string_view name, double value)
    {
        (void)name;
        (void)value;
    }

  protected:
    ~Debug() = default;
};
} // namespace npci
