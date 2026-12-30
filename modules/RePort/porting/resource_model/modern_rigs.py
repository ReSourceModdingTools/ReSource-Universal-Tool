"""Original explicit modern rig readers; no upstream code or runtime tools.

Numeric layout facts come from the local format studies. Unknown nonempty
metadata is rejected instead of inheriting prior converters' omissions.
"""

from dataclasses import dataclass
import hashlib
import math
import struct

from .binary import Reader, Builder, FormatError
from .format_profiles import field_max as _field_max
from .rigs import parse_skeleton


def _profile(season):
    if type(season) is not int or not 7 <= season <= 28:
        raise FormatError('Modern rig input_season must be an integer from7 through28')
    return (
        '121'
        if season <= 12
        else (
            '13' if season == 13 else '14' if season == 14 else '16' if season <= 19 else '17' if season <= 25 else '19'
        )
    )


def _count(value, bound):
    """bound: the Reader holding the counted records (each record is at least 1 byte, so the
    count cannot exceed the input size) or an int that is a format field-width maximum."""
    limit = bound.size if hasattr(bound, 'size') else bound
    if type(value) is not int or not 0 <= value <= limit:
        raise FormatError('Modern rig count does not fit its input/format field')
    return value


def _offset(word):
    return (word // 2) * (32 if word & 1 else 2)


@dataclass
class ModernRig:
    normalized_s3: bytes
    bones: list
    name: bytes
    profile: str
    source_sha256: str
    nodes: list
    report: dict


class _Read:
    def __init__(self, data, profile):
        self.r = Reader(data)
        self.profile = profile
        self.compact = profile in ('16', '17', '19')
        self.header_size = {'121': 520, '13': 536, '14': 544, '16': 224, '17': 228, '19': 228}[profile]
        self.r.range(0, self.header_size)
        self.used = bytearray(self.header_size)
        self.string_bytes = 0

    def field(self, offset, fmt):
        size = struct.calcsize('<' + fmt)
        self.used[offset : offset + size] = bytes([1]) * size
        return self.r.unpack('<' + fmt, offset)[0]

    def mark(self, offset, size):
        self.used[offset : offset + size] = bytes([1]) * size

    def reference(self, offset):
        word = self.field(offset, 'H' if self.compact else 'i')
        return _offset(word) if self.compact else word

    def string(self, offset):
        value = self.r.cstring(offset)
        self.string_bytes += len(value.encode('utf8')) + 1
        if self.string_bytes > 16 * 1024 * 1024:
            raise FormatError('Modern rig repeated-string resource budget exceeded')
        return value

    def relative_string(self, base, field, compact=None):
        compact = self.compact if compact is None else compact
        delta = self.r.u16(base + field) if compact else self.r.i32(base + field)
        return self.string(base + (_offset(delta) if compact else delta)) if delta else ''

    def floats(self, offset, count):
        values = self.r.unpack('<' + 'f' * count, offset)
        if not all(math.isfinite(value) for value in values):
            raise FormatError('Nonfinite modern rig transform/metadata', offset=offset)
        return values

    def finish_header(self):
        for offset, (value, used) in enumerate(zip(self.r.data[: self.header_size], self.used)):
            if value and not used:
                raise FormatError('Unsupported nonempty modern rig header field', offset=offset)


def _groups(profile):
    if profile in ('121', '13', '14'):
        d = 8 if profile == '14' else 0
        return {
            'hitboxes': (176, 180),
            'attachments': (244 + d, 248 + d),
            'nodes': (252 + d, 260 + d),
            'chains': (272 + d, 276 + d),
            'poses': (288 + d, 292 + d),
            'autoplay': (308 + d, 312 + d),
            'includes': (324 + d, 328 + d),
            'source_transforms': (
                408 + (4 if profile == '13' else 12 if profile == '14' else 0),
                412 + (4 if profile == '13' else 12 if profile == '14' else 0),
            ),
        }
    return {
        'hitboxes': (54, 52),
        'attachments': (131, 132),
        'nodes': (134, 136),
        'chains': (140, 142),
        'poses': (162, 164),
        'source_transforms': (196, 198),
    }


def _pair(reader, pair, name):
    count_offset, table_offset = pair
    fmt = 'B' if reader.compact and name in ('hitboxes', 'attachments') else 'H' if reader.compact else 'i'
    count = _count(reader.field(count_offset, fmt), reader.r)
    table = reader.reference(table_offset)
    if count and not table:
        raise FormatError('Modern rig table is missing: ' + name, offset=table_offset)
    return count, table


def _string(writer, base, field, value):
    writer.pack(base + field, 'i', writer.string(value, base=base) if value else 0)


def _read_bones(reader, writer):
    r = reader.r
    count = _count(reader.field(116, 'H') if reader.compact else reader.field(160, 'i'), r)
    headers = reader.reference(118 if reader.compact else 164)
    body = reader.reference(120) if reader.compact else headers
    linear = reader.reference(202) if reader.profile == '19' else 0
    lookup = reader.reference(174 if reader.compact else 344 if reader.profile == '14' else 336)
    r.range(headers, count * (12 if reader.compact else 180))
    r.range(body, count * (16 if reader.profile == '19' else 128 if reader.compact else 180))
    if reader.profile == '19':
        if not linear or r.u16(linear) != count:
            raise FormatError('Modern19 linear bone count differs from header')
        r.range(linear, 18)
        streams = [linear + _offset(r.u16(linear + 2 * i)) for i in range(1, 9)]
        for at, size in zip(streams, (2, 2, 12, 16, 12, 48, 16, 12)):
            r.range(at, count * size)
    records = writer.reserve(count * 184)
    writer.pack(160, 'ii', count, records if count else 0)
    parents = []
    for bone in range(count):
        h = headers + bone * (12 if reader.compact else 180)
        p = body + bone * (16 if reader.profile == '19' else 128 if reader.compact else 180)
        out = records + bone * 184
        if not reader.compact:
            writer.data[out : out + 176] = r.slice(h, 176)
            if any(value != -1 for value in r.unpack('<6i', h + 8)):
                raise FormatError(
                    'Modern rig bone controller references need a verified controller table', offset=h + 8
                )
            if any(r.slice(h + 177, 3)) or r.u8(h + 176):
                raise FormatError('Modern rig bone collision/reserved data requires a binding policy', offset=h + 176)
            parent = r.i32(h + 4)
            procedure = r.i32(h + 152) or r.i32(h + 156)
            name = reader.relative_string(h, 0, False)
            surface = reader.relative_string(h, 164, False)
            surface_cache = r.i32(h + 172)
        else:
            if r.u8(h + 4):
                raise FormatError('Unknown compact bone metadata', offset=h + 4)
            writer.pack(out + 168, 'i', r.i32(h))
            writer.pack(out + 160, 'i', r.u16(h + 8))
            name = reader.relative_string(h, 10)
            surface = reader.relative_string(h, 6)
            surface_cache = r.u8(h + 5)
            writer.pack(out + 8, '6i', *([-1] * 6))
            if reader.profile == '19':
                flags, parent, pos, quat, rot, matrix, alignment, scale = streams
                writer.pack(out + 148, 'i', r.u16(flags + bone * 2))
                parent = r.i16(parent + bone * 2)
                for target, source, size in (
                    (32, pos + bone * 12, 12),
                    (44, quat + bone * 16, 16),
                    (60, rot + bone * 12, 12),
                    (72, scale + bone * 12, 12),
                    (84, matrix + bone * 48, 48),
                    (132, alignment + bone * 16, 16),
                ):
                    writer.data[out + target : out + target + size] = r.slice(source, size)
                if r.i16(p) != parent or r.u32(p + 4) != r.u16(flags + bone * 2):
                    raise FormatError('Modern19 linear/split bone parent or flags disagree', offset=p)
                if r.u16(p + 2) or r.i32(p + 12) or r.u8(p + 8):
                    raise FormatError('Unknown modern19 bone collision/reserved data', offset=p + 2)
                procedure = r.u8(p + 9) or r.u16(p + 10)
            else:
                writer.data[out + 32 : out + 44] = r.slice(p + 64, 12)
                writer.data[out + 44 : out + 60] = r.slice(p + 76, 16)
                writer.data[out + 60 : out + 72] = r.slice(p + 92, 12)
                writer.data[out + 72 : out + 84] = r.slice(p + 104, 12)
                writer.data[out + 84 : out + 132] = r.slice(p, 48)
                writer.data[out + 132 : out + 148] = r.slice(p + 48, 16)
                parent = r.i16(p + 116)
                writer.pack(out + 148, 'i', r.i32(p + 120))
                if r.u16(p + 118) or r.u8(p + 124):
                    raise FormatError('Unknown compact bone collision/reserved data', offset=p + 118)
                procedure = r.u8(p + 125) or r.u16(p + 126)
            writer.pack(out + 4, 'i', parent)
        flags = struct.unpack_from('<i', writer.data, out + 148)[0]
        if procedure or flags & 4:
            raise FormatError('Modern procedural bone payload needs an explicit verified relocation policy', offset=p)
        if surface_cache and not surface:
            raise FormatError('Modern bone surface cache has no authoritative surface name', offset=h)
        if not -1 <= parent < count or parent == bone:
            raise FormatError('Invalid modern bone parent', offset=p)
        parents.append(parent)
        _string(writer, out, 0, name)
        _string(writer, out, 164, surface)
        writer.pack(out + 152, 'ii', 0, 0)
        writer.pack(out + 172, 'iii', 0, 0, -1)
        values = struct.unpack_from('<29f', writer.data, out + 32)
        if (
            not all(math.isfinite(value) for value in values)
            or abs(sum(value * value for value in values[3:7]) - 1) > 0.001
        ):
            raise FormatError('Invalid modern bone transform/quaternion', offset=p)
    # Validate sorting evidence instead of silently replacing a corrupt source table.
    if lookup:
        order = list(r.slice(lookup, count))
        if sorted(order) != list(range(count)):
            raise FormatError('Modern bone-name table is not a permutation')
    else:
        order = sorted(
            range(count),
            key=lambda bone: Reader(writer.data).cstring(
                records + bone * 184 + struct.unpack_from('<i', writer.data, records + bone * 184)[0]
            ),
        )
    writer.pack(356, 'i', writer.append(bytes(order)) if count else 0)
    return count


def _metadata(reader, writer, bones):
    r = reader.r
    groups = _groups(reader.profile)
    for name in ('attachments', 'hitboxes', 'poses', 'chains'):
        count, table = _pair(reader, groups[name], name)
        width = {'attachments': 60, 'hitboxes': 12, 'poses': 20, 'chains': 20}[name]
        target = writer.reserve(width * count)
        header = {'attachments': 244, 'hitboxes': 176, 'poses': 308, 'chains': 292}[name]
        writer.pack(header, 'ii', count, target if count else 0)
        source_width = (
            {'attachments': 56, 'hitboxes': 6, 'poses': 16, 'chains': 12}
            if reader.compact
            else {'attachments': 60, 'hitboxes': 12, 'poses': 20, 'chains': 20}
        )[name]
        r.range(table, count * source_width)
        for index in range(count):
            p = table + index * source_width
            q = target + index * width
            _string(writer, q, 0, reader.relative_string(p, 0))
            if name == 'attachments':
                flags, bone = (r.i32(p + 4), r.i16(p + 2)) if reader.compact else r.unpack('<2i', p + 4)
                if not 0 <= bone < bones:
                    raise FormatError('Attachment references absent modern bone', offset=p)
                values = reader.floats(p + (8 if reader.compact else 12), 12)
                writer.pack(q + 4, 'ii12f', flags, bone, *values)
            elif name == 'poses':
                flags = r.u16(p + 2) if reader.compact else r.i32(p + 4)
                writer.pack(q + 4, 'i3f', flags, *reader.floats(p + (4 if reader.compact else 8), 3))
            elif name == 'hitboxes':
                n = _count(r.u16(p + 2) if reader.compact else r.i32(p + 4), r)
                delta = _offset(r.u16(p + 4)) if reader.compact else r.i32(p + 8)
                entries = writer.reserve(n * 44)
                writer.pack(q + 4, 'ii', n, entries - q if n else 0)
                for i in range(n):
                    src = p + delta + i * (32 if reader.compact else 44)
                    dst = entries + i * 44
                    bone, group = r.unpack('<hh' if reader.compact else '<ii', src)
                    if not 0 <= bone < bones:
                        raise FormatError('Hitbox references absent modern bone', offset=src)
                    box = reader.floats(src + (4 if reader.compact else 8), 6)
                    if any(box[i] > box[i + 3] for i in range(3)):
                        raise FormatError('Modern hitbox bounds are inverted', offset=src)
                    writer.pack(dst, 'ii6f', bone, group, *box)
                    writer.pack(dst + 36, 'i', 0 if reader.compact else r.i32(src + 36))
                    _string(writer, dst, 32, reader.relative_string(src, 28 if reader.compact else 32))
                    _string(writer, dst, 40, reader.relative_string(src, 30 if reader.compact else 40))
            else:
                kind, n, delta = r.unpack('<3H', p + 2) if reader.compact else r.unpack('<3i', p + 4)
                _count(n, r)
                delta = _offset(delta) if reader.compact else delta
                links = writer.reserve(n * 16)
                extra = r.f32(p + (8 if reader.compact else 16))
                if not math.isfinite(extra):
                    raise FormatError('Nonfinite IK chain parameter', offset=p)
                writer.pack(q + 4, 'iiif', kind, n, links - q if n else 0, extra)
                for i in range(n):
                    src = p + delta + i * 16
                    bone = r.u16(src) if reader.compact else r.i32(src)
                    if not 0 <= bone < bones or (reader.compact and r.u16(src + 2)):
                        raise FormatError('Invalid modern IK link bone or padding', offset=src)
                    writer.pack(links + i * 16, 'i3f', bone, *reader.floats(src + 4, 3))
    for name, target_header, width in (('autoplay', 328, 16), ('includes', 344, 8), ('source_transforms', 392, 100)):
        if name not in groups:
            continue
        if name == 'includes' and not reader.compact and reader.field(groups[name][0], 'i') == -1:
            raise FormatError(
                'Modern include marker -1 requires external packed ownership and verified normalization; inline string-array conversion is not admitted'
            )
        count, table = _pair(reader, groups[name], name)
        if reader.compact and count:
            raise FormatError('Compact source transform record layout remains unverified', offset=groups[name][0])
        at = writer.append(r.slice(table, count * width), alignment=4) if count else 0
        writer.pack(target_header, 'ii', count, at)
        for i in range(count):
            p, q = table + i * width, at + i * width
            if name == 'autoplay':
                chain, position, rotation, flags = r.unpack('<iffi', p)
                chains = struct.unpack_from('<i', writer.data, 292)[0]
                if not 0 <= chain < chains or not all(math.isfinite(v) for v in (position, rotation)):
                    raise FormatError('Invalid modern autoplay IK lock', offset=p)
            else:
                for field in ((0, 4) if name == 'includes' else (0,)):
                    _string(writer, q, field, reader.relative_string(p, field, False))
                if name == 'source_transforms':
                    reader.floats(p + 4, 24)


def _nodes(reader):
    count, names = _pair(reader, _groups(reader.profile)['nodes'], 'nodes')
    compact = reader.compact or reader.profile == '14'
    data = reader.reference(138 if reader.compact else 276 if reader.profile == '14' else 268)
    if count and not data:
        raise FormatError('Modern node transition table is missing')
    result = []
    for i in range(count):
        name = (
            reader.string(names + _offset(reader.r.u16(names + 2 * i)))
            if compact
            else reader.string(reader.r.i32(names + 4 * i))
        )
        p = data + _offset(reader.r.u16(data + 2 * i)) if compact else reader.r.i32(data + 4 * i)
        n = _count(reader.r.u16(p) if compact else reader.r.i32(p), reader.r)
        rows = [reader.r.unpack('<HH', p + (2 if compact else 4) + 4 * j) for j in range(n)]
        if any(target > count for target, sequence in rows):
            raise FormatError('Modern transition references absent node', offset=p)
        result.append((name, rows))
    return result


def _write_nodes(writer, nodes, order):
    if nodes and any(rows for _, rows in nodes) and order is None:
        raise FormatError('Modern transitions require explicit original sequence indices in output order')
    if order is not None:
        if (
            not isinstance(order, (list, tuple))
            or len(order) > 65536
            or any(type(value) is not int or value < 0 for value in order)
            or len(set(order)) != len(order)
        ):
            raise FormatError('Invalid modern rig sequence identity order')
        mapping = {value: index for index, value in enumerate(order)}
    count = len(nodes)
    names = writer.reserve(count * 4)
    table = writer.reserve(count * 4)
    writer.pack(252, 'iiiii', count, 0, names if count else 0, 0, table if count else 0)
    for i, (name, rows) in enumerate(nodes):
        writer.pack(names + 4 * i, 'i', writer.string(name))
        target = writer.reserve(4 + 4 * len(rows))
        writer.pack(table + 4 * i, 'i', target)
        writer.pack(target, 'i', len(rows))
        for j, (node, sequence) in enumerate(rows):
            if sequence not in mapping:
                raise FormatError('Modern transition source sequence is absent from explicit output order')
            writer.pack(target + 4 + 4 * j, 'HH', node, mapping[sequence])


def parse_modern_rig(data, *, input_season, sequence_order=None):
    """Normalize an explicitly selected modern rig profile to bounded S3.

    No filesystem access or companion discovery occurs. Split bone headers,
    data and linear arrays retain their separately verified address bases.
    """
    profile = _profile(input_season)
    read = _Read(data, profile)
    r = read.r
    w = Builder(548)
    w.pack(0, '4sii', b'IDST', 54, 0)
    if read.compact:
        flags = read.field(0, 'i')
        checksum = read.field(4, 'I')
        name_offset = read.field(8, 'H')
        read.mark(10, 33)
        surface_cache = read.field(43, 'B')
        name = read.string(name_offset or 10)
        w.pack(336, 'fi', read.field(44, 'f'), read.field(48, 'i'))
        read.mark(56, 60)
        w.data[96:156] = r.slice(56, 60)
        w.pack(200, 'i', read.field(130, 'B'))
        w.pack(400, 'i', read.field(55, 'B'))
        surface = read.reference(166)
        keyvalues = read.reference(168)
        if keyvalues:
            text = read.string(keyvalues).encode('utf8') + b'\0'
            w.pack(320, 'ii', w.append(text), len(text))
        fade, gather = 188, 192
    else:
        if r.slice(0, 4) != b'IDST' or r.i32(4) != 54:
            raise FormatError('Legacy modern-rig profile requires IDST studio54')
        read.mark(0, 84)
        length = r.i32(80)
        if not read.header_size <= length <= r.size:
            raise FormatError('Modern rig declared length is outside input')
        checksum = r.u32(8)
        name = read.string(r.i32(12) or 16)
        read.mark(84, 72)
        w.data[84:156] = r.slice(84, 72)
        flags = read.field(156, 'i')
        d = 8 if profile == '14' else 0
        w.pack(200, 'i', read.field(200 + d, 'i'))
        w.pack(336, 'fi', read.field(316 + d, 'f'), read.field(320 + d, 'i'))
        surface = read.reference(296 + d)
        keyvalues = read.reference(300 + d)
        keysize = _count(read.field(304 + d, 'i'), r)
        if keysize:
            w.pack(320, 'ii', w.append(r.slice(keyvalues, keysize)), keysize)
        fade, gather = (396, 400) if profile == '14' else (388, 392)
        surface_cache = read.field(400 + (8 if profile == '14' else 0), 'i')
        extra = 4 if profile == '13' else 12 if profile == '14' else 0
        w.pack(400, 'i', read.field(416 + extra, 'i'))
        read.mark(480 + extra, 24)
        w.data[496:520] = r.slice(480 + extra, 24)
    w.pack(156, 'i', flags)
    w.pack(364, 'f', read.field(fade, 'f'))
    w.pack(368, 'f', read.field(gather, 'f'))
    if surface:
        _string(w, 0, 316, read.string(surface))
    elif surface_cache:
        raise FormatError('Modern rig surface cache has no authoritative surface name')
    _string(w, 0, 12, name)
    w.data[16:80] = name.encode('utf8')[-63:].ljust(64, b'\0')
    bones = _read_bones(read, w)
    _metadata(read, w, bones)
    nodes = _nodes(read)
    required_indices = sorted({sequence for _, rows in nodes for _, sequence in rows})
    # Retain the original numeric identities in the normalized buffer while the
    # caller resolves external ARIG metadata. No unknown GUID/path is invented.
    preserved_order = list(range(required_indices[-1] + 1)) if required_indices else []
    _write_nodes(w, nodes, sequence_order if sequence_order is not None else preserved_order)
    read.finish_header()
    for offset, count in ((84, 18), (336, 1), (364, 2), (496, 6)):
        if not all(math.isfinite(value) for value in struct.unpack_from('<' + 'f' * count, w.data, offset)):
            raise FormatError('Nonfinite modern rig header transform/metadata', offset=offset)
    w.pack(80, 'i', len(w.data))
    normalized = w.finish()
    skeleton = parse_skeleton(normalized, 54)
    digest = hashlib.sha256(data).hexdigest()
    report = {
        'input_season': input_season,
        'source_profile': profile,
        'target_profile': 'S3 RRIG8',
        'source_sha256': digest,
        'source_bytes': len(data),
        'bones': bones,
        'nodes': len(nodes),
        'consumed_buffers': [{'role': 'modern-rig', 'sha256': digest, 'size': len(data)}],
        'derived_surface_caches_reset': True,
        'runtime_validation': 'not performed',
        'source_checksum': checksum,
        'source_name': name,
        'external_sequence_guids': None,
        'required_source_sequence_indices': required_indices,
        'transition_sequence_order_resolved': sequence_order is not None,
        'external_sequence_contract_resolved': False,
        'sequence_reference_source': 'External ARIG asset metadata is not stored in this loose rig buffer.',
        'validation_scope': 'Declared layout plus independent fixtures; actual modern game fixture coverage not established.',
    }
    return ModernRig(normalized, skeleton.bones, name.encode('utf8'), profile, digest, nodes, report)


def convert_modern_rig(data, *, input_season, name=None, sequence_order=None, allow_unresolved_sequences=False):
    parsed = parse_modern_rig(data, input_season=input_season, sequence_order=sequence_order)
    if type(allow_unresolved_sequences) is not bool:
        raise FormatError('allow_unresolved_sequences must be a boolean')
    if any(rows for _, rows in parsed.nodes) and sequence_order is None and not allow_unresolved_sequences:
        raise FormatError('Modern rig conversion requires explicit sequence_order for transition identity')
    if name is None:
        return parsed.normalized_s3, parsed.report
    w = Builder()
    w.append(parsed.normalized_s3)
    _string(w, 0, 12, name)
    w.data[16:80] = name.encode('utf8')[-63:].ljust(64, b'\0')
    w.pack(80, 'i', len(w.data))
    return w.finish(), parsed.report


def _s3_state(data):
    """Canonical supported S3 rig state, independent of relocation addresses."""
    r = Reader(data)
    if r.slice(0, 4) != b'IDST' or r.i32(4) != 54:
        raise FormatError('Season21 rig writer requires explicit S3 IDST54 input')
    r.range(0, 548)
    if not 548 <= r.i32(80) <= r.size:
        raise FormatError('S3 rig declared length is outside input')
    used = bytearray(548)

    def mark(at, size):
        used[at : at + size] = bytes([1]) * size

    def text(base, field):
        delta = r.i32(base + field)
        return r.cstring(base + delta) if delta else ''

    def pair(at, limit=None):
        # limit: count-field maximum of the RRIG17 output field this table is written to (None = input-bounded).
        mark(at, 8)
        count, table = r.unpack('<ii', at)
        _count(count, r if limit is None else limit)
        if count and not table:
            raise FormatError('Missing S3 rig metadata table', offset=at)
        return count, table

    mark(0, 84)
    skeleton = parse_skeleton(data, 54)
    mark(84, 76)
    mark(160, 8)
    if pair(168)[0] or pair(184)[0] or pair(192)[0]:
        raise FormatError('S3 controllers or embedded animation banks have no admitted RRIG17 representation')
    state = {
        'name': text(0, 12),
        'flags': r.i32(156),
        'bounds': r.unpack('<18f', 84),
        'activity': r.i32(200),
        'mass': r.f32(336),
        'contents': r.i32(340),
        'fade': r.f32(364),
        'gather': r.f32(368),
        'illum_attachment': r.i32(400),
        'surface': text(0, 316),
        'bones': [],
    }
    for at, size in ((200, 4), (316, 12), (336, 8), (364, 8), (384, 4), (400, 4), (356, 4)):
        mark(at, size)
    if any(state['bounds'][:3]):
        raise FormatError('S3 eye-position field has no admitted RRIG17 counterpart')
    if r.i32(384) and not state['surface']:
        raise FormatError('S3 surface cache has no authoritative name')
    key, keysize = r.unpack('<ii', 320)
    _count(keysize, r)
    state['keyvalues'] = r.slice(key, keysize) if keysize else b''
    if state['keyvalues'] and (not state['keyvalues'].endswith(b'\0') or b'\0' in state['keyvalues'][:-1]):
        raise FormatError('RRIG17 keyvalues require one terminated text payload')
    if state['keyvalues']:
        try:
            state['keyvalues'][:-1].decode('utf8')
        except UnicodeDecodeError as error:
            raise FormatError('RRIG17 keyvalue text is not UTF8') from error
    for bone in skeleton.bones:
        record = bone.target_record
        if any(value != -1 for value in struct.unpack_from('<6i', record, 8)):
            raise FormatError('S3 bone controllers have no admitted RRIG17 counterpart')
        flags, procedure, procedure_pointer, physics = struct.unpack_from('<4i', record, 148)
        if procedure or procedure_pointer or flags & 4:
            raise FormatError('S3 procedural bones require a verified RRIG17 payload writer')
        if struct.unpack_from('<i', record, 176)[0] or struct.unpack_from('<i', record, 180)[0] != -1:
            raise FormatError('S3 collision/unknown bone fields require a verified RRIG17 binding policy')
        if not 0 <= physics <= 65535:
            raise FormatError('S3 physics bone index exceeds RRIG17 unsigned field range')
        if struct.unpack_from('<i', record, 172)[0] and not bone.surface:
            raise FormatError('S3 bone surface cache has no authoritative name')
        values = struct.unpack_from('<29f', record, 32)
        if not all(math.isfinite(value) for value in values) or abs(sum(v * v for v in values[3:7]) - 1) > 0.001:
            raise FormatError('Invalid S3 bone transform/quaternion')
        state['bones'].append(
            {
                'name': bone.name.decode('utf8'),
                'surface': bone.surface.decode('utf8'),
                'parent': struct.unpack_from('<i', record, 4)[0],
                'pose': values,
                'flags': flags,
                'physics': physics,
                'contents': struct.unpack_from('<i', record, 168)[0],
            }
        )
    names_at = r.i32(356)
    state['bone_order'] = (
        list(r.slice(names_at, len(skeleton.bones)))
        if names_at
        else sorted(range(len(skeleton.bones)), key=lambda i: state['bones'][i]['name'].encode('utf-8').lower())
    )
    if sorted(state['bone_order']) != list(range(len(skeleton.bones))):
        raise FormatError('S3 bone-name table is not a permutation')
    state['attachments'] = []
    count, table = pair(244, _field_max('B'))
    for i in range(count):
        p = table + i * 60
        flags, bone = r.unpack('<ii', p + 4)
        if not 0 <= bone < len(skeleton.bones):
            raise FormatError('S3 attachment has invalid bone')
        state['attachments'].append((text(p, 0), flags, bone, r.unpack('<12f', p + 12)))
    state['poses'] = []
    count, table = pair(308, _field_max('H'))
    for i in range(count):
        p = table + i * 20
        state['poses'].append((text(p, 0), *r.unpack('<i3f', p + 4)))
    state['chains'] = []
    count, table = pair(292, _field_max('H'))
    for i in range(count):
        p = table + i * 20
        kind, n, delta, extra = r.unpack('<iiif', p + 4)
        _count(n, r)
        links = [r.unpack('<i3f', p + delta + 16 * j) for j in range(n)]
        if any(not 0 <= link[0] < len(skeleton.bones) for link in links):
            raise FormatError('S3 IK chain has invalid link bone')
        state['chains'].append((text(p, 0), kind, links, extra))
    state['hitboxes'] = []
    count, table = pair(176, _field_max('B'))
    for i in range(count):
        p = table + i * 12
        n, delta = r.unpack('<ii', p + 4)
        _count(n, _field_max('H'))
        boxes = []
        for j in range(n):
            q = p + delta + 44 * j
            bone, group, *bounds = r.unpack('<ii6f', q)
            if r.i32(q + 36):
                raise FormatError('S3 critical-shot override has no RRIG17 hitbox field')
            if not 0 <= bone < len(skeleton.bones) or any(bounds[k] > bounds[k + 3] for k in range(3)):
                raise FormatError('S3 hitbox has invalid bone/bounds')
            boxes.append((bone, group, tuple(bounds), text(q, 32), text(q, 40)))
        state['hitboxes'].append((text(p, 0), boxes))
    state['nodes'] = []
    mark(252, 8)
    count, table = _count(r.i32(252), r), r.i32(256)
    mark(260, 12)
    if table or r.i32(264):
        raise FormatError('S3 legacy/unknown node table is not admitted')
    names, table = r.unpack('<ii', 260)[0], r.i32(268)
    for i in range(count):
        name = r.cstring(r.i32(names + 4 * i))
        p = r.i32(table + 4 * i)
        n = _count(r.i32(p), _field_max('H'))
        rows = [r.unpack('<HH', p + 4 + 4 * j) for j in range(n)]
        if any(node > count for node, sequence in rows):
            raise FormatError('S3 transition has invalid node')
        state['nodes'].append((name, rows))
    for at, label in ((328, 'global autoplay locks'), (344, 'included libraries'), (392, 'source transforms')):
        if pair(at)[0]:
            raise FormatError('S3 ' + label + ' have no admitted RRIG17 representation')
    for offset, (value, known) in enumerate(zip(r.data[:548], used)):
        if value and not known:
            raise FormatError('Unrepresentable nonempty S3 rig header field', offset=offset)
    return state


class _CompactWriter:
    def __init__(self):
        self.w = Builder(228)

    def reference(self, base, target):
        delta = target - base
        if 0 <= delta <= 65534 and not delta % 2:
            return delta
        if 0 <= delta <= 1048544 and not delta % 32:
            return delta // 16 + 1
        raise FormatError('RRIG17 reference exceeds encoded16 range')

    def reserve(self, size, base=0):
        padding = (-len(self.w.data)) % 2
        if len(self.w.data) + padding - base > 65534:
            padding += (-(len(self.w.data) + padding - base)) % 32
        self.w.append(bytes(padding))
        at = self.w.reserve(size, alignment=1)
        self.reference(base, at)
        return at

    def ref(self, field, target, base=0):
        self.w.pack(field, 'H', self.reference(base, target))

    def string(self, field, value, base=0):
        if not value:
            self.w.pack(field, 'H', 0)
            return
        if '\0' in value:
            raise FormatError('Embedded NUL in RRIG17 string')
        raw = value.encode('utf8') + b'\0'
        at = self.reserve(len(raw), base)
        self.w.data[at : at + len(raw)] = raw
        self.ref(field, at, base)


def write_modern_rig(s3_data, *, output_season=21, position_tolerance=0.01, angular_tolerance=0.001):
    """Write the explicit compact RRIG17 profile and independently reparse it.

    All admitted pose fields remain float32; this does not quantize transforms.
    External sequence GUID ownership must still be resolved by the caller.
    """
    if type(output_season) is not int or output_season != 21:
        raise FormatError('Modern rig writer supports explicit output_season21 only')
    for value in (position_tolerance, angular_tolerance):
        if type(value) not in (int, float) or not math.isfinite(value) or value < 0:
            raise FormatError('Modern rig tolerances must be finite nonnegative numbers')
    state = _s3_state(s3_data)
    c = _CompactWriter()
    w = c.w
    w.pack(0, 'iI', state['flags'], Reader(s3_data).u32(8))
    name = state['name'].encode('utf8')
    w.data[10:43] = name[:32].ljust(33, b'\0')
    # Header name offset is a direct short, unlike the other compact references.
    at = c.reserve(len(name) + 1)
    if at > _field_max('H'):
        raise FormatError('RRIG17 name offset exceeds its uint16 field')
    w.data[at : at + len(name) + 1] = name + b'\0'
    w.pack(8, 'H', at)
    w.pack(44, 'fi', state['mass'], state['contents'])
    w.pack(55, 'B', state['illum_attachment'])
    w.pack(56, '15f', *state['bounds'][3:])
    w.pack(130, 'B', state['activity'])
    w.pack(188, 'ff', state['fade'], state['gather'])
    bones = state['bones']
    headers = c.reserve(12 * len(bones))
    poses = c.reserve(128 * len(bones))
    w.pack(116, 'H', len(bones))
    c.ref(118, headers)
    c.ref(120, poses)
    for i, bone in enumerate(bones):
        h, p = headers + 12 * i, poses + 128 * i
        w.pack(h, 'iBBHHH', bone['contents'], 0, 0, 0, bone['physics'], 0)
        c.string(h + 10, bone['name'], h)
        c.string(h + 6, bone['surface'], h)
        values = bone['pose']
        position, quaternion, rotation, scale, matrix, alignment = (
            values[:3],
            values[3:7],
            values[7:10],
            values[10:13],
            values[13:25],
            values[25:29],
        )
        w.pack(
            p,
            '12f4f3f4f3f3fhHiBBH',
            *matrix,
            *alignment,
            *position,
            *quaternion,
            *rotation,
            *scale,
            bone['parent'],
            0,
            bone['flags'],
            0,
            0,
            0
        )
    order = c.reserve(len(bones))
    w.data[order : order + len(bones)] = bytes(state['bone_order'])
    c.ref(174, order)
    c.string(166, state['surface'])
    if state['keyvalues']:
        key = c.reserve(len(state['keyvalues']))
        w.data[key : key + len(state['keyvalues'])] = state['keyvalues']
        c.ref(168, key)
    attachments = state['attachments']
    at = c.reserve(56 * len(attachments))
    w.pack(131, 'B', len(attachments))
    c.ref(132, at)
    for i, (name, flags, bone, matrix) in enumerate(attachments):
        p = at + 56 * i
        w.pack(p, 'Hhi12f', 0, bone, flags, *matrix)
        c.string(p, name, p)
    poses = state['poses']
    at = c.reserve(16 * len(poses))
    w.pack(162, 'H', len(poses))
    c.ref(164, at)
    for i, (name, flags, start, end, loop) in enumerate(poses):
        p = at + 16 * i
        w.pack(p, 'HH3f', 0, flags, start, end, loop)
        c.string(p, name, p)
    chains = state['chains']
    at = c.reserve(12 * len(chains))
    w.pack(140, 'H', len(chains))
    c.ref(142, at)
    for i, (name, kind, links, extra) in enumerate(chains):
        p = at + 12 * i
        w.pack(p, '4Hf', 0, kind, len(links), 0, extra)
        c.string(p, name, p)
        target = c.reserve(16 * len(links), p)
        c.ref(p + 6, target, p)
        for j, (bone, x, y, z) in enumerate(links):
            w.pack(target + 16 * j, 'HH3f', bone, 0, x, y, z)
    sets = state['hitboxes']
    at = c.reserve(6 * len(sets))
    w.pack(54, 'B', len(sets))
    c.ref(52, at)
    for i, (name, boxes) in enumerate(sets):
        p = at + 6 * i
        w.pack(p, '3H', 0, len(boxes), 0)
        c.string(p, name, p)
        target = c.reserve(32 * len(boxes), p)
        c.ref(p + 4, target, p)
        for j, (bone, group, bounds, name, surface) in enumerate(boxes):
            q = target + 32 * j
            w.pack(q, 'hh6fHH', bone, group, *bounds, 0, 0)
            c.string(q + 28, name, q)
            c.string(q + 30, surface, q)
    nodes = state['nodes']
    names = c.reserve(2 * len(nodes))
    table = c.reserve(2 * len(nodes))
    w.pack(134, 'H', len(nodes))
    c.ref(136, names)
    c.ref(138, table)
    for i, (name, rows) in enumerate(nodes):
        c.string(names + 2 * i, name, names)
        at = c.reserve(2 + 4 * len(rows), table)
        c.ref(table + 2 * i, at, table)
        w.pack(at, 'H', len(rows))
        for j, row in enumerate(rows):
            w.pack(at + 2 + 4 * j, 'HH', *row)
    output = w.finish()
    parsed = parse_modern_rig(output, input_season=21)
    reconstructed = _s3_state(parsed.normalized_s3)
    if reconstructed != state:
        raise FormatError('RRIG17 reparse changed admitted pose or metadata values')
    # Identical float32 fields imply zero added pose quantization, including
    # quaternion orientation; no dot-product normalization artefact is counted.
    report = {
        **parsed.report,
        'input_season': 3,
        'source_profile': 'S3 RRIG8',
        'target_profile': 'RRIG17/season21',
        'output_profile': 'RRIG17/season21',
        'output_season': 21,
        'source_sha256': hashlib.sha256(s3_data).hexdigest(),
        'output_sha256': hashlib.sha256(output).hexdigest(),
        'source_bytes': len(s3_data),
        'output_bytes': len(output),
        'maximum_position_error': 0.0,
        'maximum_angular_error_radians': 0.0,
        'maximum_scale_error': 0.0,
        'position_tolerance': position_tolerance,
        'angular_tolerance': angular_tolerance,
        'verification': 'Reparsed RRIG17 state exactly equals admitted source float32 poses and metadata.',
        'external_sequence_contract_resolved': False,
        'transition_sequence_order_resolved': False,
        'consumed_buffers': [{'role': 's3-rig', 'sha256': hashlib.sha256(s3_data).hexdigest(), 'size': len(s3_data)}],
    }
    return output, report
