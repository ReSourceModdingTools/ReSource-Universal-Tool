// Bounded S3 TXAN sequence/slice data, not an inferred UV atlas grid.
// Structured sprite packers.
// Source/layout credits: r-ex / RSX contributors, r-ex/rexx and rika.
#pragma once
#include <foundation/core/render/preview/efct_sheet_timing.h>
#include <algorithm>
#include <cstring>
#include <limits>
#include <span>
#include <vector>
namespace EfctSheetData
{
// clampedTailSlots: slot-table bytes that lay past the end of the TXAN's page (shipped truncated
// tables: the engine reads whatever follows; the preview repeats the last readable slot instead).
struct Sheet
{
    std::vector<EfctSheetTiming::Sequence> sequences;
    std::vector<uint8_t> slots;
    uint32_t clampedTailSlots = 0;
};
template <class T> inline T Read(std::span<const uint8_t> bytes, size_t offset)
{
    EfctSheetTiming::Need(offset <= bytes.size() && sizeof(T) <= bytes.size() - offset,
                          "Truncated particle sheet data");
    T value;
    std::memcpy(&value, bytes.data() + offset, sizeof(T));
    return value;
}
inline size_t SlotExtent(std::span<const uint8_t> descriptors, uint32_t sequenceCount)
{
    EfctSheetTiming::Need(sequenceCount > 0 && sequenceCount <= SIZE_MAX / 12, "Invalid particle sheet sequence count");
    EfctSheetTiming::Need(descriptors.size() == size_t(sequenceCount) * 12,
                          "Truncated particle sheet descriptor table");
    size_t extent = 0;
    for (uint32_t i = 0; i < sequenceCount; ++i)
    {
        const size_t at = size_t(i) * 12, start = Read<uint16_t>(descriptors, at),
                     count = Read<uint16_t>(descriptors, at + 2);
        EfctSheetTiming::Need(count > 0, "Empty particle sheet sequence");
        // Both fields are u16. Their sum is a byte extent, not a u16 index.
        extent = std::max(extent, start + count);
    }
    return extent;
}
inline Sheet Decode(std::span<const uint8_t> descriptors, uint32_t sequenceCount, std::span<const uint8_t> slots,
                    uint32_t arraySlices)
{
    // Real bounds only: the descriptor table must hold sequenceCount rows and the
    // slot table must match the u16 start+count extent those rows address.
    const size_t extent = SlotExtent(descriptors, sequenceCount);
    EfctSheetTiming::Need(slots.size() == extent, "Particle sheet slot table extent mismatch");
    Sheet out;
    out.sequences.reserve(sequenceCount);
    out.slots.assign(slots.begin(), slots.end());
    for (uint32_t i = 0; i < sequenceCount; ++i)
    {
        const size_t at = size_t(i) * 12;
        const uint16_t flags = Read<uint16_t>(descriptors, at + 8);
        EfctSheetTiming::Need((flags & ~uint16_t(3)) == 0, "Unsupported particle sheet sequence flags");
        EfctSheetTiming::Need(Read<uint16_t>(descriptors, at + 10) == 0,
                              "Unsupported particle sheet descriptor padding");
        // Both real S3 flags 1/3 occur. The selected structured packers consume
        // loop bit 0 only; bit 1 has no frame-index/interpolation use on this route.
        out.sequences.push_back({Read<uint16_t>(descriptors, at), Read<uint16_t>(descriptors, at + 2),
                                 Read<float>(descriptors, at + 4), (flags & 1) != 0});
    }
    EfctSheetTiming::Validate(out.sequences, out.slots, arraySlices);
    return out;
}
}
