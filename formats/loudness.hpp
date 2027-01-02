#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace rsr
{
// Integrated loudness in LUFS of a mono signal; -100 when there is none. shortTerm receives the loudness of the last
// 3 seconds at every 100 ms.
inline float measure_loudness(const std::vector<float> &pcm, int rate, double length,
                              std::vector<float> *shortTerm = nullptr)
{
    // K weighting on the mono analysis signal. ITU-R BS.1770 specifies the shelf and
    // high-pass coefficients below at 48 kHz, so the signal is resampled to that rate.
    constexpr double kWeightingRate = 48000;
    struct Stage
    {
        double b0, b1, b2, a1, a2, z1 = 0, z2 = 0;
        double process(double x)
        {
            double out = b0 * x + z1;
            z1 = b1 * x - a1 * out + z2;
            z2 = b2 * x - a2 * out;
            return out;
        }
    };
    Stage shelf{1.53512485958697, -2.69169618940638, 1.19839281085285, -1.69065929318241, .73248077421585};
    Stage highPass{1, -2, 1, -1.99004745483398, .99007225036621};
    auto loudness = [](double energy) {
        return float(-.691 + 10 * std::log10(std::max(1e-10, energy)));
    };
    if (shortTerm)
        shortTerm->clear();
    if (pcm.empty() || rate <= 0)
        return -100;
    std::vector<double> sums{0}, windows;
    double energy = 0;
    const auto frames = std::max<std::int64_t>(1, std::int64_t(length * kWeightingRate));
    for (std::int64_t i = 0; i < frames; ++i)
    {
        double index = double(i) * rate / kWeightingRate;
        std::size_t k = std::min(pcm.size() - 1, std::size_t(index));
        double x = std::lerp(double(pcm[k]), double(pcm[std::min(k + 1, pcm.size() - 1)]), index - k);
        double y = highPass.process(shelf.process(x));
        energy += y * y;
        if ((i + 1) % 4800 && i + 1 != frames)
            continue;
        sums.push_back(energy);
        const auto n = std::int64_t(sums.size()) - 1;
        const auto first = std::max<std::int64_t>(0, n - 30);
        if (shortTerm)
            shortTerm->push_back(loudness((energy - sums[std::size_t(first)]) / double(i + 1 - first * 4800)));
        if (n >= 4 || frames < 19200 && i + 1 == frames)
        {
            const auto start = std::max<std::int64_t>(0, n - 4);
            double e = (energy - sums[std::size_t(start)]) / double(i + 1 - start * 4800);
            if (loudness(e) > -70)
                windows.push_back(e);
        }
    }
    auto average = [&](double cutoff) {
        double total = 0;
        int n = 0;
        for (double value : windows)
            if (value >= cutoff)
            {
                total += value;
                ++n;
            }
        return total / std::max(n, 1);
    };
    return loudness(average(average(0) * .1));
}
}
