#include "modules/ReBuild/map_entity_previews.hpp"
#include "engine/vtf_decode.hpp"
#include "foundation/core.hpp"
#include "foundation/map_vpk_source.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include "modules/ReBuild/map_particle_viewport.hpp"
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <stdexcept>
#include <utility>
namespace rsr::map::entity_previews
{
void test_entity_previews()
{
    const auto need = [](bool ok, const char *what) {
        if (!ok)
            throw std::runtime_error(what);
    };
    const auto entity = [](ObjectId id, std::initializer_list<std::pair<const char *, const char *>> keys) {
        Entity e;
        e.id = id;
        for (const auto &[key, value] : keys)
            e.set_property(key, value);
        return e;
    };
    const auto lowest = [](const std::vector<Vec3> &path) {
        double z = path.front().z;
        for (const auto &p : path)
            z = std::min(z, p.z);
        return z;
    };
    const auto span = [](const std::vector<Vec3> &path) {
        double total = 0;
        for (std::size_t i = 1; i < path.size(); ++i)
            total += length(path[i] - path[i - 1]);
        return total;
    };
    auto rope = entity(1, {{"origin", "0 0 100"}, {"Slack", "50"}, {"Type", "0"}, {"Subdiv", "2"}});
    const Vec3 end{400, 0, 100};
    auto path = rope_path(rope, end);
    need(path.size() > 2 && std::abs(span(path) - 450) < .1 && lowest(path) < 60, "A rope does not hang by its slack");
    need(path.front().x == 0 && path.back().x == 400 && path.back().z == 100, "A rope left its ends");
    rope.set_property("Type", "2");
    need(rope_path(rope, end).size() == 2, "A stiff rope hangs");
    rope.set_property("Type", "0");
    rope.set_property("Zipline", "1");
    rope.set_property("ZiplineSagEnable", "1");
    rope.set_property("ZiplineSagHeight", "30");
    need(std::abs(lowest(rope_path(rope, end)) - 70) < .5, "A zipline rope does not use its sag height");
    rope.set_property("Dangling", "1");
    path = rope_path(rope, end);
    need(path.size() == 2 && path.back().x == 0 && path.back().z == -350, "A dangling rope is held at its end");

    need(sprite_material("Sprites\\LaserBeam.vmt") == "sprites/laserbeam" && sprite_material("materials/a/b.vmt") == "a/b" &&
             sprite_material("glow01.spr") == "sprites/glow01" && sprite_material("glow01.vmt") == "sprites/glow01" &&
             sprite_material("mdl/a.rmdl").empty() && sprite_material(".vmt").empty(),
         "A sprite name does not give the material the game loads");
    need(sprite_materials(entity(20, {{"classname", "env_sprite"}, {"model", "sprites/glow01.vmt"}})) ==
             std::vector<std::string>{"sprites/glow01"},
         "The material of a sprite entity is not collected");

    const auto white = placeholder_sprite_material("engine/Missing");
    need(white.files.size() == 2 && white.files[0].route == "materials/engine/missing.vmt" &&
             vmt_dependencies(read_file(white.files[0].file)) == std::vector<std::string>{white.files[1].route} &&
             VPKTexture::Decode(read_file(white.files[1].file)).frames == 1,
         "The placeholder of a missing sprite has no frame");

    if (rb_entity_schema_s3().empty()) // no game: no class is known, so nothing else is drawn
        return;
    environment_lights::Light light_row;
    auto lamp = entity(2, {{"classname", "light_dynamic"}, {"origin", "1 2 3"}, {"_light", "255 0 0"}, {"distance", "300"},
                           {"brightness", "1"}});
    need(light("light_dynamic") && !light("light_spot") && read_light(lamp, light_row) == LightState::lit &&
             light_row.intensity == 510 && light_row.color[0] == 1 && light_row.shape[2] == 300 && light_row.shape[0] == 0,
         "A dynamic light does not light by its keys");
    lamp.set_property("_cone", "30");
    lamp.set_property("_inner_cone", "10");
    lamp.set_property("angles", "90 0 0");
    need(read_light(lamp, light_row) == LightState::lit && light_row.axis_outer[2] < -.99f && light_row.shape[0] > 0,
         "A dynamic light with a cone is no spotlight");
    lamp.set_property("distance", "0");
    need(read_light(lamp, light_row) == LightState::dark, "A dynamic light without a range shines");
    lamp.set_property("distance", "far");
    need(read_light(lamp, light_row) == LightState::invalid, "A damaged dynamic light is not reported");

    const auto gale = entity(3, {{"classname", "env_wind"}, {"angles", "0 90 0"}, {"minwind", "20"}, {"maxwind", "50"},
                                 {"maxgust", "100"}, {"gustdirchange", "20"}});
    const auto arrows = wind_arrows(gale);
    need(arrows.size() == 9 && std::abs(arrows[0].to.y - 50) < 1e-6 && std::abs(arrows[0].to.x) < 1e-6 &&
             std::abs(length(arrows[3].to) - 100) < 1e-6,
         "Wind arrows do not follow the wind keys");

    const auto guide = beam_guide(entity(4, {{"classname", "point_spotlight"}, {"angles", "90 0 0"}}));
    need(guide.size() == 1 && std::abs(guide[0].to.z + 500) < 1e-6 && beam_guide(gale).empty(),
         "A spotlight does not show its default reach");

    // A beam whose material the game cannot find stops it with a division by 0.
    need(sprite_materials(entity(21, {{"classname", "point_spotlight"}})) ==
             std::vector<std::string>{"engine/point_spotlight_beam", "sprites/light_glow03"},
         "The fixed materials of a spotlight are not collected");
    need(sprite_materials(entity(22, {{"classname", "env_laser"}, {"texture", "sprites/a.vmt"}, {"EndSprite", "b/c.vmt"}})) ==
                 std::vector<std::string>{"sprites/a", "b/c"} &&
             sprite_materials(entity(23, {{"classname", "env_beam"}, {"texture", "sprites/a.vmt"}})) ==
                 std::vector<std::string>{"sprites/a"},
         "The materials a beam names are not collected");

    Document map;
    map.entities = {entity(10, {{"classname", "env_laser"}, {"texture", "sprites/laserbeam.vmt"}, {"width", "500"},
                                {"LaserTarget", "wall"}}),
                    entity(11, {{"classname", "info_target"}, {"targetname", "Wall"}, {"origin", "0 64 0"}}),
                    entity(12, {{"classname", "point_spotlight"}, {"angles", "0 90 0"}, {"SpotlightLength", "200"}}),
                    entity(13, {{"classname", "env_laser"}, {"LaserTarget", "missing"}})};
    const auto placed = collect_placed_effects(map);
    need(placed.items.size() == 2 && placed.ids.contains(11) && placed.targets.contains("wall") &&
             placed.items[0].points.size() == 2 && placed.items[0].points[1].id == 11 &&
             std::abs(placed.items[0].size - 102.3) < 1e-6,
         "A laser does not reach its target");
    need(placed.items[1].points.size() == 2 && std::abs(placed.items[1].points[1].origin.y - 200) < 1e-6 &&
             placed.items[1].size == 10 && !placed.items[1].asset.empty(),
         "A spotlight beam does not follow its keys");
}
}
