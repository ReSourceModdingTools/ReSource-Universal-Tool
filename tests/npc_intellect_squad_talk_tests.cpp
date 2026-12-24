// Tests of the squad and comms modules of plugins/npc_intellect together, with the shipped data: who of a squad is
// heard in a fight. Each module alone can be right and the squad still sound like 1 man.
#include "../plugins/npc_intellect/comms/bus_core.hpp"
#include "../plugins/npc_intellect/comms/world_facts.hpp"
#include "../plugins/npc_intellect/data/settings_json.hpp"
#include "../plugins/npc_intellect/kernel/kernel.hpp"
#include "../plugins/npc_intellect/squad/coordinator_core.hpp"
#include "npc_intellect_tests.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace npci;
using npci_tests::check;

namespace
{
constexpr Handle kCaptain = 1;
constexpr Handle kEnemy = 1000;

std::string shipped_text(const char* file)
{
    std::string text_in;
    read_file(npci_tests::profile_folder() / file, text_in);
    return text_in;
}

// A place for everybody, 1 second away.
struct OpenGround final : SquadWorld
{
    bool place(const PlaceWish& wish, PlaceFound& out) override
    {
        out = PlaceFound{};
        out.position = wish.from + Vec3{200, 0, 0};
        out.resource = "spot:" + std::to_string(wish.who);
        out.travel = 1;
        out.exposed = 0.5;
        return true;
    }
    std::vector<Sector> sectors(SquadId) override
    {
        return {};
    }
};

// The game around the bus: everybody is near the player and has a mouth.
struct Ears final : BusWorld
{
    const Coordinator& squads;
    std::vector<Handle> men;
    SquadId squad = kNoSquad;
    std::map<Handle, int> lines;

    explicit Ears(const Coordinator& squads_in) : squads(squads_in)
    {
    }
    bool alive(Handle who) const override
    {
        return std::find(men.begin(), men.end(), who) != men.end();
    }
    std::vector<Handle> members(SquadId) const override
    {
        return men;
    }
    SquadId squad_of(Handle) const override
    {
        return squad;
    }
    Handle speaker(SpeakerRule rule, const Event& event) const override
    {
        if (rule == SpeakerRule::subject)
            return event.subject;
        return rule != SpeakerRule::leader && event.source != kNoHandle ? event.source : kCaptain;
    }
    Audience audience(Handle) const override
    {
        Audience out;
        out.heard = out.seen = true;
        return out;
    }
    bool mute(Handle) const override
    {
        return false;
    }
    double delay_scale(Handle) const override
    {
        return 1;
    }
    void add_facts(Event&) const override
    {
    }
    bool has_sound(const Take&) const override
    {
        return true;
    }
    bool play(Handle who, const Take&, bool, const std::vector<Taps::Receiver>&) override
    {
        ++lines[who];
        return true;
    }
    void stop(Handle) override
    {
    }
    bool in_voice_reach(Handle, Handle) const override
    {
        return true;
    }
    bool believed_place(const Event&, Vec3&) const override
    {
        return false;
    }
};

// Every voice has lines of every kind, as long as the recorded ones are on average.
Catalog catalog(const BusSettings& settings)
{
    Catalog out;
    for (int voice = 0; voice < 6; ++voice)
    {
        out.voices.push_back("voice " + std::to_string(voice));
        const auto add = [&](const std::string& kind) {
            for (int line = 0; line < 8; ++line)
            {
                Take take;
                take.line = kind + " " + std::to_string(line);
                take.event = out.voices.back() + " " + take.line;
                take.voice = voice;
                take.duration = kind_matches(kind, "acknowledge.") ? 1.2 : 2.2;
                take.kinds = {kind};
                out.takes.push_back(std::move(take));
            }
        };
        for (const auto& [kind, row] : settings.types)
            add(kind);
        add("acknowledge.plain");
        add("order.move");
    }
    return out;
}

// A captain and 3 privates who fight 1 enemy.
struct Fight
{
    Kernel kernel;
    Coordinator core{kernel};
    Bus bus{kernel};
    Ears ears{core};
    OpenGround ground;
    SquadPicture picture;
    double order_ends = 0;
    bool interrupted = false; // a private spoke into an order

    Fight(std::uint64_t seed, double seconds)
    {
        KernelSettings how;
        how.seed = seed;
        kernel.configure(how);
        SquadSettings squad_settings;
        BusSettings rows;
        CommsWorldSettings ignored;
        Problems problems;
        rapidjson::Document document;
        std::string error;
        read_squad_settings(shipped_text("npc-tactics.json"), squad_settings, problems);
        parse_json(shipped_text("comms.json"), document, error);
        read_bus(document, rows, problems);
        read_comms_world(document, ignored, problems);
        bus.configure(rows);
        bus.set_catalog(catalog(rows));
        double now = 1;
        kernel.watch("");
        kernel.listen([&](const Event& event) {
            bus.hear(ears, event, now);
            if (event.kind != "comm.voiced" || event.number("duration") <= 0)
                return;
            if (kind_matches(event.text("of"), "order."))
                order_ends = std::max(order_ends, now + event.number("duration"));
            else if (kind_matches(event.text("of"), "acknowledge."))
                interrupted = interrupted || now < order_ends;
        });
        kernel.begin_tick(now, -1, -1);
        core.configure(squad_settings);
        ears.squad = core.create(2, now);
        for (Handle who = kCaptain; who < kCaptain + 4; ++who)
        {
            const TraitRow* const row = squad_settings.tactics.row(who == kCaptain ? "captain" : "private");
            core.join(ears.squad, who, row ? *row : TraitRow{}, now);
            ears.men.push_back(who);
            bus.enlist(ears, who, ears.squad, who == kCaptain);
            MemberPicture man;
            man.who = who;
            man.position = {static_cast<float>(who) * 80.0f, 0, 0};
            man.facing = {1, 0, 0};
            man.weapon.magazine = 30;
            man.weapon.shots_per_second = 10;
            man.weapon.burst_shots = 8;
            man.weapon.burst_rest = 1;
            man.weapon.reach = 3000;
            man.weapon.close_damage = 20;
            man.weapon.suppresses = 1;
            man.cover = 0.8;
            man.sees_enemy = true;
            picture.members.push_back(man);
        }
        picture.world = {{"cov", 0.8}, {"rts", 3.0}, {"ang", 0.8}};
        EnemyPicture enemy;
        enemy.threat.who = kEnemy;
        enemy.threat.position = {1500, 0, 0};
        enemy.threat.certainty = 1;
        enemy.visible = true;
        picture.enemies = {enemy};
        picture.state = "combat";
        for (const double end = now + seconds; now < end; now += 0.05)
        {
            kernel.begin_tick(now, -1, -1);
            picture.enemies.front().threat.perceived = now;
            core.look(ears.squad, picture, ground, now);
            bus.update(ears, now);
            kernel.deliver(now);
            kernel.work();
        }
    }
    Fight(const Fight&) = delete;
    Fight& operator=(const Fight&) = delete;
};

void talk_tests()
{
    bool everybody = true, in_turn = true;
    for (std::uint64_t seed = 1; seed <= 10; ++seed)
    {
        const Fight fight(seed, 60);
        int captain = 0, privates = 0;
        for (const auto& [who, count] : fight.ears.lines)
            (who == kCaptain ? captain : privates) += count;
        everybody = everybody && captain > 0 && privates > 0;
        in_turn = in_turn && !fight.interrupted;
    }
    check(everybody, "talk: in every fight the captain and his privates are heard");
    check(in_turn, "talk: nobody answers an order that is still being said");
}

const npci_tests::Suite suite("squad talk", talk_tests);
} // namespace
