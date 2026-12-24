// Who may be executed from behind: the place, the alert level, what the soldier noticed, and how an offer ends.
#include "../plugins/npc_intellect/data/settings_json.hpp"
#include "../plugins/npc_intellect/stealth/stealth_core.hpp"
#include "npc_intellect_tests.hpp"

#include <string>
#include <vector>

using namespace npci;
using npci_tests::check;

namespace
{
constexpr Handle kMan = 1, kPlayer = 2, kOther = 3;

struct Stage final : StealthWorld
{
    double progress = 0;
    bool refuses = false;
    int offers = 0, withdrawals = 0;

    double noticed(Handle, Handle) const override
    {
        return progress;
    }
    bool offer(Handle, Handle) override
    {
        ++offers;
        return !refuses;
    }
    void withdraw(Handle, Handle) override
    {
        ++withdrawals;
    }
};

StealthSettings shipped()
{
    std::string text;
    StealthSettings out;
    Problems problems;
    const bool good = read_file(npci_tests::profile_folder() / "stealth.json", text) &&
                      read_stealth_settings(text, out, problems) && problems.empty();
    check(good && !out.pairs.empty(), "stealth: the shipped file is read without a problem");
    return out;
}

// He looks along +x, so straight behind him is -x.
StealthMan soldier()
{
    StealthMan man;
    man.who = kMan;
    man.team = 1;
    man.level = AlertLevel::relaxed;
    man.free = true;
    return man;
}

StealthPlayer behind(double units)
{
    return {kPlayer, {static_cast<float>(-units), 0, 0}, 2};
}

void place_tests(const StealthSettings& settings)
{
    check(off_behind({}, 0, {-50, 0, 0}) < 0.01 && off_behind({}, 0, {50, 0, 0}) > 179.9 &&
              off_behind({}, 90, {0, -50, 0}) < 0.01 && off_behind({}, 270, {0, 50, 0}) < 0.01,
          "stealth: behind follows where he faces");
    const auto offered = [&](const StealthMan& man, const StealthPlayer& player, double progress) {
        StealthCore core;
        core.configure(settings);
        Stage stage;
        stage.progress = progress;
        core.tick(stage, {man}, {player}, 1);
        return core.offered(man.who, player.who);
    };
    const double close = settings.within / 2;
    check(offered(soldier(), behind(close), 0), "stealth: a player behind an unaware soldier can execute him");
    check(!offered(soldier(), behind(-close), 0), "stealth: from the front he cannot");
    check(!offered(soldier(), behind(settings.within + 1), 0), "stealth: from too far away he cannot");
    check(!offered(soldier(), behind(close), settings.noticed), "stealth: a soldier who noticed him is safe");
    StealthMan man = soldier();
    man.level = AlertLevel::combat;
    check(!offered(man, behind(close), 0), "stealth: a soldier in combat is safe");
    man = soldier();
    man.free = false;
    check(!offered(man, behind(close), 0), "stealth: a soldier who has an enemy or no free body is safe");
    man = soldier();
    man.team = 2;
    check(!offered(man, behind(close), 0), "stealth: nobody executes his own side");
}

void offer_tests(const StealthSettings& settings)
{
    StealthCore core;
    core.configure(settings);
    Stage stage;
    const double edge = settings.within + settings.near_slack / 2;
    core.tick(stage, {soldier()}, {behind(settings.within)}, 1);
    core.tick(stage, {soldier()}, {behind(edge)}, 2);
    check(stage.offers == 1 && stage.withdrawals == 0, "stealth: an offer stands a little past its edge");
    core.tick(stage, {soldier()}, {behind(settings.within + settings.near_slack + 1)}, 3);
    core.tick(stage, {soldier()}, {behind(edge)}, 4);
    check(stage.offers == 1 && stage.withdrawals == 1, "stealth: once withdrawn it needs the inner edge again");

    core.tick(stage, {soldier()}, {behind(settings.within)}, 5);
    StealthMan man = soldier();
    man.level = AlertLevel::suspicious;
    core.tick(stage, {man}, {behind(settings.within)}, 6);
    check(stage.offers == 2 && stage.withdrawals == 2, "stealth: the first suspicion takes the offer back");

    StealthPlayer second = behind(settings.within / 2);
    second.who = kOther;
    core.tick(stage, {soldier()}, {behind(settings.within), second}, 7);
    core.began(kMan);
    core.tick(stage, {soldier()}, {behind(settings.within), second}, 8);
    check(stage.offers == 4 && stage.withdrawals == 2 && core.running(kMan) && !core.offered(kMan, kOther),
          "stealth: nothing is offered while his execution runs");
    core.over(kMan);
    core.gone(kMan);
    core.tick(stage, {}, {second}, 9);
    check(stage.withdrawals == 2 && !core.running(kMan), "stealth: a soldier who is gone leaves nothing behind");
}

void refusal_tests(const StealthSettings& settings)
{
    StealthCore core;
    core.configure(settings);
    Stage stage;
    stage.refuses = true;
    core.tick(stage, {soldier()}, {behind(1)}, 1);
    core.tick(stage, {soldier()}, {behind(1)}, 1 + settings.retry / 2);
    check(stage.offers == 1 && !core.offered(kMan, kPlayer), "stealth: a refused offer is not repeated at once");
    core.tick(stage, {soldier()}, {behind(1)}, 1 + settings.retry);
    check(stage.offers == 2, "stealth: a refused offer is tried again later");
}

void settings_tests()
{
    StealthSettings out;
    Problems problems;
    check(!read_stealth_settings(R"({"near":1,"behind":1,"noticed":1,"unaware":["combat"]})", out, problems),
          "stealth: combat is no level to be unaware at");
    StealthSettings next;
    problems.clear();
    check(read_stealth_settings(R"({"near":1,"behind":1,"noticed":1,"unaware":["relaxed"],"pairs":[{"attacker":"a"}]})",
                                next, problems) &&
              next.pairs.empty() && problems.size() == 1,
          "stealth: half a pair is left out and named");
}

void run()
{
    const StealthSettings settings = shipped();
    place_tests(settings);
    offer_tests(settings);
    refusal_tests(settings);
    settings_tests();
}

const npci_tests::Suite suite("stealth", run);
} // namespace
