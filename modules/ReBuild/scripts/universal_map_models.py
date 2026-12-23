"""Map requirements to the existing shared asset-porting batch plan.

This is metadata handoff only: porting owns classification, dependency-first
export, source fingerprints, deduplication, caches, conversion and packing.
"""

from pathlib import Path
import math
import re


def _model_key(value):
    if not isinstance(value, str) or not value or len(value) > 32767:
        raise ValueError('Model requirement must be bounded text')
    route = value.replace('\\', '/')
    if route.startswith('/') or ':' in route or any(p in ('', '.', '..') for p in route.split('/')):
        raise ValueError('Model requirement must be a relative asset route')
    if not route.lower().endswith(('.mdl', '.rmdl')):
        raise ValueError('Model requirement has no supported model extension')
    return route.lower()


def build_map_model_handoff(
    inventory,
    resolved_models,
    *,
    source_packages,
    target_packages,
    surface_cache,
    source_surface_cache,
    collision_tolerance,
    blocked_models=None,
    workers=4
):
    """Return one standard port plan plus explicit unresolved/blocked rows.

    resolved_models maps exact source asset routes to already exported files.
    No source file or unsupported row is silently omitted from the receipt.
    Existing porting replay must re-inspect inputs before converting anything.
    """
    if not isinstance(inventory, dict) or inventory.get('schema') != 'resource-map-source-inventory-v1':
        raise ValueError('Expected native map source inventory')
    digest = inventory.get('source_sha256', '')
    if not isinstance(digest, str) or not re.fullmatch('[0-9a-f]{64}', digest):
        raise ValueError('Map inventory has no source SHA-256 identity')
    requirements = inventory.get('required_model_paths', inventory.get('models'))
    if not isinstance(requirements, list):
        raise ValueError('Expected a list of model requirements')
    if not isinstance(resolved_models, dict):
        raise ValueError('Model resolution must be a bounded route-to-file object')
    if type(workers) is not int or workers < 1:
        raise ValueError('Expected a positive worker count')
    if (
        type(collision_tolerance) not in (int, float)
        or not math.isfinite(collision_tolerance)
        or not 0 < collision_tolerance <= 1
    ):
        raise ValueError('Choose an explicit bounded native collision tolerance')
    resolved = {}
    for key, value in resolved_models.items():
        canonical = _model_key(key)
        path = str(Path(value).resolve(strict=True))
        if not Path(path).is_file() or Path(path).suffix.lower() not in ('.mdl', '.rmdl'):
            raise ValueError('Resolved model must be a regular native model file')
        if canonical in resolved and resolved[canonical] != path:
            raise ValueError('Conflicting providers for one model requirement')
        resolved[canonical] = path
    blocked_models = blocked_models or {}
    if not isinstance(blocked_models, dict):
        raise ValueError('Blocked model reasons must be an object')
    blocked = {_model_key(k): str(v) for k, v in blocked_models.items()}
    rows = []
    inputs = []
    for route in requirements:
        key = _model_key(route)
        if key in blocked:
            rows.append(dict(model=route, status='blocked', reason=blocked[key]))
        elif key not in resolved and _model_key(route).startswith('models/dev/'):
            # Respawn's models/dev/ are editor-only helpers (spawn markers, effect nodes); the games
            # never package or render them, so their absence does not block the map.
            rows.append(
                dict(model=route, status='editor-only', reason='Editor helper model; not shipped or rendered in game')
            )
        elif key not in resolved:
            rows.append(dict(model=route, status='unresolved', reason='No explicit exported source provider'))
        else:
            inputs.append(resolved[key])
            rows.append(dict(model=route, status='resolved', source=resolved[key]))

    def package_paths(values, suffixes):
        if not isinstance(values, list) or len(values) > 64:
            raise ValueError('Provider selection must be a bounded list')
        result = []
        for value in values:
            path = Path(value).resolve(strict=True)
            if not path.is_file() or path.suffix.lower() not in suffixes:
                raise ValueError('Invalid explicit package provider')
            result.append(str(path))
        return result

    plan = dict(
        schema='resource-port-plan-v1',
        target='apex-s3',
        inputs=inputs,
        request=None,
        source_packages=package_paths(source_packages, {'.rpak', '.vpk'}),
        target_packages=package_paths(target_packages, {'.rpak'}),
        deduplicate=True,
        physics_mode='preserve',
        material_policy='strict',
        model_surface_cache=str(Path(surface_cache).resolve(strict=True)),
        model_source_surface_cache=str(Path(source_surface_cache).resolve(strict=True)),
        model_collision_tolerance=float(collision_tolerance),
        model_workers=workers,
    )
    return dict(
        schema='resource-map-model-handoff-v1',
        source_sha256=digest,
        requirements=rows,
        complete=all(row['status'] == 'resolved' for row in rows),
        plan=plan,
        execution='Replay through existing porting plan/port with explicit surface flags; no alternate converter',
        engine_ready=False,
    )
