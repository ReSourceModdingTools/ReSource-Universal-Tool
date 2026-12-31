"""Decode SpriteCard sheets and copy their original separable DDS mip data."""

import math
import struct
import sys
from fractions import Fraction
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[5] / 'foundation/scripts'))
from vtf_mips import drawn_mips  # noqa: E402


def held_slots(times, duration):
    """How many slots each frame of a sequence takes: a TXAN stores no time per frame, a longer one is repeated."""
    if not all(math.isfinite(time) and time > 0 for time in times):
        raise ValueError("A frame of the VTF sheet has no time.")
    if struct.unpack("<f", struct.pack("<f", sum(times)))[0] != duration:
        raise ValueError("The times of the frames do not add up to the length of their VTF sheet sequence.")
    parts = [Fraction(time) for time in times]
    scale = math.lcm(*(part.denominator for part in parts))
    whole = [int(part * scale) for part in parts]
    unit = math.gcd(*whole)
    return [time // unit for time in whole]


def create_sheet(data, *, formats=(8, 13, 15), allow_loop=False, allow_timing=False):
    # Bytes per block and block width, with original A8 sampled as linear R8.
    formats = {
        key: layout for key, layout in {8: (61, 1, 1), 13: (72, 8, 4), 15: (78, 16, 4)}.items() if key in formats
    }
    if len(data) < 80 or struct.unpack_from("<4sII", data) != (b"VTF\0", 7, 5):
        raise ValueError("Expected a version 7.5 VTF.")
    header, width, height, flags, frames = struct.unpack_from("<IHHIH", data, 12)
    image_format, mip_count = struct.unpack_from("<IB", data, 52)
    (depth,) = struct.unpack_from("<H", data, 63)
    (resources,) = struct.unpack_from("<I", data, 68)
    if (
        not width
        or not height
        or flags & 0x4000
        or frames != 1
        or depth != 1
        or image_format not in formats
        or not 0 < mip_count <= max(width, height).bit_length()
        or not 80 + 8 * resources <= header <= len(data)
    ):
        raise ValueError("Expected a single-frame, single-face A8, BC1 or BC3 VTF atlas.")
    entries = [struct.unpack_from("<3sBI", data, 80 + 8 * i) for i in range(resources)]
    sheet = [offset for tag, flag, offset in entries if tag == b"\x10\0\0" and not flag]
    image = [offset for tag, flag, offset in entries if tag == b"\x30\0\0" and not flag]
    if len(sheet) != 1 or len(image) != 1 or not header <= sheet[0] <= image[0] - 12 < len(data):
        raise ValueError("Expected one VTF sheet and one following main image.")
    offset = sheet[0]
    size, version, count = struct.unpack_from("<3I", data, offset)
    end = offset + 4 + size
    offset += 12
    if version != 1 or not offset <= end <= image[0] or not count:
        raise ValueError("Expected a version 1 VTF sheet inside its resource.")

    sequences = []
    cells = []
    dimensions = None
    inset = None
    for sequence_id in range(count):
        if offset + 16 > end:
            raise ValueError("Truncated VTF sheet sequence header.")
        observed_id, sequence_flags, frames, duration = struct.unpack_from("<IIIf", data, offset)
        offset += 16
        if (
            observed_id != sequence_id
            or sequence_flags not in ((0, 1) if allow_loop else (1,))
            or not frames
            or (not allow_timing and duration != frames)
            or not math.isfinite(duration)
            or not duration > 0
            or offset + 68 * frames > end
        ):
            raise ValueError("Expected dense VTF sequence IDs, verified flags, and unit-duration frames.")
        sequence = []
        times = []
        for _ in range(frames):
            frame, left, top, right, bottom, *extra = struct.unpack_from("<17f", data, offset)
            offset += 68
            coords = (left * width, top * height, right * width, bottom * height)
            if (
                (not allow_timing and frame != 1)
                or not math.isfinite(frame)
                or any(extra)
                or not all(math.isfinite(item) for item in coords)
            ):
                raise ValueError("Expected one finite rectangle per VTF sheet frame.")
            times.append(frame)
            x, y, x2, y2 = (math.floor(coords[0]), math.floor(coords[1]), math.ceil(coords[2]), math.ceil(coords[3]))
            insets = (coords[0] - x, coords[1] - y, x2 - coords[2], y2 - coords[3])
            if inset is None:
                inset = next((known for known in (0.25, 0.5) if abs(known - insets[0]) <= 1e-5), None)
            if (
                inset is None
                or any(abs(edge - inset) > 1e-5 for edge in insets)
                or not (0 <= x < x2 <= width and 0 <= y < y2 <= height)
            ):
                raise ValueError(
                    "Expected pixel-aligned VTF sheet rectangles with a shared quarter- or half-texel inset."
                )
            tile = x2 - x, y2 - y
            if dimensions is None:
                dimensions = tile
            if dimensions != tile or x % tile[0] or y % tile[1] or tile[0] & (tile[0] - 1) or tile[1] & (tile[1] - 1):
                raise ValueError("VTF sheet frames must occupy uniform power-of-two grid cells.")
            if (x, y) not in cells:
                cells.append((x, y))
            sequence.append(cells.index((x, y)))
        sequence = [cell for cell, held in zip(sequence, held_slots(times, duration)) for _ in range(held)]
        sequences.append((sequence_flags, sequence, duration))
    if offset != end or not 0 < len(cells) <= 255:
        raise ValueError("The VTF sheet size or DDS layer count is unsupported.")
    tile_width, tile_height = dimensions

    dxgi, block_bytes, block_width = formats[image_format]
    if min(tile_width, tile_height) < block_width:
        raise ValueError("The sheet cell is smaller than an original texture compression block.")
    mips = [(max(1, width >> level), max(1, height >> level)) for level in range(mip_count)]
    offset = image[0]
    sizes = [
        ((w + block_width - 1) // block_width) * ((h + block_width - 1) // block_width) * block_bytes for w, h in mips
    ]
    if offset + sum(sizes) != len(data):
        raise ValueError("VTF image payload size differs from its dimensions.")
    offsets = []
    for size in reversed(sizes):
        offsets.append(offset)
        offset += size
    offsets.reverse()
    # Stop before a source block would contain multiple cells.
    dds_mips = min(drawn_mips(flags, mip_count), min(tile_width, tile_height).bit_length() - (block_width.bit_length() - 1))
    mip_flags = 0x20000 if dds_mips > 1 else 0
    mip_caps = 0x400008 if dds_mips > 1 else 0
    image_flags = 0x81007 if block_width == 4 else 0x100F
    pitch = tile_width * tile_height // 16 * block_bytes if block_width == 4 else tile_width
    dds = bytearray(
        b"DDS " + struct.pack("<7I", 124, image_flags | mip_flags, tile_height, tile_width, pitch, 0, dds_mips)
    )
    dds += bytes(44) + struct.pack("<II4s5I", 32, 4, b"DX10", 0, 0, 0, 0, 0)
    dds += struct.pack("<5I", 0x1000 | mip_caps, 0, 0, 0, 0)
    dds += struct.pack("<5I", dxgi, 3, 0, len(cells), 0)
    for x, y in cells:
        for level in range(dds_mips):
            atlas_width, _ = mips[level]
            atlas_columns = (atlas_width + block_width - 1) // block_width
            stride = atlas_columns * block_bytes
            w, h = (tile_width >> level) // block_width, (tile_height >> level) // block_width
            col, row = (x >> level) // block_width, (y >> level) // block_width
            start = offsets[level] + row * stride + col * block_bytes
            for row in range(h):
                row_start = start + row * stride
                dds += data[row_start : row_start + w * block_bytes]

    slots = bytearray()
    layers = bytearray()
    for source_flags, sequence, duration in sequences:
        # TXAN stores slot start and length as 16-bit fields.
        if len(slots) + len(sequence) > 0xFFFF:
            raise ValueError("The VTF sheet frame count exceeds the TXAN 16-bit slot range.")
        # The matching native energy and fire tables encode a looping source row as 3.
        layer_flags = 2 if source_flags == 1 else 3
        layers += struct.pack("<HHfHH", len(slots), len(sequence), duration, layer_flags, 0)
        slots += bytes(sequence)
    txan = struct.pack("<4sHHII", b"TXAN", 1, 1, len(sequences), len(slots)) + layers + slots
    return bytes(dds), txan
