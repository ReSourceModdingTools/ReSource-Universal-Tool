"""Camos the way the game does them: a material with the camo flag shows the pattern that SetCamo picks, in slot 8.

A port keeps its materials, skins and models. This step only makes sure that the detail texture, which a camo replaces,
is in the slot where the game puts it, and adds the patterns of the source as textures with 1 ordered list. The
RePaintCompanion plugin joins the lists of all packages and gives the SetCamo number of a pattern by its name.
"""

from pathlib import Path
import hashlib
import json
import struct

from resource_model.identity import asset_guid
from studio_skins import mesh_slots
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_scratch  # noqa: E402

FLAG = 0x40000  # glue flag: the game puts the camo of the entity in SLOT of this material
SLOT = 8
LISTS = 'texture_list/camo_skins/'
PLUGIN = 'RePaintCompanion'
PLUGIN_FILE = f'Resource{PLUGIN}.dll'
PLUGIN_NOTE = f'In the game they need the {PLUGIN} plugin, which comes with RUT.'
# What the converted shaders call the detail texture, for a finished material that has no slot roles.
DETAIL_NAMES = ('detailMap', 'detailColorMap')


def number(value):
    return value if isinstance(value, int) else int(value, 0)


def has_texture(metadata, slot):
    """A texture is named by its route or by its number; 0 is none."""
    value = (metadata.get('$textures') or {}).get(str(slot)) or 0
    return value.endswith('.rpak') or bool(number(value)) if isinstance(value, str) else bool(value)


def camo_slot(metadata):
    """The texture slot the game puts a camo in: the material's detail texture. Its number differs per shader type."""
    slots = [int(slot) for slot, role in (metadata.get('$textureTypes') or {}).items() if role == 'detailTexture']
    if len(slots) > 1:
        raise ValueError('Camo material has more than one detail texture: ' + str(metadata.get('name')))
    return slots[0] if slots else None


def model_camo_family(raw, metadata):
    """The skins that show a material with a camo, with those materials. A material in a slot that no mesh draws with
    doesn't count: its camos would only add skins that look the same as the skin itself."""
    if len(raw) < 236 or raw[:4] != b'IDST' or struct.unpack_from('<i', raw, 4)[0] != 54:
        return None
    ntex, at = struct.unpack_from('<2i', raw, 208)
    refs, count, skin = struct.unpack_from('<3i', raw, 224)
    if not (0 < refs <= ntex and count > 0):
        return None
    if at < 0 or at + ntex * 12 > len(raw) or skin < 0 or skin + refs * count * 2 > len(raw):
        raise ValueError('Invalid model camo tables')
    guids = [f'0x{struct.unpack_from("<Q",raw,at+i*12+4)[0]:016x}' for i in range(ntex)]
    drawn = mesh_slots(raw)
    if any(not 0 <= slot < refs for slot in drawn):
        raise ValueError('Model mesh slot is out of bounds')
    families = []
    for family in range(count):
        indices = struct.unpack_from('<' + 'H' * refs, raw, skin + family * refs * 2)
        if any(index >= ntex for index in indices):
            raise ValueError('Model material index is out of bounds')
        eligible = {
            guids[index]
            for index in (indices[slot] for slot in drawn)
            if guids[index] in metadata and number(metadata[guids[index]].get('glueFlags', 0)) & FLAG
        }
        if eligible:
            families.append((family, eligible))
    return families or None


def _list_file(roots, explicit):
    if explicit:
        return Path(explicit).resolve(strict=True)
    candidates = []
    for root in sorted(set(map(Path, roots))):
        for path in [
            root / 'camo-list.json',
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
            raise ValueError('The added files hold more than 1 camo list: ' + ', '.join(map(str, candidates)) + '. Keep only the one of this model.')
    if not candidates:
        raise FileNotFoundError(
            'This model uses camos, and the list with their order is missing. Add the camo_skins.json or '
            'camo-list.json of its game together with the camo textures.'
        )
    return candidates[0]


def pattern_name(source):
    """The name of a pattern in a texture list, from any form of its path."""
    from camo_sources import texture_identity

    route = texture_identity(source) or texture_identity(Path(source).name)
    return route.removeprefix('texture/').removesuffix('.rpak').casefold()


def menu_patterns(table):
    """The names of the patterns in the order of a game's camo table: the names a converted package lists them by."""
    from camo_sources import registry_names

    return [pattern_name(name) for name in registry_names(Path(table))]


def _patterns(path, textures, roots):
    """The source camos in their order, as (name in the list, texture file). textures: {GUID: (route, file)}."""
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
    if not isinstance(layers, list) or not layers:
        raise ValueError('Camo registry must contain ordered layers/textures/values')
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
            route, source = textures[f'0x{number(guid):016x}']
            result.append((pattern_name(route), source))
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
        given = row.get('name') if isinstance(row, dict) else None
        result.append((pattern_name(given or value), resolved))
    return result


def begin_acquire(run, *, roots, camo_list, cancel=None, emit=None, source_context):
    """Read the source camos ahead of convert_graph, which takes them as `acquired`. None when the inputs hold them."""
    try:
        _list_file(roots, camo_list)
        return None
    except FileNotFoundError:
        return _acquire(run, roots, None, source_context, cancel, emit)


def _acquire(run, roots, registry, context, cancel, emit):
    from camo_sources import acquire

    return acquire(
        workspace=Path(run) / 'camo-source-assets',
        reader=context.get('reader'),
        packages=context.get('packages', ()),
        inputs=context.get('inputs', ()),
        roots=roots,
        registry=registry,
        emit=emit,
        cancel=cancel,
    )


def _graph(entries, assets, kinds):
    """The staged files of these asset types: {type: {GUID: (route, file)}}."""
    import manifest_core

    state, view = {'assetsDir': str(assets)}, manifest_core.View()
    found = {kind: {} for kind in kinds}
    for entry in entries:
        kind, route = entry['_type'], entry['_path']
        if kind in found:
            guid = f'0x{number(entry.get("$guid", asset_guid(route))):016x}'
            found[kind][guid] = route, Path(manifest_core.source_for(state, route, kind, view))
    return found


def _read(source):
    return json.loads(source.read_text(encoding='utf-8-sig'))


def _camo_materials(files):
    """{GUID: contents} of the materials with the camo flag."""
    from porting_core import _ordered_io

    read = zip(files, _ordered_io(lambda row: _read(row[1]), list(files.values())))
    return {guid: data for guid, data in read if number(data.get('glueFlags', 0)) & FLAG}


def _replace(target, data):
    """A staged file can be shared with the project it came from, so it is replaced and never written into."""
    fresh = target.with_name(target.name + '.new')
    fresh.write_bytes(data)
    rut_scratch.replace(fresh, target)


def _shader_slots():
    from porting_core import shader_module

    return shader_module('shader_slots')


def use_camo_slot(entries, assets, emit=None):
    """Give every camo material its detail texture in the slot of the game. Returns the entries with the shader sets
    this made. What is in place already stays as it is."""
    shader_slots = _shader_slots()
    files = _graph(entries, assets, ('matl', 'shds'))
    entries, plain, made = list(entries), [], {}
    known = {(entry['_type'], entry['_path']) for entry in entries}
    for guid, data in _camo_materials(files['matl']).items():
        target = files['matl'][guid][1]
        shader = f'0x{number(data["shaderSet"]):016x}'
        source = files['shds'].get(shader, (None, None))[1]
        slot = camo_slot(data)
        if slot is None and data.get('$textureTypes'):
            # A camo replaces the detail texture: without one this material shows no camo in the source game either.
            plain.append(str(data.get('name')))
            data['glueFlags'] = hex(number(data['glueFlags']) & ~FLAG)
            _replace(target, json.dumps(data, indent=2).encode())
            continue
        if slot is None and source:
            named = [at for at, (name, _) in shader_slots.pixel_textures(source).items() if name in DETAIL_NAMES]
            slot = named[0] if len(named) == 1 else None
        if slot in (None, SLOT):
            continue
        if source is None:
            raise ValueError('Missing converted shader for camo material ' + str(data.get('name')))
        if (shader, slot) not in made:
            made[shader, slot] = shader_slots.swap_pixel_slots(source, assets, slot, SLOT)
        data['shaderSet'], route = made[shader, slot]
        if ('shds', route) not in known:
            known.add(('shds', route))
            entries.append({'_type': 'shds', '_path': route, '$guid': data['shaderSet']})
        for field in ('$textures', '$textureTypes'):
            rows = data.get(field)
            if rows:
                swap = {str(slot): str(SLOT), str(SLOT): str(slot)}
                rows = {swap.get(at, at): value for at, value in rows.items()}
                data[field] = dict(sorted(rows.items(), key=lambda row: int(row[0])))
        _replace(target, json.dumps(data, indent=2).encode())
    if emit and plain:
        names = ', '.join(sorted(plain))
        emit({'kind': 'log', 'message': f'Camo flag without a detail texture, shown without camos: {names}'})
    return entries


def list_route(package):
    """The list of a package. Its own name, so that the lists of all packages can be loaded together."""
    return LISTS + package.casefold() + '.rpak'


def is_camo_list(entry):
    return entry['_type'] == 'txls' and entry['_path'].replace('\\', '/').casefold().startswith(LISTS)


def list_patterns(source):
    """The (name, GUID) rows of a list."""
    return [(row['name'], row['guid']) for row in _read(Path(source))['textures']]


def join_lists(lists):
    """The rows of several lists as 1. The first keeps its order, so numbers of its camos stay what they were."""
    rows = {}
    for each in lists:
        for name, guid in each:
            if number(rows.setdefault(name, guid)) != number(guid):
                raise ValueError('2 camo patterns have the same name: ' + name)
    return list(rows.items())


def put_list(entries, assets, package, rows):
    """The entries with 1 list of these patterns under the name of the package, in place of the lists they had."""
    route = list_route(package)
    target = Path(assets) / Path(route).with_suffix('.json')
    target.parent.mkdir(parents=True, exist_ok=True)
    _replace(target, json.dumps({'textures': [{'name': n, 'guid': g} for n, g in rows]}, indent=2).encode())
    return [entry for entry in entries if not is_camo_list(entry)] + [{'_type': 'txls', '_path': route}]


def camo_models(files, materials):
    """The models that show a camo, each with the skins that do."""
    found = []
    for name, source in sorted(files['mdl_'].values()):
        families = model_camo_family(source.read_bytes(), materials) if source.suffix.lower() == '.rmdl' else None
        if families:
            found.append({'model': name, 'camoRows': [family for family, _ in families]})
    return found


def describe(entries, assets, package, folder, emit=None, models=None):
    """Write camo-conversion.json: the list, its patterns, and the skins of each model that show a camo."""
    files = _graph(entries, assets, ('txls',) if models is not None else ('matl', 'mdl_', 'txls'))
    if models is None:
        models = camo_models(files, _camo_materials(files['matl']))
    route = list_route(package)
    rows = next(list_patterns(source) for name, source in files['txls'].values() if name == route)
    report = {
        'schema': 'resource-port-camos-v2',
        'list': route,
        'patterns': [name for name, _ in rows],
        'models': models,
    }
    (Path(folder) / 'camo-conversion.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    if emit:
        emit({'kind': 'log', 'message': f'{len(rows)} camo patterns for {len(models)} models. {PLUGIN_NOTE}'})
    return report


def check(entries, assets):
    """Refuse a package whose camos the game could not show."""
    shader_slots = _shader_slots()
    files = _graph(entries, assets, ('matl', 'shds', 'txtr', 'txls'))
    shaders, problems = {}, []
    for data in _camo_materials(files['matl']).values():
        shader = f'0x{number(data["shaderSet"]):016x}'
        if camo_slot(data) not in (None, SLOT):
            problems.append(f'{data.get("name")}: the detail texture is not in slot {SLOT}')
        elif shader in files['shds']:
            if shader not in shaders:
                shaders[shader] = shader_slots.pixel_textures(files['shds'][shader][1]).get(SLOT)
            if not shaders[shader] or not shaders[shader][1]:
                problems.append(f'{data.get("name")}: slot {SLOT} of the shader is not a plain texture')
            elif not has_texture(data, SLOT):
                problems.append(f'{data.get("name")}: no texture of its own in slot {SLOT}, for no camo')
    for route, source in files['txls'].values():
        if route.startswith(LISTS):
            absent = [name for name, guid in list_patterns(source) if f'0x{number(guid):016x}' not in files['txtr']]
            problems += [f'{route}: the pattern {name} is not in the package' for name in absent]
    if problems:
        raise ValueError('Camos of the package are not ready for the game: ' + '; '.join(problems))


def convert_graph(
    manifest, data, *, roots=(), camo_list=None, cancel=None, emit=None, source_context=None, acquired=None
):
    """Add the patterns of the source to a project whose models show camos."""
    from porting_core import copy_into
    import manifest_core

    manifest, assets = Path(manifest), Path(data['assetsDir'])
    files = _graph(data['files'], assets, ('matl', 'mdl_', 'txtr', 'txls'))
    models = camo_models(files, _camo_materials(files['matl']))
    if not models:
        return {'status': 'not-applicable', 'models': 0}
    roots = [assets, *roots]
    acquisition = descriptor = None
    try:
        try:
            descriptor = _list_file(roots, camo_list)
            patterns = _patterns(descriptor, files['txtr'], roots)
        except FileNotFoundError:
            early = acquired() if acquired and descriptor is None else None
            descriptor, acquisition = early or _acquire(
                manifest.parent, roots, descriptor, source_context or {}, cancel, emit
            )
            patterns = _patterns(descriptor, files['txtr'], roots)
    except (FileNotFoundError, ValueError) as error:
        if camo_list:
            raise
        warning = f'The camo patterns of the source are not included, the models take the camos of the game: {error}'
        return {'status': 'no-patterns', 'warning': warning}
    entries = list(data['files'])
    rows = []
    for name, source in patterns:
        if cancel is not None and cancel.is_set():
            raise InterruptedError('Camo conversion cancelled')
        route = 'texture/' + name + '.rpak'
        guid = f'0x{asset_guid(route):016x}'
        rows.append((name, guid))
        if guid in files['txtr']:
            continue
        files['txtr'][guid] = route, source
        target = assets / Path(route).with_suffix('.dds')
        target.parent.mkdir(parents=True, exist_ok=True)
        copy_into(source, target, route)
        entries.append({'_type': 'txtr', '_path': route, '$guid': guid, 'disableStreaming': True})
    have = [list_patterns(source) for route, source in files['txls'].values() if route.startswith(LISTS)]
    entries = put_list(entries, assets, data['name'], join_lists([*have, rows]))
    data['files'] = sorted(entries, key=lambda entry: manifest_core.ORDER.get(entry['_type'], 999))
    report = describe(data['files'], assets, data['name'], manifest.parent, emit, models)
    manifest.write_text(json.dumps(data, indent=2), encoding='utf-8')
    result = {**report, 'status': 'converted', 'registry': str(descriptor), 'plugin': PLUGIN, 'note': PLUGIN_NOTE}
    if acquisition:
        result['sourceAcquisition'] = acquisition
    return result
