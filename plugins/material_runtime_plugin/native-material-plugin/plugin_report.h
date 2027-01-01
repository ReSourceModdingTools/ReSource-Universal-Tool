#pragma once
#include "foundation/plugin_output.hpp"
#include <string>

namespace resource::materials
{
inline void Say(bool warning, const std::string &text)
{
    plugin_output::say(warning ? plugin_output::Level::warn : plugin_output::Level::log, text);
}
} // namespace resource::materials
