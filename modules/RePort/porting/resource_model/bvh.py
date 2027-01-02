"""Original construction of bounded native four-way triangle tree streams.

This module emits stream components; model/table relocation and source collision
interpretation are separate. Layout facts: ReSource binary-detail015 and native
S3 triangle/bounds consumers. No native building implementation is reproduced.
"""

from dataclasses import dataclass
import math
import struct


class _OrderedIndex(list):
    """Insertion-ordered unique list with O(1) index lookup for hashable rows."""

    def __init__(self, kept=()):
        super().__init__(kept)
        self._at = {}
        for index, value in enumerate(self):
            self._at.setdefault(value, index)

    def add(self, value):
        index = self._at.get(value)
        if index is None:
            index = self._at[value] = len(self)
            self.append(value)
        return index


class BVHError(ValueError):
    pass


@dataclass(frozen=True)
class KeptTable:
    """The collision a finished model has already: new trees go behind its own, which keep their bytes."""

    raw: bytes
    trees: int
    contents: tuple
    surfaces: tuple
    solid: int
    shot: int
    bones: tuple


def kept_table(model):
    """The collision block of a finished Season 3 model, or None."""
    base, solid, shot = struct.unpack_from('<i2h', model, 532)
    if not base:
        return None
    raw = bytes(model[base:])
    masks_at, surfaces_at, names_at, trees = struct.unpack_from('<4i', raw)
    if not 16 + 32 * trees <= masks_at <= surfaces_at <= names_at <= len(raw) or trees < 1:
        raise BVHError('The collision of the model is damaged')
    surfaces = []
    for at in range(surfaces_at, names_at - 7, 8):
        flags, identity, mask, name = struct.unpack_from('<hBBi', raw, at)
        begin = names_at + name
        surfaces.append(SurfaceProperty(flags, identity, mask, raw[begin : raw.index(b'\0', begin)]))
    count, bone_at = struct.unpack_from('<2i', model, 160)
    return KeptTable(
        raw,
        trees,
        struct.unpack_from(f'<{(surfaces_at - masks_at) // 4}I', raw, masks_at),
        tuple(surfaces),
        solid,
        shot,
        tuple(struct.unpack_from('<i', model, bone_at + 184 * bone + 180)[0] for bone in range(count)),
    )


@dataclass(frozen=True)
class TriangleTree:
    nodes: bytes
    vertices: bytes
    leaves: bytes
    origin: tuple
    scale: float
    triangle_count: int
    node_count: int


@dataclass(frozen=True)
class FlaggedTriangleTree(TriangleTree):
    group_flags: int


@dataclass(frozen=True)
class SurfaceProperty:
    flags: int
    surface_id: int
    contents_index: int
    name: bytes


@dataclass(frozen=True)
class ConvexLeaf:
    data: bytes
    vertices: tuple
    max_position_error: float
    triangle_count: int
    quantization: dict | None = None


@dataclass(frozen=True)
class ConvexTree(TriangleTree):
    leaf_offsets: tuple
    max_position_error: float
    group_flags: int
    quantization: tuple = ()


def encode_convex_tree(sections, *, surface_indices, position_tolerance, contents_index=0, group_flags):
    """Build type8 hull leaves; caller explicitly chooses group query flags."""
    sections = tuple(sections)
    surfaces = tuple(surface_indices)
    if not sections or len(sections) != len(surfaces):
        raise BVHError('Convex sections require one explicit surface index each')
    if type(group_flags) is not int or not -(1 << 31) <= group_flags < (1 << 31):
        raise BVHError('Collision group flags must fit the native signed32 field')
    payload = bytearray()
    offsets = []
    proxies = []
    errors = []
    precision = []
    triangle_count = 0
    for section, surface in zip(sections, surfaces):
        leaf = encode_convex_leaf(section, surface_index=surface, position_tolerance=position_tolerance)
        payload.extend(bytes((-len(payload)) % 4))
        offsets.append(len(payload))
        payload.extend(leaf.data)
        points = tuple(section.vertices) + leaf.vertices
        low = tuple(min(v[a] for v in points) for a in range(3))
        high = tuple(max(v[a] for v in points) for a in range(3))
        proxies.append((low, high, low))
        errors.append(leaf.max_position_error)
        precision.append(leaf.quantization)
        triangle_count += leaf.triangle_count
    # Reuse our spatial partition and conservative quantized bounds. Proxy
    # triangles describe hull AABBs only and are never serialized as geometry.
    partition = encode_triangle_tree(proxies, edge_masks=[0] * len(proxies), contents_index=contents_index)
    nodes = bytearray(partition.nodes)
    for at in range(0, len(nodes), 64):
        first, second, third, fourth = struct.unpack_from('<4I', nodes, at + 48)
        addresses = [first >> 8, second >> 8, third >> 8, fourth >> 8]
        kinds = [third & 15, (third >> 4) & 15, fourth & 15, (fourth >> 4) & 15]
        for i, kind in enumerate(kinds):
            if kind == 4:
                kinds[i] = 8
                addresses[i] = offsets[addresses[i] // 2] // 4
                if addresses[i] >= 1 << 24:
                    raise BVHError('Convex leaf address exceeds native24-bit DWORD offset')
        struct.pack_into(
            '<4I',
            nodes,
            at + 48,
            (first & 255) | addresses[0] << 8,
            addresses[1] << 8,
            kinds[0] | kinds[1] << 4 | addresses[2] << 8,
            kinds[2] | kinds[3] << 4 | addresses[3] << 8,
        )
    return ConvexTree(
        bytes(nodes),
        b'',
        bytes(payload),
        partition.origin,
        partition.scale,
        triangle_count,
        partition.node_count,
        tuple(offsets),
        max(errors),
        group_flags,
        tuple(precision),
    )


def _f32(value):
    try:
        return struct.unpack('<f', struct.pack('<f', value))[0]
    except (OverflowError, struct.error) as error:
        raise BVHError('Native float32 value is not representable') from error


def _plane(vertices, face):
    a, b, c = (vertices[i] for i in face[:3])
    u = tuple(b[i] - a[i] for i in range(3))
    v = tuple(c[i] - a[i] for i in range(3))
    normal = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
    length = math.hypot(*normal)
    if not length or not math.isfinite(length):
        raise BVHError('Convex representative face is degenerate')
    return tuple(x / length for x in normal), a


def _native_face_valid(vertices, face):
    a, b, c = (vertices[i] for i in face[:3])
    u = tuple(_f32(b[i] - a[i]) for i in range(3))
    v = tuple(_f32(c[i] - a[i]) for i in range(3))
    normal = tuple(_f32(_f32(u[j] * v[k]) - _f32(u[k] * v[j])) for j, k in ((1, 2), (2, 0), (0, 1)))
    if not all(math.isfinite(x) for x in normal) or not any(normal):
        raise BVHError('Convex face collapses or overflows native float32 cross product')


def _convex_scale_candidates(vertices):
    origin = tuple(_f32((min(v[a] for v in vertices) + max(v[a] for v in vertices)) / 2) for a in range(3))
    radius = max(abs(v[a] - origin[a]) for v in vertices for a in range(3))
    if not radius:
        raise BVHError('Convex hull has zero extent')
    exponent = max(-133, math.ceil(math.log2(radius / 32766)))
    legacy = _f32(math.ldexp(1.0, exponent) / 65536)
    ratio = radius / (32766 * 65536)
    tight = _f32(ratio)
    if tight < ratio:
        bits = struct.unpack('<I', struct.pack('<f', tight))[0]
        tight = struct.unpack('<f', struct.pack('<I', bits + 1))[0]
    result = [('power-of-two', legacy)]
    if tight != legacy:
        result.append(('tight-float32', tight))
    if any(not scale or not math.isfinite(scale) for _, scale in result):
        raise BVHError('Convex scale is not representable')
    return origin, tuple(result)


def _convex_quantize(vertices, origin, scale):
    quantum = scale * 65536
    quantized = []
    decoded = []
    for vertex in vertices:
        row = []
        point = []
        for axis, value in enumerate(vertex):
            approx = (value - origin[axis]) / quantum
            near = round(approx)
            candidates = range(max(-32768, near - 1), min(32767, near + 1) + 1)
            options = [
                (
                    abs(_f32(_f32((q << 16) * scale) + origin[axis]) - value),
                    q,
                    _f32(_f32((q << 16) * scale) + origin[axis]),
                )
                for q in candidates
            ]
            if not options:
                raise BVHError('Quantized convex coordinate exceeds signed16')
            _, q, value = min(options)
            row.append(q)
            point.append(value)
        quantized.append(tuple(row))
        decoded.append(tuple(point))
    decoded = tuple(decoded)
    return tuple(quantized), decoded, max(math.dist(a, b) for a, b in zip(vertices, decoded))


def _grid_bound(vertices, origin, scale):
    """Conservative decoded-position error of the signed16 hull grid at this scale."""
    quantum = scale * 65536

    def ulp32(value):
        value = abs(_f32(value))
        bits = struct.unpack('<I', struct.pack('<f', value))[0]
        if bits >= 0x7F7FFFFF:
            raise BVHError('Convex precision bound exceeds finite float32')
        return struct.unpack('<f', struct.pack('<I', bits + 1))[0] - value

    # The native consumer loads an arbitrary float scale at leaf+16 and
    # directly multiplies signed16<<16 then adds float origin. No exponent-only
    # interpretation.
    axis_bounds = []
    for axis in range(3):
        radius = max(abs(v[axis] - origin[axis]) for v in vertices)
        multiply = 0.5 * ulp32(radius + quantum)
        addition = 0.5 * ulp32(max(abs(v[axis]) for v in vertices) + quantum + multiply)
        axis_bounds.append(quantum * 0.5 + multiply + addition)
    return math.hypot(*axis_bounds)


def _convex_precision(vertices, origin, scale, error, policy):
    quantum = scale * 65536
    bound = _grid_bound(vertices, origin, scale)
    if error > bound + max(1.0, bound) * 1e-12:
        raise BVHError('Measured convex displacement exceeds conservative native precision bound')
    return {
        'policy': policy,
        'origin': list(origin),
        'float32_scale': scale,
        'coordinate_step': quantum,
        'conservative_position_error_bound': bound,
        'max_position_error': error,
        'bit_exact': error == 0,
    }


def inspect_convex_precision(sections):
    """Bounded representation diagnostics, not collision or engine admission."""
    sections = tuple(sections)
    rows = []
    for ordinal, section in enumerate(sections):
        vertices = tuple(tuple(v) for v in section.vertices)
        if not 4 <= len(vertices) <= 255 or any(
            len(v) != 3 or any(not math.isfinite(x) or _f32(x) != x for x in v) for v in vertices
        ):
            raise BVHError('Precision diagnostics require4..255 finite source float32 vertices')
        origin, candidates = _convex_scale_candidates(vertices)
        grids = []
        for policy, scale in candidates:
            _, _, error = _convex_quantize(vertices, origin, scale)
            grids.append(_convex_precision(vertices, origin, scale, error, policy))
        rows.append(
            {
                'section': getattr(section, 'source_index', ordinal),
                'vertices': len(vertices),
                'faces': len(section.faces),
                'grids': grids,
            }
        )
    return rows


def _convex_representatives(source_vertices, vertices, faces, position_tolerance, numerical):
    """Choose stable native plane triples without moving a single vertex.

    Keep an admitted original triple byte-for-byte. A skinny failed triple may
    use another outward fan/cyclic triple from the SAME original polygon, only
    when every original convexity/coplanarity/native-float check still passes.
    Counts cap this search to <=2*255 candidates per face; no hull is enlarged.
    """
    representatives = []
    for face_index, face in enumerate(faces):
        candidates = [tuple(face[:3])]
        candidates.extend((face[0], face[j], face[j + 1]) for j in range(1, len(face) - 1))
        candidates.extend((face[j], face[(j + 1) % len(face)], face[(j + 2) % len(face)]) for j in range(len(face)))
        seen = set()
        best_violation = math.inf
        for candidate in candidates:
            if candidate in seen:
                continue
            seen.add(candidate)
            try:
                _native_face_valid(vertices, candidate)
                normal, anchor = _plane(vertices, candidate)
                original, _ = _plane(source_vertices, candidate)
            except BVHError:
                continue
            if sum(a * b for a, b in zip(normal, original)) <= 0:
                continue
            signed = [sum(normal[a] * (v[a] - anchor[a]) for a in range(3)) for v in vertices]
            violation = max(max(signed), max(abs(signed[i]) for i in face))
            best_violation = min(best_violation, violation)
            if violation > position_tolerance + numerical:
                continue
            representatives.append(candidate)
            break
        else:
            raise BVHError(
                f'Quantized hull face{face_index} has no stable outward representative within explicit tolerance {position_tolerance:.9g}; best plane violation {best_violation:.9g}'
            )
    return tuple(representatives)


def _stable_convex_fans(source_vertices, vertices, faces, triangles, masks, representatives=None):
    """Retain polygon boundaries when a source fan's diagonal collapses.

    The repair is restricted to the exact fan/mask stream produced by the
    bounded Source convex parser. It rotates a polygon's fan anchor, never
    deletes a vertex, boundary edge, face or surface triangle. All replacement
    triangles must remain outward and valid in native float32 arithmetic.
    """
    try:
        for triangle in triangles:
            _plane(vertices, triangle)
            _native_face_valid(vertices, triangle)
        return triangles, masks
    except BVHError:
        pass
    expected = []
    rebuilt = []
    for face_index, face in enumerate(faces):
        boundary = {frozenset((a, b)) for a, b in zip(face, face[1:] + face[:1])}

        def fan(loop):
            rows = []
            for j in range(1, len(loop) - 1):
                tri = (loop[0], loop[j], loop[j + 1])
                mask = sum(
                    1 << k for k, (a, b) in enumerate(zip(tri, tri[1:] + tri[:1])) if frozenset((a, b)) in boundary
                )
                rows.append((tri, mask))
            return rows

        expected.extend(fan(face))
        normal, _ = _plane(vertices, representatives[face_index] if representatives is not None else face)
        for pivot in range(len(face)):
            rows = fan(face[pivot:] + face[:pivot])
            try:
                for tri, _ in rows:
                    _plane(source_vertices, tri)
                    outward, _ = _plane(vertices, tri)
                    _native_face_valid(vertices, tri)
                    if sum(a * b for a, b in zip(normal, outward)) <= 0:
                        raise BVHError('Reversed convex fan')
            except BVHError:
                continue
            rebuilt.extend(rows)
            break
        else:
            raise BVHError('Convex polygon has no stable native float32 fan')
    if expected != list(zip(triangles, masks)):
        raise BVHError('Collapsed convex fan does not match the verified source polygon stream')
    return tuple(t for t, m in rebuilt), tuple(m for t, m in rebuilt)


def _convex_grids(vertices, origin, candidates, tolerance):
    """Search signed-16 position grids, rejecting infeasible scales before encoding."""
    yield from candidates
    if not tolerance:
        return
    # Anchor the furthest coordinate to each representable positive grid index.
    # An axis whose nearest decoded value is outside the error ball rules out
    # that scale. The full encoder still checks Euclidean error and topology.
    axes = sorted(
        {(v[a], origin[a]) for v in vertices for a in range(3)}, key=lambda pair: abs(pair[0] - pair[1]), reverse=True
    )
    radius = abs(axes[0][0] - axes[0][1])
    max_step = (1 << 15) - 1
    for steps in range(max_step, 0, -1):
        scale = _f32(radius / (steps * 65536))
        if not scale or any(scale == prior for _, prior in candidates):
            continue
        quantum = scale * 65536
        for value, base in axes:
            n = round((value - base) / quantum)
            if abs(_f32(_f32((n << 16) * scale) + base) - value) > tolerance:
                break
        else:
            yield 'aligned-float32', scale


def _phase_grids(vertices, origin, candidates, tolerance):
    for policy, scale in _convex_grids(vertices, origin, candidates, tolerance):
        yield policy, scale, origin
    if not tolerance:
        return
    axes = [sorted({v[a] - origin[a] for v in vertices}) for a in range(3)]
    span = max(row[-1] - row[0] for row in axes)
    # A translated origin may place the extremes on odd as well as even grid spans.
    for steps in range((1 << 16) - 1, 0, -1):
        scale = _f32(span / (steps * 65536))
        if not scale:
            continue
        q = scale * 65536
        offset = []
        for values, base in zip(axes, origin):
            residues = sorted(x % q for x in values)
            # The complement of the largest gap is the shortest arc containing
            # every vertex. Its midpoint minimizes worst per-axis error.
            width, start = min((q - (b - a), b) for a, b in zip(residues, residues[1:] + [residues[0] + q]))
            if width > 2 * tolerance:
                break
            shift = (start + width / 2) % q
            if shift > q / 2:
                shift -= q
            if round((values[-1] - shift) / q) > 32767:
                shift += q
            offset.append(_f32(base + shift))
        else:
            yield 'translated-float32', scale, tuple(offset)


def _reconcile_planes(vertices, section, tolerance):
    """Split a small support violation between the two source constraints."""
    points = list(vertices)
    for plane in section.planes[: len(section.faces)]:
        length = math.hypot(*plane[:3])
        for i, v in enumerate(points):
            gap = (sum(a * b for a, b in zip(plane, v)) - plane[3]) / length
            if gap > tolerance:
                points[i] = tuple(_f32(v[k] - 0.5 * gap * plane[k] / length) for k in range(3))
    return tuple(points)


def _plane_residual(points, section):
    worst = 0.0
    for i, plane in enumerate(section.planes):
        signed = [sum(a * b for a, b in zip(plane, v)) - plane[3] for v in points]
        error = max(signed)
        if i < len(section.faces):
            error = max(error, max(abs(signed[j]) for j in section.faces[i]))
        worst = max(worst, error / math.hypot(*plane[:3]))
    return worst


def _quantized_convex_hull(vertices):
    """Rebuild boundary topology after quantization, preserving its convex set."""
    from fractions import Fraction

    points = tuple(dict.fromkeys(vertices))
    if len(points) < 4:
        raise BVHError('Quantized convex volume has fewer than four distinct points')
    exact = [tuple(Fraction(x) for x in p) for p in points]

    def sub(a, b):
        return tuple(x - y for x, y in zip(a, b))

    def cross(a, b):
        return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])

    def dot(a, b):
        return sum(x * y for x, y in zip(a, b))

    def side(face, p):
        a, b, c = (exact[i] for i in face)
        return dot(cross(sub(b, a), sub(c, a)), sub(p, a))

    a = 0
    b = max(range(len(points)), key=lambda i: math.dist(points[a], points[i]))
    direction = sub(exact[b], exact[a])
    c = max(
        range(len(points)),
        key=lambda i: dot(cross(direction, sub(exact[i], exact[a])), cross(direction, sub(exact[i], exact[a]))),
    )
    d = max(range(len(points)), key=lambda i: abs(side((a, b, c), exact[i])))
    if not side((a, b, c), exact[d]):
        raise BVHError('Quantized convex volume is coplanar')
    inside = tuple(sum(exact[i][j] for i in (a, b, c, d)) / 4 for j in range(3))

    def outward(face):
        return (face[0], face[2], face[1]) if side(face, inside) > 0 else face

    faces = [outward(f) for f in ((a, b, c), (a, d, b), (a, c, d), (b, d, c))]
    for i, p in enumerate(exact):
        if i in (a, b, c, d):
            continue
        visible = [f for f in faces if side(f, p) > 0]
        if not visible:
            continue
        edges = {}
        for f in visible:
            for x, y in zip(f, f[1:] + f[:1]):
                if (y, x) in edges:
                    del edges[y, x]
                else:
                    edges[x, y] = True
        removed = set(visible)
        faces = [f for f in faces if f not in removed]
        faces.extend(outward((x, y, i)) for x, y in edges)
    used = sorted({i for f in faces for i in f})
    remap = {old: new for new, old in enumerate(used)}
    result = tuple(tuple(remap[i] for i in f) for f in faces)
    if len(result) > 255:
        raise BVHError('Quantized convex hull requires more than255 native face records')
    return tuple(points[i] for i in used), result


def encode_convex_leaf(section, *, surface_index, position_tolerance):
    """Encode native type8 hull geometry with an explicit absolute error cap.

    Native type8 retains representative outward planes for inside/startsolid
    tests and dispatches its surface batches using the same local vertices.
    The tolerance is in source coordinate units and measures Euclidean vertex
    displacement; zero permits only an exactly representable quantized hull.
    """
    if type(position_tolerance) not in (int, float) or not math.isfinite(position_tolerance) or position_tolerance < 0:
        raise BVHError('An explicit finite nonnegative position tolerance is required')
    if type(surface_index) is not int or not 0 <= surface_index < 4096:
        raise BVHError('Invalid convex surface-property index')
    vertices = tuple(tuple(v) for v in section.vertices)
    faces = tuple(tuple(f) for f in section.faces)
    if not 4 <= len(vertices) <= 255 or not 4 <= len(faces) <= 255:
        raise BVHError('Type8 hull vertex/face count must be4..255')
    if any(len(v) != 3 or any(not math.isfinite(x) or _f32(x) != x for x in v) for v in vertices):
        raise BVHError('Convex source vertices must be exact finite float32')
    if any(
        len(f) < 3 or len(set(f)) != len(f) or any(type(i) is not int or not 0 <= i < len(vertices) for i in f)
        for f in faces
    ):
        raise BVHError('Invalid convex face topology')
    reconcile = getattr(section, 'plane_error', 0.0) > 0
    points = _reconcile_planes(vertices, section, position_tolerance) if reconcile else vertices
    origin, candidates = _convex_scale_candidates(points)
    triangles = tuple(section.triangles)
    masks = tuple(section.triangle_edge_masks)
    # Check source evidence before any quantization repair can replace topology.
    from collections import Counter

    boundaries = Counter(frozenset((a, b)) for face in faces for a, b in zip(face, face[1:] + face[:1]))
    marked = Counter(
        frozenset((a, b))
        for tri, mask in zip(triangles, masks)
        for k, (a, b) in enumerate(zip(tri, tri[1:] + tri[:1]))
        if mask & (1 << k)
    )
    if len(masks) != len(triangles) or any(not 0 <= m <= 7 for m in masks) or marked != boundaries:
        raise BVHError('Edge masks disagree with the verified source polygon stream')
    chosen = None
    failures = []
    # Pass 1 honors the explicit tolerance on every grid. Pass 2 runs only when
    # none fits: the signed16 grid itself cannot resolve the hull that finely, so
    # accept the finest base grid whose error stays within its own format bound.
    base_origin = origin
    for relaxed in (False, True):
        if relaxed and (chosen is not None or not position_tolerance):
            break
        grids = (
            sorted(((p, s, base_origin) for p, s in candidates), key=lambda g: g[1])
            if relaxed
            else _phase_grids(points, base_origin, candidates, position_tolerance)
        )
        for policy, scale, origin in grids:
            try:
                quantized, decoded, grid_error = _convex_quantize(points, origin, scale)
                error = max(math.dist(a, b) for a, b in zip(vertices, decoded)) if reconcile else grid_error
                allowed = (
                    max(
                        position_tolerance,
                        _grid_bound(points, origin, scale)
                        + (max(math.dist(a, b) for a, b in zip(points, vertices)) if reconcile else 0.0),
                    )
                    if relaxed
                    else position_tolerance
                )
                if error > allowed:
                    raise BVHError(
                        f'Convex quantization error {error:.9g} exceeds tolerance {allowed:.9g} (explicit {position_tolerance:.9g}, signed16 grid bound)'
                    )
                numerical = max(1.0, max(abs(v[a] - origin[a]) for v in vertices for a in range(3))) * 1e-12
                original_decoded = decoded
                encoded_vertices = vertices
                encoded_faces = faces
                encoded_triangles = triangles
                encoded_masks = masks
                try:
                    if len(set(decoded)) != len(decoded):
                        raise BVHError('Quantized topology changed')
                    representatives = _convex_representatives(vertices, decoded, faces, allowed, numerical)
                    _stable_convex_fans(vertices, decoded, faces, triangles, masks, representatives)
                except BVHError:
                    # Convex hulls of paired points differ by at most their largest
                    # point displacement. Rebuilding topology does not add error.
                    rebuilt, encoded_faces = _quantized_convex_hull(decoded)
                    lookup = {point: q for point, q in zip(decoded, quantized)}
                    quantized = tuple(lookup[point] for point in rebuilt)
                    decoded = rebuilt
                    encoded_vertices = rebuilt
                    encoded_triangles = encoded_faces
                    encoded_masks = (7,) * len(encoded_faces)
                    representatives = _convex_representatives(rebuilt, rebuilt, encoded_faces, allowed, numerical)
                    _stable_convex_fans(
                        rebuilt, rebuilt, encoded_faces, encoded_triangles, encoded_masks, representatives
                    )
                precision = _convex_precision(points, origin, scale, grid_error, policy)
                if relaxed:
                    precision.update(explicit_tolerance=position_tolerance, admitted_by='signed16-grid-bound')
                if reconcile:
                    residual = _plane_residual(original_decoded, section)
                    if residual > position_tolerance:
                        raise BVHError('Decoded hull exceeds source plane tolerance')
                    adjustment = max(math.dist(a, b) for a, b in zip(points, vertices))
                    precision.update(
                        source_plane_error=section.plane_error,
                        decoded_plane_error=residual,
                        max_support_adjustment=adjustment,
                        max_position_error=error,
                        bit_exact=error == 0,
                    )
                    precision['conservative_position_error_bound'] += adjustment
                chosen = (
                    quantized,
                    decoded,
                    error,
                    representatives,
                    precision,
                    encoded_vertices,
                    encoded_faces,
                    encoded_triangles,
                    encoded_masks,
                )
                break
            except BVHError as refused:
                if len(failures) < 3:
                    failures.append(policy + ': ' + str(refused))
    if chosen is None:
        raise BVHError('; '.join(failures))
    quantized, decoded, error, representatives, precision, vertices, faces, triangles, masks = chosen
    if len(triangles) != len(masks) or not triangles:
        raise BVHError('Convex triangle/mask stream is incomplete')
    for triangle, mask in zip(triangles, masks):
        if (
            len(triangle) != 3
            or any(type(i) is not int or not 0 <= i < len(vertices) for i in triangle)
            or len(set(triangle)) != 3
        ):
            raise BVHError('Invalid convex surface triangle')
        if type(mask) is not int or not 0 <= mask < 8:
            raise BVHError('Invalid convex sweep edge mask')
        _plane(vertices, triangle)
    triangles, masks = _stable_convex_fans(vertices, decoded, faces, triangles, masks, representatives)
    ordered = []
    for triangle, mask in zip(triangles, masks):
        if (
            len(triangle) != 3
            or any(type(i) is not int or not 0 <= i < len(vertices) for i in triangle)
            or len(set(triangle)) != 3
        ):
            raise BVHError('Invalid convex surface triangle')
        if type(mask) is not int or not 0 <= mask < 8:
            raise BVHError('Invalid convex sweep edge mask')
        shift = triangle.index(min(triangle))
        rotated = tuple(triangle[shift:]) + tuple(triangle[:shift])
        rotated_mask = ((mask >> shift) | (mask << (3 - shift))) & 7
        _plane(decoded, rotated)
        _native_face_valid(decoded, rotated)
        ordered.append((rotated, rotated_mask))
    ordered.sort(key=lambda item: item[0])
    batches = (len(ordered) + 15) // 16
    if batches > 255:
        raise BVHError('Type8 triangle-batch count exceeds uint8')
    out = bytearray(struct.pack('<4B4f', len(vertices), len(faces), batches, 0, *origin, scale))
    for row in quantized:
        out.extend(struct.pack('<3h', *row))
    for face in representatives:
        out.extend(bytes(face))
    out.extend(bytes((-len(out)) % 4))
    for at in range(0, len(ordered), 16):
        batch = ordered[at : at + 16]
        out.extend(struct.pack('<I', surface_index | (len(batch) - 1) << 12))
        previous = 0
        for (a, b, c), mask in batch:
            out.extend(struct.pack('<I', (a - previous) | (b - a - 1) << 11 | (c - a - 1) << 20 | mask << 29))
            previous = a
    return ConvexLeaf(bytes(out), decoded, error, len(triangles), precision)


def decode_convex_leaf(data, offset=0):
    """Bounded reader for native type8 hulls with triangle and parallelogram batches."""

    def get(fmt, at):
        size = struct.calcsize('<' + fmt)
        if at < 0 or at + size > len(data):
            raise BVHError('Type8 structure exceeds input extent')
        return struct.unpack_from('<' + fmt, data, at)

    vertex_count, face_count, batches, quads, *transform = get('4B4f', offset)
    origin = tuple(transform[:3])
    scale = transform[3]
    if not 4 <= vertex_count <= 255 or not 4 <= face_count <= 255 or not (batches or quads):
        raise BVHError('Unsupported type8 counts')
    if not all(math.isfinite(x) for x in transform) or scale <= 0:
        raise BVHError('Invalid native type8 transform')
    at = offset + 20
    vertices = []
    for i in range(vertex_count):
        quantized = get('3h', at)
        at += 6
        vertex = tuple(_f32(_f32((q << 16) * scale) + origin[a]) for a, q in enumerate(quantized))
        if not all(math.isfinite(x) for x in vertex):
            raise BVHError('Nonfinite decoded type8 vertex')
        vertices.append(vertex)
    faces = []
    for i in range(face_count):
        face = get('3B', at)
        at += 3
        if len(set(face)) != 3 or max(face) >= vertex_count:
            raise BVHError('Invalid type8 representative face indices')
        _plane(vertices, face)
        faces.append(face)
    at = offset + ((at - offset + 3) // 4) * 4
    triangles = []
    masks = []
    surfaces = []
    for i in range(batches):
        header = get('I', at)[0]
        at += 4
        previous = (header >> 16) * 1024
        for j in range(((header >> 12) & 15) + 1):
            word = get('I', at)[0]
            at += 4
            a = previous + (word & 2047)
            b = a + 1 + ((word >> 11) & 511)
            c = a + 1 + ((word >> 20) & 511)
            previous = a
            if max(a, b, c) >= vertex_count:
                raise BVHError('Type8 triangle exceeds local decoded vertex table')
            triangle = (a, b, c)
            _plane(vertices, triangle)
            triangles.append(triangle)
            masks.append(word >> 29)
            surfaces.append(header & 4095)
    parallelograms = []
    corners = []
    quad_masks = []
    quad_surfaces = []
    for i in range(quads):
        header = get('I', at)[0]
        at += 4
        a = (header >> 16) * 1024
        for j in range(((header >> 12) & 15) + 1):
            word = get('I', at)[0]
            at += 4
            a += word & 1023
            shape = (a, a + 1 + ((word >> 10) & 511), a + 1 + ((word >> 19) & 511))
            if max(shape) >= vertex_count:
                raise BVHError('Type8 parallelogram exceeds local decoded vertex table')
            _plane(vertices, shape)
            parallelograms.append(shape)
            # The 4th corner is a position, D = B + C - A, not a vertex index.
            corners.append(tuple(_f32(y + z - x) for x, y, z in zip(*(vertices[k] for k in shape))))
            quad_masks.append(word >> 28)  # AB, BD, DC, CA from bit 0
            quad_surfaces.append(header & 4095)
    return {
        'vertices': tuple(vertices),
        'representative_faces': tuple(faces),
        'triangles': tuple(triangles),
        'edge_masks': tuple(masks),
        'surface_indices': tuple(surfaces),
        'parallelograms': tuple(parallelograms),
        'parallelogram_corners': tuple(corners),
        'parallelogram_edge_masks': tuple(quad_masks),
        'parallelogram_surface_indices': tuple(quad_surfaces),
        'origin': origin,
        'scale': scale,
        'bytes': at - offset,
    }


def encode_bvh_table(trees, *, contents, surfaces, kept=None):
    """Serialize explicit native group/contents/surface metadata and streams.

    Surface flags/IDs are required caller inputs, not guessed from source names.
    Model trace-category and bone bindings remain a separate operation.
    kept: a KeptTable whose trees come first. contents and surfaces then start with its own.
    """
    trees = tuple(trees)
    first = kept.trees if kept else 0
    contents = tuple(contents)
    surfaces = tuple(surfaces)
    if kept and (contents[: len(kept.contents)] != kept.contents or surfaces[: len(kept.surfaces)] != kept.surfaces):
        raise BVHError('The tables must start with those of the collision that is kept')
    if not 1 <= len(trees) <= 32767 - first or not 1 <= len(contents) <= 256 or not 1 <= len(surfaces) <= 4096:
        raise BVHError('Native group/contents/surface table count exceeds supported bounds')
    if any(type(x) is not int or not 0 <= x <= 0xFFFFFFFF for x in contents):
        raise BVHError('Native contents masks require unsigned32 values')
    out = bytearray(16 + 32 * (first + len(trees)))
    contents_at = len(out)
    out.extend(struct.pack('<' + 'I' * len(contents), *contents))
    surface_at = len(out)
    out.extend(bytes(8 * len(surfaces)))
    names_at = len(out)
    for index, surface in enumerate(surfaces):
        if (
            type(surface.flags) is not int
            or not -32768 <= surface.flags <= 32767
            or type(surface.surface_id) is not int
            or not 0 <= surface.surface_id < 256
            or type(surface.contents_index) is not int
            or not 0 <= surface.contents_index < len(contents)
            or not isinstance(surface.name, bytes)
            or b'\0' in surface.name
        ):
            raise BVHError('Invalid explicit native surface metadata')
        relative = len(out) - names_at
        out.extend(surface.name + b'\0')
        struct.pack_into(
            '<hBBi', out, surface_at + 8 * index, surface.flags, surface.surface_id, surface.contents_index, relative
        )

    def aligned(alignment):
        out.extend(bytes((-len(out)) % alignment))

    if kept:
        aligned(64)
        moved = len(out)
        out.extend(kept.raw)
        for index in range(first):
            row = list(struct.unpack_from('<4i4f', kept.raw, 16 + index * 32))
            row[1:4] = (offset + moved for offset in row[1:4])
            struct.pack_into('<4i4f', out, 16 + index * 32, *row)

    for index, tree in enumerate(trees, first):
        if not isinstance(tree, TriangleTree) or len(tree.nodes) != tree.node_count * 64:
            raise BVHError('Invalid native tree stream extents')
        if any(
            struct.unpack_from('<I', tree.nodes, at + 48)[0] & 255 >= len(contents)
            for at in range(0, len(tree.nodes), 64)
        ):
            raise BVHError('Node references a missing contents mask')
        if isinstance(tree, ConvexTree):
            for leaf in tree.leaf_offsets:
                decoded = decode_convex_leaf(tree.leaves, leaf)
                used = decoded['surface_indices'] + decoded['parallelogram_surface_indices']
                if any(i >= len(surfaces) for i in used):
                    raise BVHError('Convex leaf references a missing surface property')
        elif len(tree.leaves) != tree.triangle_count * 8 or any(
            struct.unpack_from('<I', tree.leaves, at)[0] & 4095 >= len(surfaces) for at in range(0, len(tree.leaves), 8)
        ):
            raise BVHError('Triangle stream extent or surface reference is invalid')
        aligned(16)
        vertices_at = len(out)
        out.extend(tree.vertices)
        aligned(4)
        leaves_at = len(out)
        out.extend(tree.leaves)
        aligned(64)
        nodes_at = len(out)
        out.extend(tree.nodes)
        # This explicit profile selects the observed stock float-tree value0.
        # The integer's complete query semantics are not inferred as a format ID.
        struct.pack_into(
            '<4i4f',
            out,
            16 + index * 32,
            getattr(tree, 'group_flags', 0),
            nodes_at,
            vertices_at,
            leaves_at,
            *tree.origin,
            tree.scale,
        )
    if len(out) >= 1 << 31:
        raise BVHError('Native BVH table exceeds signed32 relative address space')
    struct.pack_into('<4i', out, 0, contents_at, surface_at, names_at, first + len(trees))
    return bytes(out)


def bind_source_collision(model, collision, *, mapping):
    """Append native float BVH4 with required explicit metadata/query policy.

    ``selectors`` contain binding-group indices, not source section indices.
    A trace_bit2 selector of -1 requests the native fallback to default.
    """
    if not isinstance(mapping, dict):
        raise BVHError('An explicit collision mapping is required')
    convex = mapping.get('profile') == 'stock-type8-convex'
    required = {'profile', 'semantics', 'group_flags', 'surfaces', 'selectors'} | (
        {'position_tolerance'} if convex else set()
    )
    if set(mapping) != required:
        raise BVHError('Collision mapping has missing or unknown profile fields')
    if convex:
        if mapping['semantics'] != 'convex-volumes':
            raise BVHError('Type8 requires explicit convex-volumes semantics')
        tolerance = mapping['position_tolerance']
        if type(tolerance) not in (int, float) or not math.isfinite(tolerance) or tolerance < 0:
            raise BVHError('Convex position_tolerance must be explicit, finite and nonnegative')
    elif mapping['profile'] != 'stock-float-collision' or mapping['semantics'] != 'triangle-surfaces-only':
        raise BVHError('Type4 profile requires explicit triangle-surfaces-only semantics')
    if type(mapping['group_flags']) is not int or not -(1 << 31) <= mapping['group_flags'] < (1 << 31):
        raise BVHError('Collision group flags must fit the native signed32 field')
    model = bytes(model)
    if len(model) < 548 or model[:8] != b'IDST\x36\0\0\0' or struct.unpack_from('<i', model, 80)[0] != len(model):
        raise BVHError('Expected a complete native S3 model')
    if struct.unpack_from('<i', model, 532)[0]:
        raise BVHError('Existing target BVH collision requires relocation, not replacement')
    count, bone_at = struct.unpack_from('<2i', model, 160)
    if not 0 <= count <= 256 or bone_at < 0 or bone_at + count * 184 > len(model):
        raise BVHError('Target bone table exceeds input')
    bindings = tuple(collision.bindings)
    if not bindings:
        raise BVHError('No referenced source collision groups to bind')
    surfaces_map = mapping['surfaces']
    selectors = mapping['selectors']
    if (
        not isinstance(surfaces_map, dict)
        or not isinstance(selectors, dict)
        or set(selectors) != {'default', 'trace_bit2'}
    ):
        raise BVHError('Explicit surface mapping and both trace selectors are required')
    static = {i for i, binding in enumerate(bindings) if binding.bone is None}
    selected = set()
    for value in selectors.values():
        if type(value) is not int or value not in static | {-1}:
            raise BVHError('Trace selectors must reference static binding groups or -1')
        if value >= 0:
            selected.add(value)
    if selected != static:
        raise BVHError('Trace selectors must preserve every source static collision binding')
    names = {binding.surface.decode('utf8', 'surrogateescape') for binding in bindings}
    if set(surfaces_map) != names:
        raise BVHError('Surface mapping must match every exact source surface identity')
    contents = _OrderedIndex()
    properties = _OrderedIndex()
    trees = []
    bone_groups = {}
    section_map = {s.source_index: s for s in collision.sections}
    group_reports = []
    for group, binding in enumerate(bindings):
        name = binding.surface.decode('utf8', 'surrogateescape')
        metadata = surfaces_map[name]
        if not isinstance(metadata, dict) or set(metadata) != {'flags', 'surface_id'}:
            raise BVHError('Each exact surface mapping requires flags and surface_id only')
        cm = contents.add(binding.contents)
        surface_index = properties.add(SurfaceProperty(metadata['flags'], metadata['surface_id'], cm, binding.surface))
        triangles = []
        masks = []
        sections = []
        for index in binding.section_indices:
            if index not in section_map:
                raise BVHError('Binding references a missing source section')
            section = section_map[index]
            sections.append(section)
            triangles.extend(tuple(section.vertices[i] for i in tri) for tri in section.triangles)
            masks.extend(section.triangle_edge_masks)
        if convex:
            trees.append(
                encode_convex_tree(
                    sections,
                    surface_indices=[surface_index] * len(sections),
                    position_tolerance=tolerance,
                    contents_index=cm,
                    group_flags=mapping['group_flags'],
                )
            )
        else:
            trees.append(
                encode_triangle_tree(
                    triangles,
                    edge_masks=masks,
                    surface_indices=[surface_index] * len(triangles),
                    contents_index=cm,
                    group_flags=mapping['group_flags'],
                )
            )
        if binding.bone is not None:
            if type(binding.bone) is not int or not 0 <= binding.bone < count or binding.bone in bone_groups:
                raise BVHError('Source collision bone mapping is invalid or duplicated')
            bone_groups[binding.bone] = group
        group_reports.append(
            {
                'group': group,
                'bone': binding.bone,
                'source_sections': list(binding.section_indices),
                'triangles': len(triangles),
                'surface': name,
                'contents': binding.contents,
            }
        )
    payload = encode_bvh_table(trees, contents=contents, surfaces=properties)
    out = bytearray(model)
    out.extend(bytes((-len(out)) % 64))
    base = len(out)
    out.extend(payload)
    struct.pack_into('<i2h', out, 532, base, selectors['default'], selectors['trace_bit2'])
    # Source index0/count0 means no bone collision. Once group0 exists it must
    # not accidentally become a reference merely because a seed retained zero.
    for bone in range(count):
        struct.pack_into('<i', out, bone_at + bone * 184 + 180, -1)
    for bone, group in bone_groups.items():
        struct.pack_into('<i', out, bone_at + bone * 184 + 180, group)
    struct.pack_into('<i', out, 80, len(out))
    report = {
        'profile': mapping['profile'],
        'bytes': len(payload),
        'offset': base,
        'groups': group_reports,
        'selectors': dict(selectors),
        'surface_mapping': surfaces_map,
        'positions': 'exact float32',
        'bounds': 'outward-rounded native signed16',
        'edge_masks': 'source polygon boundary edges; introduced triangulation diagonals disabled',
        'policy': 'explicit target surface properties and trace-category selection',
        'semantics': 'triangle-surfaces-only',
        'limitation': 'Convex inside-volume/startsolid/allsolid behavior is not preserved by type4 triangle surfaces',
        'runtime_validation': 'not performed',
    }
    if convex:
        report.update(
            semantics='convex-volumes',
            positions='native signed16 quantization with explicit absolute Euclidean error cap',
            position_tolerance=tolerance,
            max_position_error=max(tree.max_position_error for tree in trees),
            quantization=[row for tree in trees for row in tree.quantization],
            inside_volume='native type8 outward representative plane tests',
            limitation='Quantized hulls approximate source vertices within the explicit tolerance; engine/runtime validation is not performed',
        )
    return bytes(out), report


def bind_model_collision(model, convex, pertri, *, mapping):
    """Bind source geometry/categories under explicit Apex native query policy.

    This preserves decoded positions, winding and resolved surfaces. Source
    trace epsilon/retreat behavior is intentionally not emulated by native data.
    A model that has a tree already keeps it, and gets those whose selector is free.
    """
    from .collision import CollisionModel
    from .collision_bvh2 import DecodedSourceBVH2

    required = {'profile', 'semantics', 'group_flags', 'position_tolerance', 'surfaces', 'pertri_surface_names'}
    if not isinstance(mapping, dict) or set(mapping) not in (required, required | {'replaced_surfaces'}):
        raise BVHError('Combined collision mapping requires exactly its explicit profile/policy/surface fields')
    if mapping['profile'] != 'source53-collision-to-s3' or mapping['semantics'] != 'target-native-query':
        raise BVHError('Combined collision requires explicit source53-collision-to-s3 target-native-query policy')
    if type(mapping['group_flags']) is not int or not -(1 << 31) <= mapping['group_flags'] < (1 << 31):
        raise BVHError('Collision group flags must fit the native signed32 field')
    tolerance = mapping['position_tolerance']
    if type(tolerance) not in (int, float) or not math.isfinite(tolerance) or tolerance < 0:
        raise BVHError('Combined collision tolerance must be finite and nonnegative')
    if not isinstance(convex, CollisionModel) or not isinstance(pertri, DecodedSourceBVH2):
        raise BVHError('Combined collision requires parsed convex and decoded per-triangle records')
    if pertri.present and (pertri.source_version not in (52, 53) or not pertri.triangles):
        raise BVHError('Empty or non-Titanfall per-triangle target representation remains unsupported')
    if not convex.sections and not pertri.present:
        raise BVHError('No referenced source collision geometry')
    model = bytes(model)
    if len(model) < 548 or model[:8] != b'IDST\x36\0\0\0' or struct.unpack_from('<i', model, 80)[0] != len(model):
        raise BVHError('Expected complete S3 model for combined collision binding')
    count, bone_at = struct.unpack_from('<2i', model, 160)
    if not 0 <= count <= 256 or bone_at < 0 or bone_at + 184 * count > len(model):
        raise BVHError('Invalid target bone table')
    kept = kept_table(model)
    if kept and (
        (convex.sections and (kept.solid >= 0 or any(group >= 0 for group in kept.bones)))
        or (pertri.present and kept.shot >= 0)
    ):
        raise BVHError('Existing target BVH cannot be silently replaced')
    first = kept.trees if kept else 0

    def name(raw):
        try:
            result = raw.decode('utf8')
        except (UnicodeError, AttributeError) as error:
            raise BVHError('Collision surface names require exact UTF-8 identity') from error
        if not result:
            raise BVHError('Empty collision surface name is not guessed')
        return result

    word_names = mapping['pertri_surface_names']
    surface_map = mapping['surfaces']
    if not isinstance(word_names, dict) or not isinstance(surface_map, dict):
        raise BVHError('Collision surface policies must be objects')
    words = sorted({tri.surface_result for tri in pertri.triangles})
    if any(type(word) is not int or not 0 <= word <= 65535 for word in words):
        raise BVHError('Invalid source per-triangle surface result')
    if set(word_names) != {str(word) for word in words}:
        raise BVHError('Every used source per-triangle surface word requires exact mapping')
    if any(not isinstance(value, str) or not value for value in word_names.values()):
        raise BVHError('Invalid per-triangle surface identity')
    if '0' in word_names and word_names['0'] != name(pertri.default_surface):
        raise BVHError('Source surface result0 must retain its model-global named surface')
    used_names = {name(binding.surface) for binding in convex.bindings} | set(word_names.values())
    if set(surface_map) != used_names:
        raise BVHError('Target surface policy must cover exactly the referenced collision names')
    replaced = {}
    for row in mapping.get('replaced_surfaces', ()):
        if not isinstance(row, dict) or set(row) != {'source_name', 'target_name'} or row['source_name'] not in surface_map or not row['target_name']:
            raise BVHError('Invalid replaced model surface')
        replaced[row['source_name']] = row['target_name']
    contents = _OrderedIndex(kept.contents if kept else ())
    properties = _OrderedIndex(kept.surfaces if kept else ())
    resolved = {}

    def property_index(label, mask):
        key = (label, mask)
        if key in resolved:
            return resolved[key]
        metadata = surface_map[label]
        if not isinstance(metadata, dict) or set(metadata) != {'flags', 'surface_id'}:
            raise BVHError('Target surface requires explicit flags and surface_id')
        if type(mask) is not int or not 0 <= mask <= 0xFFFFFFFF:
            raise BVHError('Invalid source collision contents mask')
        cm = contents.add(mask)
        native_name = replaced.get(label, label)
        prop = SurfaceProperty(metadata['flags'], metadata['surface_id'], cm, native_name.encode('utf8'))
        resolved[key] = properties.add(prop), cm
        return resolved[key]

    sections = {section.source_index: section for section in convex.sections}
    referenced = {index for binding in convex.bindings for index in binding.section_indices}
    if len(sections) != len(convex.sections) or set(sections) != referenced:
        raise BVHError('Convex bindings do not preserve exactly their referenced sections')
    trees = []
    bone_groups = {}
    static = []
    groups = []
    for binding in convex.bindings:
        label = name(binding.surface)
        prop, cm = property_index(label, binding.contents)
        selected = [sections[i] for i in binding.section_indices]
        tree = encode_convex_tree(
            selected,
            surface_indices=[prop] * len(selected),
            contents_index=cm,
            group_flags=mapping['group_flags'],
            position_tolerance=tolerance,
        )
        group = first + len(trees)
        trees.append(tree)
        if binding.bone is None:
            static.append(group)
        elif type(binding.bone) is not int or not 0 <= binding.bone < count or binding.bone in bone_groups:
            raise BVHError('Invalid or duplicate combined collision bone binding')
        else:
            bone_groups[binding.bone] = group
        groups.append(
            {
                'group': group,
                'kind': 'convex-volume',
                'bone': binding.bone,
                'source_sections': list(binding.section_indices),
                'triangles': tree.triangle_count,
                'max_position_error': tree.max_position_error,
                'quantization': list(tree.quantization),
            }
        )
    if len(static) > 1:
        raise BVHError('Multiple independent static convex categories require an explicit verified selector policy')
    alternate = -1
    surface_rows = []
    if pertri.present:
        triangles = []
        surface_indices = []
        for tri in pertri.triangles:
            if len(tri.indices) != 3 or any(
                type(index) is not int or not 0 <= index < len(pertri.vertices) for index in tri.indices
            ):
                raise BVHError('Decoded per-triangle reference exceeds source vertices')
            try:
                points = tuple(pertri.vertices[index] for index in tri.indices)
            except IndexError as error:
                raise BVHError('Decoded per-triangle reference exceeds source vertices') from error
            prop, cm = property_index(word_names[str(tri.surface_result)], pertri.contents)
            triangles.append(points)
            surface_indices.append(prop)
        alternate = first + len(trees)
        trees.append(
            encode_triangle_tree(
                triangles,
                edge_masks=[7] * len(triangles),
                surface_indices=surface_indices,
                contents_index=cm,
                group_flags=mapping['group_flags'],
            )
        )
        groups.append(
            {
                'group': alternate,
                'kind': 'per-triangle-surface',
                'bone': None,
                'triangles': len(triangles),
                'positions': 'exact native-decoded float32',
                'ignored_source_slots': len(pertri.ignored_slots),
            }
        )
        surface_rows = [
            {
                'source_word': word,
                'name': word_names[str(word)],
                'target_id': surface_map[word_names[str(word)]]['surface_id'],
            }
            for word in words
        ]
    payload = encode_bvh_table(trees, contents=contents, surfaces=properties, kept=kept)
    result = bytearray(model)
    result.extend(bytes((-len(result)) % 64))
    base = len(result)
    result.extend(payload)
    default = static[0] if static else kept.solid if kept else -1
    if kept:
        bone_groups = dict(enumerate(kept.bones)) | bone_groups
        alternate = alternate if alternate >= 0 else kept.shot
    if alternate < 0:
        alternate = default  # A static prop has no fallback, so bullets need the hulls named too.
    struct.pack_into('<i2h', result, 532, base, default, alternate)
    for bone in range(count):
        struct.pack_into('<i', result, bone_at + bone * 184 + 180, bone_groups.get(bone, -1))
    struct.pack_into('<i', result, 80, len(result))
    warnings = []
    if pertri.present:
        warnings = [
            'Target-native query policy: Source barycentric slack0.01 and Source hit-fraction retreat are not emulated by target geometry',
            'Per-triangle geometry uses native target triangle-edge tests; source surface words are material results, not sweep flags',
            'Closest-hit ties and boundary hits follow target tree traversal and engine tests, not bit-exact Source ordering',
            'Target query mask0x2 selects the per-triangle group; exact cross-engine high-detail enum equivalence is not claimed',
        ]
        if pertri.version_auxiliary_word or any(pertri.source_header_words):
            warnings.append(
                'Nonzero BVH2 auxiliary/header spare words are retained in this receipt; the observed point-query consumer does not interpret them'
            )
    for row in surface_rows if pertri.present else ():
        if row['name'] in replaced:
            row['target_name'] = replaced[row['name']]
    for label, used in sorted(replaced.items()):
        warnings.append(
            f'Season 3 has no surface {label!r}. The collision uses {used!r}.'
        )
    return bytes(result), {
        'profile': 'source53-collision-to-s3',
        'semantics': 'target-native-query',
        'offset': base,
        'bytes': len(payload),
        'groups': groups,
        'selectors': {'default': default, 'mask0x2': alternate},
        'pertri_surface_resolution': surface_rows,
        'surface_mapping': surface_map,
        'source_bvh2_header': (
            {'auxiliary_word': pertri.version_auxiliary_word, 'spare_words': list(pertri.source_header_words)}
            if pertri.present
            else None
        ),
        'position_tolerance': tolerance,
        'target_triangle_edge_policy': 'all three triangle boundaries enabled',
        'warnings': warnings,
        'source_query_bit_exact': False,
        'runtime_validation': 'not performed',
    }


def encode_triangle_tree(triangles, *, edge_masks, surface_indices=None, contents_index=0, group_flags=0):
    """Build float3/type4 streams preserving every supplied triangle's winding.

    One polygon leaf holds one triangle. Vertex duplication avoids truncating
    relative triangle indices. Input coordinates must already be exact finite
    float32 values; bounds are rounded outward on a power-of-two grid.
    """
    if type(group_flags) is not int or not -(1 << 31) <= group_flags < (1 << 31):
        raise BVHError("Collision group flags must fit the native signed32 field")
    if type(contents_index) is not int or not 0 <= contents_index < 256:
        raise BVHError('Contents table index exceeds the native eight-bit field')
    triangles = tuple(tuple(tuple(point) for point in tri) for tri in triangles)
    # The 24-bit child index of a node, checked below, is what bounds the triangles.
    if not triangles:
        raise BVHError('Triangle tree requires at least 1 triangle')
    surfaces = tuple(surface_indices) if surface_indices is not None else (0,) * len(triangles)
    if len(surfaces) != len(triangles) or any(type(x) is not int or not 0 <= x < 4096 for x in surfaces):
        raise BVHError('Each triangle requires a twelve-bit surface-property index')
    masks = tuple(edge_masks)
    if len(masks) != len(triangles) or any(type(x) is not int or not 0 <= x < 8 for x in masks):
        raise BVHError('Each triangle requires an explicit three-bit sweep edge mask')
    vertices = bytearray()
    leaves = bytearray()
    for index, tri in enumerate(triangles):
        if len(tri) != 3 or any(len(point) != 3 for point in tri):
            raise BVHError('Each triangle requires three float3 vertices')
        for point in tri:
            try:
                packed = struct.pack('<3f', *point)
            except (OverflowError, struct.error, TypeError) as error:
                raise BVHError('Invalid float3 coordinate') from error
            decoded = struct.unpack('<3f', packed)
            if any(not math.isfinite(x) or x != y for x, y in zip(decoded, point)):
                raise BVHError('Coordinates must preserve exact finite float32 values')
            vertices.extend(packed)
        start = index * 3
        block, remainder = divmod(start, 1024)
        # Decoder adds A to block*1024, then B/C relative to A+1.
        leaves.extend(struct.pack('<II', surfaces[index] | block << 16, remainder | 1 << 20 | masks[index] << 29))
    maximum = max(abs(x) for tri in triangles for point in tri for x in point)
    quantum = math.ldexp(1.0, max(-133, math.ceil(math.log2(maximum / 32766)))) if maximum else 1.0
    scale = quantum / 65536
    try:
        scale32 = struct.unpack('<f', struct.pack('<f', scale))[0]
    except OverflowError as error:
        raise BVHError('Bounds scale exceeds float32') from error
    if scale32 != scale or not scale32:
        raise BVHError('Bounds scale cannot be represented exactly in native float32')
    bounds = []
    for tri in triangles:
        bounds.append(tuple((min(p[a] for p in tri), max(p[a] for p in tri)) for a in range(3)))
    nodes = []

    def combined(ids):
        return tuple((min(bounds[i][a][0] for i in ids), max(bounds[i][a][1] for i in ids)) for a in range(3))

    def build(ids, box=None):
        number = len(nodes)
        nodes.append(None)
        if len(ids) <= 4:
            children = [(4, i * 2, bounds[i]) for i in ids]
        else:
            box = box or combined(ids)
            axis = max(range(3), key=lambda a: box[a][1] - box[a][0])
            ordered = sorted(ids, key=lambda i: (bounds[i][axis][0] + bounds[i][axis][1], i))
            chunks = [ordered[len(ordered) * i // 4 : len(ordered) * (i + 1) // 4] for i in range(4)]
            # Child boxes are computed once and reused by the child's split.
            children = []
            for chunk in chunks:
                chunk_box = combined(chunk)
                children.append((0, build(chunk, chunk_box), chunk_box))
        children.extend([(1, 0, ((0.0, 0.0),) * 3)] * (4 - len(children)))
        node = bytearray(64)
        for a in range(3):
            for c, (_, _, box) in enumerate(children):
                low, high = math.floor(box[a][0] / quantum), math.ceil(box[a][1] / quantum)
                if not -32768 <= low <= high <= 32767:
                    raise BVHError('Conservative bounds exceed signed16 range')
                if not all(math.isfinite(_f32((q << 16) * scale)) for q in (low, high)):
                    raise BVHError('Conservative bounds overflow native float32 decoding')
                # Native SIMD loads four lower shorts then four upper shorts.
                struct.pack_into('<h', node, a * 16 + c * 2, low)
                struct.pack_into('<h', node, a * 16 + 8 + c * 2, high)
        types = [item[0] for item in children]
        indices = [item[1] for item in children]
        if any(i >= 1 << 24 for i in indices):
            raise BVHError('Tree address exceeds native24-bit child index')
        struct.pack_into(
            '<4I',
            node,
            48,
            contents_index | indices[0] << 8,
            indices[1] << 8,
            types[0] | types[1] << 4 | indices[2] << 8,
            types[2] | types[3] << 4 | indices[3] << 8,
        )
        nodes[number] = bytes(node)
        return number

    build(list(range(len(triangles))))
    return FlaggedTriangleTree(
        b''.join(nodes), bytes(vertices), bytes(leaves), (0.0, 0.0, 0.0), scale, len(triangles), len(nodes), group_flags
    )
