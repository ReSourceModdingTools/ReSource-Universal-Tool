#include "faces_core.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace npci
{
namespace
{
constexpr double kNever = std::numeric_limits<double>::infinity();
constexpr std::size_t kNone = static_cast<std::size_t>(-1);

bool read_event(const Json& row, const std::string& where, FaceEvent& out, SettingsReport& report)
{
    if (!row.IsObject() || !text(row, "event", out.kind) || out.kind.empty())
    {
        report.errors.push_back(where + " needs an event");
        return false;
    }
    std::string who = "source";
    text(row, "who", who);
    if (who == "subject")
        out.who = FaceOf::subject;
    else if (who == "squad")
        out.who = FaceOf::squad;
    else if (who != "source")
        report.errors.push_back(where + ": who is source, subject or squad");
    if (const Json* const numbers = member(row, "numbers"); numbers && numbers->IsObject())
        for (const auto& [name, range] : json_members(*numbers))
        {
            if (!range.IsArray() || range.Size() != 2)
            {
                report.errors.push_back(where + ": a number is [least, most], null for no bound");
                continue;
            }
            Range bounds;
            if (range[0u].IsNumber())
                bounds.low = range[0u].GetDouble();
            if (range[1u].IsNumber())
                bounds.high = range[1u].GetDouble();
            out.numbers.emplace_back(name.GetString(), bounds);
        }
    if (const Json* const words = member(row, "texts"); words && words->IsObject())
        for (const auto& [name, list] : json_members(*words))
            out.texts.emplace_back(name.GetString(), texts(*words, name.GetString()));
    report_unknown_keys(row, {"event", "who", "numbers", "texts"}, where, report.notes);
    return true;
}

void read_events(const Json* list, const std::string& where, std::vector<FaceEvent>& out, SettingsReport& report)
{
    if (!list)
        return;
    if (!list->IsArray())
    {
        report.errors.push_back(where + " is a list of events");
        return;
    }
    for (const Json& row : list->GetArray())
    {
        FaceEvent event;
        if (read_event(row, where, event, report))
            out.push_back(std::move(event));
    }
}

void read_states(const Json* list, const std::string& where, std::vector<FaceState>& out, SettingsReport& report)
{
    if (!list)
        return;
    if (!list->IsArray())
    {
        report.errors.push_back(where + " is a list of values");
        return;
    }
    for (const Json& row : list->GetArray())
    {
        FaceState state;
        if (!row.IsObject() || !text(row, "value", state.value) || state.value.empty())
        {
            report.errors.push_back(where + " needs a value, the name of a property");
            continue;
        }
        text(row, "member", state.member);
        const Json* const range = member(row, "range");
        if (range && range->IsArray() && range->Size() == 2)
        {
            if ((*range)[0u].IsNumber())
                state.range.low = (*range)[0u].GetDouble();
            if ((*range)[1u].IsNumber())
                state.range.high = (*range)[1u].GetDouble();
        }
        else if (range)
            report.errors.push_back(where + ": a range is [least, most], null for no bound");
        if (const Json* const slack = member(row, "slack"))
        {
            if (slack->IsNumber() && slack->GetDouble() >= 0)
                state.slack = slack->GetDouble();
            else
                report.errors.push_back(where + ": slack is 0 or more");
        }
        state.texts = texts(row, "texts");
        if (const Json* const is = member(row, "is"); is && is->IsBool())
            state.is = is->GetBool();
        if (!range && state.texts.empty() && !state.is)
            report.errors.push_back(where + ": " + state.value + " needs a range, texts or is");
        report_unknown_keys(row, {"value", "member", "range", "slack", "texts", "is"}, where, report.notes);
        out.push_back(std::move(state));
    }
}
} // namespace

bool FaceState::holds(const Value& read, bool held) const
{
    const Value* const at = member.empty() ? &read : read.get(member);
    if (!at)
        return false;
    switch (at->kind)
    {
    case Value::Kind::number: {
        const double more = held ? slack : 0;
        return texts.empty() && !is && at->number >= range.low - more && at->number <= range.high + more;
    }
    case Value::Kind::text:
        return !texts.empty() && fits_any(at->text, texts);
    case Value::Kind::boolean:
        return is && *is == at->boolean;
    default:
        return false;
    }
}

bool FaceEvent::fits(const Event& event) const
{
    // A number or text the event does not carry fits nothing.
    return kind_matches(event.kind, kind) &&
           std::all_of(numbers.begin(), numbers.end(),
                       [&](const auto& wanted) { return wanted.second.holds(event.number(wanted.first, NAN)); }) &&
           std::all_of(texts.begin(), texts.end(),
                       [&](const auto& wanted) { return fits_any(event.text(wanted.first), wanted.second); });
}

bool read_face_settings(const Json* object, const std::vector<ClipClass>& classes, FaceSettings& out,
                        Problems& problems)
{
    SettingsReport report;
    out = {};
    {
        SettingsSection section(object, "faces", report);
        section.nested("about");
        section.words("any_class", out.any_class);
        section.words("asked_by", out.asked_by);
        if (const Json* const resting = section.nested("resting"); resting && object)
            out.resting = texts(*object, "resting");
        section.positive("again_s", out.again);
        section.positive("look_s", out.look);
        section.number("least_s", out.least);
        section.number("wait_s", out.wait);
        section.positive("pose_least_s", out.pose_least);
        section.positive("pose_most_s", out.pose_most);
        if (out.pose_most < out.pose_least)
            report.errors.push_back("faces: pose_most_s is below pose_least_s");
        const auto has_class = [&](const std::string& name) {
            return std::any_of(classes.begin(), classes.end(), [&](const ClipClass& row) { return row.id == name; });
        };
        if (!has_class(out.any_class))
            report.errors.push_back("faces needs any_class, a class of this file");
        for (const std::string& name : out.resting)
            if (!has_class(name))
                report.errors.push_back("faces.resting: " + name + " is no class of this file");
        const Json* const rows = section.nested("rows");
        if (!rows || !rows->IsArray())
            report.errors.push_back("faces.rows needs a list of rows");
        else
            for (const Json& entry : rows->GetArray())
            {
                FaceRow row;
                if (entry.IsObject())
                    text(entry, "id", row.id);
                const std::string where = "faces.rows." + (row.id.empty() ? std::string("?") : row.id);
                SettingsSection part(&entry, where, report);
                part.words("id", row.id);
                part.words("face", row.face);
                part.number("priority", row.priority);
                part.number("seconds", row.seconds);
                part.number("fade", row.fade);
                part.share("weight", row.weight);
                if (part.nested("wait_s"))
                    part.number("wait_s", row.wait);
                if (part.nested("from_start"))
                    part.toggle("from_start", row.from_start);
                read_events(part.nested("starts"), where + ".starts", row.starts, report);
                read_events(part.nested("ends"), where + ".ends", row.ends, report);
                if (!has_class(row.face))
                    report.errors.push_back(where + " needs a face, a class of this file");
                read_states(part.nested("while"), where + ".while", row.states, report);
                if (!row.states.empty())
                {
                    if (!row.starts.empty() || !row.ends.empty() || row.from_start || row.seconds > 0)
                        report.errors.push_back(where + " holds while its values do, so nothing else begins or ends it");
                }
                else if (row.starts.empty() && !row.from_start)
                    report.errors.push_back(where + " never begins");
                else if (row.ends.empty() && row.seconds <= 0 && !row.always())
                    report.errors.push_back(where + " never ends: it needs seconds or ends");
                out.rows.push_back(std::move(row));
            }
        if (std::none_of(out.rows.begin(), out.rows.end(), [](const FaceRow& row) { return row.always(); }))
            report.errors.push_back("faces.rows needs 1 row with from_start and no end: the face of a man without another");
    }
    return report.finish(problems);
}

void FaceBook::configure(FaceSettings settings)
{
    std::map<Handle, std::map<std::string, double>> before;
    for (const auto& [man, held] : held_)
        for (const auto& [row, end] : held)
            before[man].emplace(settings_.rows[row].id, end);
    settings_ = std::move(settings);
    clear();
    for (const auto& [man, rows] : before)
    {
        // A row that was over for him does not begin anew.
        Held& held = held_[man];
        for (std::size_t row = 0; row < settings_.rows.size(); ++row)
            if (settings_.rows[row].always())
                held.emplace(row, kNever);
            else if (const auto was = rows.find(settings_.rows[row].id); was != rows.end())
            {
                held[row] = was->second;
                next_end_ = std::min(next_end_, was->second);
            }
    }
}

std::vector<std::string> FaceBook::kinds() const
{
    std::vector<std::string> out;
    for (const FaceRow& row : settings_.rows)
        for (const auto* const list : {&row.starts, &row.ends})
            for (const FaceEvent& event : *list)
                if (std::find(out.begin(), out.end(), event.kind) == out.end())
                    out.push_back(event.kind);
    return out;
}

std::size_t FaceBook::top(const Held& held) const
{
    std::size_t best = kNone;
    for (const auto& [row, end] : held)
        if (best == kNone || settings_.rows[row].priority > settings_.rows[best].priority)
            best = row;
    return best;
}

FaceBook::Held& FaceBook::begun(Handle npc)
{
    const auto [man, first] = held_.try_emplace(npc);
    if (first)
        for (std::size_t row = 0; row < settings_.rows.size(); ++row)
            if (settings_.rows[row].from_start)
                man->second.emplace(row, kNever);
    return man->second;
}

bool FaceBook::begin(Handle npc)
{
    if (npc == kNoHandle || held_.contains(npc))
        return false;
    return !begun(npc).empty();
}

bool FaceBook::look(Handle npc, const Read& read)
{
    const auto known = held_.find(npc);
    if (known == held_.end())
        return false;
    Held& held = known->second;
    const std::size_t was = top(held);
    std::map<std::string, std::optional<Value>> values; // several rows want the same ones
    for (std::size_t row = 0; row < settings_.rows.size(); ++row)
    {
        const std::vector<FaceState>& states = settings_.rows[row].states;
        if (states.empty())
            continue;
        const bool holds = std::all_of(states.begin(), states.end(), [&](const FaceState& state) {
            const auto [at, first] = values.try_emplace(state.value);
            if (first)
                if (Value value; read(state.value, value))
                    at->second = std::move(value);
            return at->second && state.holds(*at->second, held.contains(row));
        });
        if (holds)
            held.emplace(row, kNever);
        else
            held.erase(row);
    }
    return top(held) != was;
}

std::vector<Handle> FaceBook::event(const Event& event, const Members& members, double now)
{
    std::map<Handle, std::size_t> before;
    const auto each = [&](const FaceEvent& rule, const auto& act) {
        if (!rule.fits(event))
            return;
        std::vector<Handle> men;
        if (rule.who == FaceOf::squad)
            men = event.squad == kNoSquad ? std::vector<Handle>{} : members(event.squad);
        else
            men = {rule.who == FaceOf::source ? event.source : event.subject};
        for (const Handle man : men)
            if (man != kNoHandle)
            {
                const auto known = held_.find(man);
                before.emplace(man, known == held_.end() ? kNone : top(known->second));
                act(man);
            }
    };
    for (std::size_t row = 0; row < settings_.rows.size(); ++row)
        for (const FaceEvent& rule : settings_.rows[row].ends)
            each(rule, [&](Handle man) {
                if (const auto known = held_.find(man); known != held_.end())
                    known->second.erase(row);
            });
    std::vector<Handle> out;
    for (std::size_t row = 0; row < settings_.rows.size(); ++row)
        for (const FaceEvent& rule : settings_.rows[row].starts)
            each(rule, [&](Handle man) {
                const double lasts = settings_.rows[row].seconds;
                const double end = lasts > 0 ? now + lasts : kNever;
                Held& held = begun(man);
                held[row] = end;
                next_end_ = std::min(next_end_, end);
                // A new pain shows again although pain was his face already.
                if (lasts > 0 && top(held) == row && std::find(out.begin(), out.end(), man) == out.end())
                    out.push_back(man);
            });
    for (const auto& [man, was] : before)
    {
        const auto known = held_.find(man);
        const std::size_t is = known == held_.end() ? kNone : top(known->second);
        if (is != was && std::find(out.begin(), out.end(), man) == out.end())
            out.push_back(man);
        if (known != held_.end() && known->second.empty())
            held_.erase(known);
    }
    return out;
}

std::vector<Handle> FaceBook::expire(double now)
{
    std::vector<Handle> out;
    if (now < next_end_)
        return out;
    next_end_ = kNever;
    for (auto man = held_.begin(); man != held_.end();)
    {
        const std::size_t was = top(man->second);
        std::erase_if(man->second, [&](const auto& held) { return held.second <= now; });
        for (const auto& [row, end] : man->second)
            next_end_ = std::min(next_end_, end);
        if (top(man->second) != was)
            out.push_back(man->first);
        man = man->second.empty() ? held_.erase(man) : std::next(man);
    }
    return out;
}

const FaceRow* FaceBook::face_of(Handle npc) const
{
    const auto known = held_.find(npc);
    const std::size_t row = known == held_.end() ? kNone : top(known->second);
    return row == kNone ? nullptr : &settings_.rows[row];
}

std::vector<const FaceRow*> FaceBook::faces_of(Handle npc) const
{
    std::vector<const FaceRow*> out;
    if (const auto known = held_.find(npc); known != held_.end())
        for (const auto& [row, end] : known->second)
            out.push_back(&settings_.rows[row]);
    std::stable_sort(out.begin(), out.end(),
                     [](const FaceRow* a, const FaceRow* b) { return a->priority > b->priority; });
    return out;
}

double FaceBook::ends(Handle npc) const
{
    const auto known = held_.find(npc);
    const std::size_t row = known == held_.end() ? kNone : top(known->second);
    return row == kNone ? kNever : known->second.at(row);
}

void FaceBook::forget(Handle npc)
{
    held_.erase(npc);
}

void FaceBook::clear()
{
    held_.clear();
    next_end_ = kNever;
}

const KnownClip* face_clip(const ModelRepertoire& model, std::string_view face, const KnownClip* body, bool cover,
                           std::string_view last, double among)
{
    const bool covers = cover && std::any_of(model.clips().begin(), model.clips().end(), [&](const KnownClip& clip) {
        return clip.facts.readable && clip.layer() && !clip.facts.additive && clip.is(face);
    });
    std::vector<const KnownClip*> best;
    std::ptrdiff_t most = -1;
    for (const KnownClip& clip : model.clips())
    {
        if (!clip.facts.readable || !clip.layer() || !clip.is(face) || (covers && clip.facts.additive))
            continue;
        const std::ptrdiff_t shared =
            body ? std::count_if(clip.worn_by.begin(), clip.worn_by.end(),
                                 [&](const std::string& id) { return body->is(id); })
                 : 0;
        if (shared > most)
            best.clear();
        if (shared >= most)
        {
            most = shared;
            best.push_back(&clip);
        }
    }
    if (best.empty())
        return nullptr;
    if (best.size() > 1)
        std::erase_if(best, [&](const KnownClip* clip) { return clip->facts.name == last; });
    const auto at = static_cast<std::size_t>(among * static_cast<double>(best.size()));
    return best[std::min(at, best.size() - 1)];
}

double face_seconds(const KnownClip& clip, double fade, const FaceSettings& rules, double among)
{
    if (clip.facts.loop || clip.facts.seconds <= fade)
        return rules.pose_least + among * (rules.pose_most - rules.pose_least);
    // The next one fades in over its last part.
    return clip.facts.seconds - std::min(fade, clip.facts.seconds / 2);
}

bool wears_face(const ModelRepertoire& model, const KnownClip& body, const FaceSettings& rules)
{
    return std::any_of(body.facts.layers.begin(), body.facts.layers.end(), [&](const std::string& layer) {
        const KnownClip* const clip = model.find(layer);
        return clip && clip->is(rules.any_class) &&
               std::none_of(rules.resting.begin(), rules.resting.end(),
                            [&](const std::string& rest) { return clip->is(rest); });
    });
}
} // namespace npci
