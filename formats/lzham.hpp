#pragma once
#include "foundation/core.hpp"
#include <array>

namespace rsr::lzham
{
// Original primitives from the native-derived mathematical contract in
// docs/lzham-huffman-spec.md. No third-party codec implementation is used.
class BitReader
{
    std::span<const std::uint8_t> source_;
    std::uint64_t position_ = 0;

  public:
    explicit BitReader(std::span<const std::uint8_t> source);
    std::uint32_t read(unsigned count);
    std::uint32_t peek(unsigned count) const;
    void skip(unsigned count);
    void align();
    // Copies whole bytes from a byte-aligned position.
    void read_bytes(std::uint8_t *out, std::size_t count);
    std::uint64_t position() const { return position_; }
    std::uint64_t remaining() const { return std::uint64_t(source_.size()) * 8 - position_; }
};
struct StreamConfig
{
    bool fast_updates = false;
    bool power_of_two_lengths = false;
};
enum class Block : std::uint8_t
{
    control = 0,
    compressed = 1,
    stored = 2,
    end = 3
};
inline constexpr std::uint64_t maximum_work = 64'000'000;
class WorkBudget
{
    std::uint64_t remaining_;

  public:
    explicit WorkBudget(std::uint64_t limit = maximum_work) : remaining_(limit)
    {
        if (limit > maximum_work)
            throw Error("LZHAM resource limit: work allowance exceeds supported profile");
    }
    void consume(std::uint64_t work)
    {
        if (work > remaining_)
            throw Error("LZHAM resource limit: stream work allowance exhausted");
        remaining_ -= work;
    }
    std::uint64_t remaining() const { return remaining_; }
};
StreamConfig read_config(BitReader &input);
Block read_block(BitReader &input);
std::uint32_t adler32(std::span<const std::uint8_t> bytes);
std::vector<std::uint8_t> bit1_lengths(std::span<const std::uint16_t> frequencies);
std::vector<std::uint16_t> canonical_codes(std::span<const std::uint8_t> lengths);

class HuffmanModel
{
    std::vector<std::uint16_t> frequencies_;
    struct Table;
    std::shared_ptr<const Table> table_;
    std::uint32_t interval_ = 8, remaining_ = 8, cap_ = 0;
    bool fast_ = true;
    void rebuild();
    static std::shared_ptr<const Table> make_table(std::vector<std::uint8_t> lengths);
    static std::shared_ptr<const Table> initial_table(std::size_t symbols);

  public:
    explicit HuffmanModel(std::size_t symbols, bool fast_updates = true);
    explicit HuffmanModel(std::span<const std::uint16_t> frequencies, bool fast_updates = true);
    std::uint16_t decode(BitReader &input);
    void observe(std::uint16_t symbol);
    void reset_rate();
    const std::vector<std::uint8_t> &lengths() const;
    const std::vector<std::uint16_t> &frequencies() const { return frequencies_; }
    std::uint32_t interval() const { return interval_; }
    std::uint32_t remaining_until_rebuild() const { return remaining_; }
};

class RangeDecoder
{
    BitReader &input_;
    std::uint32_t code_ = 0, range_ = 0xffffffffu;

  public:
    explicit RangeDecoder(BitReader &input);
    // Returns false for the low branch and true for the high branch.
    // Probability is the low-branch weight on scale2048, initially1024.
    bool decode(std::uint16_t &probability);
    std::uint32_t code() const { return code_; }
    std::uint32_t range() const { return range_; }
};
}

namespace rsr
{
// Original config-bit1 decoder, dictionary 20, <= 8 MiB input/output and 64 million
// profile workunits (not native-format constraints). Bit0 length
// construction remains an explicit error. Real-corpus coverage is recorded
// separately; this declaration does not imply all TF2 streams are supported.
Bytes decode_lzham(std::span<const std::uint8_t> source, std::uint64_t expected);
void test_lzham();
void test_lzham_vectors(const fs::path &fixture);
}
