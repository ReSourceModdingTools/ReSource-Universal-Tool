#include "idle_core.hpp"

#include <algorithm>
#include <iterator>
#include <set>
#include <utility>

namespace npci
{
namespace
{
void read_phase(const Json& row, const char* name, IdlePhase& out, const std::string& where, Problems& problems)
{
    const Json* const part = member(row, name);
    if (!part)
        return;
    const std::string here = where + "." + name;
    if (!part->IsObject())
    {
        problems.push_back(here + " is not an object");
        return;
    }
    report_unknown_keys(*part, {"clips", "use", "until", "seconds"}, here, problems);
    out.clips = texts(*part, "clips");
    text(*part, "use", out.use);
    read_number(*part, "until", 0, false, out.until, here, problems);
    read_span(*part, "seconds", false, out.seconds, here, problems);
    if (!out.given())
        problems.push_back(here + " has neither clips nor a use");
}

constexpr double kCircle = 360;

double between(const NumberPair& span, Random& random)
{
    return span.high > span.low ? random.range(span.low, span.high) : span.low;
}
} // namespace

bool read_idle_settings(std::string_view text_in, IdleSettings& out, Problems& problems)
{
    rapidjson::Document document;
    std::string error;
    if (!parse_json(text_in, document, error))
    {
        problems.push_back(error);
        return false;
    }
    if (!document.IsObject())
    {
        problems.push_back("not an object");
        return false;
    }
    report_unknown_keys(document,
                        {"format", "enabled", "look", "alarm_retry", "arrive", "home", "routines", "rows"}, "file",
                        problems);
    flag(document, "enabled", out.enabled);
    read_number(document, "look", 0, false, out.look, "file", problems);
    read_number(document, "alarm_retry", 0, false, out.alarm_retry, "file", problems);
    read_number(document, "arrive", 0, false, out.arrive, "file", problems);
    read_number(document, "home", 0, false, out.home, "file", problems);
    out.routines = texts(document, "routines");
    const Json* const rows = member(document, "rows");
    if (!rows || !rows->IsArray())
    {
        problems.push_back("rows is missing");
        return false;
    }
    std::set<std::string> known;
    for (const Json& row : rows->GetArray())
    {
        IdleRow entry;
        if (!row.IsObject() || !text(row, "id", entry.id) || entry.id.empty() || !known.insert(entry.id).second)
        {
            problems.push_back("a row has no id of its own and is left out");
            continue;
        }
        report_unknown_keys(row,
                            {"id", "weight", "chance", "still", "alone", "with", "pause", "place", "within", "visit",
                             "round", "arms", "enter", "stay", "leave", "alarm"},
                            entry.id, problems);
        read_number(row, "weight", 0, false, entry.weight, entry.id, problems);
        read_number(row, "chance", 0, false, entry.chance, entry.id, problems);
        read_number(row, "still", 0, false, entry.still, entry.id, problems);
        read_number(row, "alone", 0, false, entry.alone, entry.id, problems);
        read_number(row, "with", 0, false, entry.with, entry.id, problems);
        read_span(row, "pause", true, entry.pause, entry.id, problems);
        text(row, "place", entry.place);
        read_number(row, "within", 0, !entry.place.empty(), entry.within, entry.id, problems);
        read_number(row, "visit", 0, false, entry.visit, entry.id, problems);
        if (const Json* const round = member(row, "round"))
        {
            if (round->IsObject())
            {
                report_unknown_keys(*round, {"points", "radius"}, entry.id + ".round", problems);
                read_span(*round, "points", true, entry.round.points, entry.id + ".round", problems);
                read_span(*round, "radius", true, entry.round.radius, entry.id + ".round", problems);
            }
            else
                problems.push_back(entry.id + ".round is not an object");
        }
        if (std::string arms; text(row, "arms", arms) && arms != "any")
        {
            if (arms != "yes" && arms != "no")
                problems.push_back(entry.id + ".arms is not yes, no or any");
            else
                entry.arms = arms == "yes" ? IdleArms::yes : IdleArms::no;
        }
        const int ways = (entry.place.empty() ? 0 : 1) + (entry.visit > 0 ? 1 : 0) + (entry.round.points.high > 0 ? 1 : 0);
        if (ways > 1 || (entry.visit > 0 && !(entry.with > 0)))
        {
            problems.push_back(entry.id + (ways > 1 ? " has more than 1 of place, visit and round"
                                                    : " has a visit without with") +
                               " and is left out");
            continue;
        }
        read_phase(row, "enter", entry.enter, entry.id, problems);
        read_phase(row, "stay", entry.stay, entry.id, problems);
        read_phase(row, "leave", entry.leave, entry.id, problems);
        read_phase(row, "alarm", entry.alarm, entry.id, problems);
        if (!entry.stay.given() && !(entry.round.points.high > 0))
        {
            problems.push_back(entry.id + " has nothing to do in stay and is left out");
            continue;
        }
        out.rows.push_back(std::move(entry));
    }
    return true;
}

void IdleLife::configure(IdleSettings settings)
{
    settings_ = std::move(settings);
    // The rows they followed may be gone. What plays now ends by itself.
    lives_.clear();
}

IdleLife::Phase IdleLife::phase(Handle who) const
{
    const auto known = lives_.find(who);
    return known == lives_.end() ? Phase::none : known->second.phase;
}

std::string IdleLife::doing(Handle who) const
{
    const auto known = lives_.find(who);
    return known == lives_.end() || known->second.phase == Phase::none ? std::string() : row_of(known->second).id;
}

bool IdleLife::walks(Handle who) const
{
    const Phase now = phase(who);
    return now == Phase::going || now == Phase::back;
}

void IdleLife::tick(IdleWorld& world, const std::vector<IdleMan>& men, double now)
{
    for (auto at = lives_.begin(); at != lives_.end();)
    {
        const bool here =
            std::any_of(men.begin(), men.end(), [&](const IdleMan& man) { return man.who == at->first; });
        at = here ? std::next(at) : lives_.erase(at);
    }
    if (!settings_.enabled)
        return;
    for (const IdleMan& man : men)
    {
        Life& life = lives_[man.who];
        if (!life.has_home && man.calm && man.free && !man.moving && !man.scripted)
        {
            life.home = man.at;
            life.has_home = true;
        }
        if (life.phase == Phase::alarm)
        {
            alarmed(world, man, life, now);
            continue;
        }
        if (life.phase == Phase::none)
        {
            const bool idle = man.calm && man.free && !man.moving && !man.scripted && !man.wanted;
            // The map or a script takes him somewhere else while all is calm: that is his place from now on.
            if (man.calm && ((man.moving && !man.ordered) || man.wanted))
                life.has_home = false;
            // Something drew him away and it is over.
            if (idle && now >= life.next && !settings_.rows.empty() && goes_home(world, man, life))
                continue;
            if (!idle)
                life.still_since = -1;
            else if (life.still_since < 0)
                life.still_since = now;
            if (idle && now >= life.next)
                consider(world, men, man, life, now);
            continue;
        }
        if (!man.calm)
        {
            // On his way there is nothing to jump up from. Whoever sends him elsewhere replaces the way.
            if (life.phase == Phase::going || life.phase == Phase::back)
            {
                finish(man.who, life, now);
                continue;
            }
            world.clear(man.who);
            life.phase = Phase::alarm;
            life.alarm_until = now + settings_.alarm_retry;
            alarmed(world, man, life, now);
            continue;
        }
        if (man.wanted)
        {
            // Out of a clip he gets with its own end. The way to his post replaces the one he is on.
            life.stay_until = now;
            life.points = 0;
            if (life.phase == Phase::going || life.phase == Phase::back)
            {
                finish(man.who, life, now);
                continue;
            }
        }
        if (life.phase == Phase::going)
        {
            const LegState leg = world.leg(man.who);
            // No way to this point of the round: the next one.
            if (leg == LegState::failed && !man.ordered && man.free && life.points > 0 && next_point(world, man, life))
                continue;
            if (man.ordered || !man.free || leg == LegState::failed || leg == LegState::none)
                finish(man.who, life, now);
            else if (leg == LegState::arrived)
            {
                if (row_of(life).visit > 0)
                {
                    // The one he wanted to see may be busy or gone by now.
                    life.mate = free_mate(men, man, row_of(life).with, life.mate);
                    if (life.mate == kNoHandle)
                    {
                        wind_up(world, man, life, now);
                        continue;
                    }
                }
                follow_on(world, man, life, now);
                if (life.phase == Phase::stay && row_of(life).visit > 0)
                    bind(life.mate, life, man.who);
            }
            continue;
        }
        if (life.phase == Phase::back)
        {
            const LegState leg = world.leg(man.who);
            if (man.ordered || !man.free || leg == LegState::failed || leg == LegState::none ||
                leg == LegState::arrived)
                finish(man.who, life, now);
            continue;
        }
        // Something else took his body before the clip was over.
        if (life.seen_scripted && !man.scripted && now < life.next)
        {
            finish(man.who, life, now);
            continue;
        }
        life.seen_scripted = life.seen_scripted || man.scripted;
        if (now >= life.next)
            follow_on(world, man, life, now);
    }
}

bool IdleLife::able(const IdleWorld& world, Handle who, const IdlePhase& phase) const
{
    return (!phase.use.empty() && world.knows_use(phase.use)) ||
           std::any_of(phase.clips.begin(), phase.clips.end(),
                       [&](const std::string& clip) { return world.clip_seconds(who, clip) > 0; });
}

void IdleLife::consider(IdleWorld& world, const std::vector<IdleMan>& men, const IdleMan& man, Life& life, double now)
{
    if (!man.pastimes)
    {
        life.next = now + settings_.look;
        return;
    }
    std::vector<std::size_t> open;
    double soonest = -1;
    for (std::size_t at = 0; at < settings_.rows.size(); ++at)
    {
        const IdleRow& row = settings_.rows[at];
        const bool lonely = std::none_of(men.begin(), men.end(), [&](const IdleMan& other) {
            return other.who != man.who && distance(other.at, man.at) < row.alone;
        });
        const bool walks = !row.place.empty() || row.visit > 0 || row.round.points.high > 0;
        const bool suits = row.arms == IdleArms::any || (row.arms == IdleArms::yes) == man.armed;
        if (!(row.weight > 0) || !lonely || !suits || (walks && man.ordered) ||
            (row.stay.given() && !able(world, man.who, row.stay)))
            continue;
        const double ready = life.still_since + row.still;
        if (now >= ready)
            open.push_back(at);
        else
            soonest = soonest < 0 ? ready : std::min(soonest, ready);
    }
    if (open.empty())
    {
        // Rows that need other company are looked at again when 1 of the rows could be ready, or at the next look.
        life.next = soonest < 0 ? now + settings_.look : soonest;
        return;
    }
    Random& random = kernel_.stream("idle.choice", man.who);
    NumberPair pause;
    while (!open.empty())
    {
        double total = 0;
        for (const std::size_t at : open)
            total += settings_.rows[at].weight;
        double left = random.real() * total;
        std::size_t pick = 0;
        while (pick + 1 < open.size() && (left -= settings_.rows[open[pick]].weight) >= 0)
            ++pick;
        life.row = open[pick];
        const IdleRow& row = row_of(life);
        pause = row.pause;
        // Not in the mood: the whole turn is over, else many rows would make it sure that he does something.
        if (!random.chance(row.chance) || begin(world, men, man, life, now))
            break;
        open.erase(open.begin() + static_cast<std::ptrdiff_t>(pick));
    }
    if (life.phase == Phase::none)
        life.next = now + between(pause, random);
}

bool IdleLife::begin(IdleWorld& world, const std::vector<IdleMan>& men, const IdleMan& man, Life& life, double now)
{
    const IdleRow& row = row_of(life);
    life.mate = kNoHandle;
    life.follows = false;
    life.has_place = false;
    life.stay_until = 0;
    life.points = 0;
    Random& random = kernel_.stream("idle.choice", man.who);
    if (row.with > 0)
    {
        life.mate = free_mate(men, man, row.visit > 0 ? row.visit : row.with, kNoHandle);
        if (life.mate == kNoHandle)
            return false;
    }
    if (row.visit > 0)
    {
        const auto mate = std::find_if(men.begin(), men.end(), [&](const IdleMan& at) { return at.who == life.mate; });
        const Vec3 away = man.at - mate->at;
        const double far = static_cast<double>(length(away));
        // Half of what counts as with him, so both may shift a little.
        const Vec3 beside = far > row.with / 2 ? mate->at + away * static_cast<float>(row.with / 2 / far) : man.at;
        if (!world.go(man.who, beside, settings_.arrive))
            return false;
        life.phase = Phase::going;
        return true;
    }
    if (row.round.points.high > 0)
    {
        life.points = static_cast<int>(between(row.round.points, random) + 0.5);
        life.radius = between(row.round.radius, random);
        life.bearing = random.range(0, kCircle);
        life.turn = life.points > 0 ? (random.chance(0.5) ? 1 : -1) * kCircle / life.points : 0;
        return next_point(world, man, life);
    }
    if (!row.place.empty())
    {
        std::vector<Vec3> taken;
        for (const auto& [who, other] : lives_)
            if (who != man.who && other.phase != Phase::none && other.has_place)
                taken.push_back(other.place.at);
        if (!world.find_place(man, row.place, row.within, taken, life.place) ||
            !world.go(man.who, life.place.at, settings_.arrive))
            return false;
        life.has_place = true;
        life.phase = Phase::going;
        return true;
    }
    life.phase = Phase::going;
    follow_on(world, man, life, now);
    if (life.phase == Phase::none)
        return false;
    if (life.mate != kNoHandle)
        bind(life.mate, life, man.who);
    return true;
}

Handle IdleLife::free_mate(const std::vector<IdleMan>& men, const IdleMan& man, double within, Handle rather) const
{
    Handle out = kNoHandle;
    double best = within;
    for (const IdleMan& other : men)
    {
        const double away = static_cast<double>(distance(other.at, man.at));
        const auto his = lives_.find(other.who);
        const bool busy = his != lives_.end() && his->second.phase != Phase::none;
        if (other.who == man.who || busy || other.wanted || !other.pastimes || !other.calm || !other.free || other.moving || other.scripted ||
            away > (other.who == rather ? within : best))
            continue;
        out = other.who;
        if (out == rather)
            break;
        best = away;
    }
    return out;
}

void IdleLife::bind(Handle mate, const Life& life, Handle who)
{
    Life& his = lives_[mate];
    his.phase = Phase::stay;
    his.row = life.row;
    his.mate = who;
    his.follows = true;
    his.has_place = false;
    his.seen_scripted = false;
    his.next = life.next;
    his.stay_until = 0;
}

bool IdleLife::next_point(IdleWorld& world, const IdleMan& man, Life& life)
{
    while (life.points > 0)
    {
        --life.points;
        const double bearing = life.bearing;
        life.bearing += life.turn;
        Vec3 to;
        if (world.find_round(man, life.home, life.radius, bearing, to) && world.go(man.who, to, settings_.arrive))
        {
            life.phase = Phase::going;
            return true;
        }
    }
    return false;
}

bool IdleLife::perform(IdleWorld& world, const IdleMan& man, Life& life, const IdlePhase& phase, double now)
{
    std::vector<const std::string*> has;
    for (const std::string& clip : phase.clips)
        if (world.clip_seconds(man.who, clip) > 0)
            has.push_back(&clip);
    double seconds = 0;
    if (!has.empty())
    {
        const std::string& clip =
            *has[has.size() > 1 ? kernel_.stream("idle.clip", man.who).index(has.size()) : 0];
        if (!world.play(man.who, clip, life.has_place ? &life.place.yaw : nullptr))
            return false;
        seconds = world.clip_seconds(man.who, clip);
    }
    else if (phase.use.empty() || !world.play_use(man.who, life.mate, phase.use, seconds) || !(seconds > 0))
        return false;
    life.next = now + (phase.until > 0 ? std::min(phase.until, seconds) : seconds);
    life.seen_scripted = false;
    return true;
}

void IdleLife::follow_on(IdleWorld& world, const IdleMan& man, Life& life, double now)
{
    const IdleRow& row = row_of(life);
    if (life.follows)
    {
        // His mate plays for both. He is free when the mate is done or takes no notice of him any more.
        const auto lead = lives_.find(life.mate);
        if (lead != lives_.end() && lead->second.mate == man.who && lead->second.phase != Phase::none)
            life.next = std::max(lead->second.next, now + settings_.look);
        else
            finish(man.who, life, now);
        return;
    }
    if (life.phase == Phase::going && row.enter.given())
    {
        life.phase = Phase::enter;
        if (perform(world, man, life, row.enter, now))
            return;
    }
    // A round without anything to do at its points just goes on.
    if ((life.phase == Phase::going || life.phase == Phase::enter) && row.stay.given())
    {
        life.phase = Phase::stay;
        life.stay_until = now + between(row.stay.seconds, kernel_.stream("idle.choice", man.who));
        if (perform(world, man, life, row.stay, now))
            return;
    }
    else if (life.phase == Phase::stay && now < life.stay_until && perform(world, man, life, row.stay, now))
        return;
    if (life.phase == Phase::stay && row.leave.given())
    {
        life.phase = Phase::leave;
        if (perform(world, man, life, row.leave, now))
            return;
    }
    if (next_point(world, man, life))
        return;
    wind_up(world, man, life, now);
}

// Done with it: back to where he belongs, when that is somewhere else.
void IdleLife::wind_up(IdleWorld& world, const IdleMan& man, Life& life, double now)
{
    const bool walked = !row_of(life).place.empty() || row_of(life).visit > 0 || row_of(life).round.points.high > 0;
    if (!walked || man.wanted || !goes_home(world, man, life))
        finish(man.who, life, now);
}

bool IdleLife::goes_home(IdleWorld& world, const IdleMan& man, Life& life)
{
    if (!(settings_.home > 0) || man.ordered || !man.free || !life.has_home ||
        static_cast<double>(distance(man.at, life.home)) <= settings_.home ||
        !world.go(man.who, life.home, settings_.arrive))
        return false;
    life.phase = Phase::back;
    life.mate = kNoHandle;
    life.has_place = false;
    return true;
}

void IdleLife::alarmed(IdleWorld& world, const IdleMan& man, Life& life, double now)
{
    const IdlePhase& alarm = row_of(life).alarm;
    // Tried again for a moment: the engine may still hold on to the clip he was in.
    if (alarm.given() && now < life.alarm_until && !perform(world, man, life, alarm, now))
        return;
    finish(man.who, life, now);
}

void IdleLife::finish(Handle who, Life& life, double now)
{
    const NumberPair& pause = row_of(life).pause;
    life.phase = Phase::none;
    life.mate = kNoHandle;
    life.follows = false;
    life.has_place = false;
    life.points = 0;
    life.still_since = -1;
    life.seen_scripted = false;
    life.next = now + between(pause, kernel_.stream("idle.choice", who));
}
} // namespace npci
