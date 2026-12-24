#include "tap_core.hpp"

#include <algorithm>
#include <iterator>
#include <map>

namespace npci
{
bool read_taps(const Json& object, TapSettings& out, Problems& problems)
{
    const std::size_t before = problems.size();
    report_unknown_keys(object, {"enabled", "body_seconds", "kinds"}, "taps", problems);
    TapSettings settings;
    flag(object, "enabled", settings.enabled);
    read_number(object, "body_seconds", 0, true, settings.body_seconds, "taps", problems);
    const Json* const kinds = member(object, "kinds");
    if (!kinds || !kinds->IsObject())
    {
        problems.push_back("taps: kinds is missing or not an object");
        return false;
    }
    for (auto at = kinds->MemberBegin(); at != kinds->MemberEnd(); ++at)
    {
        const auto& entry = *at;
        TapKind kind;
        kind.id = entry.name.GetString();
        const std::string where = "tap " + kind.id;
        const Json& row = entry.value;
        report_unknown_keys(row,
                            {"carrier", "who", "by_use", "by_events", "range", "facing", "keep_range", "seconds",
                             "needs_radio", "hears", "not_hears", "share_team", "copy_in_earshot", "notice_chance",
                             "notice_after", "notice_ends", "cuts", "cuts_who", "cut_seconds", "denies", "resist",
                             "resist_seconds"},
                            where, problems);
        std::string word;
        if (!text(row, "carrier", word) || (word != "alive" && word != "dead" && word != "object"))
            problems.push_back(where + ": carrier is not alive, dead or object");
        kind.carrier = word == "dead" ? TapCarrier::dead : word == "object" ? TapCarrier::object : TapCarrier::alive;
        word.clear();
        if (!text(row, "who", word) || (word != "anyone" && word != "enemies" && word != "allowed"))
            problems.push_back(where + ": who is not anyone, enemies or allowed");
        kind.who = word == "anyone" ? TapWho::anyone : word == "allowed" ? TapWho::allowed : TapWho::enemies;
        flag(row, "by_use", kind.by_use);
        kind.by_events = texts(row, "by_events");
        read_number(row, "range", 0, true, kind.range, where, problems);
        read_number(row, "facing", -1, false, kind.facing, where, problems);
        read_number(row, "keep_range", 0, false, kind.keep_range, where, problems);
        read_number(row, "seconds", 0, true, kind.seconds, where, problems);
        flag(row, "needs_radio", kind.needs_radio);
        kind.hears = texts(row, "hears");
        kind.not_hears = texts(row, "not_hears");
        word = "never";
        text(row, "cuts", word);
        if (word != "never" && word != "running" && word != "noticed")
            problems.push_back(where + ": cuts is not never, running or noticed");
        kind.cuts = word == "running"   ? RadioCut::running
                    : word == "noticed" ? RadioCut::noticed
                                        : RadioCut::never;
        word = "carrier";
        text(row, "cuts_who", word);
        if (word != "carrier" && word != "squad")
            problems.push_back(where + ": cuts_who is not carrier or squad");
        kind.cuts_squad = word == "squad";
        read_number(row, "cut_seconds", 0, kind.cuts == RadioCut::noticed, kind.cut_seconds, where, problems);
        // A jammer passes nothing on. Anything else without a kind to hear is a mistake.
        if (kind.hears.empty() && kind.cuts != RadioCut::running)
            problems.push_back(where + ": hears is empty, so it would pass nothing on");
        flag(row, "share_team", kind.share_team);
        flag(row, "denies", kind.denies);
        text(row, "resist", kind.resist);
        read_number(row, "resist_seconds", 0, false, kind.resist_seconds, where, problems);
        flag(row, "copy_in_earshot", kind.copy_in_earshot);
        read_number(row, "notice_chance", 0, false, kind.notice_chance, where, problems);
        read_span(row, "notice_after", kind.notice_chance > 0, kind.notice_after, where, problems);
        flag(row, "notice_ends", kind.notice_ends);
        settings.kinds.push_back(std::move(kind));
    }
    if (problems.size() != before)
        return false;
    out = std::move(settings);
    return true;
}

void Taps::configure(TapSettings settings)
{
    settings_ = std::move(settings);
}

const TapSettings& Taps::settings() const
{
    return settings_;
}

const TapKind* Taps::kind(std::string_view id) const
{
    for (const TapKind& kind : settings_.kinds)
        if (kind.id == id)
            return &kind;
    return nullptr;
}

void Taps::set_carrier(Handle soldier, SquadId squad, bool carries)
{
    if (carries)
        carriers_[soldier] = squad;
    else
        carriers_.erase(soldier);
}

bool Taps::carrier(Handle soldier) const
{
    return carriers_.count(soldier) > 0;
}

const std::unordered_map<Handle, SquadId>& Taps::carriers() const
{
    return carriers_;
}

bool Taps::has_radio(SquadId squad) const
{
    return std::any_of(carriers_.begin(), carriers_.end(), [squad](const auto& row) { return row.second == squad; });
}

void Taps::died(Handle soldier, const Vec3& where, double now)
{
    const auto known = carriers_.find(soldier);
    if (known == carriers_.end())
        return;
    fallen_.push_back({soldier, known->second, where, now});
    carriers_.erase(known);
}

void Taps::leave_net(Handle soldier, const Vec3& where, double now)
{
    died(soldier, where, now);
    off_net_.insert(soldier);
}

void Taps::join_net(Handle soldier)
{
    if (off_net_.erase(soldier) == 0)
        return;
    const auto his = std::find_if(fallen_.begin(), fallen_.end(),
                                  [soldier](const FallenRadio& radio) { return radio.body == soldier; });
    if (his == fallen_.end())
        return;
    carriers_[soldier] = his->squad;
    fallen_.erase(his);
}

bool Taps::off_net(Handle soldier) const
{
    return off_net_.count(soldier) > 0;
}

bool Taps::jam(const std::vector<Handle>& inside, Handle by, double seconds, double now)
{
    std::vector<Jammed> all;
    for (const Handle who : inside)
        all.push_back({who, seconds});
    return jam(all, by, now);
}

bool Taps::jam(const std::vector<Jammed>& inside, Handle by, double now)
{
    std::map<std::pair<SquadId, Handle>, double> hit; // in 1 order, a replay needs it
    for (const Jammed& row : inside)
        if (const auto known = carriers_.find(row.carrier); known != carriers_.end() && row.seconds > 0)
        {
            double& longest = hit[{known->second, row.carrier}];
            longest = std::max(longest, row.seconds);
        }
    const auto add = [&](Handle carrier, SquadId squad, double seconds) {
        for (Cut& row : cuts_)
            if (row.jams && row.carrier == carrier && row.squad == squad && row.ends > now)
            {
                row.ends = std::max(row.ends, now + seconds);
                row.by = by;
                return;
            }
        cuts_.push_back({carrier, squad, now + seconds, by, true});
    };
    for (const auto& [key, seconds] : hit)
    {
        const SquadId squad = key.first;
        const bool whole = std::all_of(carriers_.begin(), carriers_.end(), [&](const auto& row) {
            return row.second != squad || hit.count({row.second, row.first}) > 0;
        });
        double shortest = seconds;
        for (const auto& [other, his] : hit)
            if (other.first == squad)
                shortest = std::min(shortest, his);
        if (whole)
            add(kNoHandle, squad, shortest);
        if (!whole || seconds > shortest)
            add(key.second, squad, seconds);
    }
    return !hit.empty();
}

bool Taps::jammed(SquadId squad, double now) const
{
    const std::vector<Cut> all = cuts(now);
    return std::any_of(all.begin(), all.end(), [squad](const Cut& row) {
        return row.jams && row.carrier == kNoHandle && row.squad == squad;
    });
}

void Taps::follow_call(const Event& event, double now)
{
    if (event.kind == "backup.call_started")
    {
        const double seconds = event.number("seconds");
        calls_[event.squad] = {event.source, event.number("id"), seconds > 0 ? now + seconds : 0};
        return;
    }
    const bool granted = event.kind == "backup.granted";
    if (!granted && event.kind != "backup.call_cut" && event.kind != "backup.refused")
        return;
    if (granted)
        for (const Receiver& listener : receivers(event.squad, event.kind))
        {
            Event told = event;
            told.kind = "tap.landing";
            told.time = now;
            told.subject = listener.player;
            if (const auto call = calls_.find(event.squad); told.source == kNoHandle && call != calls_.end())
                told.source = call->second.caller;
            events_.push_back(std::move(told));
        }
    calls_.erase(event.squad);
}

bool Taps::deny(Handle player, double now)
{
    for (const Running& tap : running_)
    {
        const TapKind* const row = tap.view.player == player ? kind(tap.view.kind) : nullptr;
        const auto call = calls_.find(tap.view.squad);
        if (!row || !row->denies || call == calls_.end() || (call->second.ends > 0 && now >= call->second.ends))
            continue;
        Event event;
        event.kind = "comms.call_denied";
        event.time = now;
        event.source = player;
        event.subject = call->second.caller;
        event.squad = tap.view.squad;
        event.set("id", call->second.id);
        events_.push_back(std::move(event));
        calls_.erase(call);
        return true;
    }
    return false;
}

bool Taps::radio_works(SquadId squad, double now) const
{
    const std::vector<Cut> all = cuts(now);
    return std::any_of(carriers_.begin(), carriers_.end(), [&](const auto& row) {
        return row.second == squad && forced_.count(row.first) == 0 && off_net_.count(row.first) == 0 &&
               std::none_of(all.begin(), all.end(), [&](const Cut& cut) {
                   return cut.carrier == kNoHandle ? cut.squad == squad : cut.carrier == row.first;
               });
    });
}

void Taps::tell_jams(const std::vector<Cut>& all, double now)
{
    std::map<SquadId, const Cut*> jammed_now;
    for (const Cut& row : all)
        if (row.jams && row.carrier == kNoHandle)
        {
            const Cut*& last = jammed_now[row.squad];
            // The 1 that lasts longest. Without an end it lasts longer than any other.
            if (!last || (last->ends > 0 && (row.ends <= 0 || row.ends > last->ends)))
                last = &row;
        }
    const auto tell = [&](const char* kind_name, SquadId squad) -> Event& {
        Event event;
        event.kind = kind_name;
        event.time = now;
        event.squad = squad;
        events_.push_back(std::move(event));
        return events_.back();
    };
    for (const auto& [squad, row] : jammed_now)
        if (jams_told_.insert(squad).second)
        {
            Event& event = tell("comms.jammed", squad);
            event.source = row->by;
            event.set("seconds", row->ends > 0 ? row->ends - now : 0.0);
        }
    for (auto at = jams_told_.begin(); at != jams_told_.end();)
    {
        if (jammed_now.count(*at) > 0)
        {
            ++at;
            continue;
        }
        // A squad whose carriers fell meanwhile has nothing that could work again.
        if (has_radio(*at))
            tell("comms.restored", *at);
        at = jams_told_.erase(at);
    }
}

void Taps::forget(Handle soldier)
{
    off_net_.erase(soldier);
    carriers_.erase(soldier);
    allowed_.erase(soldier);
    forced_.erase(soldier);
    by_tap_.erase(soldier);
    told_.erase(soldier);
    cuts_.erase(std::remove_if(cuts_.begin(), cuts_.end(),
                               [soldier](const Cut& row) { return row.carrier == soldier; }),
                cuts_.end());
}

bool Taps::silent(Handle soldier) const
{
    return by_tap_.count(soldier) > 0 || forced_.count(soldier) > 0 || off_net_.count(soldier) > 0;
}

void Taps::silence(Handle soldier, bool on)
{
    if (on)
        forced_.insert(soldier);
    else
        forced_.erase(soldier);
}

bool Taps::silenced(Handle soldier) const
{
    return forced_.count(soldier) > 0;
}

Taps::Cut Taps::cut_of(const TapKind& kind, const TapView& tap, double ends)
{
    // The radio of a dead man or an object cannot be cut, only the ones that still speak to it.
    const bool his_own = !kind.cuts_squad && kind.carrier == TapCarrier::alive;
    // What a squad does after it found a tap is its own choice. A jammer that runs is not.
    const bool jams = kind.cuts == RadioCut::running && !his_own;
    return {his_own ? tap.carrier : kNoHandle, tap.squad, ends, tap.player, jams};
}

std::vector<Taps::Cut> Taps::cuts(double now) const
{
    std::vector<Cut> out;
    std::copy_if(cuts_.begin(), cuts_.end(), std::back_inserter(out),
                 [now](const Cut& row) { return now < row.ends; });
    for (const Running& tap : running_)
        if (const TapKind* const row = kind(tap.view.kind); row && row->cuts == RadioCut::running)
            out.push_back(cut_of(*row, tap.view, 0));
    return out;
}

const std::vector<FallenRadio>& Taps::fallen() const
{
    return fallen_;
}

void Taps::allow(Handle player, std::string_view kind, bool allowed)
{
    if (allowed)
        allowed_[player].insert(std::string(kind));
    else if (const auto known = allowed_.find(player); known != allowed_.end())
        known->second.erase(std::string(kind));
}

std::string Taps::refusal(const TapRequest& request, const TapSight& sight) const
{
    if (!settings_.enabled)
        return "taps are off";
    const TapKind* const wanted = kind(request.kind);
    if (!wanted)
        return "there is no tap kind " + request.kind;
    if (!sight.player_alive)
        return "the player is not alive";
    if (request.squad == kNoSquad)
        return "no squad belongs to it";
    if (request.carrier != kNoHandle && !sight.carrier_there)
        return "the carrier is gone";
    if (wanted->who == TapWho::enemies && !sight.enemies)
        return "the squad is on the player's side";
    if (wanted->who == TapWho::allowed)
    {
        const auto known = allowed_.find(request.player);
        if (known == allowed_.end() || known->second.count(request.kind) == 0)
            return "the player is not allowed to";
    }
    if (request.carrier != kNoHandle && sight.distance > wanted->range)
        return "too far away";
    if (request.carrier != kNoHandle && sight.facing < wanted->facing)
        return "the player does not look at it";
    if (wanted->needs_radio && !has_radio(request.squad))
        return "the squad has no radio";
    if (sight.resistance >= 1)
        return "he is immune to it";
    return {};
}

double Taps::hold_seconds(const TapKind& kind, double resistance)
{
    if (shortened(kind) || !(resistance > 0) || resistance >= 1)
        return 0;
    return kind.resist_seconds * resistance / (1 - resistance);
}

bool Taps::shortened(const TapKind& kind)
{
    return kind.cuts == RadioCut::running && kind.seconds > 0;
}

std::string Taps::start(const TapRequest& request, const TapSight& sight, double now, Random& random)
{
    std::string why = refusal(request, sight);
    if (!why.empty())
        return why;
    const TapKind& wanted = *kind(request.kind);
    const double left = shortened(wanted) ? 1 - std::max(sight.resistance, 0.0) : 1;
    const double seconds = (request.seconds < 0 ? wanted.seconds : request.seconds) * left;
    // 1 tap per player and net: a new one takes the place of the old one.
    running_.erase(std::remove_if(running_.begin(), running_.end(),
                                  [&](const Running& tap) {
                                      return tap.view.player == request.player && tap.view.squad == request.squad;
                                  }),
                   running_.end());
    Running tap;
    tap.view = {request.kind, request.player, request.squad, request.carrier, now, seconds > 0 ? now + seconds : 0};
    if (random.chance(wanted.notice_chance))
        tap.notice_at = now + random.range(wanted.notice_after.low, wanted.notice_after.high);
    running_.push_back(tap);
    report("tap.started", tap.view, {}, now);
    return {};
}

bool Taps::stop(Handle player, SquadId squad, std::string_view reason, double now)
{
    bool any = false;
    for (std::size_t i = 0; i < running_.size();)
        if (running_[i].view.player == player && (squad == kNoSquad || running_[i].view.squad == squad))
        {
            report("tap.stopped", running_[i].view, reason, now);
            running_.erase(running_.begin() + static_cast<std::ptrdiff_t>(i));
            any = true;
        }
        else
            ++i;
    return any;
}

void Taps::step(const Running& tap, const TapSight& sight, double now)
{
    const TapView& view = tap.view;
    const TapKind* const row = kind(view.kind);
    std::string_view reason;
    if (!row || !settings_.enabled)
        reason = "the data no longer has it";
    else if (!sight.player_alive)
        reason = "the player died";
    else if (view.ends > 0 && now >= view.ends)
        reason = "time is up";
    // A dead or living man's radio needs no body to go on; a machine or an object that is gone sends nothing.
    else if (view.carrier != kNoHandle && row->carrier != TapCarrier::dead && !sight.carrier_there)
        reason = "the carrier is gone";
    else if (row->keep_range > 0 && view.carrier != kNoHandle && sight.distance > row->keep_range)
        reason = "too far away";
    else if (row->needs_radio && !has_radio(view.squad))
        reason = "the squad lost its last radio";
    if (!reason.empty())
    {
        stop(view.player, view.squad, reason, now);
        return;
    }
    if (tap.notice_at < 0 || now < tap.notice_at)
        return;
    report("tap.noticed", view, {}, now);
    for (Running& held : running_)
        if (held.view.player == view.player && held.view.squad == view.squad)
            held.notice_at = -1;
    if (row->cuts == RadioCut::noticed)
        cuts_.push_back(cut_of(*row, view, now + row->cut_seconds));
    if (row->notice_ends)
        stop(view.player, view.squad, "the squad noticed", now);
}

void Taps::merged(SquadId from, SquadId into)
{
    for (auto& [who, squad] : carriers_)
        if (squad == from)
            squad = into;
    for (FallenRadio& radio : fallen_)
        if (radio.squad == from)
            radio.squad = into;
    for (Cut& cut : cuts_)
        if (cut.squad == from)
            cut.squad = into;
    if (jams_told_.erase(from) > 0)
        jams_told_.insert(into);
    if (const auto call = calls_.find(from); call != calls_.end())
    {
        calls_.emplace(into, call->second);
        calls_.erase(call);
    }
    for (Running& tap : running_)
        if (tap.view.squad == from && !tapped_by(into, tap.view.player))
            tap.view.squad = into;
    // The player already listens to the net they joined.
    running_.erase(std::remove_if(running_.begin(), running_.end(),
                                  [from](const Running& tap) { return tap.view.squad == from; }),
                   running_.end());
}

void Taps::clear()
{
    running_.clear();
    carriers_.clear();
    fallen_.clear();
    allowed_.clear();
    events_.clear();
    cuts_.clear();
    jams_told_.clear();
    calls_.clear();
    off_net_.clear();
    forced_.clear();
    by_tap_.clear();
    told_.clear();
}

std::vector<Taps::Receiver> Taps::receivers(SquadId squad, std::string_view message) const
{
    std::vector<Receiver> out;
    if (squad == kNoSquad)
        return out;
    for (const Running& tap : running_)
        if (const TapKind* const row = tap.view.squad == squad ? kind(tap.view.kind) : nullptr;
            row && matches_any(message, row->hears) && !matches_any(message, row->not_hears))
            out.push_back({tap.view.player, row->share_team, row->copy_in_earshot});
    return out;
}

bool Taps::tapped(SquadId squad) const
{
    return std::any_of(running_.begin(), running_.end(),
                       [squad](const Running& tap) { return tap.view.squad == squad; });
}

bool Taps::tapped_by(SquadId squad, Handle player) const
{
    return std::any_of(running_.begin(), running_.end(), [squad, player](const Running& tap) {
        return tap.view.squad == squad && tap.view.player == player;
    });
}

std::vector<TapView> Taps::views() const
{
    std::vector<TapView> out;
    for (const Running& tap : running_)
        out.push_back(tap.view);
    return out;
}

std::vector<Event> Taps::take_events()
{
    std::vector<Event> out;
    out.swap(events_);
    return out;
}

void Taps::report(const char* kind_name, const TapView& tap, std::string_view reason, double now)
{
    Event event;
    event.kind = kind_name;
    event.time = now;
    event.source = tap.player;
    event.subject = tap.carrier;
    event.squad = tap.squad;
    event.set("kind", tap.kind);
    if (!reason.empty())
        event.set("reason", reason);
    events_.push_back(std::move(event));
}
} // namespace npci
