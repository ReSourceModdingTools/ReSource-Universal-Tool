#include "formats/audio.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
namespace rsr
{
AudioClip mix_audio_clips(std::span<const AudioMixPart> parts, std::uint32_t rate, std::uint16_t channels)
{
    if (parts.empty())
        throw Error("Audio mix needs at least 1 part");
    // A zero rate/channel count follows the richest part, so no input is downmixed or decimated by default.
    if (!rate)
        for (const auto &part : parts)
            rate = std::max(rate, part.clip.sample_rate);
    if (!channels)
        for (const auto &part : parts)
            channels = std::max(channels, part.clip.channels);
    if (!rate || !channels)
        throw Error("Audio mix has no sample rate or channel count");
    // Only addressable output (frames*channels int16 samples) bounds the mix.
    const std::uint64_t max_frames = std::numeric_limits<std::size_t>::max() / sizeof(std::int16_t) / channels;
    struct Span
    {
        const AudioMixPart *part;
        std::size_t start, frames;
    };
    std::vector<Span> spans;
    std::size_t extent = 0;
    for (const auto &part : parts)
    {
        const auto &c = part.clip;
        if (!c.channels || !c.sample_rate || c.samples.empty() || c.samples.size() % c.channels ||
            !std::isfinite(part.start_seconds) || part.start_seconds < 0 || !std::isfinite(part.gain))
            throw Error("Audio mix part has invalid timing, gain or PCM");
        const auto source_frames = std::uint64_t(c.samples.size() / c.channels);
        if (part.start_seconds * rate >= double(max_frames) ||
            source_frames > (std::numeric_limits<std::uint64_t>::max() - c.sample_rate) / rate)
            throw Error("Audio mix exceeds addressable memory");
        const auto start = std::uint64_t(std::llround(part.start_seconds * rate));
        const auto frames = (source_frames * rate + c.sample_rate - 1) / c.sample_rate;
        if (start > max_frames || frames > max_frames - start)
            throw Error("Audio mix exceeds addressable memory");
        extent = std::max(extent, static_cast<std::size_t>(start + frames));
        spans.push_back({&part, static_cast<std::size_t>(start), static_cast<std::size_t>(frames)});
    }
    AudioClip out;
    out.name = parts.front().clip.name;
    out.sample_rate = rate;
    out.channels = channels;
    out.samples.resize(extent * channels);
    constexpr std::size_t tile_frames = 4096;
    std::vector<double> accum; // 1 tile buffer reused for every tile
    for (std::size_t tile = 0; tile < extent; tile += tile_frames)
    {
        const auto frames = std::min(tile_frames, extent - tile);
        accum.assign(frames * channels, 0.0);
        for (const auto &span : spans)
        {
            const auto begin = std::max(tile, span.start), end = std::min(tile + frames, span.start + span.frames);
            if (begin >= end)
                continue;
            const auto &part = *span.part;
            const auto &clip = part.clip;
            const auto source_frames = clip.samples.size() / clip.channels;
            auto lane = [&](std::size_t frame, unsigned channel) {
                if (channels == 1 && clip.channels > 1)
                {
                    double sum = 0;
                    for (unsigned c = 0; c < clip.channels; ++c)
                        sum += clip.samples[frame * clip.channels + c];
                    return sum / clip.channels;
                }
                const auto source_channel = clip.channels == 1 ? 0u : std::min<unsigned>(channel, clip.channels - 1);
                return double(clip.samples[frame * clip.channels + source_channel]);
            };
            for (std::size_t f = begin; f < end; ++f)
            {
                const auto numerator = std::uint64_t(f - span.start) * clip.sample_rate;
                const auto first = std::min<std::size_t>(numerator / rate, source_frames - 1),
                           second = std::min(first + 1, source_frames - 1);
                const auto fraction = double(numerator % rate) / rate;
                for (unsigned c = 0; c < channels; ++c)
                    accum[(f - tile) * channels + c] +=
                        (lane(first, c) * (1 - fraction) + lane(second, c) * fraction) * part.gain;
            }
        }
        for (std::size_t i = 0; i < accum.size(); ++i)
            out.samples[tile * channels + i] =
                static_cast<std::int16_t>(std::clamp(std::lround(accum[i]), -32768l, 32767l));
    }
    out.warnings.push_back(
        "Preview mix uses explicit source timing/gain and deterministic linear resampling; game DSP/controller graphs are not recreated.");
    return out;
}
}
