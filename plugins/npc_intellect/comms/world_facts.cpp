#include "world_facts.hpp"

#include <cstdlib>

namespace npci
{
bool read_comms_world(const Json& document, CommsWorldSettings& out, Problems& problems)
{
    const std::size_t before = problems.size();
    report_unknown_keys(document,
                        {"enabled", "catalog", "mechanical_speaks", "timing", "world", "facts", "radio",
                         "engine_dialogue", "types", "listens", "legibility", "taps", "voice_bank"},
                        "comms.json", problems);
    CommsWorldSettings settings;
    text(document, "catalog", settings.catalog);
    if (const Json* const part = member(document, "world"); part && part->IsObject())
    {
        const std::string where = "world";
        report_unknown_keys(*part,
                            {"earshot", "sight", "sight_dot", "metres_per_unit", "ahead_dot", "height",
                             "moving_speed", "fast_speed", "witness_distance",
                             "witness_seconds"},
                            where, problems);
        read_number(*part, "earshot", 0, true, settings.earshot, where, problems);
        read_number(*part, "sight", 0, true, settings.sight, where, problems);
        read_number(*part, "sight_dot", -1, true, settings.sight_dot, where, problems);
        read_number(*part, "metres_per_unit", 0, true, settings.metres_per_unit, where, problems);
        read_number(*part, "ahead_dot", 0, true, settings.ahead_dot, where, problems);
        read_number(*part, "height", 0, true, settings.height, where, problems);
        read_number(*part, "moving_speed", 0, true, settings.moving_speed, where, problems);
        read_number(*part, "fast_speed", 0, true, settings.fast_speed, where, problems);
        read_number(*part, "witness_distance", 0, true, settings.witness_distance, where, problems);
        read_number(*part, "witness_seconds", 0, true, settings.witness_seconds, where, problems);
    }
    else
        problems.push_back("world is missing or not an object");
    read_given(document, "facts", settings.facts, "comms.json", problems);
    if (const Json* const part = member(document, "radio"); part && part->IsObject())
    {
        report_unknown_keys(*part, {"leaders_carry", "suffix", "object_key"}, "radio", problems);
        flag(*part, "leaders_carry", settings.leaders_carry);
        text(*part, "suffix", settings.radio_suffix);
        text(*part, "object_key", settings.object_key);
    }
    else
        problems.push_back("radio is missing or not an object");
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
    }
}
} // namespace npci
