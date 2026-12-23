"""Exact source-content model bindings from native conversion receipts.

No mesh/physics parsing or conversion happens here. Existing Universal Tool
codecs own conversion and native validation; this module joins their receipts.
"""

from pathlib import Path
import hashlib
import json
import re

MAX_FILE_BYTES = (1 << 64) - 1


def _hash(path):
    path = Path(path).resolve(strict=True)
    if not path.is_file() or path.stat().st_size > MAX_FILE_BYTES:
        raise ValueError('Binding payload exceeds regular-file budget')
    digest = hashlib.sha256()
    count = 0
    before = path.stat()
    with path.open('rb') as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b''):
            count += len(chunk)
            if count > MAX_FILE_BYTES:
                raise ValueError('Binding payload grew beyond budget')
            digest.update(chunk)
    after = path.stat()
    if (before.st_size, before.st_mtime_ns, before.st_ino) != (after.st_size, after.st_mtime_ns, after.st_ino):
        raise ValueError('Binding payload changed during read')
    return digest.hexdigest(), count


def _read(path):
    path = Path(path).resolve(strict=True)
    if not path.is_file():
        raise ValueError('Binding receipt is missing')
    value = json.loads(path.read_text(encoding='utf-8-sig'))
    if not isinstance(value, dict):
        raise ValueError('Binding receipt must be an object')
    return path, value


def _route(value):
    if not isinstance(value, str) or not value or len(value) > 32767:
        raise ValueError('Asset route must be bounded text')
    value = value.replace('\\', '/')
    if value.startswith('/') or ':' in value or any(x in ('', '.', '..') for x in value.split('/')):
        raise ValueError('Asset route must stay relative')
    return value


def build_model_bindings(recovery, source_models, conversion_receipts, *, target_manifest=None):
    """Bind every recovered requirement by source SHA, preserving unresolved rows.

    source_models is an explicit asset-route -> exported source-file mapping.
    conversion_receipts are original converter conversion.json files. Optional
    target_manifest restricts admission to actually merged/packaged model routes.
    Receipt-local model payloads must still match converter SHA/size records.
    """
    if not isinstance(recovery, dict) or recovery.get('schema') not in (
        'resource-bsp-recovery-v1',
        'resource-map-source-inventory-v1',
    ):
        raise ValueError('Expected native BSP recovery or source inventory')
    source_sha = recovery.get('source_sha256', '')
    if not re.fullmatch('[0-9a-f]{64}', source_sha):
        raise ValueError('Recovery needs source identity')
    # map-bsp-inventory lists sprp13 dictionary routes. Full recovery also
    # includes entity partitions and per-instance provenance.
    required = recovery.get(
        'models' if recovery['schema'] == 'resource-map-source-inventory-v1' else 'required_model_paths'
    )
    if not isinstance(required, list) or not isinstance(source_models, dict):
        raise ValueError('Expected model requirements and a resolution dictionary')
    if not isinstance(conversion_receipts, list):
        raise ValueError('Expected a list of converter receipts')
    allowed = None
    manifest_identity = None
    manifest_assets = None
    if target_manifest is not None:
        path, m = _read(target_manifest)
        allowed = {_route(x['_path']) for x in m.get('files', []) if x.get('_type') == 'mdl_'}
        manifest_identity = dict(path=str(path), sha256=_hash(path)[0])
        manifest_assets = Path(m.get('assetsDir', 'assets'))
        if not manifest_assets.is_absolute():
            manifest_assets = path.parent / manifest_assets
        manifest_assets = manifest_assets.resolve(strict=True)
    candidates = {}
    receipt_identities = []
    for raw in conversion_receipts:
        path, d = _read(raw)
        if (
            d.get('schema') != 1
            or d.get('target') not in ('Apex Season 3', 'Apex ' + 'S3')
            or not isinstance(d.get('output_map'), dict)
        ):
            raise ValueError('Unsupported native converter receipt')
        receipt_identities.append(dict(path=str(path), sha256=_hash(path)[0]))
        jobs = d.get('plan', {}).get('jobs', [])
        if not isinstance(jobs, list):
            raise ValueError('Expected a list of conversion jobs')
        for job in jobs:
            if job.get('role') != 'model':
                continue
            identity = job.get('identity')
            digest = job.get('source_sha256', '')
            if not isinstance(identity, str) or not re.fullmatch('[0-9a-f]{64}', digest):
                raise ValueError('Model producer has no exact identity')
            target = _route(d['output_map'].get(identity))
            if not target.lower().endswith('.rmdl'):
                raise ValueError('Model producer has no RMDL target')
            if allowed is not None and target not in allowed:
                continue
            output = d.get('outputs', {}).get(target)
            if not isinstance(output, dict):
                raise ValueError('Target output lacks native digest receipt')
            actual = (path.parent / target).resolve(strict=True)
            if not actual.is_relative_to(path.parent):
                raise ValueError('Target leaves converter output root')
            actual_sha, size = _hash(actual)
            if (actual_sha, size) != (output.get('sha256'), output.get('size')):
                raise ValueError('Converted model payload is stale')
            if manifest_assets is not None:
                final = (manifest_assets / target).resolve(strict=True)
                if not final.is_relative_to(manifest_assets) or _hash(final) != (actual_sha, size):
                    raise ValueError('Merged model payload differs from native conversion receipt')
                actual = final
            detail = d.get('jobs', {}).get(identity, {})
            row = dict(
                source_sha256=digest,
                source_identity=identity,
                target_model=target,
                target_file=str(actual),
                target_sha256=actual_sha,
                conversion_receipt=str(path),
                collision=detail.get('report', {}).get('collision_conversion'),
                physics=[],
            )
            if d.get('effective_options', {}).get('omit_physics'):
                row['physics_omitted'] = True
            if row['collision'] is not None:
                collision = row['collision']
                offset = collision.get('offset')
                count = collision.get('bytes')
                if (
                    type(offset) is not int
                    or type(count) is not int
                    or offset < 0
                    or count < 0
                    or offset > size
                    or count > size - offset
                ):
                    raise ValueError('Native collision receipt range exceeds converted model')
                with actual.open('rb') as stream:
                    stream.seek(offset)
                    payload = stream.read(count)
                if len(payload) != count:
                    raise ValueError('Native collision payload changed extent')
                row['collision_range'] = dict(
                    offset=offset,
                    bytes=count,
                    sha256=hashlib.sha256(payload).hexdigest(),
                    profile=collision.get('profile'),
                    source_query_bit_exact=collision.get('source_query_bit_exact', False),
                )
            for route, record in detail.get('outputs', {}).items():
                if not route.lower().endswith('.phy'):
                    continue
                route = _route(route)
                phy = (path.parent / route).resolve(strict=True)
                if not phy.is_relative_to(path.parent):
                    raise ValueError('Physics leaves converter output root')
                physha, physize = _hash(phy)
                if (physha, physize) != (record.get('sha256'), record.get('size')):
                    raise ValueError('Converted physics payload is stale')
                row['physics'].append(
                    dict(
                        route=route,
                        path=str(phy),
                        sha256=physha,
                        bytes=physize,
                        native_binding=detail.get('report', {}).get('native_physics_binding'),
                    )
                )
            old = candidates.get(digest)
            if old and (old['target_model'], old['target_sha256']) != (target, actual_sha):
                raise ValueError('Multiple target producers for one exact source hash')
            candidates[digest] = row
    resolved = {}
    hash_cache = {}
    for route, path in source_models.items():
        key = _route(route).lower()
        path = Path(path).resolve(strict=True)
        if path not in hash_cache:
            hash_cache[path] = _hash(path)[0]
        if key in resolved and resolved[key] != hash_cache[path]:
            raise ValueError('Conflicting source providers for route')
        resolved[key] = hash_cache[path]
    rows = []
    for route in required:
        key = _route(route).lower()
        digest = resolved.get(key)
        entry = candidates.get(digest)
        # models/dev/ are editor-only helpers that the games never ship (see universal_map_models).
        row = dict(
            model=route,
            status=(
                'resolved'
                if entry
                else ('editor-only' if route.replace('\\', '/').lower().startswith('models/dev/') else 'unresolved')
            ),
            source_sha256=digest,
            reason=(
                ''
                if entry
                else ('No admitted converted source hash' if digest else 'No explicit exported source provider')
            ),
        )
        if entry:
            row['binding'] = entry
        rows.append(row)
    instances = []
    by_route = {_route(x['model']).lower(): x for x in rows}
    for instance in recovery.get('static_prop_instances', []):
        copy = dict(instance)
        binding = by_route.get(_route(instance['model']).lower())
        copy['model_binding_status'] = binding['status'] if binding else 'unresolved'
        if binding and binding.get('binding'):
            copy['source_model_sha256'] = binding['source_sha256']
            copy['target_model'] = binding['binding']['target_model']
        instances.append(copy)
    return dict(
        schema='resource-map-model-bindings-v1',
        source_sha256=source_sha,
        target_manifest=manifest_identity,
        conversion_receipts=receipt_identities,
        required_models=rows,
        model_usage=recovery.get('model_usage', []),
        static_prop_instances=instances,
        complete=all(x['status'] == 'resolved' for x in rows),
        engine_ready=False,
        scope='Exact content identity and native receipt linkage; world collision transforms/query fidelity not '
              'validated',
    )


def bind_private_model_providers(bindings, isolation_receipt, native_export_receipt):
    """Compose source conversion lineage with hash-checked private native exports."""
    if bindings.get('schema') != 'resource-map-model-bindings-v1':
        raise ValueError('Expected source-linked model bindings')
    receipt_path, receipt = _read(isolation_receipt)
    export_path, exported = _read(native_export_receipt)
    if receipt.get('schema') != 'resource-map-asset-isolation-v1':
        raise ValueError('Expected native isolation receipt')
    if (
        exported.get('schema') != 'resource-explorer-export-v1'
        or exported.get('passed') is not True
        or exported.get('mode') != 'native'
        or exported.get('skippedAssetCount') != 0
    ):
        raise ValueError('Expected complete successful native export')
    files = receipt.get('files')
    identities = receipt.get('identities')
    if not isinstance(files, list) or not 1 <= len(files) <= 3 or not isinstance(identities, list):
        raise ValueError('Private package receipt exceeds bounded profile')
    packages = set()
    for item in files:
        name = _route(item.get('path'))
        if '/' in name:
            raise ValueError('Private package files require basenames')
        path = (receipt_path.parent / name).resolve(strict=True)
        if not path.is_relative_to(receipt_path.parent) or _hash(path) != (item.get('sha256'), item.get('bytes')):
            raise ValueError('Private package bytes differ from receipt')
        if name.lower().endswith('.rpak'):
            packages.add(path)
    aliases = {}
    for item in identities:
        if item.get('type') != 'mdl_':
            continue
        source = _route(item.get('source_name'))
        target = _route(item.get('private_name'))
        guid = item.get('private_guid', '')
        if not target.lower().endswith('.rmdl') or not re.fullmatch('[0-9a-f]{16}', guid) or source in aliases:
            raise ValueError('Invalid or ambiguous private model identity')
        aliases[source] = (target, guid)
    assets = exported.get('assets')
    records = exported.get('files')
    if not isinstance(assets, list) or not isinstance(records, list):
        raise ValueError('Native export receipt exceeds bounded profile')
    model_assets = {}
    for item in assets:
        if item.get('type') != 'mdl_':
            continue
        route = _route(item.get('name'))
        if (
            route in model_assets
            or item.get('version') != 10
            or item.get('skipped')
            or item.get('nativeExport') is not True
        ):
            raise ValueError('Invalid or duplicate native model export')
        if Path(item.get('package', '')).resolve(strict=True) not in packages:
            raise ValueError('Native export came from a different private package')
        model_assets[route] = item
    exported_files = {}
    for item in records:
        route = _route(item.get('path'))
        if route in exported_files:
            raise ValueError('Duplicate native export file')
        exported_files[route] = item
    # Do not mutate the caller on refusal; source and converter identities remain explicit.
    result = json.loads(json.dumps(bindings))
    for row in result['required_models']:
        if row.get('status') != 'resolved':
            continue
        binding = row['binding']
        source_route = _route(binding['target_model'])
        if source_route not in aliases:
            raise ValueError('Converted model absent from private package')
        route, guid = aliases[source_route]
        asset = model_assets.get(route)
        if (
            not asset
            or asset.get('guid', '').lower().removeprefix('0x') != guid
            or route not in asset.get('generated_files', [])
        ):
            raise ValueError('Private model identity differs from native readback')
        record = exported_files.get(route)
        if not record:
            raise ValueError('Private model has no native output hash')
        actual = (export_path.parent / route).resolve(strict=True)
        if not actual.is_relative_to(export_path.parent):
            raise ValueError('Private model leaves export root')
        digest, size = _hash(actual)
        if (digest, size) != (record.get('sha256'), record.get('bytes')):
            raise ValueError('Private native model export is stale')
        collision = binding.get('collision_range')
        if collision is not None:
            offset, count = collision.get('offset'), collision.get('bytes')
            if (
                type(offset) is not int
                or type(count) is not int
                or offset < 0
                or count < 0
                or offset > size
                or count > size - offset
            ):
                raise ValueError('Private model collision range exceeds native payload')
            with actual.open('rb') as stream:
                stream.seek(offset)
                payload = stream.read(count)
            if len(payload) != count or hashlib.sha256(payload).hexdigest() != collision.get('sha256'):
                raise ValueError('Private model collision bytes differ from converter lineage')
        binding.update(
            converted_target_model=source_route,
            converted_target_file=binding['target_file'],
            converted_target_sha256=binding['target_sha256'],
            target_model=route,
            target_file=str(actual),
            target_sha256=digest,
            private_guid=guid,
        )
    by_route = {_route(row['model']).lower(): row for row in result['required_models']}
    for instance in result.get('static_prop_instances', []):
        row = by_route.get(_route(instance['model']).lower())
        if row and row.get('status') == 'resolved':
            instance['target_model'] = row['binding']['target_model']
    result['private_package'] = dict(
        path=str(receipt_path),
        sha256=_hash(receipt_path)[0],
        native_export_receipt=str(export_path),
        native_export_sha256=_hash(export_path)[0],
        files=files,
    )
    return result
