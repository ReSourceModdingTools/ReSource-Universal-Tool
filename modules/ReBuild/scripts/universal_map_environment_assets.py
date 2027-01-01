"""Original map-environment texture dependency packing through existing Tool modules."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import rut_paths
from map_naming import is_map_name
from pathlib import Path
import argparse
import hashlib
import importlib.util
import json
import private_names
import re
import shutil
import subprocess
import struct
import sys

HERE = Path(__file__).resolve().parents[3]


def _vtf_sampling(path):
    path = Path(path).resolve(strict=True)
    with path.open('rb') as stream:
        header = stream.read(80)
    if len(header) < 64 or header[:4] != b'VTF\0':
        raise ValueError('Environment source texture lacks its original VTF header')
    major, minor = struct.unpack_from('<II', header, 4)
    flags = struct.unpack_from('<I', header, 20)[0]
    return dict(
        path=str(path),
        sha256=_sha(path),
        version=[major, minor],
        flags=flags,
        flags_hex=f'{flags:08x}',
        width=struct.unpack_from('<H', header, 16)[0],
        height=struct.unpack_from('<H', header, 18)[0],
        image_format=struct.unpack_from('<I', header, 52)[0],
        mips=header[56],
        srgb_flag=bool(flags & 0x40),
    )


def _read(path, cap=None):
    path = Path(path).resolve(strict=True)
    if not path.is_file() or path.is_symlink() or (cap is not None and path.stat().st_size > cap):
        raise ValueError('Environment asset input is not a regular file: ' + str(path))
    return json.loads(path.read_text(encoding='utf-8-sig'))


def _sha(path):
    digest = hashlib.sha256()
    with Path(path).open('rb') as stream:
        for data in iter(lambda: stream.read(1024 * 1024), b''):
            digest.update(data)
    return digest.hexdigest()


def _write(path, value):
    with Path(path).open('x', encoding='utf-8') as stream:
        json.dump(value, stream, indent=2, allow_nan=False)
        stream.write('\n')


def _run(arguments, log):
    from universal_pipeline import configured_timeout

    with Path(log).open('xb') as stream:
        result = subprocess.run(
            [str(x) for x in arguments],
            stdin=subprocess.DEVNULL,
            stdout=stream,
            stderr=subprocess.STDOUT,
            timeout=configured_timeout('subprocessTimeoutSeconds'),
            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
        )
    if result.returncode:
        raise ValueError('Environment asset Tool stage failed; see ' + str(log))


def prepare(request, host):
    # Reuse our original GUID routine and the SAME packing backend as the GUI.
    shader_root = (Path(__file__).resolve().parents[3] / 'modules/RePort/porting/shader_tool/converter-prototype')
    sys.path.insert(0, str(shader_root))
    from import_cut_color_skn import pak_path_guid

    packing_root = (Path(__file__).resolve().parents[3] / 'modules/RePackage/packing')
    sys.path.insert(0, str(packing_root))
    spec = importlib.util.spec_from_file_location('environment_manifest_core', packing_root / 'manifest_core.py')
    packing = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(packing)
    bootstrap_path = Path(request['bootstrap']).resolve(strict=True)
    bootstrap = _read(bootstrap_path)
    source_sha = bootstrap.get('source_sha256', '')
    if bootstrap.get('schema') != 'resource-map-world-bootstrap-entities-v1' or not re.fullmatch(
        '[a-f0-9]{64}', source_sha
    ):
        raise ValueError('Environment dependencies need the source-bound bootstrap receipt')
    map_name = request['map']
    if not is_map_name(map_name):
        raise ValueError('Choose a bounded native map name')
    output = Path(request['out']).resolve()
    if output.exists() or not output.parent.is_dir():
        raise ValueError('Environment assets require a fresh output folder')
    inventory = _read(request['inventory'])
    if inventory.get('schema') != 'resource-explorer-inventory-v1' or not isinstance(inventory.get('assets'), list):
        raise ValueError('Environment dependencies need the native ReSearch inventory')
    by_guid = {}
    by_name = {}
    for asset in inventory['assets']:
        if asset.get('type') == 'txtr':
            by_guid.setdefault(int(asset['guid'], 16), []).append(asset)
        elif asset.get('type') == 'vtf':
            by_name.setdefault(asset['name'].replace('\\', '/').lower(), []).append(asset)
    dependencies = {}
    rows = bootstrap.get('deferred_entities', []) + bootstrap.get('selected_entities', [])
    for row in rows:
        # Native environment assembly reads the source name before rebinding it.
        for key, value in row.get('source_properties', row.get('target_properties', [])):
            if key != 'cloudmask' or not value:
                continue
            runtime = value.replace('\\', '/').strip('/')
            if not runtime.isascii() or ':' in runtime or '..' in runtime.split('/') or len(runtime) > 1024:
                raise ValueError('Invalid source environment texture route')
            candidates = []
            for template in ('texture/{}.rpak', '{}.rpak', '{}'):
                route = template.format(runtime)
                for asset in by_guid.get(pak_path_guid(route), []):
                    candidates.append((template, route, asset))
            originals = by_name.get(('materials/' + runtime + '.vtf').lower(), [])
            if originals:
                # The original VTF supplies both the DDS input and loose fallback.
                candidates = [('vtf', asset['name'], asset) for asset in originals]
            unique = {
                (str(Path(a['package']).resolve()), str(a.get('guid') or a['name']).lower()): (t, r, a)
                for t, r, a in candidates
            }
            if len(unique) != 1:
                tried = ', '.join(
                    f'{pak_path_guid(t.format(runtime)):016x}' for t in ('texture/{}.rpak', '{}.rpak', '{}')
                )
                raise ValueError(
                    f'Environment texture {runtime} has {len(unique)} exact native providers; candidate GUIDs {tried}'
                )
            template, route, asset = next(iter(unique.values()))
            # Exact GUID selects the source. Packing below creates and binds a
            # canonical private target route independently of its source spelling.
            dependency = dependencies.setdefault(
                runtime,
                dict(
                    source_runtime_name=runtime,
                    source_guid=f'{int(asset["guid"], 16):016x}' if asset.get('guid') else None,
                    source_asset=asset['name'],
                    source_type=asset['type'],
                    source_package=asset['package'],
                    entities=[],
                ),
            )
            dependency['entities'].append(row['entity'])
    if not dependencies:
        raise ValueError('No unbound environment cloud-mask dependencies are present')
    if len(dependencies) > 64:
        raise ValueError('Environment texture dependency budget exceeded')
    output.mkdir()
    asset_root = output / 'assets'
    asset_root.mkdir()
    by_package = {}
    for row in dependencies.values():
        by_package.setdefault(row['source_package'], []).append(row)
    # Every export writes its own folder and log, so all ReSearch exports (DDS and
    # original VTF, every package) run concurrently; results are consumed in package order.
    plan, exports = [], []
    for ordinal, (package, selected) in enumerate(by_package.items()):
        export = output / ('source-' + str(ordinal))
        args = [host, 'export', package, '--out', export, '--dds', '--threads', '2']
        for row in selected:
            args += (
                ['--guid', '0x' + row['source_guid']] if row['source_guid'] else ['--name-exact', row['source_asset']]
            )
        exports.append((args, output / ('export-' + str(ordinal) + '.log')))
        original_vtfs = [row for row in selected if row['source_type'] == 'vtf']
        raw_export = output / ('source-vtf-' + str(ordinal))
        if original_vtfs:
            raw_args = [host, 'export', package, '--out', raw_export, '--threads', '2']
            for row in original_vtfs:
                raw_args += ['--name-exact', row['source_asset']]
            exports.append((raw_args, output / ('export-vtf-' + str(ordinal) + '.log')))
        plan.append((selected, export, original_vtfs, raw_export))
    if (porting := str(rut_paths.ROOT / 'modules/RePort/porting')) not in sys.path:
        sys.path.append(porting)
    from resource_model.concurrency import ProgramPool

    rut_paths.bootstrap()
    sys.path.append(porting + '/shader_tool/converter-prototype')
    from batch_work_cache import original_name

    with ProgramPool(name='export') as pool:
        for _ in pool.map(lambda job: _run(*job), exports):
            pass
    for selected, export, original_vtfs, raw_export in plan:
        receipt = _read(export / 'resource-export.json')
        if not receipt.get('passed'):
            raise ValueError('Native environment texture export was incomplete')
        if original_vtfs:
            for row in original_vtfs:
                original = (raw_export / row['source_asset']).resolve(strict=True)
                if not original.is_relative_to(raw_export.resolve()):
                    raise ValueError('Native environment VTF escaped its export')
                row['source_vtf_sampling'] = _vtf_sampling(original)
        for row in selected:
            actual = [
                a
                for a in receipt.get('assets', [])
                if (
                    int(a['guid'], 16) == int(row['source_guid'], 16)
                    if row['source_guid']
                    else a['name'].replace('\\', '/').lower() == row['source_asset'].replace('\\', '/').lower()
                )
            ]
            if len(actual) != 1 or actual[0].get('type') != row['source_type']:
                raise ValueError('Selected environment dependency is not the exact exported texture')
            names = [name for name in actual[0].get('generated_files', []) if name.lower().endswith('.dds')]
            if len(names) != 1:
                raise ValueError('Environment texture export must produce one original DDS')
            source = (export / names[0]).resolve(strict=True)
            if not source.is_relative_to(export.resolve()):
                raise ValueError('Environment DDS escapes its export')
            source_sha256 = _sha(source)
            # An original texture is named by its pixels, a converted VTF by the VTF.
            vtf = (raw_export / row['source_asset']).read_bytes() if row['source_type'] == 'vtf' else None
            name = private_names.digest('texture', 'vtf', hashlib.sha256(vtf).hexdigest()) if vtf else original_name(source.read_bytes())
            relative = 'texture/resource_environment/' + name + '.dds'
            destination = asset_root / relative
            destination.parent.mkdir(parents=True, exist_ok=True)
            if not destination.exists():
                shutil.copyfile(source, destination)
            elif _sha(destination) != source_sha256:
                raise ValueError('2 different environment textures have the name ' + name)
            row.update(
                source_dds_sha256=source_sha256, packed_name=str(Path(relative).with_suffix('.rpak')).replace('\\', '/')
            )
            row['packed_guid'] = f'{pak_path_guid(row["packed_name"]):016x}'
    state = packing.initial()
    state.update(
        name='resource_environment_' + source_sha[:12],
        assetsDir=str(asset_root),
        outputDir=str(output / 'packed'),
        streamFileMandatory='paks/Win64/environment.starpak',
        streamFileOptional='paks/Win64/environment_optional.starpak',
    )
    packing.add(state, [str(p) for p in asset_root.rglob('*.dds')])
    state = packing.run(state, {'action': 'build'})
    _write(output / 'packing-state.json', state)
    if state.get('errors') or state.get('buildExitCode') != 0:
        raise ValueError('Native environment texture packing failed: ' + state.get('buildLogPath', ''))
    import universal_maps

    isolated = output / 'private'
    if universal_maps.main(
        ['isolate-package', state['builtRpak'], '--map-name', map_name + '_env', '--out', str(isolated)], host
    ):
        raise ValueError('Native environment texture isolation failed')
    receipt_path = isolated / 'asset-isolation.json'
    isolation = _read(receipt_path)
    identities = {r['source_guid'].lower().removeprefix('0x'): r for r in isolation['identities']}
    bindings = []
    for row in dependencies.values():
        private = identities.get(row['packed_guid'])
        if not private or private.get('type') != 'txtr':
            raise ValueError('Environment private package lost its exact texture identity')
        name = private['private_name']
        if not name.startswith('texture/') or not name.endswith('.rpak'):
            raise ValueError('Unexpected native private texture route')
        bindings.append(
            dict(
                row,
                field='cloudmask',
                target_runtime_name=name[8:-5],
                private_guid=private['private_guid'],
                private_name=name,
            )
        )
    files = []
    for row in isolation['files']:
        path = isolated / row['path']
        files.append(dict(path=str(path), bytes=path.stat().st_size, sha256=_sha(path)))
    contract = dict(
        schema='resource-map-environment-assets-v1',
        map=map_name,
        source_sha256=source_sha,
        source_bootstrap=dict(path=str(bootstrap_path), sha256=_sha(bootstrap_path)),
        isolation_receipt=dict(path=str(receipt_path), sha256=_sha(receipt_path)),
        files=files,
        bindings=bindings,
        runtime_verified=False,
    )
    _write(output / 'environment-assets.json', contract)
    return contract


def ensure_vtf_contract(environment_assets_path, output_parent):
    """Retain native named-texture VTF metadata alongside its private TXTR."""
    assets_path = Path(environment_assets_path).resolve(strict=True)
    assets = _read(assets_path)
    if assets.get('schema') != 'resource-map-environment-assets-v1':
        raise ValueError('Environment VTF closure requires its actual asset producer')
    files = []
    for binding in assets['bindings']:
        source = binding.get('source_vtf_sampling')
        if source is None:
            if binding.get('source_type') == 'vtf':
                raise ValueError('Environment native VTF was not retained by its producer')
            continue
        path = Path(source['path']).resolve(strict=True)
        actual = _vtf_sampling(path)
        if any(
            actual.get(key) != source.get(key) for key in ('sha256', 'flags', 'width', 'height', 'image_format', 'mips')
        ):
            raise ValueError('Retained native environment VTF changed')
        name = binding['target_runtime_name']
        if not re.fullmatch(r'[A-Za-z0-9_/-]{1,1024}', name) or '..' in name.split('/'):
            raise ValueError('Unsafe private environment texture runtime name')
        files.append(
            dict(
                path=str(path),
                bytes=path.stat().st_size,
                sha256=actual['sha256'],
                runtime_path='materials/' + name + '.vtf',
                source_runtime_name=binding['source_runtime_name'],
                target_runtime_name=name,
                private_guid=binding['private_guid'],
            )
        )
    if not files:
        return None
    identity = _sha(assets_path)
    output = Path(output_parent).resolve() / ('environment-vtf-' + identity[:20])
    output.mkdir(parents=True, exist_ok=True)
    path = output / 'environment-vtf.json'
    report = dict(
        schema='resource-map-environment-vtf-v1',
        map=assets['map'],
        source_sha256=assets['source_sha256'],
        environment_assets=dict(path=str(assets_path), sha256=identity),
        vtf_files=files,
        native_consumer='Named CTexture cache misses load materials/<runtime name>.vtf before binding the private TXTR',
        source_bytes_unchanged=True,
        engine_ready=False,
    )
    if path.exists():
        if _read(path) != report:
            raise ValueError('Cached environment VTF closure differs from its producer')
    else:
        _write(path, report)
    return str(path)


def main(argv, host):
    if len(argv) == 1:
        request = _read(argv[0])
        if request.get('action') == 'record-vtf-sampling':
            argv = ['record-vtf-sampling', request['contract'], request['raw_export']]
    if argv and argv[0] == 'record-vtf-sampling':
        if len(argv) != 3:
            raise ValueError('record-vtf-sampling requires CONTRACT.json RAW_EXPORT_FOLDER')
        path = Path(argv[1]).resolve(strict=True)
        contract = _read(path)
        folder = Path(argv[2]).resolve(strict=True)
        for binding in contract['bindings']:
            if binding.get('source_type') == 'vtf':
                source = (folder / binding['source_asset']).resolve(strict=True)
                if not source.is_relative_to(folder):
                    raise ValueError('Environment VTF source escapes export')
                binding['source_vtf_sampling'] = _vtf_sampling(source)
        path.write_text(json.dumps(contract, indent=2, allow_nan=False) + '\n', encoding='utf-8')
        print(json.dumps(contract, allow_nan=False))
        return 0
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('request')
    args = parser.parse_args(argv)
    result = prepare(_read(args.request), host)
    print(json.dumps(result, allow_nan=False))
    return 0
