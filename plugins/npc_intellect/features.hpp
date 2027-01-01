#pragma once
#include "../../foundation/plugin_host.hpp"

bool npc_intellect_load();
void npc_intellect_unload();

constexpr char kName[] = "NPC Intellect";

// Loaded in this order and unloaded in reverse. A feature whose load returns false stops the whole plugin.
constexpr plugin::Feature kFeatures[] = {
    {"NPC behavior", npc_intellect_load, npc_intellect_unload},
};
