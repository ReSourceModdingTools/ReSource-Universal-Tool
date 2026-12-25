// Module `jolt`: the first sign of a hit, on the screen of the player who hosts, with the next picture.
// Everything the server puts on a soldier reaches a client with a snapshot, and the client shows snapshots about 0.1 s
// late to move between them. The game has no flinch of the client's own. What it does have is a clip on top of each
// animated body that only the client knows, and its bodies blend it in after the clips the server sent. The client's
// own shot tells when it lands, so that clip starts there. The server stays the one who decides everything else.
//
// The work is split in 3: the server tick keeps a clip ready for each soldier, the shots of this machine's player say
// that 1 is hit, and the frame of the UI scripts, which runs on the thread that draws, starts it. The hooks on the
// shots only read. The clip is written nowhere else than there.
#include "../core/module.hpp"
#include "../plugin.hpp"
#include "../repertoire/repertoire_api.hpp"
#include "../script_bridge/script_bridge_api.hpp"
#include "../squad/player_list.hpp"
#include "actuation_api.hpp"
#include "jolt_api.hpp"
#include "jolt_core.hpp"

#include <algorithm>
#include <chrono>
#include <mutex>
#include <string>
#include <utility>

namespace npci
{
namespace
{
constexpr const char* kFile = "jolt.json";
constexpr const char* kSeen = "actuation.jolt";

double clock_seconds()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

class JoltModule final : public Module, public Jolts
{
  public:
    bool load(Host& host) override
    {
        const Build& build = host.build();
        std::string missing;
        const auto place = [&](const char* name, std::uint32_t size, std::uint32_t& out) {
            const Field* const field = build.field(name);
            if (field && field->size == size)
                out = field->at;
            else if (missing.empty())
                missing = name;
        };
        place("client_entity.handle", 4, at_.handle);
        place("client_entity.model", 4, at_.model);
        place("client_entity.owner", 4, at_.owner);
        place("client_shot.hit", 8, at_.shot_hit);
        place("client_globals.curtime", 4, at_.curtime);
        place("client_jolt.active", 1, at_.active);
        place("client_jolt.model", 4, at_.clip_model);
        place("client_jolt.sequence", 4, at_.sequence);
        place("client_jolt.started", 4, at_.started);
        place("client_jolt.weight", 4, at_.weight);
        place("client_jolt.fade_in", 4, at_.fade_in);
        place("client_jolt.fade_out", 4, at_.fade_out);
        place("entity.team", 4, at_.team);
        const auto global = [&](const char* name, std::uint32_t& out) {
            if (!build.global(name, out) && missing.empty())
                missing = name;
        };
        global("client_entity_list", at_.list);
        global("client_globals_pointer", at_.globals);
        global("local_player", at_.local_player);
        std::int64_t bits = 0;
        if ((!build.size("client_entity_entry", at_.stride) || !build.value("handle.index_bits", bits)) &&
            missing.empty())
            missing = "the size of a client entity entry";
        if (!missing.empty() || !players_.load(build) || !host.entities() || !host.ticks())
        {
            plugin::warn("jolt: off, this game build lacks %s. Hits show when the server's clip arrives",
                         missing.empty() ? "players, entities or the server tick" : missing.c_str());
            return false;
        }
        index_mask_ = (1u << bits) - 1;
        host_ = &host;
        self_ = this;
        ScriptBridge* const bridge = service_of<ScriptBridge>(host, "script_bridge");
        if (!bridge || !bridge->each_frame([this] { picture(); }))
        {
            plugin::warn("jolt: off, it needs the frame of the script bridge");
            return false;
        }
        const bool bolts = host.subscribe("client_bolt_touch", reinterpret_cast<void*>(&on_bolt),
                                          reinterpret_cast<void**>(&bolt_));
        const bool bullets = host.subscribe("client_bullet_hit", reinterpret_cast<void*>(&on_bullet),
                                            reinterpret_cast<void**>(&bullet_));
        if (!bolts || !bullets)
            plugin::warn("jolt: shots that are %s show when the server knows of them",
                         bolts ? "traced" : bullets ? "bolts" : "traced or bolts");
        host.provide("jolts", static_cast<Jolts*>(this));
        return true;
    }

    void unload() override
    {
        table_.set({});
        table_.clear();
    }

    void configure(Host& host) override
    {
        std::string text_in;
        bool changed = false;
        if (!host.data(kFile, text_in, changed) || (!changed && configured_))
            return;
        Problems problems;
        JoltSettings read;
        const bool good = read_jolt_settings(text_in, read, problems);
        for (const std::string& problem : problems)
            plugin::warn("%s: %s", kFile, problem.c_str());
        if (!good)
        {
            plugin::warn("%s was not used%s", kFile, configured_ ? ". The previous settings stay" : "");
            return;
        }
        // A clip kept ready may be of another use now.
        for (const Handle npc : table_.known())
            table_.withdraw(npc);
        table_.set(read);
        use_ = read.enabled ? read.use : std::string();
        {
            const std::lock_guard<std::mutex> held(look_mutex_);
            look_ = read;
        }
        configured_ = true;
    }

    void level_start(Host&) override
    {
        table_.clear();
    }

    void removed(void* npc) override
    {
        if (npc)
            table_.forget(read<Handle>(npc, at_.handle));
    }

    void tick(Host& host, double now) override
    {
        const Actuation* const bodies = service_of<Actuation>(host, "actuation");
        for (const Handle npc : table_.known())
        {
            BodyFacts body;
            if (!bodies || !bodies->body(npc, body) || !body.alive)
                table_.forget(npc);
        }
        const double clock = clock_seconds();
        for (const JoltSeen& seen : table_.take_seen())
        {
            Event event;
            event.kind = kSeen;
            event.source = seen.npc;
            event.time = now;
            event.set("clip", seen.clip).set("by", seen.by_shot ? "shot" : "server");
            event.set("asked_ago_s", clock - seen.asked).set("seconds", seen.seconds);
            if (seen.moves_after >= 0)
                event.set("moves_after_s", seen.moves_after);
            if (seen.full_after >= 0)
                event.set("full_after_s", seen.full_after);
            host.kernel().publish(std::move(event));
        }
    }

    // Jolts
    const std::string& use() const override
    {
        return use_;
    }

    void ready(Handle npc, bool may) override
    {
        if (use_.empty() || local_player() == kNoHandle)
            return;
        if (!may)
        {
            table_.withdraw(npc);
            return;
        }
        const Actuation* const bodies = service_of<Actuation>(*host_, "actuation");
        const void* const player = host_->entity(local_player());
        BodyFacts body;
        if (!bodies || !player || !bodies->body(npc, body))
            return;
        const bool open = body.team != read<int>(player, at_.team); // his shots do nothing to his own side
        if (table_.waits(npc))
        {
            table_.open(npc, open);
            return;
        }
        Repertoire* const repertoire = service_of<Repertoire>(*host_, "repertoire");
        ClipAsk ask;
        ask.use = use_;
        ask.npc = npc;
        ClipPick pick;
        std::string why_not;
        if (!repertoire || !repertoire->pick(ask, pick, why_not) || !pick.layer || pick.parts.empty())
            return;
        JoltClip clip;
        clip.name = pick.parts.front().sequence;
        clip.number = bodies->clip_number(npc, clip.name);
        clip.seconds = pick.seconds;
        if (clip.number < 0 || clip.seconds <= 0)
            return;
        // It is the next he shows, so the use goes on to its other clips.
        repertoire->showed(pick);
        table_.offer(npc, clip, open);
    }

    double show(Handle npc) override
    {
        return use_.empty() || local_player() == kNoHandle ? 0 : table_.show(npc, clock_seconds());
    }

    bool alone() const override
    {
        const Handle local = local_player();
        const auto players = players_.all(host_->image());
        return local != kNoHandle && std::all_of(players.begin(), players.end(), [&](const void* player) {
                   return read<Handle>(player, at_.handle) == local;
               });
    }

  private:
    struct Places
    {
        std::uint32_t handle = 0, model = 0, owner = 0, shot_hit = 0, curtime = 0, team = 0;
        std::uint32_t active = 0, clip_model = 0, sequence = 0, started = 0, weight = 0, fade_in = 0, fade_out = 0;
        std::uint32_t list = 0, stride = 0, globals = 0, local_player = 0;
    };
    using BoltFn = std::uintptr_t (*)(void* bolt, void* other, void* trace);
    using BulletFn = std::uintptr_t (*)(void* shooter, void* shot, std::uintptr_t c, std::uintptr_t d, void* e, void* f);

    // Handles are the same on both sides. None on a dedicated server.
    Handle local_player() const
    {
        return read<Handle>(reinterpret_cast<const void*>(host_->image().base), at_.local_player);
    }

    void* client_of(Handle npc) const
    {
        const std::uintptr_t entry =
            host_->image().base + at_.list + static_cast<std::uintptr_t>(npc & index_mask_) * at_.stride;
        void* const body = read<void*>(reinterpret_cast<const void*>(entry), 0);
        return body && read<Handle>(body, at_.handle) == npc ? body : nullptr;
    }

    void landed(Handle shooter, const void* target)
    {
        if (target && shooter != kNoHandle && shooter == local_player())
            table_.landed(read<Handle>(target, at_.handle), clock_seconds());
    }

    static std::uintptr_t on_bolt(void* bolt, void* other, void* trace)
    {
        if (self_ && bolt && plugin::active())
            self_->landed(read<Handle>(bolt, self_->at_.owner), other);
        return bolt_(bolt, other, trace);
    }

    static std::uintptr_t on_bullet(void* shooter, void* shot, std::uintptr_t c, std::uintptr_t d, void* e, void* f)
    {
        if (self_ && shooter && shot && plugin::active())
        {
            // The record holds an interface of the body whose first function answers with the body. The game's own
            // function begins with the same call.
            void* const hit = read<void*>(shot, self_->at_.shot_hit);
            using BodyFn = void* (*)(void*);
            if (hit)
                self_->landed(read<Handle>(shooter, self_->at_.handle), read<BodyFn*>(hit, 0)[0](hit));
        }
        return bullet_(shooter, shot, c, d, e, f);
    }

    // On the thread that draws.
    void picture()
    {
        const void* const globals =
            read<const void*>(reinterpret_cast<const void*>(host_->image().base), at_.globals);
        if (!globals)
            return;
        const auto still = [this](Handle npc, int number) {
            const void* const body = client_of(npc);
            return body && read<unsigned char>(body, at_.active) != 0 && read<int>(body, at_.sequence) == number;
        };
        const std::vector<JoltStart> starts = table_.picture(clock_seconds(), still);
        if (starts.empty())
            return;
        JoltSettings look;
        {
            const std::lock_guard<std::mutex> held(look_mutex_);
            look = look_;
        }
        const auto now = read<float>(globals, at_.curtime);
        for (const JoltStart& start : starts)
        {
            // The server of this process has to know him too: a handle of an old game means nothing in the next.
            void* const body = host_->entity(start.npc) ? client_of(start.npc) : nullptr;
            if (!body)
            {
                table_.failed(start.npc);
                continue;
            }
            write(body, at_.active, static_cast<unsigned char>(0));
            write(body, at_.clip_model, read<int>(body, at_.model));
            write(body, at_.sequence, start.clip.number);
            write(body, at_.started, now);
            write(body, at_.weight, static_cast<float>(look.weight));
            write(body, at_.fade_in, static_cast<float>(look.fade_in_s));
            write(body, at_.fade_out, static_cast<float>(look.fade_out_s));
            write(body, at_.active, static_cast<unsigned char>(1));
        }
    }

    inline static JoltModule* self_ = nullptr;
    inline static BoltFn bolt_ = nullptr;
    inline static BulletFn bullet_ = nullptr;

    Host* host_ = nullptr;
    Places at_;
    PlayerList players_;
    std::uint32_t index_mask_ = 0;
    bool configured_ = false;
    std::string use_;
    JoltTable table_;
    std::mutex look_mutex_;
    JoltSettings look_;
};
} // namespace

Module* jolt_module()
{
    static JoltModule module;
    return &module;
}
} // namespace npci
