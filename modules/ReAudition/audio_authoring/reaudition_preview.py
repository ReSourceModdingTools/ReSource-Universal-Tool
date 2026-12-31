"""Local source audition on Windows, with an isolated Bink decode worker."""

from array import array
from collections import deque
import ctypes as c
import math
from ctypes import wintypes as w
from io import BytesIO
from pathlib import Path
import struct
import subprocess
import sys
import wave

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
from rut_scratch import TemporaryDirectory  # noqa: E402
from miles_s3_mod import bink_decoder
from reaudition_multichannel import PreviewWave, mix_planes
from miles_v40_pack import bink_info, pcm_info


import audio_profiles

PREVIEW_SECONDS = audio_profiles.preview()["quick_seconds"]
BANK_PREVIEW_CACHE_BYTES = audio_profiles.preview_cache_bytes()
MIN_PREVIEW_TRIM_DB, MAX_PREVIEW_TRIM_DB = audio_profiles.preview()["trim_db_range"]
SOURCE_PREVIEW_GAIN = 0.25


class WaveFormat(c.Structure):
    _pack_ = 1
    _fields_ = [
        ("format", w.WORD),
        ("channels", w.WORD),
        ("rate", w.DWORD),
        ("bytes_per_second", w.DWORD),
        ("block_align", w.WORD),
        ("bits", w.WORD),
        ("extra_size", w.WORD),
    ]


class WaveHeader(c.Structure):
    _fields_ = [
        ("data", c.c_void_p),
        ("length", w.DWORD),
        ("recorded", w.DWORD),
        ("user", c.c_size_t),
        ("flags", w.DWORD),
        ("loops", w.DWORD),
        ("next", c.c_void_p),
        ("reserved", c.c_size_t),
    ]


class WaveTime(c.Structure):
    _fields_ = [("format", w.UINT), ("value", w.DWORD), ("reserved", w.DWORD)]


class PreviewOutput:
    def __init__(self):
        self.api = c.WinDLL("winmm", winmode=0x800)
        signatures = {
            "Open": [c.POINTER(c.c_void_p), w.UINT, c.POINTER(WaveFormat), c.c_size_t, c.c_size_t, w.DWORD],
            "PrepareHeader": [c.c_void_p, c.POINTER(WaveHeader), w.UINT],
            "Write": [c.c_void_p, c.POINTER(WaveHeader), w.UINT],
            "UnprepareHeader": [c.c_void_p, c.POINTER(WaveHeader), w.UINT],
            "GetPosition": [c.c_void_p, c.POINTER(WaveTime), w.UINT],
            "SetVolume": [c.c_void_p, w.DWORD],
            **{name: [c.c_void_p] for name in ("Close", "Pause", "Restart", "Reset")},
        }
        for name, signature in signatures.items():
            fn = getattr(self.api, "waveOut" + name)
            fn.argtypes, fn.restype = signature, w.UINT
        self.device = c.c_void_p()
        self.header = None
        self.buffer = None
        self.prepared = False
        self.paused = False
        self.rate = self.block_align = 0
        self.buffer_start = 0
        self.pan = 0.0
        self.source_channels = 2
        self.trim_db = 0
        self.gain_limit = 1.0
        self.device_volume = False

    def call(self, operation, *args):
        status = getattr(self.api, "waveOut" + operation)(*args)
        if status:
            raise OSError(f"Audio output could not {operation.lower()} (Windows audio error {status}).")

    @property
    def active(self):
        return bool(self.device) and not (self.header.flags & 1)

    def play(self, channels, rate, samples, *, offset=0):
        self.stop()
        try:
            self.open(channels, rate)
            self.buffer = self.quiet_buffer(samples)
            self.queue_buffer(self.seek_byte(offset))
        except OSError:
            self.stop()
            raise

    def queue_buffer(self, first):
        length = len(self.buffer) * 2 - first
        self.header = WaveHeader(c.addressof(self.buffer) + first, length)
        self.call("PrepareHeader", self.device, c.byref(self.header), c.sizeof(self.header))
        self.prepared = True
        self.call("Write", self.device, c.byref(self.header), c.sizeof(self.header))
        self.buffer_start = first

    def seek_byte(self, seconds):
        last_frame = len(self.buffer) * 2 // self.block_align - 1
        return max(0, min(last_frame, round(seconds * self.rate))) * self.block_align

    def seek(self, seconds):
        """Requeue the existing PCM at a frame boundary without decoding again."""
        first = self.seek_byte(seconds)
        paused = self.paused
        self.clear_buffer()
        if paused:
            self.call("Pause", self.device)
        self.queue_buffer(first)
        return first / (self.rate * self.block_align)

    def quiet_buffer(self, samples):
        pcm = array("h")
        pcm.frombytes(samples)
        if self.source_channels == 1:
            pcm = array("h", (value for sample in pcm for value in (sample, sample)))
        if not self.device_volume:
            gain = self.preview_gain
            pcm = array("h", (round(value * gain) for value in pcm))
        return (c.c_int16 * len(pcm)).from_buffer(pcm)

    @property
    def preview_gain(self):
        return min(self.gain_limit, SOURCE_PREVIEW_GAIN * 10 ** (self.trim_db / 20))

    def set_trim(self, db):
        self.trim_db = db
        if self.device and self.device_volume:
            self.write_volume()

    def set_pan(self, value):
        value = float(value)
        if not math.isfinite(value) or not -100 <= value <= 100:
            raise ValueError('Preview pan must be between -100 and 100.')
        self.pan = value
        if self.device and not self.write_volume():
            raise OSError('The preview output could not apply stereo pan.')

    def write_volume(self):
        left = round(self.preview_gain * min(1.0, 1 - self.pan / 100.0) * 0xFFFF)
        right = round(self.preview_gain * min(1.0, 1 + self.pan / 100.0) * 0xFFFF)
        return self.api.waveOutSetVolume(self.device, left | (right << 16)) == 0

    def open(self, channels, rate):
        self.audition_muted = None
        self.source_channels = channels
        channels = 2 if channels == 1 else channels
        align = channels * 2
        self.rate, self.block_align = rate, align
        fmt = WaveFormat(1, channels, rate, rate * align, align, 16, 0)
        self.call("Open", c.byref(self.device), 0xFFFFFFFF, c.byref(fmt), 0, 0, 0)
        self.device_volume = self.write_volume()
        if self.pan and not self.device_volume:
            raise OSError("The preview output does not support stereo pan.")

    def toggle(self):
        self.call("Restart" if self.paused else "Pause", self.device)
        self.paused = not self.paused

    def played_seconds(self):
        elapsed = WaveTime(4)  # TIME_BYTES
        self.call("GetPosition", self.device, c.byref(elapsed), c.sizeof(elapsed))
        units_per_second = {1: 1000, 2: self.rate, 4: self.rate * self.block_align}
        units = units_per_second.get(elapsed.format)
        return elapsed.value / units if units else 0

    def timing(self):
        duration = self.header.length / (self.rate * self.block_align)
        return min(self.played_seconds(), duration), duration

    def buffer_peaks(self, buffer, first=0, end=None):
        channels = self.block_align // 2
        scale = (self.preview_gain if self.device_volume else 1) / 32768
        return tuple(
            max(map(abs, buffer[first * channels + channel : end : channels]), default=0) * scale
            for channel in range(channels)
        )

    def meter_peaks(self, position):
        if self.paused:
            return ()
        offset = self.buffer_start // self.block_align
        stop = offset + round(position * self.rate)
        first = max(offset, stop - self.rate // 10)
        return self.buffer_peaks(self.buffer, first, stop * (self.block_align // 2))

    def clear_buffer(self):
        self.call("Reset", self.device)
        if self.prepared:
            self.call("UnprepareHeader", self.device, c.byref(self.header), c.sizeof(self.header))
            self.prepared = False

    def stop(self):
        if self.device:
            self.clear_buffer()
            self.call("Close", self.device)
            self.device = c.c_void_p()
        self.header = self.buffer = None
        self.paused = False


def read_loop_block(wav, cursor, start, end, frame_count):
    """Read an interleaved buffer, wrapping at the exclusive loop end."""
    cursor = cursor if start <= cursor < end else start
    head_count = min(frame_count, end - cursor)
    wav.setpos(cursor)
    head = wav.readframes(head_count)
    remaining = frame_count - head_count
    if remaining:
        width = end - start
        wav.setpos(start)
        prefix = wav.readframes(min(width, remaining))
        repeats, tail = divmod(remaining, width)
        stride = wav.getnchannels() * wav.getsampwidth()
        head += prefix * repeats + prefix[: tail * stride]
    return head, start + (cursor - start + frame_count) % (end - start)


class LoopPreviewOutput(PreviewOutput):
    """Keep short buffers queued so range edits reach the device during drag."""

    def __init__(self):
        super().__init__()
        self.blocks = deque()
        self.wav = None
        self.next_frame = self.queued_frames = 0
        self.active_buffer = None

    @property
    def active(self):
        return bool(self.device)

    def play(self, source, bounds, offset):
        self.stop()
        self.wav = PreviewWave(BytesIO(source) if isinstance(source, bytes) else source)
        try:
            channels, rate = preview_format(self.wav)
            self.next_frame = round(offset * rate)
            self.open(channels, rate)
            self.service(bounds)
        except (OSError, ValueError, wave.Error):
            self.stop()
            raise

    def service(self, bounds):
        played = round(self.played_seconds() * self.rate)
        cursor = self.next_frame
        self.active_buffer = None
        for _, buffer, queued_at, source_at, low, high in self.blocks:
            if queued_at > played:
                break
            cursor = low + (source_at - low + played - queued_at) % (high - low)
            self.active_buffer = buffer
        while self.blocks and self.blocks[0][0].flags & 1:
            header = self.blocks[0][0]
            self.call("UnprepareHeader", self.device, c.byref(header), c.sizeof(header))
            self.blocks.popleft()
        if self.paused:
            return cursor / self.rate
        frames = self.wav.getnframes()
        low = min(frames - 1, max(0, round(bounds[0] * self.rate)))
        high = min(frames, max(low + 1, round(bounds[1] * self.rate)))
        frame_count = max(1, self.rate // 50)
        while len(self.blocks) < 3:
            source_at = self.next_frame if low <= self.next_frame < high else low
            samples, self.next_frame = read_loop_block(self.wav, source_at, low, high, frame_count)
            if len(samples) != frame_count * self.wav.getnchannels() * 2:
                raise ValueError("The WAV contains missing or incomplete audio frames.")
            buffer = self.quiet_buffer(samples)
            header = WaveHeader(c.addressof(buffer), len(buffer) * 2)
            self.call("PrepareHeader", self.device, c.byref(header), c.sizeof(header))
            self.blocks.append((header, buffer, self.queued_frames, source_at, low, high))
            self.call("Write", self.device, c.byref(header), c.sizeof(header))
            self.queued_frames += frame_count
        return cursor / self.rate

    def meter_peaks(self, _position):
        return self.buffer_peaks(self.active_buffer) if not self.paused and self.active_buffer is not None else ()

    def stop(self):
        if self.device:
            self.call("Reset", self.device)
            while self.blocks:
                header = self.blocks[0][0]
                self.call("UnprepareHeader", self.device, c.byref(header), c.sizeof(header))
                self.blocks.popleft()
            self.call("Close", self.device)
            self.device = c.c_void_p()
        if self.wav:
            self.wav.close()
            self.wav = None
        self.next_frame = self.queued_frames = 0
        self.active_buffer = None
        self.paused = False


def preview_format(wav):
    channels, rate = wav.getnchannels(), wav.getframerate()
    if channels not in (1, 2) or wav.getsampwidth() != 2 or not rate:
        raise ValueError("The audition stream must be normalized to mono/stereo signed-16 PCM.")
    if not wav.getnframes():
        raise ValueError("The WAV contains no audio frames.")
    return channels, rate


def read_preview(path, processing=None, offset=0, *, full=False):
    source = BytesIO(pcm_info(path, processing)[0]) if processing else str(path)
    with PreviewWave(source) as wav:
        channels, rate = preview_format(wav)
        first = min(max(0, round(offset * rate)), max(0, wav.getnframes() - 1))
        wav.setpos(first)
        remaining = wav.getnframes() - first
        frame_count = remaining if full else min(remaining, rate * PREVIEW_SECONDS)
        if full and frame_count * channels * 2 > BANK_PREVIEW_CACHE_BYTES:
            raise ValueError("This sound is larger than the bank preview cache.")
        samples = wav.readframes(frame_count)
        if not frame_count or len(samples) != frame_count * channels * 2:
            raise ValueError("The WAV contains missing or incomplete audio frames.")
        return channels, rate, samples, wav.getnframes() > first + frame_count


def bink_codec(path, ship):
    """The Bink decoder of the game this source belongs to, or None for a WAV."""
    if path.suffix.casefold() == ".wav":
        return None
    if path.suffix.casefold() != ".bcf":
        raise ValueError("Choose a WAV or Bink Audio source to preview.")
    codec_file = ship.parent.parent / "binkawin64.dll"
    if not codec_file.is_file():
        codec_file = ship.parent.parent / "bin" / "x64_retail" / "binkawin64.dll"
    if not codec_file.is_file():
        raise ValueError("Set the Miles audio folder to preview Bink Audio sources.")
    return codec_file


def decode_here(path, ship):
    """preview_source of a whole recording inside this process, for a worker that decodes many of them."""
    codec_file = bink_codec(path, ship)
    if codec_file is None:
        return read_preview(path, full=True)
    c.WinDLL("kernel32", winmode=0x800).SetErrorMode(0x8003)
    target = path.with_name(path.name + ".wav")
    decode_bink(path, codec_file, target, full=True)
    return read_preview(target, full=True)


def preview_source(path, ship, processing=None, offset=0, *, full=True):
    codec_file = bink_codec(path, ship)
    if codec_file is None:
        return read_preview(path, processing, offset, full=full)
    with TemporaryDirectory(prefix="reverberate-preview-") as directory:
        target = Path(directory) / "preview.wav"
        command = [
            str(Path(sys.executable).with_name("python.exe")),
            "-B",
            str(Path(__file__)),
            str(path),
            str(codec_file),
            str(target),
        ]
        if full:
            command.append("--full")
        result = subprocess.run(
            command,
            capture_output=True,
            text=True,
            timeout=audio_profiles.worker_timeout("bink_full" if full else "bink_preview", path.stat().st_size),
            creationflags=subprocess.CREATE_NO_WINDOW,
        )
        if result.returncode:
            raise ValueError(result.stderr.strip() or "The Bink decoder could not preview this source.")
        channels, rate, samples, _ = read_preview(target, offset=offset, full=full)
        return channels, rate, samples, result.stdout.strip() == "limited"


def loop_preview_source(path, ship, processing):
    if path.suffix.casefold() == ".wav":
        return pcm_info(path, processing)[0] if processing else path
    channels, rate, samples, _ = preview_source(path, ship, processing)
    memory = BytesIO()
    with wave.open(memory, "wb") as wav:
        wav.setparams((channels, 2, rate, 0, "NONE", "not compressed"))
        wav.writeframes(samples)
    return memory.getvalue()


def decode_bink(path, dll, target, *, full=False):
    """Decode Bink v2 to mono or stereo for the preview device."""
    data, declared, rate, _ = bink_info(path, for_preview=True)
    channels = data[5]
    preview_channels = min(channels, 2)
    if full and declared * preview_channels * 2 > BANK_PREVIEW_CACHE_BYTES:
        raise ValueError("This sound is larger than the bank preview cache.")
    table, abi = bink_decoder(dll)
    codec = c.WinDLL(str(dll.resolve()), winmode=0x900)
    if abi == "streamed_float":
        from reaudition_tf2_decode import decode as decode_streamed

        frame_limit = declared if full else min(declared, rate * PREVIEW_SECONDS)
        decode_streamed(codec, table, data, target, declared, rate, channels, frame_limit=frame_limit)
        if frame_limit < declared:
            print("limited")
        return
    ptr, u32, u16 = c.c_void_p, c.c_uint32, c.c_uint16
    pu32 = c.POINTER(u32)
    read_callback = c.WINFUNCTYPE(c.c_int32, ptr, u32, ptr)
    if abi != "block_pcm16":
        raise ValueError(
            f"Bink Audio decoder ABI {abi} from formats/profiles/formats/bink-audio.json has no decoder in ReAudition."
        )
    descriptor = codec._handle + table

    def fn(slot, result, *args):
        return c.WINFUNCTYPE(result, *args)(ptr.from_address(descriptor + slot).value)

    metadata = fn(8, c.c_int32, ptr, u32, c.POINTER(u16), pu32, pu32, pu32, pu32)
    open_stream = fn(0x10, c.c_uint8, ptr, ptr, read_callback, ptr)
    decode = fn(0x30, None, ptr, ptr, u32, ptr, u32, pu32, pu32)
    channel_count, rate_hz, frames, unused = u16(), u32(), u32(), u32()
    sizes = (u32 * 4)()
    if metadata(
        c.create_string_buffer(data[:24]),
        24,
        c.byref(channel_count),
        c.byref(rate_hz),
        c.byref(frames),
        sizes,
        c.byref(unused),
    ) != 1 or (channels, rate, declared) != (channel_count.value, rate_hz.value, frames.value):
        raise ValueError("The Bink decoder rejected the source header.")
    state_bytes, packet_bytes, block_frames, format_id = sizes
    if not (
        0 < state_bytes <= BANK_PREVIEW_CACHE_BYTES
        and 0 < packet_bytes <= 1024 * 1024
        and 0 < block_frames <= 65536
        and format_id == 0
    ):
        raise ValueError("The Bink decoder reported an unsupported buffer format.")
    state = c.create_string_buffer(state_bytes + 63)
    state_ptr = (c.addressof(state) + 63) & ~63
    output = c.create_string_buffer(block_frames * channels * 2 + 127)
    output_ptr = (c.addressof(output) + 63) & ~63
    cursor = 0

    @read_callback
    def read(destination, size, _):
        nonlocal cursor
        part = data[cursor : cursor + size]
        c.memmove(destination, part, len(part))
        cursor += len(part)
        return len(part)

    seek_count = struct.unpack_from("<H" if data[4] == 2 else "<I", data, 20)[0]
    if open_stream(state_ptr, None, read, None) not in (1, 2) or cursor != 24 + 2 * seek_count:
        raise ValueError("The Bink decoder could not open the source.")
    frame_limit = declared if full else min(declared, rate * PREVIEW_SECONDS)
    remaining = frame_limit
    with wave.open(str(target), "wb") as wav:
        wav.setparams((preview_channels, 2, rate, frame_limit, "NONE", "not compressed"))
        while remaining:
            if cursor + 4 > len(data):
                raise ValueError("The Bink source ended before the preview was decoded.")
            (size,) = struct.unpack_from("<H", data, cursor + 2)
            size = 8 + struct.unpack_from("<H", data, cursor + 4)[0] if size == 0xFFFF else 4 + size
            if size > packet_bytes + 8 or cursor + size > len(data):
                raise ValueError("The Bink packet is larger than the decoder buffer.")
            packet = c.create_string_buffer(data[cursor : cursor + size], size + 64)
            consumed, produced = u32(), u32()
            decode(
                state_ptr, packet, size, output_ptr, block_frames * channels * 2, c.byref(consumed), c.byref(produced)
            )
            if consumed.value != size or not 0 < produced.value <= block_frames:
                raise ValueError("The Bink decoder returned an incomplete packet.")
            cursor += size
            take = min(remaining, produced.value)
            pcm = memoryview(c.string_at(output_ptr, produced.value * channels * 2)).cast("h")
            planes = [pcm[start : start + take] for start in range(0, len(pcm), produced.value)]
            wav.writeframesraw(mix_planes(planes, take))
            remaining -= take
    if frame_limit < declared:
        print("limited")


if __name__ == "__main__":
    c.WinDLL("kernel32", winmode=0x800).SetErrorMode(0x8003)
    try:
        args = sys.argv[1:]
        if len(args) != 3 and not (len(args) == 4 and args[3] == "--full"):
            raise ValueError("Provide the source, codec DLL, and target WAV, with optional --full.")
        decode_bink(*map(Path, args[:3]), full=len(args) == 4)
    except (OSError, ValueError, wave.Error) as error:
        sys.exit(str(error))


class WaveformRangeOutput(PreviewOutput):
    """Device-looped complete PCM ranges; no UI-timed buffer resubmission."""

    waveform_range = True

    def play_range(self, pcm, bounds, *, reverse=False, loop=False, position=None):
        self.original_pcm, self.bounds, self.reverse, self.loop = pcm, bounds, reverse, loop
        channels, rate, raw, _ = pcm
        total = len(raw) // (channels * 2)
        self.low = max(0, min(total - 1, round(bounds[0] * rate)))
        self.high = max(self.low + 1, min(total, round(bounds[1] * rate)))
        values = array('h')
        values.frombytes(raw[self.low * channels * 2 : self.high * channels * 2])
        if reverse:
            flipped = array('h', [0]) * len(values)
            for channel in range(channels):
                flipped[channel::channels] = values[channel::channels][::-1]
            values = flipped
        length = self.high - self.low
        phase = (
            0
            if position is None
            else round((self.high / rate - position if reverse else position - self.low / rate) * rate)
        )
        self.phase = max(0, min(length - 1, phase))
        if loop:
            values = values[self.phase * channels :] + values[: self.phase * channels]
        else:
            values = values[self.phase * channels :]
        self.stop()
        self.open(channels, rate)
        self.buffer = self.quiet_buffer(values.tobytes())
        self.header = WaveHeader(c.addressof(self.buffer), len(self.buffer) * 2)
        if loop:
            self.header.flags = 4 | 8
            self.header.loops = 0xFFFFFFFF
        self.call('PrepareHeader', self.device, c.byref(self.header), c.sizeof(self.header))
        self.prepared = True
        self.call('Write', self.device, c.byref(self.header), c.sizeof(self.header))

    def timing(self):
        frames = self.phase + round(self.played_seconds() * self.rate)
        length = self.high - self.low
        frames = frames % length if self.loop else min(frames, length)
        position = (self.high - frames if self.reverse else self.low + frames) / self.rate
        return position, len(self.original_pcm[2]) / (self.original_pcm[0] * 2 * self.rate)

    def seek(self, seconds):
        paused = self.paused
        self.play_range(self.original_pcm, self.bounds, reverse=self.reverse, loop=self.loop, position=seconds)
        if paused:
            self.toggle()
        return self.timing()[0]

    def meter_peaks(self, position):
        return ()  # The buffer is rotated/reversed; generic source offsets do not apply.
