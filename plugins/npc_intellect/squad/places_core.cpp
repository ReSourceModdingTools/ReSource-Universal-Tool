#include "places_core.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <iterator>
#include <numeric>
#include <utility>

namespace npci
{
namespace
{
constexpr double kDegrees = 57.295779513082320877;
constexpr double kHalfTurn = 180;
constexpr double kQuarterTurn = 90;

using G = SquadGlueSettings;
constexpr NumberKey<G> kNumbers[] = {
    {"armored_s", &G::armored, 0.1, kAnyNumber},
    {"look_s", &G::look, 0, kAnyNumber},
    {"relaxed_look_s", &G::relaxed_look, 0, kAnyNumber},
    {"world_s", &G::world, 0, kAnyNumber},
    {"loss_carry", &G::loss_carry, 0, 1},
    {"ground_radius", &G::ground_radius, 0, kAnyNumber},
    {"high_ground_height", &G::high_ground, 1, kAnyNumber},
    {"flank_angle", &G::flank_angle, 0, kHalfTurn},
    {"hurt_by_s", &G::hurt_by, 0, kAnyNumber},
    {"dealt_by_s", &G::dealt_by, 0, kAnyNumber},
    {"near_miss_radius", &G::near_miss_radius, 0, kAnyNumber},
    {"engine_check_s", &G::engine_check, 0, kAnyNumber},
    {"witness_radius", &G::witness_radius, 0, kAnyNumber},
    {"partial_sight", &G::partial_sight, 0, 1},
    {"rate_samples", &G::rate_samples, 2, kAnyNumber},
    {"map_work_s", &G::map_work, 0, kAnyNumber},
};

using P = PlaceRow;
constexpr NumberKey<P> kPlace[] = {
    {"toward", &P::toward, -kAnyNumber, kAnyNumber},
    {"side", &P::side, -1, 1},
    {"angle", &P::angle, 0, kHalfTurn},
    {"radius", &P::radius, 0, kAnyNumber},
    {"near", &P::closest, 0, kAnyNumber},
    {"far", &P::farthest, 0, kAnyNumber},
    {"spacing", &P::spacing, 0, kAnyNumber},
    {"seconds", &P::seconds, 0, kAnyNumber},
    {"caution", &P::caution, 0, 2},
};

using D = DeployRow;
constexpr NumberKey<D> kDeploy[] = {
    {"live", &D::live, 0, kAnyNumber},
    {"near", &D::closest, 0, kAnyNumber},
    {"far", &D::farthest, 0, kAnyNumber},
    {"again_s", &D::again, 0, kAnyNumber},
};

// The questions the glue can put to the world, and what a body can do besides its plan.
constexpr std::string_view kFinders[] = {"cover",  "flank", "contact", "rally",        "height", "chokepoint",
                                         "cut_off", "shield", "leader",  "search",       "search_cover", "cause",
                                         "stack",  "pie",   "interior", "entry",        "patrol", "post",
                                         "throw",  "front", "vantage",  "clip"};
constexpr std::string_view kFronts[] = {"strong", "thin", "gap"};
constexpr std::string_view kDeeds[] = {"", "guard_post", "grenade", "cease_fire", "surrender"};

template <std::size_t Count> bool one_of(const std::string_view (&list)[Count], std::string_view name)
{
    return std::find(std::begin(list), std::end(list), name) != std::end(list);
}

void read_places(const Json& object, G& out, Problems& problems)
{
    for (const auto& entry : json_members(object))
    {
        const std::string name(entry.name.GetString(), entry.name.GetStringLength());
        const std::string where = "place " + name;
        PlaceRow row;
        read_numbers(entry.value, row, kPlace, where, problems, 
                     {"find", "must_fire", "front", "habit_side", "rides", "clips", "roof"});
        if (member(entry.value, "roof") && (!real(entry.value, "roof", row.roof) || row.roof <= 0))
            problems.push_back(where + ": roof is no height above 0");
        if (member(entry.value, "rides") && (!real(entry.value, "rides", row.rides) || row.rides < 0))
            problems.push_back(where + ": rides is no number from 0 up");
        if (!text(entry.value, "find", row.find) || !one_of(kFinders, row.find))
            problems.push_back(where + ": find is missing or not known");
        if (!flag(entry.value, "must_fire", row.must_fire))
            problems.push_back(where + ": must_fire is missing");
        text(entry.value, "front", row.front);
        if (row.front.empty() ? row.find == "front" : !one_of(kFronts, row.front))
            problems.push_back(where + ": front is missing or not known");
        if (const Json* const clips = member(entry.value, "clips"); clips && clips->IsObject())
            for (const auto& clip : json_members(*clips))
            {
                if (!clip.value.IsString() || clip.value.GetStringLength() == 0)
                    problems.push_back(where + ": a kind of clips has no verb");
                else
                    row.clips.emplace(std::string(clip.name.GetString(), clip.name.GetStringLength()),
                                      std::string(clip.value.GetString(), clip.value.GetStringLength()));
            }
        if (row.clips.empty() == (row.find == "clip"))
            problems.push_back(where + ": clips belongs to find clip, which needs it");
        if (const Json* const sides = member(entry.value, "habit_side"))
            read_number_map(*sides, row.habit_side, where + " habit_side", problems);
        if (row.farthest > 0 && row.farthest < row.closest)
            problems.push_back(where + ": far is below near");
        out.places.insert_or_assign(name, std::move(row));
    }
}

void read_verbs(const Json& object, G& out, Problems& problems)
{
    for (const auto& entry : json_members(object))
    {
        const std::string name(entry.name.GetString(), entry.name.GetStringLength());
        const std::string where = "verb " + name;
        VerbRow row;
        if (!text(entry.value, "kind", row.kind) || row.kind.empty())
            problems.push_back(where + ": kind is missing");
        if (!text(entry.value, "does", row.does) || !one_of(kDeeds, row.does))
            problems.push_back(where + ": does is missing or not known");
        report_unknown_keys(entry.value, {"kind", "does"}, where, problems);
        out.verbs.insert_or_assign(name, std::move(row));
    }
}

void read_deploys(const Json& object, const SquadSettings& squad, G& out, Problems& problems)
{
    for (const auto& entry : json_members(object))
    {
        DeployRow row;
        row.name.assign(entry.name.GetString(), entry.name.GetStringLength());
        const std::string where = "deploy " + row.name;
        read_numbers(entry.value, row, kDeploy, where, problems,
                     {"task", "rate", "thrown", "needs", "action", "when", "places"});
        if (const Json* const when = member(entry.value, "when"))
            read_tests(*when, row.when, where + " when", problems);
        text(entry.value, "needs", row.needs);
        text(entry.value, "action", row.action);
        if (const Json* const places = member(entry.value, "places"))
        {
            if (!places->IsArray())
                problems.push_back(where + ": places is not a list");
            else
                for (const Json& one : places->GetArray())
                {
                    const std::string place = one.IsString() ? one.GetString() : "";
                    if (out.places.contains(place))
                        row.places.push_back(place);
                    else
                        problems.push_back(where + ": places names an unknown place " + place);
                }
        }
        if (!text(entry.value, "task", row.task) || row.task.empty())
            problems.push_back(where + ": task is missing");
        if (!text(entry.value, "rate", row.rate) || !squad.tactics.aggression.has(row.rate))
            problems.push_back(where + ": rate is missing or no value of the aggression profiles");
        if (!flag(entry.value, "thrown", row.thrown))
            problems.push_back(where + ": thrown is missing");
        if (row.farthest > 0 && row.farthest < row.closest)
            problems.push_back(where + ": far is below near");
        out.deploys.push_back(std::move(row));
    }
}

void read_stages(const Json& object, const SquadSettings& squad, G& out, Problems& problems)
{
    for (const auto& entry : json_members(object))
    {
        const std::string name(entry.name.GetString(), entry.name.GetStringLength());
        const std::string where = "stage " + name;
        if (!entry.value.IsObject())
        {
            problems.push_back(where + " is not an object");
            continue;
        }
        StageRow row;
        text(entry.value, "plan", row.plan);
        text(entry.value, "verb", row.verb);
        text(entry.value, "place", row.place);
        report_unknown_keys(entry.value, {"plan", "verb", "place"}, where, problems);
        if (!row.plan.empty() && !squad.planning.plan(row.plan))
            problems.push_back(where + ": there is no plan " + row.plan);
        if (!row.verb.empty() && out.verbs.find(row.verb) == out.verbs.end())
            problems.push_back(where + ": there is no verb " + row.verb);
        if (!row.place.empty() && out.places.find(row.place) == out.places.end())
            problems.push_back(where + ": there is no place " + row.place);
        out.stages.insert_or_assign(name, std::move(row));
    }
}

void read_keys(const Json& object, const char* name, std::vector<std::string>& out, Problems& problems)
{
    if (array_of(object, name, "glue", problems))
        out = texts(object, name);
}

// Every verb and place somebody can be sent with has its row.
void check_plans(const SquadSettings& squad, const G& glue, Problems& problems)
{
    const auto verb = [&](const std::string& name, const std::string& where) {
        if (!name.empty() && glue.verbs.find(name) == glue.verbs.end())
            problems.push_back(where + ": the verb " + name + " has no row");
    };
    const auto place = [&](const std::string& name, const std::string& where) {
        if (!name.empty() && glue.places.find(name) == glue.places.end())
            problems.push_back(where + ": the place " + name + " has no row");
    };
    for (const auto& [name, row] : glue.places)
        for (const auto& [kind, act] : row.clips)
            verb(act, "place " + name + ", " + kind);
    for (const PlanTemplate& plan : squad.planning.plans)
        for (const PlanStep& step : plan.steps)
            for (const StepOrder& order : step.orders)
            {
                const std::string where = "plan " + plan.id + ", step " + step.id;
                if (order.verb.empty())
                    problems.push_back(where + ": an order has no verb");
                verb(order.verb, where);
                verb(order.fallback, where);
                place(order.place, where);
            }
    for (const ReadyAnswer& row : squad.ready)
        for (const auto& [role, duty] : row.duties)
        {
            const std::string where = "ready " + row.event + ", " + role;
            verb(duty.verb, where);
            verb(duty.fallback, where);
            place(duty.place, where);
        }
    for (const AssistRow& row : squad.assist)
    {
        verb(row.verb, "assist " + row.id);
        verb(row.move_verb, "assist " + row.id);
        place(row.place, "assist " + row.id);
    }
}

// How much of the strength at a place is the squad's own side's.
double own_share(double own, double enemy)
{
    return own + enemy > 0 ? own / (own + enemy) : 0.0;
}

constexpr std::string_view kPoint = "point:";
constexpr std::string_view kCover = "cover:";
} // namespace

std::map<std::string, std::string, std::less<>> SquadGlueSettings::kinds() const
{
    std::map<std::string, std::string, std::less<>> out;
    for (const auto& [verb, row] : verbs)
        out.emplace(verb, row.kind);
    return out;
}

bool read_squad_glue(std::string_view input, const SquadSettings& squad, SquadGlueSettings& out, Problems& problems)
{
    rapidjson::Document document;
    std::string error;
    if (!parse_json(input, document, error) || !document.IsObject())
    {
        problems.push_back("glue: " + (error.empty() ? std::string("not an object") : error));
        return false;
    }
    const std::size_t before = problems.size();
    const Json& root = document;
    SquadGlueSettings made;
    if (const Json* const object = object_of(root, "glue", "tactics", problems))
    {
        read_numbers(*object, made, kNumbers, "glue", problems,
                     {"near_miss_stimulus", "places", "verbs", "stages", "deploys", "traits_keys", "aggression_keys",
                      "difficulty_keys", "patrol_keys"});
        if (!text(*object, "near_miss_stimulus", made.near_miss_stimulus))
            problems.push_back("glue: near_miss_stimulus is missing");
        if (const Json* const rows = object_of(*object, "places", "glue", problems))
            read_places(*rows, made, problems);
        if (const Json* const rows = object_of(*object, "verbs", "glue", problems))
            read_verbs(*rows, made, problems);
        if (const Json* const rows = object_of(*object, "stages", "glue", problems))
            read_stages(*rows, squad, made, problems);
        if (const Json* const rows = object_of(*object, "deploys", "glue", problems))
            read_deploys(*rows, squad, made, problems);
        read_keys(*object, "traits_keys", made.traits_keys, problems);
        read_keys(*object, "aggression_keys", made.aggression_keys, problems);
        read_keys(*object, "difficulty_keys", made.difficulty_keys, problems);
        read_keys(*object, "patrol_keys", made.patrol_keys, problems);
        check_plans(squad, made, problems);
    }
    if (problems.size() != before)
        return false;
    out = std::move(made);
    return true;
}

double yaw_between(const Vec3& from, const Vec3& to)
{
    return std::atan2(static_cast<double>(to.y - from.y), static_cast<double>(to.x - from.x)) * kDegrees;
}

Vec3 search_centre(const PlaceRow& row, const Vec3& from, const Vec3* threat)
{
    if (!threat || row.toward == 0)
        return from;
    if (row.toward > 0)
        return lerp(from, *threat, static_cast<float>(row.toward));
    // Close to the enemy a share of the distance would be no way at all.
    const double apart = std::max(static_cast<double>(distance(from, *threat)), row.radius);
    Vec3 away = from - *threat;
    away.z = 0;
    return from + normalized(away) * static_cast<float>(-row.toward * apart);
}

double flank_yaw(const PlaceRow& row, const Vec3& squad, const Vec3& threat, int turn)
{
    const double side = row.side != 0 ? row.side : (turn % 2 == 0 ? 1.0 : -1.0);
    // The squad's left lies to the right when looked at from the threat.
    return std::remainder(yaw_between(threat, squad) - side * kQuarterTurn, 2 * kHalfTurn);
}

double flank_lean(const PlaceRow& row, const Facts& habits)
{
    double sum = 0;
    if (row.side == 0)
        for (const auto& [habit, side] : row.habit_side)
            sum += side * fact(habits, habit);
    return sum;
}

int flank_turn(double lean, int element, int variant)
{
    if (lean == 0)
        return element + variant;
    return variant + (lean > 0 ? 0 : 1);
}

void front_facts(const std::vector<FrontSpot>& front, Facts& out)
{
    if (front.empty())
        return;
    double gap = 0, line = 1;
    for (const FrontSpot& spot : front)
    {
        gap = std::max(gap, own_share(spot.own, spot.enemy_beyond));
        line = std::min(line, own_share(spot.own, spot.enemy));
    }
    out["gap"] = clamp01(gap);
    out["lin"] = clamp01(line);
}

std::size_t nth_that(std::size_t count, std::size_t nth, const std::function<bool(std::size_t)>& holds)
{
    std::size_t last = nth;
    for (std::size_t i = 0, found = 0; i < count && found <= nth; ++i)
        if (holds(i))
        {
            last = i;
            ++found;
        }
    return last;
}

std::vector<std::size_t> cheapest_first(const std::vector<double>& cost)
{
    std::vector<std::size_t> out(cost.size());
    std::iota(out.begin(), out.end(), std::size_t{0});
    std::stable_sort(out.begin(), out.end(),
                     [&](std::size_t one, std::size_t other) { return cost[one] < cost[other]; });
    return out;
}

std::vector<std::size_t> rank_front(const std::vector<FrontSpot>& front, std::string_view which)
{
    std::vector<double> cost;
    for (const FrontSpot& spot : front)
    {
        const double holds = own_share(spot.own, spot.enemy);
        cost.push_back(which == "gap" ? -own_share(spot.own, spot.enemy_beyond) : which == "thin" ? holds : -holds);
    }
    return cheapest_first(cost);
}

bool narrow_flank(double& yaw, double& half, double blind_yaw, double blind_half)
{
    const double off = std::remainder(blind_yaw - yaw, 2 * kHalfTurn);
    const double low = std::max(-half, off - blind_half);
    const double high = std::min(half, off + blind_half);
    if (low >= high)
        return false;
    yaw = std::remainder(yaw + (low + high) / 2, 2 * kHalfTurn);
    half = (high - low) / 2;
    return true;
}

double angle_share(const Vec3& threat, const Vec3& one, const Vec3& other)
{
    const double apart =
        std::fabs(std::remainder(yaw_between(threat, one) - yaw_between(threat, other), 2 * kHalfTurn));
    return clamp01(apart / kQuarterTurn);
}

std::string point_resource(const Vec3& where)
{
    return std::string(kPoint) + std::to_string(std::lround(where.x)) + ":" + std::to_string(std::lround(where.y)) +
           ":" + std::to_string(std::lround(where.z));
}

bool resource_point(std::string_view resource, Vec3& out)
{
    if (resource.substr(0, kPoint.size()) != kPoint)
        return false;
    const char* at = resource.data() + kPoint.size();
    const char* const end = resource.data() + resource.size();
    long parts[3] = {};
    for (std::size_t i = 0; i < std::size(parts); ++i)
    {
        if (i > 0 && (at == end || *at++ != ':'))
            return false;
        const std::from_chars_result read_to = std::from_chars(at, end, parts[i]);
        if (read_to.ec != std::errc())
            return false;
        at = read_to.ptr;
    }
    out = {static_cast<float>(parts[0]), static_cast<float>(parts[1]), static_cast<float>(parts[2])};
    return at == end;
}

bool resource_cover(std::string_view resource, unsigned long long& out)
{
    if (resource.substr(0, kCover.size()) != kCover)
        return false;
    const char* const end = resource.data() + resource.size();
    const std::from_chars_result read_to = std::from_chars(resource.data() + kCover.size(), end, out);
    return read_to.ec == std::errc() && read_to.ptr == end;
}
} // namespace npci
