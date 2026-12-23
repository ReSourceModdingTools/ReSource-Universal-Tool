#pragma once
// Original authoring-only water entity collection. No runtime entity emitted.
#include "formats/map_compile.hpp"
namespace rsr::map
{
struct WaterVolumeInput
{
    ObjectId object{};
    CompileBounds bounds;
    std::string material;
};
struct WaterDocumentInput
{
    Document solid_document;
    std::vector<WaterVolumeInput> volumes;
};
// Removes only resource_water_volume entities from the returned solid copy.
// Requires one exact axis-aligned box and explicit clean water_material each.
// Rejects positive-volume overlaps; touching boundaries are permitted.
// With a warnings sink (build path) each finding is reported per entity instead: every brush becomes its own box,
// a non-box brush compiles as its axis-aligned bounding box, an unclean water_material falls back to the brush
// surface material, and overlapping water keeps only the part that is still dry. A volume with no usable brush or
// material is reported and left out. Only whole-document validation stays fatal.
bool collect_water_volumes(const Document &source, WaterDocumentInput &output, std::string &error,
                           std::vector<std::pair<ObjectId, std::string>> *warnings = nullptr);
// The water volumes of a document and their brushes, as the viewport names them when a ray hits one.
std::unordered_set<ObjectId> water_volume_objects(const Document &);
// Transactional authoring append, allocating one entity and one brush ID.
// Call Editor::apply_document once to make placement one undo operation.
bool make_water_volume(Document &document, CompileBounds bounds, std::string material, ObjectId &created,
                       std::string &error);
struct WaterVolumeInspection
{
    ObjectId entity{}, brush{};
    CompileBounds bounds;
    std::string material;
};
// Resolves a water entity or its sole box-brush ID. Bounded and transactional.
bool inspect_water_volume(const Document &, ObjectId, WaterVolumeInspection &, std::string &error);
// Updates an existing volume with one undo, preserving IDs, other properties,
// face order/UV/metadata. Explicit material changes synchronize its six faces.
// Unchanged values return false with empty error and create no history entry.
bool edit_water_volume(Editor &, ObjectId, CompileBounds, std::string material, std::uint64_t expected_revision,
                       std::string &error);
void test_map_water_document();
}
