#pragma once
#include "foundation/core.hpp"
#include <optional>
namespace rsr
{
enum class TextureExportFormat
{
    dds,
    png,
    metadata
};
enum class TextureExportAlpha
{
    preserve,
    opaque,
    invert
};
struct TextureExportOptions
{
    TextureExportFormat format = TextureExportFormat::dds;
    TextureExportAlpha alpha = TextureExportAlpha::preserve;
    bool all_mips = true, include_metadata = true;
    std::optional<unsigned> mip, layer, face, slice;
};
struct TextureSubresource
{
    unsigned layer = 0, face = 0, mip = 0, slice = 0, width = 0, height = 0;
    std::uint64_t offset = 0, bytes = 0, row_pitch = 0;
};
struct TextureExportMetadata
{
    unsigned width = 0, height = 0, depth = 1, mips = 1, layers = 1, faces = 1, dxgi_format = 0;
    bool cube = false, volume = false, srgb = false;
    std::vector<TextureSubresource> subresources;
};
// Call on each PNG export worker before it returns, outside Windows TLS teardown.
// Preserves the per-worker decoder cache during the batch, releases D3D normally.
void release_texture_export_thread_resources();
Bytes encode_texture_png(unsigned width, unsigned height, std::span<const std::uint8_t> rgba);
TextureExportMetadata inspect_texture_dds(std::span<const std::uint8_t> dds);
std::string texture_dds_metadata_json(std::span<const std::uint8_t> dds);
// PNG conversion uses our existing GPU DDS upload/format decoder and WIC PNG
// writer. Native DDS default is lossless; selections emit individual planes.
ExportResult export_texture_dds_options(std::span<const std::uint8_t> dds, std::string_view output_name,
                                        TextureExportOptions = {});
ExportResult export_vtf_options(std::span<const std::uint8_t> vtf, std::string_view output_name,
                                TextureExportOptions = {});
ExportResult export_texture_asset_options(const Package &, const Asset &, TextureExportOptions = {});
}
