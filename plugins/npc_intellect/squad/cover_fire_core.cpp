#include "cover_fire_core.hpp"

#include "assign_core.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace npci
{
namespace
{
using M = FireModeSettings;
constexpr NumberKey<M> kMode[] = {
    {"burst_share", &M::burst_share, 0.001, kAnyNumber},
    {"rest_share", &M::rest_share, 0, kAnyNumber},
    {"silence_s", &M::silence, 0, kAnyNumber},
};
using F = CoverFireSettings;
constexpr NumberKey<F> kFire[] = {
    {"overlap_s", &F::overlap, 0, kAnyNumber},
    {"overlap_share", &F::overlap_share, 0, 1},
    {"plan_ahead_s", &F::plan_ahead, 0.001, kAnyNumber},
    {"opening_s", &F::opening_seconds, 0, kAnyNumber},
    {"move_share", &F::move_share, 0, 1},
    {"reload_share", &F::reload_share, 0, 1},
    {"early_reload_below", &F::early_reload, 0, 1},
    {"token_life_s", &F::token_life, 0.001, kAnyNumber},
};
} // namespace

bool ReservationTable::in_the_way(const Reservation& held, const Reservation& wanted)
{
    const auto lists = [](const std::vector<std::string>& ids, const std::string& id) {
        return std::find(ids.begin(), ids.end(), id) != ids.end();
    };
    return held.resource == wanted.resource || lists(held.blocks, wanted.resource) ||
           lists(wanted.blocks, held.resource);
}

bool ReservationTable::reserve(const Reservation& wanted, double now, Handle* holder,
                               std::vector<Reservation>* displaced)
{
    if (wanted.resource.empty() || wanted.holder == kNoHandle || wanted.until <= now)
        return false;
    expire(now);
    for (const Reservation& held : grants_)
        if (held.holder != wanted.holder && in_the_way(held, wanted) && held.until > wanted.from &&
            held.from < wanted.until && held.priority >= wanted.priority)
        {
            if (holder)
                *holder = held.holder;
            return false;
        }
    for (auto at = grants_.begin(); at != grants_.end();)
    {
        const bool same = at->holder == wanted.holder && at->resource == wanted.resource;
        const bool loses = at->holder != wanted.holder && in_the_way(*at, wanted) && at->until > wanted.from &&
                           at->from < wanted.until;
        if (loses && displaced)
            displaced->push_back(*at);
        at = same || loses ? grants_.erase(at) : std::next(at);
    }
    grants_.push_back(wanted);
    if (holder)
        *holder = wanted.holder;
    return true;
}

bool ReservationTable::hand_over(std::string_view resource, Handle from, Handle to, double until)
{
    for (Reservation& held : grants_)
        if (held.holder == from && held.resource == resource)
        {
            held.holder = to;
            held.until = until;
            return true;
        }
    return false;
}

void ReservationTable::release(Handle holder, std::string_view resource)
{
    grants_.erase(std::remove_if(grants_.begin(), grants_.end(),
                                 [&](const Reservation& r) { return r.holder == holder && r.resource == resource; }),
                  grants_.end());
}

void ReservationTable::release_all(Handle holder)
{
    grants_.erase(std::remove_if(grants_.begin(), grants_.end(),
                                 [&](const Reservation& r) { return r.holder == holder; }),
                  grants_.end());
}

void ReservationTable::release_purpose(Handle holder, std::string_view purpose)
{
    grants_.erase(std::remove_if(grants_.begin(), grants_.end(),
                                 [&](const Reservation& r) { return r.holder == holder && r.purpose == purpose; }),
                  grants_.end());
}

void ReservationTable::expire(double now)
{
    grants_.erase(
        std::remove_if(grants_.begin(), grants_.end(), [&](const Reservation& r) { return r.until <= now; }),
        grants_.end());
}

void ReservationTable::clear()
{
    grants_.clear();
}

Handle ReservationTable::conflict(std::string_view resource, Handle soldier, double now) const
{
    Reservation wanted;
    wanted.resource = std::string(resource);
    for (const Reservation& held : grants_)
        if (held.holder != soldier && held.from <= now && held.until > now && in_the_way(held, wanted))
            return held.holder;
    return kNoHandle;
}

std::vector<Reservation> ReservationTable::of(Handle holder) const
{
    std::vector<Reservation> out;
    for (const Reservation& held : grants_)
        if (held.holder == holder)
            out.push_back(held);
    return out;
}

std::vector<std::string> ReservationTable::taken(Handle except, double now) const
{
    std::vector<std::string> out;
    for (const Reservation& held : grants_)
        if (held.holder != except && held.until > now)
        {
            out.push_back(held.resource);
            out.insert(out.end(), held.blocks.begin(), held.blocks.end());
        }
    return out;
}

std::size_t ReservationTable::size() const
{
    return grants_.size();
}

const FireModeSettings& CoverFireSettings::mode(FireMode which) const
{
    switch (which)
    {
    case FireMode::opening:
        return opening;
    case FireMode::aimed:
        return aimed;
    default:
        return sustain;
    }
}

void read_cover_fire_settings(const Json& root, CoverFireSettings& out, Problems& problems)
{
    const Json* const object = object_of(root, "fire", "npc-tactics", problems);
    if (!object)
        return;
    read_numbers(*object, out, kFire, "fire", problems, {"opening", "sustain", "aimed"});
    if (const Json* const mode = object_of(*object, "opening", "fire", problems))
        read_numbers(*mode, out.opening, kMode, "fire opening", problems);
    if (const Json* const mode = object_of(*object, "sustain", "fire", problems))
        read_numbers(*mode, out.sustain, kMode, "fire sustain", problems);
    if (const Json* const mode = object_of(*object, "aimed", "fire", problems))
        read_numbers(*mode, out.aimed, kMode, "fire aimed", problems);
}

bool TokenPool::take(const CoverFireSettings& set, Handle who, int element, Token token, const TokenFacts& facts,
                     double now)
{
    if (who == kNoHandle)
        return false;
    expire(now);
    const auto mine = std::find_if(held_.begin(), held_.end(),
                                   [&](const Held& held) { return held.who == who && held.token == token; });
    if (mine != held_.end() && (token != Token::shoot || mine->target == facts.target))
        return true;

    double share = 0;
    std::size_t used = 0;
    bool forced = false;
    switch (token)
    {
    case Token::move:
        share = set.move_share;
        used = count(Token::move, element);
        // 2 men side by side in the open are 1 target, and nobody runs under fire that is not held down. A man
        // who is alone has nobody to cover him and nobody to wait for.
        if (facts.strength > 1 && (!facts.held_down || has(facts.neighbour, Token::move)))
            return false;
        break;
    case Token::reload:
        share = set.reload_share;
        used = count(Token::reload, element);
        forced = facts.empty;
        break;
    case Token::shoot:
        // Without a target of his own he would be 1 too many on somebody else's.
        if (facts.target == kNoHandle)
            return false;
        used = static_cast<std::size_t>(std::count_if(held_.begin(), held_.end(), [&](const Held& held) {
            return held.token == Token::shoot && held.target == facts.target && held.who != who;
        }));
        // The first ones always may, whatever their weapons do.
        if (static_cast<double>(used) >= facts.least)
        {
            double rate = facts.rate;
            for (const Held& held : held_)
                if (held.token == Token::shoot && held.target == facts.target && held.who != who)
                    rate += held.rate;
            if (rate > facts.most_rate)
                return false;
        }
        break;
    }
    // The pool grows with the men; 1 always may, else a small squad would stand still.
    // For shooting the limit is the one the targets are shared out by.
    const double room =
        token == Token::shoot
            ? static_cast<double>(shooters_allowed(facts.share, facts.strength, facts.least))
            : std::max(1.0, std::floor(static_cast<double>(facts.strength) * share * facts.share + 1e-9));
    if (!forced && static_cast<double>(used) >= room)
        return false;
    if (mine != held_.end())
        held_.erase(mine);
    Held held;
    held.who = who;
    held.element = element;
    held.token = token;
    held.target = facts.target;
    held.rate = facts.rate;
    held.until = now + set.token_life;
    held_.push_back(held);
    return true;
}

void TokenPool::drop(Handle who, Token token)
{
    held_.erase(std::remove_if(held_.begin(), held_.end(),
                               [&](const Held& held) { return held.who == who && held.token == token; }),
                held_.end());
}

void TokenPool::drop_all(Handle who)
{
    held_.erase(std::remove_if(held_.begin(), held_.end(), [&](const Held& held) { return held.who == who; }),
                held_.end());
}

bool TokenPool::has(Handle who, Token token) const
{
    return std::any_of(held_.begin(), held_.end(),
                       [&](const Held& held) { return held.who == who && held.token == token; });
}

void TokenPool::expire(double now)
{
    held_.erase(std::remove_if(held_.begin(), held_.end(), [&](const Held& held) { return held.until <= now; }),
                held_.end());
}

std::size_t TokenPool::count(Token token, int element) const
{
    return static_cast<std::size_t>(std::count_if(held_.begin(), held_.end(), [&](const Held& held) {
        return held.token == token && held.element == element;
    }));
}

void FireSchedule::begin(FireMode wanted, double now)
{
    if (wanted == FireMode::hold)
    {
        stop();
        return;
    }
    // An opening that has turned into steady fire does not start over.
    if (wanted == mode_ || (wanted == FireMode::opening && mode_ == FireMode::sustain))
        return;
    if (mode_ == FireMode::hold)
    {
        covered_ = now;
        started_ = now;
        last_end_ = now;
    }
    mode_ = wanted;
}

void FireSchedule::stop()
{
    mode_ = FireMode::hold;
    bursts_.clear();
    ready_.clear();
    keeps_ = true;
    bound_ = 0;
}

void FireSchedule::update(const CoverFireSettings& set, const std::vector<Shooter>& shooters, double now, Random& dice)
{
    if (mode_ == FireMode::hold)
        return;
    // The heavy start turns into steady fire by itself.
    if (mode_ == FireMode::opening && now - started_ >= set.opening_seconds)
        mode_ = FireMode::sustain;
    const FireModeSettings& how = set.mode(mode_);
    bound_ = how.silence;

    const auto able = [&](Handle who) -> const Shooter* {
        for (const Shooter& shooter : shooters)
            if (shooter.who == who)
                return shooter.can_fire && shooter.burst > 0 ? &shooter : nullptr;
        return nullptr;
    };
    // Bursts of men who cannot shoot any more fall out; what they had begun ends now.
    std::vector<Burst> kept;
    double covered = -kAnyNumber;
    for (Burst& burst : bursts_)
    {
        const Shooter* const man = able(burst.who);
        if (!man)
        {
            if (burst.begin < now)
            {
                covered = std::max(covered, std::min(burst.end, now));
                last_end_ = std::max(last_end_, std::min(burst.end, now));
            }
            ready_.erase(burst.who);
            continue;
        }
        covered = std::max(covered, burst.end);
        if (burst.end <= now)
        {
            last_end_ = std::max(last_end_, burst.end);
            continue;
        }
        burst.target = man->target;
        burst.aim = man->aim;
        burst.has_aim = man->has_aim;
        kept.push_back(burst);
    }
    bursts_ = std::move(kept);
    if (covered > -kAnyNumber)
        covered_ = covered;

    std::size_t men = 0;
    double cycle = 0, burst_sum = 0;
    for (const Shooter& shooter : shooters)
        if (able(shooter.who))
        {
            ++men;
            burst_sum += shooter.burst * how.burst_share;
            cycle += shooter.burst * how.burst_share + shooter.rest * how.rest_share;
        }
    if (men == 0)
    {
        keeps_ = how.silence <= 0;
        return;
    }
    const double count = static_cast<double>(men);
    // When the men cannot fire without a break, the breaks are spread evenly and not left to 1 long one.
    const double pause = std::max(0.0, (cycle / count - burst_sum) / count);

    while (covered_ < now + set.plan_ahead)
    {
        // The man who has rested longest is next, with a little chance so nobody can count the rhythm.
        const Shooter* next = nullptr;
        double soonest = 0;
        for (const Shooter& shooter : shooters)
        {
            if (!able(shooter.who))
                continue;
            const auto known = ready_.find(shooter.who);
            const double ready = known == ready_.end() ? now : known->second;
            const double order = ready + dice.range(0, set.overlap);
            if (!next || order < soonest)
            {
                next = &shooter;
                soonest = order;
            }
        }
        const double burst = next->burst * how.burst_share;
        const double overlap = pause > 0 ? 0.0 : std::min(set.overlap, burst * set.overlap_share);
        const auto known = ready_.find(next->who);
        const double ready = known == ready_.end() ? now : known->second;
        Burst made;
        made.who = next->who;
        made.begin = std::max({now, ready, covered_ + pause - overlap});
        made.end = made.begin + burst;
        made.target = next->target;
        made.aim = next->aim;
        made.has_aim = next->has_aim;
        covered_ = std::max(covered_, made.end);
        ready_[next->who] = made.end + next->rest * how.rest_share;
        bursts_.push_back(made);
    }

    // A gap counts from when it is planned until it is over, not only in the look that planned it. 1 that is over is
    // what silent() tells.
    keeps_ = how.silence <= 0 || pause <= how.silence;
    double fired_until = last_end_;
    for (const Burst& burst : bursts_)
    {
        if (how.silence > 0 && burst.begin > now && burst.begin - fired_until > how.silence)
            keeps_ = false;
        fired_until = std::max(fired_until, burst.end);
    }
}

FireSlot FireSchedule::slot(Handle who, double now) const
{
    FireSlot out;
    bool found = false;
    for (const Burst& burst : bursts_)
    {
        if (burst.who != who || burst.end <= now)
            continue;
        if (!found)
        {
            out.mode = burst.begin <= now ? mode_ : FireMode::hold;
            out.begin = burst.begin;
            out.end = burst.end;
            out.next = burst.begin <= now ? 0 : burst.begin;
            out.target = burst.target;
            out.aim = burst.aim;
            out.has_aim = burst.has_aim;
            found = true;
        }
        else
        {
            out.next = burst.begin;
            break;
        }
    }
    return out;
}

FireMode FireSchedule::mode() const
{
    return mode_;
}

bool FireSchedule::keeps_bound() const
{
    return keeps_;
}

double FireSchedule::bound() const
{
    return bound_;
}

double FireSchedule::silent(double now) const
{
    if (mode_ == FireMode::hold)
        return 0;
    double last = last_end_;
    for (const Burst& burst : bursts_)
    {
        if (burst.begin <= now && now < burst.end)
            return 0;
        if (burst.end <= now)
            last = std::max(last, burst.end);
    }
    return std::max(0.0, now - last);
}

bool FireSchedule::running() const
{
    return mode_ != FireMode::hold;
}
} // namespace npci
