"""Original map-to-converted-material handoff using existing packing manifests."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
from itertools import batched
import hashlib
import json
import mmap
import struct
from tfc_container import ENTRY, HEADER, MAX, START
import universal_pipeline as workflow
from universal_resources import pool_workers


def canonical(name):
    if not isinstance(name, str) or len(name) > 4096 or ':' in name or '\0' in name:
        raise ValueError('Invalid material identity')
    value = name.replace('\\', '/').lower()
    if value.startswith('textures/'):
        value = value[9:]
    if not value or value.startswith('/') or any(p in ('', '.', '..') for p in value.split('/')):
        raise ValueError('Invalid material identity')
    return value


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def special_sky_materials(source, source_sha256):
    """Match read_source_world_render_categories and the BSP37 world importer."""
    # Native admission pins the internal BSP bytes, never external lump overrides.
    with source.open('rb') as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
        if (
            not START <= len(data) <= MAX
            or HEADER.unpack_from(data)[:2] != (b'rBSP', 37)
            or HEADER.unpack_from(data)[3] != 127
            or hashlib.sha256(data).hexdigest() != source_sha256
        ):
            raise ValueError('TF|2 category BSP differs from the inventoried source')

        def table(slot, stride):
            offset, size, _, four = ENTRY.unpack_from(data, 16 + slot * 16)
            if four or offset < START or offset + size > len(data) or not size or size % stride:
                raise ValueError(f'Invalid BSP37 material/category lump {slot}')
            return offset, size // stride

        models, _ = table(14, 32)
        level, records = table(123, 28)
        first, count = struct.unpack_from('<II', data, models + 24)
        a, b, tail = struct.unpack_from('<III', data, level)
        meshes, total = table(80, 28)
        end = first + count
        if records != 1 or not count or not first <= a <= b <= tail <= end <= min(total, 65535):
            raise ValueError('Invalid BSP37 world mesh category boundaries')
        if tail == end:
            return set()

        sorts = table(82, 12)
        textures = table(2, 36)
        offsets = table(44, 4)
        names, size = table(43, 1)

        def lookup(table, index, stride, field=0, fmt='<I'):
            base, length = table
            if index >= length:
                raise ValueError('BSP37 material reference outside table')
            return struct.unpack_from(fmt, data, base + index * stride + field)[0]

        sky, ordinary = set(), set()
        for index in range(first, end):
            triangles, sort, flags = struct.unpack_from('<H16xHI', data, meshes + index * 28 + 4)
            if not triangles:
                raise ValueError(f'World mesh {index} lacks source category coverage')
            texture = lookup(sorts, sort, 12, fmt='<H')
            string = lookup(textures, texture, 36, 12)
            start = names + lookup(offsets, string, 4)
            stop = data.find(b'\0', start, min(names + size, start + 4097))
            if stop <= start:
                raise ValueError('Invalid BSP37 material string')
            name = data[start:stop].lower().replace(b'\\', b'/').decode('utf-8')
            (sky if index >= tail and flags & 0x600 == 0x400 else ordinary).add(name)
        if sky & ordinary:
            raise ValueError(f'Ordinary and special meshes cannot share a material: {sorted(sky & ordinary)}')
        return sky


def pin_world_shaders(bindings):
    """Resolve shader sets through the same packing manifests as the materials."""
    providers = {}
    hashes = {}
    for source in bindings['manifests']:
        manifest = Path(source['path'])
        if digest(manifest) != source['sha256']:
            raise ValueError(f'Changed material manifest {manifest}')
        doc = workflow.read(manifest)
        root = (manifest.parent / doc['assetsDir']).resolve()
        shaders = {}
        for entry in doc['files']:
            if entry.get('_type') != 'shds':
                continue
            asset = canonical(entry['_path'])
            if not asset.startswith('shaderset/') or not asset.endswith('.rpak'):
                raise ValueError(f'Invalid world shader asset {asset}')
            path = (root / Path(asset).with_suffix('.msw')).resolve()
            key = str(entry.get('$guid', path.stem)).lower()
            if not path.is_relative_to(root) or shaders.setdefault(key, path) != path:
                raise ValueError(f'Ambiguous or external shader set {key}')
        providers[str(manifest)] = shaders
    for row in bindings['materials']:
        if row['status'] != 'converted':
            continue
        material = Path(row['material_json'])
        if digest(material) != row['material_sha256']:
            raise ValueError(f'Changed material declaration {material}')
        shader = workflow.read(material)['shaderSet'].lower()
        path = providers[row['manifest']].get(shader)
        if not path or path.stem.lower() != shader or not path.is_file() or path.stat().st_size > 64 * 1024 * 1024:
            raise ValueError(f'Missing or invalid converted shader set {shader} for {material}')
        if path not in hashes:
            hashes[path] = digest(path)
        row.update(world_shader_msw=str(path), world_shader_sha256=hashes[path])


def admit_special_sky(bindings, sky):
    """Annotate only converted rows, after restoring original source identities."""
    if not sky:
        return
    missing = sky.copy()
    runtimes = set()
    for row in bindings['materials']:
        if row['status'] != 'converted':
            continue
        name = row['source_material']
        runtime = row.get('runtime_material', row['target_asset'])
        if runtime in runtimes:
            raise ValueError(f'Duplicate runtime material in classified world: {runtime}')
        runtimes.add(runtime)
        path = Path(row['material_json'])
        if path.stat().st_size > 512 * 1024 * 1024:
            raise ValueError(f'Excessive material declaration for {name}')
        raw = path.read_bytes()
        if hashlib.sha256(raw).hexdigest() != row['material_sha256']:
            raise ValueError(f'Changed material declaration for {name}')
        material = json.loads(raw.decode('utf-8'))
        if not isinstance(material, dict):
            raise ValueError(f'Invalid material declaration for {name}')
        kind, features = material.get('shaderType'), material.get('features')
        if (
            kind not in ('wldc', 'wldu')
            or not isinstance(features, str)
            or not features.lower().startswith('0x')
            or not 0 <= int(features, 16) <= 0xFFFFFFFF
        ):
            raise ValueError(f'Invalid world material declaration for {name}')
        if name in sky:
            shader = material.get('shaderSet')
            if (
                not isinstance(shader, str)
                or not shader.strip()
                or '\0' in shader
                or len(shader.encode('utf-8')) > 32768
            ):
                raise ValueError(f'Invalid native20 shaderSet for {name}')
            row.update(geometry_profile='s3-special-sky-native20', native_material_shader_set=shader)
            missing.remove(name)
    if missing:
        raise ValueError(f'Missing converted special sky materials: {sorted(missing)}')


def _read_materials(root, manifest, entries):
    """Hash declarations in order, bounding outstanding work for large manifests."""

    def read(entry):
        if not isinstance(entry, dict) or entry.get('_type') != 'matl':
            return None
        name = canonical(entry.get('_path', ''))
        if not name.startswith('material/') or not name.endswith(('_wldc.rpak', '_wldu.rpak')):
            return None
        asset = workflow.path(root / Path(name).with_suffix('.json'))
        if not asset.is_relative_to(root) or not asset.is_file():
            raise ValueError('Converted material declaration has no contained asset JSON')
        return name[len('material/') : -len('_wldc.rpak')], dict(
            target_asset=name, material_json=str(asset), material_sha256=digest(asset), manifest=str(manifest)
        )

    workers = pool_workers(None, len(entries), worker_mib=64)
    if workers < 2:
        yield from filter(None, map(read, entries))
        return
    with ThreadPoolExecutor(max_workers=workers) as io:
        for batch in batched(entries, workers * 8):
            yield from filter(None, io.map(read, batch))


def bind(inventory, manifests, *, isolation_receipt=None):
    if not manifests:
        raise ValueError('Choose at least one converted manifest')
    candidates = {}
    sources = []
    for raw in manifests:
        path = workflow.path(raw)
        document = workflow.read(path)
        entries = document.get('files')
        assets = document.get('assetsDir')
        if not isinstance(entries, list) or not isinstance(assets, str):
            raise ValueError('Expected a bounded packing manifest with assetsDir and files')
        root = workflow.path(assets if Path(assets).is_absolute() else path.parent / assets)
        sources.append(dict(path=str(path), sha256=digest(path)))
        for key, row in _read_materials(root, path, entries):
            if key in candidates:
                if any(candidates[key][field] != row[field] for field in ('target_asset', 'material_sha256')):
                    raise ValueError('Conflicting converted providers for ' + key)
                continue
            candidates[key] = row
    rows = []
    for name in inventory['materials']:
        key = canonical(name)
        row = dict(source_material=name)
        if key in candidates:
            row.update(candidates[key], status='converted')
        else:
            row.update(status='blocked', reason='No exact converted primary material in the selected manifests')
        rows.append(row)
    private = None
    if isolation_receipt is not None:
        receipt_path = workflow.path(isolation_receipt)
        receipt = workflow.read(receipt_path)
        if receipt.get('schema') != 'resource-map-asset-isolation-v1':
            raise ValueError('Expected validated native isolation receipt')
        files = receipt.get('files', [])
        identities = receipt.get('identities', [])
        if not isinstance(files, list) or not 1 <= len(files) <= 3 or not isinstance(identities, list):
            raise ValueError('Isolation receipt exceeds native subset bounds')

        def verify_file(entry):
            name = entry.get('path')
            if not isinstance(name, str) or Path(name).name != name:
                raise ValueError('Private package files require plain basenames')
            path = workflow.path(receipt_path.parent / name)
            if not path.is_file() or path.stat().st_size != entry.get('bytes') or digest(path) != entry.get('sha256'):
                raise ValueError('Private package payload differs from isolation receipt')

        with ThreadPoolExecutor(max_workers=pool_workers(None, len(files), worker_mib=64)) as io:
            for _ in io.map(verify_file, files):
                pass
        aliases = {}
        for item in identities:
            if item.get('type') != 'matl':
                continue
            source = canonical(item.get('source_name', ''))
            target = canonical(item.get('private_name', ''))
            if not target.startswith('material/') or not target.endswith('_wldc.rpak'):
                continue
            if source in aliases:
                raise ValueError('Ambiguous private material provider')
            aliases[source] = (target, item.get('private_guid'))
        for row in rows:
            if row['status'] != 'converted':
                continue
            key = canonical(row['target_asset'])
            if key not in aliases:
                raise ValueError('Converted material is absent from private package')
            target, guid = aliases[key]
            row.update(private_asset=target, private_guid=guid, runtime_material=target[9:-5])
        private = dict(path=str(receipt_path), sha256=digest(receipt_path), map=receipt.get('map'), files=files)
    converted = sum(row['status'] == 'converted' for row in rows)
    return dict(
        schema='resource-map-material-bindings-v1',
        source_sha256=inventory['source_sha256'],
        manifests=sources,
        private_package=private,
        materials=rows,
        converted=converted,
        blocked=len(rows) - converted,
        complete=converted == len(rows),
        engine_ready=False,
        validation='Exact logical-name handoff and asset hashes; native package and runtime validation remain separate',
    )
