#pragma once
#include "formats/model_preview.hpp"
#include <array>
#include <string_view>
namespace rsr
{
struct Tf2ModelCompanions
{
    std::span<const std::uint8_t> vtx, vvd, vvc, vvw;
};
// IDST52 uses explicit VTX7/VVD4/VVC1 companions. IDST53 supports native
// embedded sections or companions when the corresponding section is absent.
// The historical TF2 facade name is retained for callers of both profiles.
ModelPreview parse_tf2_model_preview(std::span<const std::uint8_t> mdl, const Tf2ModelCompanions &companions = {});
// Native MDL8/RMDL54 metadata plus exact in-memory component files.
// Shares the original VVD/VTX topology decoder; no disk or synthetic VPK.
ModelPreview parse_rpak_mdl8_components(std::span<const std::uint8_t> rmdl, const Tf2ModelCompanions &);
// Bounded material/search-directory metadata without decoding mesh/animation payloads.
ModelPreview tf2_model_material_references(const Package &, const Asset &);
/* Every name a triangle strip file has beside its model, the one of the newest renderer first. */
inline constexpr std::array<std::string_view, 5> kStripFileSuffixes{".dx11.vtx", ".dx90.vtx", ".vtx", ".dx80.vtx",
                                                                    ".sw.vtx"};
ModelPreview preview_tf2_model(const Package &vpk, const Asset &mdl, Bytes *source_output = nullptr);
ModelPreview preview_tf2_model_file(const fs::path &mdl);
std::string tf2_model_preview_blocker(std::span<const std::uint8_t> mdl, const Tf2ModelCompanions &companions = {});
void test_tf2_model_preview();
void test_tf1_model_preview();
}
