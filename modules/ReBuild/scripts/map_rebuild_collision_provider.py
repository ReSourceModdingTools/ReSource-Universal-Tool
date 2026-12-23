"""Prefer the full model provider in distributions that ship it."""

try:
    from modules.RePort.porting.resource_model.bvh import (
        TriangleTree,
        SurfaceProperty,
        encode_bvh_table,
        encode_triangle_tree,
        encode_convex_tree,
        encode_convex_leaf,
        decode_convex_leaf,
    )
except ModuleNotFoundError as exc:
    if exc.name not in ('modules.porting', 'modules.porting.resource_model', 'modules.porting.resource_model.bvh'):
        raise
    from map_rebuild_collision_bvh import (
        TriangleTree,
        SurfaceProperty,
        encode_bvh_table,
        encode_triangle_tree,
        encode_convex_tree,
        encode_convex_leaf,
        decode_convex_leaf,
    )
