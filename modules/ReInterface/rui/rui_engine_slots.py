"""Engine slots a package fills and the slots its widgets read, taken from the package bytes.

The engine keeps one table of font descriptors, indexed by the engine font index each font
descriptor carries (32 entries). A text style of a
`ui` asset selects its face through that index. The text code reads the table entry without
a null check, so a widget whose face no loaded package fills faults.

Layouts: font v7 container and descriptor; `ui` 39 style record
and its font selector (rui.md 7, rui_retail_layout.py); text render job (rui_preview_live.py).
"""

import struct

from rui_unpack import extract_native, native_catalog, native_index, open_native_package

FONT_TYPE = 'font'
FONT_COUNT, FONT_DESCRIPTORS, FONT_HEADER_BYTES = 0, 16, 24  # u16, page pointer; bytes read
DESCRIPTOR_BYTES, DESCRIPTOR_NAME, DESCRIPTOR_INDEX = 96, 0, 8  # page pointer, u16
DESCRIPTOR_GLYPHS, DESCRIPTOR_FIRST_BOX = 24, 44  # u32
STYLE_BYTES, STYLE_FONT_SELECTOR = {39: 68}, {39: 44}  # per `ui` version; u16 offset into instance defaults
TEXT_JOB_TYPE, TEXT_JOB_BYTES, TEXT_JOB_STYLES = 0, 22, slice(6, 10)


def face_names(pak):
    """{engine font index: font name} for the fonts of an open package, also those that cannot draw."""
    return provided_fonts(pak, every=True)


def provided_fonts(pak, every=False):
    """{engine font index: font name} for every font of the package that can draw.

    The engine makes 1 buffer for the glyph boxes of a font asset, as long as all its fonts have glyphs together (r5apex
    1402f3460). It accepts a font whose boxes start behind that length, but the text shader then reads empty boxes.
    """
    out = {}
    for asset in pak.assets.values():
        if asset['type'].rstrip('\0') != FONT_TYPE or asset['header_size'] < FONT_HEADER_BYTES:
            continue
        header = pak.asset_header(asset)
        (count,) = pak.read('H', header + FONT_COUNT)
        if not count or not pak.read('Q', header + FONT_DESCRIPTORS)[0]:
            continue
        table, _ = pak.resolve(header + FONT_DESCRIPTORS, count * DESCRIPTOR_BYTES)
        fonts = [table + i * DESCRIPTOR_BYTES for i in range(count)]
        boxes = sum(pak.read('I', at + DESCRIPTOR_GLYPHS)[0] for at in fonts)
        for at in fonts:
            if pak.read('I', at + DESCRIPTOR_FIRST_BOX)[0] + pak.read('I', at + DESCRIPTOR_GLYPHS)[0] > boxes and not every:
                continue
            (index,) = pak.read('H', at + DESCRIPTOR_INDEX)
            try:
                name = pak.string(at + DESCRIPTOR_NAME) if pak.read('Q', at + DESCRIPTOR_NAME)[0] else ''
            except (ValueError, UnicodeDecodeError):
                name = ''
            out.setdefault(index, name)
    return out


def requested_faces(version, styles, defaults, defaults_bytes, jobs, records):
    """Engine font indices the text jobs of one widget select through their styles."""
    size, selector = STYLE_BYTES.get(version), STYLE_FONT_SELECTOR.get(version)
    if size is None:
        return None
    faces = set()
    limit = min(defaults_bytes, len(defaults))
    for record in records:
        start = record['offset']
        if record['type'] != TEXT_JOB_TYPE or record['size'] != TEXT_JOB_BYTES or not 0 <= start <= len(jobs) - TEXT_JOB_BYTES:
            continue
        for style in set(jobs[start:start + TEXT_JOB_BYTES][TEXT_JOB_STYLES]):
            at = style * size + selector
            if at + 2 <= len(styles):
                (offset,) = struct.unpack_from('<H', styles, at)
                if offset + 2 <= limit:
                    faces.add(struct.unpack_from('<H', defaults, offset)[0])
    return faces


def requested_fonts(pak):
    """({engine font index: [widget names]}, [widgets that could not be read])."""
    catalog = native_catalog(pak)
    index = native_index(pak, catalog) if catalog else None
    out, unread = {}, []
    for guid, name in catalog.items():
        try:
            sections, report = extract_native(pak, guid, catalog, index)
            faces = requested_faces(
                pak.assets[guid]['version'], sections.get('styles', b''), sections.get('defaults', b''),
                report['counts']['defaults_bytes'], sections.get('render_jobs', b''), report['render_jobs']['jobs'],
            )
        except (ValueError, KeyError, IndexError, struct.error):
            faces = None
        if faces is None:
            unread.append(name)
            continue
        for face in faces:
            out.setdefault(face, []).append(name)
    return out, unread


def package_slots(path, decoder=None):
    """Slot kinds of one package file: what it fills and what its widgets read."""
    with open_native_package(path, decoder) as (pak, _):
        requires, unread = requested_fonts(pak)
        return {'font': {'provides': provided_fonts(pak), 'requires': requires, 'unread': unread}}
