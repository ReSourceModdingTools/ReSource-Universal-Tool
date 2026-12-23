#pragma once
#include "formats/map_document.hpp"

namespace rsr::map
{
// Camera authoring data, not a vista model and not a complete projected-sky BSP.
// scale/skyscale are native aliases; new drafts write only skyscale.
struct SkyCameraDraft
{
    Vec3 origin{}, angles{}, fog_angles{};
    std::uint32_t sky_scale{1000};
    bool use_angles{}, use_world_fog{true}, fog_enabled{};
    Vec3 fog_color{255, 255, 255}, fog_direction_color{255, 255, 255};
    double fog_bottom{-1000000}, fog_top{1000000};
    double fog_half_distance_bottom{10000}, fog_half_distance_top{10000};
    double fog_distance_offset{}, fog_density{1}, fog_half_angle{90};
    double fog_color_strength{1}, fog_direction_strength{1}, fog_hdr_scale{1};
    std::string targetname{"skybox_cam_level"};
    std::string spawnclass, script_name;
};
struct SkyCameraInspection
{
    ObjectId entity_id{};
    SkyCameraDraft draft;
    // Both aliases may occur in stock data; native field assignment is ordered.
    bool conflicting_scale_aliases{};
};
// With a warning sink (build path) only structural needs are fatal: finite float32
// origin, scale >= 1 and quote-free entity text; every other range becomes a warning.
// Without one (editor forms) the typed authoring ranges stay strict.
bool validate_sky_camera_draft(const SkyCameraDraft &, std::string &error,
                               std::vector<std::pair<ObjectId, std::string>> *warnings = nullptr, ObjectId id = 0);
// Strict, bounded, transactional import. Does not rewrite the document.
// Rejects multiple cameras rather than guessing which native active input wins.
// With a warning sink (build path) the import follows engine keyvalue semantics:
// unknown keys pass through, duplicates use the last value, malformed numbers read as
// atof/atoi prefixes, missing origin/scale use defaults; each deviation is reported.
// A nonzero camera_id selects that sky_camera when the map has several.
bool inspect_sky_camera(const Document &, SkyCameraInspection &, std::string &error,
                        std::vector<std::pair<ObjectId, std::string>> *warnings = nullptr, ObjectId camera_id = 0);
bool encode_sky_camera_entity(const SkyCameraDraft &, ObjectId, Entity &, std::string &error);
// Authoring navigation transform:
// a 1000:1 sky maps one world unit to .001 camera-space units. This is not a
// renderer integration or a claim that the current BSP has separate sky cells.
bool sky_camera_view_origin(const SkyCameraDraft &, Vec3 world_view, Vec3 &output, std::string &error);
// Explicit editor-only projection set. It is not a BSP sky-cell declaration.
// Membership is invalidated by every document edit/load and never serialized.
struct SkyPreviewSelection
{
    std::uint64_t revision{};
    SkyCameraDraft camera;
    std::vector<ObjectId> objects;
};
bool capture_sky_preview_selection(const Editor &, std::span<const ObjectId>, SkyPreviewSelection &,
                                   std::string &error);
// Persistent region membership is saved in .rmap and follows object IDs through
// transforms/history. Ordinary .map export and raw geometry compilation refuse
// it; the map-build pipeline admits its measured static-prop-only sky route.
bool validate_projected_sky_region(const Document &, std::string &error);
bool assign_projected_sky_selection(Editor &, std::span<const ObjectId>, std::uint64_t expected_revision,
                                    std::string &error);
bool clear_projected_sky_selection(Editor &, std::uint64_t expected_revision, std::string &error);
bool load_projected_sky_preview(const Editor &, SkyPreviewSelection &, std::string &error);
bool projected_sky_region_compile_readiness(const Document &, std::string &error);
bool projected_skybox_compile_readiness(const SkyCameraDraft &, std::string &error);
// Explicit camera-data authoring only; neither admits projected BSP rendering.
// Bounded staging, stale-revision guard and one undo publication. Creation
// refuses any existing camera; editing requires the inspected sole camera ID.
// Failure leaves document/selection/history/output ID intact. An unchanged
// canonical edit returns false with empty error and creates no history entry.
bool place_sky_camera(Editor &, const SkyCameraDraft &, std::uint64_t expected_revision, ObjectId &created,
                      std::string &error);
bool edit_sky_camera(Editor &, ObjectId, const SkyCameraDraft &, std::uint64_t expected_revision, std::string &error);
void test_map_skybox();
}
