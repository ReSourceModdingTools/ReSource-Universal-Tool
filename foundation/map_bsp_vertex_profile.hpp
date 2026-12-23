#pragma once
#include <array>
#include <cstdint>

namespace rsr::map::bsp
{
struct VertexProfile47
{
    unsigned index, lump, stride, uv_offset;
    // u32 at this offset: bits 0-30 are a lump 0x1E row, bit 31 is the binormal sign. 0 = the lump has no tangents.
    unsigned tangent_offset;
};
// The S3 loader's vertex profile selector and
// BSP47 tables. Disk flag labels from older writers are not used.
constexpr VertexProfile47 vertex_profile47(std::uint32_t disk_flags)
{
    constexpr std::array<unsigned, 4> selectors{1, 2, 0, 3};
    constexpr std::array<unsigned, 4> strides{20, 28, 32, 24};
    constexpr std::array<unsigned, 4> uv_offsets{8, 20, 20, 8};
    constexpr std::array<unsigned, 4> tangent_offsets{0, 0, 28, 20};
    const auto index = selectors[(disk_flags >> 9) & 3];
    return {index, 0x47 + index, strides[index], uv_offsets[index], tangent_offsets[index]};
}
// The same record in a map of header version `version`. Versions 44 to 46 keep longer records (loader
// The S3 loader branches on version < 47; readers: every field sits where
// version 47 has it, except that the lit lumps carry 8 unread bytes after the lightmap UV (the bump lump's
// tangent follows them, then 4 more unread bytes) and the unlit tangent lump carries 4 unread bytes at its end.
constexpr VertexProfile47 vertex_profile(std::uint32_t version, std::uint32_t disk_flags)
{
    auto profile = vertex_profile47(disk_flags);
    if (version < 47)
    {
        constexpr std::array<unsigned, 4> strides{20, 36, 44, 28};
        constexpr std::array<unsigned, 4> tangent_offsets{0, 0, 36, 20};
        profile.stride = strides[profile.index];
        profile.tangent_offset = tangent_offsets[profile.index];
    }
    return profile;
}
// Copies one record of `version` into the version 47 layout; `out` holds vertex_profile47(disk_flags).stride bytes.
constexpr void vertex_record47(std::uint32_t version, std::uint32_t disk_flags, const std::uint8_t *in,
                               std::uint8_t *out)
{
    const auto from = vertex_profile(version, disk_flags), to = vertex_profile47(disk_flags);
    // Everything before the tangent is common; a version 47 record ends with its tangent when it has one.
    const unsigned head = to.tangent_offset ? to.tangent_offset : to.stride;
    for (unsigned i = 0; i < head; ++i)
        out[i] = in[i];
    for (unsigned i = 0; to.tangent_offset && i < 4; ++i)
        out[to.tangent_offset + i] = in[from.tangent_offset + i];
}
static_assert(vertex_profile(47, 0x200).stride == 32 && vertex_profile(46, 0x200).stride == 44);
static_assert(vertex_profile(44, 0).stride == 36 && vertex_profile(45, 0x600).stride == 28);
static_assert(vertex_profile(46, 0x200).tangent_offset == 36 && vertex_profile(46, 0x400).stride == 20);
static_assert(vertex_profile47(0).lump == 0x48);
static_assert(vertex_profile47(0x103210).lump == 0x49);
static_assert(vertex_profile47(0x400).lump == 0x47);
static_assert(vertex_profile47(0x600).lump == 0x4a);
}
