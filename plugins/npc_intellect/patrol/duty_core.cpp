#include "duty_core.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <iterator>
#include <utility>

namespace npci
{
namespace
{
// The engine compares names the same way.
bool same_name(std::string_view a, std::string_view b)
{
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](unsigned char x, unsigned char y) {
               return std::tolower(x) == std::tolower(y);
           });
}
bool among(const std::vector<std::string>& names, std::string_view name)
{
    return !name.empty() &&
           std::any_of(names.begin(), names.end(), [&](const std::string& at) { return same_name(at, name); });
}
const DutyMan* man_of(const std::vector<DutyMan>& men, Handle who)
{
    const auto at = std::find_if(men.begin(), men.end(), [&](const DutyMan& man) { return man.who == who; });
    return at == men.end() ? nullptr : &*at;
}
double off(const Vec3& a, const Vec3& b)
{
    return static_cast<double>(distance(a, b));
}
void read_classes(const Json& file, const char* name, DutyClasses& out, Problems& problems)
{
    const Json* const part = member(file, name);
    if (!part || !part->IsObject())
    {
        problems.push_back(std::string(name) + " is missing");
        return;
    }
    report_unknown_keys(*part, {"classes", "found_as"}, name, problems);
    out.classes = texts(*part, "classes");
    out.found_as = texts(*part, "found_as");
}
} // namespace

bool DutyNode::operator==(const DutyNode& other) const
{
    return name == other.name && next == other.next && owner == other.owner && at.x == other.at.x &&
           at.y == other.at.y && at.z == other.at.z && yaw == other.yaw;
}

bool read_duty_settings(std::string_view text_in, DutySettings& out, Problems& problems)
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
                        {"format", "enabled", "look", "read_again", "still", "arrive", "home", "turn", "turn_wait",
                         "gap", "wait", "retry", "posts", "points", "keys", "soldier"},
                        "file", problems);
    flag(document, "enabled", out.enabled);
    const std::pair<const char*, double*> numbers[] = {
        {"look", &out.look}, {"read_again", &out.read_again}, {"still", &out.still}, {"arrive", &out.arrive},
        {"home", &out.home}, {"turn", &out.turn},             {"turn_wait", &out.turn_wait},
        {"gap", &out.gap},   {"wait", &out.wait},             {"retry", &out.retry}};
    for (const auto& [name, value] : numbers)
        read_number(document, name, 0, false, *value, "file", problems);
    read_classes(document, "posts", out.posts, problems);
    read_classes(document, "points", out.points, problems);
    if (const Json* const keys = member(document, "keys"); keys && keys->IsObject())
    {
        report_unknown_keys(*keys, {"name", "next", "owner"}, "keys", problems);
        text(*keys, "name", out.name_key);
        text(*keys, "next", out.next_key);
        text(*keys, "owner", out.owner_key);
    }
    if (const Json* const soldier = member(document, "soldier"); soldier && soldier->IsObject())
    {
        report_unknown_keys(*soldier, {"names", "squads", "engine_ways"}, "soldier", problems);
        out.soldier_names = texts(*soldier, "names");
        out.squad_names = texts(*soldier, "squads");
        out.engine_ways = texts(*soldier, "engine_ways");
    }
    if (out.name_key.empty() || out.next_key.empty() || out.owner_key.empty())
    {
        problems.push_back("keys needs name, next and owner");
        return false;
    }
    return true;
}

std::vector<DutyWay> ways_of(const std::vector<DutyNode>& points)
{
    constexpr std::size_t kNone = static_cast<std::size_t>(-1);
    std::map<std::string, std::size_t> named;
    const auto low = [](std::string text) {
        std::transform(text.begin(), text.end(), text.begin(),
                       [](unsigned char at) { return static_cast<char>(std::tolower(at)); });
        return text;
    };
    for (std::size_t at = 0; at < points.size(); ++at)
        if (!points[at].name.empty())
            named.emplace(low(points[at].name), at);
    std::vector<std::size_t> next(points.size(), kNone);
    std::vector<bool> linked(points.size(), false), used(points.size(), false);
    for (std::size_t at = 0; at < points.size(); ++at)
        if (const auto to = named.find(low(points[at].next)); !points[at].next.empty() && to != named.end())
        {
            next[at] = to->second;
            if (to->second != at)
                linked[to->second] = true;
        }
    std::vector<DutyWay> out;
    const auto follow = [&](std::size_t from) {
        DutyWay way;
        std::map<std::size_t, int> place;
        for (std::size_t at = from; at != kNone; at = next[at])
        {
            if (const auto seen = place.find(at); seen != place.end())
            {
                way.loop = seen->second;
                break;
            }
            place.emplace(at, static_cast<int>(way.points.size()));
            used[at] = true;
            way.points.push_back(points[at].at);
            if (!points[at].name.empty())
                way.names.push_back(points[at].name);
            if (way.owner.empty())
                way.owner = points[at].owner;
        }
        // A point that links to itself is its end.
        if (way.loop + 1 == static_cast<int>(way.points.size()))
            way.loop = -1;
        out.push_back(std::move(way));
    };
    for (std::size_t at = 0; at < points.size(); ++at)
        if (!linked[at])
            follow(at);
    for (std::size_t at = 0; at < points.size(); ++at)
        if (!used[at])
            follow(at);
    return out;
}

void DutyCore::configure(DutySettings settings)
{
    settings_ = std::move(settings);
}

void DutyCore::clear()
{
    known_posts_.clear();
    known_points_.clear();
    duties_.clear();
    held_.clear();
    still_since_.clear();
}

void DutyCore::placed(DutyWorld& world, std::vector<DutyNode> posts, std::vector<DutyNode> points)
{
    if (posts == known_posts_ && points == known_points_)
        return;
    known_posts_ = std::move(posts);
    known_points_ = std::move(points);
    for (Duty& duty : duties_)
        if (!duty.scripted)
            drop(world, duty);
    duties_.erase(std::remove_if(duties_.begin(), duties_.end(), [](const Duty& duty) { return !duty.scripted; }),
                  duties_.end());
    for (const DutyNode& node : known_posts_)
    {
        add_post({node.at, node.yaw, node.owner});
        duties_.back().scripted = false;
    }
    for (DutyWay& way : ways_of(known_points_))
    {
        add_way(std::move(way));
        duties_.back().scripted = false;
    }
}

int DutyCore::add_post(DutyPost post)
{
    Duty duty;
    duty.id = ++last_id_;
    duty.scripted = duty.is_post = true;
    duty.post = std::move(post);
    duties_.push_back(std::move(duty));
    return last_id_;
}

int DutyCore::add_way(DutyWay way)
{
    Duty duty;
    duty.id = ++last_id_;
    duty.scripted = true;
    duty.way = std::move(way);
    duties_.push_back(std::move(duty));
    return last_id_;
}

bool DutyCore::remove(DutyWorld& world, int id)
{
    Duty* const duty = find(id);
    if (!duty)
        return false;
    drop(world, *duty);
    duties_.erase(duties_.begin() + (duty - duties_.data()));
    return true;
}

DutyCore::Duty* DutyCore::find(int id)
{
    const auto at = std::find_if(duties_.begin(), duties_.end(), [&](const Duty& duty) { return duty.id == id; });
    return at == duties_.end() ? nullptr : &*at;
}

int DutyCore::duty_of(Handle who) const
{
    const auto at = held_.find(who);
    return at == held_.end() ? 0 : at->second.duty;
}

std::vector<Handle> DutyCore::men_of(int id) const
{
    std::vector<Handle> out;
    for (const Duty& duty : duties_)
        if (duty.id == id)
            for (const Walker& man : duty.men)
                out.push_back(man.who);
    return out;
}

std::size_t DutyCore::posts() const
{
    return static_cast<std::size_t>(
        std::count_if(duties_.begin(), duties_.end(), [](const Duty& duty) { return duty.is_post; }));
}

std::size_t DutyCore::ways() const
{
    return duties_.size() - posts();
}

void DutyCore::drop(DutyWorld& world, Duty& duty)
{
    while (!duty.men.empty())
        release(world, duty.men.back().who, true);
}

// `here`: he can still be told to stop.
void DutyCore::release(DutyWorld& world, Handle who, bool here)
{
    const auto at = held_.find(who);
    if (at == held_.end())
        return;
    if (Duty* const duty = find(at->second.duty))
    {
        const auto his = std::find_if(duty->men.begin(), duty->men.end(), [&](const Walker& man) { return man.who == who; });
        if (his != duty->men.end())
        {
            if (here && his->guards)
                world.guard(who, false);
            if (here && his->sent && !his->there)
                world.stop(who);
            duty->men.erase(his);
        }
    }
    held_.erase(at);
}

void DutyCore::give(DutyWorld& world, Duty& duty, const DutyMan& man, Claim claim)
{
    release(world, man.who, true);
    if (duty.men.empty() && !duty.is_post)
    {
        duty.next = nearest_point(duty.way, man.at);
        duty.backwards = false;
        duty.from = man.at;
        duty.failed = 0;
        duty.rest_until = 0;
    }
    Walker walker;
    walker.who = man.who;
    duty.men.push_back(walker);
    held_[man.who] = {duty.id, claim, duty.is_post};
}

DutyCore::Claim DutyCore::claim_of(const Duty& duty, const DutyMan& man, double now) const
{
    const std::string& owner = owner_of(duty);
    Claim claim = Claim::none;
    if (owner.empty())
    {
        const auto since = still_since_.find(man.who);
        if (man.armed && since != still_since_.end() && now - since->second >= settings_.still)
            claim = Claim::anyone;
    }
    else if (among(man.names, owner))
        claim = Claim::name;
    else if (among(man.squads, owner))
        claim = Claim::squad;
    if (claim == Claim::none || !man.calm || !man.free)
        return Claim::none;
    // What he has already is as good or better.
    if (const auto held = held_.find(man.who); held != held_.end())
        if (held->second.duty == duty.id || held->second.claim > claim ||
            (held->second.claim == claim && (held->second.post || !duty.is_post)))
            return Claim::none;
    // The engine walks him along a path of his own.
    if (claim == Claim::anyone && !man.engine_ways.empty() &&
        std::any_of(duties_.begin(), duties_.end(), [&](const Duty& other) {
            return std::any_of(other.way.names.begin(), other.way.names.end(),
                               [&](const std::string& name) { return among(man.engine_ways, name); });
        }))
        return Claim::none;
    return claim;
}

// The best claim wins, then the nearest man who can get there.
bool DutyCore::take(DutyWorld& world, Duty& duty, const std::vector<DutyMan>& men, double now)
{
    struct Candidate
    {
        const DutyMan* man;
        Claim claim;
        double away;
        Vec3 to;
    };
    std::vector<Candidate> open;
    for (const DutyMan& man : men)
        if (const Claim claim = claim_of(duty, man, now); claim != Claim::none)
        {
            const Vec3 to = duty.is_post ? duty.post.at : duty.way.points[nearest_point(duty.way, man.at)];
            open.push_back({&man, claim, off(man.at, to), to});
        }
    std::stable_sort(open.begin(), open.end(), [](const Candidate& a, const Candidate& b) {
        return a.claim != b.claim ? a.claim > b.claim : a.away < b.away;
    });
    for (const Candidate& at : open)
        if (at.away <= settings_.arrive || world.travel(*at.man, at.to) >= 0)
        {
            give(world, duty, *at.man, at.claim);
            return true;
        }
    if (!open.empty())
        duty.retry_at = now + settings_.retry;
    return false;
}

void DutyCore::hand_out(DutyWorld& world, const std::vector<DutyMan>& men, double now)
{
    // What is meant for somebody comes first, and a post before a path.
    for (const bool owned : {true, false})
        for (const bool post : {true, false})
            for (Duty& duty : duties_)
            {
                if (duty.is_post != post || owner_of(duty).empty() == owned || (!post && duty.way.points.empty()))
                    continue;
                if (duty.men.empty())
                {
                    const bool by_engine = std::any_of(men.begin(), men.end(), [&](const DutyMan& man) {
                        return std::any_of(duty.way.names.begin(), duty.way.names.end(),
                                           [&](const std::string& name) { return among(man.engine_ways, name); });
                    });
                    if (by_engine || now < duty.retry_at || !take(world, duty, men, now))
                        continue;
                }
                if (post)
                    continue;
                // A path for a squad, or for anyone, is walked by all of the squad who have nothing else.
                const DutyMan* const first = man_of(men, duty.men.front().who);
                const Claim claim = held_[duty.men.front().who].claim;
                if (!first || claim == Claim::name)
                    continue;
                for (const DutyMan& man : men)
                    if (man.squad == first->squad && !holds(man.who) && claim_of(duty, man, now) == claim)
                        give(world, duty, man, claim);
            }
}

void DutyCore::tick(DutyWorld& world, const std::vector<DutyMan>& men, double now)
{
    if (!settings_.enabled)
    {
        for (Duty& duty : duties_)
            drop(world, duty);
        return;
    }
    // The dead and the gone leave their place to somebody else.
    for (auto at = held_.begin(); at != held_.end();)
    {
        const Handle who = at->first;
        ++at;
        if (!man_of(men, who))
            release(world, who, false);
    }
    for (auto at = still_since_.begin(); at != still_since_.end();)
        at = man_of(men, at->first) ? std::next(at) : still_since_.erase(at);
    for (const DutyMan& man : men)
        if (man.calm && man.free && !man.moving && !man.scripted)
            still_since_.emplace(man.who, now);
        else
            still_since_.erase(man.who);
    hand_out(world, men, now);
    for (Duty& duty : duties_)
    {
        for (Walker& his : duty.men)
        {
            const DutyMan* const man = man_of(men, his.who);
            if (!man || (man->calm && man->free))
                continue;
            // Whoever wants him now replaces his way. He begins again when it is over.
            if (his.guards)
                world.guard(his.who, false);
            his.sent = his.there = his.guards = false;
            his.retry_at = 0;
        }
        if (duty.is_post)
            stand(world, duty, men, now);
        else if (!duty.men.empty())
            walk(world, duty, men, now);
    }
}

void DutyCore::stand(DutyWorld& world, Duty& duty, const std::vector<DutyMan>& men, double now)
{
    for (Walker& his : duty.men)
    {
        const DutyMan* const man = man_of(men, his.who);
        if (!man || !man->calm || !man->free)
            continue;
        const double away = off(man->at, duty.post.at);
        if (his.there && away > settings_.home)
        {
            if (his.guards)
                world.guard(his.who, false);
            his.there = his.sent = his.guards = false;
        }
        if (!his.there)
        {
            const LegState leg = his.sent ? world.leg(his.who) : LegState::none;
            if (leg == LegState::arrived || away <= settings_.arrive)
            {
                if (his.sent && leg != LegState::arrived)
                    world.stop(his.who);
                his.there = true;
                his.since = now;
            }
            else if (his.sent && (leg == LegState::failed || leg == LegState::none))
            {
                his.sent = false;
                his.retry_at = now + settings_.retry;
            }
            else if (!his.sent && now >= his.retry_at && !man->scripted)
            {
                his.sent = world.go(his.who, duty.post.at, settings_.arrive);
                if (!his.sent)
                    his.retry_at = now + settings_.retry;
            }
            if (!his.there)
                continue;
        }
        // Longer than a look, so it does not run out between 2 of them.
        world.face(his.who, duty.post.at, duty.post.yaw, settings_.look * 4);
        if (his.guards || std::fabs(std::remainder(man->yaw - duty.post.yaw, 360.0)) <= settings_.turn ||
            now - his.since >= settings_.turn_wait)
        {
            world.guard(his.who, true);
            his.guards = true;
        }
    }
}

std::size_t DutyCore::nearest_point(const DutyWay& way, const Vec3& at)
{
    const auto best = std::min_element(way.points.begin(), way.points.end(),
                                       [&](const Vec3& a, const Vec3& b) { return off(a, at) < off(b, at); });
    return static_cast<std::size_t>(best - way.points.begin());
}

void DutyCore::advance(Duty& duty)
{
    const std::size_t last = duty.way.points.size() - 1;
    duty.from = duty.way.points[duty.next];
    if (last == 0)
        return;
    if (duty.way.loop >= 0)
        duty.next = duty.next == last ? static_cast<std::size_t>(duty.way.loop) : duty.next + 1;
    else
    {
        if (duty.next == last)
            duty.backwards = true;
        else if (duty.next == 0)
            duty.backwards = false;
        duty.next = duty.backwards ? duty.next - 1 : duty.next + 1;
    }
    for (Walker& his : duty.men)
        his.sent = his.there = false;
}

void DutyCore::walk(DutyWorld& world, Duty& duty, const std::vector<DutyMan>& men, double now)
{
    if (now < duty.rest_until)
        return;
    const Vec3 goal = duty.way.points[duty.next];
    const Vec3 piece = goal - duty.from;
    const double far = static_cast<double>(length(piece));
    Walker* first = nullptr;
    bool all = true, reached = false;
    double rank = 0;
    for (Walker& his : duty.men)
    {
        const DutyMan* const man = man_of(men, his.who);
        if (!man || !man->calm || !man->free)
            continue;
        // The others stop behind the first one, on the piece they came along.
        const double back = std::min(settings_.gap * rank, far);
        const Vec3 place = far > 0 ? goal - piece * static_cast<float>(back / far) : goal;
        rank += 1;
        if (!his.there)
        {
            const LegState leg = his.sent ? world.leg(his.who) : LegState::none;
            const bool near = off(man->at, place) <= settings_.arrive;
            if (leg == LegState::arrived || near)
                his.there = true;
            else if (his.sent && (leg == LegState::failed || leg == LegState::none))
                his.there = true;
            else if (!his.sent && !man->scripted)
            {
                his.sent = world.go(his.who, place, settings_.arrive);
                his.there = !his.sent;
            }
            if (his.there)
            {
                his.since = now;
                // The first one decides whether this point can be reached at all.
                if (!first)
                    duty.failed = leg == LegState::arrived || near ? 0 : duty.failed + 1;
            }
        }
        if (!first)
        {
            first = &his;
            reached = his.there;
        }
        all = all && his.there;
    }
    if (!first || !reached || !(all || now - first->since >= settings_.wait))
        return;
    const bool none = duty.failed >= duty.way.points.size();
    if (none)
    {
        duty.failed = 0;
        duty.rest_until = now + settings_.retry;
        for (Walker& his : duty.men)
            his.sent = his.there = false;
    }
    advance(duty);
}
} // namespace npci
