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
} // namespace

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
        double keep_free = 0;
        section.number("keep_free", keep_free);
        out.keep_free = static_cast<int>(keep_free);
        section.positive("again_s", out.again);
        section.positive("longest_s", out.longest);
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
                if (part.nested("from_start"))
                    part.toggle("from_start", row.from_start);
                read_events(part.nested("starts"), where + ".starts", row.starts, report);
                read_events(part.nested("ends"), where + ".ends", row.ends, report);
                if (!has_class(row.face))
                    report.errors.push_back(where + " needs a face, a class of this file");
                if (row.starts.empty() && !row.from_start)
                    report.errors.push_back(where + " never begins");
                if (row.ends.empty() && row.seconds <= 0)
                    report.errors.push_back(where + " never ends: it needs seconds or ends");
                out.rows.push_back(std::move(row));
            }
    }
    return report.finish(problems);
}

void FaceBook::configure(FaceSettings settings)
{
    settings_ = std::move(settings);
    clear();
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

bool FaceBook::begin(Handle npc)
{
    if (npc == kNoHandle || held_.contains(npc))
        return false;
    Held held;
    for (std::size_t row = 0; row < settings_.rows.size(); ++row)
        if (settings_.rows[row].from_start)
            held.emplace(row, kNever);
    return !held.empty() && held_.emplace(npc, std::move(held)).second;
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
                held_[man][row] = end;
                next_end_ = std::min(next_end_, end);
                // A new pain shows again although pain was his face already.
                if (lasts > 0 && top(held_[man]) == row && std::find(out.begin(), out.end(), man) == out.end())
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

const KnownClip* face_clip(const ModelRepertoire& model, std::string_view face, const KnownClip* body, double among)
{
    std::vector<const KnownClip*> best;
    std::ptrdiff_t most = -1;
    for (const KnownClip& clip : model.clips())
    {
        if (!clip.facts.readable || !clip.layer() || !clip.is(face))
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
    const auto at = static_cast<std::size_t>(among * static_cast<double>(best.size()));
    return best[std::min(at, best.size() - 1)];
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
