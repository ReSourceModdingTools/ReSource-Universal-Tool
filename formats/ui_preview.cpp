#include "formats/ui_preview.hpp"
#include "formats/ui_image_profiles.hpp"
#include <bit>
#include <cmath>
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
    std::ostringstream s;
    s.precision(9);
    s << f;
    return s.str();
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
    return {{{"ui/" + path_text(checked_relative(preview.name)) + ".json", Bytes(text.begin(), text.end())}},
            {"Typed UI defaults and exact atlas rectangles; engine layout execution/re-import is not claimed."}};
}
}
