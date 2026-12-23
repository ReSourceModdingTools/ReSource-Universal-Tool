"""Original bounded analysis-only native convex volume partitioner.

Every piece retains every source outer halfspace. Internal split overlap is
explicit; neither source contact parity nor seam behavior is inferred from
successful native leaf encoding.
"""

from dataclasses import dataclass
import math

from map_world_collision_convex import recover_convex
from map_world_collision_scene import BrushPlane


@dataclass(frozen=True)
class BrushPartition:
    pieces: tuple
    split_tree: object
    max_depth: int
    internal_overlap: float
    internal_source_material: int
    contact_verified: bool = False
    split_policy: str = 'longest-axis'
    edge_cleanup: bool = False


def partition_brush(
    planes,
    *,
    position_tolerance,
    internal_source_material,
    compile_piece,
    max_leaves=None,
    max_depth=None,
    split_policy='longest-axis',
    edge_cleanup=False,
):
    """Return all verified native pieces, or refuse the entire source brush.

    The callback validates each actual native leaf against its own source
    halfspaces. Splits are admitted only when source recovery already proves a
    closed convex volume. No failing, empty, or tiny child is silently omitted.
    """
    # Split termination is geometric (no split once a span is within the
    # overlap band); leaf/depth budgets are optional caller policy only.
    if (
        (max_leaves is not None and (type(max_leaves) is not int or max_leaves < 2))
        or (max_depth is not None and (type(max_depth) is not int or max_depth < 1))
        or type(position_tolerance) not in (int, float)
        or not math.isfinite(position_tolerance)
        or not 0 < position_tolerance <= 1
        or type(internal_source_material) is not int
        or not 0 <= internal_source_material < 4096
        or split_policy not in ('longest-axis', 'native-lookahead')
        or type(edge_cleanup) is not bool
    ):
        raise ValueError('Explicit bounded convex partition policy invalid')
    planes = tuple(planes)
    pieces = []
    deepest = 0
    overlap = 2 * position_tolerance
    evaluations = 0

    def checked_compile(current):
        nonlocal evaluations
        evaluations += 1
        return compile_piece(current)

    def build(current, depth):
        nonlocal deepest
        deepest = max(deepest, depth)
        shape = recover_convex(current, position_tolerance=position_tolerance, remove_collinear_edges=edge_cleanup)
        try:
            encoded = checked_compile(current)
        except ValueError as refused:
            if max_depth is not None and depth >= max_depth:
                raise ValueError('Bounded convex partition exhausted: ' + str(refused)) from refused
            lows = tuple(min(v[a] for v in shape.vertices) for a in range(3))
            highs = tuple(max(v[a] for v in shape.vertices) for a in range(3))
            candidates = []
            for axis in range(3):
                span = highs[axis] - lows[axis]
                if span <= overlap * 8:
                    continue
                middle = (lows[axis] + highs[axis]) / 2
                normal = tuple(float(a == axis) for a in range(3))
                negative = tuple(-v for v in normal)
                left = BrushPlane(normal, middle + overlap, internal_source_material, 0, None)
                right = BrushPlane(negative, -middle + overlap, internal_source_material, 0, None)
                successes = 0
                valid = True
                for plane in ((left, right) if split_policy == 'native-lookahead' else ()):
                    child = current + (plane,)
                    try:
                        recover_convex(
                            child, position_tolerance=position_tolerance, remove_collinear_edges=edge_cleanup
                        )
                    except ValueError:
                        valid = False
                        break
                    try:
                        checked_compile(child)
                        successes += 1
                    except ValueError:
                        pass
                if valid:
                    candidates.append((-successes, -span, axis, middle, left, right))
            if not candidates:
                raise ValueError('No verified nonempty bounded convex split: ' + str(refused)) from refused
            _, _, axis, middle, left, right = min(candidates, key=lambda row: row[:3])
            # Complementary halfspaces overlap and cover the entire parent.
            # All original outer halfspaces remain in both children unchanged.
            return dict(
                axis=axis,
                middle=middle,
                overlap=overlap,
                left=build(current + (left,), depth + 1),
                right=build(current + (right,), depth + 1),
            )
        if max_leaves is not None and len(pieces) >= max_leaves:
            raise ValueError('Convex partition exceeds caller leaf budget')
        index = len(pieces)
        pieces.append((current, encoded))
        return dict(piece=index)

    tree = build(planes, 0)
    if not pieces:
        raise ValueError('Convex partition did not retain any verified volume')
    return BrushPartition(
        tuple(pieces), tree, deepest, overlap, internal_source_material, False, split_policy, edge_cleanup
    )


def _compile_partition_node(current, tolerance, compile_shape):
    shape = recover_convex(current, position_tolerance=tolerance)
    try:
        return compile_shape(shape, tolerance), None
    except ValueError as refused:
        # Match the longest-axis policy exactly, including ties and overlap.
        bounds = [(min(v[a] for v in shape.vertices), max(v[a] for v in shape.vertices)) for a in range(3)]
        axis = max(range(3), key=lambda a: bounds[a][1] - bounds[a][0])
        lo, hi = bounds[axis]
        if hi - lo <= 16 * tolerance:
            raise ValueError('No verified nonempty bounded convex split: ' + str(refused)) from refused
        return None, (axis, (lo + hi) / 2, str(refused))


def partition_trigger_brush(planes, tolerance, compile_shape, pool):
    """Compile a wave of independent halves at a time, then emit in source order.

    This is the longest-axis trigger policy with internal material zero. Each
    child keeps every parent halfspace. Reuse its exact recovered hull for both
    quantization and split choice. Ownership validation remains independent.
    """
    from itertools import repeat

    if type(tolerance) not in (int, float) or not 0 < tolerance <= 1:
        raise ValueError('Invalid trigger partition tolerance')
    overlap = 2 * tolerance
    tree = {}
    pending = [(tuple(planes), tree)]
    depth = 0
    leaves = 1
    while pending:
        frontier, pending = pending, []
        inputs = (current for current, _ in frontier)
        mapper = pool.map if pool is not None and len(frontier) > 1 else map
        results = mapper(_compile_partition_node, inputs, repeat(tolerance), repeat(compile_shape))
        for (current, node), (piece, split) in zip(frontier, results, strict=True):
            if split is None:
                node['leaf'] = current, piece
                continue
            axis, middle, reason = split
            if node is frontier[0][1]:
                import sys

                print(
                    f'[RUT] Convex partition depth={depth} frontier={len(frontier)} reason={reason}',
                    file=sys.stderr,
                    flush=True,
                )
            # Termination is geometric: _compile_partition_node refuses to
            # split once the longest span is within the overlap band.
            leaves += 1
            normal = tuple(float(a == axis) for a in range(3))
            left = BrushPlane(normal, middle + overlap, 0, 0, None)
            right = BrushPlane(tuple(-n for n in normal), -middle + overlap, 0, 0, None)
            node.update(axis=axis, middle=middle, overlap=overlap, left={}, right={})
            pending.append((current + (left,), node['left']))
            pending.append((current + (right,), node['right']))
        depth += 1
    pieces = []

    def number(node):
        if 'leaf' in node:
            node['piece'] = len(pieces)
            pieces.append(node.pop('leaf'))
        else:
            number(node['left'])
            number(node['right'])

    number(tree)
    return BrushPartition(tuple(pieces), tree, depth - 1, overlap, 0)


def validate_brush_partition(partition, original_planes, validate_piece):
    """Independently verify exact source/split volume coverage and leaf ownership."""
    if (
        not isinstance(partition, BrushPartition)
        or partition.contact_verified is not False
        or not partition.pieces
        or type(partition.max_depth) is not int
        or partition.max_depth < 0
        or not math.isfinite(partition.internal_overlap)
        or not 0 <= partition.internal_overlap <= 2
        or (len(partition.pieces) > 1 and partition.internal_overlap == 0)
        or type(partition.internal_source_material) is not int
        or not 0 <= partition.internal_source_material < 4096
        or partition.split_policy not in ('longest-axis', 'native-lookahead')
        or type(partition.edge_cleanup) is not bool
    ):
        raise ValueError('Invalid native brush partition description')
    used = set()
    seen = set()
    deepest = 0
    # Iterative walk: depth comes from the data; shared/cyclic nodes are refused.
    stack = [(partition.split_tree, tuple(original_planes), 0)]
    while stack:
        row, planes, depth = stack.pop()
        deepest = max(depth, deepest)
        if not isinstance(row, dict) or id(row) in seen:
            raise ValueError('Partition topology is not a tree (cycle/shared node)')
        seen.add(id(row))
        if set(row) == {'piece'}:
            index = row['piece']
            if type(index) is not int or not 0 <= index < len(partition.pieces) or index in used:
                raise ValueError('Partition piece omitted/repeated/outside ownership')
            actual, encoded = partition.pieces[index]
            if tuple(actual) != tuple(planes):
                raise ValueError('Partition piece changed source outer or internal halfspaces')
            used.add(index)
            validate_piece(actual, encoded)
            continue
        if set(row) != {'axis', 'middle', 'overlap', 'left', 'right'}:
            raise ValueError('Partition split schema mismatch')
        axis = row['axis']
        middle = row['middle']
        overlap = row['overlap']
        if (
            type(axis) is not int
            or not 0 <= axis < 3
            or type(middle) not in (int, float)
            or not math.isfinite(middle)
            or overlap != partition.internal_overlap
        ):
            raise ValueError('Partition split plane policy changed')
        # Positive overlap proves these complementary halfspaces cover every
        # real parent point. Both children keep all parent halfspaces exactly.
        normal = tuple(float(a == axis) for a in range(3))
        left = BrushPlane(normal, middle + overlap, partition.internal_source_material, 0, None)
        right = BrushPlane(tuple(-v for v in normal), -middle + overlap, partition.internal_source_material, 0, None)
        stack.append((row['right'], planes + (right,), depth + 1))
        stack.append((row['left'], planes + (left,), depth + 1))
    if len(used) != len(partition.pieces) or deepest != partition.max_depth:
        raise ValueError('Partition has unowned leaves or changed maximum depth')
    return True
