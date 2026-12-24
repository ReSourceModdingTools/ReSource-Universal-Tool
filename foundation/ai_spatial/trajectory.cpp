#include "trajectory.hpp"

#include <limits>

namespace npci::spatial
{
namespace
{
constexpr float kForever = std::numeric_limits<float>::infinity();

// Seconds of a straight piece that strays no more than the allowed error from the arc.
float piece_seconds(float gravity, float chord_error)
{
    return gravity > 0 && chord_error > 0 ? std::sqrt(8 * chord_error / gravity) : 0.0f;
}

struct Sweep
{
    bool blocked = false;
    float at = 0; // seconds
    Hit hit;
};

Sweep sweep_arc(TraceSource& traces, const Vec3& from, const Vec3& velocity, float seconds,
                const Projectile& projectile, const ThrowSettings& settings, Handle ignore, std::vector<Vec3>* points)
{
    Sweep result;
    const float piece = piece_seconds(projectile.gravity, settings.chord_error);
    const int steps = piece > 0 ? std::max(static_cast<int>(std::ceil(seconds / piece)), 1) : 1;
    const Vec3 half{projectile.radius, projectile.radius, projectile.radius};
    Vec3 last = from;
    for (int i = 1; i <= steps; ++i)
    {
        const float t = seconds * static_cast<float>(i) / static_cast<float>(steps);
        const Vec3 next = arc_point(from, velocity, projectile.gravity, t);
        const Hit hit = projectile.radius > 0 ? traces.hull(last, next, half * -1.0f, half, Ray::thrown, ignore)
                                              : traces.line(last, next, Ray::thrown, ignore);
        if (hit.hit || hit.inside)
        {
            result.blocked = true;
            result.hit = hit;
            result.at = seconds * (static_cast<float>(i - 1) + (hit.inside ? 0.0f : hit.fraction)) /
                        static_cast<float>(steps);
            if (points)
                points->push_back(hit.inside ? last : hit.position);
            return result;
        }
        if (points)
            points->push_back(next);
        last = next;
    }
    result.at = seconds;
    return result;
}

bool stops(const Projectile& projectile, const Vec3& normal)
{
    return projectile.stops_on <= 0 || normal.z >= projectile.stops_on;
}

// What a surface leaves of the speed. True: it rolls on.
bool bounce(Vec3& speed, const Vec3& normal, const Projectile& projectile, const ThrowSettings& settings)
{
    const float fast = length(speed);
    const float into = -dot(speed, normal);
    const Vec3 along = speed + normal * into;
    const float square = fast > 0 ? std::clamp(into / fast, 0.0f, 1.0f) : 0.0f;
    const float keep = projectile.bounce_shallow + (projectile.bounce_sharp - projectile.bounce_shallow) * square;
    const bool floor = normal.z > settings.floor_normal;
    // The game lets a slow or glancing thing roll on a floor instead of bouncing.
    constexpr float game_glancing = 0.1f;
    const bool rolling = floor && (fast < projectile.bounce_speed || square < game_glancing);
    speed = rolling ? along : along * keep + normal * (into * projectile.bounce_normal);
    return rolling;
}
} // namespace

Vec3 arc_point(const Vec3& from, const Vec3& velocity, float gravity, float seconds)
{
    Vec3 at = from + velocity * seconds;
    at.z -= 0.5f * gravity * seconds * seconds;
    return at;
}

Vec3 launch_velocity(const Vec3& from, const Vec3& to, float gravity, float seconds)
{
    Vec3 velocity = (to - from) * (1.0f / seconds);
    velocity.z += 0.5f * gravity * seconds;
    return velocity;
}

bool flight_times(const Vec3& from, const Vec3& to, const Projectile& projectile, float& shortest, float& longest)
{
    const Vec3 way = to - from;
    const float g = projectile.gravity, v = projectile.speed;
    const float reach = dot(way, way);
    if (v <= 0 || reach <= 0)
        return false;
    if (g <= 0)
    {
        shortest = longest = std::sqrt(reach) / v;
        return true;
    }
    // The launch speed squared is reach / T^2 + rise * g + g^2 T^2 / 4. It has to stay at or below v^2, which is a
    // quadratic in T^2.
    const double a = 0.25 * static_cast<double>(g) * g;
    const double b = static_cast<double>(v) * v - static_cast<double>(way.z) * g;
    const double root = b * b - 4 * a * reach;
    if (root < 0 || b <= 0)
        return false;
    const double part = std::sqrt(root);
    // Written so that the small solution does not lose its digits.
    const double large = (b + part) / (2 * a);
    longest = static_cast<float>(std::sqrt(large));
    shortest = static_cast<float>(std::sqrt(reach / (a * large)));
    return true;
}

float burst_share(TraceSource& traces, const Vec3& burst, const Vec3& feet, const Body& body,
                  const Projectile& projectile)
{
    const Vec3 middle = raised(feet, body.height * 0.5f), eyes = raised(feet, body.standing_eye);
    // The nearest point of the body counts, as it does in the game.
    const Vec3 low = feet, high = raised(feet, body.height);
    const Vec3 nearest{std::clamp(burst.x, feet.x - body.radius, feet.x + body.radius),
                       std::clamp(burst.y, feet.y - body.radius, feet.y + body.radius),
                       std::clamp(burst.z, low.z, high.z)};
    const float away = distance(burst, nearest);
    if (away >= projectile.outer_radius)
        return 0;
    const Hit first = traces.line(burst, middle, Ray::thrown);
    if (first.hit || first.inside)
    {
        const Hit second = traces.line(burst, eyes, Ray::thrown);
        if (second.hit || second.inside)
        {
            // Close to the burst the game tries once more from beside what was hit.
            if (away > projectile.outer_radius * 0.5f || first.inside)
                return 0;
            constexpr float game_slide = 16; // units, fixed in the game's explosion code
            const Vec3 way = middle - first.position;
            const Vec3 along = normalized(way - first.normal * dot(way, first.normal));
            const Vec3 beside = first.position + first.normal + along * game_slide;
            if (!traces.clear(first.position + first.normal, beside, Ray::thrown) ||
                !traces.clear(beside, middle, Ray::thrown))
                return 0;
        }
    }
    const float fade = projectile.outer_radius - projectile.inner_radius;
    return away <= projectile.inner_radius || fade <= 0
               ? 1.0f
               : std::clamp((projectile.outer_radius - away) / fade, 0.0f, 1.0f);
}

Prediction predict(TraceSource& traces, const Vec3& position, const Vec3& velocity, const Projectile& projectile,
                   float fuse_left, const ThrowSettings& settings, Handle ignore)
{
    Prediction result;
    result.points.push_back(position);
    Vec3 at = position, speed = velocity;
    const bool fused = projectile.fuse > 0;
    float left = fused ? std::max(fuse_left, 0.0f) : kForever;
    const float piece = piece_seconds(projectile.gravity, settings.chord_error);
    bool rolling = false;
    if (piece <= 0)
        left = 0;
    // A thing without a fuse bursts on the surface it waits for; one that never meets it leaves the world, and is
    // followed for as long as a thrown thing of this speed could stay up.
    if (!fused)
        left = projectile.gravity > 0 ? 2 * length(velocity) / projectile.gravity + settings.settle_seconds : 0.0f;
    while (left > 0)
    {
        const float step = std::min(piece, left);
        Vec3 next;
        if (rolling)
        {
            next = at + speed * step;
            speed = speed * std::pow(std::clamp(projectile.roll_keep, 0.0f, 1.0f), step);
        }
        else
            next = arc_point(at, speed, projectile.gravity, step);
        const Vec3 half{projectile.radius, projectile.radius, projectile.radius};
        const Hit hit = projectile.radius > 0 ? traces.hull(at, next, half * -1.0f, half, Ray::thrown, ignore)
                                              : traces.line(at, next, Ray::thrown, ignore);
        if (hit.inside)
            break;
        if (!hit.hit)
        {
            at = next;
            if (rolling)
            {
                // Off an edge it falls again.
                const Vec3 down = raised(at, -(projectile.radius + settings.chord_error * 2));
                rolling = traces.line(at, down, Ray::thrown, ignore).hit;
                if (rolling && length(speed) < settings.rest_speed)
                {
                    result.seconds += left;
                    result.points.push_back(at);
                    result.burst = at;
                    return result;
                }
            }
            else
                speed.z -= projectile.gravity * step;
            left -= step;
            result.seconds += step;
            result.points.push_back(at);
            continue;
        }
        const float used = std::max(step * hit.fraction, step * 0.01f);
        if (!rolling)
            speed.z -= projectile.gravity * step * hit.fraction;
        at = hit.position + hit.normal * 0.1f;
        left -= used;
        result.seconds += used;
        result.points.push_back(at);
        // Without a fuse and without a surface it waits for, the first hit is the end.
        if (stops(projectile, hit.normal) || (!fused && projectile.stops_on > 1))
        {
            // One that sticks still waits for its fuse there.
            if (fused)
                result.seconds += std::max(left, 0.0f);
            break;
        }
        rolling = bounce(speed, hit.normal, projectile, settings);
        result.error_radius += length(speed) * projectile.bounce_randomness * std::min(left, 1.0f);
        if (rolling && length(speed) < settings.rest_speed)
        {
            result.seconds += std::max(left, 0.0f);
            break;
        }
    }
    result.burst = at;
    return result;
}

namespace
{
// 1 question for a throw. Holds references only for as long as it is answered.
struct Question
{
    TraceSource& traces;
    const Vec3& from;
    const Vec3& to;
    Vec3 rest; // where the middle of the thing comes to lie on the target
    float tolerance;
    const Projectile& projectile;
    const Body& body;
    const std::vector<Friend>& friends;
    const ThrowSettings& settings;
    Handle thrower;
};

// On a floor the middle of the thing comes to rest its own radius above it. Aimed at the floor itself, a flat throw
// would touch down well before the target and look blocked.
Vec3 rest_on(TraceSource& traces, const Vec3& to, float radius, Handle thrower)
{
    if (radius <= 0)
        return to;
    const Vec3 half{radius, radius, radius};
    const Hit floor = traces.hull(raised(to, radius * 2), to, half * -1.0f, half, Ray::thrown, thrower);
    return floor.hit && !floor.inside ? floor.position : to;
}

float hand_error(const Question& ask)
{
    return distance(ask.from, ask.to) * std::tan(radians(ask.settings.aim_error));
}

// Whether a flight that is worked out spares everybody and goes off near enough to the target.
void judge(const Question& ask, Throw& out)
{
    const Projectile& projectile = ask.projectile;
    const ThrowSettings& settings = ask.settings;
    for (const Friend& person : ask.friends)
    {
        // The arc must pass every teammate, up to where it bursts. The thrower's own hand is where it starts.
        if (person.who != ask.thrower)
            for (std::size_t i = 1; i < out.points.size(); ++i)
            {
                const Vec3 a = out.points[i - 1], b = out.points[i];
                const Vec3 at = lerp(a, b, along_segment(person.position, a, b));
                const bool level = at.z >= person.position.z - settings.arc_margin &&
                                   at.z <= person.position.z + ask.body.height + settings.arc_margin;
                if (level && distance_2d(at, person.position) < ask.body.radius + projectile.radius +
                                                                    settings.arc_margin)
                {
                    out.reason = "friend_arc";
                    return;
                }
            }
        const float room = projectile.outer_radius + out.error_radius + settings.friend_margin;
        if (distance(person.position, out.burst) >= room)
            continue;
        // Inside the reach only a solid wall helps, and it has to help for the whole error, not for the best guess.
        Projectile wide = projectile;
        wide.outer_radius = room;
        const Vec3 side = left_of(normalized(flat(person.position - out.burst))) * out.error_radius;
        for (const Vec3& at : {out.burst, out.burst + side, out.burst - side})
            if (burst_share(ask.traces, raised(at, projectile.radius), person.position, ask.body, wide) > 0)
            {
                out.reason = "friend_burst";
                return;
            }
    }
    if (ask.tolerance > 0 && distance(out.burst, ask.to) + out.error_radius > ask.tolerance)
    {
        out.reason = "off_target";
        return;
    }
    out.found = true;
    out.reason.clear();
}

// The throw that is at the target after that many seconds. `ask_higher`: what is in the way asks for a higher arc.
void fly(const Question& ask, float seconds, Throw& out, bool& ask_higher)
{
    const Projectile& projectile = ask.projectile;
    out = {};
    out.from = ask.from;
    out.aim = ask.rest;
    out.velocity = launch_velocity(ask.from, ask.rest, projectile.gravity, seconds);
    ask_higher = true;
    out.points.push_back(ask.from);
    const Sweep sweep = sweep_arc(ask.traces, ask.from, out.velocity, seconds, projectile, ask.settings, ask.thrower,
                                  &out.points);
    // Touching down next to the target is landing, not being stopped.
    if (sweep.blocked && distance(out.points.back(), ask.rest) > projectile.radius + ask.settings.chord_error * 2)
    {
        out.reason = "blocked";
        ask_higher = sweep.hit.inside || sweep.hit.normal.z >= 0;
        return;
    }
    out.seconds = sweep.at;
    out.landing = out.points.back();
    out.burst = out.landing;
    out.burst_seconds = out.seconds;
    out.error_radius = hand_error(ask);
    if (projectile.fuse > 0)
    {
        const Vec3 arriving{out.velocity.x, out.velocity.y, out.velocity.z - projectile.gravity * out.seconds};
        const Vec3 lifted = out.landing + normalized(ask.from - ask.to) * 0.1f;
        const Prediction after = predict(ask.traces, lifted, arriving, projectile, projectile.fuse - out.seconds,
                                         ask.settings, ask.thrower);
        out.points.insert(out.points.end(), after.points.begin(), after.points.end());
        out.burst = after.burst;
        out.burst_seconds = std::max(projectile.fuse, out.seconds);
        out.error_radius += after.error_radius;
    }
    judge(ask, out);
}

// A place on a surface the thing can be thrown at, and how far from the target it comes down after that bounce if
// nothing else is in the way. That guess only orders the places, each one is flown before it is believed.
struct Bank
{
    Vec3 contact; // of the middle of the thing
    float miss = 0;
};

// Without `floors` nothing it only skips over counts: that would still be a throw in the open.
std::vector<Bank> find_banks(const Question& ask, bool floors, const More& more)
{
    std::vector<Bank> banks;
    const Projectile& projectile = ask.projectile;
    const float g = projectile.gravity, step = ask.settings.bank_step;
    const float direct = distance(ask.from, ask.to);
    // Rings of rays around the hand, all of them about `step` apart.
    const int rings = std::max(static_cast<int>(std::ceil(180.0f / step)), 1);
    for (int ring = 0; ring < rings; ++ring)
    {
        const float pitch = radians(-90.0f + 180.0f * (static_cast<float>(ring) + 0.5f) / static_cast<float>(rings));
        const float across = std::cos(pitch), up = std::sin(pitch);
        // How far the fastest throw gets in that direction.
        const float reach = projectile.speed * projectile.speed / (g * (1 + up));
        const int rays = std::max(static_cast<int>(std::ceil(360.0f * across / step)), 1);
        for (int i = 0; i < rays; ++i)
        {
            if (!go_on(more))
                return banks;
            const float yaw = radians(360.0f * static_cast<float>(i) / static_cast<float>(rays));
            const Vec3 way{across * std::cos(yaw), across * std::sin(yaw), up};
            const Hit hit = ask.traces.line(ask.from, ask.from + way * reach, Ray::thrown, ask.thrower);
            if (!hit.hit || hit.inside || stops(projectile, hit.normal) ||
                (!floors && hit.normal.z > ask.settings.floor_normal))
                continue;
            // The thing is a box to the game, its corner touches first.
            const float room = projectile.radius * (std::fabs(hit.normal.x) + std::fabs(hit.normal.y) +
                                                    std::fabs(hit.normal.z)) +
                               0.1f;
            Bank bank;
            bank.contact = hit.position + hit.normal * room;
            if (dot(ask.from - bank.contact, hit.normal) <= 0)
                continue;
            const float seconds = toss_seconds(ask.from, bank.contact, g);
            if (seconds <= 0 || (projectile.fuse > 0 && seconds >= projectile.fuse))
                continue;
            Vec3 speed = launch_velocity(ask.from, bank.contact, g, seconds);
            if (length(speed) > projectile.speed)
                continue;
            speed.z -= g * seconds;
            if (dot(speed, hit.normal) >= 0)
                continue;
            bounce(speed, hit.normal, projectile, ask.settings);
            const float root = speed.z * speed.z + 2 * g * (bank.contact.z - ask.rest.z);
            if (root < 0)
                continue;
            const float fall = (speed.z + std::sqrt(root)) / g;
            bank.miss = distance_2d(bank.contact + speed * fall, ask.rest);
            if (bank.miss < direct)
                banks.push_back(bank);
        }
    }
    std::stable_sort(banks.begin(), banks.end(), [](const Bank& a, const Bank& b) { return a.miss < b.miss; });
    return banks;
}

void fly_bank(const Question& ask, const Bank& bank, Throw& out)
{
    const Projectile& projectile = ask.projectile;
    const float seconds = toss_seconds(ask.from, bank.contact, projectile.gravity);
    out = {};
    out.from = ask.from;
    out.banked = true;
    out.aim = bank.contact;
    out.velocity = launch_velocity(ask.from, bank.contact, projectile.gravity, seconds);
    out.points.push_back(ask.from);
    const Sweep sweep = sweep_arc(ask.traces, ask.from, out.velocity, seconds, projectile, ask.settings, ask.thrower,
                                  &out.points);
    if (sweep.blocked && distance(out.points.back(), bank.contact) > projectile.radius + ask.settings.chord_error * 2)
    {
        out.reason = "blocked";
        return;
    }
    out.seconds = seconds;
    out.landing = bank.contact;
    out.points.back() = bank.contact;
    const Vec3 arriving{out.velocity.x, out.velocity.y, out.velocity.z - projectile.gravity * seconds};
    const Prediction after = predict(ask.traces, bank.contact, arriving, projectile, projectile.fuse - seconds,
                                     ask.settings, ask.thrower);
    out.points.insert(out.points.end(), after.points.begin(), after.points.end());
    out.burst = after.burst;
    out.burst_seconds = seconds + after.seconds;
    out.error_radius = hand_error(ask) + after.error_radius;
    judge(ask, out);
}
} // namespace

float toss_seconds(const Vec3& from, const Vec3& to, float gravity)
{
    return gravity > 0 ? std::sqrt(2 * distance(from, to) / gravity) : 0.0f;
}

Throw solve_toss(TraceSource& traces, const Vec3& from, const Vec3& to, float tolerance, const Projectile& projectile,
                 const Body& body, const std::vector<Friend>& friends, const ThrowSettings& settings, Handle thrower,
                 const More& more)
{
    const Vec3 rest = rest_on(traces, to, projectile.radius, thrower);
    const Question ask{traces, from, to, rest, tolerance, projectile, body, friends, settings, thrower};
    const bool bounces = projectile.stops_on > 0 && (projectile.fuse > 0 || projectile.stops_on <= 1) &&
                         settings.bank_step > 0;
    const auto off_a_surface = [&](bool floors, Throw& out) {
        for (const Bank& bank : find_banks(ask, floors, more))
        {
            if (!go_on(more))
                return false;
            fly_bank(ask, bank, out);
            if (out.found)
                return true;
        }
        return false;
    };
    Throw direct;
    if (settings.bank != Banking::blocked)
    {
        if (bounces && off_a_surface(false, direct))
            return direct;
        direct = {};
        if (settings.bank == Banking::only)
        {
            direct.from = from;
            direct.aim = rest;
            direct.reason = "blocked";
            return direct;
        }
    }
    direct.from = from;
    direct.aim = rest;
    const float seconds = toss_seconds(from, rest, projectile.gravity);
    if (seconds <= 0 || length(launch_velocity(from, rest, projectile.gravity, seconds)) > projectile.speed)
    {
        direct.reason = "reach";
        return direct;
    }
    if (projectile.fuse > 0 && seconds > projectile.fuse)
    {
        direct.reason = "short_fuse";
        return direct;
    }
    bool ask_higher = true;
    fly(ask, seconds, direct, ask_higher);
    if (direct.found || direct.reason != "blocked" || !bounces)
        return direct;
    Throw banked;
    return off_a_surface(true, banked) ? banked : direct;
}

Throw solve_throw(TraceSource& traces, const Vec3& from, const Vec3& to, float tolerance, const Projectile& projectile,
                  const Body& body, const std::vector<Friend>& friends, const ThrowSettings& settings, Handle thrower,
                  const More& more)
{
    Throw best;
    best.from = from;
    const Vec3 rest = rest_on(traces, to, projectile.radius, thrower);
    const Question ask{traces, from, to, rest, tolerance, projectile, body, friends, settings, thrower};
    best.aim = rest;
    float shortest = 0, longest = 0;
    if (!flight_times(from, rest, projectile, shortest, longest))
    {
        best.reason = "reach";
        return best;
    }
    if (projectile.fuse > 0)
    {
        if (shortest > projectile.fuse)
        {
            best.reason = "short_fuse";
            return best;
        }
        longest = std::min(longest, projectile.fuse);
    }
    // Every obstacle on the way narrows the range of flight times: hitting something above the straight line from
    // its under side asks for a flatter arc, hitting its top or face for a higher one. The flattest arc comes first.
    struct Range
    {
        float low, high;
    };
    std::vector<Range> ranges;
    const float whole = longest - shortest;
    best.reason = "blocked";
    const auto check = [&](float seconds, Throw& out, bool& ask_higher) {
        if (length(launch_velocity(from, rest, projectile.gravity, seconds)) + 0.5f < projectile.slowest)
        {
            // Too soft a throw. Both ends of the range are faster than its middle; the higher arc is the safer one.
            out.reason = "reach";
            ask_higher = true;
            return;
        }
        fly(ask, seconds, out, ask_higher);
    };
    for (const float seconds : {shortest, longest})
    {
        if (!go_on(more))
            return best;
        Throw one;
        bool ask_higher = true;
        check(seconds, one, ask_higher);
        if (one.found)
            return one;
        best.reason = one.reason;
    }
    ranges.push_back({shortest, longest});
    while (!ranges.empty())
    {
        const Range range = ranges.back();
        ranges.pop_back();
        if (range.high - range.low <= whole * settings.squeeze || settings.squeeze <= 0)
            continue;
        const float middle = (range.low + range.high) * 0.5f;
        if (!go_on(more))
            return best;
        Throw one;
        bool ask_higher = true;
        check(middle, one, ask_higher);
        if (one.found)
            return one;
        best.reason = one.reason;
        // The half the obstacle points to is looked at first.
        if (ask_higher)
        {
            ranges.push_back({range.low, middle});
            ranges.push_back({middle, range.high});
        }
        else
        {
            ranges.push_back({middle, range.high});
            ranges.push_back({range.low, middle});
        }
    }
    return best;
}
} // namespace npci::spatial
