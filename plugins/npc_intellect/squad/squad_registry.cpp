#include "squad_registry.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

#include "../knowledge/script_entries.hpp"

namespace npci
{
namespace
{
using Kind = Value::Kind;

constexpr const char* kNoMember = "not a member of a squad";
constexpr const char* kNoSuchSquad = "unknown squad";

struct NumberTrait
{
    const char* name;
    double TraitRow::* at;
};
constexpr NumberTrait kNumberTraits[] = {
    {"rank", &TraitRow::rank},
    {"command_skill", &TraitRow::command_skill},
    {"span_of_control", &TraitRow::span_of_control},
    {"team_size", &TraitRow::team_size},
    {"ack_speed", &TraitRow::ack_speed},
    {"composure", &TraitRow::composure},
    {"composure_spread", &TraitRow::composure_spread},
    {"panic_resistance", &TraitRow::panic_resistance},
    {"rally_strength", &TraitRow::rally_strength},
    {"rally_radius", &TraitRow::rally_radius},
    {"compliance", &TraitRow::compliance},
};
struct FlagTrait
{
    const char* name;
    bool TraitRow::* at;
};
constexpr FlagTrait kFlagTraits[] = {
    {"can_lead", &TraitRow::can_lead},
    {"can_rally", &TraitRow::can_rally},
    {"has_morale", &TraitRow::has_morale},
    {"withdraws_fighting", &TraitRow::withdraws_fighting},
    {"mechanical", &TraitRow::mechanical},
};
struct TokenName
{
    const char* name;
    Token token;
};
constexpr TokenName kTokens[] = {{"move", Token::move}, {"reload", Token::reload}, {"shoot", Token::shoot}};

constexpr MoraleState kMoods[] = {MoraleState::steady, MoraleState::emboldened, MoraleState::shaken,
                                  MoraleState::pinned, MoraleState::broken,     MoraleState::rallied,
                                  MoraleState::last_survivor};

const char* command_name(CommandState state)
{
    switch (state)
    {
    case CommandState::led:
        return "led";
    case CommandState::gap:
        return "gap";
    case CommandState::taking:
        return "taking";
    default:
        return "none";
    }
}

const char* fire_name(FireMode mode)
{
    switch (mode)
    {
    case FireMode::aimed:
        return "aimed";
    case FireMode::sustain:
        return "sustain";
    case FireMode::opening:
        return "opening";
    default:
        return "hold";
    }
}

Handle soldier(std::uint64_t who)
{
    return static_cast<Handle>(who);
}

SquadId squad(std::uint64_t who)
{
    return static_cast<SquadId>(who);
}

// A squad number given by script. Nothing negative or broken gets through the cast.
SquadId squad_number(double given)
{
    return given >= 1 && given <= static_cast<double>(static_cast<SquadId>(-1)) ? static_cast<SquadId>(given)
                                                                                : kNoSquad;
}

SquadId squad_arg(const Value& args, std::string_view name = "squad")
{
    return squad_number(args.number_or(name, 0));
}

Value facts_value(const Facts& facts)
{
    Value out = Value::object();
    for (const auto& [name, value] : facts)
        out.set(name, Value::num(value));
    return out;
}

bool facts_from(const Value& table, Facts& out, std::string& error)
{
    for (const auto& [name, value] : table.table)
    {
        if (value.kind != Kind::number)
        {
            error = name + " has to be a number";
            return false;
        }
        out[name] = value.number;
    }
    return true;
}

bool handles_from(const Value& list, std::vector<Handle>& out, std::string& error)
{
    for (const Value& item : list.list)
    {
        if (item.kind != Kind::entity)
        {
            error = "the list has to hold soldiers";
            return false;
        }
        out.push_back(item.entity);
    }
    return true;
}

Value handles_value(const std::vector<Handle>& handles)
{
    Value out = Value::array();
    for (const Handle handle : handles)
        out.add(Value::ent(handle));
    return out;
}

Value reservation_value(const Reservation& held)
{
    Value blocks = Value::array();
    for (const std::string& id : held.blocks)
        blocks.add(Value::str(id));
    Value out = Value::object();
    out.set("resource", Value::str(held.resource)).set("holder", Value::ent(held.holder));
    out.set("purpose", Value::str(held.purpose)).set("from", Value::num(held.from));
    out.set("until", Value::num(held.until)).set("priority", Value::num(static_cast<double>(held.priority)));
    out.set("blocks", std::move(blocks));
    return out;
}

bool reservation_from(const Value& table, Handle holder, double now, Reservation& out, std::string& error)
{
    out.resource = std::string(table.text_or("resource", ""));
    if (out.resource.empty())
    {
        error = "a reservation needs a resource";
        return false;
    }
    out.holder = holder;
    out.purpose = std::string(table.text_or("purpose", "script"));
    out.from = table.number_or("from", now);
    const Value* const seconds = table.get("seconds");
    out.until = seconds && seconds->kind == Kind::number ? now + seconds->number : table.number_or("until", 0);
    if (out.until <= now)
    {
        error = "a reservation has to end later than now: give seconds or until";
        return false;
    }
    out.priority = static_cast<int>(table.number_or("priority", 0));
    if (const Value* const blocks = table.get("blocks"))
        for (const Value& id : blocks->list)
            if (id.kind == Kind::text)
                out.blocks.push_back(id.text);
    return true;
}

Value slot_value(const FireSlot& slot)
{
    Value out = Value::object();
    out.set("mode", Value::str(fire_name(slot.mode))).set("begin", Value::num(slot.begin));
    out.set("end", Value::num(slot.end)).set("next", Value::num(slot.next));
    out.set("target", Value::ent(slot.target));
    if (slot.has_aim)
        out.set("aim", Value::vec(slot.aim));
    return out;
}

Value effect_value(const MoraleEffect& effect)
{
    Value out = Value::object();
    out.set("exposure", Value::num(effect.exposure)).set("peek", Value::num(effect.peek));
    out.set("miss_add", Value::num(effect.miss_add)).set("reaction_time", Value::num(effect.reaction_time));
    out.set("will", Value::num(effect.will)).set("may_attack", Value::flag(effect.may_attack));
    out.set("may_advance", Value::flag(effect.may_advance));
    return out;
}

Value condition_value(const SquadService::Condition& facts)
{
    Value out = Value::object();
    out.set("strength", Value::num(facts.strength)).set("living_share", Value::num(facts.living_share));
    out.set("broken_share", Value::num(facts.broken_share)).set("pinned_seconds", Value::num(facts.pinned_seconds));
    out.set("threat", Value::num(facts.threat)).set("enemy_distance", Value::num(facts.enemy_distance));
    out.set("safe_route", Value::flag(facts.safe_route)).set("can_be_led", Value::flag(facts.can_be_led));
    out.set("in_combat", Value::flag(facts.in_combat)).set("combat_since", Value::num(facts.combat_since));
    out.set("centre", Value::vec(facts.centre));
    return out;
}

// Reads 1 thing of a member and answers with an error when he is none.
template <class Read> ScriptEntries::Get member_get(Coordinator& core, Read read)
{
    return [&core, read](std::uint64_t who, Value& out, std::string& error) {
        MemberView view;
        if (!core.view(soldier(who), core.now(), view))
        {
            error = kNoMember;
            return false;
        }
        out = read(view);
        return true;
    };
}

template <class Read> ScriptEntries::Get squad_get(Coordinator& core, Read read)
{
    return [&core, read](std::uint64_t who, Value& out, std::string& error) {
        SquadView view;
        if (!core.view(squad(who), core.now(), view))
        {
            error = kNoSuchSquad;
            return false;
        }
        out = read(view);
        return true;
    };
}

// A part of the state of mind that is read and set as 1 number.
template <class Read, class Write>
void mind_number(ScriptEntries& entries, Coordinator& core, const char* name, const char* about, Read read,
                 Write write)
{
    entries.property(
        name, about, Scope::soldier, Kind::number,
        [&core, read](std::uint64_t who, Value& out, std::string& error) {
            const MoraleMind* const mind = std::as_const(core).morale_of(soldier(who));
            if (!mind)
            {
                error = kNoMember;
                return false;
            }
            out = Value::num(read(*mind, core.settings().morale, core.now()));
            return true;
        },
        [&core, write, name](std::uint64_t who, const Value& in, std::string& error) {
            MoraleMind* const mind = core.morale_of(soldier(who));
            if (!mind)
            {
                error = kNoMember;
                return false;
            }
            if (!(in.number >= 0))
            {
                error = std::string(name) + " cannot be below 0";
                return false;
            }
            write(*mind, in.number, core.now());
            return true;
        });
}

// A change of his traits goes through the coordinator, which also tells his state of mind.
template <class Change>
bool change_traits(Coordinator& core, Handle who, std::string& error, Change change)
{
    MemberView view;
    if (!core.view(who, core.now(), view))
    {
        error = kNoMember;
        return false;
    }
    TraitRow row = view.traits;
    return change(row) && core.set_traits(who, row, error);
}

void soldier_entries(ScriptEntries& entries, Coordinator& core)
{
    entries.property(
        "squad", "Number of his squad. Setting it moves him there; the engine squads follow, never past their size.",
        Scope::soldier, Kind::number,
        member_get(core, [](const MemberView& view) { return Value::num(static_cast<double>(view.squad)); }),
        [&core](std::uint64_t who, const Value& in, std::string& error) {
            MemberView view;
            if (!core.view(soldier(who), core.now(), view))
            {
                error = kNoMember;
                return false;
            }
            const SquadId to = squad_number(in.number);
            const Group* const from = core.groups().find(view.squad);
            const Group* const group = core.groups().find(to);
            if (!group)
            {
                error = kNoSuchSquad;
                return false;
            }
            if (from && from->team != group->team)
            {
                error = "that squad belongs to another side";
                return false;
            }
            return core.join(to, soldier(who), view.traits, core.now());
        });
    entries.property(
        "traits_row", "The row of the trait table he follows.", Scope::soldier, Kind::text,
        member_get(core, [](const MemberView& view) { return Value::str(view.traits.id); }),
        [&core](std::uint64_t who, const Value& in, std::string& error) {
            const TraitRow* const row = core.settings().tactics.row(in.text);
            if (!row)
            {
                error = "npc-tactics.json has no trait row " + in.text;
                return false;
            }
            return core.set_traits(soldier(who), *row, error);
        });
    entries.property(
        "traits", "His own trait values. Setting a table changes the members it names, for him alone.",
        Scope::soldier, Kind::table,
        member_get(core, [](const MemberView& view) { return traits_value(view.traits); }),
        [&core](std::uint64_t who, const Value& in, std::string& error) {
            return change_traits(core, soldier(who), error,
                                 [&](TraitRow& row) { return traits_from(in, row, error); });
        });
    for (const NumberTrait& trait : kNumberTraits)
        entries.property(
            trait.name, "This value of his traits, for him alone.", Scope::soldier, Kind::number,
            member_get(core, [at = trait.at](const MemberView& view) { return Value::num(view.traits.*at); }),
            [&core, trait](std::uint64_t who, const Value& in, std::string& error) {
                return change_traits(core, soldier(who), error, [&](TraitRow& row) {
                    return traits_from(Value::object().set(trait.name, in), row, error);
                });
            });
    entries.property(
        "is_leader", "Whether he leads. True gives him the command, false hands it to the next one.", Scope::soldier,
        Kind::boolean, member_get(core, [](const MemberView& view) { return Value::flag(view.leader); }),
        [&core](std::uint64_t who, const Value& in, std::string& error) {
            const SquadId id = core.groups().of(soldier(who));
            const Group* const group = core.groups().find(id);
            if (!group)
            {
                error = kNoMember;
                return false;
            }
            if (in.boolean)
                return core.set_leader(id, soldier(who), core.now(), error);
            if (group->leader != soldier(who))
                return true;
            const Handle next = SquadGroups::best_leader(*group, soldier(who));
            if (next == kNoHandle)
            {
                error = "nobody else in the squad can lead";
                return false;
            }
            return core.set_leader(id, next, core.now(), error);
        });
    entries.property(
        "role", "His role in the running plan, empty without one. Setting it gives the step out again.",
        Scope::soldier, Kind::text, member_get(core, [](const MemberView& view) { return Value::str(view.role); }),
        [&core](std::uint64_t who, const Value& in, std::string& error) {
            return core.set_role(soldier(who), in.text, core.now(), error);
        });
    entries.property(
        "element", "Men with the same number work together and share the turns to move.", Scope::soldier,
        Kind::number,
        member_get(core, [](const MemberView& view) { return Value::num(static_cast<double>(view.element)); }),
        [&core](std::uint64_t who, const Value& in, std::string& error) {
            return core.set_element(soldier(who), static_cast<int>(in.number), error);
        });
    entries.property(
        "order", "His newest order, empty without one. Setting a table with at least a verb orders him directly.",
        Scope::soldier, Kind::table,
        [&core](std::uint64_t who, Value& out, std::string& error) {
            if (core.groups().of(soldier(who)) == kNoSquad)
            {
                error = kNoMember;
                return false;
            }
            Order order;
            out = core.answer_of(soldier(who), core.now(), &order) == Answer::none ? Value::object()
                                                                                    : order_value(order);
            return true;
        },
        [&core](std::uint64_t who, const Value& in, std::string& error) {
            Order order;
            if (!order_from(in, order, error))
                return false;
            order.addressee = soldier(who);
            order.squad = kNoSquad;
            if (core.give_order(order, core.now()) != 0)
                return true;
            error = "the order was not given: he is no living member of a squad";
            return false;
        });
    entries.property(
        "order_state",
        "What became of his newest order: none, on_the_way, accepted, delayed, refused, done or failed. "
        "Done and failed can be set.",
        Scope::soldier, Kind::text,
        [&core](std::uint64_t who, Value& out, std::string& error) {
            if (core.groups().of(soldier(who)) == kNoSquad)
            {
                error = kNoMember;
                return false;
            }
            out = Value::str(answer_name(core.answer_of(soldier(who), core.now(), nullptr)));
            return true;
        },
        [&core](std::uint64_t who, const Value& in, std::string& error) {
            Order order;
            if (in.text != "done" && in.text != "failed")
            {
                error = "only done and failed can be set, the rest is his own answer";
                return false;
            }
            if (core.answer_of(soldier(who), core.now(), &order) == Answer::none)
            {
                error = "he has no order";
                return false;
            }
            core.order_done(soldier(who), order.id, in.text == "done", in.text == "done" ? "" : "script", core.now());
            return true;
        });
    entries.property(
        "morale", "His state of mind: steady, emboldened, shaken, pinned, broken, rallied or last_survivor.",
        Scope::soldier, Kind::text,
        member_get(core, [](const MemberView& view) { return Value::str(morale_name(view.morale)); }),
        [&core](std::uint64_t who, const Value& in, std::string& error) {
            for (const MoraleState state : kMoods)
                if (in.text == morale_name(state))
                    return core.set_morale(soldier(who), state, core.now(), error);
            error = "there is no state of mind " + in.text;
            return false;
        });
    mind_number(
        entries, core, "damage_load", "Damage he still feels, as a share of his health.",
        [](const MoraleMind& mind, const MoraleSettings& set, double now) { return mind.damage_load(set, now); },
        [](MoraleMind& mind, double value, double now) { mind.set_damage(value, now); });
    mind_number(
        entries, core, "loss_load", "Losses of the squad he still feels, as a share of its strength.",
        [](const MoraleMind& mind, const MoraleSettings& set, double now) { return mind.loss_load(set, now); },
        [](MoraleMind& mind, double value, double now) { mind.set_losses(value, now); });
    mind_number(
        entries, core, "leader_load", "How much the loss of the leader still weighs on him.",
        [](const MoraleMind& mind, const MoraleSettings& set, double now) { return mind.leader_loss(set, now); },
        [](MoraleMind& mind, double value, double now) { mind.set_leader_load(value, now); });
    mind_number(
        entries, core, "confidence", "0 to 1, grows with what the squad achieves.",
        [](const MoraleMind& mind, const MoraleSettings& set, double now) { return mind.confidence(set, now); },
        [](MoraleMind& mind, double value, double now) { mind.set_confidence(value, now); });
    mind_number(
        entries, core, "suppression", "0 to 1, how much fire close by weighs on him now.",
        [](const MoraleMind& mind, const MoraleSettings& set, double now) { return mind.suppression(set, now); },
        [](MoraleMind& mind, double value, double now) { mind.set_suppression(value, now); });
    entries.read_only(
        "load", "What weighs on him in all.", Scope::soldier, Kind::number,
        [&core](std::uint64_t who, Value& out, std::string& error) {
            const MoraleMind* const mind = std::as_const(core).morale_of(soldier(who));
            if (!mind)
            {
                error = kNoMember;
                return false;
            }
            out = Value::num(mind->load(core.settings().morale, core.now()));
            return true;
        },
        "it is the sum of squad.damage_load, squad.loss_load and squad.leader_load; set those");
    entries.read_only(
        "break_chance", "The chance that he would have broken by now, 0 to 1.", Scope::soldier, Kind::number,
        [&core](std::uint64_t who, Value& out, std::string& error) {
            const MoraleMind* const mind = std::as_const(core).morale_of(soldier(who));
            if (!mind)
            {
                error = kNoMember;
                return false;
            }
            out = Value::num(mind->break_chance(core.settings().morale, core.surroundings(soldier(who), core.now()),
                                                core.now()));
            return true;
        },
        "it follows from his loads and morale.break_curve of npc-tactics.json; set those, or squad.morale");
    entries.read_only(
        "morale_since", "Game time his state of mind began.", Scope::soldier, Kind::number,
        member_get(core, [](const MemberView& view) { return Value::num(view.morale_since); }),
        "a time that has passed; setting squad.morale starts it anew");
    entries.read_only(
        "effect", "What his state of mind does to him.", Scope::soldier, Kind::table,
        member_get(core, [](const MemberView& view) { return effect_value(view.effect); }),
        "it is the row of morale.states in npc-tactics.json for squad.morale; set either of them");
    entries.property(
        "tokens", "Whose turn it is: a table with move, reload and shoot. True asks for the turn, false gives it back.",
        Scope::soldier, Kind::table,
        member_get(core,
                   [&core](const MemberView& view) {
                       Value out = Value::object();
                       for (const TokenName& token : kTokens)
                           out.set(token.name, Value::flag(core.has_token(view.who, token.token)));
                       return out;
                   }),
        [&core](std::uint64_t who, const Value& in, std::string& error) {
            if (core.groups().of(soldier(who)) == kNoSquad)
            {
                error = kNoMember;
                return false;
            }
            for (const auto& [name, value] : in.table)
                if (value.kind != Kind::boolean ||
                    std::none_of(std::begin(kTokens), std::end(kTokens),
                                 [&](const TokenName& token) { return name == token.name; }))
                {
                    error = "tokens takes move, reload and shoot as true or false";
                    return false;
                }
            for (const TokenName& token : kTokens)
            {
                const Value* const wanted = in.get(token.name);
                if (!wanted)
                    continue;
                if (!wanted->boolean)
                    core.drop_token(soldier(who), token.token);
                else if (!core.take_token(soldier(who), token.token, core.now()))
                {
                    error = std::string("it is not his turn: ") + token.name;
                    return false;
                }
            }
            return true;
        });
    entries.property(
        "target", "The enemy the squad gave him, an empty entity without one. Setting an empty one frees the choice.",
        Scope::soldier, Kind::entity,
        member_get(core, [&core](const MemberView& view) { return Value::ent(core.target_of(view.who)); }),
        [&core](std::uint64_t who, const Value& in, std::string& error) {
            return core.set_target(soldier(who), in.entity, error);
        });
    entries.property(
        "sector", "The point he watches, null without one. Setting null frees the choice.", Scope::soldier,
        Kind::none,
        member_get(core,
                   [&core](const MemberView& view) {
                       Vec3 point;
                       return core.sector_of(view.who, point) ? Value::vec(point) : Value{};
                   }),
        [&core](std::uint64_t who, const Value& in, std::string& error) {
            if (in.kind != Kind::vector && in.kind != Kind::none)
            {
                error = "a sector is a vector or null";
                return false;
            }
            return core.set_sector(soldier(who), in.kind == Kind::vector ? &in.vector : nullptr, error);
        });
    entries.property(
        "reservations",
        "What he holds, a list of tables. Setting a list gives back what it leaves out and asks for what is new.",
        Scope::soldier, Kind::list,
        [&core](std::uint64_t who, Value& out, std::string&) {
            out = Value::array();
            for (const Reservation& held : core.reservations().of(soldier(who)))
                out.add(reservation_value(held));
            return true;
        },
        [&core](std::uint64_t who, const Value& in, std::string& error) {
            std::vector<Reservation> wanted;
            for (const Value& item : in.list)
            {
                Reservation one;
                if (!reservation_from(item, soldier(who), core.now(), one, error))
                    return false;
                wanted.push_back(std::move(one));
            }
            for (const Reservation& held : core.reservations().of(soldier(who)))
                if (std::none_of(wanted.begin(), wanted.end(),
                                 [&](const Reservation& one) { return one.resource == held.resource; }))
                    core.reservations().release(soldier(who), held.resource);
            for (const Reservation& one : wanted)
                if (Handle holder = kNoHandle; !core.reserve(one, core.now(), &holder))
                {
                    error = one.resource + " is held by somebody else";
                    return false;
                }
            return true;
        });
    entries.read_only(
        "fire_slot", "His next burst in the covering fire.", Scope::soldier, Kind::table,
        member_get(core,
                   [&core](const MemberView& view) { return slot_value(core.fire_slot(view.who, core.now())); }),
        "bursts are planned for the whole base of fire so that no gap opens; set squad.fire_mode or squad.role");
}

void squad_entries(ScriptEntries& entries, Coordinator& core)
{
    entries.property(
        "leader", "Who commands, an empty entity while nobody does. The new one takes over the way he would after a "
                  "loss.",
        Scope::squad, Kind::entity, squad_get(core, [](const SquadView& view) { return Value::ent(view.leader); }),
        [&core](std::uint64_t who, const Value& in, std::string& error) {
            return core.set_leader(squad(who), in.entity, core.now(), error);
        });
    entries.property(
        "members", "Everybody who belongs to it. Setting a list moves men in, and those left out form a squad of "
                   "their own.",
        Scope::squad, Kind::list,
        [&core](std::uint64_t who, Value& out, std::string& error) {
            const Group* const group = core.groups().find(squad(who));
            if (!group)
            {
                error = kNoSuchSquad;
                return false;
            }
            out = Value::array();
            for (const GroupMember& member : group->members)
                if (member.believed_alive)
                    out.add(Value::ent(member.who));
            return true;
        },
        [&core](std::uint64_t who, const Value& in, std::string& error) {
            const Group* const group = core.groups().find(squad(who));
            std::vector<Handle> wanted;
            if (!group)
            {
                error = kNoSuchSquad;
                return false;
            }
            if (!handles_from(in, wanted, error))
                return false;
            if (wanted.empty())
            {
                error = "a squad needs at least 1 soldier";
                return false;
            }
            std::vector<MemberView> joining;
            for (const Handle one : wanted)
            {
                MemberView view;
                if (!core.view(one, core.now(), view))
                {
                    error = kNoMember;
                    return false;
                }
                const Group* const from = core.groups().find(view.squad);
                if (!from || from->team != group->team)
                {
                    error = "1 of them belongs to another side";
                    return false;
                }
                if (view.squad != squad(who))
                    joining.push_back(std::move(view));
            }
            std::vector<Handle> leaving;
            for (const GroupMember& member : group->members)
                if (std::find(wanted.begin(), wanted.end(), member.who) == wanted.end())
                    leaving.push_back(member.who);
            for (const MemberView& view : joining)
                core.join(squad(who), view.who, view.traits, core.now());
            if (!leaving.empty())
                core.split(squad(who), leaving, core.now());
            return true;
        });
    entries.property(
        "plan", "The running plan, empty without one. Setting a name starts it and keeps repairing it, empty ends it.",
        Scope::squad, Kind::text, squad_get(core, [](const SquadView& view) { return Value::str(view.plan); }),
        [&core](std::uint64_t who, const Value& in, std::string& error) {
            return core.force_plan(squad(who), in.text, core.now(), error);
        });
    entries.property(
        "step", "The running step of the plan.", Scope::squad, Kind::text,
        squad_get(core, [](const SquadView& view) { return Value::str(view.step); }),
        [&core](std::uint64_t who, const Value& in, std::string& error) {
            return core.set_step(squad(who), in.text, core.now(), error);
        });
    entries.property(
        "aggression", "-1 passive to 1 relentless.", Scope::squad, Kind::number,
        [&core](std::uint64_t who, Value& out, std::string& error) {
            const Group* const group = core.groups().find(squad(who));
            if (!group)
            {
                error = kNoSuchSquad;
                return false;
            }
            out = Value::num(group->aggression);
            return true;
        },
        [&core](std::uint64_t who, const Value& in, std::string& error) {
            const Group* const group = core.groups().find(squad(who));
            if (!group || !(in.number >= -1 && in.number <= 1))
            {
                error = group ? "aggression goes from -1 to 1" : kNoSuchSquad;
                return false;
            }
            core.level(squad(who), in.number, group->difficulty);
            return true;
        });
    entries.property(
        "difficulty", "0 easiest to 1 hardest. It scales human limits, never what the squad may know.", Scope::squad,
        Kind::number,
        [&core](std::uint64_t who, Value& out, std::string& error) {
            const Group* const group = core.groups().find(squad(who));
            if (!group)
            {
                error = kNoSuchSquad;
                return false;
            }
            out = Value::num(group->difficulty);
            return true;
        },
        [&core](std::uint64_t who, const Value& in, std::string& error) {
            const Group* const group = core.groups().find(squad(who));
            if (!group || !(in.number >= 0 && in.number <= 1))
            {
                error = group ? "difficulty goes from 0 to 1" : kNoSuchSquad;
                return false;
            }
            core.level(squad(who), group->aggression, in.number);
            return true;
        });
    entries.property(
        "pressure", "0 to 1, the share of attackers and pace allowed now.", Scope::squad, Kind::number,
        squad_get(core, [](const SquadView& view) { return Value::num(view.pressure); }),
        [&core](std::uint64_t who, const Value& in, std::string& error) {
            if (!core.groups().find(squad(who)) || !(in.number >= 0 && in.number <= 1))
            {
                error = core.groups().find(squad(who)) ? "pressure goes from 0 to 1" : kNoSuchSquad;
                return false;
            }
            core.pressure(squad(who), in.number);
            return true;
        });
    entries.property(
        "backup", "Help as the squad knows it: 0 none, 1 promised, 2 arrived, -1 failed.", Scope::squad, Kind::number,
        squad_get(core, [](const SquadView& view) { return Value::num(static_cast<double>(view.backup)); }),
        [&core](std::uint64_t who, const Value& in, std::string& error) {
            if (!core.groups().find(squad(who)) || !(in.number >= -1 && in.number <= 2))
            {
                error = core.groups().find(squad(who)) ? "backup is -1, 0, 1 or 2" : kNoSuchSquad;
                return false;
            }
            core.backup(squad(who), static_cast<int>(in.number), core.now());
            return true;
        });
    entries.property(
        "fire_mode", "Fire of the base: opening, sustain, aimed or hold. Setting an empty text gives it back to the "
                     "plan.",
        Scope::squad, Kind::text,
        squad_get(core, [](const SquadView& view) { return Value::str(fire_name(view.fire)); }),
        [&core](std::uint64_t who, const Value& in, std::string& error) {
            return core.force_fire(squad(who), in.text, core.now(), error);
        });
    entries.property(
        "plan_bias", "Added to the worth of plans, by plan name.", Scope::squad, Kind::table,
        [&core](std::uint64_t who, Value& out, std::string& error) {
            const Facts* const held = core.biases(squad(who));
            if (!held)
            {
                error = kNoSuchSquad;
                return false;
            }
            out = facts_value(*held);
            return true;
        },
        [&core](std::uint64_t who, const Value& in, std::string& error) {
            Facts wanted;
            if (!core.biases(squad(who)))
            {
                error = kNoSuchSquad;
                return false;
            }
            if (!facts_from(in, wanted, error))
                return false;
            for (const auto& [plan, worth] : wanted)
                if (!core.settings().planning.plan(plan))
                {
                    error = "npc-tactics.json has no plan " + plan;
                    return false;
                }
            core.bias(squad(who), std::move(wanted));
            return true;
        });
    entries.property(
        "features", "What the choice of a plan is made with. Setting a table fixes the members it names; an empty "
                    "table frees them all.",
        Scope::squad, Kind::table,
        [&core](std::uint64_t who, Value& out, std::string& error) {
            const Facts* const held = core.features(squad(who));
            if (!held)
            {
                error = kNoSuchSquad;
                return false;
            }
            out = facts_value(*held);
            return true;
        },
        [&core](std::uint64_t who, const Value& in, std::string& error) {
            Facts wanted;
            if (!core.features(squad(who)))
            {
                error = kNoSuchSquad;
                return false;
            }
            if (!facts_from(in, wanted, error))
                return false;
            core.override_features(squad(who), std::move(wanted));
            return true;
        });
    entries.read_only(
        "fixed_features", "The features that were set from outside.", Scope::squad, Kind::table,
        [&core](std::uint64_t who, Value& out, std::string& error) {
            const Facts* const held = core.overrides(squad(who));
            if (!held)
            {
                error = kNoSuchSquad;
                return false;
            }
            out = facts_value(*held);
            return true;
        },
        "it lists what squad.features was set to; set that");
    entries.read_only(
        "scores", "Every plan that could run now with its worth, the best first.", Scope::squad, Kind::list,
        [&core](std::uint64_t who, Value& out, std::string& error) {
            if (!core.groups().find(squad(who)))
            {
                error = kNoSuchSquad;
                return false;
            }
            out = Value::array();
            for (const PlanScore& score : core.scores(squad(who), core.now()))
                out.add(Value::object()
                            .set("plan", Value::str(score.plan->id))
                            .set("worth", Value::num(score.utility)));
            return true;
        },
        "worked out from squad.features and the plan's weights; set squad.plan_bias to change it");
    entries.read_only("state", "relaxed, suspicious, search or combat.", Scope::squad, Kind::text,
                      squad_get(core, [](const SquadView& view) { return Value::str(view.state); }),
                      "the alert belongs to the knowledge module; set knowledge.squad_alert");
    entries.read_only("team", "The side it fights for.", Scope::squad, Kind::number,
                      squad_get(core, [](const SquadView& view) { return Value::num(static_cast<double>(view.team)); }),
                      "a squad has the side of its men; set the team of a soldier in the game and he changes squads");
    entries.read_only(
        "command", "led, gap, taking or none, with the man who is next and since when.", Scope::squad, Kind::table,
        squad_get(core,
                  [](const SquadView& view) {
                      Value out = Value::object();
                      out.set("state", Value::str(command_name(view.command))).set("next", Value::ent(view.next));
                      out.set("since", Value::num(view.command_since));
                      return out;
                  }),
        "it follows from who is alive and who leads; set squad.leader");
    entries.read_only(
        "plan_progress", "How far the plan is: progress 0 to 1, plan_since, step_since and forced.", Scope::squad,
        Kind::table,
        squad_get(core,
                  [](const SquadView& view) {
                      Value out = Value::object();
                      out.set("progress", Value::num(view.progress)).set("plan_since", Value::num(view.plan_since));
                      out.set("step_since", Value::num(view.step_since)).set("forced", Value::flag(view.forced));
                      return out;
                  }),
        "it is measured time; set squad.plan or squad.step");
    entries.read_only(
        "last_repair", "The last thing that went wrong with the plan and what was done about it.", Scope::squad,
        Kind::table,
        squad_get(core,
                  [](const SquadView& view) {
                      Value out = Value::object();
                      out.set("failure", Value::str(view.last_failure)).set("repair", Value::str(view.last_repair));
                      return out;
                  }),
        "a record of what happened");
    entries.read_only(
        "fire", "The covering fire: silent, silence_bound, keeps_bound and held_down.", Scope::squad, Kind::table,
        squad_get(core,
                  [](const SquadView& view) {
                      Value out = Value::object();
                      out.set("silent", Value::num(view.silent)).set("silence_bound", Value::num(view.silence_bound));
                      out.set("keeps_bound", Value::flag(view.keeps_bound));
                      out.set("held_down", Value::flag(view.held_down));
                      return out;
                  }),
        "measured from the bursts; the bound is fire.sustain.silence_s of npc-tactics.json");
    entries.read_only(
        "moment", "What the squad waits for or can use: opening, ability, waits and shooters.", Scope::squad,
        Kind::table,
        squad_get(core,
                  [](const SquadView& view) {
                      Value out = Value::object();
                      out.set("opening", Value::num(view.opening)).set("waits", Value::flag(view.waits));
                      out.set("shooters", Value::num(view.shooters)).set("ability", Value::num(view.ability));
                      return out;
                  }),
        "measured from the enemies; trigger, force_plan and the difficulty change it");
    entries.read_only(
        "challenge", "-1 to 1, how hard the players it knows have to be pressed by what was learned of them.",
        Scope::squad, Kind::number,
        squad_get(core, [](const SquadView& view) { return Value::num(view.challenge); }),
        "learned by the knowledge module");
    entries.read_only(
        "condition", "Strength, losses and threat as the squad believes them.", Scope::squad, Kind::table,
        [&core](std::uint64_t who, Value& out, std::string& error) {
            SquadService::Condition facts;
            if (!core.condition(squad(who), core.now(), facts))
            {
                error = kNoSuchSquad;
                return false;
            }
            out = condition_value(facts);
            return true;
        },
        "a summary of squad.members, squad.morale of each man and the contacts of the knowledge module; set those");
    entries.property(
        "roles", "Soldier by role: a list of tables with soldier, role and element. Setting a list gives out roles.",
        Scope::squad, Kind::list,
        [&core](std::uint64_t who, Value& out, std::string& error) {
            const Group* const group = core.groups().find(squad(who));
            if (!group)
            {
                error = kNoSuchSquad;
                return false;
            }
            out = Value::array();
            for (const GroupMember& member : group->members)
            {
                MemberView view;
                if (!member.believed_alive || !core.view(member.who, core.now(), view))
                    continue;
                out.add(Value::object()
                            .set("soldier", Value::ent(member.who))
                            .set("role", Value::str(view.role))
                            .set("element", Value::num(static_cast<double>(view.element))));
            }
            return true;
        },
        [&core](std::uint64_t who, const Value& in, std::string& error) {
            for (const Value& item : in.list)
            {
                const Handle one = item.entity_or("soldier", kNoHandle);
                if (one == kNoHandle || core.groups().of(one) != squad(who))
                {
                    error = "each entry needs a soldier of this squad";
                    return false;
                }
                if (const std::string_view role = item.text_or("role", "");
                    !role.empty() && !core.set_role(one, role, core.now(), error))
                    return false;
                if (const Value* const element = item.get("element"); element && element->kind == Kind::number)
                    if (!core.set_element(one, static_cast<int>(element->number), error))
                        return false;
            }
            return true;
        });
}

void global_entries(ScriptEntries& entries, Coordinator& core)
{
    entries.read_only(
        "count", "How many squads there are.", Scope::global, Kind::number,
        [&core](std::uint64_t, Value& out, std::string&) {
            out = Value::num(static_cast<double>(core.groups().ids().size()));
            return true;
        },
        "a count; use squad.create, squad.merge and squad.split");
    entries.read_only(
        "reservation_count", "How many spots, ways and doorways are held.", Scope::global, Kind::number,
        [&core](std::uint64_t, Value& out, std::string&) {
            out = Value::num(static_cast<double>(core.reservations().size()));
            return true;
        },
        "a count; use squad.reserve and squad.release");
    using S = ScriptEntries;
    entries.query("squads", "The numbers of all squads.", {}, Kind::list,
                  [&core](const Value&, Value& out, std::string&) {
                      out = Value::array();
                      for (const SquadId id : core.groups().ids())
                          out.add(Value::num(static_cast<double>(id)));
                      return true;
                  });
    entries.query("plans", "Every plan of the library with the states it is made for.", {}, Kind::list,
                  [&core](const Value&, Value& out, std::string&) {
                      out = Value::array();
                      for (const PlanTemplate& plan : core.settings().planning.plans)
                      {
                          Value states = Value::array();
                          for (const std::string& state : plan.states)
                              states.add(Value::str(state));
                          out.add(Value::object().set("plan", Value::str(plan.id)).set("states", std::move(states)));
                      }
                      return true;
                  });
    entries.query("tuning", "A value of the aggression or difficulty profile as it is in force for a squad.",
                  {S::needs("squad", Kind::number), S::needs("key", Kind::text)}, Kind::number,
                  [&core](const Value& args, Value& out, std::string& error) {
                      const std::string_view key = args.text_or("key", "");
                      if (!core.groups().find(squad_arg(args)))
                      {
                          error = kNoSuchSquad;
                          return false;
                      }
                      if (!core.settings().tactics.aggression.has(key) && !core.settings().tactics.difficulty.has(key))
                      {
                          error = "no profile has the key " + std::string(key);
                          return false;
                      }
                      out = Value::num(core.tuning(squad_arg(args), key, 0));
                      return true;
                  });
    entries.query("assignment",
                  "Whether the squad has shared out who answers an event of the list ready, and whether it is this "
                  "soldier: shared, answers and spot.",
                  {S::needs("soldier", Kind::entity), S::needs("event", Kind::text)}, Kind::table,
                  [&core](const Value& args, Value& out, std::string& error) {
                      const Handle who = args.entity_or("soldier", kNoHandle);
                      const std::string_view event = args.text_or("event", "");
                      if (core.groups().of(who) == kNoSquad)
                      {
                          error = "the soldier is in no squad";
                          return false;
                      }
                      const std::vector<ReadyAnswer>& ready = core.settings().ready;
                      if (std::none_of(ready.begin(), ready.end(),
                                       [&](const ReadyAnswer& row) { return row.event == event; }))
                      {
                          error = "npc-tactics.json has no prepared answer to " + std::string(event);
                          return false;
                      }
                      Assignment found;
                      const bool shared = core.assignment_of(who, event, found);
                      out = Value::object();
                      out.set("shared", Value::flag(shared)).set("answers", Value::flag(found.answers));
                      out.set("spot", Value::num(static_cast<double>(found.spot)));
                      return true;
                  });
    entries.query("conflict", "Who keeps a soldier from using something, an empty entity when nobody does.",
                  {S::needs("soldier", Kind::entity), S::needs("resource", Kind::text)}, Kind::entity,
                  [&core](const Value& args, Value& out, std::string&) {
                      out = Value::ent(core.reservations().conflict(
                          args.text_or("resource", ""), args.entity_or("soldier", kNoHandle), core.now()));
                      return true;
                  });
}

void command_entries(ScriptEntries& entries, Coordinator& core)
{
    using S = ScriptEntries;
    entries.command("create", "A new squad for a side. Move soldiers in by setting squad.squad.",
                    {S::needs("team", Kind::number)}, Kind::number,
                    [&core](const Value& args, Value& out, std::string&) {
                        out = Value::num(static_cast<double>(
                            core.create(static_cast<int>(args.number_or("team", 0)), core.now())));
                        return true;
                    });
    entries.command("end_orders", "Orders given from outside stop holding the squad, it plans for itself again.",
                    {S::needs("squad", Kind::number)}, Kind::none,
                    [&core](const Value& args, Value&, std::string& error) {
                        if (core.end_orders(squad_arg(args)))
                            return true;
                        error = kNoSuchSquad;
                        return false;
                    });
    entries.command("give_order",
                    "Orders 1 soldier, or a whole squad when no soldier is named. Returns the order's number.",
                    {S::takes("squad", Kind::number), S::takes("addressee", Kind::entity),
                     S::needs("verb", Kind::text), S::takes("position", Kind::vector),
                     S::takes("watch", Kind::vector), S::takes("target", Kind::entity),
                     S::takes("issuer", Kind::entity), S::takes("seconds", Kind::number, "how long it holds"),
                     S::takes("priority", Kind::number, "above 0: also holds in a fight and cannot be refused"),
                     S::takes("exposure_budget", Kind::number), S::takes("wait_for_token", Kind::boolean),
                     S::takes("intent", Kind::text,
                              "stealth: he goes unheard, decoy: he stays in view and fires, empty: as he likes")},
                    Kind::number, [&core](const Value& args, Value& out, std::string& error) {
                        Order order;
                        if (!order_from(args, order, error))
                            return false;
                        order.squad = squad_arg(args);
                        if (const double seconds = args.number_or("seconds", 0); seconds > 0)
                            order.expires = core.now() + seconds;
                        const std::uint64_t id = core.give_order(order, core.now());
                        if (id == 0)
                        {
                            error = "nobody there to take the order";
                            return false;
                        }
                        out = Value::num(static_cast<double>(id));
                        return true;
                    });
    entries.command("force_plan", "Starts a plan whatever the squad would choose.",
                    {S::needs("squad", Kind::number), S::needs("plan", Kind::text)}, Kind::none,
                    [&core](const Value& args, Value&, std::string& error) {
                        return core.force_plan(squad_arg(args), args.text_or("plan", ""), core.now(), error);
                    });
    entries.command("abort_plan", "Ends the running plan. The squad chooses again.",
                    {S::needs("squad", Kind::number)}, Kind::none,
                    [&core](const Value& args, Value&, std::string& error) {
                        return core.abort_plan(squad_arg(args), core.now(), error);
                    });
    entries.command("do", "Starts the plan that npc-tactics.json names for a word under ordered_plans.",
                    {S::needs("squad", Kind::number), S::needs("what", Kind::text)}, Kind::none,
                    [&core](const Value& args, Value&, std::string& error) {
                        return core.order_plan(squad_arg(args), args.text_or("what", ""), core.now(), error);
                    });
    entries.command("start_search", "The squad searches where the enemy was believed last.",
                    {S::needs("squad", Kind::number)}, Kind::none,
                    [&core](const Value& args, Value&, std::string& error) {
                        return core.order_plan(squad_arg(args), "search", core.now(), error);
                    });
    entries.command("start_clearing", "The squad clears the rooms around it, 1 doorway after another.",
                    {S::needs("squad", Kind::number)}, Kind::none,
                    [&core](const Value& args, Value&, std::string& error) {
                        return core.order_plan(squad_arg(args), "clearing", core.now(), error);
                    });
    entries.command("trigger", "Starts the drill for a trigger, such as contact, if the library has one.",
                    {S::needs("squad", Kind::number), S::needs("what", Kind::text)}, Kind::none,
                    [&core](const Value& args, Value&, std::string& error) {
                        const std::string_view what = args.text_or("what", "");
                        if (!core.groups().find(squad_arg(args)) || core.settings().planning.triggered(what).empty())
                        {
                            error = core.groups().find(squad_arg(args)) ? "no plan has that trigger" : kNoSuchSquad;
                            return false;
                        }
                        core.trigger(squad_arg(args), what);
                        return true;
                    });
    entries.command("merge", "The men of the second squad join the first.",
                    {S::needs("into", Kind::number), S::needs("joining", Kind::number),
                     S::takes("loss_carry", Kind::number, "0 to 1, how much of the losses goes along")},
                    Kind::none, [&core](const Value& args, Value&, std::string& error) {
                        const Group* const into = core.groups().find(squad_arg(args, "into"));
                        const Group* const joining = core.groups().find(squad_arg(args, "joining"));
                        if (!into || !joining || into == joining || into->team != joining->team)
                        {
                            error = "it takes 2 different squads of the same side";
                            return false;
                        }
                        return core.merge(into->id, joining->id, clamp01(args.number_or("loss_carry", 0)), core.now());
                    });
    entries.command("split", "The listed men leave and form a squad of their own. Returns its number.",
                    {S::needs("squad", Kind::number), S::needs("soldiers", Kind::list)}, Kind::number,
                    [&core](const Value& args, Value& out, std::string& error) {
                        std::vector<Handle> leaving;
                        if (!handles_from(*args.get("soldiers"), leaving, error))
                            return false;
                        const SquadId id = core.split(squad_arg(args), leaving, core.now());
                        if (id == kNoSquad)
                        {
                            error = "some, but not all, of its men have to leave";
                            return false;
                        }
                        out = Value::num(static_cast<double>(id));
                        return true;
                    });
    entries.command("rally", "Somebody who can rallies the broken men around him.",
                    {S::needs("squad", Kind::number), S::takes("by", Kind::entity)}, Kind::none,
                    [&core](const Value& args, Value&, std::string& error) {
                        return core.rally(squad_arg(args), args.entity_or("by", kNoHandle), core.now(), error);
                    });
    entries.command("break_contact", "The squad withdraws under its own fire.", {S::needs("squad", Kind::number)},
                    Kind::none, [&core](const Value& args, Value&, std::string& error) {
                        return core.break_contact(squad_arg(args), core.now(), error);
                    });
    entries.command("reserve", "Keeps a spot, way or doorway for a soldier.",
                    {S::needs("soldier", Kind::entity), S::needs("resource", Kind::text),
                     S::needs("seconds", Kind::number), S::takes("purpose", Kind::text),
                     S::takes("priority", Kind::number), S::takes("blocks", Kind::list)},
                    Kind::none, [&core](const Value& args, Value&, std::string& error) {
                        Reservation wanted;
                        if (!reservation_from(args, args.entity_or("soldier", kNoHandle), core.now(), wanted, error))
                            return false;
                        Handle holder = kNoHandle;
                        if (core.reserve(wanted, core.now(), &holder))
                            return true;
                        error = wanted.resource + " is held by somebody else";
                        return false;
                    });
    entries.command("release", "Gives a reservation back, or all of them when none is named.",
                    {S::needs("soldier", Kind::entity), S::takes("resource", Kind::text)}, Kind::none,
                    [&core](const Value& args, Value&, std::string&) {
                        const Handle who = args.entity_or("soldier", kNoHandle);
                        if (const std::string_view what = args.text_or("resource", ""); !what.empty())
                            core.reservations().release(who, what);
                        else
                            core.reservations().release_all(who);
                        return true;
                    });
    const auto token_command = [&](const char* name, const char* about, bool take) {
        entries.command(name, about, {S::needs("soldier", Kind::entity), S::needs("token", Kind::text)}, Kind::none,
                        [&core, take](const Value& args, Value&, std::string& error) {
                            const Handle who = args.entity_or("soldier", kNoHandle);
                            for (const TokenName& token : kTokens)
                            {
                                if (args.text_or("token", "") != token.name)
                                    continue;
                                if (!take)
                                    core.drop_token(who, token.token);
                                else if (!core.take_token(who, token.token, core.now()))
                                {
                                    error = "it is not his turn";
                                    return false;
                                }
                                return true;
                            }
                            error = "a token is move, reload or shoot";
                            return false;
                        });
    };
    token_command("grant_token", "Gives a soldier his turn to move, reload or shoot, when the squad can spare him.",
                  true);
    token_command("release_token", "Takes the turn back.", false);
}

void event_entries(ScriptEntries& entries)
{
    using S = ScriptEntries;
    const auto number = [](const char* name) { return S::needs(name, Kind::number); };
    const auto text = [](const char* name) { return S::needs(name, Kind::text); };
    entries.event("squad.created", "A squad exists.", {});
    entries.event("squad.ended", "Nobody is left in it.", {});
    entries.event("squad.joined", "Source joined.", {number("from")});
    entries.event("squad.left", "Source left.", {});
    entries.event("squad.merged", "The men of another squad joined.", {number("from"), number("joined")});
    entries.event("squad.split", "It came out of another squad.", {number("from"), number("count")});
    entries.event("squad.state", "Its alert changed.", {text("state")});
    entries.event("squad.level", "Its aggression or difficulty changed.", {number("aggression"), number("difficulty")});
    entries.event("squad.backup", "What it knows about help changed.", {number("state")});
    entries.event("squad.command_gap", "It noticed that nobody leads.", {});
    entries.event("squad.next_leader", "Source is about to take over.", {number("delay")});
    entries.event("squad.leader", "Source leads now.", {});
    entries.event("squad.plan", "A plan began.", {text("plan"), number("men"), number("forced")});
    entries.event("squad.plan_end", "A plan ended.", {text("plan"), text("reason")});
    entries.event("squad.step", "A step of the plan began. Only built while somebody watches it.",
                  {text("plan"), text("step")});
    entries.event("squad.repair", "Something went wrong and the plan was repaired.",
                  {text("plan"), text("step"), text("failure"), text("repair")});
    entries.event("squad.deployed", "Source sent out a machine: it exists and is the subject, or it has left his hand.",
                  {text("what")});
    entries.event("squad.deploy_refused", "Source was chosen to send one out and could not.",
                  {text("what"), text("reason")});
    entries.event("squad.order_active", "Subject has heard his order and acts on it.",
                  {number("id"), text("verb"), text("role"), text("intent")});
    entries.event("squad.flank", "Source has finished his way around the enemy, or failed.", {number("success")});
    entries.event("squad.waits", "The squad holds the next step back until its moment comes.",
                  {number("seconds"), text("plan")});
    entries.event("squad.order_done", "Source reports the end of his order.",
                  {number("id"), number("success"), text("verb"), text("reason")});
    entries.event("squad.collapse", "Too many men are broken, everybody withdraws.", {number("broken_share")});
    entries.event("squad.fire_gap", "Too few men can shoot to keep the enemy down.",
                  {number("shooters"), number("bound")});
    entries.event("squad.traits", "The traits of source changed.", {text("row")});
    entries.event("squad.reservation_lost", "Source lost something to subject.", {text("resource"), text("purpose")});
    entries.event("order.", "Source gives an order. The last part of the kind is the verb. `news`: how many men it "
                            "tells something they do not do already. At 0 nobody says it aloud.",
                  {number("id"), number("count"), text("role"), text("place"), text("plan"), text("step"),
                   number("standing"), number("insists"), text("intent"), number("news")});
    entries.event("acknowledge.moving", "Source goes.",
                  {number("id"), text("verb"), number("delayed"), number("news")});
    entries.event("acknowledge.plain", "Source understood.",
                  {number("id"), text("verb"), number("delayed"), number("news")});
    entries.event("cannot_comply.", "Source refuses: broken, pinned, too_dangerous or no_safe_route.",
                  {number("id"), text("verb")});
    entries.event("morale.", "The state of mind of source: shaken, emboldened, steady, rallied, breaking, panic, "
                             "withdrawing or rally_call.",
                  {number("load"), number("confidence"), number("suppression")});
    entries.event("taking_fire.pinned", "Source is pinned.",
                  {number("load"), number("confidence"), number("suppression")});
    entries.event("casualty.down", "The squad understood that subject is dead.", {number("living")});
    entries.event("casualty.leader_down", "The squad understood that its leader is dead.", {number("living")});
    entries.event("casualty.last_survivor", "Nobody answered source, he believes that he is alone.", {});
    entries.event("status.call", "Source asks who is still there.", {});
    entries.event("succession.taking_command", "Source says that he leads now.", {});
}
} // namespace

Value order_value(const Order& order)
{
    Value out = Value::object();
    out.set("id", Value::num(static_cast<double>(order.id)));
    out.set("squad", Value::num(static_cast<double>(order.squad)));
    out.set("issuer", Value::ent(order.issuer)).set("addressee", Value::ent(order.addressee));
    out.set("verb", Value::str(order.verb)).set("plan", Value::str(order.plan)).set("step", Value::str(order.step));
    out.set("role", Value::str(order.role)).set("fallback", Value::str(order.fallback));
    out.set("place", Value::str(order.place)).set("target", Value::ent(order.target));
    out.set("intent", Value::str(order.intent));
    if (order.has_position)
        out.set("position", Value::vec(order.position));
    if (order.has_watch)
        out.set("watch", Value::vec(order.watch));
    out.set("issued", Value::num(order.issued)).set("act_at", Value::num(order.act_at));
    out.set("expires", Value::num(order.expires)).set("exposure_budget", Value::num(order.exposure_budget));
    out.set("priority", Value::num(static_cast<double>(order.priority)));
    out.set("wait_for_token", Value::flag(order.wait_for_token));
    return out;
}

bool order_from(const Value& table, Order& out, std::string& error)
{
    out.verb = std::string(table.text_or("verb", ""));
    if (out.verb.empty())
    {
        error = "an order needs a verb";
        return false;
    }
    out.issuer = table.entity_or("issuer", kNoHandle);
    out.addressee = table.entity_or("addressee", kNoHandle);
    out.plan = std::string(table.text_or("plan", ""));
    out.step = std::string(table.text_or("step", ""));
    out.role = std::string(table.text_or("role", ""));
    out.fallback = std::string(table.text_or("fallback", ""));
    out.place = std::string(table.text_or("place", ""));
    out.intent = std::string(table.text_or("intent", ""));
    out.target = table.entity_or("target", kNoHandle);
    out.has_position = vector_of(table, "position", out.position);
    out.has_watch = vector_of(table, "watch", out.watch);
    out.expires = table.number_or("expires", 0);
    out.exposure_budget = table.number_or("exposure_budget", 0);
    out.priority = static_cast<int>(table.number_or("priority", 0));
    out.wait_for_token = table.flag_or("wait_for_token", false);
    return true;
}

Value traits_value(const TraitRow& row)
{
    Value out = Value::object();
    out.set("id", Value::str(row.id));
    for (const NumberTrait& trait : kNumberTraits)
        out.set(trait.name, Value::num(row.*trait.at));
    for (const FlagTrait& trait : kFlagTraits)
        out.set(trait.name, Value::flag(row.*trait.at));
    out.set("backup_requests", Value::str(row.backup_requests));
    return out;
}

bool traits_from(const Value& table, TraitRow& row, std::string& error)
{
    for (const auto& [name, value] : table.table)
    {
        bool known = false;
        for (const NumberTrait& trait : kNumberTraits)
            if (name == trait.name && value.kind == Kind::number)
            {
                row.*trait.at = value.number;
                known = true;
            }
        for (const FlagTrait& trait : kFlagTraits)
            if (name == trait.name && value.kind == Kind::boolean)
            {
                row.*trait.at = value.boolean;
                known = true;
            }
        if (name == "backup_requests" && value.kind == Kind::text)
        {
            row.backup_requests = value.text;
            known = true;
        }
        // The row a table was read from comes back with it.
        if (name == "id" && value.kind == Kind::text)
            known = true;
        if (!known)
        {
            error = "no trait " + name + " of that kind";
            return false;
        }
    }
    return true;
}

void register_squad(Registry& registry, Coordinator& core, Problems* problems)
{
    ScriptEntries entries(registry, "squad", problems);
    soldier_entries(entries, core);
    squad_entries(entries, core);
    global_entries(entries, core);
    command_entries(entries, core);
    event_entries(entries);
}

void register_squad_names(Registry& registry, Coordinator& core,
                          std::function<SquadId(std::string_view name, int team)> named,
                          std::function<std::string(SquadId squad)> name_of, Problems* problems)
{
    ScriptEntries entries(registry, "squad", problems);
    using S = ScriptEntries;
    entries.query("by_name", "The squad with this squad name of the map, 0 when there is none.",
                  {S::needs("name", Kind::text), S::needs("team", Kind::number)}, Kind::number,
                  [named = std::move(named)](const Value& args, Value& out, std::string&) {
                      out = Value::num(static_cast<double>(
                          named(args.text_or("name", ""), static_cast<int>(args.number_or("team", 0)))));
                      return true;
                  });
    entries.query("name_of", "The squad name a squad has in the engine, empty for a soldier alone.",
                  {S::needs("squad", Kind::number)}, Kind::text,
                  [&core, name_of = std::move(name_of)](const Value& args, Value& out, std::string& error) {
                      const double given = args.number_or("squad", 0);
                      const SquadId squad =
                          given >= 1 && given <= 4294967295.0 ? static_cast<SquadId>(given) : kNoSquad;
                      if (!core.groups().find(squad))
                      {
                          error = kNoSuchSquad;
                          return false;
                      }
                      out = Value::str(name_of(squad));
                      return true;
                  });
}

void register_deploys(Registry& registry,
                      std::function<bool(Handle npc, std::string_view what, const Vec3* at, std::string& error)> send,
                      Problems* problems)
{
    ScriptEntries entries(registry, "squad", problems);
    using S = ScriptEntries;
    entries.command("deploy",
                    "A soldier sends out a machine now, as his squad has him do it in a fight. What there is: deploys "
                    "in npc-tactics.json. 1 he throws needs an enemy, and squad.deployed or "
                    "squad.deploy_refused tells whether it left his hand.",
                    {S::needs("npc", Kind::entity), S::needs("what", Kind::text),
                     S::takes("at", Kind::vector, "left out: at his enemy")},
                    Kind::none, [send = std::move(send)](const Value& args, Value&, std::string& error) {
                        const Vec3 at = args.vector_or("at", Vec3{});
                        return send(args.entity_or("npc", kNoHandle), args.text_or("what", ""),
                                    args.get("at") ? &at : nullptr, error);
                    });
}
} // namespace npci
