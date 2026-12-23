"""Original bounded reconstruction of source physical brush halfspaces.

Clipping starts with the native six axial brush faces and retains the source
side identity on each surviving polygon. No render geometry participates.
"""

from dataclasses import dataclass
import math
import struct
from fractions import Fraction
from types import SimpleNamespace


@dataclass(frozen=True)
class PhysicalConvex:
    vertices: tuple
    faces: tuple
    triangles: tuple
    triangle_edge_masks: tuple
    source_sides: tuple
    max_plane_error: float
    collapsed_source_sides: tuple = ()
    cleanup_error: float = 0.0


def _dot(a, b):
    return sum(x * y for x, y in zip(a, b))


def _sub(a, b):
    return tuple(x - y for x, y in zip(a, b))


def _cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def _float3(point):
    try:
        out = struct.unpack('<3f', struct.pack('<3f', *point))
    except (OverflowError, struct.error) as error:
        raise ValueError('Physical brush float32 overflow') from error
    if not all(math.isfinite(x) for x in out):
        raise ValueError('Nonfinite physical brush coordinate')
    return out


def _rounding_error(point, rounded):
    deltas = [abs(Fraction(value) - actual) for value, actual in zip(rounded, point)]
    if not any(deltas):
        return 0.0
    upper = [math.nextafter(float(v), math.inf) if v else 0.0 for v in deltas]
    return math.nextafter(math.hypot(*upper), math.inf)


class _TopologyError(ValueError):
    pass


def weld_budgets(tolerance):
    # Preserve exact float32 vertices first. Reserve most of the caller's
    # displacement allowance for native quantization and edge cleanup.
    yield 0.0
    if tolerance:
        for exponent in range(-12, 0, 2):
            yield math.ldexp(tolerance, exponent)


def recover_convex(planes, *, position_tolerance, remove_collinear_edges=False):
    # Halfspace clipping does not depend on the weld budget; clip once.
    cache = {}
    for weld in weld_budgets(position_tolerance):
        try:
            return _recover_convex(
                planes,
                position_tolerance=position_tolerance,
                remove_collinear_edges=remove_collinear_edges,
                weld=weld,
                cache=cache,
            )
        except ValueError as exc:
            if not weld:
                if not isinstance(exc, _TopologyError):
                    raise
                original = exc
    raise original


def _canon(x, y, z, w):
    # Unique homogeneous form of a rational point: w > 0, gcd 1. Equality of
    # these tuples is equality of the exact rational points.
    if w < 0:
        x, y, z, w = -x, -y, -z, -w
    g = math.gcd(x, y, z, w)
    if g != 1:
        return (x // g, y // g, z // g, w // g)
    return (x, y, z, w)


def _homogeneous(point):
    w = math.lcm(*(c.denominator for c in point))
    return _canon(*(c.numerator * (w // c.denominator) for c in point), w)


def _rational(point):
    w = point[3]
    return (Fraction(point[0], w), Fraction(point[1], w), Fraction(point[2], w))


def _recover_convex(planes, *, position_tolerance, remove_collinear_edges, weld, cache=None):
    """Clip exact source halfspaces, bound explicit float32 reconstruction loss."""
    if (
        type(remove_collinear_edges) is not bool
        or type(position_tolerance) not in (int, float)
        or not math.isfinite(position_tolerance)
        or not 0 <= position_tolerance <= 1
    ):
        raise ValueError('Explicit physical brush position tolerance must be within 0..1 source units')
    if cache is not None and 'clip' in cache:
        planes, faces = cache['clip']
    else:
        planes, faces = _clip_halfspaces(planes)
        if cache is not None:
            cache['clip'] = planes, faces
    return _finish_convex(planes, faces, position_tolerance, remove_collinear_edges, weld)


def _clip_halfspaces(planes):
    if not 6 <= len(planes) <= 10_000_000:
        raise ValueError('Native brush plane count outside bounded source profile')
    for plane in planes:
        if not all(math.isfinite(x) for x in (*plane.normal, plane.distance)) or math.hypot(*plane.normal) == 0:
            raise ValueError('Invalid native brush halfspace')
    # Source float coefficients are exact binary rationals. Exact clipping
    # avoids manufacturing sliver caps from accumulated double roundoff at
    # intersections shared by several planes. No source plane is moved.
    planes = tuple(
        SimpleNamespace(normal=tuple(Fraction(v) for v in p.normal), distance=Fraction(p.distance)) for p in planes
    )
    expected = ((-1.0, 0.0, 0.0), (1.0, 0.0, 0.0), (0.0, -1.0, 0.0), (0.0, 1.0, 0.0), (0.0, 0.0, -1.0), (0.0, 0.0, 1.0))
    if tuple(p.normal for p in planes[:6]) != expected:
        raise ValueError('Native axial brush order is not verified')
    low = tuple(-planes[a * 2].distance for a in range(3))
    high = tuple(planes[a * 2 + 1].distance for a in range(3))
    if any(a >= b for a, b in zip(low, high)):
        raise ValueError('Physical brush has empty axial volume')
    corners = tuple(
        (
            high[0] if i in (1, 2, 5, 6) else low[0],
            high[1] if i in (2, 3, 6, 7) else low[1],
            high[2] if i >= 4 else low[2],
        )
        for i in range(8)
    )
    initial = ((0, 4, 7, 3), (1, 2, 6, 5), (0, 1, 5, 4), (3, 7, 6, 2), (0, 3, 2, 1), (4, 5, 6, 7))
    # Exact rational points carried as canonical integer homogeneous tuples
    # (x, y, z, w). Each halfspace is scaled by a positive integer so its
    # signed distances keep the exact rational signs and zeros. The clipped
    # points are the same rationals as exact Fraction clipping, without
    # per-operation Fraction normalization.
    corners = tuple(_homogeneous(corner) for corner in corners)
    faces = [(side, [corners[i] for i in face]) for side, face in enumerate(initial)]
    # Exact repeated intersections merge by equality; no source plane is moved.
    for side, plane in enumerate(planes[6:], 6):
        coefficients = (*plane.normal, plane.distance)
        scale = math.lcm(*(c.denominator for c in coefficients))
        n0, n1, n2, nd = (c.numerator * (scale // c.denominator) for c in coefficients)
        clipped = []
        flat = []
        cap = []
        for owner, polygon in faces:
            output = []
            distances = [n0 * p[0] + n1 * p[1] + n2 * p[2] - nd * p[3] for p in polygon]
            on_plane = True
            count = len(polygon)
            for i, start in enumerate(polygon):
                j = i + 1 if i + 1 < count else 0
                da = distances[i]
                db = distances[j]
                if da <= 0:
                    output.append(start)
                    if da:
                        on_plane = False
                if (da < 0 < db) or (db < 0 < da):
                    # db * start - da * end lies on the plane: exact homogeneous intersection.
                    end = polygon[j]
                    point = _canon(
                        db * start[0] - da * end[0],
                        db * start[1] - da * end[1],
                        db * start[2] - da * end[2],
                        db * start[3] - da * end[3],
                    )
                    output.append(point)
                    cap.append(point)
                elif da == 0:
                    cap.append(start)
            cleaned = []
            for point in output:
                if not cleaned or cleaned[-1] != point:
                    cleaned.append(point)
            if len(cleaned) > 1 and cleaned[0] == cleaned[-1]:
                cleaned.pop()
            if len(cleaned) >= 3:
                clipped.append((owner, cleaned))
                flat.append(on_plane)
        unique = list(dict.fromkeys(cap))
        if len(unique) >= 3:
            exact = [_rational(p) for p in unique]
            center = tuple(sum(p[a] for p in exact) / len(exact) for a in range(3))
            normal = tuple(x / math.hypot(*plane.normal) for x in plane.normal)
            axis = min(range(3), key=lambda a: abs(normal[a]))
            basis = tuple(float(a == axis) for a in range(3))
            u = _cross(basis, normal)
            length = math.hypot(*u)
            u = tuple(x / length for x in u)
            v = _cross(normal, u)
            keys = []
            for p in exact:
                offset = _sub(p, center)
                keys.append(math.atan2(_dot(offset, v), _dot(offset, u)))
            unique = [unique[i] for i in sorted(range(len(unique)), key=keys.__getitem__)]
            # A coplanar duplicate side must not duplicate the original polygon.
            if not any(flat):
                clipped.append((side, unique))
        faces = clipped
        if len(faces) > 255 or sum(len(p) for _, p in faces) > 10_000_000:
            raise ValueError('Clipped physical brush topology budget exceeded')
        if len(faces) < 4:
            raise ValueError('Physical brush clipped to empty/non-volume shape')
    # Float32 rounding is weld independent; round each exact point once.
    rounded = {}
    error = 0.0
    loops = []
    for side, polygon in faces:
        loop = []
        for p in polygon:
            value = rounded.get(p)
            if value is None:
                point = _rational(p)
                value = rounded[p] = _float3(point)
                error = max(error, _rounding_error(point, value))
            loop.append(value)
        loops.append((side, tuple(loop)))
    return planes, (tuple(loops), error)


def _finish_convex(planes, faces, position_tolerance, remove_collinear_edges, weld):
    faces, error = faces
    vertices = []
    vertex_index = {}
    loops = []
    sides = []
    collapsed = []
    for side, polygon in faces:
        loop = []
        for rounded in polygon:
            index = vertex_index.setdefault(rounded, len(vertices))
            if index == len(vertices):
                vertices.append(rounded)
            if not loop or loop[-1] != index:
                loop.append(index)
        if len(loop) > 1 and loop[0] == loop[-1]:
            loop.pop()
        if len(loop) < 3:
            collapsed.append(side)
            continue
        loops.append(tuple(loop))
        sides.append(side)
    # A convex hull is the convex combination of its vertices. Replacing each
    # vertex by a nearby retained vertex bounds the Hausdorff displacement of
    # their convex hulls by the largest replacement distance. Charge this loss
    # against the caller's existing budget, never against a hidden epsilon.
    cleanup_error = 0.0
    representatives = []
    replacement = {}
    cleanup_budget = weld
    for index, vertex in enumerate(vertices):
        candidate = next((i for i, v in enumerate(representatives) if math.dist(vertex, v) <= cleanup_budget), None)
        if candidate is None:
            candidate = len(representatives)
            representatives.append(vertex)
        replacement[index] = candidate
        cleanup_error = max(cleanup_error, math.dist(vertex, representatives[candidate]))
    cleaned = []
    cleaned_sides = []
    for face, side in zip(loops, sides):
        face = tuple(dict.fromkeys(replacement[i] for i in face))
        if len(face) < 3:
            collapsed.append(side)
            continue
        normal = max(
            (
                _cross(
                    _sub(representatives[face[j]], representatives[face[0]]),
                    _sub(representatives[face[j + 1]], representatives[face[0]]),
                )
                for j in range(1, len(face) - 1)
            ),
            key=lambda v: math.hypot(*v),
        )
        if not math.hypot(*normal):
            collapsed.append(side)
            continue
        cleaned.append(face)
        cleaned_sides.append(side)
    vertices = representatives
    loops = cleaned
    sides = cleaned_sides
    error += cleanup_error
    # A vertex with the same two neighbors in every incident polygon is an
    # edge subdivision, not a three-dimensional corner. Remove it globally so
    # every adjacent face keeps matching edges; charge any nonzero distance to
    # the retained segment against the same reconstruction budget.
    removed = set()
    for index, vertex in (enumerate(vertices) if remove_collinear_edges else ()):
        incident = [face for face in loops if index in face]
        neighbors = {
            frozenset((face[(face.index(index) - 1) % len(face)], face[(face.index(index) + 1) % len(face)]))
            for face in incident
        }
        if len(incident) < 2 or len(neighbors) != 1:
            continue
        pair = next(iter(neighbors))
        if len(pair) != 2:
            continue
        a, b = (vertices[i] for i in pair)
        direction = _sub(b, a)
        squared = _dot(direction, direction)
        if not squared:
            continue
        ratio = _dot(_sub(vertex, a), direction) / squared
        if not 0 <= ratio <= 1:
            continue
        distance = math.dist(vertex, tuple(a[i] + ratio * direction[i] for i in range(3)))
        if distance > cleanup_budget:
            continue
        new_loops = []
        new_sides = []
        for face, side in zip(loops, sides):
            face = tuple(i for i in face if i != index)
            if len(face) < 3:
                collapsed.append(side)
                continue
            new_loops.append(face)
            new_sides.append(side)
        loops = new_loops
        sides = new_sides
        removed.add(index)
        cleanup_error += distance
        error += distance
    used = sorted({index for face in loops for index in face})
    remap = {old: new for new, old in enumerate(used)}
    if not used:
        raise ValueError('Brush cleanup removed every physical vertex')
    orphan_error = max(
        (
            min(math.dist(vertex, vertices[j]) for j in used)
            for i, vertex in enumerate(vertices)
            if i not in remap and i not in removed
        ),
        default=0.0,
    )
    # Do not let removal of a degenerate face hide an unrepresented extremal
    # point. Charge its nearest retained representative against the same cap.
    cleanup_error += orphan_error
    error += orphan_error
    vertices = [vertices[i] for i in used]
    loops = [tuple(remap[i] for i in face) for face in loops]
    if not 4 <= len(vertices) <= 255 or error > position_tolerance:
        raise ValueError('Physical brush vertex count or reconstruction error exceeds explicit limits')
    # Fraction * float and float - Fraction evaluate as float(Fraction) in
    # float arithmetic; converting the exact source coefficients once is
    # bitwise identical.
    violation = max(
        max(0.0, (_dot(n, v) - d) / h)
        for n, d, h in ((tuple(map(float, p.normal)), float(p.distance), math.hypot(*p.normal)) for p in planes)
        for v in vertices
    )
    if violation > position_tolerance:
        raise ValueError('Reconstructed brush escapes source physical halfspaces')
    triangles = []
    masks = []
    edge_owners = {}
    for face, side in zip(loops, sides):
        p = planes[side]
        # Classify the complete polygon, not its largest fan triangle. Float32
        # rounding can reverse a tiny local wedge of an otherwise outward face.
        # Exact rational area avoids cancellation for thin, distant polygons.
        # Float vertices and source coefficients are exact dyadic rationals;
        # positive integer scaling keeps the exact sign of the area test.
        points = [_homogeneous(tuple(Fraction(v) for v in vertices[i])) for i in face]
        scale = math.lcm(*(q[3] for q in points))
        points = [tuple(c * (scale // q[3]) for c in q[:3]) for q in points]
        anchor = points[0]
        areas = [_cross(_sub(points[j], anchor), _sub(points[j + 1], anchor)) for j in range(1, len(points) - 1)]
        normal = tuple(sum(area[a] for area in areas) for a in range(3))
        coefficients = p.normal
        plane_scale = math.lcm(*(c.denominator for c in coefficients))
        if sum(x * c.numerator * (plane_scale // c.denominator) for x, c in zip(normal, coefficients)) <= 0:
            points = [tuple(Fraction(v) for v in vertices[i]) for i in face]
            anchor = points[0]
            areas = [_cross(_sub(points[j], anchor), _sub(points[j + 1], anchor)) for j in range(1, len(points) - 1)]
            normal = tuple(sum(area[a] for area in areas) for a in range(3))
            raise _TopologyError(
                f'Reconstructed brush has reversed/degenerate face: side={side}, '
                f'polygon={[vertices[i] for i in face]}, plane={p}, '
                f'area={tuple(float(v) for v in normal)}, cleanup={cleanup_error}'
            )
        boundary = {frozenset((a, b)) for a, b in zip(face, face[1:] + face[:1])}
        for a, b in zip(face, face[1:] + face[:1]):
            edge_owners.setdefault(frozenset((a, b)), []).append((a, b))
        for j in range(1, len(face) - 1):
            triangle = (face[0], face[j], face[j + 1])
            triangles.append(triangle)
            masks.append(
                sum(
                    1 << k
                    for k, (a, b) in enumerate(zip(triangle, triangle[1:] + triangle[:1]))
                    if frozenset((a, b)) in boundary
                )
            )
    if any(len(owners) != 2 or owners[0] != owners[1][::-1] for owners in edge_owners.values()):
        raise _TopologyError('Reconstructed brush is not a closed oriented hull')
    return PhysicalConvex(
        tuple(vertices),
        tuple(loops),
        tuple(triangles),
        tuple(masks),
        tuple(sides),
        max(error, violation),
        tuple(collapsed),
        cleanup_error,
    )
