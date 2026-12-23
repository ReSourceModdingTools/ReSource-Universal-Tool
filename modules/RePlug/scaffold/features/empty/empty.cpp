// Runs when the plugin loads and unloads.
#include "plugin.hpp"

// Return false to stop the whole plugin from loading. Say why with plugin::warn first.
bool empty_load()
{
    plugin::log("Hello from %s", "@NAME@");
    return true;
}

// Undo here whatever empty_load did.
void empty_unload()
{
}
