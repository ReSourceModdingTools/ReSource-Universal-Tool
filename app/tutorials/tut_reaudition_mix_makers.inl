// Example makers for the ReAudition mixing tutorials (tut_reaudition_mix.cpp).
// Part 1 (tut_reaudition.cpp) includes this file at file scope, outside any namespace, and must add exactly this line:
//     RSR_TUTORIAL_EXAMPLE("reaudition/mix_loop.wav", make_mix_loop);
#include "formats/audio.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <string>

// A short synthesised pattern: low hits, higher answers and a little hiss, so level, EQ and echo are easy to hear.
static bool make_mix_loop(const std::filesystem::path &out, std::string &error)
{
    try
    {
        rsr::AudioClip clip;
        clip.name = "mix_loop";
        clip.sample_rate = rsr::MilesBankProfile::mix_rate;
        clip.channels = 2;
        const double rate = clip.sample_rate, seconds = 4, beat = .5;
        const auto frames = std::size_t(rate * seconds);
        clip.samples.reserve(frames * clip.channels);
        std::uint32_t noise = 1;
        for (std::size_t i = 0; i < frames; ++i)
        {
            const double t = double(i) / rate, local = std::fmod(t, beat);
            const bool low = int(t / beat) % 2 == 0;
            const double phase = 2 * std::numbers::pi * (low ? 110. : 660.) * local;
            // Ramp each hit in and out so no click is written.
            const double shape = std::min(local * 200, 1.) * std::exp(-local * 9) * std::min((beat - local) * 200, 1.);
            noise = noise * 1664525u + 1013904223u;
            const double hiss = (double(noise >> 16) / 32768 - 1) * .05 * shape;
            const double tone = (std::sin(phase) + .3 * std::sin(phase * 3)) * (low ? .5 : .22) * shape;
            clip.samples.push_back(std::int16_t(std::lround((tone * (low ? 1. : .7) + hiss) * 32767)));
            clip.samples.push_back(std::int16_t(std::lround((tone * (low ? 1. : 1.2) + hiss) * 32767)));
        }
        const auto bytes = rsr::encode_wav(clip);
        std::ofstream file(out, std::ios::binary);
        file.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
        file.close();
        if (!file)
            error = "The example sound could not be written to the tutorial folder.";
        return bool(file);
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
