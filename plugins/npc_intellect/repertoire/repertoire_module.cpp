// The repertoire in the game: reads the clips of every model a soldier has once, hands clips out to the behaviours
// and shows the soldiers' faces. What touches the engine is behind the service "clips"; without it nothing here acts.
#include <algorithm>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "../actuation/actuation_api.hpp"
#include "../core/module.hpp"
#include "../knowledge/script_entries.hpp"
#include "../plugin.hpp"
#include "../squad/squad_api.hpp"
#include "../world/world_api.hpp"
#include "faces_core.hpp"

namespace npci
{
namespace
{
constexpr const char* kFile = "repertoire.json";
constexpr const char* kLayer = "repertoire";
constexpr double kNever = std::numeric_limits<double>::infinity();

Value list_of(const std::vector<std::string>& texts)
{
    Value out = Value::array();
    for (const std::string& text : texts)
        out.add(Value::str(text));
    return out;
}

class RepertoireModule final : public Module, public Repertoire
{
  public:
    bool load(Host& host) override
    {
        host_ = &host;
        if (!host.entities() || !host.ticks() || !host.decisions())
        {
            plugin::warn("repertoire: this game build gives no entity handles, no server tick or no decisions");
            return false;
        }
        Problems problems;
        entries(problems);
        for (const std::string& problem : problems)
            plugin::warn("repertoire: script cannot use %s", problem.c_str());
        host.provide("repertoire", static_cast<Repertoire*>(this));
        return true;
    }

    void unload() override
    {
        watch({});
        reset();
        settings_.reset();
    }

    void configure(Host& host) override
    {
        std::string text;
        bool changed = false;
        if (!host.data(kFile, text, changed) || !changed)
            return;
        rapidjson::Document document;
        std::string error;
        auto next = std::make_shared<RepertoireSettings>();
        FaceSettings faces;
        Problems problems;
        bool good = parse_json(text, document, error);
        if (!good)
            problems.push_back(error);
        else
        {
            good = read_repertoire_settings(document, *next, problems);
            good = read_face_settings(document.IsObject() ? member(document, "faces") : nullptr, next->classes, faces,
                                      problems) &&
                   good;
        }
        for (const std::string& problem : problems)
            plugin::warn("%s: %s", kFile, problem.c_str());
        if (!good)
        {
            plugin::warn("%s cannot be used%s", kFile, settings_ ? ". The previous settings stay" : "");
            return;
        }
        reset();
        settings_ = std::move(next);
        book_.configure(std::move(faces));
        watch(book_.kinds());
        for (const auto& [npc, handle] : handles_)
            if (book_.begin(handle))
                show_at(handle, host_->time());
    }

    void level_start(Host&) override
    {
        reset();
        book_.clear();
        asked_.clear();
    }

    void removed(void* npc) override
    {
        const auto known = handles_.find(npc);
        if (known == handles_.end())
            return;
        forget(known->second);
        handles_.erase(known);
    }

    void decision(Host&, void* npc, const Snapshot& snapshot) override
    {
        if (!npc || snapshot.handle == kNoHandle || !settings_)
            return;
        const auto [known, first] = handles_.emplace(npc, snapshot.handle);
        if (!first && known->second == snapshot.handle)
            return;
        if (!first)
            forget(known->second);
        known->second = snapshot.handle;
        unread_.insert(snapshot.handle);
        if (book_.begin(snapshot.handle))
            show_at(snapshot.handle, host_->time());
    }

    void event(Host& host, const Event& event) override
    {
        if (!settings_ || !hands())
            return;
        const auto changed = book_.event(
            event,
            [&](SquadId squad) {
                const auto* const squads = service_of<SquadService>(host, "squad");
                return squads ? squads->members(squad) : std::vector<Handle>{};
            },
            host.time());
        for (const Handle npc : changed)
        {
            again_.insert(npc);
            show_at(npc, host.time());
        }
    }

    void tick(Host&, double now) override
    {
        if (!settings_)
            return;
        if (!hands())
        {
            if (!std::exchange(told_, true))
                plugin::warn("repertoire: no module offers the service clips, so it hands out no clips and no faces");
            return;
        }
        // 1 soldier's model per tick: reading it is the only work that cannot leave the game's thread.
        if (!unread_.empty())
        {
            const Handle npc = *unread_.begin();
            unread_.erase(unread_.begin());
            read_model(npc);
        }
        for (const Handle npc : book_.expire(now))
            show_at(npc, now);
        if (now >= next_look_)
        {
            next_look_ = now + book_.settings().look;
            const Registry& registry = host_->registry();
            for (const auto& [npc, handle] : handles_)
            {
                const auto read = [&, who = handle](const std::string& name, Value& out) {
                    std::string error;
                    return registry.get(name, who, out, error);
                };
                if (book_.look(handle, read) || !wears(handle))
                    show_at(handle, now);
            }
        }
        if (now < next_due_)
            return;
        std::vector<Handle> due;
        for (const auto& [npc, when] : due_)
            if (when <= now)
                due.push_back(npc);
        for (const Handle npc : due)
            due_.erase(npc);
        for (const Handle npc : due)
            show(npc, now);
        next_due_ = kNever;
        for (const auto& [npc, when] : due_)
            next_due_ = std::min(next_due_, when);
    }

    bool pick(const ClipAsk& ask, ClipPick& out, std::string& why_not) const override
    {
        why_not.clear();
        ++asked_[ask.use];
        const ClipHands* const engine = hands();
        const auto* const bodies = service_of<Actuation>(*host_, "actuation");
        BodyFacts body;
        Value angles;
        if (!settings_ || !engine || !bodies || !bodies->body(ask.npc, body) ||
            !host_->registry().get("npc.angles", ask.npc, angles, why_not))
        {
            if (why_not.empty())
                why_not = "nothing here can read his body and his clips";
            return false;
        }
        // The uses sort the clips by what they show, not by whose they are.
        const auto refused = [&](Handle who) { return !bodies->soldiers_clips(who, ask.use); };
        if (refused(ask.npc) || std::any_of(ask.partners.begin(), ask.partners.end(), refused))
        {
            why_not = "a machine gets no clip of the soldiers";
            return false;
        }
        AskState state;
        const auto own = model_of(ask.npc);
        std::vector<std::shared_ptr<const ModelRepertoire>> held;
        state.own = own.get();
        for (const Handle partner : ask.partners)
        {
            held.push_back(model_of(partner));
            state.partners.push_back(held.back().get());
        }
        state.origin = body.origin;
        state.yaw = angles.vector.y;
        state.modifiers = engine->modifiers(ask.npc);
        if (!own)
            unread_.insert(ask.npc);
        else if (const KnownClip* const now = own->find(engine->current_clip(ask.npc)))
            state.stance = now->middle;
        Random& random = host_->kernel().stream(kLayer, ask.npc);
        const auto one_of = [&](std::vector<ClipCandidate> from) {
            return draw(
                std::move(from), [&] { return random.real(); }, [&](const ClipPick& pick) { return reachable(pick) && shown_alone(pick, ask.action); },
                out, why_not);
        };
        std::vector<ClipCandidate> fit = candidates(*settings_, ask, state, why_not);
        const ClipUseRow* const use = settings_->use(ask.use);
        const auto before = varied_.find({ask.npc, ask.use});
        if (!use || !use->varied || before == varied_.end())
            return one_of(std::move(fit));
        for (std::vector<ClipCandidate>& equal : by_novelty(std::move(fit), before->second))
            if (!equal.empty() && one_of(std::move(equal)))
                return true;
        if (why_not.empty())
            why_not = "no clip of the use fits";
        return false;
    }

    bool play(const ClipPick& pick, std::string& error) override
    {
        ClipHands* const engine = hands();
        const ClipUseRow* const use = settings_ ? settings_->use(pick.use) : nullptr;
        if (!engine || !use || pick.parts.empty())
        {
            error = engine ? "this is no pick of the repertoire" : "nothing here can play clips";
            return false;
        }
        if (pick.layer)
        {
            for (const ClipPart& part : pick.parts)
                if (engine->free_layers(part.npc) <= 0 ||
                    !engine->play_layer(part.npc, part.sequence, use->weight, pick.seconds, use->fade))
                {
                    error = "no layer of his body is free";
                    return false;
                }
            note(pick, *use);
            return true;
        }
        std::vector<ClipPart> parts = pick.parts;
        for (ClipPart& part : parts)
        {
            part.holds = pick.holds;
            part.action = pick.action;
            part.leaves_ground = use->leaves_ground;
        }
        const bool plays = parts.size() == 1
                               ? engine->play_clip(parts.front(), &pick.yaw, pick.hold_death, error)
                               : engine->play_parts(parts, pick.at, pick.yaw, pick.hold_death, error);
        if (plays)
            note(pick, *use);
        return plays;
    }

    void showed(const ClipPick& pick) override
    {
        if (const ClipUseRow* const use = settings_ ? settings_->use(pick.use) : nullptr; use && !pick.parts.empty())
            note(pick, *use);
    }

    void note(const ClipPick& pick, const ClipUseRow& use)
    {
        if (use.varied)
            note_shown(varied_[{pick.parts.front().npc, pick.use}], pick.parts.front().sequence);
    }

    std::vector<std::string> uses() const override
    {
        std::vector<std::string> out;
        if (settings_)
            for (const ClipUseRow& use : settings_->uses)
                out.push_back(use.id);
        return out;
    }

  private:
    struct Shown
    {
        std::string clip;
        std::string row;
        std::string model;
        double priority = 0;
        double began = 0;
        double until = 0; // then another clip of its class follows
    };

    ClipHands* hands() const
    {
        return service_of<ClipHands>(*host_, "clips");
    }

    void watch(std::vector<std::string> kinds)
    {
        for (const std::string& kind : watched_)
            host_->kernel().unwatch(kind);
        watched_ = std::move(kinds);
        for (const std::string& kind : watched_)
            host_->kernel().watch(kind);
    }

    // Drops what was read of models and what is shown. Clips are read again from the soldiers that are known.
    void reset()
    {
        ++reading_;
        models_.clear();
        due_.clear();
        next_due_ = kNever;
        next_look_ = 0;
        shown_.clear();
        again_.clear();
        unread_.clear();
        for (const auto& [npc, handle] : handles_)
            unread_.insert(handle);
    }

    void forget(Handle npc)
    {
        unread_.erase(npc);
        due_.erase(npc);
        shown_.erase(npc);
        again_.erase(npc);
        std::erase_if(varied_, [npc](const auto& row) { return row.first.first == npc; });
        book_.forget(npc);
    }

    // Null while his model is not read. A soldier may get another model at any time, so it is asked for by name.
    std::shared_ptr<const ModelRepertoire> model_of(Handle npc) const
    {
        const ClipHands* const engine = hands();
        const auto known = engine ? models_.find(engine->model_of(npc)) : models_.end();
        return known == models_.end() ? nullptr : known->second;
    }

    void read_model(Handle npc)
    {
        const ClipHands* const engine = hands();
        const std::string name = engine->model_of(npc);
        if (name.empty() || models_.contains(name))
            return;
        auto facts = std::make_shared<std::vector<ClipFacts>>();
        // Null from here on: known, not sorted yet. A model that cannot be read is not asked again and again.
        models_.emplace(name, nullptr);
        if (!engine->clip_facts(npc, *facts))
        {
            plugin::warn("repertoire: the clips of %s cannot be read", name.c_str());
            return;
        }
        host_->kernel().add_background(
            kLayer, [this, name, facts, rules = settings_, reading = reading_]() -> Kernel::Result {
                auto known =
                    std::make_shared<const ModelRepertoire>(ModelRepertoire::build(*rules, std::move(*facts)));
                return [this, name, reading, known = std::move(known)] {
                    if (reading == reading_)
                        models_[name] = known;
                };
            });
    }

    // Whether everybody in the act ends on ground he can stand on, and walks there over ground unless the use says
    // that the clip carries him.
    bool reachable(const ClipPick& pick) const
    {
        const ClipUseRow* const use = settings_->use(pick.use);
        for (const ClipPart& part : pick.parts)
        {
            const auto model = model_of(part.npc);
            const KnownClip* const clip = model ? model->find(part.sequence) : nullptr;
            const Vec3 way = clip ? way_of(*settings_, *clip, part.until_s) : Vec3{};
            if (length(way) <= 0)
                continue;
            const auto* const world = service_of<WorldApi>(*host_, "world");
            if (!world || !world->ready())
                return false;
            const Vec3 end = pick.at + turned(way, pick.yaw);
            spatial::Place place;
            if (!world->ground(end, place) || (!use->leaves_ground && !world->walk_clear(pick.at, end)))
                return false;
        }
        return true;
    }

    // A clip on top moves nobody, and in an act with others the place counts, which is looked at above.
    bool shown_alone(const ClipPick& pick, const std::string& action) const
    {
        const ClipUseRow* const use = settings_->use(pick.use);
        if (pick.layer || pick.parts.size() != 1)
            return true;
        ClipPart part = pick.parts.front();
        part.action = action;
        part.leaves_ground = use && use->leaves_ground;
        std::string error;
        return hands()->may_play(part, &pick.yaw, error);
    }

    // ---- faces

    void show_at(Handle npc, double when)
    {
        double& due = due_.try_emplace(npc, when).first->second;
        due = std::min(due, when);
        next_due_ = std::min(next_due_, due);
    }

    bool wears(Handle npc) const
    {
        const auto shown = shown_.find(npc);
        return shown != shown_.end() && !hands()->worn_face(npc).empty() &&
               shown->second.model == hands()->model_of(npc);
    }

    // His face stays on until the next one is, so nothing here ever takes one off.
    void show(Handle npc, double now)
    {
        ClipHands& engine = *hands();
        const FaceSettings& rules = book_.settings();
        // The dead keep the face they died with.
        const auto* const bodies = service_of<Actuation>(*host_, "actuation");
        if (BodyFacts body; bodies && bodies->body(npc, body) && !body.alive)
            return;
        const auto model = model_of(npc);
        const std::vector<const FaceRow*> rows = book_.faces_of(npc);
        if (!model || rows.empty())
        {
            // The next look comes back to him.
            if (!model)
                unread_.insert(npc);
            return;
        }
        const bool began_again = again_.erase(npc) != 0;
        const bool showing = wears(npc);
        const Shown before = showing ? shown_.at(npc) : Shown{};
        if (showing && rows.front()->id == before.row)
        {
            // A second hit while his face still shows the first changes nothing: starting over would only be a flicker.
            const double next = began_again && rows.front()->seconds > 0 && now >= before.began + rules.again
                                    ? now
                                    : before.until;
            if (now < next)
            {
                show_at(npc, next);
                return;
            }
        }
        else if (showing && rows.front()->priority < before.priority && now < before.began + rules.least)
        {
            show_at(npc, before.began + rules.least);
            return;
        }
        const KnownClip* const body = model->find(engine.current_clip(npc));
        const bool cover = body && wears_face(*model, *body, rules);
        Random& random = host_->kernel().stream(kLayer, npc);
        const auto put_on = [&](const std::string& face, const FaceRow& row) {
            const KnownClip* const clip = face_clip(*model, face, body, cover, before.clip, random.real());
            // The same row only varies, which can wait for a layer as long as it likes.
            const double wait = before.row == rows.front()->id ? kNever : row.wait < 0 ? rules.wait : row.wait;
            if (!clip || !engine.wear_face(npc, clip->facts.name, row.weight, row.fade, wait))
                return false;
            const double until = now + face_seconds(*clip, row.fade, rules, random.real());
            shown_[npc] = {clip->facts.name, rows.front()->id, engine.model_of(npc), rows.front()->priority, now, until};
            show_at(npc, until);
            return true;
        };
        // A model may lack the clips of a row: then the next one that holds for him shows, at last a face at rest.
        for (const FaceRow* const row : rows)
            if (put_on(row->face, *row))
                return;
        for (const std::string& face : rules.resting)
            if (put_on(face, *rows.back()))
                return;
    }

    // ---- script

    // Every class a face row asks for, with who asks.
    std::map<std::string, std::string> face_classes() const
    {
        std::map<std::string, std::string> out;
        for (const FaceRow& row : book_.settings().rows)
            out.emplace(row.face, book_.settings().asked_by);
        return out;
    }

    Value coverage_of(const ModelRepertoire& model, bool all) const
    {
        Value rows = Value::array();
        std::map<std::string, double> reasons;
        double reached = 0, scenes = 0, open = 0, by_name = 0;
        for (const CoverageRow& row : coverage(*settings_, model, face_classes()))
        {
            reached += row.reason.empty();
            scenes += row.scene;
            open += !row.reason.empty() && !row.recorded;
            by_name += row.by_name;
            if (!row.reason.empty())
                ++reasons[row.reason];
            if (all || (!row.reason.empty() && !row.recorded))
                rows.add(Value::object()
                             .set("clip", Value::str(row.clip))
                             .set("classes", list_of(row.classes))
                             .set("uses", list_of(row.uses))
                             .set("asked_by", list_of(row.asked_by))
                             .set("by_name", Value::flag(row.by_name))
                             .set("reason", Value::str(row.reason)));
        }
        Value why = Value::object();
        for (const auto& [reason, count] : reasons)
            why.set(reason, Value::num(count));
        Value out = Value::object();
        out.set("clips", Value::num(static_cast<double>(model.clips().size())))
            .set("reached", Value::num(reached))
            .set("scenes", Value::num(scenes))
            .set("open", Value::num(open))
            .set("by_name", Value::num(by_name))
            .set("reasons", std::move(why))
            .set("rows", std::move(rows));
        return out;
    }

    static ClipAsk ask_of(const Value& args)
    {
        ClipAsk ask;
        ask.use = std::string(args.text_or("use", ""));
        ask.npc = args.entity_or("soldier", kNoHandle);
        if (const Value* const partners = args.get("partners"))
            for (const Value& partner : partners->list)
                ask.partners.push_back(partner.entity);
        ask.has_toward = vector_of(args, "toward", ask.toward);
        ask.travel = args.number_or("travel", 0);
        ask.urgency = args.number_or("urgency", 0);
        return ask;
    }

    static Value value_of(const ClipPick& pick)
    {
        Value parts = Value::array();
        for (const ClipPart& part : pick.parts)
            parts.add(Value::object()
                          .set("soldier", Value::ent(part.npc))
                          .set("clip", Value::str(part.sequence))
                          .set("until", Value::num(part.until_s)));
        Value out = Value::object();
        out.set("parts", std::move(parts))
            .set("seconds", Value::num(pick.seconds))
            .set("ends_at", Value::vec(pick.ends_at))
            .set("ends_stance", Value::str(pick.ends_stance));
        return out;
    }

    void entries(Problems& problems)
    {
        using Kind = Value::Kind;
        ScriptEntries on(host_->registry(), "repertoire", &problems);
        const auto needs = &ScriptEntries::needs;
        const auto takes = &ScriptEntries::takes;
        const std::vector<Param> ask{
            needs("soldier", Kind::entity, {}),
            needs("use", Kind::text, "a use of repertoire.json"),
            takes("partners", Kind::list, "who plays the other parts"),
            takes("toward", Kind::vector, "direction in the world"),
            takes("travel", Kind::number, "units he should come that way"),
            takes("urgency", Kind::number, "0 takes his time, 1 takes the shortest"),
        };
        on.query("uses", "Every use a clip can be asked for, with who asks and how often it was asked in this level",
                 {}, Kind::list, [this](const Value&, Value& out, std::string&) {
                     out = Value::array();
                     if (settings_)
                         for (const ClipUseRow& use : settings_->uses)
                         {
                             const auto asked = asked_.find(use.id);
                             out.add(Value::object()
                                         .set("use", Value::str(use.id))
                                         .set("classes", list_of(use.classes))
                                         .set("actors", Value::num(use.actors))
                                         .set("asked_by", Value::str(use.asked_by))
                                         .set("asked", Value::num(asked == asked_.end() ? 0 : asked->second)));
                         }
                     return true;
                 });
        on.query("pick", "The clip a use would give a soldier now. Each call draws again", ask, Kind::table,
                 [this](const Value& args, Value& out, std::string& error) {
                     ClipPick chosen;
                     if (!pick(ask_of(args), chosen, error))
                         return false;
                     out = value_of(chosen);
                     return true;
                 });
        on.command("play", "Lets a soldier, and his partners, play a clip of a use. Returns what they play", ask,
                   Kind::table, [this](const Value& args, Value& out, std::string& error) {
                       ClipPick chosen;
                       if (!pick(ask_of(args), chosen, error) || !play(chosen, error))
                           return false;
                       out = value_of(chosen);
                       return true;
                   });
        on.query("face", "The face row that holds for a soldier, the one that shows, all that hold and the clip on his face now. "
                 "The rows themselves are values of repertoire.json, under /faces/rows",
                 {needs("soldier", Kind::entity, {})}, Kind::table,
                 [this](const Value& args, Value& out, std::string&) {
                     const Handle npc = args.entity_or("soldier", kNoHandle);
                     const FaceRow* const row = book_.face_of(npc);
                     const auto shown = shown_.find(npc);
                     out = Value::object();
                     Value rows = Value::array();
                     for (const FaceRow* const held : book_.faces_of(npc))
                         rows.add(Value::str(held->id));
                     out.set("row", Value::str(row ? row->id : ""))
                         .set("shows", Value::str(shown == shown_.end() ? "" : shown->second.row))
                         .set("rows", std::move(rows))
                         .set("clip", Value::str(hands() ? hands()->worn_face(npc) : std::string()));
                     return true;
                 });
        on.command("coverage",
                   "For every model that was read: how many clips a behaviour reaches, why the others are not reached, "
                   "and the clips nobody recorded a reason for",
                   {takes("all", Kind::boolean, "list every clip")}, Kind::table,
                   [this](const Value& args, Value& out, std::string&) {
                       out = Value::object();
                       for (const auto& [name, model] : models_)
                           out.set(name, model ? coverage_of(*model, args.flag_or("all", false)) : Value());
                       return true;
                   });
    }

    Host* host_ = nullptr;
    std::shared_ptr<const RepertoireSettings> settings_;
    FaceBook book_;
    std::vector<std::string> watched_;
    std::map<void*, Handle> handles_;
    mutable std::set<Handle> unread_;
    bool told_ = false;
    std::map<std::string, std::shared_ptr<const ModelRepertoire>> models_;
    std::uint64_t reading_ = 0; // of the settings the models are sorted by
    mutable std::map<std::string, int> asked_;
    std::map<Handle, double> due_;
    double next_due_ = kNever;
    double next_look_ = 0;
    std::map<Handle, Shown> shown_;
    std::set<Handle> again_; // an event began a row of theirs, maybe the one they show
    std::map<std::pair<Handle, std::string>, ShownClips> varied_; // of the uses that want no clip twice
};
} // namespace

Module* repertoire_module()
{
    static RepertoireModule module;
    return &module;
}
} // namespace npci
