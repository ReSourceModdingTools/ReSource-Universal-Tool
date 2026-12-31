// Module `part_pushes`: a push on 1 part of a body moves that part.
// A ragdoll is made of many physics objects. When it starts with a push, an explosion for one, the game gives the part
// that was hit the push and every other part its share. Titanfall 2 keeps the physics body with each push. This game
// keeps the owner instead and looks up his main object when it hands the pushes out, so all of them end on the hip,
// and none anywhere as long as the ragdoll is not finished and he has no main object. Here a push on any other
// object than the main one goes to its own body, as in Titanfall 2. A push on a main object is left to the game.
// The game has all of this 2 times, for the client and for the server.
#include "../core/module.hpp"
#include "../plugin.hpp"
#include "part_pushes_core.hpp"

#include <string>

namespace npci
{
namespace
{
using PushFn = void (*)(void* object, const Vec3* force);
using PushAtFn = void (*)(void* object, const Vec3* force, const Vec3* point);
using FlushFn = void (*)();
using BodyFn = void (*)(void* body);
using ApplyAtFn = void (*)(void* body, float, float, float, float, float, float);

struct Side
{
    PushFn push = nullptr;
    PushAtFn push_at = nullptr;
    FlushFn flush = nullptr;
    BodyFn destroy = nullptr;
    BodyFn wake = nullptr;
    std::uint32_t list = 0, stride = 0, stepping = 0, main_object = 0;
    PartPushes waiting;
};

class PartPushesModule final : public Module
{
  public:
    bool load(Host& host) override
    {
        const Build& build = host.build();
        std::string missing;
        const auto need = [&](bool found, const char* name) {
            if (!found && missing.empty())
                missing = name;
        };
        const auto place = [&](const char* name, std::uint32_t size, std::uint32_t& out) {
            const Field* const field = build.field(name);
            need(field && field->size == size, name);
            if (field)
                out = field->at;
        };
        place("physics_object.body", 8, at_.body);
        place("physics_object.owner", 8, at_.owner);
        place("physics_body.force", 12, at_.force);
        place("physics_body.awake", 4, at_.awake);
        place("entity_entry.entity", 8, at_.entry_entity);
        place("entity_entry.serial", 4, at_.entry_serial);
        place("client_entity.main_object", 8, client_.main_object);
        place("entity.main_object", 8, server_.main_object);
        place("client_entity.handle", 4, at_.client_handle);
        place("entity.handle", 4, at_.server_handle);
        const auto global = [&](const char* name, std::uint32_t& out) { need(build.global(name, out), name); };
        global("client_entity_list", client_.list);
        global("entity_list", server_.list);
        global("client_physics_stepping", client_.stepping);
        global("server_physics_stepping", server_.stepping);
        global("physics_steps_per_second", at_.rate);
        need(build.size("client_entity_entry", client_.stride), "client_entity_entry");
        need(build.size("entity_entry", server_.stride), "entity_entry");
        need(build.value("handle.index_bits", at_.index_bits) && at_.index_bits > 0 && at_.index_bits < 32,
             "handle.index_bits");
        if (!missing.empty())
        {
            plugin::warn("part pushes: off, this game build lacks %s", missing.c_str());
            return false;
        }
        base_ = host.image().base;
        apply_at_ = reinterpret_cast<ApplyAtFn>(host.callable("body_push_at"));
        client_.wake = reinterpret_cast<BodyFn>(host.callable("client_body_wake"));
        server_.wake = reinterpret_cast<BodyFn>(host.callable("server_body_wake"));
        self_ = this;
        // Without its removal a push could reach a body that is gone.
        const bool good =
            apply_at_ && client_.wake && server_.wake &&
            host.subscribe("client_body_destroy", reinterpret_cast<void*>(&on_destroy<&PartPushesModule::client_>),
                           reinterpret_cast<void**>(&client_.destroy)) &&
            host.subscribe("client_pushes_flush", reinterpret_cast<void*>(&on_flush<&PartPushesModule::client_>),
                           reinterpret_cast<void**>(&client_.flush)) &&
            host.subscribe("client_push", reinterpret_cast<void*>(&on_push<&PartPushesModule::client_>),
                           reinterpret_cast<void**>(&client_.push)) &&
            host.subscribe("client_push_at", reinterpret_cast<void*>(&on_push_at<&PartPushesModule::client_>),
                           reinterpret_cast<void**>(&client_.push_at)) &&
            host.subscribe("server_body_destroy", reinterpret_cast<void*>(&on_destroy<&PartPushesModule::server_>),
                           reinterpret_cast<void**>(&server_.destroy)) &&
            host.subscribe("server_pushes_flush", reinterpret_cast<void*>(&on_flush<&PartPushesModule::server_>),
                           reinterpret_cast<void**>(&server_.flush)) &&
            host.subscribe("server_push", reinterpret_cast<void*>(&on_push<&PartPushesModule::server_>),
                           reinterpret_cast<void**>(&server_.push)) &&
            host.subscribe("server_push_at", reinterpret_cast<void*>(&on_push_at<&PartPushesModule::server_>),
                           reinterpret_cast<void**>(&server_.push_at));
        if (!good)
            plugin::warn("part pushes: off, the pushes of the physics cannot be followed");
        return good;
    }

  private:
    using SideOf = Side PartPushesModule::*;

    struct Places
    {
        std::uint32_t body = 0, owner = 0, force = 0, awake = 0, entry_entity = 0, entry_serial = 0, client_handle = 0,
                      server_handle = 0, rate = 0;
        std::int64_t index_bits = 0;
    };

    template <SideOf kSide> static void on_push(void* object, const Vec3* force)
    {
        Side& side = self_->*kSide;
        if (self_->is_main(side, object))
            side.push(object, force);
        else
            self_->push(side, object, *force, nullptr);
    }

    template <SideOf kSide> static void on_push_at(void* object, const Vec3* force, const Vec3* point)
    {
        Side& side = self_->*kSide;
        if (self_->is_main(side, object))
            side.push_at(object, force, point);
        else
            self_->push(side, object, *force, point);
    }

    // The game calls this between 2 steps, when no other thread works on the bodies.
    template <SideOf kSide> static void on_flush()
    {
        Side& side = self_->*kSide;
        side.flush();
        for (const PartPush& push : side.waiting.take())
            self_->apply(side, push);
    }

    template <SideOf kSide> static void on_destroy(void* body)
    {
        Side& side = self_->*kSide;
        side.waiting.forget(body);
        side.destroy(body);
    }

    // Whether the game, which looks for the main object of the owner, would find this object.
    bool is_main(const Side& side, const void* object) const
    {
        const void* const owner = read<const void*>(object, at_.owner);
        if (!owner)
            return false;
        const std::uint32_t handle = read<std::uint32_t>(owner, &side == &client_ ? at_.client_handle : at_.server_handle);
        const std::uint32_t index = handle & ((1u << at_.index_bits) - 1);
        const void* const entry =
            reinterpret_cast<const void*>(base_ + side.list + static_cast<std::uintptr_t>(index) * side.stride);
        // An owner who is not on the list is no entity: what lies in him is not known.
        return read<const void*>(entry, at_.entry_entity) == owner &&
               read<std::uint32_t>(entry, at_.entry_serial) == handle >> at_.index_bits &&
               read<const void*>(owner, side.main_object) == object;
    }

    void push(Side& side, void* object, const Vec3& force, const Vec3* point)
    {
        void* const body = read<void*>(object, at_.body);
        if (!body)
            return;
        // The push is what the body gets in 1 step, the solver wants it for 1 second.
        const float rate = read<float>(reinterpret_cast<const void*>(base_), at_.rate);
        const PartPush out{body, {force.x * rate, force.y * rate, force.z * rate}, point != nullptr,
                           point ? *point : Vec3{}};
        if (read<unsigned char>(reinterpret_cast<const void*>(base_), side.stepping))
            side.waiting.add(out);
        else
            apply(side, out);
    }

    void apply(const Side& side, const PartPush& push) const
    {
        side.wake(push.body);
        if (push.at_point)
        {
            apply_at_(push.body, push.force.x, push.force.y, push.force.z, push.point.x, push.point.y, push.point.z);
            return;
        }
        const Vec3 now = read<Vec3>(push.body, at_.force);
        write(push.body, at_.force, Vec3{now.x + push.force.x, now.y + push.force.y, now.z + push.force.z});
        write(push.body, at_.awake, 1.0f);
    }

    static inline PartPushesModule* self_ = nullptr;
    std::uintptr_t base_ = 0;
    ApplyAtFn apply_at_ = nullptr;
    Side client_, server_;
    Places at_;
};
} // namespace

Module* part_pushes_module()
{
    static PartPushesModule module;
    return &module;
}
} // namespace npci
