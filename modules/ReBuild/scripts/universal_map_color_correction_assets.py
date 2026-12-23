"""Recover genuine authored legacy RAW LUTs through the native ReSearch."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


from pathlib import Path, PurePosixPath
import universal_project as graph
from universal_map_environment_assets import _read, _sha, _write, _run


def _exported(receipt, package, name):
    receipt = Path(receipt)
    if not receipt.is_file():
        return None
    data = _read(receipt, 4 * 1024**2)
    if data.get('schema') != 'resource-explorer-export-v1' or data.get('passed') is False:
        return None
    rows = [
        a
        for a in data.get('assets', [])
        if a.get('name') == name and Path(a.get('package', '')).resolve() == package and not a.get('skipped')
    ]
    if len(rows) != 1:
        return None
    files = [
        f
        for f in data.get('files', [])
        if f.get('path') in rows[0].get('generated_files', []) and f.get('path') == name
    ]
    if len(files) != 1:
        return None
    file = (receipt.parent / name).resolve()
    if (
        not file.is_relative_to(receipt.parent.resolve())
        or not file.is_file()
        or file.stat().st_size != files[0]['bytes']
        or _sha(file) != files[0]['sha256']
    ):
        return None
    return file, receipt


def _retained(package, name):
    selected = graph.active_project_path()
    if selected is None or not selected.is_file():
        return None
    identity = graph._path_id(package)
    with graph.query(selected) as view:
        jobs = view.jobs(module='retriever', status='passed', input_artifact=identity, reverse=True)
    for job in jobs:
        for root in job.get('declaredOutputs', []):
            found = _exported(Path(root) / 'resource-export.json', package, name)
            if found:
                return found
    return None


def constant_global_grade(rows):
    controls = [
        dict((k.casefold(), v) for k, v in row['source_properties'])
        for row in rows
        if row['classname'] == 'color_correction'
    ]
    expected = {
        'maxweight': 1.0,
        'minfalloff': -1.0,
        'maxfalloff': -1.0,
        'fadeinduration': 0.0,
        'fadeoutduration': 0.0,
        'startdisabled': 0.0,
    }
    try:
        return len(controls) == 1 and all(float(controls[0][k]) == v for k, v in expected.items())
    except (KeyError, TypeError, ValueError):
        return False


def prepare(bootstrap_path, inventory_path, output, host, source_profile=None, target_profile=None):
    if bool(source_profile) != bool(target_profile):
        raise ValueError('Select both source and target color-correction profiles')
    bootstrap_path = Path(bootstrap_path).resolve(strict=True)
    inventory_path = Path(inventory_path).resolve(strict=True)
    bootstrap = _read(bootstrap_path)
    inventory = _read(inventory_path, 64 * 1024**2)
    if (
        bootstrap.get('schema') != 'resource-map-world-bootstrap-entities-v1'
        or inventory.get('schema') != 'resource-explorer-inventory-v1'
    ):
        raise ValueError('Color LUT assets need source bootstrap and native provider inventory')
    source_sha = bootstrap['source_sha256']
    required = {}
    for row in bootstrap.get('deferred_entities', []):
        if row.get('classname') != 'color_correction':
            continue
        values = dict(row['source_properties'])
        name = values.get('filename', '')
        member = PurePosixPath(name)
        if member.is_absolute() or '..' in member.parts or '\\' in name or ':' in name or not name.endswith('.raw'):
            raise ValueError('Authored color LUT must use a relative legacy RAW filename')
        required.setdefault(name, []).append(row['entity'])
    if not required:
        raise ValueError('Source map has no authored color-correction LUT references')
    out = Path(output).resolve()
    if out.exists() or not out.parent.is_dir():
        raise ValueError('Color LUT assets require fresh output')
    out.mkdir()
    files = []
    bindings = []
    conversions = []
    controller = None
    native_profile = 's3-legacy-raw32-rgb8'
    if target_profile:
        from universal_map_color_correction_conversion import profile

        target_data = profile(_read(Path(target_profile).resolve(strict=True), 1024**2))
        controller = target_data.get('controller')
        expected_route = 'hdr33' if target_data['storage']['format'].startswith('raw-hdr33') else 'legacy32'
        if (
            not isinstance(controller, dict)
            or controller.get('classname') != 'color_correction'
            or controller.get('filename_key') != 'filename'
            or controller.get('runtime_route') != expected_route
        ):
            raise ValueError(
                'Selected LUT target profile lacks the measured color_correction filename/controller route'
            )
        if target_data.get('applicability', {}).get('constant_full_weight_only'):
            if not constant_global_grade(bootstrap.get('deferred_entities', [])):
                raise ValueError(
                    'This endpoint-only HDR adapter requires one authored global constant full-weight grade'
                )
        native_profile = target_data['id']
    # Resolve every provider first, then run the missing ReSearch exports concurrently
    # (each owns its folder and log); LUTs are still converted and recorded in sorted order.
    resolved, exports = [], []
    for ordinal, (name, entities) in enumerate(sorted(required.items())):
        providers = {
            str(Path(a['package']).resolve())
            for a in inventory['assets']
            if a.get('name') == name and a.get('type') == 'raw'
        }
        if len(providers) != 1:
            raise ValueError('Authored LUT provider absent or ambiguous: ' + name)
        package = Path(next(iter(providers)))
        found = _retained(package, name)
        destination = None
        if found is None:
            destination = out / ('source-' + str(ordinal))
            exports.append(
                (
                    [host, 'export', package, '--match', name, '--out', destination],
                    out / ('export-' + str(ordinal) + '.log'),
                )
            )
        resolved.append((ordinal, name, entities, package, found, destination))
    if exports:
        from concurrent.futures import ThreadPoolExecutor
        from universal_resources import pool_workers

        with ThreadPoolExecutor(max_workers=max(1, pool_workers(None, len(exports), worker_mib=512))) as pool:
            for _ in pool.map(lambda job: _run(*job), exports):
                pass
    for ordinal, name, entities, package, found, destination in resolved:
        if found is None:
            found = _exported(destination / 'resource-export.json', package, name)
        if found is None:
            raise ValueError('Native ReSearch did not retain the exact authored LUT')
        source, receipt = found
        if source.stat().st_size != 32**3 * 3:
            raise ValueError('Source LUT is outside measured native legacy32-cube RGB8 profile')
        original = source
        original_sha = _sha(original)
        conversion = None
        if source_profile:
            from universal_map_color_correction_conversion import convert

            conversion = convert(source, source_profile, target_profile, out / ('converted-' + str(ordinal)))
            source = Path(conversion['output']['path'])
            conversions.append(
                dict(
                    path=str(out / ('converted-' + str(ordinal)) / 'color-correction-conversion.json'),
                    sha256=_sha(out / ('converted-' + str(ordinal)) / 'color-correction-conversion.json'),
                )
            )
        digest = _sha(source)
        extension = '.raw_hdr' if source.suffix == '.raw_hdr' else '.raw'
        target = 'materials/correction/mrvn/' + source_sha[:16] + '/' + digest[:16] + extension
        files.append(
            dict(
                source_path=str(source),
                runtime_path=target,
                bytes=source.stat().st_size,
                sha256=digest,
                source_package=str(package),
                source_member=name,
                export_receipt=str(receipt),
                original_source_path=str(original),
                original_source_sha256=original_sha,
            )
        )
        bindings.append(dict(source_filename=name, target_filename=target, entities=entities))
    report = dict(
        schema='resource-map-color-correction-assets-v1',
        source_sha256=source_sha,
        source_bootstrap=dict(path=str(bootstrap_path), sha256=_sha(bootstrap_path)),
        provider_inventory=dict(path=str(inventory_path), sha256=_sha(inventory_path)),
        files=files,
        bindings=bindings,
        inputs={
            path: digest
            for row in files
            for path, digest in (
                (row['source_path'], row['sha256']),
                (row['original_source_path'], row['original_source_sha256']),
            )
        },
        native_profile=native_profile,
        controller=controller,
        conversions=conversions,
        lut_transformed=any(_read(c['path'])['lut_transformed'] for c in conversions),
        runtime_verified=False,
        native_evidence='1405AA830 routes .raw to render-context legacy LoadLookup; 1403A91A0 requires 98304 bytes and '
                        '32-cube RGB8; .raw_hdr is a distinct 33-cube format',
    )
    _write(out / 'color-correction-assets.json', report)
    return report | dict(output=str(out / 'color-correction-assets.json'))
