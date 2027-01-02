"""Normalize native material reports using reflected bindings and preserve original receipts."""

from pathlib import Path
import hashlib
import json

import port_packages
import rut_scratch


def _each(function, tasks):
    """function of each task in order: on every core during a port run, on threads outside of it."""
    from resource_model.concurrency import spread

    tasks = list(tasks)
    found = spread(function, tasks) if len(tasks) > 1 else None
    return found if found is not None else port_packages._map_io(function, tasks)


def _normalize_texture(task):
    import porting_core

    dds = porting_core.shader_module('dds_header')
    aliases = {71: b'DXT1', 80: b'BC4U', 83: b'BC5U'}
    root, relative = task
    root = Path(root)
    path = (root / relative).resolve()
    if not path.is_relative_to(root) or path.suffix.lower() != '.dds':
        return None
    with path.open('rb') as stream:
        header = stream.read(148)
    info = dds.parse(header)
    fmt = info.format
    if info.marker != dds.DX10 or fmt not in aliases or info.misc or info.alpha_mode or not info.single_2d:
        return None
    original = path.read_bytes()
    legacy = bytearray(original[:128])
    legacy[84:88] = aliases[fmt]
    parts = legacy, memoryview(original)[148:]
    normalized = hashlib.sha256()
    with path.open('wb') as stream:
        for part in parts:
            stream.write(part)
            normalized.update(part)
    return dict(
        path=relative,
        nativeHeaderHex=header.hex(),
        nativeSha256=hashlib.sha256(original).hexdigest(),
        interchangeSha256=normalized.hexdigest(),
        pixelPayloadUnchanged=True,
        dxgiFormat=fmt,
    )


def normalize_textures(root, assets):
    """Lossless legacy DDS containers for the existing R2 converter contracts.

    BC1/BC4/BC5 UNORM payloads are unchanged. sRGB, arrays, cube/volume,
    signed formats and explicit alpha modes retain their DX10 headers.
    """
    root = Path(root).resolve()
    files = dict.fromkeys(f for a in assets if a.get('type') == 'txtr' for f in a.get('generated_files', []))
    # Most are small: what Python does for each takes longer than the reading and hashing, which threads could do side by side.
    changes = [change for change in _each(_normalize_texture, [(str(root), file) for file in files]) if change]
    if changes:
        receipt = root / '.port-reports/native-texture-headers.json'
        receipt.parent.mkdir(parents=True, exist_ok=True)
        receipt.write_text(json.dumps(changes, indent=2), encoding='utf-8')
    return changes


def _read_material(task):
    """(path, original bytes, normalized data, shader that names its slots) of 1 material report; None: not one."""
    import porting_core

    root, relative, version = task
    root = Path(root)
    path = (root / relative).resolve()
    if not path.is_relative_to(root) or path.suffix.lower() != '.json':
        return None
    original = path.read_bytes()
    data = json.loads(original)
    shader = None
    if isinstance(data.get('name'), str):
        data['name'] = data['name'].replace('\\', '/')
    if data.get('$textures') == {}:
        data['$textureTypes'] = {}
    for key in ('features', 'samplers'):
        if isinstance(data.get(key), str) and data[key].lower().startswith('0x'):
            data[key] = f'0x{int(data[key],16):X}'
    if isinstance(data.get('blendStates'), list):
        data['blendStates'] = [f'0x{int(value,16):X}' for value in data['blendStates']]
    if version == 12:
        # R2 has four blend targets, unlike the eight-target R5 export
        # contract. The additional targets and absent UBER flag are zero.
        if len(data.get('blendStates', [])) == 4:
            data['blendStates'] += ['0x0'] * 4
        if data.get('uberBufferFlags') is None:
            data['uberBufferFlags'] = '0x0'
        if data.get('$textureAnimation') is None:
            data['$textureAnimation'] = '0x0'
        slots = data.get('$textures') or {}
        if slots and not data.get('$textureTypes') and data.get('shaderSet'):
            try:
                shader = porting_core.shader_module('shader_contract').source_path(root, data)
            except FileNotFoundError:
                # Without the shaderSet export, the admitted converter
                # layout that owns this GUID and slot set supplies roles.
                roles = porting_core.shader_module('import_tf2_material').layout_slot_roles(data)
                if roles is not None:
                    data['$textureTypes'] = roles
    return path, original, data, shader


def _slot_roles(task):
    import porting_core

    shader, slots = task
    helper = porting_core.shader_module('shader_contract')
    roles = helper.material_roles(helper.analyze(shader), slots)
    return {slot: roles.get(slot, 'unavailable') for slot in slots}


def _material_text(relative, path, original, data, roles):
    """The bytes to write for 1 material, or None where nothing changes."""
    if roles is not None:
        data['$textureTypes'] = roles
    for slot, value in list((data.get('$textures') or {}).items()):
        if isinstance(value, str) and value.lower().startswith('0x') and int(value, 16):
            data['$textures'][slot] = f'texture/0x{int(value,16):016X}.rpak'
    normalized = (json.dumps(data, indent=2) + '\n').encode('utf-8')
    if normalized == original:
        return None
    change = dict(
        path=relative,
        nativeSha256=hashlib.sha256(original).hexdigest(),
        interchangeSha256=hashlib.sha256(normalized).hexdigest(),
    )
    return path, original, normalized, change


def normalize_materials(root, assets):
    root = Path(root).resolve()
    versions = {}
    for asset in assets:
        if asset.get('type') == 'matl':
            for relative in asset.get('generated_files', []):
                versions.setdefault(relative, asset.get('version'))
    tasks = [(str(root), relative, version) for relative, version in versions.items()]
    read = [(task[1], *found) for task, found in zip(tasks, _each(_read_material, tasks)) if found is not None]
    # Few shaders serve many materials: each shader and slot set is analyzed once.
    keys = [shader and (shader, tuple(sorted(data['$textures']))) for _, _, _, data, shader in read]
    shaders = {}
    for item, key in zip(read, keys):
        if key:
            shaders.setdefault(key, (key[0], tuple(item[3]['$textures'])))
    roles = dict(zip(shaders, _each(_slot_roles, shaders.values())))
    texts = (_material_text(*item[:4], roles.get(key)) for item, key in zip(read, keys))
    writes = [item for item in texts if item is not None]

    def write(item):
        path, original, normalized, change = item
        receipt = root / '.port-reports/native-materials' / change['path']
        if not receipt.exists():
            receipt.write_bytes(original)
        path.write_bytes(normalized)

    for folder in {(root / '.port-reports/native-materials' / item[3]['path']).parent for item in writes}:
        folder.mkdir(parents=True, exist_ok=True)
    rut_scratch.by_folder(write, writes, lambda item: item[0])
    return [item[3] for item in writes]
