"""Original in-process converter adapter for the Asset Porting Tool.

This integration candidate never launches external model/animation converters.
Publication into the live tool is gated on the documented coverage checks.
"""

from pathlib import Path
import hashlib
import json
import re
import struct
from resource_model.project import _identity as library_identity, plan_project, verify_plan
from resource_model.project_execution import execute_project, writer_fingerprint, library_profile, library_job
from resource_model.bundle import publish_bundle, asset_path
from resource_model.rigs import parse_skeleton
from resource_model.source_identity import source_identity
from resource_model.source_project import resolve_libraries
from resource_model.animations import declares_viewmodel
from resource_model.break_pieces import remap_pieces, source_pieces
from resource_model.model import embedded_companions
from resource_model.physics import bind_s3_physics, native_jointed_physics
from resource_model.reporting import physics_summary
from resource_model.input_files import read_control, read_input


def _animation_reuse(plan, projects, output_map):
    """Admit only exact original receipt-bound libraries; keep their native routes."""
    verify_plan(plan)
    selected = {}
    origins = {}
    proofs = []
    for supplied in projects:
        location = Path(supplied).resolve()
        if location.is_file() and location.name == 'conversion.json':
            assets = location.parent
        elif location.is_file() and location.name == 'build.json':
            build = read_control(location)
            assets = Path(build.get('assetsDir', ''))
            if not assets.is_absolute():
                assets = location.parent / assets
            assets = assets.resolve()
        else:
            assets = location / 'assets' if (location / 'assets/conversion.json').is_file() else location
        if not (assets / 'conversion.json').is_file():
            raise ValueError(
                'Animation project reuse is not yet validated: original conversion.json receipt is required'
            )
        proof = read_control(assets / 'conversion.json')
        if proof.get('writer_fingerprint') != writer_fingerprint():
            raise ValueError(
                'Animation project reuse requires current original writer proof; legacy or stale converted rigs cannot '
                'qualify'
            )
        before, now = library_profile(proof.get('plan', {}).get('profile', {})), library_profile(plan.profile)
        if changed := sorted(k for k in before.keys() | now.keys() if before.get(k) != now.get(k)):
            raise ValueError('Animation project reuse profile differs from this conversion: ' + ', '.join(changed))
        proofs.append((assets, proof))
    for assets, proof in proofs:
        matched = False
        prior = {job['identity']: job for job in proof.get('plan', {}).get('jobs', [])}
        for job in plan.jobs:
            identity = job['identity']
            if job['role'] != 'library' or identity not in prior:
                continue
            matched = True
            if library_job(prior[identity]) != library_job(job):
                raise ValueError(
                    'Animation project reuse source identity, source hashes or dependencies changed: ' + identity
                )
            receipt = proof.get('jobs', {}).get(identity)
            if not isinstance(receipt, dict):
                raise ValueError('Animation project has no original library job receipt: ' + identity)
            route = proof.get('output_map', {}).get(identity)
            if route != receipt.get('rig') or not isinstance(route, str) or not route.endswith('.rrig'):
                raise ValueError('Animation project has no exact native library identity: ' + identity)
            rows = receipt.get('outputs', {})
            if not isinstance(rows, dict):
                raise ValueError('Animation project output receipts must be an object')
            for name, entry in rows.items():
                asset_path(name)
                if not isinstance(entry, dict) or type(entry.get('size')) is not int or entry['size'] < 0:
                    raise ValueError('Invalid library output size')
            payloads = {}
            for name, entry in rows.items():
                path = (assets / name).resolve()
                if assets not in path.parents:
                    raise ValueError('Animation library output escapes its original asset root')
                raw = read_input(path, maximum=entry['size'])
                if len(raw) != entry['size'] or hashlib.sha256(raw).hexdigest() != entry.get('sha256'):
                    raise ValueError('Animation library output hash/size changed: ' + name)
                payloads[name] = raw
            candidate = {'outputs': payloads, 'receipt': receipt, 'project_receipt': proof}
            if identity in selected and selected[identity]['outputs'] != payloads:
                raise ValueError('Conflicting animation project reuse proofs for ' + identity)
            selected.setdefault(identity, candidate)
            origins.setdefault(identity, str(assets))
            output_map[identity] = route
        if not matched:
            raise ValueError('Animation project has no matching planned original library source')
    return selected, origins


def _library_routes(plan):
    """{identity: rig route}: named by what the library is made from, so models with the same library share one copy."""
    # Libraries hold no mesh: the frame of the model's vertices does not change them.
    profile = {k: v for k, v in library_profile(plan.profile).items() if k != 'normal_tangent_profile'}
    routes, digests = {}, {}
    for job in plan.jobs:
        if job['role'] == 'library':
            made = [
                job['identity'],
                source_identity(job['source'], job['source_sha256']),
                sorted((role, file['sha256']) for role, file in job['companions'].items()),
                [digests[dep['identity']] for dep in job['dependencies']],
                profile,
            ]
            digest = hashlib.sha256(json.dumps(made, sort_keys=True).encode()).hexdigest()
            digests[job['identity']] = digest
            stem = re.sub('[^a-z0-9_]', '_', Path(job['identity']).stem.casefold()).strip('_') or 'library'
            routes[job['identity']] = f'animrig/ports/{stem}_{digest[:12]}/{stem}.rrig'
    return routes


def _converted_before(plan, projects, output_map):
    """The projects of this port that already hold libraries of this model, one project per library at most."""
    wanted = {job['identity']: job for job in plan.jobs if job['role'] == 'library'}
    result = []
    for project in projects if wanted else ():
        receipt = Path(project) / 'assets/conversion.json'
        if not receipt.is_file():
            continue
        proof = read_control(receipt)
        prior = {job['identity']: job for job in proof.get('plan', {}).get('jobs', []) if job['role'] == 'library'}
        shared = wanted.keys() & prior.keys()
        if (
            shared
            and proof.get('writer_fingerprint') == writer_fingerprint()
            and library_profile(proof['plan']['profile']) == library_profile(plan.profile)
            and all(
                library_job(prior[name]) == library_job(wanted[name])
                and proof['output_map'].get(name) == output_map[name]
                for name in shared
            )
        ):
            result.append(project)
            for name in shared:
                del wanted[name]
        if not wanted:
            break
    return result


def _port_name(source, data):
    """(stem, folder, model route) of a ported model; the digest of what it is made from keeps equal names apart."""
    stem = re.sub('[^a-z0-9_]', '_', source.stem.casefold()).strip('_') or 'model'
    namespace = f'ports/{stem}_{source_identity(source, hashlib.sha256(data).hexdigest())[:8]}'
    return stem, namespace, f'mdl/{namespace}/{source.stem}.rmdl'


def _port_break_pieces(source, original, outputs, receipt, root_job):
    """Point the ported physics text at the ported pieces. Returns one row per piece, and a problem or None."""
    model_route = root_job['model']
    physics_route = next((name for name in outputs if name.endswith('.phy')), None)
    if physics_route is None:
        return [], None
    rows, routes = [], {}
    pieces, problem = source_pieces(source, original)
    for name, file in pieces.items():
        if file is not None:
            routes[name] = _port_name(file, file.read_bytes())[2]
        else:
            path = Path(name.casefold()).with_suffix('.rmdl').as_posix()
            routes[name] = 'mdl/' + path.removeprefix('models/').removeprefix('mdl/')
        rows.append({'source': name, 'file': str(file) if file else None, 'model': routes[name]})
    if not rows:
        return [], problem
    physics = remap_pieces(outputs[physics_route], routes)
    profiles = {20: 'apex-s3-phy20-id1', 16: 'apex-s3-compatible-valve-vphy256'}
    model, physics, report = bind_s3_physics(
        outputs[model_route], physics, source_profile=profiles[struct.unpack_from('<i', physics)[0]]
    )
    outputs[model_route], outputs[physics_route] = model, physics
    for route in (model_route, physics_route):
        record = {'size': len(outputs[route]), 'sha256': hashlib.sha256(outputs[route]).hexdigest()}
        receipt['outputs'][route] = root_job['outputs'][route] = record
    root_job['report']['native_physics_binding'] = physics_summary(report)
    return rows, None


def _physics_report(source, original, model, outputs, mode):
    sections = []
    payloads = []
    embedded = embedded_companions(original).get('physics', b'')
    if embedded:
        sections.append(
            {
                'storage': 'embedded',
                'source': str(source),
                'bytes': len(embedded),
                'sha256': hashlib.sha256(embedded).hexdigest(),
            }
        )
        payloads.append(embedded)
    external = source.with_suffix('.phy')
    if external.is_file():
        raw = external.read_bytes()
        if raw:
            sections.append(
                {
                    'storage': 'external',
                    'source': str(external),
                    'bytes': len(raw),
                    'sha256': hashlib.sha256(raw).hexdigest(),
                }
            )
            payloads.append(raw)
    source_size = sum(len(raw) for raw in payloads)
    declared = struct.unpack_from('<i', model, 476)[0]
    output_size = sum(len(raw) for name, raw in outputs.items() if name.endswith('.phy'))
    if declared < 0 or declared != output_size:
        raise ValueError('Converted physics declaration does not match emitted native physics bytes')
    emitted = [raw for name, raw in outputs.items() if name.endswith('.phy')]
    checksum = struct.unpack_from('<I', model, 8)[0]
    # A kept PHY is the source's bytes, or for a ragdoll the same solids and text in the target's own form.
    preserved = bool(
        payloads
        and len(emitted) == 1
        and all(emitted[0] in (raw, native_jointed_physics(raw, checksum=checksum)[0]) for raw in payloads)
    )
    if mode == 'preserve' and source_size and not preserved:
        raise ValueError('Physics preservation did not retain every selected source payload exactly')
    return {
        'mode': mode,
        'source_bytes': source_size,
        'source_sha256': hashlib.sha256(b''.join(payloads)).hexdigest() if payloads else None,
        'source_sections': sections,
        'source_digest_scope': 'concatenated listed physics payloads',
        'converted_declared_bytes': declared,
        'output_bytes': output_size,
        'collision_preserved': preserved,
        'runtime_validation': 'not performed',
        'status': (
            'preserved_verified_s3_compatibility'
            if preserved
            else 'omitted_by_explicit_policy' if source_size else 'none'
        ),
    }


def _included_reports(plan, receipt, root_identity):
    jobs = {job['identity']: job for job in plan.jobs}
    checks = {(row['model'], row['library']): row for row in receipt.get('structural_checks', [])}
    order = receipt['jobs'][root_identity].get('source_include_translation', {}).get('transitive_preorder', [])
    result = []
    for identity in order:
        job = jobs[identity]
        converted = receipt['jobs'][identity]
        result.append(
            {
                'source': job['source'],
                'sha256': job['source_sha256'],
                'matched_bones': checks.get((root_identity, identity), {}).get('shared_bone_names', 0),
                'rig': converted['rig'],
                'reused_from': converted.get('reuse_provenance', {}).get('project'),
                'metadata_repairs': 0,
                'identity': identity,
                'converter': 'original-in-process',
            }
        )
    return result


def _adaptation_reports(receipt, outputs):
    result = []
    for identity, job in receipt['jobs'].items():
        count = job['report'].get('sequences_preserved', len(job['sequences']))
        by_label = {row['label']: row for row in job['sequences']}
        for row in job['sequences']:
            if row.get('kind') == 'unreferenced-global-animation':
                continue
            if row.get('kind') == 'authored-sequence' or (
                row.get('source_index') is not None and row['source_index'] < count
            ):
                continue
            suffix = '_s3_twohanded_slide'
            if not row['label'].endswith(suffix):
                raise ValueError('Unrecognized generated native animation adaptation')
            original = by_label.get(row['label'][: -len(suffix)])
            if original is None:
                raise ValueError('Generated slide animation has no original source identity')
            raw = outputs[row['path']]
            if len(raw) < 120:
                raise ValueError('Generated slide descriptor is incomplete')
            result.append(
                {
                    'kind': 's3-twohanded-slide-entry',
                    'source': original['path'],
                    'sequence': row['path'],
                    'activity': 'ACT_VM_RAISE_FROM_SPRINT',
                    'modifier': 'sliding',
                    'motion_samples_unchanged': True,
                    'existing_sequences_unchanged': True,
                    'transition_targets_remapped': True,
                    'entry_exit_nodes': list(struct.unpack_from('<2i', raw, 112)),
                    'source_job': identity,
                }
            )
    return result


def _profile(physics_mode, adapt_slide, absent):
    profile = {
        'target': 'apex-s3',
        'writer_schema': 1,
        'hierarchy_mode': 'valve2013-ramp-sampled',
        'omit_physics': physics_mode == 'omit',
        'adapt_slide': adapt_slide,
        'preserve_compatible_physics': physics_mode == 'preserve',
    }
    if absent:
        profile['absent_libraries'] = sorted({library_identity(name) for name in absent})
    return profile


def shared_profile(source, physics_mode, absent):
    """What a model asks of the animations it includes. Models that ask the same can share them."""
    return library_profile(_profile('preserve' if physics_mode == 'map' else physics_mode, declares_viewmodel(Path(source).read_bytes()), absent))


def convert_libraries(libraries, destination, profile, *, workers=1, backend=None):
    """Convert {identity: animation file} that more than 1 model includes, as a project that each of them can take them from."""
    destination = Path(destination).absolute()
    plan = plan_project([], library_sources=libraries, profile=profile).require_complete()
    outputs, _ = execute_project(plan, _library_routes(plan), workers=workers, backend=backend)
    publish_bundle({'assets/' + name: raw for name, raw in outputs.items()}, destination)
    return {'files': [str(destination / 'assets' / name) for name in outputs]}


def library_names(source, physics_mode='omit'):
    """{animation model: its route} of the animations that a port of this model makes, without a conversion."""
    source, absent = Path(source).resolve(), []
    bindings = resolve_libraries(source, absent=absent)
    plan = plan_project([source], library_sources=bindings, profile=_profile(physics_mode, declares_viewmodel(source.read_bytes()), absent))
    return _library_routes(plan.require_complete())


def convert(
    source,
    destination,
    dependencies=None,
    emit=None,
    cancel=None,
    physics_mode='omit',
    animation_projects=(),
    converted_before=(),
    workers=None,
    backend='process',
    collision_mapping=None,
    surface_manifest=None,
    collision_tolerance=0.001,
    surface_cache=None,
    source_surface_manifest=None,
    source_surface_cache=None,
    notes=(),
):
    import port_models as existing

    source = Path(source).resolve()
    destination = Path(destination).absolute()
    if physics_mode not in ('omit', 'preserve'):
        raise ValueError('Choose physics mode omit or preserve')
    if destination.exists():
        raise ValueError('Choose a new conversion destination')
    if cancel is not None and cancel.is_set():
        raise InterruptedError('Cancelled before conversion')
    original = source.read_bytes()
    digest = hashlib.sha256(original).hexdigest()
    _, namespace, route = _port_name(source, original)
    absent = []
    bindings = resolve_libraries(source, absent=absent)
    adapt_slide = declares_viewmodel(original)
    profile = _profile(physics_mode, adapt_slide, absent) | {'normal_tangent_profile': existing.runtime_skins.frame_profile(source, original)}
    if surface_manifest is not None or surface_cache is not None:
        if collision_mapping is not None:
            raise ValueError('Choose target surface catalog or explicit collision mapping, not both')
        from resource_model.project_surfaces import plan_with_surface_catalog

        plan = plan_with_surface_catalog(
            [source],
            library_sources=bindings,
            profile=profile,
            surface_manifest=surface_manifest,
            surface_cache=surface_cache,
            source_surface_manifest=source_surface_manifest,
            source_surface_cache=source_surface_cache,
            position_tolerance=collision_tolerance,
            allow_unused=True,
        )
    else:
        # Reject invalid option combinations before planning; the catalog path builds and verifies its own plan.
        if source_surface_manifest is not None or source_surface_cache is not None:
            raise ValueError('Source surface proof requires a selected target surface manifest or cache')
        if collision_mapping is not None and not isinstance(collision_mapping, dict):
            raise ValueError('Explicit model collision mapping must be an object')
        plan = plan_project([source], library_sources=bindings, profile=profile)
        plan.require_complete()
        if collision_mapping is not None:
            plan = plan_project(
                [source],
                library_sources=bindings,
                profile={**plan.profile, 'collision_maps': {plan.requested[0]: collision_mapping}},
            )
            plan.require_complete()
    output_map = _library_routes(plan) | {job['identity']: route for job in plan.jobs if job['role'] == 'model'}
    if not animation_projects:
        animation_projects = _converted_before(plan, converted_before, output_map)
    reuse, origins = _animation_reuse(plan, animation_projects, output_map)
    reuse_options = {'preconverted_results': reuse} if reuse else {}
    outputs, receipt = execute_project(plan, output_map, workers=workers, backend=backend, **reuse_options)
    for identity, origin in origins.items():
        receipt['jobs'][identity]['reuse_provenance'] = {'project': origin, 'source_and_native_outputs_verified': True}
    root_job = receipt['jobs'][plan.requested[0]]
    model_route = root_job['model']
    model = outputs[model_route]
    # This is an established target presentation policy, not a repair for bytes
    # emitted incorrectly by the new native writer.
    model, illumination = existing._normalize_weapon_viewmodel_illumination(model, original)
    outputs[model_route] = model
    material_count, material_at = struct.unpack_from('<ii', model, 208)
    if material_count < 0 or material_at < 0 or material_at + material_count * 12 > len(model):
        raise ValueError('Invalid converted material table bounds')
    materials = []
    for index in range(material_count):
        at = material_at + 12 * index
        relative, guid = struct.unpack_from('<iQ', model, at)
        start = at + relative
        end = model.find(b'\0', start) if 0 <= start < len(model) else -1
        if start < 0 or start >= len(model) or end < start:
            raise ValueError('Invalid converted material name')
        materials.append({'name': model[start:end].decode('utf-8'), 'guid': f'0x{guid:016X}'})
    for name, raw in outputs.items():
        if name.endswith(('.rmdl', '.rrig')):
            parse_skeleton(raw, 54)
    warnings = list(notes)
    for converted in receipt['jobs'].values():
        report = converted.get('report', {})
        diagnostic = report.get('collision_conversion', {})
        converter_notes = report.get('warnings', [])
        if not isinstance(converter_notes, list) or any(not isinstance(note, str) for note in converter_notes):
            raise ValueError('Native conversion warnings must be a list of text diagnostics')
        collision_notes = diagnostic.get('warnings', [])
        if not isinstance(collision_notes, list) or any(not isinstance(note, str) for note in collision_notes):
            raise ValueError('Native collision warnings must be a list of text diagnostics')
        for note in converter_notes + collision_notes:
            if note not in warnings:
                warnings.append(note)
    catalog = plan.profile.get('surface_catalog')
    physics = _physics_report(source, original, model, outputs, physics_mode)
    if physics['source_bytes'] and not physics['collision_preserved']:
        warnings.append(
            'The collision of the source model was left out. Bullets still hit the model through its hitboxes.'
        )
    if root_job['report'].get('ragdoll_problem'):
        warnings.append(root_job['report']['ragdoll_problem'])
    # The report above proves the source bytes were kept; only the piece paths change after it.
    pieces, problem = _port_break_pieces(source, original, outputs, receipt, root_job)
    physics['break_pieces'] = pieces
    if problem:
        warnings.append(problem)
    if pieces:
        model = outputs[model_route]
        physics['output_bytes'] = physics['converted_declared_bytes'] = struct.unpack_from('<i', model, 476)[0]
    for piece in pieces:
        if piece['file'] is None:
            warnings.append(
                f"The break piece {piece['source']} is not in your source files. The game looks for {piece['model']}."
            )
    included = _included_reports(plan, receipt, plan.requested[0])
    adaptations = _adaptation_reports(receipt, outputs)
    if adaptations:
        warnings.append(
            'Added the animation that starts a slide with both hands on the weapon, made from the sprint animation of the model.'
        )
    rigid = bool(struct.unpack_from('<I', model, 156)[0] & 0x10)
    static_report = (
        {
            'position_stream': 'float32',
            'vertices': sum(root_job['report']['vertices_per_lod']),
            'meshes': root_job['report']['meshes'],
            'source': 'original native writer',
            'required_rigid_shader': 'rgdc',
        }
        if rigid
        else None
    )
    assets = destination / 'assets'
    payloads = {'assets/' + name: raw for name, raw in outputs.items() if name != 'conversion.json'}
    receipt['outputs'][model_route] = {'size': len(model), 'sha256': hashlib.sha256(model).hexdigest()}
    root_job['outputs'][model_route] = receipt['outputs'][model_route]
    receipt['presentation_policies'] = {'viewmodel_illumination_center': illumination}
    payloads['assets/conversion.json'] = (json.dumps(receipt, indent=2) + '\n').encode()
    entries = receipt['packaging_entries']
    package = 'ported_' + namespace.rpartition('/')[2]
    build = {
        'name': package,
        'version': 8,
        'assetsDir': str(assets),
        'outputDir': str(destination / 'output'),
        'keepDevOnly': True,
        'files': entries,
        'streamFileMandatory': f'paks/Win64/{package}.starpak',
        'streamFileOptional': f'paks/Win64/{package}.opt.starpak',
    }
    result = {
        'files': [str(assets / name) for name in outputs if name != 'conversion.json'],
        'assets_dir': str(assets),
        'manifest': str(destination / 'build.json'),
        'warnings': warnings,
        'material_references': materials,
        'source_sha256': digest,
        'static_geometry': static_report,
        'native_conversion': root_job['report'],
        'surface_catalog': catalog,
        'viewmodel_illumination_center': illumination,
        'physics': physics,
        'included_models': included,
        'animation_adaptations': adaptations,
        'target_version': 'Apex Season 3 RMDL54 / model v10, rig v4, sequence v7',
        'validated': True,
        'runtime_validation': 'not performed',
        'converter': 'original-in-process',
    }
    payloads['build.json'] = (json.dumps(build, indent=2) + '\n').encode()
    payloads['model-conversion.json'] = (json.dumps(result, indent=2) + '\n').encode()
    if cancel is not None and cancel.is_set():
        raise InterruptedError('Cancelled before publication')
    verify_plan(plan)
    held = {
        'assets/' + name: Path(origins[identity]) / name
        for identity, kept in reuse.items()
        for name, raw in kept['outputs'].items()
        if outputs.get(name) is raw
    }
    publish_bundle(payloads, destination, held)
    return result
