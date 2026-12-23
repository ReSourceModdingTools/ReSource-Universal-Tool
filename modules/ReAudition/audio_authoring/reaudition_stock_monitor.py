"""Level-matched stock audition isolated from the authored mixer."""

from array import array
from collections import deque
import ctypes as c
import math

from reaudition_preview import BANK_PREVIEW_CACHE_BYTES, PreviewOutput, WaveHeader
from reaudition_audio_settings import checked_settings, CHUNK_MS

ANALYSIS_FLOOR = 10 ** (-70 / 20)
OUTPUT_CEILING = 10 ** (-6 / 20)
AUDITION_PEAK_DB = -18


def live_peak_frames(rate):
    return max(1, rate // 1000)


class StockMonitor:
    def __init__(self, sink, *, record_waveform=True):
        self.sink = sink
        self.record_waveform = record_waveform
        self.source_peak = 0.0
        self.signalled_frames = 0
        self.waveform = {}
        self.pending = deque()
        self.pending_frames = 0
        self.lookahead_frames = sink.rate * checked_settings()['lookahead_ms'] // 1000
        self.current_gain = None
        self.target_gain = None
        self.gain_step = 0.0
        self.gain_remaining = 0

    def configure_audio(self, values):
        values = checked_settings(values)
        self.lookahead_frames = self.sink.rate * values['lookahead_ms'] // 1000
        configure = getattr(self.sink, 'configure_buffering', None)
        if configure is not None:
            configure(values)

    def reset(self):
        self.sink.reset()
        self.source_peak = 0.0
        self.signalled_frames = 0
        self.waveform.clear()
        self.pending.clear()
        self.pending_frames = 0
        self.current_gain = self.target_gain = None
        self.gain_step = 0.0
        self.gain_remaining = 0

    def submit(self, planes, frames, trim_db, *, level_db=-18, normalize=False):
        block_peak = max((abs(value) for plane in planes for value in plane if math.isfinite(value)), default=0)
        if block_peak >= ANALYSIS_FLOOR:
            self.source_peak = max(self.source_peak, block_peak)
            self.signalled_frames += frames
        self.pending.append((planes, frames, trim_db, level_db, normalize))
        self.pending_frames += frames
        ready = []
        while self.pending and (not normalize or self.pending_frames - self.pending[0][1] >= self.lookahead_frames):
            row = self.pending.popleft()
            self.pending_frames -= row[1]
            ready.append(row)
        return self.render_pending(ready, len(planes))

    def finish(self):
        rows = list(self.pending)
        self.pending.clear()
        self.pending_frames = 0
        channels = len(rows[0][0]) if rows else 0
        return self.render_pending(rows, channels)

    def render_pending(self, rows, channels):
        pcm = array('h')
        limit = 32767
        for planes, frames, trim_db, level_db, normalize in rows:
            if normalize:
                target = 10 ** ((level_db + trim_db) / 20)
                gain = min(1000, target / self.source_peak) if self.source_peak else 0
            else:
                gain = 10 ** ((level_db + trim_db) / 20)
            if self.current_gain is None:
                self.current_gain = gain
            if gain != self.target_gain:
                self.target_gain = gain
                self.gain_remaining = max(1, self.sink.rate // 200)
                self.gain_step = (gain - self.current_gain) / self.gain_remaining
            for frame in zip(*planes):
                if self.gain_remaining:
                    self.current_gain += self.gain_step
                    self.gain_remaining -= 1
                    if not self.gain_remaining:
                        self.current_gain = self.target_gain
                for value in frame:
                    pcm.append(
                        max(-limit, min(limit, round(value * self.current_gain * 32767))) if math.isfinite(value) else 0
                    )
        if pcm:
            frames = len(pcm) // channels
            if self.record_waveform:
                self.collect_waveform(pcm, frames, channels)
            self.sink.write(pcm.tobytes())
        peaks = [max(map(abs, pcm[channel::channels]), default=0) / 32768 for channel in range(channels)]
        return peaks, pcm

    def collect_waveform(self, pcm, frames, channels):
        first = self.sink.rendered_frames
        bin_frames = live_peak_frames(self.sink.rate)
        offset = 0
        while offset < frames:
            index, within = divmod(first + offset, bin_frames)
            count = min(frames - offset, bin_frames - within)
            samples = pcm[offset * channels : (offset + count) * channels]
            low, high = min(samples), max(samples)
            if index in self.waveform:
                previous_low, previous_high = self.waveform[index]
                low, high = min(low, previous_low), max(high, previous_high)
            self.waveform[index] = low, high
            offset += count

    def take_waveform(self):
        points = self.waveform
        self.waveform = {}
        return list(points.items())


class StockMonitorOutput(PreviewOutput):
    """Write bounded PCM chunks to a preview-only Windows waveOut handle."""

    def __init__(self, channels, rate):
        super().__init__()
        self.blocks = deque()
        self.history = bytearray()
        self.history_start = 0
        self.write_cursor = self.position_origin = 0
        self.queued_bytes = 0
        self.primed = False
        self.paused_by_user = False
        self.finished = False
        self.open(channels, rate)
        self.chunk_bytes = max(1, rate * CHUNK_MS // 1000) * self.block_align
        self.configure_buffering(checked_settings())
        self.underruns = 0
        self.history_capacity = BANK_PREVIEW_CACHE_BYTES
        self.call("Pause", self.device)

    def configure_buffering(self, values):
        values = checked_settings(values)
        # Whole output chunks keep submitted buffers aligned to PCM frames.
        self.start_bytes = max(1, (values['buffer_ms'] + CHUNK_MS - 1) // CHUNK_MS) * self.chunk_bytes
        self.target_bytes = max(1, (values['queue_ms'] + CHUNK_MS - 1) // CHUNK_MS) * self.chunk_bytes

    @property
    def rendered_bytes(self):
        return self.history_start + len(self.history)

    @property
    def rendered_frames(self):
        return self.rendered_bytes // self.block_align

    @property
    def can_render(self):
        return self.rendered_bytes - self.write_cursor + self.queued_bytes < self.target_bytes

    @property
    def drained(self):
        return self.finished and not self.blocks and self.write_cursor == self.rendered_bytes

    def played_seconds(self):
        return super().played_seconds() + self.position_origin / (self.rate * self.block_align)

    @property
    def preview_gain(self):
        # The monitor already enforces a ceiling in the PCM samples.
        return 1.0

    def release_completed(self):
        while self.blocks and self.blocks[0][0].flags & 1:
            header, _ = self.blocks[0]
            self.call("UnprepareHeader", self.device, c.byref(header), c.sizeof(header))
            self.queued_bytes -= header.length
            self.blocks.popleft()

    def submit_chunk(self, size):
        start = self.write_cursor - self.history_start
        buffer = c.create_string_buffer(bytes(self.history[start : start + size]), size)
        header = WaveHeader(c.addressof(buffer), size)
        self.call("PrepareHeader", self.device, c.byref(header), c.sizeof(header))
        self.blocks.append((header, buffer))
        self.queued_bytes += size
        self.write_cursor += size
        self.call("Write", self.device, c.byref(header), c.sizeof(header))

    def write(self, data):
        self.history.extend(data)
        # Trim in batches so every mixer quantum doesn't shift a 30-second buffer.
        trim = min(len(self.history) - self.history_capacity, self.write_cursor - self.history_start)
        if trim >= 100 * self.chunk_bytes:
            del self.history[:trim]
            self.history_start += trim
        self.refill()

    def refill(self):
        self.release_completed()
        if self.primed and not self.blocks and not self.finished and not self.paused_by_user:
            # Recover from a device queue underrun with a real reservoir, not a
            # succession of tiny immediately-playing buffers.
            self.underruns += 1
            self.primed = False
            self.call('Pause', self.device)
            # Grow the reservoir after actual starvation, without changing saved preferences.
            max_start = max(self.start_bytes, self.rate * self.block_align // 2)
            max_queue = max(self.target_bytes, 2 * self.rate * self.block_align)
            self.start_bytes = min(max_start, max(self.start_bytes + 2 * self.chunk_bytes, self.start_bytes * 3 // 2))
            self.target_bytes = min(max_queue, max(self.target_bytes * 3 // 2, self.start_bytes * 2))
            self.start_bytes = (self.start_bytes + self.chunk_bytes - 1) // self.chunk_bytes * self.chunk_bytes
            self.target_bytes = (self.target_bytes + self.chunk_bytes - 1) // self.chunk_bytes * self.chunk_bytes
        while self.queued_bytes < self.target_bytes:
            available = self.rendered_bytes - self.write_cursor
            if available < self.chunk_bytes and (not self.finished or not available):
                break
            self.submit_chunk(min(available, self.chunk_bytes))
        if not self.primed and (self.queued_bytes >= self.start_bytes or self.finished and self.blocks):
            self.primed = True
            if not self.paused_by_user:
                self.call("Restart", self.device)

    def finish(self):
        self.finished = True
        self.refill()

    def seek(self, seconds):
        if not self.history:
            return
        offset = round(seconds * self.rate) * self.block_align
        offset = max(self.history_start, min(offset, self.rendered_bytes - self.block_align))
        self.clear_queue()
        self.write_cursor = self.position_origin = offset
        self.refill()

    def pause(self):
        self.paused_by_user = True
        self.call("Pause", self.device)

    def resume(self):
        self.paused_by_user = False
        if self.primed:
            self.call("Restart", self.device)

    def clear_queue(self):
        self.call("Reset", self.device)
        self.release_completed()
        self.primed = False
        self.call("Pause", self.device)

    def reset(self):
        self.clear_queue()
        self.history.clear()
        self.history_start = self.write_cursor = self.position_origin = 0
        self.paused_by_user = self.finished = False
        self.underruns = 0

    def close(self):
        if self.device:
            self.reset()
            self.call("Close", self.device)
            self.device = c.c_void_p()
