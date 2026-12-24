#include "player_model.hpp"

#include <algorithm>
#include <cmath>

namespace npci
{
void read_relevance_settings(const Json* object, RelevanceSettings& out, SettingsReport& report)
{
    SettingsSection section(object, "relevance", report);
    section.share("relaxed", out.relaxed);
    section.share("suspicious", out.suspicious);
    section.share("combat", out.combat);
    section.positive("close_distance", out.close_distance);
    section.share("far_share", out.far_share);
}

void read_danger_settings(const Json* object, DangerSettings& out, SettingsReport& report)
{
    SettingsSection section(object, "dangers", report);
    section.number("favour", out.favour, 1);
    section.positive("favour_for", out.favour_for);
    const Json* const observed = section.nested("observed");
    if (!observed || !observed->IsObject())
    {
        report.errors.push_back("dangers needs the object observed");
        return;
    }
    out.observed.clear();
    for (const auto& entry : json_members(*observed))
        if (entry.value.IsString())
            out.observed[entry.name.GetString()] = entry.value.GetString();
        else
            report.errors.push_back(std::string("dangers.observed has no text for ") + entry.name.GetString());
}

void read_prediction_settings(const Json* object, PredictionSettings& out, SettingsReport& report)
{
    SettingsSection section(object, "prediction", report);
    section.positive("half_life", out.half_life);
    section.positive("doubt", out.doubt);
    section.positive("interval", out.interval);
    section.number("hold_speed", out.hold_speed);
    section.number("toward_angle", out.toward_angle, 0, 90);
}

void read_tactic_settings(const Json* object, TacticSettings& out, SettingsReport& report)
{
    SettingsSection section(object, "tactics", report);
    section.positive("prior", out.prior);
    section.positive("half_life", out.half_life);
    section.share("weight_min", out.weight_min);
    section.number("weight_max", out.weight_max, 1);
    section.share("start_reward", out.start_reward);
    section.share("done_reward", out.done_reward);
    section.share("hit_reward", out.hit_reward);
    section.share("loss_cost", out.loss_cost);
}

void read_challenge_settings(const Json* object, ChallengeSettings& out, SettingsReport& report)
{
    SettingsSection section(object, "challenge", report);
    section.toggle("enabled", out.enabled);
    section.number("low", out.low, -1, 1);
    section.number("high", out.high, -1, 1);
    section.positive("prior", out.prior);
    section.positive("half_life", out.half_life);
    section.number("loss_weight", out.loss_weight);
    if (out.high < out.low)
        report.errors.push_back("challenge: high is below low");
}

std::string_view move_of(const PredictionSettings& settings, const Vec3& velocity, const Vec3& to_observer)
{
    const Vec3 flat{velocity.x, velocity.y, 0};
    if (static_cast<double>(length(flat)) < settings.hold_speed)
        return "hold";
    const double along = static_cast<double>(dot(normalized(flat), normalized(Vec3{to_observer.x, to_observer.y, 0})));
    constexpr double radians = 0.017453292519943295;
    const double straight = std::cos(settings.toward_angle * radians);
    if (along >= straight)
        return "push";
    return along <= -straight ? "retreat" : "flank";
}

const std::vector<std::string>& player_moves()
{
    static const std::vector<std::string> moves{"push", "hold", "retreat", "flank",
                                                "peek", "heal", "reload",  "ability"};
    return moves;
}

double PlayerModel::Count::at(double half_life, double now) const
{
    return now > time ? amount * std::exp2(-(now - time) / half_life) : amount;
}

void PlayerModel::Count::add(double half_life, double more, double now)
{
    amount = at(half_life, now) + more;
    time = now;
}

void PlayerModel::moved(const PredictionSettings& settings, std::string_view move, double now)
{
    const std::string name(move);
    if (std::find(player_moves().begin(), player_moves().end(), name) == player_moves().end())
        return;
    moves_[name].add(settings.half_life, 1, now);
    if (!last_.empty())
        after_[{last_, name}].add(settings.half_life, 1, now);
    last_ = name;
}

std::vector<Prediction> PlayerModel::predict(const PredictionSettings& settings, double now) const
{
    std::vector<Prediction> result;
    if (moves_.empty())
        return result;
    double all = 0;
    for (const auto& [name, count] : moves_)
        all += count.at(settings.half_life, now);
    double followed = 0;
    for (const auto& [pair, count] : after_)
        if (pair.first == last_)
            followed += count.at(settings.half_life, now);
    const double even = 1.0 / static_cast<double>(player_moves().size());
    for (const std::string& name : player_moves())
    {
        const auto base = moves_.find(name);
        const auto next = after_.find({last_, name});
        const double seen = base != moves_.end() ? base->second.at(settings.half_life, now) : 0.0;
        const double after = next != after_.end() ? next->second.at(settings.half_life, now) : 0.0;
        // What he does in general stands in for what he does after this move until that was seen often enough.
        const double general = (seen + settings.doubt * even) / (all + settings.doubt);
        Prediction one;
        one.what = name;
        one.chance = (after + settings.doubt * general) / (followed + settings.doubt);
        one.confidence = all / (all + settings.doubt);
        result.push_back(one);
    }
    std::stable_sort(result.begin(), result.end(),
                     [](const Prediction& a, const Prediction& b) { return a.chance > b.chance; });
    return result;
}

void PlayerModel::tried(const TacticSettings& settings, const std::string& plan, double reward, double now)
{
    const double good = std::clamp(reward, 0.0, 1.0);
    Tries& tries = plans_[plan];
    tries.good.add(settings.half_life, good, now);
    tries.bad.add(settings.half_life, 1 - good, now);
}

double PlayerModel::weight(const TacticSettings& settings, std::string_view plan, double normal, double now) const
{
    const auto found = plans_.find(plan);
    if (found == plans_.end())
        return 1;
    const double good = settings.prior + found->second.good.at(settings.half_life, now);
    const double bad = settings.prior + found->second.bad.at(settings.half_life, now);
    const double tries = good + bad;
    // The normal distribution with the mean and spread of the beta distribution of these counts.
    const double mean = good / tries;
    const double spread = std::sqrt(mean * (1 - mean) / (tries + 1));
    const double works = std::clamp(mean + spread * normal, 0.0, 1.0);
    return works < 0.5 ? settings.weight_min + (1 - settings.weight_min) * works * 2
                       : 1 + (settings.weight_max - 1) * (works - 0.5) * 2;
}

void PlayerModel::took(const ChallengeSettings& settings, double hits, double now)
{
    took_.add(settings.half_life, hits, now);
}

void PlayerModel::dealt(const ChallengeSettings& settings, double hits, double now)
{
    dealt_.add(settings.half_life, hits, now);
}

double PlayerModel::balance(const ChallengeSettings& settings, double now) const
{
    const double took = took_.at(settings.half_life, now);
    const double dealt = dealt_.at(settings.half_life, now);
    return (dealt - took) / (dealt + took + settings.prior);
}

double PlayerModel::challenge(const ChallengeSettings& settings, double now) const
{
    if (!settings.enabled)
        return 0;
    const double held = balance(settings, now);
    if (held > settings.high)
        return std::min(1.0, (held - settings.high) / (1 - settings.high));
    if (held < settings.low)
        return std::max(-1.0, (held - settings.low) / (1 + settings.low));
    return 0;
}

double PlayerModel::moves_seen(const PredictionSettings& settings, double now) const
{
    double all = 0;
    for (const auto& [name, count] : moves_)
        all += count.at(settings.half_life, now);
    return all;
}

double PlayerModel::tries_seen(const TacticSettings& settings, std::string_view plan, double now) const
{
    const auto found = plans_.find(plan);
    return found == plans_.end()
               ? 0.0
               : found->second.good.at(settings.half_life, now) + found->second.bad.at(settings.half_life, now);
}

double PlayerModel::hits_seen(const ChallengeSettings& settings, double now) const
{
    return took_.at(settings.half_life, now) + dealt_.at(settings.half_life, now);
}
} // namespace npci
