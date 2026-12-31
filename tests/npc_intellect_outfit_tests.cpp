// Tests of plugins/npc_intellect/outfit: chance gives a squad its roles, weapons and traits from outfit.json alone,
// and what soldiers do for each other ends when they are gone or cannot act.
#include "../plugins/npc_intellect/data/settings_json.hpp"
#include "../plugins/npc_intellect/kernel/kernel.hpp"
#include "../plugins/npc_intellect/kernel/registry.hpp"
#include "../plugins/npc_intellect/outfit/outfit_script.hpp"
#include "npc_intellect_tests.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

using namespace npci;
using npci_tests::check;

namespace
{
constexpr SquadId kSquad = 5;
constexpr Handle kGiver = 1;
constexpr Handle kMate = 2;
constexpr Handle kMachine = 3;
constexpr Handle kEnemy = 4;

OutfitSettings shipped(Problems& problems)
{
    std::string text;
    read_file(npci_tests::profile_folder() / "outfit.json", text);
    OutfitSettings settings;
    read_outfit_settings(text, settings, problems);
    return settings;
}

OutfitSettings shipped()
{
    Problems problems;
    return shipped(problems);
}

bool everything(const std::string&)
{
    return true;
}

Recruit recruit(Handle who, double rank = 0, bool mechanical = false)
{
    Recruit one;
    one.who = who;
    one.squad = kSquad;
    one.rank = rank;
    one.facts = {{"mechanical", mechanical}, {"leader", false}};
    return one;
}

Standing standing(Handle who, const Vec3& place, bool mechanical = false)
{
    Standing one;
    one.who = who;
    one.squad = kSquad;
    one.team = 2;
    one.place = place;
    one.facts = {{"mechanical", mechanical}, {"disoriented", false}, {"stood_down", false}, {"downed", false}};
    return one;
}

bool give(OutfitBook& book, Random& chance, Handle who, std::string_view role = {}, double rank = 0)
{
    Outfit outfit;
    Appearance look;
    return book.draw(recruit(who, rank), everything, chance, outfit, look, role);
}

double own(const Outfit& outfit, std::string_view name)
{
    for (const auto& [known, value] : outfit.traits)
        if (known == name)
            return value;
    return -1;
}

void settings_tests()
{
    Problems problems;
    const OutfitSettings settings = shipped(problems);
    check(problems.empty() && !settings.roles.empty() && settings.interval > 0,
          "outfit: the shipped outfit.json loads with 0 problems");
    OutfitSettings kept = settings;
    check(!read_outfit_settings("[", kept, problems) && !problems.empty() &&
              kept.roles.size() == settings.roles.size(),
          "outfit: a broken file is refused and changes nothing");
}

void draw_tests()
{
    const OutfitSettings settings = shipped();
    const auto squad = [&](std::uint64_t key) {
        Kernel kernel;
        OutfitBook book;
        book.configure(settings);
        std::string all;
        for (Handle who = 1; who <= 12; ++who)
        {
            Outfit outfit;
            Appearance look;
            if (!book.draw(recruit(who), everything, kernel.stream("outfit", key + who), outfit, look))
                all += "none";
            all += outfit.role + "/" + outfit.weapon + "/" + std::to_string(outfit.seniority) + ";";
        }
        return all;
    };
    const std::string first = squad(0);
    check(first == squad(0), "outfit: the same seed gives the same outfits");
    check(first != squad(1000), "outfit: another soldier gets another outfit");

    Kernel kernel;
    OutfitBook book;
    book.configure(settings);
    const auto missing = [&](const std::string& weapon) {
        for (const RoleRow& row : settings.roles)
            if (row.id == "lmg")
                for (const auto& entry : row.weapons)
                    if (std::find(entry.begin(), entry.end(), weapon) != entry.end())
                        return false;
        return true;
    };
    bool found = false;
    for (Handle who = 1; who <= 60; ++who)
    {
        Outfit outfit;
        Appearance look;
        book.draw(recruit(who), missing, kernel.stream("outfit", who), outfit, look);
        found = found || outfit.role == "lmg";
    }
    check(!found, "outfit: nobody gets a role whose weapons the level has not loaded");

    Outfit outfit;
    Appearance look;
    check(!book.draw(recruit(100, 0, true), everything, kernel.stream("outfit", 100), outfit, look) &&
              book.decided(100) && !book.of(100, outfit),
          "outfit: a machine has no role and is not asked again");
    const auto of_this_game = [](const std::string& weapon) { return !weapon.starts_with("mp_weapon_tf2_"); };
    check(book.draw(recruit(101, 3), of_this_game, kernel.stream("outfit", 101), outfit, look) &&
              outfit.role == "captain" && outfit.weapon.empty(),
          "outfit: a captain without a ported weapon keeps his own");
    for (const RoleRow& row : settings.roles)
    {
        const bool ported = book.draw(recruit(104), everything, kernel.stream("outfit", 104), outfit, look, row.id) &&
                            !of_this_game(outfit.weapon);
        check(ported, "outfit: every role takes a ported Titanfall 2 weapon when there is one");
        const auto fallback = std::find_if(row.weapons.begin(), row.weapons.end(), [&](const auto& entry) {
            return entry.empty() || std::any_of(entry.begin(), entry.end(), of_this_game);
        });
        const bool own = fallback != row.weapons.end() && fallback->empty();
        check(book.draw(recruit(105), of_this_game, kernel.stream("outfit", 105), outfit, look, row.id) &&
                  of_this_game(outfit.weapon) && outfit.weapon.empty() == own,
              "outfit: every role falls back to a weapon of this game or his own");
    }
    check(book.draw(recruit(102), everything, kernel.stream("outfit", 102), outfit, look, "sniper") &&
              outfit.role == "sniper" && !outfit.weapon.empty(),
          "outfit: a role can be asked for");
    check(!book.draw(recruit(103), everything, kernel.stream("outfit", 103), outfit, look, "no_such_role"),
          "outfit: a role nobody wrote is refused");
    book.keeps_weapon(102);
    check(book.of(102, outfit) && outfit.weapon.empty(), "outfit: whoever could not get the weapon has his own");
    book.forget(102);
    check(!book.decided(102), "outfit: who is gone is forgotten");
}

void loadout_tests()
{
    const OutfitSettings settings = shipped();
    const std::map<std::string, std::set<std::string>> wanted{
        {"rifleman", {"rspn101", "vinson", "hemlok"}},
        {"lmg", {"lmg"}},
        {"smg", {"car", "r97", "alternator_smg"}},
        {"shotgunner", {"shotgun", "mastiff"}},
        {"marksman", {"dmr", "g2", "doubletake"}},
        {"sniper", {"sniper"}},
        {"anti_titan", {"rocket_launcher", "arc_launcher", "defender", "mgl"}},
        {"demolitionist", {"softball", "pulse_lmg", "epg", "smr"}},
        {"comms", {"shotgun_pistol"}},
        {"medic", {"wingman_n"}},
        {"crowd_control", {"esaw"}},
        {"amped_wall", {"rspn101", "vinson", "hemlok"}}};
    for (const auto& [id, names] : wanted)
    {
        const auto row = std::find_if(settings.roles.begin(), settings.roles.end(),
                                      [&](const RoleRow& one) { return one.id == id; });
        std::set<std::string> carried;
        if (row != settings.roles.end() && !row->weapons.empty())
            for (const std::string& weapon : row->weapons.front())
                carried.insert(weapon.substr(std::string("mp_weapon_tf2_").size()));
        check(carried == names, "outfit: every role carries what it was given");
        if (carried != names)
            std::printf("  %s\n", id.c_str());
        if (row != settings.roles.end())
            check(row->immune.empty() == (id != "crowd_control"), "outfit: gas does nothing to the gas man only");
    }

    OutfitBook book;
    book.configure(settings);
    const auto everything = [](const std::string&) { return true; };
    Kernel kernel;
    Outfit outfit;
    Appearance look;
    check(book.draw(recruit(200), everything, kernel.stream("outfit", 200), outfit, look, "crowd_control") &&
              !look.immune.empty(),
          "outfit: what he is immune to is part of how he is fitted out");
}

// The empty model of the head is a man without his helmet.
void helmet_tests()
{
    OutfitSettings settings = shipped();
    const auto helmets = [](const OutfitSettings& with, const std::string& role, const std::string& model, double rank) {
        OutfitBook book;
        book.configure(with);
        Kernel kernel;
        int bare = 0, wrong = 0;
        std::set<int> heads;
        for (int i = 0; i < 500; i++)
        {
            Recruit one = recruit(static_cast<Handle>(1000 + i), rank);
            one.model = model;
            Outfit outfit;
            Appearance look;
            if (!book.draw(one, everything, kernel.stream("outfit", one.who), outfit, look, role) ||
                look.bodygroups.size() != 1 || look.bodygroups.front().group != "head")
            {
                wrong++;
                continue;
            }
            bare += look.bodygroups.front().empty;
            heads.insert(static_cast<int>(look.bodygroups.front().choice * 2));
        }
        return wrong ? -1 : heads.size() == 2 ? bare : -2;
    };
    for (const RoleRow& role : settings.roles)
        for (const char* const side : {"imc_grunt_rifle", "mlt_grunt_rifle"})
            for (const double rank : {0.0, 1.0, 2.0})
                check(helmets(settings, role.id, side, rank) == 0,
                      ("outfit: everybody wears a helmet and all of them appear, " + role.id).c_str());
    for (const BodyRow& body : settings.bodies)
    {
        for (const std::string& model : body.models)
            check(helmets(settings, "", model, 0) == 0, ("outfit: a helmet for whoever has the body " + body.id).c_str());
        for (const std::string& model : body.names)
            check(helmets(settings, "", model, 0) == 0, ("outfit: a helmet on the body " + body.id).c_str());
    }

    // Promoted: he is drawn again as captain.
    {
        OutfitBook book;
        book.configure(settings);
        Kernel kernel;
        bool covered = true;
        for (int i = 0; i < 200; i++)
            for (const char* const role : {"rifleman", "captain"})
            {
                Outfit outfit;
                Appearance look;
                covered = book.draw(recruit(77, 2), everything, kernel.stream("outfit", 77), outfit, look, role) &&
                          look.bodygroups.size() == 1 && !look.bodygroups.front().empty && covered;
            }
        check(covered, "outfit: a promoted man keeps wearing a helmet");
    }

    LookRow bare;
    bare.id = "bare";
    bare.roles = {"medic"};
    bare.bodygroups = {"head"};
    bare.empty = 1;
    settings.looks.push_back(bare);
    check(helmets(settings, "medic", "imc_grunt_rifle", 0) == 500, "outfit: a row can leave a role without helmets");
    check(helmets(settings, "captain", "imc_grunt_rifle", 0) == 0, "outfit: and the other roles keep theirs");
    settings.looks.back().empty = 0.5;
    const int some = helmets(settings, "medic", "imc_grunt_rifle", 0);
    check(some > 150 && some < 350, "outfit: or only some of them");
}

void trait_tests()
{
    const TraitCurve line{{{0, 0}, {0.5, 1}, {1, 3}}, 0, 0, 3};
    check(curve_at(line, 0.25) == 0.5 && curve_at(line, 0.75) == 2 && curve_at(line, -1) == 0 &&
              curve_at(line, 2) == 3,
          "outfit: a trait follows its points and stays level beyond them");

    // The same soldiers as recruits and as veterans.
    OutfitSettings settings = shipped();
    const auto average = [&](double seniority, std::string_view trait, bool& inside) {
        settings.seniority = {seniority, 0};
        for (RoleRow& row : settings.roles)
            row.seniority.reset();
        Kernel kernel;
        OutfitBook book;
        book.configure(settings);
        const TraitCurve& curve = settings.traits.find(trait)->second;
        double sum = 0;
        constexpr int kMen = 200;
        for (Handle who = 1; who <= kMen; ++who)
        {
            Outfit outfit;
            Appearance look;
            book.draw(recruit(who), everything, kernel.stream("outfit", who), outfit, look, "rifleman");
            const double value = own(outfit, trait);
            sum += value;
            inside = inside && value >= curve.least && value <= curve.most &&
                     std::abs(value - std::clamp(curve_at(curve, seniority), curve.least, curve.most)) <=
                         curve.margin + 1e-9;
        }
        return sum / kMen;
    };
    bool inside = true;
    check(average(0.1, "panic_resistance", inside) < average(0.8, "panic_resistance", inside),
          "outfit: a recruit panics sooner than a veteran");
    check(average(0.1, "surrender", inside) > average(0.8, "surrender", inside),
          "outfit: a recruit gives up sooner than a veteran");
    check(inside, "outfit: the difference between men stays inside its margin and limits");
}

void aura_tests()
{
    // Names no code knows.
    OutfitSettings settings = shipped();
    RoleRow role;
    role.id = "piper";
    role.share = 1;
    role.rank_low = -10;
    role.rank_high = 10;
    role.abilities["whistle"] = 2.5;
    Aura aura;
    aura.gift = {"cheer", 0.5, GiftHow::add};
    aura.radius = 500;
    aura.while_ = {{"stood_down", false}};
    role.auras.push_back(aura);
    aura.gift = {"cheer", 0.4, GiftHow::add};
    role.auras.push_back(aura);
    settings.roles.push_back(role);
    settings.traits["cheer"] = {{{0, 0.25}}, 0, 0, 1};

    Kernel kernel;
    Random& chance = kernel.stream("test");
    OutfitBook book;
    book.configure(settings);
    give(book, chance, kGiver, "piper");
    give(book, chance, kMate, "rifleman");
    const double* const whistle = book.ability(kGiver, "whistle");
    check(whistle && *whistle == 2.5 && !book.ability(kMate, "whistle"),
          "outfit: an ability is what a row says, for that role only");

    Standing giver = standing(kGiver, {});
    Standing mate = standing(kMate, {300, 0, 0});
    const auto cheer = [&](const std::vector<Standing>& all, double now) {
        book.pass(all, now);
        return book.trait(kMate, "cheer", 0);
    };
    check(cheer({giver, mate}, 1) == 0.75, "outfit: the strongest aura of a kind counts, once");
    check(book.trait(kGiver, "cheer", 0) == 0.25, "outfit: a giver has nothing of it unless the row says so");
    check(cheer({mate}, 2) == 0.25, "outfit: a dead giver gives nothing");
    mate.place = {600, 0, 0};
    check(cheer({giver, mate}, 3) == 0.25, "outfit: out of the radius there is nothing");
    mate.place = {300, 0, 0};
    mate.team = 3;
    check(cheer({giver, mate}, 4) == 0.25, "outfit: the other side gets nothing");
    mate.team = 2;
    giver.facts["stood_down"] = true;
    check(cheer({giver, mate}, 5) == 0.25, "outfit: a giver who gave up gives nothing");
}

void shipped_role_tests()
{
    Kernel kernel;
    Random& chance = kernel.stream("test");
    OutfitBook book;
    const OutfitSettings settings = shipped();
    book.configure(settings);
    give(book, chance, kGiver, "comms");
    give(book, chance, kMate, "rifleman");
    Standing giver = standing(kGiver, {});
    book.pass({giver, standing(kMate, {100, 0, 0}), standing(kMachine, {100, 0, 0}, true)}, 1);
    check(book.trait(kMachine, "hack_resistance", 0) == 1 && book.trait(kMate, "hack_resistance", 0) < 1 &&
              book.trait(kMate, "hack_resistance", 0) > 0,
          "outfit: next to a comms man a machine cannot be hacked, a man only less easily");
    giver.facts["disoriented"] = true;
    book.pass({giver, standing(kMachine, {100, 0, 0}, true)}, 2);
    check(book.trait(kMachine, "hack_resistance", 0) == 0, "outfit: a disoriented comms man protects nobody");
    check(book.ability(kGiver, "drone_recon") && !book.ability(kMate, "drone_recon"),
          "outfit: only the comms man sends out drones");

    book.clear();
    give(book, chance, kGiver, "medic");
    give(book, chance, kMate, "rifleman");
    book.pass({standing(kGiver, {}), standing(kMate, {100, 0, 0})}, 3);
    check(book.trait(kMate, settings.heal_trait, 0) > 0 && book.trait(kMate, settings.health_trait, 0) > 0,
          "outfit: a medic heals those around him and lets them take more");
}

void effect_tests()
{
    OutfitSettings settings = shipped();
    const auto stim = std::find_if(settings.effects.begin(), settings.effects.end(),
                                   [](const EffectRow& row) { return row.id == "stim"; });
    check(stim != settings.effects.end(), "outfit: the shipped file has a stim");
    if (stim == settings.effects.end())
        return;
    const EffectRow row = *stim;
    Kernel kernel;
    Random& chance = kernel.stream("test");
    OutfitBook book;
    book.configure(settings);
    give(book, chance, kGiver, "medic");
    give(book, chance, kMate, "rifleman");
    give(book, chance, kEnemy, "rifleman");
    Standing medic = standing(kGiver, {});
    Standing hurt = standing(kMate, {100, 0, 0});
    Standing enemy = standing(kEnemy, {50, 0, 0});
    enemy.team = 3;
    enemy.health_share = 0.1;
    check(book.pass({medic, hurt, enemy}, 10).empty(), "outfit: nobody healthy and no enemy gets a stim");
    hurt.health_share = row.health_below / 2;
    const std::vector<Started> started = book.pass({medic, hurt, enemy}, 11);
    check(started.size() == 1 && started[0].by == kGiver && started[0].who == kMate &&
              started[0].event == row.event && started[0].seconds == row.seconds,
          "outfit: the one who is hurt gets a stim");
    check(book.trait(kMate, "footing", 0) == 1, "outfit: a stim keeps him on his feet");
    book.pass({medic, hurt}, 11 + row.seconds - 0.1);
    check(book.trait(kMate, "footing", 0) == 1, "outfit: a stim lasts as long as its row says");
    const double wait = std::max(row.pause, row.patient_pause);
    double again = 0;
    for (double now = 11 + row.seconds; now < 11 + wait + 1 && again == 0; now += 0.5)
        if (!book.pass({medic, hurt}, now).empty())
            again = now;
        else if (now < 11 + row.seconds + 0.1)
            check(book.trait(kMate, "footing", 0) < 1, "outfit: then he is as he was");
    check(again >= 11 + wait, "outfit: the same man waits for his next stim");
}

void script_tests()
{
    Kernel kernel;
    Random& chance = kernel.stream("test");
    OutfitBook book;
    book.configure(shipped());
    Registry registry;
    Problems problems;
    std::string worn;
    Handle kept = kNoHandle;
    register_outfit(
        registry, book,
        [&](Handle soldier, const std::string& role, std::string& error) {
            if (give(book, chance, soldier, role))
                return true;
            error = "no such role";
            return false;
        },
        [&](Handle, const std::string& skin, std::string& error) {
            worn = skin;
            error = skin == "none" ? "no such skin" : "";
            return error.empty();
        },
        [](Handle) { return std::string("mdl/test/imc_grunt_rifle.rmdl"); },
        [&](Handle soldier, std::string&) {
            kept = soldier;
            return true;
        },
        &problems);
    check(problems.empty(), "outfit: the registry takes every entry");
    const auto soldier = [] { return Value::object().set("soldier", Value::ent(kGiver)); };
    std::string error;
    Value out;
    check(registry.call("outfit.assign", soldier().set("role", Value::str("medic")), out, error),
          "outfit: script gives a role");
    check(registry.call("outfit.keep_body", soldier(), out, error) && kept == kGiver,
          "outfit: script lets a man keep his body");
    check(!registry.call("outfit.assign", soldier().set("role", Value::str("no_such_role")), out, error) &&
              !error.empty(),
          "outfit: script gets a reason for a role nobody wrote");
    registry.call("outfit.assign", soldier().set("role", Value::str("medic")), out, error);
    check(registry.call("outfit.of", soldier(), out, error) && out.text_or("role", "") == "medic",
          "outfit: script reads the role");
    check(registry.call("outfit.can", soldier().set("ability", Value::str("stim")), out, error) &&
              out == Value::flag(true),
          "outfit: script reads an ability");
    check(registry.call("outfit.trait", soldier().set("name", Value::str("mobility")), out, error) &&
              out.kind == Value::Kind::number,
          "outfit: script reads a trait");
    check(registry.call("outfit.wear_skin", soldier().set("skin", Value::str("Desert")), out, error) && worn == "Desert",
          "outfit: script gives a skin");
    check(!registry.call("outfit.wear_skin", soldier().set("skin", Value::str("none")), out, error) && !error.empty(),
          "outfit: script gets a reason for a skin the model lacks");
    const SkinRow* const row = book.skins_of("mdl/test/imc_grunt_rifle.rmdl");
    check(row && registry.call("outfit.skins", soldier(), out, error) && out.text_or("id", "") == row->id,
          "outfit: script reads the skins of a soldier");
    const auto share = [&](const char* skin, double value) {
        return registry.call("outfit.skin_share",
                             Value::object()
                                 .set("row", Value::str(row ? row->id : ""))
                                 .set("skin", Value::str(skin))
                                 .set("share", Value::num(value)),
                             out, error);
    };
    check(share("", 0) && share("Desert", 1) && row && OutfitBook::draw_skin(*row, chance) == "Desert",
          "outfit: script sets how many wear a skin");
    check(!share("no such skin", 1) && !share("Desert", -1), "outfit: a wrong skin or share is refused");
}

void skin_tests()
{
    const OutfitSettings settings = shipped();
    check(!settings.skins.empty(), "outfit: the shipped settings name skins");
    Kernel kernel;
    Random& chance = kernel.stream("test");
    OutfitBook book;
    book.configure(settings);
    for (const SkinRow& row : settings.skins)
    {
        bool own = true;
        for (int i = 0; i < 50; i++)
            own = own && OutfitBook::draw_skin(row, chance).empty();
        check(own, ("outfit: as shipped everybody keeps the first skin, " + row.id).c_str());
        for (const auto& [part, model] : row.swap)
            check(book.skins_of(model) && book.skins_of(model)->id == row.id,
                  ("outfit: the model with the skins is in the same row, " + model).c_str());
    }
    SkinRow mixed;
    mixed.shares = {{"", 1}, {"a", 3}, {"b", 0}};
    std::map<std::string, int> count;
    for (int i = 0; i < 4000; i++)
        count[OutfitBook::draw_skin(mixed, chance)]++;
    check(count["b"] == 0 && count[""] > 800 && count[""] < 1200, "outfit: skins follow their shares");
    check(!book.skins_of("mdl/test/no_such_model.rmdl"), "outfit: a model without a row has no skins");
}

void body_tests()
{
    const OutfitSettings settings = shipped();
    Kernel kernel;
    OutfitBook book;
    book.configure(settings);
    const auto role_of = [&](const char* model, const std::string& skin, double rank = 0) {
        Recruit one = recruit(1, rank);
        one.body = book.body_of(model, [&](const std::string& name) { return name == skin; });
        Outfit outfit;
        Appearance look;
        book.forget(1);
        book.draw(one, everything, kernel.stream("outfit", 1), outfit, look);
        check(!one.body || look.swap.empty(), "outfit: a body that says who he is stays");
        return one.body ? outfit.role : std::string();
    };
    check(role_of("models/humans/imc_grunt/battle_rifle/imc_grunt_battle_rifle.rmdl", "") == "rifleman",
          "outfit: IMC Rifleman of Titanfall 1");
    check(role_of("models/humans/imc_grunt/captain/imc_grunt_captain.rmdl", "", 2) == "comms",
          "outfit: IMC Grunt Captain of Titanfall 1, whatever his rank");
    check(role_of("models/humans/imc_grunt/anti_titan/imc_grunt_anti_titan.rmdl", "") == "demolitionist",
          "outfit: IMC Anti-Titan of Titanfall 1");
    const char* const militia = "models/humans/mcor_grunt/battle_rifle/mcor_grunt_battle_rifle.rmdl";
    check(role_of(militia, "imc_urban") == "shotgunner" && role_of(militia, "") == "rifleman",
          "outfit: a Militia Rifleman is a Shotgunner only in the colors of the IMC");
    check(role_of("models/humans/mcor_grunt/captain/mcor_grunt_captain.rmdl", "imc_urban") == "medic",
          "outfit: a Militia Grunt Captain in the colors of the IMC is a Medic");
    check(book.skin_tells(militia) && !book.skin_tells("models/humans/grunts/imc_grunt_rifle.rmdl"),
          "outfit: whose skin says who he is");
    check(role_of("models/humans/grunts/imc_grunt_rifle.rmdl", "").empty(),
          "outfit: a body that several roles wear says nothing");
    check(role_of("models/humans/grunts/imc_grunt_shield_captain.rmdl", "") == "captain" &&
              role_of("mdl/ports/imc_grunt_shield_captain_a536de87/imc_grunt_shield_captain.rmdl", "", 3) == "captain",
          "outfit: the Shield Captain is the captain");
    check(role_of("models/humans/grunts/imc_grunt_lmg.rmdl", "", 3) == "captain",
          "outfit: a machine gunner with the rank of a captain is the captain");
    check(role_of("models/humans/grunts/imc_grunt_lmg.rmdl", "") == "lmg" &&
              role_of("mdl/ports/mlt_grunt_smg_412ed3d1/mlt_grunt_smg.rmdl", "") == "smg" &&
              role_of("mdl/ports/imc_grunt_shotgun_87399b27/imc_grunt_shotgun.rmdl", "") == "shotgunner",
          "outfit: a body made for 1 weapon gets the role of that weapon");

    check(role_of("models/humans/imc_pilot/male_dm/imc_pilot_male_dm.rmdl", "") == "sniper" &&
              book.ability(1, settings.cloak.ability),
          "outfit: IMC Marksman of Titanfall 1 can cloak");
    Random& chance = kernel.stream("cloak");
    using Cloak = OutfitBook::Cloak;
    const CloakSettings& cloak = settings.cloak;
    const double most = cloak.pause.middle + cloak.pause.margin;
    check(book.cloak(1, true, true, 0, chance) == Cloak::stays || cloak.pause.middle == 0,
          "outfit: nobody cloaks as he arrives");
    check(book.cloak(1, false, true, most, chance) == Cloak::stays, "outfit: who stands does not cloak");
    check(book.cloak(1, true, false, most, chance) == Cloak::stays, "outfit: who is not free does not cloak");
    check(book.cloak(1, true, true, most, chance) == Cloak::begins, "outfit: on his way he cloaks");
    check(book.cloak(1, false, true, most + cloak.stands / 2, chance) == Cloak::stays &&
              book.cloak(1, false, true, most + cloak.stands, chance) == Cloak::ends,
          "outfit: the cloak ends where he stays");
    check(book.cloak(1, true, true, most + cloak.stands + 0.1, chance) == Cloak::stays,
          "outfit: a pause before he cloaks again");
    const double again = 2 * most + cloak.stands;
    check(book.cloak(1, true, true, again, chance) == Cloak::begins &&
              book.cloak(1, true, true, again + cloak.seconds, chance) == Cloak::stays &&
              book.cloak(1, true, true, again + cloak.seconds + most, chance) == Cloak::begins,
          "outfit: a cloak ends by itself and comes back after its pause");
    Outfit outfit;
    Appearance look;
    book.draw(recruit(2), everything, chance, outfit, look, "sniper");
    check(book.cloak(2, true, true, 1000, chance) == Cloak::stays && !book.ability(2, cloak.ability),
          "outfit: another sniper has no cloak");
}

// The soldiers of Titanfall 1 among those of a normal squad.
void joining_body_tests()
{
    const OutfitSettings settings = shipped();
    Kernel kernel;
    OutfitBook book;
    book.configure(settings);
    const char* const imc = "models/humans/grunts/imc_grunt_rifle.rmdl";
    const char* const militia = "models/humans/grunts/mlt_grunt_rifle.rmdl";
    Handle who = 1000;
    Outfit outfit;
    const auto look_of = [&](const char* model, const std::string& role, double rank = 0) {
        Recruit one = recruit(++who, rank);
        one.squad = kNoSquad;
        one.model = model;
        Appearance look;
        book.draw(one, everything, kernel.stream("outfit", who), outfit, look, role);
        return look;
    };
    // The user's list of 2026-12-31 and the Militia's own colors: class, side and the only body of the class.
    const std::map<std::pair<std::string, std::string>, std::string> list = {
        {{"comms", "imc_grunt_"}, "tf1_imc_captain"},
        {{"demolitionist", "imc_grunt_"}, "tf1_imc_anti_titan"},
        {{"shotgunner", "imc_grunt_"}, "tf1_gray_militia_rifleman"},
        {{"medic", "imc_grunt_"}, "tf1_gray_militia_captain"},
        {{"sniper", "imc_grunt_"}, "tf1_imc_marksman"},
        {{"comms", "mlt_grunt_"}, "tf1_militia_captain"},
        {{"demolitionist", "mlt_grunt_"}, "tf1_militia_anti_titan"},
        {{"shotgunner", "mlt_grunt_"}, "tf1_militia_shotgunner"},
        {{"medic", "mlt_grunt_"}, "tf1_militia_medic"},
        {{"sniper", "mlt_grunt_"}, "tf1_militia_marksman"},
    };
    // The common soldier has several, by his experience.
    const std::map<std::string, std::set<std::string>> common = {
        {imc, {"tf2_imc_rifle", "tf2_imc_smg", "tf2_imc_shotgun", "tf2_imc_lmg"}},
        {militia, {"tf2_militia_rifle", "tf2_militia_smg", "tf2_militia_shotgun", "tf2_militia_lmg"}},
    };
    const auto veteran_of = [&](const char* model) {
        return std::string(model == imc ? "tf1_imc_rifleman" : "tf1_militia_rifleman");
    };
    const auto step = [&](const char* id) {
        for (const ExperienceRow& row : settings.experience)
            if (row.id == id)
                return row.from;
        return -1.0;
    };
    std::map<std::pair<std::string, std::string>, std::string> joined;
    for (const BodyRow& row : settings.bodies)
        if (row.joins() && row.role != "rifleman" && row.role != "captain")
            joined[{row.role, row.beside.front()}] += row.id;
    check(joined == list, "outfit: every class of the list has its body of Titanfall 1 and no other");
    for (const auto& [place, id] : list)
    {
        const auto& [role, side] = place;
        const char* const model = side == "imc_grunt_" ? imc : militia;
        bool all = true, named = true;
        std::set<std::string> skins;
        std::size_t wanted = 0;
        for (int i = 0; i < 500; i++)
        {
            const Appearance look = look_of(model, role);
            const bool right = look.bodies.size() == 1 && look.bodies.front().row->id == id;
            all = all && right;
            if (!right)
                continue;
            wanted = look.bodies.front().row->skins.size();
            named = named && look.bodies.front().skins.size() == wanted;
            if (wanted > 0)
                skins.insert(look.bodies.front().skins.front());
        }
        check(all, ("outfit: nobody of the class keeps the old look, " + id).c_str());
        check(named && skins.size() == wanted, ("outfit: every skin of the body appears, " + id).c_str());
    }
    // Drawn by chance, whatever class comes out.
    std::set<std::string> seen;
    bool chance_right = true;
    for (const char* const model : {imc, militia})
        for (int i = 0; i < 2000; i++)
        {
            const Appearance look = look_of(model, "");
            const auto body = list.find({outfit.role, model == imc ? "imc_grunt_" : "mlt_grunt_"});
            for (const OtherBody& one : look.bodies)
                chance_right = chance_right && one.row->id != "tf2_shield_captain";
            for (const auto& [from, to] : look.swap)
                chance_right = chance_right && to.find("shield_captain") == std::string::npos;
            if (outfit.role == "rifleman")
                continue;
            chance_right = chance_right && (body == list.end() ? look.bodies.empty()
                                                              : look.bodies.size() == 1 &&
                                                                    look.bodies.front().row->id == body->second);
            if (body != list.end())
                seen.insert(body->second);
        }
    check(chance_right && seen.size() == list.size(), "outfit: also those of a squad drawn by chance wear the bodies");
    // The common soldiers: the experienced ones in the body of Titanfall 1, the others in all of Titanfall 2.
    for (const auto& [model, looks_of_two] : common)
        for (const double rank : {-1.0, 0.0, 1.0, 3.0})
        {
            constexpr int soldiers = 6000;
            std::map<std::string, int> first;
            bool right = true;
            int experienced = 0;
            const char* const own = model == imc ? imc : militia;
            for (int i = 0; i < soldiers; i++)
            {
                const Appearance look = look_of(own, "rifleman", rank);
                const bool veteran = outfit.seniority >= step("seasoned");
                experienced += veteran;
                std::set<std::string> all;
                for (const OtherBody& one : look.bodies)
                    all.insert(one.row->id);
                std::set<std::string> wanted = looks_of_two;
                wanted.insert(veteran_of(own));
                // Every one is named, so that one the level lacks gives its share to the others.
                right = right && all == wanted &&
                        (look.bodies.front().row->id == veteran_of(own)) == veteran &&
                        (veteran || look.bodies.back().row->id == veteran_of(own)) && !outfit.weapon.empty();
                first[look.bodies.empty() ? "" : look.bodies.front().row->id]++;
            }
            const Spread& drawn = settings.seniority;
            const double least = drawn.middle - drawn.margin + settings.per_rank * rank;
            const double share = std::clamp((least + 2 * drawn.margin - step("seasoned")) / (2 * drawn.margin), 0.0, 1.0);
            check(right && std::abs(experienced - share * soldiers) < soldiers * 0.03,
                  "outfit: a rifleman's body fits the experience he has");
            const double others = (soldiers - experienced) / static_cast<double>(looks_of_two.size());
            for (const std::string& id : looks_of_two)
                check(std::abs(first[id] - others) < soldiers * 0.03, ("outfit: as often as the others, " + id).c_str());
        }
    // The captain, and nobody else.
    for (const char* const model : {imc, militia})
    {
        const Appearance look = look_of(model, "", 3);
        check(outfit.role == "captain" && look.bodies.size() == 1 && look.bodies.front().row->id == "tf2_shield_captain",
              "outfit: the captain wears the body of the Shield Captain");
    }
    // He became one after he was drawn.
    look_of(imc, "");
    check(!book.outranks(who, 0) && !book.outranks(who, 1) && book.outranks(who, 3),
          "outfit: a soldier who becomes the captain is drawn again");
    look_of(imc, "sniper");
    check(!book.outranks(who, 3), "outfit: a role somebody asked for stays with another rank");
    // Any body can ask for experience, and without a second one the others keep theirs.
    OutfitSettings steps = settings;
    std::erase_if(steps.bodies, [](const BodyRow& row) { return row.id.starts_with("tf2_imc_"); });
    book.configure(steps);
    bool own_first = true;
    for (int i = 0; i < 500; i++)
        own_first = (look_of(imc, "rifleman", 1).bodies.empty() != (outfit.seniority >= step("seasoned"))) && own_first;
    check(own_first, "outfit: who lacks the experience for the only body keeps his own");
    book.configure(settings);
    // A look that is only 1 of several names nobody.
    for (const BodyRow& row : settings.bodies)
        if (row.id.starts_with("tf2_imc_") || row.id.starts_with("tf2_militia_"))
            for (const std::string& name : row.names)
                check(row.models.empty() && (!book.body_of(name, {}) || book.body_of(name, {})->id != row.id),
                      ("outfit: only a look, " + row.id).c_str());
    // Without the model the old look is still named.
    check(!look_of(imc, "comms").swap.empty(), "outfit: a level without the body has the old look of the class");
    // Rows that do not replace share the men with those who keep their own.
    OutfitSettings shares = settings;
    for (BodyRow& row : shares.bodies)
        row.replaces = false;
    book.configure(shares);
    int first = 0;
    constexpr int men = 3000;
    for (int i = 0; i < men; i++)
        first += !look_of(imc, "comms").bodies.empty();
    check(std::abs(first - men / 2) < men * 0.05, "outfit: a body with a share of 1 goes to every second man");
    book.configure(settings);

    // A man whose spawned body names his class.
    const auto spawned = [&](const char* model, const std::string& role, bool keeps) {
        Recruit one = recruit(++who);
        one.squad = kNoSquad;
        one.model = model;
        one.body = book.body_of(model, {});
        one.keeps_body = keeps;
        Appearance look;
        book.draw(one, everything, kernel.stream("outfit", who), outfit, look, role);
        check(look.swap.empty(), "outfit: a body that names a class is not swapped for a look");
        return look.bodies.empty() ? std::string() : look.bodies.front().row->id;
    };
    const char* const shotgun = "models/humans/grunts/imc_grunt_shotgun.rmdl";
    check(spawned(shotgun, "", false) == "tf1_gray_militia_rifleman" && outfit.role == "shotgunner",
          "outfit: the Shotgunner of Titanfall 2 gives way to the one of the list");
    check(spawned(shotgun, "", true).empty() && outfit.role == "shotgunner",
          "outfit: a Shotgunner whose body was chosen keeps it");
    check(spawned(imc, "rifleman", true).empty() && spawned(imc, "comms", true).empty(),
          "outfit: a common soldier whose kind was chosen keeps his body");
    check(spawned("models/humans/grunts/imc_grunt_lmg.rmdl", "", false).empty() && outfit.role == "lmg" &&
              spawned("models/humans/grunts/imc_grunt_smg.rmdl", "", false).empty() && outfit.role == "smg",
          "outfit: a class without another body keeps the one it has");
    check(spawned("models/humans/grunts/mlt_grunt_shotgun.rmdl", "", false) == "tf1_militia_shotgunner" &&
              outfit.role == "shotgunner",
          "outfit: the Militia Shotgunner of Titanfall 2 gives way to the one of the list");
    // Both sides share the 2 bodies: the IMC in gray, the Militia in its own colors, which are the original skin.
    const auto body_row = [&](const char* id) {
        return *std::find_if(settings.bodies.begin(), settings.bodies.end(),
                             [&](const BodyRow& row) { return row.id == id; });
    };
    for (const auto& [gray, own_colors] : {std::pair("tf1_gray_militia_rifleman", "tf1_militia_shotgunner"),
                                           std::pair("tf1_gray_militia_captain", "tf1_militia_medic")})
        check(body_row(gray).type == body_row(own_colors).type && !body_row(gray).skins.empty() &&
                  body_row(own_colors).skins.empty() && body_row(own_colors).models.empty(),
              "outfit: the same body in the colors of each side");

    // A second role starts from the look he had before the first.
    OwnLooks looks;
    const OwnLooks::Look own{imc, std::string("Blackout")};
    looks.gave(1, own, "mdl/test/imc_grunt_battle_rifle.rmdl");
    const OwnLooks::Look later = looks.of(1, {"mdl/test/imc_grunt_battle_rifle.rmdl", std::string()});
    check(later.model == imc && later.skin == "Blackout", "outfit: a later role knows the look he had of his own");
    check(looks.of(1, {"mdl/test/other.rmdl", {}}).model == "mdl/test/other.rmdl",
          "outfit: a model somebody else gave him since is his own");
    looks.copied(1, "mdl/test/imc_grunt_battle_rifle.rmdl", "mdl/test/copy.rmdl");
    check(looks.of(1, {"mdl/test/copy.rmdl", {}}).model == imc, "outfit: a copy with other skins hides the same look");
    looks.gave(1, own, imc);
    check(looks.of(1, {"mdl/test/copy.rmdl", {}}).model == "mdl/test/copy.rmdl",
          "outfit: whoever has his own look again hides nothing");

    bool none = true;
    for (int i = 0; i < 200; i++)
        none = none && look_of("mdl/test/somebody.rmdl", "rifleman").bodies.empty();
    check(none, "outfit: another model gets no such body");
    Recruit has = recruit(1);
    has.model = "mdl/test/imc_grunt_battle_rifle.rmdl";
    has.body = book.body_of(has.model, {});
    Appearance look;
    check(has.body && book.draw(has, everything, kernel.stream("outfit", 1), outfit, look, "sniper") &&
              look.bodies.empty(),
          "outfit: who has such a body keeps it, also with another role");

    const auto marksman = std::find_if(settings.bodies.begin(), settings.bodies.end(),
                                       [&](const BodyRow& row) { return row.abilities.contains(settings.cloak.ability); });
    look_of(imc, "sniper");
    const bool before = book.ability(who, settings.cloak.ability) != nullptr;
    if (marksman != settings.bodies.end())
        book.has_body(who, *marksman);
    check(!before && book.ability(who, settings.cloak.ability), "outfit: who gets the body of the Marksman can cloak");
}

void second_weapon_tests()
{
    const OutfitSettings settings = shipped();
    check(!settings.second_weapons.empty(), "outfit: the shipped settings give second weapons");
    Kernel kernel;
    OutfitBook book;
    book.configure(settings);
    const SecondWeaponRow& row = settings.second_weapons.front();
    const auto draw = [&](Handle who, const char* role, const OutfitBook::Loaded& loaded, double rank = 0) {
        Outfit outfit;
        Appearance look;
        book.draw(recruit(who, rank), loaded, kernel.stream("outfit", who), outfit, look, role);
        return outfit.second_weapon;
    };
    int given = 0;
    const int men = static_cast<int>(row.every) * 5;
    for (Handle who = 1; who <= static_cast<Handle>(men); ++who)
        given += !draw(who, "rifleman", everything).empty();
    check(given == 5, "outfit: each man of the number of the row gets a second weapon, over all squads");

    book.clear();
    const auto old_only = [](const std::string& weapon) { return weapon != "mp_weapon_npc_intellect_tf2_launcher"; };
    const std::string fallback = draw(1, "rifleman", old_only);
    check(!fallback.empty() && old_only(fallback), "outfit: without the ported launcher that of this game is carried");
    Outfit outfit;
    check(book.of(1, outfit) && outfit.second_weapon.empty(), "outfit: a second weapon is his only once he has it");
    book.has_second_weapon(1, fallback);
    check(book.of(1, outfit) && outfit.second_weapon == fallback &&
              std::find(outfit.purposes.begin(), outfit.purposes.end(), "anti_armor") != outfit.purposes.end(),
          "outfit: a second weapon adds what it is for");
    check(draw(1, "smg", everything).empty() && book.of(1, outfit) && outfit.second_weapon == fallback,
          "outfit: another role takes nothing off his back");

    book.clear();
    const auto none = [&](const std::string& weapon) {
        for (const auto& entry : row.weapons)
            if (std::find(entry.begin(), entry.end(), weapon) != entry.end())
                return false;
        return true;
    };
    check(draw(1, "rifleman", none).empty() && book.decided(1), "outfit: no launcher in the level, nobody carries one");
    check(draw(2, "anti_titan", everything).empty(), "outfit: who has a launcher by his role needs no second one");
}

const npci_tests::Suite suite("outfit", [] {
    second_weapon_tests();
    body_tests();
    joining_body_tests();
    settings_tests();
    skin_tests();
    draw_tests();
    loadout_tests();
    trait_tests();
    helmet_tests();
    aura_tests();
    shipped_role_tests();
    effect_tests();
    script_tests();
});
} // namespace
