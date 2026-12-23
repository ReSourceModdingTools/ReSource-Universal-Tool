"""Original bounded S3 RLE candidate selection in signed16 sample units.

No source quantization, coordinate change, upstream fitting heuristic or channel
segmentation search is performed here. Every candidate is decoded before use.
"""

import math
import struct
from collections import Counter

MAX_ERROR = 32767


def _f32(value):
    return struct.unpack('<f', struct.pack('<f', value))[0]


def _decode_block(raw, *, float32=False):
    """Read only the four independently authored output forms of this module."""
    kind, count = struct.unpack_from('<BB', raw)
    if not count:
        raise ValueError('RLE block must advance')
    if kind == 0:
        expected = 2 + count * 2
        values = list(struct.unpack_from('<' + 'h' * count, raw, 2))
    elif kind == 1:
        expected = 2 + ((count + 2) & ~1)
        base = struct.unpack_from('<h', raw, 2)[0]
        values = [base] + [base + v for v in struct.unpack_from('<' + 'b' * (count - 1), raw, 4)]
    elif kind in (2, 3):
        expected = 4 if kind == 2 else 6
        base = struct.unpack_from('<h', raw, 2)[0]
        delta = struct.unpack_from('<h', raw, 4)[0] if kind == 3 else 0
        values = []
        for i in range(count):
            t = i / (count - 1) if count > 1 else 0.0
            if float32:
                values.append(_f32(base + _f32(delta * _f32(t))))
            else:
                values.append(base + delta * t)
    else:
        raise ValueError('Unexpected output RLE kind')
    if len(raw) != expected:
        raise ValueError('Output RLE byte count mismatch')
    return values


def _near_integers(value):
    return sorted({math.floor(value), math.ceil(value)})


def _candidates(samples):
    count = len(samples)
    literal = struct.pack('<BB' + 'h' * count, 0, count, *samples)
    yield literal
    base = samples[0]
    deltas = [v - base for v in samples[1:]]
    if all(-128 <= v <= 127 for v in deltas):
        raw = struct.pack('<BBh' + 'b' * len(deltas), 1, count, base, *deltas)
        yield raw + bytes(len(raw) % 2)
    for constant in _near_integers((min(samples) + max(samples)) / 2):
        yield struct.pack('<BBh', 2, count, constant)
    if count < 2:
        return
    # Endpoints provide one geometrically defined candidate. A second bounded
    # family uses ordinary least squares, computed with exact integer sums.
    pairs = {(samples[0], samples[-1] - samples[0])}
    sx = count * (count - 1) // 2
    sxx = count * (count - 1) * (2 * count - 1) // 6
    sy = sum(samples)
    sxy = sum(i * value for i, value in enumerate(samples))
    denominator = count * sxx - sx * sx
    slope_numerator = count * sxy - sx * sy
    intercept = (sy * denominator - slope_numerator * sx) / (count * denominator)
    delta = slope_numerator * (count - 1) / denominator
    for a in _near_integers(intercept):
        for b in _near_integers(delta):
            pairs.add((a, b))
    for a, b in sorted(pairs):
        if -32768 <= a <= 32767 and -32768 <= b <= 32767:
            yield struct.pack('<BBhh', 3, count, a, b)


def compress_rle_values(samples, *, max_error=0):
    """Return (encoded bytes, report), bounding added quantized-sample error.

    max_error is finite in [0,32767] and has no physical unit until multiplied
    by the caller's existing channel scale. Input is a bounded sized sequence
    of signed16 integers. Zero permits only candidates that decode exactly.
    """
    if (
        isinstance(max_error, bool)
        or not isinstance(max_error, (int, float))
        or not 0 <= max_error <= MAX_ERROR
        or not math.isfinite(max_error)
    ):
        raise ValueError('RLE max_error must be finite and between0 and32767 quantized samples')
    try:
        count = len(samples)
    except TypeError as exc:
        raise ValueError('RLE samples must be a bounded sized integer sequence') from exc
    values = tuple(samples)
    if len(values) != count:
        raise ValueError('RLE sample count changed while reading')
    if any(isinstance(v, bool) or not isinstance(v, int) or not -32768 <= v <= 32767 for v in values):
        raise ValueError('RLE samples must be signed16 integers')
    output = bytearray()
    kinds = Counter()
    maximum = 0.0
    float_maximum = 0.0
    literal_bytes = 0
    candidates_checked = 0
    for start in range(0, count, 255):
        block = values[start : start + 255]
        selected = None
        selected_key = None
        selected_errors = None
        literal_size = 2 + 2 * len(block)
        literal_bytes += literal_size
        for candidate in _candidates(block):
            candidates_checked += 1
            # A non-literal form no smaller than the literal is never selected.
            if candidate[0] != 0 and len(candidate) >= literal_size:
                continue
            decoded = _decode_block(candidate)
            error = max(abs(a - b) for a, b in zip(block, decoded))
            # Guard both the existing decoder's arithmetic and conservative
            # single-precision multiply/add evaluation. No native FMA claim.
            # Integer kinds 0/1 involve no float arithmetic.
            if candidate[0] < 2:
                float_error = error
            else:
                float_error = max(abs(a - b) for a, b in zip(block, _decode_block(candidate, float32=True)))
            if max(error, float_error) > max_error:
                continue
            key = (len(candidate), max(error, float_error), candidate)
            if selected_key is None or key < selected_key:
                selected, selected_key = candidate, key
                selected_errors = error, float_error
        if selected is None:
            raise ValueError('Literal fallback unexpectedly failed validation')
        output.extend(selected)
        kinds[str(selected[0])] += 1
        maximum = max(maximum, selected_errors[0])
        float_maximum = max(float_maximum, selected_errors[1])
    return bytes(output), {
        'profile': 'original-bounded-rle-linear-v1',
        'sample_count': count,
        'max_error': max_error,
        'error_units': 'quantized signed16 channel samples after existing source quantization',
        'added_max_sample_error': max(maximum, float_maximum),
        'decoder_max_sample_error': maximum,
        'float32_model_max_sample_error': float_maximum,
        'output_bytes': len(output),
        'literal_bytes': literal_bytes,
        'block_types': dict(sorted(kinds.items())),
        'blocks': sum(kinds.values()),
        'candidates_checked': candidates_checked,
        'scope': 'Integer frame samples only; no subframe, hierarchy/world-space or runtime error guarantee.',
    }
