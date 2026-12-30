"""Plan original model collision with a verified external surface catalog."""

import hashlib
import json
import math
import os
from pathlib import Path

from .collision import parse_source53_collision
from .input_files import read_input
from .project import plan_project, verify_plan, ProjectError, _canonical


def _verify_catalog(catalog):
    inputs = catalog.get('inputs')
    combined = catalog.get('source_catalog') is not None
    maximum = (32 if combined else 16) * 1024**2
    if not isinstance(inputs, list) or not inputs or len(inputs) > (130 if combined else 65):
        raise ProjectError('Surface catalog must retain its bounded manifest/source input receipts')
    total = 0
    seen = set()
    for row in inputs:
        if (
            not isinstance(row, dict)
            or set(row) != {'path', 'sha256', 'size'}
            or not isinstance(row['path'], str)
            or not Path(row['path']).is_absolute()
            or type(row['size']) is not int
            or row['size'] < 0
        ):
            raise ProjectError('Invalid surface catalog input receipt')
        identity = os.path.normcase(str(Path(row['path']).resolve()))
        if identity in seen:
            raise ProjectError('Duplicate surface catalog input path')
        seen.add(identity)
        total += row['size']
        if total > maximum:
            raise ProjectError('Surface catalogs exceed their bounded input byte budget')
        try:
            raw = read_input(row['path'], maximum=min(row['size'], maximum))
        except (OSError, ValueError) as error:
            raise ProjectError(f'Surface catalog input changed or unavailable: {row["path"]}') from error
        if len(raw) != row['size'] or hashlib.sha256(raw).hexdigest() != row['sha256']:
            raise ProjectError(f'Surface catalog input changed: {row["path"]}; create a fresh project plan')


def _load_catalogs(
    *, surface_manifest=None, surface_cache=None, source_surface_manifest=None, source_surface_cache=None
):
    """Load target/source proof, reading operational inputs only on cache use."""
    from .surface_catalog import load_surface_catalog

    if (surface_manifest is None) == (surface_cache is None):
        raise ProjectError('Choose exactly one target surface manifest or surface cache')
    if source_surface_manifest is not None and source_surface_cache is not None:
        raise ProjectError('Choose a source surface manifest or source cache, not both')
    if surface_cache is not None:
        from .surface_cache import load_surface_cache

        target = load_surface_cache(surface_cache, expected_engine='apex-s3')
    else:
        target = load_surface_catalog(surface_manifest, engine_profile='apex-s3')
    source = None
    if source_surface_cache is not None:
        from .surface_cache import load_surface_cache

        source = load_surface_cache(source_surface_cache, expected_engine='titanfall2')
    elif source_surface_manifest is not None:
        source = load_surface_catalog(source_surface_manifest, engine_profile='titanfall2')
    target = json.loads(_canonical(target))
    _verify_catalog(target)
    if source is not None:
        source = json.loads(_canonical(source))
        _verify_catalog(source)
        target['source_catalog'] = source
        combined = {os.path.normcase(row['path']): dict(row) for row in target['inputs']}
        for row in source['inputs']:
            key = os.path.normcase(row['path'])
            if key in combined and combined[key] != row:
                raise ProjectError('Conflicting target/source catalog input receipts')
            combined[key] = dict(row)
        target['inputs'] = sorted(combined.values(), key=lambda row: row['path'])
    _verify_catalog(target)
    return target


def plan_with_surface_catalog(
    sources,
    library_sources=None,
    profile=None,
    *,
    surface_manifest=None,
    position_tolerance,
    surface_cache=None,
    source_surface_manifest=None,
    source_surface_cache=None,
    allow_unused=False,
):
    """Generate Source53 convex/per-triangle geometry maps before execution.

    Catalog bytes and full provenance participate in job identities and input
    verification. No source file, caller profile, or initial plan is modified.
    An unused catalog is refused by default. Batch adapters can explicitly retain
    a validated unused catalog as provenance; no collision mapping is invented.
    """
    from .surface_catalog import collision_mapping_from_catalog
    from .collision_bvh2 import parse_source_bvh2, decode_source_bvh2, collision_mapping_for_target_query

    if type(position_tolerance) not in (int, float) or not math.isfinite(position_tolerance) or position_tolerance < 0:
        raise ProjectError('Surface-catalog collision tolerance must be finite and nonnegative')
    sources = tuple(sources)
    libraries = dict(library_sources or {})
    initial = plan_project(sources, library_sources=libraries, profile=profile).require_complete()
    if (
        'collision_maps' in initial.profile and initial.profile['collision_maps'] != {}
    ) or 'surface_catalog' in initial.profile:
        raise ProjectError('Surface catalog planning cannot combine supplied collision maps or catalog provenance')
    verify_plan(initial)
    catalog = _load_catalogs(
        surface_manifest=surface_manifest,
        surface_cache=surface_cache,
        source_surface_manifest=source_surface_manifest,
        source_surface_cache=source_surface_cache,
    )
    _verify_catalog(catalog)
    mappings = {}
    for job in initial.jobs:
        if job['role'] != 'model' or job['source_version'] not in (52, 53):
            continue
        data = read_input(job['source'])
        if hashlib.sha256(data).hexdigest() != job['source_sha256']:
            raise ProjectError(f'Planned source changed before catalog mapping: {job["source"]}')
        try:
            collision = parse_source53_collision(data, position_tolerance=position_tolerance)
            pertri = decode_source_bvh2(parse_source_bvh2(data))
            # The combined writer also retains articulated convex-only groups.
            # The older static policy cannot represent per-bone selectors.
            if pertri.present or any(binding.bone is not None for binding in collision.bindings):
                mappings[job['identity']] = collision_mapping_for_target_query(
                    collision,
                    pertri,
                    catalog,
                    position_tolerance=position_tolerance,
                    source_catalog=catalog.get('source_catalog'),
                )
            elif collision.sections:
                mappings[job['identity']] = collision_mapping_from_catalog(
                    collision, catalog, position_tolerance=position_tolerance
                )
        except ValueError as error:
            raise ProjectError(f'{job["identity"]}: {error}') from error
    if type(allow_unused) is not bool:
        raise ProjectError('Unused surface-catalog policy must be Boolean')
    if not mappings and not allow_unused:
        raise ProjectError('Surface catalog was unused: no eligible Source52 or Source53 model has referenced collision geometry')
    _verify_catalog(catalog)
    verify_plan(initial)
    options = json.loads(_canonical(initial.profile))
    options['collision_maps'] = mappings
    options['surface_catalog'] = catalog
    result = plan_project(sources, library_sources=libraries, profile=options).require_complete()
    if result.inputs != initial.inputs:
        raise ProjectError('Project inputs changed while generating catalog collision mappings')
    # Every input is rechecked by verify_plan before producers are admitted.
    merged = {os.path.normcase(row['path']): dict(row) for row in result.inputs}
    contents = {row['sha256']: json.loads(_canonical(row)) for row in result.contents}
    for row in catalog['inputs']:
        key = os.path.normcase(row['path'])
        if key in merged and merged[key] != row:
            raise ProjectError('Conflicting source/catalog input receipts')
        merged[key] = dict(row)
        item = contents.setdefault(
            row['sha256'], {'sha256': row['sha256'], 'size': row['size'], 'paths': [], 'roles': []}
        )
        if item['size'] != row['size']:
            raise ProjectError('Conflicting catalog content size')
        item['paths'] = sorted(set(item['paths']) | {row['path']})
        item['roles'] = sorted(set(item['roles']) | {'surface-catalog'})
    if len(merged) > 8192 or sum(row['size'] for row in merged.values()) > 2 * 1024**3:
        raise ProjectError('Catalog and project inputs exceed the bounded project input budget')
    result.inputs = sorted(merged.values(), key=lambda row: row['path'])
    result.contents = [contents[key] for key in sorted(contents)]
    _verify_catalog(catalog)
    verify_plan(result)
    return result
