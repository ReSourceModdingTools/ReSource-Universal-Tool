#pragma once
// Apex Legends (rBSP v47, retail Season 3) static prop + entity recovery.
#include "modules/ReBuild/map_bsp_import_props.hpp"
#include <cstdint>
#include <optional>
#include <span>
namespace rsr::map
{
// Where the static prop payload sits inside game lump 0x23.
struct ApexSprpLocation
{
    std::size_t offset{}, size{};            // payload range inside the lump bytes
    std::uint32_t entries{}, sprp_entries{}; // directory entries, and how many of them have the id 'sprp'
    std::uint16_t flags{}, version{};        // stored in the entry, never read by the game
    // Which reading of the entry's fileofs put the payload inside the lump.
    enum class Offset : std::uint8_t
    {
        file,  // the game's: an offset in the file the lump was read from (the .bsp, or the lump's own file)
        lump,  // relative to the lump although the lump sits inside a .bsp
        layout // neither: payloads taken in directory order directly after the directory
    } rule{Offset::file};
};
// game_lump: lump 0x23 bytes. game_file_offset: where those bytes start inside the .bsp, 0 when the lump is its
// own .bsp_lump file. The game takes the last 'sprp' entry. Returns nullopt with an empty error when the lump has
// no such entry, and nullopt with an error when the directory or the payload does not fit the lump.
std::optional<ApexSprpLocation> locate_apex_sprp(std::span<const std::uint8_t> game_lump,
                                                 std::uint64_t game_file_offset, std::string &error);
// entities_lump: lump 0 text (optionally NUL-terminated); first entity must be worldspawn.
// game_lump: raw lump 0x23 bytes; any sprp version with 64-byte rows (47..51 ship, the game reads no version).
// partitions: <map>_<name>.ent sidecars (ENTITIES01/02 header), appended in the given order.
// game_file_offset: see locate_apex_sprp.
// Output entities: lump 0 entities, then sidecar entities, then one prop_static per static prop.
// IDs start at first_id; out.next_id is the next free id. out is only written on success. A fault in the static
// props alone is not a failure: the entities are returned and out.warnings names the fault.
// Per prop, besides the usual keys: bsp::static_prop_key_contents_remove (row +3C when not 0),
// bsp::static_prop_key_render_group (1 or 2, absent for the opaque range) and, for a prop with a parent row,
// bsp::static_prop_key_parent_model / _parent_transform / _parent_entity (formats/map_static_props.hpp).
bool recover_apex_bsp_props_and_entities(std::span<const std::uint8_t> entities_lump,
                                         std::span<const std::uint8_t> game_lump,
                                         std::span<const BspImportEntityPartition> partitions, ObjectId first_id,
                                         BspPropEntityRecovery &out, std::string &error,
                                         std::uint64_t game_file_offset = 0);
}
