#include "repertoire_core.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <iterator>
#include <set>
#include <utility>

namespace npci
{
namespace
{
constexpr double kDegrees = 57.295779513082321;

constexpr const char* kNoneFits = "no clip of his model fits the use";
constexpr const char* kUnreadable = "the clip could not be read";
constexpr const char* kLayer = "the clip is a layer and the use wants a whole body, or the other way round";
constexpr const char* kOther = "the use asks for another kind of this clip";
constexpr const char* kScene = "a scene nobody approved";
constexpr const char* kUnknown = "no rule knows the clip, so it counts as a scene";
constexpr const char* kPartner = "a part of the act is missing";
constexpr const char* kShared = "the clip is 1 part of an act of several, and nobody plays the others";
constexpr const char* kStance = "the clip starts in another stance";
constexpr const char* kModifier = "the clip is made for another weapon or movement";
constexpr const char* kDirection = "the clip moves the wrong way";

char lower(char c)
{
    return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
}

std::string lowered(std::string_view text)
{
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), lower);
    return out;
}

double ground_length(const Vec3& of)
{
    return std::hypot(of.x, of.y);
}

double yaw_of(const Vec3& of)
{
    return std::atan2(of.y, of.x) * kDegrees;
}

bool moves(const RepertoireSettings& settings, const ClipFacts& facts)
{
    return facts.has_movement && ground_length(facts.movement) > settings.moves_from;
}

const char* heading(const ClipFacts& facts)
{
    const double yaw = yaw_of(facts.movement);
    if (std::abs(yaw) <= 45)
        return "forward";
    if (std::abs(yaw) >= 135)
        return "back";
    return yaw > 0 ? "left" : "right";
}

bool event_fits(const ClipEvent& event, const std::vector<std::string>& patterns)
{
    return fits_any(event.name, patterns) || fits_any(event.name + "(" + event.options + ")", patterns);
}

template <class T> bool meets(const std::optional<T>& wanted, const T& is)
{
    return !wanted || *wanted == is;
}
bool within(const std::optional<Range>& wanted, double is)
{
    return !wanted || wanted->holds(is);
}

// Everything but the name.
bool meets_facts(const RepertoireSettings& settings, const ClipTest& test, const KnownClip& clip)
{
    const ClipFacts& facts = clip.facts;
    const bool moving = moves(settings, facts);
    const auto one_of = [](const std::vector<std::string>& texts, const std::vector<std::string>& patterns) {
        return patterns.empty() || std::any_of(texts.begin(), texts.end(), [&](const std::string& text) {
                   return fits_any(text, patterns);
               });
    };
    return (test.activities.empty() || fits_any(facts.activity, test.activities)) &&
           one_of(facts.modifiers, test.modifiers) &&
           (test.events.empty() ||
            std::any_of(facts.events.begin(), facts.events.end(),
                        [&](const ClipEvent& event) { return event_fits(event, test.events); })) &&
           (test.starts.empty() || fits_any(clip.starts, test.starts)) &&
           (test.ends.empty() || fits_any(clip.ends, test.ends)) &&
           (test.headings.empty() || (moving && fits_any(heading(facts), test.headings))) &&
           meets(test.loop, facts.loop) && meets(test.layer, clip.layer()) && meets(test.additive, facts.additive) &&
           meets(test.moves, moving) && within(test.seconds, facts.seconds) &&
           within(test.distance, ground_length(facts.movement)) && within(test.turn, std::abs(facts.turn));
}

std::vector<std::string> words_of(std::string_view name)
{
    std::vector<std::string> out(1);
    for (const char c : name)
        if (c == '_')
            out.emplace_back();
        else
            out.back() += lower(c);
    return out;
}

std::string without_word(const std::vector<std::string>& words, std::size_t left_out)
{
    std::string out;
    for (std::size_t at = 0; at < words.size(); ++at)
        out += (at ? "_" : "") + (at == left_out ? std::string("*") : words[at]);
    return out;
}

std::size_t rank_of(const RepertoireSettings& settings, const std::string& actor)
{
    return static_cast<std::size_t>(std::find(settings.actors.begin(), settings.actors.end(), actor) -
                                    settings.actors.begin());
}

bool shares(const std::vector<std::string>& a, const std::vector<std::string>& b)
{
    return std::any_of(a.begin(), a.end(),
                       [&](const std::string& one) { return std::find(b.begin(), b.end(), one) != b.end(); });
}

bool approved(const RepertoireSettings& settings, const ClipUseRow& use, const KnownClip& clip)
{
    const std::string name = lowered(clip.facts.name);
    return std::any_of(settings.approved_scenes.begin(), settings.approved_scenes.end(), [&](const ApprovedScene& row) {
        const std::string stem = lowered(row.stem);
        return row.use == use.id && row.actors == use.actors && (stem == name || stem == clip.act);
    });
}

// Whether the use is meant for the clip at all.
bool belongs(const RepertoireSettings& settings, const ClipUseRow& use, const KnownClip& clip)
{
    return shares(use.classes, clip.classes) || approved(settings, use, clip);
}

// Why the use cannot take the clip whoever asks. Null when it can.
// 1 part of an act for several. Its name is asked too: the part of a victim often has no event that tells.
bool is_shared(const RepertoireSettings& settings, const ClipFacts& facts)
{
    return (!settings.shared_names.empty() && fits_any(facts.name, settings.shared_names)) ||
           (!settings.shared_events.empty() &&
            std::any_of(facts.events.begin(), facts.events.end(),
                        [&](const ClipEvent& event) { return event_fits(event, settings.shared_events); }));
}

const char* refused(const RepertoireSettings& settings, const ClipUseRow& use, const KnownClip& clip)
{
    if (!clip.facts.readable)
        return kUnreadable;
    if (clip.is(settings.scene_class) && !approved(settings, use, clip))
        return clip.unknown ? kUnknown : kScene;
    if (clip.layer() != use.layer)
        return kLayer;
    if (use.only && (!meets_facts(settings, *use.only, clip) ||
                     (!use.only->names.empty() && !fits_any(clip.facts.name, use.only->names))))
        return kOther;
    if (use.actors <= 1 && is_shared(settings, clip.facts))
        return kShared;
    return nullptr;
}

bool same_length(const RepertoireSettings& settings, const KnownClip& a, const KnownClip& b)
{
    return std::abs(a.facts.seconds - b.facts.seconds) <= settings.same_length;
}

// The act of `clip` as the models of everybody in it have it, first actor first. False when somebody's part is missing
// or `clip` is not the first actor's part.
bool cast_act(const RepertoireSettings& settings, const KnownClip& clip,
              const std::vector<const ModelRepertoire*>& models, int actors, std::vector<const KnownClip*>& out)
{
    out = {&clip};
    if (actors <= 1)
        return true;
    if (clip.act.empty() || models.size() + 1 < static_cast<std::size_t>(actors))
        return false;
    // The words of the actors over all models: a part may exist on 1 rig only.
    std::vector<std::pair<std::size_t, std::string>> cast{{rank_of(settings, clip.actor), clip.actor}};
    for (const ModelRepertoire* const model : models)
        if (model)
            for (const KnownClip* const part : model->parts(settings, clip))
                cast.emplace_back(rank_of(settings, part->actor), part->actor);
    std::sort(cast.begin(), cast.end());
    cast.erase(std::unique(cast.begin(), cast.end()), cast.end());
    if (cast.size() < static_cast<std::size_t>(actors) || cast.front().second != clip.actor)
        return false;
    for (int actor = 1; actor < actors; ++actor)
    {
        const ModelRepertoire* const model = models[static_cast<std::size_t>(actor) - 1];
        const auto parts = model ? model->parts(settings, clip) : std::vector<const KnownClip*>{};
        const auto part = std::find_if(parts.begin(), parts.end(), [&](const KnownClip* known) {
            return known->actor == cast[static_cast<std::size_t>(actor)].second;
        });
        if (part == parts.end())
            return false;
        out.push_back(*part);
    }
    return true;
}

struct Cut
{
    double until = 0;
    double seconds = 0;
    std::string reason; // not empty: the act cannot be played
};

// The parts stay in step: a cut for 1 of them cuts all.
Cut cut_act(const RepertoireSettings& settings, const ClipUseRow& use, const std::vector<const KnownClip*>& cast)
{
    Cut out;
    for (std::size_t actor = 0; actor < cast.size(); ++actor)
    {
        const Safety safety = safety_of(settings, use, *cast[actor], static_cast<int>(actor));
        if (!safety.safe)
        {
            out.reason = safety.reason;
            return out;
        }
        if (safety.until > 0)
            out.until = out.until > 0 ? std::min(out.until, safety.until) : safety.until;
        out.seconds = std::max(out.seconds, cast[actor]->facts.seconds);
    }
    if (out.until > 0)
        out.seconds = out.until;
    return out;
}

// ---- settings

void read_texts(const Json& object, const char* name, const std::string& where, std::vector<std::string>& out,
                SettingsReport& report)
{
    const Json* const list = member(object, name);
    if (!list)
        return;
    if (!list->IsArray())
        report.errors.push_back(where + ": " + name + " is a list of texts");
    out = texts(object, name);
}

void read_range(const Json& object, const char* name, const std::string& where, std::optional<Range>& out,
                SettingsReport& report)
{
    const Json* const pair = member(object, name);
    if (!pair)
        return;
    const auto bound = [](const Json& value) { return value.IsNumber() || value.IsNull(); };
    if (!pair->IsArray() || pair->Size() != 2 || !bound((*pair)[0u]) || !bound((*pair)[1u]))
    {
        report.errors.push_back(where + ": " + name + " is [least, most], null for no bound");
        return;
    }
    Range range;
    if ((*pair)[0u].IsNumber())
        range.low = (*pair)[0u].GetDouble();
    if ((*pair)[1u].IsNumber())
        range.high = (*pair)[1u].GetDouble();
    out = range;
}

void read_flag(const Json& object, const char* name, const std::string& where, std::optional<bool>& out,
               SettingsReport& report)
{
    if (!member(object, name))
        return;
    bool value = false;
    if (flag(object, name, value))
        out = value;
    else
        report.errors.push_back(where + ": " + name + " is true or false");
}

void read_flag(const Json& object, const char* name, const std::string& where, bool& out, SettingsReport& report)
{
    std::optional<bool> value;
    read_flag(object, name, where, value, report);
    out = value.value_or(out);
}

void read_number(const Json& object, const char* name, const std::string& where, double& out, SettingsReport& report)
{
    if (member(object, name) && !real(object, name, out))
        report.errors.push_back(where + ": " + name + " is a number");
}

template <class Read>
void each(const Json* list, const std::string& where, SettingsReport& report, Read read)
{
    if (!list || !list->IsArray())
    {
        report.errors.push_back(where + " needs a list of rows");
        return;
    }
    std::size_t number = 0;
    for (const Json& row : list->GetArray())
    {
        std::string id;
        if (row.IsObject())
            text(row, "id", id);
        const std::string place = where + "." + (id.empty() ? std::to_string(number) : id);
        ++number;
        if (row.IsObject())
            read(row, id, place);
        else
            report.errors.push_back(place + " is not an object");
    }
}

template <class Row> void add_named(std::vector<Row>& rows, Row row, const std::string& place, SettingsReport& report)
{
    if (row.id.empty() ||
        std::any_of(rows.begin(), rows.end(), [&](const Row& known) { return known.id == row.id; }))
        report.errors.push_back(place + " needs an id of its own");
    rows.push_back(std::move(row));
}
} // namespace

bool fits_pattern(std::string_view text, std::string_view pattern)
{
    std::size_t at = 0, in = 0, star = std::string_view::npos, resume = 0;
    while (at < text.size())
    {
        if (in < pattern.size() && pattern[in] == '*')
        {
            star = in++;
            resume = at;
        }
        else if (in < pattern.size() && lower(pattern[in]) == lower(text[at]))
        {
            ++in;
            ++at;
        }
        else if (star != std::string_view::npos)
        {
            in = star + 1;
            at = ++resume;
        }
        else
            return false;
    }
    while (in < pattern.size() && pattern[in] == '*')
        ++in;
    return in == pattern.size();
}

bool fits_any(std::string_view text, const std::vector<std::string>& patterns)
{
    return std::any_of(patterns.begin(), patterns.end(),
                       [&](const std::string& pattern) { return fits_pattern(text, pattern); });
}

const ClipUseRow* RepertoireSettings::use(std::string_view id) const
{
    const auto found = std::find_if(uses.begin(), uses.end(), [&](const ClipUseRow& row) { return row.id == id; });
    return found == uses.end() ? nullptr : &*found;
}

void read_clip_test(const Json& object, const std::string& where, ClipTest& out, SettingsReport& report)
{
    read_texts(object, "activities", where, out.activities, report);
    read_texts(object, "modifiers", where, out.modifiers, report);
    read_texts(object, "events", where, out.events, report);
    read_texts(object, "names", where, out.names, report);
    read_texts(object, "starts", where, out.starts, report);
    read_texts(object, "ends", where, out.ends, report);
    read_texts(object, "headings", where, out.headings, report);
    read_flag(object, "loop", where, out.loop, report);
    read_flag(object, "layer", where, out.layer, report);
    read_flag(object, "additive", where, out.additive, report);
    read_flag(object, "moves", where, out.moves, report);
    read_range(object, "seconds", where, out.seconds, report);
    read_range(object, "distance", where, out.distance, report);
    read_range(object, "turn", where, out.turn, report);
    report_unknown_keys(object,
                        {"activities", "modifiers", "events", "names", "starts", "ends", "headings", "loop", "layer",
                         "additive", "moves", "seconds", "distance", "turn", "about"},
                        where, report.notes);
}

bool read_repertoire_settings(const Json& document, RepertoireSettings& out, Problems& problems)
{
    SettingsReport report;
    out = {};
    {
        SettingsSection file(&document, "repertoire.json", report);
        for (const char* const known : {"format", "about", "faces"})
            file.nested(known);
        file.words("scene_class", out.scene_class);
        if (out.scene_class.empty())
            report.errors.push_back("repertoire.json needs the name of scene_class");
        {
            SettingsSection part(file.nested("reading"), "reading", report);
            part.words("reference_activity", out.reference_activity);
            part.number("same_length_s", out.same_length);
            part.number("moves_from", out.moves_from);
            part.nested("actors");
            if (part.object())
                read_texts(*part.object(), "actors", "reading", out.actors, report);
            each(part.nested("stances"), "reading.stances", report,
                 [&](const Json& row, const std::string& id, const std::string& place) {
                     StanceRow stance;
                     stance.id = id;
                     if (!real(row, "from", stance.from))
                         report.errors.push_back(place + " needs the number from");
                     report_unknown_keys(row, {"id", "from"}, place, report.notes);
                     add_named(out.stances, std::move(stance), place, report);
                 });
            std::sort(out.stances.begin(), out.stances.end(),
                      [](const StanceRow& a, const StanceRow& b) { return a.from > b.from; });
            for (std::string& actor : out.actors)
                actor = lowered(actor);
        }
        {
            SettingsSection part(file.nested("choice"), "choice", report);
            part.positive("patience_s", out.patience);
            part.share("direction_least", out.direction_least);
        }
        {
            SettingsSection part(file.nested("safety"), "safety", report);
            part.number("margin_s", out.margin);
            part.positive("shortest_s", out.shortest);
            part.nested("kills");
            part.nested("shots");
            if (part.object())
            {
                read_texts(*part.object(), "kills", "safety", out.kills, report);
                read_texts(*part.object(), "shots", "safety", out.shots, report);
            }
        }
        {
            SettingsSection part(file.nested("shared"), "shared", report);
            part.nested("events");
            part.nested("names");
            if (part.object())
            {
                read_texts(*part.object(), "events", "shared", out.shared_events, report);
                read_texts(*part.object(), "names", "shared", out.shared_names, report);
            }
        }
        each(file.nested("classes"), "classes", report,
             [&](const Json& row, const std::string& id, const std::string& place) {
                 ClipClass entry;
                 entry.id = id;
                 each(member(row, "any"), place + ".any", report,
                      [&](const Json& test, const std::string&, const std::string& where) {
                          ClipTest next;
                          read_clip_test(test, where, next, report);
                          entry.any.push_back(std::move(next));
                      });
                 report_unknown_keys(row, {"id", "any", "about"}, place, report.notes);
                 add_named(out.classes, std::move(entry), place, report);
             });
        const auto known_class = [&](const std::vector<std::string>& names, const std::string& place) {
            for (const std::string& name : names)
                if (std::none_of(out.classes.begin(), out.classes.end(),
                                 [&](const ClipClass& row) { return row.id == name; }))
                    report.errors.push_back(place + " names the class " + name + ", which has no row");
        };
        each(file.nested("uses"), "uses", report,
             [&](const Json& row, const std::string& id, const std::string& place) {
                 ClipUseRow use;
                 use.id = id;
                 read_texts(row, "classes", place, use.classes, report);
                 known_class(use.classes, place);
                 text(row, "asked_by", use.asked_by);
                 double actors = use.actors;
                 read_number(row, "actors", place, actors, report);
                 use.actors = static_cast<int>(actors);
                 if (use.actors < 1 || use.actors != actors)
                     report.errors.push_back(place + ": actors is a whole number from 1");
                 if (const Json* const only = member(row, "only"); only && only->IsObject())
                     read_clip_test(*only, place + ".only", use.only.emplace(), report);
                 read_flag(row, "layer", place, use.layer, report);
                 read_flag(row, "turns", place, use.turns, report);
                 read_flag(row, "any_stance", place, use.any_stance, report);
                 read_flag(row, "leaves_ground", place, use.leaves_ground, report);
                 read_flag(row, "shoots", place, use.shoots, report);
                 read_flag(row, "varied", place, use.varied, report);
                 read_flag(row, "holds_death", place, use.holds_death, report);
                 read_number(row, "weight", place, use.weight, report);
                 read_number(row, "fade", place, use.fade, report);
                 if (const Json* const dying = member(row, "dying"))
                 {
                     if (!dying->IsArray())
                         report.errors.push_back(place + ": dying is a list of actor numbers, 0 is the asker");
                     else
                         for (const Json& actor : dying->GetArray())
                             if (actor.IsInt() && actor.GetInt() >= 0 && actor.GetInt() < use.actors)
                                 use.dying.push_back(actor.GetInt());
                             else
                                 report.errors.push_back(place + ": dying names an actor the use does not have");
                 }
                 report_unknown_keys(row,
                                     {"id", "classes", "asked_by", "actors", "only", "layer", "turns", "any_stance",
                                      "leaves_ground", "shoots", "varied", "holds_death", "weight", "fade", "dying",
                                      "about"},
                                     place, report.notes);
                 add_named(out.uses, std::move(use), place, report);
             });
        each(file.nested("approved_scenes"), "approved_scenes", report,
             [&](const Json& row, const std::string&, const std::string& place) {
                 ApprovedScene scene;
                 double actors = scene.actors;
                 text(row, "stem", scene.stem);
                 text(row, "use", scene.use);
                 read_number(row, "actors", place, actors, report);
                 scene.actors = static_cast<int>(actors);
                 if (scene.stem.empty() || !out.use(scene.use))
                     report.errors.push_back(place + " needs a stem and a use that has a row");
                 report_unknown_keys(row, {"stem", "use", "actors", "about"}, place, report.notes);
                 out.approved_scenes.push_back(std::move(scene));
             });
        each(file.nested("reasons"), "reasons", report,
             [&](const Json& row, const std::string&, const std::string& place) {
                 ReasonRow reason;
                 read_texts(row, "classes", place, reason.classes, report);
                 known_class(reason.classes, place);
                 text(row, "reason", reason.reason);
                 if (reason.reason.empty())
                     report.errors.push_back(place + " needs a reason");
                 report_unknown_keys(row, {"classes", "reason"}, place, report.notes);
                 out.reasons.push_back(std::move(reason));
             });
        for (const ClipUseRow& use : out.uses)
            if (std::find(use.classes.begin(), use.classes.end(), out.scene_class) != use.classes.end())
                report.errors.push_back("uses." + use.id + " takes every scene. Approve scenes 1 by 1 instead");
    }
    return report.finish(problems);
}

bool clip_has_room(const ClipWay& way, const std::function<bool(double, Vec3&)>& carries,
                   const std::function<bool(const Vec3&, const Vec3&)>& clear)
{
    Vec3 good = way.from; // so far nothing is in his way
    const double step = way.step > 0 ? way.step : way.seconds;
    for (double at = 0; at < way.seconds;)
    {
        at = std::min(way.seconds, at + step);
        Vec3 moved;
        if (!carries(at, moved))
            return false;
        const Vec3 now = way.from + turned(moved, way.yaw);
        if (ground_length(now - good) <= way.spare)
            continue;
        if (!clear(good, now))
            return false;
        good = now;
    }
    return true;
}

bool KnownClip::is(std::string_view id) const
{
    return std::find(classes.begin(), classes.end(), id) != classes.end();
}

ModelRepertoire ModelRepertoire::build(const RepertoireSettings& settings, std::vector<ClipFacts> facts)
{
    ModelRepertoire out;
    std::vector<double> standing;
    for (const ClipFacts& clip : facts)
        if (clip.has_hip && !clip.additive && fits_pattern(clip.activity, settings.reference_activity))
            standing.push_back(clip.hip_start);
    std::sort(standing.begin(), standing.end());
    const double reference = standing.empty() ? 0 : standing[standing.size() / 2];
    const auto stance = [&](const ClipFacts& clip, double hip) {
        if (clip.has_hip && reference > 0)
            for (const StanceRow& row : settings.stances)
                if (hip / reference >= row.from)
                    return row.id;
        return std::string();
    };

    out.clips_.reserve(facts.size());
    for (ClipFacts& read : facts)
    {
        KnownClip clip;
        clip.facts = std::move(read);
        clip.starts = stance(clip.facts, clip.facts.hip_start);
        clip.middle = stance(clip.facts, clip.facts.hip_middle);
        clip.ends = stance(clip.facts, clip.facts.hip_end);
        // Names only speak for a clip about which nothing else does.
        for (const bool names : {false, true})
        {
            if (names && !clip.classes.empty())
                break;
            for (const ClipClass& entry : settings.classes)
                if (std::any_of(entry.any.begin(), entry.any.end(), [&](const ClipTest& test) {
                        return test.names.empty() != names && meets_facts(settings, test, clip) &&
                               (!names || fits_any(clip.facts.name, test.names));
                    }))
                    clip.classes.push_back(entry.id);
            clip.by_name = names && !clip.classes.empty();
        }
        clip.unknown = clip.classes.empty();
        if (clip.unknown)
            clip.classes.push_back(settings.scene_class);
        out.names_.emplace(lowered(clip.facts.name), out.clips_.size());
        out.clips_.push_back(std::move(clip));
    }

    // Which clips are parts of 1 act: the same name but for the word of the actor, and the same length.
    std::vector<std::vector<std::pair<std::string, std::string>>> choices(out.clips_.size());
    for (std::size_t at = 0; at < out.clips_.size(); ++at)
    {
        const std::vector<std::string> words = words_of(out.clips_[at].facts.name);
        for (std::size_t word = 0; word < words.size(); ++word)
            if (rank_of(settings, words[word]) < settings.actors.size())
            {
                choices[at].emplace_back(without_word(words, word), words[word]);
                out.acts_[choices[at].back().first].emplace_back(words[word], at);
            }
    }
    for (std::size_t at = 0; at < out.clips_.size(); ++at)
    {
        std::size_t most = 0;
        for (const auto& [act, actor] : choices[at])
        {
            const auto& members = out.acts_.find(act)->second;
            const auto together =
                static_cast<std::size_t>(std::count_if(members.begin(), members.end(), [&](const auto& other) {
                    return same_length(settings, out.clips_[at], out.clips_[other.second]);
                }));
            if (together < most)
                continue;
            most = together;
            out.clips_[at].act = act;
            out.clips_[at].actor = actor;
        }
    }

    for (const KnownClip& body : out.clips_)
        for (const std::string& layer : body.facts.layers)
            if (const auto known = out.names_.find(lowered(layer)); known != out.names_.end())
                for (const std::string& id : body.classes)
                    if (auto& worn = out.clips_[known->second].worn_by;
                        std::find(worn.begin(), worn.end(), id) == worn.end())
                        worn.push_back(id);
    return out;
}

const KnownClip* ModelRepertoire::find(std::string_view name) const
{
    const auto known = names_.find(lowered(name));
    return known == names_.end() ? nullptr : &clips_[known->second];
}

std::vector<const KnownClip*> ModelRepertoire::parts(const RepertoireSettings& settings, const KnownClip& clip) const
{
    std::vector<const KnownClip*> out;
    const auto members = acts_.find(clip.act);
    if (members == acts_.end())
        return out;
    std::set<std::string> taken{clip.actor};
    for (const auto& [actor, at] : members->second)
        if (same_length(settings, clip, clips_[at]) && taken.insert(actor).second)
            out.push_back(&clips_[at]);
    std::sort(out.begin(), out.end(), [&](const KnownClip* a, const KnownClip* b) {
        return rank_of(settings, a->actor) < rank_of(settings, b->actor);
    });
    return out;
}

Safety safety_of(const RepertoireSettings& settings, const ClipUseRow& use, const KnownClip& clip, int actor)
{
    Safety out;
    const bool dies = std::find(use.dying.begin(), use.dying.end(), actor) != use.dying.end();
    double first = std::numeric_limits<double>::infinity();
    const char* what = "";
    for (const ClipEvent& event : clip.facts.events)
    {
        const bool kills = !dies && !use.holds_death && event_fits(event, settings.kills);
        const bool shot = !use.shoots && event_fits(event, settings.shots);
        if ((kills || shot) && event.at < first)
        {
            first = event.at;
            what = kills ? "the clip kills him before anything of it is seen"
                         : "the clip fires a shot before anything of it is seen";
        }
    }
    if (first == std::numeric_limits<double>::infinity())
        return out;
    out.until = first - settings.margin;
    if (out.until < settings.shortest)
        out = {false, 0, what};
    return out;
}

Vec3 turned(const Vec3& of, double yaw)
{
    const double c = std::cos(yaw / kDegrees), s = std::sin(yaw / kDegrees);
    return {static_cast<float>(of.x * c - of.y * s), static_cast<float>(of.x * s + of.y * c), of.z};
}

Vec3 way_of(const RepertoireSettings& settings, const KnownClip& clip, double until)
{
    const ClipFacts& facts = clip.facts;
    if (!facts.has_movement || (!moves(settings, facts) && std::abs(facts.movement.z) <= settings.moves_from))
        return {};
    const double share = until > 0 && facts.seconds > 0 ? std::min(1.0, until / facts.seconds) : 1.0;
    return facts.movement * static_cast<float>(share);
}

std::vector<ClipCandidate> candidates(const RepertoireSettings& settings, const ClipAsk& ask, const AskState& state,
                                  std::string& why_not)
{
    std::vector<ClipCandidate> out;
    const ClipUseRow* const use = settings.use(ask.use);
    if (!use || !state.own)
    {
        why_not = use ? "the clips of his model are not known" : "repertoire.json has no use " + ask.use;
        return out;
    }
    std::map<std::string, int> kept_out;
    const Vec3 toward{ask.toward.x, ask.toward.y, 0};
    const bool directed = ask.has_toward && length(toward) > 0;
    for (const KnownClip& clip : state.own->clips())
    {
        if (!belongs(settings, *use, clip))
            continue;
        const auto skip = [&](const std::string& reason) { ++kept_out[reason]; };
        if (const char* const reason = refused(settings, *use, clip))
        {
            skip(reason);
            continue;
        }
        if (!use->any_stance && !state.stance.empty() && !clip.starts.empty() && clip.starts != state.stance)
        {
            skip(kStance);
            continue;
        }
        const std::vector<std::string>& modifiers = clip.facts.modifiers;
        if (!std::all_of(modifiers.begin(), modifiers.end(), [&](const std::string& modifier) {
                const bool absent = !modifier.empty() && modifier.front() == '!';
                return fits_any(absent ? modifier.substr(1) : modifier, state.modifiers) != absent;
            }))
        {
            skip(kModifier);
            continue;
        }
        std::vector<const KnownClip*> cast;
        if (!cast_act(settings, clip, state.partners, use->actors, cast) ||
            ask.partners.size() + 1 < static_cast<std::size_t>(use->actors))
        {
            skip(kPartner);
            continue;
        }
        const Cut cut = cut_act(settings, *use, cast);
        if (!cut.reason.empty())
        {
            skip(cut.reason);
            continue;
        }

        ClipCandidate found;
        found.worth = clip.facts.activity_weight > 0 ? clip.facts.activity_weight : 1;
        const bool moving = moves(settings, clip.facts);
        double yaw = state.yaw;
        if (directed && use->turns)
            yaw = yaw_of(toward) - (moving ? yaw_of(clip.facts.movement) : 0);
        else if (directed && moving)
        {
            const double off = (yaw_of(toward) - state.yaw - yaw_of(clip.facts.movement)) / kDegrees;
            const double agrees = (1 + std::cos(off)) / 2;
            if (agrees < settings.direction_least)
            {
                skip(kDirection);
                continue;
            }
            found.worth *= agrees;
        }
        const double share = cut.until > 0 && clip.facts.seconds > 0
                                 ? std::min(1.0, cut.until / clip.facts.seconds)
                                 : 1.0;
        const Vec3 way = way_of(settings, clip, cut.until);
        if (ask.travel > 0 && moving)
            found.worth *= std::min(ask.travel, ground_length(way)) / std::max(ask.travel, ground_length(way));
        found.worth *= std::exp(-std::max(0.0, ask.urgency) * cut.seconds / settings.patience);

        ClipPick& pick = found.pick;
        for (std::size_t actor = 0; actor < cast.size(); ++actor)
            pick.parts.push_back(
                {actor ? ask.partners[actor - 1] : ask.npc, cast[actor]->facts.name, cut.until});
        pick.seconds = cut.seconds;
        pick.use = use->id;
        pick.at = state.origin;
        pick.yaw = yaw;
        pick.layer = use->layer;
        pick.hold_death = use->holds_death;
        pick.ends_at = state.origin + turned(way, yaw);
        // Between its 3 measured moments the nearest one tells how he stands.
        pick.ends_stance = share > 0.75 ? clip.ends : share > 0.25 ? clip.middle : clip.starts;
        out.push_back(std::move(found));
    }
    if (out.empty())
    {
        const auto most = std::max_element(kept_out.begin(), kept_out.end(),
                                           [](const auto& a, const auto& b) { return a.second < b.second; });
        why_not = most == kept_out.end() ? kNoneFits : most->first;
    }
    return out;
}

std::vector<std::vector<ClipCandidate>> by_novelty(std::vector<ClipCandidate> from, const ShownClips& shown)
{
    std::vector<std::vector<ClipCandidate>> out(3);
    for (ClipCandidate& candidate : from)
    {
        const std::string clip = candidate.pick.parts.empty() ? std::string() : candidate.pick.parts.front().sequence;
        const auto at = std::find(shown.begin(), shown.end(), clip);
        out[at == shown.end() ? 0 : std::next(at) == shown.end() ? 2 : 1].push_back(std::move(candidate));
    }
    return out;
}

void note_shown(ShownClips& shown, const std::string& clip)
{
    if (std::find(shown.begin(), shown.end(), clip) != shown.end())
        shown.clear();
    shown.push_back(clip);
}

bool draw(std::vector<ClipCandidate> from, const std::function<double()>& roll,
          const std::function<bool(const ClipPick& pick)>& reachable, ClipPick& out, std::string& why_not)
{
    while (!from.empty())
    {
        double all = 0;
        for (const ClipCandidate& candidate : from)
            all += candidate.worth;
        double left = roll() * all;
        auto chosen = from.begin();
        while (std::next(chosen) != from.end() && left >= chosen->worth)
            left -= (chosen++)->worth;
        if (reachable(chosen->pick))
        {
            out = std::move(chosen->pick);
            return true;
        }
        why_not = "the clip would leave the ground he can stand on";
        from.erase(chosen);
    }
    if (why_not.empty())
        why_not = kNoneFits;
    return false;
}

std::vector<CoverageRow> coverage(const RepertoireSettings& settings, const ModelRepertoire& model,
                                  const std::map<std::string, std::string>& also)
{
    std::vector<CoverageRow> out;
    out.reserve(model.clips().size());
    // Whoever takes part in an act that can be cast is used, not only the one who asks.
    std::map<const KnownClip*, std::vector<const ClipUseRow*>> used;
    std::map<const KnownClip*, std::string> kept_out;
    for (const KnownClip& clip : model.clips())
        for (const ClipUseRow& use : settings.uses)
        {
            if (!belongs(settings, use, clip))
                continue;
            std::string& reason = kept_out[&clip];
            if (const char* const why = refused(settings, use, clip))
            {
                reason = why;
                continue;
            }
            const std::vector<const ModelRepertoire*> models(static_cast<std::size_t>(use.actors - 1), &model);
            std::vector<const KnownClip*> cast;
            if (!cast_act(settings, clip, models, use.actors, cast))
            {
                // Not the first part: the act is judged at the first one.
                if (reason.empty())
                    reason = kPartner;
                continue;
            }
            const Cut cut = cut_act(settings, use, cast);
            if (!cut.reason.empty())
            {
                reason = cut.reason;
                continue;
            }
            for (const KnownClip* const part : cast)
                if (auto& uses = used[part]; std::find(uses.begin(), uses.end(), &use) == uses.end())
                    uses.push_back(&use);
        }

    for (const KnownClip& clip : model.clips())
    {
        CoverageRow row;
        row.clip = clip.facts.name;
        row.classes = clip.classes;
        row.by_name = clip.by_name;
        const auto asks = [&](const std::string& who) {
            if (!who.empty() && std::find(row.asked_by.begin(), row.asked_by.end(), who) == row.asked_by.end())
                row.asked_by.push_back(who);
        };
        for (const ClipUseRow* const use : used[&clip])
        {
            row.uses.push_back(use->id);
            asks(use->asked_by);
        }
        row.scene = clip.is(settings.scene_class);
        for (const std::string& id : clip.classes)
            if (const auto asked = also.find(id); asked != also.end() && !row.scene)
                asks(asked->second);
        if (!row.asked_by.empty())
        {
            out.push_back(std::move(row));
            continue;
        }
        const auto recorded =
            std::find_if(settings.reasons.begin(), settings.reasons.end(),
                         [&](const ReasonRow& reason) { return shares(reason.classes, clip.classes); });
        if (!clip.facts.readable)
            row.reason = kUnreadable;
        else if (clip.unknown)
            row.reason = kUnknown;
        else if (row.scene)
            row.reason = kScene;
        else if (recorded != settings.reasons.end())
            row.reason = recorded->reason;
        else if (!row.uses.empty())
            row.reason = "nobody asks for its use";
        else if (!kept_out[&clip].empty())
            row.reason = kept_out[&clip];
        else
            row.reason = "no use takes its class";
        row.recorded = (row.scene && !clip.unknown) || recorded != settings.reasons.end();
        out.push_back(std::move(row));
    }
    return out;
}
} // namespace npci
