// Original bounded document-to-movement target collection.
#include "modules/ReBuild/map_move_targets.hpp"
#include <algorithm>
#include <cmath>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <unordered_set>

namespace rsr::map
{
namespace
{
void need(bool pass, const char *why)
{
    if (!pass)
        throw std::runtime_error(why);
}
void finite_point(Vec3 p)
{
    for (double n : {p.x, p.y, p.z})
        need(std::isfinite(n), "Move target coordinate must be finite");
}
void add_point(MoveSnapBounds &bounds, bool &initialized, Vec3 p)
{
    finite_point(p);
    if (!initialized)
    {
        bounds.minimum = bounds.maximum = p;
        initialized = true;
    }
    else
    {
        bounds.minimum = {std::min(bounds.minimum.x, p.x), std::min(bounds.minimum.y, p.y),
                          std::min(bounds.minimum.z, p.z)};
        bounds.maximum = {std::max(bounds.maximum.x, p.x), std::max(bounds.maximum.y, p.y),
                          std::max(bounds.maximum.z, p.z)};
    }
}
Vec3 point_origin(const std::string &text)
{
    std::istringstream in(text);
    in.imbue(std::locale::classic());
    Vec3 p;
    std::string tail;
    need(bool(in >> p.x >> p.y >> p.z) && !(in >> tail), "Point-entity origin must contain exactly three coordinates");
    finite_point(p);
    return p;
}
}
bool collect_move_targets(const Document &document, std::span<const ObjectId> selection,
                          MoveSnapBounds &selected_bounds, std::vector<MoveSnapBounds> &targets,
                          std::vector<ObjectId> &excluded_ids, std::string &error, MoveTargetLimits limits)
{
    try
    {
        error.clear();
        need(limits.objects > 0 && limits.targets > 0 && limits.terrain_vertices > 0 && limits.brush_work > 0,
             "Move-target limits must admit at least one item");
        need(!selection.empty() && selection.size() <= limits.objects, "Movement needs a bounded nonempty selection");
        std::size_t objects = 0, vertices = 0, work = 0;
        std::unordered_set<ObjectId> identities, chosen;
        identities.reserve(
            std::min<std::size_t>(limits.objects, document.entities.size() + document.terrains.size() + 64));
        chosen.reserve(selection.size());
        for (auto id : selection)
            need(id > 0 && id <= max_object_id && chosen.insert(id).second,
                 "Invalid or duplicate movement selection identity");
        auto admit_id = [&](ObjectId id) {
            need(++objects <= limits.objects && id > 0 && id <= max_object_id && identities.insert(id).second,
                 "Excessive or ambiguous document object identities");
        };
        // Preflight every count before geometry work or output allocation. The ID set
        // includes worldspawn and brush parents, so stale selections never disappear.
        for (const auto &e : document.entities)
        {
            admit_id(e.id);
            need(e.brushes.size() <= limits.objects - objects, "Excessive brush collection for movement");
            for (const auto &b : e.brushes)
            {
                admit_id(b.id);
                const auto n = b.faces.size();
                need(n >= 4, "Movement requires a closed brush");
                const auto cost = n > 0 && n <= static_cast<std::size_t>(std::sqrt(std::sqrt(double(SIZE_MAX))))
                                      ? n * n * n * n
                                      : SIZE_MAX;
                need(cost <= limits.brush_work - work, "Brush movement-target work budget exhausted");
                work += cost;
            }
        }
        for (const auto &t : document.terrains)
        {
            admit_id(t.id);
            need(t.vertices.size() >= 3 && t.vertices.size() <= limits.terrain_vertices - vertices,
                 "Terrain movement-target vertex budget exhausted");
            vertices += t.vertices.size();
            need(!t.triangles.empty(), "Terrain movement target has no triangles");
            for (const auto &tri : t.triangles)
                for (auto index : tri.indices)
                    need(index < t.vertices.size(), "Terrain movement target has an invalid vertex index");
        }
        for (auto id : chosen)
            need(identities.contains(id), "Movement selection is stale or does not belong to this document");
        MoveSnapBounds aggregate{};
        bool aggregate_set = false;
        std::vector<MoveSnapBounds> next_targets;
        std::vector<ObjectId> next_excluded;
        next_targets.reserve(std::min(objects, limits.targets));
        next_excluded.reserve(std::min(objects, selection.size() * 2));
        auto publish_bound = [&](MoveSnapBounds b, bool selected) {
            if (selected)
            {
                add_point(aggregate, aggregate_set, b.minimum);
                add_point(aggregate, aggregate_set, b.maximum);
                next_excluded.push_back(b.id);
            }
            else
            {
                need(next_targets.size() < limits.targets, "Movement snap-target count exceeds the caller limit");
                next_targets.push_back(b);
            }
        };
        for (const auto &e : document.entities)
        {
            const bool parent_selected = chosen.contains(e.id);
            if (parent_selected)
                next_excluded.push_back(e.id);
            bool selected_child = false;
            for (const auto &b : e.brushes)
            {
                const bool selected = parent_selected || chosen.contains(b.id);
                selected_child |= selected;
                std::vector<FacePolygon> faces;
                std::string why;
                if (!polygons(b, faces, why))
                    throw std::runtime_error("Cannot bound brush #" + std::to_string(b.id) + ": " + why);
                MoveSnapBounds bound;
                bound.id = b.id;
                bool set = false;
                for (const auto &f : faces)
                    for (auto p : f.vertices)
                        add_point(bound, set, p);
                need(set, "Brush movement bounds are empty");
                publish_bound(bound, selected);
            }
            if (selected_child)
                next_excluded.push_back(e.id); // parent proxy only, no sibling exclusion
            if (e.brushes.empty() && e.property("classname") != "worldspawn")
            {
                // Follow the existing editor point-origin convention for an absent origin,
                // but refuse malformed authored text instead of silently turning it into0.
                const auto text = e.property("origin");
                const auto p = text.empty() ? Vec3{} : point_origin(text);
                publish_bound({e.id, p, p}, parent_selected);
            }
        }
        for (const auto &terrain : document.terrains)
        {
            MoveSnapBounds bound;
            bound.id = terrain.id;
            bool set = false;
            for (const auto &v : terrain.vertices)
                add_point(bound, set, {v.position.x, v.position.y, v.position.z});
            publish_bound(bound, chosen.contains(terrain.id));
        }
        need(aggregate_set, "Selected object has no movable geometry or point origin");
        std::sort(next_excluded.begin(), next_excluded.end());
        next_excluded.erase(std::unique(next_excluded.begin(), next_excluded.end()), next_excluded.end());
        selected_bounds = aggregate;
        targets.swap(next_targets);
        excluded_ids.swap(next_excluded);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
