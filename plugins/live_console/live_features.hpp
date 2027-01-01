#pragma once
#include "../console_filter/plugin.hpp"

bool sdk_load();
void sdk_unload();
bool console_load();
void console_unload();

constexpr char kName[] = "ResourceLiveConsole";

constexpr plugin::Feature kFeatures[] = {
    {"sdk", &sdk_load, &sdk_unload},
    {"console", &console_load, &console_unload},
};
