// Tests for the protection of players against NPCs: the shipped rows, and when the scripts are given one.
#include "../plugins/npc_intellect/data/settings_json.hpp"
#include "../plugins/npc_intellect/fairness/fairness_core.hpp"
#include "npc_intellect_tests.hpp"

#include <string>

using namespace npci;
using npci_tests::check;

namespace
{
void fairness_tests()
{
    std::string shipped;
    read_file(npci_tests::profile_folder() / "fairness.json", shipped);
    FairnessSettings settings;
    Problems problems;
    check(read_fairness_settings(shipped, settings, problems) && problems.empty() && !settings.task.empty() &&
              settings.rows.size() > 1,
          "fairness.json loads");
    check(settings.use == settings.untouched, "as shipped a player is protected no more than the game does it");
    if (settings.rows.size() < 2)
        return;

    FairnessCore core;
    core.configure(settings);
    core.level_start();
    check(!core.wanted(), "then the scripts are given nothing");

    std::string other;
    for (const FairnessRow& row : settings.rows)
        if (row.id != settings.untouched)
            other = row.id;
    FairnessSettings changed = settings;
    changed.use = other;
    core.configure(changed);
    const FairnessRow* row = core.wanted();
    check(row && row->id == other, "a chosen row is given");
    if (!row)
        return;
    check(fairness_facts(*row).number("most_damage") > 0, "with its numbers");
    core.given(*row);
    check(!core.wanted(), "once");
    core.level_start();
    check(core.wanted() != nullptr, "and again in the next level");
    core.given(*core.wanted());
    core.configure(settings);
    row = core.wanted();
    check(row && row->id == settings.untouched, "back at the game's own values these are given once");
    if (row)
        core.given(*row);
    check(!core.wanted(), "and then nothing any more");

    std::string broken = shipped;
    const std::string use = "\"use\": \"game\"";
    const auto at = broken.find(use);
    FairnessSettings kept = settings;
    if (at != std::string::npos)
        broken.replace(at, use.size(), "\"use\": \"nobody\"");
    check(at != std::string::npos && !read_fairness_settings(broken, kept, problems) && kept.use == settings.use,
          "a row that is not there changes nothing");
}

const npci_tests::Suite suite("fairness", [] { fairness_tests(); });
} // namespace
