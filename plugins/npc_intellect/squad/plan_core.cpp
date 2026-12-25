#include "plan_core.hpp"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <utility>

namespace npci
{
namespace
{
using P = PlanSettings;
constexpr NumberKey<P> kNumbers[] = {
    {"risk_aggression", &P::risk_aggression, 0, 1},
    {"risk_weight", &P::risk_weight, 0, kAnyNumber},
    {"time_weight", &P::time_weight, 0, kAnyNumber},
    {"time_scale_s", &P::time_scale, 0.001, kAnyNumber},
    {"fail_memory", &P::fail_memory, 0, kAnyNumber},
    {"fail_fade_s", &P::fail_fade, 0.001, kAnyNumber},
    {"switch_margin", &P::switch_margin, 0, kAnyNumber},
    {"repeat_penalty", &P::repeat_penalty, 0, kAnyNumber},
    {"unpredictability", &P::unpredictability, 0, kAnyNumber},
    {"pick_window", &P::pick_window, 0, kAnyNumber},
    {"commit_share", &P::commit_share, 0, 1},
    {"feature_jump", &P::feature_jump, 0, kAnyNumber},
    {"role_switch_margin", &P::role_switch_margin, 0, kAnyNumber},
    {"swap_margin", &P::swap_margin, 0, kAnyNumber},
    {"late_margin", &P::late_margin, 0, kAnyNumber},
    {"loss_share", &P::loss_share, 0, 1},
    {"base_lost_s", &P::base_lost, 0, kAnyNumber},
    {"pinned_s", &P::pinned, 0, kAnyNumber},
    {"contact_lost_s", &P::contact_lost, 0, kAnyNumber},
    {"too_quiet_s", &P::too_quiet, 0, kAnyNumber},
    {"displaced", &P::displaced, 0, kAnyNumber},
    {"low_ammo", &P::low_ammo, 0, 1},
    {"sync_window_s", &P::sync_window, 0, kAnyNumber},
    {"repair_stretch", &P::repair_stretch, 0, kAnyNumber},
    {"tries_per_step", &P::tries, 0, kAnyNumber},
    {"arrive_radius", &P::arrive_radius, 0, kAnyNumber},
    {"clear_look_s", &P::clear_seconds, 0, kAnyNumber},
};

constexpr std::string_view kRepairs[] = {"replace",    "swap_cover", "reroute", "repeat", "skip",   "merge",
                                         "swap_roles", "reserve",    "hold",    "probe",  "replan", "ignore"};
constexpr std::string_view kFailures[] = {"late",         "losses",       "base_lost",     "pinned",
                                          "displaced",    "contact_lost", "surprised",     "cover_spoiled",
                                          "route_blocked", "low_ammo",    "helper_lost",   "morale",
                                          "leader_down",  "too_quiet"};

template <std::size_t Count> bool listed(const std::string_view (&names)[Count], std::string_view name)
{
    return std::find(std::begin(names), std::end(names), name) != std::end(names);
}

bool way_to_fire(std::string_view fire)
{
    return fire.empty() || fire == "opening" || fire == "sustain" || fire == "aimed" || fire == "hold";
}

void read_role(const Json& entry, PlanRole& role, const std::string& where, Problems& problems)
{
    report_unknown_keys(entry,
                        {"name", "weight", "wanted", "least", "optional", "merges_into", "fires", "attacks",
                         "advances", "suits", "keeps_distance", "asks"},
                        where, problems);
    if (!text(entry, "name", role.name))
        problems.push_back(where + ": a role has no name");
    if (!real(entry, "weight", role.weight) || role.weight <= 0)
        problems.push_back(where + " " + role.name + ": weight has to be above 0");
    std::int64_t number = 0;
    if (integer(entry, "wanted", number))
        role.wanted = static_cast<int>(number);
    if (integer(entry, "least", number))
        role.least = static_cast<int>(number);
    if (role.least < 0 || role.wanted < role.least)
        problems.push_back(where + " " + role.name + ": wanted is below least");
    flag(entry, "optional", role.optional);
    text(entry, "merges_into", role.merges_into);
    flag(entry, "fires", role.fires);
    flag(entry, "attacks", role.attacks);
    flag(entry, "advances", role.advances);
    flag(entry, "keeps_distance", role.keeps_distance);
    if (const Json* const suits = member(entry, "suits"))
        read_number_map(*suits, role.suits, where + " " + role.name + " suits", problems);
    if (member(entry, "asks"))
        if (const Json* const asks = array_of(entry, "asks", where + " " + role.name, problems))
            for (const Json& group : asks->GetArray())
            {
                read_tests(group, role.asks.emplace_back(), where + " " + role.name + " asks", problems);
                if (role.asks.back().empty())
                    problems.push_back(where + " " + role.name + ": asks has an empty group");
            }
}

constexpr std::string_view kUsePlaces[] = {"threat", "between", "squad"};

void read_uses(const Json& list, PlanStep& step, const std::string& where, Problems& problems)
{
    if (!list.IsArray())
    {
        problems.push_back(where + ": uses is not a list");
        return;
    }
    for (const Json& entry : list.GetArray())
    {
        StepUse use;
        report_unknown_keys(entry, {"purpose", "at", "when"}, where + " uses", problems);
        if (!text(entry, "purpose", use.purpose) || use.purpose.empty())
            problems.push_back(where + " uses: purpose is missing");
        if (!text(entry, "at", use.at) || !listed(kUsePlaces, use.at))
            problems.push_back(where + " uses: at is missing or not known");
        if (const Json* const when = member(entry, "when"))
            read_tests(*when, use.when, where + " uses", problems);
        step.uses.push_back(std::move(use));
    }
}

void read_step(const Json& entry, const PlanTemplate& plan, PlanStep& step, const std::string& where,
               Problems& problems)
{
    report_unknown_keys(entry, {"id", "orders", "until", "expected_s", "needs_cover_fire", "go", "patience_s", "uses", "lingers"},
                        where, problems);
    if (!text(entry, "id", step.id))
        problems.push_back(where + ": a step has no id");
    if (!real(entry, "expected_s", step.expected) || step.expected <= 0)
        problems.push_back(where + " " + step.id + ": expected_s has to be above 0");
    flag(entry, "needs_cover_fire", step.needs_cover_fire);
    flag(entry, "lingers", step.lingers);
    if (const Json* const uses = member(entry, "uses"))
        read_uses(*uses, step, where + " " + step.id, problems);
    if (const Json* const go = member(entry, "go"))
    {
        read_tests(*go, step.go, where + " " + step.id + " go", problems);
        if (!real(entry, "patience_s", step.patience) || step.patience <= 0)
            problems.push_back(where + " " + step.id + ": patience_s has to be above 0 beside go");
    }
    if (const Json* const until = array_of(entry, "until", where + " " + step.id, problems))
        read_tests(*until, step.until, where + " " + step.id + " until", problems);
    const Json* const orders = array_of(entry, "orders", where + " " + step.id, problems);
    if (!orders)
        return;
    for (const Json& line : orders->GetArray())
    {
        StepOrder order;
        report_unknown_keys(line,
                            {"role", "verb", "place", "fallback", "fire", "lead_s", "token", "together", "intent",
                             "purpose", "scene"},
                            where + " " + step.id, problems);
        if (!text(line, "role", order.role) || !plan.role(order.role))
            problems.push_back(where + " " + step.id + ": an order names no role of the plan");
        if (!text(line, "verb", order.verb))
            problems.push_back(where + " " + step.id + ": an order has no verb");
        text(line, "place", order.place);
        text(line, "fallback", order.fallback);
        text(line, "fire", order.fire);
        if (!way_to_fire(order.fire))
            problems.push_back(where + " " + step.id + ": " + order.fire + " is no way to fire");
        real(line, "lead_s", order.lead);
        flag(line, "token", order.token);
        flag(line, "together", order.together);
        text(line, "intent", order.intent);
        text(line, "purpose", order.purpose);
        text(line, "scene", order.scene);
        if (!order.intent.empty() && order.intent != kStealthIntent && order.intent != kDecoyIntent)
            problems.push_back(where + " " + step.id + ": " + order.intent + " is no intent");
        step.orders.push_back(std::move(order));
    }
}

void read_plan(const Json& entry, PlanTemplate& plan, Problems& problems)
{
    if (!text(entry, "id", plan.id))
    {
        problems.push_back("plans: a plan has no id");
        return;
    }
    const std::string where = "plan " + plan.id;
    report_unknown_keys(entry,
                        {"id", "solo", "states", "trigger", "needs", "weights", "base", "push", "risk",
                         "complexity", "repeats", "withdraws", "roles", "steps", "styles", "pick",
                         "keeps", "awaits", "also_on", "pick_curves", "or_another"},
                        where, problems);
    text(entry, "solo", plan.solo);
    text(entry, "trigger", plan.trigger);
    text(entry, "pick", plan.pick);
    text(entry, "awaits", plan.awaits);
    plan.also_on = texts(entry, "also_on");
    flag(entry, "or_another", plan.or_another);
    if (plan.trigger.empty() && plan.also_on.empty() && (!plan.pick.empty() || plan.or_another))
        problems.push_back(where + ": pick and or_another need a trigger");
    if (const Json* const curves = member(entry, "pick_curves"))
    {
        if (!curves->IsObject() || plan.pick.empty())
            problems.push_back(where + ": pick_curves is no object or stands without pick");
        else
            for (const auto& line : json_members(*curves))
            {
                const std::string name(line.name.GetString(), line.name.GetStringLength());
                read_curve(*curves, name.c_str(), false, plan.pick_curves[name], where + " pick_curves", problems);
            }
    }
    if (const Json* const styles = member(entry, "styles"))
        read_number_map(*styles, plan.styles, where + " styles", problems);
    for (const auto& [name, share] : plan.styles)
        if (share < 0 || share > 1)
            problems.push_back(where + ": the share of " + name + " is not from 0 to 1");
    plan.states = texts(entry, "states");
    if (plan.states.empty())
        problems.push_back(where + " has no states");
    if (const Json* const needs = array_of(entry, "needs", where, problems))
        read_tests(*needs, plan.needs, where + " needs", problems);
    if (const Json* const keeps = member(entry, "keeps"))
        read_tests(*keeps, plan.keeps, where + " keeps", problems);
    std::map<std::string, double, std::less<>> weights;
    if (const Json* const object = object_of(entry, "weights", where, problems))
        read_number_map(*object, weights, where + " weights", problems);
    for (const auto& [name, weight] : weights)
    {
        PlanWeight line;
        line.inverted = !name.empty() && name.front() == '~';
        line.feature = line.inverted ? name.substr(1) : name;
        line.weight = weight;
        if (weight < 0)
            problems.push_back(where + ": the weight of " + name + " is below 0");
        plan.weights.push_back(std::move(line));
    }
    if (!real(entry, "base", plan.base) || !real(entry, "push", plan.push) || !real(entry, "risk", plan.risk) ||
        !real(entry, "complexity", plan.complexity))
        problems.push_back(where + ": base, push, risk or complexity is missing");
    flag(entry, "repeats", plan.repeats);
    flag(entry, "withdraws", plan.withdraws);
    if (const Json* const roles = array_of(entry, "roles", where, problems))
        for (const Json& line : roles->GetArray())
        {
            PlanRole role;
            read_role(line, role, where, problems);
            plan.roles.push_back(std::move(role));
        }
    for (const PlanRole& role : plan.roles)
        if (!role.merges_into.empty() && !plan.role(role.merges_into))
            problems.push_back(where + " " + role.name + ": merges_into names no role");
    if (const Json* const steps = array_of(entry, "steps", where, problems))
        for (const Json& line : steps->GetArray())
        {
            PlanStep step;
            read_step(line, plan, step, where, problems);
            plan.steps.push_back(std::move(step));
        }
    if (plan.roles.empty() || plan.steps.empty())
        problems.push_back(where + " has no roles or no steps");
}
} // namespace

double PlanTemplate::seconds() const
{
    double sum = 0;
    for (const PlanStep& step : steps)
        sum += step.expected;
    return sum;
}

bool PlanTemplate::in_state(std::string_view state) const
{
    return std::find(states.begin(), states.end(), state) != states.end();
}

const PlanRole* PlanTemplate::role(std::string_view name) const
{
    for (const PlanRole& known : roles)
        if (known.name == name)
            return &known;
    return nullptr;
}

const PlanTemplate* PlanSettings::plan(std::string_view id) const
{
    for (const PlanTemplate& known : plans)
        if (known.id == id)
            return &known;
    return nullptr;
}

std::vector<const PlanTemplate*> PlanSettings::triggered(std::string_view trigger) const
{
    std::vector<const PlanTemplate*> out;
    if (!trigger.empty())
        for (const PlanTemplate& known : plans)
            if (known.trigger == trigger ||
                std::find(known.also_on.begin(), known.also_on.end(), trigger) != known.also_on.end())
                out.push_back(&known);
    return out;
}

void read_plan_settings(const Json& root, PlanSettings& out, Problems& problems)
{
    if (const Json* const object = object_of(root, "planning", "npc-tactics", problems))
    {
        read_numbers(*object, out, kNumbers, "planning", problems, {"repairs"});
        if (const Json* const repairs = object_of(*object, "repairs", "planning", problems))
            for (const auto& entry : json_members(*repairs))
            {
                const std::string name(entry.name.GetString(), entry.name.GetStringLength());
                if (!listed(kFailures, name))
                    problems.push_back("repairs: " + name + " is no known failure");
                std::vector<std::string> steps = texts(*repairs, name.c_str());
                for (const std::string& step : steps)
                    if (!listed(kRepairs, step))
                        problems.push_back("repairs " + name + ": " + step + " is no known repair");
                out.repairs[name] = std::move(steps);
            }
    }
    if (const Json* const list = array_of(root, "plans", "npc-tactics", problems))
        for (const Json& entry : list->GetArray())
        {
            PlanTemplate plan;
            read_plan(entry, plan, problems);
            if (out.plan(plan.id))
                problems.push_back("plan " + plan.id + " is there twice");
            out.plans.push_back(std::move(plan));
        }
    for (const PlanTemplate& plan : out.plans)
        if (!plan.solo.empty() && !out.plan(plan.solo))
            problems.push_back("plan " + plan.id + ": solo names no plan");
}

void read_ready_answers(const Json& root, std::vector<ReadyAnswer>& out, Problems& problems)
{
    const Json* const list = array_of(root, "ready", "npc-tactics", problems);
    if (!list)
        return;
    for (const Json& entry : list->GetArray())
    {
        ReadyAnswer row;
        if (!text(entry, "event", row.event) || row.event.empty())
        {
            problems.push_back("ready: a row names no event");
            continue;
        }
        const std::string where = "ready " + row.event;
        report_unknown_keys(entry, {"event", "when", "roles", "duties"}, where, problems);
        if (const Json* const when = member(entry, "when"))
            read_tests(*when, row.when, where + " when", problems);
        row.cast.id = row.event;
        if (const Json* const roles = array_of(entry, "roles", where, problems))
            for (const Json& line : roles->GetArray())
            {
                PlanRole role;
                read_role(line, role, where, problems);
                row.cast.roles.push_back(std::move(role));
            }
        if (const Json* const duties = object_of(entry, "duties", where, problems))
            for (const auto& item : json_members(*duties))
            {
                const std::string name(item.name.GetString(), item.name.GetStringLength());
                ReadyDuty duty;
                if (!item.value.IsObject() || !row.cast.role(name))
                {
                    problems.push_back(where + ": the duty of " + name + " is no object or belongs to no role");
                    continue;
                }
                report_unknown_keys(item.value,
                                    {"answers", "fire", "answer", "verb", "place", "fallback", "purposes", "needs",
                                     "otherwise", "arrives"},
                                    where + " " + name, problems);
                if (!flag(item.value, "answers", duty.answers))
                    problems.push_back(where + " " + name + ": answers is missing");
                text(item.value, "fire", duty.fire);
                text(item.value, "answer", duty.answer);
                if (!way_to_fire(duty.fire))
                    problems.push_back(where + " " + name + ": " + duty.fire + " is no way to fire");
                if (!duty.fire.empty() && duty.answer.empty() && row.when.empty())
                    problems.push_back(where + " " + name + ": fire needs when, else it would never end");
                text(item.value, "verb", duty.verb);
                text(item.value, "place", duty.place);
                text(item.value, "fallback", duty.fallback);
                text(item.value, "otherwise", duty.otherwise);
                duty.purposes = texts(item.value, "purposes");
                if (const Json* const needs = member(item.value, "needs"))
                    read_tests(*needs, duty.needs, where + " " + name + " needs", problems);
                if (real(item.value, "arrives", duty.arrives) && (duty.arrives < 0 || duty.arrives > 1))
                    problems.push_back(where + " " + name + ": arrives is not from 0 to 1");
                if (!duty.otherwise.empty() && !row.cast.role(duty.otherwise))
                    problems.push_back(where + " " + name + ": otherwise names no role of the row");
                if (duty.answer.empty() && !(duty.verb.empty() && duty.needs.empty() && duty.otherwise.empty()))
                    problems.push_back(where + " " + name + ": it does something but names no answer");
                row.duties.insert_or_assign(name, std::move(duty));
            }
        for (const PlanRole& role : row.cast.roles)
            if (row.duties.find(role.name) == row.duties.end())
                problems.push_back(where + ": the role " + role.name + " has no duty");
        out.push_back(std::move(row));
    }
}

std::vector<int> size_roles(const PlanTemplate& plan, int men)
{
    const std::size_t count = plan.roles.size();
    std::vector<bool> staffed(count, false);
    double weights = 0;
    int wanted = 0, least = 0;
    for (std::size_t i = 0; i < count; ++i)
        if (!plan.roles[i].optional && plan.roles[i].asks.empty())
        {
            staffed[i] = true;
            weights += plan.roles[i].weight;
            wanted += plan.roles[i].wanted;
            least += plan.roles[i].least;
        }
    if (men < 1 || count == 0 || men < least)
        return {};
    // An extra element is only worth it when its own share of the men can do something.
    for (std::size_t i = 0; i < count; ++i)
    {
        const PlanRole& role = plan.roles[i];
        if (!role.optional || !role.asks.empty())
            continue;
        const double share = men * role.weight / (weights + role.weight);
        if (share >= std::max(1, role.wanted) && men >= wanted + role.wanted)
        {
            staffed[i] = true;
            weights += role.weight;
            wanted += role.wanted;
        }
    }
    std::vector<int> out(count, 0);
    int left = men;
    const bool full = men >= wanted;
    for (std::size_t i = 0; i < count; ++i)
        if (staffed[i])
        {
            out[i] = full ? plan.roles[i].wanted : plan.roles[i].least;
            left -= out[i];
        }
    for (; left > 0; --left)
    {
        std::size_t best = count;
        double behind = 0;
        for (std::size_t i = 0; i < count; ++i)
        {
            if (!staffed[i])
                continue;
            const double missing = men * plan.roles[i].weight / weights - out[i];
            if (best == count || missing > behind)
            {
                best = i;
                behind = missing;
            }
        }
        if (best == count)
            return {};
        ++out[best];
    }
    return out;
}

void PlanMemory::failed(std::string_view plan, double now)
{
    Entry& entry = failed_[std::string(plan)];
    entry.weight = 1;
    entry.at = now;
}

void PlanMemory::used(std::string_view plan)
{
    last_ = std::string(plan);
}

void PlanMemory::clear()
{
    failed_.clear();
    last_.clear();
}

double PlanMemory::penalty(const PlanSettings& set, std::string_view plan, double now) const
{
    double sum = plan == last_ ? set.repeat_penalty : 0.0;
    const auto found = failed_.find(plan);
    if (found != failed_.end())
        sum += set.fail_memory * found->second.weight * clamp01(1 - (now - found->second.at) / set.fail_fade);
    return sum;
}

bool score_plan(const PlanSettings& set, const PlanTemplate& plan, const PlanQuestion& ask, const PlanMemory& memory,
                double& utility)
{
    if (!ask.facts || !plan.trigger.empty() || !plan.in_state(ask.state) || !passes(plan.needs, *ask.facts) ||
        size_roles(plan, ask.men).empty())
        return false;
    // Only what is too difficult for this leader is out of reach; the simple drills always stay.
    if (plan.complexity > ask.skill)
        return false;
    double sum = 0, weights = 0;
    for (const PlanWeight& line : plan.weights)
    {
        // What nobody knows speaks neither for the plan nor against it.
        const auto known = ask.facts->find(line.feature);
        if (known == ask.facts->end())
            continue;
        const double value = clamp01(known->second);
        sum += line.weight * (line.inverted ? 1 - value : value);
        weights += line.weight;
    }
    // How this squad likes to fight and what it learned scale what speaks for the plan, not what speaks against it.
    double liking = ask.learned ? ask.learned(plan.id) : 1.0;
    if (ask.tuning)
        for (const auto& [key, share] : plan.styles)
            liking *= 1 + share * (ask.tuning(key) - 1);
    const double seconds = plan.seconds();
    utility = (weights > 0 ? sum / weights : 0.0) * std::max(0.0, liking) + plan.base + plan.push * ask.aggression -
              set.risk_weight * plan.risk * (1 - ask.aggression * set.risk_aggression) -
              set.time_weight * seconds / (seconds + set.time_scale);
    if (ask.extra)
        utility += fact(*ask.extra, plan.id);
    if (plan.id == ask.running)
        utility += set.switch_margin * ask.commitment * (1 + clamp01(ask.progress));
    else
        utility -= memory.penalty(set, plan.id, ask.now);
    return true;
}

std::vector<PlanScore> rank_plans(const PlanSettings& set, const PlanQuestion& ask, const PlanMemory& memory)
{
    std::vector<PlanScore> out;
    for (const PlanTemplate& plan : set.plans)
    {
        PlanScore score{&plan, 0};
        if (score_plan(set, plan, ask, memory, score.utility))
            out.push_back(score);
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const PlanScore& a, const PlanScore& b) { return a.utility > b.utility; });
    return out;
}

const PlanTemplate* choose_plan(const PlanSettings& set, const PlanQuestion& ask, const PlanMemory& memory,
                                Random& dice)
{
    const std::vector<PlanScore> ranked = rank_plans(set, ask, memory);
    const PlanTemplate* best = nullptr;
    double highest = 0;
    for (const PlanScore& score : ranked)
    {
        if (score.utility < ranked.front().utility - set.pick_window)
            break;
        const double value = score.utility + dice.range(-set.unpredictability, set.unpredictability);
        if (!best || value > highest)
        {
            best = score.plan;
            highest = value;
        }
    }
    return best;
}

std::string_view find_failure(const PlanSettings& set, const StepWatch& watch)
{
    if (watch.leader_down)
        return "leader_down";
    if (watch.morale_broke)
        return "morale";
    if (watch.losses > set.loss_share)
        return "losses";
    if (watch.surprised > 0)
        return "surprised";
    if (watch.base_silent > set.base_lost)
        return "base_lost";
    if (watch.pinned > set.pinned)
        return "pinned";
    if (watch.cover_spoiled)
        return "cover_spoiled";
    if (watch.route_blocked)
        return "route_blocked";
    if (watch.helper_lost)
        return "helper_lost";
    if (watch.ammo < set.low_ammo)
        return "low_ammo";
    if (watch.displaced > set.displaced)
        return "displaced";
    if (watch.contact_lost > set.contact_lost)
        return "contact_lost";
    if (watch.quiet > set.too_quiet)
        return "too_quiet";
    if (watch.expected > 0 && watch.elapsed > watch.expected * (1 + set.late_margin))
        return "late";
    return {};
}
} // namespace npci
