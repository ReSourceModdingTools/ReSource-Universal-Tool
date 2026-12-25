"""Makes a pak with the font faces of the source game that the target game does not have.

Both games keep fonts in 1 asset: a 40 byte header, faces of 96 bytes that point into other pages, and an atlas texture.
"""

import json
import shutil
import struct
import subprocess

from rui_unpack import open_native_package

import rut_paths
import rut_job_log

HEADER, FACE = 40, 96
FACE_ID = 8
FACE_POINTERS = (0, 48, 56, 64, 72, 80, 88)
ATLAS_GUID = 32
GLYPHS, FIRST_BOX = 24, 44
BLOCKS, FIRST_CHARACTER, BLOCK_LIST, GLYPHS_BEFORE, CHARACTER_BITS, GLYPH_LIST = 14, 20, 48, 56, 64, 80
BLOCK, GLYPH = 64, 32  # characters of a block, bytes of a glyph
SLOTS = 32  # the font table of the game (r5apex 14c05f2d0)


def font_faces(package):
    """[(header, faces, count)] of the font assets in an open package."""
    out = []
    for asset in package.assets.values():
        if asset['type'] != 'font':
            continue
        if asset['version'] != 7 or asset['header_size'] != HEADER:
            raise ValueError('This font format is not supported')
        header = package.asset_header(asset)
        count = package.read('H', header)[0]
        out.append((header, package.resolve(header + 16, count * FACE)[0] if count else 0, count))
    return out


def face_ids(package):
    return {package.read('H', faces + i * FACE + FACE_ID)[0] for _, faces, count in font_faces(package) for i in range(count)}


def advances(package, face):
    """{character: its width in em} of the face at this place. No 2 fonts have the same widths for all their characters."""
    at = lambda offset: package.resolve(face + offset, 1)[0]  # noqa: E731
    blocks, before, bits, glyphs = at(BLOCK_LIST), at(GLYPHS_BEFORE), at(CHARACTER_BITS), at(GLYPH_LIST)
    (first,), out = package.read('I', face + FIRST_CHARACTER), {}
    for block in range(package.read('H', face + BLOCKS)[0]):
        (row,) = package.read('H', blocks + 2 * block)
        (used,), (glyph,) = package.read('Q', bits + 8 * row), package.read('H', before + 2 * row)
        while used:
            (width,) = package.read('f', glyphs + GLYPH * glyph)
            out[first + block * BLOCK + (used & -used).bit_length() - 1] = width
            used, glyph = used & used - 1, glyph + 1
    return out


def all_advances(path):
    """{face id: advances()} of a package."""
    with open_native_package(path, rut_paths.ROOT / 'build/resource_universal.exe') as (package, _):
        places = [faces + i * FACE for _, faces, count in font_faces(package) for i in range(count)]
        return {package.read('H', at + FACE_ID)[0]: advances(package, at) for at in places}


def face_slots(source, targets):
    """{face id of the source game: its place in the target game}.

    A face keeps its id when the target game has no font there, or the same one. When it has another font there, the face gets a
    place that neither game uses, the lowest one first, so every package that is converted gives it the same place."""
    source, there = all_advances(source), {}
    for path in targets:
        for face, widths in all_advances(path).items():
            there.setdefault(face, widths)
    free = (slot for slot in range(SLOTS) if slot not in there and slot not in source)
    slots = {}
    for face, widths in sorted(source.items()):
        place = face if face not in there or same_font(widths, there[face]) else next(free, None)
        if place is None:
            raise ValueError(f'The target game has no free place for font {face}')
        slots[face] = place
    return slots


def same_font(source, target):
    """The target has every character of the source as wide."""
    return all(character in target and abs(width - target[character]) < 1e-4 for character, width in source.items())


def font_data(package, used, slots=None):
    """(native data of the faces whose place is not in used, GUID of their atlas), or None when there are none."""
    ((header, faces, count),) = font_faces(package)
    place = [(slots or {}).get(face, face) for i in range(count) for face in package.read('H', faces + i * FACE + FACE_ID)]
    chosen = [i for i in range(count) if place[i] not in used]
    if not chosen:
        return None
    data, start = package.data, bytearray(package.data[header : header + HEADER])
    struct.pack_into('<H', start, 0, len(chosen))
    start[16:] = bytes(HEADER - 16)
    rows = bytearray().join(data[faces + i * FACE : faces + (i + 1) * FACE] for i in chosen)
    blocks = [dict(flags=64, alignment=8, hex=start.hex()), dict(flags=65, alignment=8, hex='')]
    links, copied = [dict(sourceBlock=0, sourceOffset=16, targetBlock=1, targetOffset=0)], {}

    def link(block, offset, field):
        page, target = package.read('II', field)
        if not page and not target:
            return
        if page not in copied:
            at, size = package.pages[page]
            row = package.page_descriptors[page]
            copied[page] = len(blocks)
            blocks.append(dict(flags=row['segment_flags'] & ~128, alignment=row['page_alignment'], hex=data[at : at + size].hex()))
        links.append(dict(sourceBlock=block, sourceOffset=offset, targetBlock=copied[page], targetOffset=target))

    link(0, 24, header + 24)
    boxes = 0
    for index, source in enumerate(chosen):
        # The game makes 1 buffer for the glyph boxes of an asset, as long as its faces have glyphs together.
        # A face that keeps its place behind the faces that stay out would read past the end, and draw nothing.
        struct.pack_into('<I', rows, index * FACE + FIRST_BOX, boxes)
        struct.pack_into('<H', rows, index * FACE + FACE_ID, place[source])
        boxes += struct.unpack_from('<I', rows, index * FACE + GLYPHS)[0]
        for offset in FACE_POINTERS:
            link(1, index * FACE + offset, faces + source * FACE + offset)
            rows[index * FACE + offset : index * FACE + offset + 8] = bytes(8)
    blocks[1]['hex'] = rows.hex()
    return dict(version=7, blocks=blocks, relocations=links), package.read('Q', header + ATLAS_GUID)[0]


@rut_job_log.tracked('fonts', name=4)
def build_fonts(tools, source, targets, work, name):
    """The pak with the fonts of the source game that the target game lacks, each at its face_slots() place, or None."""
    slots = face_slots(source, targets)
    decoder, used = rut_paths.ROOT / 'build/resource_universal.exe', set()
    for path in targets:
        with open_native_package(path, decoder) as (package, _):
            used |= face_ids(package)
    with open_native_package(source, decoder) as (package, _):
        found = font_data(package, used, slots)
    if not found:
        return None
    native, guid = found
    atlas = work / 'texture/fonts' / f'{name}.dds'
    atlas.parent.mkdir(parents=True, exist_ok=True)
    tools._json(['export', source, '--guid', hex(guid), '--dds', '--no-auto-dependencies', '--out', work / 'atlas'])
    (image,) = (work / 'atlas').rglob('*.dds')
    shutil.copyfile(image, atlas)
    (work / 'faces.font.json').write_text(json.dumps(native), encoding='utf-8')
    asset = dict(_type='font', _path=f'font/{name}.rpak', nativeData='faces.font.json', atlas=f'texture/fonts/{name}.rpak')
    plan = dict(name=name, version=8, keepDevOnly=True, assetsDir=str(work), outputDir=str(work / 'paks'), files=[asset])
    (work / 'build.json').write_text(json.dumps(plan, indent=1), encoding='utf-8')
    result = subprocess.run([PACKER, work / 'build.json'], capture_output=True, text=True, errors='replace')
    pak = work / 'paks' / f'{name}.rpak'
    if result.returncode or not pak.is_file():
        raise ValueError('Could not pack the fonts: ' + (result.stdout + result.stderr)[-2000:])
    return pak


PACKER = rut_paths.ROOT / 'modules/RePackage/repackage/bin/RePackage.exe'
