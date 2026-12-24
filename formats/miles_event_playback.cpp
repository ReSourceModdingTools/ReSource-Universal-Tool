#include "formats/miles_event_playback.hpp"
#include "formats/audio.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <functional>
#include <limits>
#include <unordered_map>
namespace rsr
{
void MilesEventPlayback::Value::add(float value)
{
    if (!std::isfinite(value))
        return;
    low = set ? std::min(low, value) : value;
    high = set ? std::max(high, value) : value;
    set = true;
}
void MilesEventPlayback::Value::add(const Value &other)
{
    driven |= other.driven;
    if (other.set)
        add(other.low), add(other.high);
}
Bytes expand_miles_v40_event(View packed, std::size_t size)
{
    Bytes out;
    out.reserve(size);
    std::uint64_t at = 0;
    const auto byte = [&]() -> std::size_t { return packed.u8(at++); };
    const auto distance = [&] {
        const auto value = packed.u16(at);
        at += 2;
        return std::size_t(value);
    };
    const auto extension = [&] {
        auto value = byte();
        if (value >= 0xc0)
            for (const int shift : {6, 13, 20, 27})
            {
                const auto next = byte();
                value += next << shift;
                if (next < 0x80)
                    break;
            }
        return value;
    };
    while (out.size() < size)
    {
        const auto token = byte();
        auto literals = token & 15;
        if (literals == 15)
            literals += extension();
        if (literals == 9)
            literals = std::min(literals, size - out.size());
        if (literals > size - out.size())
            throw Error("Miles event literal run is too long");
        const auto run = packed.slice(at, literals).bytes;
        out.insert(out.end(), run.begin(), run.end());
        at += literals;
        if (out.size() == size)
            break;
        std::size_t offset = 0, length = 0;
        if (const auto match = token >> 4; match < 15)
        {
            offset = distance();
            length = match + 4;
        }
        else if (const auto control = byte(); control & 0x80)
        {
            offset = control & 7;
            length = (control & 127) / 8 + 4;
            if (length == 19)
                length += extension();
        }
        else
        {
            offset = distance();
            length = control + 19;
            if (control == 127)
                length += extension();
        }
        if (!offset || offset > out.size() || length > size - out.size())
            throw Error("Miles event match is outside the event");
        for (std::size_t i = 0; i < length; ++i)
            out.push_back(out[out.size() - offset]);
    }
    if (at != packed.size())
        throw Error("Miles event has trailing bytes");
    return out;
}
MilesEventPlayback miles_v40_playback(View data, const std::function<std::string(std::uint32_t)> &name,
                                      std::vector<std::string> &nested)
{
    MilesEventPlayback out;
    const auto real = [&](std::uint64_t at) { return std::bit_cast<float>(data.u32(at)); };
    for (std::uint64_t at = 0; at + 4 <= data.size();)
    {
        const auto tag = data.u8(at);
        const auto length = miles_v40_action_length(data, at);
        const auto action = data.slice(at, length);
        if (const auto kind = tag & 15; kind == 0)
        {
            action.require(0, 0x80);
            out.plays = true;
            // Bits of the flag word say the field holds an expression reference instead of a number.
            const auto flags = action.u32(0x7c);
            const auto take = [&](MilesEventPlayback::Value &value, unsigned offset, unsigned driven) {
                if (flags & driven)
                    value.driven = true;
                else
                    value.add(real(at + offset));
            };
            take(out.gain_db, 0x3c, 1);
            take(out.pitch_semitones, 0x38, 4);
            take(out.delay_ms, 0x50, 0);
            if (const auto spread = real(at + 8); std::isfinite(spread))
                out.gain_random_db = std::max(out.gain_random_db, spread);
            if (const auto spread = real(at + 0xc); std::isfinite(spread))
                out.pitch_random_semitones = std::max(out.pitch_random_semitones, spread);
            const std::uint64_t groups = 4ull * action.u16(0x72), table = 4ull * action.u16(0x7a);
            for (unsigned g = 0; g < action.u8(0x61); ++g)
            {
                const auto group = groups + 4ull * action.u16(table + 2ull * g);
                const auto samples = action.u32(group + 0x40), repeats = action.u32(group + 0x44);
                if (!samples || !repeats)
                    out.loops = true;
                else
                    out.repeats = std::max<std::uint32_t>(
                        out.repeats, std::uint32_t(std::min<std::uint64_t>(std::uint64_t(samples) * repeats,
                                                                          std::numeric_limits<std::uint32_t>::max())));
            }
        }
        else if (kind == 8)
        {
            action.require(0, 12);
            const unsigned count = action.u8(4);
            action.require(12, 4ull * count);
            for (unsigned i = 0; i < count; ++i)
                if (const auto ref = action.u32(12 + 4ull * i); !(ref & 0x80000000u))
                    nested.push_back(name(ref));
        }
        else if (kind == 13 && length >= 0x14)
        {
            // The largest float is how the bank writes "no limit".
            if (const auto limit = real(at + 0x10);
                std::isfinite(limit) && limit > 0 && limit < std::numeric_limits<float>::max())
                out.max_distance = limit;
        }
        at += length;
        if (tag & 16)
            break;
    }
    return out;
}
MilesBankPlayback read_miles_bank_playback(const fs::path &path)
{
    MilesBankPlayback out;
    const auto header_bytes = read_range(path, 0, 200);
    const View header{header_bytes};
    if (header.u32(0) != 0x43424e4b || header.u32(4) != 40)
        throw Error("Expected Miles v40");
    const std::uint64_t size = fs::file_size(path), count = header.u32(0xb0), strings = header.u64(0x80),
                        events = header.u64(0x70), directory = header.u64(0x68);
    if (strings > size || events > size || directory > size || count > (size - directory) / 8)
        throw Error("Invalid bank bounds");
    const auto table_bytes = read_range(path, directory, 8 * count);
    const View table{table_bytes};
    std::uint64_t last = 0;
    for (std::uint64_t i = 0; i < count; ++i)
        last = std::max<std::uint64_t>(last, table.u32(8 * i + 4));
    // An event is its 2 u16 sizes and at most that many bytes.
    const auto event_bytes = read_range(
        path, events, std::min<std::uint64_t>(size - events, last + 4 + std::numeric_limits<std::uint16_t>::max()));
    const auto pool_bytes = read_range(path, strings, size - strings);
    const View data{event_bytes}, pool{pool_bytes};
    const auto text = [&](std::uint32_t at) { return std::string(pool.cstring(at, 1024)); };
    struct Row
    {
        MilesEventPlayback own;
        std::vector<std::string> nested;
        int state = 0; // 1 while its nested events are being added, 2 when complete
    };
    std::vector<Row> rows(count);
    std::vector<std::string> names(count);
    std::vector<bool> good(count);
    std::unordered_map<std::string, std::size_t> index;
    for (std::size_t i = 0; i < count; ++i)
        try
        {
            names[i] = text(table.u32(8 * i));
            const std::uint64_t at = table.u32(8 * i + 4);
            const auto raw = data.u16(at), stored = data.u16(at + 2);
            const auto packed = data.slice(at + 4, stored);
            const auto expanded = raw == stored ? Bytes{} : expand_miles_v40_event(packed, raw);
            rows[i].own = miles_v40_playback(raw == stored ? packed : View{expanded}, text, rows[i].nested);
            good[i] = true;
            index.emplace(lower(names[i]), i);
        }
        catch (const std::exception &e)
        {
            out.errors.push_back(names[i] + "  " + e.what());
        }
    const auto bank = lower(path_text(path.stem()));
    const std::function<void(std::size_t)> complete = [&](std::size_t i) {
        auto &row = rows[i];
        if (row.state)
            return;
        row.state = 1;
        for (auto name : row.nested)
        {
            name = lower(name);
            if (!name.empty() && name.front() == '/')
                name.erase(0, 1);
            if (const auto slash = name.find('/'); slash != name.npos)
            {
                if (name.substr(0, slash) != bank)
                {
                    row.own.external = true;
                    continue;
                }
                name.erase(0, name.rfind('/') + 1);
            }
            const auto found = index.find(name);
            if (found == index.end())
            {
                row.own.external = true;
                continue;
            }
            complete(found->second);
            const auto &child = rows[found->second].own;
            row.own.plays |= child.plays;
            row.own.loops |= child.loops;
            row.own.external |= child.external;
            row.own.repeats = std::max(row.own.repeats, child.repeats);
            row.own.gain_db.add(child.gain_db);
            row.own.pitch_semitones.add(child.pitch_semitones);
            row.own.delay_ms.add(child.delay_ms);
            row.own.gain_random_db = std::max(row.own.gain_random_db, child.gain_random_db);
            row.own.pitch_random_semitones = std::max(row.own.pitch_random_semitones, child.pitch_random_semitones);
        }
        row.state = 2;
    };
    for (std::size_t i = 0; i < count; ++i)
        if (good[i])
        {
            complete(i);
            out.events.emplace_back(std::move(names[i]), rows[i].own);
        }
    return out;
}
}
