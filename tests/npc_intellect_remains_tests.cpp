// Tests of plugins/npc_intellect/remains: who is remembered, the bodies, finding them, how long they stay and what
// script can reach.
#include "../plugins/npc_intellect/data/settings_json.hpp"
#include "../plugins/npc_intellect/remains/remains_core.hpp"
#include "npc_intellect_tests.hpp"

#include <algorithm>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace npci;
using npci_tests::check;

namespace
{
constexpr Handle kDead = 7;
constexpr Handle kFinder = 8;
constexpr Handle kBody = 70;

struct Ground final : RemainsHands
{
    std::map<Handle, Vec3> lying;
    std::string posed;
    double until = -1;

    bool pose(Handle, const std::string& clip, const Vec3&, double, double until_s) override
    {
        posed = clip;
        until = until_s;
        return true;
    }
    bool take_away(Handle body) override
    {
        return lying.erase(body) != 0;
    }
    bool where(Handle body, Vec3& out) const override
    {
        const auto at = lying.find(body);
        if (at == lying.end())
            return false;
        out = at->second;
        return true;
    }
};

struct Level
{
    Kernel kernel;
    Ground ground;
    RemainsCore core{kernel, ground};
    std::vector<Event> events;
    double now = 10;

    Level()
    {
        kernel.configure(KernelSettings());
        kernel.listen([this](const Event& event) { events.push_back(event); });
        tick();
    }
    void tick(double seconds = 0.05)
    {
        now += seconds;
        kernel.begin_tick(now, -1, -1);
        core.tick(now);
        kernel.deliver(now);
    }
    const Event* heard(std::string_view kind) const
    {
        const auto at = std::find_if(events.begin(), events.end(), [&](const Event& one) { return one.kind == kind; });
        return at == events.end() ? nullptr : &*at;
    }
};

void settings_tests()
{
    std::string shipped;
    read_file(npci_tests::profile_folder() / "remains.json", shipped);
    RemainsSettings settings;
    Problems problems;
    check(read_remains_settings(shipped, settings, problems) && problems.empty() && !settings.keep_bodies.empty() &&
              !settings.pose_body.empty() && !settings.remove_body.empty() && !settings.convar.empty() &&
              !settings.body_event.empty() && !settings.weapon_event.empty() && !settings.light_weapon.empty() && !settings.convars.empty(),
          "remains.json loads");
    RemainsSettings untouched;
    untouched.keep_seconds = 5;
    check(!read_remains_settings("{}", untouched, problems) && untouched.keep_seconds == 5 && !problems.empty(),
          "a file of another kind changes nothing");
}

void record_tests()
{
    Level field;
    field.core.died(kDead, {100, 0, 0}, 3, 2);
    field.core.died(kDead, {900, 0, 0}, 3, 2);
    field.tick();
    const std::vector<Remain> all = field.core.all();
    check(all.size() == 1 && all[0].was == kDead && all[0].squad == 3 && all[0].team == 2 && !all[0].found,
          "a dead soldier is remembered once");
    if (all.empty())
        return;
    const std::uint64_t id = all[0].id;
    const Event* const added = field.heard("remains.added");
    check(added && added->subject == kDead && added->has_position && added->number("team") == 2,
          "it is told who died, where and on which side");
    check(field.core.near({120, 0, 0}, 50).size() == 1 && field.core.near({500, 0, 0}, 50).empty(),
          "he is found by the place");
    check(field.core.mark_found(id, kFinder) && !field.core.mark_found(id, kFinder) &&
              !field.core.mark_found(id + 1, kFinder),
          "he is found once");
    field.tick();
    const Event* const found = field.heard("remains.found");
    check(found && found->source == kFinder && found->position.x == 100, "and it is told");
    check(field.core.body(id) == kNoHandle && !field.core.is_body(kNoHandle), "without a body only the place is known");
    field.core.clear();
    check(field.core.all().empty(), "a new level begins without them");
}

void body_tests()
{
    for (const bool body_first : {false, true})
    {
        Level field;
        field.ground.lying[kBody] = {100, 0, 0};
        if (body_first)
            field.core.left_body(kDead, kBody);
        field.core.died(kDead, {100, 0, 0}, 3, 2);
        if (!body_first)
            field.core.left_body(kDead, kBody);
        const std::uint64_t id = field.core.all().at(0).id;
        check(field.core.body(id) == kBody && field.core.is_body(kBody),
              body_first ? "a body told before the death belongs to it" : "a body told after the death belongs to it");
        check(field.core.pose_body(kBody, "dragged", {0, 0, 0}, 90, 2) && field.ground.posed == "dragged" &&
                  field.ground.until == 2 && !field.core.pose_body(kFinder, "dragged", {0, 0, 0}, 90, 2),
              "a body plays a clip, nobody else does");
        field.ground.lying[kBody] = {300, 0, 0};
        field.tick();
        check(field.core.near({300, 0, 0}, 10).size() == 1, "the record goes where the clip carried it");
        field.ground.lying.clear();
        field.tick();
        check(field.core.body(id) == kNoHandle && field.core.near({300, 0, 0}, 10).size() == 1,
              "when the game takes the body the place stays known");
    }
    Level field;
    field.ground.lying[kBody] = {100, 0, 0};
    field.core.left_body(kDead, kBody);
    field.core.died(kDead, {100, 0, 0}, 3, 2);
    const std::uint64_t id = field.core.all().at(0).id;
    check(field.core.remove(id) && field.ground.lying.empty() && field.core.all().empty() && !field.core.remove(id),
          "a record is removed with its body");
}

void time_tests()
{
    Level field;
    field.core.died(kDead, {100, 0, 0}, 3, 2);
    field.tick(100000);
    check(field.core.all().size() == 1, "0 seconds keep them for the whole level");
    RemainsSettings settings;
    settings.keep_seconds = 20;
    field.core.configure(settings);
    field.core.died(kFinder, {0, 0, 0}, 3, 2);
    field.tick();
    check(field.core.all().size() == 1 && field.core.all()[0].was == kFinder, "else the old ones go first");
}

void entry_tests()
{
    Level field;
    Registry registry;
    Problems problems;
    register_remains(registry, field.core, &problems);
    check(problems.empty(), "every entry is taken");
    field.core.died(kDead, {100, 0, 0}, 3, 2);
    Value out;
    std::string error;
    check(registry.call("remains.all", Value::object(), out, error) && out.list.size() == 1 &&
              out.list[0].number_or("team", 0) == 2,
          "script reads who lies where");
    Value args = Value::object();
    args.set("id", Value::num(out.list.empty() ? 0 : out.list[0].number_or("id", 0)));
    check(registry.call("remains.remove", args, out, error) && field.core.all().empty() &&
              !registry.call("remains.remove", args, out, error) && !error.empty(),
          "script removes one");
}

const npci_tests::Suite suite("remains", [] {
    settings_tests();
    record_tests();
    body_tests();
    time_tests();
    entry_tests();
});
} // namespace
