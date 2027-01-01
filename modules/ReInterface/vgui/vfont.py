"""Reads the fonts of a Source game: plain TrueType and OpenType files, and the same files scrambled as .vfont."""

import ctypes
import struct
from ctypes import wintypes

MARK, KEY = b'VFONT1', 167
FONT_MARKS = (b'\0\1\0\0', b'OTTO', b'true', b'ttcf')
NATIVE, UNHINTED, NO_GLYPH = 2, 0x100, 0xFFFF
CURVE_STEPS = 4  # lines for 1 curve piece; at the size of an atlas cell the error is far below 1 texel


def decode(data):
    """The TrueType or OpenType file in a .vfont. A plain font file comes back as it is."""
    if data[:4] in FONT_MARKS:
        return data
    if not data.endswith(MARK):
        raise ValueError('This is no font file that Windows or the Source engine reads')
    end = len(data) - len(MARK)
    end -= data[end - 1]
    key = KEY
    for byte in data[end : -len(MARK) - 1]:
        key ^= byte + KEY & 255
    out = bytearray()
    for byte in data[:end]:
        out.append(byte ^ key)
        key = byte + KEY & 255
    if out[:4] not in FONT_MARKS:
        raise ValueError('The font in this .vfont can not be read')
    return bytes(out)


class Point(ctypes.Structure):
    _fields_ = [('x', wintypes.LONG), ('y', wintypes.LONG)]


class Metrics(ctypes.Structure):
    _fields_ = [('width', wintypes.UINT), ('height', wintypes.UINT), ('origin', Point), ('advance', ctypes.c_short), ('down', ctypes.c_short)]


class Face:
    """1 font, open in Windows for this process only. All numbers are in heights of a line (ascent + descent), y grows downwards.

    The VGUI of the Source engine asks Windows for a font by the height of its line, and the font format of the game counts in
    the same unit, so a size in a scheme file is the size in the game without another factor."""

    def __init__(self, data):
        self.data = decode(data)
        self.tables = {self.data[at : at + 4]: struct.unpack_from('>II', self.data, at + 8) for at in range(12, 12 + 16 * self._u16(4), 16)}
        self.units = self._u16(self._at(b'head') + 18)
        os2 = self._at(b'OS/2')
        self.ascent, self.descent, self.weight = self._u16(os2 + 74), self._u16(os2 + 76), self._u16(os2 + 4)
        self.cell, self.family = self.ascent + self.descent, self._name()
        self.gdi, loaded = ctypes.WinDLL('gdi32'), wintypes.DWORD()
        gdi = self.gdi
        for name in ('AddFontMemResourceEx', 'CreateCompatibleDC', 'CreateFontW', 'SelectObject'):
            getattr(gdi, name).restype = ctypes.c_void_p
        self.handle = gdi.AddFontMemResourceEx(self.data, len(self.data), None, ctypes.byref(loaded))
        if not self.handle:
            raise ValueError(f'Windows can not load the font {self.family}')
        self.dc = ctypes.c_void_p(gdi.CreateCompatibleDC(None))
        self.font = ctypes.c_void_p(gdi.CreateFontW(-self.units, 0, 0, 0, self.weight, 0, 0, 0, 1, 0, 0, 0, 0, self.family))
        gdi.SelectObject(self.dc, self.font)
        size = gdi.GetFontData(self.dc, 0, 0, None, 0)
        if size != len(self.data):
            self.close()
            raise ValueError(f'Windows uses another font in place of {self.family}')

    def close(self):
        self.gdi.DeleteDC(self.dc)
        self.gdi.DeleteObject(self.font)
        self.gdi.RemoveFontMemResourceEx(ctypes.c_void_p(self.handle))

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    def _u16(self, at):
        return struct.unpack_from('>H', self.data, at)[0]

    def _at(self, tag):
        if tag not in self.tables:
            raise ValueError(f'The font has no table {tag.decode()}')
        return self.tables[tag][0]

    def _name(self):
        start = self._at(b'name')
        text = start + self._u16(start + 4)
        found, self.names = {}, set()
        for row in range(start + 6, start + 6 + 12 * self._u16(start + 2), 12):
            platform, _, language, kind, size, at = struct.unpack_from('>6H', self.data, row)
            if platform == 3 and kind in (1, 4, 6):  # family, full and PostScript name: a scheme can use any of them
                name = self.data[text + at : text + at + size].decode('utf-16-be')
                self.names.add(name.casefold())
                if kind == 1:
                    found[language] = name
        if not found:
            raise ValueError('The font has no family name')
        return found.get(0x409) or next(iter(found.values()))

    def characters(self):
        """Every code point that the font draws."""
        size = self.gdi.GetFontUnicodeRanges(self.dc, None)
        buffer = ctypes.create_string_buffer(size)
        self.gdi.GetFontUnicodeRanges(self.dc, buffer)
        out = []
        for at in range(16, size, 4):
            first, count = struct.unpack_from('<HH', buffer, at)
            out.extend(range(first, first + count))
        text = (wintypes.WORD * len(out))(*out)
        glyphs = (wintypes.WORD * len(out))()
        self.gdi.GetGlyphIndicesW(self.dc, text, len(out), glyphs, 1)
        return [code for code, glyph in zip(out, glyphs) if glyph != NO_GLYPH]

    def glyph(self, code):
        """(advance, [line (x0, y0, x1, y1)])"""
        metrics = Metrics()
        matrix = (wintypes.DWORD * 4)(0x10000, 0, 0, 0x10000)
        size = self.gdi.GetGlyphOutlineW(self.dc, code, NATIVE | UNHINTED, ctypes.byref(metrics), 0, None, matrix)
        if size == 0xFFFFFFFF or size < 0:
            raise ValueError(f'The font {self.family} has no outline for U+{code:04X}')
        lines = []
        if size:
            buffer = ctypes.create_string_buffer(size)
            self.gdi.GetGlyphOutlineW(self.dc, code, NATIVE | UNHINTED, ctypes.byref(metrics), size, buffer, matrix)
            lines = list(_lines(buffer.raw, self.cell))
        return metrics.advance / self.cell, lines


def _lines(data, cell):
    """The lines of a glyph outline as Windows gives it: contours of lines and quadratic or cubic curves."""
    point = lambda at: tuple(v / 65536 / cell * s for v, s in zip(struct.unpack_from('<ii', data, at), (1, -1)))  # noqa: E731
    at = 0
    while at < len(data):
        end, start = at + struct.unpack_from('<I', data, at)[0], point(at + 8)
        pen, at = start, at + 16
        while at < end:
            kind, count = struct.unpack_from('<HH', data, at)
            points = [point(at + 4 + 8 * i) for i in range(count)]
            at += 4 + 8 * count
            pieces = []
            if kind == 1:
                pieces = [(p,) for p in points]
            elif kind == 2:
                for i, control in enumerate(points[:-1]):
                    last = i == count - 2
                    pieces.append((control, points[-1] if last else tuple((a + b) / 2 for a, b in zip(control, points[i + 1]))))
            elif kind == 3:
                pieces = [tuple(points[i : i + 3]) for i in range(0, count, 3)]
            else:
                raise ValueError(f'Unknown outline piece {kind}')
            for piece in pieces:
                for target in _curve(pen, piece):
                    if target != pen:
                        yield (*pen, *target)
                    pen = target
        if pen != start:
            yield (*pen, *start)


def _curve(start, points):
    if len(points) == 1:
        return points
    row, out = (start, *points), []
    for step in range(1, CURVE_STEPS + 1):
        t, level = step / CURVE_STEPS, row
        while len(level) > 1:
            level = [tuple(a + (b - a) * t for a, b in zip(p, q)) for p, q in zip(level, level[1:])]
        out.append(level[0])
    return out
