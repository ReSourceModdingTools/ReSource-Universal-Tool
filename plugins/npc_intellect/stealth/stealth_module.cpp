// Glue of the stealth module: it says who suspects nothing, who stands behind him and hands the offer to the script,
// which plays the game's execution. What the soldier hears and sees is the work of the senses and knowledge modules.
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "../actuation/actuation_api.hpp"
#include "../core/module.hpp"
#include "../knowledge/knowledge_api.hpp"
#include "../knowledge/script_entries.hpp"
#include "../member/member_api.hpp"
#include "../plugin.hpp"
#include "../script_bridge/script_bridge_api.hpp"
#include "../senses/senses_api.hpp"
#include "stealth_core.hpp"

namespace npci
{
namespace
{
constexpr const char* kFile = "stealth.json";
// Rows of script-bridge.json.
constexpr const char* kOfferTask = "stealth.offer";
constexpr const char* kWithdrawTask = "stealth.withdraw";
// What the script publishes.
constexpr const char* kBegan = "stealth.execution_began";
constexpr const char* kOver = "stealth.execution_over";

class StealthModule final : public Module, public StealthWorld
{
  public:
    bool load(Host& host) override
    {
        const auto field = [&](const char* name, std::uint32_t size, std::uint32_t& out) {
            const Field* const known = host.build().field(name);
            if (!known || known->size != size)
            {
                plugin::warn("stealth: bindings lack the field %s", name);
                return false;
            }
            out = known->at;
            return true;
        };
        const Build& build = host.build();
        if (!field("entity.handle", sizeof(Handle), handle_) || !field("entity.angles", sizeof(Vec3), angles_) ||
            !field("globals.max_clients", 4, max_clients_) || !field("player.connected", 4, connected_) ||
            !field("entity_entry.entity", 8, slot_))
            return false;
        if (!build.global("globals_pointer", globals_) || !build.global("entity_list", entity_list_) ||
            !build.size("entity_entry", stride_) || !build.value("player.disconnected", disconnected_))
        {
            plugin::warn("stealth: bindings do not say where the players are");
            return false;
        }
        if (!host.entities() || !host.ticks())
        {
            plugin::warn("stealth: this game build gives no entity handles or no server tick");
            return false;
        }
        host_ = &host;
        register_entries(host.registry());
        return true;
    }

    void configure(Host& host) override
    {
        std::string text_in;
        bool changed = false;
        if (!host.data(kFile, text_in, changed) || !changed)
            return;
        StealthSettings next;
        Problems problems;
        const bool good = read_stealth_settings(text_in, next, problems);
        for (const std::string& problem : problems)
            plugin::warn("%s: %s", kFile, problem.c_str());
        if (!good)
        {
            plugin::warn("%s cannot be used%s", kFile, configured_ ? ". The previous settings stay" : "");
            return;
        }
        core_.configure(std::move(next));
        configured_ = true;
        told_.clear();
    }

    void level_start(Host&) override
    {
        core_.clear();
        next_look_ = 0;
        told_.clear();
    }

    void removed(void* npc) override
    {
        if (npc)
            core_.gone(read<Handle>(npc, handle_));
    }

    void tick(Host& host, double now) override
    {
        if (!configured_ || now < next_look_)
            return;
        next_look_ = now + core_.settings().look;
        knowledge_ = service_of<Knowledge>(host, "knowledge");
        senses_ = service_of<Senses>(host, "senses");
        hands_ = service_of<Actuation>(host, "actuation");
        members_ = service_of<Members>(host, "member");
        script_ = service_of<ScriptBridge>(host, "script_bridge");
        if (!knowledge_ || !senses_ || !hands_ || !members_ || !script_)
        {
            once("stealth: needs the modules knowledge, senses, actuation, member and script_bridge, so nobody can be "
                 "executed from behind");
            return;
        }
        if (!script_->ready())
            return;
        if (!script_->can_run(kOfferTask) || !script_->can_run(kWithdrawTask))
        {
            once("stealth: the loaded scripts have no function for stealth.offer and stealth.withdraw, so nobody can "
                 "be executed from behind");
            return;
        }
        const std::vector<StealthPlayer> players = look_at_players();
        core_.tick(*this, players.empty() ? std::vector<StealthMan>{} : look_at_soldiers(), players, now);
    }

    void event(Host& host, const Event& said) override
    {
        if (said.kind == kBegan)
        {
            core_.began(said.source);
            if (Members* const members = service_of<Members>(host, "member"))
                members->take_body(said.source, host.time() + said.number("seconds"));
        }
        else if (said.kind == kOver)
        {
            core_.over(said.source);
            if (said.text("how") != "broken")
                return;
            if (Members* const members = service_of<Members>(host, "member"))
                members->take_body(said.source, 0);
            // He got away and knows very well who had him.
            Knowledge* const knowledge = service_of<Knowledge>(host, "knowledge");
            if (knowledge && !core_.settings().broken.empty())
                knowledge->note_stimulus(said.source, core_.settings().broken, said.position, 1);
        }
    }

    double noticed(Handle soldier, Handle player) const override
    {
        return senses_->sees(soldier, player) ? 1 : senses_->notice_progress(soldier, player);
    }

    bool offer(Handle soldier, Handle player) override
    {
        Event facts = about(soldier, player);
        facts.set("prompt", std::string_view(core_.settings().prompt));
        const std::string pairs = pairs_for(soldier, player);
        facts.set("pairs", std::string_view(pairs));
        ScriptValue refusal;
        if (script_->run(kOfferTask, facts, &refusal, nullptr) != ScriptStatus::done)
        {
            once("stealth: the script of stealth.offer did not run");
            return false;
        }
        if (!refusal.text.empty())
            once("stealth: no execution from behind: " + refusal.text);
        return refusal.text.empty();
    }

    // The pairs both models have, attacker and victim by turns, by the names these models give them.
    std::string pairs_for(Handle soldier, Handle player) const
    {
        const auto on_model = [&](Handle who, const std::string& clip) {
            Value args = Value::object(), found;
            args.set("who", Value::ent(who)).set("name", Value::str(clip));
            std::string error;
            return host_->registry().call("actuation.sequence", args, found, error) ? found.text : std::string();
        };
        std::string out;
        for (const ExecutionPair& pair : core_.settings().pairs)
        {
            const std::string attacker = on_model(player, pair.attacker);
            const std::string victim = attacker.empty() ? std::string() : on_model(soldier, pair.victim);
            if (!victim.empty())
                out += (out.empty() ? "" : " ") + attacker + " " + victim;
        }
        return out;
    }

    void withdraw(Handle soldier, Handle player) override
    {
        script_->run(kWithdrawTask, about(soldier, player), nullptr, nullptr);
    }

  private:
    static Event about(Handle soldier, Handle player)
    {
        Event facts;
        facts.source = soldier;
        facts.subject = player;
        return facts;
    }

    std::vector<StealthPlayer> look_at_players() const
    {
        std::vector<StealthPlayer> out;
        const auto* const base = reinterpret_cast<const unsigned char*>(host_->image().base);
        const void* const globals = read<const void*>(base, globals_);
        const int most = globals ? read<int>(globals, max_clients_) : 0;
        // Players hold the slots after the world, 1 for each client the game allows.
        for (int slot = 1; slot <= most; ++slot)
        {
            const std::size_t entry = entity_list_ + static_cast<std::size_t>(slot) * stride_;
            const void* const player = read<const void*>(base + entry, slot_);
            if (!player || read<int>(player, connected_) == static_cast<int>(disconnected_))
                continue;
            const Handle who = read<Handle>(player, handle_);
            BodyFacts body;
            if (hands_->body(who, body) && body.alive)
                out.push_back({who, body.origin, body.team});
        }
        return out;
    }

    std::vector<StealthMan> look_at_soldiers() const
    {
        std::vector<StealthMan> out;
        for (const Handle who : members_->all())
        {
            const void* const npc = host_->npc(who);
            BodyFacts body;
            if (!npc || !hands_->body(who, body) || !body.alive)
                continue;
            StealthMan man;
            man.who = who;
            man.at = body.origin;
            man.yaw = static_cast<double>(read<Vec3>(npc, angles_).y); // pitch, yaw, roll
            man.team = body.team;
            man.level = knowledge_->alert_of_member(who).level;
            // A script clip, sitting at a desk for example, is no hindrance: the script asks the game whether he can
            // be interrupted.
            man.free = body.enemy == kNoHandle && !body.traversing && !hands_->stood_down(who) &&
                       !hands_->led(who) && !hands_->riding(who);
            out.push_back(man);
        }
        return out;
    }

    void register_entries(Registry& registry)
    {
        using Kind = Value::Kind;
        using S = ScriptEntries;
        Problems problems;
        ScriptEntries add(registry, "stealth", &problems);
        const Param soldier = S::needs("source", Kind::entity, "the soldier");
        const Param player = S::needs("subject", Kind::entity, "the player behind him");
        add.query("offered", "Whether the player can execute the soldier from behind now",
                  {S::needs("soldier", Kind::entity), S::needs("player", Kind::entity)}, Kind::boolean,
                  [this](const Value& args, Value& out, std::string&) {
                      out = Value::flag(core_.offered(args.entity_or("soldier", kNoHandle),
                                                      args.entity_or("player", kNoHandle)));
                      return true;
                  });
        add.event(kBegan, "A player executes a soldier from behind",
                  {soldier, player, S::needs("seconds", Kind::number, "how long it takes")});
        add.event(kOver, "The execution ended. The position is where the player was, or the soldier without him",
                  {soldier, S::takes("subject", Kind::entity, "the player, when he is still there"),
                   S::needs("position", Kind::vector),
                   S::needs("how", Kind::text, "killed, or broken when the soldier got away")});
        for (const std::string& problem : problems)
            plugin::warn("stealth: %s", problem.c_str());
    }

    void once(const std::string& line)
    {
        if (told_.insert(line).second)
            plugin::log("%s", line.c_str());
    }

    Host* host_ = nullptr;
    std::uint32_t handle_ = 0, angles_ = 0;
    std::uint32_t globals_ = 0, max_clients_ = 0, entity_list_ = 0, stride_ = 0, slot_ = 0, connected_ = 0;
    std::int64_t disconnected_ = 0;
    StealthCore core_;
    bool configured_ = false;
    double next_look_ = 0;
    Knowledge* knowledge_ = nullptr;
    Senses* senses_ = nullptr;
    Actuation* hands_ = nullptr;
    Members* members_ = nullptr;
    ScriptBridge* script_ = nullptr;
    std::set<std::string> told_;
};
} // namespace

Module* stealth_module()
{
    static StealthModule module;
    return &module;
}
} // namespace npci
