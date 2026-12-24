// Module `clip_names`: the game finds the clips of a model by name even when its list is out of order, see
// clip_lookup.hpp. It runs for every model of the game and needs no other module.
#include "../core/module.hpp"
#include "../plugin.hpp"
#include "clip_lookup.hpp"

#include <atomic>

namespace npci
{
namespace
{
using FindClipFn = int (*)(const ClipList* list, const char* name);

FindClipFn g_find = nullptr;
std::atomic<std::uint64_t> g_found{0}; // models load on several threads

int find_clip(const ClipList* list, const char* name)
{
    const int number = g_find(list, name);
    if (number >= 0 || !list || !name)
        return number;
    const int found = find_clip_number(*list, name);
    if (found >= 0)
        g_found.fetch_add(1, std::memory_order_relaxed);
    return found;
}

class ClipNames final : public Module
{
  public:
    bool load(Host& host) override
    {
        // It has to run before the first model loads, so it waits for nothing.
        return host.subscribe("find_clip_name", reinterpret_cast<void*>(&find_clip),
                              reinterpret_cast<void**>(&g_find));
    }

    void level_start(Host&) override
    {
        const std::uint64_t found = g_found.load(std::memory_order_relaxed);
        if (found != told_)
            plugin::log("clip_names: %llu clips found by name that the game's own search missed, their models list "
                        "them out of order",
                        static_cast<unsigned long long>(found));
        told_ = found;
    }

  private:
    std::uint64_t told_ = 0;
};
} // namespace

Module* clip_names_module()
{
    static ClipNames module;
    return &module;
}
} // namespace npci
