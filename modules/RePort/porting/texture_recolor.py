"""Recolor the textures of a model per part, with the palette measured on other textures.

Everything specific to a model or a faction is in a rules file (schema texture-recolor-v1):

  models     the models whose UV layout divides the textures into pieces
  swatches   named palettes: places in a reference texture; lightness spread and hue are measured there
  variants   which swatch each kind of part gets, one entry per look; their order is the order of the skins, and
             "skin" and "title" are the names that a script and a person use
  base_skin  the same names for the look the models come with, skin 0
  materials  per source material: "parts" (which pieces and which of their colors are which kind of part),
             "clean" (printed marks covered with fabric from beside them, or with "ink" the color key of a
             mark whose color is taken out where it is), "marks" (marks taken from a reference texture), "base" (another material with the same UV layout to start from) or "use" (a
             finished material to point the skin at)
  kits       named lists of parts that materials share ("kit": a name or a list of names)

A palette entry names a swatch, or gives a plain paint "color". A part may also ask for a range of "gloss": artists
give fabric, paint and bare metal their own gloss, so it tells them apart where the color does not. Bare metal has its
color in the reflection and a dark paint: "shine_key" is a key for the color of the reflection, and "shine" in a palette
entry paints that reflection. An entry with only a "shine" leaves the paint as it is. "size" is the
texture size the coordinates of a material were written for; other mips and sizes are scaled to it.

The source is a folder with materials and textures (VMT and VTF), a folder exported from RPAKs (material and
texture, with the textures as PNG), or the converted assets of a port (the same with DDS); the result has the same form.

The lightness of a part is mapped spread to spread, so folds, wear and dirt stay where the artist put them.
Blocks without a changed texel keep their original bytes; size, format, mips, gloss and normals stay as they are.
"""

from __future__ import annotations

from array import array
from collections import Counter, deque
import contextlib
import hashlib
import io
from itertools import chain
import json
import math
from operator import add, sub
from pathlib import Path
import re
import shutil
import struct
import time
import zipfile
import zlib

import bc7_blocks
import recolor_native as native
from code_version import code_version
import material_identity
import rut_job_log
from port_vtf_atlas import decode_frame
from porting_core import inspect_still_vtf, shader_module
from resource_model.concurrency import worker_pool

SCHEMA = 'texture-recolor-v1'
QUANTILES = (0.02, 0.1, 0.25, 0.5, 0.75, 0.9, 0.98)
COLOR, SPECULAR = '$basetexture', '$reflectiontint'
MAPS = (COLOR, SPECULAR, '$bumpmap')
GLOSS = '$gloss'
# vertex type, tangent encoding, what it is made from, type of the asset
VARIANT = re.compile(rf'(_skn|_fix)?(_frame_float32)?({material_identity.DIGEST})?(_(skn|rgd|wld|ptc)[a-z]?)?')
SLOTS = {COLOR: '0', '$bumpmap': '1', GLOSS: '2', SPECULAR: '3'}  # texture slots of a skinned RPAK material
BC1, BC3, BC4, BC7 = {13, 20}, {15}, {'BC4'}, {'BC7'}
DDS_FORMATS = {  # DXGI format or FourCC
    **dict.fromkeys((70, 71, 72, b'DXT1'), 13),
    **dict.fromkeys((76, 77, 78, b'DXT5'), 15),
    **dict.fromkeys((79, 80, b'BC4U', b'ATI1'), 'BC4'),
    **dict.fromkeys((97, 98, 99), 'BC7'),
}


def _check(ok, message):
    if not ok:
        raise ValueError(message)


# ---------------------------------------------------------------- color space

_LINEAR = [(v / 255 / 12.92 if v <= 10 else ((v / 255 + 0.055) / 1.055) ** 2.4) for v in range(256)]


def to_lab(rgb):
    r, g, b = (_LINEAR[v] for v in rgb)
    f = [
        t ** (1 / 3) if t > 0.008856 else 7.787 * t + 16 / 116
        for t in (
            (0.4124 * r + 0.3576 * g + 0.1805 * b) / 0.9505,
            0.2126 * r + 0.7152 * g + 0.0722 * b,
            (0.0193 * r + 0.1192 * g + 0.9505 * b) / 1.089,
        )
    ]
    return 116 * f[1] - 16, 500 * (f[0] - f[1]), 200 * (f[1] - f[2])


def to_rgb(lab):
    y = (lab[0] + 16) / 116
    x, y, z = (
        t**3 if t > 0.206893 else (t - 16 / 116) / 7.787 for t in (y + lab[1] / 500, y, y - lab[2] / 200)
    )
    x, z = x * 0.9505, z * 1.089
    out = []
    for v in (
        3.2406 * x - 1.5372 * y - 0.4986 * z,
        -0.9689 * x + 1.8758 * y + 0.0415 * z,
        0.0557 * x - 0.2040 * y + 1.0570 * z,
    ):
        v = 0.0 if v < 0 else 1.0 if v > 1 else v
        out.append(round(255 * (12.92 * v if v <= 0.0031308 else 1.055 * v ** (1 / 2.4) - 0.055)))
    return tuple(out)


# ---------------------------------------------------------------- textures


class Texture:
    """One VTF: texels as packed RGBA, original blocks per mip."""

    def __init__(self, path):
        self.path = Path(path)
        self.info = inspect_still_vtf(path)
        self.data = self.path.read_bytes()
        self.width, self.height, self.format = self.info['width'], self.info['height'], self.info['fmt']
        at = self.info['offset']
        self.mips = [None] * self.info['mips']
        for mip in reversed(range(self.info['mips'])):
            self.mips[mip] = (at, self.info['sizes'][mip])
            at += self.info['sizes'][mip]

    def blocks(self, mip=0):
        at, size = self.mips[mip]
        return self.data[at : at + size]

    def pixels(self, mip=0):
        blocks, width, height = self.blocks(mip), max(1, self.width >> mip), max(1, self.height >> mip)
        if self.format in BC7:
            return _bc7_pixels(blocks, width, height)
        if self.format in BC4:  # the same as the alpha half of BC3
            both = b''.join(blocks[at : at + 8] + bytes(8) for at in range(0, len(blocks), 8))
            raw = decode_frame(both, width, height, 15)
            return array('I', (v * 0x10101 | 0xFF000000 for v in bytes(raw)[3::4]))
        done = native.decode_bc(blocks, width, height, 3 if self.format in BC3 else 1) if self.format in BC1 | BC3 else None
        if done is not None:
            return done
        raw = decode_frame(blocks, width, height, self.format)
        packed = array('I')
        packed.frombytes(bytes(raw))
        return packed


class Dds(Texture):
    """One texture of a converted port."""

    def __init__(self, path):
        self.path = Path(path)
        self.data = self.path.read_bytes()
        _check(self.data[:4] == b'DDS ', f'{self.path.name}: not a DDS file.')
        self.height, self.width = struct.unpack_from('<II', self.data, 12)
        kind, at = self.data[84:88], 128
        if kind == b'DX10':
            kind, at = struct.unpack_from('<I', self.data, 128)[0], 148
        _check(kind in DDS_FORMATS, f'{self.path.name}: DDS format {kind} is not supported.')
        self.format, self.mips = DDS_FORMATS[kind], []
        stride = 8 if self.format in BC1 | BC4 else 16
        for mip in range(max(1, struct.unpack_from('<I', self.data, 28)[0])):
            size = (max(1, self.width >> mip) + 3) // 4 * ((max(1, self.height >> mip) + 3) // 4) * stride
            self.mips.append((at, size))
            at += size
        _check(at == len(self.data), f'{self.path.name}: only 1 picture with its mips is supported.')


def _bc7_pixels(blocks, width, height):
    done = native.decode_bc7(blocks, width, height)
    if done is not None:
        return done
    out, across, known = array('I', bytes(4 * width * height)), (width + 3) // 4, {}
    for index in range(len(blocks) // 16):
        if index % across == 0:
            known = {}  # equal blocks are plain areas and lie side by side; most others occur only once
        block = blocks[16 * index : 16 * index + 16]
        texels = known.get(block)
        if texels is None:
            texels = known[block] = array('I', bc7_blocks.decode_block(block))
        x, y = index % across * 4, index // across * 4
        wide = min(4, width - x)
        for row in range(min(4, height - y)):
            at = (y + row) * width + x
            out[at : at + wide] = texels[4 * row : 4 * row + wide]
    return out


class Picture:
    """One texture of an RPAK export as PNG, 8 bits RGBA."""

    def __init__(self, path):
        self.path = Path(path)
        data = self.path.read_bytes()
        _check(data[:8] == b'\x89PNG\r\n\x1a\n', f'{self.path.name}: not a PNG file.')
        at, packed = 8, []
        while at < len(data):
            length, tag = struct.unpack_from('>I4s', data, at)
            if tag == b'IHDR':
                self.width, self.height, *kind = struct.unpack_from('>IIBBBBB', data, at + 8)
                _check(kind == [8, 6, 0, 0, 0], f'{self.path.name}: only 8-bit RGBA without interlacing is supported.')
            elif tag == b'IDAT':
                packed.append(data[at + 8 : at + 8 + length])
            at += 12 + length
        self.packed = b''.join(packed)

    def pixels(self):
        raw, stride = zlib.decompress(self.packed), self.width * 4
        out, above = bytearray(), bytearray(stride)
        for y in range(self.height):
            at = y * (stride + 1)
            kind, row = raw[at], bytearray(raw[at + 1 : at + 1 + stride])
            if kind == 1:
                for i in range(4, stride):
                    row[i] = row[i] + row[i - 4] & 255
            elif kind == 2:
                row = bytearray(a + b & 255 for a, b in zip(row, above))
            elif kind == 3:
                for i in range(stride):
                    row[i] = row[i] + ((row[i - 4] if i > 3 else 0) + above[i] >> 1) & 255
            elif kind == 4:
                for i in range(stride):
                    a, b, c = (row[i - 4], above[i], above[i - 4]) if i > 3 else (0, above[i], 0)
                    p, q, s = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                    row[i] = row[i] + (a if p <= q and p <= s else b if q <= s else c) & 255
            out += row
            above = row
        packed = array('I')
        packed.frombytes(bytes(out))
        return packed


def write_picture(source, before, after, destination):
    stride, data = source.width * 4, after.tobytes()
    raw = b''.join(b'\0' + data[at : at + stride] for at in range(0, len(data), stride))
    destination.parent.mkdir(parents=True, exist_ok=True)
    with destination.open('wb') as out:
        out.write(b'\x89PNG\r\n\x1a\n')
        for tag, body in (
            (b'IHDR', struct.pack('>IIBBBBB', source.width, source.height, 8, 6, 0, 0, 0)),
            (b'IDAT', zlib.compress(raw, 6)),
            (b'IEND', b''),
        ):
            out.write(struct.pack('>I', len(body)) + tag + body + struct.pack('>I', zlib.crc32(tag + body)))
    return sum(a != b for a, b in zip(before, after))


def _split(value):
    return value & 255, value >> 8 & 255, value >> 16 & 255


def _pack(rgb, alpha):
    return rgb[0] | rgb[1] << 8 | rgb[2] << 16 | alpha << 24


def _to565(c):
    return (
        max(0, min(31, round(c[0] * 31 / 255))) << 11
        | max(0, min(63, round(c[1] * 63 / 255))) << 5
        | max(0, min(31, round(c[2] * 31 / 255)))
    )


def _from565(v):
    r, g, b = v >> 11, v >> 5 & 63, v & 31
    return r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2


def encode_color(texels):
    """16 RGB texels -> 8 bytes with 4 opaque colors: principal axis, then least squares."""
    n = len(texels)
    mean = [sum(t[k] for t in texels) / n for k in range(3)]
    d = [(t[0] - mean[0], t[1] - mean[1], t[2] - mean[2]) for t in texels]
    axis = max(d, key=lambda v: v[0] * v[0] + v[1] * v[1] + v[2] * v[2])
    if not any(axis):
        axis = (1.0, 1.0, 1.0)
    for _ in range(3):
        x = y = z = 0.0
        for v in d:
            dot = v[0] * axis[0] + v[1] * axis[1] + v[2] * axis[2]
            x += v[0] * dot
            y += v[1] * dot
            z += v[2] * dot
        length = math.sqrt(x * x + y * y + z * z)
        if length < 1e-9:
            break
        axis = (x / length, y / length, z / length)
    dots = [v[0] * axis[0] + v[1] * axis[1] + v[2] * axis[2] for v in d]
    length = axis[0] ** 2 + axis[1] ** 2 + axis[2] ** 2
    ends = [[mean[k] + axis[k] * t / length for k in range(3)] for t in (max(dots), min(dots))]
    best = None
    for _ in range(3):
        a, b = _to565(ends[0]), _to565(ends[1])
        if a < b:
            a, b = b, a
        p, q = _from565(a), _from565(b)
        palette = [p, q] if a == b else [p, q, *(
            tuple((m * u + (3 - m) * v) // 3 for u, v in zip(p, q)) for m in (2, 1)
        )]
        error, picks = 0, []
        for r, g, bl in texels:
            low = None
            for index, c in enumerate(palette):
                e = (r - c[0]) ** 2 + (g - c[1]) ** 2 + (bl - c[2]) ** 2
                if low is None or e < low:
                    low, pick = e, index
            error += low
            picks.append(pick)
        if best is None or error < best[0]:
            best = error, a, b, picks
        else:
            break
        if a == b:
            break
        saa = sab = sbb = 0.0
        ta, tb = [0.0] * 3, [0.0] * 3
        for t, index in zip(texels, picks):
            w = (1.0, 0.0, 2 / 3, 1 / 3)[index]
            v = 1 - w
            saa += w * w
            sab += w * v
            sbb += v * v
            for k in range(3):
                ta[k] += w * t[k]
                tb[k] += v * t[k]
        det = saa * sbb - sab * sab
        if abs(det) < 1e-6:
            break
        ends = [
            [(ta[k] * sbb - tb[k] * sab) / det for k in range(3)],
            [(tb[k] * saa - ta[k] * sab) / det for k in range(3)],
        ]
    _, a, b, picks = best
    return struct.pack('<HHI', a, b, sum(p << 2 * i for i, p in enumerate(picks)))


def encode_alpha(values):
    high, low = max(values), min(values)
    if high == low:
        return struct.pack('<BB6x', high, low)
    palette = [high, low] + [((7 - k) * high + k * low) // 7 for k in range(1, 7)]
    bits = 0
    for i, v in enumerate(values):
        bits |= min(range(8), key=lambda k: abs(palette[k] - v)) << 3 * i
    return bytes((high, low)) + bits.to_bytes(6, 'little')


def _halve(pixels, width, height):
    """Next mip, averaged in linear light like the texture is sampled."""
    w, h = max(1, width // 2), max(1, height // 2)
    out = array('I', bytes(4 * w * h))
    dx, dy = int(width > 1), int(height > 1) * width
    back = _from_linear
    for y in range(h):
        row = y * 2 * width if height > 1 else 0
        for x in range(w):
            at = row + (x * 2 if width > 1 else 0)
            four = pixels[at], pixels[at + dx], pixels[at + dy], pixels[at + dx + dy]
            if four[0] == four[1] == four[2] == four[3]:
                out[y * w + x] = four[0]
                continue
            r = g = b = a = 0
            for v in four:
                r += _LINEAR[v & 255]
                g += _LINEAR[v >> 8 & 255]
                b += _LINEAR[v >> 16 & 255]
                a += v >> 24
            out[y * w + x] = back(r / 4) | back(g / 4) << 8 | back(b / 4) << 16 | (a + 2) // 4 << 24
    return out, w, h


_BACK = [
    round(255 * (12.92 * v if v <= 0.0031308 else 1.055 * v ** (1 / 2.4) - 0.055))
    for v in (i / 65535 for i in range(65536))
]


def _from_linear(value):
    return _BACK[int(value * 65535)]


def write_texture(source, before, after, destination):
    """Same header, size, format and mips as the source; only blocks with changed texels are encoded again."""
    data = bytearray(source.data)
    alpha_blocks = source.format in BC3
    _check(source.format in BC1 | BC3 | BC7, f'{source.path.name}: no encoder for format {source.format}.')
    width, height = source.width, source.height
    vtf = not isinstance(source, Dds)
    blocks = 1 if source.format in BC1 else 3 if alpha_blocks else 7
    done = native.write(before, after, width, height, blocks, data[61] if vtf else 0, [at for at, _ in source.mips], data)
    data, small, linear, count = done or _encode(source, before, after, data)
    if vtf:
        _write_thumbnail(data, small)
        struct.pack_into('<3f', data, 32, *linear)
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_bytes(data)
    return count


def _encode(source, before, after, data):
    """(the file with the new blocks, the level for the thumbnail of a VTF, its mean color in linear light, changed texels)"""
    alpha_blocks, stride, vtf = source.format in BC3, 8 if source.format in BC1 else 16, not isinstance(source, Dds)
    width, height = source.width, source.height
    changed = bytearray((a & 0xFFFFFF != b & 0xFFFFFF) | (a >> 24 != b >> 24) << 1 for a, b in zip(before, after))
    pixels, count = after, sum(map(bool, changed))
    small = None
    for mip in range(len(source.mips)):
        at, _ = source.mips[mip]
        across = (width + 3) // 4
        for by in range((height + 3) // 4):
            for bx in range(across):
                spots = [
                    min(by * 4 + y, height - 1) * width + min(bx * 4 + x, width - 1) for y in range(4) for x in range(4)
                ]
                if not any(changed[s] for s in spots):
                    continue
                values = [pixels[s] for s in spots]
                here = at + (by * across + bx) * stride
                if source.format in BC7:
                    data[here : here + 16] = bc7_blocks.encode_block(values)
                    continue
                if alpha_blocks:
                    if any(changed[s] & 2 for s in spots):
                        data[here : here + 8] = encode_alpha([v >> 24 for v in values])
                    here += 8
                data[here : here + 8] = encode_color([_split(v) for v in values])
        if small is None and vtf and width <= data[61]:
            small = pixels, width, height
        if mip + 1 < len(source.mips):
            old, w = changed, width
            pixels, width, height = _halve(pixels, width, height)
            changed = bytearray(width * height)
            for index, value in enumerate(old):
                if value:
                    changed[min(index // w // 2, height - 1) * width + min(index % w // 2, width - 1)] |= value
    linear = [sum(_LINEAR[v >> s & 255] for v in pixels) / len(pixels) for s in (0, 8, 16)] if vtf else None
    return data, small, linear, count


def _write_thumbnail(data, level):
    if level is None or struct.unpack_from('<I', data, 57)[0] != 13:
        return
    low_w, low_h = data[61], data[62]
    at = struct.unpack_from('<I', data, 12)[0]
    if struct.unpack_from('<I', data, 8)[0] >= 3:
        for i in range(struct.unpack_from('<I', data, 68)[0]):
            tag, where = struct.unpack_from('<II', data, 80 + 8 * i)
            if tag & 0xFFFFFF == 1:
                at = where
    pixels, width, height = level
    if (width, height) != (low_w, low_h):
        return
    for by in range((height + 3) // 4):
        for bx in range((width + 3) // 4):
            spots = [min(by * 4 + y, height - 1) * width + min(bx * 4 + x, width - 1) for y in range(4) for x in range(4)]
            here = at + (by * ((width + 3) // 4) + bx) * 8
            data[here : here + 8] = encode_color([_split(pixels[s]) for s in spots])


# ---------------------------------------------------------------- materials and pieces


def exported_materials(root, name):
    """The files of a material in an RPAK export or a port: the vertex type of the shader is added to the name, and a
    port adds the encoding of the tangents, the digest of what it is made from and the type of the material asset behind it."""
    base = Path(root) / 'material' / name
    found = (p for p in base.parent.glob(base.name + '*.json') if VARIANT.fullmatch(p.stem.removeprefix(base.name)))
    return sorted(found, key=lambda p: (len(p.stem), p.stem))


def exported_material(root, name):
    return next(iter(exported_materials(root, name)), None)


def read_material(root, name):
    from port_materials import parse_vmt

    path = exported_material(root, name)
    if path:
        text = path.read_text(encoding='utf-8')
        slots = json.loads(text)['$textures']
        return text, {key: slots[slot] for key, slot in SLOTS.items() if slot in slots}
    path = Path(root) / 'materials' / (name + '.vmt')
    text = path.read_text(encoding='utf-8', errors='replace')
    values = parse_vmt(text)['values']
    maps = {}
    for key in MAPS:
        if values.get(key):
            maps[key] = values[key].replace('\\', '/').lower().removesuffix('.vtf')
    _check(COLOR in maps, name + ' has no color texture.')
    return text, maps


def texture_path(root, name):
    return Path(root) / 'materials' / (name + '.vtf')


def open_texture(root, name):
    folder = Path(root) / 'texture'
    if folder.is_dir():
        converted = (Path(root) / name).with_suffix('.dds')
        if converted.is_file():
            return Dds(converted)
        found = sorted(folder.glob(name + '*.png'))
        _check(found, f'{name} is not in the export as PNG.')
        return Picture(found[0])
    return Texture(texture_path(root, name))


def uv_triangles(root, models):
    """Material name -> UV triangles of every body group at full detail."""
    from resource_model.geometry import build_geometry, parse_vtx, parse_vvd
    from resource_model.model import embedded_companions, parse_model

    result = {}
    for relative in models:
        base = Path(root) / relative
        data = base.with_suffix('.mdl').read_bytes()
        model, inside = parse_model(data), embedded_companions(data)
        if inside.get('vvd'):
            vvd, vtx = inside['vvd'], inside['vtx']
        else:
            vvd = base.with_suffix('.vvd').read_bytes()
            files = (base.with_suffix(s) for s in ('.dx11.vtx', '.dx90.vtx', '.vtx'))
            vtx = next(p for p in files if p.is_file()).read_bytes()
        lods = build_geometry(
            model, parse_vvd(vvd), parse_vtx(vtx, None, model.version)
        )
        for mesh in lods[0].meshes:
            b, m, k = mesh.source_path
            name = model.materials[model.bodyparts[b].models[m].meshes[k].material]
            name = name.replace('\\', '/').lower()
            uv = [v.uv for v in mesh.vertices]
            out = result.setdefault(name, [])
            for i in range(0, len(mesh.indices) - 2, 3):
                out.append(tuple(uv[j] for j in mesh.indices[i : i + 3]))
    return result


def pieces(triangles, width, height):
    """Label every texel with its UV piece; the padding around a piece belongs to that piece."""
    done = native.pieces(triangles, width, height)
    if done is not None:
        return done
    parent = {}

    def find(p):
        while parent[p] != p:
            parent[p] = parent[parent[p]]
            p = parent[p]
        return p

    corners = [tuple((round(u * width * 4), round(v * height * 4)) for u, v in t) for t in triangles]
    for a, b, c in corners:
        for p in (a, b, c):
            parent.setdefault(p, p)
        parent[find(b)] = find(a)
        parent[find(c)] = find(a)
    label, numbers = array('H', bytes(2 * width * height)), {}
    for (a, b, c), t in zip(corners, triangles):
        number = numbers.setdefault(find(a), len(numbers) + 1)
        for x, y in _covered(t, width, height):
            label[y % height * width + x % width] = number
    edge = array('I', (i for i, v in enumerate(label) if v))
    while edge:
        following = array('I')
        for i in edge:
            x, y, v = i % width, i // width, label[i]
            for j in (
                i - 1 if x else i,
                i + 1 if x < width - 1 else i,
                i - width if y else i,
                i + width if y < height - 1 else i,
            ):
                if not label[j]:
                    label[j] = v
                    following.append(j)
        edge = following
    return label


def _covered(triangle, width, height):
    p = [(u * width - 0.5, v * height - 0.5) for u, v in triangle]
    area = (p[1][0] - p[0][0]) * (p[2][1] - p[0][1]) - (p[1][1] - p[0][1]) * (p[2][0] - p[0][0])
    for u, v in p:
        yield round(u), round(v)
    if abs(area) < 1e-9:
        return
    for y in range(math.ceil(min(v for _, v in p)), math.floor(max(v for _, v in p)) + 1):
        hits = []
        for (x0, y0), (x1, y1) in ((p[0], p[1]), (p[1], p[2]), (p[2], p[0])):
            if y0 != y1 and min(y0, y1) <= y <= max(y0, y1):
                hits.append(x0 + (x1 - x0) * (y - y0) / (y1 - y0))
        if hits:
            for x in range(math.ceil(min(hits)), math.floor(max(hits)) + 1):
                yield x, y


# ---------------------------------------------------------------- rules


def _inside(shape, x, y):
    inside = False
    for (x0, y0), (x1, y1) in zip(shape, shape[1:] + shape[:1]):
        if (y0 > y) != (y1 > y) and x < (x1 - x0) * (y - y0) / (y1 - y0) + x0:
            inside = not inside
    return inside


def scaled(rule, x, y):
    """The coordinates of a rule for a texture that is x and y times the size they were written for."""
    if x == y == 1:
        return rule
    out = dict(rule)
    for key in ('at', 'from'):
        if key in rule and rule[key] and isinstance(rule[key][0], (int, float)):
            out[key] = [int(rule[key][0] * x), int(rule[key][1] * y)]
        elif key in rule:
            out[key] = [[int(u * x), int(v * y)] for u, v in rule[key]]
    if 'box' in rule:
        u, v, w, h = rule['box']
        out['box'] = [int(u * x), int(v * y), max(1, int(w * x)), max(1, int(h * y))]
    if 'boxes' in rule:
        out['boxes'] = [scaled({'box': box}, x, y)['box'] for box in rule['boxes']]
    if 'shapes' in rule:
        out['shapes'] = [[[int(u * x), int(v * y)] for u, v in shape] for shape in rule['shapes']]
    if 'not' in rule:
        out['not'] = scaled(rule['not'], x, y)
    if 'height' in rule:
        out['height'] = rule['height'] * y
    return out


def _scale(rule, width, height):
    size = rule.get('size')
    return (width / size[0], height / size[1]) if size else (1, 1)


def area_mask(rule, label, width, height):
    """Texels a rule may touch: pieces by a point in them, boxes, polygons; "not" takes areas away again."""
    mask = bytearray(width * height)
    if rule.get('all'):
        mask = bytearray(b'\1') * (width * height)
    wanted = {label[y * width + x] for x, y in rule.get('at', ())} - {0}
    if wanted:
        for i, v in enumerate(label):
            if v in wanted:
                mask[i] = 1
    for x, y, w, h in rule.get('boxes', ()):
        for row in range(max(0, y), min(height, y + h)):
            left, right = max(0, x), min(width, x + w)
            mask[row * width + left : row * width + right] = b'\1' * (right - left)
    for shape in rule.get('shapes', ()):
        for y in range(max(0, min(p[1] for p in shape)), min(height, max(p[1] for p in shape) + 1)):
            for x in range(max(0, min(p[0] for p in shape)), min(width, max(p[0] for p in shape) + 1)):
                if _inside(shape, x + 0.5, y + 0.5):
                    mask[y * width + x] = 1
    if 'not' in rule:
        for i, v in enumerate(area_mask(rule['not'], label, width, height)):
            if v:
                mask[i] = 0
    return mask


def _band(value, limits, soft):
    low, high = limits
    return max(0.0, min(1.0, (value - low) / soft + 0.5)) * max(0.0, min(1.0, (high - value) / soft + 0.5))


def key_weight(key, lab):
    """How much a color belongs to a part, 0 to 1, from ranges of lightness, chroma, saturation and hue in degrees.

    Chroma falls with the light, so in shaded folds every fabric looks grey by its chroma. Its saturation, the
    chroma per lightness, stays: use that to tell grey webbing from dyed cloth."""
    if not key:
        return 1.0
    weight = 1.0
    chroma = math.hypot(lab[1], lab[2])
    if 'light' in key:
        weight *= _band(lab[0], key['light'], key.get('light_soft', 4))
    if 'chroma' in key:
        weight *= _band(chroma, key['chroma'], key.get('chroma_soft', 4))
    if 'saturation' in key:
        weight *= _band(chroma / max(1.0, lab[0]), key['saturation'], key.get('saturation_soft', 0.1))
    if 'hue' in key:
        low, high = key['hue']
        middle = (low + high) / 2
        away = (math.degrees(math.atan2(lab[2], lab[1])) - middle + 180) % 360 - 180
        weight *= _band(away, (low - middle, high - middle), key.get('hue_soft', 12))
    return 1 - weight if key.get('except') else weight


def blurred(pixels, width, height, radius):
    """Box blur, so that thread and compression noise does not break up a color key."""
    if not radius:
        return pixels
    done = native.blur(pixels, width, height, radius)
    if done is not None:
        return done
    result = array('I', bytes(4 * len(pixels)))
    for shift in (0, 8, 16):

        def across(y):
            line = bytes(v >> shift & 255 for v in pixels[y * width : (y + 1) * width])
            total, count, out = sum(line[:radius]), min(radius, width), []
            for i in range(width):
                if i + radius < width:
                    total += line[i + radius]
                    count += 1
                if i - radius > 0:
                    total -= line[i - radius - 1]
                    count -= 1
                out.append(total / count)
            return out

        # Only the rows under the box are held, not the whole picture in numbers with a fraction.
        rows = deque(map(across, range(min(radius, height))))
        totals, count = [sum(column) for column in zip(*rows)] or [0] * width, len(rows)
        for y in range(height):
            if y + radius < height:
                rows.append(across(y + radius))
                totals = list(map(add, totals, rows[-1]))
                count += 1
            if y - radius > 0:
                totals = list(map(sub, totals, rows.popleft()))
                count -= 1
            at = y * width
            result[at : at + width] = array(
                'I', [old | int(total / count) << shift for old, total in zip(result[at : at + width], totals)]
            )
    return result


class Spread:
    """Lightness quantiles of a set of texels and the mean a, b at each lightness."""

    def __init__(self, counts):
        _check(counts, 'A part or swatch selects no texels.')
        if isinstance(counts, native.Measured):
            self.levels, self.tones = counts.levels, counts.tones
            return
        rows = sorted((to_lab(_split(v)), n) for v, n in counts.items())
        total = sum(n for _, n in rows)
        self.levels, seen, at = [], 0, 0
        for quantile in QUANTILES:
            while seen + rows[at][1] < quantile * total and at < len(rows) - 1:
                seen += rows[at][1]
                at += 1
            self.levels.append(rows[at][0][0])
        self.tones = []
        chunk, target = [0.0, 0.0, 0.0, 0], total / 12
        for (light, a, b), n in rows:
            chunk = [chunk[0] + light * n, chunk[1] + a * n, chunk[2] + b * n, chunk[3] + n]
            if chunk[3] >= target:
                self.tones.append([c / chunk[3] for c in chunk[:3]])
                chunk = [0.0, 0.0, 0.0, 0]
        if chunk[3] and not self.tones:
            self.tones.append([c / chunk[3] for c in chunk[:3]])

    def tone(self, light):
        tones = self.tones
        if light <= tones[0][0]:
            return tones[0][1], tones[0][2]
        for low, high in zip(tones, tones[1:]):
            if light <= high[0]:
                t = (light - low[0]) / (high[0] - low[0]) if high[0] > low[0] else 1.0
                return low[1] + (high[1] - low[1]) * t, low[2] + (high[2] - low[2]) * t
        return tones[-1][1], tones[-1][2]


class Paint:
    """A plain color as the target of a Transfer. Shadows lose color with their light, like paint does, and the
    spread around the color is that of the source: "contrast" 1 keeps every step in lightness, 0 keeps the ratio."""

    def __init__(self, color, source, options):
        light, self.a, self.b = to_lab(color)
        middle = source.levels[len(QUANTILES) // 2]
        gain = (max(1.0, light) / max(1.0, middle)) ** (1 - options.get('contrast', 0.5))
        self.levels = [max(0.0, min(100.0, light + (level - middle) * gain)) for level in source.levels]
        self.light = max(1.0, light)

    def tone(self, light):
        share = min(1.0, light / self.light)
        return self.a * share, self.b * share


class Transfer:
    """Moves a color from one spread to another. "detail" 1 keeps the contrast of the source part relative to its
    own middle, 0 takes the contrast of the swatch; "dirt" is how much of the color variation stays; "tone_only"
    leaves the lightness alone."""

    def __init__(self, source, target, options):
        self.source, self.target, self.tone_only = source, target, options.get('tone_only', False)
        self.dirt = options.get('dirt', 0.35)
        detail, shift = options.get('detail', 0.0), options.get('light', 0.0)
        middle = len(QUANTILES) // 2
        ratio = (target.levels[middle] + shift) / max(1.0, source.levels[middle])
        knots = [(0.0, 0.0)]
        for s, t in zip(source.levels, target.levels):
            level = (1 - detail) * (t + shift) + detail * s * ratio
            if s > knots[-1][0] + 0.5:
                knots.append((s, max(knots[-1][1], min(100.0, level))))
        last = knots[-1]
        knots.append((100.0, max(last[1], min(100.0, last[1] + 100.0 - last[0]))))
        self.knots = knots

    def light(self, value):
        for (s0, t0), (s1, t1) in zip(self.knots, self.knots[1:]):
            if value <= s1:
                return t0 + (t1 - t0) * (value - s0) / (s1 - s0)
        return self.knots[-1][1]

    def __call__(self, lab):
        light = lab[0] if self.tone_only else self.light(lab[0])
        a, b = self.target.tone(light)
        own = self.source.tone(lab[0])
        return light, a + self.dirt * (lab[1] - own[0]), b + self.dirt * (lab[2] - own[1])


# ---------------------------------------------------------------- marks


def cover(pixels, width, height, item):
    """Cover a printed mark with the same material from beside it, matched in brightness, with soft edges."""
    (x, y, w, h), (sx, sy) = item['box'], item['from']
    soft = item.get('soft', 6)
    _check(min(x, y, sx, sy) >= 0 and max(x, sx) + w <= width and max(y, sy) + h <= height, 'A clean box leaves the texture.')
    turn = item.get('flip', '')
    source = {}
    for row in range(h):
        for column in range(w):
            c = w - 1 - column if 'x' in turn else column
            r = h - 1 - row if 'y' in turn else row
            source[column, row] = pixels[(sy + r) * width + sx + c]

    def rim(read):
        spots = [(c, r) for r in range(h) for c in range(w) if min(c, r, w - 1 - c, h - 1 - r) < soft]
        return [sum(read(c, r) >> s & 255 for c, r in spots) / len(spots) for s in (0, 8, 16, 24)]

    here, there = rim(lambda c, r: pixels[(y + r) * width + x + c]), rim(lambda c, r: source[c, r])
    gain = [a / b if b else 1.0 for a, b in zip(here, there)]
    for row in range(h):
        for column in range(w):
            t = min(1.0, (min(column, row, w - 1 - column, h - 1 - row) + 1) / (soft + 1))
            at = (y + row) * width + x + column
            old, new = pixels[at], source[column, row]
            value = 0
            for k, s in enumerate((0, 8, 16, 24)):
                v = (old >> s & 255) * (1 - t) + min(255.0, (new >> s & 255) * gain[k]) * t
                value |= int(v + 0.5) << s
            pixels[at] = value


def ink_shares(pixels, width, height, item):
    """How much of every texel in a box is the ink of a mark, 0 to 1, as {index: share}.

    The ink is what the color key selects. A texel on the edge of the mark is a mix of ink and ground: its share is
    how far its color lies from the ground towards the ink."""
    x, y, w, h = item['box']
    _check(min(x, y) >= 0 and x + w <= width and y + h <= height, 'A clean box leaves the texture.')
    labs = {(c, r): to_lab(_split(pixels[(y + r) * width + x + c] & 0xFFFFFF)) for r in range(h) for c in range(w)}
    core = {at for at, lab in labs.items() if key_weight(item['ink'], lab) > 0.5}
    _check(core, 'The ink key of a clean box selects no texels.')
    edge = item.get('edge', 2)
    near = {
        (c + i, r + j) for c, r in core for i in range(-edge, edge + 1) for j in range(-edge, edge + 1)
    } & labs.keys()
    _check(len(near) < len(labs), 'The ink fills its whole clean box, so there is no ground to measure.')
    ink = [sum(labs[at][k] for at in core) / len(core) for k in (1, 2)]
    clear = [lab for at, lab in labs.items() if at not in near]
    ground = [sum(lab[k] for lab in clear) / len(clear) for k in (1, 2)]
    way = [a - b for a, b in zip(ink, ground)]
    size = sum(v * v for v in way)
    _check(size > 1, 'The ink of a clean box has the color of its ground.')
    shares = {}
    for c, r in near:
        lab = labs[c, r]
        share = sum((lab[k + 1] - ground[k]) * way[k] for k in (0, 1)) / size
        if share > 0:
            shares[(y + r) * width + x + c] = min(1.0, share)
    return shares


def lift(pixels, width, item, shares):
    """Take the ink out of a box and leave the surface under it: wear and scratches stay."""
    x, y, w, h = item['box']
    labs = [[to_lab(_split(pixels[(y + r) * width + x + c] & 0xFFFFFF)) for c in range(w)] for r in range(h)]
    free = [[(y + r) * width + x + c not in shares for c in range(w)] for r in range(h)]
    # Summed areas of the clear texels: the ground is measured around every texel, as wide as it takes to see enough.
    sums = [[(0.0, 0.0, 0.0, 0)] * (w + 1) for _ in range(h + 1)]
    for r in range(h):
        row = (0.0, 0.0, 0.0, 0)
        for c in range(w):
            if free[r][c]:
                row = tuple(a + b for a, b in zip(row, (*labs[r][c], 1)))
            sums[r + 1][c + 1] = tuple(a + b for a, b in zip(sums[r][c + 1], row))

    def ground(c, r):
        reach = 4
        while True:
            a, b, d, e = max(0, c - reach), max(0, r - reach), min(w, c + reach + 1), min(h, r + reach + 1)
            total = [p - q - s + t for p, q, s, t in zip(sums[e][d], sums[b][d], sums[e][a], sums[b][a])]
            if total[3] >= (2 * reach + 1) or (d - a, e - b) == (w, h):
                return [v / total[3] for v in total[:3]]
            reach *= 2

    full = [i for i, share in shares.items() if share > 0.7] or list(shares)
    here = {i: ground(i % width - x, i // width - y) for i in shares}
    offset = [
        sum(labs[i // width - y][i % width - x][k] - here[i][k] for i in full) / len(full) for k in range(3)
    ]
    for i, share in shares.items():
        lab = labs[i // width - y][i % width - x]
        rest = [v - share * o for v, o in zip(lab, offset)]
        # What the ink hides of the ground's color cannot be read back, so it comes from around the mark.
        color = [share * g + (1 - share) * v for g, v in zip(here[i][1:], rest[1:])]
        pixels[i] = _pack(to_rgb((max(0.0, min(100.0, rest[0])), *color)), pixels[i] >> 24)


def clean(layers, width, height, items):
    """Take the printed marks off the color and, with the same places, off the other layers."""
    for item in items:
        shares = ink_shares(layers[0], width, height, item) if 'ink' in item else None
        for pixels in layers:
            if shares is None:
                cover(pixels, width, height, item)
            else:
                lift(pixels, width, item, shares)


def stamp(pixels, width, height, item, mark, load):
    """Print a mark cut from a reference texture. Its strength follows the difference from the ground it was
    printed on, and it takes over the folds and wear of the new ground."""
    texture = load(mark['texture'])
    tx, ty, tw, th = scaled({'box': mark['box']}, *_scale(mark, texture.width, texture.height))['box']
    image = texture.pixels()
    cut = [[_split(image[(ty + r) * texture.width + tx + c]) for c in range(tw)] for r in range(th)]
    ground = None
    if not mark.get('patch'):
        rim = [cut[r][c] for r in range(th) for c in range(tw) if min(r, c, th - 1 - r, tw - 1 - c) == 0]
        ground = [sorted(v[k] for v in rim)[len(rim) // 2] for k in range(3)]
    low, high = mark.get('key', (24, 70))
    ink = mark.get('ink')

    def sample(u, v):
        x0, y0 = math.floor(u), math.floor(v)
        total = [0.0] * 4
        for yy, wy in ((y0, 1 - v + y0), (y0 + 1, v - y0)):
            for xx, wx in ((x0, 1 - u + x0), (x0 + 1, u - x0)):
                if not (0 <= xx < tw and 0 <= yy < th):
                    continue
                c = cut[yy][xx]
                strength = 1.0
                if mark.get('round'):
                    away = math.hypot((xx + 0.5) / tw - 0.5, (yy + 0.5) / th - 0.5)
                    strength = max(0.0, min(1.0, (0.5 - away) * tw))
                if ground:
                    strength = max(0.0, min(1.0, (math.dist(c, ground) - low) / (high - low)))
                c = ink or c
                for k in range(3):
                    total[k] += wx * wy * strength * c[k]
                total[3] += wx * wy * strength
        return total

    cx, cy = item['at']
    size = item['height'] / th
    turn = math.radians(item.get('turn', 0))
    cos, sin = math.cos(turn), math.sin(turn)
    mirror = -1 if item.get('mirror') else 1
    reach = math.ceil(math.hypot(tw, th) * size / 2) + 1
    spots, lights = [], []
    for y in range(max(0, int(cy) - reach), min(height, int(cy) + reach + 1)):
        for x in range(max(0, int(cx) - reach), min(width, int(cx) + reach + 1)):
            total = [0.0] * 4
            for ox, oy in ((-0.25, -0.25), (0.25, -0.25), (-0.25, 0.25), (0.25, 0.25)):
                dx, dy = x + 0.5 + ox - cx, y + 0.5 + oy - cy
                u = mirror * (dx * cos + dy * sin) / size + tw / 2 - 0.5
                v = (dy * cos - dx * sin) / size + th / 2 - 0.5
                if -1 < u < tw and -1 < v < th:
                    total = [p + q / 4 for p, q in zip(total, sample(u, v))]
            if total[3] > 0.004:
                spots.append((y * width + x, total))
                lights.append(sum(_split(pixels[y * width + x])))
    if not spots:
        return
    middle = max(1.0, sorted(lights)[len(lights) // 2])
    strength, wear = item.get('strength', 0.92), item.get('wear', 0.6)
    for (at, total), light in zip(spots, lights):
        old = _split(pixels[at])
        shade = 1 + wear * (min(1.6, light / middle) - 1)
        t = min(1.0, total[3]) * strength
        rgb = [min(255, max(0, round(o * (1 - t) + t * shade * c / total[3]))) for o, c in zip(old, total)]
        pixels[at] = _pack(rgb, pixels[at] >> 24)


# ---------------------------------------------------------------- one material


def _count(pixels, weights):
    return Counter(v & 0xFFFFFF for v, w in zip(pixels, weights) if w > 0.5)


def places_of(swatch):
    """The places of a swatch: 1, or several that are pooled."""
    return swatch if isinstance(swatch, list) else [swatch]


def sources(rules):
    """(materials, textures) by name that the looks of these rules can be made from, for who has to unpack them first."""
    changes = [rules['materials'], *(variant.get('materials', {}) for variant in rules['variants'].values())]
    materials = [name for rows in changes for name, row in rows.items() for name in (name, row.get('base')) if name]
    materials += [place['material'] for swatch in rules.get('swatches', {}).values() for place in places_of(swatch)]
    return list(dict.fromkeys(materials)), list(dict.fromkeys(mark['texture'] for mark in rules.get('marks', {}).values()))


def swatch_spreads(root, swatch):
    """Color and specular spread of the places named by a swatch (several places may be pooled)."""
    places = []
    for place in places_of(swatch):
        _, maps = read_material(root, place['material'])
        texture = open_texture(root, maps[COLOR])
        w, h = texture.width, texture.height
        shine = open_texture(root, maps[SPECULAR]) if SPECULAR in maps else None
        shine = shine.pixels() if shine and (shine.width, shine.height) == (w, h) else None
        places.append((scaled(place, *_scale(place, w, h)), texture.pixels(), shine, w, h))
    done = native.swatch(places, QUANTILES)
    if done:
        color, specular = done
        return Spread(color), Spread(specular) if specular else None
    color, specular = Counter(), Counter()
    for place, pixels, shine, w, h in places:
        mask = area_mask(place, array('H', bytes(2 * w * h)), w, h)
        weight = {}
        chosen = bytearray()
        for on, v in zip(mask, pixels):
            v &= 0xFFFFFF
            if on and v not in weight:
                weight[v] = key_weight(place.get('key'), to_lab(_split(v))) > 0.5
            chosen.append(on and weight[v])
        color += _count(pixels, chosen)
        if shine:
            specular += _count(shine, chosen)
    return Spread(color), Spread(specular) if specular else None


def all_parts(rules, rule):
    kits = rule.get('kit', [])
    kits = [kits] if isinstance(kits, str) else kits
    return [part for kit in kits for part in rules['kits'][kit]] + rule.get('parts', [])


def _numbered(numbers, top):
    """The same numbers in an array with room for top."""
    code = next(c for c in 'BHI' if top < 1 << 8 * array(c).itemsize)
    return numbers if numbers.typecode == code else array(code, numbers)


def _areas(parts, label, width, height):
    """(per texel the number of the parts that may touch it, {number: those parts as bits}). Number 0 is no part."""
    combined, numbers, sets = array('B', bytes(width * height)), {0: 0}, [0]
    for bit, part in enumerate(parts):
        with_part = {}
        for i, on in enumerate(area_mask(part, label, width, height)):
            if on:
                old = combined[i]
                new = with_part.get(old)
                if new is None:
                    bits = sets[old] | 1 << bit
                    new = with_part[old] = numbers.setdefault(bits, len(sets))
                    if new == len(sets):
                        sets.append(bits)
                        combined = _numbered(combined, new)
                combined[i] = new
    return combined, sets


def _shares(parts, label, smooth, dull, soft, width, height):
    """(per texel the number of its mix of parts, the mixes as ((part, share), ...)). Many colors have the same mix, and
    mix 0 is no part at all. dull and soft are the blurred gloss and reflection with their width and height, or None."""
    done = native.shares(parts, label, smooth, dull, soft, width, height)
    if done:
        return done
    gloss = mirror = None
    if dull:
        values, w, h = dull
        gloss = bytes(values[y * h // height * w + x * w // width] >> 2 & 63 for y in range(height) for x in range(width))
    if soft:
        values, w, h = soft
        mirror = array('I', (values[y * h // height * w + x * w // width] & 0xFFFFFF for y in range(height) for x in range(width)))
    combined, sets = _areas(parts, label, width, height)

    def weight_of(bits, v, shine, reflection):
        """Final share of every part: a later rule covers the earlier ones."""
        left, found, lab = 1.0, [], to_lab(_split(v))
        for bit in reversed(range(len(parts))):
            if bits >> bit & 1 and left > 0:
                w = left * key_weight(parts[bit].get('key'), lab)
                if w and 'gloss' in parts[bit]:
                    w *= _band(shine / 63, parts[bit]['gloss'], parts[bit].get('gloss_soft', 0.06))
                if w and 'shine_key' in parts[bit]:
                    w *= key_weight(parts[bit]['shine_key'], to_lab(_split(reflection)))
                if w > 0.004:
                    found.append((bit, w))
                    left -= w
        return tuple(found)

    mixes, numbers, known = [()], {(): 0}, {}
    shares = array('B', bytes(width * height))
    for i, (area, v) in enumerate(zip(combined, smooth)):
        if not area:
            continue
        shine, reflection = gloss[i] if gloss else 0, mirror[i] if mirror else 0
        key = ((area << 6 | shine) << 24 | reflection) << 24 | v & 0xFFFFFF
        number = known.get(key)
        if number is None:
            mix = weight_of(sets[area], v & 0xFFFFFF, shine, reflection)
            number = numbers.get(mix)
            if number is None:
                number = numbers[mix] = len(mixes)
                mixes.append(mix)
                shares = _numbered(shares, number)
            known[key] = number
        shares[i] = number
    return shares, mixes


def _measured(pixels, shares, mixes, members):
    """Per group of parts the colors of the texels that are mostly of that group, for Spread."""
    done = native.spreads(pixels, shares, mixes, members, QUANTILES)
    if done:
        return done
    owns = ([sum(w for bit, w in mix if bit in group) for mix in mixes] for group in members)
    return [_count(pixels, map(own.__getitem__, shares)) for own in owns]


def recolor_material(root, rules, variant, name, triangles, output, suffix):
    rule = {**rules['materials'][name], **rules['variants'][variant].get('materials', {}).get(name, {})}
    if rule.get('use'):
        return {'source': name, 'result': rule['use'], 'files': [], 'written': False}
    base = rule.get('base', name)
    text, maps = read_material(root, base)
    cache = {}

    def load(key):
        if key not in cache:
            cache[key] = open_texture(root, key)
        return cache[key]

    texture = load(maps[COLOR])
    width, height = texture.width, texture.height
    before = texture.pixels()
    scale = _scale(rule, width, height)
    rule['clean'] = [scaled(item, *scale) for item in rule.get('clean', ())]
    spec = load(maps[SPECULAR]) if SPECULAR in maps else None
    same = spec is not None and (spec.width, spec.height) == (width, height)
    # What is not written to is shared: a copy of a picture of 4096 x 4096 is 64 MB.
    ground = array('I', before) if rule['clean'] else before
    spec_before = spec_ground = None
    if same and rule['clean']:
        spec_before = spec.pixels()
        spec_ground = array('I', spec_before)
    clean([ground, spec_ground] if same else [ground], width, height, rule['clean'])
    label = pieces(triangles, width, height) if triangles else array('H', bytes(2 * width * height))
    smooth = blurred(ground, width, height, rule.get('smooth', 1))
    palette = rules['variants'][variant]['palette']
    parts = [scaled(p, *scale) for p in all_parts(rules, rule) if palette.get(p['part'])]
    dull = soft = None
    if any('gloss' in p for p in parts):
        _check(GLOSS in maps, name + ' has no gloss texture for a gloss range.')
        shine = load(maps[GLOSS])
        dull = blurred(shine.pixels(), shine.width, shine.height, rule.get('smooth', 1)), shine.width, shine.height
    if any('shine_key' in p for p in parts):
        _check(spec, name + ' has no reflection texture for a shine_key.')
        soft = blurred(spec_before or spec.pixels(), spec.width, spec.height, rule.get('smooth', 1)), spec.width, spec.height
    shares, mixes = _shares(parts, label, smooth, dull, soft, width, height)
    del label, smooth, dull, soft

    if same and spec_before is None:
        spec_before = spec_ground = spec.pixels()

    # A group is measured as one, so its pieces keep their differences to each other.
    groups = [(p['part'], p.get('group', '')) for p in parts]
    transfers, kinds = {}, list(dict.fromkeys(groups))
    choices = [palette[kind[0]] for kind in kinds]
    choices = [{'swatch': c} if isinstance(c, str) else c for c in choices]
    members = [{i for i, g in enumerate(groups) if g == kind} for kind in kinds]
    colors = _measured(ground, shares, mixes, members)
    shines = None
    if same and any('shine' in c or 'swatch' in c for c in choices):
        shines = _measured(spec_ground, shares, mixes, members)
    for index, (choice, counts) in enumerate(zip(choices, colors)):
        if not counts:
            continue
        own_spread = Spread(counts)
        if 'color' in choice:
            color, shine = Paint(choice['color'], own_spread, choice), None
        elif 'swatch' not in choice:
            color = shine = None
        else:
            color, shine = swatch_spreads(root, rules['swatches'][choice['swatch']])
        transfer = color and Transfer(own_spread, color, choice)
        gloss = None
        if same and shine:
            gloss = Transfer(Spread(shines[index]), shine, {'dirt': 0.0, 'tone_only': True})
        elif 'shine' in choice:
            _check(same, name + ' has a reflection of another size than its paint.')
            # Bare metal colors the reflection, not the albedo: a paint over it needs a reflection of its own.
            own_shine = Spread(shines[index])
            gloss = Transfer(own_shine, Paint(choice['shine'], own_shine, choice), {'dirt': 0.0})
        for i in members[index]:
            transfers[i] = transfer, gloss

    def apply(pixels, which):
        moves = [transfers.get(bit, (None, None))[which] for bit in range(len(parts))]
        done = native.apply(pixels, shares, mixes, moves)
        if done is not None:
            return done
        out, memo = array('I', pixels), {}
        for i, number in enumerate(shares):
            if not number:
                continue
            value = pixels[i]
            key = number << 24 | value & 0xFFFFFF
            rgb = memo.get(key)
            if rgb is None:
                old = to_lab(_split(value & 0xFFFFFF))
                left, total = 1.0, [0.0, 0.0, 0.0]
                for bit, w in mixes[number]:
                    move = moves[bit]
                    if move:
                        new = move(old)
                        left -= w
                        for k in range(3):
                            total[k] += w * new[k]
                rgb = memo[key] = _pack(to_rgb([t + left * o for t, o in zip(total, old)]), 0)
            out[i] = rgb | value & 0xFF000000
        return out

    def pictures():
        """(slot, texture, its texels, the new ones), 1 at a time: a picture is written before the next one is made."""
        after = apply(ground, 0)
        marks = rule.get('marks', []) + rules['variants'][variant].get('marks', {}).get(name, [])
        for item in marks:
            stamp(after, width, height, scaled(item, *scale), rules['marks'][item['mark']], load)
        yield COLOR, texture, before, after
        del after
        if same:
            yield SPECULAR, spec, spec_before, apply(spec_ground, 1)
        if '$bumpmap' in maps and any(item.get('normal') for item in rule['clean']):
            bump = load(maps['$bumpmap'])
            old = bump.pixels()
            new = array('I', old)
            for item in rule['clean']:
                if item.get('normal'):
                    cover(new, bump.width, bump.height, item)
            yield '$bumpmap', bump, old, new

    target, files, replaced = name + suffix, [], {}
    tail = {COLOR: '_col', SPECULAR: '_spc', '$bumpmap': '_nml'}
    for key, source, old, new in pictures():
        if old != new:
            path = target + tail[key]
            if isinstance(source, Picture):
                file = Path(output) / 'texture' / (path + '.png')
                count = write_picture(source, old, new, file)
            else:
                file = Path(output) / 'texture' / (path + '.dds') if isinstance(source, Dds) else texture_path(output, path)
                count = write_texture(source, old, new, file)
            row = {'texture': path, 'from': maps[key], 'slot': SLOTS[key], 'changed': round(count / len(old), 4)}
            files.append({**row, 'file': file.relative_to(output).as_posix()})
            replaced[key] = path
        del old, new

    if exported_material(root, base):
        row = json.loads(text)
        row['name'] = target
        row['$textures'] = {**row['$textures'], **{SLOTS[key]: path for key, path in replaced.items()}}
        path = Path(output) / 'material' / (target + '.json')
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(json.dumps(row, indent=2) + '\n', encoding='utf-8', newline='\n')
        return {'source': name, 'result': target, 'files': files, 'written': True}

    named = {maps[key]: path for key, path in replaced.items()}

    def swap(match):
        found = named.get(match[0].replace('\\', '/').lower())
        return found.replace('/', '\\') if found else match[0]

    vmt = Path(output) / 'materials' / (target + '.vmt')
    vmt.parent.mkdir(parents=True, exist_ok=True)
    vmt.write_text(re.sub(r'[^"\s]+', swap, text), encoding='utf-8', newline='\n')
    return {'source': name, 'result': target, 'files': files, 'written': True}


def recolor_version():
    """The code that recolor_material uses."""
    import port_materials
    import porting_core
    import port_vtf_atlas
    import vtf_mips

    used = __file__, bc7_blocks.__file__, native.__file__, port_vtf_atlas.__file__, port_materials.__file__, porting_core.__file__, vtf_mips.__file__
    return code_version([(__file__, 'recolor_material')], used)


def recolor_source(root, rules, variant, name, triangles, suffix):
    """(everything that recolor_material reads for a look, the digest of it for the names of what it makes)."""
    from private_names import digest

    rule = {**rules['materials'][name], **rules['variants'][variant].get('materials', {}).get(name, {})}
    if rule.get('use'):  # another material stands in for it, nothing is made
        return {}, None
    store = shader_module('batch_work_cache')
    files, originals = {}, {}  # what the cache goes by, and the same without how an exporter writes its files

    def used(material):
        text, maps = read_material(root, material)
        files[material] = hashlib.sha256(text.encode()).hexdigest()
        originals[material] = maps
        for texture in maps.values():
            read(texture)

    def read(texture):
        if texture not in files:
            files[texture] = None
            with contextlib.suppress(FileNotFoundError, ValueError):  # a texture that no step opens can be absent
                path = open_texture(root, texture).path
                data = path.read_bytes()
                files[texture] = hashlib.sha256(data).hexdigest()
                originals[texture] = store.original_name(data) if path.suffix.lower() == '.dds' else files[texture]

    used(rule.get('base', name))
    # Which swatches and marks a material uses follows from its rules; those of the look are bound as a whole.
    look = {key: value for key, value in rules['variants'][variant].items() if key != 'materials'}
    choices = [c if isinstance(c, dict) else {'swatch': c} for c in look['palette'].values() if c]  # a part without a choice keeps its colors
    swatches = {c['swatch']: rules['swatches'][c['swatch']] for c in choices if 'swatch' in c}
    for swatch in swatches.values():
        for place in places_of(swatch):
            used(place['material'])
    marks = {i['mark']: rules['marks'][i['mark']] for i in [*rule.get('marks', []), *look.get('marks', {}).get(name, [])]}
    for mark in marks.values():
        read(mark['texture'])
    bound = dict(name=name, suffix=suffix, rule=rule, look=look, swatches=swatches, marks=marks,
                 kits=rules.get('kits'), files=files, uvs=hashlib.sha256(array('d', chain.from_iterable(chain.from_iterable(triangles)))).hexdigest())

    # What the pictures are made from, for their names. The code that makes them is not part of it.
    made_from = digest('recolor', bound | {
        'files': originals, 'look': look | {'palette': {part: choice for part, choice in look['palette'].items() if choice}}})
    return bound, made_from


def recolor_kept(version, cache, root, rules, variant, name, triangles, output, suffix):
    """recolor_material, or what it made before from the same textures, rules, UVs and code (the work cache of the porter)."""
    rule = {**rules['materials'][name], **rules['variants'][variant].get('materials', {}).get(name, {})}
    if rule.get('use'):
        return recolor_material(root, rules, variant, name, triangles, output, suffix)
    store = shader_module('batch_work_cache')
    bound, made_from = recolor_source(root, rules, variant, name, triangles, suffix)
    bound['version'] = version
    began, missed = time.monotonic(), []

    def make():
        missed.append(True)
        made = recolor_material(root, rules, variant, name, triangles, output, suffix)
        packed = io.BytesIO()
        with zipfile.ZipFile(packed, 'w', zipfile.ZIP_DEFLATED, compresslevel=1) as archive:
            archive.writestr('result.json', json.dumps(made))
            for path in sorted(p for p in Path(output).rglob('*') if p.is_file()):
                archive.write(path, 'files/' + path.relative_to(output).as_posix())
        return packed.getvalue()

    with store.worker_scope(cache):
        kept = store.cached_bytes('recolor', json.dumps(bound, sort_keys=True).encode(), make)
    rut_job_log.kept('recolored materials', f'{variant} {name}{suffix}', bound, not missed, time.monotonic() - began)
    with zipfile.ZipFile(io.BytesIO(kept)) as archive:
        for entry in archive.namelist():
            if entry.startswith('files/') and not (path := Path(output) / entry.removeprefix('files/')).exists():
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(archive.read(entry))
        return json.loads(archive.read('result.json')) | {'made_from': made_from}


def share(output, skins):
    """Keep every texture and material that several looks have in common once, under the name of the first look."""
    materials, exported = Path(output) / 'materials', Path(output) / 'material'
    first, renamed, kept = {}, {}, []
    for row in (row for skin in skins for row in skin['rows']):
        for item in row['files']:
            path = Path(output) / item.pop('file')
            digest = hashlib.sha256(path.read_bytes()).digest()
            if first.setdefault(digest, item['texture']) != item['texture']:
                renamed[item['texture'].replace('/', '\\')] = first[digest].replace('/', '\\')
                renamed[item['texture']] = first[digest]
                path.unlink()
            else:
                kept.append(item)
    texts = {}
    for row in (row for skin in skins for row in skin['rows'] if row['written']):
        path = exported / (row['result'] + '.json')
        path = path if path.is_file() else materials / (row['result'] + '.vmt')
        text = re.sub(r'[^"\s]+', lambda match: renamed.get(match[0], match[0]), path.read_text(encoding='utf-8'))
        look = text.replace(f'"name": "{row["result"]}"', '', 1)  # an exported material holds its own name
        if texts.setdefault(look, row['result']) != row['result']:
            row['result'] = texts[look]
            path.unlink()
        else:
            path.write_text(text, encoding='utf-8', newline='\n')
    return kept


def leftover(root, rules, name, triangles, chroma=10.0):
    """The colors of a material that no part of its rules takes, as rows of [share, hue, chroma, lightness, x, y].
    A material without rules has only such colors.

    Such a color stays as it was in every look, which shows as patches of the old paint. share is of the texels the
    model uses, the others are the averages per 20 degrees of hue; x, y is a texel to look at.
    """
    rule = rules['materials'].get(name, {})
    if rule.get('use'):
        return []
    texture = open_texture(root, read_material(root, rule.get('base', name))[1][COLOR])
    width, height = texture.width, texture.height
    label = pieces(triangles, width, height) if triangles else array('H', [1]) * (width * height)
    smooth = blurred(texture.pixels(), width, height, rule.get('smooth', 1))
    parts = [scaled(p, *_scale(rule, width, height)) for p in all_parts(rules, rule)]
    areas = [area_mask(p, label, width, height) for p in parts]
    left, bins, used = {}, {}, 0
    for i, (on, v) in enumerate(zip(label, smooth)):
        if not on:
            continue
        used += 1
        key = v & 0xFFFFFF, sum(1 << bit for bit, area in enumerate(areas) if area[i])
        row = left.get(key)
        if row is None:
            lab, share = to_lab(_split(v)), 1.0
            for bit, part in enumerate(parts):
                if key[1] >> bit & 1:
                    share *= 1 - key_weight(part.get('key'), lab)
            strength = math.hypot(lab[1], lab[2])
            hue = math.degrees(math.atan2(lab[2], lab[1])) % 360
            row = left[key] = (share if strength >= chroma else 0.0, hue, strength, lab[0])
        if row[0]:
            total = bins.setdefault(int(row[1] // 20), [0.0, 0.0, 0.0, 0.0, i, 0.0])
            total[0] += row[0]
            for k in (1, 2, 3):
                total[k] += row[0] * row[k]
            if row[0] * row[2] > total[5]:
                total[4:] = i, row[0] * row[2]
    rows = [[t[0] / used, *(t[k] / t[0] for k in (1, 2, 3)), t[4] % width, t[4] // width] for t in bins.values()]
    return sorted(([round(v, 4) for v in row] for row in rows), reverse=True)


def leftovers(root, rules, workers=None):
    """Material -> the colors its rules do not take, for every material of the models that has a color texture."""
    triangles = uv_triangles(root, rules['models'])
    names = [n for n in triangles if exported_material(root, n) or (Path(root) / 'materials' / (n + '.vmt')).is_file()]
    names = [n for n in names if n in rules['materials'] or COLOR in read_material(root, n)[1]]
    with worker_pool(workers) as pool:
        jobs = {n: pool.submit(leftover, root, rules, n, triangles[n]) for n in names}
        return {name: job.result() for name, job in jobs.items()}


def write_models(root, output, models, skins):
    """The models with the looks as extra skins, with the files a model keeps beside it. Laid over the source they port as usual."""
    from resource_model.companions import companion_files
    from resource_model.source_skins import add_skins

    looks = [(skin['name'], {row['source']: row['result'] for row in skin['rows']}) for skin in skins]
    for name in models:
        source, target = Path(root) / name, Path(output) / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(add_skins(source.read_bytes(), looks)[0])
        for path in companion_files(source):
            shutil.copyfile(path, target.with_name(path.name))


def _made_files(skins, output):
    """{file of a look: what it is made from}, for the names that a port gives it."""
    made = {}
    for row, source in (pair for skin in skins for pair in zip(skin['rows'], skin.pop('sources')) if pair[0]['written']):
        made |= {output / item['file']: ('look', source, item['slot']) for item in row['files']}
        for path in (output / 'materials' / (row['result'] + '.vmt'), output / 'material' / (row['result'] + '.json')):
            made[path] = 'look', source
    return made


def recolor(root, rules, variants, output, only=(), workers=None):
    """Write the textures and materials of the looks, and the models with them as extra skins.

    Skin 0 of the models stays as it is; the looks follow in the order of the rules file, or in the given order."""
    from resource_model.source_identity import record_all

    rules = json.loads(Path(rules).read_text(encoding='utf-8')) if not isinstance(rules, dict) else rules
    _check(rules.get('schema') == SCHEMA, 'Unsupported recolor rules.')
    variants = [variants] if isinstance(variants, str) else list(variants or rules['variants'])
    for variant in variants:
        _check(variant in rules['variants'], f'No variant {variant}; there are: ' + ', '.join(rules['variants']))
    _check(len(set(variants)) == len(variants), 'A variant is named twice.')
    root, output = Path(root).resolve(), Path(output).resolve()
    _check(output != root and root not in output.parents, 'The output cannot be inside the source.')
    triangles = uv_triangles(root, rules['models'])
    names = [n for n in rules['materials'] if not only or any(o in n for o in only)]
    skins = []
    with worker_pool(workers) as pool:
        for index, variant in enumerate(variants, 1):
            look = rules['variants'][variant]
            suffix = look.get('suffix', '_' + variant)
            jobs = [
                pool.submit(recolor_material, root, rules, variant, n, triangles.get(n, []), output, suffix)
                for n in names
            ]
            sources = [pool.submit(recolor_source, root, rules, variant, n, triangles.get(n, []), suffix) for n in names]
            skin = look.get('skin', variant)
            skins.append({'index': index, 'name': skin, 'title': look.get('title', skin), 'rows': jobs, 'sources': sources})
        for skin in skins:
            skin['rows'] = [job.result() for job in skin['rows']]
            skin['sources'] = [job.result()[1] for job in skin['sources']]
    made = _made_files(skins, output)
    textures = share(output, skins)
    record_all(output, {path: parts for path, parts in made.items() if path.is_file()})
    write_models(root, output, rules['models'], skins)
    base = rules.get('base_skin', {'name': 'default', 'title': 'Default'})
    result = {
        'schema': 'texture-recolor-result-v2',
        'models': rules['models'],
        'skins': [{'index': 0, **base, 'materials': {}}]
        + [
            {k: skin[k] for k in ('index', 'name', 'title')}
            | {'materials': {row['source']: row['result'] for row in skin['rows']}}
            for skin in skins
        ],
        'textures': textures,
    }
    output.mkdir(parents=True, exist_ok=True)
    (output / 'skin.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8', newline='\n')
    return result


def main():
    import argparse

    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('rules', help='Rules file (texture-recolor-v1)')
    parser.add_argument('--source', required=True, help='Folder that holds the models and materials folders; only read')
    parser.add_argument('--variant', action='append', help='Look to make; repeat for more, leave out for all')
    parser.add_argument('-o', '--output')
    parser.add_argument('--leftovers', action='store_true', help='Only list the colors that no part of the rules takes')
    parser.add_argument('--only', action='append', default=[], help='Only materials with this text in their name')
    args = parser.parse_args()
    if args.leftovers:
        rules = json.loads(Path(args.rules).read_text(encoding='utf-8'))
        print(json.dumps(leftovers(args.source, rules), indent=1))
        return
    if not args.output:
        parser.error('--output is needed to make a look')
    result = recolor(args.source, args.rules, args.variant, args.output, args.only)
    print(json.dumps({'skins': [s['name'] for s in result['skins']], 'textures': len(result['textures'])}))


if __name__ == '__main__':
    main()
