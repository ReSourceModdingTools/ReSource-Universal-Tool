#include "modules/ReBuild/map_move_targets.hpp"
#include <algorithm>
#include <limits>
#include <stdexcept>
namespace rsr::map
{
namespace
{
void move_need(bool ok, const char *why)
{
    if (!ok)
        throw std::runtime_error(why);
}
bool contains_id(const std::vector<ObjectId> &ids, ObjectId id)
{
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}
bool target_id(const std::vector<MoveSnapBounds> &rows, ObjectId id)
{
    return std::any_of(rows.begin(), rows.end(), [&](const auto &r) { return r.id == id; });
}
}
void test_map_move_targets()
{
    Document doc;
    Entity world;
    world.id = 1;
    world.set_property("classname", "worldspawn");
    world.brushes = {make_box(2, {-32, -16, 0}, {32, 16, 16}), make_box(3, {64, 0, 0}, {96, 32, 32})};
    doc.entities.push_back(world);
    Entity brush_entity;
    brush_entity.id = 4;
    brush_entity.set_property("classname", "trigger_multiple");
    brush_entity.set_property("origin", "900 900 900");
    brush_entity.brushes = {make_box(5, {128, 0, 0}, {144, 16, 16}), make_box(6, {160, 0, 0}, {176, 16, 16})};
    doc.entities.push_back(brush_entity);
    Entity point;
    point.id = 7;
    point.set_property("classname", "prop_dynamic");
    point.set_property("origin", "20 30 40");
    point.set_property("model", "mdl/not-loaded.rmdl");
    doc.entities.push_back(point);
    auto terrain = make_flat_terrain_grid(1, 1, 16);
    terrain.id = 8;
    doc.terrains.push_back(terrain);
    doc.next_id = 9;
    std::string error;
    MoveSnapBounds bounds;
    std::vector<MoveSnapBounds> targets;
    std::vector<ObjectId> excluded;
    std::vector<ObjectId> selection{5};
    move_need(collect_move_targets(doc, selection, bounds, targets, excluded, error), error.c_str());
    move_need(bounds.id == 0 && bounds.minimum.x == 128 && bounds.maximum.x == 144 && bounds.maximum.z == 16,
              "Brush bounds used entity origin or plane-control extents");
    move_need(contains_id(excluded, 4) && contains_id(excluded, 5) && !contains_id(excluded, 6) &&
                  target_id(targets, 6) && !target_id(targets, 5) && !target_id(targets, 4),
              "Selected child snap/pick exclusion lost parent or excluded its siblings");
    selection = {4, 5};
    move_need(collect_move_targets(doc, selection, bounds, targets, excluded, error) && bounds.minimum.x == 128 &&
                  bounds.maximum.x == 176 && !target_id(targets, 6) && contains_id(excluded, 6),
              "Selected brush parent failed descendant exclusion or included arbitrary origin");
    selection = {1};
    move_need(collect_move_targets(doc, selection, bounds, targets, excluded, error) && bounds.minimum.x == -32 &&
                  bounds.maximum.x == 96 && contains_id(excluded, 1) && contains_id(excluded, 2) &&
                  contains_id(excluded, 3) && !target_id(targets, 2),
              "Selected worldspawn failed descendant geometry bounds/exclusion");
    selection = {7, 8};
    move_need(collect_move_targets(doc, selection, bounds, targets, excluded, error) && bounds.maximum.z == 40 &&
                  !target_id(targets, 7) && !target_id(targets, 8),
              "Mixed point/terrain selection bounds wrong");
    selection = {2};
    move_need(collect_move_targets(doc, selection, bounds, targets, excluded, error), error.c_str());
    auto p = std::find_if(targets.begin(), targets.end(), [](auto b) { return b.id == 7; });
    move_need(p != targets.end() && p->minimum.x == 20 && p->maximum.x == 20 && p->minimum.z == 40 &&
                  p->maximum.z == 40,
              "Point target invented a model proxy box");
    const auto original_bounds = bounds;
    const auto original_count = targets.size();
    const auto original_excluded = excluded;
    auto fails = [&](const Document &d, std::vector<ObjectId> s, MoveTargetLimits limits = MoveTargetLimits{}) {
        move_need(!collect_move_targets(d, s, bounds, targets, excluded, error, limits) && !error.empty() &&
                      bounds.minimum.x == original_bounds.minimum.x && bounds.maximum.z == original_bounds.maximum.z &&
                      targets.size() == original_count && excluded == original_excluded,
                  "Failed target collection mutated outputs");
    };
    fails(doc, {});
    fails(doc, {2, 2});
    fails(doc, {99});
    auto bad = doc;
    bad.entities[2].id = 2;
    fails(bad, {2});
    bad = doc;
    bad.entities[0].brushes[0].faces.pop_back();
    fails(bad, {2});
    bad = doc;
    bad.entities[2].set_property("origin", "1 2 junk");
    fails(bad, {2});
    bad = doc;
    bad.terrains[0].vertices[0].position.z = std::numeric_limits<double>::quiet_NaN();
    fails(bad, {2});
    bad = doc;
    bad.terrains[0].triangles[0].indices[0] = 999;
    fails(bad, {2});
    auto limits = MoveTargetLimits{};
    limits.brush_work = 1;
    fails(doc, {2}, limits);
    limits = MoveTargetLimits{};
    limits.targets = 1;
    fails(doc, {2}, limits);
}
}
