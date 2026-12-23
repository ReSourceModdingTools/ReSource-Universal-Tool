"""Rebind genuinely empty TF2 inline models without aliasing scene volumes."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import math
import re
import shutil
import struct

from tfc_container import ENTRY, START, MAX


def source_scene(root, source_hash, rows):
    if not any(row['classname'] == 'func_brush' for row in rows):
        return None
    receipt = root / 'bsp-collision.json'
    if not receipt.is_file():
        return None
    from map_world_collision_scene import load_source_scene_ir
    from universal_pipeline import read

    data = read(receipt)
    if data['source_sha256'] != source_hash:
        raise ValueError('Inline model collision receipt belongs to another BSP')
    if not data.get('source_ir'):
        return None
    return load_source_scene_ir(root / 'collision.rscm', source_hash, data['source_ir']['sha256'])


def bind(scene, rows, models, header, masks):
    """Return entity bindings and inactive collision nodes for empty separators.

    The native world route currently skips the inline render and CM ranges.
    Never bind an original ordinal to an environment volume or trigger.
    """
    result, targets = {}, {}
    nodes = bytearray()
    _, node_size, node_ver, node_four = ENTRY.unpack_from(header, 16 + 18 * 16)
    _, leaf_size, leaf_ver, leaf_four = ENTRY.unpack_from(header, 16 + 19 * 16)
    _, _, mask_ver, mask_four = ENTRY.unpack_from(header, 16 + 16 * 16)
    if (
        node_ver
        or leaf_ver
        or mask_ver
        or node_four
        or leaf_four
        or mask_four
        or not node_size
        or node_size % 64
        or leaf_size % 4
        or not masks
        or len(masks) % 4
        or len(masks) > 1024
    ):
        return result, nodes
    contents = [v for v, in struct.iter_unpack('<I', masks)]
    zero = contents.index(0) if 0 in contents else len(contents)
    world_first, world_count = struct.unpack_from('<II', models, 24)
    (base,) = struct.unpack_from('<I', models, 40)
    for row in rows:
        if row['classname'] != 'func_brush':
            continue
        requirements = row['requirements']
        refs = [r['value'] for r in requirements if r['kind'] == 'brush_submodel_compilation']
        if (
            len(refs) != 1
            or not re.fullmatch(r'\*[1-9][0-9]{0,4}', refs[0])
            or any(
                [v for k, v in row[key] if k.lower() == 'model'] != refs
                for key in ('source_properties', 'target_properties')
            )
        ):
            continue
        index = int(refs[0][1:])
        if index > len(scene.inline_bindings):
            continue
        at = index * 32
        *bounds, first, count = struct.unpack_from('<6fII', scene.tables[14], at)
        bindings = scene.inline_bindings[index - 1]
        info = result[row['entity']] = dict(
            source_model=refs[0], source_first_mesh=first, source_mesh_count=count, source_collision_count=len(bindings)
        )
        if (
            count
            or bindings
            or zero >= 256
            or not row['native_factory_registered']
            or row.get('native_class') != 'CFuncBrush'
            or any(r['kind'] not in ('kv_consumer_unproven', 'brush_submodel_compilation') for r in requirements)
            or any(
                [v for k, v in row[key] if k == 'editorclass'] != ['func_brush_navmesh_separator']
                for key in ('source_properties', 'target_properties')
            )
            or not all(map(math.isfinite, bounds))
            or any(a > b for a, b in zip(bounds[:3], bounds[3:]))
        ):
            continue
        if index not in targets:
            if len(models) // 64 >= 65536:
                continue
            targets[index] = '*' + str(len(models) // 64)
            # Match the inactive four-lane BVH in map_tf2_s3_collision._convert.
            models.extend(
                struct.pack(
                    '<6f6I4f',
                    *bounds,
                    world_first + world_count,
                    0,
                    (node_size + len(nodes)) // 64,
                    leaf_size // 4,
                    base,
                    0,
                    0,
                    0,
                    0,
                    1 / 65536
                )
            )
            nodes.extend(struct.pack('<8h', *([1] * 4 + [-1] * 4)) * 3 + struct.pack('<4I', zero, 0, 17, 17))
        info['target_model'] = targets[index]
    if nodes and zero == len(contents):
        masks.extend(bytes(4))
    return result, nodes


def copy_scene(src, dst, header, nodes):
    """Insert new nodes in the normal streaming copy, without duplicating lump 18."""
    if not nodes:
        shutil.copyfileobj(src, dst, 1024 * 1024)
        return
    size = src.seek(0, 2)
    offset, length, _, _ = ENTRY.unpack_from(header, 16 + 18 * 16)
    cut = offset + length
    if offset < START or cut > size or size + len(nodes) > MAX:
        raise ValueError('Invalid inline collision node extent')
    updated = bytearray(header)
    game = None
    for i, (off, n, ver, four) in enumerate(ENTRY.iter_unpack(header[16:])):
        if not n:
            continue
        if off < START or off + n > size or off < cut < off + n:
            raise ValueError('Invalid BSP extent during inline model assembly')
        if off >= cut:
            if i == 35:
                src.seek(off)
                if n < 20 or src.read(20) != struct.pack('<5I', 1, 0x73707270, 47 << 16, off + 20, n - 20):
                    raise ValueError('Unsupported absolute game lump relocation')
                game = off + len(nodes)
            off += len(nodes)
        if i == 18:
            n += len(nodes)
        ENTRY.pack_into(updated, 16 + i * 16, off, n, ver, four)
    dst.write(updated)
    src.seek(START)
    while src.tell() < cut:
        chunk = src.read(min(1024 * 1024, cut - src.tell()))
        if not chunk:
            raise ValueError('Truncated BSP in inline collision copy')
        dst.write(chunk)
    dst.write(nodes)
    shutil.copyfileobj(src, dst, 1024 * 1024)
    if game is not None:
        dst.seek(game + 12)
        dst.write(struct.pack('<I', game + 20))
