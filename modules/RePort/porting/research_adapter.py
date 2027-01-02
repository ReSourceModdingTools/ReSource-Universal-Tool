"""Porting boundary for the bundled native ReSource ReSearch.

Uses the native CLI report contracts, not the historical reader protocol.
Exports retain exact GUID ownership and hash-bound source versions. Validation
checks structure and supported native payload readback, not GPU/game parity.
The host is supplied by the Universal Tool, never by a saved external override.
"""

from concurrent.futures import ThreadPoolExecutor
from contextvars import copy_context
from pathlib import Path
import collections
import csv
import json

import package_listings
import port_packages as packages
import rut_pack_time
import rut_paths
import rut_scratch


def _run(args, work, log, emit, cancel):
    from research_argv import command

    args = command(args, log.with_suffix('.argv.json'))
    return packages.run_external(args, work, log, emit, cancel)


def _json(path, schema):
    if not path.is_file():
        raise ValueError('Missing ReSearch report: ' + str(path))
    data = json.loads(path.read_text(encoding='utf-8-sig'))
    if not isinstance(data, dict) or data.get('schema') != schema:
        raise ValueError('Unexpected ReSearch report schema.')
    return data


# What ReSearch writes beside the assets of an export: its report, and what a rig or a model refers to.
RECEIPTS = {
    'resource-export.json': ('resource-explorer-export-v1',),
    '.references.json': ('resource-rig-references-v1', 'resource-studio-model-references-v1'),
}


def is_export_receipt(path):
    for ending, schemas in RECEIPTS.items():
        if path.name.casefold().endswith(ending):
            for schema in schemas:
                try:
                    _json(path, schema)
                except (OSError, ValueError, RecursionError):
                    continue
                return True
    return False


def _inventory(host, inputs, work, emit, cancel):
    work = Path(rut_scratch.make('inventory-', work))  # several lists are made side by side
    path = work / 'inventory.json'
    _run([host, 'list', *inputs, '--list', path], work, work / 'inventory.log', emit, cancel)
    return _json(path, 'resource-explorer-inventory-v1')['assets']


def _source_inventory(host, inputs, work, emit, cancel):
    """The same of source packages. An RPAK is listed once, until it changes, whatever asks for it next."""
    if any(path.suffix.casefold() != '.rpak' for path in inputs):
        return _inventory(host, inputs, work, emit, cancel)
    return package_listings.listed(host, inputs, lambda lacking: _inventory(host, lacking, work, emit, cancel))


def _providers(rows, inputs):
    """({GUID: the row of the package that supplies it}, {GUID: the number of that input}, the GUIDs with more than 1).

    A patch lists the assets of its base again, and packages of 2 levels can hold the same asset. As in the game, the
    newest patch counts, and of 2 other packages the one with the newer created time.
    """
    named, best, shared = {}, {}, set()
    for number, path in enumerate(inputs):
        named.setdefault(Path(path).name.casefold(), []).append(number)
    times = [rut_pack_time.read(path) if Path(path).suffix.casefold() == '.rpak' else 0 for path in inputs]
    exact = {str(path).casefold(): number for number, path in enumerate(inputs)}
    for row in rows:
        if not row.get('guid') or not (guid := int(row['guid'], 16)):
            continue
        package = row.get('package') or row['file_name']
        holders = named.get(Path(package).name.casefold(), ())
        number = exact.get(str(Path(package)).casefold(), holders[0] if len(holders) == 1 else None)
        if number is None:
            raise ValueError(f'2 source packages are called {Path(package).name}. Keep 1 of them.' if holders
                             else f'{Path(package).name} is not one of the source packages.')
        family, revision = packages.package_revision(inputs[number])
        families = best.setdefault(guid, {})
        if families:
            shared.add(guid)
        if family not in families or revision > families[family][0]:
            families[family] = (revision, times[number], -number, row)
    chosen = {guid: max(found.values(), key=lambda one: one[1:3]) for guid, found in best.items()}
    return {guid: one[3] for guid, one in chosen.items()}, {guid: -one[2] for guid, one in chosen.items()}, shared


def _guid(value):
    if isinstance(value, bool):
        raise ValueError('Invalid selected asset GUID.')
    number = int(value, 0) if isinstance(value, str) else int(value)
    if not 0 < number <= 0xFFFFFFFFFFFFFFFF:
        raise ValueError('Selected GUID is zero or out of range.')
    return number


def _evidence(exported, staged, published):
    """Bind only type-correct primary files, never a model's rig companion."""
    extensions = {
        'shdr': '.msw',
        'shds': '.msw',
        'txtr': '.dds',
        'matl': '.json',
        'mdl_': '.rmdl',
        'arig': '.rrig',
        'aseq': '.rseq',
        'stgs': '.json',
        'stlt': '.json',
        'dtbl': '.csv',
        'txan': '.txan',
        'anir': '.anir',
    }

    real = packages.real_paths()

    def inspect_asset(asset):
        if asset.get('skipped'):
            raise ValueError('ReSearch could not export a selected dependency: ' + asset.get('skipReason', 'unknown'))
        extension = extensions.get(asset['type'])
        records = []
        if extension:
            for name in asset['generated_files']:
                source = real(staged / name)
                if not source.is_relative_to(staged) or source.is_symlink():
                    raise ValueError('ReSearch file ownership leaves its export directory.')
                if source.suffix.lower() != extension:
                    continue
                key = str(published / source.relative_to(staged))
                metadata = dict(
                    type=asset['type'], version=asset['version'], guid=asset['guid'], sha256=packages._sha256(source)
                )
                records.append((key, metadata, name))
        return records

    files = {}
    for records in packages._map_io(inspect_asset, exported['assets']):
        for key, metadata, name in records:
            if key in files and files[key] != metadata:
                raise ValueError('Conflicting source-version ownership for ' + name)
            files[key] = metadata
    return files


def _name_selector(value):
    if not isinstance(value, str) or not value.startswith('name:'):
        raise ValueError('Expected an exact VPK name selector.')
    name = value[5:].replace('\\', '/').casefold()
    if (
        not name
        or name.startswith('/')
        or ':' in name
        or '..' in name.split('/')
        or any(ord(ch) < 32 for ch in name)
        or any(ch in name for ch in '*?,')
    ):
        raise ValueError('Unsafe or wildcard VPK asset name.')
    return name


def _extract_names(host, inputs, selectors, output_dir, emit, cancel, inventory):
    """VPK assets have path identities; they do not have RPak GUIDs."""
    if not inputs or any(p.suffix.casefold() != '.vpk' for p in inputs):
        raise ValueError('Name selectors require explicitly supplied VPK packages.')
    names = sorted({_name_selector(value) for value in selectors})
    output = Path(output_dir).resolve()
    if output.exists() and (not output.is_dir() or any(output.iterdir())):
        raise ValueError('ReSearch extraction requires a fresh empty output directory.')
    with packages._short_workspace() as work:
        rows = inventory if inventory is not None else _inventory(host, inputs, work, emit, cancel)
        routes = {}
        selected = set(names)
        for row in rows:
            original = row.get('asset_name') or row.get('name', '')
            route = original.replace('\\', '/').casefold()
            if route in selected:
                routes.setdefault(route, []).append(original)
        args = [str(host), 'export', *map(str, inputs)]
        for name in names:
            if len(routes.get(name, ())) != 1:
                raise ValueError('Requested VPK name is absent or ambiguous.')
            args.extend(['--name-exact', routes[name][0]])
        staged, receipt = work / 'export', work / 'export.json'
        _run([*args, '--out', staged, '--report', receipt], work, work / 'export.log', emit, cancel)
        report = _json(receipt, 'resource-explorer-export-v1')
        actual = collections.Counter(asset['name'].replace('\\', '/').casefold() for asset in report['assets'])
        if not report.get('passed') or actual != collections.Counter(names):
            raise ValueError('ReSearch VPK export differs from the exact selected names.')
        evidence = {}
        for asset in report['assets']:
            if asset.get('skipped') or not asset.get('generated_files'):
                raise ValueError('ReSearch did not export a selected VPK asset.')
            for name in asset['generated_files']:
                file = (staged / name).resolve(strict=True)
                if not file.is_relative_to(staged.resolve()) or file.is_symlink():
                    raise ValueError('VPK file ownership leaves its export directory.')
                evidence[str(output / file.relative_to(staged.resolve()))] = {
                    'type': asset['type'],
                    'version': asset['version'],
                    'guid': None,
                    'name': asset['name'],
                    'sha256': packages._sha256(file),
                }
        reports = staged / '.port-reports'
        reports.mkdir(exist_ok=True)
        (reports / 'retriever-export.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
        (reports / 'exported-assets.json').write_text(
            json.dumps(
                {
                    'schema': 'resource-port-export-v1',
                    'assets': [{k: a[k] for k in ('guid', 'type', 'version', 'name')} for a in report['assets']],
                },
                indent=2,
            ),
            encoding='utf-8',
        )
        (reports / 'source-evidence.json').write_text(
            json.dumps({'schema': 'resource-port-source-evidence-v1', 'files': evidence}, indent=2), encoding='utf-8'
        )
        if packages._cancelled(cancel):
            raise RuntimeError('Port cancelled.')
        created = packages._publish_tree(staged, output)
        try:
            packages.load_source_evidence(output)
        except Exception:
            for file in created:
                file.unlink(missing_ok=True)
            raise
    return output


def extract(host, inputs, guids, output_dir, emit=None, cancel=None, inventory=None, *, graph=None):
    inputs = [Path(p).resolve(strict=True) for p in inputs]
    guids = list(guids)
    if any(isinstance(value, str) and value.startswith('name:') for value in guids):
        return _extract_names(host, inputs, guids, output_dir, emit, cancel, inventory)
    values = sorted({_guid(g) for g in guids})
    if not inputs or not values or any(not p.is_file() for p in inputs):
        raise ValueError('Choose source packages and at least one exact GUID.')
    output = Path(output_dir).resolve()
    if output.exists() and (not output.is_dir() or any(output.iterdir())):
        raise ValueError('ReSearch extraction requires a fresh empty output directory.')
    # One inventory load and one export load for the whole dependency closure.
    with packages._short_workspace() as work:
        rows = inventory
        if not rows or any('dependencies' not in row for row in rows):
            rows = _source_inventory(host, inputs, work, emit, cancel)
        lookup, places, shared = _providers(rows, inputs)
        for value in values:
            if value not in lookup:
                raise ValueError(f'The asset 0x{value:016x} is in none of the source packages.')
        if graph is not None:
            graph.update(lookup)
        available, missing, pending = set(), set(), list(values)
        while pending:
            value = pending.pop()
            if value in available or value in missing:
                continue
            if value not in lookup:
                missing.add(value)
                continue
            available.add(value)
            pending.extend(
                _guid(d)
                for d in lookup[value]['dependencies']
                if isinstance(d, str) and d.lower().startswith('0x') and int(d, 16)
            )
        # Only the packages that the assets come from are opened.
        used = sorted({places[value] for value in available})
        inputs = [inputs[number] for number in used]
        order = {number: place for place, number in enumerate(used, 1)}
        args = [str(host), 'export', *map(str, inputs), '--with-dependencies']
        for value in values:
            args.extend(['--guid', f'0x{value:016x}'])
        if missing or shared & available:
            # Native strict closure export correctly refuses unresolved references.
            # Offline template inspection can still export the available bytes:
            # select that exact available graph, retain every unresolved GUID in
            # its receipt, and let conversion preflight require actual inputs.
            # An asset that 2 packages hold is taken from the 1 chosen above.
            # This does not mark the missing references verified or fabricate them.
            args = [str(host), 'export', *map(str, inputs)]
            for value in sorted(available):
                args.extend(['--guid', f'0x{value:016x}@{order[places[value]]}'])
        if missing:
            packages._emit(
                emit, f'ReSearch retained {len(missing)} unresolved external references in its export receipt.'
            )
        staged, receipt = work / 'export', work / 'export.json'
        _run([*args, '--out', staged, '--report', receipt], work, work / 'export.log', emit, cancel)
        report = _json(receipt, 'resource-explorer-export-v1')
        actual = {_guid(a['guid']) for a in report['assets'] if a.get('guid')}
        if not report.get('passed') or not set(values).issubset(actual):
            raise ValueError('ReSearch export omitted a selected GUID.')
        if not report.get('files'):
            raise ValueError('ReSearch produced no exported files.')
        report['unresolvedDependencyGuids'] = [f'0x{value:016x}' for value in sorted(missing)]
        report['dependencyClosureComplete'] = not missing
        from research_interchange import normalize_materials, normalize_textures

        with ThreadPoolExecutor(1) as pool:
            textures = pool.submit(copy_context().run, normalize_textures, staged, report['assets'])
            report['materialInterchange'] = normalize_materials(staged, report['assets'])
            report['textureInterchange'] = textures.result()
        changed = (*report['textureInterchange'], *report['materialInterchange'])
        packages.hash_ahead(packages.tree_files(staged), {staged / c['path']: c['interchangeSha256'] for c in changed})
        evidence = _evidence(report, staged.resolve(), output)
        reports = staged / '.port-reports'
        reports.mkdir(exist_ok=True)
        (reports / 'retriever-export.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
        # Existing authored rig/model ownership validators use this strict,
        # reader-independent four-field contract. Preserve it without copying
        # the old reader's exporter or guessing generated-file ownership.
        ownership = {
            'schema': 'resource-port-export-v1',
            'assets': [{key: asset[key] for key in ('guid', 'type', 'version', 'name')} for asset in report['assets']],
        }
        (reports / 'exported-assets.json').write_text(json.dumps(ownership, indent=2), encoding='utf-8')
        (reports / 'source-evidence.json').write_text(
            json.dumps({'schema': 'resource-port-source-evidence-v1', 'files': evidence}, indent=2), encoding='utf-8'
        )
        if packages._cancelled(cancel):
            raise RuntimeError('Port cancelled.')
        # The files are moved whole, or copied and compared: the hashes above still hold.
        packages._publish_tree(staged, output)
    packages._emit(emit, f'ReSource ReSearch exported {len(values)} selected assets and their available dependencies.')
    return output


def validate(host, rpak, report_dir, expected_assets=None, emit=None, cancel=None):
    rpak = Path(rpak).resolve(strict=True)
    destination = Path(report_dir).resolve()
    report = packages.inspect_rpak(rpak)
    with packages._short_workspace() as work:
        rows = _inventory(host, [rpak], work, emit, cancel)
        log = packages.run_external(
            [host, 'validate', rpak, '--payloads'], work, work / 'retriever-validation.log', emit, cancel, answer=True
        )
        native = json.loads(log)
        if (
            native.get('schema') != 'resource-explorer-validation-v1'
            or not native.get('passed')
            or not native.get('assets')
            or native.get('assetPayloadsChecked') != native['assets']
        ):
            destination.mkdir(parents=True, exist_ok=True)
            failure = destination / 'retriever-payload-failure.json'
            native['unsupportedInventory'] = [row for row in rows if not row.get('nativeExport')]
            failure.write_text(json.dumps(native, indent=2), encoding='utf-8')
            raise ValueError(
                'ReSearch could not read back every packed asset payload; '
                'validation remains incomplete. Details: ' + str(failure)
            )
        if report['asset_count'] is not None and len(rows) != report['asset_count']:
            raise ValueError('ReSearch inventory count differs from the RPAK asset table.')
        if expected_assets is not None:
            if isinstance(expected_assets, dict):
                expected, explicit = packages.expected_asset_graph(expected_assets)
                actual = {_guid(row['guid']): row['type'] for row in rows}
                if len(actual) != len(rows) or actual != expected:
                    raise ValueError('Packed GUIDs or types differ from the manifest and automatically added assets.')
                report.update(declared_assets=explicit, **packages.implicit_asset_counts(expected_assets, expected))
            else:
                expected = list(expected_assets)
                if len(rows) != len(expected):
                    raise ValueError('Packed asset count differs from the manifest.')
                if all(isinstance(a, dict) and '_type' in a for a in expected):
                    if collections.Counter(a['_type'] for a in expected) != collections.Counter(
                        a['type'] for a in rows
                    ):
                        raise ValueError('Packed asset types differ from the manifest.')
            profiles = packages.asset_inspection.asset_versions(report['version'])
            for asset in report['assets']:
                if asset['type'] in profiles and asset['version'] != profiles[asset['type']]:
                    raise ValueError('Packed version differs from the selected schema: ' + asset['type'])
        with (work / 'inventory.csv').open('w', encoding='utf-8', newline='') as stream:
            writer = csv.writer(stream)
            writer.writerow(['type', 'guid', 'file_name', 'asset_name'])
            writer.writerows([a['type'], a['guid'], rpak.name, a['name']] for a in rows)
        local = {a['guid'] for a in rows}
        unresolved = []
        with (work / 'dependencies.csv').open('w', encoding='utf-8', newline='') as stream:
            writer = csv.writer(stream)
            for row in rows:
                missing = [d for d in row['dependencies'] if d not in local]
                writer.writerow([row['name'], *[d + ('*' if d not in local else '') for d in row['dependencies']]])
                if missing:
                    unresolved.append(','.join([row['name'], *missing]))
        report.update(
            valid=True,
            inventory=str(destination / 'inventory.csv'),
            assets_loaded=len(rows),
            dependency_report=str(destination / 'dependencies.csv'),
            external_references=unresolved,
            verifier='ReSource ReSearch',
            scope=native['scope'],
            gpuVisualParityChecked=False,
            warning='Native payload readback does not prove typed semantic or in-game visual parity; external '
                'dependencies need matching target packages.',
        )
        (work / 'package-validation.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
        packages._publish_tree(work, destination)
    packages._emit(emit, f'ReSource ReSearch read back {len(rows)} packed asset payloads.')
    return report


def extract_template_graphs(host, inputs, selections, emit=None, cancel=None):
    """Export a GUID union once, then retain only each template's own dependencies."""
    import shutil

    graph = {}
    with packages._short_workspace() as work:
        shared = extract(host, inputs, selections, work / 'union', emit, cancel, graph=graph)
        evidence = packages.load_source_evidence(shared)
        by_guid = {}
        for raw, meta in evidence.items():
            by_guid.setdefault(_guid(meta['guid']), []).append((Path(raw), meta))
        for guid, destination in selections.items():
            pending, visited, files = [_guid(guid)], set(), {}
            while pending:
                current = pending.pop()
                if current in visited or current not in graph:
                    continue
                visited.add(current)
                pending.extend(
                    _guid(d)
                    for d in graph[current]['dependencies']
                    if isinstance(d, str) and d.lower().startswith('0x') and int(d, 16)
                )
                for source, meta in by_guid.get(current, ()):
                    target = destination / source.relative_to(shared)
                    target.parent.mkdir(parents=True, exist_ok=True)
                    files[str(target)] = meta
                    for member in (source, source.with_suffix('.uber'), source.with_suffix('.json')):
                        if member.is_file():
                            shutil.copyfile(member, target.with_suffix(member.suffix))
            reports = destination / '.port-reports'
            reports.mkdir(parents=True, exist_ok=True)
            (reports / 'source-evidence.json').write_text(
                json.dumps(dict(schema='resource-port-source-evidence-v1', files=files)), encoding='utf-8'
            )


_HOST = None


def install(path):
    """The running program reads the packages of this process, whatever path a saved setting names."""
    global _HOST
    _HOST = Path(path).resolve()


def host(chosen=None):
    path = Path(_HOST or chosen or rut_paths.HOST)
    if not path.is_file():
        raise ValueError(f'ReSearch is missing: {path}')
    return path
