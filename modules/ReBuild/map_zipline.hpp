#pragma once
#include "formats/map_bsp.hpp"
namespace rsr::map
{
struct ZiplineDraft
{
    Vec3 start{-128, 0, 64}, end{128, 0, 64};
    double width{2}, speed_scale{1}, length_scale{1};
    std::uint32_t detach_distance{75};
    bool vertical{}, preserve_velocity{}, drop_to_bottom{true}, push_off_direction_x{};
    std::uint32_t end_detach_distance{}; // zero follows the start
    std::vector<Vec3> bends;             // offsets from equally spaced chord samples
    std::string material;                // cable material; empty keeps the entity's current one
};
// Rope nodes of the game, both ends included: DT_Zipline.m_ziplineRestPositions is a Vector[16], and CZipline::Spawn
// discards a rest path with more points.
inline constexpr std::size_t zipline_rest_points = 16;
inline constexpr std::size_t zipline_interior_points = zipline_rest_points - 2;
// The settled cable, start to end, never more than zipline_rest_points: the authored bends, or the shape the cable
// hangs in when it has slack (length_scale above 1) and no bends. The compiler writes these points and every preview
// draws them, so the visible rope, the ride and the editor agree.
std::vector<Vec3> zipline_path(const ZiplineDraft &);
struct ZiplinePair
{
    ObjectId start{}, end{};
    ZiplineDraft draft;
};
bool validate_zipline_draft(const ZiplineDraft &, std::string &);
bool inspect_zipline_pairs(const Document &, std::vector<ZiplinePair> &, std::string &);
// Entities inspect_zipline_pairs draws a pair line for (endpoint classes, tower cables).
bool zipline_pair_entity(const Entity &);
// One link_guid / link_to_guid_* value as inspect_zipline_pairs parses it; false when it would reject it.
bool zipline_link_value(std::string_view text, std::uint64_t &out);
bool place_zipline(Editor &, const ZiplineDraft &, ObjectId &start, ObjectId &end, std::string &);
bool edit_zipline(Editor &, ObjectId start, const ZiplineDraft &, std::string &);
// Strips authoring metadata and regenerates indexed native rest points from
// current endpoint origins. Generic translations cannot leave stale rope data.
// With a warnings sink (build path), a pair that cannot be regenerated keeps its entities as authored and is
// reported per entity instead of failing; only staging-memory exhaustion stays fatal. Without a sink the
// behavior is strict (editor/inspector callers).
bool prepare_zipline_runtime(const Document &, Document &, std::string &,
                             std::vector<std::pair<ObjectId, std::string>> *warnings = nullptr);
bool validate_runtime_ziplines(const Document &, std::string &,
                               std::vector<std::pair<ObjectId, std::string>> *warnings = nullptr);
bool validate_zipline_sidecars(std::span<const bsp::EntitySidecar>, std::string &);
void test_map_zipline();
}
