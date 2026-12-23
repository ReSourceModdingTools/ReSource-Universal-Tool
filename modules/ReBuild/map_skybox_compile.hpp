#pragma once
#include "modules/ReBuild/map_skybox.hpp"
#include "formats/map_bsp.hpp"
namespace rsr::map
{
struct SkyStaticCompilePlan
{
    bool enabled{};
    // True whenever the source had a region: runtime_document (region cleared) must be
    // compiled even when nothing was routable and enabled is false.
    bool use_runtime_document{};
    Document runtime_document;
    SkyCameraDraft camera;
    ObjectId camera_id{};
    std::vector<ObjectId> props;
};
// First measured native route: point prop_static sky members.
// Clears only the runtime copy's editor membership; the original .rmap retains it.
// Never refuses user content: unroutable members, camera mismatches and keyvalue issues
// become warnings (ObjectId, text); errors are structural or static-prop collection failures.
bool prepare_projected_sky_static_compile(const Document &, SkyStaticCompilePlan &, std::string &,
                                          std::vector<std::pair<ObjectId, std::string>> *warnings = nullptr);
// Reassembles the actual emitted entity partitions, then checks the sky cameras
// against native cell classification. No source editor IDs are trusted.
// Fatal only when the emitted sky camera is outside the sky cell; world entities in the
// sky cell and unparsable origins are warnings.
bool validate_projected_sky_runtime_entities(const bsp::Container &, std::span<const bsp::EntitySidecar>,
                                             std::string &,
                                             std::vector<std::pair<ObjectId, std::string>> *warnings = nullptr);
void test_map_skybox_compile();
}
