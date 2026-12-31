"""Models of a Season 3 RPAK whose resident vertex data the game reads past the memory of the package.

The same rule as formats/rpak_resident_models.cpp, which has the reason and the repair (model-pak-check --repair).
"""

import mmap
import struct
from pathlib import Path

HEADER, SLAB, PAGE, POINTER, ASSET = 128, 16, 12, 8, 80
SLAB_TYPE = 3  # slabs of 1 type share 1 allocation; type 0 holds the headers


def _aligned(value, alignment):
    return (value + alignment - 1) & -alignment


def models_past_memory(path):
    """[(model, bytes past the end)] of an unpacked RPAK v8; None for a package this does not read."""
    with Path(path).open('rb') as file:
        if file.seek(0, 2) < HEADER:
            return None
        with mmap.mmap(file.fileno(), 0, access=mmap.ACCESS_READ) as data:
            try:
                return _past_memory(data)
            except (struct.error, IndexError, UnicodeDecodeError) as problem:
                raise ValueError(f'The package is damaged: {Path(path).name}') from problem


def _past_memory(data):
    read = lambda layout, at: struct.unpack_from('<' + layout, data, at)  # noqa: E731
    stored, size = read('Q', 24)[0], read('Q', 48)[0]
    streams, optional, slabs, pages, patch = read('5H', 72)
    pointers, assets = read('II', 84)
    if data[:4] != b'RPak' or read('H', 4)[0] != 8 or stored != size or size != len(data) or patch:
        return None
    at = HEADER + streams + optional
    slab_rows = [read('IIQ', at + SLAB * i) for i in range(slabs)]
    at += SLAB * slabs
    page_rows = [read('III', at + PAGE * i) for i in range(pages)]
    at += PAGE * pages + POINTER * pointers
    start, end = [0] * pages, size
    for i in reversed(range(pages)):
        end -= page_rows[i][2]
        start[i] = end
    # As the loader does it: slabs of a type in turn, pages in turn in their slab.
    reserved, free = [0] * (SLAB_TYPE + 1), [0] * slabs
    for i, (flags, alignment, length) in enumerate(slab_rows):
        if kind := flags & SLAB_TYPE:
            free[i] = _aligned(reserved[kind], alignment)
            reserved[kind] = free[i] + length
    place = []
    for slab, alignment, length in page_rows:
        place.append(_aligned(free[slab], alignment))
        free[slab] = place[-1] + length
    out = []
    rows = struct.iter_unpack('<72xB3x4s', data[at : at + ASSET * assets])
    for row in (at + ASSET * i for i, kind in enumerate(rows) if kind == (10, b'mdl_')):
        page, offset = read('II', row + 16)
        header = start[page] + offset
        page, offset = read('II', header + 0x30)
        length = read('I', header + 0x48)[0]
        if (page, offset) == (0, 0) or not length:
            continue
        kind = slab_rows[page_rows[page][0]][0] & SLAB_TYPE
        past = place[page] + offset + length - reserved[kind]
        if kind and past > 0:
            page, offset = read('II', header + 0x10)
            name = start[page] + offset
            out.append((data[name : data.find(b'\0', name)].decode('utf-8'), past))
    return out
