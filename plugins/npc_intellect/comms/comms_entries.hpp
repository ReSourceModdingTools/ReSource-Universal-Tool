// What the comms module offers scripts: its values, what can be asked of it, what it can be told and its events.
// Engine-free, so the tests reach every entry.
#pragma once

#include <functional>
#include <string>

#include "../kernel/kernel.hpp"
#include "../kernel/registry.hpp"
#include "bus_core.hpp"
#include "comms_api.hpp"

namespace npci
{
struct CommsEntries
{
    Bus* bus = nullptr;
    BusWorld* world = nullptr;
    CommsApi* api = nullptr;
    Kernel* kernel = nullptr;
    std::function<std::string()> catalog_file;         // the name of the file in use, empty without 1
    std::function<bool(std::string& error)> reload;    // reads the catalog again
};

// False with the first refused entry in `error`. What `parts` points to must outlive the registry's entries.
bool register_comms(Registry& registry, const CommsEntries& parts, std::string& error);
} // namespace npci
