"""Conservative staged-asset deduplication for the authored porting workflow.

Named model/rig/sequence/material identities are retained. Content deduplication
is restricted to implicit-GUID textures with byte-identical DDS files and equal
RePackage options, with explicit material-slot reference rewrites, and to render pass
materials that differ only by their name, which other materials link to and no
model names. No binary search
and replace, third-party dependency code, file deletion or source-root mutation.
"""

from __future__ import annotations

import copy
import hashlib
import json
from pathlib import Path, PurePosixPath
import re
import tempfile

from port_packages import _entry_guid, _map_io, asset_path_guid, manifest_core

from resource_model.format_profiles import _profile as _format_profile
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
sys.path.append(str(Path(__file__).with_name('shader_tool') / 'converter-prototype'))
import batch_work_cache  # noqa: E402
import file_facts  # noqa: E402
import rut_scratch  # noqa: E402

KNOWN_CONSUMERS = set(_format_profile('rpak-container.json')['dedup']['texture_alias_safe_types']['types'])
_HEX = re.compile(r'0x[0-9a-fA-F]{1,16}')


def _route(value):
    if not isinstance(value, str) or not value or '\0' in value:
        raise ValueError('Invalid deduplication asset route.')
    normalized = value.replace('\\', '/')
    if normalized.startswith('/') or ':' in normalized or any(x in {'', '..', '.'} for x in normalized.split('/')):
        raise ValueError('Unsafe deduplication asset route: ' + value)
    normalized.encode('ascii')
    return normalized


def _source(root, route, extension, paths=None):
    """A staged file. paths keeps the folders of 1 pass, so that they are looked up once."""
    try:
        return (paths or manifest_core.Paths()).inside(root / Path(_route(route)).with_suffix(extension), root)
    except ValueError:
        raise ValueError('Deduplication asset payload leaves the staged root.') from None


def _sha(path):
    # A staged texture is the file of the cache under a 2nd name, and the process that made it hashed it.
    return file_facts.sha256(path, batch_work_cache.cache_dir())


def _metadata(path):
    value = json.loads(path.read_text(encoding='utf-8-sig'))
    if not isinstance(value, dict):
        raise ValueError('Deduplication material metadata must be an object.')
    return value


def _listed(path):
    """The GUIDs of the textures in a texture list, from either form of the file."""
    data = _metadata(path)
    table = data.get('data')
    if isinstance(table, dict):
        name, guid = (table['columns'].index(column) for column in ('Name', 'GUID'))
        rows = [{'name': row[name], 'guid': row[guid]} for row in table['rows']]
    else:
        rows = data.get('textures', [])
    for row in rows:
        row = {'name': row} if isinstance(row, str) else row
        guid = row.get('guid')
        guid = int(guid, 0) if isinstance(guid, str) else guid
        yield guid if guid is not None else asset_path_guid(f"texture/{row['name']}.rpak")


def _options(entry):
    return {k: v for k, v in entry.items() if k not in {'_path', '$guid'}}


def _payloads(entry, root):
    """Compare exact primary/companion bytes before dropping a repeated identity."""
    kind = entry['_type']
    extension = manifest_core.EXT.get(kind)
    if extension is None:
        raise ValueError('Cannot compare duplicate identity for unsupported asset type: ' + str(kind))
    primary = _source(root, entry['_path'], extension)
    result = {'primary': (primary.stat().st_size, _sha(primary))}
    # Declared companions plus profile sidecars keyed to this type's extension (e.g. .csv beside a .json layout).
    sidecars = manifest_core.PROFILE.get('scan', {}).get('sidecar_of', {})
    extensions = manifest_core.companions(kind) + [
        ext
        for ext, owners in sidecars.items()
        if extension in owners and ext not in manifest_core.companions(kind) and ext != extension
    ]
    # A material's $uber names its shader-buffer companion; it is not the source of other sidecars (.csv).
    uber = _metadata(primary).get('$uber') if kind == 'matl' and '.uber' in extensions else None
    for ext in extensions:
        candidate = primary.with_suffix(ext)
        if ext == '.uber' and kind == 'matl':
            if uber is not None:
                if not isinstance(uber, str):
                    raise ValueError('Invalid material Uber reference.')
                candidate = _source(root, uber + '.uber', '.uber')
        if candidate.exists():
            checked = _source(root, candidate.relative_to(root).as_posix(), ext)
            result[ext] = (checked.stat().st_size, _sha(checked))
        else:
            result[ext] = None
    return result


def _write_metadata(path, value):
    encoded = (json.dumps(value, indent=2, ensure_ascii=False, allow_nan=False) + '\n').encode('utf-8')
    # Temp file plus replacement prevents a partial JSON write, and leaves a linked source project as it is.
    with tempfile.NamedTemporaryFile(dir=path.parent, prefix='.dedup-', suffix='.tmp', delete=False) as stream:
        temporary = Path(stream.name)
        stream.write(encoded)
    try:
        rut_scratch.replace(temporary, path)
    except BaseException:
        temporary.unlink(missing_ok=True)
        raise


def _write_all(rows):
    """Write changed materials, [(path, value)], many folders side by side."""
    rut_scratch.by_folder(lambda row: _write_metadata(*row), rows, lambda row: row[0])


def _reference_guid(value, routes):
    """The GUID a material names as its render pass, 0 for none. routes: {route in lower case: GUID} of the declared assets."""
    if value is None:
        return 0
    if isinstance(value, bool):
        raise ValueError('Boolean material-pass reference is invalid.')
    if isinstance(value, int):
        if not 0 <= value <= 0xFFFFFFFFFFFFFFFF:
            raise ValueError('Material-pass GUID is out of range.')
        return value
    if not isinstance(value, str):
        raise ValueError('Material-pass reference must be a route or GUID.')
    if value in {'', '0'}:
        return 0
    if _HEX.fullmatch(value):
        return int(value, 16)
    route = _route(value)
    return routes.get(route.casefold(), asset_path_guid(route))


def _share_passes(entries, root, report):
    """Keep 1 of the render pass materials that are the same but for their name. The engine has room for few materials."""
    from porting_core import shader_module

    fields = shader_module('material_creator').OPAQUE_PASS_FIELDS
    paths = manifest_core.Paths()
    materials = {_entry_guid(e): e for e in entries if e['_type'] == 'matl'}
    routes = {_route(e['_path']).casefold(): guid for guid, e in materials.items()}
    files = {guid: _source(root, e['_path'], '.json', paths) for guid, e in materials.items()}
    data = dict(zip(files, _map_io(_metadata, files.values())))

    def links(guid):
        for holder in (materials[guid], data[guid]):
            for field in fields:
                if target := _reference_guid(holder.get(field), routes):
                    yield holder, field, target

    passes = {target for guid in materials for _, _, target in links(guid)} & materials.keys()
    passes = {guid for guid in passes if '$guid' not in materials[guid]}
    companions = dict(zip(passes, _map_io(lambda guid: _payloads(materials[guid], root).get('.uber'), passes)))
    changed, gone = set(), set()
    # A pass can link to passes, so sharing some can make others the same.
    while True:
        kept, aliases = {}, {}
        for guid in sorted(passes - gone, key=lambda g: materials[g]['_path'].casefold()):
            content = {k: v for k, v in data[guid].items() if k != 'name'}
            key = json.dumps([content, _options(materials[guid]), companions[guid]], sort_keys=True)
            if (first := kept.setdefault(key, guid)) != guid:
                aliases[guid] = first
        if not aliases:
            break
        gone |= aliases.keys()
        for guid in materials.keys() - gone:
            for holder, field, target in list(links(guid)):
                if target in aliases:
                    holder[field] = materials[aliases[target]]['_path']
                    changed.add(guid)
        report['aliases'] += [
            {
                'reason': 'identical-render-pass',
                'type': 'matl',
                'from_route': materials[old]['_path'],
                'to_route': materials[new]['_path'],
                'from_guid': f'0x{old:016X}',
                'to_guid': f'0x{new:016X}',
            }
            for old, new in aliases.items()
        ]
    _write_all([(files[guid], data[guid]) for guid in changed])
    report['render_pass_duplicates_removed'] = len(gone)
    return [e for e in entries if not (e['_type'] == 'matl' and _entry_guid(e) in gone)]


def deduplicate_assets(entries, assets_root, *, texture_content=True):
    """Return independent declarations/report; mutate only staged material JSONs.

    Caller must supply a fresh copied staging tree. Entries are deep-copied;
    primary/companion payloads are never removed. A repeated effective asset GUID
    is accepted only if its type, packing fields and complete known payload set
    match. Content texture aliases require complete DDS bytes and all options to
    match. Render pass materials that differ only by name become 1 as well. An explicitly supplied $guid pins a texture identity and excludes it
    from content deduplication. Other named asset types keep their identities.
    """
    if not isinstance(entries, list):
        raise ValueError('Invalid/excessive deduplication asset declarations.')
    if type(texture_content) is not bool:
        raise ValueError('Texture content deduplication must be Boolean.')
    root = Path(assets_root).resolve(strict=True)
    if not root.is_dir():
        raise ValueError('Deduplication needs a staged asset directory.')
    copied = copy.deepcopy(entries)
    for e in copied:
        if not isinstance(e, dict) or not isinstance(e.get('_type'), str):
            raise ValueError('Invalid deduplication asset declaration.')
        _route(e.get('_path'))
        _entry_guid(e)
    report = {
        'schema': 'resource-asset-dedup-v1',
        'input_assets': len(copied),
        'output_assets': 0,
        'identity_duplicates_removed': 0,
        'texture_content_duplicates_removed': 0,
        'estimated_dds_bytes_avoided': 0,
        'material_reference_rewrites': 0,
        'material_files_rewritten': 0,
        'aliases': [],
        'skips': [],
        'texture_content_enabled': texture_content,
    }
    groups = {}
    path_guids = {}
    kind_guids = {}
    for entry in sorted(copied, key=lambda e: (_route(e['_path']).casefold(), e['_path'], e['_type'])):
        guid = _entry_guid(entry)
        kind = entry['_type']
        route = _route(entry['_path'])
        path_key = (kind, route.casefold())
        if path_key in path_guids and path_guids[path_key] != guid:
            raise ValueError('One asset route declares incompatible GUIDs: ' + route)
        path_guids[path_key] = guid
        if guid in kind_guids and kind_guids[guid] != kind:
            raise ValueError('An asset GUID is shared by incompatible types.')
        kind_guids[guid] = kind
        groups.setdefault((kind, guid), []).append(entry)
    unique = []
    for (kind, guid), group in groups.items():
        canonical = group[0]
        unique.append(canonical)
        if len(group) == 1:
            continue
        routes = {_route(e['_path']).casefold() for e in group}
        if len(routes) > 1 and any(asset_path_guid(_route(e['_path'])) != guid for e in group):
            raise ValueError(
                'Conflicting duplicate asset identity: different routes with a custom GUID require unsupported '
                'reference rewriting.'
            )
        signature = (_options(canonical), _payloads(canonical, root))
        for entry in group[1:]:
            if (_options(entry), _payloads(entry, root)) != signature:
                raise ValueError('Conflicting duplicate asset identity: ' + f'0x{guid:016X}')
            report['identity_duplicates_removed'] += 1
            report['aliases'].append(
                {
                    'reason': 'same-identity',
                    'type': kind,
                    'from_route': entry['_path'],
                    'to_route': canonical['_path'],
                    'from_guid': f'0x{guid:016X}',
                    'to_guid': f'0x{guid:016X}',
                }
            )
    unsupported = sorted({e['_type'] for e in unique} - KNOWN_CONSUMERS)
    aliases = {}
    route_aliases = {}
    drop_guids = set()
    cache = {}
    if texture_content and unsupported:
        report['skips'].append(
            {
                'reason': 'unsupported-consumer-types',
                'types': unsupported,
                'detail': 'Texture content aliases are disabled because these asset payloads may carry additional '
                    'texture references.',
            }
        )
    if texture_content and not unsupported:
        candidates, folders = [], manifest_core.Paths()
        # A texture list names its textures, so these keep their own identity.
        listed = {
            guid
            for entry in unique
            if entry['_type'] == 'txls'
            for guid in _listed(_source(root, entry['_path'], manifest_core.EXT['txls'], folders))
        }
        for entry in unique:
            if entry['_type'] != 'txtr':
                continue
            if _entry_guid(entry) in listed:
                report['skips'].append({'reason': 'named-by-a-texture-list', 'route': entry['_path']})
                continue
            if '$guid' in entry:
                report['skips'].append({'reason': 'explicit-texture-guid', 'route': entry['_path']})
                continue
            path = _source(root, entry['_path'], '.dds', folders)
            options = json.dumps(_options(entry), sort_keys=True, separators=(',', ':'), allow_nan=False)
            candidates.append((entry, path, path.stat().st_size, options))
        # Only textures sharing size and options can alias: hash just those,
        # concurrently. A unique (size, options) pair can never match another.
        shape_counts = {}
        for _, _, size, options in candidates:
            shape_counts[size, options] = shape_counts.get((size, options), 0) + 1
        hashed = [path for _, path, size, options in candidates if shape_counts[size, options] > 1]
        digests = dict(zip(hashed, _map_io(_sha, hashed)))
        buckets = {}
        for entry, path, size, options in candidates:
            buckets.setdefault((size, digests.get(path), options), []).append(entry)
        for (size, _, _), group in buckets.items():
            canonical = group[0]
            for entry in group[1:]:
                old, new = _entry_guid(entry), _entry_guid(canonical)
                aliases[old] = new
                route_aliases[_route(entry['_path']).casefold()] = canonical['_path']
                drop_guids.add(old)
                report['texture_content_duplicates_removed'] += 1
                report['estimated_dds_bytes_avoided'] += size
                report['aliases'].append(
                    {
                        'reason': 'identical-texture-content',
                        'type': 'txtr',
                        'from_route': entry['_path'],
                        'to_route': canonical['_path'],
                        'from_guid': f'0x{old:016X}',
                        'to_guid': f'0x{new:016X}',
                    }
                )

        def rewrite(value):
            if isinstance(value, bool):
                return value
            if isinstance(value, int):
                return aliases.get(value, value)
            if isinstance(value, str) and _HEX.fullmatch(value):
                guid = int(value, 16)
                return f'0x{aliases[guid]:016X}' if guid in aliases else value
            if isinstance(value, str):
                return route_aliases.get(value.replace('\\', '/').casefold(), value)
            return value

        def slots(obj):
            table = obj.get('$textures')
            if table is None:
                return 0
            if not isinstance(table, dict):
                raise ValueError('Material $textures must be a slot dictionary for deduplication.')
            count = 0
            for slot, value in list(table.items()):
                new = rewrite(value)
                if new != value:
                    table[slot] = new
                    count += 1
            return count

        if aliases:
            # Prepare and validate all modifications before touching staged files.
            paths = manifest_core.Paths()

            def load(entry):
                path = _source(root, entry['_path'], '.json', paths)
                return entry, path, _metadata(path)

            for entry, path, metadata in _map_io(load, [e for e in unique if e['_type'] == 'matl']):
                cache.setdefault(path, [metadata, False])
                obj, _ = cache[path]
                count = slots(obj)
                entry_count = slots(entry)
                report['material_reference_rewrites'] += count + entry_count
                cache[path][1] = cache[path][1] or bool(count)
            changed = [(path, obj) for path, (obj, changed) in cache.items() if changed]
            _write_all(changed)
            report['material_files_rewritten'] += len(changed)
    result = [e for e in unique if not (e['_type'] == 'txtr' and _entry_guid(e) in drop_guids)]
    if texture_content:
        result = _share_passes(result, root, report)
    report['output_assets'] = len(result)
    return result, report


def order_entries_for_packing(entries, assets_root, *, view=None):
    """Topologically order known material passes before their consumers.

    RePackage may auto-add a referenced material when it is not yet packed. Listing
    that dependency explicitly afterward then fails as already added. Preserve
    every asset identity and non-material relative position; only reorder the
    material subsequence. The caller may apply its stable asset-kind ordering
    afterward. External references remain external for package validation.
    """
    import heapq
    from porting_core import shader_module

    fields = shader_module('material_creator').OPAQUE_PASS_FIELDS
    if not isinstance(entries, list):
        raise ValueError('Invalid/excessive asset declarations for packing order.')
    root = Path(assets_root).resolve(strict=True)
    if not root.is_dir():
        raise ValueError('Packing order needs an asset directory.')
    identities = {}
    routes = {}
    materials = {}
    for entry in entries:
        if not isinstance(entry, dict) or not isinstance(entry.get('_type'), str):
            raise ValueError('Invalid asset declaration for packing order.')
        route = _route(entry.get('_path'))
        guid = _entry_guid(entry)
        if guid in identities:
            raise ValueError('Packing order requires deduplicated asset GUIDs: ' + f'0x{guid:016X}')
        if route.casefold() in routes:
            raise ValueError('Packing order found an ambiguous asset route: ' + route)
        identities[guid] = entry
        routes[route.casefold()] = guid
        if entry['_type'] == 'matl':
            materials[guid] = entry
    dependencies = {guid: set() for guid in materials}

    paths = view or manifest_core.View()

    def load(entry):
        value = paths.read_json(_source(root, entry['_path'], '.json', paths))
        if not isinstance(value, dict):
            raise ValueError('Packing order material metadata must be an object.')
        return value

    loaded = _map_io(load, materials.values())
    for (guid, entry), metadata in zip(materials.items(), loaded):
        for field in fields:
            # Explicit build-entry fields, when supplied, have the same ordering
            # dependency as the source material field and take precedence.
            value = entry[field] if field in entry else metadata.get(field)
            target = _reference_guid(value, routes)
            if not target or target not in identities:
                continue
            if identities[target]['_type'] != 'matl':
                raise ValueError('Material pass refers to a non-material asset: ' + field)
            dependencies[guid].add(target)
    users = {guid: set() for guid in materials}
    pending = {guid: len(deps) for guid, deps in dependencies.items()}
    for consumer, deps in dependencies.items():
        for dep in deps:
            users[dep].add(consumer)

    def key(guid):
        route = _route(materials[guid]['_path'])
        return route.casefold(), route, guid

    ready = [key(guid) for guid, count in pending.items() if not count]
    heapq.heapify(ready)
    ordered = []
    while ready:
        _, _, guid = heapq.heappop(ready)
        ordered.append(materials[guid])
        for consumer in users[guid]:
            pending[consumer] -= 1
            if not pending[consumer]:
                heapq.heappush(ready, key(consumer))
    if len(ordered) != len(materials):
        cycle = sorted(
            (_route(materials[g]['_path']) for g, n in pending.items() if n), key=lambda p: (p.casefold(), p)
        )
        raise ValueError('Cyclic material-pass dependencies prevent safe packing: ' + ', '.join(cycle))
    iterator = iter(ordered)
    return [next(iterator) if entry['_type'] == 'matl' else entry for entry in entries]
