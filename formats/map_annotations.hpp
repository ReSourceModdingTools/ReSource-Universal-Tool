#pragma once
// Editor-only map annotations: developer comments pinned to objects, world points or areas (the map-making version
// of code comments). The data lives in Document::annotations and the Editor undo history; it is saved only in the
// project document (map_project_io) and never reaches compiled maps, mod packages, collision or .map exports.
#include "formats/map_document.hpp"
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace rsr::map
{
// Retained bytes of a note list (undo history accounting).
std::size_t annotation_bytes(const std::vector<Annotation> &notes);
// Structural checks: non-zero unique ids, finite coordinates, non-negative area, no NUL in text, detached notes free.
bool validate_annotations(const std::vector<Annotation> &notes, std::string &error);
std::uint64_t next_annotation_id(const std::vector<Annotation> &notes);
bool annotation_is_area(const Annotation &note);
// First text line, or an empty string when the note has no text.
std::string annotation_title(const Annotation &note);
// Case-insensitive match against the note text (empty query matches all).
bool annotation_matches(const Annotation &note, std::string_view query);

// Anchor point an attached note's offset is measured from: an entity's origin (brush entities without an origin:
// centre of their brushes), a brush's centre, a terrain layer's centre. False for an empty or invalid object.
bool object_anchor(const Entity &entity, Vec3 &anchor);
bool object_anchor(const Brush &brush, Vec3 &anchor);
bool object_anchor(const TerrainMesh &mesh, Vec3 &anchor);
// World objects a note can attach to: entities other than worldspawn, brushes, terrain layers.
bool annotation_target_allowed(const Document &document, ObjectId id);
// Notes whose target is not an attachable object of the document become free notes at their stored position (one
// document pass). Returns the number of notes changed.
std::size_t detach_unknown_annotation_targets(Document &document);

// Called by the Editor after a forward edit: notes whose target the edit removed become free notes at the place the
// object was (detached). `old_entities`/`old_terrains` are the inverse patches of that edit (prior values of the
// changed objects). Only the changed objects are examined. Returns true when a note changed.
bool detach_lost_annotation_targets(std::vector<Annotation> &notes, const Document &now,
                                    const detail::HistoryPatch<Entity> &old_entities,
                                    const detail::HistoryPatch<TerrainMesh> &old_terrains);
// For any operation that copies objects (old id -> new id): every note attached to a copied object is copied onto
// the copy with a fresh note id. Returns the number of notes added.
std::size_t copy_annotations_to_duplicates(std::vector<Annotation> &notes,
                                           std::span<const std::pair<ObjectId, ObjectId>> copies);

// Project persistence: a JSON array (appended to `out`) and its strict reader (unknown fields are refused, as the
// project reader does for every record).
void write_annotations_json(const std::vector<Annotation> &notes, std::string &out);
bool read_annotations_json(std::string_view array_json, std::vector<Annotation> &notes, std::string &error);

// Resolves note positions against the live document. update() does work only when the revision changes; each
// target's object location is cached and re-validated, and a whole-document scan happens only when an object moved
// in the containers (insert/remove).
class AnnotationLocator
{
  public:
    void update(const Document &document, std::uint64_t revision);
    // World point of the note marker. found = false when an attached note's object is missing.
    Vec3 position(const Annotation &note, bool *found = nullptr) const;
    // Plain object name for lists ("prop_static lamp_01", "Brush 42", "Terrain 7"); empty when missing.
    const std::string &target_label(ObjectId id) const;
    // World anchor of an object (for attaching); scans when the object is not a cached target.
    bool anchor(const Document &document, ObjectId id, Vec3 &anchor) const;

  private:
    struct Slot
    {
        std::size_t entity{~std::size_t(0)}, brush{~std::size_t(0)}, terrain{~std::size_t(0)};
        Vec3 anchor{};
        bool found{};
        std::string label;
    };
    bool refresh(const Document &document, ObjectId id, Slot &slot) const;
    std::unordered_map<ObjectId, Slot> slots_;
    std::uint64_t revision_{~std::uint64_t{0}};
    const Document *document_{};
};
}
