#include "formats/parallel_open.hpp"
#include "formats/audio.hpp"
#include "formats/file_stat_cache.hpp"
#include "formats/loudness.hpp"
#include "foundation/runtime_settings.hpp"
#include <atomic>
#include <map>
#include <bit>
#include <cmath>
#include <limits>
#include <set>
#include <algorithm>
#include <cctype>
#include <random>
#include <functional>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <mmsystem.h>
#include <mmreg.h>
#include <ks.h>
#include <ksmedia.h>
#pragma comment(lib, "winmm.lib")

namespace rsr
{
namespace
{
[[noreturn]] void bad(std::string_view s)
{
    throw Error("audio: " + std::string(s));
}
void shape(const AudioClip &c)
{
    if (!c.channels || !c.sample_rate || c.samples.empty() || c.samples.size() % c.channels)
        bad("invalid/empty PCM shape");
    if (c.samples.size() > (UINT32_MAX - 36) / 2)
        bad("PCM exceeds RIFF32 capacity");
}
void put(Bytes &b, std::size_t p, std::uint64_t x, unsigned n)
{
    for (unsigned i = 0; i < n; ++i)
        b.at(p + i) = static_cast<std::uint8_t>(x >> (i * 8));
}
bool code(View v, std::uint64_t p, std::string_view s)
{
    v.require(p, s.size());
    for (std::size_t i = 0; i < s.size(); ++i)
        if (v.u8(p + i) != static_cast<unsigned char>(s[i]))
            return false;
    return true;
}
std::int16_t quantize(double x)
{
    if (!std::isfinite(x))
        bad("nonfinite PCM sample");
    x = std::clamp(x, -1.0, 1.0);
    return static_cast<std::int16_t>(std::clamp(std::lround(x * 32768), -32768l, 32767l));
}
// Flat JSON list of every Play layer's weighted source choices, from the shared v40 selector walk.
std::string selectors(View data, std::uint64_t action, std::uint64_t length)
{
    std::string out = "[";
    bool first = true;
    for (const auto &layer : miles_v40_play_choices(data, action, length))
        for (const auto &[source, weight] : layer)
        {
            if (!first)
                out += ',';
            first = false;
            out += "{\"source_id\":" + std::to_string(source) + ",\"preview_weight\":" + std::to_string(weight) + "}";
        }
    return out + "]";
}
std::string event_json(const Package &p, const Asset &a)
{
    auto v = p.view();
    v.require(a.header.offset, 4);
    auto raw = v.u16(a.header.offset), stored = v.u16(a.header.offset + 2);
    v.require(a.data.offset, stored);
    std::string actions = "[";
    std::string blocker =
        audio_codec_path().empty()
            ? "Choose a compatible user-owned audio codec DLL to decode this event/source."
            : "Audio routing and source codec are validated on selection; unsupported profiles report their specific reason.";
    const auto packed = v.slice(a.data.offset, stored);
    const Bytes expanded = raw == stored ? Bytes{} : miles_event_actions(packed.bytes, raw);
    const View data = raw == stored ? packed : View{expanded};
    std::size_t at = 0;
    bool first = true;
    while (at < data.size())
    {
        auto tag = data.u8(at);
        auto n = miles_v40_action_length(data, at);
        if (!first)
            actions += ',';
        first = false;
        actions += "{\"tag\":" + std::to_string(tag & 15) + ",\"bytes\":" + std::to_string(n);
        if (!(tag & 15))
        {
            try
            {
                actions += ",\"source_choices\":" + selectors(data, at, n);
            }
            catch (const Error &e)
            {
                actions += ",\"selector_blocker\":" + json_string(e.what());
            }
        }
        actions += '}';
        at += static_cast<std::size_t>(n);
        if (tag & 16)
            break;
    }
    actions += ']';
    return "{\"schema\":\"resource-miles-event-v1\",\"name\":" + json_string(a.name) +
           ",\"source_offset\":" + std::to_string(a.header.offset) + ",\"raw_bytes\":" + std::to_string(raw) +
           ",\"stored_bytes\":" + std::to_string(stored) + ",\"actions\":" + actions +
           ",\"playback_blocker\":" + json_string(blocker) + "}\n";
}
void identity(const Package &p, const Asset &a)
{
    if (p.format != "audio" || a.index >= p.assets.size())
        bad("foreign audio asset");
    const auto &x = p.assets[a.index];
    if (x.guid != a.guid || x.name != a.name || x.type != a.type || x.version != a.version ||
        x.header.offset != a.header.offset || x.header.size != a.header.size || x.data.offset != a.data.offset ||
        x.data.size != a.data.size)
        bad("foreign audio asset identity/range");
}
}
double AudioClip::duration() const
{
    return channels && sample_rate ? double(samples.size() / channels) / sample_rate : 0;
}
AudioClip decode_wav(std::span<const std::uint8_t> bytes, std::string_view name)
{
    View v{bytes};
    v.require(0, 12);
    if (!code(v, 0, "RIFF") || !code(v, 8, "WAVE"))
        bad("requires RIFF/WAVE");
    std::uint64_t end = std::uint64_t(v.u32(4)) + 8;
    if (end < 12 || end > v.size())
        bad("truncated RIFF extent");
    std::uint64_t format = 0, format_size = 0, data = 0, data_size = 0;
    bool have_format = false, have_data = false;
    for (std::uint64_t p = 12; p < end;)
    {
        if (end - p < 8)
            bad("short WAV chunk");
        auto n = v.u32(p + 4);
        if (n > end - p - 8)
            bad("WAV chunk crosses RIFF extent");
        if (code(v, p, "fmt "))
        {
            if (have_format)
                bad("duplicate WAV format");
            have_format = true;
            format = p + 8;
            format_size = n;
        }
        else if (code(v, p, "data"))
        {
            if (have_data)
                bad("multiple data chunks unsupported");
            have_data = true;
            data = p + 8;
            data_size = n;
        }
        auto step = std::uint64_t(n) + 8 + (n & 1);
        if (step > end - p)
            bad("missing WAV chunk alignment");
        p += step;
    }
    if (!have_format || format_size < 16 || !have_data)
        bad("missing WAV format/data");
    auto tag = v.u16(format), channels = v.u16(format + 2), bits = v.u16(format + 14), align = v.u16(format + 12);
    auto rate = v.u32(format + 4), byte_rate = v.u32(format + 8);
    bool extended = tag == 0xfffe;
    if (extended)
    {
        if (format_size < 40 || v.u16(format + 16) < 22 || v.u16(format + 18) != bits)
            bad("unsupported extensible valid-bit layout");
        static constexpr unsigned char tail[] = {0, 0, 16, 0, 128, 0, 0, 170, 0, 56, 155, 113};
        for (unsigned i = 0; i < 12; ++i)
            if (v.u8(format + 28 + i) != tail[i])
                bad("unsupported WAV subformat GUID");
        auto subformat = v.u32(format + 24);
        if (subformat != 1 && subformat != 3)
            bad("unsupported WAV subformat");
        tag = static_cast<std::uint16_t>(subformat);
    }
    if (tag != 1 && tag != 3)
        bad("unsupported WAV codec tag " + std::to_string(tag));
    if (!channels || !rate || (tag == 1 && bits != 8 && bits != 16 && bits != 24 && bits != 32) ||
        (tag == 3 && bits != 32 && bits != 64))
        bad("unsupported WAV PCM profile");
    auto sample_bytes = bits / 8;
    if (align != channels * sample_bytes || std::uint64_t(rate) * align != byte_rate || !data_size || data_size % align)
        bad("inconsistent WAV frame alignment");
    AudioClip c;
    c.name = name;
    c.channels = channels;
    c.sample_rate = rate;
    c.samples.reserve(static_cast<std::size_t>(data_size / sample_bytes));
    for (std::uint64_t at = data; at < data + data_size; at += sample_bytes)
    {
        std::int16_t sample = 0;
        if (tag == 3)
        {
            double x = bits == 32 ? double(std::bit_cast<float>(v.u32(at))) : std::bit_cast<double>(v.u64(at));
            sample = quantize(x);
        }
        else if (bits == 8)
            sample = static_cast<std::int16_t>((int(v.u8(at)) - 128) * 256);
        else if (bits == 16)
            sample = std::bit_cast<std::int16_t>(v.u16(at));
        else if (bits == 24)
        {
            std::int32_t x =
                std::int32_t(v.u8(at)) | (std::int32_t(v.u8(at + 1)) << 8) | (std::int32_t(v.u8(at + 2)) << 16);
            if (x & 0x800000)
                x -= 0x1000000;
            sample = static_cast<std::int16_t>(x / 256);
        }
        else
            sample = static_cast<std::int16_t>(std::bit_cast<std::int32_t>(v.u32(at)) / 65536);
        c.samples.push_back(sample);
    }
    if (tag != 1 || bits != 16)
        c.warnings.push_back(
            "Converted to 16 bit. The source has a higher precision.");
    if (extended)
        c.warnings.push_back("The speaker assignment of this WAV is not used.");
    shape(c);
    return c;
}
Bytes encode_wav(const AudioClip &c)
{
    shape(c);
    Bytes b(44 + c.samples.size() * 2);
    auto word = [&](std::size_t p, std::string_view s) {
        for (std::size_t i = 0; i < s.size(); ++i)
            b[p + i] = static_cast<std::uint8_t>(s[i]);
    };
    word(0, "RIFF");
    put(b, 4, b.size() - 8, 4);
    word(8, "WAVEfmt ");
    put(b, 16, 16, 4);
    put(b, 20, 1, 2);
    put(b, 22, c.channels, 2);
    put(b, 24, c.sample_rate, 4);
    put(b, 28, std::uint64_t(c.sample_rate) * c.channels * 2, 4);
    put(b, 32, c.channels * 2, 2);
    put(b, 34, 16, 2);
    word(36, "data");
    put(b, 40, c.samples.size() * 2, 4);
    for (std::size_t i = 0; i < c.samples.size(); ++i)
        put(b, 44 + i * 2, std::bit_cast<std::uint16_t>(c.samples[i]), 2);
    return b;
}
ExportResult export_audio(const AudioClip &c, std::string_view name)
{
    auto path = checked_relative(name.empty() ? "audio/clip.wav" : name);
    path.replace_extension(".wav");
    ExportResult out;
    out.files.push_back({path_text(path), encode_wav(c)});
    out.warnings = c.warnings;
    return out;
}
namespace
{
using LegacyOffset = std::uint64_t;
void legacy_inventory(Package &p)
{
    const auto v = p.view();
    p.version = 13;
    const LegacyOffset strings = v.u32(0x70), events = v.u32(0x68);
    for (const bool source : {false, true})
    {
        const LegacyOffset directory = v.u32(source ? 0x40 : 0x60), count = v.u32(source ? 0xa0 : 0xa8);
        v.require(directory, count * 8);
        std::set<unsigned> locales;
        if (source)
            for (const auto &item :
                 fs::directory_iterator(p.path.parent_path().empty() ? fs::path(".") : p.path.parent_path()))
            {
                const auto file = item.path();
                if (file.extension() != ".mstr" || !file.stem().native().starts_with(p.path.stem().native()) ||
                    !item.is_regular_file() || item.file_size() < 24)
                    continue;
                const auto head = read_companion_range(file, 0, 24);
                View h{head};
                if (h.u32(0) == 0x43535452 && h.u16(4) == 2 && h.u16(6) != 0xffff)
                    locales.insert(h.u16(6));
            }
        for (LegacyOffset i = 0; i < count; ++i)
        {
            const auto entry = directory + 8 * i;
            const auto tag = v.u32(entry + 4);
            Asset a;
            a.index = p.assets.size();
            a.version = 13;
            a.name = v.cstring(strings + v.u32(entry), size_t(v.size()));
            a.type = source ? "miles_source" : "miles_event";
            if (source)
            {
                const LegacyOffset slot = tag & 0x7fffffffu;
                const LegacyOffset base = v.u32(0x48), localized = v.u32(0x9c), limit = v.u32(0x58);
                if (localized > count)
                    bad("legacy source count");
                if (tag >> 31)
                {
                    if (slot >= localized)
                        bad("legacy language slot");
                    const auto start = v.u32(0x50) ? LegacyOffset(v.u32(0x50)) : base + (count - localized) * 88;
                    for (const auto language : locales)
                    {
                        const auto at = start + (localized * language + slot) * 88;
                        if (at + 88 > limit)
                            continue;
                        v.require(at, 88);
                        if (v.u16(at + 80) != language || v.u32(at + 16) != v.u32(entry))
                            continue;
                        Asset localized_source = a;
                        localized_source.header = {at, 88};
                        localized_source.guid = at;
                        localized_source.native_export = true;
                        localized_source.index = p.assets.size();
                        p.assets.push_back(std::move(localized_source));
                    }
                    if (p.assets.size() != a.index)
                        continue;
                    a.blocker = "No matching localized stream";
                    a.guid = entry;
                    a.header = {entry, 8};
                }
                else
                {
                    if (slot >= count - localized)
                        bad("legacy source slot");
                    const auto at = base + slot * 88;
                    v.require(at, 88);
                    a.guid = at;
                    a.header = {at, 88};
                }
            }
            else
            {
                const auto start = events + tag;
                auto at = start;
                for (;;)
                {
                    v.require(at, 4);
                    const auto flags = v.u8(at);
                    const auto size = (flags & 15) == 10 ? 4 : v.u8(at + 1) * 4;
                    if (!size)
                        bad("empty legacy action");
                    v.require(at, size);
                    at += size;
                    if (flags & 16)
                        break;
                }
                a.guid = start;
                a.header = {start, at - start};
            }
            a.native_export = a.blocker.empty();
            p.assets.push_back(std::move(a));
        }
    }
}
ExportResult legacy_export(const Package &p, const Asset &a, bool raw)
{
    const auto v = p.view();
    const auto at = a.header.offset;
    const auto path = "miles13/" + a.type + "/" + std::to_string(a.index);
    ExportResult out;
    if (a.type == "miles_event")
    {
        const auto bytes = v.slice(at, a.header.size).bytes;
        if (raw)
        {
            out.files.push_back({path + ".event.raw", Bytes(bytes.begin(), bytes.end())});
            return out;
        }
        std::string text = "{\"version\":13,\"name\":" + json_string(a.name) + ",\"actions\":[";
        for (LegacyOffset pos = 0; pos < bytes.size();)
        {
            const auto kind = bytes[pos] & 15;
            const auto size = kind == 10 ? 4 : bytes[pos + 1] * 4;
            if (pos)
                text += ',';
            text += "{\"opcode\":" + std::to_string(kind) + ",\"nativeBytes\":\"";
            for (int i = 0; i < size; ++i)
            {
                const auto b = bytes[pos + i];
                constexpr char hex[] = "0123456789abcdef";
                text += hex[b >> 4];
                text += hex[b & 15];
            }
            text += "\"}";
            pos += size;
        }
        text += "]}";
        out.files.push_back({path + ".event.json", Bytes(text.begin(), text.end())});
        out.warnings.push_back("Its actions still refer to the bank it came from.");
        return out;
    }
    if (!a.native_export)
        throw Error(a.blocker);
    const LegacyOffset total = v.u32(at + 40), resident = v.u32(at + 48), prefix = v.u64(at + 56),
                       tail = v.u64(at + 64);
    if (resident < 24 || resident > total)
        bad("legacy source extent");
    Bytes result;
    for (const auto &item : fs::directory_iterator(p.path.parent_path().empty() ? fs::path(".") : p.path.parent_path()))
    {
        const auto file = item.path();
        if (file.extension() != ".mstr" || !file.stem().native().starts_with(p.path.stem().native()) ||
            !item.is_regular_file())
            continue;
        const auto length = item.file_size();
        if (length < 24)
            continue;
        const auto head = read_companion_range(file, 0, 24);
        View h{head};
        if (h.u32(0) != 0x43535452 || h.u16(4) != 2 || h.u16(6) != v.u16(at + 80))
            continue;
        const LegacyOffset base = h.u32(8);
        if (base > length || prefix > base || resident > base - prefix)
            continue;
        if (total > resident && (tail > length - base || total - resident > length - base - tail))
            continue;
        auto data = read_companion_range(file, prefix, resident);
        View b{data};
        if (b.u32(0) != 0x42434631 || b.u8(4) != 2 || b.u16(6) != v.u16(at + 20) || b.u32(8) != v.u32(at + 52) ||
            b.u32(16) != total)
            continue;
        if (total > resident)
        {
            const auto more = read_companion_range(file, base + tail, total - resident);
            data.insert(data.end(), more.begin(), more.end());
        }
        View full{data};
        LegacyOffset pos = 24 + 2 * full.u16(20);
        if (pos >= total)
            bad("legacy BCF seek table");
        while (pos < total)
        {
            full.require(pos, 4);
            if (full.u16(pos) != 0x9999)
                bad("legacy BCF sync");
            auto size = full.u16(pos + 2);
            pos += 4;
            if (size == 0xffff)
            {
                full.require(pos, 4);
                size = full.u16(pos);
                pos += 4;
            }
            if (!size || size > full.u16(12) || size > total - pos)
                bad("legacy BCF packet");
            pos += size;
        }
        if (!result.empty() && data != result)
            bad("ambiguous legacy stream");
        result = std::move(data);
    }
    if (result.empty())
        bad("no matching legacy stream");
    out.files.push_back({path + ".bcf", std::move(result)});
    return out;
}
}
Package open_audio_package(const fs::path &path)
{
    Package p;
    p.path = path;
    p.format = "audio";
    p.storage = make_storage(read_file(path));
    auto v = p.view();
    if (v.size() >= 12 && code(v, 0, "RIFF") && code(v, 8, "WAVE"))
    {
        auto clip = decode_wav(v.bytes, path_text(path.filename()));
        Asset a;
        a.index = 0;
        a.name = clip.name;
        a.type = "wav";
        a.version = 1;
        a.header = {0, 12};
        a.data = {0, v.size()};
        a.native_export = true;
        p.assets.push_back(std::move(a));
        p.warnings = clip.warnings;
        return p;
    }
    v.require(0, 200);
    if (v.u32(0) == 0x43424e4b && v.u32(4) == 13)
    {
        legacy_inventory(p);
        return p;
    }
    if (v.u32(0) != 0x43424e4b || v.u32(4) != 40)
        bad("only WAV or Miles bank v13/v40 is supported");
    p.version = 40;
    auto_configure_audio_codec(path);
    auto names = v.u64(0x68), events = v.u64(0x70), strings = v.u64(0x80);
    auto count = v.u32(0xb0);
    v.require(names, std::uint64_t(count) * 8);
    v.require(strings, 1);
    const std::string blocker =
        audio_codec_path().empty()
            ? "Choose a compatible user-owned audio codec DLL for event/source playback."
            : "Decoded on selection; unsupported event routing and source codec profiles are reported individually.";
    p.assets.resize(count);
    constexpr std::size_t slice = 1024;
    parallel_for_budgeted((std::size_t(count) + slice - 1) / slice, {}, 0, [&](std::size_t part) {
        for (std::size_t i = part * slice; i < std::min<std::size_t>(count, (part + 1) * slice); ++i)
        {
            auto entry = names + i * 8;
            auto name_at = strings + v.u32(entry);
            if (name_at < strings)
                bad("Miles name overflow");
            auto event_at = events + v.u32(entry + 4);
            if (event_at < events)
                bad("Miles event overflow");
            v.require(event_at, 4);
            auto raw = v.u16(event_at), stored = v.u16(event_at + 2);
            if (!raw || !stored || stored > raw)
                bad("invalid Miles event length");
            v.require(event_at + 4, stored);
            Asset &a = p.assets[i];
            a.index = i;
            a.guid = event_at;
            a.type = "miles_event";
            a.version = 40;
            a.name = v.cstring(name_at, 1024);
            a.header = {event_at, 4};
            a.data = {event_at + 4, stored};
            a.native_export = true;
            a.blocker = blocker;
        }
    });
    for (auto &source : miles_source_assets(p))
    {
        source.index = p.assets.size();
        p.assets.push_back(std::move(source));
    }
    return p;
}
AudioClip legacy_event_clip(const Package &, const Asset &);
AudioClip legacy_clip(const Package &p, const Asset &a)
{
    if (a.type == "miles_event")
        return legacy_event_clip(p, a);
    const auto encoded = legacy_export(p, a, false);
    return decode_miles_legacy_source(encoded.files.at(0).bytes, p.path, a.name);
}
// Picks 1 source per play action: pools by authored weight, switches likewise (no game state outside the game).
void legacy_selector(const Package &p, std::uint64_t base, std::uint64_t offset, std::mt19937 &random,
                     std::set<std::uint64_t> &active, std::vector<std::string> &names)
{
    const auto v = p.view();
    const auto at = base + offset;
    v.require(at, 4);
    const auto kind = v.u8(at);
    if (!active.insert(offset).second)
        bad("cyclic source selector");
    if (kind == 1)
    {
        v.require(at, 40);
        names.push_back(v.cstring(std::uint64_t(v.u32(0x70)) + v.u32(at + 0x20), std::size_t(v.size())));
    }
    else if (kind == 0 || kind == 3)
    {
        const auto count = v.u8(at + 3);
        v.require(at, 8 + 4 * std::uint64_t(count));
        std::vector<double> weights;
        double total = 0;
        for (unsigned i = 0; i < count; ++i)
        {
            const auto child = at + v.u32(at + 8 + 4 * i);
            v.require(child, 4);
            weights.push_back(v.u8(child + 1));
            total += weights.back();
        }
        if (count)
        {
            if (total <= 0)
                weights.assign(count, 1);
            std::discrete_distribution<int> pick(weights.begin(), weights.end());
            legacy_selector(p, base, offset + v.u32(at + 8 + 4 * pick(random)), random, active, names);
        }
    }
    else if (kind != 2)
        bad("unsupported source selector kind " + std::to_string(kind));
    active.erase(offset);
}
void legacy_event_sources(const Package &p, const Asset &a, std::mt19937 &random, std::set<std::uint64_t> &active,
                          std::vector<std::string> &names)
{
    const auto v = p.view();
    if (!active.insert(a.header.offset).second)
        return;
    const auto end = a.header.offset + a.header.size;
    for (auto at = a.header.offset; at < end;)
    {
        const auto kind = v.u8(at) & 15;
        const std::uint64_t size = kind == 10 ? 4 : v.u8(at + 1) * 4;
        if (!size || size > end - at)
            bad("invalid legacy action size");
        if (kind == 0)
        {
            std::set<std::uint64_t> selectors;
            legacy_selector(p, v.u32(0x80), v.u32(at + 0x3c), random, selectors, names);
        }
        else if (kind == 8 && size == 12 && v.u32(at + 8) != 0xffffffffu)
        {
            auto child = v.cstring(std::uint64_t(v.u32(0x70)) + v.u32(at + 8), std::size_t(v.size()));
            if (const auto slash = child.rfind('/'); slash != std::string::npos)
                child.erase(0, slash + 1);
            for (const auto &other : p.assets)
                if (other.type == "miles_event" &&
                    std::ranges::equal(other.name, child, [](unsigned char x, unsigned char y) {
                        return std::tolower(x) == std::tolower(y);
                    }))
                {
                    legacy_event_sources(p, other, random, active, names);
                    break;
                }
        }
        at += size;
    }
    active.erase(a.header.offset);
}
AudioClip legacy_event_clip(const Package &p, const Asset &a)
{
    std::mt19937 random{std::random_device{}()};
    std::set<std::uint64_t> active;
    std::vector<std::string> names;
    legacy_event_sources(p, a, random, active, names);
    std::vector<AudioMixPart> parts;
    for (const auto &name : names)
    {
        const auto found = std::ranges::find_if(p.assets, [&](const Asset &other) {
            return other.type == "miles_source" && other.native_export && other.name == name;
        });
        if (found == p.assets.end())
            bad("event source is missing from the bank: " + name);
        parts.push_back({legacy_clip(p, *found)});
    }
    if (parts.empty())
        bad("this event plays no sound");
    auto out = parts.size() == 1 ? std::move(parts[0].clip) : mix_audio_clips(parts);
    out.name = a.name;
    return out;
}
// An event is silent only when no play action, pool branch or child event can
// reach a sound source. Anything that cannot be read counts as audible.
std::vector<bool> audio_silent_events(const Package &p)
{
    constexpr std::uint32_t none = 0xffffffffu;
    std::vector<bool> silent(p.assets.size(), false);
    if (p.version != 13 && p.version != 40)
        return silent;
    const auto v = p.view();
    const auto key = [](std::string name) {
        if (const auto slash = name.rfind('/'); slash != std::string::npos)
            name.erase(0, slash + 1);
        for (auto &c : name)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return name;
    };
    std::map<std::string, std::size_t> events;
    for (std::size_t i = 0; i < p.assets.size(); ++i)
        if (p.assets[i].type == "miles_event")
            events.emplace(key(p.assets[i].name), i);
    std::vector<std::vector<std::size_t>> parents(p.assets.size());
    std::vector<std::size_t> audible;
    for (const auto &[unused, index] : events)
    {
        const auto &a = p.assets[index];
        silent[index] = true;
        bool sound = false;
        const auto child = [&](std::uint64_t string) {
            const auto found = events.find(key(v.cstring(string)));
            if (found == events.end())
                sound = true;
            else
                parents[found->second].push_back(index);
        };
        try
        {
            if (p.version == 13)
            {
                const auto trees = v.u32(0x80);
                for (std::uint64_t at = a.header.offset, end = at + a.header.size; at < end && !sound;)
                {
                    const auto kind = v.u8(at) & 15;
                    const std::uint64_t size = kind == 10 ? 4 : v.u8(at + 1) * 4;
                    if (!size || size > end - at)
                    {
                        sound = true;
                        break;
                    }
                    if (kind == 0)
                    {
                        std::vector<std::uint64_t> open{v.u32(at + 0x3c)};
                        std::set<std::uint64_t> seen;
                        // Selector child offsets are relative to their parent selector.
                        while (!open.empty() && !sound)
                        {
                            const auto offset = open.back();
                            open.pop_back();
                            if (!seen.insert(offset).second)
                                continue;
                            const auto node = trees + offset;
                            const auto type = v.u8(node);
                            if (type == 1)
                                sound = true;
                            else if (type == 0 || type == 3)
                                for (std::uint64_t i = 0, count = v.u8(node + 3); i < count; ++i)
                                    open.push_back(offset + v.u32(node + 8 + 4 * i));
                            else if (type != 2)
                                sound = true;
                        }
                    }
                    else if (kind == 8 && size == 12 && v.u32(at + 8) != none)
                        child(std::uint64_t(v.u32(0x70)) + v.u32(at + 8));
                    at += size;
                }
            }
            else
            {
                const std::uint64_t raw = v.u16(a.header.offset), stored = v.u16(a.header.offset + 2);
                Bytes expanded;
                if (raw != stored)
                    expanded = miles_event_actions(v.slice(a.data.offset, stored).bytes, raw);
                const View data = raw != stored ? View{expanded} : v.slice(a.data.offset, stored);
                for (std::uint64_t at = 0; at < raw && !sound;)
                {
                    const auto tag = data.u8(at);
                    const auto length = miles_v40_action_length(data, at); // unreadable counts as audible (catch)
                    const auto action = data.slice(at, length);
                    if ((tag & 15) == 0)
                    {
                        for (const auto &layer : miles_v40_play_choices(data, at, length))
                            for (const auto &choice : layer)
                                sound = sound || choice.first != none;
                    }
                    else if ((tag & 15) == 8)
                        for (std::uint64_t i = 0, count = action.u8(4); i < count; ++i)
                            child(v.u64(0x80) + action.u32(12 + 4 * i));
                    at += length;
                    if (tag & 16)
                        break;
                }
            }
        }
        catch (const std::exception &)
        {
            sound = true;
        }
        if (sound)
        {
            silent[index] = false;
            audible.push_back(index);
        }
    }
    while (!audible.empty())
    {
        const auto index = audible.back();
        audible.pop_back();
        for (const auto parent : parents[index])
            if (silent[parent])
            {
                silent[parent] = false;
                audible.push_back(parent);
            }
    }
    return silent;
}
AudioClip audio_clip(const Package &p, const Asset &a)
{
    identity(p, a);
    if (p.version == 13)
        return legacy_clip(p, a);
    if (a.type == "miles_source")
        return decode_miles_source(p, a);
    if (a.type == "miles_event")
        return decode_miles_event(p, a);
    if (a.type != "wav")
        bad(a.blocker.empty() ? "audio codec unavailable" : a.blocker);
    return decode_wav(p.view().bytes, a.name);
}
ExportResult export_audio_asset(const Package &p, const Asset &a, bool raw)
{
    identity(p, a);
    if (p.version == 13)
    {
        if (raw || a.type != "miles_source")
            return legacy_export(p, a, raw);
        auto out = export_audio(legacy_clip(p, a), a.name);
        out.files.at(0).path = "miles13/" + a.type + "/" + std::to_string(a.index) + ".wav";
        return out;
    }
    if (a.type == "miles_source")
        return export_miles_source(p, a, raw);
    const bool decoder = !audio_codec_path().empty();
    if (a.type == "miles_event" && !raw && decoder && miles_event_plays_sound(p, a))
        return export_audio(decode_miles_event(p, a), a.name);
    if (a.type == "wav")
    {
        if (!raw)
            return export_audio(audio_clip(p, a), a.name);
        return {{{path_text(checked_relative(a.name)), p.storage->to_bytes()}}, {}};
    }
    ExportResult out;
    auto path = path_text(checked_relative(a.name));
    if (raw)
    {
        auto bytes = p.view().slice(a.header.offset, a.header.size + a.data.size).bytes;
        out.files.push_back({path + ".miles-event.raw", Bytes(bytes.begin(), bytes.end())});
        out.warnings.push_back(
            "This is the encoded event as it is in the bank. It cannot be played on its own.");
    }
    else
    {
        auto text = event_json(p, a);
        out.files.push_back({path + ".event.json", Bytes(text.begin(), text.end())});
        out.warnings.push_back(decoder ? "This event plays no sound; its settings were exported." : a.blocker);
    }
    return out;
}

// Original waveOut adapter, extended with the authored Alpha seek/whole-clip
// loop contract. Seeking retains decoded PCM and paused state.
class AudioPlayer::Impl
{
  public:
    HWAVEOUT device = nullptr;
    // waveOut takes a DWORD byte length per buffer, so long clips are queued as consecutive
    // block-aligned buffers; a whole-clip loop spans them with BEGINLOOP on the first and ENDLOOP on the last.
    std::vector<WAVEHDR> headers;
    std::vector<std::int16_t> samples;
    std::uint32_t rate = 0;
    std::uint16_t channels = 0;
    std::size_t first_frame = 0;
    // The device reports a 32-bit sample counter; position() widens it by counting wraps.
    mutable std::uint32_t last_sample = 0;
    mutable std::uint64_t sample_high = 0;
    float gain = 1;
    bool paused = false, loop = false;
    std::size_t frames() const { return channels ? samples.size() / channels : 0; }
    bool done() const { return !headers.empty() && (headers.back().dwFlags & WHDR_DONE); }
    void release()
    {
        if (device)
        {
            waveOutReset(device);
            for (auto &header : headers)
                if (header.dwFlags & WHDR_PREPARED)
                    waveOutUnprepareHeader(device, &header, sizeof(header));
            waveOutClose(device);
            device = nullptr;
        }
        headers.clear();
        last_sample = 0;
        sample_high = 0;
    }
    void stop()
    {
        release();
        samples.clear();
        first_frame = 0;
        rate = 0;
        channels = 0;
        paused = false;
    }
    void submit(std::size_t frame, bool preserve_pause)
    {
        release();
        first_frame = std::min(frame, frames());
        paused = preserve_pause;
        if (first_frame >= frames())
            return;
        WAVEFORMATEXTENSIBLE format{};
        auto &f = format.Format;
        f.wFormatTag = WAVE_FORMAT_PCM;
        f.nChannels = channels;
        f.nSamplesPerSec = rate;
        f.wBitsPerSample = 16;
        f.nBlockAlign = WORD(channels * 2);
        f.nAvgBytesPerSec = rate * f.nBlockAlign;
        if (channels > 2)
        {
            // Windows refuses plain PCM above stereo: it has to be told which speaker each channel belongs to.
            f.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
            f.cbSize = sizeof(format) - sizeof(f);
            format.Samples.wValidBitsPerSample = f.wBitsPerSample;
            format.dwChannelMask = channels == 3   ? KSAUDIO_SPEAKER_STEREO | SPEAKER_FRONT_CENTER
                                   : channels == 4 ? KSAUDIO_SPEAKER_QUAD
                                   : channels == 5 ? KSAUDIO_SPEAKER_QUAD | SPEAKER_FRONT_CENTER
                                   : channels == 6 ? KSAUDIO_SPEAKER_5POINT1
                                   : channels == 8 ? KSAUDIO_SPEAKER_7POINT1_SURROUND
                                                   : KSAUDIO_SPEAKER_DIRECTOUT;
            format.SubFormat = {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}}; // PCM
        }
        auto error = waveOutOpen(&device, WAVE_MAPPER, &f, 0, 0, CALLBACK_NULL);
        if (error)
        {
            char reason[MAXERRORLENGTH]{};
            waveOutGetErrorTextA(error, reason, sizeof reason);
            bad("Windows cannot play this sound (" + std::to_string(channels) + " channels, " + std::to_string(rate) +
                " Hz): " + reason);
        }
        const std::size_t chunk_frames = std::numeric_limits<DWORD>::max() / f.nBlockAlign;
        const std::size_t total = frames() - first_frame;
        headers.resize((total + chunk_frames - 1) / chunk_frames);
        for (std::size_t i = 0; i < headers.size(); ++i)
        {
            const std::size_t at = first_frame + i * chunk_frames, count = std::min(chunk_frames, frames() - at);
            auto &header = headers[i];
            header.lpData = reinterpret_cast<char *>(samples.data() + at * channels);
            header.dwBufferLength = DWORD(count * f.nBlockAlign);
        }
        // Native waveOut loops the entire PCM only when beginning at frame zero.
        // A seeked tail finishes once; the panel restarts the entire clip thereafter.
        if (loop && !first_frame)
        {
            headers.front().dwFlags |= WHDR_BEGINLOOP;
            headers.front().dwLoops = UINT_MAX;
            headers.back().dwFlags |= WHDR_ENDLOOP;
        }
        for (auto &header : headers)
            if (waveOutPrepareHeader(device, &header, sizeof(header)) || waveOutWrite(device, &header, sizeof(header)))
            {
                release();
                bad("Windows PCM submission failed");
            }
        auto v = DWORD(gain * 65535);
        waveOutSetVolume(device, v | (v << 16));
        if (paused)
            waveOutPause(device);
    }
    // Frames played since submit, widened past the device's 32-bit counter.
    std::uint64_t played(std::uint32_t sample) const
    {
        if (sample < last_sample)
            sample_high += std::uint64_t(1) << 32;
        last_sample = sample;
        return sample_high | sample;
    }
    ~Impl() { stop(); }
};
namespace
{
float clamp_gain(double gain)
{
    return std::isfinite(gain) ? float(std::clamp(gain, 0., 1.)) : 0;
}
std::atomic<float> &shared_volume()
{
    static std::atomic<float> gain{clamp_gain(runtime_setting("preview_volume", 1))};
    return gain;
}
}
float preview_volume()
{
    return shared_volume();
}
void preview_volume(float gain, bool save)
{
    shared_volume() = clamp_gain(gain);
    if (save)
        save_runtime_setting("preview_volume", shared_volume());
}
float preview_level(const AudioClip &c)
{
    shape(c);
    std::vector<float> mono(c.samples.size() / c.channels);
    int top = 0;
    for (std::size_t i = 0; i < mono.size() * c.channels; ++i)
    {
        const int v = c.samples[i];
        top = std::max(top, std::abs(v));
        mono[i / c.channels] += float(v) / 32768 / c.channels;
    }
    const double loudness = measure_loudness(mono, int(c.sample_rate), c.duration());
    if (!top || loudness <= -70) // below the gate of the measure: silence, or too little to compare
        return 1;
    const double wanted = std::pow(10, (runtime_setting("preview_loudness_lufs", -23) - loudness) / 20);
    return float(std::min(wanted, 32767. / top));
}
AudioPlayer::AudioPlayer() : impl_(std::make_unique<Impl>())
{
    impl_->gain = preview_volume();
}
AudioPlayer::~AudioPlayer() = default;
void AudioPlayer::play(const AudioClip &c, float level)
{
    shape(c);
    auto &x = *impl_;
    x.stop();
    x.samples = c.samples;
    if (level != 1)
        for (auto &v : x.samples)
            v = std::int16_t(std::clamp(std::lround(v * level), -32768l, 32767l));
    x.rate = c.sample_rate;
    x.channels = c.channels;
    x.submit(0, false);
}
void AudioPlayer::stop()
{
    impl_->stop();
}
void AudioPlayer::pause()
{
    if (impl_->device)
    {
        if (waveOutPause(impl_->device))
            bad("pause failed");
        impl_->paused = true;
    }
}
void AudioPlayer::resume()
{
    if (impl_->device)
    {
        if (waveOutRestart(impl_->device))
            bad("resume failed");
        impl_->paused = false;
    }
}
bool AudioPlayer::playing() const
{
    return impl_->device && !impl_->paused && !impl_->done();
}
bool AudioPlayer::paused() const
{
    return impl_->paused && !impl_->samples.empty();
}
bool AudioPlayer::finished() const
{
    return !impl_->samples.empty() && (!impl_->device || impl_->done());
}
double AudioPlayer::position() const
{
    auto &x = *impl_;
    if (!x.rate)
        return 0;
    if (!x.device)
        return double(x.first_frame) / x.rate;
    MMTIME time{};
    time.wType = TIME_SAMPLES;
    if (waveOutGetPosition(x.device, &time, sizeof(time)) || time.wType != TIME_SAMPLES)
        return double(x.first_frame) / x.rate;
    auto frames = x.played(time.u.sample);
    const auto tail = x.frames() - x.first_frame;
    if (x.loop && !x.first_frame && tail)
        frames %= tail;
    return double(std::min<std::uint64_t>(x.first_frame + frames, x.frames())) / x.rate;
}
void AudioPlayer::seek(double seconds)
{
    auto &x = *impl_;
    if (x.samples.empty() || !std::isfinite(seconds))
        return;
    const auto frame = std::size_t(std::clamp(seconds, 0.0, double(x.frames()) / x.rate) * x.rate);
    x.submit(frame, x.paused);
}
void AudioPlayer::looping(bool enabled)
{
    auto &x = *impl_;
    if (x.loop == enabled)
        return;
    const auto cursor = position();
    x.loop = enabled;
    if (x.device)
        seek(cursor);
}
bool AudioPlayer::looping() const
{
    return impl_->loop;
}
float AudioPlayer::volume() const
{
    return impl_->gain;
}
void AudioPlayer::volume(float gain)
{
    impl_->gain = clamp_gain(gain);
    if (impl_->device)
    {
        auto v = static_cast<DWORD>(impl_->gain * 65535);
        if (waveOutSetVolume(impl_->device, v | (v << 16)))
            bad("Windows stream volume unavailable");
    }
}
}
