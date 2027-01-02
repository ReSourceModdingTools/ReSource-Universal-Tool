// More script network variables than the engine has room for. The code is shared with the plugin that does it on R5 Valkyrie.
#include "fixes.hpp"
#include "plugins/network_slots/network_slots.hpp"

namespace
{
fixes::Result grow(const fixes::Game &game)
{
    const auto result = network_slots::start(game.executable());
    return {result.set ? fixes::Outcome::set : fixes::Outcome::notNeeded, result.detail};
}
}

const fixes::Fix fixes::networkSlots{"network_slots", grow, network_slots::stop};
