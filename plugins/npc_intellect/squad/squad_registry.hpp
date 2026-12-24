// Everything the coordinator holds and can be told, under 1 name each, so scripts can read and change it.
// Engine-free: called by the glue and by the tests.
#pragma once

#include <functional>
#include <string>
#include <string_view>

#include "../kernel/registry.hpp"
#include "coordinator_core.hpp"

namespace npci
{
// `problems` receives what the registry refused, may be null. `core` has to live as long as the entries.
void register_squad(Registry& registry, Coordinator& core, Problems* problems = nullptr);

// The squad names of the map. `named` answers kNoSquad and `name_of` an empty text when there is none.
void register_squad_names(Registry& registry, Coordinator& core,
                          std::function<SquadId(std::string_view name, int team)> named,
                          std::function<std::string(SquadId squad)> name_of, Problems* problems = nullptr);

// `send`: a soldier sends out a machine the settings list, now. Null `at`: at his enemy. False with the reason.
void register_deploys(Registry& registry,
                      std::function<bool(Handle npc, std::string_view what, const Vec3* at, std::string& error)> send,
                      Problems* problems = nullptr);

// An order as script sees it, and back. The members are named like those of Order, in lower case.
Value order_value(const Order& order);
bool order_from(const Value& table, Order& out, std::string& error);
Value traits_value(const TraitRow& row);
// Changes the members of `row` the table names. Unknown names are an error.
bool traits_from(const Value& table, TraitRow& row, std::string& error);
} // namespace npci
