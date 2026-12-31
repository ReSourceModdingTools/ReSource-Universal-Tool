// Everything the module holds and can do, under names script reads, sets and calls. Setters use the same functions
// as the other modules, so script cannot break a rule that an order could not break.
#include "actuation_core.hpp"

#include <utility>

namespace npci
{
namespace
{
constexpr char kModule[] = "actuation";
constexpr char kSettings[] = "actuation.json";

class Entries
{
  public:
    Entries(Registry& registry, ActuationCore& core, Problems& problems)
        : registry_(registry), core_(core), problems_(problems)
    {
    }

    using Read = std::function<Value(Handle, const SoldierHands&)>;
    using Write = std::function<bool(Handle, const Value&)>;

    void soldier(const char* name, const char* about, Value::Kind kind, Read read_value, Write write_value,
                 const char* read_only = "")
    {
        Property property;
        property.name = std::string(kModule) + "." + name;
        property.about = about;
        property.scope = Scope::soldier;
        property.kind = kind;
        ActuationCore* const core = &core_;
        property.get = [core, read_value](std::uint64_t who, Value& out, std::string& error) {
            const SoldierHands* const row = std::as_const(*core).soldier(static_cast<Handle>(who));
            if (!row)
            {
                error = core->why();
                return false;
            }
            out = read_value(static_cast<Handle>(who), *row);
            return true;
        };
        if (write_value)
            property.set = [core, write_value](std::uint64_t who, const Value& in, std::string& error) {
                if (core->soldier(static_cast<Handle>(who)) && write_value(static_cast<Handle>(who), in))
                    return true;
                error = core->why();
                return false;
            };
        property.read_only = read_only;
        add(std::move(property));
    }

    void setting(const char* name, const char* about, const char* pointer, bool ActuationSettings::*held)
    {
        Property property;
        property.name = std::string(kModule) + "." + name;
        property.about = about;
        property.kind = Value::Kind::boolean;
        ActuationCore* const core = &core_;
        property.get = [core, held](std::uint64_t, Value& out, std::string&) {
            out = Value::flag(core->settings().*held);
            return true;
        };
        property.set = [core, pointer](std::uint64_t, const Value& in, std::string& error) {
            return core->change(kSettings, pointer, in, error);
        };
        add(std::move(property));
    }

    void counter(const char* name, const char* about, std::function<std::uint64_t()> read_count,
                 std::function<void(std::uint64_t)> write_count)
    {
        Property property;
        property.name = std::string(kModule) + "." + name;
        property.about = about;
        property.kind = Value::Kind::number;
        property.get = [read_count](std::uint64_t, Value& out, std::string&) {
            out = Value::num(static_cast<double>(read_count()));
            return true;
        };
        property.set = [write_count](std::uint64_t, const Value& in, std::string& error) {
            if (!(in.number >= 0))
            {
                error = "a counter is 0 or more";
                return false;
            }
            write_count(static_cast<std::uint64_t>(in.number));
            return true;
        };
        add(std::move(property));
    }

    void query(const char* name, const char* about, std::vector<Param> params, Value::Kind result,
               std::function<bool(const Value&, Value&, std::string&)> call)
    {
        entry(name, about, false, std::move(params), result, std::move(call));
    }

    // Carries an action out and hands on why it was refused.
    void command(const char* name, const char* about, std::vector<Param> params,
                 std::function<bool(Handle, const Value&)> action)
    {
        params.insert(params.begin(), Param{"npc", Value::Kind::entity, false, "the soldier"});
        ActuationCore* const core = &core_;
        entry(name, about, true, std::move(params), Value::Kind::boolean,
              [core, action](const Value& args, Value& out, std::string& error) {
                  if (!action(args.entity_or("npc", kNoHandle), args))
                  {
                      error = core->why();
                      return false;
                  }
                  out = Value::flag(true);
                  return true;
              });
    }

    void event(const char* name, const char* about, std::vector<Param> fields = {})
    {
        registry_.describe_event(kModule, EventDoc{std::string(kModule) + "." + name, about, std::move(fields)});
    }

    // 1 that has no name of this module.
    void outside_event(const char* kind, const char* about, std::vector<Param> fields)
    {
        registry_.describe_event(kModule, EventDoc{kind, about, std::move(fields)});
    }

  private:
    void entry(const char* name, const char* about, bool command_in, std::vector<Param> params, Value::Kind result,
               std::function<bool(const Value&, Value&, std::string&)> call)
    {
        RegistryEntry item;
        item.name = std::string(kModule) + "." + name;
        item.about = about;
        item.command = command_in;
        item.params = std::move(params);
        item.result = result;
        item.call = std::move(call);
        add(std::move(item));
    }
    template <class Item> void add(Item item)
    {
        std::string error;
        if (!registry_.add(kModule, std::move(item), error))
            problems_.push_back(error);
    }

    Registry& registry_;
    ActuationCore& core_;
    Problems& problems_;
};

Value ranges_value(const FireRanges& ranges)
{
    Value out = Value::object();
    out.set("burst_min", Value::num(ranges.burst_min))
        .set("burst_max", Value::num(ranges.burst_max))
        .set("rest_min", Value::num(ranges.rest_min))
        .set("rest_max", Value::num(ranges.rest_max));
    return out;
}

Value band_value(double low, double high, double best)
{
    Value out = Value::object();
    out.set("low", Value::num(low)).set("high", Value::num(high)).set("best", Value::num(best));
    return out;
}

Value weapon_value(const WeaponFacts& facts)
{
    Value out = Value::object();
    out.set("clip", Value::num(facts.clip))
        .set("clip_size", Value::num(facts.clip_size))
        .set("burst_min", Value::num(facts.burst_min))
        .set("burst_max", Value::num(facts.burst_max))
        .set("rest_min", Value::num(facts.rest_min))
        .set("rest_max", Value::num(facts.rest_max))
        .set("shots_per_second", Value::num(facts.shots_per_second))
        .set("spread_low", Value::num(facts.spread_low))
        .set("spread_high", Value::num(facts.spread_high))
        .set("damage_near", Value::num(facts.damage_near))
        .set("damage_far", Value::num(facts.damage_far))
        .set("heavy_near", Value::num(facts.heavy_near))
        .set("heavy_far", Value::num(facts.heavy_far))
        .set("near_distance", Value::num(facts.near_distance))
        .set("far_distance", Value::num(facts.far_distance))
        .set("range", Value::num(facts.range))
        .set("engage_min", Value::num(facts.engage_min))
        .set("engage_max", Value::num(facts.engage_max))
        .set("projectile_speed", Value::num(facts.projectile_speed))
        .set("suppresses", Value::flag(facts.suppresses));
    return out;
}

Value effect_value(const WeaponEffect& effect)
{
    Value out = Value::object();
    out.set("hit", Value::num(effect.hit)).set("damage_per_second", Value::num(effect.damage_per_second));
    return out;
}

const char* face_name(LegFace face)
{
    switch (face)
    {
    case LegFace::enemy:
        return "enemy";
    case LegFace::path:
        return "path";
    case LegFace::automatic:
        break;
    }
    return "automatic";
}

LegRequest leg_of(const Value& args)
{
    LegRequest out;
    const Value* const face = args.get("face");
    for (const LegFace known : {LegFace::enemy, LegFace::path})
        if (face && face->kind == Value::Kind::text && face->text == face_name(known))
            out.face = known;
    out.point = args.vector_or("point", Vec3{});
    out.arrive_radius = static_cast<float>(args.number_or("arrive_radius", 0));
    out.fight_radius = static_cast<float>(args.number_or("fight_radius", 0));
    out.urgent = args.flag_or("urgent", false);
    return out;
}

void soldier_values(Entries& on, ActuationCore& core)
{
    using Kind = Value::Kind;
    ActuationCore* const it = &core;
    on.soldier("leg",
               "the leg he is on: state, point, radii, face. Set a table with point to send him (face: automatic, "
               "enemy or path), null to end it",
               Kind::none,
               [](Handle, const SoldierHands& row) {
                   Value out = Value::object();
                   out.set("state", Value::str(leg_name(row.leg_state)))
                       .set("point", Value::vec(row.leg.point))
                       .set("arrive_radius", Value::num(row.leg.arrive_radius))
                       .set("fight_radius", Value::num(row.leg.fight_radius))
                       .set("urgent", Value::flag(row.leg.urgent))
                       .set("ordered", Value::num(row.leg_ordered))
                       .set("moved", Value::num(row.leg_moved))
                       .set("fallback_used", Value::flag(row.leg_again))
                       .set("face", Value::str(face_name(row.leg.face)))
                       .set("fights", Value::flag(row.leg_fights))
                       .set("fight_within", Value::num(row.leg_fight_within));
                   return out;
               },
               [it](Handle npc, const Value& in) {
                   if (in.kind == Kind::none)
                       return it->stop_leg(npc);
                   if (!in.get("point"))
                       return it->refuse_with("a leg is a table with a vector named point, or null");
                   return it->move_to(npc, leg_of(in));
               });
    on.soldier("rate", "rate of fire, a row of fire.json. Empty: the weapon's own", Kind::text,
               [](Handle, const SoldierHands& row) { return Value::str(row.rate); },
               [it](Handle npc, const Value& in) { return it->set_rate_of_fire(npc, in.text); });
    on.soldier("burst", "shots per burst and rest between bursts in force. Null: back to his rate of fire", Kind::none,
               [](Handle, const SoldierHands& row) {
                   Value out = ranges_value(row.has_forced ? row.forced : row.shaped);
                   out.set("forced", Value::flag(row.has_forced)).set("own", ranges_value(row.own));
                   return out;
               },
               [it](Handle npc, const Value& in) {
                   if (in.kind == Kind::none)
                       return it->set_ranges(npc, nullptr);
                   if (in.kind != Kind::table)
                       return it->refuse_with("a burst is a table or null");
                   const SoldierHands* const row = it->soldier(npc);
                   FireRanges ranges = row->has_forced ? row->forced : row->shaped;
                   ranges.burst_min = static_cast<int>(in.number_or("burst_min", ranges.burst_min));
                   ranges.burst_max = static_cast<int>(in.number_or("burst_max", ranges.burst_max));
                   ranges.rest_min = in.number_or("rest_min", ranges.rest_min);
                   ranges.rest_max = in.number_or("rest_max", ranges.rest_max);
                   return it->set_ranges(npc, &ranges);
               });
    on.soldier("pause_until", "game time until which no new shot starts, his schedule goes on", Kind::number,
               [](Handle, const SoldierHands& row) { return Value::num(row.hold.pause_until); },
               [it](Handle npc, const Value& in) { return it->hold_fire_until(npc, in.number); });
    on.soldier("bullets_until", "game time until which every single bullet is stopped", Kind::number,
               [](Handle, const SoldierHands& row) { return Value::num(row.hold.bullets_until); },
               [it](Handle npc, const Value& in) { return it->stop_bullets_until(npc, in.number); });
    on.soldier("ceased", "an ordered cease fire", Kind::boolean,
               [](Handle, const SoldierHands& row) { return Value::flag(row.hold.ceased); },
               [it](Handle npc, const Value& in) { return it->cease_fire(npc, in.boolean); });
    on.soldier("way_clips",
               "whether he moves with his model's blend over the way where the game asks for a clip of 1 way, as "
               "way_clips of actuation.json says. false: the game's own clips for him",
               Kind::boolean, [](Handle, const SoldierHands& row) { return Value::flag(!row.way_clips_own); },
               [it](Handle npc, const Value& in) { return it->set_way_clips(npc, in.boolean); });
    on.soldier("lane", "whether a friend is in his line of fire, who, since when and in how many seconds",
               Kind::table,
               [](Handle, const SoldierHands& row) {
                   Value out = Value::object();
                   out.set("active", Value::flag(row.line_active))
                       .set("blocked", Value::flag(row.lane.blocked))
                       .set("friend", Value::ent(row.lane.who))
                       .set("in_seconds", Value::num(row.lane.in_seconds))
                       .set("since", Value::num(row.lane_since))
                       .set("from", Value::vec(row.line.from))
                       .set("to", Value::vec(row.line.to));
                   return out;
               },
               nullptr, "it is measured from where his friends stand; set actuation.lowered to keep his weapon down");
    on.soldier("lowered", "his weapon is told to stay down", Kind::boolean,
               [](Handle, const SoldierHands& row) { return Value::flag(row.told_low); },
               [it](Handle npc, const Value& in) { return it->lower_weapon(npc, in.boolean); });
    on.soldier("lowering", "what his weapon does: up, low or raising", Kind::text,
               [](Handle, const SoldierHands& row) { return Value::str(lowering_name(row.lowering.phase())); },
               [it](Handle npc, const Value& in) {
                   if (in.text != "up" && in.text != "low")
                       return it->refuse_with("only up and low can be asked for, raising is the way between them");
                   return it->lower_weapon(npc, in.text == "low");
               });
    on.soldier("stress", "0 calm to 1 fully suppressed, makes his aim worse", Kind::number,
               [](Handle, const SoldierHands& row) { return Value::num(row.stress); },
               [it](Handle npc, const Value& in) {
                   if (in.number < 0 || in.number > 1)
                       return it->refuse_with("stress is between 0 and 1");
                   it->set_stress(npc, in.number);
                   return true;
               });
    on.soldier("aim", "how far his weapon points off his target, in degrees. Set yaw and pitch to push it off",
               Kind::table,
               [](Handle, const SoldierHands& row) {
                   const AimError error = row.aim.error();
                   Value out = Value::object();
                   out.set("yaw", Value::num(error.yaw))
                       .set("pitch", Value::num(error.pitch))
                       .set("target", Value::ent(row.aim.target()))
                       .set("reacted", Value::flag(row.aim.reacted()))
                       .set("reacts_at", Value::num(row.aim.reacts_at()))
                       .set("started", Value::num(row.aim.started()));
                   return out;
               },
               [it](Handle npc, const Value& in) {
                   SoldierHands* const row = it->soldier(npc);
                   if (row->aim.target() == kNoHandle)
                       return it->refuse_with("he aims at nobody");
                   AimError error;
                   error.yaw = in.number_or("yaw", 0);
                   error.pitch = in.number_or("pitch", 0);
                   row->aim.push(error);
                   return true;
               });
    on.soldier("envelope", "the distances where his weapon does best against his enemy. Null: worked out again",
               Kind::none,
               [it](Handle npc, const SoldierHands& row) {
                   BodyFacts facts;
                   RangeBand band;
                   if (!it->body(npc, facts) || !it->best_range(npc, facts.enemy, band))
                       return Value();
                   Value out = band_value(band.low, band.high, band.best);
                   out.set("forced", Value::flag(row.has_band));
                   return out;
               },
               [it](Handle npc, const Value& in) {
                   if (in.kind == Kind::none)
                       return it->set_band(npc, nullptr);
                   if (in.kind != Kind::table || !in.get("low") || !in.get("high"))
                       return it->refuse_with("an envelope is a table with low, high and best, or null");
                   Band band;
                   band.low = in.number_or("low", 0);
                   band.high = in.number_or("high", 0);
                   band.best = in.number_or("best", (band.low + band.high) / 2);
                   return it->set_band(npc, &band);
               });
    on.soldier("clip",
               "the full-body clip that was started for him: lowered, salute, guard_post, relaxed_walk or empty",
               Kind::text, [](Handle, const SoldierHands& row) { return Value::str(row.clip); },
               [it](Handle npc, const Value& in) {
                   ClipUse use = ClipUse::lowered;
                   if (in.text.empty())
                       return it->clear_clip(npc);
                   if (!clip_use(in.text, use))
                       return it->refuse_with("no clip use is named " + in.text);
                   return it->play(npc, use, 0);
               });
    on.soldier("clip_action",
               "what his body does now, a name of \"priorities\" in actuation.json, or empty: decides what may take its "
               "place",
               Kind::text, [it](Handle npc, const SoldierHands& row) { return Value::str(it->action_of(npc, row)); },
               nullptr, "it goes with the clip, name the action where you play one");
    on.soldier("clip_until", "game time the started clip ends", Kind::number,
               [](Handle, const SoldierHands& row) { return Value::num(row.clip_until); },
               [it](Handle npc, const Value& in) {
                   SoldierHands* const row = it->soldier(npc);
                   if (row->clip.empty())
                       return it->refuse_with("no clip was started for him");
                   row->clip_until = in.number;
                   return true;
               });
    on.soldier("pose", "the clip he shows instead of the game's own standing or moving one", Kind::text,
               [](Handle, const SoldierHands& row) { return Value::str(row.pose ? row.pose->name : std::string()); },
               nullptr, "it follows from actuation.lowered and actuation.guard and his model; set those");
    on.soldier("guard", "he stands guard until the first suspicion", Kind::boolean,
               [](Handle, const SoldierHands& row) { return Value::flag(row.guard); },
               [it](Handle npc, const Value& in) { return it->guard_post(npc, in.boolean); });
    on.soldier("salute_next", "the earliest game time of his next salute", Kind::number,
               [it](Handle npc, const SoldierHands&) { return Value::num(it->salutes().next(npc)); },
               [it](Handle npc, const Value& in) {
                   it->salutes().set_next(npc, in.number);
                   return true;
               });
    on.soldier("greeting", "the player he is about to salute. Set a player to salute him now", Kind::entity,
               [it](Handle npc, const SoldierHands& row) {
                   return Value::ent(row.salute_to != kNoHandle ? row.salute_to : it->salutes().greeting(npc));
               },
               [it](Handle npc, const Value& in) { return it->salute(npc, in.entity); });
    on.soldier("downable", "a hit that would kill him leaves him lying instead. Set false for a downed man, he dies",
               Kind::boolean, [](Handle, const SoldierHands& row) { return Value::flag(row.downable); },
               [it](Handle npc, const Value& in) { return it->set_downable(npc, in.boolean); });
    on.soldier("led", "he follows a player with the game's own behavior, or a script set this: his squad gives him no orders",
               Kind::boolean, [it](Handle npc, const SoldierHands&) { return Value::flag(it->led(npc)); },
               [it](Handle npc, const Value& in) { return it->set_led(npc, in.boolean); });
    on.soldier("downed", "he lies there, out of the fight", Kind::boolean,
               [](Handle, const SoldierHands& row) { return Value::flag(row.downed); }, nullptr,
               "a hit does it when actuation.downable is on");
    on.soldier("weapon_down", "his weapon lies on the ground. Set true to make him drop it, false to give it back",
               Kind::boolean, [](Handle, const SoldierHands& row) { return Value::flag(row.weapon_down); },
               [it](Handle npc, const Value& in) {
                   std::string error;
                   return in.boolean ? it->drop_weapon(npc, error) : it->take_up_weapon(npc, error);
               });
    on.soldier("disabled", "he lies there with health left. Set true to take him out of the fight, false to bring him back",
               Kind::boolean, [](Handle, const SoldierHands& row) { return Value::flag(row.downed && row.disabled); },
               [it](Handle npc, const Value& in) {
                   std::string error;
                   return in.boolean ? it->disable(npc, error) : it->get_up(npc, 0);
               });
    on.soldier("dying", "the clip of his model he dies with. Empty: he dies at once", Kind::text,
               [](Handle, const SoldierHands& row) { return Value::str(row.dying); },
               [it](Handle npc, const Value& in) { return it->set_dying(npc, in.text); });
    on.soldier("next_schedule", "the schedule he takes at his next choice. Empty: his own choice", Kind::text,
               [](Handle, const SoldierHands& row) { return Value::str(row.schedule); },
               [it](Handle npc, const Value& in) { return it->choose_schedule(npc, in.text); });
    on.soldier("turn", "what he does at a patrol corner: walking, stopping or starting", Kind::text,
               [](Handle, const SoldierHands& row) { return Value::str(turn_name(row.turn.phase())); }, nullptr,
               "it follows the clip the game plays at the corner; switch it with actuation.patrol_turns");
    on.soldier("capability", "which full-body clips his model can play, and names it has with another rig's length",
               Kind::table,
               [it](Handle npc, const SoldierHands&) {
                   Value out = Value::object();
                   for (const ClipUse use :
                        {ClipUse::lowered, ClipUse::salute, ClipUse::guard_post, ClipUse::relaxed_walk})
                       out.set(clip_use_name(use), Value::flag(it->has_clip(npc, use)));
                   Value refused = Value::array();
                   if (const ModelClips* const known = it->clips(npc))
                   {
                       out.set("clips", Value::num(static_cast<double>(known->size())));
                       for (const std::string& name : known->refused())
                           refused.add(Value::str(name));
                   }
                   out.set("refused", std::move(refused));
                   return out;
               },
               nullptr, "a clip counts only when his model has it with the measured length; add clips to his model or "
                        "rows to patrol-animation.json");
    on.soldier("shots", "bullets he fired, bullets that were stopped and the time of the last one", Kind::table,
               [](Handle, const SoldierHands& row) {
                   Value out = Value::object();
                   out.set("fired", Value::num(static_cast<double>(row.bullets)))
                       .set("stopped", Value::num(static_cast<double>(row.stopped)))
                       .set("last", Value::num(row.last_shot));
                   return out;
               },
               nullptr, "it counts what happened");
    on.soldier("look", "the place his head is turned to and until when. Set a table with place, seconds and turn "
                       "(the body too), null ends it",
               Kind::none,
               [it](Handle, const SoldierHands& row) {
                   Value out;
                   if (row.look_until > it->now())
                   {
                       out = Value::object();
                       out.set("place", Value::vec(row.look))
                           .set("until", Value::num(row.look_until))
                           .set("turn", Value::flag(row.look_turns));
                   }
                   return out;
               },
               [it](Handle npc, const Value& in) {
                   if (in.kind == Kind::none)
                       return it->look_at(npc, nullptr, 0, false);
                   if (in.kind != Kind::table || !in.get("place") || !(in.number_or("seconds", 0) > 0))
                       return it->refuse_with("a look is a table with place and seconds above 0, or null");
                   const Vec3 at = in.vector_or("place", Vec3{});
                   return it->look_at(npc, &at, in.number_or("seconds", 0), in.flag_or("turn", false));
               });
    on.soldier("aim_place", "where he shoots instead of at his enemy: place, radius of the region, until. Null: his "
                            "enemy, at the part of him that can be hit",
               Kind::none,
               [it](Handle, const SoldierHands& row) {
                   Value out;
                   if (row.has_place && row.place.until > it->now())
                   {
                       out = Value::object();
                       out.set("place", Value::vec(row.place.point))
                           .set("radius", Value::num(row.place.radius))
                           .set("until", Value::num(row.place.until));
                   }
                   return out;
               },
               [it](Handle npc, const Value& in) {
                   if (in.kind == Kind::none)
                       return it->aim_at(npc, nullptr);
                   if (in.kind != Kind::table || !in.get("place") || !in.get("until"))
                       return it->refuse_with("an aim place is a table with place, until and radius, or null");
                   AimPlace place;
                   place.point = in.vector_or("place", Vec3{});
                   place.radius = static_cast<float>(in.number_or("radius", 0));
                   place.until = in.number_or("until", 0);
                   return it->aim_at(npc, &place);
               });
    on.soldier("skill", "what difficulty, morale and his enemy's awareness make of his fire: reaction_scale, "
                        "reaction_floor_s, accuracy_scale, miss_add, first_shots_s, unseen_grace_s, unaware, "
                        "damage_share of a target's full health within damage_window_s, 0 for no limit. The "
                        "member module sets it again at his next decision while it plans for him",
               Kind::table,
               [](Handle, const SoldierHands& row) {
                   Value out = Value::object();
                   out.set("reaction_scale", Value::num(row.skill.reaction_scale))
                       .set("reaction_floor_s", Value::num(row.skill.reaction_floor_s))
                       .set("accuracy_scale", Value::num(row.skill.accuracy_scale))
                       .set("miss_add", Value::num(row.skill.miss_add))
                       .set("first_shots_s", Value::num(row.skill.first_shots_s))
                       .set("unseen_grace_s", Value::num(row.skill.unseen_grace_s))
                       .set("unaware", Value::flag(row.skill.unaware))
                       .set("damage_share", Value::num(row.skill.damage_share))
                       .set("damage_window_s", Value::num(row.skill.damage_window_s));
                   return out;
               },
               [it](Handle npc, const Value& in) {
                   FireSkill skill = it->soldier(npc)->skill;
                   skill.reaction_scale = in.number_or("reaction_scale", skill.reaction_scale);
                   skill.reaction_floor_s = in.number_or("reaction_floor_s", skill.reaction_floor_s);
                   skill.accuracy_scale = in.number_or("accuracy_scale", skill.accuracy_scale);
                   skill.miss_add = in.number_or("miss_add", skill.miss_add);
                   skill.first_shots_s = in.number_or("first_shots_s", skill.first_shots_s);
                   skill.unseen_grace_s = in.number_or("unseen_grace_s", skill.unseen_grace_s);
                   skill.unaware = in.flag_or("unaware", skill.unaware);
                   skill.damage_share = in.number_or("damage_share", skill.damage_share);
                   skill.damage_window_s = in.number_or("damage_window_s", skill.damage_window_s);
                   if (!(skill.reaction_scale > 0) || !(skill.accuracy_scale > 0) || skill.miss_add < 0 ||
                       skill.miss_add > 1)
                       return it->refuse_with("the scales are above 0 and miss_add is between 0 and 1");
                   if (skill.damage_share < 0 || skill.damage_window_s < 0)
                       return it->refuse_with("the share and the window of the damage are 0 or more");
                   it->set_skill(npc, skill);
                   return true;
               });
    on.soldier("target", "the enemy he fights. Set 1 to make it his enemy", Kind::entity,
               [it](Handle npc, const SoldierHands&) {
                   BodyFacts facts;
                   return it->body(npc, facts) && facts.enemy != kNoHandle ? Value::ent(facts.enemy) : Value();
               },
               [it](Handle npc, const Value& in) { return it->choose_enemy(npc, in.entity); });
    on.soldier("visible_part", "the part of his enemy that can be hit, from the enemy's feet, and the share of him in "
                               "view. Null: nothing of him can be hit, or nobody looked yet",
               Kind::none,
               [](Handle, const SoldierHands& row) {
                   Value out;
                   if (row.part_of != kNoHandle)
                   {
                       out = Value::object();
                       out.set("of", Value::ent(row.part_of))
                           .set("place", Value::vec(row.part))
                           .set("share", Value::num(row.part_share));
                   }
                   return out;
               },
               nullptr, "it is measured in the level; aim_place sets where he shoots");
}

void questions(Entries& on, ActuationCore& core)
{
    using Kind = Value::Kind;
    ActuationCore* const it = &core;
    const Param who{"npc", Kind::entity, false, "the soldier"};
    on.query("body", "where somebody stands, aims and moves, his health, state and enemy",
             {Param{"who", Kind::entity, false, "a soldier or a player"}}, Kind::table,
             [it](const Value& args, Value& out, std::string& error) {
                 BodyFacts facts;
                 if (!it->body(args.entity_or("who", kNoHandle), facts))
                 {
                     error = it->why();
                     return false;
                 }
                 out = Value::object();
                 out.set("origin", Value::vec(facts.origin))
                     .set("eye", Value::vec(facts.eye))
                     .set("aim", Value::vec(facts.aim))
                     .set("velocity", Value::vec(facts.velocity))
                     .set("crouched", Value::flag(facts.stance == Stance::crouched))
                     .set("team", Value::num(facts.team))
                     .set("health", Value::num(facts.health))
                     .set("max_health", Value::num(facts.max_health))
                     .set("state", Value::num(facts.state))
                     .set("enemy", Value::ent(facts.enemy))
                     .set("alive", Value::flag(facts.alive))
                     .set("moving", Value::flag(facts.moving))
                     .set("traversing", Value::flag(facts.traversing))
                     .set("scripted", Value::flag(facts.scripted));
                 return true;
             });
    on.query("clip_facts", "what his model says about 1 of its clips",
             {who, Param{"clip", Kind::text, false, "its name"}}, Kind::table,
             [it](const Value& args, Value& out, std::string& error) {
                 ClipFacts facts;
                 if (!it->clip_facts(args.entity_or("npc", kNoHandle), args.text_or("clip", ""), facts))
                 {
                     error = it->why();
                     return false;
                 }
                 Value events = Value::array();
                 for (const ClipEvent& event : facts.events)
                 {
                     Value row = Value::object();
                     row.set("name", Value::str(event.name))
                         .set("options", Value::str(event.options))
                         .set("at", Value::num(event.at));
                     events.add(std::move(row));
                 }
                 out = Value::object();
                 out.set("name", Value::str(facts.name))
                     .set("activity", Value::str(facts.activity))
                     .set("seconds", Value::num(facts.seconds))
                     .set("loop", Value::flag(facts.loop))
                     .set("additive", Value::flag(facts.additive))
                     .set("moves_body", Value::flag(facts.moves_body))
                     .set("movement", facts.has_movement ? Value::vec(facts.movement) : Value())
                     .set("turn", Value::num(facts.turn))
                     .set("events", std::move(events));
                 return true;
             });
    on.query("weapon", "the NPC fire data of the weapon he holds, mods included", {who}, Kind::table,
             [it](const Value& args, Value& out, std::string& error) {
                 WeaponFacts facts;
                 if (!it->weapon(args.entity_or("npc", kNoHandle), facts))
                 {
                     error = it->why();
                     return false;
                 }
                 out = weapon_value(facts);
                 return true;
             });
    on.query("sequence",
             "the game's name of an animation on this entity's model: the name itself, or the file of that name of "
             "whatever rig the model has. Empty when it has none",
             {Param{"who", Kind::entity, false, "anything animated"},
              Param{"name", Kind::text, false, "short, or with folders"}},
             Kind::text, [it](const Value& args, Value& out, std::string& error) {
                 std::string found;
                 if (!it->sequence_name(args.entity_or("who", kNoHandle), args.text_or("name", ""), found))
                 {
                     error = it->why();
                     return false;
                 }
                 out = Value::str(found);
                 return true;
             });
    on.query("known_ai_settings",
             "those of these AI settings the game has. A script that asks the game about others is stopped by it",
             {Param{"names", Kind::text, false, "with a space between them"}}, Kind::text,
             [it](const Value& args, Value& out, std::string&) {
                 out = Value::str(it->known_ai_settings(args.text_or("names", "")));
                 return true;
             });
    on.query("model_loaded", "whether this level has a model", {Param{"model", Kind::text, false, "its .rmdl name"}},
             Kind::boolean, [it](const Value& args, Value& out, std::string&) {
                 out = Value::flag(it->model_loaded(std::string(args.text_or("model", ""))));
                 return true;
             });
    on.query("ai_types", "every kind of NPC the game has AI settings of, sorted by name", {}, Kind::list,
             [it](const Value&, Value& out, std::string& error) {
                 std::vector<AiType> types;
                 if (!it->ai_types(types))
                 {
                     error = it->why();
                     return false;
                 }
                 out = Value::array();
                 for (const AiType& type : types)
                     out.add(Value::object()
                                 .set("name", Value::str(type.name))
                                 .set("base", Value::str(type.base))
                                 .set("title", Value::str(type.title))
                                 .set("model", Value::str(type.model))
                                 .set("weapon", Value::str(type.weapon))
                                 .set("loaded", Value::flag(type.loaded))
                                 .set("mechanical", Value::flag(type.mechanical))
                                 .set("non_combat", Value::flag(type.non_combat)));
                 return true;
             });
    on.query("best_range", "the distances where his weapon does best",
             {who, Param{"enemy", Kind::entity, true, "whose weapon, as his squad saw it last, to compare with"}},
             Kind::table,
             [it](const Value& args, Value& out, std::string& error) {
                 RangeBand band;
                 if (!it->best_range(args.entity_or("npc", kNoHandle), args.entity_or("enemy", kNoHandle), band))
                 {
                     error = it->why();
                     return false;
                 }
                 out = band_value(band.low, band.high, band.best);
                 return true;
             });
    on.query("weapon_named", "the NPC fire data of a weapon by the game's name, while this level has it loaded",
             {Param{"name", Kind::text, false, "such as mp_weapon_lmg"}}, Kind::table,
             [it](const Value& args, Value& out, std::string& error) {
                 WeaponFacts facts;
                 if (!it->weapon_named(args.text_or("name", ""), facts))
                 {
                     error = it->why();
                     return false;
                 }
                 out = weapon_value(facts);
                 return true;
             });
    on.query("weapon_effect", "chance to hit and damage per second of his weapon with his present aim",
             {who, Param{"distance", Kind::number, false, "units"},
              Param{"victim", Kind::entity, false, "whose armor counts"}},
             Kind::table,
             [it](const Value& args, Value& out, std::string& error) {
                 WeaponEffect effect;
                 if (!it->weapon_effect(args.entity_or("npc", kNoHandle), args.number_or("distance", 0), effect,
                                        args.entity_or("victim", kNoHandle)))
                 {
                     error = it->why();
                     return false;
                 }
                 out = effect_value(effect);
                 return true;
             });
    on.query("enemy_effect", "what the enemy's weapon, as his squad saw it last, does to him in the open",
             {who, Param{"enemy", Kind::entity, false, ""}, Param{"distance", Kind::number, false, "units"}},
             Kind::table, [it](const Value& args, Value& out, std::string& error) {
                 WeaponEffect effect;
                 if (!it->enemy_effect(args.entity_or("npc", kNoHandle), args.entity_or("enemy", kNoHandle),
                                       args.number_or("distance", 0), effect))
                 {
                     error = it->why();
                     return false;
                 }
                 out = effect_value(effect);
                 return true;
             });
    on.query("plan_throw", "the arc of his grenade to a place: found, reason, seconds, burst_seconds, burst",
             {who, Param{"at", Kind::vector, false, "where it shall burst"}}, Kind::table,
             [it](const Value& args, Value& out, std::string& error) {
                 spatial::Throw arc;
                 if (!it->plan_throw(args.entity_or("npc", kNoHandle), args.vector_or("at", Vec3{}), arc))
                 {
                     error = it->why();
                     return false;
                 }
                 out = Value::object();
                 out.set("found", Value::flag(arc.found))
                     .set("reason", Value::str(arc.reason))
                     .set("seconds", Value::num(arc.seconds))
                     .set("burst_seconds", Value::num(arc.burst_seconds))
                     .set("burst", Value::vec(arc.burst));
                 return true;
             });
    on.query("crosses_fire", "the friend whose line of fire a way crosses, null when it crosses none",
             {Param{"mover", Kind::entity, false, "who walks"}, Param{"from", Kind::vector, false, ""},
              Param{"to", Kind::vector, false, ""}},
             Kind::none, [it](const Value& args, Value& out, std::string&) {
                 Handle shooter = kNoHandle;
                 out = it->crosses_fire(args.entity_or("mover", kNoHandle), args.vector_or("from", Vec3{}),
                                        args.vector_or("to", Vec3{}), &shooter)
                           ? Value::ent(shooter)
                           : Value();
                 return true;
             });
    on.query("aimed_damage", "what well aimed shots of all soldiers should have taken from a target lately",
             {Param{"target", Kind::entity, false, ""}, Param{"seconds", Value::Kind::number, false, "how far back"}},
             Kind::number, [it](const Value& args, Value& out, std::string&) {
                 out = Value::num(it->aimed_damage(args.entity_or("target", kNoHandle), args.number_or("seconds", 0)));
                 return true;
             });
    on.query("rates", "the names of the rates of fire", {}, Kind::list, [it](const Value&, Value& out, std::string&) {
        out = Value::array();
        for (const auto& entry : it->fire().rates)
            out.add(Value::str(entry.first));
        return true;
    });
    on.query("soldiers", "every soldier this module steers", {}, Kind::list,
             [it](const Value&, Value& out, std::string&) {
                 out = Value::array();
                 for (const Handle npc : it->all())
                     out.add(Value::ent(npc));
                 return true;
             });
    on.query("captain", "the Shield Captain's values from TF|2 with the file and key each was read from", {},
             Kind::table, [it](const Value&, Value& out, std::string&) {
                 out = Value::object();
                 for (const auto& [name, value] : it->captain().values)
                 {
                     Value row = Value::object();
                     row.set("value", value.words.empty() ? Value::num(value.value) : Value::str(value.words))
                         .set("file", Value::str(value.file))
                         .set("key", Value::str(value.key))
                         .set("block", Value::str(value.block));
                     out.set(name, std::move(row));
                 }
                 return true;
             });
}

void actions(Entries& on, ActuationCore& core)
{
    using Kind = Value::Kind;
    ActuationCore* const it = &core;
    on.command("move_to", "sends him on a leg",
               {Param{"point", Kind::vector, false, "where to"},
                Param{"arrive_radius", Kind::number, true, "0: his own"},
                Param{"fight_radius", Kind::number, true, "he may stop for an enemy this close to the point"},
                Param{"urgent", Kind::boolean, true, "drops what he does now"}},
               [it](Handle npc, const Value& args) { return it->move_to(npc, leg_of(args)); });
    on.command("stop_leg", "ends the leg he is on", {}, [it](Handle npc, const Value&) { return it->stop_leg(npc); });
    on.command("reselect", "makes him choose a schedule again", {},
               [it](Handle npc, const Value&) { return it->reselect(npc); });
    on.command("choose_schedule", "his next choice becomes this schedule",
               {Param{"schedule", Kind::text, false, "a name from core.schedules"},
                Param{"now", Kind::boolean, true, "makes him choose at once"}},
               [it](Handle npc, const Value& args) {
                   return it->choose_schedule(npc, args.text_or("schedule", "")) &&
                          (!args.flag_or("now", false) || it->reselect(npc));
               });
    on.command("raise_condition", "he sees this condition at his next decision",
               {Param{"condition", Kind::text, false, "a name from core.conditions"}},
               [it](Handle npc, const Value& args) { return it->raise_condition(npc, args.text_or("condition", "")); });
    on.command("think_at", "sets the time of his next think", {Param{"time", Kind::number, false, "game time"}},
               [it](Handle npc, const Value& args) { return it->think_at(npc, args.number_or("time", 0)); });
    on.command("hold_fire", "no new shot until a time", {Param{"until", Kind::number, false, "game time"}},
               [it](Handle npc, const Value& args) { return it->hold_fire_until(npc, args.number_or("until", 0)); });
    on.command("stop_bullets", "no bullet at all until a time", {Param{"until", Kind::number, false, "game time"}},
               [it](Handle npc, const Value& args) { return it->stop_bullets_until(npc, args.number_or("until", 0)); });
    on.command("cease_fire", "orders a cease fire or ends it", {Param{"on", Kind::boolean, false, ""}},
               [it](Handle npc, const Value& args) { return it->cease_fire(npc, args.flag_or("on", true)); });
    on.command("lower_weapon", "weapon down or up again", {Param{"on", Kind::boolean, false, ""}},
               [it](Handle npc, const Value& args) { return it->lower_weapon(npc, args.flag_or("on", true)); });
    on.command("play", "plays a full-body clip his model has for a use",
               {Param{"use", Kind::text, false, "lowered, salute, guard_post or relaxed_walk"},
                Param{"seconds", Value::Kind::number, true, "left out: the clip's own length"}},
               [it](Handle npc, const Value& args) {
                   ClipUse use = ClipUse::lowered;
                   if (!clip_use(args.text_or("use", ""), use))
                       return it->refuse_with("no clip use is named " + std::string(args.text_or("use", "")));
                   return it->play(npc, use, args.number_or("seconds", 0));
               });
    const Param action{"action", Kind::text, true,
                       "what for, a name of \"priorities\" in actuation.json, left out: script"};
    on.command("clear_clip", "ends the started clip, unless it is more important", {action},
               [it](Handle npc, const Value& args) {
                   return it->clear_clip(npc, args.text_or("action", kPlainAction));
               });
    on.command("salute", "he salutes, when he is relaxed and his kind of NPC gives hand signals",
               {Param{"player", Kind::entity, true, "whom"}},
               [it](Handle npc, const Value& args) { return it->salute(npc, args.entity_or("player", kNoHandle)); });
    on.command("guard_post", "he takes or leaves the stance of a guard", {Param{"on", Kind::boolean, false, ""}},
               [it](Handle npc, const Value& args) { return it->guard_post(npc, args.flag_or("on", true)); });
    on.command("throw_grenade", "the game's own throw, needs an enemy and a grenade weapon",
               {Param{"at", Kind::vector, true, "left out: at his enemy"}}, [it](Handle npc, const Value& args) {
                   const Vec3 at = args.vector_or("at", Vec3{});
                   return it->throw_grenade(npc, args.get("at") ? &at : nullptr);
               });
    on.command("melee", "the game's own melee attack",
               {Param{"target", Kind::entity, true, "left out: the enemy he has"}},
               [it](Handle npc, const Value& args) { return it->melee(npc, args.entity_or("target", kNoHandle)); });
    on.command("play_sequence", "plays a clip of his model by its name with the whole body",
               {Param{"clip", Kind::text, false, ""}, Param{"yaw", Kind::number, true, "left out: as he stands"},
                Param{"holds", Kind::boolean, true, "a loop goes on until clear_clip, left out: it plays once"}, action},
               [it](Handle npc, const Value& args) {
                   const double yaw = args.number_or("yaw", 0);
                   return it->play_sequence(npc, args.text_or("clip", ""), args.get("yaw") ? &yaw : nullptr,
                                            args.flag_or("holds", false), args.text_or("action", kPlainAction));
               });
    on.command("play_pair", "he and a partner play 1 act from the same place in the same tick, or nobody does",
               {Param{"clip", Kind::text, false, "his part"},
                Param{"partner", Kind::entity, false, "another NPC or a body"},
                Param{"partner_clip", Kind::text, false, ""}, Param{"at", Kind::vector, false, "origin of the act"},
                Param{"yaw", Kind::number, false, ""}, action},
               [it](Handle npc, const Value& args) {
                   std::string error;
                   std::vector<ClipPart> parts{{npc, std::string(args.text_or("clip", ""))},
                                               {args.entity_or("partner", kNoHandle),
                                                std::string(args.text_or("partner_clip", ""))}};
                   for (ClipPart& part : parts)
                       part.action = args.text_or("action", kPlainAction);
                   return it->play_scene(parts, args.vector_or("at", Vec3{}), args.number_or("yaw", 0), error) ||
                          it->refuse_with(std::move(error));
               });
    on.command("play_layer", "plays a clip of his model on top of what his body does",
               {Param{"clip", Kind::text, false, ""}, Param{"weight", Kind::number, true, "0 to 1, left out: 1"},
                Param{"seconds", Value::Kind::number, true, "left out: to its end"},
                Param{"fade", Kind::number, true, "seconds it comes and goes in"}},
               [it](Handle npc, const Value& args) {
                   return it->play_layer(npc, std::string(args.text_or("clip", "")), args.number_or("weight", 1),
                                         args.number_or("seconds", 0), args.number_or("fade", 0));
               });
    on.command("stop_layer", "ends such a clip",
               {Param{"clip", Kind::text, false, ""}, Param{"fade", Kind::number, true, "seconds it goes in"}},
               [it](Handle npc, const Value& args) {
                   return it->stop_layer(npc, std::string(args.text_or("clip", "")), args.number_or("fade", 0));
               });
    on.command("heal", "gives him health back, never above his top health",
               {Param{"health", Kind::number, false, "points"}},
               [it](Handle npc, const Value& args) { return it->heal(npc, args.number_or("health", 0)); });
    on.command("hackable", "an enemy player can hack him, when the game has a hack for his kind of NPC",
               {Param{"on", Kind::boolean, false, ""}},
               [it](Handle npc, const Value& args) { return it->set_hackable(npc, args.flag_or("on", true)); });
}
} // namespace

void register_actuation(Registry& registry, ActuationCore& core, Problems& problems)
{
    Entries on(registry, core, problems);
    soldier_values(on, core);
    questions(on, core);
    actions(on, core);
    on.setting("long_bursts", "rates of fire may use bursts longer than the weapon's own", "/long_bursts",
               &ActuationSettings::long_bursts);
    on.setting("aim_model", "the aim has inertia and settles; off: the game's own spread", "/aim_model",
               &ActuationSettings::aim_model);
    on.setting("patrol_turns", "relaxed soldiers stop, turn and start at patrol corners", "/patrol_turns",
               &ActuationSettings::patrol_turns);

    ActuationCore* const it = &core;
    on.counter("gestures_missed", "hand signals that were asked for and that nobody could show, since the level began",
               [it] { return it->gestures_missed(); },
               [it](std::uint64_t count) { it->set_gestures_missed(count); });
    on.soldier("captain_state",
               "whether he got the values of captain.json: status none, due or done, the parts settings, health, "
               "shield and weapon, and left_out with the reasons. Set true to give them again",
               Value::Kind::none,
               [](Handle, const SoldierHands& row) {
                   Value out = Value::object();
                   out.set("status", Value::str(captain_name(row.captain)))
                       .set("settings", Value::flag(row.captain_settings))
                       .set("health", Value::flag(row.captain_health))
                       .set("shield", Value::flag(row.captain_shield))
                       .set("weapon", Value::flag(row.captain_weapon))
                       .set("left_out", Value::str(row.captain_left_out));
                   return out;
               },
               [it](Handle npc, const Value& in) {
                   if (in.kind == Value::Kind::boolean && in.boolean)
                       return it->make_captain(npc);
                   return it->refuse_with("only true can be set; set his health, shield and weapon to undo it");
               });
    on.command("gesture", "shows a hand signal. Refused and counted when his model has no clip for it",
               {Param{"activity", Value::Kind::text, false, "such as ACT_SIGNAL_HALT"}},
               [it](Handle npc, const Value& args) { return it->gesture(npc, args.text_or("activity", "")); });
    on.command("give_model",
               "gives any NPC another model that the level has loaded, also one that is no soldier. Not while a scripted "
               "animation plays: it would end",
               {Param{"model", Value::Kind::text, false, "such as mdl/robots/drone_air_attack/drone_air_attack_plasma.rmdl"}},
               [it](Handle npc, const Value& args) {
                   return it->give_model(npc, std::string(args.text_or("model", "")));
               });
    on.command("make_captain", "gives him the values of captain.json at the next tick", {},
               [it](Handle npc, const Value&) { return it->make_captain(npc); });

    const Param reason{"reason", Value::Kind::text, false, ""};
    on.event("managed", "a soldier is steered by this module from now on");
    on.event("capabilities", "the clips of a model were looked up",
             {Param{"model", Value::Value::Kind::text, false, ""}, Param{"clips", Value::Value::Kind::number, false, "that fit"},
              Param{"refused", Value::Value::Kind::number, false, "same name, another rig's length"}});
    on.event("hit", "he was hit, once for each hit: the game's hit group, its damage type bits and the damage",
             {Param{"group", Value::Kind::number, false, "hit group"}, Param{"kind", Value::Kind::number, false, "damage type bits"},
              Param{"damage", Value::Kind::number, false, "damage"}});
    on.event("reaction", "his whole body shows a hit",
             {Param{"clip", Value::Kind::text, false, "the clip"}, Param{"seconds", Value::Kind::number, false, "how long"},
              Param{"after", Value::Kind::number, false, "seconds since the last hit"}});
    on.event("leg", "a leg changed its state, the reason is the new one", {reason});
    on.event("fighting_leg", "he starts or stops facing his enemy with the weapon up while he moves: on or off",
             {reason});
    on.event("way_clip",
             "the clip he moves with. blend: the game asked for one that goes 1 way off his body, he moves with his "
             "model's clip of the same kind that follows the way. game: the game's own choice",
             {reason});
    on.event("move_start",
             "the game looked for a clip to set off with. none: he sets off without one, clip: the game's choice, "
             "turning: on a fighting leg, into the way first and then to the enemy",
             {reason});
    on.outside_event("soldier.surrendered", "his weapon is out of his hands and nobody's AI fights him", {});
    on.outside_event("soldier.rearmed", "he stopped being surrendered", {});
    on.outside_event("soldier.ride_started", "he takes a zipline, the subject; the position is where he leaves it",
                     {});
    on.outside_event("soldier.ride_ended", "his ride is over, the reason is how: arrived, fell, cut or no_start", {reason});
    on.outside_event("soldier.shoots_trap", "a trap of his, the subject, is worth a shot; the position is where to aim",
                     {Param{"seconds", Value::Kind::number, false, "how long that counts"}});
    on.outside_event("soldier.burns", "fire hurts him, he burns for this many seconds unless it hurts him again",
                     {Param{"seconds", Value::Kind::number, false, "how long"}});
    on.outside_event("soldier.downed", "a deadly hit left him lying, the subject did it", {});
    on.outside_event("soldier.weapon_dropped", "his weapon fell out of his hands, the subject hit him", {});
    on.outside_event("soldier.weapon_taken_up", "he holds the weapon again that he had dropped", {});
    on.outside_event("soldier.recovered", "a downed soldier is on his feet and fights again", {});
    on.outside_event("soldier.bled_out", "a downed soldier dies", {});
    on.outside_event("soldier.healed", "he got health back", {});
    on.outside_event("soldier.killed_unarmed", "he was killed after he had surrendered, the subject did it", {});
    on.outside_event("soldier.died", "he is dead; the subject hit him last, if it is known",
                     {Param{"team", Value::Kind::number, false, ""},
                      Param{"yaw", Value::Kind::number, false, "where he aimed"}});
    on.event("reselect", "he was made to choose again");
    on.event("schedule", "his next schedule was named, the reason is its name", {reason});
    on.event("condition", "a condition was raised, the reason is its name", {reason});
    on.event("rate", "his rate of fire changed, the reason is its name", {reason});
    on.event("hold", "a hold on his fire began or ended: pause, bullets, cease fire or weapons free", {reason});
    on.event("lane", "a friend entered or left his line of fire: blocked or clear", {reason});
    on.event("leaves_lane", "a friend stands in his line of fire, so the game has him go where he can shoot");
    on.event("lowered", "his weapon goes up, low or raising", {reason});
    on.event("reacted", "he reacted to a new target and starts to aim",
             {Param{"seconds", Value::Kind::number, false, "from the first look to the reaction"}});
    on.event("target", "another enemy was given to him, the subject");
    on.event("turned", "he turns on the spot to the place he watches");
    on.outside_event("aim.ray", "how far his line of fire is free; built only while somebody listens",
                     {Param{"npc", Value::Kind::number, false, "the soldier"},
                      Param{"free_length", Value::Kind::number, false, "units until the level stops a shot"},
                      Param{"target_distance", Value::Kind::number, false, "units to the point he aims at"}});
    on.event("pose", "the clip he shows while standing or moving changed",
             {Param{"clip", Value::Kind::text, false, ""}});
    on.event("clip", "a clip was started (the reason is its use), ended or was cut by suspicion (startled)", {reason});
    on.event("face_lost", "something took his face away and it was put back, the reason is its clip",
             {Param{"reason", Value::Kind::text, false, "the clip"}});
    on.event("gesture", "he shows a hand signal, the reason is its activity", {reason});
    on.event("captain", "he got the captain's values: complete, or what was left out and why", {reason});
    on.event("salute", "he salutes the subject");
    on.event("guard_post", "he took or ended a guard post", {reason});
    on.event("turn", "his turn at a patrol corner: walking, stopping or starting", {reason});
    on.event("grenade", "he was told to throw a grenade");
    on.event("thrown", "the grenade he was told to throw has left his hand");
    on.event("throw_failed", "the grenade he was told to throw never left his hand", {reason});
    on.event("melee", "he was told to attack the subject in close combat");
    on.event("shot", "he fired a bullet; built only while somebody listens");
    on.event("gate", "what keeps his next shot back changed; built only while somebody listens",
             {Param{"reason", Value::Kind::text, false, "empty when nothing does"}});
    on.event("bullet_stopped", "a bullet was stopped: friend, lowered, cease fire, rate or stopped; built only while "
                               "somebody listens",
             {reason});
}
} // namespace npci
