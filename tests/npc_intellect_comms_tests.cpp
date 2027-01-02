// Tests of plugins/npc_intellect/comms: what may be said, by whom and when, how it reaches the others, who can listen
// in, and what script reads, sets and calls of it.
#include "../plugins/npc_intellect/comms/bus_core.hpp"
#include "../plugins/npc_intellect/comms/comms_api.hpp"
#include "../plugins/npc_intellect/comms/comms_entries.hpp"
#include "../plugins/npc_intellect/comms/director_core.hpp"
#include "../plugins/npc_intellect/comms/voice_bank_core.hpp"
#include "../plugins/npc_intellect/comms/world_facts.hpp"
#include "../plugins/npc_intellect/data/settings_json.hpp"
#include "../plugins/npc_intellect/kernel/kernel.hpp"
#include "../plugins/npc_intellect/kernel/registry.hpp"
#include "npc_intellect_tests.hpp"

#include "vendor/rapidjson/stringbuffer.h"
#include "vendor/rapidjson/writer.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace npci;
using npci_tests::check;

namespace
{
constexpr Handle kLeader = 1;
constexpr Handle kSecond = 2;
constexpr Handle kThird = 3;
constexpr Handle kPlayer = 100;
constexpr Handle kOther = 101;
constexpr SquadId kSquad = 7;
constexpr double kStep = 0.05;

std::string shipped_text(const char* file)
{
    std::string text_in;
    read_file(npci_tests::profile_folder() / file, text_in);
    return text_in;
}

bool shipped(BusSettings& bus, CommsWorldSettings& world, Problems& problems)
{
    rapidjson::Document document;
    std::string error;
    if (!parse_json(shipped_text("comms.json"), document, error))
    {
        problems.push_back(error);
        return false;
    }
    const bool good_bus = read_bus(document, bus, problems);
    return read_comms_world(document, world, problems) && good_bus;
}

struct FakeWorld final : BusWorld
{
    struct Played
    {
        Handle speaker = kNoHandle;
        std::string event;
        bool aloud = false;
        std::vector<Handle> radio;
    };
    std::set<Handle> dead;
    std::map<Handle, SquadId> squads = {{kLeader, kSquad}, {kSecond, kSquad}, {kThird, kSquad}};
    std::vector<Vec3> players; // soldiers stand at the origin
    float earshot = 1000;
    bool silent = false; // nobody has a mouth
    bool calm = false;   // nobody suspects anything
    bool unaware = false; // the players do not know of the soldiers
    double awareness = 0;
    bool near_each_other = true;
    std::vector<Handle> stopped;
    std::vector<Played> played;

    bool alive(Handle who) const override
    {
        return who != kNoHandle && dead.count(who) == 0;
    }
    std::vector<Handle> members(SquadId squad) const override
    {
        std::vector<Handle> out;
        for (const auto& [who, his] : squads)
            if (his == squad && alive(who))
                out.push_back(who);
        return out;
    }
    SquadId squad_of(Handle who) const override
    {
        const auto known = squads.find(who);
        return known == squads.end() ? kNoSquad : known->second;
    }
    Handle speaker(SpeakerRule rule, const Event& event) const override
    {
        if (rule == SpeakerRule::subject)
            return event.subject;
        if (rule == SpeakerRule::source_only)
            return event.source;
        return rule == SpeakerRule::source && event.source != kNoHandle ? event.source : kLeader;
    }
    Audience audience(Handle) const override
    {
        Audience out;
        for (const Vec3& player : players)
            out.seen = out.heard = out.heard || length(player) <= earshot;
        out.unaware = unaware;
        out.awareness = awareness;
        return out;
    }
    bool mute(Handle) const override
    {
        return silent;
    }
    double delay_scale(Handle) const override
    {
        return 1;
    }
    void add_facts(Event& what) const override
    {
        what.set("calm", calm ? 1.0 : 0.0);
    }
    bool has_sound(const Take&) const override
    {
        return true;
    }
    bool play(Handle speaker_in, const Take& take, bool aloud, const std::vector<Taps::Receiver>& radio) override
    {
        Played row;
        row.speaker = speaker_in;
        row.event = take.event;
        row.aloud = aloud;
        for (const Taps::Receiver& listener : radio)
            row.radio.push_back(listener.player);
        played.push_back(std::move(row));
        return true;
    }
    void stop(Handle speaker_in) override
    {
        stopped.push_back(speaker_in);
    }
    bool in_voice_reach(Handle, Handle) const override
    {
        return near_each_other;
    }
    bool believed_place(const Event& what, Vec3& out) const override
    {
        out = {5, 6, 7};
        return what.subject != kNoHandle;
    }
};

Take take_of(const char* event, const char* line, int voice, const char* kind)
{
    Take take;
    take.event = event;
    take.line = line;
    take.voice = voice;
    take.duration = 1;
    take.kinds = {kind};
    return take;
}

// 3 voices that each know 4 lines of the kinds the tests use.
Catalog catalog()
{
    Catalog out;
    out.voices = {"first", "second", "third"};
    for (int voice = 0; voice < 3; ++voice)
        for (const char* const kind : {"order.hold", "order.fall_back", "morale.rally_call"})
            for (int line = 0; line < 4; ++line)
            {
                const std::string words = std::string(kind) + " " + std::to_string(line);
                const std::string event = out.voices[static_cast<std::size_t>(voice)] + " " + words;
                out.takes.push_back(take_of(event.c_str(), words.c_str(), voice, kind));
            }
    return out;
}

struct Heard
{
    double time = 0;
    Event event;
};

struct Stage
{
    Kernel kernel;
    Bus bus{kernel};
    FakeWorld world;
    std::vector<Heard> heard;
    double now = 1;

    explicit Stage(std::uint64_t seed = 5)
    {
        KernelSettings settings;
        settings.seed = seed;
        kernel.configure(settings);
        kernel.listen([this](const Event& event) { heard.push_back({now, event}); });
        BusSettings rows;
        CommsWorldSettings ignored;
        Problems problems;
        shipped(rows, ignored, problems);
        // Whether a squad notices a tap is luck. Tests that want it ask for it.
        for (TapKind& kind : rows.taps.kinds)
            kind.notice_chance = 0;
        bus.configure(std::move(rows));
        bus.director.configure(catalog());
        world.players = {{10, 0, 0}};
        for (const Handle who : {kLeader, kSecond, kThird})
            bus.enlist(world, who, kSquad, who == kLeader);
    }
    Stage(const Stage&) = delete;
    Stage& operator=(const Stage&) = delete;

    void run(double seconds)
    {
        for (const double end = now + seconds; now < end; now += kStep)
        {
            kernel.begin_tick(now, -1, -1);
            bus.taps.update(now, [](const TapView&) { return near_sight(); });
            bus.update(world, now);
            for (Event& event : bus.taps.take_events())
                kernel.publish(std::move(event));
            kernel.deliver(now);
        }
    }
    CommId say(const char* kind, Handle source)
    {
        CommRequest request;
        request.what.kind = kind;
        request.what.source = source;
        request.what.squad = world.squad_of(source);
        return bus.say(world, request, now);
    }
    std::vector<Heard> all(std::string_view kind) const
    {
        std::vector<Heard> out;
        for (const Heard& row : heard)
            if (row.event.kind == kind)
                out.push_back(row);
        return out;
    }
    static TapSight near_sight()
    {
        TapSight sight;
        sight.player_alive = true;
        sight.carrier_there = true;
        sight.distance = 10;
        sight.enemies = true;
        return sight;
    }
    std::string tap(const char* kind, Handle carrier, const TapSight& sight = near_sight())
    {
        TapRequest request;
        request.kind = kind;
        request.player = kPlayer;
        request.squad = kSquad;
        request.carrier = carrier;
        return bus.taps.start(request, sight, now, kernel.stream("test"));
    }
};

void shipped_tests()
{
    BusSettings bus;
    CommsWorldSettings world;
    Problems problems;
    check(shipped(bus, world, problems) && problems.empty(), "comms: the shipped comms.json loads without a problem");
    check(!bus.types.empty() && !bus.listens.empty() && !world.catalog.empty() && world.earshot > 0 && world.voice_range > 0,
          "comms: the shipped comms.json fills every part");
    bool leads_somewhere = true;
    for (const ListenRow& row : bus.listens)
    {
        // The event names the kind.
        if (row.say.empty() && !row.say_from.empty())
            continue;
        const std::string kind = row.say.empty() ? row.event : row.say;
        const std::string head = kind.substr(0, kind.find('.'));
        leads_somewhere = leads_somewhere && (bus.types.count(kind) > 0 || bus.types.count(head) > 0);
    }
    check(leads_somewhere, "comms: every event the shipped data listens to has a kind of message");
    bool triggers = false, objects = false, bodies = false, alive = false;
    for (const TapKind& kind : bus.taps.kinds)
    {
        triggers = triggers || !kind.by_events.empty();
        objects = objects || kind.carrier == TapCarrier::object;
        bodies = bodies || kind.carrier == TapCarrier::dead;
        alive = alive || (kind.carrier == TapCarrier::alive && kind.by_use);
    }
    check(bus.taps.kinds.size() == 5 && triggers && objects && bodies && alive,
          "comms: the shipped data has the 4 ways to tap and 1 to jam");

    rapidjson::Document rules;
    std::string error;
    check(parse_json(shipped_text("voice-rules.json"), rules, error),
          "comms: the shipped voice-rules.json is readable");
    const Json* const cast = member(rules, "cast");
    const Json* const equal = cast ? member(*cast, "equal") : nullptr;
    check(equal && texts(*equal, "silent_sources") == std::vector<std::string>{"0"},
          "comms: the voice rules cast no placeholder sounds");
}

void catalog_tests()
{
    Catalog out;
    Problems problems;
    const char* const good = R"({"format": "npc-intellect-voice-catalog-v1", "voices": ["a"],
        "claims": [{"fact": "flanking", "min": 1}],
        "takes": [{"event": "e1", "voice": 0, "line": "l1", "duration": 1.5, "kinds": ["order.hold"], "claims": [0]},
                  {"event": "e2", "voice": 0, "line": "l2", "duration": 0, "kinds": ["order.hold"], "claims": []},
                  {"event": "e3", "voice": 4, "line": "l3", "duration": 1, "kinds": ["order.hold"], "claims": []},
                  {"event": "e4", "voice": 0, "line": "l4", "duration": 1, "kinds": ["order.hold"], "claims": [9]}]})";
    check(read_catalog(good, out, problems) && out.takes.size() == 1 && out.takes.front().event == "e1",
          "comms: a take without a length, a known voice or a readable claim is left out");
    check(problems.size() == 3, "comms: each take that is left out is reported");
    problems.clear();
    check(out.steps.empty(), "comms: a catalog without footsteps leaves those of the game");
    const char* const steps = R"({"format": "npc-intellect-voice-catalog-v1", "voices": [], "takes": [],
        "steps": [{"type": "a", "name": "b", "event": "b_jog_default_3p"}, {"type": "c", "name": ""}]})";
    check(read_catalog(steps, out, problems) && out.steps.size() == 1 && out.steps.front().type == "a" &&
              out.steps.front().name == "b" && problems.size() == 1,
          "comms: footsteps without a name or a sound are left out and reported");
    problems.clear();
    check(!read_catalog("{}", out, problems) && !problems.empty(), "comms: a file of another format is no catalog");
}

void truth_tests()
{
    Stage stage;
    Catalog lines;
    lines.voices = {"only"};
    lines.takes = {take_of("flank line", "flank", 0, "order.hold")};
    LineClaim claim;
    claim.fact = "flanking";
    claim.has_min = true;
    claim.min = 1;
    lines.takes.front().claims = {claim};
    stage.bus.director.clear();
    stage.bus.director.configure(lines);

    stage.say("order.hold", kLeader);
    stage.run(5);
    check(stage.world.played.empty(), "comms: a line is not played when nobody knows whether its claim is true");
    CommRequest request;
    request.what.kind = "order.hold";
    request.what.source = kLeader;
    request.what.squad = kSquad;
    request.what.set("flanking", 0.0);
    stage.bus.say(stage.world, request, stage.now);
    stage.run(5);
    check(stage.world.played.empty(), "comms: a line is not played when its claim is false");
    check(!stage.bus.query(stage.world, request.what).available, "comms: the question about it says so before");
    request.what.set("flanking", 1.0);
    check(stage.bus.query(stage.world, request.what).available, "comms: a true claim makes the line available");
    // The sign he gave instead counts as said, so he waits until he may say it again.
    stage.run(30);
    stage.bus.say(stage.world, request, stage.now);
    stage.run(5);
    check(stage.world.played.size() == 1, "comms: the line is played when its claim is true");
}

void order_tests()
{
    Stage stage;
    check(stage.say("order.hold", kLeader) != 0, "comms: an order is taken");
    check(stage.say("no_such_kind", kLeader) == 0, "comms: a kind the data does not have is refused");
    stage.run(6);
    const std::vector<Heard> voiced = stage.all("comm.voiced"), obeyed = stage.all("comm.obey");
    check(!voiced.empty() && voiced.front().event.text("result") == "played" && stage.world.played.size() == 1 &&
              stage.world.played.front().aloud,
          "comms: an order is voiced");
    bool later = obeyed.size() == 2;
    for (const Heard& row : obeyed)
    {
        // 1 second of speech and at least the shortest reaction of the shipped data.
        later = later && row.time >= voiced.front().time + 1.25 - 2 * kStep && row.event.subject != kLeader;
    }
    check(later, "comms: each other member acts on it, after the words and a human delay");

    Stage dying;
    dying.say("order.hold", kLeader);
    dying.run(0.3);
    dying.world.dead.insert(kLeader);
    dying.run(5);
    check(dying.all("comm.obey").empty() && !dying.all("comm.lost").empty(),
          "comms: nobody obeys an order whose speaker died while saying it");

    Stage silent;
    silent.world.silent = true;
    silent.say("order.hold", kLeader);
    silent.run(5);
    const std::vector<Heard> shown = silent.all("comm.gesture");
    check(silent.world.played.empty() && shown.size() == 1 && !shown.front().event.text("gesture").empty(),
          "comms: without a voice there is a hand signal");
    check(silent.all("comm.obey").size() == 2, "comms: an order that is only shown is obeyed too");

    Stage at_ease;
    at_ease.world.calm = true;
    at_ease.say("order.guard", kLeader);
    at_ease.say("acknowledge.moving", kSecond);
    at_ease.run(5);
    check(at_ease.world.played.empty() && at_ease.all("comm.obey").size() == 2,
          "comms: soldiers who suspect nothing guard and walk without calling it out, and still obey");

    Stage taken_back;
    const CommId id = taken_back.say("order.hold", kLeader);
    check(taken_back.bus.cancel(id) && !taken_back.bus.cancel(id), "comms: a message is taken back once");
    taken_back.run(3);
    check(taken_back.all("comm.voiced").empty(), "comms: a message that was taken back is not said");
}

// The reply of another module comes before the words it answers have been said.
void reply_tests()
{
    const auto send = [](Stage& stage, const char* kind, Handle from, Handle to, double id, double count) {
        Event event;
        event.kind = kind;
        event.source = from;
        event.subject = to;
        event.squad = kSquad;
        event.set("id", id).set("news", 1.0);
        if (count > 0)
            event.set("count", count);
        stage.bus.hear(stage.world, event, stage.now);
    };
    const auto long_lines = [](Stage& stage) {
        Catalog lines = catalog();
        for (int voice = 0; voice < 3; ++voice)
            for (int i = 0; i < 4; ++i)
            {
                const std::string words = "yes " + std::to_string(i);
                lines.takes.push_back(
                    take_of((std::to_string(voice) + words).c_str(), words.c_str(), voice, "acknowledge.plain"));
            }
        for (Take& take : lines.takes)
            if (kind_matches(take.kinds.front(), "order."))
                take.duration = 2 * stage.bus.type("acknowledge")->expires;
        stage.bus.set_catalog(lines);
    };
    Stage stage;
    long_lines(stage);
    send(stage, "order.hold", kLeader, kSecond, 5, 2);
    stage.run(0.5);
    send(stage, "acknowledge.plain", kThird, kLeader, 6, 0);
    stage.run(stage.bus.type("acknowledge")->expires + 1);
    check(stage.world.played.size() == 1 && stage.all("comm.lost").empty(),
          "comms: a reply waits for the end of the words it answers, however long they are");
    stage.run(5);
    check(stage.world.played.size() == 2 && stage.world.played.back().speaker == kThird,
          "comms: and is said after them");

    Stage other;
    long_lines(other);
    send(other, "order.hold", kLeader, kSecond, 5, 2);
    other.run(0.5);
    send(other, "acknowledge.plain", kThird, kLeader, 7, 0);
    other.run(other.bus.type("acknowledge")->expires + 1);
    check(other.world.played.size() == 2 && other.world.played.back().speaker == kThird &&
              other.all("comm.lost").empty(),
          "comms: the reply to another order is said while this 1 is still being said");
}

void voice_tests()
{
    Stage stage;
    const int voice = stage.bus.director.voice_of(kSecond);
    stage.bus.enlist(stage.world, kSecond, kSquad, false);
    stage.bus.enlist(stage.world, kSecond, kSquad + 1, true);
    check(voice >= 0 && stage.bus.director.voice_of(kSecond) == voice,
          "comms: a soldier keeps his voice, also in another squad");

    Director director;
    director.configure(catalog());
    Kernel kernel;
    Random& random = kernel.stream("test");
    const int captain = director.cast(20, kSquad, true, random);
    bool distinct = captain >= 0;
    for (Handle who = 21; who < 29; ++who)
        distinct = distinct && director.cast(who, kSquad, false, random) != captain;
    check(distinct, "comms: nobody in the squad shares the voice of its leader");
    check(director.assign(21, captain) && director.voice_of(21) == captain && !director.assign(21, 3),
          "comms: a voice can be assigned when the catalog has it");
    const std::string& first = director.catalog().voices.front();
    check(director.cast(40, kSquad, false, random, "nobody") < 0 && director.voice_of(40) < 0,
          "comms: who has a voice of his own that the catalog lacks stays silent");
    check(director.cast(41, kSquad, false, random, first) == 0 && director.cast(42, kSquad, false, random, first) == 0,
          "comms: who has a voice of his own gets no other");
}

void arbiter_tests()
{
    Stage stage;
    stage.say("order.hold", kLeader);
    stage.say("order.fall_back", kSecond);
    stage.say("morale.rally_call", kThird);
    stage.run(kStep / 2);
    check(stage.world.played.size() == 1, "comms: only 1 of a squad speaks at a time");
    check(stage.world.played.front().speaker == kSecond, "comms: the most urgent message goes first");
    check(stage.bus.net_busy(kSquad, stage.now) && stage.bus.messages().size() == 3,
          "comms: the others wait for the net");
    stage.run(6);
    double free = 0;
    bool apart = true;
    std::size_t spoken = 0;
    for (const Heard& row : stage.all("comm.voiced"))
    {
        if (row.event.text("result") != "played")
            continue;
        apart = apart && row.time >= free - kStep;
        free = row.time + row.event.number("duration");
        ++spoken;
    }
    check(apart && spoken >= 2, "comms: the next one starts when the net is free");
}

void bag_tests()
{
    Director director;
    director.configure(catalog());
    Kernel kernel;
    Random& random = kernel.stream("test");
    director.cast(kLeader, kSquad, true, random);
    const Event facts{};
    std::vector<std::string> lines;
    for (int i = 0; i < 12; ++i)
    {
        const Choice choice = director.pick(kLeader, kSquad, {"order.hold"}, facts, nullptr, random);
        lines.push_back(choice.take ? choice.take->line : std::string());
    }
    check(std::set<std::string>(lines.begin(), lines.begin() + 4).size() == 4,
          "comms: no line comes twice before all were used");
    bool repeated = false;
    for (std::size_t i = 1; i < lines.size(); ++i)
        repeated = repeated || lines[i] == lines[i - 1];
    check(!repeated, "comms: a line never follows itself");
}

std::vector<std::string> replay(std::uint64_t seed)
{
    Stage stage(seed);
    for (int round = 0; round < 6; ++round)
    {
        stage.say("order.hold", kLeader);
        stage.say("order.fall_back", kSecond);
        stage.run(8);
    }
    std::vector<std::string> out;
    for (const FakeWorld::Played& row : stage.world.played)
        out.push_back(row.event);
    for (const Heard& row : stage.all("comm.obey"))
        out.push_back(std::to_string(row.event.subject) + " " + std::to_string(row.time));
    return out;
}

void replay_tests()
{
    const std::vector<std::string> once = replay(11);
    check(!once.empty() && once == replay(11), "comms: the same seed gives the same lines and delays");
}

void listening_tests()
{
    Stage far_away;
    far_away.world.players = {{50000, 0, 0}};
    far_away.say("order.hold", kLeader);
    far_away.run(5);
    check(far_away.world.played.empty() && far_away.all("comm.obey").size() == 2,
          "comms: out of earshot nothing is played, and the order still arrives");

    Stage tapped;
    tapped.world.players = {{50000, 0, 0}};
    check(!tapped.tap("hack_radio", kLeader).empty(), "comms: a squad without a radio cannot be hacked");
    tapped.bus.taps.set_carrier(kLeader, kSquad, true);
    TapSight sight = Stage::near_sight();
    sight.distance = 5000;
    check(!tapped.tap("hack_radio", kLeader, sight).empty(), "comms: a tap needs the player near the carrier");
    sight = Stage::near_sight();
    sight.enemies = false;
    check(!tapped.tap("hack_radio", kLeader, sight).empty(), "comms: a player does not tap his own side");
    check(tapped.tap("hack_radio", kLeader).empty() && tapped.bus.taps.tapped_by(kSquad, kPlayer) &&
              !tapped.bus.taps.tapped_by(kSquad, kOther),
          "comms: a tap belongs to 1 player");
    tapped.say("order.hold", kLeader);
    tapped.run(5);
    check(tapped.world.played.size() == 1 && !tapped.world.played.front().aloud &&
              tapped.world.played.front().radio == std::vector<Handle>{kPlayer},
          "comms: a tapped order goes to the player who taps and to nobody else");
    check(tapped.all("tap.heard").size() == 1, "comms: script is told what he heard");
    tapped.say("morale.rally_call", kLeader);
    tapped.run(5);
    check(tapped.world.played.size() == 1, "comms: a tap passes on only the kinds its row lists");
    tapped.run(60);
    const std::vector<Heard> ended = tapped.all("tap.stopped");
    check(ended.size() == 1 && !ended.front().event.text("reason").empty() && !tapped.bus.taps.tapped(kSquad),
          "comms: a tap ends when its time is up");

    Stage fallen;
    check(!fallen.tap("dead_radio", kLeader, TapSight{}).empty(), "comms: no radio lies there while its carrier lives");
    fallen.bus.taps.set_carrier(kLeader, kSquad, true);
    fallen.bus.taps.died(kLeader, {1, 2, 3}, fallen.now);
    check(fallen.bus.taps.fallen().size() == 1 && !fallen.bus.taps.has_radio(kSquad),
          "comms: a carrier's radio stays where he fell");
    check(fallen.tap("dead_radio", kLeader).empty(), "comms: a fallen radio can be tapped");
    check(fallen.tap("leech_spectre", kThird).empty(), "comms: a machine that was taken over can be tapped");
    check(fallen.tap("comms_object", 500).empty() && fallen.bus.taps.views().size() == 1,
          "comms: a new tap of the same net takes the place of the old one");

    Stage noticed;
    BusSettings rows = noticed.bus.settings();
    for (TapKind& kind : rows.taps.kinds)
        kind.notice_chance = 1;
    noticed.bus.configure(std::move(rows));
    noticed.bus.taps.set_carrier(kLeader, kSquad, true);
    noticed.tap("hack_radio", kLeader);
    noticed.run(30);
    check(noticed.all("tap.noticed").size() == 1 && !noticed.bus.taps.tapped(kSquad),
          "comms: a squad that notices a tap ends it");
}

void event_tests()
{
    Stage stage;
    Event event;
    event.kind = "alert.changed";
    event.source = kLeader;
    event.squad = kSquad;
    event.set("level", std::string_view("relaxed"));
    check(stage.bus.hear(stage.world, event, stage.now) == 0, "comms: an event no row fits says nothing");
    event.set("level", std::string_view("suspicious"));
    const CommId id = stage.bus.hear(stage.world, event, stage.now);
    const std::vector<CommView> messages = stage.bus.messages();
    check(id != 0 && messages.size() == 1 && messages.front().kind == "alert.suspicious",
          "comms: an event of another module becomes a message");
    event.kind = "comm.voiced";
    check(stage.bus.hear(stage.world, event, stage.now) == 0, "comms: the bus does not answer itself");
}

// The kinds the voice rules know, and 1 take of each with every claim of the rules, as the catalog tool writes them.
std::set<std::string> voiced_kinds(std::string& catalog_text)
{
    std::set<std::string> kinds;
    rapidjson::Document rules;
    std::string error;
    if (!parse_json(shipped_text("voice-rules.json"), rules, error))
        return kinds;
    rapidjson::StringBuffer out;
    rapidjson::Writer<rapidjson::StringBuffer> writer(out);
    writer.StartObject();
    writer.Key("format");
    writer.String("npc-intellect-voice-catalog-v1");
    writer.Key("voices");
    writer.StartArray();
    writer.String("a");
    writer.EndArray();
    int claim_count = 0;
    writer.Key("claims");
    writer.StartArray();
    if (const Json* const claims = member(rules, "claims"); claims && claims->IsArray())
        for (const Json& row : claims->GetArray())
            if (const Json* const claim = member(row, "claim"))
            {
                claim->Accept(writer);
                ++claim_count;
            }
    writer.EndArray();
    writer.Key("takes");
    writer.StartArray();
    if (const Json* const rows = member(rules, "kinds"); rows && rows->IsArray())
        for (const Json& row : rows->GetArray())
        {
            std::string kind;
            if (!text(row, "kind", kind) || texts(row, "words").empty())
                continue;
            kinds.insert(kind);
            writer.StartObject();
            writer.Key("event");
            writer.String(("event of " + kind).c_str());
            writer.Key("voice");
            writer.Int(0);
            writer.Key("line");
            writer.String(kind.c_str());
            writer.Key("duration");
            writer.Double(1.5);
            writer.Key("kinds");
            writer.StartArray();
            writer.String(kind.c_str());
            writer.EndArray();
            writer.Key("claims");
            writer.StartArray();
            for (int claim = 0; claim < claim_count; ++claim)
                writer.Int(claim);
            writer.EndArray();
            writer.EndObject();
        }
    writer.EndArray();
    writer.EndObject();
    catalog_text = out.GetString();
    return kinds;
}

void wiring_tests()
{
    std::string catalog_text;
    const std::set<std::string> voiced = voiced_kinds(catalog_text);
    Catalog lines;
    Problems problems;
    check(!voiced.empty() && read_catalog(catalog_text, lines, problems) && problems.empty(),
          "comms: the catalog can hold a line of every voice rule with every claim");
    std::set<std::string> held;
    for (const Take& take : lines.takes)
        held.insert(take.kinds.begin(), take.kinds.end());
    check(held == voiced, "comms: no voice rule loses its lines in the catalog");
    Stage known;
    for (const std::string& kind : voiced)
    {
        const std::string title = "comms: the voice rule has a kind of message: " + kind;
        check(known.bus.type(kind) != nullptr, title.c_str());
    }

    const auto event_of = [](const char* kind) {
        Event event;
        event.kind = kind;
        event.source = kSecond;
        event.subject = kThird;
        event.squad = kSquad;
        return event;
    };
    for (const char* const kind :
         {"player_action.reload", "player_action.hurt", "player_action.cloak", "player_action.fast_movement",
          "player_action.kill", "player_action.damage_dealt", "player_action.weapon_switch", "player_action.slide",
          "player_action.phase", "player_action.ability_displacement", "player_action.cover_high",
          "player_action.cover_low", "player_action.peek_left", "player_action.peek_right",
          "player_action.absorbed_damage", "player_action.heavy_weapon", "player_action.titan_size",
          "player_action.ability_area", "player_action.ability_smoke", "morale.emboldened",
          "knowledge.shield_broken", "knowledge.healing",
          "order.flank.left", "order.regroup", "acknowledge.moving", "acknowledge.cover", "cannot_comply.pinned",
          "cannot_comply.too_dangerous", "cannot_comply.no_safe_route", "morale.shaken", "morale.panic",
          "morale.withdrawing", "morale.rallied", "morale.rally_call", "casualty.down", "casualty.leader_down",
          "casualty.last_survivor", "succession.taking_command", "backup.request", "backup.committed",
          "backup.arriving", "backup.arrived", "backup.no_answer", "backup.commitment_failed",
          "regroup.link_up_call", "regroup.link_up_answer", "regroup.merged", "warning.machine_turned",
          "warning.melee", "warning.grenade", "squad.fire_gap", "taking_fire.pinned", "status.moving",
          "status.pinned", "squad.gap_covered", "member.out_of_ammo", "member.exploits", "squad.exploits",
          "squad.assist", "member.cowers", "ordnance.scan", "ordnance.smoke", "soldier.disoriented",
          "soldier.tripped", "soldier.ride_started", "soldier.killed_unarmed", "remains.found", "comms.jammed",
          "comms.restored", "backup.call_started", "backup.granted", "backup.refused", "soldier.downed",
          "soldier.bled_out", "soldier.stimmed"})
    {
        Stage stage;
        const std::string title = std::string("comms: soldiers say or show ") + kind;
        const CommId id = stage.bus.hear(stage.world, event_of(kind), stage.now);
        const std::vector<CommView> messages = stage.bus.messages();
        const CommType* const row = messages.empty() ? nullptr : stage.bus.type(messages.front().kind);
        bool carried = row && (!row->gestures.empty() || voiced.count(messages.front().kind) > 0 ||
                               voiced.count(row->kind) > 0);
        if (row)
            for (const std::string& other : row->instead)
                carried = carried || voiced.count(other) > 0;
        check(id != 0 && carried, title.c_str());
    }
    for (const char* const kind : {"morale.breaking", "morale.steady", "regroup.failed", "squad.created",
                                   "squad.collapse", "squad.plan", "team.phase", "outfit.assigned",
                                   "member.synced_melee", "soldier.recovered", "soldier.hurt_by",
                                   "soldier.ride_ended", "opponent.vulnerable", "opponent.recovered",
                                   "comms.banter"})
    {
        Stage stage;
        const std::string title = std::string("comms: soldiers keep silent about ") + kind;
        check(stage.bus.hear(stage.world, event_of(kind), stage.now) == 0, title.c_str());
    }

    // The machine that comes to help has no voice: the leader of the squad it helps tells of it.
    Stage stage;
    Event event = event_of("backup.arrived");
    event.source = kOther;
    stage.bus.hear(stage.world, event, stage.now);
    stage.run(8);
    const std::vector<Heard> shown = stage.all("comm.gesture");
    check(shown.size() == 1 && shown.front().event.source == kLeader && shown.front().event.subject == kOther,
          "comms: the leader tells who came to help");
    event.kind = "backup.committed";
    event.source = kNoHandle;
    check(stage.bus.hear(stage.world, event, stage.now) == 0, "comms: nobody promises help in the name of another");
}

// A claim about a class can only come true when it uses the names the game gives its AI classes.
void class_tests()
{
    // The body types of the game's AI settings, and the 2 words comms itself gives a player and a friendly machine.
    const std::set<std::string> known = {
        "human", "marvin", "titan", "titan_buddy", "flyingdrone", "frag_drone", "spectre", "stalker",
        "stalker_crawling", "turret", "small_turret", "vehicle", "prowler", "goliath", "super_spectre", "pilot",
        "soldier_infected", "spider", "dummie", "other", "player", "mechanical"};
    rapidjson::Document rules;
    std::string error;
    check(parse_json(shipped_text("voice-rules.json"), rules, error), "comms: the claims can be read");
    std::set<std::string> used;
    bool crawling = true;
    if (const Json* const claims = member(rules, "claims"); claims && claims->IsArray())
        for (const Json& row : claims->GetArray())
        {
            std::string fact;
            const Json* const claim = member(row, "claim");
            if (!claim || !text(*claim, "fact", fact) || fact != "subject_class")
                continue;
            const std::vector<std::string> names = texts(*claim, "is");
            used.insert(names.begin(), names.end());
            const auto has = [&names](const char* name) {
                return std::find(names.begin(), names.end(), name) != names.end();
            };
            crawling = crawling && has("stalker") == has("stalker_crawling");
        }
    check(!used.empty(), "comms: some lines claim a class");
    for (const std::string& name : used)
    {
        const std::string title = "comms: the game has the class a line claims: " + name;
        check(known.count(name) > 0, title.c_str());
    }
    check(crawling, "comms: what is said of a stalker is said of a crawling one");

    Stage stage;
    Catalog lines;
    lines.voices = {"only"};
    lines.takes = {take_of("hacked spectre", "hacked", 0, "warning.machine_turned")};
    LineClaim claim;
    claim.fact = "subject_class";
    claim.is = {"spectre"};
    lines.takes.front().claims = {claim};
    stage.bus.director.clear();
    stage.bus.director.configure(lines);
    // A question gives nobody a voice, and emptying the director took his.
    stage.bus.enlist(stage.world, kLeader, kSquad, true);
    check(stage.bus.director.voice_of(kLeader) == 0, "comms: the one who warns has a voice");
    CommRequest request;
    request.what.kind = "warning.machine_turned";
    request.what.source = kLeader;
    request.what.squad = kSquad;
    request.what.set("subject_class", std::string_view("super_spectre"));
    check(!stage.bus.query(stage.world, request.what).available, "comms: a line about a spectre is not for a reaper");
    request.what.set("subject_class", std::string_view("spectre"));
    check(stage.bus.query(stage.world, request.what).available, "comms: a hacked spectre is called out");
}

void place_tests()
{
    BusSettings ignored;
    CommsWorldSettings world;
    Problems problems;
    shipped(ignored, world, problems);
    SpeakerView view;
    view.aim = {1, 0, 0};
    view.there = {1000, 0, 500};
    view.velocity = {400, 0, 0};
    view.has_place = view.has_velocity = true;
    Event event;
    event.set("target_fast", 0.0);
    place_facts(view, world, event);
    check(event.text("bearing") == "ahead" && event.text("bearing_height") == "above" &&
              event.number("target_moving") > 0,
          "comms: a speaker knows where somebody is from where he stands");
    check(event.number("target_fast", -1) == 0, "comms: what the event says itself is not replaced");
    check(bearing({1, 0, 0}, {-1, 0, 0}, world.ahead_dot) == "behind" &&
              bearing({1, 0, 0}, {0, 1, 0}, world.ahead_dot) == "side" &&
              bearing({}, {0, 1, 0}, world.ahead_dot).empty(),
          "comms: a direction is ahead, behind, at the side or unknown");
    Event unknown;
    place_facts(SpeakerView{}, world, unknown);
    check(unknown.numbers.empty() && unknown.texts.empty(), "comms: an unknown place gives no facts");
}

// Another catalog is loaded while soldiers live: nobody loses his voice, and a leader keeps 1 of his own.
void reload_tests()
{
    Stage stage;
    Director& director = stage.bus.director;
    Catalog other = catalog();
    other.voices = {"fourth", "fifth", "sixth"};
    stage.bus.set_catalog(other);
    const auto all_speak = [&director] {
        const int captain = director.voice_of(kLeader);
        return captain >= 0 && director.voice_of(kSecond) >= 0 && director.voice_of(kThird) >= 0 &&
               director.voice_of(kSecond) != captain && director.voice_of(kThird) != captain;
    };
    check(all_speak(), "comms: after a reload with other voices every soldier has 1 at once");
    Event order;
    order.kind = "order.hold";
    order.source = kLeader;
    order.squad = kSquad;
    check(stage.bus.query(stage.world, order).available, "comms: he can speak right after the reload");
    const int before = director.voice_of(kSecond);
    stage.bus.set_catalog(other);
    check(director.voice_of(kSecond) == before, "comms: the same list of voices changes nobody's voice");
    stage.bus.set_catalog({});
    check(director.voice_of(kLeader) < 0, "comms: without a catalog nobody has a voice");
    stage.bus.set_catalog(catalog());
    check(all_speak(), "comms: when the catalog comes back everybody has a voice again");
    Stage twin;
    twin.bus.set_catalog(other);
    twin.bus.set_catalog({});
    twin.bus.set_catalog(catalog());
    check(twin.bus.director.voice_of(kLeader) == director.voice_of(kLeader) &&
              twin.bus.director.voice_of(kThird) == director.voice_of(kThird),
          "comms: the voices after a reload are the same in a replay");
}

void death_cut_tests()
{
    Stage stage;
    stage.say("order.hold", kLeader);
    stage.run(0.2);
    check(stage.world.played.size() == 1 && stage.world.stopped.empty(), "comms: a living speaker is not cut off");
    stage.world.dead.insert(kLeader);
    stage.run(0.2);
    check(stage.world.stopped == std::vector<Handle>{kLeader}, "comms: whoever dies stops in the middle of the word");

    Stage later;
    later.say("order.hold", kLeader);
    later.run(2);
    later.world.dead.insert(kLeader);
    later.run(0.2);
    check(later.world.stopped.empty(), "comms: a finished line is not stopped");

    Stage off;
    BusSettings settings = off.bus.settings();
    settings.death_cuts = false;
    off.bus.configure(settings);
    off.say("order.hold", kLeader);
    off.run(0.2);
    off.world.dead.insert(kLeader);
    off.run(0.2);
    check(off.world.stopped.empty(), "comms: the data can let the dead finish");
}

// What a fight does to the bus: the same order again and again, and other modules that mean the same.
void repeat_tests()
{
    const auto hear = [](Stage& stage, const char* kind, double news) {
        Event event;
        event.kind = kind;
        event.source = kLeader;
        event.squad = kSquad;
        if (news >= 0)
            event.set("news", news);
        stage.bus.hear(stage.world, event, stage.now);
    };
    {
        Stage stage;
        hear(stage, "order.hold", 2);
        stage.run(8);
        const std::size_t shown = stage.world.played.size() + stage.all("comm.gesture").size();
        const std::size_t obeyed = stage.all("comm.obey").size();
        for (int i = 0; i < 14; ++i)
        {
            hear(stage, "order.hold", 0);
            stage.run(8);
        }
        check(shown > 0 && stage.world.played.size() + stage.all("comm.gesture").size() == shown,
              "comms: an order that goes on is said and shown once in 2 minutes");
        check(stage.all("comm.obey").size() == obeyed * 15, "comms: and still reaches everybody each time");
    }
    {
        Stage stage;
        for (int i = 0; i < 60; ++i)
        {
            hear(stage, "order.hold", 2);
            stage.run(2);
        }
        const double pause = stage.bus.type("order.hold")->squad_seconds;
        check(static_cast<double>(stage.world.played.size()) <= 120 / pause + 1,
              "comms: a new order of the same kind waits for the pause of its kind");
    }
    // 2 kinds that mean the same.
    Catalog lines;
    lines.voices = {"only"};
    for (int i = 0; i < 6; ++i)
        lines.takes.push_back(take_of(("fire " + std::to_string(i)).c_str(), ("fire " + std::to_string(i)).c_str(), 0,
                                      i < 3 ? "order.suppress" : "status.fire_gap"));
    {
        Stage stage;
        stage.bus.director.clear();
        stage.bus.director.configure(lines);
        hear(stage, "order.suppress", 1);
        stage.run(10);
        const std::size_t signs = stage.all("comm.gesture").size();
        hear(stage, "squad.fire_gap", -1);
        stage.run(10);
        check(stage.world.played.size() == 1 && stage.all("comm.gesture").size() == signs,
              "comms: 2 kinds of 1 topic hold each other back, also as signs");
    }
    // The same words.
    {
        Stage stage;
        BusSettings rows = stage.bus.settings();
        for (auto& [kind, row] : rows.types)
            row.own_seconds = row.squad_seconds = row.all_seconds = 0;
        stage.bus.configure(rows);
        Catalog one = lines;
        one.takes.resize(1);
        stage.bus.director.clear();
        stage.bus.director.configure(one);
        for (int i = 0; i < 5; ++i)
        {
            hear(stage, "order.suppress", 1);
            stage.run(5);
        }
        check(stage.world.played.size() == 1, "comms: a squad does not say the same words twice within line_seconds");
        stage.run(rows.line_seconds);
        hear(stage, "order.suppress", 1);
        stage.run(5);
        check(stage.world.played.size() == 2, "comms: after that they may be said again");
    }
    // Signs without any line.
    {
        LegibilitySettings settings;
        settings.repeat_seconds = 20;
        settings.squad_repeat_seconds = 10;
        Legibility legibility;
        legibility.configure(settings);
        Intent intent;
        intent.who = kLeader;
        intent.squad = kSquad;
        intent.gesture = "sign";
        const bool first = !legibility.choose(intent, 1).gesture.empty();
        const bool again = !legibility.choose(intent, 15).gesture.empty();
        intent.who = kSecond;
        const bool mate = !legibility.choose(intent, 15).gesture.empty();
        intent.who = kLeader;
        check(first && !again && mate, "comms: the same sign waits longer for the same man than for his squad");
        intent.stealth = true;
        check(legibility.choose(intent, 16).gesture.empty(), "comms: also when the squad is hiding");
        intent.urgent = true;
        check(!legibility.choose(intent, 16).gesture.empty(), "comms: a warning is always shown");
    }
    // All the kinds that say it add their lines.
    Director director;
    director.configure(lines);
    Kernel kernel;
    Random& random = kernel.stream("test");
    director.cast(kLeader, kSquad, true, random);
    std::set<std::string> said;
    for (int i = 0; i < 6; ++i)
        said.insert(director.pick(kLeader, kSquad, {"order.suppress", "status.fire_gap"}, Event{}, nullptr, random)
                        .take->line);
    check(said.size() == 6, "comms: the lines of every kind that fits are used before 1 comes back");
    director.set_used(kSquad, {});
    const Choice fresh = director.pick(kLeader, kSquad, {"order.suppress", "status.fire_gap"}, Event{}, nullptr, random,
                                       [](const Take& take) { return take.line != "fire 4"; });
    check(fresh.take && fresh.take->line == "fire 4" && fresh.result == CommResult::generic,
          "comms: words another squad has just said come last");
}

void legibility_tests()
{
    LegibilitySettings settings;
    settings.pause_seconds = 1;
    settings.aware_shortens = 0.5;
    settings.soldier_seconds = settings.squad_seconds = 0;
    Legibility legibility;
    legibility.configure(settings);
    Intent intent;
    intent.who = kLeader;
    intent.squad = kSquad;
    intent.salience = 1;
    intent.seen = intent.heard = intent.has_line = true;
    intent.gesture = "sign";
    check(legibility.choose(intent, 1).pause == 1, "comms: a player who barely knows of him gets the whole pause");
    intent.awareness = 1;
    check(legibility.choose(intent, 2).pause == 0.5, "comms: a player who is sure of him gets a shorter pause");
    intent.awareness = 0;
    intent.unaware = true;
    const Signal hidden = legibility.choose(intent, 3);
    check(hidden.gesture.empty() && hidden.pause == 0 && hidden.voice,
          "comms: nothing is shown to a player who does not know of him");

    // The plan says in words that nobody may hear it. The order still arrives.
    Stage stage;
    Event order;
    order.kind = "order.hold";
    order.source = kLeader;
    order.squad = kSquad;
    order.set("intent", std::string_view("stealth"));
    stage.bus.hear(stage.world, order, stage.now);
    stage.run(4);
    check(stage.world.played.empty() && !stage.all("comm.gesture").empty() && !stage.all("comm.obey").empty(),
          "comms: an order of a hidden plan is shown, not spoken, and obeyed");
    check(!stage.all("comm.gesture").front().event.has_position, "comms: a sign about nobody points nowhere");
    Stage pointing;
    order.subject = kPlayer;
    pointing.bus.hear(pointing.world, order, pointing.now);
    pointing.run(1);
    const std::vector<Heard> signs = pointing.all("comm.gesture");
    check(!signs.empty() && signs.front().event.has_position && signs.front().event.position.z == 7,
          "comms: a sign about somebody says where he is believed to be");
}

void radio_cut_tests()
{
    Stage stage;
    BusSettings settings = stage.bus.settings();
    for (TapKind& kind : settings.taps.kinds)
        if (kind.id == "hack_radio")
        {
            kind.notice_chance = 1;
            kind.notice_after = {1, 1};
        }
    const TapKind hack = *stage.bus.taps.kind("hack_radio");
    stage.bus.configure(settings);
    Taps& taps = stage.bus.taps;
    using Changes = std::vector<std::pair<Handle, bool>>;
    const auto changes = [&] {
        return taps.update_radios(stage.now, [&](SquadId squad) { return stage.world.members(squad); });
    };
    taps.set_carrier(kLeader, kSquad, true);
    check(stage.tap("hack_radio", kLeader).empty() && changes().empty(), "comms: a hacked radio works until noticed");
    stage.run(1.5);
    check(changes() == Changes{{kLeader, false}} && taps.silent(kLeader) && !taps.silent(kSecond),
          "comms: the squad finds out, and the carrier keeps off his radio");
    check(changes().empty(), "comms: a cut is told once");
    stage.now += hack.cut_seconds + 1;
    check(changes() == Changes{{kLeader, true}} && !taps.silent(kLeader), "comms: later he uses his radio again");

    check(stage.tap("jam_radio", kNoHandle).empty() && changes().size() == 3 && taps.silent(kThird),
          "comms: a jammer cuts off the whole squad");
    stage.world.near_each_other = false;
    stage.heard.clear();
    stage.say("order.hold", kLeader);
    stage.run(4);
    check(stage.all("comm.obey").empty() && !stage.all("comm.lost").empty(),
          "comms: without a radio an order does not reach those far away");
    stage.world.near_each_other = true;
    stage.heard.clear();
    stage.say("order.fall_back", kLeader);
    // He may rest after his last words for as long as the order waits, and then it has to be heard.
    stage.run(stage.bus.type("order.fall_back")->expires + 4);
    check(!stage.all("comm.obey").empty(), "comms: a shout still reaches those who are near");
    check(stage.all("comm.lost").empty(), "comms: a second order is not lost because he has just spoken");
    taps.stop(kPlayer, kNoSquad, "test", stage.now);
    check(changes().size() == 3 && !taps.silent(kThird), "comms: when the jammer ends the radios work");

    taps.silence(kSecond, true);
    check(changes() == Changes{{kSecond, false}}, "comms: script cuts a radio");
    taps.silence(kSecond, false);
    check(changes() == Changes{{kSecond, true}}, "comms: script gives it back");
}

struct FakeApi final : CommsApi
{
    Stage& stage;

    explicit FakeApi(Stage& stage_in) : stage(stage_in)
    {
    }
    CommId say(const CommRequest& request) override
    {
        return stage.bus.say(stage.world, request, stage.now);
    }
    LineQuery query(const Event& what) const override
    {
        return stage.bus.query(stage.world, what);
    }
    bool cancel(CommId id) override
    {
        return stage.bus.cancel(id);
    }
    int voice_of(Handle soldier) const override
    {
        return stage.bus.director.voice_of(soldier);
    }
    void enlist(Handle soldier, SquadId squad, bool leader) override
    {
        stage.bus.enlist(stage.world, soldier, squad, leader);
    }
    void forget(Handle soldier) override
    {
        stage.bus.forget(soldier);
    }
    bool speaking(Handle soldier) const override
    {
        return stage.bus.speaking(soldier, stage.now);
    }
    bool net_busy(SquadId squad) const override
    {
        return stage.bus.net_busy(squad, stage.now);
    }
    void set_radio_carrier(Handle soldier, SquadId squad, bool carries) override
    {
        stage.bus.taps.set_carrier(soldier, squad, carries);
    }
    bool tapped(SquadId squad) const override
    {
        return stage.bus.taps.tapped(squad);
    }
    bool tapped_by(SquadId squad, Handle player) const override
    {
        return stage.bus.taps.tapped_by(squad, player);
    }
    std::vector<TapView> taps() const override
    {
        return stage.bus.taps.views();
    }
    bool start_tap(const TapRequest& request, std::string* why) override
    {
        const std::string reason =
            stage.bus.taps.start(request, Stage::near_sight(), stage.now, stage.kernel.stream("test"));
        if (why)
            *why = reason;
        return reason.empty();
    }
    bool stop_tap(Handle player, SquadId squad) override
    {
        return stage.bus.taps.stop(player, squad, "test", stage.now);
    }
    bool radio_works(SquadId squad) const override
    {
        return stage.bus.taps.radio_works(squad, stage.now);
    }
    bool jam(const Vec3&, float, double seconds, Handle by) override
    {
        std::vector<Handle> inside;
        for (const auto& [who, squad] : stage.bus.taps.carriers())
            inside.push_back(who);
        return stage.bus.taps.jam(inside, by, seconds, stage.now);
    }
};

Event event_with(const char* kind, Handle source, Handle subject = kNoHandle)
{
    Event event;
    event.kind = kind;
    event.source = source;
    event.subject = subject;
    event.squad = kSquad;
    return event;
}

// Who was heard with a message of this kind.
std::set<Handle> speakers(const Stage& stage, std::string_view kind)
{
    std::set<Handle> out;
    for (const Heard& row : stage.all("comm.heard"))
        if (row.event.text("of") == kind)
            out.insert(row.event.source);
    return out;
}

void update_radios(Stage& stage)
{
    stage.bus.taps.update_radios(stage.now, [&](SquadId squad) { return stage.world.members(squad); });
}

void jam_tests()
{
    Stage stage;
    Taps& taps = stage.bus.taps;
    stage.world.players = {{50000, 0, 0}};
    check(!taps.radio_works(kSquad, stage.now), "jam: a squad without a carrier has no radio that works");
    taps.set_carrier(kLeader, kSquad, true);
    check(taps.radio_works(kSquad, stage.now) && stage.tap("hack_radio", kLeader).empty(), "jam: a carrier's does");
    check(!taps.jam({kThird}, kOther, 5, stage.now), "jam: who carries no radio has nothing to jam");
    check(taps.jam({kLeader}, kOther, 5, stage.now) && taps.jammed(kSquad, stage.now) &&
              !taps.radio_works(kSquad, stage.now),
          "jam: without another carrier the squad is off the air");
    update_radios(stage);
    stage.say("order.hold", kLeader);
    stage.run(4);
    const std::vector<Heard> told = stage.all("comms.jammed");
    check(stage.world.played.empty(), "jam: no radio copy goes out");
    check(told.size() == 1 && told.front().event.source == kOther && told.front().event.number("seconds", 0) > 0 &&
              stage.all("comms.restored").empty(),
          "jam: the squad learns of it once");
    stage.run(2);
    update_radios(stage);
    stage.run(0.2);
    check(stage.all("comms.restored").size() == 1 && taps.radio_works(kSquad, stage.now),
          "jam: it is over in its time");
    stage.run(stage.bus.settings().speaker_gap.high); // he has just spoken
    stage.say("order.fall_back", kLeader);
    stage.run(5);
    check(stage.world.played.size() == 1 && stage.world.played.front().radio == std::vector<Handle>{kPlayer},
          "jam: then the radio copies go out again");

    Stage pair;
    pair.bus.taps.set_carrier(kLeader, kSquad, true);
    pair.bus.taps.set_carrier(kSecond, kSquad, true);
    pair.bus.taps.jam({kLeader}, kNoHandle, 5, pair.now);
    check(pair.bus.taps.radio_works(kSquad, pair.now) && !pair.bus.taps.jammed(kSquad, pair.now),
          "jam: a second carrier outside keeps the squad on the air");
}

void resistance_tests()
{
    Stage stage;
    Taps& taps = stage.bus.taps;
    taps.set_carrier(kLeader, kSquad, true);
    taps.set_carrier(kSecond, kSquad, true);
    check(taps.jam(std::vector<Jammed>{{kLeader, 10}, {kSecond, 4}}, kOther, stage.now) &&
              !taps.radio_works(kSquad, stage.now + 3.5),
          "resist: with every carrier jammed the squad is off the air");
    check(taps.radio_works(kSquad, stage.now + 4.5), "resist: it is back with the first of them");

    Stage firm;
    firm.bus.taps.set_carrier(kLeader, kSquad, true);
    check(!firm.bus.taps.jam(std::vector<Jammed>{{kLeader, 0}}, kOther, firm.now) &&
              firm.bus.taps.radio_works(kSquad, firm.now),
          "resist: a jam that lasts no time is none");
    TapSight sight = Stage::near_sight();
    sight.resistance = 1;
    check(!firm.tap("hack_radio", kLeader, sight).empty() && !firm.bus.taps.tapped(kSquad),
          "resist: who withstands it completely is not hacked");
    sight.resistance = 0.5;
    check(firm.tap("hack_radio", kLeader, sight).empty(), "resist: half of it only makes it harder");

    const TapKind* const hack = firm.bus.taps.kind("hack_radio");
    const TapKind* const jammer = firm.bus.taps.kind("jam_radio");
    check(hack && jammer && !hack->resist.empty() && !jammer->resist.empty(),
          "resist: the shipped kinds name the trait that works against them");
    if (!hack || !jammer)
        return;
    check(Taps::hold_seconds(*hack, 0) == 0 && Taps::hold_seconds(*hack, 0.5) == hack->resist_seconds &&
              Taps::hold_seconds(*hack, 0.75) > hack->resist_seconds,
          "resist: the button is held longer the better he withstands it");
    check(Taps::shortened(*jammer) && !Taps::shortened(*hack) && Taps::hold_seconds(*jammer, 0.5) == 0,
          "resist: a jam gets shorter instead");
}

void medic_tests()
{
    Stage stage;
    stage.bus.hear(stage.world, event_with("soldier.downed", kSecond, kOther), stage.now);
    std::map<std::string, CommView> told;
    for (const CommView& row : stage.bus.messages())
        told[row.kind] = row;
    check(told.count("status.medic") == 1 && told["status.medic"].source == kSecond,
          "medic: a downed man calls for help himself");
    check(told.count("casualty.wounded") == 1 && told["casualty.wounded"].source == kLeader &&
              told["casualty.wounded"].subject == kSecond,
          "medic: a mate tells who is down, not who did it");

    Stage stim;
    stim.bus.hear(stim.world, event_with("soldier.stimmed", kSecond, kThird), stim.now);
    const std::vector<CommView> thanks = stim.bus.messages();
    check(thanks.size() == 1 && thanks.front().source == kThird, "medic: who got the stim answers");
}

void cheer_tests()
{
    Stage stage;
    BusSettings settings = stage.bus.settings();
    for (ListenRow& row : settings.listens)
        if (row.say == "status.cheer")
            row.chance = 1;
    stage.bus.configure(std::move(settings));
    const CommType* const cheer = stage.bus.type("status.cheer");
    check(cheer && cheer->gestures.size() > 1, "cheer: there is more than 1 sign for it");
    stage.bus.hear(stage.world, event_with("status.target_down", kSecond, kOther), stage.now);
    stage.run(14);
    bool shown = false;
    for (const Heard& sign : stage.all("comm.gesture"))
        shown = shown || (cheer && sign.event.source == kSecond &&
                          std::find(cheer->gestures.begin(), cheer->gestures.end(),
                                    std::string(sign.event.text("gesture"))) != cheer->gestures.end());
    check(shown, "cheer: who brought them down shows 1 of the signs");
    const CommType* const plain = stage.bus.type("order.hold");
    check(plain && plain->gestures.size() <= 1, "cheer: a single name is a list of 1");
}

void spoken_event_tests()
{
    Stage stage;
    stage.bus.hear(stage.world, event_with("member.out_of_ammo", kSecond), stage.now);
    stage.run(10);
    const std::set<Handle> covering = speakers(stage, "status.covering");
    check(speakers(stage, "status.out_of_ammo") == std::set<Handle>{kSecond} && !covering.empty() &&
              covering.count(kSecond) == 0,
          "comms: a mate answers the call that the ammunition is gone");

    Stage cover;
    cover.bus.hear(cover.world, event_with("squad.gap_covered", kThird, kSecond), cover.now);
    cover.run(6);
    check(speakers(cover, "status.covering") == std::set<Handle>{kThird}, "comms: who covers a reload says so");

    // A row of knowledge.json that comms has never heard of.
    Stage made_up;
    Event weak = event_with("opponent.vulnerable", kNoHandle, kOther);
    weak.set("kind", std::string_view("stuck in a door")).set("says", std::string_view("contact.exposed"));
    check(made_up.bus.hear(made_up.world, weak, made_up.now) != 0 &&
              made_up.bus.messages().front().kind == "contact.exposed",
          "comms: a new kind of weakness is told with the kind its row names");
    Event press = event_with("member.exploits", kSecond, kOther);
    press.set("answer", std::string_view("press"));
    made_up.bus.hear(made_up.world, press, made_up.now);
    Event unknown = event_with("member.exploits", kThird, kOther);
    unknown.set("answer", std::string_view("lure"));
    const CommId id = made_up.bus.hear(made_up.world, unknown, made_up.now);
    std::set<std::string> kinds;
    for (const CommView& row : made_up.bus.messages())
        kinds.insert(row.kind);
    check(kinds.count("status.exploit.press") == 1 && id != 0,
          "comms: what they do about it has a kind of its own, and an unknown answer the common one");
}

void surrender_tests()
{
    Stage stage;
    Taps& taps = stage.bus.taps;
    taps.set_carrier(kSecond, kSquad, true);
    stage.say("order.hold", kSecond);
    stage.bus.leave_net(kSecond, {1, 2, 3}, stage.now);
    check(taps.off_net(kSecond) && !taps.radio_works(kSquad, stage.now) && taps.fallen().size() == 1,
          "surrender: his radio counts as lost");
    check(stage.say("order.hold", kSecond) == 0, "surrender: he sends nothing");
    stage.run(4);
    check(stage.all("comm.obey").empty(), "surrender: what he still wanted to say is not said");
    stage.say("order.fall_back", kLeader);
    stage.run(4);
    const std::vector<Heard> reached = stage.all("comm.obey");
    check(reached.size() == 1 && reached.front().event.subject == kThird, "surrender: he gets nothing");
    check(stage.tap("dead_radio", kSecond).empty(), "surrender: the radio he put down can be tapped");
    stage.bus.join_net(kSecond);
    check(!taps.off_net(kSecond) && taps.radio_works(kSquad, stage.now) && taps.fallen().empty(),
          "surrender: armed again he picks it up");

    Stage hit;
    hit.say("order.hold", kSecond);
    hit.run(0.1);
    hit.bus.break_off(hit.world, kSecond, {}, hit.now);
    hit.bus.leave_net(kSecond, {}, hit.now);
    check(std::none_of(hit.bus.messages().begin(), hit.bus.messages().end(),
                       [](const CommView& row) { return row.source == kSecond; }),
          "downed: what he was saying ends, whatever it was");
    check(hit.say("contact.new", kSecond) == 0 && hit.say("order.hold", kSecond) == 0,
          "downed: no contact and no order comes from him");
    hit.bus.hear(hit.world, event_with("soldier.downed", kSecond), hit.now);
    bool calls = false;
    for (const CommView& row : hit.bus.messages())
        calls = calls || (row.kind == "status.medic" && row.source == kSecond);
    check(calls, "downed: he can call for a medic");
    hit.bus.join_net(kSecond);
    check(hit.say("order.hold", kSecond) != 0, "downed: helped up he speaks again");

    Stage told;
    told.bus.leave_net(kSecond, {}, told.now);
    told.bus.hear(told.world, event_with("soldier.surrendered", kSecond), told.now);
    std::map<std::string, Handle> said;
    for (const CommView& row : told.bus.messages())
        said[row.kind] = row.source;
    check(said.count("status.surrendered") == 1 && said["status.surrendered"] == kSecond &&
              said.count("status.mate_surrendered") == 1 && said["status.mate_surrendered"] != kSecond,
          "surrender: he has a message of his own, and a mate tells of it");
    told.run(4);
    check(std::none_of(told.world.played.begin(), told.world.played.end(),
                       [](const auto& row) { return row.speaker == kSecond; }),
          "surrender: without a recorded line for it he is silent");
}

void backup_call_tests()
{
    Stage stage;
    Taps& taps = stage.bus.taps;
    const auto publish = [&stage](Event event) {
        stage.bus.taps.follow_call(event, stage.now);
        return stage.bus.hear(stage.world, event, stage.now);
    };
    const auto call = [](double id) {
        Event event = event_with("backup.call_started", kLeader);
        event.set("id", id).set("seconds", 6.0);
        return event;
    };
    taps.set_carrier(kLeader, kSquad, true);
    check(publish(call(1)) != 0 && !taps.deny(kPlayer, stage.now), "backup call: only who listens in can deny it");
    stage.run(4);
    check(speakers(stage, "backup.call") == std::set<Handle>{kLeader},
          "backup call: the caller is heard while he calls");
    check(stage.tap("hack_radio", kLeader).empty() && taps.deny(kPlayer, stage.now), "backup call: a hacker denies it");
    check(!taps.deny(kPlayer, stage.now), "backup call: a call is denied once");
    stage.run(0.2);
    const std::vector<Heard> denied = stage.all("comms.call_denied");
    check(denied.size() == 1 && denied.front().event.source == kPlayer && denied.front().event.subject == kLeader &&
              denied.front().event.number("id", 0) == 1,
          "backup call: the event names the call");

    Event cut = event_with("backup.call_cut", kLeader);
    cut.set("id", 1.0).set("radio_works", 1.0).set("why", std::string_view("he is down"));
    check(publish(cut) == 0, "backup call: a caller who is stopped says nothing");
    cut.set("why", std::string_view("denied"));
    check(publish(cut) != 0, "backup call: a denied one is told");
    stage.run(8);

    publish(call(2));
    stage.run(6);
    Event granted = event_with("backup.granted", kNoHandle);
    granted.at({10, 20, 30}).set("seconds", 9.0).set("count", 4.0).set("entry", std::string_view("pod"));
    check(publish(granted) != 0, "backup call: the leader passes the answer on");
    stage.run(0.2);
    const std::vector<Heard> landing = stage.all("tap.landing");
    check(landing.size() == 1 && landing.front().event.subject == kPlayer && landing.front().event.position.y == 20 &&
              landing.front().event.source == kLeader && landing.front().event.number("seconds", 0) == 9,
          "backup call: who listens in learns where and when they land");
    check(!taps.deny(kPlayer, stage.now), "backup call: what is granted cannot be denied any more");

    Stage broken;
    broken.say("backup.call", kLeader);
    broken.bus.break_off(broken.world, kLeader, "backup.call", broken.now);
    check(broken.bus.messages().empty(), "backup call: a cut ends the words of the call");
}

void banter_tests()
{
    Kernel kernel;
    BanterCore core;
    core.settings = {1, 400, 6000, 0, {10, 10}, {2, 2}, {1, 1}, {}};
    std::vector<SceneMan> men(2);
    for (std::size_t i = 0; i < men.size(); ++i)
    {
        men[i].who = static_cast<Handle>(i + 1);
        men[i].squad = kSquad;
        men[i].team = 2;
        men[i].position = {static_cast<float>(i) * 100, 0, 0};
        men[i].relaxed = men[i].starts = true;
    }
    double now = 0;
    const auto run = [&](int seconds) {
        std::vector<Event> out;
        for (int i = 0; i < seconds; ++i, now += 1)
            for (Event& line : core.look(men, now, [&](SquadId) -> Random& { return kernel.stream("test"); }))
                out.push_back(std::move(line));
        return out;
    };
    check(run(10).empty(), "banter: nobody talks the moment they meet");
    const std::vector<Event> talk = run(5);
    check(talk.size() == 2 && talk[0].text("part") == "open" && talk[1].text("part") == "reply" &&
              talk[0].source == talk[1].subject && talk[1].source == talk[0].subject,
          "banter: 1 begins and the other answers");
    check(core.take_ended().empty() && !core.talks(kSquad), "banter: it ends by itself");
    while (!core.talks(kSquad) && now < 100)
        run(1);
    check(core.talks(kSquad), "banter: after a pause they talk again");
    men[1].relaxed = false;
    check(run(20).empty() && !core.talks(kSquad) && !core.take_ended().empty(), "banter: the first suspicion ends it");
    men[1].relaxed = true;
    men[1].position = {5000, 0, 0};
    check(run(40).empty(), "banter: not with somebody far away");

    core.settings.radio_chance = 1;
    men[1].squad = kSquad + 1;
    men[0].radio = true;
    check(run(40).empty(), "banter: nor by radio with a squad that has none");
    men[1].radio = true;
    const std::vector<Event> far_talk = run(40);
    check(!far_talk.empty() && far_talk.front().number("radio", 0) == 1, "banter: 2 squads talk over the radio");

    Stage stage;
    for (const Event& line : talk)
        check(stage.bus.hear(stage.world, line, stage.now) != 0, "banter: the shipped rows have words for each part");
}

void script_tests()
{
    Stage stage;
    FakeApi api(stage);
    Registry registry;
    CommsEntries parts;
    parts.bus = &stage.bus;
    parts.world = &stage.world;
    parts.api = &api;
    parts.kernel = &stage.kernel;
    parts.catalog_file = [] { return std::string("test.json"); };
    bool readable = true;
    parts.reload = [&readable](std::string& error) {
        if (!readable)
            error = "it is not there";
        return readable;
    };
    std::string error;
    check(register_comms(registry, parts, error) && error.empty(), "comms: the registry takes every entry");

    std::set<std::string> used;
    Value out;
    const auto same = [&](const char* name, std::uint64_t who, const Value& value) {
        error.clear();
        used.insert(name);
        const std::string title = std::string("comms: script sets and reads back ") + name;
        check(registry.set(name, who, value, error) && registry.get(name, who, out, error) && out == value,
              title.c_str());
    };
    const auto refused = [&](const char* name, std::uint64_t who, const Value& value) {
        error.clear();
        const std::string title = std::string("comms: script gets a reason for a refused ") + name;
        check(!registry.set(name, who, value, error) && !error.empty(), title.c_str());
    };
    const auto works = [&](const char* name, const Value& args) {
        error.clear();
        used.insert(name);
        const std::string title = std::string("comms: script calls ") + name;
        check(registry.call(name, args, out, error), title.c_str());
    };
    const auto fails = [&](const char* name, const Value& args) {
        error.clear();
        const std::string title = std::string("comms: script gets a reason when it cannot call ") + name;
        check(!registry.call(name, args, out, error) && !error.empty(), title.c_str());
    };

    same("comms.voice", kSecond, Value::str("third"));
    refused("comms.voice", kSecond, Value::str("nobody"));
    same("comms.busy_until", kSecond, Value::num(3));
    refused("comms.busy_until", kSecond, Value::str("soon"));
    same("comms.radio", kSecond, Value::flag(true));
    same("comms.radio_cut", kSecond, Value::flag(true));
    same("comms.radio_cut", kSecond, Value::flag(false));
    refused("comms.radio", 77, Value::flag(true));
    same("comms.net_free_at", kSquad, Value::num(2));
    refused("comms.net_free_at", kSquad, Value::str("soon"));
    Value lines = Value::object();
    Value list = Value::array();
    list.add(Value::str("order.hold 1"));
    lines.set("order.hold", list);
    same("comms.used_lines", kSquad, lines);
    Value wrong = Value::object();
    wrong.set("order.hold", Value::num(3));
    refused("comms.used_lines", kSquad, wrong);

    Value order = Value::object();
    order.set("kind", Value::str("order.hold")).set("source", Value::ent(kLeader));
    works("comms.query", order);
    check(out.flag_or("available", false) && out.text_or("result", "") == "played", "comms: the question is answered");
    works("comms.say", order);
    const Value number = out;
    Value cancel = Value::object();
    cancel.set("id", number);
    works("comms.cancel", cancel);
    check(out == Value::flag(true), "comms: script takes a message back");
    Value unknown = order;
    unknown.set("kind", Value::str("no_such_kind"));
    fails("comms.say", unknown);
    Value soldier = Value::object();
    soldier.set("soldier", Value::ent(kSecond));
    works("comms.speaking", soldier);
    Value kind = Value::object();
    kind.set("kind", Value::str("order.hold")).set("voice", Value::str("first"));
    works("comms.lines", kind);
    check(out.list.size() == 4, "comms: script lists the lines of 1 voice");
    works("comms.kinds", Value());
    works("comms.tap_kinds", Value());
    check(out.list.size() == 5, "comms: script lists the kinds of taps");

    Value tap = Value::object();
    tap.set("kind", Value::str("hack_radio")).set("player", Value::ent(kPlayer)).set("squad", Value::num(kSquad));
    works("comms.start_tap", tap);
    Value of_player = Value::object();
    of_player.set("player", Value::ent(kPlayer)).set("squad", Value::num(kSquad));
    works("comms.tapped_by", of_player);
    check(out == Value::flag(true), "comms: script sees who taps");
    check(registry.get("comms.taps", 0, out, error) && out.list.size() == 1, "comms: script sees the taps");
    Value squad = Value::object();
    squad.set("squad", Value::num(kSquad));
    works("comms.radio_works", squad);
    check(out == Value::flag(stage.bus.taps.radio_works(kSquad, stage.now)), "comms: script asks for the radio");
    Value jam = Value::object();
    jam.set("position", Value::vec({0, 0, 0})).set("radius", Value::num(500)).set("seconds", Value::num(5));
    works("comms.jam", jam);
    check(out == Value::flag(true) && stage.bus.taps.jammed(kSquad, stage.now), "comms: script jams a place");
    works("comms.stop_tap", of_player);
    check(out == Value::flag(true) && !stage.bus.taps.tapped(kSquad), "comms: script ends a tap");
    tap.set("kind", Value::str("no_such_tap"));
    fails("comms.start_tap", tap);
    Value allow = Value::object();
    allow.set("player", Value::ent(kPlayer)).set("kind", Value::str("hack_radio")).set("allowed", Value::flag(true));
    works("comms.allow_tap", allow);
    allow.set("kind", Value::str("no_such_tap"));
    fails("comms.allow_tap", allow);
    works("comms.reload_catalog", Value());
    readable = false;
    fails("comms.reload_catalog", Value());

    const Value all = registry.describe();
    bool readable_all = true, reasons = true, covered = true;
    for (const Value& row : all.get("properties")->list)
    {
        const std::string name(row.text_or("name", ""));
        const Property& property = *registry.property(name);
        const std::uint64_t who = property.scope == Scope::global  ? 0
                                  : property.scope == Scope::squad ? kSquad
                                                                   : kSecond;
        readable_all = readable_all && registry.get(name, who, out, error);
        if (property.set)
            covered = covered && used.count(name) > 0;
        else
        {
            error.clear();
            reasons = reasons && !property.read_only.empty() && !registry.set(name, who, out, error) && !error.empty();
        }
    }
    for (const char* const part : {"queries", "commands"})
        for (const Value& row : all.get(part)->list)
            covered = covered && used.count(std::string(row.text_or("name", ""))) > 0;
    check(readable_all, "comms: script reads every property");
    check(reasons, "comms: a property that cannot be set says why");
    check(covered, "comms: these tests set or call everything there is");
}

void voice_bank_tests()
{
    // The 2 published examples of the hash, and a length that needs a second closing block.
    const auto hash = [](std::string_view text_in) {
        return sha256_hex(reinterpret_cast<const unsigned char*>(text_in.data()), text_in.size());
    };
    check(hash("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855" &&
              hash("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad" &&
              hash("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
                  "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1",
          "voice bank: the hash of a file is SHA-256");

    check(inside_game("audio\\ship\\a.mprj") && inside_game("mods/a.b/scripts/audio/banks.rson") &&
              !inside_game("") && !inside_game("..\\a") && !inside_game("a\\..\\b") && !inside_game("c:\\a") &&
              !inside_game("\\a") && !inside_game("/a") && !inside_game("a\\\\b") && !inside_game("a\\.\\b"),
          "voice bank: a path that leads out of the game folder is refused");
    check(same_game_path("audio\\ship\\audio.mprj", "AUDIO/Ship/audio.MPRJ") &&
              !same_game_path("audio\\ship\\audio.mprj", "audio\\dev\\audio.mprj"),
          "voice bank: the game's project is known whatever the case and the slashes");
    check(bank_list_text({"one", "two"}) == "{\n    name: \"one\"\n}\n{\n    name: \"two\"\n}\n",
          "voice bank: the bank list has 1 entry per bank, as the game's own list");

    const std::string stock = "the game's project";
    const auto list_of = [&](const std::string& bank, const std::string& project, const std::string& sha) {
        return std::string("{\"format\": \"npc-intellect-voice-bank-v1\", \"project\": \"") + project +
               "\", \"stock_project\": {\"file\": \"audio/ship/audio.mprj\", \"size\": " +
               std::to_string(stock.size()) + ", \"sha256\": \"" + sha +
               "\"}, \"bank_list\": \"mods/a/scripts/audio/banks.rson\", \"banks\": [\"" + bank +
               "\"], \"files\": [\"audio/ship/voice.mbnk\"]}";
    };
    VoiceBank bank;
    Problems problems;
    const bool read = read_voice_bank(list_of("voice", "audio/ship/voice.mprj", hash(stock)), bank, problems);
    check(read && problems.empty() && bank.banks == std::vector<std::string>{"voice"} &&
              bank.project == "audio/ship/voice.mprj" && bank.stock_size == stock.size() && bank.files.size() == 1,
          "voice bank: the list RUT writes is read");
    VoiceBank other;
    Problems refused;
    check(!read_voice_bank(list_of("vo\\\"ice", "audio/ship/voice.mprj", hash(stock)), other, refused) &&
              !read_voice_bank(list_of("voice", "../voice.mprj", hash(stock)), other, refused) &&
              !read_voice_bank("{\"format\": \"something else\"}", other, refused) && refused.size() == 3,
          "voice bank: a list with a bank name or a path that cannot be right is refused, with the reason");

    // A game folder of its own: the project the bank was made for, then another one in its place.
    std::error_code error;
    const std::filesystem::path game = std::filesystem::temp_directory_path(error) / "npc_intellect_voice_bank_test";
    std::filesystem::remove_all(game, error);
    std::filesystem::create_directories(game / "audio" / "ship", error);
    const auto put = [&](const char* name, const std::string& content) {
        std::ofstream(game / "audio" / "ship" / name, std::ios::binary) << content;
    };
    put("audio.mprj", stock);
    const bool missing = !why_not_usable(bank, game).empty();
    put("voice.mbnk", "bank");
    put("voice.mprj", "project");
    const bool fits = why_not_usable(bank, game).empty();
    put("audio.mprj", "another project!!!");
    const bool stale = !why_not_usable(bank, game).empty();
    // RUT can join the mod of the bank to a pack: its files are then those of the pack, by the pack's own receipt.
    const auto write = [&](const char* route, const std::string& content) {
        std::filesystem::create_directories((game / route).parent_path(), error);
        std::ofstream(game / route, std::ios::binary | std::ios::trunc) << content;
    };
    const auto receipt = [](const char* on) {
        return std::string("{\"format\": \"resource-mod-pack-v1\", \"id\": \"P\", \"parts\": [{\"folder\": \"b\", \"on\": true}, "
                           "{\"folder\": \"A\", \"on\": ") +
               on + "}], \"links\": {\"paks/p_x.rpak\": \"A/paks/x.rpak\"}}";
    };
    write("mods/broken/pack.json", "{");
    write("mods/pack/pack.json", receipt("true"));
    write("mods/pack/mod.vdf", "pack");
    VoiceBank joined = bank;
    joined.files = {"audio/ship/voice.mbnk", "mods/a/mod.vdf", "mods/a/paks/x.rpak"};
    const bool placed = place_voice_bank(joined, game).empty() &&
                        same_game_path(joined.bank_list, "mods/pack/scripts/audio/banks.rson") &&
                        same_game_path(joined.files[0], "audio/ship/voice.mbnk") &&
                        same_game_path(joined.files[1], "mods/pack/mod.vdf") &&
                        same_game_path(joined.files[2], "mods/pack/paks/p_x.rpak");
    write("mods/pack/pack.json", receipt("false"));
    VoiceBank off = bank;
    const bool told = !place_voice_bank(off, game).empty();
    write("mods/a/mod.vdf", "a mod of its own");
    VoiceBank loose = bank;
    const bool kept = place_voice_bank(loose, game).empty() && loose.bank_list == bank.bank_list;
    const std::filesystem::path list = game / "mods/pack/scripts/audio/banks.rson";
    const bool none = !other_bank_list(list, bank.banks);
    write("mods/pack/scripts/audio/banks.rson", bank_list_text(bank.banks));
    const bool own = !other_bank_list(list, bank.banks);
    write("mods/pack/scripts/audio/banks.rson", bank_list_text({"shared"}));
    const bool foreign = other_bank_list(list, bank.banks);
    std::filesystem::remove_all(game, error);
    check(placed, "voice bank: the files of a mod in a pack are found at the pack, also by another name");
    check(told, "voice bank: a part that is switched off in its pack is told");
    check(kept, "voice bank: a mod of its own stays where it is, also beside a pack");
    check(none && own && foreign, "voice bank: the bank list of another sound mod is known and left alone");
    check(missing, "voice bank: not used while 1 of its files is missing");
    check(fits, "voice bank: used when every file is there and the game's project is the one it was made for");
    check(stale, "voice bank: not used once the game's project is another file, also of the same length");
}

// What the squad sees around it, as events the rows of comms.json listen to.
void scene_tests()
{
    constexpr SquadId squad = 3;
    SceneCore core;
    core.settings = {0.5, 600, 3000, 1.5};
    std::vector<SceneMan> men{{1, squad, 2, {0, 0, 0}, 50}, {2, squad, 2, {100, 0, 0}, 0}};
    std::vector<SceneThing> things{{10, "spectre", 2, {300, 0, 0}, false}};
    bool clear_view = true;
    double now = 0;
    const auto look = [&] {
        std::vector<std::string> kinds;
        for (const Event& event : core.look(things, men, now += 0.5, [&](Handle, const Vec3&) { return clear_view; }))
            kinds.push_back(event.kind);
        return kinds;
    };
    using Kinds = std::vector<std::string>;
    check(look().empty(), "scene: what stood there before the squad came is no news");
    things.push_back({11, "flyingdrone", 2, {2000, 0, 0}, false});
    clear_view = false;
    check(look().empty(), "scene: nobody tells of what nobody sees");
    clear_view = true;
    check(look() == Kinds{"scene.friend_appears"} && look().empty(),
          "scene: a friendly drone that turns up is told once");
    things.back().position = {400, 0, 0};
    check(look() == Kinds{"scene.friend_near"} && look().empty(), "scene: and once more when it comes near");
    things.back().team = 3;
    check(look() == Kinds{"scene.machine_turned"} && look().empty(), "scene: a machine that changes sides is told");
    things.push_back({12, "", 3, {500, 0, 0}, true});
    check(look() == Kinds{"scene.decoy"} && look().empty(), "scene: the decoy of an opponent is told once");
    men.front().shield = 20;
    check(look() == Kinds{"status.shield"} && look().empty(), "scene: a man feels his shield go down");

    CommsWorldSettings settings;
    settings.moving_speed = 50;
    SpeakerView view;
    view.there = {1000, 0, 0};
    view.has_place = view.has_velocity = true;
    view.velocity = {-200, 0, 0};
    view.own_velocity = {-200, 0, 0};
    Event flees;
    place_facts(view, settings, flees);
    view.own_velocity = {};
    Event stands;
    place_facts(view, settings, stands);
    check(flees.number("chased", 0) == 1 && stands.number("chased", 0) == 0,
          "place: chased is who gets away with the other behind him");
}

const npci_tests::Suite suite("comms", [] {
    shipped_tests();
    catalog_tests();
    truth_tests();
    order_tests();
    reply_tests();
    voice_tests();
    arbiter_tests();
    bag_tests();
    replay_tests();
    listening_tests();
    event_tests();
    wiring_tests();
    class_tests();
    place_tests();
    reload_tests();
    death_cut_tests();
    legibility_tests();
    repeat_tests();
    radio_cut_tests();
    jam_tests();
    resistance_tests();
    medic_tests();
    cheer_tests();
    spoken_event_tests();
    surrender_tests();
    backup_call_tests();
    banter_tests();
    script_tests();
    voice_bank_tests();
    scene_tests();
});
} // namespace
