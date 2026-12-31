// What a module of the plugin is, and what the core offers it.
// A module never installs a detour itself. The core owns the detours on the functions several modules care about
// and hands their events out in the order of hooks.json; a detour only 1 module needs is asked for with
// Host::subscribe. Every detour of the plugin goes into 1 transaction.
#pragma once

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#include "../kernel/kernel.hpp"
#include "../kernel/registry.hpp"
#include "../member/watchdog_core.hpp"
#include "bindings.hpp"
#include "game_image.hpp"

namespace npci
{
// A wish for a better plan for 1 NPC. A planner module may take it; when none does, the sender falls back to
// what the engine offers.
struct PlanRequest
{
    Request kind = Request::none;
    void* npc = nullptr;
    const Snapshot* snapshot = nullptr;
    const char* reason = "";
};

class Host
{
  public:
    virtual const Build& build() const = 0;
    virtual const Image& image() const = 0;
    virtual std::filesystem::path game_folder() const = 0;
    // Text of 1 of the plugin's data files. `changed` is false when it is the text handed out the last time.
    virtual bool data(const std::string& file, std::string& text, bool& changed) = 0;
    // Game time in seconds.
    virtual double time() const = 0;
    // The entity of a handle, null when it is gone.
    virtual void* entity(std::uint32_t handle) const = 0;
    // The NPC of a handle: null when it is gone or is no NPC.
    // Use this, not entity(), before reading NPC fields of a handle that came from outside (script, an event).
    virtual void* npc(std::uint32_t handle) const = 0;
    // True once a module said that this NPC is not the plugin's (Module::leaves_alone). For a module's own detours,
    // which the game also calls for him; from any thread, without the plugin's lock.
    virtual bool leaves_alone(void* npc) const = 0;
    // Every NPC on the game's own list, also those that never make a decision, a Tick for one.
    virtual std::vector<std::uint32_t> npcs() const = 0;
    // What the core reads of an NPC at a decision, read now. False when decision events are off.
    virtual bool snapshot(void* npc, Snapshot& out) const = 0;
    // Module callbacks already run under the plugin's lock. Code that enters from elsewhere on the frame thread
    // (a script native) holds this for as long as it touches the registry or a module.
    virtual std::unique_lock<std::recursive_mutex> guard() const = 0;

    // During Module::load only. The module's own detour on a site no other module detours and hooks.json lists
    // for it. `original` receives the function to call past the detour; the detours are written to and removed
    // through it after this call, so it must live until the module is unloaded. False, with the reason logged, when the
    // site is unknown, already taken or does not hold the expected bytes.
    virtual bool subscribe(const char* site, void* replacement, void** original) = 0;
    // The address of a site that is only called or compared. Null, with the reason logged, when it cannot be trusted.
    virtual void* callable(const char* site) = 0;

    // Whether time() and entity() work in this game build.
    virtual bool entities() const = 0;
    // Whether decision events can be delivered in this game build.
    virtual bool decisions() const = 0;
    // True when a module took the request.
    virtual bool request(const PlanRequest& request) = 0;
    // Drops the running schedule the way the engine does, so the NPC chooses again in this decision.
    // False when the engine would not interrupt the NPC now.
    virtual bool drop_schedule(void* npc) = 0;
    // The record of a schedule after the NPC's own translation. Null when the id is not a loaded schedule.
    virtual void* schedule_record(void* npc, int id) = 0;

    // Clock, event bus, work queue and random streams, see kernel/kernel.hpp.
    virtual Kernel& kernel() = 0;
    // Everything script can read, write and call, see kernel/registry.hpp. A module registers its properties,
    // queries, commands and event kinds in `load` under its own name; they are dropped when it stands down.
    virtual Registry& registry() = 0;
    // A value of 1 of the plugin's data files by JSON pointer ("/morale/break_curve/0"), with the changes script
    // made. False when the file or the place does not exist.
    virtual bool setting(const std::string& file, std::string_view pointer, Value& out) = 0;
    // Changes a value of a data file for this session. The file on disk is not touched. Every module's
    // `configure` runs again and `data` hands out the changed text. A none value takes the change back.
    virtual bool set_setting(const std::string& file, std::string_view pointer, const Value& value,
                             std::string& error) = 0;
    // Every data file with every value in it: a table file name to a table pointer to value.
    virtual Value settings() = 0;
    // Whether Module::tick is called in this game build.
    virtual bool ticks() const = 0;
    // During Module::load only: offers an object to the other modules under a name. The object is the abstract
    // class of the module's own <module>/<module>_api.hpp and lives as long as the plugin.
    virtual void provide(std::string_view service, void* object) = 0;
    // Null when no running module offers it. Ask when the service is needed, not once at load: the module that
    // offers it may load later or have stood down.
    virtual void* service(std::string_view service) const = 0;

  protected:
    ~Host() = default;
};

class Module
{
  public:
    virtual ~Module() = default;
    // False: the module stands down and has logged why. The other modules go on.
    virtual bool load(Host& host) = 0;
    virtual void unload()
    {
    }
    // At plugin start, whenever the game reloads its AI settings (level start, aisettings_reparse) and, in the middle of
    // a level, after a script changed a setting. What the module knows about the soldiers has to stand it.
    virtual void configure(Host&)
    {
    }
    // The game reloaded its AI settings: everything known about the old level goes.
    virtual void level_start(Host&)
    {
    }
    // True: this NPC is not the plugin's. Asked once for each NPC before anything else of him, and 1 module is enough:
    // then no module gets a decision or a schedule of his, and nothing of him is told.
    virtual bool leaves_alone(void* /*npc*/)
    {
        return false;
    }
    // An NPC that is left alone gathered his conditions. For a module that only watches: it changes nothing of him.
    virtual void seen(Host&, void* /*npc*/, const Snapshot&)
    {
    }
    // After the game gathered the NPC's conditions, before it keeps or replaces the schedule.
    virtual void decision(Host&, void* /*npc*/, const Snapshot&)
    {
    }
    virtual void removed(void* /*npc*/)
    {
    }
    // What happened in the game since the last call goes onto the bus here. Called at the start of each server tick,
    // again when the commands of the players have run, which is after tick and before the NPCs think, and again when
    // everything in the game has moved, right before after_tick. So what a player did, a hit above all, is known in the
    // tick in which he did it: a shot that is traced lands with his commands, one that flies lands while things move.
    virtual void intake(Host&, double /*now*/)
    {
    }
    // Once per server tick on the frame thread, before the NPCs think. Game objects may be read and written here.
    virtual void tick(Host&, double /*now*/)
    {
    }
    // The same tick, after the NPCs thought and everything moved, before the players are sent what changed.
    virtual void after_tick(Host&, double /*now*/)
    {
    }
    // Every event of the kernel's bus, on the frame thread.
    virtual void event(Host&, const Event&)
    {
    }
    virtual bool answer(Host&, const PlanRequest&)
    {
        return false;
    }
    // True: veto_selector is asked for every selector entry while this NPC chooses a schedule.
    virtual bool selecting(void* /*npc*/)
    {
        return false;
    }
    // True: the entry is skipped as if it had nothing to offer.
    virtual bool veto_selector(void* /*npc*/, const char* /*selector*/)
    {
        return false;
    }
    // The game chose `record` (schedule `id`) through `selector` ("" when no selector did). Returns the record to use.
    virtual void* selected(Host&, void* /*npc*/, void* record, int /*id*/, const char* /*selector*/)
    {
        return record;
    }
};

// The service a module offers, as its own abstract class. Null when it is not there.
template <class Api> Api* service_of(const Host& host, std::string_view name)
{
    return static_cast<Api*>(host.service(name));
}

// The core's own registry entries: the engine fields the bindings give access to, as properties `npc.<field>`,
// and the queries and commands of the core. Called by the core once the bindings are known.
void register_core_entries(Host& host);

// Each module has 1 instance for the life of the plugin. A new module adds its line here and in the table of
// core/hook_table.cpp; which of them run is decided by hooks.json.
Module* debug_module();
Module* team_module();
Module* squad_module();
Module* world_module();
Module* comms_module();
Module* script_bridge_module();
Module* planner_module();
Module* actuation_module();
Module* knowledge_module();
Module* senses_module();
Module* member_module();
Module* patrol_module();
Module* remains_module();
Module* fairness_module();
Module* drops_module();
Module* ordnance_module();
Module* outfit_module();
Module* medic_module();
Module* repertoire_module();
Module* idle_module();
Module* duty_module();
Module* stealth_module();
Module* security_module();
Module* ropes_module();
Module* debugger_module();
Module* clip_names_module();
Module* jolt_module();
Module* part_pushes_module();
Module* hit_part_module();
Module* ragdoll_log_module();
} // namespace npci
