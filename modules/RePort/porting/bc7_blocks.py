"""BC7 blocks: decode every mode, encode in mode 6 (1 gradient of RGBA with 16 steps)."""

import struct

# mode: subsets, partition bits, rotation bits, index selection bit, color bits, alpha bits, p-bits per endpoint,
# p-bits per subset, index bits, second index bits
MODES = (
    (3, 4, 0, 0, 4, 0, 1, 0, 3, 0),
    (2, 6, 0, 0, 6, 0, 0, 1, 3, 0),
    (3, 6, 0, 0, 5, 0, 0, 0, 2, 0),
    (2, 6, 0, 0, 7, 0, 1, 0, 2, 0),
    (1, 0, 2, 1, 5, 6, 0, 0, 2, 3),
    (1, 0, 2, 0, 7, 8, 0, 0, 2, 2),
    (1, 0, 0, 0, 7, 7, 1, 0, 4, 0),
    (2, 6, 0, 0, 5, 5, 1, 0, 2, 0),
)
WEIGHTS = {
    2: (0, 21, 43, 64),
    3: (0, 9, 18, 27, 37, 46, 55, 64),
    4: (0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64),
}
# 1 bit (2 subsets) or 2 bits (3 subsets) per texel, texel 0 in the lowest
_TWO = (
    0xCCCC, 0x8888, 0xEEEE, 0xECC8, 0xC880, 0xFEEC, 0xFEC8, 0xEC80, 0xC800, 0xFFEC, 0xFE80, 0xE800, 0xFFE8, 0xFF00, 0xFFF0, 0xF000,
    0xF710, 0x008E, 0x7100, 0x08CE, 0x008C, 0x7310, 0x3100, 0x8CCE, 0x088C, 0x3110, 0x6666, 0x366C, 0x17E8, 0x0FF0, 0x718E, 0x399C,
    0xAAAA, 0xF0F0, 0x5A5A, 0x33CC, 0x3C3C, 0x55AA, 0x9696, 0xA55A, 0x73CE, 0x13C8, 0x324C, 0x3BDC, 0x6996, 0xC33C, 0x9966, 0x0660,
    0x0272, 0x04E4, 0x4E40, 0x2720, 0xC936, 0x936C, 0x39C6, 0x639C, 0x9336, 0x9CC6, 0x817E, 0xE718, 0xCCF0, 0x0FCC, 0x7744, 0xEE22,
)
_THREE = (
    0xAA685050, 0x6A5A5040, 0x5A5A4200, 0x5450A0A8, 0xA5A50000, 0xA0A05050, 0x5555A0A0, 0x5A5A5050,
    0xAA550000, 0xAA555500, 0xAAAA5500, 0x90909090, 0x94949494, 0xA4A4A4A4, 0xA9A59450, 0x2A0A4250,
    0xA5945040, 0x0A425054, 0xA5A5A500, 0x55A0A0A0, 0xA8A85454, 0x6A6A4040, 0xA4A45000, 0x1A1A0500,
    0x0050A4A4, 0xAAA59090, 0x14696914, 0x69691400, 0xA08585A0, 0xAA821414, 0x50A4A450, 0x6A5A0200,
    0xA9A58000, 0x5090A0A8, 0xA8A09050, 0x24242424, 0x00AA5500, 0x24924924, 0x24499224, 0x50A50A50,
    0x500AA550, 0xAAAA4444, 0x66660000, 0xA5A0A5A0, 0x50A050A0, 0x69286928, 0x44AAAA44, 0x66666600,
    0xAA444444, 0x54A854A8, 0x95809580, 0x96969600, 0xA85454A8, 0x80959580, 0xAA141414, 0x96960000,
    0xAAAA1414, 0xA05050A0, 0xA0A5A5A0, 0x96000000, 0x40804080, 0xA9A8A9A8, 0xAAAAAA44, 0x2A4A5254,
)
# The texel of the second and third subset whose index has 1 bit less
_ANCHOR = (
    15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 2, 8, 2, 2, 8, 8, 15, 2, 8, 2, 2, 8, 8, 2, 2,
    15, 15, 6, 8, 2, 8, 15, 15, 2, 8, 2, 2, 2, 15, 15, 6, 6, 2, 6, 8, 15, 15, 2, 2, 15, 15, 15, 15, 15, 2, 2, 15,
)
_ANCHOR_2 = (
    3, 3, 15, 15, 8, 3, 15, 15, 8, 8, 6, 6, 6, 5, 3, 3, 3, 3, 8, 15, 3, 3, 6, 10, 5, 8, 8, 6, 8, 5, 15, 15,
    8, 15, 3, 5, 6, 10, 8, 15, 15, 3, 15, 5, 15, 15, 15, 15, 3, 15, 5, 5, 5, 8, 5, 10, 5, 10, 8, 13, 15, 12, 3, 3,
)
_ANCHOR_3 = (
    15, 8, 8, 3, 15, 15, 3, 8, 15, 15, 15, 15, 15, 15, 15, 8, 15, 8, 15, 3, 15, 8, 15, 8, 3, 15, 6, 10, 15, 15, 10, 8,
    15, 3, 15, 10, 10, 8, 9, 10, 6, 15, 8, 15, 3, 6, 6, 8, 15, 3, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 3, 15, 15, 8,
)


def _subsets(count, shape):
    if count == 1:
        return bytes(16), (0,)
    if count == 2:
        return bytes(_TWO[shape] >> i & 1 for i in range(16)), (0, _ANCHOR[shape])
    return bytes(_THREE[shape] >> 2 * i & 3 for i in range(16)), (0, _ANCHOR_2[shape], _ANCHOR_3[shape])


_SHAPES = {(n, s): _subsets(n, s) for n in (1, 2, 3) for s in range(64 if n > 1 else 1)}


def _widen(value, bits):
    value <<= 8 - bits
    return value | value >> bits


def decode_block(block):
    """16 texels as packed RGBA (red in the lowest byte)."""
    bits = int.from_bytes(block, 'little')
    if not bits & 255:
        return [0] * 16  # a reserved mode
    mode = (bits & -bits).bit_length() - 1
    subsets, shape_bits, turn_bits, pick_bits, color, alpha, each, shared, first, second = MODES[mode]
    at = mode + 1

    def take(count):
        nonlocal at
        value = bits >> at & (1 << count) - 1
        at += count
        return value

    shape, turn, pick = take(shape_bits), take(turn_bits), take(pick_bits)
    ends = [[take(color) for _ in range(2 * subsets)] for _ in range(3)]
    if alpha:
        ends.append([take(alpha) for _ in range(2 * subsets)])
    extra = each or shared
    if extra:
        last = [take(1) for _ in range(2 * subsets if each else subsets)]
        ends = [[v << 1 | last[i if each else i // 2] for i, v in enumerate(c)] for c in ends]
    ends = [[_widen(v, (alpha if c == 3 else color) + extra) for v in row] for c, row in enumerate(ends)]
    if not alpha:
        ends.append([255] * (2 * subsets))
    subset, anchors = _SHAPES[subsets, shape]
    picks = [take(first - (i == anchors[subset[i]])) for i in range(16)]
    steps = [WEIGHTS[first]] * 4
    rows = [picks] * 4
    if second:
        more = [take(second - (i == 0)) for i in range(16)]
        rows = [more, more, more, picks] if pick else [picks, picks, picks, more]
        steps = [WEIGHTS[second if (c < 3) == bool(pick) else first] for c in range(4)]
    out = []
    for i in range(16):
        low = 2 * subset[i]
        texel = []
        for c in range(4):
            w = steps[c][rows[c][i]]
            texel.append((64 - w) * ends[c][low] + w * ends[c][low + 1] + 32 >> 6)
        if turn:
            texel[3], texel[turn - 1] = texel[turn - 1], texel[3]
        out.append(texel[0] | texel[1] << 8 | texel[2] << 16 | texel[3] << 24)
    return out


def _fit(ends):
    """The nearest endpoints of 7 bits with 1 shared low bit each."""
    out = []
    for end in ends:
        best = None
        for low in (0, 1):
            values = [max(0, min(127, round((v - low) / 2))) for v in end]
            error = sum((2 * q + low - v) ** 2 for q, v in zip(values, end))
            if best is None or error < best[0]:
                best = error, values, low
        out.append(best[1:])
    return out


def encode_block(texels):
    """16 packed RGBA texels -> 16 bytes: principal axis, then least squares."""
    points = [(t & 255, t >> 8 & 255, t >> 16 & 255, t >> 24) for t in texels]
    mean = [sum(p[c] for p in points) / 16 for c in range(4)]
    away = [[p[c] - mean[c] for c in range(4)] for p in points]
    axis = max(away, key=lambda v: sum(x * x for x in v))
    for _ in range(4):
        total = [0.0] * 4
        for v in away:
            dot = v[0] * axis[0] + v[1] * axis[1] + v[2] * axis[2] + v[3] * axis[3]
            for c in range(4):
                total[c] += v[c] * dot
        length = sum(x * x for x in total) ** 0.5
        if length < 1e-9:
            break
        axis = [x / length for x in total]
    size = sum(x * x for x in axis) or 1.0
    along = [sum(v[c] * axis[c] for c in range(4)) / size for v in away]
    ends = [[mean[c] + axis[c] * t for c in range(4)] for t in (min(along), max(along))]
    weights, best = WEIGHTS[4], None
    for _ in range(3):
        low, high = _fit(ends)
        a, b = ([2 * v + end[1] for v in end[0]] for end in (low, high))
        d = [y - x for x, y in zip(a, b)]
        size = sum(x * x for x in d)
        picks, error = [], 0.0
        for p in points:
            t = sum((p[c] - a[c]) * d[c] for c in range(4)) / size if size else 0.0
            near = 0 if t <= 0 else 15 if t >= 1 else round(t * 15)
            low_error = None
            for i in range(max(0, near - 1), min(16, near + 2)):
                w = weights[i]
                e = sum((((64 - w) * a[c] + w * b[c] + 32 >> 6) - p[c]) ** 2 for c in range(4))
                if low_error is None or e < low_error:
                    low_error, pick = e, i
            picks.append(pick)
            error += low_error
        if best is not None and error >= best[0]:
            break
        best = error, low, high, picks
        if not error:
            break
        saa = sab = sbb = 0.0
        ta, tb = [0.0] * 4, [0.0] * 4
        for p, i in zip(points, picks):
            v = weights[i] / 64
            u = 1 - v
            saa, sab, sbb = saa + u * u, sab + u * v, sbb + v * v
            for c in range(4):
                ta[c] += u * p[c]
                tb[c] += v * p[c]
        det = saa * sbb - sab * sab
        if abs(det) < 1e-6:
            break
        ends = [[(ta[c] * sbb - tb[c] * sab) / det for c in range(4)], [(tb[c] * saa - ta[c] * sab) / det for c in range(4)]]
    _, low, high, picks = best
    if picks[0] > 7:  # the first index has no high bit
        low, high, picks = high, low, [15 - i for i in picks]
    bits, at = 1 << 6, 7
    for c in range(4):
        bits |= low[0][c] << at | high[0][c] << at + 7
        at += 14
    bits |= low[1] << at | high[1] << at + 1
    at += 2
    for i, pick in enumerate(picks):
        bits |= pick << at
        at += 3 if i == 0 else 4
    return struct.pack('<QQ', bits & (1 << 64) - 1, bits >> 64)
