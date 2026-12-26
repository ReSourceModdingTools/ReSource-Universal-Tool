// Editor move/placement collision: keeps moved and placed objects from passing into other objects. Editor behaviour
// only; compiled contents, solidity and saved data are untouched.
#include "modules/ReBuild/map_move_collide.hpp"
#include "foundation/job_log.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <exception>
#include <mutex>
#include <thread>
#include <limits>
#include <numeric>
#include <optional>
#include <iterator>
#include <unordered_map>
#include <unordered_set>

namespace rsr::map
{
namespace
{
double axis_value(Vec3 p, int axis)
{
    return axis == 0 ? p.x : axis == 1 ? p.y : p.z;
}
bool unit(Vec3 &v)
{
    const double n = length(v);
    if (!std::isfinite(n) || n < 1e-12)
        return false;
    v = v * (1 / n);
    return true;
}
// Unique up to sign when either_sign, else unique as a direction.
void add_direction(std::vector<Vec3> &list, Vec3 v, bool either_sign)
{
    if (!unit(v))
        return;
    for (auto w : list)
    {
        const double d = dot(v, w);
        if (d > 1 - 1e-9 || (either_sign && d < -1 + 1e-9))
            return;
    }
    list.push_back(v);
}
void project(const std::vector<Vec3> &points, Vec3 n, double shift, double &lo, double &hi)
{
    lo = hi = dot(points.front(), n) + shift;
    for (std::size_t i = 1; i < points.size(); ++i)
    {
        const double d = dot(points[i], n) + shift;
        lo = std::min(lo, d);
        hi = std::max(hi, d);
    }
}
// Strict overlap shrunk by slack: boxes that only touch (or flat boxes lying on a face) do not count.
bool boxes_touch(const MoveSnapBounds &a, const MoveSnapBounds &b, double slack)
{
    return a.minimum.x < b.maximum.x - slack && b.minimum.x < a.maximum.x - slack &&
           a.minimum.y < b.maximum.y - slack && b.minimum.y < a.maximum.y - slack &&
           a.minimum.z < b.maximum.z - slack && b.minimum.z < a.maximum.z - slack;
}
// Inclusive overlap, for tree queries that must keep flat parts lying inside a query box.
bool boxes_meet(const MoveSnapBounds &a, const MoveSnapBounds &b)
{
    return a.minimum.x <= b.maximum.x && b.minimum.x <= a.maximum.x && a.minimum.y <= b.maximum.y &&
           b.minimum.y <= a.maximum.y && a.minimum.z <= b.maximum.z && b.minimum.z <= a.maximum.z;
}
MoveSnapBounds shifted(const MoveSnapBounds &b, Vec3 d)
{
    return {b.id, b.minimum + d, b.maximum + d};
}
// By value: MSVC 19.52.37029 /O2 miscompiles merged(shifted(x, p), shifted(x, q)) with reference parameters (both
// temporaries read as one; swept boxes came out short and locked moves passed through walls). 19.44 is correct.
MoveSnapBounds merged(MoveSnapBounds a, MoveSnapBounds b)
{
    return {0,
            {std::min(a.minimum.x, b.minimum.x), std::min(a.minimum.y, b.minimum.y), std::min(a.minimum.z, b.minimum.z)},
            {std::max(a.maximum.x, b.maximum.x), std::max(a.maximum.y, b.maximum.y), std::max(a.maximum.z, b.maximum.z)}};
}
MoveSnapBounds bounds_of(const std::vector<Vec3> &points)
{
    MoveSnapBounds b{0, points.front(), points.front()};
    for (auto p : points)
        b = merged(b, {0, p, p});
    return b;
}
// Every separating-axis candidate for a pair of polytopes, calling f(unit axis) until it returns false.
template <class F> void each_axis(const MoveConvex &a, const MoveConvex &b, F &&f)
{
    for (auto n : a.normals)
        if (!f(n))
            return;
    for (auto n : b.normals)
        if (!f(n))
            return;
    for (auto ea : a.edges)
        for (auto eb : b.edges)
        {
            Vec3 n = cross(ea, eb);
            if (unit(n) && !f(n))
                return;
        }
}
bool finite3(Vec3 p)
{
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}
}

bool move_convex_from_brush(const Brush &brush, MoveConvex &out, std::string &error)
{
    std::vector<FacePolygon> faces;
    if (!polygons(brush, faces, error))
        return false;
    MoveConvex c;
    for (const auto &f : faces)
    {
        const auto &face = brush.faces[f.face_index];
        add_direction(c.normals, cross(face.points[2] - face.points[0], face.points[1] - face.points[0]), false);
        for (std::size_t i = 0; i < f.vertices.size(); ++i)
        {
            const Vec3 p = f.vertices[i], q = f.vertices[(i + 1) % f.vertices.size()];
            if (!finite3(p))
            {
                error = "Brush vertex is not finite";
                return false;
            }
            if (std::none_of(c.vertices.begin(), c.vertices.end(), [&](Vec3 v) { return length(v - p) < 1e-9; }))
                c.vertices.push_back(p);
            add_direction(c.edges, q - p, true);
        }
    }
    if (c.vertices.size() < 4 || c.normals.size() < 4)
    {
        error = "Brush has no closed volume";
        return false;
    }
    out = std::move(c);
    error.clear();
    return true;
}

MoveConvex move_convex_box(const std::array<Vec3, 8> &corners)
{
    MoveConvex c;
    c.vertices.assign(corners.begin(), corners.end());
    const Vec3 e[] = {corners[1] - corners[0], corners[2] - corners[0], corners[4] - corners[0]};
    // A flat or zero-extent box keeps the faces it still has.
    for (int k = 0; k < 3; ++k)
    {
        add_direction(c.normals, cross(e[(k + 1) % 3], e[(k + 2) % 3]), true);
        add_direction(c.edges, e[k], true);
    }
    return c;
}

MoveConvex move_convex_triangle(Vec3 a, Vec3 b, Vec3 c)
{
    MoveConvex t;
    t.vertices = {a, b, c};
    add_direction(t.normals, cross(b - a, c - a), true);
    add_direction(t.edges, b - a, true);
    add_direction(t.edges, c - b, true);
    add_direction(t.edges, a - c, true);
    return t;
}

bool move_convex_penetrates(const MoveConvex &a, Vec3 offset, const MoveConvex &b, double slack)
{
    if (a.vertices.empty() || b.vertices.empty())
        return false;
    bool deep = true;
    each_axis(a, b, [&](Vec3 n) {
        double alo, ahi, blo, bhi;
        project(a.vertices, n, dot(offset, n), alo, ahi);
        project(b.vertices, n, 0, blo, bhi);
        deep = std::min(ahi - blo, bhi - alo) > slack;
        return deep;
    });
    return deep;
}

void MoveBoundsTree::build(std::span<const MoveSnapBounds> boxes)
{
    nodes.clear();
    order.resize(boxes.size());
    std::iota(order.begin(), order.end(), 0u);
    if (boxes.empty())
        return;
    nodes.reserve(2 * boxes.size());
    struct Range
    {
        std::uint32_t node, first, count;
    };
    std::vector<Range> stack{{0, 0, std::uint32_t(boxes.size())}};
    nodes.push_back({});
    while (!stack.empty())
    {
        const auto r = stack.back();
        stack.pop_back();
        MoveSnapBounds box = boxes[order[r.first]];
        for (std::uint32_t i = r.first + 1; i < r.first + r.count; ++i)
            box = merged(box, boxes[order[i]]);
        nodes[r.node].box = box;
        if (r.count <= 4)
        {
            nodes[r.node].first = r.first;
            nodes[r.node].count = r.count;
            continue;
        }
        const Vec3 extent = box.maximum - box.minimum;
        const int axis = extent.x >= extent.y && extent.x >= extent.z ? 0 : extent.y >= extent.z ? 1 : 2;
        const auto begin = order.begin() + r.first, middle = begin + r.count / 2, end = begin + r.count;
        std::nth_element(begin, middle, end, [&](std::uint32_t a, std::uint32_t b) {
            return axis_value(boxes[a].minimum + boxes[a].maximum, axis) <
                   axis_value(boxes[b].minimum + boxes[b].maximum, axis);
        });
        const auto left = std::uint32_t(nodes.size());
        nodes.push_back({});
        nodes.push_back({});
        nodes[r.node].left = left;
        nodes[r.node].right = left + 1;
        stack.push_back({left, r.first, r.count / 2});
        stack.push_back({left + 1, r.first + r.count / 2, r.count - r.count / 2});
    }
}

void MoveBoundsTree::query(std::span<const MoveSnapBounds> boxes, const MoveSnapBounds &box,
                               std::vector<std::uint32_t> &out) const
{
    out.clear();
    if (nodes.empty())
        return;
    std::vector<std::uint32_t> stack{0};
    while (!stack.empty())
    {
        const auto &node = nodes[stack.back()];
        stack.pop_back();
        if (!boxes_meet(node.box, box))
            continue;
        if (node.count)
        {
            for (std::uint32_t i = node.first; i < node.first + node.count; ++i)
                if (boxes_meet(boxes[order[i]], box))
                    out.push_back(order[i]);
        }
        else
        {
            stack.push_back(node.left);
            stack.push_back(node.right);
        }
    }
}

void MoveBoundsTree::insert(std::span<const MoveSnapBounds> boxes, std::uint32_t index)
{
    const auto &box = boxes[index];
    if (nodes.empty())
    {
        order.assign(1, index);
        nodes.push_back({box, 0, 1, 0, 0});
        return;
    }
    const auto area = [](const MoveSnapBounds &b) {
        const Vec3 e = b.maximum - b.minimum;
        return e.x * e.y + e.y * e.z + e.z * e.x;
    };
    std::uint32_t n = 0;
    while (!nodes[n].count)
    {
        auto &node = nodes[n];
        node.box = merged(node.box, box);
        const auto &l = nodes[node.left].box, &r = nodes[node.right].box;
        n = area(merged(l, box)) - area(l) <= area(merged(r, box)) - area(r) ? node.left : node.right;
    }
    const Node kept = nodes[n];
    const auto left = std::uint32_t(nodes.size());
    nodes.push_back(kept);
    nodes.push_back({box, std::uint32_t(order.size()), 1, 0, 0});
    order.push_back(index);
    nodes[n] = {merged(kept.box, box), 0, 0, left, left + 1};
}

void MoveCollider::clear()
{
    if (!universe_valid_)
    {
        forget();
        return;
    }
    start_move();
}

// Per-move state over the kept universe: nothing moves, nothing is decided, only dead objects are left out.
void MoveCollider::start_move()
{
    moving_.clear();
    moving_parts_.clear();
    side_shapes_.clear();
    external_brushes_.clear();
    external_entities_.clear();
    external_terrains_.clear();
    if (dead_.size() == obstacles_.size())
        excluded_ = dead_;
    else
        excluded_.assign(obstacles_.size(), 0);
    for (const auto o : decided_) // passability is judged per move
        if (o < obstacle_parts_.size())
            obstacle_parts_[o].decided = obstacle_parts_[o].ignored = false;
    decided_.clear();
    aimed_.clear();
    start_passable_ = true;
    ++stamp_;
}

void MoveCollider::add(const Document &document, Object object, bool moving, const MoveSources &sources)
{
    Parts parts;
    if (object.kind == Kind::Brush)
    {
        const Brush &brush = object.external ? external_brushes_[object.b]
                                             : document.entities[object.a].brushes[object.b];
        if (object.external || !sources.brush_bounds || !sources.brush_bounds(object.id, object.bounds))
        {
            // No cached bounds (not shown in the viewport, or a payload): build the volume now.
            MoveConvex c;
            std::string error;
            parts.built = true;
            if (!move_convex_from_brush(brush, c, error))
                return;
            object.bounds = bounds_of(c.vertices);
            parts.bounds.push_back(object.bounds);
            parts.convex.push_back(std::move(c));
            parts.tree.build(parts.bounds);
        }
    }
    else if (object.kind == Kind::Terrain)
    {
        const auto &mesh = object.external ? external_terrains_[object.a] : document.terrains[object.a];
        bool set = false;
        for (const auto &v : mesh.vertices)
        {
            const Vec3 p{v.position.x, v.position.y, v.position.z};
            if (!finite3(p))
                return;
            object.bounds = set ? merged(object.bounds, {0, p, p}) : MoveSnapBounds{0, p, p};
            set = true;
        }
        if (!set)
            return;
    }
    else
        object.bounds = bounds_of(shape(object).vertices); // its part is built on first contact
    object.bounds.id = object.id;
    (moving ? moving_ : obstacles_).push_back(object);
    (moving ? moving_parts_ : obstacle_parts_).push_back(std::move(parts));
}

void MoveCollider::build_all(const Document &document, const MoveSources &sources)
{
    forget();
    // Brushless entity volumes are independent per entity: they are resolved on every core (entity_shape is
    // callable concurrently), then added in document order.
    std::vector<MoveConvex> volumes(sources.entity_shape ? document.entities.size() : 0);
    if (!volumes.empty())
    {
        const std::size_t count = volumes.size();
        const std::size_t workers = std::clamp<std::size_t>(std::thread::hardware_concurrency(), 1, count);
        std::atomic<std::size_t> next{0};
        constexpr std::size_t block = 1024;
        auto run = [&] {
            for (std::size_t begin; (begin = next.fetch_add(block)) < count;)
                for (std::size_t ei = begin, end = std::min(count, begin + block); ei < end; ++ei)
                {
                    const auto &e = document.entities[ei];
                    // The world entity is its brushes, never a volume of its own.
                    if (e.brushes.empty() && e.property("classname") != "worldspawn" &&
                        !sources.entity_shape(e, volumes[ei]))
                        volumes[ei] = {};
                }
        };
        std::vector<std::thread> pool;
        std::exception_ptr failure;
        std::mutex failure_mutex;
        for (std::size_t w = 1; w < workers; ++w)
            pool.emplace_back([&, place = rsr::job_log::here] {
                const rsr::job_log::Bind bound(place);
                try
                {
                    run();
                }
                catch (...)
                {
                    std::lock_guard lock(failure_mutex);
                    failure = std::current_exception();
                }
            });
        try
        {
            run();
        }
        catch (...)
        {
            std::lock_guard lock(failure_mutex);
            failure = std::current_exception();
        }
        for (auto &t : pool)
            t.join();
        if (failure)
            std::rethrow_exception(failure);
    }
    // Every object is an obstacle of the universe; a move marks its own (begin).
    owner_span_.reserve(document.entities.size() + document.terrains.size());
    const auto span = [&](ObjectId owner, std::size_t first) {
        if (obstacles_.size() > first)
            owner_span_.emplace(owner, std::pair{std::uint32_t(first), std::uint32_t(obstacles_.size() - first)});
    };
    for (std::size_t ei = 0; ei < document.entities.size(); ++ei)
    {
        const std::size_t first = obstacles_.size();
        const auto &e = document.entities[ei];
        for (std::size_t bi = 0; bi < e.brushes.size(); ++bi)
            add(document, {e.brushes[bi].id, e.id, {}, Kind::Brush, ei, bi}, false, sources);
        if (ei < volumes.size() && !volumes[ei].vertices.empty())
        {
            shapes_.push_back(std::move(volumes[ei]));
            add(document, {e.id, e.id, {}, Kind::Shape, shapes_.size() - 1}, false, sources);
        }
        span(e.id, first);
    }
    for (std::size_t ti = 0; ti < document.terrains.size(); ++ti)
        if (document.terrains[ti].kind != TerrainMeshKind::Decal && !document.terrains[ti].triangles.empty())
        {
            const std::size_t first = obstacles_.size();
            add(document, {document.terrains[ti].id, document.terrains[ti].id, {}, Kind::Terrain, ti}, false, sources);
            span(document.terrains[ti].id, first);
        }
    universe_terrains_ = document.terrains.size();
    obstacle_bounds_.clear();
    obstacle_bounds_.reserve(obstacles_.size());
    for (const auto &o : obstacles_)
        obstacle_bounds_.push_back(o.bounds);
    tree_.build(obstacle_bounds_);
    excluded_.assign(obstacles_.size(), 0);
    universe_valid_ = true;
    ++stamp_;
}

void MoveCollider::begin(const Document &document, std::span<const ObjectId> selection, const MoveSources *fresh)
{
    start_move();
    if (!universe_valid_ || selection.empty())
        return;
    // Same membership as a fresh build: an entity moves its brushes and volume, a brush id moves that brush. Found
    // by owner id, so a stale universe (indices shifted by inserts and removals) gives the same answer.
    std::vector<ObjectId> chosen(selection.begin(), selection.end());
    std::sort(chosen.begin(), chosen.end());
    chosen.erase(std::unique(chosen.begin(), chosen.end()), chosen.end());
    const auto has = [&](ObjectId id) { return std::binary_search(chosen.begin(), chosen.end(), id); };
    std::vector<ObjectId> found;
    std::vector<std::uint32_t> picks;
    if (editor_ && &editor_->document() == &document)
    {
        // By owner: the selected owners' spans, a selected brush from its entity's span.
        for (const auto id : chosen)
        {
            auto owner = owner_span_.find(id);
            bool whole = owner != owner_span_.end();
            if (!whole)
                if (const auto at = editor_->entity_holding(id); at < document.entities.size())
                    owner = owner_span_.find(document.entities[at].id);
            if (owner == owner_span_.end())
                continue;
            for (auto k = owner->second.first; k < owner->second.first + owner->second.second; ++k)
                if (whole || (obstacles_[k].kind == Kind::Brush && obstacles_[k].id == id))
                    picks.push_back(k);
        }
        std::sort(picks.begin(), picks.end());
        picks.erase(std::unique(picks.begin(), picks.end()), picks.end());
    }
    else
        for (std::size_t k = 0; k < obstacles_.size(); ++k)
            if (has(obstacles_[k].owner) || (obstacles_[k].kind == Kind::Brush && has(obstacles_[k].id)))
                picks.push_back(std::uint32_t(k));
    for (const auto k : picks)
    {
        const auto &o = obstacles_[k];
        if (excluded_[k])
            continue;
        excluded_[k] = 1;
        moving_.push_back(o);
        moving_parts_.emplace_back();
        found.push_back(has(o.owner) ? o.owner : o.id);
    }
    // A stale universe lacks objects inserted since it was built: selected ones are built now (the worker's
    // universe replaces this one when it is ready).
    if (fresh)
    {
        std::sort(found.begin(), found.end());
        std::vector<ObjectId> missing;
        std::set_difference(chosen.begin(), chosen.end(), found.begin(), found.end(), std::back_inserter(missing));
        const auto lacks = [&](ObjectId id) { return std::binary_search(missing.begin(), missing.end(), id); };
        if (!missing.empty())
        {
            for (std::size_t ei = 0; ei < document.entities.size(); ++ei)
            {
                const auto &e = document.entities[ei];
                const bool whole = lacks(e.id);
                for (std::size_t bi = 0; bi < e.brushes.size(); ++bi)
                    if (whole || lacks(e.brushes[bi].id))
                        add(document, {e.brushes[bi].id, e.id, {}, Kind::Brush, ei, bi}, true, *fresh);
                if (whole && e.brushes.empty() && e.property("classname") != "worldspawn" && fresh->entity_shape)
                    if (MoveConvex c; fresh->entity_shape(e, c) && !c.vertices.empty())
                    {
                        side_shapes_.push_back(std::move(c));
                        add(document, {e.id, e.id, {}, Kind::Shape, side_shapes_.size() - 1, 0, false, true}, true,
                            *fresh);
                    }
            }
            for (std::size_t ti = 0; ti < document.terrains.size(); ++ti)
            {
                const auto &t = document.terrains[ti];
                if (lacks(t.id) && t.kind != TerrainMeshKind::Decal && !t.triangles.empty())
                    add(document, {t.id, t.id, {}, Kind::Terrain, ti}, true, *fresh);
            }
        }
    }
    if (moving_.empty())
        return;
    moving_box_ = moving_.front().bounds;
    for (const auto &m : moving_)
        moving_box_ = merged(moving_box_, m.bounds);
}

void MoveCollider::reset(const Document &document, std::span<const ObjectId> selection, const MoveSources &sources)
{
    build_all(document, sources);
    begin(document, selection);
}

bool MoveCollider::links(const Editor &editor, std::uint64_t sources_key, std::vector<ObjectId> *entities,
                         std::vector<ObjectId> *terrains) const
{
    if (!universe_valid_ || universe_stale_ || sources_key != universe_key_ ||
        editor.load_generation() != universe_load_)
        return false;
    // Journal walk from the current revision back to the universe's: every step names the entities and terrains it
    // inserted, removed or modified (the owners whose objects are rebuilt).
    const auto &log = editor.view_changes();
    std::size_t at = log.size();
    for (auto state = editor.revision(); state != universe_revision_;)
    {
        while (at && log[at - 1].to != state)
            --at;
        if (!at)
            return false;
        const auto &change = log[--at];
        if (entities)
            entities->insert(entities->end(), change.objects.begin(), change.objects.end());
        if (terrains)
            terrains->insert(terrains->end(), change.terrain_ids.begin(), change.terrain_ids.end());
        state = change.from;
    }
    return true;
}

bool MoveCollider::current(const Editor &editor, std::uint64_t sources_key) const
{
    return links(editor, sources_key, nullptr, nullptr);
}

bool MoveCollider::update(const Editor &editor, std::uint64_t sources_key,
                          const std::function<MoveSources()> &make_sources)
{
    std::vector<ObjectId> ids, terrain_ids;
    if (!links(editor, sources_key, &ids, &terrain_ids))
        return false;
    editor_ = &editor;
    universe_revision_ = editor.revision();
    if (ids.empty() && terrain_ids.empty())
        return true;
    const auto unique = [](std::vector<ObjectId> &v) {
        std::sort(v.begin(), v.end());
        v.erase(std::unique(v.begin(), v.end()), v.end());
    };
    unique(ids);
    unique(terrain_ids);
    const auto &document = editor.document();
    std::optional<MoveSources> sources;
    // Brush volumes come from the brush itself (exact, independent of a viewport build that may not have caught up
    // with this edit): no cached brush bounds.
    const MoveSources exact{};
    dead_.resize(obstacles_.size(), 0);
    excluded_.resize(obstacles_.size(), 0);
    bool refit_needed = false;
    // The owner's objects anew (appended in build order), then kept in its old slots when they have the same shape,
    // else the old ones die and the new ones join the tree.
    const auto settle = [&](ObjectId id, std::size_t base, std::size_t shapes_base) {
        const std::size_t made = obstacles_.size() - base;
        const auto old = owner_span_.find(id);
        bool same = old != owner_span_.end() && old->second.second == made;
        for (std::size_t i = 0; same && i < made; ++i)
            same = obstacles_[old->second.first + i].kind == obstacles_[base + i].kind;
        if (same)
        {
            for (std::size_t i = 0; i < made; ++i)
            {
                auto &slot = obstacles_[old->second.first + i];
                auto o = obstacles_[base + i];
                if (o.kind == Kind::Shape)
                {
                    shapes_[slot.a] = std::move(shapes_[o.a]); // reuse the shape slot
                    o.a = slot.a;
                }
                slot = o;
                obstacle_parts_[old->second.first + i] = std::move(obstacle_parts_[base + i]);
                obstacle_bounds_[old->second.first + i] = slot.bounds;
            }
            obstacles_.resize(base);
            obstacle_parts_.resize(base);
            shapes_.resize(shapes_base);
            refit_needed = refit_needed || made;
            return;
        }
        if (old != owner_span_.end())
        {
            for (auto k = old->second.first; k < old->second.first + old->second.second; ++k)
                dead_[k] = excluded_[k] = 1;
            owner_span_.erase(old);
        }
        obstacle_bounds_.resize(obstacles_.size());
        dead_.resize(obstacles_.size(), 0);
        excluded_.resize(obstacles_.size(), 0);
        for (auto k = base; k < obstacles_.size(); ++k)
        {
            obstacle_bounds_[k] = obstacles_[k].bounds;
            tree_.insert(obstacle_bounds_, std::uint32_t(k));
        }
        if (made)
            owner_span_.emplace(id, std::pair{std::uint32_t(base), std::uint32_t(made)});
    };
    for (const auto id : ids)
    {
        const std::size_t base = obstacles_.size(), shapes_base = shapes_.size();
        const auto ei = editor.entity_holding(id);
        if (ei < document.entities.size() && document.entities[ei].id == id)
        {
            const auto &e = document.entities[ei];
            for (std::size_t bi = 0; bi < e.brushes.size(); ++bi)
                add(document, {e.brushes[bi].id, e.id, {}, Kind::Brush, ei, bi}, false, exact);
            // The world entity is its brushes, never a volume of its own.
            if (e.brushes.empty() && e.property("classname") != "worldspawn")
            {
                if (!sources)
                    sources = make_sources();
                if (MoveConvex c; sources->entity_shape && sources->entity_shape(e, c) && !c.vertices.empty())
                {
                    shapes_.push_back(std::move(c));
                    add(document, {e.id, e.id, {}, Kind::Shape, shapes_.size() - 1}, false, exact);
                }
            }
        }
        settle(id, base, shapes_base);
    }
    if (!terrain_ids.empty())
        for (std::size_t ti = 0; ti < document.terrains.size(); ++ti)
        {
            const auto &t = document.terrains[ti];
            if (!std::binary_search(terrain_ids.begin(), terrain_ids.end(), t.id))
                continue;
            const std::size_t base = obstacles_.size();
            if (t.kind != TerrainMeshKind::Decal && !t.triangles.empty())
                add(document, {t.id, t.id, {}, Kind::Terrain, ti}, false, exact);
            settle(t.id, base, shapes_.size());
        }
    // Terrains no longer in the document lose their objects.
    for (const auto id : terrain_ids)
        if (const auto old = owner_span_.find(id); old != owner_span_.end() && old->second.second &&
                                                   obstacles_[old->second.first].kind == Kind::Terrain &&
                                                   terrain_of(document, obstacles_[old->second.first]) == SIZE_MAX)
            settle(id, obstacles_.size(), shapes_.size());
    universe_terrains_ = document.terrains.size();
    if (refit_needed)
        refit();
    ++stamp_;
    return true;
}

std::size_t MoveCollider::entity_of(const Document &document, const Object &o) const
{
    if (o.a < document.entities.size() && document.entities[o.a].id == o.owner)
        return o.a;
    if (editor_ && &editor_->document() == &document)
        if (const auto at = editor_->entity_holding(o.owner);
            at < document.entities.size() && document.entities[at].id == o.owner)
            return at;
    return SIZE_MAX;
}

std::size_t MoveCollider::terrain_of(const Document &document, const Object &o) const
{
    if (o.a < document.terrains.size() && document.terrains[o.a].id == o.id)
        return o.a;
    for (std::size_t ti = 0; ti < document.terrains.size(); ++ti)
        if (document.terrains[ti].id == o.id)
            return ti;
    return SIZE_MAX;
}

void MoveCollider::refit()
{
    // Children are always created after their parent, so a reverse pass sees both children before the parent.
    for (std::size_t n = tree_.nodes.size(); n-- > 0;)
    {
        auto &node = tree_.nodes[n];
        if (node.count)
        {
            node.box = obstacle_bounds_[tree_.order[node.first]];
            for (std::uint32_t i = node.first + 1; i < node.first + node.count; ++i)
                node.box = merged(node.box, obstacle_bounds_[tree_.order[i]]);
        }
        else
            node.box = merged(tree_.nodes[node.left].box, tree_.nodes[node.right].box);
    }
}

void MoveCollider::reset(const Editor &editor, std::span<const ObjectId> selection, std::uint64_t sources_key,
                         const std::function<MoveSources()> &sources)
{
    start_move();
    editor_ = &editor;
    if (kept(editor))
        catch_up(editor, sources_key, sources);
    else
    {
        // Nothing of this map yet (the first move before the worker's first universe): build here.
        build_all(editor.document(), sources());
        universe_load_ = editor.load_generation();
        universe_revision_ = editor.revision();
        universe_key_ = sources_key;
    }
    if (universe_stale_)
    {
        const auto made = sources();
        begin(editor.document(), selection, &made);
    }
    else
        begin(editor.document(), selection);
}

// Brings the kept universe of this map to the editor's revision: journaled edits rebuild their owners only (update);
// a revision the journal no longer reaches finds every object again by id (remap). A remapped universe is stale
// (current() is false, so the worker rebuilds it) until adopt() replaces it.
void MoveCollider::catch_up(const Editor &editor, std::uint64_t sources_key,
                            const std::function<MoveSources()> &sources)
{
    editor_ = &editor;
    if (update(editor, sources_key, sources))
        return;
    if (universe_stale_ && universe_revision_ == editor.revision())
        return; // already remapped for this revision
    remap(editor.document());
    universe_revision_ = editor.revision();
    universe_stale_ = true;
    ++stamp_;
}

void MoveCollider::remap(const Document &document)
{
    std::unordered_map<ObjectId, std::uint32_t> entity_at, terrain_at;
    entity_at.reserve(document.entities.size());
    for (std::size_t ei = 0; ei < document.entities.size(); ++ei)
        entity_at.emplace(document.entities[ei].id, std::uint32_t(ei));
    for (std::size_t ti = 0; ti < document.terrains.size(); ++ti)
        terrain_at.emplace(document.terrains[ti].id, std::uint32_t(ti));
    // Brush positions inside one entity, indexed only for entities whose brushes moved.
    std::unordered_map<std::size_t, std::unordered_map<ObjectId, std::uint32_t>> brush_at;
    dead_.resize(obstacles_.size(), 0);
    for (std::size_t k = 0; k < obstacles_.size(); ++k)
    {
        auto &o = obstacles_[k];
        if (dead_[k])
            continue;
        if (o.kind == Kind::Terrain)
        {
            const auto t = terrain_at.find(o.owner);
            if (t == terrain_at.end())
                dead_[k] = 1;
            else
                o.a = t->second;
            continue;
        }
        const auto e = entity_at.find(o.owner);
        if (e == entity_at.end())
        {
            dead_[k] = 1;
            continue;
        }
        o.a = e->second;
        if (o.kind != Kind::Brush)
            continue;
        const auto &brushes = document.entities[o.a].brushes;
        if (o.b < brushes.size() && brushes[o.b].id == o.id)
            continue;
        auto [index, made] = brush_at.try_emplace(o.a);
        if (made)
            for (std::size_t bi = 0; bi < brushes.size(); ++bi)
                index->second.emplace(brushes[bi].id, std::uint32_t(bi));
        if (const auto b = index->second.find(o.id); b != index->second.end())
            o.b = b->second;
        else
            dead_[k] = 1;
    }
    start_move();
}

std::shared_ptr<MoveCollider::Universe> MoveCollider::build_universe(const Document &document,
                                                                     const MoveSources &sources)
{
    MoveCollider c;
    c.build_all(document, sources);
    auto u = std::make_shared<Universe>();
    u->shapes = std::move(c.shapes_);
    u->objects = std::move(c.obstacles_);
    u->parts = std::move(c.obstacle_parts_);
    u->bounds = std::move(c.obstacle_bounds_);
    u->tree = std::move(c.tree_);
    u->owner_span = std::move(c.owner_span_);
    u->terrains = c.universe_terrains_;
    return u;
}

void MoveCollider::adopt(std::shared_ptr<Universe> u, std::uint64_t load_generation, std::uint64_t revision,
                         std::uint64_t sources_key)
{
    if (!u)
        return;
    if (universe_valid_ && !universe_stale_ && universe_load_ == load_generation && universe_key_ == sources_key &&
        universe_revision_ >= revision)
    {
        // Not needed: freed on a worker (hundreds of MiB in many small blocks would stall the editing thread).
        std::thread([u = std::move(u)]() mutable { u.reset(); }).detach();
        return;
    }
    forget();
    shapes_ = std::move(u->shapes);
    obstacles_ = std::move(u->objects);
    obstacle_parts_ = std::move(u->parts);
    obstacle_bounds_ = std::move(u->bounds);
    tree_ = std::move(u->tree);
    owner_span_ = std::move(u->owner_span);
    dead_.clear();
    decided_.clear();
    universe_terrains_ = u->terrains;
    excluded_.assign(obstacles_.size(), 0);
    universe_valid_ = true;
    universe_load_ = load_generation;
    universe_revision_ = revision;
    universe_key_ = sources_key;
}

// A big map's universe is hundreds of MiB in many small blocks: freeing it here would stall the editing thread.
void MoveCollider::release()
{
    struct Kept
    {
        std::vector<Brush> brushes;
        std::vector<Entity> entities;
        std::vector<TerrainMesh> terrains;
        std::vector<MoveConvex> shapes, side;
        std::vector<Object> moving, obstacles;
        std::vector<Parts> moving_parts, obstacle_parts;
        std::vector<MoveSnapBounds> bounds;
        Tree tree;
        std::unordered_map<ObjectId, std::pair<std::uint32_t, std::uint32_t>> owner_span;
        std::vector<std::uint8_t> excluded, dead;
    };
    auto old = std::make_unique<Kept>(Kept{std::move(external_brushes_), std::move(external_entities_),
                                           std::move(external_terrains_), std::move(shapes_),
                                           std::move(side_shapes_), std::move(moving_), std::move(obstacles_),
                                           std::move(moving_parts_), std::move(obstacle_parts_),
                                           std::move(obstacle_bounds_), std::move(tree_),
                                           std::move(owner_span_), std::move(excluded_), std::move(dead_)});
    external_brushes_.clear();
    external_entities_.clear();
    external_terrains_.clear();
    shapes_.clear();
    side_shapes_.clear();
    moving_.clear();
    obstacles_.clear();
    moving_parts_.clear();
    obstacle_parts_.clear();
    obstacle_bounds_.clear();
    tree_ = {};
    owner_span_.clear();
    decided_.clear();
    aimed_.clear();
    excluded_.clear();
    dead_.clear();
    if (!old->obstacles.empty() || !old->shapes.empty() || !old->moving.empty())
        std::thread([old = std::move(old)]() mutable { old.reset(); }).detach();
}

void MoveCollider::forget()
{
    release();
    start_passable_ = true;
    universe_terrains_ = 0;
    universe_valid_ = universe_stale_ = false;
    universe_load_ = universe_revision_ = universe_key_ = 0;
    ++stamp_;
}

bool MoveCollider::begin_external(const Editor &editor, std::uint64_t sources_key, std::vector<Brush> brushes,
                                  std::vector<Entity> entities, std::vector<TerrainMesh> terrains,
                                  const std::function<MoveSources()> &sources)
{
    if (!kept(editor))
    {
        start_move();
        return false;
    }
    catch_up(editor, sources_key, sources);
    start_move();
    start_passable_ = false;
    const auto &document = editor.document();
    const auto made = sources();
    external_entities_ = std::move(entities);
    external_terrains_ = std::move(terrains);
    external_brushes_ = std::move(brushes);
    const auto own = external_brushes_.size();
    for (const auto &e : external_entities_)
        external_brushes_.insert(external_brushes_.end(), e.brushes.begin(), e.brushes.end());
    for (std::size_t i = 0; i < external_brushes_.size(); ++i)
        add(document, {external_brushes_[i].id, {}, {}, Kind::Brush, 0, i, true}, true, made);
    for (const auto &e : external_entities_)
        if (e.brushes.empty() && made.entity_shape)
            if (MoveConvex c; made.entity_shape(e, c) && !c.vertices.empty())
            {
                side_shapes_.push_back(std::move(c));
                add(document, {e.id, e.id, {}, Kind::Shape, side_shapes_.size() - 1, 0, true, true}, true, made);
            }
    for (std::size_t ti = 0; ti < external_terrains_.size(); ++ti)
        if (external_terrains_[ti].kind != TerrainMeshKind::Decal && !external_terrains_[ti].triangles.empty())
            add(document, {external_terrains_[ti].id, external_terrains_[ti].id, {}, Kind::Terrain, ti, 0, true},
                true, made);
    external_brushes_.resize(own); // entity brushes were copied into parts; keep the payload as given
    if (moving_.empty())
        return false;
    moving_box_ = moving_.front().bounds;
    for (const auto &m : moving_)
        moving_box_ = merged(moving_box_, m.bounds);
    return true;
}

const MoveCollider::Parts &MoveCollider::parts(const Document &document, std::vector<Parts> &all,
                                               const std::vector<Object> &objects, std::size_t index)
{
    auto &p = all[index];
    if (p.built)
        return p;
    p.built = true;
    const auto &o = objects[index];
    if (o.kind == Kind::Brush)
    {
        if (const auto ei = entity_of(document, o);
            ei < document.entities.size() && o.b < document.entities[ei].brushes.size() &&
            document.entities[ei].brushes[o.b].id == o.id)
        {
            MoveConvex c;
            std::string error;
            if (move_convex_from_brush(document.entities[ei].brushes[o.b], c, error))
            {
                p.bounds.push_back(bounds_of(c.vertices));
                p.convex.push_back(std::move(c));
            }
        }
    }
    else if (o.kind == Kind::Terrain)
    {
        const auto ti = o.external ? o.a : terrain_of(document, o);
        const TerrainMesh *mesh = o.external        ? &external_terrains_[o.a]
                                  : ti != SIZE_MAX ? &document.terrains[ti]
                                                   : nullptr;
        if (mesh)
        {
            p.convex.reserve(mesh->triangles.size());
            p.bounds.reserve(mesh->triangles.size());
            for (const auto &tri : mesh->triangles)
            {
                Vec3 q[3];
                bool ok = true;
                for (int k = 0; k < 3; ++k)
                {
                    ok = ok && tri.indices[k] < mesh->vertices.size();
                    if (ok)
                    {
                        const auto &v = mesh->vertices[tri.indices[k]].position;
                        q[k] = {v.x, v.y, v.z};
                    }
                }
                if (!ok)
                    continue;
                auto c = move_convex_triangle(q[0], q[1], q[2]);
                if (c.normals.empty())
                    continue; // degenerate triangle: no surface to cross
                p.bounds.push_back(bounds_of(c.vertices));
                p.convex.push_back(std::move(c));
            }
        }
    }
    else if (o.a < (o.side ? side_shapes_ : shapes_).size())
    {
        p.bounds.push_back(bounds_of(shape(o).vertices));
        p.convex.push_back(shape(o));
    }
    p.tree.build(p.bounds);
    return p;
}

template <class F>
void MoveCollider::each_pair(const Document &document, std::size_t m, std::size_t o, Vec3 from, Vec3 to, F &&f)
{
    const auto &mp = parts(document, moving_parts_, moving_, m);
    const auto &op = parts(document, obstacle_parts_, obstacles_, o);
    if (mp.convex.empty() || op.convex.empty())
        return;
    const auto &ob = obstacles_[o].bounds;
    std::vector<std::uint32_t> near_moving, near_obstacle;
    mp.tree.query(mp.bounds, merged(shifted(ob, from * -1), shifted(ob, to * -1)), near_moving);
    for (auto mi : near_moving)
    {
        const auto swept = merged(shifted(mp.bounds[mi], from), shifted(mp.bounds[mi], to));
        op.tree.query(op.bounds, swept, near_obstacle);
        for (auto oi : near_obstacle)
            if (!f(std::size_t(mi), std::size_t(oi), mp.convex[mi], op.convex[oi]))
                return;
    }
}

bool MoveCollider::blocks(const Document &document, std::size_t o)
{
    auto &p = obstacle_parts_[o];
    if (!p.decided)
    {
        p.decided = true;
        decided_.push_back(std::uint32_t(o));
        // Always judged at offset 0: an object the selection already penetrated when the move began stays passable
        // for the whole move, so existing overlaps can be dragged apart.
        if (start_passable_)
            for (std::size_t m = 0; m < moving_.size() && !p.ignored; ++m)
                if (boxes_touch(moving_[m].bounds, obstacles_[o].bounds, move_contact_slack))
                    each_pair(document, m, o, {}, {}, [&](std::size_t, std::size_t, const MoveConvex &a,
                                                          const MoveConvex &b) {
                        p.ignored = move_convex_penetrates(a, {}, b);
                        return !p.ignored;
                    });
    }
    return !p.ignored;
}

void MoveCollider::overlapping(const Document &document, Vec3 offset, std::vector<Hit> &hits, bool first_only)
{
    hits.clear();
    std::vector<std::uint32_t> near;
    tree_.query(obstacle_bounds_, shifted(moving_box_, offset), near);
    std::sort(near.begin(), near.end()); // document order, independent of the tree's shape
    for (auto o : near)
        if (!excluded_[o])
            for (std::size_t m = 0; m < moving_.size(); ++m)
        {
            if (!boxes_touch(shifted(moving_[m].bounds, offset), obstacles_[o].bounds, move_contact_slack))
                continue;
            if (!blocks(document, o))
                break;
            each_pair(document, m, o, offset, offset,
                      [&](std::size_t mi, std::size_t oi, const MoveConvex &a, const MoveConvex &b) {
                          if (move_convex_penetrates(a, offset, b))
                              hits.push_back({m, mi, o, oi});
                          return !(first_only && !hits.empty());
                      });
            if (first_only && !hits.empty())
                return;
        }
}

bool MoveCollider::penetrates(const Document &document, Vec3 offset)
{
    if (!active() || !finite3(offset))
        return false;
    std::vector<Hit> hits;
    overlapping(document, offset, hits, true);
    return !hits.empty();
}

ObjectId MoveCollider::blocker(const Document &document, Vec3 offset)
{
    if (!active() || !finite3(offset))
        return 0;
    std::vector<Hit> hits;
    overlapping(document, offset, hits, true);
    return hits.empty() ? 0 : obstacles_[hits.front().obstacle].owner;
}

std::size_t MoveCollider::aim(const Document &document, Vec3 point)
{
    // Placement never starts inside anything (start_passable_ is false), so an aimed object's own judgement is
    // "blocks": clearing ignored restores it.
    for (const auto o : aimed_)
        if (o < obstacle_parts_.size())
            obstacle_parts_[o].ignored = false;
    aimed_.clear();
    if (start_passable_ || !active() || !finite3(point))
        return 0;
    const MoveConvex at{{point}, {}, {}};
    std::vector<std::uint32_t> near;
    tree_.query(obstacle_bounds_, MoveSnapBounds{0, point, point}, near);
    std::sort(near.begin(), near.end());
    for (const auto o : near)
    {
        // Terrain triangles are flat: they hold no point inside.
        if (excluded_[o] || obstacles_[o].kind == Kind::Terrain)
            continue;
        const auto &convex = parts(document, obstacle_parts_, obstacles_, o).convex;
        // Strictly inside (deeper than the contact slack on every face): the surface the point lies on stays solid.
        if (std::none_of(convex.begin(), convex.end(),
                         [&](const MoveConvex &c) { return move_convex_penetrates(at, {}, c); }))
            continue;
        auto &p = obstacle_parts_[o];
        if (!p.decided)
        {
            p.decided = true;
            decided_.push_back(o);
        }
        p.ignored = true;
        aimed_.push_back(o);
    }
    return aimed_.size();
}

double MoveCollider::first_contact(const Document &document, Vec3 from, Vec3 motion)
{
    const Vec3 to = from + motion;
    std::vector<std::uint32_t> near;
    tree_.query(obstacle_bounds_, merged(shifted(moving_box_, from), shifted(moving_box_, to)), near);
    std::sort(near.begin(), near.end()); // document order, independent of the tree's shape
    double first = 1;
    for (auto o : near)
        if (!excluded_[o])
            for (std::size_t m = 0; m < moving_.size(); ++m)
        {
            const auto swept = merged(shifted(moving_[m].bounds, from), shifted(moving_[m].bounds, to));
            if (!boxes_touch(swept, obstacles_[o].bounds, move_contact_slack))
                continue;
            if (!blocks(document, o))
                break;
            each_pair(document, m, o, from, to,
                      [&](std::size_t, std::size_t, const MoveConvex &a, const MoveConvex &b) {
                          // Interval of path time during which the pair penetrates beyond the slack on every axis.
                          double enter = 0, exit = 1;
                          bool hit = true;
                          each_axis(a, b, [&](Vec3 n) {
                              double alo, ahi, blo, bhi;
                              project(a.vertices, n, dot(from, n), alo, ahi);
                              project(b.vertices, n, 0, blo, bhi);
                              const double speed = dot(motion, n), low = blo + move_contact_slack - ahi,
                                           high = bhi - move_contact_slack - alo;
                              if (high <= low)
                                  hit = false;
                              else if (std::abs(speed) < 1e-12)
                                  hit = 0 > low && 0 < high;
                              else
                              {
                                  const double t0 = low / speed, t1 = high / speed;
                                  enter = std::max(enter, std::min(t0, t1));
                                  exit = std::min(exit, std::max(t0, t1));
                                  hit = enter < exit;
                              }
                              return hit;
                          });
                          if (hit)
                              first = std::min(first, std::max(0., enter));
                          return first > 0;
                      });
        }
    return first;
}

Vec3 MoveCollider::resolve(const Document &document, Vec3 candidate, std::span<const Vec3> allowed, Vec3 previous,
                           bool *blocked)
{
    if (blocked)
        *blocked = false;
    if (!active() || !finite3(candidate) || !finite3(previous))
        return candidate;
    std::vector<Hit> hits;
    overlapping(document, candidate, hits);
    const bool clear_end = hits.empty();
    if (clear_end && !allowed.empty())
        return candidate;
    if (blocked)
        *blocked = !clear_end;
    // Per penetrating part pair, the depth to push along each separating axis (either way). Moving a distance s
    // along a direction d clears the pair once some axis n has s*dot(n,d) >= plus or s*dot(n,d) <= -minus.
    struct Depth
    {
        Vec3 n;
        double plus, minus;
    };
    std::vector<std::vector<Depth>> pairs;
    pairs.reserve(hits.size());
    std::vector<Vec3> directions;
    auto in_span = [&](Vec3 n) {
        Vec3 p{};
        for (auto u : allowed)
            p = p + u * dot(n, u);
        return p;
    };
    for (const auto &h : hits)
    {
        const auto &a = parts(document, moving_parts_, moving_, h.moving).convex[h.part];
        const auto &b = parts(document, obstacle_parts_, obstacles_, h.obstacle).convex[h.other];
        auto &depths = pairs.emplace_back();
        double best = std::numeric_limits<double>::infinity();
        Vec3 best_direction{};
        each_axis(a, b, [&](Vec3 n) {
            double alo, ahi, blo, bhi;
            project(a.vertices, n, dot(candidate, n), alo, ahi);
            project(b.vertices, n, 0, blo, bhi);
            depths.push_back({n, bhi - alo, ahi - blo});
            // This pair's own shortest push in the allowed span: projection of n, scaled to depth / |projection|.
            const Vec3 p = in_span(n);
            const double size = length(p);
            if (size > 1e-9)
                for (double depth : {bhi - alo, -(ahi - blo)})
                    if (std::abs(depth) / size < best)
                    {
                        best = std::abs(depth) / size;
                        best_direction = p * ((depth < 0 ? -1 : 1) / size);
                    }
            return true;
        });
        if (std::isfinite(best))
            add_direction(directions, best_direction, false);
    }
    for (auto u : allowed)
    {
        add_direction(directions, u, false);
        add_direction(directions, u * -1, false);
    }
    // Distance along each direction that clears every pair; shortest first, ties toward where the move came from.
    struct Push
    {
        double size;
        Vec3 at;
    };
    std::vector<Push> pushes;
    for (auto d : directions)
    {
        double total = 0;
        for (const auto &depths : pairs)
        {
            double exit = std::numeric_limits<double>::infinity();
            for (const auto &x : depths)
            {
                const double nd = dot(x.n, d);
                if (nd > 1e-9)
                    exit = std::min(exit, x.plus / nd);
                else if (nd < -1e-9)
                    exit = std::min(exit, x.minus / -nd);
            }
            total = std::max(total, exit);
            if (!std::isfinite(total))
                break;
        }
        if (std::isfinite(total) && finite3(candidate + d * total))
            pushes.push_back({total, candidate + d * total});
    }
    std::sort(pushes.begin(), pushes.end(), [&](const Push &x, const Push &y) {
        if (x.size != y.size)
            return x.size < y.size;
        return length(x.at - previous) < length(y.at - previous);
    });
    for (const auto &push : pushes)
    {
        overlapping(document, push.at, hits, true);
        if (hits.empty())
            return push.at;
    }
    // No push clears everything, or the motion is locked (no push directions) and so held to its straight path: stop
    // at the first contact on the way from the last valid offset. A clear end reached through a thin object (terrain,
    // a wall crossed between two frames) is not on a free path.
    const Vec3 motion = candidate - previous;
    if (length(motion) < 1e-12)
        return clear_end ? candidate : previous;
    // Contact is found where penetration passes the slack; back off by the slack so the stop is the touching point.
    const double contact = first_contact(document, previous, motion);
    if (clear_end && contact >= 1)
        return candidate;
    if (blocked)
        *blocked = true;
    const double t = std::max(0., contact - move_contact_slack / length(motion));
    return previous + motion * t;
}
}
