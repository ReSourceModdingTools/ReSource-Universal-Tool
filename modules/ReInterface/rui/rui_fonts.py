"""Makes a pak with the font faces of the source game that the target game does not have.

Both games keep fonts in 1 asset: a 40 byte header, faces of 96 bytes that point into other pages, and an atlas texture.
"""

import json
import shutil
import struct
import subprocess

from rui_unpack import open_native_package

import rut_paths

HEADER, FACE = 40, 96
FACE_ID = 8
FACE_POINTERS = (0, 48, 56, 64, 72, 80, 88)
ATLAS_GUID = 32
GLYPHS, FIRST_BOX = 24, 44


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


def font_data(package, used):
    """(native data of the faces that are not in used, GUID of their atlas), or None when there are none."""
    ((header, faces, count),) = font_faces(package)
    chosen = [i for i in range(count) if package.read('H', faces + i * FACE + FACE_ID)[0] not in used]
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
        boxes += struct.unpack_from('<I', rows, index * FACE + GLYPHS)[0]
        for offset in FACE_POINTERS:
            link(1, index * FACE + offset, faces + source * FACE + offset)
            rows[index * FACE + offset : index * FACE + offset + 8] = bytes(8)
    blocks[1]['hex'] = rows.hex()
    return dict(version=7, blocks=blocks, relocations=links), package.read('Q', header + ATLAS_GUID)[0]


def build_fonts(tools, source, targets, work, name):
    """The pak, or None when the target game has every face."""
    decoder, used = rut_paths.ROOT / 'build/resource_universal.exe', set()
    for path in targets:
        with open_native_package(path, decoder) as (package, _):
            used |= face_ids(package)
    with open_native_package(source, decoder) as (package, _):
        found = font_data(package, used)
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
