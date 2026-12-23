#pragma once
#include "foundation/core.hpp"
namespace rsr
{
struct SequenceDataContext
{
    std::uint64_t sequence_guid = 0, rig_guid = 0;
    unsigned bones = 0, flag_width = 0;
    Range payload;
};
struct SequenceDataExport
{
    ExportResult output;
    std::vector<SequenceDataContext> contexts;
    bool skipped_unbound = false;
    std::string reason;
};
// Native external animation-data extent, proven through loaded ASEQ/ARIG refs.
// Unbound assets produce no file, exactly matching Alpha's size-zero skip.
// Metadata-only proof: no output files or copied payload bytes.
SequenceDataExport inspect_sequence_data(std::span<const Package>, const Package &, const Asset &);
SequenceDataExport export_sequence_data(std::span<const Package>, const Package &, const Asset &);
}
