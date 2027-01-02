#pragma once
#include "foundation/core.hpp"
namespace rsr
{
// Selected by declared MDL asset version/header and bounded Studio markers.
struct NativeModelProfile
{
    unsigned studio_header = 548, bone_stride = 184, physics_size_field = 476;
    unsigned vg_revision = 1, group_offset_field = 0, group_count_field = 0;
    unsigned bodypart_stride = 16, model_stride = 136, mesh_stride = 92;
    bool compact = false, bone_map_16 = false;
};
// Models 9 and 10 have 1 layout: the same asset header, studio header, references and collision block. The games ship both.
inline bool native_model_header(const Asset &asset)
{
    return asset.type == "mdl_" && (asset.version == 9 || asset.version == 10) && asset.header.size == 120;
}
// Exact declared Studio extent tied to Package storage; does not read VG streams.
std::span<const std::uint8_t> native_model_studio_bytes(const Package &, const Asset &);
ExportResult export_studio_model(std::span<const Package>, const Package &, const Asset &);
NativeModelProfile native_model_profile(const Asset &, std::span<const std::uint8_t> studio);
}
