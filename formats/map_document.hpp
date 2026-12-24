#pragma once
#include <array>
#include <memory>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>
#include <unordered_set>
#include <unordered_map>
#include <optional>
#include <utility>
#include <span>
#include "formats/map_terrain.hpp"
#include "foundation/map_parallel.hpp"
#include "formats/map_terrain_material_paint.hpp"

namespace rsr::map
{
using ObjectId = std::uint64_t;
// Zero is invalid; UINT64_MAX is reserved, UINT64_MAX-1 can be next_id.
inline constexpr ObjectId max_object_id = ~ObjectId{0} - 2;
inline constexpr ObjectId max_next_id = max_object_id + 1;
struct Vec3
{
    double x{}, y{}, z{};
    Vec3 operator+(Vec3 b) const;
    Vec3 operator-(Vec3 b) const;
    Vec3 operator*(double s) const;
    bool operator==(const Vec3 &) const = default;
};
double dot(Vec3 a, Vec3 b);
Vec3 cross(Vec3 a, Vec3 b);
double length(Vec3 a);
Vec3 normalized(Vec3 a);
struct Face
{
    std::array<Vec3, 3> points;
    std::string material{"common/caulk"};
    UVProjection uv;
    std::array<int, 3> flags{};
    bool has_flags{};
    GameplayContents gameplay_contents{};
    std::optional<std::uint32_t> smoothing; // shading groups, see map_face_smoothing.hpp; unset = from the shape
    bool operator==(const Face &) const = default;
};
// A convex brush needs at least 4 planes. There is no upper bound: RUT compiles brushes to render meshes,
// world collision and trigger leaves, none of which stores a per-brush side count (MAX_BRUSH_SIDES 128 was a
// Source map compiler array, not a format field); clip and compile work is admitted against the memory budget.
inline constexpr std::size_t brush_min_planes = 4;
struct Brush
{
    ObjectId id{};
    std::vector<Face> faces;
    bool operator==(const Brush &) const = default;
};
// Plane indices are local to one document revision, not persistent face IDs.
struct FaceRef
{
    ObjectId brush_id{};
    std::size_t face_index{};
};
struct Entity
{
    ObjectId id{};
    std::vector<std::pair<std::string, std::string>> properties;
    std::vector<Brush> brushes;
    std::string property(std::string_view key) const;
    void set_property(std::string key, std::string value);
    Vec3 origin() const;
    // Moves the entity's world points (origin, baked light-probe point) through one point map. Brushes are the
    // caller's.
    void move(const std::function<Vec3(Vec3)> &to);
    bool operator==(const Entity &) const = default;
};
struct FacePolygon
{
    std::size_t face_index{};
    std::vector<Vec3> vertices;
};
// Classic Quake plane convention: cross(p2-p0,p1-p0) points outward.
bool polygons(const Brush &brush, std::vector<FacePolygon> &result, std::string &error);
// Persistent authoring intent. Native sky-cell compilation is separately gated.
struct ProjectedSkyRegion
{
    ObjectId camera{};
    std::vector<ObjectId> objects;
};
// Editor-only developer comment pinned in the map (map_annotations.hpp). Saved in the project document only:
// never compiled, packaged, collided or exported to .map. Attached notes follow their object (target) through
// moves; when the object is removed the note stays as a free note where the object was (detached).
struct Annotation
{
    std::uint64_t id{};    // unique among the document's annotations (own id space, not an ObjectId)
    ObjectId target{};     // 0: free note at `position`
    Vec3 position{};       // free: world point; attached: world point when last written
    Vec3 offset{};         // attached: from the target's anchor (map_annotations.hpp object_anchor)
    Vec3 extent{};         // half size of a marked area or volume around the marker; all 0 = a point
    std::string text;      // multi-line UTF-8
    bool resolved{}, detached{};
    bool operator==(const Annotation &) const = default;
};
namespace portal
{
struct Data;
}
struct ApexSkyStream;
// A Squirrel script the project owns (map_scripts.hpp compiles it). `realm` is the script VM set it loads in
// (map_scripts::realms). A level script (`level`) is the map's own server/client/shared script, written to the
// shipped per-level path mp/levels/[cl_|sh_]<map>.nut; any other script keeps `name` under the map's folder.
struct MapScript
{
    std::string name, realm, text;
    bool level{};
    bool operator==(const MapScript &) const = default;
};
struct Document
{
    std::vector<Entity> entities;
    ObjectId next_id{1};
    std::vector<TerrainMesh> terrains;
    ProjectedSkyRegion projected_sky;
    std::vector<Annotation> annotations;
    // Saved with the project and in the compile snapshot; compile reads them and never writes them back.
    std::vector<MapScript> scripts;
    std::shared_ptr<const ApexSkyStream> apex_sky;
    std::shared_ptr<const portal::Data> portal_data;
};
// Sized for retail Apex Season 3 maps (Kings Canyon: ~430k static props).
// Parse bounds; the defaults admit any input that fits in memory.
struct Limits
{
    std::size_t bytes{~std::size_t(0)}, entities{~std::size_t(0)}, brushes{~std::size_t(0)},
        faces_per_brush{~std::size_t(0)}, token_bytes{~std::size_t(0)};
};
bool parse(std::string_view source, Document &out, std::string &error, Limits limits = {});
// Ordinary .map export refuses authored gameplay metadata. The projection
// opt-in is for native project internals with a separate lossless sidecar.
bool serialize(const Document &document, std::string &out, std::string &error, bool allow_gameplay_projection = false);
// Single-pass structural validation of a native document (entities, brushes,
// IDs, terrain, projected sky) without a text round-trip. offending, when given, receives the zero or duplicated object
// ID that failed identity validation (0 when the failure is not an identity failure).
bool validate_native_document(const Document &document, std::string &error, ObjectId *offending = nullptr);
// Classic brush text for native project persistence: entities only, gameplay
// metadata projected out, terrains ignored. Callers validate first.
bool serialize_project_brushes(const Document &document, std::string &out, std::string &error);
namespace detail
{
// Reversible sparse edit of one object vector. remove: ascending indices in the
// current vector; modify: indices after removal (values are swapped in);
// insert: ascending indices in the resulting vector.
template <class T> struct HistoryPatch
{
    std::vector<std::size_t> remove;
    std::vector<std::pair<std::size_t, T>> modify, insert;
    bool structural() const { return !remove.empty() || !insert.empty(); }
    bool empty() const { return !structural() && modify.empty(); }
};
}
Brush make_box(ObjectId id, Vec3 minimum, Vec3 maximum, std::string material = "common/caulk");
void test_map_numeric_parsing();
// Objects held by the map clipboard, detached from any document (their ids are reassigned on paste).
struct MapClipboard
{
    std::vector<Brush> world_brushes;
    std::vector<Entity> entities;
    std::vector<TerrainMesh> terrains;
    bool empty() const { return world_brushes.empty() && entities.empty() && terrains.empty(); }
};
// What a new map holds, and what ReBuild opens when it starts: File is a map of the user's own.
enum class StartMap
{
    Empty,
    Reference,
    File
};
// Entity IDs select complete entities; brush IDs select individual brushes.
class Editor
{
  public:
    Editor();
    const Document &document() const { return document_; }
    const std::vector<ObjectId> &selection() const { return selection_; }
    std::uint64_t selection_revision() const { return selection_revision_; }
    void select(ObjectId id, bool additive = false);
    // Validate a bounded batch with one document walk; failure leaves the
    // current selection intact. No history entry or document revision change.
    bool select_many(std::span<const ObjectId> ids, std::string &error);
    void clear_selection()
    {
        if (!selection_.empty())
        {
            selection_.clear();
            ++selection_revision_;
        }
        sculpt_cache_.clear();
    }
    bool load(std::string_view source, std::string &error);
    bool load_document(Document document, std::string &error);
    // Validated shared-module update: one undo edit; preserves saved checkpoint
    // and allocator high-water. Surviving selected object IDs stay selected.
    bool apply_document(Document document, std::string &error);
    // Replaces existing objects by id as one undo step, without copying or diffing the document: each entity keeps
    // its id and its brush ids, each terrain its id. Only the replacements are validated (same acceptance as
    // apply_document); unchanged ones are dropped. Returns false with an empty error when nothing changed; failure
    // changes nothing.
    bool replace_objects(std::vector<Entity> entities, std::vector<TerrainMesh> terrains, std::string &error);
    // Adds new content as one undo step without copying or re-validating the document: `world_brushes` join the
    // worldspawn, `entities` are appended. Fresh ids are assigned in order (world brushes, then each entity followed
    // by its brushes); the world brush and entity ids are appended to `ids`. Only the new content is validated, with
    // the same acceptance as apply_document; failure changes nothing.
    bool insert_entities(std::vector<Brush> world_brushes, std::vector<Entity> entities, std::vector<ObjectId> &ids,
                         std::string &error, std::vector<TerrainMesh> terrains = {});
    // Copies every selected object (whole entities, individual brushes, terrain meshes). A brush entity selected
    // only in part keeps its properties and the selected brushes. False (clipboard untouched) when nothing is selected.
    bool copy_selection(MapClipboard &clipboard) const;
    // Adds the clipboard moved by `offset` as one undo step and selects the new objects.
    bool paste(MapClipboard clipboard, Vec3 offset, std::vector<ObjectId> &ids, std::string &error);
    bool reset();
    // A new map for the user: reset() plus what the map starts with, none of it an edit to undo or save.
    // False for StartMap::File, which is opened instead, and with error set when its contents cannot be authored.
    bool start_map(StartMap which, std::string &error);
    ObjectId add_box(Vec3 minimum, Vec3 maximum, std::string material = "common/caulk");
    ObjectId add_point_entity(std::string classname, Vec3 origin);
    ObjectId add_terrain(TerrainMesh mesh, std::string &error);
    // Replace one validated layer; live transactions avoid copying unrelated geometry.
    bool replace_terrain(TerrainMesh mesh, std::string &error);
    bool sculpt_selection(Vec3 center, double radius, Vec3 displacement, std::string &error);
    bool terrain_brush(ObjectId target, const TerrainBrushOptions &, std::string &error);
    bool terrain_material_brush(ObjectId target, const TerrainMaterialPaintOptions &, std::string &error);
    bool set_terrain_material_layers(ObjectId target, std::vector<std::string> layers, std::string &error);
    bool translate_selection(Vec3 delta);
    // Replace whole brushes by ID (sub-element edits). Every replacement must be a valid convex
    // brush; failure changes nothing. One sparse history step (merged inside a live transaction).
    // An unchanged batch returns false with an empty error.
    // Replaces brushes by id (one undo step). Each `additions` brush is inserted next to the existing
    // brush whose id it carries and receives a fresh id (written to added_ids), e.g. the second clip half.
    bool replace_brushes(std::vector<Brush> brushes, std::string &error, std::vector<Brush> additions = {},
                         std::vector<ObjectId> *added_ids = nullptr);
    // Sets the material of mesh (terrain layer) triangles; merged inside a live transaction.
    bool assign_mesh_triangle_materials(ObjectId mesh, const std::vector<std::uint32_t> &triangles,
                                        const std::string &material, std::string &error);
    bool snap_selection(double grid);
    bool assign_material(std::string material);
    // Reject stale picks and invalid batches before modifying any face. A valid
    // unchanged assignment returns false with an empty error and no undo entry.
    bool assign_face_material(FaceRef face, std::string material, std::uint64_t expected_revision, std::string &error);
    bool assign_face_materials(const std::vector<FaceRef> &faces, std::string material, std::uint64_t expected_revision,
                               std::string &error);
    // Index == property count appends. A null value removes only that occurrence.
    bool edit_entity_property(ObjectId id, std::size_t index, std::string key, const std::string *value);
    // Empty key removes an output. std::string::npos appends an occurrence.
    bool edit_output(ObjectId id, std::size_t index, std::string key, std::string value);
    bool set_entity_property(ObjectId id, std::string key, std::string value);
    bool erase_selection();
    // Replaces the editor-only annotations (one undo step, merged inside a live transaction). Invalid notes change
    // nothing and set error; an unchanged list returns false with an empty error.
    bool set_annotations(std::vector<Annotation> notes, std::string &error);
    // Replaces the project's scripts (one undo step). Invalid scripts change nothing and set error; an unchanged
    // list returns false with an empty error.
    bool set_scripts(std::vector<MapScript> scripts, std::string &error);
    bool undo();
    bool redo();
    bool can_undo() const { return !undo_.empty(); }
    bool can_redo() const { return !redo_.empty(); }
    bool original_import() const { return revision_ == import_revision_; }
    bool dirty() const { return revision_ != saved_revision_; }
    std::uint64_t revision() const { return revision_; }
    // Unique for each committed/live content state in this Editor. Undo/redo
    // restore the original token; selection-only changes leave it untouched.
    // This identity is allocation-free and suitable for bounded renderer caches.
    std::uint64_t document_state_id() const { return revision_; }
    // Generation token of the loaded document: changes on every load_document (map open, import, recovery restore)
    // and never on edits or undo. Background results tagged with another generation belong to a replaced map.
    std::uint64_t load_generation() const { return load_generation_; }
    // Group repeated drag updates into one undo step. Geometry caches should use
    // revision(), never serialize the document on each rendered frame.
    void begin_transaction();
    void end_transaction();
    // Conservative retained allocation estimate, including capacity and overhead;
    // this is not process RSS. Oversize snapshots are discarded at commit.
    std::size_t history_bytes() const { return undo_bytes_ + redo_bytes_; }
    // Undo/redo history is bounded by the RAM available when the editor starts.
    inline static const std::size_t history_budget = map_memory_budget(0);
    void mark_saved() { saved_revision_ = revision_; }
    // Background saves: the revision that was serialized, applied only while saved_revision() is unchanged.
    void mark_saved(std::uint64_t revision) { saved_revision_ = revision; }
    std::uint64_t saved_revision() const { return saved_revision_; }
    void mark_unsaved() { saved_revision_ = ~std::uint64_t{0}; }
    // Makes the current content the clean, un-undoable starting point (generated starter content only; the caller
    // checks that nothing of the user's has been written since the last baseline).
    void settle_authored_baseline()
    {
        clear_history();
        saved_revision_ = revision_;
    }
    // Called on the editing thread immediately before document() content changes (never for
    // selection-only changes or rejected edits). Readers on other threads (an asynchronous
    // viewport build) use it to finish or cancel before the document is written.
    void set_before_write(std::function<void()> hook) { before_write_ = std::move(hook); }
    // Typed change journal for incremental viewport updates: one record per content change made through a
    // history step (edit, undo, redo), oldest first, as many as the undo/redo history holds. `entities_only`: only existing entities were
    // modified in place (no insert/remove, terrain or sky change); then `entities` lists them, `keys` the union
    // of property keys whose values differ and `brushes` whether any brush list differs. Revisions not linked
    // by records (load, reset, live terrain writes) need a full rebuild.
    // Every record also carries the complete object delta for per-object viewport splicing (any step shape:
    // insert, remove, modify, terrain): `objects` every entity id modified, inserted or removed; `property_objects`
    // those whose properties differ (or that were inserted/removed); `brush_ids` every brush id whose content
    // differs, was added or removed; `terrain_ids` every terrain id modified, inserted or removed; `sky` a projected
    // sky region change. All sorted and unique.
    struct ViewChange
    {
        std::uint64_t from{}, to{};
        bool entities_only{}, brushes{};
        std::vector<ObjectId> entities;
        std::vector<std::string> keys;
        std::vector<ObjectId> objects, property_objects, brush_ids;
        std::vector<std::uint64_t> terrain_ids;
        bool sky{};
    };
    const std::vector<ViewChange> &view_changes() const { return view_changes_; }
    // Position of the entity holding `id` (the entity itself or one of its brushes); SIZE_MAX when none does.
    // Cost proportional to how far inserts/removals moved it since it was last found, not to the document.
    std::size_t entity_holding(ObjectId id) const;
    // The entity with this id, or null (brush and terrain ids name no entity).
    const Entity *find_entity(ObjectId id) const
    {
        const auto at = entity_holding(id);
        return at < document_.entities.size() && document_.entities[at].id == id ? &document_.entities[at] : nullptr;
    }
    // Read-only copy of document() for background readers (asynchronous viewport build), so edits never wait for or
    // cancel them. Brought up to date by replaying the objects written since the previous call (cost proportional to
    // the edits; a full parallel copy only after load/reset). Editing thread only. A copy still held by an earlier
    // reader is never written: a new one is made instead.
    std::shared_ptr<const Document> reader_snapshot();

  private:
    // Sparse undo step: only changed entities/terrains are retained.
    struct Step
    {
        detail::HistoryPatch<Entity> entities;
        detail::HistoryPatch<TerrainMesh> terrains;
        bool has_sky{};
        ProjectedSkyRegion sky;
        bool has_notes{};
        std::vector<Annotation> notes;
        bool has_scripts{};
        std::vector<MapScript> scripts;
        std::uint64_t revision{};
        std::size_t bytes{};
    };
    Document document_;
    std::vector<ObjectId> selection_;
    std::uint64_t selection_revision_{};
    std::vector<Step> undo_, redo_;
    std::unordered_set<std::size_t> merge_entities_, merge_terrains_;
    std::uint64_t revision_{}, saved_revision_{}, clock_{}, import_revision_{}, load_generation_{};
    ObjectId id_clock_{};
    std::size_t undo_bytes_{}, redo_bytes_{};
    bool transaction_{}, transaction_committed_{};
    struct SculptCache
    {
        ObjectId id;
        TerrainSurface surface;
    };
    std::vector<SculptCache> sculpt_cache_;
    std::uint64_t sculpt_cache_revision_{};
    TerrainMaterialPainter material_painter_;
    std::uint64_t material_painter_revision_{};
    ObjectId material_painter_target_{};
    void commit(Document next);
    std::function<void()> before_write_;
    std::vector<ViewChange> view_changes_;
    // reader_snapshot() state: index-level write log since the mirror was last synced, in write order (remove lists
    // index the vector before the write, modify lists after removal, insert lists the result, as HistoryPatch).
    struct MirrorWrite
    {
        bool terrains{};
        std::vector<std::size_t> remove, modify, insert;
    };
    std::shared_ptr<Document> mirror_;
    std::vector<MirrorWrite> mirror_log_;
    std::size_t mirror_log_items_{};
    bool mirror_full_{true};
    void mirror_reset()
    {
        mirror_full_ = true;
        mirror_log_.clear();
        mirror_log_items_ = 0;
    }
    void mirror_terrain_written(std::size_t index);
    // Entity indices holding the given entity or brush ids (sorted, unique). Remembered positions are validated
    // against the document; only ids whose position moved are searched, entity ids first, brushes only for ids
    // still unresolved, so an edit costs its selection rather than an index of the whole map.
    // Every entity and brush id of the document maps to its entity's position (complete once built: an id without an
    // entry names no entity or brush). apply_step keeps it current for the objects a step inserts, removes or
    // modifies; positions shifted by inserts/removals elsewhere are found by an outward search from the old one.
    mutable std::unordered_map<ObjectId, std::size_t> locate_index_; // a cache: const lookups keep it current
    mutable bool locate_complete_{};
    void locate_reset()
    {
        locate_index_.clear();
        locate_complete_ = false;
    }
    void locate_track(const Step &inverse);
    void locate_build() const;
    // `unresolved` (optional) receives how many ids name no entity, brush or terrain.
    std::vector<std::size_t> locate_entities(std::span<const ObjectId> ids, std::size_t *unresolved = nullptr);
    void record_view_change(const Step &inverse);
    void before_write()
    {
        if (before_write_)
            before_write_();
    }
    void commit(Step change);
    // After a forward edit: notes whose object the edit removed become free notes (recorded in `inverse`).
    void detach_annotations(Step &inverse);
    Step apply_step(Step &change);
    bool merging_terrain(std::size_t index) const;
    void touch_revision();
    void clear_history();
    // True when every id names an entity, brush or terrain (remembered positions, one walk only for unknown ids).
    bool known_ids(std::span<const ObjectId> ids);
    void trim_history();
};
}
