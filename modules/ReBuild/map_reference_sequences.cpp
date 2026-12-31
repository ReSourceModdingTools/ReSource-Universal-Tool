// Scripted scene exhibits of the reference map (map_reference_sequences.hpp). The scenes themselves, their actors and
// what replaces a missing actor all live in the ReDirect documents; this file only places them.
#include "map_reference_sequences.hpp"

#include "formats/asset_locator.hpp"
#include "foundation/core.hpp"
#include "formats/map_annotations.hpp"
#include "formats/map_npc_authoring.hpp"
#include "formats/map_scripts.hpp"
#include "foundation/rb_profile.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>

namespace rsr::map
{
namespace
{
constexpr std::string_view folder = "rebuild/sequences/", document_ending = ".rutseq.json";
struct Actor
{
    std::string name;
    std::vector<std::string> models;   // its own model, then its stand-ins in order
    std::string classname, aisettings; // who it is, when its model is looked up at build time
    bool required{};
};
struct Scene
{
    std::string id, title, note, anchor;
    double width{}, depth{};
    Vec3 at{};
    MapScript script;
    std::vector<Actor> actors; // those with a model
    std::vector<Vec3> stands;  // where those start that nothing carries, from the scene's origin
};
struct SceneProfile
{
    std::string error, section, how;
    std::vector<Scene> scenes;
};
Scene read_scene(const rapidjson::Value &row)
{
    using rb_profile::member;
    using rb_profile::text;
    Scene s;
    s.id = text(row, "scene");
    s.width = rb_profile::real(row, "width", 0);
    s.depth = rb_profile::real(row, "depth", 0);
    const auto *at = member(&row, "at");
    if (s.id.empty() || !(s.width > 0) || !(s.depth > 0) || !at || !at->IsArray() || at->Size() != 3 ||
        !std::all_of(at->Begin(), at->End(), [](const rapidjson::Value &v) { return v.IsNumber(); }))
        throw std::runtime_error("reference-sequences.json: a scene has no name, size or position");
    s.at = {(*at)[0].GetDouble(), (*at)[1].GetDouble(), (*at)[2].GetDouble()};
    const auto *doc = rb_profile_json(std::string(folder) + s.id + std::string(document_ending));
    if (!doc)
        throw std::runtime_error("the scene document " + s.id + " is missing or cannot be read");
    s.title = text(*doc, "title");
    s.note = text(*doc, "notes");
    s.anchor = text(*doc, "anchor");
    if (const auto *actors = member(doc, "actors"); actors && actors->IsArray())
        for (const auto &a : actors->GetArray())
        {
            Actor actor;
            actor.name = text(a, "name");
            const auto *required = member(&a, "required");
            actor.required = required && required->IsBool() && required->GetBool();
            if (const auto model = text(a, "model"); !model.empty())
                actor.models.emplace_back(model);
            else if (const auto cls = text(a, "classname"); npc_actor_class(cls))
            {
                actor.classname = cls;
                actor.aisettings = text(a, "aisettings");
            }
            if (const auto *others = member(&a, "fallbacks"); others && others->IsArray())
                for (const auto &other : others->GetArray())
                    if (const auto model = text(other, "model"); !model.empty())
                        actor.models.emplace_back(model);
            if (actor.models.empty() && actor.classname.empty())
                continue;
            s.actors.push_back(std::move(actor));
            const auto *origin = member(&a, "origin");
            if (text(a, "parent").empty() && origin && origin->IsArray() && origin->Size() == 3 &&
                std::all_of(origin->Begin(), origin->End(), [](const rapidjson::Value &v) { return v.IsNumber(); }))
                s.stands.push_back({(*origin)[0].GetDouble(), (*origin)[1].GetDouble(), (*origin)[2].GetDouble()});
        }
    s.script.name = s.id + ".nut";
    s.script.realm = "SERVER";
    std::ifstream file(rb_profile_path(std::string(folder) + s.script.name), std::ios::binary);
    s.script.text.assign(std::istreambuf_iterator<char>(file), {});
    std::erase(s.script.text, '\r');
    const auto scene = map_scripts::scene_script(s.script);
    if (s.title.empty() || s.anchor.empty() || !scene)
        throw std::runtime_error("the scene " + s.id + " has no title, anchor or exported script");
    if (std::find(scene->anchors.begin(), scene->anchors.end(), s.anchor) == scene->anchors.end())
        throw std::runtime_error("the script of the scene " + s.id + " is not the export of its document");
    return s;
}
const SceneProfile &scene_profile()
{
    static const SceneProfile profile = [] {
        SceneProfile p;
        try
        {
            const auto *root = rb_profile_json("rebuild/reference-sequences.json");
            const auto *rows = rb_profile::member(root, "scenes");
            if (!root || rb_profile::text(*root, "schema") != "resource-reference-sequences-v1" || !rows || !rows->IsArray())
                throw std::runtime_error("foundation/profiles/rebuild/reference-sequences.json is missing or has another schema");
            p.section = rb_profile::text(*root, "section");
            p.how = rb_profile::text(*root, "how");
            for (const auto &row : rows->GetArray())
                p.scenes.push_back(read_scene(row));
        }
        catch (const std::exception &e)
        {
            p.error = e.what();
        }
        return p;
    }();
    return profile;
}
bool ready()
{
    std::string why;
    return installed_asset_index(&why) || !why.empty();
}
// What this install shows of the scene: the script makes the same choice again in the player's game.
std::string cast_note(const Scene &scene)
{
    if (!installed_asset_index())
        return {};
    std::string stand_ins, left_out;
    bool runs = true;
    std::vector<NpcSettingsInfo> settings; // read when a character's model is open
    for (const auto &actor : scene.actors)
    {
        if (!actor.classname.empty())
        {
            if (const auto data = npc_game_data(); data && settings.empty())
                settings = npc_settings_with_mods(data->game);
            const auto groups = npc_role_models(settings, actor.classname, actor.aisettings);
            if (std::any_of(groups.begin(), groups.end(), [](const auto &group) {
                    return std::any_of(group.begin(), group.end(), [](const std::string &m) { return npc_asset_loaded(m); });
                }))
                continue;
        }
        const auto model = std::find_if(actor.models.begin(), actor.models.end(),
                                        [](const std::string &m) { return npc_asset_loaded(m); });
        if (actor.classname.empty() && model == actor.models.begin())
            continue;
        auto &list = model == actor.models.end() ? left_out : stand_ins;
        list += (list.empty() ? "" : ", ") + actor.name;
        runs &= model != actor.models.end() || !actor.required;
    }
    std::string out;
    if (!stand_ins.empty())
        out += " Shown by a stand-in, because the game does not load their own model: " + stand_ins + ".";
    if (!left_out.empty())
        out += " Left out, because the game does not load their model: " + left_out + ".";
    if (!runs)
        out += " The scene needs them, so it does not run on this install.";
    return out;
}
// The exported function that plays the scene 1 time.
std::string scene_arrival(const Scene &scene)
{
    const auto init = map_scripts::scene_script(scene.script)->init;
    return init.substr(0, init.rfind('_')) + "_Arrive";
}
bool author_scene(Editor &editor, const Scene &scene, const std::string &how, Vec3 origin, std::string &error)
{
    Document next = editor.document();
    const Vec3 at = origin + Vec3{scene.width / 2, scene.depth / 2, 0} + scene.at;
    std::ostringstream position;
    position.imbue(std::locale::classic());
    position << at.x << ' ' << at.y << ' ' << at.z;
    Entity anchor;
    anchor.id = next.next_id++;
    anchor.properties = {{"classname", "info_target"}, {"origin", position.str()}, {"angles", "0 0 0"},
                         {"targetname", scene.anchor}, {"script_name", scene.anchor}};
    Annotation note;
    note.id = next_annotation_id(next.annotations);
    note.target = anchor.id;
    note.position = at;
    note.text = scene.title + ". " + scene.note + cast_note(scene) + " " + how;
    next.entities.push_back(std::move(anchor));
    next.annotations.push_back(std::move(note));
    const auto same = std::find_if(next.scripts.begin(), next.scripts.end(),
                                   [&](const MapScript &s) { return s.name == scene.script.name; });
    if (same == next.scripts.end())
        next.scripts.push_back(scene.script);
    else
        *same = scene.script;
    return editor.apply_document(std::move(next), error);
}
} // namespace

std::vector<ReferenceExhibit> reference_sequence_exhibits()
{
    std::vector<ReferenceExhibit> out;
    const auto &profile = scene_profile();
    for (const auto &scene : profile.scenes)
    {
        out.push_back({scene.title, profile.section, scene.note, scene.width, scene.depth, ready,
                       [&scene, &profile](Editor &editor, Vec3 origin, std::string &error) {
                           return author_scene(editor, scene, profile.how, origin, error);
                       }});
        // Actors that a mover brings in arrive at the scene's origin, which the document holds.
        for (const auto &stand : scene.stands)
            out.back().stands.push_back(Vec3{scene.width / 2, scene.depth / 2, 0} + scene.at + stand);
    }
    return out;
}
std::vector<std::string> reference_sequence_check(const Document &document)
{
    const auto &profile = scene_profile();
    if (!profile.error.empty())
        return {profile.error};
    std::vector<std::string> problems;
    std::error_code ec;
    for (const auto &file : std::filesystem::directory_iterator(rb_profile_path("rebuild/sequences"), ec))
    {
        const auto name = path_text(file.path().filename());
        if (name.ends_with(document_ending) &&
            std::none_of(profile.scenes.begin(), profile.scenes.end(),
                         [&](const Scene &s) { return s.id + std::string(document_ending) == name; }))
            problems.push_back("scene document " + name + " has no exhibit");
    }
    std::string generated;
    try
    {
        for (const auto &file : map_scripts::compile(document, "mp_scene_check", nullptr))
            if (file.path.ends_with("_resource.gnut"))
                generated = file.text;
    }
    catch (const std::exception &e)
    {
        problems.push_back(std::string("the map scripts cannot be made: ") + e.what());
    }
    for (const auto &scene : profile.scenes)
    {
        const auto label = scene.title + ": ";
        const auto anchor = std::find_if(document.entities.begin(), document.entities.end(), [&](const Entity &e) {
            return e.property("script_name") == scene.anchor;
        });
        if (anchor == document.entities.end())
            problems.push_back(label + "its origin " + scene.anchor + " is not in the map");
        else if (std::none_of(document.annotations.begin(), document.annotations.end(), [&](const Annotation &a) {
                     return a.target == anchor->id && !a.text.empty();
                 }))
            problems.push_back(label + "has no developer note");
        if (std::none_of(document.scripts.begin(), document.scripts.end(),
                         [&](const MapScript &s) { return s.name == scene.script.name && s.realm == scene.script.realm; }))
            problems.push_back(label + "its script is not attached to the map");
        else if (generated.find("    " + map_scripts::scene_script(scene.script)->init + "()\n") == std::string::npos)
            problems.push_back(label + "the map does not start it");
        else if (const auto repeat = map_scripts::scene_script(scene.script)->repeat;
                 repeat && anchor != document.entities.end() && repeat->trigger == "button" &&
                 generated.find("ResourceDeploy_Button( " + scene_arrival(scene) + ",") == std::string::npos)
            problems.push_back(label + "it has no button");
    }
    return problems;
}
} // namespace rsr::map
