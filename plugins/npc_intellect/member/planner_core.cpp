#include "planner_core.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

#include "../actuation/number_fields.hpp"

namespace npci
{
const char* reflex_name(Reflex reflex)
{
    switch (reflex)
    {
    case Reflex::danger:
        return "danger";
    case Reflex::melee:
        return "melee";
    case Reflex::fire:
        return "fire";
    case Reflex::open:
        return "open";
    default:
        return "none";
    }
}

const char* state_name(MemberState state)
{
    switch (state)
    {
    case MemberState::in_cover:
        return "in_cover";
    case MemberState::moving:
        return "moving";
    case MemberState::reflex:
        return "reflex";
    default:
        return "at_post";
    }
}

const char* precedence_name(Precedence by)
{
    switch (by)
    {
    case Precedence::invariant:
        return "invariant";
    case Precedence::reflex:
        return "reflex";
    case Precedence::order:
        return "order";
    default:
        return "initiative";
    }
}

namespace
{
bool read_ready(const rapidjson::Document& document, std::vector<ReadyClass>& out, Problems& problems)
{
    const auto list = document.FindMember("ready");
    if (list == document.MemberEnd() || !list->value.IsArray())
    {
        problems.push_back("member: \"ready\" is not a list");
        return false;
    }
    bool good = true;
    for (const auto& item : list->value.GetArray())
    {
        ReadyClass row;
        if (!item.IsObject() || !item.HasMember("event") || !item["event"].IsString())
        {
            problems.push_back("member.ready: a row has no text named event");
            return false;
        }
        row.event = item["event"].GetString();
        const std::string where = "member.ready." + row.event;
        good = read_numbers(item,
                            {{"within", &row.within},
                             {"face", &row.face, NumberRule::share},
                             {"chance", &row.chance, NumberRule::share}},
                            {"event", "on", "at_threat", "nearest", "about"}, where, problems) &&
               good;
        for (const auto& [key, field] : {std::pair("at_threat", &ReadyClass::at_threat),
                                         std::pair("nearest", &ReadyClass::nearest)})
        {
            const auto at = item.FindMember(key);
            if (at == item.MemberEnd() || !at->value.IsBool())
            {
                problems.push_back(where + ": \"" + key + "\" is not true or false");
                good = false;
            }
            else
                row.*field = at->value.GetBool();
        }
        const auto on = item.FindMember("on");
        if (on == item.MemberEnd() || !on->value.IsArray())
        {
            problems.push_back(where + ": \"on\" is not a list of events");
            good = false;
        }
        else
            for (const auto& kind : on->value.GetArray())
                if (kind.IsString())
                    row.on.emplace_back(kind.GetString());
        out.push_back(std::move(row));
    }
    return good;
}

// What is called out, by the name of what it is about.
bool read_says(const rapidjson::Document& document, const char* name, Callouts& out, Problems& problems)
{
    const auto table = document.FindMember(name);
    if (table == document.MemberEnd() || !table->value.IsObject())
    {
        problems.push_back(std::string("member: \"") + name + "\" is not a table");
        return false;
    }
    for (auto row = table->value.MemberBegin(); row != table->value.MemberEnd(); ++row)
        if (row->value.IsString())
            out[row->name.GetString()] = row->value.GetString();
    return true;
}
} // namespace

bool read_planner_settings(std::string_view text_in, PlannerSettings& out, Problems& problems)
{
    rapidjson::Document document;
    if (!open_settings(text_in, "npc-intellect-member-v1", document, problems))
        return false;
    PlannerSettings read;
    bool good = read_numbers(document,
                             {{"open_dwell_s", &read.open_dwell_s, NumberRule::above_zero},
                              {"exposure_budget_s", &read.exposure_budget_s},
                              {"overrun_margin", &read.overrun_margin, NumberRule::above_zero},
                              {"no_route_wait_s", &read.no_route_wait_s, NumberRule::above_zero},
                              {"failed_memory_s", &read.failed_memory_s, NumberRule::above_zero},
                              {"reaction_min_s", &read.reaction_min_s, NumberRule::above_zero},
                              {"reaction_max_s", &read.reaction_max_s, NumberRule::above_zero},
                              {"reaction_stress", &read.reaction_stress},
                              {"ready_share", &read.ready_share, NumberRule::above_zero},
                              {"order_min_s", &read.order_min_s, NumberRule::above_zero},
                              {"order_max_s", &read.order_max_s, NumberRule::above_zero},
                              {"burst_window_s", &read.burst_window_s, NumberRule::above_zero},
                              {"hit_pressure", &read.hit_pressure},
                              {"near_miss_pressure", &read.near_miss_pressure},
                              {"pressure_half_life_s", &read.pressure_half_life_s, NumberRule::above_zero},
                              {"compromised_pressure", &read.compromised_pressure, NumberRule::above_zero},
                              {"pinned_pressure", &read.pinned_pressure, NumberRule::above_zero},
                              {"w_protection", &read.w_protection},
                              {"w_range", &read.w_range},
                              {"w_goal", &read.w_goal},
                              {"w_height", &read.w_height},
                              {"w_travel", &read.w_travel},
                              {"w_exposure", &read.w_exposure},
                              {"w_pre_aimed", &read.w_pre_aimed},
                              {"pre_aim_angle", &read.pre_aim_angle, NumberRule::above_zero},
                              {"pre_aim_wait_min_s", &read.pre_aim_wait_min_s, NumberRule::above_zero},
                              {"pre_aim_wait_max_s", &read.pre_aim_wait_max_s, NumberRule::above_zero},
                              {"least_protection", &read.least_protection, NumberRule::share},
                              {"goal_scale", &read.goal_scale, NumberRule::above_zero},
                              {"height_scale", &read.height_scale, NumberRule::above_zero},
                              {"switch_margin", &read.switch_margin, NumberRule::above_zero},
                              {"least_stay_s", &read.least_stay_s},
                              {"rescore_s", &read.rescore_s, NumberRule::above_zero},
                              {"ready_every_s", &read.ready_every_s, NumberRule::above_zero},
                              {"ready_age_s", &read.ready_age_s},
                              {"melee_distance", &read.melee_distance},
                              {"break_away_chance", &read.break_away_chance, NumberRule::share},
                              {"melee_fight_s", &read.melee_fight_s},
                              {"arrive_radius", &read.arrive_radius, NumberRule::above_zero},
                              {"goal_radius", &read.goal_radius, NumberRule::above_zero},
                              {"think_spread", &read.think_spread, NumberRule::share},
                              {"open_react_share", &read.open_react_share, NumberRule::share},
                              {"relocate_spread", &read.relocate_spread, NumberRule::share},
                              {"repeat_event_s", &read.repeat_event_s},
                              {"dodge_lands_s", &read.moves.dodge_lands_s},
                              {"exploit_least", &read.moves.exploit_least, NumberRule::share},
                              {"flank_angle", &read.moves.flank_angle}},
                             {"format", "about", "game", "ready", "danger_says", "burst_says", "move_says",
                              "comments", "dodges", "strides", "dazed", "wounds", "leg_face", "cower", "surrender",
                              "rides", "exploits", "acts", "cover_flinches", "flinches", "disarms"},
                             "member", problems);
    good = read_ready(document, read.ready, problems) && good;
    good = read_moves(document, read.moves, problems) && good;
    good = read_says(document, "danger_says", read.danger_says, problems) && good;
    good = read_says(document, "burst_says", read.burst_says, problems) && good;
    good = read_says(document, "move_says", read.move_says, problems) && good;
    if (good && (read.reaction_min_s > read.reaction_max_s || read.order_min_s > read.order_max_s))
    {
        problems.push_back("member: a shortest reaction is above its longest");
        good = false;
    }
    if (good && read.pre_aim_wait_min_s > read.pre_aim_wait_max_s)
    {
        problems.push_back("member: pre_aim_wait_min_s is above pre_aim_wait_max_s");
        good = false;
    }
    if (good)
        out = std::move(read);
    return good;
}

namespace
{
constexpr double kDegrees = 57.29577951308232; // of 1 radian

// Degrees between 2 directions. Without a direction there is no angle: the widest.
double angle_between(const Vec3& a, const Vec3& b)
{
    const double size = static_cast<double>(length(a)) * static_cast<double>(length(b));
    return size > 0 ? std::acos(std::clamp(static_cast<double>(dot(a, b)) / size, -1.0, 1.0)) * kDegrees : 180;
}

// How much of an aim that is already there covers the place he would shoot from, 0 to 1.
double aimed_at(const SpotChoice& spot, const std::vector<PreAim>& aims, double angle)
{
    double most = 0;
    const Vec3 place = spot.has_fire_from ? spot.fire_from : spot.position;
    for (const PreAim& aim : aims)
        most = std::max(most, 1 - angle_between(place - aim.from, aim.at - aim.from) / angle);
    return most;
}

// By choice he never runs through a friend's fire, nor longer in the open than he dares, nor at all while somebody
// is watching the way or the fire that shall cover him is not there. Empty when nothing speaks against the way.
std::string_view way_refused(const SpotChoice& spot, bool to_limit, const MemberFacts& facts,
                             const PlannerSettings& settings)
{
    if (spot.crosses_lane || spot.exposed_s > settings.exposure_budget_s * facts.exposure_scale)
        return "no_route";
    if (spot.exposed_s > 0 && (facts.threat_watching || !facts.cover_fire) && !(to_limit && spot.has_limit))
        return facts.cover_fire ? "no_route" : "no_cover_fire";
    return {};
}
} // namespace

bool comes_at(const Vec3& from, const Vec3& velocity, const Vec3& to, double speed, double angle)
{
    const Vec3 flat{velocity.x, velocity.y, 0};
    return static_cast<double>(length(flat)) >= speed &&
           angle_between(flat, Vec3{to.x - from.x, to.y - from.y, 0}) <= angle;
}

FirePlan plan_fire(const FireFacts& facts)
{
    FirePlan out;
    // Goes before an enemy he sees: the trap does more to him than the bullets. Only up close he defends himself.
    if (facts.has_trap && facts.now < facts.trap_until && !facts.close)
    {
        out.at_place = true;
        out.place = facts.trap;
        out.until = facts.trap_until;
        out.drop_token = facts.has_token;
        return out;
    }
    if (facts.suppressing)
    {
        // Into the place he cannot see into, spread over what 1 man can keep busy. Somebody he sees he shoots at.
        out.at_place = !facts.visible && (facts.has_aim || facts.believed);
        out.place = facts.has_aim ? facts.aim : facts.centre;
        out.radius = facts.area;
        out.until = facts.suppress_until;
        out.drop_token = facts.has_token;
        return out;
    }
    if (!facts.in_squad)
        return out;
    // A friend in the way takes the turn from him: somebody who can shoot gets it.
    const bool asks = facts.target && facts.visible && !facts.close && !facts.lane_blocked;
    // Given back after every burst, so the others get their turn.
    out.drop_token = facts.has_token && (!asks || facts.burst_over);
    out.want_token = asks && !out.drop_token;
    return out;
}

MemberPlanner::MemberPlanner(Handle npc, std::uint64_t seed) : npc_(npc), random_(seed)
{
}

double MemberPlanner::reaction(const PlannerSettings& settings, bool ready)
{
    const double base = random_.range(settings.reaction_min_s, settings.reaction_max_s);
    return base * (1 + settings.reaction_stress * std::min(1.0, pressure_)) * (ready ? settings.ready_share : 1.0);
}

bool MemberPlanner::has_ready_plan(double now, const PlannerSettings& settings, std::string_view event) const
{
    const auto at = ready_.find(event);
    return at != ready_.end() && at->second.at >= 0 && at->second.spot.id != 0 &&
           at->second.spot.id != current_.id && now - at->second.at <= settings.ready_age_s;
}

void MemberPlanner::set_ready(const SpotChoice& spot, double now, std::string_view event)
{
    ready_.insert_or_assign(std::string(event), ReadyPlan{spot, now});
}

bool MemberPlanner::call_ready(const ReadyClass& of, double now, const PlannerSettings& settings, Answerer by)
{
    if (by == Answerer::others || !has_ready_plan(now, settings, of.event) ||
        (by == Answerer::himself && !random_.chance(of.chance)))
        return false;
    called_ = of.event;
    named_ = by == Answerer::named;
    called_at_ = now + reaction(settings, true);
    return true;
}

bool MemberPlanner::use_ready(std::string_view event, std::string kind, Precedence by, const MemberFacts& facts,
                              PlannerWorld& world, const PlannerSettings& settings, MemberAction& out)
{
    if (!has_ready_plan(facts.now, settings, event))
        return false;
    const auto at = ready_.find(event);
    SpotChoice spot = at->second.spot;
    ready_.erase(at);
    // Somebody may have taken the spot since, or an opponent sees into it now.
    if (!world.check(npc_, spot) || spot.taken || spot.in_danger || spot.crosses_lane ||
        spot.protection < settings.least_protection || stands_at(spot, facts, settings))
        return false;
    if (by == Precedence::initiative && !way_refused(spot, false, facts, settings).empty())
        return false;
    forced_ = false;
    start(spot, std::move(kind), by, true, facts, settings, out);
    return true;
}

void MemberPlanner::set_pressure(double value)
{
    pressure_ = spot_pressure_ = std::max(0.0, value);
}

bool MemberPlanner::go_to_leg(std::size_t index)
{
    if (index >= current_.steps.size() || index >= leg_seconds_.size())
        return false;
    intention_.current = index;
    under_way_ = again_ = true;
    return true;
}

bool MemberPlanner::set_reflex(Reflex reflex)
{
    if (reflex == Reflex::danger || reflex == Reflex::melee)
        return false;
    reflex_ = Reflex::none;
    forced_ = reflex != Reflex::none;
    return true;
}

void MemberPlanner::drop_plan()
{
    under_way_ = again_ = forced_ = halted_ = way_lost_ = false;
    current_ = SpotChoice();
    leg_seconds_.clear();
    intention_ = MemberIntention();
    reflex_ = Reflex::none;
    clear_ready();
    at_.open = at_.waiting = at_.quiet = -1;
}

void MemberPlanner::tell(std::string kind, const MemberFacts& facts, const PlannerSettings& settings,
                         MemberAction& out, const Vec3* where, std::string reason, Handle subject,
                         std::string grenade)
{
    const auto before = told_.find(kind);
    if (before != told_.end() && facts.now - before->second < settings.repeat_event_s)
        return;
    told_[kind] = facts.now;
    MemberNews news;
    news.kind = std::move(kind);
    news.reason = std::move(reason);
    news.position = where ? *where : facts.position;
    news.subject = subject;
    news.grenade = std::move(grenade);
    out.news.push_back(std::move(news));
}

const std::string* MemberPlanner::callout(const Callouts& says, std::initializer_list<std::string_view> names)
{
    for (const std::string_view name : names)
        if (const auto row = says.find(name); !name.empty() && row != says.end())
            return row->second.empty() ? nullptr : &row->second;
    const auto rest = says.find("");
    return rest == says.end() || rest->second.empty() ? nullptr : &rest->second;
}

bool MemberPlanner::stands_at(const SpotChoice& spot, const MemberFacts& facts, const PlannerSettings& settings) const
{
    return !under_way_ && distance(spot.position, facts.position) <= settings.arrive_radius;
}

double MemberPlanner::score(const SpotChoice& spot, const Wish& wish, const MemberFacts& facts,
                            const PlannerSettings& settings) const
{
    if (wish.nearest)
        // Time in the open is what kills him, so protection only has to be good enough.
        return spot.protection - spot.travel_s - spot.exposed_s;
    // Height only counts here, for the place. The way is judged by time and exposure alone.
    const double height = (spot.position.z - wish.around.z) / settings.height_scale;
    double points = settings.w_protection * spot.protection + settings.w_range * spot.range_fit +
                    settings.w_height * std::clamp(height, -1.0, 1.0) - settings.w_travel * spot.travel_s -
                    settings.w_exposure * spot.exposed_s;
    if (!facts.shows_himself)
        points -= settings.w_pre_aimed * aimed_at(spot, facts.pre_aims, settings.pre_aim_angle);
    if (wish.goal)
        points += settings.w_goal * settings.goal_scale / (settings.goal_scale + distance(spot.position, *wish.goal));
    return points;
}

namespace
{
bool worth_a_stop(const SpotChoice& spot, const PlannerSettings& settings)
{
    return spot.has_limit && spot.exposed_s > 0 && spot.limit_distance > settings.arrive_radius &&
           distance_2d(spot.limit, spot.position) > settings.arrive_radius;
}
} // namespace

bool MemberPlanner::choose(const MemberFacts& facts, const Wish& wish, PlannerWorld& world,
                           const PlannerSettings& settings, SpotChoice& out, double* points,
                           std::vector<SpotChoice>* all, std::string* refused) const
{
    std::vector<SpotChoice> spots;
    world.spots(npc_, wish.around, spots);
    // A stop has to be worth it: neither where he is nor where he goes.
    for (SpotChoice& spot : spots)
        spot.has_limit = worth_a_stop(spot, settings);
    if (walks_only(facts.now))
        std::erase_if(spots, [](const SpotChoice& spot) { return !spot.rides.empty(); });
    const SpotChoice* best = nullptr;
    double most = 0;
    std::string_view why_not; // of the best spot he cannot have now
    double missed = 0;
    for (const SpotChoice& spot : spots)
    {
        if (spot.id == 0)
            continue;
        const bool here = spot.id == current_.id || stands_at(spot, facts, settings);
        if ((wish.avoid_current && here) || (wish.free_lane && spot.friend_in_lane))
            continue;
        // What the place was weighed at is worth nothing against what he sees there: it does not hide him.
        if (!facts.in_cover && stands_at(spot, facts, settings))
            continue;
        if (wish.same_floor && wish.goal && !same_floor(spot.position, *wish.goal, facts.body_height))
            continue;
        if (wish.nearer && distance(spot.position, *wish.nearer) + settings.arrive_radius >
                               distance(facts.position, *wish.nearer))
            continue;
        if (wish.side_of && turn_between(heading(facts.position - *wish.side_of),
                                         heading(spot.position - *wish.side_of)) < settings.moves.flank_angle)
            continue;
        // Open ground is only for somebody who has to run and finds no cover, and only while it moves him.
        if (spot.open ? !wish.nearest || distance(spot.position, facts.position) <= settings.arrive_radius
                      : spot.protection < settings.least_protection)
            continue;
        std::string_view refusal;
        const auto failed = failed_.find(spot.id);
        if (spot.taken || spot.in_danger || (failed != failed_.end() && facts.now < failed->second))
            refusal = "no_route";
        // On an order he goes as far as nobody can hit him.
        else if (!here && !wish.any_exposure)
            refusal = way_refused(spot, wish.to_limit, facts, settings);
        double worth = score(spot, wish, facts, settings);
        if (!refusal.empty())
        {
            if (!here && !spot.open && (why_not.empty() || worth > missed))
            {
                why_not = refusal;
                missed = worth;
            }
            continue;
        }
        if (spot.crosses_lane || spot.friend_in_lane)
            worth -= settings.w_exposure * settings.exposure_budget_s;
        const bool more_cover = best && best->open && !spot.open;
        if (best && spot.open && !best->open)
            continue;
        if (!best || more_cover || worth > most)
        {
            best = &spot;
            most = worth;
        }
    }
    const bool found = best != nullptr;
    if (found)
    {
        out = *best;
        if (points)
            *points = most;
    }
    if (refused)
        *refused = !found || missed > most ? why_not : std::string_view();
    if (all)
        *all = std::move(spots);
    return found;
}

void MemberPlanner::start(const SpotChoice& spot, std::string kind, Precedence by, bool urgent,
                          const MemberFacts& facts, const PlannerSettings& settings, MemberAction& out)
{
    if (facts.in_cover && !under_way_)
    {
        intention_.fallback = facts.position;
        intention_.has_fallback = true;
    }
    current_ = spot;
    if (current_.steps.empty())
        current_.steps.push_back(current_.position);
    by_choice_ = !urgent;
    lay_limit();
    under_way_ = true;
    spot_pressure_ = 0;
    at_.waiting = at_.quiet = -1;
    intention_.goal_kind = std::move(kind);
    intention_.by = by;
    intention_.goal = spot.position;
    intention_.steps = current_.steps;
    intention_.current = 0;
    split_time(facts);
    move_.trapped = move_.cowers = false;
    move_.strode.clear();
    move_.cut_until = -1;
    bursts_ = 0;
    patience_ = 0;
    out.reserve = spot.id;
    out.reserve_at = spot.position;
    out.reserve_s = spot.travel_s;
    out.stop = false;
    if (spot.taken || (by > Precedence::reflex && facts.in_cover && !facts.can_go))
        ++faults_.reserved_use;
    next_leg(facts, settings, urgent, out);
    MemberNews news;
    news.kind = "member.intention";
    news.reason = intention_.goal_kind;
    news.position = intention_.goal;
    out.news.push_back(std::move(news));
    if (const std::string* const says = callout(settings.move_says, {intention_.goal_kind}))
        tell(*says, facts, settings, out, &intention_.goal, std::string(), facts.target);
}

void MemberPlanner::lay_limit()
{
    intention_.has_limit = by_choice_ && current_.has_limit;
    if (!intention_.has_limit)
        return;
    intention_.limit_step = std::min(current_.limit_leg, current_.steps.size() - 1);
    // Nobody stops on a line: he waits where it begins.
    for (RideStep& ride : current_.rides)
    {
        if (ride.step == intention_.limit_step)
            current_.limit = ride.on;
        if (ride.step >= intention_.limit_step)
            ++ride.step;
    }
    current_.steps.insert(current_.steps.begin() + static_cast<std::ptrdiff_t>(intention_.limit_step),
                          current_.limit);
}

bool MemberPlanner::wait_at_limit(const MemberFacts& facts, const PlannerSettings& settings, MemberAction& out)
{
    if (facts.can_go && facts.cover_fire && !facts.threat_watching)
    {
        ++intention_.current;
        at_.waiting = -1;
        next_leg(facts, settings, false, out);
        return true;
    }
    if (!halted_)
    {
        halted_ = out.stop = true;
        if (!facts.in_cover)
            out.hold("waits for cover fire in the open");
        at_.waiting = facts.now;
        intention_.status = "waiting for cover fire";
    }
    out.want_token = !facts.can_go;
    if (facts.now - at_.waiting < settings.no_route_wait_s)
        return true;
    halted_ = false;
    at_.waiting = -1;
    out.want_token = false;
    return false;
}

// The time of the whole way, split by the length of each leg.
void MemberPlanner::split_time(const MemberFacts& facts)
{
    leg_seconds_.clear();
    double total = 0;
    Vec3 from = facts.position;
    for (const Vec3& end : current_.steps)
    {
        leg_seconds_.push_back(distance(from, end));
        total += leg_seconds_.back();
        from = end;
    }
    for (double& seconds : leg_seconds_)
        seconds = total > 0 ? current_.travel_s * seconds / total : current_.travel_s;
}

void MemberPlanner::next_leg(const MemberFacts& facts, const PlannerSettings& settings, bool urgent,
                             MemberAction& out)
{
    again_ = halted_ = way_lost_ = false;
    move_.ride_asked = -1;
    move_.rode = false;
    out.go = ride_here() == nullptr;
    out.point = current_.steps[intention_.current];
    out.urgent = urgent;
    out.face = face_of(facts, settings);
    at_.leg = facts.now;
    intention_.started = facts.now;
    intention_.expected = leg_seconds_[intention_.current];
    intention_.status = "moving";
}

void MemberPlanner::finish(bool success, std::string reason, MemberAction& out)
{
    if (!has_order_)
        return;
    has_order_ = false;
    out.order_done = true;
    out.order_success = success;
    out.order_by = order_.by;
    out.order_reason = std::move(reason);
    at_.waiting = -1;
}

void MemberPlanner::feel(const MemberFacts& facts, const PlannerSettings& settings, MemberAction& out)
{
    if (last_step_ > facts.now)
    {
        // A clock that went back is a new level.
        failed_.clear();
        told_.clear();
        at_ = MemberTimers();
        clear_ready();
        near_dangers_.clear();
        move_ = Moves();
        last_incoming_ = -1;
        last_step_ = facts.now;
    }
    const double passed = last_step_ >= 0 ? facts.now - last_step_ : 0;
    last_step_ = facts.now;
    const double fades = std::exp2(-passed / settings.pressure_half_life_s);
    const double more = facts.hits * settings.hit_pressure + facts.near_misses * settings.near_miss_pressure;
    pressure_ = pressure_ * fades + more;
    spot_pressure_ = spot_pressure_ * fades + more;
    if (!under_way_)
        bursts_ += facts.bursts;
    feel_bursts(facts, settings, out);
    if (facts.out_of_ammo && !move_.no_ammo)
        out.news.push_back({"member.out_of_ammo", {}, facts.position, facts.target, {}, {}, 0});
    move_.no_ammo = facts.out_of_ammo;
    // What the game's own part of him began to do or noticed.
    for (const std::string& kind : facts.began)
        tell(kind, facts, settings, out, nullptr, std::string(), facts.target);
    if (facts.bursts > 0 && facts.target != kNoHandle)
        tell(facts.shows_himself ? "status.suppressing" : "status.engaging", facts, settings, out, nullptr,
             std::string(), facts.target);
    if (facts.lane_blocked && facts.target != kNoHandle)
        tell("status.no_shot", facts, settings, out, nullptr, std::string(), facts.target);
    if (facts.hits <= 0 && facts.near_misses <= 0)
        return;
    if (last_incoming_ < 0 || facts.now - last_incoming_ > settings.burst_window_s)
        tell("taking_fire", facts, settings, out);
    last_incoming_ = facts.now;
    if (pressure_ >= settings.pinned_pressure && facts.in_cover)
        tell("status.pinned", facts, settings, out);
}

// A grenade that went off where he is: he was in its reach when it was due, or when it was gone before that.
void MemberPlanner::feel_bursts(const MemberFacts& facts, const PlannerSettings& settings, MemberAction& out)
{
    std::map<std::uint64_t, NearDanger> now;
    for (const DangerFact& at : facts.dangers)
    {
        const auto before = near_dangers_.find(at.id);
        const bool burst = before != near_dangers_.end() && before->second.burst;
        now[at.id] = NearDanger{at, burst};
    }
    for (auto& [id, was] : near_dangers_)
    {
        const auto still = now.find(id);
        if (was.burst || was.danger.seconds_left <= 0 || (still != now.end() && still->second.danger.seconds_left > 0))
            continue;
        if (still != now.end())
            still->second.burst = true;
        if (was.danger.grenade.empty() || distance(was.danger.position, facts.position) > was.danger.radius)
            continue;
        if (const std::string* const says = callout(settings.burst_says, {was.danger.grenade}))
            tell(*says, facts, settings, out, &was.danger.position, std::string(), kNoHandle, was.danger.grenade);
    }
    near_dangers_ = std::move(now);
}

bool MemberPlanner::reflexes(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings,
                             MemberAction& out)
{
    // What is the worst thing right now?
    const DangerFact* danger = nullptr;
    // A danger that stays does not get worse by waiting, so everything that has a time comes before it.
    const auto time_left = [](const DangerFact& of) {
        return of.seconds_left < 0 ? std::numeric_limits<double>::infinity() : of.seconds_left;
    };
    for (const DangerFact& at : facts.dangers)
    {
        const bool reaches = distance(at.position, facts.position) <= at.radius ||
                             (under_way_ && distance(at.position, current_.position) <= at.radius);
        if (reaches && at.id != answered_ && (!danger || time_left(at) < time_left(*danger)))
            danger = &at;
    }
    if (!under_way_)
        answered_ = 0; // he arrived: if it still reaches him, he moves again
    const bool close = facts.melee_threat != kNoHandle && facts.melee_distance <= settings.melee_distance;
    if (!close)
        melee_decided_ = false;
    const bool at_risk = has_order_ && order_.at_risk;
    const bool lost = !at_risk && facts.in_cover && !facts.steps_out && !under_way_ && spot_pressure_ >= settings.compromised_pressure;
    const bool under_fire = shot_at(facts, settings);
    // Where he waits for cover fire nobody can hit him. When that is not true any more, it is open ground.
    const bool found_out = halted_ && (under_fire || facts.threat_watching);
    const bool exposed =
        !at_risk && !facts.in_cover && !facts.moving && (!under_way_ || found_out) && !at_work_place(facts, settings) &&
        !stands_his_ground(facts);
    if (exposed && found_out && current_.id != 0)
        failed_[current_.id] = facts.now + settings.failed_memory_s;

    Reflex wanted = Reflex::none;
    std::uint64_t about = 0;
    if (danger)
    {
        wanted = Reflex::danger;
        about = danger->id;
    }
    else if (close && !(melee_decided_ && melee_flees_ && under_way_))
    {
        wanted = Reflex::melee;
        about = facts.melee_threat;
    }
    else if (lost || forced_ || (exposed && under_fire))
        wanted = Reflex::fire;
    else if (exposed)
        wanted = Reflex::open;

    const Reflex before = reflex_;
    const bool ready = has_ready_plan(facts.now, settings, reflex_name(wanted));
    if (wanted != reflex_ || about != reflex_about_)
    {
        // Going from "in the open" to "shot at in the open" does not make him start thinking again.
        const bool same_thought = reflex_ == Reflex::open && wanted == Reflex::fire;
        reflex_ = wanted;
        reflex_about_ = about;
        if (!same_thought && wanted != Reflex::none)
        {
            double wait = reaction(settings, ready);
            if (wanted == Reflex::open)
                wait = std::min(wait, settings.open_dwell_s * settings.open_react_share);
            at_.reaction = facts.now + wait;
        }
        if (danger)
        {
            if (const std::string* const says = callout(settings.danger_says, {danger->grenade, danger->kind}))
                tell(*says, facts, settings, out, &danger->position, std::string(), kNoHandle, danger->grenade);
        }
        if (wanted == Reflex::open && facts.has_threat)
            tell("status.exposed", facts, settings, out, nullptr, std::string(), facts.target);
    }
    if (reflex_ != before)
    {
        MemberNews news;
        news.kind = "member.reflex";
        news.reason = reflex_name(reflex_);
        news.position = facts.position;
        news.subject = close ? facts.melee_threat : kNoHandle;
        out.news.push_back(std::move(news));
    }
    if (wanted == Reflex::none)
        return false;
    if (lost)
        out.hold("his cover is lost"); // he keeps his head down until he is out of there
    if (!facts.busy && facts.now >= at_.reaction)
        react(wanted, danger, facts, world, settings, out);
    return true;
}

void MemberPlanner::react(Reflex wanted, const DangerFact* danger, const MemberFacts& facts, PlannerWorld& world,
                          const PlannerSettings& settings, MemberAction& out)
{
    Wish wish;
    wish.around = facts.position;
    wish.any_exposure = true;
    wish.nearest = true;
    SpotChoice spot;
    if (wanted == Reflex::danger && danger)
    {
        wish.avoid_current = true;
        // The world weighs every danger at once. Where it knows no way out the ready plan is the fastest answer.
        if (world.escape(npc_, *danger, spot))
            start(spot, "escape", Precedence::reflex, true, facts, settings, out);
        else if (!use_ready(reflex_name(wanted), "escape", Precedence::reflex, facts, world, settings, out))
        {
            if (!world.look(npc_, wish.around) || !choose(facts, wish, world, settings, spot))
                return;
            start(spot, "escape", Precedence::reflex, true, facts, settings, out);
        }
        answered_ = danger->id;
        intention_.status = "evading";
        return;
    }
    if (wanted == Reflex::melee)
    {
        if (!melee_decided_)
        {
            melee_decided_ = true;
            melee_since_ = facts.now;
            melee_flees_ = random_.chance(settings.break_away_chance) || facts.unarmed;
            tell("warning.melee", facts, settings, out, nullptr, std::string(), facts.melee_threat);
        }
        if (!melee_flees_ && (facts.in_synced_melee || facts.now - melee_since_ < settings.melee_fight_s))
            return; // the game's own melee does the fighting
        melee_flees_ = true;
        wish.avoid_current = true;
        if (use_ready(reflex_name(wanted), "break away", Precedence::reflex, facts, world, settings, out))
            return;
        if (!world.look(npc_, wish.around))
            return;
        if (choose(facts, wish, world, settings, spot))
            start(spot, "break away", Precedence::reflex, true, facts, settings, out);
        else
            move_.trapped = true;
        return;
    }

    if (facts.in_cover && !facts.can_go)
    {
        out.want_token = true;
        intention_.status = "pinned";
        return;
    }
    const Precedence by = wanted == Reflex::open ? Precedence::invariant : Precedence::reflex;
    const std::string kind = facts.in_cover ? "relocate" : "nearest cover";
    wish.avoid_current = facts.in_cover;
    // Nor does he come right back to it from the next one.
    if (!facts.in_cover && current_.id != 0 && stands_at(current_, facts, settings))
        failed_[current_.id] = facts.now + settings.failed_memory_s;
    if (facts.in_cover && use_ready(kCoverLost, kind, by, facts, world, settings, out))
        return;
    if (!world.look(npc_, wish.around))
        return; // still searched, the reflex stays in force
    if (choose(facts, wish, world, settings, spot))
        start(spot, kind, by, true, facts, settings, out);
    else if (!facts.in_cover && intention_.has_fallback &&
             !at_goal(facts.position, intention_.fallback, settings.arrive_radius, facts.body_height))
    {
        // No cover is known here. The place he came from was one.
        spot = SpotChoice();
        spot.position = intention_.fallback;
        start(spot, "back to cover", by, true, facts, settings, out);
    }
    else
        move_.trapped = true;
    forced_ = false;
}

void MemberPlanner::follow(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings,
                           MemberAction& out)
{
    if (move_.cut_until >= 0)
    {
        if (facts.now < move_.cut_until)
            return;
        move_.cut_until = -1;
        again_ = true;
    }
    if (again_)
    {
        next_leg(facts, settings, true, out);
        return;
    }
    bool arrived = false;
    if (const RideStep* const ride = ride_here())
    {
        const Done over = way_lost_ ? Done::no : take_ride(*ride, facts, world, settings, out);
        if (over == Done::waits)
            return;
        arrived = over == Done::yes;
        way_lost_ = !arrived;
    }
    else
        arrived = facts.leg_arrived || at_goal(facts.position, current_.steps[intention_.current],
                                               settings.arrive_radius, facts.body_height);
    if (halted_ || (arrived && intention_.has_limit && intention_.current == intention_.limit_step))
    {
        if (wait_at_limit(facts, settings, out))
            return;
        // Nobody covers him. He takes the nearest cover next, if this is none.
        if (current_.id != 0)
            failed_[current_.id] = facts.now + settings.failed_memory_s;
        under_way_ = false;
        out.stop = out.drop_token = true;
        const Vec3 wanted = has_order_ && order_.has_goal ? order_.goal : intention_.goal;
        current_ = SpotChoice();
        intention_.has_limit = false;
        intention_.status = "no cover fire";
        if (intention_.by == Precedence::order && has_order_)
        {
            tell("cannot_comply.no safe route", facts, settings, out, &wanted, "no_cover_fire");
            finish(false, "no_cover_fire", out);
        }
        return;
    }
    if (arrived)
    {
        if (intention_.current + 1 < current_.steps.size())
        {
            ++intention_.current;
            next_leg(facts, settings, false, out);
            return;
        }
        under_way_ = false;
        at_.arrived = facts.now;
        at_.rescore = facts.now + settings.rescore_s;
        intention_.status = current_.open ? "in the open" : "in cover";
        out.drop_token = true;
        return;
    }
    // The time a leg takes is that of a run. Whom nobody threatens the game may let walk: while he moves, the leg
    // itself tells when it fails.
    const bool strolls = facts.moving && !facts.has_threat;
    const double expected = std::max(intention_.expected, settings.open_dwell_s);
    if (!facts.leg_failed && !way_lost_ && (facts.busy || strolls || facts.now - at_.leg <= expected * settings.overrun_margin))
        return;
    // Repair before anything is reported: the rest of the way when the ground changed, another spot near the same
    // goal, then the nearest cover at all.
    way_lost_ = true;
    const Mend mend = current_.id != 0 ? world.repair(npc_, current_) : Mend::none;
    if (mend == Mend::waiting)
        return;
    if (mend == Mend::done && !current_.steps.empty())
    {
        current_.has_limit = worth_a_stop(current_, settings);
        lay_limit();
        split_time(facts);
        intention_.steps = current_.steps;
        intention_.current = 0;
        next_leg(facts, settings, true, out);
        return;
    }
    const Vec3 goal = has_order_ && order_.has_goal ? order_.goal : intention_.goal;
    // Both are asked for at once. He keeps his order until he knows what else he can do.
    const bool goal_known = world.look(npc_, goal);
    if ((!facts.in_cover && !world.look(npc_, facts.position)) || !goal_known)
        return;
    way_lost_ = false;
    if (current_.id != 0)
        failed_[current_.id] = facts.now + settings.failed_memory_s;
    under_way_ = false;
    const std::string kind = intention_.goal_kind;
    const Precedence by = intention_.by;
    Wish wish;
    wish.around = goal;
    wish.goal = &goal;
    wish.same_floor = has_order_ && order_.has_goal;
    wish.any_exposure = !facts.in_cover;
    SpotChoice spot;
    if ((!facts.in_cover || facts.can_go) && choose(facts, wish, world, settings, spot) &&
        !(facts.in_cover && stands_at(spot, facts, settings)))
    {
        start(spot, kind, by, true, facts, settings, out);
        return;
    }
    wish.around = facts.position;
    wish.goal = nullptr;
    wish.nearest = true;
    if (!facts.in_cover && !stands_his_ground(facts) && choose(facts, wish, world, settings, spot))
        start(spot, "nearest cover", Precedence::invariant, true, facts, settings, out);
    else
    {
        out.stop = out.drop_token = true;
        current_ = SpotChoice();
        intention_.status = "no way there";
    }
    if (by == Precedence::order && has_order_)
    {
        tell("cannot_comply.no safe route", facts, settings, out, &goal, "no_route");
        finish(false, "no_route", out);
    }
}

bool MemberPlanner::advanced(const MemberFacts& facts, const PlannerSettings& settings) const
{
    if (!has_order_from_)
        return false;
    const double gained = order_.has_goal
                              ? distance(order_from_, order_.goal) - distance(facts.position, order_.goal)
                              : distance_2d(order_from_, facts.position);
    return gained > settings.arrive_radius;
}

void MemberPlanner::obey(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings,
                         MemberAction& out)
{
    if (facts.now < at_.order)
        return;
    if (!has_order_from_)
    {
        order_from_ = facts.position;
        has_order_from_ = true;
    }
    if (const ActRow* const row = pick_act(settings.moves, order_.kind))
    {
        set_to_work(*row, facts, world, settings, out);
        return;
    }
    // Cover he reached on this order. One that replaced a failed way may lie behind him, that is no advance.
    const bool reached = facts.in_cover && intention_.by == Precedence::order && advanced(facts, settings);
    if (!order_.has_goal)
    {
        // Hold and suppress: he stays where he is and fires as told. The others leave the choice of place to him.
        const PlanAsk what = order_.kind == "relocate"   ? PlanAsk::change_position
                             : order_.kind == "withdraw" ? PlanAsk::safe_plan
                                                         : PlanAsk::none;
        if (what == PlanAsk::none)
            return;
        // Done when he is there, not when he leaves: the way can still fail.
        if (reached)
            finish(true, std::string(), out);
        else if (!world.look(npc_, facts.position))
            return; // he stays with the order until the ways are known
        else if (!leave(what, Precedence::order, facts, world, settings, out))
        {
            if (out.want_token)
            {
                at_.order = facts.now + settings.reaction_min_s;
                return;
            }
            finish(false, "no_route", out);
        }
        return;
    }
    // Under or above the goal he is not there, and cover on the way to another floor is no end of the order.
    const bool on_floor = same_floor(facts.position, order_.goal, facts.body_height);
    if (at_goal(facts.position, order_.goal, settings.goal_radius, facts.body_height) || (reached && on_floor))
    {
        finish(true, std::string(), out);
        return;
    }
    if (!world.look(npc_, order_.goal))
        return;
    // Not in every step, the search is not free.
    at_.order = facts.now + settings.reaction_min_s;
    Wish wish;
    wish.around = order_.goal;
    wish.goal = &order_.goal;
    wish.same_floor = true;
    wish.to_limit = true;
    wish.any_exposure = !facts.in_cover;
    SpotChoice spot;
    std::vector<SpotChoice> all;
    std::string refused;
    const auto go = [&](const SpotChoice& to) {
        if (facts.in_cover && !order_.at_risk && !(facts.can_go && order_.may_move))
        {
            out.want_token = true;
            at_.waiting = -1; // a way is free
            intention_.status = "waiting for his turn";
            return;
        }
        start(to, order_.kind, Precedence::order, order_.at_risk, facts, settings, out);
    };
    const bool found = choose(facts, wish, world, settings, spot, nullptr, &all, &refused);
    const bool stays = found && facts.in_cover && (spot.id == current_.id || stands_at(spot, facts, settings));
    if (found && !(stays && !refused.empty() && !advanced(facts, settings)))
    {
        if (stays)
        {
            if (spot.id != current_.id)
                current_ = spot; // his from now on, so it is reserved for him
            finish(true, std::string(), out); // nothing nearer can be had
            return;
        }
        go(spot);
        return;
    }
    // No cover to be had on that floor: like the game's own assault point he goes to the place itself.
    const bool other_floor = std::any_of(all.begin(), all.end(), [&](const SpotChoice& at) {
        return !same_floor(at.position, order_.goal, facts.body_height);
    });
    if (!found && (!on_floor || other_floor))
    {
        SpotChoice way;
        const Mend way_there = world.way_to(npc_, order_.goal, way);
        if (way_there == Mend::waiting)
        {
            at_.order = facts.now;
            return;
        }
        if (way_there == Mend::done)
        {
            way.open = true;
            way.has_limit = worth_a_stop(way, settings);
            const std::string_view refusal =
                facts.in_cover ? way_refused(way, wish.to_limit, facts, settings) : std::string_view();
            if (refusal.empty())
            {
                go(way);
                return;
            }
            refused = refusal;
            // Not in 1 go under fire. Cover on the way there brings him nearer, the order goes on from it.
            wish.same_floor = false;
            wish.nearer = &order_.goal;
            if (choose(facts, wish, world, settings, spot))
            {
                go(spot);
                return;
            }
        }
    }
    // Better places are there and he can have none of them now. He keeps his own while he waits.
    if (stays && spot.id != current_.id)
        current_ = spot;
    intention_.status = "waiting for a safe route";
    if (at_.waiting < 0)
    {
        at_.waiting = facts.now;
        // Someone else's line of fire is worth a word: he may shift it.
        for (const SpotChoice& at : all)
            if (at.crosses_lane && !at.taken)
            {
                tell("warning.crossing your lane", facts, settings, out, &at.position, std::string(), at.lane_of);
                break;
            }
    }
    else if (facts.now - at_.waiting >= settings.no_route_wait_s)
    {
        if (refused.empty())
            refused = "no_route";
        tell("cannot_comply.no safe route", facts, settings, out, &order_.goal, refused);
        finish(false, refused, out);
    }
}

void MemberPlanner::mind_aim(const MemberFacts& facts, const PlannerSettings& settings, MemberAction& out)
{
    if (facts.pre_aims.empty() || facts.shows_himself || !facts.in_cover || !move_.presses.empty())
    {
        at_.quiet = -1; // they look away: now is as good a moment as any
        return;
    }
    const bool began = at_.quiet < 0;
    // Drawn anew after every burst, so nobody can count on when he comes out.
    if (began || facts.bursts > 0)
        at_.quiet = facts.now + random_.range(settings.pre_aim_wait_min_s, settings.pre_aim_wait_max_s);
    if (began)
        at_.rescore = std::min(at_.rescore, facts.now + reaction(settings, false));
    if (facts.now < at_.quiet)
        out.hold("they aim at his cover");
}

// Something happened that he had an answer ready for. Only while nothing else moves him.
bool MemberPlanner::answer_call(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings,
                                MemberAction& out)
{
    if (called_.empty() || facts.now < called_at_)
        return false;
    if (!has_ready_plan(facts.now, settings, called_))
    {
        called_.clear();
        named_ = false;
        return false;
    }
    if (!world.look_way(npc_, ready(called_)))
        return true;
    if (facts.in_cover && !facts.can_go)
    {
        out.want_token = true;
        return true;
    }
    const std::string event = std::move(called_);
    called_.clear();
    named_ = false;
    return use_ready(event, event, Precedence::initiative, facts, world, settings, out);
}

// After some bursts from 1 place they know it. True when he goes or waits for his turn to go.
bool MemberPlanner::move_on(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings,
                            MemberAction& out)
{
    if (!(facts.relocate_after > 0) || !facts.in_cover)
        return false;
    if (patience_ <= 0)
        patience_ = random_.range(1 - settings.relocate_spread, 1 + settings.relocate_spread);
    if (bursts_ < std::max(1.0, std::round(facts.relocate_after * patience_)))
        return false;
    if (!facts.can_go)
    {
        out.want_token = true;
        return true;
    }
    if (!world.look(npc_, facts.position))
        return true;
    Wish wish;
    wish.around = facts.position;
    wish.avoid_current = true;
    SpotChoice spot;
    if (!choose(facts, wish, world, settings, spot))
    {
        bursts_ = 0; // nowhere to go, he fires as many again before he looks again
        return false;
    }
    start(spot, "next cover", Precedence::initiative, false, facts, settings, out);
    return true;
}

bool MemberPlanner::clear_lane(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings,
                               MemberAction& out)
{
    // Somebody without cover has nothing to lose: the game moves him at once.
    if (!facts.lane_blocked || !facts.sees_target || !facts.in_cover || facts.now < at_.lane)
        return false;
    // Nobody leaves his cover for a friend who only runs past.
    if (!facts.lane_stays || !world.look(npc_, facts.position))
    {
        out.finds_lane = true;
        return true;
    }
    Wish wish;
    wish.around = facts.position;
    wish.avoid_current = wish.free_lane = true;
    SpotChoice spot;
    if (!choose(facts, wish, world, settings, spot))
    {
        at_.lane = facts.now + settings.rescore_s * spread(settings);
        return false;
    }
    if (!facts.can_go)
    {
        out.want_token = true;
        return false;
    }
    start(spot, "free line of fire", Precedence::initiative, false, facts, settings, out);
    return true;
}

void MemberPlanner::improve(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings,
                            MemberAction& out)
{
    if (clear_lane(facts, world, settings, out))
        return;
    if (answer_call(facts, world, settings, out) || move_on(facts, world, settings, out))
        return;
    // Where they already aim at him he does not have to stay.
    if (facts.now < at_.rescore || (at_.quiet < 0 && facts.now - at_.arrived < settings.least_stay_s) ||
        !world.look(npc_, facts.position))
        return;
    // Spread out, so a squad does not think in the same frame.
    at_.rescore = facts.now + settings.rescore_s * spread(settings);
    Wish wish;
    wish.around = facts.position;
    SpotChoice better;
    double points = 0;
    std::vector<SpotChoice> all;
    if (!choose(facts, wish, world, settings, better, &points, &all) || better.id == current_.id)
        return;
    const auto here = std::find_if(all.begin(), all.end(), [&](const SpotChoice& at) {
        return at.id == current_.id || distance(at.position, facts.position) <= settings.arrive_radius;
    });
    // Without a judgement of where he is, being in cover is all he knows, and that is reason enough to stay.
    if (here == all.end() || here->id == better.id)
        return;
    SpotChoice stay = *here;
    stay.travel_s = stay.exposed_s = 0;
    if (points < score(stay, wish, facts, settings) + settings.switch_margin)
        return;
    if (!facts.can_go)
    {
        out.want_token = true;
        at_.rescore = facts.now + settings.reaction_min_s; // looked at again soon
        return;
    }
    start(better, "better position", Precedence::initiative, false, facts, settings, out);
}

bool MemberPlanner::prepare(std::size_t& index, const MemberFacts& facts, PlannerWorld& world,
                            const PlannerSettings& settings)
{
    if (index >= settings.ready.size() || under_way_ || !facts.in_cover)
        return true;
    const ReadyClass& of = settings.ready[index];
    // Also when his own chance to answer is 0: his squad may choose him.
    Wish wish;
    wish.around = of.at_threat ? facts.threat_at : facts.position;
    if (of.at_threat)
        wish.goal = &facts.threat_at;
    wish.avoid_current = true;
    // A reflex takes the risk of the way, something he does by choice does not.
    wish.any_exposure = of.on.empty();
    wish.nearest = of.nearest;
    SpotChoice spot;
    const bool asks = !of.at_threat || facts.has_threat;
    if (asks && !world.look(npc_, wish.around))
        return false;
    if (asks && choose(facts, wish, world, settings, spot) && !spot.open)
        set_ready(spot, facts.now, of.event);
    else if (const auto old = ready_.find(of.event); old != ready_.end())
        ready_.erase(old);
    ++index;
    return index >= settings.ready.size();
}

void MemberPlanner::check(const MemberFacts& facts, const PlannerSettings& settings, MemberAction& out)
{
    const bool hand_to_hand = reflex_ == Reflex::melee && melee_decided_ && !melee_flees_;
    if (facts.in_cover || facts.moving || facts.busy || hand_to_hand || move_.cowers || stands_his_ground(facts))
        at_.open = -1;
    else if (halted_ && !facts.threat_watching)
    {
        // Hidden, but not in cover: his fire would give him away.
        at_.open = -1;
        out.hold("hidden in the open");
    }
    else
    {
        if (at_.open < 0)
            at_.open = facts.now;
        if (facts.now - at_.open > settings.open_dwell_s)
            ++faults_.open_dwell;
        // He is seen there whether he shoots or not, so he shoots back until he has a way to cover.
    }
    if (facts.lane_blocked)
    {
        if (facts.shots > 0)
            ++faults_.lane_fire;
        out.hold("a friend in his lane");
    }
}

void MemberPlanner::think(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings,
                          MemberAction& out)
{
    if (has_order_ && order_.expires > 0 && facts.now >= order_.expires)
        finish(false, "expired", out);
    if (facts.relaxed && facts.dangers.empty() && facts.hits == 0 && facts.near_misses == 0 && !has_order_ &&
        !forced_)
    {
        // Friends still count: nobody shoots through them, calm or not.
        if (facts.lane_blocked)
            out.hold("a friend in his lane");
        if (facts.lane_blocked && facts.shots > 0)
            ++faults_.lane_fire;
        if (under_way_)
        {
            under_way_ = halted_ = false;
            out.stop = out.drop_token = true;
        }
        reflex_ = Reflex::none;
        at_.open = -1;
        state_ = MemberState::at_post;
        intention_.status = "at his post";
        return;
    }
    check(facts, settings, out);
    const bool reacting = reflexes(facts, world, settings, out);
    // Cover he was only on his way to does not hold up such an order. A run from a danger is ended first.
    if (has_order_ && order_.at_risk && under_way_ && !reacting && !facts.busy && !facts.riding &&
        facts.now >= at_.order && (intention_.by == Precedence::invariant || intention_.by == Precedence::initiative))
        halt("called away", out);
    const bool calls = !reacting && !facts.busy && stays_for_call(facts, out);
    if (under_way_)
    {
        if (!out.go && !facts.busy)
            follow(facts, world, settings, out);
    }
    else if (!reacting && !facts.busy && !calls && (!facts.steps_out || (has_order_ && order_.at_risk)))
    {
        mind_aim(facts, settings, out);
        // What his squad chose him for goes before the order it gave him earlier.
        const bool answers = named_ && answer_call(facts, world, settings, out);
        if (!answers && has_order_)
            obey(facts, world, settings, out);
        else if (!answers)
            improve(facts, world, settings, out);
        if (!under_way_ && facts.in_cover && facts.now >= at_.ready)
        {
            at_.ready = facts.now + settings.ready_every_s * spread(settings);
            out.prepare = true;
        }
    }

    if (under_way_ && intention_.by <= Precedence::reflex)
        state_ = MemberState::reflex;
    else if (under_way_ || facts.moving)
        state_ = MemberState::moving;
    else
        state_ = facts.in_cover && !reacting ? MemberState::in_cover : MemberState::reflex;
}

MemberAction MemberPlanner::step(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings)
{
    MemberAction out;
    const MemberState before = state_;
    feel(facts, settings, out);
    move_.held = out_of_action(facts, out) || yield(facts, world, settings, out) ||
                 trip(facts, world, settings, out) || stagger(facts, world, settings, out);
    // Before he decides anything else, so that nothing he would begin now cuts it short.
    show_hit(facts, world, settings, out);
    move_.held = move_.held || fetch(facts, world, settings, out) || facts.now < move_.reacts_until ||
                 work(facts, world, settings, out);
    if (!move_.held)
    {
        const PlanAsk asked = asked_;
        asked_ = PlanAsk::none;
        if (asked != PlanAsk::none)
            ask(asked, facts, world, settings, out);
        think(facts, world, settings, out);
        if (facts.riding && !settings.moves.rides.fire)
            out.hold("rides a line");
        if (facts.now < facts.calls_until && !facts.fires_on_call)
            out.hold("calls for help");
        move(facts, world, settings, out);
    }
    wince(facts, world, settings, out);
    if (facts.now < move_.limps_until)
        out.stress = std::max(out.stress, move_.limp_stress);
    if (state_ != before)
    {
        MemberNews news;
        news.kind = "member.state";
        news.reason = state_name(state_);
        news.position = facts.position;
        out.news.push_back(std::move(news));
    }
    return out;
}

bool MemberPlanner::ask(PlanAsk what, const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings,
                        MemberAction& out)
{
    return leave(what, Precedence::initiative, facts, world, settings, out);
}

bool MemberPlanner::leave(PlanAsk what, Precedence by, const MemberFacts& facts, PlannerWorld& world,
                          const PlannerSettings& settings, MemberAction& out)
{
    if (facts.busy || move_.held || what == PlanAsk::none || (facts.now < facts.calls_until && facts.in_cover))
        return false;
    if (facts.steps_out && by == Precedence::initiative)
    {
        asked_ = what; // carried out as soon as he is behind his corner again
        return true;
    }
    if (what == PlanAsk::change_position && current_.id != 0)
        failed_[current_.id] = facts.now + settings.failed_memory_s;
    Wish wish;
    wish.around = facts.position;
    wish.nearest = what == PlanAsk::safe_plan;
    wish.any_exposure = wish.nearest || !facts.in_cover;
    wish.avoid_current = what != PlanAsk::replan || facts.in_cover;
    if (!world.look(npc_, wish.around))
    {
        asked_ = what; // carried out as soon as the ways are known
        return true;
    }
    const Vec3 goal = intention_.goal;
    if (what == PlanAsk::replan && under_way_)
        wish.goal = &goal;
    SpotChoice spot;
    if (!choose(facts, wish, world, settings, spot))
        return false;
    if (facts.in_cover && !facts.can_go)
    {
        out.want_token = true;
        return false;
    }
    start(spot, by == Precedence::order ? order_.kind : "new position", by, true, facts, settings, out);
    return true;
}

bool MemberPlanner::give(const MemberOrder& order, double now, const PlannerSettings& settings)
{
    if (move_.yields || move_.lies ||
        (has_order_ && order_.priority > order.priority && (order_.expires <= 0 || now < order_.expires)))
        return false;
    order_ = order;
    has_order_ = true;
    move_.act_over = true;
    has_order_from_ = false;
    at_.waiting = -1;
    // What he does for the old order no longer counts for this one.
    if (intention_.by == Precedence::order)
        intention_.by = Precedence::initiative;
    at_.order = now + random_.range(settings.order_min_s, settings.order_max_s) *
                          (1 + settings.reaction_stress * std::min(1.0, pressure_));
    return true;
}
} // namespace npci
