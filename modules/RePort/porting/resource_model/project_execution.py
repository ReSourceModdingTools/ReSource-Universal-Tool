"""Original dependency-first execution of a fully resolved local project."""

import hashlib
import json
from pathlib import Path
import struct
import math
import tempfile
from concurrent.futures import ThreadPoolExecutor, wait, FIRST_COMPLETED

from .bundle import convert_bundle, asset_path, sequence_paths, resolve_material_map
from .rig_bundle import convert_rig_bundle
from .project import ProjectError, verify_plan, _identity, _digest
from .rigs import parse_skeleton
from .identity import asset_guid
from .animations import AnimationError, event_policy_name, model_sequence_names, preflight_model_animation_resources, unreferenced_model_animation_labels
from .model import parse_model, embedded_companions
from .concurrency import batch_writer_fingerprint, discard_pool, process_pool, resolve_execution
from .input_files import read_input


def _bone_parents(data):
    bones = parse_skeleton(data).bones
    names = [b.name.lower() for b in bones]
    if len(set(names)) != len(names):
        raise ProjectError('Duplicate bone names prevent unambiguous shared-parent checks')
    return {
        name: (
            names[struct.unpack_from('<i', bone.target_record, 4)[0]]
            if struct.unpack_from('<i', bone.target_record, 4)[0] >= 0
            else None
        )
        for name, bone in zip(names, bones)
    }


def _clear_legacy_includes(data, *, external_model=False):
    data = bytearray(data)
    if len(data) < 548 or data[:8] != b'IDST\x36\0\0\0':
        raise ProjectError('Expected complete S3 header before translating legacy includes')
    struct.pack_into('<ii', data, 344, -1 if external_model else 0, 0)
    return bytes(data)


def _hashes(outputs):
    return {
        name: {'size': len(data), 'sha256': hashlib.sha256(data).hexdigest()} for name, data in sorted(outputs.items())
    }


def writer_fingerprint():
    """Exact original writer source proof; old converter outputs lack this stamp."""
    return batch_writer_fingerprint(
        lambda: {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted(Path(__file__).parent.glob('*.py'))}
    )


def library_profile(profile):
    """Model-only mappings cannot change independently converted library bytes."""
    if not isinstance(profile, dict):
        raise ProjectError('Library reuse profile must be an object')
    result = {
        key: value
        for key, value in profile.items()
        if key not in ('material_maps', 'collision_maps', 'surface_catalog', 'normal_tangent_profile')
    }
    result.setdefault('event_policy', 'preserve')
    result.setdefault('datapoint_basis', 'preserve')
    result.setdefault('compression_error', None)
    return result


def library_job(job):
    """Retain source/closure proof while excluding keys derived from model maps."""
    if not isinstance(job, dict):
        raise ProjectError('Library source job proof must be an object')
    # The identity and the hashes are the proof. Each run stages its sources in its own folder.
    moved = ('key', 'source', 'source_aliases')
    result = {key: value for key, value in job.items() if key not in moved}
    result['dependencies'] = [
        {key: value for key, value in dep.items() if key not in moved} for dep in job.get('dependencies', [])
    ]
    if 'companions' in job:
        result['companions'] = {
            name: {key: value for key, value in row.items() if key != 'path'} if isinstance(row, dict) else row
            for name, row in job['companions'].items()
        }
    return result


def _admit_reuse(identity, entry, plan, names, options):
    from .validation import validate_bundle

    if not isinstance(entry, dict) or set(entry) != {'outputs', 'receipt', 'project_receipt'}:
        raise ProjectError('Reuse requires outputs, job receipt and complete original project proof')
    proof = entry['project_receipt']
    job = next(j for j in plan.jobs if j['identity'] == identity)
    if job['role'] != 'library':
        raise ProjectError('Only independently named animation libraries may be reused')
    if proof.get('writer_fingerprint') != writer_fingerprint():
        raise ProjectError(
            'Reuse requires matching original writer source fingerprints; legacy or stale projects cannot qualify'
        )
    if (
        proof.get('schema') != 1
        or proof.get('target') not in ('Apex Season 3', 'Apex ' + 'S3')
        or library_profile(proof.get('plan', {}).get('profile', {})) != library_profile(plan.profile)
        or library_profile(proof.get('effective_options') or {}) != library_profile(options)
    ):
        raise ProjectError('Reuse project target/profile differs from this conversion')
    candidates = [j for j in proof.get('plan', {}).get('jobs', []) if j.get('identity') == identity]
    if len(candidates) != 1 or library_job(candidates[0]) != library_job(job):
        raise ProjectError('Reuse source job identity, content or dependency proof differs from the current plan')
    receipt = entry['receipt']
    converted = entry['outputs']
    if proof.get('jobs', {}).get(identity) != receipt or proof.get('output_map', {}).get(identity) != names[identity]:
        raise ProjectError('Reuse native output identity or job receipt differs from its project proof')
    if not isinstance(converted, dict) or set(converted) != set(receipt.get('outputs', {})):
        raise ProjectError('Reuse assets must cover exactly the recorded job outputs')
    for stage in proof.get('edit_stages', []):
        if not isinstance(stage, dict) or not isinstance(stage.get('assets'), list):
            raise ProjectError('Reuse project contains an unrecognized native edit-stage proof')
        if set(stage['assets']) & set(converted):
            raise ProjectError('Edited native animation libraries require fresh source conversion before reuse')
    # The project was made from its own staged copy: the paths of its plan, with the content of the sources of this plan.
    def inputs(job):
        rows = [(job['source'], job['source_sha256'])]
        if 'external_ani' in job.get('companions', {}):
            rows.append((job['companions']['external_ani']['path'], job['companions']['external_ani']['sha256']))
        return {str(Path(path).resolve()): sha for path, sha in rows}

    if receipt.get('inputs') != inputs(candidates[0]):
        raise ProjectError('Reuse job lacks complete exact original source/animation companion hash proof')
    source_data = read_input(str(Path(job['source']).resolve()))
    count = len(model_sequence_names(source_data))
    authored = [row for row in receipt.get('sequences', []) if row.get('kind') == 'authored-sequence']
    if len(authored) != count or {row.get('source_index') for row in authored} != set(range(count)):
        raise ProjectError('Reuse authored sequence identities/count differ from the original source')
    rig_data = converted.get(receipt.get('rig'))
    if not isinstance(rig_data, bytes):
        raise ProjectError('Reuse is missing its native rig bytes')
    source_bones = parse_skeleton(source_data).bones
    target_bones = parse_skeleton(rig_data, 54).bones
    if [(b.name, struct.unpack_from('<i', b.target_record, 4)[0]) for b in source_bones] != [
        (b.name, struct.unpack_from('<i', b.target_record, 4)[0]) for b in target_bones
    ]:
        raise ProjectError('Reuse native bone identities/hierarchy differ from the original source')
    if any(proof.get('outputs', {}).get(name) != expected for name, expected in receipt['outputs'].items()):
        raise ProjectError('Reuse job output hashes differ from the complete project receipt')
    # Structural validation is mandatory even if every content hash matches.
    # It includes rig/sequence GUID links, sequence counts and native byte bounds.
    with tempfile.TemporaryDirectory(prefix='original-rig-reuse-') as td:
        root = Path(td)
        for name, raw in converted.items():
            asset_path(name)
            if not isinstance(raw, bytes):
                raise ProjectError('Reused assets must be immutable bytes')
            expected = receipt['outputs'][name]
            if {'size': len(raw), 'sha256': hashlib.sha256(raw).hexdigest()} != expected:
                raise ProjectError('Reuse asset hash/size mismatch: ' + name)
            path = root.joinpath(*name.split('/'))
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(raw)
        native = json.loads(json.dumps(receipt))
        native['schema'] = 1
        native['packaging_entries'] = [e for e in proof.get('packaging_entries', []) if e.get('_path') in converted]
        (root / 'conversion.json').write_text(json.dumps(native), encoding='utf8')
        validate_bundle(root, verify_sources=True)
    return dict(converted), {**json.loads(json.dumps(receipt)), 'inputs': inputs(job)}


def _produce_job(payload):
    """Fixed, spawn-picklable worker: convert one job into unpublished bytes.

    Payloads contain only validated JSON values. Neither the plan nor user input
    can select a callable, module, executable, or arbitrary pickle payload.
    """
    if payload['role'] == 'library':
        return convert_rig_bundle(
            payload['source'],
            asset_name=payload['asset_name'],
            adapt_slide=payload['adapt_slide'],
            hierarchy_mode=payload['hierarchy_mode'],
            event_policy=payload['event_policy'],
            datapoint_basis=payload['datapoint_basis'],
            compression_error=payload['compression_error'],
            workers=payload['sequence_workers'],
            backend=payload['sequence_backend'],
            hierarchy_position_tolerance=payload['hierarchy_position_tolerance'],
            hierarchy_angular_tolerance=payload['hierarchy_angular_tolerance'],
        )
    if payload['role'] == 'model':
        return convert_bundle(
            payload['source'],
            asset_name=payload['asset_name'],
            collision_mapping=payload['collision_mapping'],
            omit_physics=payload['omit_physics'],
            adapt_slide=payload['adapt_slide'],
            preserve_compatible_physics=payload['preserve_compatible_physics'],
            hierarchy_mode=payload['hierarchy_mode'],
            event_policy=payload['event_policy'],
            datapoint_basis=payload['datapoint_basis'],
            compression_error=payload['compression_error'],
            hierarchy_position_tolerance=payload['hierarchy_position_tolerance'],
            hierarchy_angular_tolerance=payload['hierarchy_angular_tolerance'],
            workers=payload['sequence_workers'],
            backend=payload['sequence_backend'],
            material_map=payload['material_map'],
            normal_tangent_profile=payload['normal_tangent_profile'],
        )
    raise ProjectError('Unrecognized planned producer role')


def _job_failure(error, identity, payload):
    # Keep cancellation recognizable, and preserve the original exception class
    # and cause for callers. Source identity is essential in a shared batch.
    if isinstance(error, InterruptedError):
        raise error
    message = f'{identity} ({payload.get("source", "unknown source")}): {error}'
    try:
        annotated = type(error)(message, *error.args[1:])
    except TypeError:
        error.add_note(message)
        raise error
    raise annotated from error


def _schedule_producers(jobs, payloads, execution, validate, reused=None):
    """Run only ready jobs, bounding submitted futures by admitted workers."""
    workers = execution['workers']
    backend = execution['backend']
    results = dict(reused or {})
    submitted = completed = peak = 0
    if backend == 'serial':
        for job in jobs:
            identity = job['identity']
            if identity in results:
                continue
            try:
                result = _produce_job(payloads[identity])
            except Exception as error:
                _job_failure(error, identity, payloads[identity])
            validate(identity, result)
            results[identity] = result
        return results, {
            'submitted_jobs': len(jobs) - len(reused or {}),
            'completed_jobs': len(jobs) - len(reused or {}),
            'reused_jobs': len(reused or {}),
            'maximum_in_flight': int(len(jobs) > len(reused or {})),
        }
    dependencies = {
        job['identity']: {dep['identity'] for dep in job['dependencies'] if dep['identity'] not in results}
        for job in jobs
        if job['identity'] not in results
    }
    dependents = {identity: [] for identity in dependencies}
    for identity, deps in dependencies.items():
        for dependency in deps:
            dependents[dependency].append(identity)
    order = {job['identity']: i for i, job in enumerate(jobs)}
    ready = [identity for identity, deps in dependencies.items() if not deps]
    pending = {}
    if backend == 'thread':
        executor, shared = ThreadPoolExecutor(max_workers=workers, thread_name_prefix='resource-model'), False
    else:
        executor, shared = process_pool(workers)
    try:
        while ready or pending:
            ready.sort(key=order.__getitem__)
            while ready and len(pending) < workers:
                identity = ready.pop(0)
                pending[executor.submit(_produce_job, payloads[identity])] = identity
                submitted += 1
                peak = max(peak, len(pending))
            if not pending:
                raise ProjectError('No ready producer remains; dependency graph cannot make progress')
            finished, _ = wait(pending, return_when=FIRST_COMPLETED)
            # Validate the whole completion batch before releasing dependencies
            # or submitting more work, so a failed sibling never unlocks work.
            batch = []
            for future in sorted(finished, key=lambda f: order[pending[f]]):
                identity = pending[future]
                try:
                    result = future.result()
                except Exception as error:
                    _job_failure(error, identity, payloads[identity])
                validate(identity, result)
                batch.append((future, identity, result))
            for future, identity, result in batch:
                del pending[future]
                results[identity] = result
                completed += 1
                for child in dependents[identity]:
                    dependencies[child].remove(identity)
                    if not dependencies[child]:
                        ready.append(child)
        if len(results) != len(jobs):
            raise ProjectError('Not every planned producer completed')
    except BaseException:
        for future in pending:
            future.cancel()
        # Running stdlib thread tasks cannot be stopped safely. Drain running
        # tasks and cancel queued tasks; nothing is assembled or published.
        discard_pool(executor)
        raise
    if not shared:
        executor.shutdown(wait=True)
    return results, {
        'submitted_jobs': submitted,
        'completed_jobs': completed,
        'reused_jobs': len(reused or {}),
        'maximum_in_flight': peak,
    }


def execute_project(
    plan, output_map, *, omit_physics=None, adapt_slide=None, workers=1, backend=None, preconverted_results=None
):
    """Convert each retained named job once, returning unpublished bytes+receipt.

    Explicit output identities are mandatory. Library dependencies use native
    model `$animrigs`; ARIG4 has no nested rig-reference field. Legacy studio
    include pointers are cleared only after complete corresponding model links
    have been constructed. No input or destination file is written here.
    """
    verify_plan(plan)
    for key, value in (
        ('omit_physics', plan.profile.get('omit_physics', False) if omit_physics is None else omit_physics),
        ('adapt_slide', plan.profile.get('adapt_slide', False) if adapt_slide is None else adapt_slide),
    ):
        if not isinstance(value, bool):
            raise ProjectError(f'{key} must be an explicit boolean')
    effective_options = {
        'omit_physics': bool(plan.profile.get('omit_physics', False) if omit_physics is None else omit_physics),
        'adapt_slide': bool(plan.profile.get('adapt_slide', False) if adapt_slide is None else adapt_slide),
    }
    preservation = plan.profile.get('preserve_compatible_physics', False)
    if not isinstance(preservation, bool):
        raise ProjectError('preserve_compatible_physics must be an explicit boolean')
    if preservation and effective_options['omit_physics']:
        raise ProjectError('Physics preservation and omission conflict')
    effective_options['preserve_compatible_physics'] = preservation
    frame = plan.profile.get('normal_tangent_profile', 'packed')
    if frame not in ('packed', 'float32'):
        raise ProjectError('Unknown native normal/tangent profile')
    effective_options['normal_tangent_profile'] = frame
    hierarchy_mode = plan.profile.get('hierarchy_mode', 'reject')
    if hierarchy_mode not in ('reject', 'valve2013-full-weight-sampled', 'valve2013-ramp-sampled'):
        raise ProjectError('Unknown hierarchy baking policy')
    effective_options['hierarchy_mode'] = hierarchy_mode
    event_policy = plan.profile.get('event_policy', 'preserve')
    try:
        event_policy_name(event_policy)
    except AnimationError as exc:
        raise ProjectError(str(exc)) from exc
    effective_options['event_policy'] = event_policy
    from .animations import validate_codec_controls

    basis = plan.profile.get('datapoint_basis', 'preserve')
    error = plan.profile.get('compression_error')
    validate_codec_controls(basis, error)
    effective_options.update(datapoint_basis=basis, compression_error=error)
    for key, default in (('hierarchy_position_tolerance', 0.01), ('hierarchy_angular_tolerance', 0.001)):
        tolerance = plan.profile.get(key, default)
        if type(tolerance) not in (int, float) or not math.isfinite(tolerance) or tolerance <= 0:
            raise ProjectError('Hierarchy tolerances must be finite positive numbers')
        effective_options[key] = tolerance
    if not plan.jobs:
        raise ProjectError('Project has no source jobs')
    jobs = {job['identity']: job for job in plan.jobs}
    if len(jobs) != len(plan.jobs):
        raise ProjectError('Duplicate named jobs in plan')
    for job in plan.jobs:
        if any(row['label'] for row in job.get('source_include_records', [])):
            raise ProjectError(
                f'{job["identity"]}: named include labels require verified target semantics before translating to native rig references'
            )
    names = {}
    if not isinstance(output_map, dict):
        raise ProjectError('An explicit identity-to-output-path map is required')
    for identity, path in output_map.items():
        key = _identity(identity)
        if key in names:
            raise ProjectError(f'Duplicate normalized output identity: {key}')
        if not isinstance(path, str):
            raise ProjectError(f'Output path for {key} must be a string')
        names[key] = asset_path(path)
    missing = sorted(set(jobs) - set(names))
    extra = sorted(set(names) - set(jobs))
    if missing or extra:
        raise ProjectError(f'Output map must cover exactly planned identities; missing={missing}, extra={extra}')
    occupied = {}
    rig_names = {}
    sequence_namespaces = {}
    for identity, job in jobs.items():
        name = names[identity]
        suffix = '.rmdl' if job['role'] == 'model' else '.rrig'
        if not name.endswith(suffix):
            raise ProjectError(f'{identity}: expected output suffix {suffix}')
        rig_names[identity] = name[:-5] + '.rrig' if job['role'] == 'model' else name
        namespace = (name[4:-5] if name.startswith('mdl/') else name[:-5]) if job['role'] == 'model' else name[:-5]
        namespace = namespace.casefold()
        if namespace in sequence_namespaces:
            raise ProjectError(f'Output sequence namespace conflict: {identity} and {sequence_namespaces[namespace]}')
        sequence_namespaces[namespace] = identity
        routes = [name, rig_names[identity], name[:-5] + '.vg'] if job['role'] == 'model' else [name]
        for route in set(routes):
            key = route.casefold()
            if key in occupied:
                raise ProjectError(f'Output asset identity conflict: {route} ({identity}, {occupied[key]})')
            occupied[key] = identity

    def preorder(identity):
        result = []
        seen = {identity}

        def visit(parent):
            for dep in jobs[parent]['dependencies']:
                child = dep['identity']
                if child not in jobs or dep['key'] != jobs[child]['key']:
                    raise ProjectError(f'{parent}: unresolved or stale dependency job {child}')
                if child not in seen:
                    seen.add(child)
                    result.append(child)
                    visit(child)

        visit(identity)
        return result

    closures = {identity: preorder(identity) for identity in jobs}
    source_bytes = {identity: read_input(job['source']) for identity, job in jobs.items()}
    parents = {identity: _bone_parents(source_bytes[identity]) for identity in jobs}
    # These narrow structural checks are diagnostic prerequisites, not proof of
    # native runtime composition, retargeting, animation or rest-pose parity.
    structural = []
    for identity in plan.requested:
        model = parents[identity]
        for child in closures[identity]:
            library = parents[child]
            if not library:
                continue  # It only includes other libraries; those are in this list themselves.
            common = set(model) & set(library)
            if not common:
                raise ProjectError(f'{identity}: included rig {child} has no shared bone names')
            bad = [name for name in common if model[name] != library[name]]
            if bad:
                raise ProjectError(f'{identity}: included rig {child} has incompatible shared bone parents: {bad[:5]}')
            structural.append(
                {
                    'model': identity,
                    'library': child,
                    'shared_bone_names': len(common),
                    'check': 'shared-parent structural prerequisite only',
                }
            )
    # Check topological producer ordering before invoking even the first producer.
    produced = set()
    for job in plan.jobs:
        if any(dep['identity'] not in produced for dep in job['dependencies']):
            raise ProjectError('Plan jobs are not dependency-first')
        produced.add(job['identity'])
    outputs = {}
    output_keys = {}
    native_guids = {}
    receipts = {}
    entries = []
    expected_inputs = {r['path']: r['sha256'] for r in plan.inputs}
    for identity, job in jobs.items():
        path = str(Path(job['source']).resolve())
        if (
            expected_inputs.get(path) != job['source_sha256']
            or hashlib.sha256(source_bytes[identity]).hexdigest() != job['source_sha256']
        ):
            raise ProjectError(f'{identity}: source job is unplanned or changed')
        for companion in job.get('companions', {}).values():
            if expected_inputs.get(str(Path(companion['path']).resolve())) != companion['sha256']:
                raise ProjectError(f'{identity}: companion job is unplanned or changed')

    def merge(name, raw):
        asset_path(name)
        key = name.casefold()
        if name.endswith(('.rmdl', '.rrig', '.rseq')):
            guid = asset_guid(name)
            if guid in native_guids and native_guids[guid] != name:
                raise ProjectError(f'Native GUID identity conflict: {name} and {native_guids[guid]}')
            native_guids[guid] = name
        if key in output_keys:
            previous = output_keys[key]
            if previous != name or outputs[previous] != raw:
                raise ProjectError(f'Conflicting converted output identity: {name}')
            return
        output_keys[key] = name
        outputs[name] = raw

    profile = plan.profile
    raw_material_maps = profile.get('material_maps', {})
    if not isinstance(raw_material_maps, dict):
        raise ProjectError('material_maps must map declared model identities to exact material maps')
    material_maps = {}
    for identity, mapping in raw_material_maps.items():
        key = _identity(identity)
        if key in material_maps or key not in jobs or jobs[key]['role'] != 'model' or not isinstance(mapping, dict):
            raise ProjectError(f'Invalid, duplicate or unused model material-map identity: {identity}')
        material_maps[key] = mapping
        resolve_material_map(parse_model(source_bytes[key]).materials, mapping)
    raw_collision_maps = profile.get('collision_maps', {})
    if not isinstance(raw_collision_maps, dict):
        raise ProjectError('collision_maps must map exact model identities to explicit target collision mappings')
    collision_maps = {}
    for identity, mapping in raw_collision_maps.items():
        key = _identity(identity)
        if key in collision_maps or key not in jobs or jobs[key]['role'] != 'model' or not isinstance(mapping, dict):
            raise ProjectError(f'Invalid, duplicate or unused model collision-map identity: {identity}')
        collision_maps[key] = mapping
    # Resolve all native routes and GUIDs before starting producers. The slide
    # adaptation can append at most one label with a fixed suffix; reserve each
    # possible source-label-derived route without decoding animation channels.
    reserved_routes = {}
    required_routes = {}
    route_owners = {}
    guid_owners = {}
    orphan_proofs = {}
    sizes = {str(Path(row['path']).resolve()): row['size'] for row in plan.inputs}
    for identity, job in jobs.items():
        name = names[identity]
        labels = model_sequence_names(source_bytes[identity])
        if len(labels) != len(set(labels)):
            raise ProjectError(f'{identity}: duplicate source sequence labels')
        namespace = (
            ('animseq/' + name[4:-5] if name.startswith('mdl/') else 'animseq/' + name[:-5])
            if job['role'] == 'model'
            else 'animseq/' + name[:-5]
        )
        sequences = sequence_paths(labels, namespace)
        orphan_rows = unreferenced_model_animation_labels(source_bytes[identity])
        orphan_labels = [row['output_label'] for row in orphan_rows]
        orphan_proofs[identity] = {
            row['source_animation_index']: {'label': row['output_label'], 'paths': set()} for row in orphan_rows
        }
        orphan_paths = sequence_paths(labels + orphan_labels, namespace)[len(labels) :]
        routes = {name, rig_names[identity], *sequences, *orphan_paths}
        required_routes[identity] = {name, rig_names[identity], *sequences}
        for row, path in zip(orphan_rows, orphan_paths):
            orphan_proofs[identity][row['source_animation_index']]['paths'].add(path)
        if job['role'] == 'model':
            routes.add(name[:-5] + '.vg')
            if effective_options['preserve_compatible_physics']:
                embedded = embedded_companions(source_bytes[identity]).get('physics')
                external = job.get('companions', {}).get('physics')
                kept = embedded or (external and sizes[str(Path(external['path']).resolve())] > 0)
            elif effective_options['omit_physics']:
                from .physics import ragdoll_physics

                beside = Path(job['source']).with_suffix('.phy')
                kept, _ = ragdoll_physics(
                    embedded_companions(source_bytes[identity]).get('physics', b''),
                    read_input(beside) if beside.is_file() else b'',
                    expected_checksum=parse_model(source_bytes[identity]).checksum,
                )
            else:
                kept = None
            if kept:
                phy = name[:-5] + '.phy'
                routes.add(phy)
                required_routes[identity].add(phy)
        if effective_options['adapt_slide']:
            for label in labels:
                generated = sequence_paths(labels + [label + '_s3_twohanded_slide'], namespace)[-1]
                routes.add(generated)
                alternatives = sequence_paths(labels + [label + '_s3_twohanded_slide'] + orphan_labels, namespace)[
                    len(labels) + 1 :
                ]
                routes.update(alternatives)
                for row, path in zip(orphan_rows, alternatives):
                    orphan_proofs[identity][row['source_animation_index']]['paths'].add(path)
        reserved_routes[identity] = routes
        for route in sorted(routes):
            asset_path(route)
            key = route.casefold()
            if key in route_owners and route_owners[key] != identity:
                raise ProjectError(f'Preflight output asset identity conflict: {route}')
            route_owners[key] = identity
            if route.endswith(('.rmdl', '.rrig', '.rseq')):
                guid = asset_guid(route)
                if guid in guid_owners and guid_owners[guid] != route:
                    raise ProjectError(f'Preflight native GUID identity conflict: {route} and {guid_owners[guid]}')
                guid_owners[guid] = route
    sizes = {str(Path(row['path']).resolve()): row['size'] for row in plan.inputs}
    largest_job_bytes = 0
    largest_animation_work = 0
    for job in plan.jobs:
        paths = {str(Path(job['source']).resolve())}
        paths.update(str(Path(row['path']).resolve()) for row in job.get('companions', {}).values())
        largest_job_bytes = max(largest_job_bytes, sum(sizes[path] for path in paths))
        resources = preflight_model_animation_resources(source_bytes[job['identity']], include_unreferenced=True)
        largest_animation_work = max(largest_animation_work, resources['estimated_peak_decode_bytes'])
    execution = resolve_execution(
        workers,
        backend,
        len(jobs),
        largest_job_bytes,
        expanded_work_bytes=largest_animation_work + (192 * 1024**2 if event_policy != 'preserve' else 0),
    )
    memory = execution.get('available_memory_bytes')
    retained_budget = memory if memory is not None else 128 * 1024**2
    retained_bytes = 0
    execution['retained_output_budget_bytes'] = retained_budget
    payloads = {}
    for identity, job in jobs.items():
        payload = {
            'identity': identity,
            'role': job['role'],
            'source': job['source'],
            'asset_name': names[identity],
            **effective_options,
            'sequence_workers': workers if len(jobs) == 1 else 1,
            'sequence_backend': backend if len(jobs) == 1 else None,
            'material_map': material_maps.get(identity),
            'collision_mapping': collision_maps.get(identity),
        }
        # Refuse non-data objects before ProcessPoolExecutor can pickle payloads.
        payloads[identity] = json.loads(json.dumps(payload))

    def validate_result(identity, result):
        nonlocal retained_bytes
        if not isinstance(result, tuple) or len(result) != 2:
            raise ProjectError(f'{identity}: producer did not return outputs and receipt')
        converted, receipt = result
        if (
            not isinstance(converted, dict)
            or not isinstance(receipt, dict)
            or not isinstance(receipt.get('inputs'), dict)
        ):
            raise ProjectError(f'{identity}: malformed producer result')
        for path, sha in receipt['inputs'].items():
            if expected_inputs.get(str(Path(path).resolve())) != sha:
                raise ProjectError(f'Converter consumed unplanned/changed input: {path}')
        if receipt.get('rig') != rig_names[identity]:
            raise ProjectError(f'{identity}: converter rig identity differs from explicit output map')
        if jobs[identity]['role'] == 'model' and receipt.get('model') != names[identity]:
            raise ProjectError(f'{identity}: converter model identity differs from explicit output map')
        if not required_routes[identity] <= set(converted):
            raise ProjectError(f'{identity}: producer omitted planned asset routes')
        orphan_rows = [
            row for row in receipt.get('sequences', []) if row.get('kind') == 'unreferenced-global-animation'
        ]
        expected_orphans = orphan_proofs[identity]
        indices = [row.get('source_animation_index') for row in orphan_rows]
        if len(indices) != len(expected_orphans) or set(indices) != set(expected_orphans):
            raise ProjectError(f'{identity}: producer did not preserve exactly the planned orphan animation identities')
        for row in orphan_rows:
            expected = expected_orphans[row['source_animation_index']]
            if (
                row.get('label') != expected['label']
                or row.get('path') not in expected['paths']
                or row['path'] not in converted
            ):
                raise ProjectError(
                    f'{identity}: orphan animation label or native route differs from the planned alternatives'
                )
        for route, raw in converted.items():
            if route != 'conversion.json' and route not in reserved_routes[identity]:
                raise ProjectError(f'{identity}: producer returned unplanned output route {route}')
            if not isinstance(raw, (bytes, bytearray)):
                raise ProjectError(f'{identity}: producer output is not bytes: {route}')
        size = sum(len(raw) + len(route.encode('utf8')) + 128 for route, raw in converted.items())
        size += len(json.dumps(receipt).encode('utf8'))
        if retained_bytes + size > retained_budget:
            raise ProjectError(
                f'Retained converted output budget exceeded by {identity}: '
                f'{retained_bytes+size} bytes exceeds {retained_budget}; no output was published'
            )
        retained_bytes += size

    # Recheck hashes immediately before producer submission and again after all
    # producers. Publication remains exclusively the caller's later operation.
    verify_plan(plan)
    del source_bytes
    reused = {}
    if preconverted_results is not None:
        if not isinstance(preconverted_results, dict) or not set(preconverted_results) <= set(jobs):
            raise ProjectError('Reuse identities must be an exact subset of planned jobs')
        for identity, entry in preconverted_results.items():
            reused[identity] = _admit_reuse(identity, entry, plan, names, effective_options)
            validate_result(identity, reused[identity])
    produced_results, statistics = _schedule_producers(plan.jobs, payloads, execution, validate_result, reused)
    execution = {
        **execution,
        **statistics,
        'scheduling': 'bounded dependency-ready jobs',
        'assembly_order': 'plan.jobs',
        'retained_output_bytes': retained_bytes,
        'thread_reservation': 'none; OS schedules workers',
    }
    for job in plan.jobs:
        identity = job['identity']
        converted, receipt = produced_results[identity]
        for path, sha in receipt['inputs'].items():
            if expected_inputs.get(str(Path(path).resolve())) != sha:
                raise ProjectError(f'Converter consumed unplanned/changed input: {path}')
        if receipt.get('rig') != rig_names[identity]:
            raise ProjectError(f'{identity}: converter rig identity differs from explicit output map')
        converted = dict(converted)
        converted.pop('conversion.json', None)
        target_names = [receipt['rig']]
        if job['role'] == 'model':
            target_names.append(receipt['model'])
        for target in target_names:
            converted[target] = _clear_legacy_includes(
                converted[target], external_model=job['role'] == 'model' and target == receipt['model']
            )
        links = [rig_names[identity]] + [rig_names[child] for child in closures[identity]]
        if job['role'] == 'model':
            receipt['packaging_contract']['model']['$animrigs'] = links
        receipt['source_include_translation'] = {
            'declared': [d['identity'] for d in job['dependencies']],
            'source_records': job.get('source_include_records', []),
            'transitive_preorder': closures[identity],
            'legacy_header_fields_cleared': [348],
            'external_model_marker': -1 if job['role'] == 'model' else 0,
            'native_model_animrigs': links if job['role'] == 'model' else None,
            'library_binding': 'provided through each consuming model ordered $animrigs',
        }
        receipt['outputs'] = _hashes(converted)
        for path, raw in converted.items():
            merge(path, raw)
        for row in receipt['sequences']:
            entries.append({'_type': 'aseq', '_path': row['path']})
        entries.append(
            {'_type': 'arig', '_path': receipt['rig'], '$sequences': receipt['packaging_contract']['rig']['$sequences']}
        )
        if job['role'] == 'model':
            entries.append({'_type': 'mdl_', '_path': receipt['model'], '$animrigs': links})
        receipts[identity] = receipt
    verify_plan(plan)
    # Every package GUID relationship must point at a produced exact asset route.
    for entry in entries:
        for field in ('$animrigs', '$sequences'):
            for ref in entry.get(field, []):
                if ref not in outputs:
                    raise ProjectError(f'Dangling native {field} asset reference: {ref}')
    unique_entries = {}
    for entry in entries:
        key = (entry['_type'], entry['_path'].casefold())
        if key in unique_entries and unique_entries[key] != entry:
            raise ProjectError(f'Conflicting package declarations: {key}')
        unique_entries.setdefault(key, entry)
    receipt = {
        'schema': 1,
        'target': 'Apex Season 3',
        'writer_fingerprint': writer_fingerprint(),
        'plan': plan.to_dict(),
        'output_map': names,
        'effective_options': effective_options,
        'execution_key': _digest(
            {'jobs': [j['key'] for j in plan.jobs], 'outputs': names, 'options': effective_options}
        ),
        'execution': execution,
        'jobs': receipts,
        'packaging_entries': list(unique_entries.values()),
        'structural_checks': structural,
        'inputs': expected_inputs,
        'outputs': _hashes(outputs),
        'report': {
            'role': 'project',
            'models': sum(j['role'] == 'model' for j in plan.jobs),
            'libraries': sum(j['role'] == 'library' for j in plan.jobs),
            'execution': execution,
            'runtime_validation': 'not performed',
        },
        'runtime_validation': 'not performed',
    }
    outputs['conversion.json'] = (json.dumps(receipt, indent=2) + '\n').encode()
    return outputs, receipt
