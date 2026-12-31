// Reads medic.json. A wrong row is named and makes the file unusable, so the caller keeps what it had. Engine-free.
#include <algorithm>
#include <iterator>
#include <set>

#include "../knowledge/settings_section.hpp"
#include "medic_core.hpp"

namespace npci
{
namespace
{
constexpr const char* kFormat = "npc-intellect-medic-v1";
constexpr const char* kSubject = "subject";

constexpr std::pair<const char*, SubjectKind> kKinds[] = {{"soldier", SubjectKind::soldier},
                                                          {"downed", SubjectKind::downed},
                                                          {"captive", SubjectKind::captive},
                                                          {"body", SubjectKind::body}};
constexpr std::pair<const char*, CastFrom> kFrom[] = {
    {"mate", CastFrom::mate}, {"foe", CastFrom::foe}, {"anybody", CastFrom::anybody}};
constexpr std::pair<const char*, StageRoot> kRoots[] = {
    {"act", StageRoot::act},
    {"subject", StageRoot::subject},
    {"lead", StageRoot::lead},
    {"place", StageRoot::place}};
constexpr std::pair<const char*, StageDrag> kDrags[] = {
    {"none", StageDrag::none}, {"once", StageDrag::once}, {"repeat", StageDrag::repeat}};
constexpr std::pair<const char*, EffectKind> kEffects[] = {{"mark", EffectKind::mark},
                                                           {"publish", EffectKind::publish},
                                                           {"found", EffectKind::found},
                                                           {"remove_body", EffectKind::remove_body},
                                                           {"let_die", EffectKind::let_die},
                                                           {"stabilise", EffectKind::stabilise},
                                                           {"heal", EffectKind::heal},
                                                           {"get_up", EffectKind::get_up},
                                                           {"drop_weapon", EffectKind::drop_weapon}};

class Reader
{
  public:
    explicit Reader(SettingsReport& report) : report_(report)
    {
    }

    void wrong(const std::string& line)
    {
        report_.errors.push_back(line);
    }

    // A word that may be left out, then `out` stays.
    template <typename T, std::size_t N>
    void word(SettingsSection& section, const char* name, const std::pair<const char*, T> (&all)[N], T& out,
              const std::string& where)
    {
        std::string given;
        section.words(name, given);
        if (given.empty())
            return;
        const auto found =
            std::find_if(std::begin(all), std::end(all), [&](const auto& entry) { return given == entry.first; });
        if (found != std::end(all))
            out = found->second;
        else
            wrong(where + " has an unknown " + name + ": " + given);
    }

    // A number that may be left out.
    void maybe(SettingsSection& section, const char* name, double& out, double low = 0,
               double high = SettingsSection::kUnbounded)
    {
        if (section.object() && member(*section.object(), name))
            section.number(name, out, low, high);
    }
    void maybe(SettingsSection& section, const char* name, bool& out)
    {
        if (section.object() && member(*section.object(), name))
            section.toggle(name, out);
    }

    std::vector<std::string> list(SettingsSection& section, const char* name)
    {
        return section.nested(name) ? texts(*section.object(), name) : std::vector<std::string>{};
    }

    template <typename Read> void each(const Json* rows, const std::string& where, Read read)
    {
        if (!rows)
            return;
        if (!rows->IsArray())
        {
            wrong(where + " is not a list");
            return;
        }
        for (rapidjson::SizeType i = 0; i < rows->Size(); ++i)
            read((*rows)[i], where + " " + std::to_string(i + 1));
    }

    // {"health": [0, 0.35], "enemy": [1]}: a second number left out means no upper end.
    void ranges(SettingsSection& section, const char* name, std::vector<FactRange>& out, const std::string& where)
    {
        const Json* const held = section.nested(name);
        if (!held)
            return;
        if (!held->IsObject())
        {
            wrong(where + ": " + name + " is not an object");
            return;
        }
        for (const auto& entry : json_members(*held))
        {
            FactRange range;
            range.fact = entry.name.GetString();
            const Json& ends = entry.value;
            const bool good = ends.IsArray() && ends.Size() >= 1 && ends.Size() <= 2 && ends[0].IsNumber() &&
                              ends[ends.Size() - 1].IsNumber();
            if (!good)
            {
                wrong(where + ": " + name + "." + range.fact + " needs 1 or 2 numbers");
                continue;
            }
            range.low = ends[0].GetDouble();
            if (ends.Size() == 2)
                range.high = ends[1].GetDouble();
            if (range.high < range.low)
                wrong(where + ": " + name + "." + range.fact + " has its ends the wrong way round");
            out.push_back(std::move(range));
        }
    }

    void seconds(SettingsSection& section, const char* name, double& low, double& high, const std::string& where)
    {
        const Json* const held = section.nested(name);
        if (!held)
            return;
        if (!held->IsArray() || held->Size() != 2 || !(*held)[0].IsNumber() || !(*held)[1].IsNumber() ||
            (*held)[0].GetDouble() < 0 || (*held)[1].GetDouble() < (*held)[0].GetDouble())
        {
            wrong(where + ": " + name + " needs 2 numbers, the lower first");
            return;
        }
        low = (*held)[0].GetDouble();
        high = (*held)[1].GetDouble();
    }

    PartRow part(const Json& json, const std::string& where)
    {
        PartRow out;
        SettingsSection section(&json, where, report_);
        section.words("id", out.id);
        word(section, "from", kFrom, out.from, where);
        out.classes = list(section, "classes");
        section.words("ability", out.ability);
        section.positive("within", out.within);
        ranges(section, "when", out.when, where);
        if (out.id.empty() || out.id == kSubject)
            wrong(where + " needs an id of its own");
        return out;
    }

    ClipRow clip(const Json& json, const std::string& where)
    {
        ClipRow out;
        SettingsSection section(&json, where, report_);
        section.words("part", out.part);
        out.clips = list(section, "clips");
        out.fallback = list(section, "else");
        out.cut_before = list(section, "cut_before");
        maybe(section, "hold_death", out.hold_death);
        maybe(section, "dies", out.dies);
        maybe(section, "room", out.room);
        maybe(section, "begin_s", out.begin);
        maybe(section, "end_s", out.end);
        maybe(section, "lets_go_s", out.lets_go);
        maybe(section, "stays", out.stays);
        if (const Json* const held = section.nested("joins"))
        {
            SettingsSection joins(held, where + " joins", report_);
            joins.number("turn", out.turn, -SettingsSection::kUnbounded, SettingsSection::kUnbounded);
            double ahead = 0, left = 0;
            joins.number("ahead", ahead, -SettingsSection::kUnbounded, SettingsSection::kUnbounded);
            joins.number("left", left, -SettingsSection::kUnbounded, SettingsSection::kUnbounded);
            out.shift = {static_cast<float>(ahead), static_cast<float>(left), 0};
            out.joins = true;
        }
        if (const Json* const held = section.nested("again"))
        {
            SettingsSection again(held, where + " again", report_);
            again.positive("begin_s", out.again);
            double ahead = 0, left = 0;
            maybe(again, "ahead", ahead, -SettingsSection::kUnbounded, SettingsSection::kUnbounded);
            maybe(again, "left", left, -SettingsSection::kUnbounded, SettingsSection::kUnbounded);
            out.again_shift = {static_cast<float>(ahead), static_cast<float>(left), 0};
        }
        if (out.end > 0 && out.end <= std::max(out.begin, out.again))
            wrong(where + " ends before it begins");
        if (out.clips.empty())
            wrong(where + " names no clips");
        return out;
    }

    MedicStageRow stage(const Json& json, const std::string& where)
    {
        MedicStageRow out;
        SettingsSection section(&json, where, report_);
        section.words("id", out.id);
        each(section.nested("go"), where + " go", [&](const Json& item, const std::string& place) {
            GoRow go;
            std::string to;
            SettingsSection row(&item, place, report_);
            row.words("part", go.part);
            row.words("to", to);
            row.number("apart", go.apart);
            if (to != kSubject && to != "place")
                wrong(place + " goes to the subject or to the place");
            go.to_place = to == "place";
            out.go.push_back(std::move(go));
        });
        if (!out.go.empty())
            section.positive("timeout_s", out.timeout);
        each(section.nested("clips"), where + " clips",
             [&](const Json& item, const std::string& place) { out.clips.push_back(clip(item, place)); });
        seconds(section, "seconds", out.low, out.high, where);
        word(section, "root", kRoots, out.root, where);
        word(section, "drag", kDrags, out.drag, where);
        maybe(section, "blend_s", out.blend);
        if (out.drag != StageDrag::repeat &&
            std::any_of(out.clips.begin(), out.clips.end(), [](const ClipRow& row) { return row.again > 0; }))
            wrong(where + " says how a drag goes on that does not");
        each(section.nested("effects"), where + " effects", [&](const Json& item, const std::string& place) {
            MedicEffectRow effect;
            SettingsSection row(&item, place, report_);
            std::string kind;
            text(item, "do", kind);
            word(row, "do", kEffects, effect.kind, place);
            row.words("what", effect.what);
            maybe(row, "health", effect.amount, 0, 1);
            if (kind.empty())
                wrong(place + " does nothing");
            if (effect.what.empty() && (effect.kind == EffectKind::mark || effect.kind == EffectKind::publish))
                wrong(place + " needs what");
            out.effects.push_back(std::move(effect));
        });
        maybe(section, "last", out.last);
        if (out.go.empty() && out.clips.empty())
            wrong(where + " has neither clips nor a way to go");
        return out;
    }

    MedicActRow act(const Json& json, const std::string& at)
    {
        MedicActRow out;
        text(json, "id", out.id);
        const std::string where = out.id.empty() ? at : "act " + out.id;
        SettingsSection section(&json, where, report_);
        section.words("id", out.id);
        std::string of;
        text(json, "of", of);
        word(section, "of", kKinds, out.of, where);
        if (out.id.empty() || of.empty())
            wrong(where + " needs an id and who it is of");
        ranges(section, "when", out.when, where);
        section.number("rank", out.rank);
        maybe(section, "weight", out.weight);
        maybe(section, "chance", out.chance, 0, 1);
        section.number("again_s", out.again);
        maybe(section, "yields", out.yields);
        each(section.nested("parts"), where + " part",
             [&](const Json& item, const std::string& place) { out.parts.push_back(part(item, place)); });
        if (const Json* const held = section.nested("place"))
        {
            SettingsSection place(held, where + " place", report_);
            place.words("kind", out.place);
            place.positive("within", out.place_within);
            if (out.place.empty())
                wrong(where + " place needs a kind");
        }
        each(section.nested("stages"), where + " stage",
             [&](const Json& item, const std::string& place) { out.stages.push_back(stage(item, place)); });
        ranges(section, "stop_when", out.stop, where);
        section.words("on_stop", out.on_stop);
        check(out, where);
        return out;
    }

  private:
    void check(const MedicActRow& act, const std::string& where)
    {
        if (act.stages.empty())
            wrong(where + " has no stages");
        std::set<std::string> parts = {kSubject};
        for (const PartRow& part : act.parts)
            if (!parts.insert(part.id).second)
                wrong(where + " has 2 parts " + part.id);
        std::set<std::string> stages;
        const auto known = [&](const std::string& part) {
            if (!parts.count(part))
                wrong(where + " has no part " + part);
        };
        for (const MedicStageRow& stage : act.stages)
        {
            if (stage.id.empty() || !stages.insert(stage.id).second)
                wrong(where + " needs a different id for each stage");
            for (const GoRow& go : stage.go)
            {
                known(go.part);
                if (go.to_place && act.place.empty())
                    wrong(where + " goes to a place it does not have");
            }
            for (const ClipRow& clip : stage.clips)
            {
                known(clip.part);
                const bool final = stage.last || &stage == &act.stages.back();
                if (clip.end > 0 && final)
                    wrong(where + " ends a clip early and has no stage after it");
                if (clip.stays && (!final || clip.part != kSubject || act.of != SubjectKind::downed))
                    wrong(where + " lets a clip stay that is not the last of a downed man");
            }
            if ((stage.root == StageRoot::place || stage.drag != StageDrag::none) && act.place.empty())
                wrong(where + " uses a place it does not have");
        }
        if (!act.on_stop.empty() && !stages.count(act.on_stop))
            wrong(where + " has no stage " + act.on_stop);
    }

    SettingsReport& report_;
};
} // namespace

bool read_medic_settings(std::string_view source, MedicSettings& out, Problems& problems)
{
    rapidjson::Document document;
    std::string error;
    if (!parse_json(source, document, error))
    {
        problems.push_back(error);
        return false;
    }
    std::string format;
    if (!text(document, "format", format) || format != kFormat)
    {
        problems.push_back(std::string("the format is not ") + kFormat);
        return false;
    }
    SettingsReport report;
    MedicSettings next;
    {
        Reader reader(report);
        SettingsSection top(&document, "medic", report);
        top.words("format", format);
        {
            SettingsSection glue(top.nested("glue"), "glue", report);
            glue.positive("look_s", next.look);
            glue.positive("retry_s", next.retry);
            glue.positive("arrived", next.arrived);
            glue.words("walk_order", next.walk);
            glue.number("walk_priority", next.walk_priority);
            reader.maybe(glue, "walk_at_risk", next.walk_at_risk);
            if (next.walk.empty())
                reader.wrong("glue needs walk_order");
        }
        {
            SettingsSection safety(top.nested("safety"), "safety", report);
            next.deadly = reader.list(safety, "deadly_events");
            next.drops = reader.list(safety, "drop_events");
            safety.positive("margin_s", next.margin);
            safety.positive("way_step_s", next.way_step);
            safety.positive("least_s", next.least);
        }
        reader.each(top.nested("downable"), "downable", [&](const Json& item, const std::string& where) {
            DownRow row;
            SettingsSection section(&item, where, report);
            section.words("id", row.id);
            reader.ranges(section, "when", row.when, where);
            section.share("chance", row.chance);
            reader.seconds(section, "lasts_s", row.low, row.high, where);
            if (row.high <= 0)
                reader.wrong(where + " needs lasts_s");
            next.downable.push_back(std::move(row));
        });
        if (member(document, "disabled"))
        {
            SettingsSection disabled(top.nested("disabled"), "disabled", report);
            reader.seconds(disabled, "lasts_s", next.disabled_low, next.disabled_high, "disabled");
        }
        std::set<std::string> ids;
        reader.each(top.nested("acts"), "act", [&](const Json& item, const std::string& where) {
            next.acts.push_back(reader.act(item, where));
            if (!ids.insert(next.acts.back().id).second)
                reader.wrong("2 acts have the id " + next.acts.back().id);
        });
        if (next.acts.empty())
            reader.wrong("there are no acts");
    }
    if (!report.finish(problems))
        return false;
    out = std::move(next);
    return true;
}
} // namespace npci
