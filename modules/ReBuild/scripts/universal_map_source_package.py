"""Prepare an explicit source-converted test candidate for the existing native packager.

No archive/model conversion or BSP parsing occurs here. The native packager
replays the original collision packet and revalidates the private asset closure.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import rut_paths
from universal_pipeline import configured_timeout
from map_naming import require_map_name
import contextlib
import copy
import hashlib
import json
from pathlib import Path
import re
import os
import shutil
import uuid
import zlib
import universal_pipeline as workflow

# AI navigation marker entity blocks (need an AI graph/NavMesh); shared with tfc_route's delivery check
# and mirrored by sha_without_ai_markers in modules/ReBuild/map_mod_package.cpp.
AI_MARKER = re.compile(
    rb'\{[^{}]*"classname"\s+"(?:info_node[A-Za-z0-9_]*|info_hint|ai_hint|traverse|trigger_indoor_area)"[^{}]*\}\s*',
    re.I,
)


def without_ai_markers(raw):
    return AI_MARKER.sub(b'', raw)


def _safe_runtime_route(value, prefix='', extensions=()):
    """Accept runtime paths by containment and file type, independent of producer naming."""
    if not isinstance(value, str) or not value or len(value) > 32767:
        return False
    parts = value.split('/')
    if any(
        not part
        or part in ('.', '..')
        or part.endswith((' ', '.'))
        or any(ord(c) < 32 or c in '<>:"\\|?*' for c in part)
        for part in parts
    ):
        return False
    if prefix and not value.startswith(prefix):
        return False
    return not extensions or value.lower().endswith(extensions)


def _package_leaf(value):
    return isinstance(value, str) and '/' not in value and _safe_runtime_route(value, extensions=('.rpak', '.starpak'))


def _digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def navigation_inputs(profile):
    """Use a map-navmesh-generate directory or the mod directory of a ReBuild candidate."""
    root = profile.get('navigation_root')
    supplied = profile.get('ai_graph_root')
    if not root:
        if supplied or profile.get('bake_ai_graph'):
            raise ValueError('AI graph packaging requires navigation_root with a large hull')
        return [], False
    root = workflow.path(root)
    name = profile['map_name']
    require_map_name(name, 'Invalid navigation map name')
    inputs = []

    def add(base, route, size=None):
        path = workflow.path(base / route)
        length = path.stat().st_size
        if not 0 < length <= 512 * 1024 * 1024 or (size is not None and size != length):
            raise ValueError('Navigation sidecar size differs or exceeds budget: ' + route)
        inputs.append((path, 'mod/' + route, _digest(path), length))
        return path

    manifest = workflow.read(add(root, 'navmesh.json'))
    hulls = manifest.get('hulls')
    if (
        manifest.get('schema') != 'resource-map-navmesh-v1'
        or manifest.get('map') != name
        or not isinstance(hulls, list)
        or not 1 <= len(hulls) <= 5
    ):
        raise ValueError('Use the ReBuild navigation manifest for this candidate map')
    seen = set()
    for row in hulls:
        hull = row['hull']
        if hull not in ('small', 'med_short', 'medium', 'large', 'extra_large') or hull in seen:
            raise ValueError('Unsupported or duplicate navigation hull')
        seen.add(hull)
        add(root, 'maps/navmesh/' + name + '_' + hull + '.nm', row['bytes'])
    # Rebuild against the final entity bytes by default. Import an already matched
    # graph only when explicitly selected. The native packager checks both CRCs.
    bake = profile.get('bake_ai_graph', 'large' in seen and not supplied)
    if type(bake) is not bool or (bake and supplied):
        raise ValueError('Choose an explicit ai_graph_root or bake_ai_graph, not both')
    if (supplied or bake) and 'large' not in seen:
        raise ValueError('A large navigation hull is required for the AI graph')
    if supplied:
        base = workflow.path(supplied)
        graph = workflow.read(add(base, 'ai-graph.json'))
        route = 'maps/graphs/' + name + '.ain'
        if (
            graph.get('schema') != 'resource-map-ai-graph-v1'
            or graph.get('map') != name
            or graph.get('graph') != route
            or graph.get('version') != 57
        ):
            raise ValueError('AI graph scope or version differs from the target map')
        add(base, route, graph['bytes'])
    return inputs, bake


class _BakeFailure(ValueError):
    """A native bake failed before its generated sidecars were admitted."""


def _navigation_props(bindings, serialization):
    """Report static-prop collision evidence using the converted hull selectors."""
    # The model binder checks both the converted payload and the private export.
    # Join on those exact bytes. Older bindings without selector data stay conservative.
    models = {}
    for row in bindings.get('required_models', ()):
        binding = row.get('binding')
        if not binding or 'collision' not in binding:
            continue
        key = (binding['target_model'], binding['target_sha256'])
        collision = binding['collision']
        evidence = 'unknown'
        if collision is None and binding.get('physics') == []:
            evidence = 'empty'
        elif collision and collision.get('profile') == 'source53-collision-to-s3':
            # mask0x2 selects detailed surface traces, not a standard swept hull.
            selector = collision['selectors']['default']
            if selector == -1:
                if not binding.get('physics') and not any(g.get('bone') is not None for g in collision['groups']):
                    evidence = 'trace_only'
            elif (
                type(selector) is int
                and selector >= 0
                and any(
                    g['group'] == selector and g['kind'] == 'convex-volume' and g['triangles'] > 0
                    for g in collision['groups']
                )
            ):
                evidence = 'hull'
            else:
                raise ValueError('Invalid converted static prop collision selector')
        if models.setdefault(key, evidence) != evidence:
            raise ValueError('Conflicting static prop collision evidence')
    counts = dict(empty=0, trace_only=0, hull=0, unknown=0)

    for prop in serialization['instances']:
        if not prop.get('solid'):
            continue
        key = (prop.get('target_model'), prop.get('provider_sha256'))
        evidence = models.get(key, 'unknown')
        counts[evidence] += 1
    return counts


def _bake_sidecars(stage, name, *, graph, activities=None):
    import subprocess
    from rut_scratch import TemporaryDirectory

    native = workflow.path(Path(__file__).resolve().parents[3] / 'build/resource_universal.exe')
    command = 'map-ai-graph-bake' if graph else 'map-navmesh-from-bsp'
    import sys
    from time import perf_counter

    started = perf_counter()
    print(f'[RUT] {command} started', file=sys.stderr, flush=True)
    args = [native, command, stage / (name + '.bsp')]
    if graph:
        args.append(stage / 'mod/maps/navmesh' / (name + '_large.nm'))
    with TemporaryDirectory(prefix='ai-', dir=stage) as scratch:
        output = Path(scratch) / 'out'
        try:
            command_line = [*args, name, output]
            if activities is not None:
                if (
                    not isinstance(activities, list)
                    or len(activities) != 2
                    or not all(type(a) is int and 0 <= a <= 31 and a != 19 for a in activities)
                ):
                    raise ValueError("traversal_activities requires [jump,drop] with IDs 0-31 excluding 19")
                command_line.extend(["--auto-traversal", *map(str, activities)])
            result = subprocess.run(
                command_line,
                stdin=subprocess.DEVNULL,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.PIPE,
                timeout=configured_timeout('subprocessTimeoutSeconds'),
                creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
            )
        except (OSError, subprocess.TimeoutExpired) as exc:
            raise _BakeFailure(f'{command} failed: {exc}') from exc
        if result.returncode:
            detail = result.stderr.decode('utf-8', 'replace').strip()
            raise _BakeFailure(f'{command} exited {result.returncode}: {detail}')
        if graph:
            routes = ['ai-graph.json', 'maps/graphs/' + name + '.ain']
        else:
            routes = [
                'navmesh.json',
                *(
                    'maps/navmesh/' + name + '_' + hull + '.nm'
                    for hull in ('small', 'med_short', 'medium', 'large', 'extra_large')
                ),
            ]
        for route in routes:
            dest = stage / 'mod' / route
            dest.parent.mkdir(parents=True, exist_ok=True)
            (output / route).rename(dest)
            sha = hashlib.sha256()
            size = crc = 0
            with dest.open('rb') as stream:
                while chunk := stream.read(2 * 1024 * 1024):
                    sha.update(chunk)
                    crc = zlib.crc32(chunk, crc)
                    size += len(chunk)
            yield dict(name='mod/' + route, bytes=size, crc32=f'{crc:08x}', sha256=sha.hexdigest())
        print(f'[RUT] {command} finished ({perf_counter()-started:.2f}s)', file=sys.stderr, flush=True)


def prepare_source_test_candidate(profile_path, out, *, compare_delivery=None):
    profile_path = workflow.path(profile_path)
    out = workflow.path(out)
    if out.exists() or not out.parent.is_dir():
        raise ValueError('Use a fresh source test candidate directory')
    profile = workflow.read(profile_path)
    if profile.get('schema') != 'resource-source-map-test-profile-v1':
        raise ValueError('Unsupported source test profile')
    name = profile.get('map_name')
    require_map_name(name)
    required = (
        'scene_receipt',
        'collision_stage',
        'render_receipt',
        'material_bindings',
        'bootstrap_receipt',
        'serialization_receipt',
        'model_bindings',
        'isolation_receipt',
    )
    receipts = {key: workflow.read(profile[key]) for key in required}
    stage = receipts['collision_stage']
    isolation = copy.deepcopy(receipts['isolation_receipt'])
    serialization = receipts['serialization_receipt']
    materials = receipts['material_bindings']
    extras = profile.get('additional_isolation_receipts', [])
    if not isinstance(extras, list):
        raise ValueError('Expected an array of isolated packages')
    packages = [(workflow.path(profile['isolation_receipt']), isolation, name)]
    for row in extras:
        if not isinstance(row, dict) or set(row) != {'path', 'map_scope'}:
            raise ValueError('Additional package requires an explicit receipt and map scope')
        scope = row['map_scope']
        require_map_name(scope, 'Invalid additional isolation scope')
        receipt_path = workflow.path(row['path'])
        packages.append((receipt_path, copy.deepcopy(workflow.read(receipt_path)), scope))
    environment_contract = None
    if profile.get('environment_asset_contract'):
        environment_contract = workflow.read(profile['environment_asset_contract'])
        if (
            environment_contract.get('schema') != 'resource-map-environment-assets-v1'
            or environment_contract.get('map') != name
            or environment_contract.get('source_sha256') != profile['source_sha256']
        ):
            raise ValueError('Environment asset contract differs from this source map')
        receipt_path = workflow.path(environment_contract['isolation_receipt']['path'])
        if _digest(receipt_path) != environment_contract['isolation_receipt']['sha256']:
            raise ValueError('Environment texture isolation changed before packaging')
        package = copy.deepcopy(workflow.read(receipt_path))
        packages.append((receipt_path, package, package['map']))
    if stage.get('source_sha256') != profile.get('source_sha256') or isolation.get('map') != name:
        raise ValueError('Source test profile/map scope differs from retained receipts')
    if (
        isolation.get('schema') != 'resource-map-asset-isolation-v1'
        or not isinstance(isolation.get('files'), list)
        or not isolation['files']
    ):
        raise ValueError('Invalid native isolated package receipt')
    if serialization.get('source_render_subdivisions_preserved') is not True:
        raise ValueError('Explicit source prop render class preservation is required')
    roots = {row['target_model'] for row in serialization['instances']}
    if profile.get('entity_stage'):
        roots.update(workflow.read(profile['entity_stage'])['native']['runtime_models'])
    runtime = [dict(kind='model', private_name=value, runtime_name=value) for value in sorted(roots)]
    world_names = {row['runtime_material'] for row in materials['materials']}
    runtime.extend(
        dict(kind='world-material', private_name='material/' + value + '.rpak', runtime_name=value)
        for value in sorted(world_names)
    )
    if environment_contract:
        runtime.extend(
            dict(kind='environment-texture', private_name=row['private_name'], runtime_name=row['target_runtime_name'])
            for row in environment_contract['bindings']
        )
    owners = {}
    guids = {}
    for ordinal, (receipt_path, package, scope) in enumerate(packages):
        if (
            package.get('schema') != 'resource-map-asset-isolation-v1'
            or package.get('map') != scope
            or not isinstance(package.get('files'), list)
            or not package['files']
        ):
            raise ValueError('Additional package isolation schema/scope/files mismatch')
        identities = package.get('identities', [])
        if not isinstance(identities, list) or not identities:
            raise ValueError('Expected nonempty isolated identities')
        for identity in identities:
            private_name = identity['private_name']
            guid = identity['private_guid']
            # An asset that keeps its shipped name and GUID may be in several packages when all of them took it
            # from the same source package. The packager then compares the packed copies.
            shipped = guid == identity.get('source_guid') and private_name == identity.get('source_name')
            source = (identity['type'], private_name, identity['source_sha256']) if shipped else None
            if private_name in owners or guid in guids:
                if owners.get(private_name) == ordinal or source is None or guids.get(guid) != source:
                    raise ValueError('Private identity collides across isolated packages')
                continue
            owners[private_name] = ordinal
            guids[guid] = source
        package['source_isolation_sha256'] = _digest(receipt_path)
        package['runtime_references'] = []
    for reference in runtime:
        ordinal = owners.get(reference['private_name'])
        if ordinal is None:
            raise ValueError('Actual source scene root lacks a private asset definition')
        packages[ordinal][1]['runtime_references'].append(reference)
    if any(not package['runtime_references'] for _, package, _ in packages):
        raise ValueError('Additional isolated package has no actual runtime root')
    # Every name is a single basename; no source-controlled relative traversal.
    asset_inputs = []
    basenames = set()
    for receipt_path, package, _ in packages:
        source_dir = receipt_path.parent
        for row in package['files']:
            leaf = row['path']
            if not _package_leaf(leaf) or leaf.lower() in basenames:
                raise ValueError('Unsafe or duplicate isolated package basename')
            basenames.add(leaf.lower())
            asset_inputs.append((source_dir / leaf, 'mod/paks/Win64/' + leaf, row['sha256'], row['bytes']))
    cube_contract = None
    if profile.get('cubemap_assets_contract'):
        cube_contract = workflow.read(profile['cubemap_assets_contract'])
        if (
            cube_contract.get('schema') != 'resource-map-runtime-cubemaps-v1'
            or cube_contract.get('map') != name
            or cube_contract.get('source_sha256') != profile['source_sha256']
            or not isinstance(cube_contract.get('source_vtf'), dict)
            or not profile.get('cubemap_vtf_contract')
            or not profile.get('cubemap_stage')
        ):
            raise ValueError('Native runtime cubemap closure differs from this source map')
        if profile.get('cubemap_vtf_contract'):
            vtf = workflow.read(profile['cubemap_vtf_contract'])
            descriptor = vtf.get('vtf', {})
            if (
                vtf.get('schema') != 'resource-map-runtime-cubemap-vtf-v1'
                or vtf.get('map') != name
                or vtf.get('source_sha256') != profile['source_sha256']
                or vtf.get('cubemap_assets', {}).get('sha256')
                != _digest(workflow.path(profile['cubemap_assets_contract']))
                or descriptor.get('runtime_path') != 'materials/maps/' + name + '/cubemaps.hdr.vtf'
                or descriptor.get('sha256') != cube_contract.get('source_vtf', {}).get('sha256')
            ):
                raise ValueError('Native VTF cubemap source/path contract differs')
            asset_inputs.append(
                (
                    workflow.path(descriptor['path']),
                    'mod/' + descriptor['runtime_path'],
                    descriptor['sha256'],
                    descriptor['bytes'],
                )
            )
    if profile.get('environment_vtf_contract'):
        vtf = workflow.read(profile['environment_vtf_contract'])
        if (
            environment_contract is None
            or vtf.get('schema') != 'resource-map-environment-vtf-v1'
            or vtf.get('map') != name
            or vtf.get('source_sha256') != profile['source_sha256']
            or vtf.get('environment_assets', {}).get('sha256')
            != _digest(workflow.path(profile['environment_asset_contract']))
        ):
            raise ValueError('Native environment VTF closure differs from its source producer')
        bound = {
            (r['source_runtime_name'], r['target_runtime_name'], r['private_guid']): r
            for r in environment_contract['bindings']
        }
        for descriptor in vtf['vtf_files']:
            binding = bound.get(
                tuple(descriptor[k] for k in ('source_runtime_name', 'target_runtime_name', 'private_guid'))
            )
            if (
                binding is None
                or descriptor['runtime_path'] != 'materials/' + binding['target_runtime_name'] + '.vtf'
                or descriptor['sha256'] != binding.get('source_vtf_sampling', {}).get('sha256')
            ):
                raise ValueError('Native environment VTF route or source bytes differ')
            asset_inputs.append(
                (
                    workflow.path(descriptor['path']),
                    'mod/' + descriptor['runtime_path'],
                    descriptor['sha256'],
                    descriptor['bytes'],
                )
            )
    native = stage['native']
    if profile.get('color_correction_contract'):
        correction = workflow.read(profile['color_correction_contract'])
        if (
            correction.get('schema') != 'resource-map-source-color-correction-v1'
            or correction.get('source_sha256') != profile['source_sha256']
            or not profile.get('color_correction_stage')
        ):
            raise ValueError('Color-correction LUT closure differs from source map')
        used = {value for row in correction['entities'] for key, value in row['properties'] if key == 'filename'}
        if used != {row['runtime_path'] for row in correction['files']}:
            raise ValueError('Color-correction entity filenames and LUT files differ')
        for row in correction['files']:
            route = row['runtime_path']
            if not _safe_runtime_route(route, 'materials/', ('.raw', '.raw_hdr')):
                raise ValueError('Color-correction RAW route/profile is unsupported')
            hdr = route.endswith('.raw_hdr')
            if row['bytes'] != (4 + 33**3 * 4 if hdr else 32**3 * 3) or (
                hdr and (correction.get('controller') or {}).get('runtime_route') != 'hdr33'
            ):
                raise ValueError('Color-correction LUT differs from its native storage/controller profile')
            asset_inputs.append((workflow.path(row['source_path']), 'mod/' + route, row['sha256'], row['bytes']))
    extended = False
    for key, action in (
        ('environment_stage', 'assemble-environment'),
        ('sky_stage', 'assemble-sky'),
        ('cubemap_stage', 'assemble-cubemaps'),
        ('audio_stage', 'assemble-audio'),
        ('particles_stage', 'assemble-particles'),
        ('color_correction_stage', 'assemble-color-correction'),
        ('entity_stage', 'assemble-entities'),
    ):
        if not profile.get(key):
            continue
        extension = workflow.read(profile[key])
        if (
            extension.get('schema') != 'resource-map-workflow-stage-v1'
            or extension.get('stage') != action
            or extension.get('source_sha256') != profile['source_sha256']
            or extension.get('input_sha256') != native['sha256']
        ):
            raise ValueError('Scene extension does not continue this source map result: ' + action)
        native = extension['native']
        extended = True
    if extended:
        inputs = [(workflow.path(native['output']), name + '.bsp', native['sha256'], None), *asset_inputs]
        sidecars = native['sidecars']
        if not isinstance(sidecars, list):
            raise ValueError('Expected a scene extension partition list')
        seen = set()
        for row in sidecars:
            suffix = row['suffix']
            if not re.fullmatch(r'_(?!main\.ent$)[a-z0-9_]+\.ent', suffix) or suffix in seen:
                raise ValueError('Unsupported or duplicate scene extension entity partition')
            seen.add(suffix)
            inputs.append((workflow.path(row['path']), name + suffix, row['sha256'], None))
    else:
        inputs = [
            (workflow.path(native['output']), name + '.bsp', native['sha256'], None),
            (workflow.path(profile['spawn_sidecar']), name + '_spawn.ent', None, None),
            *asset_inputs,
        ]
        scene_path = workflow.path(profile['scene_bsp'])
        for suffix in ('env', 'fx', 'script', 'snd'):
            sidecar = scene_path.with_name(scene_path.stem + '_' + suffix + '.ent')
            if sidecar.is_file():
                inputs.append((sidecar, name + '_' + suffix + '.ent', None, None))
    particle_contract = profile.get('particle_residency_contract')
    if particle_contract:
        contract = workflow.read(particle_contract)
        if (
            contract.get('schema') != 'resource-map-particle-residency-v1'
            or contract.get('mode') != 'authored-private-packages'
            or contract.get('map') != name
        ):
            raise ValueError('Source particle package contract differs from candidate map')
        readiness_path = workflow.path(contract['provider_readiness']['path'])
        if _digest(readiness_path) != contract['provider_readiness']['sha256']:
            raise ValueError('Particle provider readiness changed before packaging')
        readiness = workflow.read(readiness_path)
        particle_bundle = workflow.read(contract['source_particle_bundle']['path'])
        effect_package = workflow.path(particle_bundle['private_efct_package']['output'])
        # Material dependencies precede the authored EFCT package at preload.
        for row in sorted(contract['files'], key=lambda r: workflow.path(r['path']) == effect_package):
            path = workflow.path(row['path'])
            leaf = path.name
            if not _package_leaf(leaf) or leaf.lower() in basenames:
                raise ValueError('Duplicate/unsafe particle package basename')
            basenames.add(leaf.lower())
            inputs.append((path, 'mod/paks/Win64/' + leaf, row['sha256'], row['bytes']))
        precache = readiness_path.parent / 'precache'
        inputs.append((precache / 'particle-precache.json', 'mod/particle-precache.json', None, None))
        for row in readiness['native']['files']:
            route = row['path']
            if not _safe_runtime_route(route, 'scripts/vscripts/', ('.gnut', '.nut', '.rson')):
                raise ValueError('Unsupported native particle script route')
            inputs.append((precache / route, 'mod/' + route, row['sha256'], row['bytes']))
    mode = profile.get('generate_navigation', 'auto' if profile.get('entity_stage') else False)
    if type(mode) is not bool and mode != 'auto':
        raise ValueError('generate_navigation must be true, false or auto')
    if mode is True and profile.get('navigation_root'):
        raise ValueError('Choose generated navigation or a supplied navigation_root')
    generate = bool(mode) and not profile.get('navigation_root')
    if generate:
        if profile.get('ai_graph_root'):
            raise ValueError('An external graph requires its matching navigation_root')
        navigation, bake_graph = [], profile.get('bake_ai_graph', True)
        if type(bake_graph) is not bool:
            raise ValueError('bake_ai_graph must be a boolean')
    else:
        navigation, bake_graph = navigation_inputs(profile)
    if 'navigation_sha256' in profile and profile['navigation_sha256'] != {
        route: sha for _, route, sha, _ in navigation
    }:
        raise ValueError('Navigation sidecars changed after selection')
    inputs.extend(navigation)
    total = sum(workflow.path(path).stat().st_size for path, _, _, _ in inputs)
    if total > shutil.disk_usage(out.parent).free:
        raise ValueError('Insufficient disk space for source test candidate')
    from concurrent.futures import ThreadPoolExecutor
    from universal_resources import staging_workers

    workers = staging_workers(len(inputs))
    stage_out = out.parent / ('.resource-source-candidate-' + uuid.uuid4().hex)
    files = []
    # AI navigation markers need the map's AI graph/NavMesh. Without a graph in this candidate they are
    # omitted from the entity partitions (inert for players) and reported, instead of blocking packaging.
    has_graph = bake_graph or any(
        route == 'mod/ai-graph.json' or route.startswith('mod/maps/graphs/') for _, route, _, _ in inputs
    )
    dropped_ai = {}

    def copied(source, route, expected, expected_bytes):
        source = workflow.path(source)
        destination = stage_out / route
        destination.parent.mkdir(parents=True, exist_ok=True)
        before = source.stat()
        digest = hashlib.sha256()
        crc = 0
        count = 0
        # The candidate is a disposable, read-only staging view: hard-link retained stage outputs
        # instead of duplicating GBs of RPak/StarPak bytes. Later rewrites replace, never edit in place.
        try:
            os.link(source, destination)
            linked = True
        except OSError:
            linked = False
        with source.open('rb') as src, contextlib.nullcontext() if linked else destination.open('xb') as dst:
            while block := src.read(1024 * 1024):
                digest.update(block)
                crc = zlib.crc32(block, crc)
                count += len(block)
                if dst is not None:
                    dst.write(block)
            if dst is not None:
                dst.flush()
        after = source.stat()
        sha = digest.hexdigest()
        if (before.st_size, before.st_mtime_ns) != (after.st_size, after.st_mtime_ns) or count != before.st_size:
            raise ValueError('Source candidate input changed during copying')
        if expected is not None and sha != expected or expected_bytes is not None and count != expected_bytes:
            raise ValueError('Source candidate input differs from retained provider identity')
        return dict(name=route, bytes=count, crc32=f'{crc:08x}', sha256=sha)

    def copy_inputs():
        if workers <= 1:
            for item in inputs:
                files.append(copied(*item))
            return
        # A large Starpak must not block submission of later, smaller files.
        # Track outstanding tasks by index so completion order cannot affect preload.
        from concurrent.futures import wait, FIRST_COMPLETED

        results = [None] * len(inputs)
        pending = {}
        next_index = 0
        with ThreadPoolExecutor(max_workers=workers) as pool:
            while next_index < len(inputs) or pending:
                while next_index < len(inputs) and len(pending) < workers * 2:
                    pending[pool.submit(copied, *inputs[next_index])] = next_index
                    next_index += 1
                done, _ = wait(pending, return_when=FIRST_COMPLETED)
                for future in done:
                    results[pending.pop(future)] = future.result()
        files.extend(results)

    stage_out.mkdir()
    try:
        copy_inputs()
        navigation_status = {'source': 'supplied' if navigation else 'none'}
        if generate or bake_graph:
            navigation_status['prop_collision_counts'] = _navigation_props(receipts['model_bindings'], serialization)
        try:
            if generate:
                files.extend(
                    _bake_sidecars(stage_out, name, graph=False, activities=profile.get('traversal_activities'))
                )
                navigation_status['source'] = 'converted-world-collision'
            if bake_graph:
                files.extend(_bake_sidecars(stage_out, name, graph=True))
        except _BakeFailure as exc:
            import sys

            print(f'[RUT] navigation bake failed ({exc})', file=sys.stderr, flush=True)
            if (
                not generate
                or mode is True
                or profile.get('traversal_activities') is not None
                or profile.get('bake_ai_graph') is True
            ):
                raise
            # Automatic mode retains usable hulls if only the graph failed.
            navigation_status['error'] = str(exc)
            has_graph = False
        if not has_graph:
            # Operate only on owned staging copies after source identity checks.
            for row in files:
                if not row['name'].endswith('.ent'):
                    continue
                path = stage_out / row['name']
                kept, count = AI_MARKER.subn(b'', path.read_bytes())
                if count:
                    # Staged inputs may be hard links to retained outputs: replace the link, never edit in place.
                    path.unlink()
                    path.write_bytes(kept)
                    row.update(
                        bytes=len(kept), crc32=f'{zlib.crc32(kept):08x}', sha256=hashlib.sha256(kept).hexdigest()
                    )
                    dropped_ai[row['name']] = count
        for ordinal, (_, package, _) in enumerate(packages):
            route = 'mod/asset-isolation' + ('-' + str(ordinal) if ordinal else '') + '.json'
            raw = (json.dumps(package, separators=(',', ':'), ensure_ascii=False) + '\n').encode()
            destination = stage_out / route
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_bytes(raw)
            files.append(
                dict(name=route, bytes=len(raw), crc32=f'{zlib.crc32(raw):08x}', sha256=hashlib.sha256(raw).hexdigest())
            )
        receipt = dict(
            schema='resource-source-map-bsp-candidate-v1',
            map=name,
            source_sha256=profile['source_sha256'],
            engine_ready=False,
            analysis_only=True,
            files=files,
            navigation=navigation_status,
        )
        if dropped_ai:
            receipt['omitted_ai_markers'] = dict(reason='no AI graph/NavMesh in candidate', entities=dropped_ai)
        receipt_path = stage_out / 'receipt.json'
        receipt_path.write_text(json.dumps(receipt, indent=2) + '\n', encoding='utf-8')
        # Ownership covers only the disposable copy created by this preparation.
        # Source maps, caches, captures and the final published mod are elsewhere.
        owner = dict(
            schema='resource-generated-map-candidate-v1',
            path=str(out),
            profile=str(profile_path),
            profile_sha256=_digest(profile_path),
            receipt_sha256=_digest(receipt_path),
        )
        (stage_out / '.resource-generated-candidate.json').write_text(
            json.dumps(owner, indent=2) + '\n', encoding='utf-8'
        )
        stage_out.rename(out)
    except BaseException:
        # Worker shutdown has completed. Only the unpublished UUID staging
        # directory created above is disposable, never the final output.
        if stage_out.is_dir() and not stage_out.is_symlink() and not stage_out.is_junction():
            shutil.rmtree(stage_out)
        raise
    if compare_delivery is None:
        from modules.RePort.porting.texture_delivery import compare_delivery
    original_exports = profile.get('source_export_receipts', [])
    if profile.get('source_export_receipt'):
        original_exports = [*original_exports, profile['source_export_receipt']]
    comparison = compare_delivery(
        profile.get('texture_comparison'),
        out.parent / (out.name + '-texture-comparison'),
        (rut_paths.WORKSPACE / 'projects/cache/texture-comparisons'),
        source_exports=original_exports,
        isolations=[(path, package) for path, package, _ in packages],
    )
    return dict(
        schema='resource-source-map-test-candidate-v1',
        candidate=str(out),
        source_profile=str(profile_path),
        map=name,
        files=len(files),
        omitted_ai_markers=dropped_ai,
        navigation=navigation_status,
        ai_graph=has_graph,
        runtime_models=len(roots),
        runtime_materials=len(world_names),
        texture_comparison=comparison,
        engine_ready=False,
        analysis_only=True,
    )


def prune_published_candidate(candidate, profile_path, publication, *, keep=False):
    """Prune this Tool's unchanged staging copy only after successful publication."""
    if keep:
        return dict(status='retained', reason='keep-candidate requested')
    try:
        candidate = Path(candidate).absolute()
        if candidate.resolve(strict=True) != candidate:
            raise ValueError('Candidate path is redirected')
        marker = candidate / '.resource-generated-candidate.json'
        if not marker.is_file():
            return dict(status='retained', reason='No generated-candidate ownership marker')
        owner = workflow.read(marker)
        profile_path = workflow.path(profile_path)
        if (
            owner.get('schema') != 'resource-generated-map-candidate-v1'
            or Path(owner['path']) != candidate
            or workflow.path(owner['profile']) != profile_path
            or owner['profile_sha256'] != _digest(profile_path)
        ):
            raise ValueError('Generated candidate ownership/profile changed')
        final = workflow.path(publication['output'])
        if (
            not publication.get('published')
            or not final.is_dir()
            or final == candidate
            or final.is_relative_to(candidate)
            or candidate.is_relative_to(final)
        ):
            raise ValueError('Final published mod is not independent of candidate')
        receipt_path = candidate / 'receipt.json'
        if _digest(receipt_path) != owner['receipt_sha256']:
            raise ValueError('Candidate receipt changed')
        receipt = workflow.read(receipt_path)
        expected = {'receipt.json', '.resource-generated-candidate.json', *(row['name'] for row in receipt['files'])}
        found = set()
        total = 0
        for root, dirs, files in os.walk(candidate, followlinks=False):
            for name in dirs + files:
                path = Path(root) / name
                stat = path.lstat()
                if path.is_symlink() or getattr(stat, 'st_file_attributes', 0) & 0x400:
                    raise ValueError('Candidate contains a reparse point')
            for name in files:
                path = Path(root) / name
                found.add(path.relative_to(candidate).as_posix())
                total += path.stat().st_size
        if found != expected or total > (1 << 64) - 1:
            raise ValueError('Candidate contains unowned/excess files')
        shutil.rmtree(candidate)
        result = dict(
            status='removed',
            candidate=str(candidate),
            bytes=total,
            publication=str(final),
            source_profile=str(profile_path),
        )
        (candidate.parent / (candidate.name + '.cleanup.json')).write_text(
            json.dumps(result, indent=2) + '\n', encoding='utf-8'
        )
        return result
    except Exception as error:
        return dict(status='retained', reason=str(error))
