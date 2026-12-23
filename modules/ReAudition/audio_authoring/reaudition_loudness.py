"""Streaming mono/stereo preview loudness from the master PCM signal."""

from collections import deque
import math

LOUDNESS_OFFSET = -0.691
ABSOLUTE_GATE_ENERGY = 10 ** ((-70 - LOUDNESS_OFFSET) / 10)


def k_weighting(rate):
    """Return the two BS.1770 K-weighting biquads for the device sample rate."""
    # These filter parameters reproduce the reference coefficients at 48 kHz.
    shelf_k = math.tan(math.pi * 1681.974450955533 / rate)
    shelf_q = 0.7071752369554196
    hi = 10 ** (3.999843853973347 / 20)
    mid = hi**0.4996667741545416
    shelf_denom = 1 + shelf_k / shelf_q + shelf_k * shelf_k
    shelf = tuple(
        value / shelf_denom
        for value in (
            hi + mid * shelf_k / shelf_q + shelf_k * shelf_k,
            2 * (shelf_k * shelf_k - hi),
            hi - mid * shelf_k / shelf_q + shelf_k * shelf_k,
            2 * (shelf_k * shelf_k - 1),
            1 - shelf_k / shelf_q + shelf_k * shelf_k,
        )
    )
    highpass_k = math.tan(math.pi * 38.13547087602444 / rate)
    highpass_q = 0.5003270373238773
    highpass_denom = 1 + highpass_k / highpass_q + highpass_k * highpass_k
    highpass = (
        1,
        -2,
        1,
        2 * (highpass_k * highpass_k - 1) / highpass_denom,
        (1 - highpass_k / highpass_q + highpass_k * highpass_k) / highpass_denom,
    )
    return shelf, highpass


def energy_to_lufs(energy):
    # No finite LUFS value exists for silence or for an incomplete window.
    return LOUDNESS_OFFSET + 10 * math.log10(energy) if energy and energy > 0 else None


class LoudnessMeter:
    """Accept float samples and retain only 100 ms energy blocks."""

    def __init__(self, rate, channels):
        if type(rate) is not int or rate < 8000 or channels not in (1, 2):
            raise ValueError("Loudness preview requires mono or stereo PCM at 8 kHz or higher.")
        self.rate = rate
        self.channels = channels
        self.shelf, self.highpass = k_weighting(rate)
        self.reset()

    def reset(self):
        self.filter_state = [[0.0, 0.0, 0.0, 0.0] for _ in range(self.channels)]
        self.frames = 0
        self.chunk_count = 0
        self.chunk_energy = 0.0
        self.recent = deque(maxlen=30)
        self.gated_blocks = []
        self.absolute_sum = 0.0
        self.integrated_chunk = None
        self.integrated = None

    def push(self, samples, *, planar=False):
        channels = self.channels
        count = len(samples)
        if count % channels:
            raise ValueError("Loudness preview requires complete PCM frames.")
        frame_count = count // channels
        stride = 1 if planar else channels
        b0, b1, b2, a1, a2 = self.shelf
        c0, c1, c2, d1, d2 = self.highpass
        states = self.filter_state
        offset = 0
        while offset < count:
            # Round absolute boundaries so odd sample rates do not drift over time.
            frame_limit = ((self.chunk_count + 1) * self.rate + 5) // 10
            frames = min((count - offset) // channels, frame_limit - self.frames)
            end = offset + frames * channels
            energy = 0.0
            for channel, state in enumerate(states):
                sz1, sz2, hz1, hz2 = state
                first = channel * frame_count + offset // channels if planar else offset + channel
                for index in range(first, first + frames * stride, stride):
                    sample = samples[index]
                    if not math.isfinite(sample):
                        sample = 0.0
                    shelf = b0 * sample + sz1
                    sz1 = b1 * sample - a1 * shelf + sz2
                    sz2 = b2 * sample - a2 * shelf
                    weighted = c0 * shelf + hz1
                    hz1 = c1 * shelf - d1 * weighted + hz2
                    hz2 = c2 * shelf - d2 * weighted
                    energy += weighted * weighted
                state[:] = (sz1, sz2, hz1, hz2)
            self.chunk_energy += energy
            self.frames += frames
            offset = end
            if self.frames == frame_limit:
                self.finish_chunk(frame_limit)

    def finish_chunk(self, end_frame):
        start_frame = (self.chunk_count * self.rate + 5) // 10
        self.recent.append((end_frame - start_frame, self.chunk_energy))
        self.chunk_count += 1
        self.chunk_energy = 0.0
        momentary = self.window_energy(4)
        if momentary is not None and momentary > ABSOLUTE_GATE_ENERGY:
            self.gated_blocks.append(momentary)
            self.absolute_sum += momentary

    def window_energy(self, chunks):
        if len(self.recent) < chunks:
            return None
        window = list(self.recent)[-chunks:]
        return sum(energy for _, energy in window) / sum(count for count, _ in window)

    def values(self):
        # Re-evaluate the relative gate about once per second instead of
        # scanning the integrated history at the GUI refresh frequency.
        if self.gated_blocks and (self.integrated_chunk is None or self.chunk_count - self.integrated_chunk >= 10):
            threshold = max(ABSOLUTE_GATE_ENERGY, 0.1 * self.absolute_sum / len(self.gated_blocks))
            total, count = 0.0, 0
            for energy in self.gated_blocks:
                if energy > threshold:
                    total += energy
                    count += 1
            self.integrated = energy_to_lufs(total / count) if count else None
            self.integrated_chunk = self.chunk_count
        return {
            "momentary": energy_to_lufs(self.window_energy(4)),
            "short_term": energy_to_lufs(self.window_energy(30)),
            "integrated": self.integrated,
        }
