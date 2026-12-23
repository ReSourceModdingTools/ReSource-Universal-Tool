"""Dependency-driven source camo assembly for any admitted RePort model graph."""

from pathlib import Path
import hashlib
import json
import struct
import sys

from source_customization import build_palette, append_skin_families, material_layer, material_variant
from resource_model.identity import asset_guid
from porting_core import material_route_key


def number(value):
    return value if isinstance(value, int) else int(value, 0)


def model_camo_family(raw, metadata):
    if len(raw) < 236 or raw[:4] != b'IDST' or struct.unpack_from('<i', raw, 4)[0] != 54:
        return None
    ntex, at = struct.unpack_from('<2i', raw, 208)
    refs, count, skin = struct.unpack_from('<3i', raw, 224)
    if not (0 < refs <= ntex < 4096 and 0 < count < 65536):
        return None
    if at < 0 or at + ntex * 12 > len(raw) or skin < 0 or skin + refs * count * 2 > len(raw):
        raise ValueError('Invalid model camo tables')
    guids = [f'0x{struct.unpack_from("<Q",raw,at+i*12+4)[0]:016x}' for i in range(ntex)]
    families = []
    for family in range(count):
        indices = struct.unpack_from('<' + 'H' * refs, raw, skin + family * refs * 2)
        if any(index >= ntex for index in indices):
            raise ValueError('Model material index is out of bounds')
        eligible = {
            guids[index]
            for index in indices
            if guids[index] in metadata and number(metadata[guids[index]].get('glueFlags', 0)) & 0x40000
        }
        if eligible:
            families.append((family, eligible))
    return families or None


def _palette_descriptor(roots, explicit):
    if explicit:
        return Path(explicit).resolve(strict=True)
    candidates = []
    for root in sorted(set(map(Path, roots))):
        for path in [
            root / 'camo-palette.json',
            root / 'camo_skins.json',
            root / 'texture_list/camo_skins.json',
            root / 'txls/camo_skins.json',
            root / 'datatable/camo_skins.json',
            root / 'camo_skins.set',
            root / 'settings/camo_skins.set',
        ]:
            if path.is_file():
                candidates.append(path.resolve())
    candidates = list(dict.fromkeys(candidates))
    if len(candidates) > 1:
        bodies = {hashlib.sha256(path.read_bytes()).digest() for path in candidates}
        if len(bodies) > 1:
            raise ValueError('Multiple source camo registries; select --camo-palette explicitly')
    if not candidates:
        raise FileNotFoundError(
            'Camo-enabled models require their ordered source camo registry and DDS dependencies. Include '
            'camo_skins.json/camo-palette.json in the source exports, or select --camo-palette. Camo order is never '
            'guessed from filenames.'
        )
    return candidates[0]


def _palette_layers(path, textures, roots):
    from porting_core import fits_in_memory

    if not fits_in_memory(path.stat().st_size):
        raise ValueError('Camo registry does not fit in available memory')
    if path.suffix.lower() == '.set':
        from camo_sources import registry_names

        data = {'layers': registry_names(path)}
    else:
        data = json.loads(path.read_text(encoding='utf-8-sig'))
    layers = data.get(
        'layers',
        data.get(
            'textures',
            data.get(
                'values',
                data.get('rows', data.get('data', {}).get('rows') if isinstance(data.get('data'), dict) else None),
            ),
        ),
    )
    if layers is None:
        from camo_sources import registry_names

        layers = registry_names(path)
    if not isinstance(layers, list) or not 1 <= len(layers) <= 255:
        raise ValueError('Camo registry must contain 1..255 ordered layers/textures/values')
    result = []
    for index, row in enumerate(layers):
        if isinstance(row, (list, tuple)) and len(row) >= 3:
            if str(row[0]) != str(index):
                raise ValueError('Texture-list rows must preserve source index order')
            row = {'name': row[1], 'guid': row[2]}
        if isinstance(row, dict) and 'sourceIndex' in row and row['sourceIndex'] != index:
            raise ValueError('Source camo indices must be consecutive and preserve registry order')
        value = (
            row
            if isinstance(row, str)
            else row.get('path')
            or row.get('sourceDDS')
            or row.get('source')
            or row.get('texture')
            or (str(row['itemRef']) + '_col' if 'itemRef' in row else row.get('name'))
        )
        guid = row.get('guid') if isinstance(row, dict) else None
        if isinstance(guid, str) and not guid.startswith('0x') and all(ch in '0123456789abcdefABCDEF' for ch in guid):
            guid = '0x' + guid
        if guid and f'0x{number(guid):016x}' in textures:
            result.append(textures[f'0x{number(guid):016x}'])
            continue
        if not isinstance(value, str):
            raise ValueError(f'Camo layer {index} has no resolvable DDS source')
        relative = Path(value.replace('\\', '/'))
        names = [relative, relative.with_suffix('.dds')]
        if len(relative.parts) == 1:
            names.append(Path('texture/models/camo_skins') / relative.with_suffix('.dds'))
        if not value.startswith('texture/'):
            names.append(Path('texture') / relative.with_suffix('.dds'))
        candidates = [(base / name).resolve() for base in [path.parent, *map(Path, roots)] for name in names]
        resolved = next(
            (candidate for candidate in candidates if candidate.is_file() and candidate.suffix.lower() == '.dds'), None
        )
        if resolved is None:
            raise FileNotFoundError(f'Missing source DDS for camo layer {index}: {value}')
        result.append(resolved)
    return result


def convert_graph(manifest, data, *, roots=(), palette=None, cancel=None, emit=None, source_context=None):
    """Apply after material relinking, before packing. Does not touch source assets."""
    import manifest_core

    manifest = Path(manifest)
    assets = Path(data['assetsDir'])
    state = {'assetsDir': str(assets)}
    entries = list(data['files'])
    metadata = {}
    materials = {}
    shaders = {}
    textures = {}
    models = []
    for entry in entries:
        kind = entry['_type']
        route = entry['_path']
        if kind not in ('matl', 'shds', 'txtr', 'mdl_'):
            continue
        source = Path(manifest_core.source_for(state, route, kind))
        guid = f'0x{number(entry.get("$guid",asset_guid(route))):016x}'
        if kind == 'matl':
            metadata[guid] = json.loads(source.read_text(encoding='utf-8-sig'))
            materials[guid] = source
        elif kind == 'shds':
            shaders[guid] = source
        elif kind == 'txtr':
            textures[guid] = source
        elif source.suffix.lower() == '.rmdl':
            models.append((route, source))
    selected = []
    needed = set()
    for route, path in models:
        families = model_camo_family(path.read_bytes(), metadata)
        if families:
            selected.append((route, path, families))
            needed.update(g for _, guids in families for g in guids)
    if not selected:
        return {'status': 'not-applicable', 'models': 0}
    roots = [assets, *roots]
    acquisition = None
    descriptor = None
    try:
        descriptor = _palette_descriptor(roots, palette)
        layers = _palette_layers(descriptor, textures, roots)
    except FileNotFoundError:
        from camo_sources import acquire

        context = source_context or {}
        descriptor, acquisition = acquire(
            workspace=manifest.parent / 'camo-source-assets',
            reader=context.get('reader'),
            packages=context.get('packages', ()),
            inputs=context.get('inputs', ()),
            roots=roots,
            registry=descriptor,
            emit=emit,
            cancel=cancel,
        )
        layers = _palette_layers(descriptor, textures, roots)

    identity = hashlib.sha256()
    for path in layers:
        identity.update(hashlib.sha256(path.read_bytes()).digest())
    namespace = 'ports/camo/' + identity.hexdigest()[:20]
    palette_route = 'texture/' + namespace + '/palette.rpak'
    palette_guid = f'0x{asset_guid(palette_route):016x}'
    # Include eligible color-pass closure and reject missing dependencies explicitly.
    todo = list(needed)
    while todo:
        guid = todo.pop()
        cp = metadata[guid].get('$colpassMaterial', '0x0')
        try:
            # Any GUID spelling (int, short or zero-padded hex) compares by value.
            cp_guid = f'0x{number(cp):016x}'
        except (TypeError, ValueError):
            cp_guid = None
        if not cp or cp_guid == '0x' + '0' * 16:
            continue
        cp_route = material_route_key(str(cp), ('.rpak',), fold=False)
        matches = [
            g
            for g, m in metadata.items()
            if cp_guid == g or cp_route in (m.get('name'), f"{m.get('name')}_{m.get('shaderType') or ''}")
        ]
        if len(matches) != 1:
            raise ValueError('Missing or ambiguous camo color-pass material: ' + str(cp))
        target = matches[0]
        if number(metadata[target].get('glueFlags', 0)) & 0x40000 and target not in needed:
            needed.add(target)
            todo.append(target)
    prototype = Path(__file__).parent / 'shader_tool/converter-prototype'
    for directory in (prototype.parent, prototype):
        if str(directory) not in sys.path:
            sys.path.insert(0, str(directory))
    from source_palette_dxbc import patch_wrapper

    new_entries = []
    shader_cache = {}
    profiles = {}
    for guid in sorted(needed):
        if cancel is not None and cancel.is_set():
            raise InterruptedError('Camo conversion cancelled')
        meta = metadata[guid]
        shader_guid = f'0x{number(meta["shaderSet"]):016x}'
        if shader_guid not in shaders:
            raise ValueError('Missing converted shader for camo material ' + guid)
        if shader_guid not in shader_cache:
            scratch = assets / 'shaderset' / ('camo_' + shader_guid[2:] + '.msw')
            profile = patch_wrapper(shaders[shader_guid], scratch, texture_slot=8, layer_offset=544)
            target = assets / Path(profile['route']).with_suffix('.msw')
            target.parent.mkdir(parents=True, exist_ok=True)
            scratch.replace(target)
            new_entries.append({'_type': 'shds', '_path': profile['route'], '$guid': profile['shaderSet']})
            shader_cache[shader_guid] = profile
        profiles[guid] = shader_cache[shader_guid]
    palette_report = build_palette(layers, assets / Path(palette_route).with_suffix('.dds'))
    new_entries.append({'_type': 'txtr', '_path': palette_route, '$guid': palette_guid, 'disableStreaming': True})
    for guid in sorted(needed):
        uber = materials[guid].with_suffix('.uber').read_bytes()
        for index in range(1, len(layers)):
            if cancel is not None and cancel.is_set():
                raise InterruptedError('Camo conversion cancelled')
            route, meta, payload = material_layer(
                metadata[guid],
                uber,
                index,
                profiles[guid],
                palette_guid,
                namespace=namespace,
                source_guid=guid,
                colpass_metadata={g: metadata[g] for g in needed},
            )
            target = assets / Path(route).with_suffix('.json')
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(json.dumps(meta, indent=2))
            target.with_suffix('.uber').write_bytes(payload)
            new_entries.append({'_type': 'matl', '_path': route, '$guid': f'0x{asset_guid(route):016x}'})
    model_reports = []
    for route, path, families in selected:
        original = path.read_bytes()
        raw = original
        maps = {}
        # Preserve every original camo base family rather than assuming row 1.
        for family, _ in families:
            raw, receipt = append_skin_families(
                raw, metadata, layer_count=len(layers), namespace=namespace, base_family=family
            )
            maps[str(family)] = receipt['sourceIndexToSkin']
        path.write_bytes(raw)
        model_reports.append(
            {'model': route, 'baseFamilies': maps, 'defaultSkin': 0, 'nativeCamo': -1, 'geometryUnchanged': True}
        )
    combined = entries + new_entries
    unique = {}
    for entry in combined:
        key = (entry['_type'], entry['_path'])
        if key in unique and unique[key] != entry:
            raise ValueError('Conflicting generated camo declaration: ' + str(key))
        unique[key] = entry
    data['files'] = sorted(unique.values(), key=lambda entry: manifest_core.ORDER.get(entry['_type'], 999))
    report = {
        'schema': 'resource-port-camos-v1',
        'status': 'converted',
        'registry': str(descriptor),
        'palette': palette_route,
        'layers': len(layers),
        'models': model_reports,
        'materialVariants': len(needed) * (len(layers) - 1),
        'sharedShaders': len(shader_cache),
        'namespace': namespace,
        'runtime': 'SetSkin from baseFamilies mapping and SetCamo(-1); no mod-specific model aliases or scripts '
            'required',
        'sourcePayloadsPreserved': True,
    }
    import re

    token = re.sub('[^A-Za-z0-9_]', '_', str(data.get('name', 'ported_assets')))
    function = 'RePortCamo_' + token + '_GetSkin'
    lines = [
        '// Generated from this RePort output; original skin families are preserved.',
        'global function ' + function,
        'int function ' + function + '(asset model, int baseSkin, int sourceIndex)',
        '{',
        ' if (sourceIndex <= 0) return baseSkin',
        ' if (sourceIndex >= ' + str(len(layers)) + ') return -1',
        ' switch (model)',
        ' {',
    ]
    for model in model_reports:
        lines.append(' case $' + json.dumps(model['model']) + ':')
        for base, mapping in model['baseFamilies'].items():
            if len(layers) > 1:
                lines.append('  if (baseSkin == ' + base + ') return ' + str(mapping[1]) + ' + sourceIndex - 1')
        lines.append('  return -1')
    lines += [' }', ' return -1', '}']
    helper = manifest.parent / 'scripts' / ('sh_report_camo_' + token + '.gnut')
    helper.parent.mkdir(parents=True, exist_ok=True)
    helper.write_text('\n'.join(lines) + '\n')
    if acquisition:
        report['sourceAcquisition'] = acquisition
    report['script'] = {
        'path': str(helper),
        'function': function,
        'application': 'Resolve skin, check >=0, then entity.SetSkin(skin); entity.SetCamo(-1). Include the generated '
            'script in your mod script list.',
    }
    (manifest.parent / 'camo-conversion.json').write_text(json.dumps(report, indent=2))
    manifest.write_text(json.dumps(data, indent=2))
    if emit:
        emit(
            {
                'kind': 'log',
                'message': f'Converted source camos for {len(selected)} models; {len(layers)} shared palette layers.',
            }
        )
    return report
