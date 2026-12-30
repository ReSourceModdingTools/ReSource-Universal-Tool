"""Original bounded explicit VG12.1/rev2 to S3 VG1 stream relocation.

No RMDL subversion is inferred. Shared vertex/index/skin payloads remain exact.
Unrepresented metadata reference fields and chunk fields refuse.
"""

from dataclasses import dataclass
import hashlib
import math
import re
import struct
from .concurrency import memory_byte_budget, INT32_FORMAT_MAX


class ModernGeometryError(ValueError):
    pass


MAX_BYTES = memory_byte_budget(INT32_FORMAT_MAX)
SOURCE_PROFILE = 'apex-v12.1-vg2'
TARGET_PROFILE = 's3-vg1-shared-streams'
METADATA_PROFILE = 'zeroed-shared-vg-mesh48'
STREAMING_METADATA_PROFILE = 's3-texture-streaming-mesh48'


def _check_metadata(data, profile):
    if profile not in (METADATA_PROFILE, STREAMING_METADATA_PROFILE) or not isinstance(data, bytes) or len(data) % 48:
        raise ModernGeometryError(
            'Select explicit zeroed-shared-vg-mesh48 or s3-texture-streaming-mesh48 matching-model records'
        )
    if profile == METADATA_PROFILE:
        if any(data):
            raise ModernGeometryError(
                'The explicit zeroed-shared-vg-mesh48 metadata profile requires actual zero records'
            )
        return
    for at in range(0, len(data), 48):
        if any(data[at : at + 8]) or any(data[at + 12 : at + 16]):
            raise ModernGeometryError('VG mesh48 nonzero qword0/reserved DWORD12 has no verified relocation contract')
        scale = struct.unpack_from('<f', data, at + 8)[0]
        if not math.isfinite(scale) or scale < 0:
            raise ModernGeometryError('VG mesh48 texture-streaming scale must be finite and nonnegative')
        # Bytes16..47 are32 unsigned histogram coefficients in the native consumer.


def _read(data, fmt, at):
    size = struct.calcsize('<' + fmt)
    if at < 0 or at + size > len(data):
        raise ModernGeometryError(f'VG read outside source at0x{at:x}+{size}')
    return struct.unpack_from('<' + fmt, data, at)


def _span(data, at, size):
    if at < 0 or size < 0 or at + size > len(data):
        raise ModernGeometryError(f'VG stream outside source at0x{at:x}+{size}')
    return bytes(data[at : at + size])


@dataclass(frozen=True)
class _Mesh:
    flags: int
    stride: int
    count: int
    vertices: bytes
    indices: bytes
    extra: bytes
    legacy: bytes
    strips: bytes


def _layout(flags):
    allowed = 3 | 0x10 | 0x40 | 0x100 | 0x200 | 0x800 | 0x5000 | 0x2000000 | 0x200000000 | 0x2000000000
    if flags & ~allowed or flags & 3 not in (1, 2) or flags & 0xF00 not in (0x200, 0xA00, 0x900):
        raise ModernGeometryError(
            f'VG vertex flags0x{flags:x} require a verified S3 shared layout (float/packed64 position, packed normal or native float normal/tangent)'
        )
    skin = flags & 0x5000
    if skin not in (0, 0x5000):
        raise ModernGeometryError('VG skin weights/indices must use the shared packed pair')
    position = 12 if flags & 3 == 1 else 8
    normal = position + (8 if skin else 0)
    float_frame = flags & 0xF00 == 0x900
    uv = normal + (12 if float_frame else 4) + (4 if flags & 0x10 else 0)
    stride = (
        uv
        + (8 if flags & 0x2000000 else 0)
        + (8 if flags & 0x200000000 else 0)
        + (8 if flags & 0x2000000000 else 0)
        + (16 if float_frame else 0)
    )
    return position, normal, uv, stride


def _check_mesh(mesh, bone_count, bone_map, weight_profile):
    if weight_profile not in ('packed-three', 'packed-extended'):
        raise ModernGeometryError(
            'Select explicit packed-three or packed-extended weight profile from matching model evidence'
        )
    if (
        not 0 <= mesh.count <= 65536
        or len(mesh.indices) % 6
        or len(mesh.extra) % 4
        or len(mesh.legacy) % 16
        or len(mesh.strips) % 35
    ):
        raise ModernGeometryError('VG vertex/index/weight/strip extent is invalid')
    if mesh.count == 0:
        if mesh.flags or mesh.stride or any((mesh.vertices, mesh.indices, mesh.extra, mesh.legacy, mesh.strips)):
            raise ModernGeometryError('Empty VG mesh contains unrepresented streams or flags')
        return
    position, normal, uv, stride = _layout(mesh.flags)
    if mesh.stride != stride or len(mesh.vertices) != stride * mesh.count:
        raise ModernGeometryError('VG vertex stride/buffer does not match its known shared flags')
    if len(mesh.legacy) // 16 not in (0, mesh.count):
        raise ModernGeometryError('Legacy VG weight count must be zero or match vertices')
    if not mesh.flags & 0x5000 and mesh.extra:
        raise ModernGeometryError('VG extended weights exist without packed skin fields')
    if mesh.flags & 0x5000 and bone_count > 2 and not bone_map:
        raise ModernGeometryError('Skinned VG with more than two bones requires its explicit matching-model bone remap')
    palette = len(bone_map) or bone_count
    for i in range(mesh.count):
        at = i * stride
        if position == 12 and not all(math.isfinite(x) for x in _read(mesh.vertices, '3f', at)):
            raise ModernGeometryError('Nonfinite VG float position')
        if mesh.flags & 0x5000:
            first, second, a, b, c, last = _read(mesh.vertices, '2H4B', at + position)
            count = last + 1
            if a >= palette:
                raise ModernGeometryError('VG skin bone is outside the declared palette')
            if weight_profile == 'packed-three':
                active = (first, second)[: count - 1]
                if (
                    count > 3
                    or any(weight > 32767 for weight in active)
                    or sum(active) > 32767
                    or mesh.extra
                    or any(x >= palette for x in (a, b, c)[:count])
                ):
                    raise ModernGeometryError('VG three-influence weights require a different explicit profile')
            else:
                middle = max(0, count - 2)
                if (
                    count > 16
                    or first > 32767
                    or (count > 1 and b >= palette)
                    or (middle and second * 4 + middle * 4 > len(mesh.extra))
                ):
                    raise ModernGeometryError('VG extended influence references escape their mesh stream')
                total = first
                for j in range(middle):
                    weight, bone = _read(mesh.extra, 'hH', second * 4 + j * 4)
                    if weight < 0 or bone >= palette:
                        raise ModernGeometryError('Invalid VG extended weight/palette entry')
                    total += weight
                if total > 32767:
                    raise ModernGeometryError('VG extended residual weight is negative')
        if mesh.flags & 0xF00 == 0x900:
            if not all(
                math.isfinite(x)
                for x in (*_read(mesh.vertices, '3f', at + normal), *_read(mesh.vertices, '4f', at + stride - 16))
            ):
                raise ModernGeometryError('Nonfinite VG float normal/tangent')
        elif (_read(mesh.vertices, 'I', at + normal)[0] >> 29) & 3 == 3:
            raise ModernGeometryError('VG packed normal has an invalid dominant axis')
        values = (
            (2 if mesh.flags & 0x2000000 else 0)
            + (2 if mesh.flags & 0x200000000 else 0)
            + (2 if mesh.flags & 0x2000000000 else 0)
        )
        if values and not all(math.isfinite(x) for x in _read(mesh.vertices, f'{values}f', at + uv)):
            raise ModernGeometryError('Nonfinite VG UV coordinates')
    for at in range(0, len(mesh.indices), 2):
        if _read(mesh.indices, 'H', at)[0] >= mesh.count:
            raise ModernGeometryError('VG index references an absent mesh vertex')
    for at in range(0, len(mesh.legacy), 16):
        *weights, a, b, c, count = _read(mesh.legacy, '3f4B', at)
        if (
            count > 3
            or any(not math.isfinite(w) or w < 0 for w in weights)
            or any(x >= bone_count for x in (a, b, c)[:count])
        ):
            raise ModernGeometryError('VG legacy16 weights require verified non-float3 semantics')
    if not mesh.strips:
        raise ModernGeometryError('Nonempty VG mesh has no triangle strip declaration')
    cursor = 0
    for at in range(0, len(mesh.strips), 35):
        indices, first, vertices, base, bones, flags, changes, change_offset, topology, topology_offset = _read(
            mesh.strips, '4ihB4i', at
        )
        if flags != 1 or changes or change_offset or topology or topology_offset:
            raise ModernGeometryError(
                'VG non-triangle topology or strip state-change data requires explicit relocation'
            )
        if (
            first != cursor
            or indices < 0
            or indices % 3
            or first + indices > len(mesh.indices) // 2
            or base < 0
            or vertices < 0
            or base + vertices > mesh.count
            or not 0 <= bones <= palette
        ):
            raise ModernGeometryError('VG strip vertex/index/bone ranges are inconsistent')
        cursor += indices
    if cursor != len(mesh.indices) // 2:
        raise ModernGeometryError('VG strips do not account for all indices')


def _bones(bone_count, bone_remap):
    if type(bone_count) is not int or not 0 <= bone_count <= 256:
        raise ModernGeometryError('Shared VG palette requires an explicit skeleton size0..256')
    if (
        not isinstance(bone_remap, bytes)
        or len(set(bone_remap)) != len(bone_remap)
        or any(x >= bone_count for x in bone_remap)
    ):
        raise ModernGeometryError('Explicit matching-model bone remap is duplicate or outside its skeleton')


def convert_vg12_1(
    data,
    *,
    source_profile,
    bone_remap,
    mesh_metadata,
    bone_count,
    metadata_profile,
    metadata_source_sha256,
    weight_profile,
    groups=(),
):
    """Relocate the admitted VG2 layout using explicitly supplied model metadata.

    There is no checksum binding VG to RMDL: the caller must establish the pair,
    hash the matching RMDL as an input, and pass its metadata provenance here.
    groups are the RMDL's rows for the parts of the VG that the game streams on their own.
    """
    if source_profile != SOURCE_PROFILE:
        raise ModernGeometryError(
            'Select explicit apex-v12.1-vg2; VG magic/version cannot identify its RMDL subversion'
        )
    if not isinstance(data, (bytes, bytearray)) or len(data) > MAX_BYTES:
        raise ModernGeometryError('VG source exceeds 512MiB or is not bytes')
    data = bytes(data)
    _bones(bone_count, bone_remap)
    if weight_profile not in ('packed-three', 'packed-extended'):
        raise ModernGeometryError('Select explicit packed-three or packed-extended weight profile')
    _check_metadata(mesh_metadata, metadata_profile)
    if not isinstance(metadata_source_sha256, str) or not re.fullmatch('[0-9a-f]{64}', metadata_source_sha256):
        raise ModernGeometryError('Matching RMDL metadata source SHA256 provenance is required')
    magic, version, lod_index, lod_count, group, lod_map, relative = _read(data, '4s5iq', 0)
    if magic != b'0tVG' or version != 1 or not 1 <= lod_count <= 8:
        raise ModernGeometryError('Invalid explicit VG2 header or LOD count')
    if lod_index or group or lod_map not in (0, (1 << lod_count) - 1):
        raise ModernGeometryError('Nonzero VG2 chunk/group/LOD-map metadata requires a verified target mapping')
    table = 24 + relative
    claims = [(0, 32, 'header'), (table, table + lod_count * 24, 'lods')]
    meshes = []
    lods = []
    parts = {}

    def stream(at, field, count, stride, kind):
        offset = _read(data, 'q', at + field)[0]
        size = count * stride
        if count < 0 or size > MAX_BYTES:
            raise ModernGeometryError('VG source stream count exceeds bounded profile')
        if not size:
            return b''
        start = at + field + offset
        raw = _span(data, start, size)
        claims.append((start, start + size, kind))
        return raw

    for i in range(lod_count):
        at = table + i * 24
        data_offset, data_size, count, first, level, subgroup, switch, mesh_relative = _read(data, 'ii4Bfq', at)
        if data_offset < 0 or data_size < 0 or first or subgroup >= max(1, len(groups)) or level != i:
            raise ModernGeometryError(f'VG2 LOD{i}: its part of the file, first mesh or level is not valid')
        if not math.isfinite(switch):
            raise ModernGeometryError('Nonfinite VG LOD switch point')
        if count != len(mesh_metadata) // 48:
            raise ModernGeometryError('Matching RMDL mesh48 metadata count must equal each admitted LOD mesh count')
        start = at + 16 + mesh_relative
        _span(data, start, count * 96)
        claims.append((start, start + count * 96, 'mesh-headers'))
        lods.append((len(meshes), count, switch))
        parts.setdefault(subgroup, []).append((level, count, switch, start))
        for j in range(count):
            m = start + j * 96
            flags, stride, vertices = _read(data, 'Qii', m)
            packed = _read(data, 'Q', m + 24)[0]
            indices = packed & ((1 << 56) - 1)
            index_type = packed >> 56
            # 12.2 writes the kinds of the strips here, bit 0 is a triangle list. The strips are checked on their own.
            if index_type and not index_type & 1:
                raise ModernGeometryError('VG2 mesh has no triangle list')
            vertex_bytes = _read(data, 'q', m + 40)[0]
            extra_bytes = _read(data, 'q', m + 56)[0]
            legacy_count = _read(data, 'q', m + 72)[0]
            strip_count = _read(data, 'q', m + 88)[0]
            row = _Mesh(
                flags,
                stride,
                vertices,
                stream(m, 32, vertex_bytes, 1, 'vertices'),
                stream(m, 16, indices, 2, 'indices'),
                stream(m, 48, extra_bytes, 1, 'extra'),
                stream(m, 64, legacy_count, 16, 'legacy'),
                stream(m, 80, strip_count, 35, 'strips'),
            )
            _check_mesh(row, bone_count, bone_remap, weight_profile)
            meshes.append(row)
    # A part that starts at 0 shares the header of the file; every other one repeats the rows of its own LODs.
    for index, row in enumerate(groups):
        base = row['data_offset']
        if not base:
            continue
        magic, version, first, count, group, lod_map, relative = _read(data, '4s5iq', base)
        own = parts.get(index, [])
        if (magic, version, first, count, group, lod_map) != (
            b'0tVG', 1, row['first_lod'], row['lod_count'], index, row['lod_map']
        ) or [level for level, *_ in own] != list(range(first, first + count)):
            raise ModernGeometryError(f'VG2 part {index} does not hold the LODs the model lists for it')
        table = base + 24 + relative
        claims += [(base, base + 32, 'header'), (table, table + count * 24, 'lods')]
        for i, expected in enumerate(own):
            at = table + i * 24
            _, _, meshes_here, _, level, _, switch, mesh_relative = _read(data, 'ii4Bfq', at)
            if (level, meshes_here, switch, at + 16 + mesh_relative) != expected:
                raise ModernGeometryError(f'VG2 part {index} and the file header disagree on LOD{expected[0]}')
    # Refuse unknown nonzero source payload instead of quietly dropping chunks.
    claims = sorted((a, b, k) for a, b, k in claims if a != b)
    covered = 0
    previous = None
    for a, b, kind in claims:
        if a < covered:
            if previous != (a, b, kind):
                raise ModernGeometryError('VG2 tables/streams overlap outside an exact shared-array alias')
        elif any(data[covered:a]):
            raise ModernGeometryError('VG2 contains unaccounted nonzero data before a declared stream')
        covered = max(covered, b)
        previous = (a, b, kind)
    if any(data[covered:]):
        raise ModernGeometryError('VG2 contains unaccounted nonzero tail/chunk data')
    size = (
        256
        + len(bone_remap)
        + len(meshes) * 72
        + len(mesh_metadata)
        + len(lods) * 8
        + sum(len(m.vertices) + len(m.indices) + len(m.extra) + len(m.legacy) + len(m.strips) for m in meshes)
    )
    if size > MAX_BYTES:
        raise ModernGeometryError('Relocated shared VG1 output exceeds 512MiB')
    vertices = bytearray()
    indices = bytearray()
    extra = bytearray()
    legacy = bytearray()
    strips = bytearray()
    records = []
    for mesh in meshes:
        records.append(
            struct.pack(
                '<Q16i',
                mesh.flags,
                len(vertices),
                mesh.stride,
                mesh.count,
                0,
                len(extra),
                len(mesh.extra),
                len(indices) // 2,
                len(mesh.indices) // 2,
                len(legacy) // 16,
                len(mesh.legacy) // 16,
                len(strips) // 35,
                len(mesh.strips) // 35,
                0,
                0,
                0,
                0,
            )
        )
        vertices += mesh.vertices
        indices += mesh.indices
        extra += mesh.extra
        legacy += mesh.legacy
        strips += mesh.strips
    output = bytearray(256)
    pairs = []
    for payload, count in (
        (bone_remap, len(bone_remap)),
        (b''.join(records), len(records)),
        (indices, len(indices) // 2),
        (vertices, len(vertices)),
        (extra, len(extra)),
        (mesh_metadata, len(mesh_metadata) // 48),
        (b''.join(struct.pack('<HHf', *row) for row in lods), len(lods)),
        (legacy, len(legacy) // 16),
        (strips, len(strips) // 35),
    ):
        pairs.extend((len(output), count))
        output += payload
    struct.pack_into('<4s3I18Q', output, 0, b'0tVG', 1, 0, len(output), *pairs)
    report = validate_shared_vg1(
        output, bone_count=bone_count, weight_profile=weight_profile, metadata_profile=metadata_profile
    )
    report.update(
        source_profile=source_profile,
        target_profile=TARGET_PROFILE,
        weight_profile=weight_profile,
        source_sha256=hashlib.sha256(data).hexdigest(),
        metadata_profile=metadata_profile,
        metadata_source_sha256=metadata_source_sha256,
        bone_remap_sha256=hashlib.sha256(bone_remap).hexdigest(),
        mesh_metadata_sha256=hashlib.sha256(mesh_metadata).hexdigest(),
        mesh_payloads_preserved_byte_for_byte=True,
        texture_streaming_metadata_preserved_byte_for_byte=True,
        runtime_validation='not performed',
    )
    return bytes(output), report


def validate_shared_vg1(data, *, bone_count, weight_profile='packed-three', metadata_profile=None):
    """Validate the admitted VG1 shared streams, including packed64 positions."""
    if len(data) > MAX_BYTES:
        raise ModernGeometryError('Shared VG1 exceeds 512MiB')
    if weight_profile not in ('packed-three', 'packed-extended'):
        raise ModernGeometryError('Unknown shared VG1 weight profile')
    magic, version, reserved, size, *pairs = _read(data, '4s3I18Q', 0)
    # Native VG1 has160 bytes of fields plus eight reserved qwords (224).
    # Our original writer adds32 zero padding bytes before its first table.
    header_end = pairs[0]
    if (
        magic != b'0tVG'
        or version != 1
        or reserved
        or size != len(data)
        or header_end not in (224, 256)
        or any(_span(data, 160, header_end - 160))
    ):
        raise ModernGeometryError('Invalid shared VG1 header/length/reserved fields')
    tables = []
    end = header_end
    for i, stride in enumerate((1, 72, 2, 1, 1, 48, 8, 16, 35)):
        at, count = pairs[i * 2 : i * 2 + 2]
        if at != end or count * stride > MAX_BYTES:
            raise ModernGeometryError('Shared VG1 tables overlap or leave gaps')
        _span(data, at, count * stride)
        tables.append((at, count))
        end = at + count * stride
    if end != len(data):
        raise ModernGeometryError('Shared VG1 leaves unaccounted payload')
    (ba, bc), (ma, mc), (ia, ic), (va, vc), (ea, ec), (ua, uc), (la, lc), (wa, wc), (sa, sc) = tables
    bone_map = _span(data, ba, bc)
    _bones(bone_count, bone_map)
    metadata = _span(data, ua, uc * 48)
    if metadata_profile is None:
        metadata_profile = STREAMING_METADATA_PROFILE if any(metadata) else METADATA_PROFILE
    _check_metadata(metadata, metadata_profile)
    if not 1 <= lc <= 8 or mc > 65535:
        raise ModernGeometryError('Shared VG1 LOD/mesh counts exceed profile')
    cursor = 0
    for i in range(lc):
        first, count, switch = _read(data, 'HHf', la + i * 8)
        if first != cursor or count != uc or not math.isfinite(switch):
            raise ModernGeometryError('Shared VG1 LOD ranges/switch/metadata counts disagree')
        cursor += count
    if cursor != mc:
        raise ModernGeometryError('Shared VG1 LODs do not cover all meshes')
    cursors = [0, 0, 0, 0, 0]
    total = packed = 0
    for i in range(mc):
        flags, *fields = _read(data, 'Q16i', ma + i * 72)
        vo, stride, nv, unused, eo, eb, io, ni, wo, nw, so, ns, *tail = fields
        if min(fields) < 0 or unused or any(tail) or (vo, io, eo, wo, so) != tuple(cursors):
            raise ModernGeometryError('Shared VG1 mesh ranges or reserved fields disagree')
        if vo + stride * nv > vc or io + ni > ic or eo + eb > ec or wo + nw > wc or so + ns > sc:
            raise ModernGeometryError('Shared VG1 mesh exceeds global stream bounds')
        mesh = _Mesh(
            flags,
            stride,
            nv,
            _span(data, va + vo, nv * stride),
            _span(data, ia + io * 2, ni * 2),
            _span(data, ea + eo, eb),
            _span(data, wa + wo * 16, nw * 16),
            _span(data, sa + so * 35, ns * 35),
        )
        _check_mesh(mesh, bone_count, bone_map, weight_profile)
        cursors = [vo + nv * stride, io + ni, eo + eb, wo + nw, so + ns]
        total += nv
        packed += int(bool(nv) and flags & 3 == 2)
    if cursors != [vc, ic, ec, wc, sc]:
        raise ModernGeometryError('Shared VG1 mesh records leave unaccounted stream bytes')
    return {
        'target_profile': TARGET_PROFILE,
        'lods': lc,
        'meshes': mc,
        'vertices': total,
        'indices': ic,
        'header_bytes': 224,
        'header_padding_bytes': header_end - 224,
        'metadata_profile': metadata_profile,
        'texture_streaming_meshes': uc,
        'bone_map_count': bc,
        'packed_position_meshes': packed,
        'structural_validation': 'passed',
    }
