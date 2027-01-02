#include "formats/ui_preview.hpp"
#include "formats/native_blocks.hpp"
#include "formats/ui_image_profiles.hpp"
#include <charconv>
#include <algorithm>
#include <bit>
#include <cmath>
#include <map>
#include <sstream>
#include <set>

// Original UI reader from declarative catalog108 and original S3 package bytes.
// Binary-format research: r-ex/rexx and rika. No RSX UI implementation is reused.
namespace rsr
{
namespace
{
using U = std::uint64_t;
[[noreturn]] void bad(std::string_view why)
{
    throw Error("UI preview: " + std::string(why));
}
struct Reader
{
    const Package &p;
    View v;
    explicit Reader(const Package &package) : p(package), v(package.view()) {}
    Range at(U where, U bytes) const
    {
        for (const auto &page : p.segments)
            if (where >= page.file_offset && where - page.file_offset <= page.size &&
                bytes <= page.size - (where - page.file_offset))
            {
                v.require(where, bytes);
                return {where, bytes};
            }
        bad("data exceeds owning page");
    }
    Range ptr(U field, U bytes) const
    {
        const auto page = v.u32(field), offset = v.u32(field + 4);
        if (page >= p.segments.size())
            bad("page pointer index out of range");
        const auto &segment = p.segments[page];
        if (offset > segment.size || bytes > segment.size - offset)
            bad("page pointer extent exceeds page");
        v.require(segment.file_offset + offset, bytes);
        return {segment.file_offset + offset, bytes};
    }
    bool present(U field) const { return v.u32(field) != UINT32_MAX && v.u64(field) != 0; }
    std::string string_at(U where) const
    {
        for (const auto &page : p.segments)
            if (where >= page.file_offset && where < page.file_offset + page.size)
                return v.cstring(where, static_cast<std::size_t>(page.file_offset + page.size -
                                                                 where) /* bounded by the page that holds it */);
        bad("string lies outside page");
    }
    std::string string(U field) const { return present(field) ? string_at(ptr(field, 1).offset) : std::string{}; }
    float f32(U at) const
    {
        const auto f = std::bit_cast<float>(v.u32(at));
        if (!std::isfinite(f))
            bad("nonfinite coordinate/value");
        return f;
    }
};
std::string label(std::uint32_t hash)
{
    return "0x" + hex64(hash).substr(8);
}
const char *type_name(unsigned type)
{
    constexpr const char *types[] = {"none",   "string",    "asset",       "bool",      "int",       "float",
                                     "float2", "float3",    "color_alpha", "game_time", "wall_time", "ui_handle",
                                     "image",  "font_face", "font_hash",   "array"};
    return type < 16 ? types[type] : "unknown";
}
std::string number(float f)
{
    char out[32];
    return {out, std::to_chars(out, std::end(out), f, std::chars_format::general, 9).ptr};
}
std::string value_json(const UiArgumentValue &value)
{
    if (std::holds_alternative<std::monostate>(value))
        return "null";
    if (auto p = std::get_if<bool>(&value))
        return *p ? "true" : "false";
    if (auto p = std::get_if<std::int32_t>(&value))
        return std::to_string(*p);
    if (auto p = std::get_if<float>(&value))
        return number(*p);
    if (auto p = std::get_if<std::int64_t>(&value))
        return std::to_string(*p);
    if (auto p = std::get_if<std::uint64_t>(&value))
        return json_string("0x" + hex64(*p));
    if (auto p = std::get_if<std::string>(&value))
        return json_string(*p);
    const auto &v = std::get<std::array<float, 4>>(value);
    return "[" + number(v[0]) + "," + number(v[1]) + "," + number(v[2]) + "," + number(v[3]) + "]";
}
}
UiPreview preview_ui(const Package &p, const Asset &asset)
{
    if (p.format != "rpak" || asset.index >= p.assets.size() || p.assets[asset.index].guid != asset.guid)
        bad("asset does not belong to RPAK");
    Reader r(p);
    const auto v = r.v;
    const auto h = asset.header.offset;
    r.at(h, asset.header.size);
    UiPreview result;
    result.type = asset.type;
    result.name = asset.name.empty() ? asset.type + "/0x" + hex64(asset.guid) : asset.name;
    if (asset.type == "font")
        return preview_font_atlas(p, asset);
    if (asset.type == "uimg")
    {
        if ((asset.version != 10 && asset.version != 11) || asset.header.size != 64)
            bad("requires UIMG v10/11/header64");
        result.width = float(v.u16(h + 8));
        result.height = float(v.u16(h + 10));
        if (!result.width || !result.height)
            bad("atlas dimensions are zero");
        const U count = v.u16(h + 12);
        if (!count)
            return result;
        const auto uv = r.at(asset.data.offset, count * 16);
        const auto hashes = r.ptr(h + 40, count * (asset.version == 10 ? 8 : 12));
        const bool names = r.present(h + 48), dims = r.present(h + 24);
        Range dimensions{};
        if (dims)
            dimensions = r.ptr(h + 24, count * 4);
        const auto names_base = names ? r.ptr(h + 48, 1).offset : 0;
        const U slice_count = v.u16(h + 14);
        Range slices{};
        if (slice_count && slice_count <= count && r.present(h + 32))
        {
            try
            {
                slices = r.ptr(h + 32, slice_count * 32);
            }
            catch (const Error &)
            {
            }
        }
        const auto texture = v.u64(h + 56);
        if (!texture)
            bad("atlas texture GUID is absent");
        result.image_gallery = true;
        result.images.reserve(static_cast<std::size_t>(count));
        for (U i = 0; i < count; ++i)
        {
            const auto at = uv.offset + i * 16, hash_at = hashes.offset + i * (asset.version == 10 ? 8 : 12);
            UiQuad q;
            q.texture_guid = texture;
            q.hash = v.u32(hash_at);
            q.name = label(q.hash);
            if (names)
            {
                const U name_offset = asset.version == 10 ? v.u16(hash_at + 6) : v.u32(hash_at + 4);
                q.name = r.string_at(names_base + name_offset);
            }
            try
            {
                q.uv0 = {r.f32(at), r.f32(at + 4)};
                const std::array<float, 2> extent{r.f32(at + 8), r.f32(at + 12)};
                q.uv1 = {q.uv0[0] + extent[0], q.uv0[1] + extent[1]};
                if (extent[0] <= 0 || extent[1] <= 0 || q.uv0[0] < -.01f || q.uv0[1] < -.01f || q.uv1[0] > 1.01f ||
                    q.uv1[1] > 1.01f)
                    q.blocker = "Image UV rectangle exceeds the texture atlas";
                q.size = dims ? std::array<float, 2>{float(v.u16(dimensions.offset + i * 4)),
                                                     float(v.u16(dimensions.offset + i * 4 + 2))}
                              : std::array<float, 2>{extent[0] * result.width, extent[1] * result.height};
                if (q.size[0] <= 0 || q.size[1] <= 0)
                    q.blocker = "Empty image dimensions";
                if (slices.size && i < slice_count)
                {
                    const auto at = slices.offset + i * 32;
                    std::array<float, 8> values{};
                    for (unsigned j = 0; j < values.size(); ++j)
                        values[j] = std::bit_cast<float>(v.u32(at + j * 4));
                    if (std::all_of(values.begin(), values.end(),
                                    [](float x) { return std::isfinite(x) && x >= 0.f; }) &&
                        values[0] + values[2] <= 1.f && values[1] + values[3] <= 1.f && values[4] > 0.f &&
                        values[5] > 0.f)
                        q.slices = values;
                }
            }
            catch (const Error &e)
            {
                q.blocker = e.what();
            }
            result.images.push_back(std::move(q));
        }
        return result;
    }
    if (asset.type == "ui")
    {
        if ((asset.version != 30 && asset.version != 39) || asset.header.size != 104)
            bad("requires classic RUI v30/v39 header104");
        result.name = r.string(h);
        result.width = r.f32(h + 24);
        result.height = r.f32(h + 28);
        if (result.width < 0 || result.height < 0)
            bad("negative UI dimensions");
        const U count = v.u16(h + 64), value_size = v.u16(h + 70);
        const auto args = r.ptr(h + 56, count * 8), values = r.ptr(h + 8, value_size);
        const bool named = r.present(h + 40);
        const auto name_base = named ? r.ptr(h + 40, 1).offset : 0;
        for (U i = 0; i < count; ++i)
        {
            const auto at = args.offset + i * 8;
            UiArgument a;
            a.type = v.u8(at);
            if (!a.type)
                continue;
            a.type_name = type_name(a.type);
            a.value_offset = v.u16(at + 2);
            a.name_hash = v.u16(at + 6);
            a.name = named && a.name_hash ? r.string_at(name_base + v.u16(at + 4)) : label(a.name_hash);
            auto need = [&](U size) {
                if (a.value_offset > value_size || size > value_size - a.value_offset)
                    bad("argument default exceeds value pool");
                return values.offset + a.value_offset;
            };
            try
            {
                switch (a.type)
                {
                case 1:
                case 2:
                case 12:
                    a.value = r.string(need(8));
                    break;
                case 3:
                    a.value = v.u32(need(4)) != 0;
                    break;
                case 4:
                    a.value = std::bit_cast<std::int32_t>(v.u32(need(4)));
                    break;
                case 5:
                case 9:
                    a.value = r.f32(need(4));
                    break;
                case 6:
                case 7:
                case 8: {
                    const unsigned dimensions = a.type == 6 ? 2 : a.type == 7 ? 3 : 4;
                    const auto value = need(dimensions * 4);
                    std::array<float, 4> components{};
                    for (unsigned j = 0; j < dimensions; ++j)
                        components[j] = r.f32(value + j * 4);
                    a.value = components;
                    break;
                }
                case 10:
                    a.value = std::bit_cast<std::int64_t>(v.u64(need(8)));
                    break;
                case 11:
                case 14:
                    a.value = U(v.u32(need(4)));
                    break;
                case 13:
                case 15:
                    a.blocker = "Opaque font/array runtime default is not interpreted";
                    break;
                default:
                    a.blocker = "Unknown argument type";
                    break;
                }
            }
            catch (const Error &e)
            {
                a.blocker = e.what();
            }
            result.arguments.push_back(std::move(a));
        }
        return result;
    }
    if (asset.type == "uiia")
        bad("Tiled UIIA storage profile requires an original matching-version fixture; it is not an animation "
            "container");
    bad("unsupported UI family");
}
std::vector<UiQuad> find_ui_image(std::span<const Package> packages, std::string_view name)
{
    std::vector<UiQuad> found;
    if (name.empty())
        return found;
    for (const auto &p : packages)
        for (const auto &asset : p.assets)
            if (asset.type == "uimg")
            {
                const auto atlas = preview_ui(p, asset);
                for (const auto &image : atlas.images)
                    if (image.name == name)
                        found.push_back(image);
            }
    return found;
}
// The RUIP file RePackage builds a Titanfall 2 RUI from (modules/RePackage/repackage/source/LegacyAssets.cs): counts and
// file offsets in a header of 160 bytes, then the tables with every pointer turned into an offset.
Bytes ruip_file(const Package &p, const Asset &a)
{
    constexpr U header_size = 160, argument_size = 8, cluster_size = 18, style_size = 52, curve_size = 16;
    constexpr std::array<U, 3> job_sizes{18, 42, 26};
    const Reader r(p);
    const auto &v = r.v;
    const U h = a.header.offset;
    const auto links = relocation_table(p);
    const auto linked = [&](U at) { return std::ranges::binary_search(*links, at); };
    const auto table = [&](U field, U bytes) {
        if (!linked(field))
        {
            if (bytes)
                bad("a table has entries but no pointer");
            return Range{};
        }
        return r.ptr(field, bytes);
    };
    // A table without a stored size ends where the next object of its page starts.
    const auto open_table = [&](U field) {
        if (!linked(field))
            return Range{};
        const U begin = r.ptr(field, 0).offset;
        const auto &page = p.segments[v.u32(field)];
        U end = page.file_offset + page.size;
        const auto starts = [&](U at) {
            if (at > begin)
                end = std::min(end, at);
        };
        for (const U link : *links)
            if (v.u32(link) == v.u32(field))
                starts(page.file_offset + v.u32(link + 4));
        for (const auto &asset : p.assets)
            starts(asset.header.offset);
        return Range{begin, end - begin};
    };
    Bytes out(header_size);
    const auto put = [](Bytes &to, U at, U value, unsigned bytes) {
        for (unsigned i = 0; i < bytes; ++i)
            to[static_cast<std::size_t>(at + i)] = static_cast<std::uint8_t>(value >> (8 * i));
    };
    const auto small = [&](U at, U value) {
        if (value > UINT16_MAX)
            bad("a table is larger than a RUIP file can say");
        put(out, at, value, 2);
    };
    const auto place = [&](U field, const Bytes &data) {
        put(out, field, data.empty() ? 0 : out.size(), 8);
        out.insert(out.end(), data.begin(), data.end());
    };
    const auto copied = [&](Range from) {
        const auto bytes = v.slice(from.offset, from.size).bytes;
        return Bytes(bytes.begin(), bytes.end());
    };
    const auto terminated = [](const std::string &value) {
        Bytes bytes(value.begin(), value.end());
        bytes.push_back(0);
        return bytes;
    };
    const U arguments = v.u16(h + 64), curves = v.u16(h + 66), instance = v.u16(h + 68), defaults = v.u16(h + 70),
            styles = v.u16(h + 72), jobs = v.u16(h + 76), clusters = v.u16(h + 78);

    const auto name = terminated(r.string(h));
    const auto argument_table = table(h + 56, arguments * argument_size);
    U names_size = 0;
    if (linked(h + 40))
        for (U i = 0; i < arguments; ++i)
            if (const U at = argument_table.offset + i * argument_size; v.u8(at))
                names_size = std::max(names_size, v.u16(at + 4) + r.string_at(r.ptr(h + 40, 1).offset + v.u16(at + 4)).size() + 1);

    U jobs_size = 0;
    const U first_job = table(h + 88, jobs ? 2 : 0).offset;
    for (U i = 0; i < jobs; ++i)
    {
        const auto kind = v.u16(r.at(first_job + jobs_size, 2).offset);
        if (kind >= job_sizes.size())
            bad("unknown render job");
        jobs_size += job_sizes[kind];
    }

    // The text of a default stands after the defaults, and its pointer holds the offset into the text.
    const auto default_table = table(h + 8, defaults);
    auto values = copied(default_table);
    Bytes texts, fixups;
    std::map<U, U> placed;
    for (auto link = std::ranges::lower_bound(*links, default_table.offset);
         link != links->end() && *link < default_table.offset + defaults; ++link)
    {
        const U field = *link - default_table.offset, target = r.ptr(*link, 1).offset;
        if (field + 8 > defaults)
            bad("a text pointer exceeds the defaults");
        const auto [entry, fresh] = placed.emplace(target, texts.size());
        if (fresh)
        {
            const auto text = terminated(r.string_at(target));
            texts.insert(texts.end(), text.begin(), text.end());
        }
        put(values, field, entry->second, 8);
        fixups.resize(fixups.size() + 2);
        put(fixups, fixups.size() - 2, field, 2);
    }

    // Curves: what each one holds first, then the values of all.
    const auto curve_table = table(h + 96, curves * curve_size);
    Bytes keys(static_cast<std::size_t>(curves * 8)), key_values;
    for (U i = 0; i < curves; ++i)
    {
        const U at = curve_table.offset + i * curve_size, count = v.u32(at), channels = v.u16(at + 4);
        const bool smooth = v.u8(at + 6) != 0;
        put(keys, i * 8, count, 4), put(keys, i * 8 + 4, channels, 2), put(keys, i * 8 + 6, smooth, 2);
        const auto data = copied(table(at + 8, count * (1 + channels * (smooth ? 2 : 1)) * 4));
        key_values.insert(key_values.end(), data.begin(), data.end());
    }
    keys.insert(keys.end(), key_values.begin(), key_values.end());
    const auto transforms = open_table(h + 16);

    put(out, 0, 0x50495552, 4), put(out, 4, 1, 2), put(out, 6, a.version, 2); // "RUIP"
    const auto dimensions = v.slice(h + 24, 16).bytes;
    std::ranges::copy(dimensions, out.begin() + 16);
    small(32, defaults), small(34, instance), small(36, styles), small(38, v.u16(h + 74)), small(40, jobs), small(42, clusters);
    small(44, arguments), small(46, curves), small(48, transforms.size), small(50, name.size());
    small(52, fixups.size() / 2);
    put(out, 56, names_size, 4), put(out, 60, jobs_size, 4), put(out, 64, keys.size(), 4), put(out, 152, texts.size(), 8);
    place(8, name);
    place(72, copied(table(h + 40, names_size)));
    place(80, copied(table(h + 48, clusters * cluster_size)));
    place(88, copied(argument_table));
    place(96, copied(table(h + 80, styles * style_size)));
    place(104, copied(table(h + 88, jobs_size)));
    place(112, keys);
    place(120, copied(transforms));
    place(128, values);
    place(136, texts);
    place(144, fixups);
    return out;
}
ExportResult export_ui(const Package &p, const Asset &a)
{
    const auto preview = preview_ui(p, a);
    std::ostringstream out;
    out << "{\"schema\":\"resource-ui-preview-v1\",\"name\":" << json_string(preview.name)
        << ",\"type\":" << json_string(preview.type) << ",\"width\":" << number(preview.width)
        << ",\"height\":" << number(preview.height) << ",\"compiledLayout\":false,\"arguments\":[";
    bool comma = false;
    for (const auto &arg : preview.arguments)
    {
        if (comma)
            out << ',';
        comma = true;
        out << "{\"name\":" << json_string(arg.name) << ",\"hash\":" << json_string(label(arg.name_hash))
            << ",\"type\":" << json_string(arg.type_name) << ",\"offset\":" << arg.value_offset
            << ",\"value\":" << value_json(arg.value) << ",\"blocker\":" << json_string(arg.blocker) << '}';
    }
    out << "],\"images\":[";
    comma = false;
    for (const auto &image : preview.images)
    {
        if (comma)
            out << ',';
        comma = true;
        out << "{\"name\":" << json_string(image.name) << ",\"hash\":" << json_string(label(image.hash))
            << ",\"texture\":" << json_string("0x" + hex64(image.texture_guid)) << ",\"size\":["
            << number(image.size[0]) << ',' << number(image.size[1]) << "],\"uv0\":[" << number(image.uv0[0]) << ','
            << number(image.uv0[1]) << "],\"uv1\":[" << number(image.uv1[0]) << ',' << number(image.uv1[1])
            << "],\"blocker\":" << json_string(image.blocker) << "}";
    }
    out << "]}\n";
    const auto text = out.str();
    const auto stem = "ui/" + path_text(checked_relative(preview.name));
    ExportResult result{{{stem + ".json", Bytes(text.begin(), text.end())}},
                        {"Typed UI defaults and exact atlas rectangles; engine layout execution/re-import is not claimed."}};
    if (a.type == "ui" && a.version == 30)
        result.files.push_back({stem + ".ruip", ruip_file(p, a)});
    return result;
}
}
