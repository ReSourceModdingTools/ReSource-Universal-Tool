#include "watchdog_core.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <set>

namespace npci
{
namespace
{
constexpr std::size_t kConditionBits = sizeof(Snapshot::conditions) * 8;

bool reached(const Span& span, std::uint64_t decisions, double seconds)
{
    if (!span.set())
        return false;
    return (span.decisions <= 0 || decisions >= static_cast<std::uint64_t>(span.decisions)) &&
           (span.seconds <= 0 || seconds >= span.seconds);
}

// An unset span has no end.
bool inside(const Span& span, std::uint64_t decisions, double seconds)
{
    return (span.decisions <= 0 || decisions <= static_cast<std::uint64_t>(span.decisions)) &&
           (span.seconds <= 0 || seconds <= span.seconds);
}

bool matches(const When& when, const Snapshot& now)
{
    if (!when.states.empty() && std::find(when.states.begin(), when.states.end(), now.state) == when.states.end())
        return false;
    if (std::find(when.not_schedules.begin(), when.not_schedules.end(), now.schedule) != when.not_schedules.end())
        return false;
    bool any = !when.has_any;
    for (int word = 0; word < 3; ++word)
    {
        if ((now.conditions[word] & when.all[word]) != when.all[word])
            return false;
        if ((now.conditions[word] & when.none[word]) != 0)
            return false;
        any = any || (now.conditions[word] & when.any[word]) != 0;
    }
    if (!any)
        return false;
    if (when.has_goal >= 0 && (when.has_goal != 0) != now.has_goal)
        return false;
    if (when.has_enemy >= 0 && (when.has_enemy != 0) != now.has_enemy)
        return false;
    if (when.relocating >= 0 && (when.relocating != 0) != now.relocating)
        return false;
    if (when.fire_held >= 0 && (when.fire_held != 0) != now.fire_held)
        return false;
    if (when.aim_free_below >= 0)
    {
        if (now.aim_target <= 0 || now.aim_free < 0)
            return false;
        if (when.aim_reading_seconds > 0 && now.time - now.aim_time > when.aim_reading_seconds)
            return false;
        if (now.aim_free >= now.aim_target * when.aim_free_below)
            return false;
    }
    return true;
}

double distance(const float a[3], const float b[3])
{
    const double x = static_cast<double>(a[0]) - b[0];
    const double y = static_cast<double>(a[1]) - b[1];
    const double z = static_cast<double>(a[2]) - b[2];
    return std::sqrt(x * x + y * y + z * z);
}

std::string lower(std::string_view text)
{
    std::string out(text);
    for (char& c : out)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

struct Reader
{
    const Build& build;
    Problems& problems;
    Problems& notes;

    void span(const Json& object, const char* name, Span& out, const std::string& where)
    {
        const Json* const value = member(object, name);
        if (!value)
            return;
        if (!value->IsObject())
        {
            problems.push_back(where + ": \"" + name + "\" is not { decisions, seconds }");
            return;
        }
        report_unknown_keys(*value, {"decisions", "seconds"}, where + " " + name, notes);
        integer(*value, "decisions", out.decisions);
        real(*value, "seconds", out.seconds);
        if (out.decisions < 0 || out.seconds < 0 || !out.set())
            problems.push_back(where + ": \"" + name + "\" needs a positive number of decisions or seconds");
    }

    void conditions(const Json& object, const char* name, std::uint32_t bits[3], const std::string& where)
    {
        for (const std::string& condition : texts(object, name))
        {
            const int index = build.condition(condition);
            if (index < 0 || static_cast<std::size_t>(index) >= kConditionBits)
            {
                problems.push_back(where + ": the game build has no condition " + condition);
                continue;
            }
            bits[index / 32] |= 1u << (index % 32);
        }
    }

    void when(const Json& object, const char* name, When& out, const std::string& where)
    {
        const Json* const value = member(object, name);
        if (!value)
            return;
        if (!value->IsObject())
        {
            problems.push_back(where + ": \"" + name + "\" is not an object");
            return;
        }
        report_unknown_keys(
            *value,
            {"states", "not_schedules", "all", "any", "none", "has_goal", "has_enemy", "relocating", "fire_held",
             "still_radius", "no_attack", "aim_free_below", "aim_reading_seconds"},
            where + " " + name, notes);
        for (const std::string& state : texts(*value, "states"))
        {
            const std::vector<std::int64_t>* const numbers = build.list("state." + state);
            if (!numbers)
            {
                problems.push_back(where + ": the game build has no state " + state);
                continue;
            }
            for (const std::int64_t number : *numbers)
                out.states.push_back(static_cast<int>(number));
        }
        for (const std::string& name_of_schedule : texts(*value, "not_schedules"))
            if (const int id = schedule(name_of_schedule, where); id >= 0)
                out.not_schedules.push_back(id);
        conditions(*value, "all", out.all, where);
        conditions(*value, "any", out.any, where);
        conditions(*value, "none", out.none, where);
        out.has_any = (out.any[0] | out.any[1] | out.any[2]) != 0;
        bool yes = false;
        if (flag(*value, "has_goal", yes))
            out.has_goal = yes ? 1 : 0;
        if (flag(*value, "has_enemy", yes))
            out.has_enemy = yes ? 1 : 0;
        if (flag(*value, "relocating", yes))
            out.relocating = yes ? 1 : 0;
        if (flag(*value, "fire_held", yes))
            out.fire_held = yes ? 1 : 0;
        real(*value, "still_radius", out.still_radius);
        flag(*value, "no_attack", out.no_attack);
        real(*value, "aim_free_below", out.aim_free_below);
        real(*value, "aim_reading_seconds", out.aim_reading_seconds);
        if (out.aim_free_below > 1 || out.aim_reading_seconds < 0)
        {
            notes.push_back(where + " " + name + ": aim_free_below is a share, at most 1, and aim_reading_seconds "
                                                 "is 0 or more");
            out.aim_free_below = std::min(out.aim_free_below, 1.0);
            out.aim_reading_seconds = std::max(out.aim_reading_seconds, 0.0);
        }
    }

    int schedule(const std::string& name, const std::string& where)
    {
        const int id = build.schedule(name);
        if (id < 0)
            problems.push_back(where + ": the game build has no schedule " + name);
        return id;
    }

    void step(const Json& json, Step& out, const std::string& where)
    {
        report_unknown_keys(json, {"request", "fallback", "schedule", "needs"}, where, notes);
        std::string word;
        if (text(json, "request", word))
        {
            if (word == "replan")
                out.request = Request::replan;
            else if (word == "change_position")
                out.request = Request::change_position;
            else if (word == "safe_plan")
                out.request = Request::safe_plan;
            else if (word != "none")
                problems.push_back(where + ": unknown request " + word);
        }
        word.clear();
        if (text(json, "fallback", word))
        {
            if (word == "reselect")
                out.fallback = Fallback::reselect;
            else if (word == "mask")
                out.fallback = Fallback::mask;
            else if (word == "prefer")
                out.fallback = Fallback::prefer;
            else if (word != "none")
                problems.push_back(where + ": unknown fallback " + word);
        }
        word.clear();
        if (text(json, "schedule", word))
            out.schedule = schedule(word, where);
        if (out.fallback == Fallback::prefer && out.schedule < 0)
            problems.push_back(where + ": fallback prefer needs a \"schedule\"");
        out.has_needs = member(json, "needs") != nullptr;
        when(json, "needs", out.needs, where);
    }

    void detector(const Json& json, Detector& out, std::size_t index)
    {
        text(json, "id", out.id);
        const std::string where = "detector " + (out.id.empty() ? "#" + std::to_string(index + 1) : out.id);
        if (out.id.empty())
            problems.push_back(where + ": has no \"id\"");
        report_unknown_keys(
            json, {"id", "type", "when", "for", "within", "changes", "count", "path_failed", "ladder", "quiet"},
            where, notes);
        std::string type;
        text(json, "type", type);
        when(json, "when", out.when, where);
        if (type == "sustained")
        {
            out.type = Detector::Type::sustained;
            span(json, "for", out.span, where);
            if (!out.span.set())
                problems.push_back(where + ": a sustained detector needs \"for\"");
        }
        else if (type == "alternation")
        {
            out.type = Detector::Type::alternation;
            span(json, "within", out.span, where);
            integer(json, "changes", out.count);
            // 2 schedules flipping show as A, B, A at the least.
            if (out.count < 3)
                problems.push_back(where + ": \"changes\" must be 3 or more, fewer cannot show a flip back");
        }
        else if (type == "failures")
        {
            out.type = Detector::Type::failures;
            span(json, "within", out.span, where);
            integer(json, "count", out.count);
            flag(json, "path_failed", out.path_failed);
            if (out.count < 1)
                problems.push_back(where + ": \"count\" must be 1 or more");
            if (!out.span.set())
                problems.push_back(where + ": a failures detector needs \"within\"");
        }
        else
            problems.push_back(where + ": unknown type \"" + type + "\"");
        if (out.type != Detector::Type::sustained && (out.when.still_radius >= 0 || out.when.no_attack))
            notes.push_back(where + ": still_radius and no_attack only work in sustained detectors");
        span(json, "quiet", out.quiet, where);
        if (const Json* const ladder = member(json, "ladder"); ladder && ladder->IsArray())
        {
            std::size_t rung = 0;
            for (const Json& entry : ladder->GetArray())
            {
                Step parsed;
                step(entry, parsed, where + " step " + std::to_string(++rung));
                out.ladder.push_back(std::move(parsed));
            }
        }
        if (out.ladder.empty())
            notes.push_back(where + ": has no ladder, so it only reports");
    }
};
} // namespace

bool read_watchdog(std::string_view text_in, const Build& build, WatchdogSettings& out, Problems& problems,
                   Problems& notes)
{
    rapidjson::Document json;
    std::string error;
    const std::size_t before = problems.size();
    if (!parse_json(text_in, json, error))
    {
        problems.push_back("watchdog: " + error);
        return false;
    }
    Reader reader{build, problems, notes};
    WatchdogSettings settings;
    report_unknown_keys(json, {"format", "mode", "log", "exempt", "mask", "protected_selectors", "detectors"},
                        "watchdog", notes);

    std::string mode = "act";
    text(json, "mode", mode);
    if (mode != "act" && mode != "observe")
        problems.push_back("watchdog: \"mode\" is act or observe");
    settings.act = mode == "act";

    if (const Json* const log = member(json, "log"))
    {
        report_unknown_keys(*log, {"each_firing", "summary_seconds"}, "watchdog log", notes);
        flag(*log, "each_firing", settings.log_each_firing);
        real(*log, "summary_seconds", settings.summary_seconds);
    }
    if (const Json* const exempt = member(json, "exempt"))
    {
        report_unknown_keys(*exempt, {"states", "flags", "traversing"}, "watchdog exempt", notes);
        for (const std::string& state : texts(*exempt, "states"))
        {
            if (const std::vector<std::int64_t>* const numbers = build.list("state." + state))
                for (const std::int64_t number : *numbers)
                    settings.exempt_states.push_back(static_cast<int>(number));
            else
                problems.push_back("watchdog exempt: the game build has no state " + state);
        }
        for (const std::string& name : texts(*exempt, "flags"))
        {
            std::int64_t bits = 0;
            if (build.value("flag." + name, bits))
                settings.exempt_flags |= static_cast<std::uint32_t>(bits);
            else
                problems.push_back("watchdog exempt: the game build has no flag " + name);
        }
        flag(*exempt, "traversing", settings.exempt_traversing);
    }
    if (const Json* const mask = member(json, "mask"))
    {
        report_unknown_keys(*mask, {"for", "fail_schedules"}, "watchdog mask", notes);
        reader.span(*mask, "for", settings.mask_span, "watchdog mask");
        for (const std::string& name : texts(*mask, "fail_schedules"))
            settings.fail_schedules.push_back(reader.schedule(name, "watchdog mask"));
    }
    if (const Json* const guarded = member(json, "protected_selectors"))
    {
        report_unknown_keys(*guarded, {"behavior_files", "also"}, "watchdog protected_selectors", notes);
        if (const Json* const files = member(*guarded, "behavior_files"))
        {
            report_unknown_keys(*files, {"folder", "pattern", "block"}, "watchdog behavior_files", notes);
            text(*files, "folder", settings.behavior_folder);
            text(*files, "pattern", settings.behavior_pattern);
            text(*files, "block", settings.behavior_block);
        }
        settings.protected_also = texts(*guarded, "also");
    }

    std::int64_t failed = 0;
    if (build.value("task_status.failed", failed))
        settings.failed_status = static_cast<int>(failed);

    std::set<std::string> ids;
    if (const Json* const detectors = member(json, "detectors"); detectors && detectors->IsArray())
        for (const Json& entry : detectors->GetArray())
        {
            Detector detector;
            reader.detector(entry, detector, settings.detectors.size());
            if (!detector.id.empty() && !ids.insert(detector.id).second)
                problems.push_back("detector " + detector.id + ": the id is used 2 times");
            if (detector.type == Detector::Type::failures && settings.failed_status < 0)
                problems.push_back("detector " + detector.id +
                                   ": the game build does not say which task status is a failure");
            settings.detectors.push_back(std::move(detector));
        }
    else
        problems.push_back("watchdog: there is no \"detectors\" list");

    if (problems.size() != before)
        return false;
    out = std::move(settings);
    return true;
}

const char* name_of(Request request)
{
    switch (request)
    {
    case Request::replan:
        return "replan";
    case Request::change_position:
        return "change_position";
    case Request::safe_plan:
        return "safe_plan";
    default:
        return "none";
    }
}

const char* name_of(Fallback fallback)
{
    switch (fallback)
    {
    case Fallback::reselect:
        return "reselect";
    case Fallback::mask:
        return "mask";
    case Fallback::prefer:
        return "prefer";
    default:
        return "none";
    }
}

std::string selector_key(std::string_view name)
{
    if (const std::size_t scope = name.rfind(':'); scope != name.npos)
        name.remove_prefix(scope + 1);
    std::string key = lower(name);
    constexpr std::string_view prefix = "selectschedule_";
    if (key.size() > prefix.size() && key.compare(0, prefix.size(), prefix) == 0)
        key.erase(0, prefix.size());
    return key;
}

std::vector<std::string> block_selectors(std::string_view behavior_text, std::string_view block)
{
    std::vector<std::string> out;
    const std::string wanted = lower(block);
    bool in_block = false;
    std::size_t at = 0;
    while (at < behavior_text.size())
    {
        const std::size_t end = (std::min)(behavior_text.find('\n', at), behavior_text.size());
        std::string_view line = behavior_text.substr(at, end - at);
        at = end + 1;
        if (const std::size_t comment = line.find("//"); comment != line.npos)
            line = line.substr(0, comment);
        std::vector<std::string_view> words;
        for (std::size_t i = 0; i < line.size();)
        {
            if (std::isspace(static_cast<unsigned char>(line[i])))
            {
                ++i;
                continue;
            }
            std::size_t stop = i;
            while (stop < line.size() && !std::isspace(static_cast<unsigned char>(line[stop])))
                ++stop;
            words.push_back(line.substr(i, stop - i));
            i = stop;
        }
        if (words.empty())
            continue;
        const std::string first = lower(words[0]);
        if (first == "selector")
            in_block = words.size() > 1 && lower(words[1]) == wanted;
        else if (first == "selector_end")
            in_block = false;
        else if (in_block)
            out.emplace_back(words[0]);
    }
    return out;
}

void Watchdog::configure(WatchdogSettings settings)
{
    settings_ = std::move(settings);
    records_.clear();
    fired_.assign(settings_.detectors.size(), 0);
    history_ = 0;
    for (const Detector& detector : settings_.detectors)
        if (detector.type == Detector::Type::alternation)
            history_ = (std::max)(history_, static_cast<std::size_t>(detector.count));
}

void Watchdog::set_protected(const std::vector<std::string>& selectors)
{
    protected_.clear();
    for (const std::string& selector : selectors)
        protected_.push_back(selector_key(selector));
    std::sort(protected_.begin(), protected_.end());
    protected_.erase(std::unique(protected_.begin(), protected_.end()), protected_.end());
}

bool Watchdog::is_protected(std::string_view selector) const
{
    return std::binary_search(protected_.begin(), protected_.end(), selector_key(selector));
}

Watchdog::Record& Watchdog::record_of(const Snapshot& now)
{
    Record& record = records_[now.key];
    if (record.handle != now.handle || record.runs.size() != settings_.detectors.size())
    {
        record = Record{};
        record.handle = now.handle;
        record.runs.resize(settings_.detectors.size());
    }
    return record;
}

void Watchdog::fire(std::size_t index, Record& record, Run& run, const Snapshot& now, std::vector<Firing>& out)
{
    const Detector& detector = settings_.detectors[index];
    Firing firing;
    firing.detector = index;
    firing.id = detector.id;
    firing.rung = run.rung;
    firing.selector = now.selector;
    if (!detector.ladder.empty())
    {
        // The step of this rung, or the nearest earlier one whose needs are met.
        for (std::size_t at = (std::min)(static_cast<std::size_t>(run.rung), detector.ladder.size() - 1);; --at)
        {
            const Step& step = detector.ladder[at];
            if (!step.has_needs || matches(step.needs, now))
            {
                firing.request = step.request;
                firing.fallback = step.fallback;
                firing.schedule = step.schedule;
                break;
            }
            if (at == 0)
                break;
        }
    }
    ++run.rung;
    run.fired = true;
    run.last_fire = Stamp{record.decisions, now.time, now.schedule};
    ++fired_[index];
    out.push_back(std::move(firing));
}

void Watchdog::decision(const Snapshot& now, std::vector<Firing>& out)
{
    Record& record = record_of(now);
    ++record.decisions;

    // Without a span a mask covers the 1 choice that follows it.
    std::erase_if(record.masks, [&](const Mask& mask) {
        const std::uint64_t decisions = record.decisions - mask.since.decision;
        return settings_.mask_span.set() ? reached(settings_.mask_span, decisions, now.time - mask.since.time)
                                         : decisions >= 1;
    });

    const bool exempt =
        std::find(settings_.exempt_states.begin(), settings_.exempt_states.end(), now.state) !=
            settings_.exempt_states.end() ||
        (now.flags & settings_.exempt_flags) != 0 || (settings_.exempt_traversing && now.traversing);

    const bool failed = settings_.failed_status >= 0 && now.task_status == settings_.failed_status;
    const bool new_failure = failed && !record.was_failed;
    record.was_failed = failed;

    // A moment without a schedule between 2 runs of the same schedule is not a change.
    bool changed = false;
    if (now.schedule >= 0 && now.schedule != record.schedule)
    {
        record.schedule = now.schedule;
        if (!exempt && history_ > 0)
        {
            record.changes.push_back(Stamp{record.decisions, now.time, now.schedule, now.selector});
            while (record.changes.size() > history_)
                record.changes.pop_front();
            changed = true;
        }
    }

    if (exempt)
    {
        // What a script, a traverse or death does is not the NPC's own outcome. Rungs are kept.
        for (Run& run : record.runs)
        {
            run.running = false;
            run.events.clear();
        }
        record.changes.clear();
        return;
    }

    for (std::size_t index = 0; index < settings_.detectors.size(); ++index)
    {
        const Detector& detector = settings_.detectors[index];
        Run& run = record.runs[index];
        if (run.fired && run.rung > 0 &&
            reached(detector.quiet, record.decisions - run.last_fire.decision, now.time - run.last_fire.time))
            run.rung = 0;

        switch (detector.type)
        {
        case Detector::Type::sustained:
        {
            if (!matches(detector.when, now))
            {
                run.running = false;
                break;
            }
            const auto restart = [&] {
                run.running = true;
                run.start = Stamp{record.decisions, now.time, now.schedule};
                std::copy(std::begin(now.origin), std::end(now.origin), std::begin(run.anchor));
            };
            if (!run.running)
                restart();
            else if (detector.when.still_radius >= 0 && distance(run.anchor, now.origin) > detector.when.still_radius)
                restart();
            else if (detector.when.no_attack && now.last_attack > run.start.time)
                restart();
            if (reached(detector.span, record.decisions - run.start.decision, now.time - run.start.time))
            {
                fire(index, record, run, now, out);
                run.running = false;
            }
            break;
        }
        case Detector::Type::alternation:
        {
            const std::size_t count = static_cast<std::size_t>(detector.count);
            if (!changed || count < 3 || record.changes.size() < count)
                break;
            const std::size_t first = record.changes.size() - count;
            bool flips = record.changes[first].schedule != record.changes[first + 1].schedule;
            for (std::size_t i = first + 2; flips && i < record.changes.size(); ++i)
                flips = record.changes[i].schedule == record.changes[i - 2].schedule;
            const Stamp& oldest = record.changes[first];
            // 1 selector that goes back and forth while he attacks is an attack in its steps: a burst, the wait for
            // the next one.
            const bool one_attack =
                !oldest.selector.empty() && now.last_attack > oldest.time &&
                std::all_of(record.changes.begin() + static_cast<std::ptrdiff_t>(first), record.changes.end(),
                            [&](const Stamp& change) { return change.selector == oldest.selector; });
            if (flips && !one_attack && inside(detector.span, record.decisions - oldest.decision, now.time - oldest.time) &&
                matches(detector.when, now))
            {
                fire(index, record, run, now, out);
                record.changes.clear();
            }
            break;
        }
        case Detector::Type::failures:
        {
            while (!run.events.empty() && !inside(detector.span, record.decisions - run.events.front().decision,
                                                  now.time - run.events.front().time))
                run.events.pop_front();
            if (new_failure && (!detector.path_failed || now.path_fail != 0) && matches(detector.when, now))
                run.events.push_back(Stamp{record.decisions, now.time, now.schedule});
            if (detector.count > 0 && run.events.size() >= static_cast<std::size_t>(detector.count))
            {
                fire(index, record, run, now, out);
                run.events.clear();
            }
            break;
        }
        }
    }
}

void Watchdog::removed(std::uint64_t key)
{
    records_.erase(key);
}

void Watchdog::clear()
{
    records_.clear();
}

bool Watchdog::add_mask(std::uint64_t key, std::string_view selector, double time)
{
    const auto found = records_.find(key);
    if (found == records_.end() || selector.empty() || is_protected(selector))
        return false;
    std::string name = selector_key(selector);
    Record& record = found->second;
    for (const Mask& mask : record.masks)
        if (mask.selector == name)
            return true;
    record.masks.push_back(Mask{std::move(name), Stamp{record.decisions, time, -1}});
    return true;
}

bool Watchdog::has_masks(std::uint64_t key) const
{
    const auto found = records_.find(key);
    return found != records_.end() && !found->second.masks.empty();
}

bool Watchdog::masked(std::uint64_t key, std::string_view selector) const
{
    const auto found = records_.find(key);
    if (found == records_.end() || found->second.masks.empty())
        return false;
    const std::string name = selector_key(selector);
    for (const Mask& mask : found->second.masks)
        if (mask.selector == name)
            return true;
    return false;
}

void Watchdog::clear_masks(std::uint64_t key)
{
    const auto found = records_.find(key);
    if (found != records_.end())
        found->second.masks.clear();
}

bool Watchdog::chosen(std::uint64_t key, int schedule)
{
    const auto found = records_.find(key);
    if (found == records_.end())
        return false;
    Record& record = found->second;
    const Stamp before = record.choice;
    record.choice = Stamp{};
    if (record.masks.empty())
        return false;
    const std::uint64_t passed = record.decisions - before.decision;
    if (before.schedule >= 0 && (passed == 0 || (passed == 1 && before.schedule == schedule)))
    {
        record.masks.clear();
        return true;
    }
    record.choice = Stamp{record.decisions, 0, schedule};
    return false;
}

void Watchdog::set_preferred(std::uint64_t key, int schedule)
{
    const auto found = records_.find(key);
    if (found != records_.end())
        found->second.preferred = schedule;
}

int Watchdog::take_preferred(std::uint64_t key)
{
    const auto found = records_.find(key);
    if (found == records_.end())
        return -1;
    const int schedule = found->second.preferred;
    found->second.preferred = -1;
    return schedule;
}
} // namespace npci
