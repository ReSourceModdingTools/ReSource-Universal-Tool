#include "formats/lzham_tokens.hpp"
#include <limits>

namespace rsr::lzham
{
namespace
{
// S3 LZHAM token constants.
constexpr std::array<unsigned, 12> after_literal{0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 4, 5};
constexpr std::array<unsigned, 4> length_bits{8, 10, 12, 16};
constexpr std::array<std::uint32_t, 4> length_base{258, 514, 1538, 5634};
struct Slots
{
    std::vector<unsigned> bits;
    std::vector<std::uint32_t> base;
    explicit Slots(unsigned exponent)
    {
        if (exponent < 15 || exponent > 29)
            throw Error("LZHAM dictionary exponent must be 15..29");
        const auto last = (std::uint64_t(1) << exponent) - 1;
        std::uint64_t next = 0;
        for (unsigned slot = 0; slot < 128; ++slot)
        {
            const auto extra = slot < 4 ? 0u : std::min(25u, slot / 2 - 1);
            base.push_back(static_cast<std::uint32_t>(next));
            bits.push_back(extra);
            next += std::uint64_t(1) << extra;
            if (last < next)
                return;
        }
        throw Error("LZHAM distance slots cannot cover dictionary");
    }
};
std::uint32_t extended_length(TokenInput &input)
{
    unsigned group = 0;
    while (group < 3 && input.raw(1))
        ++group;
    const auto extra = input.raw(length_bits[group]);
    if (extra >= (std::uint64_t(1) << length_bits[group]))
        throw Error("LZHAM raw length value exceeds width");
    return length_base[group] + extra;
}
std::uint32_t repeat_length(TokenInput &input, unsigned state)
{
    const auto symbol = input.symbol(Model::repeat_length, state >= 7 ? 1 : 0);
    if (symbol > 256)
        throw Error("LZHAM repeat length symbol exceeds alphabet");
    return symbol == 256 ? extended_length(input) : std::uint32_t(symbol) + 2;
}
void emit_copy(TokenState &state, Bytes &output, std::uint64_t capacity, std::uint32_t length)
{
    const auto distance = state.recent[0];
    if (!distance || distance > output.size())
        throw Error("LZHAM match references unavailable history");
    if (output.size() > capacity || length > capacity - output.size())
        throw Error("LZHAM match exceeds expected output size");
    if (length > output.max_size() - output.size())
        throw Error("LZHAM output exceeds host vector capacity");
    // Byte-wise forward copy keeps overlapping-match semantics without per-byte push_back.
    const auto start = output.size();
    output.resize(start + length);
    auto *const bytes = output.data();
    for (std::size_t i = start, end = start + length; i < end; ++i)
        bytes[i] = bytes[i - distance];
    state.previous_previous = length == 1 ? state.previous : output[output.size() - 2];
    state.previous = output.back();
}
}
TokenState decode_tokens(TokenInput &input, Bytes &output, std::uint64_t capacity, unsigned dictionary_exponent,
                         WorkBudget *budget)
{
    if (capacity > 8 * 1024 * 1024)
        throw Error("LZHAM resource limit: token output capacity exceeds 8 MiB profile");
    if (output.size() > capacity)
        throw Error("LZHAM initial history exceeds expected output size");
    WorkBudget local_budget;
    if (!budget)
        budget = &local_budget;
    const Slots slots(dictionary_exponent);
    TokenState state;
    for (;;)
    {
        budget->consume(1);
        const auto old_state = state.state;
        if (!input.high(Decision::literal_match, old_state, state.previous >> 2))
        {
            if (output.size() >= capacity)
                throw Error("LZHAM literal exceeds expected output size");
            std::uint16_t value = 0;
            if (old_state < 7)
            {
                const auto context = 8u * (state.previous_previous >> 5) + (state.previous >> 5);
                value = input.symbol(Model::literal, context);
            }
            else
            {
                const auto distance = state.recent[0];
                if (!distance || distance >= output.size())
                    throw Error("LZHAM delta literal references unavailable history");
                const auto from = output.size() - distance;
                const auto context = 8u * (output[from - 1] >> 5) + (output[from] >> 5);
                value = input.symbol(Model::delta_literal, context);
                if (value > 255)
                    throw Error("LZHAM delta literal exceeds byte alphabet");
                value ^= output[from];
            }
            if (value > 255)
                throw Error("LZHAM literal exceeds byte alphabet");
            output.push_back(static_cast<std::uint8_t>(value));
            state.previous_previous = state.previous;
            state.previous = static_cast<std::uint8_t>(value);
            state.state = after_literal[old_state];
            continue;
        }
        std::uint32_t length = 0;
        if (!input.high(Decision::repeat, old_state))
        {
            const auto category = input.symbol(Model::match);
            if (category >= slots.bits.size() * 8 - 6)
                throw Error("LZHAM match category exceeds dictionary alphabet");
            if (category == 0)
            {
                input.align();
                return state;
            }
            if (category == 1)
            {
                state.state = 0;
                state.recent.fill(1);
                continue;
            }
            const auto packed = static_cast<unsigned>(category) - 2;
            const auto slot = (packed >> 3) + 1;
            length = (packed & 7) + 2;
            if (length == 9)
            {
                const auto extra = input.symbol(Model::extended_length, old_state >= 7 ? 1 : 0);
                if (extra > 249)
                    throw Error("LZHAM extended match length exceeds alphabet");
                length = extra == 249 ? extended_length(input) : std::uint32_t(extra) + 9;
            }
            const auto count = slots.bits[slot];
            std::uint32_t offset = 0;
            if (count < 3)
                offset = input.raw(count);
            else
            {
                if (count > 4)
                    offset = input.raw(count - 4) << 4;
                const auto low = input.symbol(Model::distance_low);
                if (low > 15)
                    throw Error("LZHAM low distance symbol exceeds alphabet");
                offset += low;
            }
            const auto distance = std::uint64_t(slots.base[slot]) + offset;
            if (distance > std::numeric_limits<std::uint32_t>::max())
                throw Error("LZHAM distance overflow");
            for (unsigned i = 3; i > 0; --i)
                state.recent[i] = state.recent[i - 1];
            state.recent[0] = static_cast<std::uint32_t>(distance);
            state.state = old_state < 7 ? 7 : 10;
        }
        else
        {
            if (input.high(Decision::front_repeat, old_state))
            {
                if (input.high(Decision::short_front, old_state))
                {
                    length = 1;
                    state.state = old_state < 7 ? 9 : 11;
                }
                else
                {
                    length = repeat_length(input, old_state);
                    state.state = old_state < 7 ? 8 : 11;
                }
            }
            else
            {
                length = repeat_length(input, old_state);
                unsigned chosen = 1;
                if (!input.high(Decision::second_repeat, old_state))
                    chosen = input.high(Decision::third_repeat, old_state) ? 2 : 3;
                const auto distance = state.recent[chosen];
                for (unsigned i = chosen; i > 0; --i)
                    state.recent[i] = state.recent[i - 1];
                state.recent[0] = distance;
                state.state = old_state < 7 ? 8 : 11;
            }
        }
        emit_copy(state, output, capacity, length);
    }
}

struct TokenDecoder::Impl
{
    StreamConfig config;
    unsigned dictionary;
    std::array<std::uint16_t, 768> literal_match{};
    std::array<std::array<std::uint16_t, 12>, 5> branch{};
    std::vector<HuffmanModel> literal, delta, repeat, extended;
    HuffmanModel main, low;
    Impl(StreamConfig configuration, unsigned exponent)
        : config(configuration), dictionary(exponent),
          main(Slots(exponent).bits.size() * 8 - 6, configuration.fast_updates), low(16, configuration.fast_updates)
    {
        if (!config.power_of_two_lengths)
            throw Error("LZHAM bit0 length construction remains unsupported");
        literal_match.fill(1024);
        for (auto &table : branch)
            table.fill(1024);
        literal.reserve(64);
        delta.reserve(64);
        for (unsigned i = 0; i < 64; ++i)
        {
            literal.emplace_back(256, config.fast_updates);
            delta.emplace_back(256, config.fast_updates);
        }
        for (unsigned i = 0; i < 2; ++i)
        {
            repeat.emplace_back(257, config.fast_updates);
            extended.emplace_back(250, config.fast_updates);
        }
    }
    HuffmanModel &model(Model family, unsigned context)
    {
        switch (family)
        {
        case Model::literal:
            if (context < 64)
                return literal[context];
            break;
        case Model::delta_literal:
            if (context < 64)
                return delta[context];
            break;
        case Model::repeat_length:
            if (context < 2)
                return repeat[context];
            break;
        case Model::extended_length:
            if (context < 2)
                return extended[context];
            break;
        case Model::match:
            if (!context)
                return main;
            break;
        case Model::distance_low:
            if (!context)
                return low;
            break;
        }
        throw Error("LZHAM token model context is out of range");
    }
    std::uint64_t reset_work() const { return 128 * 256 + main.frequencies().size() + 2 * 257 + 2 * 250 + 16; }
};
TokenDecoder::TokenDecoder(StreamConfig config, unsigned dictionary_exponent, WorkBudget *budget)
    : budget_(budget ? budget : &owned_budget_), impl_(std::make_unique<Impl>(config, dictionary_exponent))
{
    budget_->consume(impl_->reset_work());
}
TokenDecoder::~TokenDecoder() = default;
void TokenDecoder::reset_models()
{
    budget_->consume(impl_->reset_work());
    auto replacement = std::make_unique<Impl>(impl_->config, impl_->dictionary);
    impl_ = std::move(replacement);
}
void TokenDecoder::reset_rate()
{
    budget_->consume(impl_->reset_work());
    for (auto *group : {&impl_->literal, &impl_->delta, &impl_->repeat, &impl_->extended})
        for (auto &model : *group)
            model.reset_rate();
    impl_->main.reset_rate();
    impl_->low.reset_rate();
}
void TokenDecoder::compressed_block(BitReader &input, Bytes &output, std::uint64_t capacity)
{
    RangeDecoder range(input);
    const auto control = input.read(2);
    if (control == 1)
        reset_rate();
    else if (control == 2)
        reset_models();
    class Adapter final : public TokenInput
    {
        Impl &models_;
        BitReader &input_;
        RangeDecoder &range_;

      public:
        Adapter(Impl &models, BitReader &input, RangeDecoder &range) : models_(models), input_(input), range_(range) {}
        bool high(Decision decision, unsigned state, unsigned context) override
        {
            if (state >= 12)
                throw Error("LZHAM token state out of range");
            if (decision == Decision::literal_match)
            {
                if (context >= 64)
                    throw Error("LZHAM literal/match context out of range");
                return range_.decode(models_.literal_match[state * 64 + context]);
            }
            const auto index = static_cast<unsigned>(decision) - 1;
            if (index >= models_.branch.size() || context)
                throw Error("LZHAM match decision context out of range");
            return range_.decode(models_.branch[index][state]);
        }
        std::uint16_t symbol(Model family, unsigned context) override
        {
            return models_.model(family, context).decode(input_);
        }
        std::uint32_t raw(unsigned count) override { return input_.read(count); }
        void align() override { input_.align(); }
    } adapter(*impl_, input, range);
    (void)decode_tokens(adapter, output, capacity, impl_->dictionary, budget_);
}
}
