// The server's table of precached models. Its size is not raised: the entry behind the last one is the pointer to the table's names,
// and entities send their model as a signed number of 13 bits (DT_BaseEntity.m_nModelIndex), so 4,095 is the highest number that
// arrives. This tells after each level load how full the table is, before the game stops with "String table modelprecache is full".
#include "fixes.hpp"
#include "foundation/plugin_output.hpp"

#include <utility>

namespace
{
struct Entry
{
    std::int32_t flags, unused;
    const void *model;
};
const Entry *entries = nullptr;
std::uint32_t size = 0;

using Activate = bool(); // SV_ActivateServer: the level is loaded
Activate *original = nullptr;

std::pair<std::uint32_t, std::uint32_t> fill() // used entries, highest number
{
    std::uint32_t used = 0, highest = 0;
    for (std::uint32_t i = 0; i < size; ++i)
        if (entries[i].model || entries[i].flags)
            ++used, highest = i;
    return {used, highest};
}

bool activate()
{
    const bool result = original();
    const auto [used, highest] = fill();
    const bool tight = used >= size - size / 10;
    plugin_output::line("precached_models", {{"used", used}, {"of", size}, {"highest", highest}, {"free", size - used}},
                        tight ? "the table is nearly full; the game stops when a model finds no room" : "");
    return result;
}

fixes::Result watch(const fixes::Game &game)
{
    auto *get = game.find("a model of the server by number", "85 D2 74 ?? 48 63 D2 48 8D 05 ?? ?? ?? ?? 48 C1 E2 04 48 03 D0 48 8B 42 08 48 85 C0 75 03 33 C0 C3 83 02 08 C3");
    auto *clear = game.find("the start of a level", "48 8D 8F D8 65 DA 02 33 D2 41 B8 ?? ?? ?? ?? E8");
    auto *function = game.find("SV_ActivateServer", "48 8B C4 56 48 81 EC ?? ?? ?? ?? 48 89 ?? ?? 48 8D"); // the SDK's pattern, engine/server/sv_main.h
    entries = reinterpret_cast<const Entry *>(fixes::target(get + 10));
    size = fixes::read<std::uint32_t>(clear + 11) / static_cast<std::uint32_t>(sizeof(Entry));
    plugin_output::value("precached_models", [] {
        const auto [used, highest] = fill();
        return std::to_string(used) + " of " + std::to_string(size) + ", highest number " + std::to_string(highest);
    });
    original = reinterpret_cast<Activate *>(function);
    fixes::attach(reinterpret_cast<void **>(&original), reinterpret_cast<void *>(activate));
    plugin_output::hook_set("SV_ActivateServer", function);
    return {fixes::Outcome::watching, "room for " + std::to_string(size)};
}

void remove()
{
    fixes::detach(reinterpret_cast<void **>(&original), reinterpret_cast<void *>(activate));
}
}

const fixes::Fix fixes::modelTable{"model_table", watch, remove};
