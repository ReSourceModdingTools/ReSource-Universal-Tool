// The core of the plugin: identifies the game build, loads the modules hooks.json enables, installs every detour
// in 1 transaction and hands the game's events to the modules in the order of that file.
#include "../plugin.hpp"
#include "../data/settings_store.hpp"
#include "../kernel/trace.hpp"
#include "module.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include <atomic>
#include <initializer_list>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <shared_mutex>
#include <string>
#include <vector>

namespace npci
{
namespace
{
constexpr char kBindingsFile[] = "bindings.json";
constexpr char kHooksFile[] = "hooks.json";
constexpr char kKernelFile[] = "kernel.json";

// Says what is wrong with a place of the game: no address in bindings.json, or other bytes than that file expects.
void report_site(const char* name);

// The sites the core detours itself, because their events go to several modules.
constexpr char kGather[] = "gather_conditions";
constexpr char kDestructor[] = "npc_destructor";
constexpr char kRegistrar[] = "selector_registrar";
constexpr char kGetNewSchedule[] = "get_new_schedule";
constexpr char kRunSelector[] = "run_schedule_selector";
constexpr char kThinkPass[] = "think_pass";
// Inside of think_pass: the game runs what the players did, then the NPCs think.
constexpr char kPlayerCommands[] = "player_commands";
// Its bytes hold the addresses of the engine's think time and think limit. Equal bytes prove both globals.
constexpr char kThinkBudget[] = "think_budget_read";

struct Factory
{
    const char* name;
    Module* (*create)();
};
constexpr Factory kFactories[] = {
    {"team", team_module},
    {"squad", squad_module},
    {"world", world_module},
    {"comms", comms_module},
    {"script_bridge", script_bridge_module},
    {"planner", planner_module},
    {"actuation", actuation_module},
    {"knowledge", knowledge_module},
    {"senses", senses_module},
    {"debug", debug_module},
    {"member", member_module},
    {"patrol", patrol_module},
    {"remains", remains_module},
    {"fairness", fairness_module},
    {"drops", drops_module},
    {"ordnance", ordnance_module},
    {"outfit", outfit_module},
    {"medic", medic_module},
    {"repertoire", repertoire_module},
    {"idle", idle_module},
    {"duty", duty_module},
    {"stealth", stealth_module},
    {"security", security_module},
    {"ropes", ropes_module},
    {"debugger", debugger_module},
    {"clip_names", clip_names_module},
    {"jolt", jolt_module},
    {"part_pushes", part_pushes_module},
    {"hit_part", hit_part_module},
    {"ragdoll_log", ragdoll_log_module},
};

struct Entry
{
    std::string name;
    std::vector<std::string> hooks;
    std::vector<std::string> needs;
    Module* module = nullptr;
    bool wants(std::string_view site) const
    {
        for (const std::string& hook : hooks)
            if (hook == site)
                return true;
        return false;
    }
};

struct Subscription
{
    std::string owner;
    std::string site;
    void** original = nullptr;
    void* replacement = nullptr;
};

// What the core itself reads of the game, resolved from the bindings once.
struct Fields
{
    Field handle, state, conditions, schedule, task_status, flags, enemy, last_attack, navigator, pathfinder, origin,
        selector_name, nav_type, nav_path, goal_type, fail_reason, schedule_id, schedule_loaded, curtime, entry_name,
        list_entity, list_serial, ai_items, ai_count;
    std::uint32_t globals_pointer = 0, entity_list = 0, ai_list = 0, schedule_table = 0, entity_stride = 0, schedule_stride = 0;
    std::int64_t schedule_count = 0, index_bits = 0, invalid_handle = 0, guard_flags = 0, translate_slot = 0;
    std::vector<std::int64_t> traverse;
};

using GatherFn = void (*)(void*);
// The destructor and the registrar are passed through with every register argument and their result, so the
// detours are right whether or not the game gives them more than is known here.
using DestructorFn = std::uintptr_t (*)(void*, std::uintptr_t, std::uintptr_t, std::uintptr_t);
using RegistrarFn = std::uintptr_t (*)(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t);
using GetNewScheduleFn = void* (*)(void*);
using RunSelectorFn = int (*)(void*, void*);
using InterruptableFn = bool (*)(void*);
using TranslateFn = int (*)(void*, int);
using ThinkPassFn = std::uintptr_t (*)(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t);
using PlayerCommandsFn = void (*)(bool, float);

Image g_image;
BuildTable g_table;
const Build* g_build = nullptr;
Fields g_fields;
std::filesystem::path g_game_folder;
std::filesystem::path g_data_folder;
std::map<std::string, std::string> g_data_seen;

std::vector<Entry> g_entries; // loaded modules, in the order of hooks.json
const Entry* g_loading = nullptr;
std::vector<Subscription> g_subscriptions;
std::vector<Detour> g_installed;

// Calls a module and names it as the one at work, so what it does can be put down to it.
template <class Call> auto at_work(const Entry& entry, Call&& call)
{
    const Acting who(entry.name);
    return call(*entry.module);
}

bool g_fields_ok = false;
bool g_decisions = false;
bool g_can_drop = false;
bool g_can_prefer = false;
InterruptableFn g_interruptable = nullptr;
GatherFn g_gather = nullptr;
DestructorFn g_destructor = nullptr;
RegistrarFn g_registrar = nullptr;
GetNewScheduleFn g_get_new_schedule = nullptr;
RunSelectorFn g_run_selector = nullptr;
ThinkPassFn g_think_pass = nullptr;
PlayerCommandsFn g_player_commands = nullptr;
double g_pass_now = 0; // game time of the running think pass
Kernel g_kernel;
Registry g_registry;
bool g_ticks = false; // the server tick is hooked
SettingsStore g_settings;
std::set<void*> g_npcs; // every NPC that made a decision and was not destroyed since
std::map<void*, bool> g_left_alone; // whether a module said that he is not the plugin's
std::shared_mutex g_left_alone_lock; // the game's sensing jobs ask too; held for the map alone, never around a module
std::map<std::string, void*, std::less<>> g_services;
std::vector<std::pair<std::string, std::string>> g_offered; // module, service
const double* g_think_limit = nullptr;
const double* g_think_seconds = nullptr;
double g_think_used = -1;

std::atomic<bool> g_running{false};
// The server frame is the only expected caller. The lock covers the case that a build runs NPC code elsewhere.
std::recursive_mutex g_lock;
thread_local void* t_selecting = nullptr;

const unsigned char* at_rva(std::uint64_t rva)
{
    return reinterpret_cast<const unsigned char*>(g_image.base + rva);
}

std::optional<bool> left_alone_before(void* npc)
{
    const std::shared_lock<std::shared_mutex> lock(g_left_alone_lock);
    const auto known = g_left_alone.find(npc);
    return known != g_left_alone.end() ? std::optional<bool>(known->second) : std::nullopt;
}

void ask_all_again()
{
    const std::unique_lock<std::shared_mutex> lock(g_left_alone_lock);
    g_left_alone.clear();
}

class Core final : public Host
{
  public:
    const Build& build() const override
    {
        return *g_build;
    }
    const Image& image() const override
    {
        return g_image;
    }
    std::filesystem::path game_folder() const override
    {
        return g_game_folder;
    }

    bool leaves_alone(void* npc) const override
    {
        return left_alone_before(npc).value_or(false);
    }

    bool data(const std::string& file, std::string& text, bool& changed) override
    {
        if (!read_file(g_data_folder / file, text))
        {
            plugin::warn("%s cannot be read in %s", file.c_str(), g_data_folder.string().c_str());
            return false;
        }
        // With the changes script made in this session.
        text = g_settings.apply(file, text);
        const auto seen = g_data_seen.find(file);
        changed = seen == g_data_seen.end() || seen->second != text;
        g_data_seen[file] = text;
        return true;
    }

    double time() const override
    {
        if (!g_fields_ok)
            return 0;
        const void* const globals = read<const void*>(at_rva(g_fields.globals_pointer), 0);
        return globals ? read<float>(globals, g_fields.curtime.at) : 0;
    }

    void* entity(std::uint32_t handle) const override
    {
        if (!g_fields_ok || handle == static_cast<std::uint32_t>(g_fields.invalid_handle))
            return nullptr;
        const std::uint64_t index = handle & ((1u << g_fields.index_bits) - 1);
        const std::uint64_t offset = g_fields.entity_list + index * g_fields.entity_stride;
        if (offset + g_fields.entity_stride > g_image.size)
            return nullptr;
        const unsigned char* const entry = at_rva(offset);
        if (read<std::uint32_t>(entry, g_fields.list_serial.at) != handle >> g_fields.index_bits)
            return nullptr;
        return read<void*>(entry, g_fields.list_entity.at);
    }

    bool subscribe(const char* site_name, void* replacement, void** original) override
    {
        const Entry* const owner = g_loading;
        if (!owner || !original || !replacement)
            return false;
        const auto refuse = [&](const char* why) {
            plugin::warn("%s: no detour on %s, %s", owner->name.c_str(), site_name, why);
            return false;
        };
        if (!owner->wants(site_name))
            return refuse("hooks.json does not list it for this module");
        for (const char* shared : {kGather, kDestructor, kRegistrar, kGetNewSchedule, kRunSelector, kThinkPass, kPlayerCommands})
            if (std::string_view(shared) == site_name)
                return refuse("the core owns it");
        for (const Subscription& taken : g_subscriptions)
            if (taken.site == site_name)
                return refuse("another module already has it");
        void* const address = callable(site_name);
        if (!address)
            return false;
        *original = address;
        g_subscriptions.push_back(Subscription{owner->name, site_name, original, replacement});
        return true;
    }

    void* callable(const char* site_name) override
    {
        const Site* const site = g_build->site(site_name);
        if (!site)
        {
            plugin::warn("bindings: this game build has no site %s", site_name);
            return nullptr;
        }
        const SiteState state = site_state(g_image, *site);
        if (state == SiteState::mismatch || (state == SiteState::hooked && !site->may_be_hooked))
        {
            report_site(site_name);
            return nullptr;
        }
        return const_cast<unsigned char*>(at_rva(site->rva));
    }

    bool entities() const override
    {
        return g_fields_ok;
    }

    bool decisions() const override
    {
        return g_decisions;
    }

    bool request(const PlanRequest& wish) override
    {
        for (const Entry& entry : g_entries)
            if (entry.module->answer(*this, wish))
                return true;
        return false;
    }

    bool drop_schedule(void* npc) override
    {
        if (!g_can_drop || !npc)
            return false;
        if ((read<std::uint32_t>(npc, g_fields.flags.at) & static_cast<std::uint32_t>(g_fields.guard_flags)) != 0 ||
            !g_interruptable(npc))
            return false;
        for (const FieldWrite& step : g_build->drop_schedule)
        {
            std::uint64_t value = step.value;
            if (step.copy)
            {
                value = 0;
                std::memcpy(&value, static_cast<const unsigned char*>(npc) + step.from, step.size);
            }
            std::memcpy(static_cast<unsigned char*>(npc) + step.at, &value, step.size);
        }
        return true;
    }

    void* schedule_record(void* npc, int id) override
    {
        if (!g_can_prefer || !npc || id < 0 || id >= g_fields.schedule_count)
            return nullptr;
        void* const* const vtable = read<void* const*>(npc, 0);
        const auto translate = reinterpret_cast<TranslateFn>(vtable[g_fields.translate_slot / sizeof(void*)]);
        const int translated = translate(npc, id);
        if (translated < 0 || translated >= g_fields.schedule_count)
            return nullptr;
        const std::uint64_t offset =
            g_fields.schedule_table + static_cast<std::uint64_t>(translated) * g_fields.schedule_stride;
        if (offset + g_fields.schedule_stride > g_image.size)
            return nullptr;
        const unsigned char* const record = at_rva(offset);
        if (read<std::int32_t>(record, g_fields.schedule_id.at) != translated ||
            read<std::uint8_t>(record, g_fields.schedule_loaded.at) == 0)
            return nullptr;
        return const_cast<unsigned char*>(record);
    }

    Kernel& kernel() override
    {
        return g_kernel;
    }

    Registry& registry() override
    {
        return g_registry;
    }

    void* npc(std::uint32_t handle) const override
    {
        void* const found = entity(handle);
        if (!found || g_npcs.count(found))
            return found;
        bool listed = false;
        each_listed([&](void* one) { listed = listed || one == found; });
        return listed ? found : nullptr;
    }

    std::vector<std::uint32_t> npcs() const override
    {
        std::vector<std::uint32_t> all;
        each_listed([&](void* one) { all.push_back(read<std::uint32_t>(one, g_fields.handle.at)); });
        return all;
    }

    // The game's list of its NPCs. One is on it from his spawn until he is destroyed.
    template <class Take> void each_listed(const Take& take) const
    {
        if (!g_fields_ok)
            return;
        const unsigned char* const list = at_rva(g_fields.ai_list);
        const auto* const items = read<const unsigned char*>(list, g_fields.ai_items.at);
        const int count = items ? read<std::int32_t>(list, g_fields.ai_count.at) : 0;
        for (int i = 0; i < count; ++i)
            if (void* const one = read<void*>(items, static_cast<std::size_t>(i) * sizeof(void*)))
                take(one);
    }

    bool snapshot(void* npc, Snapshot& out) const override;

    std::unique_lock<std::recursive_mutex> guard() const override
    {
        return std::unique_lock<std::recursive_mutex>(g_lock);
    }

    bool setting(const std::string& file, std::string_view pointer, Value& out) override
    {
        std::string text_in;
        return read_file(g_data_folder / file, text_in) &&
               SettingsStore::get(g_settings.apply(file, text_in), pointer, out);
    }

    bool set_setting(const std::string& file, std::string_view pointer, const Value& value,
                     std::string& error) override;

    Value settings() override
    {
        Value out = Value::object();
        std::error_code ignored;
        for (const auto& item : std::filesystem::directory_iterator(g_data_folder, ignored))
        {
            std::string text_in;
            if (item.path().extension() != ".json" || !read_file(item.path(), text_in))
                continue;
            const std::string name = item.path().filename().string();
            out.set(name, SettingsStore::leaves(g_settings.apply(name, text_in)));
        }
        return out;
    }

    bool ticks() const override
    {
        return g_ticks;
    }

    void provide(std::string_view name, void* object) override
    {
        if (!g_loading || !object)
        {
            plugin::warn("service %.*s: a service is offered during load and is never null",
                         static_cast<int>(name.size()), name.data());
            return;
        }
        if (g_services.count(name))
        {
            plugin::warn("service %.*s is offered 2 times, module %s is ignored", static_cast<int>(name.size()),
                         name.data(), g_loading->name.c_str());
            return;
        }
        g_services.emplace(std::string(name), object);
        g_offered.emplace_back(g_loading->name, std::string(name));
    }

    void* service(std::string_view name) const override
    {
        const auto found = g_services.find(name);
        return found == g_services.end() ? nullptr : found->second;
    }
};
Core g_core;

void fill(void* npc, Snapshot& now)
{
    const Fields& f = g_fields;
    now.key = reinterpret_cast<std::uint64_t>(npc);
    now.handle = read<std::uint32_t>(npc, f.handle.at);
    now.time = g_core.time();
    now.state = read<std::int32_t>(npc, f.state.at);
    std::memcpy(now.conditions, static_cast<const unsigned char*>(npc) + f.conditions.at, sizeof(now.conditions));
    const void* const schedule = read<const void*>(npc, f.schedule.at);
    now.schedule = schedule ? read<std::int32_t>(schedule, f.schedule_id.at) : -1;
    now.task_status = read<std::int32_t>(npc, f.task_status.at);
    now.flags = read<std::uint32_t>(npc, f.flags.at);
    now.has_enemy = read<std::uint32_t>(npc, f.enemy.at) != static_cast<std::uint32_t>(f.invalid_handle);
    now.last_attack = read<float>(npc, f.last_attack.at);
    std::memcpy(now.origin, static_cast<const unsigned char*>(npc) + f.origin.at, sizeof(now.origin));
    if (const void* const navigator = read<const void*>(npc, f.navigator.at))
    {
        const std::int32_t nav_type = read<std::int32_t>(navigator, f.nav_type.at);
        for (const std::int64_t traverse : f.traverse)
            now.traversing = now.traversing || traverse == nav_type;
        if (const void* const path = read<const void*>(navigator, f.nav_path.at))
            now.has_goal = read<std::int32_t>(path, f.goal_type.at) != 0;
    }
    if (const void* const pathfinder = read<const void*>(npc, f.pathfinder.at))
        now.path_fail = read<std::uint32_t>(pathfinder, f.fail_reason.at);
}

void read_settings_again();

int g_depth = 0;              // how many of the plugin's entry points are on the stack; guarded by g_lock
bool g_reload_wanted = false; // a setting changed while modules were running

// Held by every entry point of the plugin for as long as it runs modules. A setting that script changes from
// inside a module callback is applied when the outermost entry point is done, so no module is configured again
// while 1 of its own callbacks is still on the stack. With a server tick that is the end of the next tick, so a script
// that changes many settings at once has the files read only once.
struct Dispatch
{
    explicit Dispatch(bool applies = !g_ticks) : applies_(applies)
    {
        g_lock.lock();
        ++g_depth;
    }
    ~Dispatch()
    {
        if (g_depth == 1 && applies_ && g_reload_wanted)
        {
            g_reload_wanted = false;
            read_settings_again();
        }
        --g_depth;
        g_lock.unlock();
    }
    Dispatch(const Dispatch&) = delete;
    Dispatch& operator=(const Dispatch&) = delete;

  private:
    bool applies_;
};

bool Core::snapshot(void* npc, Snapshot& out) const
{
    if (!g_decisions || !npc)
        return false;
    fill(npc, out);
    return true;
}

void load_kernel_settings()
{
    std::string text_in;
    bool changed = false;
    KernelSettings settings;
    Problems problems;
    if (!g_core.data(kKernelFile, text_in, changed))
        plugin::log("%s is missing, the kernel runs on its defaults", kKernelFile);
    else if (changed)
        read_kernel_settings(text_in, settings, problems);
    else
        return;
    for (const std::string& problem : problems)
        plugin::warn("%s", problem.c_str());
    g_kernel.configure(settings);
}

double clock_seconds()
{
    static const LARGE_INTEGER frequency = [] {
        LARGE_INTEGER value;
        QueryPerformanceFrequency(&value);
        return value;
    }();
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart) / static_cast<double>(frequency.QuadPart);
}

void take_in()
{
    for (const Entry& entry : g_entries)
        at_work(entry, [](Module& module) { module.intake(g_core, g_pass_now); });
}

// The game clock stands at the time of each player's command while they run, so the time of the pass is used.
void hook_player_commands(bool simulating, float time)
{
    g_player_commands(simulating, time);
    if (!g_running.load(std::memory_order_acquire))
        return;
    const Dispatch lock;
    take_in();
}

// The 1 tick entry. Before the NPCs think: events, the modules' tick, queued work inside the budget.
// After: the modules' results. The 4 register arguments are passed through as they came.
std::uintptr_t hook_think_pass(std::uintptr_t a, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d)
{
    if (!g_running.load(std::memory_order_acquire))
        return g_think_pass(a, b, c, d);
    double now = 0;
    {
        const Dispatch lock;
        now = g_pass_now = g_core.time();
        g_kernel.begin_tick(now, g_think_limit ? *g_think_limit : -1, g_think_used);
        take_in();
        g_kernel.deliver(now);
        for (const Entry& entry : g_entries)
            at_work(entry, [&](Module& module) { module.tick(g_core, now); });
        g_kernel.work();
        if (const std::string fault = g_kernel.take_fault(); !fault.empty())
            plugin::warn("Background work failed: %s", fault.c_str());
    }
    const std::uintptr_t result = g_think_pass(a, b, c, d);
    {
        const Dispatch lock(true);
        // A bolt moves, and hits, in the pass itself. What it hit shows that in this tick too, not in the next.
        take_in();
        // What the NPCs took in this tick decides what is left over in the next.
        g_think_used = g_think_seconds ? *g_think_seconds : -1;
        for (const Entry& entry : g_entries)
            at_work(entry, [&](Module& module) { module.after_tick(g_core, now); });
    }
    return result;
}

bool Core::set_setting(const std::string& file, std::string_view pointer, const Value& value, std::string& error)
{
    const Dispatch lock;
    std::string text_in;
    if (!read_file(g_data_folder / file, text_in))
    {
        error = "there is no data file " + file;
        return false;
    }
    if (!g_settings.set(file, text_in, pointer, value, error))
        return false;
    // Every module reads its files again when this entry point and those above it are done; data() hands the
    // changed text to the module that owns the file.
    g_reload_wanted = true;
    Event changed;
    changed.kind = "settings.changed";
    changed.set("file", std::string_view(file)).set("pointer", pointer);
    g_kernel.publish(std::move(changed));
    return true;
}

// What the soldiers know and do goes on: a changed setting is no new level.
void read_settings_again()
{
    ask_all_again();
    load_kernel_settings();
    for (const Entry& entry : g_entries)
        at_work(entry, [&](Module& module) { module.configure(g_core); });
}

void begin_level()
{
    ask_all_again();
    g_reload_wanted = false; // read below
    load_kernel_settings();
    for (const Entry& entry : g_entries)
    {
        at_work(entry, [&](Module& module) { module.configure(g_core); });
        at_work(entry, [&](Module& module) { module.level_start(g_core); });
    }
}

// What an NPC is does not change while he lives, so the modules are asked once.
bool left_alone(void* npc)
{
    if (const std::optional<bool> known = left_alone_before(npc))
        return *known;
    bool alone = false;
    for (const Entry& entry : g_entries)
        alone = alone || at_work(entry, [&](Module& module) { return module.leaves_alone(npc); });
    const std::unique_lock<std::shared_mutex> lock(g_left_alone_lock);
    g_left_alone.emplace(npc, alone);
    return alone;
}

void hook_gather(void* npc)
{
    g_gather(npc);
    if (!g_running.load(std::memory_order_acquire) || !npc)
        return;
    const Dispatch lock;
    Snapshot now;
    if (left_alone(npc))
    {
        fill(npc, now);
        for (const Entry& entry : g_entries)
            at_work(entry, [&](Module& module) { module.seen(g_core, npc, now); });
        return;
    }
    fill(npc, now);
    g_npcs.insert(npc);
    for (const Entry& entry : g_entries)
        at_work(entry, [&](Module& module) { module.decision(g_core, npc, now); });
    // 1 per decision of every NPC: built only while somebody listens.
    if (g_kernel.wanted("npc.decision"))
    {
        Event event;
        event.kind = "npc.decision";
        event.source = now.handle;
        event.at(Vec3{now.origin[0], now.origin[1], now.origin[2]});
        event.set("state", now.state).set("schedule", now.schedule).set("task_status", now.task_status);
        if (now.schedule >= 0 && static_cast<std::size_t>(now.schedule) < g_build->schedules.size())
            event.set("schedule", std::string_view(g_build->schedules[static_cast<std::size_t>(now.schedule)]));
        g_kernel.publish(std::move(event));
    }
}

std::uintptr_t hook_destructor(void* npc, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d)
{
    if (g_running.load(std::memory_order_acquire))
    {
        const Dispatch lock;
        {
            const std::unique_lock<std::shared_mutex> known(g_left_alone_lock);
            g_left_alone.erase(npc);
        }
        for (const Entry& entry : g_entries)
            at_work(entry, [&](Module& module) { module.removed(npc); });
        if (g_npcs.erase(npc) && g_fields_ok)
        {
            Event event;
            event.kind = "npc.removed";
            event.source = read<std::uint32_t>(npc, g_fields.handle.at);
            g_kernel.publish(std::move(event));
        }
        // The random streams of an NPC are kept under its handle.
        if (g_fields_ok && npc)
            g_kernel.forget(read<std::uint32_t>(npc, g_fields.handle.at));
    }
    return g_destructor(npc, b, c, d);
}

std::uintptr_t hook_registrar(std::uintptr_t a, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d)
{
    const std::uintptr_t result = g_registrar(a, b, c, d);
    if (g_running.load(std::memory_order_acquire))
    {
        const Dispatch lock;
        begin_level();
    }
    return result;
}

void* hook_get_new_schedule(void* npc)
{
    if (!g_running.load(std::memory_order_acquire) || !npc)
        return g_get_new_schedule(npc);
    bool ask = false, alone = false;
    {
        const Dispatch lock;
        alone = left_alone(npc);
    }
    if (alone)
        return g_get_new_schedule(npc);
    {
        const Dispatch lock;
        for (const Entry& entry : g_entries)
            ask = at_work(entry, [&](Module& module) { return module.selecting(npc); }) || ask;
    }
    void* const outer = t_selecting;
    t_selecting = ask ? npc : nullptr;
    void* record = g_get_new_schedule(npc);
    t_selecting = outer;

    const Dispatch lock;
    // The game clears this name as soon as it starts the schedule, so it is read here and nowhere else.
    const char* const selector = read<const char*>(npc, g_fields.selector_name.at);
    const int id = record ? read<std::int32_t>(record, g_fields.schedule_id.at) : -1;
    std::string changed_by;
    for (const Entry& entry : g_entries)
    {
        void* const before = record;
        record = at_work(entry, [&](Module& module) {
            return module.selected(g_core, npc, record, id, selector ? selector : "");
        });
        if (record != before)
            changed_by += (changed_by.empty() ? "" : " ") + entry.name;
    }
    if (g_kernel.tracing())
    {
        const auto name = [](int number) {
            return number >= 0 && static_cast<std::size_t>(number) < g_build->schedules.size()
                       ? g_build->schedules[static_cast<std::size_t>(number)]
                       : std::to_string(number);
        };
        Event row;
        row.kind = "trace.schedule";
        row.source = read<std::uint32_t>(npc, g_fields.handle.at);
        row.set("schedule", name(record ? read<std::int32_t>(record, g_fields.schedule_id.at) : -1));
        row.set("selector", std::string_view(selector ? selector : ""));
        if (!changed_by.empty())
            row.set("game_wanted", name(id)).set("changed_by", changed_by);
        g_kernel.trace(row);
    }
    if (g_kernel.wanted("npc.schedule"))
    {
        // What the NPC starts now, after every module had its say.
        const int chosen = record ? read<std::int32_t>(record, g_fields.schedule_id.at) : -1;
        Event event;
        event.kind = "npc.schedule";
        event.source = read<std::uint32_t>(npc, g_fields.handle.at);
        event.set("schedule", chosen).set("selector", std::string_view(selector ? selector : ""));
        if (chosen >= 0 && static_cast<std::size_t>(chosen) < g_build->schedules.size())
            event.set("schedule", std::string_view(g_build->schedules[static_cast<std::size_t>(chosen)]));
        g_kernel.publish(std::move(event));
    }
    return record;
}

int hook_run_selector(void* npc, void* entry_of_list)
{
    if (t_selecting && t_selecting == npc && entry_of_list && g_running.load(std::memory_order_acquire))
    {
        if (const char* const name = read<const char*>(entry_of_list, g_fields.entry_name.at))
        {
            const Dispatch lock;
            for (const Entry& entry : g_entries)
                if (at_work(entry, [&](Module& module) { return module.veto_selector(npc, name); }))
                {
                    if (g_kernel.tracing())
                    {
                        Event row;
                        row.kind = "trace.veto";
                        row.source = read<std::uint32_t>(npc, g_fields.handle.at);
                        g_kernel.trace(
                            row.set("topic", std::string_view(name)).set("module", std::string_view(entry.name)));
                    }
                    return 0; // what an entry with nothing to offer returns
                }
        }
    }
    return g_run_selector(npc, entry_of_list);
}

// False, with every missing name logged, when the bindings lack something the decision events need.
bool resolve_fields()
{
    bool good = true;
    const auto field = [&](const char* name, std::uint32_t size, Field& out) {
        const Field* const found = g_build->field(name);
        if (!found || found->size != size)
        {
            plugin::warn("bindings: field %s of %u bytes is missing", name, size);
            good = false;
            return;
        }
        out = *found;
    };
    const auto global = [&](const char* name, std::uint32_t& out) {
        if (!g_build->global(name, out))
        {
            plugin::warn("bindings: global %s is missing", name);
            good = false;
        }
    };
    const auto size = [&](const char* name, std::uint32_t& out) {
        if (!g_build->size(name, out) || out == 0)
        {
            plugin::warn("bindings: size of %s is missing", name);
            good = false;
        }
    };
    const auto value = [&](const char* name, std::int64_t& out) {
        if (!g_build->value(name, out))
        {
            plugin::warn("bindings: value %s is missing", name);
            good = false;
        }
    };
    Fields& f = g_fields;
    field("entity.handle", 4, f.handle);
    field("npc.state", 4, f.state);
    field("npc.conditions", sizeof(Snapshot::conditions), f.conditions);
    field("npc.schedule", 8, f.schedule);
    field("npc.task_status", 4, f.task_status);
    field("npc.flags", 4, f.flags);
    field("npc.enemy", 4, f.enemy);
    field("npc.last_attack", 4, f.last_attack);
    field("npc.navigator", 8, f.navigator);
    field("npc.pathfinder", 8, f.pathfinder);
    field("entity.origin", 12, f.origin);
    field("npc.selector_name", 8, f.selector_name);
    field("navigator.nav_type", 4, f.nav_type);
    field("navigator.path", 8, f.nav_path);
    field("path.goal_type", 4, f.goal_type);
    field("pathfinder.fail_reason", 4, f.fail_reason);
    field("schedule.id", 4, f.schedule_id);
    field("schedule.loaded", 1, f.schedule_loaded);
    field("globals.curtime", 4, f.curtime);
    field("selector_entry.name", 8, f.entry_name);
    field("entity_entry.entity", 8, f.list_entity);
    field("entity_entry.serial", 4, f.list_serial);
    global("globals_pointer", f.globals_pointer);
    global("entity_list", f.entity_list);
    global("ai_list", f.ai_list);
    field("ai_list.items", 8, f.ai_items);
    field("ai_list.count", 4, f.ai_count);
    global("schedule_table", f.schedule_table);
    size("entity_entry", f.entity_stride);
    size("schedule", f.schedule_stride);
    value("schedule.count", f.schedule_count);
    value("handle.index_bits", f.index_bits);
    value("handle.invalid", f.invalid_handle);
    value("flag.guard", f.guard_flags);
    value("vtable.translate_schedule", f.translate_slot);
    if (const std::vector<std::int64_t>* const traverse = g_build->list("nav_type.traverse"))
        f.traverse = *traverse;
    else
    {
        plugin::warn("bindings: value nav_type.traverse is missing");
        good = false;
    }
    if (good && (f.index_bits <= 0 || f.index_bits >= 32))
    {
        plugin::warn("bindings: handle.index_bits is not between 1 and 31");
        good = false;
    }
    return good;
}

// Whether the game was started with this argument, in any case of the letters.
bool started_with(const std::string& argument)
{
    int count = 0;
    LPWSTR* const given = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!given)
        return false;
    bool found = false;
    const std::wstring wanted(argument.begin(), argument.end());
    for (int i = 1; i < count && !found; ++i)
        found = CompareStringOrdinal(given[i], -1, wanted.c_str(), -1, TRUE) == CSTR_EQUAL;
    LocalFree(given);
    return found;
}

bool read_hooks(std::vector<Entry>& wanted)
{
    std::string text_in, error;
    bool changed = false;
    rapidjson::Document json;
    if (!g_core.data(kHooksFile, text_in, changed))
        return false;
    if (!parse_json(text_in, json, error))
    {
        plugin::warn("%s: %s", kHooksFile, error.c_str());
        return false;
    }
    Problems notes;
    report_unknown_keys(json, {"format", "modules"}, kHooksFile, notes);
    const Json* const modules = member(json, "modules");
    if (!modules || !modules->IsArray())
    {
        plugin::warn("%s: there is no \"modules\" list", kHooksFile);
        return false;
    }
    for (const Json& module : modules->GetArray())
    {
        Entry entry;
        bool enabled = true;
        report_unknown_keys(module, {"name", "enabled", "launch_argument", "hooks", "needs"}, kHooksFile, notes);
        if (!text(module, "name", entry.name))
        {
            plugin::warn("%s: a module has no \"name\"", kHooksFile);
            continue;
        }
        flag(module, "enabled", enabled);
        // A module with an argument is not loaded at all without it: no detours, no cost.
        std::string argument;
        if (text(module, "launch_argument", argument) && !argument.empty() && enabled)
        {
            enabled = started_with(argument);
            if (!enabled)
                continue;
            plugin::log("Module %s runs because the game was started with %s", entry.name.c_str(), argument.c_str());
        }
        entry.hooks = texts(module, "hooks");
        entry.needs = texts(module, "needs");
        for (const Factory& factory : kFactories)
            if (entry.name == factory.name)
                entry.module = factory.create();
        if (!entry.module)
            plugin::warn("%s: this plugin has no module %s", kHooksFile, entry.name.c_str());
        else if (!enabled)
            plugin::log("Module %s is switched off in %s", entry.name.c_str(), kHooksFile);
        else
            wanted.push_back(std::move(entry));
    }
    for (const std::string& note : notes)
        plugin::warn("%s", note.c_str());
    return true;
}

void report_site(const char* name)
{
    const Site* const site = g_build->site(name);
    if (!site)
        return plugin::hook_failed(name, nullptr, "bindings.json has no address for this game build");
    std::string why = plugin::difference(at_rva(site->rva), site->bytes);
    if (site_state(g_image, *site) == SiteState::hooked)
        why += ", which is a jump of something else that already hooks it";
    plugin::hook_failed(name, at_rva(site->rva), why);
}

bool any_wants(std::string_view site)
{
    for (const Entry& entry : g_entries)
        if (entry.wants(site))
            return true;
    return false;
}

template <class Function> void add_shared(const char* site, Function& original, Function replacement)
{
    if (!g_decisions || !any_wants(site))
        return;
    original = reinterpret_cast<Function>(g_core.callable(site));
    g_installed.push_back(Detour{reinterpret_cast<void**>(&original), reinterpret_cast<void*>(replacement), site});
}

void start()
{
    g_image = game_image();
    std::wstring exe(MAX_PATH, L'\0');
    for (;;)
    {
        const DWORD length = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
        if (length < exe.size())
        {
            exe.resize(length);
            break;
        }
        exe.resize(exe.size() * 2);
    }
    g_game_folder = std::filesystem::path(exe).parent_path();
    g_data_folder = g_game_folder / "platform" / "npc_intellect";

    std::string text_in;
    bool changed = false;
    Problems problems;
    if (!g_core.data(kBindingsFile, text_in, changed))
        return;
    const bool readable = read_builds(text_in, g_table, problems);
    for (const std::string& problem : problems)
        plugin::warn("%s: %s", kBindingsFile, problem.c_str());
    if (!readable)
        return;
    g_build = g_table.find(g_image.time_date_stamp, g_image.size);
    if (!g_build)
    {
        // Another game build, the dedicated server among them. Nothing is touched until it has its own bindings.
        plugin::log("Inactive: %s has no entry for this game (time stamp 0x%x, image size 0x%x)", kBindingsFile,
                    g_image.time_date_stamp, g_image.size);
        return;
    }
    plugin::log("Game build: %s", g_build->id.c_str());
    plugin::value("game_build", g_build->id);

    // Decision events need every shared site untouched and every field the core reads.
    g_fields_ok = resolve_fields();
    g_decisions = g_fields_ok;
    for (const char* site : {kGather, kDestructor, kRegistrar, kGetNewSchedule, kRunSelector})
    {
        const Site* const found = g_build->site(site);
        if (!found || !usable(g_image, *found))
        {
            report_site(site);
            g_decisions = false;
        }
    }
    if (!g_decisions)
        plugin::warn("Decision events are off. Modules that need them stand down");
    if (g_decisions)
    {
        const Site* const interruptable = g_build->site("is_interruptable");
        g_can_drop = interruptable && usable(g_image, *interruptable) && !g_build->drop_schedule.empty();
        if (g_can_drop)
            g_interruptable = reinterpret_cast<InterruptableFn>(const_cast<unsigned char*>(at_rva(interruptable->rva)));
        else
            plugin::warn("Schedules cannot be dropped: is_interruptable or drop_schedule is missing in the bindings");
        // The bytes of this function hold the vtable slot of the schedule translation. Equal bytes prove the slot.
        const Site* const by_id = g_build->site("set_schedule_by_id");
        g_can_prefer = by_id && site_state(g_image, *by_id) == SiteState::ok;
        if (!g_can_prefer)
            plugin::warn("A preferred schedule cannot be given: set_schedule_by_id does not hold the expected bytes");
    }

    // The tick entry and the engine's think budget, before the modules load so they can ask ticks().
    if (g_fields_ok)
    {
        const Site* const pass = g_build->site(kThinkPass);
        g_ticks = pass && usable(g_image, *pass);
        if (!g_ticks)
        {
            report_site(kThinkPass);
            plugin::warn("Modules get no tick");
        }
        const Site* const budget = g_build->site(kThinkBudget);
        std::uint32_t limit = 0, seconds = 0;
        if (budget && site_state(g_image, *budget) == SiteState::ok && g_build->global("think_limit", limit) &&
            g_build->global("think_seconds", seconds) && limit + sizeof(double) <= g_image.size &&
            seconds + sizeof(double) <= g_image.size)
        {
            g_think_limit = reinterpret_cast<const double*>(at_rva(limit));
            g_think_seconds = reinterpret_cast<const double*>(at_rva(seconds));
        }
        else
            plugin::warn("The engine's think budget cannot be read: queued work gets 1 step per layer and tick");
    }
    std::vector<Entry> wanted;
    if (!read_hooks(wanted))
        return;
    g_kernel.clock(&clock_seconds);
    load_kernel_settings();
    register_core_entries(g_core);
    g_kernel.listen([](const Event& event) {
        for (const Entry& entry : g_entries)
            at_work(entry, [&](Module& module) { module.event(g_core, event); });
    });
    for (Entry& entry : wanted)
    {
        // A module runs only when every module it needs runs. hooks.json lists a module after the ones it needs.
        const std::string* missing = nullptr;
        for (const std::string& need : entry.needs)
        {
            bool found = false;
            for (const Entry& loaded : g_entries)
                found = found || loaded.name == need;
            if (!found)
                missing = &need;
        }
        if (missing)
        {
            plugin::warn("Module %s stands down: it needs module %s, which is not running", entry.name.c_str(),
                         missing->c_str());
            continue;
        }
        const std::size_t before = g_subscriptions.size();
        g_loading = &entry;
        const bool loaded = at_work(entry, [](Module& module) { return module.load(g_core); });
        g_loading = nullptr;
        if (!loaded)
        {
            g_subscriptions.resize(before);
            for (auto offered = g_offered.begin(); offered != g_offered.end();)
            {
                if (offered->first == entry.name)
                {
                    g_services.erase(offered->second);
                    offered = g_offered.erase(offered);
                }
                else
                    ++offered;
            }
            g_registry.remove(entry.name);
            plugin::warn("Module %s stands down", entry.name.c_str());
            continue;
        }
        g_entries.push_back(entry);
    }
    if (g_entries.empty())
    {
        plugin::log("Inactive: no module is running");
        return;
    }

    add_shared(kGather, g_gather, &hook_gather);
    add_shared(kDestructor, g_destructor, &hook_destructor);
    add_shared(kRegistrar, g_registrar, &hook_registrar);
    add_shared(kGetNewSchedule, g_get_new_schedule, &hook_get_new_schedule);
    add_shared(kRunSelector, g_run_selector, &hook_run_selector);
    if (g_ticks)
    {
        g_think_pass = reinterpret_cast<ThinkPassFn>(g_core.callable(kThinkPass));
        g_installed.push_back(
            Detour{reinterpret_cast<void**>(&g_think_pass), reinterpret_cast<void*>(&hook_think_pass), kThinkPass});
        if (const Site* const commands = g_build->site(kPlayerCommands); commands && usable(g_image, *commands))
        {
            g_player_commands = reinterpret_cast<PlayerCommandsFn>(g_core.callable(kPlayerCommands));
            g_installed.push_back(Detour{reinterpret_cast<void**>(&g_player_commands),
                                         reinterpret_cast<void*>(&hook_player_commands),
                                         kPlayerCommands});
        }
        else
        {
            report_site(kPlayerCommands);
            plugin::warn("The NPCs learn 1 tick later what the players did");
        }
    }
    for (const Subscription& subscription : g_subscriptions)
        g_installed.push_back(Detour{subscription.original, subscription.replacement, subscription.site});
    if (!change_detours(g_installed, true))
    {
        plugin::warn("Inactive: the detours could not be installed. Nothing was changed");
        for (const Detour& detour : g_installed)
            plugin::hook_failed(detour.site, at_rva(g_build->site(detour.site)->rva), "the detours are set all at once or "
                                                                                     "not at all, and 1 was refused");
        g_installed.clear();
        for (auto entry = g_entries.rbegin(); entry != g_entries.rend(); ++entry)
            entry->module->unload();
        g_entries.clear();
        return;
    }

    for (const Detour& detour : g_installed)
        plugin::hook_set(detour.site, at_rva(g_build->site(detour.site)->rva));
    {
        const Dispatch lock;
        for (const Entry& entry : g_entries)
            at_work(entry, [&](Module& module) { module.configure(g_core); });
    }
    plugin::value("modules", [] {
        std::string names;
        for (const Entry& entry : g_entries)
            names += (names.empty() ? "" : ", ") + entry.name;
        return names;
    });
    plugin::value("npcs", [] {
        const auto lock = g_core.guard();
        return std::to_string(g_core.npcs().size());
    });
    g_running.store(true, std::memory_order_release);
    plugin::log("Running %zu modules with %zu detours", g_entries.size(), g_installed.size());
}
} // namespace
} // namespace npci

bool npc_intellect_load()
{
    // A game the plugin does not know is not an error: it stays loaded and does nothing.
    npci::start();
    return true;
}

void npc_intellect_unload()
{
    using namespace npci;
    g_running.store(false, std::memory_order_release);
    const Dispatch lock;
    if (!g_installed.empty() && !change_detours(g_installed, false))
    {
        // The game still jumps into this DLL, so it has to stay. The detours pass straight through from now on.
        plugin::keep_loaded();
        plugin::warn("The detours could not be removed. They stay until the game closes and do nothing");
    }
    else
        g_installed.clear();
    // First, so no worker still runs a module's work while the module goes, and nothing is handed back to it.
    g_kernel.stop();
    for (auto entry = g_entries.rbegin(); entry != g_entries.rend(); ++entry)
        entry->module->unload();
    g_entries.clear();
    g_subscriptions.clear();
    g_services.clear();
    g_offered.clear();
    g_npcs.clear();
    g_registry = Registry();
}
