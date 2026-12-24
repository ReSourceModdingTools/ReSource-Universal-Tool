// Guard posts and patrol paths of the map: how they are read, who gets them, and how he stands and walks there.
#include "../plugins/npc_intellect/data/settings_json.hpp"
#include "../plugins/npc_intellect/patrol/duty_core.hpp"
#include "npc_intellect_tests.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace npci;
using npci_tests::check;

namespace
{
constexpr double kStep = 0.25;
constexpr float kSpeed = 100;

// Everybody walks straight and as fast as the others.
struct Ground final : DutyWorld
{
    struct Way
    {
        Vec3 to;
        double arrive = 0;
        LegState state = LegState::none;
    };
    std::vector<DutyMan> men;
    std::map<Handle, Way> ways;
    std::set<Handle> guards;
    std::vector<std::pair<Handle, Vec3>> sent;
    std::vector<Vec3> closed; // no way leads there
    double now = 0;

    bool shut(const Vec3& to) const
    {
        return std::any_of(closed.begin(), closed.end(), [&](const Vec3& at) { return distance(at, to) < 1; });
    }
    DutyMan& man(Handle who)
    {
        return *std::find_if(men.begin(), men.end(), [&](const DutyMan& at) { return at.who == who; });
    }
    double travel(const DutyMan& from, const Vec3& to) override
    {
        return shut(to) ? -1 : static_cast<double>(distance(from.at, to) / kSpeed);
    }
    bool go(Handle who, const Vec3& to, double arrive) override
    {
        sent.push_back({who, to});
        ways[who] = {to, arrive, shut(to) ? LegState::failed : LegState::moving};
        return true;
    }
    void stop(Handle who) override
    {
        ways.erase(who);
    }
    LegState leg(Handle who) const override
    {
        const auto at = ways.find(who);
        return at == ways.end() ? LegState::none : at->second.state;
    }
    void face(Handle who, const Vec3&, double yaw, double) override
    {
        man(who).yaw = yaw;
    }
    void guard(Handle who, bool on) override
    {
        if (on)
            guards.insert(who);
        else
            guards.erase(who);
    }

    void run(DutyCore& core, double seconds)
    {
        for (const double end = now + seconds; now < end; now += kStep)
        {
            for (DutyMan& at : men)
            {
                const auto way = ways.find(at.who);
                at.moving = way != ways.end() && way->second.state == LegState::moving;
                if (!at.moving)
                    continue;
                const Vec3 left = way->second.to - at.at;
                const float far = length(left), step = kSpeed * static_cast<float>(kStep);
                at.at = far <= step ? way->second.to : at.at + left * (step / far);
                if (static_cast<double>(distance(at.at, way->second.to)) <= way->second.arrive)
                    way->second.state = LegState::arrived;
            }
            core.tick(*this, men, now);
        }
    }
    // The places a man was sent to, the same one once in a row.
    std::vector<float> stops(Handle who) const
    {
        std::vector<float> out;
        for (const auto& [he, to] : sent)
            if (he == who)
                out.push_back(to.x + to.y * 10);
        return out;
    }
};

DutyMan soldier(Handle who, const Vec3& at, std::string name = {}, std::string squad = {}, std::uint32_t group = 1)
{
    DutyMan man;
    man.who = who;
    man.squad = group;
    man.at = at;
    man.calm = man.free = true;
    if (!name.empty())
        man.names.push_back(std::move(name));
    if (!squad.empty())
        man.squads.push_back(std::move(squad));
    return man;
}

DutyNode node(std::string name, const Vec3& at, std::string next = {}, std::string owner = {}, double yaw = 0)
{
    DutyNode out;
    out.name = std::move(name);
    out.next = std::move(next);
    out.owner = std::move(owner);
    out.at = at;
    out.yaw = yaw;
    return out;
}

DutySettings shipped()
{
    std::ifstream file(npci_tests::profile_folder() / "duty.json", std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(file)), {});
    DutySettings out;
    Problems problems;
    check(read_duty_settings(text, out, problems) && problems.empty(), "duty: the shipped file is read without a complaint");
    return out;
}

void files()
{
    const DutySettings set = shipped();
    check(set.posts.classes == std::vector<std::string>{"info_guard_post"} &&
              set.posts.found_as == std::vector<std::string>{"info_target"} &&
              set.points.classes == std::vector<std::string>{"path_patrol_point"} && set.owner_key == "rb_duty_for",
          "duty: the classes and keys the editor writes");
    std::string text, error;
    rapidjson::Document editor;
    const bool read = read_file("foundation/profiles/rebuild/guard-duty.json", text) && parse_json(text, editor, error);
    check(read, "duty: the names of the editor can be read");
    if (read)
    {
        const auto word = [&](const char* key) {
            const Json* value = member(editor, key);
            return value && value->IsString() ? std::string(value->GetString()) : std::string();
        };
        const auto list = [&](const char* key) {
            std::vector<std::string> all;
            if (const Json* value = member(editor, key); value && value->IsArray())
                for (const Json* v = value->Begin(); v != value->End(); ++v)
                    all.push_back(v->GetString());
            return all;
        };
        check(set.posts.classes.front() == word("post") && set.points.classes.front() == word("point") &&
                  set.name_key == word("name") && set.next_key == word("next") && set.owner_key == word("owner") &&
                  set.soldier_names == list("soldier_names") && set.squad_names == list("soldier_squads"),
              "duty: the editor writes the classes and keys the plugin reads");
    }
    DutySettings out;
    Problems problems;
    check(!read_duty_settings("{}", out, problems) && !problems.empty(), "duty: a file without keys is refused");
}

void links()
{
    const auto ways = ways_of({node("b", {100, 0, 0}, "c"), node("a", {0, 0, 0}, "B", "alpha"), node("c", {100, 100, 0}),
                               node("r1", {0, 0, 9}, "r2"), node("r2", {9, 0, 9}, "r1", "beta"),
                               node("l1", {0, 9, 0}, "l2"), node("l2", {1, 9, 0}, "l3"), node("l3", {2, 9, 0}, "l2"),
                               node("alone", {5, 5, 5}, "alone")});
    check(ways.size() == 4, "duty: 4 paths");
    if (ways.size() != 4)
        return;
    check(ways[0].points.size() == 3 && ways[0].loop == -1 && ways[0].owner == "alpha" && ways[0].points[1].x == 100,
          "duty: an open path begins where nobody links to, whatever the order in the map");
    check(ways[1].points.size() == 3 && ways[1].loop == 1, "duty: a path can end in a ring");
    check(ways[2].points.size() == 1 && ways[2].loop == -1, "duty: a point linked to itself is just a place");
    check(ways[3].points.size() == 2 && ways[3].loop == 0 && ways[3].owner == "beta", "duty: a closed path");
}

void post()
{
    DutyCore core;
    core.configure(shipped());
    Ground ground;
    ground.men = {soldier(1, {0, 0, 0}, "guard_a"), soldier(2, {400, 0, 0}, "guard_b")};
    core.placed(ground, {node("post", {500, 0, 0}, {}, "Guard_A", 90)}, {});
    ground.run(core, 8);
    check(core.holds(1) && !core.holds(2), "duty: a post goes to the soldier it names, not to the nearest");
    check(distance(ground.man(1).at, {500, 0, 0}) <= 24 && ground.guards.count(1) && ground.man(1).yaw == 90,
          "duty: he walks there, looks the way of the post and stands guard");
    check(ground.sent.size() == 1, "duty: 1 walk is enough");

    ground.man(1).calm = false;
    ground.run(core, kStep);
    check(!ground.guards.count(1) && core.holds(1), "duty: at a suspicion he drops his stance and keeps the post");
    ground.man(1).at = {0, 300, 0};
    ground.ways.clear();
    ground.run(core, 2);
    check(ground.sent.size() == 1, "duty: nobody walks to a post in a fight");
    ground.man(1).calm = true;
    ground.run(core, 10);
    check(ground.guards.count(1) && distance(ground.man(1).at, {500, 0, 0}) <= 24, "duty: afterwards he goes back");

    core.placed(ground, {node("post", {500, 0, 0}, {}, "Guard_A", 90)}, {});
    check(core.holds(1), "duty: reading the same map again changes nothing");
    ground.men.erase(ground.men.begin());
    ground.run(core, 5);
    check(!core.holds(1) && !core.holds(2), "duty: a post with a name waits for nobody else");
}

void open_post()
{
    DutyCore core;
    core.configure(shipped());
    Ground ground;
    ground.men = {soldier(1, {0, 0, 0}), soldier(2, {300, 0, 0}, {}, "red"), soldier(3, {900, 0, 0}, {}, "red")};
    core.placed(ground, {node("any", {200, 0, 0}), node("red", {1000, 0, 0}, {}, "red")}, {});
    ground.run(core, 2);
    check(core.holds(3) && !core.holds(1) && !core.holds(2), "duty: who just arrived takes no open post, a squad's own at once");
    ground.run(core, 6);
    check(core.holds(2) && !core.holds(1), "duty: the nearest one takes an open post");
    ground.men.erase(ground.men.begin() + 1);
    ground.run(core, 6);
    check(core.holds(1) && ground.guards.count(1), "duty: when he is gone the next one takes it");

    ground.closed = {{0, 900, 0}};
    const int far = core.add_post({{0, 900, 0}, 0, "red"});
    ground.run(core, 3);
    check(core.men_of(far).empty(), "duty: nobody is sent where no way leads");
    ground.closed.clear();
    core.add_post({{900, 50, 0}, 0, "red"});
    ground.run(core, 20);
    const std::vector<Handle> men = core.men_of(core.duty_of(3));
    check(men.size() == 1 && core.remove(ground, core.duty_of(3)) && !ground.guards.count(3),
          "duty: a post taken away ends the stance");
}

void closed_path()
{
    DutyCore core;
    core.configure(shipped());
    Ground ground;
    ground.men = {soldier(1, {10, 0, 0}, "walker")};
    core.placed(ground, {}, {node("a", {0, 0, 0}, "b", "walker"), node("b", {200, 0, 0}, "c"),
                             node("c", {200, 200, 0}, "a")});
    ground.run(core, 20);
    const std::vector<float> want = {200, 2200, 0, 200, 2200, 0};
    const std::vector<float> got = ground.stops(1);
    check(got.size() >= want.size() && std::equal(want.begin(), want.end(), got.begin()),
          "duty: a closed path is walked round and round");

    ground.man(1).calm = false;
    ground.run(core, 1);
    const std::size_t before = ground.sent.size();
    const float goal = ground.stops(1).back();
    ground.ways.clear();
    ground.man(1).calm = true;
    ground.run(core, 1);
    check(ground.sent.size() > before && ground.stops(1)[before] == goal, "duty: he goes on where he left the path");
}

void open_path()
{
    DutyCore core;
    core.configure(shipped());
    Ground ground;
    ground.men = {soldier(1, {0, 0, 0}, {}, "blue"), soldier(2, {-50, 0, 0}, {}, "blue"), soldier(3, {0, 50, 0}, {}, {}, 2)};
    core.placed(ground, {}, {node("a", {0, 0, 0}, "b", "BLUE"), node("b", {300, 0, 0}, "c"), node("c", {600, 0, 0})});
    ground.run(core, 40);
    const std::vector<float> want = {300, 600, 300, 0, 300};
    std::vector<float> got = ground.stops(1);
    check(got.size() >= want.size() && std::equal(want.begin(), want.end(), got.begin()),
          "duty: an open path is walked to its end and back");
    check(core.holds(2) && !core.holds(3), "duty: the whole squad walks its path, nobody else");
    const std::vector<float> behind = ground.stops(2);
    check(std::find(behind.begin(), behind.end(), 228.0f) != behind.end() &&
              std::find(behind.begin(), behind.end(), 372.0f) != behind.end(),
          "duty: the second man keeps his distance behind, on the way there and back");

    ground.closed = {{600, 0, 0}};
    ground.sent.clear();
    ground.run(core, 40);
    const std::vector<float> round = ground.stops(1);
    check(std::count(round.begin(), round.end(), 0.0f) > 1, "duty: a point nobody can get to is left out");
}

void engine_path()
{
    DutyCore core;
    core.configure(shipped());
    Ground ground;
    ground.men = {soldier(1, {0, 0, 0}), soldier(2, {50, 0, 0})};
    ground.man(1).engine_ways = {"A"};
    core.placed(ground, {node("post", {0, 50, 0})}, {node("a", {0, 0, 0}, "b"), node("b", {300, 0, 0})});
    ground.run(core, 6);
    check(!core.holds(1) && core.holds(2), "duty: the game walks him already, so he gets no open post");
    check(core.men_of(core.duty_of(2)).size() == 1 && ground.guards.count(2), "duty: and nobody else gets his path");
}

const npci_tests::Suite suite("duty", [] {
    files();
    links();
    post();
    open_post();
    closed_path();
    open_path();
    engine_path();
});
} // namespace
