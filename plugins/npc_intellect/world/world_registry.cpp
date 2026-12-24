// Every value, query, command and event of the world service under a name, for the script bridge. Engine-free.
// Tables from script and tables to script use the same member names, so an answer can be given back as a question.
#include "world_service.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace npci
{
using namespace spatial;

namespace
{
using Kind = Value::Kind;

// Out.

Value count_of(std::size_t count)
{
    return Value::num(static_cast<double>(count));
}

// 64 bits do not fit into a script number.
Value id_of(std::uint64_t id)
{
    return Value::str(std::to_string(id));
}

template <class Items, class Make> Value list_of(const Items& items, Make make)
{
    Value list = Value::array();
    for (const auto& item : items)
        list.add(make(item));
    return list;
}

Value points_of(const std::vector<Vec3>& points)
{
    return list_of(points, [](const Vec3& point) { return Value::vec(point); });
}

Value numbers_of(const std::vector<std::size_t>& numbers)
{
    return list_of(numbers, [](std::size_t number) { return count_of(number); });
}

Value entity_or_none(Handle who)
{
    return who == kNoHandle ? Value{} : Value::ent(who);
}

const char* stance_name(Stance stance)
{
    return stance == Stance::crouched ? "crouched" : "standing";
}

const char* sight_name(Sight sight)
{
    switch (sight)
    {
    case Sight::none:
        return "none";
    case Sight::some:
        return "some";
    case Sight::full:
        return "full";
    case Sight::unknown:
        break;
    }
    return "unknown";
}

const char* end_name(LegEnd end)
{
    switch (end)
    {
    case LegEnd::cover:
        return "cover";
    case LegEnd::traverse:
        return "traverse";
    case LegEnd::threshold:
        return "threshold";
    case LegEnd::ride:
        return "ride";
    case LegEnd::goal:
        break;
    }
    return "goal";
}

Value value_of(const Exposure& exposure)
{
    return Value::object().set("seen", Value::num(exposure.seen)).set("hittable", Value::num(exposure.hittable));
}

Value value_of(const CoverSpot& spot)
{
    Value table = Value::object();
    table.set("spot", id_of(spot.id))
        .set("cover", Value::str(name_of(spot.kind)))
        .set("position", Value::vec(spot.position))
        .set("yaw", Value::num(spot.yaw))
        .set("arc_left", Value::num(spot.arc_left))
        .set("arc_right", Value::num(spot.arc_right))
        .set("wall_distance", Value::num(spot.distance))
        .set("fire_from", Value::vec(spot.fire_from))
        .set("stance", Value::str(stance_name(spot.hidden_stance())))
        .set("can_fire", Value::flag(spot.can_fire()))
        .set("entity", entity_or_none(spot.entity));
    return table;
}

Value value_of(const CoverAnswer& answer)
{
    Value table = Value::object();
    table.set("open", Value::flag(answer.open))
        .set("bound", Value::num(answer.bound))
        .set("tested", count_of(answer.tested))
        .set("spots", list_of(answer.best, [](const CoverChoice& choice) {
                 Value row = value_of(choice.spot);
                 row.set("score", Value::num(choice.score))
                     .set("seconds", Value::num(choice.seconds))
                     .set("hidden", value_of(choice.hidden))
                     .set("firing", value_of(choice.firing))
                     .set("line", Value::flag(choice.line))
                     .set("target", entity_or_none(choice.target));
                 return row;
             }));
    return table;
}

Value value_of(const Ride& ride)
{
    return Value::object()
        .set("line", entity_or_none(ride.line))
        .set("on", Value::vec(ride.on))
        .set("off", Value::vec(ride.off))
        .set("seconds", Value::num(ride.seconds));
}

Value value_of(const Leg& leg)
{
    Value table = Value::object();
    table.set("end", Value::str(end_name(leg.end)))
        .set("goal", Value::vec(leg.goal))
        .set("tolerance", Value::num(leg.tolerance))
        .set("points", points_of(leg.points))
        .set("sprint", Value::flag(leg.sprint))
        .set("stance_at_end", Value::str(stance_name(leg.stance_at_end)))
        .set("facing", leg.has_facing ? Value::num(leg.facing) : Value{})
        .set("may_shoot", Value::flag(leg.may_shoot))
        .set("no_stop", Value::flag(leg.no_stop))
        .set("seconds", Value::num(leg.seconds))
        .set("exposed_seconds", Value::num(leg.exposed_seconds))
        .set("crossing", Value::flag(leg.crossing))
        .set("cover", leg.has_cover ? value_of(leg.cover) : Value{})
        .set("ride", leg.ride ? value_of(*leg.ride) : Value{});
    return table;
}

Value value_of(const Route& route)
{
    Value table = Value::object();
    table.set("found", Value::flag(route.found))
        .set("open", Value::flag(route.open))
        .set("seconds", Value::num(route.seconds))
        .set("cost", Value::num(route.cost))
        .set("exposed_seconds", Value::num(route.exposed_seconds))
        .set("longest_exposed_seconds", Value::num(route.longest_exposed_seconds))
        .set("polygons", count_of(route.corridor.size()))
        .set("legs", list_of(route.legs, [](const Leg& leg) { return value_of(leg); }));
    return table;
}

constexpr SearchKind kSearchKinds[] = {SearchKind::route, SearchKind::flank, SearchKind::intercept};

Value value_of(const Interception& found)
{
    return Value::object()
        .set("found", Value::flag(found.found))
        .set("position", Value::vec(found.where))
        .set("target_seconds", Value::num(found.target_seconds))
        .set("own_seconds", Value::num(found.own_seconds));
}

Value value_of(const FrontPlace& place)
{
    return Value::object()
        .set("position", Value::vec(place.position))
        .set("toward", Value::vec(place.toward))
        .set("own", Value::num(place.own))
        .set("enemy", Value::num(place.enemy))
        .set("own_beyond", Value::num(place.own_beyond))
        .set("enemy_beyond", Value::num(place.enemy_beyond))
        .set("margin", Value::num(place.margin()));
}

Value value_of(const Threshold& threshold)
{
    Value table = Value::object();
    table.set("id", id_of(threshold.id))
        .set("position", Value::vec(threshold.centre))
        .set("a", Value::vec(threshold.a))
        .set("b", Value::vec(threshold.b))
        .set("through", Value::vec(threshold.through))
        .set("width", Value::num(threshold.width))
        .set("height", Value::num(threshold.height))
        .set("bodies", Value::num(threshold.bodies))
        .set("door", entity_or_none(threshold.door));
    return table;
}

Value value_of(const Region& region)
{
    return Value::object()
        .set("position", Value::vec(region.centre))
        .set("area", Value::num(region.area))
        .set("polygons", count_of(region.polygons.size()))
        .set("thresholds", numbers_of(region.thresholds));
}

Value value_of(const ClearingPlan& plan)
{
    Value table = Value::object();
    table.set("found", Value::flag(plan.found)).set("open", Value::flag(plan.open));
    if (!plan.found)
        return table;
    table.set("threshold", value_of(plan.threshold))
        .set("inward", Value::vec(plan.inward))
        .set("room", value_of(plan.room))
        .set("stack", list_of(plan.stack,
                              [](const StackPoint& point) {
                                  return Value::object()
                                      .set("position", Value::vec(point.position))
                                      .set("yaw", Value::num(point.yaw))
                                      .set("side", Value::str(point.side == 0 ? "left" : "right"))
                                      .set("order", Value::num(point.order));
                              }))
        .set("pie", list_of(plan.pie,
                            [](const PiePoint& point) {
                                return Value::object()
                                    .set("position", Value::vec(point.position))
                                    .set("yaw", Value::num(point.yaw))
                                    .set("reveals", numbers_of(point.reveals));
                            }))
        .set("corners", list_of(plan.corners,
                                [](const HiddenCorner& corner) {
                                    return Value::object()
                                        .set("position", Value::vec(corner.position))
                                        .set("after_pie", Value::flag(corner.after_pie))
                                        .set("distance", Value::num(corner.distance));
                                }))
        .set("interior", list_of(plan.interior, [](const InteriorPoint& point) {
                 return Value::object()
                     .set("position", Value::vec(point.position))
                     .set("yaw", Value::num(point.yaw))
                     .set("sector_from", Value::num(point.sector_from))
                     .set("sector_to", Value::num(point.sector_to))
                     .set("corners", numbers_of(point.corners));
             }));
    return table;
}

Value value_of(const Throw& result)
{
    Value table = Value::object();
    table.set("found", Value::flag(result.found))
        .set("reason", Value::str(result.reason))
        .set("from", Value::vec(result.from))
        .set("velocity", Value::vec(result.velocity))
        .set("seconds", Value::num(result.seconds))
        .set("burst_seconds", Value::num(result.burst_seconds))
        .set("landing", Value::vec(result.landing))
        .set("burst", Value::vec(result.burst))
        .set("error", Value::num(result.error_radius))
        .set("banked", Value::flag(result.banked))
        .set("aim", Value::vec(result.aim))
        .set("points", points_of(result.points));
    return table;
}

constexpr std::pair<ZoneShape, const char*> kShapes[] = {{ZoneShape::sphere, "sphere"},
                                                         {ZoneShape::cylinder, "cylinder"},
                                                         {ZoneShape::capsule, "capsule"},
                                                         {ZoneShape::cone, "cone"}};
const char* shape_name(ZoneShape shape)
{
    for (const auto& [known, name] : kShapes)
        if (known == shape)
            return name;
    return "";
}

struct ZoneNumber
{
    const char* name;
    float Zone::*to;
};
constexpr ZoneNumber kZoneNumbers[] = {{"inner_radius", &Zone::inner_radius}, {"radius", &Zone::outer_radius},
                                       {"height", &Zone::height},             {"half_angle", &Zone::half_angle},
                                       {"error", &Zone::error},               {"damage", &Zone::damage}};
struct ZoneFlag
{
    const char* name;
    bool Zone::*to;
};
constexpr ZoneFlag kZoneFlags[] = {{"lasting", &Zone::lasting},
                                   {"blocks_sight", &Zone::blocks_sight},
                                   {"blocks_shots", &Zone::blocks_shots},
                                   {"walls_stop_it", &Zone::walls_stop_it}};

Value value_of(const Zone& zone)
{
    Value table = Value::object();
    table.set("id", Value::str(zone.id))
        .set("danger", Value::str(zone.kind))
        .set("source", entity_or_none(zone.source))
        .set("team", Value::num(zone.team))
        .set("shape", Value::str(shape_name(zone.shape)))
        .set("position", Value::vec(zone.centre))
        .set("end", Value::vec(zone.end))
        .set("starts", Value::num(zone.starts))
        .set("ends", Value::num(zone.ends));
    for (const ZoneNumber& number : kZoneNumbers)
        table.set(number.name, Value::num(zone.*number.to));
    for (const ZoneFlag& one : kZoneFlags)
        table.set(one.name, Value::flag(zone.*one.to));
    return table;
}

struct BodyNumber
{
    const char* name;
    float Body::*to;
};
constexpr BodyNumber kBodyNumbers[] = {{"radius", &Body::radius},
                                       {"height", &Body::height},
                                       {"step", &Body::step},
                                       {"crouched_height", &Body::crouched_height},
                                       {"crouched_eye", &Body::crouched_eye},
                                       {"standing_eye", &Body::standing_eye},
                                       {"muzzle", &Body::muzzle},
                                       {"mesh_voxel", &Body::mesh_voxel}};

constexpr std::pair<ClaimKind, const char*> kClaims[] = {{ClaimKind::spot, "spot"},
                                                         {ClaimKind::way, "way"},
                                                         {ClaimKind::lane, "lane"},
                                                         {ClaimKind::threshold, "threshold"},
                                                         {ClaimKind::target, "target"}};

Value value_of(const Claim& claim)
{
    Value table = Value::object();
    for (const auto& [known, name] : kClaims)
        if (known == claim.kind)
            table.set("claim", Value::str(name));
    table.set("id", id_of(claim.id))
        .set("position", Value::vec(claim.centre))
        .set("end", Value::vec(claim.end))
        .set("radius", Value::num(claim.radius))
        .set("hold", Value::num(claim.hold))
        .set("key", id_of(claim.key))
        .set("way", list_of(claim.way, [](const PathStep& on) {
                 return Value::object()
                     .set("polygon", Value::num(on.polygon))
                     .set("arrival", Value::num(on.arrival));
             }));
    return table;
}

// In.

bool number_in(const Value& table, const char* name, float& out, std::string& error)
{
    const Value* const given = table.get(name);
    if (!given || given->kind == Kind::none)
        return true;
    if (given->kind != Kind::number || !std::isfinite(given->number))
    {
        error = std::string(name) + " has to be a number";
        return false;
    }
    out = static_cast<float>(given->number);
    return true;
}

bool vector_in(const Value& table, const char* name, Vec3& out, std::string& error)
{
    const Value* const given = table.get(name);
    if (!given || given->kind != Kind::vector)
    {
        error = std::string(name) + " has to be a vector";
        return false;
    }
    out = given->vector;
    return true;
}

bool id_in(const Value& value, std::uint64_t& out, std::string& error)
{
    const std::string& digits = value.text;
    // 20 digits hold every 64 bit number.
    if (value.kind != Kind::text || digits.empty() || digits.size() > 20 ||
        digits.find_first_not_of("0123456789") != std::string::npos)
    {
        error = "an id is a text of digits, as the queries give it";
        return false;
    }
    out = std::strtoull(digits.c_str(), nullptr, 10);
    return true;
}

bool count_in(const Value& value, std::uint64_t& out, std::string& error)
{
    if (value.kind != Kind::number || !(value.number >= 0) || value.number > 9007199254740992.0)
    {
        error = "a count is a number of 0 or more";
        return false;
    }
    out = static_cast<std::uint64_t>(value.number);
    return true;
}

// The feet of an entity.
bool position_in(const WorldService& service, Handle who, Vec3& out, std::string& error)
{
    if (who != kNoHandle && service.ports().position_of && service.ports().position_of(who, out))
        return true;
    error = "the entity is gone or its position is not known";
    return false;
}

bool walker_in(const WorldService& service, const Value& args, Walker& out, std::string& error,
               const char* who = "who", const char* from = "from")
{
    out.who = args.entity_or(who, kNoHandle);
    if (!number_in(args, "speed", out.speed, error) || !number_in(args, "rides", out.rides, error))
        return false;
    if (const Value* const at = args.get(from); at && at->kind == Kind::vector)
    {
        out.position = at->vector;
        return true;
    }
    if (out.who == kNoHandle)
    {
        error = std::string("give ") + who + " or " + from;
        return false;
    }
    return position_in(service, out.who, out.position, error);
}

// Each item is a vector, an entity or a table { who, position, error }.
bool threats_in(const WorldService& service, const Value& args, std::vector<Threat>& out, std::string& error)
{
    const Value* const given = args.get("threats");
    if (!given || given->kind == Kind::none)
        return true;
    for (const Value& item : given->list)
    {
        Threat threat;
        threat.perceived = service.now();
        threat.certainty = 1;
        if (item.kind == Kind::vector)
            threat.position = item.vector;
        else if (item.kind == Kind::entity)
        {
            threat.who = item.entity;
            if (!position_in(service, item.entity, threat.position, error))
                return false;
        }
        else if (item.kind == Kind::table)
        {
            threat.who = item.entity_or("who", kNoHandle);
            threat.certainty = item.number_or("certainty", 1);
            if (!number_in(item, "error", threat.error_radius, error))
                return false;
            const Value* const at = item.get("position");
            if (at && at->kind == Kind::vector)
                threat.position = at->vector;
            else if (!position_in(service, threat.who, threat.position, error))
                return false;
        }
        else
        {
            error = "a threat is a vector, an entity or a table with who, position and error";
            return false;
        }
        out.push_back(threat);
    }
    return true;
}

bool vectors_in(const Value& args, const char* name, std::vector<Vec3>& out, std::string& error)
{
    const Value* const given = args.get(name);
    if (!given || given->kind == Kind::none)
        return true;
    for (const Value& item : given->list)
    {
        if (item.kind != Kind::vector)
        {
            error = std::string(name) + " has to be a list of vectors";
            return false;
        }
        out.push_back(item.vector);
    }
    return true;
}

bool zone_in(const WorldService& service, const Value& table, Zone& out, std::string& error)
{
    out.id = std::string(table.text_or("id", ""));
    if (out.id.empty())
    {
        error = "a danger needs an id";
        return false;
    }
    out.kind = std::string(table.text_or("danger", "script"));
    out.source = table.entity_or("source", kNoHandle);
    out.team = static_cast<int>(table.number_or("team", 0));
    const std::string_view shape = table.text_or("shape", "sphere");
    const auto known = std::find_if(std::begin(kShapes), std::end(kShapes),
                                    [&](const auto& row) { return shape == row.second; });
    if (known == std::end(kShapes))
    {
        error = "shape is sphere, cylinder, capsule or cone";
        return false;
    }
    out.shape = known->first;
    if (!vector_in(table, "position", out.centre, error))
        return false;
    out.end = out.centre;
    if (const Value* const end = table.get("end"); end && end->kind != Kind::none &&
                                                   !vector_in(table, "end", out.end, error))
        return false;
    for (const ZoneNumber& number : kZoneNumbers)
    {
        if (!number_in(table, number.name, out.*number.to, error))
            return false;
        if (out.*number.to < 0)
        {
            error = std::string(number.name) + " has to be 0 or more";
            return false;
        }
    }
    for (const ZoneFlag& one : kZoneFlags)
        out.*one.to = table.flag_or(one.name, false);
    out.starts = table.number_or("starts", service.now());
    out.ends = table.number_or("ends", 0);
    // Handier from script than an end.
    if (const double seconds = table.number_or("seconds", 0); seconds > 0)
        out.ends = out.starts + seconds;
    return true;
}

bool claim_in(const Value& args, const char* name, Claim& out, std::string& error)
{
    const Value* const table = args.get(name);
    const std::string_view kind = table ? table->text_or("claim", "") : std::string_view{};
    const auto known = std::find_if(std::begin(kClaims), std::end(kClaims),
                                    [&](const auto& row) { return kind == row.second; });
    if (!table || known == std::end(kClaims))
    {
        error = std::string(name) + " has to be a claim as world.claim gives it";
        return false;
    }
    out.kind = known->first;
    const Value* const id = table->get("id");
    const Value* const key = table->get("key");
    if (!id || !key || !id_in(*id, out.id, error) || !id_in(*key, out.key, error) ||
        !vector_in(*table, "position", out.centre, error) || !vector_in(*table, "end", out.end, error) ||
        !number_in(*table, "radius", out.radius, error) || !number_in(*table, "hold", out.hold, error))
    {
        if (error.empty())
            error = std::string(name) + " has no id or key";
        return false;
    }
    if (const Value* const way = table->get("way"))
        for (const Value& row : way->list)
        {
            PathStep on;
            on.polygon = static_cast<PolyKey>(row.number_or("polygon", 0));
            on.arrival = static_cast<float>(row.number_or("arrival", 0));
            out.way.push_back(on);
        }
    return true;
}

RouteWish wish_in(const WorldService& service, const Value& args, std::string& error, bool& good)
{
    RouteWish wish;
    good = threats_in(service, args, wish.threats, error) && number_in(args, "caution", wish.caution, error);
    wish.cover_stops = args.flag_or("cover_stops", true);
    wish.ride = args.flag_or("ride", true);
    if (good && wish.caution < 0)
    {
        error = "caution is 0 or more";
        good = false;
    }
    return wish;
}

std::size_t wanted_in(const Value& args, std::size_t fallback)
{
    const double wanted = args.number_or("wanted", static_cast<double>(fallback));
    return wanted > 0 ? static_cast<std::size_t>(wanted) : 0;
}

class Entries
{
  public:
    Entries(Registry& registry, std::vector<std::string>* problems) : registry_(registry), problems_(problems)
    {
    }

    using Get = std::function<bool(std::uint64_t, Value&, std::string&)>;
    using Set = std::function<bool(std::uint64_t, const Value&, std::string&)>;
    using Call = std::function<bool(const Value&, Value&, std::string&)>;

    void property(const char* name, const char* about, Kind kind, Get get, Set set, const char* read_only = "",
                  Scope scope = Scope::global)
    {
        Property one;
        one.name = std::string("world.") + name;
        one.about = about;
        one.scope = scope;
        one.kind = kind;
        one.get = std::move(get);
        one.set = std::move(set);
        one.read_only = read_only;
        add(std::move(one));
    }
    void query(const char* name, const char* about, std::vector<Param> params, Kind result, Call call)
    {
        entry(name, about, false, std::move(params), result, std::move(call));
    }
    void command(const char* name, const char* about, std::vector<Param> params, Kind result, Call call)
    {
        entry(name, about, true, std::move(params), result, std::move(call));
    }
    void event(const char* kind, const char* about, std::vector<Param> fields)
    {
        registry_.describe_event("world", EventDoc{std::string("world.") + kind, about, std::move(fields)});
    }

  private:
    template <class Item> void add(Item item)
    {
        std::string error;
        if (!registry_.add("world", std::move(item), error) && problems_)
            problems_->push_back(error);
    }
    void entry(const char* name, const char* about, bool command, std::vector<Param> params, Kind result, Call call)
    {
        RegistryEntry one;
        one.name = std::string("world.") + name;
        one.about = about;
        one.command = command;
        one.params = std::move(params);
        one.result = result;
        one.call = std::move(call);
        add(std::move(one));
    }

    Registry& registry_;
    std::vector<std::string>* problems_;
};

Param need(const char* name, Kind kind, const char* about)
{
    return Param{name, kind, false, about};
}

Param may(const char* name, Kind kind, const char* about)
{
    return Param{name, kind, true, about};
}

// The parameters most queries share.
std::vector<Param> walker_params(std::vector<Param> more)
{
    std::vector<Param> all = {may("who", Kind::entity, "the person; its position is used when from is left out"),
                              may("from", Kind::vector, "where the person stands"),
                              may("speed", Kind::number, "units per second, left out: running"),
                              may("rides", Kind::number,
                                  "what a second on a zipline costs, 1 as much as on foot; left out: no ziplines")};
    all.insert(all.end(), std::make_move_iterator(more.begin()), std::make_move_iterator(more.end()));
    return all;
}

Param threats_param()
{
    return may("threats", Kind::list, "each a vector, an entity or a table with who, position and error");
}

std::vector<Param> route_params(std::vector<Param> more)
{
    std::vector<Param> all = walker_params(std::move(more));
    all.push_back(threats_param());
    all.push_back(may("caution", Kind::number, "0 straight, 1 normal, 2 avoids open ground at a high price"));
    all.push_back(may("cover_stops", Kind::boolean, "whether the way stops at cover, left out: yes"));
    all.push_back(may("ride", Kind::boolean, "no: no way that needs a zipline, left out: as rides says"));
    all.push_back(may("wanted", Kind::number, "how many ways, left out: 1"));
    return all;
}

struct OpponentNumber
{
    const char* name;
    float OpponentSettings::*to;
};
constexpr OpponentNumber kOpponentNumbers[] = {{"hidden_seconds", &OpponentSettings::hidden_seconds},
                                               {"stay_seconds", &OpponentSettings::stay_seconds},
                                               {"steady_speed", &OpponentSettings::steady_speed},
                                               {"forget_seconds", &OpponentSettings::forget_seconds}};

bool opponent_in(const Value& row, Handle& out, std::string& error)
{
    out = row.entity_or("who", kNoHandle);
    if (out == kNoHandle)
        error = "each item is a table and names its opponent in who";
    return out != kNoHandle;
}

bool cover_use_in(const WorldService& s, const Value& row, CoverUse& out, std::string& error)
{
    const Value* const given = row.get("spot");
    std::uint64_t id = 0;
    if (!given || !id_in(*given, id, error))
    {
        error = "each item needs the id of a spot";
        return false;
    }
    if (!s.cover_spot(id, out.spot))
    {
        error = "this spot is not known, ask world.cover first";
        return false;
    }
    out.held = row.flag_or("held", true);
    out.hidden = row.flag_or("hidden", false);
    out.uncovered = row.flag_or("uncovered", false);
    const std::string_view side = row.text_or("peek", name_of(PeekSide::none));
    bool known = false;
    for (const PeekSide one : {PeekSide::none, PeekSide::left, PeekSide::right})
        if (side == name_of(one))
        {
            out.peek = one;
            known = true;
        }
    if (!known)
    {
        error = "peek is none, left or right";
        return false;
    }
    out.since = row.number_or("since", s.now());
    out.seen = row.number_or("seen", s.now());
    if (out.since <= out.seen && out.seen <= s.now())
        return true;
    error = "since comes before seen, and seen is not in the future";
    return false;
}

void add_opponent_properties(Entries& entries, WorldService& s)
{
    entries.property(
        "opponent_settings",
        "when an opponent counts as using a cover: hidden_seconds, stay_seconds, steady_speed and forget_seconds; "
        "members left out stay. A changed world.json sets them again",
        Kind::table,
        [&s](std::uint64_t, Value& out, std::string&) {
            out = Value::object();
            for (const OpponentNumber& number : kOpponentNumbers)
                out.set(number.name, Value::num(s.settings().opponents.*number.to));
            return true;
        },
        [&s](std::uint64_t, const Value& in, std::string& error) {
            OpponentSettings settings = s.settings().opponents;
            for (const OpponentNumber& number : kOpponentNumbers)
            {
                if (!number_in(in, number.name, settings.*number.to, error))
                    return false;
                if (settings.*number.to < 0)
                {
                    error = std::string(number.name) + " is 0 or more";
                    return false;
                }
            }
            s.set_opponent_settings(settings);
            return true;
        });
    entries.property(
        "looks",
        "how much of each opponent this person can see, as handed to the senses: a list of who and exposed, 0 to 1; "
        "what is set holds until the opponent is seen again",
        Kind::list,
        [&s](std::uint64_t who, Value& out, std::string&) {
            out = Value::array();
            for (const auto& [pair, look] : s.looks())
                if (pair.first == static_cast<Handle>(who))
                    out.add(Value::object()
                                .set("who", Value::ent(pair.second))
                                .set("exposed", Value::num(look.exposed))
                                .set("seen", Value::num(look.seen)));
            return true;
        },
        [&s](std::uint64_t who, const Value& in, std::string& error) {
            std::vector<std::pair<Handle, double>> looks;
            for (const Value& row : in.list)
            {
                Handle opponent = kNoHandle;
                if (!opponent_in(row, opponent, error))
                    return false;
                const double exposed = row.number_or("exposed", -1);
                if (!(exposed >= 0 && exposed <= 1))
                {
                    error = "exposed is a number from 0 to 1";
                    return false;
                }
                looks.emplace_back(opponent, exposed);
            }
            s.set_looks(static_cast<Handle>(who), looks);
            return true;
        },
        "", Scope::soldier);
    entries.property(
        "opponents",
        "the cover each opponent uses as this person sees it: a list of who, spot, held, hidden, uncovered, peek, "
        "since and seen; set a list to replace it, only who and spot are needed",
        Kind::list,
        [&s](std::uint64_t who, Value& out, std::string&) {
            out = Value::array();
            for (const auto& [pair, use] : s.opponents().uses())
                if (pair.first == static_cast<Handle>(who))
                    out.add(Value::object()
                                .set("who", Value::ent(pair.second))
                                .set("spot", id_of(use.spot.id))
                                .set("cover", Value::str(name_of(use.spot.kind)))
                                .set("position", Value::vec(use.spot.position))
                                .set("held", Value::flag(use.held))
                                .set("hidden", Value::flag(use.hidden))
                                .set("uncovered", Value::flag(use.uncovered))
                                .set("peek", Value::str(name_of(use.peek)))
                                .set("since", Value::num(use.since))
                                .set("seen", Value::num(use.seen)));
            return true;
        },
        [&s](std::uint64_t who, const Value& in, std::string& error) {
            std::vector<std::pair<Handle, CoverUse>> uses;
            for (const Value& row : in.list)
            {
                Handle opponent = kNoHandle;
                CoverUse use;
                if (!opponent_in(row, opponent, error) || !cover_use_in(s, row, use, error))
                    return false;
                uses.emplace_back(opponent, use);
            }
            s.set_opponents(static_cast<Handle>(who), uses);
            return true;
        },
        "", Scope::soldier);
}

// A number of a part of world.json that can be changed while the game runs: nothing worked out before depends on it.
template <class Part> struct PartNumber
{
    const char* name;
    float Part::*to;
    bool above = false; // 0 itself is refused, something divides by it or steps by it
};
constexpr PartNumber<FeedSettings> kFeedNumbers[] = {{"seconds", &FeedSettings::seconds},
                                                     {"threat_reach", &FeedSettings::threat_reach, true},
                                                     {"sight_some", &FeedSettings::sight_some},
                                                     {"sight_unknown", &FeedSettings::sight_unknown},
                                                     {"strength_reach", &FeedSettings::strength_reach, true},
                                                     {"loss_reach", &FeedSettings::loss_reach, true},
                                                     {"loss_amount", &FeedSettings::loss_amount},
                                                     {"fire_reach", &FeedSettings::fire_reach, true},
                                                     {"fire_amount", &FeedSettings::fire_amount},
                                                     {"traffic_amount", &FeedSettings::traffic_amount}};
constexpr PartNumber<ClaimSettings> kClaimNumbers[] = {{"way_seconds", &ClaimSettings::way_seconds},
                                                       {"lane_seconds", &ClaimSettings::lane_seconds},
                                                       {"threshold_seconds", &ClaimSettings::threshold_seconds},
                                                       {"hold", &ClaimSettings::hold},
                                                       {"lane_hold", &ClaimSettings::lane_hold},
                                                       {"lane_half_width", &ClaimSettings::lane_half_width}};
constexpr PartNumber<DoorSettings> kDoorNumbers[] = {{"seconds", &DoorSettings::seconds},
                                                     {"open_seconds", &DoorSettings::open_seconds},
                                                     {"sound_length", &DoorSettings::sound_length}};
constexpr PartNumber<ShieldSettings> kShieldNumbers[] = {{"seconds", &ShieldSettings::seconds},
                                                         {"reach", &ShieldSettings::reach},
                                                         {"moved", &ShieldSettings::moved},
                                                         {"step", &ShieldSettings::step, true}};
constexpr PartNumber<LayerUse> kLayerNumbers[] = {{"full", &LayerUse::full, true},
                                                  {"spot", &LayerUse::spot},
                                                  {"route", &LayerUse::route},
                                                  {"retreat", &LayerUse::retreat}};
constexpr std::pair<LayerSide, const char*> kLayerSides[] = {{LayerSide::group, "group"},
                                                             {LayerSide::team, "team"},
                                                             {LayerSide::others, "others"}};

template <class Part, std::size_t Count>
void part_out(const Part& part, const PartNumber<Part> (&numbers)[Count], Value& out)
{
    for (const PartNumber<Part>& number : numbers)
        out.set(number.name, Value::num(part.*number.to));
}

// Members left out stay as they are.
template <class Part, std::size_t Count>
bool part_in(const Value& in, const PartNumber<Part> (&numbers)[Count], Part& part, std::string& error)
{
    for (const PartNumber<Part>& number : numbers)
    {
        if (!number_in(in, number.name, part.*number.to, error))
            return false;
        if (part.*number.to < 0 || (number.above && part.*number.to == 0))
        {
            error = std::string(number.name) + (number.above ? " is above 0" : " is 0 or more");
            return false;
        }
    }
    return true;
}

template <class Part, std::size_t Count>
void add_part(Entries& entries, WorldService& s, const char* name, const char* about, Part WorldSettings::*part,
              const PartNumber<Part> (&numbers)[Count])
{
    entries.property(
        name, about, Kind::table,
        [&s, part, &numbers](std::uint64_t, Value& out, std::string&) {
            out = Value::object();
            part_out(s.settings().*part, numbers, out);
            return true;
        },
        [&s, part, &numbers](std::uint64_t, const Value& in, std::string& error) {
            WorldSettings settings = s.settings();
            if (!part_in(in, numbers, settings.*part, error))
                return false;
            s.tune(settings);
            return true;
        });
}

bool danger_row_in(const WorldService& s, const Value& row, DangerRow& out, std::string& error)
{
    out.kind = std::string(row.text_or("danger", ""));
    out.projectile = std::string(row.text_or("projectile", ""));
    out.grenade = std::string(row.text_or("grenade", ""));
    out.lasting = row.flag_or("lasting", false);
    out.blocks_sight = row.flag_or("blocks_sight", false);
    if (const Value* const weapons = row.get("weapons"))
        for (const Value& weapon : weapons->list)
            out.weapons.push_back(weapon.text);
    if (!number_in(row, "damage", out.damage, error))
        return false;
    if (out.kind.empty() || out.damage < 0)
        error = "each row names its danger and has a damage of 0 or more";
    else if (!out.projectile.empty() && !s.projectile(out.projectile))
        error = "world.json has no projectile " + out.projectile;
    return error.empty();
}

void add_settings_properties(Entries& entries, WorldService& s)
{
    add_part(entries, s, "feeds", "what the plugin lays on the ground by itself, as in world.json",
             &WorldSettings::feeds, kFeedNumbers);
    add_part(entries, s, "claim_costs", "what a way across a teammate's way, line of fire or doorway costs",
             &WorldSettings::claims, kClaimNumbers);
    add_part(entries, s, "doors", "how doorways are looked at and what a closed one costs", &WorldSettings::doors,
             kDoorNumbers);
    add_part(entries, s, "shields", "how a shield somebody carries is noticed", &WorldSettings::shields,
             kShieldNumbers);
    entries.property(
        "work_shares", "the part of a query's time each of its steps may use, 0 to 1", Kind::table,
        [&s](std::uint64_t, Value& out, std::string&) {
            out = Value::object();
            for (const ShareName& share : share_names())
                out.set(share.name, Value::num(s.settings().shares.*share.to));
            return true;
        },
        [&s](std::uint64_t, const Value& in, std::string& error) {
            WorldSettings settings = s.settings();
            for (const ShareName& share : share_names())
            {
                float& value = settings.shares.*share.to;
                if (!number_in(in, share.name, value, error))
                    return false;
                if (value < 0 || value > 1)
                {
                    error = std::string(share.name) + " is 0 to 1";
                    return false;
                }
            }
            s.tune(settings);
            return true;
        });
    const auto weight = [&](const char* name, const char* about, float WorldSettings::*to, float least) {
        entries.property(
            name, about, Kind::number,
            [&s, to](std::uint64_t, Value& out, std::string&) {
                out = Value::num(s.settings().*to);
                return true;
            },
            [&s, to, least](std::uint64_t, const Value& in, std::string& error) {
                if (!std::isfinite(in.number) || in.number < least)
                {
                    error = "it is " + std::to_string(static_cast<int>(least)) + " or more";
                    return false;
                }
                WorldSettings settings = s.settings();
                settings.*to = static_cast<float>(in.number);
                s.tune(settings);
                return true;
            });
    };
    weight("ground_weight", "of what lies on a cover spot's ground, against the other weights of cover",
           &WorldSettings::ground_weight, 0);
    weight("openness_weight", "of how open the ground around a spot is, against the layers",
           &WorldSettings::openness_weight, 0);
    weight("retry_growth", "times more time for a query that ran out of it, each time it is asked again",
           &WorldSettings::retry_growth, 1);
    entries.property(
        "layer_uses",
        "what each layer counts for in cover, ways and flight: a table layer to a table with whose (group, team or "
        "others), wanted, full, spot, route and retreat; what is left out stays",
        Kind::table,
        [&s](std::uint64_t, Value& out, std::string&) {
            out = Value::object();
            for (const auto& [layer, use] : s.settings().layer_uses)
            {
                Value row = Value::object();
                for (const auto& [side, name] : kLayerSides)
                    if (side == use.whose)
                        row.set("whose", Value::str(name));
                row.set("wanted", Value::flag(use.wanted));
                part_out(use, kLayerNumbers, row);
                out.set(layer, std::move(row));
            }
            return true;
        },
        [&s](std::uint64_t, const Value& in, std::string& error) {
            WorldSettings settings = s.settings();
            for (const auto& [layer, row] : in.table)
            {
                const auto found = settings.layer_uses.find(layer);
                if (found == settings.layer_uses.end())
                {
                    error = "world.json has no layer " + layer;
                    return false;
                }
                LayerUse& use = found->second;
                if (!part_in(row, kLayerNumbers, use, error))
                    return false;
                use.wanted = row.flag_or("wanted", use.wanted);
                if (!row.get("whose"))
                    continue;
                const std::string_view whose = row.text_or("whose", "");
                const auto side = std::find_if(std::begin(kLayerSides), std::end(kLayerSides),
                                               [&](const auto& one) { return whose == one.second; });
                if (side == std::end(kLayerSides))
                {
                    error = "whose is group, team or others";
                    return false;
                }
                use.whose = side->first;
            }
            s.tune(settings);
            return true;
        });
    entries.property(
        "danger_kinds",
        "what the weapons on the game's danger list are: a list of tables with danger, weapons, projectile, grenade, "
        "damage, lasting and blocks_sight; the first row that lists a weapon counts, the one without weapons is for "
        "all others",
        Kind::list,
        [&s](std::uint64_t, Value& out, std::string&) {
            out = list_of(s.settings().dangers, [](const DangerRow& row) {
                return Value::object()
                    .set("danger", Value::str(row.kind))
                    .set("weapons", list_of(row.weapons, [](const std::string& weapon) { return Value::str(weapon); }))
                    .set("projectile", Value::str(row.projectile))
                    .set("grenade", Value::str(row.grenade))
                    .set("damage", Value::num(row.damage))
                    .set("lasting", Value::flag(row.lasting))
                    .set("blocks_sight", Value::flag(row.blocks_sight));
            });
            return true;
        },
        [&s](std::uint64_t, const Value& in, std::string& error) {
            WorldSettings settings = s.settings();
            settings.dangers.clear();
            for (const Value& row : in.list)
            {
                DangerRow one;
                if (!danger_row_in(s, row, one, error))
                    return false;
                settings.dangers.push_back(std::move(one));
            }
            if (std::none_of(settings.dangers.begin(), settings.dangers.end(),
                             [](const DangerRow& row) { return row.weapons.empty(); }))
            {
                error = "1 row has no weapons, it is for all others";
                return false;
            }
            s.tune(settings);
            return true;
        });
    entries.property(
        "survey",
        "the level is worked out in spare time and kept in a file: enabled, write_seconds and folder; what is left "
        "out stays",
        Kind::table,
        [&s](std::uint64_t, Value& out, std::string&) {
            const SurveySettings& survey = s.settings().survey;
            out = Value::object()
                      .set("enabled", Value::flag(survey.enabled))
                      .set("write_seconds", Value::num(survey.write_seconds))
                      .set("folder", Value::str(survey.folder));
            return true;
        },
        [&s](std::uint64_t, const Value& in, std::string& error) {
            WorldSettings settings = s.settings();
            SurveySettings& survey = settings.survey;
            survey.enabled = in.flag_or("enabled", survey.enabled);
            survey.folder = std::string(in.text_or("folder", survey.folder));
            if (!number_in(in, "write_seconds", survey.write_seconds, error))
                return false;
            if (survey.write_seconds < 0 || survey.folder.empty())
            {
                error = "write_seconds is 0 or more and folder is one below the game's folder";
                return false;
            }
            s.tune(settings);
            return true;
        });
    entries.property(
        "surveyed", "whether the whole level is worked out; set it to false to work it out again", Kind::boolean,
        [&s](std::uint64_t, Value& out, std::string&) {
            out = Value::flag(s.surveyed());
            return true;
        },
        [&s](std::uint64_t, const Value& in, std::string& error) {
            if (in.boolean)
            {
                error = "only the work itself makes it true";
                return false;
            }
            s.survey_again();
            return true;
        });
    entries.property(
        "closed_passages", "doorways something stands in: a list of tables with threshold and by", Kind::list,
        [&s](std::uint64_t, Value& out, std::string&) {
            out = list_of(s.closed_passages(), [](const auto& row) {
                return Value::object()
                    .set("threshold", value_of(row.second.threshold))
                    .set("by", entity_or_none(row.second.by));
            });
            return true;
        },
        {}, "It is what rays find in the doorway. Open the door or move the thing instead.");
    entries.property(
        "noted_claims", "what this person holds against his teammates' ways: a list of tables with claim and until",
        Kind::list,
        [&s](std::uint64_t who, Value& out, std::string&) {
            out = list_of(s.noted_claims(static_cast<Handle>(who)), [](const NotedClaim& one) {
                return Value::object().set("claim", value_of(one.claim)).set("until", Value::num(one.until));
            });
            return true;
        },
        [&s](std::uint64_t who, const Value& in, std::string& error) {
            std::vector<NotedClaim> rows;
            for (const Value& row : in.list)
            {
                NotedClaim one;
                if (!claim_in(row, "claim", one.claim, error))
                    return false;
                one.until = row.number_or("until", 0);
                rows.push_back(std::move(one));
            }
            s.drop_claims(static_cast<Handle>(who));
            for (const NotedClaim& one : rows)
                s.note_claim(static_cast<Handle>(who), one.claim, one.until);
            return true;
        },
        "", Scope::soldier);
}

void add_properties(Entries& entries, WorldService& s)
{
    add_opponent_properties(entries, s);
    add_settings_properties(entries, s);
    entries.property(
        "ready", "whether a navigation mesh is loaded and queries are answered", Kind::boolean,
        [&s](std::uint64_t, Value& out, std::string&) {
            out = Value::flag(s.ready());
            return true;
        },
        {}, "The engine loads the navigation mesh with the level and has no call to load or drop it alone.");
    entries.property(
        "mesh_revision", "goes up when the navigation mesh changes", Kind::number,
        [&s](std::uint64_t, Value& out, std::string&) {
            out = Value::num(static_cast<double>(s.nav().revision()));
            return true;
        },
        {}, "It counts changes the engine made to the mesh. Set world.revision to make everybody ask again.");
    entries.property(
        "revision", "goes up when ground, dangers or objects change; set it higher to make everybody ask again",
        Kind::number,
        [&s](std::uint64_t, Value& out, std::string&) {
            out = Value::num(static_cast<double>(s.revision()));
            return true;
        },
        [&s](std::uint64_t, const Value& in, std::string& error) {
            std::uint64_t to = 0;
            if (!count_in(in, to, error))
                return false;
            if (s.raise_revision(to))
                return true;
            error = "the revision only goes up";
            return false;
        });
    entries.property(
        "areas", "ground that is worked out ahead: a list of tables with position, radius, state, done and total",
        Kind::list,
        [&s](std::uint64_t, Value& out, std::string&) {
            out = list_of(s.areas(), [](const Area& area) {
                return Value::object()
                    .set("area", Value::num(static_cast<double>(area.id)))
                    .set("position", Value::vec(area.centre))
                    .set("radius", Value::num(area.radius))
                    .set("state", Value::str(name_of(area.state)))
                    .set("done", count_of(area.total - area.pending.size()))
                    .set("total", count_of(area.total));
            });
            return true;
        },
        [&s](std::uint64_t, const Value& in, std::string& error) {
            std::vector<std::pair<Vec3, float>> areas;
            for (const Value& row : in.list)
            {
                Vec3 at;
                float radius = 0;
                if (!vector_in(row, "position", at, error) || !number_in(row, "radius", radius, error))
                    return false;
                areas.emplace_back(at, radius);
            }
            if (!areas.empty() && !s.ready())
            {
                error = "no navigation mesh is loaded";
                return false;
            }
            s.clear_areas();
            for (const auto& [at, radius] : areas)
                s.prepare(at, radius);
            return true;
        });
    entries.property(
        "dangers", "every danger as a table, see world.set_danger; setting it replaces all of them", Kind::list,
        [&s](std::uint64_t, Value& out, std::string&) {
            out = list_of(s.dangers(), [](const Zone& zone) { return value_of(zone); });
            return true;
        },
        [&s](std::uint64_t, const Value& in, std::string& error) {
            std::vector<Zone> zones;
            for (const Value& row : in.list)
            {
                Zone zone;
                if (!zone_in(s, row, zone, error))
                    return false;
                zones.push_back(std::move(zone));
            }
            s.clear_dangers();
            for (const Zone& zone : zones)
                s.set_danger(zone);
            return true;
        });
    entries.property(
        "compromised", "cover spots nobody should take now: a list of tables with spot and seconds left", Kind::list,
        [&s](std::uint64_t, Value& out, std::string&) {
            out = list_of(s.compromised(), [&s](const auto& row) {
                return Value::object()
                    .set("spot", id_of(row.first))
                    .set("seconds", Value::num(row.second - s.now()));
            });
            return true;
        },
        [&s](std::uint64_t, const Value& in, std::string& error) {
            std::vector<std::pair<std::uint64_t, float>> rows;
            for (const Value& row : in.list)
            {
                const Value* const spot = row.get("spot");
                std::uint64_t id = 0;
                float seconds = 0;
                if (!spot || !id_in(*spot, id, error) || !number_in(row, "seconds", seconds, error) || seconds <= 0)
                {
                    if (error.empty())
                        error = "each row needs a spot and seconds above 0";
                    return false;
                }
                rows.emplace_back(id, seconds);
            }
            s.clear_compromised();
            for (const auto& [id, seconds] : rows)
                s.mark_compromised(id, seconds);
            return true;
        });
    entries.property(
        "objects", "moving things that serve as cover: a list of tables with entity, position and radius", Kind::list,
        [&s](std::uint64_t, Value& out, std::string&) {
            out = list_of(s.objects(), [](const auto& row) {
                return Value::object()
                    .set("entity", Value::ent(row.first))
                    .set("position", Value::vec(row.second.centre))
                    .set("radius", Value::num(row.second.radius));
            });
            return true;
        },
        [&s](std::uint64_t, const Value& in, std::string& error) {
            std::vector<std::pair<Handle, CoverObject>> rows;
            for (const Value& row : in.list)
            {
                CoverObject object;
                const Handle entity = row.entity_or("entity", kNoHandle);
                if (entity == kNoHandle || !number_in(row, "radius", object.radius, error) || object.radius <= 0)
                {
                    if (error.empty())
                        error = "each row needs an entity and a radius above 0";
                    return false;
                }
                const Value* const at = row.get("position");
                if (at && at->kind == Kind::vector)
                    object.centre = at->vector;
                else if (!position_in(s, entity, object.centre, error))
                    return false;
                rows.emplace_back(entity, object);
            }
            s.clear_objects();
            for (const auto& [entity, object] : rows)
                s.add_object(entity, object.centre, object.radius);
            return true;
        });
    entries.property(
        "influence",
        "every layer of world.json with what lies on it: a table layer to a list of tables with position, side and "
        "amount; setting it replaces the layers it names",
        Kind::table,
        [&s](std::uint64_t, Value& out, std::string&) {
            out = Value::object();
            for (const std::string& layer : s.layers().layers())
            {
                Value cells = Value::array();
                for (const InfluenceMap::Cell& cell : s.layers().held(layer))
                    if (const NavPolygon* const polygon = s.nav().polygon(cell.polygon))
                        cells.add(Value::object()
                                      .set("position", Value::vec(polygon->centre))
                                      .set("side", Value::num(cell.side))
                                      .set("amount", Value::num(cell.amount)));
                out.set(layer, std::move(cells));
            }
            return true;
        },
        [&s](std::uint64_t, const Value& in, std::string& error) {
            struct Row
            {
                std::string layer;
                int side;
                PolyKey polygon;
                float amount;
            };
            const std::vector<std::string> known = s.layers().layers();
            std::vector<Row> rows;
            for (const auto& [layer, cells] : in.table)
            {
                if (std::find(known.begin(), known.end(), layer) == known.end())
                {
                    error = "world.json has no layer " + layer;
                    return false;
                }
                for (const Value& cell : cells.list)
                {
                    Vec3 at;
                    float amount = 0;
                    Place place;
                    if (!vector_in(cell, "position", at, error) || !number_in(cell, "amount", amount, error))
                        return false;
                    if (!s.ground(at, place))
                    {
                        error = "a position is not on walkable ground";
                        return false;
                    }
                    rows.push_back({layer, static_cast<int>(cell.number_or("side", 0)), place.polygon, amount});
                }
            }
            for (const auto& [layer, cells] : in.table)
                s.layers().clear(layer);
            for (const Row& row : rows)
                s.layers().set(row.layer, row.side, row.polygon, row.amount);
            return true;
        });
    entries.property(
        "sidecar", "the spatial file in use, empty when everything is worked out in the game; set it to load another",
        Kind::text,
        [&s](std::uint64_t, Value& out, std::string&) {
            out = Value::str(s.sidecar_name());
            return true;
        },
        [&s](std::uint64_t, const Value& in, std::string& error) { return s.load_sidecar(in.text, error); });
    entries.property(
        "body", "the person the geometry is for: radius, height, step, eye and muzzle heights; members left out stay",
        Kind::table,
        [&s](std::uint64_t, Value& out, std::string&) {
            out = Value::object();
            for (const BodyNumber& number : kBodyNumbers)
                out.set(number.name, Value::num(s.body().*number.to));
            return true;
        },
        [&s](std::uint64_t, const Value& in, std::string& error) {
            Body body = s.body();
            for (const BodyNumber& number : kBodyNumbers)
                if (!number_in(in, number.name, body.*number.to, error))
                    return false;
            return s.set_body(body, error);
        });

    const auto counter = [&](const char* name, const char* about, auto get, auto set) {
        entries.property(
            name, about, Kind::number,
            [get](std::uint64_t, Value& out, std::string&) {
                out = Value::num(static_cast<double>(get()));
                return true;
            },
            [set](std::uint64_t, const Value& in, std::string& error) {
                std::uint64_t count = 0;
                return count_in(in, count, error) && set(count, error);
            });
    };
    counter(
        "spots", "how many cover spots are known; set it to 0 to forget them", [&s] { return s.known_spots(); },
        [&s](std::uint64_t count, std::string& error) {
            if (count != 0)
            {
                error = "spots come from the ground, only 0 can be set";
                return false;
            }
            s.forget_spots();
            return true;
        });
    counter(
        "sight_pairs", "how many pairs of polygons were looked at; set it to 0 to forget them",
        [&s] { return s.known_sights(); },
        [&s](std::uint64_t count, std::string& error) {
            if (count != 0)
            {
                error = "pairs come from rays, only 0 can be set";
                return false;
            }
            s.forget_sights();
            return true;
        });
    counter(
        "rays", "rays cast for exposure and lines; set it to count from another number", [&s] { return s.rays(); },
        [&s](std::uint64_t count, std::string&) {
            s.set_rays(count);
            return true;
        });
    counter(
        "queries", "questions answered; set it to count from another number", [&s] { return s.queries(); },
        [&s](std::uint64_t count, std::string&) {
            s.set_queries(count);
            return true;
        });
    counter(
        "claims", "the number of the last claim shape given out; it only goes up", [&s] { return s.claims(); },
        [&s](std::uint64_t count, std::string& error) {
            if (s.set_claims(count))
                return true;
            error = "a lower number would give 2 claims the same id";
            return false;
        });

    entries.property(
        "held_cover", "the spot the engine's cover task is made to use, as a table; set a spot id, or null to let go",
        Kind::none,
        [&s](std::uint64_t who, Value& out, std::string&) {
            CoverSpot spot;
            out = s.held_cover(static_cast<Handle>(who), spot) ? value_of(spot) : Value{};
            return true;
        },
        [&s](std::uint64_t who, const Value& in, std::string& error) {
            if (in.kind == Kind::none)
            {
                s.release_cover(static_cast<Handle>(who));
                return true;
            }
            // The table a query gave is as good as its id.
            const Value* const given = in.kind == Kind::table ? in.get("spot") : &in;
            std::uint64_t id = 0;
            CoverSpot spot;
            if (!given || !id_in(*given, id, error))
            {
                if (error.empty())
                    error = "the table has no spot";
                return false;
            }
            if (!s.cover_spot(id, spot))
            {
                error = "this spot is not known, ask world.cover first";
                return false;
            }
            if (s.hold_cover(static_cast<Handle>(who), spot))
                return true;
            error = s.refusal();
            return false;
        },
        "", Scope::soldier);
    entries.property(
        "cover_state",
        "whether the spot last tested for this person protects: good, turned, exposed or gone; set exposed to give up "
        "the held spot for escape.horizon seconds, good to trust it again",
        Kind::text,
        [&s](std::uint64_t who, Value& out, std::string&) {
            out = Value::str(name_of(s.cover_state(static_cast<Handle>(who))));
            return true;
        },
        [&s](std::uint64_t who, const Value& in, std::string& error) {
            CoverSpot spot;
            if (!s.held_cover(static_cast<Handle>(who), spot))
            {
                error = "this person holds no spot";
                return false;
            }
            if (in.text != "good" && in.text != "exposed")
            {
                error = "only good and exposed can be set, the others follow from where the threats are";
                return false;
            }
            Handle by = kNoHandle;
            s.mark_compromised(spot.id, in.text == "exposed" ? s.settings().escape_horizon : 0.0f);
            s.test_cover(static_cast<Handle>(who), spot, {}, by);
            return true;
        },
        "", Scope::soldier);
    entries.property(
        "corridor",
        "the way the engine's path search is made to follow, as a leg; set a goal vector to go there by the safest "
        "way, or null to let go",
        Kind::none,
        [&s](std::uint64_t who, Value& out, std::string&) {
            Leg leg;
            out = s.followed(static_cast<Handle>(who), leg) ? value_of(leg) : Value{};
            return true;
        },
        [&s](std::uint64_t who, const Value& in, std::string& error) {
            const Handle npc = static_cast<Handle>(who);
            if (in.kind == Kind::none)
            {
                s.unfollow(npc);
                return true;
            }
            Walker walker;
            walker.who = npc;
            if (in.kind != Kind::vector)
            {
                error = "a corridor is set by its goal, a vector";
                return false;
            }
            if (!position_in(s, npc, walker.position, error))
                return false;
            RouteWish wish;
            wish.cover_stops = false;
            const Route route = s.route(walker, in.vector, wish);
            if (!route.found || route.legs.empty())
            {
                error = "there is no way to that place";
                return false;
            }
            if (s.follow_corridor(npc, route.legs.front()))
                return true;
            error = s.refusal();
            return false;
        },
        "", Scope::soldier);
}

void add_queries(Entries& entries, WorldService& s)
{
    entries.query("ground", "the walkable point next to a position, null when there is none",
                  {need("position", Kind::vector, "")}, Kind::none, [&s](const Value& args, Value& out, std::string&) {
                      Place place;
                      out = s.ground(args.get("position")->vector, place) ? Value::vec(place.position) : Value{};
                      return true;
                  });
    entries.query("walk_clear", "whether a straight walk between 2 points is free",
                  {need("from", Kind::vector, ""), need("to", Kind::vector, "")}, Kind::boolean,
                  [&s](const Value& args, Value& out, std::string&) {
                      out = Value::flag(s.walk_clear(args.get("from")->vector, args.get("to")->vector));
                      return true;
                  });
    entries.query("travel_seconds", "seconds of the quickest way, below 0 when there is none",
                  walker_params({need("to", Kind::vector, "")}), Kind::number,
                  [&s](const Value& args, Value& out, std::string& error) {
                      Walker walker;
                      if (!walker_in(s, args, walker, error))
                          return false;
                      out = Value::num(s.travel_seconds(walker, args.get("to")->vector));
                      return true;
                  });
    entries.query(
        "cover", "cover spots near a point, best first",
        walker_params({may("position", Kind::vector, "where to look, left out: around the person"),
                       may("radius", Kind::number, "left out: work.prepare_radius of world.json"),
                       may("max_seconds", Kind::number, "the longest way there"), threats_param(),
                       may("goal", Kind::vector, "spots nearer to it are worth more"),
                       may("taken", Kind::list, "places of others"), may("spacing", Kind::number, "room to them"),
                       may("distance_low", Kind::number, "to the nearest threat"),
                       may("distance_high", Kind::number, "to the nearest threat"),
                       may("must_fire", Kind::boolean, "only spots with a line to a threat"),
                       may("aggression", Kind::number, "0 hides, 1 wants the line of fire"),
                       may("current", Kind::text, "id of the spot already held"),
                       may("wanted", Kind::number, "how many, left out: 1, 0: all")}),
        Kind::table, [&s](const Value& args, Value& out, std::string& error) {
            Walker walker;
            CoverQuery query;
            float aggression = static_cast<float>(query.aggression);
            if (!walker_in(s, args, walker, error) || !threats_in(s, args, query.threats, error) ||
                !vectors_in(args, "taken", query.taken, error) || !number_in(args, "radius", query.radius, error) ||
                !number_in(args, "max_seconds", query.max_seconds, error) ||
                !number_in(args, "spacing", query.spacing, error) ||
                !number_in(args, "distance_low", query.distance_low, error) ||
                !number_in(args, "distance_high", query.distance_high, error) ||
                !number_in(args, "aggression", aggression, error))
                return false;
            query.aggression = std::clamp(aggression, 0.0f, 1.0f);
            const Value* const at = args.get("position");
            query.centre = at && at->kind == Kind::vector ? at->vector : walker.position;
            if (const Value* const goal = args.get("goal"); goal && goal->kind == Kind::vector)
            {
                query.has_goal = true;
                query.goal = goal->vector;
            }
            query.must_fire = args.flag_or("must_fire", false);
            if (const Value* const current = args.get("current");
                current && current->kind == Kind::text && !id_in(*current, query.current, error))
                return false;
            out = value_of(s.cover(walker, query, wanted_in(args, 1)));
            return true;
        });
    entries.query("cover_spot", "1 known cover spot by its id, null when it is not known",
                  {need("spot", Kind::text, "")}, Kind::none, [&s](const Value& args, Value& out, std::string& error) {
                      std::uint64_t id = 0;
                      CoverSpot spot;
                      if (!id_in(*args.get("spot"), id, error))
                          return false;
                      out = s.cover_spot(id, spot) ? value_of(spot) : Value{};
                      return true;
                  });
    entries.query("test_cover", "whether a spot protects a person against threats: good, turned, exposed or gone",
                  {need("who", Kind::entity, ""), need("spot", Kind::text, ""), threats_param()}, Kind::table,
                  [&s](const Value& args, Value& out, std::string& error) {
                      std::uint64_t id = 0;
                      CoverSpot spot;
                      std::vector<Threat> threats;
                      if (!id_in(*args.get("spot"), id, error) || !threats_in(s, args, threats, error))
                          return false;
                      if (!s.cover_spot(id, spot))
                      {
                          error = "this spot is not known";
                          return false;
                      }
                      Handle by = kNoHandle;
                      const CoverState state = s.test_cover(args.get("who")->entity, spot, threats, by);
                      out = Value::object().set("state", Value::str(name_of(state))).set("by", entity_or_none(by));
                      return true;
                  });
    entries.query("exposure", "shares from 0 to 1 of a person the threats can see and hit",
                  {need("position", Kind::vector, "feet"), threats_param(), may("crouched", Kind::boolean, "")},
                  Kind::table, [&s](const Value& args, Value& out, std::string& error) {
                      std::vector<Threat> threats;
                      if (!threats_in(s, args, threats, error))
                          return false;
                      out = value_of(s.exposure(args.get("position")->vector,
                                                args.flag_or("crouched", false) ? Stance::crouched : Stance::standing,
                                                threats));
                      return true;
                  });
    entries.query("sees", "whether an eye sees a point, smoke counts",
                  {need("eye", Kind::vector, ""), need("target", Kind::vector, "")}, Kind::boolean,
                  [&s](const Value& args, Value& out, std::string&) {
                      out = Value::flag(s.sees(args.get("eye")->vector, args.get("target")->vector));
                      return true;
                  });
    entries.query("can_hit", "whether a bullet gets from a muzzle to a point",
                  {need("muzzle", Kind::vector, ""), need("target", Kind::vector, "")}, Kind::boolean,
                  [&s](const Value& args, Value& out, std::string&) {
                      out = Value::flag(s.can_hit(args.get("muzzle")->vector, args.get("target")->vector));
                      return true;
                  });
    entries.query("visibility", "how well 2 pieces of ground see each other: unknown, none, some or full",
                  {need("a", Kind::vector, ""), need("b", Kind::vector, "")}, Kind::text,
                  [&s](const Value& args, Value& out, std::string&) {
                      out = Value::str(sight_name(s.visibility(args.get("a")->vector, args.get("b")->vector)));
                      return true;
                  });
    entries.query("reveals", "where along a way each point first comes into view",
                  {need("way", Kind::list, "vectors"), need("points", Kind::list, "vectors")}, Kind::list,
                  [&s](const Value& args, Value& out, std::string& error) {
                      std::vector<Vec3> way, points;
                      if (!vectors_in(args, "way", way, error) || !vectors_in(args, "points", points, error))
                          return false;
                      out = list_of(s.reveals(way, points), [](const Reveal& one) {
                          return Value::object()
                              .set("distance", Value::num(one.distance))
                              .set("position", Value::vec(one.where))
                              .set("point", Value::vec(one.what));
                      });
                      return true;
                  });
    entries.query("route", "ways from cover to cover as a list of routes with their legs, best first",
                  route_params({need("to", Kind::vector, "")}), Kind::list,
                  [&s](const Value& args, Value& out, std::string& error) {
                      Walker walker;
                      bool good = false;
                      if (!walker_in(s, args, walker, error))
                          return false;
                      const RouteWish wish = wish_in(s, args, error, good);
                      if (!good)
                          return false;
                      out = list_of(s.routes(walker, args.get("to")->vector, wish, wanted_in(args, 1)),
                                    [](const Route& route) { return value_of(route); });
                      return true;
                  });
    entries.query("flank", "ways to an arc around a target from where it can be hit",
                  route_params({need("target", Kind::vector, ""), need("yaw", Kind::number, "seen from the target"),
                                need("half", Kind::number, "degrees to each side"),
                                need("distance_low", Kind::number, ""), need("distance_high", Kind::number, "")}),
                  Kind::list, [&s](const Value& args, Value& out, std::string& error) {
                      Walker walker;
                      bool good = false;
                      if (!walker_in(s, args, walker, error))
                          return false;
                      const RouteWish wish = wish_in(s, args, error, good);
                      float yaw = 0, half = 0, low = 0, high = 0;
                      if (!good || !number_in(args, "yaw", yaw, error) || !number_in(args, "half", half, error) ||
                          !number_in(args, "distance_low", low, error) ||
                          !number_in(args, "distance_high", high, error))
                          return false;
                      out = list_of(s.flank(walker, args.get("target")->vector, yaw, half, low, high, wish,
                                            wanted_in(args, 1)),
                                    [](const Route& route) { return value_of(route); });
                      return true;
                  });
    entries.query("limit_of_advance", "how far a person gets on the best way before a threat can hit them",
                  route_params({need("to", Kind::vector, "")}), Kind::table,
                  [&s](const Value& args, Value& out, std::string& error) {
                      Walker walker;
                      bool good = false;
                      if (!walker_in(s, args, walker, error))
                          return false;
                      const RouteWish wish = wish_in(s, args, error, good);
                      if (!good)
                          return false;
                      const Route route = s.route(walker, args.get("to")->vector, wish);
                      Vec3 where;
                      float away = 0;
                      const bool exposed = route.found && s.limit_of_advance(route, wish.threats, walker.speed, where,
                                                                             away);
                      out = Value::object()
                                .set("found", Value::flag(route.found))
                                .set("exposed", Value::flag(exposed))
                                .set("position", exposed ? Value::vec(where) : Value{})
                                .set("distance", exposed ? Value::num(away) : Value{});
                      return true;
                  });
    entries.query("intercept", "the first place on a way that is reached before somebody who walks it",
                  walker_params({need("way", Kind::list, "vectors"), need("target_speed", Kind::number, ""),
                                 may("lead", Kind::number, "seconds earlier")}),
                  Kind::table, [&s](const Value& args, Value& out, std::string& error) {
                      Walker walker;
                      std::vector<Vec3> way;
                      float speed = 0, lead = 0;
                      if (!walker_in(s, args, walker, error) || !vectors_in(args, "way", way, error) ||
                          !number_in(args, "target_speed", speed, error) || !number_in(args, "lead", lead, error))
                          return false;
                      out = value_of(s.intercept(walker, way, speed, lead));
                      return true;
                  });
    entries.query("searches", "the searches world.search started, or the plugin itself, that have no answer yet", {},
                  Kind::list, [&s](const Value&, Value& out, std::string&) {
                      out = list_of(s.searches(), [](const RunningSearch& one) {
                          return Value::object()
                              .set("ticket", Value::num(static_cast<double>(one.ticket)))
                              .set("search", Value::str(name_of(one.kind)))
                              .set("who", entity_or_none(one.who))
                              .set("asked", Value::num(one.asked))
                              .set("until", Value::num(one.until));
                      });
                      return true;
                  });
    entries.query("vantage", "places with a view of threats or watched points, best first",
                  walker_params({threats_param(), may("watch", Kind::list, "points to look at instead"),
                                 may("distance_low", Kind::number, ""), may("distance_high", Kind::number, ""),
                                 may("gain", Kind::number, "the least height above them"),
                                 may("taken", Kind::list, "places of others"),
                                 may("spacing", Kind::number, "room to them"),
                                 may("max_seconds", Kind::number, "the longest way there"),
                                 may("wanted", Kind::number, "how many, left out: 1, 0: all")}),
                  Kind::list, [&s](const Value& args, Value& out, std::string& error) {
                      Walker walker;
                      VantageQuery query;
                      float seconds = 0;
                      if (!walker_in(s, args, walker, error) || !threats_in(s, args, query.threats, error) ||
                          !vectors_in(args, "watch", query.watch, error) ||
                          !vectors_in(args, "taken", query.taken, error) ||
                          !number_in(args, "distance_low", query.distance_low, error) ||
                          !number_in(args, "distance_high", query.distance_high, error) ||
                          !number_in(args, "gain", query.gain, error) ||
                          !number_in(args, "spacing", query.spacing, error) ||
                          !number_in(args, "max_seconds", seconds, error))
                          return false;
                      out = list_of(s.vantage(walker, query, seconds, wanted_in(args, 1)), [](const Vantage& one) {
                          return Value::object()
                              .set("position", Value::vec(one.position))
                              .set("yaw", Value::num(one.yaw))
                              .set("seconds", Value::num(one.seconds))
                              .set("gain", Value::num(one.gain))
                              .set("line", Value::num(one.line))
                              .set("exposure", Value::num(one.exposure))
                              .set("parapet", Value::flag(one.parapet))
                              .set("skyline", Value::flag(one.skyline))
                              .set("capacity", Value::num(one.capacity))
                              .set("score", Value::num(one.score));
                      });
                      return true;
                  });
    entries.query("rally", "where 2 people or groups meet out of sight",
                  {may("a", Kind::entity, ""), may("a_from", Kind::vector, "left out: where a stands"),
                   may("b", Kind::entity, ""), may("b_from", Kind::vector, "left out: where b stands"),
                   may("speed", Kind::number, "of both"), threats_param()},
                  Kind::table, [&s](const Value& args, Value& out, std::string& error) {
                      Walker a, b;
                      std::vector<Threat> threats;
                      if (!walker_in(s, args, a, error, "a", "a_from") ||
                          !walker_in(s, args, b, error, "b", "b_from") || !threats_in(s, args, threats, error))
                          return false;
                      const RallyPoint point = s.rally(a, b, threats);
                      out = Value::object()
                                .set("found", Value::flag(point.found))
                                .set("position", Value::vec(point.position))
                                .set("seconds_a", Value::num(point.seconds_a))
                                .set("seconds_b", Value::num(point.seconds_b))
                                .set("exposure", Value::num(point.exposure))
                                .set("score", Value::num(point.score));
                      return true;
                  });
    entries.query("entries", "places to arrive at, best first",
                  {need("objective", Kind::vector, ""),
                   may("kinds", Kind::list, "ids of the entries in world.json, left out: all"), threats_param(),
                   may("taken", Kind::list, "places of others"),
                   may("wanted", Kind::number, "how many, left out: 1, 0: all")},
                  Kind::list, [&s](const Value& args, Value& out, std::string& error) {
                      std::vector<std::string> kinds;
                      std::vector<Threat> threats;
                      std::vector<Vec3> taken;
                      if (const Value* const given = args.get("kinds"))
                          for (const Value& kind : given->list)
                          {
                              const std::vector<EntryKind>& known = s.settings().entries;
                              if (std::none_of(known.begin(), known.end(),
                                               [&](const EntryKind& row) { return row.id == kind.text; }))
                              {
                                  error = "world.json has no entry " + kind.text;
                                  return false;
                              }
                              kinds.push_back(kind.text);
                          }
                      if (!threats_in(s, args, threats, error) || !vectors_in(args, "taken", taken, error))
                          return false;
                      out = list_of(s.entries(args.get("objective")->vector, kinds, threats, taken,
                                              wanted_in(args, 1)),
                                    [](const EntrySpot& spot) {
                                        return Value::object()
                                            .set("entry", Value::str(spot.kind))
                                            .set("position", Value::vec(spot.position))
                                            .set("yaw", Value::num(spot.yaw))
                                            .set("seconds", Value::num(spot.seconds))
                                            .set("exposure", Value::num(spot.exposure))
                                            .set("score", Value::num(spot.score));
                                    });
                      return true;
                  });
    entries.query("thresholds", "doorways and other narrow places near a point",
                  {need("position", Kind::vector, ""), need("radius", Kind::number, "")}, Kind::list,
                  [&s](const Value& args, Value& out, std::string& error) {
                      float radius = 0;
                      if (!number_in(args, "radius", radius, error))
                          return false;
                      out = list_of(s.thresholds(args.get("position")->vector, radius),
                                    [](const Threshold& threshold) { return value_of(threshold); });
                      return true;
                  });
    entries.query("clearing", "how a team enters the room behind the doorway nearest to a point",
                  {need("from", Kind::vector, "outside"), need("through", Kind::vector, "the doorway"),
                   may("people", Kind::number, "left out: 1")},
                  Kind::table, [&s](const Value& args, Value& out, std::string& error) {
                      const double people = args.number_or("people", 1);
                      if (!(people >= 1))
                      {
                          error = "people is 1 or more";
                          return false;
                      }
                      out = value_of(s.clearing(args.get("from")->vector, args.get("through")->vector,
                                                static_cast<std::size_t>(people)));
                      return true;
                  });
    entries.query("terrain", "regions, the passages between them, dead ends and ways around",
                  {need("position", Kind::vector, ""),
                   may("radius", Kind::number, "left out: work.prepare_radius of world.json")},
                  Kind::table, [&s](const Value& args, Value& out, std::string& error) {
                      float radius = 0;
                      if (!number_in(args, "radius", radius, error))
                          return false;
                      const TerrainGraph& graph = s.terrain(args.get("position")->vector, radius);
                      Value regions = Value::array();
                      for (std::size_t i = 0; i < graph.regions.size(); ++i)
                      {
                          Value row = value_of(graph.regions[i]);
                          row.set("exits", count_of(graph.facts[i].exits))
                              .set("dead_end", Value::flag(graph.facts[i].dead_end))
                              .set("joint", Value::flag(graph.facts[i].joint))
                              .set("on_loop", Value::flag(graph.facts[i].on_loop));
                          regions.add(std::move(row));
                      }
                      out = Value::object()
                                .set("open", Value::flag(s.last_open()))
                                .set("regions", std::move(regions))
                                .set("passages", list_of(graph.passages, [&](const Passage& passage) {
                                         return Value::object()
                                             .set("threshold", value_of(graph.thresholds[passage.threshold]))
                                             .set("a", count_of(passage.a))
                                             .set("b", count_of(passage.b))
                                             .set("share", Value::num(passage.share))
                                             .set("only_way", Value::flag(passage.only_way))
                                             .set("closed", Value::flag(passage.closed));
                                     }));
                      return true;
                  });
    entries.query("sound_path", "how far a sound goes through the open ground and where it seems to come from",
                  {need("from", Kind::vector, "of the sound"), need("to", Kind::vector, "who listens")}, Kind::table,
                  [&s](const Value& args, Value& out, std::string& error) {
                      SoundPath path;
                      if (!s.sound_path(args.get("from")->vector, args.get("to")->vector, path))
                      {
                          error = "no open way leads from the one to the other, or a point is not on walkable ground";
                          return false;
                      }
                      out = Value::object()
                                .set("length", Value::num(path.length))
                                .set("heard_from", Value::vec(path.heard_from))
                                .set("direct", Value::flag(path.direct));
                      return true;
                  });
    entries.query("sound_walls", "the walls a sound goes through on the straight way, each with thickness and surface",
                  {need("from", Kind::vector, "of the sound"), need("to", Kind::vector, "who listens")}, Kind::list,
                  [&s](const Value& args, Value& out, std::string&) {
                      out = Value::array();
                      for (const Wall& wall : s.sound_walls(args.get("from")->vector, args.get("to")->vector))
                          out.add(Value::object()
                                      .set("thickness", Value::num(wall.thickness))
                                      .set("surface", Value::str(wall.surface)));
                      return true;
                  });
    entries.query("visible_part", "the point of a body that can be hit from an eye and the share of it that shows",
                  {need("eye", Kind::vector, ""), need("feet", Kind::vector, "of the body"),
                   may("crouched", Kind::boolean, "")},
                  Kind::table, [&s](const Value& args, Value& out, std::string&) {
                      Vec3 at;
                      double share = 0;
                      out = Value::object();
                      const bool found =
                          s.visible_part(args.get("eye")->vector, args.get("feet")->vector,
                                         args.flag_or("crouched", false) ? Stance::crouched : Stance::standing, at,
                                         share);
                      out.set("found", Value::flag(found)).set("share", Value::num(share));
                      if (found)
                          out.set("position", Value::vec(at));
                      return true;
                  });
    entries.query("thrown_by", "the projectile of world.json an NPC's grenade weapon throws, empty when not known",
                  {need("who", Kind::entity, "")}, Kind::text, [&s](const Value& args, Value& out, std::string&) {
                      out = Value::str(s.thrown_by(args.get("who")->entity));
                      return true;
                  });
    entries.query("blocking_set", "the fewest doorways to hold so that nobody gets from one place to another",
                  {need("from", Kind::vector, ""), need("to", Kind::vector, ""),
                   may("radius", Kind::number, "of the ground looked at, left out: from world.json")},
                  Kind::list, [&s](const Value& args, Value& out, std::string& error) {
                      float radius = 0;
                      Place from, to;
                      if (!number_in(args, "radius", radius, error))
                          return false;
                      if (!s.ground(args.get("from")->vector, from) || !s.ground(args.get("to")->vector, to))
                      {
                          error = "a point is not on walkable ground";
                          return false;
                      }
                      const TerrainGraph& graph = s.terrain(lerp(from.position, to.position, 0.5f), radius);
                      out = list_of(blocking_set(graph, graph.region_of(from.polygon), graph.region_of(to.polygon)),
                                    [&](std::size_t passage) {
                                        return value_of(graph.thresholds[graph.passages[passage].threshold]);
                                    });
                      return true;
                  });
    entries.query("dead_ground", "reachable places no threat can hit, the nearest first",
                  walker_params({threats_param(), may("max_seconds", Kind::number, "the longest way there")}),
                  Kind::list, [&s](const Value& args, Value& out, std::string& error) {
                      Walker walker;
                      std::vector<Threat> threats;
                      float seconds = 0;
                      if (!walker_in(s, args, walker, error) || !threats_in(s, args, threats, error) ||
                          !number_in(args, "max_seconds", seconds, error))
                          return false;
                      out = points_of(s.dead_ground(walker, threats, seconds));
                      return true;
                  });
    entries.query("way_out",
                  "a way to get away that no threat sees. cornered: there is none. open: nobody can tell",
                  walker_params({threats_param(), may("team", Kind::number, "left out: the person's own")}),
                  Kind::table, [&s](const Value& args, Value& out, std::string& error) {
                      Walker walker;
                      std::vector<Threat> threats;
                      if (!walker_in(s, args, walker, error) || !threats_in(s, args, threats, error))
                          return false;
                      const int own = walker.who != kNoHandle && s.ports().team_of ? s.ports().team_of(walker.who) : 0;
                      const WayOut way = s.way_out(walker, static_cast<int>(args.number_or("team", own)), threats);
                      out = Value::object();
                      out.set("cornered", Value::flag(!way.found && !way.open)).set("open", Value::flag(way.open));
                      if (way.found)
                          out.set("position", Value::vec(way.position)).set("seconds", Value::num(way.seconds));
                      return true;
                  });
    entries.query("drop_places",
                  "reachable ground under open air for whatever comes down from above, the best first",
                  {need("around", Kind::vector, "where they are wanted"), may("nearest", Kind::number, ""),
                   need("farthest", Kind::number, ""), threats_param(),
                   may("sky", Kind::number, "how much open air above it, left out: a person's height"),
                   may("room", Kind::number, "half the width of what comes down, left out: a person's"),
                   may("wanted", Kind::number, "how many, left out: 1")},
                  Kind::list, [&s](const Value& args, Value& out, std::string& error) {
                      std::vector<Threat> threats;
                      float nearest = 0, farthest = 0, sky = 0, room = 0, wanted = 1;
                      if (!threats_in(s, args, threats, error) || !number_in(args, "nearest", nearest, error) ||
                          !number_in(args, "farthest", farthest, error) || !number_in(args, "sky", sky, error) ||
                          !number_in(args, "room", room, error) || !number_in(args, "wanted", wanted, error))
                          return false;
                      out = list_of(s.drop_places(args.get("around")->vector, nearest, farthest, threats, sky, room,
                                                  static_cast<std::size_t>(std::max(wanted, 1.0f))),
                                    [](const DropPlace& place) {
                                        return Value::object()
                                            .set("position", Value::vec(place.position))
                                            .set("seconds", Value::num(place.seconds))
                                            .set("seen", Value::num(place.seen));
                                    });
                      return true;
                  });
    entries.query("clip_places", "where a clip fits that needs something around him, the soonest first",
                  walker_params({need("kind", Kind::text, "a row of clip_places in world.json"),
                                 need("around", Kind::vector, ""), need("within", Kind::number, ""),
                                 may("taken", Kind::list, "places of others"),
                                 may("wanted", Kind::number, "how many, left out: 1")}),
                  Kind::list, [&s](const Value& args, Value& out, std::string& error) {
                      Walker walker;
                      std::vector<Vec3> taken;
                      float within = 0, wanted = 1;
                      const std::string& kind = args.get("kind")->text;
                      if (!walker_in(s, args, walker, error) || !vectors_in(args, "taken", taken, error) ||
                          !number_in(args, "within", within, error) || !number_in(args, "wanted", wanted, error))
                          return false;
                      if (!s.clip_place_kind(kind))
                      {
                          error = "world.json has no clip place " + kind;
                          return false;
                      }
                      out = list_of(s.clip_places(walker, kind, args.get("around")->vector, within, taken,
                                                  static_cast<std::size_t>(std::max(wanted, 1.0f))),
                                    [](const ClipPlace& place) {
                                        return Value::object()
                                            .set("position", Value::vec(place.position))
                                            .set("yaw", Value::num(place.yaw))
                                            .set("seconds", Value::num(place.seconds));
                                    });
                      return true;
                  });
    entries.query("clip_fits", "whether such a clip fits at 1 place",
                  {need("kind", Kind::text, "a row of clip_places in world.json"), need("feet", Kind::vector, ""),
                   need("yaw", Kind::number, "the way he faces")},
                  Kind::boolean, [&s](const Value& args, Value& out, std::string& error) {
                      const std::string& kind = args.get("kind")->text;
                      if (!s.clip_place_kind(kind))
                      {
                          error = "world.json has no clip place " + kind;
                          return false;
                      }
                      out = Value::flag(s.clip_fits(kind, args.get("feet")->vector,
                                                    static_cast<float>(args.get("yaw")->number)));
                      return true;
                  });
    entries.query("ziplines", "the lines a person on foot can take now, 1 for each way", {}, Kind::list,
                  [&s](const Value&, Value& out, std::string&) {
                      out = list_of(s.ziplines(), [](const Ride& ride) { return value_of(ride); });
                      return true;
                  });
    entries.query(
        "throw_arc", "the arc of a grenade that hurts nobody on the thrower's side, with where it goes off",
        {may("thrower", Kind::entity, ""), need("hand", Kind::vector, "where it leaves the hand"),
         need("target", Kind::vector, ""), need("projectile", Kind::text, "a row of projectiles in world.json"),
         may("tolerance", Kind::number, "how far from the target it may go off, left out: its damage radius"),
         may("friends", Kind::list, "entities, or vectors where they will stand"),
         may("toss", Kind::boolean, "as an NPC of the game throws: 1 launch per point, off a wall when it is blocked"),
         may("bank", Kind::text, "with toss: blocked, first (off a wall when 1 leads there) or only")},
        Kind::table, [&s](const Value& args, Value& out, std::string& error) {
            ThrowWish wish;
            wish.toss = args.flag_or("toss", false);
            const std::string bank(args.text_or("bank", "blocked"));
            if (bank != "blocked" && bank != "first" && bank != "only")
            {
                error = "bank is blocked, first or only";
                return false;
            }
            wish.bank = bank == "first"  ? spatial::Banking::first
                        : bank == "only" ? spatial::Banking::only
                                         : spatial::Banking::blocked;
            wish.thrower = args.entity_or("thrower", kNoHandle);
            wish.hand = args.get("hand")->vector;
            wish.target = args.get("target")->vector;
            wish.projectile = args.get("projectile")->text;
            if (!number_in(args, "tolerance", wish.tolerance, error))
                return false;
            if (!s.projectile(wish.projectile))
            {
                error = "world.json has no projectile " + wish.projectile;
                return false;
            }
            if (const Value* const friends = args.get("friends"))
                for (const Value& item : friends->list)
                {
                    Friend one;
                    if (item.kind == Kind::vector)
                        one.position = item.vector;
                    else
                    {
                        one.who = item.kind == Kind::entity ? item.entity : kNoHandle;
                        if (!position_in(s, one.who, one.position, error))
                            return false;
                    }
                    wish.friends.push_back(one);
                }
            Vec3 feet;
            std::string unknown;
            if (wish.thrower != kNoHandle && position_in(s, wish.thrower, feet, unknown))
                wish.friends.push_back({wish.thrower, feet});
            out = value_of(s.throw_arc(wish));
            return true;
        });
    entries.query("predict", "where a flying grenade will go off",
                  {need("position", Kind::vector, ""), need("velocity", Kind::vector, ""),
                   need("projectile", Kind::text, "a row of projectiles in world.json"),
                   need("fuse_left", Kind::number, "seconds"), may("ignore", Kind::entity, "the grenade itself")},
                  Kind::table, [&s](const Value& args, Value& out, std::string& error) {
                      const std::string& kind = args.get("projectile")->text;
                      float fuse = 0;
                      if (!number_in(args, "fuse_left", fuse, error))
                          return false;
                      if (!s.projectile(kind))
                      {
                          error = "world.json has no projectile " + kind;
                          return false;
                      }
                      const spatial::Prediction found =
                          s.predict(args.get("position")->vector, args.get("velocity")->vector, kind, fuse,
                                    args.entity_or("ignore", kNoHandle));
                      out = Value::object()
                                .set("burst", Value::vec(found.burst))
                                .set("seconds", Value::num(found.seconds))
                                .set("error", Value::num(found.error_radius))
                                .set("points", points_of(found.points));
                      return true;
                  });
    entries.query("danger_at", "damage a person of a team takes at a place",
                  {need("position", Kind::vector, "feet"), may("team", Kind::number, "left out: hurt by everything"),
                   may("delay", Kind::number, "seconds from now"), may("seconds", Kind::number, "how long")},
                  Kind::number, [&s](const Value& args, Value& out, std::string& error) {
                      float delay = 0, seconds = 0;
                      if (!number_in(args, "delay", delay, error) || !number_in(args, "seconds", seconds, error))
                          return false;
                      out = Value::num(s.danger_at(args.get("position")->vector,
                                                   static_cast<int>(args.number_or("team", 0)), delay, seconds));
                      return true;
                  });
    entries.query("escape", "what a person does about the dangers around: none, relocate, cover, dodge or brace",
                  walker_params({may("team", Kind::number, "left out: the person's own"),
                                 may("health", Kind::number, ""), threats_param(),
                                 may("taken", Kind::list, "places of others")}),
                  Kind::table, [&s](const Value& args, Value& out, std::string& error) {
                      Walker walker;
                      std::vector<Threat> threats;
                      std::vector<Vec3> taken;
                      float health = 0;
                      if (!walker_in(s, args, walker, error) || !threats_in(s, args, threats, error) ||
                          !vectors_in(args, "taken", taken, error) || !number_in(args, "health", health, error))
                          return false;
                      const int own = walker.who != kNoHandle && s.ports().team_of ? s.ports().team_of(walker.who) : 0;
                      const Escape found =
                          s.escape(walker, static_cast<int>(args.number_or("team", own)), health, threats, taken);
                      out = Value::object()
                                .set("action", Value::str(name_of(found.action)))
                                .set("position", Value::vec(found.position))
                                .set("seconds", Value::num(found.seconds))
                                .set("slack", Value::num(found.slack))
                                .set("damage", Value::num(found.damage))
                                .set("score", Value::num(found.score))
                                .set("danger", Value::str(found.zone));
                      return true;
                  });
    entries.query("influence_at", "what lies on a layer at a place",
                  {need("layer", Kind::text, "of world.json"), need("position", Kind::vector, ""),
                   may("side", Kind::number, "a team, left out: 0")},
                  Kind::number, [&s](const Value& args, Value& out, std::string&) {
                      out = Value::num(s.influence(args.get("layer")->text, static_cast<int>(args.number_or("side", 0)),
                                                   args.get("position")->vector));
                      return true;
                  });
    entries.query("front", "the ground where one side's amount on a layer ends and another's begins",
                  {need("layer", Kind::text, "of world.json"), need("side", Kind::number, ""),
                   need("enemy", Kind::number, "")},
                  Kind::list, [&s](const Value& args, Value& out, std::string&) {
                      out = Value::array();
                      for (const PolyKey key :
                           s.layers().front(s.nav(), args.get("layer")->text,
                                            static_cast<int>(args.number_or("side", 0)),
                                            static_cast<int>(args.number_or("enemy", 0))))
                          if (const NavPolygon* const polygon = s.nav().polygon(key))
                              out.add(Value::vec(polygon->centre));
                      return true;
                  });
    entries.query("front_of",
                  "where the strength of a soldier's team and the threat his squad knows of cancel, thinnest first",
                  {need("who", Kind::entity, "")}, Kind::list, [&s](const Value& args, Value& out, std::string&) {
                      out = list_of(s.front(args.get("who")->entity),
                                    [](const FrontPlace& place) { return value_of(place); });
                      return true;
                  });
    entries.query("front_crossing", "where the best way of a soldier to a place goes from our ground onto theirs",
                  route_params({need("to", Kind::vector, "")}), Kind::table,
                  [&s](const Value& args, Value& out, std::string& error) {
                      Walker walker;
                      bool good = false;
                      if (!walker_in(s, args, walker, error))
                          return false;
                      const RouteWish wish = wish_in(s, args, error, good);
                      if (!good)
                          return false;
                      FrontPlace place;
                      const bool crosses =
                          s.front_crossing(walker.who, s.route(walker, args.get("to")->vector, wish), place);
                      out = crosses ? value_of(place) : Value::object();
                      out.set("crosses", Value::flag(crosses));
                      return true;
                  });
    entries.query("shield_shadow", "where to walk behind somebody who carries a shield toward a threat",
                  {need("carrier", Kind::vector, "feet"), need("threat", Kind::vector, "feet"),
                   need("half_width", Kind::number, "of the shield"),
                   may("rank", Kind::number, "0 is directly behind")},
                  Kind::table, [&s](const Value& args, Value& out, std::string& error) {
                      float half = 0;
                      const double rank = args.number_or("rank", 0);
                      if (!number_in(args, "half_width", half, error))
                          return false;
                      if (!(rank >= 0))
                      {
                          error = "rank is 0 or more";
                          return false;
                      }
                      bool fits = false;
                      const Vec3 at = shield_shadow(args.get("carrier")->vector, args.get("threat")->vector, half,
                                                    static_cast<std::size_t>(rank), s.body(), fits);
                      out = Value::object().set("position", Value::vec(at)).set("fits", Value::flag(fits));
                      return true;
                  });
    entries.query(
        "claim", "the shape of a claim for the squad's table; it is not kept here",
        {need("claim", Kind::text, "spot, way, lane, threshold or target"), need("position", Kind::vector, ""),
         may("to", Kind::vector, "end of a way or lane"),
         may("radius", Kind::number, "spacing, half width or reach"),
         may("hold", Kind::number, "seconds each polygon of a way stays taken"),
         may("who", Kind::entity, "who walks the way"), may("key", Kind::text, "id of the target")},
        Kind::table, [&s](const Value& args, Value& out, std::string& error) {
            const std::string& kind = args.get("claim")->text;
            const Vec3 at = args.get("position")->vector;
            const Value* const to = args.get("to");
            const bool has_end = to && to->kind == Kind::vector;
            float radius = 0, hold = 0;
            std::uint64_t key = 0;
            if (!number_in(args, "radius", radius, error) || !number_in(args, "hold", hold, error))
                return false;
            if (const Value* const given = args.get("key");
                given && given->kind == Kind::text && !id_in(*given, key, error))
                return false;
            if ((kind == "way" || kind == "lane") && !has_end)
            {
                error = "a " + kind + " needs to";
                return false;
            }
            if (kind == "spot")
                out = value_of(s.claim_spot(at, radius));
            else if (kind == "lane")
                out = value_of(s.claim_lane(at, to->vector, radius));
            else if (kind == "target")
                out = value_of(s.claim_target(at, radius, key));
            else if (kind == "way")
            {
                Walker walker;
                walker.who = args.entity_or("who", kNoHandle);
                walker.position = at;
                const Route route = s.route(walker, to->vector, {});
                if (!route.found)
                {
                    error = "there is no way to that place";
                    return false;
                }
                out = value_of(s.claim_way(route, s.now(), hold));
            }
            else if (kind == "threshold")
            {
                const std::vector<Threshold> list = s.thresholds(at, s.settings().ground_reach + radius);
                const auto best = std::min_element(list.begin(), list.end(),
                                                   [&](const Threshold& a, const Threshold& b) {
                    return distance(a.centre, at) < distance(b.centre, at);
                });
                if (best == list.end())
                {
                    error = "there is no doorway at that place";
                    return false;
                }
                out = value_of(s.claim_threshold(*best));
            }
            else
            {
                error = "claim is spot, way, lane, threshold or target";
                return false;
            }
            return true;
        });
    entries.query("conflict", "whether 2 claims get in each other's way",
                  {need("a", Kind::table, "as world.claim gives it"), need("b", Kind::table, "")}, Kind::boolean,
                  [&s](const Value& args, Value& out, std::string& error) {
                      Claim a, b;
                      if (!claim_in(args, "a", a, error) || !claim_in(args, "b", b, error))
                          return false;
                      out = Value::flag(s.conflict(a, b));
                      return true;
                  });
}

void add_commands(Entries& entries, WorldService& s)
{
    entries.command("note_claim", "teammates of who go around what he holds, at the cost in world.claim_costs",
                    {need("who", Kind::entity, ""), need("claim", Kind::table, "as world.claim gives it"),
                     may("seconds", Kind::number, "left out: until world.drop_claims")},
                    Kind::none, [&s](const Value& args, Value&, std::string& error) {
                        Claim claim;
                        float seconds = 0;
                        if (!claim_in(args, "claim", claim, error) || !number_in(args, "seconds", seconds, error))
                            return false;
                        if (seconds < 0)
                        {
                            error = "seconds is 0 or more";
                            return false;
                        }
                        s.note_claim(args.get("who")->entity, claim, seconds > 0 ? s.now() + seconds : 0);
                        return true;
                    });
    entries.command("drop_claims", "who holds nothing against his teammates' ways any longer",
                    {need("who", Kind::entity, "")}, Kind::none, [&s](const Value& args, Value&, std::string&) {
                        s.drop_claims(args.get("who")->entity);
                        return true;
                    });
    std::vector<Param> zone_params = {need("id", Kind::text, "the same id replaces the danger"),
                                      may("danger", Kind::text, "what it is, left out: script"),
                                      may("source", Kind::entity, ""),
                                      may("team", Kind::number, "whom it does not hurt"),
                                      may("shape", Kind::text, "sphere, cylinder, capsule or cone"),
                                      need("position", Kind::vector, ""),
                                      may("end", Kind::vector, "the other end of a capsule or cone"),
                                      may("starts", Kind::number, "game time, left out: now"),
                                      may("ends", Kind::number, "game time, left out: until removed"),
                                      may("seconds", Kind::number, "instead of ends")};
    for (const ZoneNumber& number : kZoneNumbers)
        zone_params.push_back(may(number.name, Kind::number, ""));
    for (const ZoneFlag& one : kZoneFlags)
        zone_params.push_back(may(one.name, Kind::boolean, ""));
    entries.command("set_danger", "adds or replaces a danger soldiers avoid and flee from", std::move(zone_params),
                    Kind::none, [&s](const Value& args, Value&, std::string& error) {
                        Zone zone;
                        if (!zone_in(s, args, zone, error))
                            return false;
                        s.set_danger(zone);
                        return true;
                    });
    entries.command("clear_danger", "removes 1 danger, or all of them when id is left out",
                    {may("id", Kind::text, "")}, Kind::none, [&s](const Value& args, Value&, std::string& error) {
                        const std::string id(args.text_or("id", ""));
                        if (id.empty())
                            s.clear_dangers();
                        else if (!s.remove_danger(id))
                        {
                            error = "there is no danger " + id;
                            return false;
                        }
                        return true;
                    });
    entries.command("mark_compromised", "nobody takes this spot for a while; 0 seconds takes the mark away",
                    {need("spot", Kind::text, ""), need("seconds", Kind::number, "")}, Kind::none,
                    [&s](const Value& args, Value&, std::string& error) {
                        std::uint64_t id = 0;
                        float seconds = 0;
                        if (!id_in(*args.get("spot"), id, error) || !number_in(args, "seconds", seconds, error))
                            return false;
                        s.mark_compromised(id, seconds);
                        return true;
                    });
    entries.command("add_object", "lets soldiers hide behind a thing that moves",
                    {need("entity", Kind::entity, ""), need("radius", Kind::number, "of the thing"),
                     may("position", Kind::vector, "left out: where it is")},
                    Kind::none, [&s](const Value& args, Value&, std::string& error) {
                        Vec3 at;
                        float radius = 0;
                        const Handle entity = args.get("entity")->entity;
                        if (!number_in(args, "radius", radius, error))
                            return false;
                        if (radius <= 0)
                        {
                            error = "radius has to be above 0";
                            return false;
                        }
                        if (const Value* const given = args.get("position"); given && given->kind == Kind::vector)
                            at = given->vector;
                        else if (!position_in(s, entity, at, error))
                            return false;
                        s.add_object(entity, at, radius);
                        return true;
                    });
    entries.command("remove_object", "takes back world.add_object", {need("entity", Kind::entity, "")}, Kind::none,
                    [&s](const Value& args, Value&, std::string& error) {
                        if (s.remove_object(args.get("entity")->entity))
                            return true;
                        error = "this entity was not added";
                        return false;
                    });
    const auto area = [&](const char* name, const char* about, void (WorldService::*what)(const Vec3&, float)) {
        entries.command(name, about,
                        {need("position", Kind::vector, ""),
                         may("radius", Kind::number, "left out: work.prepare_radius of world.json")},
                        Kind::none, [&s, what](const Value& args, Value&, std::string& error) {
                            float radius = 0;
                            if (!number_in(args, "radius", radius, error))
                                return false;
                            if (!s.ready())
                            {
                                error = "no navigation mesh is loaded";
                                return false;
                            }
                            (s.*what)(args.get("position")->vector, radius);
                            return true;
                        });
    };
    area("prepare", "works out cover and doorways of an area ahead of a fight", &WorldService::prepare);
    area("regenerate", "forgets what is known about an area and works it out again", &WorldService::regenerate);
    entries.command("load_sidecar", "uses a spatial file, or none when file is left out",
                    {may("file", Kind::text, "path under the game folder")}, Kind::none,
                    [&s](const Value& args, Value&, std::string& error) {
                        return s.load_sidecar(std::string(args.text_or("file", "")), error);
                    });
    entries.command("add_influence", "adds to a layer around a place",
                    {need("layer", Kind::text, "of world.json"), need("position", Kind::vector, ""),
                     need("amount", Kind::number, ""), may("radius", Kind::number, "left out: only this ground"),
                     may("side", Kind::number, "a team, left out: 0")},
                    Kind::none, [&s](const Value& args, Value&, std::string& error) {
                        float radius = 0, amount = 0;
                        if (!number_in(args, "radius", radius, error) || !number_in(args, "amount", amount, error))
                            return false;
                        if (s.add_influence(args.get("layer")->text, static_cast<int>(args.number_or("side", 0)),
                                            args.get("position")->vector, radius, amount))
                            return true;
                        error = "world.json has no such layer or the place is not on walkable ground";
                        return false;
                    });
    entries.command("clear_influence", "empties 1 layer, or all of them when layer is left out",
                    {may("layer", Kind::text, "")}, Kind::none, [&s](const Value& args, Value&, std::string& error) {
                        const std::string layer(args.text_or("layer", ""));
                        if (layer.empty())
                            s.layers().clear();
                        else if (!s.layers().clear(layer))
                        {
                            error = "world.json has no layer " + layer;
                            return false;
                        }
                        return true;
                    });
    entries.command("hold_cover", "makes the engine's cover task of a soldier use a spot",
                    {need("who", Kind::entity, ""), need("spot", Kind::text, "")}, Kind::none,
                    [&s](const Value& args, Value&, std::string& error) {
                        std::uint64_t id = 0;
                        CoverSpot spot;
                        if (!id_in(*args.get("spot"), id, error))
                            return false;
                        if (!s.cover_spot(id, spot))
                        {
                            error = "this spot is not known, ask world.cover first";
                            return false;
                        }
                        if (s.hold_cover(args.get("who")->entity, spot))
                            return true;
                        error = s.refusal();
                        return false;
                    });
    entries.command("release_cover", "lets the engine choose the cover of a soldier again",
                    {need("who", Kind::entity, "")}, Kind::none, [&s](const Value& args, Value&, std::string&) {
                        s.release_cover(args.get("who")->entity);
                        return true;
                    });
    entries.command("follow_corridor", "makes the engine's next path of a soldier follow the best way to a place",
                    route_params({need("to", Kind::vector, "")}), Kind::table,
                    [&s](const Value& args, Value& out, std::string& error) {
                        Walker walker;
                        bool good = false;
                        if (!walker_in(s, args, walker, error))
                            return false;
                        if (walker.who == kNoHandle)
                        {
                            error = "give who";
                            return false;
                        }
                        const RouteWish wish = wish_in(s, args, error, good);
                        if (!good)
                            return false;
                        const Route route = s.route(walker, args.get("to")->vector, wish);
                        if (!route.found || route.legs.empty())
                        {
                            error = "there is no way to that place";
                            return false;
                        }
                        out = value_of(route);
                        if (s.follow_corridor(walker.who, route.legs.front()))
                            return true;
                        error = s.refusal();
                        return false;
                    });
    entries.command("unfollow", "lets the engine find the paths of a soldier again", {need("who", Kind::entity, "")},
                    Kind::none, [&s](const Value& args, Value&, std::string&) {
                        s.unfollow(args.get("who")->entity);
                        return true;
                    });
    entries.command(
        "search", "looks for a way over the next ticks; gives a ticket, world.take_search has the answer",
        route_params({need("search", Kind::text, "route, flank or intercept"),
                      may("to", Kind::vector, "the goal of a route, the target of a flank"),
                      may("yaw", Kind::number, "of a flank, seen from the target"),
                      may("half", Kind::number, "of a flank, degrees to each side"),
                      may("distance_low", Kind::number, "of a flank"),
                      may("distance_high", Kind::number, "of a flank"),
                      may("way", Kind::list, "vectors, whom to intercept walks it"),
                      may("target_speed", Kind::number, "of whom to intercept"),
                      may("lead", Kind::number, "seconds earlier than he is"),
                      may("seconds", Kind::number, "after which the answer is worth nothing, left out: never")}),
        Kind::number, [&s](const Value& args, Value& out, std::string& error) {
            SearchAsk ask;
            const std::string& kind = args.get("search")->text;
            const auto known = std::find_if(std::begin(kSearchKinds), std::end(kSearchKinds),
                                            [&](SearchKind one) { return kind == name_of(one); });
            if (known == std::end(kSearchKinds))
            {
                error = "search is route, flank or intercept";
                return false;
            }
            ask.kind = *known;
            float seconds = 0;
            bool good = false;
            if (!walker_in(s, args, ask.walker, error))
                return false;
            ask.wish = wish_in(s, args, error, good);
            if (!good || !number_in(args, "yaw", ask.yaw, error) || !number_in(args, "half", ask.half, error) ||
                !number_in(args, "distance_low", ask.distance_low, error) ||
                !number_in(args, "distance_high", ask.distance_high, error) ||
                !number_in(args, "target_speed", ask.target_speed, error) ||
                !number_in(args, "lead", ask.lead, error) || !number_in(args, "seconds", seconds, error))
                return false;
            if (ask.kind == SearchKind::intercept)
            {
                if (!vectors_in(args, "way", ask.way, error))
                    return false;
            }
            else if (const Value* const to = args.get("to"); to && to->kind == Kind::vector)
                ask.to = to->vector;
            else
            {
                error = "a " + kind + " needs to";
                return false;
            }
            if (seconds < 0)
            {
                error = "seconds is 0 or more";
                return false;
            }
            ask.until = seconds > 0 ? s.now() + seconds : 0;
            ask.wanted = wanted_in(args, 1);
            const std::uint64_t ticket = s.search_and_keep(ask);
            if (ticket == 0)
            {
                error = "there is no navigation mesh at one of the ends";
                return false;
            }
            out = Value::num(static_cast<double>(ticket));
            return true;
        });
    entries.command("take_search", "the answer of a search, once; ready is false while it still looks",
                    {need("ticket", Kind::number, "as world.search gives it")}, Kind::table,
                    [&s](const Value& args, Value& out, std::string& error) {
                        std::uint64_t ticket = 0;
                        if (!count_in(*args.get("ticket"), ticket, error))
                            return false;
                        SearchAnswer answer;
                        const bool found = s.found_search(ticket, answer);
                        if (!found && !s.searching(ticket))
                        {
                            error = "there is no such search";
                            return false;
                        }
                        out = Value::object().set("ready", Value::flag(found));
                        if (!found)
                            return true;
                        out.set("search", Value::str(name_of(answer.kind))).set("late", Value::flag(answer.late));
                        if (answer.kind == SearchKind::intercept)
                            out.set("interception", value_of(answer.interception));
                        else
                            out.set("routes",
                                    list_of(answer.routes, [](const Route& route) { return value_of(route); }));
                        return true;
                    });
    entries.command("drop_search", "a search nobody waits for any longer ends, and its answer is thrown away",
                    {need("ticket", Kind::number, "")}, Kind::none,
                    [&s](const Value& args, Value&, std::string& error) {
                        std::uint64_t ticket = 0;
                        if (!count_in(*args.get("ticket"), ticket, error))
                            return false;
                        s.drop_search(ticket);
                        return true;
                    });
}

void describe_events(Entries& entries)
{
    const auto number = [](const char* name, const char* about) { return need(name, Kind::number, about); };
    const auto words = [](const char* name, const char* about) { return need(name, Kind::text, about); };
    entries.event("changed", "what is known about the ground changed, plans made on it should be looked at again",
                  {words("cause", "mesh, settings, level, body, sidecar, regenerated or script"),
                   number("version", "the new world.revision")});
    entries.event("grenade_thrown", "source, an NPC, threw a grenade; position is where it is now",
                  {words("grenade_kind", "what soldiers call it")});
    entries.event("corridor_repaired", "the ground under the way of source changed, he was given another",
                  {number("polygons", ""), number("seconds", "")});
    entries.event("corridor_lost", "the ground under the way of source changed and nothing near leads around it", {});
    entries.event("passage_closed", "subject stands in a doorway",
                  {words("passage", "the id of the doorway"), number("width", "")});
    entries.event("passage_opened", "nothing stands in a doorway any longer",
                  {words("passage", "the id of the doorway"), number("width", "")});
    entries.event("survey_done", "cover and doorways of the whole level are known",
                  {number("spots", "cover spots known")});
    entries.event("sidecar_written", "what is known of the level is kept in a file",
                  {words("file", "path under the game folder"), number("bytes", "")});
    entries.event("sidecar_failed", "the file of the level cannot be written",
                  {words("file", "path under the game folder"), words("reason", "")});
    entries.event("area_started", "an area is being worked out",
                  {number("area", ""), number("radius", ""), number("polygons", "")});
    entries.event("area_ready", "cover and doorways of an area are known",
                  {number("area", ""), number("radius", ""), number("polygons", "")});
    entries.event("sidecar_loaded", "a spatial file is in use",
                  {words("file", ""), number("spots", "cover spots taken from it"),
                   number("refused", "spots that do not fit the running mesh")});
    entries.event("sidecar_dropped", "the spatial file is no longer used", {});
    entries.event("danger_added", "a danger appeared; source is who made it",
                  {words("id", ""), words("danger", "what it is"), number("radius", ""), number("damage", ""),
                   number("starts", "game time"), number("ends", "game time, 0: until removed")});
    entries.event("danger_removed", "a danger is over", {words("id", "")});
    entries.event("cover_compromised", "nobody takes this spot for a while",
                  {words("spot", ""), number("seconds", "")});
    entries.event("cover_restored", "the spot may be used again", {words("spot", "")});
    entries.event("cover_state", "the tested cover of source protects differently now; subject is the threat",
                  {words("spot", ""), words("state", "good, turned, exposed or gone"), words("before", "")});
    entries.event("cover_chosen", "a cover query of source was answered; once per query, only while listened to",
                  {number("tested", "spots looked at"), number("open", "1: time ran out"), number("score", ""),
                   number("seconds", "to get there"), words("spot", "left out when none was found"),
                   words("cover", "the kind of cover")});
    entries.event("route_chosen", "a way was found for source; once per query, only while listened to",
                  {number("found", ""), number("open", "1: time ran out"), number("seconds", ""),
                   number("exposed_seconds", ""), number("legs", "")});
    entries.event("search_done", "a search for source ended; once per search, only while listened to",
                  {number("ticket", "as world.search gives it"), words("search", "route, flank or intercept"),
                   number("found", ""), number("late", "1: it took longer than it was worth"),
                   number("seconds", "game time it took")});
    entries.event("escape_chosen", "what source does about a danger; once per query, only while listened to",
                  {words("action", "relocate, cover, dodge or brace"), words("id", "the danger"),
                   number("seconds", "to get there"), number("slack", "seconds left then"),
                   number("damage", "still expected")});
    entries.event("throw_solved", "an arc was asked for; once per query, only while listened to",
                  {number("found", ""), number("error", "how far the burst may be off"), number("seconds", ""),
                   number("banked", "1: off a wall"), words("projectile", ""), words("reason", "why not")});
    entries.event("object_added", "source can be hidden behind", {number("radius", "")});
    entries.event("object_removed", "source is no cover any longer", {});
    entries.event("cover_held", "the engine's cover task of source uses this spot",
                  {words("spot", ""), words("cover", "the kind of cover")});
    entries.event("cover_released", "the engine chooses the cover of source again", {});
    entries.event("corridor_set", "the engine's next path of source follows this way",
                  {number("polygons", ""), number("seconds", "")});
    entries.event("corridor_cleared", "the engine finds the paths of source again", {});
    entries.event("opponent_cover", "source noticed that subject stays at a cover; the position is where it was seen",
                  {words("spot", ""), words("cover", "the kind of cover")});
    entries.event("opponent_peek", "subject was hidden from source and came out beside its cover",
                  {words("spot", ""), words("cover", "the kind of cover"),
                   words("side", "left or right, looking at the wall as subject does")});
    entries.event("opponent_uncovered", "the cover subject stays at does not protect it from where source stands",
                  {words("spot", ""), words("cover", "the kind of cover")});
    entries.event("opponent_left", "source saw subject away from the cover it stayed at",
                  {words("spot", ""), words("cover", "the kind of cover")});
}
} // namespace

void register_world(Registry& registry, WorldService& service, std::vector<std::string>* problems)
{
    Entries entries(registry, problems);
    add_properties(entries, service);
    add_queries(entries, service);
    add_commands(entries, service);
    describe_events(entries);
}
} // namespace npci
