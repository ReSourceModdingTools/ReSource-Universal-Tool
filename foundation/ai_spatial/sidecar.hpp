// The file maps/ai/{map}.spatial: what was worked out about a map ahead of time. Everything in it can also be made
// while the game runs, so a missing, old or partly outdated file costs time and never quality. Engine-free.
//
// Little endian. A header of 64 bytes, a table of chunks, then the chunks, each aligned to 16 bytes. A reader skips
// chunks it does not know and record bytes past those it knows, so newer files stay readable.
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "clearing.hpp"
#include "visibility.hpp"

namespace npci::spatial
{
constexpr std::uint32_t kSidecarMagic = 0x4c535052u; // "RPSL"
constexpr std::uint16_t kSidecarMajor = 1;           // a reader refuses another one
constexpr std::uint16_t kSidecarMinor = 0;

struct SidecarHeader
{
    std::uint32_t magic = kSidecarMagic;
    std::uint16_t major = kSidecarMajor, minor = kSidecarMinor;
    std::uint32_t generator = 0;
    std::uint32_t rules_crc = 0;  // of the settings the spots were made with
    std::uint32_t mesh_crc = 0;   // of the navigation mesh of people
    std::uint32_t mesh_size = 0;
    std::uint32_t large_mesh_crc = 0;
    std::uint32_t bsp_revision = 0;
    std::uint32_t collision_crc = 0;
    std::uint32_t entities_crc = 0;
    std::uint32_t tile_bits = 0, polygon_bits = 0;
    std::uint32_t flags = 0;
    std::uint32_t chunks = 0;
    std::uint32_t reserved[2] = {0, 0};
};
static_assert(sizeof(SidecarHeader) == 64);
enum SidecarFlag : std::uint32_t
{
    kSidecarComplete = 1,
    kSidecarPartial = 2,
    kSidecarMadeAtRunTime = 4
};

struct SidecarChunk
{
    char tag[4] = {0, 0, 0, 0};
    std::uint16_t version = 1;
    std::uint16_t record = 0; // bytes per record
    std::uint64_t offset = 0;
    std::uint64_t count = 0;
};
static_assert(sizeof(SidecarChunk) == 24);

// "TILE": which part of the cover records belongs to a tile, and the tile the data was made from.
struct TileRecord
{
    std::int32_t x = 0, y = 0, layer = 0;
    std::uint32_t crc = 0; // of the tile's data in the mesh file
    std::uint32_t first_cover = 0, covers = 0;
    std::uint32_t reserved[2] = {0, 0};
};
static_assert(sizeof(TileRecord) == 32);
// "COVR". Polygon keys have no salt; whoever uses them adds the running mesh's.
struct CoverRecord
{
    float position[3] = {0, 0, 0};
    std::uint32_t polygon = 0;
    std::int16_t yaw = 0;       // 32768 is 180 degrees
    std::int16_t step = 0;      // side step to the firing position, 1/16 units, to the left above 0
    std::uint16_t distance = 0; // to the wall, 1/16 units
    std::uint8_t kind = 0;
    std::uint8_t arc_left = 0;  // 1/2 degrees
    std::uint8_t arc_right = 0;
    std::uint8_t reserved = 0;
    std::uint16_t reserved2 = 0;
    std::uint32_t id = 0;       // the low half of CoverSpot::id, only to compare
};
static_assert(sizeof(CoverRecord) == 32);
// "THRS"
struct ThresholdRecord
{
    float a[3] = {0, 0, 0}, b[3] = {0, 0, 0}, centre[3] = {0, 0, 0}, through[2] = {0, 0};
    float width = 0, height = 0;
    std::uint32_t polygon = 0;
    std::uint32_t bodies = 1;
    std::uint32_t reserved[5] = {0, 0, 0, 0, 0};
};
static_assert(sizeof(ThresholdRecord) == 80);
// "PVIS": 1 record per pair of polygons that was looked at.
struct SightRecord
{
    std::uint32_t a = 0, b = 0;
    std::uint32_t sight = 0; // Sight
};
static_assert(sizeof(SightRecord) == 12);

struct Sidecar
{
    SidecarHeader header;
    std::vector<TileRecord> tiles;
    std::vector<CoverSpot> covers;
    std::vector<Threshold> thresholds;
    std::vector<SightRecord> sights;
    std::vector<std::string> skipped; // tags of chunks this reader does not know
};

std::uint32_t crc32(std::string_view bytes, std::uint32_t before = 0);
// False with the reason when the file is not one or is damaged. Nothing half read is handed out.
bool read_sidecar(std::string_view bytes, Sidecar& out, std::string& error);
std::string write_sidecar(const Sidecar& sidecar);
} // namespace npci::spatial
