// Byte-oriented form of the engine path identity (GUID) hash.
#include "foundation/guid.hpp"
#include "foundation/core.hpp"
namespace rsr
{
uint64_t string_to_guid(std::string_view path)
{
    if (path.find('\0') != std::string_view::npos)
        throw Error("GUID path contains embedded NUL");
    constexpr uint64_t word_multiplier = 0xfb8c4d96501, accumulator_multiplier = 0x633d5f1;
    uint64_t accumulator = 0;
    // Include a final padded word even when the path length is divisible by 4.
    for (size_t at = 0; at <= path.size(); at += 4)
    {
        uint32_t word = 0;
        auto count = std::min<size_t>(4, path.size() - at);
        for (size_t i = 0; i < count; ++i)
        {
            auto byte = static_cast<uint8_t>(path[at + i]);
            if (byte == '\\')
                byte = '/';
            word |= uint32_t(byte & 0xdf) << (8 * i);
        }
        uint64_t mixed = (uint64_t(word) * word_multiplier) >> 24;
        uint64_t combined = accumulator * accumulator_multiplier + mixed;
        if (count < 4)
            return combined - uint64_t(path.size()) * 0xae502812aa7333;
        accumulator = combined ^ (combined >> 61);
    }
    throw Error("GUID unreachable word state");
}
}
