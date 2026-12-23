"""Original spatial native type4 batches with exact source triangle retention."""

import math
import struct
from map_rebuild_collision_provider import TriangleTree, encode_triangle_tree
from functools import lru_cache


@lru_cache(maxsize=1024)
def spatial_batch_count(count, batch_size=16):
    if type(count) is not int or count < 1 or type(batch_size) is not int or not 1 <= batch_size <= 16:
        raise ValueError('Native batch count budget invalid')
    if count <= batch_size:
        return 1
    middle = count // 2
    return spatial_batch_count(middle, batch_size) + spatial_batch_count(count - middle, batch_size)


def spatial_batches(triangles, batch_size=16):
    if type(batch_size) is not int or not 1 <= batch_size <= 16 or not triangles:
        raise ValueError('Native triangle batch count/work budget invalid')
    bounds = tuple(
        tuple((min(p[a] for p in triangle), max(p[a] for p in triangle)) for a in range(3)) for triangle in triangles
    )
    output = []

    def split(ids, depth):
        # Median split: depth is log2(len(triangles)) by construction.
        if len(ids) <= batch_size:
            output.append(tuple(ids))
            return
        extent = tuple(max(bounds[i][a][1] for i in ids) - min(bounds[i][a][0] for i in ids) for a in range(3))
        axis = max(range(3), key=lambda a: extent[a])
        ordered = sorted(ids, key=lambda i: (bounds[i][axis][0] + bounds[i][axis][1], i))
        middle = len(ordered) // 2
        split(ordered[:middle], depth + 1)
        split(ordered[middle:], depth + 1)

    split(list(range(len(triangles))), 0)
    return tuple(output)


def encode_batched_triangle_tree(triangles, *, edge_masks, batch_size=16):
    triangles = tuple(triangles)
    masks = tuple(edge_masks)
    if len(masks) != len(triangles) or any(type(mask) is not int or not 0 <= mask < 8 for mask in masks):
        raise ValueError('Native spatial batch edge policy invalid')
    batches = spatial_batches(triangles, batch_size)
    vertices = bytearray()
    leaves = bytearray()
    offsets = []
    proxies = []
    order = []
    for batch in batches:
        first = len(vertices) // 12
        block = first // 1024
        if block > 65535:
            raise ValueError('Native batched float vertex block exceeds 16 bits')
        offsets.append(len(leaves) // 4)
        leaves.extend(struct.pack('<I', (len(batch) - 1) << 12 | block << 16))
        running = block * 1024
        points = []
        for source in batch:
            at = len(vertices) // 12
            delta = at - running
            if not 0 <= delta <= 2047:
                raise ValueError('Native batched running vertex delta exceeds 11 bits')
            leaves.extend(struct.pack('<I', delta | 1 << 20 | masks[source] << 29))
            running = at
            order.append(source)
            triangle = triangles[source]
            if len(triangle) != 3:
                raise ValueError('Native batch requires float3 triangles')
            for point in triangle:
                if len(point) != 3 or any(not math.isfinite(v) for v in point):
                    raise ValueError('Native batch vertex must be finite float3')
                packed = struct.pack('<3f', *point)
                if struct.unpack('<3f', packed) != tuple(point):
                    raise ValueError('Native batch vertex must retain exact float32')
                vertices.extend(packed)
                points.append(point)
        low = tuple(min(p[a] for p in points) for a in range(3))
        high = tuple(max(p[a] for p in points) for a in range(3))
        proxies.append((low, high, low))
    # Reuse our original BVH builder only for conservative batch AABBs. Proxy
    # geometry is never emitted; addresses are replaced with actual batch data.
    hierarchy = encode_triangle_tree(proxies, edge_masks=[0] * len(proxies))
    nodes = bytearray(hierarchy.nodes)
    for at in range(0, len(nodes), 64):
        meta = list(struct.unpack_from('<4I', nodes, at + 48))
        kinds = (meta[2] & 15, (meta[2] >> 4) & 15, meta[3] & 15, (meta[3] >> 4) & 15)
        for lane, kind in enumerate(kinds):
            if kind == 4:
                old = meta[lane] >> 8
                if old % 2 or old // 2 >= len(offsets):
                    raise ValueError('Native batch proxy address invalid')
                meta[lane] = (meta[lane] & 255) | (offsets[old // 2] << 8)
        struct.pack_into('<4I', nodes, at + 48, *meta)
    return (
        TriangleTree(
            bytes(nodes),
            bytes(vertices),
            bytes(leaves),
            hierarchy.origin,
            hierarchy.scale,
            len(triangles),
            hierarchy.node_count,
        ),
        tuple(order),
        batches,
    )


def encode_batched_table(tree, contents, surface):
    """One original native group wrapper; the legacy model writer stays fixed."""
    if len(tree.nodes) != tree.node_count * 64 or len(tree.vertices) != tree.triangle_count * 36:
        raise ValueError('Native batched table stream extent invalid')
    out = bytearray(48)
    contents_at = len(out)
    out.extend(struct.pack('<I', contents))
    surface_at = len(out)
    out.extend(struct.pack('<hBBI', surface[0], surface[1], 0, 0))
    names_at = len(out)
    out.append(0)
    out.extend(bytes((-len(out)) % 16))
    vertices_at = len(out)
    out.extend(tree.vertices)
    out.extend(bytes((-len(out)) % 4))
    leaves_at = len(out)
    out.extend(tree.leaves)
    out.extend(bytes((-len(out)) % 64))
    nodes_at = len(out)
    out.extend(tree.nodes)
    struct.pack_into('<4i', out, 0, contents_at, surface_at, names_at, 1)
    struct.pack_into('<4i4f', out, 16, 0, nodes_at, vertices_at, leaves_at, *tree.origin, tree.scale)
    return bytes(out)


def measure_batching(scene, component_bytes, manifest):
    """Measure actual encoded source components without creating a stale BSP."""
    size = struct.unpack_from('<I', component_bytes, 8)[0]
    payload = component_bytes[12 + size :]
    old_nodes = new_nodes = triangles_total = batch_total = old_words = new_words = 0
    for row in manifest['components']:
        if row['kind'] != 2:
            continue
        native = payload[row['offset'] : row['offset'] + row['bytes']]
        node = struct.unpack_from('<i', native, 20)[0]
        physical = tuple(scene.tricoll_triangles(row['source_index']))
        triangles = tuple(t.positions for t in physical)
        tree, order, batches = encode_batched_triangle_tree(triangles, edge_masks=[7] * len(triangles))
        if sorted(order) != list(range(len(triangles))):
            raise ValueError('Native batch analysis duplicated/omitted source triangles')
        actual = struct.iter_unpack('<3f', tree.vertices)
        for source in order:
            if tuple(next(actual) for _ in range(3)) != triangles[source]:
                raise ValueError('Native batch analysis changed source positions')
        if next(actual, None) is not None:
            raise ValueError('Native batch analysis added unused positions')
        old_nodes += (len(native) - node) // 64
        new_nodes += tree.node_count
        triangles_total += len(triangles)
        batch_total += len(batches)
        old_words += len(triangles) * 2
        new_words += len(tree.leaves) // 4
    return dict(
        schema='resource-native-world-batch-measurement-v1',
        source_sha256=scene.source_sha256,
        triangles=triangles_total,
        batches=batch_total,
        old_component_nodes=old_nodes,
        new_component_nodes=new_nodes,
        old_leaf_dwords=old_words,
        new_leaf_dwords=new_words,
        node_bytes_saved=(old_nodes - new_nodes) * 64,
        leaf_bytes_saved=(old_words - new_words) * 4,
        source_positions_verified=True,
        scope='Actual encoded component footprint; full world byte/graph validation remains separate',
        engine_ready=False,
    )
