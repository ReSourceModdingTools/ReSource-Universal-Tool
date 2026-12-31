"""Lossless full-atlas array fallback for bounded variable-rectangle VTF sheets.

Each distinct rectangle selects a layer containing the unchanged original atlas
and mip chain. A numeric-only shader table maps local frame UVs into that atlas.
This trades bounded array storage for exact texels, filtering and mip footprint;
no decompression, image resampling or source script execution is involved.
"""

import math
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[5] / 'foundation/scripts'))
import rut_job_log  # noqa: E402
from vtf_mips import drawn_mips  # noqa: E402
from particle_sheet import create_sheet, held_slots  # noqa: E402

FORMATS = {8: (61, 1, 1), 13: (72, 8, 4), 15: (78, 16, 4)}
# The largest texture D3D11 may create: D3D11_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_C_TERM.
D3D11_TEXTURE_BYTES = 2048 * 1024 * 1024


def has_sheet(data):
    if len(data) < 80 or data[:12] != struct.pack('<4sII', b'VTF\0', 7, 5):
        return False
    count = struct.unpack_from('<I', data, 68)[0]
    if 80 + 8 * count > len(data):
        raise ValueError('Invalid bounded VTF resource table')
    return any(data[80 + 8 * i : 83 + 8 * i] == b'\x10\0\0' for i in range(count))


def create_atlas_sheet(data):
    """(DDS array with the whole atlas in each layer, TXAN, rectangles)"""
    return _atlas_sheet(data, layered=True)


def sheet_frames(data):
    """(VTF without its sheet, TXAN, rectangles) for a shader that finds a frame in 1 atlas image."""
    _, txan, rects = _atlas_sheet(data, layered=False)
    plain = bytearray(data)
    count = struct.unpack_from('<I', data, 68)[0]
    for i in range(count):
        if data[80 + 8 * i : 84 + 8 * i] == b'\x10\0\0\0':
            plain[80 + 8 * i : 84 + 8 * i] = b'SHT\2'  # an entry without data
    return bytes(plain), txan, rects


def _atlas_sheet(data, *, layered):
    if len(data) < 80 or data[:12] != struct.pack('<4sII', b'VTF\0', 7, 5):
        raise ValueError('Expected a bounded VTF 7.5 atlas')
    header, width, height, flags, frames = struct.unpack_from('<IHHIH', data, 12)
    fmt, mips = struct.unpack_from('<IB', data, 52)
    depth = struct.unpack_from('<H', data, 63)[0]
    count = struct.unpack_from('<I', data, 68)[0]
    if (
        (layered and fmt not in FORMATS)
        or not width
        or not height
        or flags & 0x4000
        or frames != 1
        or depth != 1
        or not 1 <= mips <= max(width, height).bit_length()
        or not count
        or not 80 + 8 * count <= header <= len(data)
    ):
        raise ValueError('Unsupported atlas dimensions, format or resource table')
    entries = [struct.unpack_from('<3sBI', data, 80 + 8 * i) for i in range(count)]
    sheets = [offset for tag, flag, offset in entries if tag == b'\x10\0\0' and not flag]
    images = [offset for tag, flag, offset in entries if tag == b'\x30\0\0' and not flag]
    if len(sheets) != 1 or len(images) != 1 or not header <= sheets[0] <= images[0] - 12 < len(data):
        raise ValueError('Expected one bounded sheet followed by one image')
    at = sheets[0]
    size, version, sequences = struct.unpack_from('<3I', data, at)
    end = at + 4 + size
    at += 12
    if version != 1 or not sequences or not at <= end <= images[0] or 16 * sequences > end - at:
        raise ValueError('Invalid atlas sheet extent')
    rects = {}  # rectangle -> layer index, in first-seen order
    rows = []
    slots = bytearray()
    for sequence in range(sequences):
        if at + 16 > end:
            raise ValueError('Truncated atlas sequence')
        identity, loop, n, duration = struct.unpack_from('<IIIf', data, at)
        at += 16
        if identity != sequence or loop not in (0, 1) or not n or at + 68 * n > end:
            raise ValueError('Atlas sequences require dense IDs, verified loop flags and at least 1 frame')
        start = len(slots)
        layers, times = [], []
        for _ in range(n):
            timing, left, top, right, bottom, *extra = struct.unpack_from('<17f', data, at)
            at += 68
            rect = (left, top, right, bottom)
            if (
                any(extra)
                or not all(math.isfinite(x) for x in rect)
                or not (0 <= left < right <= 1 and 0 <= top < bottom <= 1)
            ):
                raise ValueError('Atlas frame requires one finite UV rectangle')
            if rect not in rects:
                if len(rects) > 0xFF:
                    raise ValueError('Atlas distinct frames exceed the u8 TXAN slot index')
                rects[rect] = len(rects)
            layers.append(rects[rect])
            times.append(timing)
        for layer, held in zip(layers, held_slots(times, duration)):
            slots += bytes([layer]) * held
        n = len(slots) - start
        if n > 0xFFFF:
            raise ValueError('An atlas sequence needs more slots than the u16 TXAN field holds')
        rows.append((start, n, duration, 3 if loop == 0 else 2, 0))
    if at != end or any(start > 0xFFFF for start, *_ in rows):
        raise ValueError('Atlas sheet has trailing data or a sequence start beyond the u16 TXAN field')
    txan = (
        struct.pack('<4sHHII', b'TXAN', 1, 1, len(rows), len(slots))
        + b''.join(struct.pack('<HHfHH', *row) for row in rows)
        + slots
    )
    if not layered:
        return None, txan, tuple(rects)
    dxgi, block_bytes, block_width = FORMATS[fmt]
    sizes = [
        ((max(1, width >> i) + block_width - 1) // block_width)
        * ((max(1, height >> i) + block_width - 1) // block_width)
        * block_bytes
        for i in range(mips)
    ]
    if images[0] + sum(sizes) != len(data):
        raise ValueError('Atlas image bytes differ from mip dimensions')
    if sum(sizes) * len(rects) > D3D11_TEXTURE_BYTES:
        raise ValueError('The atlas needs a texture array over 2048 MB, more than D3D11 can create')
    offset = images[0]
    levels = []
    for size in reversed(sizes):
        levels.append(data[offset : offset + size])
        offset += size
    mips = drawn_mips(flags, mips)
    pixels = b''.join(reversed(levels[-mips:]))
    image_flags = 0x81007 if block_width == 4 else 0x100F
    pitch = sizes[0] if block_width == 4 else width
    mip_flags = 0x20000 if mips > 1 else 0
    mip_caps = 0x400008 if mips > 1 else 0
    dds = bytearray(b'DDS ' + struct.pack('<7I', 124, image_flags | mip_flags, height, width, pitch, 0, mips))
    dds += bytes(44) + struct.pack('<II4s5I', 32, 4, b'DX10', 0, 0, 0, 0, 0)
    dds += struct.pack('<5I', 0x1000 | mip_caps, 0, 0, 0, 0) + struct.pack('<5I', dxgi, 3, 0, len(rects), 0)
    dds += pixels * len(rects)
    return bytes(dds), txan, tuple(rects)


@rut_job_log.tracked('atlas', name=lambda data, name='VTF': name, note=lambda made, *a, **k: f'{len(made[2]) or 1} images, {rut_job_log.dds(made[0])}')
def convert_sheet(data, name='VTF'):
    """Prefer the compact native array layout; retain full atlas for irregular UVs. name: what the job log calls it.

    The TXAN row keeps the authored length of a sequence, and a frame that is
    shown longer than the others is repeated, as in the game's own files. The
    independent S3 explosion sheet has the same 16/4/128 rows.
    """
    try:
        dds, txan = create_sheet(data, allow_loop=True, allow_timing=True)
        return dds, txan, ()
    except ValueError:
        return create_atlas_sheet(data)


def shader_preamble(rects):
    if not isinstance(rects, (tuple, list)) or not 1 <= len(rects) <= 0x100:
        raise ValueError('Invalid atlas shader table length')
    literals = []
    for rect in rects:
        if len(rect) != 4 or any(type(x) not in (float, int) or not math.isfinite(x) for x in rect):
            raise ValueError('Invalid atlas shader rectangle')
        l, t, r, b = rect
        if not (0 <= l < r <= 1 and 0 <= t < b <= 1):
            raise ValueError('Atlas shader rectangle leaves texture')
        literals.append('float4(' + ','.join(format(x, '.17g') for x in rect) + ')')
    text = (
        '#define RESOURCE_PARTICLE_ATLAS_RECTS 1\nstatic const float4 resourceAtlasRects['
        + str(len(rects))
        + ']={'
        + ','.join(literals)
        + '};\n'
    )
    text += (
        'float2 resourceAtlasUV(float2 uv,uint frame){float4 r=resourceAtlasRects[min(frame,'
        + str(len(rects) - 1)
        + 'u)];return lerp(r.xy,r.zw,uv);}\n'
    )
    return text.encode('ascii')
