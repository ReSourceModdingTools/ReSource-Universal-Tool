"""Preserve entity model ordinals and static prop order for S3 collision."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import math
import re
import struct

from tfc_container import Lump, SOURCE_MODELS, TARGET_FORMAT, TARGET_MODELS
from universal_map_tf2_s3_entities import text_budget


def model_table(source, mesh_count):
    raw = source.lumps[SOURCE_MODELS['id']].data
    stride, wide = SOURCE_MODELS['stride'], TARGET_MODELS['stride']
    if not raw or len(raw) % stride:
        raise ValueError('Invalid TF|2 model table')
    result = bytearray(len(raw) // stride * wide)
    for at in range(0, len(raw), stride):
        *bounds, first, count = struct.unpack_from(SOURCE_MODELS['format'], raw, at)
        if (
            first + count > mesh_count
            or not all(map(math.isfinite, bounds))
            or any(a > b for a, b in zip(bounds[:3], bounds[3:]))
        ):
            raise ValueError(f'Invalid bounds or mesh interval on model {at//stride}')
        row = at // stride * wide
        result[row : row + stride] = raw[at : at + stride]
    return bytes(result)


def _entity_body(body, count):
    # Keep duplicate outputs, *trigger_brush_* planes, transforms and every
    # class using an inline model. There is no class-specific renumbering.
    body = body.removesuffix(b'\0')
    if b'\0' in body:
        raise ValueError('Embedded NUL in entity partition')
    for value in re.findall(rb'"model"\s+"\*([^"]*)"', body, re.I):
        if not value.isdigit() or not 0 < int(value) < count:
            raise ValueError('Invalid inline brush model reference')
    return body + b'\0'


def entity_sidecars(source):
    """Return suffix -> bytes for receipt writers that emit external .ent files."""
    count = len(source.lumps[SOURCE_MODELS['id']].data) // SOURCE_MODELS['stride']
    parts = source.lumps[24].data.rstrip(b'\0').split()
    if not parts:
        return {}
    if parts[0] != b'01*' or len(parts) != len(set(parts)):
        raise ValueError('Invalid TF|2 entity partition list')
    result = {}
    for part in parts[1:]:
        if not re.fullmatch(rb'[A-Za-z0-9_]+', part):
            raise ValueError('Unsafe entity partition name')
        suffix = '_' + part.decode('ascii') + '.ent'
        path = source.path.with_name(source.path.stem + suffix)
        if path.stat().st_size > text_budget():
            raise ValueError('Entity partition exceeds the available memory')
        header, _, body = path.read_bytes().partition(b'\n')
        if header.rstrip(b'\r') != b'ENTITIES01':
            raise ValueError('Unsupported TF|2 entity header')
        result[suffix] = f'ENTITIES02 num_models={count}\n'.encode() + _entity_body(body, count)
    return result


def static_prop_models(source):
    data = source.lumps[35].data
    if not data:
        return []
    if (
        len(data) < 36
        or struct.unpack_from('<5I', data) != (1, 0x73707270, 13 << 16, source.offsets[35] + 20, len(data) - 20)
    ):
        raise ValueError('Expected single uncompressed TF|2 sprp13 directory')
    (models,) = struct.unpack_from('<I', data, 20)
    at = 24 + models * 128
    if at + 12 > len(data):
        raise ValueError('Invalid static prop dictionary')
    names = []
    for pos in range(24, at, 128):
        name = data[pos : pos + 128].partition(b'\0')[0].replace(b'\\', b'/').lower()
        if not name.startswith(b'models/') or not name.endswith(b'.mdl') or len(name) >= 128:
            raise ValueError('Invalid TF|2 static prop model path')
        names.append(name)
    return names


def static_props(source):
    data = source.lumps[35].data
    if not data:
        return struct.pack('<5I', 1, 0x73707270, 47 << 16, 20, 20) + bytes(20)
    names = static_prop_models(source)
    models = len(names)
    at = 24 + models * 128
    count, alpha, transparent = struct.unpack_from('<3I', data, at)
    end = at + 12 + count * 64
    limit = TARGET_FORMAT['limits']['static_props']['max']
    if count > limit:
        raise ValueError(f'The map has {count} static props; the S3 engine stops above {limit}')
    if (
        max(alpha, transparent) > count
        or not (len(data) == end + 4 and data[end:] == bytes(4) or not count and len(data) == end)
    ):
        raise ValueError('Invalid or parented TF|2 prop table')
    out = bytearray(end + 4)
    struct.pack_into('<6I', out, 0, 1, 0x73707270, 47 << 16, 20, len(out) - 20, models)
    for pos, name in zip(range(24, at, 128), names):
        name = b'mdl/' + name[7:-4] + b'.rmdl'
        out[pos : pos + len(name)] = name
    struct.pack_into('<3I', out, at, count, min(alpha, transparent), max(alpha, transparent))
    for pos in range(at + 12, end, 64):
        *transform, model, solid, flags = struct.unpack_from('<7fHBB', data, pos)
        if model >= models or not all(map(math.isfinite, transform)) or not 0.00009999 <= transform[6] <= 64:
            raise ValueError('Invalid TF|2 static prop instance')
        out[pos : pos + 34] = data[pos : pos + 34]
        struct.pack_into('<Hf', out, pos + 34, 65535, -1)
        # Source lighting bytes can contain unused data without the override flag.
        start = pos + 40 if flags & 2 else pos
        out[pos + 40 : pos + 52] = data[start : start + 12]
        out[pos + 52 : pos + 56] = data[pos + 52 : pos + 56]
    return bytes(out)


def scene_stage(source, target):
    from tfc_pipeline import Stage

    count = len(source.lumps[SOURCE_MODELS['id']].data) // SOURCE_MODELS['stride']
    writes = {0: Lump(_entity_body(source.lumps[0].data, count)), 24: Lump(source.lumps[24].data or b'01*\0')}
    if 35 not in target:
        writes[35] = Lump(static_props(source))
    return Stage('scene', tuple(writes), writes)
