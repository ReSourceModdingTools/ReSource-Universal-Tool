// The outfits in the game: looks at every soldier once he has a squad, gives him what outfit.json draws for him and
// keeps what soldiers do for each other going.
#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "../actuation/actuation_api.hpp"
#include "../core/module.hpp"
#include "../knowledge/knowledge_api.hpp"
#include "../plugin.hpp"
#include "../script_bridge/script_bridge_api.hpp"
#include "../squad/squad_api.hpp"
#include "outfit_script.hpp"

namespace npci
{
namespace
{
constexpr const char* kFile = "outfit.json";
// Rows of script-bridge.json.
constexpr const char* kWeaponTask = "outfit.weapon_real";
constexpr const char* kSecondWeaponTask = "outfit.second_weapon";
constexpr const char* kBodygroupTask = "outfit.bodygroup";
constexpr const char* kSkinTask = "outfit.skin";
constexpr const char* kNamedSkinTask = "outfit.named_skin";
constexpr const char* kWearsSkinTask = "outfit.wears_skin";
constexpr const char* kCloakTask = "outfit.cloak";
constexpr const char* kTopHealthTask = "outfit.top_health";
constexpr const char* kImmuneTask = "outfit.immune";

class OutfitModule final : public Module, public Outfits
{
  public:
    bool load(Host& host) override
    {
        host_ = &host;
        if (!host.entities() || !host.ticks() || !host.decisions())
        {
            plugin::warn("outfit: this game build gives no entity handles, no server tick or no decisions");
            return false;
        }
        Problems problems;
        register_outfit(
            host.registry(), book_,
            [this](Handle soldier, const std::string& role, std::string& error) {
                return assign(soldier, role, error);
            },
            [this](Handle npc, const std::string& skin, std::string& error) {
                if (hands_ && wear_skin(npc, skin, false))
                    return true;
                error = "his model has no skin " + skin;
                return false;
            },
            [this](Handle npc) { return hands_ ? hands_->model_of(npc) : std::string(); },
            [this](Handle soldier, std::string& error) { return keep_body(soldier, error); }, &problems);
        for (const std::string& problem : problems)
            plugin::warn("outfit: script cannot use %s", problem.c_str());
        host.provide("outfit", static_cast<Outfits*>(this));
        return true;
    }

    void configure(Host& host) override
    {
        std::string text;
        bool changed = false;
        if (!host.data(kFile, text, changed) || !changed)
            return;
        OutfitSettings next;
        Problems problems;
        const bool good = read_outfit_settings(text, next, problems);
        for (const std::string& problem : problems)
            plugin::warn("%s: %s", kFile, problem.c_str());
        if (good)
            book_.configure(next);
        else
            plugin::warn("%s cannot be used%s", kFile, book_.ready() ? ". The previous settings stay" : "");
    }

    void level_start(Host&) override
    {
        book_.clear();
        handles_.clear();
        waiting_.clear();
        skins_.clear();
        own_.clear();
        keeps_.clear();
        silent_.clear();
        health_.clear();
        immune_.clear();
        told_.clear();
        unfit_.clear();
        real_.clear();
        looked_.reset();
    }

    void removed(void* npc) override
    {
        if (const auto silent = silent_.find(npc); silent != silent_.end())
        {
            skins_.erase(silent->second);
            silent_.erase(silent);
        }
        const auto known = handles_.find(npc);
        if (known == handles_.end())
            return;
        book_.forget(known->second);
        waiting_.erase(known->second);
        skins_.erase(known->second);
        own_.forget(known->second);
        keeps_.erase(known->second);
        health_.erase(known->second);
        immune_.erase(known->second);
        handles_.erase(known);
    }

    void decision(Host&, void* npc, const Snapshot& snapshot) override
    {
        if (!npc || snapshot.handle == kNoHandle || !book_.ready())
            return;
        Handle& handle = handles_[npc];
        if (handle != snapshot.handle)
        {
            book_.forget(handle);
            health_.erase(handle);
            skins_.erase(handle);
            own_.forget(handle);
            keeps_.erase(handle);
            handle = snapshot.handle;
        }
        if (!book_.decided(handle) || !skins_.contains(handle) || outranks(handle))
            waiting_.insert(handle);
    }

    void tick(Host& host, double now) override
    {
        if (!book_.ready())
            return;
        hands_ = service_of<Actuation>(host, "actuation");
        squads_ = service_of<SquadService>(host, "squad");
        script_ = service_of<ScriptBridge>(host, "script_bridge");
        if (!hands_ || !squads_)
            return;
        // Weapons and models change here and not in the middle of a decision.
        for (const Handle who : std::exchange(waiting_, {}))
        {
            // Where the skin says who he is, it comes first.
            if (book_.skin_tells(hands_->model_of(who)))
                draw_skin(who);
            const std::string had = hands_->model_of(who);
            if (!book_.decided(who) || outranks(who))
                dress(who, {}, nullptr);
            // His role can come with another model, on which the skin he has already is another number.
            if (const auto worn = skins_.find(who);
                worn != skins_.end() && !worn->second.empty() && hands_->model_of(who) != had)
                wear_skin(who, std::string(worn->second), false);
            draw_skin(who);
        }
        if (looked_ && now < *looked_ + book_.settings().interval)
            return;
        const double passed = looked_ ? now - *looked_ : 0;
        looked_ = now;
        draw_silent(host);
        care(host, now, passed);
    }

    bool of(Handle npc, Outfit& out) const override
    {
        return book_.of(npc, out);
    }
    double trait(Handle npc, std::string_view name, double fallback) const override
    {
        return book_.trait(npc, name, fallback);
    }
    bool can(Handle npc, std::string_view name) const override
    {
        return book_.ability(npc, name) != nullptr;
    }
    double ability(Handle npc, std::string_view name, double fallback) const override
    {
        const double* const value = book_.ability(npc, name);
        return value ? *value : fallback;
    }

  private:
    struct Health
    {
        int own = 0;   // his top health without what others give
        int given = 0; // the one set here
        double due = 0; // healed, but not a whole point yet
    };

    void once(const std::string& line)
    {
        if (told_.insert(line).second)
            plugin::warn("outfit: %s", line.c_str());
    }

    // Whoever became a captain after he got his role is one from his weapon to his body.
    bool outranks(Handle who) const
    {
        MemberView view;
        return squads_ && squads_->member(who, view) && book_.outranks(who, view.traits.rank);
    }

    bool assign(Handle who, const std::string& role, std::string& error)
    {
        const auto& roles = book_.settings().roles;
        if (std::none_of(roles.begin(), roles.end(), [&](const RoleRow& row) { return row.id == role; }))
            error = "outfit.json has no role " + role;
        else if (!hands_ || !squads_)
            error = "the soldiers cannot be reached yet";
        else
        {
            if (!dress(who, role, &error))
                return false;
            // The role can come with another model.
            if (const auto worn = skins_.find(who); worn != skins_.end() && !worn->second.empty())
                wear_skin(who, worn->second, false);
            return true;
        }
        return false;
    }

    // Also before his first decision.
    bool keep_body(Handle who, std::string& error)
    {
        if (!host_->npc(who))
        {
            error = "he is no NPC";
            return false;
        }
        keeps_.insert(who);
        return true;
    }

    // Some NPCs never make a decision, a Tick for one. Whoever still has made none at the next look gets his skin here.
    void draw_silent(Host& host)
    {
        for (const Handle who : host.npcs())
            if (void* const npc = skins_.contains(who) ? nullptr : host.npc(who))
            {
                const auto [known, first] = silent_.try_emplace(npc, who);
                if (first || known->second != who)
                    known->second = who;
                else
                    draw_skin(who);
            }
    }

    // Once for each NPC, also for those without a squad: the skin his model's row in outfit.json draws for him.
    void draw_skin(Handle who)
    {
        if (skins_.contains(who))
            return;
        std::string& skin = skins_[who];
        if (const SkinRow* const row = book_.skins_of(hands_->model_of(who)))
            skin = OutfitBook::draw_skin(*row, host_->kernel().stream("skin", who));
        if (!skin.empty() && !wear_skin(who, skin, true))
            once("no model of this level has the skin " + skin + " for " + hands_->model_of(who));
    }

    // drawn: whoever a level script gave a skin keeps it.
    bool wear_skin(Handle who, const std::string& skin, bool drawn)
    {
        Event facts;
        facts.source = who;
        facts.time = host_->time();
        facts.set("skin", std::string_view(skin)).set("drawn", drawn ? 1.0 : 0.0);
        bool worn = run(kNamedSkinTask, facts);
        const std::string has = hands_->model_of(who);
        if (const SkinRow* const row = worn ? nullptr : book_.skins_of(has))
            for (const auto& [from, to] : row->swap)
                if (has != to && has.find(from) != std::string::npos && fits(who, to) && hands_->give_model(who, to))
                {
                    own_.copied(who, has, to);
                    worn = run(kNamedSkinTask, facts);
                    break;
                }
        if (worn)
            skins_[who] = skin;
        return worn;
    }

    // Without a role: his first look, by chance. False: not now, or never.
    bool dress(Handle who, const std::string& role, std::string* error)
    {
        MemberView view;
        BodyFacts body;
        DroppedWeapon dropped;
        // Whoever a script moves is somebody already. He is looked at again at his next decision.
        if (!host_->npc(who) || !hands_->manages(who) || hands_->unarmed(who) || !squads_->member(who, view) || !hands_->body(who, body) ||
            !body.alive || body.scripted || hands_->stood_down(who) || hands_->weapon_dropped(who, dropped))
        {
            if (error)
                *error = "he is no soldier with a squad and a weapon who is free now";
            return false;
        }
        Recruit recruit;
        recruit.who = who;
        recruit.squad = view.squad;
        recruit.rank = view.traits.rank;
        recruit.facts = facts_of(who, view);
        const std::string had = hands_->model_of(who);
        const OwnLooks::Look own = own_.of(who, {had, skin_of(who)});
        recruit.model = own.model;
        recruit.keeps_body = keeps_.contains(who);
        recruit.body = book_.body_of(recruit.model, [&](const std::string& skin) {
            if (own.model != had)
                return own.skin == skin;
            Event facts;
            facts.source = who;
            facts.time = host_->time();
            facts.set("skin", std::string_view(skin));
            return run(kWearsSkinTask, facts);
        });
        Outfit outfit;
        Appearance look;
        const auto loaded = [this](const std::string& weapon) {
            WeaponFacts facts;
            const bool there = hands_->weapon_named(weapon, facts);
            if (!there)
                once("this level has not loaded " + weapon + ", it is left out");
            return there && real(weapon);
        };
        if (!book_.draw(recruit, loaded, host_->kernel().stream("outfit", who), outfit, look, role))
        {
            if (error)
                *error = "this level has not loaded a weapon of that role";
            return false;
        }
        std::string reason;
        // Before the weapon, which hangs on an attachment of the model.
        if (!wear_body(who, look, own))
        {
            wear_own(who, own);
            for (const auto& [from, to] : look.swap)
            {
                if (hands_->model_of(who).find(from) != std::string::npos && !fits(who, to))
                    continue;
                if (hands_->wear_model(who, from, to, reason))
                    break;
                if (own.model.find(from) != std::string::npos)
                    once("nobody gets the model " + to + " for " + outfit.role + ": " + reason);
            }
        }
        own_.gave(who, own, hands_->model_of(who));
        if (!outfit.weapon.empty() && !hands_->give_weapon(who, outfit.weapon, reason))
        {
            once("nobody gets " + outfit.weapon + ": " + reason);
            book_.keeps_weapon(who);
            outfit.weapon.clear();
        }
        // On his back. What he holds stays in his hands.
        if (!outfit.second_weapon.empty())
        {
            Event facts;
            facts.source = who;
            facts.time = host_->time();
            facts.set("weapon", std::string_view(outfit.second_weapon));
            if (run(kSecondWeaponTask, facts))
                book_.has_second_weapon(who, outfit.second_weapon);
            else
                outfit.second_weapon.clear();
        }
        wear(who, look);
        Event said;
        said.kind = "outfit.assigned";
        said.time = host_->time();
        said.source = who;
        said.squad = view.squad;
        said.at(body.origin);
        said.set("role", std::string_view(outfit.role)).set("weapon", std::string_view(outfit.weapon));
        said.set("label", std::string_view(outfit.label)).set("seniority", outfit.seniority);
        said.set("second_weapon", std::string_view(outfit.second_weapon));
        host_->kernel().publish(std::move(said));
        return true;
    }

    std::optional<std::string> skin_of(Handle who) const
    {
        const auto worn = skins_.find(who);
        return worn != skins_.end() ? std::optional<std::string>(worn->second) : std::nullopt;
    }

    // Somebody without a head to hit or an action to walk with is no soldier any more, so such a model is passed over.
    // It is named 1 time, whoever it was meant for.
    bool fits(Handle who, const std::string& model)
    {
        if (hands_->fits(who, model))
            return true;
        if (unfit_.insert(model).second)
            plugin::warn("outfit: %s. It is passed over", hands_->why().c_str());
        return false;
    }

    // What a role before this one gave him goes.
    void wear_own(Handle who, const OwnLooks::Look& own)
    {
        if (hands_->model_of(who) == own.model)
            return;
        if (!hands_->give_model(who, own.model, true))
        {
            once("he does not get his own model " + own.model + " back: " + hands_->why());
            return;
        }
        // The number of a skin of the other model means nothing on this one.
        if (!wear_skin(who, own.skin.value_or(std::string()), false) && own.skin && !own.skin->empty())
            once("his own model " + own.model + " has no skin " + *own.skin);
        if (!own.skin)
            skins_.erase(who);
    }

    // False: the level has none of them. The model he has then is not always the one he had.
    bool wear_body(Handle who, const Appearance& look, const OwnLooks::Look& own)
    {
        for (const OtherBody& body : look.bodies)
        {
            std::vector<std::string> models = body.row->names;
            // His own model can be 1 of them.
            if (const auto same = std::find(models.begin(), models.end(), own.model); same != models.end())
                std::rotate(models.begin(), same, same + 1);
            if (!body.row->type.empty())
                models = {hands_->model_of_type(body.row->type)};
            if (models.front().empty())
            {
                once("nobody gets the body " + body.row->id + ": the game has no model for the AI settings " +
                     body.row->type);
                continue;
            }
            std::string reasons;
            if (std::none_of(models.begin(), models.end(), [&](const std::string& model) {
                    if (!fits(who, model))
                        return false;
                    if (hands_->give_model(who, model))
                        return true;
                    reasons += (reasons.empty() ? "" : "; ") + hands_->why();
                    return false;
                }))
            {
                if (!reasons.empty())
                    once("nobody gets the body " + body.row->id + ": " + reasons);
                continue;
            }
            // A body that needs a skin shows the wrong side without it.
            const auto worn = [&](const std::string& skin) { return wear_skin(who, skin, false); };
            if (body.skins.empty() || std::any_of(body.skins.begin(), body.skins.end(), worn))
            {
                // The number of a skin of the other model means nothing on this one. A body of the same kind has a skin
                // of the same name.
                if (body.skins.empty())
                {
                    const std::string skin = own.skin.value_or(std::string());
                    const auto old = skins_.find(who);
                    const bool other = old != skins_.end() && !old->second.empty();
                    if ((skin.empty() || !wear_skin(who, skin, false)) && (other || !skin.empty()))
                        wear_skin(who, {}, false);
                }
                book_.has_body(who, *body.row);
                return true;
            }
            once("the model " + hands_->model_of(who) + " has none of the skins of " + body.row->id);
        }
        return false;
    }

    SoldierFacts facts_of(Handle who, const MemberView& view) const
    {
        SoldierFacts facts;
        facts["mechanical"] = view.traits.mechanical;
        facts["leader"] = view.leader;
        facts["stood_down"] = hands_->stood_down(who);
        facts["downed"] = hands_->downed(who);
        const Knowledge* const knowledge = service_of<Knowledge>(*host_, "knowledge");
        double until = 0, strength = 0;
        facts["disoriented"] = knowledge && knowledge->disoriented(who, until, strength);
        return facts;
    }

    // Whether the model of a loaded weapon is there. Without a script that can tell, it counts as there.
    bool real(const std::string& weapon)
    {
        if (const auto known = real_.find(weapon); known != real_.end())
            return known->second;
        if (!script_ || !script_->can_run(kWeaponTask))
            return true;
        Event facts;
        facts.time = host_->time();
        facts.set("weapon", std::string_view(weapon));
        ScriptValue result;
        std::string used;
        if (script_->run(kWeaponTask, facts, &result, &used) != ScriptStatus::done)
            return true;
        const bool there = result.number != 0;
        real_.emplace(weapon, there);
        if (!there)
            once("the model of " + weapon + " is missing, it is left out");
        return there;
    }

    // True when the script did it. A model without the part is no error.
    bool run(const char* task, const Event& facts)
    {
        if (!script_)
            return false;
        if (!script_->can_run(task))
        {
            if (script_->ready())
                once(std::string("no loaded script can do the task ") + task);
            return false;
        }
        ScriptValue result;
        std::string used;
        return script_->run(task, facts, &result, &used) == ScriptStatus::done && result.number != 0;
    }

    void wear(Handle who, const Appearance& look)
    {
        Event facts;
        facts.source = who;
        facts.time = host_->time();
        for (const BodygroupChoice& one : look.bodygroups)
        {
            facts.set("group", std::string_view(one.group)).set("choice", one.choice);
            facts.set("empty", one.empty ? 1.0 : 0.0);
            run(kBodygroupTask, facts);
        }
        if (look.skin)
        {
            facts.set("skin", static_cast<double>(*look.skin));
            run(kSkinTask, facts);
        }
        // Also when the list is empty, for whoever had another role before.
        if (!look.immune.empty() || immune_.contains(who))
        {
            std::string names;
            for (const std::string& name : look.immune)
                names += (names.empty() ? "" : " ") + name;
            facts.set("damage", std::string_view(names));
            run(kImmuneTask, facts);
            if (look.immune.empty())
                immune_.erase(who);
            else
                immune_.insert(who);
        }
    }

    void care(Host& host, double now, double passed)
    {
        std::vector<Standing> all;
        std::map<Handle, BodyFacts> bodies;
        for (const auto& [npc, who] : handles_)
        {
            BodyFacts body;
            if (!host.npc(who) || !hands_->body(who, body) || !body.alive)
                continue;
            Standing one;
            one.who = who;
            one.team = body.team;
            one.place = body.origin;
            one.health_share = body.max_health > 0 ? static_cast<double>(body.health) / body.max_health : 1;
            if (MemberView view; squads_->member(who, view))
            {
                one.squad = view.squad;
                one.facts = facts_of(who, view);
            }
            bodies.emplace(who, body);
            all.push_back(std::move(one));
        }
        for (const Started& effect : book_.pass(all, now))
        {
            if (effect.event.empty())
                continue;
            Event said;
            said.kind = effect.event;
            said.time = now;
            said.source = effect.by;
            said.subject = effect.who;
            said.squad = effect.squad;
            said.at(effect.place).set("effect", std::string_view(effect.effect)).set("seconds", effect.seconds);
            host.kernel().publish(std::move(said));
        }
        for (const auto& [who, body] : bodies)
        {
            mend(who, body, passed);
            cloak(who, body, now);
        }
    }

    // He goes unseen to where he is going. The game itself ends it as he shoots, for a type with "decloakOnShoot".
    void cloak(Handle who, const BodyFacts& body, double now)
    {
        DroppedWeapon dropped;
        const bool free = !body.scripted && !hands_->downed(who) && !hands_->stood_down(who) &&
                          !hands_->weapon_dropped(who, dropped);
        const auto step = book_.cloak(who, body.moving, free, now, host_->kernel().stream("cloak", who));
        if (step == OutfitBook::Cloak::stays)
            return;
        Event facts;
        facts.source = who;
        facts.time = now;
        facts.set("seconds", step == OutfitBook::Cloak::begins ? book_.settings().cloak.seconds : 0.0);
        run(kCloakTask, facts);
    }

    void mend(Handle who, const BodyFacts& body, double passed)
    {
        const OutfitSettings& settings = book_.settings();
        const double boost = settings.health_trait.empty() ? 0 : book_.trait(who, settings.health_trait, 0);
        const double rate = settings.heal_trait.empty() ? 0 : book_.trait(who, settings.heal_trait, 0);
        auto known = health_.find(who);
        if (known == health_.end() && boost == 0 && rate == 0)
            return;
        if (known == health_.end())
            known = health_.emplace(who, Health{body.max_health, body.max_health, 0}).first;
        Health& health = known->second;
        // Somebody else set another one: that is his own now.
        if (body.max_health != health.given)
            health.own = health.given = body.max_health;
        const int top = static_cast<int>(std::lround(health.own * (1 + boost)));
        if (top != health.given && top > 0)
        {
            Event facts;
            facts.source = who;
            facts.time = host_->time();
            facts.set("health", static_cast<double>(top));
            if (run(kTopHealthTask, facts))
                health.given = top;
        }
        if (rate > 0 && body.health < health.given && !hands_->downed(who))
        {
            health.due += rate * passed;
            // The game keeps health in whole points.
            if (const double whole = std::floor(health.due); whole >= 1 && hands_->heal(who, whole))
                health.due -= whole;
        }
        else
            health.due = 0;
        if (boost == 0 && rate == 0 && health.given == health.own)
            health_.erase(known);
    }

    Host* host_ = nullptr;
    Actuation* hands_ = nullptr;
    SquadService* squads_ = nullptr;
    ScriptBridge* script_ = nullptr;
    OutfitBook book_;
    std::map<void*, Handle> silent_; // seen before their first decision, if they ever make one
    std::map<void*, Handle> handles_;
    std::set<Handle> waiting_;
    std::map<Handle, std::string> skins_; // the named skin of whoever was looked at, empty: his own
    OwnLooks own_;
    std::set<Handle> keeps_; // his body, a script asked for it
    std::map<Handle, Health> health_;
    std::set<Handle> immune_; // whose role takes nothing from some damage
    std::set<std::string> told_;
    std::set<std::string> unfit_; // models that were named as passed over
    std::map<std::string, bool> real_; // weapons whose model was looked for in this level
    std::optional<double> looked_;
};
} // namespace

Module* outfit_module()
{
    static OutfitModule module;
    return &module;
}
} // namespace npci
