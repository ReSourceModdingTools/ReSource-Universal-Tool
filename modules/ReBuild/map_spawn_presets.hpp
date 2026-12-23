// Jump Tower preset data from foundation/profiles/rebuild/spawn-markers.json "jump_tower"
// (reproduced from the installed SDK by tests/check_spawn_presets.py).
#pragma once
#include "formats/map_spawn_markers.hpp"
namespace rsr::map::spawn_presets
{
using Rows = spawn_markers::Rows;
inline const spawn_markers::Tower &tower()
{
    return spawn_markers::profile().tower;
}
inline const Vec3 &low = tower().low;
inline const Vec3 &high = tower().high;
inline const Vec3 &base_offset = tower().base_offset;
inline const Vec3 &balloon_offset = tower().balloon_offset;
inline const Vec3 &end_offset = tower().end_offset;
inline const std::vector<Vec3> &rest = tower().rest;
inline const Rows &start = tower().start;
inline const Rows &base = tower().base;
inline const Rows &trigger = tower().trigger;
inline const Rows &end = tower().end;
inline const Rows &balloon = tower().balloon;
} // namespace rsr::map::spawn_presets
