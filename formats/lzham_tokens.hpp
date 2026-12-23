#pragma once
#include "formats/lzham.hpp"

namespace rsr::lzham
{
// Independent token grammar, documented in docs/lzham-token-spec.md.
enum class Decision
{
    literal_match,
    repeat,
    front_repeat,
    short_front,
    second_repeat,
    third_repeat
};
enum class Model
{
    literal,
    delta_literal,
    match,
    repeat_length,
    extended_length,
    distance_low
};
struct TokenState
{
    unsigned state = 0;
    std::array<std::uint32_t, 4> recent{1, 1, 1, 1};
    std::uint8_t previous = 0, previous_previous = 0;
};
// Separates the LZ grammar from entropy coding. The concrete adapter below uses
// original bounded raw/arithmetic/Huffman primitives; tests can script symbols.
class TokenInput
{
  public:
    virtual ~TokenInput() = default;
    virtual bool high(Decision decision, unsigned state, unsigned context = 0) = 0;
    virtual std::uint16_t symbol(Model model, unsigned context = 0) = 0;
    virtual std::uint32_t raw(unsigned count) = 0;
    virtual void align() = 0;
};
TokenState decode_tokens(TokenInput &input, Bytes &output, std::uint64_t capacity, unsigned dictionary_exponent = 20,
                         WorkBudget *budget = nullptr);
class TokenDecoder
{
    struct Impl;
    WorkBudget owned_budget_;
    WorkBudget *budget_;
    std::unique_ptr<Impl> impl_;

  public:
    explicit TokenDecoder(StreamConfig config, unsigned dictionary_exponent = 20, WorkBudget *budget = nullptr);
    ~TokenDecoder();
    TokenDecoder(const TokenDecoder &) = delete;
    TokenDecoder &operator=(const TokenDecoder &) = delete;
    void reset_models();
    void reset_rate();
    // Called immediately after compressed block tag. Consumes arithmetic init,
    // reset control, token stream and end-of-block byte alignment.
    void compressed_block(BitReader &input, Bytes &output, std::uint64_t capacity);
};
}
namespace rsr
{
void test_lzham_tokens();
}
