#include "ordnance_core.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace npci
{
namespace
{
bool holds(const std::vector<std::string>& list, std::string_view name)
{
    return std::find(list.begin(), list.end(), name) != list.end();
}

void number(const Json& object, const char* name, double& out, const std::string& where, Problems& problems)
{
    if (!real(object, name, out) || !std::isfinite(out) || out < 0)
        problems.push_back(where + ": " + name + " has to be a number of 0 or more");
}

const Json* rows_of(const Json& root, const char* name, Problems& problems)
{
    const Json* const rows = member(root, name);
    if (rows && rows->IsArray() && !rows->Empty())
        return rows;
    problems.push_back(std::string(name) + " has to be a list with at least 1 row");
    return nullptr;
}

void read_kind(const Json& row, OrdnanceSettings& out, Problems& problems)
{
    OrdnanceKind kind;
    if (!text(row, "id", kind.id) || kind.id.empty())
    {
        problems.push_back("a row of kinds has no id");
        return;
    }
    const std::string where = "kinds " + kind.id;
    text(row, "weapon", kind.weapon);
    text(row, "projectile", kind.projectile);
    text(row, "task", kind.task);
    text(row, "ability", kind.ability);
    text(row, "event", kind.event);
    text(row, "zone", kind.zone);
    text(row, "out_task", kind.out_task);
    kind.does = texts(row, "does");
    number(row, "safe_distance", kind.safe_distance, where, problems);
    number(row, "radius", kind.radius, where, problems);
    number(row, "seconds", kind.seconds, where, problems);
    if (member(row, "cone"))
        number(row, "cone", kind.cone, where, problems);
    if (kind.weapon.empty() && !kind.out_task.empty())
        problems.push_back(where + ": out_task is for what is thrown");
    if (kind.weapon.empty() == kind.task.empty())
        problems.push_back(where + ": needs either a weapon or a task");
    if (kind.weapon.empty() != kind.projectile.empty())
        problems.push_back(where + ": weapon and projectile belong together");
    if (kind.does.empty())
        problems.push_back(where + ": does names no effect");
    if (std::any_of(out.kinds.begin(), out.kinds.end(), [&](const OrdnanceKind& other) { return other.id == kind.id; }))
        problems.push_back(where + " is there twice");
    report_unknown_keys(row,
                        {"id", "weapon", "projectile", "task", "ability", "does", "safe_distance", "radius", "seconds",
                         "event", "zone", "cone", "out_task"},
                        where, problems);
    out.kinds.push_back(std::move(kind));
}

void read_purpose(const Json& row, OrdnanceSettings& out, Problems& problems)
{
    OrdnancePurpose purpose;
    if (!text(row, "id", purpose.id) || purpose.id.empty())
    {
        problems.push_back("a row of purposes has no id");
        return;
    }
    const std::string where = "purposes " + purpose.id;
    purpose.effects = texts(row, "effects");
    number(row, "pause_s", purpose.pause, where, problems);
    if (member(row, "most"))
    {
        double most = 0;
        number(row, "most", most, where, problems);
        purpose.most = static_cast<int>(most);
    }
    std::string bank = "blocked";
    text(row, "bank", bank);
    if (bank == "first")
        purpose.bank = spatial::Banking::first;
    else if (bank == "only")
        purpose.bank = spatial::Banking::only;
    else if (bank != "blocked")
        problems.push_back(where + ": bank is blocked, first or only");
    for (const std::string& effect : purpose.effects)
        if (std::none_of(out.kinds.begin(), out.kinds.end(),
                         [&](const OrdnanceKind& kind) { return holds(kind.does, effect); }))
            problems.push_back(where + ": no kind does " + effect);
    if (purpose.effects.empty())
        problems.push_back(where + ": effects is empty");
    if (std::any_of(out.purposes.begin(), out.purposes.end(),
                    [&](const OrdnancePurpose& other) { return other.id == purpose.id; }))
        problems.push_back(where + " is there twice");
    report_unknown_keys(row, {"id", "effects", "pause_s", "bank", "most"}, where, problems);
    out.purposes.push_back(std::move(purpose));
}
} // namespace

bool read_ordnance_settings(const std::string& text_in, OrdnanceSettings& out, Problems& problems)
{
    const std::size_t before = problems.size();
    rapidjson::Document root;
    std::string error;
    if (!parse_json(text_in, root, error))
    {
        problems.push_back(error);
        return false;
    }
    if (!root.IsObject())
    {
        problems.push_back("the file has to hold an object");
        return false;
    }
    std::string format;
    if (!text(root, "format", format) || format != "npc-intellect-ordnance-v1")
        problems.push_back("format has to be npc-intellect-ordnance-v1");
    OrdnanceSettings made;
    if (const Json* const rows = rows_of(root, "kinds", problems))
        for (const Json& row : rows->GetArray())
            read_kind(row, made, problems);
    if (const Json* const rows = rows_of(root, "purposes", problems))
        for (const Json& row : rows->GetArray())
            read_purpose(row, made, problems);
    number(root, "hand_s", made.hand_seconds, "ordnance", problems);
    if (const Json* const ahead = member(root, "ahead"); ahead && ahead->IsObject())
    {
        number(*ahead, "answer_s", made.answer_seconds, "ahead", problems);
        number(*ahead, "answer_moved", made.answer_moved, "ahead", problems);
        number(*ahead, "forget_s", made.forget_seconds, "ahead", problems);
        number(*ahead, "look_s", made.look_seconds, "ahead", problems);
        made.prepared = texts(*ahead, "purposes");
        for (const std::string& name : made.prepared)
            if (std::none_of(made.purposes.begin(), made.purposes.end(),
                             [&](const OrdnancePurpose& purpose) { return purpose.id == name; }))
                problems.push_back("ahead: there is no purpose " + name);
        report_unknown_keys(*ahead, {"answer_s", "answer_moved", "forget_s", "look_s", "purposes"}, "ahead",
                            problems);
    }
    else
        problems.push_back("ahead is missing");
    if (const Json* const supply = member(root, "supply"); supply && supply->IsObject())
    {
        const Json* const man = member(*supply, "man");
        if (man && man->IsArray() && man->Size() == 2 && (*man)[0].IsInt() && (*man)[1].IsInt() &&
            (*man)[0].GetInt() >= 0 && (*man)[1].GetInt() >= (*man)[0].GetInt())
        {
            made.supply.least = (*man)[0].GetInt();
            made.supply.most = (*man)[1].GetInt();
        }
        else if (man)
            problems.push_back("supply: man has to be 2 whole numbers, the lower one first");
        number(*supply, "pause_man_s", made.supply.pause_man, "supply", problems);
        number(*supply, "pause_squad_s", made.supply.pause_squad, "supply", problems);
        report_unknown_keys(*supply, {"man", "pause_man_s", "pause_squad_s"}, "supply", problems);
    }
    report_unknown_keys(root, {"format", "kinds", "purposes", "hand_s", "ahead", "supply"}, "ordnance", problems);
    if (problems.size() != before)
        return false;
    out = std::move(made);
    return true;
}

OrdnanceCore::OrdnanceCore(Kernel& kernel, OrdnancePorts ports)
    : kernel_(&kernel), ports_(std::move(ports)), alive_(std::make_shared<int>(0))
{
}

OrdnanceCore::~OrdnanceCore() = default;

void OrdnanceCore::configure(OrdnanceSettings settings)
{
    settings_ = std::move(settings);
    answers_.clear();
    // What flies was made by the old rows. A kind that is gone says nothing when it lands.
}

void OrdnanceCore::clear()
{
    answers_.clear();
    used_.clear();
    times_.clear();
    last_.clear();
    supply_.clear();
    flying_.clear();
}

const OrdnanceKind* OrdnanceCore::kind_of(std::string_view id) const
{
    const auto at = std::find_if(settings_.kinds.begin(), settings_.kinds.end(),
                                 [&](const OrdnanceKind& kind) { return kind.id == id; });
    return at == settings_.kinds.end() ? nullptr : &*at;
}

const OrdnancePurpose* OrdnanceCore::purpose_of(std::string_view id) const
{
    const auto at = std::find_if(settings_.purposes.begin(), settings_.purposes.end(),
                                 [&](const OrdnancePurpose& purpose) { return purpose.id == id; });
    return at == settings_.purposes.end() ? nullptr : &*at;
}

bool OrdnanceCore::usable(Handle npc, const OrdnanceKind& kind) const
{
    if (!kind.ability.empty() && !ports_.able(npc, kind.ability))
        return false;
    if (!kind.out_task.empty() && !ports_.can_run(kind.out_task))
        return false;
    return kind.weapon.empty() ? ports_.can_run(kind.task)
                               : ports_.loaded(kind.weapon) && ports_.projectile(kind.projectile);
}

std::vector<std::string> OrdnanceCore::kinds(Handle npc) const
{
    std::vector<std::string> out;
    for (const OrdnanceKind& kind : settings_.kinds)
        if (usable(npc, kind))
            out.push_back(kind.id);
    return out;
}

// By effect, and before that whatever his role prefers.
std::vector<std::string> OrdnanceCore::fitting(Handle npc, const OrdnancePurpose& purpose) const
{
    std::vector<const OrdnanceKind*> found;
    for (const std::string& effect : purpose.effects)
        for (const OrdnanceKind& kind : settings_.kinds)
            if (holds(kind.does, effect) && std::find(found.begin(), found.end(), &kind) == found.end() &&
                usable(npc, kind))
                found.push_back(&kind);
    const std::vector<std::string> likes = ports_.preferred(npc);
    const auto place = [&](const OrdnanceKind* kind) {
        return std::find(likes.begin(), likes.end(), kind->weapon) - likes.begin();
    };
    std::stable_sort(found.begin(), found.end(),
                     [&](const OrdnanceKind* a, const OrdnanceKind* b) { return place(a) < place(b); });
    std::vector<std::string> out;
    for (const OrdnanceKind* const kind : found)
        out.push_back(kind->id);
    return out;
}

bool OrdnanceCore::fits(const OrdnanceUse& use, const OrdnanceKind& kind, const Vec3& feet, const Vec3& hand,
                        spatial::Throw& out) const
{
    if (kind.weapon.empty())
        return distance(feet, use.at) <= kind.radius;
    ThrowWish wish;
    wish.thrower = use.npc;
    wish.hand = hand;
    wish.target = use.at;
    wish.projectile = kind.projectile;
    wish.toss = true;
    if (const OrdnancePurpose* const purpose = purpose_of(use.purpose))
        wish.bank = purpose->bank;
    const bool harms = kind.safe_distance > 0;
    if (harms)
        wish.friends = ports_.friends(use.npc, 0);
    out = ports_.solve(wish);
    if (!out.found || !harms)
        return out.found;
    // The time to the burst says where everybody will be then.
    wish.friends = ports_.friends(use.npc, static_cast<float>(settings_.hand_seconds) + out.burst_seconds);
    out = ports_.solve(wish);
    return out.found && std::none_of(wish.friends.begin(), wish.friends.end(), [&](const spatial::Friend& one) {
               return distance(one.position, out.burst) < kind.safe_distance;
           });
}

std::pair<bool, std::uint64_t> OrdnanceCore::who_waits(Handle npc) const
{
    const SquadId squad = ports_.squad_of(npc);
    return squad != kNoSquad ? std::pair<bool, std::uint64_t>{true, squad}
                             : std::pair<bool, std::uint64_t>{false, npc};
}

int OrdnanceCore::supply(Handle npc) const
{
    if (settings_.supply.most < 0)
        return -1;
    const auto [at, added] = supply_.try_emplace(npc, 0);
    if (added)
    {
        const int drawn = settings_.supply.least +
                          static_cast<int>(kernel_->stream("ordnance").index(static_cast<std::size_t>(
                              settings_.supply.most - settings_.supply.least + 1)));
        at->second = std::max(0, static_cast<int>(std::lround(drawn * (ports_.load ? ports_.load(npc) : 1.0))));
    }
    return at->second;
}

void OrdnanceCore::set_supply(Handle npc, int grenades)
{
    supply_[npc] = std::max(0, grenades);
}

std::string OrdnanceCore::withheld(Handle npc) const
{
    if (std::any_of(flying_.begin(), flying_.end(), [&](const Flying& one) { return one.npc == npc; }))
        return "his last one has not gone off yet";
    if (ports_.rate(npc) <= 0)
        return "he throws nothing";
    if (supply(npc) == 0)
        return "he has no grenade left";
    const auto waits = [&](const std::pair<bool, std::uint64_t>& who, double pause) {
        const auto last = last_.find(who);
        return last != last_.end() && kernel_->now() - last->second < pause;
    };
    if (waits({false, npc}, settings_.supply.pause_man))
        return "he threw one a moment ago";
    if (const auto squad = who_waits(npc); squad.first && waits(squad, settings_.supply.pause_squad))
        return "his squad threw one a moment ago";
    return {};
}

std::string OrdnanceCore::refusal(Handle npc, const std::string& name) const
{
    const OrdnancePurpose* const purpose = purpose_of(name);
    if (!purpose)
        return "ordnance.json has no purpose " + name;
    const bool thrown = std::any_of(settings_.kinds.begin(), settings_.kinds.end(), [&](const OrdnanceKind& kind) {
        return !kind.weapon.empty() && std::any_of(purpose->effects.begin(), purpose->effects.end(),
                                                   [&](const std::string& effect) { return holds(kind.does, effect); });
    });
    if (std::string why = thrown ? withheld(npc) : std::string(); !why.empty())
        return why;
    const double rate = ports_.rate(npc);
    if (rate <= 0)
        return "he throws nothing";
    const auto key = std::make_pair(who_waits(npc), name);
    const auto last = used_.find(key);
    if (last != used_.end() && kernel_->now() - last->second < purpose->pause / rate)
        return "the pause for " + name + " is not over";
    const auto times = times_.find(key);
    if (purpose->most > 0 && times != times_.end() && times->second >= purpose->most)
        return "the squad did that often enough";
    return {};
}

bool OrdnanceCore::ready(Handle npc, const std::string& purpose, std::string& why) const
{
    why = purpose.empty() ? withheld(npc) : refusal(npc, purpose);
    return why.empty();
}

void OrdnanceCore::spend(Handle npc)
{
    if (const int left = supply(npc); left > 0)
        supply_[npc] = left - 1;
    last_[{false, npc}] = kernel_->now();
    last_[who_waits(npc)] = kernel_->now();
}

bool OrdnanceCore::fresh(const Answer& answer, const Vec3& feet, const Vec3& at, double age) const
{
    return answer.known && kernel_->now() - answer.made <= age &&
           distance(answer.from, feet) <= settings_.answer_moved && distance(answer.at, at) <= settings_.answer_moved;
}

OrdnanceCore::Answer& OrdnanceCore::note(const OrdnanceUse& use) const
{
    const auto [at, added] = answers_.try_emplace({use.npc, use.purpose, use.target});
    if (added)
        at->second.asked = at->second.foreseen = -settings_.forget_seconds;
    at->second.use = use;
    return at->second;
}

void OrdnanceCore::prepare(const OrdnanceUse& use) const
{
    // While he may not throw there is nothing to work out.
    if (!refusal(use.npc, use.purpose).empty())
        return;
    note(use).foreseen = kernel_->now();
    start_work(true);
}

bool OrdnanceCore::can(const OrdnanceUse& use, std::string& kind) const
{
    Vec3 feet, hand;
    if (!refusal(use.npc, use.purpose).empty() || !ports_.place(use.npc, feet, hand))
        return false;
    Answer& answer = note(use);
    answer.asked = kernel_->now();
    start_work(false);
    if (!fresh(answer, feet, use.at, settings_.answer_seconds) || answer.kind.empty())
        return false;
    kind = answer.kind;
    return true;
}

void OrdnanceCore::start_work(bool ahead) const
{
    bool& running = ahead ? ahead_job_ : asked_job_;
    if (running)
        return;
    running = true;
    Item item;
    item.idle = ahead;
    kernel_->add_job(
        "ordnance", 0,
        [this, ahead, alive = std::weak_ptr<int>(alive_)] {
            if (alive.expired())
                return true;
            if (!work_step(ahead))
                return false;
            (ahead ? ahead_job_ : asked_job_) = false;
            return true;
        },
        item);
}

// 1 kind for 1 answer. True when every answer is good for a while.
bool OrdnanceCore::work_step(bool ahead) const
{
    const double now = kernel_->now();
    Answer* next = nullptr;
    Vec3 feet, hand;
    for (auto at = answers_.begin(); at != answers_.end();)
    {
        Answer& answer = at->second;
        Vec3 his_feet, his_hand;
        const bool asked = now - answer.asked < settings_.forget_seconds;
        if ((!asked && now - answer.foreseen >= settings_.forget_seconds) ||
            !ports_.place(answer.use.npc, his_feet, his_hand))
        {
            at = answers_.erase(at);
            continue;
        }
        ++at;
        if (!asked && !ahead)
            continue;
        // Renewed at half its life, so a question in between never finds an old one.
        if (!answer.working && fresh(answer, his_feet, answer.use.at, settings_.answer_seconds / 2))
            continue;
        // What was begun is finished first, then the oldest.
        if (!next || (answer.working && !next->working) ||
            (answer.working == next->working && answer.made < next->made))
        {
            next = &answer;
            feet = his_feet;
            hand = his_hand;
        }
    }
    if (!next)
        return true;
    if (!next->working)
    {
        next->working = true;
        next->left = fitting(next->use.npc, *purpose_of(next->use.purpose));
        next->work_from = feet;
        next->work_at = next->use.at;
    }
    std::string found;
    if (!next->left.empty())
    {
        const std::string id = next->left.front();
        next->left.erase(next->left.begin());
        OrdnanceUse use = next->use;
        use.at = next->work_at;
        spatial::Throw thrown;
        if (const OrdnanceKind* const kind = kind_of(id); kind && fits(use, *kind, feet, hand, thrown))
            found = id;
        else if (!next->left.empty())
            return false;
    }
    next->working = false;
    next->known = true;
    next->made = now;
    next->from = next->work_from;
    next->at = next->work_at;
    next->kind = std::move(found);
    return false;
}

Event OrdnanceCore::told(std::string_view kind, Handle npc, const Vec3& at) const
{
    Event out;
    out.kind = std::string(kind);
    out.time = kernel_->now();
    out.source = npc;
    out.squad = ports_.squad_of(npc);
    out.at(at);
    return out;
}

bool OrdnanceCore::use(const OrdnanceUse& use, std::string& error)
{
    error = refusal(use.npc, use.purpose);
    if (!error.empty())
        return false;
    Vec3 feet, hand;
    if (!ports_.place(use.npc, feet, hand))
    {
        error = "he is dead or gone";
        return false;
    }
    std::vector<std::string> order = fitting(use.npc, *purpose_of(use.purpose));
    // What was found before goes first. It is worked out again: people moved since.
    if (const auto known = answers_.find({use.npc, use.purpose, use.target});
        known != answers_.end() && fresh(known->second, feet, use.at, settings_.answer_seconds))
        if (const auto at = std::find(order.begin(), order.end(), known->second.kind); at != order.end())
            std::rotate(order.begin(), at, at + 1);
    const OrdnanceKind* kind = nullptr;
    spatial::Throw thrown;
    for (const std::string& id : order)
        if (const OrdnanceKind* const one = kind_of(id); fits(use, *one, feet, hand, thrown))
        {
            kind = one;
            break;
        }
    if (!kind)
    {
        error = order.empty() ? "he has nothing for " + use.purpose : "no safe way to use it there";
        if (!order.empty() && !thrown.reason.empty())
            error += ", the last one: " + thrown.reason;
        return false;
    }

    Flying flying;
    flying.npc = use.npc;
    flying.kind = kind->id;
    flying.purpose = use.purpose;
    if (kind->weapon.empty())
    {
        if (!ports_.trigger(use.npc, *kind, use.at))
        {
            error = "the task " + kind->task + " did not run";
            return false;
        }
        flying.lands = feet;
        flying.toward = use.at;
        begins(flying);
    }
    else
    {
        const Handle weapon = ports_.give(use.npc, kind->weapon);
        if (weapon == kNoHandle)
        {
            error = "he was not given a " + kind->weapon;
            return false;
        }
        if (!ports_.toss(use.npc, thrown.aim, weapon))
        {
            error = "the game does not let him throw there";
            return false;
        }
        flying.lands = thrown.burst;
        flying.flight = thrown.burst_seconds;
        flying.bursts = kernel_->now() + settings_.hand_seconds + thrown.burst_seconds;
        Event event = told("ordnance.thrown", use.npc, flying.lands);
        event.subject = use.target;
        event.set("kind", std::string_view(kind->id));
        event.set("purpose", std::string_view(use.purpose));
        event.set("seconds", flying.bursts - kernel_->now());
        kernel_->publish(std::move(event));
        flying_.push_back(std::move(flying));
        spend(use.npc);
    }
    used_[{who_waits(use.npc), use.purpose}] = kernel_->now();
    ++times_[{who_waits(use.npc), use.purpose}];
    return true;
}

bool OrdnanceCore::throwing(Handle npc, double& burst_seconds) const
{
    for (const Flying& one : flying_)
        if (one.npc == npc && !one.out)
        {
            burst_seconds = one.flight;
            return true;
        }
    return false;
}

void OrdnanceCore::left_hand(Handle npc, const Vec3* lands)
{
    // One nobody here asked for, the game's own idea or an order's, comes out of the same pocket.
    if (lands && std::none_of(flying_.begin(), flying_.end(), [&](const Flying& one) { return one.npc == npc; }))
        spend(npc);
    // He throws 1 at a time, and is told of twice: by his own throw and by the grenade that appears.
    for (Flying& one : flying_)
        if (one.npc == npc)
        {
            if (!one.out)
            {
                one.bursts = kernel_->now() + one.flight;
                if (const OrdnanceKind* const kind = kind_of(one.kind); kind && !kind->out_task.empty() && ports_.left)
                    ports_.left(npc, *kind, lands ? *lands : one.lands);
            }
            one.out = true;
            // A later grenade of his own is not this one.
            if (lands && !one.placed)
                one.lands = *lands;
            one.placed = one.placed || lands;
        }
}

void OrdnanceCore::held_back(Handle npc)
{
    const auto at = std::find_if(flying_.begin(), flying_.end(),
                                 [&](const Flying& one) { return one.npc == npc && !one.out; });
    if (at == flying_.end())
        return;
    Event event = told("ordnance.held_back", npc, at->lands);
    event.set("kind", std::string_view(at->kind));
    event.set("purpose", std::string_view(at->purpose));
    // He still has it. The pauses run all the same.
    if (const auto his = supply_.find(npc); his != supply_.end())
        ++his->second;
    if (const auto times = times_.find({who_waits(npc), at->purpose}); times != times_.end() && times->second > 0)
        --times->second;
    flying_.erase(at);
    kernel_->publish(std::move(event));
}

void OrdnanceCore::gone(Handle npc)
{
    for (auto at = answers_.begin(); at != answers_.end();)
        at = std::get<0>(at->first) == npc ? answers_.erase(at) : std::next(at);
    const auto first_of = [&](std::uint64_t who) {
        return used_.lower_bound(std::make_pair(std::make_pair(false, who), std::string()));
    };
    used_.erase(first_of(npc), first_of(std::uint64_t{npc} + 1));
    times_.erase(times_.lower_bound({{false, npc}, std::string()}),
                 times_.lower_bound({{false, std::uint64_t{npc} + 1}, std::string()}));
    last_.erase({false, npc});
    // Out of the hand of a dead man it still goes off.
    held_back(npc);
    supply_.erase(npc);
}

// The effect starts.
void OrdnanceCore::begins(const Flying& flying)
{
    const OrdnanceKind* const kind = kind_of(flying.kind);
    if (!kind)
        return;
    const double now = kernel_->now();
    if (!kind->zone.empty())
    {
        spatial::Zone zone;
        zone.id = "ordnance." + std::to_string(flying.npc) + "." + kind->id;
        zone.kind = kind->zone;
        zone.source = flying.npc;
        zone.centre = flying.lands;
        zone.outer_radius = static_cast<float>(kind->radius);
        zone.lasting = true;
        zone.blocks_sight = true;
        zone.starts = now;
        zone.ends = now + kind->seconds;
        ports_.zone(zone);
    }
    const auto publish = [&](std::string_view name) {
        Event event = told(name, flying.npc, flying.lands);
        event.set("kind", std::string_view(kind->id));
        event.set("purpose", std::string_view(flying.purpose));
        event.set("effect", std::string_view(kind->does.front()));
        event.set("radius", kind->radius);
        event.set("seconds", kind->seconds);
        if (const Vec3 toward = flying.toward - flying.lands; kind->cone > 0 && length(toward) > 0)
        {
            const Vec3 way = toward * (1 / length(toward));
            event.set("cone", kind->cone);
            event.set("dir_x", static_cast<double>(way.x)).set("dir_y", static_cast<double>(way.y));
            event.set("dir_z", static_cast<double>(way.z));
        }
        kernel_->publish(std::move(event));
    };
    if (!kind->weapon.empty())
        publish("ordnance.burst");
    if (!kind->event.empty())
        publish(kind->event);
}

void OrdnanceCore::tick(double now)
{
    std::vector<Flying> due;
    for (auto at = flying_.begin(); at != flying_.end();)
    {
        // Until it leaves his hand nothing goes off: actuation tells for certain when it does, or that it never will.
        if (!at->out || now < at->bursts)
        {
            ++at;
            continue;
        }
        due.push_back(std::move(*at));
        at = flying_.erase(at);
    }
    for (const Flying& one : due)
        begins(one);
}
} // namespace npci
