#include "planner_book.hpp"

#include <cstdlib>
#include <functional>
#include <iterator>
#include <tuple>
#include <utility>

#include "../actuation/number_fields.hpp"

namespace npci
{
namespace
{
constexpr char kModule[] = "planner";

bool read_names(const Json& object, const char* name, std::vector<std::string>& out, Problems& problems)
{
    const auto found = object.FindMember(name);
    if (found == object.MemberEnd() || !found->value.IsArray())
    {
        problems.push_back(std::string("member.game: \"") + name + "\" is not a list of names");
        return false;
    }
    for (const Json& item : found->value.GetArray())
    {
        if (!item.IsString())
        {
            problems.push_back(std::string("member.game: \"") + name + "\" holds something that is no name");
            return false;
        }
        out.emplace_back(item.GetString(), item.GetStringLength());
    }
    return true;
}
} // namespace

bool read_planner_game(std::string_view text_in, PlannerGame& out, Problems& problems)
{
    rapidjson::Document document;
    if (!open_settings(text_in, "npc-intellect-member-v1", document, problems))
        return false;
    const auto found = document.FindMember("game");
    if (found == document.MemberEnd() || !found->value.IsObject())
    {
        problems.push_back("member: \"game\" is missing");
        return false;
    }
    const Json& object = found->value;
    PlannerGame read;
    bool good = read_numbers(object,
                             {{"cover_radius", &read.cover_radius, NumberRule::above_zero},
                              {"spot_spacing", &read.spot_spacing},
                              {"settled_speed", &read.settled_speed},
                              {"suppressed_gain", &read.suppressed_gain},
                              {"danger_notice_s", &read.danger_notice_s},
                              {"compromised_mark_s", &read.compromised_mark_s},
                              {"melee_ahead_s", &read.melee_ahead_s},
                              {"open_dash_s", &read.open_dash_s, NumberRule::above_zero},
                              {"hold_steps", &read.hold_steps, NumberRule::above_zero},
                              {"watch_s", &read.watch_s, NumberRule::above_zero},
                              {"suppress_radius", &read.suppress_radius},
                              {"lane_half_width", &read.lane_half_width},
                              {"reload_wait_s", &read.reload_wait_s, NumberRule::above_zero},
                              {"search_wait_s", &read.search_wait_s, NumberRule::above_zero},
                              {"search_keep_s", &read.search_keep_s},
                              {"push_speed", &read.push_speed, NumberRule::above_zero},
                              {"push_angle", &read.push_angle, NumberRule::above_zero},
                              {"push_again_s", &read.push_again_s, NumberRule::above_zero},
                              {"friend_near", &read.friend_near}},
                             {"about", "comments", "cover_wanted", "near_miss_conditions", "hit_conditions",
                              "reload_schedule", "condition_says", "schedule_says", "dodge_conditions",
                              "no_ammo_conditions", "synced_melee_schedules", "flinch_schedules", "flinch_selectors", "trait_fallback", "steers"},
                             "member.game", problems);
    if (const auto name = object.FindMember("reload_schedule"); name != object.MemberEnd() && name->value.IsString())
        read.reload_schedule = name->value.GetString();
    else
    {
        problems.push_back("member.game: \"reload_schedule\" is no text");
        good = false;
    }
    if (const auto steers = object.FindMember("steers"); steers != object.MemberEnd() && steers->value.IsBool())
        read.steers = steers->value.GetBool();
    else
    {
        problems.push_back("member.game: \"steers\" is not true or false");
        good = false;
    }
    // 0 asks for every spot there is.
    if (!integer(object, "cover_wanted", read.cover_wanted) || read.cover_wanted < 0)
    {
        problems.push_back("member.game: \"cover_wanted\" is not a whole number of 0 or more");
        good = false;
    }
    good = read_names(object, "near_miss_conditions", read.near_miss_conditions, problems) && good;
    good = read_names(object, "hit_conditions", read.hit_conditions, problems) && good;
    good = read_names(object, "no_ammo_conditions", read.no_ammo_conditions, problems) && good;
    good = read_names(object, "synced_melee_schedules", read.synced_melee_schedules, problems) && good;
    good = read_names(object, "flinch_schedules", read.flinch_schedules, problems) && good;
    good = read_names(object, "flinch_selectors", read.flinch_selectors, problems) && good;
    if (const auto traits = object.FindMember("trait_fallback");
        traits != object.MemberEnd() && traits->value.IsObject())
    {
        for (auto row = traits->value.MemberBegin(); row != traits->value.MemberEnd(); ++row)
            if (row->value.IsNumber())
                read.trait_fallback[row->name.GetString()] = row->value.GetDouble();
            else
            {
                problems.push_back(std::string("member.game.trait_fallback: \"") + row->name.GetString() +
                                   "\" is no number");
                good = false;
            }
    }
    else
    {
        problems.push_back("member.game: \"trait_fallback\" is not a table");
        good = false;
    }
    for (const auto& [name, says] : {std::pair("condition_says", &read.condition_says),
                                     std::pair("schedule_says", &read.schedule_says),
                                     std::pair("dodge_conditions", &read.dodge_conditions)})
    {
        const auto table = object.FindMember(name);
        if (table == object.MemberEnd() || !table->value.IsObject())
        {
            problems.push_back(std::string("member.game: \"") + name + "\" is not a table");
            good = false;
            continue;
        }
        for (auto row = table->value.MemberBegin(); row != table->value.MemberEnd(); ++row)
            if (row->value.IsString())
                (*says)[row->name.GetString()] = row->value.GetString();
    }
    if (good)
        out = std::move(read);
    return good;
}

void MemberBook::tell(Handle npc, const MemberNews& news)
{
    Event event;
    event.kind = news.kind;
    event.time = kernel_.now();
    event.source = npc;
    event.subject = news.subject;
    event.at(news.position);
    // The place is that of the news, not of whom it is about.
    if (news.subject != kNoHandle)
        event.set("target", static_cast<double>(news.subject));
    if (!news.reason.empty())
        event.set("reason", std::string_view(news.reason));
    if (!news.grenade.empty())
        event.set("grenade_kind", std::string_view(news.grenade));
    for (const auto& [name, value] : news.texts)
        event.set(name, std::string_view(value));
    if (news.seconds > 0)
        event.set("seconds", news.seconds);
    kernel_.publish(std::move(event));
}

void MemberBook::tell(Handle npc, std::string_view kind, std::string_view reason, const Vec3& where, Handle subject)
{
    Event event;
    event.kind = std::string(kind);
    event.time = kernel_.now();
    event.source = npc;
    event.subject = subject;
    event.at(where);
    if (!reason.empty())
        event.set("reason", reason);
    kernel_.publish(std::move(event));
}

MemberAction MemberBook::step(Handle npc, const MemberFacts& facts, PlannerWorld& world)
{
    auto row = rows_.find(npc);
    if (row == rows_.end())
        row = rows_.emplace(npc, Row(MemberPlanner(npc, kernel_.stream("member", npc).next()))).first;
    MemberPlanner& planner = row->second.planner;
    row->second.facts = facts;
    const MemberFaults before = planner.faults();
    MemberAction out = planner.step(facts, world, settings_);
    const MemberFaults& after = planner.faults();
    for (const auto& [name, was, is] : {std::tuple("open_dwell", before.open_dwell, after.open_dwell),
                                        std::tuple("lane_fire", before.lane_fire, after.lane_fire),
                                        std::tuple("reserved_use", before.reserved_use, after.reserved_use)})
        if (is != was)
            tell(npc, "member.fault", name, facts.position);
    for (const MemberNews& news : out.news)
        tell(npc, news);
    if (out.order_done)
        tell(npc, "member.order_done", out.order_success ? "done" : out.order_reason, facts.position);
    return out;
}

bool MemberBook::ask(Handle npc, PlanAsk what, PlannerWorld& world, MemberAction& out)
{
    const auto row = rows_.find(npc);
    if (row == rows_.end() || !row->second.planner.ask(what, row->second.facts, world, settings_, out))
        return false;
    for (const MemberNews& news : out.news)
        tell(npc, news);
    return true;
}

bool MemberBook::prepare(Handle npc, std::size_t& index, PlannerWorld& world)
{
    const auto row = rows_.find(npc);
    return row == rows_.end() || row->second.planner.prepare(index, row->second.facts, world, settings_);
}

void MemberBook::sees_push(Handle npc, SquadId squad, Handle opponent, const Vec3& where)
{
    const double now = kernel_.now();
    // A clock that went back is a new level.
    const auto over = [&](double seen) { return seen > now || now - seen > game_.push_again_s; };
    for (auto at = pushes_.begin(); at != pushes_.end();)
        at = over(at->second) ? pushes_.erase(at) : std::next(at);
    const bool news = pushes_.insert_or_assign({squad, opponent}, now).second;
    if (!news)
        return;
    Event event;
    event.kind = "member.enemy_pushes";
    event.time = now;
    event.source = npc;
    event.subject = opponent;
    event.squad = squad;
    event.at(where);
    kernel_.publish(std::move(event));
}

SpotSearches* MemberBook::searches(Handle npc)
{
    const auto row = rows_.find(npc);
    return row == rows_.end() ? nullptr : &row->second.searches;
}

const SpotSearches* MemberBook::searches(Handle npc) const
{
    const auto row = rows_.find(npc);
    return row == rows_.end() ? nullptr : &row->second.searches;
}

bool MemberBook::may_take(const CalledOrder& order, bool voiced)
{
    bool changed = false;
    const OrderVerdict verdict = ears_.judge(order, voiced, changed);
    if (changed)
    {
        const MemberFacts* const held = facts(order.who);
        tell(order.who, verdict == OrderVerdict::lost ? "member.order_lost" : "member.order_waits", order.kind,
             held ? held->position : Vec3(), order.issuer);
    }
    return verdict == OrderVerdict::take;
}

void MemberBook::forget(Handle npc)
{
    ears_.forget(npc);
    const auto row = rows_.find(npc);
    if (row == rows_.end())
        return;
    // What went wrong stays counted when he is gone.
    const MemberFaults& own = row->second.planner.faults();
    gone_.open_dwell += own.open_dwell;
    gone_.lane_fire += own.lane_fire;
    gone_.reserved_use += own.reserved_use;
    rows_.erase(row);
}

void MemberBook::clear()
{
    rows_.clear();
    pushes_.clear();
    ears_.clear();
    gone_ = MemberFaults();
}

Handle MemberBook::holder(std::uint64_t spot, Handle except) const
{
    if (spot != 0)
        for (const auto& [who, row] : rows_)
            if (who != except && row.planner.spot().id == spot)
                return who;
    return kNoHandle;
}

std::vector<Vec3> MemberBook::places(Handle except) const
{
    std::vector<Vec3> out;
    for (const auto& [who, row] : rows_)
        if (who != except)
            out.push_back(row.planner.spot().id != 0 ? row.planner.spot().position : row.facts.position);
    return out;
}

MemberPlanner* MemberBook::planner(Handle npc)
{
    const auto row = rows_.find(npc);
    return row == rows_.end() ? nullptr : &row->second.planner;
}

const MemberPlanner* MemberBook::planner(Handle npc) const
{
    const auto row = rows_.find(npc);
    return row == rows_.end() ? nullptr : &row->second.planner;
}

const MemberFacts* MemberBook::facts(Handle npc) const
{
    const auto row = rows_.find(npc);
    return row == rows_.end() ? nullptr : &row->second.facts;
}

void MemberBook::set_faults(const MemberFaults& faults)
{
    gone_ = faults;
    for (auto& [who, row] : rows_)
        row.planner.set_faults(MemberFaults());
}

bool MemberBook::known(Handle npc) const
{
    return rows_.find(npc) != rows_.end();
}

MemberState MemberBook::state(Handle npc) const
{
    const MemberPlanner* const found = planner(npc);
    return found ? found->state() : MemberState::at_post;
}

bool MemberBook::intention(Handle npc, MemberIntention& out) const
{
    const MemberPlanner* const found = planner(npc);
    if (found)
        out = found->intention();
    return found != nullptr;
}

bool MemberBook::relocating(Handle npc) const
{
    const MemberPlanner* const found = planner(npc);
    return found && found->under_way();
}

bool MemberBook::fire_held(Handle npc) const
{
    const auto row = rows_.find(npc);
    return row != rows_.end() && row->second.fire_held;
}

void MemberBook::set_fire_held(Handle npc, bool on)
{
    if (const auto row = rows_.find(npc); row != rows_.end())
        row->second.fire_held = on;
}

bool MemberBook::order(Handle npc, const MemberOrder& order)
{
    MemberPlanner* const found = planner(npc);
    // Whoever moved his body may give it back and send him in the same tick, before he looked again.
    if (const MemberFacts* const last = facts(npc); found && found->lies() && last && !last->down && !body_taken(npc))
        found->given_back();
    if (!found || !found->give(order, kernel_.now(), settings_))
        return false;
    const MemberFacts* const last = facts(npc);
    tell(npc, "member.order", order.kind, order.has_goal || !last ? order.goal : last->position);
    return true;
}

void MemberBook::cancel_order(Handle npc, std::string_view by)
{
    if (MemberPlanner* const found = planner(npc))
        found->cancel_order(by);
}

bool MemberBook::take_body(Handle npc, double until)
{
    const auto row = rows_.find(npc);
    if (row == rows_.end())
        return false;
    row->second.body_until = until;
    return true;
}

bool MemberBook::body_taken(Handle npc) const
{
    const auto row = rows_.find(npc);
    return row != rows_.end() && kernel_.now() < row->second.body_until;
}

MemberFaults MemberBook::faults() const
{
    MemberFaults out = gone_;
    for (const auto& [who, row] : rows_)
    {
        const MemberFaults& own = row.planner.faults();
        out.open_dwell += own.open_dwell;
        out.lane_fire += own.lane_fire;
        out.reserved_use += own.reserved_use;
    }
    return out;
}

std::vector<Handle> MemberBook::all() const
{
    std::vector<Handle> out;
    for (const auto& [who, row] : rows_)
        out.push_back(who);
    return out;
}

// ---- script

namespace
{
using Kind = Value::Kind;

Value id_value(std::uint64_t id)
{
    // As text: a number of script cannot hold every id.
    return id == 0 ? Value() : Value::str(std::to_string(id));
}

bool id_of(const Value* in, std::uint64_t& out)
{
    if (!in || in->kind != Kind::text || in->text.empty() ||
        in->text.find_first_not_of("0123456789") != std::string::npos)
        return false;
    out = std::strtoull(in->text.c_str(), nullptr, 10);
    return out != 0;
}

Value faults_value(const MemberFaults& faults)
{
    Value out = Value::object();
    out.set("open_dwell", Value::num(static_cast<double>(faults.open_dwell)))
        .set("lane_fire", Value::num(static_cast<double>(faults.lane_fire)))
        .set("reserved_use", Value::num(static_cast<double>(faults.reserved_use)));
    return out;
}

bool faults_of(const Value& in, MemberFaults& out, std::string& error)
{
    if (in.kind == Kind::none)
        return true; // back to 0
    if (in.kind != Kind::table)
    {
        error = "the counters are a table, or null for 0";
        return false;
    }
    for (const auto& [name, field] : {std::pair("open_dwell", &MemberFaults::open_dwell),
                                      std::pair("lane_fire", &MemberFaults::lane_fire),
                                      std::pair("reserved_use", &MemberFaults::reserved_use)})
    {
        const double count = in.number_or(name, static_cast<double>(out.*field));
        if (!(count >= 0))
        {
            error = "a counter is below 0";
            return false;
        }
        out.*field = static_cast<std::uint64_t>(count);
    }
    return true;
}

Value order_value(const MemberOrder& order)
{
    Value out = Value::object();
    out.set("kind", Value::str(order.kind))
        .set("goal", order.has_goal ? Value::vec(order.goal) : Value())
        .set("target", order.target == kNoHandle ? Value() : Value::ent(order.target))
        .set("priority", Value::num(order.priority))
        .set("issued", Value::num(order.issued))
        .set("expires", Value::num(order.expires))
        .set("rate", Value::str(order.rate_of_fire))
        .set("may_move", Value::flag(order.may_move))
        .set("at_risk", Value::flag(order.at_risk));
    return out;
}

bool give(MemberBook& book, Handle npc, const Value& in, std::string& error)
{
    MemberOrder order;
    order.kind = std::string(in.text_or("kind", ""));
    if (order.kind.empty())
    {
        error = "an order is a table with a text named kind, such as advance, hold, relocate or withdraw";
        return false;
    }
    if (const Value* const goal = in.get("goal"); goal && goal->kind == Kind::vector)
    {
        order.goal = goal->vector;
        order.has_goal = true;
    }
    order.target = in.entity_or("target", kNoHandle);
    order.priority = static_cast<int>(in.number_or("priority", 0));
    order.issued = book.now();
    order.expires = in.number_or("expires", 0);
    order.rate_of_fire = std::string(in.text_or("rate", ""));
    order.may_move = in.flag_or("may_move", true);
    order.at_risk = in.flag_or("at_risk", false);
    if (book.order(npc, order))
        return true;
    error = "he follows an order of higher priority";
    return false;
}

bool hear_now(MemberBook& book, Handle npc, std::string& error)
{
    if (book.ears().let_through(npc))
        return true;
    error = "he waits for no order";
    return false;
}

class Entries
{
  public:
    using Read = std::function<Value(const MemberPlanner&)>;
    using Write = std::function<bool(Handle, MemberPlanner&, const Value&, std::string&)>;

    Entries(Registry& registry, MemberBook& book, Problems& problems)
        : registry_(registry), book_(book), problems_(problems)
    {
    }

    void soldier(const char* name, const char* about, Kind kind, Read read_value, Write write_value,
                 const char* read_only = "")
    {
        Property property;
        property.name = name;
        property.about = about;
        property.scope = Scope::soldier;
        property.kind = kind;
        property.read_only = read_only;
        MemberBook* const book = &book_;
        property.get = [book, read_value](std::uint64_t who, Value& out, std::string& error) {
            const MemberPlanner* const planner = book->planner(static_cast<Handle>(who));
            if (!planner)
                return unknown(error);
            out = read_value(*planner);
            return true;
        };
        if (write_value)
            property.set = [book, write_value](std::uint64_t who, const Value& in, std::string& error) {
                MemberPlanner* const planner = book->planner(static_cast<Handle>(who));
                return planner ? write_value(static_cast<Handle>(who), *planner, in, error) : unknown(error);
            };
        add(std::move(property));
    }

    void command(const char* name, const char* about, std::vector<Param> params, Write action)
    {
        params.insert(params.begin(), Param{"npc", Kind::entity, false, "the soldier"});
        MemberBook* const book = &book_;
        RegistryEntry item;
        item.name = name;
        item.about = about;
        item.command = true;
        item.params = std::move(params);
        item.result = Kind::boolean;
        item.call = [book, action](const Value& args, Value& out, std::string& error) {
            const Handle npc = args.entity_or("npc", kNoHandle);
            MemberPlanner* const planner = book->planner(npc);
            if (!planner)
                return unknown(error);
            if (!action(npc, *planner, args, error))
                return false;
            out = Value::flag(true);
            return true;
        };
        add(std::move(item));
    }

    void event(const char* kind, const char* about, const char* reason)
    {
        registry_.describe_event(kModule, EventDoc{kind, about, {Param{"reason", Kind::text, false, reason}}});
    }
    void event(const char* kind, const char* about, std::vector<Param> fields)
    {
        registry_.describe_event(kModule, EventDoc{kind, about, std::move(fields)});
    }

    template <class Item> void add(Item item)
    {
        std::string error;
        if (!registry_.add(kModule, std::move(item), error))
            problems_.push_back(error);
    }

  private:
    static bool unknown(std::string& error)
    {
        error = "this entity has no planner";
        return false;
    }

    Registry& registry_;
    MemberBook& book_;
    Problems& problems_;
};

void intention_values(Entries& on, MemberBook* book)
{
    on.soldier("member.state", "in_cover, moving, reflex or at_post", Kind::text,
               [](const MemberPlanner& of) { return Value::str(state_name(of.state())); }, nullptr,
               "it follows from where he is and what he does; member.order, member.leg and member.reflex change that");
    on.soldier("member.intention",
               "what he is about to do, its legs and how far he is. Set a table with kind and goal to give him a new "
               "one, null to drop it",
               Kind::none,
               [](const MemberPlanner& of) {
                   const MemberIntention& held = of.intention();
                   Value steps = Value::array();
                   for (const Vec3& end : held.steps)
                       steps.add(Value::vec(end));
                   Value out = Value::object();
                   out.set("kind", Value::str(held.goal_kind))
                       .set("by", Value::str(precedence_name(held.by)))
                       .set("goal", Value::vec(held.goal))
                       .set("steps", std::move(steps))
                       .set("current", Value::num(static_cast<double>(held.current)))
                       .set("limit", held.has_limit ? Value::vec(held.steps[held.limit_step]) : Value())
                       .set("under_way", Value::flag(of.under_way()))
                       .set("fallback", held.has_fallback ? Value::vec(held.fallback) : Value())
                       .set("started", Value::num(held.started))
                       .set("expected", Value::num(held.expected))
                       .set("status", Value::str(held.status));
                   return out;
               },
               [book](Handle npc, MemberPlanner& of, const Value& in, std::string& error) {
                   if (in.kind != Kind::none)
                       return give(*book, npc, in, error);
                   of.drop_plan();
                   return true;
               });
    on.soldier("member.leg", "number of the leg he is on. Set it to go on with that leg", Kind::number,
               [](const MemberPlanner& of) { return Value::num(static_cast<double>(of.intention().current)); },
               [](Handle, MemberPlanner& of, const Value& in, std::string& error) {
                   if (in.number >= 0 && of.go_to_leg(static_cast<std::size_t>(in.number)))
                       return true;
                   error = "his plan has no such leg";
                   return false;
               });
    on.soldier("member.spot", "the spot he holds or goes to: id, position, fire_from, protection, travel and exposure",
               Kind::none,
               [](const MemberPlanner& of) {
                   const SpotChoice& spot = of.spot();
                   if (spot.id == 0)
                       return Value();
                   Value out = Value::object();
                   out.set("id", id_value(spot.id))
                       .set("position", Value::vec(spot.position))
                       .set("fire_from", spot.has_fire_from ? Value::vec(spot.fire_from) : Value())
                       .set("protection", Value::num(spot.protection))
                       .set("range_fit", Value::num(spot.range_fit))
                       .set("travel_s", Value::num(spot.travel_s))
                       .set("exposed_s", Value::num(spot.exposed_s))
                       .set("open", Value::flag(spot.open));
                   return out;
               },
               [book](Handle npc, MemberPlanner&, const Value& in, std::string& error) {
                   const Value* const where = in.get("position");
                   if (!where || where->kind != Kind::vector)
                   {
                       error = "a spot is a table with a vector named position";
                       return false;
                   }
                   Value order = Value::object();
                   order.set("kind", Value::str("relocate")).set("goal", *where);
                   return give(*book, npc, order, error);
               });
    on.soldier("member.order", "the order he follows, null without one. Set a table with kind, goal, target, priority, "
                               "expires, rate, may_move and at_risk, or null to take it back. from is read only: where he "
                               "was when he began to act on it",
               Kind::none,
               [](const MemberPlanner& of) {
                   if (!of.has_order())
                       return Value();
                   Value out = order_value(of.order());
                   out.set("from", of.order_from() ? Value::vec(*of.order_from()) : Value());
                   return out;
               },
               [book](Handle npc, MemberPlanner& of, const Value& in, std::string& error) {
                   if (in.kind != Kind::none)
                       return give(*book, npc, in, error);
                   of.cancel_order();
                   return true;
               });
    on.soldier("member.waiting_order",
               "an order of his squad that has not reached him yet: id, kind, issued and status, waits or lost. Null "
               "without one. Set true to let him take it up as if he had heard it",
               Kind::none,
               [book](const MemberPlanner& of) {
                   const OrderEars::Waiting* const held = book->ears().waiting(of.npc());
                   if (!held)
                       return Value();
                   Value out = Value::object();
                   out.set("id", id_value(held->order.id))
                       .set("kind", Value::str(held->order.kind))
                       .set("issued", Value::num(held->order.issued))
                       .set("status", Value::str(verdict_name(held->verdict)));
                   return out;
               },
               [book](Handle npc, MemberPlanner&, const Value& in, std::string& error) {
                   if (in.kind == Kind::boolean && in.boolean)
                       return hear_now(*book, npc, error);
                   error = "only true can be set; the squad takes an order back";
                   return false;
               });
}

void inner_values(Entries& on, MemberBook* book)
{
    on.soldier("member.reflex", "none, danger, melee, fire or open. Set fire or open to make him take cover, none to "
                                "end a reflex",
               Kind::text, [](const MemberPlanner& of) { return Value::str(reflex_name(of.reflex())); },
               [](Handle, MemberPlanner& of, const Value& in, std::string& error) {
                   for (const Reflex reflex : {Reflex::none, Reflex::fire, Reflex::open})
                       if (in.text == reflex_name(reflex))
                           return of.set_reflex(reflex);
                   error = "only none, fire and open can be set; danger and melee need a real danger or opponent";
                   return false;
               });
    on.soldier("member.pressure", "fire he took lately, 0 for none. Fades by itself", Kind::number,
               [](const MemberPlanner& of) { return Value::num(of.pressure()); },
               [](Handle, MemberPlanner& of, const Value& in, std::string& error) {
                   if (!(in.number >= 0))
                   {
                       error = "pressure is 0 or more";
                       return false;
                   }
                   of.set_pressure(in.number);
                   return true;
               });
    static constexpr std::pair<const char*, double MemberTimers::*> kTimers[] = {
        {"reaction", &MemberTimers::reaction}, {"order", &MemberTimers::order},
        {"rescore", &MemberTimers::rescore},   {"ready", &MemberTimers::ready},
        {"arrived", &MemberTimers::arrived},   {"leg", &MemberTimers::leg},
        {"waiting", &MemberTimers::waiting},   {"open", &MemberTimers::open},
        {"pause", &MemberTimers::pause},       {"quiet", &MemberTimers::quiet}};
    on.soldier("member.timers",
               "game times he acts on: reaction, order, rescore, ready, arrived, leg, waiting, open, pause, and "
               "quiet, until when he stays hidden from somebody who aims at him already. Set a table with the ones "
               "to change",
               Kind::table,
               [](const MemberPlanner& of) {
                   MemberPlanner copy = of;
                   Value out = Value::object();
                   for (const auto& [name, field] : kTimers)
                       out.set(name, Value::num(copy.timers().*field));
                   return out;
               },
               [](Handle, MemberPlanner& of, const Value& in, std::string& error) {
                   for (const auto& [given, value] : in.table)
                   {
                       bool found = false;
                       for (const auto& [name, field] : kTimers)
                           found = found || given == name;
                       if (!found || value.kind != Kind::number)
                       {
                           error = "no timer with a number is named " + given;
                           return false;
                       }
                   }
                   for (const auto& [name, field] : kTimers)
                       of.timers().*field = in.number_or(name, of.timers().*field);
                   return true;
               });
    on.soldier("member.bursts", "bursts he fired from this spot. Enough of them and he moves on", Kind::number,
               [](const MemberPlanner& of) { return Value::num(of.bursts()); },
               [](Handle, MemberPlanner& of, const Value& in, std::string& error) {
                   if (!(in.number >= 0))
                   {
                       error = "a number of bursts is 0 or more";
                       return false;
                   }
                   of.set_bursts(static_cast<int>(in.number));
                   return true;
               });
    on.soldier("member.ready_plans", "every plan he keeps ready, by the event of member.json it answers: id, position "
                                     "and whether it still counts. Set 1 through member.ready",
               Kind::table,
               [book](const MemberPlanner& of) {
                   Value out = Value::object();
                   for (const auto& [event, plan] : of.ready_plans())
                   {
                       Value item = Value::object();
                       item.set("id", id_value(plan.spot.id))
                           .set("position", Value::vec(plan.spot.position))
                           .set("counts", Value::flag(of.has_ready_plan(book->now(), book->settings(), event)));
                       out.set(event, std::move(item));
                   }
                   return out;
               },
               nullptr, "member.ready sets each of them");
    on.soldier("member.ready", "the plan he keeps ready for cover that fails: id, position and whether it still "
                               "counts. Set a table with id, position and event for another 1, or null for none at all",
               Kind::none,
               [book](const MemberPlanner& of) {
                   if (of.ready().id == 0)
                       return Value();
                   Value out = Value::object();
                   out.set("id", id_value(of.ready().id))
                       .set("position", Value::vec(of.ready().position))
                       .set("counts", Value::flag(of.has_ready_plan(book->now(), book->settings())));
                   return out;
               },
               [book](Handle, MemberPlanner& of, const Value& in, std::string& error) {
                   if (in.kind == Kind::none)
                   {
                       of.clear_ready();
                       return true;
                   }
                   SpotChoice spot;
                   const Value* const where = in.get("position");
                   if (!id_of(in.get("id"), spot.id) || !where || where->kind != Kind::vector)
                   {
                       error = "a ready plan is a table with the text id of a spot and a vector named position";
                       return false;
                   }
                   spot.position = where->vector;
                   of.set_ready(spot, book->now(), in.text_or("event", kCoverLost));
                   return true;
               });
    on.soldier("member.failed", "spots he leaves alone, as a list of tables with id and until", Kind::list,
               [](const MemberPlanner& of) {
                   Value out = Value::array();
                   for (const auto& [spot, until] : of.failed())
                   {
                       Value item = Value::object();
                       item.set("id", id_value(spot)).set("until", Value::num(until));
                       out.add(std::move(item));
                   }
                   return out;
               },
               [](Handle, MemberPlanner& of, const Value& in, std::string& error) {
                   std::map<std::uint64_t, double> spots;
                   for (const Value& item : in.list)
                   {
                       std::uint64_t spot = 0;
                       if (!id_of(item.get("id"), spot))
                       {
                           error = "each entry is a table with the text id of a spot and the number until";
                           return false;
                       }
                       spots[spot] = item.number_or("until", 0);
                   }
                   of.set_failed(std::move(spots));
                   return true;
               });
    on.soldier("member.faults", "how often he broke a rule: open_dwell, lane_fire, reserved_use. Null: 0",
               Kind::none, [](const MemberPlanner& of) { return faults_value(of.faults()); },
               [](Handle, MemberPlanner& of, const Value& in, std::string& error) {
                   MemberFaults faults = of.faults();
                   if (in.kind == Kind::none)
                       faults = MemberFaults();
                   if (!faults_of(in, faults, error))
                       return false;
                   of.set_faults(faults);
                   return true;
               });
    on.soldier("member.facts", "what he knew in his last step", Kind::none,
               [book](const MemberPlanner& of) {
                   const MemberFacts* const held = book->facts(of.npc());
                   if (!held)
                       return Value();
                   Value openings = Value::array();
                   for (const Opening& at : held->openings)
                   {
                       Value item = Value::object();
                       item.set("kind", Value::str(at.kind))
                           .set("worth", Value::num(at.worth))
                           .set("until", Value::num(at.until));
                       openings.add(std::move(item));
                   }
                   Value out = Value::object();
                   out.set("time", Value::num(held->now))
                       .set("position", Value::vec(held->position))
                       .set("relaxed", Value::flag(held->relaxed))
                       .set("in_cover", Value::flag(held->in_cover))
                       .set("moving", Value::flag(held->moving))
                       .set("busy", Value::flag(held->busy))
                       .set("can_go", Value::flag(held->can_go))
                       .set("threat_watching", Value::flag(held->threat_watching))
                       .set("cover_fire", Value::flag(held->cover_fire))
                       .set("lane_blocked", Value::flag(held->lane_blocked))
                       .set("exposure_scale", Value::num(held->exposure_scale))
                       .set("dangers", Value::num(static_cast<double>(held->dangers.size())))
                       .set("pre_aims", Value::num(static_cast<double>(held->pre_aims.size())))
                       .set("shows_himself", Value::flag(held->shows_himself))
                       .set("melee_threat",
                            held->melee_threat == kNoHandle ? Value() : Value::ent(held->melee_threat))
                       .set("melee_distance", Value::num(held->melee_distance))
                       .set("facing", Value::num(held->facing))
                       .set("speed", Value::num(held->speed))
                       .set("out_of_ammo", Value::flag(held->out_of_ammo))
                       .set("can_dodge", Value::flag(may_dodge(held->dodge, held->now)))
                       .set("can_cower", Value::flag(held->can_cower))
                       .set("can_flee", Value::flag(held->can_flee))
                       .set("disoriented", Value::num(held->daze))
                       .set("flees", Value::flag(held->flees))
                       .set("stood_down", Value::flag(held->stood_down))
                       .set("unarmed", Value::flag(held->unarmed))
                       .set("riding", Value::flag(held->riding))
                       .set("calls", Value::flag(held->now < held->calls_until))
                       .set("held", Value::flag(held->held))
                       .set("openings", std::move(openings));
                   return out;
               },
               nullptr, "it is measured anew in every step; the values of the modules it comes from can be set");
}

void search_values(Entries& on, MemberBook* book)
{
    on.soldier("member.searches",
               "the searches for ways he waits for or still knows, as a list of tables with around, begun, spots, "
               "running and found",
               Kind::list,
               [book](const MemberPlanner& of) {
                   Value out = Value::array();
                   const SpotSearches* const held = book->searches(of.npc());
                   if (!held)
                       return out;
                   for (const std::shared_ptr<SpotSearch>& search : held->all())
                   {
                       Value item = Value::object();
                       item.set("around", Value::vec(search->around))
                           .set("begun", Value::num(search->begun))
                           .set("spots", Value::num(static_cast<double>(search->spots.size())))
                           .set("running", Value::num(static_cast<double>(search->running.size())))
                           .set("found", Value::num(static_cast<double>(search->routes.size())));
                       out.add(std::move(item));
                   }
                   return out;
               },
               nullptr, "it follows from what he looks for; an order or member.reflex changes that");
}

void global_values(Entries& on, MemberBook* book)
{
    Property total;
    total.name = "member.fault_total";
    total.about = "broken rules of all soldiers since the level began. Each has to stay 0. Null: back to 0";
    total.get = [book](std::uint64_t, Value& out, std::string&) {
        out = faults_value(book->faults());
        return true;
    };
    total.set = [book](std::uint64_t, const Value& in, std::string& error) {
        MemberFaults faults = in.kind == Kind::none ? MemberFaults() : book->faults();
        if (!faults_of(in, faults, error))
            return false;
        book->set_faults(faults);
        return true;
    };
    on.add(std::move(total));

    RegistryEntry all;
    all.name = "member.all";
    all.about = "every soldier with a planner";
    all.result = Kind::list;
    all.call = [book](const Value&, Value& out, std::string&) {
        out = Value::array();
        for (const Handle who : book->all())
            out.add(Value::ent(who));
        return true;
    };
    on.add(std::move(all));

    RegistryEntry holder;
    holder.name = "member.spot_holder";
    holder.about = "who is at a spot or on his way to it, null for nobody";
    holder.params = {Param{"spot", Kind::text, false, "id of the spot"}};
    holder.call = [book](const Value& args, Value& out, std::string& error) {
        std::uint64_t spot = 0;
        if (!id_of(args.get("spot"), spot))
        {
            error = "spot is the id of a spot as text";
            return false;
        }
        const Handle who = book->holder(spot, kNoHandle);
        out = who == kNoHandle ? Value() : Value::ent(who);
        return true;
    };
    on.add(std::move(holder));
}

void actions(Entries& on, MemberBook* book)
{
    on.command("member.give_order", "gives him an order. He acts on it after a human delay",
               {Param{"kind", Kind::text, false,
                      "advance, hold, suppress, withdraw, flank, search, guard, relocate, or an order of a row of acts "
                      "in member.json"},
                Param{"goal", Kind::vector, true, "where"},
                Param{"target", Kind::entity, true, "who it is about"},
                Param{"priority", Kind::number, true, "a lower one does not replace a higher one"},
                Param{"expires", Kind::number, true, "game time, 0 for never"},
                Param{"rate", Kind::text, true, "a row of fire.json"},
                Param{"may_move", Kind::boolean, true, "false: he stays in cover until it is his turn"},
                Param{"at_risk", Kind::boolean, true, "true: he goes although he is seen or shot at on the way"}},
               [book](Handle npc, MemberPlanner&, const Value& args, std::string& error) {
                   return give(*book, npc, args, error);
               });
    on.command("member.take_body",
               "his body is yours: the planner starts nothing and holds his fire. His order ends as failed",
               {Param{"until", Kind::number, false, "game time, 0 gives it back"}},
               [book](Handle npc, MemberPlanner&, const Value& args, std::string&) {
                   return book->take_body(npc, args.number_or("until", 0));
               });
    on.command("member.cancel_order", "takes his order back", {},
               [](Handle, MemberPlanner& of, const Value&, std::string&) {
                   of.cancel_order();
                   return true;
               });
    on.command("member.hear_order", "he takes up the order he waits for, as if he had heard it", {},
               [book](Handle npc, MemberPlanner&, const Value&, std::string& error) {
                   return hear_now(*book, npc, error);
               });
    on.command("member.drop_plan", "forgets what he is about to do. He thinks anew in his next step", {},
               [](Handle, MemberPlanner& of, const Value&, std::string&) {
                   of.drop_plan();
                   return true;
               });
    static constexpr struct
    {
        const char* name;
        const char* about;
        PlanAsk what;
    } kAsks[] = {{"member.replan", "looks for a better way or spot in his next step", PlanAsk::replan},
                 {"member.change_position", "leaves his spot for another in his next step", PlanAsk::change_position},
                 {"member.safe_plan", "goes for the nearest cover in his next step", PlanAsk::safe_plan}};
    for (const auto& row : kAsks)
        on.command(row.name, row.about, {},
                   [what = row.what](Handle, MemberPlanner& of, const Value&, std::string&) {
                       of.ask_later(what);
                       return true;
                   });
}
} // namespace

void register_member(Registry& registry, MemberBook& book, Problems& problems)
{
    Entries on(registry, book, problems);
    intention_values(on, &book);
    inner_values(on, &book);
    search_values(on, &book);
    global_values(on, &book);
    actions(on, &book);
    on.event("member.intention", "he goes somewhere; position is the goal", "what for");
    on.event("member.state", "his state changed", "the new state");
    on.event("member.reflex", "something makes him react before anything else, or no longer", "which reflex");
    on.event("member.order", "he was given an order; position is the goal", "kind of the order");
    on.event("member.order_waits", "his squad wants something, but he has not heard it yet; subject gave the order",
             "kind of the order");
    on.event("member.order_lost", "an order never reached him and is not taken up; subject gave it",
             "kind of the order");
    on.event("member.order_done", "his order ended", "done, or why not");
    on.event("member.enemy_pushes",
             "he sees an opponent come at him; subject is the opponent, position where. Once per push and squad",
             "not set");
    on.event("member.holds_fire", "his own decision keeps him from shooting, or no longer; built only while somebody "
                                  "listens", "why, empty when he may fire");
    on.event("member.fault", "a rule was broken", "which counter went up");
    const auto text = [](const char* name, const char* about) { return Param{name, Kind::text, false, about}; };
    const Param seconds{"seconds", Kind::number, true, "how long it takes"};
    on.event("member.dodged", "he throws himself aside; subject is who he fights",
             {text("way", "schedule of the game")});
    on.event("member.rolled", "a clip carries him over a part of his way; subject is who he fights",
             {text("way", "the clip, or a schedule of the game"), seconds});
    on.event("member.cowers", "broken and without a way out he makes himself small", std::vector<Param>());
    on.event("member.synced_melee", "a paired melee of the game began; subject is the other one",
             std::vector<Param>());
    on.event("member.out_of_ammo", "his main weapon has no rounds left", std::vector<Param>());
    on.event("member.exploits", "he makes use of an opponent who is easy to hurt; subject is the opponent",
             {text("kind", "a row of vulnerabilities in knowledge.json"), text("answer", "what he answers with")});
    on.event("member.acts", "he does an order of a row of acts at its place; subject is who it is about",
             {text("reason", "begins, done or interrupted"), text("act", "the order")});
    on.event("soldier.tripped", "a hit made him stumble or fall",
             {text("part", "a row of body_parts in knowledge.json"), seconds});
}
} // namespace npci
