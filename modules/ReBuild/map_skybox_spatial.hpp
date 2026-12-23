#pragma once
// Original measured S3 two-cell projected-sky static-prop profile.
#include "formats/map_static_props.hpp"
#include "modules/ReBuild/map_skybox.hpp"
namespace rsr::map::bsp
{
// First profile is explicit solid=0 prop_static members only. The camera and
// native model bounds define a padded, disjoint miniature region. World mesh
// and non-sky prop references stay in cell0; selected props inhabit cell1.
// Preserves collision, render geometry, lighting and entity bytes verbatim.
bool emit_projected_sky_static_props(const StaticPropDictionary &, std::span<const StaticPropModelBounds>,
                                     const GeometryInfo &, const SkyCameraDraft &,
                                     std::span<const ObjectId> sky_entities, Container &, std::string &error,
                                     const WaterPartition *water = nullptr);
// Independent structural validation plus canonical single-cell normalization
// into the existing authored-candidate validator. Does not prove runtime load.
// Camera entity/sidecar provenance remains the source-aware job's obligation.
bool validate_projected_sky_static_props_candidate(const Container &, std::string &error);
void test_map_skybox_spatial();
}
