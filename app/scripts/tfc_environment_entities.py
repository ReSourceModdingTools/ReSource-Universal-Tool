"""S3 environment entity conversion before the entity/collision receipt is sealed.

Accept ordered KV pairs so repeated outputs, camera transforms, sky, fog,
tonemap and grading keys survive. Model hulls use local brush coordinates.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import math
import re
from struct import pack, unpack_from
from types import SimpleNamespace

from map_world_collision_convex import recover_convex
from modules.RePort.porting.resource_model.bvh import encode_convex_tree
from tfc_container import Lump

_VOLUMES = {
    'light_environment_volume',
    'light_probe_volume',
    'fog_volume',
    'color_correction_volume',
    'postprocess_volume',
    'post_process_volume',
    'trigger_tonemap',
    'trigger_color_correction',
    'envmap_volume',
}
_PLANE = re.compile(r'\*trigger_brush_(\d+)_plane_(\d+)')
_AXES = tuple(tuple(sign if k == axis else 0 for k in range(3)) for axis in range(3) for sign in (-1, 1))
_TOKEN = re.compile(r'\s*(?:([{}])|"([^"\r\n\x00]*)")')


def parse_entities(payload):
    """Read an embedded entity lump or a decoded TF|2 ENTITIES01 partition."""
    text = payload.removeprefix(b'ENTITIES01\n').removesuffix(b'\0').decode().rstrip()
    rows, row, key, pos = [], None, None, 0
    while pos < len(text):
        token = _TOKEN.match(text, pos)
        if not token:
            raise ValueError('Invalid environment entity token')
        pos = token.end()
        brace, value = token.groups()
        if brace == '{' and row is None:
            row = []
        elif brace == '}' and row and key is None:
            if not dict(row).get('classname'):
                raise ValueError('Missing environment classname')
            rows.append(row)
            row = None
        elif brace or row is None or len(value) > 4096:
            raise ValueError('Malformed environment entity')
        elif key is None:
            key = value
        else:
            row.append((key, value))
            key = None
    if row is not None:
        raise ValueError('Truncated environment entity')
    return rows


def _brushes(pairs):
    groups = {}
    for key, value in pairs:
        match = _PLANE.fullmatch(key)
        if not match:
            continue
        brush, plane = map(int, match.groups())
        planes = groups.setdefault(brush, {})
        coords = tuple(map(float, value.split()))
        if len(coords) != 4 or plane in planes or not all(map(math.isfinite, coords)):
            raise ValueError('Invalid environment volume plane')
        planes[plane] = SimpleNamespace(normal=coords[:3], distance=coords[3])
    if not groups or sorted(groups) != list(range(len(groups))):
        raise ValueError('Missing environment volume brush')
    for planes in groups.values():
        if sorted(planes) != list(range(len(planes))):
            raise ValueError('Missing environment volume plane')
        ordered = [planes[i] for i in range(len(planes))]
        # recover_convex clips additional planes against the six axial faces.
        axial = []
        for axis in _AXES:
            face = next((p for p in ordered if p.normal == axis), None)
            if face is None:
                raise ValueError('Environment brush lacks axial bounds')
            ordered.remove(face)
            axial.append(face)
        yield recover_convex(axial + ordered, position_tolerance=0.01)


def _camera(values, lumps):
    point = tuple(map(float, values.get('origin', '').split()))
    if len(point) != 3 or not all(map(math.isfinite, point)):
        raise ValueError('Invalid sky camera origin')
    if 106 not in lumps:
        return
    tree, cells, planes = (lumps[i].data for i in (106, 107, 1))
    node = 0
    visited = set()
    # Descent length comes from the tree itself; a revisited node is a cycle.
    while True:
        if node in visited:
            raise ValueError('Sky camera tree cycle')
        visited.add(node)
        if node * 8 + 8 > len(tree):
            raise ValueError('Invalid sky camera tree')
        plane, child = unpack_from('<II', tree, node * 8)
        if plane == 0xFFFFFFFF:
            if child * 8 + 8 > len(cells) or not cells[child * 8 + 4] & 2:
                raise ValueError('Sky camera lies outside sky cells')
            return
        if plane * 16 + 16 > len(planes):
            raise ValueError('Missing sky camera plane')
        x, y, z, d = unpack_from('<4f', planes, plane * 16)
        node = child + (x * point[0] + y * point[1] + z * point[2] < d)


def convert_entities(rows, lumps, assets=None):
    """Return converted rows and replacement S3 Lump objects for the same owner.

    Pass merged main and recovered env partition rows, including worldspawn.
    Assets maps source runtime names to converted model/material/LUT names.
    """
    assets = assets or {}
    streams = {}
    output = []
    lights, volumes = set(), set()
    for row in rows:
        values = dict(row)
        name = values['classname']
        if name == 'sky_camera':
            _camera(values, lumps)
        if name in ('light_environment', 'light_environment_volume') and 'lightEnvironmentIndex' in values:
            index = values['lightEnvironmentIndex'].removeprefix('*')
            if not re.fullmatch(r'\d+', index) or int(index) > 0x7FFFFFFF:
                raise ValueError('Invalid light environment index')
            index = int(index)
            if name == 'light_environment':
                if index in lights:
                    raise ValueError('Duplicate light environment index')
                lights.add(index)
            else:
                volumes.add(index)
        relevant = (
            name in _VOLUMES
            or name in ('worldspawn', 'color_correction', 'water_body')
            or name.startswith(('sky', 'light', 'fog', 'env_', 'postprocess', 'post_process'))
        )
        if not relevant:
            output.append(row)
            continue
        pairs = [
            (
                key,
                (
                    assets.get(value, value)
                    if key.lower() in ('model', 'filename', 'skyname', 'skybox', 'cloudmask', 'material', 'texture')
                    else value
                ),
            )
            for key, value in row
            if not key.startswith('_resource_')
        ]
        if name in ('light_environment', 'light_environment_volume') and 'lightEnvironmentIndex' in values:
            pairs = [(k, '*' + str(index) if k == 'lightEnvironmentIndex' else v) for k, v in pairs]
        if name in _VOLUMES and any(k.startswith('*trigger_') for k, _ in pairs):
            if not streams:
                if 14 not in lumps or not lumps[14].data:
                    raise ValueError('Environment volumes need the S3 base model table')
                for i, stride in ((14, 64), (18, 64), (19, 4)):
                    streams[i] = bytearray(lumps.get(i, Lump(b'')).data)
                    if len(streams[i]) % stride:
                        raise ValueError('Partial S3 volume base record')
            sections = list(_brushes(pairs))
            tree = encode_convex_tree(
                sections, surface_indices=[0] * len(sections), position_tolerance=0.01, group_flags=0
            )
            bounds = [fn(v[k] for s in sections for v in s.vertices) for fn in (min, max) for k in range(3)]
            index = len(streams[14]) // 64
            streams[14].extend(
                pack(
                    '<6f6I4f',
                    *bounds,
                    0,
                    0,
                    len(streams[18]) // 64,
                    len(streams[19]) // 4,
                    0,
                    0,
                    *tree.origin,
                    tree.scale
                )
            )
            streams[18].extend(tree.nodes)
            streams[19].extend(tree.leaves)
            streams[19].extend(bytes(-len(streams[19]) % 4))
            pairs = [(k, v) for k, v in pairs if not k.startswith('*trigger_') and k != 'model']
            pairs.append(('model', '*' + str(index)))
            if 'parentBrushModel' not in values:
                pairs.append(('parentBrushModel', '*0'))
        if name == 'env_fog_controller' and not any(k.casefold().startswith('vl_') for k, _ in pairs):
            # Legacy fog has no S3 volumetric sun contribution.
            pairs.append(('vl_intensity', '0'))
        output.append(pairs)
    if lights and volumes - lights:
        raise ValueError('Environment volume references an absent light')
    return output, {i: Lump(bytes(b)) for i, b in streams.items()}
