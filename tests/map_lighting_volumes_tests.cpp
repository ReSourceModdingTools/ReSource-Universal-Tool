#include "formats/map_lighting_volumes.hpp"
#include "modules/ReBuild/map_water_candidate_validate.hpp"
#include <array>
#include <cstring>
#include <memory>
#include <stdexcept>
namespace rsr::map::bsp
{
namespace
{
void need(bool good, const std::string &why)
{
    if (!good)
        throw std::runtime_error(why);
}
}
void test_map_lighting_volumes()
{
    const auto box = [](ObjectId id, Vec3 lo, Vec3 hi) {
        // cross(p2 - p0, p1 - p0) points out of the brush.
        Brush brush;
        brush.id = id;
        const auto side = [&](Vec3 p, Vec3 u, Vec3 v) {
            Face face;
            face.points = {p, p + v, p + u};
            brush.faces.push_back(face);
        };
        const Vec3 x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1};
        side(hi, y, z), side(hi, z, x), side(hi, x, y);
        side(lo, z, y), side(lo, x, z), side(lo, y, x);
        return brush;
    };
    Document document;
    ObjectId id = 0;
    const auto add = [&](std::string_view kind, std::vector<std::pair<std::string, std::string>> keys) -> Entity & {
        auto &entity = document.entities.emplace_back();
        entity.id = ++id;
        entity.set_property("classname", std::string(kind));
        for (auto &[key, value] : keys)
            entity.set_property(key, value);
        return entity;
    };
    add("worldspawn", {});
    add("env_cubemap", {{"origin", "0 0 0"}, {"targetname", "near"}});
    add("env_cubemap", {{"origin", "1000 0 0"}, {"targetname", "far"}});
    add("env_cubemap", {{"origin", "0 1000 0"}, {"targetname", "side"}});
    add("envmap_volume", {{"target", "far"}}).brushes.push_back(box(100, {-100, -100, -100}, {100, 100, 100}));
    add("envmap_volume", {{"target", "side"}}).brushes.push_back(box(101, {-20, -20, -20}, {20, 20, 20}));
    add("envmap_volume", {{"target", "far"}, {"priority", "5"}})
        .brushes.push_back(box(102, {-5, -5, -5}, {5, 5, 5}));
    add("envmap_volume", {{"target", "shipped"}, {"cubeMapIndex", "3"}, {"priority", "9"}})
        .brushes.push_back(box(103, {490, 490, 490}, {510, 510, 510}));
    const auto lost = add("envmap_volume", {{"target", "absent"}}).id;
    const auto shapeless = add("envmap_volume", {{"target", "far"}}).id;
    add("stream_hint_point", {{"origin", "1 2 3"}, {"radius", "64"}});

    Container image;
    auto &rows = image.lumps[0x2a].bytes;
    for (const std::array<std::int32_t, 4> row : {std::array{0, 0, 0, 0}, {1000, 0, 0, 0}, {0, 1000, 0, 0}, {9000, 0, 0, 0}})
    {
        const auto at = rows.size();
        rows.resize(at + sizeof row);
        std::memcpy(rows.data() + at, row.data(), sizeof row);
    }
    LightingVolumeProblems problems;
    image.cubemap_volumes =
        std::make_shared<const std::vector<CubemapVolume>>(resolve_cubemap_volumes(document, rows, problems));
    need(image.cubemap_volumes->size() == 4 && problems.size() == 2 && problems[0].first == lost &&
             problems[1].first == shapeless,
         "envmap_volume entities were not resolved to their cubemaps");
    const auto row = [&](float x, float y, float z) { return int(mesh_cubemap_row(image, {x, y, z})); };
    need(row(50, 0, 0) == 1, "A volume does not choose its cubemap");
    need(row(10, 0, 0) == 2, "The smaller of 2 volumes with equal priority does not win");
    need(row(1, 0, 0) == 1, "The volume with the highest priority does not win");
    need(row(500, 500, 500) == 3, "A shipped volume lost the cubemap row it states");
    need(row(150, 0, 0) == 0, "Outside every volume the nearest cubemap is not used");
    const Container copy = image;
    need(mesh_cubemap_row(copy, {50, 0, 0}) == 1, "A copied image lost its cubemap volumes");
    rows.resize(16);
    need(row(50, 0, 0) == 0, "A volume names a cubemap row the map does not have");

    need(compile_only_volume(document.entities[4]) && !compile_only_volume(document.entities[1]),
         "The shape of an envmap_volume would build as world geometry");
    problems.clear();
    need(resolve_cubemap_volumes(document, {}, problems).empty() && problems.size() == 1,
         "A build without cubemaps does not say so once");

    const auto hints = collect_stream_hints(document);
    need(hints.size() == 1 && hints[0].origin == Vec3{1, 2, 3} && hints[0].keys.size() == 1 &&
             hints[0].keys[0] == std::pair<std::string, std::string>("radius", "64"),
         "stream_hint_point entities were not collected");

    std::string error;
    TriggerCompileInput riders;
    for (const auto *parent : {"car", "crate", ""})
    {
        auto &volume = riders.volumes.emplace_back();
        volume.entity = ++id;
        volume.properties.set_property("classname", "light_probe_volume");
        volume.properties.set_property("parentBrushModel", "*9");
        volume.properties.set_property("parentname", parent);
    }
    const std::array parents_of_map{BrushParent{"crate", "func_physbox", 1}, BrushParent{"car", "func_brush", 2}};
    problems.clear();
    bind_brush_parents(riders, parents_of_map, problems);
    need(riders.volumes[0].properties.property("parentBrushModel") == "*2" && problems.size() == 2 &&
             riders.volumes[1].properties.property("parentBrushModel").empty() &&
             riders.volumes[2].properties.property("parentBrushModel").empty(),
         "light_probe_volume entities were not tied to their brush model");
    need(append_probe_parents(riders.volumes, image, error) && image.lumps[0x04].bytes.empty(),
         "Probe parents were written without probes");
    image.lumps[0x0e].bytes.resize(3 * 64);
    const std::array<std::uint32_t, 7> world{0, 0, 0, 0, 9, 0, 4};
    auto &parents = image.lumps[0x04].bytes;
    parents.resize(sizeof world);
    std::memcpy(parents.data(), world.data(), sizeof world);
    need(append_probe_parents(riders.volumes, image, error), error);
    std::array<std::uint32_t, 21> written{};
    need(parents.size() == sizeof written, "Probe parent rows are not indexed by brush model");
    std::memcpy(written.data(), parents.data(), sizeof written);
    need(written == std::array<std::uint32_t, 21>{0, 0, 0, 0, 9, 0, 4, 0xffffffffu, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 9, 0, 4},
         "Probe parent rows differ from the stock layout");
    image.lumps[0x0e].bytes.resize(64);
    need(!append_probe_parents(riders.volumes, image, error), "A probe volume on an absent brush model was accepted");
}
}
