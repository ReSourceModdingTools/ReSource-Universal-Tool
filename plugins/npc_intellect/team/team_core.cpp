#include "team_core.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <utility>

namespace npci
{
namespace
{
using L = LinkUpSettings;
constexpr NumberKey<L> kLink[] = {
    {"radius", &L::radius, 0, kAnyNumber},
    {"answer_low_s", &L::answer_low, 0, kAnyNumber},
    {"answer_high_s", &L::answer_high, 0, kAnyNumber},
    {"answer_window_s", &L::answer_window, 0, kAnyNumber},
    {"call_interval_s", &L::call_interval, 0, kAnyNumber},
    {"wait_s", &L::wait, 0, kAnyNumber},
    {"meet_radius", &L::meet_radius, 0, kAnyNumber},
    {"order_priority", &L::order_priority, 0, kAnyNumber},
    {"voice_range", &L::voice_range, 0, kAnyNumber},
    {"too_few", &L::too_few, 0, kAnyNumber},
    {"broken_limit", &L::broken_limit, 0, 1},
    {"touch_range", &L::touch_range, 0, kAnyNumber},
    {"out_of_touch_s", &L::out_of_touch, 0, kAnyNumber},
};

using B = BackupSettings;
constexpr NumberKey<B> kBackup[] = {
    {"first_low_s", &B::first_low, 0, kAnyNumber},
    {"first_high_s", &B::first_high, 0, kAnyNumber},
    {"repeat_low_s", &B::repeat_low, 0, kAnyNumber},
    {"repeat_high_s", &B::repeat_high, 0, kAnyNumber},
    {"answer_window_s", &B::answer_window, 0, kAnyNumber},
    {"arrive_warning_s", &B::arrive_warning, 0, kAnyNumber},
    {"late_s", &B::late, 0, kAnyNumber},
    {"arrived_keep_s", &B::arrived_keep, 0, kAnyNumber},
    {"too_near", &B::too_near, 0, kAnyNumber},
    {"pinned_full_s", &B::pinned_full, 0.001, kAnyNumber},
    {"outnumbered_full", &B::outnumbered_full, 0.001, kAnyNumber},
    {"provider_radius", &B::provider_radius, 0, kAnyNumber},
    {"provider_strength", &B::provider_strength, 0, 1},
    {"provider_answer_s", &B::provider_answer, 0, kAnyNumber},
    {"arrive_radius", &B::arrive_radius, 0, kAnyNumber},
    {"order_priority", &B::order_priority, 0, kAnyNumber},
};

using T = BackupType;
constexpr NumberKey<T> kType[] = {
    {"cooldown_s", &T::cooldown, 0, kAnyNumber},
    {"bias", &T::bias, -kAnyNumber, kAnyNumber},
    {"join_below", &T::join_below, 0, kAnyNumber},
};

using E = BackupEntry;
constexpr NumberKey<E> kEntry[] = {
    {"count", &E::count, 0, kAnyNumber},     {"seconds", &E::seconds, 0, kAnyNumber},
    {"nearest", &E::nearest, 0, kAnyNumber}, {"farthest", &E::farthest, 0, kAnyNumber},
    {"sky", &E::sky, 0, kAnyNumber},         {"room", &E::room, 0, kAnyNumber},
    {"seen_most", &E::seen_most, 0, 1},      {"looks", &E::looks, 1, kAnyNumber},
};

using C = CallSettings;
constexpr NumberKey<C> kCall[] = {
    {"helper_radius", &C::helper_radius, 0, kAnyNumber}, {"retry_low_s", &C::retry_low, 0, kAnyNumber},
    {"retry_high_s", &C::retry_high, 0, kAnyNumber},     {"retry_chance", &C::retry_chance, 0, 1},
    {"retry_window_s", &C::retry_window, 0, kAnyNumber}, {"cut_pause_s", &C::cut_pause, 0, kAnyNumber},
    {"sent_memory_s", &C::sent_memory, 0, kAnyNumber},
};

constexpr NumberKey<CallPart> kPart[] = {
    {"low_s", &CallPart::low, 0, kAnyNumber},
    {"high_s", &CallPart::high, 0, kAnyNumber},
};

using A = AuthorityRow;
constexpr NumberKey<A> kAuthority[] = {
    {"odds", &A::odds, 0, 1},
    {"pause_low_s", &A::pause_low, 0, kAnyNumber},
    {"pause_high_s", &A::pause_high, 0, kAnyNumber},
};

using H = TurnedSettings;
constexpr NumberKey<H> kTurned[] = {
    {"notice_radius", &H::notice_radius, 0, kAnyNumber},
    {"shock_radius", &H::shock_radius, 0, kAnyNumber},
    {"shock_gain", &H::shock_gain, 0, kAnyNumber},
    {"remember_s", &H::remember, 0, kAnyNumber},
};

using D = DirectorSettings;
constexpr NumberKey<D> kDirector[] = {
    {"on", &D::on, 0, 1},
    {"damage_gain", &D::damage_gain, 0, kAnyNumber},
    {"shield_down_gain", &D::shield_down_gain, 0, kAnyNumber},
    {"low_health_gain", &D::low_health_gain, 0, kAnyNumber},
    {"fight_gain", &D::fight_gain, 0, kAnyNumber},
    {"down_gain", &D::down_gain, 0, kAnyNumber},
    {"calm_half_life_s", &D::calm_half_life, 0.001, kAnyNumber},
    {"fight_half_life_s", &D::fight_half_life, 0.001, kAnyNumber},
    {"peak_at", &D::peak_at, 0, kAnyNumber},
    {"peak_s", &D::peak, 0, kAnyNumber},
    {"lull_s", &D::lull, 0, kAnyNumber},
    {"lull_below", &D::lull_below, 0, kAnyNumber},
    {"lull_share", &D::lull_share, 0, 1},
    {"help_from", &D::help_from, 0, 1},
};

constexpr NumberKey<TeamGlueSettings> kGlue[] = {
    {"fighting_s", &TeamGlueSettings::fighting, 0, kAnyNumber},
    {"look_s", &TeamGlueSettings::look, 0, kAnyNumber},
};

constexpr const char* kLinkPurpose = "link_up";
// Before the kind of an event about the caller, as a fact.
constexpr const char* kEventFact = "event.";
// Who can grant a call.
constexpr std::string_view kBySquad = "squad", kByCommand = "command";
// What a squad's need is made of. need_of gives each a value from 0 to 1.
constexpr std::string_view kNeeds[] = {"losses",    "broken",    "pinned",    "outnumbered",
                                       "no_route", "no_leader", "few"};

void read_entries(const Json& object, std::vector<BackupEntry>& out, const std::string& owner, Problems& problems)
{
    const Json* const list = array_of(object, "entries", owner, problems);
    if (!list)
        return;
    for (const Json& row : list->GetArray())
    {
        BackupEntry entry;
        if (!text(row, "id", entry.id) || !text(row, "task", entry.task) || entry.id.empty() || entry.task.empty())
        {
            problems.push_back(owner + ": an entry has no id or no task");
            continue;
        }
        const std::string where = owner + " " + entry.id;
        read_numbers(row, entry, kEntry, where, problems, {"id", "task", "numbers"});
        if (entry.farthest < entry.nearest)
            problems.push_back(where + ": farthest is below nearest");
        if (const Json* const numbers = member(row, "numbers"))
            read_number_map(*numbers, entry.numbers, where + " numbers", problems);
        out.push_back(std::move(entry));
    }
}

void read_call(const Json& object, CallSettings& out, Problems& problems)
{
    const std::string where = "backup call";
    read_numbers(object, out, kCall, where, problems, {"fires", "boost", "haste", "parts", "cut_by"});
    if (!flag(object, "fires", out.fires))
        problems.push_back(where + ": fires is missing");
    text(object, "boost", out.boost);
    text(object, "haste", out.haste);
    if (out.retry_high < out.retry_low)
        problems.push_back(where + ": retry_high_s is below retry_low_s");
    if (const Json* const parts = array_of(object, "parts", where, problems))
        for (const Json& row : parts->GetArray())
        {
            CallPart part;
            if (!text(row, "id", part.id) || part.id.empty())
            {
                problems.push_back(where + ": a part has no id");
                continue;
            }
            read_numbers(row, part, kPart, where + " " + part.id, problems, {"id"});
            if (part.high < part.low)
                problems.push_back(where + " " + part.id + ": high_s is below low_s");
            out.parts.push_back(std::move(part));
        }
    if (const Json* const cuts = array_of(object, "cut_by", where, problems))
        for (const Json& row : cuts->GetArray())
        {
            CallCut cut;
            const Json* const when = member(row, "when");
            if (!text(row, "why", cut.why) || cut.why.empty() || !when)
            {
                problems.push_back(where + ": a row of cut_by has no why or no when");
                continue;
            }
            read_tests(*when, cut.when, where + " " + cut.why, problems);
            if (cut.when.empty())
                problems.push_back(where + " " + cut.why + ": it tests nothing, so every call would be cut");
            report_unknown_keys(row, {"why", "when"}, where + " " + cut.why, problems);
            out.cut_by.push_back(std::move(cut));
        }
}

void read_authority(const Json& object, BackupSettings& out, Problems& problems)
{
    const Json* const list = array_of(object, "authority", "backup", problems);
    if (!list)
        return;
    for (const Json& row : list->GetArray())
    {
        AuthorityRow made;
        if (!text(row, "id", made.id) || made.id.empty())
        {
            problems.push_back("backup: a row of authority has no id");
            continue;
        }
        const std::string where = "backup authority " + made.id;
        read_numbers(row, made, kAuthority, where, problems,
                     {"id", "caller", "when", "asks_as", "granted_by", "weights"});
        if (const Json* const tests = array_of(row, "caller", where, problems))
            read_tests(*tests, made.caller, where, problems);
        if (const Json* const tests = array_of(row, "when", where, problems))
            read_tests(*tests, made.when, where, problems);
        text(row, "asks_as", made.asks_as);
        for (const std::string& name : texts(row, "granted_by"))
            if (name == kBySquad)
                made.by_squads = true;
            else if (name == kByCommand)
                made.by_command = true;
            else
                problems.push_back(where + ": granted_by is squad or command, not " + name);
        if (!made.by_squads && !made.by_command)
            problems.push_back(where + ": nobody is there to grant it");
        if (const Json* const weights = object_of(row, "weights", where, problems))
            read_number_map(*weights, made.weights, where + " weights", problems);
        if (made.pause_high < made.pause_low)
            problems.push_back(where + ": pause_high_s is below pause_low_s");
        out.authority.push_back(std::move(made));
    }
}

void read_backup_types(const Json& object, BackupSettings& out, Problems& problems)
{
    const Json* const list = array_of(object, "types", "backup", problems);
    if (!list)
        return;
    for (const Json& entry : list->GetArray())
    {
        BackupType type;
        if (!text(entry, "id", type.id) || type.id.empty())
        {
            problems.push_back("backup: a type has no id");
            continue;
        }
        const std::string where = "backup " + type.id;
        read_numbers(entry, type, kType, where, problems, {"id", "asked_by", "squads", "weights", "entries"});
        read_entries(entry, type.entries, where, problems);
        if (!flag(entry, "squads", type.squads))
            problems.push_back(where + ": squads is missing");
        if (const Json* const asked = array_of(entry, "asked_by", where, problems))
            for (const Json& name : asked->GetArray())
                if (name.IsString())
                    type.asked_by.emplace_back(name.GetString(), name.GetStringLength());
                else
                    problems.push_back(where + ": asked_by holds something that is not a text");
        if (const Json* const weights = object_of(entry, "weights", where, problems))
            read_number_map(*weights, type.weights, where + " weights", problems);
        for (const auto& [name, weight] : type.weights)
            if (std::find(std::begin(kNeeds), std::end(kNeeds), name) == std::end(kNeeds))
                problems.push_back(where + ": " + name + " is no known need");
            else if (weight < 0)
                problems.push_back(where + ": the weight of " + name + " is below 0");
        if (out.type(type.id))
            problems.push_back(where + " is there twice");
        out.types.push_back(std::move(type));
    }
}

bool is_open(BackupState state)
{
    return state == BackupState::calling || state == BackupState::asked || state == BackupState::committed;
}

double span_of(double half_life, double seconds)
{
    return std::exp2(-seconds / half_life);
}
} // namespace

const char* backup_state_name(BackupState state)
{
    switch (state)
    {
    case BackupState::committed:
        return "committed";
    case BackupState::arrived:
        return "arrived";
    case BackupState::no_answer:
        return "no_answer";
    case BackupState::failed:
        return "failed";
    case BackupState::calling:
        return "calling";
    case BackupState::cut:
        return "cut";
    case BackupState::refused:
        return "refused";
    default:
        return "asked";
    }
}

const char* phase_name(Phase phase)
{
    switch (phase)
    {
    case Phase::peak:
        return "peak";
    case Phase::lull:
        return "lull";
    default:
        return "build_up";
    }
}

const BackupType* BackupSettings::type(std::string_view id) const
{
    for (const BackupType& known : types)
        if (known.id == id)
            return &known;
    return nullptr;
}

bool read_team_settings(std::string_view input, TeamSettings& out, Problems& problems)
{
    rapidjson::Document document;
    std::string error;
    if (!parse_json(input, document, error) || !document.IsObject())
    {
        problems.push_back("team: " + (error.empty() ? std::string("not an object") : error));
        return false;
    }
    const std::size_t before = problems.size();
    const Json& root = document;
    TeamSettings made;
    if (const Json* const object = object_of(root, "glue", "team", problems))
        read_numbers(*object, made.glue, kGlue, "glue", problems);
    if (const Json* const object = object_of(root, "link_up", "team", problems))
    {
        read_numbers(*object, made.link, kLink, "link_up", problems, {"verb"});
        if (!text(*object, "verb", made.link.verb) || made.link.verb.empty())
            problems.push_back("link_up: verb is missing");
        if (made.link.answer_high < made.link.answer_low)
            problems.push_back("link_up: answer_high_s is below answer_low_s");
    }
    if (const Json* const object = object_of(root, "backup", "team", problems))
    {
        read_numbers(*object, made.backup, kBackup, "backup", problems,
                     {"verb", "types", "call", "authority"});
        if (!text(*object, "verb", made.backup.verb) || made.backup.verb.empty())
            problems.push_back("backup: verb is missing");
        if (made.backup.first_high < made.backup.first_low || made.backup.repeat_high < made.backup.repeat_low)
            problems.push_back("backup: a high value is below its low value");
        if (const Json* const call = object_of(*object, "call", "backup", problems))
            read_call(*call, made.backup.call, problems);
        read_authority(*object, made.backup, problems);
        read_backup_types(*object, made.backup, problems);
    }
    if (const Json* const object = object_of(root, "turned", "team", problems))
        read_numbers(*object, made.turned, kTurned, "turned", problems);
    if (const Json* const object = object_of(root, "director", "team", problems))
    {
        read_numbers(*object, made.director, kDirector, "director", problems, {"pressure"});
        read_curve(*object, "pressure", false, made.director.pressure, "director", problems);
        for (const auto& [stress, share] : made.director.pressure.points)
            if (share < 0 || share > 1)
                problems.push_back("director: pressure has a share that is not 0 to 1");
    }
    report_unknown_keys(root, {"format", "glue", "link_up", "backup", "turned", "director"}, "team", problems);
    if (problems.size() != before)
        return false;
    out = std::move(made);
    return true;
}

TeamCore::TeamCore(Kernel& kernel) : kernel_(&kernel)
{
}

void TeamCore::configure(TeamSettings settings)
{
    set_ = std::move(settings);
}

const TeamSettings& TeamCore::settings() const
{
    return set_;
}

void TeamCore::clear()
{
    memos_.clear();
    requests_.clear();
    links_.clear();
    turned_.clear();
    cooldowns_.clear();
    sent_.clear();
    pace_.clear();
    now_ = 0;
}

void TeamCore::squads(SquadService* service)
{
    squads_ = service;
}

void TeamCore::world(TeamWorld* world)
{
    world_ = world;
}

void TeamCore::tick(const std::vector<PlayerPicture>& players, double now)
{
    now_ = now;
    run_director(players);
    if (!squads_)
        return;
    const std::vector<SquadId> ids = squads_->squads();
    for (auto entry = memos_.begin(); entry != memos_.end();)
        entry = std::find(ids.begin(), ids.end(), entry->first) == ids.end() ? memos_.erase(entry) : std::next(entry);
    notice_turned();
    sent_.erase(std::remove_if(sent_.begin(), sent_.end(),
                               [&](const auto& one) { return now_ - one.second > set_.backup.call.sent_memory; }),
                sent_.end());
    run_calls();
    run_backup();
    run_links();
    for (const SquadId id : ids)
    {
        SquadService::Condition facts;
        if (!squads_->condition(id, facts) || facts.strength <= 0)
            continue;
        SquadMemo& memo = memos_[id];
        retry(id, memo);
        call_for_help(id, memo, facts);
        look_for_link(id, memo, facts);
        part(id, memo);
        if (!world_ || set_.director.on <= 0)
            continue;
        // A squad that fights several players goes by the middle of what the director allows against each.
        double sum = 0, count = 0;
        for (const Handle player : world_->engaged(id))
        {
            sum += pressure_on(player);
            count += 1;
        }
        squads_->pressure(id, count > 0 ? sum / count : 1.0);
    }
}

void TeamCore::gone(Handle who)
{
    pace_.erase(who);
    turned_.erase(std::remove_if(turned_.begin(), turned_.end(), [&](const Turned& item) { return item.who == who; }),
                turned_.end());
    for (auto& [id, memo] : memos_)
        memo.apart.erase(who);
}

Handle TeamCore::speaker(SquadId squad) const
{
    const Handle leader = squads_->leader(squad);
    if (leader != kNoHandle)
        return leader;
    const std::vector<Handle> men = squads_->members(squad);
    return men.empty() ? kNoHandle : men.front();
}

// Backup.

BackupRequest* TeamCore::find(std::uint32_t id)
{
    for (BackupRequest& known : requests_)
        if (known.id == id)
            return &known;
    return nullptr;
}

const BackupRequest* TeamCore::request(std::uint32_t id) const
{
    for (const BackupRequest& known : requests_)
        if (known.id == id)
            return &known;
    return nullptr;
}

bool TeamCore::where_is(SquadId squad, Vec3& out, std::string& error) const
{
    SquadService::Condition facts;
    if (squads_ && squads_->condition(squad, facts))
    {
        out = facts.centre;
        return true;
    }
    error = "unknown squad";
    return false;
}

std::vector<BackupRequest> TeamCore::requests() const
{
    return requests_;
}

void TeamCore::send(std::string kind, const BackupRequest& request, Handle source, std::string_view reason)
{
    Event event;
    event.kind = std::move(kind);
    event.time = now_;
    event.source = source;
    event.subject = request.caller;
    event.squad = request.squad;
    event.at(request.where);
    event.set("request", static_cast<double>(request.id)).set("type", std::string_view(request.type));
    // The same number under the name the call goes by.
    event.set("id", static_cast<double>(request.id));
    if (request.due > 0)
        event.set("eta", std::max(0.0, request.due - now_));
    if (!reason.empty())
        event.set("reason", reason);
    kernel_->publish(std::move(event));
}

double TeamCore::need_of(SquadId squad, std::string_view type) const
{
    const BackupType* const row = set_.backup.type(type);
    SquadService::Condition facts;
    if (!row || !squads_ || !squads_->condition(squad, facts))
        return 0;
    const auto part = [&](std::string_view name) {
        if (name == "losses")
            return 1 - facts.living_share;
        if (name == "broken")
            return facts.broken_share;
        if (name == "pinned")
            return facts.pinned_seconds / set_.backup.pinned_full;
        if (name == "outnumbered")
            return facts.threat / set_.backup.outnumbered_full;
        if (name == "no_route")
            return facts.safe_route ? 0.0 : 1.0;
        if (name == "no_leader")
            return facts.can_be_led ? 0.0 : 1.0;
        return facts.strength <= set_.link.too_few ? 1.0 : 0.0; // "few"
    };
    double sum = 0;
    for (const auto& [name, weight] : row->weights)
        sum += weight * clamp01(part(name));
    return clamp01(sum);
}

double TeamCore::next_call(SquadId squad) const
{
    const auto found = memos_.find(squad);
    return found == memos_.end() ? -1 : found->second.next_call;
}

void TeamCore::set_next_call(SquadId squad, double when)
{
    memos_[squad].next_call = when;
}

double TeamCore::cooldown_until(int team, std::string_view type) const
{
    const auto found = cooldowns_.find({team, std::string(type)});
    return found == cooldowns_.end() ? -1 : found->second;
}

void TeamCore::set_cooldown(int team, std::string_view type, double until)
{
    cooldowns_[{team, std::string(type)}] = until;
}

std::uint32_t TeamCore::ask(SquadId squad, Handle caller, std::string_view type, const Vec3& where,
                            std::string& error)
{
    if (!squads_)
    {
        error = "the squad module is off";
        return 0;
    }
    const BackupType* const row = set_.backup.type(type);
    if (!row)
    {
        error = "team.json has no backup type of that name";
        return 0;
    }
    const std::vector<Handle> men = squads_->members(squad);
    if (men.empty())
    {
        error = "unknown squad";
        return 0;
    }
    if (caller != kNoHandle && std::find(men.begin(), men.end(), caller) == men.end())
    {
        error = "the caller is not in that squad";
        return 0;
    }
    if (open_request(squad) != 0)
    {
        error = "the squad already waits for help";
        return 0;
    }
    if (cooldown_until(squads_->team_of(squad), type) > now_)
    {
        error = "that side got this type of help a short time ago";
        return 0;
    }
    const Caller chosen = choose(squad, *row, caller, false, {});
    if (!chosen.row)
    {
        error = "no row of authority in team.json lets him ask now, or his call would be cut at once";
        return 0;
    }
    return start(squad, chosen, *row, where, false);
}

Facts TeamCore::call_facts(SquadId squad, Handle who, const BackupRequest* call) const
{
    Facts out;
    MemberView view;
    const bool ours = squads_ && squads_->squad_of(who) == squad && squads_->member(who, view);
    out["alive"] = ours ? 1 : 0;
    if (ours)
    {
        out["leader"] = view.leader ? 1 : 0;
        out["rank"] = view.traits.rank;
        out["can_lead"] = view.traits.can_lead ? 1 : 0;
        out["may_attack"] = view.effect.may_attack ? 1 : 0;
        out["suppression"] = view.suppression;
    }
    if (call)
        for (const std::string& kind : call->happened)
            out[kEventFact + kind] = 1;
    if (world_)
    {
        out["radio"] = world_->radio_works(squad) ? 1 : 0;
        world_->caller_facts(who, out);
    }
    return out;
}

Facts TeamCore::squad_facts(SquadId squad, std::string_view type) const
{
    Facts out;
    SquadService::Condition facts;
    if (!squads_ || !squads_->condition(squad, facts))
        return out;
    out["need"] = need_of(squad, type);
    const int team = squads_->team_of(squad);
    out["sent"] = static_cast<double>(
        std::count_if(sent_.begin(), sent_.end(), [team](const auto& one) { return one.first == team; }));
    out["enemy_known"] = facts.enemy_distance >= 0 ? 1 : 0;
    if (facts.enemy_distance >= 0)
        out["enemy_distance"] = facts.enemy_distance;
    out["threat"] = facts.threat;
    out["living_share"] = facts.living_share;
    out["strength"] = facts.strength;
    out["in_combat"] = facts.in_combat ? 1 : 0;
    out["pinned_s"] = facts.pinned_seconds;
    out["command_gap"] = squads_->command_gap(squad) ? 1 : 0;
    return out;
}

const CallCut* TeamCore::cut_of(const Facts& facts) const
{
    for (const CallCut& row : set_.backup.call.cut_by)
        if (passes(row.when, facts))
            return &row;
    return nullptr;
}

const AuthorityRow* TeamCore::authority(std::string_view id) const
{
    for (const AuthorityRow& row : set_.backup.authority)
        if (row.id == id)
            return &row;
    return nullptr;
}

TeamCore::Caller TeamCore::choose(SquadId squad, const BackupType& type, Handle only, bool own_wish,
                                  const std::set<Handle>& last) const
{
    const Facts about = squad_facts(squad, type.id);
    // First whoever has not tried yet, by any row, then the others.
    for (const bool again : {false, true})
        for (const AuthorityRow& row : set_.backup.authority)
        {
            if (!passes(row.when, about))
                continue;
            Caller best;
            double best_seniority = 0, best_rank = 0;
            for (const Handle who : squads_->members(squad))
            {
                MemberView view;
                if ((only != kNoHandle && who != only) || (last.count(who) != 0) != again ||
                    !squads_->member(who, view))
                    continue;
                const std::string& wish = row.asks_as.empty() ? view.traits.backup_requests : row.asks_as;
                if (own_wish && std::find(type.asked_by.begin(), type.asked_by.end(), wish) == type.asked_by.end())
                    continue;
                const Facts facts = call_facts(squad, who);
                // Whoever could not finish a call does not begin 1.
                if (!passes(row.caller, facts) || cut_of(facts))
                    continue;
                const double seniority = fact(facts, "seniority"), rank = view.traits.rank;
                if (best.row &&
                    (seniority != best_seniority ? seniority < best_seniority : rank <= best_rank))
                    continue;
                best = {who, &row};
                best_seniority = seniority;
                best_rank = rank;
            }
            if (best.row)
                return best;
        }
    return {};
}

std::uint32_t TeamCore::start(SquadId squad, const Caller& caller, const BackupType& type, const Vec3& where,
                              bool wanted)
{
    BackupRequest made;
    made.id = ++last_request_;
    made.squad = squad;
    made.team = squads_->team_of(squad);
    made.caller = caller.who;
    made.type = type.id;
    made.where = where;
    made.asked = now_;
    made.ends = now_;
    made.authority = caller.row->id;
    made.wanted = wanted;
    made.state = BackupState::calling;
    Random& chance = kernel_->stream("team.call", squad);
    for (const CallPart& part : set_.backup.call.parts)
        made.ends += chance.range(part.low, part.high);
    memos_[squad].retry_at = -1;
    requests_.push_back(made);
    if (made.ends <= now_)
    {
        end_call(requests_.back());
        return made.id;
    }
    if (world_ && !set_.backup.call.fires)
        world_->hold_fire(made.caller, made.ends);
    Event event;
    event.kind = "backup.call_started";
    event.time = now_;
    event.source = made.caller;
    event.squad = squad;
    event.at(where);
    event.set("id", static_cast<double>(made.id)).set("seconds", made.ends - now_);
    event.set("type", std::string_view(made.type)).set("fires", set_.backup.call.fires ? 1.0 : 0.0);
    kernel_->publish(std::move(event));
    return made.id;
}

// The caller said what there is to say. Now it is up to those who grant it.
void TeamCore::end_call(BackupRequest& request)
{
    const bool spoken = request.ends > request.asked;
    const AuthorityRow* const row = authority(request.authority);
    double odds = row ? row->odds : 0;
    if (row)
    {
        Facts facts = squad_facts(request.squad, request.type);
        for (const auto& [name, value] : call_facts(request.squad, request.caller, &request))
            facts.emplace(name, value);
        for (const auto& [name, weight] : row->weights)
            odds += weight * fact(facts, name);
        odds *= helped(request, set_.backup.call.boost, false);
    }
    Random& chance = kernel_->stream("team.call", request.squad);
    if (!chance.chance(clamp01(odds)))
    {
        request.state = BackupState::refused;
        request.closed = now_;
        memos_[request.squad].next_call = now_ + (row ? chance.range(row->pause_low, row->pause_high) : 0);
        squads_->backup_state(request.squad, -1, 0);
        send("backup.refused", request, request.caller);
        return;
    }
    request.state = BackupState::asked;
    request.asked = now_;
    // The wait for an answer was a part of the call.
    request.answer_at = now_ + (spoken ? 0 : set_.backup.provider_answer);
    send("backup.request", request, request.caller);
}

double TeamCore::helped(const BackupRequest& request, std::string_view name, bool least) const
{
    Vec3 from;
    if (name.empty() || !world_)
        return 1;
    double best = world_->ability(request.caller, name, 1);
    if (!world_->position(request.caller, from))
        return best;
    for (const Handle who : squads_->members(request.squad))
    {
        Vec3 at;
        if (who == request.caller || !world_->position(who, at) ||
            distance(from, at) > set_.backup.call.helper_radius)
            continue;
        const double given = world_->ability(who, name, 1);
        best = least ? std::min(best, given) : std::max(best, given);
    }
    return best;
}

bool TeamCore::cut_call(std::uint32_t request, std::string_view why)
{
    BackupRequest* const item = find(request);
    if (!item || item->state != BackupState::calling || !squads_)
        return false;
    const CallSettings& call = set_.backup.call;
    item->state = BackupState::cut;
    item->closed = now_;
    if (world_ && !call.fires)
        world_->hold_fire(item->caller, now_);
    SquadMemo& memo = memos_[item->squad];
    memo.next_call = std::max(memo.next_call, now_ + call.cut_pause);
    memo.tried.insert(item->caller);
    Random& chance = kernel_->stream("team.call", item->squad);
    memo.retry_at = chance.chance(call.retry_chance) ? now_ + chance.range(call.retry_low, call.retry_high) : -1;
    memo.retry_until = now_ + call.retry_window;
    memo.retry_type = item->type;
    memo.retry_where = item->where;
    memo.retry_wanted = item->wanted;
    Event event;
    event.kind = "backup.call_cut";
    event.time = now_;
    event.source = item->caller;
    event.squad = item->squad;
    event.at(item->where);
    event.set("id", static_cast<double>(item->id)).set("why", why).set("type", std::string_view(item->type));
    kernel_->publish(std::move(event));
    return true;
}

void TeamCore::heard(const Event& event)
{
    // Who listens in on a call may deny it.
    if (event.kind == "comms.call_denied")
    {
        const double id = event.number("id");
        if (id >= 1 && id <= static_cast<double>(last_request_))
            cut_call(static_cast<std::uint32_t>(id), "denied");
        return;
    }
    for (BackupRequest& item : requests_)
        if (item.state == BackupState::calling && item.caller != kNoHandle &&
            (event.source == item.caller || event.subject == item.caller))
            item.happened.insert(event.kind);
}

void TeamCore::run_calls()
{
    std::vector<std::uint32_t> open;
    for (const BackupRequest& item : requests_)
        if (item.state == BackupState::calling)
            open.push_back(item.id);
    for (const std::uint32_t id : open)
    {
        BackupRequest* const item = find(id);
        const Facts facts = call_facts(item->squad, item->caller, item);
        if (const CallCut* const cut = cut_of(facts))
            cut_call(id, cut->why);
        else if (now_ < item->ends)
            continue;
        else if (fact(facts, "alive") <= 0) // no row says so, but nobody is left to hear the answer
            cut_call(id, "caller_gone");
        else
            end_call(*item);
    }
}

void TeamCore::retry(SquadId squad, SquadMemo& memo)
{
    if (memo.retry_at < 0 || now_ < memo.retry_at)
        return;
    const BackupType* const type = set_.backup.type(memo.retry_type);
    if (!type || now_ > memo.retry_until || open_request(squad) != 0 ||
        cooldown_until(squads_->team_of(squad), memo.retry_type) > now_ ||
        (memo.retry_wanted && need_of(squad, type->id) * squads_->tuning(squad, "backup_scale", 1) <
                                  squads_->tuning(squad, "backup_threshold", 1)))
    {
        memo.retry_at = -1;
        return;
    }
    // Nobody can now, such as with a dead radio: it is looked at again until the window is over.
    const Caller chosen = choose(squad, *type, kNoHandle, false, memo.tried);
    if (chosen.row)
        start(squad, chosen, *type, memo.retry_where, memo.retry_wanted);
}

std::uint32_t TeamCore::request_backup(SquadId squad, Handle caller, std::string_view type, const Vec3& where)
{
    std::string error;
    return ask(squad, caller, type, where, error);
}

bool TeamCore::commit_backup(std::uint32_t request, Handle provider, double eta)
{
    BackupRequest* const found = find(request);
    if (!found || found->state != BackupState::asked || !squads_ || !std::isfinite(eta) || eta < 0)
        return false;
    found->state = BackupState::committed;
    found->provider = provider;
    found->due = now_ + eta;
    if (provider == kNoHandle)
        found->before = squads_->squads();
    // Only help that comes counts for the pauses.
    if (const BackupType* const type = set_.backup.type(found->type))
        set_cooldown(found->team, type->id, now_ + type->cooldown);
    SquadMemo& memo = memos_[found->squad];
    memo.next_call = now_ + kernel_->stream("team.backup", found->squad)
                                .range(set_.backup.repeat_low, set_.backup.repeat_high);
    memo.tried.clear();
    sent_.emplace_back(found->team, now_);
    Event granted;
    granted.kind = "backup.granted";
    granted.time = now_;
    granted.subject = found->caller;
    granted.squad = found->squad;
    granted.at(found->has_entry ? found->entry : found->where);
    granted.set("id", static_cast<double>(found->id)).set("seconds", eta);
    granted.set("type", std::string_view(found->type));
    if (found->count > 0)
        granted.set("count", static_cast<double>(found->count));
    if (!found->entry_by.empty())
        granted.set("entry", std::string_view(found->entry_by));
    kernel_->publish(std::move(granted));
    squads_->backup_state(found->squad, 1, eta);
    send("backup.committed", *found, provider);
    return true;
}

void TeamCore::backup_arrived(std::uint32_t request)
{
    BackupRequest* const found = find(request);
    if (!found || found->state != BackupState::committed || !squads_)
        return;
    found->state = BackupState::arrived;
    found->closed = now_;
    memos_[found->squad].arrived = now_;
    if (found->provider_squad != kNoSquad)
    {
        squads_->end_orders(found->provider_squad);
        // A squad that is down to a few takes them in, so they are a part of its plan at once.
        const BackupType* const type = set_.backup.type(found->type);
        SquadService::Condition own;
        if (type && squads_->condition(found->squad, own) && own.strength > 0 &&
            own.living_share < type->join_below)
            squads_->merge(found->squad, found->provider_squad);
    }
    squads_->backup_state(found->squad, 2, 0);
    send("backup.arrived", *found, found->provider);
}

void TeamCore::backup_failed(std::uint32_t request, std::string_view reason)
{
    BackupRequest* const found = find(request);
    if (cut_call(request, reason))
    {
        memos_[found->squad].retry_at = -1;
        return;
    }
    if (!found || !squads_ || (found->state != BackupState::asked && found->state != BackupState::committed))
        return;
    found->state = BackupState::failed;
    found->closed = now_;
    squads_->backup_state(found->squad, -1, 0);
    send("backup.commitment_failed", *found, found->provider, reason);
}

std::uint32_t TeamCore::open_request(SquadId squad) const
{
    for (const BackupRequest& known : requests_)
        if (known.squad == squad && is_open(known.state))
            return known.id;
    return 0;
}

void TeamCore::run_backup()
{
    const std::vector<SquadId> ids = squads_->squads();
    std::vector<std::uint32_t> known;
    for (const BackupRequest& item : requests_)
        known.push_back(item.id);
    // By number: an answer may change the list.
    for (const std::uint32_t id : known)
    {
        BackupRequest* const item = find(id);
        if (!item)
            continue;
        const bool lives = std::find(ids.begin(), ids.end(), item->squad) != ids.end();
        if (item->state == BackupState::asked)
        {
            if (lives && now_ >= item->answer_at)
                find_provider(*item);
            if (item->state == BackupState::asked && now_ - item->asked >= set_.backup.answer_window)
            {
                item->state = BackupState::no_answer;
                item->closed = now_;
                if (const AuthorityRow* const row = authority(item->authority))
                    memos_[item->squad].next_call =
                        now_ + kernel_->stream("team.call", item->squad).range(row->pause_low, row->pause_high);
                squads_->backup_state(item->squad, -1, 0);
                send("backup.no_answer", *item, item->caller);
            }
        }
        if (item->state != BackupState::committed)
            continue;
        if (now_ >= item->due && item->provider == kNoHandle && item->provider_squad == kNoSquad)
            meet_newcomers(*item, ids);
        const bool squad_gone =
            item->provider_squad != kNoSquad && std::find(ids.begin(), ids.end(), item->provider_squad) == ids.end();
        if (squad_gone)
        {
            backup_failed(id, "provider_lost");
            continue;
        }
        Vec3 help;
        bool have_help = false;
        if (item->provider_squad != kNoSquad)
        {
            SquadService::Condition facts;
            have_help = squads_->condition(item->provider_squad, facts);
            help = facts.centre;
        }
        else if (world_ && item->provider != kNoHandle)
            have_help = world_->position(item->provider, help);
        Vec3 goal = item->where;
        SquadService::Condition own;
        if (lives && squads_->condition(item->squad, own) && own.strength > 0)
            goal = own.centre;
        const double range = set_.backup.arrive_radius;
        if (have_help && (distance(help, goal) <= range || distance(help, item->where) <= range))
        {
            backup_arrived(id);
            continue;
        }
        if (!item->announced && now_ >= item->due - set_.backup.arrive_warning)
        {
            item->announced = true;
            send("backup.arriving", *item, item->provider);
        }
        if (now_ > item->due + set_.backup.late)
            backup_failed(id, "late");
    }
    // Closed requests are kept for a while, so the squad remembers what came of them.
    for (auto item = requests_.begin(); item != requests_.end();)
    {
        if (is_open(item->state) || now_ - item->closed < set_.backup.arrived_keep)
        {
            ++item;
            continue;
        }
        const SquadId squad = item->squad;
        item = requests_.erase(item);
        const bool another = std::any_of(requests_.begin(), requests_.end(),
                                         [&](const BackupRequest& other) { return other.squad == squad; });
        if (!another)
            squads_->backup_state(squad, 0, 0);
    }
}

bool TeamCore::send_squad(BackupRequest& request, SquadId squad, double seconds)
{
    Order order;
    order.squad = squad;
    order.issuer = speaker(squad);
    order.verb = set_.backup.verb;
    order.position = request.where;
    order.has_position = true;
    order.priority = static_cast<int>(set_.backup.order_priority);
    order.expires = now_ + seconds + set_.backup.late;
    if (squads_->give_order(order) == 0)
        return false;
    request.provider_squad = squad;
    return true;
}

// A script that only said when has not said who. The squad of that side that was not there before is the promised one,
// and it comes in away from the fight, so it is told where to go.
void TeamCore::meet_newcomers(BackupRequest& request, const std::vector<SquadId>& squads)
{
    const Vec3& landing = request.has_entry ? request.entry : request.where;
    SquadId best = kNoSquad;
    double nearest = 0;
    for (const SquadId id : squads)
    {
        SquadService::Condition facts;
        if (squads_->team_of(id) != request.team ||
            std::find(request.before.begin(), request.before.end(), id) != request.before.end() ||
            !squads_->condition(id, facts) || facts.strength <= 0)
            continue;
        const double away = static_cast<double>(distance(facts.centre, landing));
        const bool taken = std::any_of(requests_.begin(), requests_.end(), [&](const BackupRequest& other) {
            return other.state == BackupState::committed && other.provider_squad == id;
        });
        if (!taken && (best == kNoSquad || away < nearest))
        {
            best = id;
            nearest = away;
        }
    }
    double seconds = 0;
    if (best == kNoSquad || !world_ || !world_->travel(best, request.where, seconds) ||
        !send_squad(request, best, seconds))
        return;
    request.provider = speaker(best);
    request.due = std::max(request.due, now_ + seconds);
}

void TeamCore::find_provider(BackupRequest& request)
{
    const BackupType* const type = set_.backup.type(request.type);
    const AuthorityRow* const row = authority(request.authority);
    if (!type || !row || !world_)
        return;
    SquadId best = kNoSquad;
    double best_seconds = 0;
    if (type->squads && row->by_squads)
        for (const SquadId id : squads_->squads())
        {
            SquadService::Condition facts;
            if (id == request.squad || squads_->team_of(id) != request.team || !squads_->condition(id, facts) ||
                facts.strength <= 0 || facts.in_combat || facts.broken_share > 0 ||
                facts.living_share < set_.backup.provider_strength || link_of(id) || open_request(id) != 0 ||
                !world_->radio_works(id))
                continue;
            const bool busy = std::any_of(requests_.begin(), requests_.end(), [&](const BackupRequest& other) {
                return other.state == BackupState::committed && other.provider_squad == id;
            });
            if (busy || (set_.backup.provider_radius > 0 &&
                         distance(facts.centre, request.where) > set_.backup.provider_radius))
                continue;
            double seconds = 0;
            if (world_->travel(id, request.where, seconds) && (best == kNoSquad || seconds < best_seconds))
            {
                best = id;
                best_seconds = seconds;
            }
        }
    // During a lull the player gets a rest, so nobody new joins.
    if (best != kNoSquad && set_.director.on > 0)
        for (const Handle player : world_->engaged(request.squad))
            if (pressure_on(player) < set_.director.help_from)
                best = kNoSquad;
    if (best != kNoSquad)
    {
        // Only a squad that took the order has something to promise.
        if (send_squad(request, best, best_seconds))
        {
            request.count = static_cast<int>(squads_->members(best).size());
            commit_backup(request.id, speaker(best), best_seconds);
            return;
        }
    }
    if (request.tried || !row->by_command)
        return;
    request.tried = true;
    const double haste = helped(request, set_.backup.call.haste, true);
    // Whoever looks for the reason why help came another way, or not at all, finds it.
    const auto refused = [&](const BackupEntry& way, std::string_view why) {
        Event event;
        event.kind = "backup.entry_refused";
        event.time = now_;
        event.subject = request.caller;
        event.squad = request.squad;
        event.at(request.where);
        event.set("id", static_cast<double>(request.id));
        event.set("type", std::string_view(request.type)).set("entry", std::string_view(way.id)).set("why", why);
        kernel_->publish(std::move(event));
    };
    for (const BackupEntry& way : type->entries)
    {
        const Landing answer = world_->landing(request.squad, request.where, way, request.entry);
        if (answer == Landing::none)
        {
            refused(way, "no_place");
            continue;
        }
        request.has_entry = answer == Landing::found;
        Facts numbers = way.numbers;
        numbers["count"] = way.count;
        if (way.seconds > 0)
            numbers["seconds"] = way.seconds * haste;
        // Its numbers are meant from the place found. Without 1 it is looked for from the caller, as far away as the way
        // in asks.
        if (!request.has_entry && numbers.count("nearest") != 0 && numbers.count("farthest") != 0)
        {
            numbers["nearest"] = way.nearest;
            numbers["farthest"] = way.farthest;
        }
        Handle provider = kNoHandle;
        double eta = 0;
        // The task says no when it does not fit there, then the next way is tried.
        const Vec3& place = request.has_entry ? request.entry : request.where;
        if (!world_->call_task(way.task, request.squad, request.caller, place, numbers, provider, eta))
        {
            refused(way, "not_possible");
            continue;
        }
        request.entry_by = way.id;
        request.count = static_cast<int>(way.count);
        commit_backup(request.id, provider, eta);
        return;
    }
    request.has_entry = false;
}

void TeamCore::call_for_help(SquadId squad, SquadMemo& memo, const SquadService::Condition& facts)
{
    if (!facts.in_combat)
    {
        memo.combat_since = -1;
        return;
    }
    if (memo.combat_since < 0)
    {
        memo.combat_since = facts.combat_since;
        const double first = facts.combat_since +
                             kernel_->stream("team.backup", squad).range(set_.backup.first_low, set_.backup.first_high);
        memo.next_call = std::max(memo.next_call, first);
    }
    if (now_ < memo.next_call || open_request(squad) != 0 || memo.retry_at >= 0 ||
        (memo.arrived >= 0 && now_ - memo.arrived < set_.backup.arrived_keep) ||
        (facts.enemy_distance >= 0 && facts.enemy_distance < set_.backup.too_near))
        return;
    const double least = squads_->tuning(squad, "backup_threshold", 1);
    const double scale = squads_->tuning(squad, "backup_scale", 1);
    const BackupType* best = nullptr;
    Caller caller;
    double best_need = 0;
    for (const BackupType& type : set_.backup.types)
    {
        if (cooldown_until(squads_->team_of(squad), type.id) > now_)
            continue;
        const double need = need_of(squad, type.id);
        if (need <= 0 || need * scale < least)
            continue;
        if (best && need + type.bias <= best_need)
            continue;
        if (const Caller chosen = choose(squad, type, kNoHandle, true, {}); chosen.row)
        {
            best = &type;
            caller = chosen;
            best_need = need + type.bias;
        }
    }
    if (best)
        start(squad, caller, *best, facts.centre, true);
}

// Link-ups.

const LinkUp* TeamCore::link_of(SquadId squad) const
{
    for (const LinkUp& known : links_)
        if (known.squad == squad || known.with == squad)
            return &known;
    return nullptr;
}

bool TeamCore::fits(SquadId squad, SquadId with) const
{
    SquadService::Condition own, other;
    if (!squads_->condition(squad, own) || !squads_->condition(with, other))
        return false;
    // Without a radio only those in earshot can agree on anything.
    if (world_ && distance(own.centre, other.centre) > set_.link.voice_range &&
        (!world_->radio_works(squad) || !world_->radio_works(with)))
        return false;
    return with != squad && squads_->team_of(with) == squads_->team_of(squad) && other.strength > 0 &&
           other.broken_share <= set_.link.broken_limit &&
           (set_.link.radius <= 0 || distance(own.centre, other.centre) <= set_.link.radius);
}

bool TeamCore::link_up(SquadId squad, SquadId with, std::string& error)
{
    SquadService::Condition own;
    if (!squads_ || !squads_->condition(squad, own) || own.strength <= 0)
    {
        error = "unknown squad";
        return false;
    }
    if (link_of(squad) || (with != kNoSquad && link_of(with)))
    {
        error = "1 of the squads is already linking up";
        return false;
    }
    if (with != kNoSquad && !fits(squad, with))
    {
        error = "the other squad is unknown, of another side, too far away or broken";
        return false;
    }
    if (with == kNoSquad)
    {
        double nearest = 0;
        for (const SquadId id : squads_->squads())
        {
            SquadService::Condition other;
            if (link_of(id) || !fits(squad, id) || !squads_->condition(id, other))
                continue;
            const double away = distance(own.centre, other.centre);
            if (with == kNoSquad || away < nearest)
            {
                with = id;
                nearest = away;
            }
        }
    }
    memos_[squad].next_link = now_ + set_.link.call_interval;
    if (with == kNoSquad)
    {
        error = "no other squad is near";
        return false;
    }
    LinkUp made;
    made.squad = squad;
    made.with = with;
    made.called = now_;
    made.answer_at = now_ + kernel_->stream("team.link", squad).range(set_.link.answer_low, set_.link.answer_high);
    links_.push_back(made);
    Event event;
    event.kind = "regroup.link_up_call";
    event.time = now_;
    event.source = speaker(squad);
    event.subject = speaker(with);
    event.squad = squad;
    event.at(own.centre);
    event.set("with", static_cast<double>(with));
    kernel_->publish(std::move(event));
    return true;
}

void TeamCore::cancel_link(SquadId squad, std::string_view reason)
{
    for (std::size_t i = 0; i < links_.size(); ++i)
    {
        const LinkUp link = links_[i];
        if (link.squad != squad && link.with != squad)
            continue;
        links_.erase(links_.begin() + static_cast<std::ptrdiff_t>(i));
        if (squads_ && link.holder != kNoHandle)
            squads_->release(link.holder, link.point.resource);
        if (squads_ && link.state == LinkState::going)
            for (const SquadId id : {link.squad, link.with})
                squads_->end_orders(id);
        Event event;
        event.kind = "regroup.failed";
        event.time = now_;
        event.source = squads_ ? speaker(link.squad) : kNoHandle;
        event.squad = link.squad;
        event.set("with", static_cast<double>(link.with)).set("reason", reason);
        kernel_->publish(std::move(event));
        return;
    }
}

void TeamCore::look_for_link(SquadId squad, SquadMemo& memo, const SquadService::Condition& facts)
{
    // A post that was manned by few from the start is not a squad that lost men.
    if (now_ < memo.next_link || link_of(squad) || (facts.living_share >= 1 && !facts.in_combat))
        return;
    const bool weak = facts.living_share < squads_->tuning(squad, "merge_below_share", 0) ||
                      facts.strength <= set_.link.too_few || !facts.can_be_led;
    std::string error;
    if (weak)
        link_up(squad, kNoSquad, error);
}

void TeamCore::run_links()
{
    const std::vector<LinkUp> known = links_;
    for (const LinkUp& seen : known)
    {
        const auto found = std::find_if(links_.begin(), links_.end(),
                                        [&](const LinkUp& link) { return link.squad == seen.squad; });
        if (found == links_.end())
            continue;
        LinkUp& link = *found;
        SquadService::Condition a, b;
        if (!squads_->condition(link.squad, a) || !squads_->condition(link.with, b) || a.strength <= 0 ||
            b.strength <= 0)
        {
            cancel_link(link.squad, "squad_gone");
            continue;
        }
        if (link.state == LinkState::called)
        {
            if (now_ >= link.answer_at && fits(link.squad, link.with) && world_ &&
                world_->meeting_point(link.squad, link.with, link.point))
                meet(link);
            else if (now_ >= link.called + std::max(set_.link.answer_window, link.answer_at - link.called))
                cancel_link(link.squad, "no_answer");
            continue;
        }
        if (distance(a.centre, b.centre) > set_.link.meet_radius)
        {
            if (now_ >= link.until)
                cancel_link(link.squad, "late");
            continue;
        }
        const LinkUp met = link;
        links_.erase(found);
        if (met.holder != kNoHandle)
            squads_->release(met.holder, met.point.resource);
        // The one with somebody who can lead takes the other in, else the stronger one.
        const bool swap = a.can_be_led != b.can_be_led ? a.can_be_led : a.strength > b.strength;
        const SquadId into = swap ? met.squad : met.with, from = swap ? met.with : met.squad;
        if (squads_->merge(into, from) != JoinAnswer::joined)
            continue;
        // They are where they were sent, so the squad plans for itself again.
        squads_->end_orders(into);
        Event event;
        event.kind = "regroup.merged";
        event.time = now_;
        event.source = speaker(into);
        event.squad = into;
        event.at(met.point.position);
        event.set("from", static_cast<double>(from));
        kernel_->publish(std::move(event));
    }
}

void TeamCore::meet(LinkUp& link)
{
    link.until = now_ + link.point.seconds + set_.link.wait;
    const Handle caller = speaker(link.squad), other = speaker(link.with);
    if (!link.point.resource.empty())
    {
        Reservation wanted;
        wanted.resource = link.point.resource;
        wanted.holder = caller;
        wanted.purpose = kLinkPurpose;
        wanted.from = now_;
        wanted.until = link.until;
        wanted.priority = static_cast<int>(set_.link.order_priority);
        // Taken by somebody else: the next look finds another point.
        if (!squads_->reserve(wanted, nullptr))
            return;
        link.holder = caller;
    }
    link.state = LinkState::going;
    Event event;
    event.kind = "regroup.link_up_answer";
    event.time = now_;
    event.source = other;
    event.subject = caller;
    event.squad = link.with;
    event.at(link.point.position);
    event.set("with", static_cast<double>(link.squad));
    kernel_->publish(std::move(event));
    for (const SquadId id : {link.squad, link.with})
    {
        Order order;
        order.squad = id;
        order.issuer = id == link.squad ? caller : other;
        order.verb = set_.link.verb;
        order.plan = kLinkPurpose;
        order.position = link.point.position;
        order.has_position = true;
        order.priority = static_cast<int>(set_.link.order_priority);
        order.expires = link.until;
        squads_->give_order(order);
    }
}

// Men who are far from everybody else for a long time are on their own.
void TeamCore::part(SquadId squad, SquadMemo& memo)
{
    if (!world_ || set_.link.touch_range <= 0)
        return;
    std::vector<std::pair<Handle, Vec3>> men;
    for (const Handle who : squads_->members(squad))
    {
        Vec3 where;
        if (world_->position(who, where))
            men.emplace_back(who, where);
    }
    if (men.size() < 2)
    {
        memo.apart.clear();
        return;
    }
    // Who can reach whom, over others in between.
    std::vector<int> cluster(men.size(), -1);
    std::vector<std::size_t> sizes;
    for (std::size_t i = 0; i < men.size(); ++i)
    {
        if (cluster[i] >= 0)
            continue;
        const int number = static_cast<int>(sizes.size());
        std::vector<std::size_t> open{i};
        cluster[i] = number;
        std::size_t size = 0;
        while (!open.empty())
        {
            const std::size_t at = open.back();
            open.pop_back();
            ++size;
            for (std::size_t k = 0; k < men.size(); ++k)
                if (cluster[k] < 0 && distance(men[at].second, men[k].second) <= set_.link.touch_range)
                {
                    cluster[k] = number;
                    open.push_back(k);
                }
        }
        sizes.push_back(size);
    }
    const Handle leader = squads_->leader(squad);
    int home = static_cast<int>(std::max_element(sizes.begin(), sizes.end()) - sizes.begin());
    for (std::size_t i = 0; i < men.size(); ++i)
        if (men[i].first == leader)
            home = cluster[i];
    std::map<Handle, double> apart;
    for (std::size_t i = 0; i < men.size(); ++i)
        if (cluster[i] != home)
        {
            const auto before = memo.apart.find(men[i].first);
            apart[men[i].first] = before == memo.apart.end() ? now_ : before->second;
        }
    memo.apart = std::move(apart);
    if (link_of(squad))
        return;
    for (int number = 0; number < static_cast<int>(sizes.size()); ++number)
    {
        std::vector<Handle> leaving;
        bool long_enough = number != home;
        for (std::size_t i = 0; i < men.size(); ++i)
            if (cluster[i] == number && number != home)
            {
                leaving.push_back(men[i].first);
                long_enough = long_enough && now_ - memo.apart[men[i].first] >= set_.link.out_of_touch;
            }
        if (!long_enough || leaving.empty())
            continue;
        const SquadId made = squads_->split(squad, leaving);
        if (made != kNoSquad)
            for (const Handle who : leaving)
                memo.apart.erase(who);
        return; // the rest at the next look
    }
}

// Machines that were turned.

void TeamCore::changed_side(Handle soldier, int old_team, int new_team)
{
    if (!squads_ || old_team == new_team)
        return;
    const SquadId squad = squads_->squad_of(soldier);
    if (squad == kNoSquad || squads_->team_of(squad) == new_team)
        return;
    squads_->turned(soldier);
    turned_.push_back({soldier, squad, now_, world_ ? world_->threat_class(soldier) : std::string()});
}

void TeamCore::notice_turned()
{
    for (std::size_t i = 0; i < turned_.size();)
    {
        const Turned item = turned_[i];
        Vec3 where;
        Handle witness = kNoHandle;
        const bool there = world_ && world_->position(item.who, where);
        if (there)
            for (const Handle who : squads_->members(item.squad))
            {
                Vec3 from;
                if (world_->sees(who, item.who) ||
                    (world_->position(who, from) && distance(from, where) <= set_.turned.notice_radius))
                {
                    witness = who;
                    break;
                }
            }
        if (witness != kNoHandle)
        {
            Event event;
            event.kind = "warning.machine_turned";
            event.time = now_;
            event.source = witness;
            event.subject = item.who;
            event.squad = item.squad;
            event.at(where);
            if (!item.threat_class.empty())
                event.set("threat_class", std::string_view(item.threat_class));
            kernel_->publish(std::move(event));
            squads_->machine_shock(item.squad, set_.turned.shock_gain, where, set_.turned.shock_radius);
        }
        if (witness != kNoHandle || !there || now_ - item.at > set_.turned.remember)
            turned_.erase(turned_.begin() + static_cast<std::ptrdiff_t>(i));
        else
            ++i;
    }
}

// The director.

void TeamCore::enter(PlayerPace& pace, Phase phase)
{
    if (pace.phase == phase)
        return;
    pace.phase = phase;
    pace.phase_since = now_;
    Event event;
    event.kind = "team.phase";
    event.time = now_;
    event.subject = pace.who;
    event.set("phase", std::string_view(phase_name(phase))).set("stress", pace.stress);
    kernel_->publish(std::move(event));
}

void TeamCore::run_director(const std::vector<PlayerPicture>& players)
{
    const DirectorSettings& set = set_.director;
    for (const PlayerPicture& seen : players)
    {
        PlayerPace& pace = pace_[seen.who];
        const bool first = pace.at < 0;
        const double seconds = first ? 0 : std::max(0.0, now_ - pace.at);
        if (first)
        {
            pace.who = seen.who;
            pace.phase_since = now_;
        }
        else
        {
            // Exact for any length of a step: a steady gain against a decay by halves.
            const double half_life = seen.fighting ? set.fight_half_life : set.calm_half_life;
            const double gain =
                seen.fighting && seen.alive ? set.fight_gain + set.low_health_gain * clamp01(1 - seen.health) : 0;
            const double level = gain * half_life / std::log(2.0);
            pace.stress = level + (pace.stress - level) * span_of(half_life, seconds);
            pace.stress += set.damage_gain * (std::max(0.0, pace.health - seen.health) +
                                              std::max(0.0, pace.shield - seen.shield));
            if (pace.shield > 0 && seen.shield <= 0)
                pace.stress += set.shield_down_gain;
            if (pace.alive && !seen.alive)
                pace.stress += set.down_gain;
        }
        pace.at = now_;
        pace.health = seen.health;
        pace.shield = seen.shield;
        pace.alive = seen.alive;
        if (set.on <= 0)
            continue;
        const double lasted = now_ - pace.phase_since;
        if (pace.phase == Phase::build_up && pace.stress >= set.peak_at)
            enter(pace, Phase::peak);
        else if (pace.phase == Phase::peak && lasted >= set.peak)
            enter(pace, Phase::lull);
        else if (pace.phase == Phase::lull && lasted >= set.lull && pace.stress <= set.lull_below)
            enter(pace, Phase::build_up);
    }
    for (auto entry = pace_.begin(); entry != pace_.end();)
        entry = std::any_of(players.begin(), players.end(),
                            [&](const PlayerPicture& seen) { return seen.who == entry->first; })
                    ? std::next(entry)
                    : pace_.erase(entry);
}

double TeamCore::pressure_on(Handle player) const
{
    const auto found = pace_.find(player);
    if (found == pace_.end())
        return 1;
    if (found->second.forced >= 0)
        return found->second.forced;
    if (set_.director.on <= 0)
        return 1;
    return found->second.phase == Phase::lull ? set_.director.lull_share
                                              : clamp01(set_.director.pressure.at(found->second.stress));
}

const PlayerPace* TeamCore::pace_of(Handle player) const
{
    const auto found = pace_.find(player);
    return found == pace_.end() ? nullptr : &found->second;
}

bool TeamCore::set_stress(Handle player, double stress, std::string& error)
{
    const auto found = pace_.find(player);
    if (found == pace_.end() || !std::isfinite(stress) || stress < 0)
    {
        error = found == pace_.end() ? "not a player the director knows" : "stress is 0 or more";
        return false;
    }
    found->second.stress = stress;
    return true;
}

bool TeamCore::set_phase(Handle player, std::string_view phase, std::string& error)
{
    const auto found = pace_.find(player);
    if (found == pace_.end())
    {
        error = "not a player the director knows";
        return false;
    }
    for (const Phase known : {Phase::build_up, Phase::peak, Phase::lull})
        if (phase == phase_name(known))
        {
            enter(found->second, known);
            return true;
        }
    error = "phase is build_up, peak or lull";
    return false;
}

bool TeamCore::set_pressure(Handle player, double share, std::string& error)
{
    const auto found = pace_.find(player);
    if (found == pace_.end() || !(share <= 1))
    {
        error = found == pace_.end() ? "not a player the director knows" : "pressure is 0 to 1, below 0 for automatic";
        return false;
    }
    found->second.forced = share < 0 ? -1 : share;
    return true;
}
} // namespace npci
