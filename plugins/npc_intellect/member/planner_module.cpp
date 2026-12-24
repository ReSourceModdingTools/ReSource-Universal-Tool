// Module "planner": the game side of the soldiers' own planning. At each decision it gathers what the soldier can
// know, lets his planner think 1 step and carries the answer out through the services of the other modules. It
// touches the game only through them. Without world data there is nothing to judge cover by, then it stands down.
#include "../actuation/actuation_api.hpp"
#include "../comms/comms_api.hpp"
#include "../core/module.hpp"
#include "../debug/debug_api.hpp"
#include "../knowledge/knowledge_api.hpp"
#include "../plugin.hpp"
#include "../squad/squad_api.hpp"
#include "../world/world_api.hpp"
#include "planner_book.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace npci
{
namespace
{
constexpr char kFile[] = "member.json";

std::string resource_of(std::uint64_t spot)
{
    return "cover:" + std::to_string(spot);
}

// A number for a place the world gives no id for. The same place gets the same number again.
std::uint64_t id_of_place(const Vec3& at)
{
    std::uint64_t id = 1;
    for (const float part : {at.x, at.y, at.z})
        id = (id * 1099511628211u) ^ static_cast<std::uint32_t>(std::lround(part));
    return id | (1ull << 63);
}

class Planner final : public Module, public PlannerWorld
{
  public:
    bool load(Host& host) override
    {
        const Field* const handle = host.build().field("entity.handle");
        if (!host.decisions() || !host.entities() || !handle || handle->size != sizeof(Handle))
        {
            plugin::warn("planner: needs decision events, entities and the entity handle, 1 of them is off");
            return false;
        }
        host_ = &host;
        debug_ = nullptr; // asked again, so the counters are declared again
        handle_at_ = handle->at;
        if (!book_)
            book_ = std::make_unique<MemberBook>(host.kernel());
        Problems problems;
        register_member(host.registry(), *book_, problems);
        for (const std::string& problem : problems)
            plugin::warn("planner: %s", problem.c_str());
        host.provide("member", static_cast<Members*>(book_.get()));
        return true;
    }

    void unload() override
    {
        if (book_)
            book_->clear();
        rows_.clear();
        configured_ = false;
    }

    void configure(Host& host) override
    {
        std::string text_in;
        bool changed = false;
        if (!host.data(kFile, text_in, changed) || (!changed && configured_))
            return;
        PlannerSettings settings;
        PlannerGame game;
        Problems problems;
        const bool rules = read_planner_settings(text_in, settings, problems);
        const bool good = read_planner_game(text_in, game, problems) && rules;
        for (const std::string& problem : problems)
            plugin::warn("%s: %s", kFile, problem.c_str());
        if (!good)
        {
            plugin::warn("%s was not used%s", kFile, configured_ ? ". The previous settings stay" : "");
            return;
        }
        near_miss_ = bits(host, game.near_miss_conditions);
        hit_ = bits(host, game.hit_conditions);
        condition_says_.clear();
        for (const auto& [name, says] : game.condition_says)
            if (const std::vector<int> bit = bits(host, {name}); !bit.empty())
                condition_says_.emplace_back(bit.front(), says);
        schedule_says_.clear();
        for (const auto& [name, says] : game.schedule_says)
            if (const int id = host.build().schedule(name); id >= 0)
                schedule_says_[id] = says;
            else
                plugin::warn("%s: the game has no schedule %s", kFile, name.c_str());
        book_->set_settings(settings, game);
        configured_ = true;
    }

    void level_start(Host&) override
    {
        book_->clear();
        rows_.clear();
        told_blind_ = false;
    }

    void event(Host&, const Event& event) override
    {
        book_->ears().hear(event);
        if (event.kind == "comm.gesture")
            shows(event);
        else if (event.kind == "world.corridor_lost")
        {
            if (const auto row = rows_.find(static_cast<Handle>(event.source)); row != rows_.end())
                row->second.ground_lost = true;
        }
        else if (event.kind == "actuation.reacted")
        {
            if (debug_)
                debug_->measure("reaction_s", event.number("seconds"));
        }
        else
            call_ready(event);
    }

    void removed(void* npc) override
    {
        const Handle who = read<Handle>(npc, handle_at_);
        const auto row = rows_.find(who);
        if (row != rows_.end())
        {
            leave_spot(who, row->second);
            end_way(who, row->second);
            if (SpotSearches* const searches = book_->searches(who); searches && world_)
                searches->clear([this](std::uint64_t ticket) { world_->drop_search(ticket); });
        }
        rows_.erase(who);
        book_->forget(who);
    }

    void decision(Host& host, void* npc, const Snapshot& snapshot) override
    {
        const Handle who = read<Handle>(npc, handle_at_);
        find_services(host);
        BodyFacts body;
        if (!configured_ || !hands_ || !hands_->manages(who) || !hands_->body(who, body) || !body.alive)
            return;
        if (!world_ || !world_->ready())
        {
            if (!told_blind_)
                plugin::warn("planner: no navigation data for this level, soldiers keep the game's own behavior");
            told_blind_ = true;
            return;
        }
        Row& row = rows_[who];
        take_order(who, row, host.time());
        if (MemberPlanner* const planner = book_->planner(who); planner && row.leg_waits)
        {
            // He has shown it, or nobody was there to see it.
            if (!planner->under_way())
                row.leg_waits = false;
            else if (host.time() >= planner->timers().pause)
                send_leg(who, row);
        }
        const MemberFacts facts = gather(who, row, body, snapshot, host.time());
        choose_target(who, row);
        const MemberFaults before = book_->planner(who) ? book_->planner(who)->faults() : MemberFaults();
        const MemberAction action = book_->step(who, facts, *this);
        report(who, facts, before, action);
        carry_out(who, row, action, host.time());
        const bool may_fire = shape_fire(who, row, body, host.time());
        hold(who, row, action.hold_fire || !may_fire, host.time());
        reload(who, row, facts, host.time());
        watch(who, row, facts, host.time());
        measure(row, facts);
        if (action.prepare || row.prepare_waits)
            prepare_later(who);
        sweep(who, row, host.time());
    }

    bool answer(Host& host, const PlanRequest& wish) override
    {
        const Handle who = wish.npc ? read<Handle>(wish.npc, handle_at_) : kNoHandle;
        const auto row = rows_.find(who);
        find_services(host);
        if (row == rows_.end() || !configured_ || !hands_ || !world_ || !world_->ready())
            return false;
        PlanAsk what = PlanAsk::none;
        if (wish.kind == Request::replan)
            what = PlanAsk::replan;
        else if (wish.kind == Request::change_position)
            what = PlanAsk::change_position;
        else if (wish.kind == Request::safe_plan)
            what = PlanAsk::safe_plan;
        MemberAction action;
        const bool done = book_->ask(who, what, *this, action);
        // Also when it is refused: the answer may be that he asks for his turn.
        carry_out(who, row->second, action, host.time());
        return done;
    }

    bool look(Handle npc, const Vec3& around) override;
    bool look_way(Handle npc, const SpotChoice& spot) override;
    void spots(Handle npc, const Vec3& around, std::vector<SpotChoice>& out) override;
    bool escape(Handle npc, const DangerFact& danger, SpotChoice& out) override;
    bool check(Handle npc, SpotChoice& spot) override;
    Mend repair(Handle npc, SpotChoice& spot) override;

  private:
    struct Row
    {
        // Of the last step.
        bool met = false;
        int schedule = -1;
        std::uint32_t conditions[std::size(Snapshot().conditions)] = {};
        double time = 0;
        int health = 0;
        int clip = 0;
        double last_attack = 0;
        // Of this step.
        Vec3 origin;
        Vec3 aim;
        int team = 0;
        Handle enemy = kNoHandle;
        std::vector<Threat> threats;

        std::uint64_t order = 0; // of the squad, as taken over
        bool order_runs = false;
        bool needs_turn = true;
        double budget = 0; // seconds in the open the order allows, 0: his own
        std::uint64_t reserved = 0;
        bool holds_cover = false;
        bool held_fire = false;
        std::string rate;

        Handle target = kNoHandle; // of his squad, else the game's
        bool target_visible = false;
        bool in_arms_reach = false;
        bool aims_at_place = false;
        bool watches = false; // his eyes are on the place where somebody may appear

        // His weapon.
        bool firing = false;
        bool burst_over = false; // in this step
        double fired_at = 0;
        int clip_size = 0;
        int reload_from = -1; // rounds when he took his turn to reload, below 0: it is not his turn
        double reload_at = 0;

        // His way.
        std::map<std::uint64_t, spatial::Route> routes; // by spot: of the last search, his plan and the ready ones
        spatial::Route route;
        bool follows = false;
        bool ground_lost = false;
        bool leg_waits = false; // he shows it before he goes
        LegRequest leg;

        bool prepares = false;       // a job for it is queued
        bool prepare_waits = false;  // it waits for ways and goes on after the next step
        std::size_t prepare_index = 0;
        double prepare_looked = 0;   // the job asked for its ways last
        double decided = 0;          // time of the step before
        double open_since = -1;
    };

    static std::vector<int> bits(Host& host, const std::vector<std::string>& names)
    {
        std::vector<int> out;
        for (const std::string& name : names)
        {
            const int bit = host.build().condition(name);
            if (bit >= 0)
                out.push_back(bit);
            else
                plugin::warn("%s: the game has no condition %s", kFile, name.c_str());
        }
        return out;
    }
    static bool any(const Snapshot& snapshot, const std::vector<int>& wanted)
    {
        return std::any_of(wanted.begin(), wanted.end(), [&](int bit) { return holds(snapshot.conditions, bit); });
    }
    template <std::size_t N> static bool holds(const std::uint32_t (&conditions)[N], int bit)
    {
        const std::size_t word = static_cast<std::size_t>(bit) / 32;
        return word < N && ((conditions[word] >> (bit % 32)) & 1u) != 0;
    }

    void find_services(Host& host)
    {
        hands_ = service_of<Actuation>(host, "actuation");
        world_ = service_of<WorldApi>(host, "world");
        squads_ = service_of<SquadService>(host, "squad");
        knowledge_ = service_of<Knowledge>(host, "knowledge");
        Debug* const debug = service_of<Debug>(host, "debug");
        if (debug && debug != debug_)
            for (const char* const name : {"open_dwell", "open_fire", "lane_fire", "reserved_use", "reaction_s",
                                           "exposed_s", "shot_from_cover"})
                debug->declare(name);
        debug_ = debug;
        comms_ = service_of<CommsApi>(host, "comms");
    }
    // Whether comms says this kind of message at all. A kind without a row of its own uses the row above it.
    bool voiced(std::string_view kind) const
    {
        Value on;
        Value kinds;
        std::string error;
        if (!comms_ || kind.empty() || !host_->setting("comms.json", "/enabled", on) || !on.boolean ||
            !host_->registry().call("comms.kinds", Value::object(), kinds, error))
            return false;
        while (!kind.empty())
        {
            for (const Value& row : kinds.list)
                if (row.text == kind)
                    return true;
            const std::size_t dot_at = kind.rfind('.');
            kind = dot_at == kind.npos ? std::string_view{} : kind.substr(0, dot_at);
        }
        return false;
    }
    SquadId squad_of(Handle who) const
    {
        return squads_ ? squads_->squad_of(who) : kNoSquad;
    }
    // How far the threat he knows best is away. Below 0 without one.
    static double nearest_threat(const Vec3& from, const std::vector<Threat>& threats, Vec3* where = nullptr)
    {
        double best = -1;
        for (const Threat& threat : threats)
        {
            const double away = distance(from, threat.position);
            if (best >= 0 && away >= best)
                continue;
            best = away;
            if (where)
                *where = threat.position;
        }
        return best;
    }

    void take_order(Handle who, Row& row, double now);
    MemberFacts gather(Handle who, Row& row, const BodyFacts& body, const Snapshot& snapshot, double now);
    bool covered(Handle who, const Row& row, const BodyFacts& body);
    bool watched(Handle who, const std::vector<Contact>& contacts, double now) const;
    bool cover_fire(Handle who, double now) const;
    static void set_limit(const spatial::Route& route, SpotChoice& spot);
    void add_dangers(const Row& row, double now, std::vector<DangerFact>& out) const;
    void add_melee(const Row& row, const BodyFacts& body, const std::vector<Contact>& contacts,
                   MemberFacts& out) const;
    void report(Handle who, const MemberFacts& facts, const MemberFaults& before, const MemberAction& action);
    void carry_out(Handle who, Row& row, const MemberAction& action, double now);
    void hold(Handle who, Row& row, bool on, double now);
    void leave_spot(Handle who, Row& row);
    bool shape_fire(Handle who, Row& row, const BodyFacts& body, double now);
    void choose_target(Handle who, Row& row);
    void set_skill(Handle who, const Row& row, const MemberView& view);
    void reload(Handle who, Row& row, const MemberFacts& facts, double now);
    void watch(Handle who, Row& row, const MemberFacts& facts, double now);
    void measure(Row& row, const MemberFacts& facts);
    void shows(const Event& event);
    void call_ready(const Event& event);
    void prepare_later(Handle who);
    void send_leg(Handle who, Row& row);
    void end_way(Handle who, Row& row);
    void judge(Handle npc, const Row& row, SpotChoice& spot) const;
    PreAim aimed_place(const Threat& threat, const Row& row, const MemberPlanner* planner) const;
    SearchLimits limits() const;
    SearchPorts ports(Handle npc);
    void find_spots(Handle npc, Row& row, SpotSearch& search, std::vector<std::uint64_t>& ways) const;
    void sweep(Handle who, Row& row, double now);
    void apply_way(Handle npc, Row& row, SpotChoice& spot, const spatial::Route* route) const;
    void find_lanes(Handle npc, const Row& row, SpotChoice& spot) const;
    void add_open_ground(const Row& row, const Walker& walker, std::vector<SpotChoice>& out) const;

    Host* host_ = nullptr;
    std::unique_ptr<MemberBook> book_;
    std::map<Handle, Row> rows_;
    std::uint32_t handle_at_ = 0;
    std::vector<int> near_miss_, hit_;
    std::vector<std::pair<int, std::string>> condition_says_; // number of the condition, event
    std::map<int, std::string> schedule_says_;                // id of the schedule, event
    bool configured_ = false;
    bool told_blind_ = false;
    bool told_no_reload_ = false;
    Actuation* hands_ = nullptr;
    WorldApi* world_ = nullptr;
    SquadService* squads_ = nullptr;
    Knowledge* knowledge_ = nullptr;
    Debug* debug_ = nullptr;
    CommsApi* comms_ = nullptr;
};

void Planner::take_order(Handle who, Row& row, double now)
{
    MemberPlanner* const planner = book_->planner(who);
    if (!planner || !squads_)
        return;
    Order given;
    if (!squads_->order_for(who, given))
    {
        // The squad took it back.
        if (row.order_runs)
            planner->cancel_order();
        book_->ears().settle(who);
        row.order = 0;
        row.order_runs = false;
        row.needs_turn = true;
        row.budget = 0;
        return;
    }
    if (given.id == row.order)
        return;
    // He goes on with what he does until the order reached him.
    CalledOrder called;
    called.who = who;
    called.id = given.id;
    called.squad = given.squad;
    called.issuer = given.issuer;
    called.issued = given.issued;
    called.kind = given.verb;
    called.plan = given.plan;
    called.step = given.step;
    called.role = given.role;
    if (!book_->may_take(called, voiced(book_->ears().carrier(called))))
        return;
    MemberOrder order;
    order.kind = given.verb;
    order.goal = given.position;
    order.has_goal = given.has_position;
    order.priority = given.priority;
    order.issued = given.issued;
    order.expires = given.expires;
    if (!book_->order(who, order))
        return; // tried again as long as the squad wants it
    // The squad hands an order out after he heard it and thought about it. He does not wait a second time.
    planner->timers().order = now;
    row.order = given.id;
    row.order_runs = true;
    row.needs_turn = given.wait_for_token;
    row.budget = given.exposure_budget;
}

bool Planner::covered(Handle who, const Row& row, const BodyFacts& body)
{
    if (row.threats.empty())
        return true; // nobody he knows of can hit him
    const double reach = book_->settings().arrive_radius;
    const MemberPlanner* const planner = book_->planner(who);
    spatial::CoverSpot spot;
    if (planner && planner->spot().id != 0 && world_->cover_spot(planner->spot().id, spot) &&
        (distance(body.origin, spot.position) <= reach || distance(body.origin, spot.fire_from) <= reach))
    {
        Handle by = kNoHandle;
        return world_->test_cover(who, spot, row.threats, by) == spatial::CoverState::good;
    }
    const auto stance = body.stance == Stance::crouched ? spatial::Stance::crouched : spatial::Stance::standing;
    return world_->exposure(body.origin, stance, row.threats).hittable <= 1 - book_->settings().least_protection;
}

bool Planner::watched(Handle who, const std::vector<Contact>& contacts, double now) const
{
    const SquadId squad = squad_of(who);
    const std::vector<Handle> mates = squad == kNoSquad ? std::vector<Handle>() : squads_->members(squad);
    for (const Contact& contact : contacts)
    {
        if (!contact.visible)
            continue;
        const bool kept_down = std::any_of(mates.begin(), mates.end(), [&](Handle mate) {
            if (mate == who)
                return false;
            const FireSlot slot = squads_->fire_slot(mate);
            return slot.target == contact.who && slot.begin <= now && now < slot.end &&
                   (slot.mode == FireMode::sustain || slot.mode == FireMode::opening);
        });
        if (!kept_down)
            return true;
    }
    return false;
}

void Planner::add_dangers(const Row& row, double now, std::vector<DangerFact>& out) const
{
    for (const spatial::Zone& zone : world_->dangers())
    {
        if (zone.damage <= 0 || (zone.team != 0 && zone.team == row.team) || (zone.ends > 0 && zone.ends <= now) ||
            zone.starts > now + book_->game().danger_notice_s)
            continue;
        DangerFact danger;
        danger.id = std::hash<std::string>()(zone.id) | 1u;
        danger.kind = zone.kind;
        danger.grenade = world_->grenade_at(zone.id);
        danger.position = zone.centre;
        if (zone.shape == spatial::ZoneShape::capsule || zone.shape == spatial::ZoneShape::cone)
        {
            // The part of it that is nearest to him.
            const Vec3 along = zone.end - zone.centre;
            const float size = dot(along, along);
            const float share = size > 0 ? dot(row.origin - zone.centre, along) / size : 0;
            danger.position = zone.centre + along * std::clamp(share, 0.0f, 1.0f);
        }
        danger.radius = zone.outer_radius + zone.error;
        danger.seconds_left = std::max(0.0, zone.starts - now);
        out.push_back(std::move(danger));
    }
}

void Planner::add_melee(const Row& row, const BodyFacts& body, const std::vector<Contact>& contacts,
                        MemberFacts& out) const
{
    for (const Contact& contact : contacts)
    {
        if (!contact.visible)
            continue;
        const Vec3 between = contact.position - row.origin;
        const float closing = -dot(contact.velocity - body.velocity, normalized(between));
        const double away =
            std::max(0.0, length(between) - std::max(0.0f, closing) * book_->game().melee_ahead_s);
        if (out.melee_threat == kNoHandle || away < out.melee_distance)
        {
            out.melee_threat = contact.who;
            out.melee_distance = away;
        }
    }
}

// Where nobody was told to cover there is nobody to wait for, as with the move token.
bool Planner::cover_fire(Handle who, double now) const
{
    const SquadId squad = squad_of(who);
    if (squad == kNoSquad)
        return true;
    bool told = false;
    for (const Handle mate : squads_->members(squad))
    {
        if (mate == who)
            continue;
        const FireSlot slot = squads_->fire_slot(mate);
        if (slot.end <= now || (slot.mode != FireMode::sustain && slot.mode != FireMode::opening))
            continue;
        if (slot.begin <= now)
            return true;
        told = true;
    }
    return !told;
}

// His firing place when he holds a spot, else where he is.
PreAim Planner::aimed_place(const Threat& threat, const Row& row, const MemberPlanner* planner) const
{
    PreAim out{threat.who, threat.position, row.origin};
    if (planner && !planner->under_way() && planner->spot().has_fire_from)
        out.at = planner->spot().fire_from;
    return out;
}

MemberFacts Planner::gather(Handle who, Row& row, const BodyFacts& body, const Snapshot& snapshot, double now)
{
    row.origin = body.origin;
    row.aim = body.aim;
    row.team = body.team;
    row.enemy = body.enemy;
    row.threats.clear();
    std::vector<Contact> contacts;
    AlertLevel alert = AlertLevel::relaxed;
    if (knowledge_)
    {
        row.threats = knowledge_->threats_of_member(who);
        contacts = knowledge_->contacts_of_member(who);
        alert = knowledge_->alert_of_member(who).level;
    }
    else if (BodyFacts enemy; hands_->body(body.enemy, enemy) && enemy.alive)
        // Without the knowledge module the game's own enemy is all he knows.
        row.threats.push_back(Threat{body.enemy, enemy.origin, 0, now, 1});
    // Who he fights: the 1 his squad gave him, so 2 men do not leave a third alone.
    row.target = squads_ ? squads_->target_of(who) : kNoHandle;
    if (row.target == kNoHandle && squads_)
        if (const FireSlot slot = squads_->fire_slot(who); slot.end > now)
            row.target = slot.target;
    if (row.target == kNoHandle)
        row.target = body.enemy;
    row.target_visible =
        knowledge_ ? std::any_of(contacts.begin(), contacts.end(),
                                 [&](const Contact& at) { return at.who == row.target && at.visible; })
                   : row.target != kNoHandle;

    MemberFacts out;
    out.now = now;
    out.position = body.origin;
    out.relaxed = alert == AlertLevel::relaxed && row.threats.empty() && body.enemy == kNoHandle;
    out.in_cover = out.relaxed || covered(who, row, body);
    out.moving = length(Vec3{body.velocity.x, body.velocity.y, 0}) > book_->game().settled_speed;
    out.busy = body.traversing || body.scripted || body.throwing;
    out.can_go = squad_of(who) == kNoSquad || !row.needs_turn || squads_->has_token(who, Token::move);
    out.threat_watching = watched(who, contacts, now);
    out.cover_fire = row.threats.empty() || cover_fire(who, now);
    const LegState leg = hands_->leg(who);
    // While he still shows what he will do, the state is that of the leg before.
    out.leg_failed = !row.leg_waits && (leg == LegState::failed || row.ground_lost);
    out.leg_arrived = !row.leg_waits && !out.leg_failed && leg == LegState::arrived;
    row.ground_lost = false;
    out.has_threat = nearest_threat(row.origin, row.threats, &out.threat_at) >= 0;
    out.lane_blocked = hands_->lane(who).blocked;

    WeaponFacts weapon;
    const int clip = hands_->weapon(who, weapon) ? weapon.clip : 0;
    if (row.met)
    {
        if (snapshot.last_attack > row.last_attack)
        {
            out.shots = std::max(1, row.clip - clip);
            row.firing = true;
            row.fired_at = now;
        }
        out.hits = body.health < row.health || any(snapshot, hit_) ? 1 : 0;
        out.near_misses = any(snapshot, near_miss_) ? 1 : 0;
    }
    // A burst is over when he waited longer than his weapon does between 2 rounds and the least it rests.
    const double between = weapon.shots_per_second > 0 ? 1 / weapon.shots_per_second : 0;
    row.burst_over = row.firing && now - row.fired_at > std::max(weapon.rest_min, between);
    if (row.burst_over)
        row.firing = false;
    out.bursts = row.burst_over ? 1 : 0;
    if (row.met)
    {
        if (const auto says = schedule_says_.find(snapshot.schedule);
            snapshot.schedule != row.schedule && says != schedule_says_.end())
            out.began.push_back(says->second);
        for (const auto& [bit, says] : condition_says_)
            if (holds(snapshot.conditions, bit) && !holds(row.conditions, bit))
                out.began.push_back(says);
    }
    row.schedule = snapshot.schedule;
    std::copy(std::begin(snapshot.conditions), std::end(snapshot.conditions), row.conditions);
    out.target = row.target;
    row.met = true;
    row.clip = clip;
    row.clip_size = weapon.clip_size;
    row.health = body.health;
    row.last_attack = snapshot.last_attack;

    MemberView view;
    if (squad_of(who) != kNoSquad && squads_->member(who, view))
    {
        out.exposure_scale = view.effect.exposure * std::exp2(squads_->aggression(view.squad));
        out.relocate_after = squads_->tuning(view.squad, "relocate_after_bursts", 0);
    }
    set_skill(who, row, view);
    if (knowledge_)
        for (const Threat& threat : row.threats)
            if (knowledge_->awareness(threat.who, who).pre_aimed)
                out.pre_aims.push_back(aimed_place(threat, row, book_->planner(who)));
    if (view.squad != kNoSquad)
    {
        const FireSlot slot = squads_->fire_slot(who);
        out.shows_himself = view.draws_attention ||
                            ((slot.mode == FireMode::sustain || slot.mode == FireMode::opening) &&
                             slot.begin <= now && now < slot.end);
        for (const Contact& contact : contacts)
            if (contact.visible && comes_at(contact.position, contact.velocity, row.origin,
                                            book_->game().push_speed, book_->game().push_angle))
                book_->sees_push(who, view.squad, contact.who, contact.position);
    }
    if (row.budget > 0 && book_->settings().exposure_budget_s > 0)
        out.exposure_scale = row.budget / book_->settings().exposure_budget_s;
    add_dangers(row, now, out.dangers);
    add_melee(row, body, contacts, out);
    row.in_arms_reach = out.melee_threat != kNoHandle && out.melee_distance <= book_->settings().melee_distance;
    return out;
}

void Planner::report(Handle who, const MemberFacts& facts, const MemberFaults& before, const MemberAction& action)
{
    const MemberPlanner* const planner = book_->planner(who);
    if (!planner)
        return;
    for (const MemberNews& news : action.news)
        if (news.kind == "member.reflex" && news.reason == reflex_name(Reflex::fire) && facts.in_cover &&
            planner->spot().id != 0 && !planner->spot().open)
            world_->mark_compromised(planner->spot().id, static_cast<float>(book_->game().compromised_mark_s));
    if (!debug_)
        return;
    const MemberFaults& after = planner->faults();
    const std::string doing = planner->intention().goal_kind + ", " + planner->intention().status;
    if (after.open_dwell != before.open_dwell)
        debug_->fault("open_dwell", who, doing);
    if (after.open_fire != before.open_fire)
        debug_->fault("open_fire", who, doing);
    if (after.lane_fire != before.lane_fire)
        debug_->fault("lane_fire", who, doing);
    if (after.reserved_use != before.reserved_use)
        debug_->fault("reserved_use", who, doing);
    if (debug_->on() && debug_->shows(squad_of(who), who))
        debug_->text(who, squad_of(who), "member", std::string(state_name(planner->state())) + ", " + doing);
}

void Planner::leave_spot(Handle who, Row& row)
{
    if (row.reserved != 0 && squads_)
        squads_->release(who, resource_of(row.reserved));
    row.reserved = 0;
    if (row.holds_cover && world_)
        world_->release_cover(who);
    row.holds_cover = false;
}

void Planner::carry_out(Handle who, Row& row, const MemberAction& action, double now)
{
    MemberPlanner* const planner = book_->planner(who);
    if (!planner)
        return;
    const PlannerSettings& settings = book_->settings();
    const SpotChoice& spot = planner->spot();
    if (row.reserved != 0 && row.reserved != spot.id)
        leave_spot(who, row);
    if (spot.id != 0 && !spot.open)
    {
        if (squad_of(who) != kNoSquad)
        {
            // Renewed in every step, so the grant of somebody who is gone ends by itself.
            Reservation wanted;
            wanted.resource = resource_of(spot.id);
            wanted.holder = who;
            wanted.purpose = planner->intention().goal_kind;
            wanted.from = now;
            wanted.until = now + spot.travel_s + settings.rescore_s;
            wanted.priority = planner->has_order() ? planner->order().priority : 0;
            if (squads_->reserve(wanted, nullptr))
                row.reserved = spot.id;
            else
                planner->ask_later(PlanAsk::change_position);
        }
        spatial::CoverSpot known;
        if (!row.holds_cover && world_->cover_spot(spot.id, known))
            row.holds_cover = world_->hold_cover(who, known);
        row.reserved = row.holds_cover ? spot.id : row.reserved;
    }
    if (squads_)
    {
        if (action.want_token)
            squads_->take_token(who, Token::move);
        if (action.drop_token)
            squads_->drop_token(who, Token::move);
        if (action.order_done && row.order_runs)
        {
            squads_->order_done(who, row.order, action.order_success, action.order_reason);
            row.order_runs = false;
        }
    }
    if (action.stop)
    {
        row.leg_waits = false;
        end_way(who, row);
        hands_->stop_leg(who);
    }
    if (action.go)
    {
        LegRequest& leg = row.leg;
        leg = LegRequest();
        leg.point = action.point;
        leg.arrive_radius = static_cast<float>(settings.arrive_radius);
        // He fights again when he is there, not on the way in the open.
        leg.fight_radius = leg.arrive_radius;
        leg.urgent = action.urgent;
        if (planner->intention().current == 0)
        {
            const auto way = row.routes.find(spot.id);
            row.route = way != row.routes.end() ? way->second : spatial::Route();
        }
        // What he does by choice out of cover he announces first. Whether somebody can see that is known when the
        // message was sent, before his next decision.
        row.leg_waits = !action.urgent && planner->intention().current == 0 &&
                        planner->intention().by >= Precedence::order && voiced("status.moving");
        if (!row.leg_waits)
            send_leg(who, row);
    }
    else if (!planner->under_way())
        end_way(who, row);
}

// Starts the leg that was decided, along the corridor the world found for it. The world keeps it in repair and
// tells the squad's routes which ground is taken.
void Planner::send_leg(Handle who, Row& row)
{
    const MemberPlanner* const planner = book_->planner(who);
    if (!planner)
        return;
    row.leg_waits = false;
    hands_->move_to(who, row.leg);
    // The limit of advance is a stop on the way of a leg, both parts of it have the same corridor.
    const MemberIntention& intention = planner->intention();
    const bool beyond = intention.has_limit && intention.current > intention.limit_step;
    const std::size_t leg = intention.current - (beyond ? 1 : 0);
    if (leg < row.route.legs.size())
        row.follows = world_->follow_corridor(who, row.route.legs[leg]);
    else
        end_way(who, row);
}

void Planner::end_way(Handle who, Row& row)
{
    if (row.follows && world_)
        world_->unfollow(who);
    row.follows = false;
}

// Only after a step: an answer to the watchdog says nothing about his fire.
void Planner::hold(Handle who, Row& row, bool on, double now)
{
    const double gap = row.time > 0 && now > row.time ? now - row.time : 0;
    row.time = now;
    if (on)
    {
        // Until his next step for certain, however late it comes.
        const double until = now + std::max(gap * book_->game().hold_steps, book_->settings().reaction_min_s);
        hands_->hold_fire_until(who, until);
        hands_->stop_bullets_until(who, until);
    }
    else if (row.held_fire)
    {
        hands_->hold_fire_until(who, now);
        hands_->stop_bullets_until(who, now);
    }
    row.held_fire = on;
}

// The engine's own choice of enemy is overruled only by the squad's.
void Planner::choose_target(Handle who, Row& row)
{
    if (row.target != kNoHandle && row.target != row.enemy && hands_->choose_enemy(who, row.target))
        row.enemy = row.target;
}

void Planner::set_skill(Handle who, const Row& row, const MemberView& view)
{
    FireSkill skill;
    if (view.squad != kNoSquad)
    {
        const auto tuned = [&](std::string_view key, double fallback) {
            return squads_->tuning(view.squad, key, fallback);
        };
        skill.reaction_scale = tuned("react_scale", 1) * view.effect.reaction_time;
        skill.reaction_floor_s = tuned("react_floor_s", 0);
        skill.accuracy_scale = tuned("accuracy_scale", 1);
        skill.first_shots_s = tuned("first_shots_s", 0);
        skill.unseen_grace_s = tuned("unseen_grace_s", 0);
        skill.damage_share = tuned("spike_share", 0);
        skill.damage_window_s = tuned("min_time_to_down_s", 0);
        skill.miss_add = view.effect.miss_add;
    }
    if (knowledge_ && row.target != kNoHandle)
        skill.unaware = knowledge_->awareness(row.target, who).unaware;
    if (row.watches && !row.target_visible)
        skill.reaction_scale *= book_->settings().ready_share; // he waits for exactly this
    hands_->set_skill(who, skill);
}

// False: he has no leave to shoot now.
bool Planner::shape_fire(Handle who, Row& row, const BodyFacts& body, double now)
{
    const MemberPlanner* const planner = book_->planner(who);
    if (!planner)
        return true;
    FireFacts fire;
    fire.now = now;
    fire.target = row.target != kNoHandle;
    fire.visible = row.target_visible;
    fire.close = row.in_arms_reach;
    fire.area = book_->game().suppress_radius;
    fire.burst_over = row.burst_over;
    double stress = planner->pressure();
    MemberView view;
    std::string rate = planner->has_order() ? planner->order().rate_of_fire : std::string();
    if (squad_of(who) != kNoSquad)
    {
        if (squads_->member(who, view))
            stress += view.suppression * book_->game().suppressed_gain;
        const FireSlot slot = squads_->fire_slot(who);
        fire.in_squad = true;
        fire.has_token = squads_->has_token(who, Token::shoot);
        fire.suppressing = (slot.mode == FireMode::sustain || slot.mode == FireMode::opening) && slot.begin <= now &&
                           now < slot.end;
        fire.suppress_until = slot.end;
        fire.has_aim = slot.has_aim;
        fire.aim = slot.aim;
        double share = 0;
        fire.believed = fire.suppressing && !fire.has_aim && knowledge_ && fire.target &&
                        knowledge_->best_area(view.squad, row.target, static_cast<float>(fire.area), fire.centre,
                                              share);
        if (slot.end > now)
            rate = slot.mode == FireMode::hold      ? "hold"
                   : slot.mode == FireMode::aimed   ? "aimed"
                   : slot.mode == FireMode::sustain ? "sustained"
                                                    : "opening";
    }
    hands_->set_stress(who, std::clamp(stress, 0.0, 1.0));
    // Only on a change, so a rate that script or another module set stays.
    if (rate != row.rate)
        hands_->set_rate_of_fire(who, rate);
    row.rate = rate;

    const FirePlan plan = plan_fire(fire);
    if (plan.at_place)
    {
        AimPlace place;
        place.point = plan.place;
        place.radius = static_cast<float>(plan.radius);
        place.until = plan.until;
        hands_->aim_at(who, &place);
        // Mates keep out of the line while he covers.
        world_->note_claim(
            who, world_->claim_lane(body.eye, plan.place, static_cast<float>(book_->game().lane_half_width)),
            plan.until);
    }
    else if (row.aims_at_place)
        hands_->aim_at(who, nullptr);
    row.aims_at_place = plan.at_place;
    if (plan.drop_token)
        squads_->drop_token(who, Token::shoot);
    return !plan.want_token || squads_->take_token(who, Token::shoot);
}

// He reloads early when his squad lets him, in cover and between bursts, so not everybody is empty at once. An empty
// weapon the game reloads by itself; then the squad only learns of it.
void Planner::reload(Handle who, Row& row, const MemberFacts& facts, double now)
{
    if (squad_of(who) == kNoSquad || row.clip_size <= 0)
        return;
    if (row.reload_from >= 0)
    {
        if (row.clip <= row.reload_from && now - row.reload_at < book_->game().reload_wait_s)
            return;
        squads_->drop_token(who, Token::reload);
        row.reload_from = -1;
        return;
    }
    const bool empty = row.clip <= 0;
    const bool idle = facts.in_cover && !facts.busy && !facts.moving && !row.firing && !row.target_visible;
    if (row.clip >= row.clip_size || (!empty && !idle) || !squads_->take_token(who, Token::reload))
        return;
    row.reload_from = row.clip;
    row.reload_at = now;
    if (empty)
        return;
    if (!hands_->choose_schedule(who, book_->game().reload_schedule))
    {
        if (!told_no_reload_)
            plugin::warn("%s: the game has no schedule %s, nobody reloads early", kFile,
                         book_->game().reload_schedule.c_str());
        told_no_reload_ = true;
        return;
    }
    hands_->reselect(who);
}

// Where nobody is in view he covers his sector, else the edge where his opponent will most likely come out.
void Planner::watch(Handle who, Row& row, const MemberFacts& facts, double now)
{
    row.watches = false;
    MemberPlanner* const planner = book_->planner(who);
    if (!planner || row.target_visible || facts.relaxed || facts.busy || planner->under_way() ||
        now < planner->timers().pause)
        return;
    Vec3 at;
    double share = 0;
    const bool found = (squads_ && squads_->watch_of(who, at)) ||
                       (knowledge_ && row.target != kNoHandle && squad_of(who) != kNoSquad &&
                        knowledge_->reveal_point(squad_of(who), row.target, who, at, share));
    row.watches = found && hands_->look_at(who, &at, book_->game().watch_s, facts.in_cover && !facts.moving);
}

void Planner::measure(Row& row, const MemberFacts& facts)
{
    if (!debug_)
        return;
    if (facts.relaxed)
        row.open_since = -1;
    else if (!facts.in_cover)
        row.open_since = row.open_since < 0 ? facts.now : row.open_since;
    else if (row.open_since >= 0)
    {
        debug_->measure("exposed_s", facts.now - row.open_since);
        row.open_since = -1;
    }
    for (int shot = 0; shot < facts.shots; ++shot)
        debug_->measure("shot_from_cover", facts.in_cover ? 1 : 0);
}

// He signals or speaks: he looks where he means and acts when he has shown it.
void Planner::shows(const Event& event)
{
    const Handle who = static_cast<Handle>(event.source);
    MemberPlanner* const planner = book_->planner(who);
    const double pause = event.number("pause");
    if (!planner || !(pause > 0))
        return;
    planner->timers().pause = event.time + pause;
    if (event.has_position && hands_)
        hands_->look_at(who, &event.position, pause, false);
}

void Planner::call_ready(const Event& event)
{
    for (const ReadyClass& of : book_->settings().ready)
    {
        if (std::find(of.on.begin(), of.on.end(), event.kind) == of.on.end())
            continue;
        const SquadId squad =
            event.squad != kNoSquad ? event.squad : squad_of(static_cast<Handle>(event.source));
        for (auto& [who, row] : rows_)
        {
            MemberPlanner* const planner = book_->planner(who);
            if (!planner || squad == kNoSquad || squad_of(who) != squad || who == event.subject ||
                (of.within > 0 && (!event.has_position || distance(row.origin, event.position) > of.within)))
                continue;
            if (event.has_position && !row.target_visible && !planner->under_way() && hands_ &&
                host_->kernel().stream("member.face", who).chance(of.face))
                hands_->look_at(who, &event.position, book_->game().watch_s, true);
            // His squad may have decided who answers, and from where.
            Answerer by = Answerer::himself;
            if (Assignment given; squads_ && squads_->assignment_of(who, of.event, given))
            {
                by = given.answers ? Answerer::named : Answerer::others;
                spatial::CoverSpot place;
                if (given.answers && given.spot != 0 && world_ && world_->cover_spot(given.spot, place))
                {
                    SpotChoice spot;
                    spot.id = place.id;
                    spot.position = place.position;
                    spot.fire_from = place.fire_from;
                    spot.has_fire_from = true;
                    spot.protection =
                        1 - world_->exposure(place.position, place.hidden_stance(), row.threats).hittable;
                    planner->set_ready(spot, book_->now(), of.event);
                }
            }
            planner->call_ready(of, book_->now(), book_->settings(), by);
        }
    }
}

// 1 answer per step, only in time nothing else asks for.
void Planner::prepare_later(Handle who)
{
    Row& row = rows_[who];
    if (row.prepares)
        return;
    row.prepares = true;
    if (!row.prepare_waits)
    {
        row.prepare_index = 0;
        row.prepare_looked = book_->now();
    }
    row.prepare_waits = false;
    Item item;
    item.about = who;
    item.idle = true;
    host_->kernel().add_job(
        "member", 0,
        [this, who]() {
            const auto at = rows_.find(who);
            if (at == rows_.end())
                return true; // he or the level is gone
            find_services(*host_);
            Row& of = at->second;
            const std::size_t before = of.prepare_index;
            of.prepare_looked = book_->now();
            const bool done =
                !hands_ || !world_ || !world_->ready() || book_->prepare(who, of.prepare_index, *this);
            // While the ways are searched there is nothing to do: the job ends and his next step brings a new one.
            of.prepare_waits = !done && of.prepare_index == before;
            of.prepares = !done && !of.prepare_waits;
            return !of.prepares;
        },
        item);
}

void Planner::judge(Handle npc, const Row& row, SpotChoice& spot) const
{
    spot.taken = book_->holder(spot.id, npc) != kNoHandle ||
                 (squads_ && squads_->conflict(resource_of(spot.id), npc) != kNoHandle);
    spot.in_danger = world_->danger_at(spot.position, row.team, static_cast<float>(spot.travel_s),
                                       static_cast<float>(book_->game().danger_notice_s)) > 0;
}

void Planner::set_limit(const spatial::Route& route, SpotChoice& spot)
{
    spot.has_limit = route.has_limit && !route.legs.empty();
    spot.limit = route.limit;
    spot.limit_distance = route.limit_distance;
    spot.limit_leg = 0;
    float left = route.limit_distance;
    while (spot.limit_leg + 1 < route.legs.size())
    {
        const float size = spatial::polyline_length(route.legs[spot.limit_leg].points);
        if (left <= size)
            break;
        left -= size;
        ++spot.limit_leg;
    }
}

SearchLimits Planner::limits() const
{
    return {book_->game().search_wait_s, book_->game().search_keep_s, book_->settings().arrive_radius};
}

// The ways are searched beside the game, 1 search for each spot.
SearchPorts Planner::ports(Handle npc)
{
    SearchPorts out;
    out.find = [this, npc](SpotSearch& search, std::vector<std::uint64_t>& ways) {
        find_spots(npc, rows_.at(npc), search, ways);
    };
    out.ask = [this, npc](const Vec3& goal, double until, SearchPorts::Answer answer) {
        const Row& row = rows_.at(npc);
        SearchAsk ask;
        ask.kind = SearchKind::route;
        ask.walker = Walker{npc, row.origin, 0};
        ask.to = goal;
        ask.wish.threats = row.threats;
        ask.wanted = 1;
        ask.until = until;
        return world_->search(ask, [tell = std::move(answer)](const SearchAnswer& given) {
            tell(given.ticket, given.routes.empty() ? spatial::Route() : given.routes.front());
        });
    };
    out.drop = [this](std::uint64_t ticket) { world_->drop_search(ticket); };
    return out;
}

// What nobody asked for since the step before is dropped. The answers he prepares are asked for less often.
void Planner::sweep(Handle who, Row& row, double now)
{
    const double since =
        row.prepares || row.prepare_waits ? std::min(row.decided, row.prepare_looked) : row.decided;
    if (SpotSearches* const searches = book_->searches(who))
        searches->sweep(since, now, limits(), [this](std::uint64_t ticket) { world_->drop_search(ticket); });
    row.decided = now;
}

bool Planner::look(Handle npc, const Vec3& around)
{
    const auto row = rows_.find(npc);
    SpotSearches* const searches = book_->searches(npc);
    return row == rows_.end() || !searches ||
           searches->look(around, 0, row->second.origin, book_->now(), limits(), ports(npc)) != nullptr;
}

bool Planner::look_way(Handle npc, const SpotChoice& spot)
{
    const auto row = rows_.find(npc);
    SpotSearches* const searches = book_->searches(npc);
    if (row == rows_.end() || !searches || row->second.threats.empty() ||
        (spot.way_known && distance(spot.way_from, row->second.origin) <= book_->settings().arrive_radius))
        return true;
    return searches->look(spot.position, spot.id, row->second.origin, book_->now(), limits(), ports(npc)) !=
           nullptr;
}

// Null: the way is not known, then it counts as the worst.
void Planner::apply_way(Handle npc, Row& row, SpotChoice& spot, const spatial::Route* route) const
{
    spot.steps.clear();
    spot.has_limit = false;
    spot.way_known = route != nullptr;
    spot.way_from = row.origin;
    if (route)
    {
        for (const spatial::Leg& leg : route->legs)
            spot.steps.push_back(leg.goal);
        spot.travel_s = route->seconds;
        spot.exposed_s = route->exposed_seconds;
        set_limit(*route, spot);
        row.routes[spot.id] = *route;
    }
    else
    {
        spot.exposed_s = row.threats.empty() ? 0 : spot.travel_s;
        row.routes.erase(spot.id);
    }
    if (spot.steps.empty())
        spot.steps.push_back(spot.position);
    else
        spot.steps.back() = spot.position;
    find_lanes(npc, row, spot);
}

void Planner::find_lanes(Handle npc, const Row& row, SpotChoice& spot) const
{
    spot.crosses_lane = false;
    Vec3 from = row.origin;
    for (const Vec3& end : spot.steps)
    {
        if (!spot.crosses_lane)
            spot.crosses_lane = hands_->crosses_fire(npc, from, end, &spot.lane_of);
        from = end;
    }
}

void Planner::add_open_ground(const Row& row, const Walker& walker, std::vector<SpotChoice>& out) const
{
    const PlannerSettings& settings = book_->settings();
    const double speed = world_->run_speed();
    if (speed <= 0)
        return;
    // Ground that hides him first: a dip or the far side of a rise.
    for (const Vec3& low :
         world_->dead_ground(walker, row.threats, static_cast<float>(settings.exposure_budget_s)))
    {
        SpotChoice spot;
        spot.id = id_of_place(low);
        spot.position = low;
        spot.protection = 1 - world_->exposure(low, spatial::Stance::standing, row.threats).hittable;
        spot.travel_s = spot.exposed_s = distance(row.origin, low) / speed;
        out.push_back(std::move(spot));
    }
    // Then across the line of fire, so he is at least hard to hit.
    Vec3 threat = row.origin + row.aim;
    nearest_threat(row.origin, row.threats, &threat);
    const Vec3 toward = normalized(Vec3{threat.x - row.origin.x, threat.y - row.origin.y, 0});
    const float dash = static_cast<float>(speed * book_->game().open_dash_s);
    // Which side is decided by how much of him is seen there.
    const Vec3 side{-toward.y * dash, toward.x * dash, 0};
    for (const Vec3& way : {side, side * -1.0f, toward * -dash})
    {
        spatial::Place place;
        if (length(way) <= 0 || !world_->ground(row.origin + way, place) ||
            !world_->walk_clear(row.origin, place.position))
            continue;
        SpotChoice spot;
        spot.id = id_of_place(place.position);
        spot.position = place.position;
        spot.protection = 1 - world_->exposure(place.position, spatial::Stance::standing, row.threats).hittable;
        spot.travel_s = spot.exposed_s = distance(row.origin, place.position) / speed;
        spot.open = true;
        out.push_back(std::move(spot));
    }
}

// The spots of a search that begins now.
void Planner::find_spots(Handle npc, Row& row, SpotSearch& search, std::vector<std::uint64_t>& ways) const
{
    if (search.only != 0)
    {
        SpotChoice spot;
        spot.id = search.only;
        spot.position = search.around;
        search.spots.push_back(std::move(spot));
        ways.push_back(search.only);
        return;
    }
    std::vector<SpotChoice>& out = search.spots;
    const PlannerGame& game = book_->game();
    const Walker walker{npc, row.origin, 0};
    RangeBand band;
    const bool has_band = hands_->best_range(npc, row.enemy, band);

    spatial::CoverQuery query;
    query.who = npc;
    query.from = row.origin;
    query.centre = search.around;
    query.radius = static_cast<float>(game.cover_radius);
    query.threats = row.threats;
    query.taken = book_->places(npc);
    query.spacing = static_cast<float>(game.spot_spacing);
    if (has_band)
    {
        query.distance_low = static_cast<float>(band.low);
        query.distance_high = static_cast<float>(band.high);
    }
    if (const MemberPlanner* const planner = book_->planner(npc); planner && !planner->spot().open)
        query.current = planner->spot().id;
    if (const SquadId squad = squad_of(npc); squad != kNoSquad)
        query.aggression = (squads_->aggression(squad) + 1) / 2;

    bool usable = false;
    for (const spatial::CoverChoice& choice :
         world_->cover(walker, query, static_cast<std::size_t>(game.cover_wanted)).best)
    {
        SpotChoice spot;
        spot.id = choice.spot.id;
        spot.position = choice.spot.position;
        spot.fire_from = choice.spot.fire_from;
        spot.has_fire_from = true;
        spot.protection = std::clamp(1.0 - choice.hidden.hittable, 0.0, 1.0);
        spot.travel_s = choice.seconds;
        const double away = nearest_threat(spot.position, row.threats);
        if (choice.line && has_band && away > 0)
            // 1 inside the band, less the farther outside of it.
            spot.range_fit = away < band.low ? away / band.low : away > band.high ? band.high / away : 1;
        judge(npc, row, spot);
        usable = usable || (!spot.taken && !spot.in_danger &&
                            spot.protection >= book_->settings().least_protection);
        out.push_back(std::move(spot));
    }
    if (!usable)
        add_open_ground(row, walker, out);
    if (row.threats.empty())
        return; // nobody to hide from, any way will do
    for (const SpotChoice& spot : out)
        if (!spot.taken && !spot.open)
            ways.push_back(spot.id);
}

void Planner::spots(Handle npc, const Vec3& around, std::vector<SpotChoice>& out)
{
    const auto found = rows_.find(npc);
    const SpotSearches* const searches = book_->searches(npc);
    const MemberPlanner* const planner = book_->planner(npc);
    if (found == rows_.end() || !searches || !planner)
        return;
    Row& row = found->second;
    const SpotSearch* const search = searches->find(around, 0, row.origin, limits());
    if (!search)
        return;
    for (auto at = row.routes.begin(); at != row.routes.end();)
    {
        bool kept = at->first == planner->spot().id;
        for (const ReadyClass& of : book_->settings().ready)
            kept = kept || at->first == planner->ready(of.event).id;
        at = kept ? std::next(at) : row.routes.erase(at);
    }
    for (SpotChoice spot : search->spots)
    {
        // Somebody may have taken it while the ways were searched.
        judge(npc, row, spot);
        if (!spot.open && !spot.taken)
        {
            const auto way = search->routes.find(spot.id);
            apply_way(npc, row, spot, way != search->routes.end() ? &way->second : nullptr);
        }
        out.push_back(std::move(spot));
    }
}

bool Planner::escape(Handle npc, const DangerFact&, SpotChoice& out)
{
    const auto found = rows_.find(npc);
    if (found == rows_.end())
        return false;
    const Row& row = found->second;
    // The world weighs every danger at once, so he does not run out of 1 into the next.
    const spatial::Escape way = world_->escape(Walker{npc, row.origin, 0}, row.team, static_cast<float>(row.health),
                                               row.threats, book_->places(npc));
    if (way.action == spatial::EscapeAction::none || way.action == spatial::EscapeAction::brace)
        return false;
    out = SpotChoice();
    out.id = id_of_place(way.position);
    out.position = way.position;
    out.travel_s = out.exposed_s = way.seconds;
    out.open = true; // whether it hides him is found out there
    return true;
}

bool Planner::check(Handle npc, SpotChoice& spot)
{
    const auto found = rows_.find(npc);
    spatial::CoverSpot known;
    if (found == rows_.end() || !world_->cover_spot(spot.id, known))
        return false;
    Row& row = found->second;
    Handle by = kNoHandle;
    if (!row.threats.empty() && world_->test_cover(npc, known, row.threats, by) != spatial::CoverState::good)
        return false;
    judge(npc, row, spot);
    if (spot.taken || spot.in_danger)
        return true;
    // The way that was just searched, else the prepared one while he is where it starts. Somebody who has to run
    // does not wait for a search: then it is the straight way.
    const SpotSearches* const searches = book_->searches(npc);
    const SpotSearch* const search =
        searches ? searches->find(spot.position, spot.id, row.origin, limits()) : nullptr;
    if (search && !search->routes.empty())
        apply_way(npc, row, spot, &search->routes.begin()->second);
    else if (spot.way_known && !spot.steps.empty() &&
             distance(spot.way_from, row.origin) <= book_->settings().arrive_radius)
        find_lanes(npc, row, spot);
    else
    {
        if (const double speed = world_->run_speed(); speed > 0)
            spot.travel_s = distance(row.origin, spot.position) / speed;
        apply_way(npc, row, spot, nullptr);
    }
    return true;
}

Mend Planner::repair(Handle npc, SpotChoice& spot)
{
    const auto found = rows_.find(npc);
    SpotSearches* const searches = book_->searches(npc);
    if (found == rows_.end() || !searches || !found->second.route.found ||
        world_->route_intact(found->second.route))
        return Mend::none;
    Row& row = found->second;
    const SpotSearch* const search =
        searches->look(spot.position, spot.id, row.origin, book_->now(), limits(), ports(npc));
    if (!search)
        return Mend::waiting;
    if (search->routes.empty() || search->routes.begin()->second.legs.empty())
        return Mend::none;
    const spatial::Route& route = search->routes.begin()->second;
    if (!world_->route_intact(route))
        return Mend::waiting; // found before the ground changed. It gets too old soon, then he looks again
    apply_way(npc, row, spot, &route);
    return Mend::done;
}
} // namespace

Module* planner_module()
{
    static Planner instance;
    return &instance;
}
} // namespace npci
