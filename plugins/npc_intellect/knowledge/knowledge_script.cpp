// What script can read, set and call of the knowledge module. Every setter takes the module's own way: a position
// set here is a fact somebody was told by script, an alert level is a step of the ladder.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../actuation/actuation_api.hpp"
#include "knowledge_board.hpp"
#include "script_entries.hpp"

namespace npci
{
namespace
{
using Kind = Value::Kind;

Value number_value(double value)
{
    return Value::num(value);
}

Value contact_value(const Contact& contact, double now)
{
    Value out = Value::object();
    out.set("who", Value::ent(contact.who));
    out.set("position", Value::vec(contact.position));
    out.set("velocity", Value::vec(contact.velocity));
    out.set("error", number_value(static_cast<double>(contact.error_radius)));
    out.set("confidence", number_value(contact.confidence));
    out.set("first", number_value(contact.first));
    out.set("perceived", number_value(contact.perceived));
    out.set("age", number_value(now - contact.perceived));
    out.set("last_seen", number_value(contact.last_seen));
    out.set("by", Value::str(known_by_name(contact.by)));
    out.set("told_by", contact.told_by != kNoHandle ? Value::ent(contact.told_by) : Value());
    out.set("hops", number_value(contact.hops));
    out.set("visible", Value::flag(contact.visible));
    out.set("disputed", Value::flag(contact.disputed));
    out.set("threat", number_value(contact.threat));
    out.set("threat_class", Value::str(contact.threat_class));
    return out;
}

Value contacts_value(const std::vector<Contact>& contacts, double now)
{
    Value out = Value::array();
    for (const Contact& contact : contacts)
        out.add(contact_value(contact, now));
    return out;
}

Value threats_value(const std::vector<Threat>& threats)
{
    Value out = Value::array();
    for (const Threat& threat : threats)
        out.add(Value::object()
                    .set("who", Value::ent(threat.who))
                    .set("position", Value::vec(threat.position))
                    .set("error", number_value(static_cast<double>(threat.error_radius)))
                    .set("perceived", number_value(threat.perceived))
                    .set("certainty", number_value(threat.certainty)));
    return out;
}

Value fact_value(const Fact& fact, double now)
{
    return Value::object()
        .set("kind", Value::str(fact.kind))
        .set("subject", number_value(static_cast<double>(fact.subject)))
        .set("position", Value::vec(fact.position))
        .set("value", number_value(fact.value))
        .set("confidence", number_value(fact.confidence))
        .set("time", number_value(fact.time))
        .set("age", number_value(now - fact.time))
        .set("source", Value::str(known_by_name(fact.by)))
        .set("told_by", fact.told_by != kNoHandle ? Value::ent(fact.told_by) : Value());
}

Value facts_value(const std::vector<Fact>& facts, double now)
{
    Value out = Value::array();
    for (const Fact& fact : facts)
        out.add(fact_value(fact, now));
    return out;
}

Value alert_value(const AlertState& state)
{
    return Value::object()
        .set("level", Value::str(alert_name(state.level)))
        .set("suspicion", number_value(state.suspicion * 100))
        .set("disturbances", number_value(state.disturbances))
        .set("search", number_value(state.search))
        .set("since", number_value(state.since))
        .set("cause", state.has_cause ? Value::vec(state.cause) : Value());
}

Value belief_value(const Belief& belief)
{
    Value places = Value::array();
    for (const BeliefPlace& place : belief.places)
        places.add(Value::object()
                       .set("id", number_value(place.id))
                       .set("position", Value::vec(place.position))
                       .set("weight", number_value(place.weight))
                       .set("cleared", Value::flag(place.cleared)));
    return Value::object()
        .set("who", Value::ent(belief.who))
        .set("position", Value::vec(belief.centre))
        .set("error", number_value(static_cast<double>(belief.radius)))
        .set("uncertainty", number_value(belief.uncertainty))
        .set("lost", Value::flag(belief.lost))
        .set("since", number_value(belief.since))
        .set("places", std::move(places));
}

Value sectors_value(const SearchState& state)
{
    Value out = Value::array();
    for (const SearchSector& sector : state.sectors)
        out.add(Value::object()
                    .set("id", number_value(sector.id))
                    .set("spots", number_value(sector.spots))
                    .set("seen", number_value(sector.seen))
                    .set("clear", Value::flag(sector.clear))
                    .set("reported", Value::flag(sector.reported >= 0))
                    .set("reported_at", number_value(sector.reported)));
    return out;
}

Value search_value(const SearchState& state)
{
    return Value::object()
        .set("phase", Value::str(search_name(state.phase)))
        .set("target", state.target != kNoHandle ? Value::ent(state.target) : Value())
        .set("started", number_value(state.started))
        .set("last_evidence", number_value(state.last_evidence))
        .set("uncertainty", number_value(state.uncertainty))
        .set("sectors", sectors_value(state));
}

Value resources_value(Handle who, const ResourceEstimate& estimate)
{
    return Value::object()
        .set("who", Value::ent(who))
        .set("reloading", number_value(estimate.reloading))
        .set("magazine", number_value(estimate.magazine))
        .set("hurt", number_value(estimate.hurt))
        .set("ability_ready", number_value(estimate.ability_ready))
        .set("ability_seen", Value::flag(estimate.ability_seen))
        .set("reload_left", number_value(estimate.reload_left))
        .set("healing", number_value(estimate.healing))
        .set("heal_left", number_value(estimate.heal_left))
        .set("shield", number_value(estimate.shield))
        .set("shield_known", Value::flag(estimate.shield_known))
        .set("shield_broken", number_value(estimate.shield_broken))
        .set("confidence", number_value(estimate.confidence));
}

Value awareness_value(Handle who, const Awareness& state)
{
    return Value::object()
        .set("who", Value::ent(who))
        .set("level", number_value(state.level))
        .set("aimed_at", Value::flag(state.aimed_at))
        .set("pre_aimed", Value::flag(state.pre_aimed))
        .set("pre_aimed_since", number_value(state.pre_aimed_since))
        .set("unaware", Value::flag(state.unaware));
}

Value weapon_value(const SeenWeapon& weapon)
{
    return Value::object()
        .set("name", Value::str(weapon.name))
        .set("weapon_class", Value::str(weapon.weapon_class))
        .set("magazine", number_value(weapon.magazine))
        .set("reload_time", number_value(weapon.reload_time))
        .set("seen_at", number_value(weapon.seen_at))
        .set("confidence", number_value(weapon.confidence));
}

Value curve_value(const WeaponFacts& facts, double confidence)
{
    return Value::object()
        .set("damage_near", number_value(facts.damage_near))
        .set("damage_far", number_value(facts.damage_far))
        .set("near_distance", number_value(facts.near_distance))
        .set("far_distance", number_value(facts.far_distance))
        .set("range", number_value(facts.range))
        .set("shots_per_second", number_value(facts.shots_per_second))
        .set("confidence", number_value(confidence));
}

Value watched_value(const std::vector<WatchedSoldier>& soldiers)
{
    Value out = Value::array();
    for (const WatchedSoldier& row : soldiers)
        out.add(awareness_value(row.soldier, row.state));
    return out;
}

Value habits_value(Handle player, const std::vector<Habit>& habits)
{
    Value out = Value::array();
    for (const Habit& habit : habits)
        out.add(Value::object()
                    .set("player", Value::ent(player))
                    .set("what", Value::str(habit.what))
                    .set("share", number_value(habit.share))
                    .set("confidence", number_value(habit.confidence)));
    return out;
}

Value observations_value(const std::vector<Observation>& records)
{
    Value out = Value::array();
    for (const Observation& record : records)
        out.add(Value::object()
                    .set("observer", Value::ent(record.observer))
                    .set("squad", number_value(record.squad))
                    .set("player", Value::ent(record.player))
                    .set("time", number_value(record.time))
                    .set("by", Value::str(known_by_name(record.by)))
                    .set("what", Value::str(record.what))
                    .set("amount", number_value(record.amount))
                    .set("victim", record.victim != kNoHandle ? Value::ent(record.victim) : Value())
                    .set("weapon_class", Value::str(record.weapon_class))
                    .set("position", Value::vec(record.position))
                    .set("error", number_value(static_cast<double>(record.error_radius)))
                    .set("confidence", number_value(record.confidence)));
    return out;
}

bool share(double value)
{
    return value >= 0 && value <= 1;
}

// A whole number that fits an id.
// The entities of the list `soldiers`.
std::vector<Handle> handles_of(const Value& args)
{
    std::vector<Handle> out;
    if (const Value* const all = args.get("soldiers"))
        for (const Value& soldier : all->list)
            if (soldier.kind == Kind::entity)
                out.push_back(soldier.entity);
    return out;
}

bool id_of(const Value& table, std::string_view name, std::uint32_t& out)
{
    const double value = table.number_or(name, -1);
    if (!(value >= 0 && value <= static_cast<double>(std::numeric_limits<std::uint32_t>::max())) ||
        value != std::floor(value))
        return false;
    out = static_cast<std::uint32_t>(value);
    return true;
}

// What script says about an opponent: who, position, and if it likes error and confidence.
struct Told
{
    Handle who = kNoHandle;
    Vec3 position;
    float error_radius = 0;
    double confidence = 1;
};

bool told_from(const Value& in, Told& out, std::string& error)
{
    out.who = in.entity_or("who", kNoHandle);
    const double radius = in.number_or("error", 0);
    out.confidence = in.number_or("confidence", 1);
    if (out.who == kNoHandle || !vector_of(in, "position", out.position))
        error = "needs the entity who and the vector position";
    else if (!(radius >= 0) || !std::isfinite(radius))
        error = "error is a distance of 0 or more";
    else if (!(out.confidence > 0 && out.confidence <= 1))
        error = "confidence is above 0 and at most 1";
    else
    {
        out.error_radius = static_cast<float>(radius);
        return true;
    }
    return false;
}

bool told_list(const Value& in, std::vector<Told>& out, std::string& error)
{
    for (const Value& row : in.list)
    {
        Told told;
        if (!told_from(row, told, error))
            return false;
        out.push_back(told);
    }
    return true;
}

bool fact_from(const KnowledgeBoard& board, const Value& in, double now, Fact& out, std::string& error)
{
    out.kind = std::string(in.text_or("kind", ""));
    const double subject = in.number_or("subject", 0);
    if (!board.is_fact(out.kind))
    {
        error = "knowledge.json has no fact " + out.kind;
        return false;
    }
    // Every whole number up to this is exact in a script number.
    constexpr double exact = 9007199254740992.0;
    if (!(subject >= 0 && subject <= exact) || subject != std::floor(subject))
    {
        error = "subject is a whole number of 0 or more";
        return false;
    }
    out.subject = static_cast<std::uint64_t>(subject);
    vector_of(in, "position", out.position);
    out.value = in.number_or("value", 0);
    out.confidence = in.number_or("confidence", 1);
    if (!(out.confidence > 0 && out.confidence <= 1))
    {
        error = "confidence is above 0 and at most 1";
        return false;
    }
    out.time = now;
    out.by = KnownBy::script;
    return true;
}

bool places_from(const Value& in, std::vector<SearchPlace>& out, std::string& error)
{
    for (const Value& row : in.list)
    {
        SearchPlace place;
        place.hiding = row.number_or("hiding", 1);
        const bool sector = !row.get("sector") || id_of(row, "sector", place.sector);
        const bool spots = !row.get("spots") || (id_of(row, "spots", place.spots) && place.spots > 0);
        if (!id_of(row, "id", place.id) || !vector_of(row, "position", place.position) || !sector || !spots ||
            !share(place.hiding))
        {
            error = "a place needs id and position; sector and spots are whole numbers, hiding goes from 0 to 1";
            return false;
        }
        if (const Value* const near_ids = row.get("neighbours"))
            for (const Value& near_id : near_ids->list)
            {
                std::uint32_t id = 0;
                if (!id_of(Value::object().set("id", near_id), "id", id))
                {
                    error = "neighbours is a list of place ids";
                    return false;
                }
                place.neighbours.push_back(id);
            }
        out.push_back(std::move(place));
    }
    if (out.empty())
        error = "a search needs places to look at";
    return !out.empty();
}
} // namespace

void register_knowledge(Registry& registry, KnowledgeBoard& board, Problems* problems)
{
    ScriptEntries entries(registry, "knowledge", problems);
    KnowledgeBoard* const b = &board;
    const auto needs = [](std::string_view name, Kind kind, std::string_view about = {}) {
        return ScriptEntries::needs(name, kind, about);
    };
    const auto takes = [](std::string_view name, Kind kind, std::string_view about = {}) {
        return ScriptEntries::takes(name, kind, about);
    };
    const auto soldier_known = [b](std::uint64_t who, std::string& error) {
        if (b->knows_soldier(static_cast<Handle>(who)))
            return true;
        error = "this is no soldier the plugin knows";
        return false;
    };
    const auto squad_known = [b](std::uint64_t who, std::string& error) {
        if (b->has_squad(static_cast<SquadId>(who)))
            return true;
        error = "there is no such squad";
        return false;
    };
    // Getters and setters that check their soldier or squad first.
    const auto get_soldier = [soldier_known](auto read_it) -> ScriptEntries::Get {
        return [soldier_known, read_it](std::uint64_t who, Value& out, std::string& error) {
            if (!soldier_known(who, error))
                return false;
            out = read_it(static_cast<Handle>(who));
            return true;
        };
    };
    const auto get_squad = [squad_known](auto read_it) -> ScriptEntries::Get {
        return [squad_known, read_it](std::uint64_t who, Value& out, std::string& error) {
            if (!squad_known(who, error))
                return false;
            out = read_it(static_cast<SquadId>(who));
            return true;
        };
    };
    const auto set_soldier = [soldier_known](auto take_it) -> ScriptEntries::Set {
        return [soldier_known, take_it](std::uint64_t who, const Value& in, std::string& error) {
            return soldier_known(who, error) && take_it(static_cast<Handle>(who), in, error);
        };
    };
    const auto set_squad = [squad_known](auto take_it) -> ScriptEntries::Set {
        return [squad_known, take_it](std::uint64_t who, const Value& in, std::string& error) {
            return squad_known(who, error) && take_it(static_cast<SquadId>(who), in, error);
        };
    };
    const auto level_from = [](const Value& in, AlertLevel& out, std::string& error) {
        if (alert_from(in.text, out))
            return true;
        error = "an alert level is relaxed, suspicious or combat";
        return false;
    };

    // The soldier.
    entries.property(
        "alert", "How wary he is: relaxed, suspicious or combat", Scope::soldier, Kind::text,
        get_soldier([b](Handle who) { return Value::str(alert_name(b->alert_of_member(who).level)); }),
        set_soldier([b, level_from](Handle who, const Value& in, std::string& error) {
            AlertLevel level = AlertLevel::relaxed;
            if (!level_from(in, level, error))
                return false;
            b->order_alert(who, level, nullptr);
            return true;
        }));
    entries.property(
        "suspicion", "His suspicion, 0 to 100. 100: he knows of an opponent. The alert level follows it at the next tick", Scope::soldier, Kind::number,
        get_soldier([b](Handle who) { return Value::num(b->alert_of_member(who).suspicion * 100); }),
        set_soldier([b](Handle who, const Value& in, std::string& error) {
            if (!share(in.number / 100))
            {
                error = "suspicion goes from 0 to 100";
                return false;
            }
            b->set_suspicion(who, in.number / 100);
            return true;
        }));
    entries.property(
        "alert_cause", "The place that worries him, null when nothing does", Scope::soldier, Kind::none,
        get_soldier([b](Handle who) {
            const AlertState state = b->alert_of_member(who);
            return state.has_cause ? Value::vec(state.cause) : Value();
        }),
        set_soldier([b](Handle who, const Value& in, std::string& error) {
            if (in.kind != Kind::vector)
            {
                error = "needs a vector. Set knowledge.alert to relaxed to make him forget it";
                return false;
            }
            b->look_at(who, in.vector);
            return true;
        }));
    // What is not in the list is forgotten, what is in it was told by script.
    const auto set_contacts = [b](Handle who, const Value& in, std::string& error) {
        std::vector<Told> told;
        if (!told_list(in, told, error))
            return false;
        // Asked before anything changes, so a refused list changes nothing.
        for (const Told& row : told)
            if (Contact seen; b->contact_of_member(who, row.who, seen) && seen.visible)
            {
                error = "he sees that opponent himself and believes his eyes";
                return false;
            }
        for (const Contact& known : b->contacts_of_member(who))
        {
            bool keep = false;
            for (const Told& row : told)
                keep = keep || row.who == known.who;
            if (!keep)
                b->forget_member(who, known.who);
        }
        for (const Told& row : told)
            b->tell_member(who, row.who, row.position, row.error_radius, row.confidence);
        return true;
    };
    entries.property(
        "contacts", "Opponents he knows of, with where he perceived them last. Setting it tells him the listed ones "
                    "{ who, position, error, confidence } and makes him forget the others",
        Scope::soldier, Kind::list,
        get_soldier([b](Handle who) { return contacts_value(b->contacts_of_member(who), b->now()); }),
        set_soldier(set_contacts));
    entries.property(
        "threats", "The same as a plain threat list, the best known first. Set like knowledge.contacts",
        Scope::soldier, Kind::list, get_soldier([b](Handle who) { return threats_value(b->threats_of_member(who)); }),
        set_soldier(set_contacts));
    entries.property(
        "awareness", "How much each opponent knows of him, as he judges it: { who, level, aimed_at, pre_aimed }. "
                     "Setting takes who and level",
        Scope::soldier, Kind::list, get_soldier([b](Handle who) {
            Value out = Value::array();
            for (const auto& [opponent, state] : b->all_awareness(who))
                out.add(awareness_value(opponent, state));
            return out;
        }),
        set_soldier([b](Handle who, const Value& in, std::string& error) {
            for (const Value& row : in.list)
                if (row.entity_or("who", kNoHandle) == kNoHandle || !share(row.number_or("level", -1)))
                {
                    error = "every row needs the entity who and level from 0 to 1";
                    return false;
                }
            for (const Value& row : in.list)
                b->assume_awareness(row.entity_or("who", kNoHandle), who, row.number_or("level", 0));
            return true;
        }));
    entries.property(
        "comms", "Whether his radio works. Without it only voices reach him", Scope::soldier, Kind::boolean,
        get_soldier([b](Handle who) { return Value::flag(b->comms(who)); }),
        set_soldier([b](Handle who, const Value& in, std::string&) {
            b->set_comms(who, in.boolean);
            return true;
        }));
    entries.read_only(
        "squad", "The squad whose picture he shares, 0 for none", Scope::soldier, Kind::number,
        get_soldier([b](Handle who) { return Value::num(b->squad_of(who)); }),
        "The squad module alone decides who belongs together. Move him with its commands and this follows.");

    // The squad.
    entries.property(
        "squad_alert", "How wary the squad is: relaxed, suspicious or combat. Setting it moves every member",
        Scope::squad, Kind::text,
        get_squad([b](SquadId who) { return Value::str(alert_name(b->alert_of_squad(who).level)); }),
        set_squad([b, level_from](SquadId who, const Value& in, std::string& error) {
            AlertLevel level = AlertLevel::relaxed;
            if (!level_from(in, level, error))
                return false;
            b->order_squad_alert(who, level, nullptr);
            return true;
        }));
    entries.property(
        "squad_suspicion", "The suspicion the squad shares, 0 to 100", Scope::squad, Kind::number,
        get_squad([b](SquadId who) { return Value::num(b->alert_of_squad(who).suspicion * 100); }),
        set_squad([b](SquadId who, const Value& in, std::string& error) {
            if (!share(in.number / 100))
            {
                error = "suspicion goes from 0 to 100";
                return false;
            }
            b->set_squad_suspicion(who, in.number / 100);
            return true;
        }));
    const auto set_squad_contacts = [b](SquadId who, const Value& in, std::string& error) {
        std::vector<Told> told;
        if (!told_list(in, told, error))
            return false;
        for (const Told& row : told)
            if (Contact seen; b->contact_of_squad(who, row.who, seen) && seen.visible)
            {
                error = "somebody of the squad sees that opponent and believes his eyes";
                return false;
            }
        for (const Contact& known : b->contacts_of_squad(who))
        {
            bool keep = false;
            for (const Told& row : told)
                keep = keep || row.who == known.who;
            if (!keep)
                b->forget_squad(who, known.who);
        }
        for (const Told& row : told)
            b->tell_squad(who, row.who, row.position, row.error_radius, row.confidence);
        return true;
    };
    entries.property(
        "squad_contacts", "Opponents the squad knows of, from what was said aloud and what its leader perceived. "
                          "Set like knowledge.contacts",
        Scope::squad, Kind::list,
        get_squad([b](SquadId who) { return contacts_value(b->contacts_of_squad(who), b->now()); }),
        set_squad(set_squad_contacts));
    entries.property(
        "squad_threats", "The same as a plain threat list. Set like knowledge.contacts", Scope::squad, Kind::list,
        get_squad([b](SquadId who) { return threats_value(b->threats_of_squad(who)); }), set_squad(set_squad_contacts));
    entries.property(
        "squad_facts", "What the squad knows besides positions: { kind, subject, position, value, confidence, source, "
                       "age }. Setting it teaches the listed facts and forgets the others",
        Scope::squad, Kind::list, get_squad([b](SquadId who) { return facts_value(b->facts(who), b->now()); }),
        set_squad([b](SquadId who, const Value& in, std::string& error) {
            std::vector<Fact> wanted;
            for (const Value& row : in.list)
            {
                Fact fact;
                if (!fact_from(*b, row, b->now(), fact, error))
                    return false;
                wanted.push_back(std::move(fact));
            }
            for (const Fact& known : b->facts(who))
                b->forget_fact(who, known.kind, known.subject);
            for (const Fact& fact : wanted)
                b->note_fact(who, fact);
            return true;
        }));
    entries.property(
        "belief", "Where the squad thinks each opponent it knows may be: { who, position, error, uncertainty, "
                  "places }. Setting it says so by script",
        Scope::squad, Kind::list, get_squad([b](SquadId who) {
            Value out = Value::array();
            for (const Contact& known : b->contacts_of_squad(who))
            {
                Belief belief;
                if (b->belief(who, known.who, belief))
                    out.add(belief_value(belief));
            }
            return out;
        }),
        set_squad(set_squad_contacts));
    entries.property(
        "search", "The search of the squad: { phase, target, started, last_evidence, uncertainty, sectors }. Setting "
                  "takes phase running with target and places, given_up, or none",
        Scope::squad, Kind::table, get_squad([b](SquadId who) { return search_value(b->search(who)); }),
        set_squad([b](SquadId who, const Value& in, std::string& error) {
            const std::string_view phase = in.text_or("phase", "");
            if (phase == search_name(SearchPhase::none))
            {
                b->end_search(who);
                return true;
            }
            if (phase == search_name(SearchPhase::given_up))
            {
                if (b->give_up_search(who))
                    return true;
                error = "no search is running";
                return false;
            }
            if (phase != search_name(SearchPhase::running))
            {
                error = "phase is running, given_up or none. Found and cleared are what a search ends with by itself";
                return false;
            }
            std::vector<SearchPlace> places;
            const Value* const listed = in.get("places");
            if (!places_from(listed ? *listed : Value::array(), places, error))
                return false;
            if (b->begin_search(who, in.entity_or("target", kNoHandle), places))
                return true;
            error = "the squad knows nothing of that target, so there is no place to start from";
            return false;
        }));
    entries.property(
        "sectors", "The sectors of the search: { id, spots, seen, clear, reported, reported_at }. Setting reports "
                   "every listed { id } as clear",
        Scope::squad, Kind::list, get_squad([b](SquadId who) { return sectors_value(b->search(who)); }),
        set_squad([b](SquadId who, const Value& in, std::string& error) {
            for (const Value& row : in.list)
            {
                std::uint32_t id = 0;
                if (!id_of(row, "id", id) || !b->report_sector(who, id))
                {
                    error = "a sector can only be reported when every spot in it was seen. Use knowledge.spot_seen";
                    return false;
                }
            }
            return true;
        }));
    entries.property(
        "resources", "What the squad makes of each opponent's means: { who, reloading, magazine, hurt, ability_ready, "
                     "ability_seen, confidence }, every number 0 to 1 and worked out from what was perceived",
        Scope::squad, Kind::list, get_squad([b](SquadId who) {
            Value out = Value::array();
            for (const auto& [opponent, estimate] : b->all_resources(who))
                out.add(resources_value(opponent, estimate));
            return out;
        }),
        set_squad([b](SquadId who, const Value& in, std::string& error) {
            for (const Value& row : in.list)
                if (row.entity_or("who", kNoHandle) == kNoHandle || !share(row.number_or("reloading", 0)) ||
                    !share(row.number_or("magazine", 1)) || !share(row.number_or("hurt", 0)) ||
                    !share(row.number_or("ability_ready", 1)) || !share(row.number_or("healing", 0)) ||
                    !share(row.number_or("shield", 1)) || !share(row.number_or("shield_broken", 0)) ||
                    row.number_or("heal_left", 0) < 0)
                {
                    error = "every row needs the entity who; the estimates in it go from 0 to 1";
                    return false;
                }
            for (const Value& row : in.list)
            {
                const Handle opponent = row.entity_or("who", kNoHandle);
                ResourceEstimate estimate = b->resources(who, opponent);
                estimate.reloading = row.number_or("reloading", estimate.reloading);
                estimate.magazine = row.number_or("magazine", estimate.magazine);
                estimate.hurt = row.number_or("hurt", estimate.hurt);
                estimate.ability_ready = row.number_or("ability_ready", estimate.ability_ready);
                estimate.ability_seen = estimate.ability_seen || row.get("ability_ready") != nullptr;
                estimate.healing = row.number_or("healing", estimate.healing);
                estimate.heal_left = row.number_or("heal_left", estimate.heal_left);
                estimate.shield = row.number_or("shield", estimate.shield);
                estimate.shield_known = estimate.shield_known || row.get("shield") != nullptr;
                estimate.shield_broken = row.number_or("shield_broken", estimate.shield_broken);
                b->assume_resources(who, opponent, estimate);
            }
            return true;
        }));

    // Everybody.
    entries.property(
        "habits", "What players tend to do: { player, what, share, confidence }. Setting adds 1 more time for every "
                  "listed { player, what }",
        Scope::global, Kind::list,
        [b](std::uint64_t, Value& out, std::string&) {
            out = Value::array();
            for (const Handle player : b->players())
                for (const Value& row : habits_value(player, b->habits(kNoSquad, player)).list)
                    out.add(row);
            return true;
        },
        [b](std::uint64_t, const Value& in, std::string& error) {
            for (const Value& row : in.list)
            {
                const Handle player = row.entity_or("player", kNoHandle);
                if (player == kNoHandle || !b->feed_habit(player, std::string(row.text_or("what", ""))))
                {
                    error = "every row needs the entity player and what, a row of knowledge.json that has a habit";
                    return false;
                }
            }
            return true;
        });

    const auto observe = [b](const Value& in, std::string& error) {
        Observation record;
        record.observer = in.entity_or("observer", kNoHandle);
        record.player = in.entity_or("player", kNoHandle);
        record.what = std::string(in.text_or("what", ""));
        if (!b->knows_soldier(record.observer) || record.player == kNoHandle || !b->observable(record.what))
        {
            error = "needs a soldier as observer, the entity player and what, a row of knowledge.json";
            return false;
        }
        record.squad = b->squad_of(record.observer);
        record.time = b->now();
        record.by = KnownBy::script;
        record.amount = in.number_or("amount", 1);
        record.victim = in.entity_or("victim", kNoHandle);
        record.weapon_class = std::string(in.text_or("weapon_class", ""));
        vector_of(in, "position", record.position);
        b->note_observation(record);
        return true;
    };
    entries.property(
        "observations", "Everything players were perceived to do lately, oldest first. Setting adds the listed "
                        "{ observer, player, what, amount, victim, weapon_class, position } as seen by script",
        Scope::global, Kind::list,
        [b](std::uint64_t, Value& out, std::string&) {
            out = observations_value(b->all_observations(0));
            return true;
        },
        [observe](std::uint64_t, const Value& in, std::string& error) {
            for (const Value& row : in.list)
                if (!observe(row, error))
                    return false;
            return true;
        });

    // Queries.
    // Many entries work for a soldier or for a squad; exactly 1 of the 2 is given.
    const auto holder = [soldier_known, squad_known](const Value& args, Handle& soldier, SquadId& squad,
                                                     std::string& error) {
        soldier = args.entity_or("soldier", kNoHandle);
        std::uint32_t id = 0;
        const bool has_squad = args.get("squad") && args.get("squad")->kind == Kind::number;
        if ((soldier != kNoHandle) == has_squad)
        {
            error = "needs either soldier or squad";
            return false;
        }
        if (!has_squad)
            return soldier_known(soldier, error);
        if (!id_of(args, "squad", id))
        {
            error = "a squad is a whole number";
            return false;
        }
        squad = id;
        return squad_known(squad, error);
    };
    const auto squad_arg = [squad_known](const Value& args, SquadId& squad, std::string& error) {
        if (id_of(args, "squad", squad))
            return squad_known(squad, error);
        error = "a squad is a whole number";
        return false;
    };
    const Param soldier_or = takes("soldier", Kind::entity, "this or squad");
    const Param squad_or = takes("squad", Kind::number, "this or soldier");
    const Param squad_id = needs("squad", Kind::number);
    // What was learned of a player belongs to soldiers, so everybody who is alive is meant when no squad is named.
    const auto squad_or_all = [squad_arg](const Value& args, SquadId& squad, std::string& error) {
        squad = kNoSquad;
        return !args.get("squad") || squad_arg(args, squad, error);
    };
    const Param any_squad = takes("squad", Kind::number, "every soldier when it is left out");
    const Param who = needs("who", Kind::entity, "the opponent");

    entries.query("soldiers", "Every soldier who has a mind", {}, Kind::list,
                  [b](const Value&, Value& out, std::string&) {
                      out = Value::array();
                      for (const Handle soldier : b->soldiers())
                          out.add(Value::ent(soldier));
                      return true;
                  });
    entries.query("squads", "Every squad with a shared picture", {}, Kind::list,
                  [b](const Value&, Value& out, std::string&) {
                      out = Value::array();
                      for (const SquadId squad : b->squads())
                          out.add(Value::num(squad));
                      return true;
                  });
    entries.query("contact", "What a soldier or a squad knows of 1 opponent, null when nothing",
                  {soldier_or, squad_or, who}, Kind::none,
                  [b, holder](const Value& args, Value& out, std::string& error) {
                      Handle soldier = kNoHandle;
                      SquadId squad = kNoSquad;
                      if (!holder(args, soldier, squad, error))
                          return false;
                      const Handle opponent = args.entity_or("who", kNoHandle);
                      Contact known;
                      const bool found = soldier != kNoHandle ? b->contact_of_member(soldier, opponent, known)
                                                              : b->contact_of_squad(squad, opponent, known);
                      out = found ? contact_value(known, b->now()) : Value();
                      return true;
                  });
    entries.query("vulnerabilities", "What makes an opponent easy to hurt now, as the squad perceived it",
                  {squad_id, who}, Kind::list, [b, squad_arg](const Value& args, Value& out, std::string& error) {
                      SquadId squad = kNoSquad;
                      if (!squad_arg(args, squad, error))
                          return false;
                      out = Value::array();
                      for (const Vulnerability& one : b->vulnerabilities(args.entity_or("who", kNoHandle), squad))
                      {
                          Value row = Value::object();
                          row.set("kind", Value::str(one.kind))
                              .set("strength", Value::num(one.strength))
                              .set("since", Value::num(one.since))
                              .set("until", Value::num(one.until))
                              .set("confidence", Value::num(one.confidence));
                          out.add(std::move(row));
                      }
                      return true;
                  });
    entries.query("vulnerable", "The strongest of them times how sure the squad is of it, 0 for none",
                  {squad_id, who}, Kind::number, [b, squad_arg](const Value& args, Value& out, std::string& error) {
                      SquadId squad = kNoSquad;
                      if (!squad_arg(args, squad, error))
                          return false;
                      out = Value::num(b->vulnerable(args.entity_or("who", kNoHandle), squad));
                      return true;
                  });
    entries.query("disoriented", "How much a blast or a stun troubles a soldier now, 0 to 1",
                  {needs("soldier", Kind::entity)}, Kind::number, [b](const Value& args, Value& out, std::string&) {
                      double until = 0, strength = 0;
                      b->disoriented(args.entity_or("soldier", kNoHandle), until, strength);
                      out = Value::num(strength);
                      return true;
                  });
    entries.query("alert_state", "Alert level, suspicion, since and cause of a soldier or a squad",
                  {soldier_or, squad_or}, Kind::table, [b, holder](const Value& args, Value& out, std::string& error) {
                      Handle soldier = kNoHandle;
                      SquadId squad = kNoSquad;
                      if (!holder(args, soldier, squad, error))
                          return false;
                      out = alert_value(soldier != kNoHandle ? b->alert_of_member(soldier) : b->alert_of_squad(squad));
                      return true;
                  });
    entries.query("facts", "Facts of 1 kind a squad knows", {squad_id, needs("kind", Kind::text)}, Kind::list,
                  [b, squad_arg](const Value& args, Value& out, std::string& error) {
                      SquadId squad = kNoSquad;
                      if (!squad_arg(args, squad, error))
                          return false;
                      out = facts_value(b->facts_of_squad(squad, args.text_or("kind", "")), b->now());
                      return true;
                  });
    entries.query("belief_of", "Where a squad thinks 1 opponent may be, null when it knows nothing of it",
                  {squad_id, who}, Kind::none, [b, squad_arg](const Value& args, Value& out, std::string& error) {
                      SquadId squad = kNoSquad;
                      if (!squad_arg(args, squad, error))
                          return false;
                      Belief belief;
                      out = b->belief(squad, args.entity_or("who", kNoHandle), belief) ? belief_value(belief) : Value();
                      return true;
                  });
    entries.query("resources_of", "What a squad makes of the means of 1 opponent", {squad_id, who}, Kind::table,
                  [b, squad_arg](const Value& args, Value& out, std::string& error) {
                      SquadId squad = kNoSquad;
                      if (!squad_arg(args, squad, error))
                          return false;
                      const Handle opponent = args.entity_or("who", kNoHandle);
                      out = resources_value(opponent, b->resources(squad, opponent));
                      return true;
                  });
    entries.query("awareness_of", "How much an opponent knows of a soldier, as the soldier judges it",
                  {needs("soldier", Kind::entity), who}, Kind::table,
                  [b, soldier_known](const Value& args, Value& out, std::string& error) {
                      const Handle soldier = args.entity_or("soldier", kNoHandle);
                      const Handle opponent = args.entity_or("who", kNoHandle);
                      if (!soldier_known(soldier, error))
                          return false;
                      out = awareness_value(opponent, b->awareness(opponent, soldier));
                      return true;
                  });
    entries.query("habits_of", "What 1 player tends to do, as the soldier who is alive and noticed most knows it",
                  {needs("player", Kind::entity), any_squad}, Kind::list,
                  [b, squad_or_all](const Value& args, Value& out, std::string& error) {
                      const Handle player = args.entity_or("player", kNoHandle);
                      SquadId squad = kNoSquad;
                      if (!squad_or_all(args, squad, error))
                          return false;
                      out = habits_value(player, b->habits(squad, player));
                      return true;
                  });
    entries.query("observations_of", "What a squad perceived players do since a game time",
                  {squad_id, takes("since", Kind::number)}, Kind::list,
                  [b, squad_arg](const Value& args, Value& out, std::string& error) {
                      SquadId squad = kNoSquad;
                      if (!squad_arg(args, squad, error))
                          return false;
                      out = observations_value(b->observations(squad, args.number_or("since", 0)));
                      return true;
                  });

    entries.query("watched", "How much an opponent knows of each soldier, whom it knows least first",
                  {who, needs("soldiers", Kind::list)}, Kind::list,
                  [b](const Value& args, Value& out, std::string&) {
                      out = watched_value(b->watched(args.entity_or("who", kNoHandle), handles_of(args)));
                      return true;
                  });
    entries.query("blind_arc", "The widest arc around an opponent without a soldier it knows of, null when unknown",
                  {who, needs("soldiers", Kind::list)}, Kind::table,
                  [b](const Value& args, Value& out, std::string&) {
                      float yaw = 0, half = 0;
                      if (b->blind_arc(args.entity_or("who", kNoHandle), handles_of(args), yaw, half))
                          out = Value::object()
                                    .set("yaw", number_value(static_cast<double>(yaw)))
                                    .set("half", number_value(static_cast<double>(half)));
                      return true;
                  });
    entries.query("reveal_point", "Where a lost opponent would come into the view of a soldier, null when unknown",
                  {squad_id, who, needs("soldier", Kind::entity)}, Kind::table,
                  [b, squad_arg](const Value& args, Value& out, std::string& error) {
                      SquadId squad = kNoSquad;
                      if (!squad_arg(args, squad, error))
                          return false;
                      Vec3 place;
                      double part = 0;
                      if (b->reveal_point(squad, args.entity_or("who", kNoHandle),
                                          args.entity_or("soldier", kNoHandle), place, part))
                          out = Value::object().set("position", Value::vec(place)).set("share", number_value(part));
                      return true;
                  });
    entries.query("best_area", "The circle that most likely holds an opponent, null when nothing is known",
                  {squad_id, who, needs("radius", Kind::number)}, Kind::table,
                  [b, squad_arg](const Value& args, Value& out, std::string& error) {
                      SquadId squad = kNoSquad;
                      if (!squad_arg(args, squad, error))
                          return false;
                      Vec3 centre;
                      double part = 0;
                      if (b->best_area(squad, args.entity_or("who", kNoHandle),
                                       static_cast<float>(args.number_or("radius", 0)), centre, part))
                          out = Value::object().set("position", Value::vec(centre)).set("share", number_value(part));
                      return true;
                  });
    entries.query("weapon_of", "The weapon a squad saw or heard an opponent use last, null when none",
                  {squad_id, who}, Kind::table, [b, squad_arg](const Value& args, Value& out, std::string& error) {
                      SquadId squad = kNoSquad;
                      if (!squad_arg(args, squad, error))
                          return false;
                      if (SeenWeapon held; b->seen_weapon(squad, args.entity_or("who", kNoHandle), held))
                          out = weapon_value(held);
                      return true;
                  });
    entries.query("weapon_curve_of", "What the weapon a squad saw or heard an opponent use does over distance: "
                                     "{ damage_near, damage_far, near_distance, far_distance, range, "
                                     "shots_per_second, confidence }, null when it is not known",
                  {squad_id, who}, Kind::table, [b, squad_arg](const Value& args, Value& out, std::string& error) {
                      SquadId squad = kNoSquad;
                      if (!squad_arg(args, squad, error))
                          return false;
                      WeaponFacts facts;
                      double confidence = 0;
                      if (b->seen_curve(squad, args.entity_or("who", kNoHandle), facts, confidence))
                          out = curve_value(facts, confidence);
                      return true;
                  });
    entries.query("predictions_of", "What 1 player probably does next. The chances sum to 1",
                  {needs("player", Kind::entity), any_squad}, Kind::list,
                  [b, squad_or_all](const Value& args, Value& out, std::string& error) {
                      SquadId squad = kNoSquad;
                      if (!squad_or_all(args, squad, error))
                          return false;
                      out = Value::array();
                      for (const Prediction& next : b->predictions(squad, args.entity_or("player", kNoHandle)))
                          out.add(Value::object()
                                      .set("what", Value::str(next.what))
                                      .set("chance", number_value(next.chance))
                                      .set("confidence", number_value(next.confidence)));
                      return true;
                  });
    entries.query("tactic_weight", "A draw of how well a plan should work against the squad's opponent, 1 is usual",
                  {squad_id, needs("plan", Kind::text)}, Kind::number,
                  [b, squad_arg](const Value& args, Value& out, std::string& error) {
                      SquadId squad = kNoSquad;
                      if (!squad_arg(args, squad, error))
                          return false;
                      out = number_value(b->tactic_weight(squad, args.text_or("plan", "")));
                      return true;
                  });
    entries.query("challenge_of", "How much harder, above 0, or easier a squad should press its opponent",
                  {squad_id}, Kind::number, [b, squad_arg](const Value& args, Value& out, std::string& error) {
                      SquadId squad = kNoSquad;
                      if (!squad_arg(args, squad, error))
                          return false;
                      out = number_value(b->challenge(squad));
                      return true;
                  });
    entries.query("balance_of", "How a player does in his fights, -1 only loses, 1 only wins",
                  {needs("player", Kind::entity), any_squad}, Kind::number,
                  [b, squad_or_all](const Value& args, Value& out, std::string& error) {
                      SquadId squad = kNoSquad;
                      if (!squad_or_all(args, squad, error))
                          return false;
                      out = number_value(b->balance(args.entity_or("player", kNoHandle), squad));
                      return true;
                  });
    entries.query("relevance_of", "How much the thinking of a soldier or a squad matters now, 0 to 1",
                  {needs("about", Kind::number, "entity handle or squad")}, Kind::number,
                  [b](const Value& args, Value& out, std::string& error) {
                      std::uint32_t about = 0;
                      if (!id_of(args, "about", about))
                      {
                          error = "about has to be a handle or a squad";
                          return false;
                      }
                      out = number_value(b->relevance(about));
                      return true;
                  });

    // Commands.
    entries.command("set_weapon", "Lets a squad believe that an opponent holds a weapon",
                    {squad_id, who, needs("name", Kind::text), takes("weapon_class", Kind::text),
                     takes("magazine", Kind::number), takes("reload_time", Kind::number)},
                    Kind::none, [b, squad_arg](const Value& args, Value&, std::string& error) {
                        SquadId squad = kNoSquad;
                        if (!squad_arg(args, squad, error))
                            return false;
                        SeenWeapon held;
                        held.name = std::string(args.text_or("name", ""));
                        held.weapon_class = std::string(args.text_or("weapon_class", ""));
                        const double rounds = args.number_or("magazine", 0);
                        held.reload_time = args.number_or("reload_time", 0);
                        if (held.name.empty() || !(rounds >= 0 && rounds <= std::numeric_limits<int>::max()) ||
                            !(held.reload_time >= 0))
                        {
                            error = "a weapon needs a name, and its numbers are 0 or more";
                            return false;
                        }
                        held.magazine = static_cast<int>(rounds);
                        b->assume_weapon(squad, args.entity_or("who", kNoHandle), held);
                        return true;
                    });
    entries.command("set_shield", "Lets a squad believe that an opponent has this share of its shield left",
                    {squad_id, who, needs("share", Kind::number)}, Kind::none,
                    [b, squad_arg](const Value& args, Value&, std::string& error) {
                        SquadId squad = kNoSquad;
                        if (!squad_arg(args, squad, error))
                            return false;
                        const double left = args.number_or("share", -1);
                        if (!share(left))
                        {
                            error = "share goes from 0 to 1";
                            return false;
                        }
                        b->assume_shield(squad, args.entity_or("who", kNoHandle), left);
                        return true;
                    });
    entries.command("teach_move", "Counts a move of a player for the predictions",
                    {needs("player", Kind::entity), needs("move", Kind::text, "a move of predictions_of"), any_squad},
                    Kind::none,
                    [b, squad_or_all](const Value& args, Value&, std::string& error) {
                        const std::string move(args.text_or("move", ""));
                        const std::vector<std::string>& all = player_moves();
                        if (std::find(all.begin(), all.end(), move) == all.end())
                        {
                            error = "there is no such move";
                            return false;
                        }
                        SquadId squad = kNoSquad;
                        if (!squad_or_all(args, squad, error))
                            return false;
                        b->feed_move(args.entity_or("player", kNoHandle), move, squad);
                        return true;
                    });
    entries.command("teach_tactic", "Tells how well a plan did against a player",
                    {needs("player", Kind::entity), needs("plan", Kind::text),
                     needs("reward", Kind::number, "0 failed, 1 could not go better"), any_squad},
                    Kind::none, [b, squad_or_all](const Value& args, Value&, std::string& error) {
                        const double reward = args.number_or("reward", -1);
                        const std::string plan(args.text_or("plan", ""));
                        if (!share(reward) || plan.empty())
                        {
                            error = "a plan needs a name and a reward from 0 to 1";
                            return false;
                        }
                        SquadId squad = kNoSquad;
                        if (!squad_or_all(args, squad, error))
                            return false;
                        b->teach_tactic(args.entity_or("player", kNoHandle), plan, reward, squad);
                        return true;
                    });
    entries.command("tell", "Tells a soldier or a whole squad where an opponent is. It is marked as told by script",
                    {soldier_or, squad_or, who, needs("position", Kind::vector), takes("error", Kind::number),
                     takes("confidence", Kind::number)},
                    Kind::none, [b, holder](const Value& args, Value&, std::string& error) {
                        Handle soldier = kNoHandle;
                        SquadId squad = kNoSquad;
                        Told told;
                        if (!holder(args, soldier, squad, error) || !told_from(args, told, error))
                            return false;
                        const bool taken =
                            soldier != kNoHandle
                                ? b->tell_member(soldier, told.who, told.position, told.error_radius, told.confidence)
                                : b->tell_squad(squad, told.who, told.position, told.error_radius, told.confidence);
                        if (!taken)
                            error = "that opponent is in sight, and eyes count more than words";
                        return taken;
                    });
    entries.command("forget", "Makes a soldier or a whole squad forget an opponent", {soldier_or, squad_or, who},
                    Kind::none, [b, holder](const Value& args, Value&, std::string& error) {
                        Handle soldier = kNoHandle;
                        SquadId squad = kNoSquad;
                        if (!holder(args, soldier, squad, error))
                            return false;
                        if (soldier != kNoHandle)
                            b->forget_member(soldier, args.entity_or("who", kNoHandle));
                        else
                            b->forget_squad(squad, args.entity_or("who", kNoHandle));
                        return true;
                    });
    entries.command("tell_fact", "Teaches a squad a fact",
                    {squad_id, needs("kind", Kind::text, "a row of facts in knowledge.json"),
                     takes("subject", Kind::number), takes("position", Kind::vector), takes("value", Kind::number),
                     takes("confidence", Kind::number)},
                    Kind::none, [b, squad_arg](const Value& args, Value&, std::string& error) {
                        SquadId squad = kNoSquad;
                        Fact fact;
                        if (!squad_arg(args, squad, error) || !fact_from(*b, args, b->now(), fact, error))
                            return false;
                        b->note_fact(squad, fact);
                        return true;
                    });
    entries.command("forget_fact", "Makes a squad forget a fact. The result says whether it knew it",
                    {squad_id, needs("kind", Kind::text), takes("subject", Kind::number)}, Kind::boolean,
                    [b, squad_arg](const Value& args, Value& out, std::string& error) {
                        SquadId squad = kNoSquad;
                        Fact fact;
                        if (!squad_arg(args, squad, error) || !fact_from(*b, args, b->now(), fact, error))
                            return false;
                        out = Value::flag(b->forget_fact(squad, fact.kind, fact.subject));
                        return true;
                    });
    // 1 step up or down the ladder, for a soldier or a squad.
    const auto step = [b, holder](bool up) -> ScriptEntries::Call {
        return [b, holder, up](const Value& args, Value& out, std::string& error) {
            Handle soldier = kNoHandle;
            SquadId squad = kNoSquad;
            if (!holder(args, soldier, squad, error))
                return false;
            AlertLevel level =
                (soldier != kNoHandle ? b->alert_of_member(soldier) : b->alert_of_squad(squad)).level;
            if (up)
                level = level == AlertLevel::relaxed ? AlertLevel::suspicious : AlertLevel::combat;
            else
                level = level == AlertLevel::combat ? AlertLevel::suspicious : AlertLevel::relaxed;
            Vec3 where;
            const bool placed = vector_of(args, "position", where);
            if (soldier != kNoHandle)
                b->order_alert(soldier, level, placed ? &where : nullptr);
            else
                b->order_squad_alert(squad, level, placed ? &where : nullptr);
            out = Value::str(alert_name(level));
            return true;
        };
    };
    const Param reason_place = takes("position", Kind::vector, "where the reason is");
    entries.command("raise_alert", "Makes a soldier or a squad 1 step warier. Returns the new level",
                    {soldier_or, squad_or, reason_place}, Kind::text, step(true));
    entries.command("lower_alert", "Calms a soldier or a squad by 1 step. Returns the new level",
                    {soldier_or, squad_or, reason_place}, Kind::text, step(false));
    entries.command("stimulus", "Gives a soldier a reason to be wary",
                    {needs("soldier", Kind::entity), needs("stimulus", Kind::text, "a row of alert.json"),
                     needs("position", Kind::vector), takes("strength", Kind::number, "1 as written there")},
                    Kind::none, [b, soldier_known](const Value& args, Value&, std::string& error) {
                        const Handle soldier = args.entity_or("soldier", kNoHandle);
                        const std::string_view name = args.text_or("stimulus", "");
                        const double strength = args.number_or("strength", 1);
                        if (!soldier_known(soldier, error))
                            return false;
                        if (!b->is_stimulus(name) || !(strength > 0) || !std::isfinite(strength))
                        {
                            error = "needs a stimulus of alert.json and a strength above 0";
                            return false;
                        }
                        Vec3 where;
                        vector_of(args, "position", where);
                        b->note_stimulus(soldier, name, where, strength);
                        return true;
                    });
    entries.command("say", "Lets a soldier tell his squad what he knows of an opponent, in the time that takes",
                    {needs("soldier", Kind::entity), who}, Kind::none,
                    [b](const Value& args, Value&, std::string& error) {
                        if (b->say(args.entity_or("soldier", kNoHandle), args.entity_or("who", kNoHandle)))
                            return true;
                        error = "he has no squad or knows nothing of that opponent";
                        return false;
                    });
    entries.command("begin_search", "Starts a search for an opponent the squad knows",
                    {squad_id, needs("target", Kind::entity),
                     needs("places", Kind::list, "tables { id, position, sector, hiding, spots, neighbours }")},
                    Kind::none, [b, squad_arg](const Value& args, Value&, std::string& error) {
                        SquadId squad = kNoSquad;
                        std::vector<SearchPlace> places;
                        if (!squad_arg(args, squad, error) || !places_from(*args.get("places"), places, error))
                            return false;
                        if (b->begin_search(squad, args.entity_or("target", kNoHandle), places))
                            return true;
                        error = "the squad knows nothing of that target, so there is no place to start from";
                        return false;
                    });
    entries.command("give_up_search", "The squad gives up its search and stands down", {squad_id}, Kind::none,
                    [b, squad_arg](const Value& args, Value&, std::string& error) {
                        SquadId squad = kNoSquad;
                        if (!squad_arg(args, squad, error))
                            return false;
                        if (b->give_up_search(squad))
                            return true;
                        error = "no search is running";
                        return false;
                    });
    entries.command("end_search", "Ends a search without a result", {squad_id}, Kind::none,
                    [b, squad_arg](const Value& args, Value&, std::string& error) {
                        SquadId squad = kNoSquad;
                        if (!squad_arg(args, squad, error))
                            return false;
                        b->end_search(squad);
                        return true;
                    });
    entries.command("search_tasks", "Gives the listed soldiers places to search, 1 per pair, and reserves them",
                    {squad_id, needs("soldiers", Kind::list)}, Kind::list,
                    [b, squad_arg](const Value& args, Value& out, std::string& error) {
                        SquadId squad = kNoSquad;
                        if (!squad_arg(args, squad, error))
                            return false;
                        std::vector<Handle> members;
                        for (const Value& soldier : args.get("soldiers")->list)
                        {
                            if (!b->knows_soldier(soldier.entity) || b->squad_of(soldier.entity) != squad)
                            {
                                error = "soldiers lists members of that squad";
                                return false;
                            }
                            members.push_back(soldier.entity);
                        }
                        out = Value::array();
                        for (const SearchTask& task : b->search_tasks(squad, members))
                            out.add(Value::object()
                                        .set("place", Value::num(task.place))
                                        .set("position", Value::vec(task.position))
                                        .set("check", Value::ent(task.check))
                                        .set("cover", task.cover != kNoHandle ? Value::ent(task.cover) : Value()));
                        return true;
                    });
    entries.command("release_search", "Takes the search task away from a soldier",
                    {squad_id, needs("soldier", Kind::entity)}, Kind::none,
                    [b, squad_arg](const Value& args, Value&, std::string& error) {
                        SquadId squad = kNoSquad;
                        if (!squad_arg(args, squad, error))
                            return false;
                        b->release_search(squad, args.entity_or("soldier", kNoHandle));
                        return true;
                    });
    entries.command("spot_seen", "A soldier looked at 1 part of a place and nobody was there",
                    {squad_id, needs("place", Kind::number), takes("spot", Kind::number),
                     takes("soldier", Kind::entity), takes("see_chance", Kind::number, "0 to 1, 1 for a clear look")},
                    Kind::none, [b, squad_arg](const Value& args, Value&, std::string& error) {
                        SquadId squad = kNoSquad;
                        std::uint32_t place = 0, spot = 0;
                        const double chance = args.number_or("see_chance", 1);
                        if (!squad_arg(args, squad, error))
                            return false;
                        if (!id_of(args, "place", place) || (args.get("spot") && !id_of(args, "spot", spot)) ||
                            !share(chance))
                        {
                            error = "place and spot are whole numbers, see_chance goes from 0 to 1";
                            return false;
                        }
                        b->spot_seen(squad, place, spot, args.entity_or("soldier", kNoHandle), chance);
                        return true;
                    });
    entries.command("report_sector", "Calls a sector clear. Refused until every spot in it was seen",
                    {squad_id, needs("sector", Kind::number)}, Kind::none,
                    [b, squad_arg](const Value& args, Value&, std::string& error) {
                        SquadId squad = kNoSquad;
                        std::uint32_t sector = 0;
                        if (!squad_arg(args, squad, error))
                            return false;
                        if (id_of(args, "sector", sector) && b->report_sector(squad, sector))
                            return true;
                        error = "not every spot of that sector was seen";
                        return false;
                    });
    entries.command("observe", "Writes down that a soldier noticed a player do something",
                    {needs("observer", Kind::entity), needs("player", Kind::entity),
                     needs("what", Kind::text, "a row of observations in knowledge.json"),
                     takes("amount", Kind::number), takes("victim", Kind::entity), takes("weapon_class", Kind::text),
                     takes("position", Kind::vector)},
                    Kind::none,
                    [observe](const Value& args, Value&, std::string& error) { return observe(args, error); });

    entries.command("disorient", "Disorients a soldier as a blast does. A stronger one that still lasts stays",
                    {needs("soldier", Kind::entity), needs("seconds", Kind::number),
                     needs("strength", Kind::number, "0 to 1")},
                    Kind::none, [b](const Value& args, Value&, std::string& error) {
                        const Handle soldier = args.entity_or("soldier", kNoHandle);
                        const double seconds = args.number_or("seconds", 0), strength = args.number_or("strength", 0);
                        if (!b->knows_soldier(soldier) || !(seconds > 0) || !(strength > 0 && strength <= 1))
                        {
                            error = "needs a soldier with a mind, seconds above 0 and a strength up to 1";
                            return false;
                        }
                        b->disorient(soldier, seconds, strength, "script");
                        return true;
                    });

    // Events.
    const std::vector<Param> contact_fields{
        needs("confidence", Kind::number), needs("error", Kind::number, "radius the place may be off by"),
        needs("threat", Kind::number), needs("age", Kind::number, "seconds since it was perceived"),
        takes("distance", Kind::number, "from the source to that place"),
        needs("by", Kind::text, "seen, heard, hurt, told, inferred or script"), takes("threat_class", Kind::text)};
    entries.event("contact.new", "An opponent nobody of the squad had called out, or 1 that turned out to be dangerous",
                  contact_fields);
    entries.event("contact.reacquired", "An opponent is in sight again", contact_fields);
    entries.event("contact.lost", "Nobody of the squad sees the opponent any more", contact_fields);
    entries.event("contact.moved", "An opponent is far from where it was called out last", contact_fields);
    entries.event("knowledge.saying", "A soldier begins to tell his squad something. Only built while watched",
                  {needs("due", Kind::number, "game time it will have been said")});
    entries.event("knowledge.told", "Squadmates heard a report. Only built while watched",
                  {needs("listeners", Kind::number), needs("confidence", Kind::number), needs("error", Kind::number),
                   needs("hops", Kind::number)});
    entries.event("knowledge.squad_learned", "The shared picture of a squad changed. Only built while watched",
                  contact_fields);
    entries.event("knowledge.fact", "A squad learned a fact. Only built while watched",
                  {needs("about", Kind::number), needs("value", Kind::number), needs("confidence", Kind::number),
                   needs("fact", Kind::text), needs("by", Kind::text)});
    entries.event("knowledge.forgot", "A soldier was made to forget an opponent", {});
    entries.event("knowledge.squad_forgot", "A squad was made to forget an opponent", {});
    entries.event("knowledge.comms_changed", "A radio broke or works again", {needs("works", Kind::number)});
    const std::vector<Param> moment_fields{needs("seconds", Kind::number, "how long it probably lasts")};
    entries.event("opponent.vulnerable", "A squad noticed that the subject is easy to hurt now",
                  {needs("kind", Kind::text, "row of vulnerabilities in knowledge.json"),
                   needs("strength", Kind::number, "0 to 1"),
                   needs("seconds", Kind::number, "how long it probably lasts"), needs("confidence", Kind::number),
                   needs("answers", Kind::text, "what to do about it, space between"),
                   takes("says", Kind::text, "message somebody of the squad says")});
    entries.event("opponent.recovered", "That is over", {needs("kind", Kind::text)});
    entries.event("soldier.disoriented", "A blast, a stun or an execution troubles a soldier",
                  {needs("seconds", Kind::number), needs("strength", Kind::number, "0 to 1"),
                   needs("cause", Kind::text, "row of disorientation in knowledge.json")});
    entries.event("soldier.recovered", "That is over", {needs("cause", Kind::text)});
    entries.event("soldier.hurt_by", "A soldier was hit",
                  {needs("share", Kind::number, "damage against his full health"),
                   takes("kind", Kind::text, "row of damage_kinds in knowledge.json"),
                   takes("part", Kind::text, "row of body_parts in knowledge.json")});
    entries.event("knowledge.reloading", "A soldier noticed that the subject reloads", moment_fields);
    entries.event("knowledge.healing", "A soldier noticed that the subject heals itself", moment_fields);
    entries.event("knowledge.shield_broken", "A soldier saw the shield of the subject break", moment_fields);
    entries.event("knowledge.pre_aimed", "The subject aims at the source before it could see him", {});
    entries.event("knowledge.plan_learned", "It was learned how well a plan does against the subject",
                  {needs("plan", Kind::text), needs("reward", Kind::number, "0 to 1")});
    const std::vector<Param> observation_fields{
        needs("amount", Kind::number), needs("error", Kind::number), needs("confidence", Kind::number),
        takes("victim", Kind::number, "entity handle"), needs("what", Kind::text), needs("by", Kind::text),
        takes("weapon_class", Kind::text)};
    entries.event("knowledge.observation", "A soldier noticed a player do something. Only built while watched",
                  observation_fields);
    entries.event("player_action.", "The same when it is worth a remark. The kind ends in the row of knowledge.json",
                  observation_fields);
    const std::vector<Param> alert_fields{needs("suspicion", Kind::number), needs("level", Kind::text),
                                          needs("previous", Kind::text)};
    entries.event("area.marked", "Signs from inside this area count more or less from now on",
                  {needs("position", Kind::vector), needs("id", Kind::text),
                   takes("radius", Kind::number, "of a ball, else half_x, half_y, half_z and yaw of a box"),
                   takes("half_x", Kind::number), takes("half_y", Kind::number), takes("half_z", Kind::number),
                   takes("yaw", Kind::number), takes("suspicion", Kind::number, "times as much, 1 changes nothing"),
                   takes("search", Kind::number, "times as long")});
    entries.event("area.unmarked", "The area is like any other again", {needs("id", Kind::text)});
    entries.event("alert.changed", "A soldier went up or down the alert ladder", alert_fields);
    entries.event("alert.squad_changed", "A squad went up or down the alert ladder", alert_fields);
    entries.event("alert.combat", "A squad goes into combat", alert_fields);
    entries.event("alert.stand_down", "A search ended without a result and the squad stands down", {});
    entries.event("alert.still_near", "The squad gave up looking and believes the opponent is still around", {});
    const std::vector<Param> worry_fields{needs("suspicion", Kind::number), needs("stimulus", Kind::text),
                                          takes("sense", Kind::text, "seen or heard")};
    entries.event("alert.suspicious", "A soldier says that something is there", worry_fields);
    entries.event("alert.heard_shots", "A soldier says that he heard shots", worry_fields);
    entries.event("alert.heard_explosion", "A soldier says that he heard an explosion", worry_fields);
    entries.event("alert.found_a_body", "A soldier says that he found a body", worry_fields);
    entries.event("alert.missing_squadmate", "A soldier says that a squadmate does not answer", worry_fields);
    entries.event("search.started", "A search begins", {needs("places", Kind::number), needs("error", Kind::number)});
    const std::vector<Param> search_fields{needs("uncertainty", Kind::number), needs("seconds", Kind::number)};
    entries.event("search.found", "The target of the search is in sight", search_fields);
    entries.event("search.given_up", "The squad gave up its search", search_fields);
    entries.event("search.cleared", "Every place was seen and nobody was there", search_fields);
    entries.event("search.ended", "A search was ended from outside", {});
    entries.event("search.spot_seen", "A soldier looked at a part of a place. Only built while watched",
                  {needs("place", Kind::number), needs("spot", Kind::number), needs("see_chance", Kind::number)});
    entries.event("status.sector_clear", "A soldier reports a sector clear", {needs("sector", Kind::number)});
}
} // namespace npci
