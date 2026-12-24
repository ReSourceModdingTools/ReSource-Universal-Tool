#include "player_model.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "vendor/rapidjson/prettywriter.h"
#include "vendor/rapidjson/stringbuffer.h"

namespace npci
{
namespace
{
constexpr const char* kFormat = "npc-intellect-players-v1";
} // namespace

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

void read_persistence_settings(const Json* object, PersistenceSettings& out, SettingsReport& report)
{
    SettingsSection section(object, "persistence", report);
    section.toggle("enabled", out.enabled);
    section.words("file", out.file);
    // It is a name inside the game folder, never a way out of it.
    if (out.file.empty() || out.file.find_first_of("/\\:") != std::string::npos || out.file.front() == '.')
        report.errors.push_back("persistence: file has to be a plain file name");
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

void PlayerModel::store(Learned& out) const
{
    for (const auto& [name, count] : moves_)
        out["move/" + name] = count.amount;
    for (const auto& [pair, count] : after_)
        out["after/" + pair.first + "/" + pair.second] = count.amount;
    for (const auto& [plan, tries] : plans_)
    {
        out["good/" + plan] = tries.good.amount;
        out["bad/" + plan] = tries.bad.amount;
    }
}

void PlayerModel::restore(const Learned& from, double now)
{
    const auto under = [](const std::string& key, const char* group, std::string& rest) {
        const std::string head = std::string(group) + "/";
        if (key.compare(0, head.size(), head) != 0)
            return false;
        rest = key.substr(head.size());
        return !rest.empty();
    };
    for (const auto& [key, amount] : from)
    {
        std::string rest;
        const Count count{amount, now};
        if (under(key, "move", rest))
            moves_[rest] = count;
        else if (under(key, "good", rest))
            plans_[rest].good = count;
        else if (under(key, "bad", rest))
            plans_[rest].bad = count;
        else if (under(key, "after", rest))
            if (const std::size_t cut = rest.find('/'); cut != std::string::npos)
                after_[{rest.substr(0, cut), rest.substr(cut + 1)}] = count;
    }
}

bool PlayerModel::empty() const
{
    return moves_.empty() && plans_.empty();
}

std::string write_learned(const std::map<std::string, Learned>& players)
{
    rapidjson::Document json(rapidjson::kObjectType);
    auto& memory = json.GetAllocator();
    json.AddMember("format", rapidjson::StringRef(kFormat), memory);
    Json list(rapidjson::kObjectType);
    for (const auto& [player, learned] : players)
    {
        Json one(rapidjson::kObjectType);
        for (const auto& [name, amount] : learned)
            one.AddMember(Json(name.c_str(), memory), Json(amount), memory);
        list.AddMember(Json(player.c_str(), memory), one, memory);
    }
    json.AddMember("players", list, memory);
    rapidjson::StringBuffer buffer;
    rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
    writer.SetIndent(' ', 1);
    json.Accept(writer);
    return std::string(buffer.GetString(), buffer.GetSize()) + "\n";
}

bool read_learned(std::string_view text_in, std::map<std::string, Learned>& out, std::string& error)
{
    rapidjson::Document json;
    if (!parse_json(text_in, json, error))
        return false;
    std::string format;
    const Json* const players = json.IsObject() ? member(json, "players") : nullptr;
    if (!players || !players->IsObject() || !text(json, "format", format) || format != kFormat)
    {
        error = "it is not a file of learned players";
        return false;
    }
    out.clear();
    for (const auto& entry : json_members(*players))
    {
        if (!entry.value.IsObject())
            continue;
        Learned& learned = out[std::string(entry.name.GetString(), entry.name.GetStringLength())];
        for (const auto& one : json_members(entry.value))
            if (one.value.IsNumber() && one.value.GetDouble() >= 0)
                learned[std::string(one.name.GetString(), one.name.GetStringLength())] = one.value.GetDouble();
    }
    return true;
}

std::string player_key(std::int64_t account)
{
    // FNV-1a over the 8 bytes. It tells players apart without keeping the account number.
    std::uint64_t hash = 14695981039346656037ull;
    const std::uint64_t number = static_cast<std::uint64_t>(account);
    for (int shift = 0; shift < 64; shift += 8)
        hash = (hash ^ ((number >> shift) & 0xffu)) * 1099511628211ull;
    char name[17] = {};
    std::snprintf(name, sizeof(name), "%016llx", static_cast<unsigned long long>(hash));
    return name;
}
} // namespace npci
