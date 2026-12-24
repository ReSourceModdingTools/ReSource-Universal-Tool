#include "formats/map_bsp.hpp"
#include "formats/map_guard_duty.hpp"
#include "formats/map_project_io.hpp"
#include "formats/map_requirements.hpp"
#include <algorithm>
#include <source_location>
#include <stdexcept>
namespace rsr::map::duty
{
namespace
{
void need(bool ok, const std::string &why)
{
    if (!ok)
        throw std::runtime_error("guard duty: " + why);
}
const Entity &by_id(const Document &d, ObjectId id)
{
    const auto at = std::find_if(d.entities.begin(), d.entities.end(), [&](const Entity &e) { return e.id == id; });
    need(at != d.entities.end(), "an entity is gone");
    return *at;
}
void drawing_test()
{
    Editor editor;
    std::string error;
    const auto edit = [&](auto &&change, std::source_location where = std::source_location::current()) {
        auto d = editor.document();
        const auto made = change(d);
        need(made, "the edit at line " + std::to_string(where.line()) + " failed " + error);
        need(editor.apply_document(std::move(d), error), "the edit at line " + std::to_string(where.line()) + " was refused " + error);
        return made;
    };
    const auto post = edit([&](Document &d) { return add_post(d, {10, 20, 30}, 135, error); });
    const auto guard = edit([&](Document &d) {
        ObjectId first{};
        for (const auto squad : {"", "red", "red"})
        {
            Entity e;
            e.id = d.next_id++;
            e.set_property("classname", "npc_soldier");
            e.set_property("origin", "0 0 0");
            if (*squad)
                e.set_property("squadname", squad);
            d.entities.push_back(e);
            first = first ? first : e.id;
        }
        return first;
    });
    std::vector<ObjectId> ring;
    for (const Vec3 at : {Vec3{0, 0, 0}, {100, 0, 0}, {100, 100, 0}, {0, 100, 0}})
        ring.push_back(edit([&](Document &d) { return add_point(d, at, ring.empty() ? 0 : ring.back(), error); }));
    auto layout = read(editor.document());
    need(layout.posts.size() == 1 && layout.posts[0].id == post && layout.posts[0].yaw == 135 &&
             layout.posts[0].at.z == 30 && layout.posts[0].owner.empty(),
         "the post is not read back");
    need(layout.paths.size() == 1 && layout.paths[0].ids == ring && !layout.paths[0].loop, "the open path is not read back");

    edit([&](Document &d) { return link(d, ring.back(), ring.front()); });
    need(read(editor.document()).paths[0].loop == std::size_t(0), "the path does not close");
    const auto middle = edit([&](Document &d) { return add_point(d, {50, 0, 0}, ring[0], error); });
    layout = read(editor.document());
    need(layout.paths.size() == 1 && layout.paths[0].ids == std::vector<ObjectId>{ring[0], middle, ring[1], ring[2], ring[3]} &&
             layout.paths[0].loop == std::size_t(0),
         "an inserted point breaks the ring");

    // For whom: a squad by its name, a soldier by a name he gets when he has none.
    std::string name;
    edit([&](Document &d) {
        name = soldier_name(d, guard);
        return !name.empty() && set_owner(d, post, name) && set_owner(d, ring[2], "red");
    });
    layout = read(editor.document());
    need(layout.posts[0].owner == name && layout.paths[0].owner == "red" &&
             by_id(editor.document(), guard).property("targetname") == name,
         "the owner is not kept");
    const auto men = owners(editor.document());
    need(men.size() == 2 && men[0].name == name && !men[0].squad && men[1].name == "red" && men[1].squad &&
             men[1].men.size() == 2,
         "the soldiers and squads are not listed");
    need(needs_plugin(editor.document()).size() == 2, "the need for the plugin is not found");

    // Deleting the first point, which holds the owner, keeps the ring and the owner, in 1 undo step.
    editor.select(ring[0]);
    need(editor.erase_selection(), "a point cannot be deleted");
    layout = read(editor.document());
    need(layout.paths.size() == 1 && layout.paths[0].ids.size() == 4 && layout.paths[0].loop == std::size_t(0) &&
             layout.paths[0].owner == "red",
         "deleting a point breaks the ring");
    need(editor.undo() && read(editor.document()).paths[0].ids.size() == 5, "undo does not bring the point back");
    edit([&](Document &d) { return reverse(d, ring[1]); });
    layout = read(editor.document());
    need(layout.paths[0].ids.size() == 5 && layout.paths[0].loop == std::size_t(0) && layout.paths[0].owner == "red" &&
             by_id(editor.document(), ring[1]).property("target") == by_id(editor.document(), middle).property("targetname"),
         "a ring does not turn round");
    edit([&](Document &d) { return link(d, layout.paths[0].ids.back(), 0); });
    need(!read(editor.document()).paths[0].loop, "the path does not open");

    // Project file and back.
    std::string text;
    need(serialize_project(editor.document(), text, error), "it cannot be saved: " + error);
    Document loaded;
    need(parse_project(text, loaded, error), "it cannot be loaded: " + error);
    const auto again = read(loaded);
    layout = read(editor.document());
    need(again.posts.size() == 1 && again.posts[0].yaw == 135 && again.posts[0].owner == name && again.paths.size() == 1 &&
             again.paths[0].ids == layout.paths[0].ids && again.paths[0].owner == "red" && !again.paths[0].loop,
         "saving and loading changes it");

    // What the game reads: engine classes, with every key the plugin looks for.
    bsp::Container image;
    std::vector<bsp::EntitySidecar> companions;
    need(bsp::emit_entities(loaded, image, companions, error), "it does not compile: " + error);
    std::string out(image.lumps[0].bytes.begin(), image.lumps[0].bytes.end());
    for (const auto &part : companions)
        out.append(part.bytes.begin(), part.bytes.end());
    const auto written = [&](const char *key, const std::string &value) {
        std::size_t n = 0;
        const auto pair = "\"" + std::string(key) + "\" \"" + value + "\"";
        for (std::size_t at = 0; (at = out.find(pair, at)) != out.npos; at += pair.size())
            ++n;
        return n;
    };
    need(written("editorclass", "info_guard_post") == 1 && written("classname", "info_guard_post") == 0 &&
             written("classname", "info_target") == 1 && written("angles", "0 135 0") == 1 && written("rb_duty_for", name) == 1,
         "the post is not in the compiled entities");
    need(written("classname", "path_patrol_point") == 5 && written("rb_duty_for", "red") == 1, "the path is not in the compiled entities");
    for (const auto id : again.paths[0].ids)
    {
        const auto &e = by_id(loaded, id);
        need(written("targetname", e.property("targetname")) == 1 &&
                 (e.property("target").empty() || written("target", e.property("target")) == 1),
             "a link of the path is not in the compiled entities");
    }
}
// A way that runs into a ring, 2 ways into 1 point and a link to nothing.
void shapes_test()
{
    Document d;
    std::string error;
    std::vector<ObjectId> p;
    for (int i = 0; i < 4; ++i)
        p.push_back(add_point(d, {i * 50., 0, 0}, p.empty() ? 0 : p.back(), error));
    need(link(d, p[3], p[1]), "a way into a ring cannot be linked");
    auto layout = read(d);
    need(layout.paths.size() == 1 && layout.paths[0].ids == p && layout.paths[0].loop == std::size_t(1) && !reverse(d, p[0]),
         "a way into a ring is not read");
    const auto side = add_point(d, {0, 50, 0}, 0, error);
    need(link(d, side, p[2]) && read(d).paths.size() == 2, "2 ways into 1 point are not read");
    need(!link(d, p[0], p[0]), "a point can lead to itself");
    for (auto &e : d.entities)
        if (e.id == p[3])
            e.set_property("target", "nobody");
    need(!read(d).paths[0].loop, "a link to nothing closes a path");

    // The engine walks the path a soldier's own target names, so only the rest needs the plugin.
    Entity man;
    man.id = d.next_id++;
    man.set_property("classname", "npc_soldier");
    man.set_property("target", by_id(d, p[1]).property("targetname"));
    d.entities.push_back(man);
    need(needs_plugin(d) == std::vector<ObjectId>{side}, "a second way into the path is not left to the plugin");
    std::erase_if(d.entities, [&](const Entity &e) { return e.id == side; });
    const auto open = needs_plugin(d);
    const auto found = collect_map_requirements(d, {}, {});
    const auto has = [&](std::string_view id) {
        return std::any_of(found.needs.begin(), found.needs.end(), [&](const MapRequirement &n) { return n.id == id; });
    };
    need(open.empty() && !has("guard_duty") && has("linked_patrol"), "a path the engine walks asks for the plugin");
    need(add_post(d, {}, 0, error) != 0, error);
    const auto more = collect_map_requirements(d, {}, {});
    need(std::any_of(more.needs.begin(), more.needs.end(),
                     [](const MapRequirement &n) { return n.id == "guard_duty" && n.affects.find("1 guard post") != n.affects.npos; }),
         "a post does not ask for the plugin");
}
}
void test_map_guard_duty()
{
    drawing_test();
    shapes_test();
}
}
