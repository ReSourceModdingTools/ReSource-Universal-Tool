#include "formats/companion.hpp"
#include <formats/core/render/preview/efct_sheet_data.h>
#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <iomanip>
#include <set>
#include <sstream>

// Original companion readers/exporters. Declared binary field facts and custom
// TXAN/ANIR interchange: r-ex/RSX contributors; ReSource template research:
// r-ex/rexx and rika. New S3 TXAN interpretation reuses our authored native-
// backed EfctSheetData helper, superseding older end-slot speculation.
namespace rsr
{
namespace
{
using U = std::uint64_t;
struct Reader
{
    const Package &p;
    View v;
    const Asset &a;
    U h;
    Reader(const Package &package, const Asset &asset) : p(package), v(p.view()), a(asset), h(asset.header.offset)
    {
        if (p.format != "rpak" || a.index >= p.assets.size() || p.assets[a.index].guid != a.guid)
            throw Error("Companion asset does not belong to package");
        v.require(h, a.header.size);
    }
    U ptr(U at, U bytes) const
    {
        const auto page = v.u32(at), offset = v.u32(at + 4);
        if (page >= p.segments.size())
            throw Error("Companion pointer page is out of range");
        const auto &s = p.segments[page];
        if (offset > s.size || bytes > s.size - offset)
            throw Error("Companion pointer exceeds its page");
        v.require(s.file_offset + offset, bytes);
        return s.file_offset + offset;
    }
    bool null(U at) const { return v.u64(at) == 0 || v.u32(at) == UINT32_MAX; }
    std::string string(U at, bool optional = true) const
    {
        if (optional && null(at))
            return {};
        const auto begin = ptr(at, 1);
        const auto &page = p.segments[v.u32(at)];
        // Bounded by the owning page, not a fixed length.
        return v.cstring(begin, static_cast<std::size_t>(page.file_offset + page.size - begin));
    }
    float f(U at) const { return std::bit_cast<float>(v.u32(at)); }
    std::string number(U at) const
    {
        const auto value = f(at);
        if (!std::isfinite(value))
            return "nonfinite:0x" + hex64(v.u32(at));
        // Not a stream: each one takes the lock of the locale, and a font has thousands of numbers.
        char out[32];
        return {out, std::to_chars(out, std::end(out), value, std::chars_format::general, 9).ptr};
    }
    std::string json_number(U at) const
    {
        const auto value = number(at);
        return value.starts_with("nonfinite:") ? json_string(value) : value;
    }
    std::string vec(U at) const { return "<" + number(at) + ", " + number(at + 4) + ", " + number(at + 8) + ">"; }
    void profile(std::uint32_t version, U size) const
    {
        if (a.version != version || a.header.size != size)
            throw Error("Unsupported " + a.type + " version/header profile");
    }
};
std::string guid(U value)
{
    return "0x" + hex64(value);
}
void put(Bytes &bytes, U value, unsigned n)
{
    for (unsigned i = 0; i < n; ++i)
        bytes.push_back(static_cast<std::uint8_t>(value >> (i * 8)));
}
void append(Bytes &bytes, std::span<const std::uint8_t> part)
{
    bytes.insert(bytes.end(), part.begin(), part.end());
}
void text(Bytes &bytes, std::string_view value)
{
    bytes.insert(bytes.end(), value.begin(), value.end());
    bytes.push_back(0);
}
std::string table_json(const CompanionDocument &doc)
{
    std::ostringstream out;
    out << "{\"columns\":[";
    for (std::size_t i = 0; i < doc.columns.size(); ++i)
    {
        if (i)
            out << ',';
        out << json_string(doc.columns[i]);
    }
    out << "],\"rows\":[";
    for (std::size_t r = 0; r < doc.rows.size(); ++r)
    {
        if (r)
            out << ',';
        out << '[';
        for (std::size_t c = 0; c < doc.rows[r].size(); ++c)
        {
            if (c)
                out << ',';
            out << json_string(doc.rows[r][c]);
        }
        out << ']';
    }
    out << "]}";
    return out.str();
}
std::string blend_description(std::uint32_t packed)
{
    constexpr const char *factors[] = {"INVALID",          "ZERO",           "ONE",
                                       "SRC_COLOR",        "INV_SRC_COLOR",  "SRC_ALPHA",
                                       "INV_SRC_ALPHA",    "DEST_ALPHA",     "INV_DEST_ALPHA",
                                       "DEST_COLOR",       "INV_DEST_COLOR", "SRC_ALPHA_SAT",
                                       "RESERVED12",       "RESERVED13",     "BLEND_FACTOR",
                                       "INV_BLEND_FACTOR", "SRC1_COLOR",     "INV_SRC1_COLOR",
                                       "SRC1_ALPHA",       "INV_SRC1_ALPHA"};
    constexpr const char *operations[] = {"INVALID", "ADD", "SUBTRACT", "REV_SUBTRACT", "MIN", "MAX"};
    auto factor = [&](unsigned value) {
        return value < std::size(factors) ? std::string(factors[value]) : "UNKNOWN(" + std::to_string(value) + ")";
    };
    auto op = [&](unsigned value) {
        return value < std::size(operations) ? std::string(operations[value])
                                             : "UNKNOWN(" + std::to_string(value) + ")";
    };
    const auto enabled = (packed & 2) != 0;
    std::string result = enabled ? "Enabled; RGB " + factor(((packed >> 2) & 31) + 1) + " " +
                                       op(((packed >> 12) & 7) + 1) + " " + factor(((packed >> 7) & 31) + 1) +
                                       "; alpha " + factor(((packed >> 15) & 31) + 1) + " " +
                                       op(((packed >> 25) & 7) + 1) + " " + factor(((packed >> 20) & 31) + 1)
                                 : "Disabled";
    result += "; write ";
    for (unsigned i = 0; i < 4; ++i)
        if (packed & (1u << (28 + i)))
            result += "RGBA"[i];
    return result + " [" + guid(packed) + "]";
}
std::string depth_description(std::uint16_t flags)
{
    constexpr const char *comparisons[] = {"NEVER",   "LESS",      "EQUAL",         "LESS_EQUAL",
                                           "GREATER", "NOT_EQUAL", "GREATER_EQUAL", "ALWAYS"};
    return std::string((flags & 1) ? "Enabled" : "Disabled") + "; " + comparisons[(flags >> 1) & 7] + "; write " +
           ((flags & 16) ? "all" : "none") + "; stencil " + ((flags & 128) ? "enabled" : "disabled") + " [" +
           guid(flags) + "]";
}
std::string raster_description(std::uint16_t flags)
{
    constexpr const char *culls[] = {"unspecified", "NONE", "FRONT", "BACK"};
    return std::string((flags & 1) ? "WIREFRAME" : "SOLID") + "; cull " + culls[(flags >> 1) & 3] + "; front " +
           ((flags & 8) ? "CCW" : "CW") + "; scissor " + ((flags & 128) ? "enabled" : "disabled") + " [" + guid(flags) +
           "]";
}
std::string dx_state(const Reader &r, U at)
{
    std::ostringstream out;
    out << "{\"blend_states\":[";
    for (unsigned i = 0; i < 8; ++i)
    {
        if (i)
            out << ',';
        out << json_string(guid(r.v.u32(at + i * 4)));
    }
    out << "],\"blend_state_mask\":" << json_string(guid(r.v.u32(at + 32)))
        << ",\"depth_stencil_flags\":" << json_string(guid(r.v.u16(at + 36)))
        << ",\"rasterizer_flags\":" << json_string(guid(r.v.u16(at + 38)))
        << ",\"reserved\":" << json_string(guid(r.v.u64(at + 40))) << '}';
    return out.str();
}
void field(CompanionDocument &doc, std::string key, std::string value)
{
    doc.rows.push_back({std::move(key), std::move(value)});
}
struct Recording
{
    U frames = 0, overlays = 0;
    std::uint32_t frame_count = 0, overlay_count = 0;
    std::vector<std::string> pose, sequences;
};
Recording recording(const Reader &r)
{
    if (r.a.version > 1 || r.a.header.size != 816)
        throw Error("ANIR requires v0/v1 with an 816-byte header");
    Recording out;
    auto names = [&](U at, unsigned maximum, std::vector<std::string> &result) {
        bool ended = false;
        for (unsigned i = 0; i < maximum; ++i)
        {
            const auto value = r.string(at + U(i) * 8);
            if (value.empty())
            {
                ended = true;
                continue;
            }
            if (ended)
                throw Error("ANIR interchange cannot compact a sparse name array");
            result.push_back(value);
        }
    };
    names(r.h, 15, out.pose);
    names(r.h + 240, 48, out.sequences);
    out.frame_count = r.v.u32(r.h + 792);
    out.overlay_count = r.v.u32(r.h + 796);
    if (out.frame_count)
        out.frames = r.ptr(r.h + 776, U(out.frame_count) * 68);
    if (out.overlay_count)
        out.overlays = r.ptr(r.h + 784, U(out.overlay_count) * 36);
    return out;
}
}
bool companion_type(std::string_view type)
{
    return type == "txls" || type == "msnp" || type == "odla" || type == "odlp" || type == "txan" || type == "rlcd" ||
           type == "asqd" || type == "anir" || type == "rpsk" || type == "prsk";
}
CompanionDocument inspect_companion(const Package &p, const Asset &a)
{
    if (!companion_type(a.type))
        throw Error("Not a recognized companion asset");
    Reader r(p, a);
    CompanionDocument out;
    out.name = a.name.empty() ? a.type + "/0x" + hex64(a.guid) : a.name;
    std::string details;
    if (a.type == "txls")
    {
        r.profile(1, 24);
        const auto count = r.v.u64(r.h + 16);
        if (count > r.v.size() / 8)
            throw Error("TXLS texture count exceeds the file");
        const auto guids = count ? r.ptr(r.h, count * 8) : 0, names = count ? r.ptr(r.h + 8, count * 8) : 0;
        out.columns = {"Index", "Name", "GUID"};
        for (U i = 0; i < count; ++i)
        {
            const auto id = r.v.u64(guids + i * 8);
            out.rows.push_back({std::to_string(i), r.string(names + i * 8), guid(id)});
            if (id)
                out.dependencies.push_back(id);
        }
        details = table_json(out);
    }
    else if (a.type == "msnp")
    {
        r.profile(1, 64);
        out.columns = {"Field", "Value"};
        for (unsigned i = 0; i < 8; ++i)
            field(out, "blendState[" + std::to_string(i) + "]", blend_description(r.v.u32(r.h + i * 4)));
        field(out, "blendStateMask", guid(r.v.u32(r.h + 32)));
        field(out, "depthStencilFlags", depth_description(r.v.u16(r.h + 36)));
        field(out, "rasterizerFlags", raster_description(r.v.u16(r.h + 38)));
        const auto shader = r.v.u64(r.h + 48);
        field(out, "shaderSet", guid(shader));
        field(out, "unknown_38", guid(r.v.u64(r.h + 56)));
        if (shader)
            out.dependencies.push_back(shader);
        details = "{\"state\":" + dx_state(r, r.h) + ",\"shader_set\":" + json_string(guid(shader)) +
                  ",\"unknown_38\":" + json_string(guid(r.v.u64(r.h + 56))) + "}";
    }
    else if (a.type == "odla")
    {
        if (a.version > 1 || a.header.size != 40)
            throw Error("ODLA requires v0/v1 with a 40-byte header");
        out.columns = {"Field", "Value"};
        const auto pak = r.v.u64(r.h), original = r.v.u64(r.h + 24), placeholder = r.v.u64(r.h + 32);
        const auto name = r.string(r.h + 8);
        if (!name.empty())
            out.name = name;
        field(out, "originalAsset", name);
        field(out, "odlPak", guid(pak));
        field(out, "originalAssetGuid", guid(original));
        field(out, "placeholderAssetGuid", guid(placeholder));
        for (auto id : {pak, original, placeholder})
            if (id)
                out.dependencies.push_back(id);
        details = table_json(out);
    }
    else if (a.type == "odlp")
    {
        if (a.version > 1 || a.header.size != 24)
            throw Error("ODLP requires v0/v1 with a 24-byte header");
        out.columns = {"Field", "Value"};
        field(out, "pakName", r.string(r.h));
        details = table_json(out);
    }
    else if (a.type == "txan")
    {
        r.profile(1, 24);
        const auto count = r.v.u32(r.h + 16);
        if (!count || U(count) > r.v.bytes.size() / 12)
            throw Error("TXAN layer table exceeds its source extent");
        const auto layers = r.ptr(r.h, U(count) * 12);
        const auto descriptors = r.v.slice(layers, U(count) * 12).bytes;
        const auto slots = EfctSheetData::SlotExtent(descriptors, count);
        const auto slot_data = r.ptr(r.h + 8, slots);
        out.columns = {"Layer", "Start slot", "Slot count", "Time scale", "Flags", "Reserved"};
        for (unsigned i = 0; i < count; ++i)
        {
            const auto at = layers + U(i) * 12;
            out.rows.push_back({std::to_string(i), std::to_string(r.v.u16(at)), std::to_string(r.v.u16(at + 2)),
                                r.number(at + 4), guid(r.v.u16(at + 8)), guid(r.v.u16(at + 10))});
        }
        details = "{\"layers\":" + table_json(out) + ",\"slot_indices\":[";
        for (std::size_t i = 0; i < slots; ++i)
        {
            if (i)
                details += ',';
            details += std::to_string(r.v.u8(slot_data + i));
        }
        details += "]}";
    }
    else if (a.type == "rlcd")
    {
        r.profile(0, 48);
        out.columns = {"Parameter", "Value"};
        constexpr const char *names[] = {"pixelScaleX1", "pixelScaleX2", "pixelScaleY", "brightness", "contrast",
                                         "waveOffset",   "waveScale",    "waveSpeed",   "wavePeriod", "bloomAdd"};
        details = "{";
        for (unsigned i = 0; i < 10; ++i)
        {
            if (i)
                details += ',';
            const auto at = r.h + U(i) * 4;
            field(out, names[i], r.number(at));
            details += json_string(names[i]) + ":" + r.json_number(at);
        }
        field(out, "doBloomLuminance", r.v.u8(r.h + 40) ? "true" : "false");
        field(out, "pixelFlicker", r.number(r.h + 44));
        details += ",\"doBloomLuminance\":" + std::string(r.v.u8(r.h + 40) ? "true" : "false") +
                   ",\"pixelFlicker\":" + r.json_number(r.h + 44) + "}";
    }
    else if (a.type == "anir")
    {
        const auto data = recording(r);
        out.columns = {"Frame", "Time",          "Origin",  "Angles",        "Sequence",
                       "Cycle", "Playback rate", "Buttons", "Overlay index", "Overlay count"};
        for (unsigned i = 0; i < data.frame_count; ++i)
        {
            const auto at = data.frames + U(i) * 68;
            const auto sequence = std::bit_cast<std::int32_t>(r.v.u32(at + 32));
            std::string name = std::to_string(sequence);
            if (sequence >= 0 && static_cast<std::size_t>(sequence) < data.sequences.size())
                name = data.sequences[sequence];
            out.rows.push_back({std::to_string(i), r.number(at), r.vec(at + 4), r.vec(at + 16), name, r.number(at + 36),
                                r.number(at + 40), guid(r.v.u32(at + 28)),
                                std::to_string(std::bit_cast<std::int32_t>(r.v.u32(at + 44))),
                                std::to_string(r.v.u32(at + 48))});
        }
        details = "{\"start_position\":" + json_string(r.vec(r.h + 752)) +
                  ",\"start_angles\":" + json_string(r.vec(r.h + 764)) + ",\"pose_parameters\":[";
        for (std::size_t i = 0; i < data.pose.size(); ++i)
        {
            if (i)
                details += ',';
            details += "{\"name\":" + json_string(data.pose[i]) + ",\"start\":" + r.json_number(r.h + 120 + i * 8) +
                       ",\"range\":" + r.json_number(r.h + 124 + i * 8) + "}";
        }
        details += "],\"sequences\":[";
        for (std::size_t i = 0; i < data.sequences.size(); ++i)
        {
            if (i)
                details += ',';
            details += json_string(data.sequences[i]);
        }
        details += "],\"recorded_overlay_count\":" + std::to_string(data.overlay_count) +
                   ",\"recording_id\":" + std::to_string(std::bit_cast<std::int32_t>(r.v.u32(r.h + 808))) +
                   ",\"frames\":" + table_json(out) + "}";
    }
    else if (a.type == "rpsk" || a.type == "prsk")
    {
        r.profile(8, 136);
        const auto name = r.string(r.h + 64);
        if (!name.empty())
            out.name = name;
        out.columns = {"Field", "Value"};
        for (unsigned i = 0; i < 2; ++i)
        {
            const auto id = r.v.u64(r.h + i * 8);
            field(out, "texture[" + std::to_string(i) + "]", guid(id));
            if (id)
                out.dependencies.push_back(id);
        }
        constexpr const char *names[] = {"systemEffectComputeShader", "processComputeShader", "renderVertexShader",
                                         "renderGeometryShader", "renderPixelShader"};
        for (unsigned i = 0; i < 5; ++i)
        {
            const auto id = r.v.u64(r.h + 80 + i * 8);
            field(out, names[i], guid(id));
            if (id)
                out.dependencies.push_back(id);
        }
        const auto size = r.v.u32(r.h + 124);
        if (size)
            r.ptr(r.h + 72, size);
        field(out, "uberStaticBufferBytes", std::to_string(size));
        details = table_json(out);
        out.warnings.push_back(
            "Particle-script metadata and original Uber data; no script-compute renderer is claimed.");
    }
    else
    {
        r.profile(1, 8);
        const auto payload = r.ptr(r.h, 0);
        out.columns = {"Field", "Value"};
        field(out, "payloadPage", std::to_string(r.v.u32(r.h)));
        field(out, "payloadOffset", std::to_string(r.v.u32(r.h + 4)));
        field(out, "resolvedImageOffset", std::to_string(payload));
        for (const auto &owner : p.assets)
            if (std::find(owner.dependencies.begin(), owner.dependencies.end(), a.guid) != owner.dependencies.end())
                field(out, "referencedBy", owner.name.empty() ? guid(owner.guid) : owner.name);
        details = table_json(out);
        out.native_export = false;
        out.blocker =
            "ASQD has no standalone extent. Loaded-context export supports referencing ASEQ13 with declared ARIG "
            "identity; unbound size-zero assets are skipped as in Alpha.";
    }
    out.json = "{\"schema\":\"resource-companion-v1\",\"type\":" + json_string(a.type) +
               ",\"version\":" + std::to_string(a.version) + ",\"guid\":" + json_string(guid(a.guid)) +
               ",\"name\":" + json_string(out.name) + ",\"data\":" + details + "}\n";
    out.text = out.json;
    return out;
}
ExportResult export_companion(const Package &p, const Asset &a)
{
    auto doc = inspect_companion(p, a);
    if (!doc.native_export)
        throw Error(doc.blocker);
    Reader r(p, a);
    ExportResult out;
    out.warnings = std::move(doc.warnings);
    const auto stem = a.type + "/0x" + hex64(a.guid);
    if (a.type == "txan")
    {
        const auto count = r.v.u32(r.h + 16);
        const auto layers = r.ptr(r.h, U(count) * 12);
        const auto descriptors = r.v.slice(layers, U(count) * 12).bytes;
        const auto count_slots = EfctSheetData::SlotExtent(descriptors, count);
        const auto slots = r.ptr(r.h + 8, count_slots);
        Bytes bytes;
        put(bytes, 0x4e415854, 4);
        put(bytes, 1, 2);
        put(bytes, a.version, 2);
        put(bytes, count, 4);
        put(bytes, count_slots, 4);
        append(bytes, descriptors);
        append(bytes, r.v.slice(slots, count_slots).bytes);
        out.files.push_back({stem + ".txan", std::move(bytes)});
    }
    else if (a.type == "anir")
    {
        const auto data = recording(r);
        U string_bytes = 0;
        for (const auto &name : data.pose)
            string_bytes += name.size() + 1;
        for (const auto &name : data.sequences)
            string_bytes += name.size() + 1;
        if (string_bytes > INT32_MAX)
            throw Error("ANIR interchange string pool exceeds 32 bits");
        Bytes bytes;
        put(bytes, 0x52494e41, 4);
        put(bytes, 1, 2);
        put(bytes, a.version, 2);
        append(bytes, r.v.slice(r.h + 752, 24).bytes);
        put(bytes, string_bytes, 4);
        put(bytes, data.pose.size(), 4);
        put(bytes, data.sequences.size(), 4);
        put(bytes, data.frame_count, 4);
        put(bytes, data.overlay_count, 4);
        put(bytes, r.v.u32(r.h + 808), 4);
        for (const auto &name : data.pose)
            text(bytes, name);
        append(bytes, r.v.slice(r.h + 120, data.pose.size() * 8).bytes);
        for (const auto &name : data.sequences)
            text(bytes, name);
        if (data.frame_count)
            append(bytes, r.v.slice(data.frames, U(data.frame_count) * 68).bytes);
        if (data.overlay_count)
            append(bytes, r.v.slice(data.overlays, U(data.overlay_count) * 36).bytes);
        out.files.push_back({stem + ".anir", std::move(bytes)});
    }
    else
    {
        out.files.push_back({stem + ".json", Bytes(doc.json.begin(), doc.json.end())});
        out.warnings.push_back("Typed companion inspection JSON; engine re-import serialization is not claimed.");
        if (a.type == "rpsk" || a.type == "prsk")
        {
            const auto size = r.v.u32(r.h + 124);
            if (size)
            {
                const auto offset = r.ptr(r.h + 72, size);
                const auto bytes = r.v.slice(offset, size).bytes;
                out.files.push_back({stem + ".uber", Bytes(bytes.begin(), bytes.end())});
            }
        }
    }
    return out;
}
std::string companion_blocker(const Package &p, const Asset &a)
{
    try
    {
        const auto doc = inspect_companion(p, a);
        return doc.native_export ? std::string{} : doc.blocker;
    }
    catch (const std::exception &e)
    {
        return e.what();
    }
}
}
