#include "perception_core.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace npci
{
namespace
{
double between(double from, double to, double share)
{
    return from + (to - from) * std::clamp(share, 0.0, 1.0);
}

void read_ranges(const Json* list, std::vector<NoticeRange>& out, SettingsReport& report)
{
    out.clear();
    if (!list || !list->IsArray() || list->Empty())
    {
        report.errors.push_back("senses.notice needs the list ranges");
        return;
    }
    for (const Json& entry : list->GetArray())
    {
        NoticeRange row;
        SettingsSection section(&entry, "senses.notice.ranges", report);
        section.words("name", row.name);
        if (section.nested("to"))
            section.positive("to", row.to);
        if (section.nested("seconds"))
            section.number("seconds", row.seconds);
        if (!out.empty() && (out.back().to <= 0 || (row.to > 0 && row.to <= out.back().to)))
            report.errors.push_back("senses.notice.ranges: " + row.name + " has to end behind the one before it");
        out.push_back(row);
    }
}

void read_quiet_weapons(const Json* list, std::vector<QuietWeapon>& out, SettingsReport& report)
{
    if (!list || !list->IsArray())
    {
        report.errors.push_back("senses needs the list quiet_weapons");
        return;
    }
    for (const Json& entry : list->GetArray())
    {
        QuietWeapon row;
        SettingsSection section(&entry, "senses.quiet_weapons", report);
        section.words("weapon", row.weapon);
        section.words("mod", row.mod);
        section.number("sound", row.sound);
        out.push_back(row);
    }
}

void read_walls(const Json* object, WallSettings& out, SettingsReport& report)
{
    SettingsSection section(object, "senses.hearing.walls", report);
    section.toggle("enabled", out.enabled);
    section.positive("least", out.least);
    section.positive("again", out.again);
    section.number("moved", out.moved);
    const Json* const rows = section.nested("materials");
    if (!rows || !rows->IsArray())
    {
        report.errors.push_back("senses.hearing.walls needs the list materials");
        return;
    }
    for (const Json& entry : rows->GetArray())
    {
        WallMaterial row;
        SettingsSection material(&entry, "senses.hearing.walls.materials", report);
        if (const Json* const names = material.nested("surfaces"); names && names->IsArray())
            for (const Json& name : names->GetArray())
                if (name.IsString() && name.GetStringLength())
                    row.surfaces.emplace_back(name.GetString(), name.GetStringLength());
        material.positive("passes", row.passes);
        material.number("half", row.half);
        if (row.passes > 1)
            report.errors.push_back("senses.hearing.walls.materials: passes is a share, 1 at most");
        out.materials.push_back(std::move(row));
    }
}

void read_notice(const Json* object, NoticeSettings& out, SettingsReport& report)
{
    SettingsSection section(object, "senses.notice", report);
    section.positive("least", out.least);
    read_ranges(section.nested("ranges"), out.ranges, report);
    section.positive("cone_length", out.cone_length);
    section.positive("alert_reach", out.alert_reach);
    section.positive("combat_reach", out.combat_reach);
    section.positive("idle_factor", out.idle_factor);
    section.positive("alert_factor", out.alert_factor);
    section.positive("combat_factor", out.combat_factor);
    section.number("spread", out.spread, 0, 0.9);
    section.number("centre_angle", out.centre_angle, 0, 180);
    section.number("edge_angle", out.edge_angle, 0, 180);
    section.positive("side_factor", out.side_factor);
    section.number("pressure_narrowing", out.pressure_narrowing, 0.1, 1);
    section.positive("dark_factor", out.dark_factor);
    section.positive("disoriented_factor", out.disoriented_factor);
    section.share("least_exposed", out.least_exposed);
    section.positive("exposed_factor", out.exposed_factor);
    section.positive("fast_speed", out.fast_speed);
    section.positive("moving_factor", out.moving_factor);
    section.number("still_speed", out.still_speed);
    section.positive("still_factor", out.still_factor);
    section.positive("reacquire_factor", out.reacquire_factor);
    section.positive("forget_after", out.forget_after);
    section.share("glimpse_at", out.glimpse_at);
    section.number("remember", out.remember);
    if (out.edge_angle <= out.centre_angle)
        report.errors.push_back("senses.notice: edge_angle has to be above centre_angle");
    if (out.fast_speed <= out.still_speed)
        report.errors.push_back("senses.notice: fast_speed has to be above still_speed");
}

void read_noises(const Json* list, std::vector<NoiseRow>& out, SettingsReport& report)
{
    if (!list || !list->IsArray())
    {
        report.errors.push_back("senses needs the list noises");
        return;
    }
    for (const Json& entry : list->GetArray())
    {
        NoiseRow row;
        SettingsSection section(&entry, "senses.noises", report);
        section.words("stimulus", row.stimulus);
        section.toggle("places", row.places);
        if (section.nested("own_range"))
            section.toggle("own_range", row.own_range);
        if (section.nested("footstep"))
            section.toggle("footstep", row.footstep);
        if (section.nested("shot"))
            section.toggle("shot", row.shot);
        if (section.nested("ownerless"))
            section.toggle("ownerless", row.ownerless);
        section.nested("bits");
        row.bits = texts(entry, "bits");
        if (row.bits.empty() || row.stimulus.empty())
            report.errors.push_back("senses.noises has a row without bits or stimulus");
        out.push_back(row);
    }
}
} // namespace

double step_range(Gait gait, double engine_range, double walk_range)
{
    if (gait == Gait::Loud)
        return engine_range;
    if (gait == Gait::Crouched || walk_range <= 0)
        return -1;
    return engine_range > 0 && engine_range < walk_range ? engine_range : walk_range;
}

bool read_senses_settings(std::string_view text, SensesSettings& out, Problems& problems)
{
    rapidjson::Document json;
    std::string error;
    if (!parse_json(text, json, error))
    {
        problems.push_back("senses: " + error);
        return false;
    }
    SettingsReport report;
    SensesSettings next;
    {
        SettingsSection file(&json, "senses", report);
        std::string format;
        file.words("format", format);
        read_notice(file.nested("notice"), next.notice, report);
        {
            SettingsSection hearing(file.nested("hearing"), "senses.hearing", report);
            hearing.share("error_share", next.hearing.error_share);
            hearing.number("least_error", next.hearing.least_error);
            hearing.positive("react", next.hearing.react);
            hearing.number("repeat_after", next.hearing.repeat_after);
            hearing.number("walk_range", next.hearing.walk_range);
            hearing.number("mask_ratio", next.hearing.mask_ratio);
            hearing.positive("closest", next.hearing.closest);
            read_walls(hearing.nested("walls"), next.hearing.walls, report);
        }
        {
            SettingsSection sharing(file.nested("sharing"), "senses.sharing", report);
            sharing.toggle("gate_squad", next.sharing.gate_squad);
            sharing.toggle("gate_spotting", next.sharing.gate_spotting);
            sharing.toggle("needs_weapon", next.sharing.needs_weapon);
            sharing.toggle("blur_heard", next.sharing.blur_heard);
        }
        {
            SettingsSection zones(file.nested("zones"), "senses.zones", report);
            zones.number("margin", next.zones.margin);
            zones.number("conceal_notice", next.zones.conceal_notice);
        }
        read_noises(file.nested("noises"), next.noises, report);
        read_quiet_weapons(file.nested("quiet_weapons"), next.quiet_weapons, report);
    }
    if (!report.finish(problems))
        return false;
    out = std::move(next);
    return true;
}

bool can_notice(const SensesSettings& settings, const Look& look)
{
    if (look.concealed && static_cast<double>(look.distance) > settings.zones.conceal_notice)
        return false;
    // Whoever was made out a moment ago is not lost by a step back.
    if (const NoticeRange* const range = range_at(settings.notice, look.distance, look.vigilance);
        !look.known && (!range || range->seconds < 0))
        return false;
    return look.exposed >= settings.notice.least_exposed;
}

double shot_share(const std::vector<QuietWeapon>& rows, std::string_view held)
{
    const std::size_t space = held.find(' ');
    const std::string_view name = held.substr(0, space);
    const std::string_view mods = space == std::string_view::npos ? std::string_view() : held.substr(space);
    for (const QuietWeapon& row : rows)
        if (!name.empty() && name.find(row.weapon) != std::string_view::npos &&
            mods.find(row.mod) != std::string_view::npos)
            return row.sound;
    return 1;
}

double loudness(const HearingSettings& settings, double range, double away)
{
    return range > 0 && away <= range ? range / std::max(settings.closest, away) : 0;
}

double wall_share(const WallSettings& settings, std::string_view surface, double thickness)
{
    for (const WallMaterial& row : settings.materials)
        if (row.surfaces.empty() || std::any_of(row.surfaces.begin(), row.surfaces.end(), [&](const std::string& part) {
                return surface.find(part) != std::string_view::npos;
            }))
            return row.passes * (row.half > 0 ? std::exp2(-std::max(0.0, thickness) / row.half) : 1);
    return 1;
}

bool drowned(const HearingSettings& settings, double noise, double background)
{
    return settings.mask_ratio > 0 && background > 0 && background >= noise * settings.mask_ratio;
}

const NoticeRange* range_at(const NoticeSettings& settings, double distance, Vigilance vigilance)
{
    const double reach = vigilance == Vigilance::combat  ? settings.combat_reach
                         : vigilance == Vigilance::alert ? settings.alert_reach
                                                         : 1;
    if (distance > settings.cone_length * reach)
        return nullptr;
    for (const NoticeRange& range : settings.ranges)
        if (range.to <= 0 || distance <= range.to * reach)
            return &range;
    return nullptr;
}

double notice_time(const NoticeSettings& settings, const Look& look)
{
    const NoticeRange* range = range_at(settings, look.distance, look.vigilance);
    if (!range || range->seconds < 0)
    {
        // Too far for a stranger. Somebody he knows takes as long as in the farthest range where he sees at all.
        range = nullptr;
        for (const NoticeRange& row : settings.ranges)
            if (row.seconds >= 0)
                range = &row;
        if (!range)
            return std::numeric_limits<double>::infinity();
    }
    double time = range->seconds;
    time *= look.vigilance == Vigilance::combat  ? settings.combat_factor
            : look.vigilance == Vigilance::alert ? settings.alert_factor
                                                 : settings.idle_factor;
    // Pressure narrows what a person takes in: the same angle is then farther out.
    const double narrowing = between(1, settings.pressure_narrowing, look.pressure);
    const double angle = std::max(0.0, look.angle) / narrowing;
    if (time <= 0 && angle <= settings.edge_angle)
        return 0;
    time *= between(1, settings.side_factor,
                    (angle - settings.centre_angle) / (settings.edge_angle - settings.centre_angle));
    time *= between(settings.dark_factor, 1, look.light);
    time *= between(1, settings.disoriented_factor, look.disoriented);
    time *= settings.least_exposed < 1
                ? between(settings.exposed_factor, 1,
                          (look.exposed - settings.least_exposed) / (1 - settings.least_exposed))
                : 1;
    time *= look.speed <= settings.still_speed
                ? settings.still_factor
                : between(1, settings.moving_factor,
                          (look.speed - settings.still_speed) / (settings.fast_speed - settings.still_speed));
    if (look.known)
        time *= settings.reacquire_factor;
    time *= 1 + settings.spread * std::clamp(look.person, -1.0, 1.0);
    time *= std::max(0.0, look.reaction);
    return std::max(settings.least, time);
}

bool Notice::noticed(const NoticeSettings& settings, double now) const
{
    return looking_ && progress_ >= 1 && now - last_ <= settings.forget_after;
}

double Notice::progress(const NoticeSettings& settings, double now) const
{
    return looking_ && now - last_ <= settings.forget_after ? std::min(1.0, progress_) : 0.0;
}

void Notice::assume(double share, double now)
{
    // Just below 1, so that the next look and not this call is what notices.
    progress_ = std::clamp(share, 0.0, std::nextafter(1.0, 0.0));
    began_ = now;
    last_ = now;
    looking_ = true;
}

bool Notice::over(const NoticeSettings& settings, double now) const
{
    return now - last_ > settings.forget_after && (!ever_ || now - noticed_ > settings.remember);
}

bool Notice::look(const SensesSettings& settings, Look look, double now)
{
    if (!looking_ || now < last_ || now - last_ > settings.notice.forget_after)
    {
        looking_ = true;
        progress_ = 0;
        began_ = now;
        last_ = now;
    }
    const double step = now - last_;
    last_ = now;
    if (progress_ >= 1)
    {
        noticed_ = now;
        return true;
    }
    look.known = ever_ && now - noticed_ <= settings.notice.remember;
    if (!can_notice(settings, look))
        return false;
    const double needed = notice_time(settings.notice, look);
    at_once_ = needed <= 0;
    if (at_once_)
    {
        progress_ = 1;
        ever_ = true;
        noticed_ = now;
        return true;
    }
    progress_ += step / needed;
    // Conditions that got better late do not make up for the time a person needs at the very least.
    if (progress_ < 1 || now - began_ < settings.notice.least)
        return false;
    ever_ = true;
    noticed_ = now;
    return true;
}

HeardPlace heard_place(const HearingSettings& settings, const Vec3& listener, const Vec3& source, double error_x,
                       double error_y, double travelled)
{
    HeardPlace result;
    // Around corners it is fainter and tells less, as if it came from further off.
    const double way = std::max(travelled, static_cast<double>(distance(listener, source)));
    const double error = std::max(settings.least_error, way * settings.error_share);
    result.error_radius = static_cast<float>(error);
    // Inside the circle of the error, so the radius that is given stays honest.
    const double size = std::sqrt(error_x * error_x + error_y * error_y);
    const double scale = error / std::max(1.0, size);
    result.position = source + Vec3{static_cast<float>(error_x * scale), static_cast<float>(error_y * scale), 0};
    return result;
}

Sense sense_of(const WriteReasons& reasons, const MemoryWrite& write)
{
    if (write.reason == reasons.seen)
        return Sense::sight;
    if (write.reason == reasons.heard)
        return Sense::hearing;
    if (std::find(reasons.hurt.begin(), reasons.hurt.end(), write.reason) != reasons.hurt.end())
        return Sense::pain;
    if (write.reason == reasons.told)
        return Sense::word;
    return Sense::given;
}

WriteAnswer answer_write(const ShareSettings& settings, const WriteReasons& reasons, const MemoryWrite& write)
{
    if (!write.talks || write.own_report)
        return WriteAnswer::pass;
    const Sense sense = sense_of(reasons, write);
    if (sense == Sense::word && (write.has_reporter ? settings.gate_squad : settings.gate_spotting))
        return WriteAnswer::hold;
    if (sense == Sense::hearing && settings.blur_heard)
        return WriteAnswer::blur;
    return WriteAnswer::pass;
}

ZoneAnswer answer_zone(const ZoneSettings& settings, const ZoneTraits& zone, const Vec3* last)
{
    ZoneAnswer answer;
    if (zone.harms)
    {
        answer.leave = true;
        answer.keep_out = zone.radius + static_cast<float>(settings.margin);
    }
    if (zone.blocks_sight)
    {
        // Behind the smoke is still where it was perceived last, or 1 of the ways out.
        answer.hold_sector = true;
        if (last)
            answer.watch.push_back(*last);
        else
            answer.watch.push_back(zone.position);
    }
    if (zone.conceals_user)
    {
        answer.search_near = last != nullptr;
        answer.notice_distance = static_cast<float>(settings.conceal_notice);
    }
    if (zone.displaces && zone.has_exit)
    {
        answer.watch_exit = true;
        answer.watch.push_back(zone.exit);
    }
    else if (zone.displaces)
        answer.search_near = last != nullptr;
    return answer;
}
} // namespace npci
