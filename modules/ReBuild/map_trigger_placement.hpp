#pragma once
#include "formats/map_trigger_designer.hpp"
namespace rsr::map
{
bool trigger_draft_compilable(const TriggerDraft &, std::string &);
// Atomic one-undo placement. Generated runtime model/collision keys are absent
// from authoring data; the compiler derives them from the validated box.
bool place_trigger_draft(Editor &, const TriggerDraft &, ObjectId &out, std::string &);
// Read/edit a placed supported box without allocating replacement identities.
// A brush selection resolves to its owner. Reads and failed edits are atomic.
bool read_placed_trigger(const Document &, ObjectId selected, TriggerDraft &, ObjectId &entity, std::string &);
bool update_placed_trigger(Editor &, ObjectId entity, std::uint64_t expected_revision, const TriggerDraft &,
                           std::string &);
void test_map_trigger_placement();
}
