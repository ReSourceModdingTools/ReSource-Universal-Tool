"""Makes a font pak of the game from TrueType and OpenType fonts, for text that VGUI screens of an older game show.

The game draws text from a distance field: each texel of a glyph holds how far it is from the outline. The glyph list, the
line breaks and the texture are laid out as in the font pak of the game (rui_fonts reads the same structures).
"""

import json
import math
import struct
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402

for folder in ('modules/ReInterface/rui', 'modules/ReInterface/vgui', 'app/scripts'):
    if (place := str(rut_paths.ROOT / folder)) not in sys.path:
        sys.path.append(place)

import rut_job_log  # noqa: E402
from rui_fonts import (  # noqa: E402
    BLOCK, FACE, FACE_POINTERS, GLYPH, GLYPH_LIST, HEADER, PACKER, SLOTS, advances, font_faces,
)
from rui_unpack import open_native_package  # noqa: E402
from universal_resources import WorkerPool, pool_workers  # noqa: E402
from vfont import Face  # noqa: E402

# Texels for the height of a line, as in the fonts of the game, and around each glyph more than the reach of the distance field.
DENSITY, PAD = 64, 12
REACH, RANGE = 10.0, 12.75  # the text shader reads distance = sample * 12.75 - 10, in texels, more than 0 inside
MARGIN = 1 / 96  # the boxes of the game's glyphs are this much larger than the outline
TOLERANCE = 1 / 32  # texels that an outline may lose when its lines are put together
WIDTH, TALLEST = 4096, 16384
FIRST, BLOCK_COUNT = 10, 1024
BREAK_ROWS, LETTER = 24, 1
MISSING = 0x25A1  # the game draws this one for a character that the font does not have
R8 = 61


def simplify(points):
    """The points of a contour without the ones that change it by less than TOLERANCE."""
    keep, work = {0, len(points) - 1}, [(0, len(points) - 1)]
    while work:
        a, b = work.pop()
        (x0, y0), (x1, y1) = points[a], points[b]
        dx, dy = x1 - x0, y1 - y0
        length, far, at = math.hypot(dx, dy), TOLERANCE, None
        for i in range(a + 1, b):
            x, y = points[i]
            away = abs(dx * (y - y0) - dy * (x - x0)) / length if length else math.hypot(x - x0, y - y0)
            if away > far:
                far, at = away, i
        if at:
            keep.add(at)
            work += [(a, at), (at, b)]
    return [points[i] for i in sorted(keep)]


def contours(lines):
    """Lines in texels, joined and simplified."""
    chain, out = [], []
    for x0, y0, x1, y1 in lines:
        start, end = (x0 * DENSITY, y0 * DENSITY), (x1 * DENSITY, y1 * DENSITY)
        if not chain or chain[-1] != start:
            if chain:
                out.append(chain)
            chain = [start]
        chain.append(end)
    if chain:
        out.append(chain)
    return [(*a, *b) for chain in out for row in [simplify(chain)] for a, b in zip(row, row[1:]) if a != b]


def distance_cell(lines):
    """(box in heights of a line, width, height, texels) of a glyph, or None when it draws nothing."""
    rows = contours(lines)
    if not rows:
        return None
    xs, ys = [v for r in rows for v in (r[0], r[2])], [v for r in rows for v in (r[1], r[3])]
    grow = MARGIN * DENSITY
    x0, y0, x1, y1 = min(xs) - grow, min(ys) - grow, max(xs) + grow, max(ys) + grow
    width, height = math.ceil(x1 - x0 + 2 * PAD), math.ceil(y1 - y0 + 2 * PAD)
    left, top, far = x0 - PAD + 0.5, y0 - PAD + 0.5, (REACH + 1) ** 2
    near = [far] * (width * height)
    for ax, ay, bx, by in rows:
        dx, dy = bx - ax, by - ay
        square = dx * dx + dy * dy
        low, high = min(ay, by) - REACH - 1 - top, max(ay, by) + REACH + 1 - top
        begin, stop = min(ax, bx) - REACH - 1 - left, max(ax, bx) + REACH + 1 - left
        columns = range(max(0, int(begin)), min(width, int(stop) + 1))
        for row in range(max(0, int(low)), min(height, int(high) + 1)):
            py, base = top + row - ay, row * width
            lift, step = py * dy, left - ax
            for column in columns:
                px = step + column
                t = (px * dx + lift) / square
                if t <= 0:
                    d = px * px + py * py
                elif t >= 1:
                    d = (px - dx) ** 2 + (py - dy) ** 2
                else:
                    d = (px * dy - py * dx) ** 2 / square
                if d < near[base + column]:
                    near[base + column] = d
    texels = bytearray(width * height)
    for row in range(height):
        y, base = top + row, row * width
        hits = sorted(
            (ax + (y - ay) * (bx - ax) / (by - ay), 1 if by > ay else -1) for ax, ay, bx, by in rows if (ay <= y) != (by <= y)
        )
        turn, at = 0, 0
        for column in range(width):
            while at < len(hits) and hits[at][0] <= left + column:
                turn += hits[at][1]
                at += 1
            away = math.sqrt(near[base + column])
            sample = (REACH + (away if turn else -away)) / RANGE
            texels[base + column] = max(0, min(255, round(sample * 255)))
    return tuple(v / DENSITY for v in (x0, y0, x1, y1)), width, height, bytes(texels)


def _cells(part):
    return [distance_cell(lines) for lines in part]


def draw_cells(outlines):
    """distance_cell() of each outline, on all processors that the job may use."""
    size = 16
    parts = [outlines[at : at + size] for at in range(0, len(outlines), size)]
    workers = pool_workers(None, len(parts), worker_mib=64)
    if workers < 2:
        return [cell for part in parts for cell in _cells(part)]
    with WorkerPool(workers) as pool:
        return [cell for part in pool.map(_cells, parts) for cell in part]


def pack_cells(cells):
    """({cell index: (x, y)}, height): rows of cells, the tallest first."""
    places, x, y, row = {}, 0, 0, 0
    for index in sorted((i for i, c in enumerate(cells) if c), key=lambda i: (-cells[i][2], -cells[i][1], i)):
        _, width, height, _ = cells[index]
        if x + width > WIDTH:
            x, y, row = 0, y + row, 0
        places[index], x, row = (x, y), x + width, max(row, height)
    height = (y + row + 3) // 4 * 4
    if height > TALLEST:
        raise ValueError('These fonts have more characters than 1 font texture holds')
    return places, max(4, height)


def line_breaks(package):
    """(the line break table, {character: its class in it}) of the fonts of the game."""
    header, faces, count = font_faces(package)[0]
    size = 4 * package.read('H', header + 2)[0]
    at, _ = package.resolve(header + BREAK_ROWS, size)
    classes = {}
    for index in range(count):
        face = faces + index * FACE
        glyphs, _ = package.resolve(face + GLYPH_LIST, 1)
        for place, code in enumerate(advances(package, face)):
            classes.setdefault(code, package.data[glyphs + GLYPH * place + 6])
    return package.data[at : at + size], classes


def _box():
    """The outline of an empty box, for fonts without one."""
    out = []
    for inset, way in ((0.0, 1), (0.05, -1)):
        corners = [(0.1 + inset, -inset), (0.1 + inset, -0.6 + inset), (0.5 - inset, -0.6 + inset), (0.5 - inset, -inset)][::way]
        out += [(*a, *b) for a, b in zip(corners, corners[1:] + corners[:1])]
    return 0.6, out


def face_glyphs(face):
    """[(character, advance, outline)] of a font in the order of the font format."""
    rows = {code: (code, *face.glyph(code)) for code in face.characters() if FIRST <= code < FIRST + BLOCK * BLOCK_COUNT}
    rows.setdefault(FIRST, (FIRST, 0.0, []))
    rows.setdefault(MISSING, (MISSING, *_box()))
    return [rows[code] for code in sorted(rows)]


def native_fonts(fonts, breaks, classes):
    """(native data of a font asset, atlas height, atlas texels). fonts: [(name, place in the font table, ascent, glyphs, kerning)]."""
    glyphs = [row for font in fonts for row in font[3]]
    cells = draw_cells([row[2] for row in glyphs])
    places, height = pack_cells(cells)
    texels = bytearray(WIDTH * height)
    for index, (x, y) in places.items():
        _, width, rows, data = cells[index]
        for row in range(rows):
            at = (y + row) * WIDTH + x
            texels[at : at + width] = data[row * width : (row + 1) * width]
    header = bytearray(HEADER)
    struct.pack_into('<4H2f', header, 0, len(fonts), len(breaks) // 4, WIDTH, height, 1 / WIDTH, 1 / height)
    blocks, links, records = [dict(flags=64, alignment=8, hex=''), dict(flags=65, alignment=8, hex=''), dict(flags=65, alignment=8, hex=bytes(breaks).hex())], [], bytearray()
    links += [dict(sourceBlock=0, sourceOffset=16, targetBlock=1, targetOffset=0), dict(sourceBlock=0, sourceOffset=BREAK_ROWS, targetBlock=2, targetOffset=0)]
    first = 0
    for number, (name, slot, ascent, rows, kerning) in enumerate(fonts):
        chunks, pairs, before = {}, {}, {}
        for (left, right), amount in kerning.items():
            pairs.setdefault(right, []).append((left, amount))
        listed, kerns = bytearray(), bytearray()
        for index, (code, advance, _) in enumerate(rows):
            chunk = (code - FIRST) // BLOCK
            before.setdefault(chunk, index)
            chunks[chunk] = chunks.get(chunk, 0) | 1 << (code - FIRST) % BLOCK
            cell, origin, box = cells[first + index], (0.0, 0.0), (0.0,) * 4
            if cell:
                box, (x, y) = cell[0], places[first + index]
                origin = (x + PAD - box[0] * DENSITY) / WIDTH, (y + PAD - box[1] * DENSITY) / height
            listed += struct.pack('<fHBB6f', advance, len(kerns) // 8, classes.get(code, LETTER), 0, *origin, *box)
            for left, amount in sorted(pairs.get(code, ())):
                kerns += struct.pack('<If', left, amount)
        # the kerning of a glyph ends where that of the next one starts, so a last one without a picture follows
        listed += struct.pack('<fHBB6f', 0.0, len(kerns) // 8, LETTER, 0, *(0.0,) * 6)
        used = sorted(chunks)
        empty = len(used)  # the chunk of all characters that the font does not have
        lookup = [empty] * BLOCK_COUNT
        for at, chunk in enumerate(used):
            lookup[chunk] = at
        record = bytearray(FACE)
        struct.pack_into('<4HiiI4fI', record, 8, slot, 1, len(kerns) // 8, BLOCK_COUNT, 0, FIRST, len(rows), DENSITY / WIDTH, DENSITY / height, ascent, 1 - ascent, first)
        records += record
        parts = (
            name.encode('ascii', 'replace') + b'\0',
            struct.pack(f'<{BLOCK_COUNT}H', *lookup),
            struct.pack(f'<{empty + 1}H', *(before[c] for c in used), 0),
            struct.pack(f'<{empty + 1}Q', *(chunks[c] for c in used), 0),
            struct.pack('<2f', 1.0, PAD / DENSITY),
            bytes(listed),
            bytes(kerns),
        )
        for offset, data in zip(FACE_POINTERS, parts):
            if data:
                links.append(dict(sourceBlock=1, sourceOffset=number * FACE + offset, targetBlock=len(blocks), targetOffset=0))
                blocks.append(dict(flags=65, alignment=8, hex=data.hex()))
        first += len(rows)
    blocks[0]['hex'], blocks[1]['hex'] = header.hex(), records.hex()
    return dict(version=7, blocks=blocks, relocations=links), height, bytes(texels)


def free_slots(count, packages):
    """The first places in the font table of the game that none of these packages fills."""
    from rui_fonts import face_ids

    used = set()
    for path in packages:
        with open_native_package(Path(path), rut_paths.ROOT / 'build/resource_universal.exe') as (package, _):
            used |= face_ids(package)
    free = [slot for slot in range(SLOTS) if slot not in used]
    if count > len(free):
        raise ValueError(f'The font table of the game has {len(free)} free places, and {count} fonts need one')
    return free[:count]


@rut_job_log.tracked('fonts', name=3)
def build_fonts(fonts, target, work, name):
    """Write 1 pak. fonts: [(name, path of the font file, place in the font table)], target: the ui package of the game."""
    with open_native_package(Path(target), rut_paths.ROOT / 'build/resource_universal.exe') as (package, _):
        breaks, classes = line_breaks(package)
    rows = []
    for title, path, slot in fonts:
        with Face(Path(path).read_bytes()) as face:
            # VGUI adds up the widths of the characters and ignores the kerning of the font, so this font has none.
            rows.append((title, slot, face.ascent / face.cell, face_glyphs(face), {}))
    native, height, texels = native_fonts(rows, breaks, classes)
    work = Path(work)
    atlas = work / 'texture/fonts' / f'{name}.dds'
    atlas.parent.mkdir(parents=True, exist_ok=True)
    start = struct.pack('<4s7I44x', b'DDS ', 124, 0x100F, height, WIDTH, WIDTH, 0, 1) + struct.pack('<2I4s5I5I', 32, 4, b'DX10', *(0,) * 5, 0x1000, *(0,) * 4)
    atlas.write_bytes(start + struct.pack('<5I', R8, 3, 0, 1, 0) + texels)
    (work / 'faces.font.json').write_text(json.dumps(native), encoding='utf-8')
    asset = dict(_type='font', _path=f'font/{name}.rpak', nativeData='faces.font.json', atlas=f'texture/fonts/{name}.rpak')
    plan = dict(name=name, version=8, keepDevOnly=True, assetsDir=str(work), outputDir=str(work / 'paks'), files=[asset])
    (work / 'build.json').write_text(json.dumps(plan, indent=1), encoding='utf-8')
    result = subprocess.run([PACKER, work / 'build.json'], capture_output=True, text=True, errors='replace')
    pak = work / 'paks' / f'{name}.rpak'
    if result.returncode or not pak.is_file():
        raise ValueError('Could not pack the fonts: ' + (result.stdout + result.stderr)[-2000:])
    return pak
