#pragma once
#include "modules/ReBuild/map_bsp_source_lighting.hpp"
#include "modules/ReBuild/map_bsp_source_world_native32.hpp"
namespace rsr::map
{
struct SourceSkyTransferOptions : SourceWorldNative32Options
{
    // Mandatory explicit consent. This stage preserves actual source sky lighting,
    // sky-only mode omits direct lights; realtime mode converts their visibility.
    // Neither mode claims complete world environment/shadow parity.
    bool allow_sky_only_analysis{};
    bool transfer_source_realtime_lights{};
    // Populated only after hash-pinned target MSW/material ABI proof.
    // These source materials have no source UV2 and their target PS does not use
    // atlas resources. Names alone never establish an unused-lighting ABI.
    std::vector<std::string> unlit_no_atlas_materials;
};
struct SourceSkyTransferInfo
{
    std::string source_sha256, sky_sha256, profile{"s3-source-sky-lightmaps-only-analysis"};
    std::size_t pages{}, texels{}, compared_vertices{}, unused_unlit_padding_vertices{},
        source_realtime_bytes_unconverted{};
    bool source_sky_preserved{}, source_uvs_preserved{}, source_realtime_preserved{}, engine_ready{};
    std::size_t world_lights{}, active_light_references{}, placeholder_light_references{};
    double maximum_visibility_error{};
    std::vector<std::string> warnings;
};
// Reuses private-provider receipt verification and actual hash-bound model/
// material shader data, including the unused-UV check for source unlit rows.
bool load_source_sky_transfer_admission(const std::filesystem::path &, std::string_view source_sha256,
                                        SourceWorldRenderAdmission &, SourceSkyTransferOptions &, std::string &);
// Same result for an admission this process already loaded from the same receipt:
// the receipt bytes must still hash to verified.material_receipt_sha256, so the
// provider payloads are not hashed a second time. Shader/material ABI data is re-read.
bool complete_source_sky_transfer_admission(const std::filesystem::path &, std::string_view source_sha256,
                                            const SourceWorldRenderAdmission &verified, SourceWorldRenderAdmission &,
                                            SourceSkyTransferOptions &, std::string &);
// Transactional: modifies only native32 secondary UVs, per-mesh atlas selection
// and atlas lumps83/98/105. Existing positions, geometry/collision/entities,
// native20 sky markers, tangents and source page ordering remain unchanged.
bool transfer_source_sky_lightmaps_analysis(const Document &, const BspSourceRenderBindings &,
                                            const SourceWorldRenderAdmission &,
                                            std::span<const std::uint8_t> pinned_source,
                                            const bsp::Container &native32_fullbright, bsp::Container &,
                                            SourceSkyTransferInfo &, std::string &, SourceSkyTransferOptions = {});
bool validate_source_sky_lightmaps_analysis(const Document &, const BspSourceRenderBindings &,
                                            const SourceWorldRenderAdmission &,
                                            std::span<const std::uint8_t> pinned_source, const bsp::Container &,
                                            SourceSkyTransferInfo &, std::string &, SourceSkyTransferOptions = {});
}
