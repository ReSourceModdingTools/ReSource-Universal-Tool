#include "bus_core.hpp"

#include <algorithm>
#include <optional>
#include <cmath>
#include <functional>
#include <iterator>

namespace npci
{
namespace
{
// Keys of soldiers and squads share 1 number space.
std::uint64_t soldier_key(Handle who)
{
    return (std::uint64_t{1} << 32) | who;
}

bool read_type(const Json& types, const std::string& kind, std::vector<std::string>& chain, CommType& out,
               Problems& problems)
{
    const std::string where = "type " + kind;
    const Json* const row = member(types, kind.c_str());
    if (!row || !row->IsObject())
    {
        problems.push_back(where + " is missing or not an object");
        return false;
    }
    if (std::find(chain.begin(), chain.end(), kind) != chain.end())
    {
        problems.push_back(where + ": like leads back to itself");
        return false;
    }
    chain.push_back(kind);
    report_unknown_keys(*row,
                        {"like", "priority", "expires", "own_seconds", "squad_seconds", "all_seconds", "reaction",
                         "salience", "net", "obeyed", "cuts_in", "talks_over", "gesture", "instead", "needs", "answer",
                         "answer_chance", "answer_voices", "no_answer", "answers", "facts", "topic",
                         "line_seconds", "off_net"},
                        where, problems);
    std::string like;
    if (text(*row, "like", like) && !read_type(types, like, chain, out, problems))
        return false;
    const bool first = like.empty();
    out.kind = kind;
    read_number(*row, "priority", 0, first, out.priority, where, problems);
    read_number(*row, "expires", 0, first, out.expires, where, problems);
    read_number(*row, "own_seconds", 0, false, out.own_seconds, where, problems);
    read_number(*row, "squad_seconds", 0, false, out.squad_seconds, where, problems);
    read_number(*row, "all_seconds", 0, false, out.all_seconds, where, problems);
    read_number(*row, "line_seconds", 0, false, out.line_seconds, where, problems);
    read_number(*row, "salience", 0, false, out.salience, where, problems);
    read_number(*row, "answer_chance", 0, false, out.answer_chance, where, problems);
    read_span(*row, "reaction", first, out.reaction, where, problems);
    read_span(*row, "answer_voices", false, out.answer_voices, where, problems);
    flag(*row, "net", out.net);
    flag(*row, "obeyed", out.obeyed);
    flag(*row, "cuts_in", out.cuts_in);
    flag(*row, "talks_over", out.talks_over);
    flag(*row, "off_net", out.off_net);
    if (const Json* const signs = member(*row, "gesture"))
    {
        std::string only;
        if (!signs->IsArray() && !text(*row, "gesture", only))
            problems.push_back(where + ": gesture is not a name or a list of names");
        out.gestures = signs->IsArray() ? texts(*row, "gesture") : std::vector<std::string>{only};
        // An empty name takes back what `like` brought along.
        std::erase(out.gestures, std::string());
    }
    text(*row, "topic", out.topic);
    text(*row, "answer", out.answer);
    text(*row, "no_answer", out.no_answer);
    text(*row, "answers", out.answers);
    if (member(*row, "instead"))
        out.instead = texts(*row, "instead");
    if (member(*row, "needs"))
    {
        out.needs.clear();
        read_claims(*row, "needs", out.needs, where, problems);
    }
    read_given(*row, "facts", out.facts, where, problems);
    return true;
}

void read_listens(const Json& list, std::vector<ListenRow>& out, Problems& problems)
{
    std::size_t at = 0;
    for (const Json& row : list.GetArray())
    {
        const std::string where = "listens " + std::to_string(at++);
        report_unknown_keys(row,
                            {"event", "say", "say_from", "speaker", "about", "to", "also", "chance", "when", "facts"},
                            where, problems);
        ListenRow entry;
        if (!text(row, "event", entry.event) || entry.event.empty())
            problems.push_back(where + ": event is missing");
        text(row, "say", entry.say);
        text(row, "say_from", entry.say_from);
        flag(row, "also", entry.also);
        std::string word = "source";
        text(row, "speaker", word);
        if (word == "subject")
            entry.speaker = SpeakerRule::subject;
        else if (word == "source_only")
            entry.speaker = SpeakerRule::source_only;
        else if (word == "leader")
            entry.speaker = SpeakerRule::leader;
        else if (word == "witness")
            entry.speaker = SpeakerRule::witness;
        else if (word != "source")
            problems.push_back(where + ": speaker is not source, source_only, subject, leader or witness");
        word = "subject";
        text(row, "about", word);
        entry.about_source = word == "source";
        if (word != "source" && word != "subject")
            problems.push_back(where + ": about is not source or subject");
        word = "squad";
        text(row, "to", word);
        entry.to_subject = word == "subject";
        if (word != "squad" && word != "subject")
            problems.push_back(where + ": to is not squad or subject");
        read_number(row, "chance", 0, false, entry.chance, where, problems);
        read_claims(row, "when", entry.when, where, problems);
        read_given(row, "facts", entry.facts, where, problems);
        out.push_back(std::move(entry));
    }
}
} // namespace

bool read_bus(const Json& document, BusSettings& out, Problems& problems)
{
    const std::size_t before = problems.size();
    BusSettings settings;
    flag(document, "enabled", settings.enabled);
    flag(document, "mechanical_speaks", settings.mechanical_speaks);
    if (const Json* const timing = member(document, "timing"); timing && timing->IsObject())
    {
        report_unknown_keys(
            *timing,
            {"heard_share", "silent_seconds", "gesture_seconds", "gap", "begin_gap", "answer_gap", "speaker_gap",
             "death_cuts", "line_seconds"},
            "timing", problems);
        read_number(*timing, "line_seconds", 0, false, settings.line_seconds, "timing", problems);
        flag(*timing, "death_cuts", settings.death_cuts);
        read_number(*timing, "heard_share", 0, true, settings.heard_share, "timing", problems);
        read_number(*timing, "silent_seconds", 0, true, settings.silent_seconds, "timing", problems);
        read_number(*timing, "gesture_seconds", 0, true, settings.gesture_seconds, "timing", problems);
        read_span(*timing, "gap", true, settings.gap, "timing", problems);
        read_span(*timing, "begin_gap", true, settings.begin_gap, "timing", problems);
        read_span(*timing, "answer_gap", true, settings.answer_gap, "timing", problems);
        read_span(*timing, "speaker_gap", true, settings.speaker_gap, "timing", problems);
    }
    else
        problems.push_back("timing is missing or not an object");

    const Json* const types = member(document, "types");
    if (types && types->IsObject())
    {
        for (auto at = types->MemberBegin(); at != types->MemberEnd(); ++at)
        {
            const auto& entry = *at;
            CommType row;
            std::vector<std::string> chain;
            const std::string kind = entry.name.GetString();
            if (read_type(*types, kind, chain, row, problems))
                settings.types.emplace(kind, std::move(row));
        }
        for (const auto& [kind, row] : settings.types)
        {
            if (!row.answers.empty() &&
                std::none_of(settings.types.begin(), settings.types.end(),
                             [&](const auto& other) { return kind_matches(other.first, row.answers); }))
                problems.push_back("type " + kind + ": there is no type " + row.answers);
            for (const std::string* const named : {&row.answer, &row.no_answer})
            {
                if (named->empty())
                    continue;
                const auto found = settings.types.find(*named);
                if (found == settings.types.end())
                    problems.push_back("type " + kind + ": there is no type " + *named);
                else if (!found->second.answer.empty())
                    problems.push_back("type " + kind + ": " + *named + " is answered itself, that would never end");
            }
        }
    }
    else
        problems.push_back("types is missing or not an object");

    if (const Json* const list = member(document, "listens"); list && list->IsArray())
        read_listens(*list, settings.listens, problems);
    else
        problems.push_back("listens is missing or not a list");
    if (const Json* const part = member(document, "legibility"); part && part->IsObject())
        read_legibility(*part, settings.legibility, problems);
    else
        problems.push_back("legibility is missing or not an object");
    if (const Json* const part = member(document, "taps"); part && part->IsObject())
        read_taps(*part, settings.taps, problems);
    else
        problems.push_back("taps is missing or not an object");
    if (problems.size() != before)
        return false;
    out = std::move(settings);
    return true;
}

Bus::Bus(Kernel& kernel) : kernel_(kernel)
{
}

void Bus::configure(BusSettings settings)
{
    settings_ = std::move(settings);
    legibility.configure(settings_.legibility);
    taps.configure(settings_.taps);
}

const BusSettings& Bus::settings() const
{
    return settings_;
}

const CommType* Bus::type(std::string_view kind) const
{
    while (!kind.empty())
    {
        if (const auto known = settings_.types.find(kind); known != settings_.types.end())
            return &known->second;
        const std::size_t dot_at = kind.rfind('.');
        kind = dot_at == kind.npos ? std::string_view{} : kind.substr(0, dot_at);
    }
    return nullptr;
}

std::uint64_t Bus::net_of(const Message& message)
{
    const Event& what = message.request.what;
    return what.squad == kNoSquad ? soldier_key(what.source) : what.squad;
}

std::vector<std::string> Bus::line_kinds(const Event& what, const CommType& row) const
{
    std::vector<std::string> kinds{what.kind};
    if (row.kind != what.kind)
        kinds.push_back(row.kind);
    kinds.insert(kinds.end(), row.instead.begin(), row.instead.end());
    return kinds;
}

bool Bus::said_recently(const CommType& row, const Event& what, std::string_view kind, double now) const
{
    const std::string topic = row.topic.empty() ? std::string(kind) : row.topic;
    const auto within = [&](std::uint64_t key, double seconds) {
        const auto known = said_.find({topic, key});
        return seconds > 0 && known != said_.end() && now - known->second < seconds;
    };
    return within(soldier_key(what.source), row.own_seconds) ||
           (what.squad != kNoSquad && within(what.squad, row.squad_seconds)) || within(0, row.all_seconds);
}

bool Bus::line_recent(const Take& take, std::uint64_t key, double seconds, double now) const
{
    const auto known = lines_.find({take.line, key});
    return seconds > 0 && known != lines_.end() && now - known->second < seconds;
}

void Bus::mark(const Event& what, std::string_view kind, double now)
{
    const CommType* const row = type(kind);
    const std::string topic = !row || row->topic.empty() ? std::string(kind) : row->topic;
    said_[{topic, soldier_key(what.source)}] = now;
    if (what.squad != kNoSquad)
        said_[{topic, what.squad}] = now;
    said_[{topic, 0}] = now;
}

CommId Bus::add(BusWorld& world, CommRequest request, double now, double delay, bool nod)
{
    const CommType* const row = settings_.enabled ? type(request.what.kind) : nullptr;
    if (!row || request.what.source == kNoHandle || !world.alive(request.what.source) ||
        (taps.off_net(request.what.source) && !row->off_net))
        return 0;
    if (request.what.squad == kNoSquad)
        request.what.squad = world.squad_of(request.what.source);
    request.what.time = now;
    // Somebody no other module introduced gets his voice with his first word.
    if (director.voice_of(request.what.source) < 0)
        enlist(world, request.what.source, request.what.squad,
               world.speaker(SpeakerRule::leader, request.what) == request.what.source);
    Message message;
    message.id = next_++;
    message.type = row->kind;
    message.priority = request.priority < 0 ? row->priority : request.priority;
    if (request.answers == 0)
        request.answers = answered(*row, request.what);
    message.wait = request.expires_in < 0 ? row->expires : request.expires_in;
    message.not_before = now + delay;
    message.expires = message.wait > 0 ? message.not_before + message.wait : 0;
    message.nod = nod;
    // He says what he already wants to say once, with what is true by then. An order goes its own way: somebody
    // waits for exactly that 1.
    if (!nod && !row->obeyed)
        for (Message& old : waiting_)
        {
            if (old.nod || old.request.what.kind != request.what.kind ||
                old.request.what.source != request.what.source || old.request.what.subject != request.what.subject ||
                old.request.addressees != request.addressees)
                continue;
            const double news = std::max(old.request.what.number("news", 1), request.what.number("news", 1));
            if (on_its_way(old.request.answers))
                request.answers = old.request.answers;
            request.what.set("news", news);
            old.request = std::move(request);
            old.priority = std::max(old.priority, message.priority);
            old.wait = message.wait;
            old.expires = message.expires;
            return old.id;
        }
    message.request = std::move(request);
    waiting_.push_back(std::move(message));
    return waiting_.back().id;
}

CommId Bus::say(BusWorld& world, const CommRequest& request, double now)
{
    return add(world, request, now, 0, false);
}

CommId Bus::hear(BusWorld& world, const Event& event, double now)
{
    // The bus does not answer itself.
    if (!settings_.enabled || kind_matches(event.kind, "comm."))
        return 0;
    // Rows may ask for what the event itself does not say, such as from which side somebody comes.
    std::optional<Event> full;
    const auto fits = [&](const ListenRow& row) {
        if (holds(row.when, event))
            return true;
        if (!full)
        {
            full = event;
            world.add_facts(*full);
        }
        return holds(row.when, *full);
    };
    CommId told = 0;
    for (const ListenRow& row : settings_.listens)
    {
        if (!kind_matches(event.kind, row.event) || !fits(row))
            continue;
        if (const CommId id = tell(world, row, event, now); id != 0)
            told = id;
        if (!row.also)
            break;
    }
    return told;
}

CommId Bus::tell(BusWorld& world, const ListenRow& row, const Event& event, double now)
{
    const Handle speaker = world.speaker(row.speaker, event);
    if (speaker == kNoHandle)
        return 0;
    if (row.chance < 1 && !kernel_.stream("comms.listen", speaker).chance(row.chance))
        return 0;
    CommRequest request;
    request.what = event;
    if (!row.say.empty())
        request.what.kind = row.say;
    if (!row.say_from.empty())
    {
        // The event names it, so what another module adds to its data is said without a row of its own here.
        const std::string named(event.text(row.say_from));
        if (named.empty() && row.say.empty())
            return 0;
        if (!named.empty())
            request.what.kind = row.say.empty() ? named : row.say + "." + named;
    }
    request.what.source = speaker;
    if (row.about_source)
        request.what.subject = event.source;
    request.what.priority = 0;
    row.facts.fill(request.what);
    if (row.to_subject && event.subject != kNoHandle)
        request.addressees.push_back(event.subject);
    return say(world, request, now);
}

LineQuery Bus::query(const BusWorld& world, const Event& what) const
{
    LineQuery out;
    const CommType* const row = settings_.enabled ? type(what.kind) : nullptr;
    if (!row)
        return out;
    Event facts = what;
    row->facts.fill(facts);
    world.add_facts(facts);
    out.duration = settings_.silent_seconds;
    if (holds(row->needs, facts) && !world.mute(what.source))
    {
        const Choice choice = director.find(what.source, line_kinds(facts, *row), facts,
                                            [&](const Take& take) { return world.has_sound(take); });
        if (choice.take)
        {
            out.available = true;
            out.duration = choice.take->duration;
            out.result = choice.result;
            return out;
        }
    }
    if (!row->gestures.empty())
    {
        out.result = CommResult::gesture;
        out.duration = settings_.gesture_seconds;
    }
    return out;
}

bool Bus::cancel(CommId id)
{
    const auto at = std::find_if(waiting_.begin(), waiting_.end(), [id](const Message& row) { return row.id == id; });
    if (at == waiting_.end())
        return false;
    waiting_.erase(at);
    return true;
}

void Bus::leave_net(Handle who, const Vec3& where, double now)
{
    taps.leave_net(who, where, now);
    for (std::size_t i = 0; i < waiting_.size();)
    {
        const CommType* const row = type(waiting_[i].type);
        if (waiting_[i].request.what.source != who || (row && row->off_net))
        {
            ++i;
            continue;
        }
        lose(waiting_[i], "the speaker left the net");
        waiting_.erase(waiting_.begin() + static_cast<std::ptrdiff_t>(i));
    }
}

void Bus::join_net(Handle who)
{
    taps.join_net(who);
}

void Bus::break_off(BusWorld& world, Handle who, std::string_view kind, double now)
{
    for (std::vector<Message>* const list : {&spoken_, &waiting_})
        for (std::size_t i = 0; i < list->size();)
        {
            const Message& message = (*list)[i];
            if (message.request.what.source != who ||
                (!kind.empty() && !kind_matches(message.request.what.kind, kind)))
            {
                ++i;
                continue;
            }
            if (list == &spoken_)
            {
                if (const auto sound = sounds_.find(who); sound != sounds_.end() && now < sound->second)
                    world.stop(who);
                sounds_.erase(who);
                busy_.erase(who);
                nets_.erase(net_of(message));
            }
            lose(message, "it was broken off");
            list->erase(list->begin() + static_cast<std::ptrdiff_t>(i));
        }
}

Event Bus::report(const char* kind, const Message& message) const
{
    const Event& what = message.request.what;
    Event event;
    event.kind = kind;
    event.source = what.source;
    event.subject = what.subject;
    event.squad = what.squad;
    event.position = what.position;
    event.has_position = what.has_position;
    event.set("id", static_cast<double>(message.id));
    event.set("of", std::string_view(what.kind));
    if (message.request.answers != 0)
        event.set("answers", static_cast<double>(message.request.answers));
    return event;
}

void Bus::lose(const Message& message, const char* reason)
{
    Event event = report("comm.lost", message);
    event.set("reason", std::string_view(reason));
    kernel_.publish(std::move(event));
}

CommId Bus::answered(const CommType& row, const Event& reply) const
{
    if (row.answers.empty() || reply.subject == kNoHandle)
        return 0;
    CommId found = 0;
    for (const std::vector<Message>* const list : {&spoken_, &waiting_})
        for (const Message& message : *list)
        {
            const Event& what = message.request.what;
            if (what.source != reply.subject || !kind_matches(what.kind, row.answers))
                continue;
            // 1 message can stand for several orders: `id` is the first of them, `count` how many follow each other.
            if (const double first = what.number("id"), his = reply.number("id");
                first > 0 && his > 0 && (his < first || his >= first + what.number("count", 1)))
                continue;
            found = std::max(found, message.id);
        }
    return found;
}

bool Bus::on_its_way(CommId id) const
{
    const auto is = [id](const Message& message) { return message.id == id; };
    return id != 0 && (std::any_of(spoken_.begin(), spoken_.end(), is) ||
                       std::any_of(waiting_.begin(), waiting_.end(), is));
}

void Bus::heard(const Message& message, double now)
{
    for (Message& reply : waiting_)
    {
        if (reply.request.answers != message.id)
            continue;
        const NumberPair& gap = settings_.answer_gap;
        reply.not_before = std::max(
            reply.not_before, now + kernel_.stream("comms.answer", net_of(message)).range(gap.low, gap.high));
        reply.expires = reply.wait > 0 ? reply.not_before + reply.wait : 0;
    }
}

const char* Bus::silent_because(const CommType& row, const Event& what, double now) const
{
    if (what.number("news", 1) <= 0)
        return "nothing new";
    return said_recently(row, what, what.kind, now) ? "said too recently" : nullptr;
}

bool Bus::too_late_to_speak(const CommType& row, const Message& message) const
{
    const auto rest = rests_.find(message.request.what.source);
    return row.obeyed && !row.cuts_in && message.expires > 0 && rest != rests_.end() && message.expires < rest->second;
}

bool Bus::has_turn(const Message& message, double now) const
{
    const CommType* const row = type(message.type);
    if (message.nod || !row || silent_because(*row, message.request.what, now))
        return true;
    if (speaking(message.request.what.source, now))
        return false;
    if (row->cuts_in || too_late_to_speak(*row, message))
        return true;
    if (const auto rest = rests_.find(message.request.what.source); rest != rests_.end() && now < rest->second)
        return false;
    const auto taken = [&](const auto& times) {
        const auto known = times.find(net_of(message));
        return known != times.end() && now < known->second;
    };
    return !taken(begins_) && (row->talks_over || !taken(nets_));
}

void Bus::begin(BusWorld& world, Message message, double now)
{
    const auto known = settings_.types.find(message.type);
    if (known == settings_.types.end())
        return lose(message, "its kind left the data");
    const CommType& row = known->second;
    Event& what = message.request.what;
    row.facts.fill(what);
    world.add_facts(what);
    Random& random = kernel_.stream("comms.line", what.source);

    const char* reason = "";
    bool may_show = true;
    if (message.nod)
        may_show = false;
    else if (!holds(row.needs, what))
    {
        reason = "it is not true";
        may_show = false;
    }
    else if (const char* const silent = silent_because(row, what, now))
    {
        reason = silent;
        may_show = false;
    }
    else if (too_late_to_speak(row, message))
    {
        reason = "he has just spoken";
        may_show = false;
    }
    if (!may_show && !row.obeyed && !message.nod)
    {
        Event event = report("comm.voiced", message);
        event.set("duration", 0.0).set("result", static_cast<double>(CommResult::dropped));
        event.set("result", std::string_view("dropped")).set("reason", std::string_view(reason));
        kernel_.publish(std::move(event));
        return;
    }

    const double line_seconds = row.line_seconds < 0 ? settings_.line_seconds : row.line_seconds;
    const std::uint64_t net = net_of(message);
    const std::function<bool(const Take&)> has_sound = [&world](const Take& take) { return world.has_sound(take); };
    const std::function<bool(const Take&)> playable = [&](const Take& take) {
        return !line_recent(take, net, line_seconds, now) && world.has_sound(take);
    };
    // Words another squad has just said are taken only when nothing else is left.
    const std::function<bool(const Take&)> stale = [&](const Take& take) {
        return line_recent(take, 0, line_seconds, now);
    };
    std::vector<std::string> kinds = line_kinds(what, row);
    // What may be said instead has its own pause. Else its lines come back under another name.
    kinds.erase(std::remove_if(kinds.begin(), kinds.end(),
                               [&](const std::string& kind) {
                                   const CommType* const other = type(kind);
                                   return other && other != &row && said_recently(*other, what, kind, now);
                               }),
                kinds.end());
    CommResult result = CommResult::dropped;
    double duration = settings_.silent_seconds;
    // Only a voice takes time on the net. A sign keeps the man busy who gives it, silence keeps nobody.
    bool speaks = false;
    Signal signal;
    if (may_show)
    {
        const Audience audience = world.audience(what.source);
        const std::vector<Taps::Receiver> radio =
            row.net && !taps.silent(what.source) ? taps.receivers(what.squad, what.kind)
                                                 : std::vector<Taps::Receiver>{};
        Choice choice;
        choice.reason = "the speaker has no voice";
        if (!world.mute(what.source))
            choice = director.find(what.source, kinds, what, playable);
        // Silence because its words were heard just now does not count as having said it.
        const bool worn = !choice.take && !world.mute(what.source) &&
                          director.find(what.source, line_kinds(what, row), what, has_sound).take;
        reason = worn ? "its lines were said too recently" : choice.reason;
        Intent intent;
        intent.urgent = row.cuts_in;
        intent.who = what.source;
        intent.squad = what.squad;
        intent.salience = row.salience;
        intent.seen = audience.seen;
        intent.heard = audience.heard;
        intent.unaware = audience.unaware;
        intent.awareness = audience.awareness;
        // The plan of a squad says it in words, a script may say it with a number.
        intent.stealth = what.number("stealth") > 0 || what.text("intent") == "stealth";
        intent.has_line = choice.take != nullptr;
        if (!row.gestures.empty())
            intent.gesture = row.gestures[row.gestures.size() > 1 ? random.index(row.gestures.size()) : 0];
        signal = legibility.choose(intent, now);
        speaks = choice.take && signal.voice;
        if (choice.take && !signal.voice)
            reason = signal.reason;
        if (choice.take && signal.voice)
        {
            if (audience.heard || !radio.empty())
            {
                choice = director.pick(what.source, what.squad, kinds, what, playable, random, stale);
                duration = choice.take->duration;
                if (world.play(what.source, *choice.take, audience.heard, radio))
                {
                    result = choice.result;
                    lines_[{choice.take->line, net}] = now;
                    lines_[{choice.take->line, 0}] = now;
                    if (choice.kind != what.kind)
                        mark(what, choice.kind, now);
                    sounds_[what.source] = now + duration;
                    for (const Taps::Receiver& listener : radio)
                    {
                        Event heard = report("tap.heard", message);
                        heard.subject = listener.player;
                        heard.set("duration", duration).set("line", std::string_view(choice.take->line));
                        heard.set("event", std::string_view(choice.take->event));
                        kernel_.publish(std::move(heard));
                    }
                }
                else
                    reason = "the game did not play it";
            }
            else
            {
                // Soldiers out of a player's earshot talk just as long; only the sound is saved.
                duration = choice.take->duration;
                reason = "nobody in earshot";
            }
        }
        if (result == CommResult::dropped && !signal.gesture.empty())
        {
            result = CommResult::gesture;
            duration = std::max(settings_.gesture_seconds, choice.take && signal.voice ? duration : 0.0);
        }
        if (!worn || result != CommResult::dropped)
            mark(what, what.kind, now);
    }

    if (!message.nod)
    {
        const char* const names[] = {"played", "generic", "gesture", "dropped"};
        Event event = report("comm.voiced", message);
        event.set("duration", duration).set("result", static_cast<double>(result));
        event.set("result", std::string_view(names[static_cast<std::size_t>(result)]));
        if (result == CommResult::gesture || result == CommResult::dropped)
            event.set("reason", std::string_view(reason));
        kernel_.publish(std::move(event));
        if (!signal.gesture.empty())
        {
            Event shown = report("comm.gesture", message);
            shown.set("gesture", std::string_view(signal.gesture)).set("pause", signal.pause);
            // He may be on his way. What he says stays true as long as it could have waited for its turn.
            if (message.expires > 0)
                shown.set("until", now + message.expires - message.not_before);
            // Who shows it turns to what he means.
            if (Vec3 place; !shown.has_position && world.believed_place(what, place))
                shown.at(place);
            kernel_.publish(std::move(shown));
        }
        if (speaks || !signal.gesture.empty())
            busy_[what.source] = now + duration;
        if (speaks)
        {
            rests_[what.source] = now + duration + random.range(settings_.speaker_gap.low, settings_.speaker_gap.high);
            begins_[net_of(message)] = now + random.range(settings_.begin_gap.low, settings_.begin_gap.high);
            if (!row.talks_over)
                nets_[net_of(message)] = now + duration + random.range(settings_.gap.low, settings_.gap.high);
        }
    }
    message.heard_at = now + duration * settings_.heard_share + signal.pause;
    spoken_.push_back(std::move(message));
}

void Bus::arrive(BusWorld& world, const Message& message, double now)
{
    const auto known = settings_.types.find(message.type);
    if (known == settings_.types.end())
        return;
    const CommType& row = known->second;
    const Event& what = message.request.what;
    std::vector<Handle> reached;
    for (const Handle who : message.request.addressees.empty() ? world.members(what.squad)
                                                               : message.request.addressees)
        // Without a working radio on both ends only the voice carries.
        if (who != what.source && world.alive(who) && !taps.off_net(who) &&
            ((!taps.silent(who) && !taps.silent(what.source)) || world.in_voice_reach(what.source, who)))
            reached.push_back(who);
    for (const Handle who : reached)
    {
        Event event = what;
        event.kind = row.obeyed ? "comm.obey" : "comm.heard";
        event.time = 0;
        event.priority = 0;
        // `subject` is who it reached, so what the message was about moves to a number.
        if (what.subject != kNoHandle)
            event.set("about", static_cast<double>(what.subject));
        event.subject = who;
        event.set("id", static_cast<double>(message.id)).set("of", std::string_view(what.kind));
        const double delay = kernel_.stream("comms.reaction", who).range(row.reaction.low, row.reaction.high) *
                             std::max(0.0, world.delay_scale(who));
        kernel_.publish_at(now + delay, std::move(event));
    }
    if (row.obeyed && reached.empty())
        lose(message, "nobody is left to hear it");
    if (!row.answer.empty() && reached.empty() && !row.no_answer.empty())
    {
        CommRequest request;
        request.what.kind = row.no_answer;
        request.what.source = what.source;
        request.what.squad = what.squad;
        add(world, std::move(request), now, settings_.answer_gap.high, false);
    }
    if (row.answer.empty() || reached.empty())
        return;
    Random& random = kernel_.stream("comms.answer", net_of(message));
    if (!random.chance(row.answer_chance))
        return;
    // The first few say it, in random order. Everybody else has understood too, without a word.
    const double wanted = std::floor(random.range(row.answer_voices.low, row.answer_voices.high + 1));
    for (double spoken = 0; !reached.empty(); ++spoken)
    {
        const std::size_t at = random.index(reached.size());
        CommRequest request;
        request.what.kind = row.answer;
        request.what.source = reached[at];
        request.what.subject = what.source;
        request.what.squad = what.squad;
        request.what.set("answers", std::string_view(what.kind));
        request.addressees.push_back(what.source);
        request.answers = message.id;
        add(world, std::move(request), now, random.range(settings_.answer_gap.low, settings_.answer_gap.high),
            spoken >= wanted);
        reached.erase(reached.begin() + static_cast<std::ptrdiff_t>(at));
    }
}

void Bus::update(BusWorld& world, double now)
{
    for (auto at = sounds_.begin(); at != sounds_.end();)
    {
        const bool died = !world.alive(at->first);
        if (died && now < at->second && settings_.death_cuts)
        {
            world.stop(at->first);
            busy_.erase(at->first);
        }
        at = died || now >= at->second ? sounds_.erase(at) : std::next(at);
    }

    std::vector<Message> arrived;
    for (std::size_t i = 0; i < spoken_.size();)
    {
        const bool cut = !world.alive(spoken_[i].request.what.source);
        if (!cut && now < spoken_[i].heard_at)
        {
            ++i;
            continue;
        }
        if (cut)
        {
            lose(spoken_[i], "the speaker died");
            nets_.erase(net_of(spoken_[i]));
            begins_.erase(net_of(spoken_[i]));
        }
        else
            arrived.push_back(std::move(spoken_[i]));
        spoken_.erase(spoken_.begin() + static_cast<std::ptrdiff_t>(i));
    }
    for (const Message& message : arrived)
    {
        heard(message, now);
        arrive(world, message, now);
    }

    for (std::size_t i = 0; i < waiting_.size();)
    {
        const Message& message = waiting_[i];
        const char* const reason = !world.alive(message.request.what.source)          ? "the speaker died"
                                   : message.expires > 0 && now > message.expires &&
                                           !on_its_way(message.request.answers)
                                       ? "it waited too long"
                                                                                      : nullptr;
        if (!reason)
        {
            ++i;
            continue;
        }
        lose(message, reason);
        waiting_.erase(waiting_.begin() + static_cast<std::ptrdiff_t>(i));
    }

    // Each round starts the most urgent message that may start. Starting 1 makes its speaker and net busy.
    while (true)
    {
        std::size_t best = waiting_.size();
        for (std::size_t i = 0; i < waiting_.size(); ++i)
        {
            const Message& message = waiting_[i];
            // Nobody answers what is still being said.
            if (now < message.not_before || on_its_way(message.request.answers) || !has_turn(message, now))
                continue;
            if (best == waiting_.size() || message.priority > waiting_[best].priority)
                best = i;
        }
        if (best == waiting_.size())
            break;
        Message message = std::move(waiting_[best]);
        waiting_.erase(waiting_.begin() + static_cast<std::ptrdiff_t>(best));
        begin(world, std::move(message), now);
    }
}

bool Bus::speaking(Handle who, double now) const
{
    const auto known = busy_.find(who);
    return known != busy_.end() && now < known->second;
}

bool Bus::net_busy(SquadId squad, double now) const
{
    const auto known = nets_.find(squad);
    return known != nets_.end() && now < known->second;
}

double Bus::busy_until(Handle who) const
{
    const auto known = busy_.find(who);
    return known == busy_.end() ? 0 : known->second;
}

void Bus::set_busy_until(Handle who, double time)
{
    busy_[who] = time;
}

double Bus::net_free_at(SquadId squad) const
{
    const auto known = nets_.find(squad);
    return known == nets_.end() ? 0 : known->second;
}

void Bus::set_net_free_at(SquadId squad, double time)
{
    nets_[squad] = time;
}

std::vector<CommView> Bus::messages() const
{
    std::vector<CommView> out;
    const auto add_all = [&out](const std::vector<Message>& list, bool said) {
        for (const Message& message : list)
        {
            const Event& what = message.request.what;
            out.push_back({message.id, what.kind, what.source, what.subject, what.squad, message.priority, said,
                           said ? message.heard_at : message.not_before, message.expires});
        }
    };
    add_all(spoken_, true);
    add_all(waiting_, false);
    return out;
}

void Bus::enlist(BusWorld& world, Handle who, SquadId squad, bool leader)
{
    if (who == kNoHandle)
        return;
    if (director.voice_of(who) >= 0 || world.mute(who))
        director.moved(who, squad, leader);
    else
        director.cast(who, squad, leader, kernel_.stream("comms.voice", who), world.own_voice(who));
}

void Bus::set_catalog(Catalog catalog)
{
    director.configure(std::move(catalog),
                       [this](Handle who) -> Random& { return kernel_.stream("comms.voice", who); });
}

void Bus::merged(SquadId from, SquadId into)
{
    for (std::vector<Message>* const list : {&waiting_, &spoken_})
        for (Message& message : *list)
            if (message.request.what.squad == from)
                message.request.what.squad = into;
    taps.merged(from, into);
    squad_ended(from);
}

void Bus::squad_ended(SquadId squad)
{
    nets_.erase(squad);
    begins_.erase(squad);
    director.squad_ended(squad);
    legibility.squad_ended(squad);
    for (auto* const times : {&said_, &lines_})
        for (auto at = times->begin(); at != times->end();)
            at = at->first.second == squad ? times->erase(at) : std::next(at);
}

void Bus::clear()
{
    waiting_.clear();
    spoken_.clear();
    busy_.clear();
    rests_.clear();
    sounds_.clear();
    nets_.clear();
    begins_.clear();
    said_.clear();
    lines_.clear();
    director.clear();
    legibility.clear();
    taps.clear();
}

void Bus::forget(Handle who)
{
    busy_.erase(who);
    rests_.erase(who);
    sounds_.erase(who);
    nets_.erase(soldier_key(who));
    begins_.erase(soldier_key(who));
    director.forget(who);
    legibility.forget(who);
    taps.forget(who);
    const std::uint64_t key = soldier_key(who);
    for (auto* const times : {&said_, &lines_})
        for (auto at = times->begin(); at != times->end();)
            at = at->first.second == key ? times->erase(at) : std::next(at);
}
} // namespace npci
