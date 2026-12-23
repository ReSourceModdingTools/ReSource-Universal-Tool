#include "formats/lzham.hpp"
#include "formats/lzham_tokens.hpp"
#include <algorithm>
#include <bit>
#include <cstring>
#include <limits>
#include <numeric>

namespace rsr::lzham
{
BitReader::BitReader(std::span<const std::uint8_t> source) : source_(source)
{
    if (source.size() > std::numeric_limits<std::uint64_t>::max() / 8)
        throw Error("LZHAM bitstream size overflow");
}
std::uint32_t BitReader::peek(unsigned count) const
{
    if (count > 32)
        throw Error("LZHAM raw bit request exceeds 32");
    if (count > remaining())
        throw Error("Truncated LZHAM bitstream at bit " + std::to_string(position_));
    std::uint32_t result = 0;
    auto position = position_;
    while (count)
    {
        const auto occupied = static_cast<unsigned>(position % 8), take = std::min(8 - occupied, count);
        const auto piece =
            (source_[static_cast<std::size_t>(position / 8)] >> (8 - occupied - take)) & ((1u << take) - 1);
        result = (result << take) | piece;
        position += take;
        count -= take;
    }
    return result;
}
void BitReader::skip(unsigned count)
{
    if (count > remaining())
        throw Error("Truncated LZHAM skip");
    position_ += count;
}
std::uint32_t BitReader::read(unsigned count)
{
    const auto value = peek(count);
    position_ += count;
    return value;
}
void BitReader::align()
{
    const auto padding = static_cast<unsigned>((8 - position_ % 8) % 8);
    read(padding);
}
void BitReader::read_bytes(std::uint8_t *out, std::size_t count)
{
    if (position_ % 8)
        throw Error("LZHAM byte copy from unaligned bit position");
    if (count > remaining() / 8)
        throw Error("Truncated LZHAM bitstream at bit " + std::to_string(position_));
    if (count)
        std::memcpy(out, source_.data() + position_ / 8, count);
    position_ += std::uint64_t(count) * 8;
}
StreamConfig read_config(BitReader &input)
{
    const auto bits = input.read(2);
    return {(bits & 2) != 0, (bits & 1) != 0};
}
Block read_block(BitReader &input)
{
    return static_cast<Block>(input.read(2));
}
std::uint32_t adler32(std::span<const std::uint8_t> bytes)
{
    // Defer the modulo to blocks of 5552 bytes, the largest run that cannot overflow 32 bits.
    constexpr std::size_t block = 5552;
    std::uint32_t a = 1, b = 0;
    for (std::size_t begin = 0; begin < bytes.size(); begin += block)
    {
        const auto end = std::min(bytes.size(), begin + block);
        for (auto i = begin; i < end; ++i)
        {
            a += bytes[i];
            b += a;
        }
        a %= 65521;
        b %= 65521;
    }
    return (b << 16) | a;
}
std::vector<std::uint8_t> bit1_lengths(std::span<const std::uint16_t> frequencies)
{
    if (frequencies.empty() || frequencies.size() > 1024)
        throw Error("LZHAM alphabet must contain 1..1024 symbols");
    std::uint32_t total = 0;
    for (auto f : frequencies)
    {
        if (!f)
            throw Error("LZHAM bit1 model has zero frequency");
        total += f;
    }
    if (total > 32767)
        throw Error("LZHAM bit1 frequencies require rescaling before construction");
    if (frequencies.size() == 1)
        return {1};
    if (std::all_of(frequencies.begin(), frequencies.end(), [](auto f) { return f == 1; }))
    {
        const auto low = std::bit_floor(static_cast<unsigned>(frequencies.size()));
        const auto width = std::bit_width(low) - 1;
        const auto long_symbols = 2 * (frequencies.size() - low);
        std::vector<std::uint8_t> result(frequencies.size(), static_cast<std::uint8_t>(width));
        std::fill_n(result.begin(), long_symbols, static_cast<std::uint8_t>(width + 1));
        return result;
    }
    std::vector<std::size_t> order(frequencies.size());
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](auto a, auto b) {
        return frequencies[a] != frequencies[b] ? frequencies[a] > frequencies[b] : a > b;
    });
    std::vector<std::uint32_t> shares;
    shares.reserve(order.size());
    std::uint32_t used = 0;
    for (auto symbol : order)
    {
        const auto share = std::bit_floor(static_cast<std::uint32_t>(frequencies[symbol]));
        shares.push_back(share);
        used += share;
    }
    const auto capacity = std::bit_ceil(total);
    std::size_t eligible = 0;
    while (used < capacity)
    {
        if (eligible == shares.size())
            throw Error("LZHAM probability allocation cannot fill capacity");
        for (auto i = eligible; i < shares.size(); ++i)
        {
            if (shares[i] > capacity - used)
            {
                eligible = i + 1;
                continue;
            }
            used += shares[i];
            shares[i] *= 2;
            if (used == capacity)
                break;
        }
    }
    std::vector<std::uint8_t> result(order.size());
    for (std::size_t i = 0; i < order.size(); ++i)
        result[order[i]] = static_cast<std::uint8_t>(std::bit_width(capacity) - std::bit_width(shares[i]));
    return result;
}
std::vector<std::uint16_t> canonical_codes(std::span<const std::uint8_t> lengths)
{
    if (lengths.empty() || lengths.size() > 1024)
        throw Error("LZHAM canonical alphabet must contain 1..1024 symbols");
    std::array<std::uint32_t, 17> count{}, next{};
    std::size_t active = 0;
    std::uint32_t units = 0;
    for (auto width : lengths)
    {
        if (width > 16)
            throw Error("LZHAM code length exceeds 16");
        if (width)
        {
            ++active;
            ++count[width];
            units += 1u << (16 - width);
        }
    }
    if (active == 0 || (units != 65536 && !(active == 1 && count[1] == 1)))
        throw Error("LZHAM code lengths do not form a complete prefix tree");
    for (std::size_t i = 1; i < next.size(); ++i)
        next[i] = (next[i - 1] + count[i - 1]) * 2;
    std::vector<std::uint16_t> codes;
    codes.reserve(lengths.size());
    for (auto width : lengths)
        codes.push_back(width ? static_cast<std::uint16_t>(next[width]++) : 0);
    return codes;
}
HuffmanModel::HuffmanModel(std::size_t symbols, bool fast_updates)
    : frequencies_(symbols <= 1024 ? symbols : 0, 1), fast_(fast_updates)
{
    if (!symbols || symbols > 1024)
        throw Error("LZHAM alphabet must contain 1..1024 symbols");
    cap_ = std::min(32767u, (std::max(static_cast<unsigned>(symbols), fast_ ? 64u : 24u) + 6) * (fast_ ? 32u : 12u));
    table_ = initial_table(symbols);
}
HuffmanModel::HuffmanModel(std::span<const std::uint16_t> frequencies, bool fast_updates) : fast_(fast_updates)
{
    if (frequencies.empty() || frequencies.size() > 1024)
        throw Error("LZHAM alphabet must contain 1..1024 symbols");
    frequencies_.assign(frequencies.begin(), frequencies.end());
    cap_ = std::min(32767u,
                    (std::max(static_cast<unsigned>(frequencies.size()), fast_ ? 64u : 24u) + 6) * (fast_ ? 32u : 12u));
    rebuild();
}
struct HuffmanModel::Table
{
    std::vector<std::uint8_t> lengths;
    std::vector<std::uint16_t> symbols;
    std::array<std::uint32_t, 17> first{}, counts{};
    std::array<std::uint32_t, 512> prefix{};
};
std::shared_ptr<const HuffmanModel::Table> HuffmanModel::make_table(std::vector<std::uint8_t> lengths)
{
    auto result = std::make_shared<Table>();
    result->lengths = std::move(lengths);
    const auto codes = canonical_codes(result->lengths);
    for (auto width : result->lengths)
        if (width)
            ++result->counts[width];
    std::array<std::size_t, 17> offset{};
    std::size_t total = 0;
    for (unsigned width = 1; width <= 16; ++width)
    {
        result->first[width] = (result->first[width - 1] + result->counts[width - 1]) * 2;
        offset[width] = total;
        total += result->counts[width];
    }
    result->symbols.resize(total);
    for (std::size_t symbol = 0; symbol < result->lengths.size(); ++symbol)
    {
        const auto width = result->lengths[symbol];
        if (!width)
            continue;
        result->symbols[offset[width]++] = static_cast<std::uint16_t>(symbol);
        if (width <= 9)
        {
            const auto begin = static_cast<unsigned>(codes[symbol]) << (9 - width), end = begin + (1u << (9 - width));
            for (auto i = begin; i < end; ++i)
                result->prefix[i] = (std::uint32_t(width) << 16) | static_cast<std::uint32_t>(symbol);
        }
    }
    return result;
}
std::shared_ptr<const HuffmanModel::Table> HuffmanModel::initial_table(std::size_t symbols)
{
    // Per-worker immutable sharing avoids a contended global reference count.
    // Mutable frequencies, update intervals and probabilities remain per model.
    static thread_local std::array<std::shared_ptr<const Table>, 1025> initial;
    if (!initial[symbols])
        initial[symbols] = make_table(bit1_lengths(std::vector<std::uint16_t>(symbols, 1)));
    return initial[symbols];
}
const std::vector<std::uint8_t> &HuffmanModel::lengths() const
{
    return table_->lengths;
}
void HuffmanModel::rebuild()
{
    auto total = std::accumulate(frequencies_.begin(), frequencies_.end(), std::uint32_t(0));
    while (total > 32767)
    {
        total = 0;
        for (auto &f : frequencies_)
        {
            f = static_cast<std::uint16_t>((std::uint32_t(f) + 1) / 2);
            total += f;
        }
    }
    table_ = make_table(bit1_lengths(frequencies_));
}
std::uint16_t HuffmanModel::decode(BitReader &input)
{
    if (input.remaining() >= 9)
        if (const auto entry = table_->prefix[input.peek(9)])
        {
            input.skip(entry >> 16);
            const auto symbol = static_cast<std::uint16_t>(entry);
            observe(symbol);
            return symbol;
        }
    std::uint32_t code = 0;
    std::size_t offset = 0;
    for (unsigned width = 1; width <= 16; ++width)
    {
        code = (code << 1) | input.read(1);
        if (code >= table_->first[width] && code - table_->first[width] < table_->counts[width])
        {
            auto symbol = table_->symbols[offset + code - table_->first[width]];
            observe(symbol);
            return symbol;
        }
        offset += table_->counts[width];
    }
    throw Error("Invalid LZHAM Huffman code");
}
void HuffmanModel::observe(std::uint16_t symbol)
{
    if (symbol >= frequencies_.size())
        throw Error("LZHAM Huffman symbol exceeds alphabet");
    if (frequencies_[symbol] == 65535)
        throw Error("LZHAM frequency overflow");
    ++frequencies_[symbol];
    if (--remaining_ == 0)
    {
        rebuild();
        interval_ = std::min(cap_, fast_ ? interval_ * 2 : interval_ * 5 / 4);
        remaining_ = interval_;
    }
}
void HuffmanModel::reset_rate()
{
    const auto total = std::accumulate(frequencies_.begin(), frequencies_.end(), std::uint32_t(0));
    if (total > frequencies_.size())
        for (auto &frequency : frequencies_)
            frequency = static_cast<std::uint16_t>((std::uint32_t(frequency) + 1) / 2);
    interval_ = std::min(interval_, 8u);
    remaining_ = interval_;
    // Native reset-rate preserves the current code tree until the next rebuild.
}
RangeDecoder::RangeDecoder(BitReader &input) : input_(input), code_(input.read(32)) {}
bool RangeDecoder::decode(std::uint16_t &probability)
{
    if (probability == 0 || probability >= 2048)
        throw Error("Invalid LZHAM arithmetic probability");
    while (range_ < 0x01000000u)
    {
        range_ <<= 8;
        code_ = (code_ << 8) | input_.read(8);
    }
    const auto split = (range_ >> 11) * probability;
    if (code_ < split)
    {
        range_ = split;
        probability = static_cast<std::uint16_t>(probability + ((2048 - probability) >> 5));
        return false;
    }
    code_ -= split;
    range_ -= split;
    probability = static_cast<std::uint16_t>(probability - (probability >> 5));
    return true;
}
}
namespace rsr
{
Bytes decode_lzham(std::span<const std::uint8_t> source, std::uint64_t expected)
{
    if (source.size() > 8 * 1024 * 1024)
        throw Error("LZHAM resource limit: source chunk exceeds 8 MiB profile");
    if (expected > 8 * 1024 * 1024)
        throw Error("LZHAM decoded chunk exceeds 8 MiB implementation limit");
    lzham::BitReader input(source);
    const auto config = lzham::read_config(input);
    if (!config.power_of_two_lengths)
        throw Error("LZHAM config bit0 code-length construction is not implemented");
    Bytes result;
    result.reserve(static_cast<std::size_t>(expected));
    lzham::WorkBudget budget;
    std::unique_ptr<lzham::TokenDecoder> tokens;
    auto decoder = [&]() -> lzham::TokenDecoder & {
        if (!tokens)
            tokens = std::make_unique<lzham::TokenDecoder>(config, 20, &budget);
        return *tokens;
    };
    for (;;)
    {
        budget.consume(1);
        switch (lzham::read_block(input))
        {
        case lzham::Block::control: {
            const auto control = input.read(2);
            if (control == 1)
                decoder().reset_rate();
            else if (control == 2)
                decoder().reset_models();
            input.align();
            if (input.read(16) != 0 || input.read(16) != 0xffff)
                throw Error("LZHAM flush/reset sentinel mismatch");
            break;
        }
        case lzham::Block::compressed:
            decoder().compressed_block(input, result, expected);
            break;
        case lzham::Block::stored: {
            const auto encoded = input.read(24);
            const auto check = input.read(8);
            if (check != ((encoded ^ (encoded >> 8) ^ (encoded >> 16)) & 255))
                throw Error("LZHAM stored block length check mismatch");
            input.align();
            const std::uint64_t count = std::uint64_t(encoded) + 1;
            if (count > expected - result.size())
                throw Error("LZHAM stored block exceeds declared decoded length");
            const auto start = result.size();
            result.resize(start + static_cast<std::size_t>(count));
            input.read_bytes(result.data() + start, static_cast<std::size_t>(count));
            break;
        }
        case lzham::Block::end: {
            input.align();
            const auto checksum = input.read(32);
            if (result.size() != expected)
                throw Error("LZHAM decoded length mismatch");
            if (checksum != lzham::adler32(result))
                throw Error("LZHAM Adler32 mismatch");
            if (input.remaining() != 0)
                throw Error("LZHAM stream has trailing bytes");
            return result;
        }
        }
    }
}
}
