"""Original map delivery configuration from successful shared-project lineage.

This composes existing producer results. It does not rebuild assets, inspect BSP
bytes, choose a map by directory name, or certify runtime rendering/gameplay.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


from map_naming import is_map_name
import copy
import hashlib
import json
from pathlib import Path
import re
import universal_pipeline as workflow
import universal_project as project_api

PROFILE = 'resource-source-map-test-profile-v1'
STAGE = 'resource-map-workflow-stage-v1'
EXTENSIONS = {
    'assemble-environment': 'environment_stage',
    'assemble-sky': 'sky_stage',
    'assemble-cubemaps': 'cubemap_stage',
    'assemble-audio': 'audio_stage',
    'assemble-particles': 'particles_stage',
    'assemble-color-correction': 'color_correction_stage',
}


def derive(
    *,
    output,
    base_profile=None,
    terminal_stage=None,
    from_job=None,
    registry=None,
    version=None,
    source_sha256=None,
    isolation_revision=None
):
    if registry is None:
        registry = project_api.active_project_path()
    if not registry:
        raise ValueError('Choose a shared project with --project or --registry')
    registry = workflow.path(registry)
    project = project_api.load_project(registry)
    artifacts = {a['id']: a for a in project['artifacts']}
    # Registered paths were canonicalized on graph insertion. Avoid thousands
    # of filesystem parent/link probes merely to build this metadata index.
    by_path = {str(Path(a['path'])).casefold(): a for a in artifacts.values()}
    jobs = {j['id']: j for j in project['jobs']}
    documents, digests, inputs = {}, {}, {}

    def path(raw):
        return workflow.path(artifacts[raw]['path'] if raw in artifacts else raw)

    def read(raw, track=True):
        p = path(str(raw))
        key = str(p).casefold()
        if key not in documents:
            value = workflow.read(p)
            if not isinstance(value, dict):
                raise ValueError('Delivery metadata must be a JSON object: ' + str(p))
            raw_bytes = p.read_bytes()
            digest = hashlib.sha256(raw_bytes).hexdigest()
            owned = by_path.get(key)
            if owned and (owned.get('status') != 'ready' or owned.get('sha256') != digest):
                raise ValueError('Project metadata is stale; select its current producer: ' + str(p))
            documents[key] = (p, value)
            digests[key] = digest
        if track:
            inputs[str(p)] = digests[key]
        return documents[key]

    def option(job, flag):
        argv = job.get('argv', [])
        found = [argv[n + 1] for n, a in enumerate(argv[:-1]) if a == flag]
        if len(found) > 1:
            raise ValueError('Ambiguous producer option ' + flag)
        return found[0] if found else None

    def output_directory(job):
        value = option(job, '--out') or option(job, '--output')
        if not value:
            raise ValueError('Producer has no explicit output directory: ' + job['id'])
        return workflow.path(value)

    if bool(terminal_stage) == bool(from_job):
        raise ValueError('Choose one terminal stage/artifact or successful producer job')
    if from_job:
        job = jobs.get(from_job)
        if not job or job.get('status') != 'passed' or job.get('module') != 'maps':
            raise ValueError('Delivery producer must be a successful registered maps job')
        candidates = []
        for key in job.get('outputs', []):
            artifact = artifacts[key]
            if artifact.get('kind') == 'map-workflow-receipt':
                p, value = read(key, False)
                if value.get('schema') == STAGE:
                    candidates.append(p)
        if len(candidates) != 1:
            raise ValueError('Selected producer has no unique delivery stage receipt')
        terminal_stage = str(candidates[0])
    terminal_path, terminal = read(terminal_stage)
    if terminal.get('schema') != STAGE:
        raise ValueError('Terminal input must be an existing map workflow stage')
    native = terminal.get('native', {})
    source_sha256 = source_sha256 or terminal.get('source_sha256') or native.get('source_sha256')
    if not isinstance(source_sha256, str) or not re.fullmatch('[0-9a-f]{64}', source_sha256):
        raise ValueError('Terminal stage must declare its source identity or receive --source-sha256')

    if base_profile is None:
        candidates = []
        for artifact in artifacts.values():
            if artifact.get('status') != 'ready' or not artifact['path'].lower().endswith('.json'):
                continue
            # Only typed controls or actual producer profile inputs are read;
            # no asset directory discovery or guessed filenames.
            if artifact.get('kind') not in ('map-workflow-receipt', 'source-map-profile') and not any(
                artifact['id'] in j.get('inputs', [])
                and j.get('module') == 'maps'
                and j.get('action') in ('prepare-source-test', 'package-source-test')
                for j in jobs.values()
            ):
                continue
            try:
                p, value = read(artifact['id'], False)
            except (OSError, ValueError):
                continue
            if value.get('schema') == PROFILE and value.get('source_sha256') == source_sha256:
                candidates.append(p)
        if len(candidates) != 1:
            raise ValueError(
                'No unique source profile; choose --base-profile. Candidates: ' + ', '.join(map(str, candidates[:16]))
            )
        base_profile = str(candidates[0])
    base_path, base = read(base_profile)
    if base.get('schema') != PROFILE or base.get('source_sha256') != source_sha256:
        raise ValueError('Chosen profile and terminal stage belong to different sources')
    if not is_map_name(base.get('map_name')):
        raise ValueError('The source profile must declare its actual map name')
    result = copy.deepcopy(base)
    if isolation_revision:
        original_path, original = read(base['isolation_receipt'])
        revised_path, revised = read(isolation_revision)
        revision = revised.get('revision', {})
        if (
            original.get('schema') != 'resource-map-asset-isolation-v1'
            or revised.get('schema') != original.get('schema')
            or revised.get('map') != original.get('map')
            or revised.get('map') != base['map_name']
            or revision.get('schema') != 'resource-native-package-revision-v1'
            or revision.get('base_isolation_sha256') != inputs[str(original_path)]
        ):
            raise ValueError('Provider revision does not descend from the selected profile isolation')
        result['isolation_receipt'] = str(revised_path)
        result['provider_revision'] = dict(
            schema='resource-provider-revision-lineage-v1',
            operation='Link existing native package revision; original producers were not rerun',
            base_isolation_receipt=str(original_path),
            base_isolation_sha256=inputs[str(original_path)],
            revised_isolation_receipt=str(revised_path),
            revised_isolation_sha256=inputs[str(revised_path)],
            revision_profile=revision['schema'],
            artifact_reused_unchanged=True,
            native_revision_guards=copy.deepcopy(revision),
            engine_runtime_verified=False,
            original_profile=str(base_path),
            original_profile_sha256=inputs[str(base_path)],
            inherited_provider_revision=copy.deepcopy(base.get('provider_revision')),
        )

    # Build a small index of registered stage outputs. Producer success, not
    # timestamps, determines eligibility; parallel branches are never guessed.
    stages = {}
    for artifact in artifacts.values():
        if artifact.get('kind') != 'map-workflow-receipt' or artifact.get('status') != 'ready':
            continue
        producer = jobs.get(artifact.get('producer'))
        if producer and producer.get('status') != 'passed':
            continue
        try:
            p, value = read(artifact['id'], False)
        except (OSError, ValueError):
            continue
        output_path = value.get('native', {}).get('output')
        if value.get('schema') == STAGE and isinstance(output_path, str):
            stages.setdefault(str(workflow.path(output_path)).casefold(), {})[str(p)] = (p, value)

    def previous_stage(input_path, expected_sha, consumer):
        key = str(workflow.path(input_path)).casefold()
        choices = list(stages.get(key, {}).values())
        if not choices:
            # Legacy producer contract: stage.json is an exact declared BSP
            # companion. Read only this one location, never crawl for matches.
            companion = workflow.path(input_path).parent / 'stage.json'
            if companion.is_file():
                p, value = read(companion)
                if str(workflow.path(value.get('native', {}).get('output', ''))).casefold() == key:
                    choices.append((p, value))
        # Sidecar-only stages deliberately retain the same BSP path/hash.
        # They are not their own predecessor even though the BSP index matches.
        choices = [
            (p, v) for p, v in choices if str(p) not in seen and v.get('native', {}).get('sha256') == expected_sha
        ]
        if len(choices) > 1:
            # Sidecar-only branches share a BSP. The selected profile already
            # records their order; retain that explicit ancestry rather than
            # letting the latest producer of the shared BSP change history.
            configured = base.get('delivery_configuration', {}).get('stage_chain', [])
            for index, row in enumerate(configured):
                if index and path(row['receipt']) == consumer:
                    predecessor = path(configured[index - 1]['receipt'])
                    linked = [(p, v) for p, v in choices if p == predecessor]
                    if len(linked) == 1:
                        choices = linked
                    break
        if len(choices) > 1:
            owner = by_path.get(key)
            producer = jobs.get(owner.get('producer')) if owner else None
            if producer and producer.get('status') == 'passed':
                produced = {str(path(artifacts[k]['path'])) for k in producer.get('outputs', []) if k in artifacts}
                producer_choices = [(p, v) for p, v in choices if str(p) in produced]
                if len(producer_choices) == 1:
                    choices = producer_choices
        if len(choices) > 1:
            # An explicitly selected base profile can disambiguate historical
            # sidecar branches without timestamps or map-specific ordering.
            selected_paths = {
                str(path(base[field])) for field in ('collision_stage', *EXTENSIONS.values()) if base.get(field)
            }
            selected_choices = [(p, v) for p, v in choices if str(p) in selected_paths]
            if len(selected_choices) == 1:
                choices = selected_choices
        if len(choices) != 1:
            raise ValueError('Input has no unique exact successful stage: ' + str(input_path))
        return choices[0]

    selected, chain, seen = {}, [], set()
    p, stage = terminal_path, terminal
    while stage.get('stage') in EXTENSIONS:
        if str(p) in seen or len(chain) >= 16:
            raise ValueError('Cyclic/excessive delivery extension chain')
        seen.add(str(p))
        action, item = stage['stage'], stage['native']
        if (stage.get('source_sha256') or item.get('source_sha256')) != source_sha256:
            raise ValueError('Extension source identity differs from selected profile')
        field = EXTENSIONS[action]
        if field in selected:
            raise ValueError('Repeated extension stage requires explicit branch composition: ' + action)
        selected[field] = str(p)
        read(p)
        chain.append(dict(stage=action, receipt=str(p), output=item['output'], sha256=item['sha256']))
        prior = stage.get('input_stage')
        if prior:
            predecessor, value = read(prior)
            if (
                hashlib.sha256(predecessor.read_bytes()).hexdigest() != stage.get('input_stage_sha256')
                or value.get('native', {}).get('sha256') != (item.get('input_sha256') or stage.get('input_sha256'))
                or path(value.get('native', {}).get('output', '')) != path(item.get('input') or stage.get('input'))
            ):
                raise ValueError('Explicit predecessor does not own this sidecar-only stage input')
            p, stage = predecessor, value
        else:
            p, stage = previous_stage(
                item.get('input') or stage.get('input'), item.get('input_sha256') or stage.get('input_sha256'), p
            )
    # The chain must terminate at an actual collision producer, not an arbitrary
    # BSP that happens to have a matching map name.
    if stage.get('stage') != 'apply-collision':
        raise ValueError('Delivery extension lineage must terminate at apply-collision')
    if stage.get('source_sha256') not in (None, source_sha256):
        raise ValueError('Collision source differs from chosen profile')
    result['collision_stage'] = str(p)
    read(p)
    for field in EXTENSIONS.values():
        if field in selected:
            result[field] = selected[field]
        else:
            result.pop(field, None)
    correction = selected.get('color_correction_stage')
    if correction:
        descriptor = read(correction)[1]['native']
        control = path(descriptor['color_correction'])
        if hashlib.sha256(control.read_bytes()).hexdigest() != descriptor['color_correction_sha256']:
            raise ValueError('Color-correction control changed after assembly')
        read(control)
        result['color_correction_contract'] = str(control)
    else:
        result.pop('color_correction_contract', None)
    cube = selected.get('cubemap_stage')
    if cube:
        result['cubemap_assets_contract'] = str(path(read(cube)[1]['native']['cubemap_assets']))
        read(result['cubemap_assets_contract'])
        from universal_map_cubemaps import ensure_vtf_contract

        vtf = ensure_vtf_contract(
            result['cubemap_assets_contract'],
            project_api.cache_path('cubemap-vtf', fallback=Path(output).parent / '.cubemap-vtf-cache'),
        )
        if vtf:
            result['cubemap_vtf_contract'] = str(vtf)
            read(vtf)
        else:
            result.pop('cubemap_vtf_contract', None)
    else:
        result.pop('cubemap_assets_contract', None)
        result.pop('cubemap_vtf_contract', None)
    environment_assets = result.get('environment_asset_contract')
    if environment_assets:
        from universal_map_environment_assets import ensure_vtf_contract as ensure_environment_vtf

        vtf = ensure_environment_vtf(
            environment_assets,
            project_api.cache_path('environment-vtf', fallback=Path(output).parent / '.environment-vtf-cache'),
        )
        if vtf:
            result['environment_vtf_contract'] = str(vtf)
            read(vtf)
        else:
            result.pop('environment_vtf_contract', None)
    else:
        result.pop('environment_vtf_contract', None)
    particles = selected.get('particles_stage')
    if particles:
        if not (
            base.get('provider_revision')
            and particles == base.get('particles_stage')
            and base.get('particle_residency_contract')
        ):
            result['particle_residency_contract'] = str(path(read(particles)[1]['native']['particle_contract']))
        read(result['particle_residency_contract'])

    # Recover core producer choices from the registered collision ancestry.
    # Existing base-profile values remain for historical jobs without graph
    # edges; newly-observed scenes provide all their exact option paths.
    artifact = by_path.get(str(p).casefold())
    ancestors, pending = set(), [artifact['id']] if artifact else []
    while pending:
        key = pending.pop()
        if key in ancestors:
            continue
        ancestors.add(key)
        row = artifacts[key]
        pending.extend(row.get('inputs', []))
        producer = jobs.get(row.get('producer'))
        if producer:
            pending.extend(producer.get('inputs', []))
    scene_jobs = {artifacts[k].get('producer') for k in ancestors}
    scene_jobs = [
        jobs[k]
        for k in scene_jobs
        if k in jobs
        and jobs[k].get('module') == 'maps'
        and jobs[k].get('action') == 'assemble-scene'
        and jobs[k].get('status') == 'passed'
    ]
    if result.get('provider_revision') and result.get('collision_stage') == base.get('collision_stage'):
        # A provider-only revision deliberately keeps the selected scene bytes.
        # Do not replace its linked metadata with historical producer options.
        scene_jobs = []
    if len(scene_jobs) > 1:
        raise ValueError('Collision lineage contains multiple scene branches; select a profile with one scene producer')
    if scene_jobs:
        job = scene_jobs[0]
        directory = output_directory(job)
        scene_receipt, scene = read(directory / 'assembly.json')
        if scene.get('source_sha256') != source_sha256:
            raise ValueError('Registered scene source differs from chosen profile')
        result.update(
            scene_receipt=str(scene_receipt),
            scene_bsp=str(directory / 'scene.bsp'),
            spawn_sidecar=str(directory / 'scene_spawn.ent'),
        )
        for flag, field in (
            ('--bootstrap-receipt', 'bootstrap_receipt'),
            ('--serialization', 'serialization_receipt'),
            ('--model-bindings', 'model_bindings'),
            ('--material-bindings', 'material_bindings'),
            ('--render-receipt', 'render_receipt'),
            ('--source-bsp', 'pinned_source_bsp'),
        ):
            value = option(job, flag)
            if value:
                result[field] = str(path(value))
        # The assembled scene's own probe profile is authoritative: when it carries the source
        # static-prop probes, the package must declare them (the native packager requires it).
        result['source_prop_lighting'] = (
            scene.get('source_prop_lighting', '--source-prop-lighting' in job.get('argv', [])) is True
            or scene.get('probe_lighting_profile') == 'source-static-prop-probes-v1'
        )
        result['allow_source_prop_lighting'] = result['source_prop_lighting']
        bootstrap_path = result.get('bootstrap_receipt')
        if bootstrap_path and not particles:
            particle_contract = path(bootstrap_path).parent / 'particle-residency-contract.json'
            if particle_contract.is_file():
                result['particle_residency_contract'] = str(particle_contract)
    if version is not None:
        if not isinstance(version, str) or not re.fullmatch('[A-Za-z0-9_.-]{1,80}', version):
            raise ValueError('Invalid explicit delivery version')
        result['map_version'] = version
    result['delivery_configuration'] = dict(
        operation='Link existing successful map stages from shared project lineage',
        project=str(registry),
        base_profile=str(base_path),
        terminal_stage=str(terminal_path),
        source_sha256=source_sha256,
        stage_chain=list(reversed(chain)),
        asset_conversion_reused=True,
        runtime_validation=False,
    )
    destination = workflow.path(output)
    if not destination.parent.is_dir():
        raise ValueError('Delivery profile parent must exist')
    if isolation_revision:
        # Material routes/GUIDs remain unchanged by a native provider revision.
        # Relink their owning package descriptor automatically, so publication
        # never requires hand-editing the material closure after a shader fix.
        _, bindings = read(result['material_bindings'])
        bindings = copy.deepcopy(bindings)
        descriptor = bindings.get('private_package', {})
        original_sha = inputs[str(original_path)]
        if bindings.get('schema') != 'resource-map-material-bindings-v1' or descriptor.get('sha256') != original_sha:
            raise ValueError('Material bindings do not belong to the revised provider base')
        replacement = dict(
            path=str(revised_path),
            sha256=inputs[str(revised_path)],
            map=revised['map'],
            files=copy.deepcopy(revised['files']),
        )
        bindings['private_package'] = replacement
        if 'private_packages' in bindings:
            bindings['private_packages'] = [
                copy.deepcopy(replacement) if row.get('sha256') == original_sha else row
                for row in bindings['private_packages']
            ]
        binding_path = destination.with_name(destination.stem + '.material-bindings.json')
        if destination.exists() or binding_path.exists():
            raise ValueError('Delivery profile and generated binding companion must be fresh')
        with binding_path.open('x', encoding='utf-8') as stream:
            json.dump(bindings, stream, indent=2, allow_nan=False)
        result['material_bindings'] = str(binding_path)
        binding_sha = hashlib.sha256(binding_path.read_bytes()).hexdigest()
        for field in ('scene_receipt', 'render_receipt'):
            _, receipt = read(result[field])
            receipt = copy.deepcopy(receipt)
            if receipt.get('material_receipt_sha256') != inputs[str(path(base['material_bindings']))]:
                raise ValueError('Retained scene/render metadata does not own the original material bindings')
            receipt['material_receipt_sha256'] = binding_sha
            companion = destination.with_name(destination.stem + '.' + field + '.json')
            with companion.open('x', encoding='utf-8') as stream:
                json.dump(receipt, stream, indent=2, allow_nan=False)
            result[field] = str(companion)
        if result.get('particle_residency_contract'):
            _, contract = read(result['particle_residency_contract'])
            contract = copy.deepcopy(contract)
            changed = False
            for descriptor in contract.get('shared_provider_receipts', []):
                if descriptor.get('sha256') == original_sha:
                    descriptor.update(path=str(revised_path), sha256=inputs[str(revised_path)])
                    changed = True
            if changed:
                companion = destination.with_name(destination.stem + '.particle-residency.json')
                with companion.open('x', encoding='utf-8') as stream:
                    json.dump(contract, stream, indent=2, allow_nan=False)
                result['particle_residency_contract'] = str(companion)
    with destination.open('x', encoding='utf-8') as stream:
        json.dump(result, stream, indent=2, allow_nan=False)
    return dict(
        schema='resource-map-delivery-profile-v1',
        profile=str(destination),
        map_name=result['map_name'],
        map_version=result.get('map_version'),
        source_sha256=source_sha256,
        linked_stages=list(reversed(chain)),
        reused_scene=result.get('scene_bsp'),
        inputs=inputs,
        assets_reconverted=False,
        runtime_validation=False,
    )
