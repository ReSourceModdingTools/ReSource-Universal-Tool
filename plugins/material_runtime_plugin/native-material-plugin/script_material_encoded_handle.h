#pragma once

#include <cstdint>
#include <optional>

namespace resource::materials::sdk
{

struct EncodedEntity
{
    std::uint32_t index;
    std::uint32_t serial;
    std::uint32_t nativeHandle;
};

// This representation is for the audited S3 client ABI. The game combines
// a 14-bit index and a ten-bit serial in script. The native list takes the
// index and serial in the low/high 16-bit halves of a CBaseHandle.
constexpr std::optional<EncodedEntity> DecodeScriptEntity(std::uint32_t encoded)
{
    if (encoded >= 0x00ffffffu)
        return std::nullopt;
    const auto index = encoded & 0x3fffu;
    const auto serial = encoded >> 14;
    return EncodedEntity{index, serial, index | (serial << 16)};
}

} // namespace resource::materials::sdk
