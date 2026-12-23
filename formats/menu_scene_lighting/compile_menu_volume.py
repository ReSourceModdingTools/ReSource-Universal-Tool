"""Compile TF2 inline volume halfspaces into an independent S3 brush model.

S3's client volume parser requires model=*N; it does not read TF2 inline planes.
Only append model-local collision streams, never link them into world collision.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import re, struct, sys
from pathlib import Path
from types import SimpleNamespace
from .merge_menu_lighting_entities import entities
from .bsp_profile import L, MENU, check_stride

MODELS, NODES, LEAVES = L.models, L.bvh_nodes, L.bvh_leaf_data


def append_volumes(source_env, target, tool_root):
    root = str(Path(tool_root))
    for entry in (root, str(Path(root) / 'scripts')):
        if entry not in sys.path:
            sys.path.insert(0, entry)
    from map_world_collision_convex import recover_convex
    from modules.RePort.porting.resource_model.bvh import encode_convex_tree

    models = bytearray(target[MODELS.id])
    nodes = bytearray(target[NODES.id])
    leaves = bytearray(target[LEAVES.id])
    check_stride(MODELS, models)
    check_stride(NODES, nodes)
    check_stride(LEAVES, leaves)
    indices = []
    facts = []
    for row in entities(Path(source_env).read_bytes()):
        if MENU.environment_index_key not in row or MENU.volume_bounds_mins_key not in row:
            continue
        brushes = {}
        for key, value in row.items():
            match = re.fullmatch(MENU.volume_plane_key_pattern, key)
            if match:
                brushes.setdefault(int(match[1]), {})[int(match[2])] = tuple(map(float, value.split()))
        if not brushes:
            raise ValueError('Source light volume has no authored halfspaces')
        sections = []
        for brush in sorted(brushes):
            planes = brushes[brush]
            if sorted(planes) != list(range(len(planes))):
                raise ValueError('Noncontiguous source planes')
            sections.append(
                recover_convex(
                    [SimpleNamespace(normal=p[:3], distance=p[3]) for _, p in sorted(planes.items())],
                    position_tolerance=0.01,
                )
            )
        tree = encode_convex_tree(sections, surface_indices=[0] * len(sections), position_tolerance=0.01, group_flags=0)
        low = tuple(min(v[a] for s in sections for v in s.vertices) for a in range(3))
        high = tuple(max(v[a] for s in sections for v in s.vertices) for a in range(3))
        model_index = len(models) // MODELS.stride
        indices.append(model_index)
        # Empty render range; local inline convex leaves do not use float vertices.
        models.extend(
            struct.pack(
                MODELS.format,
                *low,
                *high,
                0,
                0,
                len(nodes) // NODES.stride,
                len(leaves) // LEAVES.stride,
                0,
                0,
                *tree.origin,
                tree.scale
            )
        )
        nodes.extend(tree.nodes)
        leaves.extend(tree.leaves)
        leaves.extend(bytes((-len(leaves)) % LEAVES.stride))
        facts.append(
            {
                'model': model_index,
                'sourcePlaneCounts': [len(brushes[b]) for b in sorted(brushes)],
                'maxPositionError': tree.max_position_error,
            }
        )
    return {MODELS.id: bytes(models), NODES.id: bytes(nodes), LEAVES.id: bytes(leaves)}, indices, facts
