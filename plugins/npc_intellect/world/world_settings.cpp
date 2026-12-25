#include "world_settings.hpp"

#include <cmath>
#include <functional>
#include <map>
#include <utility>

namespace npci
{
namespace
{
constexpr char kFormat[] = "npc-intellect-world-v1";

struct Number
{
    const char* name;
    float* to;
};

// Every key of a section is needed and none may be below 0. Returns false when 1 is not right.
bool numbers(const Json& object, const std::vector<Number>& wanted, const std::string& where, Problems& problems,
             const std::vector<std::string_view>& also = {})
{
    bool good = true;
    std::vector<std::string_view> known = also;
    for (const Number& number : wanted)
    {
        known.push_back(number.name);
        double value = 0;
        if (!real(object, number.name, value) || !std::isfinite(value) || value < 0)
        {
            problems.push_back("world.json: " + where + "." + number.name + " has to be a number of 0 or more");
            good = false;
            continue;
        }
        *number.to = static_cast<float>(value);
    }
    report_unknown_keys(object, known, "world.json: " + where, problems);
    return good;
}

bool above_zero(float value, const char* name, Problems& problems)
{
    if (value > 0)
        return true;
    problems.push_back(std::string("world.json: ") + name + " has to be above 0");
    return false;
}

bool vector_in(const Json& object, const char* name, Vec3& out)
{
    const Json* const list = member(object, name);
    if (!list || !list->IsArray() || list->Size() != 3)
        return false;
    float* const to[] = {&out.x, &out.y, &out.z};
    for (rapidjson::SizeType i = 0; i < 3; ++i)
    {
        if (!(*list)[i].IsNumber() || !std::isfinite((*list)[i].GetDouble()))
            return false;
        *to[i] = static_cast<float>((*list)[i].GetDouble());
    }
    return true;
}

bool read_clip_places(const Json& root, WorldSettings& s, Problems& problems)
{
    const Json* const rows = member(root, "clip_places");
    if (!rows || !rows->IsArray())
    {
        problems.push_back("world.json: list clip_places is missing");
        return false;
    }
    static const std::map<std::string, spatial::PlaceSource, std::less<>> kSources = {
        {"ground", spatial::PlaceSource::ground},
        {"wall", spatial::PlaceSource::wall},
        {"wall_end", spatial::PlaceSource::wall_end},
        {"opening", spatial::PlaceSource::opening}};
    bool good = true;
    const auto wrong = [&](const std::string& what) {
        problems.push_back("world.json: " + what);
        good = false;
    };
    for (const Json& row : rows->GetArray())
    {
        spatial::PlaceKind kind;
        std::string source;
        if (!text(row, "id", kind.id) || kind.id.empty())
        {
            wrong("a row of clip_places has no id");
            continue;
        }
        const std::string where = "clip_places." + kind.id;
        text(row, "from", source);
        if (const auto known = kSources.find(source); known != kSources.end())
            kind.source = known->second;
        else
            wrong(where + ".from is ground, wall, wall_end or opening");
        good = numbers(row,
                       {{"off", &kind.off}, {"yaw", &kind.yaw}, {"step", &kind.step}, {"spacing", &kind.spacing}},
                       where, problems, {"id", "from", "probes"}) &&
               good;
        if (kind.step <= 0)
            wrong(where + ".step has to be above 0");
        const Json* const probes = member(row, "probes");
        if (!probes || !probes->IsArray() || probes->Empty())
        {
            wrong(where + ".probes is missing");
            continue;
        }
        for (const Json& entry : probes->GetArray())
        {
            spatial::Probe probe;
            if (!vector_in(entry, "from", probe.from) || !vector_in(entry, "to", probe.to) ||
                !flag(entry, "hits", probe.hits))
                wrong(where + ": a probe needs from and to with 3 numbers, and hits");
            double value = 0;
            if (real(entry, "size", value))
                probe.size = static_cast<float>(value);
            if (real(entry, "least", value))
                probe.least = static_cast<float>(value);
            if (real(entry, "most", value))
                probe.most = static_cast<float>(value);
            report_unknown_keys(entry, {"from", "to", "hits", "size", "least", "most"}, "world.json: " + where,
                                problems);
            kind.probes.push_back(probe);
        }
        s.clip_places[kind.id] = std::move(kind);
    }
    return good;
}

bool read_dangers(const Json& root, WorldSettings& s, Problems& problems)
{
    const Json* const rows = member(root, "dangers");
    if (!rows || !rows->IsArray())
    {
        problems.push_back("world.json: list dangers is missing");
        return false;
    }
    bool good = true, has_rest = false;
    for (const Json& row : rows->GetArray())
    {
        DangerRow danger;
        if (!text(row, "kind", danger.kind) || danger.kind.empty())
        {
            problems.push_back("world.json: a row of dangers has no kind");
            good = false;
            continue;
        }
        const std::string where = "dangers." + danger.kind;
        text(row, "projectile", danger.projectile);
        text(row, "grenade", danger.grenade);
        flag(row, "lasting", danger.lasting);
        flag(row, "blocks_sight", danger.blocks_sight);
        good = numbers(row, {{"damage", &danger.damage}}, where, problems,
                       {"kind", "weapons", "projectile", "grenade", "lasting", "blocks_sight"}) &&
               good;
        const Json* const weapons = member(row, "weapons");
        if (weapons && weapons->IsArray())
            for (const Json& weapon : weapons->GetArray())
                if (weapon.IsString())
                    danger.weapons.push_back(weapon.GetString());
                else
                {
                    problems.push_back("world.json: " + where + ".weapons holds names");
                    good = false;
                }
        has_rest = has_rest || danger.weapons.empty();
        if (!danger.projectile.empty() && s.projectiles.count(danger.projectile) == 0)
        {
            problems.push_back("world.json: " + where + " names a projectile there is no row for");
            good = false;
        }
        s.dangers.push_back(std::move(danger));
    }
    if (!has_rest)
    {
        problems.push_back("world.json: dangers needs 1 row without weapons, for all the others");
        good = false;
    }
    return good;
}
} // namespace

const std::vector<ShareName>& share_names()
{
    static const std::vector<ShareName> names = {{"cover_flood", &WorkShares::cover_flood},
                                                 {"cover_gather", &WorkShares::cover_gather},
                                                 {"way_path", &WorkShares::way_path},
                                                 {"way_gather", &WorkShares::way_gather},
                                                 {"flank_goals", &WorkShares::flank_goals},
                                                 {"vantage_flood", &WorkShares::vantage_flood},
                                                 {"vantage_gather", &WorkShares::vantage_gather},
                                                 {"rally_first", &WorkShares::rally_first},
                                                 {"rally_second", &WorkShares::rally_second},
                                                 {"rally_gather", &WorkShares::rally_gather},
                                                 {"entries_flood", &WorkShares::entries_flood},
                                                 {"clearing_thresholds", &WorkShares::clearing_thresholds},
                                                 {"dead_ground_flood", &WorkShares::dead_ground_flood},
                                                 {"drop_flood", &WorkShares::drop_flood},
                                                 {"drop_weigh", &WorkShares::drop_weigh},
                                                 {"escape_flood", &WorkShares::escape_flood},
                                                 {"escape_gather", &WorkShares::escape_gather}};
    return names;
}

bool read_world_settings(std::string_view json, WorldSettings& out, Problems& problems)
{
    rapidjson::Document root;
    std::string error;
    if (!parse_json(json, root, error))
    {
        problems.push_back("world.json: " + error);
        return false;
    }
    std::string format;
    if (!text(root, "format", format) || format != kFormat)
    {
        problems.push_back(std::string("world.json: format is not ") + kFormat);
        return false;
    }
    WorldSettings s;
    bool good = true;
    const auto section = [&](const char* name, const std::vector<Number>& wanted,
                             const std::vector<std::string_view>& also = {}) {
        const Json* const object = member(root, name);
        if (!object || !object->IsObject())
        {
            problems.push_back(std::string("world.json: section ") + name + " is missing");
            good = false;
            return;
        }
        good = numbers(*object, wanted, name, problems, also) && good;
    };
    float priority = 0, watch_priority = 0;
    section("body", {{"radius", &s.body.radius},
                     {"height", &s.body.height},
                     {"step", &s.body.step},
                     {"crouched_height", &s.body.crouched_height},
                     {"crouched_eye", &s.body.crouched_eye},
                     {"standing_eye", &s.body.standing_eye},
                     {"muzzle", &s.body.muzzle},
                     {"mesh_voxel", &s.body.mesh_voxel}});
    section("exposure", {{"reuse_seconds", &s.exposure.reuse_seconds}, {"reuse_grid", &s.exposure.reuse_grid}});
    section("cover", {{"pitch", &s.cover.pitch},
                      {"reach", &s.cover.reach},
                      {"step_out", &s.cover.step_out},
                      {"open_beyond", &s.cover.open_beyond},
                      {"window_half", &s.cover.window_half},
                      {"bend", &s.cover.bend},
                      {"crest_drop", &s.cover.crest_drop},
                      {"corner_slack", &s.cover.corner_slack},
                      {"switch_margin", &s.cover_switch_margin},
                      {"crowded_seconds", &s.cover_crowded_seconds},
                      {"settle_seconds", &s.cover_settle_seconds},
                      {"retest_seconds", &s.cover_retest_seconds}});
    section("cover_weights", {{"hidden", &s.cover_weights.hidden},
                              {"line", &s.cover_weights.line},
                              {"height", &s.cover_weights.height},
                              {"height_full", &s.cover_weights.height_full},
                              {"travel", &s.cover_weights.travel},
                              {"goal", &s.cover_weights.goal},
                              {"spacing", &s.cover_weights.spacing},
                              {"distance", &s.cover_weights.distance},
                              {"concealment", &s.cover_weights.concealment},
                              {"ground", &s.ground_weight},
                              {"openness", &s.openness_weight}});
    section("routes", {{"exposure_weight", &s.routes.exposure_weight},
                       {"open_seconds", &s.routes.open_seconds},
                       {"stop_seconds", &s.routes.stop_seconds},
                       {"leg_seconds", &s.routes.leg_seconds},
                       {"detour", &s.routes.detour},
                       {"tolerance", &s.routes.tolerance},
                       {"distinct_overlap", &s.routes.distinct_overlap},
                       {"distinct_penalty", &s.routes.distinct_penalty},
                       {"shared_ends", &s.routes.shared_ends},
                       {"advance_lead", &s.routes.advance_lead}});
    section("clearing", {{"widest", &s.clearing.widest},
                         {"room_radius", &s.clearing.room_radius},
                         {"pie_distance", &s.clearing.pie_distance},
                         {"corner_step", &s.clearing.corner_step},
                         {"sector_overlap", &s.clearing.sector_overlap}});
    section("vantage", {{"line", &s.vantage.line},
                        {"height", &s.vantage.height},
                        {"height_full", &s.vantage.height_full},
                        {"hidden", &s.vantage.hidden},
                        {"parapet", &s.vantage.parapet},
                        {"skyline", &s.vantage.skyline},
                        {"travel", &s.vantage.travel},
                        {"sky_reach", &s.vantage.sky_reach}});
    section("throwing", {{"chord_error", &s.throwing.chord_error},
                         {"aim_error", &s.throwing.aim_error},
                         {"friend_margin", &s.throwing.friend_margin},
                         {"arc_margin", &s.throwing.arc_margin},
                         {"floor_normal", &s.throwing.floor_normal},
                         {"rest_speed", &s.throwing.rest_speed},
                         {"squeeze", &s.throwing.squeeze},
                         {"settle_seconds", &s.throwing.settle_seconds},
                         {"bank_step", &s.throwing.bank_step}});
    section("escape", {{"damage", &s.escape.damage},
                       {"exposure", &s.escape.exposure},
                       {"seconds", &s.escape.seconds},
                       {"spacing", &s.escape.spacing},
                       {"horizon", &s.escape_horizon},
                       {"reaction", &s.escape_reaction},
                       {"dodge_distance", &s.escape_dodge}});
    section("cornered", {{"distance", &s.cornered_distance}, {"seconds", &s.cornered_seconds}});
    section("ziplines", {{"look_seconds", &s.line_look_seconds},
                         {"move", &s.line_move},
                         {"speed", &s.lines.speed},
                         {"link_seconds", &s.lines.link_seconds},
                         {"reach", &s.lines.reach},
                         {"drop", &s.lines.drop},
                         {"step", &s.lines.step}},
            {"class"});
    if (const Json* const lines = member(root, "ziplines");
        lines && lines->IsObject() && (!text(*lines, "class", s.line_class) || s.line_class.empty()))
    {
        problems.push_back("world.json: ziplines.class is missing");
        good = false;
    }
    section("drops", {{"seconds", &s.drop_seconds}, {"exposure_seconds", &s.drop_exposure_seconds}});
    section("work", {{"query_seconds", &s.query_seconds},
                     {"job_priority", &priority},
                     {"ground_reach", &s.ground_reach},
                     {"ground_height", &s.ground_height},
                     {"travel_seconds", &s.travel_seconds},
                     {"prepare_radius", &s.prepare_radius},
                     {"mirrored_error", &s.mirrored_error},
                     {"area_seconds", &s.area_seconds},
                     {"influence_seconds", &s.influence_seconds},
                     {"danger_detour", &s.danger_detour},
                     {"retry_growth", &s.retry_growth}});
    std::vector<Number> shares;
    for (const ShareName& share : share_names())
        shares.push_back({share.name, &(s.shares.*share.to)});
    section("shares", shares);
    for (const ShareName& share : share_names())
        if (s.shares.*share.to > 1)
        {
            problems.push_back(std::string("world.json: shares.") + share.name + " is a share, 0 to 1");
            good = false;
        }
    section("feeds", {{"seconds", &s.feeds.seconds},
                      {"threat_reach", &s.feeds.threat_reach},
                      {"sight_some", &s.feeds.sight_some},
                      {"sight_unknown", &s.feeds.sight_unknown},
                      {"strength_reach", &s.feeds.strength_reach},
                      {"loss_reach", &s.feeds.loss_reach},
                      {"loss_amount", &s.feeds.loss_amount},
                      {"fire_reach", &s.feeds.fire_reach},
                      {"fire_amount", &s.feeds.fire_amount},
                      {"traffic_amount", &s.feeds.traffic_amount}});
    section("claims", {{"way_seconds", &s.claims.way_seconds},
                       {"lane_seconds", &s.claims.lane_seconds},
                       {"threshold_seconds", &s.claims.threshold_seconds},
                       {"hold", &s.claims.hold},
                       {"lane_hold", &s.claims.lane_hold},
                       {"lane_half_width", &s.claims.lane_half_width}});
    section("doors", {{"seconds", &s.doors.seconds},
                      {"open_seconds", &s.doors.open_seconds},
                      {"sound_length", &s.doors.sound_length}});
    section("shields", {{"seconds", &s.shields.seconds},
                        {"reach", &s.shields.reach},
                        {"moved", &s.shields.moved},
                        {"step", &s.shields.step}});
    if (const Json* const survey = member(root, "survey"); survey && survey->IsObject())
    {
        good = numbers(*survey, {{"write_seconds", &s.survey.write_seconds}}, "survey", problems,
                       {"enabled", "folder"}) &&
               good;
        if (!flag(*survey, "enabled", s.survey.enabled) || !text(*survey, "folder", s.survey.folder))
        {
            problems.push_back("world.json: survey needs enabled and folder");
            good = false;
        }
    }
    else
    {
        problems.push_back("world.json: section survey is missing");
        good = false;
    }
    section("opponents", {{"hidden_seconds", &s.opponents.hidden_seconds},
                          {"stay_seconds", &s.opponents.stay_seconds},
                          {"steady_speed", &s.opponents.steady_speed},
                          {"forget_seconds", &s.opponents.forget_seconds},
                          {"job_priority", &watch_priority}});
    s.job_priority = static_cast<int>(priority);
    s.watch_priority = static_cast<int>(watch_priority);

    if (const Json* const movement = member(root, "movement"); movement && movement->IsObject())
    {
        good = numbers(*movement, {{"run_speed", &s.run_speed}}, "movement", problems,
                       {"traverse_mask", "traverse_seconds"}) &&
               good;
        std::int64_t mask = 0;
        if (!integer(*movement, "traverse_mask", mask) || mask < 0 || mask > 0xffffffffll)
        {
            problems.push_back("world.json: movement.traverse_mask has to be a 32 bit number");
            good = false;
        }
        s.traverse_mask = static_cast<std::uint32_t>(mask);
        const Json* const clips = member(*movement, "traverse_seconds");
        if (!clips || !clips->IsArray())
        {
            problems.push_back("world.json: movement.traverse_seconds has to be a list");
            good = false;
        }
        else
            for (const Json& clip : clips->GetArray())
            {
                std::int64_t type = -1;
                double seconds = 0;
                // The mesh has 5 bits for the type.
                if (!integer(clip, "type", type) || type < 0 || type > 31 || !real(clip, "seconds", seconds) ||
                    seconds < 0)
                {
                    problems.push_back("world.json: a row of movement.traverse_seconds needs type 0 to 31 and seconds");
                    good = false;
                    continue;
                }
                report_unknown_keys(clip, {"type", "seconds"}, "world.json: movement.traverse_seconds", problems);
                s.traverse_seconds[static_cast<std::uint8_t>(type)] = static_cast<float>(seconds);
            }
    }
    else
    {
        problems.push_back("world.json: section movement is missing");
        good = false;
    }

    if (const Json* const layers = member(root, "layers"); layers && layers->IsObject())
        for (const auto& row : json_members(*layers))
        {
            spatial::LayerSettings layer;
            LayerUse use;
            const std::string name = row.name.GetString();
            good = numbers(row.value,
                           {{"half_life", &layer.half_life},
                            {"spread", &layer.spread},
                            {"forget", &layer.forget},
                            {"full", &use.full},
                            {"spot", &use.spot},
                            {"route", &use.route},
                            {"retreat", &use.retreat}},
                           "layers." + name, problems, {"whose", "wanted"}) &&
                   good;
            std::string whose;
            flag(row.value, "wanted", use.wanted);
            text(row.value, "whose", whose);
            if (whose == "group")
                use.whose = LayerSide::group;
            else if (whose == "team")
                use.whose = LayerSide::team;
            else if (whose == "others")
                use.whose = LayerSide::others;
            else
            {
                problems.push_back("world.json: layers." + name + ".whose is group, team or others");
                good = false;
            }
            if (use.full <= 0)
            {
                problems.push_back("world.json: layers." + name + ".full has to be above 0");
                good = false;
            }
            s.layers[name] = layer;
            s.layer_uses[name] = use;
        }
    if (const Json* const projectiles = member(root, "projectiles"); projectiles && projectiles->IsObject())
        for (const auto& row : json_members(*projectiles))
        {
            spatial::Projectile p;
            const std::string name = row.name.GetString();
            good = numbers(row.value,
                           {{"speed", &p.speed},
                            {"slowest", &p.slowest},
                            {"gravity", &p.gravity},
                            {"radius", &p.radius},
                            {"fuse", &p.fuse},
                            {"bounce_shallow", &p.bounce_shallow},
                            {"bounce_sharp", &p.bounce_sharp},
                            {"bounce_normal", &p.bounce_normal},
                            {"bounce_randomness", &p.bounce_randomness},
                            {"roll_keep", &p.roll_keep},
                            {"bounce_speed", &p.bounce_speed},
                            {"inner_radius", &p.inner_radius},
                            {"outer_radius", &p.outer_radius},
                            {"stops_on", &p.stops_on}},
                           "projectiles." + name, problems) &&
                   good;
            s.projectiles[name] = p;
        }
    good = read_dangers(root, s, problems) && good;
    good = read_clip_places(root, s, problems) && good;
    if (const Json* const entries = member(root, "entries"); entries && entries->IsArray())
        for (const Json& row : entries->GetArray())
        {
            spatial::EntryKind kind;
            if (!text(row, "id", kind.id) || kind.id.empty())
            {
                problems.push_back("world.json: a row of entries has no id");
                good = false;
                continue;
            }
            flag(row, "needs_sky", kind.needs_sky);
            flag(row, "out_of_sight", kind.out_of_sight);
            good = numbers(row,
                           {{"sky_height", &kind.sky_height},
                            {"footprint", &kind.footprint},
                            {"flatness", &kind.flatness},
                            {"distance_low", &kind.distance_low},
                            {"distance_high", &kind.distance_high},
                            {"away_from_threats", &kind.away_from_threats},
                            {"seconds", &kind.seconds}},
                           "entries." + kind.id, problems, {"id", "needs_sky", "out_of_sight"}) &&
                   good;
            s.entries.push_back(kind);
        }
    report_unknown_keys(root,
                        {"format", "body", "exposure", "cover", "cover_weights", "routes", "clearing", "vantage",
                         "throwing", "escape", "cornered", "ziplines", "drops", "work", "opponents", "movement",
                         "layers", "projectiles", "entries", "shares", "feeds", "claims", "doors", "shields", "survey",
                         "dangers", "clip_places"},
                        "world.json", problems);

    // What the geometry divides or steps by.
    const std::pair<float, const char*> sizes[] = {{s.body.radius, "body.radius"},
                                                   {s.body.height, "body.height"},
                                                   {s.cover.pitch, "cover.pitch"},
                                                   {s.cover.reach, "cover.reach"},
                                                   {s.throwing.chord_error, "throwing.chord_error"},
                                                   {s.lines.step, "ziplines.step"},
                                                   {s.lines.speed, "ziplines.speed"},
                                                   {s.throwing.squeeze, "throwing.squeeze"},
                                                   {s.clearing.corner_step, "clearing.corner_step"},
                                                   {s.feeds.threat_reach, "feeds.threat_reach"},
                                                   {s.feeds.strength_reach, "feeds.strength_reach"},
                                                   {s.shields.step, "shields.step"},
                                                   {s.run_speed, "movement.run_speed"}};
    for (const auto& [size, name] : sizes)
        good = above_zero(size, name, problems) && good;
    if (s.retry_growth < 1)
    {
        problems.push_back("world.json: work.retry_growth has to be 1 or more");
        good = false;
    }
    if (good)
        out = std::move(s);
    return good;
}
} // namespace npci
