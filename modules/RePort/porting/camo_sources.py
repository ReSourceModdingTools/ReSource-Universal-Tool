"""Find ordered camo data beside selected source packages, export only its assets."""

from pathlib import Path
import csv, json, re
from port_resolution import ResolutionCache
from port_packages import asset_path_guid


def _cancel(cancel):
    if cancel is not None and cancel.is_set():
        raise InterruptedError('Camo dependency extraction cancelled')


def package_directories(packages=(), inputs=(), roots=()):
    result = []
    for value in [*packages, *inputs, *roots]:
        path = Path(value).resolve()
        base = path if path.is_dir() else path.parent
        if path.suffix.lower() == '.rpak' and path.is_file():
            result.append(path.parent)
        for parent in [base, *list(base.parents)[:4]]:
            for relative in ('paks/Win64', 'r2/paks/Win64'):
                candidate = parent / relative
                if candidate.is_dir():
                    result.append(candidate.resolve())
    return list(dict.fromkeys(result))


def package_families(directories):
    families = {}
    for directory in directories:
        for path in directory.glob('*.rpak'):
            match = re.fullmatch(r'(.+?)(?:\((\d+)\))?\.rpak', path.name, re.I)
            if match:
                key = (directory.resolve(), match[1].casefold())
                revision = int(match[2] or 0)
                if key not in families or revision > families[key][0]:
                    families[key] = (revision, path.resolve())
    return families


def _ordered_rows(data):
    if not isinstance(data, dict):
        raise ValueError('Camo registry must be an object')
    for key in ('layers', 'textures', 'values', 'rows'):
        if isinstance(data.get(key), list):
            return data[key]
    nested = data.get('data')
    if isinstance(nested, dict) and isinstance(nested.get('rows'), list):
        return nested['rows']
    matches = []

    def walk(node):
        if isinstance(node, dict):
            name = str(node.get('name', '')).casefold().replace('_', '')
            if name in ('camos', 'camoskins', 'camotextures', 'camopatterns') and isinstance(node.get('value'), list):
                matches.append(node['value'])
            for key, value in node.items():
                if key.casefold().replace('_', '') in (
                    'camos',
                    'camoskins',
                    'camotextures',
                    'camopatterns',
                ) and isinstance(value, list):
                    matches.append(value)
                elif isinstance(value, (list, dict)):
                    walk(value)
        elif isinstance(node, list):
            for row in node:
                walk(row)

    walk(data)
    if len(matches) != 1:
        raise ValueError('Settings must expose one explicitly named ordered camo array')
    rows = []
    for row in matches[0]:
        if isinstance(row, list):
            fields = [field for field in row if isinstance(field, dict) and isinstance(field.get('value'), str)]
            preferred = [
                field
                for field in fields
                if str(field.get('name', '')).casefold() in ('texture', 'name', 'value', 'camotexture')
            ]
            fields = preferred or fields
            if len(fields) != 1:
                raise ValueError('Ambiguous camo settings array entry')
            row = fields[0]['value']
        elif isinstance(row, dict) and isinstance(row.get('value'), str):
            row = row['value']
        rows.append(row)
    return rows


def registry_names(path):
    from porting_core import fits_in_memory

    if not fits_in_memory(path.stat().st_size):
        raise ValueError('Camo registry does not fit in available memory')
    if path.suffix.lower() == '.csv':
        with path.open(encoding='utf-8-sig', newline='') as stream:
            rows = list(csv.DictReader(stream))
        # Native DTBL CSV appends its column-type row after the actual records.
        if rows and all(
            value in {'bool', 'int', 'float', 'vector', 'string', 'asset', 'asset_noprecache'}
            for value in rows[-1].values()
        ):
            rows.pop()
    else:
        text = path.read_text(encoding='utf-8-sig')
        try:
            rows = _ordered_rows(json.loads(text))
        except json.JSONDecodeError:
            if path.suffix.casefold() != '.set':
                raise ValueError('Settings registry is not supported typed JSON')
            tokens = re.findall(
                r'"(?:\\.|[^"\\])*"|//[^\n]*|/\*[\s\S]*?\*/|[{}\[\],;]|[A-Za-z_][A-Za-z0-9_./-]*', text
            )
            tokens = [token for token in tokens if not token.startswith(('//', '/*'))]
            matches = []
            for i, token in enumerate(tokens[:-1]):
                if token.strip('"').casefold().replace('_', '') not in (
                    'camos',
                    'camoskins',
                    'camotextures',
                    'camopatterns',
                ) or tokens[i + 1] not in ('[', '{'):
                    continue
                closing = ']' if tokens[i + 1] == '[' else '}'
                values = []
                for value in tokens[i + 2 :]:
                    if value == closing:
                        matches.append(values)
                        break
                    if value in (',', ';'):
                        continue
                    if not value.startswith('"'):
                        raise ValueError('Loose SET camo array must contain explicit ordered texture strings')
                    values.append(json.loads(value))
            if len(matches) != 1:
                raise ValueError('Loose SET requires one explicitly named ordered camo array')
            rows = matches[0]
    if not isinstance(rows, list) or not 1 <= len(rows) <= 255:
        raise ValueError('Source camo registry needs 1..255 ordered rows')
    names = []
    for index, row in enumerate(rows):
        if isinstance(row, str):
            name = row
        elif isinstance(row, (list, tuple)) and len(row) >= 3:
            if str(row[0]) != str(index):
                raise ValueError('Camo texture-list indices are out of order')
            name = row[1]
        elif isinstance(row, dict):
            if 'sourceIndex' in row and row['sourceIndex'] != index:
                raise ValueError('Camo indices are out of order')
            name = row.get('path') or row.get('sourceDDS') or row.get('source') or row.get('texture')
            if name is None and row.get('itemRef'):
                name = 'models/camo_skins/' + row['itemRef'] + '_col'
            if name is None:
                name = row.get('name')
        else:
            raise ValueError('Unsupported camo registry row')
        if not isinstance(name, str) or not name:
            raise ValueError('Camo row has no texture identity')
        names.append(name.replace(chr(92), '/'))
    return names


def _texture_identity(name):
    path = Path(name)
    if path.is_absolute():
        return None
    clean = name.removeprefix('texture/').removesuffix('.rpak').removesuffix('.dds')
    if '/' not in clean:
        clean = 'models/camo_skins/' + clean
    return 'texture/' + clean + '.rpak'


def acquire(*, workspace, reader, packages=(), inputs=(), roots=(), registry=None, emit=None, cancel=None):
    if not reader or not Path(reader).is_file():
        raise ValueError('The bundled ReSource ReSearch is required for automatic camo extraction')
    workspace = Path(workspace)
    workspace.mkdir(parents=True, exist_ok=True)
    directories = package_directories(packages, inputs, roots)
    families = package_families(directories)
    selected = [Path(p).resolve() for p in packages if Path(p).suffix.lower() == '.rpak' and Path(p).is_file()]
    # The source's common package owns the TF2 ordered camo datatable. Pick the
    # latest physical revision; the reader follows its native patch chain.
    common = [p for (_, stem), (_, p) in families.items() if stem == 'common']
    candidates = list(dict.fromkeys([*common, *selected]))
    cache = ResolutionCache(workspace / 'cache')
    provenance = {}
    if registry is None:
        registry_guids = {
            asset_path_guid(route)
            for route in (
                'datatable/camo_skins.rpak',
                'texture_list/camo_skins.rpak',
                'settings/camo_skins.rpak',
                'settings/camo_skins.set',
            )
        }
        matches = []
        fallback = []
        for package in candidates:
            _cancel(cancel)
            inventory, _ = cache.inventory(reader, [str(package)], emit=emit, cancel=cancel)
            for row in inventory:
                name = Path(row['asset_name'].replace('\\', '/')).stem.casefold()
                if row['type'] in ('dtbl', 'txls', 'stgs', 'rson') and (
                    name == 'camo_skins'
                    or 'camo' in name
                    or row['type'] in ('stgs', 'rson')
                    and 'skin' in name
                    or int(row['guid'], 16) in registry_guids
                ):
                    matches.append((package, row))
                elif row['type'] in ('txls', 'stgs', 'rson'):
                    fallback.append((package, row))
        if not matches:
            matches = fallback
        if not matches:
            raise ValueError(
                'No ordered camo datatable was found in the selected source package context. '
                'Source game package files must be available; no drive-wide or target-game search was performed.'
            )
        variants = []
        for package, row in matches:
            export, _ = cache.export(reader, [str(package)], int(row['guid'], 16), emit=emit, cancel=cancel)
            suffix = '.csv' if row['type'] == 'dtbl' else '.json'
            documents = [p for p in export.rglob('*' + suffix) if '.port-reports' not in p.parts]
            for document in documents:
                try:
                    names = registry_names(document)
                except ValueError:
                    continue
                variants.append((names, document, package, row))
        if not variants:
            raise ValueError(
                'No supported ordered camo registry could be decoded from source DTBL/TXLS/SET/STGS assets'
            )
        # A settings texture array may contain additional valid suffix entries
        # absent from an older menu datatable. Admit only identical common prefixes.
        variants.sort(key=lambda row: len(row[0]), reverse=True)
        canonical = [_texture_identity(name) for name in variants[0][0]]
        for candidate in variants[1:]:
            other = [_texture_identity(name) for name in candidate[0]]
            if other != canonical[: len(other)]:
                raise ValueError(
                    'Conflicting source camo order across DTBL/TXLS/settings registries; refusing to guess'
                )
        names, registry, owner, row = variants[0]
        provenance = {
            'registry_package': str(owner),
            'registry_guid': row['guid'],
            'registry_type': row['type'],
            'registry_candidates': [
                {'type': r[3]['type'], 'layers': len(r[0]), 'path': str(r[1])} for r in variants
            ],
            'reconciliation': 'Identical order or exact prefixes; longest authored texture array retained',
        }

    else:
        registry = Path(registry).resolve(strict=True)
        names = registry_names(registry)
    requested = []
    local = {}
    owners = []
    need_consolidated = False
    for index, name in enumerate(names):
        _cancel(cancel)
        source = Path(name)
        if not source.is_absolute():
            source = registry.parent / source
        if source.is_file() and source.suffix.lower() == '.dds':
            local[index] = source.resolve()
            continue
        route = _texture_identity(name)
        if route is None:
            raise ValueError('Missing absolute camo DDS source: ' + name)
        guid = asset_path_guid(route)
        stem = Path(route).stem.casefold()
        choices = [package for (_, family), (_, package) in families.items() if family == stem]
        if len(choices) > 1:
            raise ValueError(
                'Multiple source package directories own camo ' + stem + '; refusing to mix installations'
            )
        requested.append((index, route, guid))
        if choices:
            owners.extend(choices)
        else:
            need_consolidated = True
    owners = list(dict.fromkeys(owners))
    if requested:
        # If textures are in consolidated packages rather than individual camo
        # packages, include only explicitly selected owners and the registry owner.
        scope = (
            owners
            if not need_consolidated
            else list(
                dict.fromkeys(
                    [
                        *owners,
                        *selected,
                        *([Path(provenance['registry_package'])] if provenance.get('registry_package') else []),
                    ]
                )
            )
        )
        if not scope:
            raise ValueError('No source packages can supply the registry texture dependencies')
        inventory, _ = cache.inventory(reader, list(map(str, scope)), emit=emit, cancel=cancel)
        lookup = {int(row['guid'], 16): row for row in inventory if row['type'] == 'txtr'}
        missing = [route for _, route, guid in requested if guid not in lookup]
        if missing:
            raise ValueError('Source camo texture packages are missing: ' + ', '.join(missing[:8]))
        exports = cache.prefetch(
            reader,
            list(map(str, scope)),
            [guid for _, _, guid in requested],
            inventory=inventory,
            emit=emit,
            cancel=cancel,
        )
        exported = {}
        for root in exports:
            report = root / '.port-reports/exported-assets.json'
            data = json.loads(report.read_text(encoding='utf-8-sig'))
            for row in data['assets']:
                if row.get('type') != 'txtr':
                    continue
                name = str(row.get('name', '')).replace('\\', '/')
                path = (root / name).with_suffix('.dds').resolve()
                if not path.is_relative_to(root.resolve()):
                    raise ValueError('Exported camo texture path leaves its source root')
                if path.is_file():
                    exported[int(row['guid'], 16)] = path
        for index, route, guid in requested:
            if guid not in exported:
                raise ValueError('Exact camo texture export missing DDS: ' + route)
            local[index] = exported[guid]
    descriptor = workspace / 'camo-palette.json'
    document = {
        'schema': 'resource-camo-palette-v1',
        'layers': [{'sourceIndex': i, 'path': str(local[i])} for i in range(len(names))],
    }
    descriptor.write_text(json.dumps(document, indent=2))
    receipt = {
        'schema': 'resource-camo-source-acquisition-v1',
        **provenance,
        'registry': str(registry),
        'palette': str(descriptor),
        'layers': len(names),
        'texture_packages': list(map(str, owners)),
        'cache': cache.summary(),
        'order': 'Source datatable row order; no filename/numeric sorting',
    }
    (workspace / 'receipt.json').write_text(json.dumps(receipt, indent=2))
    if emit:
        message = f'Automatically acquired {len(names)} ordered camo layers from source packages.'
        emit({'kind': 'log', 'message': message})
    return descriptor, receipt
