#include "condition_core.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

namespace npci
{
namespace
{
template <typename T, std::size_t N>
bool named(const std::pair<const char*, T> (&all)[N], const std::string& name, T& out)
{
    const auto found =
        std::find_if(std::begin(all), std::end(all), [&](const auto& entry) { return name == entry.first; });
    if (found == std::end(all))
        return false;
    out = found->second;
    return true;
}

constexpr std::pair<const char*, ShakeCause> kCauses[] = {
    {"ordnance", ShakeCause::ordnance}, {"danger", ShakeCause::danger}, {"hurt", ShakeCause::hurt}};
constexpr std::pair<const char*, ShakeReach> kReaches[] = {
    {"all", ShakeReach::all}, {"line", ShakeReach::line}, {"eyes", ShakeReach::eyes}};

// The rows of a list, each with its own id for the messages.
template <typename Read>
void each_row(const Json* rows, const std::string& where, SettingsReport& report, Read read)
{
    if (!rows || !rows->IsArray())
    {
        report.errors.push_back(where + " needs a list of rows");
        return;
    }
    std::vector<std::string> ids;
    for (const Json& entry : rows->GetArray())
    {
        std::string id;
        if (entry.IsObject())
            text(entry, "id", id);
        const std::string place = where + "." + (id.empty() ? std::string("?") : id);
        if (id.empty() || std::find(ids.begin(), ids.end(), id) != ids.end())
            report.errors.push_back(place + " needs an id of its own");
        SettingsSection part(&entry, place, report);
        part.words("id", id);
        read(entry, part, id, place);
        ids.push_back(std::move(id));
    }
}
} // namespace

void read_disorientation_settings(const Json* object, DisorientationSettings& out, SettingsReport& report)
{
    SettingsSection section(object, "disorientation", report);
    section.number("memory_blur", out.memory_blur);
    out.rows.clear();
    each_row(section.nested("rows"), "disorientation.rows", report,
             [&](const Json&, SettingsSection& part, const std::string& id, const std::string& place) {
                 ShakeRow row;
                 row.id = id;
                 std::string from, reach;
                 part.words("from", from);
                 part.words("reach", reach);
                 if (!named(kCauses, from, row.from))
                     report.errors.push_back(place + ": from is ordnance, danger or hurt");
                 if (!named(kReaches, reach, row.reach))
                     report.errors.push_back(place + ": reach is all, line or eyes");
                 part.words("kind", row.kind);
                 if (row.kind.empty())
                     report.errors.push_back(place + " needs a kind");
                 part.number("radius", row.radius);
                 part.number("after", row.after);
                 part.positive("seconds", row.seconds);
                 part.share("strength", row.strength);
                 part.words("observed", row.observed);
                 out.rows.push_back(std::move(row));
             });
}

void read_damage_kind_settings(const Json* object, DamageKindSettings& out, SettingsReport& report)
{
    SettingsSection section(object, "damage_kinds", report);
    section.words("replaces", out.replaces);
    out.rows.clear();
    each_row(section.nested("rows"), "damage_kinds.rows", report,
             [&](const Json& entry, SettingsSection& part, const std::string& id, const std::string&) {
                 DamageKindRow row;
                 row.id = id;
                 part.nested("types");
                 part.nested("flags");
                 if (entry.IsObject())
                 {
                     row.types = texts(entry, "types");
                     row.flags = texts(entry, "flags");
                 }
                 part.words("stimulus", row.stimulus);
                 part.number("strength", row.strength);
                 out.rows.push_back(std::move(row));
             });
}

void read_body_parts(const Json* list, std::vector<BodyPart>& out, SettingsReport& report)
{
    out.clear();
    each_row(list, "body_parts", report,
             [&](const Json&, SettingsSection& part, const std::string& id, const std::string& place) {
                 BodyPart row;
                 row.id = id;
                 const Json* const groups = part.nested("groups");
                 if (!groups || !groups->IsArray())
                     report.errors.push_back(place + " needs the list groups");
                 else
                     for (const Json& group : groups->GetArray())
                         if (group.IsInt())
                             row.groups.push_back(group.GetInt());
                         else
                             report.errors.push_back(place + ".groups holds something that is no whole number");
                 out.push_back(std::move(row));
             });
}

void read_discovery_settings(const Json* object, DiscoverySettings& out, SettingsReport& report)
{
    SettingsSection section(object, "discovery", report);
    section.positive("interval", out.interval);
    section.number("range", out.range);
}

std::vector<std::string> bind_damage_kinds(
    DamageKindSettings& settings,
    const std::function<bool(const std::string& group, const std::string& name, std::int64_t& out)>& value)
{
    std::vector<std::string> lines;
    const auto bits = [&](const std::string& id, const std::string& group, const std::vector<std::string>& names) {
        std::int64_t all = 0;
        for (const std::string& name : names)
        {
            std::int64_t bit = 0;
            if (value(group, name, bit))
                all |= bit;
            else
                lines.push_back("damage_kinds." + id + ": bindings lack the value " + group + "." + name);
        }
        return all;
    };
    for (DamageKindRow& row : settings.rows)
    {
        row.type_bits = bits(row.id, "damage_type", row.types);
        row.flag_bits = bits(row.id, "damage_flag", row.flags);
    }
    return lines;
}

const DamageKindRow* damage_kind(const DamageKindSettings& settings, std::int64_t type, std::int64_t flags)
{
    const auto row = std::find_if(settings.rows.begin(), settings.rows.end(), [&](const DamageKindRow& one) {
        return (one.types.empty() && one.flags.empty()) || (type & one.type_bits) != 0 || (flags & one.flag_bits) != 0;
    });
    return row != settings.rows.end() ? &*row : nullptr;
}

std::string_view body_part(const std::vector<BodyPart>& parts, int group)
{
    for (const BodyPart& part : parts)
        if (std::find(part.groups.begin(), part.groups.end(), group) != part.groups.end())
            return part.id;
    return {};
}
} // namespace npci
