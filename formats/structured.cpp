#include "formats/structured.hpp"
#include <charconv>
#include <tuple>
#include <bit>
#include <cmath>
#include <iomanip>
#include <limits>
#include <set>
#include <sstream>

// Newly authored bounded serializer. Settings/config declarations reuse the
// assistant-authored preserving PatchDocument work; no upstream asset reader.
namespace rsr
{
namespace
{
using U = std::uint64_t;
[[noreturn]] void fail(std::string_view s)
{
    throw Error("structured asset: " + std::string(s));
}
struct Reader
{
    const Package &p;
    View v;
    Reader *layout_reader = nullptr;
    StructuredPreview result;
    std::set<U> active;
    std::size_t visits = 0;
    explicit Reader(const Package &package) : p(package), v(p.view()) {}
    void enter(U at, unsigned depth)
    {
        if (depth > 24 || ++visits > 1000000 || !active.insert(at).second)
            fail("cyclic or excessive hierarchy");
    }
    void leave(U at) { active.erase(at); }
    U ptr(U field, U bytes = 1)
    {
        v.require(field, 8);
        auto page = v.u32(field), off = v.u32(field + 4);
        if (page >= p.segments.size())
            fail("PagePtr page outside package");
        auto s = p.segments[page];
        if (off > s.size || bytes > s.size - off)
            fail("PagePtr span crosses page");
        v.require(s.file_offset + off, bytes);
        return s.file_offset + off;
    }
    std::string string_at(U at)
    {
        for (const auto &s : p.segments)
            if (at >= s.file_offset && at < s.file_offset + s.size)
                return v.cstring(at, static_cast<std::size_t>(s.file_offset + s.size - at)); // page-bounded
        fail("string outside pages");
    }
    std::string text(U f)
    {
        if (!v.u64(f))
            return {};
        return string_at(ptr(f));
    }
    std::string real(U at)
    {
        float f = std::bit_cast<float>(v.u32(at));
        if (!std::isfinite(f))
            fail("nonfinite value");
        char out[32];
        return {out, std::to_chars(out, std::end(out), f, std::chars_format::general, 9).ptr};
    }
    std::string number(U at) { return std::to_string(std::bit_cast<std::int32_t>(v.u32(at))); }
    std::string tree(U at, unsigned depth)
    {
        enter(at, depth);
        v.require(at, 48);
        std::string s = "{\"name\":" + json_string(text(at)) + ",\"values\":[";
        auto n = v.u16(at + 12), nc = v.u16(at + 14);
        auto values = n ? ptr(at + 16, U(n) * 24) : 0;
        for (U i = 0; i < n; ++i)
        {
            auto e = values + i * 24;
            auto type = v.u32(e + 12);
            std::string value, kind;
            if (type == 0)
            {
                kind = "uint64";
                value = std::to_string(v.u64(e + 16));
            }
            else if (type == 1)
            {
                kind = "float";
                value = real(e + 16);
            }
            else if (type == 2)
            {
                kind = "string";
                value = json_string(text(e + 16));
            }
            else
                fail("unknown config value type " + std::to_string(type));
            if (i)
                s += ',';
            s += "{\"key\":" + json_string(text(e)) + ",\"type\":" + json_string(kind) + ",\"value\":" + value + "}";
            ++result.fields;
        }
        s += "],\"children\":[";
        auto children = nc ? ptr(at + 24, U(nc) * 48) : 0;
        for (U i = 0; i < nc; ++i)
        {
            if (i)
                s += ',';
            s += tree(children + i * 48, depth + 1);
        }
        s += "]}";
        leave(at);
        return s;
    }
    struct Field
    {
        std::string name;
        std::uint16_t type;
        U offset;
        unsigned sub;
    };
    Reader &layout_source() { return layout_reader ? *layout_reader : *this; }
    std::vector<Field> layout_fields(U layout)
    {
        auto &lr = layout_source();
        auto lv = lr.v;
        lv.require(layout, 72);
        auto buckets = lv.u32(layout + 24), n = lv.u32(layout + 28);
        if (n > buckets || buckets > 65536)
            fail("invalid layout map count");
        std::vector<Field> out;
        if (!n)
            return out;
        auto data = lr.ptr(layout + 8, U(buckets) * 8), map = lr.ptr(layout + 16, U(n) * 4),
             strings = lr.ptr(layout + 56);
        std::set<unsigned> used;
        for (U i = 0; i < n; ++i)
        {
            auto bucket = lv.u16(map + i * 4);
            if (bucket >= buckets || !used.insert(bucket).second)
                fail("invalid/duplicate field bucket");
            auto f = data + bucket * 8;
            auto packed = lv.u32(f + 4);
            out.push_back({lr.string_at(strings + lv.u16(f + 2)), lv.u16(f), packed & 0xffffff, packed >> 24});
        }
        return out;
    }
    static std::string type_name(unsigned type)
    {
        static constexpr const char *names[] = {"bool",   "int32",      "float",   "float2",      "float3",
                                                "string", "asset_path", "string7", "fixed_array", "dynamic_array"};
        if (type >= 10)
            fail("unknown settings field type " + std::to_string(type));
        return names[type];
    }
    U sublayout(U layout, unsigned index)
    {
        return layout_source().ptr(layout + 64, U(index + 1) * 72) + U(index) * 72;
    }
    std::string schema(U layout, unsigned depth)
    {
        enter(layout, depth);
        std::string s = "{\"name\":" + json_string(text(layout)) +
                        ",\"extra_index\":" + std::to_string(v.u32(layout + 32)) +
                        ",\"array_count\":" + std::to_string(v.u32(layout + 44)) +
                        ",\"stride\":" + std::to_string(v.u32(layout + 48)) + ",\"fields\":[";
        bool first = true;
        for (const auto &f : layout_fields(layout))
        {
            if (!first)
                s += ',';
            first = false;
            s += "{\"name\":" + json_string(f.name) + ",\"type\":" + json_string(type_name(f.type)) +
                 ",\"offset\":" + std::to_string(f.offset);
            ++result.fields;
            if (f.type == 8 || f.type == 9)
                s += ",\"child_index\":" + std::to_string(f.sub) +
                     ",\"layout\":" + schema(sublayout(layout, f.sub), depth + 1);
            s += '}';
        }
        s += "]}";
        leave(layout);
        return s;
    }
    void bounds(U at, U width, U end)
    {
        if (at > end || width > end - at)
            fail("settings value leaves declared buffer");
        v.require(at, width);
    }
    std::string settings(U layout, U values, U begin, U end, unsigned depth)
    {
        enter(layout, depth);
        std::string s = "[";
        bool first = true;
        for (const auto &f : layout_fields(layout))
        {
            U at = values + f.offset;
            if (at < values || at < begin)
                fail("settings offset overflow");
            auto kind = type_name(f.type);
            std::string value;
            if (f.type == 0)
            {
                bounds(at, 1, end);
                if (v.u8(at) > 1)
                    fail("invalid bool");
                value = v.u8(at) ? "true" : "false";
            }
            else if (f.type == 1)
            {
                bounds(at, 4, end);
                value = number(at);
            }
            else if (f.type >= 2 && f.type <= 4)
            {
                unsigned n = unsigned(f.type) - 1;
                bounds(at, U(n) * 4, end);
                if (n > 1)
                    value = '[';
                for (unsigned i = 0; i < n; ++i)
                {
                    if (i)
                        value += ',';
                    value += real(at + i * 4);
                }
                if (n > 1)
                    value += ']';
            }
            else if (f.type <= 7)
            {
                bounds(at, 8, end);
                value = json_string(text(at));
            }
            else
            {
                bounds(at, f.type == 9 ? 8 : 0, end);
                auto sub = sublayout(layout, f.sub);
                auto lv = layout_source().v;
                U n = lv.u32(sub + 44), stride = lv.u32(sub + 48), base = at;
                if (f.type == 9)
                {
                    n = v.u32(at);
                    if (n)
                    {
                        const auto relative = std::bit_cast<std::int32_t>(v.u32(at + 4));
                        if (relative < 0)
                        {
                            const U delta = U(-std::int64_t(relative));
                            if (delta > values - begin)
                                fail("dynamic settings offset precedes root buffer");
                            base = values - delta;
                        }
                        else
                        {
                            if (U(relative) > end - values)
                                fail("dynamic settings offset outside buffer");
                            base = values + U(relative);
                        }
                    }
                }
                if (!stride && n)
                    fail("invalid settings array shape");
                if (n)
                {
                    if (base < begin)
                        fail("settings array precedes root buffer");
                    bounds(base, n * stride, end);
                }
                value = '[';
                for (U i = 0; i < n; ++i)
                {
                    if (i)
                        value += ',';
                    value += settings(sub, base + i * stride, begin, end, depth + 1);
                }
                value += ']';
            }
            if (!first)
                s += ',';
            first = false;
            s += "{\"name\":" + json_string(f.name) + ",\"type\":" + json_string(kind) + ",\"value\":" + value + "}";
            ++result.fields;
        }
        s += ']';
        leave(layout);
        return s;
    }
    // RSON values keep their type tag, their count and 8 bytes of data (values, arrays
    // and objects). JSON shows them as they are; an array stored with another type than the engine would give
    // its values is written as {"$tag":type,"$values":[...]}, so packing the export restores it.
    static constexpr std::uint32_t rson_null = 1, rson_text = 2, rson_object = 8, rson_bool = 0x10, rson_integer = 0x20,
                                   rson_negative = 0x40, rson_large = 0x80, rson_double = 0x100, rson_array = 0x1000,
                                   rson_mixed = 0x1004;
    std::string rson_scalar(std::uint32_t tag, U at)
    {
        ++result.fields;
        switch (tag)
        {
        case rson_null:
            return "null";
        case rson_text:
            return json_string(text(at));
        case rson_bool:
            return v.u64(at) ? "true" : "false";
        case rson_integer:
        case rson_negative:
            return std::to_string(std::bit_cast<std::int64_t>(v.u64(at)));
        case rson_large:
            return std::to_string(v.u64(at));
        case rson_double: {
            const auto value = std::bit_cast<double>(v.u64(at));
            if (!std::isfinite(value))
                fail("nonfinite value");
            char out[40];
            std::string text(out, std::to_chars(out, std::end(out), value, std::chars_format::general, 17).ptr);
            return text.find_first_of(".e") == std::string::npos ? text + ".0" : text;
        }
        default:
            fail("unsupported RSON value tag " + std::to_string(tag));
        }
    }
    std::string rson_fields(U pointer, unsigned depth)
    {
        if (!v.u64(pointer))
            return "{}";
        const auto first = ptr(pointer, 32);
        enter(first, depth);
        std::set<U> seen;
        std::string s = "{";
        for (U at = first;; at = ptr(at + 24, 32))
        {
            if (!seen.insert(at).second)
                fail("cyclic RSON field list");
            if (at != first)
                s += ',';
            s += json_string(text(at)) + ":" + rson_value(at + 8, depth + 1);
            if (!v.u64(at + 24))
                break;
        }
        leave(first);
        return s + "}";
    }
    // The type the engine gives an array of values with these tags.
    static std::uint32_t rson_array_tag(const std::vector<std::uint32_t> &tags)
    {
        std::uint32_t all = 0;
        bool same = true, integers = true, numbers = true;
        for (const auto tag : tags)
        {
            const bool integer = tag == rson_integer || tag == rson_negative || tag == rson_large;
            all |= tag;
            same = same && tag == tags.front();
            integers = integers && integer;
            numbers = numbers && (integer || tag == rson_double);
        }
        if (tags.empty() || (same && (all == rson_null || (all & rson_array))))
            return rson_mixed;
        if (same)
            return rson_array | all;
        if (integers)
            return (all & rson_negative) && (all & rson_large) ? rson_mixed : rson_array | (all & ~rson_integer);
        return numbers ? rson_array | rson_double : rson_mixed;
    }
    std::string rson_items(std::uint32_t tag, U count, U pointer, unsigned depth)
    {
        const auto element = tag & ~rson_array;
        const U stride = tag == rson_mixed ? 16 : 8;
        if (count > v.size() / stride)
            fail("RSON array count exceeds the package");
        const auto data = count ? ptr(pointer, count * stride) : 0;
        std::vector<std::uint32_t> tags;
        std::string s = "[";
        if (count)
            enter(data, depth);
        for (U i = 0; i < count; ++i)
        {
            const auto at = data + i * stride;
            if (i)
                s += ',';
            auto value = tag == rson_mixed      ? v.u32(at)
                         : element == rson_negative && std::bit_cast<std::int64_t>(v.u64(at)) >= 0 ? rson_integer
                         : element == rson_large && v.u64(at) <= U(std::numeric_limits<std::int64_t>::max())
                             ? rson_integer
                             : element;
            tags.push_back(value);
            s += tag == rson_mixed         ? rson_value(at, depth + 1)
                 : element == rson_object  ? rson_fields(at, depth + 1)
                                           : rson_scalar(element, at);
        }
        if (count)
            leave(data);
        s += ']';
        if (rson_array_tag(tags) != tag)
            s = "{\"$tag\":" + std::to_string(tag) + ",\"$values\":" + s + "}";
        return s;
    }
    std::string rson_value(U at, unsigned depth)
    {
        v.require(at, 16);
        const auto tag = v.u32(at);
        if (tag & rson_array)
            return rson_items(tag, v.u32(at + 4), at + 8, depth);
        return tag == rson_object ? rson_fields(at + 8, depth) : rson_scalar(tag, at + 8);
    }
};
}
bool structured_type(std::string_view type)
{
    return type == "stgs" || type == "stlt" || type == "wepn" || type == "impa" || type == "rson";
}
StructuredPreview preview_structured(std::span<const Package> loaded, const Package &p, const Asset &a,
                                     const FindLayout &find)
{
    if (p.format != "rpak" || !structured_type(a.type))
        fail("unsupported package/asset type");
    Reader r(p);
    r.v.require(a.header.offset, a.header.size);
    auto h = a.header.offset;
    r.result.name = a.name.empty() ? a.type + "/0x" + hex64(a.guid) : a.name;
    std::string payload;
    if (a.type == "wepn" || a.type == "impa")
    {
        if (a.version != 1 || a.header.size != 32)
            fail("requires WEPN/IMPA v1 header32");
        auto name = r.text(h);
        if (!name.empty())
            r.result.name = name;
        payload = r.tree(r.ptr(h + 8, 48), 0);
    }
    else if (a.type == "stlt")
    {
        if (a.version != 0 || a.header.size != 72)
            fail("requires STLT v0 header72");
        auto name = r.text(h);
        if (!name.empty())
            r.result.name = name;
        payload = r.schema(h, 0);
    }
    else if (a.type == "stgs")
    {
        if (a.version != 1 || a.header.size != 72)
            fail("requires STGS v1 header72");
        auto guid = r.v.u64(h);
        const Asset *layout = nullptr;
        const Package *layoutPackage = &p;
        if (find)
            std::tie(layoutPackage, layout) = find(guid);
        else
            for (const auto &x : p.assets)
                if (x.guid == guid)
                {
                    layout = &x;
                    break;
                }
        if (!layout && !find)
            for (const auto &candidate : loaded)
            {
                for (const auto &x : candidate.assets)
                    if (x.guid == guid)
                    {
                        layout = &x;
                        layoutPackage = &candidate;
                        break;
                    }
                if (layout)
                    break;
            }
        if (!layout || layout->type != "stlt" || layout->version != 0 || layout->header.size != 72)
            fail("linked STLT v0 layout unavailable: 0x" + hex64(guid));
        Reader linked(*layoutPackage);
        r.layout_reader = &linked;
        auto n = r.v.u32(h + 56);
        if (!n)
            fail("empty settings buffer");
        auto data = r.ptr(h + 8, n);
        auto name = r.text(h + 16);
        if (!name.empty())
            r.result.name = name;
        payload = "{\"layout_guid\":" + json_string(hex64(guid)) +
                  ",\"layout\":" + linked.schema(layout->header.offset, 0) + ",\"value_bytes\":" + std::to_string(n) +
                  ",\"uniqueId\":" + std::to_string(r.v.u32(h + 32)) +
                  ",\"$modFlags\":" + std::to_string(r.v.u32(h + 60)) +
                  ",\"mod_name_count\":" + std::to_string(r.v.u32(h + 64)) +
                  ",\"mod_value_count\":" + std::to_string(r.v.u32(h + 68)) +
                  ",\"fields\":" + r.settings(layout->header.offset, data, data, data + n, 0) + "}";
    }
    else
    {
        if (a.header.size != 16)
            fail("requires RSON header16");
        const auto tag = r.v.u32(h);
        if (tag != Reader::rson_object && !(tag & Reader::rson_array))
            fail("unsupported RSON root tag " + std::to_string(tag));
        payload = r.rson_value(h, 0);
    }
    r.result.text = "{\n  \"schema\":\"resource-structured-asset-v1\",\n  \"asset_type\":" + json_string(a.type) +
                    ",\n  \"version\":" + std::to_string(a.version) + ",\n  \"guid\":" + json_string(hex64(a.guid)) +
                    ",\n  \"name\":" + json_string(r.result.name) + ",\n  \"data\":" + payload + "\n}\n";
    return std::move(r.result);
}
ExportResult export_structured(std::span<const Package> loaded, const Package &p, const Asset &a)
{
    auto preview = preview_structured(loaded, p, a);
    auto path = path_text(checked_relative(preview.name)) + ".structured.json";
    ExportResult out;
    out.files.push_back({path, Bytes(preview.text.begin(), preview.text.end())});
    out.warnings = std::move(preview.warnings);
    if (a.type != "rson")
        out.warnings.push_back("Typed inspection JSON; engine re-import serialization is not claimed.");
    return out;
}
std::string structured_blocker(std::span<const Package> loaded, const Package &p, const Asset &a)
{
    try
    {
        (void)preview_structured(loaded, p, a);
        return {};
    }
    catch (const std::exception &e)
    {
        return e.what();
    }
}
StructuredPreview preview_structured(const Package &p, const Asset &a)
{
    return preview_structured(std::span<const Package>(&p, 1), p, a);
}
ExportResult export_structured(const Package &p, const Asset &a)
{
    return export_structured(std::span<const Package>(&p, 1), p, a);
}
std::string structured_blocker(const Package &p, const Asset &a)
{
    return structured_blocker(std::span<const Package>(&p, 1), p, a);
}
}
