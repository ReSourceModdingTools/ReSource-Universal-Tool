// StreamDB (.stbsp) reader and validator. A damaged file is a fatal error in the engine, so every range is checked.
#include "formats/map_streamdb.hpp"
#include "foundation/core.hpp"
#include "foundation/rb_profile.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <iostream>
#include <sstream>
#include <utility>

namespace rsr::map
{
namespace
{
namespace P = rb_profile;
constexpr std::size_t lump_table = 0xa8, reserved = 0x108, header_size = 0x188;
enum Lump : std::size_t
{
    Names,
    Materials,
    Vtfs,
    Vmts,
    Pages,
    PageData
};
struct Format
{
    std::uint32_t magic{};
    unsigned major{};
    std::vector<StreamDbVersion> minors;
    std::array<std::string, 6> names;
    std::array<std::uint64_t, 6> sizes{};
    std::vector<std::string> unconfirmed;
};
[[noreturn]] void bad(const std::string &why)
{
    throw Error("StreamDB: " + why);
}
const Format &format()
{
    static const Format value = [] {
        const auto *root = rb_profile_json("formats/stbsp.json");
        const auto *minors = P::member(root, "minors"), *lumps = P::member(root, "lumps");
        const auto *magic = P::member(root, "magic"), *major = P::member(root, "major");
        if (!magic || !major || !minors || !minors->IsArray() || !lumps || !lumps->IsArray() || lumps->Size() != 6)
            bad("profiles/formats/stbsp.json is missing or incomplete");
        Format out;
        out.magic = static_cast<std::uint32_t>(P::number(*magic));
        out.major = static_cast<unsigned>(P::number(*major));
        auto whole = [](const rapidjson::Value &row, const char *key) {
            const auto *v = P::member(&row, key);
            if (!v)
                bad(std::string("profiles/formats/stbsp.json lacks ") + key);
            return static_cast<unsigned>(P::number(*v));
        };
        for (const auto &row : minors->GetArray())
        {
            StreamDbVersion v{whole(row, "minor"), whole(row, "material_bits"), whole(row, "mip_bits"),
                              whole(row, "coverage_bits"), std::string(P::text(row, "game"))};
            if (v.material_bits + v.mip_bits + v.coverage_bits != 32)
                bad("profile bit widths do not fill a 32-bit word");
            out.minors.push_back(std::move(v));
        }
        for (rapidjson::SizeType i = 0; i < 6; ++i)
        {
            out.names[i] = P::text((*lumps)[i], "name");
            out.sizes[i] = whole((*lumps)[i], "element_size");
        }
        out.unconfirmed = P::strings(P::member(root, "unconfirmed"));
        return out;
    }();
    return value;
}
template <class T> T get(std::span<const std::uint8_t> bytes, std::uint64_t at)
{
    static_assert(std::endian::native == std::endian::little);
    if (at > bytes.size() || sizeof(T) > bytes.size() - at)
        bad("a field at byte " + std::to_string(at) + " is past the end of the " + std::to_string(bytes.size()) +
            "-byte file");
    T value;
    std::memcpy(&value, bytes.data() + at, sizeof(T));
    return value;
}
std::string number(double value)
{
    std::ostringstream out;
    out.precision(9);
    out << value;
    return out.str();
}
std::uint64_t pages_along(const StreamDb &db, std::size_t axis)
{
    return (std::uint64_t(db.length[axis]) + db.stride - 1) / db.stride;
}
// Cells of a page on one axis. The last page ends at the edge of the grid.
std::pair<std::int64_t, std::int64_t> page_range(const StreamDb &db, std::size_t axis, std::uint64_t page)
{
    const auto from = std::int64_t(db.mins[axis]) + std::int64_t(page * db.stride);
    return {from, std::min(from + std::int64_t(db.stride), std::int64_t(db.mins[axis]) + db.length[axis])};
}
}

StreamDbWord decode_streamdb_word(const StreamDbVersion &v, std::uint32_t word)
{
    const auto field = [word](unsigned from, unsigned bits) {
        return static_cast<std::uint32_t>((std::uint64_t(word) >> from) & ((std::uint64_t{1} << bits) - 1));
    };
    return {field(0, v.material_bits), field(v.material_bits, v.mip_bits),
            field(v.material_bits + v.mip_bits, v.coverage_bits)};
}

StreamDb read_map_streamdb(std::span<const std::uint8_t> bytes)
{
    const auto &f = format();
    if (bytes.size() < header_size)
        bad("the file has " + std::to_string(bytes.size()) + " bytes, less than its " + std::to_string(header_size) +
            "-byte header");
    if (get<std::uint32_t>(bytes, 0) != f.magic)
        bad("wrong magic, this is not an .stbsp file");
    const auto major = get<std::uint16_t>(bytes, 4), minor = get<std::uint16_t>(bytes, 6);
    const auto version = std::ranges::find(f.minors, minor, &StreamDbVersion::minor);
    if (major != f.major || version == f.minors.end())
        bad("unsupported version " + std::to_string(major) + "." + std::to_string(minor));

    StreamDb db;
    db.version = *version;
    for (std::size_t i = 0; i < 2; ++i)
    {
        db.mins[i] = get<std::int32_t>(bytes, 8 + i * 4);
        db.length[i] = get<std::int32_t>(bytes, 0x10 + i * 4);
        db.scale[i] = get<float>(bytes, 0x1c + i * 4);
        if (db.length[i] < 0 || !std::isfinite(db.scale[i]) || db.scale[i] <= 0)
            bad("invalid grid length or scale");
    }
    db.stride = get<std::uint32_t>(bytes, 0x18);
    if (!db.stride)
        bad("the page stride is 0");
    for (auto [from, to] : {std::pair<std::size_t, std::size_t>{0x24, lump_table},
                            std::pair<std::size_t, std::size_t>{reserved, header_size}})
        for (auto at = from; at < to; ++at)
            if (bytes[at])
            {
                db.notes.push_back("Header byte " + std::to_string(at) + " is not zero");
                break;
            }

    for (std::size_t i = 0; i < db.lumps.size(); ++i)
    {
        auto &lump = db.lumps[i];
        lump = {get<std::uint64_t>(bytes, lump_table + i * 16), get<std::uint64_t>(bytes, lump_table + i * 16 + 8)};
        if (!lump.offset)
        {
            if (lump.count)
                bad("lump " + f.names[i] + " has " + std::to_string(lump.count) + " entries but no offset");
            continue;
        }
        const auto size = f.sizes[i];
        if (lump.offset < header_size || lump.offset > bytes.size() || lump.count > (bytes.size() - lump.offset) / size)
            bad("lump " + f.names[i] + " (offset " + std::to_string(lump.offset) + ", " + std::to_string(lump.count) +
                " entries) leaves the " + std::to_string(bytes.size()) + "-byte file");
    }

    const auto &names = db.lumps[Names];
    if (names.count)
        db.names.assign(reinterpret_cast<const char *>(bytes.data() + names.offset),
                        static_cast<std::size_t>(names.count));
    auto name_at = [&](std::uint32_t offset, const std::string &owner) {
        if (offset >= db.names.size())
            bad(owner + " has name offset " + std::to_string(offset) + ", past the " + std::to_string(db.names.size()) +
                "-byte name lump");
        const auto end = db.names.find('\0', offset);
        if (end == std::string::npos)
            bad(owner + " has a name without a terminator");
        return db.names.substr(offset, end - offset);
    };
    for (std::uint64_t i = 0; i < db.lumps[Vtfs].count; ++i)
    {
        db.vtfs.push_back(get<std::uint32_t>(bytes, db.lumps[Vtfs].offset + i * 4));
        (void)name_at(db.vtfs.back(), "texture " + std::to_string(i));
    }
    for (std::uint64_t i = 0; i < db.lumps[Vmts].count; ++i)
    {
        db.vmts.push_back(get<std::uint16_t>(bytes, db.lumps[Vmts].offset + i * 2));
        if (db.vmts.back() >= db.vtfs.size())
            bad("material texture " + std::to_string(i) + " points to texture " + std::to_string(db.vmts.back()) +
                " of " + std::to_string(db.vtfs.size()));
    }
    for (std::uint64_t i = 0; i < db.lumps[Materials].count; ++i)
    {
        const auto at = db.lumps[Materials].offset + i * f.sizes[Materials];
        StreamDbMaterial m{get<std::uint32_t>(bytes, at), get<std::uint32_t>(bytes, at + 4),
                           get<std::uint64_t>(bytes, at + 8), get<std::uint32_t>(bytes, at + 16),
                           get<std::uint32_t>(bytes, at + 20), {}};
        const auto owner = "material " + std::to_string(i);
        m.name = name_at(m.name_offset, owner);
        if (!m.guid && (m.vmt >= db.vmts.size() || m.vtf >= db.vtfs.size()))
            db.notes.push_back(owner + " has no GUID and texture indices outside their lumps");
        db.materials.push_back(std::move(m));
    }
    const auto allowed = std::uint64_t{1} << db.version.material_bits;
    if (db.materials.size() > allowed)
        bad(std::to_string(db.materials.size()) + " materials do not fit the " +
            std::to_string(db.version.material_bits) + "-bit material field (" + std::to_string(allowed) + ")");

    const auto wide = pages_along(db, 0), high = pages_along(db, 1);
    const auto &pages = db.lumps[Pages], &data = db.lumps[PageData];
    // Division form: the product of two 32-bit lengths can be larger than any count in the file.
    if (wide && high ? pages.count % wide || pages.count / wide != high : pages.count != 0)
        bad("the file has " + std::to_string(pages.count) + " pages, but its grid needs " + std::to_string(wide) +
            " x " + std::to_string(high));
    std::uint64_t off_grid = 0;
    for (std::uint64_t i = 0; i < pages.count; ++i)
    {
        const auto at = pages.offset + i * f.sizes[Pages];
        StreamDbPage page;
        page.data_offset = get<std::uint64_t>(bytes, at);
        page.data_size = get<std::int32_t>(bytes, at + 8);
        page.coverage_scale = get<float>(bytes, at + 12);
        page.mins = {get<std::int16_t>(bytes, at + 16), get<std::int16_t>(bytes, at + 18)};
        page.maxs = {get<std::int16_t>(bytes, at + 20), get<std::int16_t>(bytes, at + 22)};
        const auto owner = "page " + std::to_string(i);
        if (page.data_size < 0 || page.data_offset > data.count ||
            std::uint64_t(page.data_size) > data.count - page.data_offset)
            bad(owner + " (offset " + std::to_string(page.data_offset) + ", " + std::to_string(page.data_size) +
                " bytes) leaves the " + std::to_string(data.count) + "-byte page data");
        if (!std::isfinite(page.coverage_scale) || page.mins[0] > page.maxs[0] || page.mins[1] > page.maxs[1])
            bad(owner + " has an invalid coverage scale or bounds");
        for (std::size_t axis = 0; axis < 2; ++axis)
        {
            const auto [from, to] = page_range(db, axis, axis ? i / wide : i % wide);
            if (page.mins[axis] != from || page.maxs[axis] != to)
            {
                ++off_grid;
                break;
            }
        }
        const auto cells = std::uint64_t(page.maxs[0] - page.mins[0]) * std::uint64_t(page.maxs[1] - page.mins[1]);
        const auto block = bytes.subspan(static_cast<std::size_t>(data.offset + page.data_offset),
                                         static_cast<std::size_t>(page.data_size));
        if (cells > block.size() / 2)
            bad(owner + " has " + std::to_string(cells) + " cells, more than its " + std::to_string(block.size()) +
                " bytes hold");
        page.cell_counts.reserve(static_cast<std::size_t>(cells));
        page.words.reserve((block.size() - static_cast<std::size_t>(cells) * 2) / 4);
        std::size_t cursor = 0;
        for (std::uint64_t cell = 0; cell < cells; ++cell)
        {
            const auto cell_owner = owner + " cell " + std::to_string(cell);
            if (block.size() - cursor < 2)
                bad(cell_owner + " starts past the end of its page");
            const auto count = get<std::uint16_t>(block, cursor);
            cursor += 2;
            if (count > (block.size() - cursor) / 4)
                bad(cell_owner + " has " + std::to_string(count) + " words, but its page has " +
                    std::to_string(block.size() - cursor) + " bytes left");
            for (std::size_t word = 0; word < count; ++word, cursor += 4)
            {
                const auto value = get<std::uint32_t>(block, cursor);
                const auto material = decode_streamdb_word(db.version, value).material;
                if (material >= db.materials.size())
                    bad(cell_owner + " names material " + std::to_string(material) + " of " +
                        std::to_string(db.materials.size()));
                page.words.push_back(value);
            }
            page.cell_counts.push_back(count);
        }
        if (cursor != block.size())
            bad(owner + " has " + std::to_string(block.size() - cursor) + " bytes after its last cell");
        db.pages.push_back(std::move(page));
    }
    if (off_grid)
        db.notes.push_back(std::to_string(off_grid) + " pages have bounds that differ from the page grid");
    return db;
}

std::string map_streamdb_json(const StreamDb &db)
{
    const auto &f = format();
    std::ostringstream s;
    auto pair = [](auto a, auto b) { return "[" + number(a) + "," + number(b) + "]"; };
    s << "{\n  \"schema\":\"rut-streamdb-inspect-v1\",\n  \"version\":\"" << f.major << '.' << db.version.minor
      << "\",\n  \"game\":" << json_string(db.version.game) << ",\n  \"mins\":" << pair(db.mins[0], db.mins[1])
      << ",\n  \"length\":" << pair(db.length[0], db.length[1]) << ",\n  \"stride\":" << db.stride
      << ",\n  \"scale\":" << pair(db.scale[0], db.scale[1]) << ",\n  \"lumps\":[";
    for (std::size_t i = 0; i < db.lumps.size(); ++i)
        s << (i ? "," : "") << "\n    {\"name\":" << json_string(f.names[i]) << ",\"offset\":" << db.lumps[i].offset
          << ",\"count\":" << db.lumps[i].count << '}';
    s << "\n  ],\n  \"materials\":[";
    for (std::size_t i = 0; i < db.materials.size(); ++i)
    {
        const auto &m = db.materials[i];
        s << (i ? "," : "") << "\n    {\"name\":" << json_string(m.name) << ",\"guid\":\"0x" << std::hex << m.guid
          << std::dec << "\",\"unknown\":" << m.unknown;
        if (!m.guid)
            s << ",\"vmt\":" << m.vmt << ",\"vtf\":" << m.vtf;
        s << '}';
    }
    std::uint64_t words = 0, empty = 0, cells = 0, unused = 0;
    std::vector<std::uint64_t> last_cell(db.materials.size());
    for (const auto &page : db.pages)
    {
        words += page.words.size();
        empty += page.words.empty();
        std::size_t word = 0;
        for (const auto count : page.cell_counts)
        {
            ++cells;
            for (std::size_t end = word + count; word < end; ++word)
                unused += std::exchange(last_cell[decode_streamdb_word(db.version, page.words[word]).material],
                                        cells) == cells;
        }
    }
    s << "\n  ],\n  \"pages\":" << db.pages.size() << ",\n  \"empty_pages\":" << empty
      << ",\n  \"cells\":" << cells << ",\n  \"coverage_words\":" << words
      << ",\n  \"words_the_engine_skips\":" << unused << ",\n  \"unconfirmed\":[";
    for (std::size_t i = 0; i < f.unconfirmed.size(); ++i)
        s << (i ? "," : "") << json_string(f.unconfirmed[i]);
    s << "],\n  \"notes\":[";
    for (std::size_t i = 0; i < db.notes.size(); ++i)
        s << (i ? "," : "") << json_string(db.notes[i]);
    s << "]\n}\n";
    return s.str();
}

int run_map_streamdb_cli(const std::vector<std::string> &args)
{
    if (args.size() != 2 || args[0] != "map-streamdb-inspect")
        throw Error("Expected map-streamdb-inspect FILE");
    const auto bytes = read_file(path_utf8(args[1]));
    const auto db = read_map_streamdb(bytes);
    std::cout << map_streamdb_json(db);
    return 0;
}
}
