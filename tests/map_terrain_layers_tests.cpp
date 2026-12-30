// Terrain blend layers: any number per surface, face paint on painted ground, and materials kept when painting starts.
#include "formats/map_document.hpp"
#include "formats/map_terrain.hpp"
#include "formats/map_terrain_material_paint.hpp"
#include "modules/ReBuild/map_terrain_blend.hpp"
#include "modules/ReBuild/map_terrain_hydraulic.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <string>
#include <vector>

namespace rsr::map
{
namespace
{
void need(bool passed, const std::string &text)
{
    if (!passed)
        throw std::runtime_error(text);
}
std::vector<std::string> names(std::size_t count)
{
    std::vector<std::string> out;
    for (std::size_t i = 0; i < count; ++i)
        out.push_back("terrain/layer_" + std::to_string(i));
    return out;
}
// What a triangle draws: the material all 3 corners hold, or empty when it blends.
std::string drawn(const TerrainMesh &mesh, std::size_t triangle)
{
    const auto layers = terrain_triangle_layers(mesh, mesh.triangles[triangle]);
    return layers.top == kNoTerrainLayer ? mesh.material_layers[layers.strongest] : std::string{};
}
}
void test_map_terrain_layers()
{
    std::string error;
    constexpr std::size_t count = 9;

    // Shares are kept per layer number, however high.
    std::vector<float> row(count);
    row[2] = .25f;
    row[8] = .75f;
    const auto shares = TerrainLayerWeights::of(row);
    need(shares[2] == .25f && shares[8] == .75f && shares[0] == 0, "Layer shares moved to another layer");
    std::vector<float> back(count);
    shares.spread(back);
    need(back == row, "Layer shares do not read back");
    need(TerrainLayerWeights::blended(TerrainLayerWeights::only(8), TerrainLayerWeights::only(1), .5)[8] == .5f,
         "The middle of 2 vertices does not hold half of each layer");

    // Every one of 9 layers can be painted on 1 surface.
    Editor editor;
    auto flat = make_flat_terrain_grid(8, 8, 64, "terrain/layer_0");
    need(editor.add_terrain(flat, error), error);
    const auto id = editor.document().terrains.back().id;
    const auto surface = [&]() -> const TerrainMesh & {
        return *std::ranges::find(editor.document().terrains, id, &TerrainMesh::id);
    };
    need(editor.set_terrain_material_layers(id, names(count), error), error);
    for (std::size_t layer = 0; layer < count; ++layer)
    {
        TerrainMaterialPainter painter;
        need(painter.reset(surface(), error), error);
        TerrainMaterialPaintOptions options;
        const auto at = surface().vertices[(layer * 9 + layer) % surface().vertices.size()].position;
        options.center = at;
        options.radius = 40;
        options.strength = 1000;
        options.seconds = 1;
        options.hardness = .9;
        options.layer = unsigned(layer);
        TerrainMaterialPaintEdit edit;
        need(painter.paint(surface(), options, edit, error), error);
        TerrainMesh next = surface();
        for (const auto &change : edit.vertices)
            next.vertices[change.index].material_weights = change.after;
        need(validate_terrain(next, error), error);
        std::vector<float> found;
        need(terrain_material_weights_at(next, 0, at, found) && found.size() == count && found[layer] > .99f,
             "Layer " + std::to_string(layer) + " was not painted");
    }

    // Removing layers keeps the others on their own material.
    {
        TerrainMesh painted = surface();
        for (auto &vertex : painted.vertices)
            vertex.material_weights = TerrainLayerWeights::only(7);
        need(editor.replace_terrain(painted, error), error);
        need(editor.set_terrain_material_layers(id, {"terrain/layer_7", "terrain/layer_3"}, error), error);
        need(drawn(surface(), 0) == "terrain/layer_7", "Removing layers changed the painted material");
    }

    // Painting faces of painted ground changes what those faces draw, and only those.
    {
        const auto vertices = surface().vertices.size();
        const std::vector<std::uint32_t> faces{0, 1, 2};
        need(editor.assign_mesh_triangle_materials(id, faces, "terrain/new", error), "Face paint did nothing: " + error);
        for (std::size_t t = 0; t < surface().triangles.size(); ++t)
            need(drawn(surface(), t) == (t < faces.size() ? "terrain/new" : "terrain/layer_7"),
                 "Face paint shows the wrong material on triangle " + std::to_string(t));
        need(surface().vertices.size() > vertices, "Face paint has no hard edge");
        need(!editor.assign_mesh_triangle_materials(id, faces, "terrain/new", error) && error.empty(),
             "Painting the same material again made an edit");
        need(editor.undo() && surface().vertices.size() == vertices && drawn(surface(), 0) == "terrain/layer_7",
             "Face paint did not undo");
        need(editor.redo(), "Face paint did not redo");
    }

    // The first blend layers of a surface with a material per triangle keep those materials.
    {
        auto mixed = make_flat_terrain_grid(4, 4, 64, "terrain/a");
        mixed.materials = {"terrain/a", "terrain/b", "terrain/unused"};
        for (std::size_t t = 0; t < mixed.triangles.size(); ++t)
            mixed.triangles[t].material = std::uint32_t(t % 3 == 0);
        const auto before = mixed;
        need(terrain_surface_layers(mixed) == std::vector<std::string>{"terrain/a", "terrain/b"},
             "The layers of a surface are not the materials it uses");
        make_terrain_layers(mixed);
        need(validate_terrain(mixed, error), error);
        for (std::size_t t = 0; t < mixed.triangles.size(); ++t)
            need(drawn(mixed, t) == before.materials[before.triangles[t].material],
                 "Starting to paint changed the material of triangle " + std::to_string(t));
    }

    // Water still runs over ground whose paint ends at a face edge.
    {
        TerrainMesh hill = make_flat_terrain_grid(16, 16, 64, "terrain/a");
        for (auto &vertex : hill.vertices)
            vertex.position.z = 200 * std::sin(vertex.position.x / 200) * std::cos(vertex.position.y / 170);
        hill.material_layers = {"terrain/a", "terrain/b"};
        Editor whole, split;
        need(whole.add_terrain(hill, error), error);
        const std::vector<std::uint32_t> faces{100, 101, 102, 103};
        need(fill_terrain_layer(hill, faces, 1), "Hill paint did nothing");
        need(split.add_terrain(hill, error), error);
        HydraulicErosionStats a, b;
        for (auto *each : {&whole, &split})
        {
            each->select(each->document().terrains.back().id);
            need(erode_selected_terrain_hydraulic(*each, {}, each == &whole ? a : b, error), error);
        }
        const auto &one = whole.document().terrains.back(), &two = split.document().terrains.back();
        need(a.changed_vertices && two.vertices.size() > one.vertices.size(), "Erosion changed nothing");
        for (std::size_t t = 0; t < one.triangles.size(); ++t)
            for (std::size_t c = 0; c < 3; ++c)
                need(one.vertices[one.triangles[t].indices[c]].position.z ==
                         two.vertices[two.triangles[t].indices[c]].position.z,
                     "Painted ground erodes differently or opened a crack");
    }
}
}
