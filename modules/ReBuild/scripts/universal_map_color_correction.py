"""Preserve authored source color-correction controls and genuine LUT assets."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import copy
import hashlib
import json
from pathlib import Path, PurePosixPath
from universal_map_tf2_s3_entities import text_budget


def _verified_json(reference):
    path = Path(reference['path'])
    if path.stat().st_size > 1024**2:
        raise ValueError('Oversized color-correction conversion metadata')
    raw = path.read_bytes()
    if hashlib.sha256(raw).hexdigest() != reference.get('sha256'):
        raise ValueError('Color-correction conversion metadata changed')
    return json.loads(raw)


def _validate_hdr(assets, bootstrap, files):
    from universal_map_color_correction_assets import constant_global_grade
    from universal_map_color_correction_conversion import SCHEMA, Lut, profile

    if not constant_global_grade(bootstrap.get('deferred_entities', [])):
        raise ValueError('HDR33 requires a single constant full-weight global grade')
    conversions = assets.get('conversions', [])
    if len(conversions) != 1 or len(files) != 1:
        raise ValueError('HDR33 requires exactly one LUT and its conversion receipt')
    row = files[0]
    receipt = _verified_json(conversions[0])
    if (
        receipt.get('schema') != SCHEMA
        or receipt.get('source', {}).get('sha256') != row.get('original_source_sha256')
        or not row.get('original_source_sha256')
        or receipt.get('output', {}).get('sha256') != row['sha256']
    ):
        raise ValueError('HDR33 conversion lineage differs from selected LUT')
    target = profile(_verified_json(receipt['target_profile']))
    if (
        target['storage']['format'] != 'raw-hdr33-r10g10b10a2'
        or target.get('controller') != assets.get('controller')
        or row['bytes'] != 4 + 4 * 33**3
    ):
        raise ValueError('HDR33 payload or controller differs from conversion profile')
    Lut(Path(row['source_path']).read_bytes(), target)


def prepare(bootstrap_path, assets_path, output, *, original_bootstrap=None):
    bootstrap_path = Path(bootstrap_path).resolve(strict=True)
    assets_path = Path(assets_path).resolve(strict=True)
    if bootstrap_path.stat().st_size + assets_path.stat().st_size > text_budget():
        raise ValueError('Color-correction metadata exceeds the available memory')
    raw = bootstrap_path.read_bytes()
    asset_raw = assets_path.read_bytes()
    bootstrap = json.loads(raw)
    assets = json.loads(asset_raw)
    if (
        bootstrap.get('schema') != 'resource-map-world-bootstrap-entities-v1'
        or assets.get('schema') != 'resource-map-color-correction-assets-v1'
    ):
        raise ValueError('Color correction requires source bootstrap and genuine LUT assets')
    # Direct environment assembly adjusts the factory census and sky order
    # after asset recovery. Verify the pinned input and the actual grade rows.
    pinned = raw
    if original_bootstrap is not None:
        pinned = Path(original_bootstrap).read_bytes()
        original = json.loads(pinned)

        def grades(doc):
            return [
                (r['entity'], r['source_properties'])
                for r in doc['deferred_entities']
                if r['classname'] == 'color_correction'
            ]

        if original['source_sha256'] != bootstrap['source_sha256'] or grades(original) != grades(bootstrap):
            raise ValueError('Adapted bootstrap changed source color correction')
    if (
        assets.get('source_sha256') != bootstrap['source_sha256']
        or assets.get('source_bootstrap', {}).get('sha256') != hashlib.sha256(pinned).hexdigest()
    ):
        raise ValueError('LUT assets belong to a different source or bootstrap')
    bindings = {}
    for row in assets.get('bindings', []):
        source, target = row['source_filename'], row['target_filename']
        if source in bindings:
            raise ValueError('Ambiguous color-correction source filename')
        for value in (source, target):
            path = PurePosixPath(value)
            if (
                path.is_absolute()
                or '..' in path.parts
                or '\\' in value
                or ':' in value
                or not value.lower().endswith(('.raw', '.raw_hdr'))
            ):
                raise ValueError('Color-correction filename must be a relative RAW path')
        if target.lower().endswith('.raw_hdr') != ((assets.get('controller') or {}).get('runtime_route') == 'hdr33'):
            raise ValueError('HDR LUT binding requires its measured native controller route')
        bindings[source] = target
    overrides = (assets.get('controller') or {}).get('property_overrides', {})
    if not isinstance(overrides, dict) or len(overrides) > 10_000_000:
        raise ValueError('Target controller properties must be a bounded object')
    for key, value in overrides.items():
        if (
            not isinstance(key, str)
            or not isinstance(value, str)
            or not key
            or len(key) > 4096
            or len(value) > 4096
            or key in ('classname', 'filename', 'model')
            or key.startswith(('_resource_', '*'))
            or any(c in key + value for c in '\0\n\r"\\')
        ):
            raise ValueError('Invalid target controller property')
    entities = []
    pending = []
    used = set()
    authored_controls_preserved = True
    for row in bootstrap.get('deferred_entities', []):
        if row.get('classname') != 'color_correction':
            continue
        if not row.get('native_factory_registered'):
            pending.append(dict(entity=row['entity'], reason='Target native factory is unresolved'))
            continue
        properties = []
        keys = set()
        for key, value in row['source_properties']:
            if (
                not isinstance(key, str)
                or not isinstance(value, str)
                or not key
                or len(key) > 4096
                or len(value) > 4096
                or key in keys
                or any(c in key + value for c in '\0\n\r"\\')
            ):
                raise ValueError('Invalid/duplicate color-correction source property')
            keys.add(key)
            if key.startswith('_resource_'):
                continue
            if key.startswith('*') or key == 'model':
                raise ValueError('Point color correction contains unsupported model/volume ownership')
            properties.append([key, value])
        values = dict(properties)
        filename = values.get('filename')
        if values.get('classname') != 'color_correction' or not filename or filename not in bindings:
            raise ValueError('Authored color correction has no exact genuine LUT binding')
        for pair in properties:
            if pair[0] == 'filename':
                pair[1] = bindings[filename]
        for key, value in overrides.items():
            matches = [pair for pair in properties if pair[0].casefold() == key.casefold()]
            if len(matches) > 1:
                raise ValueError('Duplicate controller override property')
            if matches:
                authored_controls_preserved = authored_controls_preserved and matches[0][1] == value
                matches[0][1] = value
            else:
                properties.append([key, value])
        used.add(bindings[filename])
        entities.append(
            dict(
                source_entity=row['entity'],
                classname='color_correction',
                properties=properties,
                source_properties=copy.deepcopy(row['source_properties']),
            )
        )
    if not entities:
        raise ValueError('No supported source color-correction entities')
    files = []
    for row in assets.get('files', []):
        if row['runtime_path'] not in used:
            continue
        file = Path(row['source_path']).resolve(strict=True)
        # The asset producer owns version-specific LUT encoding. This stage
        # preserves its selected bytes and never invents or changes a grade.
        with file.open('rb') as stream:
            digest = hashlib.file_digest(stream, 'sha256').hexdigest()
        if not 1 <= file.stat().st_size or file.stat().st_size != row['bytes'] or digest != row['sha256']:
            raise ValueError('Genuine color-correction LUT differs from selected asset')
        files.append(dict(row, source_path=str(file)))
    if {r['runtime_path'] for r in files} != used:
        raise ValueError('Color-correction runtime files are incomplete')
    if any(name.lower().endswith('.raw_hdr') for name in used):
        _validate_hdr(assets, bootstrap, files)
    destination = Path(output).resolve()
    destination.mkdir(parents=True, exist_ok=False)
    report = dict(
        schema='resource-map-source-color-correction-v1',
        source_sha256=bootstrap['source_sha256'],
        source_bootstrap=dict(path=str(bootstrap_path), sha256=hashlib.sha256(raw).hexdigest()),
        assets=dict(path=str(assets_path), sha256=hashlib.sha256(asset_raw).hexdigest()),
        entities=entities,
        deferred_entities=pending,
        files=files,
        authored_controls_preserved=authored_controls_preserved,
        lut_transformed=bool(assets.get('lut_transformed')),
        controller=assets.get('controller'),
        conversions=assets.get('conversions', []),
        runtime_verified=False,
    )
    result = destination / 'color-correction.json'
    result.write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    return report | dict(output=str(result))
