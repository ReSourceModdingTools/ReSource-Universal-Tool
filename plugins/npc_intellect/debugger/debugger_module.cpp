// Module `debugger`: records everything the NPCs decide, play and show, for finding out why something looks wrong. It
// runs only when the game was started with the argument hooks.json names. It reads the game and never changes it: its
// detours watch who sets a clip, and every tick it reads what the body plays on the game's side and on the player's.
// What it finds in that is worked out in debugger_core.
#include "../actuation/clips_core.hpp"
#include "../core/module.hpp"
#include "../kernel/trace.hpp"
#include "../plugin.hpp"
#include "debugger_core.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include <windows.h>

#include <detours.h>
#include <psapi.h>

namespace npci
{
namespace
{
constexpr char kSettingsFile[] = "debugger.json";

// What it returns is handed on as it is, whatever it means.
using SetNumberFn = std::uintptr_t (*)(void* object, int number);
using HeaderFn = void* (*)(void* entity);
using RecordFn = const void* (*)(const void* header, int number);
using LengthFn = float (*)(void* entity, const void* header, int number);
using MovementFn = bool (*)(const void* header, int number, float from, float to, const float* poses, Vec3* moved,
                            Vec3* turned);
using NameFn = const char* (*)(void* entity, int number);
using NodeFn = int (*)(const void* header, int number);
using WayFn = int (*)(const void* header, int from, int to, int* direction);

enum class Seen
{
    clip,
    layer,
    activity,
    shown
};

// What a detour saw on a thread that is not the game's main one. It waits here for the main one.
struct Raw
{
    Seen what = Seen::clip;
    Handle who = kNoHandle;
    int slot = 0, number = -1;
    std::string by, callers;
};

class DebuggerModule;
DebuggerModule* g_debugger = nullptr;

// Where the blends and layers of a body lie. Both sides of the game have them, at places of their own.
struct BlendPlaces
{
    std::uint32_t first = 0, count = 0, stride = 0;
    std::uint32_t active = 0, sequence = 0, start_cycle = 0, weight = 0, rate = 0, started = 0, fade_out = 0;
};
struct LayerPlaces
{
    std::uint32_t active = 0, sequence = 0, cycle = 0, rate = 0, weight = 0;
};

class DebuggerModule final : public Module
{
  public:
    bool load(Host& host) override
    {
        host_ = &host;
        main_thread_ = GetCurrentThreadId();
        if (!read_places(host.build()))
        {
            plugin::warn("debugger: this game build is not known well enough, nothing is recorded");
            return false;
        }
        header_ = reinterpret_cast<HeaderFn>(host.callable("model_header"));
        record_ = reinterpret_cast<RecordFn>(host.callable("clip_record"));
        length_ = reinterpret_cast<LengthFn>(host.callable("clip_length"));
        movement_ = reinterpret_cast<MovementFn>(host.callable("clip_movement"));
        name_ = reinterpret_cast<NameFn>(host.callable("sequence_name"));
        entry_node_ = reinterpret_cast<NodeFn>(host.callable("clip_entry_node"));
        exit_node_ = reinterpret_cast<NodeFn>(host.callable("clip_exit_node"));
        way_ = reinterpret_cast<WayFn>(host.callable("transition_clip"));
        if (!header_ || !record_ || !length_ || !host.entities())
        {
            plugin::warn("debugger: the clips of the models cannot be read in this game build");
            return false;
        }
        g_debugger = this;
        if (!host.build().value("entity_slot.animating", animating_slot_) ||
            !host.build().value("entity_slot.is_npc", is_npc_slot_) ||
            !host.build().value("entity_slot.is_player", is_player_slot_))
            plugin::warn("debugger: this game build has no known way to tell what a thing is, only NPCs are recorded");
        // Without 1 of them the look every tick still tells that a clip changed, only not who did it.
        watch("set_sequence", &on_set_sequence, set_sequence_);
        watch("set_layer_sequence", &on_set_layer, set_layer_);
        watch("set_ideal_activity", &on_set_activity, set_activity_);
        watch("client_set_sequence", &on_client_set_sequence, client_set_sequence_);
        host.kernel().tracer([this](const Event& event) {
            const std::lock_guard<std::recursive_mutex> held(own_);
            drain();
            core_.event(event, acting());
            if (event.subject != kNoHandle)
                things_.insert(event.subject);
        });
        plugin::warnings_to(&on_warning);
        register_entries(host.registry());
        return true;
    }

    void unload() override
    {
        plugin::warnings_to(nullptr);
        if (host_)
            host_->kernel().tracer(nullptr);
        if (watching_faults_)
        {
            RemoveVectoredExceptionHandler(watching_faults_);
            watch_ends(false);
        }
        watching_faults_ = nullptr;
        flush();
        write_report();
        if (file_ != INVALID_HANDLE_VALUE)
            CloseHandle(file_);
        file_ = INVALID_HANDLE_VALUE;
        g_debugger = nullptr;
    }

    void configure(Host& host) override
    {
        std::string text_in;
        bool changed = false;
        if (!host.data(kSettingsFile, text_in, changed))
        {
            if (!open_)
                plugin::warn("debugger: %s is missing, the rows are recorded and nothing is judged", kSettingsFile);
            open(host);
            return;
        }
        if (changed)
        {
            DebuggerSettings settings;
            Problems problems;
            read_debugger_settings(text_in, settings, problems);
            for (const std::string& problem : problems)
                plugin::warn("%s", problem.c_str());
            core_.configure(settings);
        }
        open(host);
    }

    void level_start(Host& host) override
    {
        const std::lock_guard<std::recursive_mutex> held(own_);
        flush();
        write_report();
        npcs_.clear();
        things_.clear();
        models_.clear();
        controls_.clear();
        core_.level(host.time());
    }

    // A body named by "debugger.leave_alone": the game's own behavior alone moves him, and he is recorded all the same.
    bool leaves_alone(void* npc) override
    {
        const std::lock_guard<std::recursive_mutex> held(own_);
        return npc && controls_.count(read<Handle>(npc, at_.handle)) > 0;
    }

    void decision(Host& host, void* npc, const Snapshot& now) override
    {
        const std::lock_guard<std::recursive_mutex> held(own_);
        if (npcs_.try_emplace(now.handle).second)
            describe_model(npc);
        (void)host;
    }

    // The recording shows what the game does with an NPC the plugin leaves alone as well.
    void seen(Host& host, void* npc, const Snapshot& now) override
    {
        decision(host, npc, now);
    }

    void removed(void* npc) override
    {
        const std::lock_guard<std::recursive_mutex> held(own_);
        drain();
        const Handle handle = npc ? read<Handle>(npc, at_.handle) : kNoHandle;
        controls_.erase(handle);
        if (npcs_.erase(handle) > 0)
            core_.removed(host_->time(), handle);
    }

    void after_tick(Host& host, double now) override
    {
        const std::lock_guard<std::recursive_mutex> held(own_);
        main_thread_ = GetCurrentThreadId();
        drain();
        for (auto& [handle, last] : npcs_)
            if (void* const npc = host.npc(handle); npc && core_.records(handle))
                look_at(host, now, handle, npc, last);
        for (auto at = things_.begin(); at != things_.end();)
            at = look_at_thing(host, now, *at) ? std::next(at) : things_.erase(at);
        flush();
        if (const double every = core_.settings().report_seconds; every > 0 && std::abs(now - reported_) >= every)
        {
            reported_ = now;
            write_report();
            put_memory(now);
        }
    }

  private:
    struct Places
    {
        std::uint32_t handle = 0, model_name = 0, origin = 0, angles = 0, health = 0, life_state = 0, task = 0,
                      activity = 0, ideal_activity = 0;
        std::uint32_t efficiency = 0; // 0: this build's bindings do not have it
        std::uint32_t sequence = 0, cycle = 0, rate = 0, finished = 0, poses = 0;
        BlendPlaces blends;
        LayerPlaces layers;
        std::uint32_t client_handle = 0, client_origin = 0, client_angles = 0, client_cycle = 0, client_header = 0, client_rate = 0,
                      client_sequence = 0, client_poses = 0, client_list = 0, client_stride = 0;
        BlendPlaces client_blends;
        LayerPlaces client_layers;
        std::uint32_t clip_name = 0, clip_activity = 0, clip_flags = 0, clip_weight = 0, clip_layers = 0, fade_in = 0,
                      fade_out = 0;
        std::uint32_t object_index = 0, object_owner = 0;
        std::int64_t pose_count = 0, blend_count = 0, layer_count = 0, loops = 0, index_bits = 0, alive = 0;
    };
    // The look before, to tell what the clip did since.
    struct Last
    {
        bool known = false;
        int sequence = -1;
        double cycle = 0, yaw = 0;
        const void* header = nullptr;
    };

    template <class Function> void watch(const char* site, Function replacement, Function& original)
    {
        host_->subscribe(site, reinterpret_cast<void*>(replacement), reinterpret_cast<void**>(&original));
    }

    bool read_places(const Build& build)
    {
        bool all = true;
        const auto place = [&](const char* name, std::uint32_t size, std::uint32_t& out) {
            const Field* const field = build.field(name);
            if (field && field->size == size)
                out = field->at;
            else
            {
                plugin::warn("debugger: bindings.json has no field %s of %u bytes", name, size);
                all = false;
            }
        };
        const auto number = [&](const char* name, std::int64_t& out) {
            if (!build.value(name, out))
            {
                plugin::warn("debugger: bindings.json has no value %s", name);
                all = false;
            }
        };
        const auto length = [&](const char* name, std::uint32_t& out) {
            if (!build.size(name, out) || out == 0)
            {
                plugin::warn("debugger: bindings.json has no size %s", name);
                all = false;
            }
        };
        place("entity.handle", 4, at_.handle);
        place("entity.model_name", 8, at_.model_name);
        place("entity.origin", 12, at_.origin);
        place("entity.angles", 12, at_.angles);
        place("entity.health", 4, at_.health);
        place("entity.life_state", 1, at_.life_state);
        place("npc.task", 4, at_.task);
        if (const Field* const field = build.field("npc.efficiency"); field && field->size == 4)
            at_.efficiency = field->at;
        place("npc.activity", 4, at_.activity);
        place("npc.ideal_activity", 4, at_.ideal_activity);
        place("body.sequence", 4, at_.sequence);
        place("body.cycle", 4, at_.cycle);
        place("body.rate", 4, at_.rate);
        place("body.finished", 1, at_.finished);
        place("body.poses", 4, at_.poses);
        place("layer.active", 1, at_.layers.active);
        place("layer.sequence", 4, at_.layers.sequence);
        place("body.layer_cycle", 4, at_.layers.cycle);
        place("body.layer_rate", 4, at_.layers.rate);
        place("body.layer_weight", 4, at_.layers.weight);
        place("client_entity.handle", 4, at_.client_handle);
        place("client_body.origin", 12, at_.client_origin);
        place("client_body.angles", 12, at_.client_angles);
        place("client_body.cycle", 4, at_.client_cycle);
        place("client_body.header", 8, at_.client_header);
        place("client_body.rate", 4, at_.client_rate);
        place("client_body.sequence", 4, at_.client_sequence);
        place("client_body.poses", 4, at_.client_poses);
        place("client_body.layer_active", 1, at_.client_layers.active);
        place("client_body.layer_sequence", 4, at_.client_layers.sequence);
        place("client_body.layer_cycle", 4, at_.client_layers.cycle);
        place("client_body.layer_rate", 4, at_.client_layers.rate);
        place("client_body.layer_weight", 4, at_.client_layers.weight);
        const auto blend = [&](const std::string& body, const std::string& row, BlendPlaces& out) {
            place((body + ".blends").c_str(), 4, out.first);
            place((body + ".blend_count").c_str(), 4, out.count);
            place((row + ".active").c_str(), 1, out.active);
            place((row + ".sequence").c_str(), 4, out.sequence);
            place((row + ".start_cycle").c_str(), 4, out.start_cycle);
            place((row + ".weight").c_str(), 4, out.weight);
            place((row + ".rate").c_str(), 4, out.rate);
            place((row + ".started").c_str(), 4, out.started);
            place((row + ".fade_out").c_str(), 4, out.fade_out);
            length(row.c_str(), out.stride);
        };
        blend("body", "blend", at_.blends);
        blend("client_body", "client_blend", at_.client_blends);
        place("clip_record.name", 4, at_.clip_name);
        place("clip_record.activity", 4, at_.clip_activity);
        place("clip_record.flags", 4, at_.clip_flags);
        place("clip_record.activity_weight", 4, at_.clip_weight);
        place("clip_record.layer_count", 4, at_.clip_layers);
        place("clip_record.fade_in", 4, at_.fade_in);
        place("clip_record.fade_out", 4, at_.fade_out);
        place("layer_object.index", 4, at_.object_index);
        place("layer_object.owner", 8, at_.object_owner);
        length("client_entity_entry", at_.client_stride);
        number("body.poses", at_.pose_count);
        number("body.blends", at_.blend_count);
        number("body.layers", at_.layer_count);
        number("clip_flag.loops", at_.loops);
        number("handle.index_bits", at_.index_bits);
        number("life_state.alive", at_.alive);
        if (!build.global("client_entity_list", at_.client_list))
            all = false;
        if (all)
            core_.index_bits(static_cast<unsigned>(at_.index_bits));
        return all;
    }

    // ---- what the detours see

    // The callers in the game's code, as places in the file so they can be looked up. Skips the detour itself.
    std::string callers(unsigned long skip) const
    {
        const int wanted = core_.settings().callers;
        if (wanted <= 0)
            return {};
        std::vector<void*> frames(static_cast<std::size_t>(wanted));
        const unsigned short got = RtlCaptureStackBackTrace(skip, static_cast<unsigned long>(wanted), frames.data(), nullptr);
        std::string out;
        for (unsigned short i = 0; i < got; ++i)
            out += (i ? " " : "") + place_text(frames[i]);
        return out;
    }

    // "e86350" in the game, "ResourceNpcIntellect.dll+1234" elsewhere.
    std::string place_text(const void* address) const
    {
        char text[MAX_PATH + 32];
        const std::uintptr_t at = reinterpret_cast<std::uintptr_t>(address);
        const Image& image = host_->image();
        if (at >= image.base && at < image.base + image.size)
        {
            std::snprintf(text, sizeof(text), "%llx", static_cast<unsigned long long>(at - image.base));
            return text;
        }
        HMODULE module = nullptr;
        char path[MAX_PATH] = "";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               static_cast<const char*>(address), &module))
            GetModuleFileNameA(module, path, MAX_PATH);
        const std::string_view full = path;
        const std::size_t slash = full.find_last_of("\\/");
        const std::string name(slash == std::string_view::npos ? full : full.substr(slash + 1));
        std::snprintf(text, sizeof(text), "%s+%llx", name.c_str(),
                      static_cast<unsigned long long>(at - reinterpret_cast<std::uintptr_t>(module)));
        return text;
    }

    void saw(Seen what, Handle who, int slot, int number)
    {
        Raw raw{what, who, slot, number, std::string(acting()), callers(3)};
        if (GetCurrentThreadId() == main_thread_)
        {
            const std::lock_guard<std::recursive_mutex> held(own_);
            drain();
            take(raw);
            return;
        }
        const std::lock_guard<std::mutex> held(queue_lock_);
        queue_.push_back(std::move(raw));
    }

    void drain()
    {
        std::vector<Raw> waiting;
        {
            const std::lock_guard<std::mutex> held(queue_lock_);
            waiting.swap(queue_);
        }
        for (const Raw& raw : waiting)
            take(raw);
    }

    void take(const Raw& raw)
    {
        const double now = host_->time();
        if (raw.what == Seen::shown)
        {
            const Handle npc = npc_of_index(raw.who);
            const void* const body = npc == kNoHandle ? nullptr : client_of(npc);
            if (body)
                core_.shown(now, npc, clip_name(read<const void*>(body, at_.client_header), raw.number));
            return;
        }
        void* const npc = npcs_.count(raw.who) > 0 ? host_->npc(raw.who) : nullptr;
        if (!npc)
            return;
        if (raw.what == Seen::activity)
            core_.activity(now, raw.who, raw.number, raw.by);
        else if (raw.what == Seen::layer)
            core_.layer(now, raw.who, raw.slot, clip_name(header_(npc), raw.number), raw.by, raw.callers);
        else
        {
            Last& last = npcs_[raw.who];
            core_.clip(now, raw.who, look_of(npc, last.sequence, raw.number), raw.by, raw.callers);
            last.known = false; // the way since the look before was not walked by 1 clip
            last.sequence = raw.number;
        }
    }

    // Asked for every clip of every body, so what is no NPC leaves at once.
    bool knows(Handle who)
    {
        const std::lock_guard<std::recursive_mutex> held(own_);
        return npcs_.count(who) > 0;
    }
    Handle npc_of_index(Handle index) const
    {
        for (const auto& [handle, last] : npcs_)
            if ((handle & index_mask()) == (index & index_mask()))
                return handle;
        return kNoHandle;
    }
    std::uint32_t index_mask() const
    {
        return (1u << at_.index_bits) - 1;
    }

    static std::uintptr_t on_set_sequence(void* entity, int number)
    {
        DebuggerModule* const self = g_debugger;
        const int before = self ? read<int>(entity, self->at_.sequence) : -1;
        const std::uintptr_t answer = set_sequence_(entity, number);
        if (self && before != number && self->knows(read<Handle>(entity, self->at_.handle)))
            self->saw(Seen::clip, read<Handle>(entity, self->at_.handle), 0, number);
        return answer;
    }
    static std::uintptr_t on_set_layer(void* layer, int number)
    {
        const std::uintptr_t answer = set_layer_(layer, number);
        DebuggerModule* const self = g_debugger;
        const void* const owner = self ? read<const void*>(layer, self->at_.object_owner) : nullptr;
        if (owner && number >= 0 && self->knows(read<Handle>(owner, self->at_.handle)))
            self->saw(Seen::layer, read<Handle>(owner, self->at_.handle), read<int>(layer, self->at_.object_index), number);
        return answer;
    }
    static std::uintptr_t on_set_activity(void* npc, int number)
    {
        const std::uintptr_t answer = set_activity_(npc, number);
        DebuggerModule* const self = g_debugger;
        if (self && self->knows(read<Handle>(npc, self->at_.handle)))
            self->saw(Seen::activity, read<Handle>(npc, self->at_.handle), 0, number);
        return answer;
    }
    static std::uintptr_t on_client_set_sequence(void* entity, int number)
    {
        DebuggerModule* const self = g_debugger;
        const int before = self ? read<int>(entity, self->at_.client_sequence) : -1;
        const std::uintptr_t answer = client_set_sequence_(entity, number);
        if (!self || before == number)
            return answer;
        const Handle who = read<Handle>(entity, self->at_.client_handle);
        bool known = false;
        {
            const std::lock_guard<std::recursive_mutex> held(self->own_);
            known = self->npc_of_index(who) != kNoHandle;
        }
        if (known)
            self->saw(Seen::shown, who, 0, number);
        return answer;
    }
    static void on_warning(const char* text)
    {
        DebuggerModule* const self = g_debugger;
        if (!self || GetCurrentThreadId() != self->main_thread_)
            return;
        const std::lock_guard<std::recursive_mutex> held(self->own_);
        self->core_.message(self->host_->time(), text, acting());
    }

    // ---- what the game says about clips

    std::string clip_name(const void* header, int number) const
    {
        const void* const record = header && number >= 0 ? record_(header, number) : nullptr;
        const int at = record ? read<int>(record, at_.clip_name) : 0;
        return at ? std::string(plain_clip_name(static_cast<const char*>(record) + at)) : std::string();
    }

    SeenClip look_of(void* npc, int before, int number) const
    {
        SeenClip out;
        out.number = number;
        const void* const header = header_(npc);
        const void* const record = header && number >= 0 ? record_(header, number) : nullptr;
        if (!record)
            return out;
        out.name = clip_name(header, number);
        out.seconds = length_(npc, header, number);
        out.loop = (read<int>(record, at_.clip_flags) & at_.loops) != 0;
        out.fade_in = read<float>(record, at_.fade_in);
        out.fade_out = read<float>(record, at_.fade_out);
        // Asked of the game: models that share clips number their nodes together.
        out.entry_node = entry_node_ ? entry_node_(header, number) : 0;
        out.exit_node = exit_node_ ? exit_node_(header, number) : 0;
        if (way_ && before >= 0 && record_(header, before))
        {
            int direction = 1;
            if (const int way = way_(header, before, number, &direction); way >= 0 && way != number)
                out.way = clip_name(header, way);
        }
        return out;
    }

    // Everything the model of this NPC says about its clips, once per model.
    void describe_model(void* npc)
    {
        const char* const model = read<const char*>(npc, at_.model_name);
        const void* const header = header_(npc);
        if (!core_.settings().models || !model || !header || !name_ || !models_.insert(model).second)
            return;
        std::vector<ModelClipRow> rows;
        std::map<int, int> starts, ends; // node to a clip that begins or ends there
        const std::array<float, 64> still{};
        // Past its last clip the game answers every number with the same words.
        const std::string past_the_end = name_(npc, -2);
        for (int number = 0;; ++number)
        {
            const char* const name = name_(npc, number);
            const void* const record = name && past_the_end != name ? record_(header, number) : nullptr;
            if (!record)
                break;
            ModelClipRow row;
            row.look = look_of(npc, -1, number);
            row.flags = read<int>(record, at_.clip_flags);
            row.activity = read<int>(record, at_.clip_activity);
            row.activity_weight = read<int>(record, at_.clip_weight);
            row.layer_count = read<int>(record, at_.clip_layers);
            if (movement_)
                movement_(header, number, 0, 1, still.data(), &row.moved, &row.turned);
            if (row.look.entry_node > 0)
                starts.emplace(row.look.entry_node, number);
            if (row.look.exit_node > 0)
                ends.emplace(row.look.exit_node, number);
            rows.push_back(std::move(row));
        }
        std::vector<ModelWay> ways;
        if (way_)
            for (const auto& [from, last] : ends)
                for (const auto& [to, first] : starts)
                {
                    int direction = 1;
                    if (from == to)
                        continue;
                    if (const int way = way_(header, last, first, &direction); way >= 0 && way != first)
                        ways.push_back({from, to, clip_name(header, way)});
                }
        std::string text;
        for (const std::string& row : model_rows(model, rows, ways))
            text += row + "\n";
        std::ofstream file(path("-models.jsonl"), std::ios::binary | std::ios::app);
        file.write(text.data(), static_cast<std::streamsize>(text.size()));
    }

    // ---- the look every tick

    const void* client_of(Handle npc) const
    {
        const std::uintptr_t entry = host_->image().base + at_.client_list +
                                     static_cast<std::uintptr_t>(npc & index_mask()) * at_.client_stride;
        const void* const body = *reinterpret_cast<const void* const*>(entry);
        return body && read<Handle>(body, at_.client_handle) == npc ? body : nullptr;
    }

    std::vector<double> poses(const void* body, std::uint32_t at) const
    {
        std::vector<double> out;
        for (std::int64_t i = 0; i < at_.pose_count; ++i)
            out.push_back(read<float>(body, at + static_cast<std::size_t>(i) * sizeof(float)));
        return out;
    }

    std::vector<LayerLook> blends(const void* body, const void* header, const BlendPlaces& at) const
    {
        std::vector<LayerLook> out;
        const std::int64_t count = read<int>(body, at.count);
        for (std::int64_t i = 0; i < at_.blend_count && i < count; ++i)
        {
            const std::size_t row = at.first + static_cast<std::size_t>(i) * at.stride;
            if (!read<unsigned char>(body, row + at.active))
                continue;
            LayerLook layer;
            layer.slot = static_cast<int>(i);
            layer.clip = clip_name(header, read<int>(body, row + at.sequence));
            layer.cycle = read<float>(body, row + at.start_cycle);
            layer.weight = read<float>(body, row + at.weight);
            layer.rate = read<float>(body, row + at.rate);
            layer.started = read<float>(body, row + at.started);
            layer.fades = read<float>(body, row + at.fade_out);
            out.push_back(std::move(layer));
        }
        return out;
    }

    std::vector<LayerLook> layers(const void* body, const void* header, const LayerPlaces& at) const
    {
        std::vector<LayerLook> out;
        for (std::int64_t i = 0; i < at_.layer_count; ++i)
        {
            const std::size_t slot = static_cast<std::size_t>(i);
            if (!read<unsigned char>(body, at.active + slot))
                continue;
            LayerLook layer;
            layer.slot = static_cast<int>(i);
            layer.clip = clip_name(header, read<int>(body, at.sequence + slot * 4));
            layer.cycle = read<float>(body, at.cycle + slot * 4);
            layer.rate = read<float>(body, at.rate + slot * 4);
            layer.weight = read<float>(body, at.weight + slot * 4);
            out.push_back(std::move(layer));
        }
        return out;
    }

    std::string state_name(int state) const
    {
        constexpr std::string_view group = "state.";
        for (const auto& [name, numbers] : host_->build().values)
            if (name.size() > group.size() && std::string_view(name).substr(0, group.size()) == group &&
                !numbers.empty() && numbers.front() == state)
                return name.substr(group.size());
        return std::to_string(state);
    }

    void look_at(Host& host, double now, Handle handle, void* npc, Last& last)
    {
        const void* const header = header_(npc);
        const int sequence = read<int>(npc, at_.sequence);
        // Set past the functions the detours watch, for example with a restored or copied body.
        if (sequence != last.sequence)
        {
            core_.clip(now, handle, look_of(npc, last.sequence, sequence), "unknown", {});
            last.known = false;
        }
        NpcLook look;
        const Build& build = host.build();
        Snapshot mind;
        if (host.snapshot(npc, mind))
        {
            look.schedule = mind.schedule >= 0 && static_cast<std::size_t>(mind.schedule) < build.schedules.size()
                                ? build.schedules[static_cast<std::size_t>(mind.schedule)]
                                : std::to_string(mind.schedule);
            look.state = state_name(mind.state);
            for (std::size_t bit = 0; bit < build.conditions.size() && bit / 32 < std::size(mind.conditions); ++bit)
                if (mind.conditions[bit / 32] >> (bit % 32) & 1)
                    look.conditions.push_back(build.conditions[bit]);
            const int sees = build.condition("SEE_ENEMY");
            look.fights = look.state == "combat" && mind.has_enemy && sees >= 0 &&
                          (mind.conditions[sees / 32] >> (sees % 32) & 1);
            look.last_attack = mind.last_attack;
        }
        look.task = read<int>(npc, at_.task);
        if (at_.efficiency)
            look.efficiency = read<int>(npc, at_.efficiency);
        look.health = read<int>(npc, at_.health);
        look.alive = read<unsigned char>(npc, at_.life_state) == at_.alive;
        if (const char* const model = read<const char*>(npc, at_.model_name))
            look.model = model;
        look.at = read<Vec3>(npc, at_.origin);
        const Vec3 angles = read<Vec3>(npc, at_.angles);
        look.pitch = angles.x;
        look.yaw = angles.y;
        look.roll = angles.z;
        look.cycle = read<float>(npc, at_.cycle);
        look.rate = read<float>(npc, at_.rate);
        look.finished = read<unsigned char>(npc, at_.finished) != 0;
        look.activity = read<int>(npc, at_.activity);
        look.ideal_activity = read<int>(npc, at_.ideal_activity);
        look.poses = poses(npc, at_.poses);
        look.blends = blends(npc, header, at_.blends);
        look.layers = layers(npc, header, at_.layers);
        if (movement_ && header && last.known && last.header == header && last.sequence == sequence)
        {
            const float* const own = reinterpret_cast<const float*>(static_cast<const char*>(npc) + at_.poses);
            const std::vector<ClipSpan> spans = clip_spans(last.cycle, look.cycle, look.rate);
            look.walked_known = !spans.empty();
            for (const ClipSpan& span : spans)
            {
                Vec3 moved, turned;
                look.walked_known = movement_(header, sequence, static_cast<float>(span.from),
                                              static_cast<float>(span.to), own, &moved, &turned) &&
                                    look.walked_known;
                const double angle = (last.yaw + look.walked_yaw) * 3.14159265358979323846 / 180;
                look.walked.x += static_cast<float>(moved.x * std::cos(angle) - moved.y * std::sin(angle));
                look.walked.y += static_cast<float>(moved.x * std::sin(angle) + moved.y * std::cos(angle));
                look.walked.z += moved.z;
                look.walked_yaw += turned.y;
            }
        }
        if (const void* const body = client_of(handle))
        {
            const void* const shown = read<const void*>(body, at_.client_header);
            look.shown = true;
            look.shown_clip = clip_name(shown, read<int>(body, at_.client_sequence));
            look.shown_cycle = read<float>(body, at_.client_cycle);
            look.shown_rate = read<float>(body, at_.client_rate);
            look.shown_poses = poses(body, at_.client_poses);
            look.shown_blends = blends(body, shown, at_.client_blends);
            look.shown_layers = layers(body, shown, at_.client_layers);
            look.shown_at = read<Vec3>(body, at_.client_origin);
            look.shown_yaw = read<Vec3>(body, at_.client_angles).y; // relative to what he rides on
        }
        last = {true, sequence, look.cycle, look.yaw, header};
        core_.sample(now, handle, look);
    }

    bool asks(const void* entity, std::int64_t slot) const
    {
        using AskFn = bool (*)(const void*);
        return slot > 0 && read<AskFn>(read<const void*>(entity, 0), static_cast<std::uint32_t>(slot))(entity);
    }

    // False: it is gone, or it is no thing with a model.
    bool look_at_thing(Host& host, double now, Handle handle)
    {
        void* const entity = host.entity(handle);
        if (!entity)
        {
            core_.thing_gone(now, handle);
            return false;
        }
        if (animating_slot_ <= 0 || is_npc_slot_ <= 0 || is_player_slot_ <= 0 || asks(entity, is_npc_slot_) ||
            asks(entity, is_player_slot_))
            return false;
        using AnimatingFn = void* (*)(void*);
        const auto ask = read<AnimatingFn>(read<const void*>(entity, 0), static_cast<std::uint32_t>(animating_slot_));
        void* const animated = ask(entity);
        const void* const header = animated ? header_(animated) : nullptr;
        if (!header)
            return false;
        describe_model(animated);
        ThingLook look;
        if (const char* const model = read<const char*>(animated, at_.model_name))
            look.model = model;
        look.clip = clip_name(header, read<int>(animated, at_.sequence));
        look.cycle = read<float>(animated, at_.cycle);
        look.rate = read<float>(animated, at_.rate);
        look.at = read<Vec3>(animated, at_.origin);
        if (const void* const body = client_of(handle))
        {
            const void* const shown = read<const void*>(body, at_.client_header);
            look.shown = true;
            look.shown_model = shown != nullptr;
            look.shown_clip = clip_name(shown, read<int>(body, at_.client_sequence));
            look.shown_cycle = read<float>(body, at_.client_cycle);
            look.shown_rate = read<float>(body, at_.client_rate);
            look.shown_at = read<Vec3>(body, at_.client_origin);
        }
        core_.thing(now, handle, look);
        return true;
    }

    // ---- the files

    std::filesystem::path path(const char* ending) const
    {
        return folder_ / (stamp_ + ending);
    }

    void open(Host& host)
    {
        if (open_)
            return;
        open_ = true;
        const std::string& folder = core_.settings().folder;
        folder_ = host.game_folder() / std::filesystem::path(std::u8string(folder.begin(), folder.end()));
        std::error_code ignored;
        std::filesystem::create_directories(folder_, ignored);
        const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
        std::tm local{};
        localtime_s(&local, &now);
        char text[32];
        std::strftime(text, sizeof(text), "%Y%m%d-%H%M%S", &local);
        stamp_ = text;
        file_ = CreateFileW(path(".jsonl").c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file_ == INVALID_HANDLE_VALUE)
        {
            plugin::warn("debugger: %s cannot be written", folder.c_str());
            return;
        }
        watching_faults_ = AddVectoredExceptionHandler(1, &on_fault);
        // First of all handlers: another one may end the game. The rest of the stack is for a row about its overflow.
        unsigned long kept = 0x10000;
        SetThreadStackGuarantee(&kept);
        watch_ends(true);
        plugin::log("debugger: records to %s/%s.jsonl", folder.c_str(), stamp_.c_str());
    }

    // Rows go to the system at once, so they are there after a crash.
    void put(const std::string& text) const
    {
        unsigned long written = 0;
        if (file_ != INVALID_HANDLE_VALUE && !text.empty())
            WriteFile(file_, text.data(), static_cast<unsigned long>(text.size()), &written, nullptr);
    }

    void flush()
    {
        std::string text;
        for (const std::string& row : core_.rows())
            (text += row) += '\n';
        core_.rows().clear();
        put(text);
        std::vector<std::string> findings;
        findings.swap(core_.findings());
        if (core_.settings().console)
            for (const std::string& finding : findings)
                plugin::log("debugger: %s", finding.c_str());
    }

    // A game that runs out of memory ends without a word.
    void put_memory(double now) const
    {
        MEMORYSTATUSEX system{};
        system.dwLength = sizeof(system);
        PROCESS_MEMORY_COUNTERS own{};
        if (!open_ || !GlobalMemoryStatusEx(&system) || !K32GetProcessMemoryInfo(GetCurrentProcess(), &own, sizeof(own)))
            return;
        const auto mb = [](std::uint64_t bytes) { return static_cast<unsigned long long>(bytes >> 20); };
        char text[200];
        std::snprintf(text, sizeof(text),
                      "{\"t\":%.2f,\"k\":\"memory\",\"game_mb\":%llu,\"free_mb\":%llu,\"free_with_page_file_mb\":%llu}\n",
                      now, mb(own.PagefileUsage), mb(system.ullAvailPhys), mb(system.ullAvailPageFile));
        put(text);
    }

    // Who ends the game, for the case that no error came before it.
    void put_end(const char* how, unsigned int code) const
    {
        void* frames[48];
        const unsigned short got = RtlCaptureStackBackTrace(1, 48, frames, nullptr);
        std::string text = std::string("{\"k\":\"end\",\"how\":\"") + how + "\",\"code\":" + std::to_string(code) +
                           ",\"by\":\"" + std::string(acting()) + "\",\"callers\":\"";
        for (unsigned short i = 0; i < got; ++i)
            text += (i ? " " : "") + place_text(frames[i]);
        put(text + "\"}\n");
    }
    static int __stdcall on_terminate(void* process, unsigned int code)
    {
        if (g_debugger && GetProcessId(process) == GetCurrentProcessId())
            g_debugger->put_end("TerminateProcess", code);
        return terminate_(process, code);
    }
    static void __stdcall on_exit(unsigned int code)
    {
        if (g_debugger)
            g_debugger->put_end("ExitProcess", code);
        exit_(code);
    }
    static void watch_ends(bool on)
    {
        if (DetourTransactionBegin() != NO_ERROR)
            return;
        DetourUpdateThread(GetCurrentThread());
        const auto change = [on](void** original, void* replacement) {
            return on ? DetourAttach(original, replacement) : DetourDetach(original, replacement);
        };
        change(reinterpret_cast<void**>(&terminate_), reinterpret_cast<void*>(&on_terminate));
        change(reinterpret_cast<void**>(&exit_), reinterpret_cast<void*>(&on_exit));
        if (DetourTransactionCommit() != NO_ERROR)
            plugin::warn("debugger: the end of the game cannot be watched");
    }

    void write_report() const
    {
        if (!open_)
            return;
        const auto save = [this](const char* ending, const std::vector<std::string>& lines) {
            std::string text;
            for (const std::string& line : lines)
                (text += line) += '\n';
            std::ofstream file(path(ending), std::ios::binary | std::ios::trunc);
            file.write(text.data(), static_cast<std::streamsize>(text.size()));
        };
        save("-report.txt", core_.report());
        save("-transitions.csv", core_.transitions());
    }

    // The last rows and the place of a crash. Games also raise and handle errors of this kind on purpose, so a row
    // here is a crash only when nothing follows it.
    static long __stdcall on_fault(EXCEPTION_POINTERS* fault)
    {
        DebuggerModule* const self = g_debugger;
        const unsigned long code = fault->ExceptionRecord->ExceptionCode;
        // Every error of the system, and what C++ throws. Not the notes programs send to a debugger.
        constexpr unsigned long kThrown = 0xE06D7363;
        const bool deadly = (code & 0xF0000000) == 0xC0000000 || code == kThrown;
        static thread_local bool busy = false;
        if (!self || !deadly || busy)
            return EXCEPTION_CONTINUE_SEARCH;
        busy = true;
        // The same error by the same way again and again is 1 row. What is thrown always comes from 1 address.
        const void* const at = fault->ExceptionRecord->ExceptionAddress;
        void* frames[48];
        unsigned long way = 0;
        const unsigned short got = RtlCaptureStackBackTrace(0, 48, frames, &way);
        static std::atomic<std::uint64_t> last{0};
        const std::uint64_t same = (static_cast<std::uint64_t>(code) << 32 | way) ^ reinterpret_cast<std::uintptr_t>(at);
        if (last.exchange(same) != same)
        {
            // Without the lock another thread is at the rows: then this one goes alone.
            const bool held = self->own_.try_lock();
            std::string text;
            if (held)
            {
                for (const std::string& row : self->core_.rows())
                    (text += row) += '\n';
                self->core_.rows().clear();
            }
            char number[32];
            std::snprintf(number, sizeof(number), "%08lx", code);
            text += std::string("{\"k\":\"fault\",\"code\":\"") + number + "\",\"at\":\"" + self->place_text(at) +
                    "\",\"by\":\"" + std::string(acting()) + "\",\"callers\":\"";
            for (unsigned short i = 0; i < got; ++i)
                text += (i ? " " : "") + self->place_text(frames[i]);
            self->put(text + "\"}\n");
            if (held)
                self->own_.unlock();
        }
        busy = false;
        return EXCEPTION_CONTINUE_SEARCH;
    }

    void register_entries(Registry& registry)
    {
        std::string error;
        RegistryEntry report;
        report.name = "debugger.report";
        report.about = "writes the report and the transitions now and gives the lines of the report";
        report.command = true;
        report.result = Value::Kind::list;
        report.call = [this](const Value&, Value& out, std::string&) {
            const std::lock_guard<std::recursive_mutex> held(own_);
            flush();
            write_report();
            out = Value::array();
            for (const std::string& line : core_.report())
                out.add(Value::str(line));
            return true;
        };
        if (!registry.add("debugger", std::move(report), error))
            plugin::warn("registry: %s", error.c_str());
        RegistryEntry mark;
        mark.name = "debugger.mark";
        mark.about = "writes a mark into the record, to find this moment again";
        mark.command = true;
        mark.params = {Param{"text", Value::Kind::text, false, "what was seen"},
                       Param{"soldier", Value::Kind::entity, true, "whom it is about"}};
        mark.call = [this](const Value& args, Value&, std::string&) {
            const std::lock_guard<std::recursive_mutex> held(own_);
            core_.mark(host_->time(), args.entity_or("soldier", kNoHandle), args.text_or("text", ""));
            return true;
        };
        if (!registry.add("debugger", std::move(mark), error))
            plugin::warn("registry: %s", error.c_str());
        RegistryEntry alone;
        alone.name = "debugger.leave_alone";
        alone.about = "for a comparison in 1 game: the plugin takes nothing of this NPC over, the game's own behavior "
                      "moves him, and the record keeps his rows. Only before his first decision, right after he spawned";
        alone.command = true;
        alone.params = {Param{"soldier", Value::Kind::entity, false, "who is left to the game"}};
        alone.call = [this](const Value& args, Value&, std::string& why) {
            const std::lock_guard<std::recursive_mutex> held(own_);
            const Handle who = args.entity_or("soldier", kNoHandle);
            if (who == kNoHandle || npcs_.count(who) > 0)
            {
                why = who == kNoHandle ? "no NPC was named" : "he has decided already, the plugin knows him";
                return false;
            }
            controls_.insert(who);
            core_.mark(host_->time(), who, "left to the game");
            return true;
        };
        if (!registry.add("debugger", std::move(alone), error))
            plugin::warn("registry: %s", error.c_str());
    }

    static inline SetNumberFn set_sequence_ = nullptr, set_layer_ = nullptr, set_activity_ = nullptr,
                              client_set_sequence_ = nullptr;
    HeaderFn header_ = nullptr;
    RecordFn record_ = nullptr;
    LengthFn length_ = nullptr;
    MovementFn movement_ = nullptr;
    NameFn name_ = nullptr;
    NodeFn entry_node_ = nullptr, exit_node_ = nullptr;
    WayFn way_ = nullptr;

    Host* host_ = nullptr;
    Places at_;
    std::set<Handle> controls_; // left to the game by "debugger.leave_alone"
    DebuggerCore core_;
    std::map<Handle, Last> npcs_;
    std::set<Handle> things_; // what events were about and is no NPC and no player
    std::int64_t animating_slot_ = 0, is_npc_slot_ = 0, is_player_slot_ = 0;
    std::set<std::string, std::less<>> models_;
    std::recursive_mutex own_;
    std::mutex queue_lock_;
    std::vector<Raw> queue_;
    std::atomic<unsigned long> main_thread_{0};
    bool open_ = false;
    std::filesystem::path folder_;
    std::string stamp_;
    HANDLE file_ = INVALID_HANDLE_VALUE;
    void* watching_faults_ = nullptr;
    static inline int(__stdcall* terminate_)(void*, unsigned int) = &TerminateProcess;
    static inline void(__stdcall* exit_)(unsigned int) = &ExitProcess;
    double reported_ = 0;
};
} // namespace

Module* debugger_module()
{
    static DebuggerModule module;
    return &module;
}
} // namespace npci
