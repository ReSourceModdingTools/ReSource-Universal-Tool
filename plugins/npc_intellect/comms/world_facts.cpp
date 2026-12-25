#include "world_facts.hpp"

#include <cstdlib>

namespace npci
{
namespace
{
bool read_who(const Json& row, const char* name, JamRow::Who& out)
{
    std::string word;
    if (!text(row, name, word) || word == "source")
        return true;
    if (word == "subject")
        out = JamRow::Who::subject;
    else if (word == "nobody")
        out = JamRow::Who::nobody;
    else
        return false;
    return true;
}

void read_jams(const Json& list, std::vector<JamRow>& out, Problems& problems)
{
    std::size_t number = 0;
    for (const Json& row : list.GetArray())
    {
        const std::string where = "radio jams " + std::to_string(number++);
        report_unknown_keys(
            row, {"event", "when", "at", "by", "radius", "radius_from", "seconds", "seconds_from", "resist"}, where,
            problems);
        JamRow entry;
        if (!text(row, "event", entry.event) || entry.event.empty())
            problems.push_back(where + ": event is missing");
        read_claims(row, "when", entry.when, where, problems);
        std::string at;
        text(row, "at", at);
        entry.at_position = at == "position";
        if (!entry.at_position && (!read_who(row, "at", entry.at) || entry.at == JamRow::Who::nobody))
            problems.push_back(where + ": at is not position, source or subject");
        if (!read_who(row, "by", entry.by))
            problems.push_back(where + ": by is not source, subject or nobody");
        text(row, "seconds_from", entry.seconds_from);
        if (std::string trait; text(row, "resist", trait))
            entry.resist = trait;
        text(row, "radius_from", entry.radius_from);
        read_number(row, "radius", 0, entry.at_position && entry.radius_from.empty(), entry.radius, where, problems);
        read_number(row, "seconds", 0, entry.seconds_from.empty(), entry.seconds, where, problems);
        out.push_back(std::move(entry));
    }
}
} // namespace

bool read_comms_world(const Json& document, CommsWorldSettings& out, Problems& problems)
{
    const std::size_t before = problems.size();
    report_unknown_keys(document,
                        {"enabled", "catalog", "mechanical_speaks", "timing", "world", "facts", "opponent_facts",
                         "scene", "radio", "banter",
                         "engine_dialogue", "types", "listens", "legibility", "taps", "voice_bank"},
                        "comms.json", problems);
    CommsWorldSettings settings;
    text(document, "catalog", settings.catalog);
    if (const Json* const part = member(document, "world"); part && part->IsObject())
    {
        const std::string where = "world";
        report_unknown_keys(*part,
                            {"earshot", "voice_range", "sight", "sight_dot", "metres_per_unit", "ahead_dot", "height",
                             "moving_speed", "fast_speed", "roof", "people"},
                            where, problems);
        read_number(*part, "earshot", 0, true, settings.earshot, where, problems);
        read_number(*part, "voice_range", 0, true, settings.voice_range, where, problems);
        read_number(*part, "sight", 0, true, settings.sight, where, problems);
        read_number(*part, "sight_dot", -1, true, settings.sight_dot, where, problems);
        read_number(*part, "metres_per_unit", 0, true, settings.metres_per_unit, where, problems);
        read_number(*part, "ahead_dot", 0, true, settings.ahead_dot, where, problems);
        read_number(*part, "height", 0, true, settings.height, where, problems);
        read_number(*part, "moving_speed", 0, true, settings.moving_speed, where, problems);
        read_number(*part, "fast_speed", 0, true, settings.fast_speed, where, problems);
        read_number(*part, "roof", 0, true, settings.roof, where, problems);
        for (std::string& name : texts(*part, "people"))
            settings.people.insert(std::move(name));
    }
    else
        problems.push_back("world is missing or not an object");
    read_given(document, "facts", settings.facts, "comms.json", problems);
    read_given(document, "opponent_facts", settings.opponent_facts, "comms.json", problems);
    if (const Json* const part = member(document, "scene"); part && part->IsObject())
    {
        const std::string where = "scene";
        report_unknown_keys(*part, {"look", "near_by", "far_away", "leaves", "decoys"}, where, problems);
        read_number(*part, "look", 0, true, settings.scene.look, where, problems);
        read_number(*part, "near_by", 0, true, settings.scene.near_by, where, problems);
        read_number(*part, "far_away", 0, true, settings.scene.far_away, where, problems);
        read_number(*part, "leaves", 1, true, settings.scene.leaves, where, problems);
        for (std::string& name : texts(*part, "decoys"))
            settings.decoys.insert(std::move(name));
    }
    else
        problems.push_back("scene is missing or not an object");
    if (const Json* const part = member(document, "radio"); part && part->IsObject())
    {
        report_unknown_keys(*part, {"leaders_carry", "suffix", "object_key", "jams", "jam_resist"}, "radio", problems);
        flag(*part, "leaders_carry", settings.leaders_carry);
        text(*part, "suffix", settings.radio_suffix);
        text(*part, "object_key", settings.object_key);
        text(*part, "jam_resist", settings.jam_resist);
        if (const Json* const jams = member(*part, "jams"); jams && jams->IsArray())
            read_jams(*jams, settings.jams, problems);
        else if (jams)
            problems.push_back("radio: jams is not a list");
    }
    else
        problems.push_back("radio is missing or not an object");
    // Without the section nobody talks to pass the time.
    if (const Json* const part = member(document, "banter"); part && part->IsObject())
    {
        const std::string where = "banter";
        BanterSettings& banter = settings.banter;
        report_unknown_keys(*part,
                            {"look", "distance", "radio_distance", "radio_chance", "pause", "lines", "turn", "starts"},
                            where, problems);
        read_number(*part, "look", 0, true, banter.look, where, problems);
        read_number(*part, "distance", 0, true, banter.distance, where, problems);
        read_number(*part, "radio_distance", 0, false, banter.radio_distance, where, problems);
        read_number(*part, "radio_chance", 0, false, banter.radio_chance, where, problems);
        read_span(*part, "pause", true, banter.pause, where, problems);
        read_span(*part, "lines", true, banter.lines, where, problems);
        read_span(*part, "turn", true, banter.turn, where, problems);
        read_claims(*part, "starts", banter.starts, where, problems);
    }
    else if (part)
        problems.push_back("banter is not an object");
    if (const Json* const part = member(document, "engine_dialogue"); part && part->IsObject())
        for (auto at = part->MemberBegin(); at != part->MemberEnd(); ++at)
        {
            const auto& row = *at;
            const char* const name = row.name.GetString();
            char* end = nullptr;
            const long long number = std::strtoll(name, &end, 10);
            if (end == name || *end != '\0' || !row.value.IsString() || row.value.GetStringLength() == 0)
                problems.push_back(std::string("engine_dialogue ") + name + ": is not a number with a kind");
            else
                settings.engine_dialogue[number] = row.value.GetString();
        }
    if (problems.size() != before)
        return false;
    out = std::move(settings);
    return true;
}

std::string bearing(const Vec3& aim, const Vec3& way, double ahead_dot)
{
    const Vec3 flat_aim = normalized(Vec3{aim.x, aim.y, 0}), flat_way = normalized(Vec3{way.x, way.y, 0});
    if (length(flat_aim) <= 0 || length(flat_way) <= 0)
        return {};
    const double straight = static_cast<double>(dot(flat_aim, flat_way));
    return straight >= ahead_dot ? "ahead" : straight <= -ahead_dot ? "behind" : "side";
}

void place_facts(const SpeakerView& view, const CommsWorldSettings& settings, Event& event)
{
    if (view.has_place)
    {
        const Vec3 way = view.there - view.here;
        GivenFacts::fill_number(event, "distance_m", static_cast<double>(length(way)) * settings.metres_per_unit);
        if (const std::string side = bearing(view.aim, way, settings.ahead_dot); !side.empty())
            GivenFacts::fill_text(event, "bearing", side);
        const double height = static_cast<double>(way.z);
        GivenFacts::fill_text(event, "bearing_height",
                              height > settings.height    ? "above"
                              : height < -settings.height ? "below"
                                                          : "level");
    }
    if (view.has_velocity)
    {
        const double speed = static_cast<double>(length(view.velocity));
        GivenFacts::fill_number(event, "target_moving", speed >= settings.moving_speed ? 1.0 : 0.0);
        GivenFacts::fill_number(event, "target_fast", speed >= settings.fast_speed ? 1.0 : 0.0);
        if (view.has_place)
        {
            // The other comes after him while he gets away.
            const Vec3 way = normalized(view.there - view.here);
            const bool comes = static_cast<double>(-dot(view.velocity, way)) >= settings.moving_speed;
            const bool flees = static_cast<double>(-dot(view.own_velocity, way)) >= settings.moving_speed;
            GivenFacts::fill_number(event, "chased", comes && flees ? 1.0 : 0.0);
        }
    }
}
} // namespace npci
