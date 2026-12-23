#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
namespace rsr::map
{
// A point can contribute a path node and a separate hint slot. Dynamic
// links/controllers describe connections and never allocate either slot.
struct AiGraphPointProfile
{
    std::string_view classname;
    bool node, hint, cover; // hint means eligible; use ai_graph_has_hint for actual slots
    std::uint8_t type;      // disk node type only when node is true
};
const AiGraphPointProfile *ai_graph_point_profile(std::string_view classname) noexcept;
// AIN entity schema shared by the baker, auditor, container emitter and
// inspectors. Values are S3 native facts, not presets:
// checksum_prefix/checksum_exact: the engine's raw-CRC filter (case-sensitive
// prefix plus exact names). indoor_volume: brush volume the same CRC covers but
// which is not a graph point. link/link_controller: CAI_DynamicLink factories.
// runtime_hint: runtime hint class that joins the graph only when checksummed.
struct AiGraphEntitySchema
{
    std::string_view checksum_prefix{"info_node"};
    std::string_view checksum_exact[3]{"info_hint", "traverse", "trigger_indoor_area"};
    std::string_view indoor_volume{"trigger_indoor_area"};
    std::string_view link{"info_node_link"};
    std::string_view link_controller{"info_node_link_controller"};
    std::string_view runtime_hint{"ai_hint"};
};
inline constexpr AiGraphEntitySchema ai_graph_schema{};
// True when the class is covered by the native AIN entity checksum.
constexpr bool ai_graph_checksummed_class(std::string_view classname) noexcept
{
    if (classname.starts_with(ai_graph_schema.checksum_prefix))
        return true;
    for (const auto exact : ai_graph_schema.checksum_exact)
        if (classname == exact)
            return true;
    return false;
}
// Returns the native movement bit for a compatible pair or 0 if incompatible.
// Caller still needs to check clearance and reachability for each hull.
std::uint8_t ai_graph_default_move(std::uint8_t from_type, std::uint8_t to_type) noexcept;
std::uint32_t ai_graph_node_info(std::uint32_t spawnflags) noexcept;
struct AiGraphEntityRecord
{
    std::string classname;
    std::vector<std::pair<std::string, std::string>> fields;
    std::size_t raw_begin{}, raw_end{}; // after '{' through last value token, exclusive
    bool checksummed{};
    // First ASCII case-insensitive match. Absent keys yield an empty view.
    std::string_view field(std::string_view key) const noexcept;
};
bool ai_graph_has_hint(const AiGraphEntityRecord &entity) noexcept;
struct AiGraphEntityAudit
{
    std::uint32_t seed{}, crc{};
    std::vector<AiGraphEntityRecord> entities;
    std::size_t checksummed_entities{}, checksummed_bytes{};
};
// Original closed-profile audit of emitted engine entity bytes. Flat entities,
// Literal quoted tokens <=2047 bytes, unique case-folded keys except On* outputs,
// exactly one canonical lowercase classname, //comments and ASCII whitespace.
// Allows one optional final NUL; embedded NUL or trailing garbage is refused.
// Filter: case-sensitive info_node prefix, exact info_hint/traverse/
// trigger_indoor_area. Raw CRC32 accumulator, reflected polynomial0xEDB88320,
// explicit seed and NO initial/final XOR. Slices exclude braces and whitespace
// after the final value token; quoted values include their closing quote.
// No cover/admission or origin/angles interpretation: callers inspect fields.
// Retained/scratch estimate is admitted against available RAM; entity and field counts are unbounded.
// Failure leaves output unchanged. No I/O or native calls.
bool audit_ai_graph_entities(std::span<const std::uint8_t>, std::uint32_t seed, AiGraphEntityAudit &,
                             std::string &error);
void test_map_ai_graph_entities();
}
