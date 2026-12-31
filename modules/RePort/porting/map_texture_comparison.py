"""Job-local DDS provenance and isolated RPAK readback for installed map conversions."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)
import rut_scratch  # noqa: E402


from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import hashlib
import json
import functools
import tempfile

LEDGER = 'texture-ledger.json'


def _ledger_entry(path):
    data = path.read_bytes()
    return dict(
        bytes=len(data),
        sha256=hashlib.sha256(data).hexdigest(),
        head=data[:148].hex(),
        body_sha256=hashlib.sha256(memoryview(data)[128:]).hexdigest(),
    )


def release_textures(stage):
    """Record every loose stage DDS identity, then delete the payload.

    The packed RPak/StarPak copies stay authoritative; later comparison reads the
    ledger instead of keeping a second loose copy of every texture on disk."""
    stage = Path(stage).resolve(strict=True)
    ledger = stage / LEDGER
    rows = json.loads(ledger.read_text(encoding='utf-8'))['files'] if ledger.is_file() else {}
    import universal_resources

    paths = sorted(p for p in stage.rglob('*') if p.suffix.lower() == '.dds' and p.is_file() and not p.is_symlink())
    # Each worker holds one whole DDS; admit workers by the largest file and free RAM.
    largest = max((p.stat().st_size for p in paths), default=0)
    workers = universal_resources.pool_workers(None, len(paths), worker_mib=largest // (1 << 20) + 1)
    with ThreadPoolExecutor(max_workers=max(1, workers)) as pool:
        for path, entry in zip(paths, pool.map(_ledger_entry, paths)):
            rows[path.relative_to(stage).as_posix()] = entry
    temporary = ledger.with_suffix('.tmp')
    temporary.write_text(json.dumps(dict(schema='resource-texture-ledger-v1', files=rows)), encoding='utf-8')
    rut_scratch.replace(temporary, ledger)
    released = 0
    for path in paths:
        released += rows[path.relative_to(stage).as_posix()]['bytes']
        path.unlink()
    _ledger_rows.cache_clear()
    return dict(files=len(paths), bytes=released)


@functools.lru_cache(maxsize=None)
def _ledger_rows(ledger):
    return json.loads(Path(ledger).read_text(encoding='utf-8'))['files']


def _recorded(path):
    path = Path(path).resolve()
    for parent in path.parents:
        ledger = parent / LEDGER
        if ledger.is_file():
            entry = _ledger_rows(str(ledger)).get(path.relative_to(parent).as_posix())
            if entry is not None:
                return entry
    raise FileNotFoundError(f'Texture {path} is neither present nor recorded in a {LEDGER}')


def _digest(path):
    if not path.is_file():
        return _recorded(path)['sha256']
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def _identity(path):
    """Return (sha256, size, first 148 bytes, sha256 of bytes after the 128-byte DDS header)."""
    if path.is_file():
        data = path.read_bytes()
        body = hashlib.sha256(memoryview(data)[128:]).hexdigest()
        return hashlib.sha256(data).hexdigest(), len(data), data[:148], body
    entry = _recorded(path)
    return entry['sha256'], entry['bytes'], bytes.fromhex(entry['head']), entry['body_sha256']


def _exports(report):
    files = {f['path']: f['sha256'] for f in report.get('files', [])}
    for asset in report.get('assets', []):
        if asset.get('type') != 'txtr' or asset.get('skipped'):
            continue
        names = [f for f in asset.get('generated_files', []) if f.lower().endswith('.dds')]
        if len(names) == 1 and names[0] in files:
            yield names[0], files[names[0]], dict(package=asset['package'], guid=asset['guid'])


def _routes(directory, read):
    from resource_model.identity import asset_guid

    manifest = read(directory / 'build.json')
    assets = (directory / 'assets').resolve(strict=True)
    if Path(manifest['assetsDir']).resolve(strict=True) != assets:
        raise ValueError('Texture manifest points outside its stage')
    result = {}
    for entry in manifest['files']:
        if entry.get('_type') != 'txtr':
            continue
        name = entry['_path']
        guid = int(str(entry['$guid']), 16) if '$guid' in entry else asset_guid(name)
        if guid in result or '..' in Path(name).parts or Path(name).anchor:
            raise ValueError('Ambiguous or unsafe texture build route')
        result[guid] = name
    return assets, result


def _world(root, read, receipts):
    import universal_resources

    receipt = root / 'troot/resource-export.json'
    receipts.append(str(receipt))
    providers = {}
    for _, digest, owner in _exports(read(receipt)):
        providers.setdefault(digest, []).append(owner)
    assets, routes = _routes(root / 'convert-materials', read)
    # The converter renames the original DDS by material slot. Bind by the
    # staged input bytes before opening the target. Preserve equal-byte aliases.
    workers = universal_resources.pool_workers(None, max(1, len(routes)), worker_mib=8)
    with ThreadPoolExecutor(max_workers=workers) as pool:
        hashes = pool.map(_digest, ((assets / name).with_suffix('.dds') for name in routes.values()))
        return {
            guid: dict(route=routes[guid], sha256=h, providers=providers[h], origin='world')
            for guid, h in zip(routes, hashes)
            if h in providers
        }


def _models(root, read, receipts):
    directories = list((root / 'porting').glob('ported_assets_*/build.json'))
    if len(directories) != 1:
        raise ValueError('Expected one model port build manifest')
    directory = directories[0].parent
    assets, routes = _routes(directory, read)
    plans = read(directory / 'preflight-deduplication.json')['planned_dds_assets']
    planned = {plan['route']: Path(plan['source']) for plan in plans}
    sources = {}
    for file in read(directory / 'report.json')['source_export_receipts']:
        path = Path(file).resolve(strict=True)
        if not path.is_relative_to(directory.resolve()):
            raise ValueError('External model source receipt')
        receipts.append(str(path))
        for name, digest, owner in _exports(read(path)):
            sources.setdefault(path.parent / name, {}).setdefault(digest, []).append(owner)
    # Some VMT dependencies retain explicit IDs and bypass route deduplication.
    # Join those against the original native exports by GUID.
    direct = {}
    for matches in sources.values():
        for digest, providers in matches.items():
            for owner in providers:
                direct.setdefault(int(owner['guid'], 16), {}).setdefault(digest, []).append(owner)
    result = {}
    for guid, route in routes.items():
        if route in planned:
            matches = sources.get(planned[route], {})
            if len(matches) == 1:
                digest, providers = next(iter(matches.items()))
                result[guid] = dict(route=route, sha256=digest, providers=providers, origin='model')
        elif guid in direct:
            if len(direct[guid]) == 1:
                digest, providers = next(iter(direct[guid].items()))
                result[guid] = dict(route=route, sha256=digest, providers=providers, origin='model')
        else:
            # Generated, VMT and proxy assets may only have a build input.
            # Do not claim original game provenance for those comparisons.
            path = (assets / route).with_suffix('.dds')
            digest = _digest(path)
            if not route.startswith('texture/resource_shared/') or Path(route).stem == digest:
                result[guid] = dict(
                    route=route, sha256=digest, providers=[], origin='build-only', build_input=str(path)
                )
    return result


def _environment(root, read, receipts):
    receipt = root / 'environment-assets/environment-assets.json'
    receipts.append(str(receipt))
    for binding in read(receipt)['bindings']:
        name = Path(binding['packed_name'])
        if name.anchor or '..' in name.parts:
            raise ValueError('Unsafe environment texture route')
    return {
        int(b['packed_guid'], 16): dict(
            route=b['packed_name'],
            sha256=b['source_dds_sha256'],
            providers=[dict(package=b['source_package'], asset=b['source_asset'])],
            origin='environment',
        )
        for b in read(receipt)['bindings']
        if b.get('source_dds_sha256')
    }


def _legacy_equivalent(original, exported, expected):
    return _legacy_fourcc(original, exported, expected) is not None


def _legacy_fourcc(original, exported, expected):
    """Source FourCC when only the header changed to DX10, else None.

    Accept only equivalent 2D UNORM storage with identical compressed blocks."""
    digest, size, head, body = _identity(original)
    after = exported.read_bytes()
    from porting_core import shader_module

    dds = shader_module('dds_header')
    try:
        before, now = dds.parse(head), dds.parse(after)
    except ValueError:
        return None  # an unreadable header is never equivalent
    equivalent = (
        before.marker != dds.DX10
        and before.format in {71, 80, 83}
        and digest == expected
        and now.marker == dds.DX10
        and head[12:32] == after[12:32]
        and now.single_2d
        and (now.format, now.alpha_mode) == (before.format, before.alpha_mode)
        and before.single_2d
        and body == hashlib.sha256(memoryview(after)[now.offset :]).hexdigest()
    )
    return head[84:88].decode('ascii') if equivalent else None


def _readback(packages, ids, directory, emit, cancel, read):
    import port_packages
    from research_argv import command
    from porting_core import host_executable

    host = host_executable()
    selection = [arg for guid in ids for arg in ('--guid', guid)]
    report = directory / 'export.json'
    args = [
        str(host),
        'export',
        *map(str, packages),
        *selection,
        '--out',
        str(directory / 'dds'),
        '--report',
        str(report),
    ]
    port_packages.run_external(
        command(args, directory / 'export.argv.json'), directory, directory / 'export.log', emit, cancel
    )
    result = read(report)
    targets = {}
    for name, digest, owner in _exports(result):
        key = int(owner['guid'], 16)
        if key in targets or Path(name).anchor or '..' in Path(name).parts:
            raise ValueError('Duplicate or unsafe target texture export')
        targets[key] = (digest, directory / 'dds' / name)
    if not result.get('passed') or len(ids) != len(targets) or {int(g, 16) for g in ids} != targets.keys():
        raise ValueError('Incomplete native texture readback')
    return targets


def compare_map(isolations, output, cache, read, emit, cancel):
    if not isolations:
        return None
    first = Path(isolations[0][0]).resolve()
    root = first.parent.parent.parent
    world = root / 'convert-materials/private/asset-isolation.json'
    stages = {
        world: _world,
        root / 'isolate-package/asset-isolation.json': _models,
        root / 'environment-assets/private/asset-isolation.json': _environment,
    }
    if (
        first != world
        or not (root / 'troot/resource-export.json').is_file()
        or any(Path(path).resolve() not in stages for path, _ in isolations)
    ):
        return None
    rows, receipts = [], []
    batches = 0
    output = output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    for path, receipt in isolations:
        path = Path(path).resolve()
        assets = [i for i in receipt['identities'] if i['type'] == 'txtr']
        if not assets:
            continue
        if cancel is not None and cancel.is_set():
            raise InterruptedError('Texture comparison cancelled')
        packages = [path.parent / f['path'] for f in receipt['files'] if f['path'].lower().endswith('.rpak')]
        if not packages or any(not p.resolve(strict=True).is_relative_to(path.parent.resolve()) for p in packages):
            raise ValueError('Expected contained isolated package files')
        if emit:
            emit(
                dict(
                    kind='log',
                    message=f'Checking {len(assets)} texture payloads in {len(packages)} package(s)',
                    verbose=False,
                )
            )
        originals = stages[path](root, read, receipts)
        for start in range(0, len(assets), 8192):
            group = assets[start : start + 8192]
            with tempfile.TemporaryDirectory(dir=output, prefix='dds-') as tmp:
                targets = _readback(packages, [a['private_guid'] for a in group], Path(tmp), emit, cancel, read)
                batches += 1
                for asset in group:
                    source = originals.get(int(asset['source_guid'], 16))
                    digest, exported = targets[int(asset['private_guid'], 16)]
                    row = dict(
                        name=asset['private_name'],
                        source=source,
                        status='failed',
                        cache_hit=False,
                        target=dict(package=str(packages[0]), guid=asset['private_guid'], sha256=digest),
                    )
                    if source is None:
                        row['error'] = 'Missing or ambiguous source route in job receipts'
                    elif source['sha256'] == digest:
                        row['status'] = 'unchanged'
                    elif source['origin'] in ('environment', 'build-only'):
                        path_in = (
                            Path(source['build_input'])
                            if 'build_input' in source
                            else (root / 'environment-assets/assets' / source['route']).with_suffix('.dds')
                        )
                        fourcc = _legacy_fourcc(path_in, exported, source['sha256'])
                        if fourcc:
                            row.update(status='unchanged', header_conversion=f'{fourcc} to DX10 UNORM')
                        else:
                            row['status'] = 'changed'
                    else:
                        row['status'] = 'changed'
                    rows.append(row)
    summary = {k: sum(row['status'] == k for row in rows) for k in ('unchanged', 'changed', 'failed')}
    report = dict(
        schema='resource-map-texture-comparison-v1',
        rows=rows,
        summary=summary,
        cache_hits=0,
        native_provider_batches=batches,
        native_exported_textures=len(rows),
        build_only=sum((r['source'] or {}).get('origin') == 'build-only' for r in rows),
        runtime_render_validation=False,
        scope='Native DDS all-mip readback against job receipts or identified build-only inputs. '
        'Equivalent BC1/4/5 headers are flagged. No runtime rendering claim.',
    )
    destination = output / 'texture-comparison.json'
    destination.write_text(json.dumps(report, indent=2), encoding='utf-8')
    return dict(
        status='partial' if summary['failed'] else 'complete',
        report=str(destination),
        summary=summary,
        build_only=report['build_only'],
        cache_hits=0,
        cache=str(cache),
        source_export_receipts=receipts,
        blocking=False,
        scope=report['scope'],
    )
