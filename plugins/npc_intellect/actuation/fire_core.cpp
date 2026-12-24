#include "fire_core.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "number_fields.hpp"

namespace npci
{
namespace
{
constexpr double kDegrees = 57.295779513082321;

struct Closest
{
    double distance = 0;
    double along = 0; // units from the start of the first segment
};

// The nearest approach of 2 segments (Ericson, Real-Time Collision Detection 5.1.9).
Closest closest(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d)
{
    const Vec3 first = b - a, second = d - c, between = a - c;
    const double aa = dot(first, first), bb = dot(second, second), f = dot(second, between);
    double s = 0, t = 0;
    if (aa > 0 && bb > 0)
    {
        const double ac = dot(first, between), ab = dot(first, second), area = aa * bb - ab * ab;
        s = area > 0 ? std::clamp((ab * f - ac * bb) / area, 0.0, 1.0) : 0.0;
        t = (ab * s + f) / bb;
        if (t < 0)
        {
            t = 0;
            s = std::clamp(-ac / aa, 0.0, 1.0);
        }
        else if (t > 1)
        {
            t = 1;
            s = std::clamp((ab - ac) / aa, 0.0, 1.0);
        }
    }
    else if (aa > 0)
        s = std::clamp(-static_cast<double>(dot(first, between)) / aa, 0.0, 1.0);
    else if (bb > 0)
        t = std::clamp(f / bb, 0.0, 1.0);
    const Vec3 on_first = a + first * static_cast<float>(s), on_second = c + second * static_cast<float>(t);
    return {distance(on_first, on_second), s * std::sqrt(aa)};
}

double cone_radius(const Lane& lane, double along)
{
    return along * std::tan(std::clamp(lane.spread_degrees, 0.0, 170.0) * 0.5 / kDegrees);
}

bool read_rate(const Json& object, const std::string& where, FireRate& out, Problems& problems)
{
    flag(object, "own_burst", out.own_burst);
    flag(object, "holds", out.holds);
    if (out.holds)
    {
        report_unknown_keys(object, {"holds", "about"}, where, problems);
        return true;
    }
    bool good;
    if (out.own_burst)
        good = read_numbers(object,
                            {{"rest_scale_min", &out.rest_scale_min},
                             {"rest_scale_max", &out.rest_scale_max},
                             {"precision_bias", &out.precision_bias, NumberRule::any}},
                            {"own_burst", "holds", "about"}, where, problems);
    else
        good = read_numbers(object,
                            {{"burst_share_min", &out.burst_share_min, NumberRule::share},
                             {"burst_share_max", &out.burst_share_max, NumberRule::share},
                             {"rest_scale_min", &out.rest_scale_min},
                             {"rest_scale_max", &out.rest_scale_max},
                             {"precision_bias", &out.precision_bias, NumberRule::any}},
                            {"own_burst", "holds", "about"}, where, problems);
    if (good && (out.burst_share_min > out.burst_share_max || out.rest_scale_min > out.rest_scale_max))
    {
        problems.push_back(where + ": a minimum is above its maximum");
        good = false;
    }
    return good;
}
} // namespace

bool repair_burst(const BurstKeys& authored, BurstFields& fields)
{
    if ((!authored.plain_min && !authored.plain_max) || authored.any_precision)
        return false;
    fields.low_min = fields.high_min = fields.plain_min;
    fields.low_max = fields.high_max = fields.plain_max;
    return true;
}

void mirror_burst(const BurstFields& base, BurstFields& modded)
{
    const auto follow = [](int base_value, int plain, int& value) {
        if (value == base_value)
            value = plain;
    };
    follow(base.low_min, modded.plain_min, modded.low_min);
    follow(base.high_min, modded.plain_min, modded.high_min);
    follow(base.low_max, modded.plain_max, modded.low_max);
    follow(base.high_max, modded.plain_max, modded.high_max);
}

bool read_fire_settings(std::string_view text_in, FireSettings& out, Problems& problems)
{
    rapidjson::Document document;
    if (!open_settings(text_in, "npc-intellect-fire-v1", document, problems))
        return false;
    FireSettings read;
    bool good = read_numbers(document, {{"pause_ahead_s", &read.pause_ahead_s, NumberRule::above_zero}},
                             {"format", "about", "rates", "lane", "lowering", "aim", "envelope"}, "fire", problems);
    const Json* const rates = member(document, "rates");
    if (!rates || !rates->IsObject() || rates->ObjectEmpty())
    {
        problems.push_back("fire: \"rates\" is missing");
        return false;
    }
    for (const auto& entry : json_members(*rates))
    {
        const std::string name(entry.name.GetString(), entry.name.GetStringLength());
        FireRate rate;
        if (read_rate(entry.value, "rate " + name, rate, problems))
            read.rates.emplace(name, rate);
        else
            good = false;
    }
    const Json* const lane = member(document, "lane");
    const Json* const lowering = member(document, "lowering");
    if (!lane || !lowering)
    {
        problems.push_back("fire: \"lane\" or \"lowering\" is missing");
        return false;
    }
    good = read_numbers(*lane,
                        {{"look_ahead_s", &read.lane.look_ahead_s},
                         {"margin", &read.lane.margin},
                         {"body_radius", &read.lane.body_radius, NumberRule::above_zero},
                         {"body_height", &read.lane.body_height, NumberRule::above_zero},
                         {"beyond_target", &read.lane.beyond_target}},
                        {"about"}, "lane", problems) &&
           good;
    good = read_numbers(*lowering,
                        {{"clear_s", &read.lowering.clear_s, NumberRule::above_zero},
                         {"raise_s", &read.lowering.raise_s, NumberRule::above_zero}},
                        {"about"}, "lowering", problems) &&
           good;
    if (good)
        out = std::move(read);
    return good;
}

FireRanges shape_fire(const FireRate* rate, const FireRanges& own, int clip_size, bool long_bursts)
{
    if (!rate || rate->holds)
        return own;
    FireRanges out = own;
    const bool single_shots = own.burst_min <= 1 && own.burst_max <= 1;
    if (!rate->own_burst && !single_shots && clip_size > 0)
    {
        const auto share = [&](double part) {
            return std::clamp(static_cast<int>(std::lround(part * clip_size)), 1, clip_size);
        };
        out.burst_min = share(rate->burst_share_min);
        out.burst_max = share(rate->burst_share_max);
        if (!long_bursts)
        {
            out.burst_min = std::min(out.burst_min, own.burst_min);
            out.burst_max = std::min(out.burst_max, own.burst_max);
        }
        out.burst_max = std::max(out.burst_max, out.burst_min);
    }
    // Below 0 the weapon has no rest of its own and there is nothing to scale.
    if (own.rest_min >= 0 && own.rest_max >= 0)
    {
        out.rest_min = own.rest_min * rate->rest_scale_min;
        out.rest_max = std::max(out.rest_min, own.rest_max * rate->rest_scale_max);
    }
    return out;
}

bool bullet_allowed(const FireHold& hold, double now)
{
    return !hold.ceased && now >= hold.bullets_until;
}

double paused_next_shot(const FireHold& hold, double now, double next_shot, double pause_ahead_s)
{
    const double until = std::max(hold.pause_until, hold.bullets_until);
    if (until <= now)
        return next_shot;
    return std::max(next_shot, std::min(until, now + pause_ahead_s));
}

LaneHit test_lane(const Lane& lane, const std::vector<LaneBody>& friends, Handle self, const LaneSettings& settings)
{
    LaneHit first;
    const Vec3 end = lane.to + normalized(lane.to - lane.from) * static_cast<float>(settings.beyond_target);
    for (const LaneBody& body : friends)
    {
        if (body.who == self)
            continue;
        const double height = body.height > 0 ? body.height : settings.body_height;
        const double radius = settings.body_radius + settings.margin;
        // Steps of half a body: a runner cannot jump over the lane between 2 of them.
        const double way = length(body.velocity) * settings.look_ahead_s;
        const int steps = static_cast<int>(std::ceil(way / (settings.body_radius * 0.5)));
        for (int i = 0; i <= steps; ++i)
        {
            const double when = steps > 0 ? settings.look_ahead_s * i / steps : 0;
            if (first.blocked && when >= first.in_seconds)
                break;
            const Vec3 feet = body.origin + body.velocity * static_cast<float>(when);
            const Vec3 head = feet + Vec3{0, 0, static_cast<float>(height)};
            const Closest nearest = closest(lane.from, end, feet, head);
            if (nearest.distance <= radius + cone_radius(lane, nearest.along))
            {
                first = {true, body.who, when};
                break;
            }
        }
    }
    return first;
}

bool way_crosses_lane(const Vec3& from, const Vec3& to, const Lane& lane, const LaneSettings& settings)
{
    // Looked at from above first, then the heights are compared where the 2 ways meet.
    const auto flat = [](const Vec3& at) { return Vec3{at.x, at.y, 0}; };
    const Closest on_lane = closest(flat(lane.from), flat(lane.to), flat(from), flat(to));
    const Closest on_way = closest(flat(from), flat(to), flat(lane.from), flat(lane.to));
    if (on_lane.distance > settings.body_radius + settings.margin + cone_radius(lane, on_lane.along))
        return false;
    const double lane_length = distance_2d(lane.from, lane.to), way_length = distance_2d(from, to);
    const double share = lane_length > 0 ? on_lane.along / lane_length : 0;
    const double lane_z = lerp(lane.from, lane.to, static_cast<float>(share)).z;
    const double feet_z = lerp(from, to, static_cast<float>(way_length > 0 ? on_way.along / way_length : 0)).z;
    const double spare = settings.margin + cone_radius(lane, on_lane.along);
    return lane_z >= feet_z - spare && lane_z <= feet_z + settings.body_height + spare;
}

WeaponLowering::Output WeaponLowering::step(const Input& input, const LoweringSettings& settings)
{
    Output out;
    if (input.blocked)
    {
        last_blocked_ = input.now;
        if (phase_ != Phase::low)
        {
            // While raising, the cut burst is still waiting and must not be lost.
            if (phase_ == Phase::up)
                cut_ = input.resting ? 0 : std::max(0, input.shots_left);
            phase_ = Phase::low;
            since_ = input.now;
            out.lower = true;
        }
    }
    else if (phase_ == Phase::low && input.now - last_blocked_ >= settings.clear_s)
    {
        phase_ = Phase::raising;
        since_ = input.now;
        out.raise = true;
    }
    else if (phase_ == Phase::raising && input.now - since_ >= settings.raise_s)
    {
        phase_ = Phase::up;
        since_ = input.now;
        out.restore_shots = cut_;
        cut_ = 0;
    }
    out.stop_bullets = phase_ != Phase::up;
    return out;
}
} // namespace npci
