#include "fairness_core.hpp"

#include <algorithm>

#include "../actuation/number_fields.hpp"

namespace npci
{
const std::vector<std::string>& fairness_names()
{
    static const std::vector<std::string> names = {
        "most_damage",     "window_s",        "least_damage",        "cone_focus_s", "cone_unfocused_scale",
        "pattern_focus_s", "pattern_unseen_s", "pattern_unseen_scale", "reacquire_s",  "reacquire_suppress_s"};
    return names;
}

const FairnessRow* FairnessSettings::row(std::string_view id) const
{
    const auto at = std::find_if(rows.begin(), rows.end(), [&](const FairnessRow& each) { return each.id == id; });
    return at == rows.end() ? nullptr : &*at;
}

bool read_fairness_settings(std::string_view source, FairnessSettings& out, Problems& problems)
{
    rapidjson::Document document;
    if (!open_settings(source, "npc-intellect-fairness-v1", document, problems))
        return false;
    report_unknown_keys(document, {"format", "about", "use", "untouched", "task", "rows"}, "fairness.json", problems);
    FairnessSettings read;
    text(document, "use", read.use);
    text(document, "untouched", read.untouched);
    text(document, "task", read.task);
    const Json* const rows = member(document, "rows");
    if (!rows || !rows->IsArray())
    {
        problems.push_back("fairness.json: rows is missing");
        return false;
    }
    for (const Json& each : rows->GetArray())
    {
        FairnessRow row;
        if (!each.IsObject() || !text(each, "id", row.id) || row.id.empty())
        {
            problems.push_back("fairness.json: a row needs an id");
            return false;
        }
        for (const std::string& name : fairness_names())
        {
            const Json* const value = member(each, name.c_str());
            // The game stops with a script error at a time below 0 and at a cone that is narrower without focus.
            const double least = name == "cone_unfocused_scale" ? 1 : 0;
            if (!value || !value->IsNumber() || value->GetDouble() < least)
            {
                problems.push_back("fairness.json: row " + row.id + " needs the number " + name + ", " +
                                   (least > 0 ? "1" : "0") + " or more");
                return false;
            }
            row.values.emplace_back(name, value->GetDouble());
        }
        read.rows.push_back(std::move(row));
    }
    for (const std::string* const id : {&read.use, &read.untouched})
        if (!read.row(*id))
        {
            problems.push_back("fairness.json: there is no row \"" + *id + "\"");
            return false;
        }
    out = std::move(read);
    return true;
}

void FairnessCore::configure(FairnessSettings settings)
{
    settings_ = std::move(settings);
    changed_ = true;
}

void FairnessCore::level_start()
{
    changed_ = true;
    touched_ = false;
}

const FairnessRow* FairnessCore::wanted() const
{
    if (!changed_ || (!touched_ && settings_.use == settings_.untouched))
        return nullptr;
    return settings_.row(settings_.use);
}

void FairnessCore::given(const FairnessRow& row)
{
    changed_ = false;
    touched_ = row.id != settings_.untouched;
}

Event fairness_facts(const FairnessRow& row)
{
    Event facts;
    for (const auto& [name, value] : row.values)
        facts.set(name, value);
    return facts;
}
} // namespace npci
