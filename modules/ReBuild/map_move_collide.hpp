#pragma once
#include "modules/ReBuild/map_move_snap.hpp"
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace rsr::map
{
// Editor move/placement collision only. Nothing here changes compiled contents, solidity, collision lumps or saved
// document data: it only decides where the editor lets a moved or placed object stop.

// Convex volume for move collision: hull vertices, unique outward face normals and unique edge directions (unit).
// A triangle is a flat convex (one normal, three edges): it collides when a volume crosses it.
struct MoveConvex
{
    std::vector<Vec3> vertices, normals, edges;
};
bool move_convex_from_brush(const Brush &, MoveConvex &, std::string &error);
// Box from 8 corners where corner i takes the +edge along direction k when bit k of i is set (any orientation).
MoveConvex move_convex_box(const std::array<Vec3, 8> &corners);
MoveConvex move_convex_triangle(Vec3 a, Vec3 b, Vec3 c);
// Floating-point slack for exact face contact only; far below any visible or compiled distance.
inline constexpr double move_contact_slack = 1e-3;
// True when a (moved by offset) and b penetrate deeper than slack on every separating axis (exact SAT for polytopes:
// face normals of both and every edge-edge cross product). Depth on an axis is the shorter push that separates the
// two intervals, so flat shapes (triangles) count when crossed, and touching never counts.
bool move_convex_penetrates(const MoveConvex &a, Vec3 offset, const MoveConvex &b, double slack = move_contact_slack);

// Bounding-volume tree over a list of boxes (median splits): build once, query any box in logarithmic time. Used for
// move obstacles and for snap targets, so per-frame work never scans every object of a map.
struct MoveBoundsTree
{
    struct Node
    {
        MoveSnapBounds box;
        std::uint32_t first{}, count{}, left{}, right{};
    };
    std::vector<Node> nodes;
    std::vector<std::uint32_t> order;
    void build(std::span<const MoveSnapBounds>);
    // Indices of the boxes meeting box (unordered).
    void query(std::span<const MoveSnapBounds>, const MoveSnapBounds &box, std::vector<std::uint32_t> &) const;
    // Adds boxes[index] without rebuilding: the leaf it grows least splits in two (children stay after parents).
    void insert(std::span<const MoveSnapBounds>, std::uint32_t index);
};

// What the document cannot say by itself; both are optional.
struct MoveSources
{
    // Cached world bounds of a brush (fast path); false computes them from the brush.
    std::function<bool(ObjectId, MoveSnapBounds &)> brush_bounds;
    // Volume of a brushless entity at its authored origin (model bounds in its frame, a marker or an authored
    // extent). false: the entity has no volume. Called concurrently from several threads by reset().
    std::function<bool(const Entity &, MoveConvex &)> entity_shape;
};

// Everything placeable collides: brushes of every entity (world, detail, triggers, water and other volumes), terrain
// meshes, and brushless entities (models, markers, volumes). Decal meshes are projected onto surfaces and take no
// space. Objects already penetrated when a move begins never block that move, so overlaps can be dragged apart.
// Brush and terrain parts are built lazily, only when a move reaches them.
// The document side (every object, its bounds, the BVH and the parts built so far) is kept across moves as the
// universe of one editor revision: a move only marks its own objects as moving. Every journaled edit (modify, insert,
// remove, of entities and terrains) rebuilds only the objects of the owners it changed: same shape in place (tree
// refit), else the old objects die and the new ones are appended (tree insert). Untouched objects keep their entry;
// their document position is found again by id when needed. Only a revision the journal no longer reaches rebuilds
// on a worker from the editor's reader snapshot (build_universe + adopt); a move that begins before that finished
// uses the kept universe of the same map (stale: objects found again by id, deleted ones never block, the selection
// taken from the current document) and adopts the worker's universe mid-move. Only a map with no universe at all
// builds synchronously.
class MoveCollider
{
  public:
    struct Universe;
    // Selected entities move all their brushes (or their own volume when brushless). Builds the universe anew.
    void reset(const Document &, std::span<const ObjectId> selection, const MoveSources &);
    // Same result as reset(), reusing the universe kept for an earlier revision of this editor when sources_key
    // (everything MoveSources reads besides the document) is unchanged; sources is called only when needed.
    void reset(const Editor &, std::span<const ObjectId> selection, std::uint64_t sources_key,
               const std::function<MoveSources()> &sources);
    // The kept universe is for the editor's current revision, or reaches it through the editor's journal.
    bool current(const Editor &, std::uint64_t sources_key) const;
    // A universe is kept for this map (current or stale).
    bool kept(const Editor &editor) const { return universe_valid_ && universe_load_ == editor.load_generation(); }
    // Changes whenever the kept universe's objects change (build, adopt, journaled update, stale remap, forget).
    std::uint64_t stamp() const { return stamp_; }
    // Every document object's entry, built from a read-only document (any thread; no collider state).
    static std::shared_ptr<Universe> build_universe(const Document &, const MoveSources &);
    // Installs a universe built for `revision` (of the editor's current load) unless the kept one is as recent.
    void adopt(std::shared_ptr<Universe>, std::uint64_t load_generation, std::uint64_t revision,
               std::uint64_t sources_key);
    // Drops the kept universe (another document, or collision off).
    void forget();
    std::uint64_t load_generation() const { return universe_load_; }
    // A payload not in the document (placement; offset = where it goes) against the kept universe of this map (see
    // kept(); brought to the current revision like reset()). Only the payload is built; nothing is passable: the
    // payload never occupied a start position. False (collider inactive) when no universe is kept yet.
    bool begin_external(const Editor &, std::uint64_t sources_key, std::vector<Brush> brushes,
                        std::vector<Entity> entities, std::vector<TerrainMesh> terrains,
                        const std::function<MoveSources()> &sources);
    // Ends the current move; a kept document universe stays for the next one.
    void clear();
    bool active() const { return !moving_.empty() && obstacles_.size() > moving_.size(); }
    // Returns the offset to use instead of candidate: candidate when it penetrates nothing new; else the shortest
    // push to contact within the span of `allowed` (orthonormal directions, 0 to 3); else the first contact on the
    // straight path from `previous` (an offset this returned earlier, or 0). blocked reports any adjustment.
    Vec3 resolve(const Document &, Vec3 candidate, std::span<const Vec3> allowed, Vec3 previous,
                 bool *blocked = nullptr);
    bool penetrates(const Document &, Vec3 offset);
    // Placement (after begin_external): the world point aimed at. Objects that hold it strictly inside (a model's
    // volume, a trigger or other brush volume, a sky miniature around the surface under the cursor) never block the
    // payload there, the way objects a move starts inside never block that move. Judged anew for every aim; returns
    // how many objects hold the point.
    std::size_t aim(const Document &, Vec3 point);
    // Owner (entity or terrain id) of the first object the payload penetrates at offset; 0 when none does.
    ObjectId blocker(const Document &, Vec3 offset);

  private:
    using Tree = MoveBoundsTree;
    enum class Kind : std::uint8_t
    {
        Brush,
        Terrain,
        Shape
    };
    struct Object
    {
        ObjectId id{}, owner{}; // owner: the entity of a brush or volume, the terrain itself
        MoveSnapBounds bounds;
        Kind kind{};
        std::size_t a{}, b{}; // brush: entity, brush; terrain: terrain; shape: index into shapes_ (side_shapes_)
        bool external{};
        bool side{}; // volume in side_shapes_: a payload's, or an object the stale universe did not hold yet
    };
    struct Parts
    {
        bool built{}, ignored{}, decided{};
        std::vector<MoveConvex> convex;
        std::vector<MoveSnapBounds> bounds;
        Tree tree;
    };
    struct Hit
    {
        std::size_t moving, part, obstacle, other;
    };
    void add(const Document &, Object, bool moving, const MoveSources &);
    const MoveConvex &shape(const Object &o) const { return o.side ? side_shapes_[o.a] : shapes_[o.a]; }
    void start_move(); // fresh per-move state over the kept universe
    void catch_up(const Editor &, std::uint64_t sources_key, const std::function<MoveSources()> &sources);
    void build_all(const Document &, const MoveSources &);
    void begin(const Document &, std::span<const ObjectId> selection, const MoveSources *fresh = nullptr);
    void remap(const Document &);
    void release(); // frees the kept data on a worker thread
    bool links(const Editor &, std::uint64_t sources_key, std::vector<ObjectId> *entities,
               std::vector<ObjectId> *terrains) const;
    // Position of an object's entity (terrain) in document: its recorded index, else found again by owner id.
    std::size_t entity_of(const Document &, const Object &) const;
    std::size_t terrain_of(const Document &, const Object &) const;
    bool update(const Editor &, std::uint64_t sources_key, const std::function<MoveSources()> &sources);
    void refit();
    const Parts &parts(const Document &, std::vector<Parts> &, const std::vector<Object> &, std::size_t);
    bool blocks(const Document &, std::size_t obstacle);
    template <class F> void each_pair(const Document &, std::size_t m, std::size_t o, Vec3 from, Vec3 to, F &&);
    void overlapping(const Document &, Vec3 offset, std::vector<Hit> &, bool first_only = false);
    double first_contact(const Document &, Vec3 from, Vec3 motion);

    bool start_passable_{true};
    std::vector<Brush> external_brushes_;
    std::vector<Entity> external_entities_;
    std::vector<TerrainMesh> external_terrains_;
    std::vector<MoveConvex> shapes_, side_shapes_;
    std::vector<Object> moving_, obstacles_;
    std::vector<Parts> moving_parts_, obstacle_parts_;
    std::vector<MoveSnapBounds> obstacle_bounds_;
    Tree tree_;
    MoveSnapBounds moving_box_;
    // Document universe: obstacles_ holds every object (each owner's objects contiguous: an entity's brushes then its
    // volume; a terrain); owner_span_ maps an owner id to its live objects (first, count); excluded_ marks the
    // current move's objects and dead ones. editor_ is the editor the universe follows (positions found by id).
    std::unordered_map<ObjectId, std::pair<std::uint32_t, std::uint32_t>> owner_span_;
    const Editor *editor_{};
    std::vector<std::uint32_t> decided_; // obstacles judged this move (their passability resets at the next)
    std::vector<std::uint32_t> aimed_;   // obstacles passable for the current placement aim (see aim())
    std::vector<std::uint8_t> excluded_, dead_; // dead_: owner gone from the document (stale universe)
    std::size_t universe_terrains_{};
    bool universe_valid_{}, universe_stale_{};
    std::uint64_t stamp_{};
    std::uint64_t universe_load_{}, universe_revision_{}, universe_key_{};

  public:
    struct Universe
    {
        std::vector<MoveConvex> shapes;
        std::vector<Object> objects;
        std::vector<Parts> parts;
        std::vector<MoveSnapBounds> bounds;
        Tree tree;
        std::unordered_map<ObjectId, std::pair<std::uint32_t, std::uint32_t>> owner_span;
        std::size_t terrains{};
    };
};
void test_map_move_collide();
}
