// Tests of plugins/npc_intellect/senses: how long noticing takes, what a noise tells, which of the game's silent
// reports are held back, and what script reads and sets of it.
#include "../plugins/npc_intellect/data/settings_json.hpp"
#include "../plugins/npc_intellect/kernel/kernel.hpp"
#include "../plugins/npc_intellect/kernel/registry.hpp"
#include "../plugins/npc_intellect/senses/perception_core.hpp"
#include "../plugins/npc_intellect/senses/senses_board.hpp"
#include "../plugins/npc_intellect/senses/sound_ways.hpp"
#include "../plugins/npc_intellect/world/sound_walls.hpp"
#include "npc_intellect_tests.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

using namespace npci;
using npci_tests::check;

namespace
{
constexpr Handle kSoldier = 1;
constexpr Handle kMate = 2;
constexpr Handle kOpponent = 100;

std::string shipped_text()
{
    std::string text;
    read_file(npci_tests::profile_folder() / "senses.json", text);
    return text;
}

SensesSettings shipped()
{
    SensesSettings settings;
    Problems problems;
    read_senses_settings(shipped_text(), settings, problems);
    return settings;
}

WriteReasons reasons()
{
    WriteReasons result;
    result.seen = 0;
    result.heard = 1;
    result.hurt = {2, 3};
    result.told = 4;
    result.given = 7;
    return result;
}

// Walls across the x axis. A line that begins inside one only meets the next, as in the game.
struct WallRays final : spatial::TraceSource
{
    struct One
    {
        float from, to;
        const char* surface;
    };
    std::vector<One> walls;
    int lines = 0;

    spatial::Hit line(const Vec3& from, const Vec3& to, spatial::Ray, Handle) override
    {
        ++lines;
        const float way = to.x > from.x ? 1.0f : -1.0f;
        spatial::Hit best;
        best.position = to;
        for (std::size_t i = 0; i < walls.size(); ++i)
        {
            const float face = way > 0 ? walls[i].from : walls[i].to;
            if ((face - from.x) * way < 0 || (to.x - face) * way < 0 || (best.position.x - face) * way < 0)
                continue;
            best.hit = true;
            best.position.x = face;
            best.normal = {-way, 0, 0};
            best.surface = static_cast<int>(i);
        }
        return best;
    }
    spatial::Hit hull(const Vec3& from, const Vec3& to, const Vec3&, const Vec3&, spatial::Ray kind, Handle who) override
    {
        return line(from, to, kind, who);
    }
    std::string surface_name(int surface) const override
    {
        return walls[static_cast<std::size_t>(surface)].surface;
    }
};

void wall_tests(const SensesSettings& settings)
{
    WallRays rays;
    const Vec3 ear{0, 0, 60}, source{1000, 0, 60};
    check(walls_between(rays, source, ear).empty(), "walls: nothing is in the open");
    rays.walls = {{100, 116, "concrete"}, {300, 300, "glass"}, {500, 520, "metal"}, {510, 540, "wood"}};
    const std::vector<Wall> walls = walls_between(rays, source, ear);
    check(walls.size() == 3 && walls[0].surface == "wood" && std::abs(walls[0].thickness - 40) < 0.1f &&
              walls[1].surface == "glass" && walls[1].thickness < 0.1f && walls[2].surface == "concrete" &&
              std::abs(walls[2].thickness - 16) < 0.1f,
          "walls: each has its thickness and surface, a sheet has none, and what overlaps is 1");

    const WallSettings& rows = settings.hearing.walls;
    check(rows.enabled && !rows.materials.empty() && rows.materials.back().surfaces.empty(),
          "walls: the shipped file has a row for everything else");
    check(wall_share(rows, "concrete_block", 16) < wall_share(rows, "wood", 16) &&
              wall_share(rows, "wood", 16) < wall_share(rows, "glass_breakable", 1) &&
              wall_share(rows, "metalgrate", 100) == 1,
          "walls: some materials muffle more than others");
    check(wall_share(rows, "wood", 32) < wall_share(rows, "wood", 4) && wall_share(rows, "", 16) < 1,
          "walls: thicker ones muffle more, unknown ones as well");

    SoundWays ways;
    int looks = 0;
    ways.configure(rows);
    ways.set_look([&](const Vec3& from, const Vec3& to, SoundWays::Way& out) {
        ++looks;
        out.length = static_cast<double>(distance(from, to)) * 4;
        return true;
    });
    check(!ways.length(1, 2, source, ear, 5, false) && looks == 0, "walls: a job of the engine never looks itself");
    ways.tick(5);
    check(looks == 1 && ways.length(1, 2, source, ear, 5.1, false).value_or(0) == 4000,
          "walls: what it asked for is known after the next tick");
    check(ways.length(1, 2, source, ear, 5.2, true).value_or(0) == 4000 && looks == 1, "walls: known for a while");
    ways.length(1, 2, source + Vec3{static_cast<float>(rows.moved) + 10, 0, 0}, ear, 5.3, true);
    check(looks == 2, "walls: looked at again when one of them moved");
    ways.length(1, 2, source, ear, 5.3 + rows.again + 0.1, true);
    check(looks == 3, "walls: and after a while");
    WallSettings off = rows;
    off.enabled = false;
    ways.configure(off);
    check(ways.length(1, 2, source, ear, 9, true).value_or(0) == 1000 && looks == 3, "walls: can be switched off");

    SensesBoard board;
    board.configure(settings);
    SensesBoard::Emitter ship;
    ship.at = {500, 0, 0};
    ship.range = 1500;
    board.set_emitter("ship", ship);
    check(board.ambience({}, 5) > 1 && board.ambience({}, 5, [](const SensesBoard::Emitter&) { return 9000.0; }) == 0,
          "walls: they keep lasting noises out as well");
}

void advance(Kernel& kernel, SensesBoard& board, double now)
{
    kernel.begin_tick(now, -1, -1);
    board.tick(kernel, now);
    kernel.deliver(now);
}

void settings_tests()
{
    SensesSettings settings;
    Problems problems;
    check(read_senses_settings(shipped_text(), settings, problems) && problems.empty(),
          "senses: the shipped senses.json loads with 0 problems");
    for (const std::string& problem : problems)
        std::printf("  %s\n", problem.c_str());
    check(!settings.noises.empty() && settings.notice.least > 0, "senses: the shipped file names noises");
    problems.clear();
    settings.notice.least = 9;
    check(!read_senses_settings("[", settings, problems) && !problems.empty() && settings.notice.least == 9,
          "senses: a broken file is refused and changes nothing");

    check(step_range(Gait::Loud, 900, 200) == 900 && step_range(Gait::Walking, 900, 200) == 200 &&
              step_range(Gait::Walking, 90, 200) == 90 && step_range(Gait::Walking, 0, 200) == 200 &&
              step_range(Gait::Crouched, 900, 200) < 0,
          "senses: a walking step is heard only close by, a crouched one not at all");
}

void range_tests()
{
    const SensesSettings settings = shipped();
    Look look;
    look.angle = 0;
    look.speed = 100;
    look.person = -1;
    look.vigilance = Vigilance::idle;
    double before = -1;
    bool slower = true;
    for (const NoticeRange& range : settings.notice.ranges)
    {
        if (!(range.to > 0) || range.seconds < 0)
            continue;
        look.distance = static_cast<float>(range.to) - 1;
        const double takes = notice_time(settings.notice, look);
        slower = slower && takes > before && can_notice(settings, look);
        before = takes;
    }
    check(slower, "senses: each range farther out takes longer");
    look.distance = static_cast<float>(settings.notice.cone_length) - 1;
    check(!can_notice(settings, look), "senses: very far away nobody is made out");

    const HearingSettings& hearing = settings.hearing;
    check(loudness(hearing, 1000, 500) > loudness(hearing, 1000, 900) && !(loudness(hearing, 1000, 1100) > 1),
          "senses: a noise is louder up close");
    check(drowned(hearing, loudness(hearing, 500, 400), loudness(hearing, 5000, 400)) &&
              !drowned(hearing, loudness(hearing, 5000, 400), loudness(hearing, 500, 400)) &&
              !drowned(hearing, loudness(hearing, 500, 400), 0),
          "senses: a quiet noise is lost in a loud one, never the other way round");

    check(shot_share(settings.quiet_weapons, "mp_weapon_rspn101 optic_cq_hcog barrel_stabilizer_l1") < 1 &&
              shot_share(settings.quiet_weapons, "mp_weapon_rspn101 optic_cq_hcog") == 1 &&
              shot_share(settings.quiet_weapons, "") == 1,
          "senses: only a suppressed weapon is quieter");
    QuietWeapon own;
    own.weapon = "mp_weapon_rspn101";
    own.mod = "barrel_stabilizer_l1";
    own.sound = 0.9;
    std::vector<QuietWeapon> rows = settings.quiet_weapons;
    rows.insert(rows.begin(), own);
    check(shot_share(rows, "mp_weapon_rspn101 barrel_stabilizer_l1") == 0.9 &&
              shot_share(rows, "mp_weapon_car barrel_stabilizer_l1") < 0.9,
          "senses: a weapon can have a sound of its own");

    SensesBoard board;
    board.configure(settings);
    SensesBoard::Emitter ship;
    ship.range = 4000;
    ship.until = 10;
    board.set_emitter("ship", ship);
    check(board.ambience({500, 0, 0}, 5) > 1 && board.ambience({500, 0, 0}, 11) == 0,
          "senses: a lasting noise covers others until it ends");
    ship.until = -1;
    board.set_emitter("ship", ship);
    check(board.ambience({500, 0, 0}, 1000) > 1 && board.remove_emitter("ship") &&
              board.ambience({500, 0, 0}, 1000) == 0 && !board.remove_emitter("ship"),
          "senses: a noise without an end lasts until it is taken away");
}

void notice_tests()
{
    const SensesSettings settings = shipped();
    Look best;
    best.distance = 0;
    best.angle = 0;
    best.vigilance = Vigilance::combat;
    best.speed = settings.notice.fast_speed;
    best.known = true;
    best.person = -1;
    check(notice_time(settings.notice, best) <= 0, "senses: up close and in view somebody is made out at once");
    best.angle = settings.notice.edge_angle + 1;
    check(notice_time(settings.notice, best) >= settings.notice.least, "senses: but not from the corner of the eye");
    best.angle = 0;
    best.distance = 1200;
    check(notice_time(settings.notice, best) >= settings.notice.least && settings.notice.least > 0,
          "senses: beyond that nobody is faster than the least time");
    Look worse = best;
    worse.distance = 2000;
    worse.light = 0;
    worse.vigilance = Vigilance::idle;
    check(notice_time(settings.notice, worse) > notice_time(settings.notice, best),
          "senses: far, dark and idle take longer");
    worse = best;
    worse.disoriented = 1;
    check(notice_time(settings.notice, worse) > notice_time(settings.notice, best),
          "senses: a disoriented soldier takes longer");
    Look hidden = best;
    hidden.exposed = 0;
    check(!can_notice(settings, hidden), "senses: somebody nobody can see a part of is never noticed");
    hidden = best;
    hidden.concealed = true;
    hidden.distance = static_cast<float>(settings.zones.conceal_notice) + 1;
    check(!can_notice(settings, hidden), "senses: a concealed person is not noticed from afar");

    SensesBoard board;
    const Vec3 from;
    const Vec3 to{1200, 0, 0};
    check(board.look(kSoldier, kOpponent, best, from, to, true, 10) &&
              !board.look(kSoldier, kOpponent, best, from, to, false, 10),
          "senses: without settings the game's own delay decides");
    board.configure(settings);
    double noticed = -1;
    for (int step = 0; step < 100 && noticed < 0; ++step)
        if (board.look(kSoldier, kOpponent, best, from, to, true, 10 + step * 0.05))
            noticed = step * 0.05;
    check(noticed + 0.001 >= settings.notice.least, "senses: noticing takes at least the least time");
    check(board.sees(kSoldier, kOpponent, 10 + noticed) && !board.sees(kMate, kOpponent, 10 + noticed),
          "senses: only the one who looked sees");
    check(!board.sees(kSoldier, kOpponent, 11 + noticed + settings.notice.forget_after),
          "senses: a look that ended is no sight");
    check(!board.look(kSoldier, kOpponent, best, from, to, true, 20 + noticed),
          "senses: after a pause noticing starts over");

    bool early = false;
    for (int step = 0; step < 100; ++step)
        early = early || board.look(kMate, kOpponent, best, from, to, false, 10 + step * 0.05);
    check(!early, "senses: nobody notices before the game's own delay is over");
}

void gate_tests()
{
    const SensesSettings settings = shipped();
    Kernel kernel;
    SensesBoard board;
    board.configure(settings);
    advance(kernel, board, 10);
    check(board.percepts().empty() && board.seen_now(kSoldier, 10).empty(),
          "senses: nothing is perceived without a perception");

    MemoryWrite write;
    write.reason = 4;
    write.has_reporter = true;
    write.talks = true;
    Percept word;
    word.observer = kSoldier;
    word.target = kOpponent;
    word.speaker = kMate;
    word.position = {500, 0, 0};
    word.time = 10;
    check(board.written(reasons(), write, word, {}).answer == WriteAnswer::pass && !board.gated(),
          "senses: nothing is held back while nobody delivers it by voice");
    board.set_delivery(true);
    advance(kernel, board, 10.1);
    check(board.gated() && board.written(reasons(), write, word, {}).answer == WriteAnswer::hold && board.held() == 1,
          "senses: a silent report of a teammate is held back");
    advance(kernel, board, 10.2);
    check(board.percepts().empty(), "senses: what was held back is not perceived");
    MemoryWrite own = write;
    own.own_report = true;
    check(board.written(reasons(), own, word, {}).answer == WriteAnswer::pass,
          "senses: what a voice said reaches the game's memory");
    advance(kernel, board, 10.3);
    check(board.percepts().empty(), "senses: the plugin's own report is no new perception");
    MemoryWrite silent = write;
    silent.talks = false;
    check(board.written(reasons(), silent, word, {}).answer ==
              (settings.sharing.needs_weapon ? WriteAnswer::pass : WriteAnswer::hold),
          "senses: those who do not talk keep the game's sharing");

    board.set_gate(kSoldier, false);
    check(!board.gate(kSoldier) && board.gate(kMate) &&
              board.written(reasons(), write, word, {}).answer == WriteAnswer::pass,
          "senses: 1 soldier's gate can be opened");
    board.set_gate(kSoldier, {});
    check(board.gate(kSoldier), "senses: a gate that is given back follows the settings");

    MemoryWrite seen = write;
    seen.reason = 0;
    seen.has_reporter = false;
    Percept sight = word;
    sight.speaker = kNoHandle;
    sight.time = 11;
    advance(kernel, board, 10.9);
    board.written(reasons(), seen, sight, {});
    advance(kernel, board, 11);
    check(board.percepts().size() == 1 && board.percepts()[0].sense == Sense::sight &&
              board.sees(kSoldier, kOpponent, 11),
          "senses: a sighting is perceived in the next tick");
    advance(kernel, board, 11.1);
    check(board.percepts().empty(), "senses: percepts last 1 tick");
}

void hearing_tests()
{
    const SensesSettings settings = shipped();
    Kernel kernel;
    std::vector<Event> events;
    kernel.listen([&](const Event& event) { events.push_back(event); });
    SensesBoard board;
    board.configure(settings);
    board.set_delivery(true);
    advance(kernel, board, 10);

    MemoryWrite heard;
    heard.reason = 1;
    heard.talks = true;
    Percept steps;
    steps.observer = kSoldier;
    steps.target = kOpponent;
    steps.position = {1000, 0, 0};
    steps.time = 10;
    const SensesBoard::Answer answer = board.written(reasons(), heard, steps, {});
    check(answer.answer == (settings.sharing.blur_heard ? WriteAnswer::blur : WriteAnswer::pass),
          "senses: the game gets the place as it is heard");
    advance(kernel, board, 10 + settings.hearing.react * 0.5);
    check(board.percepts().empty(), "senses: a noise is not understood at once");
    advance(kernel, board, 10.01 + settings.hearing.react);
    check(board.percepts().size() == 1 && board.percepts()[0].sense == Sense::hearing &&
              static_cast<double>(board.percepts()[0].error_radius) >= settings.hearing.least_error,
          "senses: a heard place carries an error");

    const HeardPlace exact = heard_place(settings.hearing, {}, {1000, 0, 0}, 0, 0);
    const HeardPlace off = heard_place(settings.hearing, {}, {1000, 0, 0}, 1, 1);
    const HeardPlace farther = heard_place(settings.hearing, {}, {3000, 0, 0}, 0, 0);
    check(distance(exact.position, off.position) > 0 && farther.error_radius > exact.error_radius,
          "senses: the error of a heard place grows with the distance");

    NoiseRow row;
    row.stimulus = "gunfire";
    row.places = false;
    events.clear();
    check(board.noise(kSoldier, {}, kOpponent, {800, 0, 0}, row, 20) &&
              !board.noise(kSoldier, {}, kOpponent, {800, 0, 0}, row, 20.1),
          "senses: the same noise again is no new sign");
    advance(kernel, board, 20.01);
    const std::size_t before = events.size();
    advance(kernel, board, 20.01 + settings.hearing.react);
    check(before == 0 && events.size() == 1 && events[0].kind == "perception.noise" &&
              events[0].text("stimulus") == "gunfire" && events[0].subject == kNoHandle,
          "senses: a noise is told a moment later and does not say whose it was");

    // The engine marks a player's step player and subtle, and says how far it carries.
    const auto step = std::find_if(settings.noises.begin(), settings.noises.end(), [](const NoiseRow& known) {
        return !known.ownerless && std::find_if(known.bits.begin(), known.bits.end(), [](const std::string& bit) {
                   return bit == "sound.player" || bit == "sound.subtle";
               }) != known.bits.end();
    });
    events.clear();
    if (step != settings.noises.end())
        board.noise(kSoldier, {}, kOpponent, {100, 0, 0}, *step, 30, 300);
    board.noise(kSoldier, {}, kOpponent, {100, 0, 0}, row, 30, 300);
    advance(kernel, board, 30.01 + settings.hearing.react);
    check(events.size() == 2 && events[0].text("stimulus") == "movement" && events[0].number("range") == 300 &&
              events[1].number("range") == 0,
          "senses: a step carries as far as the engine says");
}

void sound_way_tests()
{
    const SensesSettings settings = shipped();
    Kernel kernel;
    std::vector<Event> events;
    kernel.listen([&](const Event& event) { events.push_back(event); });
    SensesBoard board;
    board.configure(settings);
    const Vec3 door{0, 700, 0};
    bool direct = false;
    // Like the plugin's own function, which reads the wall settings from the board that asks it.
    board.set_sound([&](const Vec3&, const Vec3&, SensesBoard::SoundWay& out) {
        out.length = board.settings().hearing.react >= 0 ? 4000 : 0;
        out.from = door;
        out.direct = direct;
        return true;
    });
    MemoryWrite write;
    write.reason = 1;
    Percept heard;
    heard.observer = kSoldier;
    heard.target = kOpponent;
    heard.position = {800, 0, 0};
    heard.time = 10;
    board.written(reasons(), write, heard, {});
    advance(kernel, board, 10.05);
    advance(kernel, board, 10.05 + settings.hearing.react);
    check(board.percepts().size() == 1 && board.percepts()[0].has_heard_from &&
              distance(board.percepts()[0].heard_from, door) == 0 &&
              std::abs(static_cast<double>(board.percepts()[0].error_radius) - 4000 * settings.hearing.error_share) < 1,
          "senses: a sound around a corner comes from the opening and is as vague as its way is long");

    SensesBoard::Emitter engine;
    engine.range = 2000;
    engine.on = kOpponent;
    board.set_emitter("engine", engine);
    board.move_emitters(
        [&](Handle, Vec3& at) {
            at = {500, 0, 0};
            return board.emitters().size() == 1;
        },
        11);
    check(board.emitters().at("engine").at.x == 500 && board.ambience({}, 11, [&](const SensesBoard::Emitter& one) {
              return board.settings().hearing.react >= 0 ? static_cast<double>(one.at.x) : 0.0;
          }) > 1,
          "senses: functions from outside may ask the board that calls them");
    board.move_emitters([](Handle, Vec3&) { return false; }, 11);
    check(board.emitters().empty(), "senses: what made the noise is gone, so is the noise");

    NoiseRow row;
    row.stimulus = "gunfire";
    events.clear();
    board.noise(kSoldier, {}, kOpponent, {800, 0, 0}, row, 20);
    advance(kernel, board, 20.01 + settings.hearing.react);
    check(events.size() == 1 && events[0].number("distance") == 4000 && events[0].number("from_y") == 700,
          "senses: a noise tells how far its way was and where it came in");
    direct = true;
    events.clear();
    board.noise(kSoldier, {}, kOpponent, {800, 0, 0}, row, 30);
    advance(kernel, board, 30.01 + settings.hearing.react);
    check(events.size() == 1 && events[0].number("from_y", -1) == -1,
          "senses: a noise that comes straight names no opening");
}

void cloak_tests()
{
    const SensesSettings settings = shipped();
    Look look;
    look.angle = 0;
    look.vigilance = Vigilance::combat;
    const Vec3 to{static_cast<float>(settings.zones.conceal_notice) * 3, 0, 0};
    const auto noticed = [&](bool hidden) {
        SensesBoard board;
        board.configure(settings);
        if (hidden)
            board.set_cloaked({kOpponent});
        bool result = false;
        for (int step = 0; step < 200; ++step)
            result = board.look(kSoldier, kOpponent, look, {}, to, true, 10 + step * 0.05) || result;
        return result && board.looked_for().contains(kOpponent);
    };
    check(noticed(false) && !noticed(true), "senses: a cloaked opponent is not noticed from further off");
}

void zone_tests()
{
    const SensesSettings settings = shipped();
    ZoneTraits fire;
    fire.radius = 200;
    fire.harms = true;
    const ZoneAnswer leave = answer_zone(settings.zones, fire, nullptr);
    check(leave.leave && leave.keep_out > fire.radius && leave.watch.empty(), "senses: a harmful zone is left");
    ZoneTraits smoke;
    smoke.blocks_sight = true;
    const Vec3 last{50, 0, 0};
    const ZoneAnswer hold = answer_zone(settings.zones, smoke, &last);
    check(hold.hold_sector && !hold.leave && hold.watch.size() == 1 && distance(hold.watch[0], last) == 0,
          "senses: behind smoke the last perceived place is watched");
    ZoneTraits jump;
    jump.displaces = true;
    check(!answer_zone(settings.zones, jump, nullptr).search_near &&
              answer_zone(settings.zones, jump, &last).search_near,
          "senses: somebody never perceived is not searched for");
}

void script_tests()
{
    Kernel kernel;
    Registry registry;
    SensesBoard board;
    board.configure(shipped());
    kernel.begin_tick(10, -1, -1);
    Problems problems;
    register_senses(registry, board, kernel, &problems);
    check(problems.empty(), "senses: the registry takes every entry");

    std::string error;
    Value out;
    const auto same = [&](const char* name, std::uint64_t who, const Value& value) {
        error.clear();
        const std::string title = std::string("senses: script sets and reads back ") + name;
        check(registry.set(name, who, value, error) && registry.get(name, who, out, error) && out == value,
              title.c_str());
    };
    const auto refused = [&](const char* name, std::uint64_t who, const Value& value) {
        error.clear();
        const std::string title = std::string("senses: script gets a reason for a refused ") + name;
        check(!registry.set(name, who, value, error) && !error.empty(), title.c_str());
    };
    const auto works = [&](const char* name, const Value& args) {
        error.clear();
        const std::string title = std::string("senses: script calls ") + name;
        check(registry.call(name, args, out, error), title.c_str());
    };

    same("senses.pressure", kSoldier, Value::num(0.5));
    refused("senses.pressure", kSoldier, Value::num(2));
    check(registry.set("senses.pressure", kSoldier, Value(), error) && board.pressure(kSoldier) == 0,
          "senses: null gives the pressure back");
    same("senses.slowness", kSoldier, Value::num(-0.5));
    refused("senses.slowness", kSoldier, Value::num(-2));
    same("senses.share_gate", kSoldier, Value::flag(false));
    refused("senses.share_gate", kSoldier, Value::num(1));
    same("senses.share_gate_all", 0, Value::flag(false));
    refused("senses.share_gate_all", 0, Value::str("open"));
    same("senses.held_reports", 0, Value::num(3));
    refused("senses.held_reports", 0, Value::num(-1));
    Value rows = Value::array();
    rows.add(Value::object().set("who", Value::ent(kOpponent)).set("progress", Value::num(0.5)));
    check(registry.set("senses.notice", kSoldier, rows, error) && registry.get("senses.notice", kSoldier, out, error) &&
              out.list.size() == 1 && out.list[0].entity_or("who", kNoHandle) == kOpponent,
          "senses: script sets and reads back senses.notice");
    Value bad = Value::array();
    bad.add(Value::object().set("who", Value::ent(kOpponent)).set("progress", Value::num(3)));
    refused("senses.notice", kSoldier, bad);
    refused("senses.visible", kSoldier, Value::array());
    refused("senses.percepts", 0, Value::array());
    check(registry.get("senses.visible", kSoldier, out, error) && registry.get("senses.percepts", 0, out, error),
          "senses: script reads what is read-only");

    const auto pair = [] {
        return Value::object().set("soldier", Value::ent(kSoldier)).set("who", Value::ent(kOpponent));
    };
    works("senses.sees", pair());
    check(!out.boolean, "senses: script does not see what the soldier does not");
    works("senses.set_look", pair().set("exposed", Value::num(0.25)));
    works("senses.look", pair());
    check(out.number_or("exposed", 0) == 0.25, "senses: script reads the look it set");
    check(!registry.call("senses.set_look", pair().set("light", Value::num(4)), out, error) && !error.empty(),
          "senses: a look outside 0 to 1 is refused");
    works("senses.notice_time", Value::object().set("distance", Value::num(500)));
    check(out.number > 0, "senses: script is told a notice time above 0");
    works("senses.answer_zone", Value::object()
                                    .set("position", Value::vec({}))
                                    .set("radius", Value::num(100))
                                    .set("harms", Value::flag(true)));
    works("senses.make_noise", Value::object()
                                   .set("soldier", Value::ent(kSoldier))
                                   .set("ear", Value::vec({}))
                                   .set("position", Value::vec({400, 0, 0}))
                                   .set("stimulus", Value::str("movement")));
    check(out.boolean, "senses: a noise by script is heard");
}

const npci_tests::Suite suite("senses", [] {
    settings_tests();
    notice_tests();
    range_tests();
    gate_tests();
    hearing_tests();
    sound_way_tests();
    wall_tests(shipped());
    cloak_tests();
    zone_tests();
    script_tests();
});
} // namespace
