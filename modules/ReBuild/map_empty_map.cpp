// Authors the empty map (see map_empty_map.hpp).
#include "map_empty_map.hpp"
#include "formats/map_project_io.hpp"
#include "foundation/core.hpp"
#include "foundation/map_parallel.hpp"
#include "foundation/load_trace.hpp"
#include "foundation/map_data_profile.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include "modules/ReBuild/map_sky_presets.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <thread>

namespace rsr::map
{
namespace
{
constexpr const char *profile_relative = "rebuild/empty-map.json";
struct SkyRead
{
    std::atomic_bool done{};
    bool ok{};
    SkyPreset preset;
    std::string why;
};
struct Session
{
    const Editor *editor{};
    std::uint64_t generation{}, written_revision{};
    EmptyMapProfile profile;
    std::shared_ptr<SkyRead> sky; // shared with the worker, so a superseded read can finish unobserved
    std::string problem;
};
Session &session()
{
    static Session value;
    return value;
}
bool current(const Editor &editor)
{
    const auto &s = session();
    return s.editor == &editor && s.generation == editor.load_generation();
}
double number(const rapidjson::Value &object, const char *key)
{
    if (!object.HasMember(key) || !object[key].IsNumber())
        throw std::runtime_error(std::string("\"") + key + "\" is missing or not a number");
    return object[key].GetDouble();
}
std::string text(const rapidjson::Value &object, const char *key)
{
    if (!object.HasMember(key) || !object[key].IsString() || !object[key].GetStringLength())
        throw std::runtime_error(std::string("\"") + key + "\" is missing or empty");
    return object[key].GetString();
}
const rapidjson::Value &section(const rapidjson::Value &object, const char *key)
{
    if (!object.HasMember(key) || !object[key].IsObject())
        throw std::runtime_error(std::string("\"") + key + "\" is missing");
    return object[key];
}
}
bool load_empty_map_profile(EmptyMapProfile &profile, std::string &error)
{
    rapidjson::Document doc;
    if (!data_profile::load(profile_relative, "resource-empty-map-v1", doc))
    {
        error = std::string("profiles/") + profile_relative + " is missing or unreadable";
        return false;
    }
    try
    {
        EmptyMapProfile p;
        const auto &floor = section(doc, "floor"), &sky = section(doc, "sky");
        p.floor_size = number(floor, "size");
        p.floor_thickness = number(floor, "thickness");
        p.floor_material = text(floor, "material");
        const auto kind = text(section(doc, "spawn"), "class_kind");
        p.spawn_class = std::string(rb_class_of_kind_s3(kind));
        if (p.spawn_class.empty())
            throw std::runtime_error("the entity schema names no class for kind " + kind);
        p.sky_map = text(sky, "map");
        p.sky_camera_lift = number(sky, "camera_lift");
        p.sun_lift = number(sky, "sun_lift");
        profile = std::move(p);
        return true;
    }
    catch (const std::exception &e)
    {
        error = std::string("profiles/") + profile_relative + ": " + e.what();
        return false;
    }
}
bool author_empty_map(Editor &editor, std::string &error)
{
    EmptyMapProfile p;
    if (!load_empty_map_profile(p, error))
        return false;
    const double half = p.floor_size / 2;
    if (!editor.add_box({-half, -half, -p.floor_thickness}, {half, half, 0}, p.floor_material))
    {
        error = "The editor refused the floor of the empty map";
        return false;
    }
    const auto spawn = editor.add_point_entity(p.spawn_class, {});
    if (!spawn)
    {
        error = "The editor refused " + p.spawn_class;
        return false;
    }
    for (const auto &[key, value] : rb_class_placement_keys_s3(p.spawn_class))
        editor.set_entity_property(spawn, std::string(key), std::string(value));
    auto &s = session();
    s.editor = &editor;
    s.generation = editor.load_generation();
    s.written_revision = editor.revision();
    s.problem.clear();
    s.sky = std::make_shared<SkyRead>();
    rsr::map::Worker([read = s.sky, map = p.sky_map] {
        try
        {
            read->ok = installed_map_sky(map, read->preset, read->why);
        }
        catch (const std::exception &e)
        {
            read->ok = false;
            read->why = e.what();
        }
        read->done.store(true, std::memory_order_release);
        rsr::load_trace("empty map: sky read");
    }).detach();
    s.profile = std::move(p);
    return true;
}
bool empty_map_pending(const Editor &editor) { return current(editor) && session().sky; }
std::string empty_map_problem(const Editor &editor) { return current(editor) ? session().problem : std::string{}; }
bool empty_map_poll(Editor &editor)
{
    auto &s = session();
    if (!empty_map_pending(editor) || !s.sky->done.load(std::memory_order_acquire))
        return false;
    const auto read = std::exchange(s.sky, nullptr);
    std::string error = read->why, note;
    const bool untouched = !editor.dirty() && editor.revision() == s.written_revision;
    if (!read->ok || !apply_map_sky(editor, read->preset, error, {0, 0, s.profile.sky_camera_lift},
                                    {0, 0, s.profile.sun_lift}, note))
    {
        s.problem = "No skybox: the sky of " + s.profile.sky_map + " could not be read. " + error;
        return false;
    }
    if (untouched)
        editor.settle_authored_baseline(); // nothing of the user's to undo or save yet
    return true;
}
void test_empty_map(const std::filesystem::path &save_to)
{
    const auto require = [](bool pass, const std::string &why) {
        if (!pass)
            throw std::runtime_error("Empty map: " + why);
    };
    const auto wait = [&](Editor &editor) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(2);
        bool added = false;
        while (empty_map_pending(editor))
        {
            added |= empty_map_poll(editor);
            require(std::chrono::steady_clock::now() < deadline, "the skybox was never read");
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return added;
    };
    EmptyMapProfile p;
    std::string error;
    require(load_empty_map_profile(p, error), error);
    Editor editor;
    require(editor.start_map(StartMap::Empty, error), error);
    const auto check_base = [&](const Editor &e) {
        const auto &d = e.document();
        require(d.terrains.empty(), "it holds terrain");
        require(d.entities.front().brushes.size() == 1, "it does not hold exactly 1 brush");
        const auto &floor = d.entities.front().brushes.front();
        require(floor.faces.size() == 6 && std::all_of(floor.faces.begin(), floor.faces.end(),
                                                       [&](const auto &f) { return f.material == p.floor_material; }),
                "the floor is not a box of " + p.floor_material);
        std::size_t spawns = 0;
        for (const auto &entity : d.entities)
            spawns += entity.property("classname") == p.spawn_class;
        require(spawns == 1, "it does not hold exactly 1 " + p.spawn_class);
        require(!e.dirty() && !e.can_undo(), "a new one has something to save or undo");
    };
    check_base(editor);
    require(editor.document().entities.size() == 2, "something besides the floor and the spawn came before the skybox");
    if (wait(editor))
    {
        check_base(editor);
        std::size_t cameras = 0, suns = 0;
        for (std::size_t i = 1; i < editor.document().entities.size(); ++i)
        {
            const auto &entity = editor.document().entities[i];
            const auto cls = entity.property("classname");
            const bool camera = rb_class_is_s3("sky_camera", cls), sun = rb_class_is_s3("sun_light", cls);
            cameras += camera;
            suns += sun;
            require(entity.brushes.empty(), cls + " carries brushes");
            require(camera || sun || cls == p.spawn_class || rb_class_is_s3("static_prop", cls),
                    cls + " is neither the spawn nor part of the skybox");
        }
        require(cameras == 1 && suns <= 1, "the skybox does not have exactly 1 sky_camera");
    }
    else // a PC without the game still gets the floor and the spawn, and the reason
    {
        require(!empty_map_problem(editor).empty(), "a missing skybox is not explained");
        require(editor.document().entities.size() == 2, "a missing skybox left something behind");
    }
    if (!save_to.empty())
    {
        std::string project;
        require(serialize_project(editor.document(), project, error), error);
        std::ofstream file(save_to, std::ios::binary);
        require(bool(file << project), "cannot write " + path_text(save_to));
    }
    // An edit made before the skybox arrives stays an edit.
    Editor edited;
    require(edited.start_map(StartMap::Empty, error), error);
    edited.add_box({0, 0, 0}, {64, 64, 64}, p.floor_material);
    wait(edited);
    require(edited.dirty() && edited.can_undo(), "the arriving skybox hid an unsaved edit");
    // Another map opened before the skybox arrives does not get it.
    Editor replaced;
    require(replaced.start_map(StartMap::Empty, error), error);
    require(replaced.reset(), "reset failed");
    require(!empty_map_pending(replaced) && !empty_map_poll(replaced) && replaced.document().entities.size() == 1,
            "the skybox reached another map");
}
}
