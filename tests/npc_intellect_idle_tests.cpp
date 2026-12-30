// What soldiers do while they suspect nothing: the rows of idle.json, and that all of it ends at the first suspicion.
#include "../plugins/npc_intellect/data/settings_json.hpp"
#include "../plugins/npc_intellect/kernel/kernel.hpp"
#include "../plugins/npc_intellect/patrol/idle_core.hpp"
#include "npc_intellect_tests.hpp"

#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace npci;
using npci_tests::check;

namespace
{
constexpr Handle kMan = 1, kMate = 2;

struct Hands final : IdleWorld
{
    std::map<std::string, double> clips;
    std::set<std::string> uses;
    std::vector<std::string> played;
    std::vector<Vec3> taken;
    int cleared = 0, ways = 0;
    std::vector<double> bearings;
    Vec3 to;
    bool round_open = true;
    bool refuses = false, has_place = true, turned = false;
    LegState way = LegState::none;

    double clip_seconds(Handle, const std::string& clip) const override
    {
        const auto known = clips.find(clip);
        return known == clips.end() ? 0 : known->second;
    }
    bool play(Handle, const std::string& clip, const double* yaw) override
    {
        if (refuses)
            return false;
        played.push_back(clip);
        turned = yaw != nullptr;
        return true;
    }
    bool knows_use(const std::string& use) const override
    {
        return uses.count(use) > 0;
    }
    bool play_use(Handle, Handle mate, const std::string& use, double& seconds) override
    {
        if (uses.count(use) == 0)
            return false;
        played.push_back(use + (mate == kNoHandle ? "" : " with a mate"));
        seconds = 5;
        return true;
    }
    void clear(Handle) override
    {
        ++cleared;
    }
    bool find_place(const IdleMan&, const std::string&, double, const std::vector<Vec3>& others,
                    IdlePlace& out) override
    {
        taken = others;
        out = {{100, 0, 0}, 90};
        return has_place;
    }
    bool find_round(const IdleMan&, const Vec3& home, double radius, double degrees, Vec3& out) override
    {
        bearings.push_back(degrees);
        out = home + Vec3{static_cast<float>(radius), 0, 0};
        return round_open;
    }
    bool go(Handle, const Vec3& where, double) override
    {
        ++ways;
        to = where;
        way = LegState::moving;
        return true;
    }
    LegState leg(Handle) const override
    {
        return way;
    }
};

struct Post
{
    Kernel kernel;
    IdleLife life{kernel};
    Hands hands;
    std::vector<IdleMan> men;
    double now = 0;

    explicit Post(const char* rows, const char* more = "")
    {
        IdleSettings settings;
        Problems problems;
        const std::string all = std::string("{") + more + "\"rows\": [" + rows + "]}";
        check(read_idle_settings(all, settings, problems) && problems.empty(), "idle: the rows of the test are read");
        life.configure(std::move(settings));
        add(kMan, 0);
    }
    void add(Handle who, float x)
    {
        IdleMan man;
        man.who = who;
        man.at = {x, 0, 0};
        man.calm = man.free = true;
        men.push_back(man);
    }
    // He gets where he was sent.
    void arrive(double seconds)
    {
        men.front().at = hands.to;
        hands.way = LegState::arrived;
        run(seconds);
    }
    void run(double seconds)
    {
        for (const double end = now + seconds; now < end; now += 0.25)
            life.tick(hands, men, now);
    }
};

constexpr const char* kSeat =
    R"({"id": "sit", "still": 2, "pause": [100, 100], "place": "seat", "within": 300,
        "stay": {"clips": ["sit"], "seconds": [15, 15]}, "leave": {"clips": ["rise"]}, "alarm": {"clips": ["jump"]}})";

void machine_tests()
{
    for (const bool machine : {false, true})
    {
        Post post(kSeat);
        post.men.front().pastimes = !machine;
        post.hands.clips = {{"sit", 10}, {"rise", 4}, {"jump", 2}};
        const Vec3 before = post.hands.to;
        post.run(10);
        check((distance(before, post.hands.to) > 0) != machine, "idle: a man looks for a seat, a machine does not");
    }
}

void shipped_tests()
{
    std::string text_in;
    IdleSettings settings;
    Problems problems;
    check(read_file(npci_tests::profile_folder() / "idle.json", text_in) &&
              read_idle_settings(text_in, settings, problems) && problems.empty() && !settings.rows.empty(),
          "idle: the shipped idle.json loads without a problem");
    std::string places;
    rapidjson::Document world;
    std::string error;
    std::set<std::string> kinds;
    if (read_file(npci_tests::profile_folder() / "world.json", places) && parse_json(places, world, error))
        if (const Json* const rows = member(world, "clip_places"); rows && rows->IsArray())
            for (const Json& row : rows->GetArray())
                if (std::string id; text(row, "id", id))
                    kinds.insert(id);
    for (const IdleRow& row : settings.rows)
    {
        const std::string title = "idle: world.json has the place of the row " + row.id;
        check(row.place.empty() || kinds.count(row.place) == 1, title.c_str());
        for (const IdlePhase* const phase : {&row.enter, &row.stay, &row.leave, &row.alarm})
            for (const std::string& clip : phase->clips)
                check(clip.find("death") == std::string::npos, "idle: nobody plays dead");
    }
    IdleSettings wrong;
    Problems named;
    check(read_idle_settings(R"({"rows": [{"id": "a", "pause": [1, 2]}]})", wrong, named) && wrong.rows.empty() &&
              !named.empty(),
          "idle: a row with nothing to do is named and left out");
}

void seat_tests()
{
    Post post(kSeat);
    post.hands.clips = {{"sit", 10}, {"rise", 4}, {"jump", 2}};
    post.run(1.5);
    check(post.hands.ways == 0, "idle: he stands around for a while first");
    post.run(1.5);
    check(post.hands.ways == 1 && post.life.phase(kMan) == IdleLife::Phase::going && post.hands.played.empty(),
          "idle: then he goes to the seat");
    post.hands.way = LegState::arrived;
    post.run(1);
    check(post.life.doing(kMan) == "sit" && post.hands.played == std::vector<std::string>{"sit"} && post.hands.turned,
          "idle: there he sits down the way the seat faces");
    post.run(30);
    check(post.hands.played == std::vector<std::string>{"sit", "sit", "rise"} &&
              post.life.phase(kMan) == IdleLife::Phase::none,
          "idle: he sits as long as the row says and gets up again");
    post.run(50);
    check(post.hands.ways == 1, "idle: the pause keeps him from it");

    Post ordered(kSeat);
    ordered.hands.clips = {{"sit", 10}};
    ordered.men.front().ordered = true;
    ordered.run(10);
    check(ordered.hands.ways == 0, "idle: a man with an order does not leave his place");

    Post wanted(kSeat);
    wanted.hands.clips = {{"sit", 10}, {"rise", 4}};
    wanted.run(3);
    wanted.hands.way = LegState::arrived;
    wanted.run(1);
    wanted.men.front().wanted = true;
    wanted.run(120);
    check(wanted.hands.played == std::vector<std::string>{"sit", "rise"} && wanted.hands.ways == 1,
          "idle: a man with a post on the map gets up and does not wander off again");

    Post bare(kSeat);
    bare.run(10);
    check(bare.hands.ways == 0, "idle: without the clip in his model he does not go there");
}

void alarm_tests()
{
    Post post(kSeat);
    post.hands.clips = {{"sit", 10}, {"jump", 2}};
    post.run(3);
    post.hands.way = LegState::arrived;
    post.run(1);
    post.men.front().calm = false;
    post.hands.refuses = true;
    post.run(0.5);
    check(post.hands.cleared == 1 && post.life.phase(kMan) == IdleLife::Phase::alarm,
          "idle: the first suspicion ends it, and he tries to jump up");
    post.hands.refuses = false;
    post.run(0.25);
    check(post.hands.played.back() == "jump" && post.life.phase(kMan) == IdleLife::Phase::none,
          "idle: he jumps up as soon as the engine lets him");
    const std::size_t played = post.hands.played.size();
    post.run(200);
    check(post.hands.played.size() == played, "idle: while he suspects something he does none of it");

    Post stuck(kSeat);
    stuck.hands.clips = {{"sit", 10}, {"jump", 2}};
    stuck.run(3);
    stuck.hands.way = LegState::arrived;
    stuck.run(1);
    stuck.men.front().calm = false;
    stuck.hands.refuses = true;
    stuck.run(3);
    check(stuck.life.phase(kMan) == IdleLife::Phase::none, "idle: he does not try it for ever");
}

void company_tests()
{
    constexpr const char* const rows =
        R"({"id": "talk", "pause": [100, 100], "with": 120, "stay": {"use": "talk"}})";
    Post alone(rows);
    alone.hands.uses = {"talk"};
    alone.run(5);
    check(alone.hands.played.empty(), "idle: nobody talks to himself");
    Post pair(rows);
    pair.hands.uses = {"talk"};
    pair.add(kMate, 50);
    pair.run(2);
    check(pair.hands.played == std::vector<std::string>{"talk with a mate"} && pair.life.doing(kMate) == "talk",
          "idle: 2 mates take part in 1 clip");
    pair.run(10);
    check(pair.life.phase(kMan) == IdleLife::Phase::none && pair.life.phase(kMate) == IdleLife::Phase::none,
          "idle: and both are free after it");

    Post shy(R"({"id": "relief", "pause": [100, 100], "alone": 500, "stay": {"clips": ["relief"]}})");
    shy.hands.clips = {{"relief", 5}};
    shy.add(kMate, 100);
    shy.run(3);
    check(shy.hands.played.empty(), "idle: some things are only done alone");
    shy.men.back().at = {900, 0, 0};
    shy.run(1);
    check(!shy.hands.played.empty(), "idle: once the mate is far enough he does it");
}

void round_tests()
{
    constexpr const char* const kRound =
        R"({"id": "round", "pause": [100, 100], "round": {"points": [3, 3], "radius": [400, 400]},
            "stay": {"clips": ["look"], "seconds": [2, 2]}})";
    Post post(kRound, R"("home": 96, )");
    post.hands.clips = {{"look", 2}};
    post.run(1);
    check(post.hands.ways == 1 && post.life.walks(kMan) && post.hands.played.empty(), "idle: he sets out on his round");
    post.arrive(0.5);
    check(post.hands.played.size() == 1 && !post.life.walks(kMan), "idle: at a point of it he looks around");
    post.run(3);
    check(post.hands.ways == 2 && post.life.walks(kMan), "idle: then he goes on to the next");
    post.arrive(4);
    post.arrive(4);
    check(post.hands.played.size() == 3 && post.hands.bearings.size() == 3 &&
              post.life.phase(kMan) == IdleLife::Phase::back && post.hands.to.x == 0,
          "idle: after the last one he walks back to where he belongs");
    post.arrive(1);
    check(post.life.phase(kMan) == IdleLife::Phase::none, "idle: and is free there");

    Post walled(kRound, R"("home": 96, )");
    walled.hands.clips = {{"look", 2}};
    walled.hands.round_open = false;
    walled.run(1);
    check(walled.hands.ways == 0 && walled.life.phase(kMan) == IdleLife::Phase::none,
          "idle: with no way to any point there is no round");

    Post drawn(kRound, R"("home": 96, )");
    drawn.run(0.5);
    drawn.men.front().calm = false;
    drawn.men.front().at = {900, 0, 0};
    drawn.run(2);
    const int before = drawn.hands.ways;
    drawn.men.front().calm = true;
    drawn.run(0.5);
    check(before == 0 && drawn.hands.ways == 1 && drawn.life.phase(kMan) == IdleLife::Phase::back &&
              drawn.hands.to.x == 0,
          "idle: once a scare is over he walks back to where he was");
}

void visit_tests()
{
    constexpr const char* const kVisit =
        R"({"id": "visit", "pause": [100, 100], "visit": 900, "with": 100, "stay": {"use": "talk"}})";
    Post post(kVisit);
    post.hands.uses = {"talk"};
    post.add(kMate, 600);
    post.run(1);
    check(post.hands.ways >= 1 && post.hands.played.empty() && post.life.walks(kMan), "idle: he walks over to a mate");
    post.arrive(0.5);
    check(post.hands.played == std::vector<std::string>{"talk with a mate"} && post.life.doing(kMate) == "visit",
          "idle: and there they talk");

    Post late(kVisit);
    late.hands.uses = {"talk"};
    late.add(kMate, 600);
    late.men.back().scripted = false;
    late.run(0.25);
    late.men.back().free = false;
    late.arrive(1);
    check(late.hands.played.empty() && late.life.phase(kMan) == IdleLife::Phase::none,
          "idle: a mate who has something to do by then is left alone");
}

void arms_tests()
{
    constexpr const char* const kArms =
        R"({"id": "knife", "arms": "yes", "pause": [100, 100], "stay": {"clips": ["knife"]}},
           {"id": "doze", "arms": "no", "pause": [100, 100], "stay": {"clips": ["doze"]}})";
    for (const bool armed : {true, false})
    {
        Post post(kArms);
        post.hands.clips = {{"knife", 3}, {"doze", 3}};
        post.men.front().armed = armed;
        post.run(1);
        check(post.hands.played == std::vector<std::string>{armed ? "knife" : "doze"},
              "idle: a row can be for men with or without a weapon");
    }
}

const npci_tests::Suite suite("idle", [] {
    round_tests();
    visit_tests();
    arms_tests();
    shipped_tests();
    machine_tests();
    seat_tests();
    alarm_tests();
    company_tests();
});
} // namespace
