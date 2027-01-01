"""Original in-process model/rig/animation entrypoints and material helpers.

Model conversion uses this candidate's independently authored resource_model
package. External model/animation executable routes are retired. Existing
read-only and material repair helpers retain their separate format attribution:
r-ex/rexx, RSX/RePak, R5-AnimConv contributors, rika and Kawe Mazidjatari (Amos).
"""

from __future__ import annotations

import hashlib
import threading
import json
import math
import os
from pathlib import Path, PurePosixPath
from typing import NamedTuple
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_job_log  # noqa: E402
import rut_scratch  # noqa: E402

from porting_core import material_route_key, vmt_texture_route
from vmt_recipe_registry import engine_texture
import runtime_skins
import re
import shutil
import struct
import tempfile
from resource_model.format_profiles import limit, studio

# MDL/RMDL headers declare their length and every offset as signed int32.
MAX_BYTES = 0x7FFFFFFF


def _check(ok, message):
    if not ok:
        raise ValueError(message)


def _range(data, at, size):
    _check(0 <= at <= len(data) and 0 <= size <= len(data) - at, "Binary field exceeds the asset bounds")


def _unpack(fmt, data, at):
    _range(data, at, struct.calcsize(fmt))
    return struct.unpack_from(fmt, data, at)


def _int(data, at):
    return _unpack("<i", data, at)[0]


def _hdr(data, field, version=None):
    """int32 studio header field located by the studio-mdl format profile."""
    if version is None:
        version = _int(data, studio("version", "*"))
    return _int(data, studio(field, version))


def _string(data, at):
    _range(data, at, 1)
    end = data.find(b"\0", at)
    _check(end >= at, "Unterminated model string")
    return data[at:end].decode("ascii")


def _read(path):
    _check(path.is_file() and path.stat().st_size <= MAX_BYTES, "Missing or excessive model/animation file")
    return path.read_bytes()


def _bone_names(data, stride):
    count, start = _unpack("<ii", data, 160)
    _check(0 < count <= 256, "Unsupported bone count (expected 1-256)")
    _range(data, start, count * stride)
    result = []
    for i in range(count):
        at = start + i * stride
        name = _string(data, at + _int(data, at))
        parent = _int(data, at + 4)
        _check(-1 <= parent < count and parent != i, "Invalid model bone parent")
        result.append((name, parent))
    _check(len({n for n, _ in result}) == count, "Duplicate bone names")
    for i in range(count):
        seen = set()
        while i != -1:
            _check(i not in seen, "Cyclic bone hierarchy")
            seen.add(i)
            i = result[i][1]
    return result


def _modifiers(data, base):
    start, count = _unpack("<ii", data, base + 184)
    _check(count >= 0, "Invalid activity modifier count")
    _range(data, base + start, count * 8)
    result = []
    for i in range(count):
        at = base + start + i * 8
        name = _string(data, at + _int(data, at))
        result.append((name, data[at + 4]))
    return result


def _safe_leaf(name):
    _check(bool(name) and name not in (".", ".."), "Empty asset filename")
    _check(len(name) <= limit("file_name"), f"Asset filename is longer than Windows allows ({limit('file_name')}): {name}")
    _check(
        not any(ord(c) < 32 or c in '<>:"/\\|?*' for c in name) and not name.endswith((".", " ")),
        "Unsafe asset filename",
    )
    _check(
        name.split(".", 1)[0].casefold()
        not in {"con", "prn", "aux", "nul", *(f"com{i}" for i in range(1, 10)), *(f"lpt{i}" for i in range(1, 10))},
        "Reserved Windows asset filename",
    )
    return name


def _source_physics(data):
    """Describe the bounded embedded MDLv53 physics; do not infer S3 parity."""
    _check(data[:4] == b"IDST" and _hdr(data, 'version') == 53, "Source physics inspection requires TF|2 MDLv53")
    _range(data, 440, 20)
    offset, size = _hdr(data, 'phy_offset'), _hdr(data, 'phy_size')
    _check(size >= 0, "Invalid negative source physics size")
    if size:
        _range(data, offset, size)
    return {
        "bytes": size,
        "offset": offset if size else None,
        "sha256": hashlib.sha256(data[offset : offset + size]).hexdigest() if size else None,
        "format": "TF|2 embedded VPHY" if size else "none",
    }


def _apply_physics_policy(converted, source_physics, mode):
    """Return model bytes plus an explicit collision decision.

    The admitted rmdlconv route copies the old size declaration but does not
    translate or emit legacy physics. A matching size is not compatibility
    evidence, so it is never used to silently install an unconverted TF|2 PHY.
    """
    _check(mode in {"omit", "preserve"}, "Choose physics mode 'omit' or 'preserve'")
    _check(
        converted[:4] == b"IDST" and _int(converted, 4) == 54, "Physics policy requires the converted RMDLv54 layout"
    )
    _range(converted, 476, 4)
    size = _int(converted, 476)
    _check(
        size >= 0 and size in {0, source_physics["bytes"]},
        "Converted physics size differs from the source and has no verified conversion route",
    )
    if mode == "preserve" and source_physics["bytes"]:
        raise ValueError(
            "Preserving TF|2 collision is unsupported by this conversion profile: "
            "rmdlconv does not translate the embedded VPHY to verified S3 physics. "
            "Choose 'omit' for a visual-only model; the source physics remains unchanged."
        )
    result = dict(
        mode=mode,
        source_bytes=source_physics["bytes"],
        source_sha256=source_physics["sha256"],
        converted_declared_bytes=size,
        output_bytes=0,
        collision_preserved=False,
    )
    if not size:
        result["status"] = "none" if not source_physics["bytes"] else "omitted_by_converter"
        return converted, result
    output = bytearray(converted)
    struct.pack_into("<i", output, 476, 0)
    # An explicit omit policy changes exactly this verified declaration. Other
    # header fields, hitboxes, skinning, mesh and animation data remain intact.
    _check(
        output[:476] == converted[:476] and output[480:] == converted[480:],
        "Physics omission changed unrelated model bytes",
    )
    result["status"] = "omitted"
    return bytes(output), result


def _static_single_bone_source(data, bones, includes, animation_count, animation_at):
    """Admit only identity-root, one-frame geometry, not skeletal animation.

    The static-prop flag does not matter: both games also have loose physics models with 1 bone and rigid surfaces."""
    _check(not _hdr(data, 'flags') & 0x2000000, 'Single-bone secondary UV streams require a separate verified route')
    _check(bones[0][1] == -1 and not includes, 'Single-bone included/composed rigs are unsupported')
    bone = _hdr(data, 'boneindex')
    pose = _unpack('<10f', data, bone + 32)
    identity = (0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0)
    _check(
        all(math.isfinite(v) and abs(v - w) <= 1e-6 for v, w in zip(pose, identity)),
        'Single-bone static geometry requires an identity rest root',
    )
    _check(
        all(_int(data, animation_at + i * 92 + 16) == 1 for i in range(animation_count)),
        'Animated single-bone models require a separate skeletal conversion route',
    )
    offset, size = _hdr(data, 'vvd_offset'), _hdr(data, 'vvd_size')
    _range(data, offset, size)
    _check(size >= 64 and data[offset : offset + 4] == b'IDSV', 'Single-bone static model lacks embedded VVD geometry')
    lod_count = _int(data, offset + 12)
    _check(_int(data, offset + 4) == 4 and 1 <= lod_count <= 8, 'Invalid static VVD revision or LOD count')
    count = _int(data, offset + 16)
    vertex = _int(data, offset + 56)
    _check(
        0 < count and vertex >= 64 and vertex + count * 48 <= size, 'Invalid or excessive single-bone VVD vertex extent'
    )
    wide_positions = False
    start = offset + vertex
    rows = memoryview(data)[start : start + count * 48]
    for fields in struct.iter_unpack('<3f4B8f', rows):
        _check(fields[:7] == (1.0, 0.0, 0.0, 0, 0, 0, 1), 'Single-bone VVD has non-neutral or foreign-bone weights')
        _check(all(map(math.isfinite, fields[7:])), 'Non-finite static VVD vertex')
        x, y, z = fields[7:10]
        wide_positions |= not (
            -1024 <= x <= 1024 - 1 / 1024 and -1024 <= y <= 1024 - 1 / 1024 and -2048 <= z <= 2048 - 1 / 1024
        )
    vtx_offset, vtx_size = _hdr(data, 'vtx_offset'), _hdr(data, 'vtx_size')
    _range(data, vtx_offset, vtx_size)
    vtx = data[vtx_offset : vtx_offset + vtx_size]
    _check(
        len(vtx) >= 36 and _int(vtx, 0) == 7 and _int(vtx, 20) == lod_count and _int(vtx, 28) == 1,
        'Single-bone static geometry requires one VTX bodypart and matching VVD/VTX LOD counts',
    )
    part = _int(vtx, 32)
    _range(vtx, part, 8)
    _check(_int(vtx, part) == 1, 'Single-bone static geometry requires one bodypart model')
    model = part + _int(vtx, part + 4)
    _range(vtx, model, 8)
    _check(_int(vtx, model) == lod_count, 'Static model and VTX LOD counts differ')
    lod_start = model + _int(vtx, model + 4)
    _range(vtx, lod_start, lod_count * 12)
    _check(_hdr(data, 'numbodyparts') == 1, 'Static MDL bodypart count differs from VTX')
    part = _hdr(data, 'bodypartindex')
    _range(data, part, 16)
    _check(_int(data, part + 4) == 1, 'Static MDL model count differs from VTX')
    model = part + _int(data, part + 12)
    _range(data, model, 148)
    mdl_meshes, mesh_relative = _unpack('<ii', data, model + 72)
    mesh_start = model + mesh_relative
    _check(
        0 < mdl_meshes and _int(data, model + 80) == count and _int(data, model + 84) == 0,
        'Static MDL mesh/vertex layout differs from VTX/VVD',
    )
    _range(data, mesh_start, mdl_meshes * 116)
    material_indices = []
    cursor = 0
    for i in range(mdl_meshes):
        at = mesh_start + i * 116
        material = _int(data, at)
        _check(0 <= material < _hdr(data, 'numtextures'), 'Static source mesh has invalid material index')
        length = _int(data, at + 8)
        _check(length > 0 and _int(data, at + 12) == cursor, 'Invalid static MDL mesh vertex range')
        material_indices.append(material)
        cursor += length
    _check(cursor == count, 'Static MDL/VVD vertex counts differ')
    num_fixups, fixup_offset = _unpack('<ii', data, offset + 48)
    _check(0 <= num_fixups <= count, 'Invalid VVD fixup count')
    if num_fixups:
        _check(64 <= fixup_offset and fixup_offset + num_fixups * 12 <= vertex, 'Invalid VVD fixup table extent')
    fixups = [_unpack('<iii', data, offset + fixup_offset + 12 * i) for i in range(num_fixups)]
    _check(
        all(
            0 <= lod < lod_count and 0 <= start <= count and 0 < length <= count - start
            for lod, start, length in fixups
        ),
        'Invalid VVD fixup record',
    )
    if fixups:
        # Prove exact coverage without materializing every vertex index.
        end = 0
        for _, first, length in sorted(fixups, key=lambda row: row[1]):
            _check(first == end, 'VVD fixups overlap or omit source vertices')
            end += length
        _check(end == count, 'VVD fixups overlap or omit source vertices')
    name = data[16:80].split(b'\0', 1)[0].decode('utf-8', 'replace') or '<unnamed MDLv53>'
    mesh_counts = []
    mesh_indices = []
    mesh_sources = []
    lod_switches = []
    for lod_index in range(lod_count):
        lod = lod_start + lod_index * 12
        meshes, relative, switch = _unpack('<iif', vtx, lod)
        _check(meshes == mdl_meshes and math.isfinite(switch), 'Invalid static VTX LOD mesh count or switch distance')
        lod_switches.append(switch)
        start = lod + relative
        _range(vtx, start, meshes * 9)
        declared = _int(data, offset + 16 + lod_index * 4)
        mapping = (
            [i for use, source_at, length in fixups if use >= lod_index for i in range(source_at, source_at + length)]
            if fixups
            else range(declared)
        )
        # A terminal cull LOD has a switch distance but no geometry. Every
        # MDL/VTX slot below must also be empty for this mapping to pass.
        cull_lod = lod_index == lod_count - 1 and declared == 0 and not mapping
        _check(
            cull_lod or (0 < declared <= count and 0 < len(mapping) <= count),
            f'{name} LOD {lod_index}: Invalid static VVD LOD vertex count {declared}',
        )
        base_vertex = 0
        for i in range(meshes):
            mdlat = mesh_start + i * 116
            if lod_count == 1:
                span = _int(data, mdlat + 8)
            else:
                span = _int(data, mdlat + 52 + lod_index * 4)
            mesh = start + i * 9
            groups, rel = _unpack('<ii', vtx, mesh)
            context = f'{name} LOD {lod_index} mesh {i}'
            # MDLv53 retains the material slot when a lower LOD drops a mesh.
            # VTX must independently confirm that it consumes no VVD vertices.
            if lod_index > 0 and span == 0 and groups == 0:
                mesh_counts.append(0)
                mesh_sources.append([])
                mesh_indices.append((vtx_offset + mesh, 0))
                continue
            _check(
                0 < span <= len(mapping) - base_vertex,
                f'{context}: Invalid source LOD mesh vertex span {span} at {base_vertex} '
                f'of {len(mapping)} (groups={groups})',
            )
            _check(groups == 1, f'{context}: Single-bone static geometry requires one strip group per mesh')
            group = mesh + rel
            _range(vtx, group, 33)
            vertices, rel = _unpack('<ii', vtx, group)
            entries = group + rel
            _check(0 < vertices <= 65536, f'{context}: Invalid static VTX vertex count')
            _range(vtx, entries, vertices * 9)
            _check(_int(vtx, group + 16) == 1, f'{context}: Single-bone static geometry requires one strip per mesh')
            records = memoryview(vtx)[entries : entries + vertices * 9]
            remap = [j for j, in struct.iter_unpack('<4xH3x', records)]
            _check(all(j < span for j in remap), f'{context}: VTX vertex exceeds the source LOD mesh span')
            mesh_sources.append([mapping[base_vertex + j] for j in remap])
            base_vertex += span
            indices, index_relative = _unpack('<ii', vtx, group + 8)
            index_start = group + index_relative
            _check(0 < indices and indices % 3 == 0, f'{context}: Invalid static VTX triangle count')
            _range(vtx, index_start, indices * 2)
            mesh_indices.append((vtx_offset + index_start, indices))
            mesh_counts.append(vertices)
        _check(
            base_vertex == len(mapping),
            f'{context}: Static VTX/VVD LOD vertex spans differ ({base_vertex} vs {len(mapping)})',
        )
    color_offset = None
    if _hdr(data, 'flags') & 0x1000000:
        vvc_offset, vvc_size = _hdr(data, 'vvc_offset'), _hdr(data, 'vvc_size')
        _range(data, vvc_offset, vvc_size)
        vvc = data[vvc_offset : vvc_offset + vvc_size]
        _check(
            len(vvc) >= 56
            and vvc[:4] == b'IDCV'
            and _int(vvc, 4) == 1
            and _int(vvc, 12) == lod_count
            and _int(vvc, 16) == count,
            'Invalid static VVC color header/count',
        )
        color = _int(vvc, 48)
        _check(color >= 56, 'Static VVC colors overlap the header')
        _range(vvc, color, count * 4)
        color_offset = vvc_offset + color
    return {
        'vertices': count,
        'vvd_offset': offset,
        'vertex_offset': offset + vertex,
        'lods': lod_switches,
        'mesh_vertices': mesh_counts,
        'mesh_indices': mesh_indices,
        'mesh_sources': mesh_sources,
        'color_offset': color_offset,
        'material_indices': material_indices,
        'wide_positions': wide_positions,
    }


def _repair_single_bone_geometry(original, converted, geometry, metadata):
    """Strip only proven neutral bone-zero weights; preserve rigid vertex data."""
    source = metadata['static_geometry']
    vertex_count = source['vertices']
    _check(
        len(geometry) >= 224
        and geometry[:4] == b'0tVG'
        and _int(geometry, 4) == 1
        and _int(geometry, 12) == len(geometry),
        'Unsupported static vertex-group header',
    )
    mesh_at, mesh_count = _unpack('<QQ', geometry, 32)
    index_at, index_count = _unpack('<QQ', geometry, 48)
    vertex_at, vertex_bytes = _unpack('<QQ', geometry, 64)
    extra_at, extra_count = _unpack('<QQ', geometry, 80)
    lod_at, lods = _unpack('<QQ', geometry, 112)
    _check(
        lods == len(source['lods']) and extra_count == 0 and 0 < mesh_count,
        'Unsupported static geometry LOD/weight layout',
    )
    _range(geometry, mesh_at, mesh_count * 72)
    _range(geometry, index_at, index_count * 2)
    _range(geometry, vertex_at, vertex_bytes)
    _range(geometry, lod_at, lods * 8)
    _check(
        mesh_at + mesh_count * 72 <= vertex_at and index_at + index_count * 2 <= vertex_at,
        'Static geometry tables overlap the vertex buffer',
    )
    meshes_per_lod = len(source['material_indices'])
    for i, switch in enumerate(source['lods']):
        first, count, distance = _unpack('<HHf', geometry, lod_at + i * 8)
        _check(
            first == i * meshes_per_lod and count == meshes_per_lod and distance == switch,
            'Static geometry LOD mesh table or switch distance differs',
        )
    material_count, type_at = _int(converted, 208), _int(converted, 204)
    _range(converted, type_at, material_count)
    _check(
        material_count > 0
        and all(_material_family(k) == 'rigid' for k in converted[type_at : type_at + material_count]),
        'Single-bone model did not retain rigid material families',
    )
    _check(mesh_count == len(source['mesh_vertices']), 'Static converted mesh count differs from source')
    _check(_int(converted, 236) == 1, 'Static converted bodypart count differs')
    part = _int(converted, 240)
    _range(converted, part, 16)
    _check(_int(converted, part + 4) == 1, 'Static converted model count differs')
    model = part + _int(converted, part + 12)
    _range(converted, model, 136)
    count, relative = _unpack('<ii', converted, model + 76)
    meshes_start = model + relative
    _check(count == meshes_per_lod, 'Static converted MDL/VG mesh counts differ')
    _range(converted, meshes_start, count * 92)
    material_indices = [_int(converted, meshes_start + i * 92) for i in range(count)]
    _check(material_indices == source['material_indices'], 'Static converted mesh material indices differ from source')
    replacement = bytearray()
    mesh_changes = []
    seen = 0
    removed = 0
    position_error = 0.0
    colors_restored = 0
    widen = source['wide_positions']
    expanded = 0
    for i in range(mesh_count):
        at = mesh_at + i * 72
        flags, offset, stride, count = _unpack('<QIII', geometry, at)
        weighted = flags & 0x7000
        _check(
            weighted in {0, 0x5000}
            and flags & 3 in {1, 2}
            and flags & 0x200
            and flags & 0x2000000
            and not flags & 0x200000000,
            'Unsupported static vertex format or weight flags',
        )
        position_bytes = 8 if flags & 2 else 12
        _check(
            bool(flags & 0x10) == (source.get('color_offset') is not None),
            'Static vertex-color presence differs from source',
        )
        _check(
            count == source['mesh_vertices'][i] if i < len(source['mesh_vertices']) else False,
            'Static converted mesh vertex count differs from source',
        )
        expected = (
            position_bytes
            + 4
            + (4 if flags & 0x10 else 0)
            + 8
            + (8 if flags & 0x200000000 else 0)
            + (8 if weighted else 0)
        )
        _check(
            stride == expected and count > 0 and offset + count * stride <= vertex_bytes,
            'Static mesh vertex stride or extent differs',
        )
        _check(
            offset == sum(old_count * old_stride for _, _, old_stride, old_count in mesh_changes),
            'Static vertex buffers are not contiguous in mesh order',
        )
        io, ic = _unpack('<ii', geometry, at + 32)
        _check(io >= 0 and ic >= 0 and io + ic <= index_count and ic % 3 == 0, 'Invalid static mesh triangle extent')
        # One bulk unpack instead of a bounds-checked unpack per index.
        _check(
            max(_unpack(f'<{ic}H', geometry, index_at + io * 2), default=0) < count,
            'Static triangle index exceeds its mesh vertices',
        )
        source_index, source_count = source['mesh_indices'][i]
        _check(
            ic == source_count
            and geometry[index_at + io * 2 : index_at + (io + ic) * 2]
            == original[source_index : source_index + ic * 2],
            'Static converted triangle indices differ from source',
        )
        new_offset = len(replacement)
        for j in range(count):
            start = vertex_at + offset + j * stride
            record = geometry[start : start + stride]
            if weighted:
                _check(
                    record[position_bytes : position_bytes + 8] == b'\xff\x7f' + bytes(6),
                    'Static converter weights are not neutral bone-zero weights',
                )
                record = record[:position_bytes] + record[position_bytes + 8 :]
                removed += 8
            source_index = source['mesh_sources'][i][j]
            src = source['vertex_offset'] + source_index * 48
            expected_position = _unpack('<3f', original, src + 16)
            if flags & 2:
                packed = _unpack('<Q', record, 0)[0]
                position = (
                    (packed & 0x1FFFFF) / 1024.0 - 1024.0,
                    ((packed >> 21) & 0x1FFFFF) / 1024.0 - 1024.0,
                    (packed >> 42) / 1024.0 - 2048.0,
                )
            else:
                position = _unpack('<3f', record, 0)
            if widen and flags & 2:
                record = original[src + 16 : src + 28] + record[8:]
                position = expected_position
                expanded += 4
            error = max(abs(a - b) for a, b in zip(position, expected_position))
            position_error = max(position_error, error)
            _check(
                all(math.isfinite(v) for v in position) and error <= 1 / 1024.0 + 1e-6,
                'Static converted positions differ from source beyond packed precision',
            )
            if flags & 0x10:
                color_at = (12 if widen else position_bytes) + 4
                source_at = source['color_offset'] + source_index * 4
                rgba = original[source_at : source_at + 4]
                if record[color_at : color_at + 4] != rgba:
                    colors_restored += 1
                record = record[:color_at] + rgba + record[color_at + 4 :]
            uv_at = (12 if widen else position_bytes) + 4 + (4 if flags & 0x10 else 0)
            _check(
                record[uv_at : uv_at + 8] == original[src + 40 : src + 48], 'Static converted UVs differ from source'
            )
            replacement.extend(record)
            seen += 1
        mesh_changes.append((at, new_offset, stride, count))
    _check(
        seen == sum(source['mesh_vertices']) and sum(c * s for _, _, s, c in mesh_changes) == vertex_bytes,
        'Static converted vertex count/buffer differs from source',
    )
    after = bytearray(geometry[:vertex_at]) + replacement + geometry[vertex_at + vertex_bytes :]
    delta = len(replacement) - vertex_bytes
    for at, new_offset, stride, count in mesh_changes:
        flags = _unpack('<Q', geometry, at)[0]
        weighted = bool(flags & 0x5000)
        growth = 4 if widen and flags & 2 else 0
        output_flags = (flags & ~3) | 1 if widen else flags
        struct.pack_into(
            '<QII', after, at, output_flags & ~0x5000, new_offset, stride - (8 if weighted else 0) + growth
        )
        struct.pack_into('<ii', after, at + 40, 0, 0)
    for at in (16, 32, 48, 64, 80, 96, 112, 128, 144):
        offset = _unpack('<Q', geometry, at)[0]
        if offset >= vertex_at + vertex_bytes:
            struct.pack_into('<Q', after, at, offset + delta)
    struct.pack_into('<Q', after, 72, len(replacement))
    struct.pack_into('<Q', after, 24, 0)  # no bone-remap stream is consumed
    struct.pack_into('<Q', after, 136, 0)  # no legacy weights are consumed
    struct.pack_into('<I', after, 12, len(after))
    _check(len(after) == len(geometry) - removed + expanded, 'Static geometry repair byte accounting differs')
    return bytes(after), {
        'route': 'single-bone-static-rigid',
        'source_vertices': vertex_count,
        'converted_vertices': seen,
        'meshes': mesh_count,
        'lods': lods,
        'neutral_weight_bytes_removed': removed,
        'position_stream': 'float32' if widen else 'original',
        'float_position_bytes_added': expanded,
        'maximum_position_error': position_error,
        'uv_bytes_preserved': True,
        'bones_added': 0,
        'source_mesh_material_indices': source['material_indices'],
        'converted_mesh_material_indices': material_indices,
        'triangle_index_bytes_preserved': True,
        'source_vertex_color_preserved': source.get('color_offset') is not None,
        'vertex_colors_restored': colors_restored,
    }


def _source_metadata(data):
    _check(data[:4] == b"IDST" and _hdr(data, 'version') == 53, "Only TF|2 MDLv53 conversion is implemented")
    _check(len(data) >= 408 and _hdr(data, 'length') == len(data), "Model declared length mismatch")
    bones = _bone_names(data, 244)
    included_count, included_at = _unpack("<ii", data, 340)
    _check(included_count >= 0, "Invalid included-model count")
    _range(data, included_at, included_count * 8)
    includes = []
    for i in range(included_count):
        at = included_at + i * 8
        label, name = _unpack("<ii", data, at)
        _check(not label or not _string(data, at + label), "Named included-model aliases are not supported")
        route = re.sub("/+", "/", _string(data, at + name).replace("\\", "/"))  # the Marvin names models//robots
        _check(
            route.casefold().startswith("models/")
            and route.casefold().endswith(".mdl")
            and ":" not in route
            and all(p not in {"", ".", ".."} for p in route.split("/")),
            "Unsafe included-model route",
        )
        includes.append(route)
    count, start = _unpack("<ii", data, 192)
    _check(0 <= count, "Invalid source sequence count")
    _range(data, start, count * 232)
    animation_count, animation_at = _unpack("<ii", data, 184)
    _check(0 <= animation_count, "Invalid source animation count")
    _range(data, animation_at, animation_count * 92)
    sequences = {}
    for i in range(count):
        at = start + i * 232
        label = _string(data, at + _int(data, at + 4))
        leaf = _safe_leaf(label.replace("\\", "/").rsplit("/", 1)[-1])
        _check(leaf.casefold() not in sequences, "Sequence basename collisions cannot be represented safely")
        layers, layer_offset = _unpack("<ii", data, at + 148)
        _check(0 <= layers, "Invalid source autolayer count")
        _range(data, at + layer_offset, layers * 24)
        layer_values = []
        for j in range(layers):
            layer_at = at + layer_offset + j * 24
            sequence, pose, flags = _unpack("<hhI", data, layer_at)
            _check(0 <= sequence < count, "Source autolayer sequence index is invalid")
            layer_values.append((sequence, pose, flags, data[layer_at + 8 : layer_at + 24]))
        blends, blend_at = _unpack("<ii", data, at + 56)
        _check(0 <= blends, "Invalid source animation blend count")
        _range(data, at + blend_at, blends * 2)
        animations = []
        for j in range(blends):
            index = _unpack("<h", data, at + blend_at + j * 2)[0]
            _check(0 <= index < animation_count, "Source animation blend index is invalid")
            descriptor = animation_at + index * 92
            animations.append(
                {
                    "name": _string(data, descriptor + _int(data, descriptor + 4)),
                    "flags": _unpack("<I", data, descriptor + 12)[0],
                    "frames": _int(data, descriptor + 16),
                }
            )
        sequences[leaf.casefold()] = {
            "label": leaf,
            "modifiers": _modifiers(data, at),
            "layers": layer_values,
            "animations": animations,
        }
    materials, offset = _unpack("<ii", data, 208)
    _check(0 <= materials, "Invalid source material count")
    _range(data, offset, materials * 44)
    names = [_string(data, offset + i * 44 + _int(data, offset + i * 44)) for i in range(materials)]
    static_geometry = (
        _static_single_bone_source(data, bones, includes, animation_count, animation_at) if len(bones) == 1 else None
    )
    return {
        "bones": bones,
        "sequences": sequences,
        "materials": names,
        "includes": includes,
        "static_geometry": static_geometry,
        "physics": _source_physics(data),
    }


def included_routes(data):
    """The paths of the models that hold this model's animations, for every Source version that RUT converts.

    Some of Respawn's own models write a path with doubled slashes; the games find the files all the same.
    """
    from resource_model.source_project import _declared_includes

    return [re.sub(r'[\\/]+', '/', name) for _, name in _declared_includes(data)]


def included_model_graph(source):
    """Resolve only declared includes below this model's explicit models root.

    Keep library skeletons independent: their indices can differ from geometry.
    Ordered references are preserved; missing files and cycles block conversion.
    """
    source = Path(source).resolve(strict=True)
    try:
        metadata = _source_metadata(_read(source))
    except (ValueError, RuntimeError) as error:
        raise ValueError(f'{source}: {error}') from error
    if not metadata["includes"]:
        return []
    models = next((p for p in source.parents if p.name.casefold() == "models"), None)
    _check(models is not None, "Included models require a staged models/ directory with their exact routes")
    root = models.parent.resolve()
    visited, active, result = set(), set(), []

    def enter(path):
        path = path.resolve(strict=True)
        key = str(path).casefold()
        _check(key not in active, "Cyclic included-model graph")
        if key in visited:
            return None
        visited.add(key)
        active.add(key)
        data = _read(path)
        meta = _source_metadata(data)
        if path != source:
            target_bones = {n.casefold(): p for n, p in metadata["bones"]}
            common = [n for n, _ in meta["bones"] if n.casefold() in target_bones]
            _check(common, "Included animation rig has no bones in common with its model")
            for bone, parent in meta["bones"]:
                if bone.casefold() not in target_bones:
                    continue
                target_parent = target_bones[bone.casefold()]
                parent_name = meta["bones"][parent][0].casefold() if parent >= 0 else None
                expected = metadata["bones"][target_parent][0].casefold() if target_parent >= 0 else None
                _check(parent_name == expected, "Included rig has an incompatible parent for model bone: " + bone)
            result.append(
                {
                    "path": str(path),
                    "metadata": meta,
                    "sha256": hashlib.sha256(data).hexdigest(),
                    "matched_bones": len(common),
                }
            )
        return key, iter(meta["includes"])

    nested = [enter(source)]
    while nested:
        key, routes = nested[-1]
        route = next(routes, None)
        if route is None:
            active.remove(key)
            nested.pop()
            continue
        candidate = root / route
        _check(candidate.is_file(), "Missing included animation model: " + route)
        _check(
            not candidate.is_symlink() and candidate.resolve().is_relative_to(root),
            "Included animation model leaves the selected asset root",
        )
        if entered := enter(candidate):
            nested.append(entered)
    return result


def inspect_model(path, *, root=None, physics_mode=None, collision_tolerance=0.0):
    """Inspect Source48/49/52/53 with the original in-process metadata API."""
    from resource_model.inspection import inspect_source_model

    result = inspect_source_model(path, root=root, physics_mode=physics_mode, collision_tolerance=collision_tolerance)
    if result.get('supported'):
        from resource_model.animations import inspect_source_hierarchies

        try:
            records = inspect_source_hierarchies(Path(path).read_bytes())
            result['local_hierarchy_records'] = sum(map(len, records.values()))
            if result['local_hierarchy_records']:
                result['hierarchy_mode'] = 'valve2013-ramp-sampled'
        except ValueError as error:
            result['supported'] = False
            result['diagnostics'].append(
                {'code': 'invalid_source_hierarchy', 'severity': 'error', 'message': str(error)}
            )
            result['note'] = str(error)
    return result


def output_model_frame_profile(path):
    """Select material aliases from the emitted native VG header, not asset names."""
    path = Path(path).with_suffix('.vg')
    if not path.is_file():
        raise ValueError('Converted model geometry is missing: ' + str(path))
    data = path.read_bytes()
    if len(data) < 56:
        raise ValueError('Truncated converted VG header')
    mesh_at = struct.unpack_from('<Q', data, 32)[0]
    if mesh_at + 8 > len(data):
        raise ValueError('Converted VG mesh table is outside file')
    flags = struct.unpack_from('<Q', data, mesh_at)[0]
    return 'float32' if flags & 0xF00 == 0x900 else 'packed'


# Scans before and after staging see the same models at different paths.
# Reuse only successful content-bound summaries, never source buffers or paths.
_FRAME_PROFILES = {}
_FRAME_LOCK = threading.Lock()


def required_model_frame_profile(data, source=None, *, normals_from_faces=False):
    """Use native float TBN when Source53 physically contains zero normals.

    This is data-preserving layout selection, not normal repair. The matching
    material context must explicitly select an admitted float-input shader.
    Positions outside the packed range need it too. source is the model file, for versions with their vertices beside it.
    normals_from_faces: the profile when the writer gives those vertices the
    normals of their faces, which it does for the packed profile.
    """
    from resource_model.model import parse_model, embedded_companions
    from resource_model.geometry import vvd_summary

    if data[:4] != b'IDST' or _hdr(data, 'version') not in (48, 49, 52, 53):
        return 'packed'
    embedded = embedded_companions(data)
    stored = bool(embedded.get('vvd'))
    if not stored and source is not None:
        for kind in ('vvd', 'vvc'):
            if (file := Path(source).with_suffix('.' + kind)).is_file():
                embedded[kind] = file.read_bytes()
    if not embedded.get('vvd'):
        return 'packed'
    digest = hashlib.sha256(data)
    if not stored:
        digest.update(hashlib.sha256(embedded['vvd']).digest())
    key = digest.digest()
    with _FRAME_LOCK:
        if key in _FRAME_PROFILES:
            return _FRAME_PROFILES[key][normals_from_faces]
    model = parse_model(data)
    from resource_model.concurrency import resolve_execution

    resolve_execution(
        1, 'serial', 1, expanded_work_bytes=12 * sum(len(raw) for key, raw in embedded.items() if key in ('vvd', 'vvc'))
    )
    zero_normal, low, high = vvd_summary(
        embedded['vvd'],
        model.checksum,
        embedded.get('vvc'),
        colors=bool(model.flags & 0x1000000),
        uv2=bool(model.flags & 0x2000000),
    )
    outside = not model.flags & 0x10 and any(
        not 0 <= round((axis + bias) * 1024) < limit
        for corner in (low, high)
        for axis, bias, limit in zip(corner, (1024, 1024, 2048), (1 << 21, 1 << 21, 1 << 22))
    )
    profiles = tuple('float32' if needed else 'packed' for needed in ((zero_normal and stored) or outside, outside))
    with _FRAME_LOCK:
        _FRAME_PROFILES[key] = profiles
    return profiles[normals_from_faces]


def route_suffixes(index):
    # Exact paths take precedence. Index every component boundary once for
    # prefixed archives, preserving ambiguous matches across archive folders.
    suffixes = {}
    for route, paths in index.items():
        while '/' in route:
            route = route.split('/', 1)[1]
            suffixes.setdefault(route, []).extend(paths)
    return suffixes


def _material_index(root, cache=None):
    """Index the material files under an export root. Every model of a batch
    shares the root, so a batch passes one ``cache`` dict to walk it once; the
    cache never outlives the batch, so later scans see added/removed files."""
    key = ('index', os.path.normcase(str(root)))
    cached = cache.get(key) if cache is not None else None
    if cached is not None:
        return cached
    index = {}
    relevant = {".vmt", ".json", ".dds", ".vtf", ".msw", ".uber"}
    from port_packages import tree_files

    # The walk leaves links out, so every file below the real root is at its real place.
    real_root = Path(root).resolve()
    for file in tree_files(real_root, without={".port-reports"}, links="skip"):
        if file.suffix.casefold() in relevant:
            index.setdefault(file.relative_to(real_root).as_posix().casefold(), []).append(file)
    suffixes = route_suffixes(index)
    if cache is not None:
        cache[key] = index, suffixes
    return index, suffixes


def discover_model_materials(source, root, material_policy="compatible", source_evidence=None, discovery_cache=None):
    """Resolve exact material paths and their loose companions in chosen root.

    No game-directory/drive search and no basename-only template substitutions.
    Missing, GUID-only and ambiguous references remain visible to preflight.
    """
    source, root = Path(source).resolve(), Path(root).resolve()
    _check(root.is_dir() and source.is_relative_to(root), "The model must be inside the chosen asset root")
    data = _read(source)
    version = _hdr(data, 'version') if data[:4] == b"IDST" else None
    packed_vertex_color = None
    mesh_vertex_color = None
    if version in (48, 49, 52, 53):
        from resource_model.model import parse_model

        model_meta = parse_model(data)
        from resource_model.material_search import model_material_names

        # Skins that the source game adds when it loads the model have full material names already.
        names = model_material_names(model_meta, source) + runtime_skins.materials(source)
        preferred = 'fix' if model_meta.flags & 0x10 else 'skn'
        # This candidate's original native writer always emits float positions.
        # RGDP is inappropriate even when the source positions fit its range.
        draw_family = 'rgdc' if preferred == 'fix' else 'sknp'
        mesh_vertex_color = bool(model_meta.flags & 0x1000000)
        if draw_family == 'rgdc':
            packed_vertex_color = mesh_vertex_color
    elif version == 54:
        _check(_hdr(data, 'length') == len(data), "RMDL declared length mismatch")
        count, at = _unpack("<ii", data, 208)
        _check(0 <= count, "Invalid RMDL material count")
        _range(data, at, count * 12)
        names = [_string(data, at + i * 12 + _int(data, at + i * 12)) for i in range(count)]
        preferred = "rgdp" if _hdr(data, 'flags') & 0x10 else "sknp"
        draw_family = preferred
    else:
        raise ValueError("Model material discovery supports Source48/49/52/53 and explicit loose RMDL54 layouts")
    index, suffixes = _material_index(root, discovery_cache)
    # Registered GUID references may point at friendly-named RSX exports. Only
    # accept an alternate filename from this extraction's bounded hash evidence;
    # do not guess a material from its basename or JSON constants.
    # Verify each material's source evidence once per batch, not once per model.
    identity_key = ('identity', os.path.normcase(str(root)), id(source_evidence))
    identity_cached = discovery_cache.get(identity_key) if discovery_cache is not None else None
    if (
        source_evidence is not None
        and identity_cached is not None
        and identity_cached[0] is source_evidence
        and identity_cached[1] == len(source_evidence)
    ):
        material_identities = identity_cached[2]
        source_evidence_verified = True
    else:
        material_identities = {}
        source_evidence_verified = False
    if source_evidence is not None and not source_evidence_verified:
        _check(isinstance(source_evidence, dict), "Invalid source-version evidence")
        from port_packages import _sha256

        indexed = {file for files in index.values() for file in files}
        for raw, metadata in source_evidence.items():
            if not isinstance(metadata, dict) or metadata.get("type") != "matl":
                continue
            file = Path(raw)
            if file not in indexed:  # The index holds only real files below the root.
                _check(
                    file.is_absolute() and not file.is_symlink(),
                    "Material source evidence must identify an absolute non-symlink file",
                )
                file = file.resolve()
                _check(
                    file.is_relative_to(root) and file.is_file(),
                    "Material source evidence leaves the chosen root or has no JSON export",
                )
            _check(
                file.suffix.casefold() == ".json",
                "Material source evidence leaves the chosen root or has no JSON export",
            )
            _check(
                _sha256(file) == metadata.get("sha256"),
                "Material export changed after its source identity was recorded",
            )
            value = metadata.get("guid")
            try:
                guid = int(value, 0) if isinstance(value, str) else int(value)
            except (ValueError, TypeError, OverflowError):
                raise ValueError("Material source evidence contains an invalid GUID") from None
            _check(
                not isinstance(value, bool) and 0 < guid <= 0xFFFFFFFFFFFFFFFF,
                "Material source evidence contains an invalid GUID",
            )
            material_identities.setdefault(guid, set()).add(file)
        if discovery_cache is not None:
            discovery_cache[identity_key] = (
                source_evidence,
                len(source_evidence),
                {guid: set(files) for guid, files in material_identities.items()},
            )
    found, missing, queue = set(), set(), []
    absent = {}
    # issue -> what a source package would have to hold for it
    packaged = {}

    def normalized(reference):
        _check(isinstance(reference, str), "Non-text asset reference")
        value = reference.replace("\\", "/").strip()
        parts = PurePosixPath(value).parts
        _check(
            value and not value.startswith("/") and ":" not in value and ".." not in parts,
            "Asset reference escapes the chosen root: " + value,
        )
        return value.casefold().removeprefix("./")

    def lookup(routes):
        # Exact relative routes first; a containing export/archive directory can
        # add a prefix, but the complete original route still has to match.
        direct = {p for route in routes for p in index.get(route, [])}
        if direct:
            return direct
        return {p for route in routes for p in suffixes.get(route, ())}

    def add(file):
        if file not in found:
            found.add(file)
            queue.append(file)

    def material(reference, owner="model"):
        try:
            route = normalized(reference)
            if re.fullmatch(r"0x[0-9a-f]{1,16}", route):
                candidates = material_identities.get(int(route, 16), set())
                if not candidates and source_evidence is None:
                    candidates = lookup({f"material/{route}.json", f"materials/{route}.vmt"})
            else:
                route = material_route_key(route, (".vmt", ".rpak", ".json"), fold=False)
                first = lookup({f"material/{route}_{preferred}.json"})
                candidates = first or lookup({f"material/{route}.json", f"materials/{route}.vmt"})
            if len(candidates) != 1:
                issue = f"{owner}: {'ambiguous' if candidates else 'missing'} material {reference}"
                missing.add(issue)
                if owner == "model" and not candidates and not route.startswith("0x"):
                    key = _canonical_material(reference)
                    packaged[issue] = {"material": key + "_" + preferred, "file": "materials/" + key + ".vmt"}
                if owner == "model" and not candidates and version == 53:
                    absent[issue] = _canonical_material(reference) + "_" + preferred
                return
            add(next(iter(candidates)))
        except ValueError as error:
            missing.add(str(error))

    def companion(reference, kind, owner):
        try:
            route = normalized(reference)
            if route in {"0x0", "0", "none", "env_cubemap"}:
                return
            if kind == "shader":
                if re.fullmatch(r"0x[0-9a-f]{1,16}", route):
                    route = "shaderset/0x" + route[2:].zfill(16) + ".msw"
                else:
                    route = str(PurePosixPath(route).with_suffix(".msw"))
                routes = {route}
            else:
                suffix = PurePosixPath(route).suffix
                if re.fullmatch(r"0x[0-9a-f]{1,16}", route):
                    # Native ReSearch material JSON preserves texture GUIDs.
                    # Resolve their exact exported route, never a basename.
                    routes = {f"texture/0x{int(route,16):016x}.dds"}
                elif suffix == ".rpak":
                    routes = {str(PurePosixPath(route).with_suffix(".dds"))}
                elif suffix in {".dds", ".vtf"}:
                    routes = {route, "materials/" + material_route_key(route, fold=False)}
                elif suffix == ".tga":
                    routes = {
                        "materials/" + str(PurePosixPath(material_route_key(route, fold=False)).with_suffix(".vtf"))
                    }
                else:
                    routes = {"materials/" + material_route_key(route, fold=False) + ".vtf"}
            candidates = lookup(routes)
            if len(candidates) != 1:
                if not candidates and kind == "texture" and owner.casefold().endswith(".vmt") and engine_texture(reference):
                    return
                issue = f"{owner}: {'ambiguous' if candidates else 'missing'} {kind} {reference}"
                missing.add(issue)
                if not candidates and owner.casefold().endswith(".vmt"):
                    packaged[issue] = {"file": vmt_texture_route(reference)}
            else:
                add(next(iter(candidates)))
        except ValueError as error:
            missing.add(str(error))

    # A paint that other models of the port have for other vertices isn't made again: the skin keeps the default look.
    others = runtime_skins.of_others(source) if version in (48, 49, 52, 53) else set()
    for name in names:
        before = len(queue)
        material(name)
        if name in others and len(queue) > before and not runtime_skins.shows_camo(queue[-1]):
            found.remove(queue.pop())
    direct_materials = set(found)
    while queue:
        file = queue.pop()
        if file.suffix.casefold() not in {".json", ".vmt"}:
            continue
        try:
            text = file.read_text(encoding="utf-8-sig")
            if file.suffix.casefold() == ".vmt":
                from port_materials import material_texture_references, shown_vmt, vmt_material_references

                if (shown := shown_vmt(file, root)) != file:
                    material(shown.relative_to(root).as_posix(), file.name)
                    continue
                for reference in material_texture_references(text, policy=material_policy):
                    companion(reference, "texture", file.name)
                for reference in vmt_material_references(text):
                    material(reference, file.name)
                continue
            info = json.loads(text)
            if not isinstance(info, dict) or "shaderType" not in info:
                missing.add("Selected material JSON has no shaderType: " + str(file.relative_to(root)))
                continue
            uber = file.with_suffix(".uber")
            constants = index.get(uber.relative_to(root).as_posix().casefold())
            if constants:
                add(constants[0])
            else:
                missing.add("Missing material constants: " + str(uber.relative_to(root)))
            textures = info.get("$textures", {})
            if not isinstance(textures, dict):
                missing.add("Invalid texture reference map: " + str(file.relative_to(root)))
            else:
                for reference in textures.values():
                    companion(reference, "texture", file.name)
            if info.get("shaderSet"):
                companion(str(info["shaderSet"]), "shader", file.name)
            for key in (
                "$depthShadowMaterial",
                "$depthPrepassMaterial",
                "$depthVSMMaterial",
                "$depthShadowTightMaterial",
                "$colpassMaterial",
            ):
                if info.get(key) and str(info[key]).casefold() not in {"0x0", "0"}:
                    material(str(info[key]), file.name)
        except (ValueError, OSError, UnicodeError) as error:
            missing.add(f"{file.name}: {error}")
    if version in (48, 49, 52, 53):
        from resource_model.companions import companion_files
        from resource_model.source_project import resolve_libraries

        libraries = [Path(path) for path in resolve_libraries(source, root=root, absent=[]).values()]
        found.update(libraries)
        found.update(file for model in (source, *libraries) for file in companion_files(model))
        if (skins := source.with_suffix(runtime_skins.SUFFIX)).is_file():
            found.add(skins)
    return {
        "files": [str(p) for p in sorted(found, key=lambda p: str(p).casefold())],
        "direct_materials": [str(p) for p in direct_materials],
        "missing": sorted(missing),
        "material_names": names,
        "root": str(root),
        "absent_direct": absent,
        "packaged_routes": packaged,
        "draw_family": draw_family,
        "packed_vertex_color": packed_vertex_color,
        "mesh_vertex_color": mesh_vertex_color,
        "normal_tangent_profile": runtime_skins.frame_profile(source, data),
    }


def pak_path_guid(path):
    """RTech route hash; reuses the authored Shader/Material Tool helper.

    Format analysis attribution: r-ex/rexx, RSX and R5-AnimConv contributors.
    This is the existing local Python helper, not bundled dependency source.
    """
    data = path.encode("ascii").replace(b"\\", b"/")
    mask = (1 << 64) - 1
    state = 0
    for offset in range(0, len(data) + 1, 4):
        word = int.from_bytes(data[offset : offset + 4], "little") & 0xDFDFDFDF
        mix = ((0xFB8C4D96501 * word) & mask) >> 24
        total = (0x633D5F1 * state + mix) & mask
        state = total ^ (total >> 61)
    return (total - 0xAE502812AA7333 * len(data)) & mask


MATERIAL_TYPES = {
    "rgdu": 0,
    "rgdp": 1,
    "rgdc": 2,
    "sknu": 3,
    "sknp": 4,
    "sknc": 5,
    "wldu": 6,
    "wldc": 7,
    "ptcu": 8,
    "ptcs": 9,
}


def _material_family(kind):
    return "rigid" if kind <= 2 else "skinned" if kind <= 5 else "world" if kind <= 7 else "particle"


def _canonical_material(name):
    _check(isinstance(name, str) and name and "\0" not in name, "Invalid material name")
    value = name.replace("\\", "/").casefold()
    _check(not value.startswith("/") and ":" not in value and ".." not in value.split("/"), "Unsafe material name")
    return material_route_key(value, (".vmt", ".json", ".rpak"))


class MaterialLinks(NamedTuple):
    targets: dict
    guids: dict
    families: dict
    current: dict


def material_links(mapping):
    """Validate and index a completed mapping once per vertex frame profile."""
    targets = {}
    guid_targets = {}
    family_targets = {}
    for original, value in mapping.items():
        _check(isinstance(value, dict), "Invalid material relink description")
        shader = str(value.get("shader_type", "")).casefold()
        _check(shader in MATERIAL_TYPES, "Unsupported target material shader type: " + shader)
        route = str(value.get("path", "")).replace("\\", "/")
        _check(
            route.casefold().startswith("material/") and route.casefold().endswith("_" + shader + ".rpak"),
            "Material path does not match its actual shader type",
        )
        _canonical_material(route)
        route.encode("ascii")
        # Engine lookup appends the shader family; the embedded string stores
        # only the material's short name, without material/ or _family.rpak.
        name = route[len("material/") : -len("_" + shader + ".rpak")]
        _check(
            bool(name) and all(component not in ("", ".", "..") for component in name.split("/")),
            "Invalid target material name",
        )
        guid = value.get("guid")
        if guid is None:
            guid = pak_path_guid(route)
        elif isinstance(guid, str):
            guid = int(guid, 0)
        _check(type(guid) is int and 0 < guid <= 0xFFFFFFFFFFFFFFFF, "Invalid target material GUID")
        target = {"path": route, "name": name, "guid": guid, "kind": MATERIAL_TYPES[shader]}
        if value.get("draws_first"):
            target["draws_first"] = True
        if original.startswith('guid:'):
            source_guid = int(original[5:], 0)
            _check(
                source_guid not in guid_targets or guid_targets[source_guid] == target,
                'Ambiguous source material GUID mapping',
            )
            guid_targets[source_guid] = target
            continue
        if original.startswith('family:'):
            _, family, original_name = original.split(':', 2)
            _check(family == _material_family(target['kind']), 'Material family mapping disagrees with target vertices')
            key = (_canonical_material(original_name), family)
            _check(
                key not in family_targets or family_targets[key] == target,
                'Ambiguous family-qualified material mapping',
            )
            family_targets[key] = target
            continue
        key = _canonical_material(original)
        _check(key not in targets or targets[key] == target, "Ambiguous original material mapping")
        targets[key] = target
    # Recognize already-relinked names, allowing repeated validation to be a
    # no-op rather than appending another string table on each invocation.
    current_targets = {}
    for target in list(targets.values()) + list(guid_targets.values()) + list(family_targets.values()):
        key = _canonical_material(target["name"])
        _check(key not in current_targets or current_targets[key] == target, "Ambiguous target material mapping")
        current_targets[key] = target
    return MaterialLinks(targets, guid_targets, family_targets, current_targets)


def materials_drawn_first(links):
    """The GUIDs of the converted materials whose meshes come before all others of a model."""
    return {target["guid"] for target in links.current.values() if target.get("draws_first")}


def linked_material(links, name, kind):
    """What a material of this name became for the vertices of a model material of this type, or None."""
    family, canonical = _material_family(kind), _canonical_material(name)
    target = links.families.get((canonical, family)) or links.targets.get(canonical)
    return target if target is not None and _material_family(target['kind']) == family else None


def relink_materials(model_file, mapping, *, required_rigid_shader=None):
    """Relink an isolated converted RMDL to actual converted material assets.

    mapping keys are original exact material names; each value supplies path,
    shader_type and optional explicit packed GUID. Unmatched slots are retained
    and reported. Every edit is validated before an atomic file replacement.
    """
    model_file = Path(model_file)
    _check(not model_file.is_symlink(), "Refusing to relink a symlinked model")
    before = _read(model_file)
    _check(required_rigid_shader in {None, "rgdc"}, "Unsupported rigid vertex layout requirement")
    _check(
        before[:4] == b"IDST" and _int(before, 4) == 54 and _int(before, 80) == len(before),
        "Material relinking expects a converted RMDL54",
    )
    _bone_names(before, 184)
    count, start = _unpack("<ii", before, 208)
    _check(0 <= count, "Invalid model material count")
    _range(before, start, count * 12)
    old_type_at = _int(before, 204)
    if old_type_at:
        _range(before, old_type_at, count)
        original_types = list(before[old_type_at : old_type_at + count])
        _check(all(kind in MATERIAL_TYPES.values() for kind in original_types), "Unknown model material type")
    else:
        # RePackage documents the native fallback for a missing material-type table.
        original_types = [MATERIAL_TYPES["sknc"] if _int(before, 160) > 1 else MATERIAL_TYPES["rgdc"]] * count
    targets, guid_targets, family_targets, current_targets = (
        mapping if isinstance(mapping, MaterialLinks) else material_links(mapping)
    )
    changes, unresolved = [], []
    linked = 0
    new_types = original_types.copy()
    data = bytearray(before)
    overridden = []
    for i in range(count):
        at = start + i * 12
        old_name = _string(before, at + _int(before, at))
        old_guid = _unpack("<Q", before, at + 4)[0]
        canonical = _canonical_material(old_name)
        target = (
            guid_targets.get(old_guid)
            or family_targets.get((canonical, _material_family(original_types[i])))
            or targets.get(canonical)
            or current_targets.get(canonical)
        )
        if target is None:
            unresolved.append({"slot": i, "name": old_name, "guid": f"0x{old_guid:016X}"})
            overridden.append(f"0x{old_guid:016X}")
            continue
        linked += 1
        _check(
            _material_family(original_types[i]) == _material_family(target["kind"]),
            f"Material slot {i} requires {_material_family(original_types[i])} vertices, "
            f"but target {target['path']} uses {_material_family(target['kind'])}",
        )
        if required_rigid_shader:
            _check(
                target["kind"] == MATERIAL_TYPES[required_rigid_shader],
                f"Material slot {i} requires an {required_rigid_shader.upper()} float-position shader",
            )
        overridden.append(f"0x{target['guid']:016X}")
        new_types[i] = target["kind"]
        if old_name == target["name"] and old_guid == target["guid"] and original_types[i] == target["kind"]:
            continue
        if old_name != target["name"]:
            _check(len(data) <= 0x7FFFFFFF, "Material string offset overflows")
            pointer = len(data)
            data.extend(target["name"].encode("ascii") + b"\0")
            struct.pack_into("<i", data, at, pointer - at)
        struct.pack_into("<Q", data, at + 4, target["guid"])
        changes.append(
            {
                "slot": i,
                "old_name": old_name,
                "name": target["name"],
                "old_guid": f"0x{old_guid:016X}",
                "guid": f"0x{target['guid']:016X}",
                "path": target["path"],
                "shader_type": next(k for k, v in MATERIAL_TYPES.items() if v == target["kind"]),
            }
        )
    if changes:
        data.extend(b"\0" * (-len(data) % 4))
        type_at = len(data)
        data.extend(bytes(new_types))
        data.extend(b"\0" * (-len(data) % 4))
        _check(len(data) <= MAX_BYTES, "Relinked model exceeds the int32 MDL length")
        struct.pack_into("<i", data, 204, type_at)
        struct.pack_into("<i", data, 80, len(data))
        # Preserve every pre-existing byte except the declared model length,
        # type-table pointer and exact material records selected above.
        restored = bytearray(data[: len(before)])
        restored[80:84] = before[80:84]
        restored[204:208] = before[204:208]
        for change in changes:
            at = start + change["slot"] * 12
            restored[at : at + 12] = before[at : at + 12]
            _check(
                _string(data, at + _int(data, at)) == change["name"]
                and _unpack("<Q", data, at + 4)[0] == int(change["guid"], 0),
                "Material relink readback differs",
            )
        _check(restored == before, "Unrelated model bytes changed during material relinking")
        temporary = None
        try:
            with tempfile.NamedTemporaryFile(dir=model_file.parent, prefix=".material-relink-", delete=False) as stream:
                temporary = Path(stream.name)
                stream.write(data)
            _check(temporary.read_bytes() == data, "Material relink disk readback differs")
            _check(model_file.read_bytes() == before, "Model changed while relinking materials")
            rut_scratch.replace(temporary, model_file)
        finally:
            if temporary is not None and temporary.exists():
                temporary.unlink()
    return {
        "linked": linked,
        "changed": len(changes),
        "changes": changes,
        "unresolved": [slot["name"] for slot in unresolved],
        "unresolved_slots": unresolved,
        "material_overrides": overridden,
        "material_types": new_types,
        "warnings": [f"{len(unresolved)} model material references remain external"] if unresolved else [],
        "sha256": hashlib.sha256(bytes(data)).hexdigest(),
    }


def _run(args, cwd, log, emit, cancel):
    """Retired external model-converter route, retained only as a clear refusal."""
    raise ValueError('External model/animation converter execution is unavailable in this original-converter candidate')


def _normalize_weapon_viewmodel_illumination(converted, source_data):
    from resource_model.animations import declares_viewmodel

    if not declares_viewmodel(source_data):
        return converted, None
    # The v54 illumination center follows the eye position. On the Alternator,
    # retaining the TF|2 center made the body nearly black in Apex shadows.
    offset = 96
    source_center = _unpack("<3f", converted, offset)
    center = bytes(12)
    return (
        converted[:offset] + center + converted[offset + len(center) :],
        {"before": source_center, "after": (0.0, 0.0, 0.0)},
    )


def _normalize_meshes(before):
    data = bytearray(before)
    count, start = _unpack("<ii", data, 236)
    _check(count >= 0, "Invalid bodypart count")
    _range(data, start, count * 16)
    meshes, models = [], []
    for i in range(count):
        part = start + i * 16
        n, rel = _int(data, part + 4), _int(data, part + 12)
        _check(0 <= n <= 256, "Invalid bodypart model count")
        _range(data, part + rel, n * 136)
        for j in range(n):
            model = part + rel + j * 136
            nmesh, mrel = _unpack("<ii", data, model + 76)
            _check(0 <= nmesh, "Invalid mesh count")
            _range(data, model + mrel, nmesh * 92)
            ids = []
            for k in range(nmesh):
                at = model + mrel + k * 92
                mesh_id = _int(data, at + 32)
                _check(at + _int(data, at + 4) == model, "Mesh parent backlink mismatch")
                meshes.append((mesh_id, at, model))
                ids.append(mesh_id)
            models.append((model, ids))
    meshes.sort()
    _check([m[0] for m in meshes] == list(range(len(meshes))), "Noncontiguous or duplicate global mesh IDs")
    for _, ids in models:
        _check(not ids or ids == list(range(ids[0], ids[0] + len(ids))), "Nonconsecutive model mesh IDs")
    if meshes:
        data.extend(b"\0" * (-len(data) % 4))
        start = len(data)
        for _, old, parent in meshes:
            new = len(data)
            data.extend(before[old : old + 92])
            struct.pack_into("<i", data, new + 4, parent - new)
        for model, ids in models:
            if ids:
                struct.pack_into("<i", data, model + 80, start + ids[0] * 92 - model)
        struct.pack_into("<i", data, 272, start)
        struct.pack_into("<i", data, 80, len(data))
    return bytes(data)


def _normalize_model_jiggle_lookup(before):
    """Supply the procedure lookup native Apex skinning reads from RMDL."""
    _check(before[:8] == b"IDST\x36\0\0\0" and _int(before, 80) == len(before), "Unexpected S3 model header")
    bones = _bone_names(before, 184)
    start = _int(before, 164)
    indices = []
    for index, (name, _) in enumerate(bones):
        bone = start + index * 184
        flags, kind, relative = _unpack("<Iii", before, bone + 148)
        if kind != 5 or not flags & 0x04:
            continue
        _check(relative > 0, f"{name}: invalid jiggle offset")
        proc_flags, referenced, *values = _unpack("<BB2x30f", before, bone + relative)
        _check(
            proc_flags & ~0x7F == 0 and referenced < len(bones) and all(map(math.isfinite, values)),
            f"{name}: invalid jiggle descriptor",
        )
        indices.append(index)
    if not indices:
        return before
    count, table, lookup = _unpack("<iii", before, 0x198)
    if count or table or lookup:
        _check(count == len(indices) and table > 0 and lookup > 0, "Invalid S3 jiggle lookup header")
        _range(before, table, count)
        _range(before, lookup, len(bones))
        _check(set(before[table : table + count]) == set(indices), "Invalid S3 procedure bone list")
        expected = {index: slot for slot, index in enumerate(before[table : table + count])}
        _check(
            before[lookup : lookup + len(bones)] == bytes(expected.get(i, 0xFF) for i in range(len(bones))),
            "Invalid S3 linear procedure lookup",
        )
        return before
    _check(len(indices) <= 128, "Too many S3 jiggle procedures for signed lookup indices")
    slots = {index: slot for slot, index in enumerate(indices)}
    data = bytearray(before)
    data.extend(b"\0" * (-len(data) % 4))
    table = len(data)
    data.extend(indices)
    lookup = len(data)
    data.extend(slots.get(i, 0xFF) for i in range(len(bones)))
    data.extend(b"\0" * (-len(data) % 4))
    struct.pack_into("<iii", data, 0x198, len(indices), table, lookup)
    struct.pack_into("<i", data, 80, len(data))
    return bytes(data)


def _strip_rig_jiggle_metadata(before):
    """Apex stores jiggle procedures on models, not on animation banks."""
    _check(before[:8] == b"IDST\x36\0\0\0" and _int(before, 80) == len(before), "Unexpected S3 rig header")
    _bone_names(before, 184)
    count, start = _unpack("<ii", before, 160)
    data = bytearray(before)
    for i in range(count):
        at = start + i * 184
        flags, kind = _unpack("<Ii", before, at + 148)
        if kind == 5:
            struct.pack_into("<Iii", data, at + 148, flags & ~0x04, 0, 0)
    return bytes(data)


def _repair_rig(before, old_order, new_order, warnings):
    before = _strip_rig_jiggle_metadata(before)
    data = bytearray(before)
    _check(
        data[:4] == b"IDST" and _hdr(data, 'version') == 54 and _hdr(data, 'length') == len(data),
        "Unexpected S3 rig header",
    )
    _bone_names(data, 184)
    count, start = _unpack("<ii", data, 160)
    names = []
    for i in range(count):
        at = start + i * 184
        ptr = at + _int(data, at)
        name = _string(data, ptr)
        names.append((ptr, ptr + len(name) + 1))
    for i in range(count):
        at = start + i * 184
        kind, rel = _unpack("<ii", data, at + 152)
        if not kind:
            continue
        target = at + rel
        if any(lo <= target < hi for lo, hi in names):
            struct.pack_into("<ii", data, at + 152, 0, 0)
        else:
            _range(data, target, 1)
            warnings.append(f"Rig bone {i}: procedural data retained; this procedure type is not verified")
    nodes, names_at, table = (
        _hdr(data, 'node_pair'),
        _hdr(data, 'node_names_index'),
        _hdr(data, 'node_transition_table'),
    )
    _check(0 <= nodes, "Invalid rig node count")
    _range(data, names_at, nodes * 4)
    _range(data, table, nodes * 4)
    positions = {name: i for i, name in enumerate(new_order)}
    for i in range(nodes):
        _string(data, _int(data, names_at + i * 4))
        at = _int(data, table + i * 4)
        count = _int(data, at)
        _check(0 <= count <= nodes * nodes, "Invalid transition count")
        _range(data, at + 4, count * 4)
        for j in range(count):
            record = at + 4 + j * 4
            target, old = _unpack("<HH", data, record)
            _check(old < len(old_order) and target <= nodes, "Invalid transition sequence/node index")
            struct.pack_into("<H", data, record + 2, positions[old_order[old]])
    return bytes(data)


def _repair_sequence(before, source_sequence, poses):
    data = bytearray(before)
    _check(len(data) >= 212, "Truncated S3 sequence descriptor")
    label = _string(data, _int(data, studio('seqdesc_label', '*'))).replace("\\", "/").rsplit("/", 1)[-1]
    _check(
        Path(label).stem.casefold() == source_sequence["label"].casefold(),
        "Converted sequence label differs from original",
    )
    # R5-AnimConv's TF|2 adapter strips source ALLZEROS (mdl.cpp), leaving
    # explicit neutral additive poses without either ALLZEROS or VALID. Restore
    # only proven source flags; never infer a neutral pose from missing data.
    animations = source_sequence.get("animations")
    neutral = (
        [i for i, animation in enumerate(animations) if animation["flags"] & 0x24 == 0x24]
        if animations is not None
        else []
    )
    if neutral:
        blends, blend_at = _unpack("<ii", data, 56)
        _check(blends == len(animations), "Converted neutral animation blend count differs from source")
        _range(data, blend_at, blends * 4)
        for i in neutral:
            original_animation = animations[i]
            at = _int(data, blend_at + i * 4)
            _range(data, at, 52)
            name = _string(data, at + _int(data, at + 4))
            _check(name == original_animation["name"], "Converted neutral animation name differs from source")
            frames = _int(data, at + 16)
            _check(
                frames > 0 and frames == original_animation["frames"],
                "Converted neutral animation frame count differs from source",
            )
            flags = _unpack("<I", data, at + 12)[0]
            _check(
                flags & 4 and not flags & 0x20000, "Converted neutral animation has contradictory additive/data flags"
            )
            _check(
                not _int(data, at + 44) and not _int(data, at + 48),
                "Converted neutral animation unexpectedly declares sections",
            )
            struct.pack_into("<I", data, at + 12, flags | 0x20)
    desired = source_sequence["modifiers"]
    old = _modifiers(before, 0)
    _check(len(old) == len(desired), "Converted activity modifier count differs from original")
    start = _int(data, studio('seqdesc_activity_modifier_index', '*'))
    for i, (name, negate) in enumerate(desired):
        at = start + i * 8
        if old[i][0] != name:
            new = len(data)
            data.extend(name.encode("ascii") + b"\0")
            struct.pack_into("<i", data, at, new - at)
        data[at + 4] = negate
    layers, table = _unpack("<ii", data, 148)
    _check(layers == len(source_sequence["layers"]), "Converted autolayer count differs from original")
    _range(data, table, layers * 32)
    for i in range(layers):
        at = table + i * 32
        sequence, pose, flags, timing = source_sequence["layers"][i]
        packed = _unpack("<hhI", data, at + 8)
        _check(
            packed == (sequence, pose, flags)
            or (_int(data, at + 8) == pose and _unpack("<I", data, at + 12)[0] == flags),
            "Converted autolayer metadata differs from both supported layouts",
        )
        _check(data[at + 16 : at + 32] == timing, "Converted autolayer timing differs from original")
        # Non-pose layers can carry an unused zero even in rigs with no pose
        # parameters. Only STUDIO_AL_POSE makes this field an active index.
        _check(not flags & 0x4000 or 0 <= pose < poses, "Pose-driven layer has no valid pose")
        struct.pack_into("<i", data, at + 8, pose)
    data.extend(b"\0" * (-len(data) % 4))
    _check(_modifiers(data, 0) == desired, "Repaired activity modifiers differ from original")
    return bytes(data)


def _safe_output(root, relative):
    relative = relative.replace("\\", "/")
    path = PurePosixPath(relative)
    _check(
        not path.is_absolute() and all(p not in (".", "..") for p in path.parts), "Converter emitted unsafe asset path"
    )
    for component in path.parts:
        _safe_leaf(component)
    output = (root / Path(*path.parts)).resolve()
    _check(output.is_relative_to(root.resolve()), "Converter output escapes staging folder")
    return output


def _adapt_s3_slide_entry(assets, rig_bytes, sequence_order, warnings):
    """Add the missing two-handed slide selector from an unambiguous source clip.

    Uses activity/modifier and named-node contracts, not weapon or clip names.
    Existing clips, timing and samples stay unchanged. Never substitutes a slide
    for ordinary sprint-to-crouch behavior.
    """
    from resource_model.animations import VIEWMODEL_ACTIVITY_PREFIX

    records = []
    for route in sequence_order:
        raw = _read(_safe_output(assets, route))
        activity = _string(raw, _int(raw, 8))
        records.append((route, raw, activity, _modifiers(raw, 0)))
    if not any(a.casefold().startswith(VIEWMODEL_ACTIVITY_PREFIX.casefold()) for _, _, a, _ in records):
        return rig_bytes, sequence_order, []
    target_activity = 'ACT_VM_RAISE_FROM_SPRINT'
    if any(a == target_activity and ('sliding', 0) in mods for _, _, a, mods in records):
        return rig_bytes, sequence_order, []
    candidates = [
        (route, raw)
        for route, raw, a, mods in records
        if a == 'ACT_VM_ONEHANDED_RAISE_FROM_SPRINT' and mods == [('sliding', 0)]
    ]
    if not candidates:
        return rig_bytes, sequence_order, []
    if len(candidates) != 1:
        warnings.append('S3 slide-entry adaptation skipped: multiple source sliding clips require explicit selection.')
        return rig_bytes, sequence_order, []
    count, names = _int(rig_bytes, 252), _int(rig_bytes, 260)
    nodes = [
        i + 1 for i in range(count) if _string(rig_bytes, _int(rig_bytes, names + i * 4)).casefold() == 'twohanded'
    ]
    if len(nodes) != 1:
        warnings.append('S3 slide-entry adaptation skipped: no unique twohanded rig node.')
        return rig_bytes, sequence_order, []
    node = nodes[0]
    if not any(
        a == target_activity and not mods and _unpack('<ii', raw, 112) == (node, node) for _, raw, a, mods in records
    ):
        warnings.append(
            'S3 slide-entry adaptation skipped: ordinary two-handed sprint-raise node contract is unverified.'
        )
        return rig_bytes, sequence_order, []
    source_route, raw = candidates[0]
    route = str(PurePosixPath(source_route).with_name(PurePosixPath(source_route).stem + '_s3_twohanded_slide.rseq'))
    _check(route.casefold() not in {r.casefold() for r in sequence_order}, 'S3 slide-entry output route collision')
    data = bytearray(raw)
    activity_at = len(data)
    data.extend(target_activity.encode('ascii') + b'\0')
    struct.pack_into('<i', data, 8, activity_at)
    struct.pack_into('<ii', data, 112, node, node)
    label_at = len(data)
    data.extend(route.replace('/', '\\').encode('ascii') + b'\0')
    struct.pack_into('<i', data, 4, label_at)
    data.extend(b'\0' * ((-len(data)) % 4))
    _safe_output(assets, route).write_bytes(data)
    new_order = sorted(sequence_order + [route], key=str.casefold)
    remapped = _repair_rig(rig_bytes, sequence_order, new_order, warnings)
    report = {
        'kind': 's3-twohanded-slide-entry',
        'source': source_route,
        'sequence': route,
        'activity': target_activity,
        'modifier': 'sliding',
        'entry_exit_nodes': [node, node],
        'motion_samples_unchanged': True,
        'existing_sequences_unchanged': True,
        'transition_targets_remapped': True,
    }
    warnings.append(
        'Added S3 two-handed slide-entry activity using the existing source sliding motion; other source animations '
        'and timing are unchanged.'
    )
    return remapped, new_order, [report]


def _convert_model(
    source,
    destination,
    dependencies,
    emit,
    cancel,
    converter_workspace,
    physics_mode,
    animation_projects=(),
    *,
    workers=1,
    backend=None,
    collision_mapping=None,
    surface_manifest=None,
    collision_tolerance=0.001,
    surface_cache=None,
    source_surface_manifest=None,
    source_surface_cache=None,
):
    """Compatibility call shape; the obsolete executable adapter is removed."""
    return convert_model(
        source,
        destination,
        dependencies,
        emit,
        cancel,
        physics_mode,
        animation_projects,
        workers=workers,
        backend=backend,
        collision_mapping=collision_mapping,
        surface_manifest=surface_manifest,
        collision_tolerance=collision_tolerance,
        surface_cache=surface_cache,
        source_surface_manifest=source_surface_manifest,
        source_surface_cache=source_surface_cache,
    )


@rut_job_log.tracked('model')
def convert_model(
    source,
    destination,
    dependencies=None,
    emit=None,
    cancel=None,
    physics_mode="omit",
    animation_projects=(),
    *,
    workers=1,
    backend=None,
    collision_mapping=None,
    surface_manifest=None,
    collision_tolerance=0.001,
    surface_cache=None,
    source_surface_manifest=None,
    source_surface_cache=None,
    converted_before=(),
):
    """Convert through original native Python writers; never launch old tools."""
    if physics_mode == 'map':
        # The map batch may include malformed decorative hulls. Never relax
        # catalog integrity, explicit mappings or an explicit preserve request.
        try:
            return convert_model(
                source,
                destination,
                dependencies,
                emit,
                cancel,
                'preserve',
                animation_projects,
                workers=workers,
                backend=backend,
                collision_mapping=collision_mapping,
                surface_manifest=surface_manifest,
                collision_tolerance=collision_tolerance,
                surface_cache=surface_cache,
                source_surface_manifest=source_surface_manifest,
                source_surface_cache=source_surface_cache,
                converted_before=converted_before,
            )
        except ValueError as exc:
            problem = str(exc)
            unsupported = (
                'Collision section fails closed convex Euler invariant' in problem
                or 'disagrees with its plane' in problem
                or 'face/bevel plane cuts the reconstructed convex hull' in problem
                or 'Convex quantization error' in problem
                or 'is missing or outside verified target id' in problem
            )
            if not unsupported or collision_mapping is not None or Path(destination).exists():
                raise
        result = convert_model(
            source,
            destination,
            dependencies,
            emit,
            cancel,
            'omit',
            animation_projects,
            workers=workers,
            backend=backend,
            converted_before=converted_before,
        )
        result['warnings'].append(f'{Path(source).name} was ported without its collision: {problem}')
        return result
    if physics_mode == 'preserve' and collision_mapping is None:
        # The hulls' own stored error is the least allowance that can represent them.
        from resource_model.collision import source53_plane_error

        collision_tolerance = max(collision_tolerance, source53_plane_error(Path(source).read_bytes()))
    # Use the same explicit hull budget in preflight and in the native writer.
    # Otherwise map mode drops reconcilable hulls before planning ever runs.
    budget = 0.0
    if isinstance(collision_mapping, dict):
        budget = collision_mapping.get('position_tolerance', 0.0)
    elif surface_manifest is not None or surface_cache is not None:
        budget = collision_tolerance
    info = inspect_model(source, physics_mode=physics_mode, collision_tolerance=budget)
    if not info['supported']:
        raise ValueError(info['note'])
    notes = [row['message'] for row in info['diagnostics'] if row['code'] == 'left_out']
    if info.get('role') == 'animation-library':
        # Surface lists describe the two games. Only a mapping speaks about this file.
        if collision_mapping is not None:
            raise ValueError('Model collision mapping does not apply to an animation-only library')
        if animation_projects:
            raise ValueError('Converted-project reuse is not validated by the original converter candidate')
        from port_model_includes import convert_animation_library, library_folder
        from resource_model.source_identity import source_identity

        source = Path(source).resolve()
        digest = source_identity(source)
        return convert_animation_library(
            source,
            destination,
            dependencies or {},
            'ports/' + library_folder(source, digest),
            emit=emit,
            cancel=cancel,
            workers=workers,
            backend=backend,
            notes=notes,
        )
    from port_native_converter import convert

    return convert(
        source,
        destination,
        dependencies,
        emit,
        cancel,
        physics_mode,
        animation_projects,
        workers=workers,
        backend=backend,
        collision_mapping=collision_mapping,
        surface_manifest=surface_manifest,
        collision_tolerance=collision_tolerance,
        surface_cache=surface_cache,
        source_surface_manifest=source_surface_manifest,
        source_surface_cache=source_surface_cache,
        converted_before=converted_before,
        notes=notes,
    )
