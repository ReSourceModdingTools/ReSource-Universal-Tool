#include "formats/auxiliary.hpp"
#include "formats/native_blocks.hpp"
#include "formats/ui_image_profiles.hpp"
#include "formats/ui_preview.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <sstream>
#include <set>
namespace rsr
{
namespace
{
using U = uint64_t;
struct Reader
{
    const Package &p;
    View v;
    // Overlapping string references can decode the same pool many times; decoded text is
    // bounded by the physical memory available when the reader starts.
    U text_bytes = 0, text_budget = available_physical_memory();
    mutable std::vector<Range> extents;
    std::shared_ptr<const std::vector<U>> pointers;
    explicit Reader(const Package &package) : p(package), v(p.view()), pointers(relocation_table(package)) {}
    // Whether the game sets this pointer. The bytes of an empty one read as page 0 offset 0.
    bool has(U at) const { return v.u32(at) != UINT32_MAX && std::ranges::binary_search(*pointers, at); }
    Range extent(U at, U count) const
    {
        for (auto &s : p.segments)
            if (at >= s.file_offset && at - s.file_offset <= s.size && count <= s.size - (at - s.file_offset))
            {
                v.require(at, count);
                return {at, count};
            }
        throw Error("Auxiliary range exceeds declared page");
    }
    Range ptr(U at, U count) const
    {
        if (!has(at))
        {
            if (count)
                throw Error("Auxiliary table has entries but no pointer");
            return {};
        }
        auto page = v.u32(at), off = v.u32(at + 4);
        if (page >= p.segments.size())
            throw Error("Auxiliary PagePtr index out of range");
        auto &s = p.segments[page];
        if (off > s.size || count > s.size - off)
            throw Error("Auxiliary PagePtr extent exceeds page");
        v.require(s.file_offset + off, count);
        if (count)
            extents.push_back({s.file_offset + off, count});
        return {s.file_offset + off, count};
    }
    Range tail(U record) const
    {
        if (!has(record))
            return {};
        auto start = ptr(record, 0);
        auto page = v.u32(record);
        return {start.offset, p.segments[page].size - v.u32(record + 4)};
    }
    void charge(U n)
    {
        if (n > text_budget - std::min(text_bytes, text_budget))
            throw Error("Auxiliary decoded text exceeds available memory");
        text_bytes += n;
    }
    std::string cstr_at(U at)
    {
        auto r = extent(at, 1);
        U max = 0;
        for (auto &s : p.segments)
            if (at >= s.file_offset && at < s.file_offset + s.size)
            {
                max = s.file_offset + s.size - at;
                break;
            }
        auto value = v.cstring(r.offset, size_t(max)); // bounded by the owning page
        charge(value.size());
        return value;
    }
    std::string str(U at) { return has(at) ? cstr_at(ptr(at, 1).offset) : std::string{}; }
    std::string real_metadata(U at)
    {
        auto bits = v.u32(at);
        if (!std::isfinite(std::bit_cast<float>(bits)))
            return "nonfinite:0x" + hex64(bits).substr(8);
        return real(at);
    }
    std::string real(U at)
    {
        float f = std::bit_cast<float>(v.u32(at));
        if (!std::isfinite(f))
            throw Error("Auxiliary coordinate is nonfinite");
        std::ostringstream out;
        out.precision(9);
        out << f;
        return out.str();
    }
};
void utf8(std::string &out, uint32_t cp)
{
    if (cp <= 0x7f)
        out += char(cp);
    else if (cp <= 0x7ff)
    {
        out += char(0xc0 | (cp >> 6));
        out += char(0x80 | (cp & 63));
    }
    else if (cp <= 0xffff)
    {
        out += char(0xe0 | (cp >> 12));
        out += char(0x80 | ((cp >> 6) & 63));
        out += char(0x80 | (cp & 63));
    }
    else
    {
        out += char(0xf0 | (cp >> 18));
        out += char(0x80 | ((cp >> 12) & 63));
        out += char(0x80 | ((cp >> 6) & 63));
        out += char(0x80 | (cp & 63));
    }
}
std::string utf16(Reader &r, U at, U units)
{
    std::string out;
    for (U i = 0; i < units; ++i)
    {
        auto cp = r.v.u16(at + i * 2);
        if (!cp)
        {
            r.charge(out.size());
            return out;
        }
        if (cp >= 0xd800 && cp <= 0xdbff)
        {
            if (++i >= units)
                throw Error("LOCL truncated UTF16 surrogate");
            auto low = r.v.u16(at + i * 2);
            if (low < 0xdc00 || low > 0xdfff)
                throw Error("LOCL invalid UTF16 surrogate pair");
            utf8(out, 0x10000 + ((uint32_t(cp) - 0xd800) << 10) + (low - 0xdc00));
        }
        else
        {
            if (cp >= 0xdc00 && cp <= 0xdfff)
                throw Error("LOCL unpaired UTF16 surrogate");
            utf8(out, cp);
        }
    }
    throw Error("LOCL string lacks terminator within declared pool");
}
std::string kv(std::string_view s)
{
    std::string out = "\"";
    for (char c : s)
        switch (c)
        {
        case '\\':
            out += "\\\\";
            break;
        case '"':
            out += "\\\"";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            out += c;
        }
    return out + '"';
}
std::string csv(std::string_view s)
{
    std::string out = "\"";
    for (char c : s)
    {
        if (c == '"')
            out += '"';
        out += c;
    }
    return out + '"';
}
std::string table_json(const AuxiliaryDocument &d, U guid)
{
    std::string out = "{\"type\":" + json_string(d.type) + ",\"guid\":" + json_string("0x" + hex64(guid)) + ",\"name\":" + json_string(d.name) + ",\"columns\":[";
    for (size_t i = 0; i < d.columns.size(); ++i)
    {
        if (i)
            out += ',';
        out += json_string(d.columns[i]);
    }
    out += "],\"rows\":[";
    for (size_t i = 0; i < d.rows.size(); ++i)
    {
        if (i)
            out += ',';
        out += '[';
        for (size_t j = 0; j < d.rows[i].size(); ++j)
        {
            if (j)
                out += ',';
            out += json_string(d.rows[i][j]);
        }
        out += ']';
    }
    out += "],\"dependencies\":[";
    for (size_t i = 0; i < d.dependencies.size(); ++i)
    {
        if (i)
            out += ',';
        out += json_string(hex64(d.dependencies[i]));
    }
    out += "]";
    if (d.type == "uimg")
    {
        out += ",\"slice_descriptors\":[";
        for (size_t i = 0; i < d.atlas_slices.size(); ++i)
        {
            if (i)
                out += ',';
            out += '[';
            for (size_t j = 0; j < d.atlas_slices[i].size(); ++j)
            {
                if (j)
                    out += ',';
                out += d.atlas_slices[i][j];
            }
            out += ']';
        }
        out += ']';
    }
    return out + "}\n";
}
void add(ExportResult &out, std::string path, std::string_view text)
{
    out.files.push_back({std::move(path), Bytes(text.begin(), text.end())});
}
}
AuxiliaryDocument inspect_auxiliary(const Package &p, const Asset &a)
{
    if (p.format != "rpak")
        throw Error("Auxiliary assets require RPAK pages");
    Reader r(p);
    r.extent(a.header.offset, a.header.size);
    auto h = a.header.offset;
    auto v = r.v;
    AuxiliaryDocument d;
    d.type = a.type;
    d.name = "0x" + hex64(a.guid);
    if (a.type == "locl")
    {
        if (a.header.size != 56)
            throw Error("LOCL requires header56");
        if (auto name = r.str(h); !name.empty())
            d.name = std::move(name);
        U units = v.u32(h + 8), count = v.u64(h + 16);
        if (count > v.size() / 16)
            throw Error("LOCL entry count exceeds the file");
        auto entries = r.ptr(h + 24, count * 16), strings = r.ptr(h + 32, units * 2);
        d.columns = {"hash", "text"};
        std::set<U> keys;
        for (U i = 0; i < count; ++i)
        {
            U at = entries.offset + i * 16, id = v.u64(at), index = v.u32(at + 8);
            if (index >= units)
                throw Error("LOCL string index exceeds UTF16 pool");
            if (!keys.insert(id).second)
                throw Error("LOCL duplicate key hash");
            d.rows.push_back({hex64(id), utf16(r, strings.offset + index * 2, units - index)});
        }
        d.text = kv(d.name) + "\n{\n";
        for (auto &row : d.rows)
            d.text += "\t" + kv(row[0]) + " " + kv(row[1]) + "\n";
        d.text += "}\n";
    }
    else if (a.type == "subt")
    {
        if (a.version != 0 || a.header.size != 24)
            throw Error("SUBT requires version0/header24");
        U count = v.u32(h + 4);
        auto entries = r.ptr(h + 8, count * 8), strings = r.tail(h + 16);
        // The asset has no name of its own. The package's name serves while it is the only one in there.
        d.name = path_text(p.path.stem());
        const auto same = std::count_if(p.assets.begin(), p.assets.end(), [&](auto &other) { return other.type == a.type; });
        if (d.name.empty() || same > 1)
            d.name += (d.name.empty() ? "0x" : "_0x") + hex64(a.guid);
        d.columns = {"hash", "subtitle"};
        for (U i = 0; i < count; ++i)
        {
            U at = entries.offset + i * 8, id = v.u32(at), offset = v.u32(at + 4);
            if (!id)
                continue;
            if (offset >= strings.size)
                throw Error("SUBT string offset exceeds declared page pool");
            d.rows.push_back({hex64(id).substr(8), r.cstr_at(strings.offset + offset)});
        }
        for (auto &row : d.rows)
            d.text += row[1] + "\n";
    }
    else if (a.type == "rtk" || a.type == "rtk ")
    {
        if (a.version != 2 || (a.header.size != 32 && a.header.size != 40 && a.header.size != 48))
            throw Error("RTK requires v2 header32/40/48");
        if (auto name = r.str(h); !name.empty())
            d.name = std::move(name);
        auto full = r.str(h + 8);
        U size_offset = a.header.size == 32 ? 16 : 24, pointer_offset = a.header.size - 8;
        U count = v.u32(h + size_offset);
        auto data = r.ptr(h + pointer_offset, count);
        auto bytes = v.slice(data.offset, data.size).bytes;
        d.script_bytes.assign(bytes.begin(), bytes.end());
        d.text.assign(bytes.begin(), bytes.end());
        if (!d.text.empty() && !d.text.back())
            d.text.pop_back();
        if (d.text.find('\0') != std::string::npos)
            throw Error("RTK script has embedded NUL");
        d.columns = {"element", "script_path"};
        d.rows = {{d.name, full}};
    }
    else if (a.type == "uimg")
    {
        if ((a.version != 10 && a.version != 11) || a.header.size != 64)
            throw Error("UIMG requires v10/11 header64");
        U count = v.u16(h + 12), slice_count = v.u16(h + 14);
        if (slice_count)
        {
            auto slices = r.ptr(h + 32, slice_count * 32);
            for (U i = 0; i < slice_count; ++i)
            {
                std::vector<std::string> record;
                for (unsigned j = 0; j < 8; ++j)
                    record.push_back(r.real(slices.offset + i * 32 + j * 4));
                d.atlas_slices.push_back(std::move(record));
            }
        }
        const bool have_offsets = r.has(h + 16), have_dimensions = r.has(h + 24);
        Range offsets{}, dimensions{};
        if (have_offsets)
            offsets = r.ptr(h + 16, count * 32);
        if (have_dimensions)
            dimensions = r.ptr(h + 24, count * 4);
        auto hashes = r.ptr(h + 40, count * (a.version == 10 ? 8 : 12));
        bool named = r.has(h + 48);
        Range names{};
        if (named)
            names = r.tail(h + 48);
        r.extent(a.data.offset, count * 16);
        d.dependencies.push_back(v.u64(h + 56));
        d.columns = {"hash",
                     "name",
                     "width",
                     "height",
                     "u",
                     "v",
                     "size_u",
                     "size_v",
                     "crop_left",
                     "crop_top",
                     "anchor_end_x",
                     "anchor_end_y",
                     "anchor_start_x",
                     "anchor_start_y",
                     "ratio_x",
                     "ratio_y",
                     "flags"};
        for (U i = 0; i < count; ++i)
        {
            auto hash_at = hashes.offset + i * (a.version == 10 ? 8 : 12);
            U nameoffset = a.version == 10 ? v.u16(hash_at + 6) : v.u32(hash_at + 4);
            if (named && nameoffset >= names.size)
                throw Error("UIMG name offset exceeds declared page pool");
            std::vector<std::string> row = {
                hex64(v.u32(hash_at)).substr(8), named ? r.cstr_at(names.offset + nameoffset) : std::string{},
                have_dimensions ? std::to_string(v.u16(dimensions.offset + i * 4)) : std::string{},
                have_dimensions ? std::to_string(v.u16(dimensions.offset + i * 4 + 2)) : std::string{}};
            for (unsigned j = 0; j < 4; ++j)
                row.push_back(r.real_metadata(a.data.offset + i * 16 + j * 4));
            for (unsigned j = 0; j < 8; ++j)
                row.push_back(have_offsets ? r.real_metadata(offsets.offset + i * 32 + j * 4) : std::string{});
            row.push_back(a.version == 10 ? std::to_string(v.u8(hash_at + 4)) : "0");
            d.rows.push_back(std::move(row));
        }
    }
    else if (a.type == "uiia")
    {
        const auto profile = inspect_ui_image_profile(p, a);
        if (!profile.blocker.empty())
            throw Error(profile.blocker);
        d.name = profile.name;
        d.columns = {"field", "value"};
        d.rows = {{"width", std::to_string(profile.width)},          {"height", std::to_string(profile.height)},
                  {"tile_columns", std::to_string(profile.tiles_x)}, {"tile_rows", std::to_string(profile.tiles_y)},
                  {"codec", profile.codec == 71 ? "BC1" : "BC7"},    {"quality", "inline low"}};
    }
    else if (a.type == "font")
    {
        if ((a.version != 7 && a.version != 10) || (a.header.size != 40 && a.header.size != 96))
            throw Error("FONT supports v7/10 header40 container or header96 descriptor");
        d.columns = {"font",   "unicode", "character", "glyph", "proportion", "base_x",
                     "base_y", "min_x",   "min_y",     "max_x", "max_y",      "font_index"};
        auto read_font = [&](U base, unsigned font_index) {
            auto fontname = r.str(base);
            U count = v.u32(base + 24), proportions = v.u16(base + 10), chunks = v.u16(base + 14);

            auto glyphs = r.ptr(base + 80, count * 32);
            r.ptr(base + 72, proportions * 8);
            std::vector<std::vector<uint32_t>> characters(static_cast<size_t>(count));
            if (chunks)
            {
                auto lookup = r.ptr(base + 48, chunks * 2);
                U tables = 0;
                for (U i = 0; i < chunks; ++i)
                    tables = std::max<U>(tables, U(v.u16(lookup.offset + i * 2)) + 1);
                auto indices = r.ptr(base + 56, tables * 2), masks = r.ptr(base + 64, tables * 8);
                auto first = std::bit_cast<int32_t>(v.u32(base + 20));
                for (U chunk = 0; chunk < chunks; ++chunk)
                {
                    U code = v.u16(lookup.offset + chunk * 2), mask = v.u64(masks.offset + code * 8),
                      position = v.u16(indices.offset + code * 2);
                    while (mask)
                    {
                        unsigned bit = std::countr_zero(mask);
                        int64_t cp = int64_t(first) + int64_t(chunk * 64 + bit);
                        if (position >= count || cp < 0 || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
                            throw Error("FONT Unicode/glyph mapping out of range");
                        characters[size_t(position++)].push_back(uint32_t(cp));
                        mask &= mask - 1;
                    }
                }
            }
            for (U i = 0; i < count; ++i)
            {
                U at = glyphs.offset + i * 32;
                auto proportion = v.u8(at + 7);
                if (proportion >= proportions)
                    throw Error("FONT glyph proportion index out of range");
                auto add_row = [&](std::string cp, std::string character) {
                    std::vector<std::string> row = {fontname, std::move(cp), std::move(character), std::to_string(i),
                                                    std::to_string(proportion)};
                    for (unsigned j = 0; j < 6; ++j)
                        row.push_back(r.real(at + 8 + j * 4));
                    row.push_back(std::to_string(font_index));
                    d.rows.push_back(std::move(row));
                };
                if (characters[size_t(i)].empty())
                    add_row({}, {});
                else
                    for (auto cp : characters[size_t(i)])
                    {
                        std::string character;
                        utf8(character, cp);
                        add_row(std::to_string(cp), character);
                    }
            }
            return fontname;
        };
        if (a.header.size == 40)
        {
            U fonts = v.u16(h);
            if (!fonts)
                throw Error("FONT container declares no fonts");
            auto descriptors = r.ptr(h + 16, fonts * 96);
            d.dependencies.push_back(v.u64(h + 32));
            for (U i = 0; i < fonts; ++i)
                read_font(descriptors.offset + i * 96, unsigned(i));
        }
        else if (auto name = read_font(h, 0); !name.empty())
            d.name = std::move(name);
    }
    else
        throw Error("Auxiliary asset family/profile is not implemented");
    d.json = table_json(d, a.guid);
    d.extents = std::move(r.extents);
    return d;
}
std::string auxiliary_blocker(const Package &p, const Asset &a)
{
    try
    {
        inspect_auxiliary(p, a);
        return {};
    }
    catch (const std::exception &e)
    {
        return e.what();
    }
}
// The font as the engine reads it, for RePackage: header and data blocks, their pointers and the atlas GUID.
std::string native_font_json(const Package &p, const Asset &a, const AuxiliaryDocument &d, const std::string &atlas_file)
{
    constexpr U atlas_field = 32;
    const auto native = native_blocks(p, a, d.extents);
    const auto v = p.view();
    for (const auto &reference : native.references)
        if (reference.block || reference.offset != atlas_field)
            throw Error("FONT holds an asset reference other than its atlas");
    std::string out = "{\"schema\":\"resource-font-native-v1\",\"_type\":\"font\",\"version\":" + std::to_string(a.version) +
                      ",\"guid\":" + json_string("0x" + hex64(a.guid)) +
                      ",\"atlas\":" + json_string("0x" + hex64(v.u64(a.header.offset + atlas_field)));
    if (!atlas_file.empty())
        out += ",\"atlasFile\":" + json_string(atlas_file);
    out += ",\"blocks\":[";
    constexpr char digits[] = "0123456789abcdef";
    for (std::size_t i = 0; i < native.blocks.size(); ++i)
    {
        const auto &block = native.blocks[i];
        out += std::string(i ? "," : "") + "{\"flags\":" + std::to_string(block.flags) +
               ",\"alignment\":" + std::to_string(block.alignment) + ",\"hex\":\"";
        for (const auto byte : v.slice(block.source.offset, block.source.size).bytes)
        {
            out += digits[byte >> 4];
            out += digits[byte & 15];
        }
        out += "\"}";
    }
    out += "],\"relocations\":[";
    for (std::size_t i = 0; i < native.links.size(); ++i)
    {
        const auto &link = native.links[i];
        out += std::string(i ? "," : "") + "{\"sourceBlock\":" + std::to_string(link.source_block) +
               ",\"sourceOffset\":" + std::to_string(link.source_offset) +
               ",\"targetBlock\":" + std::to_string(link.target_block) +
               ",\"targetOffset\":" + std::to_string(link.target_offset) + "}";
    }
    return out + "]}\n";
}
ExportResult export_auxiliary(const Package &p, const Asset &a)
{
    if (a.type == "uiia")
        return export_ui_image(p, a);
    auto d = inspect_auxiliary(p, a);
    ExportResult out;
    std::string name = path_text(checked_relative(d.name));
    for (auto extension : {".locl", ".subt", ".rtk", ".font", ".uimg"})
        if (name.ends_with(extension))
        {
            name.resize(name.size() - std::string_view(extension).size());
            break;
        }
    auto stem = a.type + "/" + name;
    if (a.type == "locl")
        add(out, stem + ".locl", d.text);
    else if (a.type == "subt")
    {
        add(out, stem + ".txt", d.text);
        std::string text = "\"hash\",\"subtitle\"\r\n";
        for (auto &row : d.rows)
            text += csv(row[0]) + "," + csv(row[1]) + "\r\n";
        add(out, stem + ".csv", text);
    }
    else if (a.type == "rtk" || a.type == "rtk ")
        out.files.push_back({stem + ".rtk", d.script_bytes});
    add(out, stem + ".json", d.json);
    if ((a.type == "uimg" || a.type == "font") && !d.dependencies.empty() && d.dependencies[0])
    {
        const Asset *texture = nullptr;
        for (auto &item : p.assets)
            if (item.guid == d.dependencies[0])
            {
                if (texture)
                    throw Error("Auxiliary atlas GUID ambiguous");
                texture = &item;
            }
        if (texture && texture->type == "txtr")
        {
            auto atlas = export_rpak_texture(p, *texture);
            // one atlas file keeps the plain name; several get their index so no export overwrites another
            for (size_t i = 0; i < atlas.files.size(); ++i)
                out.files.push_back({stem + (atlas.files.size() > 1 ? ".atlas" + std::to_string(i) : ".atlas") +
                                         ".dds",
                                     std::move(atlas.files[i].bytes)});
        }
        else
            out.warnings.push_back(
                "Auxiliary atlas texture is not present in this package; decoded image/UV table exported");
    }
    if (a.type == "font" && a.header.size == 40)
    {
        if (a.version == 7)
        {
            std::string atlas;
            for (const auto &file : out.files)
                if (file.path == stem + ".atlas.dds")
                    atlas = file.path.substr(file.path.rfind('/') + 1);
            add(out, stem + ".native.json", native_font_json(p, a, d, atlas));
        }
        auto glyphs = export_ui(p, a);
        for (auto &file : glyphs.files)
            out.files.push_back(std::move(file));
    }
    return out;
}
}
