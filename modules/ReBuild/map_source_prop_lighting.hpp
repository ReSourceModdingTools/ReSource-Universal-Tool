#pragma once
#include "formats/map_static_props.hpp"
namespace rsr::map
{
struct SourcePropLightingReport
{
    std::string source_sha256, source_probe_sha256, probe_sha256, mapping_sha256;
    std::size_t source_props{}, probes{}, world_lights{}, mapped_props{}, fallback_props{};
    std::size_t transcoded_lobes{};
    double maximum_coefficient_error{};
    std::array<std::size_t, 5> source_lump_bytes{};
};
// Original explicit TF2 BSP37 -> S3 BSP47 static-prop lighting profile.
// Source ordinals, rather than private model paths, bind actual serialized rows.
// No per-vertex/world RTL conversion or pixel/runtime-parity claim.
bool bind_source_static_prop_lighting(std::span<const std::uint8_t> source, std::string_view expected_source_sha256,
                                      const bsp::StaticPropDictionary &, bsp::Container &, SourcePropLightingReport &,
                                      std::string &error);
bool validate_source_static_prop_lighting(std::span<const std::uint8_t> source, std::string_view expected_source_sha256,
                                          const bsp::StaticPropDictionary &, const bsp::Container &,
                                          SourcePropLightingReport &, std::string &error);
}
