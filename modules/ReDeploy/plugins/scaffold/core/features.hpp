// The name of the plugin and its features, each in its own file. plugin_host.cpp loads and unloads them.
#pragma once

#include "plugin_host.hpp"

@DECLARATIONS@
inline constexpr char kName[] = "@NAME@";

// Loaded in this order and unloaded in reverse. A feature whose load returns false stops the whole plugin.
inline constexpr plugin::Feature kFeatures[] = {
@ROWS@};
