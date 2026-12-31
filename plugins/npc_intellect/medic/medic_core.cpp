#include "medic_core.hpp"
#include "../repertoire/clip_facts.hpp"

#include <algorithm>
#include <cmath>
#include <tuple>

namespace npci
{
namespace
{
constexpr const char* kSubject = "subject";
constexpr const char* kCover = "cover"; // the 1 kind of place that is no row of world.json
constexpr std::string_view kMark = "mark.";
constexpr double kNever = std::numeric_limits<double>::infinity();
constexpr double kDegrees = 57.295779513082320876;

double yaw_of(const Vec3& way)
{
    return std::atan2(static_cast<double>(way.y), static_cast<double>(way.x)) * kDegrees;
}

Vec3 turned(const Vec3& way, double yaw)
{
    const double c = std::cos(yaw / kDegrees), s = std::sin(yaw / kDegrees);
    return {static_cast<float>(way.x * c - way.y * s), static_cast<float>(way.x * s + way.y * c), way.z};
}

double length_of(const std::vector<Vec3>& way)
{
    double out = 0;
    for (std::size_t i = 1; i < way.size(); ++i)
        out += static_cast<double>(distance_2d(way[i - 1], way[i]));
    return out;
}

bool named(const std::vector<std::string>& names, const ClipMoment& moment)
{
    return std::any_of(names.begin(), names.end(),
                       [&](const std::string& name) { return name == moment.name || name == moment.options; });
}

bool within(const FactRange& range, double value)
{
    return value >= range.low && value <= range.high;
}

std::string clip_key(const std::string& act, const std::string& stage, const std::string& part, const std::string& clip)
{
    return act + '/' + stage + '/' + part + '/' + clip;
}
} // namespace

MedicCore::MedicCore(Kernel& kernel, MedicWorld& world) : kernel_(kernel), world_(world)
{
}

void MedicCore::configure(MedicSettings settings)
{
    // Whoever is in an act is in a row that goes away now.
    release_all();
    settings_ = std::move(settings);
    failed_.clear();
}

void MedicCore::clear()
{
    running_.clear();
    memory_.clear();
    bodies_.clear();
    shown_.clear();
    failed_.clear();
    next_look_ = 0;
}

void MedicCore::release_all()
{
    for (Running& run : running_)
        release(run);
    running_.clear();
}

void MedicCore::gone(Handle who)
{
    memory_.erase(SubjectId(false, who));
    for (std::size_t i = running_.size(); i-- > 0;)
    {
        Running& run = running_[i];
        bool part = false, meant = false;
        for (const auto& [name, held] : run.cast)
            if (held == who)
            {
                part = true;
                const auto playing = run.playing.find(name);
                meant = playing != run.playing.end() && playing->second.row->dies;
            }
        if (!part || meant)
            continue;
        tell(run, "medic.act", "broken");
        release(run);
        running_.erase(running_.begin() + static_cast<std::ptrdiff_t>(i));
    }
}

void MedicCore::tick(double now)
{
    for (std::size_t i = 0; i < running_.size();)
    {
        if (step(running_[i], now))
        {
            ++i;
            continue;
        }
        release(running_[i]);
        running_.erase(running_.begin() + static_cast<std::ptrdiff_t>(i));
        next_look_ = now; // who lies there needs his pose back at once
    }
    if (now < next_look_)
        return;
    next_look_ = now + settings_.look;
    bodies_ = world_.bodies();
    keep_downable(now);
    for (const Subject& subject : look_for_subjects(now))
        seek(subject, now);
}

bool MedicCore::busy(Handle who) const
{
    return running(who) != nullptr;
}

std::string_view MedicCore::act_of(Handle who) const
{
    const Running* const run = running(who);
    return run ? std::string_view(run->act->id) : std::string_view();
}

const MedicCore::Running* MedicCore::running(Handle who) const
{
    if (who == kNoHandle)
        return nullptr;
    for (const Running& run : running_)
        for (const auto& [part, held] : run.cast)
            if (held == who)
                return &run;
    return nullptr;
}

// Where the game refuses it is tried again with every look.
void MedicCore::let_die(Handle who, Memory& memory)
{
    const bool done = world_.set_downable(who, false);
    memory.until = done ? kNever : 0;
    memory.downable = memory.downable && !done;
}

std::vector<MedicCore::Subject> MedicCore::look_for_subjects(double now)
{
    std::vector<Subject> out;
    const auto remember = [&](const Subject& subject, bool disabled) {
        const auto [entry, fresh] = memory_.try_emplace({subject.kind == SubjectKind::body, subject.key});
        Memory& memory = entry->second;
        if (!fresh && memory.kind == subject.kind)
            return;
        if (!fresh && memory.kind == SubjectKind::downed)
        {
            // On his feet again: another time everything is new.
            memory.marks.clear();
            memory.pose.clear();
            memory.fallen = false;
            memory.kept.clear();
            memory.luck.reset();
            memory.downable = false;
        }
        memory.kind = subject.kind;
        memory.since = now;
        memory.next.clear();
        const double low = disabled ? settings_.disabled_low : memory.low;
        const double high = disabled ? settings_.disabled_high : memory.high;
        memory.until = subject.kind == SubjectKind::downed && high > 0
                           ? now + kernel_.stream("medic").range(low, high)
                           : kNever;
    };
    // A squad gives up on who is out of the fight, and it ends with its last man. He still lies there.
    std::vector<Handle> soldiers = world_.soldiers();
    for (const auto& [id, memory] : memory_)
    {
        const auto who = static_cast<Handle>(id.second);
        PersonLook look;
        if (!id.first && std::find(soldiers.begin(), soldiers.end(), who) == soldiers.end() &&
            world_.person(who, look) && (look.downed || look.stood_down))
            soldiers.push_back(who);
    }
    for (const Handle who : soldiers)
    {
        PersonLook look;
        if (!world_.person(who, look) || !look.alive)
            continue;
        Subject subject;
        subject.kind = look.downed       ? SubjectKind::downed
                       : look.stood_down ? SubjectKind::captive
                                         : SubjectKind::soldier;
        subject.key = who;
        subject.actor = who;
        subject.place = look.place;
        subject.yaw = look.yaw;
        subject.team = look.team;
        remember(subject, look.disabled);
        Memory& memory = memory_[{false, who}];
        if (subject.kind == SubjectKind::downed && now >= memory.until)
        {
            let_die(who, memory);
            continue;
        }
        if (look.free || subject.kind != SubjectKind::soldier || running(who))
            out.push_back(subject);
    }
    std::set<std::uint64_t> there;
    for (const BodyLook& body : bodies_)
    {
        Subject subject;
        subject.kind = SubjectKind::body;
        subject.key = body.id;
        subject.actor = body.actor;
        subject.place = body.place;
        subject.yaw = body.yaw;
        subject.team = body.team;
        subject.died = body.died;
        subject.found = body.found;
        there.insert(body.id);
        remember(subject, false);
        out.push_back(subject);
    }
    for (auto it = memory_.begin(); it != memory_.end();)
        it = it->first.first && !there.count(it->first.second) ? memory_.erase(it) : std::next(it);
    return out;
}

void MedicCore::keep_downable(double)
{
    for (const Handle who : world_.soldiers())
    {
        PersonLook look;
        if (!world_.person(who, look) || !look.alive || look.downed || look.stood_down)
            continue;
        Memory& memory = memory_.try_emplace({false, who}).first->second;
        if (!memory.luck)
            memory.luck = kernel_.stream("medic").real();
        const DownRow* fit = nullptr;
        for (const DownRow& row : settings_.downable)
            if (*memory.luck < row.chance && person_fits(row.when, who, look.place))
            {
                fit = &row;
                break;
            }
        if (fit)
        {
            memory.low = fit->low;
            memory.high = fit->high;
        }
        if ((fit != nullptr) != memory.downable && world_.set_downable(who, fit != nullptr))
            memory.downable = fit != nullptr;
    }
}

bool MedicCore::subject_fact(const Subject& subject, std::string_view name, double now, double& out)
{
    const bool body = subject.kind == SubjectKind::body;
    const auto known = memory_.find({body, subject.key});
    if (known == memory_.end())
        return false;
    const Memory& memory = known->second;
    if (name.substr(0, kMark.size()) == kMark)
    {
        out = memory.marks.count(std::string(name.substr(kMark.size()))) ? 1 : 0;
        return true;
    }
    if (name == "since_s")
    {
        out = now - memory.since;
        return true;
    }
    if (name == "left_s")
    {
        out = memory.until - now;
        return subject.kind == SubjectKind::downed;
    }
    if (name == "fallen")
    {
        PersonLook look;
        const bool lies = world_.person(subject.actor, look) && look.lies;
        out = memory.fallen || lies ? 1 : 0;
        return subject.kind == SubjectKind::downed;
    }
    if (body && name == "died_s")
    {
        out = now - subject.died;
        return true;
    }
    if (body && name == "found")
    {
        out = subject.found ? 1 : 0;
        return true;
    }
    return subject.actor != kNoHandle && !body && world_.fact(subject.actor, name, out);
}

bool MedicCore::fits(const std::vector<FactRange>& when, const Subject& subject, double now)
{
    return std::all_of(when.begin(), when.end(), [&](const FactRange& range) {
        double value = 0;
        return subject_fact(subject, range.fact, now, value) && within(range, value);
    });
}

bool MedicCore::person_fits(const std::vector<FactRange>& when, Handle who, const Vec3& subject)
{
    return std::all_of(when.begin(), when.end(), [&](const FactRange& range) {
        double value = 0;
        PersonLook look;
        // How much higher than he the one it is about lies.
        if (range.fact == "above")
            return world_.person(who, look) && within(range, static_cast<double>(subject.z - look.place.z));
        return world_.fact(who, range.fact, value) && within(range, value);
    });
}

void MedicCore::seek(const Subject& subject, double now)
{
    const SubjectId self{subject.kind == SubjectKind::body, subject.key};
    // A body may have no entity, so an act with it is found by whom it is about.
    const auto about = std::find_if(running_.begin(), running_.end(),
                                    [&](const Running& each) { return each.subject == self; });
    const Running* const run = about != running_.end() ? &*about : running(subject.actor);
    if (run && (!run->act->yields || run->subject != self))
        return;
    const double rank = run ? run->act->rank : -kNever;
    Memory& memory = memory_[self];
    Random& random = kernel_.stream("medic");

    std::vector<std::tuple<double, double, const MedicActRow*>> wanted;
    for (const MedicActRow& act : settings_.acts)
    {
        if (act.of != subject.kind || act.rank <= rank || act.weight <= 0)
            continue;
        const auto next = memory.next.find(act.id);
        if ((next != memory.next.end() && now < next->second) || !fits(act.when, subject, now))
            continue;
        // The smallest of these is each act's turn as often as its weight says.
        wanted.emplace_back(-act.rank, -std::log(1 - random.real()) / act.weight, &act);
    }
    std::sort(wanted.begin(), wanted.end());
    std::string kept;
    for (const auto& [order, turn, act] : wanted)
    {
        if (!random.chance(act->chance))
        {
            memory.next[act->id] = now + act->again;
            continue;
        }
        std::map<std::string, Handle> parts;
        // What would stop it at once keeps it from beginning, so that it is not used up.
        if (cast(*act, subject, parts) && !stopped(*act, subject.kind, parts, subject.place) &&
            begin(*act, subject, std::move(parts), now))
        {
            failed_.erase(act->id);
            memory.next[act->id] = now + act->again;
            return;
        }
        memory.next[act->id] = now + settings_.retry;
        kept = act->id;
    }
    if (subject.kind == SubjectKind::downed && !run && !kept.empty())
        tell_kept(subject, memory, kept);
}

// A downed man nobody does anything with says why. Once for each reason.
void MedicCore::tell_kept(const Subject& subject, Memory& memory, const std::string& act)
{
    const std::string& why = failed_[act];
    if (memory.kept == act + why)
        return;
    memory.kept = act + why;
    Event event;
    event.kind = "medic.act";
    event.time = kernel_.now();
    event.source = event.subject = subject.actor;
    event.at(subject.place);
    event.set("act", std::string_view(act)).set("phase", std::string_view("failed"));
    event.set("reason", std::string_view(why));
    kernel_.publish(std::move(event));
}

bool MedicCore::cast(const MedicActRow& act, const Subject& subject, std::map<std::string, Handle>& out)
{
    out[kSubject] = subject.actor;
    if (!can_play(act, kSubject, subject.actor))
    {
        failed_[act.id] = "the one it is about cannot play his clips";
        return false;
    }
    std::vector<Handle> soldiers = world_.soldiers();
    std::vector<Handle> everybody = soldiers;
    for (const Handle who : world_.others())
        if (std::find(soldiers.begin(), soldiers.end(), who) == soldiers.end())
            everybody.push_back(who);
    for (const PartRow& part : act.parts)
    {
        Handle best = kNoHandle;
        double nearest = part.within;
        for (const Handle who : part.from == CastFrom::anybody ? everybody : soldiers)
        {
            PersonLook look;
            const bool taken =
                std::any_of(out.begin(), out.end(), [&](const auto& entry) { return entry.second == who; });
            if (taken || running(who) || !world_.person(who, look) || !look.alive || look.downed || look.stood_down ||
                !look.free)
                continue;
            const double away = static_cast<double>(distance(look.place, subject.place));
            if (away > nearest || (part.from == CastFrom::mate && look.team != subject.team) ||
                (part.from == CastFrom::foe && look.team == subject.team))
                continue;
            if (!part.classes.empty() &&
                std::find(part.classes.begin(), part.classes.end(), look.kind) == part.classes.end())
                continue;
            if ((!part.ability.empty() && !world_.can(who, part.ability)) ||
                !person_fits(part.when, who, subject.place) || !can_play(act, part.id, who))
                continue;
            best = who;
            nearest = away;
        }
        if (best == kNoHandle)
        {
            failed_[act.id] = "nobody near can be the " + part.id;
            return false;
        }
        out[part.id] = best;
    }
    return true;
}

bool MedicCore::can_play(const MedicActRow& act, const std::string& part, Handle who)
{
    for (const MedicStageRow& stage : act.stages)
        for (const ClipRow& row : stage.clips)
        {
            if (row.part == part && (who == kNoHandle || !can_show(row, who)))
                return false;
        }
    return true;
}

bool MedicCore::usable(const ClipRow& row, Handle who, const std::string& clip, bool again, Playing& out)
{
    out = Playing();
    const double begin = again && row.again > 0 ? row.again : row.begin;
    out.begin = begin;
    ClipLook look;
    if (!world_.clip(who, clip, look) || (look.seconds <= 0 && !look.loops))
        return false;
    // Without the events nobody knows whether the clip kills him.
    if (!look.events_known && (!row.cut_before.empty() || (!row.dies && !settings_.deadly.empty())))
        return false;
    if (begin > 0)
    {
        // What came before is not part of what he shows.
        if (look.seconds <= begin)
            return false;
        look.seconds -= begin;
        look.gives_way = std::max(0.0, look.gives_way - begin);
        std::vector<ClipMoment> left;
        for (ClipMoment& moment : look.events)
            if (moment.at >= begin)
            {
                moment.at -= begin;
                left.push_back(std::move(moment));
            }
        look.events = std::move(left);
    }
    double cut = kNever;
    for (const ClipMoment& moment : look.events)
        if (named(row.cut_before, moment) ||
            (!row.dies && !row.hold_death && named(settings_.deadly, moment)))
            cut = std::min(cut, moment.at - settings_.margin);
    if (row.end > 0)
    {
        const double end = row.end - begin;
        // Cut or over before that, it is not the pose the next clip was chosen for.
        if (look.loops || look.seconds < end || cut < end)
            return false;
        out.hands_over = end;
    }
    if (cut < settings_.least || (row.stays && !look.loops) ||
        (row.room && !room_for(who, clip, row.end > 0 ? row.end : begin + look.seconds)))
        return false;
    out.row = &row;
    out.clip = clip;
    // Whoever dies of it sees it through.
    out.own = look.loops ? kNever : !row.dies && row.end <= 0 && look.gives_way > 0 ? look.gives_way : look.seconds;
    out.until = std::min(cut, out.own);
    out.look = std::move(look);
    return true;
}

// A clip that turns him to where it begins carries him that way, seen from how he faces.
bool MedicCore::room_for(Handle who, const std::string& clip, double seconds)
{
    PersonLook look;
    Vec3 offset, way;
    double turn = 0;
    if (!world_.person(who, look) || !world_.carries(who, clip, seconds, way))
        return false;
    world_.begins(who, clip, offset, turn);
    return clip_has_room(
        {look.place, look.yaw - turn, seconds, settings_.way_step, 0},
        [&](double at, Vec3& out) { return world_.carries(who, clip, at, out); },
        [&](const Vec3& from, const Vec3& to) { return world_.clear(from, to); });
}

bool MedicCore::can_show(const ClipRow& row, Handle who)
{
    Playing ignored;
    const auto good = [&](const std::string& clip) { return usable(row, who, clip, false, ignored); };
    return std::any_of(row.clips.begin(), row.clips.end(), good) ||
           std::any_of(row.fallback.begin(), row.fallback.end(), good);
}

// `shown`: what he had of the row already. That comes again only when nothing else of it can be played.
bool MedicCore::draw_clip(const ClipRow& row, Handle who, const std::string& before, std::set<std::string>* shown,
                          bool again, Playing& out)
{
    std::vector<std::string> order = row.clips;
    for (std::size_t i = order.size(); i > 1; --i)
        std::swap(order[i - 1], order[kernel_.stream("medic").index(i)]);
    if (const auto known = std::find(order.begin(), order.end(), before); known != order.end())
        std::iter_swap(order.begin(), known);
    const auto good = [&](const std::string& clip) { return usable(row, who, clip, again, out); };
    if (shown)
    {
        const auto old = std::stable_partition(order.begin(), order.end(),
                                               [&](const std::string& clip) { return !shown->count(clip); });
        const bool fresh = std::any_of(order.begin(), old, good);
        if (!fresh)
        {
            if (!std::any_of(old, order.end(), good))
                return std::any_of(row.fallback.begin(), row.fallback.end(), good);
            shown->clear();
        }
        shown->insert(out.clip);
        return true;
    }
    order.insert(order.end(), row.fallback.begin(), row.fallback.end());
    return std::any_of(order.begin(), order.end(), good);
}

bool MedicCore::begin(const MedicActRow& act, const Subject& subject, std::map<std::string, Handle> cast, double now)
{
    Running run;
    run.act = &act;
    run.subject = {subject.kind == SubjectKind::body, subject.key};
    run.kind = subject.kind;
    run.cast = std::move(cast);
    run.root = subject.place;
    run.yaw = subject.yaw;
    if (!act.place.empty())
    {
        run.has_place = world_.place(act.place, lead(run), subject.place, act.place_within, run.place);
        if (!run.has_place)
        {
            failed_[act.id] = act.place == kCover ? "no cover in reach" : "no place of the kind " + act.place;
            return false;
        }
    }
    // The pose he was in ends only when the act can begin.
    for (std::size_t i = 0; i < running_.size(); ++i)
        if (running_[i].subject == run.subject)
        {
            release(running_[i]);
            running_.erase(running_.begin() + static_cast<std::ptrdiff_t>(i));
            break;
        }
    if (!enter(run, 0, now))
    {
        release(run);
        return false;
    }
    if (run.kind == SubjectKind::downed)
        memory_[run.subject].fallen = true;
    tell(run, "medic.act", "begin");
    running_.push_back(std::move(run));
    return true;
}

Handle MedicCore::lead(const Running& run) const
{
    for (const PartRow& part : run.act->parts)
        if (const auto held = run.cast.find(part.id); held != run.cast.end())
            return held->second;
    return run.cast.at(kSubject);
}

bool MedicCore::where(const Running& run, const std::string& part, Vec3& out, double& yaw)
{
    if (part == kSubject && run.kind == SubjectKind::body)
    {
        for (const BodyLook& body : bodies_)
            if (body.id == run.subject.second)
            {
                out = body.place;
                yaw = body.yaw;
                return true;
            }
        return false;
    }
    PersonLook look;
    if (!world_.person(run.cast.at(part), look))
        return false;
    out = look.place;
    yaw = look.yaw;
    return true;
}

bool MedicCore::enter(Running& run, std::size_t index, double now)
{
    const MedicStageRow& stage = run.act->stages[index];
    run.pulled = run.pulled && run.stage == index;
    run.stage = index;
    run.ends = now + stage.timeout;
    std::vector<std::pair<Handle, Vec3>> walks;
    double way = 0;
    for (const GoRow& go : stage.go)
    {
        const Handle who = run.cast.at(go.part);
        Vec3 from, to = run.place.position;
        double yaw = 0;
        if (!where(run, go.part, from, yaw) || (!go.to_place && !where(run, kSubject, to, yaw)))
        {
            failed_[run.act->id] = "somebody is gone";
            return false;
        }
        if (at_goal(from, to, near_enough(go)))
            continue;
        // On his own side of whoever he goes to, and so that he is near enough even where a walk ends early.
        const double short_of = std::max(0.0, near_enough(go) - settings_.arrived);
        to = to + normalized(from - to) * static_cast<float>(short_of);
        way = std::max(way, world_.travel_seconds(who, to));
        walks.emplace_back(who, to);
    }
    run.ends += way;
    for (const auto& [part, who] : run.cast)
        if (part != kSubject || run.kind != SubjectKind::body)
            // A walking man needs his planner.
            world_.own(who, std::any_of(stage.go.begin(), stage.go.end(),
                                        [&, name = part](const GoRow& go) { return go.part == name; })
                                ? 0
                                : kNever);
    if (!stage.clips.empty() && !play(run, stage, now))
        return false;
    for (const auto& [who, to] : walks)
        if (!world_.walk(who, to, run.ends - now))
        {
            failed_[run.act->id] = "somebody cannot be sent there";
            return false;
        }
    return true;
}

bool MedicCore::play(Running& run, const MedicStageRow& stage, double now)
{
    run.playing.clear();
    for (const ClipRow& row : stage.clips)
    {
        const Handle who = run.cast.at(row.part);
        const std::string pose = run.act->id + '/' + stage.id + '/' + row.part;
        const bool person = row.part != kSubject || run.kind != SubjectKind::body;
        std::map<std::string, std::string>& poses = memory_[run.subject].pose;
        Playing playing;
        // A body has no turns to take, and whoever lies there keeps lying the same way.
        const bool varied = !run.act->yields && row.clips.size() > 1 && person;
        if (!draw_clip(row, who, run.act->yields ? poses[pose] : std::string(),
                       varied ? &memory_[{false, who}].shown[pose] : nullptr, run.pulled, playing))
        {
            failed_[run.act->id] = "the " + row.part + " cannot play his clip of " + stage.id;
            return false;
        }
        if (run.act->yields)
            poses[pose] = playing.clip;
        if (person && !row.dies)
            for (const ClipMoment& moment : playing.look.events)
                if (named(settings_.drops, moment) && moment.at <= std::min(playing.until, playing.hands_over))
                    playing.drops = std::min(playing.drops, now + moment.at - settings_.margin);
        if (person && row.lets_go >= 0 && playing.drops == kNever)
            playing.drops = now + row.lets_go;
        run.playing[row.part] = std::move(playing);
    }

    double yaw = 0;
    Vec3 subject = run.root;
    where(run, kSubject, subject, yaw);
    Vec3 root = run.root;
    // Whose place it is. The clip may begin far from what it is played around, he does not jump there.
    std::string stands = run.rooted ? std::string() : std::string(kSubject);
    switch (stage.root)
    {
    case StageRoot::act:
        break;
    case StageRoot::subject:
        root = subject;
        run.yaw = yaw;
        stands = kSubject;
        break;
    case StageRoot::lead:
        for (const PartRow& part : run.act->parts)
            if (where(run, part.id, root, yaw))
            {
                run.yaw = distance_2d(root, subject) > 0 ? yaw_of(subject - root) : yaw;
                stands = part.id;
                break;
            }
        break;
    case StageRoot::place:
        root = run.place.position;
        stands.clear();
        if (run.place.has_yaw)
            run.yaw = run.place.yaw;
        break;
    }
    const bool again = run.pulled;
    if (stage.drag != StageDrag::none)
    {
        if (!lay_drag(run, stage, subject))
            return false;
        if (again)
            if (const auto dragged = run.playing.find(kSubject); dragged != run.playing.end())
                root = root + turned(dragged->second.row->again_shift, yaw);
    }
    for (const auto& [part, playing] : run.playing)
        if (playing.row->joins)
        {
            // From how the clip before turned him, not from where he looks.
            Vec3 at;
            double looks = 0;
            if (!where(run, part, at, looks))
                break;
            const double faces = run.rooted && stage.root == StageRoot::act ? run.yaw + run.begun : looks;
            root = at + turned(playing.row->shift, faces);
            run.yaw = faces + playing.row->turn;
            stands = part;
            break;
        }
    run.root = root;
    stand_on(run, stands, stage.drag == StageDrag::none);

    // Everybody stops together: at the first cut, else when the longest clip or the wanted time is over.
    double length = 0, cut = kNever, turn = 0;
    for (const auto& [part, playing] : run.playing)
    {
        turn = std::max(turn, playing.look.seconds);
        if (!playing.look.loops)
            length = std::max(length, playing.until);
        if (playing.until < playing.own)
            cut = std::min(cut, playing.until);
        // It is ended by the clip that takes over, never by itself: then the game would stand him up in between.
        cut = std::min(cut, playing.hands_over);
    }
    if (!stage.go.empty())
        length = run.ends - now;
    else if (stage.high > 0)
        length = kernel_.stream("medic").range(stage.low, stage.high);
    else if (length <= 0)
        length = turn;
    length = std::min(length, cut);
    run.ends = now + length;

    // Who is laid over his pose, or dragged, has the others with him around the same place.
    const bool placed = stage.drag != StageDrag::none ||
                        std::any_of(stage.clips.begin(), stage.clips.end(), [](const ClipRow& row) { return row.joins; });
    std::vector<PartPlay> parts;
    for (auto& [part, playing] : run.playing)
    {
        const double until = std::isfinite(playing.hands_over) ? playing.until : std::min(playing.until, length);
        const bool repeats = (stage.high > 0 || !stage.go.empty()) && !playing.look.loops && until < length;
        const bool body = part == kSubject && run.kind == SubjectKind::body;
        parts.push_back(
            {run.cast.at(part), playing.clip, until, playing.row->hold_death, repeats && !body ? length : 0,
             playing.begin, placed, playing.row->stays, again ? 0 : stage.blend});
        playing.again = repeats && body ? now + until : 0;
        ++shown_[clip_key(run.act->id, stage.id, part, playing.clip)];
    }
    std::string error;
    if (world_.play(parts, run.root, run.yaw, error))
    {
        let_fall(run, now);
        return true;
    }
    failed_[run.act->id] = error.empty() ? "the clips could not be started" : error;
    for (const auto& [part, playing] : run.playing)
        --shown_[clip_key(run.act->id, stage.id, part, playing.clip)];
    return false;
}

// Before the clip does it: what the game makes of its event nobody could give him back.
void MedicCore::let_fall(Running& run, double now)
{
    for (auto& [part, playing] : run.playing)
        if (now >= playing.drops)
        {
            playing.drops = kNever;
            world_.drop_weapon(run.cast.at(part));
        }
}

// How far his clip carries him in so many seconds of what he shows of it, seen from what it is played around.
Vec3 MedicCore::moved(Handle who, const Playing& playing, double seconds)
{
    Vec3 before, after;
    if (!world_.carries(who, playing.clip, playing.begin + seconds, after) ||
        (playing.begin > 0 && !world_.carries(who, playing.clip, playing.begin, before)))
        return {};
    return after - before;
}

// Turns the clips so that they carry him along the way to the place. Only by what they really do in the time they are
// shown, and only where that brings him nearer.
bool MedicCore::lay_drag(Running& run, const MedicStageRow& stage, const Vec3& from)
{
    const auto dragged = run.playing.find(kSubject);
    if (dragged == run.playing.end())
    {
        failed_[run.act->id] = "nobody is dragged";
        return false;
    }
    const Playing& playing = dragged->second;
    const Handle who = run.cast.at(kSubject);
    const Vec3 to = run.place.position;
    double shown = kNever;
    for (const auto& [part, other] : run.playing)
        shown = std::min({shown, other.until, other.hands_over});

    const std::vector<Vec3> way = world_.way(who, from, to);
    // The farthest corner he can be pulled to in a straight line.
    const auto corner = std::find_if(way.rbegin(), way.rend(), [&](const Vec3& at) {
        return distance_2d(at, from) > 0 && world_.clear(from, at);
    });
    if (corner == way.rend())
    {
        failed_[run.act->id] = way.empty() ? "no way to the place" : "something is in the way";
        return false;
    }
    run.left_to_go = length_of(way);
    const double bearing = yaw_of(*corner - from), straight = static_cast<double>(distance_2d(*corner, from));
    // Where a join lays him counts as well.
    const Vec3 laid = run.pulled ? playing.row->again_shift : Vec3{};
    const Vec3 whole = laid + moved(who, playing, shown);
    const double reach = static_cast<double>(distance_2d(whole, Vec3{}));
    const auto brings = [&](double yaw) {
        const Vec3 end = from + turned(whole, yaw);
        if (reach <= 0 || !world_.clear(from, end))
            return false;
        const std::vector<Vec3> rest = world_.way(who, end, to);
        return !rest.empty() && run.left_to_go - length_of(rest) > reach / 2;
    };
    std::vector<double> yaws;
    // More than 1 pull: aimed so that all of them together end at the corner, and no join turns him.
    if (stage.drag == StageDrag::repeat && !run.pulled && playing.row->again > 0 && straight > reach)
    {
        Playing later = playing;
        later.begin = playing.row->again;
        const Vec3 pull = playing.row->again_shift + moved(who, later, playing.begin + shown - later.begin);
        const double each = static_cast<double>(distance_2d(pull, Vec3{}));
        if (each > 0)
            yaws.push_back(bearing - yaw_of(whole + pull * static_cast<float>((straight - reach) / each)));
    }
    yaws.push_back(bearing - yaw_of(whole));
    run.pulls = reach;
    run.pulled = true;
    for (const double yaw : yaws)
        if (brings(yaw))
        {
            run.yaw = yaw;
            return true;
        }
    if (reach > straight)
    {
        // Not past the corner: the next clip takes over when he is there.
        double early = 0, late = shown;
        for (int halved = 0; halved < std::numeric_limits<float>::digits; ++halved)
        {
            const double middle = (early + late) / 2;
            (static_cast<double>(distance_2d(laid + moved(who, playing, middle), Vec3{})) < straight ? early : late) = middle;
        }
        if (late >= settings_.least)
        {
            run.yaw = bearing - yaw_of(laid + moved(who, playing, late));
            run.pulls = straight;
            for (auto& [part, other] : run.playing)
                other.hands_over = std::min(other.hands_over, late);
            return true;
        }
    }
    failed_[run.act->id] = "the clip would not bring him nearer";
    return false;
}

// Moves what the clips are played around so that this one begins where he is. `turns`: and the way he faces.
void MedicCore::stand_on(Running& run, const std::string& part, bool turns)
{
    const auto playing = run.playing.find(part);
    run.rooted = run.rooted || !run.playing.empty();
    Vec3 offset;
    double turn = 0;
    if (playing == run.playing.end() || !world_.begins(run.cast.at(part), playing->second.clip, offset, turn))
        return;
    if (turns)
        run.yaw -= turn;
    run.begun = turn;
    Vec3 skipped;
    // The game puts him where the clip has carried him by then.
    if (playing->second.begin > 0)
        world_.carries(run.cast.at(part), playing->second.clip, playing->second.begin, skipped);
    run.root = run.root - turned(offset + skipped, run.yaw);
}

// A body does not begin a short clip again by itself.
void MedicCore::replay(Running& run, double now)
{
    for (auto& [part, playing] : run.playing)
    {
        if (playing.again <= 0 || now < playing.again || now >= run.ends)
            continue;
        const double until = std::min(playing.until, run.ends - now);
        std::string error;
        const PartPlay again{run.cast.at(part), playing.clip, until, playing.row->hold_death, 0, playing.begin};
        const bool good = world_.play({again}, run.root, run.yaw, error);
        playing.again = good ? now + until : 0;
    }
}

bool MedicCore::present(const Running& run)
{
    for (const auto& [part, who] : run.cast)
    {
        if (part == kSubject && run.kind == SubjectKind::body)
        {
            if (!run.body_gone && std::none_of(bodies_.begin(), bodies_.end(), [&](const BodyLook& body) {
                    return body.id == run.subject.second;
                }))
                return false;
            continue;
        }
        const auto playing = run.playing.find(part);
        if (playing != run.playing.end() && playing->second.row->dies)
            continue;
        PersonLook look;
        if (!world_.person(who, look) || !look.alive)
            return false;
        const SubjectKind wanted = part == kSubject ? run.kind : SubjectKind::soldier;
        if (look.downed != (wanted == SubjectKind::downed) ||
            (!look.downed && look.stood_down != (wanted == SubjectKind::captive)))
            return false;
    }
    return true;
}

bool MedicCore::arrived(const Running& run, const MedicStageRow& stage)
{
    return std::all_of(stage.go.begin(), stage.go.end(), [&](const GoRow& go) {
        Vec3 at, to = run.place.position;
        double yaw = 0;
        return where(run, go.part, at, yaw) && (go.to_place || where(run, kSubject, to, yaw)) &&
               at_goal(at, to, near_enough(go));
    });
}

// Whether somebody in it, a body aside, meets what stops the act.
bool MedicCore::stopped(const MedicActRow& act, SubjectKind kind, const std::map<std::string, Handle>& cast,
                        const Vec3& root)
{
    return !act.stop.empty() && std::any_of(cast.begin(), cast.end(), [&](const auto& part) {
        return (part.first != kSubject || kind != SubjectKind::body) && person_fits(act.stop, part.second, root);
    });
}

bool MedicCore::step(Running& run, double now)
{
    const auto broken = [&] {
        tell(run, "medic.act", "broken");
        return false;
    };
    if (!present(run))
    {
        failed_[run.act->id] = "somebody died, went down or got up";
        return broken();
    }
    if (!run.stopping && stopped(*run.act, run.kind, run.cast, run.root))
    {
        failed_[run.act->id] = "somebody met what stops it";
        // Whoever is still on his way just stops.
        if (run.act->on_stop.empty() || !run.act->stages[run.stage].go.empty())
            return broken();
        run.stopping = true;
        for (std::size_t i = 0; i < run.act->stages.size(); ++i)
            if (run.act->stages[i].id == run.act->on_stop)
                return enter(run, i, now) || broken();
    }

    let_fall(run, now);
    const MedicStageRow& stage = run.act->stages[run.stage];
    if (!stage.go.empty())
    {
        if (!arrived(run, stage))
        {
            if (now >= run.ends)
            {
                failed_[run.act->id] = "somebody did not get there in time";
                return broken();
            }
            replay(run, now);
            return true;
        }
        for (const GoRow& go : stage.go)
            world_.stop_walk(run.cast.at(go.part));
    }
    else if (now < run.ends)
    {
        replay(run, now);
        return true;
    }

    if (stage.drag == StageDrag::repeat)
    {
        Vec3 at;
        double yaw = 0;
        if (where(run, kSubject, at, yaw))
        {
            const std::vector<Vec3> way = world_.way(run.cast.at(kSubject), at, run.place.position);
            const double left = length_of(way);
            // Once more only when the last time brought him nearer and another one does. Else this is as far as he gets.
            if (!way.empty() && left > settings_.arrived && run.left_to_go - left > run.pulls / 2 &&
                enter(run, run.stage, now))
                return true;
        }
    }
    finish_stage(run, stage);
    if (stage.last || run.stage + 1 >= run.act->stages.size())
    {
        tell(run, "medic.act", "end");
        for (auto it = run.playing.begin(); it != run.playing.end();)
            it = it->second.row->stays ? run.playing.erase(it) : std::next(it);
        return false;
    }
    if (!enter(run, run.stage + 1, now))
        return broken();
    tell(run, "medic.act", "stage");
    return true;
}

void MedicCore::finish_stage(Running& run, const MedicStageRow& stage)
{
    for (const MedicEffectRow& effect : stage.effects)
        switch (effect.kind)
        {
        case EffectKind::mark:
            memory_[run.subject].marks.insert(effect.what);
            break;
        case EffectKind::publish:
            tell(run, effect.what, "stage");
            break;
        case EffectKind::found:
            if (run.kind == SubjectKind::body)
                world_.found(run.subject.second, lead(run));
            break;
        case EffectKind::remove_body:
            if (run.kind == SubjectKind::body)
            {
                world_.remove_body(run.subject.second);
                run.body_gone = true;
            }
            break;
        case EffectKind::let_die:
            if (run.kind == SubjectKind::downed)
                let_die(static_cast<Handle>(run.subject.second), memory_[run.subject]);
            break;
        case EffectKind::stabilise:
            memory_[run.subject].until = kNever;
            break;
        case EffectKind::heal:
            if (run.kind == SubjectKind::soldier && !world_.heal(static_cast<Handle>(run.subject.second), effect.amount))
                failed_[run.act->id] = "his health could not be given back";
            break;
        case EffectKind::get_up:
            if (run.kind == SubjectKind::downed && !world_.get_up(static_cast<Handle>(run.subject.second), effect.amount))
                failed_[run.act->id] = "he could not be brought back into the fight";
            break;
        case EffectKind::drop_weapon:
            if (run.kind == SubjectKind::downed)
                world_.drop_weapon(static_cast<Handle>(run.subject.second));
            break;
        }
}

void MedicCore::release(Running& run)
{
    for (const auto& [part, playing] : run.playing)
        world_.stop(run.cast.at(part));
    if (run.act && run.stage < run.act->stages.size())
        for (const GoRow& go : run.act->stages[run.stage].go)
            world_.stop_walk(run.cast.at(go.part));
    for (const auto& [part, who] : run.cast)
        if (part != kSubject || run.kind != SubjectKind::body)
            world_.own(who, 0);
    run.playing.clear();
}

void MedicCore::tell(const Running& run, std::string_view kind, std::string_view phase)
{
    Event event;
    event.kind = std::string(kind);
    event.time = kernel_.now();
    event.source = lead(run);
    event.subject = run.cast.at(kSubject);
    Vec3 at = run.root;
    double yaw = 0;
    where(run, kSubject, at, yaw);
    event.at(at);
    event.set("act", std::string_view(run.act->id)).set("phase", phase);
    event.set("stage", std::string_view(run.act->stages[run.stage].id));
    if (const auto why = failed_.find(run.act->id); phase == "broken" && why != failed_.end())
        event.set("reason", std::string_view(why->second));
    kernel_.publish(std::move(event));
}

std::vector<ClipReport> MedicCore::coverage()
{
    const std::vector<Handle> soldiers = world_.soldiers();
    std::vector<Handle> everybody = world_.others();
    everybody.insert(everybody.end(), soldiers.begin(), soldiers.end());
    std::vector<Handle> bodies;
    for (const BodyLook& body : bodies_)
        if (body.actor != kNoHandle)
            bodies.push_back(body.actor);

    std::vector<ClipReport> out;
    for (const MedicActRow& act : settings_.acts)
        for (const MedicStageRow& stage : act.stages)
            for (const ClipRow& row : stage.clips)
            {
                const auto part = std::find_if(act.parts.begin(), act.parts.end(),
                                               [&](const PartRow& each) { return each.id == row.part; });
                std::vector<Handle> who = part == act.parts.end() ? (act.of == SubjectKind::body ? bodies : soldiers)
                                          : part->from == CastFrom::anybody ? everybody
                                                                            : soldiers;
                if (part != act.parts.end() && !part->classes.empty())
                    who.erase(std::remove_if(who.begin(), who.end(),
                                             [&](Handle one) {
                                                 PersonLook look;
                                                 return !world_.person(one, look) ||
                                                        std::find(part->classes.begin(), part->classes.end(),
                                                                  look.kind) == part->classes.end();
                                             }),
                              who.end());
                std::vector<std::string> clips = row.clips;
                clips.insert(clips.end(), row.fallback.begin(), row.fallback.end());
                for (const std::string& clip : clips)
                {
                    ClipReport report;
                    report.clip = clip;
                    report.act = act.id;
                    report.stage = stage.id;
                    report.part = row.part;
                    const auto shown = shown_.find(clip_key(act.id, stage.id, row.part, clip));
                    report.shown = shown != shown_.end() ? shown->second : 0;
                    const auto failed = failed_.find(act.id);
                    ClipLook look;
                    Playing playing;
                    if (report.shown > 0)
                        report.reason.clear();
                    else if (who.empty())
                        report.reason = "nobody of the kind is here";
                    else if (std::none_of(who.begin(), who.end(),
                                          [&](Handle one) { return world_.clip(one, clip, look); }))
                        report.reason = "no model here has the clip";
                    else if (std::none_of(who.begin(), who.end(),
                                          [&](Handle one) { return usable(row, one, clip, false, playing); }))
                        report.reason = "its events are not known or come too early";
                    else
                        report.reason = failed != failed_.end() ? failed->second : "has not come up yet";
                    out.push_back(std::move(report));
                }
            }
    return out;
}
} // namespace npci
