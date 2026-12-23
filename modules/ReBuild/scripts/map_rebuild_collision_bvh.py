"""Single-group transport for checkouts without the model porting module.

Contracts from map_world_collision_target._validate_tree/_validate_brush,
map_world_collision_batch.encode_batched_table, and the independent C++
reader in modules/ReBuild/map_world_collision_packet.cpp (convex_leaf and visit).
"""

from dataclasses import dataclass
import math
import struct
from typing import NamedTuple


class SurfaceProperty(NamedTuple):
    flags: int
    surface: int
    contents: int
    name: bytes


@dataclass(frozen=True)
class TriangleTree:
    nodes: bytes
    vertices: bytes
    leaves: bytes
    origin: tuple
    scale: float
    triangle_count: int
    node_count: int


def _f32(x):
    return struct.unpack('<f', struct.pack('<f', x))[0]


def _bounds(points):
    return tuple((min(axis), max(axis)) for axis in zip(*points))


def _nodes(boxes, kind):
    if not 1 <= len(boxes) <= 10_000_000:
        raise ValueError('Invalid native tree size')
    radius = max(abs(x) for box in boxes for pair in box for x in pair)
    if not math.isfinite(radius) or radius > 1e7:
        raise ValueError('Collision coordinates exceed the reader budget')
    step = 2 ** max(0, math.ceil(math.log2(max(1, radius) / 32767)))
    nodes = bytearray()

    def build(ids):
        at = len(nodes)
        nodes.extend(bytes(64))
        box = tuple((min(boxes[i][a][0] for i in ids), max(boxes[i][a][1] for i in ids)) for a in range(3))
        if len(ids) <= 4:
            children = [(kind, 2 * i, boxes[i]) for i in ids]
        else:
            axis = max(range(3), key=lambda a: box[a][1] - box[a][0])
            order = sorted(ids, key=lambda i: (sum(boxes[i][axis]), i))
            children = [build(order[len(ids) * j // 4 : len(ids) * (j + 1) // 4]) for j in range(4)]
        words = [0] * 4
        for lane in range(4):
            tag, index, bounds = children[lane] if lane < len(children) else (1, 0, ((0, 0),) * 3)
            words[lane] |= index << 8
            words[2 + lane // 2] |= tag << (4 * (lane % 2))
            for axis, (lo, hi) in enumerate(bounds):
                offset = at + axis * 16 + lane * 2
                struct.pack_into('<h', nodes, offset, math.floor(lo / step))
                struct.pack_into('<h', nodes, offset + 8, math.ceil(hi / step))
        struct.pack_into('<4I', nodes, at + 48, *words)
        return 0, at // 64, box

    build(range(len(boxes)))
    return bytes(nodes), step / 65536


def encode_triangle_tree(triangles, *, edge_masks):
    nodes, scale = _nodes([_bounds(t) for t in triangles], 4)
    vertices = bytearray()
    leaves = bytearray()
    for i, (triangle, mask) in enumerate(zip(triangles, edge_masks, strict=True)):
        if len(triangle) != 3 or not 0 <= mask <= 7:
            raise ValueError('Invalid type4 triangle')
        for p in triangle:
            vertices.extend(struct.pack('<3f', *p))
        block, delta = divmod(i * 3, 1024)
        leaves.extend(struct.pack('<2I', block << 16, delta | 1 << 20 | mask << 29))
    return TriangleTree(nodes, bytes(vertices), bytes(leaves), (0, 0, 0), scale, len(triangles), len(nodes) // 64)


def _area(points, tri):
    a, b, c = (points[i] for i in tri)
    u = [x - y for x, y in zip(b, a)]
    v = [x - y for x, y in zip(c, a)]
    return math.hypot(*(u[i] * v[i - 1] - v[i] * u[i - 1] for i in range(3)))


def encode_convex_tree(shapes, *, surface_indices, position_tolerance, group_flags):
    if len(shapes) != 1 or surface_indices != [0] or group_flags:
        raise ValueError('Expected 1 unflagged world convex')
    shape = shapes[0]
    nv, nf = len(shape.vertices), len(shape.faces)
    if not 4 <= nv <= 255 or not 4 <= nf <= 255:
        raise ValueError('Convex exceeds native byte counts')
    origin = tuple(_f32((lo + hi) / 2) for lo, hi in _bounds(shape.vertices))
    radius = max(abs(x - y) for p in shape.vertices for x, y in zip(p, origin))
    if not 0 < radius <= 1e7:
        raise ValueError('Invalid convex radius')
    step = 2.0 ** max(-110, math.ceil(math.log2(radius / 32767)))
    quantized = [tuple(round((x - y) / step) for x, y in zip(p, origin)) for p in shape.vertices]
    points = [tuple(_f32(y + q * step) for q, y in zip(p, origin)) for p in quantized]
    if len(set(points)) != nv or any(math.dist(a, b) > position_tolerance for a, b in zip(points, shape.vertices)):
        raise ValueError('Convex vertex collapse or position tolerance exceeded')
    triangles = []
    for tri, mask in zip(shape.triangles, shape.triangle_edge_masks, strict=True):
        if not _area(points, tri):
            raise ValueError('Degenerate quantized convex triangle')
        # Cyclic rotation preserves winding. Move edge bits with their starts.
        j = tri.index(min(tri))
        triangles.append((tri[j:] + tri[:j], ((mask >> j) | (mask << (3 - j))) & 7))
    triangles.sort()
    leaf = bytearray(struct.pack('<4B4f', nv, nf, (len(triangles) + 15) // 16, 0, *origin, step / 65536))
    for p in quantized:
        leaf.extend(struct.pack('<3h', *p))
    for face in shape.faces:
        fan = [(face[0], face[i], face[i + 1]) for i in range(1, len(face) - 1)]
        leaf.extend(max(fan, key=lambda tri: _area(points, tri)))
    leaf.extend(bytes(-len(leaf) % 4))
    for start in range(0, len(triangles), 16):
        batch = triangles[start : start + 16]
        leaf.extend(struct.pack('<I', (len(batch) - 1) << 12))
        previous = 0
        for (a, b, c), mask in batch:
            word = (a - previous) | (b - a - 1) << 11 | (c - a - 1) << 20 | mask << 29
            leaf.extend(struct.pack('<I', word))
            previous = a
    nodes, scale = _nodes([_bounds(points)], 8)
    return TriangleTree(nodes, b'', bytes(leaf), (0, 0, 0), scale, len(triangles), 1)


def decode_convex_leaf(data, offset=0):
    def read(fmt):
        nonlocal at
        if at < 0 or at + struct.calcsize(fmt) > len(data):
            raise ValueError('Truncated convex')
        row = struct.unpack_from(fmt, data, at)
        at += struct.calcsize(fmt)
        return row

    at = offset
    nv, nf, batches, quads = read('<4B')
    origin = read('<3f')
    (scale,) = read('<f')
    if nv < 4 or nf < 4 or not (batches or quads) or not 0 < scale < math.inf:
        raise ValueError('Invalid convex header')
    vertices = tuple(tuple(_f32(x + q * 65536 * scale) for x, q in zip(origin, read('<3h'))) for _ in range(nv))
    faces = tuple(read('<3B') for _ in range(nf))
    while (at - offset) % 4:
        if read('<B')[0]:
            raise ValueError('Nonzero convex padding')
    triangles, surfaces, masks = [], [], []
    for _ in range(batches):
        (header,) = read('<I')
        first = (header >> 16) * 1024
        for _ in range(1 + ((header >> 12) & 15)):
            (word,) = read('<I')
            first += word & 2047
            triangles.append((first, first + 1 + ((word >> 11) & 511), first + 1 + ((word >> 20) & 511)))
            surfaces.append(header & 4095)
            masks.append(word >> 29)
    parallelograms, quad_surfaces, quad_masks = [], [], []
    for _ in range(quads):
        (header,) = read('<I')
        first = (header >> 16) * 1024
        for _ in range(1 + ((header >> 12) & 15)):
            (word,) = read('<I')
            first += word & 1023
            parallelograms.append((first, first + 1 + ((word >> 10) & 511), first + 1 + ((word >> 19) & 511)))
            quad_surfaces.append(header & 4095)
            quad_masks.append(word >> 28)
    if any(
        max(t) >= nv or len(set(t)) != 3 or not _area(vertices, t) for t in (*faces, *triangles, *parallelograms)
    ):
        raise ValueError('Invalid convex triangle')
    return dict(
        vertices=vertices,
        representative_faces=faces,
        triangles=tuple(triangles),
        surface_indices=tuple(surfaces),
        edge_masks=tuple(masks),
        # Corners A, B, C. The 4th corner is the position B + C - A, not a vertex index.
        parallelograms=tuple(parallelograms),
        parallelogram_corners=tuple(
            tuple(_f32(y + z - x) for x, y, z in zip(*(vertices[i] for i in t))) for t in parallelograms
        ),
        parallelogram_edge_masks=tuple(quad_masks),  # AB, BD, DC, CA from bit 0
        parallelogram_surface_indices=tuple(quad_surfaces),
        bytes=at - offset,
        origin=origin,
        scale=scale,
    )


def encode_bvh_table(trees, *, contents, surfaces):
    if len(trees) != 1 or len(contents) != 1 or not surfaces:
        raise ValueError('Expected a single native component')
    tree = trees[0]
    result = bytearray(48)
    result.extend(struct.pack('<I', contents[0]))
    for index, (flags, surface, content, name) in enumerate(surfaces):
        if content or name:
            raise ValueError('Unsupported local surface binding')
        result.extend(struct.pack('<hBBI', flags, surface, 0, index))
    names = len(result)
    result.extend(bytes(len(surfaces)))
    result.extend(bytes(-len(result) % 16))
    vertex = len(result)
    result.extend(tree.vertices)
    leaf = len(result)
    result.extend(tree.leaves)
    result.extend(bytes(-len(result) % 64))
    struct.pack_into('<8i4f', result, 0, 48, 52, names, 1, 0, len(result), vertex, leaf, *tree.origin, tree.scale)
    result.extend(tree.nodes)
    return bytes(result)


class ConvexLeaf(NamedTuple):
    data: bytes


def encode_convex_leaf(shape, *, surface_index, position_tolerance):
    tree = encode_convex_tree(
        [shape], surface_indices=[surface_index], position_tolerance=position_tolerance, group_flags=0
    )
    return ConvexLeaf(tree.leaves)
