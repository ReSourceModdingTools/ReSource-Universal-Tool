"""Join native v39 RUI packages into 1 without changing the identity or layout of a widget."""

from hashlib import sha256
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)
import rut_pack_time  # noqa: E402

from rui_unpack import RpakView  # noqa: E402


def consolidate_packages(inputs, output, *, with_module=True):
    pages, relocations, entries, sources = [], [], [], []
    identities = set()
    for path in map(Path, inputs):
        pak = RpakView(path.read_bytes())
        normal, optional, segments, count, patches = pak.read('5H', 72)
        pointers, assets, guids, relations, external, external_bytes = pak.read('6I', 84)
        if any((normal, optional, patches, guids, relations, external, external_bytes, *pak.read('2I', 116))):
            raise ValueError(f'Package has external/dependency metadata: {path}')
        base = len(pages)
        local_pages = [bytearray(pak.data[start : start + size]) for start, size in pak.pages]
        table = 128 + segments * 16 + count * 12
        for i in range(pointers):
            page, offset = pak.read('II', table + 8 * i)
            target, target_offset = struct.unpack_from('<II', local_pages[page], offset)
            if target >= count:
                raise ValueError(f'Relocation references external page: {path}')
            struct.pack_into('<II', local_pages[page], offset, base + target, target_offset)
            relocations.append((base + page, offset))
        for guid, asset in pak.assets.items():
            if guid in identities or asset['type'] != 'ui\0\0' or asset['version'] != 39:
                raise ValueError(f'Duplicate or unsupported RUI asset: {path}')
            identities.add(guid)
            entry = bytearray(pak.data[asset['entry'] : asset['entry'] + 80])
            page, offset = struct.unpack_from('<II', entry, 16)
            if struct.unpack_from('<iiqq', entry, 24) != (-1, 0, -1, -1):
                raise ValueError(f'CPU/stream payload is outside the RUI profile: {path}')
            if struct.unpack_from('<HIIIH', entry, 50) != (1, 0, 0, 0, 0):
                raise ValueError(f'Asset dependencies are outside the RUI profile: {path}')
            struct.pack_into('<II', entry, 16, base + page, offset)
            struct.pack_into('<H', entry, 48, base + count)
            entries.append((guid, bytes(entry)))
        pages.extend(zip(pak.page_descriptors, local_pages))
        sources.append(str(path.resolve()))
    if len(pages) > 65535:
        raise ValueError('Consolidated page count exceeds native field width.')
    segment_map, page_headers = {}, bytearray()
    for descriptor, data in pages:
        key = descriptor['segment_flags'], descriptor['segment_alignment']
        index, capacity = segment_map.setdefault(key, (len(segment_map), 0))
        alignment = descriptor['page_alignment']
        capacity = (capacity + alignment - 1) & -alignment
        segment_map[key] = index, capacity + len(data)
        page_headers.extend(struct.pack('<III', index, alignment, len(data)))
    body = b''.join(
        (
            b''.join(struct.pack('<IIQ', *key, capacity) for key, (_, capacity) in segment_map.items()),
            bytes(page_headers),
            b''.join(struct.pack('<II', *item) for item in sorted(relocations)),
            b''.join(entry for _, entry in entries),
            *(bytes(data) for _, data in pages),
        )
    )
    header = bytearray(128)
    struct.pack_into('<4sHH', header, 0, b'RPak', 8, int(with_module))
    rut_pack_time.renew(header)
    struct.pack_into('<Q', header, 16, int.from_bytes(sha256(body).digest()[:8], 'little'))
    for at in (24, 48):
        struct.pack_into('<Q', header, at, 128 + len(body))
    struct.pack_into('<HH', header, 76, len(segment_map), len(pages))
    struct.pack_into('<II', header, 84, len(relocations), len(entries))
    output = Path(output)
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(header + body)
    return dict(output=str(output.resolve()), assets=len(entries), sources=sources)
