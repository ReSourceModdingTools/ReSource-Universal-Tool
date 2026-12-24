#include "aim_core.hpp"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#include "number_fields.hpp"

namespace npci
{
namespace
{
constexpr double kDegrees = 57.295779513082321;
constexpr double kTurn = 6.283185307179586;
constexpr double kPi = kTurn / 2;

double wrapped(double degrees)
{
    return std::remainder(degrees, 360.0);
}

double yaw_of(const Vec3& direction)
{
    return std::atan2(static_cast<double>(direction.y), static_cast<double>(direction.x)) * kDegrees;
}

double pitch_of(const Vec3& direction)
{
    const double flat = std::hypot(static_cast<double>(direction.x), static_cast<double>(direction.y));
    return std::atan2(static_cast<double>(direction.z), flat) * kDegrees;
}
} // namespace

bool read_aim_settings(const Json& object, AimSettings& out, Problems& problems)
{
    AimSettings read;
    bool good = read_numbers(object,
                             {{"reaction_min_s", &read.reaction_min_s, NumberRule::above_zero},
                              {"reaction_max_s", &read.reaction_max_s, NumberRule::above_zero},
                              {"reaction_stress", &read.reaction_stress},
                              {"settle_s", &read.settle_s, NumberRule::above_zero},
                              {"settle_per_degree_s", &read.settle_per_degree_s},
                              {"settle_stress", &read.settle_stress},
                              {"damping", &read.damping, NumberRule::above_zero},
                              {"lead_share", &read.lead_share, NumberRule::share},
                              {"sway_degrees", &read.sway_degrees},
                              {"sway_stress", &read.sway_stress},
                              {"sway_period_s", &read.sway_period_s, NumberRule::above_zero},
                              {"forget_s", &read.forget_s, NumberRule::above_zero},
                              {"target_radius", &read.target_radius, NumberRule::above_zero},
                              {"wait_chance", &read.wait_chance, NumberRule::share},
                              {"wait_s", &read.wait_s},
                              {"sway_ratio", &read.sway_ratio, NumberRule::above_zero},
                              {"settle_left", &read.settle_left, NumberRule::above_zero},
                              {"spring_steps", &read.spring_steps, NumberRule::above_zero},
                              {"opening_miss", &read.opening_miss, NumberRule::share},
                              {"unaware_miss", &read.unaware_miss, NumberRule::share},
                              {"miss_near", &read.miss_near, NumberRule::above_zero},
                              {"miss_far", &read.miss_far, NumberRule::above_zero}},
                             {"about"}, "aim", problems);
    if (good && read.reaction_min_s > read.reaction_max_s)
    {
        problems.push_back("aim: \"reaction_min_s\" is above \"reaction_max_s\"");
        good = false;
    }
    if (good && read.miss_near > read.miss_far)
    {
        problems.push_back("aim: \"miss_near\" is above \"miss_far\"");
        good = false;
    }
    if (good && read.settle_left >= 1)
    {
        problems.push_back("aim: \"settle_left\" has to be below 1");
        good = false;
    }
    if (good)
        out = read;
    return good;
}

bool read_envelope_settings(const Json& object, EnvelopeSettings& out, Problems& problems)
{
    EnvelopeSettings read;
    const bool good = read_numbers(object,
                                   {{"sample_step", &read.sample_step, NumberRule::above_zero},
                                    {"keep_share", &read.keep_share, NumberRule::share},
                                    {"settled_error", &read.settled_error}},
                                   {"about"}, "envelope", problems);
    if (good)
        out = read;
    return good;
}

bool read_aim_file(std::string_view text_in, AimSettings& aim, EnvelopeSettings& envelope, Problems& problems)
{
    rapidjson::Document document;
    if (!open_settings(text_in, "npc-intellect-fire-v1", document, problems))
        return false;
    const Json* const aim_part = member(document, "aim");
    const Json* const envelope_part = member(document, "envelope");
    if (!aim_part || !envelope_part)
    {
        problems.push_back("fire: \"aim\" or \"envelope\" is missing");
        return false;
    }
    const bool first = read_aim_settings(*aim_part, aim, problems);
    return read_envelope_settings(*envelope_part, envelope, problems) && first;
}

double AimError::size() const
{
    return std::hypot(yaw, pitch);
}

AimError error_between(const Vec3& wanted, const Vec3& direction)
{
    return {std::remainder(yaw_of(direction) - yaw_of(wanted), 360.0), pitch_of(direction) - pitch_of(wanted)};
}

void AimModel::clear()
{
    *this = AimModel();
}

void AimModel::step(double now, Handle target, const Vec3& wanted, const Vec3& weapon, double stress, Random& random,
                    const AimSettings& settings, const AimSkill& skill)
{
    stress = std::clamp(stress, 0.0, 1.0);
    const double to_yaw = yaw_of(wanted), to_pitch = pitch_of(wanted);
    if (target != target_ || now - last_ > settings.forget_s || now < last_)
    {
        const bool known = length(weapon) > 0;
        target_ = target;
        started_ = last_ = now;
        yaw_ = known ? yaw_of(weapon) : to_yaw;
        pitch_ = known ? pitch_of(weapon) : to_pitch;
        yaw_speed_ = pitch_speed_ = 0;
        wanted_yaw_ = to_yaw;
        wanted_pitch_ = to_pitch;
        const double reaction = random.range(settings.reaction_min_s, settings.reaction_max_s) *
                                (1 + settings.reaction_stress * stress) * skill.reaction_scale;
        reacts_at_ = now + std::max(reaction, skill.reaction_floor_s);
        const double turn = std::hypot(wrapped(to_yaw - yaw_), to_pitch - pitch_);
        settle_ = settings.settle_s + settings.settle_per_degree_s * turn;
        sway_phase_ = random.range(0.0, kTurn);
        reacted_ = false;
    }
    sway_ = settings.sway_degrees + settings.sway_stress * stress;
    sway_period_ = settings.sway_period_s;
    sway_ratio_ = settings.sway_ratio;

    const double passed = now - last_;
    last_ = now;
    if (passed <= 0)
        return;
    const double yaw_rate = wrapped(to_yaw - wanted_yaw_) / passed;
    const double pitch_rate = (to_pitch - wanted_pitch_) / passed;
    const double from_yaw = wanted_yaw_, from_pitch = wanted_pitch_;
    wanted_yaw_ = to_yaw;
    wanted_pitch_ = to_pitch;
    if (now < reacts_at_)
        return;
    const double moving = std::min(passed, now - reacts_at_);
    reacted_ = true;

    // A spring that has `settle_left` of the turn left after `settle_`, more slowly under stress.
    const double settle = settle_ * (1 + settings.settle_stress * stress);
    const double pull = -std::log(settings.settle_left) / (std::min(settings.damping, 1.0) * settle);
    const double brake = 2 * settings.damping * pull;
    // Small steps keep the spring stable whatever the frame time is.
    const int steps = std::max(1, static_cast<int>(std::ceil(moving * std::max(pull, brake) * settings.spring_steps)));
    const double h = moving / steps;
    for (int i = 1; i <= steps; ++i)
    {
        const double at = passed - moving + h * i;
        const double goal_yaw = from_yaw + yaw_rate * at, goal_pitch = from_pitch + pitch_rate * at;
        yaw_speed_ += (pull * pull * wrapped(goal_yaw - yaw_) + brake * (settings.lead_share * yaw_rate - yaw_speed_)) *
                      h;
        pitch_speed_ +=
            (pull * pull * (goal_pitch - pitch_) + brake * (settings.lead_share * pitch_rate - pitch_speed_)) * h;
        yaw_ = wrapped(yaw_ + yaw_speed_ * h);
        pitch_ += pitch_speed_ * h;
    }
}

void AimModel::push(const AimError& error)
{
    yaw_ = wanted_yaw_ + error.yaw;
    pitch_ = wanted_pitch_ + error.pitch;
    yaw_speed_ = pitch_speed_ = 0;
}

AimError AimModel::error() const
{
    if (target_ == kNoHandle)
        return {};
    // 2 slow waves of different length, so the sway never repeats visibly.
    const double turn = kTurn * last_ / sway_period_ + sway_phase_;
    return {wrapped(yaw_ - wanted_yaw_) + sway_ * std::sin(turn),
            pitch_ - wanted_pitch_ + sway_ * std::sin(turn * sway_ratio_ + sway_phase_)};
}

Vec3 turned(const Vec3& direction, const AimError& error)
{
    const double size = length(direction);
    const double yaw = (yaw_of(direction) + error.yaw) / kDegrees;
    const double pitch = std::clamp(pitch_of(direction) + error.pitch, -89.9, 89.9) / kDegrees;
    return {static_cast<float>(size * std::cos(pitch) * std::cos(yaw)),
            static_cast<float>(size * std::cos(pitch) * std::sin(yaw)), static_cast<float>(size * std::sin(pitch))};
}

Vec3 in_cone(const Vec3& direction, double full_degrees, Random& random)
{
    if (full_degrees <= 0)
        return direction;
    const float size = length(direction);
    const Vec3 ahead = normalized(direction);
    const Vec3 aside = normalized(cross(ahead, std::abs(ahead.z) < 0.9f ? Vec3{0, 0, 1} : Vec3{1, 0, 0}));
    const Vec3 up = cross(aside, ahead);
    const double radius = std::tan(std::min(full_degrees, 170.0) / 2 / kDegrees) * std::sqrt(random.real());
    const double around = random.range(0.0, kTurn);
    const Vec3 off = aside * static_cast<float>(radius * std::cos(around)) +
                     up * static_cast<float>(radius * std::sin(around));
    return normalized(ahead + off) * size;
}

double hit_chance(double error_degrees, double spread_degrees, double distance_in, double target_radius)
{
    if (distance_in <= target_radius)
        return 1;
    const double body = std::atan2(target_radius, distance_in) * kDegrees;
    const double cone = spread_degrees / 2;
    const double off = std::abs(error_degrees);
    if (cone <= 0)
        return off <= body ? 1 : 0;
    if (off >= body + cone)
        return 0;
    if (off <= std::abs(body - cone))
    {
        const double smaller = std::min(body, cone);
        return smaller * smaller / (cone * cone);
    }
    const auto angle = [&](double r, double other) {
        return std::acos(std::clamp((off * off + r * r - other * other) / (2 * off * r), -1.0, 1.0));
    };
    const double at_body = angle(body, cone), at_cone = angle(cone, body);
    const double area = body * body * (at_body - std::sin(2 * at_body) / 2) +
                        cone * cone * (at_cone - std::sin(2 * at_cone) / 2);
    return std::clamp(area / (kPi * cone * cone), 0.0, 1.0);
}

bool shot_ready(double chance, double now, double reacted_at, const AimSettings& settings)
{
    if (now < reacted_at)
        return false;
    return chance >= settings.wait_chance || now - reacted_at >= settings.wait_s;
}

double damage_at(const WeaponCurve& weapon, double distance_in)
{
    if (weapon.range > 0 && distance_in > weapon.range)
        return 0;
    if (distance_in <= weapon.near_distance || weapon.far_distance <= weapon.near_distance)
        return weapon.damage_near;
    const double part =
        std::min(1.0, (distance_in - weapon.near_distance) / (weapon.far_distance - weapon.near_distance));
    return weapon.damage_near + (weapon.damage_far - weapon.damage_near) * part;
}

double damage_rate(const WeaponCurve& weapon, double distance_in, double target_radius, double error_degrees)
{
    if (weapon.shots_per_second <= 0)
        return 0;
    const double burst = std::max(1.0, weapon.burst);
    const double seconds = burst / weapon.shots_per_second + std::max(0.0, weapon.rest);
    return damage_at(weapon, distance_in) * burst / seconds *
           hit_chance(error_degrees, weapon.spread_degrees, distance_in, target_radius);
}

bool best_band(const WeaponCurve& own, const WeaponCurve* enemy, double engage_min, double engage_max,
               double target_radius, const EnvelopeSettings& settings, Band& out)
{
    const double low = std::max(0.0, engage_min);
    const double high = own.range > 0 ? std::min(engage_max > 0 ? engage_max : own.range, own.range) : engage_max;
    if (settings.sample_step <= 0 || high <= low)
        return false;
    std::vector<std::pair<double, double>> samples; // distance, worth
    double top = 0;
    const int count = static_cast<int>(std::ceil((high - low) / settings.sample_step));
    for (int i = 0; i <= count; ++i)
    {
        const double at = std::min(high, low + settings.sample_step * i);
        const double mine = damage_rate(own, at, target_radius, settings.settled_error);
        const double theirs = enemy ? damage_rate(*enemy, at, target_radius, settings.settled_error) : 0;
        // Against an enemy: my share of the damage of both, times what I still do, so a place where neither hits
        // is not a good one.
        const double worth = enemy && mine + theirs > 0 ? mine * mine / (mine + theirs) : mine;
        samples.emplace_back(at, worth);
        top = std::max(top, worth);
    }
    if (top <= 0)
        return false;
    std::size_t best = 0;
    for (std::size_t i = 0; i < samples.size(); ++i)
        if (samples[i].second > samples[best].second)
            best = i;
    std::size_t first = best, last = best;
    while (first > 0 && samples[first - 1].second >= top * settings.keep_share)
        --first;
    while (last + 1 < samples.size() && samples[last + 1].second >= top * settings.keep_share)
        ++last;
    out = {samples[first].first, samples[last].first, samples[best].first};
    return true;
}
} // namespace npci
