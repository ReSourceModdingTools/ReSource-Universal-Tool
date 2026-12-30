// The part of the planner that moves the soldier's body: see planner_moves.hpp for the rows it goes by.
#include "planner_core.hpp"

#include <algorithm>
#include <limits>

namespace npci
{
std::string MemberPlanner::face_of(const MemberFacts& facts, const PlannerSettings& settings) const
{
    const auto& faces = settings.moves.leg_face;
    const bool to_cover = !current_.open && !current_.dead_ground;
    for (const std::string_view why :
         {std::string_view(facts.flees ? "in panic" : ""), std::string_view(current_.dead_ground ? "dead ground" : ""),
          std::string_view(facts.desperate && to_cover ? "desperate" : ""), std::string_view(intention_.goal_kind)})
        // A reason that does not hold is empty, and so is the name of the row for all others.
        if (const auto row = why.empty() ? faces.end() : faces.find(why); row != faces.end())
            return row->second;
    const auto others = faces.find(std::string_view());
    return others != faces.end() ? others->second : std::string();
}

double MemberPlanner::play_first(const std::vector<MoveClip>& clips, PlannerWorld& world, const double* yaw,
                                 const MoveClip** played, double travel) const
{
    for (const MoveClip& clip : clips)
        if (const double seconds = world.play(npc_, clip, yaw, travel); seconds > 0)
        {
            if (played)
                *played = &clip;
            return seconds;
        }
    return 0;
}

void MemberPlanner::let_go(PlannerWorld& world)
{
    if (move_.clip_holds)
        world.end_clip(npc_);
    move_.clip_holds = false;
}

void MemberPlanner::halt(std::string status, MemberAction& out)
{
    if (under_way_)
    {
        under_way_ = halted_ = again_ = way_lost_ = false;
        out.stop = out.drop_token = true;
        out.go = out.ride = false;
        current_ = SpotChoice();
        intention_.has_limit = false;
        // An order he was on begins anew when he can go again.
        if (intention_.by == Precedence::order)
            intention_.by = Precedence::initiative;
    }
    intention_.status = std::move(status);
    reflex_ = Reflex::none;
    reflex_about_ = 0;
    move_.cut_until = -1;
    move_.cowers = false;
    at_.open = at_.waiting = at_.quiet = -1;
    state_ = MemberState::reflex;
}

const EndRow* MemberPlanner::ending(const MemberFacts& facts, const PlannerSettings& settings)
{
    const std::vector<EndRow>& rows = settings.moves.surrender.ends;
    for (std::size_t i = 0; i < rows.size(); ++i)
    {
        const EndRow& row = rows[i];
        const bool holds = row.when == Ending::alone     ? !facts.seen
                           : row.when == Ending::friends ? facts.friend_near
                                                         : shot_at(facts, settings);
        Moves::End& end = move_.ends[i];
        if (!holds)
        {
            end = Moves::End();
            continue;
        }
        if (end.since < 0)
            end.since = facts.now;
        if (end.judged || facts.now - end.since < row.after_s)
            continue;
        end.judged = true;
        if (random_.chance(curve_at(row.chance, facts.yields)))
            return &row;
    }
    return nullptr;
}

bool MemberPlanner::yield(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings,
                          MemberAction& out)
{
    const SurrenderRule& rule = settings.moves.surrender;
    if (!move_.yields)
    {
        // Script or another module may have disarmed him: then he behaves like one who gave up himself.
        const bool told = has_order_ && order_.kind == rule.order && facts.now >= at_.order;
        if (told && facts.lacks.has(Mechanic::surrender))
        {
            finish(false, "never_yields", out);
            return false;
        }
        if (!told && !facts.stood_down)
            return false;
        if (facts.busy && !facts.stood_down)
        {
            out.hold("gives up");
            return false;
        }
        double seconds = 0;
        const MoveClip* clip = nullptr;
        if (!facts.stood_down)
        {
            const double yaw = heading(facts.threat_at - facts.position);
            seconds = play_first(rule.clips, world, facts.has_threat ? &yaw : nullptr, &clip);
            if (!clip)
            {
                out.no_clip = true;
                finish(false, "no_clip", out);
                return false;
            }
        }
        halt("surrendering", out);
        move_.yields = true;
        move_.stood = facts.stood_down;
        move_.runs = false;
        move_.ends.clear();
        move_.clip_holds = clip != nullptr;
        move_.drops_at = facts.now + (clip ? std::min(clip->at_s, seconds) : 0);
        move_.pose_at = facts.now + seconds;
        if (told)
            finish(true, std::string(), out);
    }
    else if (move_.stood && !facts.stood_down && facts.now - move_.drops_at > settings.reaction_max_s)
    {
        move_.yields = move_.stood = false; // somebody gave him his weapon back
        return false;
    }
    out.hold("gave up");
    at_.open = -1;
    if (!move_.stood)
    {
        if (facts.now >= move_.drops_at)
        {
            out.stand_down = move_.stood = true;
            move_.drops_at = facts.now;
            intention_.status = "surrendered";
        }
        return true;
    }
    if (const EndRow* const end = ending(facts, settings))
    {
        if (end->rearms)
        {
            halt("takes up arms again", out);
            move_.yields = move_.stood = false;
            let_go(world);
            out.rearm = true;
            return true;
        }
        if (!move_.runs)
            let_go(world);
        move_.runs = true;
    }
    if (move_.runs && !under_way_ && !facts.busy && world.look(npc_, facts.position))
    {
        move_.runs = false;
        Wish wish;
        wish.around = facts.position;
        wish.any_exposure = wish.nearest = wish.avoid_current = true;
        SpotChoice spot;
        if (choose(facts, wish, world, settings, spot))
        {
            start(spot, "in panic", Precedence::reflex, true, facts, settings, out);
            state_ = MemberState::reflex;
            return true;
        }
    }
    if (under_way_)
    {
        if (!facts.busy)
            follow(facts, world, settings, out);
        out.hold("a hit made him stumble");
        move_.pose_at = facts.now;
        return true;
    }
    if (!facts.busy && facts.now >= move_.pose_at)
    {
        const double seconds = play_first(rule.pose, world);
        move_.clip_holds = move_.clip_holds || seconds > 0;
        move_.pose_at = seconds > 0 ? facts.now + seconds : std::numeric_limits<double>::infinity();
    }
    return true;
}

bool MemberPlanner::trip(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings,
                         MemberAction& out)
{
    if (move_.down_until >= 0 && facts.now >= move_.down_until && !facts.busy)
        move_.down_until = -1;
    for (const Wound& wound : facts.wounds)
    {
        const WoundRow* const row = pick_wound(settings.moves, wound, facts.speed, facts.crouched);
        if (row && !row->disables.empty() && !facts.lacks.has(Mechanic::down) && !facts.riding && !facts.stood_down && !out.disable &&
            random_.chance(curve_at(row->disables, facts.footing)))
        {
            // Whoever moves his body then says so with the next facts. A model that cannot lie there just trips.
            out.disable = true;
        }
        if (move_.down_until >= 0 || !row || facts.lacks.has(Mechanic::stumble) || !random_.chance(curve_at(row->chance, facts.footing)))
            continue;
        move_.limps_until = std::max(move_.limps_until, facts.now + row->limps_s);
        move_.limp_stress = row->limp_stress;
        // The game plays 1 of its own for this hit, or his body is taken: only the leg troubles him. While he reacts
        // to the hit before, only one that throws him down is more.
        if (facts.flinches || facts.taken || (!row->down && facts.now < move_.reacts_until))
            continue;
        const double seconds = react(row->clips, facts, world);
        if (seconds <= 0)
            continue;
        out.news.push_back({"soldier.tripped", {}, facts.position, kNoHandle, {}, {{"part", wound.part}}, seconds});
        if (row->down)
        {
            halt("down", out);
            move_.down_until = facts.now + seconds;
        }
    }
    if (move_.down_until < 0)
        return false;
    out.hold("a hit made him stumble");
    at_.open = -1;
    return true;
}

// A hit makes him drop his weapon. He goes where it lies and takes it up; without it he is a man who gave up.
bool MemberPlanner::fetch(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings,
                          MemberAction& out)
{
    const DisarmRule& rule = settings.moves.disarms;
    if (!facts.weapon_down)
    {
        move_.lost_at = move_.takes_at = -1;
        const auto drops = [&](const Wound& wound) {
            return std::any_of(rule.hits.begin(), rule.hits.end(), [&](const DropRow& row) {
                return wound.share >= row.share &&
                       (row.parts.empty() ||
                        std::find(row.parts.begin(), row.parts.end(), wound.part) != row.parts.end()) &&
                       random_.chance(curve_at(row.chance, facts.footing));
            });
        };
        if (!facts.lacks.has(Mechanic::drop_weapon) && !facts.held && !facts.unarmed && !facts.riding &&
            !facts.in_synced_melee && !out.disable &&
            std::any_of(facts.wounds.begin(), facts.wounds.end(), drops))
        {
            out.drop_weapon = true;
            out.hold("lost his weapon");
        }
        return false; // he flinches first
    }
    out.hold("lost his weapon");
    at_.open = -1;
    if (move_.lost_at < 0)
    {
        move_.lost_at = move_.way_at = facts.now;
        halt("lost his weapon", out);
        return true;
    }
    if (move_.takes_at >= 0)
    {
        if (facts.now < move_.takes_at)
            return true;
        move_.takes_at = -1;
        out.take_up_weapon = true;
        move_.down_until = std::max(facts.now, move_.risen_at);
        return true;
    }
    if (facts.weapon_gone || facts.now - move_.lost_at > rule.gives_up_s)
    {
        halt("without a weapon", out);
        out.stand_down = true;
        return true;
    }
    if (facts.busy || facts.now < move_.winced_until || !facts.weapon_known)
        return true;
    if (distance(facts.position, facts.weapon_at) <= rule.reach)
    {
        halt("takes up his weapon", out);
        const double yaw = heading(facts.weapon_at - facts.position);
        const MoveClip* clip = nullptr;
        const double seconds = play_first(rule.clips, world, &yaw, &clip);
        move_.takes_at = facts.now + (clip ? std::min(clip->at_s, seconds) : 0);
        move_.risen_at = facts.now + seconds;
        return true;
    }
    // It may have rolled on since he set out.
    if (under_way_ && distance(intention_.goal, facts.weapon_at) > rule.reach)
        halt("lost his weapon", out);
    if (under_way_)
        follow(facts, world, settings, out);
    else if (facts.now >= move_.way_at)
    {
        SpotChoice way;
        const Mend found = world.way_to(npc_, facts.weapon_at, way);
        if (found == Mend::none)
            move_.way_at = facts.now + rule.retry_s;
        else if (found == Mend::done)
        {
            start(way, "to his weapon", Precedence::reflex, true, facts, settings, out);
            state_ = MemberState::reflex;
        }
    }
    out.hold("lost his weapon");
    return true;
}

bool MemberPlanner::stagger(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings,
                            MemberAction& out)
{
    const DazeRow* const row = facts.now < facts.daze_until ? pick_daze(settings.moves, facts.daze) : nullptr;
    const bool began = row && !move_.dazed;
    move_.dazed = row != nullptr;
    if (!row)
        return false;
    out.stress = row->stress;
    if (row->hold_fire || (row->stops && !facts.in_cover))
        out.hold("dazed");
    if (facts.lane_blocked)
        out.hold("a friend in his lane");
    // Afterwards everything is new to him: he takes his time and the nearest cover.
    if (row->stops)
        halt("disoriented", out);
    if (began && !facts.busy)
    {
        if (!row->schedule.empty() && world.has_activity(npc_, row->activity))
        {
            out.schedule = row->schedule;
            if (under_way_)
                move_.cut_until = facts.now + settings.reaction_min_s;
        }
        else if (const double seconds = play_first(row->clips, world); seconds > 0 && under_way_)
            move_.cut_until = facts.now + seconds;
    }
    return row->stops;
}

bool MemberPlanner::stays_for_call(const MemberFacts& facts, MemberAction& out)
{
    const bool on = facts.now < facts.calls_until;
    const bool began = on && !move_.calls;
    move_.calls = on;
    if (!on || !facts.in_cover)
        return false; // in the open the nearest cover comes first
    if (under_way_)
    {
        if (!began || intention_.by <= Precedence::reflex)
            return false;
        halt("calling", out);
    }
    intention_.status = "calling";
    return true;
}

const RideStep* MemberPlanner::ride_here() const
{
    const auto at = std::find_if(current_.rides.begin(), current_.rides.end(),
                                 [&](const RideStep& ride) { return ride.step == intention_.current; });
    return at == current_.rides.end() ? nullptr : &*at;
}

MemberPlanner::Done MemberPlanner::take_ride(const RideStep& ride, const MemberFacts& facts, PlannerWorld& world,
                                             const PlannerSettings& settings, MemberAction& out)
{
    const RideRule& rule = settings.moves.rides;
    const auto refuse = [&]() {
        // Until then his ways are searched without any.
        move_.walks_until = facts.now + settings.failed_memory_s;
        return Done::no;
    };
    if (move_.ride_asked >= 0)
    {
        if (facts.riding)
            return Done::waits;
        if (facts.ride_failed)
            return refuse();
        if (!move_.rode && facts.now - move_.ride_asked <= settings.reaction_max_s)
            return Done::waits; // it has not begun yet
        return distance(facts.position, ride.off) <= settings.goal_radius ? Done::yes : refuse();
    }
    if (walks_only(facts.now) || !may_ride(rule, intention_.goal_kind, ride.exposed, facts.threat_watching))
        return refuse();
    if (world.ridden_ago(npc_, ride.line) < rule.gap_s)
    {
        intention_.status = "waiting for the line";
        return facts.now - at_.leg < settings.no_route_wait_s ? Done::waits : refuse();
    }
    move_.ride_asked = facts.now;
    out.ride = true;
    out.ride_step = ride;
    out.ride_fires = rule.fire;
    intention_.status = "on the line";
    return Done::waits;
}

void MemberPlanner::move(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings,
                         MemberAction& out)
{
    const bool fights = reflex_ == Reflex::melee && melee_decided_ && !melee_flees_;
    out.synced_melee = fights && facts.melee_npc;
    if (facts.in_synced_melee && !move_.synced)
        out.news.push_back({"member.synced_melee", {}, facts.position,
                            facts.melee_threat != kNoHandle ? facts.melee_threat : facts.target, {}, {}, 0});
    move_.synced = facts.in_synced_melee;
    if (facts.riding)
        move_.rode = true;
    if (reflex_ == Reflex::none || !facts.has_threat)
        move_.trapped = move_.cower_judged = false;
    if (facts.relaxed || facts.busy || facts.in_synced_melee || move_.dazed || out.ride ||
        (facts.steps_out && reflex_ == Reflex::none))
        return;
    if (cower(facts, world, settings, out) || stride(facts, world, settings, out) || fights ||
        dodge(facts, world, settings, out))
        return;
    flinch(facts, world, settings, out);
    exploit(facts, world, settings, out);
}

bool MemberPlanner::cower(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings,
                          MemberAction& out)
{
    const CowerRule& rule = settings.moves.cower;
    const bool may = facts.flees && move_.trapped && !under_way_ && facts.can_cower &&
                     world.has_activity(npc_, rule.activity);
    const bool before = move_.cowers;
    if (!may)
        move_.cowers = false;
    else if (!move_.cower_judged)
    {
        // Once for each time he is trapped.
        move_.cower_judged = true;
        move_.cowers = random_.chance(curve_at(rule.chance, facts.panic_resistance));
    }
    if (!move_.cowers)
        return false;
    out.hold("cowers");
    if (before && facts.now < move_.cower_at)
        return true;
    move_.cower_at = facts.now + rule.again_s;
    out.schedule = rule.schedule;
    intention_.status = "cowering";
    if (!before)
        out.news.push_back({"member.cowers", {}, facts.position, facts.target, {}, {}, 0});
    return true;
}

bool MemberPlanner::dodge_allowed(const MemberFacts& facts) const
{
    if (!may_dodge(facts.dodge, facts.now))
        return false;
    DodgeLimits own = facts.dodge;
    own.count = move_.dodges;
    own.began = move_.dodges_began;
    own.last = move_.dodged;
    return move_.dodged < 0 || may_dodge(own, facts.now);
}

void MemberPlanner::take_dodge(const DodgeRow& row, std::string kind, const MemberFacts& facts,
                               const PlannerSettings& settings, MemberAction& out)
{
    if (move_.dodged < 0 || facts.now - move_.dodges_began > facts.dodge.period)
    {
        move_.dodges = 0;
        move_.dodges_began = facts.now;
    }
    ++move_.dodges;
    move_.dodged = facts.now;
    // The game needs a moment to begin it. After that he counts as busy until it is over.
    if (under_way_)
        move_.cut_until = facts.now + settings.reaction_min_s;
    out.schedule = row.schedule;
    out.news.push_back({std::move(kind), {}, facts.position, facts.target, {}, {{"way", row.schedule}}, 0});
}

// The leg he is on, or a part of it, with a clip that carries him: a roll into cover, a turn into a run.
bool MemberPlanner::stride(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings,
                           MemberAction& out)
{
    if (!under_way_ || way_lost_ || halted_ || out.go || move_.cut_until >= 0 || ride_here())
        return false;
    const Vec3& end = current_.steps[intention_.current];
    StrideCase his;
    his.goal = intention_.goal_kind;
    his.away = distance_2d(facts.position, end);
    his.heading = heading(end - facts.position);
    his.facing = facts.facing;
    his.first = intention_.current == 0 && facts.now - at_.leg <= settings.reaction_max_s;
    his.to_cover = !current_.open && intention_.current + 1 == current_.steps.size();
    his.shot_at = shot_at(facts, settings);
    his.watched = facts.threat_watching;
    his.flees = facts.flees;
    const std::vector<StrideRow>& rows = settings.moves.strides;
    for (std::size_t i = 0; i < rows.size(); ++i)
    {
        const StrideRow& row = rows[i];
        if (!fits(row, his) || !move_.strode.emplace(intention_.current, i).second || !random_.chance(row.chance) ||
            !world.clear_way(npc_, end))
            continue;
        const double yaw = his.heading - row.travel;
        const MoveClip* clip = nullptr;
        if (const double seconds = play_first(row.clips, world, &yaw, &clip, his.away); seconds > 0)
        {
            move_.cut_until = facts.now + seconds;
            out.news.push_back(
                {"member.rolled", {}, facts.position, facts.target, {}, {{"way", clip->name}}, seconds});
            return true;
        }
        const DodgeRow* const dodge =
            row.angle > 0 && dodge_allowed(facts)
                ? pick_dodge_toward(settings.moves, facts.facing, his.heading, row.angle,
                                    [&](std::string_view name) { return world.has_activity(npc_, name); })
                : nullptr;
        if (!dodge)
            continue;
        take_dodge(*dodge, "member.rolled", facts, settings, out);
        return true;
    }
    return false;
}

// A near miss at the corner he shoots from.
void MemberPlanner::flinch(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings,
                           MemberAction& out)
{
    if (facts.lacks.has(Mechanic::flinch) || facts.near_misses <= 0 || facts.now < move_.flinches_at || !facts.in_cover || under_way_ || out.go ||
        reflex_ != Reflex::none || !facts.has_threat || !current_.has_fire_from)
        return;
    const Side side = side_of(facts.threat_at - facts.position, current_.fire_from - facts.position);
    for (const CoverFlinchRow& row : settings.moves.cover_flinches)
    {
        if (row.side != Side::any && row.side != side)
            continue;
        move_.flinches_at = facts.now + row.again_s;
        if (!random_.chance(row.chance))
            return;
        if (const double seconds = play_first(row.clips, world); seconds > 0)
        {
            out.hold("flinches");
            move_.winced_until = facts.now + seconds;
        }
        return;
    }
}

// A clip that shows a hit takes the place of whatever clip of the plugin he plays, and his body until it is over.
double MemberPlanner::react(std::vector<MoveClip> clips, const MemberFacts& facts, PlannerWorld& world)
{
    for (MoveClip& clip : clips)
        clip.action = "flinch";
    const MoveClip* played = nullptr;
    double seconds = play_first(clips, world, nullptr, &played);
    if (seconds <= 0)
        return 0;
    shown(clips, *played);
    seconds = world.react(npc_, seconds);
    move_.winced_until = move_.reacts_until = facts.now + seconds;
    if (under_way_)
        move_.cut_until = facts.now + seconds; // he goes on then
    return seconds;
}

// Every hit shows. His whole body reacts unless something no hit may cut short has it, or it reacts already: then
// the hit only shows on top of that. A clip on top is there at once, one of the whole body has to swing out first, so
// both play where they can. Of each kind the rows are asked in turn until 1 of them plays.
void MemberPlanner::show_hit(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings,
                             MemberAction& out)
{
    // The clip of a burning man shows it.
    if (facts.lacks.has(Mechanic::flinch) || facts.wounds.empty() || facts.burning)
        return;
    bool body = !facts.held && !facts.stood_down && !facts.taken && !facts.flinches && !facts.in_synced_melee &&
                      !out.disable && !move_.yields && !move_.dazed && move_.down_until < 0 &&
                      facts.now >= move_.reacts_until;
    const std::vector<FlinchRow>& rows = settings.moves.flinches;
    for (std::size_t i = 0; i < rows.size(); ++i)
    {
        const FlinchRow& row = rows[i];
        const auto hurts = [&row](const Wound& wound) {
            return wound.share >= row.share &&
                   (row.parts.empty() || std::find(row.parts.begin(), row.parts.end(), wound.part) != row.parts.end());
        };
        if (row.cause != FlinchCause::hit || (!row.layer && !body) || row.clips.empty() ||
            !std::any_of(facts.wounds.begin(), facts.wounds.end(), hurts) || !agrees(row.moving, facts.moving) ||
            !agrees(row.crouched, facts.crouched) || !agrees(row.relaxed, facts.relaxed) || !drawn(i, row, facts))
            continue;
        const std::vector<MoveClip> clips = dealt(row.clips);
        if (!row.layer)
            body = react(clips, facts, world) <= 0;
        else if (play_first(clips, world) > 0)
            return;
    }
}

// Whether a row that fits plays this time.
bool MemberPlanner::drawn(std::size_t index, const FlinchRow& row, const MemberFacts& facts)
{
    double& again = move_.winces_at[index];
    if (facts.now < again)
        return false;
    again = facts.now + row.again_s;
    return random_.chance(curve_at(row.chance, facts.footing));
}

std::vector<MoveClip> MemberPlanner::dealt(const std::vector<MoveClip>& clips)
{
    std::vector<MoveClip> out = clips;
    for (std::size_t i = out.size(); i > 1; --i)
        std::swap(out[i - 1], out[random_.index(i)]);
    const std::vector<std::string>& seen = move_.flinched;
    const auto rank = [&seen](const MoveClip& clip) {
        const auto at = std::find(seen.begin(), seen.end(), clip.name);
        return at == seen.end() ? 0 : at + 1 == seen.end() ? 2 : 1;
    };
    std::stable_sort(out.begin(), out.end(),
                     [&rank](const MoveClip& a, const MoveClip& b) { return rank(a) < rank(b); });
    return out;
}

void MemberPlanner::shown(const std::vector<MoveClip>& clips, const MoveClip& now)
{
    std::vector<std::string>& seen = move_.flinched;
    // He has shown all his model has of them: from the beginning.
    if (std::find(seen.begin(), seen.end(), now.name) != seen.end())
        std::erase_if(seen, [&clips](const std::string& name) {
            return std::any_of(clips.begin(), clips.end(), [&name](const MoveClip& clip) { return clip.name == name; });
        });
    seen.push_back(now.name);
}

// Shot at or in a fire, wherever he is and whatever he does.
void MemberPlanner::wince(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings,
                          MemberAction& out)
{
    if (facts.lacks.has(Mechanic::flinch) || (facts.near_misses <= 0 && !facts.burning) || facts.held || facts.stood_down || facts.busy ||
        facts.flinches || facts.riding || facts.in_synced_melee || out.ride || out.disable || !out.schedule.empty() ||
        move_.yields || move_.dazed || move_.down_until >= 0 || move_.cut_until >= 0 ||
        facts.now < move_.winced_until)
        return;
    const std::vector<FlinchRow>& rows = settings.moves.flinches;
    for (std::size_t i = 0; i < rows.size(); ++i)
    {
        const FlinchRow& row = rows[i];
        const bool happens = row.cause == FlinchCause::burning ? facts.burning
                                                               : row.cause == FlinchCause::near_miss && facts.near_misses > 0;
        if (!happens || !agrees(row.moving, under_way_ || facts.moving) || !agrees(row.crouched, facts.crouched) ||
            !agrees(row.relaxed, facts.relaxed) || row.clips.empty())
            continue;
        // A leg that begins now would end his clip at once.
        if ((!row.layer && out.go) || !drawn(i, row, facts))
            continue;
        std::vector<MoveClip> clips = dealt(row.clips);
        for (MoveClip& clip : clips)
            clip.action = "near_miss";
        const MoveClip* played = nullptr;
        const double seconds = play_first(clips, world, nullptr, &played);
        if (seconds <= 0)
            continue; // his model has none of them, another row may have
        shown(clips, *played);
        // A clip on top leaves his body free for the next hit.
        if (!row.layer)
        {
            move_.winced_until = facts.now + seconds;
            if (under_way_)
                move_.cut_until = facts.now + seconds;
        }
        return;
    }
}

bool MemberPlanner::out_of_action(const MemberFacts& facts, MemberAction& out)
{
    if (facts.held && !move_.lies)
    {
        halt("out of action", out);
        finish(false, "out_of_action", out);
        move_.works = false;
        move_.down_until = -1;
    }
    move_.lies = facts.held;
    if (!facts.held)
        return false;
    out.hold("out of action");
    at_.open = -1;
    return true;
}

bool MemberPlanner::at_work_place(const MemberFacts& facts, const PlannerSettings& settings) const
{
    if (!has_order_ || under_way_ || shot_at(facts, settings))
        return false;
    const ActRow* const row = pick_act(settings.moves, order_.kind);
    return row && (!order_.has_goal || distance(facts.position, order_.goal) <= row->within);
}

void MemberPlanner::set_to_work(const ActRow& row, const MemberFacts& facts, PlannerWorld& world,
                                const PlannerSettings& settings, MemberAction& out)
{
    if (at_work_place(facts, settings))
    {
        // On the very place no direction leads to it: he keeps his own.
        const bool aside = order_.has_goal && distance_2d(facts.position, order_.goal) > settings.arrive_radius;
        const double yaw = heading(order_.goal - facts.position);
        move_.works = true;
        move_.act_over = move_.act_ends = false;
        move_.act = row;
        move_.act_on = order_.target;
        move_.act_at = facts.now + play_first(row.begin, world, aside ? &yaw : nullptr);
        move_.act_until = move_.act_at + row.seconds;
        intention_.status = row.order;
        out.hold("works");
        out.news.push_back({"member.acts", "begins", facts.position, order_.target, {}, {{"act", row.order}}, 0});
        return;
    }
    if (!order_.has_goal)
        return; // somebody shoots at him: later
    if (facts.in_cover && !order_.at_risk && !(facts.can_go && order_.may_move))
    {
        out.want_token = true;
        intention_.status = "waiting for his turn";
        return;
    }
    SpotChoice way;
    const Mend found = world.way_to(npc_, order_.goal, way);
    if (found == Mend::waiting)
        return;
    if (found == Mend::done)
    {
        way.open = true;
        start(way, order_.kind, Precedence::order, order_.at_risk, facts, settings, out);
        return;
    }
    tell("cannot_comply.no safe route", facts, settings, out, &order_.goal, "no_route");
    finish(false, "no_route", out);
}

bool MemberPlanner::work(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings,
                         MemberAction& out)
{
    if (!move_.works)
        return false;
    const auto over = [&](const char* how) {
        move_.works = false;
        let_go(world);
        out.news.push_back({"member.acts", how, facts.position, move_.act_on, {}, {{"act", move_.act.order}}, 0});
    };
    const bool close = facts.melee_threat != kNoHandle && facts.melee_distance <= settings.melee_distance;
    const bool danger = std::any_of(facts.dangers.begin(), facts.dangers.end(), [&](const DangerFact& at) {
        return distance(at.position, facts.position) <= at.radius;
    });
    const bool late = has_order_ && !move_.act_over && order_.expires > 0 && facts.now >= order_.expires;
    if (!has_order_ || move_.act_over || late || close || danger || shot_at(facts, settings))
    {
        if (!move_.act_over)
            finish(false, late ? "expired" : "interrupted", out);
        // Where a grenade lies he does not take the time to get up properly.
        if (!danger)
            move_.clip_holds = play_first(move_.act.cut, world) <= 0 && move_.clip_holds;
        over("interrupted");
        return false;
    }
    out.hold("works");
    at_.open = -1;
    if (facts.now < move_.act_at)
        return true;
    if (!move_.act_ends && facts.now < move_.act_until)
    {
        const double seconds = play_first(move_.act.loop, world);
        move_.clip_holds = move_.clip_holds || seconds > 0;
        move_.act_at = seconds > 0 ? std::min(facts.now + seconds, move_.act_until) : move_.act_until;
        return true;
    }
    if (const double seconds = move_.act_ends ? 0 : play_first(move_.act.end, world); seconds > 0)
    {
        move_.act_ends = true;
        move_.clip_holds = false;
        move_.act_at = facts.now + seconds;
        return true;
    }
    finish(true, std::string(), out);
    over("done");
    return true;
}

bool MemberPlanner::dodge(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings,
                          MemberAction& out)
{
    const DangerFact* danger = nullptr;
    for (const DangerFact& at : facts.dangers)
        if (at.seconds_left >= 0 && at.seconds_left <= settings.moves.dodge_lands_s &&
            distance(at.position, facts.position) <= at.radius && (!danger || at.seconds_left < danger->seconds_left))
            danger = &at;
    std::vector<std::string_view> names;
    if (danger)
        names = {danger->grenade, danger->kind};
    else if (!facts.in_cover && facts.has_threat)
    {
        // In cover the cover does this for him.
        names.assign(facts.dodge_calls.begin(), facts.dodge_calls.end());
        if (shot_at(facts, settings))
            names.push_back("gunfire");
    }
    if (names.empty())
    {
        move_.dodge_at = -1;
        return false;
    }
    const std::uint64_t about = danger ? danger->id : 1;
    if (move_.dodge_at < 0 || about != move_.dodge_about)
    {
        move_.dodge_about = about;
        move_.dodge_judged = false;
        move_.dodge_at = facts.now + reaction(settings, false);
        return false;
    }
    if (move_.dodge_judged || facts.now < move_.dodge_at || move_.cut_until >= 0)
        return false;
    // 1 try for each threat: what he let pass he does not dodge a moment later.
    move_.dodge_judged = true;
    const Vec3 to_threat = (danger ? danger->position : facts.threat_at) - facts.position;
    const DodgeRow* const row =
        dodge_allowed(facts) ? pick_dodge(settings.moves, names, facts.facing, to_threat,
                                          [&](std::string_view name) { return world.has_activity(npc_, name); })
                             : nullptr;
    if (!row || !random_.chance(row->chance))
        return false;
    // A leg that was to begin in this step waits for the end of it.
    out.go = false;
    take_dodge(*row, "member.dodged", facts, settings, out);
    return true;
}

// An opponent is easy to hurt now: what can he make of it?
void MemberPlanner::exploit(const MemberFacts& facts, PlannerWorld& world, const PlannerSettings& settings,
                            MemberAction& out)
{
    const std::vector<ExploitRow>& rows = settings.moves.exploits;
    if (facts.target != move_.chance_of)
    {
        move_.chances.clear();
        move_.presses.clear();
        move_.chance_of = facts.target;
    }
    std::erase_if(move_.chances, [&](const auto& at) { return at.second.until <= facts.now; });
    const bool still = std::any_of(facts.openings.begin(), facts.openings.end(), [&](const Opening& at) {
        return at.kind == move_.presses && at.until > facts.now;
    });
    if (!still || facts.now >= move_.press_until || facts.flees)
        move_.presses.clear();
    if (!move_.presses.empty())
        out.rate = move_.press_rate;
    if (facts.flees || under_way_ || out.go || reflex_ != Reflex::none || facts.now < facts.calls_until)
        return;
    std::vector<const Opening*> best;
    for (const Opening& at : facts.openings)
        if (at.who == facts.target && at.worth >= settings.moves.exploit_least && at.until > facts.now)
            best.push_back(&at);
    std::stable_sort(best.begin(), best.end(),
                     [](const Opening* a, const Opening* b) { return a->worth > b->worth; });
    for (const Opening* const opening : best)
    {
        const auto [found, fresh] = move_.chances.try_emplace(opening->kind);
        Moves::Chance& chance = found->second;
        if (fresh)
            chance.at = facts.now + reaction(settings, true);
        while (chance.luck.size() < rows.size()) // also after the settings were changed
            chance.luck.push_back(random_.range(0, 1));
        chance.until = opening->until;
        if (chance.used)
            continue;
        ExploitCase his;
        his.in_cover = facts.in_cover;
        his.sees = facts.sees_target;
        his.away = distance(facts.position, opening->at);
        his.mobility = facts.mobility;
        his.morale = facts.morale;
        his.has_order = has_order_;
        for (std::size_t i = 0; i < rows.size(); ++i)
        {
            if (chance.luck[i] >= rows[i].chance || !fits(rows[i], *opening, his))
                continue;
            if (facts.now < chance.at)
            {
                // A throw is worked out ahead of its answer: he asks while he makes up his mind.
                if (rows[i].deed == Deed::ordnance)
                    world.can_use(npc_, rows[i].purpose, opening->at, opening->who);
                continue;
            }
            const Done done = carry(rows[i], *opening, facts, world, settings, out);
            if (done == Done::waits)
                return;
            if (done == Done::no)
                continue;
            chance.used = true;
            const std::vector<std::string>& wanted = rows[i].answers;
            const auto answer = std::find_if(wanted.begin(), wanted.end(), [&](const std::string& at) {
                return std::find(opening->answers.begin(), opening->answers.end(), at) != opening->answers.end();
            });
            out.news.push_back({"member.exploits",
                                {},
                                opening->at,
                                opening->who,
                                {},
                                {{"kind", opening->kind}, {"answer", *answer}},
                                0});
            return;
        }
    }
}

MemberPlanner::Done MemberPlanner::carry(const ExploitRow& row, const Opening& opening, const MemberFacts& facts,
                                         PlannerWorld& world, const PlannerSettings& settings, MemberAction& out)
{
    if (row.deed == Deed::fire)
    {
        // He no longer waits for them to look away. In the open or with a friend in the line he still holds.
        const bool waited = at_.quiet >= 0;
        move_.presses = opening.kind;
        move_.press_until = opening.until;
        move_.press_rate = out.rate = row.rate;
        at_.quiet = -1;
        if (waited)
            out.hold_fire = facts.lane_blocked;
        return Done::yes;
    }
    if (row.deed == Deed::ordnance)
    {
        if (!world.can_use(npc_, row.purpose, opening.at, opening.who))
            return Done::no;
        out.purpose = row.purpose;
        out.ordnance_at = opening.at;
        out.ordnance_target = opening.who;
        return Done::yes;
    }
    if (row.deed == Deed::melee)
    {
        out.melee = opening.who;
        return Done::yes;
    }
    const bool closes = row.deed == Deed::close;
    if (facts.in_cover && !facts.can_go)
    {
        out.want_token = true;
        return Done::waits;
    }
    Wish wish;
    wish.around = closes ? facts.position : opening.at;
    wish.goal = &opening.at;
    wish.avoid_current = true;
    (closes ? wish.nearer : wish.side_of) = &opening.at;
    if (!world.look(npc_, wish.around))
        return Done::waits;
    // The opponent himself is no reason to stay now, the others still are. Nobody has to cover him either.
    MemberFacts bold = facts;
    bold.threat_watching = facts.others_watch;
    bold.cover_fire = true;
    SpotChoice spot;
    if (!choose(bold, wish, world, settings, spot) || spot.exposed_s > opening.until - facts.now)
        return Done::no;
    start(spot, closes ? "close in" : "get round", Precedence::initiative, true, facts, settings, out);
    state_ = MemberState::moving;
    return Done::yes;
}
} // namespace npci
