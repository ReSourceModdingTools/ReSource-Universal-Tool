#pragma once
#include "plugin.hpp"

bool sdk_load();
void sdk_unload();
bool filter_load();
void filter_unload();

constexpr char kName[] = "ResourceConsoleFilter";

// Loaded in this order and unloaded in reverse. A feature whose load returns false stops the whole plugin.
constexpr plugin::Feature kFeatures[] = {
    {"sdk", &sdk_load, &sdk_unload},
    {"filter", &filter_load, &filter_unload},
};
