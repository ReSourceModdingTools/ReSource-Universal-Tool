#include "formats/map_scene_models.hpp"
#include "formats/animation_preview.hpp"
#include "formats/asset_locator.hpp"
#include "formats/map_compile_panel.hpp"
#include "formats/map_npc_authoring.hpp"
#include "formats/map_scripts.hpp"
#include "formats/rpak.hpp"
#include "foundation/core.hpp"
#include "foundation/rb_profile.hpp"
#include "modules/ReBuild/map_reference_exhibits.hpp"
#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <unordered_map>
namespace rsr::map
{
namespace
{
// The lines modules/ReDirect/scripts/universal_redirect_managed.py writes for a character: the check that a model has
// one of its animations, the animation lookup, and the model, class and AI settings it is created with.
constexpr std::string_view can_play = "CanPlay( $\"", finds = "_Find( ", sets_model = "SetValueForModelKey( $\"",
                           creates = "Entities_CreateByClassname( \"", sets_ai = "SetAISettings( \"",
                           spawns = "DispatchSpawn(";
std::string quoted_at(const std::string &text, std::size_t at)
{
    const auto end = text.find('"', at);
    return end == text.npos ? std::string() : text.substr(at, end - at);
}
// Name of an animation without its folders and ending, in lower case.
std::string stem_of(std::string_view name)
{
    if (const auto cut = name.find_last_of("/\\"); cut != name.npos)
        name.remove_prefix(cut + 1);
    auto out = rsr::lower(std::string(name));
    if (const auto dot = out.rfind(".rseq"); dot != out.npos && dot + 5 == out.size())
        out.resize(dot);
    return out;
}
// Position after the `[` and position of the `]` of the first list from `at` that is on the same line.
std::optional<std::pair<std::size_t, std::size_t>> list_after(const std::string &text, std::size_t at)
{
    const auto line = std::min(text.find('\n', at), text.size());
    const auto open = text.find("[ ", at), close = text.find(" ]", at);
    if (open >= line || close >= line || close <= open)
        return {};
    return std::pair{open + 1, close};
}
std::vector<std::string> strings_in(const std::string &text, std::size_t from, std::size_t to)
{
    std::vector<std::string> out;
    for (auto at = text.find('"', from); at < to; at = text.find('"', at))
    {
        auto value = quoted_at(text, at + 1);
        at += value.size() + 2;
        out.push_back(std::move(value));
    }
    return out;
}
struct Character
{
    std::string classname, aisettings;
    std::set<std::string> animations; // stems
};
Character character_of(const std::string &text, const std::string &model)
{
    Character out;
    const auto name = model + "\"";
    for (auto at = text.find(std::string(can_play) + name); at != text.npos;
         at = text.find(std::string(can_play) + name, at + 1))
        if (const auto list = list_after(text, at))
            for (const auto &s : strings_in(text, list->first, list->second))
                out.animations.insert(stem_of(s));
    const auto set = text.find(std::string(sets_model) + name);
    if (set == text.npos)
        return out;
    if (const auto made = text.rfind(creates, set); made != text.npos)
        out.classname = quoted_at(text, made + creates.size());
    if (const auto ai = text.find(sets_ai, set); ai < text.find(spawns, set))
        out.aisettings = quoted_at(text, ai + sets_ai.size());
    return out;
}
// How many of the animations the labels cover.
std::size_t covered(const std::set<std::string> &animations, const std::vector<std::string> &labels)
{
    std::set<std::string> found;
    for (const auto &label : labels)
        if (auto stem = stem_of(label); animations.contains(stem))
            found.insert(std::move(stem));
    return found.size();
}
// Adds the labels a model has for the scene's animations wherever the script looks one of them up.
void add_labels(std::string &text, const std::set<std::string> &animations, const std::vector<std::string> &labels)
{
    std::map<std::string, std::vector<std::string>> by_stem;
    for (const auto &label : labels)
        if (auto stem = stem_of(label); animations.contains(stem))
        {
            std::string written;
            for (const char c : label)
                written += c == '\\' ? "\\\\" : std::string(1, c);
            by_stem[std::move(stem)].push_back(std::move(written));
        }
    for (const auto call : {can_play, finds})
        for (auto at = text.find(call); at != text.npos; at = text.find(call, at + 1))
        {
            const auto list = list_after(text, at);
            if (!list)
                continue;
            auto names = strings_in(text, list->first, list->second);
            const auto has = [&](const std::string &label) {
                return std::any_of(names.begin(), names.end(),
                                   [&](const std::string &n) { return rsr::lower(n) == rsr::lower(label); });
            };
            bool added = false;
            for (std::size_t i = 0, given = names.size(); i < given; ++i)
                if (const auto more = by_stem.find(stem_of(names[i])); more != by_stem.end())
                    for (const auto &label : more->second)
                        if (!has(label))
                        {
                            names.push_back(label);
                            added = true;
                        }
            if (!added)
                continue;
            std::string written;
            for (const auto &n : names)
                written += (written.empty() ? " \"" : ", \"") + n + "\"";
            text.replace(list->first, list->second - list->first, written);
        }
}
void replace_model(std::string &text, const std::string &from, const std::string &to)
{
    const auto what = "$\"" + from + "\"", with = "$\"" + to + "\"";
    for (std::size_t at = 0; (at = text.find(what, at)) != text.npos; at += with.size())
        text.replace(at, what.size(), with);
}
} // namespace

std::optional<Document> with_scene_models(const Document &document, const SceneModelSources &sources,
                                          std::vector<std::pair<ObjectId, std::string>> &warnings)
{
    auto out = map_scripts::with_current_exports(document, &warnings);
    std::map<std::pair<std::string, std::string>, std::size_t> turns; // per character: the next variant
    std::map<std::string, std::vector<std::string>> labels;
    std::set<std::string> problems;
    const auto labels_of = [&](const std::string &model) -> const std::vector<std::string> & {
        const auto [at, first] = labels.try_emplace(model);
        if (first)
        {
            std::string problem;
            at->second = sources.sequences(model, problem);
            if (!problem.empty() && problems.insert(problem).second)
                warnings.push_back({ObjectId{}, problem});
        }
        return at->second;
    };
    std::map<std::string, std::vector<std::string>> copies;
    const auto copies_of = [&](const std::string &model) -> const std::vector<std::string> & {
        const auto [at, first] = copies.try_emplace(model);
        if (first)
            at->second = sources.copies(model);
        return at->second;
    };
    for (std::size_t i = 0; i < document.scripts.size(); ++i)
    {
        auto script = out ? out->scripts[i] : document.scripts[i];
        const auto scene = map_scripts::scene_script(script);
        if (!scene)
            continue;
        const auto before = script.text;
        const bool renewed = before != document.scripts[i].text;
        std::vector<std::string> missing;
        for (const auto &model : scene->models)
        {
            const auto who = character_of(script.text, model);
            if (who.animations.empty() || !npc_actor_class(who.classname))
                continue;
            const auto source = sources.source(model);
            if (source && source->installed)
            {
                if (renewed) // the current export no longer names where this model's animations are
                    add_labels(script.text, who.animations, labels_of(model));
                continue;
            }
            const bool open = model.starts_with(map_scripts::scene_role_prefix);
            if (!source && !open)
                continue;
            const auto role = who.aisettings.empty() ? who.classname : who.aisettings;
            std::vector<std::string> variants;
            if (source)
            {
                auto groups = sources.models(who.classname, who.aisettings);
                if (!open) // what the name stands for comes before anybody else of the same role
                    groups.insert(groups.begin(), std::vector<std::string>{model});
                for (auto &group : groups)
                {
                    for (std::size_t m = 0, given = group.size(); m < given; ++m)
                        for (const auto &copy : copies_of(group[m]))
                            if (std::none_of(group.begin(), group.end(),
                                             [&](const std::string &g) { return rsr::lower(g) == rsr::lower(copy); }))
                                group.push_back(copy);
                    std::size_t best = 0;
                    bool best_loaded = false;
                    for (const auto &candidate : group)
                    {
                        const auto held = sources.source(candidate);
                        if (!held || !held->installed)
                            continue;
                        const auto fits = covered(who.animations, labels_of(candidate));
                        // A model the game loads on this map goes first, then the one with more of the animations.
                        const auto rank = std::pair{held->loaded, fits}, top = std::pair{best_loaded, best};
                        if (!fits || (best && rank < top))
                            continue;
                        if (!best || rank > top)
                            variants.clear();
                        best = fits;
                        best_loaded = held->loaded;
                        variants.push_back(candidate);
                    }
                    if (!variants.empty())
                        break;
                }
            }
            if (variants.empty())
            {
                if (auto name = open ? role : model + " (" + role + ")";
                    std::find(missing.begin(), missing.end(), name) == missing.end())
                    missing.push_back(std::move(name));
                continue;
            }
            const auto chosen = variants[turns[{who.classname, who.aisettings}]++ % variants.size()];
            replace_model(script.text, model, chosen);
            add_labels(script.text, who.animations, labels_of(chosen));
            if (!open)
                warnings.push_back({ObjectId{}, "The scene \"" + script.name + "\" uses " + chosen + ", because " + model +
                                                    " is not installed."});
        }
        std::string names;
        for (const auto &name : missing)
            names += (names.empty() ? "" : ", ") + name;
        if (!names.empty())
            warnings.push_back({ObjectId{}, "The scene \"" + script.name + "\" has no installed model with its animations for: " +
                                                names + ". A stand-in takes the place, or the character is left out."});
        if (script.text == before)
            continue;
        if (!out)
            out = document;
        out->scripts[i] = std::move(script);
    }
    return out;
}
SceneModelSources installed_scene_models(const std::atomic_bool *cancel, std::string map)
{
    SceneModelSources out;
    out.source = installed_model_sources(cancel, std::move(map));
    out.models = [settings = std::shared_ptr<const std::vector<NpcSettingsInfo>>()](std::string_view classname,
                                                                                std::string_view aisettings) mutable {
        if (!settings)
            settings = std::make_shared<const std::vector<NpcSettingsInfo>>(
                npc_settings_with_mods(map_live_game_folder(MapLiveTestSettings{})));
        return npc_role_models(*settings, classname, aisettings);
    };
    out.copies = [](const std::string &model) {
        const auto index = installed_asset_index();
        const auto file = "/" + model.substr(model.find_last_of("/\\") + 1);
        const std::string_view suffix[]{file};
        return index ? index->names_ending(suffix) : std::vector<std::string>();
    };
    struct Opened
    {
        Package package;
        std::unordered_map<std::uint64_t, const Asset *> assets;
    };
    using Packages = std::map<fs::path, std::unique_ptr<Opened>>; // read once, the variants of a role share them
    out.sequences = [cancel, packages = std::make_shared<Packages>()](const std::string &model, std::string &problem) {
        auto &opened = *packages;
        std::vector<std::string> labels;
        const auto index = installed_asset_index();
        if (!index)
            return labels;
        const auto types = rb_profile::strings(
            rb_profile::member(rb_profile_json("rebuild/map-script-names.json"), "sequence_types"));
        const auto open = [&](const fs::path &path) -> const Opened * {
            if (cancel && cancel->load(std::memory_order_relaxed))
                throw std::runtime_error("Map build cancelled before publication");
            const auto [at, first] = opened.try_emplace(path);
            if (first)
                try
                {
                    auto made = std::make_unique<Opened>();
                    made->package = open_rpak_metadata(path);
                    for (const auto &a : made->package.assets)
                        made->assets.emplace(a.guid, &a);
                    at->second = std::move(made);
                }
                catch (const std::exception &e)
                {
                    problem = "The animations in " + path_text(path) + " could not be read: " + e.what();
                }
            return at->second.get();
        };
        std::vector<std::pair<const Opened *, const Asset *>> queue;
        std::set<std::pair<const Opened *, std::uint64_t>> seen;
        const auto visit = [&](const Opened *in, std::uint64_t guid) {
            if (!in)
                return false;
            const auto at = in->assets.find(guid);
            if (at == in->assets.end())
                return false;
            if (seen.insert({in, guid}).second)
                queue.push_back({in, at->second});
            return true;
        };
        // Packages can hold the same model with animations under other names; which of them the game keeps is its choice.
        for (const auto &c : index->find_name(model).candidates)
            if (c.type == "mdl_")
                visit(open(c.source.package), c.guid);
        const auto listed = [&](std::string_view type) { return std::find(types.begin(), types.end(), type) != types.end(); };
        std::set<std::uint64_t> searched;
        while (!queue.empty())
        {
            std::vector<std::uint64_t> elsewhere; // asked for together: each question checks the packages for changes
            while (!queue.empty())
            {
                const auto [in, asset] = queue.back();
                queue.pop_back();
                if (asset->type == "aseq")
                    try
                    {
                        labels.push_back(sequence_label(in->package, *asset));
                    }
                    catch (const std::exception &e)
                    {
                        problem = "The animation " + (asset->name.empty() ? hex64(asset->guid) : asset->name) +
                                  " could not be read: " + e.what();
                    }
                for (const auto guid : asset->dependencies)
                    if (const auto at = in->assets.find(guid); at == in->assets.end())
                    {
                        if (searched.insert(guid).second)
                            elsewhere.push_back(guid);
                    }
                    else if (listed(at->second->type))
                        visit(in, guid);
            }
            for (const auto &found : index->find_guids(elsewhere))
                for (const auto &c : found.candidates)
                    if (listed(c.type) && visit(open(c.source.package), c.guid))
                        break;
        }
        return labels;
    };
    return out;
}
void test_scene_models()
{
    const auto check = [](bool ok, const char *what) {
        if (!ok)
            throw std::runtime_error(std::string("scene models: ") + what);
    };
    // 1 character of a scene as ReDirect writes it.
    const auto actor = [](const std::string &id, const std::string &model, const std::string &animation) {
        return "\tif ( file.pick_" + id + " < 0 && S_CanPlay( $\"" + model + "\", [ \"" + animation +
               "\" ] ) )\n\t\tfile.pick_" + id + " = 0\n\tfile.e_" + id +
               " = Entities_CreateByClassname( \"npc_soldier\" )\n\tfile.e_" + id + ".SetValueForModelKey( $\"" + model +
               "\" )\n\tfile.e_" + id + ".SetAISettings( \"npc_soldier\" )\n\tDispatchSpawn( file.e_" + id +
               " )\n\ts = S_Find( actor, [ \"" + animation + "\" ] )\n";
    };
    const auto scene = [](const std::vector<std::string> &models, const std::string &body) {
        std::string text = "global function RutSeq_s_Init\nvoid function RutSeq_s_Init()\n{\n";
        for (const auto &m : models)
            text += "\tPrecacheModel( $\"" + m + "\" )\n";
        Document d;
        d.scripts.push_back({"s.nut", "SERVER", text + body + "}\n", false});
        return d;
    };
    SceneModelSources sources;
    std::set<std::string> installed{"mdl/a/old.rmdl", "mdl/b/new.rmdl", "mdl/c/still.rmdl"};
    sources.source = [&](const std::string &m) { return NpcAssetSource{installed.contains(m), installed.contains(m), {}}; };
    sources.models = [](std::string_view, std::string_view) {
        return std::vector<std::vector<std::string>>{{"mdl/a/old.rmdl", "mdl/c/still.rmdl", "mdl/b/new.rmdl", "mdl/d/gone.rmdl"}};
    };
    sources.copies = [&](const std::string &m) {
        std::vector<std::string> out;
        for (const auto &i : installed)
            if (i.substr(i.rfind('/')) == m.substr(m.rfind('/')))
                out.push_back(i);
        return out;
    };
    sources.sequences = [](const std::string &m, std::string &) -> std::vector<std::string> {
        if (m == "mdl/a/old.rmdl")
            return {"animseq\\x\\Climb.rseq", "animseq\\x\\other.rseq"};
        return m == "mdl/b/new.rmdl" || m == "mdl/ports/gone_1/gone.rmdl" ? std::vector<std::string>{"Climb"} : std::vector<std::string>{"idle"};
    };
    std::vector<std::pair<ObjectId, std::string>> warnings;
    const auto has = [](const std::string &text, std::string_view what) { return text.find(what) != text.npos; };
    // Every variant with the animations gets its turn, and the ones without are left alone.
    const auto fresh = with_scene_models(
        scene({"role/s/a.rmdl", "role/s/b.rmdl"}, actor("a", "role/s/a.rmdl", "climb") + actor("b", "role/s/b.rmdl", "climb")),
        sources, warnings);
    check(fresh && warnings.empty(), "a character without a model gets none");
    const auto &text = fresh->scripts[0].text;
    check(has(text, "e_a.SetValueForModelKey( $\"mdl/a/old.rmdl\" )") && has(text, "e_b.SetValueForModelKey( $\"mdl/b/new.rmdl\" )") &&
              !has(text, "role/") && !has(text, "still"),
          "the installed variants do not take turns");
    check(has(text, "S_CanPlay( $\"mdl/a/old.rmdl\", [ \"climb\", \"animseq\\\\x\\\\Climb.rseq\" ]") &&
              has(text, "S_Find( actor, [ \"climb\", \"animseq\\\\x\\\\Climb.rseq\" ]") && !has(text, "other"),
          "the animations of the chosen model are not looked up by their own names");
    // An installed model stays as it is, whatever else is there.
    check(!with_scene_models(scene({"mdl/c/still.rmdl"}, actor("a", "mdl/c/still.rmdl", "climb")), sources, warnings) &&
              warnings.empty(),
          "a model that is installed was changed");
    // A saved name that is not installed is looked up, and said.
    const auto lost = with_scene_models(scene({"mdl/d/gone.rmdl"}, actor("a", "mdl/d/gone.rmdl", "climb")), sources, warnings);
    check(lost && has(lost->scripts[0].text, "mdl/a/old.rmdl") && warnings.size() == 1 && has(warnings[0].second, "gone"),
          "a model that is not installed is not looked up");
    warnings.clear();
    // The same model under another folder comes before others of the role, and is a variant of a character left open.
    installed.insert("mdl/ports/gone_1/gone.rmdl");
    const auto moved = with_scene_models(scene({"mdl/d/gone.rmdl"}, actor("a", "mdl/d/gone.rmdl", "climb")), sources, warnings);
    check(moved && has(moved->scripts[0].text, "$\"mdl/ports/gone_1/gone.rmdl\"") && !has(moved->scripts[0].text, "old.rmdl"),
          "a model that is installed under another folder is not found");
    std::vector<std::string> names;
    std::string body;
    for (const std::string id : {"a", "b", "c"})
    {
        names.push_back("role/s/" + id + ".rmdl");
        body += actor(id, names.back(), "climb");
    }
    const auto all = with_scene_models(scene(names, body), sources, warnings);
    check(all && has(all->scripts[0].text, "e_c.SetValueForModelKey( $\"mdl/ports/gone_1/gone.rmdl\" )"),
          "another copy of a model is no variant");
    warnings.clear();
    check(!with_scene_models(scene({"role/s/a.rmdl"}, actor("a", "role/s/a.rmdl", "dance")), sources, warnings) &&
              warnings.size() == 1 && has(warnings[0].second, "npc_soldier"),
          "a character nothing fits is not reported");
    // Models of a character: its own settings in the game and in every mod, then those named after its class.
    const std::vector<NpcSettingsInfo> settings{{"npc_soldier", "npc_soldier", "one", {}}, {"npc_soldier_smg", "npc_soldier", "two", {}},
                                                {"npc_soldier_smg", "npc_soldier", "three", {}}};
    check(npc_role_models(settings, "npc_soldier", "npc_soldier_smg") ==
              std::vector<std::vector<std::string>>{{"two", "three"}, {"one"}},
          "the models of a character are not grouped by its settings");
}
} // namespace rsr::map
