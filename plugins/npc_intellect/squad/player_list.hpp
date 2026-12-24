// The players of the running game, for the glue of the modules squad and team.
#pragma once

#include <cstdint>
#include <vector>

#include "../core/module.hpp"

namespace npci
{
class PlayerList
{
  public:
    // False when the bindings lack a part of the list. Then it stays empty.
    bool load(const Build& build)
    {
        const auto field = [&](const char* name, std::uint32_t size, std::uint32_t& out) {
            const Field* const known = build.field(name);
            if (!known || known->size != size)
                return false;
            out = known->at;
            return true;
        };
        ready_ = build.global("globals_pointer", globals_) && field("globals.max_clients", 4, max_clients_) &&
                 build.global("entity_list", list_) && build.size("entity_entry", stride_) &&
                 field("entity_entry.entity", 8, entity_) && field("player.connected", 4, connected_) &&
                 build.value("player.disconnected", disconnected_);
        return ready_;
    }

    // Everybody who is connected, dead or alive.
    std::vector<const void*> all(const Image& image) const
    {
        std::vector<const void*> out;
        const void* const shared =
            ready_ ? read<const void*>(reinterpret_cast<const void*>(image.base + globals_), 0) : nullptr;
        const std::int32_t slots = shared ? read<std::int32_t>(shared, max_clients_) : 0;
        // Players sit in the first slots after the world.
        for (std::int32_t slot = 1; slot <= slots; ++slot)
        {
            const std::uintptr_t entry = image.base + list_ + static_cast<std::uintptr_t>(slot) * stride_;
            const void* const player = read<const void*>(reinterpret_cast<const void*>(entry), entity_);
            if (player && read<std::int32_t>(player, connected_) != disconnected_)
                out.push_back(player);
        }
        return out;
    }

  private:
    bool ready_ = false;
    std::uint32_t globals_ = 0, max_clients_ = 0, list_ = 0, stride_ = 0, entity_ = 0, connected_ = 0;
    std::int64_t disconnected_ = 0;
};
} // namespace npci
