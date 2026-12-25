#include "knowledge_board.hpp"

#include <algorithm>
#include <iterator>
#include <limits>

namespace npci
{
const char* known_by_name(KnownBy by)
{
    switch (by)
    {
    case KnownBy::seen:
        return "seen";
    case KnownBy::heard:
        return "heard";
    case KnownBy::hurt:
        return "hurt";
    case KnownBy::told:
        return "told";
    case KnownBy::script:
        return "script";
    default:
        return "inferred";
    }
}

const char* alert_name(AlertLevel level)
{
    switch (level)
    {
    case AlertLevel::suspicious:
        return "suspicious";
    case AlertLevel::combat:
        return "combat";
    default:
        return "relaxed";
    }
}

bool alert_from(std::string_view name, AlertLevel& out)
{
    for (const AlertLevel level : {AlertLevel::relaxed, AlertLevel::suspicious, AlertLevel::combat})
        if (name == alert_name(level))
        {
            out = level;
            return true;
        }
    return false;
}

const char* search_name(SearchPhase phase)
{
    switch (phase)
    {
    case SearchPhase::running:
        return "running";
    case SearchPhase::found:
        return "found";
    case SearchPhase::given_up:
        return "given_up";
    case SearchPhase::cleared:
        return "cleared";
    default:
        return "none";
    }
}

void KnowledgeBoard::attach(Kernel& kernel, KnowledgeWorld world)
{
    kernel_ = &kernel;
    world_ = std::move(world);
}

void KnowledgeBoard::configure(const KnowledgeSettings& settings)
{
    settings_ = settings;
    have_settings_ = true;
    // The rows may have other names now.
    for (auto& [id, group] : squads_)
        group.weak.clear();
}

void KnowledgeBoard::configure(const AlertSettings& settings)
{
    alert_ = settings;
    have_alert_ = true;
}

bool KnowledgeBoard::ready() const
{
    return kernel_ && have_settings_ && have_alert_;
}

void KnowledgeBoard::clear()
{
    minds_.clear();
    squads_.clear();
    awareness_.clear();
    shot_.clear();
    log_ = ObservationLog();
    reports_.clear();
    worries_.clear();
    shakes_.clear();
    yielded_.clear();
    downed_.clear();
    areas_.clear();
    now_ = 0;
}

double KnowledgeBoard::now() const
{
    return now_;
}

KnowledgeBoard::Mind* KnowledgeBoard::mind(Handle soldier)
{
    const auto found = minds_.find(soldier);
    return found != minds_.end() ? &found->second : nullptr;
}

const KnowledgeBoard::Mind* KnowledgeBoard::mind(Handle soldier) const
{
    const auto found = minds_.find(soldier);
    return found != minds_.end() ? &found->second : nullptr;
}

KnowledgeBoard::Squad* KnowledgeBoard::squad(SquadId id)
{
    const auto found = squads_.find(id);
    return found != squads_.end() ? &found->second : nullptr;
}

const KnowledgeBoard::Squad* KnowledgeBoard::squad(SquadId id) const
{
    const auto found = squads_.find(id);
    return found != squads_.end() ? &found->second : nullptr;
}

Event KnowledgeBoard::event(std::string_view kind, Handle source, Handle subject, SquadId id) const
{
    Event result;
    result.kind = std::string(kind);
    result.time = now_;
    result.source = source;
    result.subject = subject;
    result.squad = id;
    return result;
}

void KnowledgeBoard::publish_contact(std::string_view kind, Handle source, SquadId id, const Contact& contact)
{
    Event told = event(kind, source, contact.who, id);
    told.at(contact.position);
    told.set("confidence", contact.confidence);
    told.set("error", static_cast<double>(contact.error_radius));
    told.set("threat", contact.threat);
    told.set("age", now_ - contact.perceived);
    Vec3 here;
    if (world_.place && source != kNoHandle && world_.place(source, here))
        told.set("distance", static_cast<double>(distance(here, contact.position)));
    told.set("by", std::string_view(known_by_name(contact.by)));
    if (!contact.threat_class.empty())
        told.set("threat_class", std::string_view(contact.threat_class));
    kernel_->publish(std::move(told));
}

void KnowledgeBoard::alert_event(std::string_view kind, Handle source, SquadId id, AlertLevel before,
                                 const AlertState& after)
{
    Event changed = event(kind, source, kNoHandle, id);
    if (after.has_cause)
        changed.at(after.cause);
    changed.set("suspicion", after.suspicion * 100);
    changed.set("level", std::string_view(alert_name(after.level)));
    changed.set("previous", std::string_view(alert_name(before)));
    kernel_->publish(std::move(changed));
}

float KnowledgeBoard::gap(Handle a, Handle b) const
{
    Vec3 from, to;
    // Without a place nobody can say that a voice would carry, so only the radio counts.
    if (!world_.place || !world_.place(a, from) || !world_.place(b, to))
        return std::numeric_limits<float>::max();
    return sound_gap(from, to);
}

float KnowledgeBoard::sound_gap(const Vec3& from, const Vec3& to) const
{
    const double way = world_.sound ? world_.sound(from, to) : -1.0;
    return way >= 0 ? static_cast<float>(way) : distance(from, to);
}

bool KnowledgeBoard::hears(Handle listener, Handle speaker) const
{
    const Mind* const one = mind(speaker);
    const Mind* const other = mind(listener);
    // The way of the sound only has to be found when there is no radio.
    return one && other && !yielded_.contains(speaker) && !yielded_.contains(listener) &&
           !downed_.contains(speaker) &&
           ((one->comms && other->comms) ||
            can_tell(settings_.propagation, one->comms, other->comms, gap(listener, speaker)));
}

double KnowledgeBoard::luck(Handle speaker)
{
    return kernel_->stream("knowledge.speech", speaker).real();
}

void KnowledgeBoard::meet(Handle soldier)
{
    if (soldier != kNoHandle)
        minds_.try_emplace(soldier);
}

bool KnowledgeBoard::knows_soldier(Handle soldier) const
{
    return minds_.contains(soldier);
}

void KnowledgeBoard::removed(Handle who)
{
    yielded_.erase(who);
    downed_.erase(who);
    reports_.lost(who);
    std::erase_if(worries_, [&](const Worry& worry) { return worry.speaker == who; });
    std::erase_if(awareness_, [&](const auto& entry) { return entry.first.first == who || entry.first.second == who; });
    shot_.erase(who);
    for (auto& [soldier, own] : minds_)
        own.lessons.erase(who);
    const auto gone = minds_.find(who);
    if (gone == minds_.end())
        return;
    // What he learned goes with him, also out of what the squad makes of an opponent.
    const Mind dead = std::move(gone->second);
    minds_.erase(gone);
    for (auto& [id, group] : squads_)
    {
        std::erase(group.members, who);
        group.search.release(who);
        if (group.leader == who)
            group.leader = kNoHandle;
        if (id == dead.squad)
            for (const auto& [opponent, lessons] : dead.lessons)
            {
                std::string threat_class;
                const double value = threat_of(group, opponent, threat_class);
                appraise(group, opponent, value, threat_class);
            }
    }
}

void KnowledgeBoard::perceive(const Percept& percept)
{
    Mind* const own = mind(percept.observer);
    if (!own || !ready() || percept.target == kNoHandle || percept.target == percept.observer ||
        yielded_.contains(percept.observer))
        return;
    if (yielded_.contains(percept.target))
    {
        // Whoever sees him sees that he is no danger any more.
        const Squad* const group = percept.sense == Sense::sight ? squad(own->squad) : nullptr;
        if (!group)
            return;
        const std::vector<Fact> known = group->board.facts(settings_.memory, "surrendered", now_);
        if (std::any_of(known.begin(), known.end(), [&](const Fact& one) { return one.subject == percept.target; }))
            return;
        Fact fact;
        fact.kind = "surrendered";
        fact.subject = percept.target;
        fact.position = percept.position;
        fact.value = 1;
        fact.confidence = settings_.memory.seen_confidence;
        fact.time = percept.time;
        fact.told_by = percept.observer;
        fact.by = KnownBy::seen;
        note_fact(own->squad, fact);
        return;
    }
    const MemorySettings& memory = settings_.memory;
    Perception taken;
    taken.who = percept.target;
    taken.position = percept.position;
    taken.error_radius = percept.error_radius;
    taken.time = percept.time;
    switch (percept.sense)
    {
    case Sense::sight:
        taken.by = KnownBy::seen;
        taken.confidence = memory.seen_confidence;
        break;
    case Sense::hearing:
        taken.by = KnownBy::heard;
        taken.confidence = memory.heard_confidence;
        break;
    case Sense::pain:
        taken.by = KnownBy::hurt;
        taken.confidence = memory.hurt_confidence;
        break;
    case Sense::word:
        // Only when the gate is open: the game shared it at once, so it is 1 hop without the wait.
        taken.by = KnownBy::told;
        taken.told_by = percept.speaker;
        taken.hops = 1;
        taken.confidence = settings_.propagation.told_factor;
        taken.error_radius += static_cast<float>(settings_.propagation.told_error);
        break;
    default:
        taken.by = KnownBy::inferred;
        taken.confidence = memory.inferred_confidence;
        taken.error_radius += static_cast<float>(memory.inferred_error);
        break;
    }
    if (percept.sense == Sense::pain)
    {
        awareness_[{percept.target, percept.observer}].hurt(percept.time);
        // Whatever he was about to say he has to begin again.
        reports_.interrupted(settings_.propagation, percept.observer, now_, luck(percept.observer));
        Contact seen;
        const bool in_sight =
            own->memory.contact(settings_.memory, percept.target, now_, seen) && seen.visible;
        witness(percept.observer, percept.target, "damage_dealt", percept.position, in_sight, 1, percept.observer);
    }
    if (const double daze = daze_left(own->daze, now_); daze > 0 && percept.sense != Sense::word)
    {
        const auto blur = static_cast<float>(settings_.disorientation.memory_blur * daze);
        taken.position = taken.position + own->daze.blur * blur;
        taken.error_radius += blur;
    }
    take(percept.observer, *own, taken, percept.sense != Sense::word);
    Contact known;
    if (percept.has_heard_from && own->memory.contact(memory, percept.target, now_, known) && !known.visible)
        own->ladder.look_at(percept.heard_from, now_);
}

void KnowledgeBoard::take(Handle soldier, Mind& own, const Perception& perception, bool own_perception)
{
    if (yielded_.contains(perception.who))
        return;
    const ContactChange change = own.memory.perceive(settings_.memory, perception);
    if (!change.taken)
        return;
    Contact contact;
    own.memory.contact(settings_.memory, perception.who, now_, contact);
    if (perception.confidence >= alert_.report_contact)
        own.ladder.contact(perception.position, now_);
    else
        own.ladder.told(alert_, perception.confidence, perception.position, now_);
    if (downed_.contains(soldier))
        return;

    Squad* const group = squad(own.squad);
    if (!group)
    {
        if (change.first)
            publish_contact("contact.new", soldier, kNoSquad, contact);
        else if (change.reacquired)
            publish_contact("contact.reacquired", soldier, kNoSquad, contact);
        else if (change.moved)
            publish_contact("contact.moved", soldier, kNoSquad, contact);
        return;
    }
    if (!own_perception)
        return;
    announce(soldier, own.squad, *group, contact);
    // What the leader perceives is what the squad acts on. Everybody else has to say it.
    if (soldier == group->leader)
        onto_board(own.squad, *group, perception, soldier);
    Contact known;
    const bool shared = group->board.contact(settings_.memory, perception.who, now_, known);
    const bool others = group->members.size() > 1;
    if (others && (change.first || change.reacquired || change.moved || !shared ||
                   (known.confidence < settings_.propagation.refresh_below &&
                    !reports_.waiting(own.squad, perception.who))))
        begin_report(soldier, own.squad, contact);
}

void KnowledgeBoard::announce(Handle soldier, SquadId id, Squad& group, const Contact& contact)
{
    if (group.called.insert(contact.who).second)
        publish_contact("contact.new", soldier, id, contact);
    if (contact.by == KnownBy::seen)
        for (const Handle knower : told_by(soldier))
            mind(knower)->lessons[contact.who].threat.moved(settings_.threat, contact.velocity,
                                                           settings_.memory.sprint_speed);
    rate(id, group, contact.who, contact, soldier);
}

// As dangerous as the living of the squad know him.
double KnowledgeBoard::threat_of(const Squad& group, Handle who, std::string& threat_class) const
{
    const ThreatModel nothing;
    double value = nothing.value(settings_.threat);
    threat_class = nothing.threat_class(settings_.threat);
    for (const Handle member : group.members)
        if (const Mind* const own = mind(member))
            if (const auto known = own->lessons.find(who); known != own->lessons.end())
                if (const double his = known->second.threat.value(settings_.threat); his > value)
                {
                    value = his;
                    threat_class = known->second.threat.threat_class(settings_.threat);
                }
    return value;
}

void KnowledgeBoard::appraise(Squad& group, Handle who, double value, const std::string& threat_class)
{
    group.board.rate(who, value, threat_class);
    for (const Handle member : group.members)
        if (Mind* const own = mind(member))
            own->memory.rate(who, value, threat_class);
}

void KnowledgeBoard::rate(SquadId id, Squad& group, Handle who, const Contact& contact, Handle source)
{
    std::string threat_class;
    const double value = threat_of(group, who, threat_class);
    appraise(group, who, value, threat_class);
    // It turned out to be somebody to be careful with.
    if (group.warned[who].due(settings_.threat, value, threat_class, now_))
    {
        Contact spotted = contact;
        spotted.threat = value;
        spotted.threat_class = threat_class;
        publish_contact("contact.new", source, id, spotted);
    }
}

void KnowledgeBoard::begin_report(Handle soldier, SquadId id, const Contact& contact)
{
    Report report;
    report.speaker = soldier;
    report.squad = id;
    report.contact = contact;
    report.emitted = now_;
    report.due = now_ + speak_delay(settings_.propagation, luck(soldier));
    if (!reports_.say(settings_.propagation, report) || !kernel_->wanted("knowledge.saying"))
        return;
    Event saying = event("knowledge.saying", soldier, contact.who, id);
    saying.at(contact.position);
    saying.set("due", report.due);
    kernel_->publish(std::move(saying));
}

void KnowledgeBoard::onto_board(SquadId id, Squad& group, const Perception& perception, Handle source)
{
    if (yielded_.contains(perception.who))
        return;
    Contact before;
    const bool known = group.board.contact(settings_.memory, perception.who, now_, before);
    const ContactChange change = group.board.perceive(settings_.memory, perception);
    if (!change.taken)
        return;
    if (perception.confidence >= alert_.report_contact)
        group.ladder.contact(perception.position, now_);
    else
        group.ladder.told(alert_, perception.confidence, perception.position, now_);
    Contact contact;
    contact_of_squad(id, perception.who, contact);
    if (known && change.moved && !change.reacquired)
        publish_contact("contact.moved", source, id, contact);
    // Repeating an old sighting is no new sign.
    if (!known || perception.time > before.perceived)
        group.search.evidence(settings_.search, contact, contact.visible, now_);
    if (kernel_->wanted("knowledge.squad_learned"))
        publish_contact("knowledge.squad_learned", source, id, contact);
}

void KnowledgeBoard::deliver(const Report& report)
{
    Squad* const group = squad(report.squad);
    if (!group || !mind(report.speaker) || yielded_.contains(report.contact.who))
        return;
    const Perception heard = heard_from(settings_.propagation, report.contact, report.speaker, report.emitted);
    int listeners = 0;
    const std::vector<Handle> members = group->members;
    for (const Handle member : members)
    {
        if (member == report.speaker || (report.receiver != kNoHandle && member != report.receiver) ||
            !hears(member, report.speaker))
            continue;
        ++listeners;
        take(member, *mind(member), heard, false);
        if (world_.deliver)
            world_.deliver(member, report.speaker, heard.who, heard.position);
    }
    if (listeners == 0)
        return;
    onto_board(report.squad, *group, heard, report.speaker);
    if (!kernel_->wanted("knowledge.told"))
        return;
    Event told = event("knowledge.told", report.speaker, heard.who, report.squad);
    told.at(heard.position);
    told.set("listeners", static_cast<double>(listeners));
    told.set("confidence", heard.confidence);
    told.set("error", static_cast<double>(heard.error_radius));
    told.set("hops", static_cast<double>(heard.hops));
    kernel_->publish(std::move(told));
}

void KnowledgeBoard::deliver(const Worry& worry)
{
    Squad* const group = squad(worry.squad);
    if (!group || !mind(worry.speaker))
        return;
    bool heard = group->leader == worry.speaker;
    for (const Handle member : group->members)
        if (member != worry.speaker && hears(member, worry.speaker))
        {
            mind(member)->ladder.told(alert_, worry.suspicion, worry.where, now_, worry.search);
            heard = true;
        }
    if (heard)
        group->ladder.told(alert_, worry.suspicion, worry.where, now_, worry.search);
}

void KnowledgeBoard::noise(Handle soldier, std::string_view stimulus, const Vec3& where, double gap_to,
                           const Vec3* heard_from, double range)
{
    Mind* const own = mind(soldier);
    if (!own || !ready() || yielded_.contains(soldier) ||
        !own->ladder.stimulus(alert_, stimulus, static_cast<float>(gap_to), 1, where, now_, range,
                              area_at(where)))
        return;
    if (heard_from)
        own->ladder.look_at(*heard_from, now_);
    voice(soldier, *own, stimulus, where);
}

void KnowledgeBoard::mark_area(const std::string& id, const MarkedArea& area)
{
    areas_[id] = area;
}

bool KnowledgeBoard::unmark_area(const std::string& id)
{
    return areas_.erase(id) > 0;
}

AreaWeight KnowledgeBoard::area_at(const Vec3& where) const
{
    // The smallest one says it best: a vault inside a base.
    const MarkedArea* best = nullptr;
    for (const auto& [id, area] : areas_)
        if (area.holds(where) && (!best || area.room() < best->room()))
            best = &area;
    return best ? best->weight : AreaWeight{};
}

void KnowledgeBoard::note_stimulus(Handle member, std::string_view stimulus, const Vec3& where, double strength)
{
    Mind* const own = mind(member);
    if (!own || !ready() || yielded_.contains(member))
        return;
    Vec3 here;
    const float far_off = world_.place && world_.place(member, here) ? distance(here, where) : 0.0f;
    if (own->ladder.stimulus(alert_, stimulus, far_off, strength, where, now_, 0, area_at(where)))
        voice(member, *own, stimulus, where);
}

void KnowledgeBoard::voice(Handle soldier, Mind& own, std::string_view stimulus, const Vec3& where)
{
    const auto row = alert_.stimuli.find(stimulus);
    const AlertState state = own.ladder.state(alert_, now_);
    if (row == alert_.stimuli.end() || row->second.says.empty() || downed_.contains(soldier) ||
        state.level == AlertLevel::combat || state.suspicion < alert_.relaxed_below ||
        (own.ever_voiced && now_ - own.voiced < alert_.publish_interval))
        return;
    own.voiced = now_;
    own.ever_voiced = true;
    Event said = event(row->second.says, soldier, kNoHandle, own.squad);
    said.at(where);
    said.set("suspicion", state.suspicion * 100);
    said.set("stimulus", stimulus);
    if (!row->second.sense.empty())
        said.set("sense", std::string_view(row->second.sense));
    kernel_->publish(std::move(said));
    if (own.squad == kNoSquad)
        return;
    Worry worry;
    worry.speaker = soldier;
    worry.squad = own.squad;
    worry.suspicion = state.suspicion;
    worry.search = state.search;
    worry.where = where;
    worry.due = now_ + speak_delay(settings_.propagation, luck(soldier));
    worries_.push_back(worry);
}

double KnowledgeBoard::heard_within(std::string_view what) const
{
    const auto row = settings_.observations.rows.find(what);
    return row != settings_.observations.rows.end() ? row->second.heard_within : 0;
}

bool KnowledgeBoard::witness(Handle soldier, Handle player, std::string_view what, const Vec3& where, bool in_sight,
                             double amount, Handle victim)
{
    const Mind* const own = mind(soldier);
    if (!own || !ready() || yielded_.contains(soldier) || yielded_.contains(player))
        return false;
    Vec3 here = where;
    if (world_.place)
        world_.place(soldier, here);
    // The eye goes the straight way, a sound the open one.
    const float far_off = in_sight ? distance(here, where) : sound_gap(where, here);
    Observation seen;
    if (!perceivable(settings_.observations, what, in_sight, far_off, seen.by))
        return false;
    seen.observer = soldier;
    seen.squad = own->squad;
    seen.player = player;
    seen.time = now_;
    seen.what = std::string(what);
    seen.amount = amount;
    seen.victim = victim;
    seen.position = where;
    seen.confidence = seen.by == KnownBy::seen ? settings_.memory.seen_confidence : settings_.memory.heard_confidence;
    if (seen.by == KnownBy::heard)
        seen.error_radius = far_off * static_cast<float>(settings_.observations.heard_error_share);
    note_observation(seen);
    return true;
}

void KnowledgeBoard::note_observation(const Observation& observation)
{
    if (!ready())
        return;
    const auto row = settings_.observations.rows.find(observation.what);
    if (row == settings_.observations.rows.end() || observation.player == kNoHandle)
        return;
    Observation record = observation;
    if (const Mind* const own = mind(record.observer); own && record.squad == kNoSquad)
        record.squad = own->squad;
    if (SeenWeapon held; record.weapon_class.empty() && seen_weapon(record.squad, record.player, held))
        record.weapon_class = held.weapon_class;
    // The same thing again within the interval is no new record, but every shot leaves the magazine.
    const std::string& effect = row->second.effect;
    const bool fresh = log_.add(settings_.observations, record);
    // Whoever notices it learns from it, also when a mate he cannot hear wrote it down first.
    for (const Handle knower : told_by(record.observer))
        learn(mind(knower)->lessons[record.player], record, row->second);
    if (!fresh && effect != "shot")
        return;
    Squad* const group = squad(record.squad);
    if (group)
    {
        ResourceModel& means = group->resources[record.player];
        if (effect == "shot")
        {
            // The further off and the more of them shoot, the less sure the count.
            double others = 0;
            for (const auto& [who, time] : shot_)
                if (who != record.player && record.time - time <= settings_.resources.shooting_window)
                    others += 1;
            Vec3 here = record.position;
            if (world_.place)
                world_.place(record.observer, here);
            const double off = std::min(
                1.0, static_cast<double>(distance(here, record.position)) / settings_.resources.miscount_distance +
                         others * settings_.resources.miscount_per_shooter);
            const double error = off > 0 ? off * (2 * kernel_->stream("knowledge.count", record.observer).real() - 1)
                                         : 0.0;
            means.shot(record.time, record.amount * (1 + error));
            shot_[record.player] = record.time;
        }
        if (!fresh)
            return;
        group->noted[record.player][record.what] = {record.time, record.confidence, record.amount};
        if (effect == "reload")
        {
            means.reload(record.time);
            moment("knowledge.reloading", record, means.estimate(settings_.resources, record.time).reload_left);
        }
        else if (effect == "heal")
        {
            means.heal(record.time, record.amount);
            moment("knowledge.healing", record, means.estimate(settings_.resources, record.time).heal_left);
        }
        else if (effect == "heal_stop")
            means.heal_stopped(settings_.resources, record.time);
        else if (effect == "shield")
        {
            const bool broken = means.estimate(settings_.resources, record.time).shield_broken > 0;
            means.shield(record.amount, record.time);
            if (record.amount <= 0 && !broken)
                moment("knowledge.shield_broken", record, settings_.resources.shield_recovery);
        }
        else if (effect == "hit")
        {
            means.hit(settings_.resources, record.time);
            if (group->plan.against == record.player)
                group->plan.hits += 1;
        }
        else if (effect == "ability")
            means.ability(record.time);
        Contact known;
        if (group->board.contact(settings_.memory, record.player, now_, known) ||
            contact_of_member(record.observer, record.player, known))
            rate(record.squad, *group, record.player, known, record.observer);
    }
    if (!fresh)
        return;
    const auto publish = [&](const std::string& kind) {
        Event told = event(kind, record.observer, record.player, record.squad);
        told.at(record.position);
        told.set("amount", record.amount);
        told.set("error", static_cast<double>(record.error_radius));
        told.set("confidence", record.confidence);
        if (record.victim != kNoHandle)
            told.set("victim", static_cast<double>(record.victim));
        told.set("what", std::string_view(record.what));
        told.set("by", std::string_view(known_by_name(record.by)));
        if (!record.weapon_class.empty())
            told.set("weapon_class", std::string_view(record.weapon_class));
        kernel_->publish(std::move(told));
    };
    if (kernel_->wanted("knowledge.observation"))
        publish("knowledge.observation");
    if (log_.remark(settings_.observations, record, luck(record.observer)))
        publish("player_action." + record.what);
    if (!group)
        return;
    // What this means for the squad is told in the same tick.
    std::vector<Event> said;
    judge(record.squad, *group, record.player, contacts_of_squad(record.squad), said);
    for (Event& one : said)
        kernel_->publish(std::move(one));
}

void KnowledgeBoard::aimed_at(Handle opponent, Handle soldier, bool on_him)
{
    const Mind* const own = mind(soldier);
    if (!own || opponent == kNoHandle || !ready())
        return;
    if (!on_him && !awareness_.contains({opponent, soldier}))
        return;
    Contact known;
    const bool in_sight = own->memory.contact(settings_.memory, opponent, now_, known) && known.visible;
    if (!awareness_[{opponent, soldier}].aimed(settings_.awareness, on_him, in_sight, now_))
        return;
    Event told = event("knowledge.pre_aimed", soldier, opponent, own->squad);
    if (known.who == opponent)
        told.at(known.position);
    kernel_->publish(std::move(told));
}

void KnowledgeBoard::looked_at(Handle opponent, Handle soldier, double strength)
{
    if (mind(soldier) && opponent != kNoHandle && ready())
        awareness_[{opponent, soldier}].looked_at(settings_.awareness, now_, strength);
}

void KnowledgeBoard::gave_away(Handle opponent, Handle soldier)
{
    if (mind(soldier) && opponent != kNoHandle && ready())
        awareness_[{opponent, soldier}].heard(settings_.awareness, now_);
}

void KnowledgeBoard::update_sight(SquadId id, Squad& group)
{
    std::map<Handle, Handle> now_seen;
    std::map<Handle, float> nearest;
    // Of several who see him the nearest speaks of him, else the first of the list would speak for all of them.
    for (const Handle member : group.members)
        if (const Mind* const own = mind(member))
            for (const Contact& contact : own->memory.contacts(settings_.memory, now_))
            {
                if (!contact.visible)
                    continue;
                Vec3 here = contact.position;
                const float away = world_.place && world_.place(member, here) ? distance(here, contact.position)
                                                                             : std::numeric_limits<float>::max();
                const auto [known, fresh] = nearest.try_emplace(contact.who, away);
                if (!fresh && away >= known->second)
                    continue;
                known->second = away;
                now_seen[contact.who] = member;
            }
    Contact contact;
    for (const auto& [who, seer] : now_seen)
    {
        const bool seen_before = !group.sighted.insert(who).second;
        if (seen_before && !group.in_sight.contains(who) && contact_of_member(seer, who, contact))
            publish_contact("contact.reacquired", seer, id, contact);
    }
    for (const auto& [who, seer] : group.in_sight)
        if (!now_seen.contains(who) && (contact_of_member(seer, who, contact) || contact_of_squad(id, who, contact)))
            publish_contact("contact.lost", mind(seer) ? seer : group.leader, id, contact);
    group.in_sight = std::move(now_seen);
    for (auto called = group.called.begin(); called != group.called.end();)
    {
        const bool known = contact_of_squad(id, *called, contact) ||
                           std::any_of(group.members.begin(), group.members.end(), [&](Handle member) {
                               return contact_of_member(member, *called, contact);
                           });
        if (!known)
        {
            forget_means(id, group, *called);
            group.sighted.erase(*called);
            group.resources.erase(*called);
            group.warned.erase(*called);
            for (const Handle member : group.members)
                if (Mind* const own = mind(member))
                    if (const auto lessons = own->lessons.find(*called); lessons != own->lessons.end())
                        lessons->second.threat = {};
            group.favours.erase(*called);
        }
        called = known ? std::next(called) : group.called.erase(called);
    }
}

void KnowledgeBoard::update_alert(Handle soldier, Mind& own)
{
    const AlertLevel before = own.ladder.reported();
    if (own.ladder.update(alert_, now_))
        alert_event("alert.changed", soldier, own.squad, before, own.ladder.state(alert_, now_));
}

void KnowledgeBoard::squad_alert_changed(SquadId id, const Squad& group, AlertLevel before)
{
    const AlertState after = group.ladder.state(alert_, now_);
    alert_event("alert.squad_changed", group.leader, id, before, after);
    // The kind a voice line exists for. Suspicion is voiced by the soldier who had the reason.
    if (after.level == AlertLevel::combat)
        alert_event("alert.combat", group.leader, id, before, after);
}

void KnowledgeBoard::searching(Squad& group, bool on)
{
    group.ladder.searching(on);
    for (const Handle member : group.members)
        if (Mind* const own = mind(member))
            own->ladder.searching(on);
}

void KnowledgeBoard::stand_down(Squad& group)
{
    group.ladder.stand_down(alert_, now_);
    for (const Handle member : group.members)
        if (Mind* const own = mind(member))
            own->ladder.stand_down(alert_, now_);
}

void KnowledgeBoard::update_search(SquadId id, Squad& group)
{
    // Whom something disturbed there before does not give up as soon.
    SearchSettings patient = settings_.search;
    const double longer = group.ladder.state(alert_, now_).search;
    patient.give_up_after *= longer;
    patient.least_duration *= longer;
    if (!group.search.update(patient, now_))
        return;
    const SearchState state = group.search.state(settings_.search);
    if (state.phase == SearchPhase::none)
        return;
    searching(group, state.phase == SearchPhase::running);
    if (state.phase == SearchPhase::given_up || state.phase == SearchPhase::cleared)
    {
        stand_down(group);
        kernel_->publish(event("alert.stand_down", group.leader, kNoHandle, id));
    }
    Event changed = event("search." + std::string(search_name(state.phase)), group.leader, state.target, id);
    changed.set("uncertainty", state.uncertainty);
    changed.set("seconds", now_ - state.started);
    kernel_->publish(std::move(changed));
    if (state.phase == SearchPhase::given_up)
        kernel_->publish(event("alert.still_near", group.leader, state.target, id));
}

void KnowledgeBoard::tick(double now_time)
{
    if (!ready())
        return;
    now_ = now_time;
    for (const Report& report : reports_.take_due(now_))
        deliver(report);
    std::vector<Worry> due;
    std::erase_if(worries_, [&](const Worry& worry) {
        if (worry.due > now_)
            return false;
        due.push_back(worry);
        return true;
    });
    for (const Worry& worry : due)
        deliver(worry);
    run_shakes();

    for (auto& [soldier, own] : minds_)
    {
        const std::vector<Handle> lost = own.memory.update(settings_.memory, now_);
        Contact contact;
        if (own.squad == kNoSquad)
            for (const Handle who : lost)
                if (own.memory.contact(settings_.memory, who, now_, contact))
                    publish_contact("contact.lost", soldier, kNoSquad, contact);
    }
    for (auto& [id, group] : squads_)
    {
        group.board.update(settings_.memory, now_);
        update_sight(id, group);
        update_beliefs(id, group);
        update_search(id, group);
        const AlertLevel before = group.ladder.reported();
        if (group.ladder.update(alert_, now_))
            squad_alert_changed(id, group, before);
    }
    for (auto& [soldier, own] : minds_)
        update_alert(soldier, own);
    update_moves();
    update_weak();
    log_.prune(settings_.observations, now_);
}

bool KnowledgeBoard::tell_member(Handle soldier, Handle who, const Vec3& position, float error_radius,
                                 double confidence)
{
    Mind* const own = mind(soldier);
    if (!own || !ready() || who == kNoHandle || yielded_.contains(who))
        return false;
    Perception told;
    told.who = who;
    told.position = position;
    told.error_radius = error_radius;
    told.time = now_;
    told.confidence = confidence;
    told.by = KnownBy::script;
    Contact before;
    if (own->memory.contact(settings_.memory, who, now_, before) && before.visible)
        return false; // he sees it himself and believes his eyes
    // A script may know better than an old report, so what it says replaces that instead of losing to it.
    own->memory.forget(who);
    take(soldier, *own, told, true);
    if (world_.deliver)
        world_.deliver(soldier, kNoHandle, who, position);
    return true;
}

bool KnowledgeBoard::tell_squad(SquadId id, Handle who, const Vec3& position, float error_radius, double confidence)
{
    Squad* const group = squad(id);
    if (!group || !ready() || who == kNoHandle || yielded_.contains(who))
        return false;
    Contact held;
    if (contact_of_squad(id, who, held) && held.visible)
        return false;
    Perception told;
    told.who = who;
    told.position = position;
    told.error_radius = error_radius;
    told.time = now_;
    told.confidence = confidence;
    told.by = KnownBy::script;
    group->board.forget(who);
    onto_board(id, *group, told, kNoHandle);
    if (contact_of_squad(id, who, held))
        announce(group->leader, id, *group, held);
    // Everybody was told at once, so nobody has to say it.
    for (const Handle member : group->members)
    {
        Mind* const own = mind(member);
        Contact his;
        if (!own || (own->memory.contact(settings_.memory, who, now_, his) && his.visible))
            continue;
        own->memory.forget(who);
        take(member, *own, told, false);
        if (world_.deliver)
            world_.deliver(member, kNoHandle, who, position);
    }
    return true;
}

void KnowledgeBoard::forget_member(Handle soldier, Handle who)
{
    Mind* const own = mind(soldier);
    if (!own || !ready())
        return;
    own->memory.forget(who);
    if (world_.erase)
        world_.erase(soldier, who);
    Event forgot = event("knowledge.forgot", soldier, who, own->squad);
    kernel_->publish(std::move(forgot));
}

void KnowledgeBoard::forget_squad(SquadId id, Handle who)
{
    Squad* const group = squad(id);
    if (!group || !ready())
        return;
    for (const Handle member : group->members)
        forget_member(member, who);
    drop_contact(id, *group, who);
    kernel_->publish(event("knowledge.squad_forgot", kNoHandle, who, id));
}

bool KnowledgeBoard::forget_fact(SquadId id, std::string_view kind, std::uint64_t subject)
{
    Squad* const group = squad(id);
    return group && group->board.forget_fact(kind, subject);
}

void KnowledgeBoard::order_alert(Handle soldier, AlertLevel level, const Vec3* where)
{
    Mind* const own = mind(soldier);
    if (!own || !ready())
        return;
    Vec3 cause;
    if (where)
        cause = *where;
    else if (const AlertState state = own->ladder.state(alert_, now_); state.has_cause)
        cause = state.cause;
    else if (world_.place)
        world_.place(soldier, cause);
    const AlertLevel before = own->ladder.reported();
    own->ladder.command(alert_, level, cause, now_);
    if (own->ladder.update(alert_, now_))
        alert_event("alert.changed", soldier, own->squad, before, own->ladder.state(alert_, now_));
}

void KnowledgeBoard::order_squad_alert(SquadId id, AlertLevel level, const Vec3* where)
{
    Squad* const group = squad(id);
    if (!group || !ready())
        return;
    if (level != AlertLevel::combat && group->search.state(settings_.search).phase == SearchPhase::running)
        end_search(id);
    for (const Handle member : group->members)
        order_alert(member, level, where);
    const AlertLevel before = group->ladder.reported();
    const AlertState state = group->ladder.state(alert_, now_);
    Vec3 cause = state.cause;
    if (where)
        cause = *where;
    else if (!state.has_cause && world_.place)
        world_.place(group->leader, cause);
    group->ladder.command(alert_, level, cause, now_);
    if (group->ladder.update(alert_, now_))
        squad_alert_changed(id, *group, before);
}

void KnowledgeBoard::set_suspicion(Handle soldier, double suspicion)
{
    if (Mind* const own = mind(soldier))
        own->ladder.assume(suspicion, now_);
}

void KnowledgeBoard::set_squad_suspicion(SquadId id, double suspicion)
{
    if (Squad* const group = squad(id))
        group->ladder.assume(suspicion, now_);
}

void KnowledgeBoard::look_at(Handle soldier, const Vec3& where)
{
    if (Mind* const own = mind(soldier))
        own->ladder.look_at(where, now_);
}

void KnowledgeBoard::assume_resources(SquadId id, Handle who, const ResourceEstimate& estimate)
{
    if (Squad* const group = squad(id))
        group->resources[who].assume(settings_.resources, estimate, now_);
}

void KnowledgeBoard::assume_awareness(Handle opponent, Handle soldier, double level)
{
    if (mind(soldier))
        awareness_[{opponent, soldier}].assume(level, now_);
}

bool KnowledgeBoard::feed_habit(Handle player, const std::string& what, SquadId id)
{
    const auto row = settings_.observations.rows.find(what);
    if (row == settings_.observations.rows.end() || row->second.habit.empty())
        return false;
    for (const Handle soldier : people(id))
        if (Mind* const own = mind(soldier))
            own->lessons[player].habits.add(settings_.habits, row->second.habit, what, now_);
    return true;
}

bool KnowledgeBoard::observable(std::string_view what) const
{
    return settings_.observations.rows.contains(what);
}

bool KnowledgeBoard::is_stimulus(std::string_view name) const
{
    return alert_.stimuli.contains(name);
}

bool KnowledgeBoard::is_fact(std::string_view kind) const
{
    return settings_.memory.facts.contains(kind);
}

bool KnowledgeBoard::give_up_search(SquadId id)
{
    Squad* const group = squad(id);
    if (!group || !ready() || !group->search.give_up())
        return false;
    update_search(id, *group);
    return true;
}

bool KnowledgeBoard::report_sector(SquadId id, std::uint32_t sector)
{
    Squad* const group = squad(id);
    if (!group || !ready())
        return false;
    for (const SearchSector& known : group->search.state(settings_.search).sectors)
        if (known.id == sector && known.clear)
        {
            sector_said(id, *group, sector, group->leader);
            return true;
        }
    return false;
}

bool KnowledgeBoard::say(Handle speaker, Handle who)
{
    const Mind* const own = mind(speaker);
    Contact contact;
    if (!own || !ready() || own->squad == kNoSquad || yielded_.contains(speaker) ||
        downed_.contains(speaker) || !contact_of_member(speaker, who, contact))
        return false;
    begin_report(speaker, own->squad, contact);
    return true;
}

std::vector<Handle> KnowledgeBoard::soldiers() const
{
    std::vector<Handle> result;
    for (const auto& [soldier, own] : minds_)
        result.push_back(soldier);
    return result;
}

std::vector<SquadId> KnowledgeBoard::squads() const
{
    std::vector<SquadId> result;
    for (const auto& [id, group] : squads_)
        result.push_back(id);
    return result;
}

bool KnowledgeBoard::has_squad(SquadId id) const
{
    return squads_.contains(id);
}

SquadId KnowledgeBoard::squad_of(Handle soldier) const
{
    const Mind* const own = mind(soldier);
    return own ? own->squad : kNoSquad;
}

bool KnowledgeBoard::comms(Handle soldier) const
{
    const Mind* const own = mind(soldier);
    return own && own->comms;
}

std::vector<Fact> KnowledgeBoard::facts(SquadId id) const
{
    const Squad* const group = squad(id);
    return group ? group->board.facts(settings_.memory, {}, now_) : std::vector<Fact>();
}

std::vector<Handle> KnowledgeBoard::players() const
{
    std::set<Handle> known;
    for (const auto& [soldier, own] : minds_)
        for (const auto& [player, lessons] : own.lessons)
            if (!lessons.habits.empty())
                known.insert(player);
    return {known.begin(), known.end()};
}

std::vector<std::pair<Handle, ResourceEstimate>> KnowledgeBoard::all_resources(SquadId id) const
{
    std::vector<std::pair<Handle, ResourceEstimate>> result;
    if (const Squad* const group = squad(id))
        for (const auto& [who, model] : group->resources)
            result.emplace_back(who, model.estimate(settings_.resources, now_));
    return result;
}

std::vector<std::pair<Handle, Awareness>> KnowledgeBoard::all_awareness(Handle soldier) const
{
    std::vector<std::pair<Handle, Awareness>> result;
    for (const auto& [key, model] : awareness_)
        if (key.second == soldier)
            result.emplace_back(key.first, model.state(settings_.awareness, now_));
    return result;
}

std::vector<Observation> KnowledgeBoard::all_observations(double since) const
{
    return log_.since(since);
}

std::vector<Threat> KnowledgeBoard::threats_of_member(Handle member) const
{
    const Mind* const own = mind(member);
    return own ? own->memory.threats(settings_.memory, now_) : std::vector<Threat>();
}

std::vector<Threat> KnowledgeBoard::threats_of_squad(SquadId id) const
{
    const Squad* const group = squad(id);
    return group ? group->board.threats(settings_.memory, now_) : std::vector<Threat>();
}

std::vector<Contact> KnowledgeBoard::contacts_of_member(Handle member) const
{
    const Mind* const own = mind(member);
    return own ? own->memory.contacts(settings_.memory, now_) : std::vector<Contact>();
}

std::vector<Contact> KnowledgeBoard::contacts_of_squad(SquadId id) const
{
    const Squad* const group = squad(id);
    if (!group)
        return {};
    std::vector<Contact> result = group->board.contacts(settings_.memory, now_);
    for (Contact& contact : result)
        contact.visible = group->in_sight.contains(contact.who);
    return result;
}

bool KnowledgeBoard::contact_of_member(Handle member, Handle who, Contact& out) const
{
    const Mind* const own = mind(member);
    return own && own->memory.contact(settings_.memory, who, now_, out);
}

bool KnowledgeBoard::contact_of_squad(SquadId id, Handle who, Contact& out) const
{
    const Squad* const group = squad(id);
    if (!group || !group->board.contact(settings_.memory, who, now_, out))
        return false;
    // The board only holds what was said. Whether somebody sees it now is the members' matter.
    out.visible = std::any_of(group->members.begin(), group->members.end(), [&](Handle member) {
        Contact own;
        return contact_of_member(member, who, own) && own.visible;
    });
    return true;
}

std::vector<Fact> KnowledgeBoard::facts_of_squad(SquadId id, std::string_view kind) const
{
    const Squad* const group = squad(id);
    return group && !kind.empty() ? group->board.facts(settings_.memory, kind, now_) : std::vector<Fact>();
}

AlertState KnowledgeBoard::alert_of_member(Handle member) const
{
    const Mind* const own = mind(member);
    return own ? own->ladder.state(alert_, now_) : AlertState{};
}

AlertState KnowledgeBoard::alert_of_squad(SquadId id) const
{
    const Squad* const group = squad(id);
    return group ? group->ladder.state(alert_, now_) : AlertState{};
}

bool KnowledgeBoard::belief(SquadId id, Handle who, Belief& out) const
{
    const Squad* const group = squad(id);
    Contact contact;
    if (!group || !contact_of_squad(id, who, contact))
        return false;
    const SearchState state = group->search.state(settings_.search);
    if (state.phase == SearchPhase::running && state.target == who)
    {
        out = group->search.belief().result(settings_.search);
        out.lost = true;
        out.since = state.started;
        return true;
    }
    const auto lost = group->lost.find(who);
    if (lost != group->lost.end() && !contact.visible && !lost->second.model.empty())
        out = lost->second.model.result(settings_.search);
    else
    {
        // In sight, or without ground to choose from, the belief is the circle around the last perceived position.
        out = Belief{};
        out.who = who;
        out.places.push_back({0, contact.position, 1, false});
        out.centre = contact.position;
        out.radius = contact.error_radius;
        out.uncertainty = 1 - contact.confidence;
    }
    out.lost = !contact.visible;
    out.since = out.lost && lost != group->lost.end() ? lost->second.since : contact.perceived;
    return true;
}

ResourceEstimate KnowledgeBoard::resources(SquadId id, Handle who) const
{
    if (const Squad* const group = squad(id))
        if (const auto found = group->resources.find(who); found != group->resources.end())
            return found->second.estimate(settings_.resources, now_);
    return {};
}

Awareness KnowledgeBoard::awareness(Handle opponent, Handle soldier) const
{
    const auto found = awareness_.find({opponent, soldier});
    return found != awareness_.end() ? found->second.state(settings_.awareness, now_) : Awareness{};
}

std::vector<Observation> KnowledgeBoard::observations(SquadId id, double since) const
{
    return log_.since(id, since);
}

void KnowledgeBoard::set_squad(SquadId id, Handle leader, const std::vector<Handle>& members)
{
    if (id == kNoSquad || !ready())
        return;
    if (members.empty())
    {
        for (auto& [soldier, own] : minds_)
            if (own.squad == id)
            {
                own.squad = kNoSquad;
                own.ladder.searching(false);
            }
        reports_.end_squad(id);
        log_.end_squad(id);
        std::erase_if(worries_, [&](const Worry& worry) { return worry.squad == id; });
        squads_.erase(id);
        return;
    }
    const bool fresh = !squads_.contains(id);
    Squad& group = squads_[id];
    const std::vector<Handle> before = std::exchange(group.members, members);
    group.leader = leader;
    for (const Handle gone : before)
        if (std::find(members.begin(), members.end(), gone) == members.end())
        {
            group.search.release(gone);
            Mind* const own = mind(gone);
            if (own && own->squad == id)
            {
                own->squad = kNoSquad;
                own->ladder.searching(false);
                reports_.unsaid(gone);
            }
        }
    const bool search_on = group.search.state(settings_.search).phase == SearchPhase::running;
    for (const Handle member : members)
    {
        meet(member);
        Mind& own = *mind(member);
        if (own.squad == id)
            continue;
        own.squad = id;
        own.ladder.searching(search_on);
        if (member == leader)
            continue;
        const std::vector<Contact> his = own.memory.contacts(settings_.memory, now_);
        if (!his.empty() && leader != kNoHandle)
            reports_.brief(settings_.propagation, member, leader, id, his, now_, luck(member));
        // A squad that exists tells the new one what it knows.
        const std::vector<Contact> ours = group.board.contacts(settings_.memory, now_);
        if (!fresh && !ours.empty() && leader != kNoHandle)
            reports_.brief(settings_.propagation, leader, member, id, ours, now_, luck(leader));
    }
    // What the leader knows is what the squad acts on.
    if (const Mind* const head = mind(leader); head && !head->memory.empty())
        group.board.merge(settings_.memory, head->memory, now_);
}

void KnowledgeBoard::set_comms(Handle member, bool works)
{
    Mind* const own = mind(member);
    if (!own || own->comms == works || !kernel_)
        return;
    own->comms = works;
    Event changed = event("knowledge.comms_changed", member, kNoHandle, own->squad);
    changed.set("works", works ? 1.0 : 0.0);
    kernel_->publish(std::move(changed));
}

void KnowledgeBoard::note_fact(SquadId id, const Fact& fact)
{
    Squad* const group = squad(id);
    if (!group || !ready() || !group->board.learn(settings_.memory, fact) || !kernel_->wanted("knowledge.fact"))
        return;
    Event learned = event("knowledge.fact", fact.told_by, kNoHandle, id);
    learned.at(fact.position);
    learned.set("about", static_cast<double>(fact.subject));
    learned.set("value", fact.value);
    learned.set("confidence", fact.confidence);
    learned.set("fact", std::string_view(fact.kind));
    learned.set("by", std::string_view(known_by_name(fact.by)));
    kernel_->publish(std::move(learned));
}

bool KnowledgeBoard::begin_search(SquadId id, Handle target, const std::vector<SearchPlace>& places)
{
    Squad* const group = squad(id);
    Contact last;
    if (!group || !ready() || !contact_of_squad(id, target, last) ||
        !group->search.begin(settings_.search, last, places, now_))
        return false;
    searching(*group, true);
    Event began = event("search.started", group->leader, target, id);
    began.at(last.position);
    began.set("places", static_cast<double>(places.size()));
    began.set("error", static_cast<double>(last.error_radius));
    kernel_->publish(std::move(began));
    return true;
}

SearchState KnowledgeBoard::search(SquadId id) const
{
    const Squad* const group = squad(id);
    return group ? group->search.state(settings_.search) : SearchState{};
}

std::vector<SearchTask> KnowledgeBoard::search_tasks(SquadId id, const std::vector<Handle>& members)
{
    Squad* const group = squad(id);
    if (!group || !ready())
        return {};
    std::vector<Searcher> searchers;
    for (const Handle member : members)
    {
        Searcher searcher;
        searcher.who = member;
        if (world_.place && world_.place(member, searcher.position))
            searchers.push_back(searcher);
    }
    return group->search.tasks(settings_.search, searchers);
}

void KnowledgeBoard::sector_said(SquadId id, Squad& group, std::uint32_t sector, Handle by)
{
    group.search.reported(sector, now_);
    Event done = event("status.sector_clear", by, group.search.state(settings_.search).target, id);
    done.set("sector", static_cast<double>(sector));
    kernel_->publish(std::move(done));
}

void KnowledgeBoard::spot_seen(SquadId id, std::uint32_t place, std::uint32_t spot, Handle by, double see_chance)
{
    Squad* const group = squad(id);
    std::uint32_t sector = 0;
    if (!group || !ready())
        return;
    if (group->search.spot_seen(settings_.search, place, spot, see_chance, sector))
        sector_said(id, *group, sector, by);
    if (!kernel_->wanted("search.spot_seen"))
        return;
    Event looked = event("search.spot_seen", by, kNoHandle, id);
    looked.set("place", static_cast<double>(place));
    looked.set("spot", static_cast<double>(spot));
    looked.set("see_chance", see_chance);
    kernel_->publish(std::move(looked));
}

void KnowledgeBoard::release_search(SquadId id, Handle member)
{
    if (Squad* const group = squad(id))
        group->search.release(member);
}

void KnowledgeBoard::end_search(SquadId id)
{
    Squad* const group = squad(id);
    if (!group || !ready() || group->search.state(settings_.search).phase == SearchPhase::none)
        return;
    const Handle target = group->search.state(settings_.search).target;
    group->search.end();
    searching(*group, false);
    kernel_->publish(event("search.ended", group->leader, target, id));
}
} // namespace npci
