#pragma once
#include "foundation/core.hpp"
namespace rsr
{
struct SequenceExportContext
{
    // Exact source allocation supplied by a contextual native owner (not page
    // remainder or next-pointer guesses). Must start at the ASEQ Studio pointer.
    Range studio_allocation;
    unsigned bone_count = 0;
    // Native ASEQ12 late profile (12.1), selected from package provenance.
    bool anim_data_profile = false;
};
std::string sequence_blocker(const Package &, const Asset &, const SequenceExportContext &);
ExportResult export_sequence(const Package &, const Asset &, const SequenceExportContext &);
// Bone count fixed by a legacy (v7) descriptor's packed weight span; 0 when undetermined.
unsigned sequence_weight_span_bones(const Package &, const Asset &);
}
