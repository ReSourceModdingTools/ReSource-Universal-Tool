#include "stealth_core.hpp"

#include <cmath>
#include <utility>

#include "../comms/facts.hpp"

namespace npci
{
namespace
{
constexpr double kDegrees = 57.295779513082323;

bool read_level(const std::string& name, AlertLevel& out)
{
    if (name == "relaxed")
        out = AlertLevel::relaxed;
    else if (name == "suspicious")
        out = AlertLevel::suspicious;
    else
        return false;
    return true;
}
} // namespace

bool read_stealth_settings(std::string_view text_in, StealthSettings& out, Problems& problems)
{
    rapidjson::Document document;
    std::string error;
    if (!parse_json(text_in, document, error))
    {
        problems.push_back(error);
        return false;
    }
    if (!document.IsObject())
    {
        problems.push_back("not an object");
        return false;
    }
    report_unknown_keys(document,
                        {"format", "enabled", "look", "near", "behind", "near_slack", "behind_slack", "noticed",
                         "retry", "unaware", "prompt", "broken", "pairs"},
                        "file", problems);
    flag(document, "enabled", out.enabled);
    read_number(document, "look", 0, false, out.look, "file", problems);
    read_number(document, "near", 0, true, out.within, "file", problems);
    read_number(document, "behind", 0, true, out.behind, "file", problems);
    read_number(document, "near_slack", 0, false, out.near_slack, "file", problems);
    read_number(document, "behind_slack", 0, false, out.behind_slack, "file", problems);
    read_number(document, "noticed", 0, true, out.noticed, "file", problems);
    read_number(document, "retry", 0, false, out.retry, "file", problems);
    text(document, "prompt", out.prompt);
    text(document, "broken", out.broken);
    for (const std::string& name : texts(document, "unaware"))
    {
        AlertLevel level = AlertLevel::relaxed;
        if (read_level(name, level))
            out.unaware.insert(level);
        else
            problems.push_back("unaware: " + name + " is neither relaxed nor suspicious");
    }
    if (out.unaware.empty())
    {
        problems.push_back("unaware names no alert level");
        return false;
    }
    if (const Json* const rows = member(document, "pairs"))
    {
        if (!rows->IsArray())
        {
            problems.push_back("pairs is not a list");
            return true;
        }
        for (const Json& row : rows->GetArray())
        {
            ExecutionPair pair;
            // The script gets all of them as 1 text of words, so a name has no blank.
            if (!row.IsObject() || !text(row, "attacker", pair.attacker) || !text(row, "victim", pair.victim) ||
                pair.attacker.empty() || pair.victim.empty() ||
                (pair.attacker + pair.victim).find(' ') != std::string::npos)
                problems.push_back("a row of pairs needs the clips attacker and victim and is left out");
            else
                out.pairs.push_back(std::move(pair));
        }
    }
    return true;
}

double off_behind(const Vec3& soldier, double yaw, const Vec3& player)
{
    const double x = static_cast<double>(player.x - soldier.x), y = static_cast<double>(player.y - soldier.y);
    if (x == 0 && y == 0)
        return 180;
    return std::fabs(std::remainder(std::atan2(y, x) * kDegrees - (yaw + 180), 360.0));
}

void StealthCore::configure(StealthSettings next)
{
    settings_ = std::move(next);
    refused_.clear();
}

bool StealthCore::fits(const StealthWorld& world, const StealthMan& man, const StealthPlayer& player,
                       bool stands) const
{
    return settings_.enabled && man.free && man.team != player.team && settings_.unaware.contains(man.level) &&
           static_cast<double>(distance(man.at, player.at)) <=
               settings_.within + (stands ? settings_.near_slack : 0) &&
           off_behind(man.at, man.yaw, player.at) <= settings_.behind + (stands ? settings_.behind_slack : 0) &&
           world.noticed(man.who, player.who) < settings_.noticed;
}

void StealthCore::tick(StealthWorld& world, const std::vector<StealthMan>& men,
                       const std::vector<StealthPlayer>& players, double now)
{
    std::set<Pair> good;
    for (const StealthMan& man : men)
        if (!running_.contains(man.who))
            for (const StealthPlayer& player : players)
                if (const Pair pair{man.who, player.who}; fits(world, man, player, offers_.contains(pair)))
                    good.insert(pair);

    // Taken back first, so nobody holds an offer longer than it is true.
    for (auto entry = offers_.begin(); entry != offers_.end();)
    {
        if (good.contains(*entry))
        {
            ++entry;
            continue;
        }
        const Pair pair = *entry;
        entry = offers_.erase(entry);
        world.withdraw(pair.first, pair.second);
    }
    std::erase_if(refused_, [&](const auto& entry) { return now >= entry.second; });
    for (const Pair& pair : good)
    {
        if (offers_.contains(pair) || refused_.contains(pair))
            continue;
        if (world.offer(pair.first, pair.second))
            offers_.insert(pair);
        else
            refused_[pair] = now + settings_.retry;
    }
}

void StealthCore::began(Handle soldier)
{
    std::erase_if(offers_, [&](const Pair& pair) { return pair.first == soldier; });
    running_.insert(soldier);
}

void StealthCore::over(Handle soldier)
{
    running_.erase(soldier);
}

void StealthCore::gone(Handle who)
{
    const auto part = [&](const Pair& pair) { return pair.first == who || pair.second == who; };
    std::erase_if(offers_, part);
    std::erase_if(refused_, [&](const auto& entry) { return part(entry.first); });
    running_.erase(who);
}

void StealthCore::clear()
{
    offers_.clear();
    refused_.clear();
    running_.clear();
}

bool StealthCore::offered(Handle soldier, Handle player) const
{
    return offers_.contains({soldier, player});
}

bool StealthCore::running(Handle soldier) const
{
    return running_.contains(soldier);
}
} // namespace npci
