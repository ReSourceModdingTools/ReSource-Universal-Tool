"""Independent, bounded Source vertex inputs and Season 3 vertex-group writer.

The public intermediate representation retains source strip boundaries and emits
one triangle list per mesh. No original converter code is used at runtime.
"""

from array import array
from dataclasses import dataclass, field
from itertools import chain
import math
import struct
import sys
from .format_profiles import studio, studio_shift_from


class GeometryError(ValueError):
    pass


def unpack(data, fmt, offset):
    size = struct.calcsize('<' + fmt)
    if offset < 0 or offset + size > len(data):
        raise GeometryError(f'Out-of-range {fmt} at 0x{offset:x} (file {len(data)} bytes)')
    return struct.unpack_from('<' + fmt, data, offset)


def span(data, offset, count, stride):
    if count < 0 or offset < 0 or offset + count * stride > len(data):
        raise GeometryError(f'Invalid array at 0x{offset:x}: count={count}, stride={stride}')
    return range(offset, offset + count * stride, stride)


@dataclass(frozen=True)
class Vertex:
    position: tuple
    normal: tuple
    uv: tuple
    tangent: tuple
    weights: tuple
    bones: tuple
    color: bytes | None = None
    uv2: tuple | None = None
    legacy_weights: bytes | None = None
    source_vertex_index: int | None = field(default=None, compare=False)
    source_normal_offset: int | None = field(default=None, compare=False)


@dataclass
class VertexData:
    checksum: int
    lod_counts: tuple
    vertices: list
    fixups: list

    def lod(self, level):
        if not 0 <= level < len(self.lod_counts):
            raise GeometryError('LOD outside VVD range')
        order = []
        if self.fixups:
            for lod, first, count in self.fixups:
                if lod >= level:
                    order.extend(range(first, first + count))
        else:
            order = range(self.lod_counts[level])
        result = [self.vertices[i] for i in order]
        # Respawn v53 fixtures can retain cumulative header counts after bodygroup
        # duplication. Fixup records define the actual concatenated LOD; the
        # model hierarchy independently checks its total in build_geometry.
        return result


def _vvd_layout(data, checksum, vvc, colors, uv2, vvw):
    """The checked header: checksum, LOD counts, fixups and the offsets of the vertex, tangent, color, UV2 and extra weight tables."""
    if data[:4] != b'IDSV':
        raise GeometryError('Expected IDSV vertex data')
    version, stored, lods = unpack(data, 'iIi', 4)
    if version != 4 or not 1 <= lods <= 8:
        raise GeometryError(f'Unsupported VVD version/LOD count: {version}/{lods}')
    if checksum is not None and stored != checksum & 0xFFFFFFFF:
        raise GeometryError('VVD checksum differs from model')
    counts = unpack(data, '8i', 16)[:lods]
    nfix, fixoff, vertoff, tanoff = unpack(data, '4i', 48)
    if min(counts) < 0 or any(a < b for a, b in zip(counts, counts[1:])):
        raise GeometryError('VVD LOD counts are negative or increasing')
    fixes = [unpack(data, '3i', p) for p in span(data, fixoff, nfix, 12)]
    for lod, first, count in fixes:
        if not 0 <= lod < lods or min(first, count) < 0 or first + count > counts[0]:
            raise GeometryError('Invalid VVD fixup')
    coloroff = uv2off = None
    if colors or uv2:
        if vvc is None or vvc[:4] != b'IDCV':
            raise GeometryError('Vertex color/UV2 flags require IDCV companion')
        vcversion, vccheck, vclods = unpack(vvc, 'iIi', 4)
        if (vcversion, vccheck, vclods) != (1, stored, lods):
            raise GeometryError('VVC version/checksum/LOD count mismatch')
        if unpack(vvc, '8i', 16)[:lods] != counts:
            raise GeometryError('VVC vertex counts differ from VVD')
        coloroff, uv2off = unpack(vvc, '2i', 48)
        if colors:
            span(vvc, coloroff, counts[0], 4)
        if uv2:
            span(vvc, uv2off, counts[0], 8)
    span(data, tanoff, counts[0], 16)
    extra_offset = None
    if vvw is not None:
        vvw_checksum, vvw_version = unpack(vvw, 'Ii', 0)
        if vvw_checksum != stored or vvw_version != 1:
            raise GeometryError('VVW checksum/version mismatch')
        extra_offset = unpack(vvw, 'i', 40)[0]
        if extra_offset < 44 or extra_offset > len(vvw) or (len(vvw) - extra_offset) % 4:
            raise GeometryError('VVW weight-data offset/size is invalid')
    return stored, counts, fixes, vertoff, tanoff, coloroff, uv2off, extra_offset


def vvd_summary(data, checksum=None, vvc=None, colors=False, uv2=False):
    """(whether a normal is zero, the lowest and the highest position on each axis) of the vertices parse_vvd reads.

    Whole columns are checked at once, so no vertex record is made. Only a file with something unusual in it goes
    through parse_vvd, which accepts it or says what is wrong with which vertex.
    """
    _, counts, _, vertoff, tanoff, *_ = _vvd_layout(data, checksum, vvc, colors, uv2, None)
    count = counts[0]
    span(data, vertoff, count, 48)
    if not count:
        return False, (), ()
    table = data[vertoff : vertoff + 48 * count]
    floats, tangents = array('f', table), array('f', data[tanoff : tanoff + 16 * count])
    if sys.byteorder != 'little':
        floats.byteswap(), tangents.byteswap()
    columns = [floats[at::12] for at in (*range(3), *range(4, 12))]
    w0, w1, w2, *position = columns[:6]
    # 32-bit floats cannot overflow a sum of 64-bit ones, so a sum is finite only when every value in it is.
    plain = all(math.isfinite(sum(column)) for column in (*columns[3:], tangents))
    if plain:
        for n, *weights in zip(table[15::48], w0, w1, w2):
            if not 1 <= n <= 3 or not 0 <= min(active := weights[:n]) <= max(active) <= 1 or abs(sum(active) - 1) > 0.002:
                plain = False
                break
    if not plain:
        parse_vvd(data, checksum, vvc, colors, uv2)
    zero = 0.0 in columns[6] and (0.0, 0.0, 0.0) in zip(*columns[6:9])
    return zero, tuple(map(min, position)), tuple(map(max, position))


def parse_vvd(data, checksum=None, vvc=None, colors=False, uv2=False, *, packed_weights=False, vvw=None):
    stored, counts, fixes, vertoff, tanoff, coloroff, uv2off, extra_offset = _vvd_layout(data, checksum, vvc, colors, uv2, vvw)
    vertices, epsilon, finite = [], 2**-20, math.isfinite
    span(data, vertoff, counts[0], 48)
    # The whole tables are unpacked at once: a model has tens of thousands of vertices, and this runs for each of them.
    rows = struct.iter_unpack('<3f4B8f', memoryview(data)[vertoff : vertoff + 48 * counts[0]])
    tangents = struct.iter_unpack('<4f', memoryview(data)[tanoff : tanoff + 16 * counts[0]])
    for i, ((w0, w1, w2, b0, b1, b2, n, *values), tangent) in enumerate(zip(rows, tangents)):
        p = vertoff + 48 * i
        bones = (b0, b1, b2)[:n]
        if packed_weights:
            if not 1 <= n <= 16:
                raise GeometryError(f'Vertex {i}: native packed weight count must be 1..16')
            quantized = unpack(data, '3h', p)[: min(n, 3)]
            active = tuple(w / 32767 for w in quantized)
            if n > 3:
                if extra_offset is None:
                    raise GeometryError(f'Vertex {i}: {n} weights require VVW companion')
                first = unpack(data, 'i', p + 8)[0]
                if first < 0:
                    raise GeometryError('VVW weight index is negative')
                external = [unpack(vvw, 'hh', q) for q in span(vvw, extra_offset + first * 4, n - 3, 4)]
                if any(not 0 <= b <= 255 for _, b in external):
                    raise GeometryError('VVW bone index exceeds admitted byte-index skeleton')
                active += tuple(w / 32767 for w, _ in external)
                bones += tuple(b for _, b in external)
        elif not 1 <= n <= 3:
            raise GeometryError(f'Vertex {i}: unsupported weight count {n}; extended weights require another profile')
        else:
            active = (w0, w1, w2)[:n]
            if not 0 <= min(active) <= max(active) <= 1:
                # Shipped R2 floats can exceed [0,1] by one float32 ULP. Clamp
                # only that roundoff; malformed/nonfinite weights still fail below.
                active = tuple(min(1.0, max(0.0, w)) if finite(w) and -epsilon <= w <= 1 + epsilon else w for w in active)
        if any(not finite(w) or w < 0 or w > 1 for w in active) or abs(sum(active) - 1) > 0.002:
            raise GeometryError(f'Vertex {i}: invalid skin weights {active}')
        # 32-bit floats cannot overflow this sum, so it is finite only when each of them is.
        if not finite(sum(values) + sum(tangent)):
            raise GeometryError(f'Vertex {i}: non-finite geometry')
        color = bytes(vvc[coloroff + 4 * i : coloroff + 4 * i + 4]) if colors else None
        second_uv = unpack(vvc, '2f', uv2off + 8 * i) if uv2 else None
        vertices.append(
            Vertex(
                tuple(values[:3]),
                tuple(values[3:6]),
                tuple(values[6:]),
                tangent,
                active,
                bones,
                color,
                second_uv,
                bytes(data[p : p + 16]),
                i,
                p + 28,
            )
        )
    return VertexData(stored, counts, vertices, fixes)


@dataclass
class StripGroup:
    vertex_ids: tuple
    indices: tuple
    strips: list
    flags: int


@dataclass
class VtxLod:
    switch_point: float
    meshes: list


@dataclass
class VtxData:
    checksum: int
    lod_count: int
    bodyparts: list
    material_replacements: list


def _vtx_record_sizes(data, source_version):
    """(strip group, strip) record sizes of a VTX file.

    Newer compilers put 8 more bytes in both, and a model of version 49 can come from either kind. The file does not say
    which, but with the wrong size its tables run out of the file or into each other.
    """
    known = [
        (studio('vtx_stripgroup_size', version), studio('vtx_strip_size', version)) for version in (source_version, 48, 49)
    ]
    for group_size, strip_size in dict.fromkeys(known):
        tables = []

        def table(at, count, size):
            found = span(data, at, count, size)
            if count:
                tables.append((at, at + count * size))
            return found

        try:
            lod_count, body_count, body_at = unpack(data, 'i', 20)[0], *unpack(data, '2i', 28)
            for bp in span(data, body_at, body_count, 8):
                models, at = unpack(data, '2i', bp)
                for mp in span(data, bp + at, models, 8):
                    for lp in span(data, mp + unpack(data, 'i', mp + 4)[0], lod_count, 12):
                        meshes, at = unpack(data, '2i', lp)
                        for me in span(data, lp + at, meshes, 9):
                            groups, at = unpack(data, '2i', me)
                            for gp in table(me + at, groups, group_size):
                                vertices, vertex_at, indices, index_at, strips, strip_at = unpack(data, '6i', gp)
                                table(gp + vertex_at, vertices, 9)
                                table(gp + index_at, indices, 2)
                                table(gp + strip_at, strips, strip_size)
        except GeometryError:
            continue
        tables = sorted(set(tables))
        if all(first[1] <= second[0] for first, second in zip(tables, tables[1:])):
            return group_size, strip_size
    return known[0]


def parse_vtx(data, checksum=None, source_version=49):
    version = unpack(data, 'i', 0)[0]
    if version != 7:
        raise GeometryError(f'Unsupported VTX version {version}')
    stored, nlod, replacement, nb, boff = unpack(data, 'I4i', 16)
    if checksum is not None and stored != checksum & 0xFFFFFFFF:
        raise GeometryError('VTX checksum differs from model')
    if not 1 <= nlod <= 8:
        raise GeometryError('VTX LOD count outside 1..8')
    replacements = []
    if replacement:
        for p in span(data, replacement, nlod, 8):
            n, off = unpack(data, '2i', p)
            entries = []
            for q in span(data, p + off, n, 6):
                material, nameoff = unpack(data, 'hi', q)
                start = q + nameoff
                if start < 0 or start >= len(data):
                    raise GeometryError('VTX replacement string outside file')
                end = data.find(b'\0', start)
                if end < 0:
                    raise GeometryError('Unterminated VTX replacement name')
                entries.append((material, data[start:end].decode('utf-8', 'surrogateescape')))
            replacements.append(entries)
    bodyparts = []
    sgsize, stripsize = _vtx_record_sizes(data, source_version)
    topology = sgsize == studio('vtx_stripgroup_size', 49)
    for bp in span(data, boff, nb, 8):
        nm, moff = unpack(data, '2i', bp)
        models = []
        for mp in span(data, bp + moff, nm, 8):
            mlods, loff = unpack(data, '2i', mp)
            if mlods != nlod:
                raise GeometryError('VTX model LOD count mismatch')
            lods = []
            for lp in span(data, mp + loff, nlod, 12):
                nmesh, meshoff, switch = unpack(data, '2if', lp)
                meshes = []
                for me in span(data, lp + meshoff, nmesh, 9):
                    nsg, sgoff, flags = unpack(data, '2iB', me)
                    # Bits 1 and 2 only say that the mesh is teeth or eyes. Compilers leave the byte of an empty mesh unset.
                    if nsg and flags & ~3:
                        raise GeometryError(f'Unsupported VTX mesh feature flags 0x{flags:x}')
                    groups = []
                    for gp in span(data, me + sgoff, nsg, sgsize):
                        nv, vo, ni, io, ns, so, gf = unpack(data, '6iB', gp)
                        # Bit 4 marks vertices that a face shape can move. They are stored in the neutral shape.
                        if topology and unpack(data, 'i', gp + 25)[0]:
                            raise GeometryError(
                                'VTX subdivision topology has no verified native triangle-list mapping; bake tessellation into explicit triangles and recompile'
                            )
                        # Whole tables at once: a model has hundreds of thousands of them.
                        span(data, gp + vo, nv, 9), span(data, gp + io, ni, 2)
                        vids = tuple(chain.from_iterable(struct.iter_unpack('<4xH3x', memoryview(data)[gp + vo : gp + vo + 9 * nv])))
                        idx = struct.unpack_from(f'<{ni}H', data, gp + io)
                        if idx and max(idx) >= nv:
                            raise GeometryError('VTX index references vertex outside strip group')
                        strips = []
                        for sp in span(data, gp + so, ns, stripsize):
                            sn, si, sv, svo, bones, sf, nbc, bc = unpack(data, '4ihB2i', sp)
                            if min(sn, si, sv, svo, nbc) < 0 or si + sn > ni or svo + sv > nv:
                                raise GeometryError('Invalid VTX strip range')
                            if sf != 1 or sn % 3:
                                raise GeometryError(f'Only triangle-list strips are supported (flags 0x{sf:x})')
                            if topology and unpack(data, 'i', sp + 27)[0]:
                                raise GeometryError(
                                    'VTX strip topology has no verified native triangle-list mapping; bake tessellation into explicit triangles and recompile'
                                )
                            # Bone changes are irrelevant after remapping via VVD global bone IDs,
                            # but validate the full input range before accepting it.
                            span(data, sp + bc, nbc, 8)
                            strips.append((sn, si, sv, svo, bones, sf))
                        covered = sorted((s[1], s[1] + s[0]) for s in strips)
                        if covered and (
                            covered[0][0] != 0
                            or covered[-1][1] != ni
                            or any(a[1] != b[0] for a, b in zip(covered, covered[1:]))
                        ):
                            raise GeometryError('VTX strips do not partition index data')
                        if ni and not strips:
                            raise GeometryError('VTX indices have no strips')
                        groups.append(StripGroup(vids, idx, strips, gf))
                    meshes.append(groups)
                lods.append(VtxLod(switch, meshes))
            models.append(lods)
        bodyparts.append(models)
    return VtxData(stored, nlod, bodyparts, replacements)


@dataclass
class GeometryMesh:
    vertices: list
    indices: list
    source_path: tuple


@dataclass
class GeometryLod:
    meshes: list
    switch_point: float


def build_geometry(model, vvd, vtx):
    """Model requires bodyparts[].models[].meshes[].lod_counts, and bone_count."""
    if vtx.lod_count != len(vvd.lod_counts) or len(model.bodyparts) != len(vtx.bodyparts):
        raise GeometryError('Model/VTX/VVD hierarchy or LOD count mismatch')
    if any(vtx.material_replacements):
        raise GeometryError('Per-LOD material replacements cannot be represented by this target profile')
    result = []
    for level in range(vtx.lod_count):
        source_vertices = vvd.lod(level)
        cursor = 0
        meshes = []
        switches = set()
        for b, (body, vb) in enumerate(zip(model.bodyparts, vtx.bodyparts)):
            if len(body.models) != len(vb):
                raise GeometryError('Model/VTX bodypart model count mismatch')
            for m, (submodel, vm) in enumerate(zip(body.models, vb)):
                vl = vm[level]
                switches.add(vl.switch_point)
                if len(submodel.meshes) != len(vl.meshes):
                    raise GeometryError('Model/VTX mesh count mismatch')
                for k, (mesh, groups) in enumerate(zip(submodel.meshes, vl.meshes)):
                    count = mesh.lod_counts[level]
                    vertices, indices = [], []
                    for group in groups:
                        base = len(vertices)
                        if group.vertex_ids and max(group.vertex_ids) >= min(count, len(source_vertices) - cursor):
                            raise GeometryError('VTX original vertex ID outside model mesh')
                        vertices.extend([source_vertices[cursor + vid] for vid in group.vertex_ids])
                        if any(max(bones, default=0) >= model.bone_count for bones in {v.bones for v in vertices[base:]}):
                            raise GeometryError('Vertex bone ID outside model skeleton')
                        for strip in group.strips:
                            n, first, *_ = strip
                            indices.extend([base + i for i in group.indices[first : first + n]])
                    if len(vertices) > 65536:
                        raise GeometryError('Target mesh exceeds 16-bit index capacity')
                    meshes.append(GeometryMesh(vertices, indices, (b, m, k)))
                    cursor += count
        if cursor != len(source_vertices):
            raise GeometryError(
                f'Model LOD {level} accounts for {cursor} vertices, VVD contains {len(source_vertices)}'
            )
        if len(switches) > 1:
            raise GeometryError('Different model LOD switch distances cannot be preserved in a single VG LOD')
        result.append(GeometryLod(meshes, next(iter(switches), 0.0)))
    return result


def pack_normal_tangent(normal, tangent):
    """Encode unit normal by dominant axis, tangent by angle in its local basis."""
    if len(normal) != 3 or len(tangent) != 4 or not all(map(math.isfinite, (*normal, *tangent))):
        raise GeometryError('Normal and tangent require finite float3/float4 components')
    length = math.hypot(*normal)
    if not length or not math.isfinite(length):
        raise GeometryError(f'Normal must have a finite nonzero direction; source vector={normal!r}')
    n = x, y, z = normal[0] / length, normal[1] / length, normal[2] / length
    ax, ay, az = abs(x), abs(y), abs(z)
    axis = (0 if ax >= az else 2) if ax >= ay else (1 if ay >= az else 2)
    largest, others = (ax, ay, az)[axis], ((y, z), (z, x), (x, y))[axis]
    quantized = [min(511, max(0, int(256 + 255 * other / largest))) for other in others]
    if n[2] < -0.9999:
        u, v = (0, -1, 0), (-1, 0, 0)
    else:
        d = 1 / (1 + z)
        u, v = (1 - x * x * d, -x * y * d, -x), (-x * y * d, 1 - y * y * d, -y)
    t0, t1, t2, _ = tangent
    angle = math.atan2(sum((t0 * v[0], t1 * v[1], t2 * v[2])), sum((t0 * u[0], t1 * u[1], t2 * u[2]))) % math.tau
    turn = int(angle * 1023 / math.tau) & 1023
    return (
        ((tangent[3] < 0) << 31)
        | (axis << 29)
        | ((n[axis] < 0) << 28)
        | (quantized[0] << 19)
        | (quantized[1] << 10)
        | turn
    )


def matching_face_normals(vertices, indices):
    """Recover zero normals only from exact seam duplicates on the same plane."""
    missing = {i for i, v in enumerate(vertices) if v.normal == (0.0, 0.0, 0.0)}
    if not missing or len(indices) % 3:
        return {}
    positions = {vertices[i].position for i in missing}
    candidates = {}
    for v in vertices:
        if v.position in positions and abs(math.hypot(*v.normal) - 1.0) < 1e-5:
            candidates.setdefault(v.position, set()).add(v.normal)
    if not candidates:
        return {}
    result = {}
    for start in range(0, len(indices), 3):
        triangle = indices[start : start + 3]
        affected = missing.intersection(triangle)
        if not affected:
            continue
        if any(i < 0 or i >= len(vertices) for i in triangle):
            raise GeometryError('Mesh index outside vertices')
        a, b, c = (vertices[i].position for i in triangle)
        # Clockwise front faces. Require agreement across all incident triangles.
        x, y, z = (u - v for u, v in zip(c, a))
        p, q, r = (u - v for u, v in zip(b, a))
        face = (y * r - z * q, z * p - x * r, x * q - y * p)
        length = math.hypot(*face)
        longest = max(math.dist(a, b), math.dist(b, c), math.dist(c, a))
        reliable = length > 1e-5 * longest**2
        for i in affected:
            v = vertices[i]
            matches = {
                n
                for n in candidates.get(v.position, ())
                if reliable
                and math.dist(n, tuple(t / length for t in face)) < 1e-5
                and abs(sum(s * t for s, t in zip(n, v.tangent))) < 1e-5
            }
            result[i] = result.get(i, matches) & matches
    return {i: min(normals) for i, normals in result.items() if len(normals) == 1}


def face_normals(vertices, indices):
    """Normals for vertices that have none, from the faces that use them, weighted by area.

    A vertex that only collapsed faces use takes the normal of a vertex at the same place, else of its own
    face, else straight up: nothing of it is ever drawn, but the packed encoding needs a direction.
    """
    missing = {i for i, v in enumerate(vertices) if not math.hypot(*v.normal)}
    if not missing:
        return {}
    sums = {i: [0.0, 0.0, 0.0] for i in missing}
    neighbours = {}
    for start in range(0, len(indices) - 2, 3):
        triangle = indices[start : start + 3]
        affected = missing.intersection(triangle)
        if not affected:
            continue
        a, b, c = (vertices[i].position for i in triangle)
        x, y, z = (u - v for u, v in zip(c, a))
        p, q, r = (u - v for u, v in zip(b, a))
        face = (y * r - z * q, z * p - x * r, x * q - y * p)
        for i in affected:
            sums[i] = [s + t for s, t in zip(sums[i], face)]
            neighbours.setdefault(i, []).extend(j for j in triangle if j not in missing)
    places = {vertices[i].position for i in missing}
    same = {}
    for i, v in enumerate(vertices):
        if v.position in places and i not in missing:
            same.setdefault(v.position, v.normal)
    result = {}
    for i, total in sums.items():
        length = math.hypot(*total)
        if length:
            result[i] = tuple(t / length for t in total)
        else:
            near = next((vertices[j].normal for j in neighbours.get(i, ())), (0.0, 0.0, 1.0))
            result[i] = same.get(vertices[i].position, near)
    return result


def encode_vg(
    lods,
    bone_count,
    *,
    extended_weights=False,
    native_skin=False,
    packed_positions=False,
    density_report=None,
    normal_tangent_profile="packed",
):
    """Serialize VG rev1 with float positions and explicitly quantized skin data.

    Float positions avoid the target's lossy fixed-point position representation.
    Normal/tangent and skin weights use the native target quantization.
    """
    if normal_tangent_profile not in ('packed', 'float32'):
        raise GeometryError('Unknown native normal/tangent profile')
    float_frame = normal_tangent_profile == 'float32'
    if not 1 <= len(lods) <= 8:
        raise GeometryError('Target requires 1..8 LODs')
    allmeshes = [mesh for lod in lods for mesh in lod.meshes]
    if len(allmeshes) > 65535:
        raise GeometryError('Target mesh count exceeds 16-bit LOD references')
    if density_report is not None and not isinstance(density_report, dict):
        raise GeometryError('Texture-density report destination must be a dictionary')
    from .texture_density import build_texture_density

    mesh_metadata, generated_density = build_texture_density(lods)
    bone_ids = sorted({b for mesh in allmeshes for v in mesh.vertices for b in v.bones}) if bone_count > 2 else []
    if bone_ids and max(bone_ids) > 255:
        raise GeometryError('Target bone IDs exceed byte capacity')
    mapping = {b: i for i, b in enumerate(bone_ids)} if bone_ids else {i: i for i in range(bone_count)}
    weight_data = bytearray()
    extra_weights = bytearray()
    vertex_data = bytearray()
    indices = []
    mesh_records = []
    strip_records = []
    lod_records = []
    mesh_cursor = 0
    for lod_index, lod in enumerate(lods):
        lod_records.append(struct.pack('<HHf', mesh_cursor, len(lod.meshes), lod.switch_point))
        for mesh in lod.meshes:
            flags = 0x2000A41  # float position, native normal/tangent, UV1, runtime marker bits
            if float_frame:
                flags = (flags & ~0xF00) | 0x900
            if packed_positions:
                flags = (flags & ~3) | 2
            if bone_count > 1:
                flags |= 0x5000
            if mesh.vertices and mesh.vertices[0].color is not None:
                flags |= 0x10
            if mesh.vertices and mesh.vertices[0].uv2 is not None:
                flags |= 0x200000000
            stride = (
                (20 if packed_positions else 24)
                + (24 if float_frame else 0)
                + (8 if bone_count > 1 else 0)
                + (4 if flags & 0x10 else 0)
                + (8 if flags & 0x200000000 else 0)
            )
            if not mesh.vertices:
                flags = stride = 0
            vo, io, wo = len(vertex_data), len(indices), len(weight_data) // 16
            extra_start = len(extra_weights)
            repairs = matching_face_normals(mesh.vertices, mesh.indices) if float_frame and bone_count == 1 else {}
            if not float_frame:
                repairs = face_normals(mesh.vertices, mesh.indices)
                if density_report is not None and repairs:
                    density_report['normals_from_faces'] = density_report.get('normals_from_faces', 0) + len(repairs)
            for vertex_index, vertex in enumerate(mesh.vertices):
                if (vertex.color is not None) != bool(flags & 0x10) or (vertex.uv2 is not None) != bool(
                    flags & 0x200000000
                ):
                    raise GeometryError('Inconsistent per-mesh color/UV2 presence')
                if packed_positions:
                    quantized = [round((axis + bias) * 1024) for axis, bias in zip(vertex.position, (1024, 1024, 2048))]
                    if any(not 0 <= value < limit for value, limit in zip(quantized, (1 << 21, 1 << 21, 1 << 22))):
                        raise GeometryError(
                            'Position exceeds the S3 packed shader range; select a verified float-position material route'
                        )
                    vertex_data += struct.pack('<Q', quantized[0] | quantized[1] << 21 | quantized[2] << 42)
                else:
                    vertex_data += struct.pack('<3f', *vertex.position)
                if bone_count > 1:
                    w = list(vertex.weights) + [0.0] * 3
                    bones = [mapping[b] for b in vertex.bones] + [0] * 3
                    if not 1 <= len(vertex.bones) <= 16 or len(vertex.bones) != len(vertex.weights):
                        raise GeometryError('Inconsistent vertex skin influence arrays')
                    if extended_weights or native_skin:
                        entry = (len(extra_weights) - extra_start) // 4
                        if entry > 65535:
                            raise GeometryError('Per-mesh extended weight index exceeds uint16 capacity')
                        vertex_data += struct.pack(
                            '<2H4B',
                            round(w[0] * 32767),
                            entry,
                            bones[0],
                            bones[len(vertex.bones) - 1],
                            0,
                            len(vertex.bones) - 1,
                        )
                        for influence in range(1, len(vertex.bones) - 1):
                            extra_weights += struct.pack('<hH', round(w[influence] * 32767), bones[influence])
                        if extended_weights:
                            if vertex.legacy_weights is None:
                                raise GeometryError('Native packed conversion requires original legacy weight record')
                            weight_data += vertex.legacy_weights
                        else:
                            weight_data += struct.pack(
                                '<3f4B', *w[:3], *(list(vertex.bones) + [0] * 3)[:3], len(vertex.bones)
                            )
                    else:
                        if len(vertex.bones) > 3:
                            raise GeometryError(
                                'More than three influences require explicit native extended-weight mode'
                            )
                        vertex_data += struct.pack(
                            '<2H4B', int(w[0] * 32767), int(w[1] * 32767), *bones[:3], len(vertex.bones) - 1
                        )
                        weight_data += struct.pack(
                            '<3f4B', *w[:3], *(list(vertex.bones) + [0] * 3)[:3], len(vertex.bones)
                        )
                if float_frame:
                    if (
                        len(vertex.normal) != 3
                        or len(vertex.tangent) != 4
                        or not all(math.isfinite(x) for x in (*vertex.normal, *vertex.tangent))
                    ):
                        raise GeometryError('Float normal/tangent requires finite float3/float4 source fields')
                    vertex_data += struct.pack('<3f', *repairs.get(vertex_index, vertex.normal))
                else:
                    try:
                        packed_normal = pack_normal_tangent(repairs.get(vertex_index, vertex.normal), vertex.tangent)
                    except GeometryError as refused:
                        raise GeometryError(
                            f'LOD{lod_index} source mesh{mesh.source_path}, output vertex{vertex_index}, indexed={vertex_index in mesh.indices}, source VVD vertex={vertex.source_vertex_index}, float3 normal field offset={vertex.source_normal_offset} (VVD-relative): {refused}'
                        ) from refused
                    vertex_data += struct.pack('<I', packed_normal)
                if flags & 0x10:
                    vertex_data += vertex.color
                vertex_data += struct.pack('<2f', *vertex.uv)
                if flags & 0x200000000:
                    vertex_data += struct.pack('<2f', *vertex.uv2)
                if float_frame:
                    # Native input-layout order: normal, color, all UVs, tangent.
                    vertex_data += struct.pack('<4f', *vertex.tangent)
            if len(vertex_data) - vo != stride * len(mesh.vertices):
                raise GeometryError('Internal vertex-stride mismatch')
            indices.extend(mesh.indices)
            if mesh.indices and (min(mesh.indices) < 0 or max(mesh.indices) >= len(mesh.vertices)):
                raise GeometryError('Mesh index outside vertices')
            strip_records.append(
                struct.pack(
                    '<4ihB4i', len(mesh.indices), 0, len(mesh.vertices), 0, len(bone_ids) or bone_count, 1, 0, 0, 0, 0
                )
            )
            mesh_records.append(
                struct.pack(
                    '<Q16i',
                    flags,
                    vo,
                    stride,
                    len(mesh.vertices),
                    0,
                    extra_start,
                    len(extra_weights) - extra_start,
                    io,
                    len(mesh.indices),
                    wo,
                    len(mesh.vertices) if bone_count > 1 else 0,
                    mesh_cursor,
                    1,
                    0,
                    0,
                    0,
                    0,
                )
            )
            mesh_cursor += 1
    data = bytearray(256)
    header_pairs = []

    def add(payload, count):
        header_pairs.extend((len(data), count))
        data.extend(payload)

    add(bytes(bone_ids), len(bone_ids))
    add(b''.join(mesh_records), len(mesh_records))
    add(struct.pack('<' + 'H' * len(indices), *indices), len(indices))
    add(vertex_data, len(vertex_data))
    add(extra_weights, len(extra_weights))
    unknown_count = len(lods[0].meshes)
    if any(len(lod.meshes) != unknown_count for lod in lods):
        raise GeometryError('Target requires matching mesh counts across LODs')
    add(mesh_metadata, unknown_count)
    add(b''.join(lod_records), len(lods))
    add(weight_data, len(weight_data) // 16)
    add(b''.join(strip_records), len(strip_records))
    struct.pack_into('<4s3I18Q', data, 0, b'0tVG', 1, 0, len(data), *header_pairs)
    if density_report is not None:
        density_report.update(generated_density)
    return bytes(data)
