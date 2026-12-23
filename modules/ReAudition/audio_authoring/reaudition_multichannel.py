"""Channel-aware PCM audition and seekable multichannel RIFF/WAVE decoding."""

from array import array
from functools import lru_cache
from io import BytesIO
import math
from pathlib import Path
import struct

# WAVEFORMATEXTENSIBLE speaker bits, in their required interleaved order.
SPEAKER_GAINS = {
    0x1: (1, 0),
    0x2: (0, 1),
    0x4: (2**-0.5, 2**-0.5),
    0x8: (0.5, 0.5),
    0x10: (2**-0.5, 0),
    0x20: (0, 2**-0.5),
    0x40: (1, 0),
    0x80: (0, 1),
    0x100: (0.5, 0.5),
    0x200: (2**-0.5, 0),
    0x400: (0, 2**-0.5),
    0x800: (0.5, 0.5),
    0x1000: (2**-0.5, 0),
    0x2000: (0.5, 0.5),
    0x4000: (0, 2**-0.5),
    0x8000: (2**-0.5, 0),
    0x10000: (0.5, 0.5),
    0x20000: (0, 2**-0.5),
}


def audition_matrix(channels, speaker_mask=0):
    if channels < 1:
        raise ValueError("An audio source has no channels.")
    if channels == 1:
        return ((1.0,),)
    if speaker_mask:
        bits = [1 << i for i in range(32) if speaker_mask & (1 << i)]
        if len(bits) != channels:
            raise ValueError("WAVE speaker mask does not match the channel count.")
        assignments = [SPEAKER_GAINS.get(bit, (0.5, 0.5)) for bit in bits]
    else:
        # Bink and ordinary PCM carry no speaker mask. Keep discrete stereo
        # pairs and include a final unpaired channel equally in both outputs.
        assignments = [(1.0, 0.0) if i % 2 == 0 else (0.0, 1.0) for i in range(channels)]
        if channels % 2:
            assignments[-1] = (0.5, 0.5)
    left, right = zip(*assignments)
    headroom = max(1.0, sum(abs(v) for v in left), sum(abs(v) for v in right))
    return tuple(tuple(value / headroom for value in row) for row in (left, right))


@lru_cache(maxsize=8)
def uniform_mix_table(channels, weight):
    # Signed sums index the positive/negative halves directly. Each lookup
    # performs the same rounding/clipping as the generic weighted dot product.
    extent = channels * 32768
    return array(
        "h",
        (
            max(-32768, min(32767, round((value if value < extent else value - 2 * extent) * weight)))
            for value in range(2 * extent)
        ),
    )


def mix_planes(planes, frames, matrix=None):
    channels = len(planes)
    matrix = matrix or audition_matrix(channels)
    output = array("h", [0]) * (frames * len(matrix))
    for channel, weights in enumerate(matrix):
        active = [(planes[i], weight) for i, weight in enumerate(weights) if weight]
        if len(active) == 1 and active[0][1] == 1:
            samples = array("h")
            samples.frombytes(memoryview(active[0][0])[:frames].tobytes())
        elif active and len(active) <= 8 and all(weight == active[0][1] for _, weight in active):
            weight = active[0][1]
            # Power-of-two weights are exactly representable. Integer summing
            # before applying that weight preserves the original arithmetic.
            numerator, denominator = weight.as_integer_ratio() if isinstance(weight, float) else (int(weight), 1)
            if numerator == 1 and denominator & (denominator - 1) == 0:
                table = uniform_mix_table(len(active), weight)
                sums = map(sum, zip(*(plane[:frames] for plane, _ in active)))
                samples = array("h", map(table.__getitem__, sums))
            else:
                samples = array(
                    "h",
                    (
                        max(-32768, min(32767, round(sum(value * w for value, (_, w) in zip(frame, active)))))
                        for frame in zip(*(plane[:frames] for plane, _ in active))
                    ),
                )
        else:
            samples = array(
                "h",
                (
                    max(-32768, min(32767, round(sum(value * weight for value, (_, weight) in zip(frame, active)))))
                    for frame in zip(*(plane[:frames] for plane, _ in active))
                ),
            )
        output[channel :: len(matrix)] = samples
    return output.tobytes()


IMA_STEPS = (
    7,
    8,
    9,
    10,
    11,
    12,
    13,
    14,
    16,
    17,
    19,
    21,
    23,
    25,
    28,
    31,
    34,
    37,
    41,
    45,
    50,
    55,
    60,
    66,
    73,
    80,
    88,
    97,
    107,
    118,
    130,
    143,
    157,
    173,
    190,
    209,
    230,
    253,
    279,
    307,
    337,
    371,
    408,
    449,
    494,
    544,
    598,
    658,
    724,
    796,
    876,
    963,
    1060,
    1166,
    1282,
    1411,
    1552,
    1707,
    1878,
    2066,
    2272,
    2499,
    2749,
    3024,
    3327,
    3660,
    4026,
    4428,
    4871,
    5358,
    5894,
    6484,
    7132,
    7845,
    8630,
    9493,
    10442,
    11487,
    12635,
    13899,
    15289,
    16818,
    18500,
    20350,
    22385,
    24623,
    27086,
    29794,
    32767,
)
IMA_INDEX = (-1, -1, -1, -1, 2, 4, 6, 8)


def ima_planes(block, channels):
    if len(block) < 4 * channels:
        raise ValueError("Incomplete IMA ADPCM channel headers.")
    planes = []
    predictors = []
    indices = []
    for channel in range(channels):
        predictor, index, reserved = struct.unpack_from("<hBB", block, channel * 4)
        if index > 88:
            raise ValueError("Invalid IMA ADPCM step index.")
        predictors.append(predictor)
        indices.append(index)
        planes.append(array("h", [predictor]))
    cursor = channels * 4
    while cursor < len(block):
        for channel in range(channels):
            part = block[cursor : cursor + 4]
            cursor += len(part)
            if not part:
                continue
            predictor, index = predictors[channel], indices[channel]
            for byte in part:
                for nibble in (byte & 15, byte >> 4):
                    step = IMA_STEPS[index]
                    difference = (
                        (step >> 3)
                        + ((step >> 2) if nibble & 1 else 0)
                        + ((step >> 1) if nibble & 2 else 0)
                        + (step if nibble & 4 else 0)
                    )
                    predictor = max(-32768, min(32767, predictor + (-difference if nibble & 8 else difference)))
                    index = max(0, min(88, index + IMA_INDEX[nibble & 7]))
                    planes[channel].append(predictor)
            predictors[channel], indices[channel] = predictor, index
    frames = min(map(len, planes))
    if any(len(plane) != frames for plane in planes):
        raise ValueError("IMA ADPCM channels have inconsistent lengths.")
    return planes


class PreviewWave:
    """Normalize PCM, float and IMA WAVE to seekable mono/stereo signed-16 PCM.

    Multichannel source layout remains intact in source_channels/channel_mask;
    output getters describe the audition stream. Large inputs are read in blocks.
    """

    def __init__(self, path):
        self.file = path if hasattr(path, "read") else Path(path).open("rb")
        self.position = 0
        try:
            self.parse()
        except Exception:
            self.file.close()
            raise

    def parse(self):
        f = self.file
        f.seek(0, 2)
        size = f.tell()
        f.seek(0)
        header = f.read(12)
        if len(header) != 12 or header[:4] != b"RIFF" or header[8:] != b"WAVE":
            raise ValueError("Expected a RIFF/WAVE audio source.")
        end = struct.unpack_from("<I", header, 4)[0] + 8
        if end > size:
            raise ValueError("WAVE container extends outside its file.")
        fmt = None
        fact = None
        self.spans = []
        cursor = 12
        while cursor + 8 <= end:
            f.seek(cursor)
            tag, length = struct.unpack("<4sI", f.read(8))
            start = cursor + 8
            if start + length > end:
                raise ValueError("WAVE chunk extends outside its container.")
            if tag == b"fmt ":
                if length > 65536:
                    raise ValueError("Invalid WAVE format chunk size.")
                fmt = f.read(length)
            elif tag == b"fact" and length >= 4:
                fact = struct.unpack("<I", f.read(4))[0]
            elif tag == b"data":
                self.spans.append((start, length))
            cursor = start + length + (length & 1)
        if fmt is None or len(fmt) < 16 or not self.spans:
            raise ValueError("WAVE format or sample data is missing.")
        code, channels, rate, average, align, bits = struct.unpack_from("<HHIIHH", fmt)
        self.channel_mask = 0
        self.valid_bits = bits
        if code == 0xFFFE:
            if len(fmt) < 40 or struct.unpack_from("<H", fmt, 16)[0] < 22:
                raise ValueError("Incomplete extensible WAVE format.")
            self.valid_bits, self.channel_mask = struct.unpack_from("<HI", fmt, 18)
            if fmt[28:40] != bytes.fromhex("00001000800000aa00389b71"):
                raise ValueError("Unknown extensible WAVE subformat GUID.")
            code = struct.unpack_from("<I", fmt, 24)[0]
        if not channels or not rate or not align:
            raise ValueError("Invalid WAVE channel/rate/block metadata.")
        if code not in (1, 3, 17):
            raise ValueError(f"WAVE encoding {code:#x} is not PCM, IEEE float or IMA ADPCM.")
        self.code, self.source_channels, self.rate, self.align, self.bits = code, channels, rate, align, bits
        self.data_bytes = sum(length for _, length in self.spans)
        if code == 17:
            if bits != 4 or len(fmt) < 20 or align < 4 * channels:
                raise ValueError("Invalid IMA ADPCM format.")
            self.block_frames = struct.unpack_from("<H", fmt, 18)[0]
            expected = 1 + (align - 4 * channels) * 2 // channels
            if self.block_frames != expected:
                raise ValueError("IMA ADPCM samples-per-block disagrees with block alignment.")
            blocks, tail = divmod(self.data_bytes, align)
            maximum = blocks * self.block_frames + (
                1 + max(0, tail - 4 * channels) * 2 // channels if tail >= 4 * channels else 0
            )
            self.frames = min(fact, maximum) if fact is not None else maximum
        else:
            if (code == 1 and bits not in (8, 16, 24, 32)) or (code == 3 and bits not in (32, 64)):
                raise ValueError(f"Unsupported {bits}-bit WAVE sample representation.")
            if align != channels * (bits // 8):
                raise ValueError("PCM block alignment disagrees with channels/sample width.")
            if self.data_bytes % align:
                raise ValueError("WAVE contains an incomplete audio frame.")
            self.frames = self.data_bytes // align
        self.matrix = audition_matrix(channels, self.channel_mask)
        self.output_channels = len(self.matrix)

    def close(self):
        self.file.close()

    def __enter__(self):
        return self

    def __exit__(self, *args):
        self.close()

    def getnchannels(self):
        return self.output_channels

    def getframerate(self):
        return self.rate

    def getsampwidth(self):
        return 2

    def getnframes(self):
        return self.frames

    def setpos(self, position):
        if not 0 <= position <= self.frames:
            raise ValueError("WAVE seek exceeds its audio frames.")
        self.position = position

    def data(self, offset, count):
        output = bytearray()
        for start, length in self.spans:
            if offset >= length:
                offset -= length
                continue
            take = min(count, length - offset)
            self.file.seek(start + offset)
            part = self.file.read(take)
            if len(part) != take:
                raise ValueError("Incomplete WAVE source data.")
            output.extend(part)
            count -= take
            offset = 0
            if not count:
                break
        if count:
            raise ValueError("WAVE read exceeds its source data.")
        return output

    def pcm_planes(self, data):
        channels = self.source_channels
        if self.code == 1 and self.bits == 16:
            pcm = memoryview(data).cast("h")
        elif self.code == 1 and self.bits == 8:
            pcm = array("h", ((value - 128) << 8 for value in data))
        elif self.code == 1 and self.bits == 24:
            pcm = array(
                "h", (int.from_bytes(data[i : i + 3], "little", signed=True) >> 8 for i in range(0, len(data), 3))
            )
        elif self.code == 1 and self.bits == 32:
            pcm = array("h", (value[0] >> 16 for value in struct.iter_unpack("<i", data)))
        else:
            fmt = "<f" if self.bits == 32 else "<d"
            pcm = array(
                "h",
                (
                    max(-32768, min(32767, round(value * 32767))) if math.isfinite(value) else 0
                    for (value,) in struct.iter_unpack(fmt, data)
                ),
            )
        return [pcm[i::channels] for i in range(channels)]

    def readframes(self, count):
        remaining = min(max(0, count), self.frames - self.position)
        output = bytearray()
        while remaining:
            if self.code == 17:
                block, within = divmod(self.position, self.block_frames)
                at = block * self.align
                encoded = self.data(at, min(self.align, self.data_bytes - at))
                planes = ima_planes(encoded, self.source_channels)
                take = min(remaining, len(planes[0]) - within)
                if take <= 0:
                    raise ValueError("IMA block contains no requested frames.")
                planes = [plane[within : within + take] for plane in planes]
            else:
                take = min(remaining, max(1, 65536 // self.align))
                planes = self.pcm_planes(self.data(self.position * self.align, take * self.align))
            output.extend(mix_planes(planes, take, self.matrix))
            self.position += take
            remaining -= take
        return bytes(output)
