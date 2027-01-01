"""Bounded read-only RPAK7/8 metadata view, derived from credited RSX layouts.

Original analysis helper; only uncompressed/unpatched packages, no pointer fixups.
Credit r-ex/RSX contributors and template authors r-ex/rexx and rika separately.
"""

from pathlib import Path
import json
import mmap
import sys
import struct
import rut_scratch

ENCODED = 1 << 8 | 1 << 9 | 1 << 15  # the 3 compressions that the header of a pak can name


class RpakView:
    def __init__(self, path):
        self.path = Path(path)
        self.file = self.path.open('rb')
        try:
            self.data = mmap.mmap(self.file.fileno(), 0, access=mmap.ACCESS_READ)
        except BaseException:
            self.file.close()
            raise
        try:
            self._parse()
        except BaseException:
            self.close()
            raise

    def _parse(self):
        self.version, flags = self.read('HH', 4)
        # Bits 0 and 1 name a program module that comes with the pak; its content is read the same way.
        assert self.data[:4] == b'RPak' and self.version in (7, 8) and not flags & ENCODED
        assert self.read('Q', 24)[0] == self.read('Q', 48 if self.version == 8 else 40)[0] == len(self.data)
        if self.version == 8:
            normal, optional, segments, page_count, patches = self.read('5H', 72)
            header_size, self.stride, meta = 128, 80, 84
        else:
            normal, segments, page_count, patches = self.read('4H', 56)
            optional = 0
            header_size, self.stride, meta = 88, 72, 64
        assert patches == 0
        pointers, count, guids, deps, external, extbytes = self.read('6I', meta)
        page_table = header_size + normal + optional + segments * 16
        asset_table = page_table + page_count * 12 + pointers * 8
        cursor = asset_table + count * self.stride + guids * 8 + deps * 4 + external * 4 + extbytes
        cursor += sum(self.read('2I', 116)) if self.version == 8 else 0
        self.pages = []
        for i in range(page_count):
            segment, alignment, size = self.read('3I', page_table + i * 12)
            assert segment < segments and cursor + size <= len(self.data)
            self.pages.append((cursor, size))
            cursor += size
        assert cursor == len(self.data)
        self.assets = {}
        for i in range(count):
            at = asset_table + i * self.stride
            guid = self.read('Q', at)[0]
            assert guid not in self.assets
            self.assets[guid] = dict(
                entry=at,
                guid=f'{guid:016X}',
                type=self.data[at + self.stride - 4 : at + self.stride].decode('ascii'),
                version=(
                    self.read('I', at + self.stride - 8)[0] if self.version == 7 else self.data[at + self.stride - 8]
                ),
                header_size=self.read('I', at + self.stride - 12)[0],
            )

    def read(self, fmt, at):
        assert 0 <= at <= len(self.data) - struct.calcsize('<' + fmt)
        return struct.unpack_from('<' + fmt, self.data, at)

    def resolve(self, pointer_at, length=1):
        page, off = self.read('iI', pointer_at)
        assert 0 <= page < len(self.pages)
        begin, size = self.pages[page]
        assert off + length <= size
        return begin + off, begin + size

    def asset_header(self, asset):
        return self.resolve(asset['entry'] + 16, asset['header_size'])[0]

    def string(self, pointer_at):
        if self.read('Q', pointer_at)[0] == 0:
            return None
        at, end = self.resolve(pointer_at)
        nul = self.data.find(b'\0', at, end)
        assert nul >= at
        return self.data[at:nul].decode('utf-8')

    def close(self):
        self.data.close()
        self.file.close()


def model_depth_graph(path, destination=None):
    """Check isolated S3 model RPaks. Rebuild only missing, unambiguous opaque links."""
    if not __debug__:
        raise RuntimeError('RpakView requires bounds assertions')
    view = RpakView(path)
    try:
        return _model_depth_graph(view, destination)
    finally:
        view.close()


def _model_depth_graph(view, destination):
    rows = list(view.assets.values())
    if not any(a['type'] == 'mdl_' for a in rows):
        return {'models': 0, 'materials': 0, 'repairs': []}
    if view.version != 8 or any(view.read('2I', 100)) or any(view.read('2I', 116)):
        raise ValueError('Model repair requires a normalized local S3 RPak')
    table = rows[0]['entry']
    refs = table + 80 * len(rows)
    ng, nr = view.read('2I', 92)
    reverse = refs + ng * 8
    payload = reverse + nr * 4
    indices = {int(a['guid'], 16): i for i, a in enumerate(rows)}
    links, users = [], [set() for _ in rows]
    models, materials = set(), set()
    for i, a in enumerate(rows):
        start, count = view.read('I', a['entry'] + 56)[0], view.read('I', a['entry'] + 64)[0]
        if start + count > ng:
            raise ValueError('GUID-use range outside table')
        group = []
        for j in range(start, start + count):
            descriptor = refs + j * 8
            offset = view.resolve(descriptor, 8)[0]
            target = view.read('Q', offset)[0]
            group.append(view.read('2I', descriptor))
            if not target:
                continue
            if target not in indices:
                raise ValueError('Isolated package has an external provider')
            provider = indices[target]
            if provider != i:
                users[provider].add(i)
            if a['type'] == 'mdl_' and rows[provider]['type'] == 'matl':
                models.add(i)
                materials.add(provider)
        links.append(group)

    def providers():
        result = [set() for _ in rows]
        for provider, consumers in enumerate(users):
            for consumer in consumers:
                result[consumer].add(provider)
        return result

    initial = providers()
    for i, a in enumerate(rows):
        pending, start, _, count = view.read('H3I', a['entry'] + 50)
        if (
            start + count > nr
            or count != len(users[i])
            or pending != len(initial[i]) + 1
            or set(view.read(f'{count}I', reverse + 4 * start)) != users[i]
        ):
            raise ValueError(f'Invalid model dependency graph at {a["guid"]}')

    def material(i):
        a = rows[i]
        if (a['type'], a['version'], a['header_size']) != ('matl', 15, 256):
            raise ValueError('Expected S3 MATL15')
        return view.asset_header(a)

    def state(h):
        # Both render states, glue flags, features and vertex family must agree.
        return view.data[h + 128 : h + 240], view.data[h + 242]

    def safe_pass(guid, family):
        h = material(indices[guid])
        if view.data[h + 242] != family or any(view.read('5Q', h + 48)):
            return False
        begin, end = view.read('2Q', h + 96)
        if begin == end:
            return True
        if begin >> 32 > end >> 32 or (begin & 0xFFFFFFFF) != (end & 0xFFFFFFFF):
            return False
        size = (end >> 32) - (begin >> 32)
        start = view.resolve(h + 96, size)[0]
        return not any(view.data[start : start + size])

    candidates, missing = {}, []
    for i in sorted(materials):
        h = material(i)
        (flags,) = view.read('I', h + 136)
        if flags & 15:
            continue
        passes = view.read('4Q', h + 48)
        if not all(passes):
            missing.append((i, h, passes))
        elif all(g in indices and safe_pass(g, state(h)[1]) for g in passes):
            candidates.setdefault(state(h), set()).add(passes)
    result = dict(models=len(models), materials=len(materials), repairs=[])
    changes = {}
    stream_path = view.path.with_suffix('.starpak')
    swaps = card_shaders(view.path) if stream_path.is_file() else {}
    if swaps:
        # Only simplify when every consuming model has constant opaque vertex alpha.
        valid = {}

        def saturated(index):
            if index not in valid:
                off = view.read('Q', rows[index]['entry'] + 32)[0]
                valid[index] = not off % 4096 and full_alpha(stream, off)
            return valid[index]

        with stream_path.open('rb') as stream:
            for i, a in enumerate(rows):
                if a['type'] != 'matl':
                    continue
                h = material(i)
                old = view.read('Q', h + 88)[0]
                if old not in swaps or indices[old] not in initial[i]:
                    continue
                todo = list(users[i])
                seen = set()
                consumers = set()
                while todo:
                    owner = todo.pop()
                    if owner in seen:
                        continue
                    seen.add(owner)
                    if owner in models:
                        consumers.add(owner)
                    elif rows[owner]['type'] == 'matl':
                        todo.extend(users[owner])
                    else:
                        consumers.clear()
                        break
                if not consumers or not all(saturated(m) for m in consumers):
                    continue
                new = swaps[old]
                users[indices[old]].remove(i)
                users[indices[new]].add(i)
                changes[h + 88] = new
                result['repairs'].append(dict(material=a['guid'], depth_shader=f'{new:016X}'))
    if not missing and not changes:
        return result
    for i, h, passes in missing:
        choices = [p for p in candidates.get(state(h), ()) if all(not old or old == new for old, new in zip(passes, p))]
        if len(choices) != 1:
            # Never guess a depth graph: keep the authored null passes and report the material.
            result.setdefault('unresolved', []).append(dict(material=rows[i]['guid'], candidates=len(choices)))
            if destination is not None:
                print(
                    f'[RUT] warning: {view.path.name}: material {rows[i]["guid"]} keeps null depth passes '
                    f'({len(choices)} matching depth graphs)',
                    file=sys.stderr,
                    flush=True,
                )
            continue
        page, off = view.read('2I', rows[i]['entry'] + 16)
        for k, guid in enumerate(choices[0]):
            if passes[k]:
                continue
            location = (page, off + 48 + 8 * k)
            if location not in links[i]:
                links[i].append(location)
            changes[h + 48 + 8 * k] = guid
            users[indices[guid]].add(i)
        result['repairs'].append(dict(material=rows[i]['guid'], passes=[f'{g:016X}' for g in choices[0]]))
    if destination is None or not changes:
        return result
    graph = providers()
    pending = list(map(len, graph))
    ready = [i for i, n in enumerate(pending) if not n]
    for provider in ready:
        for i in users[provider]:
            pending[i] -= 1
            if not pending[i]:
                ready.append(i)
    if len(ready) != len(rows):
        raise ValueError('Depth references would introduce a dependency cycle')
    header = bytearray(view.data[:refs])
    descriptors, dependents = bytearray(), bytearray()
    for i, a in enumerate(rows):
        struct.pack_into(
            '<H4I',
            header,
            a['entry'] + 50,
            1 + len(graph[i]),
            len(dependents) // 4,
            len(descriptors) // 8,
            len(users[i]),
            len(links[i]),
        )
        for pair in links[i]:
            descriptors.extend(struct.pack('<II', *pair))
        for index in sorted(users[i]):
            dependents.extend(struct.pack('<I', index))
    struct.pack_into('<2I', header, 92, len(descriptors) // 8, len(dependents) // 4)
    size = len(header) + len(descriptors) + len(dependents) + len(view.data) - payload
    for at in (24, 48):
        struct.pack_into('<Q', header, at, size)
    with Path(destination).open('xb') as output:
        output.write(header)
        output.write(descriptors)
        output.write(dependents)
        cursor = payload
        for offset, guid in sorted(changes.items()):
            if offset < cursor:
                raise ValueError('Overlapping depth field')
            output.write(memoryview(view.data)[cursor:offset])
            output.write(struct.pack('<Q', guid))
            cursor = offset + 8
        output.write(memoryview(view.data)[cursor:])
    return result


def full_alpha(stream, offset):
    stream.seek(offset)
    header = stream.read(160)
    if header[:4] != b'0tVG':
        return False
    _, _, _, size, *pairs = struct.unpack('<4s3I18Q', header)
    meshes, count = pairs[2:4]
    vertex, extent = pairs[6:8]
    if meshes + 72 * count > size or vertex + extent > size or not count:
        return False
    for j in range(count):
        stream.seek(offset + meshes + j * 72)
        flags, start, stride, n = struct.unpack('<Q3i', stream.read(20))
        if not flags & 16:
            continue
        color = (8 if flags & 3 == 2 else 12) + (12 if flags & 0xF00 == 0x900 else 4)
        if (
            stride != color + 4 + 8 + (8 if flags & 0x200000000 else 0)
            or start < 0
            or n < 0
            or start + n * stride > extent
        ):
            return False
        stream.seek(offset + vertex + start)
        data = stream.read(n * stride)
        if len(data) != n * stride or data[color + 3 :: stride] != b'\xff' * n:
            return False
    return True


def card_shaders(path):
    directory = path.parents[2]
    for marker in directory.glob('asset-isolation*.json'):
        proof = json.loads(marker.read_bytes())
        if not any(row['path'] == path.name for row in proof.get('files', ())):
            continue
        shaders = {
            Path(row['source_name']).stem.casefold(): int(row['private_guid'], 16)
            for row in proof.get('identities', ())
            if row.get('type') == 'shds'
        }
        if not shaders:
            continue
        prototype = str(Path(__file__).parent / 'converter-prototype')
        sys.path.insert(0, prototype)
        try:
            from import_cut_color_skn import write_float_cut_wrapper

            with rut_scratch.TemporaryDirectory() as tmp:
                result = {}
                for vsm in (False, True):
                    pair = [
                        shaders.get(
                            write_float_cut_wrapper(
                                Path(tmp), masked=False, vsm=vsm, vertex_alpha=value
                            ).stem.casefold()
                        )
                        for value in (True, False)
                    ]
                    if all(pair) and pair[0] != pair[1]:
                        result[pair[0]] = pair[1]
                return result
        finally:
            sys.path.remove(prototype)
    return {}
