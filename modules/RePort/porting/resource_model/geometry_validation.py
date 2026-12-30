"""Independent structural checks for this writer's float-position VG1 profile."""

import math
import hashlib

from .binary import Reader, FormatError
from .format_profiles import limit


def validate_vg(
    data,
    bone_count,
    *,
    resident_padding=False,
    extended_weights=False,
    native_skin=False,
    packed_positions=False,
    normal_tangent_profile="packed"
):
    if normal_tangent_profile not in ('packed', 'float32'):
        raise FormatError('Unknown native normal/tangent profile')
    float_frame = normal_tangent_profile == 'float32'
    r = Reader(data)
    magic, version, reserved, length, *pairs = r.unpack('4s3I18Q', 0)
    if magic != b'0tVG' or version != 1 or reserved or length < 256 or length > r.size:
        raise FormatError('Invalid VG1 header or declared length')
    padding = (-length) % 4096 if resident_padding else 0
    if r.size != length + padding or any(r.slice(length, padding)):
        raise FormatError('VG payload length or static resident padding is invalid')
    if type(bone_count) is not int or not 0 <= bone_count <= limit('bones'):
        raise FormatError('Invalid VG skeleton size')
    strides = (1, 72, 2, 1, 1, 48, 8, 16, 35)
    tables = []
    end = 256
    for index, stride in enumerate(strides):
        offset, count = pairs[index * 2 : index * 2 + 2]
        if offset != end:
            raise FormatError('VG writer profile contains overlapping or noncontiguous tables')
        r.range(offset, count * stride)
        tables.append((offset, count))
        end = offset + count * stride
    if end != length:
        raise FormatError('VG tables leave unaccounted payload bytes')
    (
        (bone_at, bones),
        (mesh_at, meshes),
        (index_at, index_count),
        (vertex_at, vertex_bytes),
        (extra_at, extra_bytes),
        (_, unknown_count),
        (lod_at, lods),
        (weight_at, weights),
        (strip_at, strips),
    ) = tables
    from .modern_geometry import _check_metadata, STREAMING_METADATA_PROFILE

    metadata_at = tables[5][0]
    _check_metadata(r.slice(metadata_at, unknown_count * 48), STREAMING_METADATA_PROFILE)
    bone_map = list(r.slice(bone_at, bones))
    if len(set(bone_map)) != bones or any(b >= bone_count for b in bone_map):
        raise FormatError('VG global bone map is duplicate or outside the skeleton')
    # The first mesh of a LOD is a uint16.
    if not 1 <= lods <= limit('lods') or meshes > 65535 or strips != meshes:
        raise FormatError('VG LOD, mesh or strip counts are invalid')
    mesh_cursor = 0
    for at in r.array(lod_at, lods, 8):
        first, count, switch = r.unpack('HHf', at)
        if first != mesh_cursor or count != unknown_count or not math.isfinite(switch):
            raise FormatError('VG LOD mesh ranges or switch distance are invalid')
        mesh_cursor += count
    if mesh_cursor != meshes:
        raise FormatError('VG LODs do not cover all mesh records')
    vertex_cursor = index_cursor = weight_cursor = extra_cursor = 0
    total_vertices = 0
    float_frame_hash = hashlib.sha256()
    zero_normals = 0
    for identity, at in enumerate(r.array(mesh_at, meshes, 72)):
        flags, *fields = r.unpack('Q16i', at)
        vo, stride, vertices, unused, eo, eb, io, indices, wo, wc, so, sc, *tail = fields
        if min(vo, stride, vertices, eo, eb, io, indices, wo, wc, so, sc) < 0 or vertices > 65536:
            raise FormatError('VG mesh has negative or excessive ranges')
        expected_flags = 0x2000A41 | (0x5000 if bone_count > 1 else 0)
        if float_frame:
            expected_flags = (expected_flags & ~0xF00) | 0x900
        if packed_positions:
            expected_flags = (expected_flags & ~3) | 2
        position_bytes = 8 if packed_positions else 12
        expected_stride = (
            position_bytes
            + 12
            + (24 if float_frame else 0)
            + (8 if bone_count > 1 else 0)
            + (4 if flags & 0x10 else 0)
            + (8 if flags & 0x200000000 else 0)
        )
        if vertices:
            if flags & ~(0x10 | 0x200000000) != expected_flags or stride != expected_stride:
                raise FormatError('VG mesh vertex profile or stride is invalid')
        elif flags or stride:
            raise FormatError('Empty VG mesh has a nonempty vertex format')
        if unused or any(tail) or so != identity or sc != 1:
            raise FormatError('VG mesh strip ownership or reserved fields are invalid')
        if (vo, io, wo, eo) != (vertex_cursor, index_cursor, weight_cursor, extra_cursor):
            raise FormatError('VG mesh stream ranges overlap or leave gaps')
        if (
            vo + vertices * stride > vertex_bytes
            or io + indices > index_count
            or wo + wc > weights
            or eo + eb > extra_bytes
        ):
            raise FormatError('VG mesh exceeds a declared stream')
        if wc != (vertices if bone_count > 1 else 0) or eb % 4 or indices % 3:
            raise FormatError('VG mesh skin or triangle count is invalid')
        for position in r.array(index_at + io * 2, indices, 2):
            if r.u16(position) >= vertices:
                raise FormatError('VG triangle references an absent mesh vertex')
        for position in r.array(vertex_at + vo, vertices, stride or 1):
            if not packed_positions:
                r.finite(position, 3, field='VG float position')
            if bone_count > 1:
                first, second, b0, b1, b2, last = r.unpack('2H4B', position + position_bytes)
                influences = last + 1
                palette_count = bones or bone_count
                if first > 32767 or b0 >= palette_count:
                    raise FormatError('VG skin weight or bone palette reference is invalid')
                if extended_weights or native_skin:
                    if influences > 16 or b1 >= palette_count or b2:
                        raise FormatError('VG extended skin influence metadata is invalid')
                    middle = max(0, influences - 2)
                    if second * 4 + middle * 4 > eb:
                        raise FormatError('VG extended skin reference escapes its mesh weight stream')
                    total = first
                    for extra in r.array(extra_at + eo + second * 4, middle, 4, maximum=14):
                        weight, bone = r.unpack('hH', extra)
                        if weight < 0 or bone >= palette_count:
                            raise FormatError('VG extended skin weight or bone is invalid')
                        total += weight
                    if total > 32767 or (influences == 1 and b0 != b1):
                        raise FormatError('VG extended skin residual weight is invalid')
                else:
                    if influences > 3 or second > 32767 or first + second > 32767 or eb:
                        raise FormatError('VG three-influence skin weights are invalid')
                    if any(b >= palette_count for b in (b0, b1, b2)[:influences]):
                        raise FormatError('VG skin references an absent bone palette entry')
                    if influences == 1 and second:
                        raise FormatError('VG single-influence skin weight is invalid')
            normal = position + position_bytes + (8 if bone_count > 1 else 0)
            if float_frame:
                r.finite(normal, 3, field='VG float normal')
            elif (r.u32(normal) >> 29) & 3 == 3:
                raise FormatError('VG packed normal uses an invalid dominant axis')
            uv = normal + (12 if float_frame else 4) + (4 if flags & 0x10 else 0)
            uv_components = 4 if flags & 0x200000000 else 2
            r.finite(uv, uv_components, field='VG UV coordinates')
            if float_frame:
                tangent = uv + uv_components * 4
                r.finite(tangent, 4, field='VG float tangent')
                float_frame_hash.update(r.slice(normal, 12))
                float_frame_hash.update(r.slice(tangent, 16))
                zero_normals += int(all(value == 0 for value in r.unpack('3f', normal)))
        strip = r.unpack('4ihB4i', strip_at + identity * 35)
        if strip != (indices, 0, vertices, 0, bones or bone_count, 1, 0, 0, 0, 0):
            raise FormatError('VG strip disagrees with its mesh ownership')
        vertex_cursor += vertices * stride
        index_cursor += indices
        weight_cursor += wc
        extra_cursor += eb
        total_vertices += vertices
    if (vertex_cursor, index_cursor, weight_cursor, extra_cursor) != (vertex_bytes, index_count, weights, extra_bytes):
        raise FormatError('VG mesh records leave unaccounted stream data')
    return {
        'profile': 'VG1 float-position',
        'lods': lods,
        'meshes': meshes,
        'vertices': total_vertices,
        'indices': index_count,
        'bone_map_count': bones,
        'normal_tangent_profile': normal_tangent_profile,
        'float_frame_sha256': float_frame_hash.hexdigest() if float_frame else None,
        'zero_normal_vertices': zero_normals if float_frame else None,
    }
