// Tells of every weapon that falls out of somebody's hands, whoever held it and whatever made him let go: a script, his
// death, or a player who takes another one in its place. The engine calls the script function CodeCallback_WeaponDropped
// there, which does the work in Titanfall 2 and is empty in this game.
#include <string>

#include "../core/module.hpp"
#include "../plugin.hpp"
#include "../script_bridge/script_bridge_api.hpp"

namespace npci
{
namespace
{
constexpr const char* kDropped = "weapon.dropped"; // the event, and the row of script-bridge.json that gets it

class DropsModule final : public Module
{
  public:
    bool load(Host& host) override
    {
        const Field* const handle = host.build().field("entity.handle");
        const Field* const origin = host.build().field("entity.origin");
        const Field* const owner = host.build().field("weapon.owner");
        if (!host.entities() || !host.ticks() || !handle || handle->size != sizeof(Handle) || !origin || !owner ||
            owner->size != sizeof(Handle))
        {
            plugin::warn("drops: this game build does not say which weapon was dropped");
            return false;
        }
        handle_ = handle->at;
        origin_ = origin->at;
        owner_ = owner->at;
        host_ = &host;
        self = this;
        if (!host.subscribe("weapon_drop", reinterpret_cast<void*>(&on_drop), reinterpret_cast<void**>(&drop_)))
        {
            self = nullptr;
            return false;
        }
        host.registry().describe_event(
            "drops", {kDropped, "A weapon lies where its owner let go of it. source: the owner, subject: the weapon.", {}});
        return true;
    }

    void unload() override { self = nullptr; }

    // Handed out in the next tick, when the function that dropped it is through and scripts can be called.
    void event(Host& host, const Event& said) override
    {
        if (said.kind != kDropped || !host.entity(said.subject))
            return;
        auto* const script = service_of<ScriptBridge>(host, "script_bridge");
        if (!script || !script->ready())
            return;
        ScriptValue result;
        std::string used;
        if ((!script->can_run(kDropped) || script->run(kDropped, said, &result, &used) != ScriptStatus::done) && !told_)
        {
            told_ = true;
            plugin::log("drops: the loaded scripts cannot run %s", kDropped);
        }
    }

    void level_start(Host&) override { told_ = false; }

  private:
    using Drop = void (*)(void* weapon, const Vec3* place, const Vec3* speed);

    static void on_drop(void* weapon, const Vec3* place, const Vec3* speed)
    {
        // the weapon no longer knows him once it is dropped
        const Handle owner = self ? read<Handle>(weapon, self->owner_) : Handle{};
        drop_(weapon, place, speed);
        if (!self || !plugin::active())
            return;
        const auto lock = self->host_->guard();
        Event dropped;
        dropped.kind = kDropped;
        dropped.time = self->host_->time();
        dropped.source = owner;
        dropped.subject = read<Handle>(weapon, self->handle_);
        dropped.at(read<Vec3>(weapon, self->origin_));
        self->host_->kernel().publish(std::move(dropped));
    }

    static inline DropsModule* self = nullptr;
    static inline Drop drop_ = nullptr;
    Host* host_ = nullptr;
    std::uint32_t handle_ = 0, origin_ = 0, owner_ = 0;
    bool told_ = false;
};
} // namespace

Module* drops_module()
{
    static DropsModule module;
    return &module;
}
} // namespace npci
