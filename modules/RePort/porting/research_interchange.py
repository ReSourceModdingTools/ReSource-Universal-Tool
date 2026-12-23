"""Normalize native material reports using reflected bindings and preserve original receipts."""

from pathlib import Path
import hashlib
import json


def normalize_textures(root, assets):
    """Lossless legacy DDS containers for the existing R2 converter contracts.

    BC1/BC4/BC5 UNORM payloads are unchanged. sRGB, arrays, cube/volume,
    signed formats and explicit alpha modes retain their DX10 headers.
    """
    import porting_core

    dds = porting_core.shader_module('dds_header')
    root = Path(root).resolve()
    changes = []
    aliases = {71: b'DXT1', 80: b'BC4U', 83: b'BC5U'}
    for asset in assets:
        if asset.get('type') != 'txtr':
            continue
        for relative in asset.get('generated_files', []):
            path = (root / relative).resolve()
            if not path.is_relative_to(root) or path.suffix.lower() != '.dds':
                continue
            with path.open('rb') as stream:
                header = stream.read(148)
            info = dds.parse(header)
            fmt = info.format
            if info.marker != dds.DX10 or fmt not in aliases or info.misc or info.alpha_mode or not info.single_2d:
                continue
            original = path.read_bytes()
            legacy = bytearray(original[:128])
            legacy[84:88] = aliases[fmt]
            normalized = bytes(legacy) + original[148:]
            path.write_bytes(normalized)
            changes.append(
                dict(
                    path=relative,
                    nativeHeaderHex=header.hex(),
                    nativeSha256=hashlib.sha256(original).hexdigest(),
                    interchangeSha256=hashlib.sha256(normalized).hexdigest(),
                    pixelPayloadUnchanged=True,
                    dxgiFormat=fmt,
                )
            )
    if changes:
        receipt = root / '.port-reports/native-texture-headers.json'
        receipt.parent.mkdir(parents=True, exist_ok=True)
        receipt.write_text(json.dumps(changes, indent=2), encoding='utf-8')
    return changes


def normalize_materials(root, assets):
    import porting_core

    helper = porting_core.shader_module('shader_contract')
    bindings = {}
    changes = []
    root = Path(root).resolve()
    for asset in assets:
        if asset.get('type') != 'matl':
            continue
        for relative in asset.get('generated_files', []):
            path = (root / relative).resolve()
            if not path.is_relative_to(root) or path.suffix.lower() != '.json':
                continue
            original = path.read_bytes()
            data = json.loads(original)
            if isinstance(data.get('name'), str):
                data['name'] = data['name'].replace('\\', '/')
            if data.get('$textures') == {}:
                data['$textureTypes'] = {}
            for key in ('features', 'samplers'):
                if isinstance(data.get(key), str) and data[key].lower().startswith('0x'):
                    data[key] = f'0x{int(data[key],16):X}'
            if isinstance(data.get('blendStates'), list):
                data['blendStates'] = [f'0x{int(value,16):X}' for value in data['blendStates']]
            if asset.get('version') == 12:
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
                        shader = helper.source_path(root, data)
                    except FileNotFoundError:
                        # Without the shaderSet export, the admitted converter
                        # layout that owns this GUID and slot set supplies roles.
                        roles = porting_core.shader_module('import_tf2_material').layout_slot_roles(data)
                        if roles is not None:
                            data['$textureTypes'] = roles
                    else:
                        key = (shader, tuple(sorted(slots)))
                        if key not in bindings:
                            roles = helper.material_roles(helper.analyze(shader), slots)
                            bindings[key] = {slot: roles.get(slot, 'unavailable') for slot in slots}
                        data['$textureTypes'] = bindings[key]
            for slot, value in list((data.get('$textures') or {}).items()):
                if isinstance(value, str) and value.lower().startswith('0x') and int(value, 16):
                    data['$textures'][slot] = f'texture/0x{int(value,16):016X}.rpak'
            normalized = (json.dumps(data, indent=2) + '\n').encode('utf-8')
            if normalized == original:
                continue
            receipt = root / '.port-reports/native-materials' / relative
            receipt.parent.mkdir(parents=True, exist_ok=True)
            if not receipt.exists():
                receipt.write_bytes(original)
            path.write_bytes(normalized)
            changes.append(
                dict(
                    path=relative,
                    nativeSha256=hashlib.sha256(original).hexdigest(),
                    interchangeSha256=hashlib.sha256(normalized).hexdigest(),
                )
            )
    return changes
