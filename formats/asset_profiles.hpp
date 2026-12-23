#pragma once
#include "foundation/core.hpp"
#include <optional>
namespace rsr
{
struct ExternalAssetReference
{
    std::uint32_t offset = 0;
    std::string name;
    bool resolved = false;
};
struct RpakExternalMetadata
{
    std::uint64_t table_offset = 0, string_offset = 0, end_offset = 0;
    std::vector<ExternalAssetReference> references;
    Bytes string_bytes;
};
// Native nonpaged metadata: 32-bit string offsets followed by their exact blob.
// Offsets/order/duplicates are retained, never attached to guessed asset owners.
RpakExternalMetadata external_asset_metadata(std::span<const std::uint8_t> normalized_v8);
// Original adapter to the existing parser; restores full metadata/storage and
// all diagnostic byte offsets after parsing a temporary metadata-free view.
Package parse_profiled_rpak(fs::path, Bytes normalized_v8);
Package parse_profiled_rpak(fs::path, StoragePtr normalized_v8);
struct AssetVersionProfile
{
    std::string type, name;
    std::uint32_t version = 0, header_bytes = 0;
    std::uint32_t resource_flags_offset = 0; // txtr: header byte holding resourceFlags (bit 1 = cubemap); 0 = none
};
inline constexpr std::uint8_t kTextureResourceCubemap = 2;
// Declarative asset version/header profiles shared by every consumer.
std::span<const AssetVersionProfile> authored_asset_profiles();
// Exact type, version and header-size match, or null.
const AssetVersionProfile *asset_version_profile(const Asset &);
// Native mdl_ record layouts by asset version: classic Studio header (v8-15) or compact
// RMDL header (v16-21); name_offset is the byte offset of the name pointer in the header.
enum class ModelRecordLayout
{
    classic,
    compact
};
struct ModelVersionProfile
{
    std::uint32_t first = 0, last = 0;
    ModelRecordLayout layout = ModelRecordLayout::classic;
    std::uint32_t name_offset = 0;
};
const ModelVersionProfile *model_version_profile(std::uint32_t version);
// Byte offset of the name pointer inside an asset header, when its profile declares one.
std::optional<std::uint32_t> asset_name_offset(std::string_view type, std::uint32_t version);
}
