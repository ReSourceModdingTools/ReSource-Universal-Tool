#pragma once
#include "formats/rb_triggers_catalog.hpp"

namespace rsr::map::rb_triggers
{
// Bit meanings per class from profile spawnflag_meanings; the first matching rule
// that names the bit wins. Script-shaped classes leave listed bits blank.
inline Name spawn_meaning(Name c, unsigned bit)
{
    const auto &p = trigger_profile();
    for (const auto &rule : p.spawn_rules)
    {
        if (!p.match(rule.when, c))
            continue;
        const auto found = rule.bits.find(bit);
        if (found == rule.bits.end())
            continue;
        if (draft_only(c) && std::find(rule.blank_for_script_geometry.begin(), rule.blank_for_script_geometry.end(),
                                       bit) != rule.blank_for_script_geometry.end())
            return {};
        return found->second;
    }
    return {};
}
}
