"""The one DDS header reader: DX10 and legacy headers become the same description.

A legacy FourCC or channel mask names a DXGI format just as a DX10 header does,
so callers compare formats and never how the exporter spelled the container.
Tables follow the public DDS and DXGI_FORMAT definitions.
"""

from pathlib import Path
from typing import NamedTuple
import struct

DX10 = b'DX10'
TEXTURE2D = 3
CUBE = 4  # D3D11_RESOURCE_MISC_TEXTURECUBE
PREMULTIPLIED = 2  # DDS_ALPHA_MODE_PREMULTIPLIED

# FourCC -> (DXGI format, alpha mode)
_FOURCC = {
    b'DXT1': (71, 0),
    b'DXT2': (74, PREMULTIPLIED),
    b'DXT3': (74, 0),
    b'DXT4': (77, PREMULTIPLIED),
    b'DXT5': (77, 0),
    b'ATI1': (80, 0),
    b'BC4U': (80, 0),
    b'BC4S': (81, 0),
    b'ATI2': (83, 0),
    b'BC5U': (83, 0),
    b'BC5S': (84, 0),
    # D3DFORMAT numbers stored in the FourCC field
    struct.pack('<I', 36): (11, 0),
    struct.pack('<I', 110): (13, 0),
    struct.pack('<I', 111): (54, 0),
    struct.pack('<I', 112): (34, 0),
    struct.pack('<I', 113): (10, 0),
    struct.pack('<I', 114): (41, 0),
    struct.pack('<I', 115): (16, 0),
    struct.pack('<I', 116): (2, 0),
}
# (bits, red, green, blue, alpha masks) -> DXGI format
_MASKS = {
    (32, 0xFF, 0xFF00, 0xFF0000, 0xFF000000): 28,
    (32, 0xFF0000, 0xFF00, 0xFF, 0xFF000000): 87,
    (32, 0xFF0000, 0xFF00, 0xFF, 0): 88,
    (32, 0x3FF, 0xFFC00, 0x3FF00000, 0xC0000000): 24,
    (32, 0xFFFF, 0xFFFF0000, 0, 0): 35,
    (16, 0xF800, 0x7E0, 0x1F, 0): 85,
    (16, 0x7C00, 0x3E0, 0x1F, 0x8000): 86,
    (16, 0xF00, 0xF0, 0xF, 0xF000): 115,
    (16, 0xFF, 0, 0, 0xFF00): 49,
    (16, 0xFFFF, 0, 0, 0): 56,
    (8, 0xFF, 0, 0, 0): 61,
    (8, 0, 0, 0, 0xFF): 65,
}


def _table(*rows):
    return {fmt: size for size, formats in rows for fmt in formats}


# Typed DXGI formats only; a typeless format does not say how to read the data.
BLOCK_BYTES = _table((8, (71, 72, 80, 81)), (16, (74, 75, 77, 78, 83, 84, 95, 96, 98, 99)))
PIXEL_BYTES = _table(
    (16, (2, 3, 4)),
    (12, (6, 7, 8)),
    (8, (10, 11, 12, 13, 14, 16, 17, 18)),
    (4, (24, 25, 26, 28, 29, 30, 31, 32, 34, 35, 36, 37, 38, 40, 41, 42, 43, 67, 87, 88, 89, 91, 93)),
    (2, (49, 50, 51, 52, 54, 55, 56, 57, 58, 59, 85, 86, 115)),
    (1, (61, 62, 63, 64, 65)),
)


class Dds(NamedTuple):
    width: int
    height: int
    depth: int
    mips: int
    format: int | None  # DXGI format; None when DXGI has no equivalent
    dimension: int  # D3D10_RESOURCE_DIMENSION
    misc: int
    array: int
    alpha_mode: int
    offset: int  # first payload byte
    marker: bytes  # stored FourCC, for reports only
    pixel_bits: int  # legacy uncompressed bit count, else 0
    pitch: int

    @property
    def single_2d(self):
        return (self.dimension, self.misc & CUBE, self.array) == (TEXTURE2D, 0, 1)

    @property
    def images(self):
        return self.array * (6 if self.misc & CUBE else 1)

    def mip_bytes(self, level):
        width, height, depth = (max(1, size >> level) for size in (self.width, self.height, self.depth))
        if self.format in BLOCK_BYTES:
            return (width + 3) // 4 * ((height + 3) // 4) * BLOCK_BYTES[self.format] * depth
        pixel = PIXEL_BYTES.get(self.format) or self.pixel_bits // 8
        if not pixel:
            raise ValueError('DDS storage format is outside the validated conversion profile.')
        return width * height * pixel * depth

    @property
    def payload_bytes(self):
        return sum(map(self.mip_bytes, range(self.mips))) * self.images


def parse(data):
    """Describe a DDS from its first 148 bytes (128 for a legacy header)."""
    if len(data) < 128 or data[:4] != b'DDS ' or struct.unpack_from('<I', data, 4)[0] != 124:
        raise ValueError('Invalid DDS header.')
    height, width, pitch, depth, mips = struct.unpack_from('<5I', data, 12)
    mips, depth = max(1, mips), max(1, depth)
    if not width or not height or mips > max(width, height, depth).bit_length():
        raise ValueError('Invalid DDS dimensions or mip count.')
    flags, marker, bits, *masks = struct.unpack_from('<I4s5I', data, 80)
    if marker == DX10:
        if len(data) < 148:
            raise ValueError('Truncated DDS DX10 header.')
        fmt, dimension, misc, array, misc2 = struct.unpack_from('<5I', data, 128)
        if not array or dimension not in (2, 3, 4) or (dimension == 4 and array != 1):
            raise ValueError('Invalid DDS dimension or array size.')
        if dimension != 4:
            depth = 1
        return Dds(width, height, depth, mips, fmt, dimension, misc, array, misc2 & 7, 148, marker, 0, pitch)
    (caps,) = struct.unpack_from('<I', data, 112)
    cube, volume = bool(caps & 0x200), bool(caps & 0x200000)
    if cube and (caps & 0xFC00).bit_count() != 6:
        raise ValueError('Incomplete DDS cubemap face set.')
    if marker in _FOURCC:
        (fmt, alpha), bits = _FOURCC[marker], 0
    else:
        fmt, alpha = (None if flags & 4 else _MASKS.get((bits, *masks))), 0
        if flags & 4 or bits not in (8, 16, 24, 32):
            bits = 0
    return Dds(
        width,
        height,
        depth if volume else 1,
        mips,
        fmt,
        4 if volume else TEXTURE2D,
        CUBE if cube else 0,
        1,
        alpha,
        128,
        marker,
        bits,
        pitch,
    )


def read(path):
    with Path(path).open('rb', buffering=0) as stream:  # the header only, not what fills a buffer
        return parse(stream.read(148))


def validate(path):
    """Also require every stored mip, face and slice to be present."""
    info = read(path)
    if info.offset + info.payload_bytes > Path(path).stat().st_size:
        raise ValueError('DDS mip/face/slice data is truncated.')
    return info


def dx10_header(data, *, array=None):
    """The same image description as a DX10 header, optionally as an array."""
    info = parse(data)
    if info.format is None:
        raise ValueError('DDS storage format has no DXGI equivalent.')
    header = bytearray(data[:128])
    struct.pack_into('<II4s5I', header, 76, 32, 4, DX10, 0, 0, 0, 0, 0)
    return bytes(header) + struct.pack(
        '<5I', info.format, info.dimension, info.misc, array or info.array, info.alpha_mode
    )
