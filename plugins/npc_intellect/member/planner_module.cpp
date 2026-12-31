// Module "planner": the game side of the soldiers' own planning. At each decision it gathers what the soldier can
// know, lets his planner think 1 step and carries the answer out through the services of the other modules. It
// touches the game only through them. Without world data there is nothing to judge cover by, then it stands down.
#include "../actuation/actuation_api.hpp"
#include "../actuation/jolt_api.hpp"
#include "../comms/comms_api.hpp"
#include "../core/module.hpp"
#include "../debug/debug_api.hpp"
#include "../knowledge/knowledge_api.hpp"
#include "../ordnance/ordnance_api.hpp"
#include "../patrol/idle_api.hpp"
#include "../outfit/outfit_api.hpp"
#include "../plugin.hpp"
#include "../repertoire/repertoire_api.hpp"
#include "../squad/squad_api.hpp"
#include "../world/world_api.hpp"
#include "planner_book.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <set>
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

bool has_ride(const spatial::Route& route)
{
    return std::any_of(route.legs.begin(), route.legs.end(),
                       [](const spatial::Leg& leg) { return leg.end == spatial::LegEnd::ride; });
}

// What the game itself knows of an NPC's dodging and cowering: its counters, and the row of its type.
class TypeLimits
{
  public:
    // False: this build's bindings lack 1 of them, `missing` names it.
    bool load(const Build& build, std::string& missing)
    {
        const auto field = [&](const char* name, std::uint32_t size, std::uint32_t& out) {
            const Field* const known = build.field(name);
            const bool good = known && known->size == size;
            if (good)
                out = known->at;
            else if (missing.empty())
                missing = name;
            return good;
        };
        rows_ready_ = field("npc.settings_index", 4, index_);
        if (!build.global("ai_settings", rows_) || !build.size("ai_settings", stride_))
        {
            rows_ready_ = false;
            missing = "ai_settings";
        }
        cowers_ready_ = field("ai_settings.allow_cower", 1, allow_cower_);
        flees_ready_ = field("ai_settings.allow_flee", 1, allow_flee_);
        dodges_ready_ = field("ai_settings.dodge_period", 4, period_);
        dodges_ready_ = field("ai_settings.dodge_most", 4, most_) && dodges_ready_;
        dodges_ready_ = field("ai_settings.dodge_gap", 4, gap_) && dodges_ready_;
        dodges_ready_ = field("npc.dodge_count", 4, count_) && dodges_ready_;
        dodges_ready_ = field("npc.last_dodge", 4, last_) && dodges_ready_;
        dodges_ready_ = field("npc.dodge_period_start", 4, began_) && dodges_ready_;
        dodges_ready_ = field("npc.dodge_blocked", 1, blocked_) && dodges_ready_;
        return missing.empty();
    }

    void read_into(const Image& image, const void* npc, MemberFacts& out) const
    {
        const unsigned char* const row = row_of(image, npc);
        if (!row)
            return;
        out.can_cower = cowers_ready_ && read<unsigned char>(row, allow_cower_) != 0;
        out.can_flee = !flees_ready_ || read<unsigned char>(row, allow_flee_) != 0;
        if (!dodges_ready_)
            return;
        DodgeLimits& dodge = out.dodge;
        dodge.known = true;
        dodge.blocked = read<unsigned char>(npc, blocked_) != 0;
        dodge.most = read<float>(row, most_);
        dodge.period = read<float>(row, period_);
        dodge.gap = read<float>(row, gap_);
        dodge.count = read<int>(npc, count_);
        dodge.began = read<float>(npc, began_);
        dodge.last = read<float>(npc, last_);
    }

  private:
    const unsigned char* row_of(const Image& image, const void* npc) const
    {
        if (!rows_ready_ || !npc)
            return nullptr;
        const auto* const rows = read<const unsigned char*>(reinterpret_cast<const void*>(image.base + rows_), 0);
        const int index = read<int>(npc, index_);
        return rows && index >= 0 ? rows + static_cast<std::size_t>(index) * stride_ : nullptr;
    }

    bool rows_ready_ = false, cowers_ready_ = false, flees_ready_ = false, dodges_ready_ = false;
    std::uint32_t rows_ = 0, stride_ = 0, index_ = 0, allow_cower_ = 0, allow_flee_ = 0, period_ = 0, most_ = 0, gap_ = 0;
    std::uint32_t count_ = 0, last_ = 0, began_ = 0, blocked_ = 0;
};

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
        const Field* const chosen = host.build().field("schedule.id");
        const Field* const steps = host.build().field("npc.cover_steps");
        corners_known_ = chosen && chosen->size == sizeof(int) && steps && steps->size == sizeof(int);
        schedule_at_ = corners_known_ ? chosen->at : 0;
        steps_at_ = corners_known_ ? steps->at : 0;
        if (!corners_known_)
            plugin::warn("planner: the bindings lack schedule.id or npc.cover_steps, so a squad takes no turns at "
                         "corners");
        types_ = TypeLimits();
        if (std::string missing; !types_.load(host.build(), missing))
            plugin::warn("planner: the bindings lack %s, so soldiers do not dodge or cower", missing.c_str());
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
        riders_.clear();
        configured_ = false;
    }

    void configure(Host& host) override
    {
        read_answers(host); // of another file, so it may have changed alone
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
        dodge_calls_.clear();
        for (const auto& [name, threat] : game.dodge_conditions)
            if (const std::vector<int> bit = bits(host, {name}); !bit.empty())
                dodge_calls_.emplace_back(bit.front(), threat);
        no_ammo_ = bits(host, game.no_ammo_conditions);
        synced_ = schedules(host, game.synced_melee_schedules);
        flinches_ = schedules(host, game.flinch_schedules);
        std::vector<std::string> dodges;
        for (const DodgeRow& row : settings.moves.dodges)
            if (std::find(dodges.begin(), dodges.end(), row.schedule) == dodges.end())
                dodges.push_back(row.schedule);
        dodging_ = schedules(host, dodges);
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
        riders_.clear();
        told_blind_ = false;
    }

    void event(Host& host, const Event& event) override
    {
        book_->ears().hear(event);
        if (event.kind == "soldier.hurt_by")
        {
            if (const auto row = rows_.find(event.source); row != rows_.end())
            {
                row->second.wounds.push_back({std::string(event.text("part")), event.number("share")});
                // He shows it in this tick, not when his next decision is due.
                if (hands_)
                    hands_->think_at(event.source, host.time());
            }
        }
        else if (event.kind == "soldier.burns")
        {
            if (const auto row = rows_.find(event.source); row != rows_.end())
                row->second.burns_until = event.time + event.number("seconds");
        }
        else if (event.kind.starts_with("backup."))
            follow_call(event);
        else if (event.kind == "soldier.shoots_trap" && event.has_position)
        {
            if (const auto row = rows_.find(event.source); row != rows_.end())
            {
                row->second.trap = event.position;
                row->second.trap_until = event.time + event.number("seconds");
            }
        }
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
        if (!configured_ || !book_->game().steers || !hands_ || !hands_->manages(who) || !hands_->body(who, body) ||
            !body.alive)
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
        row.played = false;
        const MemberFacts facts = gather(who, row, body, snapshot, host.time());
        // Somebody else moves his body, or he gave himself up: he fights nobody.
        const bool passive = facts.held || facts.stood_down || facts.weapon_down || facts.unarmed;
        if (passive && !row.passive && squads_)
            for (const Token token : {Token::shoot, Token::reload})
                squads_->drop_token(who, token);
        row.passive = passive;
        if (!passive)
            choose_target(who, row);
        const MemberFaults before = book_->planner(who) ? book_->planner(who)->faults() : MemberFaults();
        const MemberAction action = book_->step(who, facts, *this);
        report(who, facts, before, action);
        hands_->set_finds_lane(who, action.finds_lane);
        carry_out(who, row, action, host.time());
        use_body(who, row, action, host.time());
        const bool may_fire = !passive && shape_fire(who, row, body, action, host.time());
        hold(who, row, action.hold_fire || !may_fire, host.time());
        tell_hold(who, row,
                  action.hold_fire ? action.hold_why : passive ? "out of action" : may_fire ? "" : "no turn to shoot",
                  host.time());
        if (!passive)
        {
            // What he does with his hands now is no moment to reload.
            if (!row.played && action.schedule.empty())
                reload(who, row, facts, host.time());
            watch(who, row, facts, host.time());
        }
        mind_rides(who, row);
        measure(row, facts);
        if (action.prepare || row.prepare_waits)
            prepare_later(who);
        sweep(who, row, host.time());
        // The clip of a burning man shows his hits.
        if (jolts_)
            jolts_->ready(who, !facts.burning && !facts.lacks.has(Mechanic::flinch));
    }

    // Who was hit after his decision of this tick: the same decision again, so the hit goes through the same order of
    // what may take his body, and the clip is in what the players are sent for this tick.
    void after_tick(Host& host, double) override
    {
        std::vector<Handle> hit;
        for (const auto& [who, row] : rows_)
            if (!row.wounds.empty())
                hit.push_back(who);
        for (const Handle who : hit)
            if (void* const npc = host.npc(who))
            {
                Snapshot snapshot;
                if (host.snapshot(npc, snapshot))
                    decision(host, npc, snapshot);
            }
        // Who takes no decisions any more has nothing to show.
        for (const Handle who : hit)
            if (const auto row = rows_.find(who); row != rows_.end())
                row->second.wounds.clear();
    }

    void* selected(Host& host, void* npc, void* record, int, const char*) override
    {
        return leaves_corner(host, npc, record);
    }

    bool selecting(void* npc) override
    {
        return answers_hits(npc);
    }

    bool veto_selector(void* npc, const char* selector) override
    {
        const std::vector<std::string>& names = book_->game().flinch_selectors;
        return selector && std::find(names.begin(), names.end(), selector) != names.end() && answers_hits(npc);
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
    bool has_activity(Handle npc, std::string_view activity) const override;
    bool can_use(Handle npc, std::string_view purpose, const Vec3& at, Handle target) const override;
    double react(Handle npc, double seconds) override
    {
        const double left = hands_ ? hands_->react(npc, seconds) : -1;
        return left < 0 ? seconds : left;
    }
    double play(Handle npc, const MoveClip& clip, const double* yaw, double travel) override;
    void end_clip(Handle npc) override
    {
        if (hands_)
            hands_->clear_clip(npc, MoveClip().action);
    }
    bool clear_way(Handle npc, const Vec3& to) const override;
    Mend way_to(Handle npc, const Vec3& place, SpotChoice& out) override;
    double ridden_ago(Handle npc, Handle line) const override;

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
        bool displaced = false; // by an order of somebody else
        bool needs_turn = true;
        double budget = 0; // seconds in the open the order allows, 0: his own
        std::uint64_t reserved = 0;
        bool holds_cover = false;
        bool held_fire = false;
        std::string_view held_why; // as last told
        std::string rate;

        Handle target = kNoHandle; // of his squad, else the game's
        bool target_visible = false;
        bool in_arms_reach = false;
        bool aims_at_place = false;
        Vec3 trap; // of his own, to be shot until then
        double trap_until = 0;
        CornerStep corner = CornerStep::none;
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

        // His body.
        std::vector<Wound> wounds; // since the last step
        double burns_until = 0;
        double calls_until = 0;
        bool fires_on_call = false;
        bool ride_failed = false;
        bool played = false;  // a clip began in this step, his legs are stopped already
        bool passive = false;
        bool synced_melee = false; // the game was told that he may
        bool on_foot = false;      // his ways were searched without ziplines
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
    static std::set<int> schedules(Host& host, const std::vector<std::string>& names)
    {
        std::set<int> out;
        for (const std::string& name : names)
            if (const int id = host.build().schedule(name); id >= 0)
                out.insert(id);
            else
                plugin::warn("%s: the game has no schedule %s", kFile, name.c_str());
        return out;
    }
    // What each weakness of an opponent is answered with stands in the rows of the knowledge.
    void read_answers(Host& host)
    {
        answers_.clear();
        Value rows;
        if (!host.setting("knowledge.json", "/vulnerabilities/rows", rows))
            return;
        for (const Value& row : rows.list)
            if (const Value* const answers = row.get("answers"))
                for (const Value& answer : answers->list)
                    answers_[std::string(row.text_or("id", ""))].push_back(answer.text);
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
            for (const char* const name : {"open_dwell", "lane_fire", "reserved_use", "reaction_s",
                                           "exposed_s", "shot_from_cover"})
                debug->declare(name);
        debug_ = debug;
        comms_ = service_of<CommsApi>(host, "comms");
        ordnance_ = service_of<Ordnance>(host, "ordnance");
        outfits_ = service_of<Outfits>(host, "outfit");
        repertoire_ = service_of<Repertoire>(host, "repertoire");
        jolts_ = service_of<Jolts>(host, "jolts");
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
    bool watched(Handle who, const std::vector<Contact>& contacts, double now, Handle except = kNoHandle) const;
    void add_body(Handle who, Row& row, const Snapshot& snapshot, const std::vector<Contact>& contacts,
                  const MemberView& view, MemberFacts& out) const;
    void add_openings(const Row& row, const std::vector<Contact>& contacts, SquadId squad, MemberFacts& out) const;
    bool friend_near(Handle who, const Row& row) const;
    void follow_call(const Event& event);
    void use_body(Handle who, Row& row, const MemberAction& action, double now);
    void mind_rides(Handle who, Row& row);
    bool on_foot(Handle who) const;
    Walker walker(Handle who, const Row& row) const;
    bool cover_fire(Handle who, double now) const;
    static void set_limit(const spatial::Route& route, SpotChoice& spot);
    void add_dangers(const Row& row, double now, std::vector<DangerFact>& out) const;
    void add_melee(const Row& row, const BodyFacts& body, const std::vector<Contact>& contacts,
                   MemberFacts& out) const;
    void report(Handle who, const MemberFacts& facts, const MemberFaults& before, const MemberAction& action);
    void carry_out(Handle who, Row& row, const MemberAction& action, double now);
    void hold(Handle who, Row& row, bool on, double now);
    void tell_hold(Handle who, Row& row, std::string_view why, double now) const;
    void leave_spot(Handle who, Row& row);
    void* leaves_corner(Host& host, void* npc, void* record);
    bool shape_fire(Handle who, Row& row, const BodyFacts& body, const MemberAction& action, double now);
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
    SearchLimits answered() const;
    SearchPorts ports(Handle npc);
    void find_spots(Handle npc, Row& row, SpotSearch& search, std::vector<std::uint64_t>& ways) const;
    void sweep(Handle who, Row& row, double now);
    void apply_way(Handle npc, Row& row, SpotChoice& spot, const spatial::Route* route) const;
    void find_lanes(Handle npc, const Row& row, SpotChoice& spot) const;
    void add_open_ground(const Row& row, const Walker& walker, std::vector<SpotChoice>& out) const;

    // Whether the "hit" rows have a clip his model can play, so that no hit goes without a reaction.
    bool answers_hits(const void* npc) const
    {
        if (!configured_ || !hands_ || !world_ || !world_->ready() || book_->game().flinch_selectors.empty())
            return false;
        const Handle who = read<Handle>(npc, handle_at_);
        if (!rows_.count(who) || !hands_->manages(who) || hands_->lacks(who).has(Mechanic::flinch))
            return false;
        const std::vector<FlinchRow>& rows = book_->settings().moves.flinches;
        return std::any_of(rows.begin(), rows.end(), [&](const FlinchRow& row) {
            return row.cause == FlinchCause::hit &&
                   std::any_of(row.clips.begin(), row.clips.end(), [&](const MoveClip& clip) {
                       return clip.kind == ClipKind::sequence && hands_->sequence_seconds(who, clip.name) > 0;
                   });
        });
    }

    Host* host_ = nullptr;
    std::unique_ptr<MemberBook> book_;
    std::map<Handle, Row> rows_;
    std::uint32_t handle_at_ = 0;
    std::uint32_t schedule_at_ = 0, steps_at_ = 0; // of a schedule, and of an NPC: steps out he has left
    bool corners_known_ = false;                   // both of them
    std::vector<int> near_miss_, hit_;
    std::vector<std::pair<int, std::string>> condition_says_; // number of the condition, event
    std::map<int, std::string> schedule_says_;                // id of the schedule, event
    std::vector<std::pair<int, std::string>> dodge_calls_;    // number of the condition, kind of threat
    std::vector<int> no_ammo_;
    std::set<int> synced_, flinches_, dodging_;
    std::map<std::string, std::vector<std::string>, std::less<>> answers_; // by kind of vulnerability
    std::map<Handle, std::map<Handle, double>> riders_; // by line: who took it and when
    TypeLimits types_;
    std::set<std::string> told_; // what was logged once
    bool configured_ = false;
    bool told_blind_ = false;
    bool told_no_reload_ = false;
    Actuation* hands_ = nullptr;
    WorldApi* world_ = nullptr;
    SquadService* squads_ = nullptr;
    Knowledge* knowledge_ = nullptr;
    Debug* debug_ = nullptr;
    CommsApi* comms_ = nullptr;
    Ordnance* ordnance_ = nullptr;
    Outfits* outfits_ = nullptr;
    Repertoire* repertoire_ = nullptr;
    Jolts* jolts_ = nullptr;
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
            planner->cancel_order(kSquadOrder);
        book_->ears().settle(who);
        row.order = 0;
        row.order_runs = row.displaced = false;
        row.needs_turn = true;
        row.budget = 0;
        return;
    }
    const bool others = planner->has_order() && planner->order().by != kSquadOrder;
    if (given.id == row.order)
    {
        // Somebody else sent him in between. When that is over he takes the squad's order up again.
        row.displaced = row.order_runs && (row.displaced || others);
        if (!row.displaced || planner->has_order())
            return;
    }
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
    order.by = kSquadOrder;
    order.goal = given.position;
    order.has_goal = given.has_position;
    order.target = given.target;
    order.priority = given.priority;
    order.issued = given.issued;
    order.expires = given.expires;
    if (!book_->order(who, order))
        return; // tried again as long as the squad wants it
    // The squad hands an order out after he heard it and thought about it. He does not wait a second time.
    planner->timers().order = now;
    row.order = given.id;
    row.order_runs = true;
    row.displaced = false;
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
        (steps_out(body.corner) || distance(body.origin, spot.position) <= reach || distance(body.origin, spot.fire_from) <= reach))
    {
        Handle by = kNoHandle;
        return world_->test_cover(who, spot, row.threats, by) == spatial::CoverState::good;
    }
    const auto stance = body.stance == Stance::crouched ? spatial::Stance::crouched : spatial::Stance::standing;
    return world_->exposure(body.origin, stance, row.threats).hittable <= 1 - book_->settings().least_protection;
}

bool Planner::watched(Handle who, const std::vector<Contact>& contacts, double now, Handle except) const
{
    const SquadId squad = squad_of(who);
    const std::vector<Handle> mates = squad == kNoSquad ? std::vector<Handle>() : squads_->members(squad);
    for (const Contact& contact : contacts)
    {
        if (!contact.visible || (except != kNoHandle && contact.who == except))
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

// A squad's call for help begins and ends with events. Its end may name the squad alone.
void Planner::follow_call(const Event& event)
{
    if (event.kind == "backup.call_started")
    {
        if (const auto row = rows_.find(event.source); row != rows_.end())
        {
            const double seconds = event.number("seconds");
            row->second.calls_until = seconds > 0 ? event.time + seconds : std::numeric_limits<double>::infinity();
            row->second.fires_on_call = event.number("fires") > 0;
        }
        return;
    }
    if (event.kind != "backup.call_cut" && event.kind != "backup.granted" && event.kind != "backup.refused")
        return;
    for (auto& [who, row] : rows_)
        if (row.calls_until > 0 && (who == event.source || (event.squad != kNoSquad && squad_of(who) == event.squad)))
            row.calls_until = 0;
}

bool Planner::friend_near(Handle who, const Row& row) const
{
    const SquadId own = squad_of(who);
    return std::any_of(rows_.begin(), rows_.end(), [&](const auto& other) {
        BodyFacts body;
        return other.first != who && other.second.team == row.team &&
               (own == kNoSquad || squad_of(other.first) != own) &&
               distance(other.second.origin, row.origin) <= book_->game().friend_near &&
               !hands_->stood_down(other.first) && hands_->body(other.first, body) && body.alive;
    });
}

void Planner::add_openings(const Row& row, const std::vector<Contact>& contacts, SquadId squad,
                           MemberFacts& out) const
{
    if (!knowledge_ || row.target == kNoHandle || squad == kNoSquad)
        return;
    const auto seen = std::find_if(contacts.begin(), contacts.end(),
                                   [&](const Contact& at) { return at.who == row.target; });
    const auto known = std::find_if(row.threats.begin(), row.threats.end(),
                                    [&](const Threat& at) { return at.who == row.target; });
    if (seen == contacts.end() && known == row.threats.end())
        return; // easy to hurt, but nobody knows where
    for (const Vulnerability& weak : knowledge_->vulnerabilities(row.target, squad))
    {
        const auto answers = answers_.find(weak.kind);
        if (answers == answers_.end())
            continue;
        Opening opening;
        opening.who = row.target;
        opening.kind = weak.kind;
        opening.answers = answers->second;
        opening.worth = weak.strength * weak.confidence;
        opening.until = weak.until;
        opening.at = seen != contacts.end() ? seen->position : known->position;
        out.openings.push_back(std::move(opening));
    }
}

// What his body can do now and what was done to it.
void Planner::add_body(Handle who, Row& row, const Snapshot& snapshot, const std::vector<Contact>& contacts,
                       const MemberView& view, MemberFacts& out) const
{
    out.facing = heading(row.aim);
    out.out_of_ammo = any(snapshot, no_ammo_);
    for (const auto& [bit, threat] : dodge_calls_)
        if (holds(snapshot.conditions, bit))
            out.dodge_calls.push_back(threat);
    types_.read_into(host_->image(), host_->npc(who), out);
    if (knowledge_ && !knowledge_->disoriented(who, out.daze_until, out.daze))
        out.daze = out.daze_until = 0;
    out.flees = !view.effect.may_attack;
    out.desperate = view.morale == MoraleState::last_survivor && view.effect.may_attack;
    out.morale = morale_name(view.morale);
    out.melee_npc = out.melee_threat != kNoHandle && host_->npc(out.melee_threat);
    out.in_synced_melee = synced_.count(snapshot.schedule) != 0;
    out.flinches = flinches_.count(snapshot.schedule) != 0;
    out.sees_target = row.target_visible;
    out.others_watch = watched(who, contacts, out.now, row.target);
    add_openings(row, contacts, view.squad, out);
    const auto trait = [&](std::string_view name, double fallback) {
        return outfits_ ? outfits_->trait(who, name, fallback) : fallback;
    };
    const auto& others = book_->game().trait_fallback;
    const auto common = [&](std::string_view name, double fallback) {
        const auto row_of = others.find(name);
        return row_of == others.end() ? fallback : row_of->second;
    };
    const bool in_squad = view.squad != kNoSquad;
    out.mobility = trait("mobility", common("mobility", out.mobility));
    out.footing = trait("footing", common("footing", out.footing));
    out.panic_resistance =
        trait("panic_resistance",
              in_squad ? view.traits.panic_resistance : common("panic_resistance", out.panic_resistance));
    out.yields = trait("surrender", in_squad ? view.traits.surrender : common("surrender", out.yields));
    out.lacks = hands_->lacks(who);
    out.can_cower = out.can_cower && !out.lacks.has(Mechanic::cower);
    if (out.lacks.has(Mechanic::daze))
        out.daze = out.daze_until = 0;
    if (out.lacks.has(Mechanic::surrender))
        out.yields = 0;
    out.wounds = std::exchange(row.wounds, {});
    out.burning = out.now < row.burns_until;
    out.stood_down = hands_->stood_down(who);
    out.unarmed = hands_->unarmed(who);
    // Without a weapon all he can do is keep out of it.
    out.flees = out.flees || out.unarmed;
    DroppedWeapon weapon;
    out.weapon_down = hands_->weapon_dropped(who, weapon);
    out.weapon_known = weapon.known;
    out.weapon_gone = weapon.gone;
    out.weapon_at = weapon.at;
    BodyFacts body;
    out.crouched = hands_->body(who, body) && body.stance == Stance::crouched;
    // Who is down is out of action by himself, also while nobody plays a clip with him.
    out.down = hands_->downed(who);
    out.held = book_->body_taken(who) || out.down;
    out.seen = std::any_of(contacts.begin(), contacts.end(), [](const Contact& at) { return at.visible; });
    out.friend_near = out.stood_down && friend_near(who, row);
    out.riding = hands_->riding(who);
    out.ride_failed = std::exchange(row.ride_failed, false);
    out.calls_until = row.calls_until;
    out.fires_on_call = row.fires_on_call;
    const Pastime* const pastime = service_of<Pastime>(*host_, "idle");
    const bool strolls = out.relaxed && pastime && pastime->walks(who);
    // The game also keeps such a schedule while he only stands and fires, so it does not keep a hit from showing.
    out.busy = out.busy || strolls || out.riding || dodging_.count(snapshot.schedule) != 0;
    out.taken = !hands_->may_react(who);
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
    if (world_)
        out.body_height = static_cast<double>(world_->body().height);
    out.relaxed = alert == AlertLevel::relaxed && row.threats.empty() && body.enemy == kNoHandle;
    row.corner = body.corner;
    out.steps_out = steps_out(body.corner);
    out.in_cover = out.relaxed || covered(who, row, body);
    out.speed = length(Vec3{body.velocity.x, body.velocity.y, 0});
    // The clip of a step out moves him, not his legs.
    out.moving = out.speed > book_->game().settled_speed && !out.steps_out;
    out.busy = body.traversing || body.scripted || body.throwing;
    // Turns are for what the squad does together, not for what somebody else sends him to do.
    const MemberPlanner* const mind = book_->planner(who);
    const bool errand = mind && mind->has_order() && mind->order().by != kSquadOrder;
    out.can_go = squad_of(who) == kNoSquad || !row.needs_turn || errand || squads_->has_token(who, Token::move);
    out.threat_watching = watched(who, contacts, now);
    out.cover_fire = row.threats.empty() || cover_fire(who, now);
    const LegState leg = hands_->leg(who);
    // While he still shows what he will do, the state is that of the leg before.
    out.leg_failed = !row.leg_waits && (leg == LegState::failed || row.ground_lost);
    out.leg_arrived = !row.leg_waits && !out.leg_failed && leg == LegState::arrived;
    row.ground_lost = false;
    out.has_threat = nearest_threat(row.origin, row.threats, &out.threat_at) >= 0;
    const LaneState lane = hands_->lane(who);
    out.lane_blocked = lane.blocked;
    out.lane_stays = lane.stays;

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
    add_body(who, row, snapshot, contacts, view, out);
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
        if (action.order_done && row.order_runs && action.order_by == kSquadOrder)
        {
            squads_->order_done(who, row.order, action.order_success, action.order_reason);
            row.order_runs = false;
        }
    }
    if (action.stop)
    {
        row.leg_waits = false;
        end_way(who, row);
        if (!row.played) // else his legs stopped for the clip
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
        leg.face = action.face == "enemy"  ? LegFace::enemy
                   : action.face == "path" ? LegFace::path
                                           : LegFace::automatic;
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

// What he does with his body besides walking.
void Planner::use_body(Handle who, Row& row, const MemberAction& action, double now)
{
    std::string error;
    const auto once = [&](const std::string& what) {
        if (told_.insert(what).second)
            plugin::warn("planner: %s", what.c_str());
    };
    if (action.synced_melee != row.synced_melee)
    {
        row.synced_melee = action.synced_melee;
        hands_->allow_synced_melee(who, action.synced_melee);
    }
    if (action.stand_down && !hands_->stand_down(who, true, error))
        once("a soldier cannot give himself up: " + error);
    if (action.drop_weapon && !hands_->drop_weapon(who, error))
        once("a soldier who was hit does not drop his weapon: " + error);
    if (action.take_up_weapon && !hands_->take_up_weapon(who, error))
        once("a soldier cannot take up his weapon: " + error);
    if (action.disable && !hands_->disable(who, error))
        once("a soldier who was hit in the legs cannot be disabled: " + error);
    if (action.rearm && !hands_->stand_down(who, false, error))
        once("a soldier cannot take up arms again: " + error);
    if (action.no_clip)
        once("a soldier does not give himself up, his model has none of the clips of member.json for it");
    if (action.ride)
    {
        row.leg_waits = false;
        end_way(who, row);
        const RideRequest ride{action.ride_step.line, action.ride_step.on, action.ride_step.off, action.ride_fires};
        row.ride_failed = !hands_->ride(who, ride, error);
        if (row.ride_failed)
            once("a soldier cannot take a zipline: " + error);
        else
            riders_[ride.line][who] = now;
    }
    if (!action.schedule.empty())
    {
        if (const MemberPlanner* const planner = book_->planner(who); planner && planner->under_way())
        {
            row.leg_waits = false;
            hands_->stop_leg(who);
        }
        if (hands_->choose_schedule(who, action.schedule))
            hands_->reselect(who);
        else
            once("the game has no schedule " + action.schedule);
    }
    if (action.melee != kNoHandle)
        hands_->melee(who, action.melee);
    if (!action.purpose.empty() && ordnance_ &&
        !ordnance_->use({who, action.purpose, action.ordnance_at, action.ordnance_target}, error))
        once("nothing was used for " + action.purpose + ": " + error);
}

bool Planner::has_activity(Handle npc, std::string_view activity) const
{
    return hands_ && hands_->has_activity(npc, activity);
}

bool Planner::can_use(Handle npc, std::string_view purpose, const Vec3& at, Handle target) const
{
    std::string kind;
    return ordnance_ && ordnance_->can({npc, std::string(purpose), at, target}, kind);
}

double Planner::play(Handle npc, const MoveClip& clip, const double* yaw, double travel)
{
    const auto row = rows_.find(npc);
    if (row == rows_.end() || !hands_)
        return 0;
    ClipPick pick;
    std::string error;
    double seconds = 0;
    if (clip.kind == ClipKind::use)
    {
        // The player at this machine sees it with the next picture, or has seen it when his shot landed. The server's
        // clip would be a second jolt 0.1 s later. It is for the others, who see his body react when it does.
        if (jolts_ && clip.name == jolts_->use() && (row->second.played || jolts_->alone()))
            if (const double shown = jolts_->show(npc); shown > 0)
                return shown;
        ClipAsk ask;
        ask.use = clip.name;
        ask.npc = npc;
        ask.travel = travel;
        ask.action = clip.action;
        if (yaw)
        {
            const double turn = *yaw * 3.14159265358979323846 / 180;
            ask.toward = {static_cast<float>(std::cos(turn)), static_cast<float>(std::sin(turn)), 0};
            ask.has_toward = true;
        }
        if (!repertoire_ || !repertoire_->pick(ask, pick, error))
            return 0;
        pick.holds = clip.holds;
        pick.action = clip.action;
        seconds = pick.seconds;
    }
    else if (clip.kind == ClipKind::sequence)
        seconds = hands_->soldiers_clips(npc, clip.name) ? hands_->sequence_seconds(npc, clip.name) : 0;
    else if (hands_->has_activity(npc, clip.name))
        seconds = 1; // the game tells its length when it begins
    if (seconds <= 0)
        return 0;
    // A leg would take his body back in the middle of it.
    const MemberPlanner* const planner = book_->planner(npc);
    const bool over = clip.kind == ClipKind::use && pick.layer; // then nothing he does is cut short
    const bool walks = !over && planner && planner->under_way() && !row->second.leg_waits;
    if (walks)
        hands_->stop_leg(npc);
    const bool begun = clip.kind == ClipKind::use        ? repertoire_->play(pick, error)
                       : clip.kind == ClipKind::activity ? hands_->play_activity(npc, clip.name, seconds, clip.action)
                                                         : hands_->play_sequence(npc, clip.name, yaw, clip.holds,
                                                                                  clip.action);
    if (!begun)
    {
        if (walks)
            send_leg(npc, row->second);
        return 0;
    }
    if (!over)
    {
        row->second.played = true;
        row->second.leg_waits = false;
    }
    return clip.until_s > 0 ? std::min(clip.until_s, seconds) : seconds;
}

bool Planner::clear_way(Handle npc, const Vec3& to) const
{
    const auto row = rows_.find(npc);
    return row != rows_.end() && world_->walk_clear(row->second.origin, to);
}

double Planner::ridden_ago(Handle npc, Handle line) const
{
    double out = std::numeric_limits<double>::infinity();
    if (const auto riders = riders_.find(line); riders != riders_.end())
        for (const auto& [who, at] : riders->second)
            if (who != npc)
                out = std::min(out, book_->now() - at);
    return out;
}

bool Planner::on_foot(Handle who) const
{
    const MemberPlanner* const planner = book_->planner(who);
    return planner && planner->walks_only(book_->now());
}

Walker Planner::walker(Handle who, const Row& row) const
{
    Walker out{who, row.origin, 0};
    out.rides = on_foot(who) ? 0 : static_cast<float>(book_->settings().moves.rides.cost);
    return out;
}

// He may no longer ride: what was searched with ziplines is asked for again without them.
void Planner::mind_rides(Handle who, Row& row)
{
    const bool foot = on_foot(who);
    if (SpotSearches* const searches = book_->searches(who); foot && !row.on_foot && searches)
        searches->clear([this](std::uint64_t ticket) { world_->drop_search(ticket); });
    row.on_foot = foot;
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
    book_->set_fire_held(who, on);
}

// On a change only. Empty: he may fire.
void Planner::tell_hold(Handle who, Row& row, std::string_view why, double now) const
{
    if (why == row.held_why || !host_->kernel().wanted("member.holds_fire"))
        return;
    row.held_why = why;
    Event event;
    event.kind = "member.holds_fire";
    event.time = now;
    event.source = who;
    event.set("reason", why);
    host_->kernel().publish(std::move(event));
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
    if (outfits_)
    {
        skill.accuracy_scale *= outfits_->trait(who, "accuracy", 1);
        skill.reaction_scale *= outfits_->trait(who, "reaction", 1);
    }
    hands_->set_skill(who, skill);
}

// False: he has no leave to shoot now.
bool Planner::shape_fire(Handle who, Row& row, const BodyFacts& body, const MemberAction& action, double now)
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
    fire.lane_blocked = hands_->lane(who).blocked;
    double stress = std::max(planner->pressure(), action.stress);
    MemberView view;
    std::string rate = !action.rate.empty()   ? action.rate
                       : planner->has_order() ? planner->order().rate_of_fire
                                              : std::string();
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
        // A cease fire of his squad counts more than a chance he sees.
        // Between his turns in the cover fire he shoots as himself at an enemy he sees.
        const bool waits_for_turn = slot.begin > now;
        if (slot.end > now && !(waits_for_turn && fire.target && fire.visible) &&
            (action.rate.empty() || slot.mode == FireMode::hold))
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

    // He stepped out because it was his turn, and keeps it until he is back, whatever hides his opponent meanwhile.
    const bool is_out_now = is_out(row.corner);
    if (is_out_now && !fire.suppressing)
    {
        fire.visible = true;
        fire.burst_over = false;
    }
    fire.has_trap = now < row.trap_until && rate != "hold";
    fire.trap = row.trap;
    fire.trap_until = row.trap_until;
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
    return !plan.want_token || squads_->take_token(who, Token::shoot, row.target) || is_out_now;
}

// The game wants him out from behind his corner. Without leave to shoot he would only stand in the open, so he waits
// behind it. A grenade of the game's own idea needs what every other grenade needs.
void* Planner::leaves_corner(Host& host, void* npc, void* record)
{
    if (!configured_ || !hands_ || !record || !corners_known_)
        return record;
    const CornerStep step = hands_->corner_step(read<int>(record, schedule_at_));
    if (step != CornerStep::out && step != CornerStep::throws)
        return record;
    const Handle who = read<Handle>(npc, handle_at_);
    const auto found = rows_.find(who);
    if (found == rows_.end())
        return record;
    const Row& row = found->second;
    const auto instead = [&](CornerStep other) {
        const int number = hands_->corner_instead(who, other);
        return number < 0 ? nullptr : host.schedule_record(npc, number);
    };
    bool may = !row.passive && !row.held_fire && row.rate != "hold";
    if (may && squads_ && squad_of(who) != kNoSquad)
    {
        const FireSlot slot = squads_->fire_slot(who);
        const double now = host.time();
        const bool covers = (slot.mode == FireMode::sustain || slot.mode == FireMode::opening) && slot.begin <= now &&
                            now < slot.end;
        may = covers || squads_->take_token(who, Token::shoot, row.target);
    }
    if (!may)
    {
        void* const waits = instead(CornerStep::inside);
        if (!waits)
            return record;
        // The game counted a step he does not take.
        write(npc, steps_at_, read<int>(npc, steps_at_) + 1);
        return waits;
    }
    std::string why;
    if (step == CornerStep::throws && ordnance_ && !ordnance_->ready(who, std::string(), why))
        if (void* const shoots = instead(CornerStep::out))
            return shoots;
    return record;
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
    // Behind a corner the game reloads by itself, as a part of waiting there.
    if (row.corner != CornerStep::none)
        return;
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
    spot.friend_in_lane =
        row.target_visible && hands_->friend_in_lane(npc, spot.has_fire_from ? spot.fire_from : spot.position);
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

// For the 1 way he needs. Among many spots one whose way takes long to find is passed over; here "not found yet"
// would be taken for "there is none". The search always ends, and is dropped when he stops asking for it.
SearchLimits Planner::answered() const
{
    SearchLimits out = limits();
    out.wait_s = 0;
    return out;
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
        ask.walker = walker(npc, row);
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
    spot.rides.clear();
    spot.has_limit = false;
    spot.way_known = route != nullptr;
    spot.way_from = row.origin;
    if (route)
    {
        for (const spatial::Leg& leg : route->legs)
        {
            if (leg.end == spatial::LegEnd::ride)
                spot.rides.push_back({spot.steps.size(), leg.line, leg.on, leg.off, leg.exposed_seconds > 0});
            spot.steps.push_back(leg.goal);
        }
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
        spot.dead_ground = true;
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
    const Walker who = walker(npc, row);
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
         world_->cover(who, query, static_cast<std::size_t>(game.cover_wanted)).best)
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
        add_open_ground(row, who, out);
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
    else if (spot.way_known && !spot.steps.empty() && !(on_foot(npc) && !spot.rides.empty()) &&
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
    if (found == rows_.end() || !searches || !found->second.route.found)
        return Mend::none;
    Row& row = found->second;
    mind_rides(npc, row);
    // A line he may not take is as good as ground that is gone.
    const bool no_line = row.on_foot && has_ride(row.route);
    if (!no_line && world_->route_intact(row.route))
        return Mend::none;
    const SpotSearch* const search =
        searches->look(spot.position, spot.id, row.origin, book_->now(), answered(), ports(npc));
    if (!search)
        return Mend::waiting;
    if (search->routes.empty() || search->routes.begin()->second.legs.empty() ||
        (row.on_foot && has_ride(search->routes.begin()->second)))
        return Mend::none;
    const spatial::Route& route = search->routes.begin()->second;
    if (!world_->route_intact(route))
        return Mend::waiting; // found before the ground changed. It gets too old soon, then he looks again
    apply_way(npc, row, spot, &route);
    return Mend::done;
}

Mend Planner::way_to(Handle npc, const Vec3& place, SpotChoice& out)
{
    const auto found = rows_.find(npc);
    SpotSearches* const searches = book_->searches(npc);
    if (found == rows_.end() || !searches)
        return Mend::none;
    Row& row = found->second;
    const std::uint64_t id = id_of_place(place);
    const SpotSearch* const search =
        searches->look(place, id, row.origin, book_->now(), answered(), ports(npc));
    if (!search)
        return Mend::waiting;
    if (search->routes.empty() || search->routes.begin()->second.legs.empty())
        return Mend::none;
    out = SpotChoice();
    out.id = id;
    out.position = place;
    apply_way(npc, row, out, &search->routes.begin()->second);
    return Mend::done;
}
} // namespace

Module* planner_module()
{
    static Planner instance;
    return &instance;
}
} // namespace npci
