"""Receipt stage for TF|2 environment lighting, sky, water and volumes.

Register environment(source, target) after render conversion. When combining
with an entity/collision writer, pass its unpublished Stage as base and its
ordered entity pairs as entities (include recovered env partition rows).
This lets the stage append local brush models without mutating sealed lumps.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import io
import math
import re
from struct import iter_unpack, pack, pack_into, unpack_from, error as StructError
import zipfile

from formats.menu_scene_lighting.append_source_cubemap import inspect as inspect_cube
from tfc_container import Lump
from tfc_environment_entities import convert_entities, parse_entities
from tfc_lighting import lighting
from tfc_sky import models_with_data, sky


def _pak(source, target_name):
    """Preserve the embedded archive, including unrelated assets and VTF CMA."""
    raw = source.lumps[40].data
    try:
        with zipfile.ZipFile(io.BytesIO(raw)) as archive:
            members = archive.infolist()
            names = set()
            rename = {}
            for entry in members:
                name = entry.filename.replace('\\', '/').lower()
                if name.startswith('/') or ':' in name or '..' in name.split('/') or entry.flag_bits & 1:
                    raise ValueError('Invalid embedded asset path or encryption')
                cube = re.fullmatch(r'materials/maps/[^/]+/(cubemaps(?:\.hdr)?\.vtf)', name)
                if cube:
                    if cube[1] == 'cubemaps.hdr.vtf':
                        if entry.file_size < 80:
                            raise ValueError('Invalid embedded cubemap size')
                        info = inspect_cube(archive.read(entry))
                        if info['frames'] * 16 != len(source.lumps[42].data):
                            raise ValueError('Cubemap image/sample count mismatch')
                    if target_name:
                        new = f'materials/maps/{target_name}/{cube[1]}'
                        if new != name:
                            rename[entry.filename] = new
                            name = new
                if name in names:
                    raise ValueError('Duplicate embedded asset name')
                names.add(name)
            if not rename:
                return raw
            output = io.BytesIO()
            with zipfile.ZipFile(output, 'w') as dest:
                for entry in members:
                    name = rename.get(entry.filename, entry.filename)
                    dest.writestr(zipfile.ZipInfo(name, entry.date_time), archive.read(entry))
            return output.getvalue()
    except (zipfile.BadZipFile, StructError, KeyError, IndexError) as exc:
        raise ValueError('Malformed TF|2 embedded archive or cubemap') from exc


def _water(source, target, writes, bindings):
    """Keep authored cell keys linked to 12-byte S3 rows (map_water_records.cpp)."""
    water = source.lumps[36]
    cells = writes.get(107, target.get(107, source.lumps[107])).data
    if len(cells) % 8:
        raise ValueError('Partial water cell')
    used = {i for i, in iter_unpack('<6xH', cells)} - {65535}
    if not water.data and not bindings and not used:
        return
    if 36 in target:
        if bindings or water.data or any(i >= len(target[36].data) // 12 for i in used):
            raise ValueError('Conflicting water ownership or absent S3 row')
        return
    if water.data and bindings:
        raise ValueError('Ambiguous water records')
    if len(water.data) % 12 or water.data and water.version:
        raise ValueError('Unsupported TF|2 water descriptor')
    if bindings:
        # Same record fields as resource-source-environment-water-v1.
        remap, rows = {}, []
        for record in bindings:
            key = record['source_index']
            if key in remap or key not in used:
                raise ValueError('Duplicate or unused water binding')
            remap[key] = len(rows)
            texture = record['texture_data_index']
            if not 0 <= texture < len(target[2].data) // 16:
                raise ValueError('Missing water texture')
            (offset,) = unpack_from('<I', target[2].data, texture * 16)
            if not target[15].data.startswith(record['material'].encode() + b'\0', offset):
                raise ValueError('Water material differs from target texture')
            rows.append((record['surface_height'], record['opaque_word'], texture))
        if set(remap) != used or 107 in target:
            raise ValueError('Water remapping requires all cell keys and writable cells')
        updated = bytearray(cells)
        for p in range(6, len(cells), 8):
            (key,) = unpack_from('<H', cells, p)
            if key != 65535:
                pack_into('<H', updated, p, remap[key])
        writes[107] = Lump(bytes(updated))
    else:
        rows = list(iter_unpack('<fII', water.data))
        if any(i >= len(rows) for i in used):
            raise ValueError('Source water cell requires an explicit leaf-water binding')
    textures = len(target[2].data) // 16 if 2 in target else len(source.lumps[2].data) // 36
    payload = bytearray()
    for height, opaque, material in rows:
        if not math.isfinite(height) or not 0 <= material < textures:
            raise ValueError('Invalid water height or texture index')
        payload.extend(pack('<fII', height, opaque, material))
    if payload:
        writes[36] = Lump(bytes(payload))


def _entity_text(rows):
    out = bytearray()
    for row in rows:
        out.extend(b'{\n')
        for k, v in row:
            if not k or any(c in k + v for c in '\x00\n\r"'):
                raise ValueError('Invalid environment entity text')
            out.extend(f'"{k}" "{v}"\n'.encode())
        out.extend(b'}\n')
    return bytes(out) + b'\0'


def environment_partition(payload, lumps, assets=None):
    """Convert a recovered _env.ent and return its S3 bytes and appended model streams."""
    if not payload.startswith(b'ENTITIES01\n'):
        raise ValueError('Expected TF|2 ENTITIES01 partition')
    rows, models = convert_entities(parse_entities(payload), lumps, assets)
    if any(dict(row)['classname'] == 'worldspawn' for row in rows):
        raise ValueError('Worldspawn must stay in the main entity lump')
    return b'ENTITIES02 num_models=1\n' + _entity_text(rows), models


def environment(
    source,
    target,
    *,
    base=None,
    entities=None,
    assets=None,
    prop_ordinals=None,
    water_bindings=None,
    target_name=None,
    env_partition=None,
):
    """Return one atomic tfc_pipeline.Stage. Target model and mesh order is stable.

    Supply env_partition as decoded ENTITIES01 bytes for an internal candidate,
    or use environment_partition separately for a sidecar-based candidate.
    """
    from tfc_pipeline import Stage

    if target_name and not re.fullmatch('[a-zA-Z0-9_]{1,64}', target_name):
        raise ValueError('Invalid target map name')
    if prop_ordinals is not None:
        prop_ordinals = tuple(prop_ordinals)
    writes = dict(base.writes) if base else {}
    consumed = set(base.consumes) if base else set()
    if 1 in writes and source.lumps[106].data and 106 not in writes and 106 not in target:
        planes = source.lumps[1].data
        if not writes[1].data.endswith(planes):
            writes[1] = Lump(writes[1].data + planes)
        consumed.add(1)
    prior = {**target, **writes}
    converted = lighting(source, prop_ordinals)
    converted.update(sky(source, prior, prop_ordinals))
    if source.lumps[40].data and 40 not in prior:
        converted[40] = Lump(_pak(source, target_name))
    _water(source, prior, converted, water_bindings)
    if prior.keys() & converted.keys():
        raise ValueError('Environment overlaps an existing stage')
    writes.update(converted)
    # Slots 37, 39 and 85 hold other data in TF|2, so writing them does not consume the source lump.
    consumed.update(i for i in converted if i not in (37, 39, 85) and source.lumps[i].data)
    if env_partition is not None:
        if not env_partition.startswith(b'ENTITIES01\n') or 24 in target:
            raise ValueError('Embedding requires TF|2 ENTITIES01 and writable partition names')
        extra = parse_entities(env_partition)
        if any(dict(row)['classname'] == 'worldspawn' for row in extra):
            raise ValueError('Unexpected worldspawn in environment partition')
        if entities is None:
            entities = parse_entities(writes.get(0, source.lumps[0]).data)
        entities = [*entities, *extra]
        parts = writes.get(24, source.lumps[24]).data.rstrip(b'\0').split()
        if parts and parts[0] != b'01*':
            raise ValueError('Invalid source entity partitions')
        writes[24] = Lump(b' '.join([b'01*', *(p for p in parts[1:] if p != b'env')]) + b'\0')
        if source.lumps[24].data:
            consumed.add(24)
    if entities is None and 0 not in prior and source.lumps[0].data and not source.lumps[24].data:
        # A self-contained source needs no external partition reader.
        entities = parse_entities(source.lumps[0].data)
        if 24 not in prior:
            writes[24] = Lump(b'01*\0')
    if entities is not None:
        if 0 in target:
            raise ValueError('Compose environment before sealing entities')
        rows, models = convert_entities(entities, {**target, **writes}, assets)
        if models.keys() & target.keys():
            raise ValueError('Compose environment before sealing collision')
        writes.update(models)
        writes[0] = Lump(_entity_text(rows))
        consumed.add(0)
    if 123 in writes and 14 in writes:
        # Entity volumes can append models with collision after the level row was written.
        level = writes[123].data
        writes[123] = Lump(level[:32] + pack('<I', models_with_data(writes[14].data)))
    return Stage('environment', tuple(sorted(consumed)), writes)
