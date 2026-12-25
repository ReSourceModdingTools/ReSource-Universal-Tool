// How forgiving the game is to a player whom NPCs shoot at, after the difficulty levels of Titanfall 2. Engine-free.
#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../data/settings_json.hpp"
#include "../kernel/kernel.hpp"

namespace npci
{
struct FairnessRow
{
    std::string id;
    std::vector<std::pair<std::string, double>> values; // every name of fairness_names()
};

struct FairnessSettings
{
    std::string use;       // the row in force
    std::string untouched; // the row with what the game sets itself at the start of a level
    std::string task;      // a row of script-bridge.json, empty: not used
    std::vector<FairnessRow> rows;

    const FairnessRow* row(std::string_view id) const;
};

const std::vector<std::string>& fairness_names();

// False when the text cannot be used at all.
bool read_fairness_settings(std::string_view text, FairnessSettings& out, Problems& problems);

// Which row the scripts still have to be given. A level begins with the game's own values, so the row that says the
// same is given only to take another one back.
class FairnessCore
{
  public:
    void configure(FairnessSettings settings);
    void level_start();
    const FairnessRow* wanted() const;
    void given(const FairnessRow& row);
    const FairnessSettings& settings() const { return settings_; }

  private:
    FairnessSettings settings_;
    bool changed_ = true; // the numbers of a row may differ although its name does not
    bool touched_ = false;
};

Event fairness_facts(const FairnessRow& row);
} // namespace npci
