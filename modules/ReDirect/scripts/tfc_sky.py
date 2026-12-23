"""Translate sky/portal ownership and the sun vector (map_tf2_s3_visibility.hpp).

Render batches retain source order. prop_ordinals, when supplied, lists source
prop indices in target order, shared with the lighting stage.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import math
from struct import iter_unpack, pack, pack_into, unpack_from

from tfc_container import Lump


def _check(ok, label):
    if not ok:
        raise ValueError('Invalid TF|2 ' + label)


def models_with_data(models):
    """Leading S3 model rows with meshes or collision, the LevelInfo +32 count. The world row always counts."""
    count = 1
    while (count + 1) * 64 <= len(models) and any(models[count * 64 + 28 : (count + 1) * 64]):
        count += 1
    return count


def _portals(data):
    planes, splits, cells, doors = data[1], data[106], data[107], data[108]
    count = len(cells) // 8
    points = len(data[109]) // 12
    _check(0 < count <= 65535 and splits, 'cell counts')
    _check(len(data[111]) == points * 16 and len(data[112]) == len(data[113]), 'portal tables')
    # 1 header per edge, and paired rows of edge and vertex hits.
    _check(
        len(data[114]) == len(data[115]) and len(data[116]) // 8 == len(data[110]) // 4, 'portal edge intersections'
    )
    _check(all(math.isfinite(x) for i in (1, 109, 117) for x, in iter_unpack('<f', data[i])), 'plane or vertex')
    reached, terminals = {0}, set()
    for i, (plane, child) in enumerate(iter_unpack('<II', splits)):
        _check(i in reached, 'unreachable cell split')
        if plane == 0xFFFFFFFF:
            _check(child < count, 'terminal cell')
            terminals.add(child)
        else:
            _check(
                plane < len(planes) // 16
                and i < child < len(splits) // 8 - 1
                and child not in reached
                and child + 1 not in reached,
                'cell split',
            )
            reached.update((child, child + 1))
    _check(len(terminals) == count, 'unreachable cell')
    cursor = 0
    for i, (size, first) in enumerate(iter_unpack('<HH4x', cells)):
        _check(cursor == first and first + size <= len(doors) // 12, 'portal interval')
        for j in range(first, first + size):
            flip, kind, n, start, dest, plane = unpack_from('<BBBxHHI', doors, 12 * j)
            _check(
                flip <= 1
                and n >= 3
                and start + n <= len(data[112]) // 2
                and plane < len(planes) // 16
                and ((kind != 1 and kind <= 3 and dest < count and dest != i) or (kind == 1 and dest == count + 1)),
                'portal',
            )
        cursor += size
    _check(cursor * 12 == len(doors), 'unowned portals')
    for slot, limit in ((110, points), (112, points), (113, len(data[110]) // 2), (118, len(data[117]) // 12)):
        _check(all(i < limit for i, in iter_unpack('<H', data[slot])), 'portal/occluder link')
    _check(bool(data[117]) == bool(data[118]), 'occluder buffers')


def _level(data, prop_ordinals, models):
    level = data[123]
    _check(len(level) == 28, 'LevelInfo')
    opaque, decal, visible, props, *sun = unpack_from('<4I3f', level)
    _check(opaque <= decal <= visible and all(map(math.isfinite, sun)), 'LevelInfo ranges')
    base = (visible + 63) & ~63
    cells = len(data[107]) // 8
    order = range(props) if prop_ordinals is None else prop_ordinals
    remap = {old: base + i for i, old in enumerate(order)}
    _check(len(remap) == len(order) and all(0 <= i < props for i in remap), 'prop order')
    data[123] = pack('<5I3fI', opaque, decal, visible, base, len(order), *sun, models_with_data(models))
    return visible, base, cells, remap


def _hierarchy(data, prop_ordinals, models):
    visible, base, cells, remap = _level(data, prop_ordinals, models)
    nodes, refs, bounds = data[119], data[120], data[121]
    n, m = len(nodes) // 32, len(refs) // 2
    _check(cells <= n < 1 << 22 and m < 1 << 22 and len(bounds) == m * 32, 'cell hierarchy sizes')
    packed = bytearray(nodes)
    totals, ids, boxes = bytearray(n * 4), bytearray(), bytearray()
    visited, used = bytearray(n), bytearray(m)

    def enter(i):
        _check(not visited[i], 'cell hierarchy cycle')
        visited[i] = 1
        at, begin = 32 * i, len(ids) // 4
        children, own, child, first = unpack_from('<BB14xHH', nodes, at + 12)
        _check(
            (not children or cells <= child and i < child and child + children <= n) and (not own or first + own <= m),
            'cell child or reference range',
        )
        limits = unpack_from('<3f4x3f', nodes, at)
        _check(
            all(map(math.isfinite, limits))
            and (not (children or own) or all(limits[k] <= limits[k + 3] for k in range(3))),
            'cell bounds',
        )
        pack_into('<I', packed, at + 12, 0x40000000 | ((child if children else 0) << 8) | children)
        pack_into('<I', packed, at + 28, 0x40000000 | (begin << 8) | own)
        for j in range(first, first + own):
            _check(not used[j], 'duplicate cell reference')
            used[j] = 1
            (obj,) = unpack_from('<H', refs, 2 * j)
            if obj >= visible:
                _check(obj - base in remap, 'unmapped cell prop')
                obj = remap[obj - base]
            ids.extend(pack('<I', obj))
            limits = unpack_from('<3f4x3f', bounds, 32 * j)
            _check(
                all(map(math.isfinite, limits)) and all(limits[k] <= limits[k + 3] for k in range(3)), 'object bounds'
            )
            boxes.extend(bounds[32 * j : 32 * j + 32])
        return begin, iter(range(child, child + children))

    # Depth first, so the objects of a subtree stay in 1 interval.
    for root in range(cells):
        stack = [(root, *enter(root))]
        while stack:
            i, begin, below = stack[-1]
            j = next(below, None)
            if j is None:
                pack_into('<I', totals, i * 4, len(ids) // 4 - begin)
                stack.pop()
            else:
                stack.append((j, *enter(j)))
    _check(all(visited) and all(used), 'orphan cell references')
    data.update({37: bytes(totals), 39: b'\xff\xff' * n, 119: bytes(packed), 120: bytes(ids), 121: bytes(boxes)})


def sky(source, target, prop_ordinals=None):
    models = target[14].data if 14 in target else b''
    if not source.lumps[106].data or 106 in target:
        if source.lumps[123].data and 123 not in target:
            data = {123: source.lumps[123].data, 107: target.get(107, source.lumps[107]).data}
            _level(data, prop_ordinals, models)
            return {123: Lump(data[123])}
        return {}
    strides = {
        1: 16,
        106: 8,
        107: 8,
        108: 12,
        109: 12,
        110: 4,
        111: 16,
        112: 2,
        113: 2,
        114: 16,
        115: 16,
        116: 8,
        117: 12,
        118: 2,
        119: 32,
        120: 2,
        121: 32,
        123: 28,
    }
    data = {i: source.lumps[i].data for i in strides}
    for i, size in strides.items():
        _check(len(data[i]) % size == 0, f'sky stream {i}')
    _portals(data)
    _hierarchy(data, prop_ordinals, models)
    if 1 in target and target[1].data != data[1]:
        # A combined collision/sky owner can already have a plane prefix.
        prefix = target[1].data
        _check(len(prefix) % 16 == 0 and prefix.endswith(data[1]), 'sky plane suffix')
        base = (len(prefix) - len(data[1])) // 16
        for i, start in ((106, 0), (108, 8)):
            records = bytearray(data[i])
            for p in range(start, len(records), strides[i]):
                (plane,) = unpack_from('<I', records, p)
                if plane != 0xFFFFFFFF:
                    pack_into('<I', records, p, plane + base)
            data[i] = bytes(records)
        data[1] = prefix
    result = {}
    for i, payload in data.items():
        if not payload:
            continue
        if i in target:
            _check(target[i].data == payload, f'conflicting sky stream {i}')
        else:
            result[i] = Lump(payload)
    return result
