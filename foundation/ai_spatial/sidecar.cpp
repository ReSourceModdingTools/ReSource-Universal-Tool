#include "sidecar.hpp"

#include <array>
#include <cstring>
#include <iterator>

namespace npci::spatial
{
namespace
{
CoverRecord pack(const CoverSpot& spot)
{
    CoverRecord record;
    record.position[0] = spot.position.x;
    record.position[1] = spot.position.y;
    record.position[2] = spot.position.z;
    record.polygon = spot.polygon;
    const long yaw = std::lround(yaw_delta(spot.yaw, 0) / 180.0f * 32768.0f);
    record.yaw = static_cast<std::int16_t>(std::clamp(yaw, -32768L, 32767L));
    const float side = dot_2d(spot.fire_from - spot.position, left_of(from_yaw(spot.yaw)));
    record.step = static_cast<std::int16_t>(std::clamp(std::lround(side * 16), -32768L, 32767L));
    record.distance = static_cast<std::uint16_t>(std::clamp(std::lround(spot.distance * 16), 0L, 65535L));
    record.kind = static_cast<std::uint8_t>(spot.kind);
    // Rounded down: a file must not promise more cover than there is.
    record.arc_left = static_cast<std::uint8_t>(std::clamp(spot.arc_left * 2, 0.0f, 255.0f));
    record.arc_right = static_cast<std::uint8_t>(std::clamp(spot.arc_right * 2, 0.0f, 255.0f));
    record.id = static_cast<std::uint32_t>(spot.id);
    return record;
}

bool unpack(const CoverRecord& record, CoverSpot& spot)
{
    if (record.kind > static_cast<std::uint8_t>(CoverKind::concealment))
        return false;
    spot.kind = static_cast<CoverKind>(record.kind);
    spot.polygon = record.polygon;
    spot.position = {record.position[0], record.position[1], record.position[2]};
    spot.yaw = static_cast<float>(record.yaw) / 32768.0f * 180.0f;
    spot.distance = static_cast<float>(record.distance) / 16.0f;
    spot.arc_left = static_cast<float>(record.arc_left) / 2.0f;
    spot.arc_right = static_cast<float>(record.arc_right) / 2.0f;
    spot.fire_from = spot.position + left_of(from_yaw(spot.yaw)) * (static_cast<float>(record.step) / 16.0f);
    spot.id = (std::uint64_t{1} << 63) | record.id;
    return std::isfinite(spot.position.x) && std::isfinite(spot.position.y) && std::isfinite(spot.position.z);
}

struct Table
{
    std::string_view bytes;
    std::vector<SidecarChunk> rows;

    // Records may be longer than the ones known here. Shorter ones leave the rest at 0.
    template <class Record> std::vector<Record> all(const char* tag) const
    {
        std::vector<Record> result;
        for (const SidecarChunk& row : rows)
        {
            if (std::memcmp(row.tag, tag, sizeof(row.tag)) != 0)
                continue;
            for (std::uint64_t i = 0; i < row.count; ++i)
            {
                Record record;
                std::memcpy(&record, bytes.data() + row.offset + i * row.record,
                            std::min<std::size_t>(sizeof(record), row.record));
                result.push_back(record);
            }
        }
        return result;
    }
};
} // namespace

std::uint32_t crc32(std::string_view bytes, std::uint32_t before)
{
    static const std::array<std::uint32_t, 256> table = [] {
        std::array<std::uint32_t, 256> made{};
        for (std::uint32_t i = 0; i < 256; ++i)
        {
            std::uint32_t value = i;
            for (int bit = 0; bit < 8; ++bit)
                value = (value & 1) != 0 ? 0xedb88320u ^ (value >> 1) : value >> 1;
            made[i] = value;
        }
        return made;
    }();
    std::uint32_t value = ~before;
    for (const char byte : bytes)
        value = table[(value ^ static_cast<unsigned char>(byte)) & 0xff] ^ (value >> 8);
    return ~value;
}

bool read_sidecar(std::string_view bytes, Sidecar& out, std::string& error)
{
    Sidecar result;
    if (bytes.size() < sizeof(SidecarHeader))
    {
        error = "the file is shorter than its header";
        return false;
    }
    std::memcpy(&result.header, bytes.data(), sizeof(SidecarHeader));
    if (result.header.magic != kSidecarMagic)
    {
        error = "this is not a spatial file";
        return false;
    }
    if (result.header.major != kSidecarMajor)
    {
        error = "the file has format " + std::to_string(result.header.major) + ", this reader knows " +
                std::to_string(kSidecarMajor);
        return false;
    }
    Table table;
    table.bytes = bytes;
    if (result.header.chunks > (bytes.size() - sizeof(SidecarHeader)) / sizeof(SidecarChunk))
    {
        error = "the chunk table is longer than the file";
        return false;
    }
    for (std::uint32_t i = 0; i < result.header.chunks; ++i)
    {
        SidecarChunk row;
        std::memcpy(&row, bytes.data() + sizeof(SidecarHeader) + i * sizeof(SidecarChunk), sizeof(row));
        const std::string tag(row.tag, sizeof(row.tag));
        if (row.offset > bytes.size() ||
            (row.count > 0 && (row.record == 0 || row.count > (bytes.size() - row.offset) / row.record)))
        {
            error = "chunk " + tag + " does not fit into the file";
            return false;
        }
        if (tag != "TILE" && tag != "COVR" && tag != "THRS" && tag != "PVIS")
            result.skipped.push_back(tag);
        table.rows.push_back(row);
    }
    result.tiles = table.all<TileRecord>("TILE");
    for (const CoverRecord& record : table.all<CoverRecord>("COVR"))
    {
        CoverSpot spot;
        if (!unpack(record, spot))
        {
            error = "cover record " + std::to_string(result.covers.size()) + " is damaged";
            return false;
        }
        result.covers.push_back(spot);
    }
    for (const TileRecord& tile : result.tiles)
        if (tile.first_cover > result.covers.size() || tile.covers > result.covers.size() - tile.first_cover)
        {
            error = "a tile points past the cover records";
            return false;
        }
    for (const ThresholdRecord& record : table.all<ThresholdRecord>("THRS"))
    {
        Threshold threshold;
        threshold.a = {record.a[0], record.a[1], record.a[2]};
        threshold.b = {record.b[0], record.b[1], record.b[2]};
        threshold.centre = {record.centre[0], record.centre[1], record.centre[2]};
        threshold.through = {record.through[0], record.through[1], 0};
        threshold.width = record.width;
        threshold.height = record.height;
        threshold.polygon = record.polygon;
        threshold.bodies = static_cast<int>(record.bodies);
        threshold.id = (std::uint64_t{1} << 63) | result.thresholds.size();
        result.thresholds.push_back(threshold);
    }
    result.sights = table.all<SightRecord>("PVIS");
    for (const SightRecord& sight : result.sights)
        if (sight.sight > static_cast<std::uint32_t>(Sight::full))
        {
            error = "a visibility record is damaged";
            return false;
        }
    out = std::move(result);
    return true;
}

std::string write_sidecar(const Sidecar& sidecar)
{
    std::vector<CoverRecord> covers;
    for (const CoverSpot& spot : sidecar.covers)
        covers.push_back(pack(spot));
    std::vector<ThresholdRecord> thresholds;
    for (const Threshold& threshold : sidecar.thresholds)
    {
        ThresholdRecord record;
        const auto put = [](float* to, const Vec3& from) {
            to[0] = from.x;
            to[1] = from.y;
            to[2] = from.z;
        };
        put(record.a, threshold.a);
        put(record.b, threshold.b);
        put(record.centre, threshold.centre);
        record.through[0] = threshold.through.x;
        record.through[1] = threshold.through.y;
        record.width = threshold.width;
        record.height = threshold.height;
        record.polygon = threshold.polygon;
        record.bodies = static_cast<std::uint32_t>(threshold.bodies);
        thresholds.push_back(record);
    }
    struct Part
    {
        const char* tag;
        const void* data;
        std::size_t record, count;
    };
    const Part parts[] = {{"TILE", sidecar.tiles.data(), sizeof(TileRecord), sidecar.tiles.size()},
                          {"COVR", covers.data(), sizeof(CoverRecord), covers.size()},
                          {"THRS", thresholds.data(), sizeof(ThresholdRecord), thresholds.size()},
                          {"PVIS", sidecar.sights.data(), sizeof(SightRecord), sidecar.sights.size()}};
    SidecarHeader header = sidecar.header;
    header.magic = kSidecarMagic;
    header.major = kSidecarMajor;
    header.minor = kSidecarMinor;
    header.chunks = static_cast<std::uint32_t>(std::size(parts));
    std::string bytes(sizeof(SidecarHeader) + sizeof(SidecarChunk) * std::size(parts), '\0');
    std::memcpy(bytes.data(), &header, sizeof(header));
    for (std::size_t i = 0; i < std::size(parts); ++i)
    {
        bytes.resize((bytes.size() + 15) / 16 * 16, '\0');
        SidecarChunk row;
        std::memcpy(row.tag, parts[i].tag, sizeof(row.tag));
        row.record = static_cast<std::uint16_t>(parts[i].record);
        row.offset = bytes.size();
        row.count = parts[i].count;
        std::memcpy(bytes.data() + sizeof(SidecarHeader) + i * sizeof(SidecarChunk), &row, sizeof(row));
        if (parts[i].count > 0)
            bytes.append(static_cast<const char*>(parts[i].data), parts[i].record * parts[i].count);
    }
    return bytes;
}
} // namespace npci::spatial
