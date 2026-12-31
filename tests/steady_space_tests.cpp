#include "foundation/steady_space.hpp"
#include "foundation/core.hpp"
#include <string>

namespace rsr
{
void test_steady_space()
{
    const auto check = [](bool ok, const char *why) {
        if (!ok)
            throw Error("Steady space selftest: " + std::string(why));
    };
    SteadySpace space;
    check(space.take(30, false) == 30, "a strip takes its room");
    check(space.take(0, true) == 30, "a strip that ends during a press keeps its room");
    check(space.take(0, true) == 30, "also in the frame of the release");
    check(space.take(0, false) == 0, "and gives it back after the click");
    check(space.take(30, true) == 0, "a strip that starts during a press waits");
    check(space.take(30, false) == 30, "until the click is over");
}
}
