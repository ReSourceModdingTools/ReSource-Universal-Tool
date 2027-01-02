#include "foundation/load_progress.hpp"
// Original linear RTech decoder.
#include "formats/rpak_codec.hpp"
#include "formats/rpak_other_codecs.hpp"
#include <array>
#include <cstring>
namespace rsr
{
namespace
{
// Format codebooks.
constexpr std::array<unsigned char, 1250> book = {
    4,   254, 252, 8,   4,   239, 17,  249, 4,   253, 252, 7,   4,   5,   255, 244, 4,   254, 252, 16,  4,   239, 17,
    246, 4,   253, 252, 251, 4,   6,   255, 11,  4,   254, 252, 8,   4,   239, 17,  248, 4,   253, 252, 12,  4,   5,
    255, 247, 4,   254, 252, 16,  4,   239, 17,  245, 4,   253, 252, 250, 4,   6,   255, 243, 4,   254, 252, 8,   4,
    239, 17,  249, 4,   253, 252, 7,   4,   5,   255, 244, 4,   254, 252, 16,  4,   239, 17,  246, 4,   253, 252, 251,
    4,   6,   255, 14,  4,   254, 252, 8,   4,   239, 17,  248, 4,   253, 252, 12,  4,   5,   255, 9,   4,   254, 252,
    16,  4,   239, 17,  245, 4,   253, 252, 250, 4,   6,   255, 241, 4,   254, 252, 8,   4,   239, 17,  249, 4,   253,
    252, 7,   4,   5,   255, 244, 4,   254, 252, 16,  4,   239, 17,  246, 4,   253, 252, 251, 4,   6,   255, 13,  4,
    254, 252, 8,   4,   239, 17,  248, 4,   253, 252, 12,  4,   5,   255, 247, 4,   254, 252, 16,  4,   239, 17,  245,
    4,   253, 252, 250, 4,   6,   255, 242, 4,   254, 252, 8,   4,   239, 17,  249, 4,   253, 252, 7,   4,   5,   255,
    244, 4,   254, 252, 16,  4,   239, 17,  246, 4,   253, 252, 251, 4,   6,   255, 15,  4,   254, 252, 8,   4,   239,
    17,  248, 4,   253, 252, 12,  4,   5,   255, 10,  4,   254, 252, 16,  4,   239, 17,  245, 4,   253, 252, 250, 4,
    6,   255, 240, 4,   5,   4,   6,   4,   5,   4,   7,   4,   5,   4,   6,   4,   5,   4,   17,  4,   5,   4,   6,
    4,   5,   4,   8,   4,   5,   4,   6,   4,   5,   4,   12,  4,   5,   4,   6,   4,   5,   4,   7,   4,   5,   4,
    6,   4,   5,   4,   9,   4,   5,   4,   6,   4,   5,   4,   8,   4,   5,   4,   6,   4,   5,   4,   14,  4,   5,
    4,   6,   4,   5,   4,   7,   4,   5,   4,   6,   4,   5,   4,   17,  4,   5,   4,   6,   4,   5,   4,   8,   4,
    5,   4,   6,   4,   5,   4,   11,  4,   5,   4,   6,   4,   5,   4,   7,   4,   5,   4,   6,   4,   5,   4,   10,
    4,   5,   4,   6,   4,   5,   4,   8,   4,   5,   4,   6,   4,   5,   4,   16,  4,   5,   4,   6,   4,   5,   4,
    7,   4,   5,   4,   6,   4,   5,   4,   17,  4,   5,   4,   6,   4,   5,   4,   8,   4,   5,   4,   6,   4,   5,
    4,   12,  4,   5,   4,   6,   4,   5,   4,   7,   4,   5,   4,   6,   4,   5,   4,   9,   4,   5,   4,   6,   4,
    5,   4,   8,   4,   5,   4,   6,   4,   5,   4,   15,  4,   5,   4,   6,   4,   5,   4,   7,   4,   5,   4,   6,
    4,   5,   4,   17,  4,   5,   4,   6,   4,   5,   4,   8,   4,   5,   4,   6,   4,   5,   4,   13,  4,   5,   4,
    6,   4,   5,   4,   7,   4,   5,   4,   6,   4,   5,   4,   10,  4,   5,   4,   6,   4,   5,   4,   8,   4,   5,
    4,   6,   4,   5,   4,   255, 2,   4,   3,   5,   2,   4,   4,   6,   2,   4,   3,   6,   2,   5,   4,   6,   2,
    4,   3,   5,   2,   4,   4,   6,   2,   4,   3,   6,   2,   5,   4,   8,   2,   4,   3,   5,   2,   4,   4,   6,
    2,   4,   3,   6,   2,   5,   4,   7,   2,   4,   3,   5,   2,   4,   4,   6,   2,   4,   3,   6,   2,   5,   4,
    8,   2,   4,   3,   5,   2,   4,   4,   6,   2,   4,   3,   6,   2,   5,   4,   6,   2,   4,   3,   5,   2,   4,
    4,   6,   2,   4,   3,   6,   2,   5,   4,   8,   2,   4,   3,   5,   2,   4,   4,   6,   2,   4,   3,   6,   2,
    5,   4,   8,   2,   4,   3,   5,   2,   4,   4,   6,   2,   4,   3,   6,   2,   5,   4,   8,   2,   4,   3,   5,
    2,   4,   4,   6,   2,   4,   3,   6,   2,   5,   4,   6,   2,   4,   3,   5,   2,   4,   4,   6,   2,   4,   3,
    6,   2,   5,   4,   8,   2,   4,   3,   5,   2,   4,   4,   6,   2,   4,   3,   6,   2,   5,   4,   7,   2,   4,
    3,   5,   2,   4,   4,   6,   2,   4,   3,   6,   2,   5,   4,   8,   2,   4,   3,   5,   2,   4,   4,   6,   2,
    4,   3,   6,   2,   5,   4,   6,   2,   4,   3,   5,   2,   4,   4,   6,   2,   4,   3,   6,   2,   5,   4,   8,
    2,   4,   3,   5,   2,   4,   4,   6,   2,   4,   3,   6,   2,   5,   4,   8,   2,   4,   3,   5,   2,   4,   4,
    6,   2,   4,   3,   6,   2,   5,   4,   8,   1,   2,   1,   3,   1,   2,   1,   5,   1,   2,   1,   3,   1,   2,
    1,   6,   1,   2,   1,   3,   1,   2,   1,   5,   1,   2,   1,   3,   1,   2,   1,   7,   1,   2,   1,   3,   1,
    2,   1,   5,   1,   2,   1,   3,   1,   2,   1,   7,   1,   2,   1,   3,   1,   2,   1,   5,   1,   2,   1,   3,
    1,   2,   1,   8,   1,   2,   1,   3,   1,   2,   1,   5,   1,   2,   1,   3,   1,   2,   1,   6,   1,   2,   1,
    3,   1,   2,   1,   5,   1,   2,   1,   3,   1,   2,   1,   8,   1,   2,   1,   3,   1,   2,   1,   5,   1,   2,
    1,   3,   1,   2,   1,   7,   1,   2,   1,   3,   1,   2,   1,   5,   1,   2,   1,   3,   1,   2,   1,   8,   1,
    2,   1,   3,   1,   2,   1,   5,   1,   2,   1,   3,   1,   2,   1,   6,   1,   2,   1,   3,   1,   2,   1,   5,
    1,   2,   1,   3,   1,   2,   1,   7,   1,   2,   1,   3,   1,   2,   1,   5,   1,   2,   1,   3,   1,   2,   1,
    7,   1,   2,   1,   3,   1,   2,   1,   5,   1,   2,   1,   3,   1,   2,   1,   8,   1,   2,   1,   3,   1,   2,
    1,   5,   1,   2,   1,   3,   1,   2,   1,   6,   1,   2,   1,   3,   1,   2,   1,   5,   1,   2,   1,   3,   1,
    2,   1,   8,   1,   2,   1,   3,   1,   2,   1,   5,   1,   2,   1,   3,   1,   2,   1,   7,   1,   2,   1,   3,
    1,   2,   1,   5,   1,   2,   1,   3,   1,   2,   1,   8,   0,   8,   0,   4,   0,   8,   0,   6,   0,   8,   0,
    1,   0,   8,   0,   11,  0,   8,   0,   12,  0,   8,   0,   9,   0,   8,   0,   3,   0,   8,   0,   14,  0,   8,
    0,   4,   0,   8,   0,   7,   0,   8,   0,   2,   0,   8,   0,   13,  0,   8,   0,   12,  0,   8,   0,   10,  0,
    8,   0,   5,   0,   8,   0,   15,  1,   2,   1,   5,   1,   2,   1,   6,   1,   2,   1,   6,   1,   2,   1,   6,
    1,   2,   1,   5,   1,   2,   1,   6,   1,   2,   1,   6,   1,   2,   1,   6,   1,   2,   1,   5,   1,   2,   1,
    6,   1,   2,   1,   6,   1,   2,   1,   6,   1,   2,   1,   5,   1,   2,   1,   6,   1,   2,   1,   6,   1,   2,
    1,   6,   74,  0,   0,   0,   106, 0,   0,   0,   138, 0,   0,   0,   170, 0,   0,   0,   202, 0,   0,   0,   234,
    0,   0,   0,   10,  1,   0,   0,   42,  1,   0,   0,   74,  1,   0,   0,   106, 1,   0,   0,   138, 1,   0,   0,
    170, 1,   0,   0,   170, 3,   0,   0,   170, 5,   0,   0,   170, 37,  0,   0,   170, 37,  2,   0,   5,   5,   5,
    5,   5,   5,   5,   5,   5,   5,   5,   9,   9,   13,  17,  21,  0,   0,   2,   4,   6,   8,   10,  42,  0,   1,
    1,   1,   1,   1,   5,   5,   17,  1};
constexpr uint64_t window = uint64_t{1} << 22, mask = window - 1;
class Decoder
{
    std::span<const uint8_t> source;
    uint64_t header = 128;
    uint64_t cursor = 0, queue = 0;
    unsigned used = 0, valid = 64;
    uint64_t peek(uint64_t at) const
    {
        if (at > source.size())
            throw Error("RTech input cursor outside source");
        uint64_t result = 0; // little-endian host; bytes past the end read as zero
        std::memcpy(&result, source.data() + at, size_t(std::min<uint64_t>(8, source.size() - at)));
        return result;
    }
    uint64_t bits(unsigned n)
    {
        if (n > 63 || used + n > 64 || n > valid)
            throw Error("RTech exhausted control buffer");
        uint64_t value = queue & ((uint64_t{1} << n) - 1);
        queue >>= n;
        used += n;
        valid -= n;
        return value;
    }
    void refill()
    {
        if (used)
        {
            auto next = peek(cursor);
            if (valid == 64 - used)
                valid += unsigned(std::min<uint64_t>(used, (source.size() - cursor) * 8));
            queue |= next << (64 - used);
        }
        cursor += used / 8;
        used %= 8;
        queue &= UINT64_MAX >> used;
        valid = std::min(valid, 64 - used);
    }
    uint64_t raw(unsigned count)
    {
        if (cursor > source.size() || count > source.size() - cursor)
            throw Error("RTech truncated raw input");
        uint64_t value = 0;
        for (unsigned i = 0; i < count; ++i)
            value |= uint64_t(source[size_t(cursor++)]) << (8 * i);
        return value;
    }
    uint64_t extra(uint64_t anchor, bool refill_byte = false)
    {
        unsigned selector = unsigned(bits(3));
        if (selector)
            return anchor + book[1232 + selector] + bits(book[1240 + selector]);
        unsigned index = unsigned(bits(4)), width = book[1216 + index];
        if (refill_byte && used + width > 63)
        {
            if (used < 8 || used > 64)
                throw Error("RTech invalid extension state");
            if (valid != 64 - used)
                throw Error("RTech truncated extension controls");
            queue |= raw(1) << (64 - used);
            used -= 8;
            valid += 8;
        }
        uint32_t base = 0;
        for (unsigned i = 0; i < 4; ++i)
            base |= uint32_t(book[1152 + index * 4 + i]) << (8 * i);
        return anchor + base + bits(width);
    }

    // LZ match: repeats the last `distance` bytes. Each pass copies an already written block, so
    // overlapping matches double the span instead of appending one byte at a time.
    static void write_match(uint8_t *to, size_t distance, size_t count)
    {
        const auto *pattern = to - distance;
        for (size_t done = 0; done < count;)
        {
            const size_t step = std::min(count - done, distance + done);
            std::memcpy(to + done, pattern, step);
            done += step;
        }
    }

    // Bytes that a run of short codes may read or write past the place it is at.
    static constexpr uint64_t spare = 40;
    // Reads short codes until 1 of the ends (ends are places in the input and the output), or a code that needs the
    // checks of the slow path. True: the last code reached input_stop, and the buffer is not filled again yet.
    bool short_codes(uint8_t *out, uint64_t &place, unsigned &state, uint64_t input_stop, uint64_t output_stop)
    {
        if (valid != 64 - used || source.size() < spare || output_stop < spare)
            return false;
        const auto *in = source.data();
        const uint64_t last_in = source.size() - spare, last_out = output_stop - spare;
        uint64_t at = cursor, held = queue, to = place;
        unsigned spent = used, mode = state;
        bool reached = false;
        auto take = [&](unsigned n) {
            const auto value = held & ((uint64_t{1} << n) - 1);
            held >>= n;
            spent += n;
            return value;
        };
        while (at <= last_in && to <= last_out)
        {
            const unsigned key = mode * 256 + unsigned(held & 255);
            const int length = static_cast<signed char>(book[key]);
            if (length < 0)
            {
                const auto count = unsigned(-length);
                if (count == book[1248 + mode] || count > 32)
                    break;
                take(book[512 + key]);
                std::memcpy(out + to, in + at, 32);
                at += count;
                to += count;
                mode = 1;
            }
            else
            {
                if (length == 17 || !length)
                    break;
                const auto before = held;
                const auto before_spent = spent;
                take(book[512 + key]);
                auto power = unsigned(take(4));
                if (power == 15)
                    power += unsigned(take(2));
                const auto code = unsigned(held & 63);
                take(book[1088 + code]);
                const uint64_t distance = ((uint64_t{1} << power) + take(power) - 1) * 16 + book[1024 + code];
                if (!distance || distance > std::min(to, window))
                {
                    held = before; // The slow path reports it.
                    spent = before_spent;
                    break;
                }
                if (distance >= 16 && length <= 32)
                {
                    std::memcpy(out + to, out + to - distance, 16);
                    if (length > 16)
                        std::memcpy(out + to + 16, out + to + 16 - distance, 16);
                }
                else
                    write_match(out + to, size_t(distance), size_t(length));
                to += unsigned(length);
                mode = 0;
            }
            if (at >= input_stop)
            {
                reached = true;
                break;
            }
            uint64_t next;
            std::memcpy(&next, in + at, 8);
            held |= (next << 1) << (63 - spent);
            at += spent / 8;
            spent %= 8;
            held &= UINT64_MAX >> spent;
        }
        cursor = at;
        queue = held;
        used = spent;
        valid = 64 - spent;
        place = to;
        state = mode;
        return reached;
    }

  public:
    explicit Decoder(std::span<const uint8_t> input, uint64_t header_size)
        : source(input), header(header_size), cursor(header_size + 8)
    {
        queue = peek(header_size);
    }
    Bytes run(uint64_t declared, uint64_t prefix = 0, uint64_t stored = 0)
    {
        unsigned exponent = unsigned(bits(6));
        if (exponent > 33)
            throw Error("RTech expanded size exceeds supported 8 GiB profile");
        uint64_t total = (uint64_t{1} << exponent) | bits(exponent);
        refill();
        unsigned input_exp = unsigned(bits(6)), output_exp = unsigned(bits(6));
        auto control = bits(1);
        refill();
        if (total != declared)
            throw Error("RTech bitstream/header expanded size mismatch");
        if (input_exp != 22 || output_exp != 22 || control)
            throw Error("RTech unsupported chunk exponent/control profile");
        uint64_t input_end = raw(3), output_end = std::min(total, window), guard = window - 7;
        const auto input_size = prefix ? stored : source.size();
        if (input_end < cursor || input_end > input_size)
            throw Error("RTech invalid first chunk endpoint");
        uint64_t limit = input_end - (output_end == total ? 0 : 3);
        const uint64_t capacity = prefix ? std::min(prefix, total) : total;
        Bytes output(size_t(std::max(capacity, header)));
        std::copy_n(source.begin(), size_t(header), output.begin());
        uint64_t place = header;
        unsigned state = 0;
        std::uint64_t nextReport = package_load_progress ? place : UINT64_MAX;
        while (place < total)
        {
            if (place >= nextReport)
            {
                report_load_progress(LoadStage::decompressing, place, total);
                nextReport = place + 1024 * 1024;
            }
            const bool reached = short_codes(output.data(), place, state, std::min(guard, limit),
                                             std::min({output_end, capacity, nextReport}));
            if (!reached)
            {
                unsigned key = state * 256 + unsigned(queue & 255);
                int length = book[key] < 128 ? book[key] : int(book[key]) - 256;
                bits(book[512 + key]);
                if (length < 0)
                {
                    uint64_t count = uint64_t(-length);
                    if (count == book[1248 + state])
                    {
                        uint64_t anchor = (mask - (cursor & mask) < 15 || mask - (place & mask) < 15 ||
                                           total - place < 16)
                                              ? 1
                                              : count;
                        count = extra(anchor);
                    }
                    if (count > total - place || cursor > source.size() || count > source.size() - cursor)
                        throw Error("RTech literal range exceeds input/output");
                    if (place + count > output_end)
                        throw Error("RTech run crosses output chunk boundary");
                    std::memcpy(output.data() + place, source.data() + cursor, size_t(std::min(count, capacity - place)));
                    place += count;
                    cursor += count;
                    state = 1;
                }
                else
                {
                    unsigned power = unsigned(bits(4));
                    if (power == 15)
                        power += unsigned(bits(2));
                    unsigned code = unsigned(queue & 63);
                    bits(book[1088 + code]);
                    uint64_t distance = ((uint64_t{1} << power) + bits(power) - 1) * 16 + book[1024 + code];
                    uint64_t count = length == 17 ? extra(distance < 8 ? 4 : 17, true) : uint64_t(length);
                    if (!distance || distance > std::min<uint64_t>(place, window) || !count ||
                        count > total - place)
                        throw Error("RTech invalid match range");
                    if (place + count > output_end)
                        throw Error("RTech run crosses output chunk boundary");
                    write_match(output.data() + place, size_t(distance), size_t(std::min(count, capacity - place)));
                    place += count;
                    state = 0;
                }
            }
            if (prefix && place >= prefix)
                return output;
            if (cursor >= std::min(guard, limit))
            {
                if (place == output_end)
                {
                    if (place == total)
                        break;
                    bits(1);
                    uint64_t room = (uint64_t{0} - cursor) & mask;
                    if (room < 3)
                    {
                        cursor += room;
                        if (guard < cursor)
                            guard += window;
                    }
                    uint64_t delta = raw(3);
                    if (!delta || delta > input_size - std::min<uint64_t>(input_end, input_size))
                        throw Error("RTech invalid chunk delta");
                    input_end += delta;
                    limit += delta;
                    output_end = std::min(total, output_end + window);
                    if (output_end == total)
                        limit += 3;
                }
                if (cursor >= guard)
                {
                    cursor = (cursor + 7) & ~mask;
                    guard += window;
                }
            }
            refill();
        }
        if (place != total || cursor != input_end || input_end != source.size())
            throw Error("RTech terminal input/output endpoint mismatch");
        return output;
    }
};
} // namespace
Bytes read_rtech_rpak_prefix(const fs::path &path, std::uint64_t size)
{
    const auto stored = fs::file_size(path);
    const auto input = read_range(path, 0, std::min(stored, size * 2 + 65536));
    const View header{input};
    header.require(0, 88);
    const auto version = header.u16(4);
    const std::uint64_t header_size = version == 7 ? 88 : 128, unpacked_at = version == 7 ? 40 : 48;
    if (size < header_size || size > 32ull * 1024 * 1024)
        throw Error("RTech metadata prefix size is outside the supported range");
    header.require(0, header_size + 8);
    if (header.u32(0) != 0x6b615052 || (version != 7 && version != 8) || (header.u16(6) & ~0x101U) || !(header.u16(6) & 0x100) ||
        header.u64(24) != stored || size > header.u64(unpacked_at))
        throw Error("RTech metadata prefix does not match the v7 or v8 storage profile");
    if (size == header_size)
        return Bytes(input.begin(), input.begin() + header_size);
    return Decoder(input, header_size).run(header.u64(unpacked_at), size, stored);
}

Bytes decode_zstd_rpak(std::span<const uint8_t> source);
Bytes decode_rpak_storage(std::span<const uint8_t> source)
{
    if (source.size() >= 8 && (View{source}.u16(6) & 0x8000))
        return decode_zstd_rpak(source);
    if (source.size() >= 8 && (View{source}.u16(6) & 0x200))
        return decode_oodle_rpak(source);
    View v{source};
    v.require(0, 8);
    const auto version = v.u16(4);
    if (v.u32(0) != 0x6b615052 || (version != 7 && version != 8))
        throw Error("RTech requires RPAK version 7 or 8");
    const uint64_t header_size = version == 7 ? 88 : 128;
    v.require(0, header_size);
    if ((v.u16(6) & 0x8300) != 0x100)
        throw Error("RTech compression bit is absent");
    if (v.u64(24) != source.size())
        throw Error("RTech stored size mismatch");
    auto expanded = v.u64(version == 7 ? 40 : 48);
    if (expanded < header_size || expanded > (uint64_t{1} << 33) || source.size() > (uint64_t{1} << 33))
        throw Error("RTech supported storage size range is version-specific header to 8 GiB");
    v.require(header_size, 8);
    return Decoder(source, header_size).run(expanded);
}
} // namespace rsr
