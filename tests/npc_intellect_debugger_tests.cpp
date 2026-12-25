// Tests of the recorder core of the debugger: settings, who gets the blame for a clip, and every kind of finding.
#include "../plugins/npc_intellect/debugger/debugger_core.hpp"
#include "../plugins/npc_intellect/kernel/kernel.hpp"
#include "../plugins/npc_intellect/kernel/trace.hpp"
#include "npc_intellect_tests.hpp"

#include <algorithm>
#include <string>
#include <vector>

using namespace npci;
using npci_tests::check;

namespace
{
constexpr Handle kSoldier = 0x50007;

DebuggerSettings settings()
{
    DebuggerSettings out;
    Problems problems;
    std::string text;
    check(read_file(npci_tests::profile_folder() / "debugger.json", text), "debugger.json is there");
    check(read_debugger_settings(text, out, problems) && problems.empty(), "debugger.json reads without a problem");
    return out;
}

DebuggerCore recorder()
{
    DebuggerCore core;
    core.configure(settings());
    core.index_bits(16);
    return core;
}

SeenClip clip(const char* name, int number, double seconds, bool loop = false)
{
    SeenClip out;
    out.name = name;
    out.number = number;
    out.seconds = seconds;
    out.loop = loop;
    return out;
}

NpcLook look(const char* shown, double cycle = 0)
{
    NpcLook out;
    out.schedule = "COMBAT_FACE";
    out.state = "combat";
    out.health = 100;
    out.cycle = cycle;
    out.rate = 1;
    out.shown = true;
    out.shown_clip = shown;
    return out;
}

bool has(const std::vector<std::string>& lines, const std::string& words)
{
    return std::any_of(lines.begin(), lines.end(),
                       [&](const std::string& line) { return line.find(words) != std::string::npos; });
}

void fire_tests()
{
    DebuggerCore core = recorder();
    const auto told = [&](const char* kind, double at, const char* reason) {
        Event event;
        event.kind = kind;
        event.time = at;
        event.source = kSoldier;
        if (reason)
            event.set("reason", std::string_view(reason));
        core.event(event, "actuation");
    };
    NpcLook seen = look("aim");
    seen.fights = true;
    core.sample(1, kSoldier, seen);
    told("member.holds_fire", 1, "works");
    core.sample(3, kSoldier, seen);
    told("member.holds_fire", 3, "");
    told("actuation.gate", 3, "rest between bursts");
    core.sample(4, kSoldier, seen);
    for (const double at : {4.1, 4.2, 4.3, 6.3, 6.4})
    {
        seen.last_attack = at;
        core.sample(at, kSoldier, seen);
    }
    core.sample(6.5, kSoldier, seen);
    const std::vector<std::string> report = core.report();
    check(has(report, "sees him for 5.5 s, 5 rounds in 2 bursts, 2.5 a burst, 2 s between them"),
          "the report counts rounds, bursts and the time between them");
    check(has(report, "2 s works") && has(report, "1 s rest between bursts") && has(report, "2.5 s shooting"),
          "and says for how long what held him");

    core = recorder();
    core.sample(1, kSoldier, seen);
    for (const double at : {2.0, 2.05, 2.1})
        told("actuation.shot", at, nullptr);
    seen.last_attack = 2;
    core.sample(3, kSoldier, seen);
    check(has(core.report(), "3 rounds in 1 bursts"), "rounds that are told of are counted, not the attacks");
}

void run()
{
    fire_tests();
    {
        DebuggerSettings out;
        Problems problems;
        read_debugger_settings("{\"findings\": {\"cut_share\": -1}, \"colour\": 1}", out, problems);
        check(problems.size() == 2, "a negative share and an unknown key are both named");
    }
    {
        DebuggerCore core = recorder();
        core.clip(1, kSoldier, clip("run", 1, 1, true), "", "");
        core.sample(1, kSoldier, look("run"));
        core.clip(1.1, kSoldier, clip("knockback", 2, 5), "", "e86350");
        core.sample(1.1, kSoldier, look("run"));
        core.clip(1.3, kSoldier, clip("idle", 3, 1, true), "member", "");
        check(has(core.findings(), "clip.cut: knockback by game, ended by idle by member"),
              "a clip cut short names who started it and who ended it");
        check(has(core.rows(), "\"callers\":\"e86350\""), "the callers are kept");
        check(has(core.rows(), "\"npc\":7,"), "an NPC is written as his entity number");
        check(has(core.transitions(), "knockback;idle;1;1;0.2;0.2;"), "the transition matrix counts the change");
    }
    {
        DebuggerCore core = recorder();
        NpcLook seen = look("run");
        seen.model = "mdl/a.rmdl";
        core.sample(1, kSoldier, seen);
        core.sample(1.05, kSoldier, seen);
        seen.model = "mdl/b.rmdl";
        core.sample(1.1, kSoldier, seen);
        const std::vector<std::string>& rows = core.rows();
        check(std::count_if(rows.begin(), rows.end(),
                            [](const std::string& row) { return row.find("\"k\":\"npc\"") != std::string::npos; }) == 2 &&
                  has(rows, "\"model\":\"mdl/b.rmdl\""),
              "the model of an NPC is kept, and told again when it changes");
    }
    {
        DebuggerCore core = recorder();
        ThingLook body;
        body.model = "mdl/a.rmdl";
        body.clip = body.shown_clip = "wounded";
        body.shown = body.shown_model = true;
        const auto rows_of = [&] {
            return std::count_if(core.rows().begin(), core.rows().end(), [](const std::string& row) {
                return row.find("\"k\":\"thing\"") != std::string::npos;
            });
        };
        core.thing(1, 300, body);
        core.thing(1.05, 300, body);
        check(rows_of() == 1, "a thing that lies still is 1 row");
        body.shown_cycle = 0.1;
        core.thing(1.1, 300, body);
        check(rows_of() == 2 && has(core.rows(), "\"shown_runs\":1"),
              "a clip that runs on the player's side only is told");
        core.thing_gone(1.2, 300);
        check(has(core.rows(), "\"k\":\"thing_gone\""), "a thing that is gone is told");
    }
    {
        DebuggerCore core = recorder();
        core.clip(1, kSoldier, clip("run", 1, 1, true), "", "");
        core.clip(2, kSoldier, clip("a", 2, 3), "member", "");
        core.clip(2, kSoldier, clip("b", 3, 3), "", "");
        check(has(core.findings(), "clip.overruled: a by member"), "2 clips in 1 tick from 2 sides");
    }
    {
        DebuggerCore core = recorder();
        core.clip(1, kSoldier, clip("run", 1, 1, true), "", "");
        core.sample(1, kSoldier, look("run"));
        core.clip(1.05, kSoldier, clip("idle", 2, 1, true), "", "");
        core.sample(1.05, kSoldier, look("idle"));
        core.sample(1.1, kSoldier, look("idle"));
        check(has(core.findings(), "clip.snap: run to idle"), "a change without a clip that fades out is a snap");
    }
    {
        DebuggerCore core = recorder();
        core.clip(1, kSoldier, clip("run", 1, 1, true), "", "");
        core.sample(1, kSoldier, look("run"));
        core.clip(1.05, kSoldier, clip("idle", 2, 1, true), "", "");
        NpcLook fading = look("idle");
        fading.shown_blends = {{0, "run", 1, 0.5, 1, 1.05, 0.2}};
        core.sample(1.05, kSoldier, fading);
        core.sample(1.15, kSoldier, fading);
        core.sample(1.25, kSoldier, look("idle"));
        check(!has(core.findings(), "clip.snap"), "a change that fades is no snap");
        check(has(core.rows(), "\"k\":\"blend\"") && has(core.rows(), "\"took_s\":0.2"), "how long it faded is written");
        check(has(core.rows(), "\"fade_s\":0.2"), "and the fade the game gave it");
    }
    {
        DebuggerCore core = recorder();
        core.clip(1, kSoldier, clip("run", 1, 1, true), "", "");
        core.sample(1, kSoldier, look("run"));
        core.clip(1.05, kSoldier, clip("idle", 2, 1, true), "", "");
        NpcLook other = look("idle");
        other.shown_blends = {{0, "walk", 1, 0.5, 1, 1.05, 0.2}};
        core.sample(1.05, kSoldier, other);
        core.sample(1.1, kSoldier, other);
        check(has(core.findings(), "clip.snap: run to idle"), "the fade of an older change does not hide a snap");
    }
    {
        DebuggerCore core = recorder();
        core.clip(1, kSoldier, clip("run", 1, 1, true), "", "");
        core.clip(2, kSoldier, clip("ref", 0, 1), "member", "");
        core.clip(2, kSoldier, clip("signal", 3, 3), "member", "");
        check(has(core.transitions(), "run;signal;1;0;1;1;") && !has(core.transitions(), ";ref;") &&
                  !has(core.transitions(), "ref;signal"),
              "a clip that gives way in the tick it began is no state of its own");
    }
    {
        // His clip walks 100 units a second. He goes along with it first, then 3 times as fast.
        const auto walk = [](double speed) {
            DebuggerCore core = recorder();
            core.clip(1, kSoldier, clip("walk", 1, 1, true), "", "");
            for (int tick = 0; tick < 20; ++tick)
            {
                NpcLook now = look("walk");
                now.at = {static_cast<float>(speed * 0.05 * tick), 0, 0};
                now.walked_known = true;
                now.walked = {5, 0, 0};
                core.sample(1 + 0.05 * tick, kSoldier, now);
            }
            return std::count_if(core.rows().begin(), core.rows().end(), [](const std::string& row) {
                return row.find("place.slides") != std::string::npos;
            });
        };
        check(walk(100) == 0, "a walk at the speed of its clip does not slide");
        check(walk(300) == 1, "a slide is told once for as long as it lasts");
    }
    {
        const std::vector<ClipSpan> on = clip_spans(0.25, 0.5, 1);
        check(on.size() == 1 && on[0].from == 0.25 && on[0].to == 0.5, "a clip that goes on ran 1 part");
        const std::vector<ClipSpan> over = clip_spans(0.875, 0.125, 1);
        check(over.size() == 2 && over[0].from == 0.875 && over[0].to == 1 && over[1].from == 0 &&
                  over[1].to == 0.125,
              "a clip that repeats ran to its end and on from its start, not a whole pass back");
        check(clip_spans(0.5, 0.375, 1).empty() && clip_spans(0.875, 0.125, 0).empty(),
              "how far a clip walked that was set back is not known");
        const std::vector<ClipSpan> back = clip_spans(0.5, 0.375, -1);
        check(back.size() == 1 && back[0].from == 0.5 && back[0].to == 0.375, "a clip that runs backwards walks back");
    }
    {
        DebuggerCore core = recorder();
        core.clip(1, kSoldier, clip("reload", 1, 3), "", "");
        core.sample(1, kSoldier, look("reload", 0.1));
        core.sample(1.5, kSoldier, look("reload", 0.4));
        core.sample(1.55, kSoldier, look("reload", 0.0));
        check(has(core.findings(), "clip.restarts: reload"), "a clip that begins again is found");
    }
    {
        DebuggerCore core = recorder();
        core.clip(1, kSoldier, clip("run", 1, 1, true), "", "");
        core.sample(1, kSoldier, look("run"));
        Event hurt;
        hurt.kind = "soldier.hurt_by";
        hurt.time = 1.1;
        hurt.source = kSoldier;
        hurt.set("part", "left_arm");
        core.event(hurt, "knowledge");
        core.sample(1.2, kSoldier, look("run"));
        core.sample(1.6, kSoldier, look("run"));
        check(has(core.findings(), "hit.no_reaction: left_arm"), "a hit nobody reacts to is found");
        check(has(core.report(), "hit.no_reaction: 1"), "the report sums it up");
    }
    {
        // Where the time between a hit and its flinch goes.
        DebuggerCore core = recorder();
        const std::vector<std::string>& rows = core.rows();
        core.clip(1, kSoldier, clip("run", 1, 1, true), "", "");
        core.sample(1, kSoldier, look("run"));
        Event hurt;
        hurt.kind = "soldier.hurt_by";
        hurt.time = 2;
        hurt.source = kSoldier;
        core.event(hurt, "knowledge");
        core.clip(2, kSoldier, clip("flinch_arm", 2, 2), "", "");
        core.sample(2.05, kSoldier, look("run"));
        NpcLook half = look("flinch_arm", 0.05);
        half.shown_cycle = 0.05;
        LayerLook under;
        under.clip = "run";
        under.weight = 0.5;
        half.shown_blends = {under};
        core.sample(2.1, kSoldier, half);
        check(!has(rows, "\"latency\""), "the row waits for the blend");
        half.shown_blends.clear();
        core.sample(2.15, kSoldier, half);
        core.sample(2.2, kSoldier, half);
        check(std::count_if(rows.begin(), rows.end(), [](const std::string& line) {
                  return line.find("\"latency\"") != std::string::npos;
              }) == 1 && has(rows, "shown_under") && has(rows, "full_after_s"),
              "1 row tells how late a hit showed and how far in");
        check(has(rows, "\"first_by\":\"server clip\""), "without a jolt the wait is for the server's clip");
        Event jolt;
        jolt.kind = "actuation.jolt";
        jolt.source = kSoldier;
        jolt.time = 3.05;
        jolt.set("by", "shot").set("asked_ago_s", 0.1).set("seconds", 0.6);
        jolt.set("moves_after_s", 0.01).set("full_after_s", 0.04);
        hurt.time = 3;
        core.event(hurt, "knowledge");
        core.clip(3, kSoldier, clip("flinch_leg", 3, 2), "", "");
        core.event(jolt, "jolt");
        NpcLook next = look("flinch_leg", 0.05);
        core.sample(3.1, kSoldier, next);
        check(has(rows, "\"first_by\":\"shot\"") && has(rows, "\"first_move_s\":0.01") &&
                  has(rows, "\"clear_s\":0.04") && has(rows, "jolt_before_hit_s"),
              "the row tells how long after his shot the player saw it move");
    }
    {
        // Who is at work is put down for jobs, events and refusals.
        Kernel kernel;
        std::vector<std::string> seen;
        check(!kernel.tracing(), "nobody traces by default");
        kernel.tracer([&](const Event& event) { seen.push_back(event.kind + " " + std::string(acting())); });
        {
            const Acting who("member");
            Event event;
            event.kind = "test.event";
            kernel.publish(event);
        }
        check(seen == std::vector<std::string>{"test.event member"}, "an event is traced once, with who published it");
        check(acting().empty(), "nobody is at work afterwards");
    }
    {
        DebuggerCore core = recorder();
        Event refused;
        refused.kind = "trace.refused";
        refused.time = 1;
        refused.source = kSoldier;
        refused.set("topic", "order").set("reason", "he is gone or dead");
        core.event(refused, "member");
        core.event(refused, "member");
        check(core.rows().size() == 1, "the same answer again is not written again");
        check(has(core.report(), "2x"), "and is counted");
    }
    {
        DebuggerCore core = recorder();
        NpcLook seen = look("run");
        seen.alive = true;
        seen.shown = false;
        seen.layers = {LayerLook{0, "add_face_calm"}};
        core.sample(1, kSoldier, seen);
        core.sample(2, kSoldier, seen);
        check(!has(core.findings(), "face.none"), "a man with a face is fine");
        core.layer(2, kSoldier, 0, "wave", "member", "");
        seen.layers = {LayerLook{0, "wave"}};
        core.sample(3, kSoldier, seen);
        core.sample(3.5, kSoldier, seen);
        check(has(core.findings(), "face.none: in the game, after add_face_calm"), "one without is found");
        check(has(core.rows(), "wave by member"), "with what took its layer");
        seen.alive = false;
        core.sample(9, kSoldier, seen);
        check(has(core.report(), "7: 0.5 of 2.5 s, 1x, longest 0.5 s"), "and the report counts it while he lives");
    }
    {
        DebuggerCore core = recorder();
        NpcLook seen = look("run");
        seen.alive = true;
        core.sample(1, kSoldier, seen);
        core.sample(31, kSoldier, seen);
        core.clip(31, kSoldier, clip("run", 1, 1, true), "", "");
        Event hurt;
        hurt.kind = "soldier.hurt_by";
        hurt.time = 31;
        hurt.source = kSoldier;
        hurt.set("part", "left_arm");
        core.event(hurt, "knowledge");
        core.sample(61, kSoldier, seen);
        check(has(core.report(), "Watched: 1 soldier-minutes"), "the report says how long soldiers were watched");
        check(has(core.report(), "hit.no_reaction: 1, 1 per soldier-minute"), "and gives each finding as a rate");
        seen.alive = false;
        core.sample(121, kSoldier, seen);
        check(has(core.report(), "Watched: 1 soldier-minutes"), "a dead man does not count");
    }
    {
        const std::vector<std::string> rows = model_rows("grunt", {ModelClipRow{clip("run", 1, 1, true)}}, {{1, 2, "turn"}});
        check(rows.size() == 3 && has(rows, "\"from_node\":1,\"to_node\":2,\"clip\":\"turn\""), "the ways of a model");
    }
}

const npci_tests::Suite suite("debugger", run);
} // namespace
