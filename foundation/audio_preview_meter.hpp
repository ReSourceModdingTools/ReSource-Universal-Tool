#pragma once
#include <atomic>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

// Local Alpha metering; no allocation or locking in the audio callback.
class AudioPreviewMeter
{
  public:
    struct Reading
    {
        float rms;
        float peak;
        bool clipping;
    };
    void Reset()
    {
        rms.store(0.0f);
        peak.store(0.0f);
        clipping.store(false);
    }
    void Process(const void *buffer, size_t count, size_t totalCount, bool floating, float gain)
    {
        double squares = 0;
        float blockPeak = 0;
        bool clip = false;
        const auto bytes = static_cast<const char *>(buffer);
        for (size_t i = 0; i < count; ++i)
        {
            float value;
            if (floating)
                memcpy(&value, bytes + i * sizeof(float), sizeof(float));
            else
            {
                int16_t v;
                memcpy(&v, bytes + i * sizeof(v), sizeof(v));
                value = v / 32768.0f;
            }
            if (!std::isfinite(value))
                continue;
            const float amplitude = std::fabs(value) * gain;
            blockPeak = std::max(blockPeak, amplitude);
            squares += static_cast<double>(amplitude) * amplitude;
            // Integer endpoint samples indicate digital full scale, not proof of prior clipping.
            clip |= amplitude >= (floating ? 1.0f : 32767.0f / 32768.0f);
        }
        rms.store(totalCount ? static_cast<float>(std::sqrt(squares / totalCount)) : 0.0f);
        float previous = peak.load();
        while (previous < blockPeak && !peak.compare_exchange_weak(previous, blockPeak))
        {
        }
        if (clip)
            clipping.store(true);
    }
    Reading Consume() { return {rms.load(), peak.exchange(0.0f), clipping.exchange(false)}; }

  private:
    std::atomic<float> rms{0.0f}, peak{0.0f};
    std::atomic<bool> clipping{false};
};
