"""Original Source53 embedded convex collision reader; field evidence in docs.

This structure is separate from the external PHY and old per-triangle BVH2.
"""

from dataclasses import dataclass
import math
from pathlib import Path
import struct
import sys

from .format_profiles import limit, studio, studio_shift_from


class CollisionError(ValueError):
    pass


@dataclass(frozen=True)
class CollisionSection:
    source_index: int
    vertices: tuple
    faces: tuple
    triangles: tuple
    triangle_edge_masks: tuple
    planes: tuple
    raw_edges: bytes
    raw_vertices: bytes
    # Nonzero only when the caller authorized a bounded plane reconciliation.
    plane_error: float = 0.0


@dataclass(frozen=True)
class CollisionBinding:
    bone: int | None
    section_indices: tuple
    contents: int
    surface: bytes


@dataclass(frozen=True)
class CollisionModel:
    sections: tuple
    bindings: tuple
    source_offset: int
    static_count: int


EMBEDDED_HULLS = 53  # from this version on a model holds its hulls itself
HULL_TOLERANCE = 0.001  # how far a corner may move onto the grid of the target where that grid is fine enough
METRE = 1 / 0.0254  # a Valve PHY stores metres, a model inches


def _float32(value):
    return struct.unpack('<f', struct.pack('<f', value))[0]


def physics_file(source, data):
    """The PHY bytes whose hulls are the collision of this model: of the file beside it, else those inside it."""
    from .input_files import read_input
    from .model import embedded_companions

    beside = Path(source).with_suffix('.phy')
    return read_input(beside) if beside.is_file() else embedded_companions(data).get('physics', b'')


def _physics_solids(physics):
    """The hulls of each solid of a PHY file, as (corners, triangles) in the axes and units of a model."""
    from .physics import parse_s3_physics, parse_valve_physics

    if struct.unpack_from('<2i', physics, 0) == (20, 1):  # Season 3's own form already has the units of a model
        return [
            [
                (hull['vertices'], [(side[0], *side[i : i + 2]) for side in hull['sides'] for i in range(1, len(side) - 1)])
                for hull in group['solids']
            ]
            for group in parse_s3_physics(physics)['groups']
        ]
    return [
        [
            ([tuple(_float32(METRE * x) for x in (v[0], v[2], -v[1])) for v in ledge['vertices']], ledge['triangles'])
            for ledge in solid['ledges']
            if not ledge['flags'] & 3  # joins other ledges, no hull of its own
        ]
        for solid in parse_valve_physics(physics)['surfaces']
    ]


def _hull(index, vertices, sides):
    """The hull with these corners and triangles."""
    used = sorted({i for triangle in sides for i in triangle})
    place = {}
    for i in used:  # 2 corners at the same place are 1 corner
        place.setdefault(vertices[i], len(place))
    triangles = [tuple(place[vertices[i]] for i in triangle) for triangle in sides]
    triangles = [t for t in triangles if len(set(t)) == 3]
    corners = tuple(place)
    if len(corners) < 4 or len(triangles) < 4:
        raise CollisionError(f'Hull {index} of the PHY file is flat')
    middle = [sum(v[k] for v in corners) / len(corners) for k in range(3)]
    planes, faces = [], []
    for a, b, c in triangles:
        u = [corners[b][k] - corners[a][k] for k in range(3)]
        v = [corners[c][k] - corners[a][k] for k in range(3)]
        normal = [u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]]
        length = math.hypot(*normal)
        if not length:
            raise CollisionError(f'Hull {index} of the PHY file has a flat side')
        normal = [x / length for x in normal]
        if sum(normal[k] * (middle[k] - corners[a][k]) for k in range(3)) > 0:
            b, c, normal = c, b, [-x for x in normal]
        faces.append((a, b, c))
        planes.append((*normal, sum(normal[k] * corners[a][k] for k in range(3))))
    return CollisionSection(index, corners, tuple(faces), tuple(faces), (7,) * len(faces), tuple(planes), b'', b'')


def physics_collision(data, physics):
    """The collision of a model whose hulls are in its PHY file: every version before 53, and a finished model.

    Titanfall 2 writes the same hulls into the model: a solid with the name of a bone is the collision of that bone,
    any other solid that of the whole model.
    """
    from . import shared_scripts  # noqa: F401
    from model_break_pieces import _blocks, property_text

    version = struct.unpack_from('<i', data, 4)[0]
    solids = _physics_solids(physics)
    names = {}
    for kind, rows in _blocks(property_text(physics)):
        if kind == 'solid':
            fields = {key: value for key, value, *_ in rows}
            names[int(fields.get('index', len(names)))] = fields.get('name', '')

    def text(at):
        end = data.find(b'\0', at) if 0 < at < len(data) else -1
        return bytes(data[at:end]) if end >= 0 else b''

    def surface(base, field):
        relative = struct.unpack_from('<i', data, base + field)[0]
        return text(base + relative) if relative else b''

    count, start = struct.unpack_from('<2i', data, 160 - studio_shift_from(54, version))
    stride = studio('bone_stride', version)
    if not 0 <= count <= limit('bones') or start < 0 or start + count * stride > len(data):
        raise CollisionError('The bones of the model are outside the file')
    bones = {}
    for index in range(count):
        at = start + index * stride
        bones.setdefault(text(at + struct.unpack_from('<i', data, at)[0]).decode('latin-1').casefold(), index)
    sections, groups = [], {}
    for index, solid in enumerate(solids):
        bone = bones.get(names.get(index, '').casefold())
        for hull in solid:
            groups.setdefault(bone, []).append(len(sections))
            sections.append(_hull(len(sections), *hull))
    whole = surface(0, studio('surfaceprop_index', version))
    bindings = []
    for bone, indices in sorted(groups.items(), key=lambda row: -1 if row[0] is None else row[0]):
        at = None if bone is None else start + bone * stride
        bindings.append(
            CollisionBinding(
                bone,
                tuple(indices),
                struct.unpack_from('<I', data, studio('contents', version) if bone is None else at + studio('bone_contents', version))[0],
                whole if bone is None else surface(at, studio('bone_surfaceprop', version)) or whole,
            )
        )
    return CollisionModel(tuple(sections), tuple(bindings), 0, len(groups.get(None, ())))


def source_collision(data, physics=b'', *, position_tolerance=0.0):
    """The hulls of a Source or Titanfall model, which are inside it or in its PHY file."""
    if struct.unpack_from('<i', data, 4)[0] >= EMBEDDED_HULLS:
        return parse_source53_collision(data, position_tolerance=position_tolerance)
    return physics_collision(data, physics) if physics else CollisionModel((), (), 0, 0)


def source_tree_fields(data):
    """Offset of a Source model's per-triangle tree fields (pointer, nodes, leaves, vertices), or None.

    Version 53 has them in its header. Version 52 has the same 4 fields in the second header.
    """
    version = struct.unpack_from('<I', data, 4)[0] if data[:4] == b'IDST' and len(data) >= 472 else 0
    if version == 53:
        return 408
    secondary = struct.unpack_from('<i', data, 400)[0] if version == 52 else 0
    if not secondary:
        return None
    if not 0 < secondary <= len(data) - 48:
        raise CollisionError('Source52 secondary header exceeds its source extent')
    return secondary + 32


def clear_collision_references(data):
    """Copy of a Source model that names no collision of its own; the reader of the original keeps it all.

    Only version 53 has convex sections and the bone fields that select them.
    """
    result = bytearray(data)
    fields = source_tree_fields(data)
    if fields is not None:
        struct.pack_into('<4i', result, fields, 0, 0, 0, 0)
    if struct.unpack_from('<I', data, 4)[0] != 53:
        return result
    count, offset = struct.unpack_from('<2I', data, 160)
    if offset + count * 244 > len(data):
        raise CollisionError('Invalid Source53 skeleton during collision omission')
    struct.pack_into('<2i', result, 460, 0, 0)
    for index in range(count):
        struct.pack_into('<2H', result, offset + index * 244 + 212, 65535, 0)
    return result


def omit_source_collision(data):
    """Clear model and bone collision references under explicit omission policy.

    Only the temporary metadata seed changes. Geometry/animation readers retain
    the original source bytes and hitboxes are independent of these structures.
    """
    if len(data) < 472 or data[:4] != b'IDST' or struct.unpack_from('<I', data, 4)[0] not in (52, 53):
        raise CollisionError('Collision omission requires a Source52 or Source53 model')
    return clear_collision_references(data)


def source53_plane_error(data):
    """Largest disagreement between the stored planes and vertices of a model's own hulls.

    The reader bounds what it accepts by the size of each hull, so a broken hull still raises.
    """
    if bytes(data[:4]) != b'IDST' or struct.unpack_from('<i', data, 4)[0] != 53:
        return 0.0
    sections = parse_source53_collision(data, position_tolerance=sys.float_info.max).sections
    return math.nextafter(max((s.plane_error for s in sections), default=0.0), math.inf)


def parse_source53_collision(data, *, position_tolerance=0.0):
    """Read bounded sections and reconstruct their closed polygon boundaries.

    Preserve every plane and raw edge/vertex record in the IR, including bevel
    planes that are not surface polygons. No target encoding is implied here.
    """
    if type(position_tolerance) not in (int, float) or not math.isfinite(position_tolerance) or position_tolerance < 0:
        raise CollisionError('Collision position tolerance must be finite and nonnegative')
    data = bytes(data)

    def raw(at, n):
        if at < 0 or n < 0 or at + n > len(data):
            raise CollisionError(f'Collision range outside source: 0x{at:x}+{n}')
        return data[at : at + n]

    def get(fmt, at):
        return struct.unpack('<' + fmt, raw(at, struct.calcsize('<' + fmt)))

    def text(base, field):
        relative = get('i', base + field)[0]
        if not relative:
            return b''
        at = base + relative
        raw(at, 1)
        end = data.find(b'\0', at)
        if end < 0:
            raise CollisionError('Unterminated collision surface name')
        return data[at:end]

    if raw(0, 4) != b'IDST' or get('i', 4)[0] != 53:
        raise CollisionError('Embedded convex section reader requires actual Source53 IDST')
    offset, static_count = get('ii', 460)
    count, bones = get('ii', 160)
    if not 0 <= count <= limit('bones'):
        raise CollisionError(f'The model has {count} bones and the format holds {limit("bones")}')
    if static_count < 0 or static_count and (offset < 0 or offset + static_count * 20 > len(data)):
        raise CollisionError(f'The file has no room for its {static_count} collision sections')
    raw(bones, count * 244)
    bindings = []
    if static_count:
        bindings.append(CollisionBinding(None, tuple(range(static_count)), get('I', 336)[0], text(0, 312)))
    for i in range(count):
        at = bones + i * 244
        first, n = get('HH', at + 212)
        if n:
            if first == 65535 or first + n > 65535:
                raise CollisionError(f'Bone {i}: invalid collision range {first}+{n}')
            bindings.append(CollisionBinding(i, tuple(range(first, first + n)), get('I', at + 204)[0], text(at, 200)))
        elif first not in (0, 65535):
            raise CollisionError(f'Bone {i}: collision index {first} has zero count')
    indices = sorted({j for binding in bindings for j in binding.section_indices})
    if not indices:
        return CollisionModel((), (), offset, static_count)
    if offset <= 0:
        raise CollisionError('Referenced convex collision sections have no source offset at0x1cc')
    table_end = offset + (max(indices) + 1) * 20
    raw(offset, table_end - offset)
    sections = []
    for index in indices:
        at = offset + index * 20
        face_count, plane_count, edge_count, vertex_count, relative = get('5i', at)
        if not (
            4 <= face_count <= 255
            and face_count <= plane_count
            and 6 <= edge_count
            and 4 <= vertex_count <= 255
        ):
            raise CollisionError(f'Collision section {index}: counts outside verified convex profile')
        start = at + relative
        if start < table_end:
            raise CollisionError(f'Collision section {index}: payload overlaps section headers')
        planes = tuple(get('4f', start + i * 16) for i in range(plane_count))
        edge_start = start + plane_count * 16
        edges = raw(edge_start, edge_count * 28)
        vertex_start = edge_start + len(edges)
        vertices = tuple(get('3f', vertex_start + i * 12) for i in range(vertex_count))
        if not all(math.isfinite(x) for row in planes + vertices for x in row):
            raise CollisionError(f'Collision section {index}: nonfinite geometry')
        extent = max(1.0, max(abs(x) for row in vertices for x in row))
        tolerance = extent * 2e-5
        # A caller may authorize a small disagreement between the independently
        # stored planes and vertices. Never relax edge/vector or topology checks.
        # Bound this by the hull size even under a generous conversion policy.
        span = max(max(v[k] for v in vertices) - min(v[k] for v in vertices) for k in range(3))
        budget = min(position_tolerance, span * 1e-3)
        lengths = [math.hypot(*p[:3]) for p in planes]
        if not all(lengths):
            raise CollisionError(f'Collision section {index}: zero plane normal')
        plane_error = 0.0
        adjacency = [{} for _ in range(face_count)]
        for i in range(edge_count):
            values = struct.unpack_from('<6f4B', edges, i * 28)
            # Native source fixtures independently establish FACE,FACE,VERT,VERT.
            # Saved template labels reverse these pairs; do not follow that typo.
            f, g, a, b = values[6:]
            if max(f, g) >= face_count or max(a, b) >= vertex_count or f == g or a == b:
                raise CollisionError(f'Collision section {index}: edge {i} has invalid references')
            if not all(math.isfinite(x) for x in values[:6]):
                raise CollisionError('Nonfinite collision edge')
            if (
                max(abs(values[k] - vertices[a][k]) for k in range(3)) > tolerance
                or max(abs(values[k + 3] - (vertices[b][k] - vertices[a][k])) for k in range(3)) > tolerance
            ):
                raise CollisionError(f'Collision section {index}: edge {i} vectors disagree with vertex references')
            for face in (f, g):
                adjacency[face].setdefault(a, []).append(b)
                adjacency[face].setdefault(b, []).append(a)
        faces = []
        triangles = []
        masks = []
        for i, graph in enumerate(adjacency):
            if len(graph) < 3 or any(len(n) != 2 for n in graph.values()):
                raise CollisionError(f'Collision section {index}: face {i} is not a closed simple polygon')
            first = min(graph)
            loop = [first]
            previous = None
            current = first
            while True:
                following = next(v for v in sorted(graph[current]) if v != previous)
                if following == first:
                    break
                if following in loop:
                    raise CollisionError('Collision face contains a disconnected cycle')
                loop.append(following)
                previous, current = current, following
            if len(loop) != len(graph):
                raise CollisionError('Collision face contains disconnected boundaries')
            normal = planes[i][:3]
            distance = planes[i][3]
            residual = max(abs(sum(normal[k] * vertices[v][k] for k in range(3)) - distance) for v in loop)
            if residual > tolerance:
                if residual > budget * lengths[i]:
                    raise CollisionError(f'Collision section {index}: face {i} disagrees with its plane')
                plane_error = max(plane_error, residual / lengths[i])
            a, b, c = (vertices[v] for v in loop[:3])
            u = [b[k] - a[k] for k in range(3)]
            v = [c[k] - a[k] for k in range(3)]
            cross = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
            orientation = sum(cross[k] * normal[k] for k in range(3))
            if abs(orientation) < 1e-12:
                raise CollisionError('Degenerate collision polygon')
            if orientation < 0:
                loop.reverse()
            faces.append(tuple(loop))
            boundary = {frozenset((a, b)) for a, b in zip(loop, loop[1:] + loop[:1])}
            for j in range(1, len(loop) - 1):
                triangle = (loop[0], loop[j], loop[j + 1])
                triangles.append(triangle)
                masks.append(
                    sum(
                        1 << k
                        for k, (a, b) in enumerate(zip(triangle, triangle[1:] + triangle[:1]))
                        if frozenset((a, b)) in boundary
                    )
                )
        # Euler counts the vertices incident to an edge. Some source tables
        # retain unused interior points. Keep them; the hull must contain them as closely as its own.
        referenced = set().union(*adjacency)
        if len(referenced) - edge_count + face_count != 2:
            raise CollisionError('Collision section fails closed convex Euler invariant')
        concave = False
        for i, normal in enumerate(planes):
            for j, v in enumerate(vertices):
                cut = sum(normal[k] * v[k] for k in range(3)) - normal[3]
                if cut <= tolerance:
                    continue
                # A face point may move by one budget while its decoded
                # distance to the source support stays within one budget.
                # A bevel has no target face and an unused point does not move,
                # so for them only the stored disagreement itself counts.
                allowed = budget * (2 if i < face_count and j in referenced else 1)
                if cut > allowed * lengths[i]:
                    if j in referenced and i < face_count and position_tolerance:
                        concave = True
                        continue
                    raise CollisionError(
                        'Collision section face/bevel plane cuts the reconstructed convex hull within source precision'
                    )
                plane_error = max(plane_error, cut / lengths[i])
        if concave:  # the source's own corners stand out of its own faces: their hull leaves no corner out
            from .bvh import _quantized_convex_hull

            sections.append(_hull(index, *_quantized_convex_hull(tuple(vertices[j] for j in sorted(referenced)))))
            continue
        sections.append(
            CollisionSection(
                index,
                vertices,
                tuple(faces),
                tuple(triangles),
                tuple(masks),
                planes,
                edges,
                raw(vertex_start, vertex_count * 12),
                plane_error,
            )
        )
    return CollisionModel(tuple(sections), tuple(bindings), offset, static_count)
